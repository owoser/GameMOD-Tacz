#pragma once

#include <cstdint>
#include <string_view>

namespace tacz::api::item::attachment {

/// 配件类型。配件物品的类型来自枪包配件 index 的 `type`；枪上的配件存放在 NBT 键
/// `Attachment<后缀>` 下（后缀见 `attachmentTypeToTagSuffix`，如 `AttachmentSCOPE`）。纯数据类型，双端可用。
/// 与 Java 不同：底层数值不是 Java 的 ordinal（Java 里 `NONE` 排在最后），不要拿数值与 Java 互通，请用名字。
/// 对应 Java：com.tacz.guns.api.item.attachment.AttachmentType
enum class AttachmentType : uint8_t {
    /// 用来表示物品不是配件（或类型未知）的情况。
    NONE         = 0,
    /// 瞄具（`scope`）。
    SCOPE        = 1,
    /// 枪口组件（`muzzle`）。
    MUZZLE       = 2,
    /// 枪托（`stock`）。
    STOCK        = 3,
    /// 握把（`grip`）。
    GRIP         = 4,
    /// 激光指示器（`laser`）。
    LASER        = 5,
    /// 扩容弹夹（匣）（`extended_mag`）。
    EXTENDED_MAG = 6,
};

/// 返回配件类型的小写序列化名字（同 Java 的 `@SerializedName`，枪包 JSON 里使用的形式，如 `"extended_mag"`）；
/// `NONE` 及越界值返回 `"none"`。
[[nodiscard]] inline constexpr std::string_view attachmentTypeToName(AttachmentType type) noexcept {
    switch (type) {
    case AttachmentType::SCOPE:
        return "scope";
    case AttachmentType::MUZZLE:
        return "muzzle";
    case AttachmentType::STOCK:
        return "stock";
    case AttachmentType::GRIP:
        return "grip";
    case AttachmentType::LASER:
        return "laser";
    case AttachmentType::EXTENDED_MAG:
        return "extended_mag";
    default:
        return "none";
    }
}

/// 返回配件类型的大写名字（同 Java 的 `AttachmentType.name()`），用于拼接枪械 NBT 键
/// `Attachment<名字>`（如 `AttachmentSCOPE`）；`NONE` 及越界值返回 `"NONE"`。
/// 注意该函数没有被导出到 `tacz::api::item`，需写全命名空间 `attachment::`。
[[nodiscard]] inline constexpr std::string_view attachmentTypeToTagSuffix(AttachmentType type) noexcept {
    switch (type) {
    case AttachmentType::SCOPE:
        return "SCOPE";
    case AttachmentType::MUZZLE:
        return "MUZZLE";
    case AttachmentType::STOCK:
        return "STOCK";
    case AttachmentType::GRIP:
        return "GRIP";
    case AttachmentType::LASER:
        return "LASER";
    case AttachmentType::EXTENDED_MAG:
        return "EXTENDED_MAG";
    default:
        return "NONE";
    }
}

/// 按名字解析配件类型：只接受全小写（`"scope"`）或全大写（`"SCOPE"`）两种写法，混合大小写和其他名字返回 `NONE`。
[[nodiscard]] inline constexpr AttachmentType attachmentTypeFromName(std::string_view name) noexcept {
    if (name == "scope" || name == "SCOPE") return AttachmentType::SCOPE;
    if (name == "muzzle" || name == "MUZZLE") return AttachmentType::MUZZLE;
    if (name == "stock" || name == "STOCK") return AttachmentType::STOCK;
    if (name == "grip" || name == "GRIP") return AttachmentType::GRIP;
    if (name == "laser" || name == "LASER") return AttachmentType::LASER;
    if (name == "extended_mag" || name == "EXTENDED_MAG") return AttachmentType::EXTENDED_MAG;
    return AttachmentType::NONE;
}

} // namespace tacz::api::item::attachment

/// 把配件类型及 `attachmentTypeFromName` / `attachmentTypeToName` 导出到 `tacz::api::item`，方便直接使用。
namespace tacz::api::item {
using attachment::AttachmentType;
using attachment::attachmentTypeFromName;
using attachment::attachmentTypeToName;
} // namespace tacz::api::item
