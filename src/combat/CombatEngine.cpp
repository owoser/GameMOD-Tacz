#include "combat/CombatEngine.h"

#include "combat/ArenaProtector.h"
#include "core/Logger.h"
#include "integration/TaczAdapter.h"
#include "integration/TaczGateway.h"
#include "room/RoomManager.h"
#include "arena/PlayerStateReconciler.h"
#include "bot/BotManager.h"
#include "net/ServerNetGateway.h"
#include "spectate/SpectateManager.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerAttackEvent.h"
#include "ll/api/event/player/PlayerDieEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerJumpEvent.h"
#include "ll/api/event/player/PlayerSneakEvent.h"
#include "ll/api/event/player/PlayerSprintEvent.h"
#include "ll/api/event/player/PlayerSwingEvent.h"
#include "ll/api/event/player/PlayerUseItemEvent.h"
#include "ll/api/memory/Hook.h"
#include "mc/deps/shared_types/legacy/actor/ActorDamageCause.h"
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
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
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

struct DamageActors {
    bool    isEntity = false;
    bool    isChild  = false;
    Player* attacker = nullptr;
    Actor*  projectile = nullptr;
};

DamageActors resolveDamageActors(Level& level, ActorDamageSource const& source) {
    // Use public virtual dispatch (not the generated $ thunks). Child damage
    // identifies both the responsible actor and the projectile that inflicted damage.
    bool const child  = (source.*&ActorDamageSource::isChildEntitySource)();
    bool const entity = child || (source.*&ActorDamageSource::isEntitySource)();
    if (!entity) return {};

    auto* entityActor   = findActor(level, (source.*&ActorDamageSource::getEntityUniqueID)());
    auto* damagingActor = child ? findActor(level, (source.*&ActorDamageSource::getDamagingEntityUniqueID)()) : nullptr;

    // ActorDamageByChildActorSource may expose the child projectile on getDamagingEntityUniqueID()
    // or getEntityUniqueID() depending on constructor field mapping; normalize both cleanly.
    Actor* projectile = nullptr;
    if (damagingActor && damagingActor->getTypeName() == "tacz:bullet") {
        projectile = damagingActor;
    } else if (entityActor && entityActor->getTypeName() == "tacz:bullet") {
        projectile = entityActor;
    } else if (child) {
        projectile = damagingActor && !asPlayer(damagingActor) ? damagingActor
                   : (entityActor && !asPlayer(entityActor) ? entityActor : damagingActor);
    }

    Player* attacker = asPlayer(entityActor);
    if (!attacker) attacker = asPlayer(damagingActor);
    if (!attacker && projectile) attacker = projectile->getPlayerOwner();
    if (!attacker && entityActor && child) attacker = entityActor->getPlayerOwner();
    if (!attacker && damagingActor && child) attacker = damagingActor->getPlayerOwner();
    return {entity, child, attacker, projectile};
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

// TaCZ creates the projectile via the public spawn API and carries that actor in child damage.
// GunShoot is cancellable but has no projectile identity, so preserve launch-time room/round
// provenance here to reject old rounds, respawns and room changes even for delayed shots.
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

bool denyProtectedActor(Actor const* actor, Participant const& participant) {
    if (!actor) return false;
    auto const& protector = ArenaProtector::getInstance();
    if (actor->isPlayer()) {
        auto const& player = static_cast<Player const&>(*actor);
        if (protector.playerState(player).inSetup || RoomManager::getInstance().isPlayerInProtectedLobby(player)) {
            return true;
        }
    }
    auto const& pos = actor->getPosition();
    int const dim = static_cast<int>(actor->getDimensionId());
    if (!protector.isProtectedArea(dim, pos.x, pos.y, pos.z)) return false;
    // Arenas are themselves protected against outsiders, not against valid combat
    // participants inside their own bounds. Waiting/round phases are checked separately.
    return !participant.canFight() || (participant.room->config().bounds.enabled
        && !participant.room->config().bounds.contains(Location{dim, pos.x, pos.y, pos.z}));
}

bool denyDamage(Actor const& target, Actor const* source, Participant const& defender,
                Participant const& aggressor, bool entitySource, std::uint64_t tick) {
    if (denyProtectedActor(&target, defender) || denyProtectedActor(source, aggressor)) return true;
    if (source && source->getDimensionId() != target.getDimensionId()) return true;
    if (!defender.room && !aggressor.room) return false;
    if ((entitySource && defender.room != aggressor.room) || !defender.canFight()
        || (aggressor.room && !aggressor.canFight())) return true;
    if (tick < defender.member->spawnProtectUntilTick) return true;
    return aggressor.room && source != &target && isTeamMode(defender.room->config().mode)
        && !defender.room->config().rules.friendlyFire && aggressor.member->team == defender.member->team;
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
    if (actor && actor->getTypeName() == "tacz:bullet") {
        if (auto* player = asPlayer(summoner)) (void)rememberShot(*actor, *player);
    }
    return actor;
}

struct GunHit {
    std::uint64_t tick;
    ActorUniqueID attacker;
    ActorUniqueID bullet;
    std::uint64_t bulletRuntimeId;
    std::uint64_t victimRuntimeId;
    std::string   gunId;
    std::string   gunDisplayId;
    float         baseAmount;
    bool          isHeadShot;
    float         headshotMultiplier;
};

using AmmoBlockKey = std::tuple<BlockSource const*, int, int, int>;

struct AmmoBlockHits {
    std::uint64_t tick;
    // The SDK publishes observations first, then dispatches the block hits in a batch.
    // Keep each observed shot rather than replacing a prior pellet at the same position.
    struct Attribution {
        ActorUniqueID shooter;
        std::string   roomId;
    };
    std::vector<Attribution> hits;
};

// Gateway actor pointers are borrowed only for the callback. Keep stable identities
// instead, and match both native damage stages to the identical projectile and tick.
thread_local std::unordered_map<std::int64_t, GunHit> gunHits;
thread_local std::map<AmmoBlockKey, AmmoBlockHits> ammoBlockHits;
thread_local std::optional<std::uint64_t> observedTick;
thread_local std::unordered_map<std::int64_t, std::uint64_t> explosionMotion;

void prepareObservations(std::uint64_t tick) {
    if (observedTick == tick) return;
    gunHits.clear();
    ammoBlockHits.clear();
    observedTick = tick;
}

void onGunHurtPre(TaczGateway::GunHurtPreContext& ctx) {
    if (ctx.cancel || !ctx.victim) return;
    auto& rooms = RoomManager::getInstance();
    auto const tick = rooms.currentTick();
    auto* victim = asPlayer(ctx.victim);
    auto* attacker = asPlayer(ctx.attacker);
    auto const defender = findParticipant(rooms, victim);
    if (victim && SpectateManager::getInstance().isSpectating(victim->getUuid().asString())) {
        ctx.baseAmount = 0.0f;
        ctx.cancel = true;
        return;
    }
    auto const aggressor = findParticipant(rooms, attacker);
    auto const* shot = ctx.bullet ? findShot(*ctx.bullet) : nullptr;
    bool const managed = shot || defender.room || aggressor.room;
    float const damage = ctx.isHeadShot ? ctx.baseAmount * ctx.headshotMultiplier : ctx.baseAmount;
    if (denyDamage(*ctx.victim, ctx.attacker, defender, aggressor, true, tick)
        || (managed && (!ctx.bullet || ctx.bullet->getDimensionId() != ctx.victim->getDimensionId()
            || !hitHasRoomProvenance(shot, aggressor, defender, tick) || !std::isfinite(damage) || damage <= 0))) {
        ctx.cancel = true;
        return;
    }
    if (!managed) return;

    prepareObservations(tick);
    gunHits.insert_or_assign(victim->getOrCreateUniqueID().rawID, GunHit{
        tick, attacker->getOrCreateUniqueID(), ctx.bullet->getOrCreateUniqueID(), ctx.bullet->getRuntimeID().rawID,
        victim->getRuntimeID().rawID, ctx.gunId, ctx.gunDisplayId, ctx.baseAmount, ctx.isHeadShot, ctx.headshotMultiplier,
    });
}

void onGunShoot(TaczGateway::GunShootContext& ctx) {
    if (ctx.cancel || !ctx.shooter) return;
    auto& rooms = RoomManager::getInstance();
    auto const* player = asPlayer(ctx.shooter);
    auto const shooter = findParticipant(rooms, player);
    if (player && ArenaProtector::getInstance().playerState(*player).isInspecting) {
        ctx.cancel = true;
        return;
    }
    // AttachmentLock also protects live issued guns from refit: it only serves as
    // the preview no-fire guard outside a valid combat session.
    if (denyProtectedActor(ctx.shooter, shooter) || (shooter.room && !shooter.canFight())
        || (ctx.gunStack && !shooter.canFight() && TaczGateway::hasAttachmentLock(*ctx.gunStack))) {
        ctx.cancel = true;
    }
}

void onAmmoHitBlock(TaczGateway::AmmoHitBlockContext const& ctx) {
    if (!ctx.region || !ctx.bullet || ctx.bullet->getTypeName() != "tacz:bullet") return;
    auto& rooms = RoomManager::getInstance();
    auto const tick = rooms.currentTick();
    prepareObservations(tick);
    auto const* stamp = findShot(*ctx.bullet);
    // Owner ID survives a disconnect and is observational; don't create a new ID on the actor.
    auto const shooter = ctx.bullet->getOwnerId();
    auto const participant = findParticipant(rooms, asPlayer(findActor(ctx.region->getLevel(), shooter)));
    auto& pending = ammoBlockHits.try_emplace({ctx.region, ctx.x, ctx.y, ctx.z}, AmmoBlockHits{tick, {}}).first->second;
    pending.hits.push_back({shooter, stamp ? stamp->roomId : (participant.room ? participant.room->config().id : std::string{})});
}

GunHit const* findGunHit(Player const& victim, DamageActors const& actors, std::uint64_t tick) {
    if (!actors.projectile || !actors.attacker) return nullptr;
    auto const it = gunHits.find(victim.getOrCreateUniqueID().rawID);
    if (it == gunHits.end()) return nullptr;
    auto const& hit = it->second;
    return hit.tick == tick && hit.victimRuntimeId == victim.getRuntimeID().rawID
        && hit.bullet == actors.projectile->getOrCreateUniqueID() && hit.bulletRuntimeId == actors.projectile->getRuntimeID().rawID
        && hit.attacker == actors.attacker->getOrCreateUniqueID() ? &hit : nullptr;
}

std::string weaponName(GunHit const* hit, ShotStamp const* shot, Player const& attacker) {
    if (hit) {
        if (auto name = TaczGateway::resolveGunDisplayName(hit->gunId); !name.empty()) return name;
        if (!hit->gunId.empty()) return hit->gunId;
        if (!hit->gunDisplayId.empty()) return hit->gunDisplayId;
    }
    if (shot && !shot->weaponName.empty()) return shot->weaponName;
    return TaczAdapter::resolveWeaponDisplayName(attacker);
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

using DamageCause = SharedTypes::Legacy::ActorDamageCause;

enum class HurtDecision { Allow, Reject, SuppressExplosionMotion };

HurtDecision interceptHurt(Actor& actor, ActorDamageSource const& source, DamageActors const& actors, float damage) {
    auto& rooms = RoomManager::getInstance();
    auto const tick = rooms.currentTick();
    auto* victim = asPlayer(&actor);
    auto const defender = findParticipant(rooms, victim);
    auto const aggressor = findParticipant(rooms, actors.attacker);
    auto const* projectile = actors.projectile;
    bool const isGun = projectile && projectile->getTypeName() == "tacz:bullet";
    auto const* shot = isGun ? findShot(*projectile) : nullptr;
    // TaCZ falls back to a source without a child/owner when the shooter no
    // longer exists. Entity explosions still must not cross into room combat.
    bool const entityDamage = actors.isEntity || source.mCause == DamageCause::EntityExplosion;
    if (denyDamage(actor, actors.attacker, defender, aggressor, entityDamage, tick)
        || (isGun && (shot || defender.room || aggressor.room) && !hitHasRoomProvenance(shot, aggressor, defender, tick))
        || (!isGun && actors.isChild && defender.room && defender.room->config().mode == GameModeType::SearchAndDestroy)) {
        return HurtDecision::SuppressExplosionMotion;
    }
    if (!defender.room) return HurtDecision::Allow;
    if (!std::isfinite(damage) || damage <= 0.0f) return HurtDecision::Reject;

    bool const attackedOther = actors.attacker && actors.attacker != victim;
    if (attackedOther) {
        aggressor.room->markPlayerActive(aggressor.uuid, tick);
        aggressor.room->clearSpawnProtection(aggressor.uuid);
    }

    float const health = currentHealth(*victim);
    if (health <= 0.0f) return HurtDecision::Reject;
    defender.room->recordDamage(defender.uuid, attackedOther ? aggressor.uuid : std::string{}, std::min(damage, health), tick);
    auto const* hit = source.mCause != DamageCause::EntityExplosion ? findGunHit(*victim, actors, tick) : nullptr;
    if (hit && attackedOther && !BotManager::getInstance().isBotUuid(aggressor.uuid)) {
        (void)net::ServerNetGateway::getInstance().sendHitMarker(*actors.attacker, hit->isHeadShot, damage >= health,
                                                                std::min(damage, health));
    }
    if (damage < health) return HurtDecision::Allow;

    // TaCZ may apply normal and armour-piercing stages separately. Once the first
    // lethal stage updates Room, neither the second stage nor splash can kill twice.
    auto* killer = attackedOther ? actors.attacker : nullptr;
    auto name = killer ? weaponName(hit, shot, *killer) : std::string{};
    auto reward = shot ? shot->ammoReward : TaczAdapter::AmmoReward{};
    // Room cancels reload before replacing the victim's equipment, including deaths not initiated here.
    defender.room->handlePlayerLethalHit(actor.getLevel(), *victim, killer, hit && hit->isHeadShot, name, tick, &reward, hit ? hit->gunId : std::string{});
    return HurtDecision::SuppressExplosionMotion;
}

LL_TYPE_INSTANCE_HOOK(
    ArenaExplosionMotionHook,
    ll::memory::HookPriority::Normal,
    Actor,
    &Actor::$lerpMotion,
    void,
    Vec3 const& delta
) {
    if (!explosionMotion.empty() && isPlayer()) {
        auto const it = explosionMotion.find(getOrCreateUniqueID().rawID);
        if (it != explosionMotion.end()) {
            bool const suppress = it->second == RoomManager::getInstance().currentTick();
            explosionMotion.erase(it);
            if (suppress) return;
        }
    }
    origin(delta);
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
    auto const actors = resolveDamageActors(getLevel(), source);
    auto const result = interceptHurt(*this, source, actors, damage);
    if (result == HurtDecision::Allow) return origin(source, damage, params);
    if (result == HurtDecision::SuppressExplosionMotion && source.mCause == DamageCause::EntityExplosion) {
        explosionMotion.insert_or_assign(getOrCreateUniqueID().rawID, RoomManager::getInstance().currentTick());
    }
    return blockedHit();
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
    if (!isPlayer()) {
        auto const actors = resolveDamageActors(getLevel(), source);
        if (interceptHurt(*this, source, actors, damage) != HurtDecision::Allow) return blockedHit();
    }
    return origin(source, damage, params);
}

void onNativeDeath(ll::event::PlayerDieEvent& event) {
    auto& player = event.self();
    auto& rooms = RoomManager::getInstance();
    auto const defender = findParticipant(rooms, &player);
    if (!defender.room || !ArenaProtector::getInstance().shouldBlockDrop(player)) return;

    // A bypass of the lethal hurt hook can still reach Player::die. Attribute
    // only an exact matching approved gun hit, and never count the same life twice.
    auto const tick = rooms.currentTick();
    auto const actors = resolveDamageActors(player.getLevel(), event.source());
    if (defender.canFight() && event.source().mCause != DamageCause::EntityExplosion) {
        if (auto const* hit = findGunHit(player, actors, tick)) {
            auto const aggressor = findParticipant(rooms, actors.attacker);
            auto const* shot = findShot(*actors.projectile);
            if (hitHasRoomProvenance(shot, aggressor, defender, tick)) {
                auto name = weaponName(hit, shot, *actors.attacker);
                auto reward = shot->ammoReward;
                auto const headshot = hit->isHeadShot;
                gunHits.erase(player.getOrCreateUniqueID().rawID);
                defender.room->handlePlayerLethalHit(player.getLevel(), player, actors.attacker, headshot, name, tick, &reward, hit ? hit->gunId : std::string{});
            }
        }
    }

    // The event is non-cancellable. Never leave room gear to be dropped by the
    // remaining vanilla death path.
    PlayerStateReconciler::clearPlayerInventoryAndEffects(player);
}

} // namespace

struct CombatEngine::Impl {
    std::vector<ll::event::ListenerPtr> listeners;
    bool playerHurtHookInstalled = false;
    bool actorHurtHookInstalled  = false;
    bool projectileHookInstalled = false;
    bool explosionMotionHookInstalled = false;
    bool gatewayCleanupPending = false;
    bool enabled = false;
};

CombatEngine& CombatEngine::getInstance() {
    static CombatEngine instance;
    return instance;
}

CombatEngine::CombatEngine() : mImpl(std::make_unique<Impl>()) {}

CombatEngine::~CombatEngine() { disable(); }

void CombatEngine::enable() {
    if (mImpl->enabled) return;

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
        install.operator()<ArenaExplosionMotionHook>(mImpl->explosionMotionHookInstalled, "Actor::$lerpMotion");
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
        mImpl->gatewayCleanupPending = true; // Also retry teardown after a partial registration failure.
        if (!TaczGateway::registerEventHandlers({
                .onGunHurtPre = onGunHurtPre,
                .onGunShoot = onGunShoot,
                .shouldBlockReload = [](Actor const& actor) {
                    return actor.isPlayer() && ArenaProtector::getInstance().playerState(static_cast<Player const&>(actor)).isInspecting;
                },
                .onAmmoHitBlock = onAmmoHitBlock,
            })) throw std::runtime_error("Unable to register TaCZ combat event handlers");
        mImpl->enabled = true;
    } catch (...) {
        disable();
        throw;
    }
}

void CombatEngine::disable() {
    mImpl->enabled = false;
    if (mImpl->gatewayCleanupPending) {
        mImpl->gatewayCleanupPending = !TaczGateway::unregisterEventHandlers();
        if (mImpl->gatewayCleanupPending) logger().error("TaCZ combat listener cleanup incomplete; delivery is disabled");
    }
    if (!mImpl->listeners.empty()) {
        auto& bus = ll::event::EventBus::getInstance();
        for (auto const& listener : mImpl->listeners) {
            if (listener) bus.removeListener(listener);
        }
        mImpl->listeners.clear();
    }
    auto uninstall = []<class Hook>(bool& installed, char const* name) {
        if (!installed) return;
        if (Hook::unhook()) installed = false;
        else logger().error("Unable to remove combat hook {}", name);
    };
    uninstall.operator()<ArenaExplosionMotionHook>(mImpl->explosionMotionHookInstalled, "Actor::$lerpMotion");
    uninstall.operator()<TaczProjectileSpawnHook>(mImpl->projectileHookInstalled, "CommandUtils::spawnEntityAt");
    uninstall.operator()<ArenaActorHurtHook>(mImpl->actorHurtHookInstalled, "Actor::hurt");
    uninstall.operator()<ArenaPlayerHurtHook>(mImpl->playerHurtHookInstalled, "Player::$_hurt");
    shots.clear();
    shotOrder.clear();
    gunHits.clear();
    ammoBlockHits.clear();
    observedTick.reset();
    explosionMotion.clear();
}

void CombatEngine::onServerTickEnd(std::uint64_t tick) {
    std::erase_if(explosionMotion, [tick](auto const& entry) { return entry.second <= tick; });
    if (observedTick && *observedTick <= tick) {
        gunHits.clear();
        ammoBlockHits.clear();
        observedTick.reset();
    }
}

bool CombatEngine::consumeAmmoBlockHit(BlockSource const& region, BlockPos const& pos) {
    if (ammoBlockHits.empty()) return false;
    auto const it = ammoBlockHits.find({&region, pos.x, pos.y, pos.z});
    if (it == ammoBlockHits.end() || it->second.tick != RoomManager::getInstance().currentTick()) return false;
    it->second.hits.pop_back();
    if (it->second.hits.empty()) ammoBlockHits.erase(it);
    return true;
}

void CombatEngine::clearExplosionMotionSuppression(std::uint64_t tick) {
    std::erase_if(explosionMotion, [tick](auto const& entry) { return entry.second == tick; });
}

} // namespace gamemod_tacz
