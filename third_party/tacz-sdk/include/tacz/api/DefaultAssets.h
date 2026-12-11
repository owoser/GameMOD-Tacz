#pragma once

#include <string_view>

#include "tacz/api/ResourceLocation.h"

namespace tacz::api {

/// TaCZ 内置的默认/空资源 ID 常量（命名空间均为 `tacz`）。纯常量，双端、任意线程可用。
/// 每个 ID 同时提供 `*_STR` 字符串常量和返回 `ResourceLocation` 的函数两种形式。
/// 对应 Java：com.tacz.guns.api.DefaultAssets
struct DefaultAssets final {
    /// 默认枪械 ID `tacz:ak47`（基岩版特有，Java 的 `DefaultAssets` 没有此项）。
    static constexpr std::string_view DEFAULT_GUN_ID_STR                = "tacz:ak47";
    /// 默认枪械显示 ID `tacz:default`；枪的显示 ID 等于它时使用该枪索引里配置的默认显示。
    static constexpr std::string_view DEFAULT_GUN_DISPLAY_ID_STR        = "tacz:default";
    /// 默认弹药 ID `tacz:762x39`。
    static constexpr std::string_view DEFAULT_AMMO_ID_STR               = "tacz:762x39";
    /// 默认配件 ID `tacz:sight_sro_dot`（与 Java 一致；旧版本这里是 `tacz:empty`）。
    static constexpr std::string_view DEFAULT_ATTACHMENT_ID_STR         = "tacz:sight_sro_dot";
    /// 默认配件皮肤 ID `tacz:sight_sro_dot_blue`（与 Java 一致；旧版本这里是 `tacz:empty`）。
    static constexpr std::string_view DEFAULT_ATTACHMENT_SKIN_ID_STR    = "tacz:sight_sro_dot_blue";
    /// 空配件皮肤 ID `tacz:empty`。
    static constexpr std::string_view EMPTY_ATTACHMENT_SKIN_ID_STR      = "tacz:empty";
    /// 默认方块 ID `tacz:gun_smith_table`（枪械工作台）。
    static constexpr std::string_view DEFAULT_BLOCK_ID_STR              = "tacz:gun_smith_table";
    /// 空枪械 ID `tacz:empty`。
    static constexpr std::string_view EMPTY_GUN_ID_STR                  = "tacz:empty";
    /// 空弹药 ID `tacz:empty`。
    static constexpr std::string_view EMPTY_AMMO_ID_STR                 = "tacz:empty";
    /// 空配件 ID `tacz:empty`，表示该槽位未安装配件。
    static constexpr std::string_view EMPTY_ATTACHMENT_ID_STR           = "tacz:empty";
    /// 空方块 ID `tacz:empty`。
    static constexpr std::string_view EMPTY_BLOCK_ID_STR                = "tacz:empty";

    /// 同 `DEFAULT_GUN_ID_STR`，`tacz:ak47`。
    static ResourceLocation defaultGunId() { return {"tacz", "ak47"}; }
    /// 同 `DEFAULT_GUN_DISPLAY_ID_STR`，`tacz:default`。
    static ResourceLocation defaultGunDisplayId() { return {"tacz", "default"}; }
    /// 同 `DEFAULT_AMMO_ID_STR`，`tacz:762x39`。
    static ResourceLocation defaultAmmoId() { return {"tacz", "762x39"}; }
    /// 同 `DEFAULT_ATTACHMENT_ID_STR`，`tacz:sight_sro_dot`。
    static ResourceLocation defaultAttachmentId() { return {"tacz", "sight_sro_dot"}; }
    /// 同 `DEFAULT_ATTACHMENT_SKIN_ID_STR`，`tacz:sight_sro_dot_blue`。
    static ResourceLocation defaultAttachmentSkinId() { return {"tacz", "sight_sro_dot_blue"}; }
    /// 同 `DEFAULT_BLOCK_ID_STR`，`tacz:gun_smith_table`。
    static ResourceLocation defaultBlockId() { return {"tacz", "gun_smith_table"}; }
    /// 同 `EMPTY_GUN_ID_STR`，`tacz:empty`。
    static ResourceLocation emptyGunId() { return {"tacz", "empty"}; }
    /// 同 `EMPTY_AMMO_ID_STR`，`tacz:empty`。
    static ResourceLocation emptyAmmoId() { return {"tacz", "empty"}; }
    /// 同 `EMPTY_ATTACHMENT_ID_STR`，`tacz:empty`。
    static ResourceLocation emptyAttachmentId() { return {"tacz", "empty"}; }
    /// 同 `EMPTY_BLOCK_ID_STR`，`tacz:empty`。
    static ResourceLocation emptyBlockId() { return {"tacz", "empty"}; }
    /// 同 `EMPTY_ATTACHMENT_SKIN_ID_STR`，`tacz:empty`。
    static ResourceLocation emptyAttachmentSkinId() { return {"tacz", "empty"}; }

    /// 是否为空枪械 ID：`tacz:empty` 或空 `ResourceLocation` 都算空（基岩版特有的便捷函数）。
    static bool isEmptyGunId(ResourceLocation const& id) { return id.empty() || id == emptyGunId(); }
    /// 是否为空弹药 ID：`tacz:empty` 或空 `ResourceLocation` 都算空（基岩版特有的便捷函数）。
    static bool isEmptyAmmoId(ResourceLocation const& id) { return id.empty() || id == emptyAmmoId(); }
    /// 是否为空配件 ID：`tacz:empty` 或空 `ResourceLocation` 都算空。
    /// 与 Java 不同：Java 只认 `tacz:empty`，这里把未设置（空 ID）也视为空。
    static bool isEmptyAttachmentId(ResourceLocation const& id) { return id.empty() || id == emptyAttachmentId(); }
    /// 是否为空方块 ID：`tacz:empty` 或空 `ResourceLocation` 都算空（基岩版特有的便捷函数）。
    static bool isEmptyBlockId(ResourceLocation const& id) { return id.empty() || id == emptyBlockId(); }
};

} // namespace tacz::api
