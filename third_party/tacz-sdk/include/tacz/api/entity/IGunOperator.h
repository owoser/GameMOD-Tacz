#pragma once

#include <cstdint>
#include <optional>

#include "tacz/api/Macro.h"
#include "tacz/api/entity/ReloadState.h"
#include "tacz/api/entity/ShootResult.h"
#include "tacz/api/modifier/AttachmentCacheProperty.h"

class Actor;

namespace tacz::api::entity {

/// 枪械操作者：对一个实体执行 TaCZ 枪械操作（拔枪、换弹、拉栓、开火、近战、瞄准、趴下等），
/// 并读取从服务端同步来的射手状态（`getSyn*`）。本身只是对 `Actor*` 的轻量包装，可按值传递、随用随建。
///
/// 端与线程：
/// - `getSyn*` 双端可用：优先读服务端发布的状态（专用服务器，或单人/局域网主机上的服务端玩家对象），
///   没有时（客户端）读服务端同步给本客户端的快照（本地玩家和附近的其他玩家）。都没有时返回各方法注明的默认值。
/// - 写操作（`initialData`、`draw`、`reload`、`shoot` 等）是服务端权威逻辑，请传入服务端的玩家对象并在服务端（游戏）线程调用；
///   客户端想触发本地玩家的动作请用 `client/gameplay/IClientPlayerGunOperator.h`。
/// - 可以在 TaCZ 事件监听器里同步回调（例如在 `GunShootEvent` 里调用 `reload()`），不会死锁。
///
/// 与 Java 不同：Java 通过 Mixin 让所有 `LivingEntity` 都实现该接口，基岩版只有玩家有射手状态。
/// 传入非玩家生物时，写操作直接无效（`shoot` 返回 `UNKNOWN_FAIL`），`getSyn*` 返回默认值；
/// 只有 `needCheckAmmo` / `consumesAmmoOrNot`（恒 true）、`getProcessedSprintStatus`、`nextBulletIsTracer`
/// 和配件缓存读写对任意实体都有意义。Java 的 `getDataHolder()` 不导出。
/// 对应 Java：com.tacz.guns.api.entity.IGunOperator
class IGunOperator {
    Actor* mActor = nullptr;

    explicit constexpr IGunOperator(Actor* actor) noexcept : mActor(actor) {}

public:
    /// 获取实体的枪械操作者。只是包装，不做任何检查；实体须在使用期间保持存活。
    [[nodiscard]] static constexpr IGunOperator fromLivingEntity(Actor& entity) noexcept {
        return IGunOperator(&entity);
    }

    /// 同上，接受指针；传 `nullptr` 得到无效操作者（`valid()` 为 false，所有方法返回默认值/无操作）。
    [[nodiscard]] static constexpr IGunOperator fromLivingEntity(Actor* entity) noexcept {
        return IGunOperator(entity);
    }

    /// 是否包装了非空实体（不检查是否为玩家）。
    [[nodiscard]] constexpr bool   valid() const noexcept { return mActor != nullptr; }
    /// 返回包装的实体，可能为 `nullptr`。
    [[nodiscard]] constexpr Actor* getActor() const noexcept { return mActor; }

    /// 获取从服务端同步的射击冷却剩余时间，毫秒；0 表示可以开火（未持枪时也是 0），
    /// 持有的枪 ID 在枪包中不存在或没有同步数据时为 -1。
    TACZ_NDAPI int64_t     getSynShootCoolDown() const;
    /// 获取从服务端同步的近战冷却剩余时间（主要是刺刀），毫秒；未持枪为 0，没有同步数据为 -1。
    TACZ_NDAPI int64_t     getSynMeleeCoolDown() const;
    /// 获取从服务端同步的切枪（拔枪/收枪）冷却剩余时间，毫秒；未持枪为 0，枪 ID 不存在或没有同步数据为 -1。
    TACZ_NDAPI int64_t     getSynDrawCoolDown() const;
    /// 获取从服务端同步的是否正在拉栓（手动上膛）；没有同步数据时为 false。
    TACZ_NDAPI bool        getSynIsBolting() const;
    /// 获取从服务端同步的换弹状态；没有同步数据时为默认的 `NOT_RELOADING`。
    TACZ_NDAPI ReloadState getSynReloadState() const;
    /// 获取从服务端同步的瞄准进度，0.0（未瞄准）~ 1.0（完全开镜）；没有同步数据时为 0。
    TACZ_NDAPI float       getSynAimingProgress() const;
    /// 获取该实体是否正在瞄准；没有同步数据时为 false。
    /// 注意，这并不等价于 `getSynAimingProgress() > 0`：正在瞄准时瞄准进度增加，否则瞄准进度减少。
    TACZ_NDAPI bool        getSynIsAiming() const;
    /// 获取玩家持枪奔跑的时长，秒；最大不超过枪械数据中的 `sprintTime`，最小不小于 0。没有同步数据时为 0。
    TACZ_NDAPI float       getSynSprintTime() const;

    /// 服务端：初始化枪械操作的各项数据（换弹、开火冷却、近战、瞄准、冲刺、拉栓、蓄力、热量计时、曳光弹计数等动作状态），
    /// 然后按主手物品重新求值配件缓存（`postChangeEvent`）。拔枪计时与客户端时钟偏移会保留。仅对玩家有效。
    TACZ_API void        initialData() const;
    /// 服务端切枪逻辑：按玩家当前主手物品重新初始化并发布 `GunDrawEvent`，即使手持物品没变也会执行。仅对玩家有效。
    /// 与 Java 不同：Java 的 `draw(Supplier<ItemStack>)` 由调用者提供物品，这里没有参数，固定取当前选中物品。
    TACZ_API void        draw() const;
    /// 服务端拉栓逻辑：与 Java `LivingEntityBolt` 相同的条件检查（冷却、拔枪、换弹、是否需要拉栓等），
    /// 通过后调用枪械脚本开始拉栓；被拒绝时静默返回。仅对玩家有效。
    TACZ_API void        bolt() const;
    /// 服务端换弹逻辑：检查拔枪/已在换弹/射击冷却/拉栓/能否换弹后发布 `GunReloadEvent`（可取消），再开始换弹；
    /// 被拒绝时静默返回。背包直接供弹的枪不能换弹；创造模式下弹匣已满也可以换弹（同 Java）。仅对玩家有效。
    TACZ_API void        reload() const;
    /// 服务端主动卸弹，仅在逻辑空闲时结算（未在换弹/拉栓/近战/瞄准/冲刺，且各冷却已结束）。
    /// 与 Java 一样直接执行，不经过客户端请求的防重放序号，也不回发结果包；不满足条件时静默返回。
    /// 与 Java 不同：基岩版额外要求不在蓄力中、没有待发的连发子弹。仅对玩家有效。
    TACZ_API void        unloadAmmo() const;
    /// 服务端取消换弹逻辑：正在换弹时调用枪械脚本的中断逻辑，由脚本决定如何中断
    /// （逐发装填的枪会在当前这发后停止；TaCZ 默认脚本什么也不做，弹匣式换弹会继续）。仅对玩家有效。
    TACZ_API void        cancelReload() const;
    /// 服务端切换开火模式的逻辑：发布 `GunFireSelectEvent`（可取消），未取消时切到下一个开火模式并刷新配件缓存。
    /// 与 Java 一样不受拔枪/换弹状态拦截，由事件决定。仅对玩家有效。
    TACZ_API void        fireSelect() const;
    /// 服务端调整倍镜的逻辑：把主手枪所装瞄具的倍率切到下一档。玩家已死亡或为旁观者时无效。仅对玩家有效。
    TACZ_API void        zoom() const;
    /// 服务端近战的逻辑（刺刀等）：通过拔枪/拉栓/冷却等检查后发布 `GunMeleeEvent`（可取消），然后开始近战动作。
    /// 与 Java 一样直接执行，不经过客户端请求的防重放序号，也不回发结果包；被拒绝时静默返回。仅对玩家有效。
    TACZ_API void        melee() const;
    /// 从实体的位置，向指定方向开枪。`pitch` 为俯仰角（Java 的 `xRot`），`yaw` 为偏航角（`yRot`），单位为度；
    /// 子弹按传入方向发射而不是玩家视角。冷却按该射手时钟下的当前时间计算（同 Java `nowMillis - baseTimestamp`）。
    /// 返回值与 Java `LivingEntityShoot` 一致；`FORGE_EVENT_CANCEL` 表示 `GunShootEvent` 被取消。
    /// 与 Java 不带蓄力参数的重载一致：跳过蓄力许可检查，本次开火的脚本蓄力进度为 0，玩家现有的蓄力状态不受影响。
    /// 与 Java 不同：非玩家实体、`pitch`/`yaw` 不是有限数、玩家已死亡或为旁观者时返回 `UNKNOWN_FAIL`。
    TACZ_API ShootResult shoot(float pitch, float yaw) const;
    /// 同上，但计算冷却时使用指定的 `timestamp`（毫秒）。它是偏移时间戳，即相对于该射手 base timestamp 的时间；
    /// 传负数等同于不指定。时间戳与服务端时钟偏差过大（约 -300 ~ +400 毫秒之外）时返回 `NETWORK_FAIL` 并重新对时。
    TACZ_API ShootResult shoot(float pitch, float yaw, int64_t timestamp) const;
    /// 服务端：该操作者开火时是否检查背包弹药。返回 false 时开火不检查背包备弹（只影响背包备弹，枪内弹药仍会检查）。
    /// 玩家：非创造模式为 true；非玩家实体：恒为 true（同 Java `LivingEntityAmmoCheck`）。无效操作者返回 false。
    TACZ_NDAPI bool      needCheckAmmo() const;
    /// 服务端：开火是否消耗枪械弹药。返回 false 时开火不消耗枪械弹药。
    /// 玩家：非创造模式，或服务端配置允许创造模式消耗弹药时为 true；非玩家实体恒为 true。无效操作者返回 false。
    TACZ_NDAPI bool      consumesAmmoOrNot() const;
    /// 根据情况返回玩家应当处于的冲刺状态，在玩家切换冲刺状态时调用：`sprint` 为 false 时返回 false；
    /// 正在瞄准，或正在换弹且不在收尾阶段时返回 false；否则返回 true。
    /// 这里的逻辑应与客户端严格对应，否则会出现客户端表现和服务端不符（例如客户端看起来在冲刺，服务端实际上没有）。
    /// 只读服务端状态：没有服务端射手状态时（纯客户端、非玩家实体）直接返回 `sprint`。
    TACZ_NDAPI bool      getProcessedSprintStatus(bool sprint) const;
    /// 服务端：应用瞄准的逻辑。枪包设置了 `force_aim_exit_on_reload` / `force_aim_exit_on_bolt` 且正在换弹/拉栓时
    /// `aim(true)` 无效；`aim(false)` 不会立即清零瞄准进度，而是每 tick 渐出。仅对玩家有效。
    TACZ_API void        aim(bool isAim) const;
    /// 服务端应用趴下逻辑（同 Java `LivingEntityCrawl`）：满足趴下条件时立即趴下，之后每 tick 照常复查。仅对玩家有效。
    TACZ_API void        crawl(bool isCrawl) const;
    /// 曳光弹计数器自增 1，并根据传入的曳光弹间隔判断当前子弹是否为曳光弹（计数能被 `间隔 + 1` 整除时为 true）。
    /// 与子弹共用同一个按实体计数的 `shootCount`，每次调用都会计数；`tracerCountInterval` 为负数（如 -1）时始终返回 false。
    /// 服务端计数，对任意实体有效。
    TACZ_API bool        nextBulletIsTracer(int tracerCountInterval) const;

    /// 获取配件属性修改值缓存（Java `IGunOperator.getCacheProperty`）：该实体最近一次
    /// `AttachmentPropertyManager::postChangeEvent` 生成的缓存（拔枪、切换开火模式、`initialData`、配件改装后刷新）。
    /// 第一次刷新之前为 `nullopt`。在客户端对本地玩家调用时读取本地玩家自己的客户端缓存，其余读服务端缓存。
    TACZ_NDAPI std::optional<modifier::AttachmentCacheProperty> getCacheProperty() const;
    /// 更新配件属性修改值缓存（Java `IGunOperator.updateCacheProperty`）：直接替换已存的缓存。
    /// 把配件修改后的属性值缓存在实体上可避免频繁计算；改动会直接影响随后读取缓存的游戏数值。端的选择同 `getCacheProperty`。
    TACZ_API void updateCacheProperty(modifier::AttachmentCacheProperty cacheProperty) const;
};

} // namespace tacz::api::entity
