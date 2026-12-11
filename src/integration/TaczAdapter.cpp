#include "integration/TaczAdapter.h"

#include "armory/ArmoryManager.h"
#include "armory/TaczNbtCodec.h"
#include "armory/TaczPackCatalog.h"
#include "core/Config.h"
#include "integration/TaczGateway.h"

#include "mc/world/Container.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/world/level/block/actor/ChestBlockActor.h"
#include "mc/world/level/block/actor/component/IVanillaMainBlockActorComponent.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/dimension/DimensionType.h"

#include <algorithm>
#include <utility>

namespace gamemod_tacz::TaczAdapter {

namespace {

void appendContainerItems(Container const& container, std::vector<ItemStack>& outItems) {
    int const size = container.getContainerSize();
    if (size <= 0) {
        return;
    }
    outItems.reserve(outItems.size() + static_cast<size_t>(size));
    for (int i = 0; i < size; ++i) {
        outItems.push_back(container.getItem(i).clone());
    }
}

} // namespace

bool isTaczLoaded() { return TaczGateway::isTaczLoaded(); }

std::string resolveWeaponDisplayName(Player const& attacker) {
    ItemStack const& held = attacker.getSelectedItem();
    if (held.isNull()) {
        return "空手";
    }

    auto gunId = TaczGateway::getGunId(held);
    if (gunId.empty()) {
        if (auto meta = TaczNbtCodec::extractGunMeta(held)) gunId = std::move(meta->gunId);
    }
    if (!gunId.empty()) {
        auto const& armory = ArmoryManager::getInstance();
        if (auto item = armory.findItemByTaczEntityId(ArmoryCategory::Primary, gunId);
            item && !item->displayName.empty()) {
            return item->displayName;
        }
        if (auto item = armory.findItemByTaczEntityId(ArmoryCategory::Secondary, gunId);
            item && !item->displayName.empty()) {
            return item->displayName;
        }
        if (std::string customName = held.getCustomName(); !customName.empty()) {
            return customName;
        }
        if (auto name = TaczGateway::resolveGunDisplayName(gunId); !name.empty()) return name;
        return gunId;
    }

    if (std::string customName = held.getCustomName(); !customName.empty()) {
        return customName;
    }
    if (std::string descName = held.getDescriptionName(); !descName.empty()) {
        return descName;
    }
    if (std::string typeName = held.getTypeName(); !typeName.empty()) {
        return typeName;
    }
    return "未知武器";
}

AmmoReward resolveMagazineReward(Player const& shooter) {
    ItemStack const& held = shooter.getSelectedItem();
    auto const gunId = TaczGateway::getGunId(held);
    if (!gunId.empty()) {
        auto ammoId = TaczGateway::resolveGunAmmoId(gunId);
        if (!ammoId.empty()) {
            int const rounds = TaczGateway::queryEffectiveMaxAmmo(held);
            int const limit = std::min(64, TaczGateway::resolveAmmoMaxStackSize(ammoId));
            if (rounds > 0 && limit > 0) return {std::move(ammoId), rounds, limit};
        }
    }

    // Keep the verified legacy pack path for lookups unavailable through the SDK.
    auto const meta = TaczNbtCodec::extractGunMeta(held);
    if (!meta) return {};
    std::string error;
    auto const catalog = TaczPackCatalog::runtime(error);
    if (!catalog) return {};
    auto const* gun = catalog->gun(meta->gunId);
    if (!gun) return {};
    auto const& mag = meta->attachmentIds[static_cast<std::size_t>(AttachmentSlot::ExtendedMag)];
    int const rounds = catalog->magazineCapacity(meta->gunId, mag);
    int const limit = std::min(64, catalog->ammoStackLimit(gun->ammoId));
    return rounds > 0 && limit > 0 ? AmmoReward{gun->ammoId, rounds, limit} : AmmoReward{};
}

void giveBonusMagOnKill(Player& killer, AmmoReward const& reward) {
    if (reward.ammoId.empty() || reward.rounds <= 0 || reward.stackLimit <= 0) return;
    auto const& cfg = ConfigManager::getInstance().get().tacz;
    // Do not drop overflow into the arena or keep iterating once the player's
    // inventory is full. The codec is bounded to 64 rounds per physical stack.
    constexpr int kMaxRewardStacks = 36;
    int remaining = reward.rounds;
    for (int i = 0; i < kMaxRewardStacks && remaining > 0; ++i) {
        int const count = std::min({remaining, reward.stackLimit, 64});
        auto ammo = TaczNbtCodec::createAmmoStack(reward.ammoId, count, cfg);
        if (ammo.isNull() || !killer.addAndRefresh(ammo)) return;
        remaining -= count;
    }
}

std::vector<ItemStack> readChestContents(Level& level, BlockLocation const& loc, std::string& outError) {
    outError.clear();
    std::vector<ItemStack> items;

    auto dim = level.getDimension(DimensionType{loc.dimension}).lock();
    if (!dim) {
        outError = "维度未加载或无效: " + std::to_string(loc.dimension);
        return items;
    }

    BlockSource& bs = dim->getBlockSourceFromMainChunkSource();
    BlockActor*  ba = bs.getBlockEntity(BlockPos{loc.x, loc.y, loc.z});
    if (!ba) {
        outError = "目标坐标处没有容器方块实体";
        return items;
    }

    auto*      main      = ba->_getMainComponent();
    Container* container = main ? main->getContainer() : nullptr;
    if (!container) {
        outError = "目标方块实体没有可读取的容器组件";
        return items;
    }

    int const primarySize = container->getContainerSize();
    if (primarySize <= 0) {
        outError = "目标容器容量为空";
        return items;
    }

    appendContainerItems(*container, items);

    // Handle Bedrock double chest pairing (27-slot single half paired with a second ChestBlockActor).
    if (ba->getType() == BlockActorType::Chest && primarySize == 27) {
        auto*            chest  = static_cast<ChestBlockActor*>(ba);
        ChestBlockActor* paired = chest->mLargeChestPaired;
        if (paired != nullptr && paired != chest) {
            auto*      pairedMain      = paired->_getMainComponent();
            Container* pairedContainer = pairedMain ? pairedMain->getContainer() : nullptr;
            if (pairedContainer != nullptr && pairedContainer != container) {
                appendContainerItems(*pairedContainer, items);
            }
        }
    }

    return items;
}

} // namespace gamemod_tacz::TaczAdapter
