#include "I18n.h"

#include <array>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <utility>

#include <nlohmann/json.hpp>

#if !defined(GAMEMOD_UNIT_TEST) && __has_include("ll/api/i18n/I18n.h") \
    && __has_include("mc/world/actor/player/Player.h")
#define GAMEMOD_I18N_HAS_LL 1
#include "ll/api/i18n/I18n.h"
#include "ll/api/mod/NativeMod.h"
#include "mc/world/actor/player/Player.h"
#endif

namespace gamemod_tacz::i18n {
namespace {

enum class Locale { ZhCn, EnUs };

constexpr std::array kLocales{Locale::ZhCn, Locale::EnUs};

constexpr std::string_view localeName(Locale locale) {
    return locale == Locale::EnUs ? "en_US" : "zh_CN";
}

constexpr std::size_t localeIndex(Locale locale) { return static_cast<std::size_t>(locale); }

std::optional<Locale> resolveLocale(std::string_view code) {
    // The dictionaries cover two language families. Accept both Bedrock (en_US)
    // and BCP 47 (en-US) spelling, folding unsupported locales to the configured default.
    auto const language = code.substr(0, code.find_first_of("_-"));
    if (language.size() != 2) return std::nullopt;
    auto const lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c; };
    if (lower(language[0]) == 'z' && lower(language[1]) == 'h') return Locale::ZhCn;
    if (lower(language[0]) == 'e' && lower(language[1]) == 'n') return Locale::EnUs;
    return std::nullopt;
}

struct Catalog {
    std::array<nlohmann::json, kLocales.size()> dictionaries;
#ifdef GAMEMOD_I18N_HAS_LL
    ll::i18n::I18n translations;
#endif

    // Keep exact locale membership: LL's get() otherwise falls back internally
    // to English or an arbitrary available entry before we can try our default.
    std::optional<std::string> lookup(std::string_view key, Locale locale) const {
        auto const& dictionary = dictionaries[localeIndex(locale)];
        auto const  match      = dictionary.find(key);
        if (match == dictionary.end() || !match->is_string()) return std::nullopt;
#ifdef GAMEMOD_I18N_HAS_LL
        return std::string(translations.get(key, localeName(locale)));
#else
        return match->get<std::string>();
#endif
    }
};

struct State {
    std::shared_mutex        mutex;
    std::unique_ptr<Catalog> catalog;
    Locale                   defaultLocale = Locale::ZhCn;
};

State& state() {
    static State value;
    return value;
}

std::unique_ptr<Catalog> loadCatalog(std::filesystem::path const& root) try {
    auto catalog = std::make_unique<Catalog>();
    for (auto const locale : kLocales) {
        auto const name = localeName(locale);
        auto&      dict = catalog->dictionaries[localeIndex(locale)];
        std::ifstream input(root / (std::string(name) + ".json"), std::ios::binary);
        if (!input) return nullptr;
        dict = nlohmann::json::parse(input);
        if (!dict.is_object() || dict.empty()) return nullptr;
        for (auto const& [key, value] : dict.items()) {
            if (!value.is_string()) return nullptr;
#ifdef GAMEMOD_I18N_HAS_LL
            catalog->translations.set(name, key, value.get_ref<std::string const&>());
#endif
        }
    }
    return catalog;
} catch (...) {
    return nullptr;
}

std::optional<std::string> lookup(std::string_view key, std::string_view locale) {
    auto& cfg = state();
    std::shared_lock guard(cfg.mutex);
    if (!cfg.catalog) return std::nullopt;
    auto const requested = resolveLocale(locale).value_or(cfg.defaultLocale);
    auto       text      = cfg.catalog->lookup(key, requested);
    if (!text && requested != cfg.defaultLocale) text = cfg.catalog->lookup(key, cfg.defaultLocale);
    return text;
}

} // namespace

bool init(std::filesystem::path const& langDir, std::string_view defaultLocale) try {
    auto catalog = langDir.empty() ? nullptr : loadCatalog(langDir);
    if (!catalog && !langDir.empty()) catalog = loadCatalog(langDir / "resources" / "lang");
#ifdef GAMEMOD_I18N_HAS_LL
    if (!catalog) {
        try {
            if (auto const mod = ll::mod::NativeMod::current()) {
                catalog = loadCatalog(mod->getModDir() / "resources" / "lang");
            }
        } catch (...) {
            // The current native mod may not be registered yet; try relative paths.
        }
    }
#endif
    if (!catalog) catalog = loadCatalog("mods/BedrockOps/resources/lang");
    if (!catalog) catalog = loadCatalog("plugins/BedrockOps/resources/lang");
    if (!catalog) catalog = loadCatalog("resources/lang");
    if (!catalog) return false;

    auto& cfg = state();
    std::unique_lock guard(cfg.mutex);
    cfg.catalog       = std::move(catalog);
    cfg.defaultLocale = resolveLocale(defaultLocale).value_or(Locale::ZhCn);
    return true;
} catch (...) {
    return false;
}

std::string tr(std::string_view key, std::string_view locale) {
    if (auto text = lookup(key, locale)) return std::move(*text);
    return std::string(key);
}

std::string vtrf(std::string_view key, std::string_view locale, fmt::format_args args) noexcept {
    try {
        if (auto text = lookup(key, locale)) {
            try {
                return fmt::vformat(*text, args);
            } catch (...) {
                return std::move(*text);
            }
        }
        return std::string(key);
    } catch (...) {
        // The owning fallback can itself fail only if we cannot allocate a result.
        try {
            return std::string(key);
        } catch (...) {
            return {};
        }
    }
}

std::string playerLocale(Player const& player) {
#ifdef GAMEMOD_I18N_HAS_LL
    try {
        if (auto locale = resolveLocale(player.getLocaleCode())) return std::string(localeName(*locale));
    } catch (...) {
        // Missing or malformed connection metadata is not a translation error.
    }
#else
    (void)player;
#endif
    auto& cfg = state();
    std::shared_lock guard(cfg.mutex);
    return std::string(localeName(cfg.defaultLocale));
}

void setDefaultLocale(std::string_view locale) {
    auto& cfg = state();
    std::unique_lock guard(cfg.mutex);
    cfg.defaultLocale = resolveLocale(locale).value_or(Locale::ZhCn);
}

} // namespace gamemod_tacz::i18n
