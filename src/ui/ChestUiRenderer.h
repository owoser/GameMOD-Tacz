#pragma once

#include "ui/IUiRenderer.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace hologramlib {
struct ContainerClickEvent;
struct ContainerMenuItem;
struct ContainerMenuSpec;
} // namespace hologramlib

namespace gamemod_tacz {

class ChestUiRenderer final : public IUiRenderer {
public:
    using CallbackProvider = std::function<std::shared_ptr<UiActionCallbacks const>()>;
    using RenameHandler    = std::function<void(Player&, int slotIndex, std::string const& currentName)>;
    using PreviewHandler   = std::function<bool(Player&, BlockLocation const&, std::string const&)>;

    ChestUiRenderer() = default;
    ~ChestUiRenderer() override;

    ChestUiRenderer(ChestUiRenderer const&)            = delete;
    ChestUiRenderer& operator=(ChestUiRenderer const&) = delete;
    ChestUiRenderer(ChestUiRenderer&&)                 = delete;
    ChestUiRenderer& operator=(ChestUiRenderer&&)      = delete;

    void initialize();
    void shutdown();

    [[nodiscard]] bool isAvailable() const noexcept;

    void setCallbackProvider(CallbackProvider provider);
    void setCallbacks(std::shared_ptr<UiActionCallbacks const> callbacks);
    void setFallbackRenderer(IUiRenderer* fallback) noexcept;
    void setRenameHandler(RenameHandler handler);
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

    void closeForPlayerName(std::string const& playerName, std::string const& expectedUuid = {});

    [[nodiscard]] bool hasActiveMenu(Player const& player) const;
    [[nodiscard]] bool canOpenPreview(Player& player);
    void showPreviewChest(Player& player, BlockLocation const& loc, std::string const& title);
    bool updateWaitingHubReadySlot(Player& player, bool ready, int readyCount, int totalCount);
    bool updateSlotItem(Player& player, int slot, hologramlib::ContainerMenuItem const& item);

    void onPlayerDisconnect(std::string const& playerName, std::string const& uuid);

private:
    enum class ScreenKind : uint8_t {
        None = 0,
        RoomBrowser,
        WaitingHub,
        TeamSelect,
        LoadoutCenter,
        CloneTargetPicker,
        CustomEditor,
        ArmoryPicker,
        AttachmentPicker,
        Settings,
        Preview,
    };

    enum class SettingsOrigin : uint8_t {
        None = 0,
        RoomBrowser,
        WaitingHub,
        LoadoutCenter,
    };

    using SlotAction = std::function<void(Player&)>;

    struct ActiveMenuSession {
        int64_t                             menuId          = -1;
        uint64_t                            revision        = 0;
        int                                 rows            = 3;
        ScreenKind                          screen          = ScreenKind::None;
        RoomState                           waitingState    = RoomState::Waiting;
        int                                 waitingTimerSec = 0;
        std::string                         playerUuid;
        std::unordered_map<int, SlotAction> slotActions;
    };

    [[nodiscard]] std::shared_ptr<UiActionCallbacks const> getCallbacks() const;
    bool                                                   ensureClickListenerRegistered();
    bool                                                   openOrUpdateMenu(
        Player&                             player,
        ScreenKind                          screen,
        hologramlib::ContainerMenuSpec      spec,
        std::unordered_map<int, SlotAction> slotActions
    );
    void handleClickEvent(hologramlib::ContainerClickEvent const& ev);

    void showLoadoutCenterPage(Player& player, LoadoutCenterVm const& vm, int presetPage);
    void showCloneTargetPicker(Player& player, PresetKitVm const& kit, LoadoutCenterVm const& originVm, int originPage);
    void requestRenameForm(Player& player, int slotIndex, std::string const& currentName);
    void requestPreviewChest(Player& player, BlockLocation const& loc, std::string const& title);

    static hologramlib::ContainerMenuItem
    makeReadyToggleItem(bool ready, RoomState state, int readyCount, int totalCount, int timerSec);

    mutable std::mutex                                 mMutex;
    bool                                               mActive             = false;
    std::uint64_t                                      mClickListenerToken = 0;
    uint64_t                                           mNextRevision       = 1;
    CallbackProvider                                   mCallbackProvider;
    std::shared_ptr<UiActionCallbacks const>           mDirectCallbacks;
    IUiRenderer*                                       mFallbackRenderer   = nullptr;
    RenameHandler                                      mRenameHandler;
    PreviewHandler                                     mPreviewHandler;
    std::unordered_map<std::string, ActiveMenuSession> mSessions;
    std::unordered_map<std::string, SettingsOrigin>    mSettingsOrigins;
};

} // namespace gamemod_tacz
