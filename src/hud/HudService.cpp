#include "hud/HudService.h"

#include "core/Config.h"
#include "integration/HologramLibFacade.h"
#include "mode/IGameMode.h"

#include "mc/network/packet/SetTitlePacket.h"
#include "mc/network/packet/SetTitlePacketPayload.h"
#include "mc/world/actor/player/Player.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace gamemod_tacz {
namespace {

std::string formatClock(int totalSec) {
    int const clamped = std::max(0, totalSec);
    int const mins    = clamped / 60;
    int const secs    = clamped % 60;
    char      buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    return std::string(buf);
}

std::string formatTeamTag(TeamId team) {
    switch (team) {
    case TeamId::Red:
        return "§c红队";
    case TeamId::Blue:
        return "§9蓝队";
    case TeamId::Spectator:
        return "§7观战";
    case TeamId::None:
        return "§7未选队";
    }
    return "§7未选队";
}

} // namespace

HudService& HudService::getInstance() {
    static HudService instance;
    return instance;
}

void HudService::sendTitle(
    Player const&      player,
    std::string const& title,
    std::string const& subtitle,
    int                fadeIn,
    int                stay,
    int                fadeOut
) {
    SetTitlePacket times(SetTitlePacketPayload::TitleType::Times, "", std::nullopt);
    times.mFadeInTime  = fadeIn;
    times.mStayTime    = stay;
    times.mFadeOutTime = fadeOut;
    times.sendTo(player);

    if (!subtitle.empty()) {
        SetTitlePacket subPkt(SetTitlePacketPayload::TitleType::Subtitle, subtitle, std::nullopt);
        subPkt.sendTo(player);
    }

    SetTitlePacket titlePkt(SetTitlePacketPayload::TitleType::Title, title, std::nullopt);
    titlePkt.sendTo(player);
}

void HudService::sendActionBar(Player const& player, std::string const& text) {
    SetTitlePacket barPkt(SetTitlePacketPayload::TitleType::Actionbar, text, std::nullopt);
    barPkt.sendTo(player);
}

void HudService::updateWaitingHud(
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
) {
    auto const& holoCfg = ConfigManager::getInstance().get().hologramLib;
    auto&       holo    = HologramLibFacade::getInstance();
    if (!holo.isAvailable()) return;

    auto const playerName = player.getRealName();

    if (holoCfg.enableSidebar) {
        std::string const        title = "§6§l⚔ " + room.displayName + " §r§7(" + std::string(toModeShortName(room.mode)) + ")";
        std::vector<std::string> lines;
        lines.reserve(9);
        if (state == RoomState::Waiting) {
            lines.push_back("§7状态: §e等待人数 (" + std::to_string(playerCount) + "/" + std::to_string(room.minPlayers) + ")");
        } else if (state == RoomState::Preparing) {
            lines.push_back("§7超时强开: §e" + formatClock(timerSec));
        } else if (state == RoomState::Countdown) {
            lines.push_back("§7即将开局: §a" + std::to_string(std::max(0, timerSec)) + " 秒");
        }
        lines.push_back("§7----------------");
        lines.push_back("§f房间人数: §a" + std::to_string(playerCount) + "§7/" + std::to_string(room.maxPlayers));
        if (isTeamMode(room.mode)) {
            lines.push_back("§c■ 红队: §f" + std::to_string(redCount) + " §7| §9■ 蓝队: §f" + std::to_string(blueCount));
        }
        lines.push_back("§e已准备: §a" + std::to_string(readyCount) + "§7/" + std::to_string(playerCount));
        lines.push_back("§7----------------");
        if (isTeamMode(room.mode)) lines.push_back("§7你的阵营: " + formatTeamTag(rp.team));
        lines.push_back("§7当前配装: §b" + (loadoutName.empty() ? std::string("未选择") : loadoutName));
        lines.push_back(rp.ready ? "§a✔ 已准备" : "§7✘ 未准备 (手持指南针)");
        (void)holo.setSidebar(playerName, title, lines);
    }

    if (holoCfg.enableBossBar) {
        if (state == RoomState::Waiting) {
            float const pct = room.minPlayers > 0
                                ? std::clamp(static_cast<float>(playerCount) / static_cast<float>(room.minPlayers), 0.0f, 1.0f)
                                : 0.0f;
            (void)holo.upsertBossBar(
                playerName,
                "§f等待更多玩家加入 (" + std::to_string(playerCount) + "/" + std::to_string(room.minPlayers) + ")",
                pct,
                hologramlib::BossBarColor::White
            );
        } else if (state == RoomState::Preparing) {
            float const pct = timerMaxSec > 0
                                ? std::clamp(static_cast<float>(timerSec) / static_cast<float>(timerMaxSec), 0.0f, 1.0f)
                                : 0.0f;
            (void)holo.upsertBossBar(
                playerName,
                "§e等待准备 (" + std::to_string(readyCount) + "/" + std::to_string(playerCount) + ") · 超时强开 " + formatClock(timerSec),
                pct,
                hologramlib::BossBarColor::Yellow
            );
        } else if (state == RoomState::Countdown) {
            float const pct = timerMaxSec > 0
                                ? std::clamp(static_cast<float>(timerSec) / static_cast<float>(timerMaxSec), 0.0f, 1.0f)
                                : 0.0f;
            (void)holo.upsertBossBar(
                playerName,
                "§a战斗即将打响！剩余 " + std::to_string(std::max(0, timerSec)) + " 秒",
                pct,
                hologramlib::BossBarColor::Green
            );
        }
    }
}

void HudService::updateInGameHud(
    Player const&      player,
    RoomConfig const&  room,
    RoomPlayer const&  rp,
    int                redScore,
    int                blueScore,
    int                remainingSec,
    std::string const& loadoutName,
    ModeHudInfo const& mode
) {
    auto const& holoCfg = ConfigManager::getInstance().get().hologramLib;
    auto&       holo    = HologramLibFacade::getInstance();
    if (!holo.isAvailable()) return;

    auto const playerName = player.getRealName();

    if (holoCfg.enableSidebar) {
        std::string const        title = "§6§l⚔ " + room.displayName + " §r§7(" + std::string(toModeShortName(room.mode)) + ")";
        std::vector<std::string> lines;
        lines.reserve(9);
        lines.push_back("§7剩余时间: §f" + formatClock(remainingSec));
        lines.push_back("§7----------------");
        if (isTeamMode(room.mode)) {
            lines.push_back("§c■ 红队: §f" + std::to_string(redScore) + " §7/ " + std::to_string(room.rules.targetScore));
            lines.push_back("§9■ 蓝队: §f" + std::to_string(blueScore) + " §7/ " + std::to_string(room.rules.targetScore));
        } else {
            lines.push_back("§e个人得分: §f" + std::to_string(mode.soloScore) + " §7/ " + std::to_string(room.rules.targetScore)
                + " · 第 " + std::to_string(std::max(1, mode.soloRank)) + " 名");
            if (!mode.soloLeaderName.empty()) lines.push_back("§7领先: §6" + mode.soloLeaderName + " §f" + std::to_string(mode.soloLeaderScore));
        }
        lines.insert(lines.end(), mode.detailLines.begin(), mode.detailLines.end());
        lines.push_back("§7----------------");
        if (isTeamMode(room.mode)) lines.push_back("§7阵营: " + formatTeamTag(rp.team));
        lines.push_back("§e击杀/死亡: §a" + std::to_string(rp.stats.kills) + " §7/ §c" + std::to_string(rp.stats.deaths));
        lines.push_back("§e助攻/连杀: §b" + std::to_string(rp.stats.assists) + " §7/ §6" + std::to_string(rp.stats.streak));
        lines.push_back("§7配装: §b" + (loadoutName.empty() ? std::string("默认") : loadoutName));
        (void)holo.setSidebar(playerName, title, lines);
    }

    if (holoCfg.enableBossBar) {
        bool const teamMode = isTeamMode(room.mode);
        int const leadScore = teamMode ? std::max(redScore, blueScore) : mode.soloLeaderScore;
        float const scoreRatio = room.rules.targetScore > 0
            ? static_cast<float>(leadScore) / static_cast<float>(room.rules.targetScore) : 0.0f;
        float const pct = std::clamp(mode.bossProgress >= 0.0f ? mode.bossProgress : scoreRatio, 0.0f, 1.0f);
        auto color = hologramlib::BossBarColor::White;
        if (teamMode && redScore > blueScore) color = hologramlib::BossBarColor::Red;
        else if (teamMode && blueScore > redScore) color = hologramlib::BossBarColor::Blue;
        auto text = mode.bossText;
        if (text.empty()) {
            text = teamMode
                ? "§c红队 " + std::to_string(redScore) + " §7vs §9" + std::to_string(blueScore) + " 蓝队"
                : "§e个人 " + std::to_string(mode.soloScore) + " §7| §6领先 " + std::to_string(mode.soloLeaderScore);
            text += " §7| §f目标 " + std::to_string(room.rules.targetScore);
        }
        (void)holo.upsertBossBar(playerName, text, pct, color);
    }
}

void HudService::updateEndingHud(
    Player const&      player,
    RoomConfig const&  room,
    TeamId             winner,
    int                redScore,
    int                blueScore,
    std::string const& mvpName,
    int                endingRemainingSec,
    ModeHudInfo const& mode
) {
    auto const& holoCfg = ConfigManager::getInstance().get().hologramLib;
    auto&       holo    = HologramLibFacade::getInstance();
    if (!holo.isAvailable()) return;

    auto const  playerName = player.getRealName();
    std::string winnerStr  = "§e平局";
    auto        barColor   = hologramlib::BossBarColor::Yellow;
    if (mode.aborted) {
        winnerStr = "§7对局中止（不计战绩）";
    } else if (!isTeamMode(room.mode) && !mode.winnerName.empty()) {
        winnerStr = "§6" + mode.winnerName + " 获胜";
    } else if (winner == TeamId::Red) {
        winnerStr = "§c红队胜利";
        barColor  = hologramlib::BossBarColor::Red;
    } else if (winner == TeamId::Blue) {
        winnerStr = "§9蓝队胜利";
        barColor  = hologramlib::BossBarColor::Blue;
    }

    bool const teamMode = isTeamMode(room.mode);
    if (holoCfg.enableSidebar) {
        std::vector<std::string> lines = {
            "§7结果: " + winnerStr,
            teamMode ? "§c红队: §f" + std::to_string(redScore) + " §7| §9蓝队: §f" + std::to_string(blueScore)
                     : "§e最高得分: §f" + std::to_string(mode.soloLeaderScore),
            "§6MVP: §f" + (mvpName.empty() ? std::string("无") : mvpName),
            "§7----------------",
            "§e" + std::to_string(std::max(0, endingRemainingSec)) + " 秒后返回大厅",
        };
        (void)holo.setSidebar(playerName, "§6§l★ 战局结算 · " + room.displayName, lines);
    }

    if (holoCfg.enableBossBar) {
        float const pct = room.rules.endingDurationSec > 0
                            ? std::clamp(
                                  static_cast<float>(endingRemainingSec) / static_cast<float>(room.rules.endingDurationSec),
                                  0.0f,
                                  1.0f
                              )
                            : 0.0f;
        auto const score = teamMode ? std::to_string(redScore) + ":" + std::to_string(blueScore)
                                    : std::to_string(mode.soloLeaderScore) + " 分";
        (void)holo.upsertBossBar(
            playerName,
            winnerStr + " §7(" + score + ") · " + std::to_string(std::max(0, endingRemainingSec)) + "s 后回大厅",
            pct,
            barColor
        );
    }
}

void HudService::clearPlayerHud(Player const& player) { clearPlayerHudByName(player.getRealName()); }

void HudService::clearPlayerHudByName(std::string const& playerName) {
    auto& holo = HologramLibFacade::getInstance();
    if (!holo.isAvailable()) return;
    (void)holo.removeSidebar(playerName);
    holo.removePlayerBossBars(playerName);
}

} // namespace gamemod_tacz
