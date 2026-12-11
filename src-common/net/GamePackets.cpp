#include "net/GamePackets.h"

#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace gamemod_tacz::net {

namespace {

::Bedrock::Result<void> readByteField(::ReadOnlyBinaryStream& stream, std::uint8_t& out) {
    auto res = stream.getByte();
    if (!res) {
        return nonstd::make_unexpected(res.error());
    }
    out = static_cast<std::uint8_t>(res.value());
    return {};
}

::Bedrock::Result<void> readBoolField(::ReadOnlyBinaryStream& stream, bool& out) {
    auto res = stream.getBool();
    if (!res) {
        return nonstd::make_unexpected(res.error());
    }
    out = res.value();
    return {};
}

::Bedrock::Result<void> readVarIntField(::ReadOnlyBinaryStream& stream, std::int32_t& out) {
    auto res = stream.getVarInt();
    if (!res) {
        return nonstd::make_unexpected(res.error());
    }
    out = static_cast<std::int32_t>(res.value());
    return {};
}

::Bedrock::Result<void> readUnsignedVarIntField(::ReadOnlyBinaryStream& stream, std::uint32_t& out) {
    auto res = stream.getUnsignedVarInt();
    if (!res) {
        return nonstd::make_unexpected(res.error());
    }
    out = static_cast<std::uint32_t>(res.value());
    return {};
}

::Bedrock::Result<void> readVarInt64Field(::ReadOnlyBinaryStream& stream, std::int64_t& out) {
    auto res = stream.getVarInt64();
    if (!res) {
        return nonstd::make_unexpected(res.error());
    }
    out = static_cast<std::int64_t>(res.value());
    return {};
}

::Bedrock::Result<void> readFloatField(::ReadOnlyBinaryStream& stream, float& out) {
    auto res = stream.getFloat();
    if (!res) {
        return nonstd::make_unexpected(res.error());
    }
    out = res.value();
    return {};
}

::Bedrock::Result<void>
readStringField(::ReadOnlyBinaryStream& stream, std::string& out, std::size_t maxBytes) {
    if (auto res = stream.getString(out, maxBytes); !res) {
        return nonstd::make_unexpected(res.error());
    }
    return {};
}

} // namespace

void RttPingPacket::write(::BinaryStream& stream) const {
    stream.writeUnsignedVarInt(seq, nullptr, nullptr);
    stream.writeVarInt64(clientSendMonoMs, nullptr, nullptr);
}

::Bedrock::Result<void> RttPingPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readUnsignedVarIntField(stream, seq); !r) return r;
    if (auto r = readVarInt64Field(stream, clientSendMonoMs); !r) return r;
    return {};
}

void RttPongPacket::write(::BinaryStream& stream) const {
    stream.writeUnsignedVarInt(seq, nullptr, nullptr);
    stream.writeVarInt64(clientSendMonoMs, nullptr, nullptr);
    stream.writeVarInt64(serverRecvMonoMs, nullptr, nullptr);
    stream.writeUnsignedVarInt(peerRttMs, nullptr, nullptr);
}

::Bedrock::Result<void> RttPongPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readUnsignedVarIntField(stream, seq); !r) return r;
    if (auto r = readVarInt64Field(stream, clientSendMonoMs); !r) return r;
    if (auto r = readVarInt64Field(stream, serverRecvMonoMs); !r) return r;
    if (auto r = readUnsignedVarIntField(stream, peerRttMs); !r) return r;
    return {};
}

void UiOpenScreenPacket::write(::BinaryStream& stream) const {
    stream.writeByte(screenKind, nullptr, nullptr);
    stream.writeString(contextJson, nullptr, nullptr);
}

::Bedrock::Result<void> UiOpenScreenPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readByteField(stream, screenKind); !r) return r;
    if (auto r = readStringField(stream, contextJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void RoomActionPacket::write(::BinaryStream& stream) const {
    stream.writeByte(action, nullptr, nullptr);
    stream.writeString(payloadJson, nullptr, nullptr);
}

::Bedrock::Result<void> RoomActionPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readByteField(stream, action); !r) return r;
    if (auto r = readStringField(stream, payloadJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void RoomStateSyncPacket::write(::BinaryStream& stream) const {
    stream.writeByte(syncKind, nullptr, nullptr);
    stream.writeString(payloadJson, nullptr, nullptr);
}

::Bedrock::Result<void> RoomStateSyncPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readByteField(stream, syncKind); !r) return r;
    if (auto r = readStringField(stream, payloadJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void GunsmithSyncPacket::write(::BinaryStream& stream) const {
    stream.writeString(catalogAndLoadoutsJson, nullptr, nullptr);
}

::Bedrock::Result<void> GunsmithSyncPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readStringField(stream, catalogAndLoadoutsJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void GunsmithActionPacket::write(::BinaryStream& stream) const {
    stream.writeByte(action, nullptr, nullptr);
    stream.writeString(payloadJson, nullptr, nullptr);
}

::Bedrock::Result<void> GunsmithActionPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readByteField(stream, action); !r) return r;
    if (auto r = readStringField(stream, payloadJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void EconomySyncPacket::write(::BinaryStream& stream) const {
    stream.writeByte(syncKind, nullptr, nullptr);
    stream.writeString(payloadJson, nullptr, nullptr);
}

::Bedrock::Result<void> EconomySyncPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readByteField(stream, syncKind); !r) return r;
    if (auto r = readStringField(stream, payloadJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void EconomyActionPacket::write(::BinaryStream& stream) const {
    stream.writeByte(action, nullptr, nullptr);
    stream.writeString(payloadJson, nullptr, nullptr);
}

::Bedrock::Result<void> EconomyActionPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readByteField(stream, action); !r) return r;
    if (auto r = readStringField(stream, payloadJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void HudMatchStatePacket::write(::BinaryStream& stream) const {
    stream.writeByte(phase, nullptr, nullptr);
    stream.writeByte(mode, nullptr, nullptr);
    stream.writeString(roomCode, nullptr, nullptr);
    stream.writeVarInt(redScore, nullptr, nullptr);
    stream.writeVarInt(blueScore, nullptr, nullptr);
    stream.writeVarInt(targetScore, nullptr, nullptr);
    stream.writeVarInt(timeRemainingSec, nullptr, nullptr);
    stream.writeByte(playerTeam, nullptr, nullptr);
    stream.writeBool(isSpectator, nullptr, nullptr);
    stream.writeString(objectiveJson, nullptr, nullptr);
}

::Bedrock::Result<void> HudMatchStatePacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readByteField(stream, phase); !r) return r;
    if (auto r = readByteField(stream, mode); !r) return r;
    if (auto r = readStringField(stream, roomCode, kMaxShortStringBytes); !r) return r;
    if (auto r = readVarIntField(stream, redScore); !r) return r;
    if (auto r = readVarIntField(stream, blueScore); !r) return r;
    if (auto r = readVarIntField(stream, targetScore); !r) return r;
    if (auto r = readVarIntField(stream, timeRemainingSec); !r) return r;
    if (auto r = readByteField(stream, playerTeam); !r) return r;
    if (auto r = readBoolField(stream, isSpectator); !r) return r;
    if (auto r = readStringField(stream, objectiveJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void KillFeedEventPacket::write(::BinaryStream& stream) const {
    stream.writeString(killerName, nullptr, nullptr);
    stream.writeByte(killerTeam, nullptr, nullptr);
    stream.writeBool(killerIsBot, nullptr, nullptr);
    stream.writeString(victimName, nullptr, nullptr);
    stream.writeByte(victimTeam, nullptr, nullptr);
    stream.writeBool(victimIsBot, nullptr, nullptr);
    stream.writeString(weaponGunId, nullptr, nullptr);
    stream.writeString(weaponDisplayName, nullptr, nullptr);
    stream.writeBool(isHeadshot, nullptr, nullptr);
    stream.writeBool(isWallbang, nullptr, nullptr);
    stream.writeUnsignedVarInt(timestampMs, nullptr, nullptr);
}

::Bedrock::Result<void> KillFeedEventPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readStringField(stream, killerName, kMaxShortStringBytes); !r) return r;
    if (auto r = readByteField(stream, killerTeam); !r) return r;
    if (auto r = readBoolField(stream, killerIsBot); !r) return r;
    if (auto r = readStringField(stream, victimName, kMaxShortStringBytes); !r) return r;
    if (auto r = readByteField(stream, victimTeam); !r) return r;
    if (auto r = readBoolField(stream, victimIsBot); !r) return r;
    if (auto r = readStringField(stream, weaponGunId, kMaxShortStringBytes); !r) return r;
    if (auto r = readStringField(stream, weaponDisplayName, kMaxShortStringBytes); !r) return r;
    if (auto r = readBoolField(stream, isHeadshot); !r) return r;
    if (auto r = readBoolField(stream, isWallbang); !r) return r;
    if (auto r = readUnsignedVarIntField(stream, timestampMs); !r) return r;
    return {};
}

void ScoreboardSnapshotPacket::write(::BinaryStream& stream) const {
    stream.writeString(roomName, nullptr, nullptr);
    stream.writeString(roomCode, nullptr, nullptr);
    stream.writeByte(mode, nullptr, nullptr);
    stream.writeVarInt(redScore, nullptr, nullptr);
    stream.writeVarInt(blueScore, nullptr, nullptr);
    stream.writeBool(isRanked, nullptr, nullptr);
    stream.writeString(rowsJson, nullptr, nullptr);
}

::Bedrock::Result<void> ScoreboardSnapshotPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readStringField(stream, roomName, kMaxShortStringBytes); !r) return r;
    if (auto r = readStringField(stream, roomCode, kMaxShortStringBytes); !r) return r;
    if (auto r = readByteField(stream, mode); !r) return r;
    if (auto r = readVarIntField(stream, redScore); !r) return r;
    if (auto r = readVarIntField(stream, blueScore); !r) return r;
    if (auto r = readBoolField(stream, isRanked); !r) return r;
    if (auto r = readStringField(stream, rowsJson, kMaxJsonPayloadBytes); !r) return r;
    return {};
}

void HitMarkerEventPacket::write(::BinaryStream& stream) const {
    stream.writeBool(isHeadshot, nullptr, nullptr);
    stream.writeBool(isKill, nullptr, nullptr);
    stream.writeFloat(damage, nullptr, nullptr);
}

::Bedrock::Result<void> HitMarkerEventPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto r = readBoolField(stream, isHeadshot); !r) return r;
    if (auto r = readBoolField(stream, isKill); !r) return r;
    if (auto r = readFloatField(stream, damage); !r) return r;
    return {};
}

void ensureAllGamePacketsRegistered() {
    ensureCoreHandshakePacketsRegistered();
    (void)RttPingPacket::sRegistered;
    (void)RttPongPacket::sRegistered;
    (void)UiOpenScreenPacket::sRegistered;
    (void)RoomActionPacket::sRegistered;
    (void)RoomStateSyncPacket::sRegistered;
    (void)GunsmithSyncPacket::sRegistered;
    (void)GunsmithActionPacket::sRegistered;
    (void)EconomySyncPacket::sRegistered;
    (void)EconomyActionPacket::sRegistered;
    (void)HudMatchStatePacket::sRegistered;
    (void)KillFeedEventPacket::sRegistered;
    (void)ScoreboardSnapshotPacket::sRegistered;
    (void)HitMarkerEventPacket::sRegistered;
}

} // namespace gamemod_tacz::net
