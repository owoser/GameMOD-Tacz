#include "armory/LoadoutTypes.h"
#include "armory/PackJson.h"
#include "core/Base64.h"
#include "core/Config.h"
#include "core/Types.h"
#include "mode/ObjectiveRules.h"
#include "mode/SpawnSelector.h"
#include "room/RoomTypes.h"
#include "storage/JsonStorage.h"
#include "storage/SqliteDb.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <sqlite3.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using namespace gamemod_tacz;

struct TestFailure final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

template <typename T>
std::string formatValue(T const& val) {
    if constexpr (std::is_same_v<T, bool>) {
        return val ? "true" : "false";
    } else if constexpr (std::is_same_v<T, std::string>) {
        return "\"" + val + "\"";
    } else if constexpr (std::is_same_v<T, std::string_view>) {
        return "\"" + std::string(val) + "\"";
    } else if constexpr (std::is_convertible_v<T, char const*>) {
        char const* ptr = val;
        return ptr ? (std::string("\"") + ptr + "\"") : std::string("nullptr");
    } else if constexpr (std::is_arithmetic_v<T>) {
        std::ostringstream oss;
        oss << val;
        return oss.str();
    } else if constexpr (std::is_enum_v<T>) {
        std::ostringstream oss;
        oss << static_cast<long long>(val);
        return oss.str();
    } else {
        return "<value>";
    }
}

void failAt(char const* file, int line, std::string const& msg) {
    std::ostringstream oss;
    oss << file << ":" << line << ": " << msg;
    throw TestFailure(oss.str());
}

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            failAt(__FILE__, __LINE__, std::string("CHECK failed: ") + #cond);           \
        }                                                                                \
    } while (false)

#define CHECK_EQ(actual, expected)                                                       \
    do {                                                                                 \
        auto const& actualVal_   = (actual);                                             \
        auto const& expectedVal_ = (expected);                                           \
        if (!(actualVal_ == expectedVal_)) {                                             \
            failAt(                                                                      \
                __FILE__,                                                                \
                __LINE__,                                                                \
                std::string("CHECK_EQ failed: ") + #actual + " == " + #expected          \
                    + " (actual=" + formatValue(actualVal_)                              \
                    + ", expected=" + formatValue(expectedVal_) + ")"                    \
            );                                                                           \
        }                                                                                \
    } while (false)

#define CHECK_NE(actual, expected)                                                       \
    do {                                                                                 \
        auto const& actualVal_   = (actual);                                             \
        auto const& expectedVal_ = (expected);                                           \
        if (actualVal_ == expectedVal_) {                                                \
            failAt(                                                                      \
                __FILE__,                                                                \
                __LINE__,                                                                \
                std::string("CHECK_NE failed: ") + #actual + " != " + #expected          \
                    + " (both=" + formatValue(actualVal_) + ")"                          \
            );                                                                           \
        }                                                                                \
    } while (false)

#define CHECK_NEAR(actual, expected, eps)                                                \
    do {                                                                                 \
        double const actualVal_   = static_cast<double>(actual);                         \
        double const expectedVal_ = static_cast<double>(expected);                       \
        double const epsVal_      = static_cast<double>(eps);                            \
        if (!(std::fabs(actualVal_ - expectedVal_) <= epsVal_)) {                        \
            failAt(                                                                      \
                __FILE__,                                                                \
                __LINE__,                                                                \
                std::string("CHECK_NEAR failed: ") + #actual + " ~= " + #expected        \
                    + " (actual=" + formatValue(actualVal_)                              \
                    + ", expected=" + formatValue(expectedVal_)                          \
                    + ", eps=" + formatValue(epsVal_) + ")"                              \
            );                                                                           \
        }                                                                                \
    } while (false)

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view tag) {
        static uint64_t sCounter = 0;
        ++sCounter;
        auto const nowNs = std::chrono::steady_clock::now().time_since_epoch().count();
        std::string const dirName = "gamemod_tacz_ut_" + std::string(tag) + "_"
                                  + std::to_string(nowNs) + "_" + std::to_string(sCounter);
        mPath = std::filesystem::temp_directory_path() / JsonStorage::utf8ToPath(dirName);
        std::error_code ec;
        std::filesystem::create_directories(mPath, ec);
        if (ec) {
            throw TestFailure("Failed to create temp dir: " + ec.message());
        }
    }

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(mPath, ec);
    }

    TempDirGuard(TempDirGuard const&)            = delete;
    TempDirGuard& operator=(TempDirGuard const&) = delete;

    [[nodiscard]] std::filesystem::path const& path() const noexcept { return mPath; }

private:
    std::filesystem::path mPath;
};

// ============================================================================
// 1. Base64 Tests
// ============================================================================

void testBase64EmptyAndAscii() {
    CHECK_EQ(base64Encode(""), std::string(""));
    auto decEmpty = base64Decode("");
    CHECK(decEmpty.has_value());
    CHECK_EQ(*decEmpty, std::string(""));

    std::vector<uint8_t> const emptyBytes{};
    CHECK_EQ(base64EncodeBytes(emptyBytes), std::string(""));
    auto decEmptyBytes = base64DecodeBytes("");
    CHECK(decEmptyBytes.has_value());
    CHECK(decEmptyBytes->empty());

    // RFC 4648 Section 10 test vectors
    struct VectorCase {
        std::string_view plain;
        std::string_view encoded;
    };
    constexpr VectorCase kVectors[] = {
        {"f",      "Zg=="    },
        {"fo",     "Zm8="    },
        {"foo",    "Zm9v"    },
        {"foob",   "Zm9vYg=="},
        {"fooba",  "Zm9vYmE="},
        {"foobar", "Zm9vYmFy"},
    };
    for (auto const& tc : kVectors) {
        std::string const enc = base64Encode(tc.plain);
        CHECK_EQ(enc, std::string(tc.encoded));
        auto const dec = base64Decode(enc);
        CHECK(dec.has_value());
        CHECK_EQ(*dec, std::string(tc.plain));
    }

    // UTF-8 Chinese text roundtrip
    std::string const utf8Text = "攻坚训练场 / 靶场 - GameMOD-Tacz 100%";
    std::string const encUtf8  = base64Encode(utf8Text);
    CHECK(!encUtf8.empty());
    auto const decUtf8 = base64Decode(encUtf8);
    CHECK(decUtf8.has_value());
    CHECK_EQ(*decUtf8, utf8Text);
}

void testBase64BinaryWithNulsAllBytes() {
    // All 256 byte values 0x00..0xFF
    std::vector<uint8_t> allBytes(256);
    for (size_t i = 0; i < 256; ++i) {
        allBytes[i] = static_cast<uint8_t>(i);
    }

    std::string const encBytes = base64EncodeBytes(allBytes);
    CHECK_EQ(encBytes.size() % 4u, size_t{0});
    auto const decBytes = base64DecodeBytes(encBytes);
    CHECK(decBytes.has_value());
    CHECK(*decBytes == allBytes);

    // Same payload through std::string_view overload (embedded NULs preserved)
    std::string const rawStr(reinterpret_cast<char const*>(allBytes.data()), allBytes.size());
    std::string const encStr = base64Encode(rawStr);
    CHECK_EQ(encStr, encBytes);
    auto const decStr = base64Decode(encStr);
    CHECK(decStr.has_value());
    CHECK_EQ(decStr->size(), size_t{256});
    CHECK(*decStr == rawStr);

    // Explicitly verify padding lengths (len % 3 == 0, 1, 2) with leading/middle/trailing NULs
    std::vector<std::vector<uint8_t>> const nulCases = {
        {0x00},
        {0x00, 0x00},
        {0x00, 0x00, 0x00},
        {0x00, 0xFF, 0x00, 0x01},
        {0xDE, 0x00, 0xAD, 0x00, 0xBE},
        {0x00, 0x01, 0x02, 0x00, 0xFE, 0xFF},
    };
    for (auto const& payload : nulCases) {
        std::string const enc = base64EncodeBytes(payload);
        auto const        dec = base64DecodeBytes(enc);
        CHECK(dec.has_value());
        CHECK(*dec == payload);
    }
}

void testBase64WhitespaceAndInvalidRejection() {
    // Whitespace tolerance: spaces, tabs, CR, LF
    auto const decWs = base64Decode("  \t Zm9v\r\n  YmFy \t\n ");
    CHECK(decWs.has_value());
    CHECK_EQ(*decWs, std::string("foobar"));

    auto const decOnlyWs = base64DecodeBytes(" \t\r\n   ");
    CHECK(decOnlyWs.has_value());
    CHECK(decOnlyWs->empty());

    // Multi-line chunked binary roundtrip
    std::vector<uint8_t> bin{0x00, 0x10, 0x20, 0x30, 0x40, 0x00, 0xFF, 0xFE};
    std::string const    enc = base64EncodeBytes(bin);
    std::string          wrapped;
    for (size_t i = 0; i < enc.size(); ++i) {
        wrapped.push_back(enc[i]);
        if ((i + 1) % 3 == 0) {
            wrapped += "\r\n\t ";
        }
    }
    auto const decWrapped = base64DecodeBytes(wrapped);
    CHECK(decWrapped.has_value());
    CHECK(*decWrapped == bin);

    // Invalid lengths (not multiple of 4 after whitespace removal)
    CHECK(!base64DecodeBytes("A").has_value());
    CHECK(!base64DecodeBytes("AB").has_value());
    CHECK(!base64DecodeBytes("ABC").has_value());
    CHECK(!base64DecodeBytes("Zm9vY").has_value());
    CHECK(!base64Decode("Zg=").has_value());

    // Invalid characters (non-alphabet, URL-safe '-'/'_', UTF-8 bytes)
    CHECK(!base64DecodeBytes("!!!!").has_value());
    CHECK(!base64DecodeBytes("Zm9*YmFy").has_value());
    CHECK(!base64DecodeBytes("Zm9-YmFy").has_value());
    CHECK(!base64DecodeBytes("Zm9_YmFy").has_value());
    CHECK(!base64DecodeBytes("SGVsbG8$").has_value());

    // Invalid / misplaced padding
    CHECK(!base64DecodeBytes("=AAA").has_value());
    CHECK(!base64DecodeBytes("A=AA").has_value());
    CHECK(!base64DecodeBytes("AA=A").has_value());
    CHECK(!base64DecodeBytes("A===").has_value());
    CHECK(!base64DecodeBytes("====").has_value());
    CHECK(!base64DecodeBytes("Zg==Zg==").has_value());
    CHECK(!base64DecodeBytes("Zm8=AAAA").has_value());

    // Non-zero canonical padding bits
    CHECK(!base64DecodeBytes("AB==").has_value()); // v1 = 1 -> (v1 & 0x0F) != 0
    CHECK(!base64DecodeBytes("AAB=").has_value()); // v2 = 1 -> (v2 & 0x03) != 0
}

// ============================================================================
// 2. Types & ArenaBounds Tests
// ============================================================================

void testLocationDistanceAndArenaBounds() {
    Location const a{0, 0.0f, 64.0f, 0.0f, 0.0f, 0.0f};
    Location const b{0, 3.0f, 64.0f, 4.0f, 90.0f, 0.0f};
    Location const c{0, 1.0f, 66.0f, 2.0f, 0.0f, 0.0f};
    Location const otherDim{1, 0.0f, 64.0f, 0.0f, 0.0f, 0.0f};

    CHECK_NEAR(a.distanceTo(a), 0.0f, 1e-6f);
    CHECK_NEAR(a.distanceSqTo(b), 25.0f, 1e-5f);
    CHECK_NEAR(a.distanceTo(b), 5.0f, 1e-5f);
    CHECK_NEAR(a.distanceSqTo(c), 9.0f, 1e-5f);
    CHECK_NEAR(a.distanceTo(c), 3.0f, 1e-5f);

    float const crossDistSq = a.distanceSqTo(otherDim);
    float const crossDist   = a.distanceTo(otherDim);
    CHECK(std::isinf(crossDistSq) && crossDistSq > 0.0f);
    CHECK(std::isinf(crossDist) && crossDist > 0.0f);

    // Disabled ArenaBounds allows everything
    ArenaBounds disabled{};
    disabled.enabled   = false;
    disabled.dimension = 1;
    disabled.minX      = 0.0f;
    disabled.maxX      = 10.0f;
    CHECK(disabled.contains(0, -9999.0f, 500.0f, 9999.0f));
    CHECK(disabled.contains(Location{2, 1000.0f, -200.0f, 1000.0f, 0.0f, 0.0f}));

    // Enabled ArenaBounds with inverted corners
    ArenaBounds bounds{};
    bounds.enabled   = true;
    bounds.dimension = 1;
    bounds.minX      = 50.0f;
    bounds.maxX      = -10.0f;
    bounds.minY      = 120.0f;
    bounds.maxY      = 10.0f;
    bounds.minZ      = 30.0f;
    bounds.maxZ      = -20.0f;

    // contains() handles unnormalized bounds
    CHECK(bounds.contains(1, 0.0f, 65.0f, 0.0f));
    CHECK(!bounds.contains(0, 0.0f, 65.0f, 0.0f)); // wrong dimension

    bounds.normalize();
    CHECK_NEAR(bounds.minX, -10.0f, 1e-6f);
    CHECK_NEAR(bounds.maxX, 50.0f, 1e-6f);
    CHECK_NEAR(bounds.minY, 10.0f, 1e-6f);
    CHECK_NEAR(bounds.maxY, 120.0f, 1e-6f);
    CHECK_NEAR(bounds.minZ, -20.0f, 1e-6f);
    CHECK_NEAR(bounds.maxZ, 30.0f, 1e-6f);

    // Exact boundary inclusion and outside exclusion
    CHECK(bounds.contains(Location{1, -10.0f, 10.0f, -20.0f, 0.0f, 0.0f}));
    CHECK(bounds.contains(Location{1, 50.0f, 120.0f, 30.0f, 45.0f, -10.0f}));
    CHECK(!bounds.contains(Location{1, -10.01f, 65.0f, 0.0f, 0.0f, 0.0f}));
    CHECK(!bounds.contains(Location{1, 50.01f, 65.0f, 0.0f, 0.0f, 0.0f}));
    CHECK(!bounds.contains(Location{1, 0.0f, 9.99f, 0.0f, 0.0f, 0.0f}));
    CHECK(!bounds.contains(Location{1, 0.0f, 120.01f, 0.0f, 0.0f, 0.0f}));
    CHECK(!bounds.contains(Location{1, 0.0f, 65.0f, -20.01f, 0.0f, 0.0f}));
    CHECK(!bounds.contains(Location{1, 0.0f, 65.0f, 30.01f, 0.0f, 0.0f}));
    CHECK(!bounds.contains(Location{2, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f}));
}

void testTypesJsonRoundtrip() {
    Location const loc{1, 100.5f, 65.25f, -20.5f, 135.0f, -12.5f};
    nlohmann::json const jLoc = loc;
    Location const       locBack = jLoc.get<Location>();
    CHECK(locBack == loc);

    BlockLocation const blk{2, -12, 70, 345};
    nlohmann::json const jBlk = blk;
    CHECK(jBlk.get<BlockLocation>() == blk);

    ArenaBounds bounds{};
    bounds.enabled             = true;
    bounds.dimension           = 1;
    bounds.minX                = -40.5f;
    bounds.minY                = 50.0f;
    bounds.minZ                = -60.25f;
    bounds.maxX                = 40.5f;
    bounds.maxY                = 110.0f;
    bounds.maxZ                = 60.25f;
    bounds.outOfBoundsGraceSec = 8;
    nlohmann::json const jBounds = bounds;
    CHECK(jBounds.get<ArenaBounds>() == bounds);

    // Defensive legacy key fallback ("outOfBoundsGraceS") and partial JSON
    nlohmann::json const jLegacyBounds = {
        {"enabled",           true},
        {"dimension",         1   },
        {"outOfBoundsGraceS", 9   },
    };
    ArenaBounds const parsedLegacy = jLegacyBounds.get<ArenaBounds>();
    CHECK(parsedLegacy.enabled);
    CHECK_EQ(parsedLegacy.dimension, 1);
    CHECK_EQ(parsedLegacy.outOfBoundsGraceSec, 9);

    GlobalLobbyConfig lobby{};
    lobby.configured       = true;
    lobby.spawn            = loc;
    lobby.protectLobby     = false;
    lobby.healOnReturn     = true;
    lobby.giveLobbyCompass = true;
    nlohmann::json const jLobby = lobby;
    CHECK(jLobby.get<GlobalLobbyConfig>() == lobby);

    // UiStylePreference & EffectiveUiMode JSON roundtrip
    nlohmann::json const jPref = UiStylePreference::Chest;
    CHECK_EQ(jPref.get<std::string>(), std::string("chest"));
    CHECK_EQ(jPref.get<UiStylePreference>(), UiStylePreference::Chest);

    nlohmann::json const jMode = EffectiveUiMode::Form;
    CHECK_EQ(jMode.get<std::string>(), std::string("form"));
    CHECK_EQ(jMode.get<EffectiveUiMode>(), EffectiveUiMode::Form);
}

// ============================================================================
// 3. RoomTypes Validation Tests
// ============================================================================

void testRoomParamsValidation() {
    std::string err;

    // td with odd maxPlayers=3 MUST FAIL
    CHECK(!validateRoomParams(GameModeType::TeamDeathmatch, 3, 2, 10, 120, err));
    CHECK(!err.empty());

    // Other team modes with odd maxPlayers MUST FAIL
    CHECK(!validateRoomParams(GameModeType::Domination, 5, 2, 10, 120, err));
    CHECK(!err.empty());
    CHECK(!validateRoomParams(GameModeType::SearchAndDestroy, 7, 2, 10, 120, err));
    CHECK(!err.empty());

    // td with maxPlayers=16, minPlayers=2, countdown=10, timeout=120 MUST PASS
    CHECK(validateRoomParams(GameModeType::TeamDeathmatch, 16, 2, 10, 120, err));
    CHECK(err.empty());

    // minPlayers > maxPlayers MUST FAIL
    CHECK(!validateRoomParams(GameModeType::TeamDeathmatch, 4, 6, 10, 120, err));
    CHECK(!err.empty());
    CHECK(!validateRoomParams(GameModeType::FreeForAll, 5, 6, 10, 120, err));
    CHECK(!err.empty());

    // minPlayers < 2 or maxPlayers < 2 MUST FAIL
    CHECK(!validateRoomParams(GameModeType::TeamDeathmatch, 4, 1, 10, 120, err));
    CHECK(!validateRoomParams(GameModeType::FreeForAll, 1, 1, 10, 120, err));

    // ffa with odd maxPlayers=5 MUST PASS
    CHECK(validateRoomParams(GameModeType::FreeForAll, 5, 2, 10, 120, err));
    CHECK(err.empty());
    CHECK(validateRoomParams(GameModeType::FreeForAll, 3, 3, 10, 120, err));
    CHECK(err.empty());

    // Out-of-range countdown MUST FAIL (valid: 3..300)
    CHECK(!validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 2, 120, err));
    CHECK(!err.empty());
    CHECK(!validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 301, 120, err));
    CHECK(!err.empty());
    CHECK(validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 3, 120, err));
    CHECK(validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 300, 120, err));

    // Out-of-range timeout MUST FAIL (valid: 10..1800)
    CHECK(!validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 10, 9, err));
    CHECK(!err.empty());
    CHECK(!validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 10, 1801, err));
    CHECK(!err.empty());
    CHECK(validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 10, 10, err));
    CHECK(validateRoomParams(GameModeType::TeamDeathmatch, 8, 2, 10, 1800, err));
}

void testRoomPointsValidation() {
    auto makeFourSpawns = [](int dim, float baseX) {
        return std::vector<Location>{
            Location{dim, baseX + 0.0f, 65.0f, 0.0f,  0.0f, 0.0f},
            Location{dim, baseX + 4.0f, 65.0f, 0.0f,  0.0f, 0.0f},
            Location{dim, baseX + 0.0f, 65.0f, 4.0f,  0.0f, 0.0f},
            Location{dim, baseX + 4.0f, 65.0f, 4.0f,  0.0f, 0.0f},
        };
    };

    std::string              err;
    std::vector<std::string> warnings;

    // 1) Missing gatherPoint MUST FAIL
    {
        RoomConfig room{};
        room.id                              = "no_gather";
        room.mode                            = GameModeType::TeamDeathmatch;
        room.rolePoints[PointRole::RedSpawn]  = makeFourSpawns(1, -20.0f);
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(1, 20.0f);
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());
    }

    // 2) Missing red spawns MUST FAIL
    {
        RoomConfig room{};
        room.id                               = "no_red";
        room.mode                             = GameModeType::TeamDeathmatch;
        room.gatherPoint                      = Location{0, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f};
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(1, 20.0f);
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());
    }

    // 3) Missing blue spawns MUST FAIL
    {
        RoomConfig room{};
        room.id                              = "no_blue";
        room.mode                            = GameModeType::TeamDeathmatch;
        room.gatherPoint                     = Location{0, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn] = makeFourSpawns(1, -20.0f);
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());
    }

    // 4) Cross-dimension gather(dim 0) + red/blue spawns(dim 1) + bounds(dim 1) MUST PASS with 0 warnings
    {
        RoomConfig room{};
        room.id                               = "cross_dim_ok";
        room.mode                             = GameModeType::TeamDeathmatch;
        room.gatherPoint                      = Location{0, 0.5f, 65.0f, 0.5f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn]  = makeFourSpawns(1, -20.0f);
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(1, 20.0f);
        room.bounds.enabled                   = true;
        room.bounds.dimension                 = 1;
        room.bounds.minX                      = -50.0f;
        room.bounds.maxX                      = 50.0f;
        room.bounds.minY                      = 50.0f;
        room.bounds.maxY                      = 100.0f;
        room.bounds.minZ                      = -50.0f;
        room.bounds.maxZ                      = 50.0f;
        CHECK(validateRoomPoints(room, err, warnings));
        CHECK(err.empty());
        CHECK(warnings.empty());
    }

    // 5) Bounds dim mismatch with spawns MUST FAIL
    {
        RoomConfig room{};
        room.id                               = "bounds_dim_mismatch";
        room.mode                             = GameModeType::TeamDeathmatch;
        room.gatherPoint                      = Location{0, 0.5f, 65.0f, 0.5f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn]  = makeFourSpawns(1, -20.0f);
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(1, 20.0f);
        room.bounds.enabled                   = true;
        room.bounds.dimension                 = 0; // mismatches spawns in dim 1
        room.bounds.minX                      = -50.0f;
        room.bounds.maxX                      = 50.0f;
        room.bounds.minY                      = 50.0f;
        room.bounds.maxY                      = 100.0f;
        room.bounds.minZ                      = -50.0f;
        room.bounds.maxZ                      = 50.0f;
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());
    }

    // 6) Red vs Blue spawn dim mismatch (even without bounds) MUST FAIL
    {
        RoomConfig room{};
        room.id                               = "spawn_dim_mismatch";
        room.mode                             = GameModeType::TeamDeathmatch;
        room.gatherPoint                      = Location{0, 0.5f, 65.0f, 0.5f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn]  = makeFourSpawns(1, -20.0f);
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(2, 20.0f);
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());
    }

    // 7) <4 spawns per team emits advisory warnings WITHOUT failing
    {
        RoomConfig room{};
        room.id          = "few_spawns_warn";
        room.mode        = GameModeType::TeamDeathmatch;
        room.gatherPoint = Location{0, 0.5f, 65.0f, 0.5f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn] = {
            Location{1, -10.0f, 65.0f, 0.0f, 0.0f, 0.0f},
            Location{1, -14.0f, 65.0f, 0.0f, 0.0f, 0.0f},
        };
        room.rolePoints[PointRole::BlueSpawn] = {
            Location{1, 10.0f, 65.0f, 0.0f, 180.0f, 0.0f},
        };
        CHECK(validateRoomPoints(room, err, warnings));
        CHECK(err.empty());
        CHECK_EQ(warnings.size(), size_t{2});
    }

    // 8) FFA missing neutral_spawn fails; <4 neutral spawns passes with warning
    {
        RoomConfig room{};
        room.id          = "ffa_room";
        room.mode        = GameModeType::FreeForAll;
        room.gatherPoint = Location{0, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f};
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());

        room.rolePoints[PointRole::NeutralSpawn] = {
            Location{1, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f},
            Location{1, 15.0f, 65.0f, 0.0f, 0.0f, 0.0f},
        };
        CHECK(validateRoomPoints(room, err, warnings));
        CHECK(err.empty());
        CHECK_EQ(warnings.size(), size_t{1});
    }

    // 9) Spawn outside bounds produces advisory warning without failing
    {
        RoomConfig room{};
        room.id                               = "oob_spawn_warn";
        room.mode                             = GameModeType::TeamDeathmatch;
        room.gatherPoint                      = Location{0, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn]  = makeFourSpawns(1, -20.0f);
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(1, 20.0f);
        room.bounds.enabled                   = true;
        room.bounds.dimension                 = 1;
        room.bounds.minX                      = -25.0f;
        room.bounds.maxX                      = 10.0f; // blue spawns at x=20..24 are outside
        room.bounds.minY                      = 50.0f;
        room.bounds.maxY                      = 100.0f;
        room.bounds.minZ                      = -25.0f;
        room.bounds.maxZ                      = 25.0f;
        CHECK(validateRoomPoints(room, err, warnings));
        CHECK(err.empty());
        CHECK(!warnings.empty());
    }

    // 10) Domination requires capture_a; missing capture_b/c emits advisory warning only
    {
        RoomConfig room{};
        room.id                               = "dom_room";
        room.mode                             = GameModeType::Domination;
        room.gatherPoint                      = Location{0, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn]  = makeFourSpawns(1, -20.0f);
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(1, 20.0f);
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());

        room.rolePoints[PointRole::CaptureA] = {Location{1, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f}};
        CHECK(validateRoomPoints(room, err, warnings));
        CHECK(err.empty());
        CHECK_EQ(warnings.size(), size_t{1});
    }

    // 11) SearchAndDestroy requires bomb_site_a; missing bomb_site_b emits advisory warning only
    {
        RoomConfig room{};
        room.id                               = "snd_room";
        room.mode                             = GameModeType::SearchAndDestroy;
        room.gatherPoint                      = Location{0, 0.0f, 65.0f, 0.0f, 0.0f, 0.0f};
        room.rolePoints[PointRole::RedSpawn]  = makeFourSpawns(1, -20.0f);
        room.rolePoints[PointRole::BlueSpawn] = makeFourSpawns(1, 20.0f);
        CHECK(!validateRoomPoints(room, err, warnings));
        CHECK(!err.empty());

        room.rolePoints[PointRole::BombSiteA] = {Location{1, 5.0f, 65.0f, 5.0f, 0.0f, 0.0f}};
        CHECK(validateRoomPoints(room, err, warnings));
        CHECK(err.empty());
        CHECK_EQ(warnings.size(), size_t{1});
    }
}

// ============================================================================
// 4. SpawnSelector Tests
// ============================================================================

void testSpawnSelectorFarthestFromEnemy() {
    SpawnSelector selector;

    std::vector<Location> const spawns = {
        Location{0, 5.0f,  64.0f, 0.0f, 0.0f, 0.0f}, // dist 5 from origin
        Location{0, 15.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dist 15
        Location{0, 40.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dist 40 (farthest)
        Location{0, 22.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dist 22
    };
    std::vector<Location> const enemies = {
        Location{0, 0.0f, 64.0f, 0.0f, 0.0f, 0.0f},
    };

    auto const idx = selector.selectBestIndex(spawns, enemies, 100);
    CHECK(idx.has_value());
    CHECK_EQ(*idx, size_t{2});

    // Multi-enemy: maximize minimum distance to nearest enemy (EnemyPosition overload)
    selector.reset();
    std::vector<EnemyPosition> const multiEnemies = {
        EnemyPosition{Location{0, 0.0f,  64.0f, 0.0f, 0.0f, 0.0f}},
        EnemyPosition{Location{0, 39.0f, 64.0f, 0.0f, 0.0f, 0.0f}}, // camps spawn 2!
    };
    // Distances to nearest enemy:
    // spawn 0 (x=5): min(5, 34) = 5
    // spawn 1 (x=15): min(15, 24) = 15
    // spawn 2 (x=40): min(40, 1) = 1 (and tooClosePenalty!)
    // spawn 3 (x=22): min(22, 17) = 17  <-- best!
    auto const idxMulti = selector.selectBestIndex(spawns, multiEnemies, 200);
    CHECK(idxMulti.has_value());
    CHECK_EQ(*idxMulti, size_t{3});
}

void testSpawnSelectorRecentReuseRotation() {
    SpawnSelector       selector;
    SpawnSelectorConfig cfg{};
    cfg.recentReuseWindowTicks = 100;
    cfg.recentReusePenalty     = 12.0f;
    cfg.minSafeDistance        = 8.0f;
    cfg.tooClosePenalty        = 25.0f;

    // 4 safe spawns with slight distance spread (< recentReusePenalty) so reuse penalty forces rotation
    std::vector<Location> const spawns = {
        Location{0, 30.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dist 30
        Location{0, 28.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dist 28
        Location{0, 26.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dist 26
        Location{0, 24.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dist 24
    };
    std::vector<Location> const enemies = {
        Location{0, 0.0f, 64.0f, 0.0f, 0.0f, 0.0f},
    };

    auto const s0 = selector.selectBestIndex(spawns, enemies, 100, cfg);
    auto const s1 = selector.selectBestIndex(spawns, enemies, 105, cfg);
    auto const s2 = selector.selectBestIndex(spawns, enemies, 110, cfg);
    auto const s3 = selector.selectBestIndex(spawns, enemies, 115, cfg);

    CHECK(s0.has_value() && s1.has_value() && s2.has_value() && s3.has_value());
    CHECK_EQ(*s0, size_t{0});
    CHECK_EQ(*s1, size_t{1});
    CHECK_EQ(*s2, size_t{2});
    CHECK_EQ(*s3, size_t{3});

    auto const last0 = selector.getLastUsedTick(0);
    CHECK(last0.has_value());
    CHECK_EQ(*last0, uint64_t{100});

    // After reuse window fully expires (tick 250, elapsed >= 100 for all), farthest spawn 0 wins again
    auto const sExpired = selector.selectBestIndex(spawns, enemies, 250, cfg);
    CHECK(sExpired.has_value());
    CHECK_EQ(*sExpired, size_t{0});

    // reset() clears usage history
    selector.reset();
    CHECK(!selector.getLastUsedTick(0).has_value());

    // No-enemy equal-score spawns also rotate 0 -> 1 -> 2 -> 3 instead of spamming index 0
    std::vector<Location> const noEnemies{};
    auto const n0 = selector.selectBestIndex(spawns, noEnemies, 300, cfg);
    auto const n1 = selector.selectBestIndex(spawns, noEnemies, 305, cfg);
    auto const n2 = selector.selectBestIndex(spawns, noEnemies, 310, cfg);
    auto const n3 = selector.selectBestIndex(spawns, noEnemies, 315, cfg);
    CHECK(n0.has_value() && n1.has_value() && n2.has_value() && n3.has_value());
    CHECK_EQ(*n0, size_t{0});
    CHECK_EQ(*n1, size_t{1});
    CHECK_EQ(*n2, size_t{2});
    CHECK_EQ(*n3, size_t{3});
}

void testSpawnSelectorTooClosePenalty() {
    SpawnSelector       selector;
    SpawnSelectorConfig cfg{};
    cfg.recentReuseWindowTicks = 100;
    cfg.recentReusePenalty     = 12.0f;
    cfg.minSafeDistance        = 8.0f;
    cfg.tooClosePenalty        = 25.0f;

    std::vector<Location> const enemies = {
        Location{0, 0.0f, 64.0f, 0.0f, 0.0f, 0.0f},
    };

    Location const unsafeSpawn{0, 5.0f, 64.0f, 0.0f, 0.0f, 0.0f}; // dist 5 < 8
    Location const edgeSafeSpawn{0, 8.0f, 64.0f, 0.0f, 0.0f, 0.0f}; // dist 8 >= 8

    float const unsafeScore = selector.scoreCandidate(0, unsafeSpawn, enemies, 100, cfg);
    float const safeScore   = selector.scoreCandidate(1, edgeSafeSpawn, enemies, 100, cfg);

    CHECK_NEAR(unsafeScore, 5.0f - 25.0f, 1e-4f);
    CHECK_NEAR(safeScore, 8.0f, 1e-4f);

    // Even if safe spawn (dist 10) was just used (penalty ~11.88 -> score -1.88),
    // it MUST still beat an unused too-close spawn (dist 6 -> 6 - 25 = -19.0).
    std::vector<Location> const candidates = {
        Location{0, 10.0f, 64.0f, 0.0f, 0.0f, 0.0f},
        Location{0, 6.0f,  64.0f, 0.0f, 0.0f, 0.0f},
    };
    auto const first  = selector.selectBestIndex(candidates, enemies, 100, cfg);
    auto const second = selector.selectBestIndex(candidates, enemies, 101, cfg);
    CHECK(first.has_value() && second.has_value());
    CHECK_EQ(*first, size_t{0});
    CHECK_EQ(*second, size_t{0});
}

void testSpawnSelectorIgnoresOtherDimensions() {
    SpawnSelector selector;

    std::vector<Location> const spawns = {
        Location{0, 0.0f,  64.0f, 0.0f, 0.0f, 0.0f},
        Location{0, 50.0f, 64.0f, 0.0f, 0.0f, 0.0f},
    };

    // Enemy only in dimension 1 right on top of spawn 0 -> ignored
    std::vector<Location> const otherDimOnly = {
        Location{1, 0.0f, 64.0f, 0.0f, 0.0f, 0.0f},
    };
    float const score0 = selector.scoreCandidate(0, spawns[0], otherDimOnly, 100);
    float const score1 = selector.scoreCandidate(1, spawns[1], otherDimOnly, 100);
    CHECK_NEAR(score0, 1000.0f, 1e-4f);
    CHECK_NEAR(score1, 1000.0f, 1e-4f);

    // Mixed dimensions: dim 1 enemy sits at spawn 0, dim 0 enemy sits near spawn 1 -> must pick spawn 0
    std::vector<Location> const mixedEnemies = {
        Location{1, 0.0f,  64.0f, 0.0f, 0.0f, 0.0f}, // ignored (dim 1)
        Location{0, 48.0f, 64.0f, 0.0f, 0.0f, 0.0f}, // dim 0, dist 2 from spawn 1, dist 48 from spawn 0
    };
    auto const best = selector.selectBestIndex(spawns, mixedEnemies, 100);
    CHECK(best.has_value());
    CHECK_EQ(*best, size_t{0});
}

void testSpawnSelectorExposure() {
    SpawnSelector selector;
    std::vector<Location> const spawns{
        {0, 20.0f, 80.0f, 0.0f, 0.0f, 0.0f},
        {0, 10.0f, 80.0f, 0.0f, 0.0f, 0.0f},
    };
    std::vector<Location> const enemies{{0, 0.0f, 80.0f, 0.0f, 0.0f, 0.0f}};
    std::array const sight{SpawnExposure::Exposed, SpawnExposure::Unconfirmed};
    CHECK_NEAR(selector.scoreCandidate(0, spawns[0], enemies, 100, {}, sight[0]), 0.0f, 1e-4f);
    auto const selected = selector.selectBestIndex(spawns, enemies, 100, {}, sight);
    CHECK(selected && *selected == 1);
    auto const lastUsed = selector.getLastUsedTick(1);
    CHECK(lastUsed && *lastUsed == 100);
    selector.reset();
    auto const unsampled = selector.selectBestIndex(spawns, enemies, 100, {}, std::span(sight).first(1));
    CHECK(unsampled && *unsampled == 0);
    std::vector<Location> const remote{{1, 0.0f, 80.0f, 0.0f, 0.0f, 0.0f}};
    CHECK_NEAR(selector.scoreCandidate(1, spawns[1], remote, 100, {}, SpawnExposure::Exposed), 1000.0f, 1e-4f);
}

void testSpawnSelectorSingleSpawnAndEmptyFallback() {
    SpawnSelector selector;

    std::vector<Location> const emptySpawns{};
    std::vector<Location> const enemies = {Location{0, 10.0f, 64.0f, 10.0f, 0.0f, 0.0f}};
    CHECK(!selector.selectBestIndex(emptySpawns, enemies, 10).has_value());

    // Single spawn with enemy literally standing on it across consecutive ticks
    std::vector<Location> const singleSpawn = {Location{0, 10.0f, 64.0f, 10.0f, 0.0f, 0.0f}};
    for (uint64_t tick = 10; tick <= 13; ++tick) {
        auto const picked = selector.selectBestIndex(singleSpawn, enemies, tick);
        CHECK(picked.has_value());
        CHECK_EQ(*picked, size_t{0});
    }
}

// ============================================================================
// 5. ConfigManager Tests
// ============================================================================

void testConfigManagerDefaultsInvariantsAndPersistence() {
    TempDirGuard tmp("config");
    auto const   cfgPath = tmp.path() / "nested" / "config.json";
    CHECK(!std::filesystem::exists(cfgPath));

    ConfigManager mgr;
    std::string   err;
    CHECK(mgr.load(cfgPath, &err));
    CHECK(err.empty());
    CHECK(std::filesystem::exists(cfgPath));
    CHECK_EQ(mgr.get().schemaVersion, 1);
    CHECK_EQ(mgr.get().ui.chestOpenDelayTicks, 7);
    CHECK(!mgr.get().globalLobby.configured);
    CHECK(!mgr.get().tacz.provideSpareAmmoInBoxes);
    CHECK_EQ(mgr.get().tacz.defaultAmmoBoxLevel, 1);

    // Enforce chestOpenDelayTicks >= 7 (and maxCustomSlotsPerPlayer in [1, 5]) on load
    {
        nlohmann::json tampered = mgr.get();
        tampered["ui"]["chestOpenDelayTicks"]        = 2;
        tampered["loadout"]["maxCustomSlotsPerPlayer"] = 99;
        tampered["tacz"]["provideSpareAmmoInBoxes"]    = true;
        tampered["tacz"]["defaultAmmoBoxLevel"]        = 99;
        CHECK(JsonStorage::writeJsonAtomic(cfgPath, tampered, &err));

        ConfigManager clampedMgr;
        CHECK(clampedMgr.load(cfgPath, &err));
        CHECK_EQ(clampedMgr.get().ui.chestOpenDelayTicks, 7);
        CHECK_EQ(clampedMgr.get().loadout.maxCustomSlotsPerPlayer, 5);
        CHECK(clampedMgr.get().tacz.provideSpareAmmoInBoxes);
        CHECK_EQ(clampedMgr.get().tacz.defaultAmmoBoxLevel, 2);
    }

    // Also test negative value clamped to 7 and higher value (>7) preserved
    {
        nlohmann::json jNeg = PluginConfig{};
        jNeg["ui"]["chestOpenDelayTicks"] = -5;
        CHECK(JsonStorage::writeJsonAtomic(cfgPath, jNeg, &err));
        ConfigManager negMgr;
        CHECK(negMgr.load(cfgPath, &err));
        CHECK_EQ(negMgr.get().ui.chestOpenDelayTicks, 7);

        nlohmann::json jHigh = PluginConfig{};
        jHigh["ui"]["chestOpenDelayTicks"] = 12;
        CHECK(JsonStorage::writeJsonAtomic(cfgPath, jHigh, &err));
        ConfigManager highMgr;
        CHECK(highMgr.load(cfgPath, &err));
        CHECK_EQ(highMgr.get().ui.chestOpenDelayTicks, 12);
    }

    // Persist setGlobalLobby and verify identical reload
    Location const expectedLobby{1, 100.5f, 65.0f, -20.5f, 90.0f, 0.0f};
    CHECK(mgr.setGlobalLobby(expectedLobby, &err));
    CHECK(err.empty());
    CHECK(mgr.get().globalLobby.configured);
    CHECK(mgr.get().globalLobby.spawn == expectedLobby);

    PluginConfig const snapshotBeforeReload = mgr.get();
    CHECK(mgr.reload(&err));
    CHECK(err.empty());
    CHECK(mgr.get() == snapshotBeforeReload);
    CHECK(mgr.get().globalLobby.configured);
    CHECK(mgr.get().globalLobby.spawn == expectedLobby);

    ConfigManager freshMgr;
    CHECK(freshMgr.load(cfgPath, &err));
    CHECK(err.empty());
    CHECK(freshMgr.get() == snapshotBeforeReload);
    CHECK(freshMgr.get().globalLobby.spawn == expectedLobby);
}

// ============================================================================
// 6. JsonStorage Tests
// ============================================================================

void testJsonStorageRoomsUtf8AtomicAndDelete() {
    TempDirGuard tmp("json_rooms");
    auto const   roomsDir = tmp.path() / "rooms";

    RoomConfig r1{};
    r1.id             = "攻坚训练场";
    r1.displayName    = "攻坚训练场";
    r1.mode           = GameModeType::TeamDeathmatch;
    r1.maxPlayers     = 16;
    r1.minPlayers     = 2;
    r1.countdownSec   = 10;
    r1.waitTimeoutSec = 120;
    r1.gatherPoint    = Location{0, 10.5f, 65.0f, -15.5f, 90.0f, 0.0f};
    r1.rolePoints[PointRole::RedSpawn] = {
        Location{1, -20.0f, 64.0f, 0.0f, 90.0f, 0.0f},
        Location{1, -24.0f, 64.0f, 4.0f, 90.0f, 0.0f},
    };
    r1.rolePoints[PointRole::BlueSpawn] = {
        Location{1, 20.0f, 64.0f, 0.0f, -90.0f, 0.0f},
        Location{1, 24.0f, 64.0f, -4.0f, -90.0f, 0.0f},
    };
    r1.bounds.enabled   = true;
    r1.bounds.dimension = 1;
    r1.bounds.minX      = -40.0f;
    r1.bounds.maxX      = 40.0f;
    r1.bounds.minY      = 50.0f;
    r1.bounds.maxY      = 100.0f;
    r1.bounds.minZ      = -40.0f;
    r1.bounds.maxZ      = 40.0f;
    r1.rules.targetScore = 40;

    RoomConfig r2{};
    r2.id             = "靶场";
    r2.displayName    = "靶场";
    r2.mode           = GameModeType::FreeForAll;
    r2.maxPlayers     = 5;
    r2.minPlayers     = 2;
    r2.countdownSec   = 5;
    r2.waitTimeoutSec = 60;
    r2.gatherPoint    = Location{0, 0.0f, 70.0f, 0.0f, 0.0f, 0.0f};
    r2.rolePoints[PointRole::NeutralSpawn] = {
        Location{0, 5.0f, 70.0f, 5.0f, 0.0f, 0.0f},
        Location{0, -5.0f, 70.0f, -5.0f, 180.0f, 0.0f},
    };

    std::string err;
    CHECK(JsonStorage::saveRoom(roomsDir, r1, &err));
    CHECK(err.empty());
    CHECK(JsonStorage::saveRoom(roomsDir, r2, &err));
    CHECK(err.empty());

    // Confirm no lingering .tmp files remain after atomic rename
    for (auto const& entry : std::filesystem::directory_iterator(roomsDir)) {
        CHECK_NE(JsonStorage::pathToUtf8(entry.path().extension()), std::string(".tmp"));
    }

    std::vector<std::string> loadErrors;
    auto const               loaded = JsonStorage::loadAllRooms(roomsDir, &loadErrors);
    CHECK(loadErrors.empty());
    CHECK_EQ(loaded.size(), size_t{2});

    auto findById = [&](std::string_view id) -> RoomConfig const* {
        for (auto const& r : loaded) {
            if (r.id == id) {
                return &r;
            }
        }
        return nullptr;
    };

    auto const* p1 = findById("攻坚训练场");
    auto const* p2 = findById("靶场");
    CHECK(p1 != nullptr);
    CHECK(p2 != nullptr);
    CHECK_EQ(p1->displayName, std::string("攻坚训练场"));
    CHECK_EQ(p1->mode, GameModeType::TeamDeathmatch);
    CHECK_EQ(p1->maxPlayers, 16);
    CHECK(p1->gatherPoint.has_value() && *p1->gatherPoint == *r1.gatherPoint);
    CHECK(p1->getRolePoints(PointRole::RedSpawn) == r1.getRolePoints(PointRole::RedSpawn));
    CHECK(p1->getRolePoints(PointRole::BlueSpawn) == r1.getRolePoints(PointRole::BlueSpawn));
    CHECK(p1->bounds == r1.bounds);
    CHECK(p1->rules == r1.rules);

    CHECK_EQ(p2->displayName, std::string("靶场"));
    CHECK_EQ(p2->mode, GameModeType::FreeForAll);
    CHECK_EQ(p2->maxPlayers, 5);
    CHECK(p2->getRolePoints(PointRole::NeutralSpawn) == r2.getRolePoints(PointRole::NeutralSpawn));

    // Overwrite existing room atomically and verify update
    r1.rules.targetScore = 75;
    r1.maxPlayers        = 12;
    CHECK(JsonStorage::saveRoom(roomsDir, r1, &err));
    auto const reloadedAfterUpdate = JsonStorage::loadAllRooms(roomsDir, &loadErrors);
    CHECK(loadErrors.empty());
    bool foundUpdated = false;
    for (auto const& r : reloadedAfterUpdate) {
        if (r.id == "攻坚训练场") {
            CHECK_EQ(r.rules.targetScore, 75);
            CHECK_EQ(r.maxPlayers, 12);
            foundUpdated = true;
        }
    }
    CHECK(foundUpdated);

    // Delete room file
    CHECK(JsonStorage::deleteRoomFile(roomsDir, "靶场", &err));
    CHECK(!std::filesystem::exists(JsonStorage::getRoomFilePath(roomsDir, "靶场")));
    auto const afterDelete = JsonStorage::loadAllRooms(roomsDir, &loadErrors);
    CHECK(loadErrors.empty());
    CHECK_EQ(afterDelete.size(), size_t{1});
    CHECK_EQ(afterDelete[0].id, std::string("攻坚训练场"));

    // Deleting missing room fails cleanly with error
    CHECK(!JsonStorage::deleteRoomFile(roomsDir, "靶场", &err));
    CHECK(!err.empty());

    // Filename sanitization sanity
    CHECK_EQ(JsonStorage::sanitizeFilename("攻坚训练场"), std::string("攻坚训练场"));
    CHECK_EQ(JsonStorage::sanitizeFilename("CON"), std::string("_CON"));
    CHECK_EQ(JsonStorage::sanitizeFilename("a/b:c*d?"), std::string("a_b_c_d_"));
}

void testJsonStorageArmoryAndKitsRoundtrip() {
    TempDirGuard tmp("json_armory_kits");
    auto const   armoryPath = tmp.path() / "armory.json";
    auto const   kitsPath   = tmp.path() / "kits.json";

    ArmoryData armory{};
    armory.schemaVersion = 1;

    ArmoryItem gun{};
    gun.id                   = "ak47_bare";
    gun.category             = ArmoryCategory::Primary;
    gun.displayName          = "AK-47 裸枪";
    gun.subCategory          = "突击步枪";
    gun.iconItemId           = "tacz:modern_kinetic_gun";
    gun.lore                 = {"高伤害步枪", "支持自定义配件"};
    gun.isBareGun            = true;
    gun.allowModify          = true;
    gun.taczEntityId         = "tacz:ak47";
    gun.defaultAmmoId        = "tacz:762x39";
    gun.defaultAmmoStacks    = 4;
    gun.allowedAttachmentIds = {"scope_reddot", "muzzle_silencer"};
    gun.rawItemNbtB64        = base64Encode(std::string_view("\x0A\x00\x01\xFF", 4));
    gun.enabled              = true;

    ArmoryItem scope{};
    scope.id             = "scope_reddot";
    scope.category       = ArmoryCategory::Attachment;
    scope.displayName    = "红点瞄具";
    scope.subCategory    = "光学瞄具";
    scope.iconItemId     = "tacz:attachment";
    scope.attachmentSlot = AttachmentSlot::Scope;
    scope.taczEntityId   = "tacz:sight_sro_dot";
    scope.rawItemNbtB64  = base64Encode("scope-nbt-payload");
    scope.enabled        = true;

    armory.items = {gun, scope};

    std::string err;
    CHECK(JsonStorage::saveArmory(armoryPath, armory, &err));
    CHECK(err.empty());
    ArmoryData const loadedArmory = JsonStorage::loadArmory(armoryPath, &err);
    CHECK(err.empty());
    CHECK(loadedArmory == armory);

    KitsData kits{};
    kits.schemaVersion = 1;

    PresetKit assault{};
    assault.id                 = "kit_assault";
    assault.displayName        = "突击兵套装";
    assault.description        = "均衡中近距离火力";
    assault.iconItemId         = "minecraft:iron_chestplate";
    assault.isDefault          = true;
    assault.allowCustomizeBase = true;
    assault.previewChestLoc    = BlockLocation{0, 12, 65, -8};
    assault.items              = {
        KitSlotItem{0, gun.rawItemNbtB64, "ak47_bare"},
        KitSlotItem{1, base64Encode("pistol-nbt"), "deagle"},
        KitSlotItem{2, base64Encode("knife-nbt"), "tactical_knife"},
    };
    assault.enabled = true;

    PresetKit sniper{};
    sniper.id                 = "kit_sniper";
    sniper.displayName        = "狙击手套装";
    sniper.description        = "远程精确打击";
    sniper.isDefault          = false;
    sniper.allowCustomizeBase = false;
    sniper.items              = {KitSlotItem{0, base64Encode("sniper-nbt"), "m95_bare"}};
    sniper.enabled            = true;

    kits.kits = {assault, sniper};

    CHECK(JsonStorage::saveKits(kitsPath, kits, &err));
    CHECK(err.empty());
    KitsData const loadedKits = JsonStorage::loadKits(kitsPath, &err);
    CHECK(err.empty());
    CHECK(loadedKits == kits);
}

// ============================================================================
// 7. SqliteDb Tests (WAL + all 5 tables)
// ============================================================================

std::string queryJournalModeDirect(std::filesystem::path const& dbPath) {
    sqlite3* rawDb = nullptr;
    std::string const utf8Path = JsonStorage::pathToUtf8(dbPath);
    if (sqlite3_open_v2(utf8Path.c_str(), &rawDb, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK || rawDb == nullptr) {
        if (rawDb != nullptr) {
            sqlite3_close(rawDb);
        }
        return {};
    }

    std::string mode;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(rawDb, "PRAGMA journal_mode;", -1, &stmt, nullptr) == SQLITE_OK && stmt != nullptr) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            unsigned char const* txt = sqlite3_column_text(stmt, 0);
            if (txt != nullptr) {
                mode = reinterpret_cast<char const*>(txt);
            }
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(rawDb);
    return mode;
}

void testSqliteDbAllFiveTablesAndWal() {
    TempDirGuard tmp("sqlite");
    auto const   dbPath = tmp.path() / "data" / "gamemod.db";

    SqliteDb    db;
    std::string err;
    CHECK(db.open(dbPath, &err));
    CHECK(err.empty());
    CHECK(db.isOpen());

    // Verify WAL mode is genuinely active
    CHECK_EQ(detail::toAsciiLower(queryJournalModeDirect(dbPath)), std::string("wal"));

    // ---- Table 1: player_preferences ----
    CHECK(!db.getPreference("uuid-alice").has_value());

    PlayerPreferenceRecord pref{};
    pref.uuid              = "uuid-alice";
    pref.lastName          = "爱丽丝";
    pref.uiStylePref       = UiStylePreference::Chest;
    pref.lastBuildPlatform = 7;
    pref.lastLoadoutRef    = "custom:1";
    pref.updatedAt         = 1700000100;
    CHECK(db.upsertPreference(pref));

    auto loadedPref = db.getPreference("uuid-alice");
    CHECK(loadedPref.has_value());
    CHECK(*loadedPref == pref);

    // Update via upsert
    pref.lastName       = "爱丽丝_改名";
    pref.uiStylePref    = UiStylePreference::Form;
    pref.lastLoadoutRef = "preset:kit_assault";
    pref.updatedAt      = 1700000200;
    CHECK(db.upsertPreference(pref));
    loadedPref = db.getPreference("uuid-alice");
    CHECK(loadedPref.has_value());
    CHECK(*loadedPref == pref);

    // ---- Table 2: player_loadouts (5 slots, FromBareGun + FromPresetClone) ----
    {
        PlayerCustomLoadout invalidLow{};
        invalidLow.uuid      = "uuid-alice";
        invalidLow.slotIndex = 0;
        CHECK(!db.upsertLoadout(invalidLow));

        PlayerCustomLoadout invalidHigh{};
        invalidHigh.uuid      = "uuid-alice";
        invalidHigh.slotIndex = 6;
        CHECK(!db.upsertLoadout(invalidHigh));
        CHECK(!db.getLoadout("uuid-alice", 0).has_value());
        CHECK(!db.getLoadout("uuid-alice", 6).has_value());
    }

    std::vector<PlayerCustomLoadout> expectedLoadouts;
    for (int slot = 1; slot <= 5; ++slot) {
        PlayerCustomLoadout lo{};
        lo.uuid           = "uuid-alice";
        lo.slotIndex      = slot;
        lo.name           = "配装槽位" + std::to_string(slot);
        lo.source         = (slot <= 3) ? LoadoutSourceType::FromBareGun : LoadoutSourceType::FromPresetClone;
        lo.baseKitId      = (slot <= 3) ? "" : "kit_assault";
        lo.meleeArmoryId  = "tactical_knife";
        lo.tacticalArmoryIds = {"frag_grenade", "flashbang"};
        lo.updatedAtEpoch = 1700001000 + slot;

        CustomizedWeaponSpec primary{};
        primary.baseArmoryId = "ak47_bare";
        primary.gunId        = "tacz:ak47";
        primary.fireMode     = (slot % 2 == 0) ? "SEMI" : "AUTO";
        primary.attachments[static_cast<size_t>(AttachmentSlot::Scope)]       = "tacz:sight_sro_dot";
        primary.attachments[static_cast<size_t>(AttachmentSlot::Muzzle)]      = "tacz:muzzle_silencer_knight_qd";
        primary.attachments[static_cast<size_t>(AttachmentSlot::ExtendedMag)] = "tacz:extended_mag_3";
        primary.bakedItemNbtB64 = base64Encode("baked-primary-" + std::to_string(slot));
        lo.primary              = primary;

        if (slot != 5) {
            CustomizedWeaponSpec secondary{};
            secondary.baseArmoryId    = "deagle_bare";
            secondary.gunId           = "tacz:deagle";
            secondary.fireMode        = "SEMI";
            secondary.attachments[static_cast<size_t>(AttachmentSlot::Laser)] = "tacz:laser_compact";
            secondary.bakedItemNbtB64 = base64Encode("baked-secondary-" + std::to_string(slot));
            lo.secondary              = secondary;
        }

        CHECK(db.upsertLoadout(lo));
        auto const got = db.getLoadout("uuid-alice", slot);
        CHECK(got.has_value());
        CHECK(*got == lo);
        expectedLoadouts.push_back(lo);
    }

    auto const all5 = db.getAllLoadouts("uuid-alice");
    CHECK_EQ(all5.size(), size_t{5});
    for (size_t i = 0; i < 5; ++i) {
        CHECK(all5[i] == expectedLoadouts[i]);
    }

    // Update slot 3 in place
    expectedLoadouts[2].name      = "狙击改枪方案";
    expectedLoadouts[2].source    = LoadoutSourceType::FromPresetClone;
    expectedLoadouts[2].baseKitId = "kit_sniper";
    CHECK(db.upsertLoadout(expectedLoadouts[2]));
    auto const gotSlot3 = db.getLoadout("uuid-alice", 3);
    CHECK(gotSlot3.has_value());
    CHECK(*gotSlot3 == expectedLoadouts[2]);

    // Delete slot 2
    CHECK(db.deleteLoadout("uuid-alice", 2));
    CHECK(!db.deleteLoadout("uuid-alice", 2)); // second delete returns false
    CHECK(!db.getLoadout("uuid-alice", 2).has_value());
    auto const afterDelLoadouts = db.getAllLoadouts("uuid-alice");
    CHECK_EQ(afterDelLoadouts.size(), size_t{4});
    CHECK_EQ(afterDelLoadouts[0].slotIndex, 1);
    CHECK_EQ(afterDelLoadouts[1].slotIndex, 3);
    CHECK_EQ(afterDelLoadouts[2].slotIndex, 4);
    CHECK_EQ(afterDelLoadouts[3].slotIndex, 5);

    // ---- Table 3: player_snapshots (with binary NUL blobs) ----
    CHECK(!db.hasActiveSnapshot("uuid-alice"));
    CHECK(!db.getActiveSnapshot("uuid-alice").has_value());

    std::vector<uint8_t> invBlob(260);
    invBlob[0] = 0x00;
    invBlob[1] = 0x00;
    for (size_t i = 0; i < 256; ++i) {
        invBlob[2 + i] = static_cast<uint8_t>(i);
    }
    invBlob[258] = 0x00;
    invBlob[259] = 0xFF;

    PlayerSnapshotRecord snap{};
    snap.uuid         = "uuid-alice";
    snap.xuid         = "2535412345678901";
    snap.playerName   = "爱丽丝";
    snap.contextType  = "room";
    snap.roomId       = "攻坚训练场";
    snap.state        = "ACTIVE";
    snap.inventoryNbt = invBlob;
    snap.armorNbt     = {0x00, 0x0A, 0x00, 0xBB, 0x00};
    snap.offhandNbt   = {0x00};
    snap.health       = 17.5f;
    snap.food         = 18;
    snap.xpLevel      = 42;
    snap.gamemode     = 0;
    snap.origin       = Location{1, 12.5f, 64.0f, -33.25f, 180.0f, -15.5f};
    snap.createdAt    = 1700002000;

    CHECK(db.saveActiveSnapshot(snap));
    CHECK(db.hasActiveSnapshot("uuid-alice"));

    auto const loadedSnap = db.getActiveSnapshot("uuid-alice");
    CHECK(loadedSnap.has_value());
    CHECK(*loadedSnap == snap);
    CHECK_EQ(loadedSnap->inventoryNbt.size(), size_t{260});
    CHECK_EQ(loadedSnap->armorNbt.size(), size_t{5});
    CHECK_EQ(loadedSnap->offhandNbt.size(), size_t{1});

    CHECK(db.markSnapshotRestoredAndDelete("uuid-alice"));
    CHECK(!db.hasActiveSnapshot("uuid-alice"));
    CHECK(!db.getActiveSnapshot("uuid-alice").has_value());

    // ---- Table 4: player_stats (accumulation + best_streak + leaderboard) ----
    CHECK(!db.getPlayerStats("uuid-alice").has_value());

    PlayerMatchStats m1{};
    m1.kills     = 10;
    m1.deaths    = 4;
    m1.assists   = 3;
    m1.headshots = 2;
    m1.maxStreak = 5;
    m1.streak    = 2;
    CHECK(db.recordMatchPlayerStats("uuid-alice", "爱丽丝", true, m1));

    PlayerMatchStats m2{};
    m2.kills     = 7;
    m2.deaths    = 6;
    m2.assists   = 1;
    m2.headshots = 4;
    m2.maxStreak = 3;
    m2.streak    = 8; // higher active streak -> best_streak becomes 8
    CHECK(db.recordMatchPlayerStats("uuid-alice", "爱丽丝", false, m2));

    PlayerMatchStats m3{};
    m3.kills     = 5;
    m3.deaths    = 2;
    m3.assists   = 2;
    m3.headshots = 1;
    m3.maxStreak = 4;
    m3.streak    = 1; // lower -> best_streak must remain 8
    CHECK(db.recordMatchPlayerStats("uuid-alice", "爱丽丝_新名", true, m3));

    auto const aliceStats = db.getPlayerStats("uuid-alice");
    CHECK(aliceStats.has_value());
    CHECK_EQ(aliceStats->lastName, std::string("爱丽丝_新名"));
    CHECK_EQ(aliceStats->matchesPlayed, 3);
    CHECK_EQ(aliceStats->wins, 2);
    CHECK_EQ(aliceStats->kills, 22);
    CHECK_EQ(aliceStats->deaths, 12);
    CHECK_EQ(aliceStats->assists, 6);
    CHECK_EQ(aliceStats->headshots, 7);
    CHECK_EQ(aliceStats->bestStreak, 8);

    // Additional players to verify leaderboard ordering: kills DESC, wins DESC, deaths ASC
    CHECK(db.recordMatchPlayerStats("uuid-bob", "Bob", true, PlayerMatchStats{30, 5, 2, 10, 0, 9, 0.0f}));
    CHECK(db.recordMatchPlayerStats("uuid-carol", "Carol", true, PlayerMatchStats{22, 8, 1, 5, 0, 6, 0.0f}));
    CHECK(db.recordMatchPlayerStats("uuid-carol", "Carol", true, PlayerMatchStats{0, 0, 0, 0, 0, 0, 0.0f}));
    CHECK(db.recordMatchPlayerStats("uuid-carol", "Carol", true, PlayerMatchStats{0, 0, 0, 0, 0, 0, 0.0f}));
    CHECK(db.recordMatchPlayerStats("uuid-dave", "Dave", true, PlayerMatchStats{22, 5, 0, 3, 0, 4, 0.0f}));
    CHECK(db.recordMatchPlayerStats("uuid-dave", "Dave", true, PlayerMatchStats{0, 0, 0, 0, 0, 0, 0.0f}));

    auto const top3 = db.getTopKillLeaders(3);
    CHECK_EQ(top3.size(), size_t{3});
    CHECK_EQ(top3[0].uuid, std::string("uuid-bob"));   // 30 kills
    CHECK_EQ(top3[1].uuid, std::string("uuid-carol")); // 22 kills, 3 wins
    CHECK_EQ(top3[2].uuid, std::string("uuid-dave"));  // 22 kills, 2 wins, 5 deaths

    auto const top10 = db.getTopKillLeaders(10);
    CHECK_EQ(top10.size(), size_t{4});
    CHECK_EQ(top10[3].uuid, std::string("uuid-alice")); // 22 kills, 2 wins, 12 deaths

    // ---- Table 5: match_history ----
    MatchHistoryRecord h1{};
    h1.roomId      = "攻坚训练场";
    h1.mode        = "td";
    h1.winnerTeam  = "red";
    h1.redScore    = 50;
    h1.blueScore   = 42;
    h1.mvpUuid     = "uuid-bob";
    h1.mvpName     = "Bob";
    h1.durationSec = 320;
    h1.finishedAt  = 1700010000;

    MatchHistoryRecord h2{};
    h2.roomId      = "靶场";
    h2.mode        = "ffa";
    h2.winnerTeam  = "none";
    h2.redScore    = 25;
    h2.blueScore   = 0;
    h2.mvpUuid     = "uuid-alice";
    h2.mvpName     = "爱丽丝";
    h2.durationSec = 240;
    h2.finishedAt  = 1700020000;

    MatchHistoryRecord h3{};
    h3.roomId      = "攻坚训练场";
    h3.mode        = "td";
    h3.winnerTeam  = "blue";
    h3.redScore    = 38;
    h3.blueScore   = 50;
    h3.mvpUuid     = "uuid-carol";
    h3.mvpName     = "Carol";
    h3.durationSec = 410;
    h3.finishedAt  = 1700020000; // same finishedAt as h2 -> higher match_id sorts first

    int64_t id1 = 0;
    int64_t id2 = 0;
    int64_t id3 = 0;
    CHECK(db.insertMatchHistory(h1, &id1));
    CHECK(db.insertMatchHistory(h2, &id2));
    CHECK(db.insertMatchHistory(h3, &id3));
    CHECK(id1 > 0 && id2 > id1 && id3 > id2);
    h1.matchId = id1;
    h2.matchId = id2;
    h3.matchId = id3;

    auto const recent2 = db.getRecentMatches(2);
    CHECK_EQ(recent2.size(), size_t{2});
    CHECK(recent2[0] == h3);
    CHECK(recent2[1] == h2);

    auto const recentAll = db.getRecentMatches(10);
    CHECK_EQ(recentAll.size(), size_t{3});
    CHECK(recentAll[0] == h3);
    CHECK(recentAll[1] == h2);
    CHECK(recentAll[2] == h1);

    // Close and reopen DB to confirm durability
    db.close();
    CHECK(!db.isOpen());

    SqliteDb db2;
    CHECK(db2.open(dbPath, &err));
    CHECK(err.empty());
    CHECK(db2.getPreference("uuid-alice").has_value());
    CHECK_EQ(db2.getAllLoadouts("uuid-alice").size(), size_t{4});
    CHECK(db2.getPlayerStats("uuid-alice").has_value());
    CHECK_EQ(db2.getPlayerStats("uuid-alice")->kills, 22);
    CHECK_EQ(db2.getRecentMatches(10).size(), size_t{3});
    db2.close();
}

void testObjectiveCaptureAndContest() {
    Location const site{1, 1.0f, 64.0f, 2.0f, 0.0f, 0.0f};
    Location const anotherDimension{0, 1.0f, 64.0f, 2.0f, 0.0f, 0.0f};
    DominationSettings settings;
    settings.zones[0] = ObjectiveZone{site, 4.0};
    settings.targetScore = 2;
    settings.matchDurationTicks = 100;
    settings.captureTicks = 4;
    settings.scoreIntervalTicks = 4;
    DominationRules rules;
    rules.start(settings, 100);
    std::array roster{
        ModeParticipant{"red", TeamId::Red, true, site},
        ModeParticipant{"blue", TeamId::Blue, true, site},
    };
    rules.tick(104, roster);
    CHECK(rules.objectives()[0].contested);
    CHECK_EQ(rules.scores().red, 0);
    roster[1].location = anotherDimension;
    rules.tick(108, roster);
    CHECK(!rules.objectives()[0].contested);
    CHECK_EQ(rules.objectives()[0].owner, TeamId::Red);
    CHECK_EQ(rules.scores().red, 1);
    rules.tick(108, roster);
    CHECK_EQ(rules.scores().red, 1);
    rules.tick(180, roster);
    CHECK_EQ(rules.scores().red, 2);
    CHECK(rules.outcome());
    CHECK_EQ(rules.outcome()->winner, TeamId::Red);
    CHECK_EQ(rules.outcome()->reason, ModeEndReason::TargetScore);
    settings.matchDurationTicks = 0;
    rules.start(settings, 100);
    rules.tick(100, roster);
    CHECK(rules.outcome() && rules.outcome()->isDraw());
}

void testBombClockRoundAndDefuse() {
    Location const site{1, 1.0f, 64.0f, 2.0f, 0.0f, 0.0f};
    Location const outside{1, 20.0f, 64.0f, 2.0f, 0.0f, 0.0f};
    SearchAndDestroySettings settings;
    settings.sites[0] = ObjectiveZone{site, 3.0};
    settings.roundDurationTicks = 40;
    settings.bombDurationTicks = 5;
    settings.plantTicks = 3;
    settings.defuseTicks = 2;
    settings.targetRoundWins = 1;
    std::array roster{
        ModeParticipant{"red", TeamId::Red, true, site},
        ModeParticipant{"blue", TeamId::Blue, true, outside},
        ModeParticipant{"late", TeamId::Red, true, outside},
    };
    auto const opening = std::span(roster).first(2);
    SearchAndDestroyRules rules;
    rules.start(settings, 100, opening);
    CHECK(!rules.canParticipate("late"));
    CHECK(rules.interact("red", 102, roster));
    rules.tick(120, roster);
    CHECK_EQ(rules.round().reason, ModeEndReason::BombDetonated);
    CHECK(rules.outcome());
    CHECK_EQ(rules.outcome()->winner, TeamId::Red);
    settings.targetRoundWins = 2;
    rules.start(settings, 100, opening);
    CHECK(rules.interact("red", 102, opening));
    rules.tick(105, opening);
    CHECK_EQ(rules.round().phase, SearchRoundPhase::BombPlanted);
    roster[0].location = outside;
    roster[1].location = site;
    CHECK(rules.interact("blue", 106, opening));
    rules.tick(108, opening);
    CHECK_EQ(rules.round().reason, ModeEndReason::BombDefused);
    CHECK_EQ(rules.scores().blue, 1);
    CHECK(rules.beginNextRound(122, roster));
    CHECK_EQ(rules.round().attackers, TeamId::Blue);
    CHECK(rules.canParticipate("late"));
    roster[0].alive = false;
    rules.tick(123, roster);
    roster[0].alive = true;
    rules.tick(124, roster);
    CHECK(!rules.canParticipate("red"));
    CHECK(!rules.outcome());
}

void testSoloScoreAndTimeTie() {
    FreeForAllRules rules;
    rules.start({.targetScore = 2, .matchDurationTicks = 10}, 100);
    rules.onKill("A", "A", 101);
    rules.onKill("A", "B", 102);
    rules.onKill("B", "A", 103);
    CHECK_EQ(rules.leaderScore(), 1);
    CHECK(!rules.outcome());
    rules.onKill("B", "A", 110);
    CHECK(rules.outcome() && rules.outcome()->isDraw());
    CHECK_EQ(rules.outcome()->reason, ModeEndReason::TimeExpired);
    CHECK_EQ(rules.score("B"), 1);
    rules.start({.targetScore = 1, .matchDurationTicks = 10}, 200);
    rules.onKill("A", "B", 201);
    CHECK(rules.outcome());
    CHECK_EQ(rules.outcome()->winnerUuid, std::string("A"));
    CHECK_EQ(rules.outcome()->winner, TeamId::None);
}

void testWeaponUnlockBalances() {
    TempDirGuard temp("sqlite-weapon-unlocks");
    auto const dbPath = temp.path() / "unlocks.db";
    SqliteDb writer, reader;
    CHECK(writer.open(dbPath));
    CHECK(reader.open(dbPath));
    CHECK_EQ(reader.getWeaponPoints("player"), std::optional<int64_t>{0});
    CHECK_EQ(reader.unlockWeapon("player", "weapon-1", 1), WeaponUnlockResult::InsufficientPoints);
    CHECK_EQ(writer.unlockWeapon("player", "weapon-1", 0), WeaponUnlockResult::Error);
    PlayerMatchStats result;
    result.kills = 4;
    CHECK(writer.recordMatchPlayerStats("player", "Player", true, result));
    CHECK_EQ(reader.getWeaponPoints("player"), std::optional<int64_t>{4});
    CHECK_EQ(reader.unlockWeapon("player", "weapon-1", 3), WeaponUnlockResult::Unlocked);
    CHECK_EQ(writer.unlockWeapon("player", "weapon-1", 3), WeaponUnlockResult::AlreadyOwned);
    CHECK_EQ(writer.unlockWeapon("player", "weapon-2", 2), WeaponUnlockResult::InsufficientPoints);
    CHECK_EQ(writer.unlockWeapon("player", "weapon-2", 1), WeaponUnlockResult::Unlocked);
    CHECK_EQ(writer.getWeaponPoints("player"), std::optional<int64_t>{0});
    CHECK_EQ(writer.getPlayerStats("player")->kills, 4);
    CHECK(!reader.hasWeaponUnlock("other", "weapon-1"));
    reader.close();
    CHECK(reader.open(dbPath));
    CHECK(reader.hasWeaponUnlock("player", "weapon-1"));
    CHECK(reader.hasWeaponUnlock("player", "weapon-2"));
    CHECK_EQ(reader.getWeaponPoints("player"), std::optional<int64_t>{0});

    ArmoryItem item;
    item.requiredKills = 123;
    nlohmann::json priced = item;
    CHECK_EQ(priced.get<ArmoryItem>().requiredKills, 123);
    priced.erase("requiredKills");
    CHECK_EQ(priced.get<ArmoryItem>().requiredKills, 0);
    priced["requiredKills"] = -1;
    bool rejected = false;
    try { (void)priced.get<ArmoryItem>(); } catch (std::invalid_argument const&) { rejected = true; }
    CHECK(rejected);
}

void testSqliteLegacyMatchMigration() {
    TempDirGuard temp("sqlite-legacy");
    auto const dbPath = temp.path() / "legacy.db";
    sqlite3* legacy = nullptr;
    CHECK_EQ(sqlite3_open(JsonStorage::pathToUtf8(dbPath).c_str(), &legacy), SQLITE_OK);
    int const rc = sqlite3_exec(legacy, R"SQL(
        CREATE TABLE match_history (match_id INTEGER PRIMARY KEY AUTOINCREMENT, room_id TEXT NOT NULL,
            mode TEXT NOT NULL, winner_team TEXT NOT NULL, red_score INTEGER NOT NULL, blue_score INTEGER NOT NULL,
            mvp_uuid TEXT NOT NULL DEFAULT '', mvp_name TEXT NOT NULL DEFAULT '', duration_sec INTEGER NOT NULL,
            finished_at INTEGER NOT NULL);
        INSERT INTO match_history (room_id, mode, winner_team, red_score, blue_score, duration_sec, finished_at)
            VALUES ('old', 'td', 'red', 50, 42, 40, 500);
    )SQL", nullptr, nullptr, nullptr);
    sqlite3_close(legacy);
    CHECK_EQ(rc, SQLITE_OK);
    SqliteDb db;
    std::string err;
    CHECK(db.open(dbPath, &err));
    auto old = db.getRecentMatches(1);
    CHECK_EQ(old.size(), size_t{1});
    CHECK_EQ(old[0].redScore, 50);
    CHECK(old[0].winnerUuid.empty());
    CHECK_EQ(old[0].soloScore, 0);
    MatchHistoryRecord solo;
    solo.roomId = "new";
    solo.mode = "ffa";
    solo.winnerTeam = "none";
    solo.winnerUuid = "winner";
    solo.soloScore = 12;
    solo.finishedAt = 501;
    CHECK(db.insertMatchHistory(solo));
    db.close();
    CHECK(db.open(dbPath, &err));
    auto recent = db.getRecentMatches(2);
    CHECK_EQ(recent.size(), size_t{2});
    CHECK_EQ(recent[0].winnerUuid, solo.winnerUuid);
    CHECK_EQ(recent[0].soloScore, solo.soloScore);
}

void testTaCZPackJsonIdenticalDuplicate() {
    using gamemod_tacz::pack_detail::PackJsonReader;
    auto const doc = PackJsonReader::parse(R"JSON({
        "can_slide": false,
        "children": [{ "data": [0, false] }, { "data": [1, true] }],
        /* The bundled M95 repeats can_slide unchanged. */ "can_slide": false,
        "nested": {"items": [1, {"value": "a"}]}, "nested": {"items": [1, {"value": "a"}]}
    })JSON");
    CHECK(doc.has_value());
    CHECK_EQ(doc->at("can_slide"), false);
    CHECK_EQ(doc->at("children").size(), size_t{2});
    CHECK_EQ(doc->at("nested").at("items")[size_t{1}].at("value"), "a");
    CHECK(!PackJsonReader::parse(R"({"can_slide":false, "can_slide":true})"));
    CHECK(!PackJsonReader::parse(R"({"v":{"items":[1]}, "v":{"items":[1.0]}})"));
    CHECK(!PackJsonReader::parse(R"({"data":[{"x":1, "\u0078":2}]})"));
    CHECK(!PackJsonReader::parse(R"({"v":1,})"));
    CHECK(!PackJsonReader::parse(std::string(129, '[') + "null" + std::string(129, ']')));
}

} // namespace

int main() {
    struct TestCase {
        char const*           name;
        std::function<void()> fn;
    };

    std::vector<TestCase> const tests = {
        {"base64_empty_and_ascii",                        testBase64EmptyAndAscii                       },
        {"base64_binary_with_nuls_all_bytes",             testBase64BinaryWithNulsAllBytes              },
        {"base64_whitespace_and_invalid_rejection",       testBase64WhitespaceAndInvalidRejection       },
        {"types_location_and_arena_bounds",               testLocationDistanceAndArenaBounds            },
        {"types_json_roundtrip",                          testTypesJsonRoundtrip                        },
        {"room_types_validate_params",                    testRoomParamsValidation                      },
        {"room_types_validate_points",                    testRoomPointsValidation                      },
        {"spawn_selector_farthest_from_enemy",            testSpawnSelectorFarthestFromEnemy            },
        {"spawn_selector_recent_reuse_rotation",          testSpawnSelectorRecentReuseRotation          },
        {"spawn_selector_too_close_penalty",              testSpawnSelectorTooClosePenalty              },
        {"spawn_selector_ignores_other_dimensions",       testSpawnSelectorIgnoresOtherDimensions       },
        {"spawn_selector_penalizes_confirmed_exposure",    testSpawnSelectorExposure                     },
        {"spawn_selector_single_spawn_and_empty",         testSpawnSelectorSingleSpawnAndEmptyFallback  },
        {"config_manager_defaults_invariants_persist",    testConfigManagerDefaultsInvariantsAndPersistence},
        {"json_storage_rooms_utf8_atomic_and_delete",     testJsonStorageRoomsUtf8AtomicAndDelete       },
        {"json_storage_armory_and_kits_roundtrip",        testJsonStorageArmoryAndKitsRoundtrip         },
        {"sqlite_db_wal_mode_and_all_five_tables",        testSqliteDbAllFiveTablesAndWal               },
        {"domination_capture_contest_and_score_clock",   testObjectiveCaptureAndContest              },
        {"snd_round_roster_and_bomb_clock",                testBombClockRoundAndDefuse                  },
        {"ffa_personal_score_and_deadline_tie",             testSoloScoreAndTimeTie                     },
        {"sqlite_db_migrates_preview_match_history",       testSqliteLegacyMatchMigration              },
        {"weapon_points_purchase_and_persistence",        testWeaponUnlockBalances                    },
        {"tacz_pack_accepts_only_identical_duplicate_keys", testTaCZPackJsonIdenticalDuplicate         },
    };

    int passed = 0;
    int failed = 0;

    for (auto const& tc : tests) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << '\n';
            ++passed;
        } catch (TestFailure const& ex) {
            std::cout << "[FAIL] " << tc.name << ": " << ex.what() << '\n';
            ++failed;
        } catch (std::exception const& ex) {
            std::cout << "[FAIL] " << tc.name << ": unexpected std::exception: " << ex.what() << '\n';
            ++failed;
        } catch (...) {
            std::cout << "[FAIL] " << tc.name << ": unexpected unknown exception\n";
            ++failed;
        }
    }

    std::cout << "=== L0 Unit Tests: " << passed << " passed, " << failed << " failed (" << tests.size()
              << " total) ===\n";
    return failed == 0 ? 0 : 1;
}
