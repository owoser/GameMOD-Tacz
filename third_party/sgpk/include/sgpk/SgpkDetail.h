#pragma once

// SGPK 编解码的内部辅助：小端读写、varint、位打包、miniz 封装。
// 区块/整条记录的具体编码在 SgpkChunk.h，只在 core/sgpk 内部使用。

#include <miniz/miniz.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace sgpk::detail {

inline void putU8(std::vector<std::uint8_t>& out, std::uint8_t v) { out.push_back(v); }

inline void putU16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}

inline void putU32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
    }
}

inline void putU64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
    }
}

inline void putI32(std::vector<std::uint8_t>& out, std::int32_t v) {
    putU32(out, static_cast<std::uint32_t>(v));
}

inline void putVarint(std::vector<std::uint8_t>& out, std::uint64_t v) {
    while (true) {
        auto const byte = static_cast<std::uint8_t>(v & 0x7F);
        v >>= 7;
        out.push_back(static_cast<std::uint8_t>(byte | (v != 0 ? 0x80 : 0x00)));
        if (v == 0) {
            return;
        }
    }
}

inline void putString(std::vector<std::uint8_t>& out, std::string const& text) {
    putU16(out, static_cast<std::uint16_t>(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}

// 只读游标：所有读取都带边界检查，损坏文件返回 false 而不是越界。
class Cursor {
public:
    Cursor(std::uint8_t const* data, std::size_t size) : mData(data), mSize(size) {}
    explicit Cursor(std::vector<std::uint8_t> const& data) : Cursor(data.data(), data.size()) {}

    [[nodiscard]] std::size_t pos() const noexcept { return mPos; }
    [[nodiscard]] std::size_t remaining() const noexcept { return mSize - mPos; }
    [[nodiscard]] bool        good() const noexcept { return mOk; }

    bool u8(std::uint8_t& v) {
        if (!need(1)) return false;
        v = mData[mPos++];
        return true;
    }

    bool u16(std::uint16_t& v) {
        if (!need(2)) return false;
        v = static_cast<std::uint16_t>(mData[mPos] | (mData[mPos + 1] << 8));
        mPos += 2;
        return true;
    }

    bool u32(std::uint32_t& v) {
        if (!need(4)) return false;
        v = static_cast<std::uint32_t>(mData[mPos]) | (static_cast<std::uint32_t>(mData[mPos + 1]) << 8)
          | (static_cast<std::uint32_t>(mData[mPos + 2]) << 16) | (static_cast<std::uint32_t>(mData[mPos + 3]) << 24);
        mPos += 4;
        return true;
    }

    bool u64(std::uint64_t& v) {
        if (!need(8)) return false;
        v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<std::uint64_t>(mData[mPos + static_cast<std::size_t>(i)]) << (8 * i);
        }
        mPos += 8;
        return true;
    }

    bool i32(std::int32_t& v) {
        std::uint32_t raw = 0;
        if (!u32(raw)) return false;
        v = static_cast<std::int32_t>(raw);
        return true;
    }

    bool varint(std::uint64_t& v) {
        v = 0;
        for (unsigned shift = 0; shift < 64; shift += 7) {
            std::uint8_t byte = 0;
            if (!u8(byte)) return false;
            v |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
            if ((byte & 0x80) == 0) return true;
        }
        mOk = false;
        return false;
    }

    bool str(std::string& out) {
        std::uint16_t len = 0;
        if (!u16(len) || !need(len)) return false;
        out.assign(reinterpret_cast<char const*>(mData + mPos), len);
        mPos += len;
        return true;
    }

    bool skip(std::size_t count) { return need(count) && ((mPos += count), true); }

    bool bytes(std::size_t count, std::uint8_t const*& out) {
        if (!need(count)) return false;
        out = mData + mPos;
        mPos += count;
        return true;
    }

private:
    bool need(std::size_t count) {
        if (!mOk || mPos + count > mSize) {
            mOk = false;
            return false;
        }
        return true;
    }

    std::uint8_t const* mData{};
    std::size_t         mSize{};
    std::size_t         mPos{};
    bool                mOk{true};
};

inline std::uint32_t crc32(std::uint8_t const* data, std::size_t size) {
    return static_cast<std::uint32_t>(mz_crc32(0, data, static_cast<unsigned long>(size)));
}

inline bool deflateRawLevel(std::uint8_t const* data, std::size_t size, std::vector<std::uint8_t>& out,
                            int level) {
    if (size > 0xFFFFFFFFull) {
        return false;
    }
    mz_stream stream{};
    if (mz_deflateInit2(&stream, level, MZ_DEFLATED, -MZ_DEFAULT_WINDOW_BITS, 9, MZ_DEFAULT_STRATEGY)
        != MZ_OK) {
        return false;
    }
    std::vector<std::uint8_t> buffer(64 * 1024, 0);
    stream.next_in  = const_cast<std::uint8_t*>(data);
    stream.avail_in = static_cast<unsigned int>(size);
    int status      = MZ_OK;
    do {
        stream.next_out  = buffer.data();
        stream.avail_out = static_cast<unsigned int>(buffer.size());
        status           = mz_deflate(&stream, MZ_FINISH);
        if (status != MZ_OK && status != MZ_STREAM_END && status != MZ_BUF_ERROR) {
            mz_deflateEnd(&stream);
            return false;
        }
        out.insert(out.end(), buffer.begin(),
                   buffer.begin() + (static_cast<std::ptrdiff_t>(buffer.size()) - stream.avail_out));
    } while (status != MZ_STREAM_END);
    mz_deflateEnd(&stream);
    return true;
}

inline bool deflateRaw(std::uint8_t const* data, std::size_t size, std::vector<std::uint8_t>& out) {
    return deflateRawLevel(data, size, out, MZ_BEST_COMPRESSION);
}

inline bool inflateRaw(std::uint8_t const* data, std::size_t size, std::size_t rawSize,
                       std::vector<std::uint8_t>& out) {
    if (size > 0xFFFFFFFFull || rawSize > 0xFFFFFFFFull) {
        return false;
    }
    if (rawSize == 0) {
        return size == 0;
    }
    out.assign(rawSize, 0);
    mz_stream stream{};
    if (mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) {
        return false;
    }
    stream.next_in   = const_cast<std::uint8_t*>(data);
    stream.avail_in  = static_cast<unsigned int>(size);
    stream.next_out  = out.data();
    stream.avail_out = static_cast<unsigned int>(rawSize);
    auto const status = mz_inflate(&stream, MZ_FINISH);
    mz_inflateEnd(&stream);
    return status == MZ_STREAM_END;
}

inline unsigned ceilLog2(std::size_t n) {
    unsigned bits = 1;
    while ((static_cast<std::size_t>(1) << bits) < n && bits < 32) {
        ++bits;
    }
    return bits;
}

inline void packBits(std::vector<std::uint8_t>& out, std::vector<std::uint16_t> const& ids, unsigned width) {
    std::uint64_t acc  = 0;
    unsigned      bits = 0;
    for (auto const id : ids) {
        acc |= static_cast<std::uint64_t>(id) << bits;
        bits += width;
        while (bits >= 8) {
            out.push_back(static_cast<std::uint8_t>(acc & 0xFF));
            acc >>= 8;
            bits -= 8;
        }
    }
    if (bits != 0) {
        out.push_back(static_cast<std::uint8_t>(acc & 0xFF));
    }
}

} // namespace sgpk::detail
