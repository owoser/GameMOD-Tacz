import assert from 'node:assert/strict';
import { test } from 'node:test';
import { action, packetOffset, phase, receive, roomSync, screen, sendRoomAction } from '../lib/game-protocol.mjs';
import { admit, assertSceneHotbar, authorTemplate, command, createRoom, distance, enabled, giveKit, ledger, lobby, openServer, selector, until } from '../lib/test-env.mjs';

test('02: ready, countdown, leave confirmation, immediate team forfeit and reconnect reconciliation', {
  skip: !enabled, timeout: 420000,
}, async (t) => {
  const env = await openServer(t);
  const id = `e2e_state_${process.pid}`;
  const red = await admit(env, 'E2E_StateRed');
  let blue = await admit(env, 'E2E_StateBlue');
  await authorTemplate(env, red, id);
  await giveKit(env, red, `${id}_kit`);
  const room = await createRoom(env, red, id);
  await command(blue, `bo join ${room.code}`);
  await receive(blue, 'ui_open_screen', { accepts: ({ kind }) => kind === screen.waiting });
  await assertSceneHotbar(env.client, red.username, 'waiting', { host: true, inventoryBot: red.bot });
  await assertSceneHotbar(env.client, blue.username, 'waiting', { inventoryBot: blue.bot });
  await command(blue, 'bo ready', false);
  for (const [bot, team] of [[red, 'red'], [blue, 'blue']]) {
    sendRoomAction(bot, action.team, { team });
    await receive(bot, 'room_state_sync', { accepts: ({ kind, data }) => kind === 1 && data.team === team });
    // ForceStart below can supply the preset as a fallback. Team/gear controls
    // route through the native protocol, not an inventory UI transaction.
  }
  await command(env.client, `bo force start ${room.roomId}`);
  await receive(blue, 'hud_match_state', { accepts: (p) => p.phase === phase.countdown && p.code === room.code });
  await receive(blue, 'hud_match_state', { timeoutMs: 20000, accepts: (p) => p.phase === phase.playing && p.code === room.code });

  sendRoomAction(blue, action.leave);
  const leave = await receive(blue, 'ui_open_screen', { accepts: ({ kind }) => kind === screen.leave });
  assert.equal(leave.data.scene, 'in_game');
  assert.ok(Number.isSafeInteger(leave.data.promptId));
  sendRoomAction(blue, action.confirmLeave, { promptId: leave.data.promptId, accepted: false });
  await command(env.client, `give ${selector(blue.username)} minecraft:gold_ingot 1`);
  assert.ok(distance(blue.position, lobby) > 1000, 'cancelling native confirmation leaves member in room');
  const endOffset = packetOffset(red);
  const departedAt = performance.now();
  await env.swarm.disconnect(blue.username);
  const ended = await receive(red, 'hud_match_state', {
    offset: endOffset, timeoutMs: 2000, accepts: (p) => p.code === room.code && p.phase === phase.end,
  });
  const elapsed = performance.now() - departedAt;
  assert.ok(elapsed < 2500, `instant forfeit took ${Math.round(elapsed)} ms; no reconnect grace period expected`);
  const { winnerTeam, endingTitle, endingReason } = ended.objective;
  assert.equal(winnerTeam, 'red');
  assert.match(endingTitle, /红队.*获胜|red(?: team)?.*wins/i);
  assert.match(endingReason,
    /蓝队.*全员.*(?:掉线|退出|离场)|everyone.*blue team.*(?:disconnect|left)|blue team.*(?:all|everyone).*(?:disconnect|left)/i);
  t.diagnostic(`blue disconnect → MatchEnd in ${Math.round(elapsed)} ms: ${JSON.stringify(ended.objective)}`);

  blue = await admit(env, 'E2E_StateBlue');
  await blue.waitForPosition((p) => distance(p, lobby) < 1, { label: 'reconnected player at the global lobby' });
  await command(env.client, `testfor ${selector(blue.username, ',hasitem={item=minecraft:gold_ingot,quantity=0}')}`);
  await assertSceneHotbar(env.client, blue.username, 'lobby', { inventoryBot: blue.bot });
  await red.waitForPosition((p) => distance(p, lobby) < 1, { label: 'winning player returned to the lobby after Ending', timeoutMs: 20000 });
  await assertSceneHotbar(env.client, red.username, 'lobby', { op: true, inventoryBot: red.bot });
  await until(async () => !(await ledger(env)).some((s) => s.roomId === room.roomId), 'forfeited room released its arena slot');
  const listOffset = packetOffset(red);
  sendRoomAction(red, action.list);
  const { data } = await receive(red, 'room_state_sync', { offset: listOffset, accepts: (p) => p.kind === roomSync.list });
  assert.ok(!data.rooms.some((r) => r.roomId === room.roomId), 'the settled room is closed');
});
