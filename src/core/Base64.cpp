#include "core/Base64.h"

#include <array>
#include <cstddef>

namespace gamemod_tacz {

namespace {

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

constexpr std::array<int8_t, 256> makeDecodeTable() noexcept {
    std::array<int8_t, 256> table{};
    for (auto& entry : table) {
        entry = -1;
    }
    for (int i = 0; i < 64; ++i) {
        table[static_cast<unsigned char>(kAlphabet[i])] = static_cast<int8_t>(i);
    }
    return table;
}

constexpr auto kDecodeTable = makeDecodeTable();

[[nodiscard]] constexpr bool isAsciiWhitespace(unsigned char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

[[nodiscard]] std::string encodeRaw(uint8_t const* data, size_t len) {
    if (len == 0) {
        return {};
    }

    std::string out;
    out.reserve(((len + 2) / 3) * 4);

    size_t i = 0;
    while (i + 3 <= len) {
        uint32_t const triple = (static_cast<uint32_t>(data[i]) << 16u) | (static_cast<uint32_t>(data[i + 1]) << 8u)
                              | static_cast<uint32_t>(data[i + 2]);
        out.push_back(kAlphabet[(triple >> 18u) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 12u) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 6u) & 0x3Fu]);
        out.push_back(kAlphabet[triple & 0x3Fu]);
        i += 3;
    }

    size_t const rem = len - i;
    if (rem == 1) {
        uint32_t const triple = static_cast<uint32_t>(data[i]) << 16u;
        out.push_back(kAlphabet[(triple >> 18u) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 12u) & 0x3Fu]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        uint32_t const triple =
            (static_cast<uint32_t>(data[i]) << 16u) | (static_cast<uint32_t>(data[i + 1]) << 8u);
        out.push_back(kAlphabet[(triple >> 18u) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 12u) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 6u) & 0x3Fu]);
        out.push_back('=');
    }

    return out;
}

} // namespace

std::string base64Encode(std::string_view data) {
    return encodeRaw(reinterpret_cast<uint8_t const*>(data.data()), data.size());
}

std::string base64EncodeBytes(std::vector<uint8_t> const& data) {
    return encodeRaw(data.data(), data.size());
}

std::optional<std::vector<uint8_t>> base64DecodeBytes(std::string_view encoded) {
    std::string cleaned;
    cleaned.reserve(encoded.size());
    for (char const ch : encoded) {
        auto const uch = static_cast<unsigned char>(ch);
        if (!isAsciiWhitespace(uch)) {
            cleaned.push_back(ch);
        }
    }

    if (cleaned.empty()) {
        return std::vector<uint8_t>{};
    }

    if ((cleaned.size() % 4u) != 0u) {
        return std::nullopt;
    }

    size_t const totalLen = cleaned.size();
    size_t       padCount = 0;
    if (cleaned[totalLen - 1] == '=') {
        ++padCount;
        if (cleaned[totalLen - 2] == '=') {
            ++padCount;
        }
    }

    std::vector<uint8_t> out;
    out.reserve((totalLen / 4u) * 3u - padCount);

    for (size_t i = 0; i < totalLen; i += 4) {
        bool const isLastQuantum = (i + 4 == totalLen);

        unsigned char const ch0 = static_cast<unsigned char>(cleaned[i]);
        unsigned char const ch1 = static_cast<unsigned char>(cleaned[i + 1]);
        unsigned char const ch2 = static_cast<unsigned char>(cleaned[i + 2]);
        unsigned char const ch3 = static_cast<unsigned char>(cleaned[i + 3]);

        int8_t const v0 = kDecodeTable[ch0];
        int8_t const v1 = kDecodeTable[ch1];
        if (v0 < 0 || v1 < 0) {
            return std::nullopt;
        }

        if (ch2 == '=') {
            if (!isLastQuantum || ch3 != '=') {
                return std::nullopt;
            }
            if ((v1 & 0x0F) != 0) {
                return std::nullopt;
            }
            uint32_t const val = (static_cast<uint32_t>(v0) << 18u) | (static_cast<uint32_t>(v1) << 12u);
            out.push_back(static_cast<uint8_t>((val >> 16u) & 0xFFu));
            break;
        }

        int8_t const v2 = kDecodeTable[ch2];
        if (v2 < 0) {
            return std::nullopt;
        }

        if (ch3 == '=') {
            if (!isLastQuantum) {
                return std::nullopt;
            }
            if ((v2 & 0x03) != 0) {
                return std::nullopt;
            }
            uint32_t const val = (static_cast<uint32_t>(v0) << 18u) | (static_cast<uint32_t>(v1) << 12u)
                               | (static_cast<uint32_t>(v2) << 6u);
            out.push_back(static_cast<uint8_t>((val >> 16u) & 0xFFu));
            out.push_back(static_cast<uint8_t>((val >> 8u) & 0xFFu));
            break;
        }

        int8_t const v3 = kDecodeTable[ch3];
        if (v3 < 0) {
            return std::nullopt;
        }

        uint32_t const val = (static_cast<uint32_t>(v0) << 18u) | (static_cast<uint32_t>(v1) << 12u)
                           | (static_cast<uint32_t>(v2) << 6u) | static_cast<uint32_t>(v3);
        out.push_back(static_cast<uint8_t>((val >> 16u) & 0xFFu));
        out.push_back(static_cast<uint8_t>((val >> 8u) & 0xFFu));
        out.push_back(static_cast<uint8_t>(val & 0xFFu));
    }

    return out;
}

std::optional<std::string> base64Decode(std::string_view encoded) {
    auto bytes = base64DecodeBytes(encoded);
    if (!bytes.has_value()) {
        return std::nullopt;
    }
    return std::string(reinterpret_cast<char const*>(bytes->data()), bytes->size());
}

} // namespace gamemod_tacz
