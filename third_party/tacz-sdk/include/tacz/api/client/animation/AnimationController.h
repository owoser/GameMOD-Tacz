#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"
#include "tacz/api/client/animation/AnimationListener.h"
#include "tacz/api/client/animation/DiscreteTrackArray.h"

namespace tacz::api::client::animation {

/// 多轨骨骼动画控制器：持有一组动画原型（来自动画 JSON），在若干条轨道上播放、混合、过渡，
/// 并把每帧求出的值推送给 `AnimationListener`。用 `Animations::createControllerFromJson` 创建。
/// 以稳定 ABI 封装了 TaCZ 的多轨骨骼动画控制器，同时承担 Java `DiscreteTrackArray` 的轨道行管理。
///
/// 时间：与 Java 一样使用控制器自己的单调时钟（Java 是 `System.nanoTime` 纳秒，这里内部用 `steady_clock`，以秒计）：
/// `runAnimation` 和 `resumeAnimation` 从调用的“此刻”开始计时，`update()` 把参与更新的轨道推进到“此刻”。
/// 对外所有时间参数 / 进度的单位都是秒。
///
/// 线程：控制器本身不加锁（与 Java 的 `synchronized` 不同），同一个实例的所有方法都必须在同一线程调用，
/// 通常是客户端渲染线程（每帧渲染前 `update()`）。本类不访问游戏状态，服务端也能创建和求值，但一般只在客户端有意义。
///
/// 非法参数（不存在的轨道行 / 轨道、非有限数值、超过上限）一律被忽略，不会抛异常；返回 int 的方法此时返回 -1。
/// 与 Java 不同：有容量上限，轨道行最多 64 行，轨道编号最多 4096 条（0 ~ 4095），超出的调用被忽略 / 返回 -1。
///
/// 轨道行方法（`addTrackLine` ... `getAsSingletonTrack`）是 TaCZ 扩展，基于控制器内置的一套轨道数组。
/// `statemachine::AnimationStateContext` 则与 Java 一样自带一个 `DiscreteTrackArray`；不要在同一个控制器上混用这两套。
/// 对应 Java：com.tacz.guns.api.client.animation.AnimationController（及 DiscreteTrackArray）
class AnimationController {
public:
    /// 声音回调：轨道（非过渡状态下）播放进度从 `fromSec` 推进到 `toSec`（秒）时调用，`animation` 为动画名。
    /// 调用方据此找出落在这段区间内的 `sound_effects` 关键帧并自行播放；控制器本身不播放声音。
    /// 在调用 `update()` / `updateSoundOnly()` 的线程上同步调用。
    using SoundCallback = std::function<void(std::string const& animation, double fromSec, double toSec)>;

    /// 析构。绑定到本控制器的状态机 / context 必须先于它销毁或解绑。
    TACZ_API ~AnimationController();
    AnimationController(AnimationController const&)            = delete;
    AnimationController& operator=(AnimationController const&) = delete;
    /// 可移动；被移走的对象上所有方法都变成空操作（返回 -1 / 0 / false / 空）。
    TACZ_API AnimationController(AnimationController&&) noexcept;
    /// 同上，移动赋值。
    TACZ_API AnimationController& operator=(AnimationController&&) noexcept;

    /// 新增一个轨道行，返回新轨道行的下标；已达 64 行上限时返回 -1。
    TACZ_API int               addTrackLine();
    /// 确保至少有 `size` 个轨道行（只增不减）；`size` 为负或大于 64 时忽略。
    TACZ_API void              ensureTrackLineSize(int size);
    /// 当前轨道行数量。
    [[nodiscard]] TACZ_API int getTrackLineSize() const;

    /// 为轨道行 `line` 分配一条新轨道，返回新轨道编号（编号由所有轨道行共用一个计数器递增分配）。
    /// 轨道行不存在或轨道总数已达 4096 时返回 -1。
    TACZ_API int               assignNewTrack(int line);
    /// 优先返回轨道行 `line` 中的空闲轨道（没有动画或已停止；`interruptHolding` 为 true 时挂起的轨道也算空闲），
    /// 没有空闲轨道则分配一条新轨道。轨道行不存在或分配失败时返回 -1。
    TACZ_API int               findIdleTrack(int line, bool interruptHolding);
    /// 保证轨道行 `line` 至少有 `amount` 条轨道，不足时分配新轨道；轨道行不存在或 `amount` 不在 0 ~ 4096 时忽略。
    TACZ_API void              ensureTracksAmount(int line, int amount);
    /// 轨道行 `line` 中第 `index` 条轨道的编号；轨道行或轨道不存在时返回 -1。
    [[nodiscard]] TACZ_API int getTrack(int line, int index) const;
    /// 用于只需要一条轨道的轨道行：没有轨道就分配一条；已有多条时不舍弃多余的，返回第一条。失败时返回 -1。
    TACZ_API int               getAsSingletonTrack(int line);

    /// 对应 Java `AnimationController.setUpdatingTrackArray`：设置后，`update()` 严格按该数组的顺序
    /// （逐行、行内按分配顺序）只推进其中的轨道。传 nullptr 恢复按编号升序推进所有轨道。
    /// 数组必须比绑定关系活得久。通常由 `AnimationStateContext` 绑定状态机时自动调用，不需要手动设置。
    TACZ_API void                                   setUpdatingTrackArray(DiscreteTrackArray const* array);
    /// 当前绑定的轨道数组；未绑定时为 nullptr。
    [[nodiscard]] TACZ_API DiscreteTrackArray const* getUpdatingTrackArray() const;

    /// 在轨道 `track` 上播放动画 `animationName`。新动画从此刻开始以进度 0 运行。
    /// 轨道上已有动画且 `transitionSeconds > 0` 时，旧动画立即停止，并在 `transitionSeconds` 秒内过渡到新动画
    /// （新动画在过渡期间照常推进）；否则直接替换。`blending` 为该轨道的混合标记（监听器收到的 `blend`，
    /// 合成姿态时累加而不是覆盖）。动画开始时会向 `AnimationListenerSupplier` 为它的每个通道要监听器。
    /// 与 Java 一样可以使用任意 >= 0 的轨道编号，控制器按需扩充轨道列表；但与 Java 不同，编号必须小于 4096，否则忽略。
    /// 动画名不存在时什么都不播放（与 Java 一样静默忽略），但混合标记仍会被设置；过渡时长非有限时忽略。
    /// 未绑定轨道数组时，`update()` 也会推进未分配到任何轨道行的轨道。
    TACZ_API void runAnimation(
        std::string const& animationName,
        int                track,
        bool               blending,
        PlayType           playType,
        float              transitionSeconds = 0.0f
    );
    /// 停止轨道上的动画；停止后的动画关键帧不再影响模型。轨道为空时无操作。
    TACZ_API void stopAnimation(int track);
    /// 把动画进度拖到末尾并挂起，定格在最后一帧。轨道为空时无操作。
    TACZ_API void holdAnimation(int track);
    /// 暂停动画：进度定格，关键帧仍然影响模型。轨道为空时无操作。
    TACZ_API void pauseAnimation(int track);
    /// 恢复动画运行，从此刻继续计时；已经在运行则什么都不发生。轨道为空时无操作。
    TACZ_API void resumeAnimation(int track);
    /// 设置动画的绝对进度。`normalized` 为 true 时 `progress` 取 0 ~ 1（0 开头、1 结尾，乘以动画时长），
    /// 否则单位为秒。若轨道上的动画既未运行也未暂停（挂起、停止或正在过渡），则改为作用于过渡目标动画，
    /// 没有过渡目标时无操作（与 Java 相同）。被设置的动画会清除挂起 / 停止状态。`progress` 非有限时忽略。
    TACZ_API void setAnimationProgress(int track, float progress, bool normalized);
    /// 在当前进度基础上前进 / 后退一段（可为负值）。`normalized` 为 true 时取 -1 ~ 1（±动画全长），否则单位为秒。
    /// 若轨道上的动画未在运行，则作用于过渡目标动画。`progress` 非有限时忽略。
    TACZ_API void adjustAnimationProgress(int track, float progress, bool normalized);

    /// 动画文件中是否存在名为 `name` 的动画。对应 Java `containPrototype`。
    [[nodiscard]] TACZ_API bool                       hasAnimationPrototype(std::string const& name) const;
    /// 轨道的状态快照（TaCZ 扩展）；轨道不存在时返回 `exists == false` 的默认值。过渡期间描述的是过渡目标动画。
    [[nodiscard]] TACZ_API TrackStatus getTrackStatus(int track) const;
    /// 轨道是否空闲：没有动画、动画已停止，或（`interruptHolding` 为 true 时）处于挂起状态。
    /// 这就是 Java `AnimationStateContext.findIdleTrack` 对 `AnimationController.getAnimation(track)` 所做的判断
    /// （看的是轨道当前的动画，不是过渡目标）。
    [[nodiscard]] TACZ_API bool isTrackIdle(int track, bool interruptHolding) const;
    /// 对应 Java `AnimationController.update`：未绑定轨道数组时，按编号升序把所有轨道推进到此刻；
    /// 绑定了轨道数组时，只按该数组的顺序推进其中的轨道（逐行、行内按分配顺序）。
    /// 每条轨道把自己的值单独推送给 `AnimationListener`（旋转为欧拉角弧度，轨道过渡期间为四元数 [x, y, z, w]，
    /// 与 Java 相同），并对声音关键帧调用 `SoundCallback`。另外返回所有轨道合成后的姿态（TaCZ 扩展）。
    /// 应在客户端渲染线程每帧调用一次。
    TACZ_API std::vector<BonePoseEntry> update();
    /// 对应 Java `AnimationController.updateSoundOnly`：按轨道编号顺序推进所有轨道（与 Java 一样忽略绑定的轨道数组），
    /// 只触发声音回调，不通知监听器。用于非第一人称渲染时保持动画和声音继续走。
    TACZ_API void updateSoundOnly();
    /// 清空所有轨道行、轨道和混合标记（TaCZ 扩展）。不会解除已绑定的轨道数组，也不会清除动画原型。
    TACZ_API void clear();

private:
    friend class Animations;
    struct Impl;
    std::unique_ptr<Impl> mImpl;
    explicit AnimationController(std::unique_ptr<Impl> impl) noexcept;
};

/// 本地玩家当前第一人称持枪动画状态的快照，由 `Animations::getLocalGunAnimationSnapshot` 返回。TaCZ 扩展，Java 无对应。
/// 只在客户端有内容；服务端构建或没有持枪时各字段为默认值。
struct LocalGunAnimationSnapshot {
    /// 发布计数，客户端每帧更新动画后加 1；可用来判断快照是否刷新过。
    uint64_t                        frame         = 0;
    /// 当前显示的枪 ID；没有持枪时为 `nullopt`。
    std::optional<ResourceLocation> gunId;
    /// 是否正在收枪（切换物品的收起动画阶段）。
    bool                            puttingAway   = false;
    /// 状态机是否要求隐藏准心（对应 `AnimationStateContext::shouldHideCrossHair`）。
    bool                            hideCrosshair = false;
    /// 是否允许动画驱动相机：处于 HUD 界面且玩家存活、不是旁观模式（或正在回放第一人称录像）。
    bool                            cameraAllowed = false;
    /// 瞄准进度，0 ~ 1。
    float                           cameraAim     = 0.0f;
    /// 当前瞄具的放大倍率，没有瞄具时为 1。
    float                           cameraZoom    = 1.0f;
    /// 枪内子弹数（弹匣 + 膛内一发）。
    int                             ammoCount     = 0;
    /// 当前帧的骨骼姿态（与 `AnimationController::update` 返回值格式相同）。
    std::vector<BonePoseEntry>      bonePoses;
};

/// 动画工具：创建独立的动画控制器，以及与本地玩家持枪动画状态机交互的入口。
/// 与 Java 不同：没有 `createControllerFromGltf` / `createControllerFromBedrock`，只能从动画 JSON 文本创建。
/// 对应 Java：com.tacz.guns.api.client.animation.Animations
class Animations {
public:
    /// 从基岩版 / TaCZ 动画 JSON 文本创建一个独立的多轨 `AnimationController`。
    /// `listeners` 相当于 Java 的 `AnimationListenerSupplier`：每次 `runAnimation` 都为该动画的每个通道向它要一个监听器
    /// （返回 nullptr 表示不监听）。`onSound` 见 `AnimationController::SoundCallback`。
    /// JSON 无效或没有 `"animations"` 对象时返回 nullptr。
    /// 解析规则与 Java `createAnimationFromBedrock` 一致：位移除以 16，旋转由角度转为弧度；动画时长取骨骼、
    /// `sound_effects`、`particle_effects` 关键帧的最晚时间（忽略 `animation_length`）。旋转通道只识别小写 `catmullrom`。
    /// 与 Java 不同：不支持 Molang（含 Molang 的关键帧 / 通道被忽略）；位移 / 缩放通道上的
    /// `spherical_linear` / `spherical_squad` 不支持，降级为线性插值并记录警告；动画粒子暂不播放。
    [[nodiscard]] TACZ_API static std::unique_ptr<AnimationController> createControllerFromJson(
        std::string_view                           animationJson,
        std::shared_ptr<AnimationListenerSupplier> listeners = {},
        AnimationController::SoundCallback         onSound   = {}
    );

    /// 向本地玩家的持枪动画状态机发送一个原始输入（如 `"shoot"`、`"reload"`、`"inspect"`），可能触发状态转移。
    /// 仅客户端有效，须在客户端渲染线程调用；没有状态机、正在收枪或 `input` 为空时忽略。
    /// 输入会像内置输入一样被录制进 Playback 回放。服务端构建为空操作。
    TACZ_API static void triggerLocalGunAnimation(std::string const& input);

    /// 本地客户端当前是否持有活动的持枪动画状态机。仅客户端、须在客户端渲染线程调用；服务端构建恒返回 false。
    [[nodiscard]] TACZ_API static bool hasLocalGunStateMachine();

    /// 获取本地客户端当前第一人称持枪动画的快照（加锁复制，任意线程调用都安全）。服务端构建返回默认值。
    [[nodiscard]] TACZ_API static LocalGunAnimationSnapshot getLocalGunAnimationSnapshot();
};

} // namespace tacz::api::client::animation
