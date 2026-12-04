#pragma once

#include "core/Types.h"
#include "storage/SqliteDb.h"

#include <string>

class Player;

namespace gamemod_tacz {

class PlayerSnapshotStore {
public:
    static PlayerSnapshotStore& getInstance();

    void initialize(SqliteDb* db);

    [[nodiscard]] bool captureAndSave(
        Player const&      player,
        std::string const& contextType,
        std::string const& roomId,
        std::string&       outError
    );

    [[nodiscard]] bool restoreSnapshot(
        Player&                  player,
        bool                     teleportToGlobalLobby,
        GlobalLobbyConfig const& lobby,
        std::string&             outError
    );

    // Called on PlayerJoinEvent: if an ACTIVE snapshot remains (disconnect/crash),
    // clears any temporary gear, restores original inventory, and teleports to global lobby.
    bool recoverIfActiveOnJoin(Player& player, GlobalLobbyConfig const& lobby);

    [[nodiscard]] bool hasActiveSnapshot(std::string_view uuid) const;

    static void     clearPlayerInventory(Player& player);
    static void     healAndFeed(Player& player);
    static Location getPlayerLocation(Player const& player);
    static void     teleportPlayer(Player& player, Location const& loc);

private:
    PlayerSnapshotStore() = default;

    SqliteDb* mDb = nullptr;
};

} // namespace gamemod_tacz
