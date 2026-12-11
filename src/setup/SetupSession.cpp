#include "setup/SetupSession.h"

#include "arena/PlayerStateReconciler.h"
#include "core/Config.h"
#include "core/I18n.h"
#include "items/FunctionalItems.h"
#include "ll/api/service/Bedrock.h"
#include "mc/platform/UUID.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"
#include "net/ServerNetGateway.h"
#include "room/RoomManager.h"
#include "setup/SetupVisualizer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fmt/format.h>

namespace gamemod_tacz {
namespace {
bool isOpPlayer(Player const& op) {
    return op.isOperator() || op.getCommandPermissionLevel() >= CommandPermissionLevel::GameDirectors;
}
bool fail(std::string& error, std::string_view key) {
    error = i18n::tr(key);
    return false;
}
std::optional<BlockPos> raycastTargetedBlock(Player const& op, float reach = 12.0f) {
    auto const hit = op.traceRay(reach, false, true);
    if (hit.mType == HitResultType::Tile) return hit.mBlock;
    return std::nullopt;
}
Location target(Player const& op, BlockPos const* block, bool bounds) {
    auto loc = playerLocation(op);
    if (block) {
        loc.x = static_cast<float>(block->x) + (bounds ? 0.0f : 0.5f);
        loc.y = static_cast<float>(block->y) + (bounds ? 0.0f : 1.0f);
        loc.z = static_cast<float>(block->z) + (bounds ? 0.0f : 0.5f);
    } else if (bounds) {
        loc.x = std::floor(loc.x);
        loc.y = std::floor(loc.y);
        loc.z = std::floor(loc.z);
    }
    return loc;
}
void syncBounds(RoomConfig& draft, std::optional<Location> const& a, std::optional<Location> const& b) {
    if (a && b && a->dimension == b->dimension) {
        draft.bounds = {true, a->dimension, a->x, a->y, a->z, b->x, b->y, b->z};
        draft.bounds.normalize();
    } else {
        draft.bounds = {};
    }
}
constexpr std::array kCapture{PointRole::CaptureA, PointRole::CaptureB, PointRole::CaptureC};
constexpr std::array kBomb{PointRole::BombSiteA, PointRole::BombSiteB};
} // namespace

SetupSessionManager& SetupSessionManager::getInstance() {
    static SetupSessionManager instance;
    return instance;
}

bool SetupSessionManager::isInSetup(std::string const& uuid) const { return mSessions.contains(uuid); }

nlohmann::json SetupSessionManager::activeSessionSnapshot(std::string const& uuid) const {
    auto const it = mSessions.find(uuid);
    if (it == mSessions.end()) return {{"active", false}};
    auto const& s = it->second;
    auto fmtPoint = [](std::optional<Location> const& p) -> nlohmann::json {
        if (!p) return nullptr;
        return {{"x", static_cast<int>(std::floor(p->x))}, {"y", static_cast<int>(std::floor(p->y))},
                {"z", static_cast<int>(std::floor(p->z))}, {"dim", p->dimension}};
    };
    return {
        {"active", true},
        {"lobby", s.lobby},
        {"loading", s.editSlot && !s.editReady},
        {"id", s.draft.id},
        {"displayName", s.draft.displayName},
        {"modes", s.modes},
        {"cornerA", fmtPoint(s.cornerA)},
        {"cornerB", fmtPoint(s.cornerB)},
        {"boundsReady", s.draft.bounds.enabled},
        {"sizeX", s.draft.bounds.enabled ? static_cast<int>(s.draft.bounds.maxX - s.draft.bounds.minX + 1) : 0},
        {"sizeY", s.draft.bounds.enabled ? static_cast<int>(s.draft.bounds.maxY - s.draft.bounds.minY + 1) : 0},
        {"sizeZ", s.draft.bounds.enabled ? static_cast<int>(s.draft.bounds.maxZ - s.draft.bounds.minZ + 1) : 0},
        {"hasGather", s.draft.gatherPoint.has_value()},
        {"redCount", static_cast<int>(s.draft.getRolePoints(PointRole::RedSpawn).size())},
        {"blueCount", static_cast<int>(s.draft.getRolePoints(PointRole::BlueSpawn).size())},
        {"ffaCount", static_cast<int>(s.draft.getRolePoints(PointRole::NeutralSpawn).size())},
        {"objectiveCount", static_cast<int>(s.draft.getRolePoints(PointRole::CaptureA).size()
            + s.draft.getRolePoints(PointRole::CaptureB).size()
            + s.draft.getRolePoints(PointRole::CaptureC).size()
            + s.draft.getRolePoints(PointRole::BombSiteA).size()
            + s.draft.getRolePoints(PointRole::BombSiteB).size())},
    };
}

bool SetupSessionManager::begin(Player& op, Session session, std::string& error) {
    auto const uuid = op.getUuid().asString();
    if (!isOpPlayer(op)) return fail(error, "cmd.error.op_required");
    if (isInSetup(uuid) || RoomManager::getInstance().findPlayerRoom(uuid)) return fail(error, "cmd.error.occupied");
    if (std::ranges::any_of(mSessions, [&](auto const& item) { return item.second.draft.id == session.draft.id; })) {
        return fail(error, "cmd.error.room_editing");
    }
    session.name = op.getRealName();
    if (session.draft.bounds.enabled) {
        session.cornerA = Location{session.draft.bounds.dimension, session.draft.bounds.minX, session.draft.bounds.minY, session.draft.bounds.minZ};
        session.cornerB = Location{session.draft.bounds.dimension, session.draft.bounds.maxX, session.draft.bounds.maxY, session.draft.bounds.maxZ};
    }
    auto const it = mSessions.emplace(uuid, std::move(session)).first;
    (void)net::ServerNetGateway::getInstance().sendOpenScreen(op, net::ScreenKind::CloseAll);
    equipSetupHotbar(op);
    refresh(uuid, it->second);
    return true;
}

bool SetupSessionManager::startTemplate(Player& op, std::string id, std::string name,
                                        std::vector<std::string> modes, std::string& error) {
    auto& rooms = RoomManager::getInstance();
    if (!arena_detail::isTemplateId(id) || id.size() > 64 || name.empty() || name.size() > 128 || modes.empty()) {
        return fail(error, "cmd.error.failed");
    }
    if (rooms.templates().getTemplate(id)) {
        error = i18n::trf("cmd.game.template.already_exists", id);
        return false;
    }
    if (std::ranges::any_of(mPending, [&](auto const& pending) { return pending.id == id; })) return fail(error, "cmd.error.room_editing");
    Session session;
    session.draft.id = std::move(id);
    session.draft.displayName = std::move(name);
    session.draft.maxPlayers = std::clamp(ConfigManager::getInstance().get().defaults.maxPlayers, 2, 64);
    for (auto const& value : modes) {
        auto const mode = parseGameMode(value);
        if (!mode) return fail(error, "cmd.error.invalid_mode");
        auto const code = toModeCode(*mode);
        if (std::ranges::find(session.modes, code) == session.modes.end()) session.modes.emplace_back(code);
    }
    session.draft.mode = *parseGameMode(session.modes.front());
    return begin(op, std::move(session), error);
}

bool SetupSessionManager::isEditingTemplate(std::string_view id) const {
    return std::ranges::any_of(mSessions, [&](auto const& entry) {
        return entry.second.editSlot && detail::toAsciiLower(entry.second.draft.id) == detail::toAsciiLower(id);
    }) || std::ranges::any_of(mPending, [&](auto const& job) {
        return job.replacing && detail::toAsciiLower(job.id) == detail::toAsciiLower(id);
    });
}

namespace {
bool inEditSlot(ArenaSlot const& slot, BlockLocation const& pos) {
    return pos.dimension == slot.dimensionId && pos.x >= slot.originX && pos.x < slot.originX + slot.sizeX
        && pos.y >= slot.originY && pos.y < slot.originY + slot.sizeY && pos.z >= slot.originZ && pos.z < slot.originZ + slot.sizeZ;
}
} // namespace

bool SetupSessionManager::hasEditReservation(std::string const& uuid) const {
    auto const it = mSessions.find(uuid);
    return it != mSessions.end() && it->second.editSlot.has_value();
}

bool SetupSessionManager::canEditBlock(std::string const& uuid, BlockLocation const& location) const {
    auto const it = mSessions.find(uuid);
    return it != mSessions.end() && it->second.editSlot && it->second.editReady && inEditSlot(*it->second.editSlot, location);
}

bool SetupSessionManager::startEditTemplate(Player& op, std::string const& templateId, std::string& error) {
    auto& rooms = RoomManager::getInstance();
    auto const uuid = op.getUuid().asString();
    if (!isOpPlayer(op)) return fail(error, "cmd.error.op_required");
    if (isInSetup(uuid) || rooms.findPlayerRoom(uuid)) return fail(error, "cmd.error.occupied");
    auto const meta = rooms.templates().getTemplate(templateId);
    auto const path = rooms.templates().sgpkPath(templateId);
    if (!meta || !path) { error = i18n::trf("cmd.game.template.not_found", templateId); return false; }
    if (isEditingTemplate(meta->id)) return fail(error, "cmd.error.room_editing");
    auto const slot = rooms.reserveTemplateEdit(*meta, error);
    if (!slot) return false;

    Session session;
    session.name = op.getRealName();
    session.editSlot = *slot;
    session.maintenance = meta->maintenance;
    session.modes = meta->supportedModes;
    auto& draft = session.draft;
    draft.id = meta->id;
    draft.displayName = meta->displayName;
    draft.maxPlayers = meta->maxPlayers;
    draft.mode = *parseGameMode(session.modes.front());
    draft.rules.allowExplosionDestroy = meta->allowExplosionDestroy;
    draft.rules.allowGlassBreak = meta->allowGlassBreak;
    auto point = [&](TemplatePoint const& p) {
        return Location{slot->dimensionId, static_cast<float>(slot->originX) + p.x,
            static_cast<float>(slot->originY) + p.y, static_cast<float>(slot->originZ) + p.z, p.yaw, p.pitch};
    };
    session.cornerA = point({0, 0, 0, 0, 0});
    session.cornerB = point({static_cast<float>(slot->sizeX - 1), static_cast<float>(slot->sizeY - 1),
                             static_cast<float>(slot->sizeZ - 1), 0, 0});
    syncBounds(draft, session.cornerA, session.cornerB);
    draft.gatherPoint = point(meta->gatherRel);
    auto copy = [&](PointRole role, std::vector<TemplatePoint> const& points) {
        auto& out = draft.rolePoints[role];
        for (auto const& p : points) out.push_back(point(p));
    };
    copy(PointRole::RedSpawn, meta->redSpawnsRel);
    copy(PointRole::BlueSpawn, meta->blueSpawnsRel);
    copy(PointRole::NeutralSpawn, meta->ffaSpawnsRel);
    bool const dom = std::ranges::find(session.modes, "dom") != session.modes.end();
    for (std::size_t i = 0; i < meta->objectivePointsRel.size() && i < kCapture.size(); ++i) {
        auto const role = dom || i >= kBomb.size() ? kCapture[i] : kBomb[i];
        draft.rolePoints[role] = {point(meta->objectivePointsRel[i])};
    }
    auto& stored = mSessions.emplace(uuid, std::move(session)).first->second;
    stored.editWorldMayBeModified = std::make_shared<bool>(false);
    stored.editTask = rooms.mapQueue().enqueueEditPlace(*slot, *path, stored.editWorldMayBeModified,
        [slotId = slot->slotId] { return RoomManager::getInstance().slots().markEditWritable(slotId); },
        [this, uuid, reservation = slot->roomId](bool ok, std::string const& message) {
        auto const it = mSessions.find(uuid);
        if (it == mSessions.end() || !it->second.editSlot || it->second.editSlot->roomId != reservation) return;
        auto& live = it->second;
        live.editTask = 0;
        auto level = ll::service::getLevel();
        auto const id = mce::UUID::tryFromString(uuid);
        auto* editor = level && id ? level->getPlayer(*id) : nullptr;
        if (!ok || !editor || !isOpPlayer(*editor)) {
            if (editor && !ok) editor->sendMessage(i18n::trfLocale("setup.edit.failed", i18n::playerLocale(*editor), message));
            onPlayerDisconnect(uuid);
            return;
        }
        live.editReady = true;
        editor->setPlayerGameType(GameType::Creative);
        teleportPlayer(*editor, *live.draft.gatherPoint);
        equipSetupHotbar(*editor);
        refresh(uuid, live);
        editor->sendMessage(i18n::tr("setup.edit.ready", i18n::playerLocale(*editor)));
    });
    if (!stored.editTask) { onPlayerDisconnect(uuid); return fail(error, "setup.edit.unsafe_area"); }
    (void)net::ServerNetGateway::getInstance().sendOpenScreen(op, net::ScreenKind::CloseAll);
    op.sendMessage(i18n::tr("setup.edit.loading", i18n::playerLocale(op)));
    return true;
}

bool SetupSessionManager::startLobby(Player& op, std::string& error) {
    auto const& cfg = ConfigManager::getInstance().get();
    Session session;
    session.lobby = true;
    session.draft.id = "$lobby";
    session.draft.displayName = "大厅";
    session.draft.bounds = cfg.lobbyBounds;
    session.draft.gatherPoint = cfg.globalLobby.configured ? cfg.globalLobby.spawn : playerLocation(op);
    return begin(op, std::move(session), error);
}

bool SetupSessionManager::handleBlockInteract(Player& op, BlockPos const& pos, uint64_t tick) {
    auto const it = mSessions.find(op.getUuid().asString());
    if (it != mSessions.end()) it->second.lastBlockInteractTick = tick;
    return use(op, &pos, tick, false);
}
bool SetupSessionManager::handleBlockAttack(Player& op, BlockPos const& pos, uint64_t tick) {
    return use(op, &pos, tick, true);
}
bool SetupSessionManager::handleSwingAttack(Player& op, uint64_t tick) {
    auto const uuid = op.getUuid().asString();
    auto const it = mSessions.find(uuid);
    if (it == mSessions.end()) return false;
    auto const kind = identifyFunctionalItem(op.getSelectedItem());
    if (kind != FunctionalItemKind::WandBounds) return false;
    auto const hit = raycastTargetedBlock(op);
    if (!hit) return false;
    return use(op, &*hit, tick, true);
}
bool SetupSessionManager::handleItemUse(Player& op, uint64_t tick) {
    auto const uuid = op.getUuid().asString();
    auto const it = mSessions.find(uuid);
    if (it == mSessions.end()) return false;
    // If PlayerInteractBlockEvent already processed this tick with exact BlockPos, do not overwrite it.
    if (it->second.lastBlockInteractTick && *it->second.lastBlockInteractTick == tick) return true;
    auto const hit = raycastTargetedBlock(op);
    return use(op, hit ? &*hit : nullptr, tick, false);
}

bool SetupSessionManager::use(Player& op, BlockPos const* block, uint64_t tick, bool attack) {
    auto const uuid = op.getUuid().asString();
    auto const it = mSessions.find(uuid);
    if (it == mSessions.end()) return false;
    auto& session = it->second;
    if (session.editSlot && !session.editReady) return false;
    auto const kind = identifyFunctionalItem(op.getSelectedItem());
    if (!kind || !specOf(*kind).setupSlot) return false;
    if (!isOpPlayer(op) || (attack && *kind != FunctionalItemKind::WandBounds)) return true;
    if (session.lastUse && tick >= *session.lastUse && tick - *session.lastUse < 3) return true;
    session.lastUse = tick;
    auto const locale = i18n::playerLocale(op);
    auto say = [&](std::string_view key, auto&&... args) { op.sendMessage(i18n::trfLocale(key, locale, args...)); };
    using K = FunctionalItemKind;
    if (*kind == K::SetupUndo || *kind == K::SetupSave) {
        std::string error;
        if (*kind == K::SetupUndo) {
            if (undo(op, error)) say("setup.undo.success");
            else op.sendMessage(error);
        } else {
            if (!save(op, error)) say("setup.save.failed", error);
        }
        return true;
    }
    if (*kind == K::WandBounds) {
        if (!block && !op.isSneaking()) {
            op.sendMessage("§e[选点] §f请将准星对准目标方块：左键锁定角点 A，右键锁定角点 B（或潜行右键以当前脚下方块选点）");
            return true;
        }
        auto const loc = target(op, block, true);
        if (session.editSlot && (!session.editReady || !inEditSlot(*session.editSlot,
            {loc.dimension, static_cast<int>(loc.x), static_cast<int>(loc.y), static_cast<int>(loc.z)}))) return true;
        int const bx = static_cast<int>(std::floor(loc.x));
        int const by = static_cast<int>(std::floor(loc.y));
        int const bz = static_cast<int>(std::floor(loc.z));
        if (attack || !session.cornerA) {
            remember(session);
            session.cornerA = loc;
            if (session.cornerB && session.cornerB->dimension != loc.dimension) session.cornerB.reset();
            syncBounds(session.draft, session.cornerA, session.cornerB);
            if (session.draft.bounds.enabled) {
                int const dx = static_cast<int>(session.draft.bounds.maxX - session.draft.bounds.minX) + 1;
                int const dy = static_cast<int>(session.draft.bounds.maxY - session.draft.bounds.minY) + 1;
                int const dz = static_cast<int>(session.draft.bounds.maxZ - session.draft.bounds.minZ) + 1;
                op.sendMessage(fmt::format("§6[选点] §f已锁定角点 A：({}, {}, {}) [维度 {}] · 当前区域 {}×{}×{}", bx, by, bz, loc.dimension, dx, dy, dz));
            } else {
                op.sendMessage(fmt::format("§6[选点] §f已锁定角点 A：({}, {}, {}) [维度 {}]，请右键目标方块锁定角点 B", bx, by, bz, loc.dimension));
            }
        } else {
            if (session.cornerA->dimension != loc.dimension) { say("setup.bounds.dimension_mismatch"); return true; }
            remember(session);
            session.cornerB = loc;
            syncBounds(session.draft, session.cornerA, session.cornerB);
            int const dx = static_cast<int>(session.draft.bounds.maxX - session.draft.bounds.minX) + 1;
            int const dy = static_cast<int>(session.draft.bounds.maxY - session.draft.bounds.minY) + 1;
            int const dz = static_cast<int>(session.draft.bounds.maxZ - session.draft.bounds.minZ) + 1;
            op.sendMessage(fmt::format("§b[选点] §f已锁定角点 B：({}, {}, {}) [维度 {}] · 选区尺寸 {}×{}×{}", bx, by, bz, loc.dimension, dx, dy, dz));
        }
        refresh(uuid, session);
        return true;
    }
    auto const loc = target(op, block, false);
    if (*kind == K::MarkerGather) {
        remember(session);
        session.draft.gatherPoint = loc;
        say("setup.gather.set");
    } else if (!session.lobby) {
        auto role = *kind == K::MarkerRed ? PointRole::RedSpawn : PointRole::BlueSpawn;
        if (*kind == K::MarkerObjective) {
            std::vector<PointRole> roles;
            if (std::ranges::find(session.modes, "dom") != session.modes.end()) roles.assign(kCapture.begin(), kCapture.end());
            else if (std::ranges::find(session.modes, "snd") != session.modes.end()) roles.assign(kBomb.begin(), kBomb.end());
            if (std::ranges::find(session.modes, "ffa") != session.modes.end()) roles.push_back(PointRole::NeutralSpawn);
            if (roles.empty()) return true;
            if (op.isSneaking() && roles.size() > 1) {
                session.objective = (session.objective + 1) % roles.size();
                say("setup.objective.selected", pointRoleLabel(roles[session.objective]));
                return true;
            }
            role = roles[session.objective];
        }
        auto const isSpawn = role == PointRole::RedSpawn || role == PointRole::BlueSpawn || role == PointRole::NeutralSpawn;
        auto const label = pointRoleLabel(role);
        if (isSpawn && op.isSneaking()) {
            if (session.draft.getRolePoints(role).empty()) { say("setup.spawn.none_to_remove", label); return true; }
            remember(session);
            session.draft.rolePoints[role].pop_back();
            say("setup.spawn.removed", label);
        } else {
            std::string error;
            if (!setPointManual(op, role, loc, error)) op.sendMessage(error);
            else if (isSpawn) say("setup.spawn.added", label, session.draft.getRolePoints(role).size());
            else say("setup.objective.set", label);
        }
    }
    refresh(uuid, session);
    return true;
}

bool SetupSessionManager::setCornerManual(Player& op, int cornerIndex, BlockPos const& pos, std::string& error) {
    auto const uuid = op.getUuid().asString();
    auto const it = mSessions.find(uuid);
    if (!isOpPlayer(op) || it == mSessions.end()) return fail(error, "cmd.error.no_setup");
    auto& session = it->second;
    if (session.editSlot && !canEditBlock(uuid, {static_cast<int>(op.getDimensionId()), pos.x, pos.y, pos.z}))
        return fail(error, "setup.edit.unsafe_area");
    auto const loc = target(op, &pos, true);
    remember(session);
    if (cornerIndex == 1) {
        session.cornerA = loc;
        if (session.cornerB && session.cornerB->dimension != loc.dimension) session.cornerB.reset();
    } else {
        if (session.cornerA && session.cornerA->dimension != loc.dimension) {
            return fail(error, "setup.bounds.dimension_mismatch");
        }
        session.cornerB = loc;
    }
    syncBounds(session.draft, session.cornerA, session.cornerB);
    refresh(uuid, session);
    return true;
}

bool SetupSessionManager::setPointManual(Player& op, PointRole role, Location const& loc, std::string& error) {
    auto const uuid = op.getUuid().asString();
    auto const it = mSessions.find(uuid);
    if (!isOpPlayer(op) || it == mSessions.end()) return fail(error, "cmd.error.no_setup");
    auto& session = it->second;
    if (session.lobby && role != PointRole::Gather) return fail(error, "cmd.error.failed");
    remember(session);
    if (role == PointRole::Gather) session.draft.gatherPoint = loc;
    else if (role == PointRole::RedSpawn || role == PointRole::BlueSpawn || role == PointRole::NeutralSpawn) {
        session.draft.rolePoints[role].push_back(loc);
    } else session.draft.rolePoints[role] = {loc};
    refresh(uuid, session);
    return true;
}

bool SetupSessionManager::undo(Player& op, std::string& error) {
    auto const uuid = op.getUuid().asString();
    auto it = mSessions.find(uuid);
    if (!isOpPlayer(op) || it == mSessions.end()) return fail(error, "cmd.error.no_setup");
    auto& session = it->second;
    if (session.history.empty()) return fail(error, "setup.undo.empty");
    session.draft = std::move(session.history.back().draft);
    session.cornerA = session.history.back().cornerA;
    session.cornerB = session.history.back().cornerB;
    session.history.pop_back();
    refresh(uuid, session);
    return true;
}

bool SetupSessionManager::save(Player& op, std::string& error) {
    auto const uuid = op.getUuid().asString();
    auto const it = mSessions.find(uuid);
    if (!isOpPlayer(op) || it == mSessions.end()) return fail(error, "cmd.error.no_setup");
    auto const& session = it->second;
    if (session.editSlot && !session.editReady) return fail(error, "setup.edit.loading");
    auto const& draft = session.draft;
    auto const& bounds = draft.bounds;
    if (!bounds.enabled) return fail(error, "setup.bounds.missing");
    if (!draft.gatherPoint) {
        error = i18n::trf("setup.validation.missing_point", pointRoleLabel(PointRole::Gather));
        return false;
    }
    // Capture bounds are block-inclusive. Feet positions may legally be fractional on the last block.
    auto containsPoint = [&](Location const& loc) {
        return loc.dimension == bounds.dimension && loc.x >= bounds.minX && loc.x < bounds.maxX + 1
            && loc.y >= bounds.minY && loc.y < bounds.maxY + 1 && loc.z >= bounds.minZ && loc.z < bounds.maxZ + 1;
    };
    if (!containsPoint(*draft.gatherPoint)) {
        error = i18n::trf("setup.validation.outside_bounds", pointRoleLabel(PointRole::Gather));
        return false;
    }
    if (session.lobby) {
        auto& manager = ConfigManager::getInstance();
        auto& cfg = manager.mutableConfig();
        auto const previous = cfg;
        cfg.globalLobby.configured = true;
        cfg.globalLobby.spawn = *draft.gatherPoint;
        cfg.lobbyBounds = bounds;
        if (!manager.save(&error)) { cfg = previous; return false; }
        onPlayerDisconnect(uuid);
        returnToLobby(op);
        op.sendMessage(i18n::tr("cmd.game.lobby.saved", i18n::playerLocale(op)));
        return true;
    }
    auto& rooms = RoomManager::getInstance();
    auto const& pool = rooms.slots().config();
    if (bounds.maxX - bounds.minX + 1 > pool.maxTemplateSpan || bounds.maxZ - bounds.minZ + 1 > pool.maxTemplateSpan) {
        return fail(error, "setup.bounds.protected_overlap");
    }
    ArenaTemplateMeta meta;
    meta.id = draft.id;
    meta.displayName = draft.displayName;
    meta.author = session.name;
    meta.maxPlayers = draft.maxPlayers;
    meta.supportedModes = session.modes;
    meta.allowExplosionDestroy = draft.rules.allowExplosionDestroy;
    meta.allowGlassBreak = draft.rules.allowGlassBreak;
    meta.maintenance = session.maintenance;
    auto relative = [&](Location const& loc) {
        return TemplatePoint{loc.x - bounds.minX, loc.y - bounds.minY, loc.z - bounds.minZ, loc.yaw, loc.pitch};
    };
    meta.gatherRel = relative(*draft.gatherPoint);
    auto copy = [&](PointRole role, auto& output) {
        for (auto const& loc : draft.getRolePoints(role)) {
            if (!containsPoint(loc)) { error = i18n::trf("setup.validation.outside_bounds", pointRoleLabel(role)); return false; }
            output.push_back(relative(loc));
        }
        return true;
    };
    if (!copy(PointRole::RedSpawn, meta.redSpawnsRel) || !copy(PointRole::BlueSpawn, meta.blueSpawnsRel)
        || !copy(PointRole::NeutralSpawn, meta.ffaSpawnsRel)) return false;
    for (size_t i = 0; i < kCapture.size(); ++i) {
        auto role = kCapture[i];
        if (draft.getRolePoints(role).empty() && i < kBomb.size()) role = kBomb[i];
        if (!copy(role, meta.objectivePointsRel)) return false;
    }
    if (static_cast<int>(op.getDimensionId()) != bounds.dimension) return fail(error, "setup.bounds.dimension_mismatch");
    auto captured = TemplateStore::captureWorldRegion(op.getDimensionBlockSource(), bounds, meta, error);
    if (!captured) return false;
    auto& store = rooms.templates();
    auto result = std::async(std::launch::async, [&store, data = std::move(*captured)]() mutable {
        std::string why;
        if (!store.saveCapture(std::move(data), why) && why.empty()) why = "SGPK";
        return why;
    });
    mPending.push_back({uuid, meta.id, std::move(result), session.editSlot.has_value()});
    returnToLobby(op);
    onPlayerDisconnect(uuid);
    return true;
}

bool SetupSessionManager::cancel(Player& op, std::string& error) {
    auto const uuid = op.getUuid().asString();
    if (!isOpPlayer(op) || !isInSetup(uuid)) return fail(error, "cmd.error.no_setup");
    returnToLobby(op);
    onPlayerDisconnect(uuid);
    return true;
}

void SetupSessionManager::tick() {
    auto level = ll::service::getLevel();
    std::erase_if(mPending, [&](auto& job) {
        if (job.result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        std::string error;
        try { error = job.result.get(); } catch (std::exception const& e) { error = e.what(); }
        if (error.empty() && job.replacing) {
            auto& rooms = RoomManager::getInstance();
            rooms.invalidateTemplateCache(job.id);
            if (level) {
                auto const list = rooms.roomListSnapshot();
                level->forEachPlayer(std::function<bool(Player&)>{[&](Player& viewer) {
                    if (!viewer.isSimulatedPlayer()) {
                        (void)net::ServerNetGateway::getInstance().sendRoomState(viewer, net::RoomSyncKind::RoomList, list);
                        rooms.syncLobbySummary(viewer);
                    }
                    return true;
                }});
            }
        }
        if (level) if (auto const uuid = mce::UUID::tryFromString(job.uuid)) if (auto* op = level->getPlayer(*uuid)) {
            auto const locale = i18n::playerLocale(*op);
            op->sendMessage(error.empty() ? i18n::trfLocale("cmd.game.template.saved", locale, job.id)
                                         : i18n::trfLocale("setup.save.failed", locale, error));
        }
        return true;
    });
}

void SetupSessionManager::onPlayerDisconnect(std::string const& uuid) {
    SetupVisualizer::getInstance().clear(uuid);
    auto session = mSessions.extract(uuid);
    if (!session.empty() && session.mapped().editSlot) {
        auto& rooms = RoomManager::getInstance();
        if (session.mapped().editTask) (void)rooms.mapQueue().cancel(session.mapped().editTask);
        rooms.releaseTemplateEdit(*session.mapped().editSlot, session.mapped().editWorldMayBeModified && *session.mapped().editWorldMayBeModified);
    }
}
void SetupSessionManager::clearAll() {
    while (!mSessions.empty()) onPlayerDisconnect(mSessions.begin()->first);
    mPending.clear(); // Join encoding jobs before releasing the owning store.
    SetupVisualizer::getInstance().clearAll();
}
void SetupSessionManager::remember(Session& session) {
    if (session.history.size() == 32) session.history.erase(session.history.begin());
    session.history.push_back({session.draft, session.cornerA, session.cornerB});
}
void SetupSessionManager::refresh(std::string const& uuid, Session const& session) {
    SetupVisualizer::getInstance().refresh(uuid, session.name, session.draft, session.cornerA, session.cornerB);
}
} // namespace gamemod_tacz
