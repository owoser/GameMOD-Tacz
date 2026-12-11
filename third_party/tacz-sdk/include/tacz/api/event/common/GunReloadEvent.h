#pragma once

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 生物开始更换枪械弹药时发布的事件，在换弹状态建立和换弹脚本运行之前发布。
///
/// 发布时机与逻辑端：
/// - `SERVER`：服务端处理换弹请求（或 `IGunOperator::reload`）时，在拔枪、已在换弹、射击冷却/未打完的连发、拉栓、
///   能否换弹（弹匣已满或无备弹；创造模式跳过）等检查之后发布。取消后换弹被拒绝，不转发、不进入换弹状态；
///   未取消时转发给附近的其他玩家。仓内供弹（`Inventory`）的枪不能换弹，不会发布。
/// - `CLIENT`（本地预测）：本地玩家换弹时，在本地检查和获取状态锁之后、发送换弹包之前发布；取消后不发包，
///   不播放换弹音效和动画。
/// - `CLIENT`（转发）：服务端事件未被取消时在附近其他玩家的客户端重新发布，取消无效。
///
/// 可取消。换弹结束的通知请监听 `GunFinishReloadEvent`。用 LeviLamina 的
/// `ll::event::EventBus::getInstance().emplaceListener<GunReloadEvent>(...)` 监听（需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.GunReloadEvent
class GunReloadEvent final
    : public ll::event::Cancellable<ll::event::Event>
    , public KubeJSGunEventPoster<GunReloadEvent> {
    Actor&           mEntity;
    ItemStack const& mGunItemStack;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunReloadEvent(Actor& entity, ItemStack const& gunItemStack, LogicalSide side);

    /// 换弹的生物。服务端发布点目前只处理玩家；转发事件中为按运行时 ID 找到的远端生物。
    [[nodiscard]] Actor&           getEntity() const noexcept { return mEntity; }
    /// 被换弹的枪械物品（换弹前的状态）。服务端与本地预测时是当前主手物品；转发事件中是从网络 NBT 解码出的副本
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
