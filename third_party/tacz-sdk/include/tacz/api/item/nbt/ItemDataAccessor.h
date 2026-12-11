#pragma once

#include <string_view>

namespace tacz::api::item::nbt {

/// 物品通用 NBT 键名常量。
/// Java 1.2.0 中同名文件是空的；这里只放了一个基岩版补充的常量。
/// 对应 Java：com.tacz.guns.api.item.nbt.ItemDataAccessor
struct ItemDataAccessor {
    /// 自定义显示（皮肤）ID 的键名，与 `GunItemDataAccessor::GUN_DISPLAY_ID_TAG` 相同（`"GunDisplayId"`）。
    static constexpr std::string_view CUSTOM_DISPLAY_ID_TAG = "GunDisplayId";
};

} // namespace tacz::api::item::nbt
