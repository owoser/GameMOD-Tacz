#include "combat/CombatEngine.h"

#include "combat/ArenaProtector.h"
#include "integration/TaczAdapter.h"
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
#include "mc/legacy/ActorUniqueID.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/Actor.h"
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
#include <stdexcept>
#include <string>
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

    [[nodiscard]] bool canFight() const {
        return room && room->state() == RoomState::InGame && member && member->alive && !member->inGunsmithSandbox
            && member->team != TeamId::Spectator;
    }
};

Participant findParticipant(RoomManager& rooms, Player const* player) {
    if (!player) return {};
    auto  uuid   = player->getUuid().asString();
    auto* room   = rooms.findPlayerRoom(uuid);
    auto* member = room ? room->findPlayer(uuid) : nullptr;
    return {std::move(uuid), room, member};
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
        false,
        killer ? TaczAdapter::resolveWeaponDisplayName(*killer) : std::string{},
        tick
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

struct CombatEngine::Impl {
    std::vector<ll::event::ListenerPtr> listeners;
    bool playerHurtHookInstalled = false;
    bool actorHurtHookInstalled  = false;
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
    if (mImpl->actorHurtHookInstalled && ArenaActorHurtHook::unhook()) mImpl->actorHurtHookInstalled = false;
    if (mImpl->playerHurtHookInstalled && ArenaPlayerHurtHook::unhook()) mImpl->playerHurtHookInstalled = false;
}

} // namespace gamemod_tacz
