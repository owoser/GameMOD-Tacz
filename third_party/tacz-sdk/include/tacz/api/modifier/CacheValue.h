#pragma once

#include <utility>

namespace tacz::api::modifier {

/// 单个的配件缓存属性值：自定义配件修改器（`IAttachmentModifier<T, K>`）的缓存容器，
/// 由 `initCache` 创建、在 `eval` 中被就地修改。双端通用。
/// 对应 Java：com.tacz.guns.api.modifier.CacheValue
template <typename T>
class CacheValue {
public:
    /// 值初始化的缓存（Java 没有无参构造）。
    CacheValue() = default;
    /// 用给定值构造。
    explicit CacheValue(T value) : mValue(std::move(value)) {}

    /// 读取缓存值。
    [[nodiscard]] T const& getValue() const noexcept { return mValue; }
    /// 同上，可修改的引用。
    [[nodiscard]] T&       getValue() noexcept { return mValue; }

    /// 替换缓存值。
    void setValue(T value) { mValue = std::move(value); }

private:
    T mValue{};
};

} // namespace tacz::api::modifier
