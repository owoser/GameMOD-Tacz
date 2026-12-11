#pragma once

#include "ll/api/event/Event.h"

#include "tacz/api/Macro.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"
#include "tacz/api/modifier/AttachmentCacheProperty.h"

class ItemStackBase;

namespace tacz::api::event::common {

/// 缓存配件属性修改值时发布的事件，不可取消。其他模组想要添加或修改自定义的配件属性修改值，可以监听此事件。
///
/// 由 `AttachmentPropertyManager::postChangeEvent` 发布：按已装配件求值出缓存之后、枪械脚本的
/// `modify_cached_property` 运行之前，之后缓存才存为该射手的缓存。监听器可以通过 `getCacheProperty()` 直接修改缓存，
/// 改动会影响射速、伤害、扩散等游戏数值。`computeGunSnapshot` 不发布本事件。
/// 与 Java 一样不带 `LogicalSide`：服务端（切枪、切换开火模式、`initialData()`、改装后）会发布；
/// 客户端只为本地玩家发布（本地切枪、切换开火模式、改装界面刷新、枪包重载后）。
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<AttachmentPropertyEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.common.AttachmentPropertyEvent
class AttachmentPropertyEvent final
    : public ll::event::Event
    , public KubeJSGunEventPoster<AttachmentPropertyEvent> {
    ItemStackBase const&               mGunItem;
    modifier::AttachmentCacheProperty& mCacheProperty;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API AttachmentPropertyEvent(ItemStackBase const& gunItem, modifier::AttachmentCacheProperty& cacheProperty);

    /// 正在计算缓存的枪械物品。引用只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStackBase const&               getGunItem() const noexcept { return mGunItem; }
    /// 刚求值出的配件属性缓存（未钳值的原始值），可直接修改；修改结果随后交给枪械脚本并被保存。
    [[nodiscard]] modifier::AttachmentCacheProperty& getCacheProperty() const noexcept { return mCacheProperty; }
};

} // namespace tacz::api::event::common
