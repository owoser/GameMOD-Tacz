#pragma once

#include <algorithm>

#include "tacz/api/Macro.h"
#include "tacz/api/DefaultAssets.h"
#include "tacz/api/ResourceLocation.h"

class ItemStack;

namespace tacz::api::item::builder {

/// 配件物品构建器：生成写好 `AttachmentId` 的 `tacz:attachment` 物品堆。构建会创建 `ItemStack`：请在游戏线程调用。
/// 对应 Java：com.tacz.guns.api.item.builder.AttachmentItemBuilder
class AttachmentItemBuilder {
    int              mCount = 1;
    ResourceLocation mAttachmentId = DefaultAssets::defaultAttachmentId();

    AttachmentItemBuilder() = default;

public:
    /// 创建一个新的构建器：数量 1，配件 ID 默认为 `tacz:sight_sro_dot`（同 Java）。
    [[nodiscard]] static AttachmentItemBuilder create() { return AttachmentItemBuilder{}; }

    /// 设置物品数量，小于 1 时取 1。
    AttachmentItemBuilder& setCount(int count) {
        mCount = (std::max)(count, 1);
        return *this;
    }

    /// 设置配件 ID（写入 `AttachmentId`，不校验是否已注册）。
    AttachmentItemBuilder& setId(ResourceLocation id) {
        mAttachmentId = std::move(id);
        return *this;
    }

    /// 构建配件物品堆，只写 `AttachmentId`（没有 `ZoomNumber` 等其他标签）。
    /// 配件 ID 为空或物品类型 `tacz:attachment` 不存在（行为包未加载）时返回空物品。
    TACZ_NDAPI ItemStack build() const;
};

} // namespace tacz::api::item::builder
