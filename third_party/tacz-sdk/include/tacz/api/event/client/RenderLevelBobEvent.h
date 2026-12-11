#pragma once

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

namespace tacz::api::event::client {

/// 第一人称世界画面摇晃的可取消客户端事件基类。
///
/// LeviLamina 的 `EventBus` 按具体 `final` 子类的 `EventId` 分发，不能直接订阅此非 `final` 基类。
/// 在 TaCZ 的 `load()` 之后，用 `ll::event::EventBus::getInstance().emplaceListener<RenderLevelBobEvent::BobView>(...)`
/// 等方式订阅具体子类。
/// 对应 Java：com.tacz.guns.api.client.event.RenderLevelBobEvent
class RenderLevelBobEvent
    : public ll::event::Cancellable<ll::event::Event>
    , public common::KubeJSGunEventPoster<RenderLevelBobEvent> {
public:
    class BobHurt;
    class BobView;

    /// 与 Java `isCanceled` 同名的别名，等价于 `isCancelled()`。
    [[nodiscard]] bool isCanceled() { return isCancelled(); }
    /// 与 Java `setCanceled` 同名的别名，等价于 `setCancelled(canceled)`。
    void               setCanceled(bool canceled) { setCancelled(canceled); }
};

/// 第一人称世界画面的受伤摇晃事件，可取消。
///
/// 事件 ID 已在 `EventBus` 注册，可以正常添加监听器。当前 LeviLamina 尚未导出 `VanillaCameraAPI`
/// 相关符号，此事件暂不触发。
/// 对应 Java：com.tacz.guns.api.client.event.RenderLevelBobEvent.BobHurt
class RenderLevelBobEvent::BobHurt final : public RenderLevelBobEvent {
public:
    /// 供 TaCZ 构造并发布，第三方一般不需要自己构造。
    TACZ_API BobHurt();
};

/// 第一人称世界画面的走路摇晃事件，可取消。
///
/// 事件 ID 已在 `EventBus` 注册，可以正常添加监听器。当前 LeviLamina 尚未导出 `VanillaCameraAPI`
/// 相关符号，此事件暂不触发。
/// 对应 Java：com.tacz.guns.api.client.event.RenderLevelBobEvent.BobView
class RenderLevelBobEvent::BobView final : public RenderLevelBobEvent {
public:
    /// 供 TaCZ 构造并发布，第三方一般不需要自己构造。
    TACZ_API BobView();
};

} // namespace tacz::api::event::client
