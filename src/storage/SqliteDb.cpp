#include "storage/SqliteDb.h"

#include "storage/JsonStorage.h"

#include <algorithm>
#include <chrono>
#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <system_error>

namespace gamemod_tacz {

namespace {

[[nodiscard]] int64_t nowEpochSeconds() noexcept {
    auto const now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::seconds>(now).count();
}

class ScopedStmt {
public:
    ScopedStmt() = default;
    ~ScopedStmt() { reset(); }

    ScopedStmt(ScopedStmt const&)            = delete;
    ScopedStmt& operator=(ScopedStmt const&) = delete;

    [[nodiscard]] bool prepare(sqlite3* db, char const* sql, std::string& errOut) {
        reset();
        int const rc = sqlite3_prepare_v2(db, sql, -1, &mStmt, nullptr);
        if (rc != SQLITE_OK) {
            errOut = sqlite3_errmsg(db);
            mStmt  = nullptr;
            return false;
        }
        return true;
    }

    [[nodiscard]] sqlite3_stmt* get() const noexcept { return mStmt; }

    void reset() noexcept {
        if (mStmt != nullptr) {
            sqlite3_finalize(mStmt);
            mStmt = nullptr;
        }
    }

private:
    sqlite3_stmt* mStmt = nullptr;
};

[[nodiscard]] bool bindText(sqlite3_stmt* stmt, int index, std::string_view text) {
    static constexpr char kEmpty = '\0';
    char const* const     ptr    = text.empty() ? &kEmpty : text.data();
    return sqlite3_bind_text(stmt, index, ptr, static_cast<int>(text.size()), SQLITE_TRANSIENT) == SQLITE_OK;
}

[[nodiscard]] bool bindBlob(sqlite3_stmt* stmt, int index, std::vector<uint8_t> const& data) {
    static constexpr uint8_t kEmpty = 0;
    void const* const        ptr    = data.empty() ? static_cast<void const*>(&kEmpty) : static_cast<void const*>(data.data());
    return sqlite3_bind_blob(stmt, index, ptr, static_cast<int>(data.size()), SQLITE_TRANSIENT) == SQLITE_OK;
}

[[nodiscard]] std::string readText(sqlite3_stmt* stmt, int col) {
    unsigned char const* const raw   = sqlite3_column_text(stmt, col);
    int const                  bytes = sqlite3_column_bytes(stmt, col);
    if (raw == nullptr || bytes <= 0) {
        return {};
    }
    return std::string(reinterpret_cast<char const*>(raw), static_cast<size_t>(bytes));
}

[[nodiscard]] std::vector<uint8_t> readBlob(sqlite3_stmt* stmt, int col) {
    void const* const raw   = sqlite3_column_blob(stmt, col);
    int const         bytes = sqlite3_column_bytes(stmt, col);
    if (raw == nullptr || bytes <= 0) {
        return {};
    }
    auto const* const ptr = static_cast<uint8_t const*>(raw);
    return std::vector<uint8_t>(ptr, ptr + static_cast<size_t>(bytes));
}

[[nodiscard]] std::optional<CustomizedWeaponSpec> parseWeaponSpecJson(std::string const& rawJson) {
    if (rawJson.empty()) {
        return std::nullopt;
    }
    nlohmann::json const parsed = nlohmann::json::parse(rawJson, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object() || parsed.empty()) {
        return std::nullopt;
    }
    CustomizedWeaponSpec spec = parsed.get<CustomizedWeaponSpec>();
    if (spec.empty()) {
        return std::nullopt;
    }
    return spec;
}

[[nodiscard]] std::vector<std::string> parseStringArrayJson(std::string const& rawJson) {
    std::vector<std::string> out;
    if (rawJson.empty()) {
        return out;
    }
    nlohmann::json const parsed = nlohmann::json::parse(rawJson, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_array()) {
        return out;
    }
    out.reserve(parsed.size());
    for (auto const& elem : parsed) {
        if (elem.is_string()) {
            out.push_back(elem.get<std::string>());
        }
    }
    return out;
}

[[nodiscard]] PlayerCustomLoadout readLoadoutRow(sqlite3_stmt* stmt) {
    PlayerCustomLoadout rec;
    rec.uuid      = readText(stmt, 0);
    rec.slotIndex = sqlite3_column_int(stmt, 1);
    rec.name      = readText(stmt, 2);
    if (auto parsedSource = parseLoadoutSourceType(readText(stmt, 3)); parsedSource.has_value()) {
        rec.source = *parsedSource;
    }
    rec.baseKitId         = readText(stmt, 4);
    rec.primary           = parseWeaponSpecJson(readText(stmt, 5));
    rec.secondary         = parseWeaponSpecJson(readText(stmt, 6));
    rec.meleeArmoryId     = readText(stmt, 7);
    rec.tacticalArmoryIds = parseStringArrayJson(readText(stmt, 8));
    rec.updatedAtEpoch    = sqlite3_column_int64(stmt, 9);
    return rec;
}

[[nodiscard]] PlayerCareerStatsRecord readCareerStatsRow(sqlite3_stmt* stmt) {
    PlayerCareerStatsRecord rec;
    rec.uuid          = readText(stmt, 0);
    rec.lastName      = readText(stmt, 1);
    rec.matchesPlayed = sqlite3_column_int(stmt, 2);
    rec.wins          = sqlite3_column_int(stmt, 3);
    rec.kills         = sqlite3_column_int(stmt, 4);
    rec.deaths        = sqlite3_column_int(stmt, 5);
    rec.assists       = sqlite3_column_int(stmt, 6);
    rec.headshots     = sqlite3_column_int(stmt, 7);
    rec.bestStreak    = sqlite3_column_int(stmt, 8);
    rec.updatedAt     = sqlite3_column_int64(stmt, 9);
    return rec;
}

constexpr char const* kSchemaSql = R"SQL(
CREATE TABLE IF NOT EXISTS player_preferences (
    uuid                TEXT PRIMARY KEY,
    last_name           TEXT NOT NULL,
    ui_style_pref       TEXT NOT NULL DEFAULT 'auto',
    last_build_platform INTEGER NOT NULL DEFAULT -1,
    last_loadout_ref    TEXT NOT NULL DEFAULT '',
    updated_at          INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS player_loadouts (
    uuid           TEXT NOT NULL,
    slot_index     INTEGER NOT NULL CHECK (slot_index BETWEEN 1 AND 5),
    name           TEXT NOT NULL,
    source_type    TEXT NOT NULL,
    base_kit_id    TEXT NOT NULL DEFAULT '',
    primary_json   TEXT NOT NULL DEFAULT '{}',
    secondary_json TEXT NOT NULL DEFAULT '{}',
    melee_id       TEXT NOT NULL DEFAULT '',
    tacticals_json TEXT NOT NULL DEFAULT '[]',
    updated_at     INTEGER NOT NULL,
    PRIMARY KEY (uuid, slot_index)
);

CREATE TABLE IF NOT EXISTS player_snapshots (
    uuid              TEXT PRIMARY KEY,
    xuid              TEXT NOT NULL,
    player_name       TEXT NOT NULL,
    context_type      TEXT NOT NULL,
    room_id           TEXT NOT NULL DEFAULT '',
    state             TEXT NOT NULL DEFAULT 'ACTIVE',
    inventory_nbt     BLOB NOT NULL,
    armor_nbt         BLOB NOT NULL,
    offhand_nbt       BLOB NOT NULL,
    health            REAL NOT NULL,
    food              INTEGER NOT NULL,
    xp_level          INTEGER NOT NULL,
    gamemode          INTEGER NOT NULL,
    origin_dim        INTEGER NOT NULL,
    origin_x          REAL NOT NULL,
    origin_y          REAL NOT NULL,
    origin_z          REAL NOT NULL,
    origin_yaw        REAL NOT NULL,
    origin_pitch      REAL NOT NULL,
    created_at        INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS player_stats (
    uuid           TEXT PRIMARY KEY,
    last_name      TEXT NOT NULL,
    matches_played INTEGER NOT NULL DEFAULT 0,
    wins           INTEGER NOT NULL DEFAULT 0,
    kills          INTEGER NOT NULL DEFAULT 0,
    deaths         INTEGER NOT NULL DEFAULT 0,
    assists        INTEGER NOT NULL DEFAULT 0,
    headshots      INTEGER NOT NULL DEFAULT 0,
    best_streak    INTEGER NOT NULL DEFAULT 0,
    updated_at     INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS player_weapon_unlocks (
    uuid          TEXT NOT NULL,
    item_id       TEXT NOT NULL,
    points_paid   INTEGER NOT NULL CHECK (points_paid BETWEEN 1 AND 1000000),
    unlocked_at   INTEGER NOT NULL,
    PRIMARY KEY (uuid, item_id)
);

CREATE TABLE IF NOT EXISTS match_history (
    match_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    room_id       TEXT NOT NULL,
    mode          TEXT NOT NULL,
    winner_team   TEXT NOT NULL,
    red_score     INTEGER NOT NULL,
    blue_score    INTEGER NOT NULL,
    mvp_uuid      TEXT NOT NULL DEFAULT '',
    mvp_name      TEXT NOT NULL DEFAULT '',
    duration_sec  INTEGER NOT NULL,
    finished_at   INTEGER NOT NULL,
    winner_uuid   TEXT NOT NULL DEFAULT '',
    solo_score    INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_player_stats_kills ON player_stats(kills DESC, wins DESC);
CREATE INDEX IF NOT EXISTS idx_match_history_finished ON match_history(finished_at DESC, match_id DESC);
)SQL";

} // namespace

SqliteDb::~SqliteDb() {
    close();
}

void SqliteDb::closeLocked() noexcept {
    if (mDb != nullptr) {
        sqlite3_close(mDb);
        mDb = nullptr;
    }
}

bool SqliteDb::execSimpleLocked(char const* sql, std::string* outError) {
    char*     errMsg = nullptr;
    int const rc     = sqlite3_exec(mDb, sql, nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        mLastError = errMsg != nullptr ? std::string(errMsg) : std::string(sqlite3_errmsg(mDb));
        if (errMsg != nullptr) {
            sqlite3_free(errMsg);
        }
        if (outError != nullptr) {
            *outError = mLastError;
        }
        return false;
    }
    return true;
}

bool SqliteDb::initSchemaLocked(std::string* outError) {
    if (!execSimpleLocked("PRAGMA journal_mode=WAL;", outError)) {
        return false;
    }
    // A player's inventory is cleared only after committing its snapshot. Full sync
    // is required so a power failure does not roll back this acknowledged write.
    if (!execSimpleLocked("PRAGMA synchronous=FULL;", outError)) {
        return false;
    }
    if (!execSimpleLocked("PRAGMA foreign_keys=ON;", outError)) {
        return false;
    }
    if (!execSimpleLocked("PRAGMA busy_timeout=5000;", outError)) {
        return false;
    }
    if (!execSimpleLocked(kSchemaSql, outError)) return false;

    // Upgrade 0.1.0 databases in place without losing existing match or snapshot data.
    // Re-check under the write lock so two readers cannot try the same migration.
    if (!execSimpleLocked("BEGIN IMMEDIATE;", outError)) return false;
    auto addColumn = [&](char const* name, char const* sql) {
        int const rc = sqlite3_table_column_metadata(mDb, nullptr, "match_history", name, nullptr, nullptr, nullptr,
                                                     nullptr, nullptr);
        return rc == SQLITE_OK || execSimpleLocked(sql, outError);
    };
    if (!addColumn("winner_uuid", "ALTER TABLE match_history ADD COLUMN winner_uuid TEXT NOT NULL DEFAULT '';")
        || !addColumn("solo_score", "ALTER TABLE match_history ADD COLUMN solo_score INTEGER NOT NULL DEFAULT 0;")
        || !execSimpleLocked("COMMIT;", outError)) {
        auto message = mLastError;
        (void)execSimpleLocked("ROLLBACK;", nullptr);
        mLastError = std::move(message);
        return false;
    }
    return true;
}

bool SqliteDb::open(std::filesystem::path const& dbPath, std::string* outError) {
    std::lock_guard<std::mutex> lock(mMutex);
    closeLocked();
    mLastError.clear();

    std::string const utf8Path = JsonStorage::pathToUtf8(dbPath);
    if (utf8Path.empty()) {
        mLastError = "SQLite database path is empty";
        if (outError != nullptr) {
            *outError = mLastError;
        }
        return false;
    }

    if (utf8Path != ":memory:") {
        auto const parent = dbPath.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                mLastError = "Failed to create database directory '" + JsonStorage::pathToUtf8(parent) + "': " + ec.message();
                if (outError != nullptr) {
                    *outError = mLastError;
                }
                return false;
            }
        }
    }

    int const rc = sqlite3_open_v2(
        utf8Path.c_str(),
        &mDb,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
        nullptr
    );
    if (rc != SQLITE_OK) {
        mLastError = mDb != nullptr ? std::string(sqlite3_errmsg(mDb)) : std::string("sqlite3_open_v2 failed");
        closeLocked();
        if (outError != nullptr) {
            *outError = mLastError;
        }
        return false;
    }

    if (!initSchemaLocked(outError)) {
        closeLocked();
        return false;
    }

    return true;
}

void SqliteDb::close() {
    std::lock_guard<std::mutex> lock(mMutex);
    closeLocked();
}

bool SqliteDb::isOpen() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mDb != nullptr;
}

std::string SqliteDb::lastError() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mLastError;
}

std::optional<PlayerPreferenceRecord> SqliteDb::getPreference(std::string_view uuid) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || uuid.empty()) {
        return std::nullopt;
    }

    static constexpr char const* kSql =
        "SELECT uuid, last_name, ui_style_pref, last_build_platform, last_loadout_ref, updated_at "
        "FROM player_preferences WHERE uuid = ?;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return std::nullopt;
    }
    if (!bindText(stmt.get(), 1, uuid)) {
        mLastError = sqlite3_errmsg(mDb);
        return std::nullopt;
    }

    int const rc = sqlite3_step(stmt.get());
    if (rc == SQLITE_ROW) {
        PlayerPreferenceRecord rec;
        rec.uuid     = readText(stmt.get(), 0);
        rec.lastName = readText(stmt.get(), 1);
        if (auto parsed = parseUiStylePreference(readText(stmt.get(), 2)); parsed.has_value()) {
            rec.uiStylePref = *parsed;
        }
        rec.lastBuildPlatform = sqlite3_column_int(stmt.get(), 3);
        rec.lastLoadoutRef    = readText(stmt.get(), 4);
        rec.updatedAt         = sqlite3_column_int64(stmt.get(), 5);
        return rec;
    }
    if (rc != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
    }
    return std::nullopt;
}

bool SqliteDb::upsertPreference(PlayerPreferenceRecord const& rec) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || rec.uuid.empty()) {
        mLastError = mDb == nullptr ? "Database is not open" : "Preference uuid is empty";
        return false;
    }

    static constexpr char const* kSql =
        "INSERT INTO player_preferences "
        "(uuid, last_name, ui_style_pref, last_build_platform, last_loadout_ref, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(uuid) DO UPDATE SET "
        "last_name = excluded.last_name, "
        "ui_style_pref = excluded.ui_style_pref, "
        "last_build_platform = excluded.last_build_platform, "
        "last_loadout_ref = excluded.last_loadout_ref, "
        "updated_at = excluded.updated_at;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return false;
    }

    int64_t const ts = rec.updatedAt > 0 ? rec.updatedAt : nowEpochSeconds();

    bool const ok = bindText(stmt.get(), 1, rec.uuid)
                 && bindText(stmt.get(), 2, rec.lastName)
                 && bindText(stmt.get(), 3, toString(rec.uiStylePref))
                 && (sqlite3_bind_int(stmt.get(), 4, rec.lastBuildPlatform) == SQLITE_OK)
                 && bindText(stmt.get(), 5, rec.lastLoadoutRef)
                 && (sqlite3_bind_int64(stmt.get(), 6, ts) == SQLITE_OK);
    if (!ok) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }
    return true;
}

std::optional<PlayerCustomLoadout> SqliteDb::getLoadout(std::string_view uuid, int slotIndex) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || uuid.empty() || slotIndex < 1 || slotIndex > 5) {
        return std::nullopt;
    }

    static constexpr char const* kSql =
        "SELECT uuid, slot_index, name, source_type, base_kit_id, primary_json, secondary_json, "
        "melee_id, tacticals_json, updated_at "
        "FROM player_loadouts WHERE uuid = ? AND slot_index = ?;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return std::nullopt;
    }
    if (!bindText(stmt.get(), 1, uuid) || sqlite3_bind_int(stmt.get(), 2, slotIndex) != SQLITE_OK) {
        mLastError = sqlite3_errmsg(mDb);
        return std::nullopt;
    }

    int const rc = sqlite3_step(stmt.get());
    if (rc == SQLITE_ROW) {
        return readLoadoutRow(stmt.get());
    }
    if (rc != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
    }
    return std::nullopt;
}

std::vector<PlayerCustomLoadout> SqliteDb::getAllLoadouts(std::string_view uuid) const {
    std::lock_guard<std::mutex>      lock(mMutex);
    std::vector<PlayerCustomLoadout> results;
    if (mDb == nullptr || uuid.empty()) {
        return results;
    }

    static constexpr char const* kSql =
        "SELECT uuid, slot_index, name, source_type, base_kit_id, primary_json, secondary_json, "
        "melee_id, tacticals_json, updated_at "
        "FROM player_loadouts WHERE uuid = ? ORDER BY slot_index ASC;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return results;
    }
    if (!bindText(stmt.get(), 1, uuid)) {
        mLastError = sqlite3_errmsg(mDb);
        return results;
    }

    while (true) {
        int const rc = sqlite3_step(stmt.get());
        if (rc == SQLITE_ROW) {
            results.push_back(readLoadoutRow(stmt.get()));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            mLastError = sqlite3_errmsg(mDb);
            break;
        }
    }

    return results;
}

bool SqliteDb::upsertLoadout(PlayerCustomLoadout const& loadout) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr) {
        mLastError = "Database is not open";
        return false;
    }
    if (loadout.uuid.empty() || loadout.slotIndex < 1 || loadout.slotIndex > 5) {
        mLastError = "Invalid loadout uuid or slotIndex (must be 1..5)";
        return false;
    }

    std::string const primaryJson =
        loadout.primary.has_value()
            ? nlohmann::json(*loadout.primary).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
            : std::string("{}");
    std::string const secondaryJson =
        loadout.secondary.has_value()
            ? nlohmann::json(*loadout.secondary).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
            : std::string("{}");
    std::string const tacticalsJson =
        nlohmann::json(loadout.tacticalArmoryIds).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    int64_t const ts = loadout.updatedAtEpoch > 0 ? loadout.updatedAtEpoch : nowEpochSeconds();

    static constexpr char const* kSql =
        "INSERT INTO player_loadouts "
        "(uuid, slot_index, name, source_type, base_kit_id, primary_json, secondary_json, "
        "melee_id, tacticals_json, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(uuid, slot_index) DO UPDATE SET "
        "name = excluded.name, "
        "source_type = excluded.source_type, "
        "base_kit_id = excluded.base_kit_id, "
        "primary_json = excluded.primary_json, "
        "secondary_json = excluded.secondary_json, "
        "melee_id = excluded.melee_id, "
        "tacticals_json = excluded.tacticals_json, "
        "updated_at = excluded.updated_at;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return false;
    }

    bool const ok = bindText(stmt.get(), 1, loadout.uuid)
                 && (sqlite3_bind_int(stmt.get(), 2, loadout.slotIndex) == SQLITE_OK)
                 && bindText(stmt.get(), 3, loadout.name)
                 && bindText(stmt.get(), 4, toString(loadout.source))
                 && bindText(stmt.get(), 5, loadout.baseKitId)
                 && bindText(stmt.get(), 6, primaryJson)
                 && bindText(stmt.get(), 7, secondaryJson)
                 && bindText(stmt.get(), 8, loadout.meleeArmoryId)
                 && bindText(stmt.get(), 9, tacticalsJson)
                 && (sqlite3_bind_int64(stmt.get(), 10, ts) == SQLITE_OK);
    if (!ok) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }
    return true;
}

bool SqliteDb::deleteLoadout(std::string_view uuid, int slotIndex) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || uuid.empty() || slotIndex < 1 || slotIndex > 5) {
        return false;
    }

    static constexpr char const* kSql = "DELETE FROM player_loadouts WHERE uuid = ? AND slot_index = ?;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return false;
    }
    if (!bindText(stmt.get(), 1, uuid) || sqlite3_bind_int(stmt.get(), 2, slotIndex) != SQLITE_OK) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }
    return sqlite3_changes(mDb) > 0;
}

bool SqliteDb::saveActiveSnapshot(PlayerSnapshotRecord const& rec) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || rec.uuid.empty()) {
        mLastError = mDb == nullptr ? "Database is not open" : "Snapshot uuid is empty";
        return false;
    }

    static constexpr char const* kSql =
        "INSERT INTO player_snapshots "
        "(uuid, xuid, player_name, context_type, room_id, state, inventory_nbt, armor_nbt, offhand_nbt, "
        "health, food, xp_level, gamemode, origin_dim, origin_x, origin_y, origin_z, origin_yaw, origin_pitch, created_at) "
        "VALUES (?, ?, ?, ?, ?, 'ACTIVE', ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return false;
    }

    int64_t const ts          = rec.createdAt > 0 ? rec.createdAt : nowEpochSeconds();
    std::string_view const ctx = rec.contextType.empty() ? std::string_view("room") : std::string_view(rec.contextType);

    bool const ok = bindText(stmt.get(), 1, rec.uuid)
                 && bindText(stmt.get(), 2, rec.xuid)
                 && bindText(stmt.get(), 3, rec.playerName)
                 && bindText(stmt.get(), 4, ctx)
                 && bindText(stmt.get(), 5, rec.roomId)
                 && bindBlob(stmt.get(), 6, rec.inventoryNbt)
                 && bindBlob(stmt.get(), 7, rec.armorNbt)
                 && bindBlob(stmt.get(), 8, rec.offhandNbt)
                 && (sqlite3_bind_double(stmt.get(), 9, static_cast<double>(rec.health)) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 10, rec.food) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 11, rec.xpLevel) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 12, rec.gamemode) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 13, rec.origin.dimension) == SQLITE_OK)
                 && (sqlite3_bind_double(stmt.get(), 14, static_cast<double>(rec.origin.x)) == SQLITE_OK)
                 && (sqlite3_bind_double(stmt.get(), 15, static_cast<double>(rec.origin.y)) == SQLITE_OK)
                 && (sqlite3_bind_double(stmt.get(), 16, static_cast<double>(rec.origin.z)) == SQLITE_OK)
                 && (sqlite3_bind_double(stmt.get(), 17, static_cast<double>(rec.origin.yaw)) == SQLITE_OK)
                 && (sqlite3_bind_double(stmt.get(), 18, static_cast<double>(rec.origin.pitch)) == SQLITE_OK)
                 && (sqlite3_bind_int64(stmt.get(), 19, ts) == SQLITE_OK);
    if (!ok) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }
    return true;
}

std::optional<PlayerSnapshotRecord> SqliteDb::getActiveSnapshot(std::string_view uuid, std::string* outError) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (outError) outError->clear();
    const auto fail = [&](std::string const& message) -> std::optional<PlayerSnapshotRecord> {
        mLastError = message;
        if (outError) *outError = message;
        return std::nullopt;
    };
    if (mDb == nullptr || uuid.empty()) {
        return fail(mDb ? "Snapshot uuid is empty" : "Database is not open");
    }

    static constexpr char const* kSql =
        "SELECT uuid, xuid, player_name, context_type, room_id, state, inventory_nbt, armor_nbt, offhand_nbt, "
        "health, food, xp_level, gamemode, origin_dim, origin_x, origin_y, origin_z, origin_yaw, origin_pitch, created_at "
        "FROM player_snapshots WHERE uuid = ? AND state = 'ACTIVE';";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return fail(mLastError);
    }
    if (!bindText(stmt.get(), 1, uuid)) {
        return fail(sqlite3_errmsg(mDb));
    }

    int const rc = sqlite3_step(stmt.get());
    if (rc == SQLITE_ROW) {
        PlayerSnapshotRecord rec;
        rec.uuid             = readText(stmt.get(), 0);
        rec.xuid             = readText(stmt.get(), 1);
        rec.playerName       = readText(stmt.get(), 2);
        rec.contextType      = readText(stmt.get(), 3);
        rec.roomId           = readText(stmt.get(), 4);
        rec.state            = readText(stmt.get(), 5);
        rec.inventoryNbt     = readBlob(stmt.get(), 6);
        rec.armorNbt         = readBlob(stmt.get(), 7);
        rec.offhandNbt       = readBlob(stmt.get(), 8);
        rec.health           = static_cast<float>(sqlite3_column_double(stmt.get(), 9));
        rec.food             = sqlite3_column_int(stmt.get(), 10);
        rec.xpLevel          = sqlite3_column_int(stmt.get(), 11);
        rec.gamemode         = sqlite3_column_int(stmt.get(), 12);
        rec.origin.dimension = sqlite3_column_int(stmt.get(), 13);
        rec.origin.x         = static_cast<float>(sqlite3_column_double(stmt.get(), 14));
        rec.origin.y         = static_cast<float>(sqlite3_column_double(stmt.get(), 15));
        rec.origin.z         = static_cast<float>(sqlite3_column_double(stmt.get(), 16));
        rec.origin.yaw       = static_cast<float>(sqlite3_column_double(stmt.get(), 17));
        rec.origin.pitch     = static_cast<float>(sqlite3_column_double(stmt.get(), 18));
        rec.createdAt        = sqlite3_column_int64(stmt.get(), 19);
        return rec;
    }
    if (rc != SQLITE_DONE) return fail(sqlite3_errmsg(mDb));
    return std::nullopt;
}

bool SqliteDb::markSnapshotRestoredAndDelete(std::string_view uuid) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || uuid.empty()) {
        return false;
    }

    if (!execSimpleLocked("BEGIN IMMEDIATE;")) {
        return false;
    }

    auto rollbackAndFail = [this]() -> bool {
        std::string ignored;
        (void)execSimpleLocked("ROLLBACK;", &ignored);
        return false;
    };

    {
        ScopedStmt updateStmt;
        if (!updateStmt.prepare(mDb, "UPDATE player_snapshots SET state = 'RESTORED' WHERE uuid = ?;", mLastError)) {
            return rollbackAndFail();
        }
        if (!bindText(updateStmt.get(), 1, uuid) || sqlite3_step(updateStmt.get()) != SQLITE_DONE) {
            mLastError = sqlite3_errmsg(mDb);
            return rollbackAndFail();
        }
    }

    {
        ScopedStmt deleteStmt;
        if (!deleteStmt.prepare(mDb, "DELETE FROM player_snapshots WHERE uuid = ?;", mLastError)) {
            return rollbackAndFail();
        }
        if (!bindText(deleteStmt.get(), 1, uuid) || sqlite3_step(deleteStmt.get()) != SQLITE_DONE) {
            mLastError = sqlite3_errmsg(mDb);
            return rollbackAndFail();
        }
    }

    if (!execSimpleLocked("COMMIT;")) {
        return rollbackAndFail();
    }
    return true;
}

bool SqliteDb::hasActiveSnapshot(std::string_view uuid) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || uuid.empty()) {
        return false;
    }

    static constexpr char const* kSql =
        "SELECT 1 FROM player_snapshots WHERE uuid = ? AND state = 'ACTIVE' LIMIT 1;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return false;
    }
    if (!bindText(stmt.get(), 1, uuid)) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    int const rc = sqlite3_step(stmt.get());
    if (rc == SQLITE_ROW) {
        return true;
    }
    if (rc != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
    }
    return false;
}

std::optional<PlayerCareerStatsRecord> SqliteDb::getPlayerStats(std::string_view uuid) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || uuid.empty()) {
        return std::nullopt;
    }

    static constexpr char const* kSql =
        "SELECT uuid, last_name, matches_played, wins, kills, deaths, assists, headshots, best_streak, updated_at "
        "FROM player_stats WHERE uuid = ?;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return std::nullopt;
    }
    if (!bindText(stmt.get(), 1, uuid)) {
        mLastError = sqlite3_errmsg(mDb);
        return std::nullopt;
    }

    int const rc = sqlite3_step(stmt.get());
    if (rc == SQLITE_ROW) {
        return readCareerStatsRow(stmt.get());
    }
    if (rc != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
    }
    return std::nullopt;
}

bool SqliteDb::recordMatchPlayerStats(
    std::string_view        uuid,
    std::string_view        name,
    bool                    won,
    PlayerMatchStats const& matchStats
) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr || uuid.empty()) {
        mLastError = mDb == nullptr ? "Database is not open" : "Player stats uuid is empty";
        return false;
    }

    static constexpr char const* kSql =
        "INSERT INTO player_stats "
        "(uuid, last_name, matches_played, wins, kills, deaths, assists, headshots, best_streak, updated_at) "
        "VALUES (?, ?, 1, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(uuid) DO UPDATE SET "
        "last_name = excluded.last_name, "
        "matches_played = matches_played + 1, "
        "wins = wins + excluded.wins, "
        "kills = kills + excluded.kills, "
        "deaths = deaths + excluded.deaths, "
        "assists = assists + excluded.assists, "
        "headshots = headshots + excluded.headshots, "
        "best_streak = MAX(best_streak, excluded.best_streak), "
        "updated_at = excluded.updated_at;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return false;
    }

    int const     winInc     = won ? 1 : 0;
    int const     bestStreak = std::max(matchStats.maxStreak, matchStats.streak);
    int64_t const ts         = nowEpochSeconds();

    bool const ok = bindText(stmt.get(), 1, uuid)
                 && bindText(stmt.get(), 2, name)
                 && (sqlite3_bind_int(stmt.get(), 3, winInc) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 4, matchStats.kills) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 5, matchStats.deaths) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 6, matchStats.assists) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 7, matchStats.headshots) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 8, bestStreak) == SQLITE_OK)
                 && (sqlite3_bind_int64(stmt.get(), 9, ts) == SQLITE_OK);
    if (!ok) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }
    return true;
}

std::vector<PlayerCareerStatsRecord> SqliteDb::getTopKillLeaders(int limit) const {
    std::lock_guard<std::mutex>          lock(mMutex);
    std::vector<PlayerCareerStatsRecord> results;
    if (mDb == nullptr || limit <= 0) {
        return results;
    }

    static constexpr char const* kSql =
        "SELECT uuid, last_name, matches_played, wins, kills, deaths, assists, headshots, best_streak, updated_at "
        "FROM player_stats ORDER BY kills DESC, wins DESC, deaths ASC, uuid ASC LIMIT ?;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return results;
    }
    if (sqlite3_bind_int(stmt.get(), 1, limit) != SQLITE_OK) {
        mLastError = sqlite3_errmsg(mDb);
        return results;
    }

    while (true) {
        int const rc = sqlite3_step(stmt.get());
        if (rc == SQLITE_ROW) {
            results.push_back(readCareerStatsRow(stmt.get()));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            mLastError = sqlite3_errmsg(mDb);
            break;
        }
    }
    return results;
}

std::optional<int64_t> SqliteDb::getWeaponPoints(std::string_view uuid) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mDb || uuid.empty()) return std::nullopt;
    static constexpr auto kSql =
        "SELECT COALESCE((SELECT kills FROM player_stats WHERE uuid=?1), 0) "
        "- COALESCE((SELECT SUM(points_paid) FROM player_weapon_unlocks WHERE uuid=?1), 0);";
    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) return std::nullopt;
    if (!bindText(stmt.get(), 1, uuid) || sqlite3_step(stmt.get()) != SQLITE_ROW) {
        mLastError = sqlite3_errmsg(mDb);
        return std::nullopt;
    }
    return std::max<int64_t>(0, sqlite3_column_int64(stmt.get(), 0));
}

bool SqliteDb::hasWeaponUnlock(std::string_view uuid, std::string_view itemId) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mDb || uuid.empty() || itemId.empty()) return false;
    ScopedStmt stmt;
    if (!stmt.prepare(mDb, "SELECT 1 FROM player_weapon_unlocks WHERE uuid=? AND item_id=?;", mLastError)) return false;
    if (!bindText(stmt.get(), 1, uuid) || !bindText(stmt.get(), 2, itemId)) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }
    int const rc = sqlite3_step(stmt.get());
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) mLastError = sqlite3_errmsg(mDb);
    return rc == SQLITE_ROW;
}

WeaponUnlockResult SqliteDb::unlockWeapon(std::string_view uuid, std::string_view itemId, int price) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mDb || uuid.empty() || itemId.empty() || price < 1 || price > 1000000) {
        mLastError = "Weapon unlock arguments or database state are invalid";
        return WeaponUnlockResult::Error;
    }
    // INSERT obtains SQLite's write lock before evaluating the SELECT. Competing
    // purchases cannot both spend the same points, even across DB connections.
    static constexpr auto kSql =
        "INSERT INTO player_weapon_unlocks (uuid, item_id, points_paid, unlocked_at) "
        "SELECT ?1, ?2, ?3, ?4 WHERE COALESCE((SELECT kills FROM player_stats WHERE uuid=?1), 0) "
        "- COALESCE((SELECT SUM(points_paid) FROM player_weapon_unlocks WHERE uuid=?1), 0) >= ?3 "
        "ON CONFLICT(uuid, item_id) DO NOTHING;";
    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) return WeaponUnlockResult::Error;
    if (!bindText(stmt.get(), 1, uuid) || !bindText(stmt.get(), 2, itemId)
        || sqlite3_bind_int(stmt.get(), 3, price) != SQLITE_OK
        || sqlite3_bind_int64(stmt.get(), 4, nowEpochSeconds()) != SQLITE_OK
        || sqlite3_step(stmt.get()) != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
        return WeaponUnlockResult::Error;
    }
    if (sqlite3_changes(mDb) == 1) return WeaponUnlockResult::Unlocked;

    ScopedStmt existing;
    if (!existing.prepare(mDb, "SELECT 1 FROM player_weapon_unlocks WHERE uuid=? AND item_id=?;", mLastError)) {
        return WeaponUnlockResult::Error;
    }
    if (bindText(existing.get(), 1, uuid) && bindText(existing.get(), 2, itemId)) {
        int const rc = sqlite3_step(existing.get());
        if (rc == SQLITE_ROW) return WeaponUnlockResult::AlreadyOwned;
        if (rc == SQLITE_DONE) return WeaponUnlockResult::InsufficientPoints;
    }
    mLastError = sqlite3_errmsg(mDb);
    return WeaponUnlockResult::Error;
}

bool SqliteDb::insertMatchHistory(MatchHistoryRecord const& rec, int64_t* outMatchId) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mDb == nullptr) {
        mLastError = "Database is not open";
        return false;
    }

    static constexpr char const* kSql =
        "INSERT INTO match_history "
        "(room_id, mode, winner_team, red_score, blue_score, mvp_uuid, mvp_name, duration_sec, finished_at, "
        "winner_uuid, solo_score) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return false;
    }

    int64_t const ts = rec.finishedAt > 0 ? rec.finishedAt : nowEpochSeconds();

    bool const ok = bindText(stmt.get(), 1, rec.roomId)
                 && bindText(stmt.get(), 2, rec.mode)
                 && bindText(stmt.get(), 3, rec.winnerTeam)
                 && (sqlite3_bind_int(stmt.get(), 4, rec.redScore) == SQLITE_OK)
                 && (sqlite3_bind_int(stmt.get(), 5, rec.blueScore) == SQLITE_OK)
                 && bindText(stmt.get(), 6, rec.mvpUuid)
                 && bindText(stmt.get(), 7, rec.mvpName)
                 && (sqlite3_bind_int(stmt.get(), 8, rec.durationSec) == SQLITE_OK)
                 && (sqlite3_bind_int64(stmt.get(), 9, ts) == SQLITE_OK)
                 && bindText(stmt.get(), 10, rec.winnerUuid)
                 && (sqlite3_bind_int(stmt.get(), 11, rec.soloScore) == SQLITE_OK);
    if (!ok) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
        mLastError = sqlite3_errmsg(mDb);
        return false;
    }

    if (outMatchId != nullptr) {
        *outMatchId = sqlite3_last_insert_rowid(mDb);
    }
    return true;
}

std::vector<MatchHistoryRecord> SqliteDb::getRecentMatches(int limit) const {
    std::lock_guard<std::mutex>     lock(mMutex);
    std::vector<MatchHistoryRecord> results;
    if (mDb == nullptr || limit <= 0) {
        return results;
    }

    static constexpr char const* kSql =
        "SELECT match_id, room_id, mode, winner_team, red_score, blue_score, "
        "mvp_uuid, mvp_name, duration_sec, finished_at, winner_uuid, solo_score "
        "FROM match_history ORDER BY finished_at DESC, match_id DESC LIMIT ?;";

    ScopedStmt stmt;
    if (!stmt.prepare(mDb, kSql, mLastError)) {
        return results;
    }
    if (sqlite3_bind_int(stmt.get(), 1, limit) != SQLITE_OK) {
        mLastError = sqlite3_errmsg(mDb);
        return results;
    }

    while (true) {
        int const rc = sqlite3_step(stmt.get());
        if (rc == SQLITE_ROW) {
            MatchHistoryRecord rec;
            rec.matchId     = sqlite3_column_int64(stmt.get(), 0);
            rec.roomId      = readText(stmt.get(), 1);
            rec.mode        = readText(stmt.get(), 2);
            rec.winnerTeam  = readText(stmt.get(), 3);
            rec.redScore    = sqlite3_column_int(stmt.get(), 4);
            rec.blueScore   = sqlite3_column_int(stmt.get(), 5);
            rec.mvpUuid     = readText(stmt.get(), 6);
            rec.mvpName     = readText(stmt.get(), 7);
            rec.durationSec = sqlite3_column_int(stmt.get(), 8);
            rec.finishedAt  = sqlite3_column_int64(stmt.get(), 9);
            rec.winnerUuid  = readText(stmt.get(), 10);
            rec.soloScore   = sqlite3_column_int(stmt.get(), 11);
            results.push_back(std::move(rec));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            mLastError = sqlite3_errmsg(mDb);
            break;
        }
    }
    return results;
}

} // namespace gamemod_tacz
