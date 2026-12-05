#include "integration/TaczCombatPolicy.h"

#include <limits>

namespace gamemod_tacz {

TaczCombatPolicy::~TaczCombatPolicy() = default;

TaczCombatPolicy& TaczCombatPolicy::getInstance() {
    static TaczCombatPolicy instance;
    return instance;
}

TaczCombatPolicy::Generation TaczCombatPolicy::beginLifecycle() {
    std::lock_guard lock{mLifecycleMutex};
    if (mLifecycleOpen || mGeneration == std::numeric_limits<Generation>::max()) return 0;
    mLifecycleOpen = true;
    return ++mGeneration;
}

// The old private provider is retired. Server ticks never probe or install it.
void TaczCombatPolicy::observeServerTick(Generation) {}

bool TaczCombatPolicy::endLifecycle(Generation generation) noexcept {
    std::lock_guard lock{mLifecycleMutex};
    if (mLifecycleOpen && generation != 0 && generation == mGeneration) mLifecycleOpen = false;
    return true;
}

// Keep shot provenance on the stock hooks and never infer a headshot.
bool TaczCombatPolicy::hasProvider() const noexcept { return false; }

bool TaczCombatPolicy::wasHeadshot(Actor const&, Actor const&) const noexcept { return false; }

} // namespace gamemod_tacz
