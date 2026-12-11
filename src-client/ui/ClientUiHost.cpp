#include "ui/ClientUiHost.h"

#include "integration/ClientTaczGateway.h"
#include "ui/JsonView.h"
#include "ui/UiRenderer.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/screens/interfaces/ISceneStack.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/gui/screens/UIScene.h"
#include "mc/client/input/KeyboardManager.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/item/ItemStack.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <functional>
#include <random>
#include <span>
#include <utility>

namespace gamemod_tacz::client {
namespace {
using namespace ui;
using namespace ui::data;
using namespace std::chrono_literals;
using Room = net::RoomActionType;
using Gun = net::GunsmithActionType;
using Eco = net::EconomyActionType;
using Screen = net::ScreenKind;
using Attachments = std::vector<std::pair<std::string, std::string>>;
enum class Input { None, RoomCode, JoinPassword, CreatePassword, HostPassword, Search, AdminSearch, LoadoutName };
enum class Dialog { None, Create, BuildProgress, Join, Purchase, Kick, ForceStart, Preferences, AdminConfirm };
enum class InspectState { None, SavingOnly, Saving, Starting, Active };
enum class AdminTab { Overview, Templates, Armory, Shop, Kits, Rooms };
constexpr std::array<std::string_view, 6> adminTabLabels{
    "概览与大厅", "地图模板", "军械库", "商城上架", "预设套装", "房间与配置"};
constexpr std::array<std::string_view, 4> modes{"tdm", "dom", "snd", "ffa"};
constexpr std::array<std::string_view, 4> modeLabels{"团队死斗 / TDM", "阵地争夺 / DOM", "爆破行动 / SND",
                                                     "个人竞技 / FFA"};
constexpr std::array<std::string_view, 6> slots{"scope", "muzzle", "grip", "stock", "extended_mag", "laser"};
constexpr std::array<std::string_view, 6> slotLabels{"瞄具", "枪口", "握把", "枪托", "弹匣", "激光"};
constexpr std::array<std::string_view, 7> categories{"primary",    "secondary", "melee", "tactical",
                                                     "attachment", "preset",    "supply"};
constexpr std::array<std::string_view, 7> categoryLabels{"主武器", "副武器", "近战", "战术", "配件", "预设", "补给"};
std::atomic<ClientUiHost*> textHost{};
std::atomic<bool> blockMouseGrab{false};

LL_TYPE_INSTANCE_HOOK(ClientTextCharHook, ll::memory::HookPriority::Normal, UIScene, &UIScene::$handleTextChar, void,
                      std::string const& utf8, FocusImpact impact) {
    auto* host = textHost.load();
    if (!host || !host->handleText(this, utf8)) origin(utf8, impact);
}

LL_TYPE_INSTANCE_HOOK(ClientGrabMouseHook, ll::memory::HookPriority::Normal, ClientInstance,
                      &ClientInstance::$grabMouse, void) {
    if (blockMouseGrab.load(std::memory_order_acquire)) return;
    origin();
}

std::string_view modeLabel(std::string_view mode) {
    if (mode == "td") mode = "tdm";
    auto const i = std::ranges::find(modes, mode);
    return i == modes.end() ? mode : modeLabels[static_cast<std::size_t>(i - modes.begin())];
}
constexpr std::array<std::string_view, 7> iconsByCategory{
    "weapon_rifle.png", "weapon_pistol.png", "weapon_melee.png", "weapon_tactical_grenade.png",
    "slot_scope.png", "hud_preset_kit.png", "ui_supply_crate.png"};

std::string_view categoryIcon(std::string_view category, std::string_view fallback) {
    auto const found = std::ranges::find(categories, category);
    return found == categories.end() ? fallback : iconsByCategory[static_cast<std::size_t>(found - categories.begin())];
}

std::string productEntity(Json const& item, Json const& gunsmith, std::string_view itemId) {
    auto entity = str(item, "taczEntityId");
    if (!entity.empty()) return entity;
    if (itemId.starts_with("tacz:")) return std::string(itemId);
    if (itemId.empty()) return {};
    auto const lookup = [&](std::string_view kind, std::string_view key) -> std::string {
        for (auto const& entry : list(gunsmith, kind)) {
            auto const id = str(entry, key);
            if (!id.empty() && (id == itemId || str(entry, "armoryId") == itemId || str(entry, "itemId") == itemId ||
                                str(entry, "id") == itemId)) return id;
        }
        return {};
    };
    if (str(item, "category") != "attachment") entity = lookup("weapons", "gunId");
    return entity.empty() ? lookup("attachments", "attachmentId") : entity;
}

void drawTaczPreview(UiRenderer& r, Rect box, std::string_view id, bool part, std::string_view fallback) {
    auto const& gateway = ClientTaczGateway::getInstance();
    auto const texture = part ? gateway.resolveAttachmentTexturePath(id) : gateway.resolveGunTexturePath(id);
    if (!r.imageFile(box, texture)) r.icon(box, fallback, Cyan, "+", true);
}

std::string_view currencyLabel(std::string_view currency) {
    return currency == "arena_coins" ? "竞技币" : "击杀点";
}
std::string_view currencyIcon(std::string_view currency) {
    return currency == "arena_coins" ? "currency_coin.png" : "currency_killpoint.png";
}
Color teamColor(std::string_view team) {
    return team == "red" ? Red : team == "blue" ? Blue : Amber;
}
std::string_view teamLabel(std::string_view team) {
    return team == "red" ? "红队" : team == "blue" ? "蓝队" : "观战";
}
std::string lower(std::string value) {
    for (auto& c : value)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return value;
}
bool matches(std::string_view query, std::string name, std::string id = {}) {
    return query.empty() || lower(std::move(name)).find(query) != std::string::npos ||
           lower(std::move(id)).find(query) != std::string::npos;
}
std::string_view slotName(std::string_view name) {
    return name.starts_with("slot_") ? name.substr(5) : name;
}
constexpr std::array<std::string_view, 7> weaponTypes{"rifle", "smg", "sniper", "mg", "shotgun", "pistol", "rpg"};
constexpr std::array<std::string_view, 10> armoryFilterLabels{
    "全部", "步枪", "冲锋", "狙击", "机枪", "霰弹", "手枪", "重武", "配件", "其他"};
constexpr std::array<std::string_view, 10> gunsmithFilterLabels{
    "全部", "步枪", "冲锋枪", "狙击枪", "机枪", "霰弹枪", "手枪", "重武器", "", "其他"};
constexpr int attachmentCategory = 8, otherWeaponCategory = 9;

int weaponCategory(Json const& entry, std::string_view entityId) {
    auto const category = str(entry, "category");
    if (category == "attachment") return attachmentCategory;
    if (category == "melee" || category == "tactical") return otherWeaponCategory;
    auto type = str(entry, "weaponType");
    if (type.empty() && !entityId.empty()) type = ClientTaczGateway::getInstance().classifyWeaponType(entityId);
    auto const it = std::ranges::find(weaponTypes, type);
    return it == weaponTypes.end() ? otherWeaponCategory : 1 + static_cast<int>(it - weaponTypes.begin());
}

struct ArmoryListing {
    std::string skuId;
    bool listed = false;
};
ArmoryListing armoryListing(Json const& entry, Json const& shop) {
    if (field(entry, "shopSkuId").is_string()) {
        auto skuId = str(entry, "shopSkuId");
        auto const listed = !skuId.empty() && boolean(entry, "listedInShop", boolean(entry, "shopEnabled"));
        return {std::move(skuId), listed};
    }
    auto const id = str(entry, "id"), entity = str(entry, "taczEntityId");
    ArmoryListing result;
    for (auto const& product : shop) {
        auto const key = str(product, "itemId"), sku = str(product, "skuId");
        if (!boolean(product, "permanent") || key.empty() || sku.empty() || (key != id && key != entity)) continue;
        if (boolean(product, "enabled")) return {sku, true};
        if (result.skuId.empty()) result.skuId = sku;
    }
    return result;
}

bool activeRoomState(std::string_view state) {
    return state == "countdown" || state == "in_game" || state == "ending";
}
bool isInActiveMatch(ClientSnapshot const& s) {
    if (!str(s.waiting, "roomId").empty() && activeRoomState(str(s.waiting, "roomState"))) return true;
    switch (s.hud.phase) {
    case net::HudPhase::Countdown:
    case net::HudPhase::InGame:
    case net::HudPhase::RoundEnd:
    case net::HudPhase::MatchEnd:
    case net::HudPhase::Spectating:
        return true;
    default:
        return false;
    }
}
bool isRespawnLocked(ClientSnapshot const& s) {
    return !str(s.waiting, "roomId").empty() && boolean(s.waiting, "canRespawnControl");
}
bool isMatchRestrictedScreen(Screen page) {
    return page == Screen::PlayerHub || page == Screen::RoomLobby || page == Screen::ArmoryShop ||
           page == Screen::SupplyCenter || page == Screen::AdminPanel;
}
bool hostMatchInProgress(ClientSnapshot const& s) {
    return isInActiveMatch(s) || activeRoomState(str(s.host, "roomState"));
}
std::string nonce() {
    static std::random_device os;
    static auto const seed = (static_cast<std::uint64_t>(os()) << 32) | os();
    static std::atomic<std::uint64_t> sequence{0};
    return std::format("{:016x}{:016x}", seed, ++sequence);
}
std::string title(Screen screen) {
    switch (screen) {
    case Screen::PlayerHub:
        return "玩家中心";
    case Screen::RoomLobby:
        return "房间大厅";
    case Screen::WaitingHub:
        return "等待区";
    case Screen::HostConsole:
        return "房主控制台";
    case Screen::Gunsmith:
        return "枪匠改枪台";
    case Screen::ArmoryShop:
        return "枪械商城";
    case Screen::SupplyCenter:
        return "物资中心";
    case Screen::LeaveConfirm:
        return "撤离信标";
    case Screen::AdminPanel:
        return "管理员终端";
    default:
        return "战术终端";
    }
}
bool gameScene(ClientInstance const& ci) {
    for (auto const& name : ci.getCurrentSceneStack()->getScreenNames()) {
        if (name != "hud_screen" && name != "hud_crosshair_screen" && name != "in_game_play_screen" &&
            name != "toast_screen" && name != "debug_screen" && name != "cubemap_background_screen")
            return false;
    }
    auto const name = ci.getTopScreenName();
    return name == "hud_screen" || name == "hud_crosshair_screen" || name == "toast_screen" || name == "debug_screen";
}
Attachments attachments(Json const& document, std::string_view key) {
    Attachments out;
    auto const& values = field(document, key);
    if (values.is_array()) {
        for (auto const& pair : values) {
            if (pair.is_array() && pair.size() == 2 && pair[0].is_string() && pair[1].is_string()) {
                auto name = slotName(pair[0].get_ref<std::string const&>());
                if (std::ranges::find(slots, name) != slots.end())
                    out.emplace_back(name, pair[1].get_ref<std::string const&>());
            }
        }
    } else if (values.is_object()) {
        for (auto const& [keyName, value] : values.items()) {
            if (value.is_string() && std::ranges::find(slots, slotName(keyName)) != slots.end()) {
                out.emplace_back(slotName(keyName), value.get_ref<std::string const&>());
            }
        }
    }
    return out;
}
} // namespace

struct ClientUiHost::Impl {
    struct Hit {
        Rect rect;
        std::function<void()> click;
        bool keepInput = false;
    };
    ClientNetSession& session;
    FpsHudRenderer& hud;
    IconPaths icons;
    HudPreferences prefs;
    ll::event::ListenerPtr renderListener, mouseListener, keyListener;
    std::unique_ptr<ll::memory::HookRegistrar<ClientTextCharHook>> textHook;
    std::unique_ptr<ll::memory::HookRegistrar<ClientGrabMouseHook>> grabMouseHook;
    std::recursive_mutex mutex;
    Screen screen = Screen::CloseAll, leaveBack = Screen::CloseAll;
    Dialog dialog = Dialog::None;
    Input focused = Input::None;
    bool enabled = false, visible = false, hasMouse = false, hasKeyboard = false, tab = false;
    bool pendingKeyboardRelease = false, doKeyboard = false;
    void const* inputScene = nullptr;
    std::array<bool, 256> suppressedKeys{};
    std::array<bool, 256> forwardedKeys{};
    std::array<bool, 8> suppressedMouse{};
    Rect keyboardRect{};
    Point viewportSize{};
    float viewportGuiScale = 1.f, panelScale = 1.f;
    ClientClock::time_point lastHudFrame{}, lastClosedAt{}, inputAt{}, statusUntil{}, lastKeyBackspaceAt{};
    std::uint64_t screenRevision = 0, gunRevision = 0, statusFeedbackSeq = 0;
    std::uint64_t hostRevision = 0, hostRequestRevision = 0, hostSubmitRevision = 0;
    std::uint64_t hostSubmitFeedbackSeq = 0, joinFeedbackSeq = 0;
    std::vector<Hit> targets;
    AdminTab adminTab = AdminTab::Overview;
    std::string status, roomCode, password, search, adminSearch, loadoutName, adminPrompt;
    Json context, hostDraft, hostReceived, loadout, buyItem, pendingAdmin;
    std::string selectedRoom, pendingJoinCode, joinError, selectedMember, selectedTemplate, shopHash, buyNonce;
    int mode = 0, listOffset = 0, listLimit = 0, shopCategory = 0, slot = 1, selectedPart = 0, gunsmithTab = 0, gunsmithPane = 0;
    int adminArmoryCategory = 0, gunsmithWeaponCategory = 0;
    bool adminArmoryTools = false;
    bool teamPickerOpen = false, waitingCatalogRequested = false, waitingLoadoutPane = false, waitingPresets = false;
    std::string waitingRoomId, pendingTeamChoice, sentTeamChoice;
    std::uint64_t teamChoiceFeedbackSeq = 0;
    ClientClock::time_point teamChoiceDeadline{};
    Rect waitingRosterBounds{};
    int waitingRosterOffset = 0, waitingRosterLimit = 0, respawnCooldownPeak = 0;
    bool wasRespawnLocked = false;
    bool privateRoom = false, secondary = false, supplies = false, gunsDirty = false;
    InspectState inspectState = InspectState::None;
    std::uint64_t inspectFeedbackSeq = 0;
    ClientClock::time_point inspectDeadline{};
    bool inspectAllowModify = false;
    std::string inspectGunName;
    bool hostDirty = false, hostMembers = false, hostSubmitting = false;
    bool joinSpectate = false, joinAwaitingReply = false;
    bool buildRequested = false, buildObserved = false, buildCancelling = false;
    std::uint64_t buildFeedbackSeq = 0;
    std::string buildTemplateName;
    std::optional<GunStatsPreview> gunBase, gunCurrent;

    Impl(ClientNetSession& n, FpsHudRenderer& h) : session(n), hud(h) {}

    void mouseOwnership(bool need) {
        blockMouseGrab.store(need, std::memory_order_release);
        auto ci = ll::service::bedrock::getClientInstance();
        if (need == hasMouse) {
            if (need && ci && ci->getMouseGrabbed()) ci->releaseMouse();
            return;
        }
        if (ci) {
            if (need)
                ci->releaseMouse();
            else if (gameScene(*ci))
                ci->grabMouse();
        }
        hasMouse = need;
    }
    void releaseKeyboard() {
        if (!std::exchange(pendingKeyboardRelease, false)) return;
        if (auto ci = ll::service::bedrock::getClientInstance()) {
            auto& k = ci->getKeyboardManager();
            k.disableKeyboard();
            k.releaseKeyboardOwnership();
        }
    }
    void blur() {
        pendingKeyboardRelease |= std::exchange(hasKeyboard, false);
        focused = Input::None;
        inputScene = nullptr;
        doKeyboard = false;
    }
    void startKeyboard(ClientInstance& ci) {
        if (hasKeyboard && ci.getKeyboardManager().getKeyboardClosedEvent()) {
            ci.getKeyboardManager().clearKeyboardClosedEvent();
            blur();
        }
        releaseKeyboard();
        if (!std::exchange(doKeyboard, false) || focused == Input::None) return;
        auto& k = ci.getKeyboardManager();
        k.tryClaimKeyboardOwnership();
        hasKeyboard = k.tryEnableKeyboard({}, focused == Input::RoomCode ? 6 : 128, true, false, false,
                                          Vec2{keyboardRect.x, keyboardRect.y}, keyboardRect.h);
        if (!hasKeyboard) k.releaseKeyboardOwnership();
    }
    std::string& inputValue(Input in) {
        switch (in) {
        case Input::RoomCode:
            return roomCode;
        case Input::Search:
            return search;
        case Input::AdminSearch:
            return adminSearch;
        case Input::LoadoutName:
            return loadoutName;
        default:
            return password;
        }
    }
    void focus(Input in, Rect r) {
        if (focused == in && (hasKeyboard || doKeyboard)) return;
        blur();
        focused = in;
        keyboardRect = r;
        doKeyboard = true;
        inputAt = ClientClock::now();
    }
    void backspace() {
        if (focused == Input::None) return;
        auto& v = inputValue(focused);
        while (!v.empty()) {
            auto const c = static_cast<unsigned char>(v.back());
            v.pop_back();
            if ((c & 0xC0) != 0x80) break;
        }
        inputChanged();
    }
    void inputChanged() {
        inputAt = ClientClock::now();
        if (focused == Input::Search || focused == Input::AdminSearch) listOffset = 0;
        if (focused == Input::LoadoutName) gunsDirty = true;
        if (focused == Input::HostPassword) hostDirty = true;
    }
    bool textInput(void const* scene, std::string_view input) {
        std::lock_guard lock(mutex);
        if (!modalInput()) return false;
        if (focused == Input::None || !hasKeyboard) return true;
        if (!inputScene) inputScene = scene;
        if (inputScene != scene) return true;
        auto& value = inputValue(focused);
        bool const searching = focused == Input::Search || focused == Input::AdminSearch;
        auto const limit = focused == Input::RoomCode ? 6u : searching ? 120u : 64u;
        for (std::size_t i = 0; i < input.size();) {
            unsigned char const c = static_cast<unsigned char>(input[i]);
            if (c == 8) {
                if (ClientClock::now() - lastKeyBackspaceAt >= 40ms) backspace();
                ++i;
                continue;
            }
            if (c < 32 || c == 127 || (focused == Input::RoomCode && (c < '0' || c > '9'))) {
                ++i;
                continue;
            }
            auto n = c < 128 ? 1u : c >= 240 ? 4u : c >= 224 ? 3u : c >= 192 ? 2u : 0u;
            if (!n) {
                ++i;
                continue;
            }
            if (i + n > input.size() || value.size() + n > limit) break;
            value.append(input.substr(i, n));
            i += n;
            inputChanged();
        }
        return true;
    }
    void notify(std::string s) {
        status = std::move(s);
        statusUntil = ClientClock::now() + 3500ms;
        auto const snapshot = session.snapshot();
        statusFeedbackSeq = std::max(snapshot->roomFeedbackSeq, snapshot->purchaseResultSeq);
    }
    void guard(bool sent) {
        if (!sent) notify("请求未发出 · 会话未就绪");
    }
    void room(Room action, Json data = Json::object()) { guard(session.sendRoomAction(action, std::move(data))); }
    void gun(Gun action, Json data = Json::object()) { guard(session.sendGunsmithAction(action, std::move(data))); }
    void eco(Eco action, Json data = Json::object()) { guard(session.sendEconomyAction(action, std::move(data))); }
    void adminCommand(Json data, bool closeOnSend = false) {
        if (!session.sendRoomAction(Room::AdminCommand, std::move(data)))
            notify("管理员请求未发出 · 会话未就绪");
        else if (closeOnSend)
            setScreen(Screen::CloseAll);
    }
    void askJoinPassword(std::string id, std::string code, bool spectate = false, std::string error = {}) {
        selectedRoom = std::move(id);
        pendingJoinCode = std::move(code);
        joinSpectate = spectate;
        joinError = std::move(error);
        joinAwaitingReply = false;
        blur();
        password.clear();
        dialog = Dialog::Join;
    }
    void sendJoin(std::string id, std::string code, std::string const& secret, bool spectate = false) {
        auto const before = session.snapshot()->roomFeedbackSeq;
        bool const sent = code.empty()
            ? session.sendRoomAction(Room::JoinById, {{"roomId", id}, {"password", secret}, {"spectate", spectate}})
            : session.sendRoomAction(Room::JoinByCode, {{"roomCode", code}, {"password", secret}, {"spectate", spectate}});
        if (!sent) {
            notify("加入请求未发出 · 会话未就绪");
            if (dialog == Dialog::Join) joinError = status;
            return;
        }
        dismissDialog();
        selectedRoom = std::move(id);
        pendingJoinCode = std::move(code);
        joinSpectate = spectate;
        joinFeedbackSeq = before;
        joinAwaitingReply = true;
    }
    void clearBuild() {
        buildRequested = buildObserved = buildCancelling = false;
        buildTemplateName.clear();
        if (dialog == Dialog::BuildProgress) dismissDialog();
    }
    void syncBuild(ClientSnapshot const& s) {
        if (screen != Screen::PlayerHub && screen != Screen::RoomLobby) return;
        auto const& build = field(s.lobby, "buildProgress");
        bool const active = boolean(build, "active");
        auto const code = str(s.roomFeedback, "code");
        bool const newFeedback = s.roomFeedbackSeq > buildFeedbackSeq;
        if (buildCancelling) {
            if (newFeedback && code == "build_cancelled") {
                clearBuild();
                return;
            }
            if (newFeedback && !boolean(s.roomFeedback, "ok")) {
                buildCancelling = false;
                buildFeedbackSeq = s.roomFeedbackSeq;
                if (!active) {
                    clearBuild();
                    return;
                }
            } else if (!active && buildObserved) {
                clearBuild();
                return;
            } else {
                return;
            }
        }
        if (active) buildObserved = true;
        else if (buildObserved || (buildRequested && newFeedback && code == "build_failed")) {
            clearBuild();
            return;
        }
        if ((active || buildRequested) && dialog != Dialog::BuildProgress) {
            dismissDialog();
            dialog = Dialog::BuildProgress;
        }
    }
    void cancelBuild() {
        auto const before = session.snapshot()->roomFeedbackSeq;
        if (!session.sendRoomAction(Room::CancelMatch)) {
            notify("取消请求未发出 · 请重试");
            return;
        }
        buildFeedbackSeq = before;
        buildCancelling = true;
        dismissDialog(); // The pending-cancel view blocks room actions until the server responds.
    }
    void clearPreview() {
        gunBase.reset();
        gunCurrent.reset();
    }
    bool saveLoadout() {
        auto update = loadout;
        update["name"] = loadoutName.empty() ? "方案 " + std::to_string(slot) : loadoutName;
        if (session.sendGunsmithAction(Gun::SaveLoadout, std::move(update))) return true;
        notify("方案保存请求未发出");
        return false;
    }
    void startInspect(std::uint64_t before) {
        if (!session.sendGunsmithAction(Gun::StartInspect3D,
                                       {{"slotIndex", slot}, {"weaponSlot", secondary ? "secondary" : "primary"}})) {
            inspectState = InspectState::None;
            notify("无法开始检视 · 会话未就绪");
            return;
        }
        inspectFeedbackSeq = before;
        inspectDeadline = ClientClock::now() + 10s;
        inspectState = InspectState::Starting;
    }
    void requestLoadoutSave(bool thenInspect) {
        if (inspectState != InspectState::None) return;
        auto const before = session.snapshot()->roomFeedbackSeq;
        if (thenInspect && !gunsDirty) {
            startInspect(before);
        } else if (saveLoadout()) {
            inspectFeedbackSeq = before;
            inspectDeadline = ClientClock::now() + 10s;
            inspectState = thenInspect ? InspectState::Saving : InspectState::SavingOnly;
        }
    }
    void stopInspect(bool sendStop = true) {
        auto const previous = std::exchange(inspectState, InspectState::None);
        if (sendStop && (previous == InspectState::Active || previous == InspectState::Starting))
            (void)session.sendGunsmithAction(Gun::StopInspect3D);
        inspectGunName.clear();
        inspectAllowModify = false;
    }
    void syncInspect(ClientSnapshot const& s) {
        if (inspectState == InspectState::None) return;
        auto const code = s.roomFeedbackSeq > inspectFeedbackSeq ? str(s.roomFeedback, "code") : std::string{};
        bool const ok = boolean(s.roomFeedback, "ok");
        if ((inspectState == InspectState::Saving || inspectState == InspectState::SavingOnly) && code == "loadout_saved") {
            bool const thenInspect = std::exchange(inspectState, InspectState::None) == InspectState::Saving;
            if (ok) {
                gunsDirty = false;
                if (thenInspect) startInspect(s.roomFeedbackSeq);
            }
        } else if (inspectState == InspectState::Starting && code == "inspect_started") {
            inspectState = ok ? InspectState::Active : InspectState::None;
            if (!ok) return;
            inspectFeedbackSeq = s.roomFeedbackSeq;
            inspectAllowModify = boolean(s.roomFeedback, "allowModify");
            inspectGunName = ClientTaczGateway::getInstance().resolveDisplayName(
                str(s.roomFeedback, "gunId"), str(s.roomFeedback, "gunName"));
            // Do not call setScreen(CloseAll): that intentionally ends the server preview.
            dismissDialog();
            screen = Screen::CloseAll;
            visible = false;
            tab = false;
            suppressedMouse.fill(false);
            lastClosedAt = ClientClock::now();
            releaseKeyboard();
            mouseOwnership(false);
        } else if (inspectState == InspectState::Active && code == "inspect_stopped" && ok) {
            stopInspect(false);
        } else if (inspectState != InspectState::Active && ClientClock::now() >= inspectDeadline) {
            stopInspect();
            notify("等待枪匠操作确认超时 · 请重试");
        }
    }
    void dismissDialog() {
        dialog = Dialog::None;
        blur();
        if (screen != Screen::HostConsole) password.clear();
        buyItem = {};
        buyNonce.clear();
        selectedMember.clear();
        selectedRoom.clear();
        pendingJoinCode.clear();
        joinError.clear();
        joinAwaitingReply = false;
        pendingAdmin = {};
        adminPrompt.clear();
        targets.clear();
    }
    void setScreen(Screen next, bool requests = true) {
        if (next != Screen::Gunsmith || inspectState == InspectState::Active) stopInspect();
        if (next != Screen::PlayerHub && next != Screen::RoomLobby) clearBuild();
        if (next == Screen::LeaveConfirm && screen != next) leaveBack = screen;
        screen = next;
        dismissDialog();
        listOffset = 0;
        search.clear();
        adminSearch.clear();
        adminArmoryTools = false;
        roomCode.clear();
        listLimit = 0;
        tab = false;
        if (next == Screen::CloseAll) {
            suppressedMouse.fill(false);
            visible = false;
            mouseOwnership(false);
            lastClosedAt = ClientClock::now();
            releaseKeyboard();
        }
        if (next == Screen::HostConsole) {
            hostDraft = {};
            hostReceived = {};
            hostMembers = false;
            hostDirty = false;
            hostSubmitting = false;
            hostRevision = 0;
            hostRequestRevision = requests ? session.snapshot()->hostRevision : 0;
        }
        if (next == Screen::Gunsmith) {
            gunsDirty = false;
            gunRevision = 0;
            gunsmithWeaponCategory = 0;
            clearPreview();
        }
        if (!requests) return;
        switch (next) {
        case Screen::PlayerHub:
            room(Room::RequestList);
            eco(Eco::RequestInventory);
            break;
        case Screen::RoomLobby:
        case Screen::HostConsole:
            room(Room::RequestList);
            break;
        case Screen::Gunsmith:
            gun(Gun::RequestSync);
            eco(Eco::RequestCatalog);
            break;
        case Screen::ArmoryShop:
            eco(Eco::RequestCatalog);
            eco(Eco::RequestInventory);
            break;
        case Screen::SupplyCenter:
            eco(Eco::RequestInventory);
            eco(Eco::RequestCatalog);
            break;
        case Screen::AdminPanel:
            adminCommand({{"op", "request_snapshot"}});
            break;
        default:
            break;
        }
    }
    void resetState() {
        setScreen(Screen::CloseAll, false);
        context = {};
        tab = false;
        status.clear();
        lastHudFrame = {};
        viewportSize = {};
        screenRevision = 0;
        adminTab = AdminTab::Overview;
        adminArmoryCategory = 0;
        resetWaitingRoom();
        gunRevision = 0;
        gunsDirty = false;
        hostDraft = {};
        hostReceived = {};
        loadout = {};
        selectedRoom.clear();
        selectedTemplate.clear();
        shopHash.clear();
        password.clear();
        loadoutName.clear();
        mode = 0;
        shopCategory = 0;
        slot = 1;
        selectedPart = 0;
        gunsmithTab = 0;
        gunsmithPane = 0;
        privateRoom = false;
        secondary = false;
        supplies = false;
        clearPreview();
        hud.reset();
    }
    bool modalInput() const {
        return enabled && visible && screen != Screen::CloseAll && lastHudFrame >= lastClosedAt &&
               ClientClock::now() - lastHudFrame < 250ms;
    }
    void mouse(ll::event::input::MouseInputEvent& event) {
        std::lock_guard lock(mutex);
        int const action = event.actionButtonId(), value = event.buttonData();
        bool const buttonEvent = action >= 1 && action < static_cast<int>(suppressedMouse.size());
        auto const index = static_cast<std::size_t>(action);
        if (buttonEvent && value == 0) {
            // A hotbar press can reach the game before its screen packet arrives.
            // Only swallow the release of a press we actually swallowed.
            if (std::exchange(suppressedMouse[index], false)) event.cancel();
            return;
        }
        if (!modalInput()) return;
        event.cancel();
        if (buttonEvent && value == 1) suppressedMouse[index] = true;
        if (tab && isInActiveMatch(*session.snapshot())) return;
        if (action == 4 && dialog == Dialog::None) {
            auto p = cursorPoint(viewportGuiScale, viewportSize.x, viewportSize.y);
            p.x /= panelScale;
            p.y /= panelScale;
            bool const roster = screen == Screen::WaitingHub && waitingRosterBounds.contains(p);
            auto& offset = roster ? waitingRosterOffset : listOffset;
            offset = std::clamp(offset + (value < 0 ? 1 : -1), 0, roster ? waitingRosterLimit : listLimit);
            targets.clear();
            return;
        }
        if (action != 1 || value != 1) return;
        auto p = cursorPoint(viewportGuiScale, viewportSize.x, viewportSize.y);
        p.x /= panelScale;
        p.y /= panelScale;
        for (auto i = targets.rbegin(); i != targets.rend(); ++i)
            if (i->rect.contains(p)) {
                auto invoke = i->click;
                if (!i->keepInput) blur();
                targets.clear();
                invoke();
                return;
            }
        blur();
    }
    void key(ll::event::input::KeyInputEvent& event) {
        std::lock_guard lock(mutex);
        auto const code = event.keyCode();
        auto const down = event.isDown();
        auto const index = static_cast<std::size_t>(code);
        bool* held = index < suppressedKeys.size() ? &suppressedKeys[index] : nullptr;
        if (!down) {
            if (held && std::exchange(*held, false)) event.cancel();
            if (held) forwardedKeys[index] = false;
            if (code == VK_TAB) tab = false;
            return;
        }
        if (modalInput()) {
            // Native text arrives through UIScene, not the world-binding key stream.
            event.cancel();
            // A repeat cannot claim ownership of a key already pressed in the world.
            bool const forwarded = held && forwardedKeys[index];
            bool const repeat = held && !forwarded && std::exchange(*held, true);
            if (focused != Input::None && (code == VK_BACK || code == VK_DELETE)) {
                if (code == VK_BACK) lastKeyBackspaceAt = ClientClock::now();
                if (code == VK_DELETE || (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                    inputValue(focused).clear();
                    inputChanged();
                } else {
                    backspace();
                }
                return;
            }
            if (forwarded || repeat) return;
            if (code == VK_ESCAPE) {
                closeModal();
            } else if (code == VK_TAB && focused == Input::None && isInActiveMatch(*session.snapshot())) {
                tab = true;
            } else if (code == 'G' && focused == Input::None && dialog == Dialog::None &&
                       (screen == Screen::WaitingHub || screen == Screen::HostConsole)) {
                auto const snap = session.snapshot();
                if (isRespawnLocked(*snap)) openWaitingGunsmith(*snap);
            } else if (code == VK_RETURN && focused != Input::None)
                blur();
            else if (focused != Input::None && !hasKeyboard) {
                if (code >= 0x20 && code <= 0xFE) {
                    BYTE keys[256]{};
                    wchar_t native[8]{};
                    char utf8[32]{};
                    if (GetKeyboardState(keys)) {
                        auto const n =
                            ToUnicode(static_cast<UINT>(code),
                                      MapVirtualKeyW(static_cast<UINT>(code), MAPVK_VK_TO_VSC), keys, native, 8, 4);
                        if (n > 0) {
                            auto const bytes = WideCharToMultiByte(CP_UTF8, 0, native, n, utf8, 32, nullptr, nullptr);
                            if (bytes > 0) {
                                // Only used if the SDK refuses to open its keyboard.
                                hasKeyboard = true;
                                (void)textInput(nullptr, {utf8, static_cast<std::size_t>(bytes)});
                                hasKeyboard = false;
                            }
                        }
                    }
                }
            }
            return;
        }
        if (held && *held) {
            event.cancel();
            return;
        }
        bool const shortcut = code == VK_TAB || code == 'H' || code == 'G';
        bool const inspecting = inspectState == InspectState::Active && !visible;
        if ((shortcut || (inspecting && code == VK_ESCAPE)) && !(held && forwardedKeys[index]) && enabled &&
            ClientClock::now() - lastHudFrame < 250ms) {
            auto const snap = session.snapshot();
            auto ci = inspecting ? ll::service::bedrock::getClientInstance() : nullptr;
            // TaCZ must receive both halves of Z and ESC while its own scene is open.
            if (snap->accepted && (!inspecting || (ci && ci->getMouseGrabbed() && gameScene(*ci)))) {
                event.cancel();
                if (held) *held = true;
                bool const inMatch = isInActiveMatch(*snap), deployLocked = isRespawnLocked(*snap);
                if (code == VK_TAB) {
                    tab = true;
                } else if (code == 'G' && (!inMatch || deployLocked)) {
                    if (deployLocked && !inspecting) openWaitingGunsmith(*snap);
                    else setScreen(Screen::Gunsmith);
                } else if (code == 'H' && !inMatch && !deployLocked) {
                    setScreen(Screen::PlayerHub);
                } else if (code == VK_ESCAPE) {
                    stopInspect();
                    if (deployLocked) setScreen(Screen::WaitingHub, false);
                }
                return;
            }
        }
        if (held) forwardedKeys[index] = true;
    }
    template <class F, class Draw>
    void button(Rect b, F&& click, bool can, Draw&& draw) {
        draw();
        if (can) targets.push_back({b, std::forward<F>(click), false});
    }
    template <class F>
    void button(UiRenderer& r, Rect b, std::string_view label, F&& click, bool can = true, Color tint = Cyan) {
        button(b, std::forward<F>(click), can, [&] { r.drawButton(b, label, can, tint); });
    }
    template <class F> void tabButton(UiRenderer& r, Rect b, std::string_view label, bool active, F&& click) {
        r.drawTab(b, label, active);
        targets.push_back({b, std::forward<F>(click), false});
    }
    void textBox(UiRenderer& r, Rect b, Input input, std::string_view hint, bool secret = false) {
        auto const& value = inputValue(input);
        auto const cursor =
            (std::chrono::duration_cast<std::chrono::milliseconds>(ClientClock::now() - inputAt).count() / 500) % 2 ==
            0;
        r.drawTextInput(b, secret ? std::string(value.size(), '*') : value, hint, focused == input, cursor);
        targets.push_back({b,
                           [this, input, b] {
                               focus(input, {b.x * panelScale, b.y * panelScale, b.w * panelScale, b.h * panelScale});
                           },
                           true});
    }
    template <class F>
    void scrollRows(UiRenderer& r, Rect a, int count, float step, int& offset, int& limit, F&& row) {
        int const capacity = std::max(0, static_cast<int>(a.h / step));
        limit = capacity > 0 ? std::max(0, count - capacity) : 0;
        offset = std::clamp(offset, 0, limit);
        int const end = std::min(count, offset + capacity);
        for (int i = offset; i < end; ++i)
            row(i, Rect{a.x, a.y + static_cast<float>(i - offset) * step, a.w - (limit ? 14.f : 0.f), step - 3});
        if (limit) {
            auto const x = a.x + a.w - 12;
            auto const h = std::min(13.f, a.h * .5f);
            button(r, {x, a.y, 12, h}, "^", [&offset] { offset = std::max(0, offset - 1); }, offset > 0);
            button(r, {x, a.y + a.h - h, 12, h}, "v", [&offset, &limit] { offset = std::min(limit, offset + 1); },
                   offset < limit);
        }
    }
    template <class F> void rows(UiRenderer& r, Rect a, int count, float step, F&& row) {
        scrollRows(r, a, count, step, listOffset, listLimit, std::forward<F>(row));
    }
    void playerHub(UiRenderer&, Rect, ClientSnapshot const&);
    void roomLobby(UiRenderer&, Rect, ClientSnapshot const&);
    void resetWaitingRoom();
    void syncWaitingRoom(ClientSnapshot const&);
    [[nodiscard]] bool showTeamPicker(ClientSnapshot const&) const;
    void closeModal();
    void openWaitingGunsmith(ClientSnapshot const&);
    bool selectWaitingLoadout(Json);
    void waiting(UiRenderer&, Rect, ClientSnapshot const&);
    void teamPicker(UiRenderer&, Rect, ClientSnapshot const&);
    void briefing(UiRenderer&, Rect, ClientSnapshot const&);
    void deployment(UiRenderer&, Rect, ClientSnapshot const&, bool manual);
    void drawRoster(UiRenderer&, Rect, ClientSnapshot const&);
    void drawWaitingLoadout(UiRenderer&, Rect, ClientSnapshot const&, bool deploy);
    void hostConsole(UiRenderer&, Rect, ClientSnapshot const&);
    void leave(UiRenderer&, Rect);
    void gunsmith(UiRenderer&, Rect, ClientSnapshot const&);
    void shop(UiRenderer&, Rect, ClientSnapshot const&);
    void supply(UiRenderer&, Rect, ClientSnapshot const&);
    void adminPanel(UiRenderer&, Rect, ClientSnapshot const&);
    void drawDialog(UiRenderer&, ClientSnapshot const&);
    void openPurchase(Json item, std::string hash) {
        buyItem = std::move(item);
        shopHash = std::move(hash);
        buyNonce = nonce();
        dialog = Dialog::Purchase;
    }
    void render(ll::event::render::AfterUIRenderEvent&);
};

void ClientUiHost::Impl::playerHub(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    auto const& wallet = field(s.inventory, "wallet");
    auto const w = a.w / 3.f;
    r.drawCard({a.x, a.y, w - 5, 29});
    r.icon({a.x + 5, a.y + 6, 16, 16}, "currency_killpoint.png", Amber, "K");
    r.text({a.x + 25, a.y, w - 32, 29}, "击杀点  " + count(wallet, "killPoints"), Amber, .9f);
    r.drawCard({a.x + w, a.y, w - 5, 29});
    r.icon({a.x + w + 5, a.y + 6, 16, 16}, "currency_coin.png", Cyan, "C");
    r.text({a.x + w + 25, a.y, w - 32, 29}, "竞技币  " + count(wallet, "arenaCoins"), Cyan, .9f);
    r.drawCard({a.x + 2 * w, a.y, w, 29});
    r.icon({a.x + 2 * w + 5, a.y + 6, 16, 16}, pingIcon(s.pingMs), pingColor(s.pingMs), "|");
    r.text({a.x + 2 * w + 25, a.y, w - 30, 29}, s.pingMs >= 0 ? std::format("Ping {}ms", s.pingMs) : "Ping —",
           pingColor(s.pingMs), .88f);
    bool const compact = a.h < 142.f;
    Rect stats{a.x, a.y + (compact ? 33.f : 37.f), a.w, compact ? 28.f : 44.f};
    r.drawPanel(stats, Amber);
    r.icon({stats.x + 6, stats.y + 5, 17, 17}, "ui_dogtag.png", Amber, "=");
    if (!compact) r.text({stats.x + 27, stats.y + 4, 135, 17}, "个人战绩 / SERVICE RECORD", White, .85f);
    auto const& v = field(s.lobby, "stats");
    r.text(compact ? Rect{stats.x + 27, stats.y + 2, stats.w - 34, 24}
                   : Rect{stats.x + 8, stats.y + 23, stats.w - 16, 16},
           v.is_object() ? std::format("击杀 {}    死亡 {}    助攻 {}    爆头 {}    胜场 {}/{}", count(v, "kills"),
                                       count(v, "deaths"), count(v, "assists"), count(v, "headshots"), count(v, "wins"),
                                       count(v, "matches"))
                         : "战绩待服务器同步",
           Muted, .88f);
    struct Tile {
        Screen page;
        std::string_view name, icon, sub;
        Color tint = Cyan;
    };
    constexpr Tile tiles[] = {{Screen::RoomLobby, "房间大厅", "ui_match.png", "寻找战局 / 建房"},
                              {Screen::Gunsmith, "枪匠改枪台", "ui_gunsmith.png", "调整武器与出战方案"},
                              {Screen::ArmoryShop, "枪械商城", "ui_shop_tag.png", "浏览装备和配件"},
                              {Screen::SupplyCenter, "物资中心", "ui_supply_crate.png", "管理资产和补给"},
                              {Screen::CloseAll, "HUD 设置", "ui_settings.png", "自定义局内显示"},
                              {Screen::AdminPanel, "管理员终端", "ui_settings.png", "大厅、地图及运营管理", Amber}};
    auto const tileY = stats.y + stats.h + (compact ? 5.f : 8.f);
    auto const h = std::min((a.y + a.h - tileY - 3.f) * .5f, 48.f);
    auto const tileCount = std::size(tiles) - (boolean(s.lobby, "isOp") ? 0u : 1u);
    for (std::size_t i = 0; i < tileCount; ++i) {
        auto const& tile = tiles[i];
        Rect cell{a.x + static_cast<float>(i % 3) * w, tileY + static_cast<float>(i / 3) * (h + 3), w - 5, h};
        button(
            cell,
            [this, page = tile.page] {
                if (page == Screen::CloseAll)
                    dialog = Dialog::Preferences;
                else
                    setScreen(page);
            },
            true,
            [&] {
                r.drawCard(cell, cell.contains(r.mouse));
                bool const narrow = cell.w < 91.f;
                auto const iconW = narrow ? 10.f : 16.f;
                auto const titleX = narrow ? 16.f : 26.f;
                r.icon({cell.x + (narrow ? 3.f : 6.f), cell.y + 2, iconW, 16}, tile.icon, tile.tint, "+");
                r.text({cell.x + titleX, cell.y + 2, cell.w - titleX - 3, 16}, tile.name,
                       tile.page == Screen::AdminPanel ? Amber : White);
                if (h >= 35.f) r.text({cell.x + 7, cell.y + 19, cell.w - 13, h - 21}, tile.sub, Muted);
            });
    }
}
void ClientUiHost::Impl::roomLobby(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    if (joinAwaitingReply && s.roomFeedbackSeq > joinFeedbackSeq) {
        auto const errorCode = str(s.roomFeedback, "code");
        if (!boolean(s.roomFeedback, "ok") &&
            (errorCode == "password_required" || errorCode == "password_incorrect")) {
            auto const code = str(s.roomFeedback, "roomCode", pendingJoinCode);
            auto const id = str(s.roomFeedback, "roomId", selectedRoom);
            if ((!code.empty() && code == pendingJoinCode) || (!id.empty() && id == selectedRoom))
                askJoinPassword(id, code, joinSpectate, str(s.roomFeedback, "message"));
        }
        joinAwaitingReply = false;
    }
    auto const& available = list(s.rooms, "rooms");
    auto const selected = std::ranges::find_if(available, [&](Json const& entry) {
        return str(entry, "roomCode") == roomCode;
    });
    bool const codeLocked = selected != available.end() && boolean(*selected, "hasPassword");
    auto const inputW = std::min(106.f, a.w * .33f);
    auto const directW = std::min(70.f, a.w * .28f);
    auto const refreshW = std::min(52.f, a.w * .15f);
    auto const createW = std::min(61.f, a.w * .17f);
    textBox(r, {a.x, a.y, inputW, 19}, Input::RoomCode, "6 位房间码");
    button(
        r, {a.x + inputW + 3, a.y, directW, 19}, "房间码加入",
        [this, codeLocked] {
            if (codeLocked) askJoinPassword({}, roomCode);
            else sendJoin({}, roomCode, {});
        },
        roomCode.size() == 6);
    button(r, {a.x + a.w - createW - refreshW - 3, a.y, refreshW, 19}, "刷新", [this] { room(Room::RequestList); });
    button(
        r, {a.x + a.w - createW, a.y, createW, 19}, "建房",
        [this] {
            dialog = Dialog::Create;
            password.clear();
        },
        true, Amber);
    if (available.empty())
        r.text({a.x, a.y + 36, a.w, 26}, "没有公开战局 · 可使用房间码或新建房间", Muted, .87f, Align::Center);
    rows(r, {a.x, a.y + 25, a.w, a.h - 25}, static_cast<int>(available.size()), 34, [&](int i, Rect box) {
        auto const& v = available[static_cast<std::size_t>(i)];
        auto const id = str(v, "roomId"), code = str(v, "roomCode");
        auto const locked = boolean(v, "hasPassword");
        auto const playing = str(v, "state") == "in_game";
        auto const watch = playing && boolean(v, "allowSpectate", true) && !boolean(v, "isPrivate");
        r.drawCard(box, box.contains(r.mouse));
        auto const rank = boolean(v, "isRanked", true);
        r.icon({box.x + 4, box.y + 3, 14, 14}, locked ? "ui_lock.png" : "ui_match.png", locked ? Amber : Cyan,
               locked ? "L" : "+");
        // Keep the room code visible even when a long public room name is truncated.
        auto const name = (code.empty() ? "" : "#" + code + "  ") + str(v, "roomName", "战局");
        auto const controlW = box.w < 245.f ? 100.f : 151.f;
        auto const titleW = box.w - controlW - 25.f;
        r.text({box.x + 21, box.y + 2, titleW, 14}, name + (box.w < 245.f ? (rank ? " · 排位" : " · 非排位") : ""),
               White, .85f);
        r.text({box.x + 21, box.y + 15, titleW, 14},
               std::format("{} · {} · {} / {}  +{} BOT", str(v, "templateName", str(v, "templateId")),
                           modeLabel(str(v, "mode", "tdm")), integer(v, "playerCount"), integer(v, "maxPlayers", 16),
                           integer(v, "botCount")),
               Muted, .80f);
        if (box.w >= 245.f)
            r.drawBadge({box.x + box.w - 148, box.y + 3, 40, 12}, rank ? "排位" : "非排位", rank ? Amber : Muted);
        if (playing && box.w >= 245.f)
            r.text({box.x + box.w - 148, box.y + 16, 40, 12},
                   watch ? std::format("观战 {}", integer(v, "spectatorCount")) : "禁观战", Muted, .80f);
        button(
            r, {box.x + box.w - 104, box.y + 5, 53, 20}, locked ? "解锁加入" : "加入",
            [this, id, locked] {
                if (locked) askJoinPassword(id, {});
                else sendJoin(id, {}, {});
            },
            !id.empty() && !playing);
        button(
            r, {box.x + box.w - 48, box.y + 5, 44, 20}, "观战",
            [this, id, locked] {
                if (locked) askJoinPassword(id, {}, true);
                else sendJoin(id, {}, {}, true);
            },
            !id.empty() && watch, Amber);
    });
}
namespace {
bool combatTeam(std::string_view team) { return team == "red" || team == "blue"; }

int teamSize(Json const& waiting, std::string_view team) {
    return static_cast<int>(std::ranges::count_if(list(waiting, "members"), [&](auto const& member) {
        return str(member, "team") == team;
    }));
}

int selectedLoadoutSlot(Json const& waiting) {
    auto const ref = str(waiting, "loadoutRef");
    for (int i = 1; i <= 5; ++i)
        if (ref == "custom:" + std::to_string(i)) return i;
    return ref.starts_with("kit:") ? 0 : std::clamp(integer(waiting, "loadoutSlot"), 0, 5);
}

bool roundDeployment(ClientSnapshot const& s) {
    // SND can stage the next loadout but never grants manual respawn control.
    auto const& waiting = s.waiting;
    return !str(waiting, "roomId").empty() && str(waiting, "mode") == "snd" &&
           str(waiting, "roomState") == "in_game" && field(waiting, "alive") == false &&
           combatTeam(str(waiting, "team"));
}

std::string battleMap(Json const& waiting) {
    return str(waiting, "templateName", str(waiting, "roomName", "作战地图"));
}
std::string battleLabel(Json const& waiting) {
    return std::format("{}  ·  #{}  ·  {}", battleMap(waiting), str(waiting, "roomCode", "------"),
                       modeLabel(str(waiting, "mode", "tdm")));
}
void drawBattleInfo(UiRenderer& r, Rect b, Json const& waiting) {
    if (b.w >= 235.f) {
        r.text(b, battleLabel(waiting), White);
    } else {
        auto const mode = modeLabel(str(waiting, "mode", "tdm"));
        auto const slash = mode.find(" / ");
        auto const code = slash == std::string_view::npos ? mode : mode.substr(slash + 3);
        r.text({b.x, b.y, b.w, b.h * .5f}, battleMap(waiting), White);
        r.text({b.x, b.y + b.h * .5f, b.w, b.h * .5f}, std::format("#{} · {}", str(waiting, "roomCode", "------"), code), Muted);
    }
}

void drawTeamBadge(UiRenderer& r, Rect b, Json const& waiting) {
    auto const team = str(waiting, "team");
    bool const ffa = str(waiting, "mode") == "ffa";
    r.drawBadge(b, ffa ? "个人竞技" : combatTeam(team) ? teamLabel(team) : "未分配", ffa ? Cyan : teamColor(team));
}
} // namespace

void ClientUiHost::Impl::resetWaitingRoom() {
    waitingRoomId.clear();
    waitingRosterOffset = waitingRosterLimit = respawnCooldownPeak = 0;
    waitingRosterBounds = {};
    wasRespawnLocked = false;
    teamPickerOpen = waitingCatalogRequested = waitingLoadoutPane = waitingPresets = false;
    pendingTeamChoice.clear();
    sentTeamChoice.clear();
}

void ClientUiHost::Impl::syncWaitingRoom(ClientSnapshot const& s) {
    auto const id = str(s.waiting, "roomId");
    if (id != waitingRoomId) {
        resetWaitingRoom();
        waitingRoomId = id;
        if (screen == Screen::WaitingHub) listOffset = 0;
    }
    if (waitingRoomId.empty() || isInActiveMatch(s) || str(s.waiting, "mode") == "ffa") {
        teamPickerOpen = false;
        pendingTeamChoice.clear();
        sentTeamChoice.clear();
        return;
    }
    if (!sentTeamChoice.empty()) {
        if (str(s.waiting, "team") == sentTeamChoice) {
            sentTeamChoice.clear();
            pendingTeamChoice.clear();
        } else if ((s.roomFeedbackSeq > teamChoiceFeedbackSeq && !boolean(s.roomFeedback, "ok")) ||
                   ClientClock::now() >= teamChoiceDeadline) {
            // Reopen even when switching from an existing team if the server rejects the move.
            teamPickerOpen = true;
            sentTeamChoice.clear();
        }
    }
}

bool ClientUiHost::Impl::showTeamPicker(ClientSnapshot const& s) const {
    return !waitingRoomId.empty() && !isInActiveMatch(s) && !isRespawnLocked(s) && str(s.waiting, "mode") != "ffa" &&
           sentTeamChoice.empty() && (teamPickerOpen || str(s.waiting, "team") == "unassigned");
}

void ClientUiHost::Impl::closeModal() {
    auto const snap = session.snapshot();
    if (dialog == Dialog::BuildProgress || buildCancelling) return;
    if (dialog != Dialog::None) {
        dismissDialog();
    } else if (isRespawnLocked(*snap)) {
        if (screen != Screen::WaitingHub) setScreen(Screen::WaitingHub, false);
    } else if (screen == Screen::LeaveConfirm) {
        setScreen(leaveBack, false);
    } else {
        setScreen(Screen::CloseAll);
    }
}

void ClientUiHost::Impl::openWaitingGunsmith(ClientSnapshot const& s) {
    auto const selected = selectedLoadoutSlot(s.waiting);
    auto const ref = str(s.waiting, "loadoutRef");
    bool const preset = selected == 0 && ref.starts_with("kit:");
    if (selected) slot = selected;
    // Presets have no editable slot: offer to clone that kit to the current custom slot.
    loadout = {};
    secondary = false;
    gunsmithPane = preset ? 1 : 0;
    gunsmithTab = preset ? 2 : 0;
    setScreen(Screen::Gunsmith);
    if (preset) search = ref.substr(4);
}

bool ClientUiHost::Impl::selectWaitingLoadout(Json data) {
    auto const latest = session.snapshot();
    if (str(latest->waiting, "roomId") != waitingRoomId ||
        (isInActiveMatch(*latest) && !isRespawnLocked(*latest) && !roundDeployment(*latest))) return false;
    bool const sent = session.sendRoomAction(Room::SelectLoadout, std::move(data));
    if (!sent) notify("配装请求未发出 · 请重试");
    return sent;
}

void ClientUiHost::Impl::waiting(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    if (waitingRoomId.empty()) {
        r.text(a, "正在同步当前作战房间…", Muted, 1.f, Align::Center);
        return;
    }
    if (!s.gunsmith.is_object() && !waitingCatalogRequested) {
        waitingCatalogRequested = true;
        // Gunsmith RequestSync returns the catalog, custom slots and presets in a single packet.
        gun(Gun::RequestSync);
    }
    if (isRespawnLocked(s)) deployment(r, a, s, true);
    else if (roundDeployment(s)) deployment(r, a, s, false);
    else if (showTeamPicker(s)) teamPicker(r, a, s);
    else briefing(r, a, s);
}

void ClientUiHost::Impl::teamPicker(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    auto const& waiting = s.waiting;
    auto const current = str(waiting, "team");
    int const red = teamSize(waiting, "red"), blue = teamSize(waiting, "blue");
    int const limit = std::max(1, integer(waiting, "maxPlayers", 16) / 2);
    if (pendingTeamChoice.empty()) pendingTeamChoice = combatTeam(current) ? current : red <= blue ? "red" : "blue";
    bool const shortPage = a.h < 145.f;
    float const buttonH = shortPage ? 19.f : 24.f, foot = a.y + a.h - buttonH;
    float const y = a.y + (shortPage ? 28.f : 37.f);
    float const cardH = std::min(foot - y - 6.f, 173.f);
    float const cardY = y + std::max(0.f, (foot - y - 6.f - cardH) * .5f);
    float const gap = std::clamp(a.w * .12f, 30.f, 50.f), w = (a.w - gap) * .5f;
    r.text({a.x, a.y, a.w, 15}, battleLabel(waiting), White, 1.f, Align::Center);
    r.text({a.x, a.y + 14.f, a.w, 13}, "请选择作战阵营，确认后进入备战区", Muted, 1.f, Align::Center);
    for (int i = 0; i < 2; ++i) {
        bool const isRed = i == 0;
        std::string const team = isRed ? "red" : "blue";
        auto const tint = teamColor(team);
        auto const count = isRed ? red : blue;
        bool const selected = pendingTeamChoice == team;
        Rect const b{a.x + static_cast<float>(i) * (w + gap), cardY, w, cardH};
        button(b, [this, team] { pendingTeamChoice = team; }, true, [&] {
            r.fill(b, selected || b.contains(r.mouse) ? tint : Color{tint.r * .45f, tint.g * .45f, tint.b * .45f});
            r.fill(b.inset(selected ? 2.f : 1.f), isRed ? Color{.16f, .061f, .075f} : Color{.052f, .092f, .16f});
            r.fill({b.x, b.y, b.w, selected ? 3.f : 1.f}, tint);
            bool const tagged = selected || current == team;
            auto const badgeW = tagged ? std::min(b.w - 8.f, 64.f) : 0.f;
            if (cardH >= 65.f && b.w - badgeW >= 39.f)
                r.text({b.x + 5.f, b.y + 5.f, b.w - badgeW - 10.f, 13.f}, isRed ? "RED" : "BLUE", tint);
            if (tagged)
                r.drawBadge({b.x + b.w - badgeW - 4.f, b.y + 5.f, badgeW, 12.f},
                            current == team ? "我的阵营" : "已选中", tint);
            auto const titleH = cardH < 65.f ? 13.f : 21.f;
            auto const titleY = b.y + b.h - titleH - (cardH < 65.f ? 3.f : 9.f);
            auto const artTop = b.y + (tagged || cardH >= 65.f ? 19.f : 4.f);
            auto const crest = std::min({54.f, w - 10.f, titleY - artTop - 1.f});
            auto const crestY = artTop + (titleY - artTop - crest) * .5f;
            r.icon({b.x + (b.w - crest) * .5f, crestY, crest, crest},
                   isRed ? "team_red_crest.png" : "team_blue_crest.png", {1.f, 1.f, 1.f}, isRed ? "R" : "B", true);
            r.text({b.x + 4.f, titleY, b.w - 8.f, titleH}, std::format("{}  {} / {}", teamLabel(team), count, limit),
                   tint, cardH >= 92.f ? 1.5f : 1.f, Align::Center);
        });
    }
    float const badge = std::min(gap - 4.f, 36.f);
    Rect const vs{a.x + (a.w - badge) * .5f, cardY + (cardH - badge) * .5f, badge, badge};
    r.fill(vs, Amber);
    r.fill(vs.inset(1.f), Back);
    r.text(vs, "VS", Amber, 1.35f, Align::Center);
    float const confirmW = a.w * .46f;
    float const supportW = (a.w - confirmW) * .5f - 5.f;
    if (combatTeam(current))
        button(r, {a.x, foot, supportW, buttonH}, "返回等待区", [this] {
            teamPickerOpen = false;
            pendingTeamChoice.clear();
            listOffset = 0;
        }, true, Muted);
    auto const choice = pendingTeamChoice;
    button(r, {a.x + (a.w - confirmW) * .5f, foot, confirmW, buttonH},
           choice == "red" ? "确认加入红队" : "确认加入蓝队", [this, choice] {
               auto const latest = session.snapshot();
               if (!showTeamPicker(*latest) || str(latest->waiting, "roomId") != waitingRoomId) return;
               if (session.sendRoomAction(Room::SelectTeam, {{"team", choice}})) {
                   teamPickerOpen = false;
                   sentTeamChoice = choice;
                   teamChoiceFeedbackSeq = latest->roomFeedbackSeq;
                   teamChoiceDeadline = ClientClock::now() + 4s;
                   listOffset = 0;
               } else notify("选队请求未发出 · 请重试");
           }, (choice == "red" ? red : blue) < limit || current == choice, teamColor(choice));
    button(r, {a.x + a.w - supportW, foot, supportW, buttonH}, "请求撤离", [this] { room(Room::LeaveRoom); }, true, Red);
}

void ClientUiHost::Impl::briefing(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    auto const& waiting = s.waiting;
    bool const ffa = str(waiting, "mode") == "ffa";
    bool const active = isInActiveMatch(s), compact = a.w < 385.f || a.h < 190.f;
    bool const shortPage = a.h < 165.f;
    float const barH = shortPage ? 21.f : 25.f, footH = shortPage ? 18.f : 24.f;
    float const badgeW = std::min(68.f, a.w * .25f), switchW = ffa || active ? 0.f : std::min(84.f, a.w * .28f);
    r.fill({a.x, a.y, a.w, barH}, Card);
    drawTeamBadge(r, {a.x + 2.f, a.y + 1.f, badgeW, barH - 2.f}, waiting);
    drawBattleInfo(r, {a.x + badgeW + 6.f, a.y, a.w - badgeW - switchW - 11.f, barH}, waiting);
    if (switchW > 0.f)
        button(r, {a.x + a.w - switchW, a.y, switchW, barH}, "切换阵营", [this] {
            teamPickerOpen = true;
            pendingTeamChoice.clear();
            listOffset = 0;
        }, sentTeamChoice.empty());
    float const foot = a.y + a.h - footH, footW = (a.w - 8.f) / 3.f;
    bool const ready = boolean(waiting, "ready");
    bool const haveTeam = ffa || combatTeam(str(waiting, "team"));
    auto const readyLabel = active ? (str(waiting, "roomState") == "countdown" ? "开局倒计时" : "对局进行中")
                                  : !sentTeamChoice.empty() ? "等待阵营确认" : ready ? "取消准备" : "一键准备";
    button(r, {a.x, foot, footW, footH}, readyLabel, [this] {
        auto const latest = session.snapshot();
        if (!isInActiveMatch(*latest) && str(latest->waiting, "roomId") == waitingRoomId) room(Room::ToggleReady);
    }, !active && haveTeam && sentTeamChoice.empty(), ready ? Green : Cyan);
    if (boolean(waiting, "isHost"))
        button(r, {a.x + footW + 4.f, foot, footW, footH}, "房主控制台", [this] { setScreen(Screen::HostConsole); },
               true, Amber);
    button(r, {a.x + a.w - footW, foot, footW, footH}, "请求撤离", [this] { room(Room::LeaveRoom); }, true, Red);
    float y = a.y + barH + 3.f;
    if (compact) {
        float const w = (a.w - 3.f) * .5f, h = shortPage ? 14.f : 17.f;
        tabButton(r, {a.x, y, w, h}, "作战编队", !waitingLoadoutPane, [this] {
            waitingLoadoutPane = false;
            listOffset = 0;
        });
        tabButton(r, {a.x + w + 3.f, y, w, h}, "出战配装", waitingLoadoutPane, [this] {
            waitingLoadoutPane = true;
            listOffset = 0;
        });
        y += h + 2.f;
    }
    Rect const body{a.x, y, a.w, foot - y - 3.f};
    if (compact) {
        if (waitingLoadoutPane) drawWaitingLoadout(r, body, s, false);
        else drawRoster(r, body, s);
    } else {
        float const left = (body.w - 6.f) * .58f;
        drawRoster(r, {body.x, body.y, left, body.h}, s);
        drawWaitingLoadout(r, {body.x + left + 6.f, body.y, body.w - left - 6.f, body.h}, s, false);
    }
}

void ClientUiHost::Impl::drawRoster(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    r.drawPanel(a);
    auto const& waiting = s.waiting;
    auto const& members = list(waiting, "members");
    bool const ffa = str(waiting, "mode") == "ffa";
    a = a.inset(4.f);
    float const summaryH = a.h >= 70.f ? 19.f : 13.f;
    if (ffa) {
        r.drawBadge({a.x, a.y, a.w, summaryH}, std::format("作战编队 · {} / {} 人", members.size(),
                    integer(waiting, "maxPlayers", 16)), Cyan);
    } else {
        float const w = (a.w - 4.f) * .5f;
        r.drawBadge({a.x, a.y, w, summaryH}, std::format("红队  {} 人", teamSize(waiting, "red")), Red);
        r.drawBadge({a.x + w + 4.f, a.y, w, summaryH}, std::format("蓝队  {} 人", teamSize(waiting, "blue")), Blue);
    }
    std::vector<Json const*> roster;
    roster.reserve(members.size());
    auto const appendTeam = [&](std::string_view team) {
        for (auto const& entry : members) {
            auto const entryTeam = str(entry, "team");
            if (ffa || (team.empty() ? !combatTeam(entryTeam) : team == entryTeam)) roster.push_back(&entry);
        }
    };
    if (!ffa) { appendTeam("red"); appendTeam("blue"); }
    appendTeam({});
    // Keep roster scrolling independent from preset navigation when both columns are visible.
    waitingRosterBounds = a;
    auto const listY = a.y + summaryH + 2.f;
    auto const listHeight = a.y + a.h - listY;
    if (roster.empty()) r.text({a.x, listY, a.w, listHeight}, "等待干员加入", Muted, 1.f, Align::Center);
    scrollRows(r, {a.x, listY, a.w, listHeight}, static_cast<int>(roster.size()), 17.f,
               waitingRosterOffset, waitingRosterLimit, [&](int i, Rect b) {
        auto const& m = *roster[static_cast<std::size_t>(i)];
        auto const team = str(m, "team");
        auto const tint = ffa ? Cyan : combatTeam(team) ? teamColor(team) : Muted;
        bool const ready = boolean(m, "ready");
        bool const bot = boolean(m, "isBot");
        int const ping = bot ? -1 : integer(m, "pingMs", -1);
        float const pingW = std::clamp(b.w * .23f, 34.f, 54.f);
        float const readyW = std::min(47.f, b.w * .23f), pingX = b.x + b.w - pingW, readyX = pingX - readyW;
        float const nameX = b.x + 5.f, nameW = (readyX - nameX) * .51f;
        r.drawCard(b);
        r.fill({b.x, b.y + 1.f, 2.f, b.h - 2.f}, tint);
        auto const name = std::string(boolean(m, "isHost") ? "★ " : "") + (bot ? "[BOT] " : "") + str(m, "name", "干员");
        r.text({nameX, b.y, nameW - 2.f, b.h}, name, White);
        r.text({nameX + nameW, b.y, readyX - nameX - nameW - 2.f, b.h}, str(m, "loadoutName", "默认方案"), Muted);
        r.text({readyX, b.y, readyW - 2.f, b.h}, ready ? "就绪" : "未就绪", ready ? Green : Muted);
        if (!bot) r.icon({pingX, b.y + 1.f, 9.f, b.h - 2.f}, pingIcon(ping), pingColor(ping), "|", true);
        r.text({pingX + 10.f, b.y, pingW - 13.f, b.h}, ping >= 0 ? std::format("{}ms", ping) : "—", pingColor(ping),
               1.f, Align::Right);
    });
}

void ClientUiHost::Impl::drawWaitingLoadout(UiRenderer& r, Rect a, ClientSnapshot const& s, bool deploy) {
    auto const& waiting = s.waiting;
    auto const& presets = list(s.gunsmith, "presets");
    auto const& loadouts = list(s.gunsmith, "loadouts");
    auto const& weapons = list(s.gunsmith, "weapons");
    auto const selected = selectedLoadoutSlot(waiting);
    auto const ref = str(waiting, "loadoutRef");
    bool const canChange = (!isInActiveMatch(s) && sentTeamChoice.empty() &&
                            (combatTeam(str(waiting, "team")) || str(waiting, "mode") == "ffa")) || deploy;
    r.drawPanel(a, deploy ? Green : Cyan);
    a = a.inset(a.h < 62.f ? 3.f : 5.f);
    float const end = a.y + a.h;
    bool const dense = a.h < 86.f;
    if (a.h >= 105.f) {
        r.text({a.x, a.y, a.w, 15}, deploy ? "下次出战 / LOADOUT" : "出战配装 / LOADOUT", Cyan, 1.f);
        a.y += 17.f;
    }
    if (presets.empty()) waitingPresets = false;
    float const tabH = dense ? 13.f : 17.f;
    if (waitingPresets) {
        tabButton(r, {a.x, a.y, a.w, tabH}, "‹  返回方案", true, [this] { waitingPresets = false; listOffset = 0; });
        a.y += tabH + 2.f;
        rows(r, {a.x, a.y, a.w, end - a.y}, static_cast<int>(presets.size()), dense ? 16.f : 20.f, [&](int i, Rect b) {
            auto const& preset = presets[static_cast<std::size_t>(i)];
            auto const id = str(preset, "presetId");
            bool const current = ref == "kit:" + id;
            auto const label = str(preset, "name", id) + (current ? "  ·  当前出战" : "");
            button(r, b, label, [this, id] {
                if (selectWaitingLoadout({{"presetId", id}})) {
                    waitingPresets = false;
                    listOffset = 0;
                }
            }, canChange && !id.empty(), current ? Green : Cyan);
        });
        return;
    }
    float const stride = a.w / (presets.empty() ? 5.f : 6.f);
    for (int i = 1; i <= 5; ++i) {
        Rect const tab{a.x + static_cast<float>(i - 1) * stride, a.y, stride - 2.f, tabH};
        auto const label = (stride >= 42.f ? "方案 " : "") + std::to_string(i);
        button(tab, [this, i] { selectWaitingLoadout({{"slotIndex", i}}); }, canChange, [&] {
            if (canChange) r.drawTab(tab, label, selected == i);
            else r.drawButton(tab, label, false);
        });
    }
    if (!presets.empty())
        tabButton(r, {a.x + 5.f * stride, a.y, stride, tabH}, "预设", selected == 0 && ref.starts_with("kit:"), [this] {
            waitingPresets = true;
            listOffset = 0;
        });
    a.y += tabH + 2.f;
    auto const custom = std::ranges::find_if(loadouts, [&](auto const& v) { return integer(v, "slotIndex") == selected; });
    auto const preset = std::ranges::find_if(presets, [&](auto const& v) { return ref == "kit:" + str(v, "presetId"); });
    static Json const noLoadout;
    auto const& kit = selected > 0 && custom != loadouts.end() ? *custom : preset != presets.end() ? *preset : noLoadout;
    auto const title = str(waiting, "loadoutName", str(kit, "name", "未选择出战方案"));
    bool const selectedLoadout = !ref.empty() || selected > 0;
    float const titleH = dense ? 12.f : 15.f;
    float const badgeW = std::min(65.f, a.w * .37f);
    r.text({a.x + 2.f, a.y, a.w - badgeW - 6.f, titleH}, title, White, 1.f);
    r.drawBadge({a.x + a.w - badgeW, a.y, badgeW, titleH},
                !s.gunsmith.is_object() ? "同步中" : selectedLoadout ? "当前出战" : "未选择",
                s.gunsmith.is_object() && selectedLoadout ? Green : Muted);
    a.y += titleH + 1.f;
    float const workshopH = dense ? 14.f : 21.f;
    auto const workshopLabel = deploy ? "进入枪匠台改枪" : "打开枪匠台改装";
    button(r, {a.x, end - workshopH, a.w, workshopH}, workshopLabel, [this] {
        auto const latest = session.snapshot();
        if (str(latest->waiting, "roomId") != waitingRoomId) return;
        if (!isInActiveMatch(*latest) || isRespawnLocked(*latest)) openWaitingGunsmith(*latest);
    }, !isInActiveMatch(s) || isRespawnLocked(s), Amber);
    auto const previewH = end - workshopH - 2.f - a.y;
    if (previewH < 12.f) return;
    bool const stacked = !deploy && previewH >= 76.f;
    float const gap = 4.f, w = stacked ? a.w : (a.w - gap) * .5f;
    float const h = stacked ? std::min(61.f, (previewH - gap) * .5f) : std::min(104.f, previewH);
    float const y = a.y + (previewH - (stacked ? 2.f * h + gap : h)) * .5f;
    auto const& gateway = ClientTaczGateway::getInstance();
    for (int i = 0; i < 2; ++i) {
        Rect const b{a.x + (stacked ? 0.f : static_cast<float>(i) * (w + gap)),
                     y + (stacked ? static_cast<float>(i) * (h + gap) : 0.f), w, h};
        auto const id = str(kit, i == 0 ? "primaryGunId" : "secondaryGunId");
        auto const entry = std::ranges::find_if(weapons, [&](auto const& v) { return str(v, "gunId") == id; });
        auto const name = id.empty() ? i == 0 ? "未装备主武器" : "未装备副武器"
                                    : gateway.resolveDisplayName(id, entry == weapons.end() ? std::string{} : str(*entry, "displayName"));
        auto const parts = attachments(kit, i == 0 ? "primaryAttachments" : "secondaryAttachments");
        auto const partCount = std::ranges::count_if(parts, [](auto const& part) { return !part.second.empty(); });
        r.drawCard(b);
        r.fill({b.x, b.y + 1.f, 2.f, b.h - 2.f}, i == 0 ? Cyan : Amber);
        bool const largePicture = deploy && h >= 74.f;
        float const artW = largePicture ? b.w - 12.f : std::min(56.f, b.w * .36f);
        float const artH = largePicture ? h - 46.f : std::min(28.f, h - 4.f);
        Rect const art{b.x + 5.f, largePicture ? b.y + 3.f : b.y + (h - artH) * .5f, artW, artH};
        if (artH >= 10.f) {
            r.fill(art, Color{.16f, .19f, .21f});
            drawTaczPreview(r, art.inset(1.f), id, false, id.empty() ? (i == 0 ? "weapon_rifle.png" : "weapon_pistol.png")
                                                                     : gateway.classifyWeaponIcon(id));
        }
        auto const textX = largePicture ? b.x + 6.f : b.x + artW + 8.f;
        auto const textW = b.x + b.w - textX - 4.f;
        auto const nameTint = id.empty() ? Muted : White;
        if (h >= 38.f) {
            auto const textY = largePicture ? b.y + artH + 3.f : b.y + (h - 37.f) * .5f;
            r.text({textX, textY, textW, 12.f}, i == 0 ? "主武器 / PRIMARY" : "副武器 / SECONDARY", i == 0 ? Cyan : Amber);
            r.text({textX, textY + 12.f, textW, 13.f}, name, nameTint);
            if (!id.empty()) r.text({textX, textY + 25.f, textW, 12.f}, std::format("{} 配件 · 已就绪", partCount), Muted);
        } else if (h >= 23.f) {
            auto const textY = b.y + (h - 22.f) * .5f;
            r.text({textX, textY, textW, 11.f}, name, nameTint);
            if (!id.empty()) r.text({textX, textY + 11.f, textW, 11.f}, std::format("{} 配件", partCount), Muted);
        } else {
            r.text({textX, b.y, textW, h}, name, nameTint);
        }
    }
}

void ClientUiHost::Impl::deployment(UiRenderer& r, Rect a, ClientSnapshot const& s, bool manual) {
    auto const& waiting = s.waiting;
    bool const shortPage = a.h < 155.f;
    float const barH = shortPage ? 21.f : 29.f, footH = shortPage ? 20.f : 24.f;
    float const teamW = std::min(68.f, a.w * .24f), scoreW = std::min(96.f, a.w * .34f);
    r.fill({a.x, a.y, a.w, barH}, Card);
    drawTeamBadge(r, {a.x + 2.f, a.y + 1.f, teamW, barH - 2.f}, waiting);
    drawBattleInfo(r, {a.x + teamW + 5.f, a.y, a.w - teamW - scoreW - 9.f, barH}, waiting);
    float const scoreX = a.x + a.w - scoreW;
    auto const scoreH = barH - 2.f;
    r.fill({scoreX, a.y + 1.f, scoreW - 1.f, scoreH}, Back);
    if (str(waiting, "mode") == "ffa") {
        r.text({scoreX, a.y + 1.f, scoreW - 1.f, scoreH}, "自由交战 / FFA", Cyan, 1.f, Align::Center);
    } else {
        auto const roomCode = str(waiting, "roomCode");
        bool const liveScore = !roomCode.empty() && s.hud.roomCode == roomCode && s.hud.phase >= net::HudPhase::Countdown;
        auto const red = liveScore ? s.hud.redScore : integer(waiting, "redScore");
        auto const blue = liveScore ? s.hud.blueScore : integer(waiting, "blueScore");
        auto const scoreHalf = (scoreW - 12.f) * .5f;
        r.text({scoreX, a.y + 1.f, scoreHalf, scoreH}, std::to_string(red), Red, 1.15f, Align::Center);
        r.text({scoreX + scoreHalf, a.y + 1.f, 12.f, scoreH}, ":", White, 1.f, Align::Center);
        r.text({scoreX + scoreHalf + 12.f, a.y + 1.f, scoreHalf, scoreH}, std::to_string(blue), Blue, 1.15f, Align::Center);
    }
    float const foot = a.y + a.h - footH;
    float const w = std::min(a.w, 452.f), y = a.y + barH + 4.f;
    drawWaitingLoadout(r, {a.x + (a.w - w) * .5f, y, w, foot - y - 4.f}, s, true);
    float const primaryW = a.w * (a.w >= 290.f ? .54f : .50f), actionW = (a.w - primaryW) * .5f - 4.f;
    Rect const respawn{a.x + (a.w - primaryW) * .5f, foot, primaryW, footH};
    int const seconds = std::max(0, integer(waiting, "respawnCooldownSec"));
    bool const ready = manual && boolean(waiting, "respawnReady") && seconds == 0;
    if (ready) r.fill(respawn, Green);
    button(r, ready ? respawn.inset(1.f) : respawn,
           ready ? (a.w < 230.f ? "立即复活" : "立即复活 · 重返战场")
                 : manual ? std::format("复活冷却中 ({}s)", seconds) : "等待下一回合部署", [this] {
        auto const latest = session.snapshot();
        if (isRespawnLocked(*latest) && str(latest->waiting, "roomId") == waitingRoomId &&
            boolean(latest->waiting, "respawnReady")) room(Room::RespawnNow);
    }, ready, Green);
    if (manual && !ready) {
        respawnCooldownPeak = std::max(respawnCooldownPeak, seconds);
        auto const progress = 1.f - static_cast<float>(seconds) / static_cast<float>(std::max(1, respawnCooldownPeak));
        r.drawProgressBar({respawn.x + 1.f, foot + footH - 3.f, respawn.w - 2.f, 2.f}, progress, Muted);
    } else respawnCooldownPeak = 0;
    if (boolean(waiting, "isHost"))
        button(r, {a.x, foot, actionW, footH}, a.w < 240.f ? "房主管理" : "房主控制台", [this] {
            setScreen(Screen::HostConsole);
        }, true, Amber);
    button(r, {a.x + a.w - actionW, foot, actionW, footH}, "请求撤离", [this] { room(Room::LeaveRoom); }, true, Red);
}
void ClientUiHost::Impl::hostConsole(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    auto const hostRoom = str(s.host, "roomId");
    auto const waitingRoom = str(s.waiting, "roomId");
    if (!s.host.is_object() || s.hostRevision <= hostRequestRevision || hostRoom.empty() ||
        (!waitingRoom.empty() && hostRoom != waitingRoom)) {
        hostDraft = {};
        hostReceived = {};
        hostRevision = 0;
        hostSubmitting = hostDirty = false;
        if (focused == Input::HostPassword) blur();
        r.text(a, "正在同步当前房间配置…", Muted, .9f, Align::Center);
        return;
    }
    bool const first = !hostDraft.is_object() || str(hostReceived, "roomId") != hostRoom;
    bool const accepted = hostSubmitting && s.hostRevision > hostSubmitRevision;
    if (first || accepted || (!hostDirty && !hostSubmitting && s.hostRevision != hostRevision)) {
        if (focused == Input::HostPassword) blur();
        hostDraft = hostReceived = s.host;
        hostRevision = s.hostRevision;
        password = str(hostDraft, "password");
        hostSubmitting = hostDirty = false;
    } else if (hostSubmitting && s.roomFeedbackSeq > hostSubmitFeedbackSeq && !boolean(s.roomFeedback, "ok")) {
        hostSubmitting = false; // Rejected: keep the draft so the player can amend and retry.
    }
    if (hostSubmitting) {
        r.text(a, "正在等待服务端确认房主配置…", Amber, .9f, Align::Center);
        return;
    }
    bool const inMatch = hostMatchInProgress(s);
    bool const botsOn = boolean(inMatch ? s.host : hostDraft, "botsEnabled");
    bool const botEditable = !inMatch && botsOn;
    auto const maxBots = std::max(1, std::max(1, integer(s.waiting, "maxPlayers", 16)) - 1);
    bool const compact = a.w < 350.f || a.h < 200.f;
    if (compact) {
        auto const tabW = a.w * .5f;
        tabButton(r, {a.x, a.y, tabW - 2, 17}, "房间规则", !hostMembers, [this] {
            hostMembers = false;
            listOffset = 0;
        });
        tabButton(r, {a.x + tabW + 2, a.y, tabW - 2, 17}, "成员管控", hostMembers, [this] {
            hostMembers = true;
            listOffset = 0;
        });
        a.y += 20;
        a.h -= 20;
    }
    auto const w = compact ? a.w - 14.f : a.w * .55f - 5;
    if (!compact) r.text({a.x, a.y, w, 16}, "房间规则 / TEMPLATE LIMITS", Amber, .85f);
    auto toggle = [&](float y, std::string_view label, std::string_view key, bool templateAllows = true,
                      bool lockedInMatch = false) {
        if (!templateAllows) hostDraft[std::string(key)] = false;
        bool const locked = lockedInMatch && inMatch;
        bool const can = templateAllows && !locked;
        auto const val = boolean(locked ? s.host : hostDraft, key);
        r.text({a.x, y, w - 74, 17}, label, can ? White : Muted, .80f);
        if (!can) r.icon({a.x + w - 70, y, 14, 17}, "ui_lock.png", Muted, "L");
        button(
            r, {a.x + w - 54, y, 54, 17}, templateAllows ? val ? "开启" : "关闭" : "模板锁定",
            [this, key, val] {
                hostDraft[std::string(key)] = !val;
                hostDirty = true;
            },
            can, val ? Green : Muted);
    };
    auto num = [&](float y, std::string_view label, std::string_view key, int lo, int hi, int step, int def,
                   std::optional<bool> editable = std::nullopt) {
        bool const can = editable.value_or(!inMatch);
        auto const val = integer(inMatch ? s.host : hostDraft, key, def);
        r.text({a.x, y, w - 94, 16}, label, can ? White : Muted, .80f);
        button(
            r, {a.x + w - 87, y, 18, 16}, "−",
            [this, key, val, step, lo, hi] {
                hostDraft[std::string(key)] = std::clamp(val - step, lo, hi);
                hostDirty = true;
            },
            can && val > lo);
        r.text({a.x + w - 66, y, 42, 16}, std::to_string(val), can ? Cyan : Muted, .81f, Align::Center);
        button(
            r, {a.x + w - 18, y, 18, 16}, "+",
            [this, key, val, step, lo, hi] {
                hostDraft[std::string(key)] = std::clamp(val + step, lo, hi);
                hostDirty = true;
            },
            can && val < hi);
    };
    auto const renderRule = [&](int i, float y) {
        switch (i) {
        case 0:
            toggle(y, "私密房间", "isPrivate");
            break;
        case 1:
            r.text({a.x, y, 44, 16}, "密码", White, .80f);
            textBox(r, {a.x + 45, y, w - 45, 16}, Input::HostPassword, "留空则取消密码", true);
            break;
        case 2: {
            auto const rawMode = str(inMatch ? s.host : hostDraft, "mode", "tdm");
            auto const current = rawMode == "td" ? std::string("tdm") : rawMode;
            button(
                r, {a.x, y, w, 16}, std::string(modeLabel(current)) + "  ›",
                [this, current] {
                    auto p = std::ranges::find(modes, current);
                    hostDraft["mode"] = modes[(static_cast<std::size_t>(p - modes.begin()) + 1) % modes.size()];
                    hostDirty = true;
                },
                !inMatch);
            break;
        }
        case 3:
            num(y, "目标分数", "targetScore", 5, 300, 5, 30);
            break;
        case 4:
            num(y, "局长（秒）", "matchTimeSec", 60, 3600, 30, 480);
            break;
        case 5:
            toggle(y, "爆炸破坏", "allowExplosionDestroy", boolean(s.host, "templateAllowsExplode"));
            break;
        case 6:
            toggle(y, "碎玻璃", "allowGlassBreak", boolean(s.host, "templateAllowsGlass"));
            break;
        case 7:
            toggle(y, "AI Bot", "botsEnabled", true, true);
            break;
        case 8:
            num(y, "BOT 数量", "botTargetCount", 0, maxBots, 1, 0, botEditable);
            break;
        case 9: {
            auto const difficulty = std::clamp(integer(inMatch ? s.host : hostDraft, "botDifficulty", 1), 0, 2);
            constexpr std::string_view names[]{"简单", "普通", "困难"};
            button(
                r, {a.x, y, w, 16}, std::string("BOT 难度：") + std::string(names[difficulty]) + "  ›",
                [this, difficulty] {
                    hostDraft["botDifficulty"] = (difficulty + 1) % 3;
                    hostDirty = true;
                },
                botEditable);
            break;
        }
        default:
            break;
        }
    };
    auto const foot = a.y + a.h - 18;
    if (!compact || !hostMembers) {
        if (compact) {
            rows(r, {a.x, a.y, a.w, a.h - 21.f}, 10, 19.f, [&](int i, Rect b) { renderRule(i, b.y); });
        } else {
            auto const step = std::clamp((a.h - 40.f) / 10.f, 16.f, 20.f);
            for (int i = 0; i < 10; ++i)
                renderRule(i, a.y + 17.f + static_cast<float>(i) * step);
        }
        button(
            r, {a.x, foot, compact ? a.w : w, 18}, "应用房主配置",
            [this] {
                auto const current = session.snapshot();
                if (str(current->host, "roomId") != str(hostDraft, "roomId")) {
                    notify("房间已变更 · 请等待当前房间配置同步");
                    return;
                }
                hostDraft["password"] = password;
                auto update = hostDraft;
                if (hostMatchInProgress(*current)) {
                    // Do not send stale rule edits made before the match locked them.
                    for (auto const* key : {"mode", "targetScore", "matchTimeSec", "botsEnabled", "botTargetCount",
                                            "botDifficulty"})
                        update[key] = field(current->host, key);
                }
                if (session.sendRoomAction(Room::UpdateHostConfig, std::move(update))) {
                    hostSubmitFeedbackSeq = current->roomFeedbackSeq;
                    hostSubmitRevision = current->hostRevision;
                    hostSubmitting = hostDirty = true;
                } else {
                    notify("配置请求未发出");
                }
            },
            true, Amber);
    }
    if (compact && !hostMembers) return;
    auto const bx = compact ? a.x : a.x + w + 11, bw = compact ? a.w : a.w - w - 11;
    if (!compact) r.text({bx, a.y, bw, 16}, "成员管控 / PERSONNEL", Amber, .84f);
    auto const& members = list(s.waiting, "members");
    auto const rosterY = compact ? 0.f : 19.f;
    rows(r, {bx, a.y + rosterY, bw, a.h - rosterY - 23.f}, static_cast<int>(members.size()), 19, [&](int i, Rect b) {
        auto const& m = members[static_cast<std::size_t>(i)];
        r.drawCard(b);
        r.text({b.x + 3, b.y, b.w - 42, b.h}, str(m, "name"), teamColor(str(m, "team")), .80f);
        auto const uuid = str(m, "uuid");
        button(
            r, {b.x + b.w - 36, b.y + 1, 35, b.h - 2}, "踢出",
            [this, uuid] {
                selectedMember = uuid;
                dialog = Dialog::Kick;
            },
            !uuid.empty() && !boolean(m, "isHost") && !boolean(m, "isBot"), Red);
    });
    button(
        r, {bx, foot, bw, 18}, inMatch ? "对局进行中" : "强制开始",
        [this] {
            if (!hostMatchInProgress(*session.snapshot())) dialog = Dialog::ForceStart;
        },
        !inMatch, inMatch ? Muted : Red);
}
void ClientUiHost::Impl::leave(UiRenderer& r, Rect a) {
    auto const scene = str(context, "scene");
    auto const loc = scene == "waiting"                                              ? "等待区"
                     : (scene == "spectating" || scene == "spectate")                ? "观战"
                     : (scene == "in_game" || scene == "inGame" || scene == "match") ? "局内战斗"
                                                                                     : "当前战局";
    float const w = std::min(a.w - 10, 246.f), h = 97, x = a.x + (a.w - w) * .5f, y = a.y + (a.h - h) * .5f;
    r.drawPanel({x, y, w, h}, Amber);
    r.icon({x + 9, y + 6, 20, 20}, "hud_spectate.png", Amber, "!");
    r.text({x + 34, y + 5, w - 40, 22}, std::string("当前位置：") + loc, White, 1.05f);
    r.text({x + 10, y + 32, w - 20, 23}, "撤离后将离开此战局，是否继续？", Muted, .91f);
    auto const prompt = field(context, "promptId");
    button(r, {x + 10, y + 70, w * .5f - 14, 22}, "取消", [this] { closeModal(); });
    button(
        r, {x + w * .5f + 4, y + 70, w * .5f - 14, 22}, "确认撤离",
        [this, prompt] {
            if (session.sendConfirmLeave(prompt))
                setScreen(Screen::CloseAll, false);
            else
                notify("无法确认 · 撤离信标已失效");
        },
        prompt.is_string() || prompt.is_number_integer(), Red);
}

void ClientUiHost::Impl::gunsmith(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    if (inspectState != InspectState::None) {
        auto const message = inspectState == InspectState::Starting ? "正在等待服务端准备手持检视…"
                                                                    : "正在等待服务端保存方案…";
        r.text(a, message, Amber, 1.f, Align::Center);
        return;
    }
    auto const& loadouts = list(s.gunsmith, "loadouts");
    auto const& weaponList = list(s.gunsmith, "weapons");
    auto const& partList = list(s.gunsmith, "attachments");
    if (s.gunsmithRevision != gunRevision || !loadout.is_object()) {
        gunRevision = s.gunsmithRevision;
        if (!gunsDirty || !loadout.is_object()) {
            auto pos = std::ranges::find_if(loadouts, [&](auto const& v) { return integer(v, "slotIndex") == slot; });
            loadout = pos != loadouts.end() ? *pos
                                            : Json{{"slotIndex", slot},
                                                   {"name", ""},
                                                   {"primaryGunId", ""},
                                                   {"secondaryGunId", ""},
                                                   {"meleeId", ""},
                                                   {"tacticalId", ""},
                                                   {"primaryAttachments", Json::array()},
                                                   {"secondaryAttachments", Json::array()}};
            loadoutName = str(loadout, "name");
            clearPreview();
        }
    }
    bool const compact = a.w < 390.f || a.h < 211.f;
    if (compact) {
        constexpr std::array<std::string_view, 3> paneLabels{"出战方案", "组装", "性能"};
        auto const stride = a.w / static_cast<float>(paneLabels.size());
        for (std::size_t i = 0; i < paneLabels.size(); ++i) {
            auto const pane = static_cast<int>(i);
            tabButton(r, {a.x + static_cast<float>(i) * stride, a.y, stride - 2, 16}, paneLabels[i],
                      gunsmithPane == pane, [this, pane] {
                          gunsmithPane = pane;
                          listOffset = 0;
                      });
        }
        a.y += 19;
        a.h -= 19;
    }
    bool const showLoadout = !compact || gunsmithPane == 0;
    bool const showAssembly = !compact || gunsmithPane == 1;
    bool const showStats = !compact || gunsmithPane == 2;
    float const lw = std::clamp(a.w * .20f, 76.f, 115.f), rw = std::clamp(a.w * .34f, 115.f, 190.f),
                mw = a.w - lw - rw - 12;
    Rect const left = (compact ? a : Rect{a.x, a.y, lw, a.h}).inset(5);
    Rect const middle = (compact ? a : Rect{a.x + lw + 6, a.y, mw, a.h}).inset(5);
    Rect const right = (compact ? a : Rect{a.x + a.w - rw, a.y, rw, a.h}).inset(5);
    if (showLoadout) r.drawPanel(compact ? a : Rect{a.x, a.y, lw, a.h});
    if (showAssembly) r.drawPanel(compact ? a : Rect{a.x + lw + 6, a.y, mw, a.h});
    if (showStats) r.drawPanel(compact ? a : Rect{a.x + a.w - rw, a.y, rw, a.h}, Amber);
    auto const gunKey = secondary ? "secondaryGunId" : "primaryGunId";
    auto const partsKey = secondary ? "secondaryAttachments" : "primaryAttachments";
    auto const gunId = str(loadout, gunKey);
    auto const equipped = attachments(loadout, partsKey);
    auto const weaponIt = std::ranges::find_if(weaponList, [&](auto const& v) { return str(v, "gunId") == gunId; });
    auto& gateway = ClientTaczGateway::getInstance();
    if (showLoadout) {
        if (!compact) r.text({left.x, left.y, left.w, 14}, "01   /   出战方案", Cyan, .82f);
        auto const tabW = left.w / 5;
        for (int i = 1; i <= 5; ++i) {
            auto const pos =
                std::ranges::find_if(loadouts, [&](auto const& v) { return integer(v, "slotIndex") == i; });
            bool const active = pos != loadouts.end() && boolean(*pos, "isActive");
            tabButton(r, {left.x + static_cast<float>(i - 1) * tabW, left.y + (compact ? 0.f : 16.f), tabW - 1, 16},
                      active ? std::to_string(i) + "*" : std::to_string(i), slot == i, [this, i] {
                          if (slot != i) {
                              if (gunsDirty) notify("已切换方案 · 未保存草稿已丢弃");
                              stopInspect();
                              slot = i;
                              loadout = {};
                              gunsDirty = false;
                              clearPreview();
                              listOffset = 0;
                          }
                      });
        }
        textBox(r, {left.x, left.y + (compact ? 18.f : 36.f), left.w, 17}, Input::LoadoutName, "方案名称");
        button(r, {left.x, left.y + (compact ? 37.f : 57.f), compact ? left.w * .32f : left.w, 17}, "新建方案", [this] {
            stopInspect();
            loadout = Json{{"slotIndex", slot},
                           {"name", "新方案"},
                           {"primaryGunId", ""},
                           {"secondaryGunId", ""},
                           {"meleeId", ""},
                           {"tacticalId", ""},
                           {"primaryAttachments", Json::array()},
                           {"secondaryAttachments", Json::array()}};
            loadoutName = "新方案";
            gunsDirty = true;
            gunsmithTab = 1;
            gunsmithPane = 1;
            gunsmithWeaponCategory = 0;
            search.clear();
            listOffset = 0;
            clearPreview();
        });
        button(r,
               {left.x + (compact ? left.w * .34f : 0.f), left.y + (compact ? 37.f : 77.f),
                compact ? left.w * .32f : left.w, 17},
               "克隆预设", [this] {
                   gunsmithTab = 2;
                   gunsmithPane = 1;
                   gunsmithWeaponCategory = 0;
                   listOffset = 0;
                   search.clear();
               });
        button(
            r,
            {left.x + (compact ? left.w * .68f : 0.f), left.y + (compact ? 37.f : 97.f),
             compact ? left.w * .32f : left.w, 17},
            "设为出战", [this] { gun(Gun::SetActiveLoadout, {{"slotIndex", slot}}); },
            !gunsDirty &&
                std::ranges::any_of(loadouts, [&](auto const& v) { return integer(v, "slotIndex") == slot; }));
        tabButton(r, {left.x, left.y + (compact ? 56.f : 120.f), left.w * (compact ? .28f : .5f) - 1, 17}, "主武器",
                  !secondary, [this] {
                      stopInspect();
                      secondary = false;
                      gunsmithWeaponCategory = 0;
                      clearPreview();
                      listOffset = 0;
                  });
        tabButton(r,
                  {left.x + left.w * (compact ? .29f : .5f), left.y + (compact ? 56.f : 120.f),
                   left.w * (compact ? .28f : .5f), 17},
                  "副武器", secondary, [this] {
                      stopInspect();
                      secondary = true;
                      gunsmithWeaponCategory = 0;
                      clearPreview();
                      listOffset = 0;
                  });
        auto const foot = left.y + left.h - 19;
        auto const previewY = left.y + (compact ? 76.f : 141.f);
        auto const nameY = compact ? left.y + left.h - 15.f : foot - 18.f;
        if (!gunId.empty() && nameY >= previewY) {
            Rect const box{left.x, previewY, left.w, nameY - previewY - 2.f};
            if (box.h >= 18.f) {
                r.fill(box, Line);
                r.fill(box.inset(1), {.23f, .28f, .30f});
                drawTaczPreview(r, box.inset(4), gunId, false, gateway.classifyWeaponIcon(gunId));
            }
            auto const label = weaponIt != weaponList.end() ? str(*weaponIt, "displayName") : std::string{};
            r.text({left.x, nameY, left.w, 14}, gateway.resolveDisplayName(gunId, label), White, 1.f, Align::Center);
        }
        button(
            r,
            {left.x + (compact ? left.w * .58f : 0.f), compact ? left.y + 56.f : foot, compact ? left.w * .42f : left.w,
             17},
            "3D 检视 / Z 键改枪", [this] { requestLoadoutSave(true); }, !gunId.empty(), Amber);
    }
    if (showAssembly) {
        if (!compact) r.text({middle.x, middle.y, middle.w, 14}, "02   /   白名单组装", Cyan, .82f);
        auto const tw = middle.w / 3;
        auto chooseTab = [this](int t) {
            if (gunsmithTab == t) return;
            gunsmithTab = t;
            gunsmithWeaponCategory = 0;
            listOffset = 0;
            search.clear();
        };
        tabButton(r, {middle.x, middle.y + (compact ? 0.f : 16.f), tw - 2, 16}, "配件", gunsmithTab == 0,
                  [=] { chooseTab(0); });
        tabButton(r, {middle.x + tw, middle.y + (compact ? 0.f : 16.f), tw - 2, 16}, "武器", gunsmithTab == 1,
                  [=] { chooseTab(1); });
        tabButton(r, {middle.x + 2 * tw, middle.y + (compact ? 0.f : 16.f), tw, 16}, "预设", gunsmithTab == 2,
                  [=] { chooseTab(2); });
        float rowY = middle.y + (compact ? 18.f : 37.f);
        auto setPart = [this, partsKey, equipped](std::string_view type, std::string const& id) {
            auto next = equipped;
            std::erase_if(next, [=](auto const& item) { return slotName(item.first) == type; });
            // Empty ID explicitly suppresses OEM default in offline JSON evaluation.
            if (!id.empty()) next.emplace_back(type, id);
            loadout[partsKey] = std::move(next);
            gunsDirty = true;
            gunCurrent.reset();
        };
        if (gunsmithTab == 0) {
            auto const partColumns = compact ? 6 : 3;
            auto const sw = middle.w / static_cast<float>(partColumns);
            for (int i = 0; i < 6; ++i) {
                auto const slotType = slots[static_cast<std::size_t>(i)];
                auto const present =
                    std::ranges::find_if(equipped, [=](auto const& p) { return slotName(p.first) == slotType; });
                Rect b{middle.x + static_cast<float>(i % partColumns) * sw,
                       rowY + static_cast<float>(i / partColumns) * 36.f, sw - 2, compact ? 16.f : 33.f};
                if (compact) {
                    tabButton(r, b, slotLabels[static_cast<std::size_t>(i)], selectedPart == i, [this, i] {
                        selectedPart = i;
                        listOffset = 0;
                    });
                    continue;
                }
                r.drawCard(b, i == selectedPart);
                r.icon({b.x + 2, b.y + 3, 15, 15}, std::string("slot_") + std::string(slotType) + ".png",
                       i == selectedPart ? Cyan : Muted, "+");
                r.text({b.x + 18, b.y + 2, b.w - 20, 14}, slotLabels[static_cast<std::size_t>(i)], White, .80f);
                auto const part =
                    present == equipped.end() ? partList.end() : std::ranges::find_if(partList, [&](auto const& v) {
                        return str(v, "attachmentId") == present->second;
                    });
                r.text({b.x + 3, b.y + 17, b.w - 5, 14},
                       present == equipped.end() ? "空位" : gateway.resolveDisplayName(
                           present->second, part != partList.end() ? str(*part, "displayName") : std::string{}),
                       Muted, .80f);
                targets.push_back({b, [this, i] {
                                       selectedPart = i;
                                       listOffset = 0;
                                   }});
            }
            rowY += compact ? 18.f : 73.f;
        }
        auto const q = lower(search);
        std::vector<Json const*> filtered;
        if (gunsmithTab == 1) {
            std::array<bool, gunsmithFilterLabels.size()> present{};
            present[0] = true;
            std::vector<std::pair<Json const*, int>> candidates;
            for (auto const& entry : weaponList) {
                auto const id = str(entry, "gunId");
                if (id.empty()) continue;
                auto const category = str(entry, "category");
                auto const type = weaponCategory(entry, id);
                bool const wrongSlot = category == "primary" ? secondary
                                       : category == "secondary" || category == "pistol" || type == 6 ? !secondary
                                                                                                       : false;
                if (type == attachmentCategory || wrongSlot) continue;
                present[static_cast<std::size_t>(type)] = true;
                candidates.emplace_back(&entry, type);
            }
            if (!present[static_cast<std::size_t>(gunsmithWeaponCategory)]) {
                gunsmithWeaponCategory = 0;
                listOffset = 0;
            }
            int const nTabs = static_cast<int>(std::ranges::count(present, true));
            int const columns = std::min(nTabs, std::max(1, static_cast<int>(middle.w / 43.f)));
            auto const stride = middle.w / static_cast<float>(columns);
            int n = 0;
            for (int i = 0; i < static_cast<int>(present.size()); ++i) {
                if (!present[static_cast<std::size_t>(i)]) continue;
                tabButton(r, {middle.x + static_cast<float>(n % columns) * stride,
                              rowY + static_cast<float>(n / columns) * 16.f, stride - 2.f, 14.f},
                          gunsmithFilterLabels[static_cast<std::size_t>(i)], gunsmithWeaponCategory == i, [this, i] {
                              gunsmithWeaponCategory = i;
                              listOffset = 0;
                          });
                ++n;
            }
            rowY += static_cast<float>((nTabs + columns - 1) / columns) * 16.f;
            for (auto const& [entry, type] : candidates) {
                if (gunsmithWeaponCategory != 0 && gunsmithWeaponCategory != type) continue;
                auto const id = str(*entry, "gunId");
                if (q.empty() || matches(q, gateway.resolveDisplayName(id, str(*entry, "displayName")), id))
                    filtered.push_back(entry);
            }
        }
        auto const partType = slots[static_cast<std::size_t>(selectedPart)];
        auto const findW = (gunsmithTab == 0 ? middle.w - 44 : middle.w);
        textBox(r, {middle.x, rowY, findW, 17}, Input::Search,
                gunsmithTab == 0   ? "搜索白名单配件"
                : gunsmithTab == 1 ? "搜索武器"
                                   : "搜索预设");
        if (gunsmithTab == 0)
            button(
                r, {middle.x + findW + 3, rowY, 41, 17}, "卸下", [=] { setPart(partType, {}); },
                std::ranges::any_of(equipped, [=](auto const& p) { return slotName(p.first) == partType; }));
        rowY += compact ? 18.f : 21.f;
        auto const* oemIds = weaponIt != weaponList.end() ? &list(*weaponIt, "oemAttachmentIds") : nullptr;
        auto const isOemForCurrentWeapon = [oemIds](std::string_view id) {
            return oemIds && std::ranges::any_of(*oemIds, [id](Json const& value) {
                auto const* key = value.get_ptr<std::string const*>();
                return key && *key == id;
            });
        };
        auto entries = [&](Json const& items, auto&& can) {
            for (auto const& item : items)
                if (can(item)) filtered.push_back(&item);
        };
        if (gunsmithTab == 0 && weaponIt != weaponList.end()) {
            auto const& allow = list(*weaponIt, "compatibleAttachmentIds");
            entries(partList, [&](auto const& v) {
                auto const id = str(v, "attachmentId");
                return !id.empty() && slotName(str(v, "slotType")) == partType &&
                       std::ranges::any_of(allow, [&](auto const& key) { return key == id; }) &&
                       matches(q, gateway.resolveDisplayName(id, str(v, "displayName")), id);
            });
            std::stable_partition(filtered.begin(), filtered.end(), [&](Json const* entry) {
                return isOemForCurrentWeapon(str(*entry, "attachmentId"));
            });
        } else if (gunsmithTab == 2)
            entries(list(s.gunsmith, "presets"),
                    [&](auto const& v) { return matches(q, str(v, "name"), str(v, "presetId")); });
        if (filtered.empty()) {
            auto const message = !s.gunsmith.is_object() ? "等待武器目录同步"
                                : gunsmithTab == 0 && q.empty() ? "该槽位暂无可用兼容配件"
                                                                 : "无匹配条目";
            r.text({middle.x, rowY, middle.w, 20}, message, Muted, .80f, Align::Center);
        }
        rows(r, {middle.x, rowY, middle.w, middle.y + middle.h - rowY}, static_cast<int>(filtered.size()),
             compact ? 17.f : 23.f, [&](int i, Rect b) {
                 auto const& v = *filtered[static_cast<std::size_t>(i)];
                 auto const id = str(v, gunsmithTab == 0 ? "attachmentId" : gunsmithTab == 1 ? "gunId" : "presetId");
                 bool const oem = gunsmithTab == 0 && isOemForCurrentWeapon(id);
                 bool const open = oem || boolean(v, "unlocked", true);
                 r.drawCard(b);
                 if (oem) r.fill({b.x, b.y + 1.f, 2.f, b.h - 2.f}, Amber);
                 auto label = str(v, "displayName", str(v, "name"));
                 if (gunsmithTab < 2) {
                     bool const part = gunsmithTab == 0;
                     auto const fallback = part ? std::string("slot_") + std::string(partType) + ".png"
                                                : std::string(gateway.classifyWeaponIcon(id));
                     drawTaczPreview(r, {b.x + 3, b.y + 1, 24, b.h - 2}, id, part, fallback);
                     label = gateway.resolveDisplayName(id, label);
                 } else if (label.empty()) {
                     label = id;
                 }
                 if (oem && !label.contains("原厂")) label += " (原厂)";
                 auto const textX = gunsmithTab < 2 ? 30.f : 3.f;
                 r.text({b.x + textX, b.y, b.w - textX - 49.f, b.h}, label, oem ? Amber : open ? White : Muted);
                 if (gunsmithTab == 2) {
                     button(
                         r, {b.x + b.w - 46, b.y + 1, 45, b.h - 2}, "克隆",
                         [this, id] {
                             gun(Gun::ClonePreset, {{"slotIndex", slot}, {"presetId", id}});
                             gunsDirty = false;
                         },
                         !id.empty(), Amber);
                 } else if (open) {
                     bool const selected = gunsmithTab == 0 ? std::ranges::any_of(equipped, [&](auto const& p) {
                         return slotName(p.first) == partType && p.second == id;
                     }) : id == gunId;
                     button(
                         r, {b.x + b.w - 44, b.y + 1, 43, b.h - 2}, selected ? "已装备" : "装备",
                         [this, id, gunKey, partsKey, setPart, partType] {
                             stopInspect();
                             if (gunsmithTab == 0)
                                 setPart(partType, id);
                             else {
                                 loadout[gunKey] = id;
                                 loadout[partsKey] = Json::array();
                                 gunsDirty = true;
                                 clearPreview();
                             }
                         },
                         !selected);
                 } else {
                     auto const& items = list(s.shop, "items");
                     auto const found = std::ranges::find_if(items, [&](auto const& item) {
                         if (!boolean(item, "enabled", true)) return false;
                         auto const itemId = str(item, "itemId");
                         return itemId == id || productEntity(item, s.gunsmith, itemId) == id;
                     });
                     auto const price = std::format("{} {}", count(v, "price"), currencyLabel(str(v, "currency")));
                     button(
                         r, {b.x + b.w - 47, b.y + 1, 46, b.h - 2}, price,
                         [this, item = found != items.end() ? *found : Json{},
                          hash = str(s.shop, "catalogHash", s.shopCatalogHash)] {
                             if (isInActiveMatch(*session.snapshot())) return;
                             if (item.is_object())
                                 openPurchase(item, hash);
                             else
                                 setScreen(Screen::ArmoryShop);
                         },
                         !isInActiveMatch(s), Amber);
                 }
             });
    }
    if (!showStats) return;
    if (!compact) r.text({right.x, right.y, right.w, 14}, "03   /   武器性能对比", Amber, .82f);
    if (!gunId.empty() && !gunBase) gunBase = gateway.previewGunConfig(gunId, {});
    if (!gunId.empty() && !gunCurrent) gunCurrent = gateway.previewGunConfig(gunId, equipped);
    auto const base = gunBase.value_or(GunStatsPreview{});
    auto const live = gunCurrent.value_or(GunStatsPreview{});
    r.text({right.x, right.y + (compact ? 0.f : 13.f), right.w, 14}, "基线  /  草稿", Muted, .80f);
    struct Stat {
        std::string_view label, icon;
        float base, current, norm;
        bool reverse;
        int decimals;
    };
    Stat const stats[]{
        {"射速 / RPM", "stat_rpm.png", float(base.rpm), float(live.rpm), 1200, false, 0},
        {"伤害", "stat_damage.png", base.damage, live.damage, 50, false, 1},
        {"穿甲 / %", "stat_armor_pierce.png", base.armorIgnore * 100, live.armorIgnore * 100, 100, false, 0},
        {"爆头倍率", "stat_headshot_mult.png", base.headshotMultiplier, live.headshotMultiplier, 3, false, 2},
        {"有效射程", "stat_range.png", base.effectiveRange, live.effectiveRange, 150, false, 1},
        {"弹速", "stat_muzzle_velocity.png", base.ammoSpeed, live.ammoSpeed, 2000, false, 1},
        {"开镜 / 秒", "stat_ads_speed.png", base.aimTime, live.aimTime, 1, true, 2},
        {"机动 / 重量", "stat_mobility.png", base.weight, live.weight, 10, true, 2},
        {live.useSilenceSound ? "消音 · 开" : "消音 · 关", "stat_silence.png", float(base.silenceDistance),
         float(live.silenceDistance), 96, true, 0},
        {"弹容量", "stat_ammo_cap.png", float(base.maxAmmoCount), float(live.maxAmmoCount), 100, false, 0},
    };
    auto const num = static_cast<float>(std::size(stats));
    float const sh = std::clamp((right.h - 48) / num, 14.f, 18.f);
    float sy = right.y + 28;
    auto const stat = [&](Stat const& st, Rect b) {
        r.icon({b.x, b.y, 11, b.h - 1}, st.icon, Muted, "+");
        r.text({b.x + 12, b.y, b.w * .55f - 11, b.h - 2}, st.label, White, .80f);
        r.text({b.x + b.w * .55f, b.y, b.w * .45f, b.h - 2}, std::format("{:.{}f}", st.current, st.decimals), White,
               .80f, Align::Right);
        auto const divisor = std::max({st.base, st.current, st.norm});
        Rect const bar{b.x + 13, b.y + b.h - 2, b.w - 13, 2};
        if (base.valid)
            r.drawStatCompareBar(bar, st.base / divisor, st.current / divisor, st.reverse);
        else
            r.drawProgressBar(bar, st.current / divisor);
    };
    if (compact && live.valid) {
        rows(r, {right.x, right.y + 15, right.w, right.h - 37}, static_cast<int>(std::size(stats)), 18.f,
             [&](int i, Rect b) { stat(stats[i], b); });
    } else if (live.valid) {
        for (auto const& st : stats) {
            stat(st, {right.x, sy, right.w, sh});
            sy += sh;
        }
    } else {
        r.text({right.x, right.y + 19, right.w, 26}, "选择枪械以查看属性", Muted, .80f, Align::Center);
    }
    button(
        r, {right.x, right.y + right.h - 19, right.w, 19}, gunsDirty ? "保存方案 *" : "保存方案",
        [this] { requestLoadoutSave(false); },
        !str(loadout, "primaryGunId").empty() || !str(loadout, "secondaryGunId").empty(), Amber);
}

void ClientUiHost::Impl::shop(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    float const w = a.w / 7.f;
    for (std::size_t i = 0; i < categories.size(); ++i)
        tabButton(r, {a.x + static_cast<float>(i) * w, a.y, w - 2, 18}, categoryLabels[i], shopCategory == static_cast<int>(i),
                  [this, i] {
                      shopCategory = static_cast<int>(i);
                      listOffset = 0;
                  });
    auto const& wallet = field(s.inventory, "wallet");
    textBox(r, {a.x, a.y + 23, a.w * .47f, 19}, Input::Search, "搜索商品、枪械 ID 或标签");
    r.text({a.x + a.w * .49f, a.y + 23, a.w * .51f, 19},
           std::format("击杀点 {}  /  竞技币 {}", count(wallet, "killPoints"), count(wallet, "arenaCoins")), Amber,
           .80f, Align::Right);
    auto const cat = categories[static_cast<std::size_t>(shopCategory)];
    auto const q = lower(search);
    auto const hash = str(s.shop, "catalogHash", s.shopCatalogHash);
    auto const& own = list(s.inventory, "ownership");
    auto owned = [&](std::string_view id) {
        return std::ranges::any_of(own, [&](Json const& v) {
            auto const* literal = v.get_ptr<std::string const*>();
            return literal ? *literal == id : str(v, "itemId") == id;
        });
    };
    auto const& gateway = ClientTaczGateway::getInstance();
    std::vector<Json const*> visibleItems;
    for (auto const& item : list(s.shop, "items")) {
        if (str(item, "category") != cat || !boolean(item, "enabled", true) || str(item, "skuId").empty()) continue;
        auto const id = str(item, "itemId");
        if (q.empty()) {
            visibleItems.push_back(&item);
            continue;
        }
        auto const entity = productEntity(item, s.gunsmith, id);
        if (matches(q, gateway.resolveDisplayName(entity.empty() ? id : entity, str(item, "displayName")), id) ||
            matches(q, str(item, "caliber"), str(item, "description")) ||
            std::ranges::any_of(list(item, "tags"), [&](auto const& tag) {
                return tag.is_string() && matches(q, tag.template get<std::string>());
            }))
            visibleItems.push_back(&item);
    }
    if (visibleItems.empty())
        r.text({a.x, a.y + 52, a.w, 24}, s.shop.is_null() ? "正在同步商品目录" : "该分类没有匹配商品", Muted, .9f,
               Align::Center);
    rows(r, {a.x, a.y + 48, a.w, a.h - 48}, static_cast<int>(visibleItems.size()), 36, [&](int i, Rect b) {
        auto const& item = *visibleItems[static_cast<std::size_t>(i)];
        auto const sku = str(item, "skuId"), id = str(item, "itemId");
        auto const currency = str(item, "currency", "kill_points");
        auto const prerequisite = str(item, "prerequisiteItemId");
        auto const isOwned = boolean(item, "permanent", true) && owned(id);
        auto const missing = !prerequisite.empty() && !owned(prerequisite);
        auto const price = integer<std::int64_t>(item, "price", -1),
                   original = integer<std::int64_t>(item, "originalPrice"),
                   limit = integer<std::int64_t>(item, "limitPerPlayer");
        auto const entity = productEntity(item, s.gunsmith, id);
        auto const category = static_cast<std::size_t>(shopCategory);
        auto const name = gateway.resolveDisplayName(entity.empty() ? id : entity, str(item, "displayName"));
        r.drawCard(b, b.contains(r.mouse));
        drawTaczPreview(r, {b.x + 3, b.y + 2, 25, b.h - 4}, entity, cat == "attachment", iconsByCategory[category]);
        bool const narrow = b.w < 245.f;
        float const priceStart = b.x + b.w - (narrow ? 98.f : 124.f);
        float const descriptionW = priceStart - (b.x + 31.f) - 4.f;
        r.text({b.x + 31, b.y + 2, descriptionW, 14}, name, White);
        auto sub = str(item, "description");
        if (!prerequisite.empty()) sub = "前置：" + prerequisite + "   " + sub;
        if (limit > 0) sub = std::format("限购 {}   ", limit) + sub;
        r.text({b.x + 31, b.y + 16, descriptionW, 14}, sub, missing ? Red : Muted);
        if (!narrow) r.icon({priceStart, b.y + 2, 13, 14}, currencyIcon(currency), Amber, "$");
        auto display = isOwned ? "已拥有" : missing ? "有前置" : std::to_string(price);
        if (narrow && !isOwned && !missing) display += currency == "arena_coins" ? "币" : "点";
        auto const priceX = priceStart + (narrow ? 0.f : 16.f);
        r.text({priceX, b.y + 2, b.x + b.w - 59.f - priceX, 14}, display, isOwned ? Green : Amber);
        if (original > price && price >= 0)
            r.text({priceStart, b.y + 16, b.x + b.w - 59.f - priceStart, 14},
                   narrow ? std::format("原{}", original) : std::format("原价 {}", original), Muted);
        button(
            r, {b.x + b.w - 57, b.y + 6, 53, 21}, "购买", [this, item, hash] { openPurchase(item, hash); },
            !isOwned && !missing && price >= 0 && !hash.empty(), Amber);
    });
}
void ClientUiHost::Impl::supply(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    auto const tabW = std::min(81.f, (a.w - 8.f) / 3.f);
    tabButton(r, {a.x, a.y, tabW, 19}, "永久资产", !supplies, [this] {
        supplies = false;
        listOffset = 0;
    });
    tabButton(r, {a.x + tabW + 4, a.y, tabW, 19}, "消耗物资", supplies, [this] {
        supplies = true;
        listOffset = 0;
    });
    button(r, {a.x + a.w - tabW, a.y, tabW, 19}, "刷新库存", [this] { eco(Eco::RequestInventory); });
    auto const& entries = list(s.inventory, supplies ? "supplies" : "ownership");
    auto const& items = list(s.shop, "items");
    if (entries.empty())
        r.text({a.x, a.y + 32, a.w, 23}, s.inventory.is_null() ? "正在同步物资" : "暂无物资", Muted, .88f,
               Align::Center);
    rows(r, {a.x, a.y + 24, a.w, a.h - 24}, static_cast<int>(entries.size()), 36, [&](int i, Rect b) {
        auto const& item = entries[static_cast<std::size_t>(i)];
        auto const id = item.is_string() ? item.get<std::string>() : str(item, "itemId");
        auto const sku = str(item, "skuId");
        auto const catalog = std::ranges::find_if(items, [&](auto const& goods) {
            return !sku.empty() ? str(goods, "skuId") == sku : str(goods, "itemId") == id;
        });
        auto const& goods = catalog != items.end() ? *catalog : item;
        auto const goodsId = str(goods, "itemId", id);
        auto const entity = productEntity(goods, s.gunsmith, goodsId);
        auto const category = str(goods, "category");
        auto const name = ClientTaczGateway::getInstance().resolveDisplayName(
            entity.empty() ? goodsId : entity, str(goods, "displayName"));
        r.drawCard(b);
        auto const fallback = categoryIcon(category, supplies ? "ui_supply_crate.png" : "ui_gunsmith.png");
        drawTaczPreview(r, {b.x + 3, b.y + 4, 21, 25}, entity, category == "attachment", fallback);
        r.text({b.x + 28, b.y + 2, b.w - 98, 14}, name, White, .87f);
        if (supplies) {
            auto const duration = integer(item, "durationMatches"),
                       remaining = integer(item, "activeMatchesRemaining");
            auto const quantity = integer<std::int64_t>(item, "quantity");
            r.text({b.x + 28, b.y + 17, b.w - 98, 14},
                   std::format("库存 {} · 有效 {} 局 · 已激活剩余 {} 局", quantity, duration, remaining), Muted,
                   .80f);
            button(
                r, {b.x + b.w - 68, b.y + 5, 64, 21}, "下局激活",
                [this, sku] { eco(Eco::ActivateSupply, {{"skuId", sku}, {"txNonce", nonce()}}); },
                !sku.empty() && quantity > 0, Amber);
        } else {
            r.text({b.x + 28, b.y + 17, b.w - 98, 14}, str(item, "source", "永久资产"), Muted, .80f);
            button(r, {b.x + b.w - 68, b.y + 5, 64, 21}, "枪匠改装", [this] { setScreen(Screen::Gunsmith); });
        }
    });
}
void ClientUiHost::Impl::adminPanel(UiRenderer& r, Rect a, ClientSnapshot const& s) {
    bool const ready = s.admin.is_object();
    bool const isOp = boolean(s.admin, "isOp");
    auto const refresh = [this] { adminCommand({{"op", "request_snapshot"}}); };
    if (!isOp) {
        r.text({a.x, a.y + 5, a.w, 20}, ready ? "仅限拥有服务器 OP 权限的玩家" : "正在等待管理员快照", Amber, .88f,
               Align::Center);
        button(r, {a.x + (a.w - 80) * .5f, a.y + 29, 80, 20}, "刷新", refresh);
        return;
    }

    int const columns = a.w >= 390.f ? 6 : 3;
    auto const tabW = a.w / static_cast<float>(columns);
    auto const tabRows = 6 / columns;
    for (int i = 0; i < 6; ++i) {
        auto const target = static_cast<AdminTab>(i);
        bool const selected = target == adminTab;
        Rect const b{a.x + static_cast<float>(i % columns) * tabW, a.y + static_cast<float>(i / columns) * 21.f,
                     tabW - 3, 18};
        button(
            b,
            [this, target] {
                if (adminTab == target) return;
                adminTab = target;
                adminSearch.clear();
                adminArmoryTools = false;
                listOffset = 0;
            },
            true, [&] { r.drawTab(b, adminTabLabels[static_cast<std::size_t>(i)], selected); });
    }
    a.y += static_cast<float>(tabRows) * 21.f;
    a.h -= static_cast<float>(tabRows) * 21.f;

    struct Action {
        std::string_view label;
        Json payload;
        Color tint = Cyan;
        bool close = false;
        bool enabled = true;
    };
    auto const action = [&](Rect b, Action const& cmd) {
        button(
            r, b, cmd.label, [this, data = cmd.payload, close = cmd.close] { adminCommand(data, close); }, cmd.enabled,
            cmd.tint);
    };
    auto const actionRow = [&](Rect b, std::span<Action const> cmds) {
        auto const stride = (b.w + 4.f) / static_cast<float>(cmds.size());
        for (std::size_t i = 0; i < cmds.size(); ++i)
            action({b.x + static_cast<float>(i) * stride, b.y, stride - 4.f, b.h}, cmds[i]);
    };
    auto const form = [](std::string_view name) -> Json { return {{"op", "open_form"}, {"form", name}}; };
    Action const refreshButton{"刷新", {{"op", "request_snapshot"}}};
    auto confirm = [&](Rect b, std::string_view label, std::string prompt, Json data, bool allowed) {
        button(
            r, b, label,
            [this, prompt = std::move(prompt), data = std::move(data)] {
                adminPrompt = prompt;
                pendingAdmin = data;
                dialog = Dialog::AdminConfirm;
            },
            allowed, Red);
    };
    auto const onOff = [](bool enabled) { return enabled ? "开" : "关"; };
    auto const dimensions = [](Json const& item) {
        return std::format("{}×{}×{}", integer(item, "sizeX"), integer(item, "sizeY"), integer(item, "sizeZ"));
    };

    if (adminTab == AdminTab::Overview) {
        auto const& lobby = field(s.admin, "lobby");
        auto const& setup = field(s.admin, "setup");
        bool const configured = boolean(lobby, "configured");
        bool const settingUp = boolean(setup, "active");
        bool const lobbySetup = boolean(setup, "lobby");
        auto const corner = [&](std::string_view key) {
            auto const& p = field(setup, key);
            if (!p.is_object()) return p.is_null() ? std::string("未锁定") : std::string("已锁定");
            return std::format("{:.0f},{:.0f},{:.0f}", real(p, "x"), real(p, "y"), real(p, "z"));
        };
        auto const setupAction = [](std::string_view verb) -> Json {
            return {{"op", "setup_action"}, {"action", verb}};
        };
        // Each complete row remains reachable by wheel or arrows when the viewport is short.
        rows(r, a, settingUp ? 10 : 4, 22.f, [&](int i, Rect b) {
            switch (i) {
            case 0:
                r.drawPanel(b, Amber);
                r.text(b.inset(3),
                       !configured ? "全局大厅尚未设置"
                                   : std::format("大厅位置 {:.1f}, {:.1f}, {:.1f} · 维度 {}", real(lobby, "x"),
                                                 real(lobby, "y"), real(lobby, "z"), integer(lobby, "dim")),
                       White, .86f);
                break;
            case 1:
                r.drawCard(b);
                r.text(b.inset(3),
                       std::format("大厅保护：{} · 半径 {:.1f} · {}", onOff(boolean(lobby, "protectLobby")),
                                   real(lobby, "protectRadius"),
                                   boolean(lobby, "hasBounds") ? "已框选保护盒" : "未框选保护盒"),
                       Muted, .84f);
                break;
            case 2: {
                Action const cmds[]{{"设为当前位置", {{"op", "set_lobby"}}},
                                    {"框选大厅保护盒", {{"op", "edit_lobby"}}, Amber}};
                actionRow(b, cmds);
                break;
            }
            case 3: {
                Action const cmds[]{{"重载全部配置", {{"op", "reload_all"}}, Amber},
                                    {"打开表单管理总控", form("hub"), Cyan, true}};
                actionRow(b, cmds);
                break;
            }
            case 4:
                r.drawPanel(b, Amber);
                r.text(b.inset(3),
                       lobbySetup ? "正在框选全局大厅"
                                  : "正在布置模板 · " + str(setup, "displayName", str(setup, "id")),
                       Amber, .9f);
                break;
            case 5:
                r.text({b.x + 3, b.y, b.w * .5f - 5, b.h}, "A: " + corner("cornerA"), White, .83f);
                r.text({b.x + b.w * .5f, b.y, b.w * .5f - 3, b.h}, "B: " + corner("cornerB"), White, .83f);
                break;
            case 6:
                r.text(b,
                       std::format("{} · 集结{} / 红{} 蓝{} 中立{} 目标{}",
                                   boolean(setup, "boundsReady") ? dimensions(setup) : "等待框选",
                                   boolean(setup, "hasGather") ? 1 : 0, integer(setup, "redCount"),
                                   integer(setup, "blueCount"), integer(setup, "ffaCount"),
                                   integer(setup, "objectiveCount")),
                       Muted, .84f);
                break;
            case 7: {
                Action const cmds[]{{"锁角点 A", setupAction("corner_a")},
                                    {"锁角点 B", setupAction("corner_b")},
                                    {"设集结", setupAction("gather")}};
                actionRow(b, cmds);
                break;
            }
            case 8: {
                Action const cmds[]{{"加红点", setupAction("red"), Red, false, !lobbySetup},
                                    {"加蓝点", setupAction("blue"), Blue, false, !lobbySetup},
                                    {"撤销", setupAction("undo"), Amber}};
                actionRow(b, cmds);
                break;
            }
            case 9: {
                Action const cmds[]{{"保存", setupAction("save"), Green}, {"取消", setupAction("cancel"), Red}};
                actionRow(b, cmds);
                break;
            }
            default:
                break;
            }
        });
        return;
    }

    auto const toolbar = [&](std::span<Action const> cmds) {
        // Keep at least one complete 40-unit card at the minimum body height.
        float const h = std::clamp(a.h - 43.f, 14.f, 20.f);
        actionRow({a.x, a.y, a.w, h}, cmds);
        a.y += h + 3.f;
        a.h -= h + 3.f;
    };
    std::string_view listKey;
    bool const deferTemplateToolbar = adminTab == AdminTab::Templates && a.w < 275.f && a.h < 81.f;
    Action const templateToolbar[]{{"＋ 新建模板（表单）", form("create_template"), Amber, true}, refreshButton};
    switch (adminTab) {
    case AdminTab::Templates:
        if (!deferTemplateToolbar) toolbar(templateToolbar);
        listKey = "templates";
        break;
    case AdminTab::Armory: {
        bool const narrow = a.w < 310.f;
        Action const cmds[]{{narrow ? "手持入库" : "手持入库（表单）", form("add_armory"), Amber, true},
                            {narrow ? "箱子导入" : "箱子导入（表单）", form("import_chest"), Amber, true},
                            refreshButton};
        if (a.h < 103.f) {
            // Keep search, both filter rows, and a complete card visible at high GUI scale.
            float const toolW = 48.f;
            textBox(r, {a.x, a.y, a.w - toolW - 4.f, 16}, Input::AdminSearch, "搜索军械名称、ID 或 TaCZ 实体");
            tabButton(r, {a.x + a.w - toolW, a.y, toolW, 16}, "工具", adminArmoryTools,
                      [this] { adminArmoryTools = !adminArmoryTools; });
            a.y += 19.f;
            a.h -= 19.f;
            if (adminArmoryTools) {
                actionRow({a.x, a.y, a.w, 19}, cmds);
                return;
            }
        } else {
            adminArmoryTools = false;
            toolbar(cmds);
            textBox(r, {a.x, a.y, a.w, 17}, Input::AdminSearch, "搜索军械名称、ID 或 TaCZ 实体");
            a.y += 20.f;
            a.h -= 20.f;
        }
        int const filterColumns = a.w >= 345.f ? 10 : 5;
        auto const stride = a.w / static_cast<float>(filterColumns);
        for (int i = 0; i < static_cast<int>(armoryFilterLabels.size()); ++i) {
            tabButton(r, {a.x + static_cast<float>(i % filterColumns) * stride,
                          a.y + static_cast<float>(i / filterColumns) * 15.f, stride - 2.f, 14.f},
                      armoryFilterLabels[static_cast<std::size_t>(i)], adminArmoryCategory == i, [this, i] {
                          adminArmoryCategory = i;
                          listOffset = 0;
                      });
        }
        auto const height = static_cast<float>(10 / filterColumns) * 15.f + 2.f;
        a.y += height;
        a.h -= height;
        listKey = "armory";
        break;
    }
    case AdminTab::Shop: {
        Action const cmds[]{{"＋ 新增商品（表单）", form("edit_shop"), Amber, true}, refreshButton};
        toolbar(cmds);
        listKey = "shop";
        break;
    }
    case AdminTab::Kits: {
        Action const cmds[]{{"＋ 创建套装（表单）", form("create_kit"), Amber, true}, refreshButton};
        toolbar(cmds);
        listKey = "kits";
        break;
    }
    case AdminTab::Rooms: {
        bool const wrap = a.w < 310.f && a.h >= 92.f;
        bool const narrow = a.w < 310.f && !wrap;
        Action const cmds[]{{narrow ? "编辑配置" : "编辑插件配置", form("edit_config"), Amber, true},
                            {narrow ? "500击杀点" : "＋500 击杀点",
                             {{"op", "grant_test_currency"}, {"killPoints", 500}, {"arenaCoins", 0}}},
                            {narrow ? "500竞技币" : "＋500 竞技币",
                             {{"op", "grant_test_currency"}, {"killPoints", 0}, {"arenaCoins", 500}}},
                            refreshButton};
        if (wrap) {
            toolbar(std::span{cmds}.first<2>());
            toolbar(std::span{cmds}.last<2>());
        } else {
            toolbar(cmds);
        }
        listKey = "rooms";
        break;
    }
    case AdminTab::Overview:
        return;
    }

    auto const& entries = list(s.admin, listKey);
    bool const armory = adminTab == AdminTab::Armory;
    std::vector<Json const*> armoryEntries;
    auto const& tacz = ClientTaczGateway::getInstance();
    auto const armoryName = [&](Json const& item) {
        auto const entity = str(item, "taczEntityId"), id = str(item, "id");
        return tacz.resolveDisplayName(entity.empty() ? id : entity, str(item, "displayName", id));
    };
    if (armory) {
        auto const q = lower(adminSearch);
        for (auto const& item : entries) {
            auto const entity = str(item, "taczEntityId");
            if (adminArmoryCategory != 0 && adminArmoryCategory != weaponCategory(item, entity)) continue;
            if (q.empty() || matches(q, armoryName(item), str(item, "id")) || lower(entity).contains(q))
                armoryEntries.push_back(&item);
        }
    }
    auto const countEntries = armory ? armoryEntries.size() : entries.size();
    bool const rooms = adminTab == AdminTab::Rooms;
    bool const compact = a.w < 430.f;
    bool const shortList = compact && a.h < 48.f;
    bool const templatesPage = adminTab == AdminTab::Templates;
    bool const stackedTemplateActions = templatesPage && a.w < 520.f;
    bool const wrapTemplateActions = stackedTemplateActions && a.w < 275.f && a.h >= 58.f;
    auto const step = armory && a.h < 40.f ? 28.f
                     : wrapTemplateActions ? 58.f : stackedTemplateActions && shortList ? 40.f
                      : stackedTemplateActions ? 48.f : shortList ? 40.f : compact ? 48.f : 46.f;
    if (!rooms && countEntries == 0)
        r.text({a.x, a.y, a.w, 19}, armory && !entries.empty() ? "没有匹配的军械" : "暂无条目", Muted, .86f,
               Align::Center);
    auto const configRows = rooms ? (compact ? 2 : 1) : 0;
    int const headerRows = configRows + (deferTemplateToolbar ? 1 : 0);
    rows(r, a, static_cast<int>(countEntries) + headerRows, step, [&](int i, Rect b) {
        if (deferTemplateToolbar && i == 0) {
            actionRow({b.x, b.y, b.w, 20.f}, templateToolbar);
            return;
        }
        r.drawCard(b, b.contains(r.mouse));
        auto const textLine = [&](float y, float w, std::string_view label, Color tint = Muted) {
            r.text({b.x + 5, b.y + y, w, shortList ? 12.f : 13.f}, label, tint);
        };
        if (i < configRows) {
            auto const& c = field(s.admin, "config");
            if (compact && i == 1) {
                textLine(1, b.w - 10,
                         std::format("友伤 {} · 补位 {} · 平衡 {}", onOff(boolean(c, "friendlyFire")),
                                     onOff(boolean(c, "allowJoinInProgress")),
                                     onOff(boolean(c, "enforceTeamBalance"))));
                textLine(14, b.w - 10,
                         std::format("禁炸 {} · 禁碎 {} · 备弹 {}", onOff(boolean(c, "blockExplosiveTerrainDamage")),
                                     onOff(boolean(c, "blockBulletGlassBreak")),
                                     onOff(boolean(c, "provideSpareAmmoInBoxes"))));
                return;
            }
            textLine(1, b.w - 10,
                     std::format("配置 · {} · 人数 {}–{} · 目标 {}", str(c, "language", "—"), integer(c, "minPlayers"),
                                 integer(c, "maxPlayers"), integer(c, "targetScore")),
                     Amber);
            textLine(14, b.w - 10,
                     std::format("倒数 {}s · 局长 {}s · 重生 {}s · 保护 {:g}s", integer(c, "countdownSec"),
                                 integer(c, "matchDurationSec"), integer(c, "respawnDelaySec"),
                                 real(c, "spawnProtectionSec")));
            if (!compact)
                textLine(27, b.w - 10,
                         std::format(
                             "友伤 {} · 补位 {} · 平衡 {} · 禁炸 {} / 禁碎 {} · 备弹 {}",
                             onOff(boolean(c, "friendlyFire")), onOff(boolean(c, "allowJoinInProgress")),
                             onOff(boolean(c, "enforceTeamBalance")), onOff(boolean(c, "blockExplosiveTerrainDamage")),
                             onOff(boolean(c, "blockBulletGlassBreak")), onOff(boolean(c, "provideSpareAmmoInBoxes"))));
            return;
        }
        auto const index = static_cast<std::size_t>(i - headerRows);
        auto const& item = armory ? *armoryEntries[index] : entries[index];
        auto const id = str(item, rooms ? "roomId" : adminTab == AdminTab::Shop ? "skuId" : "id");
        bool const valid = !id.empty();
        auto const name = str(item, rooms ? "roomName" : "displayName", id);
        auto const buttonY = b.y + (shortList ? 25.f : compact ? 28.f : 10.f);
        auto const actionW = templatesPage ? 62.f : compact ? std::min(b.w * .26f, 68.f) : 64.f;
        auto const at = [&](int n) -> Rect {
            if (stackedTemplateActions) {
                auto const i = 5 - n;
                auto const columns = wrapTemplateActions ? 3 : 5;
                auto const stride = (b.w - 4.f) / static_cast<float>(columns);
                return {b.x + 3.f + static_cast<float>(i % columns) * stride,
                        b.y + (shortList ? 25.f : 28.f) + static_cast<float>(i / columns) * 14.f,
                        stride - 2.f, shortList || wrapTemplateActions ? 12.f : 16.f};
            }
            return {b.x + b.w - static_cast<float>(n) * (actionW + 4.f), buttonY, actionW,
                    shortList ? 12.f : 16.f};
        };
        auto const label = [&](std::string detail, int actions, Color detailTint = Muted) {
            auto const textW = b.w - 10.f - ((compact || stackedTemplateActions)
                                               ? 0.f : static_cast<float>(actions) * (actionW + 4.f));
            textLine(shortList ? 1.f : 2.f, textW, name + " / " + id, White);
            textLine(shortList ? 13.f : 15.f, textW, detail, detailTint);
        };
        auto const deleteItem = [&](std::string_view op, int n = 1, bool allowed = true) {
            confirm(at(n), "删除", "确认删除 " + id + "？",
                    {{"op", op}, {adminTab == AdminTab::Shop ? "skuId" : "id", id}}, valid && allowed);
        };
        switch (adminTab) {
        case AdminTab::Templates: {
            std::string mapModes;
            for (auto const& value : list(item, "modes"))
                if (auto const modeName = value.get_ptr<std::string const*>()) {
                    if (!mapModes.empty()) mapModes += '/';
                    mapModes += *modeName;
                }
            bool const inUse = boolean(item, "inUse");
            bool const maintenance = boolean(item, "maintenance");
            label(std::format("{} · {} 人 · {}{}{}", dimensions(item), integer(item, "maxPlayers"), mapModes,
                              maintenance ? " · 维护中" : "", inUse ? " · 使用中" : ""),
                  5, maintenance ? Amber : Muted);
            action(at(5), {"编辑", {{"op", "template_edit"}, {"id", id}}, Cyan, true, valid && !inUse});
            auto const maintenanceLabel = std::string("维护:") + onOff(maintenance);
            action(at(4), {maintenanceLabel, {{"op", "template_maintenance"}, {"id", id}, {"maintenance", !maintenance}},
                           maintenance ? Amber : Cyan, false, valid});
            auto const rule = [&](int n, std::string_view namePrefix, std::string_view key) {
                auto const value = boolean(item, key);
                auto const buttonLabel = std::string(namePrefix) + ':' + onOff(value);
                action(at(n), {buttonLabel,
                               {{"op", "template_rule"}, {"id", id}, {"key", key}, {"value", !value}},
                               value ? Amber : Cyan,
                               false,
                               valid});
            };
            rule(3, "爆炸", "allowExplosionDestroy");
            rule(2, "碎玻璃", "allowGlassBreak");
            deleteItem("template_delete", 1, !inUse);
            break;
        }
        case AdminTab::Armory: {
            auto const category = str(item, "category");
            bool const primary = category == "primary";
            bool const switchable = primary || category == "secondary";
            auto const listing = armoryListing(item, list(s.admin, "shop"));
            auto const state = listing.listed ? "已上架" : listing.skuId.empty() ? "未上架" : "已下架";
            auto const tint = listing.listed ? Green : listing.skuId.empty() ? Muted : Amber;
            if (!listing.skuId.empty()) r.fill({b.x, b.y + 1, 2, b.h - 2}, tint);
            if (step < 40.f) {
                // At the minimum viewport, use one line of text/status and one of actions.
                r.drawBadge({b.x + 4, b.y + 1, 41, 11}, state, tint);
                r.text({b.x + 49, b.y + 1, b.w - 54, 11}, armoryName(item), White);
            } else {
                auto const reserved = compact ? 0.f : (switchable ? 3.f : 2.f) * (actionW + 4.f);
                textLine(1.f, b.w - 10.f - reserved, armoryName(item) + " / " + id, White);
                r.drawBadge({b.x + 4, b.y + 14, 43, 11}, state, tint);
                auto const type = armoryFilterLabels[static_cast<std::size_t>(weaponCategory(item, str(item, "taczEntityId")))];
                r.text({b.x + 50, b.y + 13, b.w - 55.f - reserved, 13},
                       std::format("{} · {} · {} 击杀点 · {} · {}", type, str(item, "taczEntityId"),
                                   integer(item, "requiredKills"), boolean(item, "allowModify") ? "可改装" : "锁定改装",
                                   boolean(item, "enabled") ? "启用" : "停用"), Muted);
            }
            auto const armoryAt = [&](int n) -> Rect {
                if (step >= 40.f) return at(n);
                auto const stride = (b.w - 6.f) / 3.f;
                return {b.x + 3.f + static_cast<float>(3 - n) * stride, b.y + 12.f, stride - 2.f, 12.f};
            };
            if (switchable)
                action(armoryAt(3), {primary ? "切副武" : "切主武",
                               {{"op", "armory_set_category"}, {"id", id},
                                {"category", primary ? "secondary" : "primary"}}, Cyan, false, valid});
            if (listing.skuId.empty()) {
                button(r, armoryAt(2), "上架商城", [this, id] {
                    // Recheck the latest snapshot, not the card's possibly stale hit target.
                    auto const latest = session.snapshot();
                    auto const& armory = list(latest->admin, "armory");
                    auto const item = std::ranges::find_if(armory, [&](auto const& v) { return str(v, "id") == id; });
                    if (item == armory.end() || !boolean(latest->admin, "isOp") || isInActiveMatch(*latest)) return;
                    auto const current = armoryListing(*item, list(latest->admin, "shop"));
                    if (current.skuId.empty()) adminCommand({{"op", "armory_to_shop"}, {"id", id}}, true);
                    else adminCommand({{"op", "open_form"}, {"form", "edit_shop"}, {"skuId", current.skuId}}, true);
                }, valid, Amber);
            } else {
                action(armoryAt(2), {"编辑商品", {{"op", "open_form"}, {"form", "edit_shop"}, {"skuId", listing.skuId}},
                                     Cyan, true, valid});
            }
            confirm(armoryAt(1), "移除", "确认从军械库移除 " + id + "？", {{"op", "armory_remove"}, {"id", id}}, valid);
            break;
        }
        case AdminTab::Shop: {
            bool const active = boolean(item, "enabled");
            label(std::format("{} {} · {} · {} · {}", count(item, "price"), currencyLabel(str(item, "currency")),
                              active ? "已上架" : "已下架", str(item, "category"),
                              boolean(item, "permanent") ? "永久" : "消耗"),
                  3);
            action(at(3), {active ? "下架" : "启用",
                           {{"op", "shop_toggle"}, {"skuId", id}, {"enabled", !active}},
                           active ? Amber : Green,
                           false,
                           valid});
            action(at(2), {"编辑", {{"op", "open_form"}, {"form", "edit_shop"}, {"skuId", id}}, Cyan, true, valid});
            deleteItem("shop_delete");
            break;
        }
        case AdminTab::Kits:
            label(std::format("{} · {} 件 · {}", boolean(item, "isDefault") ? "默认套装" : "自定义预设",
                              integer(item, "itemCount"), boolean(item, "enabled") ? "启用" : "停用"),
                  1);
            deleteItem("kit_delete");
            break;
        case AdminTab::Rooms: {
            auto const state = str(item, "state");
            label(std::format("#{} · {} · {}/{} · {} · {} · {}", str(item, "roomCode", "—"),
                              boolean(item, "isPrivate") ? "私密" : "公开", integer(item, "playerCount"),
                              integer(item, "maxPlayers"), str(item, "mode"), state, str(item, "templateId")),
                  2);
            action(at(2), {"强开", {{"op", "room_force"}, {"roomId", id}, {"action", "start"}}, Amber, false, valid});
            confirm(at(1), "强停", "确认强制停止 " + name + "？",
                    {{"op", "room_force"}, {"roomId", id}, {"action", "stop"}}, valid);
            break;
        }
        case AdminTab::Overview:
            break;
        }
    });
}

void ClientUiHost::Impl::drawDialog(UiRenderer& r, ClientSnapshot const& s) {
    targets.clear();
    listLimit = 0;
    r.fill({0, 0, r.width, r.height}, {0, 0, 0, .59f});
    if (dialog == Dialog::BuildProgress) {
        auto const& build = field(s.lobby, "buildProgress");
        bool const active = boolean(build, "active");
        auto const code = active ? str(build, "roomCode") : std::string{};
        auto const name = active ? str(build, "templateName", str(build, "templateId")) : buildTemplateName;
        auto const stage = active ? str(build, "stage") : std::string{};
        auto const stageLabel = stage == "placing"    ? "正在铺设作战地图方块..."
                                : stage == "queued"   ? "正在排队等待分帧铺图..."
                                : stage == "decoding" ? "正在解码 SGPK 地图结构..."
                                                       : "正在等待服务端确认建房...";
        auto const percent = active ? std::clamp(integer(build, "progressPercent"), 0, 100) : 0;
        auto const w = std::min(r.width - 12.f, 336.f);
        constexpr float h = 120.f, pad = 10.f;
        auto const x = (r.width - w) * .5f, y = (r.height - h) * .5f;
        r.drawPanel({x, y, w, h}, Cyan);
        r.text({x + pad, y + 6, w - 2 * pad, 16}, "正在构建作战地图", White, 1.08f);
        r.text({x + pad, y + 24, w - 2 * pad, 15}, code.empty() ? name : "#" + code + "  " + name, Cyan);
        r.text({x + pad, y + 41, w - 2 * pad, 15}, stageLabel, White);
        r.drawProgressBar({x + pad, y + 61, w - 2 * pad, 10}, static_cast<float>(percent) / 100.f, Green);
        r.text({x + pad, y + 74, w - 2 * pad, 13},
               std::format("{}%  ·  {} / {} 宏块", percent, active ? integer(build, "doneTiles") : 0,
                           active ? integer(build, "totalTiles") : 0), Cyan);
        button(r, {x + pad, y + 93, w - 2 * pad, 19}, "取消建房", [this] { cancelBuild(); }, true, Amber);
        return;
    }
    float const w = std::min(r.width - 12, 290.f), h = dialog == Dialog::Create        ? 126.f
                                                       : dialog == Dialog::Preferences ? 116.f
                                                                                       : 97.f;
    auto const x = (r.width - w) * .5f, y = (r.height - h) * .5f;
    r.drawPanel({x, y, w, h}, Amber);
    auto label = dialog == Dialog::Create         ? "部署新房间"
                 : dialog == Dialog::Join         ? "解锁房间"
                 : dialog == Dialog::Purchase     ? "结算确认"
                 : dialog == Dialog::Kick         ? "踢出确认"
                 : dialog == Dialog::ForceStart   ? "强制开始确认"
                 : dialog == Dialog::AdminConfirm ? "管理员操作确认"
                                                  : "HUD 显示设置";
    r.text({x + 10, y + 6, w - 20, 18}, label, Amber, 1.05f);
    auto const foot = y + h - 27;
    button(r, {x + 10, foot, w * .5f - 14, 20}, dialog == Dialog::Preferences ? "返回" : "取消",
           [this] { dismissDialog(); });
    if (dialog == Dialog::Create) {
        auto const& templates = list(s.rooms, "templates");
        auto current = std::ranges::find_if(
            templates, [&](auto const& item) { return str(item, "templateId") == selectedTemplate; });
        if (current == templates.end() && !templates.empty()) {
            current = templates.begin();
            selectedTemplate = str(*current, "templateId");
        }
        bool const availableTemplate = current != templates.end() && !selectedTemplate.empty();
        bool const maintenance = availableTemplate && boolean(*current, "maintenance");
        auto const templateName = availableTemplate ? str(*current, "templateName", selectedTemplate) : std::string{};
        button(
            r, {x + 10, y + 27, w - 20, 18},
            availableTemplate ? "模板：" + templateName + (maintenance ? "「维护中」  ›" : "  ›")
                              : "没有可用地图模板",
            [this, available = templates] {
                auto pos = std::ranges::find_if(
                    available, [&](auto const& item) { return str(item, "templateId") == selectedTemplate; });
                if (pos != available.end()) ++pos;
                if (pos == available.end()) pos = available.begin();
                if (pos != available.end()) selectedTemplate = str(*pos, "templateId");
            },
            !templates.empty(), maintenance ? Amber : Cyan);
        button(r, {x + 10, y + 48, w - 20, 18}, std::string(modeLabels[static_cast<std::size_t>(mode)]) + "  ›",
               [this] { mode = (mode + 1) % static_cast<int>(modes.size()); });
        button(r, {x + 10, y + 69, w * .40f, 18}, privateRoom ? "私密房间" : "公开房间",
               [this] { privateRoom = !privateRoom; });
        textBox(r, {x + w * .40f + 15, y + 69, w * .60f - 25, 18}, Input::CreatePassword, "可选密码", true);
        button(
            r, {x + w * .5f + 4, foot, w * .5f - 14, 20}, "创建房间",
            [this, templateName] {
                auto const latest = session.snapshot();
                auto const& available = list(latest->rooms, "templates");
                auto const selected = std::ranges::find_if(available, [this](auto const& item) {
                    return str(item, "templateId") == selectedTemplate;
                });
                if (selected == available.end() || boolean(*selected, "maintenance")) return;
                if (!session.sendRoomAction(Room::CreateRoom, {{"templateId", selectedTemplate},
                                                               {"mode", modes[static_cast<std::size_t>(mode)]},
                                                               {"isPrivate", privateRoom}, {"password", password}})) {
                    notify("创建请求未发出 · 会话未就绪");
                    return;
                }
                buildFeedbackSeq = latest->roomFeedbackSeq;
                buildRequested = true;
                buildTemplateName = templateName;
                dismissDialog();
                dialog = Dialog::BuildProgress;
            },
            availableTemplate && !maintenance && !buildCancelling, Amber);
        if (maintenance)
            r.text({x + 10, y + 87, w - 20, 12}, "该地图模板正在维护中", Amber);
    } else if (dialog == Dialog::Join) {
        r.text({x + 10, y + 26, w - 20, 16}, joinError.empty() ? "该战局需要密码" : joinError,
               joinError.empty() ? Muted : Red, .86f);
        textBox(r, {x + 10, y + 45, w - 20, 18}, Input::JoinPassword, "输入房间密码", true);
        button(
            r, {x + w * .5f + 4, foot, w * .5f - 14, 20}, joinSpectate ? "观战" : "加入",
            [this] { sendJoin(selectedRoom, pendingJoinCode, password, joinSpectate); },
            (!selectedRoom.empty() || !pendingJoinCode.empty()) && !password.empty(), Amber);
    } else if (dialog == Dialog::Purchase) {
        auto const price = integer<std::int64_t>(buyItem, "price", -1);
        auto const currency = str(buyItem, "currency");
        auto const id = str(buyItem, "itemId");
        auto const entity = productEntity(buyItem, s.gunsmith, id);
        auto const name = ClientTaczGateway::getInstance().resolveDisplayName(
            entity.empty() ? id : entity, str(buyItem, "displayName"));
        r.text({x + 10, y + 27, w - 20, 17}, name + "   ×1", White, .89f);
        r.icon({x + 10, y + 49, 16, 14}, currencyIcon(currency), Amber, "$");
        r.text({x + 29, y + 45, w - 40, 21},
               std::format("预计扣除 {} {} · 价格以服务端校验为准", price, currencyLabel(currency)), Amber, .81f);
        button(
            r, {x + w * .5f + 4, foot, w * .5f - 14, 20}, "确认购买",
            [this, price, currency] {
                if (session.sendEconomyAction(Eco::Purchase, {{"txNonce", buyNonce},
                                                              {"skuId", str(buyItem, "skuId")},
                                                              {"quantity", 1},
                                                              {"expectedCurrency", currency},
                                                              {"expectedUnitPrice", price},
                                                              {"shopCatalogHash", shopHash}}))
                    dismissDialog();
                else
                    notify("购买请求未发出 · 可再次确认");
            },
            price >= 0 && !currency.empty() && !shopHash.empty() && !str(buyItem, "skuId").empty(), Amber);
    } else if (dialog == Dialog::Kick || dialog == Dialog::ForceStart) {
        bool const kick = dialog == Dialog::Kick;
        r.text({x + 10, y + 32, w - 20, 28}, kick ? "确认将该干员移出等待区？" : "将跳过未就绪检查并尝试开始战局。",
               White, .88f);
        button(
            r, {x + w * .5f + 4, foot, w * .5f - 14, 20}, "确认",
            [this, kick] {
                if (kick)
                    room(Room::KickPlayer, {{"uuid", selectedMember}});
                else if (!hostMatchInProgress(*session.snapshot()))
                    room(Room::ForceStart);
                dismissDialog();
            },
            !kick || !selectedMember.empty(), Red);
    } else if (dialog == Dialog::AdminConfirm) {
        r.text({x + 10, y + 29, w - 20, 26}, adminPrompt, White, .86f);
        button(
            r, {x + w * .5f + 4, foot, w * .5f - 14, 20}, "确认",
            [this] {
                adminCommand(pendingAdmin);
                dismissDialog();
            },
            pendingAdmin.is_object() && boolean(s.admin, "isOp"), Red);
    } else if (dialog == Dialog::Preferences) {
        button(r, {x + 10, y + 30, w - 20, 18}, prefs.showPing ? "Ping 遥测：显示" : "Ping 遥测：隐藏",
               [this] { prefs.showPing = !prefs.showPing; });
        button(r, {x + 10, y + 52, w - 20, 18}, prefs.pingRight ? "遥测位置：右上" : "遥测位置：左上",
               [this] { prefs.pingRight = !prefs.pingRight; });
        button(r, {x + 10, y + 74, w - 20, 18}, prefs.overlayWithModal ? "弹窗内：保留 HUD" : "弹窗内：隐藏 HUD",
               [this] { prefs.overlayWithModal = !prefs.overlayWithModal; });
    }
}

void ClientUiHost::Impl::render(ll::event::render::AfterUIRenderEvent& event) {
    if (event.screenView().getScreenName() != "hud_screen") return;
    auto ci = ll::service::bedrock::getClientInstance();
    if (!ci) return;
    std::lock_guard lock(mutex);
    if (!enabled) return;
    if (!gameScene(*ci)) {
        visible = false;
        lastHudFrame = {};
        targets.clear();
        tab = false;
        blur();
        releaseKeyboard();
        mouseOwnership(false);
        return;
    }
    auto const size = event.screenView().mSize.get();
    auto const font = ci->getFontHandle().mDefaultFont;
    if (!font || !std::isfinite(size.x) || !std::isfinite(size.y) || size.x < 80 || size.y < 80) return;
    lastHudFrame = ClientClock::now();
    viewportSize = {size.x, size.y};
    auto const scale = ci->getGuiScale();
    viewportGuiScale = std::isfinite(scale) ? std::max(1.f, scale) : 1.f;
    auto const snapshot = session.snapshot();
    auto const& s = *snapshot;
    bool const inMatch = isInActiveMatch(s), deployLocked = isRespawnLocked(s);
    if (s.accepted) syncWaitingRoom(s);
    // Consuming a revision once prevents a locally dismissed server screen from reopening.
    if (screenRevision != s.screenRevision) {
        screenRevision = s.screenRevision;
        context = s.context;
        if (s.screen <= Screen::AdminPanel) {
            // The server owns forced screen transitions and restores the held slot itself.
            stopInspect(false);
            auto next = s.screen;
            if ((inMatch || deployLocked) && isMatchRestrictedScreen(next))
                next = deployLocked ? Screen::WaitingHub : Screen::CloseAll;
            if (inMatch && !deployLocked && next == Screen::Gunsmith) next = Screen::CloseAll;
            setScreen(next, s.accepted);
            if (next == Screen::WaitingHub && !inMatch && str(s.waiting, "mode") != "ffa" &&
                str(context, "initialView") == "team_select" &&
                str(context, "roomId", waitingRoomId) == waitingRoomId && sentTeamChoice.empty()) {
                teamPickerOpen = true;
                pendingTeamChoice.clear();
            }
        }
    }
    if (s.accepted) {
        syncBuild(s);
        syncInspect(s);
        if (inspectState != InspectState::Active) {
            if ((inMatch || deployLocked) && isMatchRestrictedScreen(screen)) {
                setScreen(deployLocked ? Screen::WaitingHub : Screen::CloseAll, false);
            } else if (deployLocked && !wasRespawnLocked && screen == Screen::CloseAll) {
                setScreen(Screen::WaitingHub, false);
            } else if (inMatch && !deployLocked && (screen == Screen::Gunsmith ||
                       (wasRespawnLocked && screen == Screen::WaitingHub && !roundDeployment(s)))) {
                setScreen(Screen::CloseAll, false);
            }
        } else if (inMatch && !deployLocked) {
            stopInspect();
        }
        if ((dialog == Dialog::ForceStart && hostMatchInProgress(s)) || (dialog == Dialog::Purchase && inMatch))
            dismissDialog();
        if (!deployLocked) respawnCooldownPeak = 0;
        wasRespawnLocked = deployLocked;
    }
    visible = s.accepted && screen != Screen::CloseAll;
    mouseOwnership(visible);
    if (!visible) blur();
    startKeyboard(*ci);
    auto const gui = viewportGuiScale;
    bool const scoreboardOverModal = visible && inMatch && tab && s.hudActive && s.hud.phase >= net::HudPhase::Countdown;
    {
        UiRenderer frame(event.uiRenderContext(), *font, icons, size.x, size.y, gui);
        if (!visible && inspectState == InspectState::Active && (!inMatch || !tab))
            hud.drawInspect(frame, inspectGunName, inspectAllowModify);
        else
            hud.draw(frame, s, prefs, visible && !scoreboardOverModal, tab);
    }
    targets.clear();
    waitingRosterBounds = {};
    if (!visible || scoreboardOverModal) return;
    auto const minimum = std::clamp(1.55f / std::max(gui, 1.f), .78f, 1.f);
    auto const preferredScale = std::clamp(std::min(size.x / 410.f, size.y / 335.f), minimum, 1.f);
    // Fit a whole interactive body at higher GUI scales rather than shrinking glyphs with the panel.
    panelScale = std::min({preferredScale, size.x / 224.f, size.y / 201.f});
    UiRenderer r(event.uiRenderContext(), *font, icons, size.x, size.y, gui,
                 cursorPoint(gui, viewportSize.x, viewportSize.y), panelScale);
    r.fill({0, 0, r.width, r.height}, {0, 0, 0, .48f});
    float const maxW = screen == Screen::Gunsmith || screen == Screen::AdminPanel ? 620.f
                       : screen == Screen::WaitingHub                            ? 570.f
                       : screen == Screen::LeaveConfirm                           ? 310.f
                                                                                  : 535.f;
    auto const mx = std::min(8.f, .02f * r.width), my = std::min(8.f, .02f * r.height);
    float const w = std::min(maxW, r.width - 2.f * mx),
                h = std::min(screen == Screen::LeaveConfirm ? 173.f : 340.f, r.height - 2.f * my);
    Rect p{(r.width - w) * .5f, (r.height - h) * .5f, w, h};
    r.drawPanel(p, Amber);
    r.fill({p.x + 1, p.y + 1, p.w - 2, 25}, Back);
    bool const waitingScreen = screen == Screen::WaitingHub;
    auto const pageTitle = waitingScreen ? (deployLocked ? "重新部署" : roundDeployment(s) ? "下轮部署"
                                           : showTeamPicker(s) ? "选择阵营" : "候场备战室") : title(screen);
    bool const returnToWaiting = screen == Screen::HostConsole ||
                                 (screen == Screen::Gunsmith && !waitingRoomId.empty());
    bool const showNavigation = returnToWaiting || (!inMatch && !deployLocked && screen != Screen::PlayerHub &&
                                                     screen != Screen::LeaveConfirm && !(waitingScreen && showTeamPicker(s)));
    bool const showClose = !(waitingScreen && deployLocked);
    float const navigationW = showNavigation ? 73.f : 0.f, closeW = showClose ? 27.f : 0.f;
    r.text({p.x + 9, p.y + 3, p.w - navigationW - closeW - 21.f, 21}, pageTitle, White, 1.08f);
    listLimit = 0;
    if (showNavigation)
        button(r, {p.x + p.w - navigationW - closeW - 8.f, p.y + 5, navigationW - 3.f, 18},
               returnToWaiting ? (deployLocked ? "返回部署" : "返回等待区") : "玩家中心", [this, returnToWaiting] {
                   if (returnToWaiting) setScreen(Screen::WaitingHub, false);
                   else if (!isInActiveMatch(*session.snapshot())) setScreen(Screen::PlayerHub);
               });
    if (showClose)
        button(r, {p.x + p.w - 32, p.y + 5, 24, 18}, "×", [this] { closeModal(); });
    Rect a{p.x + 8, p.y + 30, p.w - 16, p.h - 43};
    if (dialog == Dialog::BuildProgress) {
        r.flushText();
        drawDialog(r, s);
        return;
    }
    if (buildCancelling) {
        targets.clear();
        r.text(a, "正在等待服务端取消建房…", Amber, 1.f, Align::Center);
        return;
    }
    if (a.w < 160 || a.h < 99.f) {
        r.text(a, "界面空间不足 · 请降低游戏 UI 缩放", Amber, .87f, Align::Center);
        return;
    }
    switch (screen) {
    case Screen::PlayerHub:
        playerHub(r, a, s);
        break;
    case Screen::RoomLobby:
        roomLobby(r, a, s);
        break;
    case Screen::WaitingHub:
        waiting(r, a, s);
        break;
    case Screen::HostConsole:
        hostConsole(r, a, s);
        break;
    case Screen::LeaveConfirm:
        leave(r, a);
        break;
    case Screen::Gunsmith:
        gunsmith(r, a, s);
        break;
    case Screen::ArmoryShop:
        shop(r, a, s);
        break;
    case Screen::SupplyCenter:
        supply(r, a, s);
        break;
    case Screen::AdminPanel:
        adminPanel(r, a, s);
        break;
    default:
        break;
    }
    bool const gunsmithScreen = screen == Screen::Gunsmith;
    auto const roomCodeLabel = str(s.roomFeedback, "code");
    bool const showsRoomFeedback = gunsmithScreen || screen == Screen::RoomLobby || screen == Screen::WaitingHub ||
                                   screen == Screen::HostConsole || screen == Screen::AdminPanel ||
                                   (screen == Screen::PlayerHub &&
                                    (roomCodeLabel == "build_failed" || roomCodeLabel == "build_cancelled"));
    bool const showsPurchaseResult = gunsmithScreen || screen == Screen::ArmoryShop || screen == Screen::SupplyCenter;
    auto const roomSeq = showsRoomFeedback ? s.roomFeedbackSeq : 0;
    auto const purchaseSeq = showsPurchaseResult ? s.purchaseResultSeq : 0;
    std::string feedback;
    Color feedbackColor = Amber;
    if (ClientClock::now() < statusUntil && std::max(roomSeq, purchaseSeq) <= statusFeedbackSeq) {
        feedback = status;
    } else if (roomSeq > purchaseSeq) {
        bool const ok = boolean(s.roomFeedback, "ok");
        feedback = str(s.roomFeedback, "message");
        // Successful gun actions can acknowledge with an empty message.
        if (feedback.empty() && gunsmithScreen) feedback = ok ? "操作成功" : "操作失败";
        feedbackColor = ok ? Green : Red;
    } else if (purchaseSeq != 0) {
        feedback = str(s.purchaseResult, "message", str(s.purchaseResult, "result"));
    }
    auto const hint = deployLocked && waitingScreen ? "DEPLOY  ·  选择出战方案后立即复活  ·  TAB 战绩板"
                      : inMatch || deployLocked ? "BEDROCK OPS / BATTLE  ·  TAB 战绩板"
                      : showTeamPicker(s) && waitingScreen ? "先选阵营，再确认  ·  ESC 关闭"
                                                          : "BEDROCK OPS / COMPANION  ·  H 玩家中心    G 枪匠台    ESC 关闭";
    r.text({p.x + 8, p.y + p.h - 13, p.w - 16, 13}, feedback.empty() ? hint : feedback,
           feedback.empty() ? Muted : feedbackColor, .80f);
    if (dialog != Dialog::None) {
        r.flushText();
        drawDialog(r, s);
    }
}

ClientUiHost::ClientUiHost(ClientNetSession& session, FpsHudRenderer& hud)
    : m(std::make_unique<Impl>(session, hud)) {}
ClientUiHost::~ClientUiHost() = default;
bool ClientUiHost::enable(std::filesystem::path const& modDir) {
    std::lock_guard lock(m->mutex);
    if (m->enabled) return true;
    m->icons.load(modDir);
    auto& bus = ll::event::EventBus::getInstance();
    m->renderListener = bus.emplaceListener<ll::event::render::AfterUIRenderEvent>([this](auto& e) { m->render(e); });
    m->mouseListener = bus.emplaceListener<ll::event::input::MouseInputEvent>(
        [this](auto& e) { m->mouse(e); }, ll::event::EventPriority::High
    );
    m->keyListener = bus.emplaceListener<ll::event::input::KeyInputEvent>(
        [this](auto& e) { m->key(e); }, ll::event::EventPriority::High
    );
    m->textHook = std::make_unique<ll::memory::HookRegistrar<ClientTextCharHook>>();
    m->grabMouseHook = std::make_unique<ll::memory::HookRegistrar<ClientGrabMouseHook>>();
    textHost.store(this);
    m->enabled = true;
    return true;
}
void ClientUiHost::disable() {
    {
        std::lock_guard lock(m->mutex);
        if (!std::exchange(m->enabled, false)) return;
        textHost.store(nullptr);
        blockMouseGrab.store(false, std::memory_order_release);
        m->resetState();
        m->icons.clear();
        m->suppressedKeys.fill(false);
        m->forwardedKeys.fill(false);
    }
    m->grabMouseHook.reset();
    m->textHook.reset();
    auto& bus = ll::event::EventBus::getInstance();
    for (auto* listener : {&m->renderListener, &m->mouseListener, &m->keyListener})
        if (*listener) {
            bus.removeListener(*listener);
            listener->reset();
        }
}
void ClientUiHost::reset() {
    std::lock_guard lock(m->mutex);
    m->resetState();
}
bool ClientUiHost::handleText(void const* scene, std::string const& utf8) {
    return m->textInput(scene, utf8);
}
} // namespace gamemod_tacz::client
