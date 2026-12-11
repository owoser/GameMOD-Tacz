#include "spectate/SpectateManager.h"

#include "integration/HologramLibFacade.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/world/actor/player/AbilitiesIndex.h"
#include "mc/world/actor/player/LayeredAbilities.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace gamemod_tacz {
namespace {

constexpr std::array kSavedAbilities{
    AbilitiesIndex::Invulnerable,
    AbilitiesIndex::AttackPlayers,
    AbilitiesIndex::AttackMobs,
    AbilitiesIndex::Build,
    AbilitiesIndex::Mine,
    AbilitiesIndex::DoorsAndSwitches,
    AbilitiesIndex::OpenContainers,
};
constexpr float kBoundaryPadding = 24.0f;

void teleport(Player& player, Location const& loc) {
    player.teleport(Vec3{loc.x, loc.y, loc.z}, DimensionType{loc.dimension}, Vec2{loc.pitch, loc.yaw});
}

bool finite(Location const& loc) {
    return std::isfinite(loc.x) && std::isfinite(loc.y) && std::isfinite(loc.z)
        && std::isfinite(loc.pitch) && std::isfinite(loc.yaw);
}

void resizePlayer(Player& player, float width, float height) {
    auto& shape = *player.mBuiltInComponents->mAABBShapeComponent;
    auto const& box = shape.mAABB.get();
    // Use the existing feet plane, not the player state vector's eye/base offset.
    Vec3 const feet{(box.min.x + box.max.x) * 0.5f, box.min.y, (box.min.z + box.max.z) * 0.5f};
    float const r = width * 0.5f;
    shape.mBBDim = Vec2{width, height};
    shape.mAABB = AABB{feet - Vec3{r, 0.0f, r}, feet + Vec3{r, height, r}};
}

bool withinArena(ArenaBounds const& bounds, Vec3 const& p) {
    return bounds.contains(bounds.dimension, p.x, p.y, p.z);
}

} // namespace

SpectateManager& SpectateManager::getInstance() {
    static SpectateManager instance;
    return instance;
}

SpectateManager::PlayerKey SpectateManager::keyOf(Player const& player) {
    return {player.getOrCreateUniqueID().rawID, player.getRuntimeID().rawID, player.getUuid().asString()};
}

Player* SpectateManager::resolve(Level& level, PlayerKey const& key) {
    auto* player = level.getPlayer(ActorUniqueID{key.entityId});
    return player && player->getRuntimeID().rawID == key.runtimeId && player->getUuid().asString() == key.uuid
        ? player : nullptr;
}

bool SpectateManager::enterSpectate(
    Player& player,
    std::string roomId,
    Location const& viewSpawn,
    Location const& returnPoint,
    std::vector<Player*> const& liveCombatants,
    ArenaBounds bounds
) {
    auto& facade = HologramLibFacade::getInstance();
    if (roomId.empty() || player.isSimulatedPlayer() || !player.isInWorld() || !player.isAlive()
        || player.getUuid() == mce::UUID{} || player.getRealName().empty() || !facade.viewOverride()
        || !finite(viewSpawn) || !finite(returnPoint)) return false;

    if (bounds.enabled) {
        bounds.normalize();
        if (!bounds.contains(viewSpawn)) return false;
        bounds.minX -= kBoundaryPadding;
        // Keep the arena floor as the lower camera boundary; padding below it can reach the void.
        bounds.minZ -= kBoundaryPadding;
        bounds.maxX += kBoundaryPadding;
        bounds.maxY += kBoundaryPadding;
        bounds.maxZ += kBoundaryPadding;
    }

    auto const key = keyOf(player);
    auto& level = player.getLevel();
    if (auto it = mSessions.find(key.uuid); it != mSessions.end()) {
        if (it->second.player == key) return false;
        // Reconnection is not the same actor instance; don't restore the old state onto it.
        facade.clearViewOverridesForPlayer(it->second.name);
        mSessions.erase(it);
    }
    Session session{
        .player = key,
        .name = player.getRealName(),
        .roomId = std::move(roomId),
        .viewSpawn = viewSpawn,
        .returnPoint = returnPoint,
        .bounds = bounds,
        .previousGameType = player.getPlayerGameType(),
    };
    for (std::size_t i = 0; i < kSavedAbilities.size(); ++i) {
        session.previousAbilities[i] = player.getAbilities().getBool(kSavedAbilities[i]);
    }

    auto it = mSessions.emplace(key.uuid, std::move(session)).first;
    // Clear stale pairs where this player used to be a combatant, then install the
    // new spectator's hiding keys before sending the position/game-mode change.
    facade.clearViewOverridesForPlayer(it->second.name);
    if (!syncViewers(level, it->second, liveCombatants)) {
        facade.clearViewOverridesForPlayer(it->second.name);
        mSessions.erase(it);
        return false;
    }

    player.setPlayerGameType(GameType::Adventure);
    player.setAbility(AbilitiesIndex::MayFly, true);
    player.setAbility(AbilitiesIndex::Flying, true);
    player.setAbility(AbilitiesIndex::NoClip, true);
    for (auto const ability : kSavedAbilities) player.setAbility(ability, ability == AbilitiesIndex::Invulnerable);
    teleport(player, viewSpawn);
    resizePlayer(player, 0.0f, 0.0f);
    // Do not call vanilla setInvisible or facade.setPlayerHidden: both are global.
    return true;
}

void SpectateManager::resetPlayerPhysics(Player& player) {
    player.setAbility(AbilitiesIndex::Flying, false);
    player.setAbility(AbilitiesIndex::MayFly, false);
    player.setAbility(AbilitiesIndex::NoClip, false);
    resizePlayer(player, 0.6f, 1.8f);
}

void SpectateManager::restore(Player& player, Session const& session) {
    // Return to a safe point before disabling NoClip (the camera may be inside a wall).
    teleport(player, session.returnPoint);
    player.setPlayerGameType(session.previousGameType);
    resetPlayerPhysics(player);
    for (std::size_t i = 0; i < kSavedAbilities.size(); ++i) {
        player.setAbility(kSavedAbilities[i], session.previousAbilities[i]);
    }
}

void SpectateManager::leaveSpectate(Player& player) {
    auto const key = keyOf(player);
    auto it = mSessions.find(key.uuid);
    if (it == mSessions.end() || it->second.player != key) return;
    auto session = std::move(it->second);
    mSessions.erase(it);
    restore(player, session);
    HologramLibFacade::getInstance().clearViewOverridesForPlayer(session.name);
}

SpectateMode SpectateManager::cycleFollowTarget(Player& player, std::vector<Player*> const& candidates) {
    auto const key = keyOf(player);
    auto it = mSessions.find(key.uuid);
    if (it == mSessions.end() || it->second.player != key) return SpectateMode::FreeCam;

    auto& session = it->second;
    std::vector<PlayerKey> eligible;
    for (auto* candidate : candidates) {
        if (!candidate || &candidate->getLevel() != &player.getLevel() || !candidate->isAlive()
            || static_cast<int>(candidate->getDimensionId()) != session.viewSpawn.dimension
            || !withinArena(session.bounds, candidate->getFeetPos())) continue;
        auto candidateKey = keyOf(*candidate);
        if (!std::ranges::any_of(session.viewers, [&](Viewer const& viewer) { return viewer.key == candidateKey; })
            || std::ranges::find(eligible, candidateKey) != eligible.end()) continue;
        eligible.push_back(std::move(candidateKey));
    }

    auto next = eligible.begin();
    if (session.followTarget) {
        auto current = std::ranges::find(eligible, *session.followTarget);
        if (current != eligible.end()) next = ++current;
    }
    if (next == eligible.end()) {
        session.followTarget.reset();
        return SpectateMode::FreeCam;
    }
    session.followTarget = std::move(*next);
    return SpectateMode::FollowTarget;
}

bool SpectateManager::isSpectating(std::string const& uuid) const {
    return mSessions.contains(uuid);
}

bool SpectateManager::syncViewers(Level& level, Session& session, std::vector<Player*> const& liveCombatants) {
    auto& facade = HologramLibFacade::getInstance();
    std::vector<Viewer> desired;
    std::vector<std::string> toHide;
    for (auto* viewer : liveCombatants) {
        if (!viewer || &viewer->getLevel() != &level || !viewer->isAlive() || !viewer->isInWorld()
            || static_cast<int>(viewer->getDimensionId()) != session.viewSpawn.dimension) continue;
        auto key = keyOf(*viewer);
        if (mSessions.contains(key.uuid)) continue;
        auto name = viewer->getRealName();
        if (name.empty() || name == session.name) continue;
        Viewer entry{std::move(key), std::move(name), !viewer->isSimulatedPlayer()};
        if (std::ranges::find(desired, entry) != desired.end()) continue;
        // Simulated combatants are valid follow targets but don't receive view packets.
        if (entry.hasClient && std::ranges::find(session.viewers, entry) == session.viewers.end()) {
            toHide.push_back(entry.name);
        }
        desired.push_back(std::move(entry));
    }
    for (auto const& old : session.viewers) {
        // If a viewer reconnected with the same name, reassert the pair below.
        if (old.hasClient && std::ranges::none_of(desired, [&](Viewer const& entry) {
                return entry.hasClient && entry.name == old.name;
            }) && !facade.showPlayerToViewer(session.name, old.name)) return false;
    }
    if (!facade.hidePlayerFromList(session.name, toHide)) return false;
    session.viewers = std::move(desired);
    if (session.followTarget && std::ranges::none_of(session.viewers, [&](Viewer const& viewer) {
            return viewer.key == *session.followTarget;
        })) session.followTarget.reset();
    return true;
}

void SpectateManager::onRoomRosterChanged(Level& level, std::string_view roomId, std::vector<Player*> const& liveCombatants) {
    std::vector<PlayerKey> failed;
    for (auto& [uuid, session] : mSessions) {
        if (session.roomId == roomId && !syncViewers(level, session, liveCombatants)) failed.push_back(session.player);
    }
    // Never continue spectator mode when a new combatant couldn't be hidden from.
    for (auto const& key : failed) {
        if (auto* player = resolve(level, key)) leaveSpectate(*player);
    }
}

void SpectateManager::tick(Level& level, std::uint64_t serverTick) {
    auto& facade = HologramLibFacade::getInstance();
    bool const canHide = facade.viewOverride() != nullptr;
    for (auto it = mSessions.begin(); it != mSessions.end();) {
        auto& session = it->second;
        auto* player = resolve(level, session.player);
        if (!player) {
            facade.clearViewOverridesForPlayer(session.name);
            it = mSessions.erase(it);
            continue;
        }
        if (!canHide || !player->isAlive() || player->getPlayerGameType() != GameType::Adventure) {
            ++it;
            leaveSpectate(*player);
            continue;
        }
        auto const feet = player->getFeetPos();
        float const floor = session.bounds.enabled ? session.bounds.minY : session.viewSpawn.y - kBoundaryPadding;
        if (static_cast<int>(player->getDimensionId()) != session.viewSpawn.dimension
            || !std::isfinite(feet.y) || feet.y < floor || !withinArena(session.bounds, feet)) {
            player->setFallDistance(0.0f);
            teleport(*player, session.viewSpawn);
        }

        if (session.followTarget) {
            auto* target = resolve(level, *session.followTarget);
            if (!target || !target->isAlive() || static_cast<int>(target->getDimensionId()) != session.viewSpawn.dimension
                || !withinArena(session.bounds, target->getFeetPos())) {
                session.followTarget.reset();
            } else if (serverTick % 2 == 0) {
                auto const& rot = target->getRotation();
                auto const eye = target->getEyePos();
                float const theta = rot.y * std::numbers::pi_v<float> / 180.0f;
                Vec3 const camera = eye + Vec3{2.5f * std::sin(theta), 0.7f, -2.5f * std::cos(theta)};
                if (withinArena(session.bounds, camera)) {
                    player->teleport(camera, target->getDimensionId(), rot);
                }
            }
        }
        // Movement/pose can recalculate the AABB, so keep both native size fields collapsed.
        resizePlayer(*player, 0.0f, 0.0f);
        ++it;
    }
}

void SpectateManager::cleanup(Level& level, std::optional<std::string_view> roomId) {
    for (auto it = mSessions.begin(); it != mSessions.end();) {
        auto& session = it->second;
        if (roomId && session.roomId != *roomId) {
            ++it;
            continue;
        }
        if (auto* player = resolve(level, session.player)) restore(*player, session);
        HologramLibFacade::getInstance().clearViewOverridesForPlayer(session.name);
        it = mSessions.erase(it);
    }
}

void SpectateManager::cleanupRoom(Level& level, std::string_view roomId) { cleanup(level, roomId); }
void SpectateManager::cleanupAll(Level& level) { cleanup(level, std::nullopt); }

} // namespace gamemod_tacz
