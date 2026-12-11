#pragma once

#include "core/Types.h"

#include <functional>

class Player;

namespace gamemod_tacz {

class PlayerStateReconciler {
public:
    // isOp is the caller's OP AND active editing-whitelist decision, not mere command permission.
    // An exempt player retains the editing session and is not issued lobby items.
    static void reconcileOnJoin(
        Player& player, Location const& lobbySpawn, bool isOp, std::function<void(Player&)> equipLobbyCallback
    );
    static void resetPlayerToLobby(Player& player, Location const& lobbySpawn);
    // Call only for an authorized operator outside rooms after the server has entered Creative.
    static void restoreCreativeCapabilities(Player& player);
    static void clearPlayerInventoryAndEffects(Player& player);
};

} // namespace gamemod_tacz
