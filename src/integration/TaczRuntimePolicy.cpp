#include "integration/TaczRuntimePolicy.h"

#include "../../compat/tacz/RefitPolicyAbi.h"
#include "armory/GunsmithSandbox.h"
#include "integration/TaczCombatPolicy.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"
#include "storage/PlayerSnapshotStore.h"

#include "ll/api/Versions.h"
#include "ll/api/mod/ModManagerRegistry.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/utils/SystemUtils.h"
#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <bit>
#include <filesystem>
#include <limits>
#include <type_traits>
#include <utility>

namespace gamemod_tacz {
namespace {

using ll::network::makePacketRuntimeId;
using ll::network::Packet;
using Denial = TaczRuntimePolicy::Denial;
using Generation = TaczRuntimePolicy::Generation;

constexpr auto kServerConfigId = makePacketRuntimeId("tacz::net::ServerConfigSyncPacket", 2);
constexpr auto kShooterDataId   = makePacketRuntimeId("tacz::net::SyncedShooterDataPacket", 5);
constexpr auto kRefitResultId   = makePacketRuntimeId("tacz::net::RefitResultPacket", 4);
static_assert(TACZ_REFIT_PROTOCOL == 4);
static_assert(sizeof(void*) == 8 && sizeof(TaczRefitPolicyV1) == 32);

// Set only when this host's public ServerLevelTickEvent runs. Comparing a
// generation here and with the atomic callback gate avoids a lifecycle lock or
// registry lookup while the provider holds its dispatch/transaction lock.
thread_local Generation tickGeneration = 0;

bool isPinnedLoader(ll::data::Version const& version) {
    // Diagnostic probe only. This does not qualify a provider/host/client build
    // combination for native admission.
    return version.major == 26 && version.minor == 60 && !version.preRelease && !version.build
        && (version.patch == 10 || version.patch == 12 || version.patch == 13);
}

struct ReleaseModule {
    void operator()(std::remove_pointer_t<HMODULE>* module) const noexcept { ::FreeLibrary(module); }
};
using ModuleRef = std::unique_ptr<std::remove_pointer_t<HMODULE>, ReleaseModule>;

bool imageAddress(HMODULE module, void const* ptr, std::size_t size, bool executable) noexcept {
    MEMORY_BASIC_INFORMATION region{};
    if (!ptr || !::VirtualQuery(ptr, &region, sizeof(region)) || region.AllocationBase != module
        || region.Type != MEM_IMAGE || region.State != MEM_COMMIT || (region.Protect & PAGE_GUARD)) {
        return false;
    }
    auto const address = reinterpret_cast<std::uintptr_t>(ptr);
    auto const base = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
    if (address < base || address - base >= region.RegionSize || size > region.RegionSize - (address - base)) {
        return false;
    }
    switch (region.Protect & 0xffu) {
    case PAGE_EXECUTE: return executable;
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY: return true;
    case PAGE_READONLY:
    case PAGE_READWRITE:
    case PAGE_WRITECOPY: return !executable;
    default: return false;
    }
}

template <typename Function>
bool imageFunction(HMODULE module, Function function) noexcept {
    return imageAddress(module, std::bit_cast<void const*>(function), 1, true);
}

bool hasStrayTemporaryItems(Player const& player) {
    auto const& inv = player.getInventory();
    for (int slot = 0; slot < inv.getContainerSize(); ++slot) {
        if (GunsmithSandbox::isTemporaryItem(inv.getItem(slot))) return true;
    }
    using SharedTypes::Legacy::ArmorSlot;
    for (auto slot : {ArmorSlot::Head, ArmorSlot::Torso, ArmorSlot::Legs, ArmorSlot::Feet}) {
        if (GunsmithSandbox::isTemporaryItem(player.getArmor(slot))) return true;
    }
    return GunsmithSandbox::isTemporaryItem(player.getOffhandSlot());
}

} // namespace

struct TaczRuntimePolicy::ProviderBinding {
    // Retain the exact loader object until after the independent module reference
    // is released. Shared ownership of NativeMod alone cannot stop explicit DLL
    // unload by NativeModManager.
    std::shared_ptr<ll::mod::Mod> mod;
    ModuleRef module;
    TaczRefitPolicyV1 api;
    TaczRefitReadyV1 ready;

    [[nodiscard]] static std::shared_ptr<ProviderBinding> discover(Denial& status) {
        status = Denial::UnsupportedLoader;
        if (ll::isClient() || !isPinnedLoader(ll::getLoaderVersion())) return {};

        status = Denial::MissingTacz;
        auto& registry = ll::mod::ModManagerRegistry::getInstance();
        auto mod = registry.getMod("tacz");
        if (!mod) return {};

        status = Denial::UnsupportedTacz;
        auto const& manifest = mod->getManifest();
        if (manifest.name != "tacz" || manifest.type != "native" || manifest.entry != "tacz.dll"
            || !manifest.version || !manifest.version->isIdenticalTo(ll::data::Version{"1.2.0-beta.1"})
            || (manifest.platform && *manifest.platform != "server")) {
            return {};
        }
        auto const path = ll::sys_utils::normalizePath(mod->getModDir()) / L"tacz.dll";
        if (!path.is_absolute()) return {};

        // Exact registered path, existing module only, balanced Win32 reference.
        // NativeMod::getHandle() does not acquire an OS reference and retaining
        // only a filename/base address would race loader unload/replacement.
        HMODULE rawModule = nullptr;
        if (!::GetModuleHandleExW(0, path.c_str(), &rawModule)) return {};
        ModuleRef module{rawModule};
        if (ll::mod::NativeMod::getByHandle(rawModule).get() != mod.get()
            || registry.getMod("tacz").get() != mod.get()) {
            return {};
        }

        status = Denial::MissingRequestPolicy;
        auto const rawQuery = ::GetProcAddress(rawModule, TACZ_REFIT_POLICY_EXPORT);
        if (!rawQuery) return {};
        status = Denial::UnsupportedTacz;
        if (!imageFunction(rawModule, rawQuery)) return {};
        auto const query = std::bit_cast<TaczRefitGetPolicyV1>(rawQuery);
        auto const* table = query();
        if (!imageAddress(rawModule, table, sizeof(TaczRefitPolicyV1), false)
            || reinterpret_cast<std::uintptr_t>(table) % alignof(TaczRefitPolicyV1) != 0
            || table->size != sizeof(TaczRefitPolicyV1) || table->abi != TACZ_REFIT_POLICY_ABI
            || table->refitProtocol != TACZ_REFIT_PROTOCOL || table->reserved != 0
            || !imageFunction(rawModule, table->install) || !imageFunction(rawModule, table->clear)) {
            return {};
        }

        // The exact table is refit-only. Never register using that table or
        // packet negotiation alone: require the matching non-refit source-guard
        // capability from the same image, then prove its live lease per player.
        status = Denial::MissingNativeGuards;
        auto const rawReady = ::GetProcAddress(rawModule, TACZ_REFIT_READY_EXPORT);
        if (!imageFunction(rawModule, rawReady)) return {};
        auto const ready = std::bit_cast<TaczRefitReadyV1>(rawReady);
        return std::make_shared<ProviderBinding>(ProviderBinding{std::move(mod), std::move(module), *table, ready});
    }
};

std::string_view TaczRuntimePolicy::Decision::message() const noexcept {
    switch (mDenial) {
    case Denial::None: return {};
    case Denial::Inactive: return "TaCZ 安全策略未启动。";
    case Denial::OutsideServerThread: return "TaCZ 安全策略尚未就绪，或调用不在服务器主线程。";
    case Denial::UnsupportedLoader: return "当前 LeviLamina 版本未经 TaCZ 安全策略审核。";
    case Denial::MissingTacz: return "未找到 TaCZ 原生服务端。";
    case Denial::UnsupportedTacz: return "当前 TaCZ 版本或模块未经安全策略审核。";
    case Denial::ClientProtocolNotAdvertised: return "客户端未声明所需的 TaCZ 原生协议。";
    case Denial::MissingRequestPolicy: return "当前 TaCZ 未提供兼容的原生改装请求策略。";
    case Denial::MissingNativeGuards: return "当前 TaCZ 尚未验证完整原生防护；GameMOD 原生武器功能保持禁用。";
    case Denial::UnsafeNativeState: return "TaCZ 会话或容器状态未就绪；关闭界面后重试，必要时重新登录。";
    case Denial::ProbeFailed: return "无法验证 TaCZ 运行状态；原生武器功能已禁用。";
    }
    return "无法验证 TaCZ 安全策略。";
}

TaczRuntimePolicy::TaczRuntimePolicy() = default;
TaczRuntimePolicy::~TaczRuntimePolicy() = default;

TaczRuntimePolicy& TaczRuntimePolicy::getInstance() {
    static TaczRuntimePolicy instance;
    return instance;
}

TaczRuntimePolicy::Generation TaczRuntimePolicy::beginLifecycle() {
    std::lock_guard lock{mLifecycleMutex};
    // Never overwrite an outstanding clear/registration or wrap a stale token.
    if (mLifecycleOpen || mGeneration == std::numeric_limits<Generation>::max()) return 0;
    mLifecycleOpen = true;
    mActive = true;
    mServerThread = {};
    mProbeCountdown = 0;
    mStatus = Denial::MissingRequestPolicy;
    return ++mGeneration;
}

void TaczRuntimePolicy::observeServerTick(Generation generation) {
    {
        std::lock_guard lock{mLifecycleMutex};
        if (!mActive || generation == 0 || generation != mGeneration) return;
        auto const current = std::this_thread::get_id();
        if (mServerThread == std::thread::id{}) {
            mServerThread = current;
        } else if (mServerThread != current || tickGeneration != generation) {
            // Never migrate a callback to a different thread. Still require a
            // later exact endLifecycle to retire any existing provider owner.
            mCallbackGeneration.store(0, std::memory_order_release);
            mActive = false;
            return;
        }
        tickGeneration = generation;
        if (mProvider || mProbeInFlight) return;
        if (mProbeCountdown) {
            --mProbeCountdown;
            return;
        }
        mProbeCountdown = 19;
        mProbeInFlight = true;
    }

    // No registry/provider calls while holding the lifecycle mutex. Disable
    // may be entered with the loader registry lock already held.
    Denial status = Denial::ProbeFailed;
    std::shared_ptr<ProviderBinding> binding;
    bool installed = false;
    try {
        binding = ProviderBinding::discover(status);
        if (binding) {
            status = Denial::MissingRequestPolicy;
            // Provider must also have observed its own tick and returns 0
            // without registering when unavailable or already owned.
            installed = binding->api.install(this, generation, &decideRefit) == 1;
        }
    } catch (...) {
        status = Denial::ProbeFailed;
    }

    if (!installed) binding.reset();
    std::lock_guard lock{mLifecycleMutex};
    mStatus = status;
    mProbeInFlight = false;
    if (installed) {
        // Retain even if concurrently revoked: endLifecycle must prove clear.
        mProvider = std::move(binding);
        if (mActive) mCallbackGeneration.store(generation, std::memory_order_release);
    }
}

bool TaczRuntimePolicy::endLifecycle(Generation generation) {
    std::shared_ptr<ProviderBinding> binding;
    {
        std::lock_guard lock{mLifecycleMutex};
        if (!mLifecycleOpen) return true;
        if (generation == 0 || generation != mGeneration) return false;
        mCallbackGeneration.store(0, std::memory_order_release);
        mActive = false;
        if (mProbeInFlight || mReadinessInFlight || mRetiring) return false;
        mRetiring = true;
        binding = mProvider;
    }

    // Never clear inside a provider callback or while holding a host lock.
    // Exact success means the callback AND the associated transaction drained.
    bool const cleared = !binding || binding->api.clear(this, generation) == 1;
    {
        std::lock_guard lock{mLifecycleMutex};
        if (!cleared) {
            mRetiring = false;
            return false;
        }
        mProvider.reset(); // local binding keeps any FreeLibrary outside this lock
    }
    binding.reset();

    std::lock_guard lock{mLifecycleMutex};
    mRetiring = false;
    mLifecycleOpen = false;
    mServerThread = {};
    return true;
}

std::uint32_t __cdecl TaczRuntimePolicy::decideRefit(
    void* owner, Generation generation, TaczRefitRequestV1 const* request
) noexcept {
    auto const& host = getInstance();
    auto const current = [&]() noexcept {
        return owner == &host && generation != 0 && generation == tickGeneration
            && host.mCallbackGeneration.load(std::memory_order_acquire) == generation;
    };
    if (!current() || !request || request->size != sizeof(*request) || request->sequence == 0
        || request->kind > TACZ_REFIT_VIRTUAL_INSTALL || !request->player || request->gunSlot < 0
        || request->gunSlot >= 9) {
        return TACZ_REFIT_DENY;
    }

    try {
        // Borrowed only for this call. Exact provider owns authentication of LL
        // connection/sub-client/actor/replay and dispatches from its tick queue.
        auto const& player = *static_cast<Player const*>(request->player);
        if (request->gunSlot != player.getSelectedItemSlot()) return TACZ_REFIT_DENY;
        auto const uuid = player.getUuid().asString();
        auto const& sandbox = GunsmithSandbox::getInstance();
        bool const hasSession = std::ranges::any_of(request->session, [](char byte) { return byte != '\0'; });
        if (SetupSessionManager::getInstance().isInSetup(uuid)) return TACZ_REFIT_DENY;
        if (sandbox.isInSandbox(uuid)) {
            if (hasSession && sandbox.allowsNativeRefit(player, *request) && current()) {
                return TACZ_REFIT_ALLOW_MANAGED_PHYSICAL;
            }
            return TACZ_REFIT_DENY;
        }
        if (hasSession || RoomManager::getInstance().findPlayerRoom(uuid) || hasStrayTemporaryItems(player)
            || PlayerSnapshotStore::getInstance().hasActiveSnapshot(uuid)) {
            return TACZ_REFIT_DENY;
        }
        // A location in the public lobby by itself does not make an unrelated
        // player a managed session. Native ordinary validation still applies.
        return current() ? TACZ_REFIT_DELEGATE_ORDINARY : TACZ_REFIT_DENY;
    } catch (...) {
        return TACZ_REFIT_DENY;
    }
}

TaczRuntimePolicy::Decision TaczRuntimePolicy::authorizeSandbox(Player const& player) const {
    return authorize(player, true);
}

TaczRuntimePolicy::Decision TaczRuntimePolicy::authorizeSandboxContinuation(Player const& player) const {
    return authorize(player, false);
}

TaczRuntimePolicy::Decision TaczRuntimePolicy::authorize(Player const& player, bool requireIdleInventory) const {
    Generation generation;
    std::shared_ptr<ProviderBinding> binding;
    {
        std::lock_guard lock{mLifecycleMutex};
        if (!mActive) return {Denial::Inactive};
        if (mServerThread != std::this_thread::get_id() || tickGeneration != mGeneration) {
            return {Denial::OutsideServerThread};
        }
        if (mStatus != Denial::MissingNativeGuards && !mProvider) return {mStatus};
        generation = mGeneration;
    }

    try {
        if (!Packet::canSendTo(kServerConfigId, player) || !Packet::canSendTo(kShooterDataId, player)
            || !Packet::canSendTo(kRefitResultId, player)) {
            return {Denial::ClientProtocolNotAdvertised};
        }
    } catch (...) {
        return {Denial::ProbeFailed};
    }

    // Combat admission is owned by its independent policy; a refit lease is
    // never evidence of it. Sandbox needs both leases and a current safe peer.
    auto const& combat = TaczCombatPolicy::getInstance();
    {
        std::lock_guard lock{mLifecycleMutex};
        if (!mActive || generation != mGeneration) return {Denial::Inactive};
        if (!mProvider || !combat.hasProvider()) return {Denial::MissingNativeGuards};
        if (!requireIdleInventory) {
            // Only admission/save and the provider's commit need a settled
            // container. On tick, revalidate the leases and negotiated protocol.
            return {mCallbackGeneration.load(std::memory_order_acquire) == generation
                ? Denial::None : Denial::Inactive};
        }
        if (mReadinessInFlight) return {Denial::ProbeFailed};
        binding = mProvider;
        mReadinessInFlight = true;
    }

    // This may take the provider's dispatch lock. Never hold the host mutex,
    // reenter it from a provider callback, or release the binding in flight.
    bool const ready = binding->ready(this, generation, &player) == 1;
    binding.reset(); // lifecycle still owns the module until readiness returns
    std::lock_guard lock{mLifecycleMutex};
    mReadinessInFlight = false;
    if (!mActive || generation != mGeneration) return {Denial::Inactive};
    if (!combat.hasProvider()) return {Denial::MissingNativeGuards};
    return {ready ? Denial::None : Denial::UnsafeNativeState};
}

} // namespace gamemod_tacz
