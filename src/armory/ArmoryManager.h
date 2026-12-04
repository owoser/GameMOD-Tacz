#pragma once

#include "armory/LoadoutTypes.h"
#include "core/Types.h"
#include "room/RoomTypes.h"

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class ItemStack;
class Level;
class Player;

namespace gamemod_tacz {

class SqliteDb;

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
    [[nodiscard]] bool refitCapabilityAvailable(std::string& outReason) const;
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

    bool removeItem(std::string const& id, std::string& outError);
    bool setWeaponUnlockPrice(std::string const& id, int price, std::string& outError);

    int importChestToArmory(
        Level&                        level,
        BlockLocation const&          chestLoc,
        ArmoryCategory                cat,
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

    bool saveAuditedWeaponToCustomSlot(
        std::string const&          uuid,
        int                         slotIndex,
        bool                        isPrimary,
        CustomizedWeaponSpec const& spec,
        std::string&                outError
    );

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
};

} // namespace gamemod_tacz
