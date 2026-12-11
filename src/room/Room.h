#pragma once

#include "mode/IGameMode.h"
#include "room/RoomTypes.h"
#include "net/ProtocolSchemas.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Level;
class Player;
class BlockPos;

namespace gamemod_tacz {

class Room;
class SqliteDb;
namespace TaczAdapter { struct AmmoReward; }

[[nodiscard]] bool isInActiveMatch(Room const* room) noexcept;

// Called on the server thread before sending the waiting/deployment UI on join or death.
void setRoomLoadoutPreviewSync(std::function<void(Player&)> callback);

// Bedrock adapters shared by setup and the room lifecycle.
[[nodiscard]] Location playerLocation(Player const& player);
void teleportPlayer(Player& player, Location const& location);
void returnToLobby(Player& player);

class Room {
public:
    explicit Room(RoomConfig config, SqliteDb* db = nullptr);
    ~Room();

    [[nodiscard]] RoomConfig const& config() const noexcept { return mConfig; }
    [[nodiscard]] RoomConfig&       mutableConfig() noexcept { return mConfig; }
    [[nodiscard]] RoomState         state() const noexcept { return mState; }
    void                            setState(RoomState s) noexcept { mState = s; }

    [[nodiscard]] size_t playerCount() const noexcept { return mPlayers.size(); }
    [[nodiscard]] size_t humanCount() const noexcept;
    [[nodiscard]] size_t intendedBots() const noexcept;
    [[nodiscard]] bool hasHumans() const noexcept { return humanCount() != 0; }
    [[nodiscard]] bool hasHumanOccupants() const noexcept { return hasHumans() || !mSpectators.empty(); }
    [[nodiscard]] bool isHost(std::string const& uuid) const noexcept { return uuid == mHostUuid; }
    [[nodiscard]] bool isRanked() const noexcept;
    [[nodiscard]] bool isSpectator(std::string const& uuid) const { return mSpectators.contains(uuid); }
    [[nodiscard]] bool hasOccupant(std::string const& uuid) const { return hasPlayer(uuid) || isSpectator(uuid); }
    [[nodiscard]] std::string const& templateId() const noexcept { return mTemplateId; }
    [[nodiscard]] std::string const& hostName() const noexcept { return mHostName; }
    [[nodiscard]] net::HostConfigDto hostConfig() const;
    [[nodiscard]] bool canRespawnControl(RoomPlayer const* member) const noexcept;
    void configureDynamic(std::string templateId, std::string hostUuid, std::string hostName, net::HostConfigDto config);
    void updateHostConfig(net::HostConfigDto config, Level& level, uint64_t tick);
    [[nodiscard]] nlohmann::json waitingSnapshot(std::string const& uuid) const;
    bool addSpectator(Player& player, uint64_t tick, std::string& error);
    void removeSpectator(Player& player, bool returnLobby);
    [[nodiscard]] std::vector<Player*> liveCombatants(Level& level) const;
    void syncRoster(Level& level);
    // Callback resumes the next round only after its slot's map changes are restored.
    std::function<void(std::function<void(bool)>)> restoreSearchRound;
    [[nodiscard]] int    countTeam(TeamId team) const noexcept;
    [[nodiscard]] int    countReady() const noexcept;
    [[nodiscard]] bool   hasPlayer(std::string const& uuid) const noexcept { return mPlayers.contains(uuid); }
    [[nodiscard]] RoomPlayer*       findPlayer(std::string const& uuid);
    [[nodiscard]] RoomPlayer const* findPlayer(std::string const& uuid) const;
    [[nodiscard]] std::unordered_map<std::string, RoomPlayer> const& players() const noexcept { return mPlayers; }

    [[nodiscard]] bool canJoin(uint64_t currentTick, std::string& outReason) const;

    bool addPlayer(Player& player, uint64_t currentTick, std::string& outError);
    bool removePlayer(
        std::string const& uuid,
        Player*            onlinePlayer,
        Level*             level,
        bool               returnLobby,
        uint64_t           currentTick,
        std::string&       outError
    );

    bool selectTeam(Player& player, TeamId team, uint64_t currentTick, std::string& outError);
    bool selectLoadout(Player& player, std::string const& loadoutRef, bool forRespawnSwitch, std::string& outError);
    bool toggleReady(Player& player, uint64_t currentTick, std::string& outError);
    bool requestManualRespawn(Player& player, uint64_t currentTick, std::string& outError);

    bool forceStart(Level& level, uint64_t currentTick, std::string& outError);
    bool forceStop(Level& level, uint64_t currentTick, std::string const& reason);

    void tick(Level& level, uint64_t currentTick);
    void shutdownReturnAll(Level* level);

    void giveWaitingToolbar(Player& player, RoomPlayer const& rp) const;
    void equipRespawnSwitchToolbar(Player& player) const;

    // Objective and combat integration hooks
    bool interactObjective(Player& player, uint64_t currentTick, std::string& outError);
    [[nodiscard]] bool canPlayerFight(RoomPlayer const& participant) const noexcept;
    [[nodiscard]] uint64_t combatEpoch() const noexcept;
    void recordDamage(std::string const& victimUuid, std::string const& attackerUuid, float damage, uint64_t currentTick);
    void clearSpawnProtection(std::string const& uuid);
    void markPlayerActive(std::string const& uuid, uint64_t currentTick);
    void handlePlayerLethalHit(
        Level&             level,
        Player&            victim,
        Player*            killer,
        bool               headshot,
        std::string const& weaponName,
        uint64_t           currentTick,
        TaczAdapter::AmmoReward const* ammoReward = nullptr,
        std::string_view weaponId = {}
    );

    // Status & ViewModel builders
    [[nodiscard]] int                getRedScore() const noexcept;
    [[nodiscard]] int                getBlueScore() const noexcept;
    [[nodiscard]] int                getRemainingTimerSec(uint64_t currentTick) const noexcept;

    void broadcastMessage(Level& level, std::string const& message) const;

private:
    [[nodiscard]] bool allReadyAndBalanced() const noexcept;
    [[nodiscard]] TeamId pickBalancedTeam() const noexcept;
    [[nodiscard]] bool   autoAssignUnreadyPlayers();
    void                 enterPreparing(Level& level, uint64_t currentTick);
    void                 syncRoomSnapshots(Level& level, bool includeHostConfig = false) const;
    void                 stageRespawnPlayer(Player& player, RoomPlayer& rp, uint64_t currentTick);
    void                 updateRespawnHud(Player& player, RoomPlayer& rp, int cooldownSec, bool showScreen);
    void                 enterCountdown(Level& level, uint64_t currentTick, bool triggeredByTimeout);
    void                 beginMatch(Level& level, uint64_t currentTick);
    void                 spawnPlayerIntoMatch(Level& level, Player& player, RoomPlayer& rp, uint64_t currentTick, bool newRound = false);
    void                 tickMode(Level& level, uint64_t currentTick);
    void                 checkDepartureOutcome(Level& level, uint64_t currentTick);
    [[nodiscard]] bool   spawnSearchRound(Level& level, uint64_t currentTick);
    [[nodiscard]] bool   hasRequiredTeams() const noexcept;
    [[nodiscard]] bool   isEligibleParticipant(TeamId team) const noexcept;
    [[nodiscard]] bool   areOpponents(RoomPlayer const& a, RoomPlayer const& b) const noexcept;
    [[nodiscard]] float  matchProgress(uint64_t currentTick) const noexcept;
    void                 beginEnding(Level& level, MatchOutcome const& outcome, uint64_t currentTick,
                                     std::string_view reasonKey = {});
    [[nodiscard]] std::string endingTitle(std::string_view locale) const;
    [[nodiscard]] std::string endingReason(std::string_view locale) const;
    void                 finishEndingAndReset(Level& level);
    void                 refreshAllHuds(Level& level, uint64_t currentTick);
    void                 refreshPlayerHud(Player& player, RoomPlayer const& rp, uint64_t currentTick);
    [[nodiscard]] std::vector<Player const*> collectAliveEnemies(Level& level, RoomPlayer const& participant) const;

    void spawnConfiguredBots(Level& level, uint64_t tick);
    void despawnBots();
    [[nodiscard]] size_t minimumHumans() const noexcept;
    struct ModeState;
    std::string mTemplateId;
    std::string mHostUuid;
    std::string mHostName;
    net::HostConfigDto mHostConfig;
    std::unordered_map<std::string, std::string> mSpectators;
    bool mRankedMatch = false;
    bool mRoundRestorePending = false;
    bool mRoundRestoreFailed = false;
    std::string mMatchId;
    RoomConfig                                 mConfig;
    SqliteDb*                                  mDb = nullptr;
    RoomState                                  mState = RoomState::Waiting;
    std::unique_ptr<ModeState>                  mMode;
    std::unordered_map<std::string, RoomPlayer> mPlayers;
    // Keep departed entrants' score identity and stats until settlement.
    std::unordered_map<std::string, RoomPlayer> mDepartedPlayers;
    std::size_t                                mMatchStartRealPlayers = 0;
    bool                                       mMatchStartedWithHumansOnBothTeams = false;

    uint64_t    mLastTick                  = 0;
    uint64_t    mStateEnteredTick          = 0;
    uint64_t    mWaitTimeoutRemainingTicks = 0;
    uint64_t    mCountdownRemainingTicks   = 0;
    uint64_t    mMatchStartTick            = 0;
    uint64_t    mMembershipGeneration    = 0;
    uint64_t    mEndingRemainingTicks      = 0;
    std::optional<uint64_t> mEmptyTeamSinceTick;
    uint64_t    mLastHudRefreshTick        = 0;
    uint64_t    mLastPeriodicCheckTick     = 0;
    int         mLastAnnouncedCountdownSec = -1;
    bool        mCountdownTriggeredByTimeout = false;
    TeamId      mLastWinner                = TeamId::None;
    bool        mLastAborted               = false;
    std::string mLastWinnerName;
    std::string mLastEndingReason;
    std::string mLastEndingReasonKey;
    std::string mLastMvpName;
};

} // namespace gamemod_tacz
