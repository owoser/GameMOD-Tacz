#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gamemod_tacz {

[[nodiscard]] std::string                           base64Encode(std::string_view data);
[[nodiscard]] std::optional<std::string>            base64Decode(std::string_view encoded);
[[nodiscard]] std::string                           base64EncodeBytes(std::vector<uint8_t> const& data);
[[nodiscard]] std::optional<std::vector<uint8_t>>   base64DecodeBytes(std::string_view encoded);

} // namespace gamemod_tacz
