#include "mod/Entry.h"

#include "armory/ArmoryManager.h"
#include "armory/GunsmithSandbox.h"
#include "armory/TaczNbtCodec.h"
#include "armory/WeaponProgression.h"
#include "combat/ArenaProtector.h"
#include "combat/CombatEngine.h"
#include "command/GameCommand.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "integration/HologramLibFacade.h"
#include "integration/TaczAdapter.h"
#include "integration/TaczCombatPolicy.h"
#include "integration/TaczRuntimePolicy.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"
#include "storage/PlayerSnapshotStore.h"
#include "storage/SqliteDb.h"
#include "ui/DeviceDetector.h"
#include "ui/GameUi.h"
#include "ui/UiRouter.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerJoinEvent.h"
#include "ll/api/event/player/PlayerUseItemEvent.h"
#include "ll/api/event/server/ServerStoppingEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/mod/RegisterHelper.h"
#include "ll/api/service/Bedrock.h"
#include "mc/platform/UUID.h"
#include "mc/server/ServerPlayer.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace gamemod_tacz {
namespace {

constexpr std::uint64_t kRoomActionDebounceTicks = 3;

Level* currentLevel() {
    auto level = ll::service::getLevel();
    return level ? &*level : nullptr;
}

void recoverPlayer(Player& player) {
    GunsmithSandbox::purgeSandboxItems(player);
    auto& snapshots = PlayerSnapshotStore::getInstance();
    if (!snapshots.recoverIfActiveOnJoin(player, ConfigManager::getInstance().get().globalLobby)
        && snapshots.hasActiveSnapshot(player.getUuid().asString())) {
        player.sendMessage("§c[GameMOD] 背包快照恢复失败。原快照仍保留，请联系管理员后重新登录。");
    }
    (void)DeviceDetector::getInstance().inspectPlayer(player);
}

bool hasWaitingToolbar(RoomState state) {
    return state == RoomState::Waiting || state == RoomState::Preparing || state == RoomState::Countdown;
}

} // namespace

struct Entry::Impl {
    std::filesystem::path                           dataDir;
    SqliteDb                                        db;
    std::vector<ll::event::ListenerPtr>              listeners;
    std::unordered_map<std::string, std::uint64_t>  lastRoomAction;
    TaczRuntimePolicy::Generation                   taczGeneration = 0;
    TaczCombatPolicy::Generation                    combatGeneration = 0;
    bool                                            loaded   = false;
    bool                                            enabled  = false;
    bool                                            stopping = false;
    bool                                            playersRestored = false;

    void installListeners();
    void removeListeners();
    [[nodiscard]] bool retireTaczPolicies();
    void restoreOnlinePlayers();
    bool handleAction(Player& player, ItemStack const& item, BlockPos const* block = nullptr);
};

bool Entry::Impl::handleAction(Player& player, ItemStack const& item, BlockPos const* block) {
    if (GunsmithSandbox::getInstance().handleUtilityAction(player, item)) return true;
    static std::string const actionTag(TaczNbtCodec::kActionTagKey);
    auto const action = TaczNbtCodec::readCustomTag(item, actionTag);
    if (!action) return false;

    auto& rooms = RoomManager::getInstance();
    auto const uuid = player.getUuid().asString();
    auto const tick = rooms.currentTick();
    auto& setup = SetupSessionManager::getInstance();
    if (action->starts_with("setup_") && setup.isInSetup(uuid)) {
        if (!player.isOperator()) return true;
        // The setup service reads the selected stack itself and handles its own debounce.
        if (TaczNbtCodec::readCustomTag(player.getSelectedItem(), actionTag) != action) return true;
        return block ? setup.handleBlockInteract(player, *block, tick) : setup.handleItemUse(player, tick);
    }

    if (!action->starts_with("room_")) return false;
    auto* room = rooms.findPlayerRoom(uuid);
    auto const* member = room ? room->findPlayer(uuid) : nullptr;
    if (!member || GunsmithSandbox::getInstance().isInSandbox(uuid)) return false;
    bool const respawn = *action == "room_respawn_switch";
    if (*action == "room_objective") {
        std::string error;
        if (!room->interactObjective(player, tick, error) && !error.empty()) player.sendMessage("§c" + error);
        return true;
    }
    if (respawn ? room->state() != RoomState::InGame || member->alive : !hasWaitingToolbar(room->state())) {
        return true;
    }

    if (auto it = lastRoomAction.find(uuid); it != lastRoomAction.end() && tick >= it->second
        && tick - it->second < kRoomActionDebounceTicks) {
        return true;
    }
    lastRoomAction.insert_or_assign(uuid, tick);

    if (*action == "room_waiting_hub") {
        openGameMenu(player);
    } else if (*action == "room_team_select") {
        openGameTeam(player);
    } else if (*action == "room_loadout" || respawn) {
        openGameLoadout(player);
    } else if (*action == "room_toggle_ready") {
        std::string error;
        if (!room->toggleReady(player, tick, error) && !error.empty()) player.sendMessage("§c" + error);
    } else if (*action == "room_quit") {
        std::string error;
        if (!rooms.quitRoom(player, error) && !error.empty()) player.sendMessage("§c" + error);
    }
    return true;
}

void Entry::Impl::installListeners() {
    auto& bus = ll::event::EventBus::getInstance();
    listeners.reserve(6);
    auto add = [&]<class Event>(auto handler, ll::event::EventPriority priority = ll::event::EventPriority::Normal) {
        auto listener = bus.emplaceListener<Event>(handler, priority);
        if (!listener) throw std::runtime_error("LeviLamina event listener registration failed");
        listeners.push_back(std::move(listener));
    };
    add.operator()<ll::event::ServerLevelTickEvent>([this](auto& event) {
        if (!enabled || stopping) return;
        TaczRuntimePolicy::getInstance().observeServerTick(taczGeneration);
        TaczCombatPolicy::getInstance().observeServerTick(combatGeneration);
        RoomManager::getInstance().onServerTick(event.level());
    });
    add.operator()<ll::event::PlayerJoinEvent>([this](auto& event) {
        if (enabled && !stopping && !event.isCancelled()) recoverPlayer(event.self());
    }, ll::event::EventPriority::Lowest);
    add.operator()<ll::event::PlayerDisconnectEvent>([this](auto& event) {
        if (!enabled) return;
        Player& player = event.self();
        auto const uuid = player.getUuid().asString();
        lastRoomAction.erase(uuid);
        RoomManager::getInstance().onPlayerDisconnect(player);
        SetupSessionManager::getInstance().onPlayerDisconnect(uuid);
        UiRouter::getInstance().onPlayerDisconnect(player.getRealName(), uuid);
    });
    add.operator()<ll::event::PlayerUseItemEvent>([this](auto& event) {
        if (enabled && !stopping && !event.isCancelled() && handleAction(event.self(), event.item())) event.cancel();
    }, ll::event::EventPriority::High);
    add.operator()<ll::event::PlayerInteractBlockEvent>([this](auto& event) {
        if (enabled && !stopping && !event.isCancelled()
            && handleAction(event.self(), event.item(), &event.blockPos())) event.cancel();
    }, ll::event::EventPriority::High);
    add.operator()<ll::event::ServerStoppingEvent>([this](auto&) {
        if (!enabled || playersRestored) return;
        stopping = true;
        clearGameCommandCallbacks();
        if (!retireTaczPolicies()) {
            logger().error("TaCZ 集成尚未确认注销，停服暂不修改在线玩家背包；原快照保留待恢复。");
            return;
        }
        restoreOnlinePlayers();
        playersRestored = true;
    }, ll::event::EventPriority::High);
}

void Entry::Impl::removeListeners() {
    auto& bus = ll::event::EventBus::getInstance();
    for (auto const& listener : listeners) bus.removeListener(listener);
    listeners.clear();
}

bool Entry::Impl::retireTaczPolicies() {
    bool const refitRetired = TaczRuntimePolicy::getInstance().endLifecycle(taczGeneration);
    if (refitRetired) taczGeneration = 0;
    bool const combatRetired = TaczCombatPolicy::getInstance().endLifecycle(combatGeneration);
    if (combatRetired) combatGeneration = 0;
    return refitRetired && combatRetired;
}

void Entry::Impl::restoreOnlinePlayers() {
    auto* level = currentLevel();
    auto& setup = SetupSessionManager::getInstance();
    if (level) {
        level->forEachPlayer(std::function<bool(Player&)>{[&setup](Player& player) {
            auto const uuid = player.getUuid().asString();
            UiRouter::getInstance().closeAllUi(player);
            if (setup.isInSetup(uuid)) {
                std::string error;
                if (!PlayerSnapshotStore::getInstance().restoreSnapshot(
                        player, true, ConfigManager::getInstance().get().globalLobby, error
                    )) {
                    logger().error("停服时无法恢复选点玩家 {} 的快照: {}", player.getRealName(), error);
                }
            }
            return true;
        }});
    }
    RoomManager::getInstance().shutdownAll(level);
    setup.clearAll();
    lastRoomAction.clear();
}

Entry::Entry() : mImpl(std::make_unique<Impl>()) {}
Entry::~Entry() = default;

Entry& Entry::getInstance() {
    static Entry instance;
    return instance;
}

bool Entry::load() {
    if (mImpl->loaded) return true;
    auto const mod = ll::mod::NativeMod::current();
    if (!mod) return false;
    mImpl->dataDir = mod->getDataDir();
    std::string error;
    if (!ConfigManager::getInstance().load(mod->getConfigDir() / "config.json", &error)) {
        logger().error("无法加载 GameMOD 配置: {}", error);
        return false;
    }
    if (!mImpl->db.open(mImpl->dataDir / "game.sqlite3", &error)) {
        logger().error("无法打开 GameMOD 数据库；为保护背包快照，插件未启用: {}", error);
        return false;
    }
    PlayerSnapshotStore::getInstance().initialize(&mImpl->db);
    WeaponProgression::getInstance().initialize(&mImpl->db);
    DeviceDetector::getInstance().initialize(&mImpl->db);
    RoomManager::getInstance().initialize(mImpl->dataDir, &mImpl->db);
    ArmoryManager::getInstance().initialize(mImpl->dataDir, &mImpl->db);
    mImpl->loaded = true;
    return true;
}

bool Entry::enable() {
    if (mImpl->enabled) return true;
    if (!mImpl->loaded || !mImpl->db.isOpen()) return false;

    auto& rooms = RoomManager::getInstance();
    std::vector<std::string> roomErrors;
    if (!rooms.loadAllRooms(&roomErrors)) {
        for (auto const& error : roomErrors) logger().warn("房间加载: {}", error);
    }
    std::string status;
    if (!ArmoryManager::getInstance().reload(status)) {
        logger().error("无法读取军械库或预设套装: {}", status);
        return false;
    }

    auto const& config = ConfigManager::getInstance().get();
    if (HologramLibFacade::getInstance().initialize(config.hologramLib.minApiVersion, status)) {
        logger().info("HologramLib: {}", status);
    } else {
        logger().warn("HologramLib 不可用，禁用其可选功能: {}", status);
    }
    if (!TaczAdapter::isTaczLoaded()) logger().warn("未检测到 TaCZ；仍可运行房间、界面和快照功能。");

    mImpl->enabled  = true;
    mImpl->stopping = false;
    mImpl->playersRestored = false;
    try {
        mImpl->taczGeneration = TaczRuntimePolicy::getInstance().beginLifecycle();
        mImpl->combatGeneration = TaczCombatPolicy::getInstance().beginLifecycle();
        if (!mImpl->taczGeneration || !mImpl->combatGeneration) {
            throw std::runtime_error("TaCZ 集成的上一次生命周期尚未退出");
        }
        UiRouter::getInstance().initialize();
        wireGameUi();
        mImpl->installListeners();
        auto& protector = ArenaProtector::getInstance();
        protector.setCallbacks(
            [](Player const& player) {
                auto const uuid = player.getUuid().asString();
                auto const& manager = RoomManager::getInstance();
                return PlayerProtectionState{
                    manager.findPlayerRoom(uuid) != nullptr,
                    SetupSessionManager::getInstance().isInSetup(uuid),
                    GunsmithSandbox::getInstance().isInSandbox(uuid),
                    manager.isPlayerInProtectedLobby(player),
                };
            },
            [](int dim, float x, float y, float z) {
                return RoomManager::getInstance().isPointInAnyProtectedArea(dim, x, y, z);
            }
        );
        protector.enable();
        CombatEngine::getInstance().enable();
        // On a live enable, joins may already have occurred before listeners were installed.
        if (auto* level = currentLevel()) {
            level->forEachPlayer(std::function<bool(Player&)>{[](Player& player) {
                recoverPlayer(player);
                return true;
            }});
        }
        registerGameCommands({&openGameMenu, &openGameLoadout, &openGameTeam});
    } catch (std::exception const& error) {
        logger().error("无法启用 GameMOD: {}", error.what());
        disable();
        return false;
    }
    return true;
}

bool Entry::disable() {
    if (!mImpl->enabled) return true;
    mImpl->stopping = true;
    clearGameCommandCallbacks();
    if (!mImpl->retireTaczPolicies()) {
        logger().error("TaCZ 集成尚未确认注销；拒绝卸载 GameMOD。请在服务器线程空闲后重试。");
        return false;
    }
    mImpl->enabled = false;
    if (!mImpl->playersRestored) {
        mImpl->restoreOnlinePlayers();
        mImpl->playersRestored = true;
    }
    CombatEngine::getInstance().disable();
    ArenaProtector::getInstance().disable();
    mImpl->removeListeners();
    mImpl->stopping = false;
    UiRouter::getInstance().shutdown();
    HologramLibFacade::getInstance().shutdown();
    return true;
}

bool Entry::unload() {
    if (!disable()) return false;
    DeviceDetector::getInstance().initialize(nullptr);
    WeaponProgression::getInstance().initialize(nullptr);
    PlayerSnapshotStore::getInstance().initialize(nullptr);
    mImpl->db.close();
    mImpl->loaded = false;
    return true;
}

} // namespace gamemod_tacz

LL_REGISTER_MOD(gamemod_tacz::Entry, gamemod_tacz::Entry::getInstance());
