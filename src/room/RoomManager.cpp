#include "room/RoomManager.h"

#include "arena/PlayerStateReconciler.h"
#include "bot/BotManager.h"
#include "core/Config.h"
#include "core/I18n.h"
#include "core/Logger.h"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/platform/UUID.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/item/SaveContext.h"
#include "net/ServerNetGateway.h"
#include "setup/SetupSession.h"
#include "storage/SqliteDb.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <gsl/util>

namespace gamemod_tacz {
namespace {
using namespace std::chrono;
Level* currentLevel() {
    auto level = ll::service::getLevel();
    return level ? &*level : nullptr;
}
Player* online(Level* level, std::string const& uuid) {
    auto const id = mce::UUID::tryFromString(uuid);
    return level && id ? level->getPlayer(*id) : nullptr;
}
int64_t nowMs() {
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
std::optional<int> parseCode(std::string_view code) {
    if (code.size() != 6 || !std::ranges::all_of(code, [](char c) { return c >= '0' && c <= '9'; })) return {};
    int value = 0;
    std::from_chars(code.data(), code.data() + code.size(), value);
    return value >= RoomCodeAllocator::kMinCode && value <= RoomCodeAllocator::kMaxCode ? std::optional{value} : std::nullopt;
}
bool fail(std::string& error, std::string_view key) {
    error = i18n::tr(key);
    return false;
}
bool checkRoomPassword(Player const& player, net::HostConfigDto const& config, std::string_view password,
                       std::string& error, RoomPasswordFailure* reason) {
    if (config.password.empty() || config.password == password) return true;
    if (reason) *reason = password.empty() ? RoomPasswordFailure::Required : RoomPasswordFailure::Incorrect;
    error = i18n::tr(password.empty() ? "room.password.required" : "room.password.incorrect", i18n::playerLocale(player));
    return false;
}
ArenaBounds boundsOf(ArenaSlot const& slot) {
    return {true, slot.dimensionId, static_cast<float>(slot.originX), static_cast<float>(slot.originY),
        static_cast<float>(slot.originZ),
        std::nextafter(static_cast<float>(slot.originX + slot.sizeX), -std::numeric_limits<float>::infinity()),
        std::nextafter(static_cast<float>(slot.originY + slot.sizeY), -std::numeric_limits<float>::infinity()),
        std::nextafter(static_cast<float>(slot.originZ + slot.sizeZ), -std::numeric_limits<float>::infinity())};
}
Location absolute(ArenaSlot const& slot, TemplatePoint const& point) {
    return {slot.dimensionId, slot.originX + point.x, slot.originY + point.y, slot.originZ + point.z, point.yaw, point.pitch};
}
RoomConfig roomConfig(std::string const& id, ArenaSlot const& slot, ArenaTemplateMeta const& meta, GameModeType mode) {
    auto const& defaults = ConfigManager::getInstance().get().defaults;
    RoomConfig cfg;
    cfg.id = id;
    cfg.displayName = meta.displayName;
    cfg.mode = mode;
    cfg.maxPlayers = std::clamp(meta.maxPlayers, 2, 64);
    if (cfg.maxPlayers % 2) --cfg.maxPlayers; // The host may switch to a team mode before a match.
    cfg.minPlayers = std::clamp(defaults.minPlayers, 2, cfg.maxPlayers);
    cfg.countdownSec = std::clamp(defaults.countdownSec, 3, 300);
    cfg.waitTimeoutSec = std::clamp(defaults.waitTimeoutSec, 10, 1800);
    cfg.bounds = boundsOf(slot);
    cfg.gatherPoint = absolute(slot, meta.gatherRel);
    auto copy = [&](PointRole role, auto const& values) {
        for (auto const& point : values) cfg.rolePoints[role].push_back(absolute(slot, point));
    };
    copy(PointRole::RedSpawn, meta.redSpawnsRel);
    copy(PointRole::BlueSpawn, meta.blueSpawnsRel);
    copy(PointRole::NeutralSpawn, meta.ffaSpawnsRel);
    constexpr PointRole captures[]{PointRole::CaptureA, PointRole::CaptureB, PointRole::CaptureC};
    constexpr PointRole sites[]{PointRole::BombSiteA, PointRole::BombSiteB};
    for (size_t i = 0; i < std::min(meta.objectivePointsRel.size(), size_t{3}); ++i) {
        auto const point = absolute(slot, meta.objectivePointsRel[i]);
        cfg.rolePoints[captures[i]].push_back(point);
        if (i < 2) cfg.rolePoints[sites[i]].push_back(point);
    }
    cfg.rules.targetScore = std::clamp(defaults.targetScore, 1, 10000);
    cfg.rules.matchDurationSec = std::clamp(defaults.matchDurationSec, 30, 3600);
    cfg.rules.endingDurationSec = std::clamp(defaults.endingDurationSec, 0, 60);
    cfg.rules.respawnDelaySec = std::clamp(defaults.respawnDelaySec, 1, 60);
    cfg.rules.spawnProtectionSec = defaults.spawnProtectionSec;
    cfg.rules.regenDelaySec = defaults.regenDelaySec;
    cfg.rules.regenHpPerSec = defaults.regenHpPerSec;
    cfg.rules.friendlyFire = defaults.friendlyFire;
    cfg.rules.allowJoinInProgress = defaults.allowJoinInProgress;
    cfg.rules.enforceTeamBalance = defaults.enforceTeamBalance;
    return cfg;
}
bool eraseRoomEntities(Level& level, ArenaBounds const& bounds) {
    bool safe = true;
    // The runtime snapshot contains only live actors; don't retain an actor across a tick.
    for (auto* actor : level.getRuntimeActorList()) {
        if (!actor) continue;
        auto const& pos = actor->getPosition();
        if (!bounds.contains(static_cast<int>(actor->getDimensionId()), pos.x, pos.y, pos.z)) continue;
        if (actor->isPlayer()) {
            safe = false;
        } else {
            actor->remove();
        }
    }
    return safe;
}
} // namespace

RoomManager::RoomManager() = default;
RoomManager::~RoomManager() = default;
RoomManager& RoomManager::getInstance() { static RoomManager instance; return instance; }

bool RoomManager::initialize(std::filesystem::path const& dir, SqliteDb* db, std::string& error) {
    auto const& cfg = ConfigManager::getInstance().get();
    if (!mTemplates.loadAll(dir / "templates", &error)) logger().warn("模板目录: {}", error);
    mSlots = std::make_unique<SlotPool>(cfg.arenaPool, dir / "slot_ledger.json", cfg.globalLobby.spawn,
        cfg.lobbyBounds.enabled ? std::optional{cfg.lobbyBounds} : std::nullopt);
    auto recover = mSlots->initialize(&error);
    if (!recover) { mSlots.reset(); return false; }
    mQueue = std::make_unique<MapTaskQueue>();
    mDb = db;
    mStopping = false;
    mRoomsChanged = true;
    for (auto& slot : *recover) clearSlot(std::move(slot), true);
    return true;
}

void RoomManager::releaseRuntime() {
    mQueue.reset();
    for (auto const& [id, dynamic] : mDynamic) {
        std::error_code ec;
        std::filesystem::remove(dynamic.path, ec);
    }
    mDynamic.clear();
    mInvalidatedTemplates.clear();
    mPublishedRooms.clear();
    mOnRoomsChanged = {};
    mRoomsChanged = false;
    mSlots.reset();
    mDb = nullptr;
}

bool RoomManager::templateInUse(std::string_view id) const {
    if (SetupSessionManager::getInstance().isEditingTemplate(id)) return true;
    if (!mSlots) return false;
    auto const key = detail::toAsciiLower(id);
    return std::ranges::any_of(mSlots->snapshot(), [&](ArenaSlot const& slot) {
        return slot.state != SlotState::Empty && (slot.slotId == SlotPool::kEditSlotId || slot.state != SlotState::IdleCached)
            && detail::toAsciiLower(slot.templateId) == key;
    });
}

bool RoomManager::deleteTemplate(std::string const& id, std::string& error) {
    if (mStopping || !mSlots || !mQueue) return fail(error, "cmd.gamestop.reject_login");
    auto const meta = mTemplates.getTemplate(id);
    if (!meta) { error = i18n::trf("cmd.game.template.not_found", id); return false; }
    if (templateInUse(meta->id)) { error = i18n::trf("cmd.game.template.in_use", meta->id); return false; }
    // Full clears use ledger coordinates only. Queue them before removing the SGPK source.
    if (!retireTemplateCache(meta->id, error)) return false;
    return mTemplates.deleteTemplate(meta->id, &error);
}

bool RoomManager::setTemplateRule(std::string const& id, std::string const& key, bool value, std::string& error) {
    if (templateInUse(id)) { error = i18n::trf("cmd.game.template.in_use", id); return false; }
    auto meta = mTemplates.getTemplate(id);
    if (!meta) { error = i18n::trf("cmd.game.template.not_found", id); return false; }
    if (key == "allowExplosionDestroy") meta->allowExplosionDestroy = value;
    else if (key == "allowGlassBreak") meta->allowGlassBreak = value;
    else { error = i18n::trf("cmd.game.template.invalid_rule", key, value); return false; }
    if (!mTemplates.saveTemplateMeta(*meta, &error)) return false;
    mRoomsChanged = true;
    return true;
}

Room* RoomManager::findRoom(std::string const& id) {
    return const_cast<Room*>(std::as_const(*this).findRoom(id));
}
Room const* RoomManager::findRoom(std::string const& id) const {
    auto const it = mRooms.find(id);
    return it == mRooms.end() ? nullptr : it->second.get();
}
Room* RoomManager::findPlayerRoom(std::string const& uuid) {
    return const_cast<Room*>(std::as_const(*this).findPlayerRoom(uuid));
}
Room const* RoomManager::findPlayerRoom(std::string const& uuid) const {
    auto const it = mPlayerToRoom.find(uuid);
    if (it != mPlayerToRoom.end()) return findRoom(it->second);
    if (BotManager::getInstance().isBotUuid(uuid)) {
        for (auto const& [id, room] : mRooms) if (room->hasPlayer(uuid)) return room.get();
    }
    return nullptr;
}
std::vector<Room const*> RoomManager::listRooms() const {
    std::vector<Room const*> result;
    for (auto const& [id, room] : mRooms) {
        if (room->state() != RoomState::Unconfigured && mDynamic.at(id).active && !room->hostConfig().isPrivate) result.push_back(room.get());
    }
    std::sort(result.begin(), result.end(), [](auto const* a, auto const* b) { return a->config().id < b->config().id; });
    return result;
}

bool RoomManager::createDynamicRoom(Player& host, std::string const& templateId, GameModeType mode, bool isPrivate,
                                    std::string const& password, std::string& error) {
    auto const uuid = host.getUuid().asString();
    if (mStopping || !mSlots || !mQueue) return fail(error, "cmd.gamestop.reject_login");
    if (findPlayerRoom(uuid) || SetupSessionManager::getInstance().isInSetup(uuid)) return fail(error, "cmd.error.occupied");
    if (!ConfigManager::getInstance().get().globalLobby.configured) return fail(error, "room.lobby_unconfigured");
    if (password.size() > 64) return fail(error, "cmd.error.failed");
    auto const id = mce::UUID::random().asString();
    if (!mTemplates.getTemplate(templateId)) { error = i18n::trf("cmd.game.template.not_found", templateId); return false; }
    ArenaTemplateMeta pinnedMeta;
    auto const path = mTemplates.pinRevision(templateId, id, pinnedMeta, error);
    if (!path) return false;
    auto const* meta = &pinnedMeta;
    bool adopted = false;
    auto const cleanupPin = gsl::finally([&] {
        if (!adopted) { std::error_code ec; std::filesystem::remove(*path, ec); }
    });
    if (meta->maintenance) return fail(error, "room.template.maintenance");
    if (std::ranges::find(meta->supportedModes, toModeCode(mode)) == meta->supportedModes.end()) {
        error = i18n::trf("cmd.game.template.unsupported_mode", templateId, toModeCode(mode));
        return false;
    }
    bool const allowCached = !SetupSessionManager::getInstance().isEditingTemplate(meta->id)
        && !mInvalidatedTemplates.contains(detail::toAsciiLower(meta->id));
    auto selection = mSlots->allocate(meta->id, id, meta->sizeX, meta->sizeY, meta->sizeZ, nowMs(), &error, allowCached);
    if (!selection) {
        if (auto oldest = mSlots->oldestCached()) clearSlot(*oldest, true);
        return fail(error, "room.build.no_slot");
    }
    auto cfg = roomConfig(id, selection->slot, *meta, mode);
    std::vector<std::string> warnings;
    if (!validateRoomParams(cfg.mode, cfg.maxPlayers, cfg.minPlayers, cfg.countdownSec, cfg.waitTimeoutSec, error)
        || !validateRoomPoints(cfg, error, warnings)) {
        std::string ledgerError;
        if (mSlots->finishRoom(selection->slot.slotId, id, nowMs(), false, &ledgerError)) {
            auto cleanup = selection->slot;
            cleanup.state = SlotState::Cleaning;
            clearSlot(std::move(cleanup), true);
        } else logger().error("槽位无法写入清理状态: {}", ledgerError);
        return false;
    }
    net::HostConfigDto hostConfig;
    hostConfig.roomId = id;
    hostConfig.roomCode = std::to_string(selection->roomCode);
    hostConfig.mode = std::string(toModeCode(mode));
    hostConfig.isPrivate = isPrivate;
    hostConfig.password = password;
    hostConfig.templateAllowsExplode = meta->allowExplosionDestroy;
    hostConfig.templateAllowsGlass = meta->allowGlassBreak;
    hostConfig.friendlyFire = cfg.rules.friendlyFire;
    hostConfig.targetScore = cfg.rules.targetScore;
    hostConfig.matchTimeSec = cfg.rules.matchDurationSec;
    auto room = std::make_unique<Room>(cfg, mDb);
    room->configureDynamic(meta->id, uuid, host.getRealName(), std::move(hostConfig));
    room->setState(RoomState::Unconfigured);
    room->restoreSearchRound = [this, id](auto callback) { restoreRound(id, std::move(callback)); };
    mRooms.emplace(id, std::move(room));
    mRoomsChanged = true;
    auto& pending = mDynamic.emplace(id, DynamicSlot{selection->slot, *meta, *path, 0, uuid}).first->second;
    adopted = true;
    mPlayerToRoom[uuid] = id;
    if (selection->reused) {
        completeBuild(id, true, {});
    } else {
        pending.task = mQueue->enqueuePlace(pending.slot, pending.path,
            [this, id](bool ok, auto const& message) { completeBuild(id, ok, message); });
        if (!pending.task) { closeRoom(&host.getLevel(), id); syncLobbySummary(host); return fail(error, "room.build.no_slot"); }
        syncLobbySummary(host);
    }
    return true;
}

void RoomManager::completeBuild(std::string const& id, bool ok, std::string const& taskError) {
    auto const it = mDynamic.find(id);
    if (it == mDynamic.end() || mStopping || it->second.closing) return;
    auto& dynamic = it->second;
    dynamic.task = 0;
    auto* level = currentLevel();
    auto* host = online(level, dynamic.pendingHost);
    auto* room = findRoom(id);
    std::string error = taskError;
    if (!host || !room || !ok || (dynamic.slot.state == SlotState::Building && !mSlots->activate(dynamic.slot.slotId, id, &error))) {
        closeRoom(level, id);
        if (host) {
            syncLobbySummary(*host);
            auto const message = i18n::trfLocale("room.build.failed", i18n::playerLocale(*host), error);
            host->sendMessage(message);
            (void)net::ServerNetGateway::getInstance().sendRoomState(*host, net::RoomSyncKind::ActionFeedback,
                {{"ok", false}, {"code", "build_failed"}, {"message", message}});
        }
        return;
    }
    dynamic.active = true;
    dynamic.pendingHost.clear();
    room->setState(RoomState::Waiting);
    if (!room->addPlayer(*host, mServerTick, error)) {
        closeRoom(level, id);
        syncLobbySummary(*host);
        auto const message = i18n::trfLocale("room.build.failed", i18n::playerLocale(*host), error);
        host->sendMessage(message);
        (void)net::ServerNetGateway::getInstance().sendRoomState(*host, net::RoomSyncKind::ActionFeedback,
            {{"ok", false}, {"code", "build_failed"}, {"message", message}});
        return;
    }
    host->sendMessage(i18n::trfLocale("room.code.share", i18n::playerLocale(*host), room->hostConfig().roomCode));
    auto& gateway = net::ServerNetGateway::getInstance();
    syncLobbySummary(*host);
    auto const waiting = room->waitingSnapshot(host->getUuid().asString());
    (void)gateway.sendRoomState(*host, net::RoomSyncKind::HostConfigSnapshot, room->hostConfig());
    (void)gateway.sendRoomState(*host, net::RoomSyncKind::WaitingSnapshot, waiting);
    (void)gateway.sendOpenScreen(*host, net::ScreenKind::WaitingHub, waiting);
    mRoomsChanged = true;
}

bool RoomManager::joinValidated(Player& player, Room& room, std::string& error) {
    auto const uuid = player.getUuid().asString();
    if (mStopping) return fail(error, "cmd.gamestop.reject_login");
    if (findPlayerRoom(uuid) || SetupSessionManager::getInstance().isInSetup(uuid)) return fail(error, "cmd.error.occupied");
    if (room.hostConfig().isPrivate && room.hostConfig().botsEnabled) return fail(error, "room.private_ai_denied");
    if (!room.addPlayer(player, mServerTick, error)) return false;
    mPlayerToRoom[uuid] = room.config().id;
    auto& bots = BotManager::getInstance();
    if (bots.countRoomBots(room.config().id)) {
        auto const before = bots.getRoomBots(room.config().id);
        auto const* member = room.findPlayer(uuid);
        if (bots.despawnOneBotForRealPlayer(room.config().id, member ? member->team : TeamId::None)) {
            for (auto const& bot : before) if (!bots.isBotUuid(bot.uuid) && room.hasPlayer(bot.uuid)) {
                std::string ignored;
                room.removePlayer(bot.uuid, nullptr, &player.getLevel(), false, mServerTick, ignored);
            }
        }
    }
    room.syncRoster(player.getLevel());
    // Manual-respawn JIP players already opened the hub when staged in Room::addPlayer.
    if (room.state() == RoomState::Waiting || room.state() == RoomState::Preparing
        || room.canRespawnControl(room.findPlayer(uuid))) {
        auto& gateway = net::ServerNetGateway::getInstance();
        auto const snapshot = room.waitingSnapshot(uuid);
        (void)gateway.sendRoomState(player, net::RoomSyncKind::WaitingSnapshot, snapshot);
        if (room.state() != RoomState::InGame) (void)gateway.sendOpenScreen(player, net::ScreenKind::WaitingHub, snapshot);
    }
    return true;
}

bool RoomManager::joinRoom(Player& player, std::string const& id, std::string& error, std::string const& password,
                           RoomPasswordFailure* passwordFailure) {
    if (passwordFailure) *passwordFailure = RoomPasswordFailure::None;
    auto* room = findRoom(id);
    if (!room) { error = i18n::trf("room.not_found", id); return false; }
    auto const& cfg = room->hostConfig();
    if (cfg.isPrivate) return fail(error, "room.join_locked");
    if (!checkRoomPassword(player, cfg, password, error, passwordFailure)) return false;
    return joinValidated(player, *room, error);
}

bool RoomManager::joinByCode(Player& player, std::string_view code, std::string& error, std::string const& password,
                             RoomPasswordFailure* passwordFailure) {
    if (passwordFailure) *passwordFailure = RoomPasswordFailure::None;
    auto const value = parseCode(code);
    if (!value) return fail(error, "room.code.invalid_format");
    auto const id = RoomCodeAllocator::server().findRoom(*value);
    auto* room = id ? findRoom(*id) : nullptr;
    if (!room) return fail(error, "room.code.not_found");
    auto const& cfg = room->hostConfig();
    if (cfg.isPrivate && cfg.botsEnabled) return fail(error, "room.private_ai_denied");
    if (!checkRoomPassword(player, cfg, password, error, passwordFailure)) return false;
    return joinValidated(player, *room, error);
}

bool RoomManager::spectateRoom(Player& player, std::string const& idOrCode, std::string& error, std::string const& password,
                                RoomPasswordFailure* passwordFailure) {
    if (passwordFailure) *passwordFailure = RoomPasswordFailure::None;
    auto const uuid = player.getUuid().asString();
    if (mStopping || findPlayerRoom(uuid) || SetupSessionManager::getInstance().isInSetup(uuid)) return fail(error, "cmd.error.occupied");
    auto const code = parseCode(idOrCode);
    auto const id = code ? RoomCodeAllocator::server().findRoom(*code).value_or(idOrCode) : idOrCode;
    auto* room = findRoom(id);
    if (!room) { error = i18n::trf("room.not_found", idOrCode); return false; }
    auto const& cfg = room->hostConfig();
    if (cfg.isPrivate || room->state() != RoomState::InGame) return fail(error, "room.join_locked");
    if (!checkRoomPassword(player, cfg, password, error, passwordFailure) || !room->addSpectator(player, mServerTick, error)) return false;
    mPlayerToRoom[uuid] = room->config().id;
    return true;
}

bool RoomManager::quitRoom(Player& player, std::string& error) {
    auto const uuid = player.getUuid().asString();
    auto* room = findPlayerRoom(uuid);
    if (!room) return fail(error, "room.not_in_room");
    auto const id = room->config().id;
    if (room->isSpectator(uuid)) room->removeSpectator(player, true);
    else if (room->hasPlayer(uuid) && !room->removePlayer(uuid, &player, &player.getLevel(), true, mServerTick, error)) return false;
    mPlayerToRoom.erase(uuid);
    if (!room->hasHumans() && !(room->state() == RoomState::Ending && room->hasHumanOccupants())) {
        closeRoom(&player.getLevel(), id);
    }
    return true;
}

bool RoomManager::updateHostConfig(Player& player, net::HostConfigDto config, std::string& error) {
    auto* room = findPlayerRoom(player.getUuid().asString());
    if (!room || !room->hasPlayer(player.getUuid().asString()) || !room->isHost(player.getUuid().asString())) return fail(error, "cmd.error.host_required");
    auto const& id = room->config().id;
    auto const& old = room->hostConfig();
    if ((!config.roomId.empty() && config.roomId != id) || (!config.roomCode.empty() && config.roomCode != old.roomCode)) {
        return fail(error, "room.host.config_stale");
    }
    config.roomId = id;
    config.roomCode = old.roomCode;
    auto const& meta = mDynamic.at(id).meta;
    auto const mode = parseGameMode(config.mode);
    if (!mode || std::ranges::find(meta.supportedModes, toModeCode(*mode)) == meta.supportedModes.end()) return fail(error, "cmd.error.invalid_mode");
    if (config.password.size() > 64) return fail(error, "cmd.error.failed");
    config.mode = std::string(toModeCode(*mode));
    config.templateAllowsExplode = meta.allowExplosionDestroy;
    config.templateAllowsGlass = meta.allowGlassBreak;
    config.allowExplosionDestroy &= meta.allowExplosionDestroy;
    config.allowGlassBreak &= meta.allowGlassBreak;
    config.targetScore = std::clamp(config.targetScore, 1, 10000);
    config.matchTimeSec = std::clamp(config.matchTimeSec, 30, 3600);
    config.botTargetCount = std::clamp(config.botTargetCount, 0, room->config().maxPlayers - 1);
    config.botDifficulty = std::clamp(config.botDifficulty, 0, 2);
    if (room->state() != RoomState::Waiting && room->state() != RoomState::Preparing) {
        // Gameplay settings already bound to the active rule engine apply to the next match only.
        config.mode = old.mode;
        config.targetScore = old.targetScore;
        config.matchTimeSec = old.matchTimeSec;
        config.botsEnabled = old.botsEnabled;
        config.botTargetCount = old.botTargetCount;
        config.botDifficulty = old.botDifficulty;
    }
    room->updateHostConfig(std::move(config), player.getLevel(), mServerTick);
    return true;
}

bool RoomManager::kickPlayer(Player& host, std::string const& uuid, std::string& error) {
    auto const hostUuid = host.getUuid().asString();
    auto* room = findPlayerRoom(hostUuid);
    if (!room || !room->isHost(hostUuid)) return fail(error, "cmd.error.host_required");
    auto* target = room->findPlayer(uuid);
    if (!target || target->isBot || uuid == hostUuid) return fail(error, "room.host.invalid_target");
    auto* player = online(&host.getLevel(), uuid);
    if (!room->removePlayer(uuid, player, &host.getLevel(), true, mServerTick, error)) return false;
    mPlayerToRoom.erase(uuid);
    if (player) player->sendMessage(i18n::tr("room.host.kicked", i18n::playerLocale(*player)));
    return true;
}

bool RoomManager::forceStart(Player& host, std::string& error) {
    auto const uuid = host.getUuid().asString();
    auto* room = findPlayerRoom(uuid);
    if (!room || !room->isHost(uuid)) return fail(error, "cmd.error.host_required");
    return room->forceStart(host.getLevel(), mServerTick, error);
}

bool RoomManager::cancelMatch(Player& host, std::string& error) {
    auto const uuid = host.getUuid().asString();
    auto* room = findPlayerRoom(uuid);
    if (!room || !room->isHost(uuid)) return fail(error, "cmd.error.host_required");
    auto const id = room->config().id;
    if (room->state() == RoomState::InGame) return room->forceStop(host.getLevel(), mServerTick, {});
    bool const building = room->state() == RoomState::Unconfigured;
    closeRoom(&host.getLevel(), id);
    if (building) syncLobbySummary(host);
    return true;
}

void RoomManager::onPlayerDisconnect(Player& player) {
    auto const uuid = player.getUuid().asString();
    auto* room = findPlayerRoom(uuid);
    if (!room || BotManager::getInstance().isBotUuid(uuid)) return;
    auto const id = room->config().id;
    mPlayerToRoom.erase(uuid);
    if (room->isSpectator(uuid)) room->removeSpectator(player, false);
    else if (room->hasPlayer(uuid)) {
        std::string ignored;
        room->removePlayer(uuid, &player, &player.getLevel(), false, mServerTick, ignored);
    }
    if (!room->hasHumans() && !(room->state() == RoomState::Ending && room->hasHumanOccupants()) && !mStopping) {
        closeRoom(&player.getLevel(), id);
    }
}

bool RoomManager::clearSlot(ArenaSlot slot, bool full, std::filesystem::path path,
                           std::vector<TemplateBlockPos> containers, std::string trackedRoom) {
    std::string error;
    if (slot.state != SlotState::Cleaning && !mSlots->beginCleaning(slot.slotId, &error)) {
        logger().error("槽位 {} 保留在重启恢复账本: {}", slot.slotId, error);
        return false;
    }
    slot.state = SlotState::Cleaning;
    mRoomsChanged = true;
    auto done = [this, slot, full, trackedRoom = std::move(trackedRoom)](bool ok, std::string const& why) {
        if (mStopping) return;
        if (!ok && !full) { clearSlot(slot, true, {}, {}, trackedRoom); return; }
        std::string error;
        if (!ok || !mSlots->completeCleaning(slot.slotId, &error)) {
            logger().error("槽位 {} 保留在重启恢复账本: {}", slot.slotId, ok ? error : why);
            return;
        }
        if (!trackedRoom.empty()) mDirty.clearRoom(trackedRoom);
        mRoomsChanged = true;
    };
    auto const task = full || path.empty() ? mQueue->enqueueFullClear(slot, std::move(done))
        : mQueue->enqueueClear(slot, std::move(path), std::move(done), std::move(containers));
    if (task) return true;
    logger().error("槽位 {} 未能排入清理，保留在重启恢复账本", slot.slotId);
    return false;
}

void RoomManager::closeRoom(Level* level, std::string const& id) {
    auto it = mDynamic.find(id);
    if (it == mDynamic.end() || it->second.closing) return;
    it->second.closing = true;
    auto dynamic = it->second;
    auto finish = [this, id, dynamic](bool restored, std::string const&) {
        if (auto const live = mDynamic.find(id); live != mDynamic.end() && live->second.staleRevision) restored = false;
        std::error_code revisionError;
        std::filesystem::remove(dynamic.path, revisionError);
        mDynamic.erase(id);
        if (mStopping) return;
        std::string error;
        if (!mSlots->finishRoom(dynamic.slot.slotId, id, nowMs(), restored, &error)) {
            logger().error("房间 {} 无法保存槽位状态: {}", id, error);
            return;
        }
        mRoomsChanged = true; // The room may have been removed while its dirty blocks were restoring.
        if (restored) mDirty.clearRoom(id);
        if (mSlots->config().cleanupPolicy == CleanupPolicy::CachedReuse && restored && mSlots->config().cachedReuseTtl.count() > 0) return;
        auto slot = dynamic.slot;
        slot.state = SlotState::Cleaning;
        clearSlot(std::move(slot), true, {}, {}, id);
    };
    // Keep the room alive until its round restore callback is invalidated by `closing`.
    if (dynamic.task) (void)mQueue->cancel(dynamic.task);
    if (auto* room = findRoom(id)) room->shutdownReturnAll(level);
    std::erase_if(mPlayerToRoom, [&](auto const& member) { return member.second == id; });
    mRooms.erase(id);
    mRoomsChanged = true;
    if (mStopping) return;
    auto const dirty = mDirty.restorePlan(id);
    bool const entitiesCleared = level && eraseRoomEntities(*level, boundsOf(dynamic.slot));
    bool const canCache = dynamic.active && !dynamic.task && !dynamic.staleRevision && !dirty.fullRebuildRequired && entitiesCleared
        && mSlots->config().cleanupPolicy == CleanupPolicy::CachedReuse;
    if (!canCache) { finish(false, {}); return; }
    if (dirty.blocks.empty()) { finish(true, {}); return; }
    if (!mQueue->enqueueRestoreDirty(dynamic.slot, dynamic.path, mDirty, finish)) finish(false, {});
}

void RoomManager::restoreRound(std::string const& id, std::function<void(bool)> completion) {
    auto it = mDynamic.find(id);
    if (it == mDynamic.end() || it->second.closing || mStopping) { completion(false); return; }
    auto& dynamic = it->second;
    auto const plan = mDirty.restorePlan(id);
    if (plan.fullRebuildRequired) { completion(false); return; }
    if (plan.blocks.empty()) { completion(true); return; }
    dynamic.task = mQueue->enqueueRestoreDirty(dynamic.slot, dynamic.path, mDirty,
        [this, id, completion](bool ok, auto const& error) {
            auto live = mDynamic.find(id);
            if (live == mDynamic.end() || live->second.closing) return;
            live->second.task = 0;
            if (ok) mDirty.clearRoom(id);
            else logger().warn("房间 {} 回合地图复原失败: {}", id, error);
            completion(ok);
        });
    if (!dynamic.task) completion(false);
}

void RoomManager::onServerTick(Level& level) {
    ++mServerTick;
    if (mStopping) return;
    std::vector<std::string> finished;
    for (auto& [id, room] : mRooms) {
        auto const& dynamic = mDynamic.at(id);
        if (!dynamic.active) continue;
        room->tick(level, mServerTick);
        // Preserve Ending for an audience, but retire a completely empty room immediately.
        if (!room->hasHumans() && !(room->state() == RoomState::Ending && room->hasHumanOccupants())) {
            finished.push_back(id);
        }
    }
    for (auto const& id : finished) closeRoom(&level, id);
    std::erase_if(mPlayerToRoom, [this](auto const& member) {
        auto const* room = findRoom(member.second);
        if (!room) return true;
        return mDynamic.at(member.second).active && !room->hasOccupant(member.first);
    });
    if (mServerTick % 5 == 0) {
        for (auto const& [id, dynamic] : mDynamic) {
            if (dynamic.active || dynamic.closing || dynamic.pendingHost.empty()) continue;
            if (auto* host = online(&level, dynamic.pendingHost)) syncLobbySummary(*host);
        }
    }
    if (mServerTick % 20 == 0) {
        for (auto const& slot : mSlots->expiredCached(nowMs())) clearSlot(slot, true);
    }
    publishRoomsChanged();
}

void RoomManager::publishRoomsChanged() {
    if (!mOnRoomsChanged) return;
    // Room also changes state from commands and gameplay events outside RoomManager::onServerTick.
    // Compare the admin-visible state to the last published one, not just before/after Room::tick.
    bool changed = std::exchange(mRoomsChanged, false);
    for (auto const& [id, room] : mRooms) {
        PublishedRoomState const current{room->state(), room->playerCount(), room->config().mode, room->hostConfig().isPrivate};
        auto const [it, inserted] = mPublishedRooms.try_emplace(id, current);
        if (inserted || it->second != current) {
            it->second = current;
            changed = true;
        }
    }
    changed |= std::erase_if(mPublishedRooms, [this](auto const& entry) { return !mRooms.contains(entry.first); }) != 0;
    if (changed) mOnRoomsChanged();
}

nlohmann::json RoomManager::buildProgressForPlayer(std::string const& uuid) const {
    auto const* room = findPlayerRoom(uuid);
    if (!room || !mQueue) return {{"active", false}};
    auto const it = mDynamic.find(room->config().id);
    if (it == mDynamic.end() || it->second.active || it->second.closing || it->second.pendingHost != uuid) return {{"active", false}};
    auto const progress = mQueue->queryProgress(it->second.task);
    return {{"active", true}, {"roomId", room->config().id}, {"roomCode", room->hostConfig().roomCode},
        {"templateId", it->second.meta.id}, {"templateName", it->second.meta.displayName},
        {"stage", progress.found ? progress.stage : "queued"}, {"progressPercent", progress.found ? progress.percent : 10},
        {"doneTiles", progress.doneTiles}, {"totalTiles", progress.totalTiles}};
}

void RoomManager::syncLobbySummary(Player& player) const {
    auto const uuid = player.getUuid().asString();
    auto const stats = mDb ? mDb->getPlayerStats(uuid).value_or(PlayerCareerStatsRecord{}) : PlayerCareerStatsRecord{};
    auto templates = nlohmann::json::array();
    for (auto const& meta : mTemplates.listTemplates()) {
        templates.push_back({{"templateId", meta.id}, {"templateName", meta.displayName}, {"maintenance", meta.maintenance}});
    }
    (void)net::ServerNetGateway::getInstance().sendRoomState(player, net::RoomSyncKind::LobbySummary, {
        {"isOp", player.isOperator() || player.getCommandPermissionLevel() >= CommandPermissionLevel::GameDirectors},
        {"buildProgress", buildProgressForPlayer(uuid)}, {"templates", std::move(templates)},
        {"stats", {{"kills", stats.kills}, {"deaths", stats.deaths}, {"assists", stats.assists},
            {"headshots", stats.headshots}, {"wins", stats.wins}, {"matches", stats.matchesPlayed}}},
    });
}

bool RoomManager::retireTemplateCache(std::string const& templateId, std::string& error) {
    mQueue->invalidateTemplateCache();
    mRoomsChanged = true;
    // Closing rooms can be restoring dirty blocks asynchronously. Their old revision must not re-enter the cache.
    auto const key = detail::toAsciiLower(templateId);
    mInvalidatedTemplates.insert(key);
    for (auto& [id, dynamic] : mDynamic) {
        if (detail::toAsciiLower(dynamic.meta.id) == key) dynamic.staleRevision = true;
    }
    auto cleaning = mSlots->beginCleaningCachedForTemplate(templateId, &error);
    // Failed ledger transitions leave old cache entries in place; keep reuse blocked until recovery or a retry.
    if (!cleaning) return false;
    mInvalidatedTemplates.erase(key);
    bool queued = true;
    for (auto& slot : *cleaning) if (!clearSlot(std::move(slot), true)) queued = false;
    if (!queued) error = "未能排入模板缓存清理，槽位保留在重启恢复账本";
    return queued;
}

void RoomManager::invalidateTemplateCache(std::string const& templateId) {
    if (!mQueue || !mSlots) return;
    std::string error;
    if (!retireTemplateCache(templateId, error)) logger().error("模板 {} 缓存失效失败: {}", templateId, error);
}

std::optional<ArenaSlot> RoomManager::reserveTemplateEdit(ArenaTemplateMeta const& meta, std::string& error) {
    if (mStopping || !mSlots || !mQueue) { error = i18n::tr("cmd.gamestop.reject_login"); return std::nullopt; }
    auto const& cfg = ConfigManager::getInstance().get();
    auto const& lobby = cfg.globalLobby.spawn;
    auto const& pool = mSlots->config();
    auto* level = currentLevel();
    if (!cfg.globalLobby.configured || !level) { error = i18n::tr("room.lobby_unconfigured"); return std::nullopt; }
    auto const dimension = level->getDimension(DimensionType{lobby.dimension}).lock();
    if (!dimension || meta.sizeX > pool.maxTemplateSpan || meta.sizeZ > pool.maxTemplateSpan) {
        error = i18n::tr("setup.edit.unsafe_area");
        return std::nullopt;
    }
    auto const& source = dimension->getBlockSourceFromMainChunkSource();
    auto const x = std::floor(static_cast<double>(lobby.x)) + 1000.0;
    auto const z = std::floor(static_cast<double>(lobby.z));
    constexpr double coordinateLimit = 29'999'000;
    if (!std::isfinite(x) || !std::isfinite(z) || std::abs(x) + meta.sizeX > coordinateLimit
        || std::abs(z) + meta.sizeZ > coordinateLimit || pool.baseY < source.getMinHeight()
        || static_cast<std::int64_t>(pool.baseY) + meta.sizeY > source.getMaxHeight()) {
        error = i18n::tr("setup.edit.unsafe_area");
        return std::nullopt;
    }
    ArenaSlot slot{.slotId = SlotPool::kEditSlotId, .originX = static_cast<int>(x), .originY = pool.baseY,
        .originZ = static_cast<int>(z), .dimensionId = lobby.dimension, .state = SlotState::Building,
        .templateId = meta.id, .roomId = mce::UUID::random().asString(), .sizeX = meta.sizeX, .sizeY = meta.sizeY, .sizeZ = meta.sizeZ};
    auto const horizontalGap = [&](double x0, double x1, double z0, double z1) {
        return std::hypot(std::max({0.0, x0 - x - meta.sizeX, x - x1}), std::max({0.0, z0 - z - meta.sizeZ, z - z1}));
    };
    auto const& bounds = cfg.lobbyBounds;
    double gap = horizontalGap(lobby.x, lobby.x, lobby.z, lobby.z);
    if (cfg.globalLobby.protectLobby) {
        if (bounds.enabled) {
            if (bounds.dimension == lobby.dimension) gap = std::min(gap, horizontalGap(bounds.minX, bounds.maxX, bounds.minZ, bounds.maxZ));
        } else gap -= static_cast<double>(cfg.lobbyProtectRadius);
    }
    if (gap < 950.0) { error = i18n::tr("setup.edit.unsafe_area"); return std::nullopt; }
    for (auto const& other : mSlots->snapshot()) {
        auto const sx = other.state == SlotState::Empty ? pool.maxTemplateSpan : other.sizeX;
        auto const sz = other.state == SlotState::Empty ? pool.maxTemplateSpan : other.sizeZ;
        if (other.slotId == slot.slotId || (other.dimensionId == slot.dimensionId
            && horizontalGap(other.originX, static_cast<double>(other.originX) + sx, other.originZ,
                             static_cast<double>(other.originZ) + sz) < 16.0)) {
            error = i18n::tr("setup.edit.unsafe_area");
            return std::nullopt;
        }
    }
    bool occupied = false;
    level->forEachPlayer(std::function<bool(Player&)>{[&](Player& p) {
        occupied = boundsOf(slot).contains(playerLocation(p));
        return !occupied;
    }});
    if (occupied) { error = i18n::tr("setup.edit.unsafe_area"); return std::nullopt; }
    if (!mSlots->reserveEdit(slot, &error)) return std::nullopt;
    mRoomsChanged = true;
    return slot;
}

bool RoomManager::isTemplateEditBlock(BlockLocation const& pos) const {
    if (!mSlots) return false;
    for (auto const& slot : mSlots->snapshot()) if (slot.slotId == SlotPool::kEditSlotId
        && slot.state != SlotState::Empty && boundsOf(slot).contains(pos.dimension, static_cast<float>(pos.x),
            static_cast<float>(pos.y), static_cast<float>(pos.z))) return true;
    return false;
}

void RoomManager::releaseTemplateEdit(ArenaSlot const& slot, bool worldMayBeModified) {
    if (!mSlots || !mQueue) return;
    std::string error;
    if (!worldMayBeModified) {
        if (!mSlots->forgetUnwrittenEdit(slot.slotId, &error)) logger().error("未修改的模板编辑区无法释放：{}", error);
        else mRoomsChanged = true;
        return;
    }
    if (!mSlots->finishRoom(slot.slotId, slot.roomId, nowMs(), false, &error)) {
        logger().error("模板编辑区保留在恢复账本：{}", error);
        return;
    }
    auto cleaning = slot;
    cleaning.state = SlotState::Cleaning;
    clearSlot(std::move(cleaning), true);
}

Room const* RoomManager::roomAt(int dim, float x, float y, float z) const {
    for (auto const& [id, room] : mRooms) if (room->config().bounds.contains(dim, x, y, z)) return room.get();
    return nullptr;
}

bool RoomManager::isPointInAnyProtectedArea(int dim, float x, float y, float z) const {
    auto const& cfg = ConfigManager::getInstance().get();
    auto const& lobby = cfg.globalLobby;
    if (lobby.configured && lobby.protectLobby && (cfg.lobbyBounds.enabled ? cfg.lobbyBounds.contains(dim, x, y, z)
        : lobby.spawn.distanceSqTo(Location{dim, x, y, z}) <= cfg.lobbyProtectRadius * cfg.lobbyProtectRadius)) return true;
    if (mSlots) for (auto const& slot : mSlots->snapshot()) {
        if (slot.state != SlotState::Empty && boundsOf(slot).contains(dim, x, y, z)) return true;
    }
    return false;
}

bool RoomManager::blastMayReachProtectedArea(int dim, float x, float y, float z, float radius) const {
    if (!std::isfinite(radius) || radius < 0 || radius > 128) return true;
    float const reach = radius * 4 + 2;
    auto intersects = [&](ArenaBounds const& b) {
        return b.dimension == dim && x + reach >= b.minX && x - reach <= b.maxX
            && y + reach >= b.minY && y - reach <= b.maxY && z + reach >= b.minZ && z - reach <= b.maxZ;
    };
    auto const& cfg = ConfigManager::getInstance().get();
    auto const& lobby = cfg.globalLobby;
    if (lobby.configured && lobby.protectLobby) {
        auto const r = cfg.lobbyProtectRadius;
        auto const& s = lobby.spawn;
        if (intersects(cfg.lobbyBounds.enabled ? cfg.lobbyBounds : ArenaBounds{true, s.dimension,
                s.x-r, s.y-r, s.z-r, s.x+r, s.y+r, s.z+r})) return true;
    }
    if (mSlots) for (auto const& slot : mSlots->snapshot()) {
        if (slot.state != SlotState::Empty && intersects(boundsOf(slot))) return true;
    }
    return false;
}

bool RoomManager::isPlayerInProtectedLobby(Player const& player) const {
    auto const& cfg = ConfigManager::getInstance().get();
    auto const point = playerLocation(player);
    return cfg.globalLobby.configured && cfg.globalLobby.protectLobby && (cfg.lobbyBounds.enabled ? cfg.lobbyBounds.contains(point)
        : cfg.globalLobby.spawn.distanceSqTo(point) <= cfg.lobbyProtectRadius * cfg.lobbyProtectRadius);
}

RoomDestructionPolicy RoomManager::destructionPolicy(int dim, float x, float y, float z) const {
    auto const* room = roomAt(dim, x, y, z);
    if (!room || !room->combatEpoch()) return {};
    auto const& rules = room->config().rules;
    return {rules.allowExplosionDestroy, rules.allowGlassBreak};
}

void RoomManager::recordDirty(BlockSource const& source, BlockPos const& pos) {
    int const dim = static_cast<int>(source.getDimensionId());
    auto const* room = roomAt(dim, static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z));
    if (!room || !room->combatEpoch()) return;
    auto const& id = room->config().id;
    auto const& slot = mDynamic.at(id).slot;
    DirtyBlockSnapshot snapshot;
    snapshot.worldPos = {dim, pos.x, pos.y, pos.z};
    snapshot.templatePos = {pos.x - slot.originX, pos.y - slot.originY, pos.z - slot.originZ};
    snapshot.originalBlock = &source.getBlock(pos);
    auto const& liquid = source.getExtraBlock(pos);
    snapshot.originalLiquid = liquid.isAir() ? nullptr : &liquid;
    snapshot.blockEntityState = BlockEntitySnapshotState::Absent;
    if (auto const* actor = source.getBlockEntity(pos)) {
        CompoundTag tag;
        if (!actor->save(tag, SaveContext{SaveContext::SaveUseCase::SaveToDisk})) throw std::runtime_error("方块附加数据无法捕获");
        auto const bytes = tag.toBinaryNbt(true);
        snapshot.blockEntityNbt.assign(bytes.begin(), bytes.end());
        snapshot.blockEntityState = BlockEntitySnapshotState::Present;
    }
    if (mDirty.record(id, std::move(snapshot)) == DirtyBlockRecordResult::InvalidSnapshot) {
        throw std::runtime_error("方块快照无效");
    }
}

nlohmann::json RoomManager::roomListSnapshot() const {
    auto rooms = nlohmann::json::array();
    for (auto const* room : listRooms()) {
        auto const& cfg = room->config();
        if (room->state() == RoomState::Unconfigured || !mDynamic.at(cfg.id).active) continue;
        auto const& host = room->hostConfig();
        auto const& meta = mDynamic.at(cfg.id).meta;
        auto const state = room->state();
        auto const botCount = state == RoomState::Waiting || state == RoomState::Preparing || state == RoomState::Countdown
            ? room->intendedBots() : room->playerCount() - room->humanCount();
        net::RoomSummaryDto summary{cfg.id, host.roomCode, cfg.displayName,
            meta.id, meta.displayName, std::string(toModeCode(cfg.mode)), std::string(toString(room->state())),
            room->hostName(), static_cast<int>(room->humanCount()), static_cast<int>(botCount),
            cfg.maxPlayers, !host.password.empty(), host.isPrivate, room->isRanked()};
        nlohmann::json row = summary;
        row["allowSpectate"] = state == RoomState::InGame;
        rooms.push_back(std::move(row));
    }
    nlohmann::json templates = nlohmann::json::array();
    for (auto const& meta : mTemplates.listTemplates()) {
        templates.push_back({{"templateId", meta.id}, {"templateName", meta.displayName}, {"maintenance", meta.maintenance}});
    }
    return {{"rooms", rooms}, {"templates", templates}};
}

void RoomManager::shutdownAll(Level* level) {
    if (mStopping) return;
    mStopping = true;
    auto rooms = std::move(mRooms);
    mPlayerToRoom.clear();
    for (auto& [id, room] : rooms) {
        room->shutdownReturnAll(level);
        mDirty.clearRoom(id);
    }
    // Keep the persisted footprint intact: GracefulShutdown owns final ledger transitions.
}
} // namespace gamemod_tacz
