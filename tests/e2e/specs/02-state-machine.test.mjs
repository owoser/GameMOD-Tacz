import assert from 'node:assert/strict';
import { after, before, describe, it } from 'node:test';
import {
  distance3D,
  isBedbooAvailable,
  MOD_NAME,
  removeRoomFixture,
  REQUIRE_GAME_MOD,
  sleep,
  startE2EServer,
  stripMcFormatting,
  waitUntil,
  writeRoomFixture,
} from '../lib/test-env.mjs';

const ROOM_ID = 'e2e_state_machine';
const LOBBY_POS = { x: 0.5, y: 80, z: 0.5 };
const GATHER_POS = { x: 200.5, y: 70, z: 200.5 };
const RED_SPAWN = { x: 220.5, y: 70, z: 200.5 };
const BLUE_SPAWN = { x: 180.5, y: 70, z: 200.5 };

describe('02-state-machine: multi-player join, ready, timescale 120s force-start, 10s countdown, quit & snapshot restore', () => {
  let env = null;
  let swarm = null;

  before(async () => {
    env = await startE2EServer();
    if (!env.hasGameMod) return;

    // Prepare safe platforms for lobby, gather, and arena spawns
    await env.client.command('fill -4 79 -4 4 79 4 minecraft:stone');
    await env.client.command('fill -4 80 -4 4 84 4 minecraft:air');
    await env.client.command('fill 175 69 195 225 69 205 minecraft:stone');
    await env.client.command('fill 175 70 195 225 74 205 minecraft:air');

    // Seed a deterministic TDM room fixture with waitTimeoutSec=120, countdownSec=10
    writeRoomFixture(env.serverDir, {
      schemaVersion: 1,
      id: ROOM_ID,
      displayName: ROOM_ID,
      mode: 'td',
      enabled: true,
      maxPlayers: 4,
      minPlayers: 2,
      countdownSec: 10,
      waitTimeoutSec: 120,
      gatherPoint: { dimension: 0, ...GATHER_POS, yaw: 0, pitch: 0 },
      rolePoints: {
        red_spawn: [{ dimension: 0, ...RED_SPAWN, yaw: 90, pitch: 0 }],
        blue_spawn: [{ dimension: 0, ...BLUE_SPAWN, yaw: -90, pitch: 0 }],
      },
      bounds: {
        enabled: true,
        dimension: 0,
        minX: 170,
        minY: 60,
        minZ: 185,
        maxX: 235,
        maxY: 110,
        maxZ: 215,
        outOfBoundsGraceSec: 5,
      },
      rules: {
        targetScore: 10,
        matchDurationSec: 300,
        endingDurationSec: 5,
        respawnDelaySec: 3,
        spawnProtectionSec: 2.5,
        regenDelaySec: 5.0,
        regenHpPerSec: 4.0,
        friendlyFire: false,
        allowJoinInProgress: true,
        jipMaxProgressRatio: 0.75,
        enforceTeamBalance: true,
        afkKickSec: 45,
        emptyTeamForfeitSec: 15,
        assistWindowSec: 5,
        refillAmmoOnRespawn: true,
        bonusMagOnKill: true,
        equipTeamArmorMarker: true,
      },
    });
    await env.client.command('game reload');
  });

  after(async () => {
    if (env?.client && !env.client.closed) {
      await env.client.timescale(1).catch(() => {});
      if (env.hasGameMod) {
        await env.client.command(`game force stop ${ROOM_ID}`).catch(() => {});
        await env.client.command(`game remove ${ROOM_ID}`).catch(() => {});
      }
    }
    if (swarm) {
      await swarm.quitAll();
      swarm = null;
    }
    if (env) {
      removeRoomFixture(env.serverDir, ROOM_ID);
      await env.stop();
      env = null;
    }
  });

  function guardPrerequisites(t) {
    if (!env.hasGameMod && !REQUIRE_GAME_MOD) {
      t.skip(`${MOD_NAME} not deployed yet (set E2E_REQUIRE_MOD=1 to enforce).`);
      return false;
    }
    assert.equal(env.hasGameMod, true, `${MOD_NAME} must be loaded`);
    if (!isBedbooAvailable()) {
      t.skip('bedboo not installed; run "npm run setup:bedboo" in tests/e2e');
      return false;
    }
    return true;
  }

  it('accelerates 120s waitTimeoutSec via timescale=10 -> force-assigns teams -> 10s countdown -> InGame -> /game quit restores snapshot & returns to global lobby', async (t) => {
    if (!guardPrerequisites(t)) return;

    swarm = env.createSwarm();
    const [bot1, bot2] = await swarm.spawnMany(['E2E_SM_P1', 'E2E_SM_P2']);

    // Configure global lobby via OP bot1
    await env.client.command(`op "${bot1.username}"`);
    await env.client.command(`tp "${bot1.username}" ${LOBBY_POS.x} ${LOBBY_POS.y} ${LOBBY_POS.z}`);
    await sleep(300);
    const setLobby = await bot1.command('game setlobby');
    assert.equal(setLobby.success, true, `setlobby failed: ${setLobby.text}`);

    // Seed baseline inventory item on both bots so we can assert snapshot preservation
    await env.client.command(`clear "${bot1.username}"`);
    await env.client.command(`clear "${bot2.username}"`);
    await env.client.command(`give "${bot1.username}" minecraft:diamond 3`);
    await env.client.command(`give "${bot2.username}" minecraft:emerald 4`);
    await sleep(400);

    // Ensure at least one default kit exists for timeout force-start
    await bot1.command('game kit create sm_default StandardAssault inv default').catch(() => {});

    // Both bots join the room -> Waiting -> Preparing
    const join1 = await bot1.command(`game go ${ROOM_ID}`);
    assert.equal(join1.success, true, `bot1 /game go failed: ${join1.text}`);
    const join2 = await bot2.command(`game go ${ROOM_ID}`);
    assert.equal(join2.success, true, `bot2 /game go failed: ${join2.text}`);

    // Both bots should teleport to gather point and lose their original diamond/emerald while in room
    await bot1.waitForPosition((p) => distance3D(p, GATHER_POS) < 5, {
      timeoutMs: 10000,
      label: 'bot1 gather point teleport',
    });
    await bot2.waitForPosition((p) => distance3D(p, GATHER_POS) < 5, {
      timeoutMs: 10000,
      label: 'bot2 gather point teleport',
    });
    assert.equal(
      bot1.inventoryItems.some((item) => item.name === 'diamond'),
      false,
      'Original snapshot items must be cleared while inside the arena'
    );

    // Verify /game list shows 2/4 in room
    const listPreparing = await env.client.command('game list');
    assert.match(stripMcFormatting(listPreparing.text), /2\/4/);

    // Accelerate 120s waitTimeoutSec + 10s countdown using BeDD timescale=10 (~13s real time)
    await env.client.timescale(10);
    try {
      const isAtSpawn = (p) => distance3D(p, RED_SPAWN) < 5 || distance3D(p, BLUE_SPAWN) < 5;
      await Promise.all([
        bot1.waitForPosition(isAtSpawn, { timeoutMs: 25000, label: 'bot1 match spawn after timeout+countdown' }),
        bot2.waitForPosition(isAtSpawn, { timeoutMs: 25000, label: 'bot2 match spawn after timeout+countdown' }),
      ]);

      // Auto team balance must place bot1 and bot2 on opposite spawns
      const b1OnRed = distance3D(bot1.position, RED_SPAWN) < 5;
      const b2OnRed = distance3D(bot2.position, RED_SPAWN) < 5;
      assert.notEqual(
        b1OnRed,
        b2OnRed,
        'Timeout force-start must balance unassigned players across Red and Blue teams'
      );
    } finally {
      await env.client.timescale(1);
    }

    // bot1 quits -> must teleport back to global lobby and restore diamond x3 snapshot
    const quit1 = await bot1.command('game quit');
    assert.equal(quit1.success, true, `bot1 /game quit failed: ${quit1.text}`);
    await bot1.waitForPosition((p) => distance3D(p, LOBBY_POS) < 5, {
      timeoutMs: 10000,
      label: 'bot1 return to global lobby',
    });
    await waitUntil(
      () => bot1.inventoryItems.some((item) => item.name === 'diamond' && item.count === 3),
      { timeoutMs: 10000, label: 'bot1 diamond x3 snapshot restore' }
    );

    // bot2 disconnects mid-game and reconnects -> crash/disconnect self-healing must restore emerald x4 & return to lobby
    await swarm.disconnect(bot2.username);
    await sleep(1000);
    const bot2Rejoined = await swarm.spawn('E2E_SM_P2');
    await bot2Rejoined.waitForPosition((p) => distance3D(p, LOBBY_POS) < 5, {
      timeoutMs: 12000,
      label: 'bot2 rejoin auto-return to global lobby',
    });
    await waitUntil(
      () => bot2Rejoined.inventoryItems.some((item) => item.name === 'emerald' && item.count === 4),
      { timeoutMs: 10000, label: 'bot2 emerald x4 snapshot restore on reconnect' }
    );
  });
});
