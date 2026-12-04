#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace gamemod_tacz {

namespace detail {

[[nodiscard]] inline std::string toAsciiLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char const ch : text) {
        auto const uch = static_cast<unsigned char>(ch);
        if (uch >= static_cast<unsigned char>('A') && uch <= static_cast<unsigned char>('Z')) {
            out.push_back(static_cast<char>(uch + 32u));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

template <typename T>
inline void jsonReadValue(nlohmann::json const& j, char const* key, T& target) {
    if (!j.is_object()) {
        return;
    }
    auto const it = j.find(key);
    if (it == j.end() || it->is_null()) {
        return;
    }
    if constexpr (std::is_same_v<T, bool>) {
        if (it->is_boolean()) {
            target = it->get<bool>();
        }
    } else if constexpr (std::is_integral_v<T>) {
        if (it->is_number()) {
            target = it->get<T>();
        }
    } else if constexpr (std::is_floating_point_v<T>) {
        if (it->is_number()) {
            target = it->get<T>();
        }
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (it->is_string()) {
            target = it->get<std::string>();
        }
    } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
        if (it->is_array()) {
            std::vector<std::string> values;
            values.reserve(it->size());
            for (auto const& elem : *it) {
                if (elem.is_string()) {
                    values.push_back(elem.get<std::string>());
                }
            }
            target = std::move(values);
        }
    } else {
        if (it->is_object()) {
            target = it->get<T>();
        }
    }
}

} // namespace detail

struct Location {
    int   dimension = 0;
    float x         = 0.0f;
    float y         = 0.0f;
    float z         = 0.0f;
    float yaw       = 0.0f;
    float pitch     = 0.0f;

    [[nodiscard]] float distanceSqTo(Location const& other) const noexcept {
        if (dimension != other.dimension) {
            return std::numeric_limits<float>::infinity();
        }
        float const dx = x - other.x;
        float const dy = y - other.y;
        float const dz = z - other.z;
        return dx * dx + dy * dy + dz * dz;
    }

    [[nodiscard]] float distanceTo(Location const& other) const noexcept {
        float const sq = distanceSqTo(other);
        return std::isinf(sq) ? sq : std::sqrt(sq);
    }

    [[nodiscard]] bool operator==(Location const&) const noexcept = default;
};

struct BlockLocation {
    int dimension = 0;
    int x         = 0;
    int y         = 0;
    int z         = 0;

    [[nodiscard]] bool operator==(BlockLocation const&) const noexcept = default;
};

struct ArenaBounds {
    bool  enabled             = false;
    int   dimension           = 0;
    float minX                = 0.0f;
    float minY                = -64.0f;
    float minZ                = 0.0f;
    float maxX                = 0.0f;
    float maxY                = 320.0f;
    float maxZ                = 0.0f;
    int   outOfBoundsGraceSec = 5;

    [[nodiscard]] bool contains(int dim, float px, float py, float pz) const noexcept {
        if (!enabled) {
            return true;
        }
        float const loX = std::min(minX, maxX);
        float const hiX = std::max(minX, maxX);
        float const loY = std::min(minY, maxY);
        float const hiY = std::max(minY, maxY);
        float const loZ = std::min(minZ, maxZ);
        float const hiZ = std::max(minZ, maxZ);
        return dim == dimension && px >= loX && px <= hiX && py >= loY && py <= hiY && pz >= loZ && pz <= hiZ;
    }

    [[nodiscard]] bool contains(Location const& loc) const noexcept {
        return contains(loc.dimension, loc.x, loc.y, loc.z);
    }

    void normalize() noexcept {
        if (minX > maxX) {
            std::swap(minX, maxX);
        }
        if (minY > maxY) {
            std::swap(minY, maxY);
        }
        if (minZ > maxZ) {
            std::swap(minZ, maxZ);
        }
    }

    [[nodiscard]] bool operator==(ArenaBounds const&) const noexcept = default;
};

struct GlobalLobbyConfig {
    bool     configured       = false;
    Location spawn{};
    bool     protectLobby     = true;
    bool     healOnReturn     = true;
    bool     giveLobbyCompass = false;

    [[nodiscard]] bool operator==(GlobalLobbyConfig const&) const noexcept = default;
};

enum class ClientDeviceCategory : uint8_t {
    Desktop = 0,
    Mobile  = 1,
    Console = 2,
    Unknown = 3,
};

enum class UiStylePreference : uint8_t {
    Auto  = 0,
    Chest = 1,
    Form  = 2,
};

enum class EffectiveUiMode : uint8_t {
    Chest = 0,
    Form  = 1,
};

[[nodiscard]] inline std::string_view toString(ClientDeviceCategory category) noexcept {
    switch (category) {
    case ClientDeviceCategory::Desktop:
        return "desktop";
    case ClientDeviceCategory::Mobile:
        return "mobile";
    case ClientDeviceCategory::Console:
        return "console";
    case ClientDeviceCategory::Unknown:
        return "unknown";
    }
    return "unknown";
}

[[nodiscard]] inline std::string_view toString(UiStylePreference pref) noexcept {
    switch (pref) {
    case UiStylePreference::Auto:
        return "auto";
    case UiStylePreference::Chest:
        return "chest";
    case UiStylePreference::Form:
        return "form";
    }
    return "auto";
}

[[nodiscard]] inline std::optional<UiStylePreference> parseUiStylePreference(std::string_view text) noexcept {
    auto const lower = detail::toAsciiLower(text);
    if (lower == "auto") {
        return UiStylePreference::Auto;
    }
    if (lower == "chest") {
        return UiStylePreference::Chest;
    }
    if (lower == "form") {
        return UiStylePreference::Form;
    }
    return std::nullopt;
}

[[nodiscard]] inline std::string_view toString(EffectiveUiMode mode) noexcept {
    switch (mode) {
    case EffectiveUiMode::Chest:
        return "chest";
    case EffectiveUiMode::Form:
        return "form";
    }
    return "form";
}

[[nodiscard]] inline std::optional<EffectiveUiMode> parseEffectiveUiMode(std::string_view text) noexcept {
    auto const lower = detail::toAsciiLower(text);
    if (lower == "chest") {
        return EffectiveUiMode::Chest;
    }
    if (lower == "form") {
        return EffectiveUiMode::Form;
    }
    return std::nullopt;
}

// --- JSON serialization (defensive, never throws on missing optional fields) ---

inline void to_json(nlohmann::json& j, UiStylePreference pref) {
    j = std::string(toString(pref));
}

inline void from_json(nlohmann::json const& j, UiStylePreference& pref) {
    if (j.is_string()) {
        if (auto parsed = parseUiStylePreference(j.get<std::string>()); parsed.has_value()) {
            pref = *parsed;
        }
    }
}

inline void to_json(nlohmann::json& j, EffectiveUiMode mode) {
    j = std::string(toString(mode));
}

inline void from_json(nlohmann::json const& j, EffectiveUiMode& mode) {
    if (j.is_string()) {
        if (auto parsed = parseEffectiveUiMode(j.get<std::string>()); parsed.has_value()) {
            mode = *parsed;
        }
    }
}

inline void to_json(nlohmann::json& j, Location const& loc) {
    j = nlohmann::json{
        {"dimension", loc.dimension},
        {"x",         loc.x        },
        {"y",         loc.y        },
        {"z",         loc.z        },
        {"yaw",       loc.yaw      },
        {"pitch",     loc.pitch    },
    };
}

inline void from_json(nlohmann::json const& j, Location& loc) {
    loc = Location{};
    detail::jsonReadValue(j, "dimension", loc.dimension);
    detail::jsonReadValue(j, "x", loc.x);
    detail::jsonReadValue(j, "y", loc.y);
    detail::jsonReadValue(j, "z", loc.z);
    detail::jsonReadValue(j, "yaw", loc.yaw);
    detail::jsonReadValue(j, "pitch", loc.pitch);
}

inline void to_json(nlohmann::json& j, BlockLocation const& loc) {
    j = nlohmann::json{
        {"dimension", loc.dimension},
        {"x",         loc.x        },
        {"y",         loc.y        },
        {"z",         loc.z        },
    };
}

inline void from_json(nlohmann::json const& j, BlockLocation& loc) {
    loc = BlockLocation{};
    detail::jsonReadValue(j, "dimension", loc.dimension);
    detail::jsonReadValue(j, "x", loc.x);
    detail::jsonReadValue(j, "y", loc.y);
    detail::jsonReadValue(j, "z", loc.z);
}

inline void to_json(nlohmann::json& j, ArenaBounds const& bounds) {
    j = nlohmann::json{
        {"enabled",             bounds.enabled            },
        {"dimension",           bounds.dimension          },
        {"minX",                bounds.minX               },
        {"minY",                bounds.minY               },
        {"minZ",                bounds.minZ               },
        {"maxX",                bounds.maxX               },
        {"maxY",                bounds.maxY               },
        {"maxZ",                bounds.maxZ               },
        {"outOfBoundsGraceSec", bounds.outOfBoundsGraceSec},
    };
}

inline void from_json(nlohmann::json const& j, ArenaBounds& bounds) {
    bounds = ArenaBounds{};
    detail::jsonReadValue(j, "enabled", bounds.enabled);
    detail::jsonReadValue(j, "dimension", bounds.dimension);
    detail::jsonReadValue(j, "minX", bounds.minX);
    detail::jsonReadValue(j, "minY", bounds.minY);
    detail::jsonReadValue(j, "minZ", bounds.minZ);
    detail::jsonReadValue(j, "maxX", bounds.maxX);
    detail::jsonReadValue(j, "maxY", bounds.maxY);
    detail::jsonReadValue(j, "maxZ", bounds.maxZ);
    if (j.is_object() && j.contains("outOfBoundsGraceSec")) {
        detail::jsonReadValue(j, "outOfBoundsGraceSec", bounds.outOfBoundsGraceSec);
    } else {
        detail::jsonReadValue(j, "outOfBoundsGraceS", bounds.outOfBoundsGraceSec);
    }
}

inline void to_json(nlohmann::json& j, GlobalLobbyConfig const& cfg) {
    j = nlohmann::json{
        {"configured",       cfg.configured      },
        {"spawn",            cfg.spawn           },
        {"protectLobby",     cfg.protectLobby    },
        {"healOnReturn",     cfg.healOnReturn    },
        {"giveLobbyCompass", cfg.giveLobbyCompass},
    };
}

inline void from_json(nlohmann::json const& j, GlobalLobbyConfig& cfg) {
    cfg = GlobalLobbyConfig{};
    detail::jsonReadValue(j, "configured", cfg.configured);
    detail::jsonReadValue(j, "spawn", cfg.spawn);
    detail::jsonReadValue(j, "protectLobby", cfg.protectLobby);
    detail::jsonReadValue(j, "healOnReturn", cfg.healOnReturn);
    detail::jsonReadValue(j, "giveLobbyCompass", cfg.giveLobbyCompass);
}

} // namespace gamemod_tacz
