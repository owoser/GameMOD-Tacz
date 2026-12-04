#pragma once

#include "room/RoomTypes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace gamemod_tacz {

// Room supplies one entry per connected UUID. Views are borrowed only during each call.
struct ModeParticipant {
    std::string_view        uuid;
    TeamId                  team = TeamId::None;
    bool                    alive = false;
    std::optional<Location> location;
};

struct ObjectiveZone {
    Location center;
    double   radius = 4.0; // Spherical, inclusive boundary; different dimensions never overlap.
};

// Stable identifiers for adapters to localize. Winner identities are independent of the reason.
enum class ModeEndReason : uint8_t {
    None           = 0,
    TargetScore    = 1,
    TimeExpired    = 2,
    RoundWinTarget = 3,
    RoundTimeout   = 4,
    BombDetonated  = 5,
    BombDefused    = 6,
    Elimination    = 7,
    TeamForfeit    = 8,
};

struct ModeRuleResult {
    TeamId        winner = TeamId::None;
    std::string   winnerUuid;
    ModeEndReason reason = ModeEndReason::None;

    [[nodiscard]] bool isDraw() const noexcept { return winner == TeamId::None && winnerUuid.empty(); }
};

struct TeamRuleScore {
    int red = 0;
    int blue = 0;
};

struct DominationSettings {
    std::array<std::optional<ObjectiveZone>, 3> zones{}; // CaptureA/B/C, in that order
    int                                         targetScore        = 50;
    uint64_t                                    matchDurationTicks = 12'000;
    uint64_t                                    captureTicks       = 100;
    uint64_t                                    scoreIntervalTicks = 20;
};

struct DominationObjectiveSnapshot {
    PointRole role = PointRole::CaptureA;
    bool      enabled = false;
    TeamId    owner = TeamId::None;
    TeamId    capturingTeam = TeamId::None;
    bool      contested = false;
    uint64_t  progressTicks = 0;
    uint64_t  requiredTicks = 0;
};

class DominationRules {
public:
    void start(DominationSettings settings, uint64_t currentTick);
    // Samples describe the interval since the previous tick; sample every game tick for live play.
    // No time accrues on duplicate ticks; calls with older ticks are ignored.
    void tick(uint64_t currentTick, std::span<ModeParticipant const> participants);

    [[nodiscard]] TeamRuleScore scores() const noexcept { return mScores; }
    [[nodiscard]] std::array<DominationObjectiveSnapshot, 3> const& objectives() const noexcept { return mObjectives; }
    [[nodiscard]] std::optional<ModeRuleResult> const& outcome() const noexcept { return mOutcome; }
    [[nodiscard]] uint64_t remainingTicks(uint64_t currentTick) const noexcept;
    [[nodiscard]] float progress(uint64_t currentTick) const noexcept;

private:
    DominationSettings                         mSettings;
    std::array<DominationObjectiveSnapshot, 3> mObjectives{};
    TeamRuleScore                              mScores;
    std::optional<ModeRuleResult>               mOutcome;
    std::optional<uint64_t>                     mStartTick;
    uint64_t                                    mLastElapsed = 0;
};

struct SearchAndDestroySettings {
    std::array<std::optional<ObjectiveZone>, 2> sites{}; // BombSiteA/B, in that order
    int                                         targetRoundWins    = 4;
    uint64_t                                    roundDurationTicks = 1'600;
    uint64_t                                    bombDurationTicks  = 600;
    uint64_t                                    plantTicks         = 60;
    uint64_t                                    defuseTicks        = 100;
    std::optional<uint64_t>                     matchDurationTicks; // Absent = no overall clock
};

enum class SearchRoundPhase : uint8_t { NotStarted, Playing, BombPlanted, RoundEnded };
enum class BombInteractionKind : uint8_t { Plant, Defuse };

struct BombInteractionSnapshot {
    BombInteractionKind kind = BombInteractionKind::Plant;
    std::string         playerUuid;
    PointRole           site = PointRole::BombSiteA;
    uint64_t            progressTicks = 0;
    uint64_t            requiredTicks = 0;
    TeamId              team = TeamId::None;
};

struct SearchRoundSnapshot {
    uint64_t                               number = 0;
    SearchRoundPhase                       phase = SearchRoundPhase::NotStarted;
    TeamId                                 attackers = TeamId::None;
    TeamId                                 defenders = TeamId::None;
    uint64_t                               remainingTicks = 0;
    std::optional<PointRole>               plantedSite;
    std::optional<BombInteractionSnapshot> interaction;
    TeamId                                 winner = TeamId::None;
    ModeEndReason                          reason = ModeEndReason::None;
};

class SearchAndDestroyRules {
public:
    // Captures the round roster before Room spawns it. The next tick must see the spawned roster.
    void start(SearchAndDestroySettings settings, uint64_t currentTick, std::span<ModeParticipant const> participants);
    // Samples are authoritative through the current tick, including during skipped intervals.
    // A second sample at the same tick may reflect death or leave, but does not advance clocks.
    void tick(uint64_t currentTick, std::span<ModeParticipant const> participants);
    // A single interaction starts a channel. Range, enemy presence, death or disconnection cancels it.
    [[nodiscard]] bool interact(
        std::string_view                 playerUuid,
        uint64_t                         currentTick,
        std::span<ModeParticipant const> participants
    );
    // Room chooses the intermission length, then takes a fresh connected roster and respawns it.
    [[nodiscard]] bool beginNextRound(uint64_t currentTick, std::span<ModeParticipant const> participants);

    [[nodiscard]] bool canParticipate(std::string_view playerUuid) const noexcept;
    [[nodiscard]] TeamRuleScore scores() const noexcept { return mScores; }
    [[nodiscard]] SearchRoundSnapshot const& round() const noexcept { return mRound; }
    [[nodiscard]] std::optional<ModeRuleResult> const& outcome() const noexcept { return mOutcome; }
    [[nodiscard]] float progress(uint64_t currentTick) const noexcept;

private:
    struct RoundMember {
        TeamId team;
        bool   eligible = true;
        bool   aliveThisTick = false;
    };

    void openRound(uint64_t currentTick, std::span<ModeParticipant const> participants);
    void finishRound(TeamId winner, ModeEndReason reason);
    void finishMatchOnTime();
    [[nodiscard]] bool isUncontested(std::size_t site, TeamId team, std::span<ModeParticipant const> participants) const;

    SearchAndDestroySettings mSettings;
    SearchRoundSnapshot      mRound;
    TeamRuleScore            mScores;
    std::optional<ModeRuleResult> mOutcome;
    std::map<std::string, RoundMember, std::less<>> mRoster;
    uint64_t                 mMatchStartTick = 0;
    uint64_t                 mLastTick = 0;
    uint64_t                 mPhaseStartTick = 0;
    uint64_t                 mInteractionStartTick = 0;
    std::size_t              mInteractionSite = 0;
};

struct FreeForAllSettings {
    int      targetScore        = 50;
    uint64_t matchDurationTicks = 12'000;
};

class FreeForAllRules {
public:
    void start(FreeForAllSettings settings, uint64_t currentTick);
    void tick(uint64_t currentTick);
    // Room calls this for credited kills. Empty UUIDs, self-kills and kills at/after the deadline are ignored.
    void onKill(std::string_view killer, std::string_view victim, uint64_t currentTick);

    [[nodiscard]] int score(std::string_view playerUuid) const noexcept;
    [[nodiscard]] int leaderScore() const noexcept { return mLeaderScore; }
    [[nodiscard]] std::optional<ModeRuleResult> const& outcome() const noexcept { return mOutcome; }
    [[nodiscard]] uint64_t remainingTicks(uint64_t currentTick) const noexcept;
    [[nodiscard]] float progress(uint64_t currentTick) const noexcept;

private:
    FreeForAllSettings                          mSettings;
    std::map<std::string, int, std::less<>>     mScores;
    std::optional<ModeRuleResult>               mOutcome;
    std::optional<uint64_t>                     mStartTick;
    uint64_t                                    mLastTick = 0;
    int                                         mLeaderScore = 0;
};

} // namespace gamemod_tacz
