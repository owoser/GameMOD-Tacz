#pragma once

#include <memory>
#include <vector>

#include "tacz/api/client/animation/AnimationChannelContent.h"

namespace tacz::api::client::animation::interpolator {

/// 插值器接口：先 `compile` 一个通道的关键帧数据，再按需求出任意两关键帧之间的插值结果。
/// 纯头文件实现，不访问游戏状态，双端可用；`AnimationController` 内部不使用这些类，它们是供使用者自行求值的工具。
/// `compile()` 保存内容（共享所有权，相当于 Java 保存引用）；`clone()` 的副本也共享同一份内容。
/// 在 `compile()` 之前调用 `interpolate()`，或下标超出内容范围时，返回空数组
/// （与 Java 不同：Java 在这些情况下抛 `NullPointerException` / `ArrayIndexOutOfBoundsException`）。
/// 对应 Java：com.tacz.guns.api.client.animation.interpolator.Interpolator
class Interpolator {
public:
    virtual ~Interpolator() = default;

    /// 载入关键帧内容。内容在之后被修改会直接影响插值结果（共享，不复制）。
    virtual void compile(std::shared_ptr<AnimationChannelContent const> content) = 0;

    /// 求关键帧 `indexFrom` 到 `indexTo` 之间、比例为 `alpha`（0 ~ 1，0 为起点）的插值。
    /// 起点取 `indexFrom` 的 Post 值，终点取 `indexTo` 的 Pre 值（见 `AnimationChannelContent::values`）。
    /// 返回值长度取决于具体插值器：三轴为 3，四元数为 4 [x, y, z, w]；失败时为空。
    [[nodiscard]] virtual std::vector<float> interpolate(int indexFrom, int indexTo, float alpha) const = 0;

    /// 复制一个插值器（共享已 `compile` 的内容）。
    [[nodiscard]] virtual std::unique_ptr<Interpolator> clone() const = 0;
};

} // namespace tacz::api::client::animation::interpolator
