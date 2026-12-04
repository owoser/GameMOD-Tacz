#include "combat/ArenaProtector.h"

#include "core/Config.h"
#include "core/Logger.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerPickUpItemEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/memory/Hook.h"

#include "mc/deps/core/math/Vec3.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/inventory/network/ItemStackNetResult.h"
#include "mc/world/inventory/network/ItemStackRequestActionHandler.h"
#include "mc/world/inventory/network/ItemStackRequestActionTransferBase.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Explosion.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/dimension/DimensionType.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace gamemod_tacz {
namespace {

bool isRestrictedInteractBlock(std::string_view typeName) {
    std::string lower;
    lower.reserve(typeName.size());
    for (unsigned char c : typeName) {
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    static constexpr std::string_view kBlockedSubstrings[] = {
        "chest",
        "barrel",
        "shulker",
        "crafting_table",
        "furnace",
        "smoker",
        "blast_furnace",
        "hopper",
        "dispenser",
        "dropper",
        "smithing",
        "anvil",
        "brewing_stand",
        "enchanting_table",
        "loom",
        "cartography",
        "grindstone",
        "stonecutter",
        "tacz:",
    };
    for (auto sub : kBlockedSubstrings) {
        if (lower.find(sub) != std::string::npos) {
            return true;
        }
    }
    return false;
}

LL_TYPE_INSTANCE_HOOK(
    DropRequestHook,
    ll::memory::HookPriority::Normal,
    ItemStackRequestActionHandler,
    &ItemStackRequestActionHandler::_handleRemove,
    ItemStackNetResult,
    ItemStackRequestActionTransferBase const& requestAction,
    ItemStack&                                removedItem,
    ItemStackRequestActionHandler::RemoveType removeType
) {
    if (removeType == ItemStackRequestActionHandler::RemoveType::Drop
        || removeType == ItemStackRequestActionHandler::RemoveType::DropRandomly) {
        Player const& player = this->mPlayer;
        if (ArenaProtector::getInstance().shouldBlockDrop(player)) {
            return ItemStackNetResult::CannotDropItem;
        }
    }
    return origin(requestAction, removedItem, removeType);
}

LL_TYPE_INSTANCE_HOOK(
    PlayerDropHook,
    ll::memory::HookPriority::Normal,
    Player,
    &Player::$drop,
    bool,
    ItemStack const& item,
    bool const       randomly
) {
    if (ArenaProtector::getInstance().shouldBlockDrop(*this)) {
        return false;
    }
    return origin(item, randomly);
}

LL_TYPE_INSTANCE_HOOK(
    ExplosionProtectHook,
    ll::memory::HookPriority::Normal,
    Explosion,
    &Explosion::explode,
    bool,
    IRandom& random
) {
    if (ConfigManager::getInstance().get().tacz.blockExplosiveTerrainDamage) {
        BlockSource const& region = this->mRegion;
        Vec3 const&        pos    = *this->mPos;
        int const          dimId  = static_cast<int>(region.getDimensionId());
        if (ArenaProtector::getInstance().isProtectedArea(dimId, pos.x, pos.y, pos.z)) {
            this->mBreaking = false;
            this->mFire     = false;
        }
    }
    return origin(random);
}

} // namespace

struct ArenaProtector::Impl {
    bool enabled = false;

    PlayerStateQueryFn   playerQuery;
    ProtectedAreaQueryFn areaQuery;

    bool dropRequestHook = false;
    bool playerDropHook = false;
    bool explosionHook = false;
    std::vector<ll::event::ListenerPtr> listeners;
};

ArenaProtector& ArenaProtector::getInstance() {
    static ArenaProtector instance;
    return instance;
}

ArenaProtector::ArenaProtector() : mImpl(std::make_unique<Impl>()) {}

ArenaProtector::~ArenaProtector() { disable(); }

void ArenaProtector::setCallbacks(PlayerStateQueryFn playerQuery, ProtectedAreaQueryFn areaQuery) {
    mImpl->playerQuery = std::move(playerQuery);
    mImpl->areaQuery   = std::move(areaQuery);
}

bool ArenaProtector::shouldBlockDrop(Player const& player) const {
    if (!mImpl || !mImpl->playerQuery) return false;
    auto const st = mImpl->playerQuery(player);
    return st.inRoom || st.inSetup || st.inGunsmith;
}

bool ArenaProtector::isProtectedArea(int dim, float x, float y, float z) const {
    if (!mImpl || !mImpl->areaQuery) return false;
    return mImpl->areaQuery(dim, x, y, z);
}

void ArenaProtector::enable() {
    if (mImpl->enabled) return;

    auto install = []<class Hook>(bool& installed, char const* name) {
        if (installed) return;
        int const result = Hook::hook();
        if (result != 0) {
            logger().error("安装战场保护 Hook {} 失败: {}", name, result);
            throw std::runtime_error("Unable to install required arena protection hook");
        }
        installed = true;
    };
    install.operator()<DropRequestHook>(mImpl->dropRequestHook, "DropRequestHook");
    install.operator()<PlayerDropHook>(mImpl->playerDropHook, "PlayerDropHook");
    install.operator()<ExplosionProtectHook>(mImpl->explosionHook, "ExplosionProtectHook");

    auto& bus = ll::event::EventBus::getInstance();
    mImpl->listeners.reserve(4);

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerDestroyBlockEvent>(
        [this](ll::event::PlayerDestroyBlockEvent& ev) {
            if (!mImpl->playerQuery) return;
            auto const& player = ev.self();
            auto const  st     = mImpl->playerQuery(player);
            if (st.inRoom || st.inGunsmith || (st.inProtectedLobby && !st.inSetup)) {
                ev.cancel();
                return;
            }
            if (!st.inSetup && mImpl->areaQuery) {
                BlockPos const& bp = ev.pos();
                if (mImpl->areaQuery(
                        static_cast<int>(player.getDimensionId()),
                        static_cast<float>(bp.x),
                        static_cast<float>(bp.y),
                        static_cast<float>(bp.z)
                    )) {
                    ev.cancel();
                }
            }
        }
    ));

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerPlacingBlockEvent>(
        [this](ll::event::PlayerPlacingBlockEvent& ev) {
            if (!mImpl->playerQuery) return;
            auto const& player = ev.self();
            auto const  st     = mImpl->playerQuery(player);
            if (st.inRoom || st.inGunsmith || (st.inProtectedLobby && !st.inSetup)) {
                ev.cancel();
                return;
            }
            if (!st.inSetup) {
                auto const& pos = ev.pos();
                if (isProtectedArea(static_cast<int>(player.getDimensionId()),
                                    static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z))) {
                    ev.cancel();
                }
            }
        }
    ));

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerPickUpItemEvent>(
        [this](ll::event::PlayerPickUpItemEvent& ev) {
            if (!mImpl->playerQuery) return;
            auto const st = mImpl->playerQuery(ev.self());
            if (st.inRoom || st.inSetup || st.inGunsmith) {
                ev.cancel();
            }
        }
    ));

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerInteractBlockEvent>(
        [this](ll::event::PlayerInteractBlockEvent& ev) {
            if (!mImpl->playerQuery) return;
            auto const st = mImpl->playerQuery(ev.self());
            if ((st.inRoom || st.inGunsmith) && !st.inSetup) {
                if (auto block = ev.block()) {
                    if (isRestrictedInteractBlock(block->getTypeName())) {
                        ev.cancel();
                    }
                }
            }
        }
    ));

    if (std::ranges::any_of(mImpl->listeners, [](auto const& listener) { return !listener; })) {
        throw std::runtime_error("Unable to register an arena protection event listener");
    }
    mImpl->enabled = true;
}

void ArenaProtector::disable() {
    if (!mImpl) return;

    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : mImpl->listeners) {
        if (listener) {
            bus.removeListener(listener);
        }
    }
    mImpl->listeners.clear();
    if (mImpl->explosionHook) {
        if (ExplosionProtectHook::unhook()) mImpl->explosionHook = false;
        else logger().error("卸载战场保护 Hook ExplosionProtectHook 失败");
    }
    if (mImpl->playerDropHook) {
        if (PlayerDropHook::unhook()) mImpl->playerDropHook = false;
        else logger().error("卸载战场保护 Hook PlayerDropHook 失败");
    }
    if (mImpl->dropRequestHook) {
        if (DropRequestHook::unhook()) mImpl->dropRequestHook = false;
        else logger().error("卸载战场保护 Hook DropRequestHook 失败");
    }
    mImpl->enabled = false;
}

} // namespace gamemod_tacz
