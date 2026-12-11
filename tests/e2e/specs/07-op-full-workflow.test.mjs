import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { randomBytes } from 'node:crypto';
import { EventEmitter } from 'node:events';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { getServerPath } from '../lib/bedd-client.mjs';
import { decode, GAME_CLIENT_PACKETS, packetOffset, phase, receive, roomSync, screen, sendAdminCommand, waitAdminSnapshot } from '../lib/game-protocol.mjs';
import { LEVILAMINA_RUNTIME_PACKET_ID, makePacketRuntimeId, readUnsignedVarInt } from '../lib/ll-custom-packets.mjs';
import { assertStaysClosed, clickClose, clickPixel, findPanel, hasActiveUnderline, inputDiagnostics, panelBody, pressHotbar, primeGameplayInput, readNativePanel, screenshot, useWindowedViewport } from '../lib/native-ui.mjs';
import { attachRealClientObserver, launchRealClient, realClientCommand, waitForGameplay } from '../lib/real-client.mjs';
import { admit, assertSceneHotbar, authorTemplate, command, coords, createRoom, dataDir, delay, distance, enabled, hotbarSlots, ledger, lobby, move, openServer, point, readJson, selector, serverName, until, useTool } from '../lib/test-env.mjs';

const realClient = process.env.E2E_REAL_CLIENT === '1';
const { admin_panel: adminSlot } = hotbarSlots.lobby;
const buildingSlot = 3; // Leave the lobby utilities in slots 5–8 intact.
const setupItems = [[0, 'wand_bounds'], [1, 'marker_gather'], [2, 'marker_red'], [3, 'marker_blue'], [4, 'marker_objective'], [7, 'setup_undo'], [8, 'setup_save']];
const armory = (s, id) => s.armory.find((p) => p.id === id);
const kit = (s, id) => s.kits.find((p) => p.id === id);
const template = (s, id) => s.templates.find((p) => p.id === id);
const room = (s, id) => s.rooms.find((r) => r.roomId === id);
const goods = (s, id) => s.items.find((p) => p.skuId === id);

async function hotbar(env, name, entries) {
  for (const [slot, id] of entries) {
    const has = (item) => `testfor ${selector(name, `,hasitem={item=${item},location=slot.hotbar,slot=${slot}}`)}`;
    await command(env.client, has(`bedrockops:${id}`));
    await command(env.client, has('minecraft:paper'), false);
  }
}

async function grantOnlineOp(env, name) {
  const demoted = await env.client.command(`deop ${JSON.stringify(name)}`).catch(() => {});
  const target = selector(name, ',hasitem={item=bedrockops:admin_panel,location=slot.hotbar,slot=8}');
  const hasTerminal = async () => (await env.client.command(`testfor ${target}`)).success;
  if (demoted?.success === true) {
    await until(async () => (await hasTerminal()) === false,
      `${name} lost the slot-8 administrator terminal without reconnecting`, 5000);
  }
  await command(env.client, `op ${JSON.stringify(name)}`);
  await until(hasTerminal, `${name} received the real slot-8 administrator terminal without reconnecting`, 5000);
}

async function snapshot(op, accepts) {
  const offset = packetOffset(op);
  sendAdminCommand(op, { op: 'request_snapshot' });
  return waitAdminSnapshot(op, { offset, accepts });
}

async function admin(op, payload, { accepts, ok = true } = {}) {
  const offset = packetOffset(op);
  sendAdminCommand(op, payload);
  const { data } = await receive(op, 'room_state_sync', { offset, accepts: (p) => p.kind === roomSync.feedback });
  assert.equal(data.ok, ok, `AdminCommand ${JSON.stringify(payload)}: ${data.message}`);
  if (ok && accepts) return waitAdminSnapshot(op, { offset, accepts });
}

const adminFormTitles = {
  hub: '基岩行动 管理总控', edit_config: '编辑插件配置',
  create_template: '新建地图模板', create_kit: '创建预设套装',
  add_armory: '手持物品入库', import_chest: '准星箱子批量导入',
};

async function cancelForm(op, packet) {
  op.respondForm(packet.formId, null);
  // Same player connection: wait for a server command reply before sending a
  // new AdminCommand that replaces this form's per-player ticket.
  await command(op, 'bo wallet');
}

function waitForNewForm(op, beforeCount, title) {
  // BotHandle appends before notifying. Wall-clock timestamps can tie with
  // an already-consumed form; the arrival index and route title must both match.
  return op.waitForForm({ predicate: (p) => op.forms.indexOf(p) >= beforeCount && p.data?.title === title });
}

async function form(op, id, type, response = null) {
  const beforeCount = op.forms.length;
  sendAdminCommand(op, { op: 'open_form', form: id });
  const packet = await waitForNewForm(op, beforeCount, adminFormTitles[id]);
  assert.ok(Number.isInteger(packet.formId), `${id}: Bedrock ModalFormRequest ID`);
  assert.equal(packet.data?.type, type, `${id}: real Bedrock ${type} form`);
  if (id === 'add_armory' || id === 'import_chest') {
    const category = packet.data.content?.[0];
    assert.equal(category?.type, 'dropdown', `${id}: category form field`);
    assert.deepEqual(category.options.slice(0, 3), ['auto', 'primary', 'secondary'], `${id}: category indices 0/1/2`);
  }
  if (response === null) await cancelForm(op, packet);
  else op.respondForm(packet.formId, typeof response === 'function' ? response(packet) : response);
  return packet;
}

async function catalog(player, offset, skuId) {
  const { data } = await receive(player, 'economy_sync', { offset, accepts: (p) => p.kind === 0 });
  assert.ok(data.catalogHash && Array.isArray(data.items), `invalid ShopCatalog: ${catalogEvidence(data, skuId)}`);
  return data;
}

function catalogEvidence(catalog, skuId) {
  return JSON.stringify({ catalogHash: catalog.catalogHash ?? null, skuId, item: catalog.items?.find?.((p) => p.skuId === skuId) ?? null });
}

async function readCatalog(player) {
  const offset = packetOffset(player);
  await command(player, 'bo shop');
  return catalog(player, offset);
}

async function wallet(player, offset, accepts = () => true) {
  const { data } = await receive(player, 'economy_sync', { offset, accepts: (p) => p.kind === 1 && accepts(p.data.wallet) });
  assert.ok(Number.isSafeInteger(data.wallet.killPoints) && Number.isSafeInteger(data.wallet.arenaCoins));
  return data.wallet;
}

async function settle(env, ticks = 4) {
  const start = (await env.client.server()).tick;
  await until(async () => (await env.client.server()).tick >= start + ticks, `${ticks} BDS ticks elapsed`);
}

async function checkInstalledPacks(serverDir) {
  // Check the on-disk preimage before start: the loader can add to the live
  // pack stack, but this pass must not be explainable by a prior manual edit.
  for (const [kind, id, uuid] of [
    ['behavior', 'bedrockops_bp', '4e81bca9-b419-5af3-b828-ede10e5e41c9'],
    ['resource', 'bedrockops_rp', 'be0a2d2a-585f-502e-8753-012b8430f404'],
  ]) {
    const dir = path.join(serverDir, 'mods', 'BedrockOps', `${kind}_packs`, id);
    const manifest = await readJson(path.join(dir, 'manifest.json'));
    assert.equal(manifest.header.uuid?.toLowerCase(), uuid, `packaged ${kind} UUID`);
    for (const root of [`development_${kind}_packs`, `${kind}_packs`]) {
      const packs = path.join(serverDir, root);
      await assert.rejects(fs.stat(path.join(packs, id)), { code: 'ENOENT' }, `no legacy copy in ${root}`);
      for (const entry of await fs.readdir(packs).catch((error) => { if (error.code === 'ENOENT') return []; throw error; })) {
        const other = await readJson(path.join(packs, entry, 'manifest.json')).catch((error) => {
          if (error.code === 'ENOENT' || error.code === 'ENOTDIR') return null;
          throw error;
        });
        assert.ok(other?.header?.uuid?.toLowerCase() !== uuid, `no renamed duplicate BedrockOps ${kind} pack in ${root}`);
      }
    }
    const worldList = path.join(serverDir, 'worlds', 'Bedrock level', `world_${kind}_packs.json`);
    const entries = await readJson(worldList).catch((error) => { if (error.code === 'ENOENT') return []; throw error; });
    assert.ok(Array.isArray(entries));
    assert.ok(!entries.some((p) => p?.pack_id?.toLowerCase() === uuid), `no manual ${kind} world registration before start`);
  }
}

async function checkBuilding(env, op, guest, game) {
  const bds = env.client;
  // Clear any snow left in the fixture. BDS reports an already-empty fill as
  // a no-op; the testforblock assertions below verify the actual preimage.
  await bds.command('fill 400 80 400 415 86 415 minecraft:air');
  const surface = { x: 409, y: 79, z: 408 }, block = { ...surface, y: 80 };
  const stand = { x: 409.5, y: 80, z: 405.5 };
  const check = (p, name) => command(bds, `testforblock ${coords(p)} minecraft:${name}`);
  const ready = async (player) => {
    // Put the non-OP control in the SAME creative mode, so the negative result
    // must come from protection, not Adventure-mode or a slow mining timeout.
    await command(bds, `gamemode creative ${selector(player.username)}`);
    await move(env, player, stand);
    await command(bds, `replaceitem entity ${selector(player.username)} slot.hotbar ${buildingSlot} minecraft:dirt 1`);
    player.bot.setQuickBarSlot(buildingSlot);
    await until(() => player.bot.game?.gameMode === 'creative' && player.bot.heldItem?.name === 'dirt', 'creative mode and selected dirt');
  };
  const seenBlock = (player, p, name) => until(() => {
    const b = player.bot.blockAt(player.position.offset(p.x - player.position.x, p.y - player.position.y, p.z - player.position.z));
    return b?.name === name && b;
  }, `${player.username} sees ${name} at ${coords(p)}`);
  const awaitBlock = (p, name) => until(async () => (await bds.command(`testforblock ${coords(p)} minecraft:${name}`)).success,
    `server testforblock ${coords(p)} ${name}`, 6000);
  await move(env, op, { x: 408.5, y: 80, z: 402.5 });
  await ready(guest);
  await check(surface, 'stone');
  await check(block, 'air');
  const floor = await seenBlock(guest, surface, 'stone');
  const up = floor.position.offset(-floor.position.x, 1 - floor.position.y, -floor.position.z);
  await assert.rejects(guest.bot.placeBlock(floor, up), /Server refused to place dirt .*still air/, 'guest really attempted placement');
  await check(block, 'air');
  const dig = guest.bot.dig(floor, true).then(() => null, (error) => error);
  try {
    await until(() => guest.bot.targetDigBlock?.position?.equals(floor.position), 'guest began digging the protected block');
    await settle(env, 15);
    await check(surface, 'stone');
  } finally {
    guest.bot.stopDigging();
    const result = await dig;
    assert.match(result?.message ?? '', /Digging aborted/i, 'the transmitted creative dig did not complete');
  }
  await command(bds, `gamemode adventure ${selector(guest.username)}`);
  await command(bds, `clear ${selector(guest.username)} minecraft:dirt`);
  await move(env, guest, { x: 408.5, y: 80, z: 402.5 });

  if (game) {
    await command(bds, `gamemode creative ${selector(game.name)}`);
    await move(env, game.name, stand);
    await command(bds, `replaceitem entity ${selector(game.name)} slot.hotbar ${buildingSlot} minecraft:dirt 1`);
    const client = game.client;
    assert.equal((await client.slot(buildingSlot)).slot, buildingSlot, 'selected the real building slot');
    await client.call('release');
    await waitForGameplay(client);
    await primeGameplayInput(client);
    const { player } = await waitForGameplay(client);
    const aim = async (x, y, z) => {
      const dx = x - player.eye.x, dy = y - player.eye.y, dz = z - player.eye.z;
      await client.look({ yaw: Math.atan2(-dx, dz) * 180 / Math.PI, pitch: -Math.atan2(dy, Math.hypot(dx, dz)) * 180 / Math.PI });
    };
    await aim(surface.x + 0.5, surface.y + 1, surface.z + 0.6);
    await client.button({ button: 'use', action: 'click', holdTicks: 2 });
    await awaitBlock(block, 'dirt');
    await aim(block.x + 0.5, block.y + 0.5, block.z + 0.5);
    await client.button({ button: 'attack', action: 'click', holdTicks: 2 });
    await awaitBlock(block, 'air');
    await command(bds, `clear ${selector(game.name)} minecraft:dirt`);
    await command(bds, `gamemode adventure ${selector(game.name)}`);
  }

  // Do not use bedboo's derived abilities: it infers Creative capabilities
  // from game mode even when an authoritative update_abilities never arrives.
  await command(bds, `gamemode adventure ${selector(op.username)}`);
  await until(() => op.bot.game?.gameMode === 'adventure', 'OP in Adventure before the live mode transition');
  const modes = ['cache', 'base', 'spectator', 'commands', 'editor', 'loading_screen'];
  const flags = ['build', 'mine', 'instant_build', 'may_fly'];
  const packets = [];
  const onAbilities = ({ entity_unique_id: id, abilities }) => {
    const uniqueId = Array.isArray(id) ? BigInt.asIntN(64, (BigInt(id[0]) << 32n) | BigInt(id[1] >>> 0)) : id;
    if (!op.bot._bedrock.ids.isSelfUnique(uniqueId)) return;
    const effective = {};
    for (const layer of [...abilities].sort((a, b) => modes.indexOf(a.type) - modes.indexOf(b.type))) {
      for (const flag of flags) if (layer.allowed?.[flag]) effective[flag] = Boolean(layer.enabled?.[flag]);
    }
    packets.push(effective);
  };
  op.bot._client.on('update_abilities', onAbilities);
  try {
    await ready(op);
    await until(() => packets.some((p) => flags.every((flag) => p[flag] === true)),
      `OP Creative update_abilities (${flags.join('/')}) on the same connection`, 3000).catch((error) => {
      error.message += `; local update_abilities packets=${JSON.stringify(packets)}`;
      throw error;
    });
    await op.bot.placeBlock(await seenBlock(op, surface, 'stone'), up);
    await awaitBlock(block, 'dirt');
    await op.bot.dig(await seenBlock(op, block, 'dirt'), true);
    await awaitBlock(block, 'air');
  } finally {
    op.bot._client.off('update_abilities', onAbilities);
  }
  await command(bds, `clear ${selector(op.username)} minecraft:dirt`);
  await command(bds, `gamemode adventure ${selector(op.username)}`);
}

const bedrockOpsPacketNames = new Map(GAME_CLIENT_PACKETS.map(({ name, version }) => [makePacketRuntimeId(name, version), name]));
// Bedrock 1.26.60 packet IDs. Raw counts also reveal packets that bedboo cannot decode.
const inputPacketIds = new Map([[30, 'inventory_transaction'], [31, 'mob_equipment'], [44, 'animate'], [77, 'command_request'], [144, 'player_auth_input']]);
const inputPacketNames = new Set(inputPacketIds.values());

function watchAdminPackets(observer) {
  const raw = observer.bot._client;
  let counts = Object.create(null);
  let receivedUiOpen = false;
  let receivedAdminOpen = false;
  const count = (key) => { counts[key] = (counts[key] ?? 0) + 1; };
  const record = (direction, { name, params } = {}) => {
    if (!inputPacketNames.has(name)) return;
    const tx = params?.transaction?.transaction_type ?? params?.transaction_type;
    const use = params?.transaction?.transaction_data?.action_type ?? params?.transaction?.data?.action_type;
    count(`${direction}:${name}${tx == null ? '' : `:transaction_type=${tx}`}${use == null ? '' : `:action_type=${use}`}`);
    if (name === 'player_auth_input' && params?.input_data?.start_using_item) count(`${direction}:${name}:start_using_item`);
  };
  const onPacket = ({ data, bedd } = {}) => { if (!bedd?.replay) record('in', data); };
  const onServerbound = (packet) => { if (!packet?.replay) record('out', packet); };
  const onWarning = (error) => {
    if (Number.isInteger(error?.packetId)) count(`tap-decode-error:${error.packetId}`);
  };
  // The vanilla bedboo decoder drops LeviLamina ID 201 before emitting `packet`.
  // Inspect the same observer socket before decoding; no second tap subscriber.
  const onTapFrame = (frame) => {
    const direction = frame[4] === 1 ? 'in' : frame[4] === 2 ? 'out' : null;
    if (frame.length < 25 || !direction || (frame[5] & 1)) return; // only live packet frames
    if (frame.readUInt32LE(0) !== frame.length - 4) { count('tap-frame-length-mismatch'); return; }
    try {
      const { value, nextOffset } = readUnsignedVarInt(frame, 24);
      const packetId = Number(value & 0x3ffn);
      const inputName = inputPacketIds.get(packetId);
      if (inputName) count(`raw-${direction}:${inputName}`);
      if (direction !== 'in' || packetId !== LEVILAMINA_RUNTIME_PACKET_ID) return;
      if (nextOffset + 8 >= frame.length) { count('truncated-levilamina-packet'); return; }
      const id = frame.readBigUInt64LE(nextOffset);
      const name = bedrockOpsPacketNames.get(id);
      if (!name) { count(`in:other-levilamina:0x${id.toString(16)}`); return; }
      const kind = frame[nextOffset + 8]; // both packet types encode kind as a single byte
      if (name === 'bedrockops:ui_open_screen') {
        receivedUiOpen = true;
        if (kind === screen.adminPanel) receivedAdminOpen = true;
      }
      const hasKind = name === 'bedrockops:ui_open_screen' || name === 'bedrockops:room_state_sync';
      count(`in:${name}${hasKind ? `:kind=${kind}` : ''}`);
    } catch { count('tap-frame-decode-error'); }
  };
  raw.on('packet', onPacket);
  raw.on('serverbound', onServerbound);
  raw.on('warning', onWarning);
  observer.tapFrames.on('frame', onTapFrame);
  return {
    take() {
      const summary = { receivedUiOpen, receivedAdminOpen, counts };
      counts = Object.create(null);
      receivedUiOpen = receivedAdminOpen = false;
      return summary;
    },
    close() {
      observer.tapFrames.off('frame', onTapFrame);
      raw.off('warning', onWarning);
      raw.off('serverbound', onServerbound);
      raw.off('packet', onPacket);
    },
  };
}

async function probeAdminOpen(client, packets, trigger, waitMs) {
  const result = { mouseGrabbed: null, receivedUiOpen: false };
  try { Object.assign(result, await trigger()); }
  catch (error) { result.triggerError = error.message; }
  await delay(waitMs);
  try { result.mouseGrabbed = (await client.world()).mouseGrabbed ?? null; }
  catch (error) { result.worldError = error.message; }
  return Object.assign(result, packets.take());
}

async function diagnoseAdminOpen(client, observer, packets, original, press) {
  const diagnostics = { pressHotbar: press, initialPanelWait: packets.take(), beforeProbes: await inputDiagnostics(client) };
  diagnostics.receivedUiOpenOnInitialAttempt = press.receivedUiOpen || diagnostics.initialPanelWait.receivedUiOpen;
  diagnostics.afterRawRightClick = await probeAdminOpen(client, packets, async () => {
    const click = { action: 'click', button: 'right' };
    try {
      await client.call('raw', click);
      return { operation: 'raw' };
    } catch (error) {
      if (!['unavailable', 'disabled', 'unsupported'].includes(error.code) && !/unknown op/i.test(error.message)) throw error;
      await client.call('mouse', click);
      return { operation: 'mouse', rawError: error.message };
    }
  }, 1200);
  if (diagnostics.afterRawRightClick.mouseGrabbed !== false) {
    const slash = await probeAdminOpen(client, packets, async () => {
      await realClientCommand(observer, '/bo admin');
    }, 1500);
    diagnostics.afterSlashGameAdmin = slash;
    if (slash.mouseGrabbed === false) {
      const saveTo = fileURLToPath(new URL('../out/debug-after-slash-admin.png', import.meta.url));
      try {
        const shot = await client.screenshot({ maxWidth: 0, saveTo });
        assert.ok(shot.data?.length > 0, 'slash AdminPanel screenshot captured');
        slash.screenshot = saveTo;
      } catch (error) { slash.screenshotError = error.message; }
    }
  }
  original.message += `; AdminPanel probes=${JSON.stringify(diagnostics)}`;
}

async function checkTemplateCard(env, game, id, templates) {
  const client = game.client, bds = env.client;
  const index = templates.findIndex((row) => row.id === id);
  assert.ok(index >= 0, 'fixture template is present in the admin list');
  await pressHotbar(client, adminSlot);
  const panel = await readNativePanel(client, 'AdminPanel template actions');
  const a = panelBody(panel), u = a.unit;
  const bodyW = a.w / u;
  // Mirror ClientUiHost::adminPanel's 18-unit tabs, 21-unit tab rows and
  // deferred toolbar at narrow/short viewport sizes.
  const columns = bodyW >= 390 ? 6 : 3;
  const tabW = a.w / columns;
  await clickPixel(client, panel, a.x + (3 * tabW - 3 * u) / 2, a.y + 9 * u);
  await until(async () => hasActiveUnderline(await screenshot(client), a.x + tabW, a.y + 17 * u, tabW - 3 * u, u),
    'AdminPanel template tab selected');
  const tabHeight = 21 * (6 / columns);
  const bodyH = a.h / u - tabHeight;
  const deferred = bodyW < 275 && bodyH < 81;
  const toolbarH = deferred ? 0 : Math.min(20, Math.max(14, bodyH - 43)) + 3;
  const listH = bodyH - toolbarH;
  const stacked = bodyW < 520, wrapped = stacked && bodyW < 275 && listH >= 58;
  const compact = bodyW < 430, short = compact && listH < 48;
  const step = wrapped ? 58 : stacked && short ? 40 : stacked || compact ? 48 : 46;
  const capacity = Math.floor(listH / step);
  assert.ok(capacity > 0, 'a complete template card fits');
  const rowIndex = index + Number(deferred), total = templates.length + Number(deferred);
  const scroll = Math.max(0, rowIndex - capacity + 1);
  for (let i = 0; i < scroll; ++i) {
    await clickPixel(client, panel, a.x + a.w - 6 * u, a.y + a.h - 6.5 * u);
    await delay(150);
  }
  const rowW = bodyW - (total > capacity ? 14 : 0);
  const rowY = tabHeight + toolbarH + (rowIndex - scroll) * step;
  const click = async (n) => {
    const columns = wrapped ? 3 : 5, i = 5 - n;
    const stride = (rowW - 4) / columns;
    const x = stacked ? 3 + (i % columns) * stride + (stride - 2) / 2 : rowW - n * 66 + 31;
    const y = stacked ? (short ? 25 : 28) + Math.floor(i / columns) * 14 + (short || wrapped ? 6 : 8)
      : (short ? 25 : compact ? 28 : 10) + (short ? 6 : 8);
    await clickPixel(client, panel, a.x + x * u, a.y + (rowY + y) * u);
  };
  const persisted = () => readJson(path.join(dataDir(env), 'templates', id, 'template.json'));
  for (const [button, field] of [[4, 'maintenance'], [3, 'allowExplosionDestroy'], [2, 'allowGlassBreak']]) {
    const original = Boolean((await persisted())[field]);
    for (const expected of [!original, original]) {
      await click(button);
      await until(async () => Boolean((await persisted())[field]) === expected, `template card ${field} button persists ${expected}`);
      await delay(150);
    }
  }
  await click(1);
  await until(async () => {
    const dialog = findPanel(await screenshot(client));
    return dialog && dialog.w < panel.w * 0.8;
  }, 'template card Delete opens its confirmation');
  await client.call('key', { key: 'ESC' });
  await delay(150);
  await persisted();
  await click(5);
  await until(async () => (await ledger(env)).some((row) => row.slotId === 2147483647 && row.templateId === id), 'template card Edit reserved the intended map');
  await until(async () => {
    const world = await client.world();
    return world.mouseGrabbed && world.player?.eye.x > lobby.x + 950;
  }, 'real OP arrived at isolated template edit area', 45000);
  await realClientCommand(game.observer, '/bo cancel');
  await until(async () => !(await ledger(env)).some((row) => row.slotId === 2147483647), 'cancelled template card edit cleaned up', 45000);
  await command(bds, `testfor ${selector(game.name)}`);
}

async function overwriteTemplateInEditArea(env, op, id) {
  const bds = env.client;
  const file = path.join(dataDir(env), 'templates', id, `${id}.sgpk`);
  const before = await fs.readFile(file);
  await admin(op, { op: 'template_edit', id }, { accepts: (s) => s.setup?.id === id && s.setup.active });
  const editSlot = await until(async () => (await ledger(env)).find((s) => s.slotId === 2147483647 && s.templateId === id), 'isolated edit slot reserved');
  assert.deepEqual([editSlot.originX, editSlot.originZ, editSlot.dimensionId], [Math.floor(lobby.x) + 1000, Math.floor(lobby.z), 0]);
  await op.waitForPosition((p) => p.x >= editSlot.originX && p.x < editSlot.originX + editSlot.sizeX,
    { label: 'headless OP teleported after editing map placement', timeoutMs: 45000 });
  const { setup } = await snapshot(op, (s) => s.setup?.id === id && s.setup.loading === false);
  const corner = (x, y, z) => ({ ...point(editSlot, x, y, z), dim: editSlot.dimensionId });
  assert.deepEqual(setup.cornerA, corner(0, 0, 0));
  assert.deepEqual(setup.cornerB, corner(editSlot.sizeX - 1, editSlot.sizeY - 1, editSlot.sizeZ - 1));
  assert.deepEqual([setup.boundsReady, setup.hasGather, setup.redCount, setup.blueCount, setup.objectiveCount], [true, true, 1, 1, 3]);
  await hotbar(env, op.username, setupItems);
  const floor = point(editSlot, 2, 0, 2), marker = point(editSlot, 2, 1, 2);
  const area = 'e2e_edit_check';
  await bds.command(`tickingarea remove ${area}`);
  await command(bds, `tickingarea add ${coords(floor)} ${coords(marker)} ${area} true`);
  try {
    await command(bds, `testforblock ${coords(floor)} minecraft:stone`);
    await command(op, `setblock ${coords(marker)} minecraft:gold_block`);
    await command(bds, `testforblock ${coords(marker)} minecraft:gold_block`);
    const since = Date.now();
    await command(op, 'bo save');
    // The synchronous command reply only confirms submission, not SGPK publication.
    await op.waitForMessage(({ plain }) => plain === `已保存模板 ${id} 并导出地图结构。`
      || plain === `Saved template ${id} and exported its map structure.`, { since, timeoutMs: 45000 });
    assert.ok(!(await fs.readFile(file)).equals(before), 'saving edited world overwrites the SGPK bytes');
    await op.waitForPosition((p) => distance(p, lobby) < 1, { label: 'OP returned to lobby after template save' });
    assert.equal((await snapshot(op)).setup.active, false);
    await until(async () => !(await ledger(env)).some((s) => s.slotId === editSlot.slotId), 'edit slot released', 45000);
    await command(bds, `testforblock ${coords(floor)} minecraft:air`);
    await command(bds, `testforblock ${coords(marker)} minecraft:air`);
  } finally {
    await bds.command(`tickingarea remove ${area}`);
  }
}

async function captureAdmin(client, observer, armoryQuery) {
  await waitForGameplay(client);
  await client.look({ yaw: 0, pitch: -75 });
  const packets = watchAdminPackets(observer);
  let panel;
  try {
    const selected = await pressHotbar(client, adminSlot);
    const press = { slotVia: selected.via ?? null, ...packets.take() };
    try {
      panel = await readNativePanel(client, 'AdminPanel');
    } catch (error) {
      try { await diagnoseAdminOpen(client, observer, packets, error, press); }
      catch (diagnosticError) { error.message += `; AdminPanel probe error: ${diagnosticError.message}`; }
      throw error;
    }
  } finally { packets.close(); }
  await screenshot(client, 'admin-overview');
  await clickClose(client, panel);
  await assertStaysClosed(client, 'AdminPanel ×');
  await pressHotbar(client, adminSlot);
  await readNativePanel(client, 'AdminPanel reopened via a NEW click');
  await client.call('key', { key: 'ESC' });
  await assertStaysClosed(client, 'AdminPanel ESC');

  await pressHotbar(client, adminSlot);
  const opened = await readNativePanel(client, 'AdminPanel tabs');
  const a = panelBody(opened);
  const count = a.w / a.unit >= 390 ? 6 : 3;
  const labels = ['overview', 'templates', 'armory', 'shop', 'kits', 'rooms'];
  for (const [i, label] of labels.entries()) {
    const x = a.x + (i % count) * a.w / count;
    const y = a.y + 21 * Math.floor(i / count) * a.unit;
    const width = a.w / count - 3 * a.unit;
    await clickPixel(client, opened, x + width / 2, y + 9 * a.unit);
    await until(async () => hasActiveUnderline(await screenshot(client), x, y + 17 * a.unit, width, a.unit),
      `AdminPanel ${label} tab is selected (cyan underline)`);
    if (label === 'armory') {
      // Filter by the shared, unique fixture prefix so a populated persistent
      // test armory cannot hide the listed/unlisted examples below the fold.
      const usable = a.h / a.unit - (6 / count) * 21;
      const toolbar = usable < 103 ? 0 : Math.min(20, Math.max(14, usable - 43)) + 3;
      const filterRows = a.w / a.unit >= 345 ? 1 : 2;
      const remaining = usable - toolbar - (usable < 103 ? 19 : 20) - (15 * filterRows + 2);
      const compact = a.w / a.unit < 430;
      const step = remaining < 40 ? 28 : compact ? (remaining < 48 ? 40 : 48) : 46;
      assert.ok(remaining >= 2 * step, 'native armory viewport shows both fixture cards together');
      const searchY = a.y + ((6 / count) * 21 + toolbar + 8) * a.unit;
      await clickPixel(client, opened, a.x + a.w * .35, searchY);
      await client.call('text', { text: armoryQuery, delayMs: 20 });
      // Clicking All blurs the search and provides a non-hovered search frame.
      const listTop = a.y + a.h - remaining * a.unit;
      const filterY = listTop - (15 * filterRows + 2) * a.unit;
      const filterW = a.w / (10 / filterRows);
      await clickPixel(client, opened, a.x + filterW / 2, filterY + 7 * a.unit);
      await delay(250);
      await screenshot(client, `admin-tab-${label}`);
      // The Rifle category of this prefix has only the listed AK. Exercise
      // its real Edit product button instead of inferring it from the image.
      await clickPixel(client, opened, a.x + 1.5 * filterW, filterY + 7 * a.unit);
      await until(async () => hasActiveUnderline(await screenshot(client), a.x + filterW,
        filterY + 13 * a.unit, filterW - 2 * a.unit, a.unit), 'TaCZ Rifle category selected in admin armory');
      const actionW = compact ? Math.min(a.w * .26, 68 * a.unit) : 64 * a.unit;
      await clickPixel(client, opened, a.x + a.w - 2 * (actionW + 4 * a.unit) + actionW / 2,
        listTop + (compact ? 36 : 18) * a.unit);
      await until(async () => (await client.ui({ find: '编辑商城商品' })).view?.includes('编辑商城商品'),
        'listed armory item Edit product opened the actual Bedrock form');
      await client.call('key', { key: 'ESC' });
      await waitForGameplay(client);
      await pressHotbar(client, adminSlot);
      await readNativePanel(client, 'AdminPanel reopened after inspecting an existing SKU');
    } else {
      await screenshot(client, `admin-tab-${label}`);
    }
  }
  // Also drive the companion -> AdminCommand -> vanilla form transition with
  // a real operator. The JSON UI tree cannot see BedrockOps panels, but it can
  // see the Bedrock form once the server has sent ModalFormRequest.
  await clickPixel(client, opened, a.x + a.w / (2 * count), a.y + 9 * a.unit);
  await clickPixel(client, opened, a.x + a.w * 0.75, a.y + ((6 / count) * 21 + 76) * a.unit);
  await until(async () => {
    const view = await client.ui({ find: '基岩行动 管理总控' });
    return view.view?.includes('基岩行动 管理总控');
  }, 'real AdminPanel opened the Bedrock administration form');
  await client.call('key', { key: 'ESC' });
  await waitForGameplay(client);
}

async function realOp(env) {
  const game = await launchRealClient({ slot: Number(process.env.E2E_REAL_CLIENT_SLOT ?? '1') });
  let name, observer;
  const tapFrames = new EventEmitter();
  class ObservedWebSocket extends globalThis.WebSocket {
    constructor(...args) {
      super(...args);
      const onMessage = ({ data }) => {
        if (data instanceof ArrayBuffer && tapFrames.listenerCount('frame')) tapFrames.emit('frame', Buffer.from(data));
      };
      this.addEventListener('message', onMessage);
      this.addEventListener('close', () => this.removeEventListener('message', onMessage), { once: true });
    }
  }
  const stop = async () => {
    try { observer?.close(); } finally { await game.stop(); }
  };
  try {
    assert.equal((await game.client.join({ port: env.port })).joined, true);
    observer = await attachRealClientObserver(game.pid, { WebSocket: ObservedWebSocket });
    observer.tapFrames = tapFrames;
    name = await until(() => observer.bot._client.username, 'real OP identity');
    await command(env.client, `gamemode adventure ${selector(name)}`);
    await grantOnlineOp(env, name);
    await waitForGameplay(game.client);
    await useWindowedViewport(game.client);
    return { ...game, name, observer, stop };
  } catch (error) {
    try {
      if (name) await env.client.command(`deop ${JSON.stringify(name)}`).catch(() => {});
    } finally { await stop(); }
    throw error;
  }
}

async function authorByTarget(env, op, id) {
  const offset = packetOffset(op);
  const feedbackFrom = (packet) => {
    if (packet.offset < offset || packet.name !== 'bedrockops:room_state_sync') return null;
    const { kind, data } = decode('room_state_sync', packet.payload);
    return kind === roomSync.feedback ? data : null;
  };
  let submittedFormId = null;
  let beforeFollowUp = op.forms.length;
  let submittedAt = Date.now();
  try {
    await form(op, 'create_template', 'custom_form', (packet) => {
      submittedFormId = packet.formId;
      assert.deepEqual(packet.data.content?.map((field) => field.type),
        ['input', 'input', 'toggle', 'toggle', 'toggle', 'toggle'], 'create_template wire content: two inputs and four toggles');
      beforeFollowUp = op.forms.length;
      submittedAt = Date.now();
      return [id, id, true, true, false, false];
    });
    const feedback = await op.waitForLlPacket((p) => Boolean(feedbackFrom(p)), { label: 'fresh create_template ActionFeedback' });
    const data = feedbackFrom(feedback);
    assert.equal(data.ok, true, `create_template form feedback: ${data.message}`);
    await op.waitForMessage(/已进入选点模式/, { since: submittedAt });
    const tools = await waitForNewForm(op, beforeFollowUp, '选点操控');
    assert.ok(Number.isInteger(tools.formId) && tools.formId !== submittedFormId);
    assert.equal(tools.data.type, 'form');
    await cancelForm(op, tools);
    assert.equal((await snapshot(op, (s) => s.setup?.id === id)).setup.active, true);
  } catch (error) {
    const diagnostics = {
      submittedFormId,
      recentActionFeedback: op.llPackets.flatMap((p) => {
        try { const data = feedbackFrom(p); return data ? [{ at: p.at, ...data }] : []; }
        catch (decodeError) { return [{ at: p.at, decodeError: decodeError.message }]; }
      }).slice(-8),
      recentMessages: op.messages.slice(-10).map(({ at, plain }) => ({ at, text: plain.slice(0, 300) })),
      recentForms: op.forms.slice(-8).map(({ at, formId, data }) => ({
        at, formId, type: data?.type, title: data?.title,
        fields: Array.isArray(data?.content) ? data.content.map(({ type, text }) => ({ type, text })) : undefined,
        buttons: data?.buttons?.length,
      })),
    };
    error.message += `; create_template form diagnostics=${JSON.stringify(diagnostics)}`;
    throw error;
  }
  await hotbar(env, op.username, setupItems);
  const A = { x: 400, y: 79, z: 400, dim: 0 };
  const B = { x: 415, y: 84, z: 415, dim: 0 };
  await command(env.client, `setblock ${coords(B)} minecraft:stone`);
  for (const [index, corner, feet] of [
    ['A', A, { x: 402.5, y: 80, z: 401.5 }],
    ['B', B, { x: 413.5, y: 80, z: 413.5 }],
  ]) {
    await move(env, op, feet);
    assert.ok(distance(feet, corner) > 2.5, 'target coordinate differs from OP feet');
    op.bot.setQuickBarSlot(0);
    const block = await until(() => {
      const b = op.bot.blockAt(op.position.offset(corner.x - op.position.x, corner.y - op.position.y, corner.z - op.position.z));
      return b?.name === 'stone' && b;
    }, `exact wand target ${index}`);
    await settle(env);
    const since = Date.now();
    if (index === 'A') {
      await op.bot.lookAt(block.position.offset(0.5, 0.9, 0.5), true);
      await settle(env);
      op.bot.swingArm('right'); // attack path: BDS raycasts the OP's crosshair
    } else {
      const below = block.position.offset(-block.position.x, -1 - block.position.y, -block.position.z);
      await op.bot.activateBlock(block, below); // use path: exact PlayerInteractBlockEvent position
    }
    await op.waitForMessage(new RegExp(`角点\\s*${index}|corner\\s*${index}`, 'i'), { since });
    const { setup } = await snapshot(op);
    assert.deepEqual(setup[`corner${index}`], corner, `${index}: clicked block, not OP feet`);
    if (index === 'B') {
      assert.deepEqual(setup.cornerA, A, 'setting B must not overwrite corner A');
      assert.equal(setup.boundsReady, true);
      assert.deepEqual([setup.sizeX, setup.sizeY, setup.sizeZ], [16, 6, 16], 'inclusive precise SGPK dimensions');
    }
  }
  const mark = async (slot, p, ack) => { await move(env, op, p); await settle(env); await useTool(op, slot, ack); };
  await mark(1, lobby, /集结点|rally point/i);
  await mark(2, { x: 404.5, y: 80, z: 409.5 }, /出生点|spawn point/i);
  await mark(3, { x: 411.5, y: 80, z: 409.5 }, /出生点|spawn point/i);
  // Exercise the target tool for Capture A, then use the panel actions to add B/C.
  await mark(4, { x: 405.5, y: 80, z: 410.5 }, /目标|据点|objective|capture/i);
  const counts = async (n) => {
    const { setup } = await snapshot(op);
    assert.deepEqual([setup.hasGather, setup.redCount, setup.blueCount, setup.objectiveCount], [true, 1, 1, n]);
  };
  await counts(1);
  await settle(env);
  await useTool(op, 7, /^(?:已撤销上一步选点操作。|Undid the last setup action\.)$/u);
  await counts(0);
  await mark(4, { x: 405.5, y: 80, z: 410.5 }, /目标|据点|objective|capture/i);
  for (const [label, x] of [['b', 408.5], ['c', 411.5]]) {
    await move(env, op, { x, y: 80, z: 410.5 });
    await admin(op, { op: 'setup_action', action: `capture_${label}` });
  }
  await counts(3);
  await settle(env);
  await useTool(op, 8, /已保存|published|saved/i);
  const saved = template(await snapshot(op, (s) => Boolean(template(s, id))), id);
  assert.deepEqual([saved.sizeX, saved.sizeY, saved.sizeZ], [16, 6, 16]);
  const binary = await fs.stat(path.join(dataDir(env), 'templates', id, `${id}.sgpk`));
  assert.ok(binary.isFile() && binary.size > 0, 'SGPK published, not metadata only');
}

test('07: OP full workflow — real packs, protected edits, exact wand targets, six native tabs and administrator actions', {
  skip: !enabled, timeout: 600000,
}, async (t) => {
  assert.match(serverName, /^[a-zA-Z0-9][a-zA-Z0-9_-]*-e2e$/);
  await checkInstalledPacks(getServerPath(serverName));
  const env = await openServer(t);
  const bds = env.client;
  const token = randomBytes(4).toString('hex');
  const id = `e2e_admin_${token}`;
  const unused = `${id}_unused`;
  const gun = `${id}_gun`, pistol = `${id}_pistol`, unlisted = `${id}_rpg`, preset = `${id}_kit`;
  const assertListing = (s, key, type, listed, sku, enabled) => {
    const row = armory(s, key);
    assert.ok(row, `AdminSnapshot.armory contains ${key}`);
    assert.deepEqual([row.weaponType, row.listedInShop, row.shopSkuId, row.shopEnabled],
      [type, listed, sku, enabled], `AdminSnapshot.armory: ${key}`);
  };
  const opName = `E2E_Op_${token}`;
  const op = await admit(env, opName);
  assert.equal(op.bot.game?.gameMode, 'adventure', 'the OP fixture started its current connection in Adventure');
  const guest = await admit(env, `E2E_G_${token}`);
  const host = await admit(env, `E2E_R_${token}`);
  let game, roomId;
  const players = new Set();
  try {
    const promotionOffset = packetOffset(op);
    await grantOnlineOp(env, opName);
    await receive(op, 'room_state_sync', {
      offset: promotionOffset, accepts: (p) => p.kind === 4 && p.data.isOp === true,
    });
    await bds.command('execute in overworld run tickingarea remove e2e_admin_fixture');
    await bds.command('execute in overworld run tickingarea remove e2e_authoring');
    await command(bds, 'execute in overworld run tickingarea add 400 79 400 415 86 415 e2e_admin_fixture true');
    await command(bds, 'gamerule doweathercycle false');
    await command(bds, 'weather clear 100000');
    await until(async () => {
      await bds.command('fill 400 79 400 415 79 415 minecraft:stone');
      await bds.command('fill 400 80 400 415 86 415 minecraft:air');
      return (await bds.command('testforblock 414 79 414 minecraft:stone')).success
        && (await bds.command('testforblock 414 82 414 minecraft:air')).success;
    }, 'administrator fixture loaded');
    await move(env, op, lobby);
    await command(op, 'bo setlobby');
    await assertSceneHotbar(bds, opName, 'lobby', { op: true, inventoryBot: op.bot });
    op.bot.setQuickBarSlot(8);
    await op.bot.look(0, Math.PI / 2, true);
    await settle(env);
    const panelOffset = packetOffset(op);
    op.bot.activateItem();
    try {
      await receive(op, 'ui_open_screen', { offset: panelOffset, accepts: (p) => p.kind === screen.adminPanel });
    } finally { op.bot.deactivateItem(); }
    const initial = await snapshot(op);
    assert.equal(initial.isOp, true);
    assert.equal(initial.lobby.protectLobby, true, 'lobby protection enabled');
    assert.deepEqual(['templates', 'armory', 'shop', 'kits', 'rooms'].filter((key) => !Array.isArray(initial[key])), []);
    await admin(guest, { op: 'request_snapshot' }, { ok: false });
    await authorByTarget(env, op, id);

    // Identical authorization/packet route in GUI and headless runs.
    await form(op, 'hub', 'form');
    await form(op, 'edit_config', 'custom_form');
    await form(op, 'add_armory', 'custom_form');
    await form(op, 'import_chest', 'custom_form');
    for (const value of [true, false]) for (const key of ['allowExplosionDestroy', 'allowGlassBreak']) {
      await admin(op, { op: 'template_rule', id, key, value }, { accepts: (s) => template(s, id)?.[key] === value });
    }
    // Test deletion against a genuinely published template that has never
    // occupied a slot; a cached template has different deletion semantics.
    await authorTemplate(env, op, unused);
    await admin(op, { op: 'template_delete', id: unused }, { accepts: (s) => !template(s, unused) });
    await assert.rejects(fs.stat(path.join(dataDir(env), 'templates', unused)), { code: 'ENOENT' });
    await bds.command('execute in overworld run tickingarea remove e2e_authoring');
    await overwriteTemplateInEditArea(env, op, id);

    await command(bds, `clear ${selector(opName)}`);
    await command(op, 'tacz give gun tacz:glock_17');
    op.bot.setQuickBarSlot(1);
    await settle(env);
    op.bot.setQuickBarSlot(0);
    await settle(env);
    await command(bds, `testfor ${selector(opName, ',hasitem={item=tacz:modern_kinetic_gun,location=slot.hotbar,slot=0}')}`);
    // Supply the raw translation key to exercise the real-name fallback and
    // avoid short-circuiting it with a test-authored display name.
    await command(op, `bo armory add auto ${pistol} item.tacz:modern_kinetic_gun.name --bare`);
    const assertPistol = (row, category) => {
      assert.ok(row, `Glock is present as ${pistol}`);
      assert.deepEqual([row.taczEntityId, row.category, row.displayName], ['tacz:glock_17', category, '格洛克 17 手枪']);
    };
    const persistedPistol = async () => (await readJson(path.join(dataDir(env), 'armory.json'))).items.find((row) => row.id === pistol);
    assertPistol(armory(await snapshot(op), pistol), 'secondary');
    assertPistol(await persistedPistol(), 'secondary');
    for (const category of ['primary', 'secondary']) {
      const updated = await admin(op, { op: 'armory_set_category', id: pistol, category }, {
        accepts: (s) => armory(s, pistol)?.category === category,
      });
      assertPistol(armory(updated, pistol), category);
      assertPistol(await persistedPistol(), category);
    }
    await admin(op, { op: 'armory_remove', id: pistol }, { accepts: (s) => !armory(s, pistol) });

    // Register the actual held TaCZ gun, list it, and verify consumer-visible changes, not only OP acknowledgements.
    const baseline = await readCatalog(guest);
    await command(bds, `clear ${selector(opName)}`);
    await command(op, 'tacz give gun tacz:ak47');
    op.bot.setQuickBarSlot(1);
    await settle(env);
    op.bot.setQuickBarSlot(0);
    await settle(env);
    await command(bds, `testfor ${selector(opName, ',hasitem={item=tacz:modern_kinetic_gun,location=slot.hotbar,slot=0}')}`);
    await command(op, `bo armory add primary ${gun} ${gun} --bare --ammo tacz:762x39`);
    const registered = await snapshot(op, (s) => Boolean(armory(s, gun)));
    assert.equal(armory(registered, gun).taczEntityId, 'tacz:ak47');
    assertListing(registered, gun, 'rifle', false, '', false);
    const listOffset = packetOffset(guest);
    const listedSnapshot = await admin(op, { op: 'armory_to_shop', id: gun, price: 7, currency: 'kill_points' }, {
      accepts: (s) => s.shop.some((p) => p.skuId === gun && p.enabled),
    });
    assertListing(listedSnapshot, gun, 'rifle', true, gun, true);
    const listed = await catalog(guest, listOffset, gun);
    const listedEvidence = catalogEvidence(listed, gun);
    assert.notEqual(listed.catalogHash, baseline.catalogHash, `listing: ${listedEvidence}`);
    assert.deepEqual([goods(listed, gun)?.itemId, goods(listed, gun)?.price, goods(listed, gun)?.enabled], [gun, 7, true], listedEvidence);
    let previous = listed.catalogHash;
    for (const enabled of [false, true]) {
      const offset = packetOffset(guest);
      const updated = await admin(op, { op: 'shop_toggle', skuId: gun, enabled }, {
        accepts: (s) => s.shop.some((p) => p.skuId === gun && p.enabled === enabled),
      });
      assertListing(updated, gun, 'rifle', enabled, gun, enabled);
      const row = await catalog(guest, offset, gun);
      const evidence = `shop_toggle enabled=${enabled}, previousHash=${previous}: ${catalogEvidence(row, gun)}`;
      assert.notEqual(row.catalogHash, previous, evidence);
      assert.equal(goods(row, gun)?.enabled, enabled, evidence);
      previous = row.catalogHash;
    }

    await command(op, 'tacz give ammo tacz:762x39 32');
    const newDefault = !initial.kits.some((k) => k.enabled);
    await form(op, 'create_kit', 'custom_form', [1, preset, preset, newDefault]);
    const loadedKit = kit(await snapshot(op, (s) => Boolean(kit(s, preset))), preset);
    assert.equal(loadedKit.isDefault, newDefault, 'temporary preset does not replace an existing default');
    assert.ok(loadedKit.itemCount > 0);

    if (realClient) {
      // The shipped catalog has no RPG product. Keep it in the armory next to
      // the listed AK so the same rendered frame shows both listing states.
      await command(bds, `clear ${selector(opName)}`);
      await command(op, 'tacz give gun tacz:rpg7');
      op.bot.setQuickBarSlot(1);
      await settle(env);
      op.bot.setQuickBarSlot(0);
      await settle(env);
      await command(op, `bo armory add primary ${unlisted} ${unlisted} --bare --ammo tacz:rpg_rocket`);
      const both = await snapshot(op, (s) => Boolean(armory(s, unlisted)));
      assertListing(both, gun, 'rifle', true, gun, true);
      assertListing(both, unlisted, 'rpg', false, '', false);
      // Keep all headless peers behind the real client's lobby view.
      for (const [index, player] of [op, guest, host].entries()) {
        await move(env, player, { x: lobby.x + 4 + index, y: lobby.y, z: lobby.z - 4 });
      }
      game = await realOp(env);
      try {
        await assertSceneHotbar(bds, game.name, 'lobby', { op: true, inventoryBot: game.observer.bot });
        await captureAdmin(game.client, game.observer, id);
        await checkTemplateCard(env, game, id, both.templates);
      } finally {
        // The tap is only needed for native admin diagnostics, not building.
        game.observer.close();
      }
    }
    await checkBuilding(env, op, guest, game);
    if (game) {
      await command(bds, `deop ${JSON.stringify(game.name)}`);
      await game.stop();
      game = null;
      await admin(op, { op: 'armory_remove', id: unlisted }, { accepts: (s) => !armory(s, unlisted) });
    }
    const walletOffset = packetOffset(op);
    await command(op, 'bo supply');
    const before = await wallet(op, walletOffset);
    const grantOffset = packetOffset(op);
    await admin(op, { op: 'grant_test_currency', killPoints: 13, arenaCoins: 29 });
    const after = await wallet(op, grantOffset, (w) => w.killPoints > before.killPoints);
    assert.deepEqual([after.killPoints - before.killPoints, after.arenaCoins - before.arenaCoins], [13, 29]);

    const arena = await createRoom(env, host, id);
    roomId = arena.roomId;
    players.add(host);
    const maintenance = async (enabled) => {
      await admin(op, { op: 'template_maintenance', id, maintenance: enabled }, {
        accepts: (s) => template(s, id)?.maintenance === enabled,
      });
      const meta = await readJson(path.join(dataDir(env), 'templates', id, 'template.json'));
      assert.equal(meta.maintenance, enabled);
    };
    await maintenance(true);
    const denied = await command(guest, `bo create ${id} tdm`, false);
    assert.match(denied, /维护中|under maintenance/i);
    assert.equal(room(await snapshot(op), roomId)?.playerCount, 1, 'maintenance leaves the active waiting room intact');
    await command(guest, `bo join ${arena.code}`);
    players.add(guest);
    const active = room(await snapshot(op, (s) => room(s, roomId)?.playerCount === 2), roomId);
    assert.equal(active.roomCode, arena.code);
    assert.equal(active.templateId, id);
    const startOffset = packetOffset(host);
    await admin(op, { op: 'room_force', roomId, action: 'start' }, { accepts: (s) => room(s, roomId)?.state === 'countdown' });
    await receive(host, 'hud_match_state', { offset: startOffset, timeoutMs: 20000, accepts: (p) => p.phase === phase.playing && p.code === arena.code });
    assert.equal(room(await snapshot(op, (s) => room(s, roomId)?.state === 'in_game'), roomId).state, 'in_game');
    const gateOffset = packetOffset(guest);
    for (const [subcommand, rejection] of [['shop', /对局进行中无法打开枪械商城/u], ['supply', /对局进行中无法打开物资中心/u]]) {
      assert.match(await command(guest, `bo ${subcommand}`, false), rejection);
    }
    // /bo menu routes to WaitingHub for members, so it is not a direct
    // PlayerHub probe. Provision a test terminal and actually use it in-game.
    const gateSlot = hotbarSlots.waiting.team_selector;
    await command(bds, `replaceitem entity ${selector(guest.username)} slot.hotbar ${gateSlot} bedrockops:lobby_hub 1`);
    guest.bot.setQuickBarSlot(gateSlot);
    await settle(env);
    assert.match(guest.bot.heldItem?.name ?? '', /^(?:bedrockops:)?lobby_hub$/, 'fixture sent the PlayerHub terminal to the combatant');
    await guest.bot.look(0, Math.PI / 2, true);
    guest.bot.activateItem();
    try { await settle(env, 12); }
    finally { guest.bot.deactivateItem(); }
    assert.ok(!guest.llPackets.some((p) => p.offset >= gateOffset && p.name === 'bedrockops:ui_open_screen'
      && [screen.hub, screen.shop, screen.supply].includes(p.payload[0])),
      'in-match terminal use and slash commands did not receive PlayerHub, ArmoryShop, or SupplyCenter');
    const stopOffset = packetOffset(guest);
    await admin(op, { op: 'room_force', roomId, action: 'stop' }, { accepts: (s) => room(s, roomId)?.state === 'ending' });
    await receive(guest, 'hud_match_state', { offset: stopOffset, accepts: (p) => p.phase === phase.end && p.code === arena.code });
    for (const p of players) await command(p, 'bo quit');
    players.clear();
    await until(async () => !(await ledger(env)).some((s) => s.roomId === roomId), 'forced room released its slot');
    await maintenance(false);
    const reopened = await createRoom(env, host, id);
    assert.notEqual(reopened.roomId, roomId, 'disabling maintenance restores fresh room creation');
    roomId = reopened.roomId;
    players.add(host);
    await command(bds, `testforblock ${coords(point(reopened, 2, 1, 2))} minecraft:gold_block`);
    await command(host, 'bo quit');
    players.clear();
    await until(async () => !(await ledger(env)).some((s) => s.roomId === roomId), 'reopened room released its slot');

    const reloadOffset = packetOffset(guest);
    const reloaded = await admin(op, { op: 'reload_all' }, { accepts: (s) => Boolean(s.config && kit(s, preset) && template(s, id)) });
    assert.equal(reloaded.config.countdownSec, initial.config.countdownSec);
    const reloadedCatalog = await catalog(guest, reloadOffset, gun);
    const reloadEvidence = `reload published the persisted catalog: ${catalogEvidence(reloadedCatalog, gun)}`;
    assert.equal(reloadedCatalog.catalogHash, listed.catalogHash, reloadEvidence);
    assert.equal(goods(reloadedCatalog, gun)?.enabled, true, reloadEvidence);

    const deleteOffset = packetOffset(guest);
    const delistedSnapshot = await admin(op, { op: 'shop_delete', skuId: gun }, { accepts: (s) => !s.shop.some((p) => p.skuId === gun) });
    assertListing(delistedSnapshot, gun, 'rifle', false, '', false);
    const deleted = await catalog(guest, deleteOffset, gun);
    const deleteEvidence = `shop_delete: ${catalogEvidence(deleted, gun)}`;
    assert.equal(goods(deleted, gun), undefined, deleteEvidence);
    assert.equal(deleted.catalogHash, baseline.catalogHash, deleteEvidence);
    await admin(op, { op: 'armory_remove', id: gun }, { accepts: (s) => !armory(s, gun) });
    await admin(op, { op: 'kit_delete', id: preset }, { accepts: (s) => !kit(s, preset) });
    const cachedSlot = async () => (await ledger(env)).find((s) => s.slotId === reopened.slotId
      && s.templateId === id && s.state === 'IdleCached');
    await until(cachedSlot, 'last host departure left a real IdleCached slot');
    assert.equal(template(await snapshot(op), id)?.inUse, false, 'IdleCached is not an active template user');

    await admin(op, { op: 'template_edit', id }, { accepts: (s) => s.setup?.id === id && s.setup.active });
    await op.waitForPosition((p) => p.x >= Math.floor(lobby.x) + 1000 && p.x < Math.floor(lobby.x) + 1016,
      { label: 'OP entered the edit area while the retired room is cached', timeoutMs: 45000 });
    await command(op, 'bo cancel');
    await until(async () => !(await ledger(env)).some((s) => s.slotId === 2147483647), 'cancelled edit released its reservation', 45000);
    assert.ok(await cachedSlot(), 'delete starts with an actual warm cache, not an already-cleared slot');
    assert.equal(template(await snapshot(op), id)?.inUse, false, 'cancelled edit leaves only the idle cache');
    await admin(op, { op: 'template_delete', id }, { accepts: (s) => !template(s, id) });
    await assert.rejects(fs.stat(path.join(dataDir(env), 'templates', id)), { code: 'ENOENT' });
    await until(async () => (await ledger(env)).find((s) => s.slotId === reopened.slotId)?.state === 'Empty',
      'template_delete automatically cleared the warm arena slot', 45000);
    t.diagnostic(`template ${id} was not in use, was editable, and deletion cleared IdleCached slot ${reopened.slotId}`);
  } catch (error) {
    if (game) {
      try {
        const saveTo = fileURLToPath(new URL('../out/debug-op-full-workflow-failure.png', import.meta.url));
        await game.client.screenshot({ maxWidth: 0, saveTo });
        t.diagnostic(`failure screenshot: ${saveTo}`);
      } catch (captureError) { t.diagnostic(`failure screenshot unavailable: ${captureError.message}`); }
    }
    throw error;
  } finally {
    try {
      if (game) {
        try { await bds.command(`deop ${JSON.stringify(game.name)}`); }
        finally { await game.stop(); }
      }
    } finally {
      // Best-effort recovery for failed runs; success-path cleanup is asserted above.
      for (const p of players) await p.command('bo quit').catch(() => {});
      if (roomId) await until(async () => !(await ledger(env)).some((s) => s.roomId === roomId), 'fixture room cleanup', 15000).catch(() => {});
      if (!op.ended && !bds.closed) {
        const s = await snapshot(op).catch(() => null);
        if (s?.setup?.active) await op.command('bo cancel').catch(() => {});
        if (s?.shop.some((p) => p.skuId === gun)) await admin(op, { op: 'shop_delete', skuId: gun }).catch(() => {});
        if (s && armory(s, gun)) await admin(op, { op: 'armory_remove', id: gun }).catch(() => {});
        if (s && armory(s, pistol)) await admin(op, { op: 'armory_remove', id: pistol }).catch(() => {});
        if (s && armory(s, unlisted)) await admin(op, { op: 'armory_remove', id: unlisted }).catch(() => {});
        if (s && kit(s, preset)) await admin(op, { op: 'kit_delete', id: preset }).catch(() => {});
        if (s && template(s, id) && !template(s, id).inUse) await admin(op, { op: 'template_delete', id }).catch(() => {});
        if (s && template(s, unused)) await admin(op, { op: 'template_delete', id: unused }).catch(() => {});
      }
      await bds.command(`deop ${opName}`).catch(() => {});
      await bds.command('execute in overworld run tickingarea remove e2e_admin_fixture').catch(() => {});
      await bds.command('execute in overworld run tickingarea remove e2e_authoring').catch(() => {});
    }
  }
});
