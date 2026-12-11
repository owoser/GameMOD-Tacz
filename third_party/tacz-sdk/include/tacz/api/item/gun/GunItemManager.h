#pragma once

#include <string>
#include <string_view>

namespace tacz::api::item::gun {

/// 有意保留的空壳，仅用于说明与 Java 的对应关系。
///
/// Java TaCZ（Forge）里，`GunItemManager` 把枪包里的枪械 `item_type` 字符串（如 `"modern_kinetic"`）映射到
/// Forge 的 `RegistryObject<AbstractGunItem>`，附属模组可以注册自己的枪械物品变种。
/// 基岩版没有这套注册：所有 TaCZ 枪械都使用同一个物品标识符 `tacz:modern_kinetic_gun`，无法注册新的物品类型。
/// 对应 Java：com.tacz.guns.api.item.gun.GunItemManager
class GunItemManager {
public:
    /// 枪包默认的枪械物品类型名（Java `ModernKineticGunItem` 的注册名）。
    static constexpr std::string_view DEFAULT_GUN_ITEM_TYPE = "modern_kinetic";
    /// 基岩版所有枪械共用的物品标识符。
    static constexpr std::string_view BEDROCK_GUN_ITEM_ID   = "tacz:modern_kinetic_gun";

    /// 该 `item_type` 是否可用：只有空串（未填写）和 `"modern_kinetic"` 为真。
    [[nodiscard]] static bool isRegisteredGunItemType(std::string_view itemType) noexcept {
        return itemType.empty() || itemType == DEFAULT_GUN_ITEM_TYPE;
    }

    /// 返回 `item_type` 对应的基岩版物品标识符：不论参数是什么，总是 `tacz:modern_kinetic_gun`。
    [[nodiscard]] static std::string getBedrockItemId(std::string_view /*itemType*/) {
        return std::string(BEDROCK_GUN_ITEM_ID);
    }
};

} // namespace tacz::api::item::gun
