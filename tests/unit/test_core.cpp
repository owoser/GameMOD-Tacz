#include "arena/DirtyBlockTracker.h"
#include "arena/SgpkTemplateCodec.h"
#include "arena/SlotPool.h"
#include "armory/ArmoryManager.h"
#include "armory/LoadoutTypes.h"
#include "armory/PackJson.h"
#include "armory/TaczPackCatalog.h"
#include "armory/WhitelistAuditor.h"
#include "core/Base64.h"
#include "core/Config.h"
#include "core/I18n.h"
#include "core/Types.h"
#include "economy/EconomyService.h"
#include "items/FunctionalItems.h"
#include "mode/ObjectiveRules.h"
#include "mode/SpawnSelector.h"
#include "net/ProtocolSchemas.h"
#include "room/RoomTypes.h"
#include "storage/JsonStorage.h"
#include "storage/SqliteDb.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <sqlite3.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_set>
#include <vector>

// DirtyBlockTracker treats states as opaque identities; no Bedrock Block is linked in L0.
class Block {};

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

#define CHECK_MSG(cond, msg)                                                              \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            failAt(__FILE__, __LINE__, std::string("CHECK failed: ") + #cond + ": " + (msg)); \
        }                                                                                \
    } while (false)

std::filesystem::path gScratchDir;

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view tag) {
        static uint64_t sCounter = 0;
        std::string const dirName = std::string(tag) + "_" + std::to_string(++sCounter);
        mPath = gScratchDir / JsonStorage::utf8ToPath(dirName);
        std::error_code ec;
        if (!std::filesystem::create_directory(mPath, ec)) {
            throw TestFailure("Failed to create fresh temp dir: " + ec.message());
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
    std::string const utf8Text = "攻坚训练场 / 靶场 - BedrockOps 100%";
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

void testRoomProtocolHostConfigAndAction() {
    using net::HostConfigDto;
    using net::RoomActionType;
    CHECK_EQ(static_cast<std::uint8_t>(RoomActionType::AdminCommand), std::uint8_t{14});
    CHECK_EQ(static_cast<std::uint8_t>(RoomActionType::RespawnNow), std::uint8_t{15});
    CHECK(net::isValidRoomAction(static_cast<std::uint8_t>(RoomActionType::RespawnNow)));
    CHECK(!net::isValidRoomAction(16));
    CHECK(!net::isValidRoomAction(255));

    nlohmann::json const legacy{{"roomId", "r1"}, {"mode", "dom"}};
    auto cfg = legacy.get<HostConfigDto>();
    CHECK_EQ(cfg.roomState, "waiting");
    CHECK_EQ(cfg.mode, "dom");
    for (auto const state : {RoomState::Waiting, RoomState::Preparing, RoomState::Countdown, RoomState::InGame, RoomState::Ending}) {
        cfg.roomState = toString(state);
        nlohmann::json const snapshot = cfg;
        CHECK_EQ(snapshot.at("roomState").get<std::string>(), std::string(toString(state)));
        CHECK_EQ(snapshot.get<HostConfigDto>().roomState, cfg.roomState);
    }
}

void testManualRespawnEligibilityAndCooldown() {
    RoomPlayer player;
    CHECK(!canUseManualRespawn(RoomState::InGame, GameModeType::TeamDeathmatch, &player));
    player.respawnAtTick = 160;
    for (auto const mode : {GameModeType::TeamDeathmatch, GameModeType::Domination, GameModeType::FreeForAll}) {
        CHECK(canUseManualRespawn(RoomState::InGame, mode, &player));
    }
    CHECK(!canUseManualRespawn(RoomState::InGame, GameModeType::SearchAndDestroy, &player));
    CHECK(!canUseManualRespawn(RoomState::InGame, GameModeType::TeamDeathmatch, nullptr));
    CHECK(!canUseManualRespawn(RoomState::Countdown, GameModeType::TeamDeathmatch, &player));
    CHECK(!canUseManualRespawn(RoomState::Ending, GameModeType::TeamDeathmatch, &player));
    player.alive = true;
    CHECK(!canUseManualRespawn(RoomState::InGame, GameModeType::TeamDeathmatch, &player));
    player.alive = false;
    player.isBot = true;
    CHECK(!canUseManualRespawn(RoomState::InGame, GameModeType::TeamDeathmatch, &player));

    CHECK_EQ(MatchRules{}.respawnDelaySec, 3);
    CHECK_EQ(respawnCooldownSeconds(player.respawnAtTick, 100), 3);
    CHECK_EQ(respawnCooldownSeconds(player.respawnAtTick, 119), 3);
    CHECK_EQ(respawnCooldownSeconds(player.respawnAtTick, 120), 2);
    CHECK_EQ(respawnCooldownSeconds(player.respawnAtTick, 140), 1);
    CHECK_EQ(respawnCooldownSeconds(player.respawnAtTick, 159), 1);
    CHECK_EQ(respawnCooldownSeconds(player.respawnAtTick, 160), 0);
    CHECK_EQ(respawnCooldownSeconds(player.respawnAtTick, 161), 0);
}

void testOemTemplateGunIdentity() {
    using WhitelistAuditor::matchesTemplateGunIdentity;
    CHECK(matchesTemplateGunIdentity("tacz:m4a1", "tacz:m4a1", "tacz:m4a1"));
    CHECK(!matchesTemplateGunIdentity("tacz:m4a1", "tacz:ak47", "tacz:ak47"));
    CHECK(!matchesTemplateGunIdentity("tacz:m4a1", "tacz:m4a1", "tacz:ak47"));
    CHECK(!matchesTemplateGunIdentity("tacz:m4a1", "tacz:ak47", "tacz:m4a1"));
    CHECK(!matchesTemplateGunIdentity({}, {}, {}));
}

void testTaCZPackGunType() {
    TaczPackCatalog::Gun gun;
    CHECK(gun.gunType.empty());
    CHECK(!gun.isPistol);
    gun.setIndexedType(" \tRIFLE\r\n");
    CHECK_EQ(gun.gunType, "rifle");
    CHECK(!gun.isPistol);
    gun.setIndexedType(" PiStOl ");
    CHECK_EQ(gun.gunType, "pistol");
    CHECK(gun.isPistol);
    gun.setIndexedType("RPG");
    CHECK_EQ(gun.gunType, "rpg");
    CHECK(!gun.isPistol);
    gun.setIndexedType(" \t\r\n\v\f");
    CHECK(gun.gunType.empty());
}

void testFactoryOemDisplayNameDeduplicatesPrefix() {
    using TaczPackCatalog::factoryOemDisplayName;
    auto const zh = [](std::string const& name) { return "原厂" + name; };
    auto const en = [](std::string const& name) { return "Factory " + name; };
    CHECK_EQ(factoryOemDisplayName("战术枪托", zh), "原厂战术枪托");
    CHECK_EQ(factoryOemDisplayName("原厂战术枪托", zh), "原厂战术枪托");
    CHECK_EQ(factoryOemDisplayName("战术枪托（原厂）", zh), "战术枪托（原厂）");
    CHECK_EQ(factoryOemDisplayName("Tactical Stock", en), "Factory Tactical Stock");
    CHECK_EQ(factoryOemDisplayName("fAcToRy Tactical Stock", en), "fAcToRy Tactical Stock");
}

void testArmoryAccessRequiresListingOrOwnership() {
    using namespace armory_access;
    using economy::ShopCategory;
    ArmoryItem scope;
    scope.id = "optics_acog";
    scope.category = ArmoryCategory::Attachment;
    scope.attachmentSlot = AttachmentSlot::Scope;
    scope.taczEntityId = "tacz:scope_acog_ta31";
    economy::ShopCatalog shop;
    std::unordered_set<std::string> owned;
    auto const resolveEntityId = [](std::string_view id) -> std::string_view {
        return id == "scope_acog" ? "tacz:scope_acog_ta31" : std::string_view{};
    };
    auto const noLegacyUnlock = [](std::string_view) { return false; };
    auto const access = [&] { return unlocked(scope, shop, owned, resolveEntityId, noLegacyUnlock); };
    auto const listed = [&] { return resolveProduct(shop, scope, resolveEntityId) != nullptr; };
    CHECK(!access());
    CHECK(!listed());

    auto& product = shop.items.emplace_back();
    product.skuId = "shop_scope_acog";
    product.category = ShopCategory::Attachment;
    product.itemId = "scope_acog";
    product.price = 25;
    product.enabled = false;
    CHECK(!access()); // Unowned, delisted.
    CHECK(!listed());
    owned.insert("scope_acog");
    CHECK(access()); // Historical itemId is neither this armory ID nor this canonical TaCZ ID.
    CHECK(!listed());
    shop.items.front().category = ShopCategory::Tactical;
    CHECK(!access());
    shop.items.front().category = ShopCategory::Attachment;
    shop.items.front().permanent = false;
    CHECK(!access());
    shop.items.front().permanent = true;
    owned.clear();

    product.enabled = true;
    CHECK(listed());
    CHECK(!access()); // On sale, visible but unowned and locked.
    product.price = 0;
    CHECK(access());
    product.enabled = false;
    CHECK(!access()); // Being able to use a free listing did not make it a permanent purchase.
    product.enabled = true;
    product.prerequisiteItemId = "starter";
    CHECK(listed());
    CHECK(!access());
    owned.insert("starter");
    CHECK(!access()); // The prerequisite alone is not a purchase of this item.
    shop.items.clear();
    owned.insert(scope.id);
    CHECK(access());
    owned.erase(scope.id);
    owned.insert(scope.taczEntityId);
    CHECK(access());
    scope.enabled = false;
    CHECK(!access());

    ArmoryItem gun;
    gun.id = "legacy-rifle";
    gun.taczEntityId = "tacz:rifle";
    auto const legacyUnlock = [](std::string_view id) { return id == "legacy-rifle"; };
    CHECK(!unlocked(gun, shop, owned, resolveEntityId, legacyUnlock)); // No implicit zero-kill entitlement.
    gun.requiredKills = 15;
    CHECK(!unlocked(gun, shop, owned, resolveEntityId, noLegacyUnlock));
    CHECK(unlocked(gun, shop, owned, resolveEntityId, legacyUnlock));
}

void testEmptyTeamForfeitJsonDefaultAndOverride() {
    using nlohmann::json;
    CHECK_EQ(MatchRules{}.emptyTeamForfeitSec, 0);
    CHECK_EQ(json::object().get<MatchRules>().emptyTeamForfeitSec, 0);
    auto const configured = json{{"emptyTeamForfeitSec", 15}}.get<MatchRules>();
    CHECK_EQ(configured.emptyTeamForfeitSec, 15);
    CHECK_EQ(json(configured).get<MatchRules>().emptyTeamForfeitSec, 15);
}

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

// ============================================================================
// 8. Arena template codec, slot pool, and dirty block tracking (P2)
// ============================================================================

sgpk::StructureInput makeSgpkFixture(int x, int y, int z) {
    sgpk::StructureInput input{};
    input.name = "arena-fixture";
    // Nonzero and unaligned on every axis; plan coordinates must still be template-relative.
    input.min[0] = -23;
    input.min[1] = 71;
    input.min[2] = 101;
    input.size[0] = x;
    input.size[1] = y;
    input.size[2] = z;
    input.palette = {{"minecraft:air", {}}, {"minecraft:stone", {}}, {"minecraft:chest", {}},
                     {"minecraft:water", {{"liquid_depth", "0", 3}}}, {"air", {}},
                     {"minecraft:blue_shulker_box", {}}, {"custom:chest", {}}};
    input.grid.assign(static_cast<std::size_t>(input.volume()), -1);
    return input;
}

void testSgpkZyxNonCubicAndMacroTilePlan() {
    TempDirGuard temp("sgpk-plan");
    auto const path = temp.path() / "arena.sgpk";
    auto input = makeSgpkFixture(5, 7, 9);
    CHECK_EQ(zyxIndex(0, 0, 1, 7, 9), std::size_t{1});
    CHECK_EQ(zyxIndex(0, 1, 0, 7, 9), std::size_t{9});
    CHECK_EQ(zyxIndex(1, 0, 0, 7, 9), std::size_t{63});
    CHECK_EQ(zyxIndex(2, 3, 4, 7, 9), std::size_t{157});
    CHECK_EQ(zyxIndex(4, 6, 8, 7, 9), std::size_t{314});
    // Seed literal indices, independent of the helper under test.
    input.grid[157] = 2;
    input.grid[314] = 1;
    input.grid[4] = 0;
    input.grid[5] = 4;
    input.liquids = {{52, 3}}; // (0,5,7)
    std::vector<std::uint8_t> const nbt{0x0A, 0x00, 0x01, 0xFF, 0x00};
    input.blockEntities = {{157, nbt}};
    std::string err;
    CHECK_MSG(saveTemplateSgpk(path, input, &err), err);
    auto const small = loadAndCompileBuildPlan(path, &err);
    CHECK_MSG(small != nullptr, err);
    CHECK_EQ(small->sizeX, 5);
    CHECK_EQ(small->sizeY, 7);
    CHECK_EQ(small->sizeZ, 9);
    CHECK_EQ(small->totalNonAirBlocks, std::size_t{2});
    CHECK_EQ(small->macroTiles.size(), std::size_t{1});
    auto const& tile = small->macroTiles.front();
    CHECK_EQ(tile.blocks.size(), std::size_t{2});
    CHECK_EQ(small->palette.at(tile.blocks[0].paletteId).name, "minecraft:chest");
    CHECK_EQ(tile.blocks[1].dx, 4);
    CHECK_EQ(tile.blocks[1].dy, 6);
    CHECK_EQ(tile.blocks[1].dz, 8);
    CHECK((small->containerRelPositions == std::vector<TemplateBlockPos>{{2, 3, 4}}));
    CHECK_EQ(tile.liquids.size(), std::size_t{1});
    CHECK_EQ(tile.liquids[0].dx, 0);
    CHECK_EQ(tile.liquids[0].dy, 5);
    CHECK_EQ(tile.liquids[0].dz, 7);
    CHECK_EQ(small->palette.at(tile.liquids[0].paletteId).name, "minecraft:water");
    CHECK_EQ(small->palette.at(tile.liquids[0].paletteId).states.at(0).value, "0");
    CHECK_EQ(tile.blockEntities.size(), std::size_t{1});
    CHECK_EQ(tile.blockEntities[0].dx, 2);
    CHECK_EQ(tile.blockEntities[0].dy, 3);
    CHECK_EQ(tile.blockEntities[0].dz, 4);
    CHECK_EQ(tile.blockEntities[0].nbt, nbt);

    input = makeSgpkFixture(65, 66, 67);
    auto const cell = [](int x, int y, int z) { return zyxIndex(x, y, z, 66, 67); };
    input.grid[cell(63, 63, 63)] = 2;  // (tx,tz,ty)=(0,0,0)
    input.grid[cell(63, 64, 63)] = 6;  // (0,0,1), custom:chest is not vanilla
    input.grid[cell(63, 63, 64)] = 5;  // (0,1,0)
    input.grid[cell(64, 64, 64)] = 4;  // (1,1,1), explicit air alone must not emit a tile
    input.liquids = {{static_cast<std::uint32_t>(cell(64, 0, 0)), 3}}; // (1,0,0), liquid only
    input.blockEntities = {{cell(0, 65, 66), nbt}}; // (0,1,1), NBT only
    CHECK_MSG(saveTemplateSgpk(path, input, &err), err);
    auto const large = loadAndCompileBuildPlan(path, &err);
    CHECK_MSG(large != nullptr, err);
    CHECK_EQ(large->totalNonAirBlocks, std::size_t{3});
    std::array const expectedTiles{MacroTileCoord{0, 0, 0}, MacroTileCoord{0, 0, 1}, MacroTileCoord{0, 1, 0},
                                   MacroTileCoord{0, 1, 1}, MacroTileCoord{1, 0, 0}};
    CHECK_EQ(large->macroTiles.size(), expectedTiles.size());
    for (std::size_t i = 0; i < expectedTiles.size(); ++i) {
        CHECK_EQ(large->macroTiles[i].coord, expectedTiles[i]);
    }
    CHECK((large->containerRelPositions == std::vector<TemplateBlockPos>{{63, 63, 63}, {63, 63, 64}}));
    CHECK_EQ(large->macroTiles[1].blocks.at(0).dy, 64);
    CHECK_EQ(large->macroTiles[2].blocks.at(0).dz, 64);
    CHECK(large->macroTiles[3].blocks.empty());
    CHECK_EQ(large->macroTiles[3].blockEntities.size(), std::size_t{1});
    CHECK_EQ(large->macroTiles[3].blockEntities[0].dy, 65);
    CHECK_EQ(large->macroTiles[3].blockEntities[0].dz, 66);
    CHECK_EQ(large->macroTiles[3].blockEntities[0].nbt, nbt);
    CHECK(large->macroTiles[4].blocks.empty());
    CHECK_EQ(large->macroTiles[4].liquids.size(), std::size_t{1});
    CHECK_EQ(large->macroTiles[4].liquids[0].dx, 64);
}

void testSgpkCorruptionAndMultipleStructuresRejected() {
    TempDirGuard temp("sgpk-reject");
    auto const path = temp.path() / "arena.sgpk";
    auto input = makeSgpkFixture(5, 7, 9);
    input.grid[157] = 1;
    std::string err;
    CHECK_MSG(saveTemplateSgpk(path, input, &err), err);
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 1);
    CHECK(!loadAndCompileBuildPlan(path, &err));
    CHECK(!err.empty());

    CHECK_MSG(saveTemplateSgpk(path, input, &err), err);
    {
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        CHECK(file.put('X').flush().good());
    }
    CHECK(!loadAndCompileBuildPlan(path, &err));
    CHECK(!err.empty());

    auto second = input;
    second.name = "another-arena";
    std::array const structures{input, second};
    auto const writeError = sgpk::writeSgpk(path, structures);
    CHECK_MSG(writeError.ok(), writeError.message);
    CHECK(!loadAndCompileBuildPlan(path, &err));
    CHECK(err.contains("exactly one structure"));
}

void testSgpkPlanCacheEvictionAndInvalidation() {
    TempDirGuard temp("sgpk-cache");
    auto const onePath = temp.path() / "one.sgpk";
    auto const twoPath = temp.path() / "two.sgpk";
    auto input = makeSgpkFixture(5, 7, 9);
    input.grid[157] = 1;
    std::string err;
    CHECK_MSG(saveTemplateSgpk(onePath, input, &err), err);
    CHECK_MSG(saveTemplateSgpk(twoPath, input, &err), err);

    TemplatePlanCache cache{1};
    auto const one = cache.getOrLoad("one", onePath, &err);
    CHECK_MSG(one != nullptr, err);
    CHECK_EQ(cache.getOrLoad("one", onePath), one);
    CHECK(cache.getOrLoad("two", twoPath));
    CHECK_EQ(cache.size(), std::size_t{1});
    auto const reloaded = cache.getOrLoad("one", onePath, &err);
    CHECK_MSG(reloaded != nullptr, err);
    CHECK_NE(reloaded, one);
    std::filesystem::resize_file(onePath, sgpk::kHeaderSize - 1);
    CHECK(!cache.getOrLoad("one", onePath, &err));
    CHECK(!err.empty());
    CHECK_EQ(cache.size(), std::size_t{0});
    CHECK_EQ(one->totalNonAirBlocks, std::size_t{1});
}

void testSlotPoolClearanceLobbyExclusionTtlAndLedger() {
    TempDirGuard temp("slot-layout");
    auto const path = temp.path() / "ledger.json";
    ArenaPoolConfig config{};
    config.maxSlots = 4;
    config.slotSpacing = 1; // floors cannot be bypassed by a smaller configuration
    config.lobbyMinDistance = 1;
    config.originOffsetX = 3100;
    config.originOffsetZ = 0;
    ArenaBounds lobby{};
    lobby.enabled = true;
    lobby.minX = -100;
    lobby.maxX = 100;
    lobby.minZ = -100;
    lobby.maxZ = 100;
    auto tooNear = config;
    tooNear.originOffsetX = 3099; // 2999 from the protected edge, though >3000 from spawn
    SlotPool rejected{tooNear, temp.path() / "rejected.json", {}, lobby};
    std::string err;
    CHECK(!rejected.initialize(&err));
    CHECK(!err.empty());
    CHECK(!std::filesystem::exists(temp.path() / "rejected.json"));

    SlotPool pool{config, path, {}, lobby};
    auto const initial = pool.initialize(&err);
    CHECK_MSG(initial && initial->empty(), err);
    CHECK_EQ(pool.config().slotSpacing, 600);
    CHECK_EQ(pool.config().lobbyMinDistance, 3000);
    CHECK_EQ(pool.config().cachedReuseTtl, std::chrono::seconds{240});
    auto const layout = pool.snapshot();
    CHECK_EQ(layout.size(), std::size_t{4});
    for (std::size_t i = 0; i < layout.size(); ++i) {
        auto const& slot = layout[i];
        auto const span = config.maxTemplateSpan;
        CHECK(slot.originX - lobby.maxX >= 3000.0f); // entire grid lies east of the lobby
        for (std::size_t j = 0; j < i; ++j) {
            int const xGap = std::max(0, std::abs(slot.originX - layout[j].originX) - span);
            int const zGap = std::max(0, std::abs(slot.originZ - layout[j].originZ) - span);
            CHECK(std::hypot(xGap, zGap) >= 600.0);
        }
    }
    CHECK_EQ(layout[1].originX - layout[0].originX - config.maxTemplateSpan, 600);

    auto a = pool.allocate("map-a", "room-a", 512, 8, 512, 100, &err);
    CHECK_MSG(a.has_value(), err);
    CHECK_EQ(a->slot.state, SlotState::Building);
    CHECK(!a->reused);
    CHECK(pool.activate(a->slot.slotId, "room-a"));
    CHECK(pool.finishRoom(a->slot.slotId, "room-a", 200, true));
    CHECK(!RoomCodeAllocator::server().findRoom(a->roomCode));
    auto const cached = SlotLedger{path}.loadNonEmpty(&err);
    CHECK_MSG(cached && cached->size() == 1, err);
    CHECK_EQ(cached->front().state, SlotState::IdleCached);
    CHECK_EQ(cached->front().idleSinceMs, std::int64_t{200});
    CHECK(pool.expiredCached(240'199).empty());
    auto b = pool.allocate("map-b", "room-b", 512, 8, 512, 240'199, &err);
    CHECK_MSG(b.has_value(), err);
    CHECK(!b->reused);
    CHECK_NE(b->slot.slotId, a->slot.slotId);
    auto reused = pool.allocate("map-a", "room-a", 512, 8, 512, 240'199, &err);
    CHECK_MSG(reused.has_value(), err);
    CHECK(reused->reused);
    CHECK_EQ(reused->slot.slotId, a->slot.slotId);
    CHECK_EQ(reused->slot.state, SlotState::Active);
    auto const& codes = RoomCodeAllocator::server();
    CHECK(reused->roomCode >= 100000 && reused->roomCode <= 999999);
    CHECK(b->roomCode >= 100000 && b->roomCode <= 999999);
    CHECK_NE(reused->roomCode, b->roomCode);
    CHECK_EQ(codes.findRoom(reused->roomCode), std::optional<std::string>{"room-a"});
    CHECK_EQ(codes.codeFor("room-b"), std::optional<int>{b->roomCode});
    CHECK(!pool.allocate("map-a", "room-a", 512, 8, 512, 240'199));
    CHECK(pool.finishRoom(reused->slot.slotId, "room-a", 240'200, true));
    CHECK(!codes.findRoom(reused->roomCode));
    CHECK(!codes.codeFor("room-a"));
    CHECK(pool.expiredCached(480'199).empty());
    auto const expired = pool.expiredCached(480'200);
    CHECK_EQ(expired.size(), std::size_t{1});
    CHECK_EQ(expired.front().slotId, a->slot.slotId);
    CHECK_EQ(expired.front().idleSinceMs, std::int64_t{240'200});
    auto cold = pool.allocate("map-a", "room-after-expiry", 512, 8, 512, 480'200, &err);
    CHECK_MSG(cold.has_value(), err);
    CHECK(!cold->reused);
    CHECK_EQ(cold->slot.state, SlotState::Building);
    CHECK_NE(cold->slot.slotId, a->slot.slotId);
    CHECK(pool.beginCleaning(a->slot.slotId));
    CHECK(pool.completeCleaning(a->slot.slotId));
    auto const cleaned = pool.snapshot();
    CHECK_EQ(cleaned.at(static_cast<std::size_t>(a->slot.slotId)).state, SlotState::Empty);
}

void testSlotPoolRetiresOnlyMatchingIdleCaches() {
    TempDirGuard temp("slot-retire-template");
    auto const path = temp.path() / "ledger.json";
    ArenaPoolConfig config{};
    config.maxSlots = 5;
    SlotPool pool{config, path};
    std::string err;
    CHECK_MSG(pool.initialize(&err).has_value(), err);
    auto const empty = pool.snapshot();
    auto const allocate = [&](std::string_view templateId, std::string_view roomId) {
        auto const allocation = pool.allocate(templateId, roomId, 8, 8, 8, 100, &err, false);
        CHECK_MSG(allocation.has_value(), err);
        return allocation->slot.slotId;
    };
    auto const cache = [&](std::string_view templateId, std::string_view roomId) {
        auto const id = allocate(templateId, roomId);
        CHECK_MSG(pool.activate(id, roomId, &err), err);
        CHECK_MSG(pool.finishRoom(id, roomId, 200, true, &err), err);
        return id;
    };
    auto const retiredA = cache("target", "old-target-a");
    auto const retiredB = cache("target", "old-target-b");
    auto const other = cache("other", "old-other");
    auto const active = allocate("target", "live-target");
    CHECK_MSG(pool.activate(active, "live-target", &err), err);
    auto const building = allocate("target", "building-target");
    ArenaSlot const edit{.slotId = SlotPool::kEditSlotId, .originX = 1000, .originY = 64,
        .state = SlotState::Building, .templateId = "target", .roomId = "edit-target", .sizeX = 8, .sizeY = 8, .sizeZ = 8};
    CHECK_MSG(pool.reserveEdit(edit, &err), err);

    auto const before = pool.snapshot();
    auto const find = [](std::vector<ArenaSlot> const& slots, int id) -> ArenaSlot const& {
        auto const it = std::ranges::find(slots, id, &ArenaSlot::slotId);
        CHECK(it != slots.end());
        return *it;
    };
    // Force the atomic ledger write to fail without touching the existing ledger payload.
    auto const obstructedWrite = temp.path() / "ledger.json.tmp";
    CHECK(std::filesystem::create_directory(obstructedWrite));
    CHECK(!pool.beginCleaningCachedForTemplate("target", &err));
    CHECK(!err.empty());
    CHECK_EQ(pool.snapshot(), before);
    auto const persistedBefore = SlotLedger{path}.loadNonEmpty(&err);
    CHECK_MSG(persistedBefore.has_value(), err);
    CHECK_EQ(*persistedBefore, before);
    CHECK(std::filesystem::remove(obstructedWrite));

    auto const retired = pool.beginCleaningCachedForTemplate("TARGET", &err);
    CHECK_MSG(retired && retired->size() == 2, err);
    auto const after = pool.snapshot();
    auto const persisted = SlotLedger{path}.loadNonEmpty(&err);
    CHECK_MSG(persisted.has_value(), err);
    CHECK_EQ(*persisted, after);
    for (int id : {retiredA, retiredB}) {
        CHECK_EQ(find(*retired, id).state, SlotState::Cleaning);
        CHECK_EQ(find(*retired, id).idleSinceMs, std::int64_t{0});
        CHECK_EQ(find(after, id), find(*retired, id));
        CHECK_MSG(pool.completeCleaning(id, &err), err);
    }
    CHECK_EQ(find(after, other).state, SlotState::IdleCached);
    CHECK_EQ(find(after, active).state, SlotState::Active);
    CHECK_EQ(find(after, building).state, SlotState::Building);
    CHECK_EQ(find(after, SlotPool::kEditSlotId), edit);
    for (int id : {other, active, building}) CHECK_EQ(find(after, id), find(before, id));
    auto const cleaned = pool.snapshot();
    for (int id : {retiredA, retiredB}) CHECK_EQ(find(cleaned, id), find(empty, id));
    auto const noCaches = pool.beginCleaningCachedForTemplate("target", &err);
    CHECK_MSG(noCaches && noCaches->empty(), err);
}

void testSlotLedgerRestartLocksAllRecoverySlots() {
    TempDirGuard temp("slot-restart");
    auto const path = temp.path() / "ledger.json";
    ArenaPoolConfig cfg{};
    cfg.maxSlots = 3;
    ArenaSlot active;
    ArenaSlot cached;
    std::string err;
    {
        SlotPool first{cfg, path};
        CHECK_MSG(first.initialize(&err).has_value(), err);
        auto const a = first.allocate("map", "restart-active", 45, 11, 50, 100);
        auto const b = first.allocate("map", "restart-cached", 45, 11, 50, 100);
        CHECK(a && b);
        CHECK(first.activate(a->slot.slotId, "restart-active"));
        CHECK(first.activate(b->slot.slotId, "restart-cached"));
        CHECK(first.finishRoom(b->slot.slotId, "restart-cached", 200, true));
        auto const slots = first.snapshot();
        active = slots[0];
        cached = slots[1];
        CHECK_EQ(active.state, SlotState::Active);
        CHECK_EQ(cached.state, SlotState::IdleCached);
        auto const persisted = SlotLedger{path}.loadNonEmpty(&err);
        CHECK_MSG(persisted.has_value(), err);
        CHECK((*persisted == std::vector<ArenaSlot>{active, cached}));
    }
    CHECK(!RoomCodeAllocator::server().codeFor("restart-active"));
    cfg.originOffsetX += 2000;
    SlotPool restarted{cfg, path};
    auto const recovery = restarted.initialize(&err);
    CHECK_MSG(recovery.has_value(), err);
    CHECK_EQ(recovery->size(), std::size_t{2});
    for (auto prior : {active, cached}) {
        prior.state = SlotState::DirtyRecovery;
        prior.dirty = true;
        prior.roomId.clear();
        prior.idleSinceMs = 0;
        CHECK_EQ(recovery->at(static_cast<std::size_t>(prior.slotId)), prior);
    }
    CHECK(!restarted.allocate("map", "locked", 45, 11, 50, 300));
    CHECK(!restarted.completeCleaning(active.slotId));
    CHECK(restarted.beginCleaning(active.slotId));
    CHECK(restarted.completeCleaning(active.slotId));
    CHECK(!restarted.allocate("map", "still-locked", 45, 11, 50, 301));
    CHECK(restarted.beginCleaning(cached.slotId));
    CHECK(restarted.completeCleaning(cached.slotId));
    auto const cleanLedger = SlotLedger{path}.loadNonEmpty(&err);
    CHECK_MSG(cleanLedger && cleanLedger->empty(), err);
    auto const fresh = restarted.allocate("map", "unlocked", 45, 11, 50, 302, &err);
    CHECK_MSG(fresh.has_value(), err);
    CHECK_EQ(fresh->slot.originX, active.originX + 2000);
    CHECK_EQ(fresh->slot.state, SlotState::Building);

    auto const editLedger = temp.path() / "edit-ledger.json";
    ArenaSlot const editSlot{.slotId = SlotPool::kEditSlotId, .originX = 1000, .originY = 64,
        .state = SlotState::Building, .templateId = "map", .roomId = "edit-lease", .sizeX = 4, .sizeY = 4, .sizeZ = 4};
    {
        SlotPool preflight{cfg, editLedger};
        CHECK_MSG(preflight.initialize(&err).has_value(), err);
        CHECK_MSG(preflight.reserveEdit(editSlot, &err), err);
        CHECK(!preflight.reserveEdit(editSlot));
    }
    {
        SlotPool preflightRestart{cfg, editLedger};
        auto const none = preflightRestart.initialize(&err);
        CHECK_MSG(none && none->empty(), err); // Crash before the first world write must not erase pre-existing terrain.
        CHECK_MSG(preflightRestart.reserveEdit(editSlot, &err), err);
        CHECK_MSG(preflightRestart.markEditWritable(editSlot.slotId, &err), err);
        CHECK(!preflightRestart.forgetUnwrittenEdit(editSlot.slotId));
    }
    {
        SlotPool writeRestart{cfg, editLedger};
        auto const recoverEdit = writeRestart.initialize(&err);
        CHECK_MSG(recoverEdit && recoverEdit->size() == 1, err);
        CHECK_EQ(recoverEdit->front().slotId, SlotPool::kEditSlotId);
        CHECK_EQ(recoverEdit->front().state, SlotState::DirtyRecovery);
        CHECK(!writeRestart.allocate("map", "blocked-by-edit-recovery", 8, 8, 8, 400));
        CHECK(writeRestart.beginCleaning(SlotPool::kEditSlotId));
        CHECK(writeRestart.completeCleaning(SlotPool::kEditSlotId));
        CHECK(writeRestart.allocate("map", "edit-cleared", 8, 8, 8, 401).has_value());
    }
}

void testDirtyBlockTrackerDedupRestoreAndThreshold() {
    using Result = DirtyBlockRecordResult;
    using Entity = BlockEntitySnapshotState;
    Block const original{}, replacement{}, water{};
    DirtyBlockTracker tracker{3};
    DirtyBlockSnapshot const high{{1, -2, 70, 5}, {0, 1, 2}, &original, &water, Entity::Present, {0x0A, 0x00}};
    DirtyBlockSnapshot const low{{0, 3, 70, 1}, {1, 2, 0}, &original, nullptr, Entity::Absent, {}};
    DirtyBlockSnapshot const next{{0, 3, 70, 2}, {1, 2, 1}, &original, std::nullopt, Entity::Uncaptured, {}};
    auto changed = high;
    changed.originalBlock = &replacement;
    changed.originalLiquid = nullptr;
    changed.blockEntityNbt = {0x01};
    CHECK_EQ(tracker.record("one", high), Result::Recorded);
    CHECK_EQ(tracker.record("one", next), Result::Recorded);
    CHECK_EQ(tracker.record("one", low), Result::Recorded);
    CHECK_EQ(tracker.record("one", changed), Result::AlreadyRecorded); // duplicates do not consume the limit
    CHECK_EQ(tracker.record("two", changed), Result::Recorded);

    auto plan = tracker.restorePlan("one");
    CHECK(!plan.fullRebuildRequired);
    CHECK_EQ(plan.blocks.size(), std::size_t{3});
    CHECK_EQ(plan.blocks[0].worldPos, low.worldPos);
    CHECK_EQ(plan.blocks[1].worldPos, next.worldPos);
    CHECK_EQ(plan.blocks[2].worldPos, high.worldPos);
    CHECK_EQ(plan.blocks[2].templatePos, high.templatePos);
    CHECK_EQ(plan.blocks[2].originalBlock, &original);
    CHECK_EQ(plan.blocks[2].originalLiquid, std::optional<Block const*>{&water});
    CHECK_EQ(plan.blocks[2].blockEntityState, Entity::Present);
    CHECK_EQ(plan.blocks[2].blockEntityNbt, high.blockEntityNbt);
    CHECK_EQ(plan.blocks[0].originalLiquid, std::optional<Block const*>{nullptr});
    CHECK(!plan.blocks[1].originalLiquid.has_value());
    CHECK_EQ(tracker.restorePlan("one").blocks.size(), std::size_t{3}); // read is non-destructive

    changed.worldPos.dimension = 0; // same XYZ, different dimension still counts as a distinct coordinate
    CHECK_EQ(tracker.record("one", changed), Result::FullRebuildRequired);
    plan = tracker.restorePlan("one");
    CHECK(plan.fullRebuildRequired);
    CHECK(plan.blocks.empty());
    CHECK_EQ(tracker.record("one", high), Result::FullRebuildRequired);
    auto const other = tracker.restorePlan("two");
    CHECK(!other.fullRebuildRequired);
    CHECK_EQ(other.blocks.size(), std::size_t{1});
    CHECK_EQ(other.blocks[0].originalBlock, &replacement);
    tracker.clearRoom("one");
    CHECK(!tracker.restorePlan("one").fullRebuildRequired);
    CHECK_EQ(tracker.record("one", high), Result::Recorded);
    CHECK_EQ(tracker.restorePlan("two").blocks.size(), std::size_t{1});
}

// ============================================================================
// 9. Bilingual resources and functional items (P3)
// ============================================================================

void testI18nBilingualLoadFormatAndFallback() {
    std::filesystem::path const langDir{"resources/lang"};
    CHECK(std::filesystem::is_regular_file(langDir / "zh_CN.json"));
    CHECK(std::filesystem::is_regular_file(langDir / "en_US.json"));
    CHECK(i18n::init(langDir, "zh_CN"));
    CHECK_EQ(i18n::tr("ui.leave_confirm.title"), "确认撤离？");
    CHECK_EQ(i18n::tr("ui.leave_confirm.title", "zh_CN"), "确认撤离？");
    CHECK_EQ(i18n::tr("ui.leave_confirm.title", "en_US"), "Confirm Extraction?");
    CHECK_EQ(i18n::tr("ui.leave_confirm.title", "EN-gb"), "Confirm Extraction?");
    CHECK_EQ(i18n::trf("room.build.progress", "靶场", 42), "正在生成地图 靶场（42%）。");
    CHECK_EQ(i18n::trfLocale("room.build.progress", "en_US", "Range", 42), "Building map Range (42%).");
    CHECK_EQ(i18n::trfLocale("room.build.progress", "en_US", "Range"), "Building map {0} ({1}%).");
    CHECK_EQ(i18n::tr("unit.missing.key", "en_US"), "unit.missing.key");
    CHECK_EQ(i18n::trfLocale("unit.missing.{0}", "en_US", 42), "unit.missing.{0}");
    i18n::setDefaultLocale("en_US");
    CHECK_EQ(i18n::tr("ui.leave_confirm.title", "fr_FR"), "Confirm Extraction?");
    i18n::setDefaultLocale("zh_CN");
}

void testI18nMissingTranslationFallsBackToDefaultCatalog() {
    TempDirGuard temp("i18n-fallback");
    auto const zh = temp.path() / "zh_CN.json";
    auto const en = temp.path() / "en_US.json";
    CHECK(JsonStorage::writeJsonAtomic(zh, {{"greeting", "你好 {0}"}, {"bad_format", "Broken {"}}));
    CHECK(JsonStorage::writeJsonAtomic(en, {{"english_only", "English only"}}));
    CHECK(i18n::init(temp.path(), "zh_CN"));
    CHECK_EQ(i18n::trfLocale("greeting", "en_US", "队员"), "你好 队员");
    CHECK_EQ(i18n::trfLocale("bad_format", "en_US", 42), "Broken {");
    auto const owned = i18n::tr("greeting", "zh_CN");
    CHECK(JsonStorage::writeJsonAtomic(zh, {{"greeting", "欢迎 {0}"}}));
    CHECK(i18n::init(temp.path(), "zh_CN"));
    CHECK_EQ(i18n::trfLocale("greeting", "en_US", "队员"), "欢迎 队员");
    CHECK_EQ(owned, "你好 {0}");
    CHECK(i18n::init("resources/lang", "zh_CN"));
}

void testRespawnWaitingHotbarLayout() {
    using Kind = FunctionalItemKind;
    std::array<std::optional<Kind>, 9> hostSlots{}, memberSlots{};
    for (auto id = 0; id <= static_cast<int>(Kind::SetupSave); ++id) {
        auto const& spec = specOf(static_cast<Kind>(id));
        if (!spec.respawnWaitingSlot) continue;
        auto const slot = *spec.respawnWaitingSlot;
        CHECK(slot >= 0 && static_cast<std::size_t>(slot) < hostSlots.size());
        auto const index = static_cast<std::size_t>(slot);
        CHECK(!hostSlots[index].has_value());
        CHECK(!spec.opOnly);
        hostSlots[index] = spec.kind;
        if (!spec.hostOnly) memberSlots[index] = spec.kind;
    }
    auto const none = std::nullopt;
    CHECK_EQ(hostSlots, (std::array<std::optional<Kind>, 9>{
        none, none, none, none, none, Kind::LoadoutSelector, none, Kind::HostConsole, Kind::LeaveRoom}));
    CHECK_EQ(memberSlots, (std::array<std::optional<Kind>, 9>{
        none, none, none, none, none, Kind::LoadoutSelector, none, none, Kind::LeaveRoom}));
    CHECK(!specOf(Kind::TeamSelector).respawnWaitingSlot);
    CHECK(!specOf(Kind::ReadyToggle).respawnWaitingSlot);
}

void testFunctionalItemsMetadataAndLeaveConfirm() {
    using Kind = FunctionalItemKind;
    using Action = LeaveConfirmAction;
    using Phase = LeaveConfirmPhase;
    struct Expected {
        Kind kind;
        std::string_view shortId;
        std::array<int, 4> slots; // lobby, waiting, in game, setup; -1 means absent
        bool opOnly;
        bool hostOnly;
        bool confirm;
    };
    constexpr Expected expected[] = {
        {Kind::LobbyHub,         "lobby_hub",        { 5, -1, -1, -1}, false, false, false},
        {Kind::GunsmithKit,      "gunsmith_kit",     { 6, -1, -1, -1}, false, false, false},
        {Kind::ArmoryShop,       "armory_shop",      { 7, -1, -1, -1}, false, false, false},
        {Kind::AdminPanel,       "admin_panel",      { 8, -1, -1, -1}, true,  false, false},
        {Kind::TeamSelector,     "team_selector",    {-1,  4, -1, -1}, false, false, false},
        {Kind::LoadoutSelector,  "loadout_selector", {-1,  5, -1, -1}, false, false, false},
        {Kind::ReadyToggle,      "ready_toggle",     {-1,  6, -1, -1}, false, false, false},
        {Kind::HostConsole,      "host_console",     {-1,  7,  7, -1}, false, true,  false},
        {Kind::LeaveRoom,        "leave_room",       {-1,  8,  8, -1}, false, false, true },
        {Kind::WandBounds,       "wand_bounds",      {-1, -1, -1,  0}, true,  false, false},
        {Kind::MarkerGather,     "marker_gather",    {-1, -1, -1,  1}, true,  false, false},
        {Kind::MarkerRed,        "marker_red",       {-1, -1, -1,  2}, true,  false, false},
        {Kind::MarkerBlue,       "marker_blue",      {-1, -1, -1,  3}, true,  false, false},
        {Kind::MarkerObjective,  "marker_objective", {-1, -1, -1,  4}, true,  false, false},
        {Kind::SetupUndo,        "setup_undo",       {-1, -1, -1,  7}, true,  false, false},
        {Kind::SetupSave,        "setup_save",       {-1, -1, -1,  8}, true,  false, false},
    };
    CHECK(i18n::init("resources/lang", "zh_CN"));
    auto const manifest = JsonStorage::readJsonFile("resources/items/manifest.json");
    CHECK(manifest.has_value());
    auto const& manifestItems = manifest->at("items");
    CHECK_EQ(manifestItems.size(), std::size(expected));
    for (auto const& row : expected) {
        auto const& spec = specOf(row.kind);
        auto const shortId = std::string(row.shortId);
        CHECK_EQ(spec.kind, row.kind);
        CHECK_EQ(spec.itemId, "bedrockops:" + shortId);
        CHECK_EQ(spec.hintKey, "ui.item_hint." + shortId);
        CHECK(isFunctionalItemId(spec.itemId));
        CHECK(!isFunctionalItemId(row.shortId));
        CHECK(!spec.labelZh.empty() && !spec.labelEn.empty());
        CHECK_NE(spec.labelZh, spec.labelEn);
        CHECK_NE(i18n::tr(spec.hintKey, "zh_CN"), spec.hintKey);
        CHECK_NE(i18n::tr(spec.hintKey, "en_US"), spec.hintKey);
        auto const item = std::ranges::find_if(manifestItems, [&](nlohmann::json const& entry) {
            return entry.at("id").get_ref<std::string const&>() == spec.itemId;
        });
        CHECK(item != manifestItems.end());
        CHECK_EQ(item->at("labelZh").get_ref<std::string const&>(), spec.labelZh);
        CHECK_EQ(item->at("confirmOnUse"), row.confirm);
        std::array const slots{spec.lobbySlot, spec.waitingSlot, spec.inGameSlot, spec.setupSlot};
        for (std::size_t i = 0; i < slots.size(); ++i) CHECK_EQ(slots[i].value_or(-1), row.slots[i]);
        CHECK_EQ(spec.opOnly, row.opOnly);
        CHECK_EQ(spec.hostOnly, row.hostOnly);
        CHECK_EQ(spec.confirmOnUse, row.confirm);
        CHECK_EQ(requiresLeaveConfirmation(row.kind), row.confirm);
    }
    CHECK(!isFunctionalItemId("bedrockops:unknown"));
    CHECK(!isFunctionalItemId("gamemod:lobby_hub"));
    CHECK(!isFunctionalItemId("minecraft:paper"));
    auto const invalid = static_cast<Kind>(std::size(expected));
    CHECK(!requiresLeaveConfirmation(invalid));
    bool threw = false;
    try { (void)specOf(invalid); } catch (std::out_of_range const&) { threw = true; }
    CHECK(threw);

    LeaveConfirmTracker tracker;
    auto const first = tracker.onUse("alice", "room", Phase::Waiting, 10);
    CHECK_EQ(first.action, Action::Prompt);
    CHECK(first.promptId != 0);
    CHECK_EQ(tracker.onUse("alice", "room", Phase::Waiting, 10).action, Action::Ignored);
    auto const second = tracker.onUse("alice", "room", Phase::Waiting, 11);
    CHECK_EQ(second.action, Action::Confirmed);
    CHECK_EQ(second.promptId, first.promptId);
    CHECK(!tracker.onClientResponse("alice", "room", Phase::Waiting, 12, first.promptId, true));
}

void testLeaveConfirmClientResponseAndTimeout() {
    using Action = LeaveConfirmAction;
    using Phase = LeaveConfirmPhase;
    LeaveConfirmTracker tracker;
    auto const first = tracker.onUse("alice", "room", Phase::InGame, 10);
    CHECK_EQ(first.action, Action::Prompt);
    CHECK_EQ(first.expireTick, std::uint64_t{110});
    CHECK_EQ(LeaveConfirmTracker::kWindowTicks, std::uint64_t{100});
    CHECK(!tracker.onClientResponse("bob", "room", Phase::InGame, 11, first.promptId, true));
    CHECK(!tracker.onClientResponse("alice", "room", Phase::InGame, 12, first.promptId + 1, true));
    CHECK(tracker.onClientResponse("alice", "room", Phase::InGame, 109, first.promptId, true));
    CHECK(!tracker.onClientResponse("alice", "room", Phase::InGame, 109, first.promptId, true));

    auto const cancelled = tracker.onUse("alice", "room", Phase::InGame, 120);
    CHECK(!tracker.onClientResponse("alice", "room", Phase::InGame, 121, cancelled.promptId, false));
    CHECK(!tracker.onClientResponse("alice", "room", Phase::InGame, 122, cancelled.promptId, true));
    auto const stale = tracker.onUse("alice", "room", Phase::InGame, 130);
    CHECK(!tracker.onClientResponse("alice", "room", Phase::InGame, 230, stale.promptId, true));
    auto const fresh = tracker.onUse("alice", "room", Phase::InGame, 230);
    CHECK_EQ(fresh.action, Action::Prompt);
    CHECK_NE(fresh.promptId, stale.promptId);
    tracker.pruneExpired(fresh.expireTick);
    CHECK(!tracker.onClientResponse("alice", "room", Phase::InGame, fresh.expireTick, fresh.promptId, true));
}

void testLeaveConfirmRoomPhaseAndSessionTransitions() {
    using Action = LeaveConfirmAction;
    using Phase = LeaveConfirmPhase;
    LeaveConfirmTracker tracker;
    auto const previous = tracker.onUse("alice", "a", Phase::Waiting, 10);
    CHECK(!tracker.onClientResponse("alice", "b", Phase::Waiting, 11, previous.promptId, true));
    CHECK(!tracker.onClientResponse("alice", "a", Phase::Waiting, 12, previous.promptId, true));
    auto const current = tracker.onUse("alice", "b", Phase::Waiting, 13);
    CHECK_EQ(current.action, Action::Prompt);
    auto const spectating = tracker.onUse("alice", "b", Phase::Spectating, 14);
    CHECK_EQ(spectating.action, Action::Prompt);
    CHECK_NE(spectating.promptId, current.promptId);
    CHECK(!tracker.onClientResponse("alice", "b", Phase::Spectating, 15, current.promptId, true));
    tracker.invalidate("alice");
    CHECK(!tracker.onClientResponse("alice", "b", Phase::Spectating, 16, spectating.promptId, true));
    CHECK_EQ(tracker.onUse("alice", "b", Phase::Unavailable, 17).action, Action::Ignored);
    CHECK_EQ(tracker.onUse("alice", "b", Phase::RespawnWait, 18).action, Action::Prompt);
}

// ============================================================================
// 10. Shop, wallet, and eligible-match supplies/rewards (P5)
// ============================================================================

using economy::CurrencyType;
using economy::PurchaseResult;

std::filesystem::path const kShopPath{"data/shop.json"};

class EconomyFixture {
public:
    explicit EconomyFixture(std::filesystem::path const& shopPath = kShopPath)
        : dbPath(temp.path() / "economy.db"), service(economy::EconomyService::getInstance()) {
        std::string err;
        CHECK_MSG(service.open(dbPath, shopPath, &err), err);
    }
    ~EconomyFixture() { service.close(); }
    EconomyFixture(EconomyFixture const&) = delete;
    EconomyFixture& operator=(EconomyFixture const&) = delete;

    [[nodiscard]] nlohmann::json snapshot(std::string_view uuid) const {
        auto const state = service.exportClientSnapshot(uuid);
        CHECK(state.has_value());
        return *state;
    }

private:
    TempDirGuard temp{"economy"};

public:
    std::filesystem::path const dbPath;
    economy::EconomyService& service;
};

using SqliteHandle = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using StatementHandle = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

SqliteHandle openTestSqlite(std::filesystem::path const& path, int flags) {
    sqlite3* raw = nullptr;
    auto const rc = sqlite3_open_v2(JsonStorage::pathToUtf8(path).c_str(), &raw, flags, nullptr);
    SqliteHandle db(raw, &sqlite3_close);
    CHECK_MSG(rc == SQLITE_OK, sqlite3_errstr(rc));
    return db;
}

std::array<std::int64_t, 4> economyRowCounts(std::filesystem::path const& path) {
    auto const db = openTestSqlite(path, SQLITE_OPEN_READONLY);
    sqlite3_stmt* raw = nullptr;
    auto const rc = sqlite3_prepare_v2(db.get(), R"sql(
        SELECT (SELECT count(*) FROM player_wallets), (SELECT count(*) FROM player_ownerships),
               (SELECT count(*) FROM player_supplies), (SELECT count(*) FROM player_economy_ledger);
    )sql", -1, &raw, nullptr);
    StatementHandle stmt(raw, &sqlite3_finalize);
    CHECK_MSG(rc == SQLITE_OK, sqlite3_errmsg(db.get()));
    CHECK_EQ(sqlite3_step(stmt.get()), SQLITE_ROW);
    return {sqlite3_column_int64(stmt.get(), 0), sqlite3_column_int64(stmt.get(), 1),
            sqlite3_column_int64(stmt.get(), 2), sqlite3_column_int64(stmt.get(), 3)};
}

economy::PurchaseRequest quote(economy::ShopCatalog const& catalog, std::string_view uuid, std::string_view nonce,
                              std::string_view sku, std::int64_t quantity = 1) {
    auto const* item = catalog.findItem(sku);
    CHECK_MSG(item != nullptr, std::string(sku));
    return {std::string(uuid), std::string(nonce), item->skuId, quantity, item->currency, item->price, catalog.catalogHash};
}

void testEconomyShopCatalogAndAtomicTx() {
    using Category = economy::ShopCategory;
    EconomyFixture fixture;
    auto& service = fixture.service;
    auto const catalog = service.getCatalog();
    CHECK_EQ(catalog.schemaVersion, 1);
    auto const& hash = catalog.catalogHash;
    CHECK_EQ(hash.size(), std::size_t{16});
    CHECK(hash.find_first_not_of("0123456789abcdef") == std::string::npos);
    std::set<Category> categories;
    for (auto const& item : catalog.items) categories.insert(item.category);
    std::set<Category> const expected{Category::Primary, Category::Secondary, Category::Melee, Category::Tactical,
                                     Category::Attachment, Category::Preset, Category::Supply};
    CHECK_EQ(categories, expected);
    auto const wireCatalog = service.exportCatalogSnapshot();
    CHECK_EQ(wireCatalog.at("categoryKeys").size(), expected.size());
    CHECK_EQ(wireCatalog.at("catalogHash"), hash);
    for (auto cat : expected) CHECK(wireCatalog.at("categoryKeys").contains(economy::toString(cat)));

    CHECK(service.grantCurrency("buyer", CurrencyType::ArenaCoins, 650, "coins", "fixture"));
    CHECK(service.grantCurrency("buyer", CurrencyType::KillPoints, 200, "points", "fixture"));
    auto const rifle = quote(catalog, "buyer", "rifle", "shop_m4a1_bare");
    auto const scope = quote(catalog, "buyer", "scope", "shop_scope_acog");
    auto const preset = quote(catalog, "buyer", "preset", "shop_assault_default");
    auto const rejectUnchanged = [&](economy::PurchaseRequest const& request, PurchaseResult result) {
        auto const before = fixture.snapshot(request.uuid);
        auto const counts = economyRowCounts(fixture.dbPath);
        CHECK_EQ(service.executePurchase(request), result);
        CHECK_EQ(fixture.snapshot(request.uuid), before);
        CHECK_EQ(economyRowCounts(fixture.dbPath), counts);
    };

    auto bad = rifle;
    ++bad.expectedUnitPrice;
    rejectUnchanged(bad, PurchaseResult::PriceMismatch);
    bad = rifle;
    bad.expectedCurrency = CurrencyType::KillPoints;
    rejectUnchanged(bad, PurchaseResult::PriceMismatch);
    bad = rifle;
    bad.shopCatalogHash = "stale-catalog";
    rejectUnchanged(bad, PurchaseResult::PriceMismatch);
    bad.shopCatalogHash.clear();
    rejectUnchanged(bad, PurchaseResult::PriceMismatch);
    rejectUnchanged(scope, PurchaseResult::PrerequisiteMissing);
    rejectUnchanged(quote(catalog, "buyer", "over-limit", "shop_spare_ammo_ticket", 100), PurchaseResult::LimitReached);

    // The rejected quotes above did not poison these same nonces.
    CHECK_EQ(service.executePurchase(rifle), PurchaseResult::Success);
    rejectUnchanged(rifle, PurchaseResult::AlreadyProcessedIdempotent);
    bad = rifle;
    bad.txNonce = "already-owned";
    rejectUnchanged(bad, PurchaseResult::AlreadyOwned);
    rejectUnchanged(preset, PurchaseResult::InsufficientFunds); // prerequisite now met; 150 < 300 coins
    CHECK_EQ(service.executePurchase(scope), PurchaseResult::Success);
    auto const state = fixture.snapshot("buyer");
    CHECK_EQ(state.at("wallet").get<economy::PlayerWallet>(), (economy::PlayerWallet{"buyer", 100, 150}));
    auto const owned = state.at("ownerships").get<std::vector<economy::PlayerOwnershipEntry>>();
    CHECK_EQ(owned.size(), std::size_t{2});
    CHECK(std::ranges::any_of(owned, [](auto const& entry) { return entry.itemId == "m4a1_bare" && entry.source == "shop"; }));
    CHECK(std::ranges::any_of(owned, [](auto const& entry) { return entry.itemId == "scope_acog" && entry.source == "shop"; }));
    CHECK_EQ(state.at("purchaseLimitsRemaining").at(rifle.skuId), 0);
    CHECK_EQ(state.at("purchaseLimitsRemaining").at(scope.skuId), 0);
    CHECK(state.at("supplies").empty());
    CHECK((economyRowCounts(fixture.dbPath) == std::array<std::int64_t, 4>{2, 2, 0, 4}));

    economy::EconomyStore readback;
    CHECK(readback.open(fixture.dbPath));
    auto const ledger = readback.getRecentLedger("buyer");
    CHECK_EQ(ledger.size(), std::size_t{4});
    CHECK_EQ(ledger[0].txNonce, scope.txNonce);
    CHECK_EQ(ledger[0].txType, "shop_buy");
    CHECK_EQ(ledger[0].currency, "kill_points");
    CHECK_EQ(ledger[0].deltaAmount, -100);
    CHECK_EQ(ledger[0].balanceAfter, 100);
    CHECK_EQ(ledger[1].txNonce, rifle.txNonce);
    CHECK_EQ(ledger[1].currency, "arena_coins");
    CHECK_EQ(ledger[1].deltaAmount, -500);
    CHECK_EQ(ledger[1].balanceAfter, 150);
}

void testEconomyCatalogHashReloadIsStableAndRejectsStaleQuotes() {
    TempDirGuard temp("shop-reload");
    auto const path = temp.path() / "shop.json";
    auto const source = JsonStorage::readJsonFile(kShopPath);
    CHECK(source.has_value());
    CHECK(JsonStorage::writeJsonAtomic(path, *source));
    EconomyFixture fixture{path};
    auto& service = fixture.service;
    auto const initial = service.getCatalog();
    auto const stale = quote(initial, "buyer", "reload-purchase", "shop_iron_sword");
    auto updated = *source;
    updated["catalogHash"] = "not-the-authoritative-hash";
    CHECK(JsonStorage::writeJsonAtomic(path, updated));
    CHECK(service.reloadCatalog());
    CHECK_EQ(service.getCatalog(), initial);

    // A display-only change keeps the price and currency unchanged, isolating the hash guard.
    updated["items"][0]["displayName"] = "Display-only change";
    CHECK(JsonStorage::writeJsonAtomic(path, updated));
    CHECK(service.reloadCatalog());
    auto const changed = service.getCatalog();
    CHECK_NE(changed.catalogHash, initial.catalogHash);
    CHECK_NE(changed.catalogHash, "not-the-authoritative-hash");
    CHECK_EQ(service.executePurchase(stale), PurchaseResult::PriceMismatch);
    CHECK(service.grantCurrency("buyer", CurrencyType::KillPoints, stale.expectedUnitPrice, "grant", "fixture"));
    auto fresh = stale;
    fresh.shopCatalogHash = changed.catalogHash;
    CHECK_EQ(service.executePurchase(fresh), PurchaseResult::Success);

    updated["items"] = "invalid-catalog";
    CHECK(JsonStorage::writeJsonAtomic(path, updated));
    std::string err;
    CHECK(!service.reloadCatalog(&err));
    CHECK(!err.empty());
    CHECK_EQ(service.getCatalog(), changed);
}

void testEconomyDualCurrencyGrantsAreIdempotent() {
    EconomyFixture fixture;
    auto& service = fixture.service;
    CHECK(service.grantCurrency("alice", CurrencyType::KillPoints, 17, "grant-k", "fixture"));
    CHECK(service.grantCurrency("alice", CurrencyType::ArenaCoins, 80, "grant-a", "fixture"));
    CHECK(service.grantCurrency("alice", CurrencyType::KillPoints, 17, "grant-k", "same-request"));
    CHECK(service.grantCurrency("alice", CurrencyType::ArenaCoins, 80, "grant-a", "same-request"));
    CHECK(!service.grantCurrency("alice", CurrencyType::ArenaCoins, -1, "negative", "fixture"));
    CHECK((economyRowCounts(fixture.dbPath) == std::array<std::int64_t, 4>{2, 0, 0, 2}));

    economy::EconomyStore readback;
    CHECK(readback.open(fixture.dbPath));
    CHECK_EQ(readback.getWallet("alice"), (economy::PlayerWallet{"alice", 17, 80}));
    auto const ledger = readback.getRecentLedger("alice");
    CHECK_EQ(ledger.size(), std::size_t{2});
    CHECK_EQ(ledger[0].currency, "arena_coins");
    CHECK_EQ(ledger[0].deltaAmount, 80);
    CHECK_EQ(ledger[1].currency, "kill_points");
    CHECK_EQ(ledger[1].deltaAmount, 17);
}

void testEconomyPurchaseRollsBackIfLedgerWriteFails() {
    EconomyFixture fixture;
    auto& service = fixture.service;
    auto const sword = quote(service.getCatalog(), "buyer", "rollback", "shop_iron_sword");
    CHECK(service.grantCurrency("buyer", CurrencyType::KillPoints, 40, "grant", "fixture"));
    auto const before = fixture.snapshot("buyer");
    auto const counts = economyRowCounts(fixture.dbPath);
    auto const db = openTestSqlite(fixture.dbPath, SQLITE_OPEN_READWRITE);
    // ABORT only the last statement, not the transaction: the store must undo the earlier debit and grant.
    CHECK_EQ(sqlite3_exec(db.get(), R"sql(
        CREATE TRIGGER l0_fail_purchase_ledger BEFORE INSERT ON player_economy_ledger
        WHEN NEW.tx_type = 'shop_buy' BEGIN SELECT RAISE(ABORT, 'L0 injected ledger failure'); END;
    )sql", nullptr, nullptr, nullptr), SQLITE_OK);
    CHECK_EQ(service.executePurchase(sword), PurchaseResult::DbError);
    CHECK_EQ(fixture.snapshot("buyer"), before);
    CHECK_EQ(economyRowCounts(fixture.dbPath), counts);
    CHECK_EQ(sqlite3_exec(db.get(), "DROP TRIGGER l0_fail_purchase_ledger;", nullptr, nullptr, nullptr), SQLITE_OK);
    CHECK_EQ(service.executePurchase(sword), PurchaseResult::Success); // same nonce is still usable
    auto const after = fixture.snapshot("buyer");
    CHECK_EQ(after.at("wallet").at("killPoints"), 15);
    CHECK_EQ(after.at("ownerships").size(), std::size_t{1});
    CHECK((economyRowCounts(fixture.dbPath) == std::array<std::int64_t, 4>{1, 1, 0, 2}));
}

void testEconomyPrivateAndSinglePlayerAiMatchesDoNotWriteRewards() {
    EconomyFixture fixture;
    auto& service = fixture.service;
    // Room classification is a caller responsibility; P5 receives the authoritative false flag.
    economy::MatchRewardRequest cases[]{
        {.uuid = "private-player", .matchId = "private-room", .isEligibleForRewards = false,
         .won = true, .kills = 6, .headshots = 2},
        {.uuid = "solo-player", .matchId = "single-player-ai", .isEligibleForRewards = false,
         .won = true, .kills = 6, .headshots = 2},
    };
    for (auto const& match : cases) {
        std::string err;
        auto const receipt = service.settleMatchRewards(match, {}, &err);
        CHECK_MSG(receipt.has_value(), err);
        CHECK_EQ(receipt->killPoints, 0);
        CHECK_EQ(receipt->arenaCoins, 0);
        CHECK(!receipt->alreadyProcessed && !receipt->dailyCoinCapReached);
        CHECK(service.consumeActiveSuppliesForMatch(match.uuid, match.matchId, false).empty());
        CHECK((economyRowCounts(fixture.dbPath) == std::array<std::int64_t, 4>{0, 0, 0, 0}));
    }
    for (auto& match : cases) {
        match.isEligibleForRewards = true; // positive control with identical player/match IDs
        auto const receipt = service.settleMatchRewards(match);
        CHECK(receipt.has_value());
        CHECK_EQ(receipt->killPoints, 6);
        CHECK_EQ(receipt->arenaCoins, 150); // 30 finish + 50 win + 6*10 kills + 2*5 headshots
        auto const replay = service.settleMatchRewards(match);
        CHECK(replay && replay->alreadyProcessed);
        CHECK_EQ(replay->killPoints, 0);
        CHECK_EQ(replay->arenaCoins, 0);
    }
    CHECK((economyRowCounts(fixture.dbPath) == std::array<std::int64_t, 4>{4, 0, 0, 4}));
}

void testEconomySupplyPurchaseActivationAndEligibleStart() {
    EconomyFixture fixture;
    auto& service = fixture.service;
    auto const ticket = quote(service.getCatalog(), "buyer", "supply", "shop_spare_ammo_ticket", 2);
    CHECK(service.grantCurrency("buyer", CurrencyType::ArenaCoins, 1000, "grant", "fixture"));
    CHECK_EQ(service.executePurchase(ticket), PurchaseResult::Success);
    CHECK_EQ(service.executePurchase(ticket), PurchaseResult::AlreadyProcessedIdempotent);
    auto const state = fixture.snapshot("buyer");
    CHECK_EQ(state.at("wallet").at("arenaCoins"), 760);
    CHECK(state.at("ownerships").empty());
    CHECK_EQ(state.at("purchaseLimitsRemaining").at(ticket.skuId), 97); // buy 2 packs, not 10 individual grants
    auto const supply = [&]() {
        auto const snapshot = fixture.snapshot("buyer");
        auto const entries = snapshot.at("supplies").get<std::vector<economy::PlayerSupplyEntry>>();
        CHECK_EQ(entries.size(), std::size_t{1});
        CHECK_EQ(entries[0].skuId, ticket.skuId);
        return entries[0];
    };
    CHECK_EQ(supply().quantity, 10);
    CHECK_EQ(supply().activeMatchesRemaining, 0);
    CHECK(!service.activateSupplyForNextMatch("buyer", ticket.skuId, false));
    CHECK_EQ(fixture.snapshot("buyer"), state);
    CHECK(service.activateSupplyForNextMatch("buyer", ticket.skuId, true));
    CHECK(!service.activateSupplyForNextMatch("buyer", ticket.skuId, true));
    auto const active = supply();
    CHECK_EQ(active.quantity, 9);
    CHECK_EQ(active.durationMatches, 1);
    CHECK_EQ(active.activeMatchesRemaining, 1);
    auto const activeCounts = economyRowCounts(fixture.dbPath);
    CHECK(service.consumeActiveSuppliesForMatch("buyer", "private", false).empty());
    CHECK(service.consumeActiveSuppliesForMatch("buyer", "", true).empty());
    CHECK_EQ(economyRowCounts(fixture.dbPath), activeCounts);
    CHECK_EQ(supply(), active);

    auto const used = service.consumeActiveSuppliesForMatch("buyer", "ranked-1", true);
    CHECK_EQ(used.size(), std::size_t{1});
    CHECK_EQ(used[0].skuId, ticket.skuId);
    CHECK_EQ(used[0].consumableKind, "reserve_ammo_boost");
    CHECK_EQ(used[0].quantity, 9);
    CHECK_EQ(used[0].activeMatchesRemaining, 0);
    CHECK_EQ(supply(), used[0]);
    // A replay must not spend a newly activated use, even though stock is now available again.
    CHECK(service.activateSupplyForNextMatch("buyer", ticket.skuId, true));
    auto const rearmed = supply();
    CHECK_EQ(rearmed.quantity, 8);
    CHECK_EQ(rearmed.activeMatchesRemaining, 1);
    auto const rearmedCounts = economyRowCounts(fixture.dbPath);
    CHECK(service.consumeActiveSuppliesForMatch("buyer", "ranked-1", true).empty());
    CHECK_EQ(economyRowCounts(fixture.dbPath), rearmedCounts);
    CHECK_EQ(supply(), rearmed);
    auto const usedAgain = service.consumeActiveSuppliesForMatch("buyer", "ranked-2", true);
    CHECK_EQ(usedAgain.size(), std::size_t{1});
    CHECK_EQ(supply().activeMatchesRemaining, 0);
}

} // namespace

int wmain(int argc, wchar_t const* const* argv) {
    if (argc != 2 || !std::filesystem::is_directory(argv[1])) {
        std::cerr << "Run tests/unit/run_unit_tests.ps1 to provision a temporary test directory.\n";
        return 1;
    }
    gScratchDir = argv[1];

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
        {"room_protocol_host_config_and_action",          testRoomProtocolHostConfigAndAction           },
        {"manual_respawn_eligibility_and_cooldown",        testManualRespawnEligibilityAndCooldown       },
        {"factory_oem_requires_exact_gun_identity",       testOemTemplateGunIdentity                     },
        {"factory_oem_display_name_deduplicates_prefix",  testFactoryOemDisplayNameDeduplicatesPrefix    },
        {"armory_access_requires_listing_or_ownership",   testArmoryAccessRequiresListingOrOwnership     },
        {"empty_team_forfeit_json_default_and_override",  testEmptyTeamForfeitJsonDefaultAndOverride      },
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
        {"tacz_pack_gun_type_is_normalized", testTaCZPackGunType},
        {"sgpk_zyx_non_cubic_and_macro_tile_plan", testSgpkZyxNonCubicAndMacroTilePlan},
        {"sgpk_rejects_corruption_and_multiple_structures", testSgpkCorruptionAndMultipleStructuresRejected},
        {"sgpk_plan_cache_eviction_and_invalidation", testSgpkPlanCacheEvictionAndInvalidation},
        {"slot_pool_clearance_lobby_exclusion_ttl_and_ledger", testSlotPoolClearanceLobbyExclusionTtlAndLedger},
        {"slot_pool_retires_only_matching_idle_caches", testSlotPoolRetiresOnlyMatchingIdleCaches},
        {"slot_ledger_restart_locks_all_recovery_slots", testSlotLedgerRestartLocksAllRecoverySlots},
        {"dirty_block_tracker_dedup_restore_and_threshold", testDirtyBlockTrackerDedupRestoreAndThreshold},
        {"i18n_bilingual_load_format_and_fallback", testI18nBilingualLoadFormatAndFallback},
        {"i18n_missing_translation_falls_back_to_default_catalog", testI18nMissingTranslationFallsBackToDefaultCatalog},
        {"functional_items_metadata_and_leave_confirm", testFunctionalItemsMetadataAndLeaveConfirm},
        {"respawn_waiting_hotbar_layout", testRespawnWaitingHotbarLayout},
        {"leave_confirm_client_response_and_timeout", testLeaveConfirmClientResponseAndTimeout},
        {"leave_confirm_room_phase_and_session_transitions", testLeaveConfirmRoomPhaseAndSessionTransitions},
        {"economy_shop_catalog_and_atomic_tx", testEconomyShopCatalogAndAtomicTx},
        {"economy_catalog_hash_reload_rejects_stale_quotes", testEconomyCatalogHashReloadIsStableAndRejectsStaleQuotes},
        {"economy_dual_currency_grants_are_idempotent", testEconomyDualCurrencyGrantsAreIdempotent},
        {"economy_purchase_rolls_back_if_ledger_write_fails", testEconomyPurchaseRollsBackIfLedgerWriteFails},
        {"economy_private_and_single_player_ai_matches_do_not_write_rewards", testEconomyPrivateAndSinglePlayerAiMatchesDoNotWriteRewards},
        {"economy_supply_purchase_activation_and_eligible_start", testEconomySupplyPurchaseActivationAndEligibleStart},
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
