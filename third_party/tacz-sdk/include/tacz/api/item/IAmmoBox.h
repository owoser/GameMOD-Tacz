#pragma once

#include <optional>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"

class ItemStackBase;

namespace tacz::api::item {

/// 子弹盒（弹药盒）物品的 NBT 访问接口（NBT 键名见 `nbt::AmmoBoxItemDataAccessor`）。
/// 基岩版的子弹盒是物品 `tacz:ammo_box`；所有 setter 只在物品确实是子弹盒时生效，且只写自己的那个标签。
/// 与 Java 不同：这里是对 `ItemStackBase` 操作的静态函数，Java 里返回 `ItemStack` 的 setter 在这里返回 `void`
/// （原地修改）。纯 NBT 读写双端可用。
/// 对应 Java：com.tacz.guns.api.item.IAmmoBox
class IAmmoBox {
public:
    /// 物品是否为子弹盒：物品类型名为 `tacz:ammo_box`。
    TACZ_NDAPI static bool                            isAmmoBox(ItemStackBase const& stack);
    /// 获取子弹盒中的子弹 ID（NBT `AmmoId`）。
    /// 与 Java 不同：不是子弹盒、没有 ID 或 ID 为 `tacz:empty` 时返回 `nullopt`（Java 返回 `tacz:empty`）。
    TACZ_NDAPI static std::optional<ResourceLocation> getAmmoId(ItemStackBase const& ammoBox);
    /// 设置子弹盒中子弹的 ID（写入 `AmmoId`）。不是子弹盒时不做任何事。
    TACZ_API static void setAmmoId(ItemStackBase& ammoBox, ResourceLocation const& ammoId);

    /// 获取子弹盒中的子弹数量（NBT `AmmoCount`）：无限/全种类无限子弹盒返回 `INT_MAX`；读取时负数视为 0，没有时为 0。
    TACZ_NDAPI static int  getAmmoCount(ItemStackBase const& ammoBox);
    /// 设置子弹盒中子弹数量（写入 `AmmoCount`）：无限子弹盒（`isCreative`）总是写入 `INT_MAX`，否则原样写入，
    /// 不钳值、不检查容量（同 Java）。不是子弹盒时不做任何事。
    TACZ_API static void   setAmmoCount(ItemStackBase& ammoBox, int count);

    /// 子弹盒中的子弹是否属于这把枪：全种类无限子弹盒对任何枪（`IGun::isGun`）都为真；否则比较盒内 `AmmoId`
    /// 与枪包里该枪的 `ammo`。不是子弹盒、无 ID、枪包未加载或枪未注册时为 false。
    TACZ_NDAPI static bool isAmmoBoxOfGun(ItemStackBase const& gun, ItemStackBase const& ammoBox);

    /// 原样读取子弹盒的整数标签 `Level`，缺失时或传入非子弹盒时返回 0。
    /// 游戏按 0..2（铁 / 金 / 钻石）三档计算容量和外观。
    TACZ_NDAPI static int  getAmmoLevel(ItemStackBase const& ammoBox);
    /// 设置子弹盒的等级（写入 `Level`），负数钳为 0，不钳上限。不是子弹盒时不做任何事。
    TACZ_API static void   setAmmoLevel(ItemStackBase& ammoBox, int ammoLevel);

    /// 是否是无限子弹盒（NBT 字节标签 `Creative`）。
    TACZ_NDAPI static bool isCreative(ItemStackBase const& ammoBox);
    /// 是否是全种类无限子弹盒（NBT 字节标签 `AllTypeCreative`）。
    TACZ_NDAPI static bool isAllTypeCreative(ItemStackBase const& ammoBox);
    /// 把子弹盒设为无限：`isAllType` 为真时设 `AllTypeCreative` 并移除 `Creative`，否则设 `Creative` 并移除
    /// `AllTypeCreative`。不会改写 `AmmoCount`。不是子弹盒时不做任何事。
    TACZ_API static void   setCreative(ItemStackBase& ammoBox, bool isAllType);
};

} // namespace tacz::api::item
