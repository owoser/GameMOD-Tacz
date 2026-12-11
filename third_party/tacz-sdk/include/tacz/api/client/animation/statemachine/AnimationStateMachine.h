#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "tacz/api/client/animation/AnimationController.h"
#include "tacz/api/client/animation/AnimationListener.h"
#include "tacz/api/client/animation/DiscreteTrackArray.h"

namespace tacz::api::client::animation::statemachine {

/// 轨道数组不匹配异常：`AnimationStateContext` 的轨道方法发现绑定的状态机控制器正在更新的不是本 context 的
/// `DiscreteTrackArray` 时抛出（例如控制器的 `setUpdatingTrackArray` 被别处改过）。
/// 对应 Java：com.tacz.guns.api.client.animation.statemachine.TrackArrayMismatchException
class TrackArrayMismatchException : public std::runtime_error {
public:
    /// 默认消息 `"track array mismatch"`。
    TrackArrayMismatchException() : std::runtime_error("track array mismatch") {}
    /// 自定义消息。
    explicit TrackArrayMismatchException(std::string const& msg) : std::runtime_error(msg) {}
};

class AnimationStateContext;

/// `AnimationStateMachine<T>` 中与上下文类型 `T` 无关的部分（相当于 Java 的 `AnimationStateMachine<?>`），
/// 供 `AnimationStateContext` 持有绑定的状态机。一般不直接使用，请用 `AnimationStateMachine<T>`。
/// 析构时自动与 context 解绑（并清除控制器上绑定的轨道数组）。
class AnimationStateMachineBase {
public:
    /// 绑定一个动画控制器；控制器必须比状态机活得久。
    explicit AnimationStateMachineBase(AnimationController& animationController) noexcept
    : mAnimationController(&animationController) {}
    AnimationStateMachineBase(AnimationStateMachineBase const&)            = delete;
    AnimationStateMachineBase& operator=(AnimationStateMachineBase const&) = delete;
    virtual ~AnimationStateMachineBase();

    /// 对状态机进行一次输入，可能触发状态转移，见 `AnimationStateMachine::trigger`。
    virtual void trigger(std::string const& condition) = 0;

    /// 状态机控制的动画控制器。
    [[nodiscard]] AnimationController& getAnimationController() const noexcept { return *mAnimationController; }

protected:
    friend class AnimationStateContext;
    AnimationStateContext* mContext = nullptr;

private:
    AnimationController* mAnimationController;
};

/// 动画状态上下文：承载状态行为可能需要的各种参数，并提供给状态脚本操作轨道与动画的接口。
/// 可继承以加入自己的字段，作为 `AnimationStateMachine<T>` 的 `T`。
/// 它自己持有一个 `DiscreteTrackArray`；绑定到状态机（`AnimationStateMachine::setContext`）时，把这个数组交给
/// 状态机的 `AnimationController`（`setUpdatingTrackArray`），控制器的 `update()` 只按该数组推进轨道。
/// 需要状态机的方法在未绑定时抛 `std::logic_error`（Java 抛 `IllegalStateException`）；轨道方法在控制器
/// 正在更新别的数组时抛 `TrackArrayMismatchException`，与 Java 相同。
/// 本类方法只是转发到控制器，不加锁，须与控制器在同一线程（通常是客户端渲染线程）调用。
/// 与 Java 不同：轨道编号最终交给 `AnimationController`，编号 >= 4096 的轨道上的播放类操作会被控制器忽略。
/// 析构时自动与状态机解绑。
/// 对应 Java：com.tacz.guns.api.client.animation.statemachine.AnimationStateContext
class AnimationStateContext {
public:
    /// 创建一个未绑定状态机、轨道数组为空的上下文。
    AnimationStateContext() = default;
    AnimationStateContext(AnimationStateContext const&)            = delete;
    AnimationStateContext& operator=(AnimationStateContext const&) = delete;
    virtual ~AnimationStateContext() {
        if (mStateMachine) {
            mStateMachine->mContext = nullptr;
            setStateMachine(nullptr);
        }
    }

    /// 上下文绑定的状态机；未绑定时为 nullptr。状态机脚本不要调用此方法。
    [[nodiscard]] AnimationStateMachineBase* getStateMachine() const noexcept { return mStateMachine; }
    /// 上下文的离散轨道序列。状态机脚本不要调用此方法。
    [[nodiscard]] DiscreteTrackArray&        getTrackArray() noexcept { return mTrackArray; }
    /// 同上，只读版本。
    [[nodiscard]] DiscreteTrackArray const&  getTrackArray() const noexcept { return mTrackArray; }

    /// 分配一个新的轨道行，返回新轨道行的下标。
    /// 状态机对应的轨道数组不是本 context 的实例时抛 `TrackArrayMismatchException`（未绑定状态机时不检查）。
    int addTrackLine() {
        checkTrackArray();
        return mTrackArray.addTrackLine();
    }
    /// 确保至少有 `size` 个轨道行。轨道数组不匹配时抛 `TrackArrayMismatchException`。
    void ensureTrackLineSize(int size) {
        checkTrackArray();
        mTrackArray.ensureCapacity(size);
    }
    /// 轨道行的数量。轨道数组不匹配时抛 `TrackArrayMismatchException`。
    [[nodiscard]] int getTrackLineSize() const {
        checkTrackArray();
        return mTrackArray.getTrackLineSize();
    }
    /// 为轨道行 `index` 分配一条新轨道，返回新轨道编号（轨道在控制器中的“指针”）。
    /// 轨道数组不匹配时抛 `TrackArrayMismatchException`；轨道行不存在时抛 `std::out_of_range`。
    int assignNewTrack(int index) {
        checkTrackArray();
        return mTrackArray.assignNewTrack(index);
    }
    /// 优先返回轨道行 `index` 中的空闲轨道（没有动画或已停止；`interruptHolding` 为 true 时挂起的轨道也视为空闲），
    /// 没有空闲轨道则分配一条新轨道（见 `assignNewTrack`），返回轨道在控制器中的指针。
    /// 未绑定状态机时抛 `std::logic_error`；轨道数组不匹配时抛 `TrackArrayMismatchException`；轨道行不存在时抛 `std::out_of_range`。
    int findIdleTrack(int index, bool interruptHolding) {
        auto& stateMachine = checkStateMachine();
        checkTrackArray();
        auto& controller = stateMachine.getAnimationController();
        for (int track : mTrackArray.getByIndex(index)) {
            if (controller.isTrackIdle(track, interruptHolding)) return track;
        }
        return mTrackArray.assignNewTrack(index);
    }
    /// 保证轨道行 `index` 有至少 `amount` 条轨道。
    /// 轨道数组不匹配时抛 `TrackArrayMismatchException`；轨道行不存在时抛 `std::out_of_range`。
    void ensureTracksAmount(int index, int amount) {
        checkTrackArray();
        mTrackArray.ensureTrackAmount(index, amount);
    }
    /// 获取轨道指针：轨道行 `trackLineIndex` 中第 `trackIndex` 条轨道在控制器中的编号；轨道不存在时返回 -1
    /// （与 Java 不同：负下标也返回 -1，Java 会抛异常）。轨道数组不匹配时抛 `TrackArrayMismatchException`。
    [[nodiscard]] int getTrack(int trackLineIndex, int trackIndex) const {
        checkTrackArray();
        if (trackLineIndex < 0 || trackLineIndex >= mTrackArray.getTrackLineSize()) return -1;
        auto const& tracks = mTrackArray.getByIndex(trackLineIndex);
        if (trackIndex < 0 || trackIndex >= static_cast<int>(tracks.size())) return -1;
        return tracks[trackIndex];
    }
    /// 用于只需要一条轨道的轨道行：目标轨道行没有轨道则分配一条；已有多条时不舍弃多余的，返回第一条。返回轨道编号。
    /// 轨道数组不匹配时抛 `TrackArrayMismatchException`；轨道行不存在时抛 `std::out_of_range`。
    int getAsSingletonTrack(int index) {
        checkTrackArray();
        auto const& tracks = mTrackArray.getByIndex(index);
        return tracks.empty() ? mTrackArray.assignNewTrack(index) : tracks.front();
    }

    /// 在轨道 `track` 上运行动画 `name`。如果轨道已经有动画在运行，将会打断，并按 `transitionTime`（秒）开始过渡；
    /// 新动画在播放的瞬间就开始运行，不会因为过渡而停止，旧动画则在播放开始的瞬间停止。
    /// `blending` 表示动画是否向下混合；`playType` 是 `PlayType`（Java `ObjectAnimation.PlayType`）的序号 0 ~ 2，
    /// 其他值抛 `std::out_of_range`。未绑定状态机时抛 `std::logic_error`。其余细节见 `AnimationController::runAnimation`。
    void runAnimation(std::string const& name, int track, bool blending, int playType, float transitionTime) {
        auto& stateMachine = checkStateMachine();
        if (playType < 0 || playType > static_cast<int>(PlayType::LOOP)) throw std::out_of_range("play type");
        stateMachine.getAnimationController()
            .runAnimation(name, track, blending, static_cast<PlayType>(playType), transitionTime);
    }
    /// 停止动画；停止后的动画关键帧不会再影响模型。轨道为空时无操作。未绑定状态机时抛 `std::logic_error`。
    void stopAnimation(int track) { checkStateMachine().getAnimationController().stopAnimation(track); }
    /// 将动画进度拖至末尾并挂起，定格在最后一帧。轨道为空时无操作。未绑定状态机时抛 `std::logic_error`。
    void holdAnimation(int track) { checkStateMachine().getAnimationController().holdAnimation(track); }
    /// 暂停动画：动画定格，关键帧仍然影响模型。轨道为空时无操作。未绑定状态机时抛 `std::logic_error`。
    void pauseAnimation(int track) { checkStateMachine().getAnimationController().pauseAnimation(track); }
    /// 恢复动画运行；已经在运行则什么都不发生。未绑定状态机时抛 `std::logic_error`。
    void resumeAnimation(int track) { checkStateMachine().getAnimationController().resumeAnimation(track); }
    /// 设置动画播放的绝对进度。`normalization` 为 true 时 `progress` 取 0 ~ 1（0 开头、1 结尾），否则为时长，单位：秒。
    /// 动画未运行也未暂停时作用于过渡目标动画。未绑定状态机时抛 `std::logic_error`。
    void setAnimationProgress(int track, float progress, bool normalization) {
        checkStateMachine().getAnimationController().setAnimationProgress(track, progress, normalization);
    }
    /// 在当前进度基础上移动一段，比如前进 10 秒、后退 10 秒（可为负值）。`normalization` 为 true 时取 -1 ~ 1
    /// （-1 后退动画全长、1 前进动画全长），否则单位为秒。动画未运行时作用于过渡目标动画。未绑定状态机时抛 `std::logic_error`。
    void adjustAnimationProgress(int track, float progress, bool normalization) {
        checkStateMachine().getAnimationController().adjustAnimationProgress(track, progress, normalization);
    }
    /// 指定轨道是否被挂起。轨道为空时返回 false（没有动画视为停止，而非挂起）。
    /// `isHolding` / `isStopped` / `isPause` 在轨道过渡期间看的是过渡目标动画。未绑定状态机时抛 `std::logic_error`。
    [[nodiscard]] bool isHolding(int track) const {
        auto status = checkStateMachine().getAnimationController().getTrackStatus(track);
        return status.exists && status.holding;
    }
    /// 指定轨道是否停止。轨道为空时返回 true（没有动画视为停止）。
    [[nodiscard]] bool isStopped(int track) const {
        auto status = checkStateMachine().getAnimationController().getTrackStatus(track);
        return !status.exists || status.stopped;
    }
    /// 按 Java 文档本应返回“指定轨道是否暂停”，轨道为空时返回 false。
    /// 但 Java 实现返回的是 `!isPausing()`（动画未暂停时为 true），这里原样保留该行为。
    [[nodiscard]] bool isPause(int track) const {
        auto status = checkStateMachine().getAnimationController().getTrackStatus(track);
        return status.exists && !status.pausing;
    }
    /// 动画文件中是否存在名为 `name` 的动画。未绑定状态机时抛 `std::logic_error`。
    [[nodiscard]] bool hasAnimationPrototype(std::string const& name) const {
        return checkStateMachine().getAnimationController().hasAnimationPrototype(name);
    }
    /// 手动触发一次状态转移，`input` 为状态转移的输入。未绑定状态机时抛 `std::logic_error`。
    void trigger(std::string const& input) { checkStateMachine().trigger(input); }

    /// 渲染时是否需要隐藏准心。动画有时会有剧烈的视角运动，可能需要隐藏准心以减少眩晕感。
    [[nodiscard]] bool shouldHideCrossHair() const noexcept { return mShouldHideCrossHair; }
    /// 设置渲染时是否需要隐藏准心（理由同上）。
    void               setShouldHideCrossHair(bool shouldHideCrossHair) noexcept {
        mShouldHideCrossHair = shouldHideCrossHair;
    }

private:
    template <typename>
    friend class AnimationStateMachine;
    friend class AnimationStateMachineBase;

    void setStateMachine(AnimationStateMachineBase* stateMachine) {
        if (mStateMachine) mStateMachine->getAnimationController().setUpdatingTrackArray(nullptr);
        if (stateMachine) stateMachine->getAnimationController().setUpdatingTrackArray(&mTrackArray);
        mStateMachine = stateMachine;
    }
    void checkTrackArray() const {
        if (mStateMachine && mStateMachine->getAnimationController().getUpdatingTrackArray() != &mTrackArray) {
            throw TrackArrayMismatchException();
        }
    }
    [[nodiscard]] AnimationStateMachineBase& checkStateMachine() const {
        if (!mStateMachine) throw std::logic_error("This context has not been bound to a state machine.");
        return *mStateMachine;
    }

    bool                       mShouldHideCrossHair = false;
    AnimationStateMachineBase* mStateMachine        = nullptr;
    DiscreteTrackArray         mTrackArray;
};

inline AnimationStateMachineBase::~AnimationStateMachineBase() {
    if (mContext) {
        mContext->setStateMachine(nullptr);
        mContext = nullptr;
    }
}

/// 动画状态：状态机里的一个状态，由使用者继承实现。`ContextT` 是状态上下文类型（`AnimationStateContext` 或其子类）。
/// 所有回调都在驱动状态机的线程（通常是客户端渲染线程）上同步调用。
/// 与 Java 不同：Java 是接口，四个方法都必须实现；这里都有默认的空实现（`transition` 默认返回 nullptr）。
/// 对应 Java：com.tacz.guns.api.client.animation.statemachine.AnimationState
template <typename ContextT>
class AnimationState {
public:
    virtual ~AnimationState() = default;

    /// 每一帧渲染模型前都会调用（由 `AnimationStateMachine::update` / `visualUpdate` 触发）。
    /// `context` 为状态上下文，承载状态行为可能需要的各种参数。
    virtual void update(ContextT& context) { (void)context; }
    /// 状态转移进入此状态时调用（包括 `initialize()` 加入初始状态时），见 `AnimationStateMachine::trigger`。
    virtual void entryAction(ContextT& context) { (void)context; }
    /// 状态转移退出此状态时调用（包括 `exit()` 时），见 `AnimationStateMachine::trigger`。
    virtual void exitAction(ContextT& context) { (void)context; }

    /// 每当状态机接受输入时调用。`condition` 为状态机接受的输入。
    /// 返回转移后的状态，或者返回 nullptr 表示无需状态转移。
    [[nodiscard]] virtual std::shared_ptr<AnimationState<ContextT>> transition(
        ContextT&          context,
        std::string const& condition
    ) {
        (void)context;
        (void)condition;
        return nullptr;
    }
};

/// 无限动画状态机的实现（可同时处于多个状态，每个状态各自转移）。`ContextT` 为状态机上下文类型。
/// 用法：构造时绑定一个 `AnimationController` → `setContext` → `setStatesSupplier` → `initialize()`，
/// 之后每帧渲染前调用 `update()`（或非第一人称时 `visualUpdate()`），并用 `trigger` 输入事件。
/// 不加锁，所有方法须在同一线程（通常是客户端渲染线程）调用。
/// 控制器和绑定的 context 必须在状态机使用期间一直存活；任意一方析构时会自动解绑。
/// 对应 Java：com.tacz.guns.api.client.animation.statemachine.AnimationStateMachine
template <typename ContextT>
class AnimationStateMachine : public AnimationStateMachineBase {
public:
    /// 状态的共享指针。
    using StatePtr       = std::shared_ptr<AnimationState<ContextT>>;
    /// 初始状态列表的提供者，每次 `initialize()` 调用一次。
    using StatesSupplier = std::function<std::vector<StatePtr>()>;

    /// `animationController` 为状态机控制的动画控制器，必须比状态机活得久。
    explicit AnimationStateMachine(AnimationController& animationController) noexcept
    : AnimationStateMachineBase(animationController) {}

    /// 每次渲染模型之前调用：先更新当前状态列表中的所有状态（已初始化且有 context 时），
    /// 再调用 `AnimationController::update()`（结果姿态被丢弃，值通过监听器推送）。
    void update() {
        updateStates();
        (void)getAnimationController().update();
    }

    /// 非第一人称渲染时调用：仍会更新状态，但调用的是 `AnimationController::updateSoundOnly()`，
    /// 不把动画数据写入模型（不通知监听器），只播放声音。
    void visualUpdate() {
        updateStates();
        getAnimationController().updateSoundOnly();
    }

    /// 对状态机进行一次输入，可能触发状态转移：依次询问每个当前状态的 `transition`，返回非空时
    /// 调用旧状态的 `exitAction`、替换为新状态并调用其 `entryAction`。没有 context 或未初始化时忽略。
    void trigger(std::string const& condition) override {
        auto* context = getContext();
        if (!context || !mInitialized) return;
        for (auto& state : mCurrentStates) {
            auto next = state->transition(*context, condition);
            if (next) {
                state->exitAction(*context);
                state = std::move(next);
                state->entryAction(*context);
            }
        }
    }

    /// 初始化状态机：重新调用一次状态提供者，把返回的状态（跳过 nullptr）加入当前状态列表并依次调用 `entryAction`。
    /// 调用前需满足：1. 已通过 `setContext` 设置 context；2. 状态机处于未初始化状态（首次创建或调用 `exit()` 之后）。
    /// 不满足时抛 `std::logic_error`（Java 抛 `IllegalStateException`）。没有设置提供者时以空状态列表完成初始化。
    void initialize() {
        auto* context = getContext();
        if (!context) throw std::logic_error("Context must not be null before initialization");
        if (mInitialized) throw std::logic_error("State machine is already initialized");
        mCurrentStates.clear();
        mInitialized = true;
        if (!mStatesSupplier) return;
        for (auto& state : mStatesSupplier()) {
            if (!state) continue;
            mCurrentStates.push_back(state);
            state->entryAction(*context);
        }
    }

    /// 使状态机退出：对所有当前状态调用 `exitAction`，清空状态列表，回到未初始化状态（context 仍保持绑定）。
    /// 没有 context 或未初始化时抛 `std::logic_error`。
    void exit() {
        auto* context = getContext();
        if (!context) throw std::logic_error("Context has not been initialized");
        if (!mInitialized) throw std::logic_error("State machine has not been initialized");
        for (auto& state : mCurrentStates) state->exitAction(*context);
        mCurrentStates.clear();
        mInitialized = false;
    }

    /// 设置状态机的建议退出时间：`nowMillis() + keepTime`，单位：毫秒。
    /// 用于切换至同一个物品时，建议延迟重新初始化状态机，以便让动画播放完毕。
    /// 对应 Java 的 `GunTime.nowMillis() + keepTime`；这里的时钟是永不重置的单调时钟（毫秒），
    /// 因此 Java `getExitingTime` 里的 GunTime 纪元检查总是通过，没有保留。
    void setExitingTime(int64_t keepTime) noexcept { mExitingTime = nowMillis() + keepTime; }
    /// 建议退出时间（毫秒，与 `nowMillis()` 同一时钟）；从未设置时为 -1。
    [[nodiscard]] int64_t getExitingTime() const noexcept { return mExitingTime; }

    /// 是否已初始化（`initialize()` 之后、`exit()` 之前）。
    [[nodiscard]] bool isInitialized() const noexcept { return mInitialized; }
    /// 当前的状态上下文；未设置时为 nullptr。
    [[nodiscard]] ContextT* getContext() const noexcept { return static_cast<ContextT*>(mContext); }
    /// 当前状态列表（TaCZ 扩展，Java 未公开）。未初始化时为空。
    [[nodiscard]] std::vector<StatePtr> const& getCurrentStates() const noexcept { return mCurrentStates; }

    /// 有 context 时以它调用 `consumer`，否则什么都不做。
    void processContextIfExist(std::function<void(ContextT&)> const& consumer) {
        if (auto* context = getContext()) consumer(*context);
    }

    /// 设置状态机的上下文。在状态机进行其他操作之前，务必先调用此方法设置 context；
    /// 绑定时会把 context 的轨道数组交给控制器（`setUpdatingTrackArray`），原来的 context 被解绑。
    /// `initialize()` 之后不能调用，必须先 `exit()`——这是为了确保状态机在一个运行周期内使用的 context 是唯一的。
    /// context 已被别的状态机使用，或本状态机已初始化时，抛 `std::logic_error`。
    void setContext(ContextT& context) {
        auto* stateMachine = context.getStateMachine();
        if (stateMachine && stateMachine != this) throw std::logic_error("Context is already used");
        if (mInitialized) throw std::logic_error("State machine is already initialized, call exit() first");
        if (mContext) mContext->setStateMachine(nullptr);
        context.setStateMachine(this);
        mContext = &context;
    }

    /// 设置初始状态列表的提供者。状态机每次 `initialize()` 时调用它，把返回的状态作为初始状态加入当前状态列表；
    /// 注意这些状态的 `entryAction` 会被调用。
    void setStatesSupplier(StatesSupplier statesSupplier) { mStatesSupplier = std::move(statesSupplier); }

    /// `setExitingTime` 使用的时钟：`steady_clock`，单位：毫秒（只适合求差值，与系统时间无关）。
    [[nodiscard]] static int64_t nowMillis() noexcept {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

private:
    void updateStates() {
        auto* context = getContext();
        if (!context || !mInitialized) return;
        for (auto& state : mCurrentStates) state->update(*context);
    }

    std::vector<StatePtr> mCurrentStates;
    bool                  mInitialized = false;
    StatesSupplier        mStatesSupplier;
    int64_t               mExitingTime = -1;
};

} // namespace tacz::api::client::animation::statemachine
