#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace gamemod_tacz::net {

enum class ScreenKind : std::uint8_t {
    CloseAll     = 0,
    PlayerHub    = 1,
    RoomLobby    = 2,
    WaitingHub   = 3,
    HostConsole  = 4,
    Gunsmith     = 5,
    ArmoryShop   = 6,
    SupplyCenter = 7,
    LeaveConfirm = 8,
    AdminPanel   = 9,
};

enum class RoomActionType : std::uint8_t {
    RequestList      = 0,
    CreateRoom       = 1,
    JoinById         = 2,
    JoinByCode       = 3,
    LeaveRoom        = 4,
    SelectTeam       = 5,
    SelectLoadout    = 6,
    ToggleReady      = 7,
    UpdateHostConfig = 8,
    KickPlayer       = 9,
    ForceStart       = 10,
    CancelMatch      = 11,
    SpectateCycle    = 12,
    ConfirmLeave     = 13,
    AdminCommand     = 14,
    RespawnNow       = 15,
};

[[nodiscard]] constexpr bool isValidRoomAction(std::uint8_t action) noexcept {
    return action <= static_cast<std::uint8_t>(RoomActionType::RespawnNow);
}

enum class RoomSyncKind : std::uint8_t {
    RoomList           = 0,
    WaitingSnapshot    = 1,
    HostConfigSnapshot = 2,
    ActionFeedback     = 3,
    LobbySummary       = 4,
    AdminSnapshot      = 5,
};

enum class GunsmithActionType : std::uint8_t {
    RequestSync      = 0,
    SaveLoadout      = 1,
    ClonePreset      = 2,
    DeleteLoadout    = 3,
    SetActiveLoadout = 4,
    StartInspect3D   = 5,
    StopInspect3D    = 6,
};

enum class EconomySyncKind : std::uint8_t {
    ShopCatalog        = 0,
    WalletAndInventory = 1,
    PurchaseResult     = 2,
};

enum class EconomyActionType : std::uint8_t {
    RequestCatalog   = 0,
    RequestInventory = 1,
    Purchase         = 2,
    ActivateSupply   = 3,
};

enum class HudPhase : std::uint8_t {
    None       = 0,
    Lobby      = 1,
    Waiting    = 2,
    Countdown  = 3,
    InGame     = 4,
    RoundEnd   = 5,
    // MatchEnd may include winnerTeam (red/blue/none), endingTitle and endingReason in objectiveJson.
    MatchEnd   = 6,
    Spectating = 7,
};

enum class HudMode : std::uint8_t {
    TeamDeathmatch = 0,
    Domination     = 1,
    SearchDestroy  = 2,
    FreeForAll     = 3,
};

struct RoomSummaryDto {
    std::string roomId;
    std::string roomCode;
    std::string roomName;
    std::string templateId;
    std::string templateName;
    std::string mode;
    std::string state;
    std::string hostName;
    int         playerCount = 0;
    int         botCount    = 0;
    int         maxPlayers  = 16;
    bool        hasPassword = false;
    bool        isPrivate   = false;
    bool        isRanked    = true;
};

struct WaitingMemberDto {
    std::string uuid;
    std::string name;
    std::string team;
    std::string loadoutName;
    bool        ready  = false;
    bool        isHost = false;
    bool        isBot  = false;
    int         pingMs = 0;
};

struct HostConfigDto {
    std::string roomId;
    std::string roomCode;
    std::string mode;
    std::string password;
    bool        isPrivate             = false;
    bool        allowExplosionDestroy = false;
    bool        allowGlassBreak       = false;
    bool        templateAllowsExplode = false;
    bool        templateAllowsGlass   = false;
    bool        friendlyFire          = false;
    bool        botsEnabled           = false;
    int         botTargetCount        = 0;
    int         botDifficulty         = 1;
    int         targetScore           = 30;
    int         matchTimeSec          = 480;
    std::string roomState             = "waiting";
};

struct ScoreboardRowDto {
    std::string  name;
    std::uint8_t team      = 0;
    int          kills     = 0;
    int          deaths    = 0;
    int          assists   = 0;
    int          headshots = 0;
    int          score     = 0;
    int          pingMs    = 0;
    bool         isBot     = false;
    bool         alive     = true;
    bool         isHost    = false;
    bool         isSelf    = false;
};

struct GunsmithAttachmentDto {
    std::string attachmentId;
    std::string slotType;
    std::string displayName;
    bool        unlocked = true;
    int         price    = 0;
    std::string currency = "kill_points";
    bool        isOem    = false;
};

struct GunsmithWeaponDto {
    std::string              gunId;
    std::string              displayName;
    std::string              category;
    std::string              caliber;
    bool                     unlocked   = true;
    bool                     modifiable = true;
    int                      price      = 0;
    std::vector<std::string> compatibleAttachmentIds;
    std::vector<std::string> oemAttachmentIds;
};

struct GunsmithLoadoutSlotDto {
    int                                              slotIndex = 1;
    std::string                                      name;
    std::string                                      primaryGunId;
    std::string                                      secondaryGunId;
    std::string                                      meleeId;
    std::string                                      tacticalId;
    std::vector<std::pair<std::string, std::string>> primaryAttachments;
    std::vector<std::pair<std::string, std::string>> secondaryAttachments;
    bool                                             isActive = false;
};

inline void to_json(nlohmann::json& j, RoomSummaryDto const& v) {
    j = nlohmann::json{
        {"roomId",       v.roomId      },
        {"roomCode",     v.roomCode    },
        {"roomName",     v.roomName    },
        {"templateId",   v.templateId  },
        {"templateName", v.templateName},
        {"mode",         v.mode        },
        {"state",        v.state       },
        {"hostName",     v.hostName    },
        {"playerCount",  v.playerCount },
        {"botCount",     v.botCount    },
        {"maxPlayers",   v.maxPlayers  },
        {"hasPassword",  v.hasPassword },
        {"isPrivate",    v.isPrivate   },
        {"isRanked",     v.isRanked    },
    };
}

inline void from_json(nlohmann::json const& j, RoomSummaryDto& v) {
    v.roomId       = j.value("roomId", std::string{});
    v.roomCode     = j.value("roomCode", std::string{});
    v.roomName     = j.value("roomName", std::string{});
    v.templateId   = j.value("templateId", std::string{});
    v.templateName = j.value("templateName", std::string{});
    v.mode         = j.value("mode", std::string{"tdm"});
    v.state        = j.value("state", std::string{"waiting"});
    v.hostName     = j.value("hostName", std::string{});
    v.playerCount  = j.value("playerCount", 0);
    v.botCount     = j.value("botCount", 0);
    v.maxPlayers   = j.value("maxPlayers", 16);
    v.hasPassword  = j.value("hasPassword", false);
    v.isPrivate    = j.value("isPrivate", false);
    v.isRanked     = j.value("isRanked", true);
}

inline void to_json(nlohmann::json& j, WaitingMemberDto const& v) {
    j = nlohmann::json{
        {"uuid",        v.uuid       },
        {"name",        v.name       },
        {"team",        v.team       },
        {"loadoutName", v.loadoutName},
        {"ready",       v.ready      },
        {"isHost",      v.isHost     },
        {"isBot",       v.isBot      },
        {"pingMs",      v.pingMs     },
    };
}

inline void from_json(nlohmann::json const& j, WaitingMemberDto& v) {
    v.uuid        = j.value("uuid", std::string{});
    v.name        = j.value("name", std::string{});
    v.team        = j.value("team", std::string{"unassigned"});
    v.loadoutName = j.value("loadoutName", std::string{});
    v.ready       = j.value("ready", false);
    v.isHost      = j.value("isHost", false);
    v.isBot       = j.value("isBot", false);
    v.pingMs      = j.value("pingMs", 0);
}

inline void to_json(nlohmann::json& j, HostConfigDto const& v) {
    j = nlohmann::json{
        {"roomId",                v.roomId               },
        {"roomCode",              v.roomCode             },
        {"mode",                  v.mode                 },
        {"password",              v.password             },
        {"isPrivate",             v.isPrivate            },
        {"allowExplosionDestroy", v.allowExplosionDestroy},
        {"allowGlassBreak",       v.allowGlassBreak      },
        {"templateAllowsExplode", v.templateAllowsExplode},
        {"templateAllowsGlass",   v.templateAllowsGlass  },
        {"friendlyFire",          v.friendlyFire         },
        {"botsEnabled",           v.botsEnabled          },
        {"botTargetCount",        v.botTargetCount       },
        {"botDifficulty",         v.botDifficulty        },
        {"targetScore",           v.targetScore          },
        {"matchTimeSec",          v.matchTimeSec         },
        {"roomState",             v.roomState            },
    };
}

inline void from_json(nlohmann::json const& j, HostConfigDto& v) {
    v.roomId                = j.value("roomId", std::string{});
    v.roomCode              = j.value("roomCode", std::string{});
    v.mode                  = j.value("mode", std::string{"tdm"});
    v.password              = j.value("password", std::string{});
    v.isPrivate             = j.value("isPrivate", false);
    v.allowExplosionDestroy = j.value("allowExplosionDestroy", false);
    v.allowGlassBreak       = j.value("allowGlassBreak", false);
    v.templateAllowsExplode = j.value("templateAllowsExplode", false);
    v.templateAllowsGlass   = j.value("templateAllowsGlass", false);
    v.friendlyFire          = j.value("friendlyFire", false);
    v.botsEnabled           = j.value("botsEnabled", false);
    v.botTargetCount        = j.value("botTargetCount", 0);
    v.botDifficulty         = j.value("botDifficulty", 1);
    v.targetScore           = j.value("targetScore", 30);
    v.matchTimeSec          = j.value("matchTimeSec", 480);
    v.roomState             = j.value("roomState", std::string{"waiting"});
}

inline void to_json(nlohmann::json& j, ScoreboardRowDto const& v) {
    j = nlohmann::json{
        {"name",      v.name     },
        {"team",      v.team     },
        {"kills",     v.kills    },
        {"deaths",    v.deaths   },
        {"assists",   v.assists  },
        {"headshots", v.headshots},
        {"score",     v.score    },
        {"pingMs",    v.pingMs   },
        {"isBot",     v.isBot    },
        {"alive",     v.alive    },
        {"isHost",    v.isHost   },
        {"isSelf",    v.isSelf   },
    };
}

inline void from_json(nlohmann::json const& j, ScoreboardRowDto& v) {
    v.name      = j.value("name", std::string{});
    v.team      = static_cast<std::uint8_t>(j.value("team", 0));
    v.kills     = j.value("kills", 0);
    v.deaths    = j.value("deaths", 0);
    v.assists   = j.value("assists", 0);
    v.headshots = j.value("headshots", 0);
    v.score     = j.value("score", 0);
    v.pingMs    = j.value("pingMs", 0);
    v.isBot     = j.value("isBot", false);
    v.alive     = j.value("alive", true);
    v.isHost    = j.value("isHost", false);
    v.isSelf    = j.value("isSelf", false);
}

} // namespace gamemod_tacz::net
