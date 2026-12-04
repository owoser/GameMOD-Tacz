#include "combat/CombatEngine.h"

#include "armory/GunsmithSandbox.h"
#include "combat/ArenaProtector.h"
#include "core/Logger.h"
#include "integration/TaczAdapter.h"
#include "integration/TaczCombatPolicy.h"
#include "room/RoomManager.h"
#include "storage/PlayerSnapshotStore.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/event/player/PlayerAttackEvent.h"
#include "ll/api/event/player/PlayerDieEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerJumpEvent.h"
#include "ll/api/event/player/PlayerSneakEvent.h"
#include "ll/api/event/player/PlayerSprintEvent.h"
#include "ll/api/event/player/PlayerSwingEvent.h"
#include "ll/api/event/player/PlayerUseItemEvent.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/platform/UUID.h"
#include "mc/server/commands/CommandUtils.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorDefinitionIdentifier.h"
#include "mc/world/actor/ActorDamageSource.h"
#include "mc/world/actor/ActorHurtResult.h"
#include "mc/world/actor/HurtParameters.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeInstanceConstRef.h"
#include "mc/world/attribute/SharedAttributes.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gamemod_tacz {
namespace {

Player* asPlayer(Actor* actor) {
    return actor && actor->isPlayer() ? static_cast<Player*>(actor) : nullptr;
}

Actor* findActor(Level& level, ActorUniqueID id) {
    return id == ActorUniqueID::INVALID_ID() ? nullptr : level.fetchEntity(id, false);
}

Player* resolveAttacker(Level& level, ActorDamageSource const& source, bool childSource) {
    // Use public virtual dispatch (not the generated $ thunks). A child source
    // identifies both the responsible entity and the projectile that inflicted damage.
    auto* damaging = findActor(level, (source.*&ActorDamageSource::getDamagingEntityUniqueID)());
    if (auto* player = asPlayer(damaging)) return player;

    auto* entity = findActor(level, (source.*&ActorDamageSource::getEntityUniqueID)());
    if (auto* player = asPlayer(entity)) return player;

    if (childSource) {
        if (damaging) {
            if (auto* owner = damaging->getPlayerOwner()) return owner;
        }
        if (entity && entity != damaging) {
            if (auto* owner = entity->getPlayerOwner()) return owner;
        }
    }
    return nullptr;
}

struct Participant {
    std::string       uuid;
    Room*             room   = nullptr;
    RoomPlayer const* member = nullptr;

    [[nodiscard]] bool canFight() const { return room && member && room->canPlayerFight(*member); }
};

Participant findParticipant(RoomManager& rooms, Player const* player) {
    if (!player) return {};
    auto  uuid   = player->getUuid().asString();
    auto* room   = rooms.findPlayerRoom(uuid);
    auto* member = room ? room->findPlayer(uuid) : nullptr;
    return {std::move(uuid), room, member};
}

// Stock TaCZ 1.2.0-beta.1 creates its server projectile via the exported
// CommandUtils::spawnEntityAt, then carries that exact actor in child damage.
// Capture before impact so a weapon switch or new round cannot reattribute it.
struct ShotStamp {
    std::uint64_t serial;
    std::uint64_t runtimeId;
    std::uint64_t tick;
    std::uint64_t epoch;
    std::uint64_t membership;
    std::uint64_t spawnedAtTick;
    std::string ownerUuid;
    std::string roomId;
    std::string weaponName;
    TaczAdapter::AmmoReward ammoReward;
};

constexpr std::size_t kMaxTrackedShots = 32768;
constexpr std::uint64_t kShotRetentionTicks = 20 * 600;
std::unordered_map<std::int64_t, ShotStamp> shots;
std::deque<std::pair<std::int64_t, std::uint64_t>> shotOrder;
std::uint64_t nextShotSerial = 0;

bool rememberShot(Actor const& bullet, Player const& player) {
    auto& manager = RoomManager::getInstance();
    auto const shooter = findParticipant(manager, &player);
    if (!shooter.canFight() || !shooter.room->combatEpoch()) return false;
    auto const tick = manager.currentTick();
    while (!shotOrder.empty()) {
        auto const [oldId, oldSerial] = shotOrder.front();
        auto const entry = shots.find(oldId);
        bool const obsolete = entry == shots.end() || entry->second.serial != oldSerial;
        if (!obsolete && shotOrder.size() < kMaxTrackedShots && tick >= entry->second.tick
            && tick - entry->second.tick <= kShotRetentionTicks) break;
        if (!obsolete) shots.erase(entry);
        shotOrder.pop_front();
    }
    auto const serial = ++nextShotSerial;
    auto const id = bullet.getOrCreateUniqueID().rawID;
    shots.insert_or_assign(id, ShotStamp{
        serial, bullet.getRuntimeID().rawID, tick, shooter.room->combatEpoch(),
        shooter.member->membershipGeneration, shooter.member->spawnedAtTick, shooter.uuid,
        shooter.room->config().id, TaczAdapter::resolveWeaponDisplayName(player),
        shooter.room->config().rules.bonusMagOnKill ? TaczAdapter::resolveMagazineReward(player) : TaczAdapter::AmmoReward{},
    });
    shotOrder.emplace_back(id, serial);
    shooter.room->markPlayerActive(shooter.uuid, tick);
    shooter.room->clearSpawnProtection(shooter.uuid);
    return true;
}

ShotStamp const* findShot(Actor const& bullet) {
    auto const it = shots.find(bullet.getOrCreateUniqueID().rawID);
    return it != shots.end() && it->second.runtimeId == bullet.getRuntimeID().rawID ? &it->second : nullptr;
}

bool hitHasRoomProvenance(ShotStamp const* stamp, Participant const& shooter,
                          Participant const& target, std::uint64_t tick) {
    return stamp && shooter.canFight() && target.canFight() && shooter.room == target.room
        && stamp->ownerUuid == shooter.uuid && stamp->roomId == shooter.room->config().id
        && stamp->epoch == shooter.room->combatEpoch() && stamp->membership == shooter.member->membershipGeneration
        && stamp->spawnedAtTick == shooter.member->spawnedAtTick && tick >= stamp->tick
        && tick - stamp->tick <= kShotRetentionTicks;
}

bool denyProtectedPlayer(Player const* player) {
    if (!player) return false;
    auto const state = ArenaProtector::getInstance().playerState(*player);
    return state.inGunsmith || state.inSetup || (state.inProtectedLobby && !state.inRoom);
}

LL_STATIC_HOOK(
    TaczProjectileSpawnHook,
    ll::memory::HookPriority::Normal,
    &CommandUtils::spawnEntityAt,
    Actor*,
    BlockSource& region,
    Vec3 const& pos,
    ActorDefinitionIdentifier const& type,
    ActorUniqueID& id,
    Actor* summoner
) {
    auto* actor = origin(region, pos, type, id, summoner);
    if (actor && actor->getTypeName() == "tacz:bullet" && !TaczCombatPolicy::getInstance().hasProvider()) {
        if (auto* player = asPlayer(summoner)) (void)rememberShot(*actor, *player);
    }
    return actor;
}

void markActivity(Player const& player) {
    auto&      rooms = RoomManager::getInstance();
    auto const uuid  = player.getUuid().asString();
    if (auto* room = rooms.findPlayerRoom(uuid)) {
        room->markPlayerActive(uuid, rooms.currentTick());
    }
}

float currentHealth(Player const& player) {
    auto const ref = player.getAttribute(SharedAttributes::HEALTH());
    if (AttributeInstance const* health = ref.mPtr) {
        return static_cast<float>(health->mCurrentValue);
    }
    return static_cast<float>(player.getHealth());
}

bool interceptHurt(Actor& actor, ActorDamageSource const& source, float damage) {
    auto&       level        = actor.getLevel();
    auto&       rooms        = RoomManager::getInstance();
    auto const  tick         = rooms.currentTick();
    auto*       victim       = asPlayer(&actor);
    auto const  defender     = findParticipant(rooms, victim);
    bool const  childSource  = (source.*&ActorDamageSource::isChildEntitySource)();
    bool const  entitySource = childSource || (source.*&ActorDamageSource::isEntitySource)();
    auto*       attacker     = entitySource ? resolveAttacker(level, source, childSource) : nullptr;
    auto const  aggressor    = findParticipant(rooms, attacker);
    if (denyProtectedPlayer(victim) || denyProtectedPlayer(attacker)) return true;

    auto* projectile = childSource ? findActor(level, (source.*&ActorDamageSource::getDamagingEntityUniqueID)()) : nullptr;
    std::string shotWeapon;
    TaczAdapter::AmmoReward ammoReward;
    bool headshot = false;
    if (projectile && projectile->getTypeName() == "tacz:bullet") {
        auto const* stamp = findShot(*projectile);
        if (stamp || aggressor.room || defender.room) {
            if (!hitHasRoomProvenance(stamp, aggressor, defender, tick)) return true;
            shotWeapon = stamp->weaponName;
            ammoReward = stamp->ammoReward;
            headshot = TaczCombatPolicy::getInstance().wasHeadshot(*projectile, actor);
        }
    } else if (childSource && defender.room && defender.room->config().mode == GameModeType::SearchAndDestroy) {
        // No reliable launch provenance for foreign projectiles across S&D rounds.
        return true;
    }

    if (!defender.room && !aggressor.room) return false;

    // Room members cannot damage external players or mobs, and entity damage
    // from outside cannot reach room members. Unowned environmental damage is
    // still handled by room rules while a participant is alive in a match.
    if ((entitySource && defender.room != aggressor.room) || !defender.canFight()
        || (aggressor.room && !aggressor.canFight())) return true;
    if (!std::isfinite(damage) || damage <= 0.0f) return true;

    bool const attackedOther = attacker && attacker != victim;
    if (attackedOther) {
        aggressor.room->markPlayerActive(aggressor.uuid, tick);
        aggressor.room->clearSpawnProtection(aggressor.uuid);
        if (isTeamMode(defender.room->config().mode) && !defender.room->config().rules.friendlyFire
            && aggressor.member->team == defender.member->team) return true;
    }
    if (tick < defender.member->spawnProtectUntilTick) return true;

    float const health = currentHealth(*victim);
    if (health <= 0.0f) return true;
    defender.room->recordDamage(
        defender.uuid,
        attackedOther ? aggressor.uuid : std::string{},
        std::min(damage, health),
        tick
    );
    if (damage < health) return false;

    // TaCZ can split a shot into separate calls. Once the first is lethal,
    // the victim is no longer alive in the room and subsequent calls are blocked.
    auto* killer = attackedOther ? attacker : nullptr;
    defender.room->handlePlayerLethalHit(
        level,
        *victim,
        killer,
        headshot,
        !shotWeapon.empty() ? shotWeapon : (killer ? TaczAdapter::resolveWeaponDisplayName(*killer) : std::string{}),
        tick,
        &ammoReward
    );
    return true;
}

ActorHurtResult blockedHit() { return {ActorHurtResult::Type::NotHurt, std::nullopt, false}; }

// The player implementation catches native damage even when a server call site
// does not traverse the exported Actor::hurt wrapper. The wrapper is retained
// for room players' TaCZ projectile hits on non-player entities.
LL_TYPE_INSTANCE_HOOK(
    ArenaPlayerHurtHook,
    ll::memory::HookPriority::Normal,
    Player,
    &Player::$_hurt,
    ActorHurtResult,
    ActorDamageSource const& source,
    float damage,
    HurtParameters const& params
) {
    if (interceptHurt(*this, source, damage)) return blockedHit();
    return origin(source, damage, params);
}

LL_TYPE_INSTANCE_HOOK(
    ArenaActorHurtHook,
    ll::memory::HookPriority::Normal,
    Actor,
    &Actor::hurt,
    ActorHurtResult,
    ActorDamageSource const& source,
    float damage,
    HurtParameters const& params
) {
    if (!isPlayer() && interceptHurt(*this, source, damage)) return blockedHit();
    return origin(source, damage, params);
}

void onNativeDeath(ll::event::PlayerDieEvent& event) {
    auto&      player = event.self();
    auto const uuid   = player.getUuid().asString();
    if (!RoomManager::getInstance().findPlayerRoom(uuid) || !ArenaProtector::getInstance().shouldBlockDrop(player)
        || !PlayerSnapshotStore::getInstance().hasActiveSnapshot(uuid)) {
        return;
    }

    // LeviLamina publishes this non-cancellable event before native Player::die.
    // Remove only room gear, and only once we know the original kit is backed up.
    PlayerSnapshotStore::clearPlayerInventory(player);
}

} // namespace

combat_abi::Decision CombatEngine::authorizeNativeEffect(combat_abi::Request const& req) noexcept {
    using combat_abi::Action;
    using combat_abi::Decision;
    try {
        if (req.size != sizeof(req) || req.roomShot > 1 || !req.bullet
            || !std::isfinite(req.x) || !std::isfinite(req.y) || !std::isfinite(req.z)) return Decision::Deny;
        auto const& bullet = *static_cast<Actor const*>(req.bullet);
        if (bullet.getDimensionId() != req.dimension || bullet.getTypeName() != "tacz:bullet") return Decision::Deny;
        auto const* player = static_cast<Player const*>(req.shooter);
        if (denyProtectedPlayer(player) || (player && GunsmithSandbox::isTemporaryItem(player->getSelectedItem()))) {
            return Decision::Deny;
        }
        auto& manager = RoomManager::getInstance();
        auto const source = findParticipant(manager, player);
        auto const tick = manager.currentTick();
        if (req.action == Action::Emit) {
            if (!player || req.target || req.roomShot || player->getDimensionId() != req.dimension) return Decision::Deny;
            if (!source.room) return Decision::Allow;
            return rememberShot(bullet, *player) ? Decision::RoomShot : Decision::Deny;
        }
        auto const* stamp = findShot(bullet);
        bool const managed = req.roomShot || stamp || source.room;
        switch (req.action) {
        case Action::Entity: {
            auto const* target = static_cast<Actor const*>(req.target);
            if (!target || target->getDimensionId() != req.dimension) return Decision::Deny;
            auto const* victim = target->isPlayer() ? static_cast<Player const*>(target) : nullptr;
            if (denyProtectedPlayer(victim)) return Decision::Deny;
            auto const defender = findParticipant(manager, victim);
            if (!managed && !defender.room) return Decision::Allow;
            if (!req.roomShot || !player || player->getDimensionId() != req.dimension
                || !hitHasRoomProvenance(stamp, source, defender, tick)) return Decision::Deny;
            if (tick < defender.member->spawnProtectUntilTick) return Decision::Deny;
            if (source.uuid != defender.uuid && isTeamMode(source.room->config().mode)
                && !source.room->config().rules.friendlyFire && source.member->team == defender.member->team) {
                return Decision::Deny;
            }
            return Decision::Allow;
        }
        case Action::Block:
            return managed || manager.isPointInAnyProtectedArea(req.dimension, req.x, req.y, req.z)
                ? Decision::Deny : Decision::Allow;
        case Action::BlastTerrain:
            return managed || manager.blastMayReachProtectedArea(req.dimension, req.x, req.y, req.z, req.radius)
                ? Decision::Deny : Decision::Allow;
        default:
            return Decision::Deny;
        }
    } catch (...) {
        return Decision::Deny;
    }
}

struct CombatEngine::Impl {
    std::vector<ll::event::ListenerPtr> listeners;
    bool playerHurtHookInstalled = false;
    bool actorHurtHookInstalled  = false;
    bool projectileHookInstalled = false;
};

CombatEngine& CombatEngine::getInstance() {
    static CombatEngine instance;
    return instance;
}

CombatEngine::CombatEngine() : mImpl(std::make_unique<Impl>()) {}

CombatEngine::~CombatEngine() { disable(); }

void CombatEngine::enable() {
    if (!mImpl->listeners.empty()) return;

    auto& bus = ll::event::EventBus::getInstance();
    mImpl->listeners.reserve(8);
    try {
        auto install = []<class Hook>(bool& installed, char const* name) {
            if (installed) return;
            int const result = Hook::hook();
            if (result != 0) throw std::runtime_error(std::string("Unable to hook ") + name + " (" + std::to_string(result) + ")");
            installed = true;
        };
        install.operator()<ArenaPlayerHurtHook>(mImpl->playerHurtHookInstalled, "Player::_hurt");
        install.operator()<ArenaActorHurtHook>(mImpl->actorHurtHookInstalled, "Actor::hurt");
        install.operator()<TaczProjectileSpawnHook>(mImpl->projectileHookInstalled, "CommandUtils::spawnEntityAt");
        auto activity = [](auto& event) { markActivity(event.self()); };
        auto listen   = [&]<class Event>(auto&& callback) {
            auto listener = bus.emplaceListener<Event>(std::forward<decltype(callback)>(callback));
            if (!listener) throw std::runtime_error("Unable to register a combat event listener");
            mImpl->listeners.push_back(std::move(listener));
        };
        listen.operator()<ll::event::PlayerDieEvent>(onNativeDeath);
        listen.operator()<ll::event::PlayerAttackEvent>(activity);
        listen.operator()<ll::event::PlayerInteractBlockEvent>(activity);
        listen.operator()<ll::event::PlayerJumpEvent>(activity);
        listen.operator()<ll::event::PlayerSneakingEvent>(activity);
        listen.operator()<ll::event::PlayerSprintingEvent>(activity);
        listen.operator()<ll::event::PlayerSwingEvent>(activity);
        listen.operator()<ll::event::PlayerUseItemEvent>(activity);
    } catch (...) {
        disable();
        throw;
    }
}

void CombatEngine::disable() {
    if (!mImpl->listeners.empty()) {
        auto& bus = ll::event::EventBus::getInstance();
        for (auto const& listener : mImpl->listeners) {
            if (listener) bus.removeListener(listener);
        }
        mImpl->listeners.clear();
    }
    if (mImpl->projectileHookInstalled && TaczProjectileSpawnHook::unhook()) mImpl->projectileHookInstalled = false;
    shots.clear();
    shotOrder.clear();
    if (mImpl->actorHurtHookInstalled && ArenaActorHurtHook::unhook()) mImpl->actorHurtHookInstalled = false;
    if (mImpl->playerHurtHookInstalled && ArenaPlayerHurtHook::unhook()) mImpl->playerHurtHookInstalled = false;
}

} // namespace gamemod_tacz
