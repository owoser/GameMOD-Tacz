#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace gamemod_tacz::economy {

enum class CurrencyType { KillPoints, ArenaCoins };
enum class ShopCategory { Primary, Secondary, Melee, Tactical, Attachment, Preset, Supply };
enum class PurchaseResult {
    Success,
    AlreadyProcessedIdempotent,
    PriceMismatch,
    InsufficientFunds,
    AlreadyOwned,
    PrerequisiteMissing,
    LimitReached,
    ItemNotFound,
    Disabled,
    DbError,
};

namespace detail {
inline constexpr std::array currencyNames{
    std::pair{CurrencyType::KillPoints, std::string_view{"kill_points"}},
    std::pair{CurrencyType::ArenaCoins, std::string_view{"arena_coins"}},
};
inline constexpr std::array categoryNames{
    std::pair{ShopCategory::Primary, std::string_view{"primary"}},
    std::pair{ShopCategory::Secondary, std::string_view{"secondary"}},
    std::pair{ShopCategory::Melee, std::string_view{"melee"}},
    std::pair{ShopCategory::Tactical, std::string_view{"tactical"}},
    std::pair{ShopCategory::Attachment, std::string_view{"attachment"}},
    std::pair{ShopCategory::Preset, std::string_view{"preset"}},
    std::pair{ShopCategory::Supply, std::string_view{"supply"}},
};
inline constexpr std::array purchaseResultNames{
    std::pair{PurchaseResult::Success, std::string_view{"success"}},
    std::pair{PurchaseResult::AlreadyProcessedIdempotent, std::string_view{"already_processed_idempotent"}},
    std::pair{PurchaseResult::PriceMismatch, std::string_view{"price_mismatch"}},
    std::pair{PurchaseResult::InsufficientFunds, std::string_view{"insufficient_funds"}},
    std::pair{PurchaseResult::AlreadyOwned, std::string_view{"already_owned"}},
    std::pair{PurchaseResult::PrerequisiteMissing, std::string_view{"prerequisite_missing"}},
    std::pair{PurchaseResult::LimitReached, std::string_view{"limit_reached"}},
    std::pair{PurchaseResult::ItemNotFound, std::string_view{"item_not_found"}},
    std::pair{PurchaseResult::Disabled, std::string_view{"disabled"}},
    std::pair{PurchaseResult::DbError, std::string_view{"db_error"}},
};

template <typename Enum, std::size_t N>
constexpr std::string_view enumName(Enum value, std::array<std::pair<Enum, std::string_view>, N> const& options) {
    for (auto const& [option, name] : options) {
        if (option == value) return name;
    }
    return {};
}

template <typename Enum, std::size_t N>
void readEnum(nlohmann::json const& json, Enum& value, std::array<std::pair<Enum, std::string_view>, N> const& options) {
    auto const& name = json.get_ref<std::string const&>();
    for (auto const& [option, key] : options) {
        if (key == name) {
            value = option;
            return;
        }
    }
    throw std::invalid_argument("unknown economy enum: " + name);
}

template <typename Integer>
void readInteger(nlohmann::json const& json, Integer& value) {
    static_assert(std::is_integral_v<Integer> && std::is_signed_v<Integer>);
    if (json.is_number_unsigned()) {
        auto const raw = json.get<std::uint64_t>();
        if (std::in_range<Integer>(raw)) {
            value = static_cast<Integer>(raw);
            return;
        }
    } else if (json.is_number_integer()) {
        auto const raw = json.get<std::int64_t>();
        if (std::in_range<Integer>(raw)) {
            value = static_cast<Integer>(raw);
            return;
        }
    }
    throw std::invalid_argument("economy integer is out of range or not an integer");
}
} // namespace detail

[[nodiscard]] constexpr std::string_view toString(CurrencyType value) { return detail::enumName(value, detail::currencyNames); }
[[nodiscard]] constexpr std::string_view toString(ShopCategory value) { return detail::enumName(value, detail::categoryNames); }
[[nodiscard]] constexpr std::string_view toString(PurchaseResult value) {
    return detail::enumName(value, detail::purchaseResultNames);
}

inline void to_json(nlohmann::json& j, CurrencyType value) { j = toString(value); }
inline void to_json(nlohmann::json& j, ShopCategory value) { j = toString(value); }
inline void to_json(nlohmann::json& j, PurchaseResult value) { j = toString(value); }
inline void from_json(nlohmann::json const& j, CurrencyType& value) { detail::readEnum(j, value, detail::currencyNames); }
inline void from_json(nlohmann::json const& j, ShopCategory& value) { detail::readEnum(j, value, detail::categoryNames); }
inline void from_json(nlohmann::json const& j, PurchaseResult& value) {
    detail::readEnum(j, value, detail::purchaseResultNames);
}

struct ShopItem {
    std::string skuId;
    ShopCategory category = ShopCategory::Primary;
    std::string itemId;
    std::string displayName;
    std::string description;
    CurrencyType currency = CurrencyType::KillPoints;
    std::int64_t price = 0;
    std::int64_t originalPrice = 0; // 0 means no comparison price.
    std::string prerequisiteItemId; // Empty means no prerequisite.
    std::int64_t limitPerPlayer = 0; // 0 means unlimited; counts purchase units, not granted items.
    bool permanent = true;
    std::string consumableKind; // Empty for permanent items; otherwise a server-defined effect ID.
    std::int64_t grantQuantity = 1;
    int durationMatches = 0; // 0 for permanent items.
    std::vector<std::string> tags;
    std::string caliber;
    bool enabled = true;

    [[nodiscard]] bool operator==(ShopItem const&) const = default;
};

namespace detail {
inline bool validKey(std::string_view key) {
    return !key.empty() && key.size() <= 256 && key.find('\0') == std::string_view::npos;
}

inline bool validShopItem(ShopItem const& v) {
    return validKey(v.skuId) && validKey(v.itemId) && !toString(v.currency).empty() && !toString(v.category).empty()
        && v.price >= 0 && (v.originalPrice == 0 || v.originalPrice >= v.price)
        && (v.prerequisiteItemId.empty() || (validKey(v.prerequisiteItemId) && (!v.permanent || v.prerequisiteItemId != v.itemId)))
        && v.limitPerPlayer >= 0
        && (v.permanent ? (v.consumableKind.empty() && v.grantQuantity == 1 && v.durationMatches == 0)
                        : (validKey(v.consumableKind) && v.grantQuantity > 0 && v.durationMatches > 0));
}
} // namespace detail

struct ShopCatalog {
    int schemaVersion = 1;
    std::vector<ShopItem> items;
    std::string catalogHash;

    [[nodiscard]] ShopItem const* findItem(std::string_view skuId) const {
        auto const it = std::ranges::find(items, skuId, &ShopItem::skuId);
        return it == items.end() ? nullptr : &*it;
    }

    [[nodiscard]] bool operator==(ShopCatalog const&) const = default;
};

struct PlayerWallet {
    std::string uuid;
    std::int64_t killPoints = 0;
    std::int64_t arenaCoins = 0;

    [[nodiscard]] bool operator==(PlayerWallet const&) const = default;
};

struct PlayerSupplyEntry {
    std::string uuid;
    std::string skuId;
    std::string itemId;
    std::string consumableKind;
    std::int64_t quantity = 0; // Stock not yet activated.
    int durationMatches = 0;
    int activeMatchesRemaining = 0;
    std::int64_t updatedAt = 0;

    [[nodiscard]] bool operator==(PlayerSupplyEntry const&) const = default;
};

struct PlayerOwnershipEntry {
    std::string uuid;
    std::string itemId;
    std::string source;
    std::int64_t acquiredAt = 0;

    [[nodiscard]] bool operator==(PlayerOwnershipEntry const&) const = default;
};

struct EconomyLedgerEntry {
    std::int64_t ledgerId = 0;
    std::string uuid;
    std::string txNonce;
    std::string txType;
    std::string currency; // CurrencyType's string, or empty for a non-currency transaction.
    std::int64_t deltaAmount = 0;
    std::int64_t balanceAfter = 0;
    std::string refId;
    std::string reason;
    std::int64_t quantity = 0;
    std::int64_t createdAt = 0;

    [[nodiscard]] bool operator==(EconomyLedgerEntry const&) const = default;
};

struct PurchaseRequest {
    std::string uuid; // Must be bound to the authenticated player by the server, not read from a packet.
    std::string txNonce;
    std::string skuId;
    std::int64_t quantity = 1;
    CurrencyType expectedCurrency = CurrencyType::KillPoints;
    std::int64_t expectedUnitPrice = -1;
    std::string shopCatalogHash; // Required by the service; the low-level store also supports an unversioned catalog.

    [[nodiscard]] bool operator==(PurchaseRequest const&) const = default;
};

inline void to_json(nlohmann::json& j, ShopItem const& v) {
    j = {{"skuId", v.skuId}, {"category", v.category}, {"itemId", v.itemId}, {"displayName", v.displayName},
         {"description", v.description}, {"currency", v.currency}, {"price", v.price}, {"originalPrice", v.originalPrice},
         {"prerequisiteItemId", v.prerequisiteItemId}, {"limitPerPlayer", v.limitPerPlayer}, {"permanent", v.permanent},
         {"consumableKind", v.consumableKind}, {"grantQuantity", v.grantQuantity}, {"durationMatches", v.durationMatches},
         {"tags", v.tags}, {"caliber", v.caliber}, {"enabled", v.enabled}};
}

inline void from_json(nlohmann::json const& j, ShopItem& v) {
    j.at("skuId").get_to(v.skuId);
    j.at("category").get_to(v.category);
    j.at("itemId").get_to(v.itemId);
    j.at("displayName").get_to(v.displayName);
    j.at("description").get_to(v.description);
    j.at("currency").get_to(v.currency);
    detail::readInteger(j.at("price"), v.price);
    detail::readInteger(j.at("originalPrice"), v.originalPrice);
    j.at("prerequisiteItemId").get_to(v.prerequisiteItemId);
    detail::readInteger(j.at("limitPerPlayer"), v.limitPerPlayer);
    j.at("permanent").get_to(v.permanent);
    j.at("consumableKind").get_to(v.consumableKind);
    detail::readInteger(j.at("grantQuantity"), v.grantQuantity);
    detail::readInteger(j.at("durationMatches"), v.durationMatches);
    j.at("tags").get_to(v.tags);
    j.at("caliber").get_to(v.caliber);
    j.at("enabled").get_to(v.enabled);
}

inline void to_json(nlohmann::json& j, ShopCatalog const& v) {
    j = {{"schemaVersion", v.schemaVersion}, {"items", v.items}, {"catalogHash", v.catalogHash}};
}

inline void from_json(nlohmann::json const& j, ShopCatalog& v) {
    detail::readInteger(j.at("schemaVersion"), v.schemaVersion);
    j.at("items").get_to(v.items);
    v.catalogHash = j.value("catalogHash", std::string{});
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(PlayerWallet, uuid, killPoints, arenaCoins)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(PlayerSupplyEntry, uuid, skuId, itemId, consumableKind, quantity, durationMatches,
                                   activeMatchesRemaining, updatedAt)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(PlayerOwnershipEntry, uuid, itemId, source, acquiredAt)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(EconomyLedgerEntry, ledgerId, uuid, txNonce, txType, currency, deltaAmount,
                                   balanceAfter, refId, reason, quantity, createdAt)

inline void to_json(nlohmann::json& j, PurchaseRequest const& v) {
    j = {{"uuid", v.uuid}, {"txNonce", v.txNonce}, {"skuId", v.skuId}, {"quantity", v.quantity},
         {"expectedCurrency", v.expectedCurrency}, {"expectedUnitPrice", v.expectedUnitPrice},
         {"shopCatalogHash", v.shopCatalogHash}};
}

inline void from_json(nlohmann::json const& j, PurchaseRequest& v) {
    v.uuid = j.value("uuid", std::string{});
    j.at("txNonce").get_to(v.txNonce);
    j.at(j.contains("skuId") ? "skuId" : "goodsId").get_to(v.skuId);
    if (j.contains("goodsId") && j.at("goodsId") != v.skuId) throw std::invalid_argument("conflicting SKU IDs");
    detail::readInteger(j.at("quantity"), v.quantity);
    j.at("expectedCurrency").get_to(v.expectedCurrency);
    detail::readInteger(j.at("expectedUnitPrice"), v.expectedUnitPrice);
    v.shopCatalogHash = j.value("shopCatalogHash", std::string{});
}

} // namespace gamemod_tacz::economy
