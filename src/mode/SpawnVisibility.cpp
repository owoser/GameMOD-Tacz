#include "mode/SpawnVisibility.h"

#include "mc/deps/core/math/Vec3.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/ShapeType.h"

#include <exception>

namespace gamemod_tacz {
namespace {

// Configured spawn coordinates are the teleport position at the player's feet.
constexpr float kStandingEyeHeight = 1.62f;
constexpr float kChestHeight       = 1.20f;
// Bound native ray work on the server thread. Beyond this range, distance still scores normally.
constexpr float kMaxSightDistance = 128.0f;

bool canSeeSpawnSample(Player const& enemy, Vec3 const& eye, Vec3 const& target) {
    float const dx = target.x - eye.x;
    float const dy = target.y - eye.y;
    float const dz = target.z - eye.z;
    // Non-finite coordinates also fail this guard and never reach the native ray test.
    if (!(dx * dx + dy * dy + dz * dz <= kMaxSightDistance * kMaxSightDistance)) {
        return false;
    }

    try {
        // Ask Bedrock for a block-occluded sightline, not a look-direction or angle heuristic.
        return enemy.canSee(target, ShapeType::Collision);
    } catch (std::exception const&) {
        // If visibility cannot be queried, let distance and reuse score the candidate.
        return false;
    }
}

} // namespace

std::vector<SpawnExposure> sampleSpawnExposure(
    std::span<Location const>      candidates,
    std::span<Player const* const> aliveEnemies
) {
    if (candidates.size() < 2 || aliveEnemies.empty()) {
        return {}; // The scorer cannot change a single-candidate outcome.
    }

    std::vector<SpawnExposure> exposure(candidates.size(), SpawnExposure::Unconfirmed);
    for (Player const* enemy : aliveEnemies) {
        if (!enemy || !enemy->hasDimension()) {
            continue;
        }

        int const  dimension = static_cast<int>(enemy->getDimensionId());
        Vec3 const eye       = enemy->getEyePos();
        for (size_t i = 0; i < candidates.size(); ++i) {
            auto const& candidate = candidates[i];
            if (candidate.dimension != dimension || exposure[i] == SpawnExposure::Exposed) {
                continue;
            }

            // Either sightline is enough: low cover may block the chest but leave the head visible.
            if (canSeeSpawnSample(*enemy, eye, Vec3{candidate.x, candidate.y + kStandingEyeHeight, candidate.z})
                || canSeeSpawnSample(*enemy, eye, Vec3{candidate.x, candidate.y + kChestHeight, candidate.z})) {
                exposure[i] = SpawnExposure::Exposed;
            }
        }
    }
    return exposure;
}

} // namespace gamemod_tacz
