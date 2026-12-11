import assert from 'node:assert/strict';
import { test } from 'node:test';
import { packetOffset, phase, receive } from '../lib/game-protocol.mjs';
import { exerciseManualRespawn } from '../lib/manual-respawn.mjs';
import { admit, authorTemplate, command, createRoom, enabled, giveKit, move, openServer, point, selector, until } from '../lib/test-env.mjs';

for (const [mode, code] of [['dom', 1], ['snd', 2], ['ffa', 3]]) {
  test(`06: ${mode.toUpperCase()} rules drive authoritative native HUD`, { skip: !enabled, timeout: 420000 }, async (t) => {
    const env = await openServer(t);
    const op = await admit(env, 'E2E_ModeOP');
    const guest = await admit(env, 'E2E_ModeGuest');
    const id = `e2e_${mode}_${process.pid}`;
    await authorTemplate(env, op, id, mode);
    await giveKit(env, op, `${id}_kit`);
    const arena = await createRoom(env, op, id, mode);
    await command(guest, `bo join ${arena.code}`);
    const startOffset = packetOffset(op);
    await command(env.client, `bo force start ${arena.roomId}`);
    const getHud = (bot, applies, offset = 0) => receive(bot, 'hud_match_state', {
      offset, timeoutMs: 20000, accepts: (p) => p.code === arena.code && p.mode === code && applies(p),
    });
    const playing = await getHud(op, (p) => p.phase === phase.playing, startOffset);
    const objective = point(arena, 8.5, 1, 9.5);
    const away = point(arena, 3.5, 1, 4.5);
    const go = (bot, location) => move(env, bot, location, arena.dimensionId);
    const throughSpawnProtection = async () => {
      const start = (await env.client.server()).tick;
      await until(async () => (await env.client.server()).tick >= start + 60, `${mode.toUpperCase()} spawn protection ends`);
    };
    const eliminateGuest = () => env.client.command(
      `damage ${selector(guest.username)} 100 entity_attack entity ${selector(op.username)}`,
    );

    if (mode === 'dom') {
      assert.equal(playing.objective.zones[0].id, 'A');
      const contestOffset = packetOffset(op);
      await go(op, objective);
      await go(guest, objective);
      await getHud(op, (p) => p.phase === phase.playing && p.objective?.zones?.[0]?.contested === true, contestOffset);
      const captureOffset = packetOffset(op);
      await go(guest, away);
      await getHud(op, (p) => p.phase === phase.playing && p.objective?.zones?.[0]?.progress === 1
        && !p.objective?.zones?.[0]?.contested && p.red + p.blue > 0, captureOffset);
      await throughSpawnProtection();
      await exerciseManualRespawn(guest, arena, eliminateGuest);
    } else if (mode === 'snd') {
      const attacker = playing.team === 1 ? op : guest; // Red starts on attack.
      const defender = attacker === op ? guest : op;
      await go(defender, away);
      await go(attacker, objective);
      await command(defender, 'bo objective', false);
      const plantStartOffset = packetOffset(attacker);
      await command(attacker, 'bo objective');
      await getHud(attacker, (p) => p.objective?.progress !== undefined, plantStartOffset);
      const cancelOffset = packetOffset(attacker);
      await go(attacker, away);
      await getHud(attacker, (p) => !p.objective?.bombPlanted && p.objective?.progress === undefined, cancelOffset);
      await go(attacker, objective);
      const plantedOffset = packetOffset(defender);
      await command(attacker, 'bo objective');
      await getHud(defender, (p) => p.objective?.bombPlanted && p.objective?.bombSite === 'A', plantedOffset);
      await go(attacker, away);
      await go(defender, objective);
      const defuseOffset = packetOffset(defender);
      await command(defender, 'bo objective');
      await getHud(defender, (p) => p.phase === phase.roundEnd && p.red + p.blue === 1, defuseOffset);
    } else {
      assert.deepEqual([playing.objective.selfScore, playing.objective.leaderScore], [0, 0]);
      await go(op, away);
      await go(guest, objective);
      await throughSpawnProtection();
      const attackerOffset = packetOffset(op), guestOffset = packetOffset(guest);
      await exerciseManualRespawn(guest, arena, eliminateGuest);
      const lead = await getHud(op, (p) => p.objective.selfScore === 1 && p.objective.leaderScore === 1, attackerOffset);
      assert.deepEqual([lead.red, lead.blue, lead.objective.rank], [0, 0, 1]);
      await getHud(guest, (p) => p.objective.selfScore === 0 && p.objective.leaderScore === 1, guestOffset);
    }
  });
}
