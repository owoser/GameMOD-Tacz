#include "mode/TeamDeathmatchMode.h"

#include <algorithm>

namespace gamemod_tacz {

void TeamDeathmatchMode::reset() {
    mRedScore  = 0;
    mBlueScore = 0;
    mRedSelector.reset();
    mBlueSelector.reset();
}

void TeamDeathmatchMode::onMatchStart(RoomConfig const&) { reset(); }

void TeamDeathmatchMode::onKill(
    RoomConfig const&,
    RoomPlayer*                     killer,
    RoomPlayer&                     victim,
    std::vector<RoomPlayer*> const& assisters,
    bool                            headshot
) {
    victim.stats.deaths += 1;
    victim.stats.streak  = 0;

    if (killer && killer->uuid != victim.uuid) {
        killer->stats.kills  += 1;
        killer->stats.streak += 1;
        killer->stats.maxStreak = std::max(killer->stats.maxStreak, killer->stats.streak);
        if (headshot) {
            killer->stats.headshots += 1;
        }
        if (killer->team == TeamId::Red) {
            mRedScore += 1;
        } else if (killer->team == TeamId::Blue) {
            mBlueScore += 1;
        }
    } else {
        // Suicide / environmental death awards a point to the opposing team in TDM
        if (victim.team == TeamId::Red) {
            mBlueScore += 1;
        } else if (victim.team == TeamId::Blue) {
            mRedScore += 1;
        }
    }

    for (RoomPlayer* assister : assisters) {
        if (!assister) continue;
        if (killer && assister->uuid == killer->uuid) continue;
        if (assister->uuid == victim.uuid) continue;
        assister->stats.assists += 1;
    }
}

std::optional<MatchOutcome> TeamDeathmatchMode::checkWinCondition(
    RoomConfig const& cfg,
    int               elapsedSec,
    int               redCount,
    int               blueCount,
    int               emptyTeamDurationSec
) const {
    if (cfg.rules.targetScore > 0) {
        if (mRedScore >= cfg.rules.targetScore) {
            return MatchOutcome{TeamId::Red, "红队率先达成目标击杀数"};
        }
        if (mBlueScore >= cfg.rules.targetScore) {
            return MatchOutcome{TeamId::Blue, "蓝队率先达成目标击杀数"};
        }
    }

    if (cfg.rules.matchDurationSec > 0 && elapsedSec >= cfg.rules.matchDurationSec) {
        if (mRedScore > mBlueScore) {
            return MatchOutcome{TeamId::Red, "比赛时间结束，红队比分领先"};
        }
        if (mBlueScore > mRedScore) {
            return MatchOutcome{TeamId::Blue, "比赛时间结束，蓝队比分领先"};
        }
        return MatchOutcome{TeamId::None, "比赛时间结束，双方平局"};
    }

    if (cfg.rules.emptyTeamForfeitSec > 0 && emptyTeamDurationSec >= cfg.rules.emptyTeamForfeitSec) {
        if (redCount == 0 && blueCount > 0) {
            return MatchOutcome{TeamId::Blue, "红队全员退出，蓝队获胜"};
        }
        if (blueCount == 0 && redCount > 0) {
            return MatchOutcome{TeamId::Red, "蓝队全员退出，红队获胜"};
        }
        if (redCount == 0 && blueCount == 0) {
            return MatchOutcome{TeamId::None, "双方均无在线玩家，对局终止"};
        }
    }

    return std::nullopt;
}

std::optional<Location> TeamDeathmatchMode::selectRespawnLocation(
    RoomConfig const&            cfg,
    TeamId                       team,
    std::vector<Location> const& aliveEnemies,
    uint64_t                     currentTick
) {
    PointRole const role     = (team == TeamId::Blue) ? PointRole::BlueSpawn : PointRole::RedSpawn;
    auto const&     spawns   = cfg.getRolePoints(role);
    auto&           selector = (team == TeamId::Blue) ? mBlueSelector : mRedSelector;

    auto const idx = selector.selectBestIndex(spawns, aliveEnemies, currentTick);
    if (!idx || *idx >= spawns.size()) {
        return std::nullopt;
    }
    return spawns[*idx];
}

int TeamDeathmatchMode::getTeamScore(TeamId team) const noexcept {
    if (team == TeamId::Red) return mRedScore;
    if (team == TeamId::Blue) return mBlueScore;
    return 0;
}

float TeamDeathmatchMode::getProgressRatio(RoomConfig const& cfg, int elapsedSec) const noexcept {
    float scoreRatio = 0.0f;
    if (cfg.rules.targetScore > 0) {
        scoreRatio = static_cast<float>(std::max(mRedScore, mBlueScore)) / static_cast<float>(cfg.rules.targetScore);
    }
    float timeRatio = 0.0f;
    if (cfg.rules.matchDurationSec > 0) {
        timeRatio = static_cast<float>(std::max(0, elapsedSec)) / static_cast<float>(cfg.rules.matchDurationSec);
    }
    return std::clamp(std::max(scoreRatio, timeRatio), 0.0f, 1.0f);
}

MvpSummary TeamDeathmatchMode::computeMvp(std::unordered_map<std::string, RoomPlayer> const& players) const {
    MvpSummary best{};
    bool       hasBest   = false;
    int        bestScore = -1000000;

    for (auto const& [uuid, rp] : players) {
        int const rating = rp.stats.kills * 100 + rp.stats.assists * 35 + rp.stats.headshots * 20 - rp.stats.deaths * 15;
        if (!hasBest || rating > bestScore || (rating == bestScore && rp.stats.kills > best.kills)
            || (rating == bestScore && rp.stats.kills == best.kills && rp.name < best.name)) {
            hasBest      = true;
            bestScore    = rating;
            best.uuid    = rp.uuid;
            best.name    = rp.name;
            best.kills   = rp.stats.kills;
            best.deaths  = rp.stats.deaths;
            best.assists = rp.stats.assists;
        }
    }
    return best;
}

std::unique_ptr<IGameMode> createGameMode(GameModeType) {
    // Phase 1 implements TeamDeathmatch; future modes (Domination, SearchAndDestroy, FreeForAll)
    // plug in cleanly here via the IGameMode strategy interface.
    return std::make_unique<TeamDeathmatchMode>();
}

} // namespace gamemod_tacz
