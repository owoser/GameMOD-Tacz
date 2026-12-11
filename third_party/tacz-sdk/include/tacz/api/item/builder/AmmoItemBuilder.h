#pragma once

#include <algorithm>

#include "tacz/api/Macro.h"
#include "tacz/api/DefaultAssets.h"
#include "tacz/api/ResourceLocation.h"

class ItemStack;

namespace tacz::api::item::builder {

/// 弹药物品构建器：生成写好 `AmmoId` 的 `tacz:ammo` 物品堆。构建会创建 `ItemStack`：请在游戏线程调用。
/// 对应 Java：com.tacz.guns.api.item.builder.AmmoItemBuilder
class AmmoItemBuilder {
    int              mCount = 1;
    ResourceLocation mAmmoId = DefaultAssets::defaultAmmoId();

    AmmoItemBuilder() = default;

public:
    /// 创建一个新的构建器：数量 1，弹药 ID 默认为 `tacz:762x39`（同 Java）。
    [[nodiscard]] static AmmoItemBuilder create() { return AmmoItemBuilder{}; }

    /// 设置物品数量，小于 1 时取 1；不按弹药的堆叠上限钳值。
    AmmoItemBuilder& setCount(int count) {
        mCount = (std::max)(count, 1);
        return *this;
    }

    /// 设置弹药 ID（写入 `AmmoId`，不校验是否已注册）。
    AmmoItemBuilder& setId(ResourceLocation id) {
        mAmmoId = std::move(id);
        return *this;
    }

    /// 构建弹药物品堆。弹药 ID 为空或物品类型 `tacz:ammo` 不存在（行为包未加载）时返回空物品。
    TACZ_NDAPI ItemStack build() const;
};

} // namespace tacz::api::item::builder
