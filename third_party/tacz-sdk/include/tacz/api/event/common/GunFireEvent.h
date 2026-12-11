#pragma once

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 枪械单次击发的事件。`GunShootEvent` 每次扣动扳机发布一次，连发时本事件会发布多次（Burst 的每一发都会发布）。
///
/// 发布时机与逻辑端：
/// - `SERVER`：每一发子弹的开火周期开始时发布，早于弹药扣除、过热结算、后坐推力和子弹生成（同 Java
///   `ModernKineticGunScriptAPI.shootOnce`）。取消后这一发不扣弹、不发射，但连发周期继续进行后续各发。
///   未取消时转发给附近的其他玩家。
/// - `CLIENT`（本地预测）：射击包发出后，每发的镜头后坐、开火动画、枪声、枪口效果及 `GunFirePostEvent` 之前发布。
///   取消只跳过这一发的本地表现及 `GunFirePostEvent`。服务端射击和后续各发的本地预测继续进行。
/// - `CLIENT`（转发）：服务端事件未被取消时在附近其他玩家的客户端重新发布，取消无效。
///
/// 可取消。成功击发的通知请监听 `GunFirePostEvent`。用 LeviLamina 的
/// `ll::event::EventBus::getInstance().emplaceListener<GunFireEvent>(...)` 监听（需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.GunFireEvent
class GunFireEvent final
    : public ll::event::Cancellable<ll::event::Event>
    , public KubeJSGunEventPoster<GunFireEvent> {
    Actor&           mShooter;
    ItemStack const& mGunItemStack;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunFireEvent(Actor& shooter, ItemStack const& gunItemStack, LogicalSide side);

    /// 开火的生物。服务端发布点目前只处理玩家；转发事件中为按运行时 ID 找到的远端生物。
    [[nodiscard]] Actor&           getShooter() const noexcept { return mShooter; }
    /// 开火所用的枪械物品（扣弹之前的状态）。服务端与本地预测时是射击者当前主手物品；转发事件中是从网络 NBT
    /// 解码出的副本（物品 NBT 超过 64 KiB 时为空物品）。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const& getGunItemStack() const noexcept { return mGunItemStack; }
    /// 发布所在的逻辑端，见类注释。
    [[nodiscard]] LogicalSide      getLogicalSide() const noexcept { return mLogicalSide; }

    /// 与 Java `isCanceled` 同名的别名，等价于 `isCancelled()`。
    [[nodiscard]] bool isCanceled() { return isCancelled(); }
    /// 与 Java `setCanceled` 同名的别名，等价于 `setCancelled(canceled)`。
    void               setCanceled(bool canceled) { setCancelled(canceled); }
};

} // namespace tacz::api::event::common
