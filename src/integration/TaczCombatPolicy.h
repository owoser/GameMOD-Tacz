#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

class Actor;

namespace gamemod_tacz {
namespace combat_abi {
enum class Decision : std::uint32_t;
struct Request;
} // namespace combat_abi

class TaczCombatPolicy final {
public:
    using Generation = std::uint64_t;

    static TaczCombatPolicy& getInstance();

    // Zero means the previous lifecycle has not retired (or tokens are exhausted).
    [[nodiscard]] Generation beginLifecycle();
    void observeServerTick(Generation generation);

    // False requires the caller to keep the host DLL and token alive and retry.
    [[nodiscard]] bool endLifecycle(Generation generation) noexcept;

    // Both probes fail closed off the server thread observed for this generation.
    [[nodiscard]] bool hasProvider() const noexcept;
    [[nodiscard]] bool wasHeadshot(Actor const& bullet, Actor const& target) const noexcept;

private:
    struct ProviderBinding;

    TaczCombatPolicy() = default;
    ~TaczCombatPolicy();

    [[nodiscard]] Generation activeOnTickThread() const noexcept;
    static combat_abi::Decision __cdecl authorize(void* owner, combat_abi::Request const* request) noexcept;

    mutable std::mutex mLifecycleMutex;
    Generation mGeneration = 0;
    bool mLifecycleOpen = false;
    bool mActive = false;
    bool mProbeInFlight = false;
    bool mRetiring = false;
    mutable bool mDamageQueryInFlight = false;
    unsigned int mProbeTicksRemaining = 0;
    std::thread::id mServerThread;
    std::shared_ptr<ProviderBinding const> mProvider;
    std::atomic<Generation> mActiveProviderGeneration{0};
};

} // namespace gamemod_tacz
