#pragma once

#include "room/RoomTypes.h"
#include "arena/SlotPool.h"

#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class BlockPos;
class Player;

namespace gamemod_tacz {

class SetupSessionManager {
public:
    static SetupSessionManager& getInstance();
    [[nodiscard]] bool isInSetup(std::string const& uuid) const;
    [[nodiscard]] nlohmann::json activeSessionSnapshot(std::string const& uuid) const;
    bool startTemplate(Player& op, std::string id, std::string displayName,
                       std::vector<std::string> modes, std::string& error);
    bool startLobby(Player& op, std::string& error);
    bool startEditTemplate(Player& op, std::string const& templateId, std::string& error);
    [[nodiscard]] bool isEditingTemplate(std::string_view id) const;
    [[nodiscard]] bool canEditBlock(std::string const& uuid, BlockLocation const& location) const;
    [[nodiscard]] bool hasEditReservation(std::string const& uuid) const;
    bool handleBlockInteract(Player& op, BlockPos const& pos, uint64_t tick);
    bool handleBlockAttack(Player& op, BlockPos const& pos, uint64_t tick);
    bool handleSwingAttack(Player& op, uint64_t tick);
    bool handleItemUse(Player& op, uint64_t tick);
    bool setCornerManual(Player& op, int cornerIndex, BlockPos const& pos, std::string& error);
    bool setPointManual(Player& op, PointRole role, Location const& pos, std::string& error);
    bool undo(Player& op, std::string& error);
    bool save(Player& op, std::string& error);
    bool cancel(Player& op, std::string& error);
    void tick(); // Deliver background SGPK encode results on main thread.
    void onPlayerDisconnect(std::string const& uuid);
    void clearAll();

private:
    struct Undo {
        RoomConfig draft;
        std::optional<Location> cornerA;
        std::optional<Location> cornerB;
    };
    struct Session {
        std::string name;
        RoomConfig draft;
        std::vector<std::string> modes;
        bool lobby = false;
        bool maintenance = false;
        bool editReady = false;
        std::optional<ArenaSlot> editSlot;
        std::uint64_t editTask = 0;
        std::shared_ptr<bool> editWorldMayBeModified;
        std::vector<Undo> history;
        std::optional<Location> cornerA;
        std::optional<Location> cornerB;
        std::optional<uint64_t> lastUse;
        std::optional<uint64_t> lastBlockInteractTick;
        size_t objective = 0;
    };
    bool begin(Player& op, Session session, std::string& error);
    bool use(Player& op, BlockPos const* block, uint64_t tick, bool attack = false);
    void remember(Session& session);
    void refresh(std::string const& uuid, Session const& session);
    std::unordered_map<std::string, Session> mSessions;
    struct Pending {
        std::string uuid;
        std::string id;
        std::future<std::string> result;
        bool replacing = false;
    };
    std::vector<Pending> mPending;
};

} // namespace gamemod_tacz
