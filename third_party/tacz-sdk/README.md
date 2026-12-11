# TaCZ-Bedrock C++ API SDK

TaCZ-Bedrock 对外导出的 C++ API（命名空间 `tacz::api`），接口命名与语义对齐 Java 版 TaCZ 1.2.0 (`com.tacz.guns.api`)，事件直接接入 LeviLamina 的 `ll::event::EventBus`。

---

## 1. SDK 目录结构

```text
TACZ-Bedrock-sdk-windows-x64/
├── README.md                  # 本文档
├── include/
│   └── tacz/api/              # 全部公开头文件（完全自包含）
└── lib/
    ├── server/tacz.lib        # 服务端 Mod 链接用导入库
    └── client/tacz.lib        # 客户端 Mod 链接用导入库
```

- **版本兼容**：与 LeviLamina 生态一致，同一 MC 大版本内 LL 小版本升级通常向后兼容；跨 MC 大版本时需要随 LL 重新编译。
- **客户端 / 服务端**：按你的 Mod 目标选择 `lib/client/tacz.lib` 或 `lib/server/tacz.lib`。

---

## 2. 接入方式

### 方式 A：硬依赖附属 Mod（必须安装 TaCZ）

1. 在你的 `manifest.json` 中声明强制依赖：

```json
{
  "dependencies": [
    {
      "name": "tacz",
      "version": ">=1.2.0-beta.2"
    }
  ]
}
```

2. 在 `xmake.lua` 中配置头文件目录和导入库（假设 SDK 解压到 `third_party/tacz-sdk`）：

```lua
add_includedirs("third_party/tacz-sdk/include")
if is_config("target_type", "client") then
    add_linkdirs("third_party/tacz-sdk/lib/client")
else
    add_linkdirs("third_party/tacz-sdk/lib/server")
end
add_links("tacz")
```

### 方式 B：软联动 Mod（如 YSM，未安装 TaCZ 也能正常运行）

软联动与硬依赖使用**完全相同的头文件和 `tacz.lib`**，只需三步：

1. 在你的 `manifest.json` 中将 `tacz` 写为可选依赖（确保安装了 TaCZ 时 LeviLamina 会先加载 `tacz.dll`）：

```json
{
  "optionalDependencies": [
    {
      "name": "tacz"
    }
  ]
}
```

2. 在 `xmake.lua` 中加上 Windows 延迟加载标志 `/DELAYLOAD:tacz.dll`：

```lua
add_includedirs("third_party/tacz-sdk/include")
add_linkdirs("third_party/tacz-sdk/lib/client") -- 或 server
add_links("tacz")
add_shflags("/DELAYLOAD:tacz.dll")
```

3. 运行时先检查 `tacz` 是否已加载，确认存在后再调用任何 `tacz::api::*` 接口：

```cpp
#include "ll/api/mod/ModManagerRegistry.h"
#include "tacz/api/TimelessAPI.h"
#include "tacz/api/entity/IGunOperator.h"
#include "tacz/api/item/IGun.h"

void updateThirdPersonGunPose(Actor& actor) {
    if (!ll::mod::ModManagerRegistry::getInstance().hasMod("tacz")) {
        return; // 未安装 TaCZ，直接跳过，不会触发加载 tacz.dll
    }

    auto const& held = actor.getCarriedItem();
    auto gunId = tacz::api::item::IGun::getGunId(held);
    if (!gunId) return;

    auto index = tacz::api::TimelessAPI::getCommonGunIndex(*gunId);
    if (!index) return;

    // 枪种："rifle" / "pistol" / "sniper" / "shotgun" / "smg" / "rpg" / "mg"
    std::string const& gunType = index->type;

    auto op = tacz::api::entity::IGunOperator::fromLivingEntity(actor);
    float aimProgress   = op.getSynAimingProgress();                // 0.0 ~ 1.0
    bool  isAiming      = op.getSynIsAiming();
    bool  isReloading   = op.getSynReloadState().isReloading();
    auto  shootCooldown = op.getSynShootCoolDown();                 // ms
    bool  isBolting     = op.getSynIsBolting();
    float sprintTime    = op.getSynSprintTime();
}
```

> 注意：不要把任何 `tacz::api::*` 的调用放在“未检查 `hasMod("tacz")` 就能执行到的路径”里，否则延迟加载器会在缺失 `tacz.dll` 时抛异常。

---

## 3. 常用接口示例

### 3.1 查询枪包索引与配方（`TimelessAPI`）

```cpp
#include "tacz/api/TimelessAPI.h"

if (auto id = tacz::api::ResourceLocation::parse("tacz:ak47")) {
    if (auto gun = tacz::api::TimelessAPI::getCommonGunIndex(*id)) {
        // gun->name, gun->type, gun->rpm, gun->damage, gun->ammoId, gun->ammoAmount ...
    }
}

// 遍历全部已加载枪械
for (auto const& [id, gun] : tacz::api::TimelessAPI::getAllCommonGunIndex()) {
    // ...
}
```

支持的查询：
- `getCommonGunIndex` / `getAllCommonGunIndex`
- `getCommonAmmoIndex` / `getAllCommonAmmoIndex`
- `getCommonAttachmentIndex` / `getAllCommonAttachmentIndex`
- `getCommonAttachmentVariantIndex` / `getAllCommonAttachmentVariantIndex`
- `getCommonSlotAdapterIndex` / `getAllCommonSlotAdapterIndex`
- `getCommonBlockIndex` / `getAllCommonBlockIndex`
- `getRecipe` / `getAllRecipes`

### 3.2 读写物品 NBT（`IGun` / `IAmmo` / `IAttachment` / `IAmmoBox` / `IBlock`）

```cpp
#include "tacz/api/item/IGun.h"
#include "tacz/api/item/IAmmo.h"
#include "tacz/api/item/IAttachment.h"
#include "tacz/api/item/IAmmoBox.h"

using namespace tacz::api::item;

if (IGun::isGun(stack)) {
    int  ammo     = IGun::getCurrentAmmoCount(stack);
    auto fireMode = IGun::getFireMode(stack);
    auto scopeId  = IGun::getAttachmentId(stack, AttachmentType::SCOPE);
    IGun::setCurrentAmmoCount(stack, ammo + 10);
}
```

对应的 NBT 键名常量也同步导出在 `include/tacz/api/item/nbt/*ItemDataAccessor.h`。

### 3.3 监听与取消事件（`ll::event::EventBus`）

所有事件直接发布到 LeviLamina 的全局事件总线。TaCZ 在自己的 `load()` 里把全部事件 id 注册到总线（LeviLamina 只接受已注册 id 的监听器，未注册时 `emplaceListener` 返回空指针），所以你的模组要在清单里依赖 TaCZ，并在 `load()` 或之后添加监听器：

```cpp
#include "ll/api/event/EventBus.h"
#include "tacz/api/event/common/GunShootEvent.h"
#include "tacz/api/event/common/EntityHurtByGunEvent.h"

auto& bus = ll::event::EventBus::getInstance();

// 1. 拦截开火
bus.emplaceListener<tacz::api::event::common::GunShootEvent>(
    [](tacz::api::event::common::GunShootEvent& e) {
        if (shouldBlock(e.getShooter())) {
            e.setCanceled(true); // 等价于 e.setCancelled(true) / e.cancel()
        }
    }
);

// 2. 修改子弹伤害或取消受击
bus.emplaceListener<tacz::api::event::common::EntityHurtByGunEvent::Pre>(
    [](tacz::api::event::common::EntityHurtByGunEvent::Pre& e) {
        if (e.isHeadShot()) {
            e.setHeadshotMultiplier(e.getHeadshotMultiplier() * 1.5f);
        }
        e.setBaseAmount(e.getBaseAmount() * 0.8f);
    }
);
```

当前已导出的事件列表：
- `event/common/GunShootEvent.h`（可取消，拉动扳机时触发）
- `event/common/GunFireEvent.h`（可取消，每发子弹发射前触发）
- `event/common/GunFirePostEvent.h`（每发子弹发射后触发）
- `event/common/AttachmentPropertyEvent.h`（不可取消，配件属性缓存求值后、枪械脚本修改前触发，可直接改 `getCacheProperty()`）
- `event/common/GunReloadEvent.h`（可取消，开始换弹时触发）
- `event/common/GunFinishReloadEvent.h`（换弹 tick 正常结束时触发，包括脚本处理中断后的收尾。换弹 tick 报错时结束换弹、保留已写入的弹药，不发布或转发此事件）
- `event/common/GunFireSelectEvent.h`（可取消，切换开火模式前触发）
- `event/common/GunDrawEvent.h`（切枪时触发，含前后物品）
- `event/common/GunMeleeEvent.h`（可取消，枪械近战时触发）
- `event/common/EntityHurtByGunEvent.h`（`::Pre` 可取消并修改伤害/爆头/倍率/目标/攻击者；`::Post` 结算后触发；Java 的 DamageSource 相关接口需等 modAPI，目前留空）
  - 与 Java 一致：`getAmount()` 恒为 `baseAmount * headshotMultiplier`；`Pre` 的倍率初值为 `max(爆头倍率, 0)`，`setHeadshotMultiplier` 不钳值；`GunDamageSourcePart` 序号为 `NON_ARMOR_PIERCING=0`、`ARMOR_PIERCING=1`。
  - 只对生物做结算：死亡发 `EntityKillByGunEvent`，否则发 `Post`，二者互斥；数值为乘过爆头倍率后的伤害；爆炸弹在伤害之后、结算之前爆炸。
  - 训练靶车只发 `Post`（非爆头、倍率 1）；注册了 `ITargetEntity` 的实体只回调，不造成伤害、不发事件。
- `event/common/EntityKillByGunEvent.h`（子弹击杀实体时触发）
- `event/server/AmmoHitBlockEvent.h`（可取消，子弹命中方块时触发）

事件的 `getLogicalSide()` 与 Java 相同：
- `SERVER`：服务端逻辑发布。
- `CLIENT`（客户端 Mod 才会收到）有两个来源：
  - 本地玩家的预测：按键或 `IClientPlayerGunOperator` 触发 Shoot / Fire / FirePost / Reload / FireSelect / Melee。取消 `GunShootEvent` 时 `shoot()` 返回 `FORGE_EVENT_CANCEL`。取消 `GunFireEvent` 只跳过该发的本地后坐、动画、音效、枪口效果和 `GunFirePostEvent`，后续各发照常判定。
  - 本地 `GunDrawEvent` 由选中项变化、主副手互换或 `IClientPlayerGunOperator::draw()` 触发，在发送切枪包之后、刷新配件属性缓存之前发布，携带上次记录的主手物品和当前主手物品。同一次切换只发布一次。
  - 服务端转发：服务端事件未被取消时，把 Shoot / Fire / FirePost / Reload / FinishReload / FireSelect / Draw / Melee 转发给附近的其他玩家（FinishReload 也发给自己），把 `EntityHurtByGunEvent::Post` / `EntityKillByGunEvent` 发给同维度所有玩家，客户端以 `CLIENT` 重新发布。转发来的事件取消无效，`Post`/`Kill` 的 DamageSource 为空，与 Java 一致。

---

## 5. 第 2 期新增：操作器、物品构造器、击退/目标与外部枪包注册

### 5.1 服务端操作器 `IGunOperator` 写操作与 `ShootResult`

```cpp
#include "tacz/api/entity/IGunOperator.h"

auto op = tacz::api::entity::IGunOperator::fromLivingEntity(player);
op.draw();
op.aim(true);
auto res = op.shoot(player.getRotation().x, player.getRotation().y);
if (res == tacz::api::entity::ShootResult::NO_AMMO) {
    op.reload();
}
```

- `shoot(pitch, yaw[, timestamp])`：子弹按传入的 pitch/yaw（度）发射，替代玩家视角；省略时间戳时取该射手时钟下的当前时间（同 Java `nowMillis - baseTimestamp`）。两个重载均跳过蓄力许可检查，枪械脚本读取的本发蓄力为 0，且不消耗玩家当前的蓄力进度或许可。
- `crawl(isCrawl)`：同 Java `LivingEntityCrawl`，满足趴下条件时立即趴下，之后每 tick 照常复查。
- `nextBulletIsTracer(interval)`：与子弹共用同一个按实体计数的 `shootCount`，每次调用都计数；`interval` 为 -1 时始终返回 false。
- `GunShootEvent` 在弹药/过热/拉栓检查及闭膛上膛之后发布；`GunFireEvent` 在每发扣弹之前发布，取消只跳过这一发、不扣弹，连发继续（同 Java）。
- `draw()` 每次都重新初始化并发布 `GunDrawEvent`（即使手持物品没变）；`initialData()` 只重置动作状态，保留时钟偏移与拔枪计时。
- `aim(true)` 在枪包设置 `force_aim_exit_on_reload/bolt` 且正在换弹/拉栓时无效；`aim(false)` 不清零进度，由 tick 渐出。
- `fireSelect()` 不再被拔枪/换弹拦截，由事件决定；`consumesAmmoOrNot()` 计入创造模式消耗弹药配置；`getProcessedSprintStatus` 在换弹收尾阶段允许冲刺。
- 创造模式下弹匣已满也可以换弹（API 与 R 键均如此，同 Java）。
- `shoot` 返回值与 Java `LivingEntityShoot` 一致（`IS_BOLTING`、`OVERHEATED`、`FORGE_EVENT_CANCEL` 等）；非玩家实体、角度不是有限数、玩家已死亡或为旁观者时为 `UNKNOWN_FAIL`。
- `unloadAmmo()` / `melee()`：与 Java 一样直接在服务端执行，不经过客户端请求的防重放序号，也不回发结果包。
- `ReloadState::operator==` 比较换弹阶段和保存的原始倒计时。`NOT_RELOADING` 的 `getCountDown()` 始终返回 `-1`。
- 事件监听器中可以同步回调 `IGunOperator`（例如在 `GunShootEvent` 里调用 `reload()`），不会死锁；命中事件中开火产生的子弹从下一 tick 开始运动。

### 5.2 客户端操作器 `IClientPlayerGunOperator`

```cpp
#include "tacz/api/client/gameplay/IClientPlayerGunOperator.h"

auto cli = tacz::api::client::gameplay::IClientPlayerGunOperator::fromLocalPlayer(localPlayer);
if (cli.isAim()) {
    float p = cli.getClientAimingProgress(1.0f);
}
cli.inspect();
```

客户端操作器只对本地玩家生效（`isAim()` / `isCrawl()` 对其他玩家返回 false，`getClientShootCoolDown()` 返回 -1，与 Java 一致）。`getClientAimingProgress(partialTicks)` 按 `lerp(partialTicks, 上一 tick, 当前 tick)` 插值；`getClientShootCoolDown()` 按本地上次开枪时间实时计算，非枪返回 -1；`isCrawl()` 只算 TaCZ 自己的趴下，不含原版缝隙趴下。各动作走与按键相同的本地流程（开火冷却/弹药/拉栓判定、换弹、近战、退弹、检视）；`aim`/`crawl` 等同于按下对应按键，直到玩家下次实际操作该按键。

- 蓄力：`chargeShoot(isCharge)` 对应 Java 每 tick 调用的蓄力输入。基岩版的蓄力进度由服务端推进（防作弊），所以它只把"按住/松开"发给服务端，返回服务端给出的"现在可以开火"许可（AUTO：按住且蓄满；HOLD：蓄力后松开）。状态锁期间返回 false；没有蓄力数据的枪直接返回 `isCharge`；按住但被拒绝时会打断换弹（同 Java）。`getChargeProgress()` / `isCharging()` 读服务端同步值。
- `isReadyToDraw()` 恒为 false、`resetDraw()` 无效果：Java 1.2.0 里这个标志从未被置为 true。

### 5.3 物品构造器（`include/tacz/api/item/builder/`）

- `GunItemBuilder`（`create().setId(...).setAmmoCount(...).setFireMode(...).setAmmoInBarrel(...).putAttachment(...).build()` / `forceBuild()`）。已注册枪的 `build()` 在模式为 `UNKNOWN` 时采用枪包首个模式（如果有）。`forceBuild()` 和 `IGun::setFireMode()` 可以写入 `UNKNOWN`。
  - 指定的配件写入 `Attachment<TYPE>`（如 `AttachmentSCOPE`），只安装该枪允许的配件。同类型已指定真实配件时跳过虚拟配件。`build()` 还为空槽补上枪包配置的默认配件，与创造栏和新给予的枪一致。
  - `setHeatData(true)` 在 `build()` 和 `forceBuild()` 中都写入 `HeatAmount`，修正 Java 1.2.0 的 `build()` 遗漏热量标签的问题。
- `AmmoItemBuilder`、`AttachmentItemBuilder`、`AmmoBoxItemBuilder`、`BlockItemBuilder`
- `IAmmoBox::getAmmoLevel` 原样读取整数 `Level`，缺失时返回 0。setter 仍把负数写为 0。游戏的容量和外观按 0..2 三档处理。
- NBT 键名与 Java 一致：`DummyAmmo`、`MaxDummyAmmo`、`HeatAmount`（`GUN_OVERHEAT_TAG`）、`OverHeated`（`GUN_OVERHEAT_LOCK_TAG`）、`GunLevelExp`；旧名 `GUN_DUMMY_AMMO_AMOUNT` 等保留为别名。
- `IGun::getBuiltInAttachmentId` 返回枪包内置配件的 `display` 配件，没有时为空。
- `IGun::getRPM` 同 Java：只看枪本身与开火模式（不计配件），有热量数据时乘以截断为整数的热量系数，找不到枪时返回 300；`hasHeatData` 看 NBT 是否有 `HeatAmount`；`reduceCurrentAmmoCount` 对背包供弹枪不扣弹。
- `IGun` 其余与 Java 一致的接口：
  - `addDummyAmmoAmount` / `hasMaxDummyAmmo`；激光颜色 `hasCustomLaserColor` / `getLaserColor`（默认 `0xFF0000`）/ `setLaserColor`；热量系数 `lerpRPM` / `lerpInaccuracy`（无热量数据为 1）。
  - 等级经验 `getLevel` / `getExp` / `getMaxLevel` / `getExpToNextLevel` / `getExpCurrentLevel`：Java 1.2.0 还没有等级系统，等级曲线全为 0，只有 `GunLevelExp` 标签是真实值。
  - `getAttachment` / `getBuiltinAttachment` 返回新的 `ItemStack`，请在游戏线程调用。`getAttachmentTag` 检查槽位许可和两层复合标签。`getAttachmentId` 读取 `Attachment<TYPE>.tag.AttachmentId`，只要槽位允许且 ID 有效，外层 `Count` 和 `id` 可以缺失。
  - `installAttachment` 在通过 `allowAttachment` 后写入整个配件物品。与 Java 相同，不从背包拿走、不退回旧配件、不刷新配件缓存。`unloadAttachment` 写入空物品。`AttachmentItemDataAccessor` 提供 `isAttachmentLike` / `getAttachmentIdFromTag` / `getZoomNumberFromTag` / `setZoomNumberToTag`。
  - `IAttachment::setZoomNumber` 和 `getZoomNumber` 原样读写整数，包括负数。`IGun::getAimingZoom` 按瞄具标签取倍率，完整配件物品存档的适用变体优先。计算下标时先将负数视为 0，再按列表长度取模。内置瞄具用第 0 档，没有瞄具时用枪显示的 `iron_zoom`。
  - `hasInventoryAmmo(shooter, gun, needCheckAmmo)`：同 Java，非背包供弹枪返回 false。
  - `dropAllAmmo(player, gun)`（Java 在更换/拆下扩容弹匣时调用）：虚拟备弹枪退回虚拟备弹，创造模式补满，生存模式先回填背包里同种弹药的非创造弹药盒，剩下的按堆叠上限给弹药物品。**与 Java 不同**：全部子弹都会退回（Java 弹量超过约两组时会少退）。只在服务端生效，`gun` 原地修改，需要自己写回背包。
  - `modifyProperty<T>(gun, shooter, [luaMethodName,] id, original)`：先做默认修改（扩容弹匣带 `#tacz:intrinsic/slug` 时 `bullet_amount` 为 1），再调用枪脚本的 `modify_property`（或指定函数）`(api, id, value)`，返回值按 LuaJ 规则转成 `T`（`nil` 变 0 / false）。`T` 为 `bool` / `int` / `int64_t` / `float` / `double`。脚本只对服务端玩家射手运行；脚本出错时返回默认修改后的值。
- 退弹（R 键、Lua `unloadAmmo`、`dropAllAmmo`）与 Java 1.2.0 一样，先回填背包里同种弹药的非创造弹药盒，装不下的再给弹药物品。
- `DefaultAssets`：默认配件/配件皮肤改为 `tacz:sight_sro_dot` / `tacz:sight_sro_dot_blue`（与 Java 一致，**旧值为 `tacz:empty`**），新增 `emptyAttachmentSkinId`；`GunTabType` 新增 `DMR`。
- `fireModeFromName`、`IGun::getFireMode`、游戏和物品提示均忽略开火模式名的 ASCII 大小写。写入 `GunFireMode` 时使用大写。
- `AmmoItemBuilder` / `AttachmentItemBuilder` / `BlockItemBuilder` 不设 id 时默认 `tacz:762x39` / `tacz:sight_sro_dot` / `tacz:gun_smith_table`。

### 5.4 `KnockBackModifier`、`ITargetEntity` 与 `ResourceManager`

- `entity/KnockBackModifier.h`：覆盖单个实体受到子弹击中时的击退强度（`setKnockBackStrength` / `resetKnockBackStrength`）。与 Java 一致，子弹命中生物时会先设为该子弹的击退值，结算后重置，因此外部设置的值只在本次伤害结算期间有效。
- `entity/ITargetEntity.h`：通过 `TargetEntityRegistry::registerHandler(actorTypeId, handler)` 响应自定义/非生物目标实体受击。
- `resource/ResourceManager.h` 支持附属模组在自己的 `load()` 中调用 `registerExportResource(modName, folderPath)`，让额外枪包在游戏启动时可用。路径可指向含 `gunpack.meta.json` 的枪包根目录，也可指向直接包含枪包目录或 ZIP 的父目录。每次加载先扫描默认 `gunpacks/`，再按注册顺序扫描外部目录，父目录内沿用文件系统枚举顺序。同名资源沿用现有的直接查找与枚举规则，分别取最前和最后的来源。`registerExtraGunPack` 仍可用于注册。启动之后注册的目录会在下一次枪包重载时生效。`ResourceManager::reload()` 在调用线程同步重建并发布合并后的注册表。
- `item/IGun.h`：`allowAttachment` 已对齐原生标签（`#tag`）与槽位转接座规则，并新增 `getMaxAmmoCount(gun)` 查询计入扩容弹匣后的实际弹匣容量。

---

## 6. 第 3 期新增：配件属性修正器与客户端渲染/第三人称姿态

### 6.1 配件属性修正器（`include/tacz/api/modifier/`）

- `Modifier.h`、`CacheValue.h`、`JsonProperty.h`、`ParameterizedCache.h`、`ParameterizedCachePair.h`、`IAttachmentModifier.h`：对齐 Java `com.tacz.guns.api.modifier.*`。
- 自定义配件修正器可用 `getDiagramsDataSize()` 声明改装界面预留的属性条数，并用 `getPropertyDiagramsData(gun, cache)` 从本修正器的类型化缓存生成 `DiagramsData`。需要访问整份缓存时可改为重写 `getPropertyDiagramsDataFromCache(gun, cacheProperty, cache)`。缓存键缺失或类型不匹配时跳过该修正器。
- 自定义属性条按修正器注册顺序接在内置属性条之后。面板和收起按钮按声明总行数和实际总行数中较大的值布置。标题从枪包语言表查找，缺少翻译时显示 `titleKey` 原文。右侧文本支持 `§a` / `§c` 分段着色，进度条颜色由 `modifier` 的符号和 `positivelyBetter` 决定。
- `AttachmentPropertyManager.h`：
  - `registerModifier` / `unregisterModifier` / `getModifier` / `getAllModifiers`：注册与管理自定义配件修正器。同 ID 注册时原位替换，注销后再注册会追加到末尾。注册的修正器参与每次缓存计算（`initCache` → 对每个含该 id 或可选字段的已装配件数据调用 `readJson` → `eval`），结果放在 `AttachmentCacheProperty::custom[id]`，用 `getCustomCache<K>(id)` 读取。改装界面优先使用本地射手缓存，必要时按当前枪和注册表重新求值。
  - `eval(modifiers, defaultValue)`：执行 TaCZ 算术 + Lua `function` 脚本求值。
  - `postChangeEvent(shooter, gun)`：与 Java 相同——新建 `AttachmentCacheProperty` 并按已装配件求值，发布 `AttachmentPropertyEvent`，调用枪械脚本的 `modify_cached_property`（返回值与 Java 一样被丢弃），再存为该实体的缓存。客户端本地玩家更新客户端缓存，其余更新服务端缓存。
  - `computeGunSnapshot(gun)`：与缓存同一套求值（不发事件、不跑脚本），并套上读取方的钳值（RPM 1..1200、穿甲 0..1、爆头 ≥ 0 等）。
- `AttachmentCacheProperty.h`：对齐 Java `AttachmentCacheProperty`。每个 `GunProperties` 名对应一个字段（`ads`、`ammoSpeed`、`armorIgnore`、`damage`、`effectiveRange`、`explosion`、`headShot`、`ignite`、`inaccuracy`、`knockback`、`pierce`、`recoilPush`、`recoil`、`rpm`、`silence`、`weight`、`moveSpeed`）。保存的是未钳值的原始值，钳值由读取方做，与 Java 一致。
- `IGunOperator::getCacheProperty()` / `updateCacheProperty(cache)`：读写该实体当前缓存。缓存只在 Java 的 `postChangeEvent` 调用点刷新：服务端在切枪（`GunDrawEvent` 之后）、切换射击模式、`initialData()`、配件改装后；客户端在本地切枪、切换射击模式、改装界面刷新、枪包重载后。
- 游戏数值从缓存读取：射速、扩散、弹速、伤害表、有效射程、爆头、穿甲、击退、穿透、点燃、爆炸、后坐推力、消音、瞄准时间、移速与重量（服务端），以及客户端射速、消音、镜头后坐、瞄准时间、测距仪弹速。因此 `AttachmentPropertyEvent` 监听器或 `updateCacheProperty` 改动的值会直接影响游戏，自定义修正器也会参与计算。
- 枪械脚本新增 `api:getCachedProperty(id)`：读取当前缓存（未知 id 报错，无缓存为 `nil`）；数值属性返回数字，其余返回字段名同 Java getter 的表。

### 6.2 第三人称姿态与手持渲染（`include/tacz/api/client/other/`）

```cpp
#include "tacz/api/client/other/ThirdPersonManager.h"

class CustomPose : public tacz::api::client::other::IThirdPersonAnimation {
public:
    void animateGunHold(Actor const*, tacz::api::client::other::ThirdPersonPoseContext& ctx) const override {
        ctx.rightArmDeg = {-70.0f, ctx.headYawDeg - 15.0f, 0.0f};
        ctx.leftArmDeg  = {-70.0f, ctx.headYawDeg + 40.0f, 0.0f};
        ctx.valid       = true;
    }
    void animateGunAim(Actor const*, tacz::api::client::other::ThirdPersonPoseContext& ctx, float) const override {
        animateGunHold(nullptr, ctx);
    }
};

tacz::api::client::other::ThirdPersonManager::registerAnimation("my_custom_pose", std::make_shared<CustomPose>());
```

- `ThirdPersonManager` 与 Java 一致只内置 `"default"` 和 `"minigun"`；`"default"` 不能被覆盖或注销，未注册的名字（包括枪包默认的 `"empty"`）回落到 `"default"`。注册的自定义姿态会自动被枪包 `third_person_animation` 驱动。姿态只写手臂的 x/y 旋转，保留原版 z 摆动；睡觉、攀爬、游泳、鞘翅滑翔时不应用；瞄准进度 `<= 0` 时调用 `animateGunHold`。
  - `ThirdPersonPoseContext::bodyDeg` 对应 Java 的 `body` ModelPart：传入当前躯干旋转，姿态可以改写它（内置 `"minigun"` 与 Java 一样设为 `head.yRot + 0.8`）。所有旋转都和 Java 一样相对模型根，而不是相对父骨骼：躯干转动时 TaCZ 会从手臂上扣掉这部分（基岩版里手臂挂在躯干下），头保持原版朝向。腿、披风、背上的枪不跟着躯干转，与 Java 一致；鞘翅在基岩版里会跟着转。
- `GltfInterpolation` 序号与 Java 相同：`STEP=0`、`LINEAR=1`、`SPLINE=2`（`CUBICSPLINE` 是 `SPLINE` 的别名）。
- `KeepingItemRenderer`：`keep` 只记录供 API 查询的枪械保持状态，已有未过期的记录时忽略新调用。Java 的 `keep` 会写入原版手部渲染器。基岩版暂不支持通过此 API 保持画面，`keep` 不影响 TaCZ 的渲染。`getCurrentGunId()` 优先返回记录的枪，其次是收枪动画中的枪或主手枪。

### 6.3 客户端渲染事件（`include/tacz/api/event/client/`）

- `BeforeRenderHandEvent`（不可取消，同 Java）：每帧第一人称手部渲染前触发。
- `SwapItemWithOffHand`：客户端副手交换事件。检测到主副手物品互换（原版或 Lamium 的 F 键等任何方式）时发布，并像 Java 一样对新的主手枪执行一次 draw。
- `RenderItemInHandBobEvent` / `RenderLevelBobEvent`（第一人称摇晃事件，可取消）：
  - 与 Java 一样各自包含 `BobHurt` 和 `BobView` 两个 `final` 子类；LeviLamina `EventBus` 按具体子类 `EventId` 分发，请直接订阅具体子类（如 `emplaceListener<RenderItemInHandBobEvent::BobView>(...)`）。
  - `RenderItemInHandBobEvent::BobView` 已接入客户端 `LevelRendererPlayer::bobView` 钩子：开启“视角摇晃”并渲染第一人称手部时触发；取消后跳过原版 `bobView` 矩阵摇晃（手持原版物品时不再随走路摇晃；与 Java 不同，基岩版空手手臂另由原版 Molang 动画 `animation.player.first_person.walk` 驱动，不经过 `bobView`，因此空手手臂仍会摆动；持 TaCZ 枪械时无论是否取消都会保留转向捕获并抑制原版手部摇晃，与 Java 一致）。
  - 其余三个子类（`RenderItemInHandBobEvent::BobHurt`、`RenderLevelBobEvent::BobHurt`、`RenderLevelBobEvent::BobView`）已在 `EventBus` 注册事件 ID（可正常添加监听器），因当前 LeviLamina 尚未导出 `LevelRendererPlayer::bobHurt` 与 `VanillaCameraAPI` 相关符号，暂不触发。

---

## 7. 第 4 期新增：动画引擎、状态机与 glTF 数据视图

### 7.1 多轨动画控制器与本地枪械动画桥接（`include/tacz/api/client/animation/`）

- `AnimationListener.h`：定义 `ChannelType`、`PlayType`、`AnimationListener`、`AnimationListenerSupplier`、`BonePose`、`TrackStatus`。
- `AnimationController.h`：
  - `Animations::createControllerFromJson(json, listeners, onSound)`：从 Bedrock/TaCZ 动画 JSON 创建独立多轨 `AnimationController`，支持轨道行管理、混合、进度跳转与姿态求值。JSON 无效或缺少 `animations` 时返回空指针。
  - 与 Java 一样，`runAnimation` / `resumeAnimation` 使用控制器自己的单调时钟，从调用时刻开始计时。未绑定轨道数组时，`update()` 按编号升序推进所有轨道，包含未分配到轨道行的轨道。绑定时只按该数组的顺序推进其中的轨道。`updateSoundOnly()` 始终按编号升序推进所有轨道，只触发声音回调。
  - `listeners`（`AnimationListenerSupplier`）的用法同 Java：每次 `runAnimation` 都为该动画的每个通道向它要一个监听器（类型不符的会被忽略）；`update()` 时每条轨道单独推送一次，带上该轨道的混合标记。旋转值是欧拉角（弧度），轨道过渡期间是四元数 `[x, y, z, w]`，与 Java 相同。`update()` 另外返回合成后的姿态（TaCZ 扩展）。
  - 非法参数（不存在的轨道行/轨道、非有限数值）会被忽略，不会抛异常。
  - 动画时长与 Java 一样计入骨骼、声音和 `particle_effects` 关键帧的最晚时间（TaCZ 基岩版暂不播放动画粒子）。
  - `Animations::triggerLocalGunAnimation(input)` / `hasLocalGunStateMachine()` / `getLocalGunAnimationSnapshot()`：向本地客户端持枪状态机发送触发器或读取当前第一人称骨骼姿态快照。

### 7.2 插值器、状态机与 glTF 模型视图

- `interpolator/Interpolator.h`、`Interpolators.h`：与 Java 相同的 `compile(AnimationChannelContent)` / `interpolate(from, to, alpha)` / `clone()` 接口，提供 `Linear`、`Step`、`SLerp`（四元数球面插值，不归一化）、`Spline`、`CustomInterpolator` 和 `fromInterpolation(InterpolatorType)`。`Spline` 在 TaCZ 1.2.0 里是未完成的占位，恒返回 `{0, 0, 0, 1}`；曲线插值请用 `CustomInterpolator`，它按 `AnimationChannelContent::lerpModes` 选择线性、Catmull-Rom、球面线性或 Squad，与 TaCZ 解析基岩版动画时用的一致。未 `compile` 或下标越界时返回空数组（Java 会抛异常）。
- `statemachine/AnimationStateMachine.h`：与 Java 相同的 `AnimationStateContext`、`AnimationState<T>`、`AnimationStateMachine<T>`、`TrackArrayMismatchException`。
  - `AnimationStateMachine<T>(controller)` 绑定一个 `AnimationController`；`setStatesSupplier` 的回调在每次 `initialize()` 时都会被调用，生成新的状态。`update()` 先更新状态再调 `controller.update()`，`visualUpdate()` 先更新状态再调 `updateSoundOnly()`。
  - 与 Java 一样会抛异常（`std::logic_error`）：没有 context 时 `initialize()`、重复 `initialize()`、未初始化时 `exit()`、context 已被别的状态机使用或本状态机已初始化时 `setContext()`。
  - `AnimationStateContext` 自己持有 `DiscreteTrackArray`（`DiscreteTrackArray.h`），`setContext` 时交给控制器（`setUpdatingTrackArray`），控制器的 `update()` 只按这个数组的顺序推进轨道；换 context 就换一套轨道。控制器在更新别的数组时，context 的轨道方法抛 `TrackArrayMismatchException`；未绑定状态机时，播放类方法抛 `std::logic_error`。`isPause` 保留 Java 的行为（未暂停时返回 true）。
  - `setExitingTime(ms)` / `getExitingTime()` 用 `AnimationStateMachine<T>::nowMillis()`（单调时钟，毫秒）。
  - 状态机和 context 析构时会自动解绑；控制器必须比它们活得久。不要在同一个控制器上同时使用 context 和控制器自带的轨道行方法。
- `gltf/GltfAnimationData.h`：提供 `AnimationModel`、`ChannelModel`、`SamplerModel`、`AccessorModel`、`NodeModel` 数据视图。
