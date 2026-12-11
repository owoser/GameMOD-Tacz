#pragma once

#include "arena/TemplateTypes.h"
#include "core/Types.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

class Block;

namespace gamemod_tacz {

enum class BlockEntitySnapshotState { Uncaptured, Absent, Present };

struct DirtyBlockSnapshot {
    BlockLocation             worldPos;
    TemplateBlockPos          templatePos;
    // Engine-owned immutable states; the caller must capture them before the world mutation.
    Block const*              originalBlock{};
    // Disengaged = uncaptured; engaged null = no extra layer; engaged non-null = saved state.
    std::optional<Block const*> originalLiquid;
    BlockEntitySnapshotState  blockEntityState{BlockEntitySnapshotState::Uncaptured};
    std::vector<std::uint8_t>  blockEntityNbt;
};

struct DirtyBlockRestorePlan {
    // True means precise restoration must not be attempted; clear/rebuild the whole slot instead.
    bool fullRebuildRequired{};
    std::vector<DirtyBlockSnapshot> blocks; // sorted by world (dimension, x, y, z)
};

enum class DirtyBlockRecordResult { Recorded, AlreadyRecorded, FullRebuildRequired, InvalidSnapshot };

class DirtyBlockTracker {
public:
    explicit DirtyBlockTracker(std::size_t fallbackThreshold = 3000) noexcept : mFallbackThreshold(fallbackThreshold) {}

    [[nodiscard]] DirtyBlockRecordResult record(std::string_view roomId, DirtyBlockSnapshot snapshot);
    // Non-destructive: clearRoom only after successful restoration or full cleanup. The caller should
    // pause gameplay mutations while applying the plan (e.g. between SND rounds).
    [[nodiscard]] DirtyBlockRestorePlan restorePlan(std::string_view roomId) const;
    void clearRoom(std::string_view roomId);

private:
    using WorldKey = std::tuple<int, int, int, int>;
    struct RoomBlocks {
        bool fullRebuildRequired{};
        std::map<WorldKey, DirtyBlockSnapshot> blocks;
    };

    std::size_t                                  mFallbackThreshold;
    mutable std::mutex                           mMutex;
    std::map<std::string, RoomBlocks, std::less<>> mRooms;
};

} // namespace gamemod_tacz
