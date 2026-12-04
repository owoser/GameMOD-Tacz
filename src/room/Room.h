#pragma once

#include "mode/IGameMode.h"
#include "room/RoomTypes.h"
#include "ui/UiTypes.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class Level;
class Player;

namespace gamemod_tacz {

class SqliteDb;
namespace TaczAdapter { struct AmmoReward; }

class Room {
public:
    explicit Room(RoomConfig config, SqliteDb* db = nullptr);
    ~Room();

    [[nodiscard]] RoomConfig const& config() const noexcept { return mConfig; }
    [[nodiscard]] RoomConfig&       mutableConfig() noexcept { return mConfig; }
    [[nodiscard]] RoomState         state() const noexcept { return mState; }
    void                            setState(RoomState s) noexcept { mState = s; }

    [[nodiscard]] size_t playerCount() const noexcept { return mPlayers.size(); }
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
        bool               restoreSnapshotAndReturnLobby,
        uint64_t           currentTick,
        std::string&       outError
    );

    bool selectTeam(Player& player, TeamId team, uint64_t currentTick, std::string& outError);
    bool selectLoadout(Player& player, std::string const& loadoutRef, bool forRespawnSwitch, std::string& outError);
    bool toggleReady(Player& player, uint64_t currentTick, std::string& outError);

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
        TaczAdapter::AmmoReward const* ammoReward = nullptr
    );

    // Status & ViewModel builders
    [[nodiscard]] int                getRedScore() const noexcept;
    [[nodiscard]] int                getBlueScore() const noexcept;
    [[nodiscard]] int                getRemainingTimerSec(uint64_t currentTick) const noexcept;
    [[nodiscard]] RoomBrowserEntryVm toBrowserEntry(uint64_t currentTick) const;
    [[nodiscard]] WaitingHubVm       toWaitingHubVm(Player const& player, uint64_t currentTick) const;
    [[nodiscard]] TeamSelectVm       toTeamSelectVm(std::string const& uuid) const;

    void broadcastMessage(Level& level, std::string const& message) const;

private:
    [[nodiscard]] bool allReadyAndBalanced() const noexcept;
    [[nodiscard]] TeamId pickBalancedTeam() const noexcept;
    [[nodiscard]] bool   autoAssignUnreadyPlayers(Level& level);
    void                 enterPreparing(uint64_t currentTick);
    void                 enterCountdown(Level& level, uint64_t currentTick, bool triggeredByTimeout);
    void                 beginMatch(Level& level, uint64_t currentTick);
    void                 spawnPlayerIntoMatch(Level& level, Player& player, RoomPlayer& rp, uint64_t currentTick, bool newRound = false);
    void                 tickMode(Level& level, uint64_t currentTick);
    [[nodiscard]] bool   spawnSearchRound(Level& level, uint64_t currentTick);
    [[nodiscard]] bool   hasRequiredTeams() const noexcept;
    [[nodiscard]] bool   isEligibleParticipant(TeamId team) const noexcept;
    [[nodiscard]] bool   areOpponents(RoomPlayer const& a, RoomPlayer const& b) const noexcept;
    [[nodiscard]] float  matchProgress(uint64_t currentTick) const noexcept;
    [[nodiscard]] ModeHudInfo modeHudInfo(RoomPlayer const& rp, uint64_t currentTick) const;
    void                 beginEnding(Level& level, MatchOutcome const& outcome, uint64_t currentTick);
    void                 finishEndingAndReset(Level& level);
    void                 refreshAllHuds(Level& level, uint64_t currentTick);
    void                 refreshPlayerHud(Player& player, RoomPlayer const& rp, uint64_t currentTick);
    [[nodiscard]] std::vector<Player const*> collectAliveEnemies(Level& level, RoomPlayer const& participant) const;

    struct ModeState;
    RoomConfig                                 mConfig;
    SqliteDb*                                  mDb = nullptr;
    RoomState                                  mState = RoomState::Waiting;
    std::unique_ptr<ModeState>                  mMode;
    std::unordered_map<std::string, RoomPlayer> mPlayers;
    // FFA keeps departed entrants' score identity and stats until the match ends.
    std::unordered_map<std::string, RoomPlayer> mDepartedPlayers;

    uint64_t    mStateEnteredTick          = 0;
    uint64_t    mWaitTimeoutRemainingTicks = 0;
    uint64_t    mCountdownRemainingTicks   = 0;
    uint64_t    mMatchStartTick            = 0;
    uint64_t    mMembershipGeneration    = 0;
    uint64_t    mEndingRemainingTicks      = 0;
    uint64_t    mEmptyTeamSinceTick        = 0;
    uint64_t    mLastHudRefreshTick        = 0;
    uint64_t    mLastPeriodicCheckTick     = 0;
    int         mLastAnnouncedCountdownSec = -1;
    bool        mCountdownTriggeredByTimeout = false;
    TeamId      mLastWinner                = TeamId::None;
    bool        mLastAborted               = false;
    std::string mLastWinnerName;
    std::string mLastMvpName;
};

} // namespace gamemod_tacz
