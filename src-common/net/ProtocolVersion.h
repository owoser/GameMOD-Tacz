#pragma once

#include <cstdint>
#include <string_view>

namespace gamemod_tacz::net {

inline constexpr std::uint32_t kProtocolVersion        = 1;
inline constexpr std::uint32_t kMinProtocolVersion     = 1;
inline constexpr std::size_t   kMaxShortStringBytes    = 256;
inline constexpr std::size_t   kMaxJsonPayloadBytes    = 256 * 1024;
inline constexpr std::string_view kProtocolNamespace   = "bedrockops";

namespace CapabilityFlags {
inline constexpr std::uint32_t kUiNative     = 1u << 0;
inline constexpr std::uint32_t kFpsHud       = 1u << 1;
inline constexpr std::uint32_t kRttProbe     = 1u << 2;
inline constexpr std::uint32_t kTaczSdk      = 1u << 3;
inline constexpr std::uint32_t kAll          = kUiNative | kFpsHud | kRttProbe | kTaczSdk;
} // namespace CapabilityFlags

} // namespace gamemod_tacz::net
