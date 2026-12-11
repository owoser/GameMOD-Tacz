#pragma once

#include <optional>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"
#include "tacz/api/item/attachment/AttachmentType.h"

class ItemStackBase;

namespace tacz::api::item {

/// 配件物品的 NBT 访问接口（NBT 键名见 `nbt::AttachmentItemDataAccessor`）。
/// 与 Java 不同：基岩版没有 `IAttachment` 物品类，这里全部是对 `ItemStackBase` 操作的静态函数；纯 NBT 读写双端可用，
/// `getType` 需要枪包数据。
/// 对应 Java：com.tacz.guns.api.item.IAttachment
class IAttachment {
public:
    /// 物品是否为 TaCZ 配件：不是子弹盒、NBT 里有可解析的 `AttachmentId`，且物品若是 `tacz:` 物品则必须是
    /// `tacz:attachment`（兼容旧版带 TaCZ 标识的原版物品）。不检查 id 是否已注册。
    TACZ_NDAPI static bool                            isAttachment(ItemStackBase const& stack);
    /// 获取配件 ID（NBT `AttachmentId`）。
    /// 与 Java 不同：不是配件时返回 `nullopt`（Java 返回 `tacz:empty`）。
    TACZ_NDAPI static std::optional<ResourceLocation> getAttachmentId(ItemStackBase const& attachmentStack);
    /// 设置配件 ID（写入 `AttachmentId`，不校验是否已注册）。空物品不做任何事。
    TACZ_API static void setAttachmentId(ItemStackBase& attachmentStack, ResourceLocation const& attachmentId);

    /// 获取配件皮肤 ID（NBT `Skin`），没有或无法解析时为 `nullopt`。Java 中已 `@Deprecated`。
    TACZ_NDAPI static std::optional<ResourceLocation> getSkinId(ItemStackBase const& attachmentStack);
    /// 设置配件皮肤 ID（写入 `Skin`）。Java 中已 `@Deprecated`。空物品不做任何事。
    /// 与 Java 不同：没有"传 null 删除标签"的用法，总是写入。
    TACZ_API static void setSkinId(ItemStackBase& attachmentStack, ResourceLocation const& skinId);

    /// 原样读取瞄具配件的缩放倍率下标（NBT 整数标签 `ZoomNumber`），没有时为 0。
    /// 计算实际倍率时将负数视为 0，再按倍率列表长度取模（见 `IGun::getAimingZoom`）。
    TACZ_NDAPI static int  getZoomNumber(ItemStackBase const& attachmentStack);
    /// 原样写入瞄具配件的缩放倍率下标 `ZoomNumber`，包括负数。空物品不做任何事。
    TACZ_API static void   setZoomNumber(ItemStackBase& attachmentStack, int zoomNumber);

    /// 配件类型：按配件 ID 在枪包里查到的配件 index 的 `type`。不是配件、枪包未加载或 ID 未注册时为 `AttachmentType::NONE`。
    TACZ_NDAPI static AttachmentType getType(ItemStackBase const& attachmentStack);

    /// 是否设置了自定义激光颜色（存在整数标签 `LaserColor`）。
    TACZ_NDAPI static bool hasCustomLaserColor(ItemStackBase const& attachmentStack);
    /// 获取激光配件的激光颜色（`LaserColor`，RGB 整数），没有自定义颜色时返回默认红色 0xFF0000。
    TACZ_NDAPI static int  getLaserColor(ItemStackBase const& attachmentStack);
    /// 设置激光颜色（原样写入 `LaserColor`，不做钳值或掩码）。空物品不做任何事。
    TACZ_API static void   setLaserColor(ItemStackBase& attachmentStack, int color);
};

} // namespace tacz::api::item
