#include "arena/PlayerStateReconciler.h"

#include "integration/HologramLibFacade.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/world/actor/player/AbilitiesIndex.h"
#include "mc/world/actor/player/AbilitiesLayer.h"
#include "mc/world/actor/player/Ability.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/LayeredAbilities.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/PlayerUISlot.h"
#include "mc/world/attribute/BaseAttributeMap.h"
#include "mc/world/attribute/SharedAttributes.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/dimension/DimensionType.h"

#include <array>

namespace gamemod_tacz {
namespace {
using ArmorSlot = SharedTypes::Legacy::ArmorSlot;
constexpr std::array kArmorSlots{ArmorSlot::Head, ArmorSlot::Torso, ArmorSlot::Legs, ArmorSlot::Feet};
constexpr std::array kModeOverrides{
    AbilitiesIndex::Flying, AbilitiesIndex::MayFly, AbilitiesIndex::NoClip, AbilitiesIndex::Invulnerable,
    AbilitiesIndex::Build, AbilitiesIndex::Mine, AbilitiesIndex::Instabuild,
    AbilitiesIndex::AttackPlayers, AbilitiesIndex::AttackMobs,
};

void clearModeOverrides(LayeredAbilities& abilities) {
    // Leave permissions and unrelated abilities (e.g. Muted/OperatorCommands) alone.
    for (auto layer = 0; layer < static_cast<int>(AbilitiesLayer::Count); ++layer) {
        auto const index = static_cast<AbilitiesLayer>(layer);
        if (index == AbilitiesLayer::Base) continue;
        for (auto const ability : kModeOverrides) abilities.getAbility(index, ability).mType = Ability::Type::Unset;
    }
}

void reconcileModeAbilities(Player& player, bool creative) {
    auto& abilities = player.getAbilities();
    clearModeOverrides(abilities);
    if (!creative) abilities.setAbility(AbilitiesIndex::Flying, false);
    abilities.setAbility(AbilitiesIndex::NoClip, false);
    abilities.setAbility(AbilitiesIndex::Invulnerable, creative);
    abilities.setAbility(AbilitiesIndex::Instabuild, creative);
    abilities.setAbility(AbilitiesIndex::Build, creative);
    abilities.setAbility(AbilitiesIndex::Mine, creative);
    abilities.setAbility(AbilitiesIndex::AttackPlayers, true);
    abilities.setAbility(AbilitiesIndex::AttackMobs, true);
    // These LL setters write Base. The Player wrapper also updates Canfly and sends both client packets.
    player.setAbility(AbilitiesIndex::MayFly, creative);
}
} // namespace

void PlayerStateReconciler::clearPlayerInventoryAndEffects(Player& player) {
    auto const& empty = ItemStack::EMPTY_ITEM();
    player.stopUsingItem();
    player.setPlayerUIItem(PlayerUISlot::CursorSelected, empty, false);
    // Clear crafting inputs too: they must not come back into the hotbar when the inventory closes.
    for (int slot = static_cast<int>(PlayerUISlot::Crafting2x2Input1);
         slot <= static_cast<int>(PlayerUISlot::Crafting2x2Input4); ++slot) {
        player.setPlayerUIItem(static_cast<PlayerUISlot>(slot), empty, false);
    }
    player.getInventory().clearInventory(-1);
    for (auto const slot : kArmorSlots) player.setArmor(slot, empty);
    player.setOffhandSlot(empty);
    player.removeAllEffects();
    player.stopFire();
    player.setInvisible(false);
    player.refreshInventory();
}

void PlayerStateReconciler::resetPlayerToLobby(Player& player, Location const& lobbySpawn) {
    HologramLibFacade::getInstance().cleanupPlayer(player.getRealName());
    clearPlayerInventoryAndEffects(player);
    player.setPlayerGameType(GameType::Adventure);
    // setPlayerGameType can be a no-op if already in Adventure; scrub spectator state either way.
    reconcileModeAbilities(player, false);
    // The server exposes a const view of this live mutable actor-owned map.
    auto* const attributes = const_cast<BaseAttributeMap*>(player.getAttributes().get());
    (void)attributes->setCurrentValue(SharedAttributes::HEALTH(), static_cast<float>(player.getMaxHealth()));
    (void)attributes->setCurrentValue(Player::HUNGER(), 20.0f);
    (void)attributes->setCurrentValue(Player::SATURATION(), 20.0f);
    (void)attributes->setCurrentValue(Player::EXHAUSTION(), 0.0f);
    player.setFallDistance(0.0f);
    player.teleport(Vec3{lobbySpawn.x, lobbySpawn.y, lobbySpawn.z}, DimensionType{lobbySpawn.dimension},
                    Vec2{lobbySpawn.pitch, lobbySpawn.yaw});
}

void PlayerStateReconciler::restoreCreativeCapabilities(Player& player) {
    if (player.getPlayerGameType() == GameType::Creative) reconcileModeAbilities(player, true);
}

void PlayerStateReconciler::reconcileOnJoin(
    Player& player, Location const& lobbySpawn, bool isOp, std::function<void(Player&)> equipLobbyCallback
) {
    if (isOp) return;
    resetPlayerToLobby(player, lobbySpawn);
    if (equipLobbyCallback) {
        equipLobbyCallback(player);
        player.refreshInventory();
    }
}

} // namespace gamemod_tacz
