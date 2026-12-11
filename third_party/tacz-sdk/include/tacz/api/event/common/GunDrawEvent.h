#pragma once

#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 生物开始切换枪械（拔枪）时发布的事件，不可取消。自动检测切换时，前后物品至少有一个是枪才发布。
///
/// 发布时机与逻辑端：
/// - `SERVER`：服务端检测到选中物品变化（或调用 `IGunOperator::draw`，即使物品没变也会重新初始化并发布，同 Java
///   `LivingEntityDrawGun.draw`）时，在重置射击者状态（中止换弹、清除瞄准等）之后发布；随后刷新配件属性缓存
///   （发布 `AttachmentPropertyEvent`），并转发给附近的其他玩家。
/// - `CLIENT`（本地预测）：本地玩家切换选中物品、主副手互换（见 `SwapItemWithOffHand`）或显式调用
///   `IClientPlayerGunOperator::draw()` 时，在发送切枪包之后、刷新客户端配件属性缓存之前发布。
/// - `CLIENT`（转发）：在附近其他玩家的客户端重新发布。
///
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<GunDrawEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.GunDrawEvent
class GunDrawEvent final
    : public ll::event::Event
    , public KubeJSGunEventPoster<GunDrawEvent> {
    Actor&           mEntity;
    ItemStack const& mPreviousGunItem;
    ItemStack const& mCurrentGunItem;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunDrawEvent(
        Actor&           entity,
        ItemStack const& previousGunItem,
        ItemStack const& currentGunItem,
        LogicalSide      side
    );

    /// 切换物品的生物。服务端发布点目前只处理玩家；转发事件中为按运行时 ID 找到的远端生物。
    [[nodiscard]] Actor&           getEntity() const noexcept { return mEntity; }
    /// 切换前手持的物品（记录下来的副本，可能不是枪，也可能是空物品）。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const& getPreviousGunItem() const noexcept { return mPreviousGunItem; }
    /// 切换后手持的物品（可能不是枪，也可能是空物品）。服务端与本地预测时是当前主手物品；转发事件中两个物品都是从
    /// 网络 NBT 解码出的副本（物品 NBT 超过 64 KiB 时为空物品）。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const& getCurrentGunItem() const noexcept { return mCurrentGunItem; }
    /// 发布所在的逻辑端，见类注释。
    [[nodiscard]] LogicalSide      getLogicalSide() const noexcept { return mLogicalSide; }
};

} // namespace tacz::api::event::common
