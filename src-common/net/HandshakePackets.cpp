#include "net/HandshakePackets.h"

#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace gamemod_tacz::net {

void ClientHelloPacket::write(::BinaryStream& stream) const {
    stream.writeString(clientModVersion, nullptr, nullptr);
    stream.writeUnsignedVarInt(protocolVersion, nullptr, nullptr);
    stream.writeUnsignedVarInt(capabilityFlags, nullptr, nullptr);
    stream.writeString(resourcePackDigest, nullptr, nullptr);
    stream.writeBool(hudEnabled, nullptr, nullptr);
}

::Bedrock::Result<void> ClientHelloPacket::read(::ReadOnlyBinaryStream& stream) {
    if (auto res = stream.getString(clientModVersion, kMaxShortStringBytes); !res) {
        return nonstd::make_unexpected(res.error());
    }
    auto proto = stream.getUnsignedVarInt();
    if (!proto) {
        return nonstd::make_unexpected(proto.error());
    }
    protocolVersion = proto.value();

    auto caps = stream.getUnsignedVarInt();
    if (!caps) {
        return nonstd::make_unexpected(caps.error());
    }
    capabilityFlags = caps.value();

    if (auto res = stream.getString(resourcePackDigest, kMaxShortStringBytes); !res) {
        return nonstd::make_unexpected(res.error());
    }
    auto hud = stream.getBool();
    if (!hud) {
        return nonstd::make_unexpected(hud.error());
    }
    hudEnabled = hud.value();
    return {};
}

void ServerWelcomePacket::write(::BinaryStream& stream) const {
    stream.writeBool(accepted, nullptr, nullptr);
    stream.writeUnsignedVarInt(serverProtocolVersion, nullptr, nullptr);
    stream.writeUnsignedVarInt(serverCapabilities, nullptr, nullptr);
    stream.writeString(armoryCatalogHash, nullptr, nullptr);
    stream.writeString(shopCatalogHash, nullptr, nullptr);
    stream.writeUnsignedVarInt(telemetryIntervalMs, nullptr, nullptr);
    stream.writeBool(hudActive, nullptr, nullptr);
    stream.writeString(rejectReason, nullptr, nullptr);
}

::Bedrock::Result<void> ServerWelcomePacket::read(::ReadOnlyBinaryStream& stream) {
    auto acc = stream.getBool();
    if (!acc) {
        return nonstd::make_unexpected(acc.error());
    }
    accepted = acc.value();

    auto proto = stream.getUnsignedVarInt();
    if (!proto) {
        return nonstd::make_unexpected(proto.error());
    }
    serverProtocolVersion = proto.value();

    auto caps = stream.getUnsignedVarInt();
    if (!caps) {
        return nonstd::make_unexpected(caps.error());
    }
    serverCapabilities = caps.value();

    if (auto res = stream.getString(armoryCatalogHash, kMaxShortStringBytes); !res) {
        return nonstd::make_unexpected(res.error());
    }
    if (auto res = stream.getString(shopCatalogHash, kMaxShortStringBytes); !res) {
        return nonstd::make_unexpected(res.error());
    }
    auto interval = stream.getUnsignedVarInt();
    if (!interval) {
        return nonstd::make_unexpected(interval.error());
    }
    telemetryIntervalMs = interval.value();

    auto hud = stream.getBool();
    if (!hud) {
        return nonstd::make_unexpected(hud.error());
    }
    hudActive = hud.value();

    if (auto res = stream.getString(rejectReason, kMaxShortStringBytes); !res) {
        return nonstd::make_unexpected(res.error());
    }
    return {};
}

void ensureCoreHandshakePacketsRegistered() {
    (void)ClientHelloPacket::sRegistered;
    (void)ServerWelcomePacket::sRegistered;
}

} // namespace gamemod_tacz::net
