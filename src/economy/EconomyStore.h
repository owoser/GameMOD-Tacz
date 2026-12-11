#pragma once

#include "economy/EconomyTypes.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>

struct sqlite3;

namespace gamemod_tacz::economy {

struct PlayerEconomyState {
    PlayerWallet wallet;
    std::vector<PlayerOwnershipEntry> ownerships;
    std::vector<PlayerSupplyEntry> supplies;
    std::map<std::string, std::int64_t> purchasedUnitsBySku;
};

struct MatchRewardReceipt {
    std::int64_t killPoints = 0;
    std::int64_t arenaCoins = 0;
    bool alreadyProcessed = false;
    bool dailyCoinCapReached = false;
};

class EconomyStore {
public:
    EconomyStore() = default;
    ~EconomyStore();
    EconomyStore(EconomyStore const&) = delete;
    EconomyStore& operator=(EconomyStore const&) = delete;

    [[nodiscard]] bool open(std::filesystem::path const& dbPath, std::string* outError = nullptr);
    void close();
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] std::string lastError() const;
    [[nodiscard]] bool checkpointWal();

    // Missing wallet rows read as zero. Individual getters set lastError on read failure;
    // the combined read uses one SQLite snapshot and returns nullopt on failure.
    [[nodiscard]] PlayerWallet getWallet(std::string_view uuid) const;
    [[nodiscard]] bool grantCurrency(
        std::string_view uuid, CurrencyType currency, std::int64_t amount, std::string_view txNonce, std::string_view reason
    );
    [[nodiscard]] std::vector<PlayerOwnershipEntry> getOwnerships(std::string_view uuid) const;
    [[nodiscard]] bool hasOwnership(std::string_view uuid, std::string_view itemId) const;
    [[nodiscard]] bool grantOwnership(std::string_view uuid, std::string_view itemId, std::string_view source);
    [[nodiscard]] std::vector<PlayerSupplyEntry> getSupplies(std::string_view uuid) const;
    [[nodiscard]] bool activateSupplyForNextMatch(std::string_view uuid, std::string_view skuId);

    // Call only at the start of an eligible match. The returned entries describe
    // the effects for that match (with updated remaining counts). A stable, nonempty
    // matchId prevents a repeated call from spending another use for that match.
    [[nodiscard]] std::vector<PlayerSupplyEntry> consumeActiveSuppliesForMatch(
        std::string_view uuid, std::string_view matchId = {}
    );
    [[nodiscard]] PurchaseResult executePurchase(ShopCatalog const& catalog, PurchaseRequest const& request);
    [[nodiscard]] std::vector<EconomyLedgerEntry> getRecentLedger(std::string_view uuid, int limit = 20) const;
    [[nodiscard]] std::optional<PlayerEconomyState> getPlayerEconomyState(std::string_view uuid) const;

    // Internal settlement primitive: the caller must first check eligibility.
    // The pair of currencies and the UTC-day cap are committed in one transaction.
    [[nodiscard]] std::optional<MatchRewardReceipt> grantMatchRewards(
        std::string_view uuid, std::string_view matchId, std::int64_t killPoints, std::int64_t arenaCoins,
        std::int64_t dailyCoinCap
    );

private:
    mutable std::mutex mMutex;
    sqlite3* mDb = nullptr;
    mutable std::string mLastError;
};

} // namespace gamemod_tacz::economy
