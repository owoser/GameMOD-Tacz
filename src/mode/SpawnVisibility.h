#pragma once

#include "mode/SpawnSelector.h"

class Player;

namespace gamemod_tacz {

// Server-thread only. Pass current, online opponents; sample and score the same
// candidate list without caching the result across respawns.
[[nodiscard]] std::vector<SpawnExposure> sampleSpawnExposure(
    std::span<Location const>      candidates,
    std::span<Player const* const> aliveEnemies
);

} // namespace gamemod_tacz
