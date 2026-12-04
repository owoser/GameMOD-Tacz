#include "command/GameCommand.h"

#include "armory/ArmoryManager.h"
#include "armory/GunsmithSandbox.h"
#include "armory/TaczNbtCodec.h"
#include "armory/WeaponProgression.h"
#include "core/Config.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"
#include "storage/PlayerSnapshotStore.h"
#include "ui/DeviceDetector.h"
#include "ui/UiRouter.h"

#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/command/Optional.h"
#include "mc/platform/UUID.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandRawText.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/phys/HitResult.h"

#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gamemod_tacz {
namespace command_detail {

using ll::command::Optional;

// LeviLamina uses PFR to reflect field names; these types must have external linkage.
struct RoomArg { std::string room; };
struct NewRoomArgs {
    std::string mode;
    std::string room;
    Optional<int> maxPlayers;
    Optional<int> minPlayers;
    Optional<int> countdownSec;
    Optional<int> waitTimeoutSec;
};
struct RuleArgs { std::string room, key; CommandRawText value; };
struct UiArgs { std::string style; };
enum class GunsmithAction { save, cancel };
struct GunsmithArgs { GunsmithAction action; };
enum class GunsmithWeapon { primary, secondary };
struct GunsmithEnterArgs { int slot; GunsmithWeapon weapon; };
enum class ForceAction { start, stop };
struct ForceArgs { ForceAction action; std::string room; };
struct IdArg { std::string id; };
struct ArmoryPriceArgs { std::string id; int killPoints; };
struct ArmoryAddArgs {
    std::string category, id, name;
    CommandRawText options;
};
struct ArmoryCategoryArgs { std::string category, slot; };
struct ArmoryListArgs { std::string category; };
struct KitWriteArgs {
    std::string id, name;
    CommandRawText options;
};

} // namespace command_detail

namespace {

using ll::command::CommandHandle;
using namespace command_detail;

GameCommandCallbacks sCallbacks;
bool sRegistered = false;
bool sActive     = false;

RoomManager& rooms() { return RoomManager::getInstance(); }
SetupSessionManager& setup() { return SetupSessionManager::getInstance(); }
GunsmithSandbox& sandbox() { return GunsmithSandbox::getInstance(); }
ArmoryManager& armory() { return ArmoryManager::getInstance(); }

Player* getPlayer(CommandOrigin const& origin) {
    auto* actor = origin.getEntity();
    return actor && actor->isPlayer() ? static_cast<Player*>(actor) : nullptr;
}

bool requireActive(CommandOutput& out) {
    if (sActive) return true;
    out.error("GameMOD 未启用");
    return false;
}

bool requireOperator(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireActive(out)) return false;
    // The root command is available to everyone; the registrar has no per-overload permissions.
    // Also check the live player's permission to reject stale/impersonated command contexts.
    auto const type = origin.getOriginType();
    auto const* player = getPlayer(origin);
    if (origin.getPermissionsLevel() >= CommandPermissionLevel::GameDirectors
        && (player ? player->isOperator()
                   : type == CommandOriginType::DedicatedServer || type == CommandOriginType::DevConsole)) {
        return true;
    }
    out.error("此指令需要 OP 权限");
    return false;
}

Player* requirePlayer(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireActive(out)) return nullptr;
    auto* player = getPlayer(origin);
    if (!player) out.error("此指令只能由游戏内玩家执行");
    return player;
}

bool requireNoSetup(Player const& player, CommandOutput& out) {
    if (!setup().isInSetup(player.getUuid().asString())) return true;
    out.error("你正在编辑房间；请先使用 /game save 或 /game cancel");
    return false;
}

bool requireUnoccupied(Player const& player, CommandOutput& out) {
    if (!requireNoSetup(player, out)) return false;
    auto const uuid = player.getUuid().asString();
    if (rooms().findPlayerRoom(uuid) || sandbox().isInSandbox(uuid)
        || PlayerSnapshotStore::getInstance().hasActiveSnapshot(uuid)) {
        out.error("请先退出房间或改枪沙盒，并还原背包后再执行");
        return false;
    }
    return true;
}

bool requireRoomNotEditing(std::string const& room, CommandOutput& out) {
    if (!setup().isRoomBeingEdited(room)) return true;
    out.error("该房间正在编辑，操作已取消");
    return false;
}

bool requireNoSandbox(Player const& player, CommandOutput& out) {
    if (!sandbox().isInSandbox(player.getUuid().asString())) return true;
    out.error("你正在改枪沙盒中，无法执行此操作");
    return false;
}

void respond(CommandOutput& out, bool success, std::string const& error, std::string_view message) {
    if (success) out.success(message);
    else out.error(error.empty() ? std::string_view{"操作失败"} : std::string_view{error});
}

bool openUi(std::function<void(Player&)> const& callback, Player& player, CommandOutput& out) {
    if (!callback) {
        out.error("界面暂不可用");
        return false;
    }
    callback(player);
    return true;
}

bool isWaiting(RoomState state) {
    return state == RoomState::Waiting || state == RoomState::Preparing;
}

void showMenu(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out) || !requireNoSandbox(*player, out)) return;
    if (openUi(sCallbacks.openMenu, *player, out)) out.success("已打开游戏菜单");
}

void listRooms(CommandOrigin const&, CommandOutput& out) {
    if (!requireActive(out)) return;
    std::string text;
    for (auto const* room : rooms().listRooms()) {
        if (!room->config().enabled) continue;
        auto const row = room->toBrowserEntry(rooms().currentTick());
        bool const editing = setup().isRoomBeingEdited(row.roomId);
        auto const* color = "§6";
        std::string_view status;
        if (editing || row.state == RoomState::Maintenance || row.state == RoomState::Unconfigured) {
            status = "维护中";
        } else if (row.currentPlayers >= row.maxPlayers) {
            color = "§c";
            status = "满员";
        } else if (row.state == RoomState::InGame) {
            color = row.canJoin ? "§e" : "§6";
            status = row.canJoin ? "激战中(可补位)" : "进行中(已锁)";
        } else if (row.canJoin) {
            color = "§a";
            status = "可加入";
        } else {
            status = row.statusTag.empty() ? toDisplayName(row.state) : std::string_view{row.statusTag};
        }
        if (!text.empty()) text += '\n';
        text += color;
        text += row.displayName;
        text += " [";
        text += toModeShortName(row.mode);
        text += "] " + std::to_string(row.currentPlayers) + '/' + std::to_string(row.maxPlayers) + ' ';
        text += status;
        text += "§r";
    }
    out.success(text.empty() ? "暂无已启用的游戏房间" : text);
}

void joinRoom(CommandOrigin const& origin, CommandOutput& out, RoomArg const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out) || !requireNoSandbox(*player, out)
        || !requireRoomNotEditing(args.room, out)) return;
    std::string error;
    respond(out, rooms().joinRoom(*player, args.room, error), error, "已加入房间");
}

void quitRoom(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    std::string error;
    respond(out, rooms().quitRoom(*player, error), error, "已退出房间");
}

void toggleReady(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out) || !requireNoSandbox(*player, out)) return;
    auto const uuid = player->getUuid().asString();
    auto* room = rooms().findPlayerRoom(uuid);
    auto const* rp = room ? room->findPlayer(uuid) : nullptr;
    if (!rp || (!isWaiting(room->state()) && !(room->state() == RoomState::Countdown && rp->ready))) {
        out.error("只能在房间等待区切换准备状态");
        return;
    }
    if (!rp->ready && isTeamMode(room->config().mode) && rp->team != TeamId::Red && rp->team != TeamId::Blue) {
        out.error("请先选择队伍");
        if (sCallbacks.openTeam) sCallbacks.openTeam(*player);
        return;
    }
    if (!rp->ready && rp->activeLoadoutRef.empty()) {
        out.error("请先选择配装");
        if (sCallbacks.openLoadout) sCallbacks.openLoadout(*player);
        return;
    }
    bool const wasReady = rp->ready;
    std::string error;
    respond(out, room->toggleReady(*player, rooms().currentTick(), error), error, wasReady ? "已取消准备" : "已准备");
}

void interactObjective(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out) || !requireNoSandbox(*player, out)) return;
    auto* room = rooms().findPlayerRoom(player->getUuid().asString());
    if (!room) {
        out.error("你不在可操作目标的房间");
        return;
    }
    std::string error;
    respond(out, room->interactObjective(*player, rooms().currentTick(), error), error, "已开始操作目标，请留在目标范围内");
}

void showUiPreference(Player& player, CommandOutput& out) {
    auto& detector = DeviceDetector::getInstance();
    auto const profile = detector.inspectPlayer(player);
    out.success(
        "平台: {}; 设备: {}; 偏好: {}; 生效模式: {}",
        DeviceDetector::buildPlatformName(profile.lastPlatform),
        toString(profile.detectedCategory),
        toString(profile.preference),
        toString(profile.effectiveMode)
    );
}

void queryUi(CommandOrigin const& origin, CommandOutput& out) {
    if (auto* player = requirePlayer(origin, out)) showUiPreference(*player, out);
}

void setUi(CommandOrigin const& origin, CommandOutput& out, UiArgs const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    auto const pref = parseUiStylePreference(args.style);
    if (!pref) {
        out.error("有效的界面偏好：auto、chest、form");
        return;
    }
    if (!ConfigManager::getInstance().get().ui.allowPlayerSwitchStyle) {
        out.error("服务器已禁止玩家切换界面风格");
        return;
    }
    if (!DeviceDetector::getInstance().setPreference(*player, *pref)) {
        out.error("界面偏好保存失败");
        return;
    }
    showUiPreference(*player, out);
}

void showLoadout(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out) || !requireNoSandbox(*player, out)) return;
    if (auto const* room = rooms().findPlayerRoom(player->getUuid().asString()); room && !isWaiting(room->state())) {
        out.error("只能在大厅或房间等待区打开配装中心");
        return;
    }
    if (openUi(sCallbacks.openLoadout, *player, out)) out.success("已打开配装中心");
}

void gunsmithStatus(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    if (sandbox().isInSandbox(player->getUuid().asString())) {
        out.success("改枪沙盒进行中。/game gunsmith save 保存，/game gunsmith cancel 放弃。");
        return;
    }
    std::string error;
    if (!sandbox().canEnter(*player, error)) out.error("{}；仍可使用 /game loadout 管理配装", error);
    else out.success("/game gunsmith enter <方案槽位> <primary|secondary>，或从自定义配装菜单进入。");
}

void enterGunsmith(CommandOrigin const& origin, CommandOutput& out, GunsmithEnterArgs const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    std::string error;
    bool const ok = sandbox().enter(*player, args.slot, args.weapon == GunsmithWeapon::primary, rooms().currentTick(), error);
    if (ok) UiRouter::getInstance().closeAllUi(*player);
    respond(out, ok, error, "已进入原生改枪沙盒");
}

void gunsmith(CommandOrigin const& origin, CommandOutput& out, GunsmithArgs const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    std::string error;
    bool const save = args.action == GunsmithAction::save;
    bool const ok = save ? sandbox().saveAndExit(*player, error) : sandbox().cancelAndExit(*player, error);
    respond(out, ok, error, save ? "已保存配装并退出改枪沙盒" : "已取消改枪并退出沙盒");
}

void showWeaponPoints(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    auto const points = WeaponProgression::getInstance().points(player->getUuid().asString());
    if (points) out.success("击杀点：{} · /game unlock <武器 ID>", *points);
    else out.error("无法读取击杀点，余额未变更");
}

void unlockWeapon(CommandOrigin const& origin, CommandOutput& out, IdArg const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out) || !requireNoSandbox(*player, out)) return;
    if (auto const* room = rooms().findPlayerRoom(player->getUuid().asString()); room && !isWaiting(room->state())) {
        out.error("请在大厅或等待区解锁武器");
        return;
    }
    auto const item = armory().findItem(args.id);
    if (!item || !item->enabled || (item->category != ArmoryCategory::Primary && item->category != ArmoryCategory::Secondary)) {
        out.error("该主/副武器不存在或已下架");
        return;
    }
    switch (WeaponProgression::getInstance().unlock(player->getUuid().asString(), *item)) {
    case WeaponUnlockResult::Unlocked: out.success("已解锁 {}（消耗 {} 击杀点）", item->displayName, item->requiredKills); break;
    case WeaponUnlockResult::AlreadyOwned: out.success("{} 已可使用，无需再次付费", item->displayName); break;
    case WeaponUnlockResult::InsufficientPoints: out.error("击杀点不足，解锁 {} 需要 {} 点", item->displayName, item->requiredKills); break;
    case WeaponUnlockResult::Error: out.error("无法解锁武器，请联系管理员"); break;
    }
}

void newRoom(CommandOrigin const& origin, CommandOutput& out, NewRoomArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    auto const mode = parseGameMode(args.mode);
    if (!mode) {
        out.error("可用的游戏模式：td（团队死斗）、dom（占点）、snd（爆破）、ffa（个人死斗）");
        return;
    }
    if (!requireRoomNotEditing(args.room, out)) return;
    if (rooms().findRoom(args.room)) {
        out.error("同名房间已存在，请使用 /game edit");
        return;
    }
    auto const& defaults = ConfigManager::getInstance().get().defaults;
    std::string error;
    respond(
        out,
        setup().startNew(
            *player,
            *mode,
            args.room,
            args.maxPlayers.value_or(defaults.maxPlayers),
            args.minPlayers.value_or(defaults.minPlayers),
            args.countdownSec.value_or(defaults.countdownSec),
            args.waitTimeoutSec.value_or(defaults.waitTimeoutSec),
            error
        ),
        error,
        "已进入房间选点模式"
    );
}

void editRoom(CommandOrigin const& origin, CommandOutput& out, RoomArg const& args) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out) || !requireRoomNotEditing(args.room, out)) return;
    auto* room = rooms().findRoom(args.room);
    if (!room) {
        out.error("未找到房间：{}", args.room);
        return;
    }
    auto* level = origin.getLevel();
    if (!level) {
        out.error("服务器世界不可用");
        return;
    }
    std::string error;
    if (!setup().startEdit(*player, room->config(), error)) {
        out.error(error);
        return;
    }
    // A setup session holds the edit lock; never mutate the live config before /game save.
    room->shutdownReturnAll(level);
    out.success("已进入编辑模式：{}", room->config().displayName);
}

void setRule(CommandOrigin const& origin, CommandOutput& out, RuleArgs const& args) {
    if (!requireOperator(origin, out) || !requireRoomNotEditing(args.room, out)) return;
    std::string error;
    respond(out, rooms().updateRoomRule(args.room, args.key, args.value.mText, error), error, "已更新房间规则");
}

void saveRoom(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    if (!setup().isInSetup(player->getUuid().asString())) {
        out.error("你不在房间选点模式中");
        return;
    }
    std::string error;
    std::vector<std::string> warnings;
    if (!setup().save(*player, [](RoomConfig const& cfg, std::string& why) {
            return rooms().commitRoom(cfg, why);
        }, error, warnings)) {
        out.error(error);
        return;
    }
    std::string result = "已保存房间配置";
    for (auto const& warning : warnings) result += "\n§e" + warning + "§r";
    out.success(result);
}

void cancelEdit(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    if (!setup().isInSetup(player->getUuid().asString())) {
        out.error("你不在房间选点模式中");
        return;
    }
    std::string error;
    respond(out, setup().cancel(*player, error), error, "已取消房间编辑");
}

void removeRoom(CommandOrigin const& origin, CommandOutput& out, RoomArg const& args) {
    if (!requireOperator(origin, out) || !requireRoomNotEditing(args.room, out)) return;
    std::string error;
    respond(out, rooms().removeRoom(origin.getLevel(), args.room, error), error, "已删除房间");
}

void forceRoom(CommandOrigin const& origin, CommandOutput& out, ForceArgs const& args) {
    if (!requireOperator(origin, out) || !requireRoomNotEditing(args.room, out)) return;
    auto* room = rooms().findRoom(args.room);
    auto* level = origin.getLevel();
    if (!room || !level) {
        out.error(room ? "服务器世界不可用" : "未找到房间");
        return;
    }
    auto const tick = rooms().currentTick();
    if (args.action == ForceAction::start) {
        std::string error;
        respond(out, room->forceStart(*level, tick, error), error, "已强制开局");
    } else if (room->forceStop(*level, tick, "管理员强制结束")) {
        out.success("已强制结束对局");
    } else {
        out.error("房间没有可结束的对局");
    }
}

void setLobby(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out) || !requireNoSandbox(*player, out)) return;
    std::string error;
    auto const loc = PlayerSnapshotStore::getPlayerLocation(*player);
    respond(out, ConfigManager::getInstance().setGlobalLobby(loc, &error), error, "已设置全局大厅出生点");
}

void reloadConfiguration(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    std::string configError;
    std::string armoryError;
    std::vector<std::string> roomErrors;
    bool const configOk = ConfigManager::getInstance().reload(&configError);
    bool const armoryOk = armory().reload(armoryError);
    // RoomManager preserves rooms with live matches and setup sessions.
    bool const roomsOk = rooms().reloadRooms(&roomErrors);
    if (!configOk || !armoryOk || !roomsOk) {
        std::string error = "重载未完全成功";
        if (!configOk) error += "\nconfig.json: " + configError;
        if (!armoryOk) error += "\narmory.json / kits.json: " + armoryError;
        if (!roomsOk) error += "\n房间配置未全部重载";
        for (auto const& roomError : roomErrors) error += "\n" + roomError;
        out.error(error);
        return;
    }
    out.success("已重载配置、房间、军械库和套装");
}

std::optional<BlockLocation> targetChest(Player const& player, CommandOutput& out) {
    auto const hit = player.traceRay(5.5f, false, true);
    if (hit.mType != HitResultType::Tile) {
        out.error("请近距离对准要导入的箱子");
        return std::nullopt;
    }
    return BlockLocation{
        PlayerSnapshotStore::getPlayerLocation(player).dimension, hit.mBlock.x, hit.mBlock.y, hit.mBlock.z
    };
}

bool isGameUtility(ItemStack const& item) {
    return TaczNbtCodec::isSandboxItem(item)
        || TaczNbtCodec::readCustomTag(item, std::string(TaczNbtCodec::kActionTagKey)).has_value();
}

void addArmoryItem(CommandOrigin const& origin, CommandOutput& out, ArmoryAddArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    auto const cat = parseArmoryCategory(args.category);
    if (!cat) {
        out.error("未知的军械库分类：{}", args.category);
        return;
    }
    auto const& item = player->getSelectedItem();
    if (item.isNull() || isGameUtility(item)) {
        out.error("请手持可上架的物品");
        return;
    }
    bool const weapon = *cat == ArmoryCategory::Primary || *cat == ArmoryCategory::Secondary;
    bool bare = false;
    bool modifiable = true;
    std::string ammoId;
    std::optional<AttachmentSlot> slot;
    std::istringstream options{args.options.mText};
    for (std::string option; options >> option;) {
        if (option == "bare" || option == "--bare" || option == "preset" || option == "--preset") {
            if (!weapon) {
                out.error("仅主、副武器可指定 bare 或 preset");
                return;
            }
            bare = (option == "bare" || option == "--bare");
        } else if (option == "--ammo") {
            if (!weapon || !(options >> ammoId) || ammoId.starts_with("--")) {
                out.error("--ammo 仅用于主、副武器，且需要弹药 ID");
                return;
            }
        } else if (option == "--modifiable") {
            std::string value;
            if (!weapon || !(options >> value) || (value != "true" && value != "false")) {
                out.error("--modifiable 仅用于主、副武器，且值必须是 true 或 false");
                return;
            }
            modifiable = value == "true";
        } else if (option == "--slot") {
            std::string value;
            if (*cat != ArmoryCategory::Attachment || !(options >> value) || !(slot = parseAttachmentSlot(value))) {
                out.error("--slot 需要有效的配件槽位");
                return;
            }
        } else {
            out.error("未知的军械库选项：{}", option);
            return;
        }
    }
    if (weapon && ammoId.empty()) {
        auto const& cfg = ConfigManager::getInstance().get().tacz;
        auto detectAmmo = [&](ItemStack const& stack) {
            if (TaczNbtCodec::isTaczAmmo(stack, cfg) || TaczNbtCodec::isTaczAmmoBox(stack, cfg)) {
                ammoId = TaczNbtCodec::extractAmmoId(stack).value_or("");
            }
        };
        detectAmmo(player->getOffhandSlot());
        if (ammoId.empty()) {
            auto const& inv = player->getInventory();
            if (inv.getContainerSize() > 1) detectAmmo(inv.getItem(1));
        }
    }
    std::string error;
    respond(
        out,
        armory().addItemFromStack(item, *cat, args.id, args.name, bare, modifiable, slot, ammoId, error),
        error,
        "已上架军械库物品"
    );
}

void importArmoryChest(CommandOrigin const& origin, CommandOutput& out, ArmoryCategoryArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    auto const cat = parseArmoryCategory(args.category);
    if (!cat) {
        out.error("未知的军械库分类：{}", args.category);
        return;
    }
    std::optional<AttachmentSlot> slot;
    if (!args.slot.empty() && (*cat != ArmoryCategory::Attachment || !(slot = parseAttachmentSlot(args.slot)))) {
        out.error("仅配件分类可指定有效的配件槽位");
        return;
    }
    auto* level = origin.getLevel();
    if (!level) {
        out.error("服务器世界不可用");
        return;
    }
    auto const loc = targetChest(*player, out);
    if (!loc) return;
    std::vector<std::string> ids;
    std::string error;
    int const count = armory().importChestToArmory(*level, *loc, *cat, slot, ids, error);
    if (!error.empty()) {
        out.error(error);
        return;
    }
    if (count <= 0) {
        out.error("箱内没有可导入的物品");
        return;
    }
    std::string text = "已导入 " + std::to_string(count) + " 个军械库物品：";
    for (auto const& id : ids) text += " " + id;
    out.success(text);
}

void removeArmoryItem(CommandOrigin const& origin, CommandOutput& out, IdArg const& args) {
    if (!requireOperator(origin, out)) return;
    std::string error;
    respond(out, armory().removeItem(args.id, error), error, "已下架军械库物品");
}

void priceWeapon(CommandOrigin const& origin, CommandOutput& out, ArmoryPriceArgs const& args) {
    if (!requireOperator(origin, out)) return;
    std::string error;
    respond(out, armory().setWeaponUnlockPrice(args.id, args.killPoints, error), error, "已保存武器解锁价格");
}

void listArmory(CommandOrigin const& origin, CommandOutput& out, ArmoryListArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto const cat = args.category.empty() ? std::nullopt : parseArmoryCategory(args.category);
    if (!args.category.empty() && !cat) {
        out.error("未知的军械库分类：{}", args.category);
        return;
    }
    std::string text;
    for (auto const& item : armory().getAllItems()) {
        if (cat && item.category != *cat) continue;
        if (!text.empty()) text += '\n';
        text += item.id + " — " + item.displayName + " [";
        text += toString(item.category);
        text += ']';
        if (item.requiredKills > 0) text += " (解锁 " + std::to_string(item.requiredKills) + " 点)";
        if (!item.enabled) text += " (已禁用)";
    }
    out.success(text.empty() ? "军械库没有匹配的物品" : text);
}

void writeKit(CommandOrigin const& origin, CommandOutput& out, KitWriteArgs const& args, bool update) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    auto const existing = armory().findKit(args.id);
    if (update && !existing) {
        out.error("未找到套装：{}", args.id);
        return;
    }
    if (!update && existing) {
        out.error("套装已存在，请使用 /game kit update");
        return;
    }
    std::string source = "inv";
    bool isDefault = existing && existing->isDefault;
    std::istringstream options{args.options.mText};
    for (std::string option; options >> option;) {
        if (option == "default" || option == "--default") {
            isDefault = true;
            continue;
        }
        if (option == "--from" && !(options >> option)) {
            out.error("--from 需要来源：hand、inv 或 chest");
            return;
        }
        if (option != "hand" && option != "inv" && option != "chest") {
            out.error("未知的套装选项：{}", option);
            return;
        }
        source = option;
    }
    std::string error;
    bool saved;
    if (source == "chest") {
        auto* level = origin.getLevel();
        if (!level) {
            out.error("服务器世界不可用");
            return;
        }
        auto const loc = targetChest(*player, out);
        if (!loc) return;
        saved = armory().createOrUpdateKitFromChest(*level, *loc, args.id, args.name, isDefault, error);
    } else if (source == "hand") {
        saved = armory().createOrUpdateKitFromHand(*player, args.id, args.name, isDefault, error);
    } else {
        saved = armory().createOrUpdateKitFromInventory(*player, args.id, args.name, isDefault, error);
    }
    respond(out, saved, error, update ? "已更新预设套装" : "已创建预设套装");
}

void createKit(CommandOrigin const& origin, CommandOutput& out, KitWriteArgs const& args) {
    writeKit(origin, out, args, false);
}

void updateKit(CommandOrigin const& origin, CommandOutput& out, KitWriteArgs const& args) {
    writeKit(origin, out, args, true);
}

void deleteKit(CommandOrigin const& origin, CommandOutput& out, IdArg const& args) {
    if (!requireOperator(origin, out)) return;
    std::string error;
    respond(out, armory().deleteKit(args.id, error), error, "已删除预设套装");
}

void listKits(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    std::string text;
    for (auto const& kit : armory().getAllKits()) {
        if (!text.empty()) text += '\n';
        text += kit.id + " — " + kit.displayName;
        if (kit.isDefault) text += " (默认)";
        if (!kit.enabled) text += " (已禁用)";
    }
    out.success(text.empty() ? "暂无预设套装" : text);
}

void registerPlayerCommands(CommandHandle& cmd) {
    cmd.overload().execute(&showMenu);
    cmd.overload().text("menu").execute(&showMenu);
    cmd.overload().text("list").execute(&listRooms);
    cmd.overload<RoomArg>().text("go").required("room").execute(&joinRoom);
    cmd.overload().text("quit").execute(&quitRoom);
    cmd.overload().text("ready").execute(&toggleReady);
    cmd.overload().text("objective").execute(&interactObjective);
    cmd.overload().text("ui").execute(&queryUi);
    cmd.overload<UiArgs>().text("ui").required("style").execute(&setUi);
    cmd.overload().text("loadout").execute(&showLoadout);
    cmd.overload().text("points").execute(&showWeaponPoints);
    cmd.overload<IdArg>().text("unlock").required("id").execute(&unlockWeapon);
    cmd.overload().text("gunsmith").execute(&gunsmithStatus);
    cmd.overload<GunsmithArgs>().text("gunsmith").required("action").execute(&gunsmith);
    cmd.overload<GunsmithEnterArgs>().text("gunsmith").text("enter").required("slot").required("weapon")
        .execute(&enterGunsmith);
}

void registerRoomAdminCommands(CommandHandle& cmd) {
    cmd.overload<NewRoomArgs>()
        .text("new")
        .required("mode")
        .required("room")
        .optional("maxPlayers")
        .optional("minPlayers")
        .optional("countdownSec")
        .optional("waitTimeoutSec")
        .execute(&newRoom);
    cmd.overload<RoomArg>().text("edit").required("room").execute(&editRoom);
    cmd.overload<RuleArgs>().text("set").required("room").required("key").required("value").execute(&setRule);
    cmd.overload().text("save").execute(&saveRoom);
    cmd.overload().text("cancel").execute(&cancelEdit);
    cmd.overload<RoomArg>().text("remove").required("room").execute(&removeRoom);
    cmd.overload<ForceArgs>().text("force").required("action").required("room").execute(&forceRoom);
    cmd.overload().text("setlobby").execute(&setLobby);
    cmd.overload().text("reload").execute(&reloadConfiguration);
}

void registerArmoryCommands(CommandHandle& cmd) {
    cmd.overload<ArmoryAddArgs>()
        .text("armory").text("add").required("category").required("id").required("name").optional("options")
        .execute(&addArmoryItem);
    cmd.overload<ArmoryCategoryArgs>()
        .text("armory").text("import-chest").required("category").optional("slot")
        .execute(&importArmoryChest);
    cmd.overload<ArmoryPriceArgs>().text("armory").text("price").required("id").required("killPoints").execute(&priceWeapon);
    cmd.overload<IdArg>().text("armory").text("remove").required("id").execute(&removeArmoryItem);
    cmd.overload<ArmoryListArgs>().text("armory").text("list").optional("category").execute(&listArmory);
    cmd.overload<KitWriteArgs>()
        .text("kit").text("create").required("id").required("name").optional("options")
        .execute(&createKit);
    cmd.overload<KitWriteArgs>()
        .text("kit").text("update").required("id").required("name").optional("options")
        .execute(&updateKit);
    cmd.overload<IdArg>().text("kit").text("delete").required("id").execute(&deleteKit);
    cmd.overload().text("kit").text("list").execute(&listKits);
}

} // namespace

void registerGameCommands(GameCommandCallbacks callbacks) {
    sCallbacks = std::move(callbacks);
    sActive = true;
    if (sRegistered) return;
    auto& cmd = ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
        "game", "GameMOD-Tacz 房间、配装与管理", CommandPermissionLevel::Any
    );
    registerPlayerCommands(cmd);
    registerRoomAdminCommands(cmd);
    registerArmoryCommands(cmd);
    sRegistered = true;
}

void clearGameCommandCallbacks() {
    sActive = false;
    sCallbacks = {};
    // LeviLamina removes native-mod overloads during disable; register anew on re-enable.
    sRegistered = false;
}

} // namespace gamemod_tacz
