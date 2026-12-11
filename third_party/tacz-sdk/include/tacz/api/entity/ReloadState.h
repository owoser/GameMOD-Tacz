#pragma once

#include <cstdint>

namespace tacz::api::entity {

/// 换弹状态：换弹阶段类型 + 当前阶段剩余时长。由 `IGunOperator::getSynReloadState()` 返回（从服务端同步）。
/// 纯值类型、头文件内实现，双端、任意线程可用。
/// 对应 Java：com.tacz.guns.api.entity.ReloadState
class ReloadState {
public:
    /// 没有进行换弹操作时，倒计时为 -1。
    static constexpr int64_t NOT_RELOADING_COUNTDOWN = -1;

    /// 换弹阶段类型。
    /// 对应 Java：com.tacz.guns.api.entity.ReloadState.StateType
    enum class StateType : int {
        /// 表示当前玩家未进行换弹。
        NOT_RELOADING             = 0,
        /// 表示当前正在进行空仓换弹，并处在填装弹药阶段。
        EMPTY_RELOAD_FEEDING      = 1,
        /// 表示当前正在进行空仓换弹，并处在收尾阶段。
        EMPTY_RELOAD_FINISHING    = 2,
        /// 表示当前正在进行战术快速换弹，并处在填装弹药阶段。
        TACTICAL_RELOAD_FEEDING   = 3,
        /// 表示当前正在进行战术快速换弹，并处在收尾阶段。
        TACTICAL_RELOAD_FINISHING = 4,
    };

    /// 判断该状态是否是空仓换弹过程中的某个阶段（包括收尾阶段）。
    /// 与 Java 不同：Java 中这些判断是 `StateType` 的成员方法，C++ 枚举不能有方法，改为静态函数。
    [[nodiscard]] static constexpr bool isReloadingEmpty(StateType type) noexcept {
        return type == StateType::EMPTY_RELOAD_FEEDING || type == StateType::EMPTY_RELOAD_FINISHING;
    }

    /// 判断该状态是否是战术换弹过程中的某个阶段（包括收尾阶段）。
    [[nodiscard]] static constexpr bool isReloadingTactical(StateType type) noexcept {
        return type == StateType::TACTICAL_RELOAD_FEEDING || type == StateType::TACTICAL_RELOAD_FINISHING;
    }

    /// 判断该状态是否是任意换弹过程中的某个阶段（包括收尾阶段）。
    [[nodiscard]] static constexpr bool isReloading(StateType type) noexcept {
        return isReloadingEmpty(type) || isReloadingTactical(type);
    }

    /// 判断该状态是否是任意换弹过程中的收尾阶段。
    [[nodiscard]] static constexpr bool isReloadFinishing(StateType type) noexcept {
        return type == StateType::EMPTY_RELOAD_FINISHING || type == StateType::TACTICAL_RELOAD_FINISHING;
    }

    /// 构造“未换弹”状态（`NOT_RELOADING`，倒计时 -1）。
    constexpr ReloadState() noexcept = default;
    /// 用指定阶段和剩余时长（毫秒）构造。
    constexpr ReloadState(StateType stateType, int64_t countDown) noexcept
    : mStateType(stateType),
      mCountDown(countDown) {}

    /// 返回当前换弹状态的类型，可用于判断是否正在换弹、换弹处在哪个阶段等。
    [[nodiscard]] constexpr StateType getStateType() const noexcept { return mStateType; }
    /// 设置换弹状态的类型。
    constexpr void                    setStateType(StateType stateType) noexcept { mStateType = stateType; }

    /// 如果状态为 `NOT_RELOADING`，返回 `NOT_RELOADING_COUNTDOWN`（-1），否则返回当前阶段剩余的时长，单位毫秒。
    [[nodiscard]] constexpr int64_t getCountDown() const noexcept {
        return mStateType == StateType::NOT_RELOADING ? NOT_RELOADING_COUNTDOWN : mCountDown;
    }
    /// 设置当前阶段剩余时长，毫秒。
    constexpr void setCountDown(int64_t countDown) noexcept { mCountDown = countDown; }

    /// 同静态版本 `isReloadingEmpty(StateType)`，判断本对象的状态。
    [[nodiscard]] constexpr bool isReloadingEmpty() const noexcept { return isReloadingEmpty(mStateType); }
    /// 同静态版本 `isReloadingTactical(StateType)`，判断本对象的状态。
    [[nodiscard]] constexpr bool isReloadingTactical() const noexcept { return isReloadingTactical(mStateType); }
    /// 同静态版本 `isReloading(StateType)`，判断本对象的状态。
    [[nodiscard]] constexpr bool isReloading() const noexcept { return isReloading(mStateType); }
    /// 同静态版本 `isReloadFinishing(StateType)`，判断本对象的状态。
    [[nodiscard]] constexpr bool isReloadFinishing() const noexcept { return isReloadFinishing(mStateType); }

    /// 比较换弹阶段和保存的原始倒计时，包含 `NOT_RELOADING` 状态下保存的倒计时（同 Java）。
    constexpr bool operator==(ReloadState const& other) const noexcept {
        return mStateType == other.mStateType && mCountDown == other.mCountDown;
    }

private:
    StateType mStateType = StateType::NOT_RELOADING;
    int64_t   mCountDown = NOT_RELOADING_COUNTDOWN;
};

} // namespace tacz::api::entity
