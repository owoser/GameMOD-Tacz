#pragma once

#include "ui/ChestUiRenderer.h"
#include "ui/FormUiRenderer.h"
#include "ui/UiTypes.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

class Player;

namespace gamemod_tacz {

class UiRouter {
public:
    static UiRouter& getInstance();

    UiRouter(UiRouter const&)            = delete;
    UiRouter& operator=(UiRouter const&) = delete;
    UiRouter(UiRouter&&)                 = delete;
    UiRouter& operator=(UiRouter&&)      = delete;

    void initialize();
    void shutdown();

    void                                                   setCallbacks(UiActionCallbacks callbacks);
    [[nodiscard]] std::shared_ptr<UiActionCallbacks const> getCallbacks() const;

    [[nodiscard]] EffectiveUiMode effectiveModeFor(Player const& player) const;

    void showRoomBrowser(Player& player, RoomBrowserVm const& vm);
    void showWaitingHub(Player& player, WaitingHubVm const& vm);
    void showTeamSelect(Player& player, TeamSelectVm const& vm);
    void showLoadoutCenter(Player& player, LoadoutCenterVm const& vm);
    void showRespawnLoadoutQuickSwitch(Player& player, LoadoutCenterVm const& vm);
    void showCustomEditor(Player& player, CustomEditorVm const& vm);
    void showArmoryPicker(Player& player, ArmoryPickerVm const& vm);
    void showAttachmentPicker(Player& player, AttachmentPickerVm const& vm);
    void showSettingsMenu(Player& player, PlayerSettingsVm const& vm);

    // Always rendered as native CustomForm (text input / sliders / toggles)
    void showCustomRenameForm(Player& player, int slotIndex, std::string const& currentName);
    void showRoomParamsForm(Player& player, RoomParamsEditVm const& vm);

    bool openPreviewChest(Player& player, BlockLocation const& loc, std::string const& title);
    bool updateWaitingHubReadySlot(Player& player, bool ready, int readyCount, int totalCount);

    void closeAllUi(Player& player);
    void closeAllUiByName(std::string const& playerName);
    void onPlayerDisconnect(std::string const& playerName, std::string const& uuid);

    [[nodiscard]] ChestUiRenderer& chestRenderer() noexcept { return mChestRenderer; }
    [[nodiscard]] FormUiRenderer&  formRenderer() noexcept { return mFormRenderer; }

private:
    UiRouter();
    ~UiRouter() = default;

    void               ensureWired();
    [[nodiscard]] bool shouldUseChest(Player const& player) const;
    void               dispatchToForm(Player& player, std::function<void(Player&)> showFn);

    mutable std::mutex                       mMutex;
    std::atomic<bool>                        mWired{false};
    std::shared_ptr<UiActionCallbacks const> mCallbacks;
    ChestUiRenderer                          mChestRenderer;
    FormUiRenderer                           mFormRenderer;
};

} // namespace gamemod_tacz
