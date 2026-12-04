#pragma once

#include "armory/LoadoutTypes.h"
#include "core/Config.h"
#include "room/RoomTypes.h"

#include "mc/world/item/ItemStack.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class CompoundTag;
class ItemStackBase;

namespace gamemod_tacz::TaczNbtCodec {

inline constexpr std::string_view kSandboxMarkerKey = "gamemod_tacz_sandbox";
inline constexpr std::string_view kActionTagKey     = "gamemod_action";
inline constexpr std::string_view kItemLockKey      = "minecraft:item_lock";

[[nodiscard]] std::string                encodeItemStack(ItemStack const& stack);
[[nodiscard]] std::optional<ItemStack>   decodeItemStack(std::string const& b64);
[[nodiscard]] std::vector<uint8_t>       encodeItemStackBinary(ItemStack const& stack);
[[nodiscard]] std::optional<ItemStack>   decodeItemStackBinary(std::vector<uint8_t> const& bin);

// Works with both ItemStackBase::mUserData and outer ItemStack::save() CompoundTag ("tag" sub-compound).
[[nodiscard]] std::optional<TaczGunMeta> extractGunMeta(CompoundTag const& tag);
[[nodiscard]] std::optional<TaczGunMeta> extractGunMeta(ItemStackBase const& stack);

[[nodiscard]] std::optional<std::string> extractAttachmentId(CompoundTag const& tag);
[[nodiscard]] std::optional<std::string> extractAttachmentId(ItemStackBase const& stack);

[[nodiscard]] std::optional<std::string> extractAmmoId(CompoundTag const& tag);
[[nodiscard]] std::optional<std::string> extractAmmoId(ItemStackBase const& stack);

[[nodiscard]] bool isTaczGun(ItemStackBase const& stack, TaczConfig const& cfg = {});
[[nodiscard]] bool isTaczAttachment(ItemStackBase const& stack, TaczConfig const& cfg = {});
[[nodiscard]] bool isTaczAmmo(ItemStackBase const& stack, TaczConfig const& cfg = {});
[[nodiscard]] bool isTaczAmmoBox(ItemStackBase const& stack, TaczConfig const& cfg = {});

[[nodiscard]] std::optional<std::string> composeCustomizedGun(
    std::string const&                                   baseGunNbtB64,
    std::array<std::string, kAttachmentSlotCount> const& targetAttachmentIds,
    std::vector<ArmoryItem> const&                       armoryItems,
    std::string const&                                   fireModeOverride,
    std::string&                                         outError
);

[[nodiscard]] ItemStack createAmmoBox(
    std::string const& ammoId,
    int                totalRounds,
    int                level = 1,
    TaczConfig const&  cfg   = {}
);

[[nodiscard]] ItemStack createAmmoStack(
    std::string const& ammoId,
    int                count,
    TaczConfig const&  cfg = {}
);

[[nodiscard]] ItemStack createTaggedUtilityItem(
    std::string const&              itemId,
    std::string const&              displayName,
    std::vector<std::string> const& lore,
    std::string const&              tagKey,
    std::string const&              tagValue,
    bool                            lockInSlot = true
);

[[nodiscard]] std::optional<std::string> readCustomTag(ItemStackBase const& stack, std::string const& tagKey);

void               markSandboxItem(ItemStack& stack);
void               clearSandboxMarker(ItemStack& stack);
[[nodiscard]] bool isSandboxItem(ItemStackBase const& stack);

[[nodiscard]] ItemStack createTeamHelmet(TeamId team);

} // namespace gamemod_tacz::TaczNbtCodec
