#include "sgpk.h"

#include "sgpk/SgpkFormat.h"

#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {

using sgpk::Reader;

thread_local std::string gLastError;

struct ReaderHandle {
    Reader reader;
    std::string error;

    std::vector<std::string> names;
    std::vector<sgpk_structure_info> infos;
    std::vector<std::size_t> paletteCounts;
    // 每个结构、每个调色板项一份连续的 sgpk_state 数组。
    std::vector<std::vector<std::vector<sgpk_state>>> palettes;

    bool build() {
        // 先预留，避免 vector 扩容让先前缓存的 name 指针失效。
        names.reserve(reader.structureCount());
        for (std::size_t index = 0; index < reader.structureCount(); ++index) {
            auto const info = reader.structure(index);
            names.push_back(info.name);
            sgpk_structure_info out{};
            out.name = names.back().c_str();
            for (int axis = 0; axis < 3; ++axis) {
                out.min[axis]  = info.min[axis];
                out.size[axis] = info.size[axis];
            }
            out.cells  = info.cells;
            out.chunks = info.chunks;
            infos.push_back(out);

            std::vector<std::vector<sgpk_state>> items;
            std::size_t paletteIndex = 0;
            while (auto const* item = reader.paletteItem(index, paletteIndex)) {
                std::vector<sgpk_state> states;
                states.reserve(item->states.size());
                for (auto const& state : item->states) {
                    states.push_back(sgpk_state{state.key.c_str(), state.value.c_str(), state.type});
                }
                items.push_back(std::move(states));
                ++paletteIndex;
            }
            paletteCounts.push_back(items.size());
            palettes.push_back(std::move(items));
        }
        return true;
    }
};

const char* globalError() {
    return gLastError.empty() ? "SGPK 未知错误" : gLastError.c_str();
}

} // namespace

extern "C" {

sgpk_reader* sgpk_open(const char* path, const char** outError) {
    if (path == nullptr) {
        gLastError = "路径为空";
        if (outError != nullptr) *outError = globalError();
        return nullptr;
    }
    auto* handle = new (std::nothrow) ReaderHandle();
    if (handle == nullptr) {
        gLastError = "内存不足";
        if (outError != nullptr) *outError = globalError();
        return nullptr;
    }
    handle->error = handle->reader.open(std::filesystem::path(path)).message;
    if (!handle->error.empty()) {
        gLastError = handle->error;
        if (outError != nullptr) *outError = handle->error.c_str();
        delete handle;
        return nullptr;
    }
    handle->build();
    if (outError != nullptr) *outError = nullptr;
    return reinterpret_cast<sgpk_reader*>(handle);
}

void sgpk_close(sgpk_reader* reader) {
    delete reinterpret_cast<ReaderHandle*>(reader);
}

const char* sgpk_last_error(const sgpk_reader* reader) {
    if (reader == nullptr) return globalError();
    auto const* handle = reinterpret_cast<ReaderHandle const*>(reader);
    return handle->error.empty() ? "" : handle->error.c_str();
}

size_t sgpk_structure_count(const sgpk_reader* reader) {
    if (reader == nullptr) return 0;
    return reinterpret_cast<ReaderHandle const*>(reader)->infos.size();
}

int sgpk_structure_at(const sgpk_reader* reader, size_t index, sgpk_structure_info* out) {
    if (reader == nullptr || out == nullptr) return 1;
    auto const& handle = *reinterpret_cast<ReaderHandle const*>(reader);
    if (index >= handle.infos.size()) return 1;
    *out = handle.infos[index];
    return 0;
}

size_t sgpk_palette_count(const sgpk_reader* reader, size_t structureIndex) {
    if (reader == nullptr) return 0;
    auto const& handle = *reinterpret_cast<ReaderHandle const*>(reader);
    if (structureIndex >= handle.paletteCounts.size()) return 0;
    return handle.paletteCounts[structureIndex];
}

int sgpk_palette_at(const sgpk_reader* reader, size_t structureIndex, size_t paletteIndex,
                    sgpk_palette_item* out) {
    if (reader == nullptr || out == nullptr) return 1;
    auto const& handle = *reinterpret_cast<ReaderHandle const*>(reader);
    if (structureIndex >= handle.palettes.size()) return 1;
    auto const& items = handle.palettes[structureIndex];
    if (paletteIndex >= items.size()) return 1;
    auto const* item = handle.reader.paletteItem(structureIndex, paletteIndex);
    if (item == nullptr) return 1;
    out->name        = item->name.c_str();
    out->state_count = static_cast<uint32_t>(items[paletteIndex].size());
    out->states      = items[paletteIndex].empty() ? nullptr : items[paletteIndex].data();
    return 0;
}

int sgpk_decode_grid(const sgpk_reader* reader, size_t structureIndex, int32_t* outGrid) {
    if (reader == nullptr || outGrid == nullptr) return 1;
    auto const& handle = *reinterpret_cast<ReaderHandle const*>(reader);
    if (structureIndex >= handle.infos.size()) return 1;
    std::vector<std::int32_t> grid;
    auto const error = handle.reader.decode(structureIndex, grid);
    if (!error.ok()) {
        gLastError = error.message;
        return 1;
    }
    std::memcpy(outGrid, grid.data(), grid.size() * sizeof(std::int32_t));
    return 0;
}

size_t sgpk_liquid_count(const sgpk_reader* reader, size_t structureIndex) {
    if (reader == nullptr) return 0;
    return reinterpret_cast<ReaderHandle const*>(reader)->reader.liquidCount(structureIndex);
}

int sgpk_liquid_at(const sgpk_reader* reader, size_t structureIndex, size_t index, sgpk_liquid* out) {
    if (reader == nullptr || out == nullptr) return 1;
    auto const& handle = *reinterpret_cast<ReaderHandle const*>(reader);
    if (index >= handle.reader.liquidCount(structureIndex)) return 1;
    auto const entry = handle.reader.liquidAt(structureIndex, index);
    out->cell       = entry.cell;
    out->palette_id = entry.paletteId;
    return 0;
}

size_t sgpk_block_entity_count(const sgpk_reader* reader, size_t structureIndex) {
    if (reader == nullptr) return 0;
    return reinterpret_cast<ReaderHandle const*>(reader)->reader.blockEntityCount(structureIndex);
}

int sgpk_block_entity_at(const sgpk_reader* reader, size_t structureIndex, size_t index,
                         sgpk_block_entity* out) {
    if (reader == nullptr || out == nullptr) return 1;
    auto const& handle = *reinterpret_cast<ReaderHandle const*>(reader);
    if (index >= handle.reader.blockEntityCount(structureIndex)) return 1;
    auto const view = handle.reader.blockEntityAt(structureIndex, index);
    out->cell     = view.cell;
    out->nbt      = view.nbt.data();
    out->nbt_size = static_cast<uint32_t>(view.nbt.size());
    return 0;
}

uint32_t sgpk_format_major(void) {
    return sgpk::kVersionMajor;
}

uint32_t sgpk_format_minor(void) {
    return sgpk::kVersionMinor;
}

const char* sgpk_version_string(void) { return "SGPK 1.3.0"; }

} // extern "C"
