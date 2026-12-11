#pragma once

#include <functional>
#include <nlohmann/json_fwd.hpp>
#include <string_view>

class Player;

namespace gamemod_tacz {

[[nodiscard]] bool isOpPlayer(Player const& player);

// Entry owns authorization, mutation dispatch and network synchronization.
// Form callbacks only retain DTOs and re-resolve the authorized player.
class AdminFormMenu {
public:
    struct Callbacks {
        std::function<bool(Player const&)> canOpen;
        std::function<bool(Player&, nlohmann::json const&)> execute;
        std::function<void(Player&)> openNative;
    };

    static void bind(Callbacks callbacks);
    static void clear();
    static void onPlayerDisconnect(Player const& player);
    [[nodiscard]] static bool canOpen(Player const& player);
    [[nodiscard]] static bool openNativePanel(Player& player);
    [[nodiscard]] static bool openAdminFormHub(Player& player);
    [[nodiscard]] static bool openForm(Player& player, std::string_view name, nlohmann::json const& prefill);
};

} // namespace gamemod_tacz
