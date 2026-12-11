#pragma once

#include "mc/world/item/ItemStack.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

class Actor;
class BlockSource;
class ItemStackBase;

namespace gamemod_tacz::TaczGateway {

// Event pointers are borrowed; only use them during the synchronous callback.
struct GunHurtPreContext {
    Actor*      bullet             = nullptr;
    Actor*      victim             = nullptr;
    Actor*      attacker           = nullptr;
    std::string gunId;
    std::string gunDisplayId;
    float       baseAmount         = 0.0f; // Before applying the headshot multiplier.
    bool        isHeadShot         = false;
    float       headshotMultiplier = 1.0f;
    bool        cancel             = false;
};

struct GunKillContext {
    Actor*      victim             = nullptr;
    Actor*      attacker           = nullptr;
    std::string gunId;
    std::string gunDisplayId;
    float       baseDamage         = 0.0f; // Already includes the headshot multiplier if applicable.
    bool        isHeadShot         = false;
    float       headshotMultiplier = 1.0f;
};

struct GunShootContext {
    Actor*               shooter  = nullptr;
    ItemStackBase const* gunStack = nullptr;
    bool                 cancel   = false;
};

struct AmmoHitBlockContext {
    BlockSource* region = nullptr;
    Actor*       bullet = nullptr;
    int          x      = 0;
    int          y      = 0;
    int          z      = 0;
    std::string  gunId;
    std::string  ammoId;
};

struct EventCallbacks {
    // Only cancel is written back to TaCZ; other context fields are observational.
    std::function<void(GunHurtPreContext&)>        onGunHurtPre;
    std::function<void(GunKillContext const&)>     onGunKill;
    std::function<void(GunShootContext&)>          onGunShoot;
    std::function<bool(Actor const&)>             shouldBlockReload;
    // Telemetry only: do not mutate the observed region or projectile.
    std::function<void(AmmoHitBlockContext const&)> onAmmoHitBlock;
};

// Registry presence, not a guarantee that packs or event emitters are ready.
[[nodiscard]] bool isTaczLoaded();
// Type/identity tests do not imply that the ID is registered or whitelisted.
[[nodiscard]] bool isGunItem(ItemStackBase const& stack);
[[nodiscard]] bool isAttachmentItem(ItemStackBase const& stack);
[[nodiscard]] bool isAmmoItem(ItemStackBase const& stack);
[[nodiscard]] bool isAmmoBoxItem(ItemStackBase const& stack);
[[nodiscard]] std::string getGunId(ItemStackBase const& stack);
[[nodiscard]] std::string getGunDisplayId(ItemStackBase const& stack);
[[nodiscard]] bool hasAttachmentLock(ItemStackBase const& stack);
void setAttachmentLock(ItemStackBase& stack, bool locked);
// Pack compatibility only; call sites must also enforce their own whitelist/lock policy.
[[nodiscard]] bool allowAttachment(ItemStackBase const& gunStack, ItemStackBase const& attStack);
// Magazine capacity excludes the chamber; 0 denotes an unavailable capacity.
[[nodiscard]] int queryEffectiveMaxAmmo(ItemStackBase const& gunStack);
[[nodiscard]] int getCurrentAmmoCount(ItemStackBase const& gunStack);
void setCurrentAmmoCount(ItemStackBase& gunStack, int count);
[[nodiscard]] ItemStack buildGunStack(std::string_view gunId, int ammoCount, bool locked);
[[nodiscard]] ItemStack buildAttachmentStack(std::string_view attachmentId);
[[nodiscard]] ItemStack buildAmmoBoxStack(std::string_view ammoId, int count, int level);
[[nodiscard]] std::string resolveGunAmmoId(std::string_view gunId);
// The gunpack index's name, which may be a translation key; empty if unavailable.
[[nodiscard]] std::string resolveGunDisplayName(std::string_view gunId);
[[nodiscard]] int resolveAmmoMaxStackSize(std::string_view ammoId);

// Use these on the server thread with a server-side player or simulated player.
void cancelReload(Actor& actor);
void botInitialData(Actor& actor);
void botDraw(Actor& actor);
void botAim(Actor& actor, bool aiming);
[[nodiscard]] bool botShoot(Actor& actor, float pitch, float yaw);
void botReload(Actor& actor);
void botBolt(Actor& actor);
void botMelee(Actor& actor);
[[nodiscard]] bool botIsReloading(Actor const& actor);
// -1 when unknown/unavailable; 0 when no cooldown remains.
[[nodiscard]] std::int64_t botShootCooldownMs(Actor const& actor);

// Lifecycle-thread calls only: register in enable() after TaCZ load(), unregister
// before disable/unload. Empty callbacks are not subscribed; re-register replaces
// the previous set. False signals a registration or cleanup failure.
[[nodiscard]] bool registerEventHandlers(EventCallbacks callbacks);
[[nodiscard]] bool unregisterEventHandlers();

} // namespace gamemod_tacz::TaczGateway
