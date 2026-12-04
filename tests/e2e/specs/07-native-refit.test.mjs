import assert from 'node:assert/strict';
import { createHash, randomBytes } from 'node:crypto';
import fs from 'node:fs/promises';
import path from 'node:path';
import { after, it } from 'node:test';
import { setTimeout as delay } from 'node:timers/promises';
import { execBeDDAsync } from '../lib/bedd-client.mjs';
import { BotSwarm, stripMcFormatting } from '../lib/bot-swarm.mjs';
import {
  attachRealClientObserver, ensureFixtureSurvival, launchRealClient, realClientCommand, startRealClientServer, waitForGameplay, waitForRealUi,
} from '../lib/real-client.mjs';

// Use a stopped, disposable loopback BDS and client clone, not a player's live profile.
// Pin both tacz.dll files to the hashes from ONE approved rev4 patched source revision
// (see compat/tacz/README.md). Both manifests still say 1.2.0-beta.1 on stock TaCZ.
// GameMOD must already allow native refit on this exact host; this test never enables/bypasses its gate.
// Fixture: protected, safe Overworld lobby spawn, living non-OP survival player, empty custom
// slot 1, vacant hotbar slot 0, form switching allowed, default TaCZ pack and Z key, first-person.
// The saved custom slot intentionally remains on the disposable server; do not reuse it unreset.
const enabled = process.env.E2E_NATIVE_REFIT === '1';
const gunId = 'tacz:ak47';
// ak47.json allows #tacz:scope_scope, scope_scope.json contains ACOG, and
// ak47_data.json has OEM stock only, no virtual Scope candidates.
const opticId = 'tacz:scope_acog_ta31';
const gunItem = 'tacz:modern_kinetic_gun';
const opticItem = 'tacz:attachment';
const sentinel = 'minecraft:brick';
const marker = 'gamemod_tacz_sandbox';
const session = 'gamemod_tacz_refit_session';
const token = 'gamemod_tacz_sandbox_item';
const editor = '配装工作台 · 方案 1';

async function until(check, label, timeoutMs = 12000) {
  const deadline = performance.now() + timeoutMs;
  do {
    const result = await check();
    if (result) return result;
    await delay(175);
  } while (performance.now() < deadline);
  throw new Error(`Timed out waiting for ${label}`);
}

async function requireCommand(executor, command) {
  const reply = await executor.command(command);
  assert.equal(reply.success, true, `${command}: ${reply.text}`);
  return reply;
}

async function list(args) {
  try {
    return await execBeDDAsync([...args, '--json'], { json: true, timeout: 30000 });
  } catch {
    // CLI diagnostics may contain endpoint credentials.
    throw new Error(`BeDD ${args.join(' ')} failed`);
  }
}

async function verifyDll(dir, variable) {
  const expected = process.env[variable]?.toLowerCase();
  assert.match(expected ?? '', /^[a-f0-9]{64}$/, `Set ${variable} to the approved paired patched TaCZ DLL SHA-256`);
  const file = path.join(dir, 'mods', 'tacz', 'tacz.dll');
  const actual = createHash('sha256').update(await fs.readFile(file)).digest('hex');
  assert.equal(actual, expected, `Pinned TaCZ binary at ${file}; a stock version-identical manifest is not evidence`);
  return actual;
}

function selector(name) {
  assert.match(name, /^[\p{L}\p{N} _.-]{1,32}$/u, 'safe real-client fixture name');
  return `@a[name="${name}"]`;
}

const nbtOf = (item) => item?.nbt?.value?.tag?.value ?? item?.nbt?.value;
const value = (tag, key) => tag?.[key]?.value;
const mounted = (gun) => value(gun, 'AttachmentSCOPE');
const opticNbt = (gun) => value(mounted(gun), 'tag');
const absentScope = (gun) => {
  const scope = mounted(gun);
  return scope === undefined || Object.keys(scope).length === 0
    || (value(scope, 'id') === 'minecraft:air' && value(scope, 'Count') === 0 && !value(scope, 'tag'));
};
const inv = (observation) => observation.bot.inventory.slots;
const looseOptics = (observation) => inv(observation).filter((item) => value(nbtOf(item), 'AttachmentId') === opticId);
const cleanInventory = (observation) => inv(observation).every((item) => ![marker, session, token].some((key) => key in (nbtOf(item) ?? {})));
const inventoryContents = (observation) => inv(observation).map((item) => item
  ? { name: item.name, type: item.type, count: item.count, metadata: item.metadata, nbt: item.nbt } : null);

function managedGun(observation) {
  const item = observation.bot.heldItem;
  const tag = nbtOf(item);
  return item?.count === 1 && value(tag, 'GunId') === gunId && value(tag, marker) === 1 && value(tag, token) === 'gun'
    && /^[a-f0-9]{32}$/.test(value(tag, session) ?? '') && !/^0+$/.test(value(tag, session)) && tag;
}

function assertPhysical(tag, sessionId, itemToken) {
  assert.equal(value(tag, 'AttachmentId'), opticId);
  assert.equal(value(tag, marker), 1);
  assert.equal(value(tag, session), sessionId);
  assert.equal(value(tag, token), itemToken, 'the physical source token moved, not a copy or a virtual OEM item');
  assert.ok([undefined, 0].includes(value(tag, 'VirtualOemAttachment')), 'optic must not be virtual OEM');
}

function buttonRef(view, label) {
  return stripMcFormatting(view).split(/\r?\n/).find((line) => line.includes(label) && /\bbutton\b/.test(line))
    ?.match(/\[(e\d+)\]/)?.[1];
}

async function clickButton(client, label) {
  const ui = await waitForRealUi(client, (view) => buttonRef(view, label), `BeDD Form button ${label}`);
  await client.ui({ action: 'click', ref: buttonRef(ui.view, label) });
}

async function openEditor(client, observer) {
  await realClientCommand(observer, '/game loadout');
  await waitForRealUi(client, (view) => view.includes('武器配装中心'), 'GameMOD loadout form');
  await clickButton(client, '[方案 1]');
  const slot = await waitForRealUi(client, (view) => view.includes(editor) || buttonRef(view, '进入配装工作台编辑'), 'custom slot 1');
  if (!slot.view.includes(editor)) await clickButton(client, '进入配装工作台编辑');
  return waitForRealUi(client, (view) => view.includes(editor), 'custom slot 1 editor');
}

async function closeForm(client) {
  await client.call('key', { key: 'ESC' });
  await waitForGameplay(client);
}

// The pinned upstream RefitScreen.cpp draws its controls directly, not as JsonUI widgets.
// `ui` can see only the scaffold (ModalScene.cpp's CommonDialog "TACZ"). Use public BeDD
// virtual GameInput `key` and `mouse`, not raw protocol messages or private mouse injection.
// Positive proof requires both fresh render/selection observations and actual server inventory updates.
async function logMark(file) {
  const { size, ino } = await fs.stat(file);
  return { size, ino };
}

async function logSince(file, mark) {
  const fd = await fs.open(file, 'r');
  try {
    const { size, ino } = await fd.stat();
    assert.ok(ino === mark.ino && size >= mark.size, 'native client log was replaced during the owned run');
    assert.ok(size - mark.size <= 2 * 1024 * 1024, 'unexpected client log growth during native refit');
    const data = Buffer.alloc(size - mark.size);
    const { bytesRead } = await fd.read(data, 0, data.length, mark.size);
    return data.toString('utf8', 0, bytesRead);
  } finally {
    await fd.close();
  }
}

async function openNative(client, file) {
  const hud = await waitForGameplay(client);
  const mark = await logMark(file);
  await client.call('key', { key: 'Z' });
  const native = await until(async () => {
    const log = await logSince(file, mark);
    const refused = log.match(/\[refit\] open refused:[^\r\n]+/);
    assert.ok(!refused, refused?.[0]);
    const opened = log.search(/\[refit\] opened n=\d+ screen=.+ gun=tacz:ak47 slot=0\b/);
    if (opened < 0) return false;
    const world = await client.world();
    if (!world.inLevel || !world.player || world.mouseGrabbed || world.topScreen === hud.topScreen) return false;
    const rendered = log.slice(opened).match(/\[refit-render\][^\r\n]*drawn=[1-9]\d*\b[^\r\n]*gui=([\d.]+)x([\d.]+)/);
    const in3D = /\[refit-view\] frames=[1-9]\d* open=true [^\r\n]*handsHidden=true gun=tacz:ak47\b/.test(log.slice(opened));
    return rendered && in3D && { screen: world.topScreen, width: Number(rendered[1]), height: Number(rendered[2]), mark };
  }, 'TaCZ refit modal AND AK-47 3D renderer after public BeDD key Z (default binding, first-person)');
  const { client: pixels, modes } = await client.ping();
  assert.ok(modes?.input?.includes('mouse'), 'public BeDD mouse input is unavailable');
  assert.ok(pixels?.w > 0 && pixels.h > 0 && native.width > 0 && native.height > 0, 'positive viewport dimensions');
  const scale = pixels.w / native.width;
  assert.ok(Math.abs(native.height * scale - pixels.h) <= 2 * scale, 'TaCZ GUI and BeDD client dimensions must share a uniform scale');
  return { ...native, pixels, scale };
}

async function clickNative(client, native, target) {
  const world = await client.world();
  assert.ok(world.inLevel && world.player?.slot === 0 && !world.mouseGrabbed && world.topScreen === native.screen,
    'native modal must still be safely on top before virtual click');
  const { client: pixels } = await client.ping();
  assert.deepEqual(pixels, native.pixels, 'client viewport changed while native refit was open');
  // RefitScreenModel.h layout(): SCOPE is slot index 0; first list entry shares its x.
  // Upstream converts input pixels to GUI units before hit-testing the center of these rectangles.
  const k = Math.min(1, native.width / 120, native.height / 204);
  const snap = (n) => Math.floor(n + 0.001);
  const step = snap(18 * k);
  const column = Math.max(snap(native.width - 30 * k), step * 5);
  const top = snap(10 * k);
  const unload = snap(8 * k);
  assert.ok(step >= 8 && unload >= 4, 'refit viewport is too small to target safely');
  const centers = {
    scope: [column + step / 2, top + step / 2],
    entry: [column + step / 2, snap(50 * k) + step / 2],
    unload: [column + snap(5 * k) + unload / 2, top + step + snap(2 * k) + unload / 2],
  };
  const [x, y] = centers[target].map((p) => Math.round(p * native.scale));
  assert.ok(x > 0 && x < pixels.w && y > 0 && y < pixels.h, 'computed hit is inside the client area');
  await client.call('mouse', { action: 'click', button: 'left', x, y });
}

async function chooseScope(client, native, file) {
  await clickNative(client, native, 'scope');
  await until(async () => /\[refit-view\] view -1 -> 0 gun=tacz:ak47\b/.test(await logSince(file, native.mark)),
    'native Scope selection through public BeDD mouse (3D view index 0)');
}

async function closeNative(client, native, file, expectedOperation) {
  await client.call('key', { key: 'ESC' });
  await waitForGameplay(client);
  // Counters are process-wide and cumulative, so match fresh post-open closure and
  // the known single install (then one unload for the cancel path) in this run.
  const result = await until(async () => (await logSince(file, native.mark))
    .match(/\[refit\] closed n=\d+ reason=escape installs=(\d+) unloads=(\d+) results=success:(\d+) refused:(\d+) nospace:(\d+) stale:(\d+) error:(\d+) timeouts=(\d+)/),
  'native modal ESC close with refit result counters');
  assert.deepEqual(result.slice(1).map(Number), expectedOperation === 'install'
    ? [1, 0, 1, 0, 0, 0, 0, 0] : [1, 1, 2, 0, 0, 0, 0, 0], 'native TaCZ received success, not merely a UI input acknowledgement');
}

let server, game, observer, swarm, admin, fixtureTarget;
let adminOp = false;
let needsCancel = false;
let sentinelAdded = false;
let restoreMode;
const registered = [];

after(async () => {
  const errors = [];
  async function attempt(action) {
    try { await action(); } catch (error) { errors.push(error); }
  }
  if (observer && needsCancel) {
    // Avoid gameplay actions if this is no longer our modal. The real-client leave path
    // retains a durable snapshot if the command cannot recover a still-open screen.
    await attempt(async () => {
      const world = await game.client.world();
      if (world.inLevel && world.player && !world.mouseGrabbed) await game.client.call('key', { key: 'ESC' });
      await waitForGameplay(game.client);
      await realClientCommand(observer, '/game gunsmith cancel');
      needsCancel = false;
    });
  }
  // Remove the sentinel only after recovery, never clear an inventory with an active snapshot.
  if (observer && sentinelAdded && !needsCancel) await attempt(async () => {
    const hasSentinel = `${fixtureTarget.slice(0, -1)},hasitem={item=${sentinel},location=slot.hotbar,slot=0,quantity=3}]`;
    await requireCommand(server.client, `replaceitem entity ${hasSentinel} slot.hotbar 0 air`);
  });
  if (server) {
    if (restoreMode && !needsCancel) await attempt(restoreMode);
    if (adminOp) await attempt(() => requireCommand(server.client, `deop "${admin}"`));
    for (const id of registered.reverse()) await attempt(() => requireCommand(server.client, `game armory remove ${id}`));
  }
  if (swarm) await attempt(() => swarm.quitAll());
  if (observer) await attempt(() => observer.close());
  if (game) await attempt(() => game.stop());
  if (server) await attempt(() => server.stop());
  if (errors.length) throw new AggregateError(errors, 'Managed native refit cleanup failed');
}, { timeout: 120000 });

it('07-native-refit: native TaCZ installs a physical ACOG, saves it, and restores the real inventory', {
  skip: enabled ? false : 'Set E2E_NATIVE_REFIT=1 with an approved paired TaCZ provider/client and disposable fixtures',
  timeout: 480000,
}, async () => {
  const slot = Number(process.env.E2E_REAL_CLIENT_SLOT ?? '1');
  assert.ok(Number.isSafeInteger(slot) && slot > 0, 'E2E_REAL_CLIENT_SLOT must be a positive integer');
  assert.ok(process.env.BEDD_INSTANCES_DIR, 'set BEDD_INSTANCES_DIR to the dedicated BeDD E2E clone root');
  const serverName = process.env.E2E_SERVER_NAME ?? 'tacz-e2e';
  const setup = (await list(['server', 'list'])).find((entry) => entry.name === serverName);
  assert.ok(setup?.dir && !setup.running && setup.loopbackOnly === true, 'select a stopped disposable loopback BDS');
  const instance = (await list(['instance', 'list'])).find((entry) => entry.slot === slot && entry.gameVersion === '1.26.60.05');
  assert.ok(instance?.dir, 'stage the matching dedicated BeDD client clone');
  const [serverDir, clientDir, instanceRoot] = await Promise.all([
    fs.realpath(setup.dir), fs.realpath(instance.dir), fs.realpath(process.env.BEDD_INSTANCES_DIR),
  ]);
  const instanceRel = path.relative(instanceRoot, clientDir);
  assert.ok(instanceRel && !instanceRel.startsWith('..') && !path.isAbsolute(instanceRel), 'client is inside the dedicated clone root');
  const [serverHash, clientHash] = await Promise.all([
    verifyDll(serverDir, 'E2E_NATIVE_REFIT_SERVER_SHA256'), verifyDll(clientDir, 'E2E_NATIVE_REFIT_CLIENT_SHA256'),
  ]);
  assert.notEqual(serverHash, clientHash, 'stage the distinct provider and client builds of the same managed-refit patch revision');
  const configFile = path.join(serverDir, 'mods', 'GameMOD-Tacz', 'config', 'config.json');
  const config = JSON.parse(await fs.readFile(configFile, 'utf8'));
  const { configured, protectLobby, spawn: lobby } = config.globalLobby ?? {};
  assert.ok(configured && protectLobby && lobby?.dimension === 0 && [lobby.x, lobby.y, lobby.z].every(Number.isFinite),
    'Provide a safe protected Overworld lobby first: set its spawn with /game setlobby as an admin, confirm globalLobby.protectLobby');
  const clientLog = path.join(clientDir, 'logs', 'latest.log');

  server = await startRealClientServer(serverName);
  assert.equal(await fs.realpath(server.serverDir), serverDir, 'owned server must match preflight');
  const bds = server.client;
  const mods = (await requireCommand(bds, 'll list')).text.toLowerCase();
  for (const mod of ['gamemod-tacz', 'tacz', 'hologramlib']) assert.ok(mods.includes(mod), `BDS must load ${mod}`);
  assert.deepEqual((await bds.server()).players, [], 'test owns the server and client slot exclusively');
  game = await launchRealClient({ slot });
  let client = game.client;
  const clientConfig = JSON.parse(await fs.readFile(path.join(clientDir, 'mods', 'tacz', 'config', 'client_config.json'), 'utf8'));
  assert.equal(clientConfig.refit_key ?? 'Z', 'Z', 'the dedicated TaCZ clone must use default refit key Z');
  const join = () => client.join({ host: '127.0.0.1', port: server.port, wait: true, timeoutMs: 60000 });
  assert.equal((await join()).joined, true, 'native client joined the disposable loopback BDS');
  await waitForGameplay(client);
  observer = await attachRealClientObserver(game.pid);
  const player = await until(async () => {
    const { players } = await bds.server();
    assert.ok(players.length <= 1, 'no other player may use the disposable fixture');
    return players[0]?.name;
  }, 'single real BDS player');
  fixtureTarget = selector(player);
  restoreMode = await ensureFixtureSurvival(bds, fixtureTarget);
  const nonOp = await observer.bot._bedrock.commands.request('/game armory list', { timeout: 8000 });
  assert.equal(nonOp.success_count, 0, 'use a non-OP real player (the test never changes real-player permissions)');
  await requireCommand(bds, `execute in overworld run tp ${fixtureTarget} ${lobby.x} ${lobby.y} ${lobby.z}`);
  await until(async () => {
    const world = await client.world();
    const eye = world.player?.eye;
    return eye && world.mouseGrabbed && Math.hypot(eye.x - lobby.x, eye.y - 1.62 - lobby.y, eye.z - lobby.z) < 2;
  }, 'real survival player at the configured Overworld lobby spawn');
  // Hard failure on denial (including disabled config, unapproved host or incompatible client).
  await realClientCommand(observer, '/game gunsmith');

  const suffix = randomBytes(4).toString('hex');
  const gunBase = `e2e_refit_ak_${suffix}`;
  const opticBase = `e2e_refit_acog_${suffix}`;
  admin = `E2ER${suffix}`;
  swarm = new BotSwarm({ host: '127.0.0.1', port: server.port });
  const source = await swarm.spawn(admin, { respawn: false });
  assert.deepEqual(source.inventoryItems, [], 'fresh admin bot starts empty');
  await requireCommand(bds, `op "${admin}"`);
  adminOp = true;
  const existing = (await requireCommand(source, 'game armory list attachment')).text;
  assert.ok(!/\[attachment\](?! \(已禁用\))/.test(stripMcFormatting(existing)),
    'use an isolated armory with no enabled attachments, so the one physical Scope candidate is unambiguous');
  await requireCommand(source, `tacz give gun ${gunId}`);
  await until(() => value(nbtOf(source.bot.heldItem), 'GunId') === gunId, 'admin holding authentic TaCZ AK-47');
  await requireCommand(source, `game armory add primary ${gunBase} ${gunBase} --bare --ammo tacz:762x39`);
  registered.push(gunBase);
  await requireCommand(bds, `clear "${admin}"`);
  await requireCommand(source, `tacz give attachment ${opticId}`);
  await until(() => value(nbtOf(source.bot.heldItem), 'AttachmentId') === opticId, 'admin holding the authentic physical ACOG');
  await requireCommand(source, `game armory add attachment ${opticBase} ${opticBase} --slot scope`);
  registered.push(opticBase);
  await requireCommand(bds, `deop "${admin}"`);
  adminOp = false;
  await requireCommand(bds, `clear "${admin}"`);
  await swarm.quitAll();
  swarm = undefined;

  await client.slot(0);
  await until(() => observer.bot.inventory?.slots && observer.bot.quickBarSlot === 0, 'real mirrored hotbar slot 0');
  if (process.env.E2E_NATIVE_REFIT_RESET_SENTINEL === '1') {
    const previousSentinel = `${fixtureTarget.slice(0, -1)},hasitem={item=${sentinel},location=slot.hotbar,slot=0,quantity=3}]`;
    if ((await bds.command(`testfor ${previousSentinel}`)).success) {
      await requireCommand(bds, `replaceitem entity ${previousSentinel} slot.hotbar 0 air`);
      await until(() => observer.bot.heldItem == null, 'clear the approved previous fixture sentinel');
    }
  }
  assert.equal(observer.bot.heldItem, null, 'hotbar slot 0 must be vacant; do not overwrite a live inventory item');
  assert.ok(cleanInventory(observer), 'no session items before fixture');
  const beforeFixture = inventoryContents(observer);
  // keep protects even if the passive inventory mirror had a stale empty slot.
  await requireCommand(bds, `replaceitem entity ${fixtureTarget} slot.hotbar 0 keep ${sentinel} 3`);
  sentinelAdded = true;
  const originalMatches = () => observer.bot.heldItem?.name === 'brick' && observer.bot.heldItem.count === 3;
  await until(originalMatches, 'server-issued brick sentinel in the real client’s hand');
  const original = inventoryContents(observer);
  const hasSentinel = `${fixtureTarget.slice(0, -1)},hasitem={item=${sentinel},location=slot.hotbar,slot=0,quantity=3}]`;

  await realClientCommand(observer, '/game ui form');
  const empty = await openEditor(client, observer);
  const emptyEditor = stripMcFormatting(empty.view);
  for (const label of ['主武器', '副武器', '近战', '战术']) {
    assert.match(emptyEditor, new RegExp(`${label}:\\s*未选择`), 'reserve a blank real-player custom slot 1');
  }
  assert.match(emptyEditor, /来源:\s*裸枪自由配装/, 'do not overwrite a cloned custom slot');
  await clickButton(client, '选择 / 更换主武器');
  await waitForRealUi(client, (view) => view.includes('选择主武器'), 'primary armory picker');
  for (let page = 0; ; page++) {
    const options = await waitForRealUi(client, (view) => view.includes('选择主武器'), 'primary armory picker page');
    if (buttonRef(options.view, gunBase)) break;
    assert.ok(page < 20 && buttonRef(options.view, '下一页'), `registered primary ${gunBase} missing from picker`);
    const old = options.view;
    await clickButton(client, '下一页');
    await waitForRealUi(client, (view) => view.includes('选择主武器') && view !== old, 'next armory page');
  }
  await clickButton(client, gunBase);
  const initial = await waitForRealUi(client, (view) => view.includes(editor) && view.includes(gunBase), 'real slot 1 with the fixture AK-47');
  assert.ok(buttonRef(initial.view, '进入 3D 原生改枪沙盒 (主武器)'), 'GameMOD must expose the gated native refit action');
  assert.ok(!initial.view.includes(opticBase), 'the optics fixture is not preinstalled');
  await closeForm(client);

  async function enter() {
    await realClientCommand(observer, '/game gunsmith enter 1 primary');
    needsCancel = true;
    // The restore path doesn't promise to preserve the selected slot. Set it with
    // BeDD, not by writing observer inventory or sending raw equipment packets.
    await client.slot(0);
    const gun = await until(() => managedGun(observer), 'incoming managed AK-47 custom NBT on the real player');
    assert.deepEqual(['GunCurrentAmmoCount', 'HasBulletInBarrel', 'minecraft:item_lock'].map((key) => value(gun, key)),
      [0, 0, 1], 'issued gun is inert and slot-locked');
    assert.ok(!inv(observer).some((i) => i?.name === 'brick' && i.count === 3), 'ordinary fixture was escrowed, not carried into the sandbox');
    return value(gun, session);
  }
  function assertMounted(gun, sessionId, itemToken) {
    assert.deepEqual([value(mounted(gun), 'id'), value(mounted(gun), 'Count')], [opticItem, 1]);
    assertPhysical(opticNbt(gun), sessionId, itemToken);
  }
  async function restored() {
    await client.slot(0);
    await until(() => originalMatches() && cleanInventory(observer), 'restored real held item and no loose managed items');
    await requireCommand(bds, `testfor ${hasSentinel}`);
    assert.deepEqual(inventoryContents(observer), original, 'original inventory slot-for-slot after sandbox exit');
  }
  async function expectSavedEditor() {
    const ui = await openEditor(client, observer);
    assert.ok(stripMcFormatting(ui.view).includes(`瞄具:${opticBase}`), 'the live slot 1 editor reports the saved Scope whitelist optic');
    await closeForm(client);
  }

  const sessionId = await enter();
  assert.ok(absentScope(managedGun(observer)), 'before refit the incoming AK-47 has no optic');
  const loose = await until(() => looseOptics(observer).length === 1 && looseOptics(observer)[0], 'one physical issued ACOG');
  assert.equal(loose.count, 1);
  assert.equal(loose.slot, 37, 'sole attachment is seeded in Bedrock hotbar 1 (Bedboo Java mirror slot 37)');
  assertPhysical(nbtOf(loose), sessionId, 'attachment:1');
  const native = await openNative(client, clientLog);
  await chooseScope(client, native, clientLog);
  await clickNative(client, native, 'entry');
  const fitted = await until(() => {
    const gun = managedGun(observer);
    return value(opticNbt(gun), 'AttachmentId') === opticId && looseOptics(observer).length === 0 && gun;
  }, 'native UI physical install: mounted ACOG in incoming NBT and no surviving loose copy');
  assert.equal(value(fitted, session), sessionId);
  assertMounted(fitted, sessionId, 'attachment:1');
  await closeNative(client, native, clientLog, 'install');
  await realClientCommand(observer, '/game gunsmith save');
  needsCancel = false;
  await restored();
  await expectSavedEditor();

  const cancelSession = await enter();
  assert.notEqual(cancelSession, sessionId, 'new session, not cached sandbox state');
  assertMounted(managedGun(observer), cancelSession, 'installed:0');
  const cancelNative = await openNative(client, clientLog);
  await chooseScope(client, cancelNative, clientLog);
  await clickNative(client, cancelNative, 'unload');
  const returned = await until(() => {
    const gun = managedGun(observer);
    return gun && absentScope(gun) && looseOptics(observer).find((item) => value(nbtOf(item), token) === 'installed:0');
  }, 'native unload returns the very same mounted physical item to real inventory');
  assert.equal(returned.count, 1);
  assertPhysical(nbtOf(returned), cancelSession, 'installed:0');
  assert.equal(looseOptics(observer).filter((item) => value(nbtOf(item), token) === 'installed:0').length, 1,
    'the unloaded source token is conserved exactly once');
  await closeNative(client, cancelNative, clientLog, 'unload');
  await realClientCommand(observer, '/game gunsmith cancel');
  needsCancel = false;
  await restored();

  const disconnectSession = await enter();
  assert.notEqual(disconnectSession, cancelSession);
  assertMounted(managedGun(observer), disconnectSession, 'installed:0');
  // Inspect (never mutate) the durable snapshot: this distinguishes reconnect recovery
  // from a sandbox that had already auto-cancelled before the connection actually closed.
  const { DatabaseSync } = await import('node:sqlite');
  const snapshotRows = () => {
    const db = new DatabaseSync(path.join(serverDir, 'mods', 'GameMOD-Tacz', 'data', 'game.sqlite3'), { readOnly: true });
    try {
      return db.prepare('SELECT uuid, state, context_type FROM player_snapshots WHERE player_name = ?').all(player);
    } finally {
      db.close();
    }
  };
  const [snapshot, ...others] = snapshotRows();
  assert.deepEqual(others, []);
  assert.equal(snapshot?.state, 'ACTIVE');
  assert.equal(snapshot.context_type, 'gunsmith');
  await observer.close();
  observer = undefined;
  // Public BeDD native Save & Quit, not a spoofed disconnect or sleep in lieu of checking BDS.
  const left = await client.call('join', { host: null, wait: true, timeoutMs: 60000 }, { timeoutMs: 70000 });
  assert.equal(left.left, true, 'client left with a sandbox snapshot still active');
  await until(async () => (await bds.server()).players.length === 0, 'BDS saw real disconnect');
  assert.deepEqual(snapshotRows(), [snapshot], 'the disconnected real player still owns the durable ACTIVE snapshot');

  // LeviLamina can lose its custom-packet registration on a second join in the
  // same process. Cold-start the same dedicated clone, while leaving this BDS and
  // the disconnected player's durable snapshot intact.
  const firstPid = game.pid;
  await game.stop();
  game = undefined;
  await verifyDll(clientDir, 'E2E_NATIVE_REFIT_CLIENT_SHA256');
  game = await launchRealClient({ slot });
  assert.notEqual(game.pid, firstPid, 'recovery must use a fresh Bedrock process');
  client = game.client;
  assert.deepEqual(snapshotRows(), [snapshot], 'the ACTIVE snapshot survives the client process restart');
  assert.equal((await join()).joined, true, 'fresh real client process rejoined the same BDS');
  await waitForGameplay(client);
  assert.deepEqual((await bds.server()).players.map((entry) => entry.name), [player], 'same real identity resumes');
  observer = await attachRealClientObserver(game.pid);
  await restored();
  assert.deepEqual(snapshotRows(), [], 'rejoin consumed the recovery snapshot after restoring the original');
  needsCancel = false;
  await expectSavedEditor();
  await realClientCommand(observer, '/game gunsmith');
  await requireCommand(bds, `replaceitem entity ${hasSentinel} slot.hotbar 0 air`);
  sentinelAdded = false;
  await until(() => observer.bot.heldItem === null, 'remove only the controlled hotbar fixture');
  assert.deepEqual(inventoryContents(observer), beforeFixture, 'disposable player inventory before and after the test fixture');
});
