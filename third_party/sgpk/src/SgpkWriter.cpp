#include "sgpk/SgpkFormat.h"

#include "sgpk/SgpkChunk.h"
#include "sgpk/SgpkDetail.h"
#include "sgpk/SgpkWriterParts.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgpk {
namespace {

using namespace detail;

// volume 不超过该值时同时尝试「分块」与「整条」，按压缩后大小取小。
constexpr std::uint64_t kFlatTryLimit = 2'000'000;

struct ChunkRef {
    std::int32_t  cx{};
    std::int32_t  cy{};
    std::int32_t  cz{};
    std::uint32_t packId{};
    std::uint32_t offset{};
};

struct StructureOutput {
    std::uint8_t           flags{};
    ChunkRef               flat{};
    std::vector<ChunkRef>  chunks;
};

bool saveFile(std::filesystem::path const& path, std::vector<std::uint8_t> const& data, FormatError& error) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error.message = "无法创建 SGPK 文件";
        return false;
    }
    file.write(reinterpret_cast<char const*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!file) {
        error.message = "SGPK 写入失败";
        return false;
    }
    return true;
}

struct Section {
    SectionType               type{};
    std::vector<std::uint8_t> stored;
    std::uint64_t             rawSize{};
};

bool deflateInto(std::vector<std::uint8_t> const& raw, Section& section, FormatError& error) {
    if (!deflateRaw(raw.data(), raw.size(), section.stored)) {
        error.message = "SGPK 压缩失败";
        return false;
    }
    section.rawSize = raw.size();
    return true;
}

} // namespace

FormatError writeSgpk(std::filesystem::path const& path, std::span<StructureInput const> structures,
                      WriteOptions const& options, std::size_t* outBytes) {
    FormatError error;
    if (structures.empty()) {
        error.message = "没有可写的结构";
        return error;
    }
    if (options.packTarget == 0) {
        error.message = "packTarget 不能为 0";
        return error;
    }

    std::vector<std::vector<std::uint8_t>> packs;
    std::vector<std::uint8_t>              pack;

    struct DedupEntry {
        std::uint32_t offset{};
        std::uint32_t length{};
    };
    std::unordered_map<std::uint64_t, std::vector<DedupEntry>> dedup;

    auto findInline = [&](std::uint64_t hash, std::vector<std::uint8_t> const& body) -> std::uint32_t {
        auto const found = dedup.find(hash);
        if (found != dedup.end()) {
            for (auto const& entry : found->second) {
                if (entry.length == body.size()
                    && std::memcmp(pack.data() + entry.offset, body.data(), entry.length) == 0) {
                    return entry.offset;
                }
            }
        }
        return 0xFFFFFFFFu;
    };

    auto emitBody = [&](std::vector<std::uint8_t> const& body) -> ChunkRef {
        auto const hash     = parts::hashBytes(body);
        auto const found    = findInline(hash, body);
        bool       inlineNow = found == 0xFFFFFFFFu;
        std::vector<std::uint8_t> emit;
        if (inlineNow) {
            emit = body;
        } else {
            emit.push_back(4);
            putVarint(emit, found);
        }
        if (!pack.empty() && pack.size() + emit.size() > options.packTarget) {
            packs.push_back(std::move(pack));
            pack.clear();
            dedup.clear();
            inlineNow = true;
            emit      = body;
        }
        ChunkRef ref{0, 0, 0, static_cast<std::uint32_t>(packs.size()),
                     static_cast<std::uint32_t>(pack.size())};
        if (inlineNow) {
            dedup[hash].push_back(DedupEntry{ref.offset, static_cast<std::uint32_t>(body.size())});
        }
        pack.insert(pack.end(), emit.begin(), emit.end());
        return ref;
    };

    std::vector<StructureOutput> outputs(structures.size());

    for (std::size_t index = 0; index < structures.size(); ++index) {
        auto const& structure = structures[index];
        if (structure.palette.empty()) {
            error.message = "结构 " + structure.name + " 的调色板为空";
            return error;
        }
        for (std::int32_t axis = 0; axis < 3; ++axis) {
            if (structure.size[axis] <= 0) {
                error.message = "结构 " + structure.name + " 的尺寸非法";
                return error;
            }
        }
        if (structure.grid.size() != structure.volume()) {
            error.message = "结构 " + structure.name + " 的网格尺寸与体积不符";
            return error;
        }
        if (structure.palette.size() > 65535) {
            error.message = "结构 " + structure.name + " 的调色板超过 65535 项";
            return error;
        }

        auto const sx  = structure.size[0];
        auto const sy  = structure.size[1];
        auto const sz  = structure.size[2];
        auto const vol = structure.volume();
        auto const cx0 = parts::floorDiv16(structure.min[0]);
        auto const cy0 = parts::floorDiv16(structure.min[1]);
        auto const cz0 = parts::floorDiv16(structure.min[2]);
        auto const cx1 = parts::floorDiv16(structure.min[0] + sx - 1);
        auto const cy1 = parts::floorDiv16(structure.min[1] + sy - 1);
        auto const cz1 = parts::floorDiv16(structure.min[2] + sz - 1);
        auto const gx  = cx1 - cx0 + 1;
        auto const gy  = cy1 - cy0 + 1;
        auto const gz  = cz1 - cz0 + 1;
        auto const chunkCount = static_cast<std::uint64_t>(gx) * gy * gz;
        auto const padded     = chunkCount * kChunkCells;

        // 整条模式按「全局调色板位宽」编码；调色板很大时（>1024 项）单格位宽过高，
        // 分块的局部调色板通常更小，这时不参与整条比较。
        bool const smallPalette = structure.palette.size() <= 1024;
        bool const preferFlatOnly = smallPalette && padded > vol * 2 && vol > kFlatTryLimit;
        bool const computeChunks  = !preferFlatOnly;

        // 分块候选：只编码与结构相交的裁剪范围。
        std::vector<std::vector<std::uint8_t>> chunkBodies;
        std::vector<std::uint8_t>              flatBody;
        if (computeChunks) {
            chunkBodies.reserve(static_cast<std::size_t>(chunkCount));
            for (std::int32_t cy = cy0; cy <= cy1; ++cy) {
                for (std::int32_t cz = cz0; cz <= cz1; ++cz) {
                    for (std::int32_t cx = cx0; cx <= cx1; ++cx) {
                        auto const baseX = cx * kChunkSize - structure.min[0];
                        auto const baseY = cy * kChunkSize - structure.min[1];
                        auto const baseZ = cz * kChunkSize - structure.min[2];
                        auto const xs = std::max<std::int32_t>(0, -baseX);
                        auto const xe = std::min<std::int32_t>(kChunkSize, sx - baseX);
                        auto const ys = std::max<std::int32_t>(0, -baseY);
                        auto const ye = std::min<std::int32_t>(kChunkSize, sy - baseY);
                        auto const zs = std::max<std::int32_t>(0, -baseZ);
                        auto const ze = std::min<std::int32_t>(kChunkSize, sz - baseZ);
                        if (xs >= xe || ys >= ye || zs >= ze) continue;
                        auto const dx = static_cast<std::uint8_t>(xe - xs);
                        auto const dy = static_cast<std::uint8_t>(ye - ys);
                        auto const dz = static_cast<std::uint8_t>(ze - zs);
                        std::vector<std::uint32_t> ids(static_cast<std::size_t>(dx) * dy * dz, 0);
                        std::size_t cell = 0;
                        for (std::int32_t y = ys; y < ye; ++y) {
                            auto const wy = baseY + y;
                            for (std::int32_t z = zs; z < ze; ++z) {
                                auto const wz = baseZ + z;
                                for (std::int32_t x = xs; x < xe; ++x) {
                                    auto const wx    = baseX + x;
                                    auto const value = structure.grid[
                                        static_cast<std::size_t>(wx) * static_cast<std::size_t>(sy)
                                            * static_cast<std::size_t>(sz)
                                        + static_cast<std::size_t>(wy) * static_cast<std::size_t>(sz)
                                        + static_cast<std::size_t>(wz)];
                                    ids[cell++] = value < 0 ? 0u : static_cast<std::uint32_t>(value);
                                }
                            }
                        }
                        chunkBodies.push_back(encodeChunk(ids, dx, dy, dz,
                                                          static_cast<std::uint32_t>(structure.palette.size())));
                    }
                }
            }
        }
        bool useFlat = false;
        if (preferFlatOnly) {
            flatBody = encodeFlat(structure.grid, structure.palette.size());
            useFlat  = true;
        } else if (smallPalette) {
            auto const chunkCompressed = parts::compressedSize(chunkBodies);
            auto const bits = detail::ceilLog2(structure.palette.size());
            auto const flatRawEstimate = static_cast<std::size_t>(2)
                                       + (static_cast<std::size_t>(vol) * bits + 7) / 8;
            // 体积很大时先看整条原始大小是否有可能赢，避免为必输的候选付最高档 deflate。
            bool const tryFlat = vol <= kFlatTryLimit || flatRawEstimate <= chunkCompressed * 4;
            if (tryFlat) {
                flatBody = encodeFlat(structure.grid, structure.palette.size());
                useFlat  = parts::compressedSize({flatBody}) < chunkCompressed;
            }
        }

        outputs[index].flags = useFlat ? 1 : 0;
        if (useFlat) {
            outputs[index].flat = emitBody(flatBody);
        } else {
            outputs[index].chunks.reserve(chunkBodies.size());
            for (auto const& body : chunkBodies) {
                outputs[index].chunks.push_back(emitBody(body));
            }
        }
    }
    if (!pack.empty()) {
        packs.push_back(std::move(pack));
    }

    // manifest
    std::vector<std::uint8_t> manifest;
    putU16(manifest, kVersionMajor);
    putU16(manifest, kVersionMinor);
    putU16(manifest, static_cast<std::uint16_t>(structures.size()));
    for (std::size_t index = 0; index < structures.size(); ++index) {
        auto const& structure = structures[index];
        auto const& output    = outputs[index];
        putString(manifest, structure.name);
        for (std::int32_t axis = 0; axis < 3; ++axis) putI32(manifest, structure.min[axis]);
        for (std::int32_t axis = 0; axis < 3; ++axis) putI32(manifest, structure.size[axis]);
        std::uint64_t nonDefault = 0;
        for (auto const value : structure.grid) {
            if (value >= 0) ++nonDefault;
        }
        putU64(manifest, nonDefault);
        putU8(manifest, output.flags);
        putU32(manifest, static_cast<std::uint32_t>(output.chunks.size()));

        if (output.flags != 0) {
            putVarint(manifest, output.flat.packId);
            putVarint(manifest, output.flat.offset);
            continue;
        }

        auto const cx0 = parts::floorDiv16(structure.min[0]);
        auto const cy0 = parts::floorDiv16(structure.min[1]);
        auto const cz0 = parts::floorDiv16(structure.min[2]);
        auto const cx1 = parts::floorDiv16(structure.min[0] + structure.size[0] - 1);
        auto const cy1 = parts::floorDiv16(structure.min[1] + structure.size[1] - 1);
        auto const cz1 = parts::floorDiv16(structure.min[2] + structure.size[2] - 1);
        auto const gx  = cx1 - cx0 + 1;
        auto const gy  = cy1 - cy0 + 1;
        auto const gz  = cz1 - cz0 + 1;
        std::vector<std::uint8_t> bitmap(static_cast<std::size_t>((gx * gy * gz + 7) / 8), 0);
        for (std::size_t i = 0; i < output.chunks.size(); ++i) {
            bitmap[i >> 3] |= static_cast<std::uint8_t>(1 << (i & 7));
        }
        manifest.insert(manifest.end(), bitmap.begin(), bitmap.end());
        std::uint32_t previousPack = 0;
        std::uint32_t previousOff  = 0;
        for (auto const& ref : output.chunks) {
            if (ref.packId == previousPack) {
                putVarint(manifest, 0);
                putVarint(manifest, ref.offset - previousOff);
            } else {
                putVarint(manifest, ref.packId - previousPack);
                putVarint(manifest, ref.offset);
            }
            previousPack = ref.packId;
            previousOff  = ref.offset;
        }
    }

    auto const paletteRaw = parts::encodePaletteSection(structures);

    parts::ExtraSections extras;
    if (!parts::encodeExtras(structures, extras, error.message)) return error;

    std::vector<Section> sections;
    sections.reserve(packs.size() + 2);
    sections.push_back(Section{SectionType::Manifest, {}, manifest.size()});
    if (!deflateInto(manifest, sections.back(), error)) return error;
    sections.push_back(Section{SectionType::Palette, {}, paletteRaw.size()});
    if (!deflateInto(paletteRaw, sections.back(), error)) return error;
    if (extras.anyLiquid) {
        sections.push_back(Section{SectionType::Liquid, {}, extras.liquid.size()});
        if (!deflateInto(extras.liquid, sections.back(), error)) return error;
    }
    if (extras.anyBlockEntity) {
        sections.push_back(Section{SectionType::BlockEntity, {}, extras.blockEntity.size()});
        if (!deflateInto(extras.blockEntity, sections.back(), error)) return error;
    }
    for (auto const& raw : packs) {
        Section section{SectionType::Pack, {}, raw.size()};
        if (!deflateInto(raw, section, error)) return error;
        sections.push_back(std::move(section));
    }

    auto const tableBytes = static_cast<std::size_t>(kSectionEntrySize) * sections.size();
    std::vector<std::uint8_t> body;
    for (auto const& section : sections) {
        body.insert(body.end(), section.stored.begin(), section.stored.end());
    }
    auto const fileSize = kHeaderSize + tableBytes + body.size();

    std::vector<std::uint8_t> header;
    header.reserve(kHeaderSize);
    header.insert(header.end(), kMagic, kMagic + 4);
    putU16(header, kVersionMajor);
    putU16(header, kVersionMinor);
    putU32(header, static_cast<std::uint32_t>(kHeaderSize));
    putU32(header, 0);
    putU64(header, fileSize);
    putU32(header, static_cast<std::uint32_t>(sections.size()));
    putU32(header, 0);
    putU64(header, kHeaderSize + tableBytes);
    putU64(header, sections.front().stored.size());
    putU32(header, 0);
    putU32(header, 0);
    putU64(header, 0);
    if (header.size() != kHeaderSize) {
        error.message = "SGPK 头部尺寸错误";
        return error;
    }
    auto const headerCrc = crc32(header.data(), 60);
    header[48] = static_cast<std::uint8_t>(headerCrc & 0xFF);
    header[49] = static_cast<std::uint8_t>((headerCrc >> 8) & 0xFF);
    header[50] = static_cast<std::uint8_t>((headerCrc >> 16) & 0xFF);
    header[51] = static_cast<std::uint8_t>((headerCrc >> 24) & 0xFF);

    std::vector<std::uint8_t> table;
    table.reserve(tableBytes);
    std::uint64_t sectionOffset = kHeaderSize + tableBytes;
    for (auto const& section : sections) {
        putU32(table, static_cast<std::uint32_t>(section.type));
        putU32(table, 0);
        putU64(table, sectionOffset);
        putU64(table, section.stored.size());
        putU64(table, section.rawSize);
        putU32(table, crc32(section.stored.data(), section.stored.size()));
        putU32(table, 0);
        sectionOffset += section.stored.size();
    }

    std::vector<std::uint8_t> file;
    file.reserve(static_cast<std::size_t>(fileSize));
    file.insert(file.end(), header.begin(), header.end());
    file.insert(file.end(), table.begin(), table.end());
    file.insert(file.end(), body.begin(), body.end());
    if (file.size() != fileSize) {
        error.message = "SGPK 文件尺寸计算不一致";
        return error;
    }
    if (!saveFile(path, file, error)) {
        return error;
    }
    if (outBytes != nullptr) {
        *outBytes = file.size();
    }
    return error;
}

} // namespace sgpk
