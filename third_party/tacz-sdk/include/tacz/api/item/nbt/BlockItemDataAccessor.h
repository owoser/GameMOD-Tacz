#pragma once

#include <string_view>

#include "tacz/api/item/IBlock.h"

namespace tacz::api::item::nbt {

/// TaCZ 方块物品的 NBT 键名常量；读写函数继承自 `IBlock`。
/// 对应 Java：com.tacz.guns.api.item.nbt.BlockItemDataAccessor
struct BlockItemDataAccessor : public IBlock {
    /// 方块 ID（字符串，资源 id），如 `"tacz:gun_smith_table"`。
    static constexpr std::string_view BLOCK_ID = "BlockId";
};

} // namespace tacz::api::item::nbt
