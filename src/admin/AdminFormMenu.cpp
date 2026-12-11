#include "admin/AdminFormMenu.h"

#include "armory/ArmoryManager.h"
#include "armory/TaczNbtCodec.h"
#include "core/Config.h"
#include "core/I18n.h"
#include "economy/EconomyService.h"
#include "items/FunctionalItems.h"
#include "net/ServerNetGateway.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"

#include "ll/api/form/CustomForm.h"
#include "ll/api/form/SimpleForm.h"
#include "ll/api/service/Bedrock.h"
#include "mc/platform/UUID.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/Level.h"
#include "mc/world/phys/HitResult.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fmt/format.h>
#include <iterator>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gamemod_tacz {

bool isOpPlayer(Player const& player) {
    return player.isOperator() || player.getCommandPermissionLevel() >= CommandPermissionLevel::GameDirectors;
}

namespace {
using json = nlohmann::json;
using ll::form::CustomForm;
using ll::form::CustomFormResult;
using ll::form::SimpleForm;
using Results = CustomFormResult::value_type;
using Button = std::pair<std::string, std::function<void(Player&)>>;

AdminFormMenu::Callbacks callbacks;
std::uint64_t nextTicket = 0;
std::unordered_map<std::string, std::uint64_t> tickets;

RoomManager& rooms() { return RoomManager::getInstance(); }
ArmoryManager& armory() { return ArmoryManager::getInstance(); }
SetupSessionManager& setup() { return SetupSessionManager::getInstance(); }
economy::EconomyService& shop() { return economy::EconomyService::getInstance(); }

std::pair<std::string, std::uint64_t> issue(Player const& player) {
    auto const uuid = player.getUuid().asString();
    auto const ticket = ++nextTicket;
    tickets[uuid] = ticket;
    return {uuid, ticket};
}

Player* consume(std::string const& uuid, std::uint64_t ticket, Player const& sender) {
    if (sender.getUuid().asString() != uuid) return nullptr;
    auto const it = tickets.find(uuid);
    if (it == tickets.end() || it->second != ticket) return nullptr;
    tickets.erase(it);
    auto level = ll::service::getLevel();
    auto* player = level ? level->getPlayer(mce::UUID::fromString(uuid)) : nullptr;
    return player && player == &sender && isOpPlayer(*player) && AdminFormMenu::canOpen(*player) ? player : nullptr;
}

void menu(Player& player, std::string const& title, std::string const& content, std::vector<Button> buttons) {
    auto [uuid, ticket] = issue(player);
    SimpleForm form(title, content);
    for (auto const& button : buttons) form.appendButton(button.first);
    form.sendTo(player, [uuid = std::move(uuid), ticket, buttons = std::move(buttons)](Player& sender, int index, ll::form::FormCancelReason cancelled) {
        auto* op = consume(uuid, ticket, sender);
        if (!op || cancelled || index < 0 || static_cast<std::size_t>(index) >= buttons.size()) return;
        try { buttons[static_cast<std::size_t>(index)].second(*op); }
        catch (std::exception const& e) { op->sendMessage(std::string("管理操作失败：") + e.what()); }
    });
}

template <class Submit>
void custom(Player& player, CustomForm& form, Submit submit) {
    auto [uuid, ticket] = issue(player);
    form.sendTo(player, [uuid = std::move(uuid), ticket, submit = std::move(submit)](
        Player& sender, CustomFormResult const& values, ll::form::FormCancelReason cancelled
    ) {
        auto* op = consume(uuid, ticket, sender);
        if (!op || cancelled || !values) return;
        try { submit(*op, *values); }
        catch (std::exception const& e) { op->sendMessage(std::string("表单输入无效：") + e.what()); }
    });
}

bool command(Player& player, json const& payload) {
    return AdminFormMenu::canOpen(player) && callbacks.execute && callbacks.execute(player, payload);
}

bool saved(Player& player, bool ok, std::string message, bool catalog = false, bool roomList = false) {
    return command(player, {{"op", "form_saved"}, {"ok", ok}, {"message", std::move(message)},
                            {"catalogChanged", catalog}, {"roomsChanged", roomList}});
}

std::string text(Results const& values, char const* name, std::size_t limit = 256) {
    auto const& s = std::get<std::string>(values.at(name));
    if (s.size() > limit || s.find('\0') != std::string::npos) throw std::runtime_error(std::string("字段过长或非法：") + name);
    return s;
}

bool toggle(Results const& values, char const* name) {
    // LeviLamina CustomFormElementResult stores its boolean as uint64.
    return std::get<uint64>(values.at(name)) != 0;
}

template <class Number>
Number number(Results const& values, char const* name, Number minimum, Number maximum) {
    auto const s = text(values, name, 32);
    Number out{};
    auto const [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    if (ec != std::errc{} || end != s.data() + s.size() || !std::isfinite(static_cast<double>(out)) || out < minimum || out > maximum) {
        throw std::runtime_error(std::string("数值不合法或超出范围：") + name);
    }
    return out;
}

std::size_t option(std::vector<std::string> const& choices, std::string_view selected) {
    auto const it = std::ranges::find(choices, selected);
    return it == choices.end() ? 0 : static_cast<std::size_t>(it - choices.begin());
}

std::vector<std::string> const categories{"auto", "primary", "secondary", "melee", "tactical", "attachment"};
std::vector<std::string> const shopCategories{"primary", "secondary", "melee", "tactical", "attachment", "preset", "supply"};
std::vector<std::string> const tiers{"自动", "scope", "muzzle", "stock", "grip", "extended_mag", "laser"};
std::vector<std::string> const currencies{"kill_points", "arena_coins"};

bool availableForCapture(Player& player) {
    if (!setup().isInSetup(player.getUuid().asString())) return true;
    player.sendMessage("请先结束当前选点会话，再采集背包、物品或箱子");
    return false;
}

BlockLocation chest(Player const& player) {
    auto const hit = player.traceRay(5.5f, false, true);
    if (hit.mType != HitResultType::Tile) throw std::runtime_error("请在打开表单前近距离对准目标箱子");
    return {playerLocation(player).dimension, hit.mBlock.x, hit.mBlock.y, hit.mBlock.z};
}

void confirm(Player& player, std::string const& content, std::function<void(Player&)> execute) {
    menu(player, "确认管理员操作", content, {{"确认", std::move(execute)}, {"取消", [](Player&) {}}});
}

void setupMenu(Player& player);
void lobbyMenu(Player& player);
void templateMenu(Player& player);
void armoryMenu(Player& player);
void shopMenu(Player& player);
void kitMenu(Player& player);
void roomMenu(Player& player);

void createTemplate(Player& player) {
    CustomForm form("新建地图模板");
    form.appendInput("id", "模板 ID", "arena_id")
        .appendInput("displayName", "显示名称")
        .appendToggle("tdm", "团队死斗", true)
        .appendToggle("dom", "据点争夺")
        .appendToggle("snd", "爆破")
        .appendToggle("ffa", "个人死斗");
    custom(player, form, [](Player& op, Results const& values) {
        std::vector<std::string> modes;
        for (auto const* mode : {"tdm", "dom", "snd", "ffa"}) if (toggle(values, mode)) modes.emplace_back(mode);
        std::string error;
        bool const ok = setup().startTemplate(op, text(values, "id", 64), text(values, "displayName", 128), std::move(modes), error);
        if (saved(op, ok, ok ? "已进入选点模式：可用热栏工具选点，或在 /bo admin form 打开选点操控" : error)) setupMenu(op);
    });
}

std::string cornerText(json const& corner) {
    if (corner.is_null()) return "未设置";
    return fmt::format("({}, {}, {}) / 维度 {}", corner.at("x").get<int>(), corner.at("y").get<int>(),
        corner.at("z").get<int>(), corner.at("dim").get<int>());
}

void setupMenu(Player& player) {
    auto const state = setup().activeSessionSnapshot(player.getUuid().asString());
    if (!state.value("active", false)) {
        menu(player, "选点操控", "当前没有编辑会话", {{"返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); }}});
        return;
    }
    auto content = fmt::format("{}\n角点 A：{}\n角点 B：{}\n{}×{}×{}\n集结：{}｜红队：{}｜蓝队：{}｜中立：{}｜目标：{}",
        state.at("displayName").get<std::string>(), cornerText(state.at("cornerA")), cornerText(state.at("cornerB")),
        state.at("sizeX").get<int>(), state.at("sizeY").get<int>(), state.at("sizeZ").get<int>(),
        state.at("hasGather").get<bool>() ? "已设置" : "未设置", state.at("redCount").get<int>(), state.at("blueCount").get<int>(),
        state.at("ffaCount").get<int>(), state.at("objectiveCount").get<int>());
    std::vector<Button> buttons;
    auto action = [&](std::string label, std::string key) {
        buttons.emplace_back(std::move(label), [key = std::move(key)](Player& p) {
            if (command(p, {{"op", "setup_action"}, {"action", key}}) && key != "save" && key != "cancel") setupMenu(p);
        });
    };
    action("锁定角点 A（准星）", "corner_a");
    action("锁定角点 B（准星）", "corner_b");
    action("将脚下设为集结 / 大厅出生点", "gather");
    if (!state.value("lobby", false)) {
        action("新增红队出生点", "red");
        action("新增蓝队出生点", "blue");
        auto const modes = state.value("modes", std::vector<std::string>{});
        if (std::ranges::find(modes, "dom") != modes.end()) {
            action("设置据点 A", "capture_a");
            action("设置据点 B", "capture_b");
            action("设置据点 C", "capture_c");
        }
        if (std::ranges::find(modes, "snd") != modes.end()) {
            action("设置包点 A", "bomb_a");
            action("设置包点 B", "bomb_b");
        }
        if (std::ranges::find(modes, "ffa") != modes.end()) action("新增中立出生点", "neutral");
    }
    action("撤销", "undo");
    action("保存选点", "save");
    buttons.emplace_back("取消选点", [](Player& p) {
        confirm(p, "放弃当前未保存的选点？", [](Player& op) { (void)command(op, {{"op", "setup_action"}, {"action", "cancel"}}); });
    });
    buttons.emplace_back("返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); });
    menu(player, "选点操控", content, std::move(buttons));
}

void lobbyMenu(Player& player) {
    auto const& cfg = ConfigManager::getInstance().get();
    auto const& spawn = cfg.globalLobby.spawn;
    menu(player, "大厅管理", cfg.globalLobby.configured
        ? fmt::format("出生点 ({:.1f}, {:.1f}, {:.1f}) / 维度 {}\n保护：{}", spawn.x, spawn.y, spawn.z, spawn.dimension,
                      cfg.lobbyBounds.enabled ? "保护盒" : "半径 / 未启用保护") : "尚未配置大厅", {
        {"将当前位置设为大厅出生点", [](Player& p) { (void)command(p, {{"op", "set_lobby"}}); }},
        {"进入大厅边界选点", [](Player& p) { if (command(p, {{"op", "edit_lobby"}})) setupMenu(p); }},
        {"查看 / 操控当前选点", &setupMenu},
        {"返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); }},
    });
}

void templateDetails(Player& player, std::string const& id) {
    auto const item = rooms().templates().getTemplate(id);
    if (!item) { player.sendMessage("地图模板不存在"); return; }
    auto rule = [id](std::string key, bool value) -> std::function<void(Player&)> {
        return [id, key = std::move(key), value](Player& p) {
            if (command(p, {{"op", "template_rule"}, {"id", id}, {"key", key}, {"value", value}})) templateDetails(p, id);
        };
    };
    menu(player, "模板：" + item->displayName, fmt::format("{} · {}×{}×{} · 上限 {} 人{}", id, item->sizeX,
        item->sizeY, item->sizeZ, item->maxPlayers, rooms().templateInUse(id) ? "\n模板被槽位占用，暂不可修改" : ""), {
        {item->allowExplosionDestroy ? "禁用爆炸破坏上限" : "允许爆炸破坏上限", rule("allowExplosionDestroy", !item->allowExplosionDestroy)},
        {item->allowGlassBreak ? "禁用碎玻璃上限" : "允许碎玻璃上限", rule("allowGlassBreak", !item->allowGlassBreak)},
        {"编辑此模板（铺放到编辑区）", [id](Player& p) {
            (void)command(p, {{"op", "template_edit"}, {"id", id}});
        }},
        {item->maintenance ? "退出维护模式" : "进入维护模式", [id, maintenance = !item->maintenance](Player& p) {
            if (command(p, {{"op", "template_maintenance"}, {"id", id}, {"maintenance", maintenance}})) templateDetails(p, id);
        }},
        {"删除模板", [id](Player& p) { confirm(p, "删除地图模板 " + id + "？", [id](Player& op) {
            if (command(op, {{"op", "template_delete"}, {"id", id}})) templateMenu(op);
        }); }},
        {"返回模板管理", &templateMenu},
    });
}

void templateMenu(Player& player) {
    std::vector<Button> buttons{{"创建地图模板", &createTemplate}, {"查看 / 操控当前选点", &setupMenu}};
    for (auto const& item : rooms().templates().listTemplates()) {
        buttons.emplace_back(item.displayName + " / " + item.id, [id = item.id](Player& p) { templateDetails(p, id); });
    }
    buttons.emplace_back("返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); });
    menu(player, "模板与选点管理", "选择模板，或创建并开始录制 SGPK 地图。", std::move(buttons));
}

void heldArmoryForm(Player& player) {
    CustomForm form("手持物品入库");
    form.appendDropdown("category", "分类（auto：手枪→副武器，其他枪→主武器，配件自动分槽）", categories)
        .appendInput("id", "军械库 ID")
        .appendInput("name", "显示名称（留空自动识别）")
        .appendToggle("bare", "作为裸枪（移除原有配件）")
        .appendToggle("allowModify", "允许改装", true)
        .appendDropdown("slot", "配件槽位", tiers)
        .appendInput("ammoId", "默认弹药 ID（留空自动识别）")
        .appendInput("requiredKills", "解锁击杀点（主/副武器）", {}, "0")
        .appendToggle("syncShop", "同步上架到商城")
        .appendDropdown("currency", "商城币种", currencies)
        .appendInput("price", "商城售价", {}, "0");
    custom(player, form, [](Player& op, Results const& values) {
        if (!availableForCapture(op)) return;
        auto const id = text(values, "id", 128);
        auto const name = text(values, "name", 128);
        auto const category = text(values, "category");
        auto cat = parseArmoryCategory(category);
        auto const slotName = text(values, "slot");
        auto slot = parseAttachmentSlot(slotName);
        auto const kills = number(values, "requiredKills", 0, 1'000'000);
        auto const ammo = text(values, "ammoId");
        bool const bare = toggle(values, "bare"), syncShop = toggle(values, "syncShop");
        auto const& held = op.getSelectedItem();
        if (id.empty() || armory().findItem(id) || (category != "auto" && !cat) || held.isNull() || isFunctionalItem(held)) {
            (void)saved(op, false, "请手持有效物品，并填写未占用的军械库 ID 和有效分类");
            return;
        }
        std::string error;
        if (category == "auto") {
            std::optional<AttachmentSlot> detectedSlot;
            if (!armory().resolveAutoCategory(held, cat, detectedSlot, error)) {
                (void)saved(op, false, std::move(error));
                return;
            }
            if (slotName != tiers.front() && (!slot || slot != detectedSlot)) {
                (void)saved(op, false, "选定的配件槽位与自动识别结果不一致");
                return;
            }
            slot = detectedSlot;
        }
        bool const weapon = *cat == ArmoryCategory::Primary || *cat == ArmoryCategory::Secondary;
        if ((!weapon && (kills != 0 || bare || !ammo.empty())) || (slotName != tiers.front() && (!slot || *cat != ArmoryCategory::Attachment))) {
            (void)saved(op, false, "解锁价、裸枪和弹药仅适用于武器，配件槽位仅适用于配件");
            return;
        }
        auto const currency = text(values, "currency");
        auto const price = syncShop ? number<std::int64_t>(values, "price", 0, INT64_MAX) : 0;
        if (syncShop && shop().getCatalog().findItem(id)) {
            (void)saved(op, false, "相同的商城 SKU 已存在，请使用商城编辑表单");
            return;
        }
        if (syncShop && std::ranges::find(currencies, currency) == currencies.end()) {
            (void)saved(op, false, "商城币种无效");
            return;
        }
        if (!armory().addItemFromStack(held, *cat, id, name, bare, weapon && toggle(values, "allowModify"), slot, ammo, error)) {
            (void)saved(op, false, std::move(error));
            return;
        }
        if (kills != 0 && !armory().setWeaponUnlockPrice(id, kills, error)) {
            (void)saved(op, false, "已入库，但设置解锁价失败：" + error, true);
            return;
        }
        if (syncShop) {
            if (!command(op, {{"op", "armory_to_shop"}, {"id", id}, {"currency", currency}, {"price", price}})) {
                (void)saved(op, false, "军械库已保存，商城上架失败；可从军械库详情重试", true);
            }
        } else (void)saved(op, true, "已入库：" + id, true);
    });
}

void importChestForm(Player& player) {
    CustomForm form("准星箱子批量导入");
    form.appendDropdown("category", "分类（auto：手枪→副武器，其他枪→主武器，配件自动分槽）", categories).appendDropdown("slot", "默认配件槽位", tiers);
    custom(player, form, [](Player& op, Results const& values) {
        if (!availableForCapture(op)) return;
        auto const category = text(values, "category");
        auto const cat = parseArmoryCategory(category);
        bool const automatic = category == "auto";
        auto const slotName = text(values, "slot");
        auto const slot = parseAttachmentSlot(slotName);
        if ((!automatic && !cat) || (slotName != tiers.front() && (!slot || (!automatic && cat != ArmoryCategory::Attachment)))) {
            (void)saved(op, false, "请选择有效分类；仅配件支持指定槽位");
            return;
        }
        std::vector<std::string> ids;
        std::string error;
        auto const count = armory().importChestToArmory(op.getLevel(), chest(op), cat, slot, ids, error);
        bool const ok = error.empty() && count > 0;
        if (error.empty()) error = ok ? "已导入 " + std::to_string(count) + " 件物品" : "箱子内没有可导入的物品";
        (void)saved(op, ok, std::move(error), count > 0);
    });
}

bool editShopForm(Player& player, std::string const& sku, std::string const& armoryId) {
    auto const catalog = shop().getCatalog();
    auto const* existing = sku.empty() ? nullptr : catalog.findItem(sku);
    if (!sku.empty() && !existing) return false;
    economy::ShopItem initial = existing ? *existing : economy::ShopItem{};
    if (!armoryId.empty() && !existing) {
        auto const row = armory().findItem(armoryId);
        if (!row || !row->enabled) return false;
        initial.itemId = row->id;
        initial.skuId = row->id;
        initial.displayName = ArmoryManager::displayLabel(*row);
        json(toString(row->category)).get_to(initial.category);
        if (auto const* duplicate = catalog.findItem(row->id); duplicate && duplicate->permanent && duplicate->itemId == row->id) {
            return editShopForm(player, duplicate->skuId, {});
        }
    }
    CustomForm form(existing ? "编辑商城商品" : "新增商城商品");
    form.appendInput("skuId", existing ? "SKU（编辑时不可改名）" : "SKU", {}, initial.skuId)
        .appendInput("itemId", "关联军械库 ID（预设分类填写套装 ID）", {}, initial.itemId)
        .appendDropdown("category", "商城分类", shopCategories, option(shopCategories, economy::toString(initial.category)))
        .appendInput("displayName", "显示名称", {}, initial.displayName)
        .appendInput("description", "商品描述", {}, initial.description)
        .appendDropdown("currency", "币种", currencies, option(currencies, economy::toString(initial.currency)))
        .appendInput("price", "售价", {}, std::to_string(initial.price))
        .appendInput("originalPrice", "原价（0 = 不展示）", {}, std::to_string(initial.originalPrice))
        .appendInput("limitPerPlayer", "每位玩家限购（0 = 不限）", {}, std::to_string(initial.limitPerPlayer))
        .appendInput("prerequisiteItemId", "前置物品 ID（可留空）", {}, initial.prerequisiteItemId)
        .appendToggle("enabled", "启用", initial.enabled);
    custom(player, form, [sku, initial = std::move(initial)](Player& op, Results const& values) {
        economy::ShopItem item = initial;
        item.skuId = text(values, "skuId");
        item.itemId = text(values, "itemId");
        json(text(values, "category")).get_to(item.category);
        item.displayName = text(values, "displayName", 256);
        item.description = text(values, "description", 2048);
        json(text(values, "currency")).get_to(item.currency);
        item.price = number<std::int64_t>(values, "price", 0, INT64_MAX);
        item.originalPrice = number<std::int64_t>(values, "originalPrice", 0, INT64_MAX);
        item.limitPerPlayer = number<std::int64_t>(values, "limitPerPlayer", 0, INT64_MAX);
        item.prerequisiteItemId = text(values, "prerequisiteItemId");
        item.enabled = toggle(values, "enabled");
        auto const active = shop().getCatalog();
        auto const* stored = active.findItem(item.skuId);
        if ((sku.empty() && stored) || (!sku.empty() && (item.skuId != sku || !stored || *stored != initial))) {
            (void)saved(op, false, "SKU 重复、被修改或商品已更新；请重新打开表单");
            return;
        }
        if (sku.empty() || initial.itemId != item.itemId || initial.category != item.category) {
            bool linked = false;
            if (item.category == economy::ShopCategory::Preset) {
                auto const kit = armory().findKit(item.itemId);
                linked = kit && kit->enabled;
            } else if (item.category != economy::ShopCategory::Supply) {
                auto const armoryItem = armory().findItem(item.itemId);
                linked = item.permanent && armoryItem && armoryItem->enabled
                    && toString(armoryItem->category) == economy::toString(item.category);
            }
            if (!linked) {
                (void)saved(op, false, "商品必须关联启用且分类一致的军械或预设套装；消耗品表单仅编辑既有商品");
                return;
            }
        }
        std::string error;
        bool const ok = shop().upsertShopItem(item, &error);
        (void)saved(op, ok, ok ? "商城目录已保存：" + item.skuId : error, ok);
    });
    return true;
}

void armoryDetails(Player& player, std::string const& id) {
    auto const item = armory().findItem(id);
    if (!item) { player.sendMessage("军械库物品不存在"); return; }
    std::vector<Button> buttons{
        {"上架到商城", [id](Player& p) { (void)command(p, {{"op", "armory_to_shop"}, {"id", id}}); }},
        {"移除物品", [id](Player& p) { confirm(p, "移除军械库物品 " + id + "？", [id](Player& op) {
            if (command(op, {{"op", "armory_remove"}, {"id", id}})) armoryMenu(op);
        }); }},
    };
    if (item->category == ArmoryCategory::Primary || item->category == ArmoryCategory::Secondary) {
        bool const makePrimary = item->category == ArmoryCategory::Secondary;
        buttons.emplace_back(makePrimary ? "切换为主武器" : "切换为副武器", [id, makePrimary](Player& op) {
            if (command(op, {{"op", "armory_set_category"}, {"id", id}, {"category", makePrimary ? "primary" : "secondary"}})) {
                armoryDetails(op, id);
            }
        });
    }
    buttons.emplace_back("返回军械库", &armoryMenu);
    menu(player, "军械库：" + ArmoryManager::displayLabel(*item),
         fmt::format("{} / {} / {}", id, toString(item->category), item->taczEntityId), std::move(buttons));
}

void armoryMenu(Player& player) {
    std::vector<Button> buttons{{"手持物品入库", &heldArmoryForm}, {"准星箱子批量导入", &importChestForm}};
    for (auto const& row : armory().getAllItems()) {
        buttons.emplace_back(ArmoryManager::displayLabel(row) + " / " + row.id, [id = row.id](Player& op) { armoryDetails(op, id); });
    }
    buttons.emplace_back("返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); });
    menu(player, "军械库入库与管理", "从实际手持或准星箱子采集物品，或管理已入库项目。", std::move(buttons));
}

void shopDetails(Player& player, std::string const& sku) {
    auto const catalog = shop().getCatalog();
    auto const* item = catalog.findItem(sku);
    if (!item) { player.sendMessage("商城商品不存在"); return; }
    menu(player, "商城：" + item->displayName, fmt::format("{} / {} · {} {}", sku, item->itemId, item->price, economy::toString(item->currency)), {
        {"编辑商品", [sku](Player& p) { if (!editShopForm(p, sku, {})) p.sendMessage("商城商品不存在"); }},
        {item->enabled ? "禁用" : "启用", [sku, enabled = !item->enabled](Player& p) {
            if (command(p, {{"op", "shop_toggle"}, {"skuId", sku}, {"enabled", enabled}})) shopDetails(p, sku);
        }},
        {"删除商品", [sku](Player& p) { confirm(p, "删除商城 SKU " + sku + "？（既有购买记录保留）", [sku](Player& op) {
            if (command(op, {{"op", "shop_delete"}, {"skuId", sku}})) shopMenu(op);
        }); }},
        {"返回商城", &shopMenu},
    });
}

void shopMenu(Player& player) {
    std::vector<Button> buttons{{"新增商品", [](Player& p) { (void)editShopForm(p, {}, {}); }}};
    auto const catalog = shop().getCatalog();
    for (auto const& item : catalog.items) {
        buttons.emplace_back(item.displayName + " / " + item.skuId, [sku = item.skuId](Player& p) { shopDetails(p, sku); });
    }
    buttons.emplace_back("返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); });
    menu(player, "商城上架与管理", "选择商品查看、编辑、启停或删除。", std::move(buttons));
}

void createKitForm(Player& player) {
    CustomForm form("创建预设套装");
    form.appendDropdown("source", "采集来源", {"hand", "inv", "chest"}, 1)
        .appendInput("id", "套装 ID")
        .appendInput("name", "显示名称")
        .appendToggle("isDefault", "设为默认套装");
    custom(player, form, [](Player& op, Results const& values) {
        if (!availableForCapture(op)) return;
        auto const source = text(values, "source");
        auto const id = text(values, "id", 128);
        auto const name = text(values, "name", 128);
        bool const isDefault = toggle(values, "isDefault");
        if (id.empty() || name.empty() || armory().findKit(id)) {
            (void)saved(op, false, "请填写未占用的套装 ID 和非空显示名称");
            return;
        }
        std::string error;
        bool ok = false;
        if (source == "hand") ok = armory().createOrUpdateKitFromHand(op, id, name, isDefault, error);
        else if (source == "inv") ok = armory().createOrUpdateKitFromInventory(op, id, name, isDefault, error);
        else if (source == "chest") ok = armory().createOrUpdateKitFromChest(op.getLevel(), chest(op), id, name, isDefault, error);
        else error = "无效的套装采集来源";
        (void)saved(op, ok, ok ? "已创建套装：" + id : error, ok);
    });
}

void kitMenu(Player& player) {
    std::vector<Button> buttons{{"录入预设套装", &createKitForm}};
    for (auto const& kit : armory().getAllKits()) {
        buttons.emplace_back(kit.displayName + " / " + kit.id + (kit.isDefault ? "（默认）" : ""), [id = kit.id](Player& op) {
            confirm(op, "删除预设套装 " + id + "？", [id](Player& p) {
                if (command(p, {{"op", "kit_delete"}, {"id", id}})) kitMenu(p);
            });
        });
    }
    buttons.emplace_back("返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); });
    menu(player, "预设套装管理", "选择套装可删除，或从手持、背包和箱子录入新的套装。", std::move(buttons));
}

void configForm(Player& player) {
    auto const& cfg = ConfigManager::getInstance().get();
    auto const& d = cfg.defaults;
    auto const& t = cfg.tacz;
    auto const oldLanguage = cfg.language;
    auto const oldDefaults = d;
    auto const oldTacz = t;
    CustomForm form("编辑插件配置");
    form.appendDropdown("language", "默认语言", {"zh_CN", "en_US"}, cfg.language == "en_US" ? 1 : 0)
        .appendInput("maxPlayers", "默认最大人数（≤64 的偶数）", {}, std::to_string(d.maxPlayers))
        .appendInput("minPlayers", "默认最小人数", {}, std::to_string(d.minPlayers))
        .appendInput("countdownSec", "开局倒计时（秒）", {}, std::to_string(d.countdownSec))
        .appendInput("targetScore", "目标分", {}, std::to_string(d.targetScore))
        .appendInput("matchDurationSec", "对局时长（秒）", {}, std::to_string(d.matchDurationSec))
        .appendInput("respawnDelaySec", "复活延迟（秒）", {}, std::to_string(d.respawnDelaySec))
        .appendInput("spawnProtectionSec", "出生保护（秒）", {}, fmt::format("{}", d.spawnProtectionSec))
        .appendToggle("friendlyFire", "友伤", d.friendlyFire)
        .appendToggle("allowJoinInProgress", "允许中途加入", d.allowJoinInProgress)
        .appendToggle("enforceTeamBalance", "强制队伍平衡", d.enforceTeamBalance)
        .appendToggle("blockExplosiveTerrainDamage", "默认阻止爆炸地形破坏", t.blockExplosiveTerrainDamage)
        .appendToggle("blockBulletGlassBreak", "默认阻止弹道碎玻璃", t.blockBulletGlassBreak)
        .appendToggle("provideSpareAmmoInBoxes", "发放备弹箱", t.provideSpareAmmoInBoxes);
    custom(player, form, [oldLanguage, oldDefaults, oldTacz](Player& op, Results const& values) {
        auto& manager = ConfigManager::getInstance();
        auto const previous = manager.get();
        if (previous.language != oldLanguage || previous.defaults != oldDefaults || previous.tacz != oldTacz) {
            (void)saved(op, false, "配置已被修改，请重新打开表单");
            return;
        }
        auto candidate = previous;
        candidate.language = text(values, "language");
        if (candidate.language != "zh_CN" && candidate.language != "en_US") throw std::runtime_error("未知默认语言");
        auto& defaults = candidate.defaults;
        defaults.maxPlayers = number(values, "maxPlayers", 2, 64);
        defaults.minPlayers = number(values, "minPlayers", 2, 64);
        defaults.countdownSec = number(values, "countdownSec", 3, 300);
        defaults.targetScore = number(values, "targetScore", 1, 1'000'000);
        defaults.matchDurationSec = number(values, "matchDurationSec", 1, 86'400);
        defaults.respawnDelaySec = number(values, "respawnDelaySec", 0, 300);
        defaults.spawnProtectionSec = number(values, "spawnProtectionSec", 0.0f, 300.0f);
        defaults.friendlyFire = toggle(values, "friendlyFire");
        defaults.allowJoinInProgress = toggle(values, "allowJoinInProgress");
        defaults.enforceTeamBalance = toggle(values, "enforceTeamBalance");
        candidate.tacz.blockExplosiveTerrainDamage = toggle(values, "blockExplosiveTerrainDamage");
        candidate.tacz.blockBulletGlassBreak = toggle(values, "blockBulletGlassBreak");
        candidate.tacz.provideSpareAmmoInBoxes = toggle(values, "provideSpareAmmoInBoxes");
        std::string error;
        if (!validateRoomParams(GameModeType::TeamDeathmatch, defaults.maxPlayers, defaults.minPlayers,
            defaults.countdownSec, defaults.waitTimeoutSec, error)) {
            (void)saved(op, false, std::move(error));
            return;
        }
        manager.mutableConfig() = std::move(candidate);
        if (!manager.save(&error)) {
            manager.mutableConfig() = previous;
            (void)saved(op, false, std::move(error));
            return;
        }
        i18n::setDefaultLocale(manager.get().language);
        (void)saved(op, true, "已保存插件配置；房间默认规则用于之后创建的房间", false, true);
    });
}

void grantForm(Player& player) {
    CustomForm form("发放测试货币");
    form.appendInput("target", "在线玩家准确名称或 UUID（留空发给自己）")
        .appendInput("killPoints", "击杀点", {}, "0")
        .appendInput("arenaCoins", "竞技币", {}, "0");
    custom(player, form, [](Player& op, Results const& values) {
        auto const target = text(values, "target");
        auto const points = number<std::int64_t>(values, "killPoints", 0, 1'000'000'000);
        auto const coins = number<std::int64_t>(values, "arenaCoins", 0, 1'000'000'000);
        auto uuid = target.empty() ? op.getUuid().asString() : std::string{};
        if (!target.empty()) op.getLevel().forEachPlayer(std::function<bool(Player&)>{[&](Player& candidate) {
            if (!candidate.isSimulatedPlayer() && (candidate.getRealName() == target || candidate.getUuid().asString() == target)) {
                uuid = candidate.getUuid().asString();
            }
            return uuid.empty();
        }});
        if (uuid.empty()) {
            (void)saved(op, false, "找不到在线目标玩家");
            return;
        }
        (void)command(op, {{"op", "grant_test_currency"}, {"targetUuid", uuid}, {"killPoints", points}, {"arenaCoins", coins}});
    });
}

void roomDetails(Player& player, std::string const& id) {
    auto const* room = rooms().findRoom(id);
    if (!room) { player.sendMessage("该房间已关闭"); return; }
    auto action = [id](std::string key, std::string question) -> std::function<void(Player&)> {
        return [id, key = std::move(key), question = std::move(question)](Player& p) {
            confirm(p, question, [id, key](Player& op) {
                if (command(op, {{"op", "room_force"}, {"roomId", id}, {"action", key}})) roomMenu(op);
            });
        };
    };
    menu(player, "房间：" + room->config().displayName, fmt::format("{} · {} / {} · {} 人",
        room->hostConfig().roomCode, toModeCode(room->config().mode), toString(room->state()), room->playerCount()), {
        {"强制开始", action("start", "强制开始该房间？")},
        {"强制结束", action("stop", "提前结束该房间的对局？")},
        {"返回房间列表", &roomMenu},
    });
}

void roomMenu(Player& player) {
    std::vector<Button> buttons;
    for (auto const& slot : rooms().slots().snapshot()) {
        auto const* room = slot.roomId.empty() ? nullptr : rooms().findRoom(slot.roomId);
        if (!room) continue;
        auto const& host = room->hostConfig();
        buttons.emplace_back(host.roomCode + " / " + room->config().displayName + (host.isPrivate ? "（私密）" : ""),
            [id = slot.roomId](Player& p) { roomDetails(p, id); });
    }
    auto const content = buttons.empty() ? "当前没有活跃房间。" : "这里包括公开和私密房间。";
    buttons.emplace_back("返回总控", [](Player& p) { (void)AdminFormMenu::openAdminFormHub(p); });
    menu(player, "活跃房间干预", content, std::move(buttons));
}

void hub(Player& player) {
    menu(player, "基岩行动 管理总控", "仅当前 OP 可查看和提交操作。", {
        {"大厅管理", &lobbyMenu},
        {"模板与选点管理", &templateMenu},
        {"军械库入库与管理", &armoryMenu},
        {"商城上架与管理", &shopMenu},
        {"预设套装管理", &kitMenu},
        {"插件配置编辑", &configForm},
        {"活跃房间干预", &roomMenu},
        {"测试货币发放", &grantForm},
        {"热重载配置", [](Player& p) { confirm(p, "重新加载配置、军械库、套装与商城？", [](Player& op) {
            (void)command(op, {{"op", "reload_all"}});
        }); }},
    });
}

} // namespace

void AdminFormMenu::bind(Callbacks value) {
    clear();
    callbacks = std::move(value);
}

void AdminFormMenu::clear() {
    callbacks = {};
    tickets.clear();
}

void AdminFormMenu::onPlayerDisconnect(Player const& player) {
    tickets.erase(player.getUuid().asString());
}

bool AdminFormMenu::canOpen(Player const& player) {
    return isOpPlayer(player) && callbacks.canOpen && callbacks.canOpen(player);
}

bool AdminFormMenu::openNativePanel(Player& player) {
    if (!canOpen(player) || !callbacks.openNative) return false;
    tickets.erase(player.getUuid().asString());
    callbacks.openNative(player);
    return true;
}

bool AdminFormMenu::openAdminFormHub(Player& player) {
    return openForm(player, "hub", json::object());
}

bool AdminFormMenu::openForm(Player& player, std::string_view name, json const& prefill) {
    if (!canOpen(player)) return false;
    auto closeNative = [&] { (void)net::ServerNetGateway::getInstance().sendOpenScreen(player, net::ScreenKind::CloseAll); };
    if (name == "edit_shop") {
        auto const sku = prefill.value("skuId", std::string{});
        auto const id = prefill.value("armoryId", std::string{});
        if (!sku.empty()) {
            auto const catalog = shop().getCatalog();
            if (!catalog.findItem(sku)) return false;
        } else if (!id.empty()) {
            auto const row = armory().findItem(id);
            if (!row || !row->enabled) return false;
        }
        closeNative();
        return editShopForm(player, sku, id);
    }
    struct FormRoute { std::string_view name; void (*open)(Player&); };
    static constexpr FormRoute forms[]{{"hub", &hub}, {"create_template", &createTemplate}, {"add_armory", &heldArmoryForm},
        {"import_chest", &importChestForm}, {"create_kit", &createKitForm}, {"edit_config", &configForm}, {"grant_currency", &grantForm}};
    auto const route = std::ranges::find(forms, name, &FormRoute::name);
    if (route == std::end(forms)) return false;
    closeNative();
    route->open(player);
    return true;
}

} // namespace gamemod_tacz
