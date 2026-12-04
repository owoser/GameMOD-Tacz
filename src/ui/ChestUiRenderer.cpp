#include "ui/ChestUiRenderer.h"

#include "core/Config.h"
#include "integration/HologramLibFacade.h"

#include "hologramlib/HologramLib.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>
#include <vector>

namespace gamemod_tacz {

namespace {

constexpr int kPageSlotsLarge   = 45;
constexpr int kPresetsPerPage   = 9;
constexpr int kMinOpenDelayTick = 7;

[[nodiscard]] int clampItemCount(int count) noexcept {
    return std::clamp(count, 1, 127);
}

[[nodiscard]] bool isUsableVanillaIcon(std::string_view iconId) noexcept {
    return iconId.starts_with("minecraft:");
}

[[nodiscard]] std::string
resolveWeaponIcon(std::string const& iconItemId, std::string const& subCategory, ArmoryCategory category) {
    if (isUsableVanillaIcon(iconItemId)) {
        return iconItemId;
    }

    std::string const lower = detail::toAsciiLower(subCategory);
    auto hasSub             = [&](std::string_view needle) { return lower.find(needle) != std::string::npos; };
    auto hasUtf8            = [&](std::string_view needle) { return subCategory.find(needle) != std::string::npos; };

    if (hasSub("sniper") || hasSub("dmr") || hasUtf8("狙")) {
        return "minecraft:spyglass";
    }
    if (hasSub("shotgun") || hasSub("sg") || hasUtf8("霰")) {
        return "minecraft:trident";
    }
    if (hasSub("smg") || hasSub("pdw") || hasUtf8("冲锋")) {
        return "minecraft:bow";
    }
    if (hasSub("lmg") || hasSub("mg") || hasUtf8("机枪")) {
        return "minecraft:netherite_sword";
    }
    if (hasSub("pistol") || hasSub("revolver") || hasUtf8("手枪")) {
        return "minecraft:golden_sword";
    }
    if (hasSub("rifle") || hasSub("ar") || hasUtf8("步枪")) {
        return "minecraft:crossbow";
    }
    if (hasSub("grenade") || hasSub("frag") || hasSub("explosive") || hasUtf8("手雷") || hasUtf8("雷")) {
        return "minecraft:fire_charge";
    }
    if (hasSub("med") || hasSub("heal") || hasUtf8("医疗") || hasUtf8("药")) {
        return "minecraft:golden_apple";
    }
    if (hasSub("smoke") || hasSub("flash") || hasUtf8("烟") || hasUtf8("闪")) {
        return "minecraft:snowball";
    }

    switch (category) {
    case ArmoryCategory::Primary:
        return "minecraft:crossbow";
    case ArmoryCategory::Secondary:
        return "minecraft:iron_sword";
    case ArmoryCategory::Melee:
        return "minecraft:diamond_sword";
    case ArmoryCategory::Tactical:
        return "minecraft:fire_charge";
    case ArmoryCategory::Attachment:
        return "minecraft:glass_pane";
    }
    return "minecraft:iron_horse_armor";
}

[[nodiscard]] std::string resolveAttachmentSlotIcon(AttachmentSlot slot, bool installed) {
    if (!installed) {
        return "minecraft:light_gray_stained_glass_pane";
    }
    switch (slot) {
    case AttachmentSlot::Scope:
        return "minecraft:spyglass";
    case AttachmentSlot::Muzzle:
        return "minecraft:lightning_rod";
    case AttachmentSlot::Stock:
        return "minecraft:stick";
    case AttachmentSlot::Grip:
        return "minecraft:lever";
    case AttachmentSlot::ExtendedMag:
        return "minecraft:iron_ingot";
    case AttachmentSlot::Laser:
        return "minecraft:redstone_torch";
    case AttachmentSlot::Count:
        return "minecraft:glass_pane";
    }
    return "minecraft:glass_pane";
}

[[nodiscard]] hologramlib::ContainerMenuItem makeItem(
    std::string              type,
    std::string              name,
    std::vector<std::string> lore   = {},
    int                      count  = 1,
    int                      damage = 0
) {
    hologramlib::ContainerMenuItem item;
    item.type   = std::move(type);
    item.count  = clampItemCount(count);
    item.damage = damage;
    item.name   = std::move(name);
    item.lore   = std::move(lore);
    return item;
}

[[nodiscard]] hologramlib::ContainerMenuItem makeFiller(std::string type = "minecraft:gray_stained_glass_pane") {
    return makeItem(std::move(type), "§r", {}, 1, 0);
}

[[nodiscard]] std::string coloredTeamLabel(TeamId team) {
    switch (team) {
    case TeamId::Red:
        return "§c红队";
    case TeamId::Blue:
        return "§9蓝队";
    case TeamId::Spectator:
        return "§7观战";
    case TeamId::None:
    default:
        return "§7未分配";
    }
}

[[nodiscard]] int teamBannerDamage(TeamId team) noexcept {
    switch (team) {
    case TeamId::Red:
        return 1;
    case TeamId::Blue:
        return 4;
    case TeamId::Spectator:
    case TeamId::None:
    default:
        return 15;
    }
}

[[nodiscard]] Player* resolveOnlinePlayer(std::string const& playerName, std::string const& playerUuid) {
    auto level = ll::service::getLevel();
    if (!level) {
        return nullptr;
    }
    if (!playerName.empty()) {
        if (Player* p = level->getPlayer(playerName); p != nullptr) {
            return p;
        }
    }
    if (!playerUuid.empty()) {
        if (auto parsed = mce::UUID::tryFromString(playerUuid); parsed.has_value()) {
            return level->getPlayer(*parsed);
        }
    }
    return nullptr;
}

[[nodiscard]] std::vector<CustomSlotSummaryVm> normalizeFiveCustomSlots(std::vector<CustomSlotSummaryVm> const& src) {
    std::vector<CustomSlotSummaryVm> result;
    result.reserve(5);
    for (int slotIdx = 1; slotIdx <= 5; ++slotIdx) {
        bool found = false;
        for (auto const& entry : src) {
            if (entry.slotIndex == slotIdx) {
                CustomSlotSummaryVm copy = entry;
                if (copy.name.empty()) {
                    copy.name = "自定义方案 " + std::to_string(slotIdx);
                }
                result.push_back(std::move(copy));
                found = true;
                break;
            }
        }
        if (!found) {
            CustomSlotSummaryVm emptySlot;
            emptySlot.slotIndex  = slotIdx;
            emptySlot.name       = "方案 " + std::to_string(slotIdx);
            emptySlot.configured = false;
            result.push_back(std::move(emptySlot));
        }
    }
    return result;
}

} // namespace

ChestUiRenderer::~ChestUiRenderer() {
    shutdown();
}

void ChestUiRenderer::initialize() {
    (void)ensureClickListenerRegistered();
}

void ChestUiRenderer::shutdown() {
    std::uint64_t              token = 0;
    std::vector<std::int64_t>  menuIds;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        token               = mClickListenerToken;
        mClickListenerToken = 0;
        menuIds.reserve(mSessions.size());
        for (auto const& [name, session] : mSessions) {
            if (session.menuId >= 0) {
                menuIds.push_back(session.menuId);
            }
        }
        mSessions.clear();
        mSettingsOrigins.clear();
    }

    auto& facade = HologramLibFacade::getInstance();
    if (token != 0) {
        (void)facade.removeTrackedClickListener(token);
    }
    for (std::int64_t const id : menuIds) {
        (void)facade.closeTrackedMenu(id);
    }
}

bool ChestUiRenderer::isAvailable() const noexcept {
    return HologramLibFacade::getInstance().containerMenus() != nullptr;
}

void ChestUiRenderer::setCallbackProvider(CallbackProvider provider) {
    std::lock_guard<std::mutex> lock(mMutex);
    mCallbackProvider = std::move(provider);
}

void ChestUiRenderer::setCallbacks(std::shared_ptr<UiActionCallbacks const> callbacks) {
    std::lock_guard<std::mutex> lock(mMutex);
    mDirectCallbacks = std::move(callbacks);
}

void ChestUiRenderer::setFallbackRenderer(IUiRenderer* fallback) noexcept {
    std::lock_guard<std::mutex> lock(mMutex);
    mFallbackRenderer = fallback;
}

void ChestUiRenderer::setRenameHandler(RenameHandler handler) {
    std::lock_guard<std::mutex> lock(mMutex);
    mRenameHandler = std::move(handler);
}

std::shared_ptr<UiActionCallbacks const> ChestUiRenderer::getCallbacks() const {
    CallbackProvider                         provider;
    std::shared_ptr<UiActionCallbacks const> direct;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        provider = mCallbackProvider;
        direct   = mDirectCallbacks;
    }
    if (provider) {
        return provider();
    }
    return direct;
}

bool ChestUiRenderer::ensureClickListenerRegistered() {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mClickListenerToken != 0) {
            return true;
        }
    }

    auto* menuApi = HologramLibFacade::getInstance().containerMenus();
    if (menuApi == nullptr) {
        return false;
    }

    std::uint64_t token = 0;
    try {
        token = menuApi->addClickListener([this](hologramlib::ContainerClickEvent const& ev) {
            handleClickEvent(ev);
        });
    } catch (...) {
        return false;
    }
    if (token == 0) {
        return false;
    }

    bool duplicate = false;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mClickListenerToken == 0) {
            mClickListenerToken = token;
        } else {
            duplicate = true;
        }
    }
    if (duplicate) {
        try {
            (void)menuApi->removeClickListener(token);
        } catch (...) {
        }
        return true;
    }

    HologramLibFacade::getInstance().trackClickListener(token);
    return true;
}

bool ChestUiRenderer::openOrUpdateMenu(
    Player&                             player,
    ScreenKind                          screen,
    hologramlib::ContainerMenuSpec      spec,
    std::unordered_map<int, SlotAction> slotActions
) {
    if (!ensureClickListenerRegistered()) {
        return false;
    }

    auto* menuApi = HologramLibFacade::getInstance().containerMenus();
    if (menuApi == nullptr) {
        return false;
    }

    spec.rows           = (spec.rows == 6) ? 6 : 3;
    spec.openDelayTicks = std::max(kMinOpenDelayTick, ConfigManager::getInstance().get().ui.chestOpenDelayTicks);
    spec.interactive    = false;
    spec.useMinecart    = false;

    size_t const expectedSlots = static_cast<size_t>(spec.rows) * 9u;
    spec.items.resize(expectedSlots);
    for (auto& item : spec.items) {
        if (!item.type.empty()) {
            item.count = clampItemCount(item.count);
        }
    }

    std::string const playerName = player.getRealName();
    std::string const playerUuid = player.getUuid().asString();

    int64_t existingMenuId = -1;
    int     existingRows   = 0;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (auto const it = mSessions.find(playerName); it != mSessions.end()) {
            existingMenuId = it->second.menuId;
            existingRows   = it->second.rows;
        }
    }

    if (existingMenuId >= 0) {
        bool stillOpen = false;
        try {
            stillOpen = menuApi->isOpen(existingMenuId);
        } catch (...) {
            stillOpen = false;
        }

        if (stillOpen && existingRows == spec.rows) {
            bool updated = false;
            try {
                updated = menuApi->update(existingMenuId, spec);
            } catch (...) {
                updated = false;
            }
            if (updated) {
                std::lock_guard<std::mutex> lock(mMutex);
                ActiveMenuSession&          session = mSessions[playerName];
                session.menuId                      = existingMenuId;
                session.revision                    = ++mNextRevision;
                session.rows                        = spec.rows;
                session.screen                      = screen;
                session.playerUuid                  = playerUuid;
                session.slotActions                 = std::move(slotActions);
                return true;
            }
        }

        // Different row count or stale/non-updatable menu: close old menu cleanly before opening new one.
        (void)HologramLibFacade::getInstance().closeTrackedMenu(existingMenuId);
        {
            std::lock_guard<std::mutex> lock(mMutex);
            if (auto const it = mSessions.find(playerName);
                it != mSessions.end() && it->second.menuId == existingMenuId) {
                mSessions.erase(it);
            }
        }
    }

    int64_t newMenuId = -1;
    try {
        newMenuId = menuApi->open(playerName, spec);
    } catch (...) {
        newMenuId = -1;
    }

    if (newMenuId < 0) {
        return false;
    }

    HologramLibFacade::getInstance().trackMenu(newMenuId, playerName);
    {
        std::lock_guard<std::mutex> lock(mMutex);
        ActiveMenuSession           session;
        session.menuId        = newMenuId;
        session.revision      = ++mNextRevision;
        session.rows          = spec.rows;
        session.screen        = screen;
        session.playerUuid    = playerUuid;
        session.slotActions   = std::move(slotActions);
        mSessions[playerName] = std::move(session);
    }
    return true;
}

void ChestUiRenderer::handleClickEvent(hologramlib::ContainerClickEvent const& ev) {
    if (ev.playerName.empty()) {
        return;
    }

    if (ev.closed) {
        bool shouldUntrack = false;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            auto const                  it = mSessions.find(ev.playerName);
            if (it != mSessions.end() && it->second.menuId == ev.menuId) {
                mSessions.erase(it);
                shouldUntrack = true;
            }
        }
        if (shouldUntrack) {
            HologramLibFacade::getInstance().untrackMenu(ev.menuId);
        }
        return;
    }

    if (ev.slot < 0) {
        return;
    }

    SlotAction  action;
    std::string playerUuid;
    uint64_t    expectedRevision = 0;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        auto const                  it = mSessions.find(ev.playerName);
        if (it == mSessions.end() || it->second.menuId != ev.menuId) {
            return;
        }
        auto const actIt = it->second.slotActions.find(ev.slot);
        if (actIt == it->second.slotActions.end() || !actIt->second) {
            return;
        }
        action           = actIt->second;
        playerUuid       = it->second.playerUuid;
        expectedRevision = it->second.revision;
    }

    std::string const playerName     = ev.playerName;
    int64_t const     expectedMenuId = ev.menuId;

    ll::thread::ServerThreadExecutor::getDefault().execute(
        [this, playerName, playerUuid, expectedMenuId, expectedRevision, action = std::move(action)]() {
            {
                std::lock_guard<std::mutex> lock(mMutex);
                auto const                  it = mSessions.find(playerName);
                if (it == mSessions.end() || it->second.menuId != expectedMenuId
                    || it->second.revision != expectedRevision) {
                    return;
                }
            }

            Player* player = resolveOnlinePlayer(playerName, playerUuid);
            if (player == nullptr) {
                return;
            }
            try {
                action(*player);
            } catch (...) {
            }
        }
    );
}

void ChestUiRenderer::closeForPlayer(Player& player) {
    closeForPlayerName(player.getRealName());
}

void ChestUiRenderer::closeForPlayerName(std::string const& playerName) {
    if (playerName.empty()) {
        return;
    }

    int64_t menuId = -1;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (auto const it = mSessions.find(playerName); it != mSessions.end()) {
            menuId = it->second.menuId;
            mSessions.erase(it);
        }
    }

    if (menuId >= 0) {
        (void)HologramLibFacade::getInstance().closeTrackedMenu(menuId);
    }
}

bool ChestUiRenderer::hasActiveMenu(Player const& player) const {
    return hasActiveMenuByName(player.getRealName());
}

bool ChestUiRenderer::hasActiveMenuByName(std::string const& playerName) const {
    if (playerName.empty()) {
        return false;
    }

    int64_t menuId = -1;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        auto const                  it = mSessions.find(playerName);
        if (it == mSessions.end()) {
            return false;
        }
        menuId = it->second.menuId;
    }

    if (menuId < 0) {
        return false;
    }
    auto* menuApi = HologramLibFacade::getInstance().containerMenus();
    if (menuApi == nullptr) {
        return false;
    }
    try {
        return menuApi->isOpen(menuId);
    } catch (...) {
        return false;
    }
}

bool ChestUiRenderer::openPreviewChest(Player& player, BlockLocation const& loc, std::string const& title) {
    if (!ConfigManager::getInstance().get().hologramLib.enableContainerPreview) {
        player.sendMessage("§e[提示] 容器实物预览功能当前已在配置中禁用。");
        return false;
    }

    if (HologramLibFacade::getInstance().containerPreview() == nullptr) {
        player.sendMessage("§e[提示] HologramLib 容器实物预览接口不可用。");
        return false;
    }

    std::string const playerName = player.getRealName();
    std::string const playerUuid = player.getUuid().asString();
    std::string const finalTitle = title.empty() ? "装备实物预览 (只读)" : title;

    closeForPlayerName(playerName);

    // Wait ~2 ticks (100ms) so the client finishes closing IContainerMenu before receiving IContainerPreview.
    (void)ll::thread::ServerThreadExecutor::getDefault().executeAfter(
        [playerName, playerUuid, loc, finalTitle]() {
            Player* p = resolveOnlinePlayer(playerName, playerUuid);
            if (p == nullptr) {
                return;
            }
            auto* previewApi = HologramLibFacade::getInstance().containerPreview();
            if (previewApi == nullptr) {
                return;
            }
            int64_t previewId = -1;
            try {
                previewId = previewApi->preview(p->getRealName(), loc.dimension, loc.x, loc.y, loc.z, finalTitle);
            } catch (...) {
                previewId = -1;
            }
            if (previewId < 0) {
                p->sendMessage("§c[提示] 无法打开实物预览箱（目标容器未加载或坐标无效）。");
            }
        },
        std::chrono::milliseconds(100)
    );
    return true;
}

void ChestUiRenderer::openRenameFormDelayed(Player& player, int slotIndex, std::string const& currentName) {
    RenameHandler handler;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        handler = mRenameHandler;
    }
    if (!handler) {
        player.sendMessage("§c[提示] 重命名表单处理器尚未初始化。");
        return;
    }

    std::string const playerName = player.getRealName();
    std::string const playerUuid = player.getUuid().asString();
    closeForPlayerName(playerName);

    (void)ll::thread::ServerThreadExecutor::getDefault().executeAfter(
        [playerName, playerUuid, slotIndex, currentName, handler = std::move(handler)]() {
            Player* p = resolveOnlinePlayer(playerName, playerUuid);
            if (p == nullptr) {
                return;
            }
            try {
                handler(*p, slotIndex, currentName);
            } catch (...) {
            }
        },
        std::chrono::milliseconds(100)
    );
}

hologramlib::ContainerMenuItem ChestUiRenderer::makeReadyToggleItem(
    bool      ready,
    RoomState state,
    int       readyCount,
    int       totalCount,
    int       timerSec
) {
    std::vector<std::string> lore;
    lore.push_back("§7房间状态: §e" + std::string(toDisplayName(state)));
    lore.push_back("§7准备进度: §a" + std::to_string(readyCount) + " §7/ §f" + std::to_string(totalCount));
    if (timerSec > 0) {
        lore.push_back("§7倒计时: §6" + std::to_string(timerSec) + " 秒");
    }
    lore.push_back(ready ? "§e▶ 点击取消准备" : "§a▶ 点击立即准备");

    return makeItem(
        ready ? "minecraft:emerald_block" : "minecraft:gray_dye",
        ready ? "§a§l已准备 §7(点击取消)" : "§7§l未准备 §a(点击准备)",
        std::move(lore),
        1,
        0
    );
}

bool ChestUiRenderer::updateWaitingHubReadySlot(Player& player, bool ready, int readyCount, int totalCount) {
    std::string const playerName = player.getRealName();
    int64_t           menuId     = -1;
    RoomState         state      = RoomState::Waiting;
    int               timerSec   = 0;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        auto const                  it = mSessions.find(playerName);
        if (it == mSessions.end() || it->second.screen != ScreenKind::WaitingHub || it->second.menuId < 0) {
            return false;
        }
        menuId   = it->second.menuId;
        state    = it->second.waitingState;
        timerSec = it->second.waitingTimerSec;
    }

    auto* menuApi = HologramLibFacade::getInstance().containerMenus();
    if (menuApi == nullptr) {
        return false;
    }

    auto const item = makeReadyToggleItem(ready, state, readyCount, totalCount, timerSec);
    try {
        return menuApi->setItem(menuId, 14, item);
    } catch (...) {
        return false;
    }
}

bool ChestUiRenderer::updateSlotItem(Player& player, int slot, hologramlib::ContainerMenuItem const& item) {
    std::string const playerName = player.getRealName();
    int64_t           menuId     = -1;
    int               rows       = 0;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        auto const                  it = mSessions.find(playerName);
        if (it == mSessions.end() || it->second.menuId < 0) {
            return false;
        }
        menuId = it->second.menuId;
        rows   = it->second.rows;
    }

    if (slot < 0 || slot >= rows * 9) {
        return false;
    }
    auto* menuApi = HologramLibFacade::getInstance().containerMenus();
    if (menuApi == nullptr) {
        return false;
    }

    hologramlib::ContainerMenuItem safeItem = item;
    if (!safeItem.type.empty()) {
        safeItem.count = clampItemCount(safeItem.count);
    }
    try {
        return menuApi->setItem(menuId, slot, safeItem);
    } catch (...) {
        return false;
    }
}

void ChestUiRenderer::onPlayerDisconnect(std::string const& playerName) {
    closeForPlayerName(playerName);
    std::lock_guard<std::mutex> lock(mMutex);
    mSettingsOrigins.erase(playerName);
}

// ---------------------------------------------------------------------------
// Screen 1: Room Browser (54 slots / 6 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showRoomBrowser(Player& player, RoomBrowserVm const& vm) {
    int const totalRooms = static_cast<int>(vm.rooms.size());
    int const totalPages = std::max(1, (totalRooms + kPageSlotsLarge - 1) / kPageSlotsLarge);
    int const safePage   = std::clamp(vm.page, 0, totalPages - 1);

    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 6;
    spec.title = "§l§3房间大厅 §8(" + std::to_string(safePage + 1) + "/" + std::to_string(totalPages) + ")";
    spec.items.resize(54);

    std::unordered_map<int, SlotAction> actions;

    if (vm.rooms.empty()) {
        spec.items[22] = makeItem(
            "minecraft:paper",
            "§7当前暂无可用房间",
            {"§8请联系管理员创建并启用游戏房间"},
            1
        );
    } else {
        int const startIdx = safePage * kPageSlotsLarge;
        int const endIdx   = std::min(totalRooms, startIdx + kPageSlotsLarge);
        for (int idx = startIdx; idx < endIdx; ++idx) {
            int const                 slot = idx - startIdx;
            RoomBrowserEntryVm const& r    = vm.rooms[static_cast<size_t>(idx)];

            std::string woolType = "minecraft:red_wool";
            if (r.canJoin) {
                woolType = (r.state == RoomState::InGame) ? "minecraft:yellow_wool" : "minecraft:lime_wool";
            }

            std::string const label = r.displayName.empty() ? r.roomId : r.displayName;
            std::string const tag   = r.statusTag.empty() ? std::string(toDisplayName(r.state)) : r.statusTag;

            std::vector<std::string> lore;
            lore.push_back("§7房间 ID: §f" + r.roomId);
            lore.push_back(
                "§7模式: §b" + std::string(toModeDisplayName(r.mode)) + " §8(" + std::string(toModeShortName(r.mode))
                + ")"
            );
            lore.push_back("§7状态: §e" + tag);
            lore.push_back(
                "§7人数: §f" + std::to_string(r.currentPlayers) + " §7/ §f" + std::to_string(r.maxPlayers)
            );
            lore.push_back(r.canJoin ? "§a▶ 点击加入房间" : "§c✖ 当前不可加入");

            spec.items[static_cast<size_t>(slot)] = makeItem(
                woolType,
                (r.canJoin ? "§a§l" : "§c§l") + label,
                std::move(lore),
                std::max(1, r.currentPlayers)
            );

            std::string roomId  = r.roomId;
            bool const  canJoin = r.canJoin;
            std::string status  = tag;
            actions[slot]       = [this, roomId = std::move(roomId), canJoin, status = std::move(status)](Player& p) {
                if (!canJoin) {
                    p.sendMessage("§c该房间当前不可加入（" + status + "）。");
                    return;
                }
                if (auto cbs = getCallbacks(); cbs && cbs->onJoinRoom) {
                    cbs->onJoinRoom(p, roomId);
                }
            };
        }
    }

    // Bottom navigation bar (45..53)
    for (int s = 45; s < 54; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller();
    }

    if (safePage > 0) {
        spec.items[45] = makeItem("minecraft:arrow", "§e◀ 上一页", {"§7切换到第 " + std::to_string(safePage) + " 页"});
        actions[45]    = [this, prevPage = safePage - 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenRoomBrowser) {
                cbs->onOpenRoomBrowser(p, prevPage);
            }
        };
    }

    spec.items[49] = makeItem(
        "minecraft:compass",
        "§e刷新房间列表",
        {"§7当前共 §f" + std::to_string(totalRooms) + " §7个房间", "§e▶ 点击刷新"}
    );
    actions[49] = [this, safePage](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenRoomBrowser) {
            cbs->onOpenRoomBrowser(p, safePage);
        }
    };

    spec.items[52] = makeItem(
        "minecraft:name_tag",
        "§b界面风格设置",
        {
            "§7当前偏好: §f" + std::string(toDisplayName(vm.uiPref)),
            "§7当前生效: §a" + std::string(toDisplayName(vm.effectiveMode)),
            "§e▶ 点击切换箱子 / 表单风格",
        }
    );
    actions[52] = [this](Player& p) {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mSettingsOrigins[p.getRealName()] = SettingsOrigin::RoomBrowser;
        }
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenSettings) {
            cbs->onOpenSettings(p);
        }
    };

    if (safePage + 1 < totalPages) {
        spec.items[53] =
            makeItem("minecraft:arrow", "§e下一页 ▶", {"§7切换到第 " + std::to_string(safePage + 2) + " 页"});
        actions[53] = [this, nextPage = safePage + 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenRoomBrowser) {
                cbs->onOpenRoomBrowser(p, nextPage);
            }
        };
    }

    if (!openOrUpdateMenu(player, ScreenKind::RoomBrowser, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showRoomBrowser(player, vm);
        }
    }
}

// ---------------------------------------------------------------------------
// Screen 2: Waiting Hub (27 slots / 3 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showWaitingHub(Player& player, WaitingHubVm const& vm) {
    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 3;
    spec.title = "§l§6等待区 · " + (vm.roomDisplayName.empty() ? vm.roomId : vm.roomDisplayName);
    spec.items.resize(27);

    for (int s = 0; s < 27; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller("minecraft:black_stained_glass_pane");
    }

    std::unordered_map<int, SlotAction> actions;

    // Slot 10: Team banner
    spec.items[10] = makeItem(
        "minecraft:banner",
        "§l§e选择队伍",
        {
            "§7当前阵营: " + coloredTeamLabel(vm.team),
            "§c红队: §f" + std::to_string(vm.redCount) + "/" + std::to_string(vm.maxPerTeam) + "  §8|  §9蓝队: §f"
                + std::to_string(vm.blueCount) + "/" + std::to_string(vm.maxPerTeam),
            "§e▶ 点击选择或切换队伍",
        },
        1,
        teamBannerDamage(vm.team)
    );
    actions[10] = [this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenTeamSelect) {
            cbs->onOpenTeamSelect(p);
        }
    };

    // Slot 12: Loadout workbench
    spec.items[12] = makeItem(
        "minecraft:anvil",
        "§l§b武器配装中心",
        {
            "§7当前出战装备: §f" + (vm.activeLoadoutName.empty() ? "默认套装" : vm.activeLoadoutName),
            "§7支持预设套装、自定义方案与白名单配件",
            "§e▶ 点击配置出战装备",
        }
    );
    actions[12] = [this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenLoadoutCenter) {
            cbs->onOpenLoadoutCenter(p, false);
        }
    };

    // Slot 14: Ready toggle
    spec.items[14] = makeReadyToggleItem(vm.ready, vm.state, vm.readyCount, vm.totalCount, vm.timerSec);
    actions[14]    = [this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onToggleReady) {
            cbs->onToggleReady(p);
        }
    };

    // Slot 16: Quit room
    spec.items[16] = makeItem(
        "minecraft:iron_door",
        "§c§l退出当前房间",
        {"§7退出房间并返回大厅", "§c▶ 点击退出"}
    );
    actions[16] = [this](Player& p) {
        closeForPlayer(p);
        if (auto cbs = getCallbacks(); cbs && cbs->onQuitRoom) {
            cbs->onQuitRoom(p);
        }
    };

    // Slot 22: UI style nametag
    spec.items[22] = makeItem(
        "minecraft:name_tag",
        "§b界面风格设置",
        {
            "§7当前偏好: §f" + std::string(toDisplayName(vm.uiPref)),
            "§7当前生效: §a" + std::string(toDisplayName(vm.effectiveMode)),
            "§e▶ 点击切换箱子 / 表单模式",
        }
    );
    actions[22] = [this](Player& p) {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mSettingsOrigins[p.getRealName()] = SettingsOrigin::WaitingHub;
        }
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenSettings) {
            cbs->onOpenSettings(p);
        }
    };

    // Slot 26: Preview eye of ender (if preview chest is configured)
    if (vm.hasPreviewChest && vm.previewChestLoc.has_value()) {
        std::string const previewTitle = vm.previewTitle.empty() ? "当前装备实物预览 (只读)" : vm.previewTitle;
        BlockLocation const loc        = *vm.previewChestLoc;
        spec.items[26]                 = makeItem(
            "minecraft:ender_eye",
            "§d§l实物预览当前装备",
            {
                "§7以只读模式查看真实 TaCZ 枪械模型与配件",
                "§7物品仅供预览，无法取走",
                "§d▶ 点击打开实物预览箱",
            }
        );
        actions[26] = [this, loc, previewTitle](Player& p) { (void)openPreviewChest(p, loc, previewTitle); };
    }

    if (!openOrUpdateMenu(player, ScreenKind::WaitingHub, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showWaitingHub(player, vm);
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (auto const it = mSessions.find(player.getRealName());
            it != mSessions.end() && it->second.screen == ScreenKind::WaitingHub) {
            it->second.waitingState    = vm.state;
            it->second.waitingTimerSec = vm.timerSec;
        }
    }
}

// ---------------------------------------------------------------------------
// Screen 3: Team Select (27 slots / 3 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showTeamSelect(Player& player, TeamSelectVm const& vm) {
    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 3;
    spec.title = "§l§e选择队伍 · " + (vm.roomDisplayName.empty() ? vm.roomId : vm.roomDisplayName);
    spec.items.resize(27);

    for (int s = 0; s < 27; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller("minecraft:black_stained_glass_pane");
    }

    std::unordered_map<int, SlotAction> actions;

    // Slot 11: Red Wool
    {
        std::vector<std::string> lore;
        lore.push_back("§7当前人数: §c" + std::to_string(vm.redCount) + " §7/ §f" + std::to_string(vm.maxPerTeam));
        if (vm.enforceBalance) {
            lore.push_back("§8已启用红蓝人数平衡限制");
        }
        lore.push_back(vm.currentTeam == TeamId::Red ? "§a✔ 你当前已在红队" : "§c▶ 点击加入红队");

        spec.items[11] = makeItem(
            "minecraft:red_wool",
            vm.currentTeam == TeamId::Red ? "§c§l加入红队 §a[当前]" : "§c§l加入红队",
            std::move(lore),
            std::max(1, vm.redCount)
        );
        actions[11] = [this](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onSelectTeam) {
                cbs->onSelectTeam(p, TeamId::Red);
            }
        };
    }

    // Slot 15: Blue Wool
    {
        std::vector<std::string> lore;
        lore.push_back("§7当前人数: §9" + std::to_string(vm.blueCount) + " §7/ §f" + std::to_string(vm.maxPerTeam));
        if (vm.enforceBalance) {
            lore.push_back("§8已启用红蓝人数平衡限制");
        }
        lore.push_back(vm.currentTeam == TeamId::Blue ? "§a✔ 你当前已在蓝队" : "§9▶ 点击加入蓝队");

        spec.items[15] = makeItem(
            "minecraft:blue_wool",
            vm.currentTeam == TeamId::Blue ? "§9§l加入蓝队 §a[当前]" : "§9§l加入蓝队",
            std::move(lore),
            std::max(1, vm.blueCount)
        );
        actions[15] = [this](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onSelectTeam) {
                cbs->onSelectTeam(p, TeamId::Blue);
            }
        };
    }

    // Slot 22: Back arrow
    spec.items[22] = makeItem("minecraft:arrow", "§7返回等待区菜单", {"§7回到房间等待主界面"});
    actions[22]    = [this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenWaitingHub) {
            cbs->onOpenWaitingHub(p);
        }
    };

    if (!openOrUpdateMenu(player, ScreenKind::TeamSelect, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showTeamSelect(player, vm);
        }
    }
}

// ---------------------------------------------------------------------------
// Screen 4: Loadout Center (54 slots / 6 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showLoadoutCenter(Player& player, LoadoutCenterVm const& vm) {
    showLoadoutCenterPage(player, vm, 0);
}

void ChestUiRenderer::showLoadoutCenterPage(Player& player, LoadoutCenterVm const& vm, int presetPage) {
    int const totalPresets     = static_cast<int>(vm.presets.size());
    int const totalPresetPages = std::max(1, (totalPresets + kPresetsPerPage - 1) / kPresetsPerPage);
    int const safePage         = std::clamp(presetPage, 0, totalPresetPages - 1);

    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 6;
    spec.title = vm.isRespawnSwitch ? "§l§6复活快速切换装备" : "§l§b武器配装中心";
    if (totalPresetPages > 1) {
        spec.title += " §8(" + std::to_string(safePage + 1) + "/" + std::to_string(totalPresetPages) + ")";
    }
    spec.items.resize(54);

    std::unordered_map<int, SlotAction> actions;

    // Rows 0..2: Preset kits (Row 0 = kit equip, Row 1 = clone to custom, Row 2 = preview chest)
    if (vm.presets.empty()) {
        spec.items[4] = makeItem(
            "minecraft:paper",
            "§7暂无管理员预设套装",
            {"§8你可以直接在下方创建并编辑自定义方案 1~5"}
        );
    } else {
        int const startIdx = safePage * kPresetsPerPage;
        int const endIdx   = std::min(totalPresets, startIdx + kPresetsPerPage);
        for (int idx = startIdx; idx < endIdx; ++idx) {
            int const          col = idx - startIdx;
            PresetKitVm const& kit = vm.presets[static_cast<size_t>(idx)];

            // Row 0: Select preset kit
            std::string const icon =
                isUsableVanillaIcon(kit.iconItemId) ? kit.iconItemId : "minecraft:iron_chestplate";
            std::vector<std::string> lore;
            if (!kit.description.empty()) {
                lore.push_back("§7" + kit.description);
            }
            if (kit.isDefault) {
                lore.push_back("§e★ 房间默认套装");
            }
            if (kit.allowCustomizeBase) {
                lore.push_back("§b✓ 支持复制到自定义方案二次改造");
            }
            if (kit.previewChestLoc.has_value()) {
                lore.push_back("§d✓ 支持下方末影之眼实物预览");
            }
            lore.push_back(kit.selected ? "§a✔ 当前已选中出战" : "§a▶ 点击设为出战套装");

            std::string const titlePrefix = kit.selected ? "§a✔ " : "§e";
            spec.items[static_cast<size_t>(col)] =
                makeItem(icon, titlePrefix + "§l" + kit.displayName, std::move(lore), 1);

            std::string kitId           = kit.id;
            bool const  isRespawnSwitch = vm.isRespawnSwitch;
            actions[col]                = [this, kitId = std::move(kitId), isRespawnSwitch](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onSelectPresetKit) {
                    cbs->onSelectPresetKit(p, kitId, isRespawnSwitch);
                }
            };

            // Row 1: Clone preset to custom slot (when allowed & not respawn quick-switch)
            int const cloneSlot = 9 + col;
            if (kit.allowCustomizeBase && !vm.isRespawnSwitch) {
                spec.items[static_cast<size_t>(cloneSlot)] = makeItem(
                    "minecraft:book",
                    "§e复制改造 · " + kit.displayName,
                    {"§7克隆此预设套装到你的自定义方案 (1~5)", "§7随后可自由更换枪械与配件", "§e▶ 点击选择目标方案槽位"}
                );
                PresetKitVm     kitCopy = kit;
                LoadoutCenterVm vmCopy  = vm;
                actions[cloneSlot]      = [this, kitCopy = std::move(kitCopy), vmCopy = std::move(vmCopy), safePage](
                                         Player& p
                                     ) { showCloneTargetPicker(p, kitCopy, vmCopy, safePage); };
            }

            // Row 2: Read-only physical container preview (if configured)
            int const previewSlot = 18 + col;
            if (kit.previewChestLoc.has_value()) {
                BlockLocation const loc          = *kit.previewChestLoc;
                std::string const   previewTitle = kit.displayName + " (实物预览)";
                spec.items[static_cast<size_t>(previewSlot)] = makeItem(
                    "minecraft:ender_eye",
                    "§d实物预览 · " + kit.displayName,
                    {"§7打开只读模板箱查看真实 TaCZ 枪械与配件", "§d▶ 点击打开实物预览"}
                );
                actions[previewSlot] = [this, loc, previewTitle](Player& p) {
                    (void)openPreviewChest(p, loc, previewTitle);
                };
            }
        }
    }

    // Row 3 (27..35): Divider + preset pagination + active loadout indicator
    for (int s = 27; s < 36; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller();
    }
    spec.items[31] = makeItem(
        "minecraft:paper",
        "§f当前出战配置",
        {
            "§7当前引用: §b" + (vm.activeLoadoutRef.empty() ? "未选择" : vm.activeLoadoutRef),
            "§8上方为管理员预设套装，下方为个人自定义方案 1~5",
        }
    );

    if (safePage > 0) {
        spec.items[27] = makeItem("minecraft:arrow", "§e◀ 上一页预设");
        LoadoutCenterVm vmCopy = vm;
        actions[27]            = [this, vmCopy = std::move(vmCopy), prevPage = safePage - 1](Player& p) {
            showLoadoutCenterPage(p, vmCopy, prevPage);
        };
    }
    if (safePage + 1 < totalPresetPages) {
        spec.items[35] = makeItem("minecraft:arrow", "§e下一页预设 ▶");
        LoadoutCenterVm vmCopy = vm;
        actions[35]            = [this, vmCopy = std::move(vmCopy), nextPage = safePage + 1](Player& p) {
            showLoadoutCenterPage(p, vmCopy, nextPage);
        };
    }

    // Row 4 (36..44): Custom slots 1..5 at slots 38..42
    auto const customSlots = normalizeFiveCustomSlots(vm.customSlots);
    for (int i = 0; i < 5; ++i) {
        CustomSlotSummaryVm const& slotVm   = customSlots[static_cast<size_t>(i)];
        int const                  equipPos = 38 + i;
        int const                  editPos  = 47 + i;

        std::string icon = "minecraft:chest";
        if (slotVm.selected) {
            icon = "minecraft:diamond_chestplate";
        } else if (slotVm.configured) {
            icon = "minecraft:iron_chestplate";
        }

        std::vector<std::string> lore;
        if (slotVm.configured) {
            lore.push_back("§7主武器: §f" + (slotVm.primaryName.empty() ? "未装备" : slotVm.primaryName));
            lore.push_back("§7副武器: §f" + (slotVm.secondaryName.empty() ? "未装备" : slotVm.secondaryName));
            lore.push_back("§7已装配件: §e" + std::to_string(slotVm.attachmentCount) + " 件");
            lore.push_back(
                "§7来源: §7"
                + std::string(
                    slotVm.source == LoadoutSourceType::FromPresetClone ? "预设复制改造" : "裸枪自由配装"
                )
            );
            lore.push_back(slotVm.selected ? "§a✔ 当前已选中出战" : "§a▶ 点击设为出战装备");
        } else {
            lore.push_back("§8(尚未配置)");
            lore.push_back(vm.isRespawnSwitch ? "§7请在等待区配置此方案" : "§e▶ 点击前往工作台配装");
        }

        spec.items[static_cast<size_t>(equipPos)] = makeItem(
            icon,
            (slotVm.selected ? "§a✔ " : "") + std::string("§b方案 ") + std::to_string(slotVm.slotIndex) + " §f"
                + slotVm.name,
            std::move(lore),
            slotVm.slotIndex
        );

        int const  slotIndex       = slotVm.slotIndex;
        bool const configured      = slotVm.configured;
        bool const isRespawnSwitch = vm.isRespawnSwitch;
        actions[equipPos]          = [this, slotIndex, configured, isRespawnSwitch](Player& p) {
            if (configured) {
                if (auto cbs = getCallbacks(); cbs && cbs->onSelectCustomSlotForMatch) {
                    cbs->onSelectCustomSlotForMatch(p, slotIndex, isRespawnSwitch);
                }
            } else if (!isRespawnSwitch) {
                if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                    cbs->onOpenCustomEditor(p, slotIndex);
                }
            } else {
                p.sendMessage("§e该自定义方案尚未配置，请在等待区进行编辑。");
            }
        };

        // Row 5 (47..51): Edit button directly underneath each custom slot
        if (!vm.isRespawnSwitch) {
            spec.items[static_cast<size_t>(editPos)] = makeItem(
                "minecraft:crafting_table",
                "§6编辑方案 " + std::to_string(slotVm.slotIndex),
                {"§7进入工作台更换武器、配件或 3D 改枪", "§e▶ 点击编辑 §f" + slotVm.name},
                slotVm.slotIndex
            );
            actions[editPos] = [this, slotIndex](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                    cbs->onOpenCustomEditor(p, slotIndex);
                }
            };
        }
    }

    // Row 5 Slot 45: Back
    spec.items[45] = makeItem(
        "minecraft:arrow",
        vm.isRespawnSwitch ? "§7关闭快速切装" : "§7返回等待区菜单",
        {vm.isRespawnSwitch ? "§7关闭界面继续战斗" : "§7回到等待区主界面"}
    );
    bool const isRespawnSwitch = vm.isRespawnSwitch;
    actions[45]                = [this, isRespawnSwitch](Player& p) {
        if (isRespawnSwitch) {
            closeForPlayer(p);
            return;
        }
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenWaitingHub) {
            cbs->onOpenWaitingHub(p);
        }
    };

    if (!vm.isRespawnSwitch) {
        spec.items[53] = makeItem(
            "minecraft:name_tag",
            "§b界面风格设置",
            {"§7切换箱子菜单 / 原生表单模式"}
        );
        actions[53] = [this](Player& p) {
            {
                std::lock_guard<std::mutex> lock(mMutex);
                mSettingsOrigins[p.getRealName()] = SettingsOrigin::LoadoutCenter;
            }
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenSettings) {
                cbs->onOpenSettings(p);
            }
        };
    }

    if (!openOrUpdateMenu(player, ScreenKind::LoadoutCenter, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showLoadoutCenter(player, vm);
        }
    }
}

void ChestUiRenderer::showCloneTargetPicker(
    Player&                player,
    PresetKitVm const&     kit,
    LoadoutCenterVm const& originVm,
    int                    originPage
) {
    // Keep 6 rows so LoadoutCenter <-> CloneTargetPicker transitions via zero-flicker update()!
    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 6;
    spec.title = "§l§e选择克隆目标槽位 · " + kit.displayName;
    spec.items.resize(54);

    for (int s = 0; s < 54; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller("minecraft:black_stained_glass_pane");
    }

    std::unordered_map<int, SlotAction> actions;

    std::string const kitIcon = isUsableVanillaIcon(kit.iconItemId) ? kit.iconItemId : "minecraft:iron_chestplate";
    spec.items[13]            = makeItem(
        kitIcon,
        "§e源预设套装: §f" + kit.displayName,
        {
            "§7" + (kit.description.empty() ? "将此套装复制到下方任一自定义方案槽位" : kit.description),
            "§c注意: 选择已配置的槽位将覆盖原内容",
        }
    );

    auto const customSlots = normalizeFiveCustomSlots(originVm.customSlots);
    for (int i = 0; i < 5; ++i) {
        CustomSlotSummaryVm const& slotVm = customSlots[static_cast<size_t>(i)];
        int const                  pos    = 29 + i;

        std::vector<std::string> lore;
        if (slotVm.configured) {
            lore.push_back("§e⚠ 当前已有配置: §f" + slotVm.name);
            lore.push_back("§7主武器: §f" + (slotVm.primaryName.empty() ? "无" : slotVm.primaryName));
            lore.push_back("§c▶ 点击覆盖并进入编辑");
        } else {
            lore.push_back("§a空槽位 (可直接写入)");
            lore.push_back("§a▶ 点击复制到此方案并进入编辑");
        }

        spec.items[static_cast<size_t>(pos)] = makeItem(
            slotVm.configured ? "minecraft:writable_book" : "minecraft:book",
            "§b复制到方案 " + std::to_string(slotVm.slotIndex) + " §7(" + slotVm.name + ")",
            std::move(lore),
            slotVm.slotIndex
        );

        std::string kitId     = kit.id;
        int const   slotIndex = slotVm.slotIndex;
        actions[pos]          = [this, kitId = std::move(kitId), slotIndex](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onClonePresetToCustom) {
                cbs->onClonePresetToCustom(p, kitId, slotIndex);
            }
        };
    }

    spec.items[45] = makeItem("minecraft:arrow", "§7返回配装中心");
    actions[45]    = [this, originVm, originPage](Player& p) { showLoadoutCenterPage(p, originVm, originPage); };

    (void)openOrUpdateMenu(player, ScreenKind::CloneTargetPicker, std::move(spec), std::move(actions));
}

// ---------------------------------------------------------------------------
// Screen 5: Custom Loadout Editor (54 slots / 6 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showCustomEditor(Player& player, CustomEditorVm const& vm) {
    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 6;
    spec.title = "§l§6配装工作台 · 方案" + std::to_string(vm.slotIndex)
               + (vm.name.empty() ? "" : (" " + vm.name));
    spec.items.resize(54);

    std::unordered_map<int, SlotAction> actions;

    // Row 0 (0..8): Custom slot tabs 1..5 + clone-from-preset (slot 6) + new-from-bare-gun (slot 7)
    auto const allSlots = normalizeFiveCustomSlots(vm.allSlots);
    for (int i = 0; i < 5; ++i) {
        CustomSlotSummaryVm const& s      = allSlots[static_cast<size_t>(i)];
        bool const                 active = (s.slotIndex == vm.slotIndex);
        std::vector<std::string>   lore;
        lore.push_back(s.configured ? ("§7主武器: §f" + (s.primaryName.empty() ? "未选" : s.primaryName)) : "§8(空方案)");
        lore.push_back(active ? "§a✔ 正在编辑此方案" : "§e▶ 点击切换编辑此方案");

        spec.items[static_cast<size_t>(i)] = makeItem(
            active ? "minecraft:enchanted_book" : "minecraft:book",
            (active ? "§a§l方案 " : "§7方案 ") + std::to_string(s.slotIndex) + " §f" + s.name,
            std::move(lore),
            s.slotIndex
        );
        int const targetSlot = s.slotIndex;
        actions[i]           = [this, targetSlot](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
                cbs->onOpenCustomEditor(p, targetSlot);
            }
        };
    }

    spec.items[5] = makeFiller();
    spec.items[6] = makeItem(
        "minecraft:chest",
        "§e从管理员预设复制改造",
        {
            "§7前往配装中心选择预设套装克隆到此槽位",
            "§7当前来源: §f"
                + std::string(
                    vm.source == LoadoutSourceType::FromPresetClone ? ("预设克隆 (" + vm.baseKitId + ")")
                                                                    : "裸枪自由配装"
                ),
            "§e▶ 点击选择预设套装",
        }
    );
    actions[6] = [this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenLoadoutCenter) {
            cbs->onOpenLoadoutCenter(p, false);
        }
    };

    spec.items[7] = makeItem(
        "minecraft:smithing_table",
        "§a从裸枪新建配装",
        {"§7从军械库挑选主武器裸枪开始定制", "§a▶ 点击挑选主武器"}
    );
    actions[7] = [this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Primary, true, 0);
        }
    };
    spec.items[8] = makeFiller();

    // Row 1 (9..17): Primary weapon (slot 10) + 6 attachment slots (11..16)
    spec.items[9] = makeItem("minecraft:orange_stained_glass_pane", "§6▶ 主武器与配件");
    {
        bool const hasPrimary = !vm.primaryId.empty();
        std::vector<std::string> lore;
        lore.push_back("§7当前: §f" + (hasPrimary ? vm.primaryName : "未选择"));
        if (hasPrimary) {
            lore.push_back("§7军械 ID: §8" + vm.primaryId);
            lore.push_back(vm.primaryModifiable ? "§a✓ 支持自定义 6 槽配件与 3D 改枪" : "§c✖ 固定配置武器（不可改配件）");
        }
        lore.push_back("§e▶ 点击从军械库更换主武器");

        spec.items[10] = makeItem(
            hasPrimary ? resolveWeaponIcon(vm.primaryIcon, "", ArmoryCategory::Primary) : "minecraft:barrier",
            "§6§l主武器: " + (hasPrimary ? ("§f" + vm.primaryName) : "§8未选择"),
            std::move(lore)
        );
        actions[10] = [this, slotIndex = vm.slotIndex](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
                cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Primary, true, 0);
            }
        };
    }

    for (size_t idx = 0; idx < kAttachmentSlotCount; ++idx) {
        int const            slotPos   = 11 + static_cast<int>(idx);
        AttachmentSlot const attSlot   = static_cast<AttachmentSlot>(idx);
        std::string const&   attName   = vm.primaryAttNames[idx];
        bool const           installed = !attName.empty();

        if (vm.primaryId.empty()) {
            spec.items[static_cast<size_t>(slotPos)] = makeItem(
                "minecraft:gray_stained_glass_pane",
                "§8" + std::string(toDisplayName(attSlot)) + " §7(请先选主武器)"
            );
        } else if (!vm.primaryModifiable) {
            spec.items[static_cast<size_t>(slotPos)] = makeItem(
                "minecraft:barrier",
                "§c" + std::string(toDisplayName(attSlot)) + " §7(不可改装)",
                {"§7当前: §f" + (installed ? attName : "无")}
            );
        } else {
            spec.items[static_cast<size_t>(slotPos)] = makeItem(
                resolveAttachmentSlotIcon(attSlot, installed),
                "§e" + std::string(toDisplayName(attSlot)) + ": " + (installed ? ("§a" + attName) : "§7未安装"),
                {"§7主武器配件槽", "§e▶ 点击安装 / 更换 / 卸载"}
            );
            actions[slotPos] = [this, slotIndex = vm.slotIndex, attSlot](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onOpenAttachmentPicker) {
                    cbs->onOpenAttachmentPicker(p, slotIndex, true, attSlot, 0);
                }
            };
        }
    }
    spec.items[17] = makeFiller();

    // Row 2 (18..26): Secondary weapon (slot 19) + 6 attachment slots (20..25)
    spec.items[18] = makeItem("minecraft:light_blue_stained_glass_pane", "§b▶ 副武器与配件");
    {
        bool const hasSecondary = !vm.secondaryId.empty();
        std::vector<std::string> lore;
        lore.push_back("§7当前: §f" + (hasSecondary ? vm.secondaryName : "未选择"));
        if (hasSecondary) {
            lore.push_back("§7军械 ID: §8" + vm.secondaryId);
            lore.push_back(
                vm.secondaryModifiable ? "§a✓ 支持自定义 6 槽配件与 3D 改枪" : "§c✖ 固定配置武器（不可改配件）"
            );
        }
        lore.push_back("§e▶ 点击从军械库更换副武器");

        spec.items[19] = makeItem(
            hasSecondary ? resolveWeaponIcon(vm.secondaryIcon, "", ArmoryCategory::Secondary) : "minecraft:barrier",
            "§b§l副武器: " + (hasSecondary ? ("§f" + vm.secondaryName) : "§8未选择"),
            std::move(lore)
        );
        actions[19] = [this, slotIndex = vm.slotIndex](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
                cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Secondary, false, 0);
            }
        };
    }

    for (size_t idx = 0; idx < kAttachmentSlotCount; ++idx) {
        int const            slotPos   = 20 + static_cast<int>(idx);
        AttachmentSlot const attSlot   = static_cast<AttachmentSlot>(idx);
        std::string const&   attName   = vm.secondaryAttNames[idx];
        bool const           installed = !attName.empty();

        if (vm.secondaryId.empty()) {
            spec.items[static_cast<size_t>(slotPos)] = makeItem(
                "minecraft:gray_stained_glass_pane",
                "§8" + std::string(toDisplayName(attSlot)) + " §7(请先选副武器)"
            );
        } else if (!vm.secondaryModifiable) {
            spec.items[static_cast<size_t>(slotPos)] = makeItem(
                "minecraft:barrier",
                "§c" + std::string(toDisplayName(attSlot)) + " §7(不可改装)",
                {"§7当前: §f" + (installed ? attName : "无")}
            );
        } else {
            spec.items[static_cast<size_t>(slotPos)] = makeItem(
                resolveAttachmentSlotIcon(attSlot, installed),
                "§e" + std::string(toDisplayName(attSlot)) + ": " + (installed ? ("§a" + attName) : "§7未安装"),
                {"§7副武器配件槽", "§e▶ 点击安装 / 更换 / 卸载"}
            );
            actions[slotPos] = [this, slotIndex = vm.slotIndex, attSlot](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onOpenAttachmentPicker) {
                    cbs->onOpenAttachmentPicker(p, slotIndex, false, attSlot, 0);
                }
            };
        }
    }
    spec.items[26] = makeFiller();

    // Row 3 (27..35): Melee (slot 28) + Tacticals (slots 29..30) + Rename nametag (slot 34)
    spec.items[27] = makeItem("minecraft:lime_stained_glass_pane", "§a▶ 近战与战术装备");
    spec.items[28] = makeItem(
        vm.meleeId.empty() ? "minecraft:wooden_sword" : "minecraft:diamond_sword",
        "§a近战武器: " + (vm.meleeName.empty() ? "§7未选择" : ("§f" + vm.meleeName)),
        {"§e▶ 点击挑选近战武器"}
    );
    actions[28] = [this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Melee, false, 0);
        }
    };

    std::string const tac1 = vm.tacticalNames.size() >= 1 ? vm.tacticalNames[0] : "";
    std::string const tac2 = vm.tacticalNames.size() >= 2 ? vm.tacticalNames[1] : "";

    spec.items[29] = makeItem(
        "minecraft:fire_charge",
        "§e战术装备 #1: " + (tac1.empty() ? "§7未选择" : ("§f" + tac1)),
        {"§e▶ 点击从军械库挑选战术装备"}
    );
    actions[29] = [this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Tactical, false, 0);
        }
    };

    spec.items[30] = makeItem(
        "minecraft:golden_apple",
        "§e战术装备 #2: " + (tac2.empty() ? "§7未选择" : ("§f" + tac2)),
        {"§e▶ 点击从军械库挑选战术装备"}
    );
    actions[30] = [this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
            cbs->onOpenArmoryPicker(p, slotIndex, ArmoryCategory::Tactical, false, 0);
        }
    };

    spec.items[34] = makeItem(
        "minecraft:name_tag",
        "§b重命名当前方案",
        {"§7当前名称: §f" + (vm.name.empty() ? ("方案 " + std::to_string(vm.slotIndex)) : vm.name), "§e▶ 点击弹出命名输入框"}
    );
    actions[34] = [this, slotIndex = vm.slotIndex, currentName = vm.name](Player& p) {
        openRenameFormDelayed(p, slotIndex, currentName);
    };
    spec.items[35] = makeFiller();

    // Row 4 (36..44): 3D Gunsmith Sandbox triggers (slot 38 primary, slot 40 secondary)
    bool const canPrimarySandbox   = vm.allowGunsmithSandbox && vm.primaryModifiable && !vm.primaryId.empty();
    bool const canSecondarySandbox = vm.allowGunsmithSandbox && vm.secondaryModifiable && !vm.secondaryId.empty();

    spec.items[38] = makeItem(
        canPrimarySandbox ? "minecraft:crafting_table" : "minecraft:gray_dye",
        "§6进入 3D 原生改枪沙盒 (主武器)",
        canPrimarySandbox
            ? std::vector<std::string>{
                  "§7发放临时主武器与白名单配件至背包",
                  "§7使用 TaCZ 原生 3D 改枪界面实时装配并保存",
                  "§6▶ 点击进入主武器改枪沙盒",
              }
            : std::vector<std::string>{
                  vm.allowGunsmithSandbox ? "§c请先选择一把支持改装的主武器" : "§c服务器已关闭 3D 改枪沙盒功能",
              }
    );
    if (canPrimarySandbox) {
        actions[38] = [this, slotIndex = vm.slotIndex](Player& p) {
            closeForPlayer(p);
            if (auto cbs = getCallbacks(); cbs && cbs->onEnterGunsmithSandbox) {
                cbs->onEnterGunsmithSandbox(p, slotIndex, true);
            }
        };
    }

    spec.items[40] = makeItem(
        canSecondarySandbox ? "minecraft:crafting_table" : "minecraft:gray_dye",
        "§6进入 3D 原生改枪沙盒 (副武器)",
        canSecondarySandbox
            ? std::vector<std::string>{
                  "§7发放临时副武器与白名单配件至背包",
                  "§7使用 TaCZ 原生 3D 改枪界面实时装配并保存",
                  "§6▶ 点击进入副武器改枪沙盒",
              }
            : std::vector<std::string>{
                  vm.allowGunsmithSandbox ? "§c请先选择一把支持改装的副武器" : "§c服务器已关闭 3D 改枪沙盒功能",
              }
    );
    if (canSecondarySandbox) {
        actions[40] = [this, slotIndex = vm.slotIndex](Player& p) {
            closeForPlayer(p);
            if (auto cbs = getCallbacks(); cbs && cbs->onEnterGunsmithSandbox) {
                cbs->onEnterGunsmithSandbox(p, slotIndex, false);
            }
        };
    }

    // Row 5 (45..53): Back (slot 45) & Save & Equip (slot 49)
    for (int s = 45; s < 54; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller();
    }

    spec.items[45] = makeItem("minecraft:arrow", "§7返回配装中心", {"§7返回预设套装与方案总览"});
    actions[45]    = [this](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenLoadoutCenter) {
            cbs->onOpenLoadoutCenter(p, false);
        }
    };

    spec.items[49] = makeItem(
        "minecraft:emerald_block",
        "§a§l保存并设为当前出战方案",
        {"§7将方案 " + std::to_string(vm.slotIndex) + " 设为当前出战装备", "§a▶ 点击确认出战"}
    );
    actions[49] = [this, slotIndex = vm.slotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onSelectCustomSlotForMatch) {
            cbs->onSelectCustomSlotForMatch(p, slotIndex, false);
        }
    };

    if (!openOrUpdateMenu(player, ScreenKind::CustomEditor, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showCustomEditor(player, vm);
        }
    }
}

// ---------------------------------------------------------------------------
// Screen 6: Armory Picker (54 slots / 6 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showArmoryPicker(Player& player, ArmoryPickerVm const& vm) {
    int const totalItems = static_cast<int>(vm.items.size());
    int const totalPages = std::max(1, (totalItems + kPageSlotsLarge - 1) / kPageSlotsLarge);
    int const safePage   = std::clamp(vm.page, 0, totalPages - 1);

    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 6;
    spec.title = (vm.title.empty() ? ("§l§b选择" + std::string(toDisplayName(vm.category))) : vm.title) + " §8("
               + std::to_string(safePage + 1) + "/" + std::to_string(totalPages) + ")";
    spec.items.resize(54);

    std::unordered_map<int, SlotAction> actions;

    if (vm.items.empty()) {
        spec.items[22] = makeItem(
            "minecraft:paper",
            "§7该分类下暂无可选军械",
            {"§8请联系管理员通过 /game armory add 上架物品"}
        );
    } else {
        int const startIdx = safePage * kPageSlotsLarge;
        int const endIdx   = std::min(totalItems, startIdx + kPageSlotsLarge);
        for (int idx = startIdx; idx < endIdx; ++idx) {
            int const                 slot = idx - startIdx;
            ArmoryPickerItemVm const& item = vm.items[static_cast<size_t>(idx)];

            std::vector<std::string> lore;
            if (!item.subCategory.empty()) {
                lore.push_back("§7类型: §b" + item.subCategory);
            }
            if (item.isBareGun) {
                lore.push_back("§a★ 裸枪底材 (可自由组装)");
            }
            if (vm.category == ArmoryCategory::Primary || vm.category == ArmoryCategory::Secondary) {
                lore.push_back(item.allowModify ? "§a✓ 允许自定义配件" : "§c✖ 固定配件不可改装");
            }
            for (auto const& line : item.lore) {
                lore.push_back(line);
            }
            lore.push_back(item.selected ? "§a✔ 当前已装备" : "§e▶ 点击选择此物品");

            spec.items[static_cast<size_t>(slot)] = makeItem(
                resolveWeaponIcon(item.iconItemId, item.subCategory, vm.category),
                (item.selected ? "§a✔ " : "§f") + item.displayName,
                std::move(lore)
            );

            std::string itemId = item.id;
            actions[slot]      = [this,
                             slotIndex  = vm.loadoutSlotIndex,
                             category   = vm.category,
                             forPrimary = vm.forPrimaryWeapon,
                             itemId     = std::move(itemId)](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onPickArmoryItem) {
                    cbs->onPickArmoryItem(p, slotIndex, category, forPrimary, itemId);
                }
            };
        }
    }

    for (int s = 45; s < 54; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller();
    }

    spec.items[45] = makeItem("minecraft:arrow", "§7返回配装工作台");
    actions[45]    = [this, slotIndex = vm.loadoutSlotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
            cbs->onOpenCustomEditor(p, slotIndex);
        }
    };

    if (safePage > 0) {
        spec.items[48] = makeItem("minecraft:arrow", "§e◀ 上一页");
        actions[48]    = [this,
                       slotIndex  = vm.loadoutSlotIndex,
                       category   = vm.category,
                       forPrimary = vm.forPrimaryWeapon,
                       prevPage   = safePage - 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
                cbs->onOpenArmoryPicker(p, slotIndex, category, forPrimary, prevPage);
            }
        };
    }

    spec.items[49] = makeItem(
        "minecraft:paper",
        "§f第 " + std::to_string(safePage + 1) + " / " + std::to_string(totalPages) + " 页",
        {"§7共 §f" + std::to_string(totalItems) + " §7件可选"}
    );

    if (safePage + 1 < totalPages) {
        spec.items[50] = makeItem("minecraft:arrow", "§e下一页 ▶");
        actions[50]    = [this,
                       slotIndex  = vm.loadoutSlotIndex,
                       category   = vm.category,
                       forPrimary = vm.forPrimaryWeapon,
                       nextPage   = safePage + 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenArmoryPicker) {
                cbs->onOpenArmoryPicker(p, slotIndex, category, forPrimary, nextPage);
            }
        };
    }

    if (!openOrUpdateMenu(player, ScreenKind::ArmoryPicker, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showArmoryPicker(player, vm);
        }
    }
}

// ---------------------------------------------------------------------------
// Screen 7: Attachment Picker (54 slots / 6 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showAttachmentPicker(Player& player, AttachmentPickerVm const& vm) {
    int const totalOptions = static_cast<int>(vm.options.size());
    int const totalPages   = std::max(1, (totalOptions + kPageSlotsLarge - 1) / kPageSlotsLarge);
    int const safePage     = std::clamp(vm.page, 0, totalPages - 1);

    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 6;
    spec.title = "§l§e" + std::string(toDisplayName(vm.slot)) + " · " + vm.weaponDisplayName + " §8("
               + std::to_string(safePage + 1) + "/" + std::to_string(totalPages) + ")";
    spec.items.resize(54);

    std::unordered_map<int, SlotAction> actions;

    if (vm.options.empty()) {
        spec.items[22] = makeItem(
            "minecraft:paper",
            "§7暂无可用" + std::string(toDisplayName(vm.slot)) + "配件",
            {"§8军械库中未配置适用于此槽位的白名单配件"}
        );
    } else {
        int const startIdx = safePage * kPageSlotsLarge;
        int const endIdx   = std::min(totalOptions, startIdx + kPageSlotsLarge);
        for (int idx = startIdx; idx < endIdx; ++idx) {
            int const                 slot = idx - startIdx;
            ArmoryPickerItemVm const& opt  = vm.options[static_cast<size_t>(idx)];
            bool const                isSelected =
                opt.selected || (!vm.currentAttachmentId.empty() && opt.id == vm.currentAttachmentId);

            std::vector<std::string> lore;
            if (!opt.subCategory.empty()) {
                lore.push_back("§7类型: §b" + opt.subCategory);
            }
            for (auto const& line : opt.lore) {
                lore.push_back(line);
            }
            lore.push_back(isSelected ? "§a✔ 当前已安装" : "§e▶ 点击安装此配件");

            std::string const icon =
                isUsableVanillaIcon(opt.iconItemId) ? opt.iconItemId : resolveAttachmentSlotIcon(vm.slot, true);
            spec.items[static_cast<size_t>(slot)] = makeItem(
                icon,
                (isSelected ? "§a✔ " : "§f") + opt.displayName,
                std::move(lore)
            );

            std::string attId = opt.id;
            actions[slot]     = [this,
                             slotIndex  = vm.loadoutSlotIndex,
                             forPrimary = vm.forPrimaryWeapon,
                             attSlot    = vm.slot,
                             attId      = std::move(attId)](Player& p) {
                if (auto cbs = getCallbacks(); cbs && cbs->onPickAttachment) {
                    cbs->onPickAttachment(p, slotIndex, forPrimary, attSlot, attId);
                }
            };
        }
    }

    for (int s = 45; s < 54; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller();
    }

    spec.items[45] = makeItem("minecraft:arrow", "§7返回配装工作台");
    actions[45]    = [this, slotIndex = vm.loadoutSlotIndex](Player& p) {
        if (auto cbs = getCallbacks(); cbs && cbs->onOpenCustomEditor) {
            cbs->onOpenCustomEditor(p, slotIndex);
        }
    };

    // Slot 47: Uninstall attachment (barrier)
    spec.items[47] = makeItem(
        "minecraft:barrier",
        "§c卸载当前配件",
        {"§7移除此槽位的配件并恢复原厂状态", "§c▶ 点击卸载"}
    );
    actions[47] = [this, slotIndex = vm.loadoutSlotIndex, forPrimary = vm.forPrimaryWeapon, attSlot = vm.slot](
                      Player& p
                  ) {
        if (auto cbs = getCallbacks(); cbs && cbs->onPickAttachment) {
            cbs->onPickAttachment(p, slotIndex, forPrimary, attSlot, "");
        }
    };

    if (safePage > 0) {
        spec.items[48] = makeItem("minecraft:arrow", "§e◀ 上一页");
        actions[48]    = [this,
                       slotIndex  = vm.loadoutSlotIndex,
                       forPrimary = vm.forPrimaryWeapon,
                       attSlot    = vm.slot,
                       prevPage   = safePage - 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenAttachmentPicker) {
                cbs->onOpenAttachmentPicker(p, slotIndex, forPrimary, attSlot, prevPage);
            }
        };
    }

    spec.items[49] = makeItem(
        "minecraft:paper",
        "§f第 " + std::to_string(safePage + 1) + " / " + std::to_string(totalPages) + " 页",
        {"§7共 §f" + std::to_string(totalOptions) + " §7个可选配件"}
    );

    if (safePage + 1 < totalPages) {
        spec.items[50] = makeItem("minecraft:arrow", "§e下一页 ▶");
        actions[50]    = [this,
                       slotIndex  = vm.loadoutSlotIndex,
                       forPrimary = vm.forPrimaryWeapon,
                       attSlot    = vm.slot,
                       nextPage   = safePage + 1](Player& p) {
            if (auto cbs = getCallbacks(); cbs && cbs->onOpenAttachmentPicker) {
                cbs->onOpenAttachmentPicker(p, slotIndex, forPrimary, attSlot, nextPage);
            }
        };
    }

    if (!openOrUpdateMenu(player, ScreenKind::AttachmentPicker, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showAttachmentPicker(player, vm);
        }
    }
}

// ---------------------------------------------------------------------------
// Screen 8: Player UI Settings (27 slots / 3 rows)
// ---------------------------------------------------------------------------
void ChestUiRenderer::showSettingsMenu(Player& player, PlayerSettingsVm const& vm) {
    hologramlib::ContainerMenuSpec spec;
    spec.rows  = 3;
    spec.title = "§l§b界面风格设置";
    spec.items.resize(27);

    for (int s = 0; s < 27; ++s) {
        spec.items[static_cast<size_t>(s)] = makeFiller("minecraft:black_stained_glass_pane");
    }

    bool const allowSwitch = ConfigManager::getInstance().get().ui.allowPlayerSwitchStyle;

    std::unordered_map<int, SlotAction> actions;

    // Slot 4: Device detection info
    spec.items[4] = makeItem(
        "minecraft:compass",
        "§f当前终端与界面状态",
        {
            "§7检测平台: §f" + (vm.platformName.empty() ? "Unknown" : vm.platformName),
            "§7终端分类: §b" + std::string(toDisplayName(vm.detectedCategory)),
            "§7个人偏好: §e" + std::string(toDisplayName(vm.currentPref)),
            "§7当前生效: §a" + std::string(toDisplayName(vm.effectiveMode)),
        }
    );

    auto bindPrefButton = [&](int slot, UiStylePreference targetPref, std::string const& idleIcon, std::string title,
                              std::vector<std::string> desc) {
        bool const active = (vm.currentPref == targetPref);
        if (active) {
            title += " §a[当前]";
            desc.push_back("§a✔ 当前已选中此模式");
        } else if (!allowSwitch) {
            desc.push_back("§c服务器已禁止手动切换界面风格");
        } else {
            desc.push_back("§e▶ 点击切换并立即生效");
        }

        spec.items[static_cast<size_t>(slot)] =
            makeItem(active ? "minecraft:lime_wool" : idleIcon, std::move(title), std::move(desc));
        actions[slot] = [this, targetPref, allowSwitch](Player& p) {
            if (!allowSwitch) {
                p.sendMessage("§c服务器已禁止手动切换界面风格。");
                return;
            }
            if (auto cbs = getCallbacks(); cbs && cbs->onChangeUiPreference) {
                cbs->onChangeUiPreference(p, targetPref);
            }
        };
    };

    // Slot 11: Auto
    bindPrefButton(
        11,
        UiStylePreference::Auto,
        "minecraft:white_wool",
        "§a§l自动模式 (Auto)",
        {"§7PC 桌面端默认使用箱子菜单", "§7移动端与手柄端默认使用原生表单"}
    );

    // Slot 13: Chest
    bindPrefButton(
        13,
        UiStylePreference::Chest,
        "minecraft:chest",
        "§e§l箱子菜单模式 (Chest)",
        {"§7始终使用虚拟容器箱子界面", "§7支持不闪烁翻页与直观格位布局"}
    );

    // Slot 15: Form
    bindPrefButton(
        15,
        UiStylePreference::Form,
        "minecraft:paper",
        "§b§l原生表单模式 (Form)",
        {"§7始终使用基岩版原生按钮表单", "§7最适合触屏与手柄快捷操作"}
    );

    // Slot 22: Back
    SettingsOrigin origin = SettingsOrigin::None;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (auto const it = mSettingsOrigins.find(player.getRealName()); it != mSettingsOrigins.end()) {
            origin = it->second;
        }
    }

    spec.items[22] = makeItem("minecraft:arrow", "§7返回上一级", {"§7返回来源界面或关闭菜单"});
    actions[22]    = [this, origin](Player& p) {
        auto cbs = getCallbacks();
        switch (origin) {
        case SettingsOrigin::RoomBrowser:
            if (cbs && cbs->onOpenRoomBrowser) {
                cbs->onOpenRoomBrowser(p, 0);
                return;
            }
            break;
        case SettingsOrigin::WaitingHub:
            if (cbs && cbs->onOpenWaitingHub) {
                cbs->onOpenWaitingHub(p);
                return;
            }
            break;
        case SettingsOrigin::LoadoutCenter:
            if (cbs && cbs->onOpenLoadoutCenter) {
                cbs->onOpenLoadoutCenter(p, false);
                return;
            }
            break;
        case SettingsOrigin::None:
        default:
            break;
        }
        closeForPlayer(p);
    };

    if (!openOrUpdateMenu(player, ScreenKind::Settings, std::move(spec), std::move(actions))) {
        IUiRenderer* fallback = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            fallback = mFallbackRenderer;
        }
        if (fallback != nullptr) {
            fallback->showSettingsMenu(player, vm);
        }
    }
}

} // namespace gamemod_tacz
