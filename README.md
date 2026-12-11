<p align="center"><img src="assets/banner.jpg" alt="基岩行动 (Bedrock Ops)" width="100%" /></p>

# 基岩行动 (Bedrock Ops)

**面向 Minecraft 基岩版 LeviLamina + TaCZ-Bedrock 的 Windows x64 双端战术枪战竞技模组。**《基岩行动》简称 **BO**，模组与 DLL 使用 `BedrockOps`，GitHub 仓库与 lip 包使用 `owoser/Bedrock-Ops`。支持团队死斗（`tdm`，兼容 `td`）、据点争夺（`dom`）、爆破（`snd`）和个人死斗（`ffa`），由服务端裁决玩法、物品与交易，由配套客户端渲染玩家界面及 HUD。

> **只用于独立枪战竞技服。** 普通玩家首次进服、重连、离房和结算会回到全局大厅、清除临时物品并重发快捷栏；不托管或恢复生存服背包。服务端和玩家必须安装配套版本；未安装配套客户端或协议不兼容不能进服。管理员专用表单不绕过此要求。

## 版本要求

当前版本：**`BedrockOps 26.60.14001-beta2-202612111000`（预发布，基于 TaCZ `beta.2`）**。完整版本带构建时间戳（`26.60.14001-beta2-<YYYYMMDDHHmm>`）；服务端与配套客户端须同版部署。双端归档、L0 单元测试（49/49）及隔离 Be.D.D. 双端全量实机回归（9/9 规格、11/11 子测试）均已通过，详见 [验收记录](<docs/VERIFICATION.md>)。

| 组件 | 服务端 | Windows 客户端 |
| --- | --- | --- |
| Minecraft | BDS `1.26.60.6` | `1.26.60.05` |
| LeviLamina | `>=26.60.14 <26.61.0` | `>=26.60.14 <26.61.0` |
| [TaCZ-Bedrock](https://github.com/MRUIAW/TACZ-Bedrock/releases/tag/v1.2.0-beta.2) | `>=1.2.0-beta.2 <2.0.0` | 同版 TaCZ 和同一套枪包 |
| [HologramLib](https://ieckseyr.github.io/HologramLib/abi/levilamina/) | `26.60.8+` | 不需要 |
| URDE（TaCZ 官方前置） | `1.1.0`（`>=1.1.0 <2.0.0`） | 同左 |

StructGenPack（SGPK）`v1.3.0` 已从源码编入服务端，无需额外安装。

## 安装与开服

从 [GitHub Releases](https://github.com/owoser/Bedrock-Ops/releases) 选择同版本的两个发布件。也可以在对应的 `server` / `client` 工作区执行 `lip install github.com/owoser/Bedrock-Ops`；[lip 清单](<lip.toml>)会按工作区侧别选包。服务端须另行安装官方 HologramLib `26.60.8+`，不要只凭 `lip` 报出的包元数据判断其 ABI 版本。

1. **服务端**：将 `BedrockOps-server-v<version>.zip` 解压到 BDS 的 `mods/`，得到 `mods/BedrockOps/manifest.json` 和 `mods/BedrockOps/BedrockOps.dll`。不要多套一层目录。
2. **客户端**：将 `BedrockOps-client-v<version>.mcmod` 直接导入 LeviLauncher，或在客户端 `lip` 工作区安装对应发行件。`.mcmod` 内的 `manifest.json`、`BedrockOps.dll` 和 `resources/` 在归档根目录平铺，不再套 `BedrockOps/`，勿解压到服务端。
3. **功能物品包**：LeviLamina 自动从 `mods/BedrockOps/behavior_packs/bedrockops_bp/` 和 `mods/BedrockOps/resource_packs/bedrockops_rp/` 挂载两份包，共提供 16 件 `bedrockops:*` 功能物品。无需手动复制到世界目录或编辑 `world_*_packs.json`。在 BDS 的 `server.properties` 中设置 `texturepack-required=true`，让客户端加入服务器时自动接收图标资源包。开服后查看 BDS 的 `Pack Stack` 日志，并确认大厅快捷栏显示物品图标。
4. **世界配置**：建议使用只保留大厅岛屿的虚空超平坦专服，关闭火焰蔓延（`/gamerule dofiretick false`）和自然刷怪（`/gamerule domobspawning false`）。`server.properties` 建议 `tick-distance=4`、`view-distance=12` 至 `16`；两房默认预留至少 600 格净距，避免 URDE 的 512 格远距同步跨房。
5. **升级维护**：先通过 `/bostop` 或控制台 `stop` 完成清图停服，并备份世界、`mods/BedrockOps/config/` 和 `mods/BedrockOps/data/`；不要热卸载 DLL。`--force` 会跳过正常清图，只用于紧急停服，遗留槽位将在下次启动恢复清理。

## 玩家指令与玩法

| 指令 | 用法 |
| --- | --- |
| `/bo`、`/bo menu` | 打开原生玩家中心；也可使用大厅槽 5 的战局终端。 |
| `/bo list` | 查看公开动态房间。 |
| `/bo create <模板ID> [模式] [是否私密] [密码]` | 用 SGPK 模板创建房间；进度弹窗实时显示铺图状态，完工后自动传送房主到集结点并打开等待区。模式为 `tdm` / `dom` / `snd` / `ffa`。 |
| `/bo join <房间ID或6位房间码> [密码]` | 通过房间 ID 或 **6 位数字房间码** 加入密码房时，都必须提供正确密码；私密 AI 练习房不对他人开放。`/bo go` 是同义入口。 |
| `/bo spectate <房间ID或6位房间码> [密码]` | 观看非私密且进行中的对局；密码房无论用 ID 还是房间码，都必须提供正确密码。 |
| `/bo ready`、`/bo objective` | 在等待区切换准备；在爆破对局内从目标点发起安装或拆除。 |
| `/bo loadout`、`/bo shop`、`/bo supply`、`/bo wallet` | 打开枪匠台、商城和物资中心，或查询击杀点与竞技币。 |
| `/bo quit` | 离房回全局大厅；使用槽 8 的撤离信标则先进行二次确认。 |

快捷栏槽位从 0 起数：

| 场景 | 留空 | 功能物品 |
| --- | --- | --- |
| 大厅 | 0–4 | 5 战局终端、6 枪匠工具箱、7 军需补给卡、8 管理员终端（仅 OP） |
| 等待区 | 0–3 | 4 阵营徽章、5 战术配装板、6 就绪开关、7 房主控制台（仅房主）、8 撤离信标 |
| 待复活 | 0–4、6 | 5 战术配装板、7 房主控制台（仅房主）、8 撤离信标 |

**三阶段房间界面**：团队模式首次入队先用独立红蓝双卡页选择并确认阵营；确认后进入双栏候场备战室，左栏看分队名册，右栏查看或切换出战配装；局内阵亡或补位等待时进入「重新部署」面板，集中显示下次出战配装与复活按钮，不能用 `×` 或 `ESC` 关闭。对局内不能打开玩家中心、商城或物资中心（包括 `H` 键、`/bo shop` 与 `/bo supply`）。

公开房间列表不显示仍在铺图的房间，已开放房间展示 `#房间码`，可在「房间码加入」输入 6 位数字；原生输入框按一次退格只删除一个字符。密码房不因使用房间码而免验密码。

房主在等待区和对局中均可通过槽 7 打开房主控制台，可配置密码、AI 数量和难度、爆炸破坏及碎玻璃（受模板上限约束）。对局处于倒计时、进行中或结算阶段时，控制台的「强制开始」和 6 项已锁定的对局规则置灰、不可点击，房主不能踢出 AI Bot；等待区也不能换阵营或点准备。至少 2 名参战人员（真人 + AI）才能开局：16 人房支持 **1 真人 + 1～15 AI**；其他房间按人数上限调整 AI 数量。保存后会收到回执，等待区和房间列表随即刷新。私密 AI 练习不计排位和经济奖励。

**手动复活（TDM / DOM / FFA）**：真人阵亡后回到等待区集结点，保持正常的 `0.6×1.8` 实体碰撞。待复活期间可在集结点 **5 格**内活动；超距、跨维度或越出地图边界会被拉回。冷却期间（默认 3 秒，可在配置中调整）复活按钮置灰并显示倒计时。倒计时归零不会自动复活，按钮变为亮绿色的「立即复活」，由玩家点击后重新入场。等待期间可切换出战方案或打开枪匠台。AI Bot 仍自动复活，爆破（SND）仍按回合复活。

**全队退出判负**：开局双方均有真人时，一方真人全部退出或掉线，`emptyTeamForfeitSec` 默认 `0` 秒，立即判负并在聊天与结算 HUD 显示原因。可用正数配置宽限期；单人 AI 练习房不会因此误结算。

观战通过 HologramLib `IViewOverride` 控制可见性，观战者不计入战斗席位。枪匠台和商城可展示 TaCZ 枪包的全彩贴图与中文枪名；枪匠台还可浏览、克隆预设和查看属性，保存配装由服务端校验。局内按住 `Tab` 查看战绩板，比分、击杀播报和 Ping 由原生 HUD 显示。

**军械库与商城权限（方案 A）**：普通军械先在商城上架，玩家再按商品条件获得使用权。未上架且未拥有的普通武器、配件在枪匠台隐藏，保存、3D 检视和出战均由服务端复验。商城零价且无前置条件的商品可直接使用；已购商品下架后仍保留所有权，管理员预设和原厂虚拟件继续适用各自规则。受支持的 TaCZ 商品会自动补齐缺失的军械库模板；原厂虚拟件（如 M4A1 原厂战术枪托）在对应槽位置顶，可免费装回原枪。

点击「3D 检视 / Z 键改枪」会收起大面板，回到第一人称视野，只保留顶部提示条。检视枪占用槽 0，不含弹药；可改装的枪可用 TaCZ 原生 `Z` 键换件，服务端审核通过的改动会自动保存。按 `G` 返回枪匠台时回收临时枪和配件。

## 管理员指令与地图模板

大厅 OP 可右键快捷栏槽位 8（从 0 起数，即第 9 格）的 `bedrockops:admin_panel`，打开六标签原生管理面板：总览、模板、军械库、商城、套装、房间。常用操作可在面板中直接执行，建图、入库和配置编辑等也有 Bedrock 原版表单。在线 `op` / `deop` 每 20 tick 检查一次；在大厅、未选点且不处于创造模式的玩家会自动补发或回收终端，无需重连。大厅保护区允许创造模式 OP 建造与破坏；创造模式 OP 重登时保留游戏模式和建筑背包，普通玩家仍受大厅保护限制。

| 指令 | 用法 |
| --- | --- |
| `/bo admin` | 打开原生管理员面板；在房间外可用，不要求位于大厅保护区。 |
| `/bo admin form` | 打开 Bedrock 管理表单总控。 |
| `/bo setlobby`、`/bo lobby edit` | 设置当前位置为全局大厅出生点，或进入 3D 框选保护区；编辑后保存。 |
| `/bo template create <模板ID> <显示名> [支持模式…]` | 进入模板选点，使用专属工具框选结构、标定集结点、出生点与模式目标点。 |
| `/bo template edit <模板ID>` | 将已有模板异步铺到距大厅 1,000 格的独立编辑区，恢复选框和点位后进入创造模式编辑。 |
| `/bo template maintenance <模板ID> <true或false>` | 开启或关闭模板维护模式：开启时拒绝用该模板创建新房，不影响已创建的房间。 |
| `/bo save`、`/bo undo`、`/bo cancel` | 保存、撤销上一步或取消选点。模板保存后写出 `.sgpk` 与相对点位的 `template.json`。 |
| `/bo template list`、`/bo template delete <模板ID>` | 列出模板，或删除未被活动房间、编辑会话或恢复槽位占用的模板；无人热缓存不阻止删除，系统会回收相关槽位。 |
| `/bo template rule <模板ID> allowExplosionDestroy\|allowGlassBreak true\|false` | 分别设置爆炸破坏/碎玻璃上限；房主须在客户端另行启用，默认不破坏。 |
| `/bo armory add <分类> <ID> <名称> [--bare\|--preset]`、`/bo armory import-chest <分类> [槽位]` | 从真实手持或目标箱子录入军械库（录入不等于商城上架）。分类可用 `auto` 自动识别：手枪为副武器，其他枪为主武器，配件自动分槽；也可继续手动选择分类。 |
| `/bo kit create <套装ID> <名称> --from inv\|chest\|hand [--default]` | 录入预设套装，供玩家/AI 配装。 |
| `/bo force start\|stop <房间ID>` | 调试指定动态房，仍受有效玩法点位、人数及可用装备约束。 |
| `/bostop [--force]` | 优雅停服（控制台 `stop` 亦会走清理流程）；紧急时可跳过清图。 |

军械库详情页可用「切副武 / 切主武」在两种武器类别间切换，保存后生效。

已有模板也可在管理员模板页选择「编辑」或切换「维护」。在线编辑区必须为空、与大厅保护区和其他房间槽位保持安全距离，且有足够的建筑高度。保存会覆盖模板并淘汰旧热复用缓存；已运行房间继续使用旧图。保存或取消后回大厅并清空编辑区。

录入新模板前先摆好建筑；外部建筑格式由服主选择第三方工具导入。手持区域框选仪对准方块，左键锁定角点 A（创造模式也可用），右键锁定角点 B；3D 角点与包围框可用于核对选区。团队模式要有红/蓝出生点；`dom` 要有据点 A（B/C 可选），`snd` 要有包点 A（B 可选），`ffa` 要有中立出生点。SGPK 在后台解码，主线程按 64³ 宏块滚动租约分帧铺图。同图热复用前还原脏块，或按配置立即拆图。分帧铺图或脏块复原时，若跨宏块的方块脱落，会先补回原方块再重建方块实体。单个装饰性方块实体若仍无法重建，服务端会记录详尽告警并跳过该实体，避免连续开房时整张地图铺设中途失败。可在 TaCZ 中保留 `destroyGlass`、`explosiveAmmoDestroysBlock` 的允许配置，由 BedrockOps 按大厅保护、模板上限和房主规则裁决。

## 双端构建与验证

需要 xmake、LLVM `clang-cl` 和 MSVC（Windows x64、C++23）。构建固定使用 LeviLamina `26.60.14` 的对应侧 SDK。推荐运行 [双端发布脚本](<scripts/build-release.ps1>)：依次校验版本、构建双端并输出到 `dist/`，生成校验和；不会提交、打标签或上传发布。

```powershell
pwsh -NoProfile -File scripts/build-release.ps1 -StampBuildTime
```

`-StampBuildTime` 读取本地系统时间并刷新 `beta2-<YYYYMMDDHHmm>` 预发布标识；不带该参数时，脚本使用已写入的版本号。也可分端构建。两端共用同一输出目录，**切换 `target_type` 前先归档上一侧产物**。

```powershell
xmake f -c -p windows -a x64 -m release --target_type=server -y
xmake build -y
# 先归档 bin/BedrockOps/，zip 中保留 BedrockOps/ 目录层
xmake f -c -p windows -a x64 -m release --target_type=client -y
xmake build -y
# 再归档 bin/BedrockOps/ 内部文件，制作根平铺的客户端 .mcmod
pwsh -NoProfile -File tests/unit/run_unit_tests.ps1
```

- [E2E 环境、强准入与 Spike-4 实弹验收](<tests/e2e/README.md>)：Be.D.D. `0.4.0` + bedboo + 独立客户端副本。
- [更名后复验清单与历史验收](<docs/VERIFICATION.md>)：2026-12-10 的更名前构建归档 SHA-256 2/2 一致，L0 49/49、Be.D.D. 9/9 规格及 11/11 子测试通过。这些数据只适用于当时的构建；更名后结果待录。
- [技术设计](<docs/TECHNICAL_DESIGN.md>)、[发布说明](<CHANGELOG.md>)。
- [功能物品清单](<resources/items/manifest.json>)、[客户端图标清单](<resources/client/icons/manifest.json>)。
