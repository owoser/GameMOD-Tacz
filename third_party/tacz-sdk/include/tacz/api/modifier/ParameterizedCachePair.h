#pragma once

#include <utility>
#include <vector>

#include "tacz/api/modifier/Modifier.h"
#include "tacz/api/modifier/ParameterizedCache.h"

namespace tacz::api::modifier {

/// 工具类：一对 `ParameterizedCache`，用于成对的属性（如 `AttachmentCacheProperty::recoil` 的俯仰 / 偏航）。双端通用。
/// 与 Java 不同：构造函数是公开的，并额外提供成对求值的便捷方法（Java 只能取 `left()` / `right()` 分别求值）。
/// 对应 Java：com.tacz.guns.api.modifier.ParameterizedCachePair
template <typename L = double, typename R = double>
class ParameterizedCachePair {
public:
    /// 两个空缓存。
    ParameterizedCachePair() = default;

    /// 由两个已有缓存构造。
    ParameterizedCachePair(ParameterizedCache<L> left, ParameterizedCache<R> right)
    : mLeft(std::move(left)),
      mRight(std::move(right)) {}

    /// 两侧都没有修改项，只设置默认值。
    [[nodiscard]] static ParameterizedCachePair<L, R> of(L defaultLeft, R defaultRight) {
        return ParameterizedCachePair<L, R>(
            ParameterizedCache<L>::of(defaultLeft),
            ParameterizedCache<R>::of(defaultRight)
        );
    }

    /// 由两侧各自的修改项和默认值构造。
    [[nodiscard]] static ParameterizedCachePair<L, R> of(
        std::vector<Modifier> const& leftModifiers,
        std::vector<Modifier> const& rightModifiers,
        L                            defaultLeft,
        R                            defaultRight
    ) {
        return ParameterizedCachePair<L, R>(
            ParameterizedCache<L>::of(leftModifiers, defaultLeft),
            ParameterizedCache<R>::of(rightModifiers, defaultRight)
        );
    }

    /// 左侧缓存。
    [[nodiscard]] ParameterizedCache<L> const& left() const noexcept { return mLeft; }
    /// 右侧缓存。
    [[nodiscard]] ParameterizedCache<R> const& right() const noexcept { return mRight; }
    /// 同上，可修改的左侧缓存。
    [[nodiscard]] ParameterizedCache<L>&       left() noexcept { return mLeft; }
    /// 同上，可修改的右侧缓存。
    [[nodiscard]] ParameterizedCache<R>&       right() noexcept { return mRight; }

    /// 两侧分别以给定输入只做算术求值（不运行脚本），见 `ParameterizedCache::evalArithmetic`。
    [[nodiscard]] std::pair<L, R> evalArithmetic(double defaultLeft, double defaultRight) const noexcept {
        return {mLeft.evalArithmetic(defaultLeft), mRight.evalArithmetic(defaultRight)};
    }

    /// 同上，以两侧缓存的默认值为输入。
    [[nodiscard]] std::pair<L, R> evalArithmetic() const noexcept {
        return {mLeft.evalArithmetic(), mRight.evalArithmetic()};
    }

    /// 两侧分别以给定输入完整求值（含脚本），见 `ParameterizedCache::eval`。
    [[nodiscard]] std::pair<L, R> eval(double defaultLeft, double defaultRight) const {
        return {mLeft.eval(defaultLeft), mRight.eval(defaultRight)};
    }

    /// 同上，以两侧缓存的默认值为输入。
    [[nodiscard]] std::pair<L, R> eval() const { return {mLeft.eval(), mRight.eval()}; }

private:
    ParameterizedCache<L> mLeft;
    ParameterizedCache<R> mRight;
};

} // namespace tacz::api::modifier
