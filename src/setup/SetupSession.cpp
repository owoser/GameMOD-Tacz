#include "setup/SetupSession.h"

#include "armory/TaczNbtCodec.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "setup/SetupVisualizer.h"
#include "storage/PlayerSnapshotStore.h"
#include "ui/UiRouter.h"

#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace gamemod_tacz {
namespace {

constexpr std::string_view kToolGatherAuto = "setup_gather_auto";
constexpr std::string_view kToolRedSpawn   = "setup_red_spawn";
constexpr std::string_view kToolBlueSpawn  = "setup_blue_spawn";
constexpr std::string_view kToolGatherOnly = "setup_gather_only";
constexpr std::string_view kToolBounds     = "setup_bounds";
constexpr std::string_view kToolUndo       = "setup_undo";
constexpr std::string_view kToolParams     = "setup_params";

Location buildTargetLocation(Player const& op, std::optional<BlockPos> clickedBlock) {
    Location loc = PlayerSnapshotStore::getPlayerLocation(op);
    if (clickedBlock.has_value()) {
        loc.x = static_cast<float>(clickedBlock->x) + 0.5f;
        loc.y = static_cast<float>(clickedBlock->y) + 1.0f;
        loc.z = static_cast<float>(clickedBlock->z) + 0.5f;
    }
    return loc;
}

bool removeNearestPoint(std::vector<Location>& points, Location const& ref, float maxDist, Location& outRemoved) {
    if (points.empty()) return false;
    float  bestDist = maxDist;
    size_t bestIdx  = std::numeric_limits<size_t>::max();
    for (size_t i = 0; i < points.size(); ++i) {
        float const d = points[i].distanceTo(ref);
        if (d <= bestDist) {
            bestDist = d;
            bestIdx  = i;
        }
    }
    if (bestIdx == std::numeric_limits<size_t>::max()) return false;
    outRemoved = points[bestIdx];
    points.erase(points.begin() + static_cast<std::ptrdiff_t>(bestIdx));
    return true;
}

std::string formatLocBrief(Location const& loc) {
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "Dim%d (%.1f, %.1f, %.1f) yaw=%.0f", loc.dimension, loc.x, loc.y, loc.z, loc.yaw);
    return std::string(buf);
}

} // namespace

SetupSessionManager& SetupSessionManager::getInstance() {
    static SetupSessionManager instance;
    return instance;
}

bool SetupSessionManager::isInSetup(std::string const& opUuid) const { return mSessions.contains(opUuid); }

bool SetupSessionManager::isRoomBeingEdited(std::string const& roomId) const {
    for (auto const& [uuid, sess] : mSessions) {
        if (sess.draft.id == roomId) return true;
    }
    return false;
}

std::optional<RoomConfig> SetupSessionManager::getDraft(std::string const& opUuid) const {
    auto it = mSessions.find(opUuid);
    if (it == mSessions.end()) return std::nullopt;
    return it->second.draft;
}

bool SetupSessionManager::startNew(
    Player&            op,
    GameModeType       mode,
    std::string const& roomName,
    int                maxPlayers,
    int                minPlayers,
    int                countdownSec,
    int                waitTimeoutSec,
    std::string&       outError
) {
    outError.clear();
    if (roomName.empty()) {
        outError = "房间名称不能为空";
        return false;
    }
    if (!validateRoomParams(mode, maxPlayers, minPlayers, countdownSec, waitTimeoutSec, outError)) {
        return false;
    }

    auto const opUuid = op.getUuid().asString();
    if (mSessions.contains(opUuid)) {
        outError = "你已经在选点模式中，请先输入 /game save 保存或 /game cancel 取消";
        return false;
    }

    if (!PlayerSnapshotStore::getInstance().captureAndSave(op, "setup", roomName, outError)) {
        return false;
    }

    auto const& defs = ConfigManager::getInstance().get().defaults;

    SetupDraftSession sess{};
    sess.opUuid                          = opUuid;
    sess.opName                          = op.getRealName();
    sess.isEditingExisting               = false;
    sess.draft.id                        = roomName;
    sess.draft.displayName               = roomName;
    sess.draft.mode                      = mode;
    sess.draft.maxPlayers                = maxPlayers;
    sess.draft.minPlayers                = minPlayers;
    sess.draft.countdownSec              = countdownSec;
    sess.draft.waitTimeoutSec            = waitTimeoutSec;
    sess.draft.enabled                   = true;
    sess.draft.rules.targetScore         = defs.targetScore;
    sess.draft.rules.matchDurationSec    = defs.matchDurationSec;
    sess.draft.rules.endingDurationSec   = defs.endingDurationSec;
    sess.draft.rules.respawnDelaySec     = defs.respawnDelaySec;
    sess.draft.rules.spawnProtectionSec  = defs.spawnProtectionSec;
    sess.draft.rules.regenDelaySec       = defs.regenDelaySec;
    sess.draft.rules.regenHpPerSec       = defs.regenHpPerSec;
    sess.draft.rules.friendlyFire        = defs.friendlyFire;
    sess.draft.rules.allowJoinInProgress = defs.allowJoinInProgress;
    sess.draft.rules.enforceTeamBalance  = defs.enforceTeamBalance;

    mSessions[opUuid] = std::move(sess);
    equipSetupToolbar(op);

    op.sendMessage("§a[GameMOD] §f已进入房间 §e" + roomName + " §f的选点模式！");
    op.sendMessage("§7- 槽0 §e木棍§7: 点击依次设 集结区 -> 红队点 -> 蓝队点");
    op.sendMessage("§7- 槽1 §c红染料§7 / 槽2 §9蓝染料§7: 追加多复活点 (潜行+右键删除附近点)");
    op.sendMessage("§7- 槽3 §b信标§7: 重设集结区 | 槽4 §6木斧§7: 框选边界 | 槽7 §c撤回§7 | 槽8 §a参数表单");
    op.sendMessage("§7- 完成后输入 §e/game save §7保存上线，或 §e/game cancel §7放弃。");
    return true;
}

bool SetupSessionManager::startEdit(Player& op, RoomConfig const& existing, std::string& outError) {
    outError.clear();
    auto const opUuid = op.getUuid().asString();
    if (mSessions.contains(opUuid)) {
        outError = "你已经在选点模式中，请先 /game save 或 /game cancel";
        return false;
    }

    if (!PlayerSnapshotStore::getInstance().captureAndSave(op, "setup", existing.id, outError)) {
        return false;
    }

    SetupDraftSession sess{};
    sess.opUuid            = opUuid;
    sess.opName            = op.getRealName();
    sess.isEditingExisting = true;
    sess.draft             = existing;

    auto& stored = (mSessions[opUuid] = std::move(sess));
    equipSetupToolbar(op);
    refreshVisuals(stored);

    op.sendMessage("§a[GameMOD] §f已加载房间 §e" + existing.displayName + " §f进入编辑模式，原有点位已显示为 3D 标记。");
    return true;
}

void SetupSessionManager::equipSetupToolbar(Player& op) const {
    PlayerSnapshotStore::clearPlayerInventory(op);
    auto& inv = op.getInventory();

    std::string const key(TaczNbtCodec::kActionTagKey);
    inv.setItem(
        0,
        TaczNbtCodec::createTaggedUtilityItem(
            "minecraft:stick",
            "§e选点木棍 §7(集结区→红队→蓝队)",
            {"§7右键方块或空气依次设置：", "§e1.集结区 §7-> §c2.红队点 §7-> §93.蓝队点"},
            key,
            std::string(kToolGatherAuto),
            true
        )
    );
    inv.setItem(
        1,
        TaczNbtCodec::createTaggedUtilityItem(
            "minecraft:red_dye",
            "§c红队出生点工具",
            {"§7右键: 追加红队复活点", "§7潜行+右键: 删除 2.5 格内红队点"},
            key,
            std::string(kToolRedSpawn),
            true
        )
    );
    inv.setItem(
        2,
        TaczNbtCodec::createTaggedUtilityItem(
            "minecraft:blue_dye",
            "§9蓝队出生点工具",
            {"§7右键: 追加蓝队复活点", "§7潜行+右键: 删除 2.5 格内蓝队点"},
            key,
            std::string(kToolBlueSpawn),
            true
        )
    );
    inv.setItem(
        3,
        TaczNbtCodec::createTaggedUtilityItem(
            "minecraft:beacon",
            "§b重设集结区传送点",
            {"§7右键设置/覆盖当前集结区坐标与朝向"},
            key,
            std::string(kToolGatherOnly),
            true
        )
    );
    inv.setItem(
        4,
        TaczNbtCodec::createTaggedUtilityItem(
            "minecraft:wooden_axe",
            "§6战场边界框选工具 (可选)",
            {"§7右键第 1 次选角点 1，右键第 2 次选角点 2"},
            key,
            std::string(kToolBounds),
            true
        )
    );
    inv.setItem(
        7,
        TaczNbtCodec::createTaggedUtilityItem(
            "minecraft:barrier",
            "§c撤销上一步选点",
            {"§7右键撤回最近一次点位改动"},
            key,
            std::string(kToolUndo),
            true
        )
    );
    inv.setItem(
        8,
        TaczNbtCodec::createTaggedUtilityItem(
            "minecraft:emerald",
            "§a编辑房间参数 (CustomForm)",
            {"§7右键打开房间参数设置表单", "§7输入 /game save 完成保存"},
            key,
            std::string(kToolParams),
            true
        )
    );
    op.refreshInventory();
}

bool SetupSessionManager::handleBlockInteract(Player& op, BlockPos const& blockPos, uint64_t currentTick) {
    auto const opUuid = op.getUuid().asString();
    if (!mSessions.contains(opUuid)) return false;

    auto const& held = op.getSelectedItem();
    auto const  tag  = TaczNbtCodec::readCustomTag(held, std::string(TaczNbtCodec::kActionTagKey));
    if (!tag) return false;

    return handleToolAction(op, *tag, blockPos, currentTick);
}

bool SetupSessionManager::handleItemUse(Player& op, uint64_t currentTick) {
    auto const opUuid = op.getUuid().asString();
    if (!mSessions.contains(opUuid)) return false;

    auto const& held = op.getSelectedItem();
    auto const  tag  = TaczNbtCodec::readCustomTag(held, std::string(TaczNbtCodec::kActionTagKey));
    if (!tag) return false;

    return handleToolAction(op, *tag, std::nullopt, currentTick);
}

bool SetupSessionManager::handleToolAction(
    Player&                 op,
    std::string const&      action,
    std::optional<BlockPos> clickedBlock,
    uint64_t                currentTick
) {
    auto const opUuid = op.getUuid().asString();
    auto       it     = mSessions.find(opUuid);
    if (it == mSessions.end()) return false;
    auto& sess = it->second;

    if (sess.lastToolUseTick != 0 && currentTick >= sess.lastToolUseTick && (currentTick - sess.lastToolUseTick) < 3) {
        return true;
    }
    sess.lastToolUseTick = currentTick;

    Location const target   = buildTargetLocation(op, clickedBlock);
    bool const     sneaking = op.isSneaking();

    if (action == kToolGatherAuto) {
        pushUndo(sess);
        if (!sess.draft.gatherPoint.has_value()) {
            sess.draft.gatherPoint = target;
            op.sendMessage("§e[选点] §f已设置 §e集结区传送点§f: " + formatLocBrief(target));
            op.sendMessage("§7下一步：再次点击设置 §c红队出生点§7，或切换槽1/槽2批量添加多复活点。");
        } else if (sess.draft.getRolePoints(PointRole::RedSpawn).empty()) {
            sess.draft.rolePoints[PointRole::RedSpawn].push_back(target);
            op.sendMessage("§e[选点] §f已设置 §c红队出生点 #1§f: " + formatLocBrief(target));
            op.sendMessage("§7下一步：再次点击设置 §9蓝队出生点§7。");
        } else if (sess.draft.getRolePoints(PointRole::BlueSpawn).empty()) {
            sess.draft.rolePoints[PointRole::BlueSpawn].push_back(target);
            op.sendMessage("§e[选点] §f已设置 §9蓝队出生点 #1§f: " + formatLocBrief(target));
            op.sendMessage("§a基础点位已齐全！可继续用槽1/槽2追加复活点，或输入 §e/game save §a保存上线。");
        } else {
            sess.draft.gatherPoint = target;
            op.sendMessage("§e[选点] §f已更新 §e集结区传送点§f: " + formatLocBrief(target));
        }
        refreshVisuals(sess);
        return true;
    }

    if (action == kToolGatherOnly) {
        pushUndo(sess);
        sess.draft.gatherPoint = target;
        op.sendMessage("§e[选点] §f已设置 §e集结区传送点§f: " + formatLocBrief(target));
        refreshVisuals(sess);
        return true;
    }

    if (action == kToolRedSpawn) {
        auto& list = sess.draft.rolePoints[PointRole::RedSpawn];
        if (sneaking) {
            Location removed{};
            pushUndo(sess);
            if (removeNearestPoint(list, target, 2.5f, removed)) {
                op.sendMessage("§c[选点] §f已移除附近红队出生点: " + formatLocBrief(removed)
                               + " §7(剩余 " + std::to_string(list.size()) + " 个)");
            } else {
                sess.undoStack.pop_back();
                op.sendMessage("§7[选点] 2.5 格内未找到红队出生点。");
            }
        } else {
            pushUndo(sess);
            list.push_back(target);
            op.sendMessage("§c[选点] §f已追加 §c红队出生点 #" + std::to_string(list.size()) + "§f: " + formatLocBrief(target));
        }
        refreshVisuals(sess);
        return true;
    }

    if (action == kToolBlueSpawn) {
        auto& list = sess.draft.rolePoints[PointRole::BlueSpawn];
        if (sneaking) {
            Location removed{};
            pushUndo(sess);
            if (removeNearestPoint(list, target, 2.5f, removed)) {
                op.sendMessage("§9[选点] §f已移除附近蓝队出生点: " + formatLocBrief(removed)
                               + " §7(剩余 " + std::to_string(list.size()) + " 个)");
            } else {
                sess.undoStack.pop_back();
                op.sendMessage("§7[选点] 2.5 格内未找到蓝队出生点。");
            }
        } else {
            pushUndo(sess);
            list.push_back(target);
            op.sendMessage("§9[选点] §f已追加 §9蓝队出生点 #" + std::to_string(list.size()) + "§f: " + formatLocBrief(target));
        }
        refreshVisuals(sess);
        return true;
    }

    if (action == kToolBounds) {
        if (!sess.pendingBoundsCorner1.has_value()) {
            sess.pendingBoundsCorner1 = target;
            op.sendMessage("§6[选点] §f已选定战场边界角点 1: " + formatLocBrief(target) + " §7(再次右键选定角点 2)");
        } else {
            Location const c1 = *sess.pendingBoundsCorner1;
            if (c1.dimension != target.dimension) {
                op.sendMessage("§c[选点] 边界两个角点必须在同一维度！已重置角点 1。");
                sess.pendingBoundsCorner1 = target;
                return true;
            }
            pushUndo(sess);
            sess.draft.bounds.enabled   = true;
            sess.draft.bounds.dimension = c1.dimension;
            sess.draft.bounds.minX      = c1.x;
            sess.draft.bounds.minY      = c1.y;
            sess.draft.bounds.minZ      = c1.z;
            sess.draft.bounds.maxX      = target.x;
            sess.draft.bounds.maxY      = target.y;
            sess.draft.bounds.maxZ      = target.z;
            sess.draft.bounds.normalize();
            sess.pendingBoundsCorner1.reset();
            op.sendMessage("§6[选点] §f战场边界已设置 (Dim" + std::to_string(sess.draft.bounds.dimension) + ")");
            refreshVisuals(sess);
        }
        return true;
    }

    if (action == kToolUndo) {
        std::string err;
        if (undo(op, err)) {
            op.sendMessage("§a[选点] §f已撤销上一步操作。");
        } else {
            op.sendMessage("§7[选点] " + err);
        }
        return true;
    }

    if (action == kToolParams) {
        RoomParamsEditVm vm{};
        vm.roomId              = sess.draft.id;
        vm.displayName         = sess.draft.displayName;
        vm.maxPlayers          = sess.draft.maxPlayers;
        vm.minPlayers          = sess.draft.minPlayers;
        vm.countdownSec        = sess.draft.countdownSec;
        vm.waitTimeoutSec      = sess.draft.waitTimeoutSec;
        vm.targetScore         = sess.draft.rules.targetScore;
        vm.matchDurationSec    = sess.draft.rules.matchDurationSec;
        vm.respawnDelaySec     = sess.draft.rules.respawnDelaySec;
        vm.friendlyFire        = sess.draft.rules.friendlyFire;
        vm.allowJoinInProgress = sess.draft.rules.allowJoinInProgress;
        vm.enforceTeamBalance  = sess.draft.rules.enforceTeamBalance;
        UiRouter::getInstance().showRoomParamsForm(op, vm);
        return true;
    }

    return false;
}

bool SetupSessionManager::setPointManual(Player& op, PointRole role, Location const& loc, std::string& outError) {
    outError.clear();
    auto const opUuid = op.getUuid().asString();
    auto       it     = mSessions.find(opUuid);
    if (it == mSessions.end()) {
        outError = "当前未处于选点模式，请先执行 /game new 或 /game edit";
        return false;
    }
    auto& sess = it->second;
    pushUndo(sess);
    if (role == PointRole::Gather) {
        sess.draft.gatherPoint = loc;
    } else {
        sess.draft.rolePoints[role].push_back(loc);
    }
    refreshVisuals(sess);
    return true;
}

bool SetupSessionManager::undo(Player& op, std::string& outError) {
    outError.clear();
    auto const opUuid = op.getUuid().asString();
    auto       it     = mSessions.find(opUuid);
    if (it == mSessions.end()) {
        outError = "当前未处于选点模式";
        return false;
    }
    auto& sess = it->second;
    if (sess.undoStack.empty()) {
        outError = "没有可撤销的操作";
        return false;
    }
    sess.draft = std::move(sess.undoStack.back());
    sess.undoStack.pop_back();
    refreshVisuals(sess);
    return true;
}

bool SetupSessionManager::applyParamsEdit(Player& op, RoomParamsEditVm const& vm, std::string& outError) {
    outError.clear();
    auto const opUuid = op.getUuid().asString();
    auto       it     = mSessions.find(opUuid);
    if (it == mSessions.end()) {
        outError = "当前未处于选点模式";
        return false;
    }
    auto& sess = it->second;
    if (!validateRoomParams(sess.draft.mode, vm.maxPlayers, vm.minPlayers, vm.countdownSec, vm.waitTimeoutSec, outError)) {
        return false;
    }
    pushUndo(sess);
    if (!vm.displayName.empty()) {
        sess.draft.displayName = vm.displayName;
    }
    sess.draft.maxPlayers                = vm.maxPlayers;
    sess.draft.minPlayers                = vm.minPlayers;
    sess.draft.countdownSec              = vm.countdownSec;
    sess.draft.waitTimeoutSec            = vm.waitTimeoutSec;
    sess.draft.rules.targetScore         = std::max(1, vm.targetScore);
    sess.draft.rules.matchDurationSec    = std::max(30, vm.matchDurationSec);
    sess.draft.rules.respawnDelaySec     = std::clamp(vm.respawnDelaySec, 1, 30);
    sess.draft.rules.friendlyFire        = vm.friendlyFire;
    sess.draft.rules.allowJoinInProgress = vm.allowJoinInProgress;
    sess.draft.rules.enforceTeamBalance  = vm.enforceTeamBalance;
    refreshVisuals(sess);
    return true;
}

bool SetupSessionManager::save(
    Player&                                                     op,
    std::function<bool(RoomConfig const&, std::string&)> const& commitRoom,
    std::string&                                                outError,
    std::vector<std::string>&                                   outWarnings
) {
    outError.clear();
    outWarnings.clear();
    auto const opUuid = op.getUuid().asString();
    auto       it     = mSessions.find(opUuid);
    if (it == mSessions.end()) {
        outError = "你当前不在选点模式中";
        return false;
    }

    auto const& draft = it->second.draft;
    if (!validateRoomParams(
            draft.mode,
            draft.maxPlayers,
            draft.minPlayers,
            draft.countdownSec,
            draft.waitTimeoutSec,
            outError
        )) {
        return false;
    }
    if (!validateRoomPoints(draft, outError, outWarnings)) {
        return false;
    }

    if (commitRoom && !commitRoom(draft, outError)) {
        return false;
    }

    SetupVisualizer::getInstance().clear(opUuid);
    mSessions.erase(it);

    std::string restoreErr;
    if (!PlayerSnapshotStore::getInstance().restoreSnapshot(
            op, false, ConfigManager::getInstance().get().globalLobby, restoreErr
        )) {
        logger().error("选点结束时恢复玩家 {} 的背包失败: {}", op.getRealName(), restoreErr);
        op.sendMessage("§c[GameMOD] 选点已结束，但背包恢复失败。请重新登录，若仍失败请联系管理员。");
    }
    return true;
}

bool SetupSessionManager::cancel(Player& op, std::string& outError) {
    outError.clear();
    auto const opUuid = op.getUuid().asString();
    auto       it     = mSessions.find(opUuid);
    if (it == mSessions.end()) {
        outError = "你当前不在选点模式中";
        return false;
    }

    SetupVisualizer::getInstance().clear(opUuid);
    mSessions.erase(it);

    std::string restoreErr;
    if (!PlayerSnapshotStore::getInstance().restoreSnapshot(
            op, false, ConfigManager::getInstance().get().globalLobby, restoreErr
        )) {
        logger().error("选点结束时恢复玩家 {} 的背包失败: {}", op.getRealName(), restoreErr);
        op.sendMessage("§c[GameMOD] 选点已结束，但背包恢复失败。请重新登录，若仍失败请联系管理员。");
    }
    return true;
}

void SetupSessionManager::onPlayerDisconnect(std::string const& opUuid) {
    SetupVisualizer::getInstance().clear(opUuid);
    mSessions.erase(opUuid);
}

void SetupSessionManager::clearAll() {
    SetupVisualizer::getInstance().clearAll();
    mSessions.clear();
}

void SetupSessionManager::pushUndo(SetupDraftSession& sess) {
    if (sess.undoStack.size() >= 32) {
        sess.undoStack.erase(sess.undoStack.begin());
    }
    sess.undoStack.push_back(sess.draft);
}

void SetupSessionManager::refreshVisuals(SetupDraftSession const& sess) {
    SetupVisualizer::getInstance().refresh(sess.opUuid, sess.opName, sess.draft);
}

} // namespace gamemod_tacz
