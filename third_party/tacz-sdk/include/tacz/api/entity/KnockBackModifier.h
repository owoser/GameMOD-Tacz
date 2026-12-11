#pragma once

#include "tacz/api/Macro.h"

class Actor;

namespace tacz::api::entity {

/// 击退修改器：用于修改实体被 TaCZ 子弹击中后的击退强度。本身只是对 `Actor*` 的轻量包装。
/// 覆盖值按实体唯一 ID 存放（线程安全），只在子弹对生物（Mob 类别）结算击退时读取：
/// 设置了覆盖值（>= 0）时用它代替子弹的击退值，为 0 时不击退。
/// 与 Java 一致：子弹在 `EntityHurtByGunEvent::Pre` 发布之后才把该值设为子弹自身的击退值，伤害结算后重置，
/// 因此在 `Pre` 监听器里设置的值会被覆盖，外部设置只在本次伤害结算期间（写入后、重置前的回调里）有效。
/// 与 Java 不同：Java 通过 Mixin 给所有 `LivingEntity` 实现该接口，这里对任意实体都可以调用（非生物不会被读取）。
/// 对应 Java：com.tacz.guns.api.entity.KnockBackModifier
class KnockBackModifier {
    Actor* mActor = nullptr;

    explicit constexpr KnockBackModifier(Actor* actor) noexcept : mActor(actor) {}

public:
    /// 获取实体的击退修改器。只是包装，不做任何检查。
    [[nodiscard]] static constexpr KnockBackModifier fromLivingEntity(Actor& entity) noexcept {
        return KnockBackModifier(&entity);
    }

    /// 同上，接受指针；传 `nullptr` 得到无效修改器（各方法无操作，`getKnockBackStrength` 返回 -1.0）。
    [[nodiscard]] static constexpr KnockBackModifier fromLivingEntity(Actor* entity) noexcept {
        return KnockBackModifier(entity);
    }

    /// 是否包装了非空实体。
    [[nodiscard]] constexpr bool   valid() const noexcept { return mActor != nullptr; }
    /// 返回包装的实体，可能为 `nullptr`。
    [[nodiscard]] constexpr Actor* getActor() const noexcept { return mActor; }

    /// 重置击退效果，实体恢复为默认的枪械/原版子弹击退逻辑。
    TACZ_API void resetKnockBackStrength() const;

    /// 获取覆盖的击退强度；未设置（默认行为）时返回 -1.0。
    TACZ_NDAPI double getKnockBackStrength() const;

    /// 设置击退强度覆盖值（>= 0.0）；传负数等同于 `resetKnockBackStrength`。
    TACZ_API void setKnockBackStrength(double strength) const;
};

} // namespace tacz::api::entity
