import assert from 'node:assert/strict';
import { createHash, randomBytes } from 'node:crypto';
import fs from 'node:fs/promises';
import path from 'node:path';
import { after, it } from 'node:test';
import { setTimeout as delay } from 'node:timers/promises';
import { BotSwarm, stripMcFormatting } from '../lib/bot-swarm.mjs';
import {
  attachRealClientObserver, ensureFixtureSurvival, launchRealClient, realClientCommand, startRealClientServer, waitForGameplay, waitForRealUi,
} from '../lib/real-client.mjs';

const enabled = process.env.E2E_CONTAINER_PREVIEW === '1';
const gunItem = 'tacz:modern_kinetic_gun';
const gunId = 'tacz:ak47';
const officialHolo = '54682669511ff265eda0e03a9e271b77582b883e64f00cbe5a99f84a1aa49269';

function previewItems(packet) {
  const nbt = packet.nbt?.value ?? packet.nbt;
  return nbt?.Items?.value?.value ?? [];
}
// Reserve this open-air site in the disposable Overworld. All coordinates are in one chunk,
// and the viewer is beyond vanilla chest reach. Keep this separate from other suites' ranges.
const chest = { x: 438, y: 300, z: 438 };
const adminStand = { x: 436, y: 300, z: 438 };
const viewerStand = { x: 445, y: 300, z: 438 };
const xyz = ({ x, y, z }) => `${x} ${y} ${z}`;
const feet = ({ x, y, z }) => ({ x: x + 0.5, y, z: z + 0.5 });
const above = ({ x, y, z }) => ({ x, y: y + 1, z });
const below = ({ x, y, z }) => ({ x, y: y - 1, z });
const sameBlock = (a, b) => a?.x === b.x && a.y === b.y && a.z === b.z;
const near = (a, b) => a && Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z) < 0.75;
const inOverworld = (command) => `execute in overworld run ${command}`;

async function until(check, label, timeoutMs = 15000) {
  const deadline = performance.now() + timeoutMs;
  do {
    const result = await check();
    if (result) return result;
    await delay(150);
  } while (performance.now() < deadline);
  throw new Error(`Timed out waiting for ${label}`);
}

async function command(executor, text) {
  const reply = await executor.command(text);
  assert.equal(reply.success, true, `${text}: ${reply.text}`);
  return reply.text;
}

function selectPlayer(name) {
  assert.match(name, /^[\p{L}\p{N} _.-]{1,32}$/u, 'safe disposable real-client gamertag');
  return `@a[name="${name}"]`;
}

function outputText(reply) {
  return stripMcFormatting((reply.output ?? []).map((entry) => typeof entry === 'string' ? entry
    : [entry.message_id, ...(entry.parameters ?? [])].filter(Boolean).join(' ')).join('\n'));
}

function inventory(bot) {
  return bot.inventory.slots.map((item) => item ? stack(item) : null);
}

function stack(item) {
  // Stack network IDs belong to a specific window; compare the item data, not those IDs.
  return { type: item.type, count: item.count, metadata: item.metadata, nbt: structuredClone(item.nbt) };
}

function gun(bot, item) {
  if (!item || bot._bedrock.ids.itemName(item.type) !== gunItem) return null;
  const root = item.nbt?.value;
  const tag = root?.tag?.value ?? root;
  if (tag?.GunId?.value !== gunId) return null;
  assert.ok(Number.isInteger(tag.GunCurrentAmmoCount?.value), 'authentic gun NBT contains magazine ammunition');
  assert.ok([0, 1].includes(tag.HasBulletInBarrel?.value), 'authentic gun NBT contains chamber state');
  assert.equal(item.count, 1, 'one native gun stack');
  return item;
}

function buttonRef(view, label) {
  return stripMcFormatting(view).split(/\r?\n/).find((line) => line.includes(label) && /\bbutton\b/.test(line))
    ?.match(/\[(e\d+)\]/)?.[1];
}

async function clickButton(client, label) {
  const ui = await waitForRealUi(client, (view) => buttonRef(view, label), `GameMOD Form button ${label}`);
  await client.ui({ action: 'click', ref: buttonRef(ui.view, label) });
}

let server;
let game;
let observer;
let swarm;
let admin;
let adminOp = false;
let gunGranted = false;
let kit;
let area;
let previousPose;
let previousStyle;
let restoreMode;
const placed = [];

after(async () => {
  const errors = [];
  const attempt = async (fn) => { try { await fn(); } catch (error) { errors.push(error); } };
  if (observer && (previousStyle || previousPose)) await attempt(async () => {
    const world = await game.client.world();
    if (world.inLevel && !world.mouseGrabbed) await game.client.call('key', { key: 'ESC' });
    await waitForGameplay(game.client);
  });
  if (previousStyle) await attempt(() => realClientCommand(observer, `/game ui ${previousStyle}`));
  if (previousPose) await attempt(() => command(server.client, inOverworld(`tp ${previousPose}`)));
  if (restoreMode) await attempt(restoreMode);
  if (kit) await attempt(() => command(server.client, `game kit delete ${kit}`));
  if (adminOp) await attempt(() => command(server.client, `deop "${admin}"`));
  if (gunGranted && swarm?.get(admin)?.inventoryItems.length) {
    // A fixture failure may leave the granted item with the fresh admin.
    await attempt(() => command(server.client, `clear "${admin}" ${gunItem}`));
  }
  if (swarm) await attempt(() => swarm.quitAll());
  if (observer) await attempt(() => observer.close());
  if (game) await attempt(() => game.stop());
  if (server) {
    for (const { pos, block } of placed.reverse()) {
      await attempt(() => command(server.client,
        `execute in overworld if block ${xyz(pos)} ${block} run setblock ${xyz(pos)} minecraft:air`));
    }
    if (area) await attempt(() => command(server.client, inOverworld(`tickingarea remove ${area}`)));
    await attempt(() => server.stop());
  }
  if (errors.length) throw new AggregateError(errors, 'container preview E2E cleanup failed');
}, { timeout: 120000 });

it('08-container-preview: official HologramLib shows an AK-47 summary without moving stock', {
  skip: enabled ? false : 'Set E2E_CONTAINER_PREVIEW=1 with a stopped disposable BDS and real BeDD client clone',
  timeout: 420000,
}, async () => {
  const slot = Number(process.env.E2E_REAL_CLIENT_SLOT ?? '1');
  assert.ok(Number.isSafeInteger(slot) && slot > 0, 'E2E_REAL_CLIENT_SLOT must be a positive integer');
  assert.ok(process.env.BEDD_INSTANCES_DIR, 'set BEDD_INSTANCES_DIR to the dedicated BeDD E2E clone root');
  server = await startRealClientServer(process.env.E2E_SERVER_NAME ?? 'tacz-e2e');
  const bds = server.client;
  const mods = (await command(bds, 'll list')).toLowerCase();
  for (const mod of ['gamemod-tacz', 'tacz', 'hologramlib']) assert.ok(mods.includes(mod), `BDS must load ${mod}`);
  const holoDll = await fs.readFile(path.join(server.serverDir, 'mods', 'HologramLib', 'HologramLib.dll'));
  assert.equal(createHash('sha256').update(holoDll).digest('hex'), officialHolo, 'load the official v26.60.8 DLL, not the GameMOD replacement');
  const config = JSON.parse(await fs.readFile(path.join(server.serverDir, 'mods', 'GameMOD-Tacz', 'config', 'config.json'), 'utf8'));
  assert.notEqual(config.hologramLib?.enableContainerPreview, false, 'enable the HologramLib container preview');
  assert.notEqual(config.ui?.allowPlayerSwitchStyle, false, 'enable the GameMOD form preference command');
  assert.deepEqual((await bds.server()).players, [], 'use a dedicated BDS with no other players');

  game = await launchRealClient({ slot });
  const client = game.client;
  const joined = await client.join({ host: '127.0.0.1', port: server.port, wait: true, timeoutMs: 60000 });
  assert.equal(joined.joined, true, 'real BeDD client joined the dedicated BDS');
  await waitForGameplay(client);
  observer = await attachRealClientObserver(game.pid);
  const viewer = await until(async () => {
    const { players } = await bds.server();
    assert.ok(players.length <= 1, 'no other players may join the disposable BDS');
    return players[0]?.name;
  }, 'the BDS real client');
  const viewerTarget = selectPlayer(viewer);
  const request = (text) => observer.bot._bedrock.commands.request(text, { timeout: 8000 });
  const notOp = await request('/game kit list');
  assert.equal(notOp.success_count, 0, 'viewer must be non-OP (the test never changes real-player permissions)');
  assert.match(outputText(notOp), /需要 OP 权限/);
  restoreMode = await ensureFixtureSurvival(bds, viewerTarget);
  assert.equal(observer.bot.game.dimension, 'overworld', 'disposable viewer must start in Overworld survival');
  const initial = await client.world();
  const { eye, rot } = initial.player;
  assert.ok([eye.x, eye.y, eye.z, rot.yaw, rot.pitch].every(Number.isFinite), 'real viewer pose');
  const pose = `${viewerTarget} ${eye.x} ${eye.y - 1.62} ${eye.z} ${rot.yaw} ${rot.pitch}`;

  const suffix = randomBytes(4).toString('hex');
  const testArea = `e2e_preview_${suffix}`;
  const testKit = `e2e_preview_${suffix}`;
  const kitName = `E2E_Chest_Preview_${suffix}`;
  admin = `E2EP${suffix}`;
  await command(bds, inOverworld(`tickingarea add 432 299 432 447 302 447 ${testArea} true`));
  area = testArea;
  const air = [chest, above(chest), below(adminStand), adminStand, above(adminStand), below(viewerStand), viewerStand, above(viewerStand)];
  // Check the aim corridor and nearby blocks too (an adjacent chest would turn this into a double chest).
  for (const [x, z] of [[437, 438], [439, 438], [438, 437], [438, 439]]) air.push({ x, y: chest.y, z });
  air.push({ x: 437, y: chest.y + 1, z: chest.z });
  await until(async () => (await bds.command(inOverworld('testforblock 442 301 438 minecraft:air'))).success,
    'reserved air chunk loaded (432..447, y=299..302, z=432..447)');
  for (const pos of air) await command(bds, inOverworld(`testforblock ${xyz(pos)} minecraft:air`));
  for (const [pos, block] of [[below(adminStand), 'minecraft:glass'], [below(viewerStand), 'minecraft:glass'], [chest, 'minecraft:chest']]) {
    await command(bds, inOverworld(`setblock ${xyz(pos)} ${block} keep`));
    placed.push({ pos, block });
  }
  await command(bds, inOverworld(`tp ${viewerTarget} ${xyz(feet(viewerStand))} 0 0`));
  previousPose = pose;
  await until(async () => {
    const w = await client.world();
    const p = w.player?.eye;
    return w.mouseGrabbed && p && near({ ...p, y: p.y - 1.62 }, feet(viewerStand));
  }, 'real viewer at the isolated platform, beyond physical chest reach');
  const hud = (await waitForGameplay(client)).topScreen;
  assert.ok(hud, 'record the real gameplay screen');
  const original = inventory(observer.bot);

  // Only a fresh offline fixture bot is made OP. Its public Bedboo inventory APIs place the real
  // TaCZ item into a vanilla container; no fixture synthesizes custom item IDs/NBT or writes kit JSON.
  swarm = new BotSwarm({ host: '127.0.0.1', port: server.port });
  const source = await swarm.spawn(admin, { respawn: false });
  assert.deepEqual(source.inventoryItems, [], 'fresh fixture admin starts empty');
  await command(bds, inOverworld(`tp ${selectPlayer(admin)} ${xyz(feet(adminStand))} -90 0`));
  await until(() => near(source.position, feet(adminStand)), 'fixture admin reached the reserved platform');
  await command(bds, `op "${admin}"`);
  adminOp = true;
  const Vec3 = source.position.constructor;
  const chestPos = new Vec3(chest.x, chest.y, chest.z);
  const nativeChest = async () => {
    const block = await until(() => {
      const mirror = source.bot.blockAt(chestPos);
      return mirror?.name === 'chest' && mirror;
    }, 'fixture admin received the real vanilla chest block');
    const window = await source.bot.openChest(block, new Vec3(-1, 0, 0));
    assert.ok(sameBlock(window.bedrock?.coordinates, chest), 'native chest window anchored to fixture block');
    assert.equal(window.inventoryStart, 27, 'fixture must be a vanilla single chest');
    return window;
  };
  await command(source, `tacz give gun ${gunId}`);
  gunGranted = true;
  const held = await until(() => gun(source.bot, source.bot.inventory.slots[36]), 'admin received authentic TaCZ AK-47 in hotbar 0');
  const expected = stack(held);
  const seed = await nativeChest();
  assert.equal(seed.containerItems().length, 0, 'fresh fixture chest is empty');
  await source.bot.moveSlotItem(seed.inventoryStart + 27, 0);
  assert.deepEqual(stack(await until(() => gun(source.bot, seed.slots[0]), 'authentic gun deposited into native chest slot 0')), expected);
  assert.equal(seed.containerItems().length, 1);
  assert.deepEqual(source.inventoryItems, [], 'admin no longer carries the deposited gun');
  await seed.close();
  await source.bot.lookAt(chestPos.offset(0.5, 0.5, 0.5));
  await command(source, `game kit create ${testKit} ${kitName} --from chest`);
  kit = testKit;
  await command(bds, `deop "${admin}"`);
  adminOp = false;

  const data = JSON.parse(await fs.readFile(path.join(server.serverDir, 'mods', 'GameMOD-Tacz', 'data', 'kits.json'), 'utf8'));
  const captured = data.kits.find((entry) => entry.id === kit);
  assert.ok(captured, 'kit persisted via the actual chest capture command');
  assert.deepEqual(captured.previewChestLoc, { dimension: 0, ...chest });
  assert.equal(captured.iconItemId, gunItem);
  assert.equal(captured.isDefault, false, 'do not replace any existing default kit');
  assert.equal(captured.items.length, 1);
  assert.equal(captured.items[0].hotbarSlot, 0);
  assert.ok(captured.items[0].rawItemNbtB64, 'GameMOD stored the serialized custom item');

  const ui = await request('/game ui');
  assert.ok(ui.success_count > 0, 'read the viewer’s UI preference');
  const style = outputText(ui).match(/偏好:\s*(auto|form|chest)\b/)?.[1];
  assert.ok(style, 'remember the viewer’s exact UI preference for cleanup');
  if (style !== 'form') {
    previousStyle = style;
    await realClientCommand(observer, '/game ui form');
  }
  assert.equal(observer.bot.currentWindow, null, 'no real-client container before opening the kit UI');
  await realClientCommand(observer, '/game loadout');
  await waitForRealUi(client, (view) => view.includes('武器配装中心'), 'real GameMOD loadout form');
  await clickButton(client, `[预设] ${kitName}`);
  await waitForRealUi(client, (view) => view.includes(`预设套装 · ${kitName}`), 'record-specific preset detail');
  assert.equal(observer.bot.currentWindow, null, 'forms must not be mistaken for a native container');
  const beforePreview = await client.world();
  const signals = [];
  const raw = observer.bot._client;
  const onOpen = (pkt) => signals.push(`open:${pkt.window_id}:${pkt.window_type}`);
  const display = [];
  const onDisplay = (pkt) => {
    const items = previewItems(pkt);
    if (items.length > 0) display.push({ pos: pkt.position, items });
  };
  const onText = (pkt) => {
    if (typeof pkt.message === 'string' && (pkt.message.includes('预览') || pkt.message.includes('HologramLib')))
      signals.push(stripMcFormatting(pkt.message));
  };
  raw.on('container_open', onOpen);
  raw.on('block_entity_data', onDisplay);
  raw.on('text', onText);
  let preview;
  let lastScreen;
  try {
    await clickButton(client, '实物预览箱 (只读)');
    // The BeDD top-screen and passive Bedboo inventory mirror are independent evidence.
    preview = await until(async () => {
      const window = observer.bot.currentWindow;
      const w = await client.world();
      lastScreen = { screen: w.topScreen, mouseGrabbed: w.mouseGrabbed, type: window?.bedrock?.windowType };
      return window?.bedrock?.windowType === 'container' && window.inventoryStart >= 27
        && w.inLevel && !w.mouseGrabbed && w.topScreen && w.topScreen !== beforePreview.topScreen && w.topScreen !== hud
        && window;
    }, 'real Bedrock container screen and incoming HologramLib container_open');
  } catch (error) {
    throw new Error(`Preview packets ${JSON.stringify(signals.slice(-20))}; latest native UI ${JSON.stringify(lastScreen)}`, { cause: error });
  } finally {
    raw.off('container_open', onOpen);
    raw.off('block_entity_data', onDisplay);
    raw.off('text', onText);
  }
  const shown = display.find(({ pos }) => sameBlock(pos, preview.bedrock?.coordinates))?.items;
  assert.ok(shown, 'official virtual chest publishes display-only entries in BlockActorData');
  assert.equal(shown.length, 1, 'the single source stack appears as a single preview entry');
  const previewText = JSON.stringify(shown);
  assert.match(previewText, /minecraft:crossbow/);
  assert.match(previewText, /tacz:ak47/);
  assert.doesNotMatch(previewText, /GunCurrentAmmoCount|HasBulletInBarrel/);
  assert.equal(observer.bot.currentWindow, preview, 'the native preview window is still current');
  assert.deepEqual(inventory(observer.bot), original, 'the preview did not grant or move any viewer inventory');
  await client.call('key', { key: 'ESC' });
  await waitForGameplay(client);
  assert.deepEqual(inventory(observer.bot), original, 'viewer inventory stays unchanged when preview closes');

  // The official noninteractive IContainerMenu never opens the source chest for the viewer.
  // Verify the view/close path and unchanged source stock using the admin's real chest.
  const stock = await nativeChest();
  assert.equal(stock.containerItems().length, 1);
  assert.deepEqual(stack(await until(() => gun(source.bot, stock.slots[0]), 'stock gun remains in the vanilla chest')), expected);
  await stock.close();
});
