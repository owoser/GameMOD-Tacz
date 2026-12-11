#pragma once

#include <any>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tacz/api/modifier/ParameterizedCachePair.h"

namespace tacz::api::modifier {

/// 扩散（不精准度）的姿态类型，作为 `AttachmentCacheProperty::inaccuracy` 的键；枚举值与 Java 的 ordinal 顺序一致：
/// `STAND` 站立、`MOVE` 移动、`SNEAK` 潜行、`LIE` 趴下、`AIM` 瞄准。
/// 对应 Java：com.tacz.guns.api.gun.InaccuracyType
enum class InaccuracyType : uint8_t { STAND = 0, MOVE = 1, SNEAK = 2, LIE = 3, AIM = 4 };

/// 伤害表中的一项：射程不超过 `distance`（格）时使用 `damage`。
/// 对应 Java：com.tacz.guns.resource.pojo.data.gun.ExtraDamage.DistanceDamagePair
struct DistanceDamagePair {
    /// 距离上限（格）。
    float distance = 0.0f;
    /// 该距离段的伤害（已乘服务端配置的伤害倍率，未钳值）。
    float damage   = 0.0f;
};

/// 子弹爆炸数据。
/// 对应 Java：com.tacz.guns.resource.pojo.data.gun.ExplosionData
struct ExplosionData {
    /// 是否爆炸。
    bool  explode      = false;
    /// 爆炸半径（格）。
    float radius       = 0.5f;
    /// 爆炸伤害。
    float damage       = 2.0f;
    /// 爆炸是否产生击退。
    bool  knockback    = false;
    /// 爆炸是否破坏方块。
    bool  destroyBlock = false;
    /// 子弹未命中时自动引爆的延迟（秒）。
    float delay        = 30.0f; // seconds
};

/// 子弹点燃数据。
/// 对应 Java：com.tacz.guns.resource.pojo.data.gun.Ignite
struct Ignite {
    /// 是否点燃命中的实体。
    bool igniteEntity = false;
    /// 是否点燃命中的方块。
    bool igniteBlock  = false;
};

/// 移动速度修正（配件累加后的值）。
/// 对应 Java：com.tacz.guns.resource.pojo.data.gun.MoveSpeed
struct MoveSpeed {
    /// 持枪时的基础移速修正。
    float baseMultiplier   = 0.0f;
    /// 瞄准时额外的移速修正。
    float aimMultiplier    = 0.0f;
    /// 换弹时额外的移速修正。
    float reloadMultiplier = 0.0f;
};

/// 后坐推力（开火时把射手往后推）数据，保存原始字段，未钳值。
/// 对应 Java：com.tacz.guns.resource.pojo.data.gun.GunRecoilPushData
struct GunRecoilPushData {
    /// 站在地面时的推力强度。
    double                groundStrength       = 0.0;
    /// 在空中时的推力强度。
    double                airStrength          = 0.0;
    /// 潜行时的推力强度；`nullopt` 表示沿用 `groundStrength`。
    std::optional<double> sneakStrength;
    /// 趴下时的推力强度；`nullopt` 表示沿用 `groundStrength`。
    std::optional<double> crawlStrength;
    /// 是否按弹丸数量放大推力（霰弹类）。
    bool                  perProjectile        = false;
    /// `perProjectile` 为 true 时每发弹丸的倍率。
    double                projectileMultiplier = 1.0;
};

/// 配件属性缓存：射手当前手持枪械套用所有已装配件修改器后的属性，由 `AttachmentPropertyManager::postChangeEvent` 构建，
/// 双端各存一份（服务端每个射手一份；客户端只有本地玩家一份），通过 `IGunOperator::getCacheProperty()` /
/// `updateCacheProperty()` 读写。射速、扩散、弹速、伤害、爆头、穿甲、击退、穿透、点燃、爆炸、后坐、消音、
/// 瞄准时间、移速与重量等游戏数值都从这里读取，因此修改它会直接影响游戏。
/// 缓存只在 Java 的 `postChangeEvent` 调用点重建（与 Java 一致）：服务端在切枪（`GunDrawEvent` 之后）、切换射击模式、
/// `initialData()`、配件改装后；客户端在本地切枪、切换射击模式、改装界面刷新、枪包重载后。
/// Java 的 `getCache(id)` / `setCache(GunProperty, value)` 对应下面的强类型字段（字段注释里是 `GunProperties` 名）；
/// 通过 `AttachmentPropertyManager::registerModifier` 注册的自定义修改器存放在 `custom` 中，以其 id 为键、类型为其缓存类型 `K`。
/// 存储的是原始缓存值，和 Java 完全一样不做钳值：钳值（穿甲 0..1、爆头 >= 0、击退 >= 0、穿透 >= 1、射速 1..1200）
/// 由读取方负责，自己读取时请同样钳值。
/// 对应 Java：com.tacz.guns.resource.modifier.AttachmentCacheProperty
class AttachmentCacheProperty {
public:
    /// 瞄准（开镜）时间，秒。
    float                                    ads = 0.2f;            // "ads"
    /// 子弹速度（格/秒），已含射击模式调整。
    float                                    ammoSpeed = 0.0f;      // "ammo_speed"
    /// 穿甲比例，读取方钳到 0..1；已乘服务端配置的穿甲倍率。
    float                                    armorIgnore = 0.0f;    // "armor_ignore"
    /// 按距离分段的伤害表（已乘服务端配置的伤害倍率）。
    std::vector<DistanceDamagePair>          damage;                // "damage"
    /// 有效射程（格）。
    float                                    effectiveRange = 0.0f; // "effective_range"
    /// 爆炸数据；配件提供时覆盖枪械自身的数据。
    ExplosionData                            explosion;             // "explosion"
    /// 爆头倍率，读取方钳到 >= 0；已乘服务端配置的爆头倍率。
    float                                    headShot = 0.0f;       // "head_shot"
    /// 点燃数据。
    Ignite                                   ignite;                // "ignite"
    /// 各姿态的扩散值，每个 `InaccuracyType` 都有一项。
    std::map<InaccuracyType, float>          inaccuracy;            // "inaccuracy"
    /// 子弹击退强度，读取方钳到 >= 0。
    float                                    knockback = 0.0f;      // "knockback"
    /// 穿透数量，读取方钳到 >= 1。
    int                                      pierce = 1;            // "pierce"
    /// 后坐推力；`nullopt` 表示枪械和配件都没有该数据（不推）。
    std::optional<GunRecoilPushData>         recoilPush;            // "recoil_push"
    /// 镜头后坐的参数化缓存（左为俯仰 pitch、右为偏航 yaw）。默认值为后坐关键帧首帧的最大幅度，
    /// 读取方对每个关键帧值调用 `eval` 求出修正后的后坐。
    ParameterizedCachePair<float, float>     recoil;                // "recoil" (pitch, yaw)
    /// 射速（发/分钟），读取方钳到 1..1200。
    int                                      rpm = 300;             // "rpm"
    /// 消音：first 为枪声传播距离（格），second 为是否使用消音枪声。
    std::pair<int, bool>                     silence{64, false};    // "silence" (distance, use silence sound)
    /// 配件重量修正。
    float                                    weight = 0.0f;         // "weight_modifier"
    /// 移速修正。
    MoveSpeed                                moveSpeed;             // "movement_speed"
    /// 已注册的自定义修改器的缓存，键为修改器 id，值的类型为该修改器的缓存类型 `K`。
    /// 每次求值时每个已注册修改器都会有一项（即使没有配件提供数据，此时为 `initCache` 的值）。
    std::unordered_map<std::string, std::any> custom;              // registered custom modifiers

    /// 以类型 `T` 读取自定义修改器的缓存；不存在或类型不是 `T` 时返回 `nullptr`。
    template <class T>
    [[nodiscard]] T const* getCustomCache(std::string_view id) const {
        auto it = custom.find(std::string(id));
        return it == custom.end() ? nullptr : std::any_cast<T>(&it->second);
    }
    /// 同上，可修改的版本。
    template <class T>
    [[nodiscard]] T* getCustomCache(std::string_view id) {
        auto it = custom.find(std::string(id));
        return it == custom.end() ? nullptr : std::any_cast<T>(&it->second);
    }
    /// 写入（或替换）自定义修改器的缓存。类型应与该修改器的 `K` 一致，否则其他读取方用 `K` 读不到。
    template <class T>
    void setCustomCache(std::string_view id, T value) {
        custom[std::string(id)] = std::move(value);
    }
};

} // namespace tacz::api::modifier
