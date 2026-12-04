#pragma once

#include "ui/UiTypes.h"

#include <mutex>
#include <string>
#include <unordered_map>

class Player;

namespace gamemod_tacz {

class SqliteDb;

class DeviceDetector {
public:
    static DeviceDetector& getInstance();

    DeviceDetector(DeviceDetector const&)            = delete;
    DeviceDetector& operator=(DeviceDetector const&) = delete;
    DeviceDetector(DeviceDetector&&)                 = delete;
    DeviceDetector& operator=(DeviceDetector&&)      = delete;

    void initialize(SqliteDb* db);

    [[nodiscard]] static ClientDeviceCategory classifyBuildPlatform(int rawPlatform) noexcept;
    [[nodiscard]] static std::string          buildPlatformName(int rawPlatform);
    [[nodiscard]] static EffectiveUiMode
    resolveModeForCategory(ClientDeviceCategory category, UiStylePreference pref) noexcept;

    [[nodiscard]] PlayerUiProfile   inspectPlayer(Player const& player);
    [[nodiscard]] UiStylePreference getPreference(std::string const& uuid) const;
    bool                            setPreference(Player const& player, UiStylePreference pref);
    [[nodiscard]] EffectiveUiMode   resolveEffectiveMode(Player const& player);
    [[nodiscard]] PlayerSettingsVm  makeSettingsVm(Player const& player);
    void                            onPlayerDisconnect(std::string const& uuid);

private:
    DeviceDetector()  = default;
    ~DeviceDetector() = default;

    [[nodiscard]] static ClientDeviceCategory
    refineCategoryWithSensing(std::string const& playerName, ClientDeviceCategory baseCategory) noexcept;

    mutable std::mutex                               mMutex;
    SqliteDb*                                        mDb = nullptr;
    std::unordered_map<std::string, PlayerUiProfile> mProfiles;
};

} // namespace gamemod_tacz
