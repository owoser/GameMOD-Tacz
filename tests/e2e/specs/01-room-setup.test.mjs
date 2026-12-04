import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { after, before, describe, it } from 'node:test';
import {
  distance3D,
  getModPaths,
  isBedbooAvailable,
  MOD_NAME,
  REQUIRE_GAME_MOD,
  sleep,
  startE2EServer,
  stripMcFormatting,
} from '../lib/test-env.mjs';

const ROOM_NAME = 'e2e_setup_arena';

describe('01-room-setup: /game setlobby, /game new validation, point setup, /game save, /game list, /game remove', () => {
  let env = null;
  let swarm = null;
  let opBot = null;

  before(async () => {
    env = await startE2EServer();
    if (env.hasGameMod && isBedbooAvailable()) {
      swarm = env.createSwarm();
      opBot = await swarm.spawn('E2E_Admin');
      await env.client.command(`op "${opBot.username}"`);
      await sleep(300);
    }
  });

  after(async () => {
    if (env?.hasGameMod) {
      try {
        await env.client.command(`game remove ${ROOM_NAME}`);
      } catch {
        // ignore cleanup error if already removed
      }
    }
    if (swarm) {
      await swarm.quitAll();
      swarm = null;
    }
    if (env) {
      await env.stop();
      env = null;
    }
  });

  function guardPrerequisites(t, { needBot = true } = {}) {
    if (!env.hasGameMod && !REQUIRE_GAME_MOD) {
      t.skip(`${MOD_NAME} not deployed yet (set E2E_REQUIRE_MOD=1 to enforce).`);
      return false;
    }
    assert.equal(env.hasGameMod, true, `${MOD_NAME} must be loaded`);
    if (needBot && !opBot) {
      t.skip('bedboo not available to spawn E2E_Admin bot');
      return false;
    }
    return true;
  }

  it('sets the global lobby spawn via /game setlobby', async (t) => {
    if (!guardPrerequisites(t)) return;

    await env.client.command(`tp "${opBot.username}" 0 80 0`);
    await sleep(400);

    const res = await opBot.command('game setlobby');
    assert.equal(res.success, true, `/game setlobby should succeed: ${res.text}`);

    const { configPath } = getModPaths(env.serverDir);
    if (fs.existsSync(configPath)) {
      const cfg = JSON.parse(fs.readFileSync(configPath, 'utf8'));
      assert.equal(cfg.globalLobby?.configured, true, 'globalLobby.configured should be persisted as true');
    }
  });

  it('rejects invalid room parameters such as odd maxPlayers for team modes', async (t) => {
    if (!guardPrerequisites(t)) return;

    const oddRes = await opBot.command('game new td e2e_invalid_odd 3 2 10 120');
    assert.equal(
      oddRes.success,
      false,
      `Odd maxPlayers=3 for td mode must be rejected, got: ${oddRes.text}`
    );

    const lowMaxRes = await opBot.command('game new td e2e_invalid_min 1 2 10 120');
    assert.equal(
      lowMaxRes.success,
      false,
      `maxPlayers=1 (<2) must be rejected, got: ${lowMaxRes.text}`
    );

    const minGtMax = await opBot.command('game new td e2e_invalid_range 4 6 10 120');
    assert.equal(
      minGtMax.success,
      false,
      `minPlayers > maxPlayers must be rejected, got: ${minGtMax.text}`
    );
  });

  it('creates a room, configures gather & team spawns, saves, lists, updates rules, and removes it', async (t) => {
    if (!guardPrerequisites(t)) return;

    // Ensure clean slate
    await env.client.command(`game remove ${ROOM_NAME}`).catch(() => {});

    // Start setup session: maxPlayers=4, minPlayers=2, countdown=5, waitTimeout=60
    const newRes = await opBot.command(`game new td ${ROOM_NAME} 4 2 5 60`);
    assert.equal(newRes.success, true, `/game new should enter setup mode: ${newRes.text}`);

    // Trying to save before setting gather/red/blue points should fail validation
    const prematureSave = await opBot.command('game save');
    assert.equal(
      prematureSave.success,
      false,
      'Saving a room without gather/red/blue points must fail validation'
    );

    // Prepare solid ground platform blocks and place gather, red_spawn, and blue_spawn via setup hotbar tools
    // Slot 0 = gather point, Slot 1 = red spawn, Slot 2 = blue spawn (TECHNICAL_DESIGN.md §6.2)
    await env.client.command('fill 100 69 100 130 69 130 minecraft:stone');
    await env.client.command('fill 100 70 100 130 74 130 minecraft:air');

    // Place gather point at (115, 70, 115)
    await env.client.command(`tp "${opBot.username}" 115 70 115`);
    await sleep(300);
    opBot.bot.setQuickBarSlot(0);
    opBot.bot.activateItem();
    await sleep(300);

    // Place red spawn at (105, 70, 105)
    await env.client.command(`tp "${opBot.username}" 105 70 105`);
    await sleep(300);
    opBot.bot.setQuickBarSlot(1);
    opBot.bot.activateItem();
    await sleep(300);

    // Place blue spawn at (125, 70, 125)
    await env.client.command(`tp "${opBot.username}" 125 70 125`);
    await sleep(300);
    opBot.bot.setQuickBarSlot(2);
    opBot.bot.activateItem();
    await sleep(300);

    // Save room
    const saveRes = await opBot.command('game save');
    assert.equal(saveRes.success, true, `/game save should succeed after setting points: ${saveRes.text}`);

    // Verify room JSON persisted
    const { roomsDir } = getModPaths(env.serverDir);
    const roomFile = path.join(roomsDir, `${ROOM_NAME}.json`);
    assert.equal(fs.existsSync(roomFile), true, `Room JSON should exist at ${roomFile}`);
    const saved = JSON.parse(fs.readFileSync(roomFile, 'utf8'));
    assert.equal(saved.id, ROOM_NAME);
    assert.equal(saved.maxPlayers, 4);
    assert.equal(saved.minPlayers, 2);

    // Verify /game list shows the new room
    const listRes = await env.client.command('game list');
    assert.equal(listRes.success, true);
    assert.match(stripMcFormatting(listRes.text), new RegExp(ROOM_NAME));

    // Verify /game set updates targetScore rule
    const setRes = await env.client.command(`game set ${ROOM_NAME} targetScore 15`);
    assert.equal(setRes.success, true, `/game set targetScore failed: ${setRes.text}`);

    // Verify inventory isolation and normal recovery without needing a second peer.
    await env.client.command(`clear "${opBot.username}"`);
    const gave = await env.client.command(`give "${opBot.username}" minecraft:gold_ingot 2`);
    assert.equal(gave.success, true, gave.text);
    const joinRes = await opBot.command(`game go ${ROOM_NAME}`);
    assert.equal(joinRes.success, true, joinRes.text);
    await opBot.waitForPosition((pos) => distance3D(pos, saved.gatherPoint) < 4, { label: 'gather point' });
    const quitRes = await opBot.command('game quit');
    assert.equal(quitRes.success, true, quitRes.text);
    const lobby = JSON.parse(fs.readFileSync(getModPaths(env.serverDir).configPath, 'utf8')).globalLobby.spawn;
    await opBot.waitForPosition((pos) => distance3D(pos, lobby) < 5, { label: 'global lobby on quit' });
    const restored = await env.client.command(
      `testfor @a[name="${opBot.username}",hasitem={item=minecraft:gold_ingot,quantity=2}]`
    );
    assert.equal(restored.success, true, `Original stack must be restored: ${restored.text}`);

    // Verify /game remove deletes room cleanly
    const removeRes = await env.client.command(`game remove ${ROOM_NAME}`);
    assert.equal(removeRes.success, true, `/game remove failed: ${removeRes.text}`);
    assert.equal(fs.existsSync(roomFile), false, `Room JSON should be removed: ${roomFile}`);

    const listAfter = await env.client.command('game list');
    assert.doesNotMatch(stripMcFormatting(listAfter.text), new RegExp(ROOM_NAME));
  });
});
