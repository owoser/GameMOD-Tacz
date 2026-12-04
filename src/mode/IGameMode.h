#pragma once

#include "room/RoomTypes.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gamemod_tacz {

struct MatchOutcome {
    TeamId      winner = TeamId::None; // None = draw
    std::string reason;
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
        uint64_t                     currentTick
    ) = 0;

    [[nodiscard]] virtual int   getTeamScore(TeamId team) const noexcept                            = 0;
    [[nodiscard]] virtual float getProgressRatio(RoomConfig const& cfg, int elapsedSec) const noexcept = 0;
    [[nodiscard]] virtual MvpSummary computeMvp(std::unordered_map<std::string, RoomPlayer> const& players) const = 0;
};

[[nodiscard]] std::unique_ptr<IGameMode> createGameMode(GameModeType type);

} // namespace gamemod_tacz
