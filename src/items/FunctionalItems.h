#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

class ItemStack;
class ItemStackBase;
class Player;

namespace gamemod_tacz {

enum class FunctionalItemKind : std::uint8_t {
    LobbyHub,
    GunsmithKit,
    ArmoryShop,
    AdminPanel,
    TeamSelector,
    LoadoutSelector,
    ReadyToggle,
    HostConsole,
    LeaveRoom,
    WandBounds,
    MarkerGather,
    MarkerRed,
    MarkerBlue,
    MarkerObjective,
    SetupUndo,
    SetupSave,
};

struct FunctionalItemSpec {
    FunctionalItemKind kind;
    std::string_view   itemId;
    std::string_view   labelZh;
    std::string_view   labelEn;
    std::string_view   hintKey;
    std::optional<int> lobbySlot;
    std::optional<int> waitingSlot;
    std::optional<int> inGameSlot;
    std::optional<int> setupSlot;
    bool               opOnly       = false;
    bool               hostOnly     = false;
    bool               confirmOnUse = false;
    std::optional<int> respawnWaitingSlot = std::nullopt;
};

// Throws std::out_of_range for an invalid enum value.
[[nodiscard]] FunctionalItemSpec const& specOf(FunctionalItemKind kind);
[[nodiscard]] std::optional<FunctionalItemKind> identifyFunctionalItem(ItemStackBase const& stack);
[[nodiscard]] bool isFunctionalItem(ItemStackBase const& stack);
[[nodiscard]] bool isFunctionalItemId(std::string_view itemId) noexcept;
[[nodiscard]] bool requiresLeaveConfirmation(FunctionalItemKind kind) noexcept;
[[nodiscard]] ItemStack createFunctionalItemStack(FunctionalItemKind kind, std::string_view locale = "zh_CN");

// Call after state/permission validation and inventory snapshotting. These helpers
// reconcile managed hotbar slots; they do not clear the rest of the inventory.
void equipLobbyHotbar(Player& player, bool isOp);
void equipWaitingHotbar(Player& player, bool isHost, bool isReady);
void equipRespawnWaitingHotbar(Player& player, bool isHost);
void equipInGameUtilitySlots(Player& player, bool isHost);
void equipSetupHotbar(Player& player);

enum class LeaveConfirmPhase : std::uint8_t { Waiting, InGame, Spectating, RespawnWait, Unavailable };
enum class LeaveConfirmAction : std::uint8_t { Ignored, Prompt, Confirmed };

struct LeaveConfirmResult {
    LeaveConfirmAction action     = LeaveConfirmAction::Ignored;
    std::uint64_t      promptId   = 0;
    std::uint64_t      expireTick = 0;
};

// Use on the authoritative server thread. All IDs and phase must come from
// current server state. The companion client only echoes a prompt ID and its choice.
class LeaveConfirmTracker {
public:
    static constexpr std::uint64_t kWindowTicks = 100; // Five seconds at 20 TPS.

    [[nodiscard]] LeaveConfirmResult onUse(
        std::string_view playerUuid, std::string_view roomId, LeaveConfirmPhase phase, std::uint64_t nowTick
    );
    // Consumes a matching active prompt for either choice. Returns true only for confirmation.
    [[nodiscard]] bool onClientResponse(
        std::string_view  playerUuid,
        std::string_view  roomId,
        LeaveConfirmPhase phase,
        std::uint64_t     nowTick,
        std::uint64_t     promptId,
        bool              accepted
    );

    // Integration calls these on state/room/session transitions and server ticks.
    void invalidate(std::string_view playerUuid);
    void pruneExpired(std::uint64_t nowTick);

private:
    struct Pending {
        std::string       roomId;
        LeaveConfirmPhase phase;
        std::uint64_t     startedTick;
        std::uint64_t     expireTick;
        std::uint64_t     promptId;

        [[nodiscard]] bool active(std::uint64_t nowTick) const noexcept;
    };

    std::map<std::string, Pending, std::less<>> mPending;
    std::uint64_t                              mLastPromptId = 0;
};

struct LeaveConfirmPrompt {
    std::string       roomId;
    LeaveConfirmPhase phase;
    std::uint64_t     promptId;
    std::uint64_t     expireTick;
    std::string       title;
    std::string       message;
    std::string       confirmLabel;
    std::string       cancelLabel;
};

using LeaveConfirmNotifier = std::function<void(Player&, LeaveConfirmPrompt const&)>;

// After validating the held beacon and room context, call this on item use.
// First use sends a localized chat hint and optionally opens the companion UI.
// The caller, not the tracker, performs the authoritative leave when Confirmed.
[[nodiscard]] LeaveConfirmAction handleLeaveBeaconUse(
    LeaveConfirmTracker&        tracker,
    Player&                     player,
    std::string_view            roomId,
    LeaveConfirmPhase           phase,
    std::uint64_t               nowTick,
    LeaveConfirmNotifier const& notifyClient = {}
);

} // namespace gamemod_tacz
