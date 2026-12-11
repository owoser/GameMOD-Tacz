#pragma once

#include <algorithm>
#include <optional>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"

class ItemStack;

namespace tacz::api::item::builder {

/// 子弹盒物品构建器：生成 `tacz:ammo_box` 物品堆，NBT 键与 `IAmmoBox` / `nbt::AmmoBoxItemDataAccessor` 一致。
/// 构建会创建 `ItemStack`：请在游戏线程调用。
/// Java 1.2.0 的 api 包里没有这个类，是基岩版为方便使用额外提供的。
class AmmoBoxItemBuilder {
    int                             mCount           = 1;
    int                             mAmmoCount       = 0;
    int                             mAmmoLevel       = 0;
    bool                            mCreative        = false;
    bool                            mAllTypeCreative = false;
    std::optional<ResourceLocation> mAmmoId;

    AmmoBoxItemBuilder() = default;

public:
    /// 创建一个新的构建器：数量 1、空盒（无子弹 ID、数量 0）、等级 0、非无限。
    [[nodiscard]] static AmmoBoxItemBuilder create() { return AmmoBoxItemBuilder{}; }

    /// 设置物品数量，小于 1 时取 1。
    AmmoBoxItemBuilder& setCount(int count) {
        mCount = (std::max)(count, 1);
        return *this;
    }

    /// 设置盒内子弹 ID（写入 `AmmoId`）；不设置或为空时不写该标签（空盒）。
    AmmoBoxItemBuilder& setAmmoId(ResourceLocation id) {
        mAmmoId = std::move(id);
        return *this;
    }

    /// 设置盒内子弹数量（写入 `AmmoCount`），负数取 0；为 0 时不写该标签。不检查盒子容量。
    /// 无限子弹盒会忽略此值，写入 `INT_MAX`。
    AmmoBoxItemBuilder& setAmmoCount(int count) {
        mAmmoCount = (std::max)(count, 0);
        return *this;
    }

    /// 设置子弹盒等级，始终写入 `Level`。负数取 0，不钳上限。`IAmmoBox::getAmmoLevel` 原样读取存档值。
    /// 游戏按 0..2（铁 / 金 / 钻石）三档计算容量和外观。
    AmmoBoxItemBuilder& setAmmoLevel(int level) {
        mAmmoLevel = (std::max)(level, 0);
        return *this;
    }

    /// 设为无限子弹盒（写入 `Creative:1b`）。与 `setAllTypeCreative` 同时设置时以全种类无限为准。
    AmmoBoxItemBuilder& setCreative(bool creative) {
        mCreative = creative;
        return *this;
    }

    /// 设为全种类无限子弹盒（写入 `AllTypeCreative:1b`，此时不写 `Creative`）。
    AmmoBoxItemBuilder& setAllTypeCreative(bool allTypeCreative) {
        mAllTypeCreative = allTypeCreative;
        return *this;
    }

    /// 构建子弹盒物品堆，所有标签一次写好（因此普通盒子也能保留子弹 ID 和数量）。
    /// 物品类型 `tacz:ammo_box` 不存在（行为包未加载）时返回空物品。
    TACZ_NDAPI ItemStack build() const;
};

} // namespace tacz::api::item::builder
