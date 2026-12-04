import assert from 'node:assert/strict';
import fs from 'node:fs';
import { after, before, describe, it } from 'node:test';
import { launchClient } from '../lib/bedd-client.mjs';
import {
  getModPaths,
  hasRealClientInstance,
  isBedbooAvailable,
  MOD_NAME,
  REQUIRE_GAME_MOD,
  sleep,
  startE2EServer,
  stripMcFormatting,
} from '../lib/test-env.mjs';

const ARMORY_BARE_ID = 'e2e_ak47_bare';
const ARMORY_PRESET_ID = 'e2e_ak47_preset';
const KIT_ID = 'e2e_assault_kit';

describe('03-ui-loadout: UI preference, native TaCZ item capture, and form/chest opening', () => {
  let env = null;
  let swarm = null;
  let opBot = null;

  before(async () => {
    env = await startE2EServer();
    if (env.hasGameMod && isBedbooAvailable()) {
      swarm = env.createSwarm();
      opBot = await swarm.spawn('E2E_UiAdmin');
      await env.client.command(`op "${opBot.username}"`);
      await sleep(300);
    }
  });

  after(async () => {
    if (env?.hasGameMod) {
      await env.client.command(`game kit delete ${KIT_ID}`).catch(() => {});
      await env.client.command(`game armory remove ${ARMORY_BARE_ID}`).catch(() => {});
      await env.client.command(`game armory remove ${ARMORY_PRESET_ID}`).catch(() => {});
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

  function guardPrerequisites(t) {
    if (!env.hasGameMod && !REQUIRE_GAME_MOD) {
      t.skip(`${MOD_NAME} not deployed yet (set E2E_REQUIRE_MOD=1 to enforce).`);
      return false;
    }
    assert.equal(env.hasGameMod, true, `${MOD_NAME} must be loaded`);
    if (!opBot) {
      t.skip('bedboo not available to spawn E2E_UiAdmin bot');
      return false;
    }
    return true;
  }

  it('switches and queries UI preference across auto, chest, and form via /game ui', async (t) => {
    if (!guardPrerequisites(t)) return;

    const formRes = await opBot.command('game ui form');
    assert.equal(formRes.success, true, `/game ui form failed: ${formRes.text}`);

    const queryForm = await opBot.command('game ui');
    assert.equal(queryForm.success, true);
    assert.match(stripMcFormatting(queryForm.text), /form/i);

    const chestRes = await opBot.command('game ui chest');
    assert.equal(chestRes.success, true, `/game ui chest failed: ${chestRes.text}`);

    const queryChest = await opBot.command('game ui');
    assert.equal(queryChest.success, true);
    assert.match(stripMcFormatting(queryChest.text), /chest/i);

    const autoRes = await opBot.command('game ui auto');
    assert.equal(autoRes.success, true, `/game ui auto failed: ${autoRes.text}`);

    const queryAuto = await opBot.command('game ui');
    assert.equal(queryAuto.success, true);
    assert.match(stripMcFormatting(queryAuto.text), /auto/i);
  });

  it('captures real TaCZ gun and ammo into the armory and a preset kit', async (t) => {
    if (!guardPrerequisites(t)) return;
    assert.equal(env.hasTacz, true, 'This test requires TaCZ and its bundled default gun pack');

    // Clean any leftovers
    await env.client.command(`game kit delete ${KIT_ID}`).catch(() => {});
    await env.client.command(`game armory remove ${ARMORY_BARE_ID}`).catch(() => {});
    await env.client.command(`game armory remove ${ARMORY_PRESET_ID}`).catch(() => {});

    await env.client.command(`clear "${opBot.username}"`);
    const gun = await opBot.command('tacz give gun tacz:ak47');
    assert.equal(gun.success, true, `TaCZ gun grant failed: ${gun.text}`);
    const ammo = await opBot.command('tacz give ammo tacz:762x39 30');
    assert.equal(ammo.success, true, `TaCZ ammo grant failed: ${ammo.text}`);
    opBot.bot.setQuickBarSlot(0);
    await sleep(300);

    const addBare = await opBot.command(`game armory add primary ${ARMORY_BARE_ID} E2E_Bare_AR --bare --ammo tacz:762x39`);
    assert.equal(addBare.success, true, `/game armory add bare failed: ${addBare.text}`);

    const addPreset = await opBot.command(`game armory add primary ${ARMORY_PRESET_ID} E2E_Preset_AR --preset --ammo tacz:762x39`);
    assert.equal(addPreset.success, true, `/game armory add preset failed: ${addPreset.text}`);

    const { armoryPath } = getModPaths(env.serverDir);
    const { items } = JSON.parse(fs.readFileSync(armoryPath, 'utf8'));
    for (const [id, bare] of [[ARMORY_BARE_ID, true], [ARMORY_PRESET_ID, false]]) {
      const entry = items.find((item) => item.id === id);
      assert.ok(entry, `Missing armory item ${id}`);
      assert.equal(entry.taczEntityId, 'tacz:ak47');
      assert.equal(entry.defaultAmmoId, 'tacz:762x39');
      assert.equal(entry.isBareGun, bare);
      assert.ok(entry.rawItemNbtB64, 'Expected encoded native item NBT');
    }

    const armoryList = await opBot.command('game armory list');
    assert.equal(armoryList.success, true);
    const armoryPlain = stripMcFormatting(armoryList.text);
    assert.match(armoryPlain, new RegExp(ARMORY_BARE_ID));
    assert.match(armoryPlain, new RegExp(ARMORY_PRESET_ID));

    // Create default preset kit from admin inventory
    const kitCreate = await opBot.command(`game kit create ${KIT_ID} E2E_Assault inv default`);
    assert.equal(kitCreate.success, true, `/game kit create failed: ${kitCreate.text}`);

    const kitList = await opBot.command('game kit list');
    assert.equal(kitList.success, true);
    assert.match(stripMcFormatting(kitList.text), new RegExp(KIT_ID));
  });

  it('opens loadout UI as a native form in form mode and virtual container in chest mode', async (t) => {
    if (!guardPrerequisites(t)) return;

    // 1) Form mode: /game loadout should push a modal_form_request packet
    await opBot.command('game ui form');
    opBot.clearForms();
    const formSince = Date.now();
    const openFormCmd = await opBot.command('game loadout');
    assert.equal(openFormCmd.success, true, `/game loadout (form) failed: ${openFormCmd.text}`);

    const formReq = await opBot.waitForForm({ timeoutMs: 8000, since: formSince });
    assert.ok(formReq.formId != null, 'Expected modal_form_request formId');
    assert.ok(formReq.data, 'Expected parsed JSON form payload');
    // Dismiss form cleanly so subsequent UI can open
    opBot.respondForm(formReq.formId, null);
    await sleep(400);

    // 2) Chest mode: /game loadout should open a HologramLib virtual container (container_open)
    await opBot.command('game ui chest');
    opBot.clearContainers();
    const chestSince = Date.now();
    const openChestCmd = await opBot.command('game loadout');
    assert.equal(openChestCmd.success, true, `/game loadout (chest) failed: ${openChestCmd.text}`);

    const container = await opBot.waitForContainerOpen({ timeoutMs: 8000, since: chestSince });
    assert.ok(container, 'Expected container_open packet in chest UI mode');
  });

  it('verifies structured UI tree with real BeDD client when E2E_REAL_CLIENT=1', async (t) => {
    if (!guardPrerequisites(t)) return;
    if (!hasRealClientInstance()) {
      t.skip('Real BeDD client verification skipped (set E2E_REAL_CLIENT=1 with a cloned BeDD instance to enable)');
      return;
    }

    const cliSession = await launchClient({ slot: 1, label: 'tacz-e2e-ui', exclusiveSignaling: true });
    try {
      await cliSession.client.join({ host: '127.0.0.1', port: env.info.port, wait: true, timeoutMs: 60000 });
      await cliSession.client.send('/game ui form');
      await sleep(500);
      await cliSession.client.send('/game loadout');
      await sleep(800);

      const uiTree = await cliSession.client.ui({ format: 'text' });
      assert.ok(typeof uiTree.view === 'string' && uiTree.view.length > 0, 'Expected non-empty BeDD UI tree');
    } finally {
      await cliSession.stop();
    }
  });
});
