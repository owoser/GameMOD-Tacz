import assert from 'node:assert/strict';
import { action, decode, packetOffset, receive, roomSync, screen, sendRoomAction } from './game-protocol.mjs';
import { command, delay, distance, point, selector, until } from './test-env.mjs';

export async function assertRespawnHotbar(bds, name) {
  for (const [slot, item, expected] of [
    [5, 'loadout_selector', true], [8, 'leave_room', true],
    [4, 'team_selector', false], [6, 'ready_toggle', false],
  ]) {
    await command(bds, `testfor ${selector(name, `,hasitem={item=bedrockops:${item},location=slot.hotbar,slot=${slot}}`)}`, expected);
  }
}

export function fixtureRally(room) {
  return point(room, 8.5, 1, 4.5);
}

export function fixtureCombatSpawn(room, team) {
  const x = { red: 4.5, blue: 11.5, unassigned: 8.5 }[team];
  assert.ok(Number.isFinite(x), `expected a combat team, got ${team}`);
  return point(room, x, 1, 9.5);
}

function assertRespawnState(data, cooldown, label) {
  assert.deepEqual(
    [data.roomState, data.alive, data.canRespawnControl, data.respawnReady, data.respawnCooldownSec],
    ['in_game', false, true, cooldown === 0, cooldown],
    label,
  );
}

async function respawnFeedback(player, offset, ok) {
  const { data } = await receive(player, 'room_state_sync', {
    offset, timeoutMs: 2000, accepts: ({ kind }) => kind === roomSync.feedback,
  });
  assert.equal(data.ok, ok, `RespawnNow ${ok ? 'after' : 'during'} cooldown: ${data.message}`);
}

/** The trigger causes a lethal hit or a join-in-progress for a companion-equipped human player. */
export async function exerciseManualRespawn(player, room, trigger, {
  press = () => sendRoomAction(player, action.respawnNow),
  checkWaitingArea,
  pressDuringCooldown = async () => {
    const offset = packetOffset(player);
    sendRoomAction(player, action.respawnNow);
    await respawnFeedback(player, offset, false);
  },
} = {}) {
  const gather = fixtureRally(room);
  const stagedOffset = packetOffset(player);
  await trigger();
  const { data: opened } = await receive(player, 'ui_open_screen', {
    offset: stagedOffset, accepts: ({ kind, data }) => kind === screen.waiting && data.roomId === room.roomId,
  });
  assertRespawnState(opened, 3, 'server auto-opens WaitingHub for a non-combatant with a three-second cooldown');
  const openOffset = player.llPackets.find((p) => p.offset >= stagedOffset && p.name === 'bedrockops:ui_open_screen'
    && p.payload[0] === screen.waiting && decode('ui_open_screen', p.payload).data.roomId === room.roomId)?.offset;
  assert.ok(Number.isSafeInteger(openOffset), 'WaitingHub open packet captured');
  const waiting = (offset, accepts, timeoutMs) => receive(player, 'room_state_sync', {
    offset, timeoutMs, accepts: ({ kind, data }) => kind === roomSync.waiting && data.roomId === room.roomId && accepts(data),
  });

  // Start sampling once staging puts the player at rally. Both movement events and
  // periodic samples catch falling even if the server later corrects position.
  const inRally = (p) => p && distance(p, gather) < 1.5;
  const staged = until(() => inRally(player.position), 'player teleported to the waiting rally', 4000);
  let badPosition;
  let atRally = inRally(player.position);
  const sample = () => {
    const p = player.position;
    atRally ||= inRally(p);
    if (atRally && !badPosition && (!p || p.y < gather.y - 2 || distance(p, gather) >= 2)) {
      badPosition = p ? { x: p.x, y: p.y, z: p.z } : { missing: true };
    }
  };
  const checkRally = () => {
    sample();
    assert.equal(badPosition, undefined, `player left the waiting rally or fell below y=${gather.y - 2}: ${JSON.stringify(badPosition)}`);
    assert.ok(inRally(player.position), 'no automatic teleport to combat spawn before the explicit RespawnNow');
  };
  player.bot.on('move', sample);
  const samples = setInterval(sample, 50);
  try {
    await Promise.all([staged, pressDuringCooldown()]);
    checkRally();
    for (const cooldown of [3, 2, 1, 0]) {
      const { data } = await waiting(stagedOffset, (s) => s.respawnCooldownSec === cooldown);
      assertRespawnState(data, cooldown, `WaitingSnapshot at ${cooldown}s`);
      checkRally();
    }

    // A zero timer only enables the action; standing at rally for an extra
    // interval (including movement samples above) must not spawn the player.
    await delay(750);
    checkRally();
    const prematurelyRespawned = player.llPackets.some(({ name, payload, offset }) => {
      if (offset <= openOffset) return false;
      if (name === 'bedrockops:ui_open_screen') return payload[0] === screen.close;
      if (name !== 'bedrockops:room_state_sync' || payload[0] !== roomSync.waiting) return false;
      const { data } = decode('room_state_sync', payload);
      return data.roomId === room.roomId && data.alive;
    });
    assert.equal(prematurelyRespawned, false, 'server neither closed WaitingHub nor marked the player alive before RespawnNow');
  } finally {
    clearInterval(samples);
    player.bot.off('move', sample);
  }
  // The optional boundary probe intentionally moves the player off the rally.
  // Keep it separate from the strict unprompted-movement check above.
  if (checkWaitingArea) {
    await checkWaitingArea(gather);
    const offset = packetOffset(player);
    sendRoomAction(player, action.list);
    const { data } = await waiting(offset, () => true, 2000);
    assertRespawnState(data, 0, 'player is still awaiting manual respawn after the boundary probe');
  }

  const spawn = fixtureCombatSpawn(room, opened.team);
  const respawnOffset = packetOffset(player);
  await press();
  const [, { data: alive }] = await Promise.all([
    respawnFeedback(player, respawnOffset, true),
    waiting(respawnOffset, (s) => s.alive === true, 2000),
    receive(player, 'ui_open_screen', { offset: respawnOffset, timeoutMs: 2000, accepts: ({ kind }) => kind === screen.close }),
    until(() => player.position && distance(player.position, spawn) < 1.5, `immediate combat spawn for ${opened.team}`, 2000),
  ]);
  assert.deepEqual([alive.roomState, alive.canRespawnControl, alive.respawnReady, alive.respawnCooldownSec],
    ['in_game', false, false, 0], 'successful respawn removes the respawn controls');
}
