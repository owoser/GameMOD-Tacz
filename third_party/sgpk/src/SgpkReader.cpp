#include "sgpk/SgpkFormat.h"

#include "sgpk/SgpkChunk.h"
#include "sgpk/SgpkDetail.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace sgpk {
namespace {

using namespace detail;

constexpr std::size_t kHeaderCrcOffset = 48;

bool readWholeFile(std::filesystem::path const& path, std::vector<std::uint8_t>& out, FormatError& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error.message = "无法打开 SGPK 文件";
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (out.empty()) {
        error.message = "SGPK 文件为空";
        return false;
    }
    return true;
}

} // namespace

bool Reader::decodeChunk(ChunkRef const& ref, std::vector<std::uint32_t>& ids, std::uint8_t& dx,
                         std::uint8_t& dy, std::uint8_t& dz) const {
    if (ref.packId >= mPacks.size()) return false;
    auto const& pack = mPacks[ref.packId];
    if (ref.offset >= pack.size()) return false;
    std::size_t offset = ref.offset;
    if (pack[offset] == 4) {
        Cursor cursor(pack.data() + offset + 1, pack.size() - offset - 1);
        std::uint64_t target = 0;
        if (!cursor.varint(target) || target >= offset) return false;
        offset = static_cast<std::size_t>(target);
    }
    return decodeChunkBody(pack.data() + offset, pack.size() - offset, ids, dx, dy, dz);
}

FormatError Reader::open(std::filesystem::path const& path) {
    FormatError error;
    mFile.clear();
    mManifest.clear();
    mPacks.clear();
    mPalettes.clear();
    mStructures.clear();
    if (!readWholeFile(path, mFile, error)) {
        return error;
    }
    if (mFile.size() < kHeaderSize) {
        error.message = "SGPK 头部不完整";
        return error;
    }
    Cursor header(mFile);
    std::uint8_t magic[4]{};
    for (auto& byte : magic) {
        if (!header.u8(byte)) {
            error.message = "SGPK 头部损坏";
            return error;
        }
    }
    if (magic[0] != kMagic[0] || magic[1] != kMagic[1] || magic[2] != kMagic[2] || magic[3] != kMagic[3]) {
        error.message = "不是 SGPK 文件";
        return error;
    }
    std::uint16_t major = 0, minor = 0;
    std::uint32_t headerSize = 0, flags = 0, sectionCount = 0, headerCrc = 0, reserved = 0;
    std::uint64_t fileSize = 0, manifestOffset = 0, manifestSize = 0, reserved2 = 0;
    if (!header.u16(major) || !header.u16(minor) || !header.u32(headerSize) || !header.u32(flags)
        || !header.u64(fileSize) || !header.u32(sectionCount) || !header.u32(reserved)
        || !header.u64(manifestOffset) || !header.u64(manifestSize) || !header.u32(headerCrc)
        || !header.u32(reserved) || !header.u64(reserved2)) {
        error.message = "SGPK 头部字段损坏";
        return error;
    }
    (void)minor;
    (void)flags;
    (void)manifestOffset;
    (void)manifestSize;
    (void)reserved2;
    if (major != kVersionMajor) {
        error.message = "不支持的 SGPK 主版本";
        return error;
    }
    if (headerSize != kHeaderSize || fileSize != mFile.size()) {
        error.message = "SGPK 文件被截断或版本不符";
        return error;
    }
    auto headerCopy = std::vector<std::uint8_t>(mFile.begin(), mFile.begin() + 60);
    for (std::size_t i = kHeaderCrcOffset; i < kHeaderCrcOffset + 4; ++i) {
        headerCopy[i] = 0;
    }
    if (crc32(headerCopy.data(), headerCopy.size()) != headerCrc) {
        error.message = "SGPK 头部校验失败";
        return error;
    }

    auto const tableBytes = static_cast<std::size_t>(kSectionEntrySize) * sectionCount;
    if (kHeaderSize + tableBytes > mFile.size()) {
        error.message = "SGPK 段表超出文件";
        return error;
    }
    std::vector<std::uint8_t> manifestRaw;
    std::vector<std::uint8_t> paletteRaw;
    std::vector<std::uint8_t> liquidRaw;
    std::vector<std::uint8_t> blockEntityRaw;
    std::vector<std::vector<std::uint8_t>> packRaw;
    bool haveManifest = false;
    bool havePalette  = false;
    bool haveLiquid   = false;
    bool haveBlockEntity = false;
    for (std::uint32_t index = 0; index < sectionCount; ++index) {
        Cursor cursor(mFile.data() + kHeaderSize + static_cast<std::size_t>(kSectionEntrySize) * index,
                      kSectionEntrySize);
        std::uint32_t type = 0, sectionFlags = 0, crc = 0, entryReserved = 0;
        std::uint64_t offset = 0, stored = 0, raw = 0;
        if (!cursor.u32(type) || !cursor.u32(sectionFlags) || !cursor.u64(offset) || !cursor.u64(stored)
            || !cursor.u64(raw) || !cursor.u32(crc) || !cursor.u32(entryReserved)) {
            error.message = "SGPK 段表项损坏";
            return error;
        }
        (void)sectionFlags;
        (void)entryReserved;
        if (offset > mFile.size() || stored > mFile.size() - offset) {
            error.message = "SGPK 段越界";
            return error;
        }
        auto const* data = mFile.data() + offset;
        if (crc32(data, static_cast<std::size_t>(stored)) != crc) {
            error.message = "SGPK 段校验失败（文件损坏）";
            return error;
        }
        std::vector<std::uint8_t> decoded;
        if (!inflateRaw(data, static_cast<std::size_t>(stored), static_cast<std::size_t>(raw), decoded)) {
            error.message = "SGPK 段解压失败";
            return error;
        }
        switch (static_cast<SectionType>(type)) {
        case SectionType::Manifest:
            manifestRaw = std::move(decoded);
            haveManifest = true;
            break;
        case SectionType::Palette:
            paletteRaw = std::move(decoded);
            havePalette = true;
            break;
        case SectionType::Liquid:
            liquidRaw     = std::move(decoded);
            haveLiquid    = true;
            break;
        case SectionType::BlockEntity:
            blockEntityRaw   = std::move(decoded);
            haveBlockEntity  = true;
            break;
        case SectionType::Pack:
            packRaw.push_back(std::move(decoded));
            break;
        }
    }
    if (!haveManifest || !havePalette) {
        error.message = "SGPK 缺少 manifest 或调色板段";
        return error;
    }
    mManifest = std::move(manifestRaw);
    mPacks    = std::move(packRaw);
    if (!parsePalette(paletteRaw) || !parseManifest()) {
        error.message = "SGPK manifest/调色板解析失败";
        return error;
    }
    if (mPalettes.size() != mStructures.size()) {
        error.message = "SGPK 结构与调色板数量不一致";
        return error;
    }
    if (haveLiquid && !parseLiquids(liquidRaw)) {
        error.message = "SGPK 附加层段解析失败";
        return error;
    }
    if (haveBlockEntity && !parseBlockEntities(blockEntityRaw)) {
        error.message = "SGPK 方块实体段解析失败";
        return error;
    }
    return error;
}

StructureInfo Reader::structure(std::size_t index) const {
    return index < mStructures.size() ? mStructures[index].info : StructureInfo{};
}

PaletteItem const* Reader::paletteItem(std::size_t structureIndex, std::size_t paletteIndex) const {
    if (structureIndex >= mPalettes.size()) return nullptr;
    auto const& palette = mPalettes[structureIndex];
    return paletteIndex < palette.size() ? &palette[paletteIndex] : nullptr;
}

std::size_t Reader::liquidCount(std::size_t structureIndex) const noexcept {
    return structureIndex < mStructures.size() ? mStructures[structureIndex].liquids.size() : 0;
}

LiquidEntry Reader::liquidAt(std::size_t structureIndex, std::size_t index) const noexcept {
    if (structureIndex >= mStructures.size()) return {};
    auto const& liquids = mStructures[structureIndex].liquids;
    return index < liquids.size() ? liquids[index] : LiquidEntry{};
}

std::size_t Reader::blockEntityCount(std::size_t structureIndex) const noexcept {
    return structureIndex < mStructures.size() ? mStructures[structureIndex].blockEntities.size() : 0;
}

BlockEntityView Reader::blockEntityAt(std::size_t structureIndex, std::size_t index) const noexcept {
    if (structureIndex >= mStructures.size()) return {};
    auto const& entities = mStructures[structureIndex].blockEntities;
    if (index >= entities.size()) return {};
    auto const& entity = entities[index];
    return BlockEntityView{entity.cell, {entity.nbt.data(), entity.nbt.size()}};
}

FormatError Reader::decode(std::size_t index, std::vector<std::int32_t>& grid) const {
    FormatError error;
    if (index >= mStructures.size()) {
        error.message = "结构下标越界";
        return error;
    }
    auto const& record = mStructures[index];
    auto const  sizeX  = record.info.size[0];
    auto const  sizeY  = record.info.size[1];
    auto const  sizeZ  = record.info.size[2];
    if (sizeX <= 0 || sizeY <= 0 || sizeZ <= 0) {
        error.message = "结构尺寸非法";
        return error;
    }
    auto const volume = static_cast<std::size_t>(sizeX) * static_cast<std::size_t>(sizeY)
                      * static_cast<std::size_t>(sizeZ);

    if ((record.flags & 1) != 0) {
        if (record.flat.packId >= mPacks.size()) {
            error.message = "SGPK 整条记录的包越界";
            return error;
        }
        auto const& pack = mPacks[record.flat.packId];
        std::size_t offset = record.flat.offset;
        if (offset >= pack.size()) {
            error.message = "SGPK 整条记录越界";
            return error;
        }
        if (pack[offset] == 4) {
            Cursor cursor(pack.data() + offset + 1, pack.size() - offset - 1);
            std::uint64_t target = 0;
            if (!cursor.varint(target) || target >= offset) {
                error.message = "SGPK 整条记录引用非法";
                return error;
            }
            offset = static_cast<std::size_t>(target);
        }
        if (!decodeFlatBody(pack.data() + offset, pack.size() - offset, volume, grid)) {
            error.message = "SGPK 整条记录解码失败";
            return error;
        }
        return error;
    }

    grid.assign(volume, -1);
    std::vector<std::uint32_t> ids;
    std::uint8_t dx = 0, dy = 0, dz = 0;
    for (auto const& ref : record.chunks) {
        if (!decodeChunk(ref, ids, dx, dy, dz)) {
            error.message = "SGPK 区块解码失败（文件损坏）";
            return error;
        }
        // 裁剪范围由结构边界与区块坐标唯一决定，写入端与读取端用同一公式。
        auto const baseX = ref.cx * kChunkSize - record.gridMin[0];
        auto const baseY = ref.cy * kChunkSize - record.gridMin[1];
        auto const baseZ = ref.cz * kChunkSize - record.gridMin[2];
        auto const xs = std::max<std::int32_t>(0, -baseX);
        auto const ys = std::max<std::int32_t>(0, -baseY);
        auto const zs = std::max<std::int32_t>(0, -baseZ);
        auto const xe = std::min<std::int32_t>(kChunkSize, sizeX - baseX);
        auto const ye = std::min<std::int32_t>(kChunkSize, sizeY - baseY);
        auto const ze = std::min<std::int32_t>(kChunkSize, sizeZ - baseZ);
        if (static_cast<std::uint8_t>(xe - xs) != dx || static_cast<std::uint8_t>(ye - ys) != dy
            || static_cast<std::uint8_t>(ze - zs) != dz) {
            error.message = "SGPK 区块裁剪尺寸不符";
            return error;
        }
        std::size_t cell = 0;
        for (std::int32_t y = ys; y < ye; ++y) {
            auto const wy = baseY + y;
            for (std::int32_t z = zs; z < ze; ++z) {
                auto const wz = baseZ + z;
                for (std::int32_t x = xs; x < xe; ++x) {
                    auto const id = ids[cell++];
                    if (id == 0) continue;
                    auto const wx = baseX + x;
                    if (wx < 0 || wx >= sizeX || wy < 0 || wy >= sizeY || wz < 0 || wz >= sizeZ) {
                        error.message = "SGPK 区块越出结构边界";
                        return error;
                    }
                    grid[static_cast<std::size_t>(wx) * static_cast<std::size_t>(sizeY)
                             * static_cast<std::size_t>(sizeZ)
                         + static_cast<std::size_t>(wy) * static_cast<std::size_t>(sizeZ)
                         + static_cast<std::size_t>(wz)] = static_cast<std::int32_t>(id);
                }
            }
        }
    }
    return error;
}

} // namespace sgpk
