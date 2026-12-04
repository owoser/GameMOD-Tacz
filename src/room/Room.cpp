#include "room/Room.h"

#include "armory/ArmoryManager.h"
#include "armory/GunsmithSandbox.h"
#include "armory/TaczNbtCodec.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "hud/HudService.h"
#include "integration/HologramLibFacade.h"
#include "integration/TaczAdapter.h"
#include "mode/ObjectiveRules.h"
#include "mode/SpawnVisibility.h"
#include "mode/TeamDeathmatchMode.h"
#include "storage/PlayerSnapshotStore.h"
#include "storage/SqliteDb.h"
#include "ui/DeviceDetector.h"
#include "ui/UiRouter.h"

#include "mc/platform/UUID.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeInstanceConstRef.h"
#include "mc/world/attribute/BaseAttributeMap.h"
#include "mc/world/attribute/SharedAttributes.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace gamemod_tacz {
namespace {

constexpr uint64_t kTicksPerSecond = 20;
constexpr uint64_t kHudInterval = 10;
constexpr uint64_t kCrossDimensionHudDelay = 20;
constexpr uint64_t kJipDelay = 3 * kTicksPerSecond;
constexpr uint64_t kRoundIntermission = 5 * kTicksPerSecond;
constexpr int kObjectiveSlot = 8; // Equip only if empty; the command always works.

bool isCombatTeam(TeamId team) noexcept { return team == TeamId::Red || team == TeamId::Blue; }

bool isWaitingState(RoomState state) noexcept {
    return state == RoomState::Waiting || state == RoomState::Preparing;
}

uint64_t elapsed(uint64_t now, uint64_t since) noexcept { return now >= since ? now - since : 0; }

uint64_t toTicks(int seconds) noexcept {
    return static_cast<uint64_t>(std::max(seconds, 0)) * kTicksPerSecond;
}

uint64_t toTicks(float seconds) noexcept {
    if (!std::isfinite(seconds) || seconds <= 0.0f) return 0;
    return static_cast<uint64_t>(std::ceil(std::min(static_cast<double>(seconds), 86400.0) * kTicksPerSecond));
}

uint64_t remaining(uint64_t budget, uint64_t now, uint64_t since) noexcept {
    return budget - std::min(budget, elapsed(now, since));
}

int ticksToSeconds(uint64_t ticks) noexcept {
    return static_cast<int>(std::min(ticks / kTicksPerSecond, static_cast<uint64_t>(std::numeric_limits<int>::max())));
}

int ticksToRemainingSeconds(uint64_t ticks) noexcept {
    return ticksToSeconds(ticks) + (ticks % kTicksPerSecond != 0 && ticksToSeconds(ticks) < std::numeric_limits<int>::max());
}

Player* onlinePlayer(Level& level, RoomPlayer const& rp) {
    if (auto uuid = mce::UUID::tryFromString(rp.uuid)) {
        if (auto* player = level.getPlayer(*uuid)) return player;
    }
    auto* player = level.getPlayer(rp.name);
    return player && player->getUuid().asString() == rp.uuid ? player : nullptr;
}

std::optional<int> customSlot(std::string_view ref) {
    if (!ref.starts_with("custom:")) return std::nullopt;
    ref.remove_prefix(7);
    int slot = 0;
    auto const [end, error] = std::from_chars(ref.data(), ref.data() + ref.size(), slot);
    if (error != std::errc{} || end != ref.data() + ref.size() || slot <= 0) return std::nullopt;
    return slot;
}

bool usableLoadout(std::string const& uuid, std::string const& ref) {
    auto& armory = ArmoryManager::getInstance();
    if (ref.starts_with("kit:")) {
        auto const kit = armory.findKit(ref.substr(4));
        return kit && kit->enabled && !kit->items.empty();
    }
    if (auto const slot = customSlot(ref)) {
        auto const loadout = armory.getPlayerLoadout(uuid, *slot);
        return loadout && ((loadout->primary && !loadout->primary->empty())
                           || (loadout->secondary && !loadout->secondary->empty()));
    }
    return false;
}

std::string defaultLoadout() {
    auto& armory = ArmoryManager::getInstance();
    auto ref = armory.resolveDefaultLoadoutRef();
    if (usableLoadout({}, ref)) return ref;
    for (auto const& kit : armory.getEnabledKits()) {
        if (!kit.items.empty()) return "kit:" + kit.id;
    }
    return {};
}

void savePreferredLoadout(SqliteDb* db, RoomPlayer const& rp, std::string const& ref) {
    if (!db) return;
    auto record = db->getPreference(rp.uuid).value_or(PlayerPreferenceRecord{});
    record.uuid = rp.uuid;
    record.lastName = rp.name;
    record.lastLoadoutRef = ref;
    if (!db->upsertPreference(record)) logger().warn("保存玩家 {} 的配装偏好失败: {}", rp.name, db->lastError());
}

void teleportWithinRoom(Player& player, RoomPlayer& rp, Location const& loc, uint64_t currentTick) {
    auto const location = PlayerSnapshotStore::getPlayerLocation(player);
    if (location.dimension != loc.dimension) {
        HudService::getInstance().clearPlayerHud(player);
        rp.pendingHudSync = true;
        rp.hudSyncAtTick = currentTick + kCrossDimensionHudDelay;
    }
    PlayerSnapshotStore::teleportPlayer(player, loc);
}

void setToolbarItem(Player& player, int slot, char const* id, char const* name, char const* action) {
    auto const item = TaczNbtCodec::createTaggedUtilityItem(
        id, name, {"§7使用物品以执行操作"}, std::string(TaczNbtCodec::kActionTagKey), action
    );
    if (!item.isNull()) player.getInventory().setItem(slot, item);
}

std::string_view teamColor(TeamId team) noexcept {
    if (team == TeamId::Red) return "§c";
    if (team == TeamId::Blue) return "§9";
    return "§7";
}

std::string_view reasonText(ModeEndReason reason) {
    switch (reason) {
    case ModeEndReason::TargetScore:    return "达成目标分数";
    case ModeEndReason::TimeExpired:    return "比赛时间结束";
    case ModeEndReason::RoundWinTarget: return "达成目标回合胜场";
    case ModeEndReason::RoundTimeout:   return "回合时间结束";
    case ModeEndReason::BombDetonated:  return "炸弹引爆";
    case ModeEndReason::BombDefused:    return "炸弹已拆除";
    case ModeEndReason::Elimination:   return "队伍被淘汰";
    case ModeEndReason::TeamForfeit:   return "队伍弃权";
    case ModeEndReason::None:          break;
    }
    return "对局结束";
}

MatchOutcome matchOutcome(ModeRuleResult const& result) {
    return {result.winner, std::string(reasonText(result.reason)), result.winnerUuid};
}

using Roster = std::unordered_map<std::string, RoomPlayer>;

std::vector<ModeParticipant> objectiveRoster(
    Level& level, Roster const& players, ArenaBounds const& bounds, uint64_t eligibleAtTick
) {
    std::vector<ModeParticipant> result;
    result.reserve(players.size());
    for (auto const& [uuid, member] : players) {
        if (member.respawnAtTick > eligibleAtTick) continue;
        if (auto* player = onlinePlayer(level, member)) {
            std::optional<Location> location;
            if (member.alive) {
                auto const current = PlayerSnapshotStore::getPlayerLocation(*player);
                if (!bounds.enabled || bounds.contains(current)) location = current;
            }
            result.push_back({uuid, member.team, member.alive, location});
        }
    }
    return result;
}

std::optional<ObjectiveZone> objectiveZone(RoomConfig const& cfg, PointRole role) {
    auto const& points = cfg.getRolePoints(role);
    return points.empty() ? std::nullopt : std::optional<ObjectiveZone>{ObjectiveZone{points.front()}};
}

} // namespace

struct Room::ModeState {
    explicit ModeState(GameModeType mode) {
        switch (mode) {
        case GameModeType::TeamDeathmatch:   rules.emplace<TeamDeathmatchMode>(); break;
        case GameModeType::Domination:       rules.emplace<DominationRules>(); break;
        case GameModeType::SearchAndDestroy: rules.emplace<SearchAndDestroyRules>(); break;
        case GameModeType::FreeForAll:       rules.emplace<FreeForAllRules>(); break;
        }
    }

    std::variant<std::monostate, TeamDeathmatchMode, DominationRules, SearchAndDestroyRules, FreeForAllRules> rules;
    SpawnSelector redSpawns;
    SpawnSelector blueSpawns;
    SpawnSelector neutralSpawns;
    uint64_t roundIntermissionUntil = 0;
    uint64_t roundCombatEpoch = 0;
};

Room::Room(RoomConfig config, SqliteDb* db)
: mConfig(std::move(config)), mDb(db), mMode(std::make_unique<ModeState>(mConfig.mode)) {
    std::string error;
    std::vector<std::string> warnings;
    if (!mConfig.enabled) {
        mState = RoomState::Maintenance;
    } else if (std::holds_alternative<std::monostate>(mMode->rules) || !validateRoomParams(
                   mConfig.mode, mConfig.maxPlayers, mConfig.minPlayers, mConfig.countdownSec,
                   mConfig.waitTimeoutSec, error
               ) || !validateRoomPoints(mConfig, error, warnings)) {
        mState = RoomState::Unconfigured;
    }
}

Room::~Room() = default;

bool Room::isEligibleParticipant(TeamId team) const noexcept {
    return isTeamMode(mConfig.mode) ? isCombatTeam(team) : team == TeamId::None;
}

bool Room::hasRequiredTeams() const noexcept {
    return !isTeamMode(mConfig.mode) || (countTeam(TeamId::Red) > 0 && countTeam(TeamId::Blue) > 0);
}

bool Room::areOpponents(RoomPlayer const& a, RoomPlayer const& b) const noexcept {
    return a.uuid != b.uuid && isEligibleParticipant(a.team) && isEligibleParticipant(b.team)
        && (!isTeamMode(mConfig.mode) || a.team != b.team);
}

bool Room::canPlayerFight(RoomPlayer const& participant) const noexcept {
    if (mState != RoomState::InGame || !participant.alive || participant.inGunsmithSandbox
        || !isEligibleParticipant(participant.team)) return false;
    auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules);
    return !search || (mMode->roundCombatEpoch && search->canParticipate(participant.uuid));
}

uint64_t Room::combatEpoch() const noexcept {
    if (mState != RoomState::InGame) return 0;
    if (std::holds_alternative<SearchAndDestroyRules>(mMode->rules)) return mMode->roundCombatEpoch;
    return mMatchStartTick;
}

float Room::matchProgress(uint64_t currentTick) const noexcept {
    return std::visit([&](auto const& mode) -> float {
        using Rule = std::decay_t<decltype(mode)>;
        if constexpr (std::is_same_v<Rule, std::monostate>) return 1.0f;
        else if constexpr (std::is_same_v<Rule, TeamDeathmatchMode>)
            return mode.getProgressRatio(mConfig, ticksToSeconds(elapsed(currentTick, mMatchStartTick)));
        else return mode.progress(currentTick);
    }, mMode->rules);
}

int Room::countTeam(TeamId team) const noexcept {
    return static_cast<int>(std::count_if(mPlayers.begin(), mPlayers.end(), [team](auto const& entry) {
        return entry.second.team == team;
    }));
}

int Room::countReady() const noexcept {
    return static_cast<int>(std::count_if(mPlayers.begin(), mPlayers.end(), [](auto const& entry) {
        return entry.second.ready;
    }));
}

RoomPlayer* Room::findPlayer(std::string const& uuid) {
    auto const it = mPlayers.find(uuid);
    return it != mPlayers.end() ? &it->second : nullptr;
}

RoomPlayer const* Room::findPlayer(std::string const& uuid) const {
    auto const it = mPlayers.find(uuid);
    return it != mPlayers.end() ? &it->second : nullptr;
}

bool Room::canJoin(uint64_t currentTick, std::string& outReason) const {
    outReason.clear();
    if (!mConfig.enabled || mState == RoomState::Maintenance) outReason = "房间正在维护";
    else if (mState == RoomState::Unconfigured || !mConfig.gatherPoint) outReason = "房间尚未完成配置";
    else if (!ConfigManager::getInstance().get().globalLobby.configured) outReason = "服务器尚未设置全局大厅";
    else if (std::holds_alternative<std::monostate>(mMode->rules)) outReason = "未知的游戏模式";
    else if (mConfig.maxPlayers <= 0 || mPlayers.size() >= static_cast<size_t>(mConfig.maxPlayers)) outReason = "房间已满";
    else if (mState == RoomState::InGame) {
        auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules);
        if (!mConfig.rules.allowJoinInProgress) outReason = "本房间不允许中途加入";
        else if (matchProgress(currentTick) >= mConfig.rules.jipMaxProgressRatio) outReason = "对局进度已超过补位限制";
        else if (search && (search->round().phase != SearchRoundPhase::RoundEnded
                          || (hasRequiredTeams() && mMode->roundIntermissionUntil < currentTick + kJipDelay))) {
            outReason = "只能在爆破回合间补位";
        } else if (defaultLoadout().empty()) outReason = "没有可用的默认预设套装，无法补位";
    } else if (!isWaitingState(mState)) {
        outReason = mState == RoomState::Countdown ? "房间正在开局倒计时" : "房间正在结算";
    }
    return outReason.empty();
}

bool Room::addPlayer(Player& player, uint64_t currentTick, std::string& outError) {
    outError.clear();
    auto const uuid = player.getUuid().asString();
    if (hasPlayer(uuid)) {
        outError = "你已在本房间";
        return false;
    }
    if (!canJoin(currentTick, outError)) return false;

    auto& snapshots = PlayerSnapshotStore::getInstance();
    if (snapshots.hasActiveSnapshot(uuid)) {
        outError = "存在未恢复的背包快照，请先退出其他游戏会话或重新登录";
        return false;
    }

    RoomPlayer rp{};
    rp.uuid = uuid;
    rp.name = player.getRealName();
    rp.xuid = player.getXuid();
    rp.lastActiveTick = currentTick;
    if (mDb) {
        if (auto const pref = mDb->getPreference(uuid); pref && usableLoadout(uuid, pref->lastLoadoutRef)) {
            rp.activeLoadoutRef = pref->lastLoadoutRef;
        }
    }
    bool const joiningMatch = mState == RoomState::InGame;
    if (joiningMatch) {
        if (isTeamMode(mConfig.mode)) rp.team = pickBalancedTeam();
        if (rp.activeLoadoutRef.empty()) rp.activeLoadoutRef = defaultLoadout();
        if (!isEligibleParticipant(rp.team) || rp.activeLoadoutRef.empty()) {
            outError = "当前没有可补位的队伍或可用配装";
            return false;
        }
        rp.respawnAtTick = currentTick + kJipDelay;
    }

    if (!snapshots.captureAndSave(player, "room", mConfig.id, outError)) return false;
    if (joiningMatch) {
        if (auto old = mDepartedPlayers.find(uuid); old != mDepartedPlayers.end()) {
            rp.stats = old->second.stats;
            rp.stats.streak = 0;
            mDepartedPlayers.erase(old);
        }
    }
    rp.membershipGeneration = ++mMembershipGeneration;
    auto& joined = mPlayers.emplace(uuid, std::move(rp)).first->second;
    UiRouter::getInstance().closeAllUi(player);
    PlayerSnapshotStore::clearPlayerInventory(player);
    player.setPlayerGameType(GameType::Adventure);
    PlayerSnapshotStore::healAndFeed(player);
    teleportWithinRoom(player, joined, *mConfig.gatherPoint, currentTick);

    if (joiningMatch) {
        equipRespawnSwitchToolbar(player);
        if (hasRequiredTeams() && (isTeamMode(mConfig.mode) || mPlayers.size() >= 2)) mEmptyTeamSinceTick = 0;
        if (mConfig.mode == GameModeType::SearchAndDestroy) {
            mMode->roundIntermissionUntil = std::max(mMode->roundIntermissionUntil, joined.respawnAtTick);
            player.sendMessage("§e[GameMOD] §f已补位至" + std::string(toDisplayName(joined.team)) + "，下回合入场。");
        } else if (isTeamMode(mConfig.mode)) {
            player.sendMessage("§e[GameMOD] §f已补位至" + std::string(toDisplayName(joined.team)) + "，3 秒后入场。");
        } else {
            player.sendMessage("§e[GameMOD] §f已补位至个人死斗，3 秒后入场。");
        }
    } else {
        giveWaitingToolbar(player, joined);
        if (mState == RoomState::Waiting && playerCount() >= static_cast<size_t>(mConfig.minPlayers)) {
            enterPreparing(currentTick);
        }
    }
    refreshPlayerHud(player, joined, currentTick);
    return true;
}

bool Room::removePlayer(
    std::string const& uuid,
    Player* online,
    Level* level,
    bool restoreSnapshotAndReturnLobby,
    uint64_t currentTick,
    std::string& outError
) {
    outError.clear();
    auto const it = mPlayers.find(uuid);
    if (it == mPlayers.end()) {
        outError = "该玩家不在本房间";
        return false;
    }
    auto const& rp = it->second;
    if (!online && level && restoreSnapshotAndReturnLobby) online = onlinePlayer(*level, rp);
    if (online && online->getUuid().asString() != rp.uuid) online = nullptr;

    auto& sandbox = GunsmithSandbox::getInstance();
    if (sandbox.isInSandbox(uuid) && !sandbox.forceAbortByUuid(uuid, online, &outError)) {
        // An online cleanup failure keeps the durable original snapshot. The sandbox's
        // closing state still blocks item movement; stop waiting/match membership and
        // leave restoration to retry/rejoin, not to a competing restoration path.
        logger().error("房间 {} 玩家 {} 改枪沙盒回收失败: {}", mConfig.id, rp.name, outError);
        if (online) online->sendMessage("§c[GameMOD] 改枪沙盒回收未完成，请重新登录以恢复背包。");
        restoreSnapshotAndReturnLobby = false;
    }
    if (online) UiRouter::getInstance().closeAllUi(*online);
    else UiRouter::getInstance().closeAllUiByName(rp.name, rp.uuid);
    HologramLibFacade::getInstance().cleanupPlayer(online ? online->getRealName() : rp.name);

    if (online && restoreSnapshotAndReturnLobby) {
        // A failed restore must not leave arena equipment in a player's possession. The ACTIVE
        // snapshot is kept for recovery, even if failure occurred after restoring the inventory.
        PlayerSnapshotStore::clearPlayerInventory(*online);
        if (!PlayerSnapshotStore::getInstance().restoreSnapshot(
                *online, true, ConfigManager::getInstance().get().globalLobby, outError
            )) {
            logger().error("房间 {} 退出玩家 {} 的快照恢复失败: {}", mConfig.id, rp.name, outError);
            online->sendMessage("§c[GameMOD] 背包快照恢复失败，请重新登录以重试。");
        }
    }
    if (mState == RoomState::InGame && mConfig.mode == GameModeType::FreeForAll) {
        RoomPlayer departed;
        departed.uuid = rp.uuid;
        departed.name = rp.name;
        departed.stats = rp.stats;
        mDepartedPlayers.insert_or_assign(uuid, std::move(departed));
    }
    mPlayers.erase(it);

    if ((isWaitingState(mState) || mState == RoomState::Countdown)
        && playerCount() < static_cast<size_t>(std::max(2, mConfig.minPlayers))) {
        mState = RoomState::Waiting;
        mStateEnteredTick = currentTick;
        mWaitTimeoutRemainingTicks = 0;
        mCountdownRemainingTicks = 0;
        mLastAnnouncedCountdownSec = -1;
        if (level) refreshAllHuds(*level, currentTick);
    } else if (mState == RoomState::Countdown && !hasRequiredTeams()) {
        mState = RoomState::Preparing;
        mStateEnteredTick = currentTick; // resume the existing timeout budget
        mCountdownRemainingTicks = 0;
        mLastAnnouncedCountdownSec = -1;
        if (level) refreshAllHuds(*level, currentTick);
    } else if (mState == RoomState::InGame && !hasRequiredTeams() && mEmptyTeamSinceTick == 0) {
        mEmptyTeamSinceTick = currentTick;
    }
    // Membership is removed even if recovery must complete at the next login.
    return true;
}

void Room::giveWaitingToolbar(Player& player, RoomPlayer const& rp) const {
    setToolbarItem(player, 0, "minecraft:compass", "§e游戏房间菜单", "room_waiting_hub");
    if (isTeamMode(mConfig.mode)) setToolbarItem(player, 1, "minecraft:blue_dye", "§b选择队伍", "room_team_select");
    setToolbarItem(player, 2, "minecraft:anvil", "§b选择配装", "room_loadout");
    setToolbarItem(
        player, 7, rp.ready ? "minecraft:gray_dye" : "minecraft:emerald",
        rp.ready ? "§7取消准备" : "§a准备", "room_toggle_ready"
    );
    setToolbarItem(player, 8, "minecraft:barrier", "§c退出房间", "room_quit");
    player.refreshInventory();
}

void Room::equipRespawnSwitchToolbar(Player& player) const {
    setToolbarItem(player, 0, "minecraft:compass", "§e切换下次复活配装", "room_respawn_switch");
    player.refreshInventory();
}

bool Room::selectTeam(Player& player, TeamId team, uint64_t currentTick, std::string& outError) {
    outError.clear();
    auto* rp = findPlayer(player.getUuid().asString());
    if (!rp || !isWaitingState(mState) || rp->inGunsmithSandbox) {
        outError = "只能在房间等待区选择队伍";
        return false;
    }
    if (!isTeamMode(mConfig.mode)) {
        outError = "个人死斗不需要选择队伍";
        return false;
    }
    if (!isCombatTeam(team)) {
        outError = "请选择红队或蓝队";
        return false;
    }
    if (rp->team == team) return true;

    int const target = countTeam(team) + 1;
    auto const other = team == TeamId::Red ? TeamId::Blue : TeamId::Red;
    int const opposite = countTeam(other) - (rp->team == other ? 1 : 0);
    if (target > mConfig.maxPlayers / 2) {
        outError = "该队已满";
        return false;
    }
    if (mConfig.rules.enforceTeamBalance && target > opposite + 1) {
        outError = "为保持人数平衡，请加入人数较少的队伍";
        return false;
    }

    rp->team = team;
    rp->ready = false;
    rp->lastActiveTick = currentTick;
    giveWaitingToolbar(player, *rp);
    refreshAllHuds(player.getLevel(), currentTick);
    return true;
}

bool Room::selectLoadout(Player& player, std::string const& loadoutRef, bool forRespawnSwitch, std::string& outError) {
    outError.clear();
    auto* rp = findPlayer(player.getUuid().asString());
    if (!rp || rp->inGunsmithSandbox) {
        outError = "当前无法选择配装";
        return false;
    }
    bool const roundRespawn = mConfig.mode == GameModeType::SearchAndDestroy;
    if (forRespawnSwitch ? (mState != RoomState::InGame || rp->alive || (!rp->respawnAtTick && !roundRespawn))
                         : !isWaitingState(mState)) {
        outError = forRespawnSwitch ? "只能在等待复活时切换下次配装" : "只能在房间等待区选择配装";
        return false;
    }
    if (!usableLoadout(rp->uuid, loadoutRef)) {
        outError = "该配装未配置、已停用或不存在";
        return false;
    }

    if (forRespawnSwitch) rp->pendingRespawnLoadout = loadoutRef;
    else if (rp->activeLoadoutRef != loadoutRef) {
        rp->activeLoadoutRef = loadoutRef;
        rp->ready = false;
        giveWaitingToolbar(player, *rp);
        UiRouter::getInstance().updateWaitingHubReadySlot(player, false, countReady(), static_cast<int>(playerCount()));
    }
    savePreferredLoadout(mDb, *rp, loadoutRef);
    return true;
}

bool Room::toggleReady(Player& player, uint64_t currentTick, std::string& outError) {
    outError.clear();
    auto* rp = findPlayer(player.getUuid().asString());
    bool const cancelCountdown = mState == RoomState::Countdown && !mCountdownTriggeredByTimeout && rp && rp->ready;
    if (!rp || rp->inGunsmithSandbox || (!isWaitingState(mState) && !cancelCountdown)) {
        outError = "当前无法切换准备状态";
        return false;
    }
    if (!rp->ready && (!isEligibleParticipant(rp->team) || !usableLoadout(rp->uuid, rp->activeLoadoutRef))) {
        outError = isTeamMode(mConfig.mode) ? "请先选择队伍和可用配装" : "请先选择可用配装";
        return false;
    }

    rp->ready = !rp->ready;
    rp->lastActiveTick = currentTick;
    auto& level = player.getLevel();
    if (cancelCountdown) {
        mState = RoomState::Preparing;
        mStateEnteredTick = currentTick;
        mCountdownRemainingTicks = 0;
        mLastAnnouncedCountdownSec = -1;
        broadcastMessage(level, "§e[GameMOD] 有玩家取消准备，已返回准备阶段。");
    }
    giveWaitingToolbar(player, *rp);
    UiRouter::getInstance().updateWaitingHubReadySlot(player, rp->ready, countReady(), static_cast<int>(playerCount()));
    if (mState == RoomState::Preparing && allReadyAndBalanced()) enterCountdown(level, currentTick, false);
    else refreshAllHuds(level, currentTick);
    return true;
}

TeamId Room::pickBalancedTeam() const noexcept {
    int const red = countTeam(TeamId::Red);
    int const blue = countTeam(TeamId::Blue);
    int const limit = mConfig.maxPlayers / 2;
    if (red <= blue && red < limit) return TeamId::Red;
    if (blue < limit) return TeamId::Blue;
    if (red < limit) return TeamId::Red;
    return TeamId::None;
}

bool Room::allReadyAndBalanced() const noexcept {
    if (playerCount() < static_cast<size_t>(std::max(2, mConfig.minPlayers)) || !hasRequiredTeams()) return false;
    if (isTeamMode(mConfig.mode) && mConfig.rules.enforceTeamBalance
        && std::abs(countTeam(TeamId::Red) - countTeam(TeamId::Blue)) > 1) return false;
    return std::all_of(mPlayers.begin(), mPlayers.end(), [this](auto const& entry) {
        auto const& rp = entry.second;
        return isEligibleParticipant(rp.team) && !rp.inGunsmithSandbox && !rp.activeLoadoutRef.empty() && rp.ready;
    });
}

bool Room::autoAssignUnreadyPlayers(Level& level) {
    auto const fallback = defaultLoadout();
    if (fallback.empty()) return false;
    std::vector<RoomPlayer*> ordered;
    ordered.reserve(mPlayers.size());
    for (auto& [uuid, rp] : mPlayers) ordered.push_back(&rp);
    std::sort(ordered.begin(), ordered.end(), [](RoomPlayer const* a, RoomPlayer const* b) {
        if (a->ready != b->ready) return !a->ready;
        return a->uuid < b->uuid;
    });

    auto& sandbox = GunsmithSandbox::getInstance();
    for (auto* rp : ordered) {
        auto* player = onlinePlayer(level, *rp);
        if (rp->inGunsmithSandbox || sandbox.isInSandbox(rp->uuid)) {
            std::string error;
            if (!sandbox.forceAbortByUuid(rp->uuid, player, &error)) {
                if (!rp->forcedByTimeout) {
                    logger().warn("房间 {} 玩家 {} 改枪沙盒回收失败，暂缓开局: {}", mConfig.id, rp->name, error);
                    if (player) player->sendMessage("§c[GameMOD] 改枪沙盒回收失败，请重新登录再加入。");
                    rp->forcedByTimeout = true;
                }
                return false;
            }
            rp->inGunsmithSandbox = false;
            if (player) {
                player->sendMessage("§e[GameMOD] 开局准备已结束，未保存的改枪改动已丢弃。");
                giveWaitingToolbar(*player, *rp);
            }
        }
        if (!isEligibleParticipant(rp->team)) {
            rp->team = isTeamMode(mConfig.mode) ? pickBalancedTeam() : TeamId::None;
            rp->forcedByTimeout = true;
        }
        if (!usableLoadout(rp->uuid, rp->activeLoadoutRef)) {
            rp->activeLoadoutRef = fallback;
            rp->forcedByTimeout = true;
        }
    }

    if (!isTeamMode(mConfig.mode)) return true;
    // Departures can leave all remaining players in one team. Move unready players first.
    int red = countTeam(TeamId::Red);
    int blue = countTeam(TeamId::Blue);
    for (auto* rp : ordered) {
        if (red > blue && (blue == 0 || (mConfig.rules.enforceTeamBalance && red > blue + 1))
            && rp->team == TeamId::Red) {
            rp->team = TeamId::Blue;
            --red;
            ++blue;
            rp->forcedByTimeout = true;
        } else if (blue > red && (red == 0 || (mConfig.rules.enforceTeamBalance && blue > red + 1))
                   && rp->team == TeamId::Blue) {
            rp->team = TeamId::Red;
            --blue;
            ++red;
            rp->forcedByTimeout = true;
        }
    }
    return true;
}

void Room::enterPreparing(uint64_t currentTick) {
    mState = RoomState::Preparing;
    mStateEnteredTick = currentTick;
    mWaitTimeoutRemainingTicks = toTicks(mConfig.waitTimeoutSec);
    mLastAnnouncedCountdownSec = -1;
}

void Room::enterCountdown(Level& level, uint64_t currentTick, bool triggeredByTimeout) {
    if (mState != RoomState::Preparing || playerCount() < static_cast<size_t>(std::max(2, mConfig.minPlayers))) return;
    if (defaultLoadout().empty()) {
        if (mLastAnnouncedCountdownSec != -2) {
            broadcastMessage(level, "§c[GameMOD] 没有可用的默认预设套装，无法开局。请联系管理员。");
            logger().warn("房间 {} 无法开局：没有可用的默认预设套装", mConfig.id);
            mLastAnnouncedCountdownSec = -2;
        }
        return;
    }
    if (triggeredByTimeout && !autoAssignUnreadyPlayers(level)) return;
    for (auto const& [uuid, rp] : mPlayers) {
        if (!onlinePlayer(level, rp) || !isEligibleParticipant(rp.team) || rp.inGunsmithSandbox
            || GunsmithSandbox::getInstance().isInSandbox(uuid) || !usableLoadout(uuid, rp.activeLoadoutRef)) return;
    }
    if (!hasRequiredTeams()) return;

    mWaitTimeoutRemainingTicks = remaining(mWaitTimeoutRemainingTicks, currentTick, mStateEnteredTick);
    mState = RoomState::Countdown;
    mStateEnteredTick = currentTick;
    mCountdownRemainingTicks = toTicks(mConfig.countdownSec);
    mCountdownTriggeredByTimeout = triggeredByTimeout;
    mLastAnnouncedCountdownSec = -1;
    if (triggeredByTimeout) broadcastMessage(level, isTeamMode(mConfig.mode)
        ? "§e[GameMOD] 已自动分配缺少的队伍和配装，进入开局倒计时。"
        : "§e[GameMOD] 已自动补齐配装，进入开局倒计时。");
    refreshAllHuds(level, currentTick);
}

bool Room::forceStart(Level& level, uint64_t currentTick, std::string& outError) {
    outError.clear();
    if (!isWaitingState(mState) || !mConfig.enabled || std::holds_alternative<std::monostate>(mMode->rules)) {
        outError = "当前房间状态无法强制开始";
        return false;
    }
    if (playerCount() < static_cast<size_t>(std::max(2, mConfig.minPlayers))) {
        outError = "至少需要 " + std::to_string(mConfig.minPlayers) + " 名玩家才能开始";
        return false;
    }
    if (defaultLoadout().empty()) {
        outError = "没有可用的默认预设套装，无法开局";
        return false;
    }
    if (mState == RoomState::Waiting) enterPreparing(currentTick);
    enterCountdown(level, currentTick, true);
    if (mState != RoomState::Countdown) {
        outError = isTeamMode(mConfig.mode) ? "无法完成队伍或装备分配，请确认所有玩家在线且已退出改枪沙盒"
                                             : "无法完成装备分配，请确认所有玩家在线且已退出改枪沙盒";
        return false;
    }
    return true;
}

bool Room::forceStop(Level& level, uint64_t currentTick, std::string const& reason) {
    if (mState == RoomState::InGame) {
        beginEnding(level, MatchOutcome{TeamId::None, reason.empty() ? "对局已由管理员停止" : reason, {}, false}, currentTick);
        return true;
    }
    if (mState == RoomState::Ending || mPlayers.empty()) return false;
    if (!reason.empty()) broadcastMessage(level, "§e[GameMOD] " + reason);
    shutdownReturnAll(&level);
    return true;
}

void Room::beginMatch(Level& level, uint64_t currentTick) {
    if (mState != RoomState::Countdown) return;
    if (playerCount() < static_cast<size_t>(std::max(2, mConfig.minPlayers))) {
        mState = RoomState::Waiting;
        mStateEnteredTick = currentTick;
        mWaitTimeoutRemainingTicks = 0;
        return;
    }
    if (!hasRequiredTeams()) {
        mState = RoomState::Preparing;
        mStateEnteredTick = currentTick;
        return;
    }
    if (defaultLoadout().empty()) {
        mState = RoomState::Preparing;
        mStateEnteredTick = currentTick;
        mLastAnnouncedCountdownSec = -1;
        enterCountdown(level, currentTick, mCountdownTriggeredByTimeout);
        return;
    }

    // Close input surfaces while the room is still invulnerable. Preserve the original
    // inventory snapshots until normal ending/quit, including when dispensing fails.
    auto& sandbox = GunsmithSandbox::getInstance();
    for (auto& [uuid, rp] : mPlayers) {
        auto* player = onlinePlayer(level, rp);
        if (!player) return;
        UiRouter::getInstance().closeAllUi(*player);
        if (rp.inGunsmithSandbox || sandbox.isInSandbox(uuid)) {
            std::string error;
            if (!sandbox.forceAbortByUuid(uuid, player, &error)) {
                logger().warn("房间 {} 玩家 {} 改枪沙盒回收失败，暂缓开局: {}", mConfig.id, rp.name, error);
                player->sendMessage("§c[GameMOD] 改枪沙盒回收失败，请重新登录再加入。");
                mState = RoomState::Preparing;
                mStateEnteredTick = currentTick;
                mCountdownRemainingTicks = 0;
                mLastAnnouncedCountdownSec = -1;
                return;
            }
        }
        rp.inGunsmithSandbox = false;
        rp.alive = false;
        rp.stats = {};
        rp.recentDamagers.clear();
        rp.pendingRespawnLoadout.clear();
        rp.respawnAtTick = 0;
    }
    mMatchStartTick = currentTick;
    mLastPeriodicCheckTick = currentTick;
    mEmptyTeamSinceTick = 0;
    mDepartedPlayers.clear();

    auto* search = std::get_if<SearchAndDestroyRules>(&mMode->rules);
    uint64_t const matchDuration = toTicks(mConfig.rules.matchDurationSec);
    uint64_t const timedModeDuration = matchDuration ? matchDuration : std::numeric_limits<uint64_t>::max();
    int const scoreLimit = mConfig.rules.targetScore > 0 ? mConfig.rules.targetScore : std::numeric_limits<int>::max();
    if (auto* tdm = std::get_if<TeamDeathmatchMode>(&mMode->rules)) {
        tdm->onMatchStart(mConfig);
    } else if (auto* dom = std::get_if<DominationRules>(&mMode->rules)) {
        DominationSettings settings;
        settings.zones = {objectiveZone(mConfig, PointRole::CaptureA), objectiveZone(mConfig, PointRole::CaptureB),
                          objectiveZone(mConfig, PointRole::CaptureC)};
        settings.targetScore = scoreLimit;
        settings.matchDurationTicks = timedModeDuration;
        dom->start(settings, currentTick);
    } else if (auto* ffa = std::get_if<FreeForAllRules>(&mMode->rules)) {
        ffa->start({scoreLimit, timedModeDuration}, currentTick);
    } else if (search) {
        SearchAndDestroySettings settings;
        settings.sites = {objectiveZone(mConfig, PointRole::BombSiteA), objectiveZone(mConfig, PointRole::BombSiteB)};
        settings.targetRoundWins = scoreLimit;
        if (matchDuration) settings.matchDurationTicks = matchDuration;
        search->start(settings, currentTick, objectiveRoster(level, mPlayers, mConfig.bounds, currentTick));
    }

    bool spawned = true;
    if (search) {
        spawned = spawnSearchRound(level, currentTick);
    } else {
        for (auto& [uuid, rp] : mPlayers) {
            if (auto* player = onlinePlayer(level, rp)) spawnPlayerIntoMatch(level, *player, rp, currentTick);
            if (!rp.alive) { spawned = false; break; }
        }
    }
    if (!spawned) {
        broadcastMessage(level, "§c[GameMOD] 战场出生点或配装不可用，本次开局已取消。");
        shutdownReturnAll(&level);
        return;
    }

    mState = RoomState::InGame;
    mStateEnteredTick = currentTick;
    for (auto const& [uuid, rp] : mPlayers) {
        if (auto* player = onlinePlayer(level, rp)) {
            if (!search) HudService::getInstance().sendTitle(*player, "§a§l战斗开始",
                "§f" + std::string(isTeamMode(mConfig.mode) ? toDisplayName(rp.team) : toModeShortName(mConfig.mode)));
        }
    }
    refreshAllHuds(level, currentTick);
}

void Room::spawnPlayerIntoMatch(Level& level, Player& player, RoomPlayer& rp, uint64_t currentTick, bool newRound) {
    if (!isEligibleParticipant(rp.team)) return;
    auto const liveEnemies = collectAliveEnemies(level, rp);
    std::vector<Location> enemies;
    enemies.reserve(liveEnemies.size());
    for (auto const* enemy : liveEnemies) enemies.push_back(PlayerSnapshotStore::getPlayerLocation(*enemy));
    std::optional<Location> spawn;
    if (auto* tdm = std::get_if<TeamDeathmatchMode>(&mMode->rules)) {
        auto const role = rp.team == TeamId::Blue ? PointRole::BlueSpawn : PointRole::RedSpawn;
        auto const exposure = sampleSpawnExposure(mConfig.getRolePoints(role), liveEnemies);
        spawn = tdm->selectRespawnLocation(mConfig, rp.team, enemies, currentTick, exposure);
    } else {
        auto spawnTeam = rp.team;
        // Spawn pools represent the starting sides; swap them when the attacking side changes.
        if (auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules);
            search && search->round().attackers == TeamId::Blue) {
            spawnTeam = rp.team == TeamId::Red ? TeamId::Blue : TeamId::Red;
        }
        auto const role = spawnTeam == TeamId::Red ? PointRole::RedSpawn :
                          spawnTeam == TeamId::Blue ? PointRole::BlueSpawn : PointRole::NeutralSpawn;
        auto& selector = spawnTeam == TeamId::Red ? mMode->redSpawns :
                         spawnTeam == TeamId::Blue ? mMode->blueSpawns : mMode->neutralSpawns;
        auto const& spawns = mConfig.getRolePoints(role);
        auto const exposure = sampleSpawnExposure(spawns, liveEnemies);
        if (auto const index = selector.selectBestIndex(spawns, enemies, currentTick, {}, exposure); index && *index < spawns.size()) {
            spawn = spawns[*index];
        }
    }
    if (!spawn) {
        logger().warn("房间 {} 没有玩家 {} 的可用出生点", mConfig.id, rp.name);
        return;
    }

    UiRouter::getInstance().closeAllUi(player);
    auto ref = rp.pendingRespawnLoadout.empty() ? rp.activeLoadoutRef : rp.pendingRespawnLoadout;
    if (!usableLoadout(rp.uuid, ref)) ref = defaultLoadout();
    auto& armory = ArmoryManager::getInstance();
    bool const firstSpawn = newRound || mState == RoomState::Countdown || rp.stats.deaths == 0;
    bool const provideAmmo = ConfigManager::getInstance().get().loadout.autoProvideAmmo
                          && (firstSpawn || mConfig.rules.refillAmmoOnRespawn);
    auto equip = [&](std::string const& loadout) {
        if (loadout.empty()) return false;
        std::string error;
        bool const equipped = armory.equipLoadoutToPlayer(player, loadout, rp.team, mConfig.rules.equipTeamArmorMarker, provideAmmo, error);
        if (!equipped) {
            logger().warn("房间 {} 发放玩家 {} 的配装 {} 失败: {}", mConfig.id, rp.name, loadout, error);
            return false;
        }
        // Some invalid NBT entries are skipped by the dispenser. Do not mark a player
        // alive if the selected kit placed nothing into their inventory.
        auto& inventory = player.getInventory();
        for (int slot = 0; slot < inventory.getContainerSize(); ++slot) {
            if (!inventory.getItem(slot).isNull()) return true;
        }
        logger().warn("房间 {} 给玩家 {} 的配装 {} 未发放任何物品", mConfig.id, rp.name, loadout);
        return false;
    };
    if (!equip(ref)) {
        auto fallback = defaultLoadout();
        if (fallback == ref || !equip(fallback)) {
            player.sendMessage("§c[GameMOD] 没有可发放的配装，无法入场。");
            return;
        }
        ref = std::move(fallback);
    }

    rp.activeLoadoutRef = std::move(ref);
    rp.pendingRespawnLoadout.clear();
    rp.recentDamagers.clear();
    rp.lastDamagedTick = currentTick;
    rp.lastActiveTick = currentTick;
    rp.outOfBoundsSinceTick = 0;
    PlayerSnapshotStore::healAndFeed(player);
    player.setPlayerGameType(GameType::Adventure);
    teleportWithinRoom(player, rp, *spawn, currentTick);
    // The client can lose visibility/HUD state during a dimension switch. Delayed
    // HUD sync restores visibility again after the client loads the new dimension.
    HologramLibFacade::getInstance().restorePlayerVisibility(player.getRealName());
    rp.respawnAtTick = 0;
    rp.spawnProtectUntilTick = currentTick + toTicks(mConfig.rules.spawnProtectionSec);
    rp.spawnedAtTick = currentTick;
    rp.alive = true;
    if (newRound && player.getInventory().getItem(kObjectiveSlot).isNull()) {
        setToolbarItem(player, kObjectiveSlot, "minecraft:clock", "§6爆破目标 · 安装/拆除", "room_objective");
        player.refreshInventory();
    }
}

bool Room::spawnSearchRound(Level& level, uint64_t currentTick) {
    auto const& search = std::get<SearchAndDestroyRules>(mMode->rules);
    if (search.round().phase != SearchRoundPhase::Playing) return false;
    mMode->roundCombatEpoch = currentTick;
    mMode->roundIntermissionUntil = 0;
    for (auto& [uuid, rp] : mPlayers) {
        rp.alive = false;
        rp.recentDamagers.clear();
    }
    for (auto& [uuid, rp] : mPlayers) {
        if (!search.canParticipate(uuid)) continue;
        auto* player = onlinePlayer(level, rp);
        if (!player) continue;
        spawnPlayerIntoMatch(level, *player, rp, currentTick, true);
        if (!rp.alive) return false;
        HudService::getInstance().sendTitle(*player, "§6第 " + std::to_string(search.round().number) + " 回合",
            rp.team == search.round().attackers ? "§c进攻方：安装炸弹 · /game objective" : "§9防守方：阻止或拆除炸弹");
    }
    return true;
}

bool Room::interactObjective(Player& player, uint64_t currentTick, std::string& outError) {
    outError.clear();
    auto* search = std::get_if<SearchAndDestroyRules>(&mMode->rules);
    auto const uuid = player.getUuid().asString();
    auto const* member = findPlayer(uuid);
    if (!search || !member || !canPlayerFight(*member)) {
        outError = "只能在爆破模式进行中的回合内操作目标";
        return false;
    }
    auto& level = player.getLevel();
    tickMode(level, currentTick); // Resolve the deadline before allowing a new channel.
    if (!canPlayerFight(*member) || !search->interact(uuid, currentTick, objectiveRoster(level, mPlayers, mConfig.bounds, currentTick))) {
        outError = "当前位置或回合状态无法安装/拆除炸弹；请靠近目标并确保附近无敌人";
        return false;
    }
    markPlayerActive(uuid, currentTick);
    refreshAllHuds(level, currentTick);
    return true;
}

void Room::recordDamage(
    std::string const& victimUuid,
    std::string const& attackerUuid,
    float damage,
    uint64_t currentTick
) {
    auto* victim = findPlayer(victimUuid);
    if (!victim || !canPlayerFight(*victim) || !std::isfinite(damage) || damage <= 0.0f) return;
    victim->lastDamagedTick = currentTick;
    auto const window = toTicks(mConfig.rules.assistWindowSec);
    auto& recent = victim->recentDamagers;
    std::erase_if(recent, [=](DamageRecord const& hit) { return elapsed(currentTick, hit.serverTick) > window; });

    auto* attacker = findPlayer(attackerUuid);
    if (!attacker || attacker == victim || !canPlayerFight(*attacker)) return;
    attacker->stats.damageDealt += damage;
    if (!areOpponents(*attacker, *victim) || window == 0) return;
    auto const it = std::find_if(recent.begin(), recent.end(), [&](DamageRecord const& hit) {
        return hit.attackerUuid == attackerUuid;
    });
    if (it == recent.end()) recent.push_back({attackerUuid, damage, currentTick});
    else {
        it->serverTick = currentTick;
        it->damage += damage;
    }
}

void Room::clearSpawnProtection(std::string const& uuid) {
    if (auto* rp = findPlayer(uuid)) rp->spawnProtectUntilTick = 0;
}

void Room::markPlayerActive(std::string const& uuid, uint64_t currentTick) {
    if (auto* rp = findPlayer(uuid)) rp->lastActiveTick = currentTick;
}

void Room::handlePlayerLethalHit(
    Level& level,
    Player& victim,
    Player* killer,
    bool headshot,
    std::string const& weaponName,
    uint64_t currentTick,
    TaczAdapter::AmmoReward const* ammoReward
) {
    auto* dead = findPlayer(victim.getUuid().asString());
    if (!dead || !canPlayerFight(*dead)) return;
    auto* attacker = killer && killer != &victim ? findPlayer(killer->getUuid().asString()) : nullptr;
    if (attacker && !canPlayerFight(*attacker)) attacker = nullptr;
    bool const search = mConfig.mode == GameModeType::SearchAndDestroy;
    if (search) {
        tickMode(level, currentTick); // A prior deadline cannot be beaten by a late damage callback.
        if (!canPlayerFight(*dead)) return;
    }
    auto const assistWindow = toTicks(mConfig.rules.assistWindowSec);
    std::vector<RoomPlayer*> assisters;
    if ((!attacker || areOpponents(*attacker, *dead)) && assistWindow > 0) {
        for (auto const& hit : dead->recentDamagers) {
            if (elapsed(currentTick, hit.serverTick) > assistWindow) continue;
            auto* assister = findPlayer(hit.attackerUuid);
            if (assister && assister != attacker && areOpponents(*assister, *dead)) assisters.push_back(assister);
        }
    }

    dead->alive = false;
    dead->respawnAtTick = search ? 0 : currentTick + std::max<uint64_t>(1, toTicks(mConfig.rules.respawnDelaySec));
    dead->spawnProtectUntilTick = 0;
    dead->outOfBoundsSinceTick = 0;
    if (auto* tdm = std::get_if<TeamDeathmatchMode>(&mMode->rules)) {
        tdm->onKill(mConfig, attacker, *dead, assisters, headshot && attacker);
    } else {
        auto* credited = attacker && areOpponents(*attacker, *dead) ? attacker : nullptr;
        recordKillStats(credited, *dead, assisters, headshot && credited);
        if (auto* ffa = std::get_if<FreeForAllRules>(&mMode->rules); ffa && credited) {
            ffa->onKill(credited->uuid, dead->uuid, currentTick);
        }
    }
    dead->recentDamagers.clear();

    auto& holo = HologramLibFacade::getInstance();
    UiRouter::getInstance().closeAllUi(victim);
    PlayerSnapshotStore::healAndFeed(victim);
    PlayerSnapshotStore::clearPlayerInventory(victim);
    // A broadcast death animation is also received by the victim: clients
    // can treat it as native death even though the server cancelled the hit.
    holo.playHurtEffect(static_cast<int64_t>(victim.getRuntimeID().rawID));
    holo.setPlayerHidden(victim.getRealName(), true);
    // Stage the dead player out of combat without entering vanilla death or
    // switching to spectator mode (which would disable the loadout toolbar).
    if (mConfig.gatherPoint) teleportWithinRoom(victim, *dead, *mConfig.gatherPoint, currentTick);
    equipRespawnSwitchToolbar(victim);
    HudService::getInstance().sendTitle(
        victim,
        attacker ? "§c你被 " + attacker->name + " 击杀" : "§c你已阵亡",
        search ? "§e下回合入场 · 使用指南针切换配装"
               : "§e" + std::to_string(mConfig.rules.respawnDelaySec) + " 秒后复活 · 使用指南针切换配装"
    );
    auto const victimLabel = std::string(teamColor(dead->team)) + dead->name;
    if (attacker) {
        auto const weapon = weaponName.empty() ? "" : " §7[" + weaponName + "]";
        broadcastMessage(level, std::string(teamColor(attacker->team)) + attacker->name + weapon + " §7☠ " + victimLabel);
        if (ammoReward && mConfig.rules.bonusMagOnKill && areOpponents(*attacker, *dead)) {
            TaczAdapter::giveBonusMagOnKill(*killer, *ammoReward);
        }
    } else {
        broadcastMessage(level, victimLabel + " §7阵亡");
    }
    tickMode(level, currentTick);
    if (mState == RoomState::InGame) refreshAllHuds(level, currentTick);
}

std::vector<Player const*> Room::collectAliveEnemies(Level& level, RoomPlayer const& participant) const {
    std::vector<Player const*> enemies;
    for (auto const& [uuid, rp] : mPlayers) {
        if (rp.alive && areOpponents(rp, participant)) {
            if (auto* player = onlinePlayer(level, rp)) enemies.push_back(player);
        }
    }
    return enemies;
}

void Room::tickMode(Level& level, uint64_t currentTick) {
    if (mState != RoomState::InGame) return;
    auto const red = countTeam(TeamId::Red);
    auto const blue = countTeam(TeamId::Blue);
    bool const lostCompetition = isTeamMode(mConfig.mode) ? red == 0 || blue == 0 : mPlayers.size() < 2;
    if (lostCompetition) {
        if (!mEmptyTeamSinceTick) mEmptyTeamSinceTick = currentTick;
    } else {
        mEmptyTeamSinceTick = 0;
    }
    int const emptySec = mEmptyTeamSinceTick ? ticksToSeconds(elapsed(currentTick, mEmptyTeamSinceTick)) : 0;
    if (auto const* tdm = std::get_if<TeamDeathmatchMode>(&mMode->rules)) {
        if (auto outcome = tdm->checkWinCondition(mConfig, ticksToSeconds(elapsed(currentTick, mMatchStartTick)),
                                                  red, blue, emptySec)) {
            beginEnding(level, *outcome, currentTick);
        }
        return;
    }

    if (auto* dom = std::get_if<DominationRules>(&mMode->rules)) {
        dom->tick(currentTick, objectiveRoster(level, mPlayers, mConfig.bounds, currentTick));
        if (dom->outcome()) {
            beginEnding(level, matchOutcome(*dom->outcome()), currentTick);
            return;
        }
    } else if (auto* ffa = std::get_if<FreeForAllRules>(&mMode->rules)) {
        ffa->tick(currentTick);
        if (ffa->outcome()) {
            beginEnding(level, matchOutcome(*ffa->outcome()), currentTick);
            return;
        }
    } else if (auto* search = std::get_if<SearchAndDestroyRules>(&mMode->rules)) {
        auto const previous = search->round().phase;
        auto const participants = objectiveRoster(level, mPlayers, mConfig.bounds, currentTick);
        search->tick(currentTick, participants);
        auto const& round = search->round();
        if (search->outcome()) {
            beginEnding(level, matchOutcome(*search->outcome()), currentTick);
            return;
        }
        if (previous != round.phase && round.phase == SearchRoundPhase::BombPlanted) {
            broadcastMessage(level, "§6[GameMOD] 炸弹已安装：" + std::string(toKey(*round.plantedSite)));
        } else if (previous != SearchRoundPhase::RoundEnded && round.phase == SearchRoundPhase::RoundEnded) {
            mMode->roundCombatEpoch = 0;
            mMode->roundIntermissionUntil = currentTick + kRoundIntermission;
            broadcastMessage(level, "§6[GameMOD] 回合结束 · " + std::string(reasonText(round.reason))
                + " · " + (round.winner == TeamId::None ? "平局" : std::string(toDisplayName(round.winner)) + "获胜"));
            for (auto& [uuid, member] : mPlayers) {
                member.alive = false;
                member.spawnProtectUntilTick = 0;
                member.recentDamagers.clear();
                if (auto* player = onlinePlayer(level, member)) {
                    UiRouter::getInstance().closeAllUi(*player);
                    PlayerSnapshotStore::clearPlayerInventory(*player);
                    if (mConfig.gatherPoint) teleportWithinRoom(*player, member, *mConfig.gatherPoint, currentTick);
                    equipRespawnSwitchToolbar(*player);
                }
            }
            refreshAllHuds(level, currentTick);
        }
        if (round.phase == SearchRoundPhase::RoundEnded && !lostCompetition
            && currentTick >= mMode->roundIntermissionUntil
            && search->beginNextRound(currentTick, participants)) {
            if (!spawnSearchRound(level, currentTick)) {
                beginEnding(level, {TeamId::None, "战场出生点或配装不可用，已终止爆破对局", {}, false}, currentTick);
            } else {
                refreshAllHuds(level, currentTick);
            }
            return;
        }
    }

    if (mPlayers.empty() || (lostCompetition && mConfig.rules.emptyTeamForfeitSec > 0
                              && emptySec >= mConfig.rules.emptyTeamForfeitSec)) {
        if (mPlayers.empty()) {
            beginEnding(level, {TeamId::None, "所有玩家退出", {}, false}, currentTick);
        } else if (!isTeamMode(mConfig.mode)) {
            std::string const winner = mPlayers.begin()->first;
            beginEnding(level, {TeamId::None, winner.empty() ? "所有玩家退出" : "其他玩家均已退出", winner}, currentTick);
        } else {
            TeamId const winner = red > 0 ? TeamId::Red : blue > 0 ? TeamId::Blue : TeamId::None;
            beginEnding(level, {winner, "对方队伍已退出"}, currentTick);
        }
    }
}

void Room::beginEnding(Level& level, MatchOutcome const& outcome, uint64_t currentTick) {
    if (mState != RoomState::InGame) return;
    mState = RoomState::Ending;
    mStateEnteredTick = currentTick;
    mEndingRemainingTicks = toTicks(mConfig.rules.endingDurationSec);
    mLastWinner = outcome.winner;
    mLastAborted = !outcome.completed;
    Roster contenders = mDepartedPlayers;
    for (auto const& [uuid, member] : mPlayers) {
        auto& entry = contenders[uuid];
        entry.uuid = uuid;
        entry.name = member.name;
        entry.stats = member.stats;
    }
    if (auto const winner = contenders.find(outcome.winnerUuid); winner != contenders.end()) {
        mLastWinnerName = winner->second.name;
    } else {
        mLastWinnerName.clear();
    }
    auto const mvp = outcome.completed ? computeMatchMvp(contenders) : MvpSummary{};
    mLastMvpName = mvp.name;

    if (mDb && outcome.completed) {
        MatchHistoryRecord record{};
        record.roomId = mConfig.id;
        record.mode = toModeCode(mConfig.mode);
        record.winnerTeam = toString(mLastWinner);
        record.winnerUuid = outcome.winnerUuid;
        if (auto const* ffa = std::get_if<FreeForAllRules>(&mMode->rules)) {
            record.soloScore = outcome.winnerUuid.empty() ? ffa->leaderScore() : ffa->score(outcome.winnerUuid);
        }
        record.redScore = getRedScore();
        record.blueScore = getBlueScore();
        record.mvpUuid = mvp.uuid;
        record.mvpName = mvp.name;
        record.durationSec = ticksToSeconds(elapsed(currentTick, mMatchStartTick));
        if (!mDb->insertMatchHistory(record)) logger().warn("房间 {} 保存对局历史失败: {}", mConfig.id, mDb->lastError());
    }

    auto& ui = UiRouter::getInstance();
    auto& holo = HologramLibFacade::getInstance();
    auto const title = mLastAborted ? "§e§l对局已终止" : !mLastWinnerName.empty() ? "§6§l" + mLastWinnerName + " 获胜！" :
        mLastWinner == TeamId::None ? "§e§l平局" : std::string(teamColor(mLastWinner))
            + std::string(toDisplayName(mLastWinner)) + "获胜！";
    auto persistStats = [&](std::string const& uuid, RoomPlayer const& member) {
        bool const won = !outcome.winnerUuid.empty() ? uuid == outcome.winnerUuid
            : mLastWinner != TeamId::None && member.team == mLastWinner;
        if (mDb && outcome.completed && !mDb->recordMatchPlayerStats(uuid, member.name, won, member.stats)) {
            logger().warn("房间 {} 保存玩家 {} 的战绩失败: {}", mConfig.id, member.name, mDb->lastError());
        }
    };
    for (auto const& [uuid, member] : mDepartedPlayers) persistStats(uuid, member);
    for (auto& [uuid, rp] : mPlayers) {
        persistStats(uuid, rp);
        rp.alive = false;
        rp.respawnAtTick = 0;
        rp.spawnProtectUntilTick = 0;
        if (auto* player = onlinePlayer(level, rp)) {
            ui.closeAllUi(*player);
            PlayerSnapshotStore::clearPlayerInventory(*player);
            holo.restorePlayerVisibility(player->getRealName());
            HudService::getInstance().sendTitle(*player, title, "§f" + outcome.reason);
        }
    }
    broadcastMessage(level, "§6[GameMOD] §f" + outcome.reason);
    if (!mLastMvpName.empty()) broadcastMessage(level, "§6[GameMOD] §f本局 MVP：§e" + mLastMvpName);
    refreshAllHuds(level, currentTick);
}

void Room::finishEndingAndReset(Level& level) { shutdownReturnAll(&level); }

void Room::shutdownReturnAll(Level* level) {
    // Ending prevents per-removal transitions and repeated HUD broadcasts during bulk cleanup.
    mState = RoomState::Ending;
    while (!mPlayers.empty()) {
        auto const uuid = mPlayers.begin()->first;
        std::string error;
        removePlayer(uuid, nullptr, level, true, mStateEnteredTick, error);
    }
    *mMode = ModeState{mConfig.mode};
    mDepartedPlayers.clear();
    std::string configError;
    std::vector<std::string> warnings;
    bool const configured = !std::holds_alternative<std::monostate>(mMode->rules)
        && validateRoomParams(mConfig.mode, mConfig.maxPlayers, mConfig.minPlayers, mConfig.countdownSec,
                              mConfig.waitTimeoutSec, configError)
        && validateRoomPoints(mConfig, configError, warnings);
    mState = !mConfig.enabled ? RoomState::Maintenance : configured ? RoomState::Waiting : RoomState::Unconfigured;
    mStateEnteredTick = 0;
    mWaitTimeoutRemainingTicks = 0;
    mCountdownRemainingTicks = 0;
    mMatchStartTick = 0;
    mEndingRemainingTicks = 0;
    mEmptyTeamSinceTick = 0;
    mLastHudRefreshTick = 0;
    mLastPeriodicCheckTick = 0;
    mLastAnnouncedCountdownSec = -1;
    mCountdownTriggeredByTimeout = false;
    mLastWinner = TeamId::None;
    mLastAborted = false;
    mLastWinnerName.clear();
    mLastMvpName.clear();
}

void Room::tick(Level& level, uint64_t currentTick) {
    switch (mState) {
    case RoomState::Waiting:
        if (playerCount() >= static_cast<size_t>(std::max(2, mConfig.minPlayers))) enterPreparing(currentTick);
        break;
    case RoomState::Preparing: {
        if (playerCount() < static_cast<size_t>(std::max(2, mConfig.minPlayers))) {
            mState = RoomState::Waiting;
            mStateEnteredTick = currentTick;
            mWaitTimeoutRemainingTicks = 0;
            mLastAnnouncedCountdownSec = -1;
            break;
        }
        bool const timedOut = remaining(mWaitTimeoutRemainingTicks, currentTick, mStateEnteredTick) == 0;
        if ((timedOut || allReadyAndBalanced())
            && (mLastAnnouncedCountdownSec != -2 || elapsed(currentTick, mLastHudRefreshTick) >= kHudInterval)) {
            enterCountdown(level, currentTick, timedOut);
        }
        break;
    }
    case RoomState::Countdown: {
        int const seconds = getRemainingTimerSec(currentTick);
        if (seconds == 0) {
            beginMatch(level, currentTick);
        } else if (seconds != mLastAnnouncedCountdownSec) {
            mLastAnnouncedCountdownSec = seconds;
            if (seconds <= 5 || seconds == mConfig.countdownSec) {
                for (auto const& [uuid, rp] : mPlayers) {
                    if (auto* player = onlinePlayer(level, rp)) {
                        HudService::getInstance().sendTitle(*player, "§a" + std::to_string(seconds), "§7战斗即将开始", 0, 15, 5);
                    }
                }
            }
        }
        break;
    }
    case RoomState::InGame: {
        tickMode(level, currentTick);
        if (mState != RoomState::InGame) break;
        bool const search = mConfig.mode == GameModeType::SearchAndDestroy;
        auto const sincePreviousCheck = elapsed(currentTick, mLastPeriodicCheckTick);
        bool const periodic = sincePreviousCheck >= kHudInterval;
        uint64_t const previousCheckTick = mLastPeriodicCheckTick;
        if (periodic) mLastPeriodicCheckTick = currentTick;
        std::vector<std::pair<std::string, Player*>> departures;
        for (auto& [uuid, rp] : mPlayers) {
            auto* player = onlinePlayer(level, rp);
            if (!player) continue;
            if (!rp.alive) {
                if (!search && rp.respawnAtTick && currentTick >= rp.respawnAtTick) {
                    spawnPlayerIntoMatch(level, *player, rp, currentTick);
                    if (!rp.alive) departures.emplace_back(uuid, player);
                } else if (periodic && mConfig.gatherPoint) {
                    // Keep respawning players near the staging spot without disabling item use.
                    auto const loc = PlayerSnapshotStore::getPlayerLocation(*player);
                    if (loc.dimension != mConfig.gatherPoint->dimension || loc.distanceTo(*mConfig.gatherPoint) > 1.5f) {
                        teleportWithinRoom(*player, rp, *mConfig.gatherPoint, currentTick);
                    }
                }
                continue;
            }
            if (!periodic) continue;

            auto const movement = player->getVelocity();
            if (movement.x * movement.x + movement.z * movement.z > 0.0025f) rp.lastActiveTick = currentTick;
            if (mConfig.rules.afkKickSec > 0 && elapsed(currentTick, rp.lastActiveTick) >= toTicks(mConfig.rules.afkKickSec)) {
                player->sendMessage("§e[GameMOD] 长时间未操作，已退出对局。");
                departures.emplace_back(uuid, player);
                continue;
            }

            if (mConfig.bounds.enabled && !mConfig.bounds.contains(PlayerSnapshotStore::getPlayerLocation(*player))) {
                if (rp.outOfBoundsSinceTick == 0) rp.outOfBoundsSinceTick = currentTick;
                auto const left = remaining(toTicks(mConfig.bounds.outOfBoundsGraceSec), currentTick, rp.outOfBoundsSinceTick);
                if (left == 0) {
                    handlePlayerLethalHit(level, *player, nullptr, false, {}, currentTick);
                    if (mState != RoomState::InGame) break;
                } else {
                    HudService::getInstance().sendActionBar(
                        *player, "§c请返回战场！剩余 " + std::to_string(ticksToRemainingSeconds(left)) + " 秒"
                    );
                }
            } else {
                rp.outOfBoundsSinceTick = 0;
            }
            if (!rp.alive) continue;

            // The server exposes only a const accessor; this component belongs to the mutable player.
            auto* attributes = const_cast<BaseAttributeMap*>(player->getAttributes().get());
            (void)attributes->setCurrentValue(Player::HUNGER(), 20.0f);
            (void)attributes->setCurrentValue(Player::SATURATION(), 20.0f);
            (void)attributes->setCurrentValue(Player::EXHAUSTION(), 0.0f);
            uint64_t const regenStart = rp.lastDamagedTick + toTicks(mConfig.rules.regenDelaySec);
            uint64_t const regenTicks = elapsed(currentTick, std::max(regenStart, previousCheckTick));
            if (regenTicks && std::isfinite(mConfig.rules.regenHpPerSec) && mConfig.rules.regenHpPerSec > 0) {
                auto const health = player->getAttribute(SharedAttributes::HEALTH());
                float const maxHp = static_cast<float>(player->getMaxHealth());
                if (AttributeInstance const* instance = health.mPtr; instance) {
                    float const currentHp = instance->mCurrentValue;
                    if (currentHp > 0 && currentHp < maxHp) {
                        float const regen = mConfig.rules.regenHpPerSec * (static_cast<float>(regenTicks) / kTicksPerSecond);
                        (void)attributes->setCurrentValue(SharedAttributes::HEALTH(), std::min(maxHp, currentHp + regen));
                    }
                }
            }
        }
        for (auto const& [uuid, player] : departures) {
            std::string error;
            removePlayer(uuid, player, &level, true, currentTick, error);
        }
        break;
    }
    case RoomState::Ending:
        if (!remaining(mEndingRemainingTicks, currentTick, mStateEnteredTick)) {
            finishEndingAndReset(level);
            return;
        }
        break;
    case RoomState::Unconfigured:
    case RoomState::Maintenance:
        return;
    }

    if (elapsed(currentTick, mLastHudRefreshTick) >= kHudInterval) refreshAllHuds(level, currentTick);
    else {
        for (auto& [uuid, rp] : mPlayers) {
            if (rp.pendingHudSync && currentTick >= rp.hudSyncAtTick) {
                if (auto* player = onlinePlayer(level, rp)) {
                    rp.pendingHudSync = false;
                    if (mState != RoomState::InGame || rp.alive) {
                        HologramLibFacade::getInstance().restorePlayerVisibility(player->getRealName());
                    } else if (rp.stats.deaths > 0) {
                        HologramLibFacade::getInstance().setPlayerHidden(player->getRealName(), true);
                    }
                    refreshPlayerHud(*player, rp, currentTick);
                }
            }
        }
    }
}

void Room::refreshAllHuds(Level& level, uint64_t currentTick) {
    mLastHudRefreshTick = currentTick;
    for (auto& [uuid, rp] : mPlayers) {
        auto* player = onlinePlayer(level, rp);
        if (!player) continue;
        if (rp.pendingHudSync) {
            if (currentTick < rp.hudSyncAtTick) continue;
            rp.pendingHudSync = false;
            auto& holo = HologramLibFacade::getInstance();
            if (mState != RoomState::InGame || rp.alive) holo.restorePlayerVisibility(player->getRealName());
            else if (rp.stats.deaths > 0) holo.setPlayerHidden(player->getRealName(), true);
        }
        refreshPlayerHud(*player, rp, currentTick);
    }
}

void Room::refreshPlayerHud(Player& player, RoomPlayer const& rp, uint64_t currentTick) {
    if (rp.pendingHudSync) return;
    int const seconds = getRemainingTimerSec(currentTick);
    auto& hud = HudService::getInstance();
    if (mState == RoomState::Ending) {
        hud.updateEndingHud(player, mConfig, mLastWinner, getRedScore(), getBlueScore(), mLastMvpName, seconds,
                            modeHudInfo(rp, currentTick));
        return;
    }
    auto const loadoutName = rp.activeLoadoutRef.empty() ? "未选择配装"
        : ArmoryManager::getInstance().getLoadoutDisplayName(rp.uuid, rp.activeLoadoutRef);
    if (mState == RoomState::InGame) {
        hud.updateInGameHud(player, mConfig, rp, getRedScore(), getBlueScore(), seconds, loadoutName,
                            modeHudInfo(rp, currentTick));
        if (!rp.alive && mConfig.mode == GameModeType::SearchAndDestroy) {
            hud.sendActionBar(player, "§e下回合入场 · 使用指南针切换配装");
        } else if (!rp.alive && rp.respawnAtTick > currentTick) {
            hud.sendActionBar(player, "§e" + std::to_string(ticksToRemainingSeconds(rp.respawnAtTick - currentTick))
                + " 秒后入场 · 使用指南针切换配装");
        }
    } else if (isWaitingState(mState) || mState == RoomState::Countdown) {
        hud.updateWaitingHud(player, mConfig, mState, rp, static_cast<int>(playerCount()), countReady(), countTeam(TeamId::Red),
            countTeam(TeamId::Blue), seconds, mState == RoomState::Countdown ? mConfig.countdownSec : mConfig.waitTimeoutSec,
            loadoutName);
    }
}

ModeHudInfo Room::modeHudInfo(RoomPlayer const& rp, uint64_t currentTick) const {
    ModeHudInfo info;
    info.winnerName = mLastWinnerName;
    info.aborted = mLastAborted;
    if (auto const* ffa = std::get_if<FreeForAllRules>(&mMode->rules)) {
        info.soloScore = ffa->score(rp.uuid);
        info.soloLeaderScore = ffa->leaderScore();
        info.soloRank = 1;
        auto addPlayer = [&](std::string const& uuid, RoomPlayer const& member) {
            auto const score = ffa->score(uuid);
            if (score > info.soloScore) ++info.soloRank;
            if (score == info.soloLeaderScore && (info.soloLeaderName.empty() || member.name < info.soloLeaderName)) {
                info.soloLeaderName = member.name;
            }
        };
        for (auto const& [uuid, member] : mPlayers) addPlayer(uuid, member);
        for (auto const& [uuid, member] : mDepartedPlayers) addPlayer(uuid, member);
        info.bossProgress = matchProgress(currentTick);
    } else if (auto const* dom = std::get_if<DominationRules>(&mMode->rules)) {
        for (auto const& objective : dom->objectives()) {
            if (!objective.enabled) continue;
            std::string line = "§e" + std::string(toKey(objective.role)) + " §7· " + std::string(teamColor(objective.owner))
                + (objective.owner == TeamId::None ? "中立" : std::string(toDisplayName(objective.owner)));
            if (objective.contested) line += " §6争夺中";
            else if (objective.capturingTeam != TeamId::None && objective.requiredTicks > 0) {
                line += " " + std::string(teamColor(objective.capturingTeam)) + std::string(toDisplayName(objective.capturingTeam))
                    + "占领 " + std::to_string(100 * objective.progressTicks / objective.requiredTicks) + "%";
            }
            info.detailLines.push_back(std::move(line));
        }
    } else if (auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules)) {
        auto const& round = search->round();
        info.detailLines.push_back("§7第 §f" + std::to_string(round.number) + " §7回合 · §f"
            + std::string(rp.team == round.attackers ? "进攻" : "防守"));
        if (round.phase == SearchRoundPhase::RoundEnded) {
            info.detailLines.push_back("§7上回合结果: §f" + std::string(reasonText(round.reason)));
            info.bossText = hasRequiredTeams() ? "§6回合间歇 · " + std::to_string(getRemainingTimerSec(currentTick)) + " 秒"
                                               : "§6回合暂停 · 等待另一队玩家";
        } else if (round.plantedSite) {
            info.bossText = "§c炸弹已安装 · " + std::string(toKey(*round.plantedSite)) + " · "
                + std::to_string(getRemainingTimerSec(currentTick)) + " 秒";
        } else {
            info.bossText = "§6爆破回合 · " + std::to_string(getRemainingTimerSec(currentTick)) + " 秒";
        }
        if (round.interaction && round.interaction->team == rp.team) {
            auto const& progress = *round.interaction;
            info.detailLines.push_back(std::string(progress.kind == BombInteractionKind::Plant ? "§c安装" : "§a拆除")
                + " §f" + std::string(toKey(progress.site)) + " · "
                + std::to_string(progress.requiredTicks ? 100 * progress.progressTicks / progress.requiredTicks : 100) + "%");
        }
        info.bossProgress = matchProgress(currentTick);
    }
    return info;
}

int Room::getRedScore() const noexcept {
    if (auto const* team = std::get_if<TeamDeathmatchMode>(&mMode->rules)) return team->getTeamScore(TeamId::Red);
    if (auto const* dom = std::get_if<DominationRules>(&mMode->rules)) return dom->scores().red;
    if (auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules)) return search->scores().red;
    return 0;
}

int Room::getBlueScore() const noexcept {
    if (auto const* team = std::get_if<TeamDeathmatchMode>(&mMode->rules)) return team->getTeamScore(TeamId::Blue);
    if (auto const* dom = std::get_if<DominationRules>(&mMode->rules)) return dom->scores().blue;
    if (auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules)) return search->scores().blue;
    return 0;
}

int Room::getRemainingTimerSec(uint64_t currentTick) const noexcept {
    switch (mState) {
    case RoomState::Preparing: return ticksToRemainingSeconds(remaining(mWaitTimeoutRemainingTicks, currentTick, mStateEnteredTick));
    case RoomState::Countdown: return ticksToRemainingSeconds(remaining(mCountdownRemainingTicks, currentTick, mStateEnteredTick));
    case RoomState::InGame:
        if (auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules)) {
            return ticksToRemainingSeconds(search->round().phase == SearchRoundPhase::RoundEnded
                ? elapsed(mMode->roundIntermissionUntil, currentTick) : search->round().remainingTicks);
        }
        return ticksToRemainingSeconds(remaining(toTicks(mConfig.rules.matchDurationSec), currentTick, mMatchStartTick));
    case RoomState::Ending: return ticksToRemainingSeconds(remaining(mEndingRemainingTicks, currentTick, mStateEnteredTick));
    default: return 0;
    }
}

RoomBrowserEntryVm Room::toBrowserEntry(uint64_t currentTick) const {
    std::string reason;
    bool const joinable = canJoin(currentTick, reason);
    return {mConfig.id, mConfig.displayName, mConfig.mode, mState, static_cast<int>(playerCount()), mConfig.maxPlayers,
            joinable, joinable ? std::string(toDisplayName(mState)) : std::move(reason)};
}

WaitingHubVm Room::toWaitingHubVm(Player const& player, uint64_t currentTick) const {
    WaitingHubVm vm{};
    vm.roomId = mConfig.id;
    vm.roomDisplayName = mConfig.displayName;
    vm.mode = mConfig.mode;
    vm.state = mState;
    vm.redCount = countTeam(TeamId::Red);
    vm.blueCount = countTeam(TeamId::Blue);
    vm.maxPerTeam = mConfig.maxPlayers / 2;
    vm.readyCount = countReady();
    vm.totalCount = static_cast<int>(playerCount());
    vm.timerSec = getRemainingTimerSec(currentTick);
    auto const profile = DeviceDetector::getInstance().inspectPlayer(player);
    vm.uiPref = profile.preference;
    vm.effectiveMode = profile.effectiveMode;
    if (auto const* rp = findPlayer(profile.uuid)) {
        vm.team = rp->team;
        vm.ready = rp->ready;
        if (!rp->activeLoadoutRef.empty()) {
            auto& armory = ArmoryManager::getInstance();
            vm.activeLoadoutName = armory.getLoadoutDisplayName(profile.uuid, rp->activeLoadoutRef);
            std::string kitId;
            if (rp->activeLoadoutRef.starts_with("kit:")) kitId = rp->activeLoadoutRef.substr(4);
            else if (auto slot = customSlot(rp->activeLoadoutRef)) {
                if (auto loadout = armory.getPlayerLoadout(profile.uuid, *slot)) kitId = loadout->baseKitId;
            }
            if (!kitId.empty()) {
                if (auto kit = armory.findKit(kitId); kit && kit->previewChestLoc) {
                    vm.hasPreviewChest = true;
                    vm.previewChestLoc = kit->previewChestLoc;
                    vm.previewTitle = kit->displayName;
                }
            }
        }
    }
    return vm;
}

TeamSelectVm Room::toTeamSelectVm(std::string const& uuid) const {
    auto const* rp = findPlayer(uuid);
    return {mConfig.id, mConfig.displayName, rp ? rp->team : TeamId::None, countTeam(TeamId::Red), countTeam(TeamId::Blue),
            mConfig.maxPlayers / 2, mConfig.rules.enforceTeamBalance};
}

void Room::broadcastMessage(Level& level, std::string const& message) const {
    for (auto const& [uuid, rp] : mPlayers) {
        if (auto* player = onlinePlayer(level, rp)) player->sendMessage(message);
    }
}

} // namespace gamemod_tacz
