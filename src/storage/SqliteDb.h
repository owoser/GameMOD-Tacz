#pragma once

#include "armory/LoadoutTypes.h"
#include "core/Types.h"
#include "room/RoomTypes.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;

namespace gamemod_tacz {

struct PlayerPreferenceRecord {
    std::string       uuid;
    std::string       lastName;
    UiStylePreference uiStylePref       = UiStylePreference::Auto;
    int               lastBuildPlatform = -1;
    std::string       lastLoadoutRef;
    int64_t           updatedAt         = 0;

    [[nodiscard]] bool operator==(PlayerPreferenceRecord const&) const noexcept = default;
};

struct PlayerSnapshotRecord {
    std::string          uuid;
    std::string          xuid;
    std::string          playerName;
    std::string          contextType = "room";
    std::string          roomId;
    std::string          state       = "ACTIVE";
    std::vector<uint8_t> inventoryNbt;
    std::vector<uint8_t> armorNbt;
    std::vector<uint8_t> offhandNbt;
    float                health      = 20.0f;
    int                  food        = 20;
    int                  xpLevel     = 0;
    int                  gamemode    = 0;
    Location             origin{};
    int64_t              createdAt   = 0;

    [[nodiscard]] bool operator==(PlayerSnapshotRecord const&) const noexcept = default;
};

struct PlayerCareerStatsRecord {
    std::string uuid;
    std::string lastName;
    int         matchesPlayed = 0;
    int         wins          = 0;
    int         kills         = 0;
    int         deaths        = 0;
    int         assists       = 0;
    int         headshots     = 0;
    int         bestStreak    = 0;
    int64_t     updatedAt     = 0;

    [[nodiscard]] bool operator==(PlayerCareerStatsRecord const&) const noexcept = default;
};

struct MatchHistoryRecord {
    int64_t     matchId     = 0;
    std::string roomId;
    std::string mode;
    std::string winnerTeam;
    int         redScore    = 0;
    int         blueScore   = 0;
    std::string mvpUuid;
    std::string mvpName;
    int         durationSec = 0;
    int64_t     finishedAt  = 0;
    std::string winnerUuid;
    int         soloScore   = 0;

    [[nodiscard]] bool operator==(MatchHistoryRecord const&) const noexcept = default;
};

enum class WeaponUnlockResult : uint8_t { Unlocked, AlreadyOwned, InsufficientPoints, Error };

class SqliteDb {
public:
    SqliteDb() = default;
    ~SqliteDb();

    SqliteDb(SqliteDb const&)            = delete;
    SqliteDb& operator=(SqliteDb const&) = delete;
    SqliteDb(SqliteDb&&)                 = delete;
    SqliteDb& operator=(SqliteDb&&)      = delete;

    [[nodiscard]] bool open(std::filesystem::path const& dbPath, std::string* outError = nullptr);
    void               close();
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] std::string lastError() const;

    // Player UI & loadout preferences
    [[nodiscard]] std::optional<PlayerPreferenceRecord> getPreference(std::string_view uuid) const;
    [[nodiscard]] bool                                  upsertPreference(PlayerPreferenceRecord const& rec);

    // Player custom loadouts (slot_index 1..5)
    [[nodiscard]] std::optional<PlayerCustomLoadout> getLoadout(std::string_view uuid, int slotIndex) const;
    [[nodiscard]] std::vector<PlayerCustomLoadout>   getAllLoadouts(std::string_view uuid) const;
    [[nodiscard]] bool                               upsertLoadout(PlayerCustomLoadout const& loadout);
    [[nodiscard]] bool                               deleteLoadout(std::string_view uuid, int slotIndex);

    // Crash-safe inventory & state snapshots
    [[nodiscard]] bool                                saveActiveSnapshot(PlayerSnapshotRecord const& rec);
    [[nodiscard]] std::optional<PlayerSnapshotRecord>
    getActiveSnapshot(std::string_view uuid, std::string* outError = nullptr) const;
    [[nodiscard]] bool                                markSnapshotRestoredAndDelete(std::string_view uuid);
    [[nodiscard]] bool                                hasActiveSnapshot(std::string_view uuid) const;

    // Career stats & leaderboard
    [[nodiscard]] std::optional<PlayerCareerStatsRecord> getPlayerStats(std::string_view uuid) const;
    [[nodiscard]] bool                                   recordMatchPlayerStats(
        std::string_view        uuid,
        std::string_view        name,
        bool                    won,
        PlayerMatchStats const& matchStats
    );
    [[nodiscard]] std::vector<PlayerCareerStatsRecord> getTopKillLeaders(int limit = 10) const;

    // Career kills are the earned balance. Purchases debit it in one atomic statement.
    [[nodiscard]] std::optional<int64_t> getWeaponPoints(std::string_view uuid) const;
    [[nodiscard]] bool hasWeaponUnlock(std::string_view uuid, std::string_view itemId) const;
    [[nodiscard]] WeaponUnlockResult unlockWeapon(std::string_view uuid, std::string_view itemId, int price);

    // Match history
    [[nodiscard]] bool insertMatchHistory(MatchHistoryRecord const& rec, int64_t* outMatchId = nullptr);
    [[nodiscard]] std::vector<MatchHistoryRecord> getRecentMatches(int limit = 10) const;

private:
    void closeLocked() noexcept;
    bool execSimpleLocked(char const* sql, std::string* outError = nullptr);
    bool initSchemaLocked(std::string* outError = nullptr);

    mutable std::mutex  mMutex;
    sqlite3*            mDb = nullptr;
    mutable std::string mLastError;
};

} // namespace gamemod_tacz
