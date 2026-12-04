#include "setup/SetupSession.h"

#include "armory/TaczNbtCodec.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "room/RoomManager.h"
#include "setup/SetupVisualizer.h"
#include "storage/PlayerSnapshotStore.h"
#include "ui/UiRouter.h"

#include "ll/api/form/CustomForm.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/Level.h"

#include <array>
#include <charconv>
#include <cstdio>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

namespace gamemod_tacz {
namespace {

constexpr std::string_view kToolGatherAuto = "setup_gather_auto";
constexpr std::string_view kToolRedSpawn   = "setup_red_spawn";
constexpr std::string_view kToolBlueSpawn  = "setup_blue_spawn";
constexpr std::string_view kToolGatherOnly = "setup_gather_only";
constexpr std::string_view kToolBounds     = "setup_bounds";
constexpr std::string_view kToolExtension  = "setup_extension";
constexpr std::string_view kToolUndo       = "setup_undo";
constexpr std::string_view kToolParams     = "setup_params";
constexpr float            kRemoveRadius   = 2.5f;

constexpr std::array kDomObjectives{PointRole::CaptureA, PointRole::CaptureB, PointRole::CaptureC};
constexpr std::array kSndObjectives{PointRole::BombSiteA, PointRole::BombSiteB};

std::span<PointRole const> modeObjectives(GameModeType mode) {
    if (mode == GameModeType::Domination) return kDomObjectives;
    if (mode == GameModeType::SearchAndDestroy) return kSndObjectives;
    return {};
}

bool isObjective(PointRole role) {
    return role == PointRole::CaptureA || role == PointRole::CaptureB || role == PointRole::CaptureC
        || role == PointRole::BombSiteA || role == PointRole::BombSiteB;
}

Location buildTargetLocation(Player const& op, BlockPos const* clickedBlock) {
    Location loc = PlayerSnapshotStore::getPlayerLocation(op);
    if (clickedBlock) {
        loc.x = static_cast<float>(clickedBlock->x) + 0.5f;
        loc.y = static_cast<float>(clickedBlock->y) + 1.0f;
        loc.z = static_cast<float>(clickedBlock->z) + 0.5f;
    }
    return loc;
}

std::optional<std::size_t> nearestPoint(std::vector<Location> const& points, Location const& ref) {
    float bestDist = kRemoveRadius * kRemoveRadius;
    std::optional<std::size_t> bestIndex;
    for (std::size_t i = 0; i < points.size(); ++i) {
        float const distance = points[i].distanceSqTo(ref);
        if (distance <= bestDist) {
            bestDist = distance;
            bestIndex = i;
        }
    }
    return bestIndex;
}

std::string_view trimField(std::string_view text) {
    constexpr std::string_view spaces = " \t\r\n";
    auto const start = text.find_first_not_of(spaces);
    if (start == std::string_view::npos) return {};
    return text.substr(start, text.find_last_not_of(spaces) - start + 1);
}

struct RoomIntField {
    char const* key;
    char const* label;
    int RoomParamsEditVm::* value;
};

constexpr std::array kRoomIntFields{
    RoomIntField{"maxPlayers", "最大人数", &RoomParamsEditVm::maxPlayers},
    RoomIntField{"minPlayers", "最小开局人数", &RoomParamsEditVm::minPlayers},
    RoomIntField{"countdownSec", "开局倒计时（秒）", &RoomParamsEditVm::countdownSec},
    RoomIntField{"waitTimeoutSec", "等待超时（秒）", &RoomParamsEditVm::waitTimeoutSec},
    RoomIntField{"targetScore", "目标分数（0 = 不限）", &RoomParamsEditVm::targetScore},
    RoomIntField{"matchDurationSec", "对局时长（秒，0 = 不限）", &RoomParamsEditVm::matchDurationSec},
    RoomIntField{"respawnDelaySec", "复活延时（秒）", &RoomParamsEditVm::respawnDelaySec},
};

using FormValues = ll::form::CustomFormResult::value_type;

std::optional<std::string_view> readInput(FormValues const& values, char const* key) {
    auto const it = values.find(key);
    if (it == values.end()) return std::nullopt;
    auto const* text = std::get_if<std::string>(&it->second);
    if (!text) return std::nullopt;
    return trimField(*text);
}

std::optional<bool> readToggle(FormValues const& values, char const* key) {
    auto const it = values.find(key);
    if (it == values.end()) return std::nullopt;
    if (auto const* value = std::get_if<::uint64>(&it->second); value && *value <= 1) return *value == 1;
    if (auto const* value = std::get_if<double>(&it->second); value && (*value == 0.0 || *value == 1.0)) {
        return *value == 1.0;
    }
    return std::nullopt;
}

bool readRoomParams(FormValues const& values, RoomParamsEditVm& params, std::string& error) {
    auto const name = readInput(values, "displayName");
    if (!name || name->empty()) {
        error = "房间显示名不能为空";
        return false;
    }
    params.displayName = *name;
    for (auto const& field : kRoomIntFields) {
        auto const text = readInput(values, field.key);
        if (text && !text->empty()) {
            auto const end = text->data() + text->size();
            auto const [ptr, ec] = std::from_chars(text->data(), end, params.*field.value);
            if (ec == std::errc{} && ptr == end) continue;
        }
        error = std::string(field.label) + "必须是有效整数";
        return false;
    }
    auto const friendlyFire = readToggle(values, "friendlyFire");
    auto const allowJoinInProgress = readToggle(values, "allowJoinInProgress");
    auto const enforceTeamBalance = readToggle(values, "enforceTeamBalance");
    if (!friendlyFire || !allowJoinInProgress || !enforceTeamBalance) {
        error = "房间规则开关数据无效";
        return false;
    }
    params.friendlyFire = *friendlyFire;
    params.allowJoinInProgress = *allowJoinInProgress;
    params.enforceTeamBalance = *enforceTeamBalance;
    return true;
}

void sendToolbarHelp(Player& op, GameModeType mode) {
    if (mode == GameModeType::TeamDeathmatch) {
        op.sendMessage("§7- 槽0 §e木棍§7: 依次点选集结区、红队和蓝队出生点");
    } else {
        op.sendMessage("§7- 槽0 §e木棍§7: 点选集结区");
    }
    if (isTeamMode(mode)) {
        op.sendMessage("§7- 槽1 §c红染料§7 / 槽2 §9蓝染料§7: 右键追加，潜行右键删除 2.5 格内最近出生点");
    }
    if (!modeObjectives(mode).empty()) {
        op.sendMessage("§7- 槽4 §d目标工具§7: 右键设置当前点（初始 A），潜行右键切换目标");
    } else if (mode == GameModeType::FreeForAll) {
        op.sendMessage("§7- 槽4 §a中立出生点工具§7: 右键追加，潜行右键删除 2.5 格内最近出生点");
    }
    op.sendMessage("§7- 槽3 §6木斧§7: 两次右键框选边界 | 槽5 §b信标§7: 重设集结区 | 槽7 §c撤销§7 | 槽8 §a设置并保存");
    op.sendMessage("§7- 可输入 §e/game save §7保存，或 §e/game cancel §7放弃。");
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
    sess.draft.rules.targetScore         = mode == GameModeType::SearchAndDestroy ? 4 : defs.targetScore;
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
    equipSetupToolbar(op, mode);

    op.sendMessage("§a[GameMOD] §f已进入房间 §e" + roomName + " §f的选点模式！");
    sendToolbarHelp(op, mode);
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
    equipSetupToolbar(op, stored.draft.mode);
    refreshVisuals(stored);

    op.sendMessage("§a[GameMOD] §f已加载房间 §e" + existing.displayName + " §f进入编辑模式，原有点位已显示为 3D 标记。");
    sendToolbarHelp(op, stored.draft.mode);
    return true;
}

void SetupSessionManager::equipSetupToolbar(Player& op, GameModeType mode) const {
    PlayerSnapshotStore::clearPlayerInventory(op);
    auto& inv = op.getInventory();
    auto const put = [&](int slot, std::string_view item, std::string_view title,
                         std::vector<std::string> const& lore, std::string_view action) {
        inv.setItem(slot, TaczNbtCodec::createTaggedUtilityItem(
            std::string(item), std::string(title), lore, std::string(TaczNbtCodec::kActionTagKey), std::string(action), true
        ));
    };

    if (mode == GameModeType::TeamDeathmatch) {
        put(0, "minecraft:stick", "§e选点木棍 §7(集结区→红队→蓝队)",
            {"§7右键方块或空气依次设置：", "§e1.集结区 §7-> §c2.红队点 §7-> §93.蓝队点"}, kToolGatherAuto);
    } else {
        put(0, "minecraft:stick", "§e集结区选点木棍", {"§7右键设置集结区坐标与朝向"}, kToolGatherOnly);
    }
    if (isTeamMode(mode)) {
        put(1, "minecraft:red_dye", "§c红队出生点工具",
            {"§7右键: 追加红队复活点", "§7潜行右键: 删除 2.5 格内最近红队点"}, kToolRedSpawn);
        put(2, "minecraft:blue_dye", "§9蓝队出生点工具",
            {"§7右键: 追加蓝队复活点", "§7潜行右键: 删除 2.5 格内最近蓝队点"}, kToolBlueSpawn);
    }
    put(3, "minecraft:wooden_axe", "§6战场边界框选工具 (可选)",
        {"§7右键第 1 次选角点 1，右键第 2 次选角点 2"}, kToolBounds);
    if (mode == GameModeType::Domination) {
        put(4, "minecraft:blaze_rod", "§d据点标记工具 A/B/C",
            {"§7右键设置或覆盖当前据点（初始 A）", "§7潜行右键循环 A → B → C"}, kToolExtension);
    } else if (mode == GameModeType::SearchAndDestroy) {
        put(4, "minecraft:blaze_rod", "§6爆破点标记工具 A/B",
            {"§7右键设置或覆盖当前爆破点（初始 A）", "§7潜行右键切换 A / B"}, kToolExtension);
    } else if (mode == GameModeType::FreeForAll) {
        put(4, "minecraft:lime_dye", "§a中立出生点工具",
            {"§7右键: 追加中立复活点", "§7潜行右键: 删除 2.5 格内最近中立点"}, kToolExtension);
    }
    put(5, "minecraft:beacon", "§b重设集结区传送点", {"§7右键设置或覆盖当前集结区坐标与朝向"}, kToolGatherOnly);
    put(7, "minecraft:barrier", "§c撤销上一步编辑", {"§7右键撤回最近一次选点或参数改动"}, kToolUndo);
    put(8, "minecraft:emerald", "§a房间设置并保存",
        {"§7右键打开房间参数表单", "§7提交表单会校验并保存房间"}, kToolParams);
    op.refreshInventory();
}

bool SetupSessionManager::handleBlockInteract(Player& op, BlockPos const& blockPos, uint64_t currentTick) {
    return handleToolAction(op, &blockPos, currentTick);
}

bool SetupSessionManager::handleBlockAttack(Player& op, BlockPos const& blockPos, uint64_t currentTick) {
    return handleToolAction(op, &blockPos, currentTick, true);
}

bool SetupSessionManager::handleItemUse(Player& op, uint64_t currentTick) {
    return handleToolAction(op, nullptr, currentTick);
}

bool SetupSessionManager::handleToolAction(Player& op, BlockPos const* clickedBlock, uint64_t currentTick, bool leftClick) {
    auto const it = mSessions.find(op.getUuid().asString());
    if (it == mSessions.end()) return false;
    auto& sess = it->second;

    static std::string const key(TaczNbtCodec::kActionTagKey);
    auto const tag = TaczNbtCodec::readCustomTag(op.getSelectedItem(), key);
    if (!tag || !tag->starts_with("setup_") || (leftClick && *tag != kToolBounds)) return false;
    if (!op.isOperator()) return true;
    std::string_view const action = *tag;

    if (sess.lastToolUseTick && currentTick >= *sess.lastToolUseTick && currentTick - *sess.lastToolUseTick < 3) {
        return true;
    }
    sess.lastToolUseTick = currentTick;

    Location const target   = buildTargetLocation(op, clickedBlock);
    bool const     sneaking = op.isSneaking();

    if (action == kToolGatherAuto && sess.draft.mode == GameModeType::TeamDeathmatch) {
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

    auto const editSpawn = [&](PointRole role, std::string const& roleName) {
        if (sneaking) {
            auto const index = nearestPoint(sess.draft.getRolePoints(role), target);
            if (!index) {
                op.sendMessage("§7[选点] 2.5 格内未找到 " + roleName + "§7。");
                return;
            }
            pushUndo(sess);
            auto& points = sess.draft.rolePoints.at(role);
            Location const removed = points[*index];
            points.erase(points.begin() + static_cast<std::ptrdiff_t>(*index));
            op.sendMessage("§e[选点] §f已移除 " + roleName + "§f: " + formatLocBrief(removed)
                           + " §7(剩余 " + std::to_string(points.size()) + " 个)");
        } else {
            pushUndo(sess);
            auto& points = sess.draft.rolePoints[role];
            points.push_back(target);
            op.sendMessage("§e[选点] §f已追加 " + roleName + " #" + std::to_string(points.size()) + "§f: "
                           + formatLocBrief(target));
        }
        refreshVisuals(sess);
    };
    if (isTeamMode(sess.draft.mode)) {
        if (action == kToolRedSpawn) {
            editSpawn(PointRole::RedSpawn, "§c红队出生点");
            return true;
        }
        if (action == kToolBlueSpawn) {
            editSpawn(PointRole::BlueSpawn, "§9蓝队出生点");
            return true;
        }
    }

    if (action == kToolExtension) {
        auto const roles = modeObjectives(sess.draft.mode);
        if (!roles.empty()) {
            if (sneaking) sess.objectiveIndex = (sess.objectiveIndex + 1) % roles.size();
            PointRole const role = roles[sess.objectiveIndex];
            std::string const name(pointRoleLabel(role));
            if (sneaking) {
                op.sendMessage("§e[选点] §f当前目标已切换为 §d" + name + "§f，右键设置或覆盖。");
            } else {
                pushUndo(sess);
                sess.draft.rolePoints[role] = {target};
                op.sendMessage("§e[选点] §f已设置 §d" + name + "§f: " + formatLocBrief(target));
                refreshVisuals(sess);
            }
        } else if (sess.draft.mode == GameModeType::FreeForAll) {
            editSpawn(PointRole::NeutralSpawn, "§a中立出生点");
        }
        return true;
    }

    if (action == kToolBounds) {
        if (leftClick || !sess.pendingBoundsCorner1) {
            pushUndo(sess);
            sess.pendingBoundsCorner1 = target;
            op.sendMessage("§6[选点] §f已选定战场边界角点 1: " + formatLocBrief(target) + " §7(右键选定角点 2)");
        } else {
            Location const c1 = *sess.pendingBoundsCorner1;
            if (c1.dimension != target.dimension) {
                op.sendMessage("§c[选点] 边界两角点必须在同一维度。请回到角点 1 的维度，或撤销后重选。");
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
        }
        refreshVisuals(sess);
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
        openSettingsForm(op, sess);
        return true;
    }

    return false;
}

void SetupSessionManager::openSettingsForm(Player& op, SetupDraftSession& sess) {
    // Allocate globally across sessions, not from the session object that can be erased and rebuilt.
    if (++mNextParamsFormToken == 0) ++mNextParamsFormToken;
    uint64_t const token = mNextParamsFormToken;
    sess.paramsFormToken = token;
    RoomParamsEditVm const vm{
        .roomId = sess.draft.id,
        .displayName = sess.draft.displayName,
        .maxPlayers = sess.draft.maxPlayers,
        .minPlayers = sess.draft.minPlayers,
        .countdownSec = sess.draft.countdownSec,
        .waitTimeoutSec = sess.draft.waitTimeoutSec,
        .targetScore = sess.draft.rules.targetScore,
        .matchDurationSec = sess.draft.rules.matchDurationSec,
        .respawnDelaySec = sess.draft.rules.respawnDelaySec,
        .friendlyFire = sess.draft.rules.friendlyFire,
        .allowJoinInProgress = sess.draft.rules.allowJoinInProgress,
        .enforceTeamBalance = sess.draft.rules.enforceTeamBalance,
    };
    auto const uuid = sess.opUuid;
    ll::form::CustomForm form("房间设置 · " + std::string(toModeShortName(sess.draft.mode)) + " · " + vm.roomId);
    form.setSubmitButton("校验并保存");
    form.appendInput("displayName", "房间显示名", "房间显示名", vm.displayName);
    for (auto const& field : kRoomIntFields) {
        char const* label = field.label;
        if (sess.draft.mode == GameModeType::SearchAndDestroy && field.value == &RoomParamsEditVm::targetScore) {
            label = "获胜所需回合数（0 = 不限）";
        }
        form.appendInput(field.key, label, "整数", std::to_string(vm.*field.value));
    }
    form.appendToggle("friendlyFire", "允许友军伤害", vm.friendlyFire);
    form.appendToggle("allowJoinInProgress", "允许中途加入", vm.allowJoinInProgress);
    form.appendToggle("enforceTeamBalance", "启用队伍平衡", vm.enforceTeamBalance);

    UiRouter::getInstance().closeAllUi(op);
    form.sendTo(op, [this, uuid, roomId = vm.roomId, token](
                        Player& sender, ll::form::CustomFormResult const& result, ll::form::FormCancelReason
                    ) {
        auto const responder = sender.getUuid();
        if (responder.asString() != uuid) return;
        // The SDK calls this from form packet dispatch. Resolve the player again once on the server thread.
        ll::thread::ServerThreadExecutor::getDefault().execute([this, uuid, responder, roomId, token, result] {
            auto const it = mSessions.find(uuid);
            if (it == mSessions.end() || it->second.paramsFormToken != token) return;
            auto level = ll::service::getLevel();
            Player* player = level ? level->getPlayer(responder) : nullptr;
            if (!result || !player || !player->isOperator()) {
                it->second.paramsFormToken = 0;
                return;
            }

            // Valid settings remain in the draft if save fails, so missing points can be fixed.
            RoomParamsEditVm updated{};
            updated.roomId = roomId;
            std::string error;
            if (!readRoomParams(*result, updated, error)) {
                it->second.paramsFormToken = 0;
                player->sendMessage("§c[选点] " + error + "。请重新打开槽 8 设置。");
                return;
            }
            if (!applyParamsEdit(*player, updated, error, token)) {
                player->sendMessage("§c[选点] " + error + "。请重新打开槽 8 设置。");
                return;
            }
            std::vector<std::string> warnings;
            if (!save(
                    *player,
                    [](RoomConfig const& config, std::string& why) {
                        return RoomManager::getInstance().commitRoom(config, why);
                    },
                    error,
                    warnings
                )) {
                player->sendMessage("§c[选点] 保存失败：" + error + " §7（参数已留在草稿中，可修正后重试或撤销。）");
                return;
            }
            player->sendMessage("§a[GameMOD] 已保存房间 §e" + roomId);
            for (auto const& warning : warnings) player->sendMessage("§e[提醒] §f" + warning);
        });
    });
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
    } else if (isObjective(role)) {
        sess.draft.rolePoints[role] = {loc};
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
    auto& last = sess.undoStack.back();
    sess.pendingBoundsCorner1 = last.pendingBoundsCorner1;
    sess.draft = std::move(last.draft);
    sess.undoStack.pop_back();
    refreshVisuals(sess);
    return true;
}

bool SetupSessionManager::applyParamsEdit(
    Player& op, RoomParamsEditVm const& vm, std::string& outError, uint64_t formToken
) {
    outError.clear();
    auto const it = mSessions.find(op.getUuid().asString());
    if (!op.isOperator() || it == mSessions.end() || formToken == 0 || it->second.paramsFormToken != formToken
        || it->second.draft.id != vm.roomId) {
        outError = "此选点表单已失效";
        return false;
    }
    auto& sess = it->second;
    sess.paramsFormToken = 0;
    if (!validateRoomParams(sess.draft.mode, vm.maxPlayers, vm.minPlayers, vm.countdownSec, vm.waitTimeoutSec, outError)) {
        return false;
    }
    if (trimField(vm.displayName).empty()) {
        outError = "房间显示名不能为空";
        return false;
    }
    if (vm.targetScore < 0 || vm.matchDurationSec < 0 || (vm.targetScore == 0 && vm.matchDurationSec == 0)
        || vm.respawnDelaySec < 0) {
        outError = "目标分数、对局时长和复活延时不能为负；分数与时间不能同时关闭";
        return false;
    }
    pushUndo(sess);
    sess.draft.displayName               = vm.displayName;
    sess.draft.maxPlayers                = vm.maxPlayers;
    sess.draft.minPlayers                = vm.minPlayers;
    sess.draft.countdownSec              = vm.countdownSec;
    sess.draft.waitTimeoutSec            = vm.waitTimeoutSec;
    sess.draft.rules.targetScore         = vm.targetScore;
    sess.draft.rules.matchDurationSec    = vm.matchDurationSec;
    sess.draft.rules.respawnDelaySec     = vm.respawnDelaySec;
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
    for (PointRole role : modeObjectives(draft.mode)) {
        if (draft.getRolePoints(role).size() > 1) {
            outWarnings.push_back(std::string(pointRoleLabel(role)) + "配置了多个中心；对局仅使用首个。可用槽 4 重设为单点。");
        }
    }

    if (commitRoom && !commitRoom(draft, outError)) {
        return false;
    }

    mSessions.erase(it);
    UiRouter::getInstance().closeAllUi(op);
    SetupVisualizer::getInstance().clear(opUuid);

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

    mSessions.erase(it);
    UiRouter::getInstance().closeAllUi(op);
    SetupVisualizer::getInstance().clear(opUuid);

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
    mSessions.erase(opUuid);
    SetupVisualizer::getInstance().clear(opUuid);
}

void SetupSessionManager::clearAll() {
    mSessions.clear();
    SetupVisualizer::getInstance().clearAll();
}

void SetupSessionManager::pushUndo(SetupDraftSession& sess) {
    if (sess.undoStack.size() >= 32) {
        sess.undoStack.erase(sess.undoStack.begin());
    }
    sess.undoStack.push_back({sess.draft, sess.pendingBoundsCorner1});
}

void SetupSessionManager::refreshVisuals(SetupDraftSession const& sess) {
    SetupVisualizer::getInstance().refresh(sess.opUuid, sess.opName, sess.draft, sess.pendingBoundsCorner1);
}

} // namespace gamemod_tacz
