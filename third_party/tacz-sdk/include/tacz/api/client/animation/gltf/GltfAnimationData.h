#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace tacz::api::client::animation::gltf {

/// glTF 动画采样器的插值方式。
/// 序号与 Java 相同：STEP、LINEAR、SPLINE。`CUBICSPLINE`（glTF 规范里的名字）是 `SPLINE` 的别名。
/// 与 Java 不同：目前没有从 glTF 创建控制器的入口（无 `createControllerFromGltf`），这些类型只是纯数据视图，
/// 本模组内部不会产生或读取它们，需要的话由使用者自行填充、自行求值（例如配合 `interpolator::fromInterpolation`）。
/// 对应 Java：com.tacz.guns.api.client.animation.gltf.AnimationModel.Interpolation
enum class GltfInterpolation : uint8_t {
    /// 阶跃插值。
    STEP        = 0,
    /// 线性插值（Java 对旋转通道会改用四元数球面线性插值 `SLERP`）。
    LINEAR      = 1,
    /// 样条插值。注意 Java 的 `Spline` 插值器是空实现，见 `interpolator::Spline`。
    SPLINE      = 2,
    /// glTF 名称，等同于 `SPLINE`。
    CUBICSPLINE = SPLINE
};

/// glTF 访问器的简化值视图：只保留元素类型、元素个数和已解码的 float 数据，
/// 不含 Java 版的组件类型、bufferView、字节偏移 / 步长、min / max 等信息。
/// 对应 Java：com.tacz.guns.api.client.animation.gltf.AccessorModel
struct AccessorModel {
    /// 元素类型：`"SCALAR"`、`"VEC3"`、`"VEC4"`。
    std::string        type;
    /// 元素个数（不是 float 个数）。
    int                count = 0;
    /// 按元素依次展开的分量数据，长度应为 `count` × 每元素分量数。
    std::vector<float> data;
};

/// glTF 动画采样器：关键帧时间 + 关键帧数值 + 插值方式。
/// 对应 Java：com.tacz.guns.api.client.animation.gltf.AnimationModel.Sampler
struct SamplerModel {
    /// 输入：关键帧时间（`SCALAR`，单位：秒）。
    AccessorModel     input;
    /// 输出：关键帧数值（位移 / 缩放为 `VEC3`，旋转为 `VEC4` 四元数 [x, y, z, w]）。
    AccessorModel     output;
    /// 插值方式，默认线性。
    GltfInterpolation interpolation = GltfInterpolation::LINEAR;
};

/// glTF 节点（骨骼）的简化视图：名称和局部 TRS 变换。不含 Java 版的父子关系和 4×4 矩阵。
/// 对应 Java：com.tacz.guns.api.client.animation.gltf.NodeModel
struct NodeModel {
    /// 节点名称，即动画通道作用的骨骼名。
    std::string          name;
    /// 局部位移 xyz，默认 0。
    std::array<float, 3> translation = {0.0f, 0.0f, 0.0f};
    /// 局部旋转，四元数 [x, y, z, w]，默认单位四元数。
    std::array<float, 4> rotation    = {0.0f, 0.0f, 0.0f, 1.0f};
    /// 局部缩放 xyz，默认 1。
    std::array<float, 3> scale       = {1.0f, 1.0f, 1.0f};
};

/// glTF 动画通道：把一个采样器作用到某个节点的某种变换上。
/// 与 Java 不同：Java 保存目标 `NodeModel` 对象，这里只保存节点名。
/// 对应 Java：com.tacz.guns.api.client.animation.gltf.AnimationModel.Channel
struct ChannelModel {
    /// 目标节点（骨骼）名称。
    std::string  targetNodeName;
    /// 目标变换：`"translation"`、`"rotation"`、`"scale"`（Java 转大写后对应 `ChannelType`）。
    std::string  path;
    /// 该通道使用的采样器。
    SamplerModel sampler;
};

/// 一段 glTF 动画：名称和其所有通道。
/// 对应 Java：com.tacz.guns.api.client.animation.gltf.AnimationModel
struct AnimationModel {
    /// 动画名称。
    std::string               name;
    /// 该动画的所有通道。
    std::vector<ChannelModel> channels;
};

} // namespace tacz::api::client::animation::gltf
