#include "mode/SpawnSelector.h"

#include <cmath>
#include <limits>

namespace gamemod_tacz {

namespace {

constexpr float kNoEnemyBaseScore = 1000.0f;
constexpr float kScoreTieEpsilon  = 1e-4f;

} // namespace

float SpawnSelector::scoreCandidate(
    size_t                       candidateIndex,
    Location const&              candidate,
    std::vector<Location> const& aliveEnemies,
    uint64_t                     currentTick,
    SpawnSelectorConfig const&   cfg,
    SpawnExposure                exposure
) const noexcept {
    bool  hasSameDimEnemy = false;
    float minDist         = std::numeric_limits<float>::infinity();

    for (Location const& enemy : aliveEnemies) {
        if (enemy.dimension != candidate.dimension) {
            continue;
        }
        hasSameDimEnemy     = true;
        float const distSq  = candidate.distanceSqTo(enemy);
        float const dist    = std::isinf(distSq) ? distSq : std::sqrt(distSq);
        if (dist < minDist) {
            minDist = dist;
        }
    }

    float score = hasSameDimEnemy ? minDist : kNoEnemyBaseScore;

    if (hasSameDimEnemy && minDist < cfg.minSafeDistance) {
        score -= cfg.tooClosePenalty;
    }
    if (hasSameDimEnemy && exposure == SpawnExposure::Exposed) {
        score -= cfg.enemyLosPenalty;
    }

    if (cfg.recentReuseWindowTicks > 0) {
        auto const it = mUsageHistory.find(candidateIndex);
        if (it != mUsageHistory.end()) {
            uint64_t const lastTick = it->second.tick;
            if (currentTick >= lastTick) {
                uint64_t const elapsed = currentTick - lastTick;
                if (elapsed < cfg.recentReuseWindowTicks) {
                    float const decay =
                        1.0f - (static_cast<float>(elapsed) / static_cast<float>(cfg.recentReuseWindowTicks));
                    score -= cfg.recentReusePenalty * decay;
                }
            } else {
                // Current tick moved backwards (e.g., manual test reset without calling reset()): apply full penalty
                score -= cfg.recentReusePenalty;
            }
        }
    }

    return score;
}

std::optional<size_t> SpawnSelector::selectBestIndex(
    std::vector<Location> const&   candidates,
    std::vector<Location> const&   aliveEnemies,
    uint64_t                       currentTick,
    SpawnSelectorConfig const&     cfg,
    std::span<SpawnExposure const> exposure
) {
    if (candidates.empty()) {
        return std::nullopt;
    }

    size_t bestIndex = 0;
    float  bestScore = -std::numeric_limits<float>::infinity();

    auto isBetterTieBreak = [this](size_t lhs, size_t rhs) noexcept -> bool {
        auto const itL = mUsageHistory.find(lhs);
        auto const itR = mUsageHistory.find(rhs);
        bool const usedL = (itL != mUsageHistory.end());
        bool const usedR = (itR != mUsageHistory.end());

        // Prefer candidates that have never been used before.
        if (usedL != usedR) {
            return !usedL;
        }
        // Among previously used candidates, prefer the least-recently-used one.
        if (usedL && usedR) {
            if (itL->second.order != itR->second.order) {
                return itL->second.order < itR->second.order;
            }
        }
        // Final deterministic fallback: lower candidate index.
        return lhs < rhs;
    };

    bool const hasExposureSamples = exposure.size() == candidates.size();
    for (size_t i = 0; i < candidates.size(); ++i) {
        auto const sample = hasExposureSamples ? exposure[i] : SpawnExposure::Unconfirmed;
        float const score = scoreCandidate(i, candidates[i], aliveEnemies, currentTick, cfg, sample);
        if (i == 0) {
            bestIndex = 0;
            bestScore = score;
            continue;
        }

        float const diff = score - bestScore;
        if (diff > kScoreTieEpsilon) {
            bestIndex = i;
            bestScore = score;
        } else if (std::fabs(diff) <= kScoreTieEpsilon && isBetterTieBreak(i, bestIndex)) {
            bestIndex = i;
            bestScore = score;
        }
    }

    ++mSelectionCounter;
    mUsageHistory[bestIndex] = UsageRecord{currentTick, mSelectionCounter};
    return bestIndex;
}

std::optional<size_t> SpawnSelector::selectBestIndex(
    std::vector<Location> const&      candidates,
    std::vector<EnemyPosition> const& aliveEnemies,
    uint64_t                          currentTick,
    SpawnSelectorConfig const&        cfg
) {
    std::vector<Location> locs;
    locs.reserve(aliveEnemies.size());
    for (EnemyPosition const& enemy : aliveEnemies) {
        locs.push_back(enemy.loc);
    }
    return selectBestIndex(candidates, locs, currentTick, cfg);
}

std::optional<uint64_t> SpawnSelector::getLastUsedTick(size_t candidateIndex) const noexcept {
    auto const it = mUsageHistory.find(candidateIndex);
    if (it == mUsageHistory.end()) {
        return std::nullopt;
    }
    return it->second.tick;
}

void SpawnSelector::reset() noexcept {
    mUsageHistory.clear();
    mSelectionCounter = 0;
}

} // namespace gamemod_tacz
