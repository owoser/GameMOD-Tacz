#include "arena/MapTaskQueue.h"

#include "arena/SgpkTemplateCodec.h"
#include "core/Logger.h"
#include "mc/dataloadhelper/DataLoadHelper.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/network/MinecraftPackets.h"
#include "mc/network/packet/BlockActorDataPacket.h"
#include "mc/network/packet/UpdateBlockPacket.h"
#include "mc/platform/UUID.h"
#include "mc/world/Container.h"
#include "mc/world/DataDrivenBlockContainer.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ChunkPos.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockChangeContext.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/component/ContainerBlockActorComponent.h"
#include "mc/world/level/block/actor/component/IVanillaMainBlockActorComponent.h"
#include "mc/world/level/chunk/LevelChunk.h"
#include "mc/world/level/chunk/SubChunk.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/ticking/TickingAreasManager.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace gamemod_tacz {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int kTile = kArenaMacroTileSize;
constexpr auto kLeaseTimeout = std::chrono::seconds(20);

enum class JobKind { Place, Clear, FullClear, Restore };
enum class Work { Place, SparseClear, FullClear, Restore, RebuildClear };
enum class Result { More, Waiting, Done };

struct Decode {
    std::string id;
    std::filesystem::path path;
    std::shared_ptr<CompactBuildPlan const> plan;
    std::string error;
    std::atomic<bool> cancelled{};
    std::atomic<bool> ready{};
};

struct Job {
    MapTaskQueue::TaskId id{};
    JobKind kind{};
    Work work{};
    ArenaSlot slot;
    MapTaskQueue::Completion completion;
    std::shared_ptr<Decode> decode;
    DirtyBlockRestorePlan dirty;
    std::vector<TemplateBlockPos> additionalContainers;
    std::vector<Block const*> palette;
    // Cursors are retained at a cell/entry boundary across ticks.
    std::size_t tile{};
    std::size_t index{};
    int pass{};
    int tx{};
    int tz{};
    int chunkX{};
    int chunkY{};
    int chunkZ{};
    bool scanningSubChunk{};
    bool cancelled{};
    bool initialized{};
    bool preflightDone{};
    std::shared_ptr<bool> editWorldMayBeModified;
    std::function<bool()> armEditCleanup;

    CompactBuildPlan const& plan() const { return *decode->plan; }
};

MacroTileCoord tileOf(TemplateBlockPos p) { return {p.x / kTile, p.z / kTile, p.y / kTile}; }
MacroTileCoord tileOf(DirtyBlockSnapshot const& p) { return tileOf(p.templatePos); }
bool sameColumn(MacroTileCoord a, MacroTileCoord b) { return a.tx == b.tx && a.tz == b.tz; }

BlockPos worldPos(ArenaSlot const& slot, int x, int y, int z) {
    return {slot.originX + x, slot.originY + y, slot.originZ + z};
}

struct Column {
    BlockPos lo;
    BlockPos hi;
};

Column columnAt(ArenaSlot const& slot, int tx, int tz) {
    int const x = tx * kTile;
    int const z = tz * kTile;
    return {worldPos(slot, x, 0, z),
            worldPos(slot, x + std::min(kTile, slot.sizeX - x) - 1, slot.sizeY - 1,
                     z + std::min(kTile, slot.sizeZ - z) - 1)};
}

bool hasTrackingPlayer(Dimension const& dimension, Column const& column) {
    bool found = false;
    auto const visit = [&](Player& player) {
        if (player.isSimulatedPlayer()) return true;
        auto const& p = player.getPosition();
        // Leave a one-chunk margin. sendPacketForPosition performs the authoritative tracking test.
        auto const radius = (static_cast<double>(player.mChunkRadius) + 1.0) * 16.0;
        found = p.x >= column.lo.x - radius && p.x <= column.hi.x + radius
             && p.z >= column.lo.z - radius && p.z <= column.hi.z + radius;
        return !found;
    };
    dimension.forEachPlayer(visit);
    return found;
}

Bounds makeBounds(Column const& c) {
    // TickingAreasManager::addTransientScopedArea expects flattened chunk coordinates (ChunkPos, y=0).
    // Include a 1-chunk border (max 7x7 = 49 chunks for a 64x64 macro tile, well under BDS's 100-chunk cap)
    // so BlockSource::areChunksFullyLoaded and neighbor-dependent block/lighting updates always succeed.
    int const minCx = (c.lo.x >> 4) - 1;
    int const maxCx = (c.hi.x >> 4) + 1;
    int const minCz = (c.lo.z >> 4) - 1;
    int const maxCz = (c.hi.z >> 4) + 1;
    int const sx    = maxCx - minCx + 1;
    int const sz    = maxCz - minCz + 1;
    Bounds    bounds{};
    bounds.mMin    = Pos{minCx, 0, minCz};
    bounds.mMax    = Pos{maxCx, 0, maxCz};
    bounds.mDim    = Pos{sx, 1, sz};
    bounds.mArea   = sx * sz;
    bounds.mVolume = sx * sz;
    bounds.mSide   = (std::max)(sx, sz);
    return bounds;
}

int parseInt(std::string const& value) {
    int result{};
    auto const [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size()) throw std::runtime_error("invalid SGPK state value");
    return result;
}

Block const* resolveBlock(sgpk::PaletteItem const& item, Block const& air) {
    CompoundTag states;
    for (auto const& state : item.states) {
        switch (state.type) {
        case 1: {
            int const n = parseInt(state.value);
            if (n < -128 || n > 255) throw std::runtime_error("SGPK byte state outside the byte range");
            states.putByte(state.key, static_cast<unsigned char>(n));
            break;
        }
        case 3: states.putInt(state.key, parseInt(state.value)); break;
        case 8: states.putString(state.key, state.value); break;
        default: throw std::runtime_error("unsupported SGPK block state type");
        }
    }
    auto const name = item.name.contains(':') ? item.name : "minecraft:" + item.name;
    auto const& serialization = air.mSerializationId.get();
    CompoundTag nbt;
    nbt.putString("name", name);
    nbt.putCompound("states", states);
    if (serialization.contains("version", Tag::Type::Int)) {
        nbt.putInt("version", static_cast<int>(serialization.at("version")));
    }
    auto const result = states.empty() ? Block::tryGetFromRegistry(HashedString{name}) : Block::tryGetFromRegistry(nbt);
    if (!result || result->getTypeName() != name) throw std::runtime_error("unresolved SGPK palette state: " + name);
    // Registry lookups may fall back to a default state on invalid inputs; never place a silent substitute.
    if (!states.empty()) {
        auto const& actual = result->mSerializationId.get().at("states").get<CompoundTag>();
        for (auto const& [key, value] : states) {
            if (!actual.contains(key) || !actual.at(key).get().equals(value.get())) {
                throw std::runtime_error("SGPK block state did not round-trip: " + name + "/" + key);
            }
        }
    }
    return &*result;
}

class ArenaDataLoadHelper final : public DataLoadHelper {
public:
    Vec3 loadPosition(Vec3 const& p) override { return p; }
    BlockPos loadBlockPosition(BlockPos const& p) override { return p; }
    BlockPos loadBlockPositionOffset(BlockPos const& p) override { return p; }
    float loadRotationDegreesX(float x) override { return x; }
    float loadRotationDegreesY(float y) override { return y; }
    float loadRotationRadiansX(float x) override { return x; }
    float loadRotationRadiansY(float y) override { return y; }
    uchar loadFacingID(uchar facing) override { return facing; }
    Vec3 loadDirection(Vec3 const& dir) override { return dir; }
    Direction::Type loadDirection(Direction::Type dir) override { return dir; }
    Rotation loadRotation(Rotation rotation) override { return rotation; }
    Mirror loadMirror(Mirror mirror) override { return mirror; }
    ActorUniqueID loadActorUniqueID(ActorUniqueID id) override { return id; }
    ActorUniqueID loadOwnerID(ActorUniqueID id) override { return id; }
    InternalComponentRegistry::ComponentInfo const* loadActorInternalComponentInfo(
        std::unordered_map<HashedString, InternalComponentRegistry::ComponentInfo> const& registry,
        std::string const& name
    ) override {
        auto const it = registry.find(HashedString{name});
        return it == registry.end() ? nullptr : &it->second;
    }
    DataLoadHelperType getType() const override { return DataLoadHelperType::Default; }
    bool shouldResetTime() override { return false; }
};

void emptyContainer(BlockSource& source, BlockPos const& pos) {
    auto* actor = source.getBlockEntity(pos);
    auto* component = actor ? actor->_getMainComponent() : nullptr;
    auto* container = component ? component->getContainer() : nullptr;
    if (!container && actor && actor->mContainer.get()) container = actor->mContainer->mContainer.get();
    if (!container) return;
    int const size = container->getContainerSize();
    for (int slot = 0; slot < size; ++slot) {
        int const count = container->getItem(slot).mCount;
        if (count > 0) container->removeItem(slot, count);
    }
}

void syncBlock(BlockSource& source, BlockPos const& pos, Block const& block, unsigned layer) {
    auto packet = MinecraftPackets::createPacket(MinecraftPacketIds::UpdateBlock);
    auto& update = static_cast<UpdateBlockPacket&>(*packet);
    update.mPos = pos;
    update.mLayer = layer;
    update.mUpdateFlags = static_cast<uchar>(2); // Network update without neighbor notifications.
    update.mRuntimeId = block.mNetworkId;
    source.getDimension().sendPacketForPosition(pos, update, nullptr);
}

void setPrimary(BlockSource& source, BlockPos const& pos, Block const& block, bool sync, bool containerDrained = false) {
    if (source.getBlock(pos) == block) return;
    // Also protects a container that was added or replaced during the match.
    if (!containerDrained) emptyContainer(source, pos);
    if (!source.setBlock(pos, block, 0, nullptr, nullptr, BlockChangeContext{}) && !(source.getBlock(pos) == block)) {
        throw std::runtime_error("arena primary block write failed");
    }
    if (sync) syncBlock(source, pos, block, 0);
}

void setLiquid(BlockSource& source, BlockPos const& pos, Block const& block, bool sync) {
    if (source.getExtraBlock(pos) == block) return;
    if (!source.setExtraBlockSimple(pos, block) && !(source.getExtraBlock(pos) == block)) {
        throw std::runtime_error("arena extra-layer write failed");
    }
    if (sync) syncBlock(source, pos, block, 1);
}

void clearCell(BlockSource& source, BlockPos const& pos, Block const& air, bool sync) {
    bool const hasBlock = !source.getBlock(pos).isAir();
    if (hasBlock) emptyContainer(source, pos);
    if (!source.getExtraBlock(pos).isAir()) setLiquid(source, pos, air, sync);
    if (hasBlock) setPrimary(source, pos, air, sync, true);
}

void loadActor(
    BlockSource& source, ArenaSlot const& slot, BlockPos const& pos, Block const* expectedBlock,
    std::vector<std::uint8_t> const& raw, bool sync
) {
    ChunkPos const chunkPos{pos};
    auto* chunk = source.getChunk(chunkPos);
    if (!chunk) {
        throw std::runtime_error(std::format("arena block actor chunk missing at world ({}, {}, {}), chunk ({}, {})",
            pos.x, pos.y, pos.z, chunkPos.x, chunkPos.z));
    }
    std::string nbtId = "<missing>";
    auto const warn = [&](std::string_view reason) {
        logger().warn("Skipping arena block actor at template ({}, {}, {}), world ({}, {}, {}), block {}, NBT id {}: {}",
            pos.x - slot.originX, pos.y - slot.originY, pos.z - slot.originZ,
            pos.x, pos.y, pos.z, (expectedBlock ? *expectedBlock : source.getBlock(pos)).getTypeName(), nbtId, reason);
    };
    try {
        auto nbt = CompoundTag::fromBinaryNbt({reinterpret_cast<char const*>(raw.data()), raw.size()}, true);
        if (!nbt) { warn("invalid NBT"); return; }
        if (nbt->contains("id", Tag::Type::String)) nbtId = static_cast<std::string const&>(nbt->at("id").get<StringTag>());
        auto* actor = source.getBlockEntity(pos);
        if (!actor && expectedBlock && !(source.getBlock(pos) == *expectedBlock)) {
            // Neighbor-dependent blocks can pop off between the primary and actor passes.
            setPrimary(source, pos, *expectedBlock, sync, true);
            actor = source.getBlockEntity(pos);
        }
        auto const& block = source.getBlock(pos);
        if (expectedBlock && !(block == *expectedBlock)) { warn("primary block does not match the template"); return; }
        // Bedrock paired chests save absolute pair coordinates. Preserve their displacement, not the source region.
        auto translatePair = [&](char const* axis, char const* pair, int destination, int start, int size) {
            if (!nbt->contains(axis, Tag::Type::Int) || !nbt->contains(pair, Tag::Type::Int)) return false;
            auto const coordinate = static_cast<std::int64_t>(static_cast<int>(nbt->at(pair)))
                - static_cast<int>(nbt->at(axis)) + destination;
            if (coordinate < start || coordinate >= static_cast<std::int64_t>(start) + size) return false;
            nbt->putInt(pair, static_cast<int>(coordinate));
            return true;
        };
        if (nbt->contains("pairx") || nbt->contains("pairz")) {
            if (!translatePair("x", "pairx", pos.x, slot.originX, slot.sizeX)
                || !translatePair("z", "pairz", pos.z, slot.originZ, slot.sizeZ)) {
                nbt->erase("pairx");
                nbt->erase("pairz");
                nbt->erase("pairlead");
            }
        }
        nbt->putInt("x", pos.x);
        nbt->putInt("y", pos.y);
        nbt->putInt("z", pos.z);
        ArenaDataLoadHelper helper;
        if (!actor) {
            auto created = BlockActor::loadStatic(block.getBlockType(), pos, source.getILevel(), *nbt, helper);
            if (!created) { warn("could not recreate block actor"); return; }
            chunk->_placeBlockEntity(std::move(created));
            actor = source.getBlockEntity(pos);
            if (!actor) { warn("could not place block actor"); return; }
        }
        // Virtual load (not the base-class $load thunk) restores derived state such as sign text.
        actor->load(source.getILevel(), *nbt, helper);
        source.fireBlockEntityChanged(*actor);
        if (sync) actor->refresh(source);
    } catch (std::exception const& ex) {
        warn(ex.what());
    } catch (...) {
        warn("unknown block actor/NBT error");
    }
}

auto const* findTemplateTile(CompactBuildPlan const& plan, TemplateBlockPos relative) {
    auto const coordinate = tileOf(relative);
    auto const it = std::ranges::lower_bound(plan.macroTiles, coordinate, {}, &MacroTilePlan::coord);
    return it != plan.macroTiles.end() && it->coord == coordinate ? &*it : nullptr;
}

template <class Entry>
Entry const* findEntry(std::vector<Entry> const& entries, TemplateBlockPos position) {
    // The codec sorts macro tiles, but auxiliary entries preserve SGPK input order.
    auto const it = std::ranges::find(entries, position, [](Entry const& v) {
        return TemplateBlockPos{v.dx, v.dy, v.dz};
    });
    return it != entries.end() ? &*it : nullptr;
}

} // namespace

struct MapTaskQueue::Impl {
    explicit Impl(std::size_t capacity) : cache(capacity), worker([this](std::stop_token stop) { decodeLoop(stop); }) {}

    TemplatePlanCache cache;
    std::mutex mutex;
    std::condition_variable_any wake;
    std::deque<std::shared_ptr<Decode>> buildDecodes;
    std::deque<std::shared_ptr<Decode>> clearDecodes;
    std::deque<Job> builds;
    std::deque<Job> clears;
    std::optional<Job> active;
    std::shared_ptr<TickingAreasManager::ScopedContext> lease;
    Clock::time_point leaseStarted;
    MapTaskQueue::TaskId nextId{};
    std::optional<std::uint64_t> lastTick;
    double previousMspt{};
    bool shutdownFast{};
    bool stopping{};
    bool insideTick{};
    std::jthread worker; // joins before destroying the decode queues/cache

    void decodeLoop(std::stop_token stop) {
        while (!stop.stop_requested()) {
            std::shared_ptr<Decode> request;
            {
                std::unique_lock lock(mutex);
                if (!wake.wait(lock, stop, [&] { return !buildDecodes.empty() || !clearDecodes.empty(); })) return;
                auto& pending = buildDecodes.empty() ? clearDecodes : buildDecodes;
                request = std::move(pending.front());
                pending.pop_front();
            }
            if (!request->cancelled.load(std::memory_order_relaxed)) {
                try {
                    request->plan = cache.getOrLoad(request->id, request->path, &request->error);
                } catch (std::exception const& ex) {
                    request->error = ex.what();
                } catch (...) {
                    request->error = "unexpected SGPK decode failure";
                }
            }
            request->ready.store(true, std::memory_order_release);
        }
    }

    TaskId submit(
        JobKind kind, ArenaSlot slot, std::filesystem::path path, Completion completion,
        DirtyBlockRestorePlan dirty = {}, std::vector<TemplateBlockPos> containers = {}
    ) {
        if (stopping && kind != JobKind::FullClear) return 0;
        if (nextId == (std::numeric_limits<TaskId>::max)()) throw std::overflow_error("arena task IDs exhausted");
        auto const id = ++nextId;
        bool const build = kind == JobKind::Place || kind == JobKind::Restore;
        Job job;
        job.id = id;
        job.kind = kind;
        job.slot = std::move(slot);
        job.dirty = std::move(dirty);
        job.completion = std::move(completion);
        job.additionalContainers = std::move(containers);
        bool const requiresPlan = kind == JobKind::Place || kind == JobKind::Clear
            || (kind == JobKind::Restore && (job.dirty.fullRebuildRequired || std::ranges::any_of(job.dirty.blocks, [](auto const& saved) {
                    return !saved.originalLiquid || saved.blockEntityState == BlockEntitySnapshotState::Uncaptured;
                })));
        if (requiresPlan) {
            auto request = std::make_shared<Decode>();
            request->id = job.slot.templateId;
            request->path = std::move(path);
            {
                std::lock_guard lock(mutex);
                (build ? buildDecodes : clearDecodes).push_back(request);
            }
            wake.notify_one();
            job.decode = std::move(request);
        }
        (build ? builds : clears).push_back(std::move(job));
        return id;
    }

    static void cancelJob(Job& job) {
        job.cancelled = true;
        if (job.decode) job.decode->cancelled.store(true, std::memory_order_relaxed);
    }

    bool selectActive() {
        if (active) return true;
        auto const ready = [](Job const& j) {
            return j.cancelled || !j.decode || j.decode->ready.load(std::memory_order_acquire);
        };
        for (auto* pending : {&builds, &clears}) {
            auto const it = std::ranges::find_if(*pending, [&](Job const& candidate) {
                if (!ready(candidate)) return false;
                // Do not overtake a previously queued operation in the same slot.
                auto const earlierOnSlot = [&](Job const& other) {
                    return !other.cancelled && other.id < candidate.id && other.slot.slotId == candidate.slot.slotId;
                };
                return candidate.cancelled || (!std::ranges::any_of(builds, earlierOnSlot)
                                               && !std::ranges::any_of(clears, earlierOnSlot));
            });
            if (it == pending->end()) continue;
            active.emplace(std::move(*it));
            pending->erase(it);
            return true;
        }
        return false;
    }

    void finish(bool ok, std::string const& message) {
        lease.reset();
        auto callback = std::move(active->completion);
        active.reset();
        if (callback) {
            try {
                callback(ok, message);
            } catch (std::exception const& ex) {
                logger().error("Arena map task completion failed: {}", ex.what());
            } catch (...) {
                logger().error("Arena map task completion failed with an unknown exception");
            }
        }
    }

    static void prepare(Job& job, BlockSource& source) {
        auto const& slot = job.slot;
        auto const validSpan = [](int start, int size) {
            return size > 0 && static_cast<std::int64_t>(start) + size <= (std::numeric_limits<int>::max)();
        };
        if (!validSpan(slot.originX, slot.sizeX) || !validSpan(slot.originY, slot.sizeY)
            || !validSpan(slot.originZ, slot.sizeZ) || slot.originY < source.getMinHeight()
            || static_cast<std::int64_t>(slot.originY) + slot.sizeY > source.getMaxHeight()) {
            throw std::runtime_error("invalid arena slot dimensions or build height");
        }
        if (job.decode && !job.decode->plan) {
            throw std::runtime_error(job.decode->error.empty() ? "arena SGPK could not be loaded" : job.decode->error);
        }
        if (job.decode && (job.plan().sizeX != slot.sizeX || job.plan().sizeY != slot.sizeY || job.plan().sizeZ != slot.sizeZ)) {
            throw std::runtime_error("arena SGPK dimensions do not match the ledger slot");
        }
        switch (job.kind) {
        case JobKind::Place: job.work = Work::Place; break;
        case JobKind::Clear: job.work = Work::SparseClear; break;
        case JobKind::FullClear: job.work = Work::FullClear; break;
        case JobKind::Restore:
            job.work = job.dirty.fullRebuildRequired ? Work::RebuildClear : Work::Restore;
            for (auto const& saved : job.dirty.blocks) {
                auto const& p = saved.templatePos;
                if (!saved.originalBlock || saved.worldPos.dimension != slot.dimensionId
                    || p.x < 0 || p.x >= slot.sizeX || p.y < 0 || p.y >= slot.sizeY || p.z < 0 || p.z >= slot.sizeZ
                    || saved.worldPos.x != slot.originX + p.x || saved.worldPos.y != slot.originY + p.y
                    || saved.worldPos.z != slot.originZ + p.z) {
                    throw std::runtime_error("dirty snapshot is outside the owning arena slot");
                }
            }
            std::ranges::sort(job.dirty.blocks, {}, [](DirtyBlockSnapshot const& b) { return tileOf(b); });
            break;
        }
        std::ranges::sort(job.additionalContainers, {}, [](TemplateBlockPos p) { return tileOf(p); });
        for (auto const& p : job.additionalContainers) {
            if (p.x < 0 || p.x >= slot.sizeX || p.y < 0 || p.y >= slot.sizeY || p.z < 0 || p.z >= slot.sizeZ) {
                throw std::runtime_error("captured container index is outside the arena slot");
            }
        }
        job.initialized = true;
    }

    static bool preparePalette(Job& job, Block const& air, Clock::time_point deadline) {
        if (!job.decode || job.work == Work::SparseClear) return true;
        auto const& palette = job.plan().palette;
        while (job.palette.size() < palette.size() && Clock::now() < deadline) {
            auto const index = job.palette.size();
            job.palette.push_back(index ? resolveBlock(palette[index], air) : &air);
        }
        return job.palette.size() == palette.size();
    }

    bool requireLease(Level& level, BlockSource& source, Job const& job, Column const& column) {
        if (!lease) {
            auto& manager = level.getTickingAreasMgr();
            auto const name = "bedrockops_arena_" + std::to_string(job.id);
            // Construct directly from the returned prvalue; copying a ScopedContext would copy ownership.
            lease.reset(new TickingAreasManager::ScopedContext(manager.addTransientScopedArea(
                DimensionType{job.slot.dimensionId}, name, job.id, mce::UUID::random(), makeBounds(column)
            )));
            leaseStarted = Clock::now();
        }
        if (source.areChunksFullyLoaded(column.lo, column.hi)) return true;
        if (Clock::now() - leaseStarted >= kLeaseTimeout) throw std::runtime_error("arena macro tile chunk lease timed out");
        return false;
    }

    // Fully clear ledger bounds even if the original SGPK was removed or replaced. Clear containers
    // under the same column lease immediately before touching each primary layer.
    Result fullClear(Level& level, BlockSource& source, Job& job, Block const& air, Clock::time_point deadline) {
        auto const column = columnAt(job.slot, job.tx, job.tz);
        if (!requireLease(level, source, job, column)) return Result::Waiting;
        if (!job.scanningSubChunk) {
            job.chunkX = column.lo.x >> 4;
            job.chunkY = column.lo.y >> 4;
            job.chunkZ = column.lo.z >> 4;
            job.scanningSubChunk = true;
        }
        bool const sync = hasTrackingPlayer(source.getDimension(), column);
        while (job.chunkX <= (column.hi.x >> 4) && Clock::now() < deadline) {
            auto* chunk = source.getChunk(ChunkPos{job.chunkX, job.chunkZ});
            if (!chunk) throw std::runtime_error("arena chunk disappeared under its ticking-area lease");
            auto const& sections = chunk->mSubChunks.get();
            auto const index = job.chunkY - (chunk->mMin->y >> 4);
            bool const knownAir = index >= 0 && static_cast<std::size_t>(index) < sections.size()
                && sections[index].mAbsoluteIndex == job.chunkY && sections[index].mBlocksReadPtr[0]
                && sections[index].isUniform(air);
            if (!knownAir) {
                int const x = std::max(column.lo.x, job.chunkX * 16);
                int const y = std::max(column.lo.y, job.chunkY * 16);
                int const z = std::max(column.lo.z, job.chunkZ * 16);
                auto const sx = static_cast<std::size_t>(std::min(column.hi.x, job.chunkX * 16 + 15) - x + 1);
                auto const sy = static_cast<std::size_t>(std::min(column.hi.y, job.chunkY * 16 + 15) - y + 1);
                auto const sz = static_cast<std::size_t>(std::min(column.hi.z, job.chunkZ * 16 + 15) - z + 1);
                auto const count = sx * sy * sz;
                while (job.index < count && Clock::now() < deadline) {
                    auto const i = job.index++;
                    clearCell(source, {x + static_cast<int>(i / (sy * sz)), y + static_cast<int>(i / sz % sy),
                                       z + static_cast<int>(i % sz)}, air, sync);
                }
                if (job.index != count) return Result::More;
            }
            job.index = 0;
            if (++job.chunkY > (column.hi.y >> 4)) {
                job.chunkY = column.lo.y >> 4;
                if (++job.chunkZ > (column.hi.z >> 4)) {
                    job.chunkZ = column.lo.z >> 4;
                    ++job.chunkX;
                }
            }
        }
        if (job.chunkX <= (column.hi.x >> 4)) return Result::More;
        lease.reset();
        job.scanningSubChunk = false;
        if (++job.tz > (job.slot.sizeZ - 1) / kTile) {
            job.tz = 0;
            ++job.tx;
        }
        if (job.tx <= (job.slot.sizeX - 1) / kTile) return Result::More;
        if (job.work == Work::FullClear) return Result::Done;
        job.work = Work::Place;
        job.tx = job.tz = 0;
        return Result::More;
    }

    Result applyTile(Level& level, BlockSource& source, Job& job, Block const& air, Clock::time_point deadline) {
        auto const& tiles = job.plan().macroTiles;
        if (job.tile == tiles.size()) return Result::Done;
        auto const& tile = tiles[job.tile];
        auto const column = columnAt(job.slot, tile.coord.tx, tile.coord.tz);
        if (!requireLease(level, source, job, column)) return Result::Waiting;
        bool const placing = job.work == Work::Place;
        bool const sync = hasTrackingPlayer(source.getDimension(), column);
        auto const posOf = [&](auto const& p) { return worldPos(job.slot, p.dx, p.dy, p.dz); };
        auto const forEntries = [&](auto const& entries, auto const& apply) {
            while (job.index < entries.size() && Clock::now() < deadline) apply(entries[job.index++]);
            if (job.index != entries.size()) return false;
            job.index = 0;
            ++job.pass;
            return true;
        };
        auto const forContainers = [&](std::vector<TemplateBlockPos> const& indexes, auto project) {
            auto it = std::ranges::lower_bound(indexes, project(TemplateBlockPos{tile.coord.tx * kTile, 0, 0}), {}, project);
            auto const first = it;
            it += std::min<std::size_t>(job.index, static_cast<std::size_t>(indexes.end() - it));
            while (it != indexes.end() && project(*it) == project(*first) && it->x / kTile == tile.coord.tx
                   && Clock::now() < deadline) {
                if (tileOf(*it) == tile.coord) emptyContainer(source, worldPos(job.slot, it->x, it->y, it->z));
                ++it;
            }
            if (it != indexes.end() && it->x / kTile == tile.coord.tx && Clock::now() >= deadline) {
                job.index = static_cast<std::size_t>(it - first);
                return false;
            }
            job.index = 0;
            ++job.pass;
            return true;
        };
        if (placing) {
            if (job.pass == 0 && !forEntries(tile.blocks, [&](auto const& entry) {
                    setPrimary(source, posOf(entry), *job.palette.at(entry.paletteId), sync);
                })) return Result::More;
            if (job.pass == 1 && !forEntries(tile.liquids, [&](auto const& entry) {
                    setLiquid(source, posOf(entry), *job.palette.at(entry.paletteId), sync);
                })) return Result::More;
            if (job.pass == 2 && !forEntries(tile.blockEntities, [&](auto const& entry) {
                    // Primary entries are emitted in x/y/z order by the SGPK codec. Auxiliary entries are not.
                    auto const coords = [](auto const& p) { return std::tuple{p.dx, p.dy, p.dz}; };
                    auto const it = std::ranges::lower_bound(tile.blocks, coords(entry), {}, coords);
                    auto const* expected = it != tile.blocks.end() && coords(*it) == coords(entry)
                        ? job.palette.at(it->paletteId) : nullptr;
                    loadActor(source, job.slot, posOf(entry), expected, entry.nbt, sync);
                })) return Result::More;
        } else {
            auto const byX = [](TemplateBlockPos p) { return p.x / kTile; };
            if (job.pass == 0 && !forContainers(job.plan().containerRelPositions, byX)) return Result::More;
            if (job.pass == 1) {
                auto const it = std::ranges::lower_bound(job.additionalContainers, tile.coord, {},
                                                        [](TemplateBlockPos p) { return tileOf(p); });
                auto const end = std::ranges::upper_bound(it, job.additionalContainers.end(), tile.coord, {},
                                                         [](TemplateBlockPos p) { return tileOf(p); });
                auto const count = static_cast<std::size_t>(end - it);
                while (job.index < count && Clock::now() < deadline) {
                    auto const& p = it[job.index++];
                    emptyContainer(source, worldPos(job.slot, p.x, p.y, p.z));
                }
                if (job.index != count) return Result::More;
                job.index = 0;
                ++job.pass;
            }
            if (job.pass == 2 && !forEntries(tile.blocks, [&](auto const& entry) { clearCell(source, posOf(entry), air, sync); }))
                return Result::More;
            if (job.pass == 3 && !forEntries(tile.liquids, [&](auto const& entry) { clearCell(source, posOf(entry), air, sync); }))
                return Result::More;
            if (job.pass == 4 && !forEntries(tile.blockEntities, [&](auto const& entry) { clearCell(source, posOf(entry), air, sync); }))
                return Result::More;
        }
        job.pass = 0;
        if (++job.tile == tiles.size() || !sameColumn(tile.coord, tiles[job.tile].coord)) lease.reset();
        return job.tile == tiles.size() ? Result::Done : Result::More;
    }

    Result restore(Level& level, BlockSource& source, Job& job, Block const& air, Clock::time_point deadline) {
        auto const& blocks = job.dirty.blocks;
        if (job.tile == blocks.size()) return Result::Done;
        auto const coordinate = tileOf(blocks[job.tile]);
        auto const column = columnAt(job.slot, coordinate.tx, coordinate.tz);
        if (!requireLease(level, source, job, column)) return Result::Waiting;
        bool const sync = hasTrackingPlayer(source.getDimension(), column);
        auto const sameTile = [&](std::size_t i) { return i < blocks.size() && tileOf(blocks[i]) == coordinate; };
        while (job.pass < 3) {
            while (sameTile(job.tile + job.index) && Clock::now() < deadline) {
                auto const& saved = blocks[job.tile + job.index++];
                auto const relative = saved.templatePos;
                auto const pos = worldPos(job.slot, relative.x, relative.y, relative.z);
                auto const* original = job.decode ? findTemplateTile(job.plan(), relative) : nullptr;
                if (job.pass == 0) {
                    setPrimary(source, pos, *saved.originalBlock, sync);
                } else if (job.pass == 1) {
                    auto const* liquid = saved.originalLiquid ? nullptr : (original ? findEntry(original->liquids, relative) : nullptr);
                    auto const* block = saved.originalLiquid ? *saved.originalLiquid : (liquid ? job.palette.at(liquid->paletteId) : nullptr);
                    setLiquid(source, pos, block ? *block : air, sync);
                } else if (saved.blockEntityState == BlockEntitySnapshotState::Present) {
                    loadActor(source, job.slot, pos, saved.originalBlock, saved.blockEntityNbt, sync);
                } else if (auto const* entity = saved.blockEntityState == BlockEntitySnapshotState::Uncaptured && original
                               ? findEntry(original->blockEntities, relative) : nullptr) {
                    loadActor(source, job.slot, pos, saved.originalBlock, entity->nbt, sync);
                } else if (source.getBlockEntity(pos)) {
                    emptyContainer(source, pos);
                    auto* chunk = source.getChunk(ChunkPos{pos});
                    if (!chunk || !chunk->removeBlockEntity(pos)) throw std::runtime_error("arena block actor removal failed");
                    if (sync) {
                        syncBlock(source, pos, air, 0);
                        syncBlock(source, pos, *saved.originalBlock, 0);
                        syncBlock(source, pos, source.getExtraBlock(pos), 1);
                    }
                }
            }
            if (sameTile(job.tile + job.index)) return Result::More;
            if (++job.pass == 3) job.tile += job.index;
            job.index = 0;
        }
        job.pass = 0;
        if (job.tile == blocks.size() || !sameColumn(coordinate, tileOf(blocks[job.tile]))) lease.reset();
        return job.tile == blocks.size() ? Result::Done : Result::More;
    }

    Result verifyEditArea(Level& level, BlockSource& source, Job& job, Clock::time_point deadline) {
        auto const column = columnAt(job.slot, job.tx, job.tz);
        if (!requireLease(level, source, job, column)) return Result::Waiting;
        auto const sx = static_cast<std::size_t>(column.hi.x - column.lo.x + 1);
        auto const sy = static_cast<std::size_t>(column.hi.y - column.lo.y + 1);
        auto const sz = static_cast<std::size_t>(column.hi.z - column.lo.z + 1);
        auto const volume = sx * sy * sz;
        while (job.index < volume && Clock::now() < deadline) {
            auto const i = job.index++;
            BlockPos const pos{column.lo.x + static_cast<int>(i / (sy * sz)), column.lo.y + static_cast<int>(i / sz % sy),
                column.lo.z + static_cast<int>(i % sz)};
            if (!source.getBlock(pos).isAir() || !source.getExtraBlock(pos).isAir() || source.getBlockEntity(pos))
                throw std::runtime_error("template editing area is not empty; no blocks changed");
        }
        if (job.index < volume) return Result::More;
        job.index = 0;
        lease.reset();
        if (++job.tz > (job.slot.sizeZ - 1) / kTile) { job.tz = 0; ++job.tx; }
        if (job.tx > (job.slot.sizeX - 1) / kTile) {
            job.preflightDone = true;
            job.tx = job.tz = 0;
        }
        return Result::More;
    }

    Result step(Level& level, Job& job, Clock::time_point deadline) {
        auto const dimension = level.getDimension(DimensionType{job.slot.dimensionId}).lock();
        if (!dimension) throw std::runtime_error("arena slot dimension is unavailable");
        auto& source = dimension->getBlockSourceFromMainChunkSource();
        if (!job.initialized) prepare(job, source);
        auto const air = Block::tryGetFromRegistry(HashedString{"minecraft:air"});
        if (!air) throw std::runtime_error("server air block is unavailable");
        if (job.editWorldMayBeModified && !job.preflightDone) return verifyEditArea(level, source, job, deadline);
        if (!preparePalette(job, *air, deadline) || Clock::now() >= deadline) return Result::More;
        if (job.editWorldMayBeModified && !*job.editWorldMayBeModified) {
            if (!job.armEditCleanup || !job.armEditCleanup()) throw std::runtime_error("unable to persist template edit cleanup intent");
            *job.editWorldMayBeModified = true;
        }
        switch (job.work) {
        case Work::Place:
        case Work::SparseClear: return applyTile(level, source, job, *air, deadline);
        case Work::FullClear:
        case Work::RebuildClear: return fullClear(level, source, job, *air, deadline);
        case Work::Restore: return restore(level, source, job, *air, deadline);
        }
        throw std::logic_error("invalid arena map task phase");
    }
};

MapTaskQueue::MapTaskQueue(std::size_t templateCacheLimit) : mImpl(std::make_unique<Impl>(templateCacheLimit)) {}
MapTaskQueue::~MapTaskQueue() = default;

MapTaskQueue::TaskId MapTaskQueue::enqueuePlace(ArenaSlot slot, std::filesystem::path path, Completion callback) {
    return mImpl->submit(JobKind::Place, std::move(slot), std::move(path), std::move(callback));
}

MapTaskQueue::TaskId MapTaskQueue::enqueueEditPlace(ArenaSlot slot, std::filesystem::path path,
    std::shared_ptr<bool> worldMayBeModified, std::function<bool()> armCleanup, Completion callback) {
    if (!worldMayBeModified) return 0;
    auto const id = enqueuePlace(std::move(slot), std::move(path), std::move(callback));
    if (id) {
        mImpl->builds.back().editWorldMayBeModified = std::move(worldMayBeModified);
        mImpl->builds.back().armEditCleanup = std::move(armCleanup);
    }
    return id;
}

MapTaskQueue::TaskId MapTaskQueue::enqueueClear(
    ArenaSlot slot, std::filesystem::path path, Completion callback, std::vector<TemplateBlockPos> containers
) {
    if (mImpl->stopping) return 0;
    if (slot.dirty || slot.state == SlotState::DirtyRecovery || path.empty()) {
        return enqueueFullClear(std::move(slot), std::move(callback));
    }
    return mImpl->submit(JobKind::Clear, std::move(slot), std::move(path), std::move(callback), {}, std::move(containers));
}

MapTaskQueue::TaskId MapTaskQueue::enqueueFullClear(ArenaSlot slot, Completion callback) {
    return mImpl->submit(JobKind::FullClear, std::move(slot), {}, std::move(callback));
}

MapTaskQueue::TaskId MapTaskQueue::enqueueRestoreDirty(
    ArenaSlot slot, std::filesystem::path path, DirtyBlockTracker const& tracker, Completion callback
) {
    if (mImpl->stopping) return 0;
    auto dirty = tracker.restorePlan(slot.roomId);
    return mImpl->submit(JobKind::Restore, std::move(slot), std::move(path), std::move(callback), std::move(dirty));
}

MapTaskQueue::TaskProgress MapTaskQueue::queryProgress(TaskId id) const {
    if (id == 0) return {};
    if (auto const& active = mImpl->active; active && active->id == id && !active->cancelled && active->kind == JobKind::Place) {
        auto const total = active->plan().macroTiles.size();
        auto const done = std::min(active->tile, total);
        return {true, "placing", done, total, 10 + static_cast<int>(90 * done / std::max<std::size_t>(1, total))};
    }
    for (auto const& job : mImpl->builds) {
        if (job.id != id || job.cancelled || job.kind != JobKind::Place) continue;
        if (!job.decode->ready.load(std::memory_order_acquire)) return {true, "decoding", 0, 0, 5};
        return {true, "queued", 0, job.decode->plan ? job.plan().macroTiles.size() : 0, 10};
    }
    return {};
}

void MapTaskQueue::invalidateTemplateCache() { mImpl->cache.clear(); }

bool MapTaskQueue::cancel(TaskId id) {
    if (mImpl->active && mImpl->active->id == id) {
        Impl::cancelJob(*mImpl->active);
        if (!mImpl->insideTick) mImpl->lease.reset();
        return true;
    }
    for (auto* pending : {&mImpl->builds, &mImpl->clears}) {
        auto const it = std::ranges::find(*pending, id, &Job::id);
        if (it == pending->end()) continue;
        Impl::cancelJob(*it);
        return true;
    }
    return false;
}

void MapTaskQueue::cancelAll() {
    if (mImpl->active) Impl::cancelJob(*mImpl->active);
    if (!mImpl->insideTick) mImpl->lease.reset();
    for (auto* pending : {&mImpl->builds, &mImpl->clears}) {
        for (auto& job : *pending) Impl::cancelJob(job);
    }
}

void MapTaskQueue::beginShutdown() noexcept { mImpl->stopping = true; }
std::size_t MapTaskQueue::queueDepth() const noexcept { return mImpl->builds.size() + mImpl->clears.size(); }
std::size_t MapTaskQueue::totalTaskCount() const noexcept { return queueDepth() + mImpl->active.has_value(); }
void MapTaskQueue::setPreviousMspt(double mspt) noexcept {
    if (std::isfinite(mspt) && mspt >= 0) mImpl->previousMspt = mspt;
}
void MapTaskQueue::setShutdownFastMode(bool enabled) noexcept { mImpl->shutdownFast = enabled; }

void MapTaskQueue::tick(Level& level, std::uint64_t serverTick) {
    auto& impl = *mImpl;
    if (impl.insideTick || impl.lastTick == serverTick) return;
    impl.lastTick = serverTick;
    impl.insideTick = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{impl.insideTick};
    auto const started = Clock::now();
    bool const fast = impl.shutdownFast && level.getActivePlayerCount() == 0;
    // Keep small progress even under sustained load so normal cleanup doesn't starve forever.
    double const budget = fast ? 35.0 : std::clamp((50.0 - impl.previousMspt) / 6.0, 0.25, 3.0);
    auto const deadline = started + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget));
    while (Clock::now() < deadline && impl.selectActive()) {
        auto& job = *impl.active;
        if (job.cancelled) {
            impl.finish(false, "arena map task cancelled; partial writes require full cleanup");
            continue;
        }
        Result result;
        try {
            result = impl.step(level, job, deadline);
        } catch (std::exception const& ex) {
            impl.finish(false, ex.what());
            continue;
        } catch (...) {
            impl.finish(false, "unexpected arena map task failure");
            continue;
        }
        if (job.cancelled) {
            impl.finish(false, "arena map task cancelled; partial writes require full cleanup");
        } else if (result == Result::Waiting) {
            break;
        } else if (result == Result::Done) {
            impl.finish(true, {});
        }
    }
}

} // namespace gamemod_tacz
