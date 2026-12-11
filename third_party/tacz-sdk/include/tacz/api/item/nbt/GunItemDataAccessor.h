#pragma once

#include <string_view>

#include "tacz/api/item/IGun.h"

namespace tacz::api::item::nbt {

/// 枪械物品的 NBT 键名常量（与 Java 一致）；读写函数继承自 `IGun`。
/// 对应 Java：com.tacz.guns.api.item.nbt.GunItemDataAccessor
struct GunItemDataAccessor : public IGun {
    /// 枪械 ID（字符串，资源 id）；有可解析的 `GunId` 即视为枪械。
    static constexpr std::string_view GUN_ID_TAG                = "GunId";
    /// 开火模式（字符串：`AUTO` / `SEMI` / `BURST` / `UNKNOWN`）。
    static constexpr std::string_view GUN_FIRE_MODE_TAG         = "GunFireMode";
    /// 枪膛内是否有子弹（字节布尔），用于闭膛待击的枪械。
    static constexpr std::string_view GUN_HAS_BULLET_IN_BARREL  = "HasBulletInBarrel";
    /// 弹匣内当前弹药数（整数，不含膛内一发）。
    static constexpr std::string_view GUN_CURRENT_AMMO_COUNT_TAG = "GunCurrentAmmoCount";
    /// 已装配件的键名前缀：完整键为 `Attachment` + 大写类型名（如 `AttachmentSCOPE`），值是整个配件物品堆的存档
    /// `{id, Count, tag}`。
    static constexpr std::string_view GUN_ATTACHMENT_BASE       = "Attachment";
    /// 配件锁（字节布尔），锁上后不能在改装界面拆装配件。
    static constexpr std::string_view GUN_ATTACHMENT_LOCK       = "AttachmentLock";
    /// 枪械客户端显示（皮肤）ID（字符串，资源 id）。
    static constexpr std::string_view GUN_DISPLAY_ID_TAG        = "GunDisplayId";
    /// 枪械累计经验（整数）。目前没有等级系统，只有该值是真实存储的。
    static constexpr std::string_view GUN_EXP_TAG               = "GunLevelExp";
    /// 虚拟备弹数量（整数）；存在该标签即表示枪使用虚拟备弹换弹，而不消耗背包弹药。
    static constexpr std::string_view GUN_DUMMY_AMMO            = "DummyAmmo";
    /// 虚拟备弹上限（整数）；存在时 `addDummyAmmoAmount` 封顶到该值。
    static constexpr std::string_view GUN_MAX_DUMMY_AMMO        = "MaxDummyAmmo";
    /// 当前热量值（浮点）；存在该标签即表示枪带有热量数据。
    static constexpr std::string_view GUN_OVERHEAT_TAG          = "HeatAmount";
    /// 过热锁定（字节布尔），锁定期间不能开火。
    static constexpr std::string_view GUN_OVERHEAT_LOCK_TAG     = "OverHeated";
    /// 以下是 SDK 早期版本的名字，保留为上面 Java 键名的别名。
    /// 同 `GUN_DUMMY_AMMO`（`"DummyAmmo"`，虚拟备弹数量）。
    static constexpr std::string_view GUN_DUMMY_AMMO_AMOUNT     = GUN_DUMMY_AMMO;
    /// 同 `GUN_MAX_DUMMY_AMMO`（`"MaxDummyAmmo"`，虚拟备弹上限）。
    static constexpr std::string_view GUN_MAX_DUMMY_AMMO_AMOUNT = GUN_MAX_DUMMY_AMMO;
    /// 同 `GUN_OVERHEAT_TAG`（`"HeatAmount"`，当前热量值）。
    static constexpr std::string_view GUN_HEAT_AMOUNT_TAG       = GUN_OVERHEAT_TAG;
    /// 枪本体的自定义激光颜色（整数，RGB）；没有时默认 0xFF0000。
    static constexpr std::string_view LASER_COLOR_TAG           = "LaserColor";
};

} // namespace tacz::api::item::nbt
