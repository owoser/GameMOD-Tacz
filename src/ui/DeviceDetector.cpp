#include "ui/DeviceDetector.h"

#include "core/Config.h"
#include "integration/HologramLibFacade.h"
#include "storage/SqliteDb.h"

#include "mc/deps/core/platform/BuildPlatform.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Player.h"

#include <utility>

namespace gamemod_tacz {

DeviceDetector& DeviceDetector::getInstance() {
    static DeviceDetector instance;
    return instance;
}

void DeviceDetector::initialize(SqliteDb* db) {
    std::lock_guard<std::mutex> lock(mMutex);
    mDb = db;
    mProfiles.clear();
}

ClientDeviceCategory DeviceDetector::classifyBuildPlatform(int rawPlatform) noexcept {
    switch (static_cast<::BuildPlatform>(rawPlatform)) {
    case ::BuildPlatform::Win32:
    case ::BuildPlatform::UwpDeprecated:
    case ::BuildPlatform::Osx:
    case ::BuildPlatform::Linux:
        return ClientDeviceCategory::Desktop;

    case ::BuildPlatform::Google:
    case ::BuildPlatform::IOS:
    case ::BuildPlatform::Amazon:
    case ::BuildPlatform::WindowsPhoneDeprecated:
        return ClientDeviceCategory::Mobile;

    case ::BuildPlatform::Sony:
    case ::BuildPlatform::Nintendo:
    case ::BuildPlatform::Xbox:
        return ClientDeviceCategory::Console;

    case ::BuildPlatform::GearVRDeprecated:
    case ::BuildPlatform::Dedicated:
    case ::BuildPlatform::TvOSDeprecated:
    case ::BuildPlatform::Unknown:
    default:
        return ClientDeviceCategory::Unknown;
    }
}

std::string DeviceDetector::buildPlatformName(int rawPlatform) {
    switch (static_cast<::BuildPlatform>(rawPlatform)) {
    case ::BuildPlatform::Google:
        return "Android";
    case ::BuildPlatform::IOS:
        return "iOS";
    case ::BuildPlatform::Osx:
        return "macOS";
    case ::BuildPlatform::Amazon:
        return "Amazon FireOS";
    case ::BuildPlatform::GearVRDeprecated:
        return "GearVR";
    case ::BuildPlatform::UwpDeprecated:
        return "Windows (UWP)";
    case ::BuildPlatform::Win32:
        return "Windows (Win32)";
    case ::BuildPlatform::Dedicated:
        return "Dedicated";
    case ::BuildPlatform::TvOSDeprecated:
        return "tvOS";
    case ::BuildPlatform::Sony:
        return "PlayStation";
    case ::BuildPlatform::Nintendo:
        return "Nintendo Switch";
    case ::BuildPlatform::Xbox:
        return "Xbox";
    case ::BuildPlatform::WindowsPhoneDeprecated:
        return "Windows Phone";
    case ::BuildPlatform::Linux:
        return "Linux";
    case ::BuildPlatform::Unknown:
        return "Unknown";
    default:
        return "Unknown (" + std::to_string(rawPlatform) + ")";
    }
}

EffectiveUiMode
DeviceDetector::resolveModeForCategory(ClientDeviceCategory category, UiStylePreference pref) noexcept {
    if (pref == UiStylePreference::Chest) {
        return EffectiveUiMode::Chest;
    }
    if (pref == UiStylePreference::Form) {
        return EffectiveUiMode::Form;
    }

    auto const& uiCfg = ConfigManager::getInstance().get().ui;
    switch (category) {
    case ClientDeviceCategory::Desktop:
        return uiCfg.desktopDefault;
    case ClientDeviceCategory::Mobile:
        return uiCfg.mobileDefault;
    case ClientDeviceCategory::Console:
        return uiCfg.consoleDefault;
    case ClientDeviceCategory::Unknown:
    default:
        // Safe fallback: unknown terminals default to Form UI
        return EffectiveUiMode::Form;
    }
}

ClientDeviceCategory DeviceDetector::refineCategoryWithSensing(
    std::string const&   playerName,
    ClientDeviceCategory baseCategory
) noexcept {
    if (baseCategory != ClientDeviceCategory::Unknown || playerName.empty()) {
        return baseCategory;
    }

    auto* sensing = HologramLibFacade::getInstance().playerSensing();
    if (sensing == nullptr) {
        return baseCategory;
    }

    try {
        switch (sensing->inputDeviceOf(playerName)) {
        case hologramlib::ClientInputDevice::KeyboardMouse:
            return ClientDeviceCategory::Desktop;
        case hologramlib::ClientInputDevice::Touch:
            return ClientDeviceCategory::Mobile;
        case hologramlib::ClientInputDevice::Gamepad:
        case hologramlib::ClientInputDevice::MotionController:
            return ClientDeviceCategory::Console;
        case hologramlib::ClientInputDevice::Unknown:
        default:
            break;
        }
        if (sensing->isTouch(playerName)) {
            return ClientDeviceCategory::Mobile;
        }
    } catch (...) {
    }
    return baseCategory;
}

PlayerUiProfile DeviceDetector::inspectPlayer(Player const& player) {
    std::string const uuid       = player.getUuid().asString();
    std::string const playerName = player.getRealName();

    ::BuildPlatform const platform    = static_cast<::BuildPlatform>(player.mBuildPlatform);
    int const             rawPlatform = static_cast<int>(platform);
    ClientDeviceCategory  category    = refineCategoryWithSensing(playerName, classifyBuildPlatform(rawPlatform));

    UiStylePreference pref        = ConfigManager::getInstance().get().ui.defaultPreference;
    bool              foundInMem  = false;
    SqliteDb*         db          = nullptr;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        db = mDb;
        if (auto const it = mProfiles.find(uuid); it != mProfiles.end()) {
            pref       = it->second.preference;
            foundInMem = true;
        }
    }

    if (!foundInMem && db != nullptr && db->isOpen() && !uuid.empty()) {
        if (auto saved = db->getPreference(uuid); saved.has_value()) {
            pref = saved->uiStylePref;
        }
    }

    PlayerUiProfile profile;
    profile.uuid             = uuid;
    profile.preference       = pref;
    profile.lastPlatform     = rawPlatform;
    profile.detectedCategory = category;
    profile.effectiveMode    = resolveModeForCategory(category, pref);

    if (!uuid.empty()) {
        std::lock_guard<std::mutex> lock(mMutex);
        mProfiles[uuid] = profile;
    }
    return profile;
}

UiStylePreference DeviceDetector::getPreference(std::string const& uuid) const {
    if (uuid.empty()) {
        return ConfigManager::getInstance().get().ui.defaultPreference;
    }

    SqliteDb* db = nullptr;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (auto const it = mProfiles.find(uuid); it != mProfiles.end()) {
            return it->second.preference;
        }
        db = mDb;
    }

    if (db != nullptr && db->isOpen()) {
        if (auto saved = db->getPreference(uuid); saved.has_value()) {
            return saved->uiStylePref;
        }
    }
    return ConfigManager::getInstance().get().ui.defaultPreference;
}

bool DeviceDetector::setPreference(Player const& player, UiStylePreference pref) {
    std::string const uuid       = player.getUuid().asString();
    std::string const playerName = player.getRealName();
    if (uuid.empty()) {
        return false;
    }

    ::BuildPlatform const platform    = static_cast<::BuildPlatform>(player.mBuildPlatform);
    int const             rawPlatform = static_cast<int>(platform);
    ClientDeviceCategory  category    = refineCategoryWithSensing(playerName, classifyBuildPlatform(rawPlatform));

    PlayerUiProfile profile;
    profile.uuid             = uuid;
    profile.preference       = pref;
    profile.lastPlatform     = rawPlatform;
    profile.detectedCategory = category;
    profile.effectiveMode    = resolveModeForCategory(category, pref);

    SqliteDb* db = nullptr;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mProfiles[uuid] = profile;
        db              = mDb;
    }

    if (db == nullptr || !db->isOpen()) {
        return true;
    }

    PlayerPreferenceRecord rec;
    if (auto existing = db->getPreference(uuid); existing.has_value()) {
        rec = std::move(*existing);
    }
    rec.uuid              = uuid;
    rec.lastName          = playerName;
    rec.uiStylePref       = pref;
    rec.lastBuildPlatform = rawPlatform;
    rec.updatedAt         = 0; // let SqliteDb stamp current epoch seconds
    return db->upsertPreference(rec);
}

EffectiveUiMode DeviceDetector::resolveEffectiveMode(Player const& player) {
    return inspectPlayer(player).effectiveMode;
}

PlayerSettingsVm DeviceDetector::makeSettingsVm(Player const& player) {
    PlayerUiProfile const profile = inspectPlayer(player);
    PlayerSettingsVm      vm;
    vm.currentPref      = profile.preference;
    vm.detectedCategory = profile.detectedCategory;
    vm.effectiveMode    = profile.effectiveMode;
    vm.platformName     = buildPlatformName(profile.lastPlatform);
    return vm;
}

void DeviceDetector::onPlayerDisconnect(std::string const& uuid) {
    if (uuid.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mMutex);
    mProfiles.erase(uuid);
}

} // namespace gamemod_tacz
