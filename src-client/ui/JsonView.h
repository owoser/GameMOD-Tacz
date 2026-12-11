#pragma once

#include "net/ClientNetSession.h"

#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace gamemod_tacz::client::ui::data {
inline Json const& field(Json const& source, std::string_view key) {
    static Json const missing;
    auto const it = source.find(key);
    return it == source.end() ? missing : *it;
}
inline Json const& list(Json const& source, std::string_view key) {
    static Json const empty = Json::array();
    auto const& v = source.is_array() ? source : field(source, key);
    return v.is_array() ? v : empty;
}
inline std::string str(Json const& source, std::string_view key, std::string_view fallback = {}) {
    auto const p = field(source, key).get_ptr<std::string const*>();
    return p ? *p : std::string(fallback);
}
inline bool boolean(Json const& source, std::string_view key, bool fallback = false) {
    auto const p = field(source, key).get_ptr<bool const*>();
    return p ? *p : fallback;
}
template <class T = int> T integer(Json const& source, std::string_view key, T fallback = 0) {
    auto const& v = field(source, key);
    if (auto p = v.get_ptr<Json::number_unsigned_t const*>(); p && std::in_range<T>(*p)) return static_cast<T>(*p);
    if (auto p = v.get_ptr<Json::number_integer_t const*>(); p && std::in_range<T>(*p)) return static_cast<T>(*p);
    return fallback;
}
inline float real(Json const& source, std::string_view key, float fallback = 0.0f) {
    auto const& v = field(source, key);
    if (!v.is_number()) return fallback;
    auto n = v.get<float>();
    return std::isfinite(n) ? n : fallback;
}
inline std::string count(Json const& source, std::string_view key) {
    return std::to_string(integer<std::int64_t>(source, key));
}
} // namespace gamemod_tacz::client::ui::data
