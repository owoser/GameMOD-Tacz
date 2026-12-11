#include "hud/FpsHudRenderer.h"

#include "integration/ClientTaczGateway.h"
#include "ui/JsonView.h"
#include "ui/UiRenderer.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>

namespace gamemod_tacz::client {
namespace {
using namespace ui;
using namespace std::chrono_literals;

Color teamColor(unsigned team) {
    return team == 1 ? Red : team == 2 ? Blue : White;
}
Color teamColor(Json const& row) {
    auto const team = data::str(row, "team");
    return team == "red" ? Red
           : team == "blue"
               ? Blue
               : teamColor(static_cast<unsigned>(data::integer(row, "team", data::integer(row, "owner"))));
}
Color faded(Color color, float a) {
    color.a *= a;
    return color;
}
std::string_view modeLabel(net::HudMode mode) {
    switch (mode) {
    case net::HudMode::Domination:
        return "阵地争夺 / DOM";
    case net::HudMode::SearchDestroy:
        return "爆破行动 / SND";
    case net::HudMode::FreeForAll:
        return "个人竞技 / FFA";
    default:
        return "团队死斗 / TDM";
    }
}
void drawEnding(UiRenderer& r, HudSnapshot const& state, float y) {
    auto title = data::str(state.objective, "endingTitle");
    if (title.empty()) {
        // An older server may only provide the FFA winner name (no result summary).
        auto const winner = data::str(state.objective, "winnerName");
        title = winner.empty() ? "对局结束" : winner + " 获胜";
    }
    auto const reason = data::str(state.objective, "endingReason");
    auto const team = data::str(state.objective, "winnerTeam");
    auto const tint = team == "red" ? Red : team == "blue" ? Blue : Amber;
    auto const width = std::min(460.f, r.width - 16.f);
    if (width <= 0.f) return;
    Rect const result{(r.width - width) * .5f, y, width, reason.empty() ? 23.f : 43.f};
    r.drawPanel(result, tint);
    r.text({result.x + 8.f, y + 2.f, result.w - 16.f, 19.f}, title, tint, 1.5f, Align::Center);
    if (!reason.empty()) {
        Rect const badge{result.x + 5.f, y + 23.f, result.w - 10.f, 15.f};
        r.fill(badge, Back);
        r.fill({badge.x, badge.y, 1.f, badge.h}, tint);
        r.text(badge.inset(3.f), reason, White, 1.f, Align::Center);
    }
}
void drawTop(UiRenderer& r, HudSnapshot const& state, ClientClock::time_point now) {
    float const x = r.width * .5f - 104;
    r.drawPanel({x, 7, 208, 33});
    int secs = std::clamp(state.timeRemainingSec, 0, 86400);
    if (state.phase == net::HudPhase::InGame && state.received != ClientClock::time_point{}) {
        auto const elapsed =
            static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - state.received).count());
        secs = std::max(0, secs - std::max(0, elapsed));
    }
    r.text({x + 67, 8, 74, 14}, std::format("{:02}:{:02}", secs / 60, secs % 60), Amber, 1.12f, Align::Center);
    r.text({x + 59, 23, 90, 12}, modeLabel(state.mode), Muted, .72f, Align::Center);
    r.icon({x + 7, 13, 17, 17}, "team_red_crest.png", Red, "R");
    r.icon({x + 185, 13, 17, 17}, "team_blue_crest.png", Blue, "B");
    r.text({x + 24, 9, 36, 21}, std::to_string(state.redScore), Red, 1.3f, Align::Center);
    r.text({x + 148, 9, 36, 21}, std::to_string(state.blueScore), Blue, 1.3f, Align::Center);
    if (state.targetScore > 0) {
        r.drawProgressBar({x + 5, 34, 55, 2}, static_cast<float>(state.redScore) / state.targetScore, Red);
        r.drawProgressBar({x + 148, 34, 55, 2}, static_cast<float>(state.blueScore) / state.targetScore, Blue);
    }
    float y = 43;
    if (state.phase == net::HudPhase::MatchEnd) {
        drawEnding(r, state, y);
        return;
    }
    if (state.mode == net::HudMode::Domination) {
        auto const& canonical = data::list(state.objective, "zones");
        auto const& zones = canonical.empty() ? data::list(state.objective, "points") : canonical;
        for (std::size_t i = 0; i < 3; ++i) {
            auto const label = std::string(1, static_cast<char>('A' + i));
            auto const at = std::ranges::find_if(zones, [&](Json const& zone) {
                auto const id = data::str(zone, "id", data::str(zone, "name"));
                return id == label || (id.starts_with("capture_") && id.back() == static_cast<char>('a' + i));
            });
            auto const& zone = at != zones.end() ? *at : data::field(state.objective, label);
            Rect cell{x + 4 + i * 68, y, 64, 15};
            auto const tint = teamColor(zone);
            auto const contested = data::boolean(zone, "contested");
            r.drawBadge(cell, contested ? label + "  争夺中" : label, contested ? Amber : tint);
            r.drawProgressBar({cell.x, cell.y + 13, cell.w, 2}, data::real(zone, "progress"), tint);
        }
        y += 18;
    } else if (state.mode == net::HudMode::SearchDestroy) {
        auto const label =
            data::str(state.objective, "label",
                      data::boolean(state.objective, "bombPlanted")
                          ? "炸弹已安放 · " + data::str(state.objective, "bombSite")
                          : std::format("爆破目标  /  回合 {}", data::integer(state.objective, "roundNumber", 1)));
        r.drawBadge({x + 25, y, 158, 14}, label, Amber);
        r.icon({x + 28, y, 14, 14}, "hud_bomb_plant.png", Amber, "!");
        r.drawProgressBar({x + 26, y + 13, 156, 2}, data::real(state.objective, "progress"), Amber);
        y += 18;
    } else if (state.mode == net::HudMode::FreeForAll) {
        auto const rank = data::integer(state.objective, "rank"), total = data::integer(state.objective, "total");
        auto const fallback = data::field(state.objective, "selfScore").is_number_integer()
                                  ? std::format("个人 {}  /  领先 {}", data::integer(state.objective, "selfScore"),
                                                data::integer(state.objective, "leaderScore"))
                                  : std::string("自由交战");
        r.drawBadge({x + 44, y, 120, 15}, rank > 0 ? std::format("排名 {} / {}", rank, total) : fallback, Cyan);
        y += 18;
    }
    if (state.spectator || state.phase == net::HudPhase::Spectating) {
        r.drawBadge({x + 50, y, 108, 14}, "观战模式", Amber);
        r.icon({x + 52, y, 14, 14}, "hud_spectate.png", Amber, "O");
    } else if (state.phase == net::HudPhase::Countdown || state.phase == net::HudPhase::RoundEnd) {
        r.drawBadge({x + 50, y, 108, 14}, state.phase == net::HudPhase::Countdown ? "部署中" : "回合结束", Amber);
    }
}
void drawFeed(UiRenderer& r, ClientSnapshot const& s, ClientClock::time_point now) {
    float y = 49;
    auto const w = std::min(187.f, r.width * .33f), x = r.width - w - 7;
    for (auto const& item : s.feed) {
        auto t = std::chrono::duration<float>(now - item.received).count();
        if (t >= 5) continue;
        auto a = std::clamp(5.f - t, 0.f, 1.f);
        r.fill({x, y, w, 15}, faded(Back, .86f * a));
        auto const nameWidth = (w - 49) * .5f;
        r.text({x + 3, y, nameWidth, 15}, (item.killerBot ? "[BOT] " : "") + item.killer,
               faded(teamColor(item.killerTeam), a), .74f, Align::Right);
        auto const iconX = x + nameWidth + 4;
        r.icon({iconX, y - 1, 23, 17}, ClientTaczGateway::getInstance().classifyWeaponIcon(item.gunId),
               faded(White, a), "x");
        if (item.headshot)
            r.icon({iconX + 21, y, 13, 15}, "kill_headshot.png", faded(Amber, a), "H");
        else if (item.wallbang)
            r.icon({iconX + 21, y, 13, 15}, "kill_wallbang.png", faded(Amber, a), "W");
        r.text({iconX + 36, y, nameWidth, 15}, (item.victimBot ? "[BOT] " : "") + item.victim,
               faded(teamColor(item.victimTeam), a), .74f);
        y += 17;
    }
}
void drawScoreboard(UiRenderer& r, ScoreboardSnapshot const& scoreboard) {
    if (scoreboard.roomCode.empty() && scoreboard.rows.empty()) return;
    float const w = std::min(590.f, r.width - 24), h = std::min(335.f, r.height - 26), x = (r.width - w) * .5f,
                y = (r.height - h) * .5f;
    if (w < 175 || h < 105) return;
    r.fill({0, 0, r.width, r.height}, {0, 0, 0, .44f});
    r.fill({x, y, w, h}, {.07f, .09f, .11f, .91f});
    r.fill({x, y, w, 2}, Cyan);
    r.icon({x + 7, y + 7, 16, 16}, "hud_leaderboard.png", Cyan, "=");
    r.text({x + 29, y + 5, w - 156, 19}, scoreboard.roomName + "  #" + scoreboard.roomCode, White, 1.15f);
    r.drawBadge({x + w - 117, y + 7, 110, 15}, scoreboard.ranked ? "排位战 / RANKED" : "非排位 / CASUAL",
                scoreboard.ranked ? Amber : Muted);
    auto rows = scoreboard.rows;
    std::ranges::stable_sort(rows, [](auto const& a, auto const& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.kills != b.kills) return a.kills > b.kills;
        return a.deaths < b.deaths;
    });
    bool const ffa = scoreboard.mode == net::HudMode::FreeForAll;
    auto table = [&](Rect t, std::string_view title, Color tint, unsigned team) {
        bool const narrow = t.w < 190.f;
        auto const nameW = t.w * (narrow ? .32f : .42f);
        auto const cell = (t.w - nameW) / 6;
        r.fill({t.x, t.y, t.w, 13}, tint);
        r.text({t.x + 3, t.y, t.w - 6, 13}, title, Back);
        constexpr float rowH = 12.f;
        bool const showColumns = t.h >= 27.f + rowH;
        if (showColumns) {
            r.text({t.x + 3, t.y + 14, nameW - 3, rowH}, "干员", Muted);
            constexpr std::string_view cols[]{"击杀", "死亡", "助攻", "爆头", "得分", "Ping"};
            constexpr std::string_view shortCols[]{"杀", "死", "助", "头", "分", "延"};
            for (int i = 0; i < 6; ++i)
                r.text({t.x + nameW + static_cast<float>(i) * cell, t.y + 14, cell, rowH},
                       (narrow ? shortCols : cols)[i], Muted, 1.f, Align::Center);
        }
        auto inGroup = [=](auto const& row) {
            return ffa || (team == 3 ? (row.team != 1 && row.team != 2) : row.team == team);
        };
        auto const rowCount = std::ranges::count_if(rows, inGroup);
        float const headerH = showColumns ? 27.f : 14.f;
        auto const capacity = static_cast<decltype(rowCount)>(std::max(0.f, (t.h - headerH) / rowH));
        // Reserve one whole line for the overflow hint before drawing any rows.
        auto const visible = rowCount <= capacity ? rowCount : std::max(decltype(capacity){}, capacity - 1);
        float rowY = t.y + headerH;
        unsigned index = 0;
        for (auto const& row : rows) {
            if (index >= static_cast<unsigned>(visible)) break;
            if (!inGroup(row)) continue;
            r.fill({t.x, rowY, t.w, rowH - 1},
                   row.isSelf ? Color{.13f, .25f, .25f, .9f} : faded(index % 2 ? Back : Card, .7f));
            auto const label = (ffa ? std::to_string(index + 1) + " " : std::string{}) + (row.isHost ? "★ " : "") +
                               (row.isBot ? "[BOT] " : "") + row.name;
            r.text({t.x + 3, rowY, nameW - 5, rowH}, label, row.alive ? White : Muted);
            int const values[]{row.kills, row.deaths, row.assists, row.headshots, row.score};
            for (int i = 0; i < 5; ++i)
                r.text({t.x + nameW + static_cast<float>(i) * cell, rowY, cell, rowH}, std::to_string(values[i]),
                       White, 1.f, Align::Center);
            int const ping = !row.isBot && row.pingMs > 0 ? row.pingMs : -1;
            auto const px = t.x + t.w - cell;
            float const iconW = cell >= 31.f ? 12.f : 0.f;
            if (iconW > 0.f) r.icon({px, rowY, iconW, rowH}, pingIcon(ping), pingColor(ping));
            r.text({px + iconW, rowY, cell - iconW, rowH}, ping >= 0 ? std::to_string(ping) : "—", pingColor(ping),
                   1.f, Align::Center);
            rowY += rowH;
            ++index;
        }
        if (auto const hidden = rowCount - visible; hidden > 0 && capacity > 0)
            r.text({t.x + 3, rowY, t.w - 5, rowH}, std::format("… +{}", hidden), Muted);
    };
    auto const tH = h - 43;
    if (ffa)
        table({x + 7, y + 30, w - 14, tH}, "自由交战  /  积分排名", Cyan, 0);
    else {
        auto const tw = (w - 20) * .5f;
        bool const spectators =
            std::ranges::any_of(rows, [](auto const& row) { return row.team != 1 && row.team != 2; });
        float const spectatorH = spectators ? std::clamp(tH * .27f, 36.f, 66.f) : 0.f;
        float const teamH = tH - spectatorH;
        table({x + 7, y + 30, tw, teamH}, "红队 / RED", Red, 1);
        table({x + 13 + tw, y + 30, tw, teamH}, "蓝队 / BLUE", Blue, 2);
        if (spectators) table({x + 7, y + 30 + teamH, w - 14, spectatorH}, "观战 / 未分队", Muted, 3);
    }
}
} // namespace

void FpsHudRenderer::reset() {
    mLastFrame = {};
    mFps = 0;
}
void FpsHudRenderer::drawInspect(ui::UiRenderer& r, std::string_view gunName, bool allowModify) const {
    constexpr float y = 8.f, h = 22.f;
    auto const w = std::min(r.width - 12.f, 472.f);
    auto const x = (r.width - w) * .5f;
    r.fill({x, y, w, h}, {.26f, .52f, .54f, .75f});
    r.fill({x + 1, y + 1, w - 2, h - 2}, {.05f, .08f, .09f, .82f});
    bool const wide = w >= 420.f;
    bool const narrow = w < 220.f;
    auto const keys = wide ? (allowModify ? "· [Z] 3D 改枪  ·  [G] 返回枪匠台  ·  [ESC] 结束检视"
                                         : "· [G] 返回枪匠台  ·  [ESC] 结束检视")
                           : narrow ? (allowModify ? "[Z]  [G]  [ESC]" : "[G]  [ESC]")
                                    : (allowModify ? "[Z] 改枪  [G] 返回  [ESC] 结束" : "[G] 返回  [ESC] 结束");
    // An unusually long pack name may be shortened, but not the exit controls.
    auto const keyW = wide ? (allowModify ? 286.f : 202.f)
                          : narrow ? (allowModify ? 84.f : 64.f) : (allowModify ? 169.f : 117.f);
    auto const leftW = w - keyW - 10.f;
    r.text({x + 5, y, leftW, h}, std::format("{}{}", wide ? "3D 检视中：" : "检视：", gunName), White);
    r.text({x + leftW + 5, y, keyW, h}, keys, Cyan, 1.f, Align::Right);
}
void FpsHudRenderer::draw(ui::UiRenderer& r, ClientSnapshot const& s, HudPreferences const& p, bool modal,
                          bool scoreboardHeld) {
    auto const now = ClientClock::now();
    auto const dt = std::chrono::duration<float>(now - mLastFrame).count();
    mLastFrame = now;
    if (dt > .001f && dt < .5f) {
        auto const fps = 1.f / dt;
        mFps = mFps > 0 ? std::lerp(mFps, fps, .10f) : fps;
    }
    if (!s.accepted || !s.hudActive || (modal && !p.overlayWithModal)) return;
    if (p.showPing) {
        constexpr float margin = 6.f, cardW = 183.f, cardH = 16.f;
        constexpr float pingX = 19.f, pingW = 63.f, statsX = pingX + pingW + 4.f, rightPad = 3.f;
        auto const x = p.pingRight ? r.width - cardW - margin : margin;
        auto const tint = pingColor(s.pingMs);
        r.fill({x, margin, cardW, cardH}, {.033f, .047f, .055f, .89f});
        r.icon({x + 3, margin + 1, 14, 14}, pingIcon(s.pingMs), tint, "|");
        r.text({x + pingX, margin, pingW, cardH}, s.pingMs >= 0 ? std::format("Ping {}ms", s.pingMs) : "Ping —", tint);
        r.text({x + statsX, margin, cardW - statsX - rightPad, cardH},
               std::format("Δ{}ms / {} FPS", s.jitterMs, static_cast<int>(std::round(mFps))), Muted);
    }
    if (s.hud.phase < net::HudPhase::Countdown) return;
    drawTop(r, s.hud, now);
    bool const showCombatFeedback = s.hud.phase != net::HudPhase::MatchEnd;
    if (showCombatFeedback) drawFeed(r, s, now);
    if (showCombatFeedback && s.hit.received != ClientClock::time_point{}) {
        auto const fade = 1.f - std::chrono::duration<float, std::milli>(now - s.hit.received).count() / 150.f;
        if (fade > 0.f) {
            auto const name = s.hit.kill       ? "hitmarker_kill.png"
                              : s.hit.headshot ? "hitmarker_headshot.png"
                                               : "hitmarker_normal.png";
            auto const tint = s.hit.kill ? Color{.94f, .15f, .15f} : s.hit.headshot ? Amber : White;
            r.icon({r.width * .5f - 12, r.height * .5f - 12, 24, 24}, name, faded(tint, std::clamp(fade, 0.f, 1.f)),
                   "×");
        }
    }
    if (scoreboardHeld && !modal) drawScoreboard(r, s.scoreboard);
}
} // namespace gamemod_tacz::client
