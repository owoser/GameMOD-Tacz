#pragma once

#include <cstdint>
#include <mutex>

class Actor;

namespace gamemod_tacz {

class TaczCombatPolicy final {
public:
    using Generation = std::uint64_t;

    static TaczCombatPolicy& getInstance();

    // Zero means the previous lifecycle has not retired (or tokens are exhausted).
    [[nodiscard]] Generation beginLifecycle();
    void observeServerTick(Generation generation);

    [[nodiscard]] bool endLifecycle(Generation generation) noexcept;

    // No provider or headshot provenance until official integration is verified.
    [[nodiscard]] bool hasProvider() const noexcept;
    [[nodiscard]] bool wasHeadshot(Actor const& bullet, Actor const& target) const noexcept;

private:
    TaczCombatPolicy() = default;
    ~TaczCombatPolicy();

    std::mutex mLifecycleMutex;
    Generation mGeneration = 0;
    bool mLifecycleOpen = false;
};

} // namespace gamemod_tacz
