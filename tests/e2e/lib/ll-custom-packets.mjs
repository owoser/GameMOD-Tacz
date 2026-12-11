/**
 * LeviLamina custom packet layer (MinecraftPacketIds::LeviLaminaRuntimePacket = 201)
 * for bedboo test bots.
 *
 * Implements the client side of LeviLamina's `levilamina:register` handshake so
 * bedboo bots can connect cleanly to LeviLamina servers running mods that emit
 * clientbound custom packets (such as TACZ-Bedrock v1.2.0-beta.2), decode/record
 * those packets on the bot, and avoid bedrock-protocol parse errors on packet ID 201.
 */

export const LEVILAMINA_RUNTIME_PACKET_ID = 201;

const U64_MASK = 0xffffffffffffffffn;
const FNV1A_OFFSET = 0xcbf29ce484222325n;
const FNV1A_PRIME = 0x100000001b3n;
const HASH_GOLDEN = 0x9e3779b9n;

/**
 * Exact 64-bit FNV-1a hash matching `ll::hash_utils::doHash(std::string_view)`.
 */
export function doHash64(str) {
  let hash = FNV1A_OFFSET;
  const buf = Buffer.from(str, 'utf8');
  for (let i = 0; i < buf.length; i++) {
    // In C++ on x64 Windows `char` is signed, sign-extended to uint64; ASCII bytes (0..127) are identical.
    const byte = buf[i] < 128 ? BigInt(buf[i]) : BigInt(buf[i] - 256) & U64_MASK;
    hash = ((hash ^ byte) * FNV1A_PRIME) & U64_MASK;
  }
  return hash;
}

/**
 * Exact formula matching `ll::network::makePacketRuntimeId(id, version)`.
 */
export function makePacketRuntimeId(id, version = 0) {
  const hash = doHash64(id);
  if (!version) return hash;
  const v = BigInt(version >>> 0);
  const combined = (hash ^ ((v + HASH_GOLDEN + ((hash << 6n) & U64_MASK) + (hash >> 2n)) & U64_MASK)) & U64_MASK;
  return combined;
}

export const REGISTER_PACKET_ID = makePacketRuntimeId('levilamina:register', 0);

/**
 * Default clientbound packets declared required by TACZ-Bedrock v1.2.0-beta.2
 * (from MRUIAW/TACZ-Bedrock src/net/PacketContract.cpp).
 */
export const DEFAULT_TACZ_CLIENT_PACKETS = [
  { name: 'tacz::net::CrawlConfigPacket', version: 0 },
  { name: 'tacz::net::BulletPacket', version: 0 },
  { name: 'tacz::net::BulletPlacementPacket', version: 0 },
  { name: 'tacz::net::BulletHolePacket', version: 0 },
  { name: 'tacz::net::AmmoVisualPacket', version: 0 },
  { name: 'tacz::net::ServerConfigSyncPacket', version: 2 },
  { name: 'tacz::net::SyncedShooterDataPacket', version: 5 },
  { name: 'tacz::net::ServerSoundPacket', version: 1 },
  { name: 'tacz::net::HitFeedbackPacket', version: 2 },
  { name: 'tacz::net::AmmoStorageOpenPacket', version: 2 },
  { name: 'tacz::net::AmmoStorageContentsPacket', version: 2 },
  { name: 'tacz::net::HudToastPacket', version: 1 },
];

export function readUnsignedVarInt(buf, offset) {
  let result = 0n;
  let shift = 0n;
  let pos = offset;
  while (pos < buf.length) {
    const byte = buf[pos++];
    result |= BigInt(byte & 0x7f) << shift;
    if ((byte & 0x80) === 0) {
      return { value: result, nextOffset: pos };
    }
    shift += 7n;
    if (shift > 63n) throw new Error('VarInt overflow');
  }
  throw new Error('Unexpected EOF reading VarInt');
}

export function writeUnsignedVarInt(value) {
  let v = BigInt(value);
  const bytes = [];
  do {
    let b = Number(v & 0x7fn);
    v >>= 7n;
    if (v !== 0n) b |= 0x80;
    bytes.push(b);
  } while (v !== 0n);
  return Buffer.from(bytes);
}

export function encodeCustomPacket(runtimeId, payload) {
  const header = writeUnsignedVarInt(LEVILAMINA_RUNTIME_PACKET_ID);
  const id = Buffer.alloc(8);
  id.writeBigUInt64LE(runtimeId);
  return Buffer.concat([header, id, payload]);
}

export function sendCustomPacket(client, name, version, payload) {
  client.sendBuffer(encodeCustomPacket(makePacketRuntimeId(name, version), payload), true);
}

export function encodeRegisterPacket(runtimeIds, registered = true) {
  const regBuf = Buffer.from([registered ? 1 : 0]);
  const countBuf = writeUnsignedVarInt(runtimeIds.length);
  const listBuf = Buffer.allocUnsafe(runtimeIds.length * 8);
  for (let i = 0; i < runtimeIds.length; i++) {
    listBuf.writeBigUInt64LE(runtimeIds[i] & U64_MASK, i * 8);
  }
  return encodeCustomPacket(REGISTER_PACKET_ID, Buffer.concat([regBuf, countBuf, listBuf]));
}

function decodeRegisterPayload(payload) {
  if (payload.length < 2) return null;
  const registered = payload[0] !== 0;
  const { value: countBig, nextOffset } = readUnsignedVarInt(payload, 1);
  const count = Number(countBig);
  const ids = [];
  let pos = nextOffset;
  for (let i = 0; i < count && pos + 8 <= payload.length; i++) {
    ids.push(payload.readBigUInt64LE(pos));
    pos += 8;
  }
  return { registered, ids };
}

/**
 * Attach LeviLamina packet ID 201 support onto a bedboo bot's underlying bedrock-protocol client.
 * Must be called synchronously right after `bedboo.createBot(...)` (before login finishes).
 */
export function attachLeviLaminaPacketSupport(
  client,
  {
    packets = DEFAULT_TACZ_CLIENT_PACKETS,
    onPacket = null,
  } = {}
) {
  if (!client || typeof client.readPacket !== 'function' || client.bedd) {
    return { handledIds: [], nameById: new Map() };
  }

  const nameById = new Map();
  nameById.set(REGISTER_PACKET_ID, 'levilamina:register');
  const handledIds = [REGISTER_PACKET_ID];

  for (const spec of packets) {
    const rid = typeof spec === 'bigint' ? spec : makePacketRuntimeId(spec.name, spec.version ?? 0);
    if (typeof spec === 'object' && spec.name) {
      nameById.set(rid, spec.name);
    }
    if (!handledIds.includes(rid)) {
      handledIds.push(rid);
    }
  }

  let sentClientRegister = false;
  const sendClientRegister = () => {
    if (sentClientRegister) return;
    sentClientRegister = true;
    const reply = encodeRegisterPacket(handledIds, true);
    client.sendBuffer(reply, true);
  };

  // Ensure our RegisterPacket is ALWAYS transmitted on the wire BEFORE
  // resource_pack_client_response triggers BDS ServerNetworkHandler::createNewPlayer.
  if (typeof client.write === 'function') {
    const origWrite = client.write.bind(client);
    client.write = function patchedWrite(name, params) {
      if (name === 'resource_pack_client_response') {
        sendClientRegister();
      }
      return origWrite(name, params);
    };
  }
  if (typeof client.queue === 'function') {
    const origQueue = client.queue.bind(client);
    client.queue = function patchedQueue(name, params) {
      if (name === 'resource_pack_client_response') {
        sendClientRegister();
      }
      return origQueue(name, params);
    };
  }

  const origReadPacket = client.readPacket.bind(client);

  client.readPacket = function patchedReadPacket(packet) {
    if (Buffer.isBuffer(packet) && packet.length > 0) {
      try {
        const { value: headerVal, nextOffset } = readUnsignedVarInt(packet, 0);
        const packetId = Number(headerVal & 0x3ffn);
        // HologramLib sends visual-only debug shapes. On 1.26.60 the
        // bedboo decoder cannot read all of them, and no headless assertion uses them.
        if (packetId === 328 && client.options?.version === '1.26.60') return;
        if (packetId === LEVILAMINA_RUNTIME_PACKET_ID && nextOffset + 8 <= packet.length) {
          const runtimeId = packet.readBigUInt64LE(nextOffset);
          const payload = packet.subarray(nextOffset + 8);
          const name = nameById.get(runtimeId) ?? `ll_unknown_${runtimeId.toString(16)}`;

          if (runtimeId === REGISTER_PACKET_ID) {
            const parsed = decodeRegisterPayload(payload);
            if (parsed?.registered) {
              sendClientRegister();
            }
            onPacket?.({ runtimeId, name, payload, parsed, at: Date.now() });
          } else {
            onPacket?.({ runtimeId, name, payload, at: Date.now() });
          }
          return;
        }
      } catch {
        // Fall through to vanilla deserializer if header could not be parsed
      }
    }
    return origReadPacket(packet);
  };

  return { handledIds, nameById };
}
