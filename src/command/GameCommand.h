#pragma once

#include <functional>

class Player;

namespace gamemod_tacz {

struct GameCommandCallbacks {
    std::function<void(Player&)> openMenu;
    std::function<void(Player&)> openLoadout;
    std::function<void(Player&)> openTeam;
};

// Register when starting the mod. Calling again replaces callbacks without duplicating overloads.
void registerGameCommands(GameCommandCallbacks callbacks);
void clearGameCommandCallbacks();

} // namespace gamemod_tacz
