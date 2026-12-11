#include "bot/BotManager.h"

#include "integration/TaczGateway.h"
#include "ll/api/service/Bedrock.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/server/SimulatedPlayer.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/phys/HitResult.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <gsl/util>
#include <numbers>
#include <utility>

namespace gamemod_tacz {
namespace {

constexpr std::size_t kMaxBotsPerRoom = 32;
constexpr std::size_t kMaxBots = 128;
constexpr std::size_t kMaxHumanTargetsPerRoom = 64;
constexpr std::size_t kMaxPatrolPoints = 64;
constexpr int kMaxUpdatesPerTick = 12;
constexpr int kMaxRaysPerTick = 16;
constexpr std::size_t kRankedTargets = 4;
constexpr std::uint64_t kSenseInterval = 5;
constexpr std::uint64_t kMoveInterval = 5;
constexpr std::uint64_t kReloadRetry = 12;

std::uint64_t msToTicks(int ms) { return (static_cast<std::uint64_t>(ms) + 49) / 50; }
Vec3 positionOf(Location const& loc) { return {loc.x, loc.y, loc.z}; }

bool finite(Location const& loc) {
    return std::isfinite(loc.x) && std::isfinite(loc.y) && std::isfinite(loc.z)
        && std::isfinite(loc.yaw) && std::isfinite(loc.pitch);
}

bool playable(TeamId team) { return team == TeamId::Red || team == TeamId::Blue || team == TeamId::None; }

bool opposing(TeamId bot, TeamId other) {
    return bot == TeamId::None ? other == TeamId::None
                              : (other == TeamId::Red || other == TeamId::Blue) && bot != other;
}

bool valid(BotTuning const& t) {
    return t.reactionMinMs >= 0 && t.reactionMaxMs >= t.reactionMinMs && t.reactionMaxMs <= 5000
        && t.spreadDeg >= 0.0f && t.spreadDeg <= 45.0f && t.shotIntervalMs >= 50 && t.shotIntervalMs <= 5000
        && t.burstShots >= 1 && t.burstShots <= 32 && t.burstPauseMs >= 0 && t.burstPauseMs <= 5000
        && t.reloadThreshold >= 0 && t.sightDistance > 0.0f && t.sightDistance <= 96.0f
        && t.patrolSpeed > 0.0f && t.patrolSpeed <= 2.0f
        && t.aimHeightFraction >= 0.1f && t.aimHeightFraction <= 0.9f;
}

Vec3 aimPoint(Player const& player, float fraction) {
    auto const& box = player.getAABB();
    return {(box.min.x + box.max.x) * 0.5f, std::lerp(box.min.y, box.max.y, fraction), (box.min.z + box.max.z) * 0.5f};
}

bool clearShot(SimulatedPlayer& sim, Vec3 const& eye, Vec3 const& point, int& rays) {
    if (rays <= 0) return false;
    --rays;
    // Fail closed on unloaded chunks instead of interpreting an incomplete ray as a clear shot.
    auto const& source = sim.getDimensionBlockSourceConst();
    AABB const sweep{
        {std::min(eye.x, point.x), std::min(eye.y, point.y), std::min(eye.z, point.z)},
        {std::max(eye.x, point.x), std::max(eye.y, point.y), std::max(eye.z, point.z)},
    };
    if (!source.hasChunksAt(sweep, true)) return false;
    auto const steps = static_cast<int>(std::ceil(std::abs(point.x - eye.x) + std::abs(point.y - eye.y)
        + std::abs(point.z - eye.z))) + 2;
    static std::function<bool(BlockSource const&, Block const&, bool)> const checkAll = [](auto&&...) { return true; };
    return source.clip(eye, point, false, ShapeType::Collision, steps, false, false, &sim, checkAll, false).mType
        == HitResultType::NoHit;
}

} // namespace

BotManager& BotManager::getInstance() {
    static BotManager instance;
    return instance;
}

BotManager::EntityKey BotManager::keyOf(Actor const& actor) {
    return {actor.getOrCreateUniqueID().rawID, actor.getRuntimeID().rawID};
}

Player* BotManager::resolvePlayer(Level& level, EntityKey const& key) {
    auto* player = level.getPlayer(ActorUniqueID{key.id});
    return player && player->getRuntimeID().rawID == key.runtimeId ? player : nullptr;
}

SimulatedPlayer* BotManager::resolveBot(Level& level, EntityKey const& key) {
    if (auto* player = resolvePlayer(level, key); player && player->isSimulatedPlayer()) {
        return SimulatedPlayer::tryGetFromEntity(player->getEntityContext(), false);
    }
    return nullptr;
}

std::vector<BotInfo> BotManager::spawnBotsForRoom(std::string_view roomId, std::span<BotSpawnSpec const> specs) {
    std::vector<BotInfo> spawned;
    auto const level = ll::service::getLevel();
    if (mDespawningAll || mSpawning || roomId.empty() || !level || !TaczGateway::isTaczLoaded()) return spawned;
    // Copy before creating actors: synchronous join/leave events can modify membership.
    std::string const roomKey(roomId);
    auto const limit = std::min({specs.size(), kMaxBotsPerRoom - countRoomBots(roomKey), kMaxBots - mBots.size()});
    spawned.reserve(limit);
    mSpawning = true;
    auto const resetSpawning = gsl::finally([&] { mSpawning = false; });
    for (auto const& spec : specs.first(limit)) {
        auto tuning = spec.tuning.value_or(defaultBotTuning(spec.difficulty));
        if (!playable(spec.team) || !finite(spec.spawn) || !valid(tuning) || spec.gunId.empty()
            || spec.magazineRounds < 0 || spec.spareRounds < 0 || !std::isfinite(spec.effectiveRange)
            || spec.effectiveRange <= 0.0f) continue;
        auto gun = TaczGateway::buildGunStack(spec.gunId, 0, true);
        if (gun.isNull() || !TaczGateway::isGunItem(gun)) continue;
        int const capacity = TaczGateway::queryEffectiveMaxAmmo(gun);
        if (capacity <= 0) continue;
        int const rounds = spec.magazineRounds == 0 ? capacity : std::min(spec.magazineRounds, capacity);
        TaczGateway::setCurrentAmmoCount(gun, rounds);
        TaczGateway::setAttachmentLock(gun, true);
        tuning.reloadThreshold = std::min(tuning.reloadThreshold, capacity - 1);

        std::vector<ItemStack> reserves;
        if (spec.spareRounds > 0) {
            auto const ammoId = TaczGateway::resolveGunAmmoId(spec.gunId);
            int const boxCapacity = std::clamp(TaczGateway::resolveAmmoMaxStackSize(ammoId), 0, 255) * 3;
            if (boxCapacity == 0 || spec.spareRounds > boxCapacity * 8) continue;
            for (int left = spec.spareRounds; left > 0;) {
                int const count = std::min(left, boxCapacity);
                auto box = TaczGateway::buildAmmoBoxStack(ammoId, count, 2);
                if (box.isNull()) break;
                reserves.push_back(std::move(box));
                left -= count;
            }
            if (reserves.empty() || reserves.size() != static_cast<std::size_t>((spec.spareRounds + boxCapacity - 1) / boxCapacity)) continue;
        }

        auto name = "BedrockOpsBot" + std::to_string(++mNameSequence);
        if (level->getPlayer(name)) continue;
        auto sim = SimulatedPlayer::create(
            name, positionOf(spec.spawn), DimensionType{spec.spawn.dimension}, Vec2{spec.spawn.pitch, spec.spawn.yaw}
        );
        if (!sim) continue;
        bool owned = false;
        auto const disconnectOnFailure = gsl::finally([&] { if (!owned) sim->simulateDisconnect(); });
        auto const key = keyOf(*sim);
        auto const uuid = sim->getUuid().asString();
        if (sim->getUuid() == mce::UUID{} || mBots.contains(uuid)) continue;

        sim->setPlayerGameType(GameType::Adventure);
        if (!sim->simulateSetItem(gun, true, 0)) continue;
        bool given = true;
        for (std::size_t i = 0; i < reserves.size(); ++i) {
            if (!sim->simulateSetItem(reserves[i], false, static_cast<int>(i) + 1)) {
                given = false;
                break;
            }
        }
        if (!given) continue;
        TaczGateway::botInitialData(*sim);
        TaczGateway::botDraw(*sim);

        std::vector<Location> patrol{spec.spawn};
        for (auto const& point : spec.patrolPoints) {
            if (patrol.size() == kMaxPatrolPoints) break;
            if (point.dimension == spec.spawn.dimension && finite(point) && point != spec.spawn) patrol.push_back(point);
        }
        std::shuffle(patrol.begin(), patrol.end(), mRandom);
        BotInfo info{uuid, sim->getRealName(), spec.team, spec.difficulty, key.id};
        State state{
            .info = info,
            .key = key,
            .roomId = roomKey,
            .tuning = tuning,
            .dimension = spec.spawn.dimension,
            .effectiveRange = std::min(spec.effectiveRange, tuning.sightDistance),
            .patrolPoints = std::move(patrol),
        };
        mSchedule.push_back(uuid);
        auto const slot = std::prev(mSchedule.end());
        auto const rollbackSchedule = gsl::finally([&] { if (!owned) mSchedule.erase(slot); });
        mBots.emplace(uuid, Entry{std::move(state), slot});
        auto const rollbackIndex = gsl::finally([&] { if (!owned) mBots.erase(uuid); });
        mRooms[roomKey].bots.push_back(uuid);
        owned = true;
        spawned.push_back(std::move(info));
    }
    return spawned;
}

void BotManager::removeBot(std::string const& uuid, Level* level, bool disconnect) {
    auto const it = mBots.find(uuid);
    if (it == mBots.end()) return;
    auto const key = it->second.state.key;
    if (auto room = mRooms.find(it->second.state.roomId); room != mRooms.end()) {
        std::erase(room->second.bots, uuid);
    }
    mSchedule.erase(it->second.slot);
    mBots.erase(it);
    // Retire bookkeeping before the synchronous player disconnect event fires.
    if (level && disconnect) {
        if (auto* sim = resolveBot(*level, key)) sim->simulateDisconnect();
    }
}

bool BotManager::despawnOneBotForRealPlayer(std::string_view roomId, TeamId preferredTeam) {
    auto const room = mRooms.find(std::string(roomId));
    if (room == mRooms.end() || room->second.bots.empty()) return false;
    auto const& bots = room->second.bots;
    auto selected = std::ranges::find_if(bots, [&](std::string const& uuid) {
        return mBots.at(uuid).state.info.team == preferredTeam;
    });
    if (selected == bots.end()) {
        // Fallback: take a bot from the larger side (humans + bots).
        int red = 0;
        int blue = 0;
        auto tally = [&](TeamId team) { red += team == TeamId::Red; blue += team == TeamId::Blue; };
        for (auto const& member : room->second.liveHumans) tally(member.team);
        for (auto const& uuid : bots) tally(mBots.at(uuid).state.info.team);
        auto const larger = red >= blue ? TeamId::Red : TeamId::Blue;
        selected = std::ranges::find_if(bots, [&](std::string const& uuid) { return mBots.at(uuid).state.info.team == larger; });
        if (selected == bots.end()) selected = bots.begin();
    }
    std::string const uuid = *selected;
    auto const level = ll::service::getLevel();
    removeBot(uuid, level ? &*level : nullptr, true);
    return true;
}

void BotManager::despawnRoomBots(std::string_view roomId) {
    auto const room = mRooms.find(std::string(roomId));
    if (room == mRooms.end()) return;
    auto bots = std::move(room->second.bots);
    mRooms.erase(room);
    auto const level = ll::service::getLevel();
    for (auto const& uuid : bots) removeBot(uuid, level ? &*level : nullptr, true);
}

void BotManager::despawnAllBots() {
    if (mDespawningAll) return;
    mDespawningAll = true;
    auto const done = gsl::finally([&] { mDespawningAll = false; });
    auto const level = ll::service::getLevel();
    while (!mSchedule.empty()) {
        std::string uuid = mSchedule.front();
        removeBot(uuid, level ? &*level : nullptr, true);
    }
    mRooms.clear();
    mLastTick.reset();
}

void BotManager::onRoomRosterChanged(
    std::string_view roomId, std::size_t humanCount, std::span<BotHumanCombatant const> liveCombatants, bool combatEnabled
) {
    if (roomId.empty() || mDespawningAll) return;
    if (humanCount == 0) {
        despawnRoomBots(roomId);
        return;
    }
    auto const level = ll::service::getLevel();
    if (!level) return;
    auto& room = mRooms[std::string(roomId)];
    room.combatEnabled = combatEnabled;
    room.liveHumans.clear();
    for (auto const& member : liveCombatants) {
        if (room.liveHumans.size() == kMaxHumanTargetsPerRoom) break;
        if (!member.player || &member.player->getLevel() != &*level || member.player->isSimulatedPlayer()
            || !playable(member.team)) continue;
        auto const key = keyOf(*member.player);
        if (std::ranges::none_of(room.liveHumans, [&](Member const& other) { return other.key == key; })) {
            room.liveHumans.push_back({key, member.team});
        }
    }
    // Invalidate cached assignments immediately on team or live status changes.
    for (auto const& uuid : room.bots) {
        auto& state = mBots.at(uuid).state;
        state.nextSenseTick = 0;
        if (!combatEnabled) {
            if (auto* sim = resolveBot(*level, state.key)) idle(*sim, state);
        } else if (state.target) {
            bool const stillEnemyHuman = std::ranges::any_of(room.liveHumans, [&](Member const& member) {
                return member.key == *state.target && opposing(state.info.team, member.team);
            });
            bool const stillEnemyBot = std::ranges::any_of(room.bots, [&](std::string const& peerUuid) {
                auto const& peer = mBots.at(peerUuid).state;
                return peer.key == *state.target && peer.enabled && opposing(state.info.team, peer.info.team);
            });
            if (!stillEnemyHuman && !stillEnemyBot) {
                if (auto* sim = resolveBot(*level, state.key)) idle(*sim, state);
                else state.target.reset();
            }
        }
    }
}

bool BotManager::setBotCombatEnabled(std::string_view uuid, bool enabled) {
    auto const it = mBots.find(std::string(uuid));
    if (it == mBots.end()) return false;
    auto& bot = it->second.state;
    bot.enabled = enabled;
    bot.nextSenseTick = 0;
    if (!enabled) {
        if (auto const level = ll::service::getLevel()) {
            if (auto* sim = resolveBot(*level, bot.key)) idle(*sim, bot);
            for (auto const& peerUuid : mRooms.at(bot.roomId).bots) {
                auto& peer = mBots.at(peerUuid).state;
                if (peer.target != bot.key) continue;
                peer.nextSenseTick = 0;
                if (auto* sim = resolveBot(*level, peer.key)) idle(*sim, peer);
                else peer.target.reset();
            }
        }
    }
    return true;
}

void BotManager::idle(SimulatedPlayer& sim, State& bot) {
    bot.target.reset();
    bot.shotsInBurst = 0;
    if (std::exchange(bot.moving, false)) sim.simulateStopMoving();
    if (std::exchange(bot.aiming, false)) TaczGateway::botAim(sim, false);
}

void BotManager::updateBot(Level& level, SimulatedPlayer& sim, State& bot, RoomState const& room, std::uint64_t tick, int& rays) {
    if (!room.combatEnabled || !bot.enabled || !sim.isAlive() || !sim.isInWorld() || !sim.hasDimension()
        || static_cast<int>(sim.getDimensionId()) != bot.dimension) {
        idle(sim, bot);
        return;
    }

    auto const eye = sim.getEyePos();
    float const sightSq = bot.tuning.sightDistance * bot.tuning.sightDistance;
    auto eligible = [&](EntityKey const& key) -> Player* {
        if (key == bot.key) return nullptr;
        auto* player = resolvePlayer(level, key);
        if (!player || !player->isAlive() || !player->isInWorld() || !player->hasDimension() || player->isSpectator()
            || player->getDimensionId() != sim.getDimensionId()) return nullptr;
        auto const delta = aimPoint(*player, bot.tuning.aimHeightFraction) - eye;
        return delta.x * delta.x + delta.y * delta.y + delta.z * delta.z <= sightSq ? player : nullptr;
    };
    if (tick >= bot.nextSenseTick && rays > 0) {
        bot.nextSenseTick = tick + kSenseInterval;
        struct Candidate { float distance; Player* player; EntityKey key; };
        std::array<Candidate, kRankedTargets> ranked{};
        std::size_t used = 0;
        auto consider = [&](EntityKey const& key, TeamId team) {
            if (!opposing(bot.info.team, team)) return;
            auto* player = eligible(key);
            if (!player) return;
            float const distance = sim.distanceToSqr(*player);
            std::size_t at = 0;
            while (at < used && ranked[at].distance <= distance) ++at;
            if (at == ranked.size()) return;
            used = std::min(used + 1, ranked.size());
            for (std::size_t i = used - 1; i > at; --i) ranked[i] = ranked[i - 1];
            ranked[at] = {distance, player, key};
        };
        for (auto const& member : room.liveHumans) consider(member.key, member.team);
        for (auto const& uuid : room.bots) {
            auto const& peer = mBots.at(uuid).state;
            if (peer.enabled) consider(peer.key, peer.info.team);
        }

        std::optional<EntityKey> visible;
        for (std::size_t i = 0; i < used && rays > 0; ++i) {
            auto const& [distance, player, key] = ranked[i];
            if (clearShot(sim, eye, aimPoint(*player, bot.tuning.aimHeightFraction), rays)) {
                visible = key;
                break;
            }
        }
        if (!visible && rays == 0 && bot.target) {
            // Budget exhaustion is not evidence that the active target disappeared.
            // Shooting still requires a fresh ray, and the scan is eligible next tick.
            visible = bot.target;
            bot.nextSenseTick = tick + 1;
        }
        if (bot.target != visible) {
            bot.target = visible;
            bot.acquiredTick = tick;
            bot.reactionTicks = msToTicks(std::uniform_int_distribution<int>{bot.tuning.reactionMinMs, bot.tuning.reactionMaxMs}(mRandom));
            bot.shotsInBurst = 0;
            bot.nextMoveTick = tick;
        }
    }

    auto* target = bot.target ? eligible(*bot.target) : nullptr;
    if (!target) bot.target.reset();
    float const rangeSq = bot.effectiveRange * bot.effectiveRange;
    bool const inRange = target && sim.distanceToSqr(*target) <= rangeSq;
    if (tick >= bot.nextMoveTick) {
        bot.nextMoveTick = tick + kMoveInterval;
        if (target && inRange) {
            if (std::exchange(bot.moving, false)) sim.simulateStopMoving();
        } else {
            auto destination = target ? target->getFeetPos() : positionOf(bot.patrolPoints[bot.patrolIndex]);
            if (!target) {
                if (sim.distanceToSqr(destination) < 2.25f || (bot.patrolDeadline && tick >= bot.patrolDeadline)) {
                    bot.patrolIndex = (bot.patrolIndex + 1) % bot.patrolPoints.size();
                    destination = positionOf(bot.patrolPoints[bot.patrolIndex]);
                    bot.patrolDeadline = 0;
                }
                // A direct move can stall against geometry; rotate to another waypoint.
                if (!bot.patrolDeadline) bot.patrolDeadline = tick + 120;
            }
            if (sim.distanceToSqr(destination) >= 2.25f) {
                sim.simulateMoveToLocation(destination, bot.tuning.patrolSpeed, true);
                bot.moving = true;
            } else if (std::exchange(bot.moving, false)) sim.simulateStopMoving();
        }
    }

    auto stopAim = [&] { if (std::exchange(bot.aiming, false)) TaczGateway::botAim(sim, false); };
    auto const& held = sim.getSelectedItem();
    if (!TaczGateway::isGunItem(held) || TaczGateway::botIsReloading(sim)) {
        stopAim();
        return;
    }
    int const ammo = TaczGateway::getCurrentAmmoCount(held);
    if (ammo <= bot.tuning.reloadThreshold && tick >= bot.nextReloadTick) {
        stopAim();
        bot.nextReloadTick = tick + kReloadRetry;
        TaczGateway::botReload(sim);
        if (TaczGateway::botIsReloading(sim)) return;
    }
    // A zero magazine may still have a chambered shot, or be an inventory-fed gun.
    // Let the gateway decide whether the shot can fire rather than starving those guns.
    if (!inRange || tick - bot.acquiredTick < bot.reactionTicks) {
        stopAim();
        return;
    }
    if (tick < bot.nextShotTick || TaczGateway::botShootCooldownMs(sim) > 0 || rays == 0) return;

    auto const point = aimPoint(*target, bot.tuning.aimHeightFraction);
    if (!clearShot(sim, eye, point, rays)) {
        bot.target.reset();
        bot.nextSenseTick = tick + 1;
        stopAim();
        return;
    }
    sim.simulateLookAt(point);
    auto const delta = point - eye;
    float constexpr deg = 180.0f / std::numbers::pi_v<float>;
    std::uniform_real_distribution<float> scatter{-bot.tuning.spreadDeg, bot.tuning.spreadDeg};
    float const pitch = std::clamp(-std::atan2(delta.y, std::hypot(delta.x, delta.z)) * deg + scatter(mRandom), -90.0f, 90.0f);
    float const yaw = std::remainder(std::atan2(-delta.x, delta.z) * deg + scatter(mRandom), 360.0f);
    if (!std::exchange(bot.aiming, true)) TaczGateway::botAim(sim, true);
    // Publish next cadence before shooting: TaCZ can synchronously call combat handlers.
    bot.nextShotTick = tick + msToTicks(bot.tuning.shotIntervalMs);
    if (++bot.shotsInBurst >= bot.tuning.burstShots) {
        bot.shotsInBurst = 0;
        bot.nextShotTick = std::max(bot.nextShotTick, tick + msToTicks(bot.tuning.burstPauseMs));
    }
    auto const key = bot.key;
    if (!TaczGateway::botShoot(sim, pitch, yaw)) {
        // The gateway currently collapses NEED_BOLT and other refusals to false.
        // The provider checks whether the held gun can actually bolt before doing anything.
        if (auto* current = resolveBot(level, key)) TaczGateway::botBolt(*current);
    }
}

void BotManager::tick(Level& level, std::uint64_t serverTick) {
    if (mLastTick == serverTick || mSchedule.empty()) return;
    mLastTick = serverTick;
    auto const start = std::chrono::steady_clock::now();
    auto const limit = std::min(static_cast<std::size_t>(kMaxUpdatesPerTick), mSchedule.size());
    int rays = kMaxRaysPerTick;
    for (std::size_t i = 0; i < limit && !mSchedule.empty(); ++i) {
        if (i != 0 && std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(2)) break;
        std::string const uuid = mSchedule.front();
        mSchedule.splice(mSchedule.end(), mSchedule, mSchedule.begin());
        auto& state = mBots.at(uuid).state;
        auto* sim = resolveBot(level, state.key);
        if (!sim) {
            removeBot(uuid, &level, false);
            continue;
        }
        updateBot(level, *sim, state, mRooms.at(state.roomId), serverTick, rays);
    }
}

bool BotManager::isBot(Actor const& actor) const {
    if (!actor.isPlayer() || !actor.isSimulatedPlayer()) return false;
    auto const& player = static_cast<Player const&>(actor);
    auto const it = mBots.find(player.getUuid().asString());
    return it != mBots.end() && it->second.state.key == keyOf(actor);
}

bool BotManager::isBotUuid(std::string_view uuid) const { return mBots.contains(std::string(uuid)); }

std::vector<BotInfo> BotManager::getRoomBots(std::string_view roomId) const {
    std::vector<BotInfo> result;
    auto const room = mRooms.find(std::string(roomId));
    if (room == mRooms.end()) return result;
    result.reserve(room->second.bots.size());
    for (auto const& uuid : room->second.bots) result.push_back(mBots.at(uuid).state.info);
    return result;
}

std::optional<TeamId> BotManager::getBotTeam(std::string_view uuid) const {
    auto const it = mBots.find(std::string(uuid));
    return it != mBots.end() ? std::optional{it->second.state.info.team} : std::nullopt;
}

std::size_t BotManager::countRoomBots(std::string_view roomId) const {
    auto const it = mRooms.find(std::string(roomId));
    return it == mRooms.end() ? 0 : it->second.bots.size();
}

} // namespace gamemod_tacz
