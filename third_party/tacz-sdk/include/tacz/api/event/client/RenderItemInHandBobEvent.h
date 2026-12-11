#pragma once

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

namespace tacz::api::event::client {

/// 第一人称手部摇晃的可取消客户端事件基类。
///
/// LeviLamina 的 `EventBus` 按具体 `final` 子类的 `EventId` 分发，不能直接订阅此非 `final` 基类。
/// 在 TaCZ 的 `load()` 之后，用 `ll::event::EventBus::getInstance().emplaceListener<RenderItemInHandBobEvent::BobView>(...)`
/// 等方式订阅具体子类。
/// 对应 Java：com.tacz.guns.api.client.event.RenderItemInHandBobEvent
class RenderItemInHandBobEvent
    : public ll::event::Cancellable<ll::event::Event>
    , public common::KubeJSGunEventPoster<RenderItemInHandBobEvent> {
public:
    class BobHurt;
    class BobView;

    /// 与 Java `isCanceled` 同名的别名，等价于 `isCancelled()`。
    [[nodiscard]] bool isCanceled() { return isCancelled(); }
    /// 与 Java `setCanceled` 同名的别名，等价于 `setCancelled(canceled)`。
    void               setCanceled(bool canceled) { setCancelled(canceled); }
};

/// 第一人称手部的受伤摇晃事件，可取消。
///
/// 事件 ID 已在 `EventBus` 注册，可以正常添加监听器。当前 LeviLamina 尚未导出 `LevelRendererPlayer::bobHurt`
/// 符号，此事件暂不触发。
/// 对应 Java：com.tacz.guns.api.client.event.RenderItemInHandBobEvent.BobHurt
class RenderItemInHandBobEvent::BobHurt final : public RenderItemInHandBobEvent {
public:
    /// 供 TaCZ 构造并发布，第三方一般不需要自己构造。
    TACZ_API BobHurt();
};

/// 第一人称手部的走路摇晃事件，可取消。
///
/// 在客户端渲染线程的 `LevelRendererPlayer::bobView` 钩子中、第一人称手部视角摇晃计算前发布。
/// 在有效世界中，开启“视角摇晃”并移动、渲染第一人称手部时触发。
/// 取消后跳过原版 C++ 的 `LevelRendererPlayer::bobView` 矩阵摇晃，手持原版物品（剑、方块等）时不再随走路摇晃。
/// 与 Java 不同：基岩版空手手臂另外受原版数据驱动骨骼动画 `animation.player.first_person.walk`（`variable.hand_bob`）驱动，
/// 该动画不经过 `bobView`，因此空手时手臂本身仍会摆动。
/// 渲染 TaCZ 枪械（包括收枪）时，无论是否取消，TaCZ 都会保留自身的手部转向捕获并抑制原版手部走路摇晃，
/// 与 Java 版的枪械走路摇晃抑制行为一致。
/// 对应 Java：com.tacz.guns.api.client.event.RenderItemInHandBobEvent.BobView
class RenderItemInHandBobEvent::BobView final : public RenderItemInHandBobEvent {
public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API BobView();
};

} // namespace tacz::api::event::client
