#include "integration/HologramLibFacade.h"

#include "hologramlib/AbiCompat.h"
#include "ll/api/service/Bedrock.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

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

hologramlib::IViewOverride* getViewOverride(hologramlib::IHologramLib* lib) noexcept {
    // AbiCompat lists the introduction version but has no viewOverrides accessor.
    // The facade already requires kAbiCurrent, including the restored ABI slots.
    if (!lib || !hologramlib::abi::atLeast(*lib, hologramlib::abi::kAbiViewOverride)) return nullptr;
    return safeGetDomain(lib, [](hologramlib::IHologramLib& l) -> auto& { return l.viewOverrides(); });
}

bool clearTrackedEntity(hologramlib::IViewOverride& api, std::string const& viewer, std::int64_t targetId) noexcept {
    try {
        // The provider can already have removed the key on viewer disconnect.
        (void)api.clearEntity(viewer, targetId);
        return true;
    } catch (...) {
        return false;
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

    std::vector<std::int64_t>  shapesToDestroy;
    std::vector<std::int64_t>  hologramsToDestroy;
    std::vector<std::string>   hiddenPlayers;
    ViewOverrides             viewOverrides;

    {
        std::lock_guard lock(mMutex);

        lib = mLib.exchange(nullptr, std::memory_order_acq_rel);
        mAvailable.store(false, std::memory_order_release);
        mRuntimeVersion.store(0, std::memory_order_release);
        mAbiStamp.store(0, std::memory_order_release);
        mStatusSummary = "HologramLib shut down";

        shapesToDestroy.assign(mTrackedShapes.begin(), mTrackedShapes.end());
        mTrackedShapes.clear();

        hologramsToDestroy.assign(mTrackedHolograms.begin(), mTrackedHolograms.end());
        mTrackedHolograms.clear();

        hiddenPlayers.assign(mHiddenPlayers.begin(), mHiddenPlayers.end());
        mHiddenPlayers.clear();
        viewOverrides.swap(mTrackedViewOverrides);

    }

    if (lib == nullptr) {
        return;
    }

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

    // Clear only the entity/viewer keys registered by this plugin, including disconnected targets.
    if (auto* viewApi = getViewOverride(lib)) {
        for (auto const& [targetName, viewers] : viewOverrides) {
            for (auto const& [viewerName, targetId] : viewers) {
                (void)clearTrackedEntity(*viewApi, viewerName, targetId);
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

hologramlib::IPlayerSensing* HologramLibFacade::playerSensing() const noexcept {
    return safeGetDomain(activeLib(), [](hologramlib::IHologramLib& l) -> auto& { return l.playerSensing(); });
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

hologramlib::IPlayerVisibility* HologramLibFacade::playerVisibility() const noexcept {
    auto* lib = activeLib();
    return lib != nullptr ? hologramlib::abi::playerVisibility(*lib) : nullptr;
}

hologramlib::IViewOverride* HologramLibFacade::viewOverride() const noexcept {
    return getViewOverride(activeLib());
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

bool HologramLibFacade::hidePlayerFromViewer(std::string const& targetName, std::string const& viewerName) {
    if (targetName.empty() || viewerName.empty() || targetName == viewerName) return false;
    try {
        auto const level = ll::service::getLevel();
        if (!level) return false;
        auto const* target = level->getPlayer(targetName);
        if (!target || target->getRealName() != targetName) return false;
        auto const id = target->getOrCreateUniqueID();
        if (id == ActorUniqueID::INVALID_ID()) return false;

        std::lock_guard lock(mMutex);
        auto* api = viewOverride();
        if (!api) return false;
        auto& viewers = mTrackedViewOverrides[targetName];
        auto [it, inserted] = viewers.try_emplace(viewerName, id.rawID);
        bool const replacing = !inserted && it->second != id.rawID;
        if (replacing) {
            if (!clearTrackedEntity(*api, viewerName, it->second)) return false;
            it->second = id.rawID;
        }
        // Reassert even for a tracked key; a reconnect can drop provider state.
        // Keep the key if the provider throws after registering it so cleanup can retry.
        // Include the unchanged native identifier: v26.60.8 only sends an immediate
        // RemoveActor for hidden overrides that also touch the entity shape.
        if (api->overrideEntity(viewerName, id.rawID, hologramlib::EntityView{
                .identifier = target->getTypeName(), .hidden = true
            })) return true;
        // A normal refusal did not register this key. Don't clear a key we did not own.
        if (inserted || replacing) {
            viewers.erase(it);
            if (viewers.empty()) mTrackedViewOverrides.erase(targetName);
        }
    } catch (...) {
    }
    return false;
}

bool HologramLibFacade::showPlayerToViewer(std::string const& targetName, std::string const& viewerName) {
    if (targetName.empty() || viewerName.empty()) return false;
    std::lock_guard lock(mMutex);
    auto const target = mTrackedViewOverrides.find(targetName);
    if (target == mTrackedViewOverrides.end()) return true;
    auto const viewer = target->second.find(viewerName);
    if (viewer == target->second.end()) return true;
    auto* api = viewOverride();
    if (!api || !clearTrackedEntity(*api, viewerName, viewer->second)) return false;
    target->second.erase(viewer);
    if (target->second.empty()) mTrackedViewOverrides.erase(target);
    return true;
}

bool HologramLibFacade::hidePlayerFromList(std::string const& targetName, std::vector<std::string> const& viewers) {
    if (targetName.empty()) return false;
    bool allHidden = true;
    for (auto const& viewer : viewers) {
        if (!hidePlayerFromViewer(targetName, viewer)) allHidden = false;
    }
    return allHidden;
}

void HologramLibFacade::clearViewOverridesForPlayer(std::string const& playerName) {
    if (playerName.empty()) return;
    std::lock_guard lock(mMutex);
    auto* api = viewOverride();
    if (!api) return;
    for (auto target = mTrackedViewOverrides.begin(); target != mTrackedViewOverrides.end();) {
        auto& viewers = target->second;
        std::erase_if(viewers, [&](auto const& viewer) {
            return (target->first == playerName || viewer.first == playerName)
                && clearTrackedEntity(*api, viewer.first, viewer.second);
        });
        if (viewers.empty()) target = mTrackedViewOverrides.erase(target);
        else ++target;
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

    (void)restorePlayerVisibility(playerName);
    clearViewOverridesForPlayer(playerName);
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

} // namespace gamemod_tacz
