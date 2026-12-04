#pragma once

#include "core/Types.h"

#include "mc/world/item/ItemStack.h"

#include <string>
#include <vector>

class Level;
class Player;

namespace gamemod_tacz {

class ArmoryManager;

namespace TaczAdapter {

[[nodiscard]] bool isTaczLoaded();

[[nodiscard]] std::string resolveWeaponDisplayName(Player const& attacker);

bool giveBonusMagOnKill(Player& killer, ArmoryManager const& armory);

[[nodiscard]] std::vector<ItemStack>
readChestContents(Level& level, BlockLocation const& loc, std::string& outError);

} // namespace TaczAdapter

} // namespace gamemod_tacz
