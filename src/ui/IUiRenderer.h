#pragma once

#include "ui/UiTypes.h"

class Player;

namespace gamemod_tacz {

class IUiRenderer {
public:
    virtual ~IUiRenderer() = default;

    virtual void showRoomBrowser(Player& player, RoomBrowserVm const& vm)           = 0;
    virtual void showWaitingHub(Player& player, WaitingHubVm const& vm)             = 0;
    virtual void showTeamSelect(Player& player, TeamSelectVm const& vm)             = 0;
    virtual void showLoadoutCenter(Player& player, LoadoutCenterVm const& vm)       = 0;
    virtual void showCustomEditor(Player& player, CustomEditorVm const& vm)         = 0;
    virtual void showArmoryPicker(Player& player, ArmoryPickerVm const& vm)         = 0;
    virtual void showAttachmentPicker(Player& player, AttachmentPickerVm const& vm) = 0;
    virtual void showSettingsMenu(Player& player, PlayerSettingsVm const& vm)       = 0;
    virtual void closeForPlayer(Player& player)                                     = 0;

    virtual void showRespawnLoadoutQuickSwitch(Player& player, LoadoutCenterVm const& vm) {
        LoadoutCenterVm copy = vm;
        copy.isRespawnSwitch = true;
        showLoadoutCenter(player, copy);
    }
};

} // namespace gamemod_tacz
