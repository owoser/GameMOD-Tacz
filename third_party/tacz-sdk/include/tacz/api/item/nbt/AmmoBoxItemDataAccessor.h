#pragma once

#include <string_view>

#include "tacz/api/item/IAmmoBox.h"

namespace tacz::api::item::nbt {

/// 子弹盒物品的 NBT 键名常量；读写函数继承自 `IAmmoBox`。
/// 对应 Java：com.tacz.guns.api.item.nbt.AmmoBoxItemDataAccessor
struct AmmoBoxItemDataAccessor : public IAmmoBox {
    /// 盒内子弹 ID（字符串，资源 id）；没有或为 `tacz:empty` 表示空盒。
    static constexpr std::string_view AMMO_ID_TAG          = "AmmoId";
    /// 盒内子弹数量（整数）；无限子弹盒固定为 `INT_MAX`。
    static constexpr std::string_view AMMO_COUNT_TAG       = "AmmoCount";
    /// 是否为无限子弹盒（字节布尔）。
    static constexpr std::string_view CREATIVE_TAG         = "Creative";
    /// 是否为全种类无限子弹盒（字节布尔），可供任何枪使用。
    static constexpr std::string_view ALL_TYPE_CREATIVE_TAG = "AllTypeCreative";
    /// 子弹盒等级（整数，从 0 开始：铁 / 金 / 钻石），决定容量。
    static constexpr std::string_view LEVEL_TAG            = "Level";
};

} // namespace tacz::api::item::nbt
