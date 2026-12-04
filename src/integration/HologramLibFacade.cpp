#include "integration/HologramLibFacade.h"

#include "hologramlib/AbiCompat.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <bit>
#include <cstdio>
#include <exception>
#include <utility>

namespace gamemod_tacz {

namespace {

constexpr wchar_t const* kHologramLibDllName = L"HologramLib.dll";
constexpr char const*    kGetInstanceSymbol  = "?getInstance@IHologramLib@hologramlib@@SAAEAV12@XZ";

// Verified against HologramLib v26.60.8 (platform/levilamina/src/HologramLibImpl.cpp):
//   extern "C" __declspec(dllexport) std::uint32_t __cdecl hologramlib_abiStamp()
//   HOLOGLIB_API IHologramLib& IHologramLib::getInstance()
using AbiStampFn    = std::uint32_t(__cdecl*)();
using GetInstanceFn = hologramlib::IHologramLib&(__cdecl*)();

template <typename FnPtr>
FnPtr resolveProc(HMODULE module, char const* symbol) noexcept {
    FARPROC const raw = ::GetProcAddress(module, symbol);
    if (raw == nullptr) {
        return nullptr;
    }
    return std::bit_cast<FnPtr>(raw);
}

std::string formatHexVersion(std::uint32_t version) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "0x%06X", static_cast<unsigned int>(version));
    return std::string(buf);
}

float normalizeHealthPercent(float healthPercent) noexcept {
    if (!(healthPercent >= 0.0f)) {
        return 0.0f;
    }
    if (healthPercent > 1.0f) {
        return 1.0f;
    }
    return healthPercent;
}

template <typename Fn>
auto safeGetDomain(hologramlib::IHologramLib* lib, Fn&& getter) noexcept -> decltype(&getter(*lib)) {
    if (lib == nullptr) {
        return nullptr;
    }
    try {
        return &getter(*lib);
    } catch (...) {
        return nullptr;
    }
}

} // namespace

HologramLibFacade& HologramLibFacade::getInstance() {
    static HologramLibFacade instance;
    return instance;
}

bool HologramLibFacade::initialize(std::string& outStatus) {
    return initialize(HOLOGLIB_API_VERSION, outStatus);
}

bool HologramLibFacade::initialize(std::uint32_t minApiVersion, std::string& outStatus) {
    std::lock_guard lock(mMutex);

    // Reference hologramlib_consumerAbiStamp so clang-cl/link always preserves the dllexport data symbol.
    [[maybe_unused]] std::uint32_t const consumerStamp = ::hologramlib_consumerAbiStamp;

    auto fail = [&](std::string reason) -> bool {
        mAvailable.store(false, std::memory_order_release);
        mLib.store(nullptr, std::memory_order_release);
        mRuntimeVersion.store(0, std::memory_order_release);
        mAbiStamp.store(0, std::memory_order_release);
        mStatusSummary = std::move(reason);
        outStatus      = mStatusSummary;
        return false;
    };

    HMODULE const module = ::GetModuleHandleW(kHologramLibDllName);
    if (module == nullptr) {
        return fail("HologramLib.dll is not loaded in this process");
    }

    bool          hasStampExport = false;
    std::uint32_t runtimeStamp   = 0;
    if (auto const abiStampFn = resolveProc<AbiStampFn>(module, HOLOGLIB_ABI_STAMP_SYMBOL); abiStampFn != nullptr) {
        hasStampExport = true;
        try {
            runtimeStamp = abiStampFn();
        } catch (std::exception const& ex) {
            return fail(std::string("Exception calling hologramlib_abiStamp(): ") + ex.what());
        } catch (...) {
            return fail("Unknown exception calling hologramlib_abiStamp()");
        }

        if (runtimeStamp != HOLOGLIB_ABI_STAMP) {
            return fail(
                "HologramLib ABI stamp mismatch: runtime=" + std::to_string(runtimeStamp)
                + ", expected=" + std::to_string(HOLOGLIB_ABI_STAMP)
            );
        }
    }

    auto const getInstanceFn = resolveProc<GetInstanceFn>(module, kGetInstanceSymbol);
    if (getInstanceFn == nullptr) {
        return fail(std::string("Missing required export from HologramLib.dll: ") + kGetInstanceSymbol);
    }

    hologramlib::IHologramLib* lib = nullptr;
    try {
        lib = &getInstanceFn();
    } catch (std::exception const& ex) {
        return fail(std::string("Exception calling IHologramLib::getInstance(): ") + ex.what());
    } catch (...) {
        return fail("Unknown exception calling IHologramLib::getInstance()");
    }

    if (lib == nullptr) {
        return fail("IHologramLib::getInstance() returned null");
    }

    std::uint32_t runtimeVer = 0;
    try {
        runtimeVer = lib->version();
    } catch (std::exception const& ex) {
        return fail(std::string("Exception calling IHologramLib::version(): ") + ex.what());
    } catch (...) {
        return fail("Unknown exception calling IHologramLib::version()");
    }

    if (!hologramlib::abiCompatible(runtimeVer)) {
        return fail(
            "HologramLib API version incompatible: runtime=" + formatHexVersion(runtimeVer)
            + ", compiled=" + formatHexVersion(HOLOGLIB_API_VERSION)
        );
    }

    if (runtimeVer < minApiVersion) {
        return fail(
            "HologramLib API version below required minimum: runtime=" + formatHexVersion(runtimeVer)
            + ", required=" + formatHexVersion(minApiVersion)
        );
    }

    mLib.store(lib, std::memory_order_release);
    mRuntimeVersion.store(runtimeVer, std::memory_order_release);
    mAbiStamp.store(runtimeStamp, std::memory_order_release);
    mAvailable.store(true, std::memory_order_release);

    std::string summary = "HologramLib ready (version=" + formatHexVersion(runtimeVer)
                        + ", compiled=" + formatHexVersion(HOLOGLIB_API_VERSION)
                        + ", minRequired=" + formatHexVersion(minApiVersion)
                        + ", abiStamp="
                        + (hasStampExport ? std::to_string(runtimeStamp) : std::string("not-exported"))
                        + ", consumerStamp=" + std::to_string(consumerStamp) + ")";
    mStatusSummary = std::move(summary);
    outStatus      = mStatusSummary;
    return true;
}

void HologramLibFacade::shutdown() {
    hologramlib::IHologramLib* lib = nullptr;

    std::vector<std::uint64_t> clickListeners;
    std::vector<std::int64_t>  menus;
    std::vector<std::string>   sidebars;
    std::vector<std::int64_t>  bossBarIds;
    std::vector<std::int64_t>  shapesToDestroy;
    std::vector<std::int64_t>  hologramsToDestroy;
    std::vector<std::string>   hiddenPlayers;
    std::vector<std::string>   hudPlayers;

    {
        std::lock_guard lock(mMutex);

        lib = mLib.exchange(nullptr, std::memory_order_acq_rel);
        mAvailable.store(false, std::memory_order_release);
        mRuntimeVersion.store(0, std::memory_order_release);
        mAbiStamp.store(0, std::memory_order_release);
        mStatusSummary = "HologramLib shut down";

        clickListeners.assign(mTrackedClickListeners.begin(), mTrackedClickListeners.end());
        mTrackedClickListeners.clear();

        menus.reserve(mTrackedMenus.size());
        for (auto const& [menuId, playerName] : mTrackedMenus) {
            (void)playerName;
            menus.push_back(menuId);
        }
        mTrackedMenus.clear();

        sidebars.assign(mTrackedSidebars.begin(), mTrackedSidebars.end());
        mTrackedSidebars.clear();

        bossBarIds.reserve(mManagedBossBars.size() + mTrackedExtraBossBars.size());
        for (auto const& [playerName, barId] : mManagedBossBars) {
            (void)playerName;
            bossBarIds.push_back(barId);
        }
        mManagedBossBars.clear();
        for (auto const& [barId, playerName] : mTrackedExtraBossBars) {
            (void)playerName;
            bossBarIds.push_back(barId);
        }
        mTrackedExtraBossBars.clear();

        shapesToDestroy.assign(mTrackedShapes.begin(), mTrackedShapes.end());
        mTrackedShapes.clear();

        hologramsToDestroy.assign(mTrackedHolograms.begin(), mTrackedHolograms.end());
        mTrackedHolograms.clear();

        hiddenPlayers.assign(mHiddenPlayers.begin(), mHiddenPlayers.end());
        mHiddenPlayers.clear();

        hudPlayers.assign(mTrackedHudPlayers.begin(), mTrackedHudPlayers.end());
        mTrackedHudPlayers.clear();
    }

    if (lib == nullptr) {
        return;
    }

    // 1. Remove tracked click listeners before closing menus to avoid teardown callbacks.
    if (auto* menuApi = safeGetDomain(lib, [](hologramlib::IHologramLib& l) -> auto& { return l.containerMenus(); })) {
        for (std::uint64_t const token : clickListeners) {
            try {
                (void)menuApi->removeClickListener(token);
            } catch (...) {
            }
        }
        for (std::int64_t const menuId : menus) {
            try {
                (void)menuApi->close(menuId);
            } catch (...) {
            }
        }
    }

    // 2. Remove tracked sidebars.
    if (auto* sidebarApi = hologramlib::abi::sidebar(*lib)) {
        for (std::string const& playerName : sidebars) {
            try {
                (void)sidebarApi->remove(playerName);
            } catch (...) {
            }
        }
    }

    // 3. Remove tracked bossbars individually so AnchorPool slots are properly released.
    if (auto* bossBarApi = hologramlib::abi::bossBars(*lib)) {
        for (std::int64_t const barId : bossBarIds) {
            try {
                (void)bossBarApi->remove(barId);
            } catch (...) {
            }
        }
    }

    // 4. Destroy tracked debug shapes.
    if (auto* shapeApi = safeGetDomain(lib, [](hologramlib::IHologramLib& l) -> auto& { return l.shapes(); })) {
        for (std::int64_t const shapeId : shapesToDestroy) {
            try {
                (void)shapeApi->destroy(shapeId);
            } catch (...) {
            }
        }
    }

    // 5. Destroy tracked floating holograms.
    if (auto* holoApi = safeGetDomain(lib, [](hologramlib::IHologramLib& l) -> auto& { return l.holograms(); })) {
        for (std::int64_t const holoId : hologramsToDestroy) {
            try {
                (void)holoApi->destroy(holoId);
            } catch (...) {
            }
        }
    }

    // 6. Restore tracked visibility states.
    if (auto* visApi = hologramlib::abi::playerVisibility(*lib)) {
        for (std::string const& playerName : hiddenPlayers) {
            try {
                (void)visApi->restore(playerName);
            } catch (...) {
            }
        }
    }

    // 7. Reset HUD for players whose HUD was modified.
    if (auto* hudApi = hologramlib::abi::hud(*lib)) {
        for (std::string const& playerName : hudPlayers) {
            try {
                (void)hudApi->resetAll(playerName);
            } catch (...) {
            }
        }
    }
}

bool HologramLibFacade::isAvailable() const noexcept {
    return mAvailable.load(std::memory_order_acquire) && mLib.load(std::memory_order_acquire) != nullptr;
}

std::uint32_t HologramLibFacade::runtimeVersion() const noexcept {
    return mRuntimeVersion.load(std::memory_order_acquire);
}

std::string HologramLibFacade::statusSummary() const {
    std::lock_guard lock(mMutex);
    return mStatusSummary;
}

hologramlib::IHologramLib* HologramLibFacade::activeLib() const noexcept {
    if (!mAvailable.load(std::memory_order_acquire)) {
        return nullptr;
    }
    return mLib.load(std::memory_order_acquire);
}

hologramlib::IContainerMenu* HologramLibFacade::containerMenus() const noexcept {
    return safeGetDomain(activeLib(), [](hologramlib::IHologramLib& l) -> auto& { return l.containerMenus(); });
}

hologramlib::IContainerPreview* HologramLibFacade::containerPreview() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::containerPreview(*lib) : nullptr;
}

hologramlib::IPlayerSensing* HologramLibFacade::playerSensing() const noexcept {
    return safeGetDomain(activeLib(), [](hologramlib::IHologramLib& l) -> auto& { return l.playerSensing(); });
}

hologramlib::ISidebar* HologramLibFacade::sidebar() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::sidebar(*lib) : nullptr;
}

hologramlib::IBossBar* HologramLibFacade::bossBars() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::bossBars(*lib) : nullptr;
}

hologramlib::IHud* HologramLibFacade::hud() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::hud(*lib) : nullptr;
}

hologramlib::IHologramText* HologramLibFacade::holograms() const noexcept {
    return safeGetDomain(activeLib(), [](hologramlib::IHologramLib& l) -> auto& { return l.holograms(); });
}

hologramlib::IShapeDrawer* HologramLibFacade::shapes() const noexcept {
    return safeGetDomain(activeLib(), [](hologramlib::IHologramLib& l) -> auto& { return l.shapes(); });
}

hologramlib::IShapeDrawerExt* HologramLibFacade::shapeExt() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::shapeExt(*lib) : nullptr;
}

hologramlib::IFormControl* HologramLibFacade::formControl() const noexcept {
    return safeGetDomain(activeLib(), [](hologramlib::IHologramLib& l) -> auto& { return l.formControl(); });
}

hologramlib::IPlayerVisibility* HologramLibFacade::playerVisibility() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::playerVisibility(*lib) : nullptr;
}

hologramlib::IActorEffect* HologramLibFacade::actorEffects() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::actorEffects(*lib) : nullptr;
}

hologramlib::IPlayerRespawn* HologramLibFacade::playerRespawn() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::playerRespawn(*lib) : nullptr;
}

hologramlib::IActorEffectFilter* HologramLibFacade::actorEffectFilter() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::actorEffectFilter(*lib) : nullptr;
}

bool HologramLibFacade::closeForm(std::string const& playerName) {
    if (playerName.empty()) {
        return false;
    }
    auto* fc = formControl();
    if (fc == nullptr) {
        return false;
    }
    try {
        return fc->closeForm(playerName);
    } catch (...) {
        return false;
    }
}

bool HologramLibFacade::setSidebar(
    std::string const&              playerName,
    std::string const&              title,
    std::vector<std::string> const& lines
) {
    if (playerName.empty()) {
        return false;
    }
    auto* sb = sidebar();
    if (sb == nullptr) {
        return false;
    }
    try {
        bool const ok = sb->set(playerName, title, lines);
        if (ok) {
            std::lock_guard lock(mMutex);
            mTrackedSidebars.insert(playerName);
        }
        return ok;
    } catch (...) {
        return false;
    }
}

bool HologramLibFacade::removeSidebar(std::string const& playerName) {
    if (playerName.empty()) {
        return false;
    }
    {
        std::lock_guard lock(mMutex);
        mTrackedSidebars.erase(playerName);
    }
    auto* sb = sidebar();
    if (sb == nullptr) {
        return false;
    }
    try {
        return sb->remove(playerName);
    } catch (...) {
        return false;
    }
}

std::int64_t HologramLibFacade::upsertBossBar(
    std::string const&          playerName,
    std::string const&          title,
    float                       healthPercent,
    hologramlib::BossBarColor   color,
    hologramlib::BossBarOverlay overlay
) {
    if (playerName.empty()) {
        return -1;
    }
    auto* bars = bossBars();
    if (bars == nullptr) {
        return -1;
    }

    float const clampedHealth = normalizeHealthPercent(healthPercent);

    bool         hasExisting = false;
    std::int64_t existingId  = -1;
    {
        std::lock_guard lock(mMutex);
        if (auto const it = mManagedBossBars.find(playerName); it != mManagedBossBars.end()) {
            hasExisting = true;
            existingId  = it->second;
        }
    }

    try {
        if (hasExisting) {
            bool const okTitle  = bars->setTitle(existingId, title);
            bool const okHealth = bars->setHealth(existingId, clampedHealth);
            bool const okStyle  = bars->setStyle(existingId, color, overlay);
            if (okTitle && okHealth && okStyle) {
                return existingId;
            }
            // Stale or evicted bar ID: clean up before recreating.
            (void)bars->remove(existingId);
            {
                std::lock_guard lock(mMutex);
                if (auto const it = mManagedBossBars.find(playerName);
                    it != mManagedBossBars.end() && it->second == existingId) {
                    mManagedBossBars.erase(it);
                }
            }
        }

        std::int64_t const newId = bars->add(playerName, title, clampedHealth, color, overlay);
        if (newId < 0) {
            return -1;
        }

        std::int64_t supersededId = -1;
        {
            std::lock_guard lock(mMutex);
            auto [it, inserted] = mManagedBossBars.emplace(playerName, newId);
            if (!inserted && it->second != newId) {
                supersededId = it->second;
                it->second   = newId;
            }
        }
        if (supersededId >= 0) {
            (void)bars->remove(supersededId);
        }
        return newId;
    } catch (...) {
        return -1;
    }
}

void HologramLibFacade::removePlayerBossBars(std::string const& playerName) {
    if (playerName.empty()) {
        return;
    }

    std::vector<std::int64_t> idsToRemove;
    {
        std::lock_guard lock(mMutex);
        if (auto const it = mManagedBossBars.find(playerName); it != mManagedBossBars.end()) {
            idsToRemove.push_back(it->second);
            mManagedBossBars.erase(it);
        }
        for (auto it = mTrackedExtraBossBars.begin(); it != mTrackedExtraBossBars.end();) {
            if (it->second == playerName) {
                idsToRemove.push_back(it->first);
                it = mTrackedExtraBossBars.erase(it);
            } else {
                ++it;
            }
        }
    }

    auto* bars = bossBars();
    if (bars == nullptr) {
        return;
    }

    // Remove tracked IDs individually first so HologramLib releases AnchorPool slots cleanly.
    for (std::int64_t const barId : idsToRemove) {
        try {
            (void)bars->remove(barId);
        } catch (...) {
        }
    }

    try {
        if (bars->count(playerName) > 0) {
            bars->removeAll(playerName);
        }
    } catch (...) {
    }
}

bool HologramLibFacade::setPlayerHidden(std::string const& playerName, bool hidden) {
    if (playerName.empty()) {
        return false;
    }
    auto* vis = playerVisibility();
    if (vis == nullptr) {
        return false;
    }
    try {
        bool const ok = vis->setHidden(playerName, hidden);
        if (ok) {
            std::lock_guard lock(mMutex);
            if (hidden) {
                mHiddenPlayers.insert(playerName);
            } else {
                mHiddenPlayers.erase(playerName);
            }
        }
        return ok;
    } catch (...) {
        return false;
    }
}

bool HologramLibFacade::restorePlayerVisibility(std::string const& playerName) {
    if (playerName.empty()) {
        return false;
    }
    {
        std::lock_guard lock(mMutex);
        mHiddenPlayers.erase(playerName);
    }
    auto* vis = playerVisibility();
    if (vis == nullptr) {
        return false;
    }
    try {
        return vis->restore(playerName);
    } catch (...) {
        return false;
    }
}

bool HologramLibFacade::playDeathEffect(std::int64_t entityRuntimeId) {
    auto* fx = actorEffects();
    if (fx == nullptr) {
        return false;
    }
    try {
        return fx->playDeath(entityRuntimeId);
    } catch (...) {
        return false;
    }
}

bool HologramLibFacade::playHurtEffect(std::int64_t entityRuntimeId) {
    auto* fx = actorEffects();
    if (fx == nullptr) {
        return false;
    }
    try {
        return fx->playHurt(entityRuntimeId);
    } catch (...) {
        return false;
    }
}

bool HologramLibFacade::respawnPlayerAt(std::string const& playerName, float x, float y, float z, int state) {
    if (playerName.empty()) {
        return false;
    }
    auto* resp = playerRespawn();
    if (resp == nullptr) {
        return false;
    }
    try {
        return resp->respawnAt(playerName, x, y, z, state);
    } catch (...) {
        return false;
    }
}

void HologramLibFacade::cleanupPlayer(std::string const& playerName) {
    if (playerName.empty()) {
        return;
    }

    closeTrackedMenusForPlayer(playerName);
    (void)removeSidebar(playerName);
    removePlayerBossBars(playerName);
    (void)restorePlayerVisibility(playerName);
    (void)closeForm(playerName);

    {
        std::lock_guard lock(mMutex);
        mTrackedHudPlayers.erase(playerName);
    }
    if (auto* hudApi = hud()) {
        try {
            (void)hudApi->resetAll(playerName);
        } catch (...) {
        }
    }
}

void HologramLibFacade::trackMenu(std::int64_t menuId, std::string const& playerName) {
    if (menuId < 0) {
        return;
    }
    std::lock_guard lock(mMutex);
    mTrackedMenus[menuId] = playerName;
}

void HologramLibFacade::untrackMenu(std::int64_t menuId) {
    std::lock_guard lock(mMutex);
    mTrackedMenus.erase(menuId);
}

bool HologramLibFacade::closeTrackedMenu(std::int64_t menuId) {
    untrackMenu(menuId);
    if (menuId < 0) {
        return false;
    }
    auto* menuApi = containerMenus();
    if (menuApi == nullptr) {
        return false;
    }
    try {
        return menuApi->close(menuId);
    } catch (...) {
        return false;
    }
}

void HologramLibFacade::closeTrackedMenusForPlayer(std::string const& playerName) {
    if (playerName.empty()) {
        return;
    }

    std::vector<std::int64_t> menuIds;
    {
        std::lock_guard lock(mMutex);
        for (auto it = mTrackedMenus.begin(); it != mTrackedMenus.end();) {
            if (it->second == playerName) {
                menuIds.push_back(it->first);
                it = mTrackedMenus.erase(it);
            } else {
                ++it;
            }
        }
    }

    auto* menuApi = containerMenus();
    if (menuApi == nullptr) {
        return;
    }
    for (std::int64_t const menuId : menuIds) {
        try {
            (void)menuApi->close(menuId);
        } catch (...) {
        }
    }
}

void HologramLibFacade::trackClickListener(std::uint64_t token) {
    if (token == 0) {
        return;
    }
    std::lock_guard lock(mMutex);
    mTrackedClickListeners.insert(token);
}

void HologramLibFacade::untrackClickListener(std::uint64_t token) {
    std::lock_guard lock(mMutex);
    mTrackedClickListeners.erase(token);
}

bool HologramLibFacade::removeTrackedClickListener(std::uint64_t token) {
    untrackClickListener(token);
    if (token == 0) {
        return false;
    }
    auto* menuApi = containerMenus();
    if (menuApi == nullptr) {
        return false;
    }
    try {
        return menuApi->removeClickListener(token);
    } catch (...) {
        return false;
    }
}

void HologramLibFacade::trackSidebar(std::string const& playerName) {
    if (playerName.empty()) {
        return;
    }
    std::lock_guard lock(mMutex);
    mTrackedSidebars.insert(playerName);
}

void HologramLibFacade::untrackSidebar(std::string const& playerName) {
    std::lock_guard lock(mMutex);
    mTrackedSidebars.erase(playerName);
}

void HologramLibFacade::trackBossBar(std::int64_t bossBarId, std::string const& playerName) {
    if (bossBarId < 0) {
        return;
    }
    std::lock_guard lock(mMutex);
    mTrackedExtraBossBars[bossBarId] = playerName;
}

void HologramLibFacade::untrackBossBar(std::int64_t bossBarId) {
    std::lock_guard lock(mMutex);
    mTrackedExtraBossBars.erase(bossBarId);
}

void HologramLibFacade::trackShape(std::int64_t shapeId) {
    if (shapeId < 0) {
        return;
    }
    std::lock_guard lock(mMutex);
    mTrackedShapes.insert(shapeId);
}

void HologramLibFacade::untrackShape(std::int64_t shapeId) {
    std::lock_guard lock(mMutex);
    mTrackedShapes.erase(shapeId);
}

bool HologramLibFacade::destroyTrackedShape(std::int64_t shapeId) {
    untrackShape(shapeId);
    if (shapeId < 0) {
        return false;
    }
    auto* shapeApi = shapes();
    if (shapeApi == nullptr) {
        return false;
    }
    try {
        return shapeApi->destroy(shapeId);
    } catch (...) {
        return false;
    }
}

void HologramLibFacade::trackHologram(std::int64_t hologramId) {
    if (hologramId < 0) {
        return;
    }
    std::lock_guard lock(mMutex);
    mTrackedHolograms.insert(hologramId);
}

void HologramLibFacade::untrackHologram(std::int64_t hologramId) {
    std::lock_guard lock(mMutex);
    mTrackedHolograms.erase(hologramId);
}

bool HologramLibFacade::destroyTrackedHologram(std::int64_t hologramId) {
    untrackHologram(hologramId);
    if (hologramId < 0) {
        return false;
    }
    auto* holoApi = holograms();
    if (holoApi == nullptr) {
        return false;
    }
    try {
        return holoApi->destroy(hologramId);
    } catch (...) {
        return false;
    }
}

void HologramLibFacade::trackHudPlayer(std::string const& playerName) {
    if (playerName.empty()) {
        return;
    }
    std::lock_guard lock(mMutex);
    mTrackedHudPlayers.insert(playerName);
}

void HologramLibFacade::untrackHudPlayer(std::string const& playerName) {
    std::lock_guard lock(mMutex);
    mTrackedHudPlayers.erase(playerName);
}

} // namespace gamemod_tacz
