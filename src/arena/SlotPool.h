#pragma once

#include "core/Types.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gamemod_tacz {

enum class CleanupPolicy { CachedReuse, Immediate };
enum class SlotState { Empty, Building, Active, IdleCached, Cleaning, DirtyRecovery };

struct ArenaPoolConfig {
    int                  dimensionId{};
    int                  originOffsetX{3000}; // offsets relative to the lobby spawn
    int                  originOffsetZ{3000};
    int                  slotSpacing{600}; // minimum edge-to-edge gap; never the origin pitch
    int                  baseY{64};
    int                  maxSlots{16};
    CleanupPolicy        cleanupPolicy{CleanupPolicy::CachedReuse};
    int                  lobbyMinDistance{3000};
    int                  maxTemplateSpan{512}; // sizeX and sizeZ at most this; pitch is span + gap
    std::chrono::seconds cachedReuseTtl{240};
};

struct ArenaSlot {
    int           slotId{}; // zero-based within the configured grid
    int           originX{};
    int           originY{};
    int           originZ{};
    int           dimensionId{};
    SlotState     state{SlotState::Empty};
    std::string   templateId;
    std::string   roomId;
    int           sizeX{};
    int           sizeY{};
    int           sizeZ{};
    std::int64_t idleSinceMs{};
    bool          dirty{};

    bool operator==(ArenaSlot const&) const = default;
};

class RoomCodeAllocator {
public:
    static constexpr int kMinCode = 100000;
    static constexpr int kMaxCode = 999999;
    [[nodiscard]] static RoomCodeAllocator& server();

    // A duplicate room ID cannot acquire another code. All pools share this registry.
    [[nodiscard]] std::optional<int>         allocate(std::string const& roomId);
    [[nodiscard]] std::optional<int>         codeFor(std::string const& roomId) const;
    [[nodiscard]] std::optional<std::string> findRoom(int code) const;
    void release(std::string const& roomId);

private:
    RoomCodeAllocator();

    mutable std::mutex                    mMutex;
    std::unordered_map<std::string, int>   mByRoom;
    std::unordered_map<int, std::string>   mByCode;
    std::mt19937                          mRandom;
};

class SlotLedger {
public:
    explicit SlotLedger(std::filesystem::path path = std::filesystem::path{"data/slot_ledger.json"});

    [[nodiscard]] bool save(std::span<ArenaSlot const> slots, std::string* outError = nullptr) const;
    // Missing ledger => empty result. Unreadable/invalid ledger => nullopt; do not allocate slots.
    [[nodiscard]] std::optional<std::vector<ArenaSlot>> loadNonEmpty(std::string* outError = nullptr) const;

private:
    std::filesystem::path mPath;
};

struct SlotAllocation {
    ArenaSlot slot;
    int       roomCode{};
    bool      reused{};
};

// One pool owns the ledger for a world. All mutations persist before becoming visible to callers.
class SlotPool {
public:
    explicit SlotPool(
        ArenaPoolConfig           config = {},
        std::filesystem::path    ledgerPath = std::filesystem::path{"data/slot_ledger.json"},
        Location                 lobbySpawn = {},
        std::optional<ArenaBounds> lobbyBounds = std::nullopt
    );
    ~SlotPool();

    // Run before using the pool. Non-empty on-disk slots are locked as DirtyRecovery with their original
    // coordinates, even if the layout changed. No new allocation until ALL recovery cleanups complete.
    [[nodiscard]] std::optional<std::vector<ArenaSlot>> initialize(std::string* outError = nullptr);
    [[nodiscard]] ArenaPoolConfig const& config() const noexcept { return mConfig; }
    [[nodiscard]] std::vector<ArenaSlot> snapshot() const;

    // nowMs is from a nonnegative monotonic clock (the same clock is used for all TTL calls).
    // Matching unexpired clean IdleCached slots go directly to Active; Empty slots go to Building.
    [[nodiscard]] std::optional<SlotAllocation> allocate(
        std::string_view templateId,
        std::string_view roomId,
        int sizeX,
        int sizeY,
        int sizeZ,
        std::int64_t nowMs,
        std::string* outError = nullptr,
        bool allowCached = true
    );
    static constexpr int kEditSlotId = 2147483647;
    [[nodiscard]] bool reserveEdit(ArenaSlot slot, std::string* outError = nullptr);
    [[nodiscard]] bool markEditWritable(int slotId, std::string* outError = nullptr);
    [[nodiscard]] bool forgetUnwrittenEdit(int slotId, std::string* outError = nullptr);
    [[nodiscard]] bool activate(int slotId, std::string_view roomId, std::string* outError = nullptr);
    [[nodiscard]] bool markDirty(int slotId, std::string_view roomId, std::string* outError = nullptr);
    // fullyRestored must include entities, inventory and dirty blocks. False forces a full cleanup.
    [[nodiscard]] bool finishRoom(
        int slotId,
        std::string_view roomId,
        std::int64_t nowMs,
        bool fullyRestored,
        std::string* outError = nullptr
    );
    [[nodiscard]] std::vector<ArenaSlot> expiredCached(std::int64_t nowMs) const;
    [[nodiscard]] std::optional<ArenaSlot> oldestCached() const;
    [[nodiscard]] bool beginCleaning(int slotId, std::string* outError = nullptr);
    // Persist all matching idle slots in one transition before their SGPK source is deleted.
    // nullopt leaves the pool unchanged; a successful empty result means there was nothing to retire.
    [[nodiscard]] std::optional<std::vector<ArenaSlot>> beginCleaningCachedForTemplate(
        std::string_view templateId, std::string* outError = nullptr
    );
    [[nodiscard]] bool completeCleaning(int slotId, std::string* outError = nullptr);

private:
    [[nodiscard]] std::optional<std::size_t> findSlot(int slotId) const;
    [[nodiscard]] bool cacheIsFresh(ArenaSlot const& slot, std::int64_t nowMs) const noexcept;
    [[nodiscard]] bool commit(std::vector<ArenaSlot> proposed, std::string* outError);

    ArenaPoolConfig         mConfig;
    SlotLedger              mLedger;
    Location                mLobbySpawn;
    std::optional<ArenaBounds> mLobbyBounds;
    mutable std::mutex      mMutex;
    bool                    mInitialized{};
    std::vector<ArenaSlot>  mLayout;
    std::vector<ArenaSlot>  mSlots;
    std::unordered_set<int> mRecoveryIds;
};

} // namespace gamemod_tacz
