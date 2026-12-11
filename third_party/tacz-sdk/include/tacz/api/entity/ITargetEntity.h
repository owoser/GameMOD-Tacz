#pragma once

#include <memory>
#include <string>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"

class Actor;

namespace tacz::api::entity {

/// 目标实体处理器：用于处理一些并非生物、但可被 TaCZ 子弹击中的特殊实体（如自定义靶子）。
/// 通过 `TargetEntityRegistry` 按实体类型 ID 注册；对注册了处理器的实体，子弹命中时只回调 `onProjectileHit`，
/// 不造成伤害、不发布 `EntityHurtByGunEvent` / `EntityKillByGunEvent`，处理器优先于其他命中逻辑（对生物也一样）。
/// 与 Java 不同：Java 由实体类自己实现该接口；基岩版无法给实体类加接口，改为按类型 ID 注册外部处理器，
/// 回调参数也改为直接给出射手、枪/弹药 ID 与是否爆头（Java 传入弹射物实体、`EntityHitResult` 与 `DamageSource`；
/// 自定义 DamageSource 在 modAPI 出来之前不提供）。
/// 对应 Java：com.tacz.guns.api.entity.ITargetEntity
class ITargetEntity {
public:
    virtual ~ITargetEntity() = default;

    /// TaCZ 子弹击中匹配的目标实体时，在服务端线程调用。
    /// `target` 为被击中的实体；`shooter` 为射手，可能为 `nullptr`（射手已不存在等）；
    /// `gunId` 为发射子弹的枪；`ammoId` 为弹药 ID，无法解析时为空 `ResourceLocation`；
    /// `damage` 为按飞行距离衰减后的伤害值（未乘爆头倍率）；`headShot` 表示是否命中头部判定。
    virtual void onProjectileHit(
        Actor&                  target,
        Actor const*            shooter,
        ResourceLocation const& gunId,
        ResourceLocation const& ammoId,
        float                   damage,
        bool                    headShot
    ) = 0;
};

/// `ITargetEntity` 处理器的注册表（基岩版特有）。线程安全，可在任意线程调用；建议在模组加载/启用时注册。
class TargetEntityRegistry {
public:
    /// 为 `getTypeName()` 等于 `actorTypeId`（如 `"mymod:target"`）的实体注册处理器，同一类型重复注册会替换旧的。
    /// `actorTypeId` 为空时忽略；`handler` 为空时等同于 `unregisterHandler`。
    TACZ_API static void registerHandler(std::string const& actorTypeId, std::shared_ptr<ITargetEntity> handler);

    /// 移除之前注册的处理器；未注册时无操作。
    TACZ_API static void unregisterHandler(std::string const& actorTypeId);

    /// 查找 `actorTypeId` 已注册的处理器，没有时返回 `nullptr`。
    TACZ_NDAPI static std::shared_ptr<ITargetEntity> findHandler(std::string const& actorTypeId);
};

} // namespace tacz::api::entity
