#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include <fmt/format.h>

class Player;

namespace gamemod_tacz::i18n {

// An explicit langDir (or a mod directory containing resources/lang) comes first.
// Otherwise try the current mod's resources/lang, then the installed plugin path
// and the working-directory resources/lang.
// On failure, retain the previous catalog and default locale.
bool init(std::filesystem::path const& langDir = {}, std::string_view defaultLocale = "zh_CN");

// Returns owned text so translations remain valid across catalog reloads.
std::string tr(std::string_view key, std::string_view locale = {});
std::string playerLocale(Player const& player);
void        setDefaultLocale(std::string_view locale);

// Missing keys are returned literally; invalid formats return the unformatted translation.
std::string vtrf(std::string_view key, std::string_view locale, fmt::format_args args) noexcept;

template <class... Args>
std::string trfLocale(std::string_view key, std::string_view locale, Args&&... args) noexcept {
    try {
        return vtrf(key, locale, fmt::make_format_args(args...));
    } catch (...) {
        // A user-defined fmt argument conversion can throw before vtrf is entered.
        return vtrf(key, locale, {});
    }
}

template <class... Args>
std::string trf(std::string_view key, Args&&... args) noexcept {
    return trfLocale(key, {}, args...);
}

} // namespace gamemod_tacz::i18n
