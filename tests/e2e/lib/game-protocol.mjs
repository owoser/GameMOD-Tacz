import assert from 'node:assert/strict';
import { readUnsignedVarInt, sendCustomPacket, writeUnsignedVarInt } from './ll-custom-packets.mjs';
import { RELEASE } from './real-client.mjs';

// Mirrors src-common/net/{ProtocolVersion,ProtocolSchemas,HandshakePackets,GamePackets}.h.
const VERSION = 1;
const NS = 'bedrockops:';
export const GAME_CLIENT_PACKETS = [
  'server_welcome', 'rtt_pong', 'ui_open_screen', 'room_state_sync', 'gunsmith_sync',
  'economy_sync', 'hud_match_state', 'kill_feed', 'scoreboard', 'hit_marker',
].map((name) => ({ name: NS + name, version: VERSION }));
export const screen = { close: 0, hub: 1, waiting: 3, gunsmith: 5, shop: 6, supply: 7, leave: 8, adminPanel: 9 };
export const roomSync = { list: 0, waiting: 1, host: 2, feedback: 3, lobby: 4, adminSnapshot: 5 };
export const phase = { waiting: 2, countdown: 3, playing: 4, roundEnd: 5, end: 6, spectating: 7 };
export const action = { list: 0, create: 1, leave: 4, team: 5, host: 8, confirmLeave: 13, adminCommand: 14, respawnNow: 15 };
export const economyAction = { catalog: 0, inventory: 1, purchase: 2 };
export const economySync = { catalog: 0, inventory: 1, purchase: 2 };
export const gunsmithAction = { sync: 0, save: 1, inspect: 5, stopInspect: 6 };

function str(text) {
  const bytes = Buffer.from(text, 'utf8');
  return Buffer.concat([writeUnsignedVarInt(bytes.length), bytes]);
}

function reader(payload) {
  let cursor = 0;
  return {
    byte() { return payload.readUInt8(cursor++); },
    uint() {
      const { value, nextOffset } = readUnsignedVarInt(payload, cursor);
      cursor = nextOffset;
      assert.ok(value <= 0xffffffffn, 'BedrockOps protocol u32');
      return Number(value);
    },
    int() { const n = this.uint(); return (n >>> 1) ^ -(n & 1); },
    text() {
      const size = this.uint();
      assert.ok(size <= payload.length - cursor, 'truncated BedrockOps protocol string');
      const value = payload.toString('utf8', cursor, cursor + size);
      cursor += size;
      return value;
    },
    json() { const t = this.text(); return t ? JSON.parse(t) : {}; },
  };
}

export function decode(name, payload) {
  const r = reader(payload);
  switch (name) {
    case 'server_welcome': return {
      accepted: Boolean(r.byte()), version: r.uint(), capabilities: r.uint(),
      armoryHash: r.text(), shopHash: r.text(), interval: r.uint(), hud: Boolean(r.byte()), reason: r.text(),
    };
    case 'ui_open_screen': case 'room_action': case 'room_state_sync': case 'economy_sync':
      return { kind: r.byte(), data: r.json() };
    case 'gunsmith_sync': return r.json();
    case 'hud_match_state': return {
      phase: r.byte(), mode: r.byte(), code: r.text(), red: r.int(), blue: r.int(),
      target: r.int(), time: r.int(), team: r.byte(), spectator: Boolean(r.byte()), objective: r.json(),
    };
    case 'scoreboard': return {
      roomName: r.text(), code: r.text(), mode: r.byte(), red: r.int(), blue: r.int(),
      ranked: Boolean(r.byte()), rows: r.json(),
    };
    case 'kill_feed': return {
      killer: r.text(), killerTeam: r.byte(), killerBot: Boolean(r.byte()),
      victim: r.text(), victimTeam: r.byte(), victimBot: Boolean(r.byte()),
      gunId: r.text(), displayName: r.text(), headshot: Boolean(r.byte()), wallbang: Boolean(r.byte()),
    };
    default: throw new Error(`No decoder for BedrockOps packet ${name}`);
  }
}

export function hello(bot, version = VERSION) {
  sendCustomPacket(bot.bot._client, NS + 'client_hello', VERSION, Buffer.concat([
    str(RELEASE.bedrockOps), writeUnsignedVarInt(version), writeUnsignedVarInt(0x0f), str(''), Buffer.of(1),
  ]));
}

function sendAction(bot, packet, kind, data) {
  sendCustomPacket(bot.bot._client, NS + packet, VERSION,
    Buffer.concat([Buffer.of(kind), str(JSON.stringify(data))]));
}

export function sendRoomAction(bot, kind, data = {}) { sendAction(bot, 'room_action', kind, data); }
export function sendEconomyAction(bot, kind, data = {}) { sendAction(bot, 'economy_action', kind, data); }
export function sendGunsmithAction(bot, kind, data = {}) { sendAction(bot, 'gunsmith_action', kind, data); }

// Call before sending an action. BotHandle's absolute index keeps advancing
// even after its 2,000-packet history starts evicting entries.
export function packetOffset(bot) {
  return bot.llPacketOffset ?? bot.llPackets.length;
}

export async function receive(bot, name, { since = 0, offset = 0, accepts = () => true, timeoutMs = 12000 } = {}) {
  const packet = await bot.waitForLlPacket((p) => p.name === NS + name && p.at >= since
    && (offset === 0 || (p.offset ?? bot.llPackets.indexOf(p)) >= offset)
    && accepts(decode(name, p.payload)), {
    label: offset === 0 ? name : `${name} at packet offset >= ${offset}`, timeoutMs,
  });
  return decode(name, packet.payload);
}

/** Send an administrator operation as a joined Be.D.D./bedboo test identity. */
export function sendAdminCommand(client, payload) {
  assert.equal(typeof payload?.op, 'string', 'AdminCommand requires an operation name');
  sendRoomAction(client, action.adminCommand, payload);
}

/** Resolve with the snapshot data, applying `accepts` to that data (not the envelope). */
export async function waitAdminSnapshot(client, { offset = 0, accepts = () => true, ...opts } = {}) {
  const { data } = await receive(client, 'room_state_sync', {
    ...opts, offset, accepts: (packet) => packet.kind === roomSync.adminSnapshot && accepts(packet.data),
  });
  return data;
}
