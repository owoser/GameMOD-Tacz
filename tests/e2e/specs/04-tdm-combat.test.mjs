import assert from 'node:assert/strict';
import { test } from 'node:test';
import { packetOffset, phase, receive, roomSync } from '../lib/game-protocol.mjs';
import { assertRespawnHotbar, exerciseManualRespawn } from '../lib/manual-respawn.mjs';
import { admit, authorTemplate, command, createRoom, delay, distance, enabled, giveKit, lobby, move, openServer, selector, until } from '../lib/test-env.mjs';

test('04: TDM friendly fire, score, in-game snapshots, manual respawn and JIP (synthetic damage, not Spike-4)', {
  skip: !enabled, timeout: 400000,
}, async (t) => {
  const env = await openServer(t);
  const id = `e2e_tdm_${process.pid}`;
  const p1 = await admit(env, 'E2E_Tdm_1');
  const p2 = await admit(env, 'E2E_Tdm_2');
  const p3 = await admit(env, 'E2E_Tdm_3');
  const lateJoiner = await admit(env, 'E2E_Tdm_JIP');
  await authorTemplate(env, p1, id);
  await giveKit(env, p1, `${id}_kit`);
  const room = await createRoom(env, p1, id);
  const bots = [p1, p2, p3];
  for (const bot of [p2, p3]) await command(bot, `bo join ${room.code}`);
  const startOffsets = bots.map(packetOffset);
  await command(env.client, `bo force start ${room.roomId}`);
  await Promise.all(bots.map((bot, i) => receive(bot, 'hud_match_state', {
    offset: startOffsets[i], timeoutMs: 20000, accepts: (p) => p.code === room.code && p.phase === phase.playing,
  })));
  const startingSnapshot = (bot, kind, offset) => receive(bot, 'room_state_sync', {
    offset, accepts: (p) => p.kind === kind && p.data.roomId === room.roomId && p.data.roomState === 'in_game',
  });
  const { data: hostConfig } = await startingSnapshot(p1, roomSync.host, startOffsets[0]);
  assert.equal(hostConfig.roomCode, room.code, 'match start pushes the in-game HostConfigSnapshot to the host');
  for (const [i, bot] of bots.entries()) {
    const { data } = await startingSnapshot(bot, roomSync.waiting, startOffsets[i]);
    assert.deepEqual([data.roomCode, data.alive, data.canRespawnControl], [room.code, true, false],
      `match start pushes the in-game WaitingSnapshot to ${bot.username}`);
  }
  const teamByName = new Map((await receive(p1, 'scoreboard', {
    accepts: (p) => p.code === room.code && p.rows.length === 3 && p.rows.every((r) => r.team === 1 || r.team === 2),
  })).rows.map((r) => [r.name, r.team]));
  const peersOf = (bot) => bots.filter((peer) => teamByName.get(peer.username) === teamByName.get(bot.username));
  const [attacker, teammate] = peersOf(bots.find((bot) => peersOf(bot).length === 2));
  const enemy = bots.find((bot) => ![attacker, teammate].includes(bot));
  for (const bot of bots) {
    await command(env.client, `testfor ${selector(bot.username, ',hasitem={item=tacz:modern_kinetic_gun,quantity=1}')}`);
  }
  const startTick = (await env.client.server()).tick;
  await until(async () => (await env.client.server()).tick >= startTick + 60, 'default spawn protection ends');
  const friendlyHp = teammate.health;
  assert.ok(friendlyHp > 0);
  await env.client.command(`damage ${selector(teammate.username)} 2 entity_attack entity ${selector(attacker.username)}`);
  await delay(350);
  assert.equal(teammate.health, friendlyHp);

  const killOffset = packetOffset(attacker);
  await exerciseManualRespawn(enemy, room, () => env.client.command(
    `damage ${selector(enemy.username)} 100 entity_attack entity ${selector(attacker.username)}`,
  ), {
    async checkWaitingArea(gather) {
      await assertRespawnHotbar(env.client, enemy.username);
      // Stay over the fixture floor and within arena bounds at both points.
      const near = { ...gather, z: gather.z + 3 };
      const far = { ...gather, z: gather.z + 6 };
      await move(env, enemy, near, room.dimensionId);
      const start = performance.now();
      do {
        await delay(50);
        assert.ok(enemy.position && distance(enemy.position, near) < 0.75,
          `pulled back from 3 blocks at +${Math.round(performance.now() - start)} ms: ${JSON.stringify(enemy.position)}`);
      } while (performance.now() - start < 750);

      // Observe the far position before accepting the rally correction, so a
      // failed or ignored teleport cannot pass the outside-range assertion.
      let reachedFar = false;
      const observe = () => {
        const p = enemy.position;
        reachedFar ||= Boolean(p && distance(p, far) < 0.75 && distance(p, gather) > 5.5);
      };
      enemy.bot.on('move', observe);
      try {
        await command(env.client, `execute in overworld run tp ${selector(enemy.username)} ${far.x} ${far.y} ${far.z} 0 0 true`);
        observe();
        await until(() => reachedFar && enemy.position && distance(enemy.position, gather) < 1,
          `pulled back to rally after reaching 6 blocks (rally=${JSON.stringify(gather)})`, 2000);
      } finally { enemy.bot.off('move', observe); }
      t.diagnostic('manual respawn: stayed at +3 blocks for ≥750 ms; server pulled back from +6 blocks');
    },
  });
  const board = await receive(attacker, 'scoreboard', {
    offset: killOffset, accepts: (p) => p.code === room.code && p.rows.some((r) => r.name === attacker.username && r.kills === 1),
  });
  assert.equal(board.red + board.blue, 1, 'one authoritative team point');
  const victim = board.rows.find((r) => r.name === enemy.username);
  assert.deepEqual([victim?.deaths, victim?.alive], [1, false]);
  await receive(attacker, 'scoreboard', { offset: killOffset, accepts: (p) => p.code === room.code
    && p.rows.some((r) => r.name === enemy.username && r.deaths === 1 && r.alive) });
  assert.ok(enemy.health > 0, 'manual respawn restored combat without a vanilla respawn request');

  // A player taking the open seat mid-match must also explicitly enter combat.
  await exerciseManualRespawn(lateJoiner, room, () => command(lateJoiner, `bo join ${room.code}`));
  bots.push(lateJoiner);

  const endOffset = packetOffset(attacker);
  await command(env.client, `bo force stop ${room.roomId}`);
  await receive(attacker, 'hud_match_state', { offset: endOffset, accepts: (p) => p.code === room.code && p.phase === phase.end });
  for (const bot of bots) await bot.waitForPosition((p) => distance(p, lobby) < 1, { label: 'match-end lobby', timeoutMs: 20000 });
});
