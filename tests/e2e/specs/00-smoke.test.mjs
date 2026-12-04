import assert from 'node:assert/strict';
import { after, before, describe, it } from 'node:test';
import { readServerConsoleLog } from '../lib/bedd-client.mjs';
import {
  isBedbooAvailable,
  MOD_NAME,
  REQUIRE_GAME_MOD,
  startE2EServer,
  stripMcFormatting,
} from '../lib/test-env.mjs';

describe('00-smoke: tacz-e2e server, BeDD WS, bedboo connectivity & GameMOD-Tacz load', () => {
  let env = null;
  let swarm = null;

  before(async () => {
    env = await startE2EServer();
  });

  after(async () => {
    if (swarm) {
      await swarm.quitAll();
      swarm = null;
    }
    if (env) {
      await env.stop();
      env = null;
    }
  });

  it('responds to BeDD WebSocket ping, server status, list, and timescale', async () => {
    const ping = await env.client.ping();
    assert.equal(ping.ok, true);
    assert.equal(ping.kind, 'server');
    assert.equal(ping.protocol, 2);

    const status = await env.client.server();
    assert.equal(status.ok, true);
    assert.equal(status.port, env.info.port);

    const listRes = await env.client.command('list');
    assert.equal(listRes.ok, true);
    assert.equal(listRes.success, true);
    assert.match(stripMcFormatting(listRes.text), /players online/i);

    const tsFast = await env.client.timescale(4);
    assert.equal(tsFast.ok, true);
    assert.equal(tsFast.scale, 4);
    const tsNormal = await env.client.timescale(1);
    assert.equal(tsNormal.ok, true);
    assert.equal(tsNormal.scale, 1);
  });

  it('loads BeDD-server, HologramLib, UtilityRenderDistanceExpansion, and tacz cleanly', async () => {
    const lowered = env.mods.map((m) => m.toLowerCase());
    assert.ok(lowered.includes('bedd-server'), `BeDD-server missing from ll list: ${env.mods.join(', ')}`);
    assert.ok(lowered.includes('hologramlib'), `HologramLib missing from ll list: ${env.mods.join(', ')}`);
    assert.ok(lowered.includes('tacz'), `tacz missing from ll list: ${env.mods.join(', ')}`);
    assert.ok(
      lowered.includes('utilityrenderdistanceexpansion'),
      `UtilityRenderDistanceExpansion missing from ll list: ${env.mods.join(', ')}`
    );

    const log = readServerConsoleLog(env.serverDir, { tailLines: 400 });
    assert.ok(log.includes('HologramLib'), 'console.log should record HologramLib load');
    assert.ok(log.includes('tacz'), 'console.log should record tacz load');
    assert.doesNotMatch(
      log,
      /ERR \[CrashLogger\]|\[CrashLogger\].*(?:Crashed|Exception|Dump|Stacktrace)/i,
      'console.log must not contain crash traces'
    );
  });

  it('accepts an offline bedboo bot over nethernet and echoes server list', async (t) => {
    if (!isBedbooAvailable()) {
      t.skip('bedboo is not installed yet; run "npm run setup:bedboo" in tests/e2e');
      return;
    }

    swarm = env.createSwarm();
    const bot = await swarm.spawn('E2E_SmokeBot');
    assert.ok(bot.position, 'bot should have a valid world position after spawn');

    const listRes = await env.client.command('list');
    assert.match(stripMcFormatting(listRes.text), /E2E_SmokeBot/);

    await swarm.quitAll();
  });

  it('loads GameMOD-Tacz and responds to /game list', async (t) => {
    if (!env.hasGameMod && !REQUIRE_GAME_MOD) {
      t.skip(
        `${MOD_NAME} is not deployed to ${env.serverName} yet. Build and run "npm run deploy" (or set E2E_REQUIRE_MOD=1 to fail).`
      );
      return;
    }

    assert.equal(
      env.hasGameMod,
      true,
      `Expected ${MOD_NAME} in ll list, got: [${env.mods.join(', ')}]`
    );

    const gameList = await env.client.command('game list');
    assert.equal(gameList.ok, true);
    assert.equal(gameList.success, true, `/game list failed: ${gameList.text}`);
    assert.ok(gameList.text.length > 0, '/game list should return non-empty output');
  });
});
