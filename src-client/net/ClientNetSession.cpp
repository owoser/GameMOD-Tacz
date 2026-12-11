#include "net/ClientNetSession.h"

#include "net/GamePackets.h"
#include "ll/api/io/Logger.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/network/packet/PacketRegistrar.h"
#include "mc/network/NetworkIdentifier.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>
#include <random>
#include <string_view>
#include <tuple>
#include <utility>

namespace gamemod_tacz::client {
namespace {
using namespace std::chrono_literals;

std::int64_t monoMs(ClientClock::time_point now) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

Json parse(std::string const& text) {
    // Packet strings are size-bounded by the shared codec. Bound nesting too
    // before nlohmann builds a recursive value tree (including destruction).
    int depth = 0;
    bool quoted = false, escaped = false;
    for (auto ch : text) {
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (ch == '\\')
                escaped = true;
            else if (ch == '"')
                quoted = false;
        } else if (ch == '"')
            quoted = true;
        else if (ch == '{' || ch == '[') {
            if (++depth > 48) return {};
        } else if (ch == '}' || ch == ']') {
            if (--depth < 0) return {};
        }
    }
    return Json::parse(text, nullptr, false);
}

bool validContainer(Json const& json) {
    return json.is_array() || json.is_object();
}

bool hasMatchHud(net::HudPhase phase) {
    return phase >= net::HudPhase::Countdown && phase <= net::HudPhase::Spectating;
}

template <typename PacketT> struct Handler final : ll::network::IPacketHandler {
    using Forward = void (*)(void*, NetworkIdentifier const&, PacketT const&);
    void* session = nullptr;
    Forward forward = nullptr;

    void handle(NetworkIdentifier const& sender, NetEventCallback&, ll::network::PacketSide side,
                ll::network::Packet const& packet) const override {
        if (side == ll::network::PacketSide::Client && forward) {
            forward(session, sender, static_cast<PacketT const&>(packet));
        }
    }

    bool attach(ll::network::PacketRegistrar& registry) {
        return registry.registerHandler(ll::network::getPacketId<PacketT>, ll::network::getPacketRuntimeId<PacketT>,
                                        *this, ll::network::PacketSide::Client);
    }

    void detach(ll::network::PacketRegistrar& registry) {
        registry.unregisterHandler(ll::network::getPacketRuntimeId<PacketT>, ll::network::PacketSide::Client);
    }
};
} // namespace

struct ClientNetSession::Impl {
    mutable std::mutex mutex;
    std::mutex lifecycle;
    ClientSnapshot state;
    mutable std::shared_ptr<ClientSnapshot const> published;
    bool enabled = false, tacz = false, rejected = false;
    std::string version;
    std::string nonceRoot;
    std::uint64_t nonceSeq = 0, screenRevision = 0, gunsmithRevision = 0, hostRevision = 0, feedbackSeq = 0;
    std::uint32_t seq = 0, lastPong = 0;
    std::array<std::pair<std::uint32_t, std::int64_t>, 16> probes{};
    std::optional<NetworkIdentifier> remote;
    ClientClock::time_point nextHello{}, nextPing{}, lastPongAt{};
    double lastRtt = 0.0, jitter = 0.0, ping = 0.0;

    std::tuple<Handler<net::ServerWelcomePacket>, Handler<net::RttPongPacket>, Handler<net::UiOpenScreenPacket>,
               Handler<net::RoomStateSyncPacket>, Handler<net::GunsmithSyncPacket>, Handler<net::EconomySyncPacket>,
               Handler<net::HudMatchStatePacket>, Handler<net::KillFeedEventPacket>,
               Handler<net::ScoreboardSnapshotPacket>, Handler<net::HitMarkerEventPacket>>
        handlers;

    template <typename P> void bind(Handler<P>& handler) {
        handler.session = this;
        handler.forward = [](void* self, NetworkIdentifier const& sender, P const& packet) {
            auto& impl = *static_cast<Impl*>(self);
            std::lock_guard lock(impl.mutex);
            if (!impl.enabled || !impl.state.joined || (impl.remote && *impl.remote != sender)) return;
            if constexpr (std::is_same_v<P, net::ServerWelcomePacket>) {
                if (!impl.state.accepted && !impl.rejected) {
                    impl.remote = sender;
                    impl.receive(packet);
                    impl.published.reset();
                }
            } else if (impl.state.accepted) {
                impl.receive(packet);
                impl.published.reset();
            }
        };
    }

    void reset(bool joined) {
        state = {};
        published.reset();
        state.joined = joined;
        state.screenRevision = ++screenRevision;
        state.gunsmithRevision = ++gunsmithRevision;
        remote.reset();
        rejected = false;
        probes.fill({});
        nextHello = nextPing = lastPongAt = {};
        lastPong = 0;
        lastRtt = jitter = ping = 0.0;
    }

    void receive(net::ServerWelcomePacket const& packet) {
        state.accepted = packet.accepted && packet.serverProtocolVersion == net::kProtocolVersion;
        rejected = !state.accepted;
        state.hudActive = state.accepted && packet.hudActive;
        state.serverCapabilities = packet.serverCapabilities;
        state.shopCatalogHash = packet.shopCatalogHash;
        ll::mod::NativeMod::current()->getLogger().info(
            "[ClientNet] ServerWelcome: accepted={} proto={} caps={}",
            state.accepted, packet.serverProtocolVersion, state.serverCapabilities
        );
    }

    void receive(net::RttPongPacket const& packet) {
        auto& outstanding = probes[packet.seq % probes.size()];
        if (outstanding.first != packet.seq || outstanding.second != packet.clientSendMonoMs ||
            static_cast<std::int32_t>(packet.seq - lastPong) <= 0)
            return;
        auto const now = ClientClock::now();
        auto const elapsed = monoMs(now) - outstanding.second;
        outstanding = {};
        if (elapsed < 0 || elapsed > 10000) return;
        lastPong = packet.seq;
        auto const rtt = static_cast<double>(elapsed);
        bool const first = state.pingMs < 0;
        jitter = first ? 0.0 : jitter + (std::abs(rtt - lastRtt) - jitter) * 0.2;
        auto const peer = static_cast<double>(std::min(packet.peerRttMs, 9999u));
        auto const sample = peer > 0 ? 0.65 * peer + 0.35 * rtt : rtt;
        ping = first ? sample : ping + (sample - ping) * 0.25;
        state.pingMs = static_cast<int>(std::lround(ping));
        state.jitterMs = static_cast<int>(std::lround(jitter));
        lastRtt = rtt;
        lastPongAt = now;
    }

    void receive(net::UiOpenScreenPacket const& packet) {
        if (packet.screenKind > static_cast<std::uint8_t>(net::ScreenKind::AdminPanel)) return;
        auto parsed = parse(packet.contextJson);
        state.screen = static_cast<net::ScreenKind>(packet.screenKind);
        state.context = parsed.is_object() ? std::move(parsed) : Json::object();
        state.screenRevision = ++screenRevision;
    }

    static std::string_view roomId(Json const& value) {
        auto const id = value.find("roomId");
        if (id == value.end()) return {};
        auto const* label = id->get_ptr<std::string const*>();
        return label ? std::string_view(*label) : std::string_view{};
    }

    void receive(net::RoomStateSyncPacket const& packet) {
        auto parsed = parse(packet.payloadJson);
        if (!validContainer(parsed)) return;
        switch (static_cast<net::RoomSyncKind>(packet.syncKind)) {
        case net::RoomSyncKind::RoomList:
            state.rooms = std::move(parsed);
            break;
        case net::RoomSyncKind::WaitingSnapshot:
            if (parsed.is_object()) {
                if (roomId(parsed) != roomId(state.host)) state.host = {};
                state.waiting = std::move(parsed);
            }
            break;
        case net::RoomSyncKind::HostConfigSnapshot:
            if (parsed.is_object()) {
                state.host = std::move(parsed);
                state.hostRevision = ++hostRevision;
            }
            break;
        case net::RoomSyncKind::ActionFeedback:
            if (parsed.is_object()) {
                state.roomFeedback = std::move(parsed);
                state.roomFeedbackSeq = ++feedbackSeq;
            }
            break;
        case net::RoomSyncKind::LobbySummary:
            state.lobby = std::move(parsed);
            state.host = {};
            state.waiting = {};
            break;
        case net::RoomSyncKind::AdminSnapshot:
            if (parsed.is_object()) state.admin = std::move(parsed);
            break;
        }
    }

    void receive(net::GunsmithSyncPacket const& packet) {
        if (auto data = parse(packet.catalogAndLoadoutsJson); data.is_object()) {
            state.gunsmith = std::move(data);
            state.gunsmithRevision = ++gunsmithRevision;
        }
    }

    void receive(net::EconomySyncPacket const& packet) {
        auto parsed = parse(packet.payloadJson);
        if (!validContainer(parsed)) return;
        switch (static_cast<net::EconomySyncKind>(packet.syncKind)) {
        case net::EconomySyncKind::ShopCatalog:
            if (parsed.is_object()) {
                auto it = parsed.find("catalogHash");
                if (it != parsed.end() && it->is_string()) state.shopCatalogHash = it->get<std::string>();
            }
            state.shop = std::move(parsed);
            break;
        case net::EconomySyncKind::WalletAndInventory:
            state.inventory = std::move(parsed);
            break;
        case net::EconomySyncKind::PurchaseResult:
            if (parsed.is_object()) {
                state.purchaseResult = std::move(parsed);
                state.purchaseResultSeq = ++feedbackSeq;
            }
            break;
        }
    }

    void receive(net::HudMatchStatePacket const& packet) {
        if (packet.phase > static_cast<std::uint8_t>(net::HudPhase::Spectating) ||
            packet.mode > static_cast<std::uint8_t>(net::HudMode::FreeForAll))
            return;
        auto const phase = static_cast<net::HudPhase>(packet.phase);
        if (!hasMatchHud(phase) || (!state.hud.roomCode.empty() && state.hud.roomCode != packet.roomCode)) {
            state.feed.clear();
            state.hit = {};
            if (state.scoreboard.roomCode != packet.roomCode || packet.roomCode.empty()) state.scoreboard = {};
        }
        auto data = parse(packet.objectiveJson);
        state.hud = {phase,
                     static_cast<net::HudMode>(packet.mode),
                     packet.roomCode,
                     packet.redScore,
                     packet.blueScore,
                     packet.targetScore,
                     packet.timeRemainingSec,
                     packet.isSpectator,
                     data.is_object() ? std::move(data) : Json::object(),
                     ClientClock::now()};
    }

    void receive(net::KillFeedEventPacket const& packet) {
        if (!hasMatchHud(state.hud.phase)) return;
        if (state.feed.size() == 5) state.feed.pop_front();
        state.feed.push_back({packet.killerName, packet.victimName, packet.weaponGunId, packet.weaponDisplayName,
                              packet.killerTeam, packet.victimTeam, packet.killerIsBot, packet.victimIsBot,
                              packet.isHeadshot, packet.isWallbang, ClientClock::now()});
    }

    void receive(net::ScoreboardSnapshotPacket const& packet) {
        if (packet.mode > static_cast<std::uint8_t>(net::HudMode::FreeForAll)) return;
        auto data = parse(packet.rowsJson);
        if (!data.is_array()) return;
        std::vector<net::ScoreboardRowDto> rows;
        for (auto const& row : data) {
            if (rows.size() >= 128) break;
            if (!row.is_object()) continue;
            try {
                rows.push_back(row.get<net::ScoreboardRowDto>());
            } catch (Json::exception const&) { /* Skip just the malformed row. */
            }
        }
        state.scoreboard = {packet.roomName, packet.roomCode, static_cast<net::HudMode>(packet.mode), packet.isRanked,
                            std::move(rows)};
    }

    void receive(net::HitMarkerEventPacket const& packet) {
        if (state.hud.phase != net::HudPhase::InGame || state.hud.spectator) return;
        state.hit = {packet.isHeadshot, packet.isKill, ClientClock::now()};
    }

    template <typename Packet, typename Action> bool send(Action action, Json payload) {
        if (!payload.is_object() || !Packet::canSendToServer()) return false;
        {
            std::lock_guard lock(mutex);
            if (!enabled || !state.joined || !state.accepted) return false;
            if (!payload.contains("txNonce")) payload["txNonce"] = nonceRoot + ":" + std::to_string(++nonceSeq);
        }
        Packet packet;
        packet.action = static_cast<std::uint8_t>(action);
        packet.payloadJson = payload.dump(-1, ' ', false, Json::error_handler_t::replace);
        if (packet.payloadJson.size() > net::kMaxJsonPayloadBytes) return false;
        packet.sendToServer();
        return true;
    }
};

ClientNetSession::ClientNetSession() : m(std::make_unique<Impl>()) {}
ClientNetSession::~ClientNetSession() = default;

bool ClientNetSession::enable(std::string modVersion, bool taczPresent) {
    std::lock_guard lifetime(m->lifecycle);
    {
        std::lock_guard lock(m->mutex);
        if (m->enabled) return true;
        m->version = std::move(modVersion);
        m->tacz = taczPresent;
        std::random_device random;
        m->nonceRoot = std::to_string(monoMs(ClientClock::now())) + "-" + std::to_string(random()) + "-" +
                       std::to_string(random());
    }
    auto& registry = ll::network::PacketRegistrar::getInstance();
    std::array<bool, std::tuple_size_v<decltype(Impl::handlers)>> registered{};
    std::apply(
        [&](auto&... handler) {
            (m->bind(handler), ...);
            std::size_t i = 0;
            ((registered[i++] = handler.attach(registry)), ...);
        },
        m->handlers);
    if (!std::ranges::all_of(registered, [](bool ok) { return ok; })) {
        std::apply(
            [&](auto&... handler) {
                std::size_t i = 0;
                (
                    [&] {
                        if (registered[i++]) handler.detach(registry);
                    }(),
                    ...);
            },
            m->handlers);
        return false;
    }
    std::lock_guard lock(m->mutex);
    m->enabled = true;
    return true;
}

void ClientNetSession::disable() {
    std::lock_guard lifetime(m->lifecycle);
    {
        std::lock_guard lock(m->mutex);
        if (!std::exchange(m->enabled, false)) return;
        m->reset(false);
    }
    auto& registry = ll::network::PacketRegistrar::getInstance();
    std::apply([&](auto&... handler) { (handler.detach(registry), ...); }, m->handlers);
}

void ClientNetSession::join() {
    {
        std::lock_guard lock(m->mutex);
        if (!m->enabled) return;
        m->reset(true);
    }
    tick();
}

void ClientNetSession::exit() {
    std::lock_guard lock(m->mutex);
    m->reset(false);
}

void ClientNetSession::tick() {
    auto const now = ClientClock::now();
    bool const canHello = net::ClientHelloPacket::canSendToServer();
    bool const canPing = net::RttPingPacket::canSendToServer();
    std::optional<net::ClientHelloPacket> hello;
    std::optional<net::RttPingPacket> ping;
    {
        std::lock_guard lock(m->mutex);
        if (!m->enabled || !m->state.joined) return;
        while (!m->state.feed.empty() && now - m->state.feed.front().received >= 5s) {
            m->state.feed.pop_front();
            m->published.reset();
        }
        if (m->state.hit.received != ClientClock::time_point{} && now - m->state.hit.received >= 150ms) {
            m->state.hit = {};
            m->published.reset();
        }
        if (m->state.pingMs >= 0 && now - m->lastPongAt > 4s) {
            m->state.pingMs = -1;
            m->state.jitterMs = 0;
            m->published.reset();
        }

        if (canHello && !m->state.accepted && !m->rejected && now >= m->nextHello) {
            hello.emplace();
            hello->clientModVersion = m->version;
            hello->protocolVersion = net::kProtocolVersion;
            hello->capabilityFlags =
                net::CapabilityFlags::kUiNative | net::CapabilityFlags::kFpsHud | net::CapabilityFlags::kRttProbe;
            if (m->tacz) hello->capabilityFlags |= net::CapabilityFlags::kTaczSdk;
            m->nextHello = now + 1s;
        } else if (canPing && m->state.accepted && (m->state.serverCapabilities & net::CapabilityFlags::kRttProbe) &&
                   now >= m->nextPing) {
            ping.emplace();
            if (++m->seq == 0) ++m->seq;
            ping->seq = m->seq;
            ping->clientSendMonoMs = monoMs(now);
            m->probes[m->seq % m->probes.size()] = {m->seq, ping->clientSendMonoMs};
            m->nextPing = now + 1s;
        }
    }
    if (hello) hello->sendToServer();
    if (ping) ping->sendToServer();
}

std::shared_ptr<ClientSnapshot const> ClientNetSession::snapshot() const {
    std::lock_guard lock(m->mutex);
    if (!m->published) m->published = std::make_shared<ClientSnapshot const>(m->state);
    return m->published;
}

bool ClientNetSession::sendRoomAction(net::RoomActionType action, Json payload) {
    return m->send<net::RoomActionPacket>(action, std::move(payload));
}
bool ClientNetSession::sendGunsmithAction(net::GunsmithActionType action, Json payload) {
    return m->send<net::GunsmithActionPacket>(action, std::move(payload));
}
bool ClientNetSession::sendEconomyAction(net::EconomyActionType action, Json payload) {
    return m->send<net::EconomyActionPacket>(action, std::move(payload));
}
bool ClientNetSession::sendConfirmLeave(Json const& promptId) {
    if (!(promptId.is_string() || promptId.is_number_integer())) return false;
    return sendRoomAction(net::RoomActionType::ConfirmLeave, {{"promptId", promptId}});
}

} // namespace gamemod_tacz::client
