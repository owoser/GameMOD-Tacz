#pragma once

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 用枪近战时发布的事件，在近战动作开始之前发布（此时尚未造成伤害）。
///
/// 发布时机与逻辑端：
/// - `SERVER`：服务端收到近战请求（或调用 `IGunOperator::melee`）并通过存活、拔枪/拉栓、冷却、近战来源等检查后发布。
///   取消后本次近战被拒绝，不转发；未取消时转发给附近的其他玩家，随后才开始近战动作。
/// - `CLIENT`（本地预测）：本地玩家按近战键并通过本地检查后发布；取消后不向服务端发请求，也不播放音效和动画。
/// - `CLIENT`（转发）：服务端事件未被取消时在附近其他玩家的客户端重新发布，取消无效。
///
/// 可取消。用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<GunMeleeEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.GunMeleeEvent
class GunMeleeEvent final
    : public ll::event::Cancellable<ll::event::Event>
    , public KubeJSGunEventPoster<GunMeleeEvent> {
    Actor&           mShooter;
    ItemStack const& mGunItemStack;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunMeleeEvent(Actor& shooter, ItemStack const& gunItemStack, LogicalSide side);

    /// 发起近战的生物。服务端发布点目前只处理玩家；转发事件中为按运行时 ID 找到的远端生物。
    [[nodiscard]] Actor&           getShooter() const noexcept { return mShooter; }
    /// 近战所用的枪械物品。服务端为发布时主手物品的副本，本地预测时是当前主手物品；转发事件中是从网络 NBT 解码出的
    /// 副本（物品 NBT 超过 64 KiB 时为空物品）。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const& getGunItemStack() const noexcept { return mGunItemStack; }
    /// 发布所在的逻辑端，见类注释。
    [[nodiscard]] LogicalSide      getLogicalSide() const noexcept { return mLogicalSide; }

    /// 与 Java `isCanceled` 同名的别名，等价于 `isCancelled()`。
    [[nodiscard]] bool isCanceled() { return isCancelled(); }
    /// 与 Java `setCanceled` 同名的别名，等价于 `setCancelled(canceled)`。
    void               setCanceled(bool canceled) { setCancelled(canceled); }
};

} // namespace tacz::api::event::common
