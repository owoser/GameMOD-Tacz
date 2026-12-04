#pragma once

#include "mode/SpawnSelector.h"
#include "room/RoomTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gamemod_tacz {

struct MatchOutcome {
    TeamId      winner = TeamId::None;
    std::string reason;
    std::string winnerUuid{}; // Both winner fields empty means a draw if completed.
    bool        completed = true;
};

struct ModeHudInfo {
    int                      soloScore = 0;
    int                      soloLeaderScore = 0;
    int                      soloRank = 0;
    std::string              soloLeaderName;
    std::string              winnerName;
    std::vector<std::string> detailLines;
    std::string              bossText;
    float                    bossProgress = -1.0f;
    bool                     aborted = false;
};

struct MvpSummary {
    std::string uuid;
    std::string name;
    int         kills   = 0;
    int         deaths  = 0;
    int         assists = 0;
};

class IGameMode {
public:
    virtual ~IGameMode() = default;

    [[nodiscard]] virtual GameModeType type() const noexcept = 0;

    virtual void reset()                                   = 0;
    virtual void onMatchStart(RoomConfig const& cfg)       = 0;
    virtual void onKill(
        RoomConfig const&                cfg,
        RoomPlayer*                      killer,
        RoomPlayer&                      victim,
        std::vector<RoomPlayer*> const&  assisters,
        bool                             headshot
    ) = 0;

    [[nodiscard]] virtual std::optional<MatchOutcome> checkWinCondition(
        RoomConfig const& cfg,
        int               elapsedSec,
        int               redCount,
        int               blueCount,
        int               emptyTeamDurationSec
    ) const = 0;

    [[nodiscard]] virtual std::optional<Location> selectRespawnLocation(
        RoomConfig const&            cfg,
        TeamId                       team,
        std::vector<Location> const& aliveEnemies,
        uint64_t                     currentTick,
        std::span<SpawnExposure const> exposure = {}
    ) = 0;

    [[nodiscard]] virtual int   getTeamScore(TeamId team) const noexcept                            = 0;
    [[nodiscard]] virtual float getProgressRatio(RoomConfig const& cfg, int elapsedSec) const noexcept = 0;
    [[nodiscard]] virtual MvpSummary computeMvp(std::unordered_map<std::string, RoomPlayer> const& players) const = 0;
};

// Mode-independent combat stats and MVP; score and round semantics stay mode-specific.
void recordKillStats(RoomPlayer* killer, RoomPlayer& victim, std::vector<RoomPlayer*> const& assisters, bool headshot);
[[nodiscard]] MvpSummary computeMatchMvp(std::unordered_map<std::string, RoomPlayer> const& players);

} // namespace gamemod_tacz
