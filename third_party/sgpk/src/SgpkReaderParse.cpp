#include "sgpk/SgpkFormat.h"

#include "sgpk/SgpkDetail.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgpk {

namespace {

using namespace detail;

std::int32_t floorDiv16(std::int32_t value) {
    return value >= 0 ? value / 16 : -(((-value) + 15) / 16);
}

} // namespace

bool Reader::parsePalette(std::vector<std::uint8_t> const& raw) {
    Cursor cursor(raw);
    std::vector<std::vector<PaletteItem>> palettes;
    std::vector<std::uint8_t> previous;
    while (cursor.remaining() > 0) {
        std::uint32_t count = 0;
        if (!cursor.u32(count)) {
            return false;
        }
        std::vector<PaletteItem> items;
        items.reserve(count);
        previous.clear();
        for (std::uint32_t index = 0; index < count; ++index) {
            std::uint64_t common = 0, suffix = 0;
            std::uint8_t const* tail = nullptr;
            if (!cursor.varint(common) || !cursor.varint(suffix)
                || common > previous.size() || !cursor.bytes(static_cast<std::size_t>(suffix), tail)) {
                return false;
            }
            std::vector<std::uint8_t> entry(previous.begin(),
                                            previous.begin() + static_cast<std::ptrdiff_t>(common));
            entry.insert(entry.end(), tail, tail + suffix);

            Cursor entryCursor(entry);
            PaletteItem item;
            std::uint16_t stateCount = 0;
            if (!entryCursor.str(item.name) || !entryCursor.u16(stateCount)) {
                return false;
            }
            item.states.reserve(stateCount);
            for (std::uint16_t s = 0; s < stateCount; ++s) {
                StateEntry state;
                if (!entryCursor.str(state.key) || !entryCursor.u8(state.type) || !entryCursor.str(state.value)) {
                    return false;
                }
                item.states.push_back(std::move(state));
            }
            if (!entryCursor.good() || entryCursor.remaining() != 0) {
                return false;
            }
            items.push_back(std::move(item));
            previous = std::move(entry);
        }
        palettes.push_back(std::move(items));
    }
    mPalettes = std::move(palettes);
    return true;
}

bool Reader::parseManifest() {
    Cursor cursor(mManifest);
    std::uint16_t major = 0, minor = 0, structureCount = 0;
    if (!cursor.u16(major) || !cursor.u16(minor) || !cursor.u16(structureCount) || major != kVersionMajor) {
        return false;
    }
    (void)minor;
    std::vector<StructureRecord> records;
    records.reserve(structureCount);
    for (std::uint16_t index = 0; index < structureCount; ++index) {
        StructureRecord record;
        std::uint64_t cells = 0;
        std::uint8_t  flags = 0;
        std::uint32_t chunkCount = 0;
        if (!cursor.str(record.info.name)) return false;
        for (std::int32_t axis = 0; axis < 3; ++axis) {
            if (!cursor.i32(record.info.min[axis])) return false;
        }
        for (std::int32_t axis = 0; axis < 3; ++axis) {
            if (!cursor.i32(record.info.size[axis])) return false;
        }
        if (!cursor.u64(cells) || !cursor.u8(flags) || !cursor.u32(chunkCount)) return false;
        for (std::int32_t axis = 0; axis < 3; ++axis) {
            record.gridMin[axis] = record.info.min[axis];
        }
        record.info.cells  = cells;
        record.info.chunks = chunkCount;
        record.flags       = flags;

        if ((flags & 1) != 0) {
            std::uint64_t packDelta = 0, offset = 0;
            if (!cursor.varint(packDelta) || !cursor.varint(offset)) return false;
            record.flat = ChunkRef{0, 0, 0, static_cast<std::uint32_t>(packDelta),
                                   static_cast<std::uint32_t>(offset)};
            records.push_back(std::move(record));
            continue;
        }

        auto const cx0 = floorDiv16(record.info.min[0]);
        auto const cy0 = floorDiv16(record.info.min[1]);
        auto const cz0 = floorDiv16(record.info.min[2]);
        auto const cx1 = floorDiv16(record.info.min[0] + record.info.size[0] - 1);
        auto const cy1 = floorDiv16(record.info.min[1] + record.info.size[1] - 1);
        auto const cz1 = floorDiv16(record.info.min[2] + record.info.size[2] - 1);
        if (cx1 < cx0 || cy1 < cy0 || cz1 < cz0) return false;
        auto const gx = cx1 - cx0 + 1;
        auto const gy = cy1 - cy0 + 1;
        auto const gz = cz1 - cz0 + 1;
        auto const bits = static_cast<std::size_t>(gx) * static_cast<std::size_t>(gy)
                        * static_cast<std::size_t>(gz);
        std::uint8_t const* bitmap = nullptr;
        if (!cursor.bytes((bits + 7) / 8, bitmap)) return false;

        std::uint32_t previousPack = 0;
        std::uint32_t previousOff  = 0;
        for (std::size_t bit = 0; bit < bits; ++bit) {
            if (((bitmap[bit >> 3] >> (bit & 7)) & 1) == 0) {
                continue;
            }
            std::uint64_t packDelta = 0, offset = 0;
            if (!cursor.varint(packDelta) || !cursor.varint(offset)) return false;
            auto const packId = previousPack + static_cast<std::uint32_t>(packDelta);
            auto const resolvedOffset = packDelta == 0 ? previousOff + static_cast<std::uint32_t>(offset)
                                                       : static_cast<std::uint32_t>(offset);
            auto const rest = bit / static_cast<std::size_t>(gx);
            auto const cx   = static_cast<std::int32_t>(bit % static_cast<std::size_t>(gx)) + cx0;
            auto const cz   = static_cast<std::int32_t>(rest % static_cast<std::size_t>(gz)) + cz0;
            auto const cy   = static_cast<std::int32_t>(rest / static_cast<std::size_t>(gz)) + cy0;
            record.chunks.push_back(ChunkRef{cx, cy, cz, packId, resolvedOffset});
            previousPack = packId;
            previousOff  = resolvedOffset;
        }
        if (record.chunks.size() != chunkCount) return false;
        records.push_back(std::move(record));
    }
    if (cursor.remaining() != 0) return false;
    mStructures = std::move(records);
    return true;
}


bool Reader::parseLiquids(std::vector<std::uint8_t> const& raw) {
    Cursor cursor(raw);
    for (auto& structure : mStructures) {
        std::uint32_t count = 0;
        if (!cursor.u32(count)) return false;
        auto const volume = static_cast<std::uint64_t>(structure.info.size[0])
                          * static_cast<std::uint64_t>(structure.info.size[1])
                          * static_cast<std::uint64_t>(structure.info.size[2]);
        structure.liquids.clear();
        structure.liquids.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint64_t cell = 0, paletteId = 0;
            if (!cursor.varint(cell) || !cursor.varint(paletteId)) return false;
            if (cell >= volume) return false;
            structure.liquids.push_back(LiquidEntry{static_cast<std::uint32_t>(cell),
                                                    static_cast<std::uint32_t>(paletteId)});
        }
    }
    return cursor.remaining() == 0;
}

bool Reader::parseBlockEntities(std::vector<std::uint8_t> const& raw) {
    Cursor cursor(raw);
    for (auto& structure : mStructures) {
        std::uint32_t count = 0;
        if (!cursor.u32(count)) return false;
        auto const volume = static_cast<std::uint64_t>(structure.info.size[0])
                          * static_cast<std::uint64_t>(structure.info.size[1])
                          * static_cast<std::uint64_t>(structure.info.size[2]);
        structure.blockEntities.clear();
        structure.blockEntities.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint64_t cell = 0, length = 0;
            std::uint8_t const* bytes = nullptr;
            if (!cursor.varint(cell) || !cursor.varint(length)
                || !cursor.bytes(static_cast<std::size_t>(length), bytes)) {
                return false;
            }
            if (cell >= volume) return false;
            BlockEntityInput entity;
            entity.cell = cell;
            entity.nbt.assign(bytes, bytes + length);
            structure.blockEntities.push_back(std::move(entity));
        }
    }
    return cursor.remaining() == 0;
}

} // namespace sgpk
