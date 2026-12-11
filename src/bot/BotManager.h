#pragma once

#include "bot/BotTypes.h"

#include <list>
#include <random>
#include <span>
#include <string_view>
#include <unordered_map>

class Actor;
class Level;
class Player;
class SimulatedPlayer;

namespace gamemod_tacz {

struct BotHumanCombatant {
    Player* player;
    TeamId team;
};

// Server-thread only; room owns admission, equipment allow-list, combat/respawn policy and stats.
// Call onRoomRosterChanged before combat transitions, and despawnAllBots BEFORE shutting down Level.
class BotManager {
public:
    static BotManager& getInstance();

    // Returns successfully created and equipped bots. No raw actor pointers are retained.
    [[nodiscard]] std::vector<BotInfo> spawnBotsForRoom(std::string_view roomId, std::span<BotSpawnSpec const> specs);
    [[nodiscard]] bool despawnOneBotForRealPlayer(std::string_view roomId, TeamId preferredTeam = TeamId::None);
    void despawnRoomBots(std::string_view roomId);
    void despawnAllBots();

    // Supply only room members; liveCombatants is empty when humans are waiting/respawning.
    // No humans left means immediate teardown, not merely a paused AI loop.
    void onRoomRosterChanged(
        std::string_view roomId,
        std::size_t humanCount,
        std::span<BotHumanCombatant const> liveCombatants,
        bool combatEnabled
    );
    // Allow room rule logic (e.g. SND elimination / respawn invulnerability) to suspend a bot.
    [[nodiscard]] bool setBotCombatEnabled(std::string_view uuid, bool enabled);
    void tick(Level& level, std::uint64_t serverTick);

    [[nodiscard]] bool isBot(Actor const& actor) const;
    [[nodiscard]] bool isBotUuid(std::string_view uuid) const;
    [[nodiscard]] std::vector<BotInfo> getRoomBots(std::string_view roomId) const;
    [[nodiscard]] std::optional<TeamId> getBotTeam(std::string_view uuid) const;
    [[nodiscard]] std::size_t countRoomBots(std::string_view roomId) const;

private:
    BotManager() = default;
    BotManager(BotManager const&) = delete;
    BotManager& operator=(BotManager const&) = delete;

    struct EntityKey {
        std::int64_t id;
        std::uint64_t runtimeId;
        bool operator==(EntityKey const&) const = default;
    };
    struct Member {
        EntityKey key;
        TeamId team;
    };
    struct State {
        BotInfo info;
        EntityKey key;
        std::string roomId;
        BotTuning tuning;
        int dimension;
        float effectiveRange;
        std::vector<Location> patrolPoints;
        std::optional<EntityKey> target;
        std::uint64_t acquiredTick = 0;
        std::uint64_t nextSenseTick = 0;
        std::uint64_t nextMoveTick = 0;
        std::uint64_t nextShotTick = 0;
        std::uint64_t nextReloadTick = 0;
        std::uint64_t reactionTicks = 0;
        std::uint64_t patrolDeadline = 0;
        int shotsInBurst = 0;
        std::size_t patrolIndex = 0;
        bool enabled = true;
        bool aiming = false;
        bool moving = false;
    };
    struct RoomState {
        std::vector<std::string> bots;
        std::vector<Member> liveHumans;
        bool combatEnabled = false;
    };

    static EntityKey keyOf(Actor const& actor);
    static Player* resolvePlayer(Level& level, EntityKey const& key);
    static SimulatedPlayer* resolveBot(Level& level, EntityKey const& key);
    void removeBot(std::string const& uuid, Level* level, bool disconnect);
    void updateBot(Level& level, SimulatedPlayer& sim, State& bot, RoomState const& room, std::uint64_t tick, int& rays);
    void idle(SimulatedPlayer& sim, State& bot);

    using Schedule = std::list<std::string>;
    struct Entry {
        State state;
        Schedule::iterator slot;
    };

    Schedule mSchedule;
    std::unordered_map<std::string, Entry> mBots;
    std::unordered_map<std::string, RoomState> mRooms;
    std::mt19937 mRandom{std::random_device{}()};
    std::uint64_t mNameSequence = 0;
    std::optional<std::uint64_t> mLastTick;
    bool mSpawning = false;
    bool mDespawningAll = false;
};

} // namespace gamemod_tacz
