#pragma once

#include <cstdint>
#include <optional>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"

class ItemStackBase;

namespace tacz::api::client::other {

/// 记录供 API 查询的枪械保持状态。保持状态只保存枪 id，使用单调时钟计时，线程安全。
/// Java 的 `keep` 会写入原版手部渲染器。基岩版暂不支持通过此 API 保持画面，`keep` 只影响查询结果。
/// 查询方法中涉及收枪动画 / 主手物品的部分只在客户端构建中有效。
/// 对应 Java：com.tacz.guns.api.client.other.KeepingItemRenderer
class KeepingItemRenderer {
public:
    /// 将枪 id 记录为保持状态 `timeMs` 毫秒，供 API 查询。`stack` 不是枪或 `timeMs <= 0` 时忽略；
    /// 已有未过期的保持时也忽略（不替换、不延长），与 Java 的 `ItemInHandRendererMixin.keep` 一致。
    TACZ_API static void keep(ItemStackBase const& stack, int64_t timeMs);
    /// 同上，直接按枪 id 保持（基岩版扩展，不检查 id 是否存在）。
    TACZ_API static void keepById(ResourceLocation const& gunId, int64_t timeMs);
    /// 立即结束当前保持（基岩版扩展）。
    TACZ_API static void clear();

    /// 是否处于保持中：有未过期的 `keep`，或 TaCZ 自己的收枪动画正在播放。
    [[nodiscard]] TACZ_API static bool                            isKeeping();
    /// 当前 `keep` 的结束时间（单调时钟毫秒，与系统时间无关）；没有未过期的 `keep` 时返回 0。不考虑收枪动画。
    [[nodiscard]] TACZ_API static int64_t                         getKeepEndTimeMs();
    /// 查询枪 id：有未过期的 `keep` 时返回记录的枪；否则返回收枪动画中的枪或本地玩家主手的枪；
    /// 都没有（主手不是枪、未进入世界、专用服务端）时返回 `nullopt`。
    /// 与 Java 不同：Java 的 `getCurrentItem()` 返回 `ItemStack`（可能是非枪物品），这里只返回枪 id。
    [[nodiscard]] TACZ_API static std::optional<ResourceLocation> getCurrentGunId();
};

} // namespace tacz::api::client::other
