#pragma once

#include "net/HandshakePackets.h"
#include "net/ProtocolSchemas.h"
#include "net/ProtocolVersion.h"

#include "ll/api/network/packet/Packet.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace gamemod_tacz::net {

class RttPingPacket final : public ll::network::PacketBase<RttPingPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:rtt_ping";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Server;
    static constexpr bool                    Optional       = false;

    std::uint32_t seq              = 0;
    std::int64_t  clientSendMonoMs = 0;

    RttPingPacket()
    : PacketBase(
          PacketPriority::ImmediatePriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          false
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class RttPongPacket final : public ll::network::PacketBase<RttPongPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:rtt_pong";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::uint32_t seq              = 0;
    std::int64_t  clientSendMonoMs = 0;
    std::int64_t  serverRecvMonoMs = 0;
    std::uint32_t peerRttMs        = 0;

    RttPongPacket()
    : PacketBase(
          PacketPriority::ImmediatePriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          false
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class UiOpenScreenPacket final : public ll::network::PacketBase<UiOpenScreenPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:ui_open_screen";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::uint8_t screenKind = static_cast<std::uint8_t>(ScreenKind::PlayerHub);
    std::string  contextJson;

    UiOpenScreenPacket()
    : PacketBase(
          PacketPriority::HighPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class RoomActionPacket final : public ll::network::PacketBase<RoomActionPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:room_action";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Server;
    static constexpr bool                    Optional       = false;

    std::uint8_t action = static_cast<std::uint8_t>(RoomActionType::RequestList);
    std::string  payloadJson;

    RoomActionPacket()
    : PacketBase(
          PacketPriority::HighPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class RoomStateSyncPacket final : public ll::network::PacketBase<RoomStateSyncPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:room_state_sync";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::uint8_t syncKind = static_cast<std::uint8_t>(RoomSyncKind::RoomList);
    std::string  payloadJson;

    RoomStateSyncPacket()
    : PacketBase(
          PacketPriority::MediumPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class GunsmithSyncPacket final : public ll::network::PacketBase<GunsmithSyncPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:gunsmith_sync";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::string catalogAndLoadoutsJson;

    GunsmithSyncPacket()
    : PacketBase(
          PacketPriority::MediumPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class GunsmithActionPacket final : public ll::network::PacketBase<GunsmithActionPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:gunsmith_action";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Server;
    static constexpr bool                    Optional       = false;

    std::uint8_t action = static_cast<std::uint8_t>(GunsmithActionType::RequestSync);
    std::string  payloadJson;

    GunsmithActionPacket()
    : PacketBase(
          PacketPriority::HighPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class EconomySyncPacket final : public ll::network::PacketBase<EconomySyncPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:economy_sync";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::uint8_t syncKind = static_cast<std::uint8_t>(EconomySyncKind::ShopCatalog);
    std::string  payloadJson;

    EconomySyncPacket()
    : PacketBase(
          PacketPriority::MediumPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class EconomyActionPacket final : public ll::network::PacketBase<EconomyActionPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:economy_action";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Server;
    static constexpr bool                    Optional       = false;

    std::uint8_t action = static_cast<std::uint8_t>(EconomyActionType::RequestCatalog);
    std::string  payloadJson;

    EconomyActionPacket()
    : PacketBase(
          PacketPriority::HighPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class HudMatchStatePacket final : public ll::network::PacketBase<HudMatchStatePacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:hud_match_state";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::uint8_t phase            = static_cast<std::uint8_t>(HudPhase::None);
    std::uint8_t mode             = static_cast<std::uint8_t>(HudMode::TeamDeathmatch);
    std::string  roomCode;
    std::int32_t redScore         = 0;
    std::int32_t blueScore        = 0;
    std::int32_t targetScore      = 30;
    std::int32_t timeRemainingSec = 0;
    std::uint8_t playerTeam       = 0;
    bool         isSpectator      = false;
    std::string  objectiveJson;

    HudMatchStatePacket()
    : PacketBase(
          PacketPriority::MediumPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class KillFeedEventPacket final : public ll::network::PacketBase<KillFeedEventPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:kill_feed";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::string   killerName;
    std::uint8_t  killerTeam  = 0;
    bool          killerIsBot = false;
    std::string   victimName;
    std::uint8_t  victimTeam  = 0;
    bool          victimIsBot = false;
    std::string   weaponGunId;
    std::string   weaponDisplayName;
    bool          isHeadshot  = false;
    bool          isWallbang  = false;
    std::uint32_t timestampMs = 0;

    KillFeedEventPacket()
    : PacketBase(
          PacketPriority::HighPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class ScoreboardSnapshotPacket final : public ll::network::PacketBase<ScoreboardSnapshotPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:scoreboard";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    std::string  roomName;
    std::string  roomCode;
    std::uint8_t mode      = static_cast<std::uint8_t>(HudMode::TeamDeathmatch);
    std::int32_t redScore  = 0;
    std::int32_t blueScore = 0;
    bool         isRanked  = true;
    std::string  rowsJson;

    ScoreboardSnapshotPacket()
    : PacketBase(
          PacketPriority::MediumPriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          true
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

class HitMarkerEventPacket final : public ll::network::PacketBase<HitMarkerEventPacket> {
public:
    static constexpr std::string_view        CustomPacketId = "bedrockops:hit_marker";
    static constexpr uint                    PacketVersion  = kProtocolVersion;
    static constexpr ll::network::PacketSide Side           = ll::network::PacketSide::Client;
    static constexpr bool                    Optional       = false;

    bool  isHeadshot = false;
    bool  isKill     = false;
    float damage     = 0.0f;

    HitMarkerEventPacket()
    : PacketBase(
          PacketPriority::ImmediatePriority,
          NetworkPeer::Reliability::ReliableOrdered,
          SubClientId::PrimaryClient,
          false
      ) {}

    void                                  write(::BinaryStream& stream) const override;
    [[nodiscard]] ::Bedrock::Result<void> read(::ReadOnlyBinaryStream& stream) override;
};

static_assert(!RttPingPacket::Optional && RttPingPacket::PacketVersion == kProtocolVersion);
static_assert(!RttPongPacket::Optional && RttPongPacket::PacketVersion == kProtocolVersion);
static_assert(!UiOpenScreenPacket::Optional && UiOpenScreenPacket::PacketVersion == kProtocolVersion);
static_assert(!RoomActionPacket::Optional && RoomActionPacket::PacketVersion == kProtocolVersion);
static_assert(!RoomStateSyncPacket::Optional && RoomStateSyncPacket::PacketVersion == kProtocolVersion);
static_assert(!GunsmithSyncPacket::Optional && GunsmithSyncPacket::PacketVersion == kProtocolVersion);
static_assert(!GunsmithActionPacket::Optional && GunsmithActionPacket::PacketVersion == kProtocolVersion);
static_assert(!EconomySyncPacket::Optional && EconomySyncPacket::PacketVersion == kProtocolVersion);
static_assert(!EconomyActionPacket::Optional && EconomyActionPacket::PacketVersion == kProtocolVersion);
static_assert(!HudMatchStatePacket::Optional && HudMatchStatePacket::PacketVersion == kProtocolVersion);
static_assert(!KillFeedEventPacket::Optional && KillFeedEventPacket::PacketVersion == kProtocolVersion);
static_assert(!ScoreboardSnapshotPacket::Optional && ScoreboardSnapshotPacket::PacketVersion == kProtocolVersion);
static_assert(!HitMarkerEventPacket::Optional && HitMarkerEventPacket::PacketVersion == kProtocolVersion);

void ensureAllGamePacketsRegistered();

} // namespace gamemod_tacz::net
