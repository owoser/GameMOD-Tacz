#include "integration/TaczRuntimePolicy.h"

#include <limits>

namespace gamemod_tacz {

std::string_view TaczRuntimePolicy::Decision::message() const noexcept {
    if (allowed()) return {};
    return "等待 TaCZ 官方接口";
}

TaczRuntimePolicy::TaczRuntimePolicy() = default;
TaczRuntimePolicy::~TaczRuntimePolicy() = default;

TaczRuntimePolicy& TaczRuntimePolicy::getInstance() {
    static TaczRuntimePolicy instance;
    return instance;
}

TaczRuntimePolicy::Generation TaczRuntimePolicy::beginLifecycle() {
    std::lock_guard lock{mLifecycleMutex};
    if (mLifecycleOpen || mGeneration == std::numeric_limits<Generation>::max()) return 0;
    mLifecycleOpen = true;
    return ++mGeneration;
}

// The old private provider is retired. Server ticks never probe or install it.
void TaczRuntimePolicy::observeServerTick(Generation) {}

bool TaczRuntimePolicy::endLifecycle(Generation generation) {
    std::lock_guard lock{mLifecycleMutex};
    if (!mLifecycleOpen) return true;
    if (generation == 0 || generation != mGeneration) return false;
    mLifecycleOpen = false;
    return true;
}

TaczRuntimePolicy::Decision TaczRuntimePolicy::authorizeSandbox(Player const&) const {
    return {Denial::MissingRequestPolicy};
}

TaczRuntimePolicy::Decision TaczRuntimePolicy::authorizeSandboxContinuation(Player const& player) const {
    return authorizeSandbox(player);
}

} // namespace gamemod_tacz
