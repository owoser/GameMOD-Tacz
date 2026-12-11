#pragma once

#include <compare>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace tacz::api {

/// 资源 ID（`namespace:path`），TaCZ API 中所有枪械/弹药/配件/方块/配方 ID 都用它表示。
/// 纯值类型、头文件内实现，可在任意线程使用；可比较、可排序，并特化了 `std::hash`，可作为容器键。
/// 对应 Java：net.minecraft.resources.ResourceLocation
struct ResourceLocation {
    /// 命名空间，如 `tacz`。
    std::string ns;
    /// 路径，如 `ak47`。
    std::string path;

    /// 省略命名空间时使用的默认命名空间 `minecraft`（与 Java 相同）。
    static constexpr std::string_view DefaultNamespace = "minecraft";

    /// 构造空 ID（`empty()` 为 true）。
    ResourceLocation() = default;
    /// 直接用命名空间和路径构造，不做合法性校验；需要校验时用 `parse`。
    ResourceLocation(std::string namespace_, std::string path_)
    : ns(std::move(namespace_)),
      path(std::move(path_)) {}

    /// 解析 `"namespace:path"` 字符串；没有冒号时命名空间取 `minecraft`，按第一个冒号拆分。
    /// 命名空间只允许 `a-z 0-9 _ - .`，路径额外允许 `/`；不合法或任一部分为空时返回 `nullopt`。
    /// 不合法时的行为相当于 Java 的 `ResourceLocation.tryParse`（返回空），不会抛异常。
    [[nodiscard]] static std::optional<ResourceLocation> parse(std::string_view text) {
        ResourceLocation id;
        auto const       colon = text.find(':');
        if (colon == std::string_view::npos) {
            id.ns   = DefaultNamespace;
            id.path = text;
        } else {
            id.ns   = text.substr(0, colon);
            id.path = text.substr(colon + 1);
        }
        if (id.ns.empty() || id.path.empty()) return std::nullopt;
        for (char c : id.ns) {
            if (!validNamespaceChar(c)) return std::nullopt;
        }
        for (char c : id.path) {
            if (!validPathChar(c)) return std::nullopt;
        }
        return id;
    }

    /// 返回命名空间。
    [[nodiscard]] std::string const& getNamespace() const noexcept { return ns; }
    /// 返回路径。
    [[nodiscard]] std::string const& getPath() const noexcept { return path; }
    /// 返回 `"namespace:path"` 形式的字符串。
    [[nodiscard]] std::string        toString() const { return ns + ':' + path; }
    /// 命名空间或路径为空时返回 true（基岩版特有，用来表示“未设置”）。
    [[nodiscard]] bool               empty() const noexcept { return ns.empty() || path.empty(); }

    /// 按 (命名空间, 路径) 逐字段比较。
    auto operator<=>(ResourceLocation const&) const = default;

private:
    static constexpr bool validNamespaceChar(char c) noexcept {
        return c == '_' || c == '-' || c == '.' || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    }
    static constexpr bool validPathChar(char c) noexcept { return validNamespaceChar(c) || c == '/'; }
};

} // namespace tacz::api

/// `ResourceLocation` 的哈希，使其可用作 `std::unordered_map` / `std::unordered_set` 的键。
template <>
struct std::hash<tacz::api::ResourceLocation> {
    size_t operator()(tacz::api::ResourceLocation const& id) const noexcept {
        return std::hash<std::string>{}(id.ns) * 31 + std::hash<std::string>{}(id.path);
    }
};
