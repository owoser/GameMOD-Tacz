#include "ui/UiRouter.h"

#include "ui/DeviceDetector.h"

#include "ll/api/data/CancellableCallback.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#include <chrono>
#include <utility>

namespace gamemod_tacz {

namespace {

[[nodiscard]] Player* resolveOnlinePlayer(std::string const& playerUuid) {
    auto const parsed = mce::UUID::tryFromString(playerUuid);
    auto        level = ll::service::getLevel();
    if (!level || !parsed || *parsed == mce::UUID{}) {
        return nullptr;
    }
    if (auto* player = level->getPlayer(*parsed); player && player->getUuid() == *parsed) return player;
    Player* result = nullptr;
    level->forEachPlayer([&](Player& online) {
        if (online.getUuid() != *parsed) return true;
        result = &online;
        return false;
    });
    return result;
}

} // namespace

UiRouter::UiRouter() : mCallbacks(std::make_shared<UiActionCallbacks>()) {
    auto provider = [this]() { return getCallbacks(); };
    mChestRenderer.setCallbackProvider(provider);
    mFormRenderer.setCallbackProvider(std::move(provider));
    mChestRenderer.setFallbackRenderer(&mFormRenderer);
    mChestRenderer.setRenameHandler([this](Player& p, int slotIndex, std::string const& currentName) {
        showCustomRenameForm(p, slotIndex, currentName);
    });
    mChestRenderer.setPreviewHandler([this](Player& p, BlockLocation const& loc, std::string const& title) {
        return openPreviewChest(p, loc, title);
    });
    mFormRenderer.setPreviewHandler([this](Player& p, BlockLocation const& loc, std::string const& title) {
        return openPreviewChest(p, loc, title);
    });
}

UiRouter& UiRouter::getInstance() {
    static UiRouter instance;
    return instance;
}

void UiRouter::initialize() {
    mFormRenderer.initialize();
    mChestRenderer.initialize();
    mActive.store(true);
}

void UiRouter::shutdown() {
    mActive.store(false);
    {
        std::lock_guard<std::mutex> lock(mMutex);
        for (auto const& [name, pending] : mPendingNavigation) {
            if (pending.task) (void)pending.task->cancel();
        }
        mPendingNavigation.clear();
        mCallbacks = std::make_shared<UiActionCallbacks>();
    }
    mFormRenderer.shutdown();
    mChestRenderer.shutdown();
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

bool UiRouter::cancelNavigation(std::string const& playerName, std::string const& expectedUuid) {
    std::lock_guard lock(mMutex);
    auto const it = mPendingNavigation.find(playerName);
    if (it != mPendingNavigation.end() && (expectedUuid.empty() || it->second.uuid == expectedUuid)) {
        if (it->second.task) (void)it->second.task->cancel();
        mPendingNavigation.erase(it);
        return true;
    }
    return false;
}

bool UiRouter::prepareChestNavigation(Player& player) {
    if (!mActive.load()) return false;
    cancelNavigation(player.getRealName(), {});
    mFormRenderer.closeTrackedForm(player);
    return true;
}

bool UiRouter::scheduleNavigation(Player& player, std::function<void(Player&)> showFn) {
    if (player.getUuid() == mce::UUID{}) return false;
    auto const playerName = player.getRealName();
    auto const playerUuid = player.getUuid().asString();
    if (playerName.empty()) return false;

    std::lock_guard lock(mMutex);
    if (!mActive.load()) return false;
    auto const generation = ++mNavigationGeneration;
    auto task = ll::thread::ServerThreadExecutor::getDefault().executeAfter(
        [this, playerName, playerUuid, generation, showFn = std::move(showFn)] {
            {
                std::lock_guard lock(mMutex);
                auto const it = mPendingNavigation.find(playerName);
                if (!mActive.load() || it == mPendingNavigation.end() || it->second.uuid != playerUuid
                    || it->second.generation != generation) {
                    return;
                }
                mPendingNavigation.erase(it);
            }
            if (auto* online = resolveOnlinePlayer(playerUuid);
                mActive.load() && online && online->getRealName() == playerName) {
                showFn(*online);
            }
        },
        std::chrono::milliseconds(100)
    );
    auto& pending = mPendingNavigation[playerName];
    if (pending.task) (void)pending.task->cancel();
    pending = PendingNavigation{playerUuid, generation, std::move(task)};
    return true;
}

void UiRouter::dispatchToForm(Player& player, std::function<void(Player&)> showFn) {
    if (!mActive.load()) return;
    bool const hadPending = cancelNavigation(player.getRealName(), {});
    bool const closedChest = mChestRenderer.hasActiveMenu(player);
    mChestRenderer.closeForPlayer(player);
    bool const closedForm = mFormRenderer.closeTrackedForm(player);

    if (hadPending || closedChest || closedForm) {
        (void)scheduleNavigation(player, std::move(showFn));
    } else {
        showFn(player);
    }
}

void UiRouter::showRoomBrowser(Player& player, RoomBrowserVm const& vm) {
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
        mChestRenderer.showRoomBrowser(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showRoomBrowser(p, vm); });
    }
}

void UiRouter::showWaitingHub(Player& player, WaitingHubVm const& vm) {
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
        mChestRenderer.showWaitingHub(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showWaitingHub(p, vm); });
    }
}

void UiRouter::showTeamSelect(Player& player, TeamSelectVm const& vm) {
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
        mChestRenderer.showTeamSelect(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showTeamSelect(p, vm); });
    }
}

void UiRouter::showLoadoutCenter(Player& player, LoadoutCenterVm const& vm) {
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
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
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
        mChestRenderer.showCustomEditor(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showCustomEditor(p, vm); });
    }
}

void UiRouter::showArmoryPicker(Player& player, ArmoryPickerVm const& vm) {
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
        mChestRenderer.showArmoryPicker(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showArmoryPicker(p, vm); });
    }
}

void UiRouter::showAttachmentPicker(Player& player, AttachmentPickerVm const& vm) {
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
        mChestRenderer.showAttachmentPicker(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showAttachmentPicker(p, vm); });
    }
}

void UiRouter::showSettingsMenu(Player& player, PlayerSettingsVm const& vm) {
    if (shouldUseChest(player)) {
        if (!prepareChestNavigation(player)) return;
        mChestRenderer.showSettingsMenu(player, vm);
    } else {
        dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showSettingsMenu(p, vm); });
    }
}

void UiRouter::showCustomRenameForm(Player& player, int slotIndex, std::string const& currentName) {
    dispatchToForm(player, [this, slotIndex, currentName](Player& p) {
        mFormRenderer.showCustomRenameDialog(p, slotIndex, currentName);
    });
}

void UiRouter::showRoomParamsForm(Player& player, RoomParamsEditVm const& vm) {
    dispatchToForm(player, [this, vm](Player& p) { mFormRenderer.showRoomParamsForm(p, vm); });
}

bool UiRouter::openPreviewChest(Player& player, BlockLocation const& loc, std::string const& title) {
    if (!mActive.load() || !mChestRenderer.canOpenPreview(player)) return false;

    cancelNavigation(player.getRealName(), {});
    mChestRenderer.closeForPlayer(player);
    mFormRenderer.closeTrackedForm(player);
    // Give the client time to close its old surface before HologramLib opens the preview.
    return scheduleNavigation(player, [this, loc, title](Player& online) {
        mChestRenderer.showPreviewChest(online, loc, title);
    });
}

bool UiRouter::updateWaitingHubReadySlot(Player& player, bool ready, int readyCount, int totalCount) {
    return mActive.load() && mChestRenderer.updateWaitingHubReadySlot(player, ready, readyCount, totalCount);
}

void UiRouter::closeAllUi(Player& player) {
    closeAllUiByName(player.getRealName(), player.getUuid().asString());
}

void UiRouter::closeAllUiByName(std::string const& playerName, std::string const& expectedUuid) {
    if (playerName.empty()) return;
    cancelNavigation(playerName, expectedUuid);
    mChestRenderer.closeForPlayerName(playerName, expectedUuid);
    mFormRenderer.closeForPlayerName(playerName, expectedUuid);
}

void UiRouter::onPlayerDisconnect(std::string const& playerName, std::string const& uuid) {
    cancelNavigation(playerName, uuid);
    mChestRenderer.onPlayerDisconnect(playerName, uuid);
    mFormRenderer.onPlayerDisconnect(playerName, uuid);
    DeviceDetector::getInstance().onPlayerDisconnect(uuid);
}

} // namespace gamemod_tacz
