#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gamemod_tacz::pack_detail {

// Match the pinned TaCZ loader's JSON-with-comments subset. Accept an identical
// repeat (present in the bundled M95), but never pick one of two conflicting values.
class PackJsonReader final : public nlohmann::json_sax<nlohmann::json> {
public:
    using Json = nlohmann::json;

    bool null() override { return append(nullptr); }
    bool boolean(bool value) override { return append(value); }
    bool number_integer(number_integer_t value) override { return append(value); }
    bool number_unsigned(number_unsigned_t value) override { return append(value); }
    bool number_float(number_float_t value, string_t const&) override { return append(value); }
    bool string(string_t& value) override { return append(std::move(value)); }
    bool binary(binary_t&) override { return false; }
    bool start_object(std::size_t) override { return push(Json::object()); }
    bool start_array(std::size_t) override { return push(Json::array()); }
    bool end_object() override { return pop(); }
    bool end_array() override { return pop(); }
    bool key(string_t& key) override {
        mFrames.back().key = std::move(key);
        return true;
    }
    bool parse_error(std::size_t, std::string const&, nlohmann::detail::exception const&) override { return false; }

    [[nodiscard]] static std::optional<Json> parse(std::string_view text) {
        PackJsonReader reader;
        if (!Json::sax_parse(text, &reader, Json::input_format_t::json, true, true)) return std::nullopt;
        return std::move(reader.mRoot);
    }

private:
    struct Frame {
        Json value;
        std::string key;
    };

    std::vector<Frame> mFrames;
    Json mRoot;

    bool push(Json value) {
        if (mFrames.size() >= 128) return false;
        mFrames.push_back({std::move(value), {}});
        return true;
    }

    bool pop() {
        auto value = std::move(mFrames.back().value);
        mFrames.pop_back();
        return append(std::move(value));
    }

    bool append(Json value) {
        if (mFrames.empty()) {
            mRoot = std::move(value);
            return true;
        }
        auto& frame = mFrames.back();
        if (frame.value.is_array()) {
            frame.value.push_back(std::move(value));
            return true;
        }
        auto& members = frame.value.get_ref<Json::object_t&>();
        auto const [it, inserted] = members.try_emplace(std::move(frame.key), std::move(value));
        // JSON equality alone would equate an integer and a floating point value.
        return inserted || it->second.dump() == value.dump();
    }
};

} // namespace gamemod_tacz::pack_detail
