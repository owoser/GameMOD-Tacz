#pragma once

#include <cstdint>
#include <string_view>

namespace tacz::api::item {

/// 枪械分类（创造物品栏 / 枪械工作台的标签页），对应枪包 index 里的 `type` 字段。纯数据类型，双端可用。
/// 对应 Java：com.tacz.guns.api.item.GunTabType
enum class GunTabType : uint8_t {
    /// 手枪（`pistol`）。
    PISTOL  = 0,
    /// 狙击枪（`sniper`）。
    SNIPER  = 1,
    /// 步枪（`rifle`）。
    RIFLE   = 2,
    /// 霰弹枪（`shotgun`）。
    SHOTGUN = 3,
    /// 冲锋枪（`smg`）。
    SMG     = 4,
    /// 火箭筒（`rpg`）。
    RPG     = 5,
    /// 机枪（`mg`）。
    MG      = 6,
    /// 精确射手步枪（`dmr`）。
    DMR     = 7,
};

/// 返回分类的小写序列化名字（同 Java 的 `@SerializedName`，如 `"pistol"`）；越界值返回 `"rifle"`。
[[nodiscard]] inline constexpr std::string_view gunTabTypeToName(GunTabType type) noexcept {
    switch (type) {
    case GunTabType::PISTOL:
        return "pistol";
    case GunTabType::SNIPER:
        return "sniper";
    case GunTabType::RIFLE:
        return "rifle";
    case GunTabType::SHOTGUN:
        return "shotgun";
    case GunTabType::SMG:
        return "smg";
    case GunTabType::RPG:
        return "rpg";
    case GunTabType::MG:
        return "mg";
    case GunTabType::DMR:
        return "dmr";
    }
    return "rifle";
}

} // namespace tacz::api::item
