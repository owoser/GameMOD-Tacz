import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { after, before, describe, it } from 'node:test';
import { setTimeout as delay } from 'node:timers/promises';
import { BotSwarm, stripMcFormatting } from '../lib/bot-swarm.mjs';
import {
  attachRealClientObserver, launchRealClient, realClientCommand, startRealClientServer, waitForGameplay, waitForRealUi,
} from '../lib/real-client.mjs';
import { distance3D, removeRoomFixture, writeRoomFixture } from '../lib/test-env.mjs';

const enabled = process.env.E2E_REAL_CLIENT === '1';
const probeOnly = process.env.E2E_REAL_CLIENT_PROBE_ONLY === '1';
const nativeCombat = process.env.E2E_NATIVE_COMBAT === '1';
const serverName = process.env.E2E_SERVER_NAME ?? 'tacz-e2e';
const room = `e2e_live_tdm_${process.pid}${nativeCombat ? `_${Date.now()}` : ''}`;
const area = `e2e_live_range_${process.pid}`;
const kit = `e2e_live_kit_${process.pid}`;
const victimName = nativeCombat ? `E2E_L_${Date.now().toString(36)}` : `E2E_Live_${process.pid}`;
const gunItem = 'tacz:modern_kinetic_gun';
const protectionSec = 12;
const protectionTicks = 20 * protectionSec;
const nativeDamage = 9;
const red = { x: 404.5, y: 80, z: 410.5 };
const blue = { x: 410.5, y: 80, z: 410.5 };
const gather = { x: 407.5, y: 80, z: 405.5 };

async function until(check, label, timeoutMs = 15000) {
  const deadline = performance.now() + timeoutMs;
  do {
    const value = await check();
    if (value) return value;
    await delay(150);
  } while (performance.now() < deadline);
  throw new Error(`Timed out waiting for ${label}`);
}

async function requireCommand(executor, command) {
  const reply = await executor.command(command);
  assert.equal(reply.success, true, `${command}: ${reply.text}`);
  return reply;
}

function targetName(name) {
  // Selector quotes are fixed here and the name's grammar is deliberately narrow.
  assert.match(name, /^[\p{L}\p{N} _.-]{1,32}$/u, 'safe real-client test gamertag');
  return `@a[name="${name}"]`;
}

function aimAt(eye, point) {
  const dx = point.x - eye.x;
  const dy = point.y - eye.y;
  const dz = point.z - eye.z;
  return { yaw: Math.atan2(-dx, dz) * 180 / Math.PI, pitch: -Math.atan2(dy, Math.hypot(dx, dz)) * 180 / Math.PI };
}

function inSpawn(pos) {
  return distance3D(pos, red) < 1.2 || distance3D(pos, blue) < 1.2;
}

function observedGun(observer) {
  const root = observer.bot.heldItem?.nbt?.value;
  const tag = root?.tag?.value ?? root;
  if (tag?.GunId?.value !== 'tacz:ak47') return null;
  const magazine = tag.GunCurrentAmmoCount?.value;
  const barrel = tag.HasBulletInBarrel?.value;
  if (!Number.isInteger(magazine) || !Number.isInteger(barrel)) return null;
  return { fireMode: tag.GunFireMode?.value, total: magazine + Number(Boolean(barrel)) };
}

async function nativeServerLog(server) {
  // BeDD's live console capture is flushed while BDS runs; LeviLamina's
  // latest.log can retain its last batch of lines until shutdown.
  const file = path.join(server.serverDir, 'logs', 'console.log');
  const { pid } = await server.client.ping();
  assert.ok(Number.isSafeInteger(pid) && pid > 0, 'owned BDS PID');
  // Only inspect lines after the discovery record for the same
  // authenticated process we just pinged.
  const freshLog = async () => {
    const lines = (await fs.readFile(file, 'utf8').catch((error) => {
      if (error?.code === 'ENOENT') return '';
      throw error;
    })).split(/\r?\n/);
    const anchor = lines.findLastIndex((line) =>
      line.includes('[BeDD-server] discovery:') && line.trimEnd().split(/[\\/]/).at(-1) === `${pid}.json`);
    if (anchor < 0) return [];
    return lines.slice(anchor + 1).filter(Boolean);
  };
  await until(async () => (await freshLog()).some((line) =>
    /\[GameMOD-Tacz\]\s*TaCZ native combat policy bound \(ABI 1\)\s*$/.test(line)),
  `fresh TaCZ native combat policy bound (ABI 1) log for BDS PID ${pid}; E2E_NATIVE_COMBAT=1 requires both patched modules`);
  return freshLog;
}

async function readNativeAkFixture(serverDir) {
  // The default BeDD tacz-e2e slot is reserved for disposable E2E data. For a
  // different slot, require an explicit marker before writing any TaCZ data.
  const root = await fs.realpath(serverDir);
  if (serverName !== 'tacz-e2e' || path.basename(root).toLowerCase() !== 'tacz-e2e') {
    const marker = await fs.readFile(path.join(root, '.gamemod-native-e2e'), 'utf8').catch((error) => {
      if (error?.code === 'ENOENT') return '';
      throw error;
    });
    assert.equal(marker.trim(), 'GameMOD-TaCZ native E2E', 'mark a disposable server slot before editing its native test gun pack');
  }
  const taczDir = path.join(root, 'mods', 'tacz');
  const file = path.join(taczDir, 'gunpacks', 'tacz_default_gun', 'data', 'tacz', 'data', 'guns', 'ak47_data.json');
  assert.equal(await fs.realpath(file), file, 'refuse a redirected default gun pack');
  const stat = await fs.lstat(file);
  assert.ok(stat.isFile() && stat.nlink === 1, 'use a dedicated regular AK pack file with no hardlinks');
  const config = JSON.parse(await fs.readFile(path.join(taczDir, 'config', 'server_gameplay.json'), 'utf8'));
  assert.equal(config.ignite_entity, true, 'native fixture needs server-side entity ignition');
  assert.equal(config.damage_base_multiplier, 1, 'native fixture needs default TaCZ damage multiplier');
  assert.equal(config.head_shot_base_multiplier, 1, 'native fixture needs default TaCZ headshot multiplier');
  const headshot = JSON.parse(await fs.readFile(path.join(taczDir, 'config', 'headshot_aabb.json'), 'utf8'));
  assert.ok(Array.isArray(headshot.headShotAABB) && !headshot.headShotAABB.some((entry) => /^\s*minecraft:player\b/.test(entry)),
    'native fixture needs the default player eye-relative TaCZ headbox');
  const contents = await fs.readFile(file);
  // The upstream default pack is JSON with C/C++ comments (and optional trailing commas).
  const gun = JSON.parse(contents.toString('utf8')
    .replace(/"(?:\\.|[^"\\])*"|\/\/[^\r\n]*|\/\*[\s\S]*?\*\//g, (token) => token.startsWith('"') ? token : '')
    .replace(/"(?:\\.|[^"\\])*"|,(?=\s*[}\]])/g, (token) => token === ',' ? '' : token));
  assert.equal(gun.ammo, 'tacz:762x39', 'default pack AK-47 data, not a replacement gun');
  assert.equal(gun.ammo_amount, 30, 'default AK-47 ammo capacity');
  assert.equal(gun.bullet?.damage, nativeDamage, 'default AK-47 base damage');
  gun.fire_mode = ['semi'];
  delete gun.fire_mode_adjust;
  delete gun.builtin_attachments;
  gun.inaccuracy.aim = 0; // Leave hip-fire spread nonzero; the launch log must prove ADS.
  Object.assign(gun.bullet, {
    bullet_amount: 1, speed: 100, gravity: 0, knockback: 0, pierce: 1,
    ignite: { entity: true, block: false }, ignite_entity_time: 2,
    extra_damage: { armor_ignore: 0, head_shot_multiplier: 1.5, damage_adjust: [{ distance: 30, damage: nativeDamage }] },
  });
  delete gun.bullet.explosion;
  return { file, contents, fixture: `${JSON.stringify(gun, null, 2)}\n` };
}

async function withNativeMatchDb(serverDir, read) {
  const { DatabaseSync } = await import('node:sqlite');
  const db = new DatabaseSync(path.join(serverDir, 'mods', 'GameMOD-Tacz', 'data', 'game.sqlite3'), { readOnly: true });
  try {
    return read(db);
  } finally {
    db.close();
  }
}

function nativePlayerStats(db, name) {
  return db.prepare('SELECT uuid, matches_played, kills, deaths, headshots FROM player_stats WHERE last_name = ?').all(name);
}

async function proveNativeCombat({ client, bds, observer, victim, target, eye, startTick, spawnTick, freshLog, match }) {
  const waitUntilTick = (tick, label, timeoutMs = 15000) => until(async () => (await bds.server()).tick >= tick, label, timeoutMs);
  const targetSelector = targetName(victim.username);
  const standAtTarget = async () => {
    // Verify BDS still sees the player in this lane and the victim's replicated
    // feet are still centered. Use whole-coordinate/radius selector arguments.
    await requireCommand(bds, `testfor ${targetSelector.slice(0, -1)},x=${Math.floor(target.x)},y=${target.y},z=${Math.floor(target.z)},r=2]`);
    assert.ok(distance3D(victim.position, target) < 0.12, 'stationary target on the center of its stand');
  };
  const aim = async (height) => {
    const current = await client.world();
    assert.ok(current.inLevel && current.mouseGrabbed && distance3D(current.player.eye, eye) < 0.12, 'native player still at firing stand');
    const rotation = aimAt(current.player.eye, { ...target, y: target.y + height });
    for (let attempt = 0; ; attempt++) {
      try {
        await client.look({ ...rotation, timeoutMs: 5000 }, { timeoutMs: 8000 });
        break;
      } catch (error) {
        if (error?.code !== 'busy' || attempt >= 3) throw error;
        await delay(250);
      }
    }
  };
  const fire = async ({ label, beforeAttack, expectedImpact, requireAmmo = true }) => {
    const beforeLog = (await freshLog()).length;
    const gun = observedGun(observer);
    assert.ok(gun?.total > 0 && gun.fireMode === 'SEMI', `${label}: server dispensed the loaded single-round AK fixture`);
    if (beforeAttack) await beforeAttack();
    const shot = await client.button({ button: 'attack', action: 'click', holdTicks: 2 });
    assert.ok(Number.isFinite(shot.tick), `${label}: real GameInput trigger`);
    if (requireAmmo) await until(() => (observedGun(observer)?.total ?? Infinity) === gun.total - 1,
      `${label}: one authoritative round consumed`, 5000);
    const fired = await until(async () => {
      const lines = (await freshLog()).slice(beforeLog);
      const emissions = lines.flatMap((line) => {
        const id = /\[tacz\]\s+\[bullet #(\d+)\] fired at /.exec(line)?.[1];
        return id ? [{ id, line }] : [];
      });
      assert.ok(emissions.length <= 1, `${label}: exactly one native TaCZ projectile per semi-auto trigger`);
      if (!emissions.length) return false;
      const [{ id, line }] = emissions;
      assert.match(line, /inaccuracy 0\.00, life \d+ ticks, damage 9\.0 at the muzzle/, `${label}: unique zero-spread 9-HP AK fixture`);
      const bulletLines = lines.filter((entry) => entry.includes(`[bullet #${id}] `));
      const impact = bulletLines.find((entry) => expectedImpact.test(entry));
      const stopped = bulletLines.some((entry) => / after \d+ ticks, [\d.]+ blocks from the muzzle\s*$/.test(entry));
      if (stopped) assert.ok(impact, `${label}: unexpected native trajectory: ${bulletLines.join('\n')}`);
      return stopped && { bulletLines, impact };
    }, `${label}: fresh TaCZ launch and impact`, 5000);
    return fired;
  };

  await standAtTarget();
  const initialHp = await until(() => victim.health === 20 && victim.health, 'unarmored target starts at full HP');
  const burnSamples = [];
  const hpSamples = [];
  const readFlags = (packet) => {
    if (String(packet.runtime_entity_id) !== String(victim.bot.entity?.id)) return;
    const flags = packet.metadata?.find(({ key }) => key === 'flags')?.value;
    if (typeof flags?.onfire === 'boolean') burnSamples.push(flags.onfire);
  };
  const readHp = () => hpSamples.push(victim.health);
  const raw = victim.bot._client;
  raw.on('set_entity_data', readFlags);
  victim.bot.on('health', readHp);
  let nativeDied = false;
  const onDeath = () => { nativeDied = true; };
  victim.bot.on('death', onDeath);
  try {
    assert.notEqual(victim.bot.entity.onFire, true, 'target not already on fire');
    const ads = await client.button({ button: 'use', action: 'down' });
    assert.ok(ads.held.includes('use'));
    await until(async () => {
      const current = await client.world();
      return current.mouseGrabbed && current.tick >= ads.tick + 12;
    }, 'native TaCZ ADS settled');
    await aim(1.2);

    // One calibrated ray crosses the protected player before reaching this stone
    // backstop. Same eye/pose/ray after expiry must hit and ignite the player;
    // requiring both impact outcomes rejects a missed negative-control shot.
    const backstop = target.x === red.x ? 402 : 413;
    const blocked = await fire({
      label: 'spawn-protected torso',
      beforeAttack: async () => assert.ok((await bds.server()).tick + 10 < startTick + protectionTicks,
        'negative control must run wholly within the lower-bound spawn-protection window'),
      expectedImpact: new RegExp(`hit block \\(${backstop}, 8[01], 410\\) `),
    });
    assert.doesNotMatch(blocked.bulletLines.join('\n'), /hit minecraft:player|stopped in minecraft:player/,
      'denied collision never entered TaCZ native hitEntity effects');
    const blockedTick = (await bds.server()).tick;
    assert.ok(blockedTick < startTick + protectionTicks, 'blocked shot impacted before earliest possible protection expiry');
    await waitUntilTick(blockedTick + 12, 'settled blocked-shot metadata');
    assert.ok(hpSamples.every((hp) => hp === initialHp), 'protected target never lost HP');
    assert.equal(victim.health, initialHp, 'protected target retains full HP');
    assert.ok(!burnSamples.includes(true) && victim.bot.entity.onFire !== true,
      'protected target never received TaCZ pre-damage ignition');

    await waitUntilTick(spawnTick + protectionTicks + 2, 'latest possible victim spawn protection expiry', 20000);
    await standAtTarget();
    await aim(1.2);
    const body = await fire({ label: 'unprotected torso', expectedImpact: /hit minecraft:player at .*hp 20 -> 11\b/ });
    assert.match(body.impact, /hit y 1\.\d\d above feet, eye 1\.62/, 'positive control hit the standing target torso');
    await until(() => victim.health < initialHp && burnSamples.includes(true),
      'allowed shot reduced HP and positively demonstrated the native ignition signal', 5000);
    await until(() => burnSamples.at(-1) === false && victim.bot.entity.onFire === false,
      'positive-control fire expired without killing the target', 6000);
    assert.ok(victim.health > 0 && victim.health <= 11 && !nativeDied, 'target survives torso and fire; next 13.5-HP headshot is lethal');
    await standAtTarget();
    await aim(1.62);
    // A match-ending kill clears the selected-item snapshot immediately. Use
    // the authoritative projectile serial and result log instead of requiring
    // an inventory decrement packet for this final shot.
    await fire({ label: 'lethal headshot', expectedImpact: /hit minecraft:player \(HEAD\) at .*13\.50 \+ 0\.00 piercing/, requireAmmo: false });
    await match();
    assert.equal(nativeDied, false, 'GameMOD credited the kill without native victim death');
  } finally {
    raw.off('set_entity_data', readFlags);
    victim.bot.off('health', readHp);
    victim.bot.off('death', onDeath);
    await client.call('release');
  }
}

// A contradictory opt-in is a hard failure rather than a stock/probe-only pass.
if (nativeCombat) {
  assert.ok(enabled && !probeOnly, 'E2E_NATIVE_COMBAT=1 requires E2E_REAL_CLIENT=1 and no E2E_REAL_CLIENT_PROBE_ONLY=1');
}

describe('05-real-client: native BeDD UI and TaCZ trigger', { skip: !enabled }, () => {
  let server;
  let game;
  let observer;
  let swarm;
  let fixtureWritten = false;
  let fixtureArea = false;
  let tempOperator = false;
  let kitsBefore;
  let akBefore;
  let freshLog;
  let backstops = [];
  let player;

  before(async () => {
    const slot = Number(process.env.E2E_REAL_CLIENT_SLOT ?? '1');
    // This suite owns only the instance and server it starts. Do not run it in
    // parallel with another suite using this same server directory or client slot.
    server = await startRealClientServer(serverName);
    const listing = await requireCommand(server.client, 'll list');
    for (const mod of ['GameMOD-Tacz', 'tacz', 'HologramLib']) {
      assert.ok(listing.text.toLowerCase().includes(mod.toLowerCase()), `BDS must load ${mod}`);
    }
    assert.deepEqual((await server.client.server()).players, [], 'dedicated BDS is empty before real client joins');
    if (nativeCombat) freshLog = await nativeServerLog(server);
    game = await launchRealClient({ slot });
    const joined = await game.client.join({ host: '127.0.0.1', port: server.port, wait: true, timeoutMs: 60000 });
    assert.equal(joined.joined, true, 'native client joined the loopback BDS, not a local world');
    await waitForGameplay(game.client);
    observer = await attachRealClientObserver(game.pid);
    player = await until(async () => {
      const { players } = await server.client.server();
      assert.ok(players.length <= 1, 'no concurrent clients may use the disposable slot');
      return players[0]?.name;
    }, 'the single real client in the BDS player list');
  }, { timeout: 360000 });

  after(async () => {
    const errors = [];
    async function attempt(action) {
      try { await action(); } catch (error) { errors.push(error); }
    }
    if (server) {
      if (fixtureWritten) {
        // Server may still hold the room in memory. Stop it first to restore any
        // snapshots, then remove exactly this run's room and fixture resources.
        await attempt(async () => { await server.client.command(`game force stop ${room}`); });
        await attempt(async () => { await server.client.command(`game remove ${room}`); });
        await attempt(async () => { removeRoomFixture(server.serverDir, room); });
      }
      for (const x of backstops) await attempt(() => requireCommand(server.client, `fill ${x} 80 410 ${x} 81 410 minecraft:air`));
      if (fixtureArea) await attempt(() => requireCommand(server.client, `tickingarea remove ${area}`));
      if (tempOperator) await attempt(() => requireCommand(server.client, `deop "${victimName}"`));
    }
    if (swarm) await attempt(() => swarm.quitAll());
    if (observer) await attempt(() => observer.close());
    if (game) await attempt(() => game.stop());
    if (server) {
      let stopped = false;
      await attempt(async () => { await server.stop(); stopped = true; });
      // A default kit replaces flags on existing kits and no command can restore
      // those flags without overwriting their items. Restore the original bytes
      // after the owned server stops, so shutdown cannot clobber them again.
      if (stopped && kitsBefore) await attempt(async () => {
        if (kitsBefore.contents === null) await fs.rm(kitsBefore.file, { force: true });
        else await fs.writeFile(kitsBefore.file, kitsBefore.contents);
      });
      if (akBefore) await attempt(async () => {
        assert.equal(stopped, true, `refused to restore ${akBefore.file} before the owned server stopped`);
        const { file, fixture, contents } = akBefore;
        assert.equal(await fs.realpath(file), file, 'AK fixture path still belongs to the disposable server');
        assert.equal((await fs.lstat(file)).nlink, 1, 'AK fixture file is still not shared');
        const current = await fs.readFile(file);
        if (current.equals(contents)) return;
        assert.equal(current.equals(Buffer.from(fixture)), true, 'AK fixture changed independently; refusing to overwrite');
        await fs.writeFile(file, contents);
      });
    }
    if (errors.length) throw new AggregateError(errors, 'Real client E2E cleanup failed');
  }, { timeout: 120000 });

  it('opens the loadout form as the real player and follows a labeled UI button', async () => {
    const client = game.client;
    await realClientCommand(observer, '/game ui form');
    await waitForGameplay(client);
    await realClientCommand(observer, '/game loadout');
    const loadout = await waitForRealUi(client,
      (view) => /武器配装中心/.test(view) && /\[方案 1\]/.test(view), 'GameMOD 武器配装中心 form');
    const firstSlotRef = stripMcFormatting(loadout.view).split(/\r?\n/)
      .find((line) => line.includes('[方案 1]') && line.includes('button'))?.match(/\[(e\d+)\]/)?.[1];
    assert.ok(firstSlotRef, 'BeDD provides a live ref for the GameMOD [方案 1] button');
    await client.ui({ action: 'click', ref: firstSlotRef });
    await waitForRealUi(client,
      (view) => /配装工作台 · 方案 1|进入配装工作台编辑/.test(view), 'GameMOD first custom slot editor or action form');
    await client.call('key', { key: 'ESC' });
    await waitForGameplay(client);
  }, { timeout: 75000 });

  it(nativeCombat ? 'blocks native TaCZ pre-damage ignition and credits a real headshot'
    : 'shoots a native TaCZ gun with the real client and observes enemy HP drop', {
    skip: probeOnly, timeout: 150000,
  }, async () => {
    const client = game.client;
    const bds = server.client;
    let shooterStatsBefore;
    if (nativeCombat) {
      akBefore = await readNativeAkFixture(server.serverDir);
      await fs.writeFile(akBefore.file, akBefore.fixture);
      await requireCommand(bds, 'tacz reload');
      shooterStatsBefore = await withNativeMatchDb(server.serverDir, (db) =>
        new Map(nativePlayerStats(db, player).map((row) => [row.uuid, row])));
    }
    swarm = new BotSwarm({ host: '127.0.0.1', port: server.port });
    const victim = await swarm.spawn(victimName, { respawn: false });
    const shooter = targetName(player);
    // Use normal speed and isolate the test from nearby blocks, mobs and damage.
    await bds.timescale(1, { paused: false });
    // Keep the entire range within one chunk (400..415 in both axes). Some
    // ticking areas report present before all constituent chunks are ready.
    await requireCommand(bds, `tickingarea add 400 79 400 415 85 415 ${area} true`);
    fixtureArea = true;
    await until(async () => {
      const floor = await bds.command('fill 400 79 400 415 79 415 minecraft:stone');
      const air = await bds.command('fill 400 80 400 415 84 415 minecraft:air');
      return (floor.success || /^0 blocks filled$/m.test(floor.text))
        && (air.success || /^0 blocks filled$/m.test(air.text))
        && (await bds.command('testforblock 411 79 411 minecraft:stone')).success
        && (await bds.command('testforblock 407 81 410 minecraft:air')).success;
    }, 'loaded stone floor and clear real-shot corridor');
    if (nativeCombat) {
      for (const x of [402, 413]) {
        await requireCommand(bds, `fill ${x} 80 410 ${x} 81 410 minecraft:stone`);
        backstops.push(x);
      }
    }

    // Save the disposable server's exact preset data before taking over its default kit.
    const file = path.join(server.serverDir, 'mods', 'GameMOD-Tacz', 'data', 'kits.json');
    const contents = await fs.readFile(file).catch((error) => {
      if (error?.code === 'ENOENT') return null;
      throw error;
    });
    kitsBefore = { file, contents };
    await requireCommand(bds, `op "${victimName}"`);
    tempOperator = true;
    assert.deepEqual(victim.inventoryItems, [], 'fresh disposable victim identity has empty inventory');
    await requireCommand(victim, 'tacz give gun tacz:ak47');
    await requireCommand(victim, 'tacz give ammo tacz:762x39 30');
    await requireCommand(victim, `game kit create ${kit} E2E_Live_TaCZ --from inv --default`);
    await requireCommand(bds, `deop "${victimName}"`);
    tempOperator = false;
    await requireCommand(bds, `clear "${victimName}"`);

    writeRoomFixture(server.serverDir, {
      schemaVersion: 1, id: room, displayName: room, mode: 'td', enabled: true,
      maxPlayers: 2, minPlayers: 2, countdownSec: 3, waitTimeoutSec: 90,
      gatherPoint: { dimension: 0, ...gather, yaw: 0, pitch: 0 },
      rolePoints: {
        red_spawn: [{ dimension: 0, ...red, yaw: -90, pitch: 0 }],
        blue_spawn: [{ dimension: 0, ...blue, yaw: 90, pitch: 0 }],
      },
      bounds: { enabled: true, dimension: 0, minX: 401, minY: 79, minZ: 402,
        maxX: 414, maxY: 85, maxZ: 414, outOfBoundsGraceSec: 5 },
      rules: { targetScore: nativeCombat ? 1 : 10, matchDurationSec: 150, endingDurationSec: 2, respawnDelaySec: 4,
        spawnProtectionSec: nativeCombat ? protectionSec : 0, regenDelaySec: 120, regenHpPerSec: 0,
        friendlyFire: false, allowJoinInProgress: false, enforceTeamBalance: true,
        afkKickSec: 120, equipTeamArmorMarker: false, bonusMagOnKill: false },
    });
    fixtureWritten = true;
    await requireCommand(bds, 'game reload');
    await requireCommand(victim, `game go ${room}`);
    await realClientCommand(observer, `/game go ${room}`);
    await until(async () => {
      const eye = (await client.world()).player?.eye;
      return eye && distance3D({ ...eye, y: eye.y - 1.62 }, gather) < 1.2;
    }, 'real client joined GameMOD lobby and is at this room’s gather point');
    const startTick = nativeCombat ? (await bds.server()).tick : undefined;
    await requireCommand(bds, `game force start ${room}`);
    await victim.waitForPosition(inSpawn, { label: 'TaCZ target on enemy team spawn' });
    const world = await until(async () => {
      const current = await client.world();
      const eye = current.player?.eye;
      return eye && inSpawn({ ...eye, y: eye.y - 1.62 }) && current.mouseGrabbed && current;
    }, 'real client holding gameplay at its TDM spawn');
    const eye = world.player.eye;
    const target = nativeCombat ? (distance3D(victim.position, red) < distance3D(victim.position, blue) ? red : blue) : victim.position;
    assert.ok(Math.hypot(eye.x - target.x, eye.z - target.z) > 4, 'red and blue spawns are distinct');
    const observedSpawnTick = nativeCombat ? (await bds.server()).tick : undefined;
    const holding = await bds.command(`testfor ${shooter.slice(0, -1)},hasitem={item=${gunItem},location=slot.hotbar,slot=0,quantity=1}]`);
    assert.equal(holding.success, true, 'GameMOD dispensed a native TaCZ gun to real client hotbar slot 0');
    await client.slot(0, { timeoutMs: 10000 });
    await client.look({ ...aimAt(eye, { ...target, y: target.y + 1.2 }), timeoutMs: 5000 }, { timeoutMs: 8000 });
    const spawnTick = (await bds.server()).tick;
    // This pack's AK-47 has a 0.35 s draw time; wait a conservative bounded
    // 20 server ticks after authoritative inventory/spawn state, not a fixed sleep.
    await until(async () => (await bds.server()).tick >= spawnTick + 20, 'TaCZ draw delay elapsed');
    const beforeGun = await until(() => {
      const gun = observedGun(observer);
      return gun?.total > 0 && gun;
    }, 'loaded tacz:ak47 NBT received from BDS');
    if (nativeCombat) {
      const shooterTeam = target === red ? 'blue' : 'red';
      await proveNativeCombat({ client, bds, observer, victim, target, eye, startTick, spawnTick: observedSpawnTick, freshLog,
        match: () => until(() => withNativeMatchDb(server.serverDir, (db) => {
          const result = db.prepare('SELECT mode, winner_team, red_score, blue_score, mvp_uuid, mvp_name FROM match_history WHERE room_id = ?').get(room);
          if (!result) return false;
          assert.deepEqual([result.mode, result.winner_team, result.red_score, result.blue_score, result.mvp_name],
            ['td', shooterTeam, Number(shooterTeam === 'red'), Number(shooterTeam === 'blue'), player],
            'dedicated TDM persisted one winning kill credited to the real shooter');
          assert.ok(result.mvp_uuid, 'server persisted shooter identity');
          const after = nativePlayerStats(db, player).find((row) => row.uuid === result.mvp_uuid);
          const loser = nativePlayerStats(db, victimName)[0];
          if (!after || !loser) return false;
          const before = shooterStatsBefore.get(after.uuid);
          if (after.matches_played === (before?.matches_played ?? 0)) return false;
          assert.deepEqual([after.matches_played - (before?.matches_played ?? 0), after.kills - (before?.kills ?? 0),
            after.headshots - (before?.headshots ?? 0)], [1, 1, 1], 'authoritative shooter match/kill/headshot deltas');
          assert.equal(loser.deaths, 1, 'server credited one death to the fresh bot identity');
          return true;
        }), 'authoritative SQLite match score and headshot attribution', 8000),
      });
      return;
    }
    const hp = await until(() => Number.isFinite(victim.health) && victim.health > 0 && victim.health, 'enemy HP');
    const observed = [];
    const recordHealth = () => observed.push(victim.health);
    victim.bot.on('health', recordHealth);
    try {
      // Aim down sights to remove the pack's large hip-fire spread from this check.
      const ads = await client.button({ button: 'use', action: 'down' });
      assert.ok(ads.held.includes('use'));
      await until(async () => {
        const current = await client.world();
        return current.mouseGrabbed && current.tick >= ads.tick + 12;
      }, 'real TaCZ aim settled');
      // This virtual GameInput attack must traverse the real TaCZ mouse handler.
      // No /damage, custom packet injection, or server-side synthetic shot fallback.
      const fire = await client.button({ button: 'attack', action: 'click', holdTicks: 2 });
      assert.ok(Number.isFinite(fire.tick), 'BeDD applied the trigger at a real client tick');
      await until(() => (observedGun(observer)?.total ?? Infinity) < beforeGun.total,
        'authoritative ammunition consumption after a real TaCZ trigger', 5000);
      await until(() => observed.some((value) => Number.isFinite(value) && value < hp) || victim.health < hp,
        'authoritative enemy HP drop after that real TaCZ trigger', 5000);
    } finally {
      victim.bot.off('health', recordHealth);
      await client.call('release');
    }
  });
});
