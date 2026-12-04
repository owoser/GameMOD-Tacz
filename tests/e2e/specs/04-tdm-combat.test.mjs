import assert from 'node:assert/strict';
import fs from 'node:fs';
import { after, before, describe, it } from 'node:test';
import {
  distance3D,
  getModPaths,
  isBedbooAvailable,
  MOD_NAME,
  removeRoomFixture,
  REQUIRE_GAME_MOD,
  sleep,
  startE2EServer,
  waitUntil,
  writeRoomFixture,
} from '../lib/test-env.mjs';

const ROOM_ID = 'e2e_tdm_combat';
const LOBBY_POS = { x: 0.5, y: 80, z: 0.5 };
const GATHER_POS = { x: 300.5, y: 70, z: 300.5 };
const RED_SPAWN = { x: 310.5, y: 70, z: 300.5 };
const BLUE_SPAWN = { x: 290.5, y: 70, z: 300.5 };

describe('04-tdm-combat: TDM match start, friendly fire block, kill/score/respawn without death screen, win & return to lobby', () => {
  let env = null;
  let swarm = null;
  let configBackup = null;

  before(async () => {
    env = await startE2EServer();
    if (!env.hasGameMod) return;
    const configPath = getModPaths(env.serverDir).configPath;
    const original = fs.readFileSync(configPath);
    const config = JSON.parse(original.toString('utf8'));
    config.tacz.provideSpareAmmoInBoxes = true;
    config.tacz.defaultAmmoBoxLevel = 1;
    configBackup = { path: configPath, original };
    fs.writeFileSync(configPath, JSON.stringify(config));

    // The test starts before any players load chunks. Keep both platforms loaded
    // so the test cannot mistake a fall through an unbuilt floor for a combat kill.
    for (const [area, rect] of [
      ['e2e_combat_lobby', '-4 79 -4 4 84 4'],
      ['e2e_combat_arena', '285 69 295 315 74 305'],
    ]) {
      await env.client.command(`tickingarea remove ${area}`);
      const areaResult = await env.client.command(`tickingarea add ${rect} ${area} true`);
      assert.equal(areaResult.success, true, `Failed to load ${area}: ${areaResult.text}`);
    }
    for (const coords of ['-4 79 -4 4 79 4', '285 69 295 315 69 305']) {
      await waitUntil(async () => {
        await env.client.command(`fill ${coords} minecraft:stone`);
        const start = coords.split(' ').slice(0, 3).join(' ');
        const check = await env.client.command(`testforblock ${start} minecraft:stone`);
        return check.success;
      }, { label: `loaded platform at ${coords}` });
    }
    await env.client.command('fill -4 80 -4 4 84 4 minecraft:air');
    await env.client.command('fill 285 70 295 315 74 305 minecraft:air');

    // Seed TDM arena with low targetScore=2 for deterministic, fast combat E2E
    writeRoomFixture(env.serverDir, {
      schemaVersion: 1,
      id: ROOM_ID,
      displayName: ROOM_ID,
      mode: 'td',
      enabled: true,
      maxPlayers: 4,
      minPlayers: 2,
      countdownSec: 3,
      waitTimeoutSec: 30,
      gatherPoint: { dimension: 0, ...GATHER_POS, yaw: 0, pitch: 0 },
      rolePoints: {
        red_spawn: [{ dimension: 0, ...RED_SPAWN, yaw: 90, pitch: 0 }],
        blue_spawn: [{ dimension: 0, ...BLUE_SPAWN, yaw: -90, pitch: 0 }],
      },
      bounds: {
        enabled: true,
        dimension: 0,
        minX: 280,
        minY: 60,
        minZ: 290,
        maxX: 320,
        maxY: 110,
        maxZ: 310,
        outOfBoundsGraceSec: 5,
      },
      rules: {
        targetScore: 2,
        matchDurationSec: 300,
        endingDurationSec: 4,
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
    const reload = await env.client.command('game reload');
    assert.equal(reload.success, true, `Reload TDM fixtures: ${reload.text}`);
  });

  after(async () => {
    if (env?.client && !env.client.closed) {
      await env.client.timescale(1).catch(() => {});
      if (env.hasGameMod) {
        await env.client.command(`game force stop ${ROOM_ID}`).catch(() => {});
        await env.client.command(`game remove ${ROOM_ID}`).catch(() => {});
        await env.client.command('tickingarea remove e2e_combat_lobby').catch(() => {});
        await env.client.command('tickingarea remove e2e_combat_arena').catch(() => {});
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
      if (configBackup) fs.writeFileSync(configBackup.path, configBackup.original);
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

  it('runs a complete TDM match: blocks friendly fire, scores enemy kills with seamless respawn, triggers win & lobby return', async (t) => {
    if (!guardPrerequisites(t)) return;

    swarm = env.createSwarm();
    const [p1, p2, p3] = await swarm.spawnMany(['E2E_TDM_1', 'E2E_TDM_2', 'E2E_TDM_3'], { respawn: false });

    // Set global lobby & baseline kit using OP p1
    await env.client.command(`op "${p1.username}"`);
    await env.client.command(`tp "${p1.username}" ${LOBBY_POS.x} ${LOBBY_POS.y} ${LOBBY_POS.z}`);
    await p1.waitForPosition((p) => distance3D(p, LOBBY_POS) < 3, { label: 'OP at global lobby' });
    const lobby = await p1.command('game setlobby');
    assert.equal(lobby.success, true, `Set global lobby: ${lobby.text}`);

    // Keep the kit distinct from all three snapshots, and do not rely on previous fixtures.
    await env.client.command(`clear "${p1.username}"`);
    assert.equal(env.hasTacz, true, 'TDM kit fixture requires the default TaCZ gun pack');
    const gun = await p1.command('tacz give gun tacz:ak47');
    assert.equal(gun.success, true, `TaCZ gun grant failed: ${gun.text}`);
    const ammo = await p1.command('tacz give ammo tacz:762x39 30');
    assert.equal(ammo.success, true, `TaCZ ammo grant failed: ${ammo.text}`);
    await p1.command('game kit delete tdm_default');
    const kit = await p1.command('game kit create tdm_default TDMDefault --from inv --default');
    assert.equal(kit.success, true, `Create default kit: ${kit.text}`);
    for (const bot of [p1, p2, p3]) {
      await env.client.command(`clear "${bot.username}"`);
      await env.client.command(`give "${bot.username}" minecraft:gold_ingot 2`);
      await waitUntil(() => bot.inventoryItems.some((item) => item.name === 'gold_ingot' && item.count === 2),
        { label: `${bot.username} baseline inventory` });
    }

    // All 3 bots join the TDM room
    for (const bot of [p1, p2, p3]) {
      const joinRes = await bot.command(`game go ${ROOM_ID}`);
      assert.equal(joinRes.success, true, `${bot.username} /game go failed: ${joinRes.text}`);
    }

    // Force-start the match cleanly (or let short countdown run at scale 1)
    const forceRes = await env.client.command(`game force start ${ROOM_ID}`);
    assert.equal(forceRes.success, true, `/game force start failed: ${forceRes.text}`);

    const isAtArenaSpawn = (p) => distance3D(p, RED_SPAWN) < 5 || distance3D(p, BLUE_SPAWN) < 5;
    await Promise.all(
      [p1, p2, p3].map((b) =>
        b.waitForPosition(isAtArenaSpawn, { timeoutMs: 15000, label: `${b.username} arena spawn` })
      )
    );

    for (const bot of [p1, p2, p3]) {
      const hasGun = await env.client.command(
        `testfor @a[name="${bot.username}",hasitem={item=tacz:modern_kinetic_gun,quantity=1}]`
      );
      assert.equal(hasGun.success, true, `${bot.username} received the native TaCZ gun: ${hasGun.text}`);
      const box = await waitUntil(() => bot.inventoryItems.find((item) => item.name === 'tacz:ammo_box' || item.name === 'ammo_box'),
        { label: `${bot.username} native spare ammo box` });
      const tag = box.nbt?.value?.tag?.value ?? box.nbt?.value;
      assert.equal(tag?.AmmoId?.value, 'tacz:762x39');
      assert.equal(tag?.Level?.value, 1);
      assert.equal(tag?.Creative?.value, 0);
      assert.ok(tag.AmmoCount.value > 0, 'issued ammo box has physical rounds');
    }

    // Group bots by actual assigned team based on spawn location
    const redTeam = [p1, p2, p3].filter((b) => distance3D(b.position, RED_SPAWN) < 5);
    const blueTeam = [p1, p2, p3].filter((b) => distance3D(b.position, BLUE_SPAWN) < 5);
    assert.ok(redTeam.length >= 1 && blueTeam.length >= 1, 'Both Red and Blue teams must have >= 1 player');

    const largerTeam = redTeam.length >= 2 ? redTeam : blueTeam;
    const smallerTeam = redTeam.length >= 2 ? blueTeam : redTeam;
    const [attacker, teammate] = largerTeam;
    const enemy = smallerTeam[0];
    const enemySpawn = smallerTeam === redTeam ? RED_SPAWN : BLUE_SPAWN;

    // Wait for spawnProtectionSec (2.5s) to expire before testing combat damage
    await sleep(3500);

    // 1) Friendly fire test: damage attributed to same-team attacker must be cancelled
    const mateHpBefore = teammate.health;
    assert.ok(Number.isFinite(mateHpBefore), 'Expected the teammate health packet');
    const friendlyDamage = await env.client.command(
      `damage "${teammate.username}" 6 entity_attack entity "${attacker.username}"`
    );
    // /damage reports the hit as unsuccessful when the combat hook cancels it.
    assert.doesNotMatch(friendlyDamage.text, /syntax error|no targets matched/i);
    await sleep(400);
    assert.equal(
      teammate.health,
      mateHpBefore,
      'Friendly fire must be cancelled when friendlyFire=false'
    );

    // 2) Enemy lethal damage (Kill #1): must intercept death (no vanilla death), score +1, and respawn enemy after 3s
    let enemyVanillaDied = false;
    enemy.bot.once('death', () => {
      enemyVanillaDied = true;
    });

    const moved = await env.client.command(`tp "${enemy.username}" ${GATHER_POS.x} ${GATHER_POS.y} ${GATHER_POS.z}`);
    assert.equal(moved.success, true, `Teleport enemy before lethal hit: ${moved.text}`);
    await enemy.waitForPosition((p) => distance3D(p, GATHER_POS) < 3, { label: 'enemy left its spawn' });
    const lethalDamage = await env.client.command(`damage "${enemy.username}" 100 entity_attack entity "${attacker.username}"`);
    assert.doesNotMatch(lethalDamage.text, /syntax error|no targets matched/i);

    // Enemy should be returned to its team spawn within respawnDelaySec + margin without vanilla death.
    await enemy.waitForPosition((p) => distance3D(p, enemySpawn) < 5, {
      timeoutMs: 10000,
      label: `enemy seamless respawn at team spawn (/damage: ${lethalDamage.text})`,
    });
    assert.equal(enemyVanillaDied, false, 'Lethal damage in TDM must be intercepted (no vanilla death screen)');

    // Wait for enemy spawn protection to expire, then score Kill #2 to reach targetScore=2
    await sleep(3500);
    const finalDamage = await env.client.command(`damage "${enemy.username}" 100 entity_attack entity "${attacker.username}"`);
    assert.doesNotMatch(finalDamage.text, /syntax error|no targets matched/i);

    // 3) Win condition reached -> Ending (4s) -> Waiting: all players return to global lobby with snapshots restored
    await Promise.all(
      [p1, p2, p3].map((b) =>
        b.waitForPosition((p) => distance3D(p, LOBBY_POS) < 5, {
          timeoutMs: 20000,
          label: `${b.username} return to global lobby after match end`,
        })
      )
    );

    for (const bot of [p1, p2, p3]) {
      await waitUntil(
        () => bot.inventoryItems.some((item) => item.name === 'gold_ingot' && item.count === 2),
        { timeoutMs: 10000, label: `${bot.username} gold_ingot x2 snapshot restore` }
      );
    }
  });
});
