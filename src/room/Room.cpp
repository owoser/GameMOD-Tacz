#include "room/Room.h"
#include "room/RoomManager.h"

#include "armory/ArmoryManager.h"
#include "armory/TaczNbtCodec.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "arena/PlayerStateReconciler.h"
#include "integration/HologramLibFacade.h"
#include "integration/TaczAdapter.h"
#include "integration/TaczGateway.h"
#include "mode/ObjectiveRules.h"
#include "mode/SpawnVisibility.h"
#include "mode/TeamDeathmatchMode.h"
#include "bot/BotManager.h"
#include "core/I18n.h"
#include "economy/EconomyService.h"
#include "items/FunctionalItems.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "net/ServerNetGateway.h"
#include "spectate/SpectateManager.h"
#include "storage/SqliteDb.h"

#include "mc/platform/UUID.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/network/MinecraftPackets.h"
#include "mc/network/packet/SetTitlePacket.h"
#include "mc/world/actor/player/AbilitiesIndex.h"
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
#include <random>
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
std::function<void(Player&)> syncLoadoutPreview;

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

void healAndFeed(Player& player) {
    auto* attributes = const_cast<BaseAttributeMap*>(player.getAttributes().get());
    (void)attributes->setCurrentValue(SharedAttributes::HEALTH(), static_cast<float>(player.getMaxHealth()));
    (void)attributes->setCurrentValue(Player::HUNGER(), 20.0f);
    (void)attributes->setCurrentValue(Player::SATURATION(), 20.0f);
    (void)attributes->setCurrentValue(Player::EXHAUSTION(), 0.0f);
}

void closeNativeScreen(Player& player) {
    (void)net::ServerNetGateway::getInstance().sendOpenScreen(player, net::ScreenKind::CloseAll);
}

void sendActionBar(Player& player, std::string message) {
    auto packet = MinecraftPackets::createPacket(MinecraftPacketIds::SetTitle);
    if (!packet) return;
    auto& title = static_cast<SetTitlePacket&>(*packet);
    title.mType = SetTitlePacketPayload::TitleType::Actionbar;
    title.mTitleText = std::move(message);
    player.sendNetworkPacket(title);
}

void setRespawnPhysics(Player& player, bool waiting) {
    player.setPlayerGameType(GameType::Adventure);
    SpectateManager::resetPlayerPhysics(player);
    player.setAbility(AbilitiesIndex::Invulnerable, waiting);
    player.setAbility(AbilitiesIndex::AttackPlayers, !waiting);
    player.setAbility(AbilitiesIndex::AttackMobs, !waiting);
    player.setAbility(AbilitiesIndex::Build, false);
    player.setAbility(AbilitiesIndex::Mine, false);
}

void teleportWithinRoom(Player& player, RoomPlayer& rp, Location const& loc, uint64_t currentTick) {
    if (playerLocation(player).dimension != loc.dimension) {
        rp.pendingHudSync = true;
        rp.hudSyncAtTick = currentTick + kCrossDimensionHudDelay;
    }
    teleportPlayer(player, loc);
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

std::string_view endingReasonKey(ModeEndReason reason) {
    switch (reason) {
    case ModeEndReason::TargetScore:    return "combat.match.target_score";
    case ModeEndReason::TimeExpired:    return "combat.match.time_expired";
    case ModeEndReason::RoundWinTarget: return "combat.round.round_win_target";
    case ModeEndReason::RoundTimeout:   return "combat.round.timeout";
    case ModeEndReason::BombDetonated:  return "combat.bomb.detonated";
    case ModeEndReason::BombDefused:    return "combat.bomb.defused";
    case ModeEndReason::Elimination:   return "combat.round.elimination";
    case ModeEndReason::TeamForfeit:
    case ModeEndReason::None:          return {};
    }
    return {};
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
                auto const current = playerLocation(*player);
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

bool isInActiveMatch(Room const* room) noexcept {
    return room && (room->state() == RoomState::Countdown || room->state() == RoomState::InGame
        || room->state() == RoomState::Ending);
}

void setRoomLoadoutPreviewSync(std::function<void(Player&)> callback) {
    syncLoadoutPreview = std::move(callback);
}

Location playerLocation(Player const& player) {
    auto const  pos = player.getFeetPos();
    auto const& rot = player.getRotation();
    return {static_cast<int>(player.getDimensionId()), pos.x, pos.y, pos.z, rot.y, rot.x};
}

void teleportPlayer(Player& player, Location const& loc) {
    player.setFallDistance(0.0f);
    player.teleport(Vec3{loc.x, loc.y, loc.z}, DimensionType{loc.dimension}, Vec2{loc.pitch, loc.yaw});
}

void returnToLobby(Player& player) {
    RoomManager::getInstance().beforeInventoryReset(player);
    closeNativeScreen(player);
    (void)net::ServerNetGateway::getInstance().sendHudMatchState(player, net::HudMatchStatePacket{});
    (void)net::ServerNetGateway::getInstance().sendScoreboard(player, net::ScoreboardSnapshotPacket{});
    PlayerStateReconciler::resetPlayerToLobby(player, ConfigManager::getInstance().get().globalLobby.spawn);
    equipLobbyHotbar(player, player.isOperator());
}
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

size_t Room::humanCount() const noexcept {
    return std::ranges::count_if(mPlayers, [](auto const& entry) { return !entry.second.isBot; });
}

size_t Room::minimumHumans() const noexcept {
    return intendedBots() ? 1 : 2;
}

size_t Room::intendedBots() const noexcept {
    return mHostConfig.botsEnabled
        ? static_cast<size_t>(std::clamp(mHostConfig.botTargetCount, 0, std::max(0, mConfig.maxPlayers - 1))) : 0;
}

bool Room::isRanked() const noexcept {
    if (mState == RoomState::InGame || mState == RoomState::Ending) return mRankedMatch && !mHostConfig.isPrivate;
    return !mHostConfig.isPrivate && humanCount() >= 2;
}

net::HostConfigDto Room::hostConfig() const {
    auto snapshot = mHostConfig;
    snapshot.roomState = toString(mState); // Never echo a state supplied in UpdateHostConfig.
    return snapshot;
}

bool Room::canRespawnControl(RoomPlayer const* member) const noexcept {
    return canUseManualRespawn(mState, mConfig.mode, member);
}

void Room::configureDynamic(std::string templateId, std::string hostUuid, std::string hostName, net::HostConfigDto config) {
    mTemplateId = std::move(templateId);
    mHostUuid = std::move(hostUuid);
    mHostName = std::move(hostName);
    mHostConfig = std::move(config);
}

void Room::updateHostConfig(net::HostConfigDto config, Level& level, uint64_t tick) {
    auto const mode = parseGameMode(config.mode).value_or(mConfig.mode);
    if (isWaitingState(mState) && mode != mConfig.mode) {
        mConfig.mode = mode;
        mMode = std::make_unique<ModeState>(mode);
        for (auto& [uuid, member] : mPlayers) {
            member.team = TeamId::None;
            member.ready = false;
            if (auto* online = onlinePlayer(level, member)) giveWaitingToolbar(*online, member);
        }
    }
    mConfig.rules.allowExplosionDestroy = config.templateAllowsExplode && config.allowExplosionDestroy;
    mConfig.rules.allowGlassBreak = config.templateAllowsGlass && config.allowGlassBreak;
    mConfig.rules.friendlyFire = config.friendlyFire;
    mConfig.rules.targetScore = config.targetScore;
    mConfig.rules.matchDurationSec = config.matchTimeSec;
    mHostConfig = std::move(config);
    if (mState == RoomState::Waiting && humanCount() >= minimumHumans()) {
        enterPreparing(level, tick);
    } else if (mState == RoomState::Preparing && humanCount() < minimumHumans()) {
        mState = RoomState::Waiting;
        mStateEnteredTick = tick;
        mWaitTimeoutRemainingTicks = 0;
        mLastAnnouncedCountdownSec = -1;
        syncRoomSnapshots(level, true);
    }
    syncRoster(level);
    refreshAllHuds(level, tick);
}

nlohmann::json Room::waitingSnapshot(std::string const& uuid) const {
    std::vector<net::WaitingMemberDto> members;
    auto& gateway = net::ServerNetGateway::getInstance();
    auto& armory = ArmoryManager::getInstance();
    auto const teamName = [](TeamId team) { return team == TeamId::None ? "unassigned" : toString(team); };
    for (auto const& [id, member] : mPlayers) {
        members.push_back({id, member.name, std::string(teamName(member.team)),
            armory.getLoadoutDisplayName(id, member.activeLoadoutRef), member.ready, isHost(id), member.isBot,
            member.isBot ? 0 : gateway.getPlayerPingMs(id)});
    }
    std::sort(members.begin(), members.end(), [](auto const& a, auto const& b) { return a.uuid < b.uuid; });
    auto const* member = findPlayer(uuid);
    bool const canRespawn = canRespawnControl(member);
    auto const* loadout = member ? &(member->pendingRespawnLoadout.empty()
        ? member->activeLoadoutRef : member->pendingRespawnLoadout) : nullptr;
    return {{"roomId", mConfig.id}, {"roomCode", mHostConfig.roomCode}, {"roomName", mConfig.displayName},
            {"roomState", toString(mState)}, {"alive", member && member->alive},
            {"canRespawnControl", canRespawn}, {"respawnReady", canRespawn && mLastTick >= member->respawnAtTick},
            {"respawnCooldownSec", canRespawn ? respawnCooldownSeconds(member->respawnAtTick, mLastTick) : 0},
            {"mode", toModeCode(mConfig.mode)}, {"members", members}, {"isHost", isHost(uuid)},
            {"maxPlayers", mConfig.maxPlayers},
            {"team", teamName(member ? member->team : TeamId::Spectator)},
            {"loadoutSlot", loadout ? customSlot(*loadout).value_or(0) : 0},
            {"ready", member && member->ready},
            {"redScore", getRedScore()}, {"blueScore", getBlueScore()},
            {"loadoutRef", loadout ? *loadout : std::string{}},
            {"loadoutName", loadout ? armory.getLoadoutDisplayName(uuid, *loadout) : std::string{}}};
}

void Room::syncRoomSnapshots(Level& level, bool includeHostConfig) const {
    auto& gateway = net::ServerNetGateway::getInstance();
    for (auto const& [uuid, member] : mPlayers) {
        if (member.isBot) continue;
        if (auto* player = onlinePlayer(level, member)) {
            (void)gateway.sendRoomState(*player, net::RoomSyncKind::WaitingSnapshot, waitingSnapshot(uuid));
            // The full host config contains the room password; only the host may see it.
            if (includeHostConfig && isHost(uuid)) {
                (void)gateway.sendRoomState(*player, net::RoomSyncKind::HostConfigSnapshot, hostConfig());
            }
        }
    }
}

std::vector<Player*> Room::liveCombatants(Level& level) const {
    std::vector<Player*> players;
    for (auto const& [uuid, member] : mPlayers) {
        if (canPlayerFight(member)) if (auto* player = onlinePlayer(level, member)) players.push_back(player);
    }
    return players;
}

void Room::syncRoster(Level& level) {
    auto const live = liveCombatants(level);
    SpectateManager::getInstance().onRoomRosterChanged(level, mConfig.id, live);
    std::vector<BotHumanCombatant> humans;
    for (auto* player : live) {
        auto const* member = findPlayer(player->getUuid().asString());
        if (member && !member->isBot) humans.push_back({player, member->team});
    }
    BotManager::getInstance().onRoomRosterChanged(mConfig.id, humanCount(), humans, combatEpoch() != 0);
}

bool Room::addSpectator(Player& player, uint64_t tick, std::string& error) {
    auto const uuid = player.getUuid().asString();
    if (mHostConfig.isPrivate || mState != RoomState::InGame || !mConfig.gatherPoint || hasOccupant(uuid)) {
        error = i18n::tr("room.join_locked");
        return false;
    }
    auto const& gather = *mConfig.gatherPoint;
    if (!SpectateManager::getInstance().enterSpectate(player, mConfig.id, gather,
            ConfigManager::getInstance().get().globalLobby.spawn, liveCombatants(player.getLevel()), mConfig.bounds)) {
        error = i18n::tr("cmd.error.failed");
        return false;
    }
    mSpectators.emplace(uuid, player.getRealName());
    closeNativeScreen(player);
    RoomManager::getInstance().beforeInventoryReset(player);
    // Clear the lobby hotbar before distributing the spectator's utility items.
    player.getInventory().clearInventory(-1);
    equipInGameUtilitySlots(player, false);
    RoomPlayer viewer;
    viewer.uuid = uuid;
    viewer.team = TeamId::Spectator;
    refreshPlayerHud(player, viewer, tick);
    return true;
}

void Room::removeSpectator(Player& player, bool returnLobby) {
    if (!mSpectators.erase(player.getUuid().asString())) return;
    SpectateManager::getInstance().leaveSpectate(player);
    if (returnLobby) returnToLobby(player);
}

void Room::spawnConfiguredBots(Level&, uint64_t tick) {
    auto const capacity = static_cast<size_t>(std::max(0, mConfig.maxPlayers));
    auto count = std::min(intendedBots(), capacity - std::min(capacity, humanCount()));
    if (!count) return;
    auto& armory = ArmoryManager::getInstance();
    std::vector<std::string> guns;
    for (auto const& kit : armory.getEnabledKits()) for (auto const& item : kit.items) {
        auto const row = armory.findItem(item.armoryItemId);
        if (row && row->enabled && (row->category == ArmoryCategory::Primary || row->category == ArmoryCategory::Secondary)
            && !TaczGateway::resolveGunAmmoId(row->taczEntityId).empty()) {
            guns.push_back(row->taczEntityId);
        } else if (auto stack = TaczNbtCodec::decodeItemStack(item.rawItemNbtB64)) {
            auto const meta = TaczNbtCodec::extractGunMeta(*stack);
            if (meta && !TaczGateway::resolveGunAmmoId(meta->gunId).empty()) guns.push_back(meta->gunId);
        }
    }
    if (guns.empty()) {
        for (auto const& row : armory.getAllItems()) {
            if (row.enabled && !row.taczEntityId.empty()
                && (row.category == ArmoryCategory::Primary || row.category == ArmoryCategory::Secondary)
                && !TaczGateway::resolveGunAmmoId(row.taczEntityId).empty()) guns.push_back(row.taczEntityId);
        }
    }
    if (guns.empty()) return;
    std::vector<BotSpawnSpec> specs;
    int red = countTeam(TeamId::Red);
    int blue = countTeam(TeamId::Blue);
    std::mt19937 rng(std::random_device{}());
    std::uniform_int_distribution<size_t> choose(0, guns.size() - 1);
    while (count--) {
        auto team = TeamId::None;
        if (isTeamMode(mConfig.mode)) {
            team = red <= blue ? TeamId::Red : TeamId::Blue;
            if (team == TeamId::Red) ++red;
            else ++blue;
        }
        auto const& points = mConfig.getRolePoints(team == TeamId::Red ? PointRole::RedSpawn :
            team == TeamId::Blue ? PointRole::BlueSpawn : PointRole::NeutralSpawn);
        if (points.empty()) continue;
        BotSpawnSpec spec;
        spec.team = team;
        spec.difficulty = static_cast<BotDifficulty>(mHostConfig.botDifficulty);
        spec.spawn = points[specs.size() % points.size()];
        spec.patrolPoints = points;
        spec.gunId = guns[choose(rng)];
        specs.push_back(std::move(spec));
    }
    for (auto const& bot : BotManager::getInstance().spawnBotsForRoom(mConfig.id, specs)) {
        RoomPlayer member;
        member.uuid = bot.uuid;
        member.name = bot.name;
        member.team = bot.team;
        member.ready = true;
        member.isBot = true;
        member.lastActiveTick = tick;
        member.membershipGeneration = ++mMembershipGeneration;
        mPlayers.emplace(member.uuid, std::move(member));
    }
}

void Room::despawnBots() {
    std::erase_if(mPlayers, [](auto const& entry) { return entry.second.isBot; });
    BotManager::getInstance().despawnRoomBots(mConfig.id);
}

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
    if (mState != RoomState::InGame || !participant.alive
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
    else if (mConfig.maxPlayers <= 0 || humanCount() >= static_cast<size_t>(mConfig.maxPlayers)) outReason = i18n::tr("room.full");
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
        if (isTeamMode(mConfig.mode)) {
            rp.team = pickBalancedTeam();
            if (rp.team == TeamId::None) {
                // An occupied Bot seat may be replaced; the manager retires it only after admission succeeds.
                auto const bot = std::ranges::find_if(mPlayers, [](auto const& entry) { return entry.second.isBot; });
                if (bot != mPlayers.end()) rp.team = bot->second.team;
            }
        }
        if (rp.activeLoadoutRef.empty()) rp.activeLoadoutRef = defaultLoadout();
        if (!isEligibleParticipant(rp.team) || rp.activeLoadoutRef.empty()) {
            outError = "当前没有可补位的队伍或可用配装";
            return false;
        }
        rp.respawnAtTick = currentTick + kJipDelay;
    }

    if (joiningMatch) {
        if (auto old = mDepartedPlayers.find(uuid); old != mDepartedPlayers.end()) {
            rp.stats = old->second.stats;
            rp.stats.streak = 0;
            rp.rewardKills = old->second.rewardKills;
            rp.rewardHeadshots = old->second.rewardHeadshots;
            mDepartedPlayers.erase(old);
        }
    }
    rp.membershipGeneration = ++mMembershipGeneration;
    RoomManager::getInstance().beforeInventoryReset(player);
    auto& joined = mPlayers.emplace(uuid, std::move(rp)).first->second;
    mLastTick = currentTick;
    closeNativeScreen(player);
    PlayerStateReconciler::clearPlayerInventoryAndEffects(player);
    healAndFeed(player);

    if (joiningMatch) {
        stageRespawnPlayer(player, joined, currentTick);
        if (mConfig.mode == GameModeType::SearchAndDestroy) {
            if (syncLoadoutPreview) syncLoadoutPreview(player);
            mMode->roundIntermissionUntil = std::max(mMode->roundIntermissionUntil, joined.respawnAtTick);
            player.sendMessage(i18n::trfLocale("room.join_in_progress_next_round", i18n::playerLocale(player),
                toDisplayName(joined.team)));
        }
    } else {
        player.setPlayerGameType(GameType::Adventure);
        teleportWithinRoom(player, joined, *mConfig.gatherPoint, currentTick);
        if (joined.activeLoadoutRef.empty()) joined.activeLoadoutRef = defaultLoadout();
        giveWaitingToolbar(player, joined);
        // Both joinValidated and completeBuild use this admission path before sending WaitingHub.
        if (syncLoadoutPreview) syncLoadoutPreview(player);
        if (mState == RoomState::Waiting && humanCount() >= minimumHumans()) {
            enterPreparing(player.getLevel(), currentTick);
        }
    }
    refreshAllHuds(player.getLevel(), currentTick);
    return true;
}

bool Room::removePlayer(
    std::string const& uuid,
    Player* online,
    Level* level,
    bool returnLobby,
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
    if (!online && level && returnLobby) online = onlinePlayer(*level, rp);
    if (online && online->getUuid().asString() != rp.uuid) online = nullptr;

    if (online) {
        TaczGateway::cancelReload(*online);
        SpectateManager::getInstance().leaveSpectate(*online);
        if (returnLobby && !rp.isBot) returnToLobby(*online);
    }
    HologramLibFacade::getInstance().cleanupPlayer(rp.name);
    if (mState == RoomState::InGame && !rp.isBot) {
        mDepartedPlayers.insert_or_assign(uuid, rp);
    }
    mPlayers.erase(it);
    if (isHost(uuid)) {
        mHostUuid.clear();
        mHostName.clear();
        for (auto const& [otherUuid, other] : mPlayers) {
            if (other.isBot || (!mHostUuid.empty() && otherUuid >= mHostUuid)) continue;
            mHostUuid = otherUuid;
            mHostName = other.name;
        }
        if (level && isWaitingState(mState)) {
            if (auto* host = findPlayer(mHostUuid)) {
                if (auto* player = onlinePlayer(*level, *host)) giveWaitingToolbar(*player, *host);
            }
        }
    }
    if (level && mState == RoomState::InGame) {
        // The manager may close a room as soon as the last human leaves; settle before returning.
        checkDepartureOutcome(*level, currentTick);
        if (mState == RoomState::Ending) return true;
    }
    if (level) syncRoster(*level);
    auto const previousState = mState;

    if ((isWaitingState(mState) || mState == RoomState::Countdown)
        && humanCount() < minimumHumans()) {
        mState = RoomState::Waiting;
        mStateEnteredTick = currentTick;
        mWaitTimeoutRemainingTicks = 0;
        mCountdownRemainingTicks = 0;
        mLastAnnouncedCountdownSec = -1;
        if (level) refreshAllHuds(*level, currentTick);
    } else if (mState == RoomState::Countdown && !hasRequiredTeams() && !intendedBots()) {
        mState = RoomState::Preparing;
        mStateEnteredTick = currentTick; // resume the existing timeout budget
        mCountdownRemainingTicks = 0;
        mLastAnnouncedCountdownSec = -1;
        if (level) refreshAllHuds(*level, currentTick);
    }
    if (level && previousState != mState) syncRoomSnapshots(*level, true);
    // Membership is removed even if recovery must complete at the next login.
    return true;
}

void Room::giveWaitingToolbar(Player& player, RoomPlayer const& rp) const {
    equipWaitingHotbar(player, isHost(rp.uuid), rp.ready);
}

void Room::equipRespawnSwitchToolbar(Player& player) const {
    equipRespawnWaitingHotbar(player, isHost(player.getUuid().asString()));
}

void Room::stageRespawnPlayer(Player& player, RoomPlayer& rp, uint64_t currentTick) {
    SpectateManager::getInstance().leaveSpectate(player);
    setRespawnPhysics(player, true);
    if (mConfig.gatherPoint) teleportWithinRoom(player, rp, *mConfig.gatherPoint, currentTick);
    equipRespawnSwitchToolbar(player);
    if (canRespawnControl(&rp)) updateRespawnHud(player, rp, respawnCooldownSeconds(rp.respawnAtTick, currentTick), true);
}

void Room::updateRespawnHud(Player& player, RoomPlayer& rp, int cooldownSec, bool showScreen) {
    rp.lastRespawnCooldownSec = cooldownSec;
    auto& gateway = net::ServerNetGateway::getInstance();
    auto const snapshot = waitingSnapshot(rp.uuid);
    (void)gateway.sendRoomState(player, net::RoomSyncKind::WaitingSnapshot, snapshot);
    if (showScreen) {
        if (syncLoadoutPreview) syncLoadoutPreview(player);
        (void)gateway.sendOpenScreen(player, net::ScreenKind::WaitingHub, snapshot);
    }
    auto const locale = i18n::playerLocale(player);
    sendActionBar(player, cooldownSec > 0 ? i18n::trfLocale("room.respawn.cooldown", locale, cooldownSec)
                                        : i18n::tr("room.respawn.ready", locale));
}

bool Room::requestManualRespawn(Player& player, uint64_t currentTick, std::string& outError) {
    mLastTick = currentTick;
    outError.clear();
    auto* rp = findPlayer(player.getUuid().asString());
    auto const locale = i18n::playerLocale(player);
    if (!canRespawnControl(rp)) {
        outError = i18n::tr("room.respawn.unavailable", locale);
        return false;
    }
    if (currentTick < rp->respawnAtTick) {
        outError = i18n::trfLocale("room.respawn.cooldown", locale, respawnCooldownSeconds(rp->respawnAtTick, currentTick));
        return false;
    }
    auto& level = player.getLevel();
    spawnPlayerIntoMatch(level, player, *rp, currentTick);
    if (!rp->alive) {
        // A removed loadout or unavailable spawn must not strand the player without a retry UI.
        stageRespawnPlayer(player, *rp, currentTick);
        outError = i18n::tr("room.respawn.failed", locale);
        return false;
    }
    sendActionBar(player, {});
    syncRoster(level);
    syncRoomSnapshots(level);
    refreshAllHuds(level, currentTick);
    return true;
}

bool Room::selectTeam(Player& player, TeamId team, uint64_t currentTick, std::string& outError) {
    outError.clear();
    auto* rp = findPlayer(player.getUuid().asString());
    if (!rp || !isWaitingState(mState)) {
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
    if (!rp) {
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
        refreshAllHuds(player.getLevel(), mLastHudRefreshTick);
    }
    savePreferredLoadout(mDb, *rp, loadoutRef);
    return true;
}

bool Room::toggleReady(Player& player, uint64_t currentTick, std::string& outError) {
    outError.clear();
    auto* rp = findPlayer(player.getUuid().asString());
    bool const cancelCountdown = mState == RoomState::Countdown && !mCountdownTriggeredByTimeout && rp && rp->ready;
    if (!rp || (!isWaitingState(mState) && !cancelCountdown)) {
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
        broadcastMessage(level, "§e[基岩行动] 有玩家取消准备，已返回准备阶段。");
        syncRoomSnapshots(level, true);
    }
    giveWaitingToolbar(player, *rp);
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
    if (humanCount() < minimumHumans() || (!hasRequiredTeams() && !intendedBots())) return false;
    if (!intendedBots() && isTeamMode(mConfig.mode) && mConfig.rules.enforceTeamBalance
        && std::abs(countTeam(TeamId::Red) - countTeam(TeamId::Blue)) > 1) return false;
    return std::all_of(mPlayers.begin(), mPlayers.end(), [this](auto const& entry) {
        auto const& rp = entry.second;
        return isEligibleParticipant(rp.team) && !rp.activeLoadoutRef.empty() && rp.ready;
    });
}

bool Room::autoAssignUnreadyPlayers() {
    auto const fallback = defaultLoadout();
    if (fallback.empty()) return false;
    std::vector<RoomPlayer*> ordered;
    ordered.reserve(mPlayers.size());
    for (auto& [uuid, rp] : mPlayers) ordered.push_back(&rp);
    std::sort(ordered.begin(), ordered.end(), [](RoomPlayer const* a, RoomPlayer const* b) {
        if (a->ready != b->ready) return !a->ready;
        return a->uuid < b->uuid;
    });

    for (auto* rp : ordered) {
        if (!isEligibleParticipant(rp->team)) {
            rp->team = isTeamMode(mConfig.mode) ? pickBalancedTeam() : TeamId::None;
            rp->forcedByTimeout = true;
        }
        if (!usableLoadout(rp->uuid, rp->activeLoadoutRef)) {
            rp->activeLoadoutRef = fallback;
            rp->forcedByTimeout = true;
        }
    }

    if (!isTeamMode(mConfig.mode) || intendedBots()) return true;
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

void Room::enterPreparing(Level& level, uint64_t currentTick) {
    mState = RoomState::Preparing;
    mStateEnteredTick = currentTick;
    mWaitTimeoutRemainingTicks = toTicks(mConfig.waitTimeoutSec);
    mLastAnnouncedCountdownSec = -1;
    syncRoomSnapshots(level, true);
}

void Room::enterCountdown(Level& level, uint64_t currentTick, bool triggeredByTimeout) {
    if (mState != RoomState::Preparing || humanCount() < minimumHumans()) return;
    if (defaultLoadout().empty()) {
        if (mLastAnnouncedCountdownSec != -2) {
            broadcastMessage(level, "§c[基岩行动] 没有可用的默认预设套装，无法开局。请联系管理员。");
            logger().warn("房间 {} 无法开局：没有可用的默认预设套装", mConfig.id);
            mLastAnnouncedCountdownSec = -2;
        }
        return;
    }
    if (triggeredByTimeout && !autoAssignUnreadyPlayers()) return;
    for (auto const& [uuid, rp] : mPlayers) {
        if (!onlinePlayer(level, rp) || !isEligibleParticipant(rp.team) || !usableLoadout(uuid, rp.activeLoadoutRef)) return;
    }
    if (!hasRequiredTeams() && !intendedBots()) return;

    mWaitTimeoutRemainingTicks = remaining(mWaitTimeoutRemainingTicks, currentTick, mStateEnteredTick);
    mState = RoomState::Countdown;
    mStateEnteredTick = currentTick;
    mCountdownRemainingTicks = toTicks(mConfig.countdownSec);
    mCountdownTriggeredByTimeout = triggeredByTimeout;
    mLastAnnouncedCountdownSec = -1;
    if (triggeredByTimeout) broadcastMessage(level, isTeamMode(mConfig.mode)
        ? "§e[基岩行动] 已自动分配缺少的队伍和配装，进入开局倒计时。"
        : "§e[基岩行动] 已自动补齐配装，进入开局倒计时。");
    syncRoomSnapshots(level, true);
    refreshAllHuds(level, currentTick);
}

bool Room::forceStart(Level& level, uint64_t currentTick, std::string& outError) {
    outError.clear();
    if (!isWaitingState(mState) || !mConfig.enabled || std::holds_alternative<std::monostate>(mMode->rules)) {
        outError = "当前房间状态无法强制开始";
        return false;
    }
    if (humanCount() == 0 || humanCount() + intendedBots() < 2) {
        outError = i18n::tr("room.start.minimum_participants");
        return false;
    }
    if (defaultLoadout().empty()) {
        outError = "没有可用的默认预设套装，无法开局";
        return false;
    }
    if (mState == RoomState::Waiting) enterPreparing(level, currentTick);
    enterCountdown(level, currentTick, true);
    if (mState != RoomState::Countdown) {
        outError = isTeamMode(mConfig.mode) ? "无法完成队伍或装备分配，请确认所有玩家在线"
                                             : "无法完成装备分配，请确认所有玩家在线";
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
    if (!reason.empty()) broadcastMessage(level, "§e[基岩行动] " + reason);
    shutdownReturnAll(&level);
    return true;
}

void Room::beginMatch(Level& level, uint64_t currentTick) {
    if (mState != RoomState::Countdown) return;
    if (humanCount() < minimumHumans()) {
        mState = RoomState::Waiting;
        mStateEnteredTick = currentTick;
        mWaitTimeoutRemainingTicks = 0;
        syncRoomSnapshots(level, true);
        return;
    }
    if (!hasRequiredTeams() && !intendedBots()) {
        mState = RoomState::Preparing;
        mStateEnteredTick = currentTick;
        syncRoomSnapshots(level, true);
        return;
    }
    if (defaultLoadout().empty()) {
        mState = RoomState::Preparing;
        mStateEnteredTick = currentTick;
        mLastAnnouncedCountdownSec = -1;
        enterCountdown(level, currentTick, mCountdownTriggeredByTimeout);
        if (mState == RoomState::Preparing) syncRoomSnapshots(level, true);
        return;
    }

    // Resolve participants before spawning bots or clearing waiting-room state.
    for (auto const& [uuid, member] : mPlayers) {
        if (!onlinePlayer(level, member)) return;
    }
    spawnConfiguredBots(level, currentTick);
    if (playerCount() < 2 || !hasRequiredTeams()) {
        despawnBots();
        enterPreparing(level, currentTick);
        mCountdownRemainingTicks = 0;
        mCountdownTriggeredByTimeout = false;
        for (auto& [uuid, member] : mPlayers) {
            member.ready = false;
            if (auto* player = onlinePlayer(level, member)) {
                giveWaitingToolbar(*player, member);
                player->sendMessage(i18n::tr("room.start.bot_failed", i18n::playerLocale(*player)));
            }
        }
        syncRoster(level);
        refreshAllHuds(level, currentTick);
        return;
    }

    // Save and strip any temporary workshop inventory before legitimate match equipment is issued.
    // New bots already have clean match state.
    for (auto& [uuid, rp] : mPlayers) {
        if (rp.isBot) continue;
        auto* player = onlinePlayer(level, rp);
        if (!player) return;
        RoomManager::getInstance().beforeInventoryReset(*player);
        closeNativeScreen(*player);
        rp.alive = false;
        rp.stats = {};
        rp.recentDamagers.clear();
        rp.pendingRespawnLoadout.clear();
        rp.respawnAtTick = 0;
    }
    mMatchStartTick = currentTick;
    mLastPeriodicCheckTick = currentTick;
    mEmptyTeamSinceTick.reset();
    mDepartedPlayers.clear();
    mMatchStartRealPlayers = humanCount();
    auto const hasHumanOn = [&](TeamId team) {
        return std::ranges::any_of(mPlayers, [team](auto const& entry) {
            return !entry.second.isBot && entry.second.team == team;
        });
    };
    mMatchStartedWithHumansOnBothTeams = isTeamMode(mConfig.mode)
        && hasHumanOn(TeamId::Red) && hasHumanOn(TeamId::Blue);
    mRankedMatch = !mHostConfig.isPrivate && mMatchStartRealPlayers >= 2;
    mMatchId = mConfig.id;
    if (!mRankedMatch) broadcastMessage(level, i18n::tr("room.stats_isolated"));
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
        broadcastMessage(level, "§c[基岩行动] 战场出生点或配装不可用，本次开局已取消。");
        shutdownReturnAll(&level);
        return;
    }

    mState = RoomState::InGame;
    mStateEnteredTick = currentTick;
    syncRoster(level);
    syncRoomSnapshots(level, true);
    refreshAllHuds(level, currentTick);
}

void Room::spawnPlayerIntoMatch(Level& level, Player& player, RoomPlayer& rp, uint64_t currentTick, bool newRound) {
    if (!isEligibleParticipant(rp.team)) return;
    auto const liveEnemies = collectAliveEnemies(level, rp);
    std::vector<Location> enemies;
    enemies.reserve(liveEnemies.size());
    for (auto const* enemy : liveEnemies) enemies.push_back(playerLocation(*enemy));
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

    auto ref = rp.pendingRespawnLoadout.empty() ? rp.activeLoadoutRef : rp.pendingRespawnLoadout;
    if (!rp.isBot) {
        SpectateManager::getInstance().leaveSpectate(player);
        RoomManager::getInstance().beforeInventoryReset(player);
        PlayerStateReconciler::clearPlayerInventoryAndEffects(player);
        TaczGateway::cancelReload(player);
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
                PlayerStateReconciler::clearPlayerInventoryAndEffects(player);
                return;
            }
            ref = std::move(fallback);
        }
        rp.activeLoadoutRef = std::move(ref);
    }
    rp.pendingRespawnLoadout.clear();
    rp.recentDamagers.clear();
    rp.lastDamagedTick = currentTick;
    rp.lastActiveTick = currentTick;
    rp.outOfBoundsSinceTick = 0;
    healAndFeed(player);
    setRespawnPhysics(player, false);
    teleportWithinRoom(player, rp, *spawn, currentTick);
    // The client can lose visibility/HUD state during a dimension switch. Delayed
    // HUD sync restores visibility again after the client loads the new dimension.
    HologramLibFacade::getInstance().restorePlayerVisibility(player.getRealName());
    rp.respawnAtTick = 0;
    rp.lastRespawnCooldownSec = -1;
    rp.spawnProtectUntilTick = currentTick + toTicks(mConfig.rules.spawnProtectionSec);
    rp.spawnedAtTick = currentTick;
    rp.alive = true;
    if (rp.isBot) (void)BotManager::getInstance().setBotCombatEnabled(rp.uuid, true);
    else {
        equipInGameUtilitySlots(player, isHost(rp.uuid));
        closeNativeScreen(player);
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
    TaczAdapter::AmmoReward const* ammoReward, std::string_view weaponId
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

    mLastTick = currentTick;
    dead->alive = false;
    dead->respawnAtTick = search ? 0 : currentTick + std::max<uint64_t>(1, toTicks(mConfig.rules.respawnDelaySec));
    dead->spawnProtectUntilTick = 0;
    dead->outOfBoundsSinceTick = 0;
    if (attacker && !attacker->isBot && !dead->isBot && areOpponents(*attacker, *dead)) {
        ++attacker->rewardKills;
        if (headshot) ++attacker->rewardHeadshots;
    }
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
    TaczGateway::cancelReload(victim);
    healAndFeed(victim);
    holo.playHurtEffect(static_cast<int64_t>(victim.getRuntimeID().rawID));
    if (dead->isBot) {
        (void)BotManager::getInstance().setBotCombatEnabled(dead->uuid, false);
        if (mConfig.gatherPoint) teleportWithinRoom(victim, *dead, *mConfig.gatherPoint, currentTick);
    } else {
        closeNativeScreen(victim);
        PlayerStateReconciler::clearPlayerInventoryAndEffects(victim);
        if (search) {
            if (mConfig.gatherPoint) {
                teleportWithinRoom(victim, *dead, *mConfig.gatherPoint, currentTick);
                (void)SpectateManager::getInstance().enterSpectate(victim, mConfig.id, *mConfig.gatherPoint,
                    *mConfig.gatherPoint, liveCombatants(level), mConfig.bounds);
            }
            equipRespawnSwitchToolbar(victim);
        } else {
            stageRespawnPlayer(victim, *dead, currentTick);
        }
    }
    syncRoster(level);
    net::KillFeedEventPacket packet;
    packet.victimName = dead->name;
    packet.victimTeam = static_cast<uint8_t>(dead->team);
    packet.victimIsBot = dead->isBot;
    packet.weaponGunId = weaponId;
    packet.weaponDisplayName = weaponName;
    packet.isHeadshot = headshot;
    packet.timestampMs = static_cast<uint32_t>(currentTick * 50);
    if (attacker) {
        packet.killerName = attacker->name;
        packet.killerTeam = static_cast<uint8_t>(attacker->team);
        packet.killerIsBot = attacker->isBot;
        if (killer && ammoReward && mConfig.rules.bonusMagOnKill && areOpponents(*attacker, *dead)) {
            TaczAdapter::giveBonusMagOnKill(*killer, *ammoReward);
        }
    }
    level.forEachPlayer(std::function<bool(Player&)>{[&](Player& player) {
        auto const uuid = player.getUuid().asString();
        if (hasOccupant(uuid) && !BotManager::getInstance().isBotUuid(uuid)) {
            (void)net::ServerNetGateway::getInstance().sendKillFeed(player, packet);
        }
        return true;
    }});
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

void Room::checkDepartureOutcome(Level& level, uint64_t currentTick) {
    int red = 0, blue = 0, redReal = 0, blueReal = 0, realCount = 0, total = 0;
    std::string const* remainingHuman = nullptr;
    for (auto const& [uuid, member] : mPlayers) {
        // Dead players, including staged JIP and intermission players, are still competitors.
        if (!isEligibleParticipant(member.team) || !onlinePlayer(level, member)) continue;
        ++total;
        if (member.team == TeamId::Red) ++red;
        if (member.team == TeamId::Blue) ++blue;
        if (member.isBot) continue;
        ++realCount;
        if (member.team == TeamId::Red) ++redReal;
        if (member.team == TeamId::Blue) ++blueReal;
        remainingHuman = &uuid;
    }

    bool const teamMode = isTeamMode(mConfig.mode);
    if (realCount == 0) {
        beginEnding(level, {TeamId::None, teamMode ? "双方均无在线玩家" : "无在线玩家", {}, false}, currentTick,
                    teamMode ? "combat.match.no_online_teams" : "combat.match.no_online_players");
        return;
    }

    TeamId emptyTeam = TeamId::None;
    if (teamMode) {
        if (red == 0 || (mMatchStartedWithHumansOnBothTeams && redReal == 0)) emptyTeam = TeamId::Red;
        else if (blue == 0 || (mMatchStartedWithHumansOnBothTeams && blueReal == 0)) emptyTeam = TeamId::Blue;
    }
    bool const lostCompetition = teamMode ? emptyTeam != TeamId::None
        : total <= 1 || (mMatchStartRealPlayers >= 2 && realCount == 1);
    if (!lostCompetition) {
        mEmptyTeamSinceTick.reset();
        return;
    }
    if (!mEmptyTeamSinceTick) mEmptyTeamSinceTick = currentTick;
    if (elapsed(currentTick, *mEmptyTeamSinceTick) < toTicks(mConfig.rules.emptyTeamForfeitSec)) return;

    if (!teamMode) {
        beginEnding(level, {TeamId::None, "其余玩家均已掉线/退出", *remainingHuman}, currentTick,
                    "combat.match.other_players_left");
    } else if (emptyTeam == TeamId::Red) {
        beginEnding(level, {TeamId::Blue, "红队全员掉线/退出"}, currentTick, "combat.match.red_team_left");
    } else {
        beginEnding(level, {TeamId::Red, "蓝队全员掉线/退出"}, currentTick, "combat.match.blue_team_left");
    }
}

void Room::tickMode(Level& level, uint64_t currentTick) {
    if (mState != RoomState::InGame) return;

    if (auto const* tdm = std::get_if<TeamDeathmatchMode>(&mMode->rules)) {
        // Room handles roster forfeits for every mode; ask the legacy TDM helper only about score/time.
        if (auto outcome = tdm->checkWinCondition(mConfig, ticksToSeconds(elapsed(currentTick, mMatchStartTick)),
                                                  1, 1, 0)) {
            bool const reachedTarget = mConfig.rules.targetScore > 0
                && std::max(getRedScore(), getBlueScore()) >= mConfig.rules.targetScore;
            auto const reason = reachedTarget ? ModeEndReason::TargetScore : ModeEndReason::TimeExpired;
            outcome->reason = reasonText(reason);
            beginEnding(level, *outcome, currentTick, endingReasonKey(reason));
        }
        return;
    }

    if (auto* dom = std::get_if<DominationRules>(&mMode->rules)) {
        dom->tick(currentTick, objectiveRoster(level, mPlayers, mConfig.bounds, currentTick));
        if (auto const& outcome = dom->outcome()) {
            beginEnding(level, matchOutcome(*outcome), currentTick, endingReasonKey(outcome->reason));
            return;
        }
    } else if (auto* ffa = std::get_if<FreeForAllRules>(&mMode->rules)) {
        ffa->tick(currentTick);
        if (auto const& outcome = ffa->outcome()) {
            beginEnding(level, matchOutcome(*outcome), currentTick, endingReasonKey(outcome->reason));
            return;
        }
    } else if (auto* search = std::get_if<SearchAndDestroyRules>(&mMode->rules)) {
        auto const previous = search->round().phase;
        auto const participants = objectiveRoster(level, mPlayers, mConfig.bounds, currentTick);
        search->tick(currentTick, participants);
        auto const& round = search->round();
        if (auto const& outcome = search->outcome()) {
            beginEnding(level, matchOutcome(*outcome), currentTick, endingReasonKey(outcome->reason));
            return;
        }
        if (previous != round.phase && round.phase == SearchRoundPhase::BombPlanted) {
            broadcastMessage(level, "§6[基岩行动] 炸弹已安装：" + std::string(toKey(*round.plantedSite)));
        } else if (previous != SearchRoundPhase::RoundEnded && round.phase == SearchRoundPhase::RoundEnded) {
            mMode->roundCombatEpoch = 0;
            mMode->roundIntermissionUntil = currentTick + kRoundIntermission;
            broadcastMessage(level, "§6[基岩行动] 回合结束 · " + std::string(reasonText(round.reason))
                + " · " + (round.winner == TeamId::None ? "平局" : std::string(toDisplayName(round.winner)) + "获胜"));
            for (auto& [uuid, member] : mPlayers) {
                member.alive = false;
                member.spawnProtectUntilTick = 0;
                member.recentDamagers.clear();
                if (auto* player = onlinePlayer(level, member)) {
                    if (member.isBot) {
                        (void)BotManager::getInstance().setBotCombatEnabled(uuid, false);
                        if (mConfig.gatherPoint) teleportWithinRoom(*player, member, *mConfig.gatherPoint, currentTick);
                        continue;
                    }
                    closeNativeScreen(*player);
                    PlayerStateReconciler::clearPlayerInventoryAndEffects(*player);
                    if (mConfig.gatherPoint) teleportWithinRoom(*player, member, *mConfig.gatherPoint, currentTick);
                    equipRespawnSwitchToolbar(*player);
                }
            }
            if (restoreSearchRound) {
                mRoundRestorePending = true;
                restoreSearchRound([this](bool ok) {
                    mRoundRestorePending = false;
                    mRoundRestoreFailed = !ok;
                });
            }
            syncRoster(level);
            refreshAllHuds(level, currentTick);
        }
        if (mRoundRestoreFailed) {
            beginEnding(level, {TeamId::None, i18n::tr("cmd.error.failed"), {}, false}, currentTick);
            return;
        }
        if (round.phase == SearchRoundPhase::RoundEnded && !mEmptyTeamSinceTick && !mRoundRestorePending
            && currentTick >= mMode->roundIntermissionUntil
            && search->beginNextRound(currentTick, participants)) {
            if (!spawnSearchRound(level, currentTick)) {
                beginEnding(level, {TeamId::None, "战场出生点或配装不可用，已终止爆破对局", {}, false}, currentTick);
            } else {
                syncRoster(level);
                refreshAllHuds(level, currentTick);
            }
            return;
        }
    }
}

std::string Room::endingTitle(std::string_view locale) const {
    if (mLastAborted) return i18n::tr("combat.match.terminated", locale);
    if (!mLastWinnerName.empty()) {
        return i18n::trfLocale("combat.match.player_victory", locale, mLastWinnerName);
    }
    if (mLastWinner == TeamId::Red) return i18n::tr("combat.match.red_victory", locale);
    if (mLastWinner == TeamId::Blue) return i18n::tr("combat.match.blue_victory", locale);
    return i18n::tr("combat.match.draw", locale);
}

std::string Room::endingReason(std::string_view locale) const {
    if (mLastEndingReasonKey.empty()) return mLastEndingReason;
    auto text = i18n::tr(mLastEndingReasonKey, locale);
    return text == mLastEndingReasonKey ? mLastEndingReason : text;
}

void Room::beginEnding(Level& level, MatchOutcome const& outcome, uint64_t currentTick, std::string_view reasonKey) {
    if (mState != RoomState::InGame) return;
    mState = RoomState::Ending;
    mStateEnteredTick = currentTick;
    mEndingRemainingTicks = toTicks(mConfig.rules.endingDurationSec);
    mLastWinner = outcome.winner;
    mLastAborted = !outcome.completed;
    mLastEndingReason = outcome.reason;
    mLastEndingReasonKey = reasonKey;
    mMatchStartRealPlayers = 0;
    mMatchStartedWithHumansOnBothTeams = false;
    mEmptyTeamSinceTick.reset();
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

    if (mDb && isRanked() && outcome.completed) {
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

    SpectateManager::getInstance().cleanupRoom(level, mConfig.id);
    despawnBots();
    auto& holo = HologramLibFacade::getInstance();
    auto persistStats = [&](std::string const& uuid, RoomPlayer const& member) {
        if (member.isBot || member.name.empty()) return;
        bool const won = !outcome.winnerUuid.empty() ? uuid == outcome.winnerUuid
            : mLastWinner != TeamId::None && member.team == mLastWinner;
        auto const eligible = outcome.completed && isRanked();
        if (!economy::EconomyService::getInstance().settleMatchRewards({uuid, mMatchId, eligible, won,
                                                                       member.rewardKills, member.rewardHeadshots})) {
            logger().warn("房间 {} 结算玩家 {} 奖励失败", mConfig.id, member.name);
        }
        if (mDb && eligible && !mDb->recordMatchPlayerStats(uuid, member.name, won, member.stats)) {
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
            RoomManager::getInstance().beforeInventoryReset(*player);
            closeNativeScreen(*player);
            sendActionBar(*player, {});
            PlayerStateReconciler::clearPlayerInventoryAndEffects(*player);
            holo.restorePlayerVisibility(player->getRealName());
            equipInGameUtilitySlots(*player, isHost(uuid));
        }
    }
    std::string_view const titleColor = mLastWinner == TeamId::Red ? "§c" : mLastWinner == TeamId::Blue ? "§9" : "§e";
    level.forEachPlayer(std::function<bool(Player&)>{[&](Player& player) {
        if (!hasOccupant(player.getUuid().asString())) return true;
        auto const locale = i18n::playerLocale(player);
        player.sendMessage(fmt::format("§6[基岩行动] {}{} §7· §f{}", titleColor, endingTitle(locale),
                                      i18n::trfLocale("combat.match.reason", locale, endingReason(locale))));
        if (!mLastMvpName.empty()) {
            player.sendMessage("§6[基岩行动] §f" + i18n::trfLocale("combat.match.mvp", locale, mLastMvpName));
        }
        return true;
    }});
    syncRoomSnapshots(level, true);
    refreshAllHuds(level, currentTick);
}

void Room::finishEndingAndReset(Level& level) { shutdownReturnAll(&level); }

void Room::shutdownReturnAll(Level* level) {
    // Ending prevents per-removal transitions and repeated HUD broadcasts during bulk cleanup.
    mState = RoomState::Ending;
    if (level) {
        auto const spectators = mSpectators;
        for (auto const& [uuid, name] : spectators) {
            if (auto nativeUuid = mce::UUID::tryFromString(uuid)) {
                if (auto* player = level->getPlayer(*nativeUuid)) removeSpectator(*player, true);
            }
        }
        SpectateManager::getInstance().cleanupRoom(*level, mConfig.id);
    }
    mSpectators.clear();
    despawnBots();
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
    mMatchStartRealPlayers = 0;
    mMatchStartedWithHumansOnBothTeams = false;
    mEndingRemainingTicks = 0;
    mEmptyTeamSinceTick.reset();
    mLastHudRefreshTick = 0;
    mLastPeriodicCheckTick = 0;
    mLastAnnouncedCountdownSec = -1;
    mCountdownTriggeredByTimeout = false;
    mLastWinner = TeamId::None;
    mLastAborted = false;
    mLastWinnerName.clear();
    mLastEndingReason.clear();
    mLastEndingReasonKey.clear();
    mLastMvpName.clear();
}

void Room::tick(Level& level, uint64_t currentTick) {
    mLastTick = currentTick;
    switch (mState) {
    case RoomState::Waiting:
        if (humanCount() >= minimumHumans()) enterPreparing(level, currentTick);
        break;
    case RoomState::Preparing: {
        if (humanCount() < minimumHumans()) {
            mState = RoomState::Waiting;
            mStateEnteredTick = currentTick;
            mWaitTimeoutRemainingTicks = 0;
            mLastAnnouncedCountdownSec = -1;
            syncRoomSnapshots(level, true);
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
        }
        break;
    }
    case RoomState::InGame: {
        // Check roster loss even during SND intermission, before mode objectives or round restart.
        checkDepartureOutcome(level, currentTick);
        if (mState != RoomState::InGame) break;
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
                if (rp.isBot && !search && rp.respawnAtTick && currentTick >= rp.respawnAtTick) {
                    spawnPlayerIntoMatch(level, *player, rp, currentTick);
                    if (!rp.alive) departures.emplace_back(uuid, player);
                    continue;
                }
                if (canRespawnControl(&rp)) {
                    int const seconds = respawnCooldownSeconds(rp.respawnAtTick, currentTick);
                    if (seconds != rp.lastRespawnCooldownSec) updateRespawnHud(*player, rp, seconds, false);
                }
                if (periodic && mConfig.gatherPoint && !SpectateManager::getInstance().isSpectating(uuid)) {
                    // Keep respawning players near the staging spot without disabling item use.
                    auto const loc = playerLocation(*player);
                    if (loc.dimension != mConfig.gatherPoint->dimension
                        || (mConfig.bounds.enabled && !mConfig.bounds.contains(loc))
                        || loc.distanceTo(*mConfig.gatherPoint) > 5.0f) {
                        teleportWithinRoom(*player, rp, *mConfig.gatherPoint, currentTick);
                    }
                }
                continue;
            }
            if (!periodic) continue;

            auto const movement = player->getVelocity();
            if (movement.x * movement.x + movement.z * movement.z > 0.0025f) rp.lastActiveTick = currentTick;
            if (!rp.isBot && mConfig.rules.afkKickSec > 0 && elapsed(currentTick, rp.lastActiveTick) >= toTicks(mConfig.rules.afkKickSec)) {
                player->sendMessage("§e[基岩行动] 长时间未操作，已退出对局。");
                departures.emplace_back(uuid, player);
                continue;
            }

            if (mConfig.bounds.enabled && !mConfig.bounds.contains(playerLocation(*player))) {
                if (rp.outOfBoundsSinceTick == 0) rp.outOfBoundsSinceTick = currentTick;
                auto const left = remaining(toTicks(mConfig.bounds.outOfBoundsGraceSec), currentTick, rp.outOfBoundsSinceTick);
                if (left == 0) {
                    handlePlayerLethalHit(level, *player, nullptr, false, {}, currentTick);
                    if (mState != RoomState::InGame) break;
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
        if (mState == RoomState::InGame && !departures.empty()) {
            // Apply this tick's queued departures together so a player also being removed cannot win a forfeit.
            for (auto const& [uuid, player] : departures) {
                std::string error;
                removePlayer(uuid, player, nullptr, true, currentTick, error);
            }
            checkDepartureOutcome(level, currentTick);
            if (mState == RoomState::InGame) syncRoster(level);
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

    if (elapsed(currentTick, mLastHudRefreshTick) >= kHudInterval) {
        syncRoster(level);
        refreshAllHuds(level, currentTick);
    }
}

void Room::refreshAllHuds(Level& level, uint64_t currentTick) {
    mLastHudRefreshTick = currentTick;
    for (auto& [uuid, rp] : mPlayers) {
        if (rp.isBot) continue;
        auto* player = onlinePlayer(level, rp);
        if (!player) continue;
        if (rp.pendingHudSync) {
            if (currentTick < rp.hudSyncAtTick) continue;
            rp.pendingHudSync = false;
        }
        refreshPlayerHud(*player, rp, currentTick);
    }
    for (auto const& [uuid, name] : mSpectators) {
        if (auto nativeUuid = mce::UUID::tryFromString(uuid)) {
            if (auto* player = level.getPlayer(*nativeUuid)) {
                RoomPlayer viewer;
                viewer.uuid = uuid;
                viewer.team = TeamId::Spectator;
                refreshPlayerHud(*player, viewer, currentTick);
            }
        }
    }
}

void Room::refreshPlayerHud(Player& player, RoomPlayer const& rp, uint64_t currentTick) {
    if (rp.pendingHudSync || rp.isBot) return;
    auto& gateway = net::ServerNetGateway::getInstance();
    using net::HudPhase;
    auto const* search = std::get_if<SearchAndDestroyRules>(&mMode->rules);
    bool const isSpectating = SpectateManager::getInstance().isSpectating(rp.uuid);
    HudPhase phase = HudPhase::Waiting;
    if (mState == RoomState::Countdown) phase = HudPhase::Countdown;
    else if (mState == RoomState::Ending) phase = HudPhase::MatchEnd;
    else if (mState == RoomState::InGame) {
        if (search && search->round().phase == SearchRoundPhase::RoundEnded) phase = HudPhase::RoundEnd;
        else phase = isSpectating ? HudPhase::Spectating : HudPhase::InGame;
    }
    net::HudMatchStatePacket hud;
    hud.phase = static_cast<uint8_t>(phase);
    hud.mode = static_cast<uint8_t>(mConfig.mode);
    hud.roomCode = mHostConfig.roomCode;
    hud.redScore = getRedScore();
    hud.blueScore = getBlueScore();
    hud.targetScore = mConfig.rules.targetScore;
    hud.timeRemainingSec = getRemainingTimerSec(currentTick);
    hud.playerTeam = static_cast<uint8_t>(rp.team);
    hud.isSpectator = isSpectating;
    nlohmann::json data = nlohmann::json::object();
    auto const progress = [](uint64_t value, uint64_t total) {
        return total ? std::clamp(static_cast<double>(value) / static_cast<double>(total), 0.0, 1.0) : 0.0;
    };
    if (search) {
        auto const& round = search->round();
        data = {{"roundNumber", round.number}, {"bombPlanted", round.plantedSite.has_value()}};
        auto const locale = i18n::playerLocale(player);
        if (round.plantedSite) {
            auto const* site = *round.plantedSite == PointRole::BombSiteA ? "A" : "B";
            data["bombSite"] = site;
            data["label"] = i18n::trfLocale("hud.snd.bomb_timer", locale, site, hud.timeRemainingSec);
        }
        if (round.interaction && (round.interaction->team == rp.team || rp.team == TeamId::Spectator)) {
            auto const& op = *round.interaction;
            auto const ratio = progress(op.progressTicks, op.requiredTicks);
            data["progress"] = ratio;
            data["label"] = i18n::trfLocale(op.kind == BombInteractionKind::Plant ? "hud.snd.plant_progress"
                : "hud.snd.defuse_progress", locale, static_cast<int>(ratio * 100));
        }
    } else if (auto const* dom = std::get_if<DominationRules>(&mMode->rules)) {
        data["zones"] = nlohmann::json::array();
        constexpr char const* names[]{"A", "B", "C"};
        for (size_t i = 0; i < dom->objectives().size(); ++i) {
            auto const& objective = dom->objectives()[i];
            if (!objective.enabled) continue;
            auto const faction = objective.capturingTeam == TeamId::None ? objective.owner : objective.capturingTeam;
            auto const ratio = objective.capturingTeam == TeamId::None && objective.owner != TeamId::None
                ? 1.0 : progress(objective.progressTicks, objective.requiredTicks);
            data["zones"].push_back({{"id", names[i]}, {"team", faction == TeamId::None ? "neutral" : toString(faction)},
                {"progress", ratio}, {"contested", objective.contested}});
        }
    } else if (auto const* ffa = std::get_if<FreeForAllRules>(&mMode->rules)) {
        int const score = ffa->score(rp.uuid);
        int const rank = rp.team == TeamId::Spectator ? 0 : 1 + static_cast<int>(std::ranges::count_if(mPlayers,
            [&](auto const& member) { return ffa->score(member.first) > score; }));
        data = {{"selfScore", score}, {"leaderScore", ffa->leaderScore()}, {"rank", rank}, {"total", mPlayers.size()}};
    }
    if (phase == HudPhase::MatchEnd) {
        auto const locale = i18n::playerLocale(player);
        data["winnerName"] = mLastWinnerName;
        data["mvpName"] = mLastMvpName;
        data["winnerTeam"] = toString(mLastWinner);
        data["endingTitle"] = endingTitle(locale);
        data["endingReason"] = endingReason(locale);
    }
    hud.objectiveJson = data.dump();
    (void)gateway.sendHudMatchState(player, hud);

    net::ScoreboardSnapshotPacket board;
    board.roomName = mConfig.displayName;
    board.roomCode = hud.roomCode;
    board.mode = hud.mode;
    board.redScore = hud.redScore;
    board.blueScore = hud.blueScore;
    board.isRanked = isRanked();
    std::vector<net::ScoreboardRowDto> rows;
    for (auto const& [uuid, member] : mPlayers) {
        rows.push_back({member.name, static_cast<uint8_t>(member.team), member.stats.kills, member.stats.deaths,
            member.stats.assists, member.stats.headshots, member.stats.kills,
            member.isBot ? 0 : gateway.getPlayerPingMs(uuid), member.isBot, member.alive, isHost(uuid), uuid == rp.uuid});
    }
    std::sort(rows.begin(), rows.end(), [](auto const& a, auto const& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.name < b.name;
    });
    board.rowsJson = nlohmann::json(rows).dump();
    (void)gateway.sendScoreboard(player, board);
    if (isWaitingState(mState) || mState == RoomState::Countdown) {
        (void)gateway.sendRoomState(player, net::RoomSyncKind::WaitingSnapshot, waitingSnapshot(rp.uuid));
    }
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

void Room::broadcastMessage(Level& level, std::string const& message) const {
    for (auto const& [uuid, rp] : mPlayers) {
        if (auto* player = onlinePlayer(level, rp)) player->sendMessage(message);
    }
}

} // namespace gamemod_tacz
