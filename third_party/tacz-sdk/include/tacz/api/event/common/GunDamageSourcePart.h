#pragma once

#include <cstdint>

namespace tacz::api::event::common {

/// 枪械伤害的两个部分：子弹伤害按穿甲比例（`armorIgnore`）拆成普通部分和穿甲部分，分两次造成伤害。
/// Java 用它在 `EntityHurtByGunEvent` / `EntityKillByGunEvent` 中选择对应的 `DamageSource`；
/// 我们的 `DamageSource` 接口在 modAPI 出来之前不提供，此枚举目前只为对齐保留，序号与 Java 相同。
/// 对应 Java：com.tacz.guns.api.event.common.GunDamageSourcePart
enum class GunDamageSourcePart : uint8_t {
    /// 普通（不穿甲）部分，受护甲减免。
    NON_ARMOR_PIERCING = 0,
    /// 穿甲部分，无视护甲。
    ARMOR_PIERCING     = 1,
};

} // namespace tacz::api::event::common
