#include "ui/UiRouter.h"

#include "integration/HologramLibFacade.h"
#include "ui/DeviceDetector.h"

#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#include <chrono>
#include <utility>

namespace gamemod_tacz {

namespace {

[[nodiscard]] Player* resolveOnlinePlayer(std::string const& playerName, std::string const& playerUuid) {
    auto level = ll::service::getLevel();
    if (!level) {
        return nullptr;
    }
    if (!playerName.empty()) {
        if (Player* p = level->getPlayer(playerName); p != nullptr) {
            return p;
        }
    }
    if (!playerUuid.empty()) {
        if (auto parsed = mce::UUID::tryFromString(playerUuid); parsed.has_value()) {
            return level->getPlayer(*parsed);
        }
    }
    return nullptr;
}

} // namespace

UiRouter::UiRouter() : mCallbacks(std::make_shared<UiActionCallbacks>()) {}

UiRouter& UiRouter::getInstance() {
    static UiRouter instance;
    return instance;
}

void UiRouter::ensureWired() {
    bool expected = false;
    if (!mWired.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }

    auto provider = [this]() { return getCallbacks(); };
    mChestRenderer.setCallbackProvider(provider);
    mFormRenderer.setCallbackProvider(std::move(provider));
    mChestRenderer.setFallbackRenderer(&mFormRenderer);
    mChestRenderer.setRenameHandler([this](Player& p, int slotIndex, std::string const& currentName) {
        mFormRenderer.showCustomRenameDialog(p, slotIndex, currentName);
    });
    mFormRenderer.setPreviewHandler([this](Player& p, BlockLocation const& loc, std::string const& title) {
        return openPreviewChest(p, loc, title);
    });
}

void UiRouter::initialize() {
    ensureWired();
    mChestRenderer.initialize();
}

void UiRouter::shutdown() {
    mChestRenderer.shutdown();
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mCallbacks = std::make_shared<UiActionCallbacks>();
    }
}

void UiRouter::setCallbacks(UiActionCallbacks callbacks) {
    auto shared = std::make_shared<UiActionCallbacks const>(std::move(callbacks));
    std::lock_guard<std::mutex> lock(mMutex);
    mCallbacks = std::move(shared);
}

std::shared_ptr<UiActionCallbacks const> UiRouter::getCallbacks() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mCallbacks;
}

EffectiveUiMode UiRouter::effectiveModeFor(Player const& player) const {
    EffectiveUiMode const preferred = DeviceDetector::getInstance().resolveEffectiveMode(player);
    if (preferred == EffectiveUiMode::Chest && mChestRenderer.isAvailable()) {
        return EffectiveUiMode::Chest;
    }
    return EffectiveUiMode::Form;
}

bool UiRouter::shouldUseChest(Player const& player) const {
    return effectiveModeFor(player) == EffectiveUiMode::Chest;
}

void UiRouter::dispatchToForm(Player& player, std::function<void(Player&)> showFn) {
    if (!showFn) {
        return;
    }

    if (mChestRenderer.hasActiveMenu(player)) {
        std::string const playerName = player.getRealName();
        std::string const playerUuid = player.getUuid().asString();
        mChestRenderer.closeForPlayerName(playerName);

        (void)ll::thread::ServerThreadExecutor::getDefault().executeAfter(
            [playerName, playerUuid, showFn = std::move(showFn)]() {
                Player* p = resolveOnlinePlayer(playerName, playerUuid);
                if (p == nullptr) {
                    return;
                }
                try {
                    showFn(*p);
                } catch (...) {
                }
            },
            std::chrono::milliseconds(100)
        );
        return;
    }

    showFn(player);
}

void UiRouter::showRoomBrowser(Player& player, RoomBrowserVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showRoomBrowser(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showRoomBrowser(p, vm); });
    }
}

void UiRouter::showWaitingHub(Player& player, WaitingHubVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showWaitingHub(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showWaitingHub(p, vm); });
    }
}

void UiRouter::showTeamSelect(Player& player, TeamSelectVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showTeamSelect(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showTeamSelect(p, vm); });
    }
}

void UiRouter::showLoadoutCenter(Player& player, LoadoutCenterVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showLoadoutCenter(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showLoadoutCenter(p, vm); });
    }
}

void UiRouter::showRespawnLoadoutQuickSwitch(Player& player, LoadoutCenterVm const& vm) {
    LoadoutCenterVm copy = vm;
    copy.isRespawnSwitch = true;
    showLoadoutCenter(player, copy);
}

void UiRouter::showCustomEditor(Player& player, CustomEditorVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showCustomEditor(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showCustomEditor(p, vm); });
    }
}

void UiRouter::showArmoryPicker(Player& player, ArmoryPickerVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showArmoryPicker(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showArmoryPicker(p, vm); });
    }
}

void UiRouter::showAttachmentPicker(Player& player, AttachmentPickerVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showAttachmentPicker(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showAttachmentPicker(p, vm); });
    }
}

void UiRouter::showSettingsMenu(Player& player, PlayerSettingsVm const& vm) {
    ensureWired();
    if (shouldUseChest(player)) {
        mChestRenderer.showSettingsMenu(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showSettingsMenu(p, vm); });
    }
}

void UiRouter::showCustomRenameForm(Player& player, int slotIndex, std::string const& currentName) {
    ensureWired();
    dispatchToForm(player, [this, slotIndex, currentName](Player& p) {
        mFormRenderer.showCustomRenameDialog(p, slotIndex, currentName);
    });
}

void UiRouter::showRoomParamsForm(Player& player, RoomParamsEditVm const& vm) {
    ensureWired();
    dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showRoomParamsForm(p, vm); });
}

bool UiRouter::openPreviewChest(Player& player, BlockLocation const& loc, std::string const& title) {
    ensureWired();
    return mChestRenderer.openPreviewChest(player, loc, title);
}

bool UiRouter::updateWaitingHubReadySlot(Player& player, bool ready, int readyCount, int totalCount) {
    ensureWired();
    return mChestRenderer.updateWaitingHubReadySlot(player, ready, readyCount, totalCount);
}

void UiRouter::closeAllUi(Player& player) {
    mChestRenderer.closeForPlayer(player);
    mFormRenderer.closeForPlayer(player);
}

void UiRouter::closeAllUiByName(std::string const& playerName) {
    if (playerName.empty()) {
        return;
    }
    mChestRenderer.closeForPlayerName(playerName);
    (void)HologramLibFacade::getInstance().closeForm(playerName);
}

void UiRouter::onPlayerDisconnect(std::string const& playerName, std::string const& uuid) {
    mChestRenderer.onPlayerDisconnect(playerName);
    mFormRenderer.onPlayerDisconnect(playerName);
    DeviceDetector::getInstance().onPlayerDisconnect(uuid);
}

} // namespace gamemod_tacz
