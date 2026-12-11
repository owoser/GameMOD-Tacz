import assert from 'node:assert/strict';
import { test } from 'node:test';
import { randomUUID } from 'node:crypto';
import path from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import { economyAction, economySync, gunsmithAction, packetOffset, receive, roomSync, screen, sendAdminCommand, sendEconomyAction, sendGunsmithAction, waitAdminSnapshot } from '../lib/game-protocol.mjs';
import { admit, assertSceneHotbar, command, dataDir, enabled, giveKit, openServer, readJson, selector, until } from '../lib/test-env.mjs';

const m4Id = 'tacz:m4a1';
const acogId = 'tacz:scope_acog_ta31';
// The official M4A1 accepts #tacz:scope_sight, including this non-OEM part.
const unlistedPart = 'tacz:sight_552';
const tag = (item) => item?.nbt?.value?.tag?.value ?? item?.nbt?.value;

async function updateAdmin(op, payload, accepts) {
  const offset = packetOffset(op);
  sendAdminCommand(op, payload);
  const { data } = await receive(op, 'room_state_sync', { offset, accepts: (p) => p.kind === roomSync.feedback });
  assert.equal(data.ok, true, `${payload.op}: ${data.message}`);
  return waitAdminSnapshot(op, { offset, accepts });
}

async function checkUnlistedPart(env, op, buyer, partId, catalog) {
  const snapshot = async () => {
    const offset = packetOffset(buyer);
    sendGunsmithAction(buyer, gunsmithAction.sync);
    return receive(buyer, 'gunsmith_sync', { offset });
  };
  const fixtureSave = async (name, ok) => {
    const offset = packetOffset(buyer);
    sendGunsmithAction(buyer, gunsmithAction.save, {
      slotIndex: 2, name, primaryGunId: m4Id, primaryAttachments: [['scope', unlistedPart]],
    });
    const { data } = await receive(buyer, 'room_state_sync', {
      offset, accepts: (p) => p.kind === roomSync.feedback && p.data.code === 'loadout_saved',
    });
    assert.equal(data.ok, ok, `${unlistedPart} save (${name}): ${data.message}`);
    return data;
  };
  const assertHidden = (sync) => {
    assert.ok(sync.weapons.some((w) => w.gunId === m4Id && w.unlocked), 'ordinary buyer can use the test weapon');
    assert.ok(!sync.attachments.some((p) => p.attachmentId === unlistedPart), `${unlistedPart} leaked into attachments`);
    assert.ok(sync.weapons.every((w) => !w.compatibleAttachmentIds.includes(unlistedPart)),
      `${unlistedPart} leaked into the compatible attachments of a weapon`);
  };
  const baseline = await snapshot();
  assertHidden(baseline);
  assert.ok(!baseline.loadouts.some((p) => p.slotIndex === 2), 'fresh ordinary buyer starts without a slot-2 loadout');
  assert.ok(!catalog.items.some((p) => p.enabled && [partId, unlistedPart].includes(p.itemId)), 'the armory fixture is not listed');
  const rejected = await fixtureSave('Unlisted fixture', false);
  assert.ok(rejected.message.trim());
  assert.ok(!(await snapshot()).loadouts.some((p) => p.slotIndex === 2), 'rejected SaveLoadout made no slot-2 change');

  // Prove the very same part and SaveLoadout payload are otherwise valid.
  // No purchase is made, so taking down a free listing revokes access.
  await updateAdmin(op, { op: 'armory_to_shop', id: partId, price: 0, currency: 'kill_points' },
    (s) => s.shop.some((p) => p.skuId === partId && p.enabled && p.price === 0 && !p.prerequisiteItemId));
  try {
    const listed = await snapshot();
    const part = listed.attachments.find((p) => p.attachmentId === unlistedPart);
    assert.deepEqual([part?.unlocked, part?.price, part?.isOem], [true, 0, false]);
    const m4 = listed.weapons.find((p) => p.gunId === m4Id);
    assert.ok(m4.compatibleAttachmentIds.includes(unlistedPart) && !m4.oemAttachmentIds.includes(unlistedPart));
    await fixtureSave('Free fixture', true);
  } finally {
    await updateAdmin(op, { op: 'shop_delete', skuId: partId }, (s) => !s.shop.some((p) => p.skuId === partId));
  }

  const delisted = await snapshot();
  assertHidden(delisted);
  assert.deepEqual(delisted.loadouts.find((p) => p.slotIndex === 2)?.primaryAttachments, [['scope', unlistedPart]],
    'a previously valid loadout still contains the now-delisted part');
  const inspectOffset = packetOffset(buyer);
  sendGunsmithAction(buyer, gunsmithAction.inspect, { slotIndex: 2, weaponSlot: 'primary' });
  const { data } = await receive(buyer, 'room_state_sync', {
    offset: inspectOffset, accepts: (p) => p.kind === roomSync.feedback && p.data.code === 'inspect_started',
  });
  assert.equal(data.ok, false, `3D inspection must reject the stored delisted part: ${data.message}`);
  assert.match(data.message, /未解锁|未拥有|锁定|locked|not (?:owned|unlocked)/i);
  await assertSceneHotbar(env.client, buyer.username, 'lobby', { inventoryBot: buyer.bot });
}

async function purchaseAndInspect(env, settle, op, partId) {
  const bds = env.client;
  const buyer = await admit(env, `E2E_A_${randomUUID().slice(0, 8)}`);
  const name = buyer.username;
  const armory = await readJson(path.join(dataDir(env), 'armory.json'));
  for (const [id, category] of [[m4Id, 'primary'], [acogId, 'attachment']]) {
    assert.ok(armory.items.some((row) => row.enabled && row.taczEntityId === id && row.category === category), `shop auto-imported ${id}`);
  }
  const catalogOffset = packetOffset(buyer);
  sendEconomyAction(buyer, economyAction.catalog);
  const { data: catalog } = await receive(buyer, 'economy_sync', { offset: catalogOffset, accepts: (p) => p.kind === economySync.catalog });
  const products = ['shop_m4a1_bare', 'shop_scope_acog'].map((sku) => {
    const product = catalog.items.find(({ skuId }) => skuId === sku);
    assert.equal(product?.enabled, true, `${sku} must be enabled in the E2E catalog`);
    return product;
  });
  assert.ok(catalog.catalogHash);
  const sum = (currency) => products.filter((p) => p.currency === currency).reduce((total, p) => total + p.price, 0);
  await command(bds, `op "${name}"`);
  try {
    const grantOffset = packetOffset(buyer);
    sendAdminCommand(buyer, { op: 'grant_test_currency', killPoints: sum('kill_points'), arenaCoins: sum('arena_coins') });
    const { data: grant } = await receive(buyer, 'room_state_sync', { offset: grantOffset, accepts: (p) => p.kind === roomSync.feedback });
    assert.equal(grant.ok, true, grant.message);
  } finally {
    await command(bds, `deop "${name}"`);
    await settle(21, 'buyer OP toolbar reconciled after grant');
  }
  let sync;
  for (const product of products) {
    const offset = packetOffset(buyer);
    sendEconomyAction(buyer, economyAction.purchase, {
      txNonce: randomUUID(), skuId: product.skuId, quantity: 1,
      expectedCurrency: product.currency, expectedUnitPrice: product.price, shopCatalogHash: catalog.catalogHash,
    });
    const { data: purchased } = await receive(buyer, 'economy_sync', { offset, accepts: (p) => p.kind === economySync.purchase });
    assert.equal(purchased.ok, true, `${product.skuId}: ${purchased.message}`);
    sync = await receive(buyer, 'gunsmith_sync', { offset });
  }
  const m4 = sync.weapons.find(({ gunId }) => gunId === m4Id);
  assert.equal(m4?.unlocked, true);
  assert.equal(m4.modifiable, true);
  assert.ok(m4.compatibleAttachmentIds.includes(acogId), 'purchased ACOG is compatible with purchased M4A1');
  const acog = sync.attachments.find(({ attachmentId }) => attachmentId === acogId);
  assert.deepEqual([acog?.unlocked, acog?.slotType], [true, 'scope']);

  assert.ok(Array.isArray(m4.oemAttachmentIds) && m4.oemAttachmentIds.length > 0,
    'gunsmith_sync advertises at least one factory OEM attachment for M4A1');
  const factoryParts = m4.oemAttachmentIds.map((id) => {
    assert.ok(m4.compatibleAttachmentIds.includes(id), `${id} is compatible with its M4A1 factory weapon`);
    const part = sync.attachments.find(({ attachmentId }) => attachmentId === id);
    // Ordinary armory rows retain their own ownership fields. The per-weapon
    // OEM list makes them available on this weapon regardless of that flag.
    assert.ok(part?.slotType, `factory attachment ${id} is present in the catalog with its mounting slot`);
    if (part.isOem) assert.deepEqual([part.unlocked, part.price], [true, 0], `synthetic OEM row for ${id} is freely available`);
    return part;
  });
  const oem = factoryParts.find((p) => p.isOem && p.slotType === 'stock') ?? factoryParts.find((p) => p.isOem);
  assert.ok(oem, 'at least one M4A1 factory part is a virtual OEM-only row (not a purchased whitelist attachment)');
  for (const part of sync.attachments.filter((p) => p.isOem)) {
    assert.equal(typeof part.displayName, 'string');
    assert.ok(part.displayName.trim(), `${part.attachmentId} has a factory display name`);
    assert.doesNotMatch(part.displayName, /原厂\s*原厂|Factory\s+Factory/i, part.attachmentId);
  }
  await checkUnlistedPart(env, op, buyer, partId, catalog);

  const scope = [['scope', acogId]];
  assert.notEqual(oem.slotType, 'scope', 'virtual OEM fixture must not collide with the purchased ACOG');
  const withOem = [...scope, [oem.slotType, oem.attachmentId]];
  const db = new DatabaseSync(path.join(dataDir(env), 'gamemod.db'), { readOnly: true });
  try {
    for (const [step, parts] of [['mounted', withOem], ['removed', scope], ['restored', withOem]]) {
      const loadoutName = `E2E ${name} M4A1 ${step}`;
      const saveOffset = packetOffset(buyer);
      sendGunsmithAction(buyer, gunsmithAction.save, {
        slotIndex: 1, name: loadoutName, primaryGunId: m4Id, primaryAttachments: parts,
      });
      const { data: saved } = await receive(buyer, 'room_state_sync', {
        offset: saveOffset, accepts: (p) => p.kind === roomSync.feedback && p.data.code === 'loadout_saved',
      });
      assert.equal(saved.ok, true, `${step} ${oem.attachmentId}: ${saved.message}`);
      const updated = await receive(buyer, 'gunsmith_sync', { offset: saveOffset });
      const slot = updated.loadouts.find((row) => row.slotIndex === 1);
      const expected = Object.fromEntries(parts);
      assert.deepEqual([slot?.name, slot?.primaryGunId, Object.fromEntries(slot?.primaryAttachments ?? [])],
        [loadoutName, m4Id, expected], `fresh gunsmith_sync shows the ${step} state`);
      const row = db.prepare('SELECT primary_json FROM player_loadouts WHERE name = ? AND slot_index = 1').get(loadoutName);
      assert.ok(row, `SaveLoadout wrote the ${step} state to SQLite`);
      const persisted = JSON.parse(row.primary_json);
      assert.deepEqual([persisted.gunId, persisted.attachments], [m4Id, expected], `SQLite contains the ${step} attachment set`);
    }
  } finally { db.close(); }

  await assertSceneHotbar(bds, name, 'lobby', { inventoryBot: buyer.bot });
  const stash = () => buyer.bot.inventory.slots.slice(buyer.bot.inventory.inventoryStart ?? 9, buyer.bot.inventory.hotbarStart ?? 36);
  const preview = () => buyer.bot.inventory.slots[buyer.bot.inventory.hotbarStart ?? 36];
  const hasACOG = () => stash().some((stack) => tag(stack)?.AttachmentId?.value === acogId && tag(stack)?.gamemod_tacz_inspect_temp?.value);
  const inspectOffset = packetOffset(buyer);
  sendGunsmithAction(buyer, gunsmithAction.inspect, { slotIndex: 1, weaponSlot: 'primary' });
  try {
    const { data: inspection } = await receive(buyer, 'room_state_sync', { offset: inspectOffset, accepts: (p) => p.kind === roomSync.feedback });
    assert.deepEqual([inspection.code, inspection.ok, inspection.gunId, inspection.allowModify], ['inspect_started', true, m4Id, true], inspection.message);
    await until(() => tag(preview())?.GunId?.value === m4Id && hasACOG(), 'preview gun at slot 0 and temporary ACOG in backpack');
    assert.deepEqual([tag(preview()).GunCurrentAmmoCount?.value, tag(preview()).HasBulletInBarrel?.value ?? 0], [0, 0]);
    assert.ok(!tag(preview()).AttachmentLock?.value, 'modifiable preview does not lock attachments');
    await command(bds, `testfor ${selector(name, ',hasitem={item=tacz:modern_kinetic_gun,location=slot.hotbar,slot=0}')}`);
    await assertSceneHotbar(bds, name, 'lobby');
  } finally {
    const stopOffset = packetOffset(buyer);
    sendGunsmithAction(buyer, gunsmithAction.stopInspect);
    const { data: stopped } = await receive(buyer, 'room_state_sync', { offset: stopOffset, accepts: (p) => p.kind === roomSync.feedback });
    assert.deepEqual([stopped.code, stopped.ok], ['inspect_stopped', true], stopped.message);
  }
  await until(() => !preview() && stash().every((stack) => !stack || stack.count === 0 || stack.name === 'air'), 'preview gun and backpack attachments removed');
  await assertSceneHotbar(bds, name, 'lobby', { inventoryBot: buyer.bot });
}


test('03: native gunsmith consumes real TaCZ catalog and preset; shop and supply use native snapshots', {
  skip: !enabled, timeout: 300000,
}, async (t) => {
  const env = await openServer(t);
  const op = await admit(env, 'E2E_Armory');
  const id = `e2e_armory_${process.pid}`;
  const bds = env.client;
  const settle = async (ticks, label) => {
    const start = (await bds.server()).tick;
    await until(async () => (await bds.server()).tick >= start + ticks, label);
  };
  await bds.command(`op "${op.username}"`); // An already-OP fixture can return false.
  await command(op, 'bo setlobby');
  await settle(21, 'server has refreshed lobby OP status before giving fixture weapons');
  await giveKit(env, op, id);
  op.bot.setQuickBarSlot(1);
  await settle(3, 'server processed switching away from the gun');
  op.bot.setQuickBarSlot(0);
  await until(() => ['modern_kinetic_gun', 'tacz:modern_kinetic_gun'].includes(op.bot.heldItem?.name), 'fixture holder selected TaCZ weapon');
  await settle(3, 'server processed switching back to the gun');
  await command(bds, `testfor ${selector(op.username, ',hasitem={item=tacz:modern_kinetic_gun,location=slot.hotbar,slot=0}')}`);
  await command(op, `bo armory add primary ${id} ${id} --bare`);
  // The snapshot also filters unlisted weapons. List this existing fixture
  // explicitly to preserve the positive assertion that modifiable AKs appear.
  await updateAdmin(op, { op: 'armory_to_shop', id, price: 0, currency: 'kill_points' },
    (s) => s.shop.some((p) => p.skuId === id && p.enabled));
  try {
    const loadoutOffset = packetOffset(op);
    await command(op, 'bo loadout');
    await receive(op, 'ui_open_screen', { offset: loadoutOffset, accepts: (p) => p.kind === screen.gunsmith });
    const catalog = await receive(op, 'gunsmith_sync', { offset: loadoutOffset });
    assert.equal(catalog.weapons.find((weapon) => weapon.gunId === 'tacz:ak47' && weapon.modifiable)?.weaponType,
      'rifle', 'the TaCZ rifle grouping is advertised in GunsmithSync');
    assert.ok(catalog.presets.some((preset) => preset.presetId === id && preset.primaryGunId === 'tacz:ak47'));
  } finally {
    await updateAdmin(op, { op: 'shop_delete', skuId: id }, (s) => !s.shop.some((p) => p.skuId === id));
  }

  for (const [cmd, kind] of [['shop', screen.shop], ['supply', screen.supply]]) {
    const offset = packetOffset(op);
    await command(op, `bo ${cmd}`);
    await receive(op, 'ui_open_screen', { offset, accepts: (p) => p.kind === kind });
    if (cmd === 'shop') await receive(op, 'economy_sync', { offset, accepts: (p) => p.kind === 0 });
    const wallet = await receive(op, 'economy_sync', { offset, accepts: (p) => p.kind === 1 });
    assert.ok(Number.isSafeInteger(wallet.data.wallet.killPoints));
    assert.ok(Number.isSafeInteger(wallet.data.wallet.arenaCoins));
  }
  const partId = `${id}_552`;
  await command(bds, `clear ${selector(op.username)}`);
  await command(op, `tacz give attachment ${unlistedPart}`);
  op.bot.setQuickBarSlot(1);
  await settle(3, 'server processed switching away from the TaCZ attachment');
  op.bot.setQuickBarSlot(0);
  await until(() => tag(op.bot.heldItem)?.AttachmentId?.value === unlistedPart, 'administrator is holding the real test attachment');
  await settle(3, 'server processed switching back to the TaCZ attachment');
  await command(op, `bo armory add attachment ${partId} ${partId}`);
  try {
    const store = await readJson(path.join(dataDir(env), 'armory.json'));
    assert.ok(store.items.some((p) => p.id === partId && p.enabled && p.category === 'attachment' && p.taczEntityId === unlistedPart),
      `${unlistedPart} exists as an enabled armory item`);
    await purchaseAndInspect(env, settle, op, partId);
    t.diagnostic('unlisted sight hidden and save/3D inspection denied; free sight and purchased ACOG usable; OEM names not doubled');
  } finally {
    await updateAdmin(op, { op: 'armory_remove', id: partId }, (s) => !s.armory.some((p) => p.id === partId));
  }
});
