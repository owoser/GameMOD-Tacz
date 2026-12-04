#include "mode/ObjectiveRules.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace gamemod_tacz {
namespace {

constexpr std::array kCaptureRoles{PointRole::CaptureA, PointRole::CaptureB, PointRole::CaptureC};
constexpr std::array kBombRoles{PointRole::BombSiteA, PointRole::BombSiteB};

[[nodiscard]] constexpr bool isCombatTeam(TeamId team) noexcept {
    return team == TeamId::Red || team == TeamId::Blue;
}

[[nodiscard]] constexpr TeamId opposingTeam(TeamId team) noexcept {
    return team == TeamId::Red ? TeamId::Blue : TeamId::Red;
}

[[nodiscard]] constexpr TeamId leadingTeam(TeamRuleScore scores) noexcept {
    if (scores.red == scores.blue) return TeamId::None;
    return scores.red > scores.blue ? TeamId::Red : TeamId::Blue;
}

[[nodiscard]] constexpr uint64_t elapsedTicks(uint64_t now, uint64_t start) noexcept {
    return now >= start ? now - start : 0;
}

[[nodiscard]] constexpr uint64_t remaining(uint64_t elapsed, uint64_t duration) noexcept {
    return elapsed < duration ? duration - elapsed : 0;
}

[[nodiscard]] constexpr float ratio(uint64_t value, uint64_t limit) noexcept {
    if (value >= limit) return 1.0f;
    return static_cast<float>(static_cast<double>(value) / static_cast<double>(limit));
}

[[nodiscard]] bool validZone(std::optional<ObjectiveZone> const& zone) noexcept {
    return zone && std::isfinite(zone->radius) && zone->radius > 0.0 && std::isfinite(zone->center.x)
        && std::isfinite(zone->center.y) && std::isfinite(zone->center.z);
}

[[nodiscard]] bool within(ObjectiveZone const& zone, std::optional<Location> const& location) noexcept {
    if (!location || location->dimension != zone.center.dimension) return false;
    auto const dx = static_cast<double>(location->x) - zone.center.x;
    auto const dy = static_cast<double>(location->y) - zone.center.y;
    auto const dz = static_cast<double>(location->z) - zone.center.z;
    return std::hypot(dx, dy, dz) <= zone.radius;
}

} // namespace

void DominationRules::start(DominationSettings settings, uint64_t currentTick) {
    settings.targetScore = std::max(settings.targetScore, 1);
    settings.captureTicks = std::max<uint64_t>(settings.captureTicks, 1);
    settings.scoreIntervalTicks = std::max<uint64_t>(settings.scoreIntervalTicks, 1);
    mSettings = std::move(settings);
    mScores = {};
    mOutcome.reset();
    mStartTick = currentTick;
    mLastElapsed = 0;
    for (std::size_t i = 0; i < mObjectives.size(); ++i) {
        mObjectives[i] = {};
        mObjectives[i].role = kCaptureRoles[i];
        mObjectives[i].enabled = validZone(mSettings.zones[i]);
        mObjectives[i].requiredTicks = mSettings.captureTicks;
    }
    if (mSettings.matchDurationTicks == 0) mOutcome = ModeRuleResult{TeamId::None, {}, ModeEndReason::TimeExpired};
}

void DominationRules::tick(uint64_t currentTick, std::span<ModeParticipant const> participants) {
    if (!mStartTick || mOutcome || currentTick < *mStartTick) return;
    auto const time = std::min(elapsedTicks(currentTick, *mStartTick), mSettings.matchDurationTicks);
    if (time < mLastElapsed) return;

    // Capture events are relative to match start, avoiding overflow on arbitrary absolute game ticks.
    std::array<std::optional<uint64_t>, kCaptureRoles.size()> captures{};
    for (std::size_t i = 0; i < mObjectives.size(); ++i) {
        auto& pad = mObjectives[i];
        if (!pad.enabled) continue;
        bool red = false;
        bool blue = false;
        for (auto const& member : participants) {
            if (!member.alive || member.uuid.empty() || !within(*mSettings.zones[i], member.location)) continue;
            red |= member.team == TeamId::Red;
            blue |= member.team == TeamId::Blue;
            if (red && blue) break;
        }
        pad.contested = red && blue;
        if (pad.contested) continue;
        auto const soleTeam = red ? TeamId::Red : (blue ? TeamId::Blue : TeamId::None);
        if (soleTeam == TeamId::None || soleTeam == pad.owner) {
            pad.capturingTeam = TeamId::None;
            pad.progressTicks = 0;
            continue;
        }
        if (pad.capturingTeam != soleTeam) {
            pad.capturingTeam = soleTeam;
            pad.progressTicks = 0;
        }
        // We advance the HUD only through the actual match end below, even on an overshot tick.
        auto const captureRemaining = pad.requiredTicks - pad.progressTicks;
        if (captureRemaining <= time - mLastElapsed) captures[i] = mLastElapsed + captureRemaining;
    }

    // Between capture events the scoring rates are constant. Count pulses arithmetically instead of
    // replaying each tick, and stop exactly on the first score-winning pulse if there is one.
    auto const interval = mSettings.scoreIntervalTicks;
    auto scoredPulses = mLastElapsed / interval;
    auto awardThroughPulse = [&](uint64_t lastPulse) {
        auto const pulses = lastPulse - scoredPulses;
        if (pulses == 0) return;
        uint64_t redRate = 0;
        uint64_t blueRate = 0;
        for (auto const& pad : mObjectives) {
            redRate += pad.owner == TeamId::Red;
            blueRate += pad.owner == TeamId::Blue;
        }
        auto const pulsesToTarget = [&](int score, uint64_t rate) {
            auto const needed = static_cast<uint64_t>(mSettings.targetScore - score);
            return rate == 0 ? std::numeric_limits<uint64_t>::max() : (needed + rate - 1) / rate;
        };
        auto const needed = std::min(pulsesToTarget(mScores.red, redRate), pulsesToTarget(mScores.blue, blueRate));
        auto const awarded = std::min(pulses, needed);
        if (redRate != 0) {
            mScores.red = static_cast<int>(std::min<uint64_t>(
                static_cast<uint64_t>(mScores.red) + awarded * redRate, std::numeric_limits<int>::max()
            ));
        }
        if (blueRate != 0) {
            mScores.blue = static_cast<int>(std::min<uint64_t>(
                static_cast<uint64_t>(mScores.blue) + awarded * blueRate, std::numeric_limits<int>::max()
            ));
        }
        scoredPulses += awarded;
        if (std::max(mScores.red, mScores.blue) >= mSettings.targetScore) {
            mOutcome = ModeRuleResult{leadingTeam(mScores), {}, ModeEndReason::TargetScore};
        }
    };

    for (;;) {
        std::optional<uint64_t> nextCapture;
        for (auto const capturedAt : captures) {
            if (capturedAt && (!nextCapture || *capturedAt < *nextCapture)) nextCapture = capturedAt;
        }
        if (!nextCapture) break;
        awardThroughPulse((*nextCapture - 1) / interval);
        if (mOutcome) break;
        for (std::size_t i = 0; i < captures.size(); ++i) {
            if (captures[i] != nextCapture) continue;
            auto& pad = mObjectives[i];
            pad.owner = pad.capturingTeam;
            pad.capturingTeam = TeamId::None;
            pad.progressTicks = 0;
            captures[i].reset();
        }
    }
    if (!mOutcome) awardThroughPulse(time / interval);

    auto const actualTime = mOutcome ? scoredPulses * interval : time;
    for (auto& pad : mObjectives) {
        if (!pad.contested && pad.capturingTeam != TeamId::None) pad.progressTicks += actualTime - mLastElapsed;
    }
    mLastElapsed = actualTime;
    if (!mOutcome && time == mSettings.matchDurationTicks) {
        mOutcome = ModeRuleResult{leadingTeam(mScores), {}, ModeEndReason::TimeExpired};
    }
}

uint64_t DominationRules::remainingTicks(uint64_t currentTick) const noexcept {
    if (!mStartTick || mOutcome) return 0;
    return remaining(std::max(mLastElapsed, elapsedTicks(currentTick, *mStartTick)), mSettings.matchDurationTicks);
}

float DominationRules::progress(uint64_t currentTick) const noexcept {
    if (!mStartTick) return 0.0f;
    if (mOutcome) return 1.0f;
    return std::max(
        ratio(mSettings.matchDurationTicks - remainingTicks(currentTick), mSettings.matchDurationTicks),
        ratio(static_cast<uint64_t>(std::max(mScores.red, mScores.blue)), static_cast<uint64_t>(mSettings.targetScore))
    );
}

void SearchAndDestroyRules::start(
    SearchAndDestroySettings settings,
    uint64_t currentTick,
    std::span<ModeParticipant const> participants
) {
    settings.targetRoundWins = std::max(settings.targetRoundWins, 1);
    for (auto& site : settings.sites) {
        if (!validZone(site)) site.reset();
    }
    mSettings = std::move(settings);
    mRound = {};
    mScores = {};
    mOutcome.reset();
    mMatchStartTick = currentTick;
    openRound(currentTick, participants);
}

void SearchAndDestroyRules::openRound(uint64_t currentTick, std::span<ModeParticipant const> participants) {
    auto const nextNumber = mRound.number + 1;
    mRound = {};
    mRound.number = nextNumber;
    mRound.phase = SearchRoundPhase::Playing;
    mRound.attackers = nextNumber % 2 == 1 ? TeamId::Red : TeamId::Blue;
    mRound.defenders = opposingTeam(mRound.attackers);
    mRound.remainingTicks = mSettings.roundDurationTicks;
    mLastTick = currentTick;
    mPhaseStartTick = currentTick;
    mInteractionStartTick = 0;
    mInteractionSite = 0;
    mRoster.clear();
    for (auto const& member : participants) {
        if (!member.uuid.empty() && isCombatTeam(member.team)) {
            mRoster.try_emplace(std::string(member.uuid), RoundMember{member.team});
        }
    }
    if (mSettings.matchDurationTicks && elapsedTicks(currentTick, mMatchStartTick) >= *mSettings.matchDurationTicks) {
        finishMatchOnTime();
    } else if (mSettings.roundDurationTicks == 0) {
        finishRound(mRound.defenders, ModeEndReason::RoundTimeout);
    }
}

bool SearchAndDestroyRules::beginNextRound(uint64_t currentTick, std::span<ModeParticipant const> participants) {
    if (mRound.phase != SearchRoundPhase::RoundEnded || mOutcome || currentTick < mLastTick) return false;
    // The overall deadline can pass during an adapter-controlled intermission.
    tick(currentTick, participants);
    if (mOutcome) return false;
    openRound(currentTick, participants);
    return true;
}

bool SearchAndDestroyRules::canParticipate(std::string_view playerUuid) const noexcept {
    if (mOutcome || (mRound.phase != SearchRoundPhase::Playing && mRound.phase != SearchRoundPhase::BombPlanted)) {
        return false;
    }
    auto const it = mRoster.find(playerUuid);
    return it != mRoster.end() && it->second.eligible;
}

bool SearchAndDestroyRules::isUncontested(
    std::size_t site,
    TeamId team,
    std::span<ModeParticipant const> participants
) const {
    return std::none_of(participants.begin(), participants.end(), [&](ModeParticipant const& member) {
        return member.alive && member.team == opposingTeam(team) && canParticipate(member.uuid)
            && within(*mSettings.sites[site], member.location);
    });
}

void SearchAndDestroyRules::finishRound(TeamId winner, ModeEndReason reason) {
    mRound.phase = SearchRoundPhase::RoundEnded;
    mRound.remainingTicks = 0;
    mRound.interaction.reset();
    mRound.winner = winner;
    mRound.reason = reason;
    if (winner == TeamId::Red) ++mScores.red;
    else if (winner == TeamId::Blue) ++mScores.blue;
    if (std::max(mScores.red, mScores.blue) >= mSettings.targetRoundWins) {
        mOutcome = ModeRuleResult{winner, {}, ModeEndReason::RoundWinTarget};
    }
}

void SearchAndDestroyRules::finishMatchOnTime() {
    if (mRound.phase != SearchRoundPhase::RoundEnded) finishRound(TeamId::None, ModeEndReason::TimeExpired);
    mOutcome = ModeRuleResult{leadingTeam(mScores), {}, ModeEndReason::TimeExpired};
}

void SearchAndDestroyRules::tick(uint64_t currentTick, std::span<ModeParticipant const> participants) {
    if (mRound.phase == SearchRoundPhase::NotStarted || mOutcome || currentTick < mLastTick) return;
    mLastTick = currentTick;
    bool matchExpired = false;
    uint64_t stopAt = currentTick;
    if (mSettings.matchDurationTicks) {
        matchExpired = elapsedTicks(currentTick, mMatchStartTick) >= *mSettings.matchDurationTicks;
        if (matchExpired) stopAt = mMatchStartTick + *mSettings.matchDurationTicks;
    }
    if (mRound.phase == SearchRoundPhase::RoundEnded) {
        if (matchExpired) finishMatchOnTime();
        return;
    }

    // Room is authoritative for the world snapshot, but an observed death, departure or team
    // change removes that player for the rest of this round, even if the UUID reappears alive.
    for (auto& member : mRoster) member.second.aliveThisTick = false;
    for (auto const& participant : participants) {
        if (!participant.alive) continue;
        auto const it = mRoster.find(participant.uuid);
        if (it != mRoster.end() && it->second.team == participant.team) it->second.aliveThisTick = true;
    }
    bool redAlive = false;
    bool blueAlive = false;
    for (auto& member : mRoster) {
        auto& entry = member.second;
        entry.eligible = entry.eligible && entry.aliveThisTick;
        if (!entry.eligible) continue;
        redAlive |= entry.team == TeamId::Red;
        blueAlive |= entry.team == TeamId::Blue;
    }

    if (mRound.interaction) {
        auto const actor = std::find_if(participants.begin(), participants.end(), [&](ModeParticipant const& member) {
            return member.uuid == mRound.interaction->playerUuid;
        });
        if (actor == participants.end() || !canParticipate(actor->uuid)
            || !within(*mSettings.sites[mInteractionSite], actor->location)
            || !isUncontested(mInteractionSite, actor->team, participants)) {
            mRound.interaction.reset();
        }
    }

    auto const phaseDuration = mRound.phase == SearchRoundPhase::Playing ? mSettings.roundDurationTicks
                                                                         : mSettings.bombDurationTicks;
    if (mRound.interaction) {
        auto& interaction = *mRound.interaction;
        auto const held = elapsedTicks(stopAt, mInteractionStartTick);
        auto const phaseAtInteraction = elapsedTicks(mInteractionStartTick, mPhaseStartTick);
        auto const phaseLeftAtInteraction = remaining(phaseAtInteraction, phaseDuration);
        // Expiration wins equal-tick races. If an update overshoots completion, arm from
        // the actual completion tick, not the update tick, to preserve the bomb deadline.
        if (interaction.requiredTicks <= held && interaction.requiredTicks < phaseLeftAtInteraction
            && (!matchExpired || interaction.requiredTicks < held)) {
            if (interaction.kind == BombInteractionKind::Defuse) {
                finishRound(mRound.defenders, ModeEndReason::BombDefused);
            } else {
                mPhaseStartTick = mInteractionStartTick + interaction.requiredTicks;
                mRound.phase = SearchRoundPhase::BombPlanted;
                mRound.plantedSite = interaction.site;
                mRound.interaction.reset();
            }
        } else {
            interaction.progressTicks = std::min(held, interaction.requiredTicks);
        }
    }

    if (mRound.phase == SearchRoundPhase::Playing || mRound.phase == SearchRoundPhase::BombPlanted) {
        bool const planted = mRound.phase == SearchRoundPhase::BombPlanted;
        auto const duration = planted ? mSettings.bombDurationTicks : mSettings.roundDurationTicks;
        auto const phaseElapsed = elapsedTicks(stopAt, mPhaseStartTick);
        mRound.remainingTicks = remaining(phaseElapsed, duration);
        // The overall deadline wins a tie against a phase deadline as well as an interaction.
        if (phaseElapsed >= duration && (!matchExpired || phaseElapsed > duration)) {
            finishRound(
                planted ? mRound.attackers : mRound.defenders,
                planted ? ModeEndReason::BombDetonated : ModeEndReason::RoundTimeout
            );
        }
    }
    if (mOutcome) return;
    if (matchExpired) {
        finishMatchOnTime();
        return;
    }

    if (mRound.phase == SearchRoundPhase::Playing && (!redAlive || !blueAlive)) {
        auto const winner = redAlive == blueAlive ? TeamId::None : (redAlive ? TeamId::Red : TeamId::Blue);
        finishRound(winner, ModeEndReason::Elimination);
    } else if (mRound.phase == SearchRoundPhase::BombPlanted) {
        // After a plant, living defenders can defuse even after every attacker dies.
        bool const defendersAlive = mRound.defenders == TeamId::Red ? redAlive : blueAlive;
        if (!defendersAlive) finishRound(mRound.attackers, ModeEndReason::Elimination);
    }
}

bool SearchAndDestroyRules::interact(
    std::string_view playerUuid,
    uint64_t currentTick,
    std::span<ModeParticipant const> participants
) {
    if (currentTick < mLastTick) return false;
    tick(currentTick, participants);
    if (mRound.interaction || !canParticipate(playerUuid)) return false;
    auto const actor = std::find_if(participants.begin(), participants.end(), [&](ModeParticipant const& member) {
        return member.uuid == playerUuid;
    });
    if (actor == participants.end() || !actor->alive) return false;
    bool const planting = mRound.phase == SearchRoundPhase::Playing;
    if (actor->team != (planting ? mRound.attackers : mRound.defenders)) return false;
    for (std::size_t i = 0; i < mSettings.sites.size(); ++i) {
        auto const& site = mSettings.sites[i];
        if (!site || (!planting && mRound.plantedSite != kBombRoles[i]) || !within(*site, actor->location)
            || !isUncontested(i, actor->team, participants)) {
            continue;
        }
        mInteractionStartTick = currentTick;
        mInteractionSite = i;
        mRound.interaction = BombInteractionSnapshot{
            planting ? BombInteractionKind::Plant : BombInteractionKind::Defuse,
            std::string(playerUuid),
            kBombRoles[i],
            0,
            planting ? mSettings.plantTicks : mSettings.defuseTicks,
            actor->team,
        };
        if (mRound.interaction->requiredTicks == 0) tick(currentTick, participants);
        return true;
    }
    return false;
}

float SearchAndDestroyRules::progress(uint64_t currentTick) const noexcept {
    if (mRound.phase == SearchRoundPhase::NotStarted) return 0.0f;
    if (mOutcome) return 1.0f;
    auto const roundProgress = ratio(
        static_cast<uint64_t>(std::max(mScores.red, mScores.blue)), static_cast<uint64_t>(mSettings.targetRoundWins)
    );
    if (!mSettings.matchDurationTicks) return roundProgress;
    return std::max(roundProgress, ratio(elapsedTicks(std::max(currentTick, mLastTick), mMatchStartTick), *mSettings.matchDurationTicks));
}

void FreeForAllRules::start(FreeForAllSettings settings, uint64_t currentTick) {
    settings.targetScore = std::max(settings.targetScore, 1);
    mSettings = settings;
    mScores.clear();
    mOutcome.reset();
    mStartTick = currentTick;
    mLastTick = currentTick;
    mLeaderScore = 0;
    tick(currentTick);
}

void FreeForAllRules::tick(uint64_t currentTick) {
    if (!mStartTick || mOutcome || currentTick < mLastTick) return;
    mLastTick = currentTick;
    if (elapsedTicks(currentTick, *mStartTick) < mSettings.matchDurationTicks) return;
    std::string winner;
    for (auto const& [uuid, score] : mScores) {
        if (score != mLeaderScore) continue;
        if (!winner.empty()) {
            winner.clear();
            break;
        }
        winner = uuid;
    }
    mOutcome = ModeRuleResult{TeamId::None, std::move(winner), ModeEndReason::TimeExpired};
}

void FreeForAllRules::onKill(std::string_view killer, std::string_view victim, uint64_t currentTick) {
    if (!mStartTick || currentTick < mLastTick) return;
    tick(currentTick);
    if (mOutcome || killer.empty() || victim.empty() || killer == victim) return;
    int const score = ++mScores[std::string(killer)];
    mLeaderScore = std::max(mLeaderScore, score);
    if (score >= mSettings.targetScore) {
        mOutcome = ModeRuleResult{TeamId::None, std::string(killer), ModeEndReason::TargetScore};
    }
}

int FreeForAllRules::score(std::string_view playerUuid) const noexcept {
    auto const it = mScores.find(playerUuid);
    return it != mScores.end() ? it->second : 0;
}

uint64_t FreeForAllRules::remainingTicks(uint64_t currentTick) const noexcept {
    if (!mStartTick || mOutcome) return 0;
    return remaining(elapsedTicks(std::max(currentTick, mLastTick), *mStartTick), mSettings.matchDurationTicks);
}

float FreeForAllRules::progress(uint64_t currentTick) const noexcept {
    if (!mStartTick) return 0.0f;
    if (mOutcome) return 1.0f;
    return std::max(
        ratio(mSettings.matchDurationTicks - remainingTicks(currentTick), mSettings.matchDurationTicks),
        ratio(static_cast<uint64_t>(mLeaderScore), static_cast<uint64_t>(mSettings.targetScore))
    );
}

} // namespace gamemod_tacz
