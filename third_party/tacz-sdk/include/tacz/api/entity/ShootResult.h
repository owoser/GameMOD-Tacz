#pragma once

#include <cstdint>

namespace tacz::api::entity {

/// 开火结果，由 `IGunOperator::shoot`（服务端）和 `IClientPlayerGunOperator::shoot`（客户端）返回。
/// 数值与 Java 枚举的序号一致。
/// 对应 Java：com.tacz.guns.api.entity.ShootResult
enum class ShootResult : int32_t {
    /// 成功。
    SUCCESS            = 0,
    /// 未知原因失败。基岩版服务端还用于：非玩家实体、角度不是有限数、玩家已死亡或为旁观者。
    UNKNOWN_FAIL       = 1,
    /// 射击冷却时间还没到（基岩版也包括上一次连发还有子弹未打完）。
    COOL_DOWN          = 2,
    /// 无弹药（含背包备弹）。
    NO_AMMO            = 3,
    /// 没有执行拔枪逻辑。
    NOT_DRAW           = 4,
    /// 当前物品不是枪。
    NOT_GUN            = 5,
    /// 枪械 ID 在已加载枪包中不存在。
    ID_NOT_EXIST       = 6,
    /// 需要手动拉栓上膛。
    NEED_BOLT          = 7,
    /// 正处于换弹状态。
    IS_RELOADING       = 8,
    /// 正处于拔枪状态。
    IS_DRAWING         = 9,
    /// 正处于拉栓状态。
    IS_BOLTING         = 10,
    /// 正处于近战状态。
    IS_MELEE           = 11,
    /// 正处于奔跑状态（冲刺后尚未恢复）。
    IS_SPRINTING       = 12,
    /// 网络波动等原因失败：开火时间戳与服务端时钟偏差过大，服务端重新对时并丢弃这次开火。
    NETWORK_FAIL       = 13,
    /// 被事件取消（Java 中为 Forge 事件；基岩版为 `GunShootEvent` 被取消），名称保留与 Java 一致。
    FORGE_EVENT_CANCEL = 14,
    /// 枪械过热锁定。
    OVERHEATED         = 15,
};

} // namespace tacz::api::entity
