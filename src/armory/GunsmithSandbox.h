#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

class Level;
class Player;

namespace gamemod_tacz {

struct SandboxSession {
    std::string playerUuid;
    std::string playerName;
    int         loadoutSlotIndex = 1;
    bool        editingPrimary   = true;
    std::string baseArmoryId;
    uint64_t    startedTick      = 0;
};

class GunsmithSandbox {
public:
    [[nodiscard]] static GunsmithSandbox& getInstance();

    GunsmithSandbox(GunsmithSandbox const&)            = delete;
    GunsmithSandbox& operator=(GunsmithSandbox const&) = delete;
    GunsmithSandbox(GunsmithSandbox&&)                 = delete;
    GunsmithSandbox& operator=(GunsmithSandbox&&)      = delete;

    [[nodiscard]] bool                          isInSandbox(std::string const& uuid) const;
    [[nodiscard]] std::optional<SandboxSession> getSession(std::string const& uuid) const;

    bool enter(
        Player&      player,
        int          loadoutSlotIndex,
        bool         editingPrimary,
        uint64_t     currentTick,
        std::string& outError
    );

    bool saveAndExit(Player& player, std::string& outError);
    void cancelAndExit(Player& player);
    void forceAbortByUuid(std::string const& uuid, Player* onlinePlayer);

    void tickTimeouts(
        Level&                             level,
        uint64_t                           currentTick,
        int                                timeoutSec,
        std::function<void(Player&)> const& onRestored
    );

    // Removes any stray sandbox-marked items from a player's inventory/armor/offhand (crash recovery helper).
    static void purgeSandboxItems(Player& player);

private:
    GunsmithSandbox()  = default;
    ~GunsmithSandbox() = default;

    mutable std::mutex                              mMutex;
    std::unordered_map<std::string, SandboxSession> mSessions;
};

} // namespace gamemod_tacz
