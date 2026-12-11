#pragma once

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 生物切换枪械开火模式时发布的事件，在模式实际改变之前发布（此时物品里还是旧模式）。
///
/// 发布时机与逻辑端：
/// - `SERVER`：收到客户端切换请求时（拔枪动画中或换弹中会先被拒绝、不发布），或调用 `IGunOperator::fireSelect`
///   时（与 Java `LivingEntityFireSelect` 一样没有拔枪/换弹限制，由事件决定）发布。取消后模式不变、不转发；
///   未取消时切到下一个模式、清除蓄力状态并刷新配件属性缓存（会发布 `AttachmentPropertyEvent`）。
/// - `CLIENT`（本地预测）：本地玩家按键切换时发布；取消后不播放音效、不向服务端发送请求，本地模式也不变。
/// - `CLIENT`（转发）：服务端事件未被取消时在附近其他玩家的客户端重新发布，取消无效。
///
/// 可取消。用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<GunFireSelectEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.GunFireSelectEvent
class GunFireSelectEvent final
    : public ll::event::Cancellable<ll::event::Event>
    , public KubeJSGunEventPoster<GunFireSelectEvent> {
    Actor&           mShooter;
    ItemStack const& mGunItemStack;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunFireSelectEvent(Actor& shooter, ItemStack const& gunItemStack, LogicalSide side);

    /// 切换模式的生物。服务端发布点目前只处理玩家；转发事件中为按运行时 ID 找到的远端生物。
    [[nodiscard]] Actor&           getShooter() const noexcept { return mShooter; }
    /// 被切换模式的枪械物品（切换前的状态）。服务端与本地预测时是当前主手物品；转发事件中是从网络 NBT 解码出的副本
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
