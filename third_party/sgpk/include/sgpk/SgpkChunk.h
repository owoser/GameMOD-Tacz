#pragma once

// SGPK 记录编码：区块记录（裁剪尺寸）与整条位打包记录。
// 记录首字节是 mode：
//   0=均匀、1=局部调色板位打包、2=线性 RLE、3=列式 RLE、
//   6=稀疏列表、7=全局调色板位打包；5=整条（结构级）。

#include "sgpk/SgpkDetail.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgpk::detail {

inline constexpr std::uint8_t kModeUniform   = 0;
inline constexpr std::uint8_t kModeBitpack   = 1;
inline constexpr std::uint8_t kModeRle       = 2;
inline constexpr std::uint8_t kModeColumns   = 3;
inline constexpr std::uint8_t kModeFlat      = 5;
inline constexpr std::uint8_t kModeSparse    = 6;
inline constexpr std::uint8_t kModeGlobalIds = 7;

// 区块记录：ids 按 (y,z,x) 排列，长度为 dx*dy*dz；globalCount 是结构调色板项数。
inline std::vector<std::uint8_t> encodeChunk(std::vector<std::uint32_t> const& ids, std::uint8_t dx,
                                             std::uint8_t dy, std::uint8_t dz,
                                             std::uint32_t globalCount) {
    auto withDims = [&](std::uint8_t mode) {
        std::vector<std::uint8_t> out;
        out.push_back(mode);
        out.push_back(dx);
        out.push_back(dy);
        out.push_back(dz);
        return out;
    };

    std::vector<std::uint8_t> best;
    bool uniform = true;
    for (auto const id : ids) {
        if (id != ids.front()) {
            uniform = false;
            break;
        }
    }
    if (uniform) {
        best = withDims(kModeUniform);
        putU32(best, ids.front());
        return best;
    }

    std::unordered_map<std::uint32_t, std::uint16_t> local;
    std::vector<std::uint16_t>                       localIds(ids.size(), 0);
    std::size_t                                      transitions = 0;
    std::size_t                                      nonDefault  = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        auto [it, inserted] = local.try_emplace(ids[i], static_cast<std::uint16_t>(local.size()));
        localIds[i]         = it->second;
        if (i != 0 && localIds[i] != localIds[i - 1]) ++transitions;
        if (ids[i] != 0) ++nonDefault;
    }
    std::vector<std::uint32_t> order(local.size());
    for (auto const& [id, index] : local) {
        order[index] = id;
    }

    std::vector<std::uint8_t> tableBytes;
    putU16(tableBytes, static_cast<std::uint16_t>(order.size()));
    for (auto const id : order) {
        putVarint(tableBytes, id);
    }

    auto asMode = [&](std::uint8_t mode) {
        auto out = withDims(mode);
        out.insert(out.end(), tableBytes.begin(), tableBytes.end());
        return out;
    };

    // 局部调色板位打包（兜底）
    {
        auto out  = asMode(kModeBitpack);
        auto bits = ceilLog2(order.size());
        out.push_back(static_cast<std::uint8_t>(bits));
        packBits(out, localIds, bits);
        best = std::move(out);
    }
    // 线性 RLE
    if (transitions < ids.size() / 2) {
        auto out = asMode(kModeRle);
        for (std::size_t i = 0; i < ids.size();) {
            std::size_t j = i + 1;
            while (j < ids.size() && localIds[j] == localIds[i]) ++j;
            putVarint(out, j - i);
            putVarint(out, localIds[i]);
            i = j;
        }
        if (out.size() < best.size()) best = std::move(out);
    }
    // 列式 RLE
    if (order.size() <= 32) {
        auto out = asMode(kModeColumns);
        for (std::uint8_t z = 0; z < dz; ++z) {
            for (std::uint8_t x = 0; x < dx; ++x) {
                std::uint8_t y = 0;
                while (y < dy) {
                    auto const base = static_cast<std::size_t>((y * dz + z) * dx + x);
                    auto const id   = localIds[base];
                    std::uint8_t run = 1;
                    while (y + run < dy
                           && localIds[static_cast<std::size_t>(((y + run) * dz + z) * dx + x)] == id) {
                        ++run;
                    }
                    putVarint(out, run);
                    putVarint(out, id);
                    y += run;
                }
            }
        }
        if (out.size() < best.size()) best = std::move(out);
    }
    // 稀疏列表：非默认格很少时只写这些格
    if (nonDefault <= 16 && nonDefault < ids.size() / 8) {
        auto out = withDims(kModeSparse);
        putU16(out, static_cast<std::uint16_t>(nonDefault));
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] == 0) continue;
            putVarint(out, i);
            putVarint(out, ids[i]);
        }
        if (out.size() < best.size()) best = std::move(out);
    }
    // 全局调色板位打包：局部状态接近全局时省掉局部表，并保持与 deflate 的长程匹配
    if (order.size() >= 8 && globalCount > 1 && globalCount <= 65535
        && order.size() * 2 >= globalCount) {
        auto out  = withDims(kModeGlobalIds);
        auto bits = static_cast<std::uint8_t>(ceilLog2(globalCount));
        out.push_back(bits);
        std::vector<std::uint16_t> globalIds(ids.size(), 0);
        for (std::size_t i = 0; i < ids.size(); ++i) globalIds[i] = static_cast<std::uint16_t>(ids[i]);
        packBits(out, globalIds, bits);
        if (out.size() < best.size()) best = std::move(out);
    }
    return best;
}

// 解区块记录：输出 ids（长度 dx*dy*dz）与裁剪尺寸。
inline bool decodeChunkBody(std::uint8_t const* data, std::size_t size, std::vector<std::uint32_t>& out,
                            std::uint8_t& dx, std::uint8_t& dy, std::uint8_t& dz) {
    Cursor cursor(data, size);
    std::uint8_t mode = 0;
    if (!cursor.u8(mode) || !cursor.u8(dx) || !cursor.u8(dy) || !cursor.u8(dz)) return false;
    if (dx == 0 || dy == 0 || dz == 0 || dx > 16 || dy > 16 || dz > 16) return false;
    auto const cells = static_cast<std::size_t>(dx) * dy * dz;
    out.assign(cells, 0);
    if (mode == kModeUniform) {
        std::uint32_t id = 0;
        if (!cursor.u32(id)) return false;
        out.assign(cells, id);
        return true;
    }
    if (mode == kModeSparse) {
        std::uint16_t count = 0;
        if (!cursor.u16(count)) return false;
        for (std::uint16_t i = 0; i < count; ++i) {
            std::uint64_t index = 0, id = 0;
            if (!cursor.varint(index) || !cursor.varint(id)) return false;
            if (index >= out.size()) return false;
            out[static_cast<std::size_t>(index)] = static_cast<std::uint32_t>(id);
        }
        return true;
    }
    if (mode == kModeGlobalIds) {
        std::uint8_t width = 0;
        if (!cursor.u8(width) || width == 0 || width > 16) return false;
        std::uint64_t acc  = 0;
        unsigned      bits = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            while (bits < width) {
                std::uint8_t byte = 0;
                if (!cursor.u8(byte)) return false;
                acc |= static_cast<std::uint64_t>(byte) << bits;
                bits += 8;
            }
            out[i] = static_cast<std::uint32_t>(acc & ((1ull << width) - 1));
            acc >>= width;
            bits -= width;
        }
        return true;
    }
    std::uint16_t count = 0;
    if (!cursor.u16(count) || count == 0) return false;
    std::vector<std::uint32_t> table(count, 0);
    for (auto& v : table) {
        std::uint64_t raw = 0;
        if (!cursor.varint(raw)) return false;
        v = static_cast<std::uint32_t>(raw);
    }
    if (mode == kModeBitpack) {
        std::uint8_t width = 0;
        if (!cursor.u8(width) || width == 0 || width > 32) return false;
        std::uint64_t acc  = 0;
        unsigned      bits = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            while (bits < width) {
                std::uint8_t byte = 0;
                if (!cursor.u8(byte)) return false;
                acc |= static_cast<std::uint64_t>(byte) << bits;
                bits += 8;
            }
            auto const index = static_cast<std::size_t>(acc & ((1ull << width) - 1));
            if (index >= table.size()) return false;
            out[i] = table[index];
            acc >>= width;
            bits -= width;
        }
        return true;
    }
    if (mode == kModeRle) {
        std::size_t pos = 0;
        while (pos < out.size()) {
            std::uint64_t run = 0, index = 0;
            if (!cursor.varint(run) || !cursor.varint(index)) return false;
            if (run == 0 || index >= table.size() || pos + run > out.size()) return false;
            for (std::uint64_t k = 0; k < run; ++k) out[pos + static_cast<std::size_t>(k)] = table[index];
            pos += static_cast<std::size_t>(run);
        }
        return true;
    }
    if (mode == kModeColumns) {
        for (std::uint8_t z = 0; z < dz; ++z) {
            for (std::uint8_t x = 0; x < dx; ++x) {
                std::uint8_t y = 0;
                while (y < dy) {
                    std::uint64_t run = 0, index = 0;
                    if (!cursor.varint(run) || !cursor.varint(index)) return false;
                    if (run == 0 || index >= table.size() || y + run > dy) return false;
                    for (std::uint64_t k = 0; k < run; ++k) {
                        out[static_cast<std::size_t>(((y + k) * dz + z) * dx + x)] = table[index];
                    }
                    y = static_cast<std::uint8_t>(y + run);
                }
            }
        }
        return true;
    }
    return false;
}

// 整条记录：按结构线性下标顺序位打包整个体积（mode 5）。
inline std::vector<std::uint8_t> encodeFlat(std::vector<std::int32_t> const& grid,
                                            std::size_t paletteCount) {
    std::vector<std::uint8_t> out;
    out.push_back(kModeFlat);
    auto const width = static_cast<std::uint8_t>(ceilLog2(paletteCount == 0 ? 1 : paletteCount));
    out.push_back(width);
    std::vector<std::uint16_t> ids(grid.size(), 0);
    for (std::size_t i = 0; i < grid.size(); ++i) {
        ids[i] = grid[i] < 0 ? 0 : static_cast<std::uint16_t>(grid[i]);
    }
    packBits(out, ids, width);
    return out;
}

inline bool decodeFlatBody(std::uint8_t const* data, std::size_t size, std::size_t volume,
                           std::vector<std::int32_t>& grid) {
    Cursor cursor(data, size);
    std::uint8_t mode = 0, width = 0;
    if (!cursor.u8(mode) || mode != kModeFlat || !cursor.u8(width) || width == 0 || width > 16) {
        return false;
    }
    grid.assign(volume, -1);
    std::uint64_t acc  = 0;
    unsigned      bits = 0;
    for (std::size_t i = 0; i < volume; ++i) {
        while (bits < width) {
            std::uint8_t byte = 0;
            if (!cursor.u8(byte)) return false;
            acc |= static_cast<std::uint64_t>(byte) << bits;
            bits += 8;
        }
        auto const id = static_cast<std::int32_t>(acc & ((1ull << width) - 1));
        grid[i] = id == 0 ? -1 : id;
        acc >>= width;
        bits -= width;
    }
    return true;
}

} // namespace sgpk::detail
