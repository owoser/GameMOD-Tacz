#pragma once

#include "ll/api/event/Event.h"

#include "tacz/api/Macro.h"

class LocalPlayer;

namespace tacz::api::event::client {

/// 玩家交换主副手物品时发布的客户端事件，不可取消。
///
/// 客户端每帧比较本地玩家的主手和副手物品，检测到两者互换（原版或 Lamium 的 F 键等任何方式）时发布；
/// 发布后若新的主手物品是枪，会像 Java 一样执行一次本地 draw（发布 `GunDrawEvent`）。只针对本地玩家。
/// 与 Java 不同：Java 的事件不带任何参数，这里额外提供本地玩家。
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<SwapItemWithOffHand>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.client.event.SwapItemWithOffHand
class SwapItemWithOffHand final : public ll::event::Event {
    LocalPlayer* mPlayer;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API explicit SwapItemWithOffHand(LocalPlayer* player);

    /// 交换主副手的本地玩家。TaCZ 发布时总是非空。
    [[nodiscard]] LocalPlayer* getPlayer() const noexcept { return mPlayer; }
};

} // namespace tacz::api::event::client
