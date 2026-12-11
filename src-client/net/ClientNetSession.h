#pragma once

#include "net/ProtocolSchemas.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>

namespace gamemod_tacz::client {

using ClientClock = std::chrono::steady_clock;
using Json = nlohmann::json;

struct HudSnapshot {
    net::HudPhase phase = net::HudPhase::None;
    net::HudMode mode = net::HudMode::TeamDeathmatch;
    std::string roomCode;
    int redScore = 0, blueScore = 0, targetScore = 0, timeRemainingSec = 0;
    bool spectator = false;
    Json objective = Json::object();
    ClientClock::time_point received{};
};

struct KillFeedLine {
    std::string killer, victim, gunId, weaponName;
    std::uint8_t killerTeam = 0, victimTeam = 0;
    bool killerBot = false, victimBot = false, headshot = false, wallbang = false;
    ClientClock::time_point received;
};

struct ScoreboardSnapshot {
    std::string roomName, roomCode;
    net::HudMode mode = net::HudMode::TeamDeathmatch;
    bool ranked = false;
    std::vector<net::ScoreboardRowDto> rows;
};

struct HitMarker {
    bool headshot = false, kill = false;
    ClientClock::time_point received{};
};

struct ClientSnapshot {
    bool joined = false, accepted = false, hudActive = false;
    std::uint32_t serverCapabilities = 0;
    std::string shopCatalogHash;
    int pingMs = -1, jitterMs = 0;
    std::uint64_t screenRevision = 0, gunsmithRevision = 0, hostRevision = 0;
    std::uint64_t roomFeedbackSeq = 0, purchaseResultSeq = 0;
    net::ScreenKind screen = net::ScreenKind::CloseAll;
    Json context = Json::object();
    Json rooms, waiting, host, lobby, roomFeedback, admin;
    Json gunsmith, shop, inventory, purchaseResult;
    HudSnapshot hud;
    std::deque<KillFeedLine> feed;
    ScoreboardSnapshot scoreboard;
    HitMarker hit;
};

class ClientNetSession {
  public:
    ClientNetSession();
    ~ClientNetSession();

    bool enable(std::string modVersion, bool taczPresent);
    void disable();
    void join();
    void exit();
    void tick();
    [[nodiscard]] std::shared_ptr<ClientSnapshot const> snapshot() const;

    bool sendRoomAction(net::RoomActionType action, Json payload = Json::object());
    bool sendGunsmithAction(net::GunsmithActionType action, Json payload = Json::object());
    bool sendEconomyAction(net::EconomyActionType action, Json payload = Json::object());
    bool sendConfirmLeave(Json const& promptId);

  private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace gamemod_tacz::client
