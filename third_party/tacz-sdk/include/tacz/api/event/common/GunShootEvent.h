#pragma once

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 生物射击（扣动扳机）时发布的事件。扣动一次扳机只发布一次，但可能产生多次 `GunFireEvent` /
/// `GunFirePostEvent`（例如枪械处于 Burst 连发模式）。
///
/// 发布时机与逻辑端：
/// - `SERVER`：服务端处理射击请求时，在换弹/拉栓/冲刺、`NO_AMMO`、`OVERHEATED`、`NEED_BOLT` 等检查以及闭膛枪的
///   上膛之后发布，早于开火调度和扣弹（顺序同 Java `LivingEntityShoot.shoot`）。取消后本次射击被拒绝
///   （`ShootResult::FORGE_EVENT_CANCEL`），不扣弹、不发射子弹；此前已完成的闭膛上膛不会回滚。
/// - `CLIENT`（本地预测）：本地玩家按键或通过 `IClientPlayerGunOperator` 射击时发布，位于本地冷却、弹药、冲刺等
///   检查之后、发送射击包之前；取消后不发包，`shoot()` 返回 `FORGE_EVENT_CANCEL`。
/// - `CLIENT`（转发）：服务端事件未被取消时转发给附近的其他玩家，在其客户端重新发布；此时射击者是远端生物，取消无效。
///
/// 可取消。用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<GunShootEvent>(...)` 监听，
/// 需在 TaCZ 的 `load()` 之后注册（事件 id 由 TaCZ 注册到总线）。
/// 对应 Java：com.tacz.guns.api.event.common.GunShootEvent
class GunShootEvent final
    : public ll::event::Cancellable<ll::event::Event>
    , public KubeJSGunEventPoster<GunShootEvent> {
    Actor&           mShooter;
    ItemStack const& mGunItemStack;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunShootEvent(Actor& shooter, ItemStack const& gunItemStack, LogicalSide side);

    /// 射击的生物。服务端发布点目前只处理玩家；转发事件中为按运行时 ID 找到的远端生物。
    [[nodiscard]] Actor&           getShooter() const noexcept { return mShooter; }
    /// 射击所用的枪械物品。服务端与本地预测时是射击者当前主手物品；转发事件中是从网络 NBT 解码出的副本
    /// （物品 NBT 超过 64 KiB 时为空物品）。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const& getGunItemStack() const noexcept { return mGunItemStack; }
    /// 发布所在的逻辑端，见类注释。
    [[nodiscard]] LogicalSide      getLogicalSide() const noexcept { return mLogicalSide; }

    /// 与 Java `isCanceled` 同名的别名，等价于 `isCancelled()`。
    [[nodiscard]] bool isCanceled() { return isCancelled(); }
    /// 与 Java `setCanceled` 同名的别名，等价于 `setCancelled(canceled)`。
    void               setCanceled(bool canceled) { setCancelled(canceled); }
};

} // namespace tacz::api::event::common
