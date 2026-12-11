#include "arena/SlotPool.h"

#include "arena/TemplateTypes.h"
#include "storage/JsonStorage.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace gamemod_tacz {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr int kMinSlotGap = 600;
constexpr int kMinLobbyDistance = 3000;

bool fail(std::string* outError, std::string message) {
    if (outError != nullptr) {
        *outError = std::move(message);
    }
    return false;
}

void clearError(std::string* outError) {
    if (outError != nullptr) {
        outError->clear();
    }
}

bool validExtent(int origin, int size) noexcept {
    return size > 0 && static_cast<std::int64_t>(origin) + size - 1 <= (std::numeric_limits<int>::max)();
}

ArenaSlot emptySlot(int id, int x, int y, int z, int dimension) {
    ArenaSlot slot;
    slot.slotId = id;
    slot.originX = x;
    slot.originY = y;
    slot.originZ = z;
    slot.dimensionId = dimension;
    return slot;
}

std::string_view stateCode(SlotState state) {
    switch (state) {
    case SlotState::Empty: return "Empty";
    case SlotState::Building: return "Building";
    case SlotState::Active: return "Active";
    case SlotState::IdleCached: return "IdleCached";
    case SlotState::Cleaning: return "Cleaning";
    case SlotState::DirtyRecovery: return "DirtyRecovery";
    }
    throw std::invalid_argument("unknown slot state");
}

SlotState parseState(std::string_view code) {
    constexpr SlotState states[]{SlotState::Empty, SlotState::Building, SlotState::Active,
                                  SlotState::IdleCached, SlotState::Cleaning, SlotState::DirtyRecovery};
    for (auto const state : states) {
        if (stateCode(state) == code) {
            return state;
        }
    }
    throw std::invalid_argument("unknown slot ledger state: " + std::string(code));
}

void validateSlot(ArenaSlot const& slot) {
    if (slot.slotId < 0 || slot.idleSinceMs < 0) {
        throw std::invalid_argument("invalid slot ledger ID or timestamp");
    }
    if (slot.state == SlotState::Empty) {
        if (slot.dirty || !slot.roomId.empty() || !slot.templateId.empty() || slot.idleSinceMs != 0
            || slot.sizeX != 0 || slot.sizeY != 0 || slot.sizeZ != 0) {
            throw std::invalid_argument("Empty slot ledger record still contains live state");
        }
        return;
    }
    if (!arena_detail::isTemplateId(slot.templateId) || !validExtent(slot.originX, slot.sizeX)
        || !validExtent(slot.originY, slot.sizeY) || !validExtent(slot.originZ, slot.sizeZ)) {
        throw std::invalid_argument("non-Empty slot ledger record has an invalid template ID or extent");
    }
    bool const hasRoom = slot.state == SlotState::Building || slot.state == SlotState::Active;
    if (hasRoom == slot.roomId.empty() || (slot.state != SlotState::IdleCached && slot.idleSinceMs != 0)
        || (slot.state == SlotState::IdleCached && slot.dirty)) {
        throw std::invalid_argument("slot ledger room, dirty marker or idle time conflicts with the slot state");
    }
}

Json slotToJson(ArenaSlot const& slot) {
    validateSlot(slot);
    return {{"slotId", slot.slotId}, {"originX", slot.originX}, {"originY", slot.originY}, {"originZ", slot.originZ},
            {"dimensionId", slot.dimensionId}, {"state", stateCode(slot.state)}, {"templateId", slot.templateId},
            {"roomId", slot.roomId}, {"sizeX", slot.sizeX}, {"sizeY", slot.sizeY}, {"sizeZ", slot.sizeZ},
            {"idleSinceMs", slot.idleSinceMs}, {"dirty", slot.dirty}};
}

ArenaSlot slotFromJson(Json const& j) {
    using arena_detail::readInt;
    ArenaSlot slot = emptySlot(readInt(j.at("slotId")), readInt(j.at("originX")), readInt(j.at("originY")),
                               readInt(j.at("originZ")), readInt(j.at("dimensionId")));
    slot.state = parseState(j.at("state").get<std::string>());
    j.at("templateId").get_to(slot.templateId);
    j.at("roomId").get_to(slot.roomId);
    slot.sizeX = readInt(j.at("sizeX"));
    slot.sizeY = readInt(j.at("sizeY"));
    slot.sizeZ = readInt(j.at("sizeZ"));
    auto const& idle = j.at("idleSinceMs");
    if (!idle.is_number_integer() || (idle.is_number_unsigned()
        && idle.get<std::uint64_t>() > static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()))) {
        throw std::invalid_argument("slot ledger idle time must be a nonnegative int64");
    }
    idle.get_to(slot.idleSinceMs);
    j.at("dirty").get_to(slot.dirty);
    validateSlot(slot);
    return slot;
}

std::vector<ArenaSlot> makeLayout(ArenaPoolConfig const& cfg, Location spawn, std::optional<ArenaBounds> lobby) {
    if (cfg.maxSlots <= 0 || cfg.maxTemplateSpan <= 0 || cfg.cachedReuseTtl.count() < 0
        || cfg.cachedReuseTtl.count() > (std::numeric_limits<std::int64_t>::max)() / 1000
        || !std::isfinite(spawn.x) || !std::isfinite(spawn.z)) {
        throw std::invalid_argument("invalid arena pool size, span, cache TTL or lobby spawn");
    }
    if (lobby && lobby->enabled && lobby->dimension == cfg.dimensionId) {
        if (!std::isfinite(lobby->minX) || !std::isfinite(lobby->maxX)
            || !std::isfinite(lobby->minZ) || !std::isfinite(lobby->maxZ)) {
            throw std::invalid_argument("invalid arena pool lobby bounds");
        }
        lobby->normalize();
    } else {
        lobby.reset();
    }
    // Measure from both the lobby spawn and the protected lobby box (where supplied), ignoring Y.
    double const lobbyMinX = lobby ? (std::min)(spawn.x, lobby->minX) : spawn.x;
    double const lobbyMaxX = lobby ? (std::max)(spawn.x, lobby->maxX) : spawn.x;
    double const lobbyMinZ = lobby ? (std::min)(spawn.z, lobby->minZ) : spawn.z;
    double const lobbyMaxZ = lobby ? (std::max)(spawn.z, lobby->maxZ) : spawn.z;
    auto const pitch = static_cast<std::int64_t>(cfg.maxTemplateSpan) + cfg.slotSpacing;
    auto const origin = [](double lobbyCoord, int offset) {
        double const coordinate = std::floor(lobbyCoord) + offset;
        if (coordinate < (std::numeric_limits<int>::min)() || coordinate > (std::numeric_limits<int>::max)()) {
            throw std::invalid_argument("arena pool origin exceeds integer world coordinates");
        }
        return static_cast<std::int64_t>(coordinate);
    };
    auto const startX = origin(spawn.x, cfg.originOffsetX);
    auto const startZ = origin(spawn.z, cfg.originOffsetZ);
    // For negative offsets extend the grid away from the lobby instead of back towards it.
    auto const stepX = cfg.originOffsetX < 0 ? -pitch : pitch;
    auto const stepZ = cfg.originOffsetZ < 0 ? -pitch : pitch;
    int const cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(cfg.maxSlots))));
    int const rows = 1 + (cfg.maxSlots - 1) / cols;
    auto const checkRange = [&cfg](std::int64_t first, std::int64_t step, int extent) {
        auto const last = first + static_cast<std::int64_t>(extent - 1) * step;
        if ((std::min)(first, last) < (std::numeric_limits<int>::min)()
            || (std::max)(first, last) + cfg.maxTemplateSpan - 1 > (std::numeric_limits<int>::max)()) {
            throw std::invalid_argument("arena grid exceeds integer world coordinates");
        }
    };
    checkRange(startX, stepX, cols);
    checkRange(startZ, stepZ, rows);

    std::vector<ArenaSlot> slots;
    slots.reserve(static_cast<std::size_t>(cfg.maxSlots));
    for (int id = 0; id < cfg.maxSlots; ++id) {
        auto const x = static_cast<int>(startX + (id % cols) * stepX);
        auto const z = static_cast<int>(startZ + (id / cols) * stepZ);
        if (cfg.dimensionId == spawn.dimension || lobby) {
            auto const xGap = (std::max)({0.0, lobbyMinX - (static_cast<double>(x) + cfg.maxTemplateSpan), x - lobbyMaxX});
            auto const zGap = (std::max)({0.0, lobbyMinZ - (static_cast<double>(z) + cfg.maxTemplateSpan), z - lobbyMaxZ});
            if (std::hypot(xGap, zGap) < cfg.lobbyMinDistance) {
                throw std::invalid_argument("arena grid overlaps the lobby minimum exclusion distance");
            }
        }
        slots.push_back(emptySlot(id, x, cfg.baseY, z, cfg.dimensionId));
    }
    return slots;
}

} // namespace

RoomCodeAllocator::RoomCodeAllocator() : mRandom(std::random_device{}()) {}

RoomCodeAllocator& RoomCodeAllocator::server() {
    static RoomCodeAllocator codes;
    return codes;
}

std::optional<int> RoomCodeAllocator::allocate(std::string const& roomId) {
    std::lock_guard lock(mMutex);
    constexpr int count = kMaxCode - kMinCode + 1;
    if (roomId.empty() || mByRoom.contains(roomId) || mByCode.size() >= static_cast<std::size_t>(count)) {
        return std::nullopt;
    }
    int code = std::uniform_int_distribution<int>{kMinCode, kMaxCode}(mRandom);
    while (mByCode.contains(code)) {
        code = code == kMaxCode ? kMinCode : code + 1;
    }
    auto const entry = mByRoom.emplace(roomId, code).first;
    try {
        mByCode.emplace(code, roomId);
    } catch (...) {
        mByRoom.erase(entry);
        throw;
    }
    return code;
}

std::optional<int> RoomCodeAllocator::codeFor(std::string const& roomId) const {
    std::lock_guard lock(mMutex);
    auto const it = mByRoom.find(roomId);
    return it == mByRoom.end() ? std::nullopt : std::optional{it->second};
}

std::optional<std::string> RoomCodeAllocator::findRoom(int code) const {
    std::lock_guard lock(mMutex);
    auto const it = mByCode.find(code);
    return it == mByCode.end() ? std::nullopt : std::optional{it->second};
}

void RoomCodeAllocator::release(std::string const& roomId) {
    std::lock_guard lock(mMutex);
    if (auto const it = mByRoom.find(roomId); it != mByRoom.end()) {
        mByCode.erase(it->second);
        mByRoom.erase(it);
    }
}

SlotLedger::SlotLedger(fs::path path) : mPath(std::move(path)) {}

bool SlotLedger::save(std::span<ArenaSlot const> slots, std::string* outError) const {
    clearError(outError);
    try {
        Json entries = Json::array();
        std::unordered_set<int> seen;
        for (auto const& slot : slots) {
            if (!seen.insert(slot.slotId).second) {
                return fail(outError, "duplicate slot ID in slot ledger");
            }
            entries.push_back(slotToJson(slot));
        }
        return JsonStorage::writeJsonAtomic(mPath, {{"version", 1}, {"slots", std::move(entries)}}, outError);
    } catch (std::exception const& ex) {
        return fail(outError, ex.what());
    }
}

std::optional<std::vector<ArenaSlot>> SlotLedger::loadNonEmpty(std::string* outError) const {
    clearError(outError);
    try {
        if (fs::symlink_status(mPath).type() == fs::file_type::not_found) {
            return std::vector<ArenaSlot>{};
        }
        if (!fs::is_regular_file(mPath)) {
            throw std::invalid_argument("slot ledger path is not a regular file");
        }
        auto const document = JsonStorage::readJsonFile(mPath, outError);
        if (!document) {
            return std::nullopt;
        }
        auto const& entries = document->at("slots");
        if (arena_detail::readInt(document->at("version")) != 1 || !entries.is_array()) {
            throw std::invalid_argument("unsupported or malformed slot ledger");
        }
        std::unordered_set<int> seen;
        std::vector<ArenaSlot> recovery;
        for (auto const& entry : entries) {
            auto slot = slotFromJson(entry);
            if (!seen.insert(slot.slotId).second) {
                throw std::invalid_argument("duplicate slot ID in slot ledger");
            }
            if (slot.state != SlotState::Empty) {
                recovery.push_back(std::move(slot));
            }
        }
        return recovery;
    } catch (std::exception const& ex) {
        fail(outError, ex.what());
        return std::nullopt;
    }
}

SlotPool::SlotPool(ArenaPoolConfig config, fs::path ledgerPath, Location lobbySpawn, std::optional<ArenaBounds> lobbyBounds)
    : mConfig(config), mLedger(std::move(ledgerPath)), mLobbySpawn(lobbySpawn), mLobbyBounds(lobbyBounds) {
    mConfig.slotSpacing = (std::max)(mConfig.slotSpacing, kMinSlotGap);
    mConfig.lobbyMinDistance = (std::max)(mConfig.lobbyMinDistance, kMinLobbyDistance);
    // Ensure registry lifetime includes the destructor even when the pool has static storage.
    static_cast<void>(RoomCodeAllocator::server());
}

SlotPool::~SlotPool() {
    for (auto const& slot : mSlots) {
        if (!slot.roomId.empty()) {
            RoomCodeAllocator::server().release(slot.roomId);
        }
    }
}

std::optional<std::vector<ArenaSlot>> SlotPool::initialize(std::string* outError) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    try {
        if (mInitialized) {
            std::vector<ArenaSlot> recovery;
            for (auto const& slot : mSlots) {
                if (mRecoveryIds.contains(slot.slotId)) {
                    recovery.push_back(slot);
                }
            }
            return recovery;
        }
        auto layout = makeLayout(mConfig, mLobbySpawn, mLobbyBounds);
        auto recovery = mLedger.loadNonEmpty(outError);
        if (!recovery) {
            return std::nullopt;
        }
        auto proposed = layout;
        std::erase_if(*recovery, [](ArenaSlot const& slot) { return slot.slotId == kEditSlotId && !slot.dirty; });
        std::unordered_set<int> recoveryIds;
        for (auto& slot : *recovery) {
            slot.state = SlotState::DirtyRecovery;
            slot.dirty = true;
            slot.roomId.clear();
            slot.idleSinceMs = 0;
            recoveryIds.insert(slot.slotId);
            if (static_cast<std::size_t>(slot.slotId) < layout.size()) {
                proposed[static_cast<std::size_t>(slot.slotId)] = slot;
            } else {
                proposed.push_back(slot);
            }
        }
        if (!commit(std::move(proposed), outError)) {
            return std::nullopt;
        }
        mLayout.swap(layout);
        mRecoveryIds.swap(recoveryIds);
        mInitialized = true;
        return recovery;
    } catch (std::exception const& ex) {
        fail(outError, ex.what());
        return std::nullopt;
    }
}

std::vector<ArenaSlot> SlotPool::snapshot() const {
    std::lock_guard lock(mMutex);
    return mSlots;
}

std::optional<std::size_t> SlotPool::findSlot(int slotId) const {
    if (slotId < 0) {
        return std::nullopt;
    }
    auto const i = static_cast<std::size_t>(slotId);
    if (i < mLayout.size()) {
        return i;
    }
    for (auto index = mLayout.size(); index < mSlots.size(); ++index) {
        if (mSlots[index].slotId == slotId) {
            return index;
        }
    }
    return std::nullopt;
}

bool SlotPool::cacheIsFresh(ArenaSlot const& slot, std::int64_t nowMs) const noexcept {
    return nowMs >= slot.idleSinceMs && nowMs - slot.idleSinceMs < mConfig.cachedReuseTtl.count() * 1000;
}

bool SlotPool::commit(std::vector<ArenaSlot> proposed, std::string* outError) {
    if (!mLedger.save(proposed, outError)) {
        return false;
    }
    mSlots.swap(proposed);
    return true;
}

std::optional<SlotAllocation> SlotPool::allocate(
    std::string_view templateId, std::string_view roomId, int sizeX, int sizeY, int sizeZ,
    std::int64_t nowMs, std::string* outError, bool allowCached
) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    if (!mInitialized || !mRecoveryIds.empty()) {
        fail(outError, "arena pool must be initialized and all recovery slots cleaned before allocation");
        return std::nullopt;
    }
    if (!arena_detail::isTemplateId(templateId) || roomId.empty() || nowMs < 0 || sizeX <= 0 || sizeZ <= 0
        || sizeX > mConfig.maxTemplateSpan || sizeZ > mConfig.maxTemplateSpan || !validExtent(mConfig.baseY, sizeY)) {
        fail(outError, "invalid arena allocation metadata, timestamp or template dimensions");
        return std::nullopt;
    }
    std::optional<std::size_t> empty;
    std::optional<std::size_t> cached;
    for (std::size_t i = 0; i < mSlots.size(); ++i) {
        auto const& slot = mSlots[i];
        if (slot.slotId == kEditSlotId) continue;
        if (slot.state == SlotState::Empty && !empty) {
            empty = i;
        } else if (allowCached && slot.state == SlotState::IdleCached && !slot.dirty && slot.templateId == templateId
                   && slot.sizeX == sizeX && slot.sizeY == sizeY && slot.sizeZ == sizeZ && cacheIsFresh(slot, nowMs)) {
            cached = i;
            break;
        }
    }
    auto const selected = cached ? cached : empty;
    if (!selected) {
        fail(outError, "no arena slot available; clean an idle slot or wait for active rooms to finish");
        return std::nullopt;
    }
    auto proposed = mSlots;
    auto& slot = proposed[*selected];
    slot.state = cached ? SlotState::Active : SlotState::Building;
    slot.roomId = roomId;
    slot.templateId = templateId;
    slot.sizeX = sizeX;
    slot.sizeY = sizeY;
    slot.sizeZ = sizeZ;
    slot.idleSinceMs = 0;
    SlotAllocation allocation{slot, 0, cached.has_value()};
    auto& codes = RoomCodeAllocator::server();
    auto const code = codes.allocate(allocation.slot.roomId);
    if (!code) {
        fail(outError, "room ID already exists or all six-digit codes are in use");
        return std::nullopt;
    }
    if (!commit(std::move(proposed), outError)) {
        codes.release(allocation.slot.roomId);
        return std::nullopt;
    }
    allocation.roomCode = *code;
    return allocation;
}

bool SlotPool::activate(int slotId, std::string_view roomId, std::string* outError) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    auto const index = findSlot(slotId);
    if (!index || mSlots[*index].state != SlotState::Building || mSlots[*index].roomId != roomId) {
        return fail(outError, "only the occupying room can activate a Building slot");
    }
    auto proposed = mSlots;
    proposed[*index].state = SlotState::Active;
    return commit(std::move(proposed), outError);
}

bool SlotPool::markDirty(int slotId, std::string_view roomId, std::string* outError) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    auto const index = findSlot(slotId);
    if (!index || mSlots[*index].state != SlotState::Active || mSlots[*index].roomId != roomId) {
        return fail(outError, "only the occupying room can mark an Active slot dirty");
    }
    if (mSlots[*index].dirty) {
        return true;
    }
    auto proposed = mSlots;
    proposed[*index].dirty = true;
    return commit(std::move(proposed), outError);
}

bool SlotPool::finishRoom(int slotId, std::string_view roomId, std::int64_t nowMs, bool fullyRestored, std::string* outError) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    auto const index = findSlot(slotId);
    if (!index || (mSlots[*index].state != SlotState::Active && mSlots[*index].state != SlotState::Building)
        || mSlots[*index].roomId != roomId || nowMs < 0) {
        return fail(outError, "invalid arena room or timestamp for slot release");
    }
    auto proposed = mSlots;
    auto& slot = proposed[*index];
    auto const releasedRoom = std::move(slot.roomId);
    slot.roomId.clear();
    bool const cache = slot.state == SlotState::Active && fullyRestored && mConfig.cleanupPolicy == CleanupPolicy::CachedReuse
        && mConfig.cachedReuseTtl.count() > 0;
    slot.state = cache ? SlotState::IdleCached : SlotState::Cleaning;
    slot.idleSinceMs = cache ? nowMs : 0;
    slot.dirty = !fullyRestored;
    if (!commit(std::move(proposed), outError)) {
        return false;
    }
    RoomCodeAllocator::server().release(releasedRoom);
    return true;
}

std::vector<ArenaSlot> SlotPool::expiredCached(std::int64_t nowMs) const {
    std::lock_guard lock(mMutex);
    std::vector<ArenaSlot> expired;
    for (auto const& slot : mSlots) {
        if (slot.state == SlotState::IdleCached && nowMs >= slot.idleSinceMs && !cacheIsFresh(slot, nowMs)) {
            expired.push_back(slot);
        }
    }
    return expired;
}

std::optional<ArenaSlot> SlotPool::oldestCached() const {
    std::lock_guard lock(mMutex);
    ArenaSlot const* oldest = nullptr;
    for (auto const& slot : mSlots) {
        if (slot.state == SlotState::IdleCached && (oldest == nullptr || slot.idleSinceMs < oldest->idleSinceMs)) {
            oldest = &slot;
        }
    }
    return oldest == nullptr ? std::nullopt : std::optional{*oldest};
}

bool SlotPool::reserveEdit(ArenaSlot slot, std::string* outError) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    if (!mInitialized || !mRecoveryIds.empty() || slot.slotId != kEditSlotId
        || findSlot(slot.slotId) || slot.state != SlotState::Building || slot.roomId.empty()) {
        return fail(outError, "edit area is occupied or slot pool recovery is pending");
    }
    auto proposed = mSlots;
    proposed.push_back(std::move(slot));
    return commit(std::move(proposed), outError);
}

bool SlotPool::markEditWritable(int slotId, std::string* outError) {
    std::lock_guard lock(mMutex);
    auto const index = findSlot(slotId);
    if (slotId != kEditSlotId || !index || mSlots[*index].state != SlotState::Building) return fail(outError, "invalid edit reservation");
    auto proposed = mSlots;
    proposed[*index].dirty = true;
    return commit(std::move(proposed), outError);
}

bool SlotPool::forgetUnwrittenEdit(int slotId, std::string* outError) {
    std::lock_guard lock(mMutex);
    auto const index = findSlot(slotId);
    if (slotId != kEditSlotId || !index || mSlots[*index].dirty) return fail(outError, "edit reservation may already have changed the world");
    auto proposed = mSlots;
    proposed.erase(proposed.begin() + static_cast<std::ptrdiff_t>(*index));
    return commit(std::move(proposed), outError);
}

bool SlotPool::beginCleaning(int slotId, std::string* outError) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    auto const index = findSlot(slotId);
    if (!index || (mSlots[*index].state != SlotState::IdleCached && mSlots[*index].state != SlotState::DirtyRecovery)) {
        return fail(outError, "only IdleCached or DirtyRecovery slots can begin cleanup");
    }
    auto proposed = mSlots;
    proposed[*index].state = SlotState::Cleaning;
    proposed[*index].idleSinceMs = 0;
    return commit(std::move(proposed), outError);
}

std::optional<std::vector<ArenaSlot>> SlotPool::beginCleaningCachedForTemplate(
    std::string_view templateId, std::string* outError
) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    if (!mInitialized) {
        fail(outError, "arena pool must be initialized before retiring cached slots");
        return std::nullopt;
    }
    auto proposed = mSlots;
    auto const key = detail::toAsciiLower(templateId);
    std::vector<ArenaSlot> cleaning;
    for (auto& slot : proposed) {
        if (slot.slotId == kEditSlotId || slot.state != SlotState::IdleCached
            || detail::toAsciiLower(slot.templateId) != key) continue;
        slot.state = SlotState::Cleaning;
        slot.idleSinceMs = 0;
        cleaning.push_back(slot);
    }
    if (!cleaning.empty() && !commit(std::move(proposed), outError)) return std::nullopt;
    return cleaning;
}

bool SlotPool::completeCleaning(int slotId, std::string* outError) {
    clearError(outError);
    std::lock_guard lock(mMutex);
    auto const index = findSlot(slotId);
    if (!index || mSlots[*index].state != SlotState::Cleaning) {
        return fail(outError, "only Cleaning slots can return to Empty");
    }
    auto proposed = mSlots;
    if (*index < mLayout.size()) {
        proposed[*index] = mLayout[*index];
    } else {
        proposed.erase(proposed.begin() + static_cast<std::ptrdiff_t>(*index));
    }
    if (!commit(std::move(proposed), outError)) {
        return false;
    }
    mRecoveryIds.erase(slotId);
    return true;
}

} // namespace gamemod_tacz
