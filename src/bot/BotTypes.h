#pragma once

#include "core/Types.h"
#include "room/RoomTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gamemod_tacz {

enum class BotDifficulty : std::uint8_t { Easy = 0, Normal = 1, Hard = 2 };

struct BotTuning {
    int   reactionMinMs;
    int   reactionMaxMs;
    float spreadDeg;
    int   shotIntervalMs;
    int   burstShots;
    int   burstPauseMs;
    int   reloadThreshold;
    float sightDistance;
    float patrolSpeed;
    float aimHeightFraction;
};

[[nodiscard]] constexpr BotTuning defaultBotTuning(BotDifficulty difficulty) noexcept {
    switch (difficulty) {
    case BotDifficulty::Easy: return {550, 800, 6.5f, 300, 2, 550, 0, 22.0f, 0.80f, 0.58f};
    case BotDifficulty::Hard: return {150, 260, 1.4f, 100, 4, 180, 2, 56.0f, 1.15f, 0.86f};
    default:                  return {300, 480, 3.2f, 160, 3, 320, 1, 36.0f, 1.00f, 0.72f};
    }
}

// Construct from admin-approved equipment and room-local locations, never client IDs/NBT.
struct BotSpawnSpec {
    TeamId team = TeamId::None; // None for FFA; use explicit Red/Blue for team modes.
    BotDifficulty difficulty = BotDifficulty::Normal;
    std::optional<BotTuning> tuning;
    Location spawn;
    std::vector<Location> patrolPoints; // Room objectives and/or alternate respawn points.
    std::string gunId;
    int magazineRounds = 0; // 0 fills the magazine using the gateway's effective capacity.
    int spareRounds = 90;
    float effectiveRange = 30.0f;
};

struct BotInfo {
    std::string uuid;
    std::string name;
    TeamId team;
    BotDifficulty difficulty;
    std::int64_t entityId;
};

} // namespace gamemod_tacz
