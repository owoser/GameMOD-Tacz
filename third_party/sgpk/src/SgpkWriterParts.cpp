#include "sgpk/SgpkWriterParts.h"

#include "sgpk/SgpkDetail.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgpk::parts {
namespace {

using namespace detail;

std::vector<std::uint8_t> paletteEntryBytes(PaletteItem const& item) {
    std::vector<std::uint8_t> bytes;
    putString(bytes, item.name);
    putU16(bytes, static_cast<std::uint16_t>(item.states.size()));
    for (auto const& state : item.states) {
        putString(bytes, state.key);
        putU8(bytes, state.type);
        putString(bytes, state.value);
    }
    return bytes;
}

// 前缀压缩：与上一条序列化字节的公共前缀只存一次。
void appendFrontCoded(std::vector<std::uint8_t>& out, std::vector<std::uint8_t> const& entry,
                      std::vector<std::uint8_t>& previous) {
    std::size_t common = 0;
    while (common < previous.size() && common < entry.size() && previous[common] == entry[common]) {
        ++common;
    }
    putVarint(out, common);
    putVarint(out, entry.size() - common);
    out.insert(out.end(), entry.begin() + static_cast<std::ptrdiff_t>(common), entry.end());
    previous = entry;
}

} // namespace

std::int32_t floorDiv16(std::int32_t value) {
    return value >= 0 ? value / 16 : -(((-value) + 15) / 16);
}

std::vector<std::uint8_t> encodePaletteSection(std::span<StructureInput const> structures) {
    std::vector<std::uint8_t> out;
    for (auto const& structure : structures) {
        putU32(out, static_cast<std::uint32_t>(structure.palette.size()));
        std::vector<std::uint8_t> previous;
        for (auto const& item : structure.palette) {
            appendFrontCoded(out, paletteEntryBytes(item), previous);
        }
    }
    return out;
}

std::uint64_t hashBytes(std::vector<std::uint8_t> const& body) {
    std::uint64_t hash = 1469598103934665603ull;
    for (auto const byte : body) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

std::size_t compressedSize(std::vector<std::vector<std::uint8_t>> const& bodies) {
    std::vector<std::uint8_t> all;
    std::size_t               total = 0;
    for (auto const& body : bodies) total += body.size();
    all.reserve(total);
    for (auto const& body : bodies) all.insert(all.end(), body.begin(), body.end());
    std::vector<std::uint8_t> compressed;
    // 只用于「分块 vs 整条」的取舍估算，用低压缩档换速度；实际写盘仍用最高档。
    if (!deflateRawLevel(all.data(), all.size(), compressed, 1)) return total;
    return compressed.size();
}

bool encodeExtras(std::span<StructureInput const> structures, ExtraSections& out, std::string& error) {
    for (auto const& structure : structures) {
        auto const volume = structure.volume();
        for (auto const& liquid : structure.liquids) {
            if (liquid.cell >= volume || liquid.paletteId >= structure.palette.size()) {
                error = "结构 " + structure.name + " 的附加层条目越界";
                return false;
            }
        }
        for (auto const& entity : structure.blockEntities) {
            if (entity.cell >= volume) {
                error = "结构 " + structure.name + " 的方块实体下标越界";
                return false;
            }
        }
        putU32(out.liquid, static_cast<std::uint32_t>(structure.liquids.size()));
        for (auto const& liquid : structure.liquids) {
            putVarint(out.liquid, liquid.cell);
            putVarint(out.liquid, liquid.paletteId);
        }
        putU32(out.blockEntity, static_cast<std::uint32_t>(structure.blockEntities.size()));
        for (auto const& entity : structure.blockEntities) {
            putVarint(out.blockEntity, entity.cell);
            putVarint(out.blockEntity, entity.nbt.size());
            out.blockEntity.insert(out.blockEntity.end(), entity.nbt.begin(), entity.nbt.end());
        }
        out.anyLiquid      = out.anyLiquid || !structure.liquids.empty();
        out.anyBlockEntity = out.anyBlockEntity || !structure.blockEntities.empty();
    }
    return true;
}

} // namespace sgpk::parts
