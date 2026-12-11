#pragma once

#include "core/Types.h"

#include "mc/world/item/ItemStack.h"

#include <string>
#include <vector>

class Level;
class Player;

namespace gamemod_tacz {

namespace TaczAdapter {

struct AmmoReward {
    std::string ammoId;
    int rounds = 0;
    int stackLimit = 0;
};

// Legacy business entry points; SDK-facing code lives in TaczGateway.
[[nodiscard]] bool isTaczLoaded();

[[nodiscard]] std::string resolveWeaponDisplayName(Player const& attacker);
[[nodiscard]] AmmoReward resolveMagazineReward(Player const& shooter);

void giveBonusMagOnKill(Player& killer, AmmoReward const& reward);

[[nodiscard]] std::vector<ItemStack>
readChestContents(Level& level, BlockLocation const& loc, std::string& outError);

} // namespace TaczAdapter

} // namespace gamemod_tacz
