#pragma once

#include "ui/IUiRenderer.h"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ll::form {
class CustomForm;
class SimpleForm;
}

namespace gamemod_tacz {

class FormUiRenderer final : public IUiRenderer {
public:
    using CallbackProvider = std::function<std::shared_ptr<UiActionCallbacks const>()>;
    using PreviewHandler   = std::function<bool(Player&, BlockLocation const&, std::string const&)>;

    FormUiRenderer()           = default;
    ~FormUiRenderer() override = default;

    FormUiRenderer(FormUiRenderer const&)            = delete;
    FormUiRenderer& operator=(FormUiRenderer const&) = delete;
    FormUiRenderer(FormUiRenderer&&)                 = delete;
    FormUiRenderer& operator=(FormUiRenderer&&)      = delete;

    void initialize();
    void shutdown();

    void setCallbackProvider(CallbackProvider provider);
    void setCallbacks(std::shared_ptr<UiActionCallbacks const> callbacks);
    void setPreviewHandler(PreviewHandler handler);

    void showRoomBrowser(Player& player, RoomBrowserVm const& vm) override;
    void showWaitingHub(Player& player, WaitingHubVm const& vm) override;
    void showTeamSelect(Player& player, TeamSelectVm const& vm) override;
    void showLoadoutCenter(Player& player, LoadoutCenterVm const& vm) override;
    void showCustomEditor(Player& player, CustomEditorVm const& vm) override;
    void showArmoryPicker(Player& player, ArmoryPickerVm const& vm) override;
    void showAttachmentPicker(Player& player, AttachmentPickerVm const& vm) override;
    void showSettingsMenu(Player& player, PlayerSettingsVm const& vm) override;
    void closeForPlayer(Player& player) override;

    void showCustomRenameDialog(Player& player, int slotIndex, std::string const& currentName);
    void showRoomParamsForm(Player& player, RoomParamsEditVm const& vm);

    void closeForPlayerName(std::string const& playerName, std::string const& expectedUuid = {});
    bool closeTrackedForm(Player& player);
    void onPlayerDisconnect(std::string const& playerName, std::string const& uuid);

private:
    using ButtonAction = std::function<void(Player&)>;
    struct FormSession;

    [[nodiscard]] bool beginForm(Player& player, std::shared_ptr<FormSession> const& session);
    [[nodiscard]] bool consumeForm(Player& player, FormSession const& expected);
    void sendSimpleFormWithActions(Player& player, ll::form::SimpleForm& form, std::vector<ButtonAction> actions);
    void sendCustomFormWithAction(Player& player, ll::form::CustomForm& form, FormSession&& session);

    enum class SettingsOrigin : uint8_t {
        None = 0,
        RoomBrowser,
        WaitingHub,
        LoadoutCenter,
    };

    [[nodiscard]] std::shared_ptr<UiActionCallbacks const> getCallbacks() const;
    [[nodiscard]] PreviewHandler                           getPreviewHandler() const;

    void showPresetKitDetailForm(Player& player, PresetKitVm const& kit, LoadoutCenterVm const& originVm);
    void showCloneTargetSlotForm(Player& player, PresetKitVm const& kit, LoadoutCenterVm const& originVm);
    void showCustomSlotActionForm(Player& player, CustomSlotSummaryVm const& slotVm, LoadoutCenterVm const& originVm);
    void showAttachmentSlotMenu(Player& player, CustomEditorVm const& vm, bool forPrimary);
    void showSlotSwitcherForm(Player& player, CustomEditorVm const& vm);

    mutable std::mutex                                           mMutex;
    bool                                                         mActive = false;
    std::unordered_map<std::string, std::shared_ptr<FormSession>> mSessions;
    CallbackProvider                                             mCallbackProvider;
    std::shared_ptr<UiActionCallbacks const>                      mDirectCallbacks;
    PreviewHandler                                               mPreviewHandler;
    std::unordered_map<std::string, SettingsOrigin>               mSettingsOrigins;
};

} // namespace gamemod_tacz
