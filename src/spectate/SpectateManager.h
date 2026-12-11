#pragma once

#include "core/Types.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Level;
class Player;
enum class GameType : int;

namespace gamemod_tacz {

enum class SpectateMode { FreeCam, FollowTarget };

// Server-thread only. Room code owns admission, inventory/slot 8, and gameplay exclusion.
// Feed every live-combatant roster change (including deaths, respawns and JIP),
// call leaveSpectate before disconnect, and cleanupRoom at match end/room deletion.
class SpectateManager {
public:
    static SpectateManager& getInstance();

    [[nodiscard]] bool enterSpectate(
        Player&                     player,
        std::string                 roomId,
        Location const&             viewSpawn,
        Location const&             returnPoint,
        std::vector<Player*> const& liveCombatants,
        ArenaBounds                 bounds = {}
    );
    void leaveSpectate(Player& player);
    static void resetPlayerPhysics(Player& player);
    // Candidates are in desired cycle order (e.g. teammates only). FreeCam follows the last one.
    [[nodiscard]] SpectateMode cycleFollowTarget(Player& player, std::vector<Player*> const& candidates);
    [[nodiscard]] bool isSpectating(std::string const& uuid) const;
    void onRoomRosterChanged(Level& level, std::string_view roomId, std::vector<Player*> const& liveCombatants);
    void tick(Level& level, std::uint64_t serverTick);
    void cleanupRoom(Level& level, std::string_view roomId);
    void cleanupAll(Level& level);

private:
    SpectateManager() = default;
    SpectateManager(SpectateManager const&) = delete;
    SpectateManager& operator=(SpectateManager const&) = delete;

    struct PlayerKey {
        std::int64_t entityId;
        std::uint64_t runtimeId;
        std::string uuid;
        bool operator==(PlayerKey const&) const = default;
    };
    struct Viewer {
        PlayerKey key;
        std::string name;
        bool hasClient;
        bool operator==(Viewer const&) const = default;
    };
    struct Session {
        PlayerKey player;
        std::string name;
        std::string roomId;
        Location viewSpawn;
        Location returnPoint;
        ArenaBounds bounds;
        GameType previousGameType;
        std::array<bool, 7> previousAbilities{};
        std::vector<Viewer> viewers;
        std::optional<PlayerKey> followTarget;
    };

    static PlayerKey keyOf(Player const& player);
    static Player* resolve(Level& level, PlayerKey const& key);
    static void restore(Player& player, Session const& session);
    bool syncViewers(Level& level, Session& session, std::vector<Player*> const& liveCombatants);
    void cleanup(Level& level, std::optional<std::string_view> roomId);

    std::unordered_map<std::string, Session> mSessions;
};

} // namespace gamemod_tacz
