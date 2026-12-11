#pragma once

#include "armory/LoadoutTypes.h"
#include "core/Types.h"
#include "economy/EconomyTypes.h"
#include "room/RoomTypes.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class ItemStack;
class Level;
class Player;

namespace gamemod_tacz {

class SqliteDb;
[[nodiscard]] std::string_view resolveShopTaczEntityId(std::string_view itemId, std::vector<ArmoryItem> const& rows);

namespace armory_access {

[[nodiscard]] constexpr bool isWeapon(ArmoryCategory category) {
    return category == ArmoryCategory::Primary || category == ArmoryCategory::Secondary;
}

// Inject the pure identity resolver so L0 can test the policy without linking the native armory.
[[nodiscard]] inline bool productMatchesIdentity(economy::ShopItem const& product, ArmoryItem const& row,
                                                 auto const& resolveEntityId) {
    bool const categoryMatches = isWeapon(row.category)
        ? product.category == economy::ShopCategory::Primary || product.category == economy::ShopCategory::Secondary
        : economy::toString(product.category) == toString(row.category);
    return product.permanent && categoryMatches && (product.itemId == row.id
        || (!row.taczEntityId.empty() && resolveEntityId(product.itemId) == row.taczEntityId));
}

[[nodiscard]] inline bool productMatchesEnabled(economy::ShopItem const& product, ArmoryItem const& row,
                                                auto const& resolveEntityId) {
    return product.enabled && productMatchesIdentity(product, row, resolveEntityId);
}

[[nodiscard]] inline bool hasPermanentOwnership(ArmoryItem const& row, economy::ShopCatalog const& shop,
                                                auto const& owned, auto const& resolveEntityId) {
    if (owned.contains(row.id) || (!row.taczEntityId.empty() && owned.contains(row.taczEntityId))) return true;
    // Disabled SKUs still identify permanent purchases; taking a SKU down must not revoke those purchases.
    return std::ranges::any_of(shop.items, [&](auto const& product) {
        return owned.contains(product.itemId) && productMatchesIdentity(product, row, resolveEntityId);
    });
}

[[nodiscard]] inline economy::ShopItem const* resolveProduct(economy::ShopCatalog const& shop, ArmoryItem const& row,
                                                             auto const& resolveEntityId) {
    auto const it = std::ranges::find_if(shop.items, [&](auto const& product) {
        return productMatchesEnabled(product, row, resolveEntityId);
    });
    return it == shop.items.end() ? nullptr : &*it;
}

[[nodiscard]] constexpr bool isFreeProduct(economy::ShopItem const& product) {
    return product.price == 0 && product.prerequisiteItemId.empty();
}

[[nodiscard]] inline bool isListedFreeInShop(ArmoryItem const& row, economy::ShopCatalog const& shop,
                                             auto const& resolveEntityId) {
    return std::ranges::any_of(shop.items, [&](auto const& product) {
        return isFreeProduct(product) && productMatchesEnabled(product, row, resolveEntityId);
    });
}

[[nodiscard]] inline bool unlocked(ArmoryItem const& row, economy::ShopCatalog const& shop, auto const& owned,
                                   auto const& resolveEntityId, auto const& hasLegacyWeaponUnlock) {
    if (!row.enabled) return false;
    if (hasPermanentOwnership(row, shop, owned, resolveEntityId)) return true;
    if (isListedFreeInShop(row, shop, resolveEntityId)) return true;
    return isWeapon(row.category) && row.requiredKills > 0 && hasLegacyWeaponUnlock(row.id);
}

} // namespace armory_access

class ArmoryManager {
public:
    [[nodiscard]] static ArmoryManager& getInstance();

    ArmoryManager(ArmoryManager const&)            = delete;
    ArmoryManager& operator=(ArmoryManager const&) = delete;
    ArmoryManager(ArmoryManager&&)                 = delete;
    ArmoryManager& operator=(ArmoryManager&&)      = delete;

    void initialize(std::filesystem::path const& dataDir, SqliteDb* db);
    bool reload(std::string& outError);
    bool saveArmory(std::string* outError = nullptr) const;
    bool saveKits(std::string* outError = nullptr) const;

    // Armory & PresetKit queries
    [[nodiscard]] std::vector<ArmoryItem>   getAllItems() const;
    [[nodiscard]] std::optional<ArmoryItem> findItem(std::string const& id) const;
    [[nodiscard]] std::optional<ArmoryItem>
    findItemByTaczEntityId(ArmoryCategory cat, std::string const& taczId) const;
    [[nodiscard]] std::vector<ArmoryItem>   getEnabledItems(ArmoryCategory cat) const;
    // trustedTemplateB64 must come from an administrator-controlled preset, not a player-owned baked stack.
    [[nodiscard]] std::vector<ArmoryItem> getAttachmentsForSlot(
        AttachmentSlot slot, std::string const& baseWeaponId = "", std::string const& trustedTemplateB64 = ""
    ) const;
    [[nodiscard]] std::string trustedGunTemplateForLoadout(
        PlayerCustomLoadout const& loadout, bool primary
    ) const;

    [[nodiscard]] std::vector<PresetKit>   getAllKits() const;
    [[nodiscard]] std::vector<PresetKit>   getEnabledKits() const;
    [[nodiscard]] std::optional<PresetKit> findKit(std::string const& id) const;
    [[nodiscard]] std::optional<PresetKit> getDefaultKit() const;

    // Admin management operations
    bool addItemFromStack(
        ItemStack const&              stack,
        ArmoryCategory                cat,
        std::string const&            id,
        std::string const&            displayName,
        bool                          isBareGun,
        bool                          allowModify,
        std::optional<AttachmentSlot> attSlot,
        std::string const&            ammoIdHint,
        std::string&                  outError
    );

    [[nodiscard]] static bool resolveAutoCategory(ItemStack const& stack, std::optional<ArmoryCategory>& outCategory,
                                                  std::optional<AttachmentSlot>& outSlot, std::string& outError);
    [[nodiscard]] static std::string displayLabel(ArmoryItem const& item);
    void addShopTaczIdentities(nlohmann::json& catalog) const;
    [[nodiscard]] bool ensureShopArmoryBacked(economy::ShopCatalog const& catalog, std::string& error);
    bool setItemCategory(std::string const& id, ArmoryCategory newCat, std::string& outError);
    bool removeItem(std::string const& id, std::string& outError);
    bool setWeaponUnlockPrice(std::string const& id, int price, std::string& outError);

    int importChestToArmory(
        Level&                        level,
        BlockLocation const&          chestLoc,
        std::optional<ArmoryCategory>  category, // nullopt: classify each TaCZ stack independently
        std::optional<AttachmentSlot> defaultSlot,
        std::vector<std::string>&     outImportedIds,
        std::string&                  outError
    );

    bool createOrUpdateKitFromHand(
        Player const&      op,
        std::string const& kitId,
        std::string const& displayName,
        bool               isDefault,
        std::string&       outError
    );

    bool createOrUpdateKitFromInventory(
        Player const&      op,
        std::string const& kitId,
        std::string const& displayName,
        bool               isDefault,
        std::string&       outError
    );

    bool createOrUpdateKitFromChest(
        Level&               level,
        BlockLocation const& chestLoc,
        std::string const&   kitId,
        std::string const&   displayName,
        bool                 isDefault,
        std::string&         outError
    );

    bool deleteKit(std::string const& kitId, std::string& outError);

    // Player custom loadout operations (persisted in SqliteDb)
    [[nodiscard]] std::vector<PlayerCustomLoadout>   getPlayerLoadouts(std::string const& uuid) const;
    [[nodiscard]] std::optional<PlayerCustomLoadout> getPlayerLoadout(std::string const& uuid, int slotIndex) const;

    bool clonePresetToCustomSlot(
        std::string const& uuid,
        int                slotIndex,
        std::string const& kitId,
        std::string const& customName,
        std::string&       outError
    );

    bool initBareGunCustomSlot(
        std::string const& uuid,
        int                slotIndex,
        std::string const& primaryArmoryId,
        std::string const& customName,
        std::string&       outError
    );

    bool setCustomSlotWeapon(
        std::string const& uuid,
        int                slotIndex,
        bool               isPrimary,
        std::string const& armoryItemId,
        std::string&       outError
    );

    bool setCustomSlotAttachment(
        std::string const& uuid,
        int                slotIndex,
        bool               isPrimary,
        AttachmentSlot     slot,
        std::string const& attachmentArmoryOrTaczId,
        std::string&       outError
    );

    bool setCustomSlotMelee(
        std::string const& uuid,
        int                slotIndex,
        std::string const& meleeArmoryId,
        std::string&       outError
    );

    bool toggleCustomSlotTactical(
        std::string const& uuid,
        int                slotIndex,
        std::string const& tacticalArmoryId,
        std::string&       outError
    );

    bool renameCustomSlot(
        std::string const& uuid,
        int                slotIndex,
        std::string const& newName,
        std::string&       outError
    );

    // Policy for enabled armory rows at custom match issuance. Invoked without the armory mutex.
    // An empty predicate restores the legacy WeaponProgression/enabled-only fallback.
    using ItemAccessPredicate = std::function<bool(std::string_view uuid, ArmoryItem const& item)>;
    void setItemAccessPredicate(ItemAccessPredicate predicate);

    // Match equipment dispensing
    [[nodiscard]] std::string resolveDefaultLoadoutRef() const;
    [[nodiscard]] std::string
    getLoadoutDisplayName(std::string const& uuid, std::string const& loadoutRef) const;

    bool equipLoadoutToPlayer(
        Player&            player,
        std::string const& loadoutRef,
        TeamId             team,
        bool               equipTeamArmor,
        bool               autoProvideAmmo,
        std::string&       outError
    ) const;

private:
    ArmoryManager()  = default;
    ~ArmoryManager() = default;

    [[nodiscard]] bool checkDbAndSlot(std::string const& uuid, int slotIndex, std::string& outError) const;
    [[nodiscard]] bool saveArmoryLocked(std::string* outError = nullptr) const;
    [[nodiscard]] bool saveKitsLocked(std::string* outError = nullptr) const;
    [[nodiscard]] std::optional<ArmoryItem> findItemLocked(std::string const& id) const;
    [[nodiscard]] std::optional<ArmoryItem>
    findItemByTaczEntityIdLocked(ArmoryCategory cat, std::string const& taczId) const;
    [[nodiscard]] std::optional<PresetKit> findKitLocked(std::string const& id) const;
    [[nodiscard]] std::optional<PresetKit> getDefaultKitLocked() const;
    [[nodiscard]] std::string              matchArmoryIdForStackLocked(ItemStack const& stack) const;
    [[nodiscard]] bool upsertKitLocked(
        std::string const&           kitId,
        std::string const&           displayName,
        bool                         isDefault,
        std::vector<KitSlotItem>     items,
        std::string const&           iconItemId,
        std::optional<BlockLocation> previewChestLoc,
        std::string&                 outError
    );

    mutable std::mutex    mMutex;
    std::filesystem::path mDataDir;
    std::filesystem::path mArmoryPath;
    std::filesystem::path mKitsPath;
    SqliteDb*             mDb = nullptr;
    ArmoryData            mArmory;
    KitsData              mKits;
    ItemAccessPredicate   mItemAccessPredicate;
};

} // namespace gamemod_tacz
