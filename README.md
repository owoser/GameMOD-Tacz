# GameMOD-Tacz

把 Minecraft 基岩版地图做成 TaCZ 团队死斗战场。**0.1.0 是测试版**，首期只开放红蓝团队死斗（`td`）。插件运行在 Windows x64 基岩版专用服务器上，依赖 LeviLamina、[HologramLib](https://ieckseyr.github.io/HologramLib/abi/levilamina/) 和 [TaCZ-Bedrock](https://github.com/MRUIAW/TACZ-Bedrock)。

## 安装

- 建议从联调组合开始：**BDS 1.26.60.6 + LeviLamina 26.60.13 + HologramLib 26.60.8 + TaCZ-Bedrock 1.2.0-beta.1 + UtilityRenderDistanceExpansion 1.1.0**。不保证所有 `26.60.*` 小版本均可混搭。
- 服务器安装以上前置。客户端按 TaCZ 的说明安装兼容的 TaCZ、前置和枪包；客户端不需要 GameMOD-Tacz。移动端和主机端的表单是界面适配，不代表这些客户端能加载 TaCZ 原生模组。
- 从 [GitHub Releases](https://github.com/owoser/GameMOD-Tacz/releases) 下载 Windows x64 安装包。将解压后的整个 `GameMOD-Tacz` 目录放到服务端 `mods/`，重启后用 `ll list` 和 `/game list` 确认。**先在测试服建房并备份存档，再上线。**

## 管理员：开第一间房

1. 站在希望玩家退房或结算后返回的位置，运行 `/game setlobby`。
2. 用管理员背包准备一套实际可用的枪、弹药和装备，清掉不打算配发的物品后运行 `/game kit create default 默认套装 --from inv --default`。也可对准装好装备的箱子，用 `--from chest`。开局必须有可用套装，否则房间会提示而不是让玩家空手开局。
3. 运行 `/game new td 攻坚训练场 16 2 10 120`。`16` 是人数上限（必须为不小于 2 的偶数），`2` 是最小开局人数，`10` 是开局倒计时，`120` 是人数达到门槛后等待准备的时限，单位均为秒。
4. 手持第 1 格木棍，依次右键选择**集结区、红队出生点、蓝队出生点**。想让复活分散，可用红、蓝染料增设出生点；用木斧框选可选的战场边界。点位保存维度和朝向；多个战场请留足间距，不要重叠。检查出生点可站立且不在掩体内。
5. 用 `/game save` 保存。用 `/game edit 攻坚训练场` 重新选点，`/game cancel` 放弃编辑，`/game remove 攻坚训练场` 删除。编辑已有房间会清退当前玩家，请在空房维护。

例如 `/game set 攻坚训练场 targetScore 30` 将目标改为 30 分，`/game set 攻坚训练场 friendlyFire false` 关闭友伤。管理员可用 `/game force start 攻坚训练场` 或 `/game force stop 攻坚训练场` 管理当局；强制开局仍须达到人数门槛并有可用配装。

### 上架武器和配件

请在房间外操作。下面以 TaCZ 默认枪包的 AK47 为例。其他枪请换成相应弹种：

| 操作 | 指令示例 |
| --- | --- |
| 手持成品枪上架 | `/game armory add primary rifle 成品枪 --preset --ammo tacz:762x39` |
| 手持枪上架为裸枪 | `/game armory add primary bare_rifle 裸枪 --bare --ammo tacz:762x39` |
| 手持瞄具上架 | `/game armory add attachment optic 瞄具 --slot scope` |
| 查看枪架和套装 | `/game armory list`、`/game kit list` |
| 批量导入、下架 | 对准装有物品的箱子运行 `/game armory import-chest primary`；用 `/game armory remove <ID>` 下架 |

上架枪械时先在 TaCZ 中确认弹种；`--bare` 保留枪型、移除原有配件。配件上架不等于已验证枪包中的兼容关系，开放自定义前请对实际枪与配件组合逐一试装。建议关闭 TaCZ 自身的破玻璃、爆炸破坏和点燃选项，并实测地图；不要只依赖 GameMOD 的区域保护。

## 玩家：加入与开局

- `/game list` 查看房间；`/game go 攻坚训练场` 加入；`/game quit` 退出。
- 在集结区使用第 1 格指南针，选择红队或蓝队、挑选套装或自定义配装，再点击准备。`/game ready` 可切换准备状态。达到人数门槛后全员就绪即可开始倒计时；等待超时则自动补齐队伍和配装，再走同一开局倒计时。人数掉回门槛以下不会开局。
- `/game loadout` 可打开配装菜单。可以从裸枪装配，也可以基于可改装的成品枪或预设配装二次调整。**TaCZ 原生 3D 改枪台尚未开放**，请用插件菜单。
- `/game ui auto|chest|form` 切换菜单模式。自动模式优先给桌面端箱子菜单、给移动端或主机表单；箱子界面不可用时可手动切表单。
- 插件在腾空背包前保存 SQLite 快照；正常退出和结算时恢复，断线或异常停服如留下快照则在重新登录时尝试恢复。快照会恢复背包、护甲与副手，不会完整还原药水效果和经验条进度。出现恢复失败提示时请保留数据库并联系管理员，不要删除快照。
- 本版不单独统计 TaCZ 爆头；击杀播报中的武器名取自攻击者当前持有的武器。

## 开发与验证

```powershell
xmake f -p windows -a x64 -m release -y
xmake build -y
pwsh -NoProfile -File tests/unit/run_unit_tests.ps1
```

需要 xmake、LLVM `clang-cl` 和 MSVC 工具链。默认使用 LeviLamina `26.60.10` SDK 编译；SDK 版本与联调时的 `26.60.13` 运行版本不同。构建产物在 `bin/GameMOD-Tacz/`。持久化数据在服务端 `mods/GameMOD-Tacz/` 下，更新 DLL 时请保留 `data/` 和 `config/`。

Be.D.D. + bedboo 测试应使用单独的回环服务器，不能指向生产服；测试会写入配置和数据、传送机器人并修改测试地图。见 [E2E 测试说明](<tests/e2e/README.md>)。测试版的实现以本指南为准；[技术设计](<docs/TECHNICAL_DESIGN.md>)也包含尚未交付的计划和 MCNAPI 缺符号处理规则。
