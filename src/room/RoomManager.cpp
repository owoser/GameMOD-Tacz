#include "room/RoomManager.h"

#include "armory/GunsmithSandbox.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "setup/SetupSession.h"
#include "storage/JsonStorage.h"
#include "storage/PlayerSnapshotStore.h"
#include "ui/DeviceDetector.h"
#include "ui/UiRouter.h"

#include "ll/api/service/Bedrock.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#include <algorithm>
#include <charconv>
#include <cmath>
#include <exception>
#include <functional>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace gamemod_tacz {
namespace {

namespace fs = std::filesystem;

// Use Windows' ordinal case comparison, including for non-ASCII room IDs.
[[nodiscard]] bool sameFilename(fs::path const& left, fs::path const& right) {
#ifdef _WIN32
    auto const& a = left.native();
    auto const& b = right.native();
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE)
        == CSTR_EQUAL;
#else
    return detail::toAsciiLower(JsonStorage::pathToUtf8(left)) == detail::toAsciiLower(JsonStorage::pathToUtf8(right));
#endif
}

[[nodiscard]] bool validateRoomId(std::string const& id, std::string& error) {
    if (id.empty() || JsonStorage::sanitizeFilename(id) != id || id.find('~') != std::string::npos) {
        error = "房间 ID 为空或包含不安全的 Windows 文件名字符（包括短文件名标记 ~）";
        return false;
    }

    auto stem = detail::toAsciiLower(std::string_view(id).substr(0, id.find('.')));
    // Win32 also recognizes these devices before the first extension and after padding spaces.
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    bool const devicePort = stem.starts_with("com") || stem.starts_with("lpt");
    auto const  suffix     = devicePort ? std::string_view(stem).substr(3) : std::string_view{};
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$"
        || (devicePort && ((suffix.size() == 1 && suffix[0] >= '0' && suffix[0] <= '9') || suffix == "\xC2\xB9"
                           || suffix == "\xC2\xB2" || suffix == "\xC2\xB3"))) {
        error = "房间 ID 与 Windows 保留设备名冲突";
        return false;
    }

    try {
        auto const filename = JsonStorage::getRoomFilePath({}, id);
        if (filename.native().size() > 251) {
            // Room saves use sibling .tmp and .bak files, which must also fit in a component.
            error = "房间 ID 对应的文件名过长";
            return false;
        }
        // A strict dump validates UTF-8 even on filesystems that accept arbitrary path bytes.
        static_cast<void>(nlohmann::json(id).dump());
    } catch (std::exception const&) {
        error = "房间 ID 不是有效的 UTF-8 文件名";
        return false;
    }
    return true;
}

[[nodiscard]] bool isIdle(Room const& room) {
    if (room.playerCount() != 0) return false;
    switch (room.state()) {
    case RoomState::Waiting:
    case RoomState::Unconfigured:
    case RoomState::Maintenance:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool sameConfig(RoomConfig const& a, RoomConfig const& b) {
    return a.schemaVersion == b.schemaVersion && a.id == b.id && a.displayName == b.displayName && a.mode == b.mode
        && a.maxPlayers == b.maxPlayers && a.minPlayers == b.minPlayers && a.countdownSec == b.countdownSec
        && a.waitTimeoutSec == b.waitTimeoutSec && a.enabled == b.enabled && a.gatherPoint == b.gatherPoint
        && a.rolePoints == b.rolePoints && a.bounds == b.bounds && a.rules == b.rules;
}

[[nodiscard]] bool validRules(MatchRules const& r) {
    auto const nonnegative = [](float v) { return std::isfinite(v) && v >= 0.0f; };
    // TDM uses zero to disable the score limit or the time limit. Do not disable both.
    return r.targetScore >= 0 && r.matchDurationSec >= 0 && (r.targetScore > 0 || r.matchDurationSec > 0)
        && r.endingDurationSec >= 0 && r.respawnDelaySec >= 0 && nonnegative(r.spawnProtectionSec)
        && nonnegative(r.regenDelaySec) && nonnegative(r.regenHpPerSec) && nonnegative(r.jipMaxProgressRatio)
        && r.jipMaxProgressRatio <= 1.0f && r.afkKickSec >= 0 && r.emptyTeamForfeitSec >= 0 && r.assistWindowSec >= 0;
}

[[nodiscard]] bool validateConfig(RoomConfig const& cfg, std::string& error) {
    if (!validateRoomId(cfg.id, error)
        || !validateRoomParams(cfg.mode, cfg.maxPlayers, cfg.minPlayers, cfg.countdownSec, cfg.waitTimeoutSec, error)) {
        return false;
    }
    if (!validRules(cfg.rules) || cfg.bounds.outOfBoundsGraceSec < 0) {
        error = "房间规则值超出范围：分数与时间不能为负且不可同时关闭，回血速率不能为负，补位比例必须在 0 ~ 1";
        return false;
    }
    auto const finitePoint = [](Location const& point) {
        return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) && std::isfinite(point.yaw)
            && std::isfinite(point.pitch);
    };
    auto const& b = cfg.bounds;
    if ((cfg.gatherPoint && !finitePoint(*cfg.gatherPoint))
        || std::any_of(cfg.rolePoints.begin(), cfg.rolePoints.end(), [&](auto const& points) {
               return !std::all_of(points.second.begin(), points.second.end(), finitePoint);
           })
        || (b.enabled && (!std::isfinite(b.minX) || !std::isfinite(b.minY) || !std::isfinite(b.minZ)
                          || !std::isfinite(b.maxX) || !std::isfinite(b.maxY) || !std::isfinite(b.maxZ)))) {
        error = "房间点位和边界必须是有限坐标";
        return false;
    }
    std::vector<std::string> warnings;
    return validateRoomPoints(cfg, error, warnings);
}

// Preserve filename provenance: an ID embedded in JSON must not redirect a later save or deletion.
[[nodiscard]] std::optional<RoomConfig> readRoom(fs::path const& path, std::string& error) {
    try {
        auto json = JsonStorage::readJsonFile(path, &error);
        if (!json) return std::nullopt;
        if (!json->is_object()) {
            error = "房间 JSON 必须是对象";
            return std::nullopt;
        }
        if (auto mode = json->find("mode"); mode != json->end()
            && (!mode->is_string() || !parseGameMode(mode->get_ref<std::string const&>()))) {
            error = "未知的房间游戏模式";
            return std::nullopt;
        }
        if (auto id = json->find("id"); id != json->end() && !id->is_string()) {
            error = "房间 ID 必须是字符串";
            return std::nullopt;
        }
        RoomConfig cfg = json->get<RoomConfig>();
        auto const stem = JsonStorage::pathToUtf8(path.stem());
        if (cfg.id.empty()) cfg.id = stem;
        if (cfg.displayName.empty()) cfg.displayName = cfg.id;
        if (cfg.id != stem) {
            error = "房间 ID 与文件名不一致（包括大小写）: " + cfg.id;
            return std::nullopt;
        }
        cfg.bounds.normalize();
        if (!validateConfig(cfg, error)) return std::nullopt;
        return cfg;
    } catch (std::exception const& ex) {
        error = ex.what();
        return std::nullopt;
    }
}

[[nodiscard]] std::vector<fs::path> listRoomPaths(fs::path const& dir, std::vector<std::string>& errors) {
    std::vector<fs::path> paths;
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    if (ec == std::errc::no_such_file_or_directory) return paths;
    if (ec) {
        errors.push_back("无法读取房间目录: " + ec.message());
        return paths;
    }
    for (fs::directory_iterator const end; it != end; it.increment(ec)) {
        auto const& path = it->path();
        if (!sameFilename(path.extension(), ".json")) continue;
        std::error_code fileError;
        auto const status = it->symlink_status(fileError);
        if (fileError || !fs::is_regular_file(status)) {
            errors.push_back("不是可用的房间文件: " + JsonStorage::pathToUtf8(path));
            continue;
        }
        paths.push_back(path);
    }
    if (ec) errors.push_back("无法遍历房间目录: " + ec.message());
    std::sort(paths.begin(), paths.end());
    return paths;
}

[[nodiscard]] std::optional<fs::path> resolveRoomPath(fs::path const& dir, std::string const& id, std::string& error) {
    auto const path = JsonStorage::getRoomFilePath(dir, id);
    std::vector<std::string> scanErrors;
    auto const paths = listRoomPaths(dir, scanErrors);
    std::optional<fs::path> existing;
    for (auto const& candidate : paths) {
        if (!sameFilename(candidate.filename(), path.filename())) continue;
        if (existing || JsonStorage::pathToUtf8(candidate.stem()) != id) {
            error = "房间 ID 与现有文件名冲突: " + JsonStorage::pathToUtf8(candidate.filename());
            return std::nullopt;
        }
        existing = candidate;
    }
    if (!scanErrors.empty()) {
        error = std::move(scanErrors.front());
        return std::nullopt;
    }
    if (existing) {
        // Do not overwrite or delete a file whose recorded ID belongs to another room.
        auto json = JsonStorage::readJsonFile(*existing, &error);
        if (!json || !json->is_object()) {
            if (error.empty()) error = "现有房间文件不是 JSON 对象";
            return std::nullopt;
        }
        auto const stored = json->find("id");
        if (stored != json->end()
            && (!stored->is_string() || (!stored->get_ref<std::string const&>().empty() && *stored != id))) {
            error = "现有文件中的房间 ID 与文件名不一致";
            return std::nullopt;
        }
        return existing;
    }

    // Also check a physical alias which may resolve despite no matching directory entry.
    std::error_code ec;
    auto const status = fs::symlink_status(path, ec);
    if (fs::exists(status) || (ec && ec != std::errc::no_such_file_or_directory)) {
        error = "房间文件路径不可用: " + JsonStorage::pathToUtf8(path);
        return std::nullopt;
    }
    return path;
}

[[nodiscard]] bool safeWriteSiblings(fs::path const& path, std::string& error) {
    // The existing writer opens .tmp and may remove .bak. Do not follow links or touch other files there.
    for (auto const* extension : {".tmp", ".bak"}) {
        auto sibling = path;
        sibling += extension;
        std::error_code ec;
        auto const status = fs::symlink_status(sibling, ec);
        if (fs::exists(status) || (ec && ec != std::errc::no_such_file_or_directory)) {
            error = "房间写入临时路径被占用，请检查后再重试: " + JsonStorage::pathToUtf8(sibling);
            return false;
        }
    }
    return true;
}

[[nodiscard]] Level* currentLevel() {
    auto level = ll::service::getLevel();
    return level ? &*level : nullptr;
}

} // namespace

RoomManager& RoomManager::getInstance() {
    static RoomManager instance;
    return instance;
}

void RoomManager::initialize(fs::path const& dataDir, SqliteDb* db) {
    mRoomsDir = dataDir / "rooms";
    mDb       = db;
}

bool RoomManager::loadAllRooms(std::vector<std::string>* outErrors) { return reloadRooms(outErrors); }

bool RoomManager::reloadRooms(std::vector<std::string>* outErrors) {
    std::vector<std::string> errors;
    if (mRoomsDir.empty()) {
        errors.emplace_back("房间管理器尚未初始化");
        if (outErrors) *outErrors = std::move(errors);
        return false;
    }

    auto const paths = listRoomPaths(mRoomsDir, errors);
    std::unordered_map<std::string, RoomConfig> loaded;
    for (auto const& path : paths) {
        auto const filename = path.filename();
        if (std::any_of(paths.begin(), paths.end(), [&](fs::path const& other) {
                return other != path && sameFilename(filename, other.filename());
            })) {
            errors.push_back("房间文件名存在大小写冲突: " + JsonStorage::pathToUtf8(path.filename()));
            continue;
        }
        std::string error;
        auto        cfg = readRoom(path, error);
        if (!cfg) {
            errors.push_back(JsonStorage::pathToUtf8(path.filename()) + ": " + error);
            continue;
        }
        loaded.emplace(cfg->id, std::move(*cfg));
    }

    // An unreadable/invalid file is not proof of deletion. Never evict on a partial scan.
    bool const completeScan = errors.empty();
    for (auto it = mRooms.begin(); it != mRooms.end();) {
        auto& [id, room] = *it;
        auto const incoming = loaded.find(id);
        bool const editing = SetupSessionManager::getInstance().isRoomBeingEdited(id);
        if (incoming != loaded.end()) {
            if (!sameConfig(room->config(), incoming->second)) {
                if (!editing && isIdle(*room)) {
                    room = std::make_unique<Room>(std::move(incoming->second), mDb);
                } else {
                    errors.push_back("房间 " + id + " 正在使用，已保留原配置；空闲后可重新加载");
                }
            }
            loaded.erase(incoming);
            ++it;
        } else if (completeScan && !editing && isIdle(*room)) {
            it = mRooms.erase(it);
        } else {
            if (completeScan) errors.push_back("房间 " + id + " 正在使用，未移除其运行实例");
            ++it;
        }
    }

    for (auto& [id, cfg] : loaded) {
        auto const filename = JsonStorage::getRoomFilePath({}, id);
        bool const conflict = std::any_of(mRooms.begin(), mRooms.end(), [&](auto const& room) {
            return sameFilename(filename, JsonStorage::getRoomFilePath({}, room.first));
        });
        if (conflict) {
            errors.push_back("房间 " + id + " 与保留的运行实例文件名冲突");
            continue;
        }
        mRooms.emplace(id, std::make_unique<Room>(std::move(cfg), mDb));
    }

    bool const success = errors.empty();
    if (outErrors) *outErrors = std::move(errors);
    return success;
}

Room* RoomManager::findRoom(std::string const& roomId) {
    return const_cast<Room*>(std::as_const(*this).findRoom(roomId));
}

Room const* RoomManager::findRoom(std::string const& roomId) const {
    auto const it = mRooms.find(roomId);
    return it == mRooms.end() ? nullptr : it->second.get();
}

Room* RoomManager::findPlayerRoom(std::string const& playerUuid) {
    return const_cast<Room*>(std::as_const(*this).findPlayerRoom(playerUuid));
}

Room const* RoomManager::findPlayerRoom(std::string const& playerUuid) const {
    auto const it = mPlayerToRoom.find(playerUuid);
    if (it == mPlayerToRoom.end()) return nullptr;
    auto const* room = findRoom(it->second);
    return room && room->hasPlayer(playerUuid) ? room : nullptr;
}

std::vector<Room const*> RoomManager::listRooms() const {
    std::vector<Room const*> rooms;
    rooms.reserve(mRooms.size());
    for (auto const& entry : mRooms) rooms.push_back(entry.second.get());
    std::sort(rooms.begin(), rooms.end(), [](Room const* a, Room const* b) { return a->config().id < b->config().id; });
    return rooms;
}

bool RoomManager::commitRoom(RoomConfig const& cfg, std::string& outError) {
    outError.clear();
    if (mRoomsDir.empty()) {
        outError = "房间管理器尚未初始化";
        return false;
    }
    if (!validateConfig(cfg, outError)) return false;
    auto const filename = JsonStorage::getRoomFilePath({}, cfg.id);
    for (auto const& [id, room] : mRooms) {
        if (id == cfg.id) {
            if (!isIdle(*room)) {
                outError = "房间正在使用，无法修改配置";
                return false;
            }
        } else if (sameFilename(filename, JsonStorage::getRoomFilePath({}, id))) {
            outError = "房间 ID 与现有房间的 Windows 文件名冲突: " + id;
            return false;
        }
    }

    auto const path = resolveRoomPath(mRoomsDir, cfg.id, outError);
    if (!path || !safeWriteSiblings(*path, outError)) return false;
    RoomConfig normalized = cfg;
    if (normalized.displayName.empty()) normalized.displayName = normalized.id;
    normalized.bounds.normalize();
    auto room = std::make_unique<Room>(normalized, mDb);
    if (!JsonStorage::writeJsonAtomic(*path, nlohmann::json(normalized), &outError)) return false;
    mRooms.insert_or_assign(normalized.id, std::move(room));
    return true;
}

bool RoomManager::removeRoom(Level* level, std::string const& roomId, std::string& outError) {
    outError.clear();
    auto const room = mRooms.find(roomId);
    if (room == mRooms.end()) {
        outError = "房间不存在: " + roomId;
        return false;
    }
    if (SetupSessionManager::getInstance().isRoomBeingEdited(roomId)) {
        outError = "房间正在编辑，无法移除";
        return false;
    }
    if (level == nullptr) level = currentLevel();
    if (level == nullptr && room->second->playerCount() != 0) {
        outError = "无法获取世界，不能安全移除有玩家的房间";
        return false;
    }

    auto const path = resolveRoomPath(mRoomsDir, roomId, outError);
    if (!path) return false;
    std::error_code ec;
    fs::remove(*path, ec); // A file already deleted externally does not block explicit runtime removal.
    if (ec) {
        outError = "无法删除房间文件: " + ec.message();
        return false;
    }
    room->second->shutdownReturnAll(level);
    std::erase_if(mPlayerToRoom, [&](auto const& member) { return member.second == roomId; });
    mRooms.erase(room);
    return true;
}

namespace {

template <class T>
[[nodiscard]] bool parseNumber(std::string_view input, T& target) {
    if (input.empty()) return false;
    T value{};
    auto const [end, ec] = std::from_chars(input.data(), input.data() + input.size(), value);
    if (ec != std::errc{} || end != input.data() + input.size()) return false;
    target = value;
    return true;
}

[[nodiscard]] bool parseBoolean(std::string_view input, bool& target) {
    auto const value = detail::toAsciiLower(input);
    if (value == "true" || value == "1" || value == "on") {
        target = true;
        return true;
    }
    if (value == "false" || value == "0" || value == "off") {
        target = false;
        return true;
    }
    return false;
}

[[nodiscard]] bool setRule(RoomConfig& cfg, std::string_view key, std::string_view value, std::string& error) {
    std::string field = detail::toAsciiLower(key);
    std::erase(field, '_');
    if (field == "matchtime") field = "matchdurationsec";
    if (field == "respawndelay") field = "respawndelaysec";
    if (field == "allowjip") field = "allowjoininprogress";

    auto& r = cfg.rules;
    bool valid;
    if (field == "displayname" || field == "name") {
        valid = !value.empty();
        if (valid) cfg.displayName = value;
    } else if (field == "maxplayers")             valid = parseNumber(value, cfg.maxPlayers);
    else if (field == "minplayers")               valid = parseNumber(value, cfg.minPlayers);
    else if (field == "countdownsec")             valid = parseNumber(value, cfg.countdownSec);
    else if (field == "waittimeoutsec")           valid = parseNumber(value, cfg.waitTimeoutSec);
    else if (field == "enabled")                  valid = parseBoolean(value, cfg.enabled);
    else if (field == "targetscore")              valid = parseNumber(value, r.targetScore);
    else if (field == "matchdurationsec")         valid = parseNumber(value, r.matchDurationSec);
    else if (field == "endingdurationsec")        valid = parseNumber(value, r.endingDurationSec);
    else if (field == "respawndelaysec")           valid = parseNumber(value, r.respawnDelaySec);
    else if (field == "spawnprotectionsec")       valid = parseNumber(value, r.spawnProtectionSec);
    else if (field == "regendelaysec")             valid = parseNumber(value, r.regenDelaySec);
    else if (field == "regenhppersec")             valid = parseNumber(value, r.regenHpPerSec);
    else if (field == "friendlyfire")             valid = parseBoolean(value, r.friendlyFire);
    else if (field == "allowjoininprogress")      valid = parseBoolean(value, r.allowJoinInProgress);
    else if (field == "jipmaxprogressratio")      valid = parseNumber(value, r.jipMaxProgressRatio);
    else if (field == "enforceteambalance")       valid = parseBoolean(value, r.enforceTeamBalance);
    else if (field == "afkkicksec")                valid = parseNumber(value, r.afkKickSec);
    else if (field == "emptyteamforfeitsec")       valid = parseNumber(value, r.emptyTeamForfeitSec);
    else if (field == "assistwindowsec")           valid = parseNumber(value, r.assistWindowSec);
    else if (field == "refillammoonrespawn")      valid = parseBoolean(value, r.refillAmmoOnRespawn);
    else if (field == "bonusmagonkill")            valid = parseBoolean(value, r.bonusMagOnKill);
    else if (field == "equipteamarmormarker")     valid = parseBoolean(value, r.equipTeamArmorMarker);
    else if (field == "outofboundsgracesec")      valid = parseNumber(value, cfg.bounds.outOfBoundsGraceSec);
    else {
        error = "未知的房间规则: " + std::string(key);
        return false;
    }
    if (!valid) error = "房间规则值格式无效: " + std::string(key);
    return valid;
}

constexpr float kLobbyProtectRadius  = 16.0f;
constexpr float kGatherProtectRadius = 8.0f;
constexpr float kSpawnProtectRadius  = 8.0f;

[[nodiscard]] bool withinRadius(Location const& center, Location const& point, float radius) {
    return center.distanceSqTo(point) <= radius * radius;
}

[[nodiscard]] bool inGlobalLobby(Location const& point) {
    auto const& lobby = ConfigManager::getInstance().get().globalLobby;
    return lobby.configured && lobby.protectLobby && withinRadius(lobby.spawn, point, kLobbyProtectRadius);
}

} // namespace

bool RoomManager::updateRoomRule(
    std::string const& roomId,
    std::string const& key,
    std::string const& value,
    std::string&       outError
) {
    outError.clear();
    auto const* room = findRoom(roomId);
    if (!room) {
        outError = "房间不存在: " + roomId;
        return false;
    }
    if (SetupSessionManager::getInstance().isRoomBeingEdited(roomId)) {
        outError = "房间正在编辑，无法修改规则";
        return false;
    }
    auto cfg = room->config();
    return setRule(cfg, key, value, outError) && commitRoom(cfg, outError);
}

bool RoomManager::joinRoom(Player& player, std::string const& roomId, std::string& outError) {
    outError.clear();
    auto const uuid = player.getUuid().asString();
    if (uuid.empty()) {
        outError = "无法获取玩家 UUID";
        return false;
    }
    if (auto const* old = findPlayerRoom(uuid)) {
        outError = old->config().id == roomId ? "你已经在该房间" : "请先退出当前房间";
        return false;
    }
    auto const& setup = SetupSessionManager::getInstance();
    if (setup.isInSetup(uuid) || GunsmithSandbox::getInstance().isInSandbox(uuid)) {
        outError = "请先退出选点模式或改枪沙盒";
        return false;
    }
    auto* room = findRoom(roomId);
    if (!room) {
        outError = "房间不存在: " + roomId;
        return false;
    }
    if (setup.isRoomBeingEdited(roomId)) {
        outError = "房间正在编辑，暂不可加入";
        return false;
    }
    if (!room->addPlayer(player, mServerTick, outError)) return false;
    mPlayerToRoom.insert_or_assign(uuid, roomId);
    return true;
}

bool RoomManager::quitRoom(Player& player, std::string& outError) {
    outError.clear();
    auto const uuid = player.getUuid().asString();
    auto*      room = findPlayerRoom(uuid);
    if (!room) {
        mPlayerToRoom.erase(uuid);
        auto& sandbox = GunsmithSandbox::getInstance();
        if (sandbox.isInSandbox(uuid)) return sandbox.cancelAndExit(player, outError);
        outError = "你当前不在房间中";
        return false;
    }
    bool const removed = room->removePlayer(uuid, &player, currentLevel(), true, mServerTick, outError);
    if (!room->hasPlayer(uuid)) mPlayerToRoom.erase(uuid);
    return removed && outError.empty();
}

void RoomManager::onPlayerDisconnect(Player& player) {
    auto const uuid = player.getUuid().asString();
    GunsmithSandbox::getInstance().onPlayerDisconnect(player);
    if (auto* room = findPlayerRoom(uuid)) {
        std::string error;
        // Preserve the ACTIVE snapshot for the join-time recovery path.
        room->removePlayer(uuid, nullptr, currentLevel(), false, mServerTick, error);
    }
    mPlayerToRoom.erase(uuid);
}

void RoomManager::onServerTick(Level& level) {
    ++mServerTick;
    GunsmithSandbox::getInstance().tickTimeouts(level, mServerTick, ConfigManager::getInstance().get().loadout.sandboxTimeoutSec);
    for (auto& entry : mRooms) entry.second->tick(level, mServerTick);
    // Match end, AFK and admin controls can remove membership directly in Room.
    std::erase_if(mPlayerToRoom, [this](auto const& member) {
        auto const* room = findRoom(member.second);
        return !room || !room->hasPlayer(member.first);
    });
}

bool RoomManager::isPointInAnyProtectedArea(int dim, float x, float y, float z) const {
    Location const point{dim, x, y, z};
    if (inGlobalLobby(point)) return true;
    for (auto const& entry : mRooms) {
        auto const& room = entry.second->config();
        if (!room.enabled) continue;
        if (room.gatherPoint && withinRadius(*room.gatherPoint, point, kGatherProtectRadius)) return true;
        if (room.bounds.enabled) {
            if (room.bounds.contains(point)) return true;
            continue;
        }
        for (auto const role : {PointRole::RedSpawn, PointRole::BlueSpawn, PointRole::NeutralSpawn}) {
            for (auto const& spawn : room.getRolePoints(role)) {
                if (withinRadius(spawn, point, kSpawnProtectRadius)) return true;
            }
        }
    }
    return false;
}

bool RoomManager::blastMayReachProtectedArea(int dim, float x, float y, float z, float radius) const {
    // BDS advances blast rays past the nominal power radius. Use a conservative envelope,
    // including fire on adjacent blocks. Unreasonable pack radii do not get a terrain pass.
    if (!std::isfinite(radius) || radius < 0 || radius > 128) return true;
    double const reach = static_cast<double>(radius) * 4.0 + 2.0;
    auto const intersectsProtectSphere = [&](Location const& p, double protectedRadius) {
        return p.dimension == dim && std::abs(static_cast<double>(p.x) - x) <= reach + protectedRadius
            && std::abs(static_cast<double>(p.y) - y) <= reach + protectedRadius
            && std::abs(static_cast<double>(p.z) - z) <= reach + protectedRadius;
    };
    auto const& lobby = ConfigManager::getInstance().get().globalLobby;
    if (lobby.configured && lobby.protectLobby && intersectsProtectSphere(lobby.spawn, kLobbyProtectRadius)) return true;
    for (auto const& entry : mRooms) {
        auto const& room = entry.second->config();
        if (!room.enabled) continue;
        if (room.gatherPoint && intersectsProtectSphere(*room.gatherPoint, kGatherProtectRadius)) return true;
        if (auto const& b = room.bounds; b.enabled) {
            if (b.dimension == dim
                && x + reach >= std::min(b.minX, b.maxX) && x - reach <= std::max(b.minX, b.maxX)
                && y + reach >= std::min(b.minY, b.maxY) && y - reach <= std::max(b.minY, b.maxY)
                && z + reach >= std::min(b.minZ, b.maxZ) && z - reach <= std::max(b.minZ, b.maxZ)) return true;
            continue;
        }
        for (auto const role : {PointRole::RedSpawn, PointRole::BlueSpawn, PointRole::NeutralSpawn}) {
            for (auto const& spawn : room.getRolePoints(role)) {
                if (intersectsProtectSphere(spawn, kSpawnProtectRadius)) return true;
            }
        }
    }
    return false;
}

bool RoomManager::isPlayerInProtectedLobby(Player const& player) const {
    return inGlobalLobby(PlayerSnapshotStore::getPlayerLocation(player));
}

RoomBrowserVm RoomManager::buildRoomBrowserVm(Player const& player, int page) const {
    RoomBrowserVm vm;
    auto const uuid  = player.getUuid().asString();
    vm.effectiveMode = UiRouter::getInstance().effectiveModeFor(player);
    vm.uiPref        = DeviceDetector::getInstance().getPreference(uuid);
    vm.page          = std::max(0, page); // The renderers use different page sizes and clamp their upper bound.
    auto const& setup = SetupSessionManager::getInstance();
    auto const* member = findPlayerRoom(uuid);
    bool const busy = setup.isInSetup(uuid) || GunsmithSandbox::getInstance().isInSandbox(uuid);
    auto const sorted = listRooms();
    vm.rooms.reserve(sorted.size());
    for (auto const* room : sorted) {
        if (!room->config().enabled) continue;
        auto row = room->toBrowserEntry(mServerTick);
        if (setup.isRoomBeingEdited(row.roomId)) {
            row.canJoin = false;
            row.statusTag = "维护中";
        } else if (member || busy) {
            row.canJoin = false;
            if (member == room) row.statusTag = "你已在该房间";
        }
        vm.rooms.push_back(std::move(row));
    }
    return vm;
}

void RoomManager::shutdownAll(Level* level) {
    if (level == nullptr) level = currentLevel();
    for (auto& entry : mRooms) entry.second->shutdownReturnAll(level);
    if (level != nullptr) {
        level->forEachPlayer(std::function<bool(Player&)>{[](Player& player) {
            auto& sandbox = GunsmithSandbox::getInstance();
            if (sandbox.isInSandbox(player.getUuid().asString())) {
                std::string error;
                if (!sandbox.forceAbortByUuid(player.getUuid().asString(), &player, &error)) {
                    logger().error("改枪沙盒卸载时无法恢复玩家 {} 的快照: {}", player.getRealName(), error);
                    player.sendMessage("§c[GameMOD] 背包快照恢复失败，请重新登录以重试。");
                }
            }
            return true;
        }});
    }
    mPlayerToRoom.clear();
    mRooms.clear();
    mServerTick = 0;
}

} // namespace gamemod_tacz
