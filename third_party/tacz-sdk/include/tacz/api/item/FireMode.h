#pragma once

#include <cstdint>
#include <string_view>

namespace tacz::api::item::gun {

/// 枪械开火模式，存放在枪械 NBT 的 `GunFireMode` 字符串标签中（写入的是 `fireModeToName` 的大写名字）。
/// 纯数据类型，双端可用。
/// 与 Java 不同：底层数值不是 Java 的 ordinal（Java 里 `UNKNOWN` 排在最后），不要拿数值与 Java 互通，请用名字。
/// 对应 Java：com.tacz.guns.api.item.gun.FireMode
enum class FireMode : uint8_t {
    /// 未知的其他情况：NBT 中没有或无法识别开火模式时使用。
    UNKNOWN = 0,
    /// 全自动。
    AUTO    = 1,
    /// 半自动。
    SEMI    = 2,
    /// 多连发。
    BURST   = 3,
};

/// 对应 `FireMode.fromName`，ASCII 开火模式名的比较忽略大小写。
/// 只识别 `AUTO` / `SEMI` / `BURST`，其余（包括 `"UNKNOWN"` 和空串）都返回 `FireMode::UNKNOWN`。
[[nodiscard]] inline constexpr FireMode fireModeFromName(std::string_view name) noexcept {
    auto is = [name](std::string_view upper) {
        if (name.size() != upper.size()) return false;
        for (size_t i = 0; i < name.size(); ++i) {
            char ch = name[i];
            if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
            if (ch != upper[i]) return false;
        }
        return true;
    };
    if (is("AUTO")) return FireMode::AUTO;
    if (is("SEMI")) return FireMode::SEMI;
    if (is("BURST")) return FireMode::BURST;
    return FireMode::UNKNOWN;
}

/// 返回开火模式的大写名字（等价于 Java 的 `FireMode.name()`），即写入 `GunFireMode` 标签的字符串；
/// 越界值返回 `"UNKNOWN"`。
[[nodiscard]] inline constexpr std::string_view fireModeToName(FireMode mode) noexcept {
    switch (mode) {
    case FireMode::AUTO:
        return "AUTO";
    case FireMode::SEMI:
        return "SEMI";
    case FireMode::BURST:
        return "BURST";
    default:
        return "UNKNOWN";
    }
}

} // namespace tacz::api::item::gun

/// 把 `gun` 子命名空间里的开火模式类型和函数导出到 `tacz::api::item`，方便直接使用。
namespace tacz::api::item {
using gun::FireMode;
using gun::fireModeFromName;
using gun::fireModeToName;
} // namespace tacz::api::item
