#pragma once

// SGPK 写入端的可复用部件：调色板段编码、哈希与压缩体积估算。
// 仅供 SgpkWriter.cpp 与调试工具使用，不属于公开 API。

#include "sgpk/SgpkFormat.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace sgpk::parts {

[[nodiscard]] std::int32_t floorDiv16(std::int32_t value);

[[nodiscard]] std::vector<std::uint8_t> encodePaletteSection(std::span<StructureInput const> structures);

[[nodiscard]] std::uint64_t hashBytes(std::vector<std::uint8_t> const& body);

// 多条记录拼接后用 raw deflate 压缩的大小；失败时退化为原始字节数。
[[nodiscard]] std::size_t compressedSize(std::vector<std::vector<std::uint8_t>> const& bodies);

// 附加层与方块实体段（按结构顺序），没有数据时对应段省略。
struct ExtraSections {
    std::vector<std::uint8_t> liquid;
    std::vector<std::uint8_t> blockEntity;
    bool                      anyLiquid{};
    bool                      anyBlockEntity{};
};

[[nodiscard]] bool encodeExtras(std::span<StructureInput const> structures, ExtraSections& out,
                                std::string& error);

} // namespace sgpk::parts
