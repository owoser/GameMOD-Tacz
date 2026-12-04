#pragma once

#include "armory/LoadoutTypes.h"
#include "storage/SqliteDb.h"

namespace gamemod_tacz {

class WeaponProgression {
public:
    static WeaponProgression& getInstance() {
        static WeaponProgression progression;
        return progression;
    }

    // Called only on the server thread when the plugin opens/closes its DB.
    void initialize(SqliteDb* db) noexcept { mDb = db; }

    [[nodiscard]] std::optional<int64_t> points(std::string_view uuid) const {
        return mDb ? mDb->getWeaponPoints(uuid) : std::nullopt;
    }

    [[nodiscard]] bool hasWeaponAccess(std::string_view uuid, ArmoryItem const& item) const {
        return item.enabled && (item.requiredKills == 0 || (item.requiredKills > 0 && mDb && mDb->hasWeaponUnlock(uuid, item.id)));
    }

    [[nodiscard]] WeaponUnlockResult unlock(std::string_view uuid, ArmoryItem const& item) const {
        if (!item.enabled || !mDb) return WeaponUnlockResult::Error;
        if (item.requiredKills == 0) return WeaponUnlockResult::AlreadyOwned;
        return mDb->unlockWeapon(uuid, item.id, item.requiredKills);
    }

private:
    SqliteDb* mDb = nullptr;
};

} // namespace gamemod_tacz
