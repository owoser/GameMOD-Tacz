#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "tacz/api/client/animation/interpolator/Interpolator.h"

namespace tacz::api::client::animation::interpolator {

/// 内部实现细节（移植自 Java `MathUtil` 与 JOML），不属于稳定 API，请勿直接使用。
namespace detail {

/// 四元数，分量顺序 [x, y, z, w]。
using Quat = std::array<float, 4>;

/// 对应 Java `MathUtil.toQuaternion(pitch, yaw, roll)`：欧拉角（弧度）转四元数 [x, y, z, w]。
inline std::vector<float> toQuaternion(float pitch, float yaw, float roll) {
    double cy = std::cos(roll * 0.5), sy = std::sin(roll * 0.5);
    double cp = std::cos(yaw * 0.5), sp = std::sin(yaw * 0.5);
    double cr = std::cos(pitch * 0.5), sr = std::sin(pitch * 0.5);
    return {static_cast<float>(cy * cp * sr - sy * sp * cr), static_cast<float>(sy * cp * sr + cy * sp * cr),
        static_cast<float>(sy * cp * cr - cy * sp * sr), static_cast<float>(cy * cp * cr + sy * sp * sr)};
}

/// 对应 Java `MathUtil.toEulerAngles(float[])`：四元数 [x, y, z, w] 转欧拉角（弧度）。
inline std::vector<float> toEulerAngles(std::vector<float> const& q) {
    std::vector<float> angles(3);
    double sinrCosp = 2 * (q[3] * q[0] + q[1] * q[2]);
    double cosrCosp = 1 - 2 * (q[0] * q[0] + q[1] * q[1]);
    angles[0]       = static_cast<float>(std::atan2(sinrCosp, cosrCosp));
    double sinp     = 2 * (q[3] * q[1] - q[2] * q[0]);
    if (std::abs(sinp) >= 1) angles[1] = static_cast<float>(std::copysign(3.14159265358979323846 / 2, sinp));
    else angles[1] = static_cast<float>(std::asin(sinp));
    double sinyCosp = 2 * (q[3] * q[2] + q[1] * q[0]);
    double cosyCosp = 1 - 2 * (q[1] * q[1] + q[2] * q[2]);
    angles[2]       = static_cast<float>(std::atan2(sinyCosp, cosyCosp));
    return angles;
}

/// 对应 Java `MathUtil.slerp(float[], float[], float)`：四元数球面线性插值，走最短路径，结果不归一化。
inline std::vector<float> slerp(float const* from, float const* to, float alpha) {
    float ax = from[0], ay = from[1], az = from[2], aw = from[3];
    float bx = to[0], by = to[1], bz = to[2], bw = to[3];
    float dot = ax * bx + ay * by + az * bz + aw * bw;
    if (dot < 0) {
        bx  = -bx;
        by  = -by;
        bz  = -bz;
        bw  = -bw;
        dot = -dot;
    }
    float s0, s1;
    if ((1.0 - dot) > 1e-6f) {
        float omega       = static_cast<float>(std::acos(dot));
        float invSinOmega = 1.0f / static_cast<float>(std::sin(omega));
        s0                = static_cast<float>(std::sin((1.0 - alpha) * omega)) * invSinOmega;
        s1                = static_cast<float>(std::sin(alpha * omega)) * invSinOmega;
    } else {
        s0 = 1.0f - alpha;
        s1 = alpha;
    }
    return {s0 * ax + s1 * bx, s0 * ay + s1 * by, s0 * az + s1 * bz, s0 * aw + s1 * bw};
}

/// 对应 Java `MathUtil.splineCurve(y, 0.5, alpha)`：四个控制点的三次样条（与 Blockbench `THREE.SplineCurve` 一致）；
/// Java 公式里并没有用到张力参数 0.5。
inline float splineCurve(std::array<float, 4> const& y, float alpha) {
    float v0 = (y[2] - y[0]) * 0.5f;
    float v1 = (y[3] - y[1]) * 0.5f;
    float t2 = alpha * alpha;
    float t3 = alpha * t2;
    float h1 = 2.f * t3 - 3.f * t2 + 1.f;
    float h2 = -2.f * t3 + 3.f * t2;
    float h3 = t3 - 2.f * t2 + alpha;
    float h4 = t3 - t2;
    return h1 * y[1] + h2 * y[2] + h3 * v0 + h4 * v1;
}

/// `CustomInterpolator.squad` 用到的 JOML `Quaternionf` 运算。
inline Quat quat(std::vector<float> const& q) { return {q[0], q[1], q[2], q[3]}; }
inline float dot(Quat const& a, Quat const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; }
inline Quat  conjugate(Quat const& q) { return {-q[0], -q[1], -q[2], q[3]}; }
inline Quat  mul(Quat const& a, Quat const& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
         a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
inline Quat scale(Quat q, float s) {
    for (auto& v : q) v *= s;
    return q;
}
inline Quat add(Quat const& a, Quat const& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3]}; }
inline Quat log(Quat q) {
    double sin   = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
    double theta = std::atan2(sin, q[3]);
    if (sin > 0.0005f) q = scale(q, static_cast<float>(theta / sin));
    q[3] = 0;
    return q;
}
inline Quat exp(Quat q) {
    double theta = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
    double cos   = std::cos(theta);
    if (cos < 0.9995) q = scale(q, static_cast<float>(std::sin(theta) / theta));
    q[3] = static_cast<float>(cos);
    return q;
}
/// 对应 Java `CustomInterpolator.intermediate`（Squad 的中间控制点）。Java 的 `reverse()` 把调用者的四元数取反后
/// 返回的却是未改变的副本，所以“翻到同一半球”的步骤实际上不会改变 q0 和 q2；这里照此保留。
inline Quat intermediate(Quat const& q0, Quat const& q1, Quat const& q2) {
    Quat m0     = mul(conjugate(q0), q1);
    Quat m1     = mul(conjugate(q1), q2);
    Quat logSum = add(log(m0), scale(log(m1), -1.f));
    return mul(q1, exp(scale(logSum, 0.25f)));
}

/// 内容已编译且下标在 `values` 范围内。
inline bool valid(AnimationChannelContent const* content, int index) {
    return content && index >= 0 && static_cast<size_t>(index) < content->values.size();
}

} // namespace detail

/// 线性插值器：逐分量线性插值，结果总是 3 个分量（用于位移 / 缩放 / 欧拉角）。
/// 起点值有 6 个时取后 3 个（Post 值）作为插值起点；`indexFrom == indexTo` 时直接返回该关键帧的 Post 值。
/// 数据长度不足时返回空数组。
/// 对应 Java：com.tacz.guns.api.client.animation.interpolator.Linear
class Linear final : public Interpolator {
    std::shared_ptr<AnimationChannelContent const> mContent;

public:
    void compile(std::shared_ptr<AnimationChannelContent const> content) override { mContent = std::move(content); }

    [[nodiscard]] std::vector<float> interpolate(int indexFrom, int indexTo, float alpha) const override {
        auto const* c = mContent.get();
        if (!detail::valid(c, indexFrom) || !detail::valid(c, indexTo)) return {};
        auto const& from   = c->values[indexFrom];
        auto const& to     = c->values[indexTo];
        size_t      offset = from.size() == 6 ? 3 : 0;
        if (from.size() < offset + 3 || (indexFrom != indexTo && to.size() < 3)) return {};
        std::vector<float> result(3);
        for (size_t i = 0; i < 3; ++i) {
            result[i] = indexFrom == indexTo ? from[i + offset] : from[i + offset] * (1 - alpha) + to[i] * alpha;
        }
        return result;
    }

    [[nodiscard]] std::unique_ptr<Interpolator> clone() const override { return std::make_unique<Linear>(*this); }
};

/// 阶跃插值器：不做过渡。`alpha < 1`（或 `indexFrom == indexTo`）时返回起点关键帧的 Post 值，
/// `alpha >= 1` 时返回终点关键帧的 Pre 值；分量个数与数据一致（3 或 4）。
/// 对应 Java：com.tacz.guns.api.client.animation.interpolator.Step
class Step final : public Interpolator {
    std::shared_ptr<AnimationChannelContent const> mContent;

    static size_t preLength(size_t length) { return length == 8 ? 4 : length == 6 ? 3 : length; }

public:
    void compile(std::shared_ptr<AnimationChannelContent const> content) override { mContent = std::move(content); }

    [[nodiscard]] std::vector<float> interpolate(int indexFrom, int indexTo, float alpha) const override {
        auto const* c = mContent.get();
        if (!detail::valid(c, indexFrom) || !detail::valid(c, indexTo)) return {};
        auto const& from = c->values[indexFrom];
        if (alpha < 1 || indexFrom == indexTo) {
            size_t offset = from.size() == 8 ? 4 : from.size() == 6 ? 3 : 0;
            return {from.begin() + static_cast<std::ptrdiff_t>(offset), from.end()};
        }
        auto const& to = c->values[indexTo];
        return {to.begin(), to.begin() + static_cast<std::ptrdiff_t>(preLength(to.size()))};
    }

    [[nodiscard]] std::unique_ptr<Interpolator> clone() const override { return std::make_unique<Step>(*this); }
};

/// 四元数球面线性插值器（四元数 [x, y, z, w]），走最短路径，结果不归一化（与 Java 相同）。
/// 关键帧值必须是四元数：有 8 个时取后 4 个（Post 值）作为插值起点；长度不足 4 时返回空数组。
/// 对应 Java：com.tacz.guns.api.client.animation.interpolator.SLerp
class SLerp final : public Interpolator {
    std::shared_ptr<AnimationChannelContent const> mContent;

public:
    void compile(std::shared_ptr<AnimationChannelContent const> content) override { mContent = std::move(content); }

    [[nodiscard]] std::vector<float> interpolate(int indexFrom, int indexTo, float alpha) const override {
        auto const* c = mContent.get();
        if (!detail::valid(c, indexFrom) || !detail::valid(c, indexTo)) return {};
        auto const& from   = c->values[indexFrom];
        size_t      offset = from.size() == 8 ? 4 : 0;
        if (from.size() < offset + 4) return {};
        float const* a = from.data() + offset;
        float const* b = a;
        if (indexFrom != indexTo) {
            if (c->values[indexTo].size() < 4) return {};
            b = c->values[indexTo].data();
        }
        return detail::slerp(a, b, alpha);
    }

    [[nodiscard]] std::unique_ptr<Interpolator> clone() const override { return std::make_unique<SLerp>(*this); }
};

/// 样条插值器——在 TaCZ 1.2.0 里是未完成的空实现（Java 源码全是 TODO）：`compile` 什么都不做，
/// `interpolate` 恒返回 {0, 0, 0, 1}。需要样条曲线请用 `CustomInterpolator`（`CATMULLROM`）。
/// 与 Java 不同：Java 的 `clone()` 返回 null，这里返回一个新的 `Spline`。
/// 对应 Java：com.tacz.guns.api.client.animation.interpolator.Spline
class Spline final : public Interpolator {
public:
    void compile(std::shared_ptr<AnimationChannelContent const>) override {}

    [[nodiscard]] std::vector<float> interpolate(int, int, float) const override { return {0, 0, 0, 1}; }

    [[nodiscard]] std::unique_ptr<Interpolator> clone() const override { return std::make_unique<Spline>(*this); }
};

/// 自定义插值器：按 `AnimationChannelContent::lerpModes` 逐段选择插值方式，与 TaCZ 解析基岩版动画时的做法一致：
/// - 起止两帧都是 `SPHERICAL_LINEAR`：四元数球面线性插值，返回 4 个分量；
/// - 任一帧是 `SPHERICAL_SQUAD`：四元数 Squad 插值，返回 4 个分量；
/// - 任一帧是 `CATMULLROM`：三次样条插值（为贴合 Blockbench 的 `THREE.SplineCurve`，并非真正的 Catmull-Rom），返回 3 个分量；
/// - 其余：逐分量线性插值，返回 3 个分量。
/// 需要时会在欧拉角（弧度）与四元数之间自动转换。插值起点取 Post 值，终点取 Pre 值；只有一个关键帧时
/// 按 `alpha > 0` 返回其 Post 值，否则返回 Pre 值。
/// 本类不知道通道类型，球面模式总按四元数计算（与 Java 相同）；“非旋转通道上的球面插值降级为线性”只发生在
/// `Animations::createControllerFromJson` 解析 JSON 时，与本类无关。
/// 与 Java 不同：`lerpModes` 比 `values` 短时返回空数组；某个关键帧的数据长度不足时按全 0 处理（Java 抛异常）。
/// 对应 Java：com.tacz.guns.api.client.animation.interpolator.CustomInterpolator
class CustomInterpolator final : public Interpolator {
    using LerpMode = AnimationChannelContent::LerpMode;
    std::shared_ptr<AnimationChannelContent const> mContent;

    [[nodiscard]] std::vector<float> getValue(int index, bool needOffset) const {
        auto const& v            = mContent->values[index];
        bool        isQuaternion = v.size() == 4 || v.size() == 8;
        size_t      offset       = needOffset ? (v.size() == 8 ? 4 : v.size() == 6 ? 3 : 0) : 0;
        size_t      count        = isQuaternion ? 4 : 3;
        if (v.size() < offset + count) return std::vector<float>(count, 0.f);
        return {v.begin() + static_cast<std::ptrdiff_t>(offset), v.begin() + static_cast<std::ptrdiff_t>(offset + count)};
    }
    [[nodiscard]] std::vector<float> getAsQuaternion(int index, bool needOffset) const {
        auto r = getValue(index, needOffset);
        return r.size() == 3 ? detail::toQuaternion(r[0], r[1], r[2]) : r;
    }
    [[nodiscard]] std::vector<float> getAsThreeAxis(int index, bool needOffset) const {
        auto r = getValue(index, needOffset);
        return r.size() == 4 ? detail::toEulerAngles(r) : r;
    }
    [[nodiscard]] int lastIndex() const { return static_cast<int>(mContent->values.size()) - 1; }

    [[nodiscard]] std::vector<float> doOtherLerp(int indexFrom, int indexTo, float alpha) const {
        if (indexFrom == indexTo) return getValue(indexTo, alpha > 0);
        auto from = getAsThreeAxis(indexFrom, true);
        auto to   = getAsThreeAxis(indexTo, false);
        std::vector<float> result(3);
        for (int i = 0; i < 3; ++i) result[i] = from[i] * (1 - alpha) + to[i] * alpha;
        return result;
    }
    [[nodiscard]] std::vector<float> doCatmullromLerp(int indexFrom, int indexTo, float alpha) const {
        if (mContent->values.size() == 1) return getValue(0, alpha > 0);
        int  prev   = indexFrom == 0 ? 0 : indexFrom - 1;
        int  next   = indexTo == lastIndex() ? lastIndex() : indexTo + 1;
        auto vPrev  = getAsThreeAxis(prev, true);
        auto vFrom  = getAsThreeAxis(indexFrom, false);
        auto vTo    = getAsThreeAxis(indexTo, false);
        auto vNext  = getAsThreeAxis(next, false);
        std::vector<float> result(3);
        for (int i = 0; i < 3; ++i) result[i] = detail::splineCurve({vPrev[i], vFrom[i], vTo[i], vNext[i]}, alpha);
        return result;
    }
    [[nodiscard]] std::vector<float> doSphericalLinear(int indexFrom, int indexTo, float alpha) const {
        if (mContent->values.size() == 1) return getAsQuaternion(0, alpha > 0);
        auto q0 = getAsQuaternion(indexFrom, true);
        auto q1 = getAsQuaternion(indexTo, false);
        return detail::slerp(q0.data(), q1.data(), alpha);
    }
    [[nodiscard]] std::vector<float> doSphericalSquad(int indexFrom, int indexTo, float alpha) const {
        if (mContent->values.size() == 1) return getAsQuaternion(0, alpha > 0);
        int prev = indexFrom == 0 ? 0 : indexFrom - 1;
        int next = indexTo == lastIndex() ? lastIndex() : indexTo + 1;
        return squad(getAsQuaternion(prev, true), getAsQuaternion(indexFrom, false), getAsQuaternion(indexTo, false),
            getAsQuaternion(next, false), alpha);
    }

public:
    /// 对应 Java `CustomInterpolator.squad`：四元数 Squad 插值，`q1` → `q2` 段，`q0` / `q3` 为前后邻居，`t` 取 0 ~ 1。
    /// 四个参数都必须至少有 4 个分量 [x, y, z, w]，否则行为未定义。
    [[nodiscard]] static std::vector<float> squad(
        std::vector<float> const& q0, std::vector<float> const& q1, std::vector<float> const& q2,
        std::vector<float> const& q3, float t
    ) {
        auto s1     = detail::intermediate(detail::quat(q0), detail::quat(q1), detail::quat(q2));
        auto s2     = detail::intermediate(detail::quat(q1), detail::quat(q2), detail::quat(q3));
        auto slerp1 = detail::slerp(q1.data(), q2.data(), t);
        auto slerp2 = detail::slerp(s1.data(), s2.data(), t);
        return detail::slerp(slerp1.data(), slerp2.data(), 2 * t * (1 - t));
    }

    void compile(std::shared_ptr<AnimationChannelContent const> content) override { mContent = std::move(content); }

    [[nodiscard]] std::vector<float> interpolate(int indexFrom, int indexTo, float alpha) const override {
        auto const* c = mContent.get();
        if (!detail::valid(c, indexFrom) || !detail::valid(c, indexTo)) return {};
        if (c->lerpModes.size() < c->values.size()) return {};
        LerpMode from = c->lerpModes[indexFrom];
        LerpMode to   = c->lerpModes[indexTo];
        if (from == LerpMode::SPHERICAL_LINEAR && to == LerpMode::SPHERICAL_LINEAR) {
            return doSphericalLinear(indexFrom, indexTo, alpha);
        }
        if (from == LerpMode::SPHERICAL_SQUAD || to == LerpMode::SPHERICAL_SQUAD) {
            return doSphericalSquad(indexFrom, indexTo, alpha);
        }
        if (from == LerpMode::CATMULLROM || to == LerpMode::CATMULLROM) return doCatmullromLerp(indexFrom, indexTo, alpha);
        return doOtherLerp(indexFrom, indexTo, alpha);
    }

    [[nodiscard]] std::unique_ptr<Interpolator> clone() const override {
        return std::make_unique<CustomInterpolator>(*this);
    }
};

/// 插值器类型，配合 `fromInterpolation` 使用。
/// 对应 Java：com.tacz.guns.api.client.animation.interpolator.InterpolatorUtil（`InterpolatorType` 枚举）
enum class InterpolatorType : uint8_t {
    /// 线性，见 `Linear`。
    LINEAR = 0,
    /// 四元数球面线性，见 `SLerp`。
    SLERP  = 1,
    /// 样条，见 `Spline`（空实现）。
    SPLINE = 2,
    /// 阶跃，见 `Step`。
    STEP   = 3
};

/// 按类型创建一个新的（未 `compile` 的）插值器；未知值返回 `Linear`。对应 Java `InterpolatorUtil.fromInterpolation`。
[[nodiscard]] inline std::unique_ptr<Interpolator> fromInterpolation(InterpolatorType interpolation) {
    switch (interpolation) {
    case InterpolatorType::SPLINE: return std::make_unique<Spline>();
    case InterpolatorType::STEP: return std::make_unique<Step>();
    case InterpolatorType::SLERP: return std::make_unique<SLerp>();
    default: return std::make_unique<Linear>();
    }
}

} // namespace tacz::api::client::animation::interpolator
