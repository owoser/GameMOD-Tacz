#include "arena/GracefulShutdown.h"

#include "arena/MapTaskQueue.h"
#include "arena/SlotPool.h"
#include "core/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/platform/UUID.h"
#include "mc/server/DedicatedServer.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/StopCommand.h"
#include "mc/server/ServerLevel.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"

#include <exception>
#include <optional>
#include <vector>

namespace gamemod_tacz {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::string_view kKickReason = "服务器正在清理地图并安全关闭，请稍后重连";

GracefulShutdown* hookOwner{};
GracefulShutdown::Callbacks hookCallbacks;

LL_TYPE_INSTANCE_HOOK(
    ArenaStopCommandHook, ll::memory::HookPriority::Normal, StopCommand, &StopCommand::$execute, void,
    CommandOrigin const& commandOrigin, CommandOutput& output
) {
    if (!hookOwner) return origin(commandOrigin, output);
    auto* level = commandOrigin.getLevel();
    if (!level) {
        auto const serviceLevel = ll::service::getLevel();
        if (serviceLevel) level = &*serviceLevel;
    }
    if (!level) return origin(commandOrigin, output);
    if (hookOwner->beginGracefulShutdown(*level, false, "stop", hookCallbacks)) {
        output.success("已开始优雅停服，地图清理后将自动关闭服务器。");
    } else {
        output.success("服务器已在优雅停服流程中，请等待清理完成。");
    }
}

void report(GracefulShutdown::Callbacks const& callbacks, std::string const& error) {
    logger().warn("[基岩行动] 优雅停服: {}", error);
    if (callbacks.onError) {
        try { callbacks.onError(error); } catch (...) {
            logger().warn("[基岩行动] 优雅停服错误回调抛出异常");
        }
    }
}

void invoke(GracefulShutdown::Callbacks const& callbacks, std::function<void()> const& handler, char const* phase) {
    if (!handler) return;
    try { handler(); } catch (std::exception const& ex) {
        report(callbacks, std::string(phase) + ": " + ex.what());
    } catch (...) {
        report(callbacks, std::string(phase) + ": unknown failure");
    }
}

void disconnectPlayers(Level& level, std::string const& message) {
    std::vector<mce::UUID> ids;
    level.forEachPlayer([&](Player& player) {
        ids.push_back(player.getUuid());
        return true;
    });
    for (auto const& id : ids) {
        if (auto* player = level.getPlayer(id)) player->disconnect(message);
    }
}

} // namespace

struct GracefulShutdown::State {
    enum class Phase { Evacuating, WaitingForDisconnect, Cleaning, Finalizing, NativeAllowed };
    Phase phase{Phase::Evacuating};
    Level* level{};
    Callbacks callbacks;
    std::string reason;
    Clock::time_point deadline;
    bool force{};
    std::size_t submitted{};
    std::size_t finished{};
    std::size_t failures{};
    std::optional<std::uint64_t> lastTick;
};

GracefulShutdown::GracefulShutdown(MapTaskQueue& queue, SlotPool& slots, std::chrono::seconds timeout)
: mQueue(queue), mSlots(slots), mTimeout(std::max(timeout, std::chrono::seconds{1})) {}

GracefulShutdown::~GracefulShutdown() { uninstallStopHook(); }

bool GracefulShutdown::installStopHook(Callbacks callbacks) {
    if (hookOwner == this) {
        hookCallbacks = std::move(callbacks);
        return true;
    }
    if (hookOwner) return false;
    int const result = ArenaStopCommandHook::hook();
    if (result != 0) {
        report(callbacks, "无法安装原生 stop 拦截，错误码 " + std::to_string(result));
        return false;
    }
    hookCallbacks = std::move(callbacks);
    hookOwner = this;
    return true;
}

void GracefulShutdown::uninstallStopHook() {
    if (hookOwner != this) return;
    if (!ArenaStopCommandHook::unhook()) logger().warn("[基岩行动] 无法卸载原生 stop 拦截");
    hookOwner = nullptr;
    hookCallbacks = {};
}

bool GracefulShutdown::beginGracefulShutdown(Level& level, bool force, std::string const& reason, Callbacks callbacks) {
    if (mState) {
        auto& state = *mState;
        if (!force || state.level != &level || state.force || state.phase == State::Phase::Finalizing
            || state.phase == State::Phase::NativeAllowed) return false;
        state.force = true;
        mQueue.cancelAll();
        return true;
    }
    auto state = std::make_shared<State>();
    state->level = &level;
    state->callbacks = std::move(callbacks);
    state->reason = reason;
    state->force = force;
    state->deadline = Clock::now() + mTimeout;
    mState = state;
    mShuttingDown.store(true, std::memory_order_release);
    mQueue.beginShutdown();

    invoke(state->callbacks, state->callbacks.onDespawnBots, "销毁 Bot");
    try {
        disconnectPlayers(level, std::string(kKickReason));
    } catch (std::exception const& ex) {
        report(state->callbacks, std::string("断开玩家连接失败: ") + ex.what());
    } catch (...) {
        report(state->callbacks, "断开玩家连接失败");
    }
    invoke(state->callbacks, state->callbacks.onClearRooms, "清理房间状态");
    // No gameplay job (including jobs enqueued by room callbacks) may outlive this transition.
    mQueue.cancelAll();
    state->phase = State::Phase::WaitingForDisconnect;
    return true;
}

bool GracefulShutdown::isShuttingDown() const noexcept { return mShuttingDown.load(std::memory_order_acquire); }
bool GracefulShutdown::isRejectingNewConnections() const noexcept { return isShuttingDown(); }

void GracefulShutdown::tick(Level& level, std::uint64_t serverTick) {
    auto const state = mState;
    if (!state || state->level != &level || state->lastTick == serverTick || state->phase == State::Phase::Evacuating
        || state->phase == State::Phase::Finalizing || state->phase == State::Phase::NativeAllowed) return;
    state->lastTick = serverTick;
    bool const timedOut = Clock::now() >= state->deadline;

    if (!state->force && !timedOut && state->phase == State::Phase::WaitingForDisconnect) {
        if (level.getActivePlayerCount() != 0 || mQueue.totalTaskCount() != 0) return;
        mQueue.setShutdownFastMode(true);
        state->phase = State::Phase::Cleaning;
        for (auto const& slot : mSlots.snapshot()) {
            if (slot.state == SlotState::Empty) continue;
            std::string error;
            if (slot.slotId == SlotPool::kEditSlotId && !slot.dirty) {
                if (!mSlots.forgetUnwrittenEdit(slot.slotId, &error)) {
                    ++state->failures;
                    report(state->callbacks, "未修改的模板编辑区无法释放: " + error);
                }
                continue;
            }
            bool persistedCleaning = slot.state == SlotState::Cleaning;
            if (slot.state == SlotState::Active || slot.state == SlotState::Building) {
                // These states cannot go through beginCleaning; finishRoom(false) writes Cleaning and releases the room code.
                persistedCleaning = mSlots.finishRoom(slot.slotId, slot.roomId, 0, false, &error);
            } else if (!persistedCleaning) {
                persistedCleaning = mSlots.beginCleaning(slot.slotId, &error);
            }
            if (!persistedCleaning) {
                ++state->failures;
                report(state->callbacks, "槽位 " + std::to_string(slot.slotId) + " 无法写入清理状态: " + error);
            }
            (void)mQueue.enqueueFullClear(slot, [weak = std::weak_ptr<State>(state), pool = &mSlots,
                                                           slotId = slot.slotId, persistedCleaning](bool ok, std::string const& error) {
                auto live = weak.lock();
                if (!live || live->phase != State::Phase::Cleaning) return;
                std::string transitionError;
                if (!ok || (persistedCleaning && !pool->completeCleaning(slotId, &transitionError))) {
                    ++live->failures;
                    report(live->callbacks, "槽位 " + std::to_string(slotId) + " 保留在重启恢复账本中: "
                           + (ok ? transitionError : error));
                }
                ++live->finished;
                logger().info("[基岩行动] 优雅停服清理中: 槽位 {}/{} ({}%)", live->finished, live->submitted,
                              live->submitted == 0 ? 100 : 100 * live->finished / live->submitted);
            });
            ++state->submitted;
        }
    }

    if (!state->force && !timedOut && (state->phase != State::Phase::Cleaning || mQueue.totalTaskCount() != 0)) return;
    if (timedOut && !state->force) report(state->callbacks, "清图超时，未完成槽位交由重启自愈");
    if (state->failures != 0) report(state->callbacks, "存在清理失败的槽位，重启时将按账本重新清理");
    state->phase = State::Phase::Finalizing;
    mQueue.setShutdownFastMode(false);
    // Every non-empty slot was persisted by SlotPool *before* any world modification. Force and timeout
    // deliberately leave unconfirmed slots non-empty; no ledger overwrite can make them allocatable.
    if (state->force || timedOut) mQueue.cancelAll();
    invoke(state->callbacks, state->callbacks.onWalCheckpoint, "SQLite WAL checkpoint");
    state->phase = State::Phase::NativeAllowed;
    logger().info("[基岩行动] 关闭服务器: {}", state->reason);
    if (state->callbacks.onRequestServerShutdown) {
        try {
            state->callbacks.onRequestServerShutdown();
            return;
        } catch (...) {
            report(state->callbacks, "停服回调失败，尝试原生停服");
        }
    }
    if (auto* server = StopCommand::mServer()) {
        server->requestServerShutdown();
    } else {
        report(state->callbacks, "原生 DedicatedServer 不可用，无法请求关闭");
    }
}

} // namespace gamemod_tacz
