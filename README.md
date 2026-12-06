# GameMOD-Tacz

把 Minecraft 基岩版地图做成 TaCZ 枪战服务器。支持团队死斗、据点争夺、爆破和个人死斗。GameMOD-Tacz 运行在 Windows x64 专用服务器上；**客户端不安装 GameMOD-Tacz**，但需要与服务器匹配的 TaCZ 和枪包。

## 安装与更新

- 当前源码的目标组合：**BDS 1.26.60.6、[LeviLamina 26.60.13](https://github.com/LiteLDev/LeviLamina/releases/tag/v26.60.13)、官方 [HologramLib 26.60.8](https://ieckseyr.github.io/HologramLib/abi/levilamina/)、官方 [TaCZ-Bedrock 1.2.0-beta.1](https://github.com/MRUIAW/TACZ-Bedrock)、UtilityRenderDistanceExpansion 1.1.0**；Windows 客户端为基岩版 1.26.60.05。不要混搭 `26.60.*` 补丁版本；本次不升级 TaCZ beta.2。目标组合不代表已验收，实测范围见[验收记录](<docs/VERIFICATION.md>)。
- 已发布的版本请到 [GitHub Releases](https://github.com/owoser/GameMOD-Tacz/releases) 下载并遵循该版本的安装说明。切换到当前源码的目标组合时，如果旧安装使用了定制 HologramLib 或 TaCZ DLL，请在停服且退出客户端后恢复各端对应的官方版本。将 `GameMOD-Tacz` 目录放到服务端 `mods/`；更新前备份世界和插件的 `config/`、`data/`，不要用新文件覆盖现有数据。不要热卸载 DLL；服务端和客户端完整重启后，执行 `ll list`、`/game list` 检查。
- 官方 TaCZ beta.1 用于菜单配装及游戏规则。原生 3D 改枪沙盒、TaCZ 权威爆头归因和命中前副作用拦截是历史配对补丁的能力，官方版不能靠配置开启。生产地图仍建议关闭 TaCZ 自身的碎玻璃、爆炸破坏与点燃选项，并先在测试地图验收。
- **专服地图与性能推荐（由服主自行配置，插件不自动修改世界生成器）**：本模组面向专用枪战小游戏服务器，强烈建议使用**虚空超平坦存档**（仅保留大厅区域，其余为空地）并在服务端关闭原版生物自然生成（`/gamerule domobspawning false`）、天气变化与日夜循环，以获得最稳定的 TPS、最快的动态地图生成/清理速度以及最小的存档体积。
- 只读套装预览使用官方 HologramLib，无需额外 DLL。它用原版替代图标和文字显示 TaCZ 装备的名称或 ID、数量及可识别的配件摘要，不能存取物品，不改动源箱或玩家背包。它不是 TaCZ 原生持枪模型预览，也不传输完整物品 NBT。
- 如果反复重连时 LeviLamina 提示客户端缺少自定义数据包，彻底退出客户端再重连。背包快照会保留到恢复完成。
- TaCZ 默认枪包和部分内置素材适用非商业、禁止演绎许可；商用服务器请先确认枪包、地图和其他素材各自的授权。

## 管理员：开第一间房

1. 站在全局大厅安全位置，执行 `/game setlobby`。正常退房、结算以及房间断线恢复都回这里。
2. 在房间外用管理员背包准备可用的枪、弹药和装备，清掉不打算配发的物品后执行 `/game kit create default 默认套装 --from inv --default`。也可对准装备箱用 `--from chest`，绑定模板箱供只读预览；只取手持物品则用 `--from hand`。没有可用套装时，不会让未选装备的玩家空手开局。
3. 执行 `/game new td 攻坚训练场 16 2 10 120`。依次是人数上限、最小开局人数、开局倒计时、达到开局门槛后等待准备的时限。两个时间均为秒；双队模式的人数上限必须为偶数。
4. 手持木棍，依次右键选**集结区、红队出生点、蓝队出生点**。红蓝染料追加出生点，潜行右键删除附近点位；木斧两次右键框选同维度的战场边界；信标重设集结区；屏障撤销；绿宝石打开规则表单。所有点位记录维度和朝向。检查出生点可站立，房间和全局大厅隔开，尽量用围栏工具为整张地图划定保护区。
5. 执行 `/game save` 保存，也可用规则表单保存。`/game edit 攻坚训练场` 重新编辑，`/game cancel` 放弃，`/game remove 攻坚训练场` 删除。编辑会清退该房间的玩家，建议空房维护。

| 模式 | 额外设点 | 玩法 |
| --- | --- | --- |
| `td` 团队死斗 | 每队至少一个出生点 | 击杀敌人得分，到目标分或时间到结算 |
| `dom` 据点争夺 | 每队出生点；用目标工具设 A，潜行右键在 A/B/C 间切换 | 站在无敌人争夺的据点内占领，已占据点持续产分 |
| `snd` 爆破 | 每队出生点；用目标工具设包点 A，B 可选 | 攻守逐回合轮换，一回合一条命；在包点用 `/game objective` 安装或拆除，离开或被敌人争夺会中断 |
| `ffa` 个人死斗 | 用中立出生点工具添加点位，不设队伍 | 按个人击杀计分，人数上限可以是奇数 |

例如 `/game set 攻坚训练场 targetScore 30`、`/game set 攻坚训练场 friendlyFire false`；爆破模式中 `targetScore` 表示获胜所需的回合数。管理员可用 `/game force start 攻坚训练场` 或 `/game force stop 攻坚训练场`，强开仍须满足最低人数和配装条件，强停不计正式胜场或击杀点。

### 上架武器和配件

请在房间外操作。下例使用默认枪包中的 AK47：

| 操作 | 指令示例 |
| --- | --- |
| 手持枪上架为可改装成品 | `/game armory add primary rifle 成品枪 --preset --ammo tacz:762x39` |
| 手持枪上架为裸枪 | `/game armory add primary bare_rifle 裸枪 --bare --ammo tacz:762x39` |
| 手持瞄具上架 | `/game armory add attachment optic 瞄具 --slot scope` |
| 定价，示例需 10 击杀点 | `/game armory price bare_rifle 10` |
| 批量导入、下架 | 对准装物品的箱子用 `/game armory import-chest primary`；用 `/game armory remove bare_rifle` 下架 |
| 查看枪架与套装 | `/game armory list`、`/game kit list` |

原生枪械弹种、配件槽位和兼容关系优先使用服务端已加载、可读取的枪包声明。自定义改装只接受管理员已上架且与当前枪械兼容的配件，不接受客户端提交完整枪械 NBT。请使用经过试装的枪包；如果插件无法确认某个包格式、枪型或配件的兼容关系，改装入口会拒绝，而不是放宽白名单。可对成品枪使用 `--modifiable false` 禁止二次改造。

## 玩家：加入、配装与开局

- `/game list` 看房间；`/game go 攻坚训练场` 加入；`/game quit` 退出。集结区第 1 格指南针打开菜单，选队（个人死斗不需选队）、配置装备并准备。人数达到门槛且全员就绪即可开始倒计时；超时则为未选玩家补足队伍和默认套装，再开始同样的开局倒计时。
- `/game loadout` 打开配装中心。可以从裸枪配件装起，也可从可改装成品或管理员套装开始，最多保存五套方案。装备该方案后，能从枪包验证弹种和容量的枪会收到正确备弹，不覆盖套装物品。备弹默认散装；管理员可在配置中启用 `tacz.provideSpareAmmoInBoxes`，用 `tacz.defaultAmmoBoxLevel` 指定箱级（`0`、`1`、`2`）。已在战斗中时，复活期可用指南针切换下次出战配装。
- `/game points` 查询终身击杀点余额，`/game unlock <武器ID>` 解锁军械库武器。只有正式结束的比赛中的敌方击杀才能增加点数，同一把已解锁的武器不会重复收费。
- `/game ui auto|chest|form` 切换菜单。自动模式桌面优先箱子、移动端或主机优先表单；这不表示移动端、主机端已经能加载 TaCZ 原生模组。
- 插件在清包前写 SQLite 快照；正常离房、退出编辑及重连按对应场景恢复。背包、护甲、副手和基础状态会恢复；不承诺完整复原药水效果或经验条小数进度。恢复失败时请保留数据库、世界和原前置，交管理员排查，不要删除活动快照。

## 构建与验证

```powershell
xmake f -p windows -a x64 -m release -y
xmake build -y
pwsh -NoProfile -File tests/unit/run_unit_tests.ps1
```

需要 xmake、LLVM `clang-cl` 和 MSVC 工具链。主插件固定使用 LeviLamina 26.60.13 服务端 SDK；构建产物位于 `bin/GameMOD-Tacz/`。当前[构建版本](<version.json>)为 `26.60.13001`（SDK `26.60.13`、修订 `1`），不表示已经发布。技术细节见[技术设计](<docs/TECHNICAL_DESIGN.md>)，已经验证的版本和功能见[验收记录](<docs/VERIFICATION.md>)；可复现的联调步骤见 [Be.D.D. 测试说明](<tests/e2e/README.md>)。
