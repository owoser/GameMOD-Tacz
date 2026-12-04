#pragma once

#include "armory/LoadoutTypes.h"
#include "core/Types.h"
#include "room/RoomTypes.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class Player;

namespace gamemod_tacz {

// Display helpers shared across UI renderers and device detection
[[nodiscard]] inline std::string_view toDisplayName(ClientDeviceCategory category) noexcept {
    switch (category) {
    case ClientDeviceCategory::Desktop:
        return "桌面端 (PC)";
    case ClientDeviceCategory::Mobile:
        return "移动端 (触屏)";
    case ClientDeviceCategory::Console:
        return "主机端 (手柄)";
    case ClientDeviceCategory::Unknown:
        return "未知终端";
    }
    return "未知终端";
}

[[nodiscard]] inline std::string_view toDisplayName(UiStylePreference pref) noexcept {
    switch (pref) {
    case UiStylePreference::Auto:
        return "自动 (Auto)";
    case UiStylePreference::Chest:
        return "箱子菜单 (Chest)";
    case UiStylePreference::Form:
        return "原生表单 (Form)";
    }
    return "自动 (Auto)";
}

[[nodiscard]] inline std::string_view toDisplayName(EffectiveUiMode mode) noexcept {
    switch (mode) {
    case EffectiveUiMode::Chest:
        return "箱子菜单";
    case EffectiveUiMode::Form:
        return "原生表单";
    }
    return "原生表单";
}

[[nodiscard]] inline std::string_view toDisplayName(RoomState state) noexcept {
    switch (state) {
    case RoomState::Unconfigured:
        return "未配置";
    case RoomState::Waiting:
        return "等待中";
    case RoomState::Preparing:
        return "准备中";
    case RoomState::Countdown:
        return "开局倒计时";
    case RoomState::InGame:
        return "对战中";
    case RoomState::Ending:
        return "结算中";
    case RoomState::Maintenance:
        return "维护中";
    }
    return "未知";
}

struct PlayerUiProfile {
    std::string          uuid;
    UiStylePreference    preference       = UiStylePreference::Auto;
    int                  lastPlatform     = -1;
    ClientDeviceCategory detectedCategory = ClientDeviceCategory::Unknown;
    EffectiveUiMode      effectiveMode    = EffectiveUiMode::Chest;
};

// Pure ViewModels (zero business logic)

struct RoomBrowserEntryVm {
    std::string  roomId;
    std::string  displayName;
    GameModeType mode           = GameModeType::TeamDeathmatch;
    RoomState    state          = RoomState::Waiting;
    int          currentPlayers = 0;
    int          maxPlayers     = 0;
    bool         canJoin        = false;
    std::string  statusTag;
};

struct RoomBrowserVm {
    std::vector<RoomBrowserEntryVm> rooms;
    UiStylePreference               uiPref        = UiStylePreference::Auto;
    EffectiveUiMode                 effectiveMode = EffectiveUiMode::Chest;
    int                             page          = 0;
};

struct WaitingHubVm {
    std::string                  roomId;
    std::string                  roomDisplayName;
    RoomState                    state           = RoomState::Waiting;
    TeamId                       team            = TeamId::None;
    int                          redCount        = 0;
    int                          blueCount       = 0;
    int                          maxPerTeam      = 8;
    bool                         ready           = false;
    int                          readyCount      = 0;
    int                          totalCount      = 0;
    int                          timerSec        = 0;
    std::string                  activeLoadoutName;
    bool                         hasPreviewChest = false;
    std::optional<BlockLocation> previewChestLoc;
    std::string                  previewTitle;
    UiStylePreference            uiPref          = UiStylePreference::Auto;
    EffectiveUiMode              effectiveMode   = EffectiveUiMode::Chest;
    GameModeType                 mode            = GameModeType::TeamDeathmatch;
};

struct TeamSelectVm {
    std::string roomId;
    std::string roomDisplayName;
    TeamId      currentTeam    = TeamId::None;
    int         redCount       = 0;
    int         blueCount      = 0;
    int         maxPerTeam     = 8;
    bool        enforceBalance = true;
};

struct PresetKitVm {
    std::string                  id;
    std::string                  displayName;
    std::string                  description;
    std::string                  iconItemId;
    bool                         isDefault          = false;
    bool                         allowCustomizeBase = true;
    bool                         selected           = false;
    std::optional<BlockLocation> previewChestLoc;
};

struct CustomSlotSummaryVm {
    int               slotIndex       = 1;
    std::string       name;
    bool              configured      = false;
    bool              selected        = false;
    std::string       primaryName;
    std::string       secondaryName;
    int               attachmentCount = 0;
    LoadoutSourceType source          = LoadoutSourceType::FromBareGun;
};

struct LoadoutCenterVm {
    std::string                      activeLoadoutRef;
    std::vector<PresetKitVm>         presets;
    std::vector<CustomSlotSummaryVm> customSlots;
    bool                             isRespawnSwitch = false;
};

struct CustomEditorVm {
    int                                           slotIndex           = 1;
    std::string                                   name;
    LoadoutSourceType                             source              = LoadoutSourceType::FromBareGun;
    std::string                                   baseKitId;
    std::string                                   primaryId;
    std::string                                   primaryName;
    std::string                                   primaryIcon;
    bool                                          primaryModifiable   = false;
    std::array<std::string, kAttachmentSlotCount> primaryAttNames;
    std::string                                   secondaryId;
    std::string                                   secondaryName;
    std::string                                   secondaryIcon;
    bool                                          secondaryModifiable = false;
    std::array<std::string, kAttachmentSlotCount> secondaryAttNames;
    std::string                                   meleeId;
    std::string                                   meleeName;
    std::vector<std::string>                      tacticalNames;
    bool                                          allowGunsmithSandbox = true;
    std::vector<CustomSlotSummaryVm>              allSlots;
};

struct ArmoryPickerItemVm {
    std::string              id;
    std::string              displayName;
    std::string              subCategory;
    std::string              iconItemId;
    std::vector<std::string> lore;
    bool                     isBareGun   = false;
    bool                     allowModify = true;
    bool                     selected    = false;
};

struct ArmoryPickerVm {
    int                             loadoutSlotIndex = 1;
    ArmoryCategory                  category         = ArmoryCategory::Primary;
    bool                            forPrimaryWeapon = true;
    std::string                     title;
    std::vector<ArmoryPickerItemVm> items;
    int                             page             = 0;
};

struct AttachmentPickerVm {
    int                             loadoutSlotIndex = 1;
    bool                            forPrimaryWeapon = true;
    AttachmentSlot                  slot             = AttachmentSlot::Scope;
    std::string                     currentAttachmentId;
    std::string                     weaponDisplayName;
    std::vector<ArmoryPickerItemVm> options;
    int                             page             = 0;
};

struct PlayerSettingsVm {
    UiStylePreference    currentPref      = UiStylePreference::Auto;
    ClientDeviceCategory detectedCategory = ClientDeviceCategory::Unknown;
    EffectiveUiMode      effectiveMode    = EffectiveUiMode::Chest;
    std::string          platformName;
};

struct RoomParamsEditVm {
    std::string roomId;
    std::string displayName;
    int         maxPlayers          = 16;
    int         minPlayers          = 2;
    int         countdownSec        = 10;
    int         waitTimeoutSec      = 120;
    int         targetScore         = 50;
    int         matchDurationSec    = 600;
    int         respawnDelaySec     = 3;
    bool        friendlyFire        = false;
    bool        allowJoinInProgress = true;
    bool        enforceTeamBalance  = true;
};

struct UiActionCallbacks {
    std::function<void(Player&, std::string const& roomId)> onJoinRoom;
    std::function<void(Player&)>                            onQuitRoom;
    std::function<void(Player&, TeamId)>                    onSelectTeam;
    std::function<void(Player&)>                            onToggleReady;
    std::function<void(Player&, int page)>                  onOpenRoomBrowser;
    std::function<void(Player&)>                            onOpenWaitingHub;
    std::function<void(Player&)>                            onOpenTeamSelect;
    std::function<void(Player&, bool isRespawnSwitch)>      onOpenLoadoutCenter;
    std::function<void(Player&, std::string const& kitId, bool isRespawnSwitch)>
                                                            onSelectPresetKit;
    std::function<void(Player&, std::string const& kitId, int targetSlot)>
                                                            onClonePresetToCustom;
    std::function<void(Player&, int slotIndex, bool isRespawnSwitch)>
                                                            onSelectCustomSlotForMatch;
    std::function<void(Player&, int slotIndex)>             onOpenCustomEditor;
    std::function<void(Player&, int slotIndex, ArmoryCategory cat, bool forPrimary, int page)>
                                                            onOpenArmoryPicker;
    std::function<void(Player&, int slotIndex, ArmoryCategory cat, bool forPrimary, std::string const& itemId)>
                                                            onPickArmoryItem;
    std::function<void(Player&, int slotIndex, bool forPrimary, AttachmentSlot slot, int page)>
                                                            onOpenAttachmentPicker;
    std::function<void(Player&, int slotIndex, bool forPrimary, AttachmentSlot slot, std::string const& attachmentId)>
                                                            onPickAttachment;
    std::function<void(Player&, int slotIndex, std::string const& newName)>
                                                            onRenameCustomSlot;
    std::function<void(Player&, int slotIndex, bool forPrimary)>
                                                            onEnterGunsmithSandbox;
    std::function<void(Player&)>                            onOpenSettings;
    std::function<void(Player&, UiStylePreference)>         onChangeUiPreference;
    std::function<void(Player&, RoomParamsEditVm const& updated)>
                                                            onSubmitRoomParamsEdit;
};

} // namespace gamemod_tacz
