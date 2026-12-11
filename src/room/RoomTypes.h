#pragma once

#include "core/Types.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gamemod_tacz {

enum class GameModeType : uint8_t {
    TeamDeathmatch   = 0,
    Domination       = 1,
    SearchAndDestroy = 2,
    FreeForAll       = 3,
};

enum class RoomState : uint8_t {
    Unconfigured = 0,
    Waiting      = 1,
    Preparing    = 2,
    Countdown    = 3,
    InGame       = 4,
    Ending       = 5,
    Maintenance  = 6,
};

enum class TeamId : uint8_t {
    None      = 0,
    Red       = 1,
    Blue      = 2,
    Spectator = 3,
};

enum class PointRole : uint8_t {
    Gather       = 0,
    RedSpawn     = 1,
    BlueSpawn    = 2,
    NeutralSpawn = 3,
    CaptureA     = 4,
    CaptureB     = 5,
    CaptureC     = 6,
    BombSiteA    = 7,
    BombSiteB    = 8,
};

[[nodiscard]] inline std::optional<GameModeType> parseGameMode(std::string_view text) noexcept {
    auto const lower = detail::toAsciiLower(text);
    if (lower == "td" || lower == "tdm" || lower == "teamdeathmatch" || lower == "team_deathmatch") {
        return GameModeType::TeamDeathmatch;
    }
    if (lower == "dom" || lower == "domination") {
        return GameModeType::Domination;
    }
    if (lower == "snd" || lower == "sd" || lower == "searchanddestroy" || lower == "search_and_destroy") {
        return GameModeType::SearchAndDestroy;
    }
    if (lower == "ffa" || lower == "freeforall" || lower == "free_for_all") {
        return GameModeType::FreeForAll;
    }
    return std::nullopt;
}

[[nodiscard]] inline std::string_view toModeCode(GameModeType mode) noexcept {
    switch (mode) {
    case GameModeType::TeamDeathmatch:
        return "td";
    case GameModeType::Domination:
        return "dom";
    case GameModeType::SearchAndDestroy:
        return "snd";
    case GameModeType::FreeForAll:
        return "ffa";
    }
    return "td";
}

[[nodiscard]] inline std::string_view toModeShortName(GameModeType mode) noexcept {
    switch (mode) {
    case GameModeType::TeamDeathmatch:
        return "TDM";
    case GameModeType::Domination:
        return "DOM";
    case GameModeType::SearchAndDestroy:
        return "SND";
    case GameModeType::FreeForAll:
        return "FFA";
    }
    return "TDM";
}

[[nodiscard]] inline std::string_view toModeDisplayName(GameModeType mode) noexcept {
    switch (mode) {
    case GameModeType::TeamDeathmatch:
        return "团队死斗";
    case GameModeType::Domination:
        return "据点争夺";
    case GameModeType::SearchAndDestroy:
        return "经典爆破";
    case GameModeType::FreeForAll:
        return "个人死斗";
    }
    return "团队死斗";
}

[[nodiscard]] inline bool isTeamMode(GameModeType mode) noexcept {
    switch (mode) {
    case GameModeType::TeamDeathmatch:
    case GameModeType::Domination:
    case GameModeType::SearchAndDestroy:
        return true;
    case GameModeType::FreeForAll:
        return false;
    }
    return true;
}

[[nodiscard]] inline std::string_view toString(RoomState state) noexcept {
    switch (state) {
    case RoomState::Unconfigured:
        return "unconfigured";
    case RoomState::Waiting:
        return "waiting";
    case RoomState::Preparing:
        return "preparing";
    case RoomState::Countdown:
        return "countdown";
    case RoomState::InGame:
        return "in_game";
    case RoomState::Ending:
        return "ending";
    case RoomState::Maintenance:
        return "maintenance";
    }
    return "unconfigured";
}

[[nodiscard]] constexpr int respawnCooldownSeconds(uint64_t respawnAtTick, uint64_t currentTick) noexcept {
    if (respawnAtTick <= currentTick) return 0;
    auto const ticks = respawnAtTick - currentTick;
    auto const seconds = ticks / 20 + (ticks % 20 != 0);
    return static_cast<int>(std::min(seconds, static_cast<uint64_t>(std::numeric_limits<int>::max())));
}

[[nodiscard]] inline std::string_view toString(TeamId team) noexcept {
    switch (team) {
    case TeamId::None:
        return "none";
    case TeamId::Red:
        return "red";
    case TeamId::Blue:
        return "blue";
    case TeamId::Spectator:
        return "spectator";
    }
    return "none";
}

[[nodiscard]] inline std::string_view toDisplayName(TeamId team) noexcept {
    switch (team) {
    case TeamId::None:
        return "未分配";
    case TeamId::Red:
        return "红队";
    case TeamId::Blue:
        return "蓝队";
    case TeamId::Spectator:
        return "观战";
    }
    return "未分配";
}

[[nodiscard]] inline std::optional<TeamId> parseTeamId(std::string_view text) noexcept {
    auto const lower = detail::toAsciiLower(text);
    if (lower == "none") {
        return TeamId::None;
    }
    if (lower == "red") {
        return TeamId::Red;
    }
    if (lower == "blue") {
        return TeamId::Blue;
    }
    if (lower == "spectator") {
        return TeamId::Spectator;
    }
    return std::nullopt;
}

[[nodiscard]] inline std::string_view toKey(PointRole role) noexcept {
    switch (role) {
    case PointRole::Gather:
        return "gather";
    case PointRole::RedSpawn:
        return "red_spawn";
    case PointRole::BlueSpawn:
        return "blue_spawn";
    case PointRole::NeutralSpawn:
        return "neutral_spawn";
    case PointRole::CaptureA:
        return "capture_a";
    case PointRole::CaptureB:
        return "capture_b";
    case PointRole::CaptureC:
        return "capture_c";
    case PointRole::BombSiteA:
        return "bomb_site_a";
    case PointRole::BombSiteB:
        return "bomb_site_b";
    }
    return "gather";
}

[[nodiscard]] inline std::optional<PointRole> parsePointRole(std::string_view key) noexcept {
    auto const lower = detail::toAsciiLower(key);
    if (lower == "gather") {
        return PointRole::Gather;
    }
    if (lower == "red_spawn" || lower == "redspawn") {
        return PointRole::RedSpawn;
    }
    if (lower == "blue_spawn" || lower == "bluespawn") {
        return PointRole::BlueSpawn;
    }
    if (lower == "neutral_spawn" || lower == "neutralspawn") {
        return PointRole::NeutralSpawn;
    }
    if (lower == "capture_a" || lower == "capturea") {
        return PointRole::CaptureA;
    }
    if (lower == "capture_b" || lower == "captureb") {
        return PointRole::CaptureB;
    }
    if (lower == "capture_c" || lower == "capturec") {
        return PointRole::CaptureC;
    }
    if (lower == "bomb_site_a" || lower == "bombsitea") {
        return PointRole::BombSiteA;
    }
    if (lower == "bomb_site_b" || lower == "bombsiteb") {
        return PointRole::BombSiteB;
    }
    return std::nullopt;
}

struct MatchRules {
    int   targetScore          = 50;
    int   matchDurationSec     = 600;
    int   endingDurationSec    = 8;
    int   respawnDelaySec      = 3;
    float spawnProtectionSec   = 2.5f;
    float regenDelaySec        = 5.0f;
    float regenHpPerSec        = 4.0f;
    bool  friendlyFire         = false;
    bool  allowJoinInProgress  = true;
    float jipMaxProgressRatio  = 0.75f;
    bool  enforceTeamBalance   = true;
    int   afkKickSec           = 45;
    int   emptyTeamForfeitSec  = 0; // Immediate by default; a positive value opts into a rejoin grace period.
    int   assistWindowSec      = 5;
    bool  refillAmmoOnRespawn  = true;
    bool  bonusMagOnKill       = true;
    bool  equipTeamArmorMarker = true;
    bool  allowExplosionDestroy = false;
    bool  allowGlassBreak       = false;

    [[nodiscard]] bool operator==(MatchRules const&) const noexcept = default;
};

struct RoomConfig {
    int          schemaVersion  = 1;
    std::string  id;
    std::string  displayName;
    GameModeType mode           = GameModeType::TeamDeathmatch;
    int          maxPlayers     = 16;
    int          minPlayers     = 2;
    int          countdownSec   = 10;
    int          waitTimeoutSec = 120;
    bool         enabled        = true;

    std::optional<Location>                              gatherPoint;
    std::unordered_map<PointRole, std::vector<Location>> rolePoints;
    ArenaBounds                                          bounds;
    MatchRules                                           rules;

    [[nodiscard]] std::vector<Location> const& getRolePoints(PointRole role) const noexcept {
        static std::vector<Location> const kEmpty{};
        auto const                         it = rolePoints.find(role);
        return it != rolePoints.end() ? it->second : kEmpty;
    }
};

struct PlayerMatchStats {
    int   kills       = 0;
    int   deaths      = 0;
    int   assists     = 0;
    int   headshots   = 0;
    int   streak      = 0;
    int   maxStreak   = 0;
    float damageDealt = 0.0f;

    [[nodiscard]] bool operator==(PlayerMatchStats const&) const noexcept = default;
};

struct DamageRecord {
    std::string attackerUuid;
    float       damage     = 0.0f;
    uint64_t    serverTick = 0;
};

struct RoomPlayer {
    std::string               uuid;
    std::string               xuid;
    std::string               name;
    TeamId                    team                  = TeamId::None;
    std::string               activeLoadoutRef;
    std::string               pendingRespawnLoadout;
    bool                      ready                 = false;
    bool                      alive                 = false;
    bool                      pendingHudSync        = false;
    uint64_t                  hudSyncAtTick         = 0;
    bool                      forcedByTimeout       = false;
    uint64_t                  respawnAtTick         = 0;
    int                       lastRespawnCooldownSec = -1;
    uint64_t                  spawnProtectUntilTick = 0;
    uint64_t                  lastDamagedTick       = 0;
    uint64_t                  lastActiveTick        = 0;
    uint64_t                  membershipGeneration  = 0;
    uint64_t                  spawnedAtTick         = 0;
    uint64_t                  outOfBoundsSinceTick  = 0;
    PlayerMatchStats          stats;
    std::vector<DamageRecord> recentDamagers;
    bool                      isBot = false;
    int                       rewardKills = 0; // Never count Bot kills toward economy.
    int                       rewardHeadshots = 0;
};

[[nodiscard]] constexpr bool canUseManualRespawn(RoomState state, GameModeType mode, RoomPlayer const* member) noexcept {
    return state == RoomState::InGame && mode != GameModeType::SearchAndDestroy
        && member && !member->alive && !member->isBot && member->respawnAtTick > 0;
}

[[nodiscard]] inline bool validateRoomParams(
    GameModeType mode,
    int          maxPlayers,
    int          minPlayers,
    int          countdownSec,
    int          waitTimeoutSec,
    std::string& outError
) {
    outError.clear();

    if (isTeamMode(mode)) {
        if (maxPlayers < 2 || (maxPlayers % 2) != 0) {
            outError = "团队模式最大人数必须 >= 2 且为偶数（例如 2、4、8、16）";
            return false;
        }
    } else {
        if (maxPlayers < 2) {
            outError = "最大人数必须 >= 2";
            return false;
        }
    }

    if (minPlayers < 2 || minPlayers > maxPlayers) {
        outError = "最小开始人数必须 >= 2 且 <= 最大人数";
        return false;
    }

    if (countdownSec < 3 || countdownSec > 300) {
        outError = "开局倒计时秒数必须在 3 ~ 300 之间";
        return false;
    }

    if (waitTimeoutSec < 10 || waitTimeoutSec > 1800) {
        outError = "等待超时秒数必须在 10 ~ 1800 之间";
        return false;
    }

    return true;
}

[[nodiscard]] inline bool validateRoomPoints(
    RoomConfig const&         room,
    std::string&              outError,
    std::vector<std::string>& outWarnings
) {
    outError.clear();
    outWarnings.clear();

    if (!room.gatherPoint.has_value()) {
        outError = "尚未设置等待集结区 (gatherPoint)";
        return false;
    }

    if (isTeamMode(room.mode)) {
        auto const& redSpawns  = room.getRolePoints(PointRole::RedSpawn);
        auto const& blueSpawns = room.getRolePoints(PointRole::BlueSpawn);

        if (redSpawns.empty()) {
            outError = "红队至少需要设置 1 个复活点 (red_spawn)";
            return false;
        }
        if (blueSpawns.empty()) {
            outError = "蓝队至少需要设置 1 个复活点 (blue_spawn)";
            return false;
        }

        if (redSpawns.size() < 4) {
            outWarnings.emplace_back("红队复活点少于 4 个，建议每队设置 4~8 个复活点以防堵泉水");
        }
        if (blueSpawns.size() < 4) {
            outWarnings.emplace_back("蓝队复活点少于 4 个，建议每队设置 4~8 个复活点以防堵泉水");
        }

        if (room.mode == GameModeType::Domination) {
            if (room.getRolePoints(PointRole::CaptureA).empty()) {
                outError = "据点争夺模式至少需要设置占点 A (capture_a)";
                return false;
            }
            if (room.getRolePoints(PointRole::CaptureB).empty() || room.getRolePoints(PointRole::CaptureC).empty()) {
                outWarnings.emplace_back("据点争夺模式建议同时配置占点 A/B/C");
            }
        } else if (room.mode == GameModeType::SearchAndDestroy) {
            if (room.getRolePoints(PointRole::BombSiteA).empty()) {
                outError = "爆破模式至少需要设置爆破点 A (bomb_site_a)";
                return false;
            }
            if (room.getRolePoints(PointRole::BombSiteB).empty()) {
                outWarnings.emplace_back("爆破模式建议同时配置爆破点 A 与 B");
            }
        }
    } else {
        auto const& neutralSpawns = room.getRolePoints(PointRole::NeutralSpawn);
        if (neutralSpawns.empty()) {
            outError = "个人死斗模式至少需要设置 1 个中立复活点 (neutral_spawn)";
            return false;
        }
        if (neutralSpawns.size() < 4) {
            outWarnings.emplace_back("中立复活点少于 4 个，建议设置 4~8 个以上复活点");
        }
    }

    std::optional<int> arenaDim;
    if (room.bounds.enabled) {
        arenaDim = room.bounds.dimension;
    }

    constexpr std::array<PointRole, 8> kArenaRoles{
        PointRole::RedSpawn,
        PointRole::BlueSpawn,
        PointRole::NeutralSpawn,
        PointRole::CaptureA,
        PointRole::CaptureB,
        PointRole::CaptureC,
        PointRole::BombSiteA,
        PointRole::BombSiteB,
    };

    for (PointRole const role : kArenaRoles) {
        auto const& pts = room.getRolePoints(role);
        for (size_t idx = 0; idx < pts.size(); ++idx) {
            Location const& pt = pts[idx];
            if (!arenaDim.has_value()) {
                arenaDim = pt.dimension;
            } else if (pt.dimension != *arenaDim) {
                if (room.bounds.enabled) {
                    outError = std::string("点位 ") + std::string(toKey(role)) + " #" + std::to_string(idx + 1)
                             + " 所在维度 (" + std::to_string(pt.dimension) + ") 与战场边界维度 ("
                             + std::to_string(room.bounds.dimension) + ") 不一致";
                } else {
                    outError = std::string("点位 ") + std::string(toKey(role)) + " #" + std::to_string(idx + 1)
                             + " 所在维度 (" + std::to_string(pt.dimension) + ") 与其他战场点位维度 ("
                             + std::to_string(*arenaDim) + ") 不一致";
                }
                return false;
            }

            if (room.bounds.enabled && !room.bounds.contains(pt)) {
                outWarnings.push_back(
                    std::string("点位 ") + std::string(toKey(role)) + " #" + std::to_string(idx + 1)
                    + " 位于战场边界围栏 (ArenaBounds) 之外"
                );
            }
        }
    }

    return true;
}

// --- JSON serialization ---

inline void to_json(nlohmann::json& j, MatchRules const& r) {
    j = nlohmann::json{
        {"targetScore",          r.targetScore         },
        {"matchDurationSec",     r.matchDurationSec    },
        {"endingDurationSec",    r.endingDurationSec   },
        {"respawnDelaySec",      r.respawnDelaySec     },
        {"spawnProtectionSec",   r.spawnProtectionSec  },
        {"regenDelaySec",        r.regenDelaySec       },
        {"regenHpPerSec",        r.regenHpPerSec       },
        {"friendlyFire",         r.friendlyFire        },
        {"allowJoinInProgress",  r.allowJoinInProgress },
        {"jipMaxProgressRatio",  r.jipMaxProgressRatio },
        {"enforceTeamBalance",   r.enforceTeamBalance  },
        {"afkKickSec",           r.afkKickSec          },
        {"emptyTeamForfeitSec",  r.emptyTeamForfeitSec },
        {"assistWindowSec",      r.assistWindowSec     },
        {"refillAmmoOnRespawn",  r.refillAmmoOnRespawn },
        {"bonusMagOnKill",       r.bonusMagOnKill      },
        {"equipTeamArmorMarker", r.equipTeamArmorMarker},
        {"allowExplosionDestroy", r.allowExplosionDestroy},
        {"allowGlassBreak",        r.allowGlassBreak       },
    };
}

inline void from_json(nlohmann::json const& j, MatchRules& r) {
    r = MatchRules{};
    detail::jsonReadValue(j, "targetScore", r.targetScore);
    detail::jsonReadValue(j, "matchDurationSec", r.matchDurationSec);
    detail::jsonReadValue(j, "endingDurationSec", r.endingDurationSec);
    detail::jsonReadValue(j, "respawnDelaySec", r.respawnDelaySec);
    detail::jsonReadValue(j, "spawnProtectionSec", r.spawnProtectionSec);
    detail::jsonReadValue(j, "regenDelaySec", r.regenDelaySec);
    detail::jsonReadValue(j, "regenHpPerSec", r.regenHpPerSec);
    detail::jsonReadValue(j, "friendlyFire", r.friendlyFire);
    detail::jsonReadValue(j, "allowJoinInProgress", r.allowJoinInProgress);
    detail::jsonReadValue(j, "jipMaxProgressRatio", r.jipMaxProgressRatio);
    detail::jsonReadValue(j, "enforceTeamBalance", r.enforceTeamBalance);
    detail::jsonReadValue(j, "afkKickSec", r.afkKickSec);
    detail::jsonReadValue(j, "emptyTeamForfeitSec", r.emptyTeamForfeitSec);
    detail::jsonReadValue(j, "assistWindowSec", r.assistWindowSec);
    detail::jsonReadValue(j, "refillAmmoOnRespawn", r.refillAmmoOnRespawn);
    detail::jsonReadValue(j, "bonusMagOnKill", r.bonusMagOnKill);
    detail::jsonReadValue(j, "equipTeamArmorMarker", r.equipTeamArmorMarker);
    detail::jsonReadValue(j, "allowExplosionDestroy", r.allowExplosionDestroy);
    detail::jsonReadValue(j, "allowGlassBreak", r.allowGlassBreak);
}

inline void to_json(nlohmann::json& j, RoomConfig const& rc) {
    nlohmann::json rolePointsJson = nlohmann::json::object();

    constexpr std::array<PointRole, 9> kRoleOrder{
        PointRole::Gather,
        PointRole::RedSpawn,
        PointRole::BlueSpawn,
        PointRole::NeutralSpawn,
        PointRole::CaptureA,
        PointRole::CaptureB,
        PointRole::CaptureC,
        PointRole::BombSiteA,
        PointRole::BombSiteB,
    };

    for (PointRole const role : kRoleOrder) {
        auto const it = rc.rolePoints.find(role);
        if (it != rc.rolePoints.end() && !it->second.empty()) {
            rolePointsJson[std::string(toKey(role))] = it->second;
        }
    }

    j = nlohmann::json{
        {"schemaVersion",  rc.schemaVersion             },
        {"id",             rc.id                        },
        {"displayName",    rc.displayName               },
        {"mode",           std::string(toModeCode(rc.mode))},
        {"enabled",        rc.enabled                   },
        {"maxPlayers",     rc.maxPlayers                },
        {"minPlayers",     rc.minPlayers                },
        {"countdownSec",   rc.countdownSec              },
        {"waitTimeoutSec", rc.waitTimeoutSec            },
        {"rolePoints",     std::move(rolePointsJson)    },
        {"bounds",         rc.bounds                    },
        {"rules",          rc.rules                     },
    };

    if (rc.gatherPoint.has_value()) {
        j["gatherPoint"] = *rc.gatherPoint;
    } else {
        j["gatherPoint"] = nullptr;
    }
}

inline void from_json(nlohmann::json const& j, RoomConfig& rc) {
    rc = RoomConfig{};
    if (!j.is_object()) {
        return;
    }

    detail::jsonReadValue(j, "schemaVersion", rc.schemaVersion);
    detail::jsonReadValue(j, "id", rc.id);
    detail::jsonReadValue(j, "displayName", rc.displayName);
    if (rc.displayName.empty()) {
        rc.displayName = rc.id;
    }

    if (auto const it = j.find("mode"); it != j.end() && it->is_string()) {
        if (auto parsed = parseGameMode(it->get<std::string>()); parsed.has_value()) {
            rc.mode = *parsed;
        }
    }

    detail::jsonReadValue(j, "enabled", rc.enabled);
    detail::jsonReadValue(j, "maxPlayers", rc.maxPlayers);
    detail::jsonReadValue(j, "minPlayers", rc.minPlayers);
    detail::jsonReadValue(j, "countdownSec", rc.countdownSec);
    detail::jsonReadValue(j, "waitTimeoutSec", rc.waitTimeoutSec);

    if (auto const it = j.find("gatherPoint"); it != j.end() && it->is_object()) {
        rc.gatherPoint = it->get<Location>();
    }

    if (auto const it = j.find("rolePoints"); it != j.end() && it->is_object()) {
        for (auto const& [key, val] : it->items()) {
            auto const roleOpt = parsePointRole(key);
            if (!roleOpt.has_value() || !val.is_array()) {
                continue;
            }
            std::vector<Location> locs;
            locs.reserve(val.size());
            for (auto const& elem : val) {
                if (elem.is_object()) {
                    locs.push_back(elem.get<Location>());
                }
            }
            if (!locs.empty()) {
                rc.rolePoints[*roleOpt] = std::move(locs);
            }
        }
    }

    detail::jsonReadValue(j, "bounds", rc.bounds);
    detail::jsonReadValue(j, "rules", rc.rules);
}

} // namespace gamemod_tacz
