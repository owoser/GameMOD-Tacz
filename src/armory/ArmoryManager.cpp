#include "armory/ArmoryManager.h"

#include "armory/TaczNbtCodec.h"
#include "armory/WhitelistAuditor.h"
#include "core/Config.h"
#include "integration/TaczAdapter.h"
#include "storage/JsonStorage.h"
#include "storage/SqliteDb.h"

#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace gamemod_tacz {

namespace {

constexpr size_t kMaxTacticalPerLoadout = 6;
constexpr int    kAmmoRegionStartSlot   = 9;
constexpr int    kAmmoRegionEndSlot     = 17;
constexpr int    kRoundsPerAmmoStack    = 60;

[[nodiscard]] int64_t nowEpochSeconds() noexcept {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

[[nodiscard]] std::optional<int> parseStrictInt(std::string_view text) noexcept {
    if (text.empty()) {
        return std::nullopt;
    }
    int   value = 0;
    auto* begin = text.data();
    auto* end   = text.data() + text.size();
    auto  res   = std::from_chars(begin, end, value);
    if (res.ec != std::errc{} || res.ptr != end) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] std::string sanitizeSlug(std::string_view raw) {
    // Prefer the part after ':' for namespaced IDs (e.g. "tacz:scope_acog" -> "scope_acog").
    if (auto const colon = raw.find(':'); colon != std::string_view::npos && colon + 1 < raw.size()) {
        raw = raw.substr(colon + 1);
    }
    std::string out;
    out.reserve(raw.size());
    for (char const ch : raw) {
        unsigned char const uc = static_cast<unsigned char>(ch);
        if ((uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9') || ch == '_' || ch == '-') {
            out.push_back(ch);
        } else if (uc >= 'A' && uc <= 'Z') {
            out.push_back(static_cast<char>(uc + ('a' - 'A')));
        } else {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.front() == '_') {
        out.erase(out.begin());
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] std::optional<AttachmentSlot> inferAttachmentSlotFromId(std::string_view attId) noexcept {
    auto const lower = detail::toAsciiLower(attId);
    if (lower.empty()) {
        return std::nullopt;
    }
    if (lower.find("scope") != std::string::npos || lower.find("sight") != std::string::npos
        || lower.find("optic") != std::string::npos || lower.find("holo") != std::string::npos
        || lower.find("reflex") != std::string::npos) {
        return AttachmentSlot::Scope;
    }
    if (lower.find("muzzle") != std::string::npos || lower.find("silencer") != std::string::npos
        || lower.find("suppressor") != std::string::npos || lower.find("compensator") != std::string::npos
        || lower.find("brake") != std::string::npos || lower.find("bayonet") != std::string::npos) {
        return AttachmentSlot::Muzzle;
    }
    if (lower.find("stock") != std::string::npos) {
        return AttachmentSlot::Stock;
    }
    if (lower.find("grip") != std::string::npos) {
        return AttachmentSlot::Grip;
    }
    if (lower.find("extended_mag") != std::string::npos || lower.find("ext_mag") != std::string::npos
        || lower.find("_mag") != std::string::npos || lower.find("mag_") != std::string::npos) {
        return AttachmentSlot::ExtendedMag;
    }
    if (lower.find("laser") != std::string::npos) {
        return AttachmentSlot::Laser;
    }
    return std::nullopt;
}

[[nodiscard]] bool hasAnyAttachment(std::array<std::string, kAttachmentSlotCount> const& arr) noexcept {
    for (auto const& id : arr) {
        if (!id.empty()) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool containsString(std::vector<std::string> const& list, std::string const& value) noexcept {
    if (value.empty()) {
        return false;
    }
    return std::find(list.begin(), list.end(), value) != list.end();
}

[[nodiscard]] std::string resolveStackLabel(ItemStack const& stack, std::string const& fallback) {
    if (std::string custom = stack.getCustomName(); !custom.empty()) {
        return custom;
    }
    if (std::string desc = stack.getDescriptionName(); !desc.empty()) {
        return desc;
    }
    return fallback;
}

[[nodiscard]] CustomizedWeaponSpec buildWeaponSpecFromArmoryItem(ArmoryItem const& item) {
    CustomizedWeaponSpec spec;
    spec.baseArmoryId    = item.id;
    spec.gunId           = item.taczEntityId;
    spec.fireMode        = "AUTO";
    spec.bakedItemNbtB64 = item.rawItemNbtB64;

    if (!item.rawItemNbtB64.empty()) {
        if (auto stackOpt = TaczNbtCodec::decodeItemStack(item.rawItemNbtB64); stackOpt && !stackOpt->isNull()) {
            if (auto meta = TaczNbtCodec::extractGunMeta(*stackOpt)) {
                if (!meta->gunId.empty()) {
                    spec.gunId = meta->gunId;
                }
                if (!meta->fireMode.empty()) {
                    spec.fireMode = meta->fireMode;
                }
                spec.attachments = meta->attachmentIds;
            }
        }
    }
    return spec;
}

void clearPlayerEquipment(Player& player) {
    Inventory& inv = player.getInventory();
    inv.clearInventory(-1);
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Head, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Torso, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Legs, ItemStack::EMPTY_ITEM());
    player.setArmor(SharedTypes::Legacy::ArmorSlot::Feet, ItemStack::EMPTY_ITEM());
    player.setOffhandSlot(ItemStack::EMPTY_ITEM());
}

void placeInSlotOrAdd(Inventory& inv, int preferredSlot, ItemStack& stack) {
    if (stack.isNull()) {
        return;
    }
    int const invSize = inv.getContainerSize();
    if (preferredSlot >= 0 && preferredSlot < invSize && inv.getItem(preferredSlot).isNull()) {
        inv.setItem(preferredSlot, stack);
        return;
    }
    inv.add(stack);
}

void placeAmmoItem(Inventory& inv, int& nextAmmoSlot, ItemStack& ammoItem) {
    if (ammoItem.isNull()) {
        return;
    }
    int const invSize = inv.getContainerSize();
    int const maxSlot = std::min(kAmmoRegionEndSlot, invSize - 1);
    while (nextAmmoSlot <= maxSlot && !inv.getItem(nextAmmoSlot).isNull()) {
        ++nextAmmoSlot;
    }
    if (nextAmmoSlot <= maxSlot) {
        inv.setItem(nextAmmoSlot, ammoItem);
        ++nextAmmoSlot;
        return;
    }
    inv.add(ammoItem);
}

} // namespace

ArmoryManager& ArmoryManager::getInstance() {
    static ArmoryManager instance;
    return instance;
}

void ArmoryManager::initialize(std::filesystem::path const& dataDir, SqliteDb* db) {
    {
        std::lock_guard lock(mMutex);
        mDataDir    = dataDir;
        mArmoryPath = dataDir / "armory.json";
        mKitsPath   = dataDir / "kits.json";
        mDb         = db;
    }
    std::string ignoreErr;
    (void)reload(ignoreErr);
}

bool ArmoryManager::reload(std::string& outError) {
    outError.clear();
    std::lock_guard lock(mMutex);

    std::string armoryErr;
    ArmoryData  loadedArmory = JsonStorage::loadArmory(mArmoryPath, &armoryErr);
    if (!armoryErr.empty()) {
        outError = armoryErr;
        return false;
    }

    std::string kitsErr;
    KitsData    loadedKits = JsonStorage::loadKits(mKitsPath, &kitsErr);
    if (!kitsErr.empty()) {
        outError = kitsErr;
        return false;
    }

    mArmory = std::move(loadedArmory);
    mKits   = std::move(loadedKits);
    return true;
}

bool ArmoryManager::saveArmory(std::string* outError) const {
    std::lock_guard lock(mMutex);
    return saveArmoryLocked(outError);
}

bool ArmoryManager::saveKits(std::string* outError) const {
    std::lock_guard lock(mMutex);
    return saveKitsLocked(outError);
}

bool ArmoryManager::saveArmoryLocked(std::string* outError) const {
    if (mArmoryPath.empty()) {
        if (outError) {
            *outError = "ArmoryManager 尚未初始化，无法保存 armory.json";
        }
        return false;
    }
    return JsonStorage::saveArmory(mArmoryPath, mArmory, outError);
}

bool ArmoryManager::saveKitsLocked(std::string* outError) const {
    if (mKitsPath.empty()) {
        if (outError) {
            *outError = "ArmoryManager 尚未初始化，无法保存 kits.json";
        }
        return false;
    }
    return JsonStorage::saveKits(mKitsPath, mKits, outError);
}

std::vector<ArmoryItem> ArmoryManager::getAllItems() const {
    std::lock_guard lock(mMutex);
    return mArmory.items;
}

std::optional<ArmoryItem> ArmoryManager::findItemLocked(std::string const& id) const {
    if (id.empty()) {
        return std::nullopt;
    }
    for (auto const& item : mArmory.items) {
        if (item.id == id) {
            return item;
        }
    }
    return std::nullopt;
}

std::optional<ArmoryItem> ArmoryManager::findItem(std::string const& id) const {
    std::lock_guard lock(mMutex);
    return findItemLocked(id);
}

std::optional<ArmoryItem>
ArmoryManager::findItemByTaczEntityIdLocked(ArmoryCategory cat, std::string const& taczId) const {
    if (taczId.empty()) {
        return std::nullopt;
    }
    for (auto const& item : mArmory.items) {
        if (item.category == cat && item.taczEntityId == taczId) {
            return item;
        }
    }
    return std::nullopt;
}

std::optional<ArmoryItem> ArmoryManager::findItemByTaczEntityId(ArmoryCategory cat, std::string const& taczId) const {
    std::lock_guard lock(mMutex);
    return findItemByTaczEntityIdLocked(cat, taczId);
}

std::vector<ArmoryItem> ArmoryManager::getEnabledItems(ArmoryCategory cat) const {
    std::lock_guard         lock(mMutex);
    std::vector<ArmoryItem> result;
    for (auto const& item : mArmory.items) {
        if (item.enabled && item.category == cat) {
            result.push_back(item);
        }
    }
    return result;
}

std::vector<ArmoryItem>
ArmoryManager::getAttachmentsForSlot(AttachmentSlot slot, std::string const& baseWeaponId) const {
    std::lock_guard           lock(mMutex);
    std::optional<ArmoryItem> baseWeapon = baseWeaponId.empty() ? std::nullopt : findItemLocked(baseWeaponId);

    std::vector<ArmoryItem> result;
    for (auto const& item : mArmory.items) {
        if (!item.enabled || item.category != ArmoryCategory::Attachment) {
            continue;
        }
        if (item.attachmentSlot.has_value() && *item.attachmentSlot != slot) {
            continue;
        }
        if (baseWeapon && !baseWeapon->allowedAttachmentIds.empty()) {
            bool const allowed = containsString(baseWeapon->allowedAttachmentIds, item.id)
                              || containsString(baseWeapon->allowedAttachmentIds, item.taczEntityId);
            if (!allowed) {
                continue;
            }
        }
        result.push_back(item);
    }
    return result;
}

std::vector<PresetKit> ArmoryManager::getAllKits() const {
    std::lock_guard lock(mMutex);
    return mKits.kits;
}

std::vector<PresetKit> ArmoryManager::getEnabledKits() const {
    std::lock_guard        lock(mMutex);
    std::vector<PresetKit> result;
    for (auto const& kit : mKits.kits) {
        if (kit.enabled) {
            result.push_back(kit);
        }
    }
    return result;
}

std::optional<PresetKit> ArmoryManager::findKitLocked(std::string const& id) const {
    if (id.empty()) {
        return std::nullopt;
    }
    for (auto const& kit : mKits.kits) {
        if (kit.id == id) {
            return kit;
        }
    }
    return std::nullopt;
}

std::optional<PresetKit> ArmoryManager::findKit(std::string const& id) const {
    std::lock_guard lock(mMutex);
    return findKitLocked(id);
}

std::optional<PresetKit> ArmoryManager::getDefaultKitLocked() const {
    for (auto const& kit : mKits.kits) {
        if (kit.enabled && kit.isDefault) {
            return kit;
        }
    }
    for (auto const& kit : mKits.kits) {
        if (kit.enabled) {
            return kit;
        }
    }
    return std::nullopt;
}

std::optional<PresetKit> ArmoryManager::getDefaultKit() const {
    std::lock_guard lock(mMutex);
    return getDefaultKitLocked();
}

std::string ArmoryManager::matchArmoryIdForStackLocked(ItemStack const& stack) const {
    if (stack.isNull()) {
        return {};
    }
    if (auto gunMeta = TaczNbtCodec::extractGunMeta(stack); gunMeta && !gunMeta->gunId.empty()) {
        if (auto item = findItemByTaczEntityIdLocked(ArmoryCategory::Primary, gunMeta->gunId)) {
            return item->id;
        }
        if (auto item = findItemByTaczEntityIdLocked(ArmoryCategory::Secondary, gunMeta->gunId)) {
            return item->id;
        }
    }
    if (auto attId = TaczNbtCodec::extractAttachmentId(stack); attId && !attId->empty()) {
        if (auto item = findItemByTaczEntityIdLocked(ArmoryCategory::Attachment, *attId)) {
            return item->id;
        }
    }
    std::string const encoded = TaczNbtCodec::encodeItemStack(stack);
    if (!encoded.empty()) {
        for (auto const& item : mArmory.items) {
            if (item.rawItemNbtB64 == encoded) {
                return item.id;
            }
        }
    }
    std::string const typeLower = detail::toAsciiLower(stack.getTypeName());
    for (auto const& item : mArmory.items) {
        if ((item.category == ArmoryCategory::Melee || item.category == ArmoryCategory::Tactical)
            && detail::toAsciiLower(item.iconItemId) == typeLower) {
            return item.id;
        }
    }
    return {};
}

bool ArmoryManager::addItemFromStack(
    ItemStack const&              stack,
    ArmoryCategory                cat,
    std::string const&            id,
    std::string const&            displayName,
    bool                          isBareGun,
    bool                          allowModify,
    std::optional<AttachmentSlot> attSlot,
    std::string const&            ammoIdHint,
    std::string&                  outError
) {
    outError.clear();
    if (stack.isNull()) {
        outError = "物品为空，无法上架到军械库";
        return false;
    }
    if (id.empty()) {
        outError = "军械库物品 ID 不能为空";
        return false;
    }

    ItemStack cleanStack = stack.clone();
    TaczNbtCodec::clearSandboxMarker(cleanStack);
    std::string const encoded = TaczNbtCodec::encodeItemStack(cleanStack);
    if (encoded.empty()) {
        outError = "序列化物品 NBT 失败";
        return false;
    }

    ArmoryItem item;
    item.id            = id;
    item.category      = cat;
    item.displayName   = !displayName.empty() ? displayName : resolveStackLabel(cleanStack, id);
    item.iconItemId    = cleanStack.getTypeName().empty() ? std::string("minecraft:iron_horse_armor")
                                                          : cleanStack.getTypeName();
    item.lore          = cleanStack.getCustomLore();
    item.isBareGun     = isBareGun;
    item.allowModify   = allowModify;
    item.attachmentSlot = attSlot;
    item.defaultAmmoId = ammoIdHint;
    if (cat == ArmoryCategory::Primary) {
        item.defaultAmmoStacks = 3;
    } else if (cat == ArmoryCategory::Secondary) {
        item.defaultAmmoStacks = 2;
    } else {
        item.defaultAmmoStacks = 0;
    }
    item.rawItemNbtB64 = encoded;
    item.enabled       = true;

    if (cat == ArmoryCategory::Attachment) {
        if (auto attId = TaczNbtCodec::extractAttachmentId(cleanStack)) {
            item.taczEntityId = *attId;
        }
        if (!item.attachmentSlot.has_value()) {
            item.attachmentSlot = inferAttachmentSlotFromId(item.taczEntityId.empty() ? id : item.taczEntityId);
        }
    } else if (auto gunMeta = TaczNbtCodec::extractGunMeta(cleanStack)) {
        item.taczEntityId = gunMeta->gunId;
    }

    std::lock_guard lock(mMutex);
    auto            it = std::find_if(mArmory.items.begin(), mArmory.items.end(), [&](ArmoryItem const& existing) {
        return existing.id == id;
    });
    if (it != mArmory.items.end()) {
        // Preserve administrator-configured subCategory & allowedAttachmentIds on update.
        if (item.subCategory.empty()) {
            item.subCategory = it->subCategory;
        }
        if (item.allowedAttachmentIds.empty()) {
            item.allowedAttachmentIds = it->allowedAttachmentIds;
        }
        if (item.defaultAmmoId.empty()) {
            item.defaultAmmoId = it->defaultAmmoId;
        }
        *it = std::move(item);
    } else {
        mArmory.items.push_back(std::move(item));
    }

    return saveArmoryLocked(&outError);
}

bool ArmoryManager::removeItem(std::string const& id, std::string& outError) {
    outError.clear();
    if (id.empty()) {
        outError = "军械库物品 ID 不能为空";
        return false;
    }

    std::lock_guard lock(mMutex);
    auto const      oldSize = mArmory.items.size();
    std::erase_if(mArmory.items, [&](ArmoryItem const& item) { return item.id == id; });
    if (mArmory.items.size() == oldSize) {
        outError = "军械库中未找到物品: " + id;
        return false;
    }
    return saveArmoryLocked(&outError);
}

int ArmoryManager::importChestToArmory(
    Level&                        level,
    BlockLocation const&          chestLoc,
    ArmoryCategory                cat,
    std::optional<AttachmentSlot> defaultSlot,
    std::vector<std::string>&     outImportedIds,
    std::string&                  outError
) {
    outImportedIds.clear();
    outError.clear();

    auto chestItems = TaczAdapter::readChestContents(level, chestLoc, outError);
    if (!outError.empty()) {
        return 0;
    }

    TaczConfig const&               taczCfg = ConfigManager::getInstance().get().tacz;
    std::unordered_set<std::string> seenBatchKeys;
    int                             importedCount = 0;

    std::lock_guard lock(mMutex);

    for (size_t idx = 0; idx < chestItems.size(); ++idx) {
        ItemStack const& raw = chestItems[idx];
        if (raw.isNull()) {
            continue;
        }
        if (TaczNbtCodec::isSandboxItem(raw)
            || TaczNbtCodec::readCustomTag(raw, std::string(TaczNbtCodec::kActionTagKey)).has_value()) {
            continue;
        }
        // Skip loose ammo / ammo boxes when importing guns or attachments.
        if (cat != ArmoryCategory::Tactical
            && (TaczNbtCodec::isTaczAmmo(raw, taczCfg) || TaczNbtCodec::isTaczAmmoBox(raw, taczCfg))) {
            continue;
        }

        ItemStack cleanStack = raw.clone();
        TaczNbtCodec::clearSandboxMarker(cleanStack);
        std::string const encoded = TaczNbtCodec::encodeItemStack(cleanStack);
        if (encoded.empty()) {
            continue;
        }

        std::string                   taczEntityId;
        bool                          isBareGun = false;
        std::optional<AttachmentSlot> slot      = defaultSlot;

        if (cat == ArmoryCategory::Attachment) {
            if (auto attId = TaczNbtCodec::extractAttachmentId(cleanStack)) {
                taczEntityId = *attId;
            }
            if (!slot.has_value()) {
                slot = inferAttachmentSlotFromId(taczEntityId);
            }
        } else if (auto gunMeta = TaczNbtCodec::extractGunMeta(cleanStack)) {
            taczEntityId = gunMeta->gunId;
            isBareGun    = (cat == ArmoryCategory::Primary || cat == ArmoryCategory::Secondary)
                        && !hasAnyAttachment(gunMeta->attachmentIds);
        }

        std::string const batchKey = !taczEntityId.empty() ? taczEntityId : encoded;
        if (!seenBatchKeys.insert(batchKey).second) {
            continue;
        }

        std::string baseSlug = sanitizeSlug(!taczEntityId.empty() ? taczEntityId : cleanStack.getTypeName());
        if (baseSlug.empty()) {
            baseSlug = std::string(toString(cat)) + "_" + std::to_string(idx);
        }

        // Reuse existing item ID if same category & same taczEntityId; otherwise ensure unique ID.
        std::string finalId = baseSlug;
        auto        existingIt = mArmory.items.end();
        if (!taczEntityId.empty()) {
            existingIt = std::find_if(mArmory.items.begin(), mArmory.items.end(), [&](ArmoryItem const& it) {
                return it.category == cat && it.taczEntityId == taczEntityId;
            });
        }
        if (existingIt != mArmory.items.end()) {
            finalId = existingIt->id;
        } else {
            int suffix = 2;
            while (findItemLocked(finalId).has_value()) {
                finalId = baseSlug + "_" + std::to_string(suffix++);
            }
        }

        ArmoryItem entry;
        entry.id             = finalId;
        entry.category       = cat;
        entry.displayName    = resolveStackLabel(cleanStack, !taczEntityId.empty() ? taczEntityId : finalId);
        entry.iconItemId     = cleanStack.getTypeName().empty() ? std::string("minecraft:iron_horse_armor")
                                                                : cleanStack.getTypeName();
        entry.lore           = cleanStack.getCustomLore();
        entry.isBareGun      = isBareGun;
        entry.allowModify    = true;
        entry.attachmentSlot = slot;
        entry.taczEntityId   = taczEntityId;
        entry.defaultAmmoStacks =
            (cat == ArmoryCategory::Primary) ? 3 : (cat == ArmoryCategory::Secondary ? 2 : 0);
        entry.rawItemNbtB64 = encoded;
        entry.enabled       = true;

        if (existingIt != mArmory.items.end()) {
            entry.subCategory          = existingIt->subCategory;
            entry.defaultAmmoId        = existingIt->defaultAmmoId;
            entry.allowedAttachmentIds = existingIt->allowedAttachmentIds;
            *existingIt                = std::move(entry);
        } else {
            mArmory.items.push_back(std::move(entry));
        }

        outImportedIds.push_back(finalId);
        ++importedCount;
    }

    if (importedCount == 0) {
        outError = "箱子中没有找到可导入的有效物品";
        return 0;
    }

    if (!saveArmoryLocked(&outError)) {
        return 0;
    }
    return importedCount;
}

bool ArmoryManager::upsertKitLocked(
    std::string const&           kitId,
    std::string const&           displayName,
    bool                         isDefault,
    std::vector<KitSlotItem>     items,
    std::string const&           iconItemId,
    std::optional<BlockLocation> previewChestLoc,
    std::string&                 outError
) {
    if (kitId.empty()) {
        outError = "套装 ID 不能为空";
        return false;
    }
    if (items.empty()) {
        outError = "套装物品列表为空";
        return false;
    }

    if (isDefault) {
        for (auto& existing : mKits.kits) {
            existing.isDefault = false;
        }
    }

    auto it = std::find_if(mKits.kits.begin(), mKits.kits.end(), [&](PresetKit const& kit) { return kit.id == kitId; });
    if (it != mKits.kits.end()) {
        it->displayName = !displayName.empty() ? displayName : kitId;
        it->isDefault   = isDefault;
        it->items       = std::move(items);
        if (!iconItemId.empty()) {
            it->iconItemId = iconItemId;
        }
        if (previewChestLoc.has_value()) {
            it->previewChestLoc = previewChestLoc;
        }
        it->enabled = true;
    } else {
        PresetKit kit;
        kit.id                 = kitId;
        kit.displayName        = !displayName.empty() ? displayName : kitId;
        kit.iconItemId         = !iconItemId.empty() ? iconItemId : std::string("minecraft:iron_chestplate");
        kit.isDefault          = isDefault;
        kit.allowCustomizeBase = true;
        kit.items              = std::move(items);
        kit.previewChestLoc    = previewChestLoc;
        kit.enabled            = true;
        mKits.kits.push_back(std::move(kit));
    }

    return saveKitsLocked(&outError);
}

bool ArmoryManager::createOrUpdateKitFromInventory(
    Player const&      op,
    std::string const& kitId,
    std::string const& displayName,
    bool               isDefault,
    std::string&       outError
) {
    outError.clear();
    if (kitId.empty()) {
        outError = "套装 ID 不能为空";
        return false;
    }

    Inventory& inv     = op.getInventory();
    int const  invSize = inv.getContainerSize();

    std::lock_guard          lock(mMutex);
    std::vector<KitSlotItem> kitItems;
    std::string              iconItemId;

    for (int slot = 0; slot < invSize; ++slot) {
        ItemStack const& st = inv.getItem(slot);
        if (st.isNull()) {
            continue;
        }
        if (TaczNbtCodec::isSandboxItem(st)
            || TaczNbtCodec::readCustomTag(st, std::string(TaczNbtCodec::kActionTagKey)).has_value()) {
            continue;
        }
        std::string encoded = TaczNbtCodec::encodeItemStack(st);
        if (encoded.empty()) {
            continue;
        }
        if (iconItemId.empty()) {
            iconItemId = st.getTypeName();
        }
        KitSlotItem entry;
        entry.hotbarSlot    = slot;
        entry.rawItemNbtB64 = std::move(encoded);
        entry.armoryItemId  = matchArmoryIdForStackLocked(st);
        kitItems.push_back(std::move(entry));
    }

    if (kitItems.empty()) {
        outError = "当前背包中没有可保存为套装的物品";
        return false;
    }

    return upsertKitLocked(kitId, displayName, isDefault, std::move(kitItems), iconItemId, std::nullopt, outError);
}

bool ArmoryManager::createOrUpdateKitFromChest(
    Level&               level,
    BlockLocation const& chestLoc,
    std::string const&   kitId,
    std::string const&   displayName,
    bool                 isDefault,
    std::string&         outError
) {
    outError.clear();
    if (kitId.empty()) {
        outError = "套装 ID 不能为空";
        return false;
    }

    auto chestItems = TaczAdapter::readChestContents(level, chestLoc, outError);
    if (!outError.empty()) {
        return false;
    }

    std::lock_guard          lock(mMutex);
    std::vector<KitSlotItem> kitItems;
    std::string              iconItemId;

    for (size_t i = 0; i < chestItems.size(); ++i) {
        ItemStack const& st = chestItems[i];
        if (st.isNull()) {
            continue;
        }
        if (TaczNbtCodec::isSandboxItem(st)
            || TaczNbtCodec::readCustomTag(st, std::string(TaczNbtCodec::kActionTagKey)).has_value()) {
            continue;
        }
        std::string encoded = TaczNbtCodec::encodeItemStack(st);
        if (encoded.empty()) {
            continue;
        }
        if (iconItemId.empty()) {
            iconItemId = st.getTypeName();
        }
        KitSlotItem entry;
        entry.hotbarSlot    = static_cast<int>(i);
        entry.rawItemNbtB64 = std::move(encoded);
        entry.armoryItemId  = matchArmoryIdForStackLocked(st);
        kitItems.push_back(std::move(entry));
    }

    if (kitItems.empty()) {
        outError = "目标箱子中没有可保存为套装的物品";
        return false;
    }

    return upsertKitLocked(kitId, displayName, isDefault, std::move(kitItems), iconItemId, chestLoc, outError);
}

bool ArmoryManager::deleteKit(std::string const& kitId, std::string& outError) {
    outError.clear();
    if (kitId.empty()) {
        outError = "套装 ID 不能为空";
        return false;
    }

    std::lock_guard lock(mMutex);
    auto const      oldSize = mKits.kits.size();
    std::erase_if(mKits.kits, [&](PresetKit const& kit) { return kit.id == kitId; });
    if (mKits.kits.size() == oldSize) {
        outError = "未找到预设套装: " + kitId;
        return false;
    }
    return saveKitsLocked(&outError);
}

bool ArmoryManager::checkDbAndSlot(std::string const& uuid, int slotIndex, std::string& outError) const {
    if (mDb == nullptr || !mDb->isOpen()) {
        outError = "数据库未初始化或未打开";
        return false;
    }
    if (uuid.empty()) {
        outError = "玩家 UUID 不能为空";
        return false;
    }
    int const maxSlots = std::max(1, ConfigManager::getInstance().get().loadout.maxCustomSlotsPerPlayer);
    if (slotIndex < 1 || slotIndex > maxSlots) {
        outError = "自定义方案槽位越界，有效范围: 1~" + std::to_string(maxSlots);
        return false;
    }
    return true;
}

std::vector<PlayerCustomLoadout> ArmoryManager::getPlayerLoadouts(std::string const& uuid) const {
    if (mDb == nullptr || !mDb->isOpen() || uuid.empty()) {
        return {};
    }
    return mDb->getAllLoadouts(uuid);
}

std::optional<PlayerCustomLoadout> ArmoryManager::getPlayerLoadout(std::string const& uuid, int slotIndex) const {
    std::string ignoreErr;
    if (!checkDbAndSlot(uuid, slotIndex, ignoreErr)) {
        return std::nullopt;
    }
    return mDb->getLoadout(uuid, slotIndex);
}

bool ArmoryManager::clonePresetToCustomSlot(
    std::string const& uuid,
    int                slotIndex,
    std::string const& kitId,
    std::string const& customName,
    std::string&       outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }

    std::optional<PresetKit> kitOpt;
    std::vector<ArmoryItem>  armorySnapshot;
    {
        std::lock_guard lock(mMutex);
        kitOpt         = findKitLocked(kitId);
        armorySnapshot = mArmory.items;
    }

    if (!kitOpt || !kitOpt->enabled) {
        outError = "预设套装不存在或已禁用: " + kitId;
        return false;
    }
    if (!kitOpt->allowCustomizeBase) {
        outError = "该预设套装不允许作为自定义二次改造起点";
        return false;
    }

    auto findInSnapshot = [&](std::string const& id) -> ArmoryItem const* {
        if (id.empty()) {
            return nullptr;
        }
        for (auto const& it : armorySnapshot) {
            if (it.id == id) {
                return &it;
            }
        }
        return nullptr;
    };

    auto findByTaczId = [&](ArmoryCategory cat, std::string const& taczId) -> ArmoryItem const* {
        if (taczId.empty()) {
            return nullptr;
        }
        for (auto const& it : armorySnapshot) {
            if (it.category == cat && it.taczEntityId == taczId) {
                return &it;
            }
        }
        return nullptr;
    };

    TaczConfig const&   taczCfg = ConfigManager::getInstance().get().tacz;
    PlayerCustomLoadout loadout;
    loadout.uuid           = uuid;
    loadout.slotIndex      = slotIndex;
    loadout.name           = !customName.empty() ? customName : (kitOpt->displayName + " 改造");
    loadout.source         = LoadoutSourceType::FromPresetClone;
    loadout.baseKitId      = kitOpt->id;
    loadout.updatedAtEpoch = nowEpochSeconds();

    for (auto const& slotItem : kitOpt->items) {
        ArmoryItem const* matched = findInSnapshot(slotItem.armoryItemId);
        auto              stackOpt = TaczNbtCodec::decodeItemStack(slotItem.rawItemNbtB64);

        if (stackOpt && !stackOpt->isNull()) {
            if (TaczNbtCodec::isTaczAmmo(*stackOpt, taczCfg) || TaczNbtCodec::isTaczAmmoBox(*stackOpt, taczCfg)) {
                continue;
            }
            if (auto gunMeta = TaczNbtCodec::extractGunMeta(*stackOpt)) {
                if (!matched) {
                    matched = findByTaczId(ArmoryCategory::Primary, gunMeta->gunId);
                    if (!matched) {
                        matched = findByTaczId(ArmoryCategory::Secondary, gunMeta->gunId);
                    }
                }
                CustomizedWeaponSpec spec;
                spec.baseArmoryId    = matched ? matched->id : slotItem.armoryItemId;
                spec.gunId           = gunMeta->gunId;
                spec.fireMode        = !gunMeta->fireMode.empty() ? gunMeta->fireMode : std::string("AUTO");
                spec.attachments     = gunMeta->attachmentIds;
                spec.bakedItemNbtB64 = slotItem.rawItemNbtB64;

                bool const preferSecondary = matched && matched->category == ArmoryCategory::Secondary;
                if (preferSecondary && !loadout.secondary.has_value()) {
                    loadout.secondary = std::move(spec);
                } else if (!loadout.primary.has_value()) {
                    loadout.primary = std::move(spec);
                } else if (!loadout.secondary.has_value()) {
                    loadout.secondary = std::move(spec);
                }
                continue;
            }
        }

        if (matched != nullptr) {
            if (matched->category == ArmoryCategory::Primary && !loadout.primary.has_value()) {
                CustomizedWeaponSpec spec = buildWeaponSpecFromArmoryItem(*matched);
                if (!slotItem.rawItemNbtB64.empty()) {
                    spec.bakedItemNbtB64 = slotItem.rawItemNbtB64;
                }
                loadout.primary = std::move(spec);
            } else if (matched->category == ArmoryCategory::Secondary && !loadout.secondary.has_value()) {
                CustomizedWeaponSpec spec = buildWeaponSpecFromArmoryItem(*matched);
                if (!slotItem.rawItemNbtB64.empty()) {
                    spec.bakedItemNbtB64 = slotItem.rawItemNbtB64;
                }
                loadout.secondary = std::move(spec);
            } else if (matched->category == ArmoryCategory::Melee && loadout.meleeArmoryId.empty()) {
                loadout.meleeArmoryId = matched->id;
            } else if (matched->category == ArmoryCategory::Tactical
                       && loadout.tacticalArmoryIds.size() < kMaxTacticalPerLoadout) {
                loadout.tacticalArmoryIds.push_back(matched->id);
            }
        }
    }

    if (!mDb->upsertLoadout(loadout)) {
        outError = "保存自定义配装到数据库失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool ArmoryManager::initBareGunCustomSlot(
    std::string const& uuid,
    int                slotIndex,
    std::string const& primaryArmoryId,
    std::string const& customName,
    std::string&       outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }

    auto weaponOpt = findItem(primaryArmoryId);
    if (!weaponOpt || !weaponOpt->enabled || weaponOpt->category != ArmoryCategory::Primary) {
        outError = "未找到已启用的主武器: " + primaryArmoryId;
        return false;
    }

    PlayerCustomLoadout loadout;
    loadout.uuid           = uuid;
    loadout.slotIndex      = slotIndex;
    loadout.name           = !customName.empty() ? customName : ("自定义-" + weaponOpt->displayName);
    loadout.source         = LoadoutSourceType::FromBareGun;
    loadout.primary        = buildWeaponSpecFromArmoryItem(*weaponOpt);
    loadout.updatedAtEpoch = nowEpochSeconds();

    if (!mDb->upsertLoadout(loadout)) {
        outError = "保存自定义配装到数据库失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool ArmoryManager::setCustomSlotWeapon(
    std::string const& uuid,
    int                slotIndex,
    bool               isPrimary,
    std::string const& armoryItemId,
    std::string&       outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }

    auto                existingOpt = mDb->getLoadout(uuid, slotIndex);
    PlayerCustomLoadout loadout;
    if (existingOpt.has_value()) {
        loadout = std::move(*existingOpt);
    } else {
        loadout.uuid      = uuid;
        loadout.slotIndex = slotIndex;
        loadout.name      = "自定义方案 #" + std::to_string(slotIndex);
        loadout.source    = LoadoutSourceType::FromBareGun;
    }

    if (armoryItemId.empty()) {
        if (isPrimary) {
            loadout.primary.reset();
        } else {
            loadout.secondary.reset();
        }
    } else {
        auto const expectedCat = isPrimary ? ArmoryCategory::Primary : ArmoryCategory::Secondary;
        auto       itemOpt     = findItem(armoryItemId);
        if (!itemOpt || !itemOpt->enabled || itemOpt->category != expectedCat) {
            outError = "军械库中不存在该" + std::string(toDisplayName(expectedCat)) + ": " + armoryItemId;
            return false;
        }
        CustomizedWeaponSpec spec = buildWeaponSpecFromArmoryItem(*itemOpt);
        if (isPrimary) {
            loadout.primary = std::move(spec);
        } else {
            loadout.secondary = std::move(spec);
        }
    }

    loadout.updatedAtEpoch = nowEpochSeconds();
    if (!mDb->upsertLoadout(loadout)) {
        outError = "更新武器配置失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool ArmoryManager::setCustomSlotAttachment(
    std::string const& uuid,
    int                slotIndex,
    bool               isPrimary,
    AttachmentSlot     slot,
    std::string const& attachmentArmoryOrTaczId,
    std::string&       outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }
    if (slot == AttachmentSlot::Count) {
        outError = "无效的配件槽位";
        return false;
    }

    auto loadoutOpt = mDb->getLoadout(uuid, slotIndex);
    if (!loadoutOpt) {
        outError = "自定义方案槽位为空，请先选择基础武器或克隆预设套装";
        return false;
    }

    auto& targetWeaponOpt = isPrimary ? loadoutOpt->primary : loadoutOpt->secondary;
    if (!targetWeaponOpt || targetWeaponOpt->empty()) {
        outError = isPrimary ? "该方案尚未装备主武器" : "该方案尚未装备副武器";
        return false;
    }

    std::vector<ArmoryItem>   armorySnapshot;
    std::optional<ArmoryItem> baseWeaponOpt;
    {
        std::lock_guard lock(mMutex);
        armorySnapshot = mArmory.items;
        baseWeaponOpt  = findItemLocked(targetWeaponOpt->baseArmoryId);
        if (!baseWeaponOpt && !targetWeaponOpt->gunId.empty()) {
            baseWeaponOpt = findItemByTaczEntityIdLocked(
                isPrimary ? ArmoryCategory::Primary : ArmoryCategory::Secondary,
                targetWeaponOpt->gunId
            );
        }
    }

    if (baseWeaponOpt && !baseWeaponOpt->allowModify) {
        outError = "该武器已锁定为不可改造，无法更换配件";
        return false;
    }

    std::string canonicalAttId;
    if (!attachmentArmoryOrTaczId.empty()) {
        ArmoryItem const* matchedAtt = nullptr;
        for (auto const& item : armorySnapshot) {
            if (!item.enabled || item.category != ArmoryCategory::Attachment) {
                continue;
            }
            if (item.id == attachmentArmoryOrTaczId || item.taczEntityId == attachmentArmoryOrTaczId) {
                matchedAtt = &item;
                break;
            }
        }
        if (matchedAtt == nullptr) {
            outError = "配件不存在或已禁用: " + attachmentArmoryOrTaczId;
            return false;
        }
        if (matchedAtt->attachmentSlot.has_value() && *matchedAtt->attachmentSlot != slot) {
            outError = "配件槽位不匹配，该配件属于: " + std::string(toDisplayName(*matchedAtt->attachmentSlot));
            return false;
        }

        canonicalAttId = !matchedAtt->taczEntityId.empty() ? matchedAtt->taczEntityId : matchedAtt->id;
        if (baseWeaponOpt && ConfigManager::getInstance().get().loadout.strictAttachmentWhitelist) {
            if (!WhitelistAuditor::isAttachmentAllowedForWeapon(canonicalAttId, slot, *baseWeaponOpt, armorySnapshot)) {
                outError = "该武器不允许装配配件: " + matchedAtt->displayName;
                return false;
            }
        }
    }

    auto newAttachments                     = targetWeaponOpt->attachments;
    newAttachments[static_cast<size_t>(slot)] = canonicalAttId;

    std::string const& baseNbt =
        (baseWeaponOpt && !baseWeaponOpt->rawItemNbtB64.empty()) ? baseWeaponOpt->rawItemNbtB64
                                                                 : targetWeaponOpt->bakedItemNbtB64;
    auto composedOpt = TaczNbtCodec::composeCustomizedGun(
        baseNbt,
        newAttachments,
        armorySnapshot,
        targetWeaponOpt->fireMode,
        outError
    );
    if (!composedOpt) {
        return false;
    }

    targetWeaponOpt->attachments     = newAttachments;
    targetWeaponOpt->bakedItemNbtB64 = *composedOpt;
    if (auto decoded = TaczNbtCodec::decodeItemStack(*composedOpt)) {
        if (auto meta = TaczNbtCodec::extractGunMeta(*decoded)) {
            if (!meta->gunId.empty()) {
                targetWeaponOpt->gunId = meta->gunId;
            }
            if (!meta->fireMode.empty()) {
                targetWeaponOpt->fireMode = meta->fireMode;
            }
            targetWeaponOpt->attachments = meta->attachmentIds;
        }
    }

    loadoutOpt->updatedAtEpoch = nowEpochSeconds();
    if (!mDb->upsertLoadout(*loadoutOpt)) {
        outError = "保存配件修改失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool ArmoryManager::setCustomSlotMelee(
    std::string const& uuid,
    int                slotIndex,
    std::string const& meleeArmoryId,
    std::string&       outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }

    auto loadoutOpt = mDb->getLoadout(uuid, slotIndex);
    if (!loadoutOpt) {
        outError = "自定义方案槽位为空";
        return false;
    }

    if (!meleeArmoryId.empty()) {
        auto itemOpt = findItem(meleeArmoryId);
        if (!itemOpt || !itemOpt->enabled || itemOpt->category != ArmoryCategory::Melee) {
            outError = "军械库中不存在该近战武器: " + meleeArmoryId;
            return false;
        }
    }

    loadoutOpt->meleeArmoryId  = meleeArmoryId;
    loadoutOpt->updatedAtEpoch = nowEpochSeconds();
    if (!mDb->upsertLoadout(*loadoutOpt)) {
        outError = "更新近战武器失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool ArmoryManager::toggleCustomSlotTactical(
    std::string const& uuid,
    int                slotIndex,
    std::string const& tacticalArmoryId,
    std::string&       outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }
    if (tacticalArmoryId.empty()) {
        outError = "战术装备 ID 不能为空";
        return false;
    }

    auto loadoutOpt = mDb->getLoadout(uuid, slotIndex);
    if (!loadoutOpt) {
        outError = "自定义方案槽位为空";
        return false;
    }

    auto& list = loadoutOpt->tacticalArmoryIds;
    auto  it   = std::find(list.begin(), list.end(), tacticalArmoryId);
    if (it != list.end()) {
        list.erase(it);
    } else {
        auto itemOpt = findItem(tacticalArmoryId);
        if (!itemOpt || !itemOpt->enabled || itemOpt->category != ArmoryCategory::Tactical) {
            outError = "军械库中不存在该战术装备: " + tacticalArmoryId;
            return false;
        }
        if (list.size() >= kMaxTacticalPerLoadout) {
            outError = "战术装备已达上限 (" + std::to_string(kMaxTacticalPerLoadout) + " 个)";
            return false;
        }
        list.push_back(tacticalArmoryId);
    }

    loadoutOpt->updatedAtEpoch = nowEpochSeconds();
    if (!mDb->upsertLoadout(*loadoutOpt)) {
        outError = "更新战术装备失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool ArmoryManager::renameCustomSlot(
    std::string const& uuid,
    int                slotIndex,
    std::string const& newName,
    std::string&       outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }
    if (newName.empty()) {
        outError = "方案名称不能为空";
        return false;
    }
    if (newName.size() > 64) {
        outError = "方案名称过长 (最多 64 字节)";
        return false;
    }

    auto loadoutOpt = mDb->getLoadout(uuid, slotIndex);
    if (!loadoutOpt) {
        outError = "自定义方案槽位为空";
        return false;
    }

    loadoutOpt->name           = newName;
    loadoutOpt->updatedAtEpoch = nowEpochSeconds();
    if (!mDb->upsertLoadout(*loadoutOpt)) {
        outError = "重命名方案失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool ArmoryManager::saveAuditedWeaponToCustomSlot(
    std::string const&          uuid,
    int                         slotIndex,
    bool                        isPrimary,
    CustomizedWeaponSpec const& spec,
    std::string&                outError
) {
    outError.clear();
    if (!checkDbAndSlot(uuid, slotIndex, outError)) {
        return false;
    }

    auto                existingOpt = mDb->getLoadout(uuid, slotIndex);
    PlayerCustomLoadout loadout;
    if (existingOpt.has_value()) {
        loadout = std::move(*existingOpt);
    } else {
        loadout.uuid      = uuid;
        loadout.slotIndex = slotIndex;
        loadout.name      = "自定义方案 #" + std::to_string(slotIndex);
        loadout.source    = LoadoutSourceType::FromBareGun;
    }

    if (isPrimary) {
        loadout.primary = spec;
    } else {
        loadout.secondary = spec;
    }
    loadout.updatedAtEpoch = nowEpochSeconds();

    if (!mDb->upsertLoadout(loadout)) {
        outError = "保存审核后武器配置失败: " + mDb->lastError();
        return false;
    }
    return true;
}

std::string ArmoryManager::resolveDefaultLoadoutRef() const {
    auto defKit = getDefaultKit();
    if (!defKit) {
        return {};
    }
    return "kit:" + defKit->id;
}

std::string ArmoryManager::getLoadoutDisplayName(std::string const& uuid, std::string const& loadoutRef) const {
    std::string effective = loadoutRef.empty() ? resolveDefaultLoadoutRef() : loadoutRef;
    if (effective.empty()) {
        return "未选择配装";
    }

    if (effective.starts_with("kit:")) {
        std::string const kitId = effective.substr(4);
        if (auto kit = findKit(kitId)) {
            return !kit->displayName.empty() ? kit->displayName : kit->id;
        }
        return kitId;
    }

    if (effective.starts_with("custom:")) {
        auto const slotOpt = parseStrictInt(std::string_view(effective).substr(7));
        if (slotOpt) {
            if (auto loadout = getPlayerLoadout(uuid, *slotOpt)) {
                return !loadout->name.empty() ? loadout->name : ("自定义方案 #" + std::to_string(*slotOpt));
            }
            return "自定义方案 #" + std::to_string(*slotOpt);
        }
    }

    return effective;
}

bool ArmoryManager::equipLoadoutToPlayer(
    Player&            player,
    std::string const& loadoutRef,
    TeamId             team,
    bool               equipTeamArmor,
    bool               autoProvideAmmo,
    std::string&       outError
) const {
    outError.clear();

    // Always clear previous inventory, armor, and offhand before dispensing match equipment.
    clearPlayerEquipment(player);

    Inventory&        inv     = player.getInventory();
    TaczConfig const& taczCfg = ConfigManager::getInstance().get().tacz;

    std::vector<ArmoryItem> armorySnapshot;
    std::vector<PresetKit>  kitsSnapshot;
    {
        std::lock_guard lock(mMutex);
        armorySnapshot = mArmory.items;
        kitsSnapshot   = mKits.kits;
    }

    auto findArmoryById = [&](std::string const& id) -> ArmoryItem const* {
        if (id.empty()) {
            return nullptr;
        }
        for (auto const& it : armorySnapshot) {
            if (it.id == id) {
                return &it;
            }
        }
        return nullptr;
    };

    auto findArmoryByGunId = [&](std::string const& gunId) -> ArmoryItem const* {
        if (gunId.empty()) {
            return nullptr;
        }
        for (auto const& it : armorySnapshot) {
            if ((it.category == ArmoryCategory::Primary || it.category == ArmoryCategory::Secondary)
                && it.taczEntityId == gunId) {
                return &it;
            }
        }
        return nullptr;
    };

    auto findKitById = [&](std::string const& id) -> PresetKit const* {
        for (auto const& kit : kitsSnapshot) {
            if (kit.enabled && kit.id == id) {
                return &kit;
            }
        }
        return nullptr;
    };

    auto findDefaultKit = [&]() -> PresetKit const* {
        for (auto const& kit : kitsSnapshot) {
            if (kit.enabled && kit.isDefault) {
                return &kit;
            }
        }
        for (auto const& kit : kitsSnapshot) {
            if (kit.enabled) {
                return &kit;
            }
        }
        return nullptr;
    };

    std::unordered_map<std::string, int> ammoRequirements;
    std::unordered_set<std::string>      existingAmmoIds;

    auto recordWeaponAmmo = [&](ArmoryItem const* weaponItem) {
        if (weaponItem == nullptr || weaponItem->defaultAmmoId.empty()) {
            return;
        }
        int const stacks = std::max(1, weaponItem->defaultAmmoStacks);
        ammoRequirements[weaponItem->defaultAmmoId] += stacks;
    };

    auto dispensePresetKit = [&](PresetKit const& kit) {
        for (auto const& slotItem : kit.items) {
            auto stackOpt = TaczNbtCodec::decodeItemStack(slotItem.rawItemNbtB64);
            if (!stackOpt || stackOpt->isNull()) {
                continue;
            }
            TaczNbtCodec::clearSandboxMarker(*stackOpt);

            if (TaczNbtCodec::isTaczAmmo(*stackOpt, taczCfg) || TaczNbtCodec::isTaczAmmoBox(*stackOpt, taczCfg)) {
                if (auto ammoId = TaczNbtCodec::extractAmmoId(*stackOpt)) {
                    existingAmmoIds.insert(*ammoId);
                }
            } else if (auto gunMeta = TaczNbtCodec::extractGunMeta(*stackOpt)) {
                ArmoryItem const* weapon = findArmoryById(slotItem.armoryItemId);
                if (!weapon) {
                    weapon = findArmoryByGunId(gunMeta->gunId);
                }
                recordWeaponAmmo(weapon);
            }

            placeInSlotOrAdd(inv, slotItem.hotbarSlot, *stackOpt);
        }
    };

    auto dispenseCustomLoadout = [&](PlayerCustomLoadout const& loadout) {
        auto dispenseWeaponSpec = [&](std::optional<CustomizedWeaponSpec> const& specOpt, int slot) {
            if (!specOpt || specOpt->empty()) {
                return;
            }
            ArmoryItem const* baseWeapon = findArmoryById(specOpt->baseArmoryId);
            if (!baseWeapon && !specOpt->gunId.empty()) {
                baseWeapon = findArmoryByGunId(specOpt->gunId);
            }

            std::string const& nbt =
                !specOpt->bakedItemNbtB64.empty() ? specOpt->bakedItemNbtB64
                                                  : (baseWeapon ? baseWeapon->rawItemNbtB64 : std::string{});
            auto stackOpt = TaczNbtCodec::decodeItemStack(nbt);
            if (!stackOpt || stackOpt->isNull()) {
                return;
            }
            TaczNbtCodec::clearSandboxMarker(*stackOpt);
            placeInSlotOrAdd(inv, slot, *stackOpt);

            if (!baseWeapon) {
                if (auto gunMeta = TaczNbtCodec::extractGunMeta(*stackOpt)) {
                    baseWeapon = findArmoryByGunId(gunMeta->gunId);
                }
            }
            recordWeaponAmmo(baseWeapon);
        };

        dispenseWeaponSpec(loadout.primary, 0);
        dispenseWeaponSpec(loadout.secondary, 1);

        if (!loadout.meleeArmoryId.empty()) {
            if (ArmoryItem const* melee = findArmoryById(loadout.meleeArmoryId);
                melee && melee->enabled && !melee->rawItemNbtB64.empty()) {
                if (auto stackOpt = TaczNbtCodec::decodeItemStack(melee->rawItemNbtB64);
                    stackOpt && !stackOpt->isNull()) {
                    TaczNbtCodec::clearSandboxMarker(*stackOpt);
                    placeInSlotOrAdd(inv, 2, *stackOpt);
                }
            }
        }

        int tacticalSlot = 3;
        for (auto const& tacId : loadout.tacticalArmoryIds) {
            ArmoryItem const* tac = findArmoryById(tacId);
            if (!tac || !tac->enabled || tac->rawItemNbtB64.empty()) {
                continue;
            }
            if (auto stackOpt = TaczNbtCodec::decodeItemStack(tac->rawItemNbtB64); stackOpt && !stackOpt->isNull()) {
                TaczNbtCodec::clearSandboxMarker(*stackOpt);
                if (tacticalSlot <= 8) {
                    placeInSlotOrAdd(inv, tacticalSlot, *stackOpt);
                    ++tacticalSlot;
                } else {
                    inv.add(*stackOpt);
                }
            }
        }
    };

    bool        dispensed = false;
    std::string effective = loadoutRef.empty() ? resolveDefaultLoadoutRef() : loadoutRef;

    if (effective.starts_with("custom:")) {
        auto const slotOpt = parseStrictInt(std::string_view(effective).substr(7));
        if (slotOpt) {
            auto const uuid = player.getUuid().asString();
            if (auto customOpt = getPlayerLoadout(uuid, *slotOpt)) {
                dispenseCustomLoadout(*customOpt);
                dispensed = true;
            }
        }
    } else if (effective.starts_with("kit:")) {
        if (PresetKit const* kit = findKitById(effective.substr(4))) {
            dispensePresetKit(*kit);
            dispensed = true;
        }
    }

    // Fallback to default kit so players never enter combat empty-handed if their ref was removed.
    if (!dispensed) {
        if (PresetKit const* defKit = findDefaultKit()) {
            dispensePresetKit(*defKit);
            dispensed = true;
        } else {
            outError = "未找到可用的配装或默认预设套装";
        }
    }

    if (dispensed && autoProvideAmmo) {
        int nextAmmoSlot = kAmmoRegionStartSlot;
        for (auto const& [ammoId, stacks] : ammoRequirements) {
            if (ammoId.empty() || existingAmmoIds.contains(ammoId)) {
                continue;
            }
            int const totalRounds = std::max(1, stacks) * kRoundsPerAmmoStack;
            ItemStack ammoBox =
                TaczNbtCodec::createAmmoBox(ammoId, totalRounds, taczCfg.defaultAmmoBoxLevel, taczCfg);
            if (!ammoBox.isNull()) {
                placeAmmoItem(inv, nextAmmoSlot, ammoBox);
            } else {
                int const stackCount = std::clamp(stacks, 1, 6);
                for (int s = 0; s < stackCount; ++s) {
                    ItemStack ammoStack = TaczNbtCodec::createAmmoStack(ammoId, kRoundsPerAmmoStack, taczCfg);
                    if (ammoStack.isNull()) {
                        break;
                    }
                    placeAmmoItem(inv, nextAmmoSlot, ammoStack);
                }
            }
        }
    }

    if (equipTeamArmor && (team == TeamId::Red || team == TeamId::Blue)) {
        ItemStack helmet = TaczNbtCodec::createTeamHelmet(team);
        if (!helmet.isNull()) {
            player.setArmor(SharedTypes::Legacy::ArmorSlot::Head, helmet);
        }
    }

    player.refreshInventory();
    return dispensed;
}

} // namespace gamemod_tacz
