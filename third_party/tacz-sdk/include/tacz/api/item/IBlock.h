#pragma once

#include <optional>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"

class ItemStackBase;

namespace tacz::api::item {

/// TaCZ 方块物品（枪械工作台等）的 NBT 访问接口（NBT 键名见 `nbt::BlockItemDataAccessor`）。
/// 与 Java 不同：这里是对 `ItemStackBase` 操作的静态函数；纯 NBT 读写，双端可用。
/// 对应 Java：com.tacz.guns.api.item.IBlock
class IBlock {
public:
    /// 物品是否带有 TaCZ 方块 ID：NBT 里有可解析的 `BlockId` 字符串（不检查物品类型和 id 是否已注册）。
    /// Java 没有这个方法（对应 `stack.getItem() instanceof IBlock`）。
    TACZ_NDAPI static bool                            isTaczBlock(ItemStackBase const& stack);
    /// 获取方块 ID（NBT `BlockId`）。
    /// 与 Java 不同：没有或无法解析时返回 `nullopt`（Java 返回 `tacz:empty`）。
    TACZ_NDAPI static std::optional<ResourceLocation> getBlockId(ItemStackBase const& block);
    /// 设置方块 ID（写入 `BlockId`）。空物品不做任何事。
    TACZ_API static void                              setBlockId(ItemStackBase& block, ResourceLocation const& blockId);
};

} // namespace tacz::api::item
