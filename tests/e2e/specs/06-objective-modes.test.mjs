import assert from 'node:assert/strict';
import { randomBytes } from 'node:crypto';
import { readFile, rm, writeFile } from 'node:fs/promises';
import { after, before, describe, it } from 'node:test';
import {
  distance3D,
  getModPaths,
  isBedbooAvailable,
  MOD_NAME,
  removeRoomFixture,
  REQUIRE_GAME_MOD,
  startE2EServer,
  stripMcFormatting,
  waitUntil,
  writeRoomFixture,
} from '../lib/test-env.mjs';

const LOBBY = { x: 0.5, y: 80, z: 0.5 };
const GATHER = { x: 405.5, y: 70, z: 420.5 };
const RED_SPAWN = { x: 395.5, y: 70, z: 420.5 };
const BLUE_SPAWN = { x: 415.5, y: 70, z: 420.5 };
const SITE_A = { x: 405.5, y: 70, z: 410.5 };
const SITE_B = { x: 405.5, y: 70, z: 432.5 };
const CONTEST_A = { ...SITE_A, x: SITE_A.x + 2 };
const NEUTRAL = [
  { x: 396.5, y: 70, z: 430.5 },
  { x: 414.5, y: 70, z: 430.5 },
];
const KIT_ID = 'e2e_obj_kit';
const KIT_NAME = 'E2EObjectiveKit';
const WEAPON_ID = 'e2e_obj_price';
const WEAPON_NAME = 'E2EObjectiveWeapon';
const DOM_TARGET = 5;
const OBJECTIVE_UNAVAILABLE = '只能在爆破模式进行中的回合内操作目标';
const OBJECTIVE_DENIED = '当前位置或回合状态无法安装/拆除炸弹；请靠近目标并确保附近无敌人';
const OBJECTIVE_STARTED = '已开始操作目标，请留在目标范围内';
const RUN_ID = randomBytes(4).toString('hex');
const TICKING_AREAS = { lobby: 'e2e_obj_lobby', arena: 'e2e_obj_arena', nether: 'e2e_obj_nether' };
const DIMENSIONS = ['overworld', 'nether', 'the_end'];
const inDimension = (dimension, command) => `execute in ${dimension} run ${command}`;

const point = (pos) => ({ dimension: 0, ...pos, yaw: 0, pitch: 0 });
const teamSpawns = { red_spawn: [point(RED_SPAWN)], blue_spawn: [point(BLUE_SPAWN)] };
const rooms = {
  dom: { targetScore: DOM_TARGET, rolePoints: { ...teamSpawns, capture_a: [point(SITE_A)] } },
  ffa: { targetScore: 2, rolePoints: { neutral_spawn: NEUTRAL.map(point) } },
  snd: { targetScore: 2, rolePoints: { ...teamSpawns, bomb_site_a: [point(SITE_A)], bomb_site_b: [point(SITE_B)] } },
};
const roomId = (mode) => `e2e_objective_${mode}`;

function roomFixture(mode, { targetScore, rolePoints }) {
  return {
    schemaVersion: 1,
    id: roomId(mode),
    displayName: roomId(mode),
    mode,
    enabled: true,
    maxPlayers: 4,
    minPlayers: 2,
    countdownSec: 3,
    waitTimeoutSec: 90,
    gatherPoint: point(GATHER),
    rolePoints,
    // Do not let the out-of-bounds filter explain a DOM result in the other dimension.
    bounds: { enabled: false },
    rules: {
      targetScore,
      matchDurationSec: 180,
      endingDurationSec: 4,
      respawnDelaySec: 2,
      spawnProtectionSec: 0,
      friendlyFire: false,
      allowJoinInProgress: mode === 'snd',
      jipMaxProgressRatio: 0.95,
      enforceTeamBalance: true,
      afkKickSec: 0,
      emptyTeamForfeitSec: 15,
      bonusMagOnKill: false,
      equipTeamArmorMarker: false,
    },
  };
}

async function command(actor, text, expected, success = true, phase) {
  const label = `${actor.username ?? 'BeDD'}: /${text}${phase ? ` (${phase})` : ''}`;
  let result;
  try {
    result = await actor.command(text);
  } catch (error) {
    const state = actor.username ? `\n  ${actor.dimension} ${JSON.stringify(actor.position)}; sidebar=${JSON.stringify(sidebar(actor))}; ended=${actor.ended}` : '';
    throw new Error(`${label}: ${error.message}${state}`, { cause: error });
  }
  assert.equal(result.success, success, `${label}: ${result.text}`);
  if (expected !== undefined) assert.equal(stripMcFormatting(result.text), expected, label);
  return result;
}

const positionIs = (pos, target) => pos && distance3D(pos, target) < 1.5;

function at(bot, target, dimension = 'overworld') {
  return bot.waitForPosition((pos) => bot.dimension === dimension && positionIs(pos, target), {
    label: `${bot.username} at ${dimension} ${JSON.stringify(target)}`,
  });
}

// Read the real set_display_objective/set_score packets through bedboo's scoreboard adapter.
function sidebar(bot) {
  return (bot.bot.scoreboard?.sidebar?.items ?? []).map((item) => stripMcFormatting(item.name));
}

async function waitSidebar(bot, ...lines) {
  const missing = () => lines.filter((line) => !sidebar(bot).some((actual) =>
    typeof line === 'string' ? actual === line : line.test(actual)));
  try {
    await waitUntil(() => !missing().length, { intervalMs: 75, label: `${bot.username} sidebar: ${lines.join(' + ')}` });
  } catch (error) {
    throw new Error(`${error.message}; actual sidebar: ${JSON.stringify(sidebar(bot))}`, { cause: error });
  }
}

function clockSeconds(bot) {
  const match = sidebar(bot).map((line) => /^剩余时间: (\d{2}):(\d{2})$/.exec(line)).find(Boolean);
  return match ? Number(match[1]) * 60 + Number(match[2]) : null;
}

function titleSince(bot, since, text, type = 'title') {
  return bot.titles.slice(since).some((entry) => entry.type === type && entry.plain === text);
}

function waitTitles(bot, since, title, subtitle) {
  return waitUntil(() => titleSince(bot, since, title) && titleSince(bot, since, subtitle, 'subtitle'), {
    intervalMs: 75,
    label: `${bot.username} title ${title} / ${subtitle}`,
  });
}

function expectChat(bot, text, since = 0) {
  return bot.waitForMessage((entry) => entry.plain === text, { since });
}

async function nextForm(bot, title, trigger) {
  bot.clearForms();
  await trigger();
  return bot.waitForForm({ predicate: ({ data }) => stripMcFormatting(data?.title) === title });
}

function buttonLabels({ data }) {
  assert.equal(data.type, 'form');
  // LeviLamina's current SimpleForm JSON has typed elements. Older Form JSON has only buttons.
  const buttons = data.elements?.filter(({ type }) => type === 'button') ?? data.buttons;
  assert.ok(Array.isArray(buttons) && buttons.length > 0, `Missing SimpleForm buttons in ${JSON.stringify(data)}`);
  return buttons.map(({ text }) => stripMcFormatting(text).split('\n')[0]);
}

function choose(bot, form, firstLine) {
  const labels = buttonLabels(form);
  const index = labels.indexOf(firstLine);
  assert.notEqual(index, -1, `${bot.username}: missing ${firstLine} in ${JSON.stringify(labels)}`);
  bot.respondForm(form.formId, index);
}

async function selectPreset(bot, hub) {
  const center = await nextForm(bot, '武器配装中心', () => choose(bot, hub, '武器配装中心'));
  const detail = await nextForm(bot, `预设套装 · ${KIT_NAME}`, () => choose(bot, center, `[预设] ${KIT_NAME}`));
  const selected = await nextForm(bot, `等待区 · ${roomId('ffa')}`, () => choose(bot, detail, '设为当前出战装备'));
  assert.ok(stripMcFormatting(selected.data.content).split('\n').includes(`当前装备: ${KIT_NAME}`));
  bot.respondForm(selected.formId, null);
}

function points(bot, n) {
  return command(bot, 'game points', `击杀点：${n} · /game unlock <武器 ID>`);
}

function objective(bot, expected, phase) {
  return command(bot, 'game objective', expected, expected === OBJECTIVE_STARTED, phase);
}

// The real combat hook cancels vanilla death, so the initiating command can report failure.
// Assert the room's death title, client death events and the resulting mode state instead.
async function lethal(client, killer, victim) {
  const since = victim.titles.length;
  await client.command(`damage "${victim.username}" 100 entity_attack entity "${killer.username}"`);
  await waitUntil(() => titleSince(victim, since, `你被 ${killer.username} 击杀`), {
    label: `${victim.username} intercepted lethal hit from ${killer.username}`,
  });
}

describe('06-objective-modes: real DOM, FFA and SND room lifecycles', () => {
  let env;
  let swarm;
  let startedAreaSetup = false;
  const fixtures = [];
  const originalFiles = new Map();
  let operator;

  before(async () => {
    env = await startE2EServer();
    if (!env.hasGameMod || !isBedbooAvailable()) return;
    assert.equal(env.hasTacz, true, 'The objective fixtures require the default TaCZ gun pack');
    assert.equal(env.hasHologramLib, true, 'The native objective sidebar requires HologramLib');
    const { armoryPath, configPath, kitsPath } = getModPaths(env.serverDir);
    for (const file of [armoryPath, configPath, kitsPath]) {
      const contents = await readFile(file).catch((error) => {
        if (error.code !== 'ENOENT') throw error;
        return null;
      });
      originalFiles.set(file, contents);
    }

    startedAreaSetup = true;
    await clearTestAreas();
    await platform(TICKING_AREAS.lobby, '-4 79 -4 4 79 4', '-4 80 -4 4 84 4');
    await platform(TICKING_AREAS.arena, '391 69 405 420 69 436', '391 70 405 420 74 436');
    for (const [mode, settings] of Object.entries(rooms)) {
      writeRoomFixture(env.serverDir, roomFixture(mode, settings));
      fixtures.push(roomId(mode));
    }
    await command(env.client, 'game reload');

    swarm = env.createSwarm();
    const admin = await swarm.spawn(`Obj${RUN_ID}Adm`, { respawn: false });
    await command(env.client, `op "${admin.username}"`);
    operator = admin.username;
    await teleport(admin, LOBBY);
    await command(admin, 'game setlobby', '已设置全局大厅出生点');
    await env.client.command(`game kit delete ${KIT_ID}`);
    await env.client.command(`game armory remove ${WEAPON_ID}`);
    await command(admin, 'tacz give gun tacz:ak47');
    await command(admin, 'tacz give ammo tacz:762x39 30');
    await command(admin, `game kit create ${KIT_ID} ${KIT_NAME} --from inv --default`);
    admin.bot.setQuickBarSlot(0);
    await command(admin, `game armory add primary ${WEAPON_ID} ${WEAPON_NAME} --preset --ammo tacz:762x39`);
    await command(admin, `game armory price ${WEAPON_ID} 2`, '已保存武器解锁价格');
    await command(env.client, `deop "${operator}"`);
    operator = undefined;
    await swarm.disconnect(admin.username);
  });

  after(async () => {
    if (!env) return;
    try {
      if (env.client && !env.client.closed) {
        for (const id of fixtures) {
          await env.client.command(`game force stop ${id}`).catch(() => {});
          await env.client.command(`game remove ${id}`).catch(() => {});
        }
        if (operator) await env.client.command(`deop "${operator}"`).catch(() => {});
      }
    } finally {
      try {
        try {
          await swarm?.quitAll();
        } finally {
          if (startedAreaSetup && !env.client.closed) await clearTestAreas();
        }
      } finally {
        await env.stop();
        for (const id of fixtures) removeRoomFixture(env.serverDir, id);
        // --default can clear other default-kit flags; restore bytes after the owned server stops.
        for (const [file, contents] of originalFiles) {
          if (contents === null) await rm(file, { force: true });
          else await writeFile(file, contents);
        }
      }
    }
  });

  function available(t) {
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

  async function clearTestAreas() {
    const names = Object.values(TICKING_AREAS);
    let lastReply;
    try {
      await waitUntil(async () => {
        // BeDD's unscoped console remove can miss a persisted area. Set the dimension explicitly.
        // Remove only these fixture names; an absent name is a normal command failure.
        for (const dimension of DIMENSIONS) {
          for (const name of names) {
            await env.client.command(inDimension(dimension, `tickingarea remove ${name}`), { timeoutMs: 3000 });
          }
        }
        lastReply = await env.client.command('tickingarea list all-dimensions', { timeoutMs: 3000 });
        const listing = stripMcFormatting(lastReply.text);
        assert.ok(lastReply.success || /no(?: existing)? ticking areas/i.test(listing), `tickingarea list failed: ${listing}`);
        return names.every((name) => !new RegExp(`\\b${name}\\b`, 'i').test(listing));
      }, { timeoutMs: 12000, label: 'objective fixture ticking areas absent in all dimensions' });
    } catch (error) {
      throw new Error(`${error.message}; last ticking-area listing: ${lastReply?.text ?? '(none)'}`, { cause: error });
    }
  }

  async function platform(name, floor, air, dimension = 'overworld') {
    const prefix = inDimension(dimension, '');
    await command(env.client, `${prefix}tickingarea add ${floor} ${name} true`);
    const sample = floor.split(' ').slice(0, 3).join(' ');
    await waitUntil(async () => {
      await env.client.command(`${prefix}fill ${floor} minecraft:stone`);
      return (await env.client.command(`${prefix}testforblock ${sample} minecraft:stone`)).success;
    }, { label: `${dimension ?? 'overworld'} floor ${floor}` });
    // An already clear volume can report that no blocks were filled on repeat runs.
    await env.client.command(`${prefix}fill ${air} minecraft:air`);
    const [x1, y, z1, x2, , z2] = air.split(' ').map(Number);
    await command(env.client, `${prefix}testforblock ${Math.floor((x1 + x2) / 2)} ${y} ${Math.floor((z1 + z2) / 2)} minecraft:air`);
  }

  async function teleport(bot, target, dimension = 'overworld') {
    const { x, y, z } = target;
    const player = `"${bot.username}"`;
    const tp = dimension === bot.dimension
      ? `tp ${player} ${x} ${y} ${z}`
      : `execute as ${player} at @s in ${dimension === 'the_nether' ? 'nether' : dimension} run tp @s ${x} ${y} ${z}`;
    await command(env.client, tp);
    await at(bot, target, dimension);
  }

  async function participants(t, mode, count = 2) {
    const names = Array.from({ length: count }, (_, i) => `Obj${RUN_ID}${mode}${i}`);
    t.after(() => Promise.all(names.map((name) => swarm.disconnect(name))));
    const bots = await swarm.spawnMany(names, { respawn: false });
    for (const bot of bots) await teleport(bot, LOBBY);
    return bots;
  }

  async function join(mode, ...bots) {
    for (const bot of bots) await command(bot, `game go ${roomId(mode)}`, '已加入房间');
    await Promise.all(bots.map((bot) => at(bot, GATHER)));
  }

  async function startTeamRoom(mode, bots) {
    await command(env.client, `game force start ${roomId(mode)}`);
    await Promise.all(bots.map((bot) => bot.waitForPosition((p) => [RED_SPAWN, BLUE_SPAWN].some((spawn) => positionIs(p, spawn)), {
      label: `${bot.username} at an assigned team spawn`,
    })));
    const red = bots.find((bot) => positionIs(bot.position, RED_SPAWN));
    const blue = bots.find((bot) => positionIs(bot.position, BLUE_SPAWN));
    assert.ok(red && blue && red !== blue, 'the two participants must start on opposing teams');
    return [red, blue];
  }

  async function returned(mode, ...bots) {
    await Promise.all(bots.map((bot) => at(bot, LOBBY)));
    const listing = await command(env.client, 'game list');
    assert.ok(stripMcFormatting(listing.text).split('\n').includes(`${roomId(mode)} [${mode.toUpperCase()}] 0/4 可加入`), listing.text);
  }

  it('DOM holds a contested pad neutral, ignores a same-XYZ enemy in another dimension, and scores an empty owned pad', async (t) => {
    if (!available(t)) return;
    await platform(TICKING_AREAS.nether, '400 69 405 412 69 416', '400 70 405 412 74 416', 'nether');
    const bots = await participants(t, 'dom');
    await join('dom', ...bots);
    const [red, blue] = await startTeamRoom('dom', bots);
    await objective(red, OBJECTIVE_UNAVAILABLE, 'DOM does not expose S&D objectives');
    await waitSidebar(red, 'capture_a · 中立', `■ 红队: 0 / ${DOM_TARGET}`, `■ 蓝队: 0 / ${DOM_TARGET}`);

    await teleport(red, SITE_A);
    await waitSidebar(red, /^capture_a · 中立 红队占领 \d{1,2}%$/);
    await teleport(blue, CONTEST_A);
    await waitSidebar(red, 'capture_a · 中立 争夺中');
    const contestedAt = clockSeconds(red);
    assert.notEqual(contestedAt, null, 'DOM sidebar must expose the remaining game clock');
    // Hold for at least the full 100-tick capture, measured via the server HUD clock.
    await waitUntil(() => {
      const now = clockSeconds(red);
      return now !== null && contestedAt - now >= 6;
    }, { label: 'at least one full capture window with both teams contesting' });
    await waitSidebar(red, 'capture_a · 中立 争夺中', `■ 红队: 0 / ${DOM_TARGET}`, `■ 蓝队: 0 / ${DOM_TARGET}`);

    // Blue is still within the pad radius by XYZ. Only its dimension changes.
    const winSince = red.titles.length;
    await teleport(blue, CONTEST_A, 'the_nether');
    await waitSidebar(red, /^capture_a · 中立 红队占领 \d{1,2}%$/);
    await waitSidebar(red, 'capture_a · 红队', `■ 红队: 1 / ${DOM_TARGET}`, `■ 蓝队: 0 / ${DOM_TARGET}`);
    await teleport(red, RED_SPAWN);
    assert.equal(blue.dimension, 'the_nether');
    await waitSidebar(red, '结果: 红队胜利', `红队: ${DOM_TARGET} | 蓝队: 0`);
    await waitTitles(red, winSince, '红队获胜！', '达成目标分数');
    await returned('dom', red, blue);
  });

  it('FFA readies without teams, scores a solo winner and spends exactly two banked kill points once', async (t) => {
    if (!available(t)) return;
    const [winner, rival] = await participants(t, 'ffa');
    await points(winner, 0);
    await command(winner, `game unlock ${WEAPON_ID}`, `击杀点不足，解锁 ${WEAPON_NAME} 需要 2 点`, false);
    for (const [bot, item] of [[winner, 'gold_ingot'], [rival, 'emerald']]) {
      await command(env.client, `give "${bot.username}" minecraft:${item} 2`);
      await waitUntil(() => bot.inventoryItems.some((stack) => stack.name === item && stack.count === 2), {
        label: `${bot.username} original ${item} stack`,
      });
      await command(bot, 'game ui form');
    }
    await join('ffa', winner, rival);
    for (const bot of [winner, rival]) {
      const hub = await nextForm(bot, `等待区 · ${roomId('ffa')}`, () => command(bot, 'game menu'));
      assert.ok(stripMcFormatting(hub.data.content).split('\n').includes('玩法: 个人死斗 · 不用选队'));
      assert.ok(!buttonLabels(hub).includes('选择队伍'), 'FFA waiting hub must not offer a team choice');
      assert.ok(!bot.inventoryItems.some((item) => ['red_dye', 'blue_dye'].includes(item.name)), 'no team selector dye');
      await selectPreset(bot, hub);
    }
    const winnersStart = winner.titles.length;
    const rivalsStart = rival.titles.length;
    await command(winner, 'game ready', '已准备');
    await command(rival, 'game ready', '已准备');
    for (const [bot, since] of [[winner, winnersStart], [rival, rivalsStart]]) {
      await waitTitles(bot, since, '战斗开始', 'FFA');
      await bot.waitForPosition((p) => NEUTRAL.some((spawn) => positionIs(p, spawn)), { label: 'neutral FFA spawn' });
    }
    await waitSidebar(winner, '个人得分: 0 / 2 · 第 1 名');
    assert.ok(!sidebar(winner).some((line) => /^(?:■ (?:红队|蓝队):|阵营:)/.test(line)), 'FFA has no team scores or label');
    await command(winner, `game unlock ${WEAPON_ID}`, '请在大厅或等待区解锁武器', false);

    let deaths = 0;
    rival.bot.on('death', () => { deaths += 1; });
    await lethal(env.client, winner, rival);
    await waitSidebar(winner, '个人得分: 1 / 2 · 第 1 名');
    await waitSidebar(rival, '个人得分: 0 / 2 · 第 2 名');
    await points(winner, 0); // The first kill is match score, not yet banked career credit.
    await rival.waitForPosition((p) => NEUTRAL.some((spawn) => positionIs(p, spawn)), { label: 'rival FFA respawn' });
    const winSince = winner.titles.length;
    const lossSince = rival.titles.length;
    await lethal(env.client, winner, rival);
    await Promise.all([
      waitTitles(winner, winSince, `${winner.username} 获胜！`, '达成目标分数'),
      waitTitles(rival, lossSince, `${winner.username} 获胜！`, '达成目标分数'),
      waitSidebar(winner, `结果: ${winner.username} 获胜`, '最高得分: 2'),
    ]);
    await returned('ffa', winner, rival);
    assert.equal(deaths, 0, 'the combat hook must prevent a vanilla death screen');
    for (const [bot, item] of [[winner, 'gold_ingot'], [rival, 'emerald']]) {
      await waitUntil(() => bot.inventoryItems.some((stack) => stack.name === item && stack.count === 2), {
        label: `${bot.username} restored ${item} snapshot`,
      });
    }
    await points(winner, 2);
    await points(rival, 0);
    await command(winner, `game unlock ${WEAPON_ID}`, `已解锁 ${WEAPON_NAME}（消耗 2 击杀点）`);
    await points(winner, 0);
    await command(winner, `game unlock ${WEAPON_ID}`, `${WEAPON_NAME} 已可使用，无需再次付费`);
    await points(winner, 0);
    await command(rival, `game unlock ${WEAPON_ID}`, `击杀点不足，解锁 ${WEAPON_NAME} 需要 2 点`, false);
  });

  it('S&D cancels an unattended plant, defuses the correct site after the attacker dies, swaps sides, and ends on two wins', async (t) => {
    if (!available(t)) return;
    const [one, two, observer] = await participants(t, 'snd', 3);
    await join('snd', one, two);
    await objective(one, OBJECTIVE_UNAVAILABLE, 'waiting area');
    const [red, blue] = await startTeamRoom('snd', [one, two]);
    await Promise.all([
      waitTitles(red, 0, '第 1 回合', '进攻方：安装炸弹 · /game objective'),
      waitTitles(blue, 0, '第 1 回合', '防守方：阻止或拆除炸弹'),
    ]);
    await command(observer, `game go ${roomId('snd')}`, '只能在爆破回合间补位', false);
    await objective(red, OBJECTIVE_DENIED, 'attacker out of range');
    await teleport(blue, CONTEST_A);
    await objective(blue, OBJECTIVE_DENIED, 'defender cannot plant');
    await teleport(red, SITE_A);
    await objective(red, OBJECTIVE_DENIED, 'defender contests the site');
    await teleport(blue, BLUE_SPAWN);

    const plantProgress = /^安装 bomb_site_a · \d{1,2}%$/;
    await objective(red, OBJECTIVE_STARTED, 'first plant gesture');
    await waitSidebar(red, plantProgress);
    await teleport(red, RED_SPAWN);
    await waitUntil(() => sidebar(red).includes('第 1 回合 · 进攻')
      && !sidebar(red).some((line) => plantProgress.test(line)), { label: 'plant channel cleared on leaving the site' });
    assert.ok(!red.messages.some(({ plain }) => plain === '[GameMOD] 炸弹已安装：bomb_site_a'), 'canceled plant did not arm a bomb');
    await teleport(red, SITE_A);
    const plantSince = Date.now();
    await objective(red, OBJECTIVE_STARTED, 'start plant again after cancellation');
    await objective(red, OBJECTIVE_DENIED, 'duplicate command cannot restart the channel');
    await expectChat(blue, '[GameMOD] 炸弹已安装：bomb_site_a', plantSince);

    await teleport(red, RED_SPAWN);
    await lethal(env.client, blue, red);
    await at(red, GATHER);
    await objective(red, OBJECTIVE_UNAVAILABLE, 'eliminated player');
    await teleport(blue, SITE_B);
    await objective(blue, OBJECTIVE_DENIED, 'site B cannot defuse the bomb at A');
    await teleport(blue, SITE_A);
    const redRoundTwo = red.titles.length;
    const blueRoundTwo = blue.titles.length;
    const defuseSince = Date.now();
    await objective(blue, OBJECTIVE_STARTED, 'defuse the planted bomb after attacker elimination');
    // 60..99% of the 100-tick defuse is beyond the configured two-second ordinary respawn.
    await waitSidebar(blue, /^拆除 bomb_site_a · [6-9]\d%$/);
    assert.equal(positionIs(red.position, GATHER), true, 'eliminated Red cannot respawn until the next S&D round');
    await expectChat(blue, '[GameMOD] 回合结束 · 炸弹已拆除 · 蓝队获胜', defuseSince);
    await at(blue, GATHER);
    await waitSidebar(blue, '上回合结果: 炸弹已拆除', '■ 红队: 0 / 2', '■ 蓝队: 1 / 2');
    await objective(blue, OBJECTIVE_UNAVAILABLE, 'round intermission');

    await Promise.all([
      waitTitles(red, redRoundTwo, '第 2 回合', '防守方：阻止或拆除炸弹'),
      waitTitles(blue, blueRoundTwo, '第 2 回合', '进攻方：安装炸弹 · /game objective'),
      at(red, BLUE_SPAWN),
      at(blue, RED_SPAWN),
    ]);
    const winSince = blue.titles.length;
    await lethal(env.client, blue, red); // Pre-plant team elimination; Blue's second round win.
    await waitTitles(blue, winSince, '蓝队获胜！', '达成目标回合胜场');
    await waitSidebar(blue, '结果: 蓝队胜利', '红队: 0 | 蓝队: 2');
    await returned('snd', red, blue);
  });
});
