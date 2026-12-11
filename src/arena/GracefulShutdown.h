#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class Level;

namespace gamemod_tacz {

class MapTaskQueue;
class SlotPool;

class GracefulShutdown {
public:
    struct Callbacks {
        std::function<void()> onDespawnBots;
        std::function<void()> onClearRooms;
        std::function<void()> onWalCheckpoint;
        std::function<void(std::string const&)> onError;
        // Optional server-owner adapter; when absent call StopCommand::mServer()->requestServerShutdown().
        std::function<void()> onRequestServerShutdown;
    };

    explicit GracefulShutdown(
        MapTaskQueue& queue, SlotPool& slots, std::chrono::seconds timeout = std::chrono::seconds{120}
    );
    ~GracefulShutdown();
    GracefulShutdown(GracefulShutdown const&) = delete;
    GracefulShutdown& operator=(GracefulShutdown const&) = delete;

    // Install/uninstall on the server lifecycle thread. The hook uses a copy of these callbacks.
    [[nodiscard]] bool installStopHook(Callbacks callbacks);
    void uninstallStopHook();
    [[nodiscard]] bool beginGracefulShutdown(Level& level, bool force, std::string const& reason, Callbacks callbacks);
    [[nodiscard]] bool isShuttingDown() const noexcept;
    [[nodiscard]] bool isRejectingNewConnections() const noexcept;
    // The host calls MapTaskQueue::tick once per server tick, including during shutdown.
    void tick(Level& level, std::uint64_t serverTick);

private:
    struct State;
    MapTaskQueue& mQueue;
    SlotPool& mSlots;
    std::chrono::seconds mTimeout;
    std::atomic<bool> mShuttingDown{};
    std::shared_ptr<State> mState;
};

} // namespace gamemod_tacz
