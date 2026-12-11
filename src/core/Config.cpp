#include "core/Config.h"

#include "storage/JsonStorage.h"

#include <algorithm>
#include <system_error>

namespace gamemod_tacz {

namespace {

void readUiStyle(nlohmann::json const& j, char const* key, UiStylePreference& target) {
    if (!j.is_object()) {
        return;
    }
    auto const it = j.find(key);
    if (it != j.end() && it->is_string()) {
        if (auto parsed = parseUiStylePreference(it->get<std::string>()); parsed.has_value()) {
            target = *parsed;
        }
    }
}

void readEffectiveMode(nlohmann::json const& j, char const* key, EffectiveUiMode& target) {
    if (!j.is_object()) {
        return;
    }
    auto const it = j.find(key);
    if (it != j.end() && it->is_string()) {
        if (auto parsed = parseEffectiveUiMode(it->get<std::string>()); parsed.has_value()) {
            target = *parsed;
        }
    }
}

} // namespace

void to_json(nlohmann::json& j, UiConfig const& cfg) {
    j = nlohmann::json{
        {"defaultPreference",      std::string(toString(cfg.defaultPreference))},
        {"desktopDefault",         std::string(toString(cfg.desktopDefault))   },
        {"mobileDefault",          std::string(toString(cfg.mobileDefault))    },
        {"consoleDefault",         std::string(toString(cfg.consoleDefault))   },
        {"chestOpenDelayTicks",    cfg.chestOpenDelayTicks                     },
        {"allowPlayerSwitchStyle", cfg.allowPlayerSwitchStyle                  },
    };
}

void from_json(nlohmann::json const& j, UiConfig& cfg) {
    cfg = UiConfig{};
    if (!j.is_object()) {
        return;
    }
    readUiStyle(j, "defaultPreference", cfg.defaultPreference);
    readEffectiveMode(j, "desktopDefault", cfg.desktopDefault);
    readEffectiveMode(j, "mobileDefault", cfg.mobileDefault);
    readEffectiveMode(j, "consoleDefault", cfg.consoleDefault);
    detail::jsonReadValue(j, "chestOpenDelayTicks", cfg.chestOpenDelayTicks);
    detail::jsonReadValue(j, "allowPlayerSwitchStyle", cfg.allowPlayerSwitchStyle);
    cfg.chestOpenDelayTicks = std::max(7, cfg.chestOpenDelayTicks);
}

void to_json(nlohmann::json& j, LoadoutConfig const& cfg) {
    j = nlohmann::json{
        {"maxCustomSlotsPerPlayer",   cfg.maxCustomSlotsPerPlayer  },
        {"strictAttachmentWhitelist", cfg.strictAttachmentWhitelist},
        {"autoProvideAmmo",           cfg.autoProvideAmmo          },
    };
}

void from_json(nlohmann::json const& j, LoadoutConfig& cfg) {
    cfg = LoadoutConfig{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "maxCustomSlotsPerPlayer", cfg.maxCustomSlotsPerPlayer);
    detail::jsonReadValue(j, "strictAttachmentWhitelist", cfg.strictAttachmentWhitelist);
    detail::jsonReadValue(j, "autoProvideAmmo", cfg.autoProvideAmmo);
    cfg.maxCustomSlotsPerPlayer = std::clamp(cfg.maxCustomSlotsPerPlayer, 1, 5);
}

void to_json(nlohmann::json& j, DefaultsConfig const& cfg) {
    j = nlohmann::json{
        {"maxPlayers",          cfg.maxPlayers         },
        {"minPlayers",          cfg.minPlayers         },
        {"countdownSec",        cfg.countdownSec       },
        {"waitTimeoutSec",      cfg.waitTimeoutSec     },
        {"targetScore",         cfg.targetScore        },
        {"matchDurationSec",    cfg.matchDurationSec   },
        {"endingDurationSec",   cfg.endingDurationSec  },
        {"respawnDelaySec",     cfg.respawnDelaySec    },
        {"spawnProtectionSec",  cfg.spawnProtectionSec },
        {"regenDelaySec",       cfg.regenDelaySec      },
        {"regenHpPerSec",       cfg.regenHpPerSec      },
        {"friendlyFire",        cfg.friendlyFire       },
        {"allowJoinInProgress", cfg.allowJoinInProgress},
        {"enforceTeamBalance",  cfg.enforceTeamBalance },
    };
}

void from_json(nlohmann::json const& j, DefaultsConfig& cfg) {
    cfg = DefaultsConfig{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "maxPlayers", cfg.maxPlayers);
    detail::jsonReadValue(j, "minPlayers", cfg.minPlayers);
    detail::jsonReadValue(j, "countdownSec", cfg.countdownSec);
    detail::jsonReadValue(j, "waitTimeoutSec", cfg.waitTimeoutSec);
    detail::jsonReadValue(j, "targetScore", cfg.targetScore);
    detail::jsonReadValue(j, "matchDurationSec", cfg.matchDurationSec);
    detail::jsonReadValue(j, "endingDurationSec", cfg.endingDurationSec);
    detail::jsonReadValue(j, "respawnDelaySec", cfg.respawnDelaySec);
    detail::jsonReadValue(j, "spawnProtectionSec", cfg.spawnProtectionSec);
    detail::jsonReadValue(j, "regenDelaySec", cfg.regenDelaySec);
    detail::jsonReadValue(j, "regenHpPerSec", cfg.regenHpPerSec);
    detail::jsonReadValue(j, "friendlyFire", cfg.friendlyFire);
    detail::jsonReadValue(j, "allowJoinInProgress", cfg.allowJoinInProgress);
    detail::jsonReadValue(j, "enforceTeamBalance", cfg.enforceTeamBalance);
}

void to_json(nlohmann::json& j, TaczConfig const& cfg) {
    j = nlohmann::json{
        {"blockExplosiveTerrainDamage", cfg.blockExplosiveTerrainDamage},
        {"blockBulletGlassBreak",       cfg.blockBulletGlassBreak      },
        {"provideSpareAmmoInBoxes",     cfg.provideSpareAmmoInBoxes    },
        {"defaultAmmoBoxLevel",         cfg.defaultAmmoBoxLevel        },
        {"gunItemId",                   cfg.gunItemId                  },
        {"attachmentItemId",            cfg.attachmentItemId           },
        {"ammoItemId",                  cfg.ammoItemId                 },
        {"ammoBoxItemId",               cfg.ammoBoxItemId              },
    };
}

void from_json(nlohmann::json const& j, TaczConfig& cfg) {
    cfg = TaczConfig{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "blockExplosiveTerrainDamage", cfg.blockExplosiveTerrainDamage);
    detail::jsonReadValue(j, "blockBulletGlassBreak", cfg.blockBulletGlassBreak);
    detail::jsonReadValue(j, "provideSpareAmmoInBoxes", cfg.provideSpareAmmoInBoxes);
    detail::jsonReadValue(j, "defaultAmmoBoxLevel", cfg.defaultAmmoBoxLevel);
    cfg.defaultAmmoBoxLevel = std::clamp(cfg.defaultAmmoBoxLevel, 0, 2);
    detail::jsonReadValue(j, "gunItemId", cfg.gunItemId);
    detail::jsonReadValue(j, "attachmentItemId", cfg.attachmentItemId);
    detail::jsonReadValue(j, "ammoItemId", cfg.ammoItemId);
    detail::jsonReadValue(j, "ammoBoxItemId", cfg.ammoBoxItemId);
}

void to_json(nlohmann::json& j, HologramLibConfig const& cfg) {
    j = nlohmann::json{
        {"minApiVersion",          cfg.minApiVersion         },
        {"enableSetupVisuals",     cfg.enableSetupVisuals    },
    };
}

void from_json(nlohmann::json const& j, HologramLibConfig& cfg) {
    cfg = HologramLibConfig{};
    if (!j.is_object()) {
        return;
    }
    if (auto const it = j.find("minApiVersion"); it != j.end() && it->is_number_unsigned()) {
        cfg.minApiVersion = it->get<uint32_t>();
    } else if (it != j.end() && it->is_number_integer()) {
        auto const val = it->get<int64_t>();
        if (val >= 0) {
            cfg.minApiVersion = static_cast<uint32_t>(val);
        }
    }
    detail::jsonReadValue(j, "enableSetupVisuals", cfg.enableSetupVisuals);
}

void to_json(nlohmann::json& j, DebugConfig const& cfg) {
    j = nlohmann::json{
        {"verboseLog",      cfg.verboseLog     },
        {"enableTestHooks", cfg.enableTestHooks},
    };
}

void from_json(nlohmann::json const& j, DebugConfig& cfg) {
    cfg = DebugConfig{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "verboseLog", cfg.verboseLog);
    detail::jsonReadValue(j, "enableTestHooks", cfg.enableTestHooks);
}

void to_json(nlohmann::json& j, PluginConfig const& cfg) {
    j = nlohmann::json{
        {"schemaVersion", cfg.schemaVersion},
        {"commandPrefix", cfg.commandPrefix},
        {"language",      cfg.language     },
        {"globalLobby",   cfg.globalLobby  },
        {"ui",            cfg.ui           },
        {"lobbyBounds", cfg.lobbyBounds},
        {"lobbyProtectRadius", cfg.lobbyProtectRadius},
        {"arenaPool", {{"dimensionId", cfg.arenaPool.dimensionId}, {"originOffsetX", cfg.arenaPool.originOffsetX},
                       {"originOffsetZ", cfg.arenaPool.originOffsetZ}, {"slotSpacing", cfg.arenaPool.slotSpacing},
                       {"baseY", cfg.arenaPool.baseY}, {"maxSlots", cfg.arenaPool.maxSlots},
                       {"lobbyMinDistance", cfg.arenaPool.lobbyMinDistance}, {"maxTemplateSpan", cfg.arenaPool.maxTemplateSpan},
                       {"cachedReuseTtlSec", cfg.arenaPool.cachedReuseTtl.count()},
                       {"cleanupPolicy", cfg.arenaPool.cleanupPolicy == CleanupPolicy::Immediate ? "immediate" : "cached_reuse"}}},
        {"loadout",       cfg.loadout      },
        {"defaults",      cfg.defaults     },
        {"tacz",          cfg.tacz         },
        {"hologramLib",   cfg.hologramLib  },
        {"debug",         cfg.debug        },
    };
}

void from_json(nlohmann::json const& j, PluginConfig& cfg) {
    cfg = PluginConfig{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "schemaVersion", cfg.schemaVersion);
    detail::jsonReadValue(j, "commandPrefix", cfg.commandPrefix);
    detail::jsonReadValue(j, "language", cfg.language);
    detail::jsonReadValue(j, "globalLobby", cfg.globalLobby);
    detail::jsonReadValue(j, "ui", cfg.ui);
    detail::jsonReadValue(j, "lobbyBounds", cfg.lobbyBounds);
    detail::jsonReadValue(j, "lobbyProtectRadius", cfg.lobbyProtectRadius);
    cfg.lobbyProtectRadius = std::clamp(cfg.lobbyProtectRadius, 1.0f, 512.0f);
    if (auto const it = j.find("arenaPool"); it != j.end() && it->is_object()) {
        auto& pool = cfg.arenaPool;
        detail::jsonReadValue(*it, "dimensionId", pool.dimensionId);
        detail::jsonReadValue(*it, "originOffsetX", pool.originOffsetX);
        detail::jsonReadValue(*it, "originOffsetZ", pool.originOffsetZ);
        detail::jsonReadValue(*it, "slotSpacing", pool.slotSpacing);
        detail::jsonReadValue(*it, "baseY", pool.baseY);
        detail::jsonReadValue(*it, "maxSlots", pool.maxSlots);
        detail::jsonReadValue(*it, "lobbyMinDistance", pool.lobbyMinDistance);
        detail::jsonReadValue(*it, "maxTemplateSpan", pool.maxTemplateSpan);
        int ttl = 240;
        detail::jsonReadValue(*it, "cachedReuseTtlSec", ttl);
        pool.cachedReuseTtl = std::chrono::seconds(std::clamp(ttl, 0, 3600));
        std::string policy;
        detail::jsonReadValue(*it, "cleanupPolicy", policy);
        pool.cleanupPolicy = policy == "immediate" ? CleanupPolicy::Immediate : CleanupPolicy::CachedReuse;
    }
    detail::jsonReadValue(j, "loadout", cfg.loadout);
    detail::jsonReadValue(j, "defaults", cfg.defaults);
    detail::jsonReadValue(j, "tacz", cfg.tacz);
    detail::jsonReadValue(j, "hologramLib", cfg.hologramLib);
    detail::jsonReadValue(j, "debug", cfg.debug);
}

ConfigManager& ConfigManager::getInstance() {
    static ConfigManager instance;
    return instance;
}

void ConfigManager::enforceInvariants(PluginConfig& cfg) noexcept {
    cfg.ui.chestOpenDelayTicks         = std::max(7, cfg.ui.chestOpenDelayTicks);
    cfg.loadout.maxCustomSlotsPerPlayer = std::clamp(cfg.loadout.maxCustomSlotsPerPlayer, 1, 5);
}

bool ConfigManager::load(std::filesystem::path const& path, std::string* outError) {
    mPath = path;
    std::error_code ec;
    if (!std::filesystem::exists(mPath, ec) || ec) {
        mConfig = PluginConfig{};
        enforceInvariants(mConfig);
        return save(outError);
    }

    auto jsonOpt = JsonStorage::readJsonFile(mPath, outError);
    if (!jsonOpt.has_value()) {
        return false;
    }
    if (!jsonOpt->is_object()) {
        if (outError != nullptr) {
            *outError = "Config JSON root must be an object: " + JsonStorage::pathToUtf8(mPath);
        }
        return false;
    }

    PluginConfig loaded = jsonOpt->get<PluginConfig>();
    enforceInvariants(loaded);
    mConfig = std::move(loaded);
    return true;
}

bool ConfigManager::save(std::string* outError) const {
    if (mPath.empty()) {
        if (outError != nullptr) {
            *outError = "Config path is empty; call load(path) before save()";
        }
        return false;
    }
    nlohmann::json j = mConfig;
    return JsonStorage::writeJsonAtomic(mPath, j, outError);
}

bool ConfigManager::reload(std::string* outError) {
    if (mPath.empty()) {
        if (outError != nullptr) {
            *outError = "Config path is empty; call load(path) before reload()";
        }
        return false;
    }
    return load(mPath, outError);
}

PluginConfig const& ConfigManager::get() const noexcept {
    return mConfig;
}

PluginConfig& ConfigManager::mutableConfig() noexcept {
    return mConfig;
}

std::filesystem::path const& ConfigManager::path() const noexcept {
    return mPath;
}

bool ConfigManager::setGlobalLobby(Location const& loc, std::string* outError) {
    auto const previous = mConfig.globalLobby;
    mConfig.globalLobby.configured = true;
    mConfig.globalLobby.spawn      = loc;
    if (mPath.empty() || save(outError)) return true;
    mConfig.globalLobby = previous;
    return false;
}

} // namespace gamemod_tacz
