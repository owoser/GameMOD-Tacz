#pragma once

#include "economy/EconomyStore.h"

namespace gamemod_tacz::economy {

struct MatchRewardPolicy {
    std::int64_t matchFinishRewardCoin = 30;
    std::int64_t matchWinBonusCoin = 50;
    std::int64_t killRewardCoin = 10;
    std::int64_t headshotBonusCoin = 5;
    std::int64_t dailyCoinCap = 2'000; // Per player, UTC calendar day.
};

// All fields come from authoritative server match state. In particular, kills
// and headshots must exclude bots unless the room's rules allow those kills.
struct MatchRewardRequest {
    std::string uuid;
    std::string matchId; // Stable across repeated settlement attempts.
    bool isEligibleForRewards = false;
    bool won = false;
    int kills = 0;
    int headshots = 0;
};

class EconomyService {
public:
    [[nodiscard]] static EconomyService& getInstance();
    EconomyService(EconomyService const&) = delete;
    EconomyService& operator=(EconomyService const&) = delete;

    [[nodiscard]] bool open(
        std::filesystem::path const& dbPath, std::filesystem::path const& shopPath = "data/shop.json",
        std::string* outError = nullptr
    );
    void close();
    [[nodiscard]] bool checkpointWal();
    [[nodiscard]] bool reloadCatalog(std::string* outError = nullptr);
    [[nodiscard]] ShopCatalog getCatalog() const;
    [[nodiscard]] bool upsertShopItem(ShopItem const& item, std::string* outError = nullptr);
    [[nodiscard]] bool setShopItemEnabled(std::string_view skuId, bool enabled, std::string* outError = nullptr);
    [[nodiscard]] bool deleteShopItem(std::string_view skuId, std::string* outError = nullptr);
    [[nodiscard]] PurchaseResult executePurchase(PurchaseRequest const& request);

    [[nodiscard]] bool grantCurrency(
        std::string_view uuid, CurrencyType currency, std::int64_t amount, std::string_view txNonce, std::string_view reason
    );
    [[nodiscard]] bool grantOwnership(std::string_view uuid, std::string_view itemId, std::string_view source);
    [[nodiscard]] bool activateSupplyForNextMatch(std::string_view uuid, std::string_view skuId, bool inLobbyOrWaiting);
    [[nodiscard]] std::vector<PlayerSupplyEntry> consumeActiveSuppliesForMatch(
        std::string_view uuid, std::string_view matchId, bool isEligibleForRewards
    );

    // A disallowed match returns a zero receipt without touching the database.
    // A replay returns a zero receipt with alreadyProcessed set; nullopt means failure.
    [[nodiscard]] std::optional<MatchRewardReceipt> settleMatchRewards(
        MatchRewardRequest const& request, MatchRewardPolicy const& policy = {}, std::string* outError = nullptr
    );
    [[nodiscard]] nlohmann::json exportCatalogSnapshot() const;
    [[nodiscard]] std::optional<nlohmann::json> exportClientSnapshot(std::string_view uuid) const;

private:
    EconomyService() = default;
    bool persistCatalogLocked(ShopCatalog candidate, std::string* outError);

    mutable std::mutex mMutex;
    EconomyStore mStore;
    std::filesystem::path mShopPath;
    ShopCatalog mCatalog;
};

} // namespace gamemod_tacz::economy
