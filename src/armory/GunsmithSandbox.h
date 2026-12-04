#pragma once

#include "armory/LoadoutTypes.h"

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class ItemStackBase;
class Level;
class Player;
struct TaczRefitRequestV1;

namespace gamemod_tacz {

struct TaczConfig;

class GunsmithSandbox {
  public:
    [[nodiscard]] static GunsmithSandbox& getInstance();

    GunsmithSandbox(GunsmithSandbox const&)            = delete;
    GunsmithSandbox& operator=(GunsmithSandbox const&) = delete;
    GunsmithSandbox(GunsmithSandbox&&)                 = delete;
    GunsmithSandbox& operator=(GunsmithSandbox&&)      = delete;

    // Includes closing sessions: keep world/inventory protection active until
    // cleanup is complete.
    [[nodiscard]] bool        isInSandbox(std::string const& uuid) const;
    [[nodiscard]] bool        canEnter(Player const& player, std::string& outError) const;
    [[nodiscard]] static bool isTemporaryItem(ItemStackBase const& item);

    // Read-only allow/deny for authenticated, server-thread managed requests.
    // Never reenter the runtime policy while TaCZ's dispatch lock is held.
    [[nodiscard]] bool allowsNativeRefit(Player const& player, TaczRefitRequestV1 const& request) const noexcept;

    // Call transitions on the server thread. The runtime policy must authenticate
    // and isolate native refit.
    bool enter(Player& player, int loadoutSlotIndex, bool editingPrimary, uint64_t currentTick, std::string& outError);
    bool saveAndExit(Player& player, std::string& outError);
    bool cancelAndExit(Player& player, std::string& outError);

    // For room transitions: scrub, but let the room own its toolbar/outer
    // snapshot.
    bool forceAbortByUuid(std::string const& uuid, Player* onlinePlayer, std::string* outError = nullptr);
    void onPlayerDisconnect(Player& player);
    void tickTimeouts(Level& level, uint64_t currentTick, int timeoutSec);

    // Consume item use for any sandbox session or tagged stray; only issued
    // controls invoke save/cancel.
    bool handleUtilityAction(Player& player, ItemStackBase const& item);

    // Join/crash recovery: remove only sandbox-marked items before general active
    // snapshot recovery.
    static void purgeSandboxItems(Player& player);

  private:
    struct IssuedAttachment {
        std::string    itemToken;
        std::string    attachmentId;
        AttachmentSlot slot;
        bool           virtualOem;
    };

    // Indexes into issuedAttachments; empty list entries are represented by -1.
    static constexpr int kNativeInventorySlots = 36;
    struct IssuedInventory {
        std::array<int, kAttachmentSlotCount>  mounted;
        std::array<int, kNativeInventorySlots> loose;
    };

    struct SandboxSession {
        std::string                   sessionToken;
        std::string                   roomId; // Empty only for a standalone snapshot.
        ArmoryItem                    baseWeapon;
        CustomizedWeaponSpec          originalWeapon;
        std::string                   sourceTemplate;
        std::string                   trustedInitialGun;
        std::vector<IssuedAttachment> issuedAttachments;
        int                           loadoutSlotIndex = 1;
        bool                          editingPrimary   = true;
        uint64_t                      startedTick      = 0;
        bool                          issuedReady      = false;
        bool                          closing          = false;
    };

    GunsmithSandbox()  = default;
    ~GunsmithSandbox() = default;

    [[nodiscard]] std::optional<SandboxSession> getSession(std::string const& uuid) const;
    [[nodiscard]] static bool inspectIssuedInventory(Player const& player, SandboxSession const& session,
                                                     TaczConfig const& cfg, IssuedInventory& out);
    bool                      finishSession(Player& player, bool restoreWaitingToolbar, std::string& outError);

    mutable std::mutex                              mMutex;
    std::unordered_map<std::string, SandboxSession> mSessions;
};

} // namespace gamemod_tacz
