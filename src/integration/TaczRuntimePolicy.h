#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>

class Player;
struct TaczRefitRequestV1;

namespace gamemod_tacz {

// Admission gate for GameMOD-owned TaCZ refit. No packet registrar interposition.
class TaczRuntimePolicy final {
public:
    using Generation = std::uint64_t;

    enum class Denial {
        Inactive,
        OutsideServerThread,
        UnsupportedLoader,
        MissingTacz,
        UnsupportedTacz,
        ClientProtocolNotAdvertised,
        MissingRequestPolicy,
        MissingNativeGuards,
        UnsafeNativeState,
        ProbeFailed,
        None,
    };

    struct Decision final {
        [[nodiscard]] constexpr bool allowed() const noexcept { return mDenial == Denial::None; }
        [[nodiscard]] std::string_view message() const noexcept;

    private:
        friend class TaczRuntimePolicy;
        constexpr Decision(Denial denial) noexcept : mDenial(denial) {}
        Denial mDenial;
    };

    static TaczRuntimePolicy& getInstance();

    // Pass the nonzero token by value to the ServerLevelTickEvent listener. Zero
    // means enable must abort (an earlier generation may still need retirement).
    [[nodiscard]] Generation beginLifecycle();
    void observeServerTick(Generation generation);

    // Revoke admission first. False means the exact registration is not proven
    // quiescent: keep this DLL and the same generation alive and retry retirement.
    [[nodiscard]] bool endLifecycle(Generation generation);

    // Admission also checks idle native inventory. An active sandbox still
    // requires both policies, but its own transient UI does not revoke it.
    [[nodiscard]] Decision authorizeSandbox(Player const& player) const;
    [[nodiscard]] Decision authorizeSandboxContinuation(Player const& player) const;

private:
    struct ProviderBinding;

    TaczRuntimePolicy();
    ~TaczRuntimePolicy();

    [[nodiscard]] Decision authorize(Player const& player, bool requireIdleInventory) const;
    static std::uint32_t __cdecl decideRefit(
        void* owner, Generation generation, TaczRefitRequestV1 const* request
    ) noexcept;

    mutable std::mutex               mLifecycleMutex;
    Generation                       mGeneration = 0;
    bool                             mLifecycleOpen = false;
    bool                             mActive = false;
    std::thread::id                  mServerThread;
    unsigned int                     mProbeCountdown = 0;
    bool                             mProbeInFlight = false;
    mutable bool                     mReadinessInFlight = false;
    bool                             mRetiring = false;
    Denial                           mStatus = Denial::MissingRequestPolicy;
    std::shared_ptr<ProviderBinding> mProvider;
    std::atomic<Generation>          mCallbackGeneration{0};
};

} // namespace gamemod_tacz
