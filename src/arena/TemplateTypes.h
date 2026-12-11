#pragma once

#include "sgpk/SgpkFormat.h"

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gamemod_tacz {

// All coordinates are offsets from the template's minimum corner. The slot supplies the dimension.
struct TemplateBlockPos {
    int x{};
    int y{};
    int z{};

    auto operator<=>(TemplateBlockPos const&) const noexcept = default;
};

struct TemplatePoint {
    float x{};
    float y{};
    float z{};
    float yaw{};
    float pitch{};

    bool operator==(TemplatePoint const&) const noexcept = default;
};

struct ArenaTemplateMeta {
    std::string                   id;
    std::string                   displayName;
    std::string                   author;
    int                           sizeX{};
    int                           sizeY{};
    int                           sizeZ{};
    bool                          largeMap{};
    std::vector<std::string>      supportedModes;
    int                           maxPlayers{16};
    bool                          allowExplosionDestroy{};
    bool                          allowGlassBreak{};
    bool                          maintenance = false;
    TemplatePoint                 gatherRel;
    std::vector<TemplatePoint>    redSpawnsRel;
    std::vector<TemplatePoint>    blueSpawnsRel;
    std::vector<TemplatePoint>    objectivePointsRel;
    std::vector<TemplatePoint>    ffaSpawnsRel;
    std::vector<TemplateBlockPos> containerRelPositions;

    [[nodiscard]] bool validate(std::string* outError = nullptr) const;
    bool operator==(ArenaTemplateMeta const&) const = default;
};

// SGPK/Bedrock dense grid: Z changes fastest, then Y, then X.
inline constexpr std::size_t zyxIndex(int x, int y, int z, int sizeY, int sizeZ) noexcept {
    return static_cast<std::size_t>(x) * sizeY * sizeZ + static_cast<std::size_t>(y) * sizeZ + static_cast<std::size_t>(z);
}

inline constexpr int kArenaMacroTileSize = 64;

struct MacroTileCoord {
    int tx{};
    int tz{};
    int ty{};

    auto operator<=>(MacroTileCoord const&) const noexcept = default;
};

// Entry offsets are template-relative, NOT relative to the macro tile.
struct PlacedBlockEntry {
    int           dx{};
    int           dy{};
    int           dz{};
    std::uint32_t paletteId{};
};

struct LiquidEntry {
    int           dx{};
    int           dy{};
    int           dz{};
    std::uint32_t paletteId{};
};

struct BlockEntityEntry {
    int                       dx{};
    int                       dy{};
    int                       dz{};
    std::vector<std::uint8_t> nbt;
};

struct MacroTilePlan {
    MacroTileCoord                coord;
    std::vector<PlacedBlockEntry> blocks;
    std::vector<LiquidEntry>      liquids;
    std::vector<BlockEntityEntry> blockEntities;
};

struct CompactBuildPlan {
    int                          sizeX{};
    int                          sizeY{};
    int                          sizeZ{};
    std::vector<sgpk::PaletteItem> palette;
    std::vector<MacroTilePlan>      macroTiles; // strictly sorted by (tx, tz, ty)
    std::vector<TemplateBlockPos>  containerRelPositions; // sorted by (x, y, z)
    std::size_t                    totalNonAirBlocks{}; // base layer only
};

namespace arena_detail {

[[nodiscard]] inline bool isTemplateId(std::string_view id) {
    if (id.empty() || !std::ranges::all_of(id, [](char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
                || ch == '-' || ch == '_';
        })) {
        return false;
    }
    std::string lower(id);
    for (char& ch : lower) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return lower != "con" && lower != "prn" && lower != "aux" && lower != "nul"
        && !(lower.size() == 4 && (lower.starts_with("com") || lower.starts_with("lpt"))
             && lower.back() >= '1' && lower.back() <= '9');
}

[[nodiscard]] inline int readInt(nlohmann::json const& value) {
    constexpr auto maxInt = (std::numeric_limits<int>::max)();
    if (value.is_number_unsigned()) {
        auto const number = value.get<nlohmann::json::number_unsigned_t>();
        if (number <= static_cast<nlohmann::json::number_unsigned_t>(maxInt)) {
            return static_cast<int>(number);
        }
    } else if (value.is_number_integer()) {
        auto const number = value.get<nlohmann::json::number_integer_t>();
        if (number >= (std::numeric_limits<int>::min)() && number <= maxInt) {
            return static_cast<int>(number);
        }
    }
    throw std::invalid_argument("expected an integer in the range of int");
}

[[nodiscard]] inline float readFloat(nlohmann::json const& value) {
    if (value.is_number()) {
        auto const number = value.get<double>();
        if (std::isfinite(number) && std::abs(number) <= (std::numeric_limits<float>::max)()) {
            return static_cast<float>(number);
        }
    }
    throw std::invalid_argument("expected a finite number in the range of float");
}

// Defaults only apply to absent fields; invalid administrator flags must not be silently accepted.
template <class T>
inline void readOptional(nlohmann::json const& j, char const* key, T& target) {
    if (auto const it = j.find(key); it != j.end()) {
        it->get_to(target);
    }
}

} // namespace arena_detail

inline void to_json(nlohmann::json& j, TemplateBlockPos const& point) {
    j = {{"x", point.x}, {"y", point.y}, {"z", point.z}};
}

inline void from_json(nlohmann::json const& j, TemplateBlockPos& point) {
    point = {arena_detail::readInt(j.at("x")), arena_detail::readInt(j.at("y")), arena_detail::readInt(j.at("z"))};
}

inline void to_json(nlohmann::json& j, TemplatePoint const& point) {
    j = {{"x", point.x}, {"y", point.y}, {"z", point.z}, {"yaw", point.yaw}, {"pitch", point.pitch}};
}

inline void from_json(nlohmann::json const& j, TemplatePoint& point) {
    TemplatePoint parsed{arena_detail::readFloat(j.at("x")), arena_detail::readFloat(j.at("y")),
                         arena_detail::readFloat(j.at("z"))};
    if (auto const yaw = j.find("yaw"); yaw != j.end()) {
        parsed.yaw = arena_detail::readFloat(*yaw);
    }
    if (auto const pitch = j.find("pitch"); pitch != j.end()) {
        parsed.pitch = arena_detail::readFloat(*pitch);
    }
    point = parsed;
}

inline bool ArenaTemplateMeta::validate(std::string* outError) const {
    if (outError != nullptr) {
        outError->clear();
    }
    auto const fail = [outError](char const* reason) {
        if (outError != nullptr) {
            *outError = reason;
        }
        return false;
    };
    if (!arena_detail::isTemplateId(id)) {
        return fail("id must be a filename-safe template identifier");
    }
    if (displayName.empty() || sizeX <= 0 || sizeY <= 0 || sizeZ <= 0 || maxPlayers < 2) {
        return fail("displayName, positive dimensions and maxPlayers >= 2 are required");
    }
    auto const inBounds = [this](TemplatePoint const& p) {
        return p.x >= 0 && static_cast<double>(p.x) < sizeX && p.y >= 0 && static_cast<double>(p.y) < sizeY
            && p.z >= 0 && static_cast<double>(p.z) < sizeZ && std::isfinite(p.yaw) && std::isfinite(p.pitch);
    };
    if (!inBounds(gatherRel) || !std::ranges::all_of(redSpawnsRel, inBounds)
        || !std::ranges::all_of(blueSpawnsRel, inBounds) || !std::ranges::all_of(objectivePointsRel, inBounds)
        || !std::ranges::all_of(ffaSpawnsRel, inBounds)) {
        return fail("every template point must be finite and within the template bounds");
    }
    std::set<TemplateBlockPos> seenContainers;
    for (auto const& p : containerRelPositions) {
        if (p.x < 0 || p.x >= sizeX || p.y < 0 || p.y >= sizeY || p.z < 0 || p.z >= sizeZ) {
            return fail("containerRelPositions contains a coordinate outside the template bounds");
        }
        if (!seenContainers.insert(p).second) {
            return fail("containerRelPositions contains duplicate coordinates");
        }
    }
    if (supportedModes.empty()) {
        return fail("supportedModes must not be empty");
    }
    unsigned seenModes{};
    for (auto const& mode : supportedModes) {
        unsigned bit{};
        if (mode == "td") {
            bit = 1u;
        } else if (mode == "dom") {
            bit = 2u;
        } else if (mode == "snd") {
            bit = 4u;
        } else if (mode == "ffa") {
            bit = 8u;
        } else {
            return fail("supportedModes only accepts td, dom, snd and ffa");
        }
        if ((seenModes & bit) != 0u) {
            return fail("supportedModes contains duplicate modes");
        }
        seenModes |= bit;
        if (mode == "ffa") {
            if (ffaSpawnsRel.empty()) {
                return fail("ffa requires at least one neutral spawn");
            }
        } else {
            if (redSpawnsRel.empty() || blueSpawnsRel.empty()) {
                return fail("team modes require at least one spawn for each team");
            }
            if ((mode == "dom" || mode == "snd") && objectivePointsRel.empty()) {
                return fail("dom and snd require at least one objective point");
            }
        }
    }
    return true;
}

inline void to_json(nlohmann::json& j, ArenaTemplateMeta const& meta) {
    j = {
        {"id", meta.id}, {"displayName", meta.displayName}, {"author", meta.author},
        {"sizeX", meta.sizeX}, {"sizeY", meta.sizeY}, {"sizeZ", meta.sizeZ}, {"largeMap", meta.largeMap},
        {"supportedModes", meta.supportedModes}, {"maxPlayers", meta.maxPlayers},
        {"allowExplosionDestroy", meta.allowExplosionDestroy}, {"allowGlassBreak", meta.allowGlassBreak},
        {"maintenance", meta.maintenance},
        {"gatherRel", meta.gatherRel}, {"redSpawnsRel", meta.redSpawnsRel}, {"blueSpawnsRel", meta.blueSpawnsRel},
        {"objectivePointsRel", meta.objectivePointsRel}, {"ffaSpawnsRel", meta.ffaSpawnsRel},
        {"containerRelPositions", meta.containerRelPositions},
    };
}

inline void from_json(nlohmann::json const& j, ArenaTemplateMeta& meta) {
    ArenaTemplateMeta parsed;
    j.at("id").get_to(parsed.id);
    j.at("displayName").get_to(parsed.displayName);
    parsed.sizeX = arena_detail::readInt(j.at("sizeX"));
    parsed.sizeY = arena_detail::readInt(j.at("sizeY"));
    parsed.sizeZ = arena_detail::readInt(j.at("sizeZ"));
    j.at("supportedModes").get_to(parsed.supportedModes);
    parsed.maxPlayers = arena_detail::readInt(j.at("maxPlayers"));
    j.at("gatherRel").get_to(parsed.gatherRel);
    arena_detail::readOptional(j, "author", parsed.author);
    arena_detail::readOptional(j, "largeMap", parsed.largeMap);
    arena_detail::readOptional(j, "allowExplosionDestroy", parsed.allowExplosionDestroy);
    arena_detail::readOptional(j, "allowGlassBreak", parsed.allowGlassBreak);
    arena_detail::readOptional(j, "maintenance", parsed.maintenance);
    arena_detail::readOptional(j, "redSpawnsRel", parsed.redSpawnsRel);
    arena_detail::readOptional(j, "blueSpawnsRel", parsed.blueSpawnsRel);
    arena_detail::readOptional(j, "objectivePointsRel", parsed.objectivePointsRel);
    arena_detail::readOptional(j, "ffaSpawnsRel", parsed.ffaSpawnsRel);
    arena_detail::readOptional(j, "containerRelPositions", parsed.containerRelPositions);
    std::string error;
    if (!parsed.validate(&error)) {
        throw std::invalid_argument("invalid arena template metadata: " + error);
    }
    meta = std::move(parsed);
}

} // namespace gamemod_tacz
