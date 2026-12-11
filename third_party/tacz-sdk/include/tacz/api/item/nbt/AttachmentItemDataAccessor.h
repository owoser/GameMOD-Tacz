#pragma once

#include <string_view>

#include "tacz/api/item/IAttachment.h"

class CompoundTag;

namespace tacz::api::item::nbt {

/// 配件物品的 NBT 键名常量和直接操作 `CompoundTag` 的辅助函数；物品级读写函数继承自 `IAttachment`。
/// 对应 Java：com.tacz.guns.api.item.nbt.AttachmentItemDataAccessor
struct AttachmentItemDataAccessor : public IAttachment {
    /// 配件 ID（字符串，资源 id）。
    static constexpr std::string_view ATTACHMENT_ID_TAG = "AttachmentId";
    /// 配件皮肤 ID（字符串，资源 id），Java 中已废弃。
    static constexpr std::string_view SKIN_ID_TAG       = "Skin";
    /// 瞄具当前缩放倍率的下标（整数）。
    static constexpr std::string_view ZOOM_NUMBER_TAG   = "ZoomNumber";
    /// 激光配件的自定义激光颜色（整数，RGB）。
    static constexpr std::string_view LASER_COLOR_TAG   = "LaserColor";

    /// 以下是直接操作标签的辅助函数，例如配合 `IGun::getAttachmentTag` 使用。
    /// 本函数：仅检查给定的标签是否有字符串 `AttachmentId`，不校验该配件是否存在。
    TACZ_NDAPI static bool             isAttachmentLike(CompoundTag const& tag);
    /// 从标签读取配件 ID；`nbt` 为空、没有或无法解析 `AttachmentId` 时返回 `tacz:empty`。
    TACZ_NDAPI static ResourceLocation getAttachmentIdFromTag(CompoundTag const* nbt);
    /// 从标签读取 `ZoomNumber`（原样返回，不钳值）；`nbt` 为空或没有该整数标签时返回 0。
    TACZ_NDAPI static int              getZoomNumberFromTag(CompoundTag const* nbt);
    /// 向标签原样写入 `ZoomNumber`，包括负数（同 Java 和 `IAttachment::setZoomNumber`）。
    TACZ_API static void               setZoomNumberToTag(CompoundTag& nbt, int zoomNumber);
};

} // namespace tacz::api::item::nbt
