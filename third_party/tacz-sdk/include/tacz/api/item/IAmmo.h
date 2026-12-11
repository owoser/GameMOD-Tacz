#pragma once

#include <optional>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"

class ItemStackBase;

namespace tacz::api::item {

/// 弹药物品的 NBT 访问接口（NBT 键名见 `nbt::AmmoItemDataAccessor`）。
/// 与 Java 不同：基岩版没有 `IAmmo` 物品类，这里全部是对 `ItemStackBase` 操作的静态函数；纯 NBT 读写双端可用。
/// 对应 Java：com.tacz.guns.api.item.IAmmo
class IAmmo {
public:
    /// 物品是否为 TaCZ 弹药：不是弹药盒，且 NBT 里有可解析的 `AmmoId` 字符串（不检查物品类型和 id 是否已注册）。
    /// 对应 Java 的 `IAmmo.getIAmmoOrNull(stack) != null`。
    TACZ_NDAPI static bool                            isAmmo(ItemStackBase const& stack);
    /// 获取弹药 ID（NBT `AmmoId`）。
    /// 与 Java 不同：不是弹药（没有或无法解析 `AmmoId`、或是弹药盒）时返回 `nullopt`，Java 返回 `tacz:empty`。
    TACZ_NDAPI static std::optional<ResourceLocation> getAmmoId(ItemStackBase const& ammo);
    /// 设置弹药 ID（写入 `AmmoId`，不校验是否已注册）。空物品不做任何事。
    TACZ_API static void                              setAmmoId(ItemStackBase& ammo, ResourceLocation const& ammoId);
    /// 弹药是否属于这把枪：枪包里该枪的 `ammo` 与弹药的 `AmmoId` 相同。任一方无 ID、枪包未加载或枪未注册时为 false。
    TACZ_NDAPI static bool                            isAmmoOfGun(ItemStackBase const& gun, ItemStackBase const& ammo);
};

} // namespace tacz::api::item
