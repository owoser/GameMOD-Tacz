#pragma once

#include <array>

class Actor;

namespace tacz::api::client::other {

/// 基岩版第三人称姿态上下文（基岩版骨骼空间中的欧拉角，单位为度），代替 Java 的 rightArm / leftArm / body / head
/// 四个 `ModelPart`（与 Java 不同：Java 用弧度直接改 `ModelPart`）。和 Java 一样，所有旋转都相对模型根而不是父骨骼：
/// TaCZ 会从头和手臂（在基岩版玩家几何体里是 body 的子骨骼）上扣掉躯干的变化，使它们保持这里给出的值，而枢轴跟随躯干。
/// 渲染时只应用手臂的 x / y 旋转，z 分量被忽略、保留原版的手臂摆动（与 Java 只写 xRot / yRot 一致）。
struct ThirdPersonPoseContext {
    /// 头部俯仰角 `head.xRot`（输入）。
    float                headPitchDeg = 0.0f; // head.xRot (input)
    /// 头部偏航角 `head.yRot`，相对躯干（输入）。
    float                headYawDeg   = 0.0f; // head.yRot, relative to the body (input)
    /// 右臂旋转 (x, y, z)（输出）。
    std::array<float, 3> rightArmDeg  = {0.0f, 0.0f, 0.0f};
    /// 左臂旋转 (x, y, z)（输出）。
    std::array<float, 3> leftArmDeg   = {0.0f, 0.0f, 0.0f};
    /// 是否应用该姿态。`ThirdPersonManager::computeArmPose` 调用动画前置为 true，动画可自行清除以跳过本次姿态。
    bool                 valid        = false;
    /// 躯干旋转（对应 Java 的 `body`）：传入当前值，动画可改写为姿态的值（内置 `"minigun"` 与 Java 一样把偏航设为头部偏航 + 0.8 弧度，约 45.8°）。
    std::array<float, 3> bodyDeg      = {0.0f, 0.0f, 0.0f}; // body rotation: the current value in, the pose's out
};

/// 第三人称持枪动画：决定其他玩家（以及第三人称下的本地玩家）手持枪械时的手臂 / 躯干姿态。
/// 实现后通过 `ThirdPersonManager::registerAnimation` 注册，枪包 display 的 `third_person_animation` 字段按名字选用。
/// 只在客户端渲染时调用（渲染线程，每帧、每个持枪玩家都会调用），实现应轻量且不修改游戏状态。
/// 对应 Java：com.tacz.guns.api.client.other.IThirdPersonAnimation
class IThirdPersonAnimation {
public:
    virtual ~IThirdPersonAnimation() = default;

    /// 第三人称动画：主手持有枪械（腰射 / 未瞄准，瞄准进度 `<= 0`）时。`entity` 是持枪实体，可能为 `nullptr`；
    /// 读取 `ctx` 的输入并写入手臂（及可选的躯干）旋转。
    virtual void animateGunHold(Actor const* entity, ThirdPersonPoseContext& ctx) const = 0;

    /// 第三人称动画：枪械瞄准时，`aimProgress` 为瞄准进度，范围 (0, 1]（取自服务端同步的瞄准进度）。其余同上。
    virtual void animateGunAim(Actor const* entity, ThirdPersonPoseContext& ctx, float aimProgress) const = 0;
};

} // namespace tacz::api::client::other
