#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"
#include "tacz/api/item/FireMode.h"
#include "tacz/api/item/attachment/AttachmentType.h"

namespace tacz::api {

/// 已加载枪包中一把枪的公共索引只读视图（按值拷贝的快照，枪包重载后不会自动更新）。
/// 字段取自枪包的枪械 index 与 data 文件，均为未经配件修正的原始值。
/// 对应 Java：com.tacz.guns.resource.index.CommonGunIndex（只导出了常用字段）
struct CommonGunIndexView {
    /// 枪械 ID，如 `tacz:ak47`。
    ResourceLocation              id;
    /// 枪包 index 中的 `name`（通常是翻译键）。
    std::string                   name;
    /// 枪种：`"rifle"`、`"pistol"`、`"sniper"`、`"shotgun"`、`"smg"`、`"rpg"`、`"mg"`。
    std::string                   type;
    /// 物品类型，默认 `"modern_kinetic"`。
    std::string                   itemType;
    /// 所属枪包名。
    std::string                   packName;
    /// 默认显示（display）ID；枪包未配置时为空 `ResourceLocation`。
    ResourceLocation              displayId;
    /// 使用的弹药 ID；未配置时为空 `ResourceLocation`。
    ResourceLocation              ammoId;
    /// 基础弹匣容量（不计扩容弹匣；实际容量用 `IGun::getMaxAmmoCount`）。
    int                           ammoAmount      = 0;
    /// 基础射速，发/分钟（RPM）。
    int                           rpm             = 0;
    /// 子弹基础伤害（枪包 `bullet.damage` 原值）。
    float                         damage          = 0.f;
    /// 子弹速度（枪包 `bullet.speed` 原值）。
    float                         bulletSpeed     = 0.f;
    /// 开镜时间，秒。
    float                         aimTime         = 0.f;
    /// 拔枪时间，秒。
    float                         drawTime        = 0.f;
    /// 收枪时间，秒。
    float                         putAwayTime     = 0.f;
    /// 冲刺后恢复射击所需时间，秒。
    float                         sprintTime      = 0.f;
    /// 是否允许持此枪趴下。
    bool                          canCrawl        = true;
    /// 枪包是否配置了过热数据。
    bool                          hasHeatData     = false;
    /// 可用开火模式，按枪包顺序；无法识别的模式为 `FireMode::UNKNOWN`。
    std::vector<item::FireMode>   fireModes;
};

/// 已加载枪包中一种弹药的公共索引只读视图（快照）。
/// 对应 Java：com.tacz.guns.resource.index.CommonAmmoIndex（只导出了常用字段）
struct CommonAmmoIndexView {
    /// 弹药 ID，如 `tacz:762x39`。
    ResourceLocation id;
    /// 枪包 index 中的 `name`（通常是翻译键）。
    std::string      name;
    /// 所属枪包名。
    std::string      packName;
    /// 最大堆叠数量。
    int              stackSize = 60;
};

/// 已加载枪包中一个配件的公共索引只读视图（快照）。
/// 对应 Java：com.tacz.guns.resource.index.CommonAttachmentIndex（只导出了常用字段）
struct CommonAttachmentIndexView {
    /// 配件 ID，如 `tacz:sight_sro_dot`。
    ResourceLocation     id;
    /// 枪包 index 中的 `name`（通常是翻译键）。
    std::string          name;
    /// 所属枪包名。
    std::string          packName;
    /// 配件类型；枪包中的类型名无法识别时为 `AttachmentType::NONE`。
    item::AttachmentType type   = item::AttachmentType::NONE;
    /// 是否为隐藏配件（不在创造栏/改装界面列出）。
    bool                 hidden = false;
};

/// 已加载枪包中一个配件变体（皮肤）的公共索引只读视图（快照）。
/// 对应 Java：com.tacz.guns.resource.index.CommonAttachmentVariantIndex（只导出了常用字段）
struct CommonAttachmentVariantIndexView {
    /// 变体 ID。
    ResourceLocation              id;
    /// 枪包 index 中的 `name`（通常是翻译键）。
    std::string                   name;
    /// 所属枪包名。
    std::string                   packName;
    /// 该变体适用的配件 ID 列表。
    std::vector<ResourceLocation> targets;
};

/// 已加载枪包中一个槽位转接座的公共索引只读视图（快照）。
/// 对应 Java：com.tacz.guns.resource.index.CommonSlotAdapterIndex（只导出了常用字段）
struct CommonSlotAdapterIndexView {
    /// 转接座 ID。
    ResourceLocation     id;
    /// 枪包 index 中的 `name`（通常是翻译键）。
    std::string          name;
    /// 所属枪包名。
    std::string          packName;
    /// 转接座提供的槽位类型；无法识别时为 `AttachmentType::NONE`。
    item::AttachmentType type = item::AttachmentType::NONE;
};

/// 已加载枪包中一个方块（如枪械工作台）的公共索引只读视图（快照）。
/// 对应 Java：com.tacz.guns.resource.index.CommonBlockIndex（只导出了常用字段）
struct CommonBlockIndexView {
    /// 方块 ID，如 `tacz:gun_smith_table`。
    ResourceLocation id;
    /// 枪包 index 中的 `name`（通常是翻译键）。
    std::string      name;
    /// 所属枪包名。
    std::string      packName;
    /// 方块数据中配置的配方分页（tab）数量。
    int              tabs = 0;
};

/// 枪械工作台配方的只读视图（快照）。基岩版特有：Java 1.2.0 已改用原版配方管理器，没有对应的公开视图。
struct GunSmithTableRecipeView {
    /// 配方 ID。
    ResourceLocation id;
    /// 产物类型：`"gun"`、`"ammo"`、`"attachment"`，其余均为 `"custom"`。
    std::string      resultType;
    /// 产物 ID。
    ResourceLocation resultId;
    /// 产物数量。
    int              resultCount = 1;
    /// 配方实际所属分组（未显式指定时按枪包规则推导出的分组），`namespace:path` 字符串。
    std::string      group;
};

/// TaCZ 公共查询入口：按 ID 查询已加载枪包的公共索引与工作台配方。
/// 所有查询都读取当前枪包注册表的不可变快照，可在任意线程、服务端和客户端调用；
/// 返回的是按值拷贝的视图，枪包重载（`/tacz reload`、`ResourceManager::reload`）后需重新查询。
/// 枪包尚未加载或 ID 不存在时返回 `nullopt` / 空列表。
/// 与 Java 不同：Java 中仅客户端可用的 `getClient*Index` / `getGunDisplay` 等接口不在这里提供，
/// `registerThirdPersonAnimation` 改为 `client/other/ThirdPersonManager.h` 的 `ThirdPersonManager::registerAnimation`。
/// 对应 Java：com.tacz.guns.api.TimelessAPI
class TimelessAPI final {
public:
    /// 按枪械 ID 查询公共枪械索引；不存在时返回 `nullopt`。
    TACZ_NDAPI static std::optional<CommonGunIndexView>               getCommonGunIndex(ResourceLocation const& gunId);
    /// 按弹药 ID 查询公共弹药索引；不存在时返回 `nullopt`。
    TACZ_NDAPI static std::optional<CommonAmmoIndexView>              getCommonAmmoIndex(ResourceLocation const& ammoId);
    /// 按配件 ID 查询公共配件索引；不存在时返回 `nullopt`。
    TACZ_NDAPI static std::optional<CommonAttachmentIndexView>        getCommonAttachmentIndex(ResourceLocation const& attachmentId);
    /// 按变体 ID 查询公共配件变体索引；不存在时返回 `nullopt`。
    TACZ_NDAPI static std::optional<CommonAttachmentVariantIndexView> getCommonAttachmentVariantIndex(ResourceLocation const& variantId);
    /// 按转接座 ID 查询公共槽位转接座索引；不存在时返回 `nullopt`。
    TACZ_NDAPI static std::optional<CommonSlotAdapterIndexView>       getCommonSlotAdapterIndex(ResourceLocation const& adapterId);
    /// 按方块 ID 查询公共方块索引；不存在时返回 `nullopt`。
    TACZ_NDAPI static std::optional<CommonBlockIndexView>             getCommonBlockIndex(ResourceLocation const& blockId);
    /// 按配方 ID 查询枪械工作台配方；不存在时返回 `nullopt`。
    /// 与 Java 不同：Java 1.2.0 中该方法已弃用并恒返回空（改用原版 `RecipeManager`），
    /// 基岩版没有原版配方管理器可用，因此这里返回枪包中实际加载的配方。
    TACZ_NDAPI static std::optional<GunSmithTableRecipeView>          getRecipe(ResourceLocation const& recipeId);

    /// 返回全部已加载枪械的 (ID, 索引) 列表；枪包未加载时为空。
    TACZ_NDAPI static std::vector<std::pair<ResourceLocation, CommonGunIndexView>>               getAllCommonGunIndex();
    /// 返回全部已加载弹药的 (ID, 索引) 列表；枪包未加载时为空。
    TACZ_NDAPI static std::vector<std::pair<ResourceLocation, CommonAmmoIndexView>>              getAllCommonAmmoIndex();
    /// 返回全部已加载配件的 (ID, 索引) 列表；枪包未加载时为空。
    TACZ_NDAPI static std::vector<std::pair<ResourceLocation, CommonAttachmentIndexView>>        getAllCommonAttachmentIndex();
    /// 返回全部已加载配件变体的 (ID, 索引) 列表；枪包未加载时为空。
    TACZ_NDAPI static std::vector<std::pair<ResourceLocation, CommonAttachmentVariantIndexView>> getAllCommonAttachmentVariantIndex();
    /// 返回全部已加载槽位转接座的 (ID, 索引) 列表；枪包未加载时为空。
    TACZ_NDAPI static std::vector<std::pair<ResourceLocation, CommonSlotAdapterIndexView>>       getAllCommonSlotAdapterIndex();
    /// 返回全部已加载方块的 (ID, 索引) 列表；枪包未加载时为空。
    TACZ_NDAPI static std::vector<std::pair<ResourceLocation, CommonBlockIndexView>>             getAllCommonBlockIndex();
    /// 返回全部已加载的枪械工作台配方。
    /// 与 Java 不同：Java 1.2.0 中该方法已弃用并恒返回空表，这里返回实际配方（原因同 `getRecipe`）。
    TACZ_NDAPI static std::vector<std::pair<ResourceLocation, GunSmithTableRecipeView>>          getAllRecipes();
};

} // namespace tacz::api
