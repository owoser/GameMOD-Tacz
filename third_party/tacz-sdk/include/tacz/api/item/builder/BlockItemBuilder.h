#pragma once

#include <algorithm>

#include "tacz/api/Macro.h"
#include "tacz/api/DefaultAssets.h"
#include "tacz/api/ResourceLocation.h"

class ItemStack;

namespace tacz::api::item::builder {

/// TaCZ 方块物品构建器：生成写好 `BlockId` 的方块物品堆。构建会创建 `ItemStack`：请在游戏线程调用。
/// 与 Java 不同：Java 的 `create(ItemLike blockItem)` 需要传入方块物品；这里没有该参数，物品固定为
/// `tacz:gun_smith_table`，不同的工作台靠 `BlockId` 区分。
/// 对应 Java：com.tacz.guns.api.item.builder.BlockItemBuilder
class BlockItemBuilder {
    int              mCount = 1;
    ResourceLocation mBlockId = DefaultAssets::defaultBlockId();

    BlockItemBuilder() = default;

public:
    /// 创建一个新的构建器：数量 1，方块 ID 默认为 `tacz:gun_smith_table`（同 Java）。
    [[nodiscard]] static BlockItemBuilder create() { return BlockItemBuilder{}; }

    /// 设置物品数量，小于 1 时取 1。
    BlockItemBuilder& setCount(int count) {
        mCount = (std::max)(count, 1);
        return *this;
    }

    /// 设置方块 ID（写入 `BlockId`，不校验是否已注册）。
    BlockItemBuilder& setId(ResourceLocation id) {
        mBlockId = std::move(id);
        return *this;
    }

    /// 构建 `tacz:gun_smith_table` 物品堆并写入 `BlockId`。
    /// 方块 ID 为空或该物品类型不存在（行为包未加载）时返回空物品。
    TACZ_NDAPI ItemStack build() const;
};

} // namespace tacz::api::item::builder
