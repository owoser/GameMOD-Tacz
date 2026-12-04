#pragma once

#include "room/RoomTypes.h"

#include <string>

class Player;

namespace gamemod_tacz {

struct ModeHudInfo;

class HudService {
public:
    static HudService& getInstance();

    void sendTitle(
        Player const&      player,
        std::string const& title,
        std::string const& subtitle = {},
        int                fadeIn   = 5,
        int                stay     = 40,
        int                fadeOut  = 10
    );

    void sendActionBar(Player const& player, std::string const& text);

    void updateWaitingHud(
        Player const&      player,
        RoomConfig const&  room,
        RoomState          state,
        RoomPlayer const&  rp,
        int                playerCount,
        int                readyCount,
        int                redCount,
        int                blueCount,
        int                timerSec,
        int                timerMaxSec,
        std::string const& loadoutName
    );

    void updateInGameHud(
        Player const&      player,
        RoomConfig const&  room,
        RoomPlayer const&  rp,
        int                redScore,
        int                blueScore,
        int                remainingSec,
        std::string const& loadoutName,
        ModeHudInfo const& mode
    );

    void updateEndingHud(
        Player const&      player,
        RoomConfig const&  room,
        TeamId             winner,
        int                redScore,
        int                blueScore,
        std::string const& mvpName,
        int                endingRemainingSec,
        ModeHudInfo const& mode
    );

    void clearPlayerHud(Player const& player);
    void clearPlayerHudByName(std::string const& playerName);

private:
    HudService() = default;
};

} // namespace gamemod_tacz
