#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tacz/api/Macro.h"
#include "tacz/api/modifier/IAttachmentModifier.h"
#include "tacz/api/modifier/Modifier.h"

class Actor;
class ItemStackBase;

namespace tacz::api::modifier {

/// 套用已装配件后的枪械有效属性快照（基岩版扩展，Java 无对应类），由 `AttachmentPropertyManager::computeGunSnapshot` 返回。
/// 数值已按读取方的规则钳值。
struct GunModifierSnapshot {
    /// 射速（发/分钟），已钳到 1..1200。
    int    rpm                = 300;
    /// 伤害表第一段的伤害，>= 0；伤害表为空时为 0。
    float  damage             = 0.0f;
    /// 有效射程（格），>= 0。
    float  effectiveRange     = 0.0f;
    /// 爆头倍率，>= 0。
    float  headshotMultiplier = 0.0f;
    /// 穿甲比例，0..1。
    float  armorIgnore        = 0.0f;
    /// 子弹速度（格/秒），>= 0。
    float  ammoSpeed          = 0.0f;
    /// 瞄准时间（秒），>= 0。
    float  aimTime            = 0.0f;
    /// 配件重量修正，>= 0。
    float  weight             = 0.0f;
    /// 枪声传播距离（格）。
    int    silenceDistance    = 64;
    /// 是否使用消音枪声。
    bool   useSilenceSound    = false;
    /// 套用扩容弹匣后的弹匣容量（不含枪膛里的一发）。
    int    maxAmmoCount       = 0;
    /// 是否有效：物品不是枪、枪 id 未知或枪包未加载时为 false，此时其余字段都是默认值。
    bool   valid              = false;
};

/// 配件属性管理器：管理自定义配件修改器的注册表，并负责构建射手的配件属性缓存（`AttachmentCacheProperty`）。
/// 内置的 `GunProperties` 修改器（射速、伤害、后坐等）由 TaCZ 内部实现，不出现在注册表中；注册表只包含通过
/// `registerModifier` 添加的自定义修改器。所有静态方法双端可用，注册表操作是线程安全的。
/// 对应 Java：com.tacz.guns.resource.modifier.AttachmentPropertyManager
class AttachmentPropertyManager {
public:
    /// 注册自定义配件修改器，以其 `getId()` 为键。同 id 原位替换，注销后重新注册会追加到末尾。
    /// 空指针或空 id 会被忽略。
    /// 注册后修改器会参与之后每一次缓存求值（结果存入 `AttachmentCacheProperty::custom`），
    /// 改装界面可以立即用当前注册表求值。已有的射手缓存会在下一次 `postChangeEvent`（切枪、改装等）重建。
    /// 修改器可能在服务端和客户端的求值中被调用，实现应避免依赖可变的共享状态。
    /// 与 Java 不同：Java 的 `registerModifier()` 无参数，只登记内置修改器（`getModifiers()` 也包含内置的）；
    /// 这里改为供外部添加自定义修改器，内置修改器不在注册表里。
    TACZ_API static void registerModifier(std::shared_ptr<IAttachmentModifierBase> modifier);
    /// 注销指定 id 的自定义修改器，返回是否确实移除了。同样不影响已有缓存（基岩版扩展）。
    TACZ_API static bool unregisterModifier(std::string_view id);

    /// 按 id 查找已注册的自定义修改器，不存在时返回 `nullptr`。
    [[nodiscard]] TACZ_API static std::shared_ptr<IAttachmentModifierBase> getModifier(std::string_view id);
    /// 按注册顺序返回所有已注册自定义修改器的快照。
    [[nodiscard]] TACZ_API static std::vector<std::shared_ptr<IAttachmentModifierBase>> getAllModifiers();

    /// 对一组 TaCZ 配件修改项求值（算术 + Lua `function` 脚本），公式见 `Modifier`。
    /// 列表为空时原样返回 `defaultValue`；结果不是有限数时也返回 `defaultValue`。
    [[nodiscard]] TACZ_API static double eval(std::vector<Modifier> const& modifiers, double defaultValue);
    /// 同上，只有一项修改项。
    [[nodiscard]] TACZ_API static double eval(Modifier const& modifier, double defaultValue);

    /// 计算 `gun` 套用已装配件后的有效属性（基岩版扩展）。与缓存使用同一套 `AttachmentCacheProperty` 求值
    /// （内置 + 已注册修改器，按服务端配置），但不发布 `AttachmentPropertyEvent`、不运行枪械脚本、不读写任何射手的缓存，
    /// 因此事件监听器或 `updateCacheProperty` 对缓存的改动不会反映在这里；随后套上读取方的钳值。
    /// 物品不是已知枪械时返回 `valid == false` 的默认快照。
    [[nodiscard]] TACZ_API static GunModifierSnapshot computeGunSnapshot(ItemStackBase const& gun);

    /// 对应 Java `AttachmentPropertyManager.postChangeEvent`：为 `gun` 新建一份 `AttachmentCacheProperty`
    /// （内置和已注册修改器按已装配件求值），发布 `AttachmentPropertyEvent`（监听器可直接修改缓存），
    /// 再运行枪械脚本的 `modify_cached_property` 钩子（返回值与 Java 一样被丢弃），最后存为该射手的 `IGunOperator` 缓存。
    /// 事件和脚本在调用线程上同步执行，执行时不持有缓存锁。
    /// `gun` 不是已知枪械（或枪包未加载）时什么都不做，射手保留旧缓存。
    /// 客户端上的本地玩家更新客户端缓存，其余实体（包括集成服务端里的 `ServerPlayer`）更新服务端缓存。
    TACZ_API static void postChangeEvent(Actor& shooter, ItemStackBase const& gun);
};

} // namespace tacz::api::modifier
