#pragma once

#include "arena/DirtyBlockTracker.h"
#include "arena/MapTaskQueue.h"
#include "arena/TemplateStore.h"
#include "combat/ArenaProtector.h"
#include "room/Room.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>
#include <tuple>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class BlockSource;
class Level;
class Player;

namespace gamemod_tacz {

class SqliteDb;
class GracefulShutdown;

enum class RoomPasswordFailure { None, Required, Incorrect };

class RoomManager {
public:
    static RoomManager& getInstance();

    bool initialize(std::filesystem::path const& dataDir, SqliteDb* db, std::string& error);
    void releaseRuntime();
    [[nodiscard]] TemplateStore& templates() noexcept { return mTemplates; }
    [[nodiscard]] MapTaskQueue& mapQueue() noexcept { return *mQueue; }
    [[nodiscard]] SlotPool& slots() noexcept { return *mSlots; }
    // A restored, unoccupied hot-cache slot does not lock a template for mutation.
    [[nodiscard]] bool templateInUse(std::string_view id) const;
    bool deleteTemplate(std::string const& id, std::string& error);
    bool setTemplateRule(std::string const& id, std::string const& key, bool value, std::string& error);
    [[nodiscard]] Room* findRoom(std::string const& id);
    [[nodiscard]] Room const* findRoom(std::string const& id) const;
    [[nodiscard]] Room* findPlayerRoom(std::string const& uuid);
    [[nodiscard]] Room const* findPlayerRoom(std::string const& uuid) const;
    [[nodiscard]] std::vector<Room const*> listRooms() const;

    bool createDynamicRoom(Player& host, std::string const& templateId, GameModeType mode, bool isPrivate,
                           std::string const& password, std::string& error);
    bool joinRoom(Player& player, std::string const& id, std::string& error, std::string const& password = {},
                  RoomPasswordFailure* passwordFailure = nullptr);
    bool joinByCode(Player& player, std::string_view code, std::string& error, std::string const& password = {},
                    RoomPasswordFailure* passwordFailure = nullptr);
    bool spectateRoom(Player& player, std::string const& idOrCode, std::string& error, std::string const& password = {},
                      RoomPasswordFailure* passwordFailure = nullptr);
    bool quitRoom(Player& player, std::string& error);
    bool updateHostConfig(Player& player, net::HostConfigDto config, std::string& error);
    bool kickPlayer(Player& host, std::string const& uuid, std::string& error);
    bool forceStart(Player& host, std::string& error);
    bool cancelMatch(Player& host, std::string& error);
    void onPlayerDisconnect(Player& player);
    void onServerTick(Level& level);
    [[nodiscard]] uint64_t currentTick() const noexcept { return mServerTick; }

    [[nodiscard]] bool isPointInAnyProtectedArea(int dim, float x, float y, float z) const;
    [[nodiscard]] bool blastMayReachProtectedArea(int dim, float x, float y, float z, float radius) const;
    [[nodiscard]] bool isPlayerInProtectedLobby(Player const& player) const;
    [[nodiscard]] RoomDestructionPolicy destructionPolicy(int dim, float x, float y, float z) const;
    void recordDirty(BlockSource const& source, BlockPos const& pos);
    [[nodiscard]] nlohmann::json roomListSnapshot() const;
    [[nodiscard]] nlohmann::json buildProgressForPlayer(std::string const& uuid) const;
    void syncLobbySummary(Player& player) const;
    // Main-thread, coalesced notification; the callback can read the settled room/template state.
    void setOnRoomsChanged(std::function<void()> cb) { mOnRoomsChanged = std::move(cb); }
    void setBeforeInventoryReset(std::function<void(Player&)> callback) { mBeforeInventoryReset = std::move(callback); }
    void beforeInventoryReset(Player& player) const { if (mBeforeInventoryReset) mBeforeInventoryReset(player); }
    void invalidateTemplateCache(std::string const& templateId);
    [[nodiscard]] std::optional<ArenaSlot> reserveTemplateEdit(ArenaTemplateMeta const& meta, std::string& error);
    void releaseTemplateEdit(ArenaSlot const& slot, bool worldMayBeModified);
    [[nodiscard]] bool isTemplateEditBlock(BlockLocation const& pos) const;
    void shutdownAll(Level* level);

private:
    struct DynamicSlot {
        ArenaSlot slot;
        ArenaTemplateMeta meta;
        std::filesystem::path path;
        MapTaskQueue::TaskId task = 0;
        std::string pendingHost;
        bool active = false;
        bool closing = false;
        bool staleRevision = false;
    };
    RoomManager();
    ~RoomManager();
    bool joinValidated(Player& player, Room& room, std::string& error);
    void completeBuild(std::string const& id, bool ok, std::string const& error);
    void closeRoom(Level* level, std::string const& id);
    bool clearSlot(ArenaSlot slot, bool full, std::filesystem::path path = {},
                   std::vector<TemplateBlockPos> containers = {}, std::string trackedRoom = {});
    bool retireTemplateCache(std::string const& templateId, std::string& error);
    void publishRoomsChanged();
    void restoreRound(std::string const& id, std::function<void(bool)> completion);
    [[nodiscard]] Room const* roomAt(int dim, float x, float y, float z) const;

    SqliteDb* mDb = nullptr;
    TemplateStore mTemplates;
    DirtyBlockTracker mDirty;
    std::unique_ptr<SlotPool> mSlots;
    std::unique_ptr<MapTaskQueue> mQueue;
    std::unordered_map<std::string, std::unique_ptr<Room>> mRooms;
    std::unordered_map<std::string, DynamicSlot> mDynamic;
    std::unordered_map<std::string, std::string> mPlayerToRoom;
    uint64_t mServerTick = 0;
    bool mStopping = false;
    std::unordered_set<std::string> mInvalidatedTemplates;
    std::function<void(Player&)> mBeforeInventoryReset;
    std::function<void()> mOnRoomsChanged;
    bool mRoomsChanged = false;
    using PublishedRoomState = std::tuple<RoomState, std::size_t, GameModeType, bool>;
    std::unordered_map<std::string, PublishedRoomState> mPublishedRooms;
};

} // namespace gamemod_tacz
