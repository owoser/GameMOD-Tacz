import assert from 'node:assert/strict';
import { test } from 'node:test';
import { action, decode, packetOffset, phase, receive, roomSync, screen, sendRoomAction } from '../lib/game-protocol.mjs';
import {
  admit, authorTemplate, command, coords, createRoom, distance, enabled, giveKit, ledger, lobby, openServer, point, selector, template, until,
} from '../lib/test-env.mjs';

const id = `e2e_setup_${process.pid}`;
test('01: OP publishes SGPK, uses template rules, builds a dynamic room and joins by six-digit code', {
  skip: !enabled, timeout: 360000,
}, async (t) => {
  const env = await openServer(t);
  const op = await admit(env, 'E2E_SetupOP');
  const guest = await admit(env, 'E2E_SetupGuest');
  await command(guest, `bo template create ${id} ${id} tdm`, false);
  await command(guest, 'bostop', false);
  const meta = await authorTemplate(env, op, id, 'tdm', { validate: true });
  assert.deepEqual(meta.supportedModes, ['td']);
  assert.deepEqual([meta.sizeX, meta.sizeY, meta.sizeZ], [16, 7, 16]);
  assert.deepEqual([meta.gatherRel.x, meta.gatherRel.y, meta.gatherRel.z], [8.5, 1, 4.5]);
  await command(op, `bo template rule ${id} allowExplosionDestroy true`);
  assert.equal((await template(env, id)).allowExplosionDestroy, true);
  assert.equal((await template(env, id)).allowGlassBreak, false);
  await command(op, `bo create ${id} snd`, false);

  const createOffset = packetOffset(op);
  const observerOffset = packetOffset(guest);
  sendRoomAction(op, action.create, { templateId: id, mode: 'tdm', password: 'e2e_secret' });
  // A fast build may already open WaitingHub; otherwise its first progress
  // packet lets an outside client try to observe the reserved room.
  const buildOrReady = await op.waitForLlPacket((packet) => packet.offset >= createOffset && (
    (packet.name === 'bedrockops:room_state_sync' && decode('room_state_sync', packet.payload).data.buildProgress?.active === true)
    || (packet.name === 'bedrockops:ui_open_screen' && decode('ui_open_screen', packet.payload).kind === screen.waiting)
  ), { label: 'room build progress or immediate WaitingHub', timeoutMs: 45000 });
  if (buildOrReady.name === 'bedrockops:room_state_sync') {
    const { kind, data: { buildProgress } } = decode('room_state_sync', buildOrReady.payload);
    assert.equal(kind, roomSync.lobby);
    assert.equal(buildProgress.templateId, id);
    assert.ok(Number.isFinite(buildProgress.progressPercent) && buildProgress.progressPercent >= 0 && buildProgress.progressPercent <= 100);
    assert.match(buildProgress.roomCode, /^\d{6}$/);
    sendRoomAction(guest, action.list);
    const { data } = await receive(guest, 'room_state_sync', { offset: observerOffset, accepts: (p) => p.kind === roomSync.list });
    const listed = data.rooms.find((row) => row.roomId === buildProgress.roomId);
    // If publication wins the request race, only the populated room may appear.
    if (listed) assert.ok(listed.playerCount > 0 && listed.state !== 'unconfigured', 'building room cannot appear as an empty listing');
  }
  const waiting = await receive(op, 'ui_open_screen', { offset: createOffset, accepts: (p) => p.kind === screen.waiting, timeoutMs: 45000 });
  const active = await until(async () => (await ledger(env)).find((s) => s.roomId === waiting.data.roomId && s.state === 'Active'), 'published room ledger');
  const slot = { ...active, code: waiting.data.roomCode };
  assert.match(slot.code, /^\d{6}$/);
  await receive(op, 'room_state_sync', { offset: createOffset, accepts: ({ kind, data }) => kind === roomSync.lobby && data.buildProgress?.active === false });
  const publishedOffset = packetOffset(guest);
  sendRoomAction(guest, action.list);
  const published = await receive(guest, 'room_state_sync', { offset: publishedOffset, accepts: (p) => p.kind === roomSync.list });
  const roomRow = published.data.rooms.find((row) => row.roomId === slot.roomId);
  assert.equal(roomRow?.playerCount, 1, 'finished room must contain its host in the public list');
  assert.equal(roomRow.roomCode, slot.code);
  assert.match(slot.roomId, /^[\da-f-]{36}$/i);
  assert.ok(Math.hypot(slot.originX - lobby.x, slot.originZ - lobby.z) >= 2999, 'default dynamic slot is remote');
  const gather = point(slot, 8.5, 1, 4.5);
  await op.waitForPosition((p) => distance(p, gather) < 1, { label: 'SGPK relative gather point' });
  await command(env.client, `execute in overworld run testforblock ${coords(point(slot, 12, 2, 9))} minecraft:glass`);
  await command(op, `bo template delete ${id}`, false);
  await command(guest, `bo join ${slot.roomId} incorrect`, false);
  await command(guest, `bo join ${slot.code}`, false);
  await command(guest, `bo join ${slot.code} wrong_pass`, false);
  await command(guest, `bo join ${slot.code} e2e_secret`);
  await guest.waitForPosition((p) => distance(p, gather) < 1, { label: 'correct password admitted by six-digit room code' });

  await command(env.client, `give ${selector(guest.username)} minecraft:gold_ingot 2`);
  await command(guest, 'bo quit');
  await guest.waitForPosition((p) => distance(p, lobby) < 1, { label: 'return to lobby' });
  await command(env.client, `testfor ${selector(guest.username, ',hasitem={item=minecraft:gold_ingot,quantity=0}')}`);
  await command(op, 'bo quit');
  await until(async () => !(await ledger(env)).some((s) => s.roomId === slot.roomId), 'room relinquished its slot');
  await command(guest, `bo join ${slot.code} e2e_secret`, false);

  await giveKit(env, op, `${id}_solo_kit`);
  const solo = await createRoom(env, op, id);
  try {
    const readOffset = packetOffset(op);
    sendRoomAction(op, action.list);
    const { data: config } = await receive(op, 'room_state_sync', {
      offset: readOffset, accepts: ({ kind, data }) => kind === roomSync.host && data.roomId === solo.roomId,
    });
    const saveOffset = packetOffset(op);
    sendRoomAction(op, action.host, { ...config, botsEnabled: true, botTargetCount: 1 });
    const { data: feedback } = await receive(op, 'room_state_sync', {
      offset: saveOffset, accepts: ({ kind }) => kind === roomSync.feedback,
    });
    assert.equal(feedback.ok, true, feedback.message);
    const { data: saved } = await receive(op, 'room_state_sync', {
      offset: saveOffset, accepts: ({ kind, data }) => kind === roomSync.host && data.roomId === solo.roomId,
    });
    assert.deepEqual([saved.botsEnabled, saved.botTargetCount], [true, 1]);

    // The native room row formats these three fields as #roomCode and +1 BOT.
    const listOffset = packetOffset(guest);
    sendRoomAction(guest, action.list);
    const { data: list } = await receive(guest, 'room_state_sync', { offset: listOffset, accepts: ({ kind }) => kind === 0 });
    const listed = list.rooms.find(({ roomId }) => roomId === solo.roomId);
    assert.ok(listed, 'solo host room is visible to an outside player');
    assert.deepEqual([listed.roomCode, listed.playerCount, listed.botCount], [solo.code, 1, 1]);

    const startOffset = packetOffset(op);
    await command(env.client, `bo force start ${solo.roomId}`);
    await receive(op, 'hud_match_state', {
      offset: startOffset, timeoutMs: 20000,
      accepts: (hud) => hud.code === solo.code && (hud.phase === phase.countdown || hud.phase === phase.playing),
    });
  } finally {
    await command(op, 'bo quit');
    await until(async () => !(await ledger(env)).some((s) => s.roomId === solo.roomId), 'solo AI room relinquished its slot');
  }
});
