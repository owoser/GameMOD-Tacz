#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "tacz/api/Macro.h"
#include "tacz/api/modifier/Modifier.h"

namespace tacz::api::modifier {

namespace detail {
/// 内部实现：依次执行 Lua 修改脚本（`x` = 当前值，`r` = `defaultValue`，读 `y`），结果不是有限数时返回 `defaultValue`。
/// 请使用 `ParameterizedCache::eval`，不要直接调用。
TACZ_NDAPI double evalModifierScripts(
    double                          currentValue,
    double                          defaultValue,
    std::vector<std::string> const& scripts
);
} // namespace detail

/// 参数化的属性缓存：把每个乘区（加数和、百分比和、乘数积、脚本列表）的结果保存起来，以便对不同的输入值快速求值。
/// 适用于一些初始值无法直接确定的属性，如后坐力（`AttachmentCacheProperty::recoil` 对每个关键帧值求值）。
/// 公式见 `Modifier`。双端通用，纯头文件实现（脚本求值除外）。
/// 与 Java 不同：结果不是有限数（NaN / 无穷）时回落到输入的默认值；求值结果转换为 `T`（Java 返回 `double`）。
/// 对应 Java：com.tacz.guns.api.modifier.ParameterizedCache
template <typename T = double>
class ParameterizedCache {
public:
    /// 空缓存：不修改任何值，默认值为 0。
    ParameterizedCache() = default;

    /// 由一组修改项构造：累加 `addend`、`percent`，连乘 `max(multiplier, 0)`，收集非空的 `function` 脚本。
    /// 可选的 `defaultAddend` / `defaultPercent` / `defaultMultiplier` 是累加的初值（基岩版扩展）。
    /// 注意此构造不设置默认值（`getDefaultValue()` 为 0），需要默认值时请用 `of`。
    ParameterizedCache(
        std::vector<Modifier> const& modifiers,
        double                       defaultAddend     = 0.0,
        double                       defaultPercent    = 0.0,
        double                       defaultMultiplier = 1.0
    )
    : mAddend(defaultAddend),
      mPercent(defaultPercent),
      mMultiplier(defaultMultiplier) {
        for (auto const& m : modifiers) {
            mAddend += m.addend;
            mPercent += m.percent;
            mMultiplier *= std::max(m.multiplier, 0.0);
            if (!m.function.empty()) {
                mScripts.push_back(m.function);
            }
        }
    }

    /// 没有修改项、默认值为 `defaultValue` 的缓存。
    [[nodiscard]] static ParameterizedCache<T> of(T defaultValue) {
        ParameterizedCache<T> cache;
        cache.mDefaultValue = static_cast<double>(defaultValue);
        return cache;
    }

    /// 由修改项构造并设置默认值。
    [[nodiscard]] static ParameterizedCache<T> of(
        std::vector<Modifier> const& modifiers,
        T                            defaultValue
    ) {
        ParameterizedCache<T> cache(modifiers);
        cache.mDefaultValue = static_cast<double>(defaultValue);
        return cache;
    }

    /// 只做算术部分（不运行脚本，基岩版扩展）：
    /// `(defaultValue + 加数和 + extraAddend) * max(1 + 百分比和 + extraPercent, 0) * 乘数积 * max(extraMultiplier, 0)`。
    /// 结果不是有限数时返回 `defaultValue`。
    [[nodiscard]] T evalArithmetic(
        double defaultValue,
        double extraAddend     = 0.0,
        double extraPercent    = 0.0,
        double extraMultiplier = 1.0
    ) const noexcept {
        double const addend     = defaultValue + mAddend + extraAddend;
        double const percent    = std::max(1.0 + mPercent + extraPercent, 0.0);
        double const multiplier = mMultiplier * std::max(extraMultiplier, 0.0);
        double const value      = addend * percent * multiplier;
        return static_cast<T>(std::isfinite(value) ? value : defaultValue);
    }

    /// 同上，以缓存的默认值为输入。
    [[nodiscard]] T evalArithmetic() const noexcept { return evalArithmetic(mDefaultValue); }

    /// 以 `defaultValue` 为输入完整求值：算术部分之后依次运行脚本（脚本里的 `r` 为 `defaultValue`）。
    [[nodiscard]] T eval(double defaultValue) const {
        return eval(defaultValue, 0.0, 0.0, 1.0);
    }

    /// 同上，额外叠加一组加数 / 百分比 / 乘数（公式见 `evalArithmetic`），与 Java 的四参数 `eval` 相同。
    [[nodiscard]] T eval(
        double defaultValue,
        double extraAddend,
        double extraPercent,
        double extraMultiplier
    ) const {
        double value = static_cast<double>(evalArithmetic(defaultValue, extraAddend, extraPercent, extraMultiplier));
        if (!mScripts.empty()) {
            value = detail::evalModifierScripts(value, defaultValue, mScripts);
        }
        if (!std::isfinite(value)) value = defaultValue;
        return static_cast<T>(value);
    }

    /// 同上，以缓存的默认值为输入。
    [[nodiscard]] T eval() const { return eval(mDefaultValue); }

    /// 默认值（`of` 设置；直接用构造函数时为 0）。
    [[nodiscard]] double                          getDefaultValue() const noexcept { return mDefaultValue; }
    /// 加数之和。
    [[nodiscard]] double                          getAddend() const noexcept { return mAddend; }
    /// 百分比之和（不含基数 1；与 Java 不同，Java 内部保存的是 `1 + 和`）。
    [[nodiscard]] double                          getPercent() const noexcept { return mPercent; }
    /// 乘数之积（每项先钳到 >= 0）。
    [[nodiscard]] double                          getMultiplier() const noexcept { return mMultiplier; }
    /// 按顺序收集的 Lua 脚本源码。
    [[nodiscard]] std::vector<std::string> const& getScripts() const noexcept { return mScripts; }

private:
    double                   mDefaultValue = 0.0;
    double                   mAddend       = 0.0;
    double                   mPercent      = 0.0;
    double                   mMultiplier   = 1.0;
    std::vector<std::string> mScripts;
};

} // namespace tacz::api::modifier
