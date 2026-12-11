#include "command/GameCommand.h"

#include "admin/AdminFormMenu.h"
#include "armory/ArmoryManager.h"
#include "armory/TaczNbtCodec.h"
#include "armory/WeaponProgression.h"
#include "core/Config.h"
#include "core/I18n.h"
#include "economy/EconomyService.h"
#include "items/FunctionalItems.h"
#include "net/ServerNetGateway.h"
#include "room/Room.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"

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

#include <algorithm>
#include <cctype>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gamemod_tacz {

// Implemented by Entry.cpp to route /bostop [--force] into GracefulShutdown.
bool requestGameStop(bool force, std::string& error);

namespace command_detail {

using ll::command::Optional;

// LeviLamina uses PFR to reflect field names; these structs must have external linkage.
struct RoomArg {
    std::string room;
    std::string password;
};
struct JoinCodeArg {
    int code = 0;
    std::string password;
};
struct JoinRoomArgs {
    std::string target;
    std::string password;
};
struct CreateRoomArgs {
    std::string    templateId;
    std::string    mode;
    Optional<bool> isPrivate;
    std::string    password;
};
struct TemplateCreateArgs {
    std::string    id;
    std::string    name;
    CommandRawText modes;
};
struct TemplateRuleArgs {
    std::string id;
    std::string key;
    bool        value = false;
};
enum class ForceAction { start, stop };
struct ForceArgs {
    ForceAction action;
    std::string room;
};
struct IdArg {
    std::string id;
};
struct ArmoryPriceArgs {
    std::string id;
    int         killPoints;
};
struct ArmoryAddArgs {
    std::string    category;
    std::string    id;
    std::string    name;
    CommandRawText options;
};
struct ArmoryCategoryArgs {
    std::string category;
    std::string slot;
};
struct ArmoryListArgs {
    std::string category;
};
struct KitWriteArgs {
    std::string    id;
    std::string    name;
    CommandRawText options;
};
struct GameStopArgs {
    std::string flag;
};

} // namespace command_detail

namespace {

using ll::command::CommandHandle;
using namespace command_detail;

GameCommandCallbacks sCallbacks;
bool                 sRegistered = false;
bool                 sActive     = false;

RoomManager&         rooms() { return RoomManager::getInstance(); }
SetupSessionManager& setup() { return SetupSessionManager::getInstance(); }
ArmoryManager&       armory() { return ArmoryManager::getInstance(); }

Player* getPlayer(CommandOrigin const& origin) {
    auto* actor = origin.getEntity();
    return actor && actor->isPlayer() ? static_cast<Player*>(actor) : nullptr;
}

bool requireActive(CommandOutput& out) {
    if (sActive) return true;
    out.error("基岩行动 (Bedrock Ops) 插件当前未启用");
    return false;
}

bool requireOperator(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireActive(out)) return false;
    auto const  type   = origin.getOriginType();
    auto const* player = getPlayer(origin);
    if (player ? isOpPlayer(*player)
               : (origin.getPermissionsLevel() >= CommandPermissionLevel::GameDirectors
                   && (type == CommandOriginType::DedicatedServer || type == CommandOriginType::DevConsole))) {
        return true;
    }
    out.error("此指令需要管理员（OP）权限");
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
    out.error("你正在模板/大厅选点模式中，请先执行 /bo save 或 /bo cancel");
    return false;
}

bool requireUnoccupied(Player const& player, CommandOutput& out) {
    if (!requireNoSetup(player, out)) return false;
    auto const uuid = player.getUuid().asString();
    if (rooms().findPlayerRoom(uuid)) {
        out.error("请先退出当前房间返回大厅后再执行此操作");
        return false;
    }
    return true;
}

void respond(CommandOutput& out, bool success, std::string const& error, std::string_view message) {
    if (success) out.success(message);
    else out.error(error.empty() ? std::string_view{"操作失败"} : std::string_view{error});
}

bool isSixDigitCode(std::string_view s) noexcept {
    if (s.size() != 6) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

bool isWaiting(RoomState state) noexcept {
    return state == RoomState::Waiting || state == RoomState::Preparing;
}

void openClientScreenOrFallback(Player& player, net::ScreenKind kind, CommandOutput& out, std::string_view okMsg) {
    if (net::ServerNetGateway::getInstance().sendOpenScreen(player, kind)) {
        out.success(okMsg);
        return;
    }
    out.error("配套客户端未就绪，无法打开界面");
}

void showMenu(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    if (sCallbacks.openMenu) {
        sCallbacks.openMenu(*player);
        out.success("已打开游戏中心界面");
        return;
    }
    openClientScreenOrFallback(*player, net::ScreenKind::PlayerHub, out, "已打开游戏中心界面");
}

void showShop(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    if (isInActiveMatch(rooms().findPlayerRoom(player->getUuid().asString()))) {
        out.error("对局进行中无法打开枪械商城");
        return;
    }
    auto& gw = net::ServerNetGateway::getInstance();
    auto catalog = economy::EconomyService::getInstance().exportCatalogSnapshot();
    armory().addShopTaczIdentities(catalog);
    gw.sendEconomySync(*player, net::EconomySyncKind::ShopCatalog, catalog);
    if (auto snap = economy::EconomyService::getInstance().exportClientSnapshot(player->getUuid().asString())) {
        gw.sendEconomySync(*player, net::EconomySyncKind::WalletAndInventory, *snap);
    }
    openClientScreenOrFallback(*player, net::ScreenKind::ArmoryShop, out, "已打开枪械商城");
}

void showSupply(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    if (isInActiveMatch(rooms().findPlayerRoom(player->getUuid().asString()))) {
        out.error("对局进行中无法打开物资中心");
        return;
    }
    if (auto snap = economy::EconomyService::getInstance().exportClientSnapshot(player->getUuid().asString())) {
        net::ServerNetGateway::getInstance().sendEconomySync(*player, net::EconomySyncKind::WalletAndInventory, *snap);
    }
    openClientScreenOrFallback(*player, net::ScreenKind::SupplyCenter, out, "已打开物资中心");
}

void listRooms(CommandOrigin const&, CommandOutput& out) {
    if (!requireActive(out)) return;
    std::string text;
    for (auto const* room : rooms().listRooms()) {
        if (!room) continue;
        auto const& cfg     = room->config();
        auto const& hostCfg = room->hostConfig();
        if (!text.empty()) text += '\n';
        bool const hasPassword = !hostCfg.password.empty();
        std::string const& badge = !hostCfg.roomCode.empty() ? hostCfg.roomCode : cfg.id;
        text += "§b[" + badge + "] §f";
        text += cfg.displayName + " §7[" + std::string(toModeShortName(cfg.mode)) + "] ";
        text += std::to_string(room->playerCount()) + "/" + std::to_string(cfg.maxPlayers);
        if (hasPassword) text += " §c[密码]";
        if (hostCfg.isPrivate) text += " §d[私密]";
        if (!room->isRanked()) text += " §7[非排位]";
        text += " §e" + i18n::tr("room.state." + std::string(toString(room->state()))) + "§r";
    }
    out.success(text.empty() ? "当前没有活跃房间，使用 /bo create <模板ID> 创建房间" : text);
}

void createDynamicRoomCmd(CommandOrigin const& origin, CommandOutput& out, CreateRoomArgs const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    GameModeType mode = GameModeType::TeamDeathmatch;
    if (!args.mode.empty()) {
        auto parsed = parseGameMode(args.mode);
        if (!parsed) {
            out.error("未知模式：{}（可选：tdm / dom / snd / ffa）", args.mode);
            return;
        }
        mode = *parsed;
    }
    bool const priv = args.isPrivate.value_or(false);
    std::string error;
    respond(
        out,
        rooms().createDynamicRoom(*player, args.templateId, mode, priv, args.password, error),
        error,
        "正在异步构建动态地图槽位，完成后将自动传送入房"
    );
}

void joinCodeCmd(CommandOrigin const& origin, CommandOutput& out, JoinCodeArg const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    if (args.code < 100000 || args.code > 999999) {
        out.error("房间码必须为 6 位数字");
        return;
    }
    std::string error;
    respond(out, rooms().joinByCode(*player, std::to_string(args.code), error, args.password), error, "已加入房间");
}

void spectateCodeCmd(CommandOrigin const& origin, CommandOutput& out, JoinCodeArg const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    if (args.code < 100000 || args.code > 999999) {
        out.error("房间码必须为 6 位数字");
        return;
    }
    std::string error;
    respond(out, rooms().spectateRoom(*player, std::to_string(args.code), error, args.password), error, "已进入房间观战");
}

void joinRoomCmd(CommandOrigin const& origin, CommandOutput& out, JoinRoomArgs const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    std::string error;
    bool        ok = false;
    if (isSixDigitCode(args.target)) {
        ok = rooms().joinByCode(*player, args.target, error, args.password);
    } else {
        ok = rooms().joinRoom(*player, args.target, error, args.password);
    }
    respond(out, ok, error, "已加入房间");
}

void spectateRoomCmd(CommandOrigin const& origin, CommandOutput& out, RoomArg const& args) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    std::string error;
    respond(out, rooms().spectateRoom(*player, args.room, error, args.password), error, "已进入房间观战");
}

void quitRoomCmd(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    std::string error;
    respond(out, rooms().quitRoom(*player, error), error, "已退出房间并返回大厅");
}

void toggleReadyCmd(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    auto const  uuid = player->getUuid().asString();
    auto*       room = rooms().findPlayerRoom(uuid);
    auto const* rp   = room ? room->findPlayer(uuid) : nullptr;
    if (!rp || (!isWaiting(room->state()) && !(room->state() == RoomState::Countdown && rp->ready))) {
        out.error("只能在房间等待区切换准备状态");
        return;
    }
    if (!rp->ready && isTeamMode(room->config().mode) && rp->team != TeamId::Red && rp->team != TeamId::Blue) {
        out.error("请先选择阵营（红队或蓝队）");
        if (sCallbacks.openTeam) sCallbacks.openTeam(*player);
        return;
    }
    if (!rp->ready && rp->activeLoadoutRef.empty()) {
        out.error("请先选择出战配装方案");
        if (sCallbacks.openLoadout) sCallbacks.openLoadout(*player);
        return;
    }
    bool const  wasReady = rp->ready;
    std::string error;
    respond(out, room->toggleReady(*player, rooms().currentTick(), error), error, wasReady ? "已取消准备" : "已就绪");
}

void interactObjectiveCmd(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    auto* room = rooms().findPlayerRoom(player->getUuid().asString());
    if (!room) {
        out.error("你当前不在可交互目标的房间内");
        return;
    }
    std::string error;
    respond(out, room->interactObjective(*player, rooms().currentTick(), error), error, "已开始交互目标，请保持在目标区域内");
}

void showLoadoutCmd(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    auto const uuid = player->getUuid().asString();
    if (auto const* room = rooms().findPlayerRoom(uuid); room) {
        auto const* member = room->findPlayer(uuid);
        if (!member || member->isBot || (!isWaiting(room->state()) && !room->canRespawnControl(member))
            || !room->config().bounds.contains(playerLocation(*player))) {
            out.error("仅允许在大厅或等待区打开枪匠改枪台");
            return;
        }
    }
    if (sCallbacks.openLoadout) {
        sCallbacks.openLoadout(*player);
        out.success("已打开枪匠改枪台");
        return;
    }
    openClientScreenOrFallback(*player, net::ScreenKind::Gunsmith, out, "已打开枪匠改枪台");
}

void showWalletCmd(CommandOrigin const& origin, CommandOutput& out) {
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    auto const uuid   = player->getUuid().asString();
    auto const snap   = economy::EconomyService::getInstance().exportClientSnapshot(uuid);
    auto const legacy = WeaponProgression::getInstance().points(uuid);
    if (snap && snap->contains("wallet")) {
        auto const& w = (*snap)["wallet"];
        out.success(
            "当前资产 — 击杀点: {} · 竞技币: {}",
            w.value("killPoints", std::int64_t{0}),
            w.value("arenaCoins", std::int64_t{0})
        );
        return;
    }
    if (legacy) {
        out.success("击杀点：{}", *legacy);
    } else {
        out.error("无法读取资产数据");
    }
}

void createTemplateCmd(CommandOrigin const& origin, CommandOutput& out, TemplateCreateArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;

    std::vector<std::string> modes;
    if (!args.modes.mText.empty()) {
        std::istringstream iss(args.modes.mText);
        for (std::string tok; iss >> tok;) {
            modes.push_back(tok);
        }
    }
    if (modes.empty()) {
        modes = {"tdm", "dom", "snd", "ffa"};
    }
    std::string error;
    respond(
        out,
        setup().startTemplate(*player, args.id, args.name, std::move(modes), error),
        error,
        "已进入 SGPK 模板选点模式：请使用工具栏框选结构并标定相对点位，完成后执行 /bo save"
    );
}

void listTemplatesCmd(CommandOrigin const&, CommandOutput& out) {
    if (!requireActive(out)) return;
    std::string text;
    for (auto const& t : rooms().templates().listTemplates()) {
        if (!text.empty()) text += '\n';
        text += "§a" + t.id + "§r — " + t.displayName + " ("
              + std::to_string(t.sizeX) + "x" + std::to_string(t.sizeY) + "x" + std::to_string(t.sizeZ)
              + ", 上限人数=" + std::to_string(t.maxPlayers)
              + ", 爆炸上限=" + (t.allowExplosionDestroy ? "允许" : "禁止")
              + ", 碎玻璃上限=" + (t.allowGlassBreak ? "允许" : "禁止") + ")";
    }
    out.success(text.empty() ? "暂无已保存的 SGPK 地图模板" : text);
}

void setTemplateRuleCmd(CommandOrigin const& origin, CommandOutput& out, TemplateRuleArgs const& args) {
    if (!requireOperator(origin, out)) return;
    std::string error;
    respond(
        out,
        rooms().setTemplateRule(args.id, args.key, args.value, error),
        error,
        "已更新模板管理员破坏上限规则"
    );
}

void deleteTemplateCmd(CommandOrigin const& origin, CommandOutput& out, IdArg const& args) {
    if (!requireOperator(origin, out)) return;
    std::string error;
    respond(out, rooms().deleteTemplate(args.id, error), error, "已删除地图模板");
}

void editLobbyCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    std::string error;
    respond(
        out,
        setup().startLobby(*player, error),
        error,
        "已进入全局大厅选点模式：请框选保护盒并设置出生点，完成后执行 /bo save"
    );
}

void saveSetupCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    if (!setup().isInSetup(player->getUuid().asString())) {
        out.error("你当前未处于选点编辑模式");
        return;
    }
    std::string error;
    respond(out, setup().save(*player, error), error, "已保存模板/大厅配置");
}

void undoSetupCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    std::string error;
    respond(out, setup().undo(*player, error), error, "已撤销上一步选点操作");
}

void cancelSetupCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    std::string error;
    respond(out, setup().cancel(*player, error), error, "已取消选点编辑");
}

void forceRoomCmd(CommandOrigin const& origin, CommandOutput& out, ForceArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto* room  = rooms().findRoom(args.room);
    auto* level = origin.getLevel();
    if (!room || !level) {
        out.error(room ? "服务器世界不可用" : "未找到指定房间");
        return;
    }
    auto const tick = rooms().currentTick();
    if (args.action == ForceAction::start) {
        std::string error;
        respond(out, room->forceStart(*level, tick, error), error, "已强制开始对局");
    } else if (room->forceStop(*level, tick, "管理员强制结束对局")) {
        out.success("已强制结束对局");
    } else {
        out.error("该房间当前没有可结束的对局");
    }
}

void setLobbyCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireNoSetup(*player, out)) return;
    std::string error;
    respond(
        out,
        ConfigManager::getInstance().setGlobalLobby(playerLocation(*player), &error),
        error,
        "已将当前位置设为全局大厅出生点"
    );
}

void reloadConfigurationCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    std::string configError;
    std::string armoryError;
    std::string shopError;
    bool const  configOk = ConfigManager::getInstance().reload(&configError);
    bool const  armoryOk = armory().reload(armoryError);
    auto& shop = economy::EconomyService::getInstance();
    bool const shopOk = shop.reloadCatalog(&shopError) && armory().ensureShopArmoryBacked(shop.getCatalog(), shopError);
    if (!configOk || !armoryOk || !shopOk) {
        std::string error = "重载存在失败项";
        if (!configOk) error += "\nconfig.json: " + configError;
        if (!armoryOk) error += "\narmory.json / kits.json: " + armoryError;
        if (!shopOk) error += "\nshop.json: " + shopError;
        out.error(error);
        return;
    }
    out.success("已重载配置、军械库、预设套装与商城目录");
}

std::optional<BlockLocation> targetChest(Player const& player, CommandOutput& out) {
    auto const hit = player.traceRay(5.5f, false, true);
    if (hit.mType != HitResultType::Tile) {
        out.error("请近距离对准目标箱子");
        return std::nullopt;
    }
    return BlockLocation{playerLocation(player).dimension, hit.mBlock.x, hit.mBlock.y, hit.mBlock.z};
}

bool isGameUtility(ItemStack const& item) {
    return isFunctionalItem(item)
        || TaczNbtCodec::isRetiredRefitItem(item)
        || TaczNbtCodec::readCustomTag(item, std::string(TaczNbtCodec::kActionTagKey)).has_value();
}

void addArmoryItem(CommandOrigin const& origin, CommandOutput& out, ArmoryAddArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    bool const automatic = detail::toAsciiLower(args.category) == "auto";
    auto cat = parseArmoryCategory(args.category);
    if (!automatic && !cat) {
        out.error("未知军械库分类：{}", args.category);
        return;
    }
    auto const& item = player->getSelectedItem();
    if (item.isNull() || isGameUtility(item)) {
        out.error("请手持可上架的正式物品");
        return;
    }
    std::optional<AttachmentSlot> slot;
    std::string error;
    if (automatic && !armory().resolveAutoCategory(item, cat, slot, error)) {
        out.error(error);
        return;
    }
    bool const  weapon = *cat == ArmoryCategory::Primary || *cat == ArmoryCategory::Secondary;
    bool        bare = false;
    bool        modifiable = true;
    std::string ammoId;
    std::istringstream            options{args.options.mText};
    for (std::string option; options >> option;) {
        if (option == "bare" || option == "--bare" || option == "preset" || option == "--preset") {
            if (!weapon) {
                out.error("仅主、副武器支持 bare/preset 选项");
                return;
            }
            bare = (option == "bare" || option == "--bare");
        } else if (option == "--ammo") {
            if (!weapon || !(options >> ammoId) || ammoId.starts_with("--")) {
                out.error("--ammo 仅用于主、副武器并需提供弹药 ID");
                return;
            }
        } else if (option == "--modifiable") {
            std::string value;
            if (!weapon || !(options >> value) || (value != "true" && value != "false")) {
                out.error("--modifiable 仅用于主、副武器且值为 true/false");
                return;
            }
            modifiable = value == "true";
        } else if (option == "--slot") {
            std::string value;
            std::optional<AttachmentSlot> explicitSlot;
            if (*cat != ArmoryCategory::Attachment || !(options >> value) || !(explicitSlot = parseAttachmentSlot(value))
                || (automatic && explicitSlot != slot)) {
                out.error("--slot 需提供有效且与自动识别结果一致的配件槽位名");
                return;
            }
            slot = explicitSlot;
        } else {
            out.error("未知选项：{}", option);
            return;
        }
    }
    if (weapon && ammoId.empty()) {
        auto const& cfg        = ConfigManager::getInstance().get().tacz;
        auto        detectAmmo = [&](ItemStack const& stack) {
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
    bool const automatic = detail::toAsciiLower(args.category) == "auto";
    auto const cat = parseArmoryCategory(args.category);
    if (!automatic && !cat) {
        out.error("未知军械库分类：{}", args.category);
        return;
    }
    std::optional<AttachmentSlot> slot;
    if (!args.slot.empty() && ((!automatic && cat != ArmoryCategory::Attachment) || !(slot = parseAttachmentSlot(args.slot)))) {
        out.error("仅配件分类支持指定槽位");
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
    std::string              error;
    int const                count = armory().importChestToArmory(*level, *loc, cat, slot, ids, error);
    if (!error.empty()) {
        out.error(error);
        return;
    }
    if (count <= 0) {
        out.error("目标箱内没有可导入的物品");
        return;
    }
    std::string text = "已导入 " + std::to_string(count) + " 件军械库物品：";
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
    respond(out, armory().setWeaponUnlockPrice(args.id, args.killPoints, error), error, "已更新武器解锁价格");
}

void listArmory(CommandOrigin const& origin, CommandOutput& out, ArmoryListArgs const& args) {
    if (!requireOperator(origin, out)) return;
    auto const cat = args.category.empty() ? std::nullopt : parseArmoryCategory(args.category);
    if (!args.category.empty() && !cat) {
        out.error("未知军械库分类：{}", args.category);
        return;
    }
    std::string text;
    for (auto const& item : armory().getAllItems()) {
        if (cat && item.category != *cat) continue;
        if (!text.empty()) text += '\n';
        text += item.id + " — " + item.displayName + " [" + std::string(toString(item.category)) + "]";
        if (item.requiredKills > 0) text += " (解锁 " + std::to_string(item.requiredKills) + " 击杀点)";
        if (!item.enabled) text += " (已禁用)";
    }
    out.success(text.empty() ? "军械库暂无匹配物品" : text);
}

void writeKit(CommandOrigin const& origin, CommandOutput& out, KitWriteArgs const& args, bool update) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    auto const existing = armory().findKit(args.id);
    if (update && !existing) {
        out.error("未找到预设套装：{}", args.id);
        return;
    }
    if (!update && existing) {
        out.error("预设套装已存在，请改用 /bo kit update");
        return;
    }
    std::string        source    = "inv";
    bool               isDefault = existing && existing->isDefault;
    std::istringstream options{args.options.mText};
    for (std::string option; options >> option;) {
        if (option == "default" || option == "--default") {
            isDefault = true;
            continue;
        }
        if (option == "--from" && !(options >> option)) {
            out.error("--from 需指定来源：hand / inv / chest");
            return;
        }
        if (option != "hand" && option != "inv" && option != "chest") {
            out.error("未知套装选项：{}", option);
            return;
        }
        source = option;
    }
    std::string error;
    bool        saved = false;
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

void gameStopCmd(CommandOrigin const& origin, CommandOutput& out, GameStopArgs const& args) {
    if (!requireOperator(origin, out)) return;
    bool force = false;
    if (!args.flag.empty()) {
        if (args.flag == "--force" || args.flag == "force") {
            force = true;
        } else {
            out.error("用法：/bostop [--force]");
            return;
        }
    }
    std::string error;
    if (requestGameStop(force, error)) {
        out.success(
            force ? "已触发强制停服：正在落盘账本并执行 WAL checkpoint 后关闭服务端"
                  : "已触发优雅停服：正在拒绝新连、清理 AI 与玩家、高速全量清图并安全停服"
        );
    } else {
        out.error(error.empty() ? "停服流程已在进行中或无法启动" : error);
    }
}

void registerPlayerCommands(CommandHandle& cmd) {
    cmd.overload().execute(&showMenu);
    cmd.overload().text("menu").execute(&showMenu);
    cmd.overload().text("list").execute(&listRooms);
    cmd.overload<CreateRoomArgs>()
        .text("create")
        .required("templateId")
        .optional("mode")
        .optional("isPrivate")
        .optional("password")
        .execute(&createDynamicRoomCmd);
    cmd.overload<JoinCodeArg>().text("join").required("code").optional("password").execute(&joinCodeCmd);
    cmd.overload<JoinRoomArgs>()
        .text("join")
        .required("target")
        .optional("password")
        .execute(&joinRoomCmd);
    cmd.overload<JoinCodeArg>().text("go").required("code").optional("password").execute(&joinCodeCmd);
    cmd.overload<JoinRoomArgs>()
        .text("go")
        .required("target")
        .optional("password")
        .execute(&joinRoomCmd);
    cmd.overload<JoinCodeArg>().text("spectate").required("code").optional("password").execute(&spectateCodeCmd);
    cmd.overload<RoomArg>().text("spectate").required("room").optional("password").execute(&spectateRoomCmd);
    cmd.overload().text("quit").execute(&quitRoomCmd);
    cmd.overload().text("ready").execute(&toggleReadyCmd);
    cmd.overload().text("objective").execute(&interactObjectiveCmd);
    cmd.overload().text("loadout").execute(&showLoadoutCmd);
    cmd.overload().text("shop").execute(&showShop);
    cmd.overload().text("supply").execute(&showSupply);
    cmd.overload().text("wallet").execute(&showWalletCmd);
    cmd.overload().text("points").execute(&showWalletCmd);
}

void adminPanelCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    if (!AdminFormMenu::openNativePanel(*player)) out.error("请先退出当前房间，并确保配套客户端已就绪");
    else out.success("已打开管理员终端");
}

void adminFormCmd(CommandOrigin const& origin, CommandOutput& out) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player) return;
    if (!AdminFormMenu::openAdminFormHub(*player)) out.error("请先退出当前房间，并确保配套客户端已就绪");
    else out.success("已打开管理员表单");
}

void editTemplateCmd(CommandOrigin const& origin, CommandOutput& out, IdArg const& args) {
    if (!requireOperator(origin, out)) return;
    auto* player = requirePlayer(origin, out);
    if (!player || !requireUnoccupied(*player, out)) return;
    std::string error;
    respond(out, setup().startEditTemplate(*player, args.id, error), error, "正在加载模板至 1000 格编辑区");
}

void maintainTemplateCmd(CommandOrigin const& origin, CommandOutput& out, TemplateRuleArgs const& args) {
    if (!requireOperator(origin, out)) return;
    std::string error;
    respond(out, rooms().templates().setMaintenance(args.id, args.value, error), error, "已更新模板维护模式");
}

void registerAdminCommands(CommandHandle& cmd) {
    cmd.overload<IdArg>().text("template").text("edit").required("id").execute(&editTemplateCmd);
    cmd.overload<TemplateRuleArgs>().text("template").text("maintenance").required("id").required("value").execute(&maintainTemplateCmd);
    cmd.overload().text("admin").execute(&adminPanelCmd);
    cmd.overload().text("admin").text("form").execute(&adminFormCmd);
    cmd.overload().text("form").execute(&adminFormCmd);
    cmd.overload<TemplateCreateArgs>()
        .text("template")
        .text("create")
        .required("id")
        .required("name")
        .optional("modes")
        .execute(&createTemplateCmd);
    cmd.overload().text("template").text("list").execute(&listTemplatesCmd);
    cmd.overload<TemplateRuleArgs>()
        .text("template")
        .text("rule")
        .required("id")
        .required("key")
        .required("value")
        .execute(&setTemplateRuleCmd);
    cmd.overload<IdArg>().text("template").text("delete").required("id").execute(&deleteTemplateCmd);
    cmd.overload().text("lobby").text("edit").execute(&editLobbyCmd);
    cmd.overload().text("setlobby").execute(&setLobbyCmd);
    cmd.overload().text("save").execute(&saveSetupCmd);
    cmd.overload().text("undo").execute(&undoSetupCmd);
    cmd.overload().text("cancel").execute(&cancelSetupCmd);
    cmd.overload<ForceArgs>().text("force").required("action").required("room").execute(&forceRoomCmd);
    cmd.overload().text("reload").execute(&reloadConfigurationCmd);
}

void registerArmoryCommands(CommandHandle& cmd) {
    cmd.overload<ArmoryAddArgs>()
        .text("armory")
        .text("add")
        .required("category")
        .required("id")
        .required("name")
        .optional("options")
        .execute(&addArmoryItem);
    cmd.overload<ArmoryCategoryArgs>()
        .text("armory")
        .text("import-chest")
        .required("category")
        .optional("slot")
        .execute(&importArmoryChest);
    cmd.overload<ArmoryPriceArgs>()
        .text("armory")
        .text("price")
        .required("id")
        .required("killPoints")
        .execute(&priceWeapon);
    cmd.overload<IdArg>().text("armory").text("remove").required("id").execute(&removeArmoryItem);
    cmd.overload<ArmoryListArgs>()
        .text("armory")
        .text("list")
        .optional("category")
        .execute(&listArmory);
    cmd.overload<KitWriteArgs>()
        .text("kit")
        .text("create")
        .required("id")
        .required("name")
        .optional("options")
        .execute(&createKit);
    cmd.overload<KitWriteArgs>()
        .text("kit")
        .text("update")
        .required("id")
        .required("name")
        .optional("options")
        .execute(&updateKit);
    cmd.overload<IdArg>().text("kit").text("delete").required("id").execute(&deleteKit);
    cmd.overload().text("kit").text("list").execute(&listKits);
}

} // namespace

void registerGameCommands(GameCommandCallbacks callbacks) {
    sCallbacks = std::move(callbacks);
    sActive    = true;
    if (sRegistered) return;

    auto& registrar = ll::command::CommandRegistrar::getServerInstance();
    auto  gameDesc  = i18n::tr("cmd.game.desc");
    if (gameDesc.empty() || gameDesc == "cmd.game.desc") {
        gameDesc = "基岩行动 (Bedrock Ops) 枪战竞技：动态房间、枪匠改枪、商城与模板管理";
    }
    auto& cmd = registrar.getOrCreateCommand("bo", gameDesc, CommandPermissionLevel::Any);
    registerPlayerCommands(cmd);
    registerAdminCommands(cmd);
    registerArmoryCommands(cmd);

    auto stopDesc = i18n::tr("cmd.gamestop.desc");
    if (stopDesc.empty() || stopDesc == "cmd.gamestop.desc") {
        stopDesc = "基岩行动 (Bedrock Ops) 优雅停服（清理 AI/玩家、高速清图并 WAL 落盘，支持 --force）";
    }
    auto& stopCmd = registrar.getOrCreateCommand("bostop", stopDesc, CommandPermissionLevel::GameDirectors);
    stopCmd.overload<GameStopArgs>().optional("flag").execute(&gameStopCmd);

    sRegistered = true;
}

void clearGameCommandCallbacks() {
    sActive     = false;
    sCallbacks  = {};
    sRegistered = false;
}

} // namespace gamemod_tacz
