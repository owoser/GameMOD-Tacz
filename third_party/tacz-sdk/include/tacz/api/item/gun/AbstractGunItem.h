#pragma once

#include "tacz/api/item/IGun.h"

namespace tacz::api::item::gun {

/// 有意保留的空壳，仅用于说明与 Java 的对应关系。
///
/// Java TaCZ（Forge）里，枪械物品类可以通过继承 `AbstractGunItem`（它继承 `net.minecraft.world.item.Item`）来实现，
/// 开火、换弹、拉栓等逻辑都在这个类里。
/// 基岩版（LeviLamina）没有对应的物品类体系：所有 TaCZ 枪械共用同一个数据驱动的物品类型
/// `tacz:modern_kinetic_gun`，靠 NBT（`GunId`）和枪包的 JSON / Lua 脚本区分。
///
/// 枪械的查询/修改请用 `tacz::api::item::IGun`（Java 里 `AbstractGunItem` 的 `dropAllAmmo`、`getRPM`、
/// `hasInventoryAmmo` 等也在那里），构建枪械物品请用 `tacz::api::item::builder::GunItemBuilder`。
/// 对应 Java：com.tacz.guns.api.item.gun.AbstractGunItem
class AbstractGunItem : public IGun {
protected:
    AbstractGunItem() = default;
};

} // namespace tacz::api::item::gun
