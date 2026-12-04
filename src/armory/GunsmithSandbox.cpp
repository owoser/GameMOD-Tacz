#include "armory/GunsmithSandbox.h"

#include "armory/ArmoryManager.h"
#include "armory/TaczNbtCodec.h"
#include "armory/WhitelistAuditor.h"
#include "core/Config.h"

#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace gamemod_tacz {

namespace {

constexpr int    kSandboxGunSlot        = 0;
constexpr int    kSandboxCancelSlot     = 7;
constexpr int    kSandboxSaveSlot       = 8;
constexpr int    kSandboxMaxAttachments = 25;
constexpr int    kSandboxMaxSlotIndex   = 27;
constexpr uint64_t kTicksPerSecond      = 20ULL;

void clearAllPlayerSlots(Player& player) {
    Inventory& inv = player.getInventory();
    inv.clearInventory(-1);
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Head, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Torso, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Legs, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Feet, ItemStack::EMPTY_ITEM());
    player.setOffhandSlot(ItemStack::EMPTY_ITEM());
    player.refreshInventory();
}

[[nodiscard]] bool isAttachmentWhitelistedForSandbox(
    ArmoryItem const&              att,
    ArmoryItem const&              baseWeapon,
    std::vector<ArmoryItem> const& allArmory
) {
    if (!att.enabled || att.category != ArmoryCategory::Attachment) {
        return false;
    }
    std::string const& attKey = !att.taczEntityId.empty() ? att.taczEntityId : att.id;
    if (att.attachmentSlot.has_value()) {
        return WhitelistAuditor::isAttachmentAllowedForWeapon(attKey, *att.attachmentSlot, baseWeapon, allArmory);
    }
    if (baseWeapon.allowedAttachmentIds.empty()) {
        return true;
    }
    return std::find(baseWeapon.allowedAttachmentIds.begin(), baseWeapon.allowedAttachmentIds.end(), att.id)
               != baseWeapon.allowedAttachmentIds.end()
        || (!att.taczEntityId.empty()
            && std::find(
                   baseWeapon.allowedAttachmentIds.begin(),
                   baseWeapon.allowedAttachmentIds.end(),
                   att.taczEntityId
               ) != baseWeapon.allowedAttachmentIds.end());
}

[[nodiscard]] bool isUtilityActionItem(ItemStackBase const& stack) {
    return TaczNbtCodec::readCustomTag(stack, std::string(TaczNbtCodec::kActionTagKey)).has_value();
}

[[nodiscard]] std::optional<ItemStack> findSandboxGunInPlayer(
    Player const&     player,
    ArmoryItem const& baseWeapon,
    TaczConfig const& taczCfg
) {
    Inventory& inv     = player.getInventory();
    int const  invSize = inv.getContainerSize();

    auto matchesTargetGun = [&](ItemStack const& stack) -> bool {
        if (stack.isNull() || isUtilityActionItem(stack)) {
            return false;
        }
        if (TaczNbtCodec::isTaczGun(stack, taczCfg)) {
            if (baseWeapon.taczEntityId.empty()) {
                return true;
            }
            if (auto meta = TaczNbtCodec::extractGunMeta(stack)) {
                return meta->gunId == baseWeapon.taczEntityId;
            }
        }
        return false;
    };

    // Pass 1: exact TaCZ gun match (check slot 0 first, then rest of inventory, then offhand).
    if (kSandboxGunSlot < invSize && matchesTargetGun(inv.getItem(kSandboxGunSlot))) {
        return inv.getItem(kSandboxGunSlot).clone();
    }
    for (int slot = 0; slot < invSize; ++slot) {
        if (slot == kSandboxGunSlot) {
            continue;
        }
        if (matchesTargetGun(inv.getItem(slot))) {
            return inv.getItem(slot).clone();
        }
    }
    if (ItemStack const& offhand = player.getOffhandSlot(); matchesTargetGun(offhand)) {
        return offhand.clone();
    }

    // Pass 2: non-TaCZ fallback testing item (when baseWeapon has no TaCZ GunId).
    if (baseWeapon.taczEntityId.empty()) {
        auto matchesFallback = [&](ItemStack const& stack) -> bool {
            return !stack.isNull() && !isUtilityActionItem(stack) && !TaczNbtCodec::isTaczAttachment(stack, taczCfg);
        };
        if (kSandboxGunSlot < invSize && matchesFallback(inv.getItem(kSandboxGunSlot))) {
            return inv.getItem(kSandboxGunSlot).clone();
        }
        for (int slot = 0; slot < invSize; ++slot) {
            if (slot == kSandboxGunSlot) {
                continue;
            }
            if (matchesFallback(inv.getItem(slot))) {
                return inv.getItem(slot).clone();
            }
        }
    }

    return std::nullopt;
}

} // namespace

GunsmithSandbox& GunsmithSandbox::getInstance() {
    static GunsmithSandbox instance;
    return instance;
}

bool GunsmithSandbox::isInSandbox(std::string const& uuid) const {
    if (uuid.empty()) {
        return false;
    }
    std::lock_guard lock(mMutex);
    return mSessions.contains(uuid);
}

std::optional<SandboxSession> GunsmithSandbox::getSession(std::string const& uuid) const {
    if (uuid.empty()) {
        return std::nullopt;
    }
    std::lock_guard lock(mMutex);
    auto const      it = mSessions.find(uuid);
    if (it == mSessions.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool GunsmithSandbox::enter(
    Player&      player,
    int          loadoutSlotIndex,
    bool         editingPrimary,
    uint64_t     currentTick,
    std::string& outError
) {
    outError.clear();

    PluginConfig const& cfg = ConfigManager::getInstance().get();
    if (!cfg.loadout.allowGunsmithSandbox) {
        outError = "服务器配置已禁用 3D 改枪沙盒";
        return false;
    }

    std::string const uuid = player.getUuid().asString();
    if (uuid.empty()) {
        outError = "无法获取玩家 UUID";
        return false;
    }
    if (isInSandbox(uuid)) {
        outError = "你当前已经处于改枪沙盒中，请先保存或放弃退出";
        return false;
    }

    auto& armory     = ArmoryManager::getInstance();
    auto  loadoutOpt = armory.getPlayerLoadout(uuid, loadoutSlotIndex);
    if (!loadoutOpt) {
        outError = "自定义方案 #" + std::to_string(loadoutSlotIndex) + " 尚未初始化";
        return false;
    }

    auto const& weaponOpt = editingPrimary ? loadoutOpt->primary : loadoutOpt->secondary;
    if (!weaponOpt || weaponOpt->empty()) {
        outError = editingPrimary ? "该自定义方案尚未选择主武器" : "该自定义方案尚未选择副武器";
        return false;
    }

    auto const                cat           = editingPrimary ? ArmoryCategory::Primary : ArmoryCategory::Secondary;
    std::optional<ArmoryItem> baseWeaponOpt = armory.findItem(weaponOpt->baseArmoryId);
    if (!baseWeaponOpt && !weaponOpt->gunId.empty()) {
        baseWeaponOpt = armory.findItemByTaczEntityId(cat, weaponOpt->gunId);
    }
    if (!baseWeaponOpt) {
        outError = "未在军械库中找到基准武器条目，无法进入改枪沙盒";
        return false;
    }
    if (!baseWeaponOpt->allowModify) {
        outError = "该武器已锁定为不可改造，无法进入改枪沙盒";
        return false;
    }

    std::string const& gunNbt =
        !weaponOpt->bakedItemNbtB64.empty() ? weaponOpt->bakedItemNbtB64 : baseWeaponOpt->rawItemNbtB64;
    auto gunStackOpt = TaczNbtCodec::decodeItemStack(gunNbt);
    if (!gunStackOpt || gunStackOpt->isNull()) {
        outError = "无法解码目标武器 NBT";
        return false;
    }
    gunStackOpt->set(1);
    TaczNbtCodec::markSandboxItem(*gunStackOpt);

    std::vector<ArmoryItem> const allArmory = armory.getAllItems();
    std::vector<ItemStack>        sandboxAttachments;
    sandboxAttachments.reserve(static_cast<size_t>(kSandboxMaxAttachments));

    for (auto const& item : allArmory) {
        if (static_cast<int>(sandboxAttachments.size()) >= kSandboxMaxAttachments) {
            break;
        }
        if (!isAttachmentWhitelistedForSandbox(item, *baseWeaponOpt, allArmory)) {
            continue;
        }
        if (item.rawItemNbtB64.empty()) {
            continue;
        }
        auto attStackOpt = TaczNbtCodec::decodeItemStack(item.rawItemNbtB64);
        if (!attStackOpt || attStackOpt->isNull()) {
            continue;
        }
        attStackOpt->set(1);
        TaczNbtCodec::markSandboxItem(*attStackOpt);
        sandboxAttachments.push_back(std::move(*attStackOpt));
    }

    // Clear player's waiting-area items completely before dispensing sandbox items.
    Inventory& inv = player.getInventory();
    inv.clearInventory(-1);
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Head, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Torso, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Legs, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Feet, ItemStack::EMPTY_ITEM());
    player.setOffhandSlot(ItemStack::EMPTY_ITEM());

    int const invSize = inv.getContainerSize();
    if (kSandboxGunSlot < invSize) {
        inv.setItem(kSandboxGunSlot, *gunStackOpt);
    }

    // Fill slots 1..27 (skipping hotbar slots 7 & 8 reserved for Cancel & Save, up to 25 attachments).
    size_t attIndex = 0;
    for (int slot = 1; slot <= kSandboxMaxSlotIndex && slot < invSize && attIndex < sandboxAttachments.size(); ++slot) {
        if (slot == kSandboxCancelSlot || slot == kSandboxSaveSlot) {
            continue;
        }
        inv.setItem(slot, sandboxAttachments[attIndex++]);
    }

    ItemStack cancelItem = TaczNbtCodec::createTaggedUtilityItem(
        "minecraft:barrier",
        "§c放弃并退出改枪沙盒",
        {"§7点击或输入 /game gunsmith cancel 放弃所有修改"},
        std::string(TaczNbtCodec::kActionTagKey),
        "sandbox_cancel",
        true
    );
    TaczNbtCodec::markSandboxItem(cancelItem);
    if (!cancelItem.isNull() && kSandboxCancelSlot < invSize) {
        inv.setItem(kSandboxCancelSlot, cancelItem);
    }

    ItemStack saveItem = TaczNbtCodec::createTaggedUtilityItem(
        "minecraft:emerald",
        "§a保存并退出改枪沙盒",
        {"§7点击或输入 /game gunsmith save 审核白名单并保存"},
        std::string(TaczNbtCodec::kActionTagKey),
        "sandbox_save",
        true
    );
    TaczNbtCodec::markSandboxItem(saveItem);
    if (!saveItem.isNull() && kSandboxSaveSlot < invSize) {
        inv.setItem(kSandboxSaveSlot, saveItem);
    }

    player.refreshInventory();

    SandboxSession session;
    session.playerUuid       = uuid;
    session.playerName       = player.getRealName();
    session.loadoutSlotIndex = loadoutSlotIndex;
    session.editingPrimary   = editingPrimary;
    session.baseArmoryId     = baseWeaponOpt->id;
    session.startedTick      = currentTick;

    {
        std::lock_guard lock(mMutex);
        mSessions[uuid] = std::move(session);
    }

    return true;
}

bool GunsmithSandbox::saveAndExit(Player& player, std::string& outError) {
    outError.clear();
    std::string const uuid       = player.getUuid().asString();
    auto              sessionOpt = getSession(uuid);
    if (!sessionOpt) {
        outError = "当前未处于改枪沙盒中";
        return false;
    }

    auto& armory        = ArmoryManager::getInstance();
    auto  baseWeaponOpt = armory.findItem(sessionOpt->baseArmoryId);
    if (!baseWeaponOpt) {
        forceAbortByUuid(uuid, &player);
        outError = "基准武器已从军械库移除，已强制退出并清理沙盒";
        return false;
    }

    PluginConfig const& cfg      = ConfigManager::getInstance().get();
    auto                foundGun = findSandboxGunInPlayer(player, *baseWeaponOpt, cfg.tacz);
    if (!foundGun || foundGun->isNull()) {
        outError = "未在背包中找到待保存的改枪武器，请勿移除主武器或选择放弃退出";
        return false;
    }

    auto const allArmory = armory.getAllItems();
    auto       audit = WhitelistAuditor::auditGunStack(
        *foundGun,
        *baseWeaponOpt,
        allArmory,
        cfg.tacz,
        cfg.loadout.strictAttachmentWhitelist
    );
    if (!audit.ok) {
        outError = "白名单审核未通过: " + audit.error;
        return false;
    }

    CustomizedWeaponSpec spec;
    spec.baseArmoryId    = baseWeaponOpt->id;
    spec.gunId           = !audit.meta.gunId.empty() ? audit.meta.gunId : baseWeaponOpt->taczEntityId;
    spec.fireMode        = !audit.meta.fireMode.empty() ? audit.meta.fireMode : std::string("AUTO");
    spec.attachments     = audit.meta.attachmentIds;
    spec.bakedItemNbtB64 = audit.bakedItemNbtB64;

    if (!armory.saveAuditedWeaponToCustomSlot(
            uuid,
            sessionOpt->loadoutSlotIndex,
            sessionOpt->editingPrimary,
            spec,
            outError
        )) {
        return false;
    }

    // Zero-leak guarantee: clear ALL inventory/armor/offhand slots and remove session.
    clearAllPlayerSlots(player);
    {
        std::lock_guard lock(mMutex);
        mSessions.erase(uuid);
    }
    return true;
}

void GunsmithSandbox::cancelAndExit(Player& player) {
    std::string const uuid = player.getUuid().asString();
    clearAllPlayerSlots(player);
    std::lock_guard lock(mMutex);
    mSessions.erase(uuid);
}

void GunsmithSandbox::forceAbortByUuid(std::string const& uuid, Player* onlinePlayer) {
    bool existed = false;
    if (!uuid.empty()) {
        std::lock_guard lock(mMutex);
        existed = (mSessions.erase(uuid) > 0);
    }

    if (onlinePlayer != nullptr) {
        if (existed) {
            clearAllPlayerSlots(*onlinePlayer);
        } else {
            purgeSandboxItems(*onlinePlayer);
        }
    }
}

void GunsmithSandbox::tickTimeouts(
    Level&                              level,
    uint64_t                            currentTick,
    int                                 timeoutSec,
    std::function<void(Player&)> const& onRestored
) {
    if (timeoutSec <= 0) {
        return;
    }
    uint64_t const timeoutTicks = static_cast<uint64_t>(timeoutSec) * kTicksPerSecond;

    std::vector<SandboxSession> expired;
    {
        std::lock_guard lock(mMutex);
        for (auto it = mSessions.begin(); it != mSessions.end();) {
            if (currentTick >= it->second.startedTick && (currentTick - it->second.startedTick) >= timeoutTicks) {
                expired.push_back(std::move(it->second));
                it = mSessions.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (auto const& session : expired) {
        auto parsedUuid = mce::UUID::tryFromString(session.playerUuid);
        if (!parsedUuid) {
            continue;
        }
        Player* player = level.getPlayer(*parsedUuid);
        if (player == nullptr) {
            continue;
        }
        clearAllPlayerSlots(*player);
        player->sendMessage("§e[改枪沙盒] 操作已超时，系统已自动回收临时物品并退出沙盒。");
        if (onRestored) {
            onRestored(*player);
        }
    }
}

void GunsmithSandbox::purgeSandboxItems(Player& player) {
    Inventory& inv     = player.getInventory();
    int const  invSize = inv.getContainerSize();
    bool       changed = false;

    for (int slot = 0; slot < invSize; ++slot) {
        if (TaczNbtCodec::isSandboxItem(inv.getItem(slot))) {
            inv.setItem(slot, ItemStack::EMPTY_ITEM());
            changed = true;
        }
    }

    constexpr std::array<SharedTypes::Legacy::ArmorSlot, 4> kArmorSlots = {
        SharedTypes::Legacy::ArmorSlot::Head,
        SharedTypes::Legacy::ArmorSlot::Torso,
        SharedTypes::Legacy::ArmorSlot::Legs,
        SharedTypes::Legacy::ArmorSlot::Feet,
    };
    for (auto const slot : kArmorSlots) {
        if (TaczNbtCodec::isSandboxItem(player.getArmor(slot))) {
            player.setArmor(slot, ItemStack::EMPTY_ITEM());
            changed = true;
        }
    }

    if (TaczNbtCodec::isSandboxItem(player.getOffhandSlot())) {
        player.setOffhandSlot(ItemStack::EMPTY_ITEM());
        changed = true;
    }

    if (changed) {
        player.refreshInventory();
    }
}

} // namespace gamemod_tacz
