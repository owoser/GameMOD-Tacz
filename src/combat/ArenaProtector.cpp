#include "combat/ArenaProtector.h"

#include "combat/CombatEngine.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerPickUpItemEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"

#include "mc/entity/components_json_legacy/ExplodeComponent.h"
#include "mc/entity/components/PackedItemUseLegacyInventoryTransaction.h"
#include "mc/network/NetworkIdentifier.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/network/packet/ContainerClosePacket.h"
#include "mc/network/packet/InventoryTransactionPacket.h"
#include "mc/network/packet/LegacySetSlot.h"
#include "mc/network/packet/MobEquipmentPacket.h"
#include "mc/network/packet/PlayerActionPacket.h"
#include "mc/network/packet/PlayerAuthInputPacket.h"
#include "mc/server/ServerPlayer.h"
#include "mc/world/containers/managers/models/ContainerManagerModel.h"
#include "mc/world/events/BlockEventCoordinator.h"
#include "mc/world/events/ExplosionStartedEvent.h"
#include "mc/world/inventory/network/ContainerScreenContext.h"
#include "mc/world/inventory/network/ItemStackNetManagerScreenStack.h"
#include "mc/world/inventory/network/ItemStackNetManagerServer.h"
#include "mc/world/inventory/network/ItemStackRequestActionHandler.h"
#include "mc/world/inventory/network/ItemStackRequestActionTransferBase.h"
#include "mc/world/inventory/network/ItemStackRequestBatch.h"
#include "mc/world/inventory/transaction/InventoryAction.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockDestroySound.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Explosion.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Spawner.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockChangeContext.h"
#include "mc/world/level/dimension/Dimension.h"

#include <algorithm>
#include <concepts>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace gamemod_tacz {
namespace {

bool ownStackSlot(ItemStackRequestSlotInfo const& slot) {
    auto const& name = slot.mFullContainerName;
    if (name.mDynamicId->has_value()) return false;
    switch (name.mName) {
    case ContainerEnumName::CombinedHotbarAndInventoryContainer:
    case ContainerEnumName::HotbarContainer:
    case ContainerEnumName::InventoryContainer:
    case ContainerEnumName::OffhandContainer:
        return true;
    default:
        // Cursor/crafting/nested slots live outside the captured player inventory; leaving a
        // room before they settle could export its items. Armor includes the locked team marker.
        return false;
    }
}

bool ownTransfer(ItemStackRequestActionTransferBase const& transfer) {
    return ownStackSlot(transfer.mSrc) && ownStackSlot(transfer.mDst);
}

bool ownStackRequest(ItemStackRequestData const& request) {
    return std::ranges::all_of(*request.mActions, [](auto const& action) {
        if (!action) return false;
        switch (action->mActionType) {
        case ItemStackRequestActionType::Take:
        case ItemStackRequestActionType::Place:
        case ItemStackRequestActionType::Swap:
            // The engine decoded these action types to the TransferBase subclasses.
            return ownTransfer(static_cast<ItemStackRequestActionTransferBase const&>(*action));
        default:
            return false;
        }
    });
}

bool hasNoLegacyWrites(InventoryTransaction const& transaction) {
    return std::ranges::all_of(*transaction.mActions, [](auto const& entry) { return entry.second.empty(); });
}

bool ownLegacyTransfers(InventoryTransaction const& transaction) {
    return std::ranges::all_of(*transaction.mActions, [](auto const& entry) {
        auto const& source = entry.first;
        if (entry.second.empty()) return true;
        if (source.mType != InventorySourceType::ContainerInventory) return false;
        switch (source.mContainerId) {
        case ContainerID::Inventory:
        case ContainerID::Offhand:
            return true;
        default:
            return false;
        }
    });
}

bool protectedBlock(BlockSource const& region, BlockPos const& pos) {
    return ArenaProtector::getInstance().isProtectedArea(
        static_cast<int>(region.getDimensionId()),
        static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z)
    );
}

bool isAnonymousBlockChange(BlockChangeContext const& ctx) {
    return std::holds_alternative<std::monostate>(*ctx.mContextSource);
}

// Nested engine work inherits the operation's guard only until the original call returns.
thread_local Player const* closePlayer = nullptr;
// Managed component explosions use the room's policy. Native blasts without a
// managed center retain the legacy protected-area guard for overlapping terrain.
struct RoomExplosion {
    BlockSource const& region;
    bool allowTerrain;
};
thread_local RoomExplosion const* roomExplosion = nullptr;
thread_local bool protectingExplosion = false;

template <typename T>
class ScopedValue {
    T& mValue;
    T mPrevious;
public:
    ScopedValue(T& value, T next) : mValue(value), mPrevious(std::exchange(value, next)) {}
    ScopedValue(ScopedValue const&) = delete;
    ScopedValue& operator=(ScopedValue const&) = delete;
    ~ScopedValue() { mValue = mPrevious; }
};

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
    Player const& player = this->mPlayer;
    auto& protector = ArenaProtector::getInstance();
    if (removeType == ItemStackRequestActionHandler::RemoveType::Drop
        || removeType == ItemStackRequestActionHandler::RemoveType::DropRandomly) {
        if (protector.shouldBlockDrop(player)) return ItemStackNetResult::CannotDropItem;
    }
    auto const state = protector.playerState(player);
    if (state.inRoom || state.isInspecting) {
        return ItemStackNetResult::ActionRequestNotAllowed;
    }
    return origin(requestAction, removedItem, removeType);
}

LL_TYPE_INSTANCE_HOOK(
    InventoryTransferHook,
    ll::memory::HookPriority::Normal,
    ItemStackRequestActionHandler,
    &ItemStackRequestActionHandler::_handleTransfer,
    ItemStackNetResult,
    ItemStackRequestActionTransferBase const& request,
    bool isSrcHintSlot,
    bool isDstHintSlot,
    bool isSwap
) {
    Player const& player = this->mPlayer;
    auto const state = ArenaProtector::getInstance().playerState(player);
    if (state.isInspecting || (state.inRoom && !ownTransfer(request))) {
        return ItemStackNetResult::ActionRequestNotAllowed;
    }
    return origin(request, isSrcHintSlot, isDstHintSlot, isSwap);
}

// Keep the vanilla request transport; restrict only the room inventory operations.
LL_TYPE_INSTANCE_HOOK(
    InventoryBatchHook,
    ll::memory::HookPriority::Normal,
    ItemStackNetManagerServer,
    &ItemStackNetManagerServer::handleRequestBatch,
    void,
    ItemStackRequestBatch const& batch,
    Bedrock::NonOwnerPointer<TextFilteringProcessor> textFilter
) {
    Player const& player = this->mPlayer;
    auto const state = ArenaProtector::getInstance().playerState(player);
    if (state.isInspecting) return;
    if (state.inRoom && !std::ranges::all_of(*batch.mRequests, [](auto const& request) {
            return request && ownStackRequest(*request);
        })) return;
    origin(batch, std::move(textFilter));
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

// Bind ingress to the authenticated connection/subclient, never to an actor/runtime ID
// supplied by the packet. Use LL's player accessors instead of re-entering BDS's internal
// ServerNetworkHandler lookup from a detour (not safe across supported LL patch levels).
Player* findPacketPlayer(NetworkIdentifier const& source, SubClientId subClient) {
    auto level = ll::service::getLevel();
    if (!level) return nullptr;

    Player* match = nullptr;
    level->forEachPlayer(std::function<bool(Player&)>{[&](Player& player) {
        if (!player.isSimulatedPlayer() && player.getClientSubId() == subClient
            && player.getNetworkIdentifier() == source) {
            match = &player;
            return false;
        }
        return true;
    }});
    return match;
}

template <typename PacketArg>
using PacketHandler = void (ServerNetworkHandler::*)(NetworkIdentifier const&, PacketArg);

LL_TYPE_INSTANCE_HOOK(
    LegacyInventoryHook,
    ll::memory::HookPriority::Normal,
    ServerNetworkHandler,
    static_cast<PacketHandler<std::shared_ptr<InventoryTransactionPacket>>>(&ServerNetworkHandler::$handle),
    void,
    NetworkIdentifier const& source,
    std::shared_ptr<InventoryTransactionPacket> packet
) {
    if (!packet) return;
    if (auto* player = findPacketPlayer(source, packet->mSenderSubId)) {
        auto const state = ArenaProtector::getInstance().playerState(*player);
        if (state.inRoom || state.isInspecting) {
            auto const& variant = *packet->mVariantTransaction;
            // Mismatch requests only tell BDS to resync, and may have the legacy cache field set.
            if (!std::holds_alternative<InventoryMismatchData>(variant)) {
                if (!packet->mLegacySetItemSlots->empty()) return;
                if (auto use = std::get_if<ItemUseInventoryTransaction>(&variant)) {
                    if (!hasNoLegacyWrites(use->mTransaction)) return;
                } else if (auto normal = std::get_if<NormalTransactionData>(&variant)) {
                    if (state.isInspecting || !ownLegacyTransfers(normal->mTransaction)) return;
                } else if (auto actor = std::get_if<ItemUseOnActorInventoryTransaction>(&variant)) {
                    if (actor->mActionType != ItemUseOnActorInventoryTransaction::ActionType::Attack
                        || !hasNoLegacyWrites(actor->mTransaction)) return;
                } else if (auto release = std::get_if<ItemReleaseInventoryTransaction>(&variant)) {
                    if (!hasNoLegacyWrites(release->mTransaction)) return;
                } else {
                    return;
                }
            }
        } else if (state.inSetup) {
            auto const* normal = std::get_if<NormalTransactionData>(&*packet->mVariantTransaction);
            if (normal && std::ranges::any_of(*normal->mTransaction->mActions, [](auto const& entry) {
                    return entry.first.mType == InventorySourceType::WorldInteraction && !entry.second.empty();
                })) return;
        }
    }
    origin(source, std::move(packet));
}

// The same kinds of actions can ride inside authenticated movement input. Never drop an
// ordinary movement packet: only deny packets which actually carry forbidden actions.
LL_TYPE_INSTANCE_HOOK(
    AuthInputInventoryHook,
    ll::memory::HookPriority::Normal,
    ServerNetworkHandler,
    static_cast<PacketHandler<PlayerAuthInputPacket const&>>(&ServerNetworkHandler::$handle),
    void,
    NetworkIdentifier const& source,
    PlayerAuthInputPacket const& packet
) {
    using Input = PlayerAuthInputPacketPayload::InputData;
    bool const stackRequest = packet.mItemStackRequest || packet.mInputData->contains(Input::PerformItemStackRequest);
    bool const itemUse = packet.mItemUseTransaction || packet.mInputData->contains(Input::PerformItemInteraction);
    if (stackRequest || itemUse) {
        if (auto* player = findPacketPlayer(source, packet.mSenderSubId)) {
            auto const state = ArenaProtector::getInstance().playerState(*player);
            if (stackRequest && (state.isInspecting || (state.inRoom && (!packet.mItemStackRequest || !ownStackRequest(*packet.mItemStackRequest))))) {
                return;
            }
            if (itemUse && (state.inRoom || state.isInspecting)) {
                auto const* use = packet.mItemUseTransaction.get();
                if (!use || !use->mSlots->empty() || !hasNoLegacyWrites(use->mTransaction->mTransaction)) return;
            }
        }
    }
    origin(source, packet);
}

LL_TYPE_INSTANCE_HOOK(
    EquipmentInventoryHook,
    ll::memory::HookPriority::Normal,
    ServerNetworkHandler,
    static_cast<PacketHandler<std::shared_ptr<MobEquipmentPacket>>>(&ServerNetworkHandler::$handle),
    void,
    NetworkIdentifier const& source,
    std::shared_ptr<MobEquipmentPacket> packet
) {
    if (!packet) return;
    // Ordinary inventory selection is not a transfer; the offhand/other container path can be.
    if (packet->mContainerId != ContainerID::Inventory) {
        if (auto* player = findPacketPlayer(source, packet->mSenderSubId)) {
            auto const state = ArenaProtector::getInstance().playerState(*player);
            if (state.inRoom || state.isInspecting) return;
        }
    }
    origin(source, std::move(packet));
}

LL_TYPE_INSTANCE_HOOK(
    PlayerDropActionHook,
    ll::memory::HookPriority::Normal,
    ServerNetworkHandler,
    static_cast<PacketHandler<PlayerActionPacket const&>>(&ServerNetworkHandler::$handle),
    void,
    NetworkIdentifier const& source,
    PlayerActionPacket const& packet
) {
    if (packet.mAction == PlayerActionType::DropItem) {
        if (auto* player = findPacketPlayer(source, packet.mSenderSubId)) {
            if (ArenaProtector::getInstance().shouldBlockDrop(*player)) return;
        }
    }
    origin(source, packet);
}

LL_TYPE_INSTANCE_HOOK(
    OpenWorldContainerHook,
    ll::memory::HookPriority::Normal,
    ServerPlayer,
    &ServerPlayer::_setContainerManagerModel,
    void,
    std::shared_ptr<ContainerManagerModel> menu
) {
    if (menu) {
        auto const state = ArenaProtector::getInstance().playerState(*this);
        // A normal inventory remains available in rooms (direct slot swaps only). Reject
        // any world/actor model regardless of the block name or interaction path used.
        if ((state.inRoom || state.isInspecting) && menu->getContainerType() != SharedTypes::Legacy::ContainerType::Inventory) return;
    }
    origin(std::move(menu));
}

LL_TYPE_INSTANCE_HOOK(
    ContainerCloseHook,
    ll::memory::HookPriority::Normal,
    ServerNetworkHandler,
    static_cast<PacketHandler<ContainerClosePacket const&>>(&ServerNetworkHandler::$handle),
    void,
    NetworkIdentifier const& source,
    ContainerClosePacket const& packet
) {
    auto* player = findPacketPlayer(source, packet.mSenderSubId);
    if (!player) return origin(source, packet);
    auto const state = ArenaProtector::getInstance().playerState(*player);
    if (!state.inRoom && !state.inSetup && !state.isInspecting) return origin(source, packet);
    ScopedValue guard(closePlayer, static_cast<Player const*>(player));
    // Vanilla should still close and return ordinary cursor items to the inventory. It must
    // not spawn an item in the world if the inventory has no space for the returned stack.
    origin(source, packet);
}

LL_TYPE_INSTANCE_HOOK(
    CloseItemSpawnHook,
    ll::memory::HookPriority::Normal,
    Spawner,
    &Spawner::$spawnItem,
    ItemActor*,
    BlockSource& region,
    ItemStack const& stack,
    Actor* source,
    Vec3 const& pos,
    int throwTime
) {
    if (closePlayer && (!source || source == closePlayer)) return nullptr;
    return origin(region, stack, source, pos, throwTime);
}

LL_TYPE_INSTANCE_HOOK(
    ExplosionProtectHook,
    ll::memory::HookPriority::Normal,
    Explosion,
    &Explosion::explode,
    bool,
    IRandom& random
) {
    ScopedValue guard(protectingExplosion, ConfigManager::getInstance().get().tacz.blockExplosiveTerrainDamage);
    return origin(random);
}

using MutableBlockEvent = EventRef<MutableBlockGameplayEvent<CoordinatorResult>>;

} // namespace

LL_TYPE_INSTANCE_HOOK(
    ArenaExplodeComponentHook,
    ll::memory::HookPriority::Normal,
    ExplodeComponent,
    &ExplodeComponent::explode,
    void,
    Actor& actor,
    Vec3 const& explosionPosition
) {
    auto& protector = ArenaProtector::getInstance();
    bool const taczBullet = actor.getTypeName() == "tacz:bullet";
    int const dim = static_cast<int>(actor.getDimensionId());
    auto const& p = explosionPosition;
    bool const allowed = protector.destructionPolicy(dim, p.x, p.y, p.z).allowExplosionDestroy;
    if (!taczBullet && !allowed && !protector.isProtectedArea(dim, p.x, p.y, p.z)) {
        ScopedValue<RoomExplosion const*> regionScope(roomExplosion, nullptr);
        return origin(actor, explosionPosition);
    }

    // Preserve the component's original state after the MCAPI call, including on unwind.
    // Never skip origin: the native particles and TaCZ's following sound must still play.
    auto const tick = RoomManager::getInstance().currentTick();
    RoomExplosion const scope{actor.getDimensionBlockSource(), allowed};
    ScopedValue regionScope(roomExplosion, &scope);
    ScopedValue breaks(this->mBreaksBlocks, allowed && this->mBreaksBlocks);
    ScopedValue fire(this->mCausesFire, allowed && this->mCausesFire);
    origin(actor, explosionPosition);
    // TaCZ does its splash hurt/motion loop before entering the component.
    if (taczBullet) CombatEngine::clearExplosionMotionSuppression(tick);
}

LL_TYPE_INSTANCE_HOOK(
    ArenaExplosionBlocksHook,
    ll::memory::HookPriority::Highest,
    BlockEventCoordinator,
    static_cast<CoordinatorResult (BlockEventCoordinator::*)(MutableBlockEvent)>(&BlockEventCoordinator::sendEvent),
    CoordinatorResult,
    MutableBlockEvent event
) {
    if (!roomExplosion && !protectingExplosion) return origin(event);
    auto filter = [&](bool record) {
        event.get().visit([&](auto& ref) {
            if constexpr (std::same_as<std::remove_cvref_t<decltype(ref.value())>, ExplosionStartedEvent>) {
                auto& blast = ref.value();
                int const dim = static_cast<int>(blast.mDimension.getDimensionId());
                auto& protector = ArenaProtector::getInstance();
                std::erase_if(*blast.mBlocks, [&](BlockPos const& pos) {
                    float const x = static_cast<float>(pos.x), y = static_cast<float>(pos.y), z = static_cast<float>(pos.z);
                    if (!roomExplosion) return protector.isProtectedArea(dim, x, y, z);
                    // Keep the center decision authoritative even if a script adds blast blocks.
                    if (!roomExplosion->allowTerrain || dim != static_cast<int>(roomExplosion->region.getDimensionId())
                        || !protector.destructionPolicy(dim, x, y, z).allowExplosionDestroy) return true;
                    return record && !protector.recordDirtyBlock(roomExplosion->region, pos);
                });
            }
        });
    };
    // Scripts can replace the in/out affected set. Filter both sides and capture
    // the original blocks of the final allowed set before native destruction.
    filter(false);
    auto const result = origin(event);
    filter(true);
    return result;
}

LL_TYPE_INSTANCE_HOOK(
    ArenaBulletBlockDestroyHook,
    ll::memory::HookPriority::Normal,
    Level,
    &Level::$destroyBlock,
    bool,
    BlockSource& region,
    BlockPos const& pos,
    bool dropResources,
    BlockChangeContext const& ctx,
    BlockDestroySound sound
) {
    // Match both the documented native call shape and a same-region, same-tick
    // observation. Player/command mutations aren't classified merely by block type.
    if (!dropResources && sound == BlockDestroySound::Play && isAnonymousBlockChange(ctx)
        && CombatEngine::consumeAmmoBlockHit(region, pos)) {
        int const dim = static_cast<int>(region.getDimensionId());
        auto& protector = ArenaProtector::getInstance();
        auto const policy = protector.destructionPolicy(
            dim, static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z));
        if (policy.allowGlassBreak) {
            if (!protector.recordDirtyBlock(region, pos)) return false;
        } else if (protectedBlock(region, pos)) {
            return false;
        }
    }
    return origin(region, pos, dropResources, ctx, sound);
}

LL_TYPE_INSTANCE_HOOK(
    ArenaProtectedFirePlacementHook,
    ll::memory::HookPriority::Normal,
    BlockSource,
    &BlockSource::$setBlock,
    bool,
    BlockPos const& pos,
    Block const& block,
    int updateFlags,
    ActorBlockSyncMessage const* sync,
    BlockChangeContext const& ctx
) {
    auto const& type = block.getTypeName();
    if ((protectingExplosion || roomExplosion) && (type == "minecraft:fire" || type == "minecraft:soul_fire")) {
        if (!ArenaProtector::getInstance().allowExplosionFire(*this, pos)) return false;
    } else if (type == "minecraft:fire" && updateFlags == 3 && sync == nullptr && isAnonymousBlockChange(ctx)
        && protectedBlock(*this, pos) && getBlock(pos).isAir()) {
        // Preserve the existing protected-area incendiary guard outside explosions.
        return false;
    }
    return origin(pos, block, updateFlags, sync, ctx);
}

LL_TYPE_INSTANCE_HOOK(
    ArenaExplosionFirePlacementHook,
    ll::memory::HookPriority::Normal,
    BlockSource,
    static_cast<bool (BlockSource::*)(BlockPos const&, Block const&, int, std::shared_ptr<BlockActor>,
                                     ActorBlockSyncMessage const*, BlockChangeContext const&)>(&BlockSource::setBlock),
    bool,
    BlockPos const& pos,
    Block const& block,
    int updateFlags,
    std::shared_ptr<BlockActor> blockActor,
    ActorBlockSyncMessage const* sync,
    BlockChangeContext const& ctx
) {
    if (protectingExplosion || roomExplosion) {
        auto const& type = block.getTypeName();
        if ((type == "minecraft:fire" || type == "minecraft:soul_fire")
            && !ArenaProtector::getInstance().allowExplosionFire(*this, pos)) return false;
    }
    return origin(pos, block, updateFlags, std::move(blockActor), sync, ctx);
}

struct ArenaProtector::Impl {
    bool enabled = false;

    PlayerStateQueryFn           playerQuery;
    ProtectedAreaQueryFn         areaQuery;
    RoomDestructionPolicyQueryFn destructionQuery;
    DirtyBlockCallback           dirtyBlock;

    std::vector<std::pair<bool (*)(), char const*>> unhooks;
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

void ArenaProtector::setRoomDestructionPolicy(RoomDestructionPolicyQueryFn query, DirtyBlockCallback onDirtyBlock) {
    mImpl->destructionQuery = std::move(query);
    mImpl->dirtyBlock = std::move(onDirtyBlock);
}

RoomDestructionPolicy ArenaProtector::destructionPolicy(int dim, float x, float y, float z) const {
    if (!mImpl->destructionQuery || !mImpl->dirtyBlock) return {};
    try {
        return mImpl->destructionQuery(dim, x, y, z);
    } catch (...) {
        logger().error("Arena destruction policy failed; protected mutations are disabled");
        return {};
    }
}

bool ArenaProtector::recordDirtyBlock(BlockSource const& region, BlockPos const& pos) const {
    if (!mImpl->dirtyBlock) return false;
    try {
        mImpl->dirtyBlock(region, pos);
        return true;
    } catch (...) {
        logger().error("Arena dirty block capture failed at ({}, {}, {}); mutation blocked", pos.x, pos.y, pos.z);
        return false;
    }
}

bool ArenaProtector::allowExplosionFire(BlockSource const& region, BlockPos const& pos) const {
    if (!roomExplosion) return !protectedBlock(region, pos);
    if (!roomExplosion->allowTerrain || region.getDimensionId() != roomExplosion->region.getDimensionId()) return false;
    auto const policy = destructionPolicy(static_cast<int>(region.getDimensionId()),
        static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z));
    return policy.allowExplosionDestroy && recordDirtyBlock(region, pos);
}

bool ArenaProtector::hasOpenVanillaScreen(Player const& player) {
    if (player.mContainerManager) return true;
    auto const& manager = player.mItemStackNetManager;
    if (!manager) return false;
    // No cursor stack can be admitted while a real screen or cursor drag is active.
    // The vanilla HUD is always present and is not a separate open screen.
    if (manager->mCursorItemDragActive) return true;
    if (!manager->mScreenStack || manager->mScreenStack->mStack->empty()) return false;
    auto const type = manager->getScreenContext().mScreenContainerType;
    return type != SharedTypes::Legacy::ContainerType::None && type != SharedTypes::Legacy::ContainerType::Hud;
}

PlayerProtectionState ArenaProtector::playerState(Player const& player) const {
    if (!mImpl || !mImpl->playerQuery) return {};
    return mImpl->playerQuery(player);
}

bool ArenaProtector::shouldBlockDrop(Player const& player) const {
    auto const st = playerState(player);
    return st.inRoom || st.inSetup || st.isInspecting;
}

bool ArenaProtector::isProtectedArea(int dim, float x, float y, float z) const {
    if (!mImpl || !mImpl->areaQuery) return false;
    return mImpl->areaQuery(dim, x, y, z);
}

void ArenaProtector::enable() {
    if (mImpl->enabled) return;

    // Retain failed unhooks for a later retry; do not install a second copy over them.
    if (!mImpl->unhooks.empty()) throw std::runtime_error("Arena protection hooks are still installed");
    mImpl->unhooks.reserve(17);
    auto install = [this]<class Hook>(char const* name) {
        int const result = Hook::hook();
        if (result != 0) {
            logger().error("安装战场保护 Hook {} 失败: {}", name, result);
            throw std::runtime_error("Unable to install required arena protection hook");
        }
        mImpl->unhooks.emplace_back(+[] { return Hook::unhook(); }, name);
    };
    try {
        install.operator()<DropRequestHook>("DropRequestHook");
        install.operator()<InventoryTransferHook>("InventoryTransferHook");
        install.operator()<InventoryBatchHook>("InventoryBatchHook");
        install.operator()<PlayerDropHook>("PlayerDropHook");
        install.operator()<LegacyInventoryHook>("LegacyInventoryHook");
        install.operator()<AuthInputInventoryHook>("AuthInputInventoryHook");
        install.operator()<EquipmentInventoryHook>("EquipmentInventoryHook");
        install.operator()<PlayerDropActionHook>("PlayerDropActionHook");
        install.operator()<OpenWorldContainerHook>("OpenWorldContainerHook");
        install.operator()<ContainerCloseHook>("ContainerCloseHook");
        install.operator()<CloseItemSpawnHook>("CloseItemSpawnHook");
        install.operator()<ExplosionProtectHook>("ExplosionProtectHook");
        install.operator()<ArenaExplodeComponentHook>("ExplodeComponent::explode");
        install.operator()<ArenaExplosionBlocksHook>("ArenaExplosionBlocksHook");
        install.operator()<ArenaBulletBlockDestroyHook>("Level::$destroyBlock");
        install.operator()<ArenaProtectedFirePlacementHook>("ArenaProtectedFirePlacementHook");
        install.operator()<ArenaExplosionFirePlacementHook>("ArenaExplosionFirePlacementHook");
    } catch (...) {
        disable();
        throw;
    }

    auto& bus = ll::event::EventBus::getInstance();
    mImpl->listeners.reserve(5);

    auto const isOpCreativeBypass = [](Player const& player, PlayerProtectionState const& st) {
        if (st.inRoom) return false;
        bool const op = st.isOp || player.isOperator()
            || player.getCommandPermissionLevel() >= CommandPermissionLevel::GameDirectors;
        bool const creative = player.getPlayerGameType() == GameType::Creative || player.isCreative();
        return op && (st.inSetup || creative);
    };

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerDestroyBlockEvent>(
        [this, isOpCreativeBypass](ll::event::PlayerDestroyBlockEvent& ev) {
            if (!mImpl->playerQuery) return;
            auto const& player = ev.self();
            auto const  st     = mImpl->playerQuery(player);
            auto const& editPos = ev.pos();
            BlockLocation const target{static_cast<int>(player.getDimensionId()), editPos.x, editPos.y, editPos.z};
            auto const uuid = player.getUuid().asString();
            auto& setup = SetupSessionManager::getInstance();
            if (setup.hasEditReservation(uuid) || RoomManager::getInstance().isTemplateEditBlock(target)) {
                if (!st.isOp || !setup.canEditBlock(uuid, target)) ev.cancel();
                return;
            }
            if (isOpCreativeBypass(player, st)) return;
            if (st.inRoom || (RoomManager::getInstance().isPlayerInProtectedLobby(player) && !st.inSetup)) {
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
        [this, isOpCreativeBypass](ll::event::PlayerPlacingBlockEvent& ev) {
            if (!mImpl->playerQuery) return;
            auto const& player = ev.self();
            auto const  st     = mImpl->playerQuery(player);
            auto const& editPos = ev.pos();
            BlockLocation const target{static_cast<int>(player.getDimensionId()), editPos.x, editPos.y, editPos.z};
            auto const uuid = player.getUuid().asString();
            auto& setup = SetupSessionManager::getInstance();
            if (setup.hasEditReservation(uuid) || RoomManager::getInstance().isTemplateEditBlock(target)) {
                if (!st.isOp || !setup.canEditBlock(uuid, target)) ev.cancel();
                return;
            }
            if (isOpCreativeBypass(player, st)) return;
            if (st.inRoom || (RoomManager::getInstance().isPlayerInProtectedLobby(player) && !st.inSetup)) {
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
            if (st.inRoom || st.inSetup || st.isInspecting) {
                ev.cancel();
            }
        }
    ));

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerInteractBlockEvent>(
        [this](ll::event::PlayerInteractBlockEvent& ev) {
            auto const st = playerState(ev.self());
            // This catches non-menu item exchanges too (item frames, jukeboxes, pots,
            // chiseled bookshelves, campfires, etc.). Entry has already handled toolbar use.
            if ((st.inRoom && !st.inSetup) || st.isInspecting) {
                ev.cancel();
            }
        }, ll::event::EventPriority::Low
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
    for (auto& [unhook, name] : std::views::reverse(mImpl->unhooks)) {
        if (unhook()) unhook = nullptr;
        else logger().error("卸载战场保护 Hook {} 失败", name);
    }
    std::erase_if(mImpl->unhooks, [](auto const& entry) { return entry.first == nullptr; });
    mImpl->enabled = false;
}

} // namespace gamemod_tacz
