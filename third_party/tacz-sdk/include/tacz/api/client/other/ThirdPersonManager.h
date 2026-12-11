#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "tacz/api/Macro.h"
#include "tacz/api/client/other/IThirdPersonAnimation.h"

class Actor;

namespace tacz::api::client::other {

/// 简单的第三人称持枪动画管理器：按名字注册 / 查找 `IThirdPersonAnimation`，并由客户端渲染按枪包的
/// `third_person_animation` 名字驱动。与 Java 一样只内置 `"default"` 和 `"minigun"`（首次访问时自动注册）；
/// `"default"` 不能被替换或注销。姿态在睡觉、攀爬、游泳、鞘翅滑翔时不应用。所有方法线程安全；在专用服务端上可调用但没有渲染效果。
/// 对应 Java：com.tacz.guns.api.client.other.ThirdPersonManager
class ThirdPersonManager {
public:
    /// 注册（或替换）名为 `name` 的动画，对应 Java 的 `register`。名字为空、为 `"default"` 或 `animation` 为空时忽略；
    /// 可以替换 `"minigun"`。
    TACZ_API static void registerAnimation(
        std::string const&                     name,
        std::shared_ptr<IThirdPersonAnimation> animation
    );

    /// 注销名为 `name` 的动画，返回是否确实移除（基岩版扩展）。`"default"` 总是返回 false；可以注销 `"minigun"`。
    TACZ_API static bool unregisterAnimation(std::string_view name);

    /// 按名字获取动画；未注册的名字回落到 `"default"`，与 Java 的 `CACHE.getOrDefault(name, DEFAULT)` 一致，正常情况下不为空。
    [[nodiscard]] TACZ_API static std::shared_ptr<IThirdPersonAnimation> getAnimation(std::string_view name);
    /// 名字是否已注册（精确匹配，不回落，基岩版扩展）。
    [[nodiscard]] TACZ_API static bool                                   hasAnimation(std::string_view name);
    /// 所有已注册的名字（含内置的两个，顺序不固定，基岩版扩展）。
    [[nodiscard]] TACZ_API static std::vector<std::string>               getRegisteredNames();

    /// 计算指定名字的第三人称姿态（基岩版扩展，对应 Java `InnerThirdPersonManager` 的调用逻辑）：未知名字（包括枪包默认的
    /// `"empty"`）回落到 `"default"`，与 Java 一致。用传入的头部角度（度，偏航相对躯干）和当前躯干旋转 `bodyDeg` 构造上下文，
    /// 把 `valid` 置为 true 后调用动画：`aimProgress > 0` 时调用 `animateGunAim`，否则调用 `animateGunHold`。
    /// 返回动画写好的上下文；找不到任何动画时返回 `valid == false`。
    [[nodiscard]] TACZ_API static ThirdPersonPoseContext computeArmPose(
        std::string_view animationName,
        Actor const*     entity,
        float            headPitchDeg,
        float            headYawDeg,
        float            aimProgress,
        std::array<float, 3> const& bodyDeg = {0.0f, 0.0f, 0.0f}
    );
};

} // namespace tacz::api::client::other
