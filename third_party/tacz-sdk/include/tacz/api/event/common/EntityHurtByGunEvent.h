#pragma once

#include <algorithm>
#include <utility>

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"
#include "tacz/api/event/common/GunDamageSourcePart.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;

namespace tacz::api::event::common {

/// 实体被枪械子弹伤害时发布的事件基类，本身不会被发布；请监听 `EntityHurtByGunEvent::Pre`（伤害判定前，可取消、可修改）
/// 或 `EntityHurtByGunEvent::Post`（伤害结算后、目标未死亡）。目标被打死时发布的是 `EntityKillByGunEvent` 而不是
/// `Post`，二者互斥。
///
/// 一次子弹命中实体的顺序（服务端，同 Java `EntityKineticBullet.onHitEntity`）：
/// 1. 目标注册了 `ITargetEntity` 处理器：只回调处理器，不造成伤害，也不发布任何事件。
/// 2. 训练靶车 `tacz:target_minecart`：不发布 `Pre`，直接发布 `Post`（非爆头、倍率 1，只在射手是玩家时发布）。
/// 3. 其余实体：发布 `Pre` → 点燃 → 按穿甲比例分普通/穿甲两段造成伤害 → 爆炸弹在此时爆炸 →
///    目标是生物时，死亡发布 `EntityKillByGunEvent`，否则发布 `Post`；非生物目标（如船、矿车）不发布结算事件。
///
/// 与 Java 不同：Java 的 `DamageSource` 相关接口（`getDamageSource` / `setDamageSource`）在 modAPI 出来之前不提供，
/// 也不做近似；`GunDamageSourcePart` 只为对齐保留。
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<EntityHurtByGunEvent::Pre>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.EntityHurtByGunEvent
class EntityHurtByGunEvent : public ll::event::Event {
protected:
    Actor*           mBullet;
    Actor*           mHurtEntity;
    Actor*           mAttacker;
    ResourceLocation mGunId;
    ResourceLocation mGunDisplayId;
    float            mBaseAmount;
    bool             mIsHeadShot;
    float            mHeadshotMultiplier;
    LogicalSide      mLogicalSide;

    EntityHurtByGunEvent(
        Actor*           bullet,
        Actor*           hurtEntity,
        Actor*           attacker,
        ResourceLocation gunId,
        ResourceLocation gunDisplayId,
        float            baseAmount,
        bool             isHeadShot,
        float            headshotMultiplier,
        LogicalSide      logicalSide
    )
    : mBullet(bullet),
      mHurtEntity(hurtEntity),
      mAttacker(attacker),
      mGunId(std::move(gunId)),
      mGunDisplayId(std::move(gunDisplayId)),
      mBaseAmount(baseAmount),
      mIsHeadShot(isHeadShot),
      mHeadshotMultiplier(headshotMultiplier),
      mLogicalSide(logicalSide) {}

public:
    class Pre;
    class Post;

    /// 子弹实体。服务端 `Pre` 中总是有效；服务端 `Post` 发布时会重新查找子弹，已移除时为空；转发到客户端的 `Post`
    /// 中客户端找不到该子弹时也为空（Java 注明在逻辑客户端不保证可用）。
    [[nodiscard]] Actor*                  getBullet() const noexcept { return mBullet; }
    /// 受伤实体。`Pre` 中为被命中的实体（可被 `setHurtEntity` 改写）；服务端 `Post` 中为结算后的目标（总是生物，
    /// 训练靶车除外）；转发到客户端时客户端找不到该实体则为空。
    [[nodiscard]] Actor*                  getHurtEntity() const noexcept { return mHurtEntity; }
    /// 攻击者（通常是射手），可能为空：射手已不存在、被 `Pre::setAttacker(nullptr)` 清空，或在客户端不是生物/找不到。
    /// `Post` 中为 `Pre` 结算后的攻击者。
    [[nodiscard]] Actor*                  getAttacker() const noexcept { return mAttacker; }
    /// 开火枪械的 id。`Post` 中为 `Pre` 结算后的值（`setGunId` 的修改会带过来）；转发事件解析失败时为空 id。
    [[nodiscard]] ResourceLocation const& getGunId() const noexcept { return mGunId; }
    /// 开火枪械的显示（display）id，取自子弹本身；解析失败时为默认枪械显示 id。`Pre` 无法修改。
    [[nodiscard]] ResourceLocation const& getGunDisplayId() const noexcept { return mGunDisplayId; }
    /// 基础伤害。`Pre` 中为按距离衰减后的伤害、**未**乘爆头倍率；`Post` 中为已按爆头乘过倍率（仅爆头时乘）
    /// 并钳到不小于 0 的直击总值，即传给普通和穿甲两段伤害处理的伤害之和（护甲/抗性减免前）。
    [[nodiscard]] float                   getBaseAmount() const noexcept { return mBaseAmount; }
    /// 爆头倍率。`Pre` 中初值为 `max(配件缓存中的爆头倍率, 0)`，与是否爆头无关；只有 `isHeadShot()` 为 true 时才会参与伤害计算。
    [[nodiscard]] float                   getHeadshotMultiplier() const noexcept { return mHeadshotMultiplier; }
    /// 是否爆头。只有生物（训练靶车除外）会被判定为爆头。
    [[nodiscard]] bool                    isHeadShot() const noexcept { return mIsHeadShot; }
    /// 与 Java `EntityHurtByGunEvent.getAmount`（`@Obsolete`）一致：恒为 `baseAmount * headshotMultiplier`，不看是否爆头。
    /// 因此非爆头时仍会乘倍率（结果可能偏大、偏小或相等）；在 `Post` 中爆头时 `baseAmount` 已乘过倍率，这里会再乘一次。
    /// `Pre` 请用 `getBaseAmount()` / `isHeadShot()` / `getHeadshotMultiplier()` 计算，`Post` 直接读 `getBaseAmount()`。
    [[nodiscard]] float                   getAmount() const noexcept { return mBaseAmount * mHeadshotMultiplier; }
    /// 发布所在的逻辑端：服务端发布为 `SERVER`；服务端把 `Post` 转发给同维度所有玩家后，客户端以 `CLIENT` 重新发布。
    [[nodiscard]] LogicalSide getLogicalSide() const noexcept { return mLogicalSide; }
};

/// 实体受到枪击、伤害判定之前发布的事件，可以修改这次枪击的伤害属性。只在服务端发布（`SERVER`），不会转发到客户端。
///
/// 每颗子弹（含霰弹的每颗弹丸、穿透时的每个目标）命中一个实体发布一次；训练靶车和注册了 `ITargetEntity` 的实体不发布。
/// 可取消：取消后不点燃、不造成伤害、不发布 `Post` / `EntityKillByGunEvent`，爆炸弹也不会在该实体上爆炸；
/// 子弹的穿透计数照常扣减。监听器结束后读取修改后的值来结算：
/// 最终伤害 = `isHeadShot() ? getBaseAmount() * getHeadshotMultiplier() : getBaseAmount()`，再钳到不小于 0。
/// 对应 Java：com.tacz.guns.api.event.common.EntityHurtByGunEvent.Pre
class EntityHurtByGunEvent::Pre final
    : public ll::event::Cancellable<EntityHurtByGunEvent>
    , public KubeJSGunEventPoster<EntityHurtByGunEvent::Pre> {
public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API Pre(
        Actor*           bullet,
        Actor*           hurtEntity,
        Actor*           attacker,
        ResourceLocation gunId,
        ResourceLocation gunDisplayId,
        float            baseAmount,
        bool             isHeadShot,
        float            headshotMultiplier,
        LogicalSide      logicalSide
    );

    /// 改写受伤实体，伤害会作用到新实体上。设为空时不造成伤害、也不发布后续事件（效果类似取消）。
    void setHurtEntity(Actor* hurtEntity) noexcept { mHurtEntity = hurtEntity; }
    /// 改写攻击者，用作伤害来源实体以及 `Post` / `EntityKillByGunEvent` 的攻击者；设为空时伤害回退为以射手为来源，
    /// 但结算事件中的攻击者为空。
    void setAttacker(Actor* attacker) noexcept { mAttacker = attacker; }
    /// 改写枪械 id，只影响 `Post` / `EntityKillByGunEvent` 中的 `getGunId()`，不影响伤害数值（伤害已由子弹决定）。
    void setGunId(ResourceLocation gunId) { mGunId = std::move(gunId); }
    /// 改写基础伤害（未乘爆头倍率）。负值在结算时按 0 处理。
    void setBaseAmount(float baseAmount) noexcept { mBaseAmount = baseAmount; }
    /// 改写是否爆头，决定结算时是否乘以爆头倍率，并影响后续事件和命中反馈。
    void setHeadshot(bool headshot) noexcept { mIsHeadShot = headshot; }
    /// 改写爆头倍率。与 Java 一样不钳值（可以设为负数或小于 1），但最终伤害会钳到不小于 0。
    void setHeadshotMultiplier(float multiplier) noexcept { mHeadshotMultiplier = multiplier; }

    /// 与 Java `isCanceled` 同名的别名，等价于 `isCancelled()`。
    [[nodiscard]] bool isCanceled() { return isCancelled(); }
    /// 与 Java `setCanceled` 同名的别名，等价于 `setCancelled(canceled)`。
    void               setCanceled(bool canceled) { setCancelled(canceled); }
};

/// 实体受到枪击、伤害结算结束且目标没有死亡后发布的事件，不可取消。目标死亡时改为发布 `EntityKillByGunEvent`。
///
/// - `SERVER`：伤害（以及爆炸弹的爆炸）之后发布，只针对生物目标；训练靶车被命中时也发布（非爆头、倍率 1）。
///   数值为 `Pre` 结算后的值，`getBaseAmount()` 已乘过爆头倍率。发布后转发给同维度的所有玩家。
/// - `CLIENT`（转发）：客户端按运行时 ID 查找子弹/实体/攻击者后重新发布，找不到的为空。
/// 对应 Java：com.tacz.guns.api.event.common.EntityHurtByGunEvent.Post
class EntityHurtByGunEvent::Post final
    : public EntityHurtByGunEvent
    , public KubeJSGunEventPoster<EntityHurtByGunEvent::Post> {
public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API Post(
        Actor*           bullet,
        Actor*           hurtEntity,
        Actor*           attacker,
        ResourceLocation gunId,
        ResourceLocation gunDisplayId,
        float            baseAmount,
        bool             isHeadShot,
        float            headshotMultiplier,
        LogicalSide      logicalSide
    );
};

} // namespace tacz::api::event::common
