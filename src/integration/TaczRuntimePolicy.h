#pragma once

#include <cstdint>
#include <mutex>
#include <string_view>

class Player;

namespace gamemod_tacz {

// Admission gate for GameMOD-owned TaCZ refit. No packet registrar interposition.
class TaczRuntimePolicy final {
public:
    using Generation = std::uint64_t;

    enum class Denial { MissingRequestPolicy, None };

    struct Decision final {
        [[nodiscard]] constexpr bool allowed() const noexcept { return mDenial == Denial::None; }
        [[nodiscard]] std::string_view message() const noexcept;

    private:
        friend class TaczRuntimePolicy;
        constexpr Decision(Denial denial) noexcept : mDenial(denial) {}
        Denial mDenial;
    };

    static TaczRuntimePolicy& getInstance();

    [[nodiscard]] Generation beginLifecycle();
    void observeServerTick(Generation generation);
    [[nodiscard]] bool endLifecycle(Generation generation);

    // Both paths deny until an official TaCZ authorization contract is available.
    [[nodiscard]] Decision authorizeSandbox(Player const& player) const;
    [[nodiscard]] Decision authorizeSandboxContinuation(Player const& player) const;

private:
    TaczRuntimePolicy();
    ~TaczRuntimePolicy();

    std::mutex mLifecycleMutex;
    Generation mGeneration = 0;
    bool       mLifecycleOpen = false;
};

} // namespace gamemod_tacz
