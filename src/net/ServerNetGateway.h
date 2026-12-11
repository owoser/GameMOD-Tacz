#pragma once

#include "net/GamePackets.h"
#include "net/HandshakePackets.h"
#include "net/ProtocolSchemas.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

class Level;
class Player;

namespace gamemod_tacz::net {

struct ServerGatewayCallbacks {
    std::function<void(Player&, RoomActionType, nlohmann::json const&)>     onRoomAction;
    std::function<void(Player&, GunsmithActionType, nlohmann::json const&)> onGunsmithAction;
    std::function<void(Player&, EconomyActionType, nlohmann::json const&)>  onEconomyAction;
    std::function<void(Player&)>                                            onClientAccepted;
    std::function<void(std::string& armoryHash, std::string& shopHash)>     onGetCatalogHashes;
    std::function<bool(Player const&)>                                      isBotPlayer;
};

class ServerNetGateway {
public:
    static ServerNetGateway& getInstance();

    ServerNetGateway(ServerNetGateway const&)            = delete;
    ServerNetGateway& operator=(ServerNetGateway const&) = delete;

    void enable(ServerGatewayCallbacks callbacks);
    void disable();

    void setRequireCompanionClient(bool required) noexcept;
    [[nodiscard]] bool requireCompanionClient() const noexcept;

    void onPlayerJoin(Player& player, std::uint64_t serverTick);
    void onPlayerLeave(std::string_view uuid);
    void tick(Level& level, std::uint64_t serverTick);

    [[nodiscard]] bool isHandshakeAccepted(std::string_view uuid) const;
    [[nodiscard]] int  getPlayerPingMs(std::string_view uuid) const;

    // Authoritative S2C senders (each checks Packet::canSendTo(player)).
    bool sendOpenScreen(Player const& player, ScreenKind kind, nlohmann::json const& context = {}) const;
    bool sendRoomState(Player const& player, RoomSyncKind kind, nlohmann::json const& payload) const;
    bool sendGunsmithSync(Player const& player, nlohmann::json const& payload) const;
    bool sendEconomySync(Player const& player, EconomySyncKind kind, nlohmann::json const& payload) const;
    bool sendHudMatchState(Player const& player, HudMatchStatePacket const& packet) const;
    bool sendKillFeed(Player const& player, KillFeedEventPacket const& packet) const;
    bool sendScoreboard(Player const& player, ScoreboardSnapshotPacket const& packet) const;
    bool sendHitMarker(Player const& player, bool isHeadshot, bool isKill, float damage) const;

    void disconnectWithReason(Player const& player, std::string const& message) const;

private:
    ServerNetGateway();
    ~ServerNetGateway();

    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace gamemod_tacz::net
