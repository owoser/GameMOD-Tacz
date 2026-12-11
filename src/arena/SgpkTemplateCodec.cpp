#include "arena/SgpkTemplateCodec.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace gamemod_tacz {
namespace {

namespace fs = std::filesystem;

void setError(std::string* outError, std::string message) {
    if (outError != nullptr) {
        *outError = std::move(message);
    }
}

bool isSgpkPath(fs::path const& path) {
    auto ext = path.extension().u8string();
    for (auto& ch : ext) {
        if (ch >= u8'A' && ch <= u8'Z') {
            ch = static_cast<char8_t>(ch - u8'A' + u8'a');
        }
    }
    return ext == u8".sgpk";
}

std::size_t checkedVolume(std::int32_t const (&size)[3]) {
    auto const limit = std::vector<std::int32_t>{}.max_size();
    std::size_t volume = 1;
    for (auto const extent : size) {
        if (extent <= 0 || static_cast<std::size_t>(extent) > limit / volume) {
            throw std::invalid_argument("invalid SGPK structure dimensions or volume");
        }
        volume *= static_cast<std::size_t>(extent);
    }
    return volume;
}

TemplateBlockPos fromZyx(std::size_t cell, int sizeY, int sizeZ) noexcept {
    auto const sy = static_cast<std::size_t>(sizeY);
    auto const sz = static_cast<std::size_t>(sizeZ);
    auto const xy = cell / sz;
    return {static_cast<int>(xy / sy), static_cast<int>(xy % sy), static_cast<int>(cell % sz)};
}

MacroTileCoord tileAt(TemplateBlockPos p) noexcept {
    return {p.x / kArenaMacroTileSize, p.z / kArenaMacroTileSize, p.y / kArenaMacroTileSize};
}

bool isAirBlock(std::string_view name) noexcept {
    return name == "minecraft:air" || name == "air";
}

bool isVanillaContainer(std::string_view name) noexcept {
    constexpr std::string_view ns = "minecraft:";
    if (name.starts_with(ns)) {
        name.remove_prefix(ns.size());
    } else if (name.contains(':')) {
        return false;
    }
    // Include Bedrock variant IDs. This is a vanilla palette-name index, not a scan of
    // live inventories; cleanup must still check for a BlockActor and Container.
    if (name.ends_with("_shulker_box") || name.ends_with("_shelf") || name.ends_with("_copper_chest")) {
        return true;
    }
    constexpr std::string_view names[]{
        "chest", "trapped_chest", "copper_chest", "barrel", "shulker_box", "hopper", "dispenser", "dropper",
        "furnace", "lit_furnace", "blast_furnace", "lit_blast_furnace", "smoker", "lit_smoker",
        "brewing_stand", "chiseled_bookshelf", "decorated_pot", "crafter", "jukebox", "campfire", "soul_campfire",
    };
    return std::ranges::find(names, name) != std::end(names);
}

// Only one writer at a time may use a given .tmp name in this process. Readers open the final file independently.
std::mutex& saveMutex() {
    static std::mutex mutex;
    return mutex;
}

struct TempFile {
    fs::path path;
    bool committed{};
    ~TempFile() {
        if (!committed) {
            std::error_code error;
            fs::remove(path, error);
        }
    }
};

void replaceFile(fs::path const& from, fs::path const& to) {
#ifdef _WIN32
    if (!::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        auto const error = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
        throw fs::filesystem_error("cannot replace SGPK file", from, to, error);
    }
#else
    fs::rename(from, to);
#endif
}

void validateForSave(sgpk::StructureInput const& input) {
    auto const volume = checkedVolume(input.size);
    constexpr auto maxShort = (std::numeric_limits<std::uint16_t>::max)();
    constexpr auto minInt = (std::numeric_limits<std::int32_t>::min)();
    constexpr auto maxInt = (std::numeric_limits<std::int32_t>::max)();
    if (input.grid.size() != volume || input.palette.empty() || input.palette.size() > maxShort
        || input.name.size() > maxShort) {
        throw std::invalid_argument("SGPK structure grid, palette or name is invalid");
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
        auto const end = static_cast<std::int64_t>(input.min[axis]) + input.size[axis];
        // The upstream chunk encoder uses signed 32-bit base/extent arithmetic and floorDiv16.
        if (input.min[axis] < minInt + sgpk::kChunkSize || input.size[axis] > maxInt - sgpk::kChunkSize
            || end > maxInt) {
            throw std::invalid_argument("SGPK structure origin or extent exceeds encoder range");
        }
    }
    for (auto const& item : input.palette) {
        if (item.name.empty() || item.name.size() > maxShort || item.states.size() > maxShort) {
            throw std::invalid_argument("invalid SGPK palette item name or state count");
        }
        for (auto const& state : item.states) {
            if (state.key.size() > maxShort || state.value.size() > maxShort) {
                throw std::invalid_argument("SGPK palette state exceeds the wire format length");
            }
        }
    }
    for (auto const id : input.grid) {
        if (id < -1 || (id >= 0 && static_cast<std::size_t>(id) >= input.palette.size())) {
            throw std::invalid_argument("SGPK structure has an invalid grid palette ID");
        }
    }
    constexpr auto maxCount = (std::numeric_limits<std::uint32_t>::max)();
    if (input.liquids.size() > maxCount || input.blockEntities.size() > maxCount) {
        throw std::invalid_argument("SGPK auxiliary entry count exceeds the wire format limit");
    }
    // sgpk::writeSgpk checks auxiliary cell/palette bounds.
}

} // namespace

std::shared_ptr<CompactBuildPlan const>
loadAndCompileBuildPlan(fs::path const& sgpkPath, std::string* outError) {
    setError(outError, {});
    try {
        if (!isSgpkPath(sgpkPath) || !fs::is_regular_file(sgpkPath)) {
            throw std::invalid_argument("expected a regular .sgpk template file");
        }
        sgpk::Reader reader;
        if (auto error = reader.open(sgpkPath); !error.ok()) {
            setError(outError, std::move(error.message));
            return nullptr;
        }
        if (reader.structureCount() != 1) {
            throw std::invalid_argument("an arena template SGPK must contain exactly one structure");
        }
        auto const info = reader.structure(0);
        auto const volume = checkedVolume(info.size);
        if (info.cells > volume) {
            throw std::invalid_argument("SGPK declared non-default cell count exceeds structure volume");
        }
        auto plan = std::make_shared<CompactBuildPlan>();
        plan->sizeX = info.size[0];
        plan->sizeY = info.size[1];
        plan->sizeZ = info.size[2];
        std::vector<bool> airByPaletteId;
        std::vector<bool> containerByPaletteId;
        for (std::size_t id = 0; auto const* item = reader.paletteItem(0, id); ++id) {
            if (item->name.empty() || id >= (std::numeric_limits<std::uint16_t>::max)()) {
                throw std::invalid_argument("invalid arena SGPK palette");
            }
            plan->palette.push_back(*item);
            airByPaletteId.push_back(id == 0 || isAirBlock(item->name));
            containerByPaletteId.push_back(isVanillaContainer(item->name));
        }
        if (plan->palette.empty()) {
            throw std::invalid_argument("SGPK structure palette is empty");
        }
        std::vector<std::int32_t> grid;
        if (auto error = reader.decode(0, grid); !error.ok()) {
            setError(outError, std::move(error.message));
            return nullptr;
        }
        if (grid.size() != volume) {
            throw std::invalid_argument("decoded SGPK grid dimensions do not match manifest");
        }

        std::map<MacroTileCoord, MacroTilePlan> tiles;
        auto const getTile = [&tiles](TemplateBlockPos point) -> MacroTilePlan& {
            auto const coord = tileAt(point);
            return tiles.try_emplace(coord, MacroTilePlan{coord, {}, {}, {}}).first->second;
        };
        for (int x = 0; x < plan->sizeX; ++x) {
            for (int y = 0; y < plan->sizeY; ++y) {
                auto const row = zyxIndex(x, y, 0, plan->sizeY, plan->sizeZ);
                MacroTilePlan* tile = nullptr;
                int lastTileZ = -1;
                for (int z = 0; z < plan->sizeZ; ++z) {
                    auto const id = grid[row + static_cast<std::size_t>(z)];
                    if (id == -1) {
                        continue;
                    }
                    if (id < 0 || static_cast<std::size_t>(id) >= plan->palette.size()) {
                        throw std::invalid_argument("SGPK grid references an invalid palette ID");
                    }
                    auto const index = static_cast<std::size_t>(id);
                    if (airByPaletteId[index]) {
                        continue;
                    }
                    if (int const tz = z / kArenaMacroTileSize; tz != lastTileZ) {
                        lastTileZ = tz;
                        tile = &getTile({x, y, z});
                    }
                    tile->blocks.push_back({x, y, z, static_cast<std::uint32_t>(id)});
                    if (containerByPaletteId[index]) {
                        plan->containerRelPositions.push_back({x, y, z});
                    }
                    ++plan->totalNonAirBlocks;
                }
            }
        }
        // An otherwise-air tile can still contain an auxiliary layer record; never drop those payloads.
        for (std::size_t i = 0; i < reader.liquidCount(0); ++i) {
            auto const liquid = reader.liquidAt(0, i);
            if (liquid.cell >= volume || liquid.paletteId >= plan->palette.size()) {
                throw std::invalid_argument("SGPK liquid references an invalid cell or palette ID");
            }
            if (!airByPaletteId[liquid.paletteId]) {
                auto const point = fromZyx(liquid.cell, plan->sizeY, plan->sizeZ);
                getTile(point).liquids.push_back({point.x, point.y, point.z, liquid.paletteId});
            }
        }
        for (std::size_t i = 0; i < reader.blockEntityCount(0); ++i) {
            auto const entity = reader.blockEntityAt(0, i);
            if (entity.cell >= volume) {
                throw std::invalid_argument("SGPK block entity references an invalid cell");
            }
            auto const point = fromZyx(static_cast<std::size_t>(entity.cell), plan->sizeY, plan->sizeZ);
            getTile(point).blockEntities.push_back({point.x, point.y, point.z, {entity.nbt.begin(), entity.nbt.end()}});
        }
        plan->macroTiles.reserve(tiles.size());
        for (auto& entry : tiles) {
            plan->macroTiles.push_back(std::move(entry.second));
        }
        return plan;
    } catch (std::exception const& ex) {
        setError(outError, ex.what());
        return nullptr;
    }
}

bool saveTemplateSgpk(fs::path const& sgpkPath, sgpk::StructureInput const& input, std::string* outError) {
    setError(outError, {});
    try {
        if (!isSgpkPath(sgpkPath)) {
            throw std::invalid_argument("expected a .sgpk destination path");
        }
        validateForSave(input);
        std::lock_guard lock(saveMutex());
        if (auto const parent = sgpkPath.parent_path(); !parent.empty()) {
            fs::create_directories(parent);
        }
        auto const tmpPath = fs::path(sgpkPath).concat(".tmp");
        // Never follow a stale temp-file symlink (or truncate its target). Refuse directories too.
        auto const type = fs::symlink_status(tmpPath).type();
        if (type != fs::file_type::not_found && type != fs::file_type::regular) {
            throw std::invalid_argument("SGPK temporary path is not a regular file");
        }
        if (type == fs::file_type::regular) {
            fs::remove(tmpPath);
        }
        TempFile temp{tmpPath};
        std::size_t written{};
        auto error = sgpk::writeSgpk(temp.path, std::span{&input, std::size_t{1}}, {}, &written);
        if (!error.ok()) {
            setError(outError, std::move(error.message));
            return false;
        }
        if (fs::file_size(temp.path) != written) {
            throw std::runtime_error("SGPK temporary file is incomplete");
        }
        replaceFile(temp.path, sgpkPath);
        temp.committed = true;
        return true;
    } catch (std::exception const& ex) {
        setError(outError, ex.what());
        return false;
    }
}

TemplatePlanCache::FileStamp TemplatePlanCache::statFile(fs::path const& path) {
    return {fs::last_write_time(path), fs::file_size(path)};
}

std::shared_ptr<CompactBuildPlan const>
TemplatePlanCache::getOrLoad(std::string_view templateId, fs::path const& sgpkPath, std::string* outError) {
    setError(outError, {});
    try {
        if (mCapacity == 0) {
            return loadAndCompileBuildPlan(sgpkPath, outError);
        }
        std::string const key(templateId);
        auto const path = fs::absolute(sgpkPath).lexically_normal();
        for (int attempt = 0; attempt < 2; ++attempt) {
            FileStamp stamp;
            std::uint64_t generation{};
            {
                std::lock_guard lock(mMutex);
                auto const it = mById.find(key);
                try {
                    stamp = statFile(path);
                } catch (fs::filesystem_error const&) {
                    if (it != mById.end() && it->second->path == path) {
                        mLru.erase(it->second);
                        mById.erase(it);
                    }
                    throw;
                }
                if (it != mById.end()) {
                    if (it->second->path == path && it->second->stamp == stamp) {
                        mLru.splice(mLru.begin(), mLru, it->second);
                        return mLru.front().plan;
                    }
                    mLru.erase(it->second);
                    mById.erase(it);
                }
                generation = mGeneration;
            }

            // A cache miss must not hold the mutex across SGPK disk reads, decompression or compilation.
            auto plan = loadAndCompileBuildPlan(path, outError);
            std::lock_guard lock(mMutex);
            if (!(statFile(path) == stamp)) {
                setError(outError, {});
                continue; // file was replaced during the read; retry once with the new stamp
            }
            if (!plan || generation != mGeneration) {
                return plan;
            }
            if (auto const it = mById.find(key); it != mById.end()) {
                if (it->second->path == path && it->second->stamp == stamp) {
                    mLru.splice(mLru.begin(), mLru, it->second);
                    return mLru.front().plan;
                }
                return plan; // another thread has already cached this ID from a different path
            }
            mLru.push_front({key, path, stamp, plan});
            try {
                mById.emplace(mLru.front().templateId, mLru.begin());
            } catch (...) {
                mLru.pop_front();
                throw;
            }
            if (mLru.size() > mCapacity) {
                mById.erase(mLru.back().templateId);
                mLru.pop_back();
            }
            return plan;
        }
        setError(outError, "SGPK file changed repeatedly while loading the template");
        return nullptr;
    } catch (std::exception const& ex) {
        setError(outError, ex.what());
        return nullptr;
    }
}

void TemplatePlanCache::clear() {
    std::lock_guard lock(mMutex);
    ++mGeneration;
    mById.clear();
    mLru.clear();
}

std::size_t TemplatePlanCache::size() const {
    std::lock_guard lock(mMutex);
    return mLru.size();
}

} // namespace gamemod_tacz
