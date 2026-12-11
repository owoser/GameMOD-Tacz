#pragma once

#include <cstdint>

#include "tacz/api/Macro.h"
#include "tacz/api/entity/ReloadState.h"
#include "tacz/api/entity/ShootResult.h"

class LocalPlayer;
class Player;

namespace tacz::api::client::gameplay {

/// 客户端枪械操纵者：以代码方式驱动本地玩家的枪械操作（开火、换弹、瞄准等），复用按键与选中项检测驱动的
/// 本地流程（本地判定 + 预测 + 发包，最终由服务端裁决）。
/// 它只是一个包装了 `Player*` 的轻量值类型，可随意复制；通过 `fromLocalPlayer` / `fromPlayer` 获取。
/// 和 Java 一样，操作只对本地玩家（`ClientInstance::getLocalPlayer()`）生效：对其他玩家调用时，动作类方法
/// 什么都不做，查询类方法返回默认值（个别扩展查询方法除外，见各方法说明）。未进入世界时同样视为非本地玩家。
/// 在专用服务端构建中所有方法都是安全的空操作 / 返回默认值。
/// 对应 Java：com.tacz.guns.api.client.gameplay.IClientPlayerGunOperator
class IClientPlayerGunOperator {
    Player* mPlayer = nullptr;

    explicit constexpr IClientPlayerGunOperator(Player* player) noexcept : mPlayer(player) {}

public:
    /// 从本地玩家构造操纵者。Java 里 `LocalPlayer` 通过 Mixin 直接实现该接口；基岩版改为包装指针。
    [[nodiscard]] static IClientPlayerGunOperator fromLocalPlayer(LocalPlayer& player) noexcept {
        return IClientPlayerGunOperator(reinterpret_cast<Player*>(&player));
    }

    /// 同上，接受指针；传入 `nullptr` 时得到无效操纵者（`valid()` 为 false）。
    [[nodiscard]] static IClientPlayerGunOperator fromLocalPlayer(LocalPlayer* player) noexcept {
        return IClientPlayerGunOperator(reinterpret_cast<Player*>(player));
    }

    /// 从任意玩家构造（基岩版扩展）。只有当它恰好是本地玩家时动作类方法才生效；
    /// 可用于对远端玩家调用 `getClientAimingProgress` / `getClientReloadState` / `getClientSprintTimeS`。
    [[nodiscard]] static constexpr IClientPlayerGunOperator fromPlayer(Player* player) noexcept {
        return IClientPlayerGunOperator(player);
    }

    /// 是否包装了非空的玩家指针（不检查是否为本地玩家）。
    [[nodiscard]] constexpr bool    valid() const noexcept { return mPlayer != nullptr; }
    /// 被包装的玩家指针，可能为 `nullptr`。
    [[nodiscard]] constexpr Player* getPlayer() const noexcept { return mPlayer; }

    /// 检查玩家能否开火，并执行客户端开火逻辑（与按下开火键相同），返回本次开火的结果。仅本地玩家有效。
    /// 失败原因按以下顺序判定：非本地玩家 / 已死亡 / 旁观模式返回 `UNKNOWN_FAIL`；手持不是枪返回 `NOT_GUN`，
    /// 枪 id 不存在返回 `ID_NOT_EXIST`；然后依次是 `IS_RELOADING`、`IS_BOLTING`、`IS_MELEE`、`IS_DRAWING`、
    /// `IS_SPRINTING`、`NO_AMMO`；手动拉栓枪膛内无弹但弹匣有弹时会自动开始拉栓并返回 `NEED_BOLT`；
    /// 过热锁定返回 `OVERHEATED`。随后开火：成功为 `SUCCESS`，被事件取消为 `FORGE_EVENT_CANCEL`，其余为 `COOL_DOWN`。
    /// `SUCCESS` 只代表本地预测开火成功，真正的命中与扣弹由服务端裁决。
    TACZ_API entity::ShootResult shoot() const;
    /// 执行客户端切枪逻辑：重置本地动作状态（近战、退弹、蓄力显示、后坐、拉栓、待发射击等），加切枪状态锁，
    /// 向服务端发送切枪包，然后发布 `CLIENT` 侧 `GunDrawEvent` 并重建本地玩家的配件属性缓存。仅本地玩家有效。
    /// 事件使用上次记录的主手物品和当前主手物品。同一次切换已由此方法处理时，帧循环检测到选中项变化后会沿用该结果。
    TACZ_API void                draw() const;
    /// 客户端手动拉栓。仅本地玩家有效，立即执行。
    TACZ_API void                bolt() const;
    /// 客户端换弹（与按下换弹键相同的本地判定）。仅本地玩家且手持枪时有效，立即执行。
    TACZ_API void                reload() const;
    /// 客户端主动退弹，仅在逻辑空闲时执行。仅本地玩家且手持枪时有效。
    TACZ_API void                unloadAmmo() const;
    /// 客户端检视。仅本地玩家有效；不会立即执行，而是在下一帧按与检视键相同的规则（状态锁、音效）处理。
    TACZ_API void                inspect() const;
    /// 客户端切换射击模式。仅本地玩家有效；与 `inspect` 一样在下一帧的客户端流程中处理（发布事件、播放音效、发包）。
    TACZ_API void                fireSelect() const;
    /// 客户端瞄准 / 取消瞄准。仅本地玩家有效；效果等同于按住 / 松开瞄准键，并一直保持到玩家下次实际操作瞄准键为止，
    /// 在下一次客户端更新时生效。
    TACZ_API void                aim(bool isAim) const;
    /// 客户端趴下 / 起身（TaCZ 自己的趴下）。仅本地玩家有效；效果等同于操作趴下键，保持到玩家下次实际操作该键为止，
    /// 在下一次客户端更新时生效。
    TACZ_API void                crawl(bool isCrawl) const;
    /// 客户端近战（刺刀 / 枪托）。仅本地玩家且手持枪时有效，立即执行。
    TACZ_API void                melee() const;

    /// 客户端是否处于瞄准状态（本地的瞄准意图，非服务端同步值）。非本地玩家恒为 false，与 Java 一致。
    TACZ_NDAPI bool                isAim() const;
    /// 是否处于 TaCZ 自己的趴下状态；不包括原版因空间不足进入的趴下。非本地玩家恒为 false，与 Java 一致。
    TACZ_NDAPI bool                isCrawl() const;
    /// 客户端瞄准（开镜）进度，范围 0~1，1 表示开镜进度 100%。
    /// 本地玩家：本地实时计算的 tick 值，按 `lerp(partialTicks, 上一 tick, 当前 tick)` 插值。
    /// 基岩版扩展：远端玩家返回服务端同步的瞄准进度（忽略 `partialTicks`，未收到同步数据时为 0）。
    /// 空指针或专用服务端返回 0。
    TACZ_NDAPI float               getClientAimingProgress(float partialTicks = 1.0f) const;
    /// 客户端射击冷却剩余时间（毫秒），按本地记录的上次开枪时间实时计算，0 表示可以开火（尚未开过枪也为 0）。
    /// 非本地玩家或手持不是枪时返回 -1，与 Java 一致。
    TACZ_NDAPI int64_t             getClientShootCoolDown() const;
    /// 基岩版扩展：服务端同步过来的换弹状态（状态类型 + 倒计时）。本地玩家和远端玩家都可用；
    /// 未收到该玩家的同步数据（或空指针、专用服务端）时返回默认构造的 `ReloadState`。
    TACZ_NDAPI entity::ReloadState getClientReloadState() const;
    /// 基岩版扩展：服务端同步过来的冲刺时间（秒）。本地玩家和远端玩家都可用；无同步数据时返回 0。
    TACZ_NDAPI float               getClientSprintTimeS() const;

    /// 对应 Java `LocalPlayerDraw.readyToDraw`：该标志在 Java 1.2.0 中从未被置位，因此恒返回 false，与 Java 一致。
    TACZ_NDAPI bool isReadyToDraw() const;
    /// 清除上述标志；由于标志从未被置位，这是一个空操作，与 Java 1.2.0 一致。
    TACZ_API void   resetDraw() const;
    /// 蓄力枪的一 tick 扳机输入（Java 的 ShootKey 每 tick 调用一次）：把"按住 / 松开"发送给服务端，由服务端推进蓄力。
    /// 与 Java 不同：客户端自己不计算蓄力进度（基岩版由服务端授权蓄力，防作弊）。
    /// 返回服务端授予的蓄力许可是否允许现在开火（AUTO：按住且已蓄满；HOLD：蓄力后松开）。
    /// 非本地玩家、状态锁期间、手持不是枪时返回 false；当前射击模式没有蓄力数据的枪直接返回 `isCharge`。
    /// 按住但被拒绝且正在换弹时会打断换弹，与 Java 一致。按键本身的输入在下一帧仍会照常发送。
    TACZ_API bool   chargeShoot(bool isCharge) const;
    /// 本地玩家当前枪的蓄力进度，读取服务端同步值（不是本地计算）；非本地玩家或同步数据不属于当前枪时返回 0。
    TACZ_NDAPI float getChargeProgress() const;
    /// 本地玩家当前枪是否正在蓄力，读取服务端同步值；非本地玩家或同步数据不属于当前枪时返回 false。
    TACZ_NDAPI bool  isCharging() const;
};

} // namespace tacz::api::client::gameplay
