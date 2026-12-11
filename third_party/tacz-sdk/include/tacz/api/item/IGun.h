#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"
#include "tacz/api/item/FireMode.h"
#include "tacz/api/item/attachment/AttachmentType.h"

class Actor;
class CompoundTag;
class ItemStack;
class ItemStackBase;
class Player;

namespace tacz::api::item {

/// 枪械物品的 NBT 访问接口：这里不负责枪械的开火/换弹等逻辑，只负责读写枪械物品上的各种 NBT。
/// 与 Java 不同：Java 的 `IGun` 是物品类实现的接口（`stack.getItem() instanceof IGun`），基岩版所有枪共用
/// 物品 `tacz:modern_kinetic_gun`，因此这里全部是静态函数，直接对 `ItemStackBase` 操作；判断"是不是枪"
/// 只看 NBT 里有没有可解析的 `GunId`（见 `isGun`）。
/// NBT 键名见 `nbt::GunItemDataAccessor`。纯 NBT 读写在双端都可用；需要枪包数据的函数（最大弹量、配件许可、
/// RPM、瞄准倍率等）在枪包未加载或枪 id 未注册时返回各自的默认值。修改类函数都是原地修改传入的 `gun`，
/// 如果它是背包里物品的副本，需要自己写回背包。
/// 对应 Java：com.tacz.guns.api.item.IGun
class IGun {
public:
    /// 物品是否为 TaCZ 枪械：NBT 里有能解析为资源 id 的 `GunId` 字符串即为真（不检查物品类型，也不检查该 id
    /// 是否已在枪包中注册）。对应 Java 的 `IGun.getIGunOrNull(stack) != null`。
    TACZ_NDAPI static bool isGun(ItemStackBase const& stack);
    /// 实体主手（`getCarriedItem`）是否拿着枪械，判定同 `isGun`。
    TACZ_NDAPI static bool mainHandHoldGun(Actor const& livingEntity);
    /// 同 `mainHandHoldGun`；保留 Java 中已 `@Deprecated` 的旧拼写。
    TACZ_NDAPI static bool mainhandHoldGun(Actor const& livingEntity);
    /// 获取实体主手枪械的开火模式，主手不是枪时返回 `FireMode::UNKNOWN`。
    TACZ_NDAPI static FireMode getMainHandFireMode(Actor const& livingEntity);
    /// 同 `getMainHandFireMode`；保留 Java 中已 `@Deprecated` 的旧拼写。
    TACZ_NDAPI static FireMode getMainhandFireMode(Actor const& livingEntity);

    /// 获取枪械 ID（NBT `GunId`）。
    /// 与 Java 不同：不是枪（没有或无法解析 `GunId`）时返回 `nullopt`，而 Java 返回 `tacz:empty`。
    TACZ_NDAPI static std::optional<ResourceLocation> getGunId(ItemStackBase const& gun);
    /// 设置枪械 ID（写入 `GunId`，不校验 id 是否已注册）。空物品不做任何事。
    TACZ_API static void                              setGunId(ItemStackBase& gun, ResourceLocation const& gunId);

    /// 获取枪械客户端显示（皮肤）ID（NBT `GunDisplayId`），没有或无法解析时返回默认皮肤
    /// `DefaultAssets::defaultGunDisplayId()`（`tacz:default`）。
    /// 注意这只是 NBT 里存的值：实际使用的显示还会在它找不到时回退到枪包 index 里的 display。
    TACZ_NDAPI static ResourceLocation getGunDisplayId(ItemStackBase const& gun);
    /// 设置枪械客户端显示 ID（写入 `GunDisplayId`）。空物品不做任何事。
    TACZ_API static void               setGunDisplayId(ItemStackBase& gun, ResourceLocation const& displayId);

    /// 获取开火模式（NBT `GunFireMode`），不是枪、没有该标签或值无法识别时返回 `FireMode::UNKNOWN`。
    /// `AUTO`、`SEMI`、`BURST` 的 ASCII 大小写均可（同 Java 的 `FireMode.fromName`）。
    TACZ_NDAPI static FireMode getFireMode(ItemStackBase const& gun);
    /// 设置开火模式：把 `fireModeToName(fireMode)` 写入 `GunFireMode`。空物品不做任何事。
    /// 不会检查该枪是否支持这种模式，也不会刷新配件属性缓存。
    TACZ_API static void       setFireMode(ItemStackBase& gun, FireMode fireMode);

    /// 获取枪内（弹匣中）当前弹药数（NBT `GunCurrentAmmoCount`），不含膛内那一发；没有时为 0。
    TACZ_NDAPI static int  getCurrentAmmoCount(ItemStackBase const& gun);
    /// 获取弹匣容量：枪包里的弹匣容量按已装的扩容弹匣等级换算后的值。
    /// 不是枪、枪包未加载或枪 id 未注册时返回 0。Java 的 `IGun` 没有这个方法（对应 `AttachmentDataUtils.getAmmoCountWithAttachment`）。
    TACZ_NDAPI static int  getMaxAmmoCount(ItemStackBase const& gun);
    /// 设置当前弹药数（写入 `GunCurrentAmmoCount`），负数钳为 0；不会按弹匣容量钳上限。空物品不做任何事。
    TACZ_API static void   setCurrentAmmoCount(ItemStackBase& gun, int ammoCount);
    /// 当前弹药数减一（最小到 0）。背包直读的枪不保存弹药数，此时什么都不做（同 Java）。
    TACZ_API static void   reduceCurrentAmmoCount(ItemStackBase& gun);

    /// 枪膛内是否有子弹（NBT `HasBulletInBarrel`），用于闭膛待击的枪械；没有该标签时为 false。
    TACZ_NDAPI static bool hasBulletInBarrel(ItemStackBase const& gun);
    /// 设置枪膛内是否有子弹（写入字节标签 `HasBulletInBarrel`）。空物品不做任何事。
    TACZ_API static void   setBulletInBarrel(ItemStackBase& gun, bool bulletInBarrel);

    /// 枪械换弹时是否使用"虚拟备弹"而不是背包里的实际弹药：NBT 里存在整数标签 `DummyAmmo` 即为真。
    TACZ_NDAPI static bool useDummyAmmo(ItemStackBase const& gun);
    /// 获取当前"虚拟备弹"数量（`DummyAmmo`），读取时负数视为 0，没有时为 0。
    TACZ_NDAPI static int  getDummyAmmoAmount(ItemStackBase const& gun);
    /// 设置"虚拟备弹"数量（写入 `DummyAmmo`），负数钳为 0。写入后 `useDummyAmmo` 即为真。空物品不做任何事。
    TACZ_API static void   setDummyAmmoAmount(ItemStackBase& gun, int amount);
    /// 获取"虚拟备弹"上限（`MaxDummyAmmo`），读取时负数视为 0，没有时为 0（是否设置了上限请用 `hasMaxDummyAmmo` 判断）。
    TACZ_NDAPI static int  getMaxDummyAmmoAmount(ItemStackBase const& gun);
    /// 设置"虚拟备弹"上限（写入 `MaxDummyAmmo`），负数钳为 0。只影响 `addDummyAmmoAmount` 的封顶。空物品不做任何事。
    TACZ_API static void   setMaxDummyAmmoAmount(ItemStackBase& gun, int amount);
    /// 增加"虚拟备弹"数量（`amount` 可为负）：只在枪使用虚拟备弹（`useDummyAmmo`）时生效，设置了
    /// `MaxDummyAmmo` 时封顶到该上限，结果最小为 0；以 64 位计算，不会溢出。同 Java。
    TACZ_API static void   addDummyAmmoAmount(ItemStackBase& gun, int amount);
    /// 是否设置了"虚拟备弹"上限：NBT 里存在整数标签 `MaxDummyAmmo`。
    TACZ_NDAPI static bool hasMaxDummyAmmo(ItemStackBase const& gun);

    /// 枪械等级/经验。和 Java 1.2.0 一样目前没有等级系统：等级曲线全为 0
    /// （`ModernKineticGunItem.getLevel/getExp/getMaxLevel`），只有 `GunLevelExp` 标签是真实存储的。
    /// 本函数：获取经验值对应的等级，恒为 0。
    TACZ_NDAPI static int getLevel(int exp);
    /// 获取达到某等级至少需要的经验值，恒为 0（见上）。
    TACZ_NDAPI static int getExp(int level);
    /// 允许的最大等级，恒为 0（见上）。
    TACZ_NDAPI static int getMaxLevel();
    /// 获取枪械当前等级：按 `GunLevelExp` 换算，目前恒为 0。
    TACZ_NDAPI static int getLevel(ItemStackBase const& gun);
    /// 获取积累的全部经验值（NBT 整数标签 `GunLevelExp`），没有时为 0。
    TACZ_NDAPI static int getExp(ItemStackBase const& gun);
    /// 获取到下个等级还需要的经验值；等级已达最大时返回 0（由于最大等级为 0，目前恒为 0）。
    TACZ_NDAPI static int getExpToNextLevel(ItemStackBase const& gun);
    /// 获取当前等级已经积累的经验值（等级为 0 时即全部经验值，所以目前等于 `getExp(gun)`）。
    TACZ_NDAPI static int getExpCurrentLevel(ItemStackBase const& gun);

    /// 获取瞄准放大倍率（对应 `GunItemDataAccessor.getAimingZoom`）。
    /// 从 `AttachmentSCOPE.tag` 读取瞄具 ID 和 `ZoomNumber`。完整的瞄具物品存档带有适用变体时优先用变体倍率。
    /// 计算倍率下标时将负数视为 0，再按倍率列表长度取模。没有有效的瞄具 ID 时改用内置瞄具的第 0 档。
    /// 两者都没有时返回枪显示的 `iron_zoom`，先查 `GunDisplayId`，找不到则用枪 index 的 display。
    /// 枪包未加载或找不到倍率数据时返回 1。双端可用（读取的是本端的枪包快照）。
    TACZ_NDAPI static float getAimingZoom(ItemStackBase const& gun);

    /// 从允许的槽位读取 `Attachment<TYPE>.tag.AttachmentId`，只需要内层标签和可解析的 ID。
    /// 槽位不允许、ID 缺失、无法解析或为 `tacz:empty` 时返回 `nullopt`。`NONE` 类型总是返回 `nullopt`。
    TACZ_NDAPI static std::optional<ResourceLocation> getAttachmentId(ItemStackBase const& gun, AttachmentType type);
    /// 获取枪的内置配件 ID：枪包 `builtin_attachments` 中该类型的 `display` 配件。
    /// 与 Java 不同：没有内置配件、不是枪或枪未注册时返回 `nullopt`（Java 返回 `tacz:empty`）。
    TACZ_NDAPI static std::optional<ResourceLocation> getBuiltInAttachmentId(ItemStackBase const& gun, AttachmentType type);
    /// 这把枪是否允许安装某种类型的配件（看枪包的 `allow_attachment_types`）。`NONE`、不是枪或枪未注册时为 false。
    TACZ_NDAPI static bool                            allowAttachmentType(ItemStackBase const& gun, AttachmentType type);
    /// 这把枪是否允许安装给定的配件物品：配件需有 ID 且类型可识别，再按枪包的配件标签规则判断，
    /// 已读取原生配件标签（`#tag`）并会经过配件适配器规则转换。
    TACZ_NDAPI static bool                            allowAttachment(ItemStackBase const& gun, ItemStackBase const& attachmentItem);
    /// 获取枪械的"配件锁"（NBT 字节标签 `AttachmentLock`），没有时为 false。锁上后玩家不能在改装界面拆装配件。
    TACZ_NDAPI static bool                            hasAttachmentLock(ItemStackBase const& gun);
    /// 设置枪械的"配件锁"（写入 `AttachmentLock`）。空物品不做任何事。
    TACZ_API static void                              setAttachmentLock(ItemStackBase& gun, bool locked);

    /// 获取已安装的指定类型配件，作为一个新的物品堆返回；没有安装或该类型不被允许时返回空物品。
    /// 与 Java 不同：Java 用 `ItemStack.of` 直接反序列化；这里按存档里的 `Name`（或 `id`）、`Count` 用
    /// `reinit` 重建物品再复制 `tag`，因为基岩版的 `ItemStack::fromTag` 在远端客户端上会触发断言。
    /// `getAttachment` / `getBuiltinAttachment` 会创建 `ItemStack`：请在游戏线程调用。
    TACZ_NDAPI static ItemStack getAttachment(ItemStackBase const& gun, AttachmentType type);
    /// 用枪的内置配件 ID（见 `getBuiltInAttachmentId`）新建一个配件物品堆，没有内置配件时返回空物品。
    TACZ_NDAPI static ItemStack getBuiltinAttachment(ItemStackBase const& gun, AttachmentType type);
    /// 获取 `Attachment<TYPE>.tag`。只检查槽位许可和两层复合标签，物品存档不完整时也可能返回标签。
    /// 槽位不允许或任一复合标签缺失时返回 `nullptr`。
    /// 返回的指针指向枪的 NBT 内部，枪的 NBT 被修改（如重新安装配件）后即失效，不要长期保存。
    TACZ_NDAPI static CompoundTag const* getAttachmentTag(ItemStackBase const& gun, AttachmentType type);
    /// 同上，可写版本：通过它修改会直接改动枪物品上的配件数据（例如 `ZoomNumber`）。
    TACZ_NDAPI static CompoundTag*       getAttachmentTag(ItemStackBase& gun, AttachmentType type);
    /// 安装配件：在 `allowAttachment` 通过时，把整个配件物品堆存档写入枪的 `Attachment<TYPE>`（覆盖原有的）。
    /// 和 Java 一样，它既不会从背包里扣除配件、不会返还被替换的旧配件，也不会刷新配件属性缓存。
    TACZ_API static void installAttachment(ItemStackBase& gun, ItemStackBase const& attachment);
    /// 卸下配件：在该类型被允许时，把 `Attachment<TYPE>` 换成空物品存档 `{id:"minecraft:air", Count:0b}`
    /// （同 Java 的 `ItemStack.EMPTY.save`）。同样不返还配件、不刷新缓存。
    TACZ_API static void unloadAttachment(ItemStackBase& gun, AttachmentType type);

    /// 枪械是否为背包直读（枪包换弹类型为 `inventory`，开火直接消耗背包弹药）。不是枪或枪未注册时为 false。
    TACZ_NDAPI static bool  useInventoryAmmo(ItemStackBase const& gun);
    /// 获取枪械是否有可用备弹，只对背包直读的枪有意义（对应 `AbstractGunItem.hasInventoryAmmo`）：
    /// 不是背包直读时返回 false；`needCheckAmmo` 为 false 时直接返回 true；否则使用虚拟备弹时看 `DummyAmmo` > 0，
    /// 不使用时看射手背包里是否有匹配的弹药或弹药盒。
    /// 与 Java 不同：只检查玩家背包，非玩家射手（Java 里可通过物品处理能力检查）返回 false。
    TACZ_NDAPI static bool  hasInventoryAmmo(Actor const& shooter, ItemStackBase const& gun, bool needCheckAmmo);
    /// 把弹匣里的子弹全部退出（对应 `AbstractGunItem.dropAllAmmo`，Java 在更换扩容弹匣时调用），不退膛内那一发：
    /// 背包直读的枪不处理；使用虚拟备弹时清空弹匣并加回 `DummyAmmo`（燃料类型只清空不返还）；
    /// 创造模式玩家改为把弹匣填满到 `getMaxAmmoCount`；燃料类型只清空；否则（生存）先回填背包里同种弹药的
    /// 非创造弹药盒，剩下的按堆叠上限给予弹药物品（背包满了掉在地上），弹匣减去实际返还的数量。
    /// 与 Java 不同：每一发都会返还（Java 的循环在超过 (count / (stack + 1) + 1) 堆后会丢弹），且会先回填弹药盒。
    /// 只在服务端有效（客户端调用直接返回）；`gun` 是原地修改的，需要自己写回背包。
    TACZ_API static void    dropAllAmmo(Player& player, ItemStackBase& gun);
    /// 获取射速 RPM（对应 `AbstractGunItem.getRPM`）：枪包里当前开火模式的射速，不计配件；有热量数据时乘以
    /// 热量射速系数，且和 Java 的 `rpm *= (int) lerpRPM` 一样先把系数截断为整数再相乘。
    /// 不是枪、枪包未加载或枪未注册时返回 300。
    TACZ_NDAPI static int   getRPM(ItemStackBase const& gun);
    /// 获取该枪是否允许趴下射击（枪包 `can_crawl`）。不是枪或枪未注册时为 false。
    TACZ_NDAPI static bool  isCanCrawl(ItemStackBase const& gun);

    /// 枪本体是否设置了自定义激光颜色（存在整数标签 `LaserColor`）。
    TACZ_NDAPI static bool hasCustomLaserColor(ItemStackBase const& gun);
    /// 获取枪本体的激光颜色（`LaserColor`，RGB 整数），没有自定义颜色时返回默认红色 0xFF0000。
    /// 注意这是枪本体上的颜色；激光配件自己的颜色见 `IAttachment::getLaserColor`。
    TACZ_NDAPI static int  getLaserColor(ItemStackBase const& gun);
    /// 设置枪本体的激光颜色（原样写入 `LaserColor`，不做钳值或掩码）。空物品不做任何事。
    TACZ_API static void   setLaserColor(ItemStackBase& gun, int color);

    /// 过热射速系数：`lerp(heat / heat_max, min_rpm_mod, max_rpm_mod)`，数据来自枪包的热量数据，
    /// 枪没有热量数据（或不是枪、未注册）时为 1。不检查 NBT 里是否有 `HeatAmount`。
    TACZ_NDAPI static float lerpRPM(ItemStackBase const& gun);
    /// 过热扩散系数：`lerp(heat / heat_max, min_inaccuracy, max_inaccuracy)`，没有热量数据时为 1。
    TACZ_NDAPI static float lerpInaccuracy(ItemStackBase const& gun);

    /// 是否带有热量数据：NBT 里是否有浮点标签 `HeatAmount`（同 Java）。
    TACZ_NDAPI static bool  hasHeatData(ItemStackBase const& gun);
    /// 获取当前热量值（`HeatAmount`），没有时为 0；读取时非有限值或负数视为 0。
    TACZ_NDAPI static float getHeatAmount(ItemStackBase const& gun);
    /// 设置当前热量值（写入 `HeatAmount`），负数钳为 0；不按热量上限钳值。空物品不做任何事。
    TACZ_API static void    setHeatAmount(ItemStackBase& gun, float amount);
    /// 是否处于过热锁定（NBT 字节标签 `OverHeated`），锁定期间不能开火；没有时为 false。
    TACZ_NDAPI static bool  isOverheatLocked(ItemStackBase const& gun);
    /// 设置过热锁定（写入 `OverHeated`）。空物品不做任何事。
    TACZ_API static void    setOverheatLocked(ItemStackBase& gun, bool locked);

    /// 动态修改枪械属性的值类型：`bool` / `int` / `int64_t` / `float` / `double`，
    /// 对应 Java 的 `Boolean` / `Integer` / `Long` / `Float` / `Double`。
    using PropertyValue = std::variant<bool, int, int64_t, float, double>;
    /// 动态修改枪械属性（对应 `IGun.modifyProperty` / `ModernKineticGunItem.modifyProperty`）：
    /// 先做默认修改（装了带 `#tacz:intrinsic/slug` 标签的扩容弹匣时，`"bullet_amount"` 变为 1），
    /// 再以 `(api, id, value)` 调用枪械脚本的 `luaMethodName` 函数（默认 `"modify_property"`），
    /// 返回值按 LuaJ 的规则转换回原来的类型（`nil` 得到 0 / false）。
    /// 脚本只对服务端的玩家射手运行；其他情况（客户端、非玩家、枪没有脚本）只应用默认修改。
    /// 脚本出错时保留默认修改后的值。不是枪或枪未注册时原样返回 `original`。
    /// `id` 为属性 id（见 Java 的 `GunProperties`）；对伤害、精准度这类复杂属性，传入和返回的只是简单数值。
    TACZ_NDAPI static PropertyValue modifyPropertyValue(ItemStackBase const& gunItem, Actor& shooter,
        std::string_view luaMethodName, std::string_view id, PropertyValue original);

    /// `modifyPropertyValue` 的模板封装，使用默认脚本函数 `"modify_property"`。
    /// `T` 只能是 `bool`、`int`、`int64_t`、`float` 或 `double`，返回值类型与 `original` 相同。
    template <class T>
        requires(std::same_as<T, bool> || std::same_as<T, int> || std::same_as<T, int64_t> || std::same_as<T, float>
                 || std::same_as<T, double>)
    [[nodiscard]] static T modifyProperty(ItemStackBase const& gunItem, Actor& shooter, std::string_view id, T original) {
        return std::get<T>(modifyPropertyValue(gunItem, shooter, "modify_property", id, original));
    }
    /// 同上，但可指定要调用的脚本函数名 `luaMethodName`。
    template <class T>
        requires(std::same_as<T, bool> || std::same_as<T, int> || std::same_as<T, int64_t> || std::same_as<T, float>
                 || std::same_as<T, double>)
    [[nodiscard]] static T modifyProperty(ItemStackBase const& gunItem, Actor& shooter, std::string_view luaMethodName,
        std::string_view id, T original) {
        return std::get<T>(modifyPropertyValue(gunItem, shooter, luaMethodName, id, original));
    }
};

} // namespace tacz::api::item
