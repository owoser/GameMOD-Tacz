#pragma once

#include <cstdint>

namespace tacz::api {

/// 逻辑端：标识事件/缓存属于客户端逻辑还是服务端逻辑。
/// 约定：本地玩家相关的客户端事件（预测、服务端转发后重新发布）为 `CLIENT`，其余均为 `SERVER`；
/// 集成服务器（单人/局域网主机）上服务端逻辑依然是 `SERVER`。
/// 对应 Java：net.minecraftforge.fml.LogicalSide
enum class LogicalSide : uint8_t {
    /// 客户端逻辑。
    CLIENT = 0,
    /// 服务端逻辑。
    SERVER = 1,
};

/// 是否为 `LogicalSide::CLIENT`（对应 Java `LogicalSide.isClient()`）。
[[nodiscard]] constexpr bool isClient(LogicalSide side) noexcept { return side == LogicalSide::CLIENT; }
/// 是否为 `LogicalSide::SERVER`（对应 Java `LogicalSide.isServer()`）。
[[nodiscard]] constexpr bool isServer(LogicalSide side) noexcept { return side == LogicalSide::SERVER; }

} // namespace tacz::api
