#include "net/ServerNetGateway.h"

#include "ll/api/io/Logger.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/network/packet/PacketRegistrar.h"
#include "ll/api/service/Bedrock.h"
#include "mc/network/NetworkIdentifier.h"
#include "mc/network/NetworkPeer.h"
#include "mc/network/NetworkSystem.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/network/connection/DisconnectFailReason.h"
#include "mc/server/ServerPlayer.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace gamemod_tacz::net {

namespace {

constexpr std::uint64_t kHandshakeTimeoutTicks = 200; // 10 seconds at 20 TPS
constexpr std::uint64_t kPeerRttRefreshTicks   = 20;  // 1 second at 20 TPS

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()
    )
        .count();
}

ServerPlayer* resolveServerPlayer(NetworkIdentifier const& netId, SubClientId subId) {
    auto handler = ll::service::getServerNetworkHandler();
    if (!handler) {
        return nullptr;
    }
    return handler->_getServerPlayer(netId, subId);
}

std::uint32_t queryPeerRttMs(NetworkIdentifier const& netId) {
    auto netSys = ll::service::getNetworkSystem();
    if (!netSys) {
        return 0;
    }
    auto* peer = netSys->getPeerForUser(netId);
    if (!peer) {
        return 0;
    }
    auto const status = peer->getNetworkStatus();
    auto const avgMs  = status.mAveragePing->count();
    auto const curMs  = status.mCurrentPing->count();
    auto const chosen = avgMs > 0 ? avgMs : curMs;
    return chosen > 0 ? static_cast<std::uint32_t>(std::min<long long>(chosen, 9999)) : 0u;
}

nlohmann::json parsePayloadOrEmpty(std::string const& raw) {
    if (raw.empty()) {
        return nlohmann::json::object();
    }
    auto parsed = nlohmann::json::parse(raw, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return nlohmann::json::object();
    }
    return parsed;
}

struct ClientSessionState {
    std::uint64_t joinedAtTick      = 0;
    bool          handshakeAccepted = false;
    bool          isBot             = false;
    int           smoothedPingMs    = 0;
    std::string   clientVersion;
};

} // namespace

struct ServerNetGateway::Impl {
    mutable std::mutex                             mutex;
    bool                                           enabled                = false;
    bool                                           requireCompanionClient = true;
    ServerGatewayCallbacks                         callbacks;
    std::unordered_map<std::string, ClientSessionState> sessions;

    template <class PacketT, class Fn>
    class LambdaHandler final : public ll::network::IPacketHandler {
    public:
        explicit LambdaHandler(Fn fn) : mFn(std::move(fn)) {}
        void handle(
            NetworkIdentifier const&   netId,
            NetEventCallback&,
            ll::network::PacketSide,
            ll::network::Packet const& packet
        ) const override {
            mFn(netId, static_cast<PacketT const&>(packet));
        }

    private:
        Fn mFn;
    };

    std::unique_ptr<ll::network::IPacketHandler> helloHandler;
    std::unique_ptr<ll::network::IPacketHandler> rttPingHandler;
    std::unique_ptr<ll::network::IPacketHandler> roomActionHandler;
    std::unique_ptr<ll::network::IPacketHandler> gunsmithActionHandler;
    std::unique_ptr<ll::network::IPacketHandler> economyActionHandler;

    void handleClientHello(NetworkIdentifier const& netId, ClientHelloPacket const& pkt) {
        auto* player = resolveServerPlayer(netId, pkt.mSenderSubId);
        if (!player) {
            return;
        }
        auto const uuid = player->getUuid().asString();

        ServerWelcomePacket welcome;
        welcome.serverProtocolVersion = kProtocolVersion;
        welcome.serverCapabilities    = CapabilityFlags::kAll;
        welcome.telemetryIntervalMs   = 1000;
        welcome.hudActive             = true;

        bool const versionOk = pkt.protocolVersion >= kMinProtocolVersion && pkt.protocolVersion == kProtocolVersion;
        bool const capsOk    = (pkt.capabilityFlags & CapabilityFlags::kUiNative) != 0;

        if (!versionOk) {
            welcome.accepted     = false;
            welcome.rejectReason = "基岩行动 (Bedrock Ops) 配套客户端协议版本不兼容，请更新至最新版客户端模组。";
            if (welcome.canSendTo(*player)) {
                welcome.sendTo(*player);
            }
            ServerNetGateway::getInstance().disconnectWithReason(*player, welcome.rejectReason);
            return;
        }
        if (!capsOk) {
            welcome.accepted     = false;
            welcome.rejectReason = "基岩行动 (Bedrock Ops) 配套客户端缺少必需原生 UI 能力，请检查客户端模组完整性。";
            if (welcome.canSendTo(*player)) {
                welcome.sendTo(*player);
            }
            ServerNetGateway::getInstance().disconnectWithReason(*player, welcome.rejectReason);
            return;
        }

        std::string armoryHash;
        std::string shopHash;
        std::function<void(Player&)> acceptedCb;
        {
            std::lock_guard lock(mutex);
            if (callbacks.onGetCatalogHashes) {
                callbacks.onGetCatalogHashes(armoryHash, shopHash);
            }
            acceptedCb             = callbacks.onClientAccepted;
            auto& st               = sessions[uuid];
            st.handshakeAccepted   = true;
            st.clientVersion       = pkt.clientModVersion;
            st.smoothedPingMs      = static_cast<int>(queryPeerRttMs(netId));
        }

        welcome.accepted          = true;
        welcome.armoryCatalogHash = std::move(armoryHash);
        welcome.shopCatalogHash   = std::move(shopHash);
        if (welcome.canSendTo(*player)) {
            welcome.sendTo(*player);
        }
        if (acceptedCb) {
            acceptedCb(*player);
        }
    }

    void handleRttPing(NetworkIdentifier const& netId, RttPingPacket const& pkt) {
        auto* player = resolveServerPlayer(netId, pkt.mSenderSubId);
        if (!player) {
            return;
        }
        auto const peerRtt = queryPeerRttMs(netId);
        auto const uuid    = player->getUuid().asString();
        {
            std::lock_guard lock(mutex);
            if (auto it = sessions.find(uuid); it != sessions.end() && peerRtt > 0) {
                it->second.smoothedPingMs = static_cast<int>(peerRtt);
            }
        }
        RttPongPacket pong;
        pong.seq              = pkt.seq;
        pong.clientSendMonoMs = pkt.clientSendMonoMs;
        pong.serverRecvMonoMs = steadyNowMs();
        pong.peerRttMs        = peerRtt;
        if (pong.canSendTo(*player)) {
            pong.sendTo(*player);
        }
    }

    void handleRoomAction(NetworkIdentifier const& netId, RoomActionPacket const& pkt) {
        if (!isValidRoomAction(pkt.action)) return;
        auto* player = resolveServerPlayer(netId, pkt.mSenderSubId);
        if (!player) {
            return;
        }
        std::function<void(Player&, RoomActionType, nlohmann::json const&)> cb;
        {
            std::lock_guard lock(mutex);
            cb = callbacks.onRoomAction;
        }
        if (cb) {
            cb(*player, static_cast<RoomActionType>(pkt.action), parsePayloadOrEmpty(pkt.payloadJson));
        }
    }

    void handleGunsmithAction(NetworkIdentifier const& netId, GunsmithActionPacket const& pkt) {
        auto* player = resolveServerPlayer(netId, pkt.mSenderSubId);
        if (!player) {
            return;
        }
        std::function<void(Player&, GunsmithActionType, nlohmann::json const&)> cb;
        {
            std::lock_guard lock(mutex);
            cb = callbacks.onGunsmithAction;
        }
        if (cb) {
            cb(*player, static_cast<GunsmithActionType>(pkt.action), parsePayloadOrEmpty(pkt.payloadJson));
        }
    }

    void handleEconomyAction(NetworkIdentifier const& netId, EconomyActionPacket const& pkt) {
        auto* player = resolveServerPlayer(netId, pkt.mSenderSubId);
        if (!player) {
            return;
        }
        std::function<void(Player&, EconomyActionType, nlohmann::json const&)> cb;
        {
            std::lock_guard lock(mutex);
            cb = callbacks.onEconomyAction;
        }
        if (cb) {
            cb(*player, static_cast<EconomyActionType>(pkt.action), parsePayloadOrEmpty(pkt.payloadJson));
        }
    }
};

ServerNetGateway& ServerNetGateway::getInstance() {
    static ServerNetGateway instance;
    return instance;
}

ServerNetGateway::ServerNetGateway() : mImpl(std::make_unique<Impl>()) {}
ServerNetGateway::~ServerNetGateway() = default;

void ServerNetGateway::enable(ServerGatewayCallbacks callbacks) {
    ensureAllGamePacketsRegistered();
    auto& registrar = ll::network::PacketRegistrar::getInstance();

    std::lock_guard lock(mImpl->mutex);
    mImpl->callbacks = std::move(callbacks);
    if (mImpl->enabled) {
        return;
    }

    auto make = []<class PacketT, class Fn>(Fn&& fn) {
        return std::make_unique<Impl::LambdaHandler<PacketT, std::decay_t<Fn>>>(std::forward<Fn>(fn));
    };

    mImpl->helloHandler = make.operator()<ClientHelloPacket>([this](NetworkIdentifier const& netId, ClientHelloPacket const& p) {
        mImpl->handleClientHello(netId, p);
    });
    mImpl->rttPingHandler = make.operator()<RttPingPacket>([this](NetworkIdentifier const& netId, RttPingPacket const& p) {
        mImpl->handleRttPing(netId, p);
    });
    mImpl->roomActionHandler = make.operator()<RoomActionPacket>([this](NetworkIdentifier const& netId, RoomActionPacket const& p) {
        mImpl->handleRoomAction(netId, p);
    });
    mImpl->gunsmithActionHandler = make.operator()<GunsmithActionPacket>([this](NetworkIdentifier const& netId, GunsmithActionPacket const& p) {
        mImpl->handleGunsmithAction(netId, p);
    });
    mImpl->economyActionHandler = make.operator()<EconomyActionPacket>([this](NetworkIdentifier const& netId, EconomyActionPacket const& p) {
        mImpl->handleEconomyAction(netId, p);
    });

    registrar.registerHandler(
        ll::network::getPacketId<ClientHelloPacket>,
        ll::network::getPacketRuntimeId<ClientHelloPacket>,
        *mImpl->helloHandler,
        ll::network::PacketSide::Server
    );
    registrar.registerHandler(
        ll::network::getPacketId<RttPingPacket>,
        ll::network::getPacketRuntimeId<RttPingPacket>,
        *mImpl->rttPingHandler,
        ll::network::PacketSide::Server
    );
    registrar.registerHandler(
        ll::network::getPacketId<RoomActionPacket>,
        ll::network::getPacketRuntimeId<RoomActionPacket>,
        *mImpl->roomActionHandler,
        ll::network::PacketSide::Server
    );
    registrar.registerHandler(
        ll::network::getPacketId<GunsmithActionPacket>,
        ll::network::getPacketRuntimeId<GunsmithActionPacket>,
        *mImpl->gunsmithActionHandler,
        ll::network::PacketSide::Server
    );
    registrar.registerHandler(
        ll::network::getPacketId<EconomyActionPacket>,
        ll::network::getPacketRuntimeId<EconomyActionPacket>,
        *mImpl->economyActionHandler,
        ll::network::PacketSide::Server
    );

    mImpl->enabled = true;
}

void ServerNetGateway::disable() {
    auto& registrar = ll::network::PacketRegistrar::getInstance();
    std::lock_guard lock(mImpl->mutex);
    if (!mImpl->enabled) {
        return;
    }
    registrar.unregisterHandler(ll::network::getPacketRuntimeId<ClientHelloPacket>, ll::network::PacketSide::Server);
    registrar.unregisterHandler(ll::network::getPacketRuntimeId<RttPingPacket>, ll::network::PacketSide::Server);
    registrar.unregisterHandler(ll::network::getPacketRuntimeId<RoomActionPacket>, ll::network::PacketSide::Server);
    registrar.unregisterHandler(ll::network::getPacketRuntimeId<GunsmithActionPacket>, ll::network::PacketSide::Server);
    registrar.unregisterHandler(ll::network::getPacketRuntimeId<EconomyActionPacket>, ll::network::PacketSide::Server);

    mImpl->helloHandler.reset();
    mImpl->rttPingHandler.reset();
    mImpl->roomActionHandler.reset();
    mImpl->gunsmithActionHandler.reset();
    mImpl->economyActionHandler.reset();
    mImpl->sessions.clear();
    mImpl->callbacks = {};
    mImpl->enabled   = false;
}

void ServerNetGateway::setRequireCompanionClient(bool required) noexcept {
    std::lock_guard lock(mImpl->mutex);
    mImpl->requireCompanionClient = required;
}

bool ServerNetGateway::requireCompanionClient() const noexcept {
    std::lock_guard lock(mImpl->mutex);
    return mImpl->requireCompanionClient;
}

void ServerNetGateway::onPlayerJoin(Player& player, std::uint64_t serverTick) {
    auto const uuid = player.getUuid().asString();
    std::lock_guard lock(mImpl->mutex);
    bool const bot = mImpl->callbacks.isBotPlayer ? mImpl->callbacks.isBotPlayer(player) : player.isSimulatedPlayer();
    auto&      st  = mImpl->sessions[uuid];
    st.joinedAtTick      = serverTick;
    st.isBot             = bot;
    if (bot) {
        st.handshakeAccepted = true;
        st.smoothedPingMs    = 0;
    }
}

void ServerNetGateway::onPlayerLeave(std::string_view uuid) {
    std::lock_guard lock(mImpl->mutex);
    mImpl->sessions.erase(std::string(uuid));
}

void ServerNetGateway::tick(Level& level, std::uint64_t serverTick) {
    std::vector<std::string> toKick;
    bool const               refreshRtt = (serverTick % kPeerRttRefreshTicks) == 0;

    {
        std::lock_guard lock(mImpl->mutex);
        if (!mImpl->enabled) {
            return;
        }
        if (mImpl->requireCompanionClient) {
            for (auto const& [uuid, st] : mImpl->sessions) {
                if (!st.isBot && !st.handshakeAccepted && serverTick >= st.joinedAtTick + kHandshakeTimeoutTicks) {
                    toKick.push_back(uuid);
                }
            }
        }
    }

    for (auto const& uuid : toKick) {
        if (auto* p = level.getPlayer(mce::UUID::fromString(uuid))) {
            disconnectWithReason(
                *p,
                "未检测到 基岩行动 (Bedrock Ops) 配套客户端模组或协议握手超时，请安装同版本 基岩行动 (Bedrock Ops) 客户端后再进服。"
            );
        }
        onPlayerLeave(uuid);
    }

    if (refreshRtt) {
        level.forEachPlayer([this](Player& player) -> bool {
            if (player.isSimulatedPlayer()) {
                return true;
            }
            auto const uuid = player.getUuid().asString();
            auto const rtt  = queryPeerRttMs(player.getNetworkIdentifier());
            std::lock_guard lock(mImpl->mutex);
            if (auto it = mImpl->sessions.find(uuid); it != mImpl->sessions.end() && rtt > 0) {
                it->second.smoothedPingMs = static_cast<int>(rtt);
            }
            return true;
        });
    }
}

bool ServerNetGateway::isHandshakeAccepted(std::string_view uuid) const {
    std::lock_guard lock(mImpl->mutex);
    auto const it = mImpl->sessions.find(std::string(uuid));
    return it != mImpl->sessions.end() && it->second.handshakeAccepted;
}

int ServerNetGateway::getPlayerPingMs(std::string_view uuid) const {
    std::lock_guard lock(mImpl->mutex);
    auto const it = mImpl->sessions.find(std::string(uuid));
    return it != mImpl->sessions.end() ? it->second.smoothedPingMs : 0;
}

bool ServerNetGateway::sendOpenScreen(Player const& player, ScreenKind kind, nlohmann::json const& context) const {
    UiOpenScreenPacket pkt;
    pkt.screenKind  = static_cast<std::uint8_t>(kind);
    pkt.contextJson = context.is_null() ? "{}" : context.dump();
    if (!pkt.canSendTo(player)) {
        return false;
    }
    pkt.sendTo(player);
    return true;
}

bool ServerNetGateway::sendRoomState(Player const& player, RoomSyncKind kind, nlohmann::json const& payload) const {
    RoomStateSyncPacket pkt;
    pkt.syncKind    = static_cast<std::uint8_t>(kind);
    pkt.payloadJson = payload.dump();
    if (!pkt.canSendTo(player)) {
        return false;
    }
    pkt.sendTo(player);
    return true;
}

bool ServerNetGateway::sendGunsmithSync(Player const& player, nlohmann::json const& payload) const {
    GunsmithSyncPacket pkt;
    pkt.catalogAndLoadoutsJson = payload.dump();
    if (!pkt.canSendTo(player)) {
        return false;
    }
    pkt.sendTo(player);
    return true;
}

bool ServerNetGateway::sendEconomySync(Player const& player, EconomySyncKind kind, nlohmann::json const& payload) const {
    EconomySyncPacket pkt;
    pkt.syncKind    = static_cast<std::uint8_t>(kind);
    pkt.payloadJson = payload.dump();
    if (!pkt.canSendTo(player)) {
        return false;
    }
    pkt.sendTo(player);
    return true;
}

bool ServerNetGateway::sendHudMatchState(Player const& player, HudMatchStatePacket const& packet) const {
    if (!packet.canSendTo(player)) {
        return false;
    }
    packet.sendTo(player);
    return true;
}

bool ServerNetGateway::sendKillFeed(Player const& player, KillFeedEventPacket const& packet) const {
    if (!packet.canSendTo(player)) {
        return false;
    }
    packet.sendTo(player);
    return true;
}

bool ServerNetGateway::sendScoreboard(Player const& player, ScoreboardSnapshotPacket const& packet) const {
    if (!packet.canSendTo(player)) {
        return false;
    }
    packet.sendTo(player);
    return true;
}

bool ServerNetGateway::sendHitMarker(Player const& player, bool isHeadshot, bool isKill, float damage) const {
    HitMarkerEventPacket pkt;
    pkt.isHeadshot = isHeadshot;
    pkt.isKill     = isKill;
    pkt.damage     = damage;
    if (!pkt.canSendTo(player)) {
        return false;
    }
    pkt.sendTo(player);
    return true;
}

void ServerNetGateway::disconnectWithReason(Player const& player, std::string const& message) const {
    auto handler = ll::service::getServerNetworkHandler();
    if (!handler) {
        return;
    }
    handler->disconnectClientWithMessage(
        player.getNetworkIdentifier(),
        player.getClientSubId(),
        Connection::DisconnectFailReason::Kicked,
        message,
        std::nullopt
    );
}

} // namespace gamemod_tacz::net
