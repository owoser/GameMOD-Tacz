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
    [[nodiscard]] hologramlib::IContainerMenu*     containerMenus() const noexcept;
    [[nodiscard]] hologramlib::IContainerPreview*  containerPreview() const noexcept;
    [[nodiscard]] hologramlib::IPlayerSensing*     playerSensing() const noexcept;
    [[nodiscard]] hologramlib::ISidebar*           sidebar() const noexcept;
    [[nodiscard]] hologramlib::IBossBar*           bossBars() const noexcept;
    [[nodiscard]] hologramlib::IHud*               hud() const noexcept;
    [[nodiscard]] hologramlib::IHologramText*      holograms() const noexcept;
    [[nodiscard]] hologramlib::IShapeDrawer*       shapes() const noexcept;
    [[nodiscard]] hologramlib::IShapeDrawerExt*    shapeExt() const noexcept;
    [[nodiscard]] hologramlib::IFormControl*       formControl() const noexcept;
    [[nodiscard]] hologramlib::IPlayerVisibility*  playerVisibility() const noexcept;
    [[nodiscard]] hologramlib::IActorEffect*       actorEffects() const noexcept;
    [[nodiscard]] hologramlib::IPlayerRespawn*     playerRespawn() const noexcept;
    [[nodiscard]] hologramlib::IActorEffectFilter* actorEffectFilter() const noexcept;

    // Convenience safe helpers (no-op returning false / -1 when unavailable)
    bool closeForm(std::string const& playerName);
    bool setSidebar(std::string const& playerName, std::string const& title, std::vector<std::string> const& lines);
    bool removeSidebar(std::string const& playerName);

    std::int64_t upsertBossBar(
        std::string const&          playerName,
        std::string const&          title,
        float                       healthPercent,
        hologramlib::BossBarColor   color,
        hologramlib::BossBarOverlay overlay = hologramlib::BossBarOverlay::Progress
    );
    void removePlayerBossBars(std::string const& playerName);

    bool setPlayerHidden(std::string const& playerName, bool hidden);
    bool restorePlayerVisibility(std::string const& playerName);

    bool playDeathEffect(std::int64_t entityRuntimeId);
    bool playHurtEffect(std::int64_t entityRuntimeId);
    bool respawnPlayerAt(std::string const& playerName, float x, float y, float z, int state = 2);

    // Removes tracked menus, sidebar, bossbars, visibility overrides, open form, and resets HUD for one player.
    void cleanupPlayer(std::string const& playerName);

    // Resource tracking hooks for callers using raw domain interfaces so shutdown() leaves zero leaks.
    void trackMenu(std::int64_t menuId, std::string const& playerName = {});
    void untrackMenu(std::int64_t menuId);
    bool closeTrackedMenu(std::int64_t menuId);
    void closeTrackedMenusForPlayer(std::string const& playerName);

    void trackClickListener(std::uint64_t token);
    void untrackClickListener(std::uint64_t token);
    bool removeTrackedClickListener(std::uint64_t token);

    void trackSidebar(std::string const& playerName);
    void untrackSidebar(std::string const& playerName);

    void trackBossBar(std::int64_t bossBarId, std::string const& playerName = {});
    void untrackBossBar(std::int64_t bossBarId);

    void trackShape(std::int64_t shapeId);
    void untrackShape(std::int64_t shapeId);
    bool destroyTrackedShape(std::int64_t shapeId);

    void trackHologram(std::int64_t hologramId);
    void untrackHologram(std::int64_t hologramId);
    bool destroyTrackedHologram(std::int64_t hologramId);

    void trackHudPlayer(std::string const& playerName);
    void untrackHudPlayer(std::string const& playerName);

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
    std::unordered_map<std::int64_t, std::string>    mTrackedMenus;
    std::unordered_set<std::uint64_t>                mTrackedClickListeners;
    std::unordered_set<std::string>                  mTrackedSidebars;
    std::unordered_map<std::string, std::int64_t>    mManagedBossBars;
    std::unordered_map<std::int64_t, std::string>    mTrackedExtraBossBars;
    std::unordered_set<std::int64_t>                 mTrackedShapes;
    std::unordered_set<std::int64_t>                 mTrackedHolograms;
    std::unordered_set<std::string>                  mHiddenPlayers;
    std::unordered_set<std::string>                  mTrackedHudPlayers;
};

} // namespace gamemod_tacz
