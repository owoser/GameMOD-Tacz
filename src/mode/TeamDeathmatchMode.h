#pragma once

#include "mode/IGameMode.h"
#include "mode/SpawnSelector.h"

namespace gamemod_tacz {

class TeamDeathmatchMode final : public IGameMode {
public:
    TeamDeathmatchMode() = default;

    [[nodiscard]] GameModeType type() const noexcept override { return GameModeType::TeamDeathmatch; }

    void reset() override;
    void onMatchStart(RoomConfig const& cfg) override;
    void onKill(
        RoomConfig const&               cfg,
        RoomPlayer*                     killer,
        RoomPlayer&                     victim,
        std::vector<RoomPlayer*> const& assisters,
        bool                            headshot
    ) override;

    [[nodiscard]] std::optional<MatchOutcome> checkWinCondition(
        RoomConfig const& cfg,
        int               elapsedSec,
        int               redCount,
        int               blueCount,
        int               emptyTeamDurationSec
    ) const override;

    [[nodiscard]] std::optional<Location> selectRespawnLocation(
        RoomConfig const&            cfg,
        TeamId                       team,
        std::vector<Location> const& aliveEnemies,
        uint64_t                     currentTick,
        std::span<SpawnExposure const> exposure = {}
    ) override;

    [[nodiscard]] int        getTeamScore(TeamId team) const noexcept override;
    [[nodiscard]] float      getProgressRatio(RoomConfig const& cfg, int elapsedSec) const noexcept override;
    [[nodiscard]] MvpSummary computeMvp(std::unordered_map<std::string, RoomPlayer> const& players) const override;

private:
    int           mRedScore  = 0;
    int           mBlueScore = 0;
    SpawnSelector mRedSelector;
    SpawnSelector mBlueSelector;
};

} // namespace gamemod_tacz
