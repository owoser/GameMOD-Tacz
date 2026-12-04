#include "integration/TaczCombatPolicy.h"

#include "../../compat/tacz/CombatPolicyAbi.h"
#include "combat/CombatEngine.h"
#include "core/Logger.h"

#include "ll/api/Versions.h"
#include "ll/api/mod/ModManagerRegistry.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/utils/SystemUtils.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <bit>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>

namespace gamemod_tacz {
namespace {

using combat_abi::Api;
using combat_abi::Decision;
using combat_abi::Request;
using Generation = TaczCombatPolicy::Generation;

// Initialized only by the public server tick listener. A callback must see this
// thread-local token as well as the published, still-live provider generation.
thread_local Generation tickGeneration = 0;
constexpr unsigned int kTicksBetweenProbes = 20;

struct ReleaseModule {
    void operator()(HMODULE module) const noexcept { ::FreeLibrary(module); }
};
using ModuleRef = std::unique_ptr<std::remove_pointer_t<HMODULE>, ReleaseModule>;

bool exactModulePath(HMODULE module, std::filesystem::path const& expected) {
    // GetModuleHandleExW used a full path; also reject a path mismatch in the
    // resulting mapping. Windows module paths are at most 32,767 characters.
    std::wstring buffer(32768, L'\0');
    auto const length = ::GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) return false;
    buffer.resize(length);
    auto const actual = ll::sys_utils::normalizePath(std::filesystem::path{buffer});
    return ::CompareStringOrdinal(actual.c_str(), -1, expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool imageRange(HMODULE module, void const* ptr, std::size_t size, bool executable) noexcept {
    MEMORY_BASIC_INFORMATION region{};
    if (!ptr || ::VirtualQuery(ptr, &region, sizeof(region)) != sizeof(region) || region.AllocationBase != module
        || region.State != MEM_COMMIT || region.Type != MEM_IMAGE || (region.Protect & PAGE_GUARD)) {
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
    return function && imageRange(module, std::bit_cast<void const*>(function), 1, true);
}

bool exactRegistration(HMODULE module, ll::mod::Mod const* mod) {
    return ll::mod::NativeMod::getByHandle(module).get() == mod
        && ll::mod::ModManagerRegistry::getInstance().getMod("tacz").get() == mod;
}

} // namespace

struct TaczCombatPolicy::ProviderBinding {
    // Destroy in reverse order: release the independent Win32 pin before
    // releasing the retained LeviLamina mod (and its DynamicLibrary wrapper).
    std::shared_ptr<ll::mod::Mod> mod;
    ModuleRef module;
    Api api;

    [[nodiscard]] static std::shared_ptr<ProviderBinding const> discover() {
        // Exact dedicated runtime selected for the Be.D.D. integration test;
        // no cross-version compatibility is implied by the refit probe list.
        if (ll::isClient() || !ll::getLoaderVersion().isIdenticalTo(ll::data::Version{26, 60, 13})) return {};

        auto mod = ll::mod::ModManagerRegistry::getInstance().getMod("tacz");
        if (!mod) return {};
        auto const& manifest = mod->getManifest();
        if (manifest.name != "tacz" || manifest.type != "native" || manifest.entry != "tacz.dll"
            || !manifest.platform || *manifest.platform != "server" || !manifest.version
            || !manifest.version->isIdenticalTo(ll::data::Version{"1.2.0-beta.1"})) {
            return {};
        }

        auto const path = ll::sys_utils::normalizePath(mod->getModDir()) / L"tacz.dll";
        if (!path.is_absolute()) return {};
        HMODULE handle = nullptr;
        // Existing mapping only: do not load a DLL or borrow an unpinned handle.
        if (!::GetModuleHandleExW(0, path.c_str(), &handle)) return {};
        ModuleRef module{handle};
        if (!exactModulePath(handle, path) || !exactRegistration(handle, mod.get())) return {};

        auto const rawQuery = ::GetProcAddress(handle, combat_abi::ExportName);
        if (!imageFunction(handle, rawQuery)) return {};
        auto const* table = std::bit_cast<combat_abi::Query>(rawQuery)();
        if (!imageRange(handle, table, sizeof(Api), false)
            || reinterpret_cast<std::uintptr_t>(table) % alignof(Api) != 0) {
            return {};
        }
        auto const api = *table;
        if (api.size != sizeof(Api) || api.version != combat_abi::Version || !imageFunction(handle, api.install)
            || !imageFunction(handle, api.clear) || !imageFunction(handle, api.currentDamage)) {
            return {};
        }

        return std::make_shared<ProviderBinding>(ProviderBinding{std::move(mod), std::move(module), api});
    }
};

TaczCombatPolicy::~TaczCombatPolicy() = default;

TaczCombatPolicy& TaczCombatPolicy::getInstance() {
    static TaczCombatPolicy instance;
    return instance;
}

TaczCombatPolicy::Generation TaczCombatPolicy::beginLifecycle() {
    std::lock_guard lock{mLifecycleMutex};
    if (mLifecycleOpen || mGeneration == std::numeric_limits<Generation>::max()) return 0;
    mLifecycleOpen = true;
    mActive = true;
    mServerThread = {};
    mProbeTicksRemaining = 0;
    return ++mGeneration;
}

void TaczCombatPolicy::observeServerTick(Generation generation) {
    {
        std::lock_guard lock{mLifecycleMutex};
        if (!mActive || generation != mGeneration) return;
        auto const current = std::this_thread::get_id();
        if (mServerThread == std::thread::id{}) {
            mServerThread = current;
        } else if (mServerThread != current || tickGeneration != generation) {
            // Never migrate a generation to another thread, even if the OS
            // later reuses its thread ID. A retained owner still needs clear.
            mActiveProviderGeneration.store(0, std::memory_order_release);
            mActive = false;
            return;
        }
        tickGeneration = generation;
        if (mProvider || mProbeInFlight) return;
        if (mProbeTicksRemaining != 0) {
            --mProbeTicksRemaining;
            return;
        }
        mProbeTicksRemaining = kTicksBetweenProbes - 1;
        mProbeInFlight = true;
    }

    // The loader may enter host disable under its registry lock. In-flight
    // discovery causes disable to return false instead of waiting on that lock.
    std::shared_ptr<ProviderBinding const> binding;
    bool installed = false;
    bool exact = false;
    try {
        binding = ProviderBinding::discover();
        bool active;
        {
            std::lock_guard lock{mLifecycleMutex};
            active = mActive;
        }
        if (binding && active) {
            // Called only from the observed tick, without any host lock held.
            installed = binding->api.install(this, generation, &authorize) == 1;
            exact = installed && exactRegistration(binding->module.get(), binding->mod.get());
        }
    } catch (...) {
        // A successful install must be retained even if the identity recheck
        // throws; do not activate the callback without both proofs.
    }

    if (!installed) binding.reset(); // any Win32 release occurs outside the host lock
    bool published = false;
    {
        std::lock_guard lock{mLifecycleMutex};
        if (installed) {
            mProvider = std::move(binding);
            if (exact && mActive) {
                mActiveProviderGeneration.store(generation, std::memory_order_release);
                published = true;
            }
        }
        if (!published) mProbeInFlight = false;
    }
    if (published) {
        // Keep the lifecycle busy during the log call, but do not hold a host
        // lock while a logger or the loader could run foreign code.
        try {
            logger().info("TaCZ native combat policy bound (ABI 1)");
        } catch (...) {
            // Logging failure must not strand a registered provider.
        }
        std::lock_guard lock{mLifecycleMutex};
        mProbeInFlight = false;
    }
}

bool TaczCombatPolicy::endLifecycle(Generation generation) noexcept {
    std::shared_ptr<ProviderBinding const> binding;
    {
        std::lock_guard lock{mLifecycleMutex};
        if (!mLifecycleOpen || generation == 0 || generation != mGeneration) return true;
        mActiveProviderGeneration.store(0, std::memory_order_release);
        mActive = false;
        if (mProbeInFlight || mDamageQueryInFlight || mRetiring) return false;
        mRetiring = true;
        binding = mProvider;
    }

    // Exact provider acknowledgment is mandatory; never lock the lifecycle
    // mutex around a call into provider code. Refusal leaves the owner pinned.
    bool const cleared = !binding || binding->api.clear(this, generation) == 1;
    std::lock_guard lock{mLifecycleMutex};
    mRetiring = false;
    if (!cleared) return false;
    mProvider.reset(); // binding keeps its Win32 release outside this lock
    mLifecycleOpen = false;
    mServerThread = {};
    return true;
}

TaczCombatPolicy::Generation TaczCombatPolicy::activeOnTickThread() const noexcept {
    auto const generation = mActiveProviderGeneration.load(std::memory_order_acquire);
    return generation == tickGeneration ? generation : 0;
}

bool TaczCombatPolicy::hasProvider() const noexcept { return activeOnTickThread() != 0; }

Decision __cdecl TaczCombatPolicy::authorize(void* owner, Request const* request) noexcept {
    auto const& policy = getInstance();
    if (owner != &policy) return Decision::Deny;
    auto const generation = policy.activeOnTickThread();
    if (generation == 0 || !request || request->size != sizeof(Request)) return Decision::Deny;

    auto const decision = CombatEngine::authorizeNativeEffect(*request);
    return policy.activeOnTickThread() == generation ? decision : Decision::Deny;
}

bool TaczCombatPolicy::wasHeadshot(Actor const& bullet, Actor const& target) const noexcept {
    auto const generation = activeOnTickThread();
    if (generation == 0) return false;

    std::shared_ptr<ProviderBinding const> binding;
    {
        std::lock_guard lock{mLifecycleMutex};
        if (activeOnTickThread() != generation || mDamageQueryInFlight || !mProvider) return false;
        binding = mProvider;
        mDamageQueryInFlight = true;
    }

    // API version was pinned on discovery; DamageContext v1 has a size (not
    // version) field. These must be the actual Actor subobject addresses.
    combat_abi::DamageContext context{sizeof(combat_abi::DamageContext), 0, nullptr, nullptr};
    bool const headshot = binding->api.currentDamage(&context) == 1 && context.size == sizeof(context)
        && context.headshot == 1 && context.bullet == std::addressof(bullet) && context.target == std::addressof(target);

    std::lock_guard lock{mLifecycleMutex};
    mDamageQueryInFlight = false;
    return headshot && activeOnTickThread() == generation;
}

} // namespace gamemod_tacz
