#pragma once

namespace tacz::api::event::common {

/// Java 中把 TaCZ 事件转发给 KubeJS 的接口。
/// 注意：基岩版没有 KubeJS，这里是有意保留的空壳，仅为与 Java TaCZ 的 API 对齐；TaCZ 自己不会调用它。
/// 对应 Java：com.tacz.guns.api.event.common.KubeJSGunEventPoster
template <class EventT>
struct KubeJSGunEventPoster {
    /// 空操作。Java 在事件构造时调用（客户端/服务端事件分别用 `postClientEventToKubeJS` / `postServerEventToKubeJS`）。
    void postEventToKubeJS() const noexcept {}
};

} // namespace tacz::api::event::common
