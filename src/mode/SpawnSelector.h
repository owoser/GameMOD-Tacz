#pragma once

#include "core/Types.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace gamemod_tacz {

struct EnemyPosition {
    Location loc;
};

// Blocked and unavailable sightlines both leave distance/reuse scoring unchanged.
enum class SpawnExposure { Unconfirmed, Exposed };

struct SpawnSelectorConfig {
    uint64_t recentReuseWindowTicks = 100;
    float    recentReusePenalty     = 12.0f;
    float    minSafeDistance        = 8.0f;
    float    tooClosePenalty        = 25.0f;
    float    enemyLosPenalty        = 20.0f; // Applied once when any enemy can see a candidate.
};

class SpawnSelector {
public:
    // An optional exposure sample per candidate, in candidate order. An empty or
    // size-mismatched sample leaves distance, proximity and reuse scoring unchanged.
    [[nodiscard]] std::optional<size_t> selectBestIndex(
        std::vector<Location> const&   candidates,
        std::vector<Location> const&   aliveEnemies,
        uint64_t                       currentTick,
        SpawnSelectorConfig const&     cfg = {},
        std::span<SpawnExposure const> exposure = {}
    );

    [[nodiscard]] std::optional<size_t> selectBestIndex(
        std::vector<Location> const&      candidates,
        std::vector<EnemyPosition> const& aliveEnemies,
        uint64_t                          currentTick,
        SpawnSelectorConfig const&        cfg = {}
    );

    [[nodiscard]] float scoreCandidate(
        size_t                       candidateIndex,
        Location const&              candidate,
        std::vector<Location> const& aliveEnemies,
        uint64_t                     currentTick,
        SpawnSelectorConfig const&   cfg = {},
        SpawnExposure                exposure = SpawnExposure::Unconfirmed
    ) const noexcept;

    [[nodiscard]] std::optional<uint64_t> getLastUsedTick(size_t candidateIndex) const noexcept;

    void reset() noexcept;

private:
    struct UsageRecord {
        uint64_t tick  = 0;
        uint64_t order = 0;
    };

    std::unordered_map<size_t, UsageRecord> mUsageHistory;
    uint64_t                                mSelectionCounter = 0;
};

} // namespace gamemod_tacz
