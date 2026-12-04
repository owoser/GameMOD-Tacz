#include "combat/ArenaProtector.h"

#include "armory/GunsmithSandbox.h"
#include "core/Config.h"
#include "core/Logger.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerPickUpItemEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/event/player/PlayerUseItemEvent.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"

#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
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
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/containers/managers/models/ContainerManagerModel.h"
#include "mc/world/events/BlockEventCoordinator.h"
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
#include "mc/world/level/Level.h"
#include "mc/world/level/Spawner.h"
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

bool hasTemporaryInventory(Player const& player) {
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
    if (state.inRoom || state.inGunsmith || hasTemporaryInventory(player)) {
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
    if (state.inGunsmith || (state.inRoom && !ownTransfer(request)) || hasTemporaryInventory(player)) {
        return ItemStackNetResult::ActionRequestNotAllowed;
    }
    return origin(request, isSrcHintSlot, isDstHintSlot, isSwap);
}

// Keep the vanilla handler's authority over the virtual UI transport: enforce the policy at
// the BDS request ingress/transfer points, not before HologramLib handles its fake clicks.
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
    if (state.inGunsmith || hasTemporaryInventory(player)) return;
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
    if (ArenaProtector::getInstance().shouldBlockDrop(*this) || GunsmithSandbox::isTemporaryItem(item)) {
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
        bool const quarantine = state.inGunsmith || hasTemporaryInventory(*player);
        if (state.inRoom || quarantine) {
            auto const& variant = *packet->mVariantTransaction;
            // Mismatch requests only tell BDS to resync, and may have the legacy cache field set.
            if (!std::holds_alternative<InventoryMismatchData>(variant)) {
                if (!packet->mLegacySetItemSlots->empty()) return;
                if (auto use = std::get_if<ItemUseInventoryTransaction>(&variant)) {
                    if (!hasNoLegacyWrites(use->mTransaction)) return;
                    if (quarantine && use->mActionType != ItemUseInventoryTransaction::ActionType::Use) return;
                    // Air-use reaches the LL use event, where sandbox controls are consumed.
                } else if (auto normal = std::get_if<NormalTransactionData>(&variant)) {
                    if (quarantine || !ownLegacyTransfers(normal->mTransaction)) return;
                } else if (auto actor = std::get_if<ItemUseOnActorInventoryTransaction>(&variant)) {
                    if (quarantine || actor->mActionType != ItemUseOnActorInventoryTransaction::ActionType::Attack
                        || !hasNoLegacyWrites(actor->mTransaction)) return;
                } else if (auto release = std::get_if<ItemReleaseInventoryTransaction>(&variant)) {
                    if (quarantine || !hasNoLegacyWrites(release->mTransaction)) return;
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
    bool const startUse = packet.mInputData->contains(Input::StartUsingItem);
    if (stackRequest || itemUse || startUse) {
        if (auto* player = findPacketPlayer(source, packet.mSenderSubId)) {
            auto const state = ArenaProtector::getInstance().playerState(*player);
            bool const quarantine = state.inGunsmith || hasTemporaryInventory(*player);
            if (quarantine && (stackRequest || startUse)) return;
            if (stackRequest && state.inRoom && (!packet.mItemStackRequest || !ownStackRequest(*packet.mItemStackRequest))) {
                return;
            }
            if (itemUse && (state.inRoom || quarantine)) {
                auto const* use = packet.mItemUseTransaction.get();
                if (!use || !use->mSlots->empty() || !hasNoLegacyWrites(use->mTransaction->mTransaction)) return;
                if (quarantine && use->mTransaction->mActionType != ItemUseInventoryTransaction::ActionType::Use) return;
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
            if (state.inRoom || state.inGunsmith || hasTemporaryInventory(*player)) return;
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
    if (packet.mAction == PlayerActionType::DropItem || packet.mAction == PlayerActionType::StartUsingItem) {
        if (auto* player = findPacketPlayer(source, packet.mSenderSubId)) {
            auto& protector = ArenaProtector::getInstance();
            if ((packet.mAction == PlayerActionType::DropItem && protector.shouldBlockDrop(*player))
                || protector.playerState(*player).inGunsmith || hasTemporaryInventory(*player)) return;
        }
    }
    origin(source, packet);
}

LL_TYPE_INSTANCE_HOOK(
    OpenInventoryHook,
    ll::memory::HookPriority::Normal,
    ServerPlayer,
    &ServerPlayer::$openInventory,
    void
) {
    if (ArenaProtector::getInstance().playerState(*this).inGunsmith || hasTemporaryInventory(*this)) return;
    origin();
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
        if (state.inGunsmith || hasTemporaryInventory(*this)) return;
        // A normal inventory remains available in rooms (direct slot swaps only). Reject
        // any world/actor model regardless of the block name or interaction path used.
        if (state.inRoom && menu->getContainerType() != SharedTypes::Legacy::ContainerType::Inventory) return;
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
    // Admission requires a settled cursor and real container before temporary inventory is issued.
    // Do not let clients drive a separate server-side close/flush path during quarantine.
    if (state.inGunsmith) return;
    if (!state.inRoom && !state.inSetup && !hasTemporaryInventory(*player)) return origin(source, packet);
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
    if (GunsmithSandbox::isTemporaryItem(stack) || (closePlayer && (!source || source == closePlayer))) return nullptr;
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

void removeProtectedBlastBlocks(MutableBlockEvent& event) {
    event.get().visit([](auto& ref) {
        if constexpr (std::same_as<std::remove_cvref_t<decltype(ref.value())>, ExplosionStartedEvent>) {
            auto& blast = ref.value();
            int const dim = static_cast<int>(blast.mDimension.getDimensionId());
            auto& protector = ArenaProtector::getInstance();
            std::erase_if(*blast.mBlocks, [&](BlockPos const& pos) {
                return protector.isProtectedArea(dim, static_cast<float>(pos.x), static_cast<float>(pos.y),
                                                 static_cast<float>(pos.z));
            });
        }
    });
}

LL_TYPE_INSTANCE_HOOK(
    ExplosionBlocksHook,
    ll::memory::HookPriority::Highest,
    BlockEventCoordinator,
    static_cast<CoordinatorResult (BlockEventCoordinator::*)(MutableBlockEvent)>(&BlockEventCoordinator::sendEvent),
    CoordinatorResult,
    MutableBlockEvent event
) {
    if (!ConfigManager::getInstance().get().tacz.blockExplosiveTerrainDamage) return origin(event);
    // The in/out affected set is independent of the source or center of the blast. Prune before
    // handlers see it and after they run (e.g. a script may replace the affected-block set).
    removeProtectedBlastBlocks(event);
    auto const result = origin(event);
    removeProtectedBlastBlocks(event);
    return result;
}

LL_TYPE_INSTANCE_HOOK(
    BulletBlockDestroyHook,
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
    // TaCZ v1.2.0-beta.1 BulletSystem.cpp destroys configured hit blocks with exactly this
    // anonymous no-drop + sound path. The list is operator-configurable, not just vanilla glass.
    // BDS does not provide caller provenance here; an identical anonymous operation is also denied.
    if (!dropResources && sound == BlockDestroySound::Play && isAnonymousBlockChange(ctx)
        && protectedBlock(region, pos)) return false;
    return origin(region, pos, dropResources, ctx, sound);
}

bool blockFirePlacement(BlockSource const& region, BlockPos const& pos, Block const& block,
                        int updateFlags, ActorBlockSyncMessage const* sync, BlockChangeContext const& ctx) {
    auto const& type = block.getTypeName();
    if (protectingExplosion) {
        // Some blast ignition is on the air above an affected block, not the affected block itself.
        return (type == "minecraft:fire" || type == "minecraft:soul_fire") && protectedBlock(region, pos);
    }
    // Pinned TaCZ calls the normal five-argument setter to ignite anonymous ordinary fire in air;
    // the incoming mutation's target, not the bullet hit block, controls protection.
    return type == "minecraft:fire" && updateFlags == 3 && sync == nullptr && isAnonymousBlockChange(ctx)
        && protectedBlock(region, pos) && region.getBlock(pos).isAir();
}

LL_TYPE_INSTANCE_HOOK(
    ProtectedFirePlacementHook,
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
    if (blockFirePlacement(*this, pos, block, updateFlags, sync, ctx)) return false;
    return origin(pos, block, updateFlags, sync, ctx);
}

LL_TYPE_INSTANCE_HOOK(
    ExplosionFirePlacementHook,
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
    if (protectingExplosion && blockFirePlacement(*this, pos, block, updateFlags, sync, ctx)) return false;
    return origin(pos, block, updateFlags, std::move(blockActor), sync, ctx);
}

} // namespace

struct ArenaProtector::Impl {
    bool enabled = false;

    PlayerStateQueryFn   playerQuery;
    ProtectedAreaQueryFn areaQuery;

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
    return st.inRoom || st.inSetup || st.inGunsmith;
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
        install.operator()<OpenInventoryHook>("OpenInventoryHook");
        install.operator()<OpenWorldContainerHook>("OpenWorldContainerHook");
        install.operator()<ContainerCloseHook>("ContainerCloseHook");
        install.operator()<CloseItemSpawnHook>("CloseItemSpawnHook");
        install.operator()<ExplosionProtectHook>("ExplosionProtectHook");
        install.operator()<ExplosionBlocksHook>("ExplosionBlocksHook");
        install.operator()<BulletBlockDestroyHook>("BulletBlockDestroyHook");
        install.operator()<ProtectedFirePlacementHook>("ProtectedFirePlacementHook");
        install.operator()<ExplosionFirePlacementHook>("ExplosionFirePlacementHook");
    } catch (...) {
        disable();
        throw;
    }

    auto& bus = ll::event::EventBus::getInstance();
    mImpl->listeners.reserve(5);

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
            if (st.inRoom || st.inSetup || st.inGunsmith || GunsmithSandbox::isTemporaryItem(ev.itemActor().item())) {
                ev.cancel();
            }
        }
    ));

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerInteractBlockEvent>(
        [this](ll::event::PlayerInteractBlockEvent& ev) {
            auto const st = playerState(ev.self());
            // This catches non-menu item exchanges too (item frames, jukeboxes, pots,
            // chiseled bookshelves, campfires, etc.). Entry has already handled toolbar use.
            if (st.inGunsmith || (st.inRoom && !st.inSetup) || GunsmithSandbox::isTemporaryItem(ev.item())) {
                ev.cancel();
            }
        }, ll::event::EventPriority::Low
    ));

    mImpl->listeners.push_back(bus.emplaceListener<ll::event::PlayerUseItemEvent>(
        [this](ll::event::PlayerUseItemEvent& ev) {
            // Entry's higher priority listener may consume authenticated save/cancel controls;
            // it never needs to permit a vanilla use for the underlying temporary stack.
            if (playerState(ev.self()).inGunsmith || GunsmithSandbox::isTemporaryItem(ev.item())) ev.cancel();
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
