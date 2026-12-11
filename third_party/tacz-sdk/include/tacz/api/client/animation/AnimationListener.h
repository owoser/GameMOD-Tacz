#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tacz::api::client::animation {

/// 动画通道类型：一个通道只驱动骨骼的一种变换。
/// 对应 Java：com.tacz.guns.api.client.animation.ObjectAnimationChannel.ChannelType
enum class ChannelType : uint8_t {
    /// 位移。
    TRANSLATION = 0,
    /// 旋转。
    ROTATION    = 1,
    /// 缩放。
    SCALE       = 2
};

/// 动画播放方式，序号与 Java 枚举的 ordinal 相同（`AnimationStateContext::runAnimation` 的 `playType` 参数就是这个序号）。
/// 对应 Java：com.tacz.guns.api.client.animation.ObjectAnimation.PlayType
enum class PlayType : uint8_t {
    /// 播放一次，停留在最后一帧（轨道进入 holding 状态）。
    PLAY_ONCE_HOLD = 0,
    /// 播放一次后停止（轨道进入 stopped 状态，关键帧不再影响模型）。
    PLAY_ONCE_STOP = 1,
    /// 循环播放。
    LOOP           = 2
};

/// 动画监听器：接收某根骨骼某个通道每帧求出的动画值，由使用者实现，再自行写回自己的模型。
/// 由 `AnimationListenerSupplier` 提供，`AnimationController::update()` 在调用线程（通常是客户端渲染线程）上回调。
/// 对应 Java：com.tacz.guns.api.client.animation.AnimationListener
class AnimationListener {
public:
    virtual ~AnimationListener() = default;

    /// 推送一次动画值。每次 `AnimationController::update()` 中，每条有该通道的轨道各推送一次。
    /// `values`：`getType()` 为 TRANSLATION 时长度为 3，存 xyz 位移（单位：格，即基岩版动画里的像素值 / 16）；
    /// ROTATION 时长度为 3 或 4：3 表示欧拉角（弧度），4 表示四元数 [x, y, z, w]（只在轨道过渡期间出现，与 Java 相同）；
    /// SCALE 时长度为 3，存 xyz 缩放倍率。
    /// `blend`：该轨道是否混合；混合时应把动画值累加到已有值上，而不是覆盖。
    virtual void update(std::vector<float> const& values, bool blend) = 0;

    /// 该通道的初始值（格式同 `update` 的 `values`）。
    /// Java 只在由 glTF 创建控制器时用它求初始姿态的逆；`Animations::createControllerFromJson` 创建的控制器不会调用它。
    [[nodiscard]] virtual std::vector<float> initialValue() const = 0;
    /// 监听的通道类型。控制器只把监听器挂到同类型的通道上，类型不符的监听器会被忽略。
    [[nodiscard]] virtual ChannelType        getType() const      = 0;
};

/// 监听器提供者：控制器每次 `runAnimation` 时，为新动画的每个通道向它要一个监听器。
/// 对应 Java：com.tacz.guns.api.client.animation.AnimationListenerSupplier
class AnimationListenerSupplier {
public:
    virtual ~AnimationListenerSupplier() = default;

    /// 为骨骼 `nodeName` 的 `type` 通道提供监听器；返回 nullptr 表示不监听该通道。
    /// 返回的监听器类型（`getType()`）必须与 `type` 一致，否则会被丢弃。
    [[nodiscard]] virtual std::shared_ptr<AnimationListener> supplyListeners(
        std::string_view nodeName,
        ChannelType      type
    ) = 0;
};

/// 一根骨骼求值后的变换，处于 TaCZ 动画空间。TaCZ 扩展，Java 没有对应类型。
/// 某个字段为 `nullopt` 表示当前动画没有驱动该通道（应保留模型原值）。
struct BonePose {
    /// 位移 xyz，单位：格（基岩版动画像素值 / 16）。
    std::optional<std::array<float, 3>> translation;
    /// 旋转，欧拉角，单位：弧度（按 Rz * Ry * Rx 组合）。
    std::optional<std::array<float, 3>> rotation;
    /// 缩放 xyz 倍率。
    std::optional<std::array<float, 3>> scale;
};

/// 骨骼名与其求值后变换的配对，`AnimationController::update()` 和本地枪械动画快照以列表形式返回。TaCZ 扩展。
struct BonePoseEntry {
    /// 骨骼名称（动画 JSON 中 `bones` 下的键）。
    std::string boneName;
    /// 该骨骼合成后的变换。
    BonePose    pose;
};

/// 某条轨道的状态快照，由 `AnimationController::getTrackStatus` 返回。TaCZ 扩展（Java 直接暴露 `ObjectAnimationRunner`）。
/// 轨道正在过渡时，除 `transitioning` 外各字段描述的是过渡目标动画。
struct TrackStatus {
    /// 动画名称；轨道没有动画时为空串。
    std::string animationName;
    /// 当前播放进度，单位：秒（不是归一化值）。
    double      progress      = 0.0;
    /// 是否挂起（播放完停在最后一帧）。
    bool        holding       = false;
    /// 是否已停止。
    bool        stopped       = true;
    /// 是否暂停。
    bool        pausing       = false;
    /// 是否正在向新动画过渡。
    bool        transitioning = false;
    /// 轨道上是否有动画（runner）；为 false 时其余字段都是默认值。
    bool        exists        = false;
};

} // namespace tacz::api::client::animation
