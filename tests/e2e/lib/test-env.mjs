import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import { BotSwarm, stripMcFormatting } from './bot-swarm.mjs';
import { GAME_CLIENT_PACKETS, hello, receive } from './game-protocol.mjs';
import { DEFAULT_TACZ_CLIENT_PACKETS } from './ll-custom-packets.mjs';
import { startRealClientServer } from './real-client.mjs';

export const enabled = process.env.E2E_RUN === '1' || process.env.E2E_REQUIRE_MOD === '1';
export const serverName = process.env.E2E_SERVER_NAME ?? 'tacz-e2e';
const clientPackets = [...DEFAULT_TACZ_CLIENT_PACKETS, ...GAME_CLIENT_PACKETS];
export { delay };

export async function until(check, label, timeoutMs = 15000) {
  const deadline = performance.now() + timeoutMs;
  do {
    const value = await check();
    if (value) return value;
    await delay(100);
  } while (performance.now() < deadline);
  throw new Error(`Timed out waiting for ${label} (${timeoutMs} ms)`);
}

export async function command(executor, text, expected = true) {
  const result = await executor.command(text);
  assert.equal(result.success, expected, `${text}: ${result.text}`);
  return stripMcFormatting(result.text);
}

export function selector(name, suffix = '') {
  assert.match(name, /^[\p{L}\p{N} _.-]{1,32}$/u, 'exact disposable test player name');
  return `@a[name="${name}"${suffix}]`;
}

export const hotbarSlots = Object.freeze({
  lobby: Object.freeze({ lobby_hub: 5, gunsmith_kit: 6, armory_shop: 7, admin_panel: 8 }),
  waiting: Object.freeze({ team_selector: 4, loadout_selector: 5, ready_toggle: 6, host_console: 7, leave_room: 8 }),
});

export async function assertSceneHotbar(bds, name, scene, { op = false, host = false, inventoryBot } = {}) {
  for (const [item, slot] of Object.entries(hotbarSlots[scene])) {
    const has = (id) => `testfor ${selector(name, `,hasitem={item=${id},location=slot.hotbar,slot=${slot}}`)}`;
    const expected = item === 'admin_panel' ? op : item === 'host_console' ? host : true;
    await command(bds, has(`bedrockops:${item}`), expected);
    await command(bds, has('minecraft:paper'), false);
  }
  if (!inventoryBot) return;
  const front = Math.min(...Object.values(hotbarSlots[scene]));
  // Bedboo maps Bedrock 0..8 to Java inventory hotbarStart..+8.
  await until(() => {
    const inv = inventoryBot.inventory;
    return inv?.slots && Array.from({ length: front }, (_, i) => inv.slots[(inv.hotbarStart ?? 36) + i])
      .every((item) => item == null || item.count === 0 || item.name === 'air');
  }, `${name} ${scene} hotbar slots 0..${front - 1} are empty`);
}

export function dataDir(env) { return path.join(env.serverDir, 'mods', 'BedrockOps', 'data'); }
export async function readJson(file) { return JSON.parse((await fs.readFile(file, 'utf8')).replace(/^\uFEFF/, '')); }
export async function ledger(env) { return (await readJson(path.join(dataDir(env), 'slot_ledger.json'))).slots; }
export async function template(env, id) { return readJson(path.join(dataDir(env), 'templates', id, 'template.json')); }
export function distance(a, b) { return Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
export function point(slot, x, y, z) { return { x: slot.originX + x, y: slot.originY + y, z: slot.originZ + z }; }
export function coords(p) { return `${p.x} ${p.y} ${p.z}`; }

export async function openServer(t) {
  const env = await startRealClientServer(serverName);
  const swarm = new BotSwarm({ host: '127.0.0.1', port: env.port });
  t.after(async () => {
    try { await swarm.quitAll(); }
    finally {
      await env.stop();
      await env.waitForExit(); // Do not let the next spec race the old BeDD console host.
    }
  });
  assert.deepEqual((await env.client.server()).players, [], 'owned BDS has no unrelated players');
  const mods = await command(env.client, 'll list');
  for (const name of ['BedrockOps', 'tacz', 'HologramLib', 'UtilityRenderDistanceExpansion']) {
    assert.ok(mods.toLowerCase().includes(name.toLowerCase()), `${name} is loaded`);
  }
  await command(env.client, 'gamerule dofiretick false');
  await command(env.client, 'gamerule domobspawning false');
  return { ...env, swarm };
}

export function spawnRegistered(env, name) {
  return env.swarm.spawn(name, { respawn: false, packets: clientPackets });
}

export async function admit(env, name) {
  const bot = await spawnRegistered(env, name);
  hello(bot);
  const welcome = await receive(bot, 'server_welcome');
  assert.equal(welcome.accepted, true, welcome.reason);
  assert.equal(welcome.version, 1);
  await receive(bot, 'room_state_sync', { accepts: (p) => p.kind === 4 && p.data.stats !== undefined });
  return bot;
}

export async function move(env, bot, p, dimension = 0) {
  const dim = ['overworld', 'nether', 'the_end'][dimension];
  assert.ok(dim, `unsupported test dimension: ${dimension}`);
  const name = typeof bot === 'string' ? bot : bot.username;
  // "true" at the end is the vanilla check-for-blocks argument, not a safety bypass.
  await command(env.client, `execute in ${dim} run tp ${selector(name)} ${coords(p)} 0 0 true`);
  if (typeof bot !== 'string') await bot.waitForPosition((pos) => distance(pos, p) < 0.75, { label: `fixture position ${coords(p)}` });
}

export async function useTool(bot, slot, acknowledgement) {
  bot.bot.setQuickBarSlot(slot);
  // Keep the hand aimed into clear sky, so setup records the bot's feet,
  // not the floor block hit by a right click.
  await bot.bot.look(0, Math.PI / 2, true);
  await delay(200);
  const since = Date.now();
  bot.bot.activateItem();
  try { await bot.waitForMessage(acknowledgement, { since, timeoutMs: 5000 }); }
  finally { bot.bot.deactivateItem(); }
}

export const lobby = { x: 408.5, y: 80, z: 404.5 };
export async function authorTemplate(env, op, id, mode = 'tdm', { validate = false } = {}) {
  const bds = env.client;
  await bds.command(`op "${op.username}"`);
  // One preloaded chunk in the disposable overworld; no fixture in a live world.
  const area = 'e2e_authoring';
  await bds.command(`execute in overworld run tickingarea remove ${area}`);
  const added = await bds.command(`execute in overworld run tickingarea add 400 79 400 415 86 415 ${area} true`);
  assert.ok(added.success || /already exists|已存在/i.test(added.output ?? ''),
    `tickingarea add failed: ${added.output}`);
  await until(async () => {
    await bds.command('fill 400 79 400 415 79 415 minecraft:stone');
    await bds.command('fill 400 80 400 415 86 415 minecraft:air');
    return (await bds.command('testforblock 414 79 414 minecraft:stone')).success
      && (await bds.command('testforblock 414 82 414 minecraft:air')).success
      && (await bds.command('testforblock 412 81 409 minecraft:air')).success;
  }, 'loaded template floor and air volume');
  // A marker/panel in the SGPK source, away from the team lane.
  await command(bds, 'setblock 412 81 409 minecraft:glass');
  await move(env, op, lobby);
  await command(op, 'bo setlobby');
  await command(op, `bo template create ${id} ${id} ${mode}`);
  if (validate) await command(op, 'bo save', false);
  const settle = async () => {
    const tick = (await bds.server()).tick;
    await until(async () => (await bds.server()).tick >= tick + 3, 'setup tool debounce elapsed');
  };
  const useAt = async (slot, x, y, z, ack) => {
    await move(env, op, { x, y, z });
    await settle();
    await useTool(op, slot, ack);
  };
  const clickCorner = async (feet, target, ack) => {
    await move(env, op, feet);
    op.bot.setQuickBarSlot(0);
    const block = await until(() => {
      const b = op.bot.blockAt(op.position.offset(target.x - op.position.x, target.y - op.position.y, target.z - op.position.z));
      return b?.name === 'stone' ? b : null;
    }, `loaded SGPK corner at ${coords(target)}`, 10000);
    await settle();
    const since = Date.now();
    const face = block.position.offset(-block.position.x, (target.y < feet.y ? 1 : -1) - block.position.y, -block.position.z);
    await op.bot.activateBlock(block, face);
    await op.waitForMessage(ack, { since, timeoutMs: 5000 });
  };
  // Preserve the shared fixture's original inclusive size (16 × 7 × 16).
  await command(bds, 'setblock 415 85 415 minecraft:stone');
  await command(bds, 'setblock 413 80 413 minecraft:stone');
  await clickCorner({ x: 401.5, y: 80, z: 401.5 }, { x: 400, y: 79, z: 400 }, /角点\s*[A1]|corner\s*[A1]/i);
  await clickCorner({ x: 413.5, y: 81, z: 413.5 }, { x: 415, y: 85, z: 415 }, /角点\s*[B2]|corner\s*[B2]/i);
  await command(bds, 'setblock 413 80 413 minecraft:air');
  await useAt(1, 408.5, 80, 404.5, /集结点|Rally point/i);
  if (mode !== 'ffa') {
    await useAt(2, 404.5, 80, 409.5, /已添加.*出生点|Added.*spawn point/i);
    await useAt(3, 411.5, 80, 409.5, /已添加.*出生点|Added.*spawn point/i);
  }
  if (mode !== 'tdm') {
    await useAt(4, 408.5, 80, 409.5, /已设置目标|Location set for objective|已添加.*出生点|Added.*spawn point/i);
  }
  await command(op, 'bo save');
  const published = await until(async () => {
    if (!(await command(bds, 'bo template list')).includes(id)) return false;
    return template(env, id);
  }, 'async SGPK template publication', 30000);
  const sgpk = await fs.stat(path.join(dataDir(env), 'templates', id, `${id}.sgpk`));
  assert.ok(sgpk.isFile() && sgpk.size > 0, 'actual SGPK, not just room metadata');
  assert.equal(published.id, id);
  return published;
}

export async function createRoom(env, owner, id, mode = 'tdm', password = '') {
  const since = Date.now();
  await command(owner, `bo create ${id} ${mode}${password ? ` false ${password}` : ''}`);
  const slot = await until(async () => (await ledger(env)).find((s) => s.templateId === id && s.state === 'Active'),
    'active SGPK slot', 45000);
  const invite = await owner.waitForMessage(/房间码[：:]\s*\d{6}|Room code:\s*\d{6}/i, { since, timeoutMs: 15000 });
  const code = invite.plain.match(/\b\d{6}\b/)?.[0];
  assert.match(code ?? '', /^\d{6}$/u);
  return { ...slot, code };
}

export async function giveKit(env, op, id, { guns = [['tacz:ak47', 'tacz:762x39']] } = {}) {
  const bds = env.client;
  await bds.command(`op "${op.username}"`);
  await bds.command(`clear ${selector(op.username)}`);
  for (const [gun] of guns) await command(op, `tacz give gun ${gun}`);
  for (const [, ammo] of guns) await command(op, `tacz give ammo ${ammo} 32`);
  await command(op, `bo kit create ${id} ${id} --from inv --default`);
}

export async function stopGracefully(env, force = false) {
  await command(env.client, `bostop${force ? ' --force' : ''}`);
  try {
    await env.waitForExit();
  } finally {
    env.client.close();
    await env.swarm.quitAll(); // Idempotent, including bots already disconnected by BDS.
  }
}
