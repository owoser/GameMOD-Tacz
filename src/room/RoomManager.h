#pragma once

#include "room/Room.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class Level;
class Player;

namespace gamemod_tacz {

class SqliteDb;

class RoomManager {
public:
    static RoomManager& getInstance();

    RoomManager(RoomManager const&)            = delete;
    RoomManager& operator=(RoomManager const&) = delete;

    void initialize(std::filesystem::path const& dataDir, SqliteDb* db);
    bool loadAllRooms(std::vector<std::string>* outErrors = nullptr);
    bool reloadRooms(std::vector<std::string>* outErrors = nullptr);

    [[nodiscard]] Room*                    findRoom(std::string const& roomId);
    [[nodiscard]] Room const*              findRoom(std::string const& roomId) const;
    [[nodiscard]] Room*                    findPlayerRoom(std::string const& playerUuid);
    [[nodiscard]] Room const*              findPlayerRoom(std::string const& playerUuid) const;
    [[nodiscard]] std::vector<Room const*> listRooms() const;

    bool commitRoom(RoomConfig const& cfg, std::string& outError);
    bool removeRoom(Level* level, std::string const& roomId, std::string& outError);
    bool updateRoomRule(
        std::string const& roomId,
        std::string const& key,
        std::string const& value,
        std::string&       outError
    );

    bool joinRoom(Player& player, std::string const& roomId, std::string& outError);
    bool quitRoom(Player& player, std::string& outError);
    void onPlayerDisconnect(Player& player);

    void onServerTick(Level& level);
    [[nodiscard]] uint64_t currentTick() const noexcept { return mServerTick; }

    [[nodiscard]] bool isPointInAnyProtectedArea(int dim, float x, float y, float z) const;
    [[nodiscard]] bool blastMayReachProtectedArea(int dim, float x, float y, float z, float radius) const;
    [[nodiscard]] bool isPlayerInProtectedLobby(Player const& player) const;

    [[nodiscard]] RoomBrowserVm buildRoomBrowserVm(Player const& player, int page = 0) const;

    void shutdownAll(Level* level);

private:
    RoomManager() = default;

    std::filesystem::path                                  mRoomsDir;
    SqliteDb*                                              mDb = nullptr;
    std::unordered_map<std::string, std::unique_ptr<Room>> mRooms;
    std::unordered_map<std::string, std::string>           mPlayerToRoom;
    uint64_t                                               mServerTick = 0;
};

} // namespace gamemod_tacz
