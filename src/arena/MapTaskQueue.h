#pragma once

#include "arena/DirtyBlockTracker.h"
#include "arena/SlotPool.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Level;

namespace gamemod_tacz {

class MapTaskQueue {
public:
    using TaskId = std::uint64_t;
    using Completion = std::function<void(bool ok, std::string const& error)>;
    struct TaskProgress {
        bool found = false;
        std::string stage;
        std::size_t doneTiles = 0;
        std::size_t totalTiles = 0;
        int percent = 0;
    };
    [[nodiscard]] TaskProgress queryProgress(TaskId id) const;
    void invalidateTemplateCache();

    explicit MapTaskQueue(std::size_t templateCacheLimit = 8);
    ~MapTaskQueue();
    MapTaskQueue(MapTaskQueue const&) = delete;
    MapTaskQueue& operator=(MapTaskQueue const&) = delete;

    // Except for the queue's private decode worker, all calls (including destruction) belong to the server thread.
    // Cancelled/failed writes are NOT rolled back. Keep the slot in the ledger and schedule a full cleanup.
    // Completions run on the server thread in tick(), after the task and its lease have been released.
    [[nodiscard]] TaskId enqueuePlace(ArenaSlot slot, std::filesystem::path sgpkPath, Completion completion = {});
    // Verify the entire reserved footprint is empty before making any editor writes.
    [[nodiscard]] TaskId enqueueEditPlace(ArenaSlot slot, std::filesystem::path sgpkPath,
                                          std::shared_ptr<bool> worldMayBeModified, std::function<bool()> armCleanup,
                                          Completion completion);
    [[nodiscard]] TaskId enqueueClear(
        ArenaSlot slot, std::filesystem::path sgpkPath, Completion completion = {},
        std::vector<TemplateBlockPos> capturedContainers = {}
    );
    // For DirtyRecovery, shutdown, or any slot whose actual footprint is not known to match the template.
    [[nodiscard]] TaskId enqueueFullClear(ArenaSlot slot, Completion completion = {});
    // Caller pauses gameplay mutations and clears the tracker only after success.
    [[nodiscard]] TaskId enqueueRestoreDirty(
        ArenaSlot slot, std::filesystem::path sgpkPath, DirtyBlockTracker const& tracker, Completion completion = {}
    );

    [[nodiscard]] bool cancel(TaskId id);
    void cancelAll();
    // Terminal stop gate: reject further normal submissions (return 0); FullClear remains available.
    void beginShutdown() noexcept;
    [[nodiscard]] std::size_t queueDepth() const noexcept;
    [[nodiscard]] std::size_t totalTaskCount() const noexcept;
    void setPreviousMspt(double mspt) noexcept;
    void setShutdownFastMode(bool enabled) noexcept;
    void tick(Level& level, std::uint64_t serverTick);

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace gamemod_tacz
