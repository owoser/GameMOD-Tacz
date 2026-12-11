#pragma once

// SGPK：单文件多包封存的投影存档格式（见 docs/format.md）。
// 本模块只依赖标准库与 miniz，不依赖 BDS / LeviLamina，便于离线回归。

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace sgpk {

inline constexpr std::uint8_t  kMagic[4]         = {'S', 'G', 'P', 'K'};
inline constexpr std::uint16_t kVersionMajor     = 1;
inline constexpr std::uint16_t kVersionMinor     = 1;
inline constexpr std::size_t   kHeaderSize       = 64;
inline constexpr std::size_t   kSectionEntrySize = 40;
inline constexpr std::int32_t  kChunkSize        = 16;
inline constexpr std::size_t   kChunkCells       = 4096; // 16³
inline constexpr std::size_t   kDefaultPackTarget = 1u << 20;

enum class SectionType : std::uint32_t {
    Manifest    = 1,
    Palette     = 2,
    Pack        = 4,
    Liquid      = 6,
    BlockEntity = 7,
};

// 附加层（水/岩浆）：cell 是结构线性下标，paletteId 指向结构调色板。
struct LiquidEntry {
    std::uint32_t cell{};
    std::uint32_t paletteId{};
};

// 方块实体：cell + 原始 NBT 字节（由调用方决定编码内容）。
struct BlockEntityInput {
    std::uint64_t              cell{};
    std::vector<std::uint8_t>  nbt;
};

struct BlockEntityView {
    std::uint64_t                             cell{};
    std::span<std::uint8_t const>             nbt;
};

// 调色板里的一条状态：类型沿用 NBT 的 1=Byte / 3=Int / 8=String。
struct StateEntry {
    std::string    key;
    std::string    value;
    std::uint8_t   type{8};
};

struct PaletteItem {
    std::string              name;
    std::vector<StateEntry>  states;
};

// 一个待写入的结构。grid 是满网格调色板下标，-1 表示默认（空气）。
// 线性下标与 RegionScan 一致：x·sizeY·sizeZ + y·sizeZ + z。
struct StructureInput {
    std::string                name;
    std::int32_t               min[3]{};
    std::int32_t               size[3]{};
    std::vector<PaletteItem>   palette; // 0 号应为默认方块
    std::vector<std::int32_t>  grid;
    std::vector<LiquidEntry>   liquids;
    std::vector<BlockEntityInput> blockEntities;

    [[nodiscard]] std::uint64_t volume() const noexcept {
        return static_cast<std::uint64_t>(size[0]) * static_cast<std::uint64_t>(size[1])
             * static_cast<std::uint64_t>(size[2]);
    }
};

struct StructureInfo {
    std::string  name;
    std::int32_t min[3]{};
    std::int32_t size[3]{};
    std::uint64_t cells{};
    std::uint32_t chunks{};
};

struct WriteOptions {
    std::size_t packTarget{kDefaultPackTarget}; // 未压缩字节达到即封一个新包
};

struct FormatError {
    std::string message;

    [[nodiscard]] bool ok() const noexcept { return message.empty(); }
};

// 写入：把多个结构编码进一个 .sgpk 文件。
FormatError writeSgpk(
    std::filesystem::path const&    path,
    std::span<StructureInput const> structures,
    WriteOptions const&             options = {},
    std::size_t*                    outBytes = nullptr
);

// 读取端：打开后可按结构解码，不必整文件反序列化。
class Reader {
public:
    [[nodiscard]] FormatError open(std::filesystem::path const& path);

    [[nodiscard]] std::size_t     structureCount() const noexcept { return mStructures.size(); }
    [[nodiscard]] std::size_t     packCount() const noexcept { return mPacks.size(); }
    [[nodiscard]] StructureInfo   structure(std::size_t index) const;
    [[nodiscard]] PaletteItem const* paletteItem(std::size_t structureIndex, std::size_t paletteIndex) const;
    [[nodiscard]] std::size_t liquidCount(std::size_t structureIndex) const noexcept;
    [[nodiscard]] LiquidEntry liquidAt(std::size_t structureIndex, std::size_t index) const noexcept;
    [[nodiscard]] std::size_t blockEntityCount(std::size_t structureIndex) const noexcept;
    [[nodiscard]] BlockEntityView blockEntityAt(std::size_t structureIndex, std::size_t index) const noexcept;

    // 解出一个结构的满网格（-1 = 默认）。
    [[nodiscard]] FormatError decode(std::size_t index, std::vector<std::int32_t>& grid) const;

private:
    struct ChunkRef {
        std::int32_t  cx{};
        std::int32_t  cy{};
        std::int32_t  cz{};
        std::uint32_t packId{};
        std::uint32_t offset{};
    };

    struct StructureRecord {
        StructureInfo             info;
        std::int32_t              gridMin[3]{};
        std::uint8_t              flags{};
        ChunkRef                  flat{};
        std::vector<ChunkRef>     chunks;
        std::vector<LiquidEntry>  liquids;
        std::vector<BlockEntityInput> blockEntities;
    };

    [[nodiscard]] bool parsePalette(std::vector<std::uint8_t> const& raw);
    [[nodiscard]] bool parseManifest();
    [[nodiscard]] bool parseLiquids(std::vector<std::uint8_t> const& raw);
    [[nodiscard]] bool parseBlockEntities(std::vector<std::uint8_t> const& raw);
    [[nodiscard]] bool decodeChunk(ChunkRef const& ref, std::vector<std::uint32_t>& ids,
                                   std::uint8_t& dx, std::uint8_t& dy, std::uint8_t& dz) const;

    std::vector<std::uint8_t>                    mFile;
    std::vector<std::uint8_t>                    mManifest;
    std::vector<std::vector<std::uint8_t>>       mPacks;
    std::vector<std::vector<PaletteItem>>        mPalettes; // 按结构分开
    std::vector<StructureRecord>                 mStructures;
};

} // namespace sgpk
