#pragma once

#include <string_view>

#include "tacz/api/item/IAmmo.h"

namespace tacz::api::item::nbt {

/// 弹药物品的 NBT 键名常量；读写函数继承自 `IAmmo`。
/// 对应 Java：com.tacz.guns.api.item.nbt.AmmoItemDataAccessor
struct AmmoItemDataAccessor : public IAmmo {
    /// 弹药 ID（字符串，资源 id），如 `"tacz:762x39"`。
    static constexpr std::string_view AMMO_ID_TAG = "AmmoId";
};

} // namespace tacz::api::item::nbt
