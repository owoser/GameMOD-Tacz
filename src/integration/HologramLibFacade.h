#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "hologramlib/HologramLib.h"

namespace gamemod_tacz {

// Dynamic ABI-gated facade over HologramLib.dll.
// - Resolves IHologramLib dynamically at runtime (no static HologramLib.lib link).
// - Enforces ABI stamp and minimum API version before exposing any domain interface.
// - Routes tail domains through hologramlib::abi::* compatibility accessors.
// - Never invokes removed/reserved vtable slots (reservedSlot27 / reservedSlot32).
// - Tracks plugin-owned handles so shutdown() and cleanupPlayer() tear down cleanly
//   without clobbering resources owned by other plugins.
class HologramLibFacade {
public:
    static HologramLibFacade& getInstance();

    HologramLibFacade(HologramLibFacade const&)            = delete;
    HologramLibFacade& operator=(HologramLibFacade const&) = delete;
    HologramLibFacade(HologramLibFacade&&)                 = delete;
    HologramLibFacade& operator=(HologramLibFacade&&)      = delete;

    // Lifecycle & diagnostics
    bool initialize(std::uint32_t minApiVersion, std::string& outStatus);
    bool initialize(std::string& outStatus);
    void shutdown();

    [[nodiscard]] bool          isAvailable() const noexcept;
    [[nodiscard]] std::uint32_t runtimeVersion() const noexcept;
    [[nodiscard]] std::string   statusSummary() const;

    // Safe raw interface accessors (nullptr when unavailable or ABI is too old)
    [[nodiscard]] hologramlib::IPlayerSensing*     playerSensing() const noexcept;
    [[nodiscard]] hologramlib::IHologramText*      holograms() const noexcept;
    [[nodiscard]] hologramlib::IShapeDrawer*       shapes() const noexcept;
    [[nodiscard]] hologramlib::IShapeDrawerExt*    shapeExt() const noexcept;
    [[nodiscard]] hologramlib::IPlayerVisibility*  playerVisibility() const noexcept;
    [[nodiscard]] hologramlib::IViewOverride*      viewOverride() const noexcept;
    [[nodiscard]] hologramlib::IActorEffect*       actorEffects() const noexcept;
    [[nodiscard]] hologramlib::IPlayerRespawn*     playerRespawn() const noexcept;
    [[nodiscard]] hologramlib::IActorEffectFilter* actorEffectFilter() const noexcept;

    // Convenience safe helpers (no-op returning false / -1 when unavailable)
    bool setPlayerHidden(std::string const& playerName, bool hidden);
    bool restorePlayerVisibility(std::string const& playerName);

    // Server-thread only. These track native (viewer name, target ActorUniqueID) keys;
    // use these helpers rather than registering view overrides via the raw accessor.
    bool hidePlayerFromViewer(std::string const& targetName, std::string const& viewerName);
    bool showPlayerToViewer(std::string const& targetName, std::string const& viewerName);
    bool hidePlayerFromList(std::string const& targetName, std::vector<std::string> const& viewers);
    void clearViewOverridesForPlayer(std::string const& playerName);

    bool playDeathEffect(std::int64_t entityRuntimeId);
    bool playHurtEffect(std::int64_t entityRuntimeId);
    bool respawnPlayerAt(std::string const& playerName, float x, float y, float z, int state = 2);

    // Restores visibility and clears directional overrides for one player.
    void cleanupPlayer(std::string const& playerName);

    // Resource tracking hooks for callers using raw domain interfaces so shutdown() leaves zero leaks.
    void trackShape(std::int64_t shapeId);
    void untrackShape(std::int64_t shapeId);
    bool destroyTrackedShape(std::int64_t shapeId);

    void trackHologram(std::int64_t hologramId);
    void untrackHologram(std::int64_t hologramId);
    bool destroyTrackedHologram(std::int64_t hologramId);


private:
    HologramLibFacade()  = default;
    ~HologramLibFacade() = default;

    [[nodiscard]] hologramlib::IHologramLib* activeLib() const noexcept;

    std::atomic<hologramlib::IHologramLib*> mLib{nullptr};
    std::atomic<bool>                       mAvailable{false};
    std::atomic<std::uint32_t>              mRuntimeVersion{0};
    std::atomic<std::uint32_t>              mAbiStamp{0};

    mutable std::mutex                               mMutex;
    std::string                                      mStatusSummary{"HologramLib not initialized"};
    std::unordered_set<std::int64_t>                 mTrackedShapes;
    std::unordered_set<std::int64_t>                 mTrackedHolograms;
    std::unordered_set<std::string>                  mHiddenPlayers;
    // target name -> viewer name -> target unique entity ID (usable after disconnect).
    using ViewOverrides = std::unordered_map<std::string, std::unordered_map<std::string, std::int64_t>>;
    ViewOverrides                                    mTrackedViewOverrides;
};

} // namespace gamemod_tacz
