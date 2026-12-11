#pragma once

#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 换弹 tick 成功结束换弹时发布一次，包括脚本处理中断后正常收尾的情况。不可取消，此时弹药已经结算；要阻止换弹请取消 `GunReloadEvent`。
///
/// 发布时机与逻辑端：
/// - `SERVER`：服务端每 tick 推进换弹，换弹状态变为“未在换弹”时（正常完成，或被脚本 `interrupt_reload` 打断后结束）
///   在写回弹药之后发布。切枪、枪械数据丢失或换弹 tick 脚本报错时不发布；报错前写入的弹药会保留。
/// - `CLIENT`（转发）：服务端发布后转发给附近的其他玩家以及换弹者本人，在客户端重新发布。
///   本地玩家没有单独的本地预测发布点，本地收到的也是这条转发。
///
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<GunFinishReloadEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.GunFinishReloadEvent
class GunFinishReloadEvent final
    : public ll::event::Event
    , public KubeJSGunEventPoster<GunFinishReloadEvent> {
    Actor&           mEntity;
    ItemStack const& mGunItemStack;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunFinishReloadEvent(Actor& entity, ItemStack const& gunItemStack, LogicalSide side);

    /// 换弹的生物。与 Java（`@Nullable`）不同，这里总是有效引用：服务端为玩家，转发事件中为按运行时 ID 找到的生物
    /// （找不到时不发布）。
    [[nodiscard]] Actor&           getEntity() const noexcept { return mEntity; }
    /// 换弹后的枪械物品（弹药已结算）。服务端是当前主手物品；转发事件中是从网络 NBT 解码出的副本
    /// （物品 NBT 超过 64 KiB 时为空物品）。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const& getGunItemStack() const noexcept { return mGunItemStack; }
    /// 发布所在的逻辑端，见类注释。
    [[nodiscard]] LogicalSide      getLogicalSide() const noexcept { return mLogicalSide; }
};

} // namespace tacz::api::event::common
