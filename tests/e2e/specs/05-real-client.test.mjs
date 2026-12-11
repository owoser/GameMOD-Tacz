import assert from 'node:assert/strict';
import { test } from 'node:test';
import { EventEmitter } from 'node:events';
import path from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import { fileURLToPath } from 'node:url';
import { action, decode, GAME_CLIENT_PACKETS, packetOffset, phase, receive, roomSync, screen, sendAdminCommand, sendRoomAction, waitAdminSnapshot } from '../lib/game-protocol.mjs';
import { assertRespawnHotbar, exerciseManualRespawn, fixtureRally } from '../lib/manual-respawn.mjs';
import { assertStaysClosed, clickClose, clickPixel, findPanel, hasActiveUnderline, hasPanelFill, panelBody, pressHotbar, primeGameplayInput, readNativePanel, screenshot, useWindowedViewport } from '../lib/native-ui.mjs';
import { LEVILAMINA_RUNTIME_PACKET_ID, makePacketRuntimeId, readUnsignedVarInt } from '../lib/ll-custom-packets.mjs';
import { attachRealClientObserver, launchRealClient, realClientCommand, waitForGameplay } from '../lib/real-client.mjs';
import { admit, assertSceneHotbar, authorTemplate, command, coords, createRoom, dataDir, delay, distance, giveKit, hotbarSlots, lobby, move, openServer, point, selector, until } from '../lib/test-env.mjs';

const enabled = process.env.E2E_REAL_CLIENT === '1';
const probeOnly = process.env.E2E_REAL_CLIENT_PROBE_ONLY === '1';

function aimAt(eye, target) {
  const dx = target.x - eye.x, dy = target.y - eye.y, dz = target.z - eye.z;
  return { yaw: Math.atan2(-dx, dz) * 180 / Math.PI, pitch: -Math.atan2(dy, Math.hypot(dx, dz)) * 180 / Math.PI };
}

function rounds(observer, slot, gunId) {
  const start = observer.bot.inventory?.hotbarStart ?? 36;
  const item = observer.bot.inventory?.slots?.[start + slot] ?? observer.bot.heldItem;
  const root = item?.nbt?.value;
  const tag = root?.tag?.value ?? root;
  if (tag?.GunId?.value !== gunId || !Number.isInteger(tag?.GunCurrentAmmoCount?.value)) return null;
  return tag.GunCurrentAmmoCount.value + Number(Boolean(tag.HasBulletInBarrel?.value));
}

async function shoot(game, observer, slot, gunId, impact) {
  const selected = await game.slot(slot, { timeoutMs: 10000 });
  assert.equal(selected.slot, slot, 'selected the real weapon slot');
  await game.call('release');
  await waitForGameplay(game);
  await primeGameplayInput(game);
  const world = await waitForGameplay(game);
  await until(async () => {
    try {
      await game.look({ ...aimAt(world.player.eye, impact), timeoutMs: 5000 });
      return true;
    } catch (err) {
      if (err?.code === 'busy') return false;
      throw err;
    }
  }, `aim ${gunId} at target`, 10000);
  const ads = await game.button({ button: 'use', action: 'down' });
  assert.ok(ads.held.includes('use'));
  try {
    await until(async () => (await game.world()).tick >= ads.tick + 30, 'TaCZ draw/aim delay');
    const ammo = await until(() => rounds(observer, slot, gunId) > 0 && rounds(observer, slot, gunId), `loaded ${gunId}`);
    const shot = await game.button({ button: 'attack', action: 'click', holdTicks: 2 });
    assert.ok(Number.isFinite(shot.tick), 'real BeDD GameInput trigger ran');
    await until(() => (rounds(observer, slot, gunId) ?? Infinity) < ammo, `authentic ${gunId} ammunition consumed`, 5000);
  } finally {
    await game.call('release');
  }
}

const supplySku = 'shop_double_kill_points';

async function readWallet(observer) {
  const text = await realClientCommand(observer, '/bo wallet');
  const balances = /击杀点:\s*(\d+)\s*·\s*竞技币:\s*(\d+)/u.exec(text);
  assert.ok(balances, `authoritative wallet output: ${text}`);
  return balances.slice(1).map(Number);
}

function wireUuidToBedrockString(wireUuid) {
  assert.match(wireUuid, /^[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}$/i, 'Bedrock PlayerList wire UUID');
  // bedrock-protocol's readUUID prints wire bytes without reversing the two little-endian mce::UUID uint64 halves.
  const bytes = Buffer.from(wireUuid.replaceAll('-', ''), 'hex');
  bytes.subarray(0, 8).reverse();
  bytes.subarray(8, 16).reverse();
  const hex = bytes.toString('hex');
  return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`;
}

async function clientProfiles(observer, player) {
  const profile = await until(() => {
    const p = observer.bot._client.profile;
    return p?.name === player && p.uuid && p;
  }, 'real client name and UUID from player list');
  return wireUuidToBedrockString(profile.uuid);
}

async function observePlayerUi(pid) {
  const openScreen = GAME_CLIENT_PACKETS.find(({ name }) => name === 'bedrockops:ui_open_screen');
  const openScreenId = makePacketRuntimeId(openScreen.name, openScreen.version);
  const roomStateId = makePacketRuntimeId('bedrockops:room_state_sync', openScreen.version);
  const roomActionId = makePacketRuntimeId('bedrockops:room_action', openScreen.version);
  const gunsmithActionId = makePacketRuntimeId('bedrockops:gunsmith_action', openScreen.version);
  const counts = { inventory_transaction: 0, 'player_auth_input:start_using_item': 0, 'bedrockops:ui_open_screen': 0 };
  const packets = new EventEmitter();
  const llPackets = [];
  let llPacketOffset = 0, gunsmithActions = 0;
  const roomActions = new Map();
  let hostDraft;
  let latestFeedback = null;
  class ObservedWebSocket extends globalThis.WebSocket {
    constructor(...args) {
      super(...args);
      this.addEventListener('message', ({ data }) => {
        // Inspect live BeDD tap frames before bedboo drops unknown packet 201.
        if (!(data instanceof ArrayBuffer) || data.byteLength < 25) return;
        const frame = Buffer.from(data);
        if ((frame[5] & 1) || frame.readUInt32LE(0) !== frame.length - 4) return;
        try {
          const { value, nextOffset } = readUnsignedVarInt(frame, 24);
          const packetId = Number(value & 0x3ffn);
          if (frame[4] === 2 && packetId === 30) ++counts.inventory_transaction;
          if (packetId !== LEVILAMINA_RUNTIME_PACKET_ID || nextOffset + 8 >= frame.length) return;
          const runtimeId = frame.readBigUInt64LE(nextOffset);
          const payload = frame.subarray(nextOffset + 8);
          if (frame[4] === 2) {
            if (runtimeId === gunsmithActionId) ++gunsmithActions;
            if (runtimeId === roomActionId) {
              roomActions.set(payload[0], (roomActions.get(payload[0]) ?? 0) + 1);
              if (payload[0] === action.host) hostDraft = decode('room_action', payload).data;
            }
          }
          if (frame[4] !== 1) return;
          let name;
          if (runtimeId === openScreenId) {
            name = 'bedrockops:ui_open_screen';
            ++counts[name];
          } else if (runtimeId === roomStateId) {
            name = 'bedrockops:room_state_sync';
            if (payload[0] === roomSync.feedback) latestFeedback = decode('room_state_sync', payload).data;
          }
          if (name) {
            const packet = { name, payload, offset: llPacketOffset++, at: Date.now() };
            llPackets.push(packet);
            if (llPackets.length > 2000) llPackets.shift();
            packets.emit('packet', packet);
          }
        } catch { /* Packet diagnostics must not affect the observer or test. */ }
      });
    }
  }
  const observer = await attachRealClientObserver(pid, { WebSocket: ObservedWebSocket });
  const raw = observer.bot._client;
  const onServerbound = ({ name, params, replay }) => {
    if (replay || name !== 'player_auth_input') return;
    const flags = params?.input_data;
    if (flags?.start_using_item || flags?.includes?.('start_using_item')) ++counts['player_auth_input:start_using_item'];
  };
  raw.on('serverbound', onServerbound);
  return {
    ...observer,
    llPackets,
    get llPacketOffset() { return llPacketOffset; },
    get position() { return observer.bot.entity?.position; },
    countRoomAction(kind) { return roomActions.get(kind) ?? 0; },
    get hostDraft() { return hostDraft; },
    waitForLlPacket(predicate, { label, timeoutMs }) {
      const existing = llPackets.find(predicate);
      if (existing) return Promise.resolve(existing);
      return new Promise((resolve, reject) => {
        const timer = setTimeout(() => finish(reject, new Error(`Real client timed out waiting for ${label}`)), timeoutMs);
        function finish(settle, value) {
          clearTimeout(timer);
          packets.off('packet', onPacket);
          settle(value);
        }
        function onPacket(packet) {
          try { if (predicate(packet)) finish(resolve, packet); }
          catch (error) { finish(reject, error); }
        }
        packets.on('packet', onPacket);
      });
    },
    close() { raw.off('serverbound', onServerbound); observer.close(); },
    trackGunsmith() {
      const before = gunsmithActions, previousFeedback = latestFeedback;
      return () => ({
        'bedrockops:gunsmith_action': gunsmithActions - before,
        actionFeedback: latestFeedback === previousFeedback ? null : latestFeedback,
      });
    },
    async readPanel(game, label, trigger) {
      const before = { ...counts };
      const started = performance.now();
      await trigger?.();
      try {
        return await readNativePanel(game, label);
      } catch (error) {
        if (error.message.startsWith('Timed out waiting for ')) {
          const packets = Object.fromEntries(Object.entries(counts).map(([name, total]) => [name, total - before[name]]));
          error.message += `; BeDD tap ${Math.round(performance.now() - started)}ms: ${JSON.stringify(packets)}`;
        }
        throw error;
      }
    },
  };
}

async function exercisePlayerUi(env, host, game, observer, player, uuid, kitId) {
  const bds = env.client;
  const db = new DatabaseSync(path.join(dataDir(env), 'gamemod.db'), { readOnly: true });
  try {
    const supply = () => db.prepare('SELECT quantity, active_matches_remaining AS active FROM player_supplies WHERE uuid = ? AND sku_id = ?').get(uuid, supplySku);
    await assertSceneHotbar(bds, player, 'lobby', { inventoryBot: observer.bot });
    await useWindowedViewport(game);
    await screenshot(game, 'hotbar');
    // Aim the real player's right-click at the sky to exclude block use.
    await game.look({ yaw: 0, pitch: -72 });
    const hub = await observer.readPanel(game, 'PlayerHub', () => pressHotbar(game, hotbarSlots.lobby.lobby_hub));
    await screenshot(game, 'hub');
    await clickClose(game, hub);
    await assertStaysClosed(game, 'PlayerHub ×');

    await observer.readPanel(game, 'ArmoryShop', () => pressHotbar(game, hotbarSlots.lobby.armory_shop));
    await game.call('key', { key: 'ESC' });
    await assertStaysClosed(game, 'ArmoryShop ESC');

    const before = await readWallet(observer);
    const grantOffset = packetOffset(host);
    sendAdminCommand(host, { op: 'grant_test_currency', targetUuid: uuid, killPoints: 42, arenaCoins: 610 });
    const grant = await receive(host, 'room_state_sync', { offset: grantOffset, accepts: (p) => p.kind === roomSync.feedback });
    assert.equal(grant.data.ok, true, grant.data.message);
    assert.deepEqual(await readWallet(observer), [before[0] + 42, before[1] + 610]);

    // Read the current quote through another authorized client; the purchase
    // itself is submitted exclusively by the real player's Shop GUI.
    const catalogOffset = packetOffset(host);
    await command(host, 'bo shop');
    const quote = (await receive(host, 'economy_sync', { offset: catalogOffset, accepts: (p) => p.kind === 0 })).data;
    const supplies = quote.items.filter((p) => p.enabled && p.category === 'supply');
    const index = supplies.findIndex((p) => p.skuId === supplySku);
    assert.ok(index >= 0, 'repeatable test supply is listed');
    const product = supplies[index];
    assert.equal(product.currency, 'arena_coins');
    assert.ok(product.price > 0 && product.price <= 610 && quote.catalogHash);
    const initialSupply = supply()?.quantity ?? 0;
    const shop = await observer.readPanel(game, 'Shop before purchase', () => pressHotbar(game, hotbarSlots.lobby.armory_shop));
    const s = panelBody(shop);
    await clickPixel(game, shop, s.x + 6.5 * s.w / 7, s.y + 9 * s.unit);
    await screenshot(game, 'shop');
    const rowHeight = 36 * s.unit;
    const capacity = Math.floor((s.h - 48 * s.unit) / rowHeight);
    assert.ok(index < capacity, 'test supply is visible without scrolling');
    await clickPixel(game, shop, s.x + s.w - (supplies.length > capacity ? 39 : 30) * s.unit,
      s.y + 48 * s.unit + index * rowHeight + 16 * s.unit);
    const dialog = await until(async () => {
      const frame = findPanel(await screenshot(game));
      return frame && frame.w < shop.w * 0.8 && frame;
    }, 'Shop purchase confirmation dialog');
    await clickPixel(game, dialog, dialog.x + dialog.w * 0.75, dialog.y + dialog.h - 17 * dialog.unit);
    await until(() => supply()?.quantity === initialSupply + product.grantQuantity, 'authoritative purchased supply quantity');
    await game.call('key', { key: 'ESC' });
    await waitForGameplay(game);
    assert.deepEqual(await readWallet(observer), [before[0] + 42, before[1] + 610 - product.price]);

    const inventory = await observer.readPanel(game, 'SupplyCenter', () => realClientCommand(observer, '/bo supply'));
    const i = panelBody(inventory);
    const tabWidth = Math.min(81 * i.unit, (i.w - 8 * i.unit) / 3);
    await clickPixel(game, inventory, i.x + 1.5 * tabWidth + 4 * i.unit, i.y + 9 * i.unit);
    await screenshot(game, 'supply');
    await game.call('key', { key: 'ESC' });
    await waitForGameplay(game);

    const loadoutsOffset = packetOffset(host);
    await command(host, 'bo loadout');
    const { presets, weapons } = await receive(host, 'gunsmith_sync', { offset: loadoutsOffset });
    assert.equal(weapons.find((p) => p.gunId === 'tacz:ak47')?.weaponType, 'rifle');
    assert.ok(presets.some((p) => p.presetId === kitId && p.primaryGunId === 'tacz:ak47'));
    const smith = await observer.readPanel(game, 'Gunsmith', () => pressHotbar(game, hotbarSlots.lobby.gunsmith_kit));
    const a = panelBody(smith), unit = a.unit;
    const compact = a.w / unit < 390 || a.h / unit < 211;
    const left = Math.max(76, Math.min(115, a.w / unit * 0.20));
    const right = Math.max(115, Math.min(190, a.w / unit * 0.34));
    const middleRight = a.x + a.w - (compact ? 5 : right + 11) * unit;
    const middleLeft = a.x + (compact ? 5 : left + 11) * unit;
    const loadout = () => db.prepare('SELECT base_kit_id AS kit, primary_json AS primaryGun, secondary_json AS secondaryGun FROM player_loadouts WHERE uuid = ? AND slot_index = 1').get(uuid);
    assert.notEqual(loadout()?.kit, kitId, 'fixture kit is not already cloned');
    const cloneX = compact ? a.x + a.w / 2 : a.x + (5 + left / 2) * unit;
    const gunsmithEvidence = observer.trackGunsmith();
    let saved;
    try {
      await clickPixel(game, smith, cloneX, a.y + (compact ? 69 : 90) * unit);
      const tabW = (middleRight - middleLeft) / 3;
      // Compact has a 19-unit pane strip; wide has the 16-unit assembly heading.
      const tabY = a.y + (compact ? 19 + 5 : 5 + 16) * unit;
      await until(async () => hasActiveUnderline(await screenshot(game), middleLeft + 2 * tabW, tabY + 15 * unit, tabW, unit),
        'Gunsmith Presets tab rendered as selected');
      // ClientUiHost::gunsmith: the wider weapon preview doesn't move the
      // Presets search field or the first row's Clone button.
      const focusPresetSearch = () => clickPixel(game, smith, (middleLeft + middleRight) / 2, a.y + (compact ? 50 : 48) * unit);
      const clickFirstClone = () => clickPixel(game, smith, middleRight - 23 * unit, a.y + (compact ? 68 : 73) * unit);
      await focusPresetSearch();
      await delay(150);
      await game.call('text', { text: `${kitId}xy`, delayMs: 20 });
      await delay(180);
      // One Backspace must leave the first typo character in place. A double
      // deletion would reveal the result early and send an unwanted clone.
      await game.call('key', { key: 'BACK' }); // BeDD protocol spelling for Backspace.
      await delay(180);
      await clickFirstClone();
      await delay(180);
      assert.equal(gunsmithEvidence()['bedrockops:gunsmith_action'], 0, 'one Backspace cannot remove both typo characters');
      assert.notEqual(loadout()?.kit, kitId, 'remaining typo cannot clone the fixture preset');
      await focusPresetSearch();
      await delay(150);
      await game.call('key', { key: 'BACK' }); // BeDD protocol spelling for Backspace.
      await delay(180);
      await clickFirstClone();
      saved = await until(() => { const row = loadout(); return row?.kit === kitId && row; }, 'Gunsmith clone persisted the selected kit');
    } catch (error) {
      if (error.message.startsWith('Timed out waiting for Gunsmith')) {
        const packets = gunsmithEvidence();
        const saveTo = fileURLToPath(new URL('../out/debug-timeout-gunsmith-clone.png', import.meta.url));
        let evidence;
        try {
          const shot = await game.screenshot({ maxWidth: 0, saveTo });
          evidence = shot.data?.length ? `screenshot=${saveTo}` : 'screenshot returned no data';
        } catch (captureError) { evidence = `screenshot failed: ${captureError.message}`; }
        let row;
        try { row = loadout() ?? null; }
        catch (readError) { row = { error: readError.message }; }
        error.message += `; expectedKit=${kitId}; loadout=${JSON.stringify(row)}; smith=${JSON.stringify(smith)}; compact=${compact}; BeDD tap=${JSON.stringify(packets)}; ${evidence}`;
      }
      throw error;
    }
    assert.equal(JSON.parse(saved.primaryGun).gunId, 'tacz:ak47');
    assert.equal(JSON.parse(saved.secondaryGun).gunId, 'tacz:rpg7');
    await screenshot(game, 'gunsmith');
    const tabW = (middleRight - middleLeft) / 3;
    const tabY = a.y + (compact ? 24 : 21) * unit;
    await clickPixel(game, smith, middleLeft + 1.5 * tabW, tabY + 8 * unit);
    await until(async () => hasActiveUnderline(await screenshot(game), middleLeft + tabW, tabY + 15 * unit, tabW - 2 * unit, unit),
      'Gunsmith Weapons tab rendered as selected');
    // Rifle is the first available type following All (the fixture lists an AK).
    const groupY = a.y + 42 * unit; // Both assembly layouts start filters at y=42.
    const primaryTypes = new Set(weapons.filter((p) => p.category === 'primary').map((p) => p.weaponType || 'other'));
    const groupColumns = Math.min(1 + primaryTypes.size, Math.max(1, Math.floor((middleRight - middleLeft) / unit / 43)));
    const groupW = (middleRight - middleLeft) / groupColumns;
    const rifleX = middleLeft + (groupColumns > 1 ? groupW : 0);
    const rifleY = groupY + (groupColumns > 1 ? 0 : 16 * unit);
    await clickPixel(game, smith, rifleX + (groupW - 2 * unit) / 2, rifleY + 7 * unit);
    await until(async () => hasActiveUnderline(await screenshot(game), rifleX, rifleY + 13 * unit, groupW - 2 * unit, unit),
      'Gunsmith TaCZ Rifle category rendered as selected');
    await screenshot(game, 'gunsmith-weapons');
    // In compact mode cloning leaves us on the assembly pane. Return to the
    // loadout pane before clicking the now-enabled inspection button.
    if (compact) {
      const paneW = a.w / 3;
      await clickPixel(game, smith, a.x + paneW / 2, a.y + 8 * unit);
      await until(async () => hasActiveUnderline(await screenshot(game), a.x, a.y + 15 * unit, paneW - 2 * unit, unit),
        'Gunsmith loadout pane selected for inspection');
    }
    const inspect = observer.trackGunsmith();
    const leftWidth = compact ? a.w - 10 * unit : (left - 10) * unit;
    const inspectX = a.x + 5 * unit + leftWidth * (compact ? 0.79 : 0.5);
    const inspectY = compact ? a.y + (19 + 5 + 56 + 8) * unit : a.y + a.h - 16 * unit;
    await clickPixel(game, smith, inspectX, inspectY);
    const started = await until(() => {
      const feedback = inspect().actionFeedback;
      return feedback?.code === 'inspect_started' && feedback;
    }, 'real Gunsmith received inspect_started');
    assert.deepEqual([started.ok, started.gunId, started.allowModify], [true, 'tacz:ak47', true], started.message);
    await waitForGameplay(game);
    await until(() => rounds(observer, 0, 'tacz:ak47') === 0, 'real preview slot holds empty AK-47');
    await assertSceneHotbar(bds, player, 'lobby');
    await screenshot(game, 'gunsmith-inspect');
    const returning = observer.trackGunsmith();
    await observer.readPanel(game, 'Gunsmith after inspection', () => game.call('key', { key: 'G' }));
    const stopped = await until(() => {
      const feedback = returning().actionFeedback;
      return feedback?.code === 'inspect_stopped' && feedback;
    }, 'G key stopped real Gunsmith inspection');
    assert.equal(stopped.ok, true, stopped.message);
    const noPreview = () => {
      const inv = observer.bot.inventory;
      const start = inv.hotbarStart ?? 36;
      const empty = (item) => !item || item.count === 0 || item.name === 'air';
      return empty(inv.slots[start]) && inv.slots.slice(inv.inventoryStart ?? 9, start).every(empty);
    };
    await until(noPreview, 'G key cleared temporary gun and backpack');
    await assertSceneHotbar(bds, player, 'lobby', { inventoryBot: observer.bot });
    await game.call('key', { key: 'ESC' });
    await waitForGameplay(game);
  } finally { db.close(); }
}

async function exerciseWaiting(host, game, observer, player, arena, kitId, uuid, env) {
  // Open the real PlayerHub again, then browse the room list via its first tile.
  const hub = await observer.readPanel(game, 'PlayerHub for room browsing', () => pressHotbar(game, hotbarSlots.lobby.lobby_hub));
  const body = panelBody(hub);
  const tileTop = body.h / body.unit < 142 ? 66 : 89;
  const roomLobby = await observer.readPanel(game, 'RoomLobby',
    () => clickPixel(game, hub, body.x + body.w / 6, body.y + (tileTop + 10) * body.unit));
  const list = panelBody(roomLobby);
  // ClientUiHost::roomLobby: the shorter code field leaves room for 房间码加入.
  const inputWidth = Math.min(106 * list.unit, 0.33 * list.w);
  const joinWidth = Math.min(70 * list.unit, 0.28 * list.w);
  await screenshot(game, 'lobby');
  await delay(150);
  await clickPixel(game, roomLobby, list.x + inputWidth / 2, list.y + 9 * list.unit);
  await delay(150);
  await game.call('text', { text: arena.code, delayMs: 20 });
  await delay(150);
  const joinOffset = packetOffset(observer);
  const pick = await observer.readPanel(game, 'automatic TeamPicker after joining', async () => {
    await clickPixel(game, roomLobby, list.x + inputWidth + 3 * list.unit + joinWidth / 2, list.y + 9 * list.unit);
    const { data } = await receive(observer, 'ui_open_screen', {
      offset: joinOffset, accepts: (p) => p.kind === screen.waiting && p.data.roomId === arena.roomId,
    });
    assert.equal(data.team, 'unassigned', 'first join has no server-confirmed team');
  });
  const gather = fixtureRally(arena);
  await until(() => observer.position && distance(observer.position, gather) < 1, 'real player in SGPK waiting area');
  await assertSceneHotbar(env.client, player, 'waiting', { inventoryBot: observer.bot });
  const teamOffset = packetOffset(host);
  sendRoomAction(host, action.team, { team: 'red' });
  await receive(host, 'room_state_sync', {
    offset: teamOffset, accepts: (p) => p.kind === roomSync.waiting && p.data.team === 'red',
  });
  const waitForOwnSnapshot = (offset, accepts) => receive(observer, 'room_state_sync', {
    offset, accepts: (p) => p.kind === roomSync.waiting && p.data.roomId === arena.roomId && accepts(p.data),
  });
  const p = panelBody(pick), u = p.unit;
  const shortPick = p.h / u < 145;
  const pickFoot = p.y + p.h - (shortPick ? 19 : 24) * u;
  const cardTop = p.y + (shortPick ? 28 : 37) * u;
  const gap = Math.max(30 * u, Math.min(50 * u, .12 * p.w));
  const cardW = (p.w - gap) / 2;
  const teamActions = observer.countRoomAction(action.team);
  await clickPixel(game, pick, p.x + cardW * .5, (cardTop + pickFoot - 6 * u) / 2);
  await clickPixel(game, pick, p.x + p.w - cardW * .5, (cardTop + pickFoot - 6 * u) / 2);
  await delay(200);
  assert.equal(observer.countRoomAction(action.team), teamActions, 'choosing either card only updates the local selection');
  await screenshot(game, 'team-picker');
  const confirmOffset = packetOffset(observer);
  await clickPixel(game, pick, p.x + p.w / 2, (pickFoot + p.y + p.h) / 2);
  await waitForOwnSnapshot(confirmOffset, (d) => d.team === 'blue' && !d.ready);
  assert.equal(observer.countRoomAction(action.team), teamActions + 1, 'confirm submitted exactly one SelectTeam');

  await delay(150);
  const waiting = await observer.readPanel(game, 'briefing after team confirmation');
  const a = panelBody(waiting), short = a.h / a.unit < 165;
  assert.ok(a.w / a.unit >= 385 && a.h / a.unit >= 190, 'this evidence viewport must show the two-column briefing');
  const footH = (short ? 18 : 24) * a.unit, footW = (a.w - 8 * a.unit) / 3;
  const loadoutY = a.y + (short ? 21 : 25) * a.unit + 3 * a.unit;
  const loadoutH = a.y + a.h - footH - loadoutY - 3 * a.unit;
  const loadoutX = a.x + .58 * (a.w - 6 * a.unit) + 6 * a.unit;
  const inset = (loadoutH / a.unit < 62 ? 3 : 5) * a.unit;
  const innerH = loadoutH - 2 * inset;
  const tabStride = (a.x + a.w - loadoutX - 2 * inset) / 6; // 5 custom slots + known fixture preset.
  const tabY = loadoutY + inset + (innerH / a.unit >= 105 ? 17 : 0) * a.unit;
  const selectionOffset = packetOffset(observer);
  await clickPixel(game, waiting, loadoutX + inset + (tabStride - 2 * a.unit) / 2,
    tabY + (innerH / a.unit < 86 ? 6.5 : 8.5) * a.unit);
  await waitForOwnSnapshot(selectionOffset, (d) => d.loadoutRef === 'custom:1' && d.loadoutName.includes(kitId));
  const db = new DatabaseSync(path.join(dataDir(env), 'gamemod.db'), { readOnly: true });
  try {
    const selected = db.prepare('SELECT last_loadout_ref AS ref FROM player_preferences WHERE uuid = ?');
    await until(() => selected.get(uuid)?.ref === 'custom:1', 'waiting player persisted their cloned Gunsmith loadout');
  } finally { db.close(); }
  // Temporarily transfer room ownership without elevating the real account.
  // The existing host rejoins the same arena as the red live-combat peer.
  const transferOffset = packetOffset(observer);
  await command(host, 'bo quit');
  await waitForOwnSnapshot(transferOffset, (d) => d.isHost === true);
  await assertSceneHotbar(env.client, player, 'waiting', { host: true, inventoryBot: observer.bot });
  await command(host, `bo join ${arena.code}`);
  const redOffset = packetOffset(host);
  sendRoomAction(host, action.team, { team: 'red' });
  await receive(host, 'room_state_sync', {
    offset: redOffset, accepts: (p) => p.kind === roomSync.waiting && p.data.team === 'red',
  });
  await delay(200);
  await screenshot(game, 'waiting'); // Capture 一键准备, before it changes to 取消准备.
  const readyOffset = packetOffset(observer);
  await clickPixel(game, waiting, a.x + footW / 2, a.y + a.h - footH / 2);
  await waitForOwnSnapshot(readyOffset, (d) => d.ready && d.team === 'blue' && d.loadoutRef === 'custom:1');
  await exerciseHostConsole(game, observer, arena, waiting, a.x + 1.5 * footW + 4 * a.unit, a.y + a.h - footH / 2);
  await game.call('key', { key: 'ESC' });
  await waitForGameplay(game);
}

async function exerciseHostConsole(game, observer, arena, waiting, x, y) {
  const hostSnapshot = (offset) => receive(observer, 'room_state_sync', {
    offset, accepts: (p) => p.kind === roomSync.host && p.data.roomId === arena.roomId,
  });
  let before;
  const consolePanel = await observer.readPanel(game, 'room owner console', async () => {
    const offset = packetOffset(observer);
    await clickPixel(game, waiting, x, y);
    before = (await hostSnapshot(offset)).data;
  });
  assert.equal(before.botsEnabled, false, 'fresh room has AI Bot turned off');
  const a = panelBody(consolePanel), u = a.unit;
  assert.ok(a.w / u >= 350 && a.h / u >= 200, 'both host console columns must be visible');
  const rulesW = .55 * a.w - 5 * u;
  const step = Math.max(16 * u, Math.min(20 * u, (a.h - 40 * u) / 10));
  const countY = a.y + 17 * u + 8 * step;
  const difficultyY = countY + step;
  const countX = a.x + rulesW - 18 * u;
  const frame = await screenshot(game, 'host-console');
  assert.ok(hasPanelFill(frame, countX + 4 * u, countY + 4 * u), 'AI count + button is rendered disabled');
  assert.ok(hasPanelFill(frame, a.x + 4 * u, difficultyY + 4 * u), 'AI difficulty button is rendered disabled');
  const actions = observer.countRoomAction(action.host);
  await clickPixel(game, consolePanel, countX + 9 * u, countY + 8 * u);
  await clickPixel(game, consolePanel, a.x + rulesW / 2, difficultyY + 8 * u);
  const offset = packetOffset(observer);
  await clickPixel(game, consolePanel, a.x + rulesW / 2, a.y + a.h - 9 * u);
  const after = (await hostSnapshot(offset)).data;
  assert.equal(observer.countRoomAction(action.host), actions + 1, 'only Apply sent a host update');
  const botSettings = ({ botsEnabled, botTargetCount, botDifficulty }) => [botsEnabled, botTargetCount, botDifficulty];
  assert.deepEqual(botSettings(observer.hostDraft), botSettings(before), 'disabled AI controls did not edit the submitted draft');
  assert.deepEqual(botSettings(after), botSettings(before), 'server acknowledged the unchanged AI configuration');
}

async function exerciseRespawnUi(env, game, observer, player, attacker, arena) {
  let waiting;
  const before = observer.countRoomAction(action.respawnNow);
  const clickRespawn = (panel) => {
    const a = panelBody(panel), footH = (a.h / a.unit < 155 ? 20 : 24) * a.unit;
    return clickPixel(game, panel, a.x + a.w / 2, a.y + a.h - footH / 2);
  };
  await exerciseManualRespawn(observer, arena, () => env.client.command(
    `damage ${selector(player)} 100 entity_attack entity ${selector(attacker.username)}`,
  ), {
    async pressDuringCooldown() {
      waiting = await observer.readPanel(game, 'automatic deployment screen on death');
      await clickRespawn(waiting);
    },
    async press() {
      await assertRespawnHotbar(env.client, player);
      // After respawnReady=true the overlay is still locked. Capture its ready
      // state and verify those former navigation hit targets are not rendered.
      await delay(150);
      assert.equal(observer.countRoomAction(action.respawnNow), before, 'clicking the cooldown button sent no RespawnNow');
      const picture = await screenshot(game, 'deploy-respawn');
      const { x, y, w, unit: u } = waiting;
      for (const position of [20, 60]) {
        assert.ok(hasPanelFill(picture, x + w - position * u, y + 9 * u, 'header'),
          'deployment header has neither Close nor PlayerHub controls');
      }
      const body = panelBody(waiting);
      assert.ok(hasPanelFill(picture, body.x + body.w - 6 * u, body.y + 5 * u, 'header'),
        'deployment status bar has a plain score plate rather than the briefing team switch');
      if (body.w / u > 480) {
        for (const edge of [body.x + 8 * u, body.x + body.w - 8 * u]) {
          assert.ok(hasPanelFill(picture, edge, body.y + body.h * .48), 'wide deployment has clean sides around the centered loadout');
        }
      }
      const offset = packetOffset(observer);
      const teamActions = observer.countRoomAction(action.team);
      await clickClose(game, waiting); // Click the former × hit target.
      await clickPixel(game, waiting, x + w - 60 * u, y + 14 * u);
      await clickPixel(game, waiting, body.x + body.w - 30 * u, body.y + 10 * u);
      await game.call('key', { key: 'ESC' });
      assert.equal(observer.countRoomAction(action.team), teamActions, 'deployment cannot send a team switch');
      assert.equal((await game.world()).mouseGrabbed, false, 'deployment cannot be dismissed while pending');
      assert.ok(!observer.llPackets.some((p) => p.offset >= offset && p.name === 'bedrockops:ui_open_screen'
        && [screen.hub, screen.close].includes(p.payload[0])), 'former targets sent neither PlayerHub nor CloseAll');
      await clickRespawn(waiting);
    },
  });
  assert.equal(observer.countRoomAction(action.respawnNow), before + 1, 'enabled native button sent exactly one RespawnNow');
  await assertStaysClosed(game, 'deployment after manual respawn');
}

test('05: real companion native UI and manual respawn, TaCZ trigger and RPG protection positive control', {
  skip: !enabled, timeout: 600000,
}, async (t) => {
  const env = await openServer(t);
  const host = await admit(env, 'E2E_LivePartner');
  const id = `e2e_live_${process.pid}`;
  const kitId = `${id}_kit`;
  const guns = [['tacz:ak47', 'tacz:762x39'], ['tacz:rpg7', 'tacz:rpg_rocket']];
  await authorTemplate(env, host, id);
  const bds = env.client;
  const settle = async (ticks, label) => {
    const start = (await bds.server()).tick;
    await until(async () => (await bds.server()).tick >= start + ticks, label);
  };
  // authorTemplate granted OP. Let the 20-tick OP refresh finish before
  // clearing the lobby toolbar and giving the first fixture weapon.
  await settle(21, 'server has refreshed host OP status');
  let game, observer;
  const listed = [];
  const admin = async (payload) => {
    const offset = packetOffset(host);
    sendAdminCommand(host, payload);
    const { data } = await receive(host, 'room_state_sync', { offset, accepts: (p) => p.kind === roomSync.feedback });
    assert.equal(data.ok, true, `${payload.op}: ${data.message}`);
  };
  let failure, hostedArena;
  try {
    for (const [index, [gun, ammo]] of guns.entries()) {
      const offset = packetOffset(host);
      sendAdminCommand(host, { op: 'request_snapshot' });
      const current = await waitAdminSnapshot(host, { offset });
      const category = index === 0 ? 'primary' : 'secondary';
      // Reuse an armory row if an earlier spec imported the same weapon.
      const existing = current.armory.find((item) => item.enabled && item.category === category && item.taczEntityId === gun);
      const itemId = existing?.id ?? `${id}_${index}`;
      if (!existing) {
        await command(bds, `clear ${selector(host.username)}`);
        await command(host, `tacz give gun ${gun}`);
        host.bot.setQuickBarSlot(1);
        await settle(3, 'server processed host switching away from the gun');
        host.bot.setQuickBarSlot(0);
        await until(() => host.bot.heldItem?.name === 'modern_kinetic_gun' || host.bot.heldItem?.name === 'tacz:modern_kinetic_gun', 'fixture holder selected TaCZ weapon');
        await settle(3, 'server processed host switching back to the gun');
        await command(bds, `testfor ${selector(host.username, ',hasitem={item=tacz:modern_kinetic_gun,location=slot.hotbar,slot=0}')}`);
        await command(host, `bo armory add ${category} ${itemId} ${itemId} --ammo ${ammo}`);
      }
      // A normal player must have access to the catalog weapon before the
      // native 3D inspection; registering it in the armory alone isn't enough.
      const skuId = `${id}_free_${index}`;
      await admin({ op: 'armory_to_shop', id: itemId, skuId, price: 0, currency: 'kill_points' });
      listed.push(skuId);
    }
    await giveKit(env, host, kitId, { guns });
    // Keep the fixture host behind the lobby view and out of the joining player's hitbox.
    await move(env, host, { x: lobby.x + 4, y: lobby.y, z: lobby.z - 4 });
    game = await launchRealClient({ slot: Number(process.env.E2E_REAL_CLIENT_SLOT ?? '1') });
    const joined = await game.client.join({ port: env.port });
    assert.equal(joined.joined, true);
    await waitForGameplay(game.client);
    observer = await observePlayerUi(game.pid);
    const player = await until(async () => (await env.client.server()).players.find(({ name }) => name !== host.username)?.name,
      'real player on the owned BDS');
    const uuid = await clientProfiles(observer, player);
    // Fail if the dedicated clone was left OP; don't repair the inventory
    // under test or silently let it run with administrative privileges.
    const adminAccess = await observer.bot._bedrock.commands.request('/bo admin', { timeout: 8000 });
    assert.equal(adminAccess.success_count, 0, 'real companion joined as a regular player');
    await exercisePlayerUi(env, host, game.client, observer, player, uuid, kitId);
    const arena = hostedArena = await createRoom(env, host, id);
    await exerciseWaiting(host, game.client, observer, player, arena, kitId, uuid, env);
    if (probeOnly) {
      await realClientCommand(observer, '/bo quit');
      return;
    }
    const startOffset = packetOffset(host);
    await command(env.client, `bo force start ${arena.roomId}`);
    await receive(host, 'hud_match_state', { offset: startOffset, timeoutMs: 20000, accepts: (p) => p.phase === phase.playing && p.code === arena.code });
    if (!(await game.client.world()).mouseGrabbed) await game.client.call('key', { key: 'ESC' });
    await waitForGameplay(game.client);
    const start = (await bds.server()).tick;
    await until(async () => (await bds.server()).tick >= start + 60, 'spawn protection expired for both controls');
    await move(env, player, point(arena, 5.5, 1, 9.5), arena.dimensionId);
    await move(env, host, point(arena, 9.5, 1, 9.5), arena.dimensionId);
    const health = host.health;
    assert.ok(health > 0);
    await shoot(game.client, observer, 0, 'tacz:ak47', { ...host.position, y: host.position.y + 1.2 });
    await until(() => host.health < health, 'enemy loses HP from the real AK round');
    t.diagnostic(`real AK: ammo consumed, target HP ${health} → ${host.health}`);

    // Same enemy, lateral to the projectile lane: only the radius can hit.
    // Approach the protected glass panel from the +Z (south) face so the impact
    // sits on the open face z=10.0 rather than inside the glass voxel [9,10).
    await move(env, player, point(arena, 12.5, 1, 14.5), arena.dimensionId);
    const victim = point(arena, 9.55, 1, 10.5);
    await move(env, host, victim, arena.dimensionId);
    const panel = point(arena, 12, 2, 9);
    await command(bds, `effect "${host.username}" instant_health 1 5 true`);
    await until(() => host.health >= health, 'enemy healed before independent blast control');
    await command(bds, `testforblock ${coords(panel)} minecraft:glass`);
    const hpBeforeBlast = host.health, samples = [], effects = [];
    const record = () => { if (host.position) samples.push(distance(host.position, victim)); };
    const recordFx = (p) => {
      const location = p.position ?? (p.coordinates && Object.fromEntries(Object.entries(p.coordinates).map(([axis, value]) => [axis, value / 8])));
      if (/explosion|explode/i.test(String(p.event ?? p.sound_id ?? p.name)) && location && distance(location, panel) < 4) effects.push(p);
    };
    host.bot.on('move', record);
    host.bot._client.on('level_event', recordFx);
    host.bot._client.on('level_sound_event', recordFx);
    host.bot._client.on('play_sound', recordFx);
    try {
      await shoot(game.client, observer, 1, 'tacz:rpg7', point(arena, 12.5, 2.5, 9.5));
      await until(() => effects.length > 0, 'in-range RPG explosion particle or sound packet');
      await until(() => host.health < hpBeforeBlast, 'off-axis unprotected enemy takes radius damage');
      await until(() => samples.some((displacement) => displacement > 0.15 && displacement < 3), 'enemy non-teleport blast displacement');
      await command(bds, `testforblock ${coords(panel)} minecraft:glass`);
      t.diagnostic(`real RPG: HP ${hpBeforeBlast} → ${host.health}, displacement samples=${JSON.stringify(samples.slice(-8))}, explosionFx=${effects.length}, glass preserved`);
    } finally {
      host.bot.off('move', record);
      host.bot._client.off('level_event', recordFx);
      host.bot._client.off('level_sound_event', recordFx);
      host.bot._client.off('play_sound', recordFx);
    }
    // Synthetic lethal hits test the respawn contract separately from the
    // real TaCZ projectile evidence above. The protocol peer exercises the
    // server's rejection; the real client proves the disabled/enabled UI path.
    await exerciseManualRespawn(host, arena, () => bds.command(
      `damage ${selector(host.username)} 100 entity_attack entity ${selector(player)}`,
    ));
    await exerciseRespawnUi(env, game.client, observer, player, host, arena);
    await realClientCommand(observer, '/bo quit');
    await until(() => observer.position && distance(observer.position, lobby) < 1, 'real player back in lobby');
  } catch (error) {
    failure = error;
    if (game) {
      try {
        const saveTo = fileURLToPath(new URL('../out/debug-real-client-failure.png', import.meta.url));
        await game.client.screenshot({ maxWidth: 0, saveTo });
        t.diagnostic(`failure screenshot: ${saveTo}`);
      } catch (captureError) { t.diagnostic(`failure screenshot unavailable: ${captureError.message}`); }
    }
    throw error;
  } finally {
    const cleanup = [];
    const attempt = async (label, run) => {
      try { await run(); }
      catch (error) { cleanup.push(new Error(`${label}: ${error.message}`, { cause: error })); }
    };
    await attempt('close observer', () => observer?.close());
    await attempt('stop dedicated client', () => game?.stop());
    if (hostedArena) {
      await attempt('move OP fixture out of active room', async () => {
        await host.command('bo quit'); // A previously failed join/transfer may have already returned it to lobby.
        await until(() => host.position && distance(host.position, lobby) < 1, 'OP fixture back in lobby');
      });
    }
    for (const skuId of listed) await attempt(`remove test SKU ${skuId}`, () => admin({ op: 'shop_delete', skuId }));
    if (cleanup.length) {
      if (!failure) throw new AggregateError(cleanup, cleanup.map(({ message }) => message).join('; '));
      for (const error of cleanup) t.diagnostic(error.message);
    }
  }
});
