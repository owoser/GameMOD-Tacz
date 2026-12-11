#pragma once

#include <cstdint>
#include <vector>

namespace tacz::api::client::animation {

/// 单个动画通道（某根骨骼的位移 / 旋转 / 缩放）的关键帧数据，供 `interpolator::Interpolator::compile` 使用。
/// 纯数据结构，不依赖游戏状态，双端都可以构造；目前只有 `Interpolators.h` 里的头文件插值器读取它，
/// `Animations::createControllerFromJson` 创建的控制器内部使用自己的数据结构，不会产生或读取它。
/// 对应 Java：com.tacz.guns.api.client.animation.AnimationChannelContent
struct AnimationChannelContent {
    /// 每个关键帧使用的插值方式。只有 `CustomInterpolator` 读取它；对使用一般插值器（`Linear`、`SLerp` 等）的通道没有意义。
    /// 对应 Java：`AnimationChannelContent.LerpMode`
    enum class LerpMode : uint8_t {
        /// 线性插值（旋转通道按欧拉角逐分量线性插值）。
        LINEAR           = 0,
        /// 四元数球面线性插值；只有起止两个关键帧都是该模式时才生效。
        SPHERICAL_LINEAR = 1,
        /// 三次样条曲线插值（与 Blockbench 的 `THREE.SplineCurve` 表现一致，名字沿用 Catmull-Rom）。
        CATMULLROM       = 2,
        /// 四元数 Squad 球面样条插值；起止任一关键帧是该模式即生效。
        SPHERICAL_SQUAD  = 3
    };

    /// 关键帧时间，单位：秒，应按升序排列，下标与 `values` 一一对应。
    std::vector<float> keyframeTimeS;
    /// 关键帧数值，每个关键帧一项，顺序与 `keyframeTimeS` 对应。
    /// 位移 / 缩放：3 个数（xyz），或 6 个数 [pre, post]（前 3 个是 Pre 值，后 3 个是 Post 值）。
    /// 旋转：4 个数（四元数 [x, y, z, w]）或 8 个数 [pre, post]（前 4 个是 Pre 值，后 4 个是 Post 值），也可以是欧拉角（弧度）3 / 6 个数。
    /// 插值时以起点关键帧的 Post 值为起点、终点关键帧的 Pre 值为终点。
    std::vector<std::vector<float>> values;
    /// 每个关键帧的插值方式，下标与 `values` 对应；只被 `CustomInterpolator` 使用，且长度不能小于 `values`，
    /// 否则 `CustomInterpolator::interpolate` 返回空数组。
    std::vector<LerpMode>           lerpModes;
};

} // namespace tacz::api::client::animation
