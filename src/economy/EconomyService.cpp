#include "economy/EconomyService.h"

#include "storage/JsonStorage.h"

#include <algorithm>

#include <fstream>
#include <limits>
#include <unordered_set>
#include <utility>

namespace gamemod_tacz::economy {
namespace {

using Amount = std::int64_t;
constexpr Amount kMaxAmount = std::numeric_limits<Amount>::max();
constexpr std::size_t kMaxCatalogBytes = 2 * 1024 * 1024;

// Stable FNV-1a of the canonical catalog JSON, not a signature. It is used only
// to reject stale quotes; all purchase inputs are independently validated.
std::string computeCatalogHash(ShopCatalog const& catalog) {
    nlohmann::json json = catalog;
    json.erase("catalogHash");
    std::uint64_t hash = 14695981039346656037ULL;
    for (char const byte : json.dump()) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 1099511628211ULL;
    }
    constexpr std::string_view digits = "0123456789abcdef";
    std::string result(16, '0');
    for (auto it = result.rbegin(); it != result.rend(); ++it, hash >>= 4) *it = digits[hash & 0xf];
    return result;
}

void validateCatalog(ShopCatalog const& catalog) {
    if (catalog.schemaVersion != 1) throw std::runtime_error("Unsupported shop catalog schemaVersion");
    std::unordered_set<std::string_view> skuIds;
    for (auto const& item : catalog.items) {
        if (!detail::validShopItem(item) || item.displayName.empty() || !skuIds.insert(item.skuId).second) {
            throw std::runtime_error("Invalid shop item or duplicate SKU: " + item.skuId);
        }
    }
}

ShopCatalog loadCatalog(std::filesystem::path const& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open()) throw std::runtime_error("Unable to open shop catalog");
    std::string payload;
    char buffer[4096];
    do {
        stream.read(buffer, sizeof(buffer));
        payload.append(buffer, static_cast<std::size_t>(stream.gcount()));
        if (payload.size() > kMaxCatalogBytes) throw std::runtime_error("Shop catalog exceeds 2 MiB");
    } while (stream);
    if (stream.bad() || !stream.eof()) throw std::runtime_error("Unable to read shop catalog");
    auto json = nlohmann::json::parse(payload);
    if (json.is_object()) json.erase("catalogHash"); // Never trust a digest supplied by the file.
    auto catalog = json.get<ShopCatalog>();
    validateCatalog(catalog);
    catalog.catalogHash = computeCatalogHash(catalog);
    return catalog;
}

nlohmann::json catalogSnapshot(ShopCatalog const& catalog) {
    nlohmann::json json = catalog;
    json["categoryKeys"] = {{"primary", "ui.shop.category.primary"}, {"secondary", "ui.shop.category.secondary"},
                            {"melee", "ui.shop.category.melee"}, {"tactical", "ui.shop.category.tactical"},
                            {"attachment", "ui.shop.category.attachment"}, {"preset", "ui.shop.category.kit"},
                            {"supply", "ui.shop.category.supply"}};
    json["currencyKeys"] = {{"kill_points", "economy.currency.kill_points"}, {"arena_coins", "economy.currency.arena_coin"}};
    json["supplyKindKeys"] = {{"double_kill_points", "ui.supply.type.double_kill_points"},
                             {"reserve_ammo_boost", "ui.supply.type.reserve_ammo_boost"},
                             {"supply_voucher", "ui.supply.type.supply_voucher"},
                             {"tactical_pack", "ui.supply.type.tactical_pack"}};
    return json;
}

bool addReward(Amount& total, Amount rate, Amount count) {
    if (rate < 0 || count < 0) return false;
    if (count != 0 && rate > (kMaxAmount - total) / count) return false;
    total += rate * count;
    return true;
}

} // namespace

EconomyService& EconomyService::getInstance() {
    static EconomyService service;
    return service;
}

bool EconomyService::open(
    std::filesystem::path const& dbPath, std::filesystem::path const& shopPath, std::string* outError
) {
    std::lock_guard lock(mMutex);
    if (outError) outError->clear();
    if (mStore.isOpen()) {
        if (outError) *outError = "Economy service is already open; use reloadCatalog or close it first";
        return false;
    }
    try {
        auto candidate = loadCatalog(shopPath);
        auto path = shopPath;
        if (!mStore.open(dbPath, outError)) return false;
        mShopPath = std::move(path);
        mCatalog = std::move(candidate);
        return true;
    } catch (std::exception const& e) {
        if (outError) *outError = e.what();
        return false;
    }
}

void EconomyService::close() {
    std::lock_guard lock(mMutex);
    mStore.close();
    mShopPath.clear();
    mCatalog = {};
}

bool EconomyService::checkpointWal() {
    std::lock_guard lock(mMutex);
    return mStore.checkpointWal();
}

bool EconomyService::reloadCatalog(std::string* outError) {
    std::lock_guard lock(mMutex);
    if (outError) outError->clear();
    try {
        if (!mStore.isOpen()) throw std::runtime_error("Economy service is not open");
        // Replace only the fully parsed candidate. A partial or failed edit
        // leaves the previously published catalog active. This never writes JSON.
        mCatalog = loadCatalog(mShopPath);
        return true;
    } catch (std::exception const& e) {
        if (outError) *outError = e.what();
        return false;
    }
}

ShopCatalog EconomyService::getCatalog() const {
    std::lock_guard lock(mMutex);
    return mCatalog;
}

bool EconomyService::persistCatalogLocked(ShopCatalog candidate, std::string* outError) {
    if (outError) outError->clear();
    try {
        if (!mStore.isOpen()) throw std::runtime_error("Economy service is not open");
        validateCatalog(candidate);
        candidate.catalogHash = computeCatalogHash(candidate);
        nlohmann::json payload = candidate;
        payload.erase("catalogHash"); // The hash is derived, never authoritative on disk.
        if (payload.dump(2).size() >= kMaxCatalogBytes) throw std::runtime_error("Shop catalog exceeds 2 MiB");
        if (!JsonStorage::writeJsonAtomic(mShopPath, payload, outError)) return false;
        mCatalog = std::move(candidate);
        return true;
    } catch (std::exception const& e) {
        if (outError) *outError = e.what();
        return false;
    }
}

bool EconomyService::upsertShopItem(ShopItem const& item, std::string* outError) {
    std::lock_guard lock(mMutex);
    auto candidate = mCatalog;
    auto const it = std::ranges::find(candidate.items, item.skuId, &ShopItem::skuId);
    if (it == candidate.items.end()) candidate.items.push_back(item);
    else *it = item;
    return persistCatalogLocked(std::move(candidate), outError);
}

bool EconomyService::setShopItemEnabled(std::string_view skuId, bool enabled, std::string* outError) {
    std::lock_guard lock(mMutex);
    auto candidate = mCatalog;
    auto const it = std::ranges::find(candidate.items, skuId, &ShopItem::skuId);
    if (it == candidate.items.end()) {
        if (outError) *outError = "Shop SKU not found: " + std::string(skuId);
        return false;
    }
    it->enabled = enabled;
    return persistCatalogLocked(std::move(candidate), outError);
}

bool EconomyService::deleteShopItem(std::string_view skuId, std::string* outError) {
    std::lock_guard lock(mMutex);
    auto candidate = mCatalog;
    auto const it = std::ranges::find(candidate.items, skuId, &ShopItem::skuId);
    if (it == candidate.items.end()) {
        if (outError) *outError = "Shop SKU not found: " + std::string(skuId);
        return false;
    }
    candidate.items.erase(it);
    return persistCatalogLocked(std::move(candidate), outError);
}

PurchaseResult EconomyService::executePurchase(PurchaseRequest const& request) {
    std::lock_guard lock(mMutex);
    return mStore.executePurchase(mCatalog, request);
}

bool EconomyService::grantCurrency(
    std::string_view uuid, CurrencyType currency, Amount amount, std::string_view txNonce, std::string_view reason
) {
    std::lock_guard lock(mMutex);
    return mStore.grantCurrency(uuid, currency, amount, txNonce, reason);
}

bool EconomyService::grantOwnership(std::string_view uuid, std::string_view itemId, std::string_view source) {
    std::lock_guard lock(mMutex);
    return mStore.grantOwnership(uuid, itemId, source);
}

bool EconomyService::activateSupplyForNextMatch(std::string_view uuid, std::string_view skuId, bool inLobbyOrWaiting) {
    if (!inLobbyOrWaiting) return false;
    std::lock_guard lock(mMutex);
    return mStore.activateSupplyForNextMatch(uuid, skuId);
}

std::vector<PlayerSupplyEntry> EconomyService::consumeActiveSuppliesForMatch(
    std::string_view uuid, std::string_view matchId, bool isEligibleForRewards
) {
    if (!isEligibleForRewards || matchId.empty()) return {};
    std::lock_guard lock(mMutex);
    return mStore.consumeActiveSuppliesForMatch(uuid, matchId);
}

std::optional<MatchRewardReceipt> EconomyService::settleMatchRewards(
    MatchRewardRequest const& request, MatchRewardPolicy const& policy, std::string* outError
) {
    if (outError) outError->clear();
    // Eligibility is an early no-op: no wallet row, ledger row or nonce is created.
    if (!request.isEligibleForRewards) return MatchRewardReceipt{};

    Amount coins = 0;
    if (request.kills < 0 || request.headshots < 0 || request.headshots > request.kills || policy.dailyCoinCap < 0
        || !addReward(coins, policy.matchFinishRewardCoin, 1) || !addReward(coins, policy.matchWinBonusCoin, request.won ? 1 : 0)
        || !addReward(coins, policy.killRewardCoin, request.kills) || !addReward(coins, policy.headshotBonusCoin, request.headshots)) {
        if (outError) *outError = "Invalid match reward inputs or amount overflow";
        return std::nullopt;
    }

    std::lock_guard lock(mMutex);
    auto receipt = mStore.grantMatchRewards(request.uuid, request.matchId, request.kills, coins, policy.dailyCoinCap);
    if (!receipt && outError) *outError = mStore.lastError();
    return receipt;
}

nlohmann::json EconomyService::exportCatalogSnapshot() const {
    std::lock_guard lock(mMutex);
    return catalogSnapshot(mCatalog);
}

std::optional<nlohmann::json> EconomyService::exportClientSnapshot(std::string_view uuid) const {
    std::lock_guard lock(mMutex);
    auto const state = mStore.getPlayerEconomyState(uuid);
    if (!state) return std::nullopt;
    auto remaining = nlohmann::json::object();
    for (auto const& item : mCatalog.items) {
        if (item.limitPerPlayer == 0) continue;
        auto const it = state->purchasedUnitsBySku.find(item.skuId);
        auto const purchased = it == state->purchasedUnitsBySku.end() ? 0 : it->second;
        remaining[item.skuId] = item.limitPerPlayer - std::min(item.limitPerPlayer, purchased);
    }
    return nlohmann::json{{"catalog", catalogSnapshot(mCatalog)}, {"wallet", state->wallet},
                          {"ownerships", state->ownerships}, {"supplies", state->supplies},
                          {"purchaseLimitsRemaining", std::move(remaining)}};
}

} // namespace gamemod_tacz::economy
