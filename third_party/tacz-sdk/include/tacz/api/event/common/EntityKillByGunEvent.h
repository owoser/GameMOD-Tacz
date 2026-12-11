#pragma once

#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"
#include "tacz/api/event/common/GunDamageSourcePart.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;

namespace tacz::api::event::common {

/// 生物被枪械子弹击杀时发布的事件，不可取消。与 `EntityHurtByGunEvent::Post` 互斥：目标死亡发本事件，否则发 `Post`。
///
/// 发布时机与逻辑端：
/// - `SERVER`：`EntityHurtByGunEvent::Pre` 未被取消、伤害（以及爆炸弹的爆炸）结算完毕后，若目标是生物且已死亡则发布。
///   数值为 `Pre` 结算后的值。发布后转发给同维度的所有玩家。
/// - `CLIENT`（转发）：客户端按运行时 ID 查找子弹/实体/攻击者后重新发布，找不到（或不是生物）的为空。
///
/// 与 Java 不同：`getDamageSource` 在 modAPI 出来之前不提供，也不做近似。
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<EntityKillByGunEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.EntityKillByGunEvent
class EntityKillByGunEvent final
    : public ll::event::Event
    , public KubeJSGunEventPoster<EntityKillByGunEvent> {
    Actor*           mBullet;
    Actor*           mKilledEntity;
    Actor*           mAttacker;
    ResourceLocation mGunId;
    ResourceLocation mGunDisplayId;
    float            mBaseDamage;
    bool             mIsHeadShot;
    float            mHeadshotMultiplier;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API EntityKillByGunEvent(
        Actor*           bullet,
        Actor*           killedEntity,
        Actor*           attacker,
        ResourceLocation gunId,
        ResourceLocation gunDisplayId,
        float            baseDamage,
        bool             isHeadShot,
        float            headshotMultiplier,
        LogicalSide      logicalSide
    );

    /// 子弹实体。发布时会重新查找，子弹已被移除时为空；在逻辑客户端（转发事件）不保证可用。
    [[nodiscard]] Actor*                  getBullet() const noexcept { return mBullet; }
    /// 被击杀的生物。服务端总是有效（已处于死亡状态）；客户端找不到或不是生物时为空。
    [[nodiscard]] Actor*                  getKilledEntity() const noexcept { return mKilledEntity; }
    /// 攻击者，即 `Pre` 结算后的攻击者；被清空、已不存在或在客户端不是生物时为空。
    [[nodiscard]] Actor*                  getAttacker() const noexcept { return mAttacker; }
    /// 开火枪械的 id（`Pre::setGunId` 的修改会带过来）；转发事件解析失败时为空 id。
    [[nodiscard]] ResourceLocation const& getGunId() const noexcept { return mGunId; }
    /// 开火枪械的显示（display）id，取自子弹本身；解析失败时为默认枪械显示 id。
    [[nodiscard]] ResourceLocation const& getGunDisplayId() const noexcept { return mGunDisplayId; }
    /// 这一击的直击总值：已按爆头乘过倍率（仅爆头时乘）并钳到不小于 0，即传给普通和穿甲两段伤害处理的伤害之和（护甲/抗性减免前）。
    [[nodiscard]] float                   getBaseDamage() const noexcept { return mBaseDamage; }
    /// 是否爆头（`Pre` 结算后的值）。
    [[nodiscard]] bool                    isHeadShot() const noexcept { return mIsHeadShot; }
    /// 爆头倍率（`Pre` 结算后的值）。仅供参考，`getBaseDamage()` 在爆头时已经乘过它。
    [[nodiscard]] float                   getHeadshotMultiplier() const noexcept { return mHeadshotMultiplier; }
    /// 发布所在的逻辑端：服务端为 `SERVER`，客户端重新发布的转发事件为 `CLIENT`。
    [[nodiscard]] LogicalSide             getLogicalSide() const noexcept { return mLogicalSide; }
};

} // namespace tacz::api::event::common
