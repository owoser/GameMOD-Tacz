#pragma once

#include "ll/api/event/Event.h"

#include "tacz/api/LogicalSide.h"
#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class ItemStack;

namespace tacz::api::event::common {

/// 单发射击完成后发布的通知事件，不可取消。每一发成功击发（`GunFireEvent` 未被取消）后发布一次。
///
/// 发布时机与逻辑端：
/// - `SERVER`：这一发已扣弹、已结算过热并生成了全部子弹（含霰弹的每颗弹丸）之后、广播枪声之前发布。
///   扣弹失败或过热中止的这一发不会发布。发布后转发给附近的其他玩家。
/// - `CLIENT`（本地预测）：本地玩家这一发的后坐、动画和枪声播放之后发布；本地 `GunFireEvent` 被取消的那一发不发布。
/// - `CLIENT`（转发）：在附近其他玩家的客户端重新发布。
///
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<GunFirePostEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.GunFirePostEvent
class GunFirePostEvent final
    : public ll::event::Event
    , public KubeJSGunEventPoster<GunFirePostEvent> {
    Actor&           mShooter;
    ItemStack const& mGunItemStack;
    LogicalSide      mLogicalSide;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API GunFirePostEvent(Actor& shooter, ItemStack const& gunItemStack, LogicalSide side);

    /// 开火的生物。服务端发布点目前只处理玩家；转发事件中为按运行时 ID 找到的远端生物。
    [[nodiscard]] Actor&           getShooter() const noexcept { return mShooter; }
    /// 开火所用的枪械物品（服务端为扣弹之后的状态）。服务端与本地预测时是射击者当前主手物品；转发事件中是从网络
    /// NBT 解码出的副本（物品 NBT 超过 64 KiB 时为空物品）。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const& getGunItemStack() const noexcept { return mGunItemStack; }
    /// 发布所在的逻辑端，见类注释。
    [[nodiscard]] LogicalSide      getLogicalSide() const noexcept { return mLogicalSide; }
};

} // namespace tacz::api::event::common
