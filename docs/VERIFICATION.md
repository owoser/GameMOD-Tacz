# 基岩行动 (Bedrock Ops) 验收记录

## BedrockOps 26.60.14001-beta2-202612111000（当前全面更名版实机验收 · 2026-12-11）

本节记录全面更名为《基岩行动》（`BedrockOps`，主指令 `/bo`、停服 `/bostop`、16 件 `bedrockops:*` 功能物品、15 个 `bedrockops:*` 自定义网络包、`bedrockops_bp/rp` 包目录、BO 标志与 `BEDROCK OPS` 客户端品牌底栏）后的同构建双端归档、L0 单元测试与 Be.D.D. 隔离实机全量验收结论。

### 1. 双端构建、打包与散列核验
- **构建命令**：`pwsh -NoProfile -File scripts/build-release.ps1 -StampBuildTime`（实时时间戳 `202612111000`，客户端 `29.688 s`、服务端 `50.094 s`，0 错误）。
- **依赖矩阵**：BDS `1.26.60.6` · Windows 客户端 `1.26.60.05` · 官方 LeviLamina `26.60.14` · 官方 TaCZ-Bedrock `v1.2.0-beta.2` · StructGenPack `v1.3.0`（源码编入）· 官方 HologramLib `26.60.8` · URDE `1.1.0`。

  | 产物 | 大小 | 归档内容 | SHA-256 |
  | --- | ---: | --- | --- |
  | `BedrockOps-client-v26.60.14001-beta2-202612111000.mcmod` | 3,833,279 B | 根平铺，121 条目；`BedrockOps.dll`、`behavior_packs/bedrockops_bp/`、`resource_packs/bedrockops_rp/`（均含新 BO `pack_icon.png`）、75 枚客户端 PNG 图标；`manifest.version = "26.60.14001-beta2-202612111000"` | `fa81728d2dab1419e547132c4637fe9296e227925886cb951cf7fc8b47314545` |
  | `BedrockOps-server-v26.60.14001-beta2-202612111000.zip` | 10,857,525 B | 外层 `BedrockOps/`，46 条目；`BedrockOps.dll`、`behavior_packs/bedrockops_bp/`、`resource_packs/bedrockops_rp/`、`data/shop.json`；`manifest.version = "26.60.14001-beta2-202612111000"` | `d26ac974812d28b5d0f782a952356427b5fe07c4d5339f0ac82339ddf11d15c4` |

  两项归档与 `dist/SHA256SUMS.txt` **2/2 一致**。部署至隔离 Be.D.D. 环境前逐文件核对服务端 46/46、客户端 121/121 完全一致，并已清理两侧旧 `mods/GameMOD-Tacz/` 目录；已部署 DLL 实算 SHA-256：
  - 服务端 `BedrockOps.dll`：`666b789ae321b7c76e25d20cb240808a40d6f0076d3de61b321f91e8cdc0b32a`
  - 客户端 `BedrockOps.dll`：`4652955f1b0f85696118ac84a2e21bd31a2896e17ba0fec46b7a7628e95fc3a3`

### 2. L0 单元测试与语法核验
- **L0 单元测试**：`pwsh -NoProfile -File tests/unit/run_unit_tests.ps1` **49/49 通过，0 失败**（包含全部 16 件 `bedrockops:*` 功能物品校验及对旧 `gamemod:lobby_hub` 的明确拒绝）。
- **E2E 脚本语法**：17/17 `.mjs` 文件通过 `node --check`。

### 3. Be.D.D. 隔离双端全量实机验收（`00`–`08`）
- **环境与隔离**：服务端槽 `C:\Users\WLK-GAMES\AppData\Local\BeDD\servers\tacz-e2e\`，专用客户端克隆 `G:\LeviLauncher\BeDD-GameMOD-Tacz-tests\1.26.60.05-1\`（零改动日常实例 `G:\LeviLauncher\Instances\*`）；开启 `E2E_RUN=1`、`E2E_REAL_CLIENT=1` 与 `texturepack-required=true`。
- **总结果**：**9/9 规格、11/11 子测试全部通过（0 失败 / 0 跳过 / 0 取消）**，`05`（普通玩家）与 `07`（OP）均以真实 Windows 客户端实机跑通并输出 19 张 `1180×746` 截图（`05` 12 张、`07` 7 张）。
- **过程中记录并如实区分的三项非业务问题**：① `00` 首次遇到 Be.D.D. 冷启动 120s 超时，原样复测一次通过；② 干净的新服数据下触发了测试脚本 `05-real-client.test.mjs` 内重复声明 `const bds` 的词法绑定问题，仅修正测试绑定后通过（业务 DLL 零改动）；③ 干净新 `mods/BedrockOps/config/config.json` 默认 `arenaPool.baseY=64` 与测试世界地形重叠，`07` 正确拒绝非空编辑区，将隔离测试服配置恢复到历史校准值 `baseY=200` 后 `07`、`08` 一次通过。

  | 规格 | 耗时 | 通过 | 关键实测验证 |
  | --- | ---: | ---: | --- |
  | [00-smoke](<../tests/e2e/specs/00-smoke.test.mjs>) | 42.458 s | 1/1 | `bedrockops:*` 强制协议准入与握手打开原生 `PlayerHub` |
  | [01-room-setup](<../tests/e2e/specs/01-room-setup.test.mjs>) | 49.887 s | 1/1 | `/bo template`、SGPK 选点保存、`/bo create` 建房与房码密码校验 |
  | [02-state-machine](<../tests/e2e/specs/02-state-machine.test.mjs>) | 63.872 s | 1/1 | 准备倒计时、撤离确认取消、全队断线 0 秒判负 |
  | [03-ui-loadout](<../tests/e2e/specs/03-ui-loadout.test.mjs>) | 51.415 s | 1/1 | `/bo armory`、`/bo loadout`、`/bo shop`、`/bo supply` 与方案 A 权限 |
  | [04-tdm-combat](<../tests/e2e/specs/04-tdm-combat.test.mjs>) | 98.823 s | 1/1 | TDM 友伤隔离、计分、手动复活冷却、5 格活动区与待复活精简热栏 |
  | [05-real-client](<../tests/e2e/specs/05-real-client.test.mjs>) | 157.857 s | 1/1 | **真实客户端玩家**：AK 实弹（HP `20 → 11.054`）、RPG 侧爆（HP `20 → 3.970`、位移 `~0.32` 格、2 个表现包、玻璃完好）；目视确认 `BEDROCK OPS / COMPANION` 底栏、`bedrockops:*` 快捷栏图标与重新部署面板（12 张新截图） |
  | [06-objective-modes](<../tests/e2e/specs/06-objective-modes.test.mjs>) | 204.672 s | 3/3 | DOM 据点、SND 安拆包、FFA 个人计分与 HUD |
  | [07-op-full-workflow](<../tests/e2e/specs/07-op-full-workflow.test.mjs>) | 141.902 s | 1/1 | **真实客户端 OP**：`bedrockops_bp` / `bedrockops_rp` 自动挂载、`/bo admin` 六标签原生管理面板、在线模板编辑、军械分组与局内锁定（7 张新截图） |
  | [08-shutdown-recovery](<../tests/e2e/specs/08-shutdown-recovery.test.mjs>) | 80.251 s | 1/1 | `/bostop --force` 账本留存、重启自动清槽与普通 `/bostop` 优雅停服 |

- **停服清场复核**：测试结束后确认无残留 BDS / 客户端进程，`slot_ledger.json` 全部 16 槽位为空。

## GameMOD-Tacz 26.60.14001-beta2-202612102141（更名前历史基线 · 2026-12-10）

本节记录更名前的 `26.60.14001-beta2-202612102141`（由 `scripts/build-release.ps1 -StampBuildTime` 按实时构建时间打包，`beta2` 代表基于 TaCZ `beta.2`）的双端归档及当轮（R7 · UI/UX 全面升级）同构建 Be.D.D. 实机验收。下文中的旧命令、包名、路径和散列均保留为历史证据。`00`–`08` 共 **9/9 规格、11/11 子测试全部通过（0 失败 / 0 跳过）**；`05`（普通玩家）与 `07`（OP）均以真实 Windows 客户端运行，19 张 `1180×746` 原生界面截图全部目视复核通过。

### 1. 工具链、双端构建与打包校验
- **依赖矩阵**：BDS `1.26.60.6` · Windows 客户端 `1.26.60.05` · 官方 LeviLamina `26.60.14`（含已合入的 `LiteLDev/mcapi-requests#393` `Actor::$lerpMotion`）· 官方 TaCZ-Bedrock `v1.2.0-beta.2`（硬依赖，严格隔离在服务端 [TaczGateway](<../src/integration/TaczGateway.cpp>) 与客户端 [ClientTaczGateway](<../src-client/integration/ClientTaczGateway.cpp>) 防腐层内）· 官方 StructGenPack `v1.3.0`（纯 MIT 源码随主工程 C++23 `/MD` 编译）· 官方 HologramLib `26.60.8`。
- **双端重新打包**：使用 [双端发布脚本](<../scripts/build-release.ps1>)（`-StampBuildTime`）读取本地实时时间 `202612102141` 完成版本校验、构建与打包，客户端构建 `27.484 s`、服务端构建 `33.75 s`，0 错误；部署至隔离环境时逐文件校验服务端 46/46、客户端 121/121 文件 100% 一致。

  | 产物 | 大小 | 归档内容 | SHA-256 |
  | --- | ---: | --- | --- |
  | [GameMOD-Tacz-client-v26.60.14001-beta2-202612102141.mcmod](<../dist/GameMOD-Tacz-client-v26.60.14001-beta2-202612102141.mcmod>) | 10,289,782 B | 根平铺，121 条目；行为包 18 文件、资源包 22 文件、75 枚客户端 PNG 图标；`manifest.version = "26.60.14001-beta2-202612102141"` | `f669f1a7db20c9113b5e805852f6d6f9d053987adba1c10b2752490579e4d138` |
  | [GameMOD-Tacz-server-v26.60.14001-beta2-202612102141.zip](<../dist/GameMOD-Tacz-server-v26.60.14001-beta2-202612102141.zip>) | 12,097,697 B | 外层 `GameMOD-Tacz/`，46 条目；行为包 18 文件、资源包 22 文件；`manifest.version = "26.60.14001-beta2-202612102141"` | `c15e6b254d87609ca2129ce115cde09572c78d4e7e6d1a8abcbc3c696dbcff23` |

  两项实算 SHA-256 与当时归档附带的 `SHA256SUMS.txt` **2/2 一致**。已部署 DLL 实算 SHA-256：服务端 `9d8463204f69bc848a5d856505c1adbadef96281bce1bd060bfb013b137ae5c7`、客户端 `be2f9375511c21b255d4120a62664d3e3d79d1b8b6f8ac007614566bd6ddb0dc`。双端包内路径为 `behavior_packs/gamemod_bp/` 与 `resource_packs/gamemod_rp/`；服务端保留归档外层，客户端根平铺供 LeviLauncher 与 `lip` 直接导入。
- **遗留代码清理**：彻底删除旧 `src/ui/*`（12 文件 / -4,938L）、`src/hud/HudService.*`（2 文件 / -354L）、`src/storage/PlayerSnapshotStore.*`（2 文件 / -423L）、`src/armory/GunsmithSandbox.*`（2 文件 / -1,013L）以及退役私有策略占位文件 `src/integration/Tacz{Combat,Runtime}Policy.*`（4 文件），累计净减 22 个遗留文件。

### 2. L0 单元测试与资源校验
- **本轮 L0**：[单元测试脚本](<../tests/unit/run_unit_tests.ps1>) **49/49 通过，0 失败**（退出码 0）。从 47 增至 49，本轮（R7）新增 2 组：
  - `tacz_pack_gun_type_is_normalized`：枪包 `index/guns/*.json` 的 `type` 经去空白与 ASCII 小写规范化写入 `Gun::gunType`，`isPistol` 与之保持一致。
  - `respawn_waiting_hotbar_layout`：待复活热栏仅包含槽 5 配装板、槽 7 房主控制台（仅房主）与槽 8 撤离信标，槽 4 阵营徽章与槽 6 就绪开关不发放。
  - 保留既有 47 项（含 R6 新增的 `slot_pool_retires_only_matching_idle_caches`、`empty_team_forfeit_json_default_and_override`、`armory_access_requires_listing_or_ownership`、`factory_oem_display_name_deduplicates_prefix` 以及 R5/P2/P3/P5 与核心单测）。
- 更名前行为包 `gamemod_bp` 与资源包 `gamemod_rp` 的最低引擎版本均为 `1.21.80`；16 件 `gamemod:*` 物品使用 `format_version: 1.21.80`，统一包含 `use_modifiers`、`interact_button`、`food`，不配置 `use_animation`。两包均含 `pack_icon.png`；依赖仅保留 BP → RP，移除了循环依赖。
- BDS 自动挂载 `mods/GameMOD-Tacz/{behavior_packs,resource_packs}/`，无需手动复制到世界包目录或编辑 `world_*_packs.json`。本轮测试服务器启用 `texturepack-required=true`，真实客户端接收了图标资源包。

### 3. CALL 真实导出地图（`mxd4p1e725.sgpk`「攻坚训练场2023」）兼容性与性能实测
- 使用仓库真实 `third_party/sgpk/`（v1.3.0）与 `src/arena/SgpkTemplateCodec.cpp`、`SlotPool.cpp` 对 CALL 导出的真实地图（31,753 B，SHA-256 `f0b9fe0e...`，`235×80×323`，6,072,400 格，285 调色板，343,703 非空气方块，202 个 BlockEntity，自动索引 6 个原版容器）执行 10 次冷解码与 10,000 次缓存命中测试：
  - **10/10 0 错误**，逐格核对 343,703 个非空气方块坐标与调色板 ID 100% 一致；
  - 48 个 64³ 宏块中保留 25 个、**剔除 23 个全空气宏块（47.9%）**；
  - 冷解码 `loadAndCompileBuildPlan`：最小 / 中位 / 最大 **14.70 / 16.21 / 19.89 ms**；
  - `TemplatePlanCache::getOrLoad` 命中：中位 **327.3 µs**；
  - 真实 `SlotPool` 分配满 16 槽：默认步长 1,112 格（最小边界净距 **789 格 ≥ 600**），距大厅最近水平距离 **4,242.64 格 ≥ 3,000**。

### 4. `26.60.14001-beta2-202612102141` Be.D.D. 全量实机验收（R7）
- **隔离环境**：
  - 服务端槽位 `C:\Users\WLK-GAMES\AppData\Local\BeDD\servers\tacz-e2e\`：BDS `1.26.60.6` + 官方 LeviLamina `26.60.14` + 官方 TaCZ `1.2.0-beta.2` + 官方 HologramLib `26.60.8` + URDE `1.1.0` + `BeDD-server 0.4.0` + `GameMOD-Tacz 26.60.14001-beta2-202612102141`（加载 `gamemod_bp` + `gamemod_rp`、`texturepack-required=true`）；
  - 专用客户端克隆 `G:\LeviLauncher\BeDD-GameMOD-Tacz-tests\1.26.60.05-1\`：Bedrock `1.26.60.05` + 官方 LeviLamina `26.60.14` + `bedrock_runtime_data v26.60.5-client.22` + 官方 TaCZ `1.2.0-beta.2`（含原厂 `tacz_default_gun`）+ URDE `1.1.0` + `BeDD 0.4.0`（`Remote` 模式）+ `GameMOD-Tacz 26.60.14001-beta2-202612102141`（不改动日常实例 `G:\LeviLauncher\Instances\*`）。
- **同构建串行结果**：`E2E_RUN=1`、`E2E_REAL_CLIENT=1`，全部 17 个 `.mjs` 通过 `node --check`；**9/9 规格、11/11 子测试全部通过，0 失败 / 0 跳过**（首跑 `01` Be.D.D. 启动时序与 `05` 夹具测试脚本修正后复验全绿，业务代码零改动）。

  | 规格 | 耗时 | 通过 | 核心验收项（含 R7 六项 UI/UX 回归） |
  | --- | ---: | ---: | --- |
  | [00-smoke](<../tests/e2e/specs/00-smoke.test.mjs>) | 36.647 s | 1/1 | 强准入拒绝无配套客户端或协议不匹配的连接；匹配握手后打开原生 `PlayerHub`。 |
  | [01-room-setup](<../tests/e2e/specs/01-room-setup.test.mjs>) | 55.535 s | 1/1 | 建房进度推送、未完工房间隔离、SGPK 精确选点、房码密码校验、1 真人 + AI 强开及退房清槽。 |
  | [02-state-machine](<../tests/e2e/specs/02-state-machine.test.mjs>) | 73.141 s | 1/1 | 准备/倒计时、撤离确认取消、断线对账、一方全员断线 0 秒触发 `MatchEnd` 与精确原因。 |
  | [03-ui-loadout](<../tests/e2e/specs/03-ui-loadout.test.mjs>) | 55.786 s | 1/1 | 未上架配件隐藏拒用、免费/已购放行、OEM 命名去重；**R7 新增**：验证 `GunsmithSync.weapons[]` 权威下发 `weaponType=rifle`。 |
  | [04-tdm-combat](<../tests/e2e/specs/04-tdm-combat.test.mjs>) | 100.922 s | 1/1 | TDM 友伤隔离、计分、手动复活冷却与 5 格等待区；**R7 新增**：待复活热栏保留槽 5 配装板与槽 8 撤离信标，无槽 4 阵营徽章与槽 6 就绪开关（`/damage` 不替代 `05` 实弹）。 |
  | [05-real-client](<../tests/e2e/specs/05-real-client.test.mjs>) | 157.416 s | 1/1 | **真实 Windows 普通玩家**：AK 实弹（HP `20 → 11.054`）、RPG 侧方爆炸（HP `20 → 4.700`、位移 `~0.30` 格、2 个爆炸表现包、禁炸玻璃完好）；**R7 新增实机交互与截图**：独立阵营选择页（左红右蓝 VS 点选+确认）、双栏候场备战室、房主控制台 Bot 灰态锁定、枪匠台武器分组、不可关闭的极简部署复活页（12 张新截图）。 |
  | [06-objective-modes](<../tests/e2e/specs/06-objective-modes.test.mjs>) | 216.733 s | 3/3 | DOM 争夺/占点/HUD；SND 安包/取消/拆包/HUD；FFA 个人排名 HUD。 |
  | [07-op-full-workflow](<../tests/e2e/specs/07-op-full-workflow.test.mjs>) | 152.216 s | 1/1 | **真实 Windows OP 客户端**：在线模板编辑与 `IdleCached` 删除、同连接 `Adventure → Creative`；**R7 新增**：`AdminSnapshot.armory[]` 四字段、10 类 TaCZ 筛选与搜索、已上架 AK「编辑商品」直达表单与未上架 RPG「上架商城」同屏、局内拒绝 `/game shop` / `/game supply` 与玩家中心终端（7 张管理端截图）。 |
  | [08-shutdown-recovery](<../tests/e2e/specs/08-shutdown-recovery.test.mjs>) | 91.757 s | 1/1 | 强退保留恢复账本、重启自动清理遗留槽位并对账玩家、优雅停服清槽。 |

- **`05` 与 `07` 真实客户端 19 张截图目视复核**：6 张核心新界面截图（`native-team-picker`、`native-waiting`、`native-deploy-respawn`、`native-host-console`、`native-gunsmith-weapons`、`native-admin-tab-armory`）及 13 张既有界面截图全部于 `1180×746` 目视审核通过，文字清晰无重叠、贴图与徽章准确。注：`05` 断言覆盖检视进入与退出，未单独断言真实 `Z` 键换件自动保存。
- **测后清场核查**：`BeDD ps` 返回 `[]`，`tacz-e2e` 为 `running=false, pid=null`，Windows 无残留 BDS 或 `Minecraft.Windows` 进程。

- **双端重构早期实机验收中发现并修复的缺陷**（保留供回归定位）：
  1. `src/room/Room.cpp`：`playerLocation` 由 `getPosition()`（含 +1.62 眼高偏移）改为 `getFeetPos()`，修正选点/集结点/出生点 Y 轴整体偏高；
  2. `src/arena/MapTaskQueue.cpp`：`makeBounds` 改为 `ChunkPos` 扁平区块坐标（`y=0`），修复 `TickingAreasManager::addTransientScopedArea` 传方块坐标导致动态铺图超时；
  3. `src/command/GameCommand.cpp`：为 `/game join`、`/game go`、`/game spectate` 新增 `int` 参数重载，兼容基岩版命令解析器将无引号 6 位纯数字房码识别为整数；
  4. `src/combat/CombatEngine.cpp`：`resolveDamageActors` 统一兼容 `ActorDamageByChildActorSource` 的实体/子实体双向映射；
  5. `src-client/ui/ClientUiHost.cpp`：`gameScene()` 白名单补入 Bedrock `1.26.60` 局内常驻场景 `in_game_play_screen` 与 `hud_crosshair_screen`，修复真实客户端局内不渲染原生 UI/HUD；
  6. `src-client/ui/ClientUiHost.cpp`：新增 `ClientInstance::$grabMouse` 原生 Hook，阻止基岩版 `hud_screen` 在模态终端打开期间每帧抢回鼠标锁定；
  7. `src-client/ui/ClientUiHost.cpp`：将原生终端 `MouseInputEvent` / `KeyInputEvent` 监听器优先级提升至 `EventPriority::High`，确保手持 TaCZ 枪械打开终端点击按钮时优先拦截输入、不误触发开火。

### 5. 验收范围与历史记录

- R5 历史基线（2026-12-09，L0 43/43，含 `07` 真客户端 7 张管理面板截图）保留于 `build/logs/acceptance-beta1-r5-*` 及 `build/logs/acceptance-beta1-phase2-*`，仅供历史对照，不与 R6 或 R7 的测试统计混算。

### 6. 预发布修复与新增功能

- **R6 联机与权限稳定性修复（2026-12-10）**：
  - 修复房主离房后无人热缓存槽（`IdleCached`）导致模板持续显示「使用中」且无法编辑/删除的问题：统一 `RoomManager::templateInUse` 口径排除无人 `IdleCached`；`/game template delete` 与管理面板统一经 `RoomManager::deleteTemplate` 自动清理匹配热缓存槽并失效 SGPK 缓存；房间/槽位状态变化每 tick 合并推送刷新在线 OP 管理面板；无参战真人且无观战者的 `Ending` 房间在同步结算完成后立即回收。
  - 修复待复活等待区每 0.5 秒超过 `1.5` 格即强行拉回的问题：改为锁定集结点 **`5.0` 格范围**（另含跨维与越出地图边界拉回）。
  - 修复重启服后 OP 以冒险模式进入再切创造模式无法破坏方块的问题：通过 LL `26.60.14` 公开 `LayeredAbilities` 能力接口清理非 `Base` 残留并单次同步双包，对非房间内 OP 切入创造时即时调用 `PlayerStateReconciler::restoreCreativeCapabilities`，无需退服重登。
  - 修复多人联机一方全员掉线/退出未即时结算及播报模糊问题：`emptyTeamForfeitSec` 默认改为 `0`（0 秒立即结算，兼容单人 AI 练习房及显式正数配置），开局双方均有真人时任一方真人全离场立即结算；聊天播报与客户端 `MatchEnd` HUD 卡片清晰拆分展示胜方标题与精确原因（`HudMatchStatePacket` 线协议向后兼容）。
  - 修复未上架商城的军械库配件/武器可被所有玩家免费装备的问题：改为严格“先上架才开放”闭环，改枪台直接隐藏未上架且未拥有的普通军械（方案 A），拦截保存、3D 检视发放与自定义配装出战，同时保留原厂虚拟件、管理员预设、商城免费无前置上架与已购后下架所有权；修复原厂虚拟配件名重复拼接 `原厂原厂` / `Factory Factory`；改枪台未解锁价格按钮改用 `productEntity` + `armoryId` 精准直达购买确认弹窗。

- 大厅功能物品后移到槽 5–8，等待区后移到槽 4–8，保留前排供 3D 检视及玩家物品使用。
- 建房时显示实时进度，未完工房间不出现在公开列表；完工后自动传送房主进入等待区。
- 商城为受支持的 TaCZ 商品自动补齐缺失的军械库模板，购买后枪匠台立即识别。3D 检视使用临时空弹匣枪，允许改装的武器可用 TaCZ 原生 `Z` 键换件，由服务端审核后自动保存；退出时清除临时物品。
- 管理员可启停模板维护、或将模板铺到距大厅 1,000 格的独立编辑区在线修改。覆盖保存后淘汰旧热复用缓存，已运行房间不受影响。

- 修复大厅创造模式 OP 无法建造或破坏、重登被重置的问题，并解除 OP 大厅与选点工具的槽位锁定；保留对非 OP 的保护。在线 `op` / `deop` 每 20 tick 检查一次，支持不重连更新权限与大厅终端。
- 选点由精确点击坐标或视线射线命中的方块确定；创造模式左键可锁定角点 A，右键锁定 B。新增 3D 角点和包围框预览。
- 修复功能物品显示白纸图标、空中右键未触发的问题：移除 RP 循环依赖、升级至 `1.21.80` 物品组件并由 LeviLamina 自动挂载行为包/资源包。
- 修复原生客户端界面由 `ESC` / `×` 关闭后重新打开的循环和非全屏光标偏移；改善非全屏字体、图标的清晰度和紧凑布局，修复枪匠台反馈被旧商城购买记录遮挡。
- 修复 `WhitelistAuditor` 和 `SaveLoadout` 拒绝可信模板自带 `VirtualOemAttachment`（NBT `ByteTag` `1b`）的问题。只保留服务端可信模板中同槽、同 ID 的原厂配件；其他配件的白名单与枪包校验不变。
- 新增 `ScreenKind::AdminPanel` 六标签原生面板与服务端 Bedrock 管理表单。通过 `/game admin`、`/game admin form` 或大厅 OP 槽位 8 的 `gamemod:admin_panel` 进入；配置、模板、军械库、商城、套装和房间操作仍由服务端鉴权。
- 参战总人数至少为 2；16 人房可以由 1 真人 + 1～15 个 AI 开局。房主设置保存后立即返回反馈，等待区、房主面板和公开房间列表同步刷新。
- 公开房显示 `#房间码`；加入或观战均校验密码，不再因使用房间码而跳过。修复原生输入框退格双删。
- 枪匠台与商城支持全彩 TaCZ 贴图和枪包中文名称；军械自动分类兼容手动选择，管理员可切换主/副类别。

### 7. 已知边界与上游依赖说明
- **观战挡弹边界说明**：`SpectateManager` 已实现 `Adventure + NoClip + 0×0` 碰撞箱 + HologramLib `IViewOverride` 定向隐身 + 跟随视角偏移（目标眼位上 0.7、后 2.5 格）+ `CombatEngine::onGunHurtPre` 观战零伤取消；经源码审阅，TaCZ-Bedrock 弹道命中盒会按站立高度与速度扩展候选 AABB，极端贴脸角度下的穿透表现受 TaCZ 自身射线盒约束。
- **上游 Feature Request**：[MRUIAW/TACZ-Bedrock#5](https://github.com/MRUIAW/TACZ-Bedrock/issues/5) 维持待定（`beta.3+`），当前客户端枪匠台通过 [ClientTaczGateway](<../src-client/integration/ClientTaczGateway.cpp>) 隔离 `computeGunSnapshot` 并附本地枪包 JSON 算术求值回退，手持 3D 检视直接读取 `IGunOperator::getCacheProperty()` 完整含后坐力属性。

## GameMOD-Tacz 26.60.13001（历史构建，未发布）

- Windows x64 构建使用官方 LeviLamina **26.60.13 服务端 SDK**；打包清单版本 `26.60.13001`（修订 1）。编译、链接成功，未遇到必需的 MCNAPI 缺符号；23 项 L0 单测通过。
- 在 BDS 1.26.60.6、LeviLamina 26.60.13、官方 HologramLib 26.60.8、官方 TaCZ beta.1、Windows 客户端 1.26.60.05 的隔离环境中，`03`、`05`、`08` 的 **6 项用例通过，无跳过**。确认箱子和表单、军械库与真实开火；真实客户端看见 AK47 的只读摘要，关闭后玩家背包与来源箱原始物品不变。预览不承诺完整 TaCZ NBT 透传，也未测试自定义客户端行为。
- TaCZ `dev` 仅静态审核，未部署、未链接 SDK；不包含旧私有版本才提供的原生 3D 沙盒及权威爆头。详见 [TaCZ 接入说明](<../compat/tacz/README.md>)。

## GameMOD-Tacz 1.0.0（历史发布）

以下记录只适用于 GameMOD-Tacz 1.0.0 的历史发布包及当时配套的替换 DLL，不是当前官方依赖路线的验证结论。BedrockOps 使用官方 HologramLib 和 TaCZ，私有兼容版已退役。

### 已覆盖的环境

| 组件 | 版本 |
| --- | --- |
| 系统与架构 | Windows x64 |
| 服务端 | BDS 1.26.60.6、LeviLamina 26.60.13 |
| 真实客户端 | Minecraft 基岩版 1.26.60.05、LeviLamina 26.60.13 |
| 前置 | HologramLib 26.60.8、TaCZ-Bedrock 1.2.0-beta.1、UtilityRenderDistanceExpansion 1.1.0 |
| 客户端与服务器驱动 | Be.D.D. 0.4.0；多人用例使用回环 NetherNet 和 bedboo |
| GameMOD 构建 | clang-cl、C++23、LeviLamina 26.60.10 SDK；兼容版 TaCZ 以其上游锁定的 26.60.12 SDK 构建 |

安装与测试方法分别见[使用说明](<../README.md>)和[Be.D.D. 测试说明](<../tests/e2e/README.md>)。真实客户端测试在专用客户端克隆上执行，不修改日常使用的游戏实例。发布页的 `SHA256SUMS.txt` 校验下载压缩包；下表是联调 DLL 本身的 SHA-256。

| 二进制 | SHA-256 |
| --- | --- |
| GameMOD-Tacz DLL | `428D8B75475ED0D6986CB938986A532337EE40D5F7EDBC0EBAB2506B17EA99B8` |
| TaCZ 兼容服务端 DLL | `B02D8A6CFE9052534EB085179D4DDB2737F4BA69A6B87E14E71AF79D2A2C648F` |
| TaCZ 兼容客户端 DLL | `D146E1F73E2F63437D34AA3333D49A908C243B664C49CCFD2652D302B8AFC423` |
| HologramLib 兼容 DLL | `25C60639F4FA070440585070F1BC6B295B64F798FF7F839EE48F9FDCA69ACA66` |

### 用例与验收证据

| 范围 | 验收证据 |
| --- | --- |
| L0：配置、点位、四种模式规则、持久化 | 23 个单元用例通过；包含 UTF-8 JSON、SQLite 历史迁移、击杀点原子解锁、枪包重复键的保守处理和跨维度出生点评分。 |
| 00–03：启动、建房、房间状态与菜单 | BDS 正常加载前置；实际执行设点和保存、跨维度记录、规则修改、退房、两人等候超时、断线快照恢复、表单和箱子菜单协议、原生 TaCZ 物品入库。 |
| 04：团队死斗 | 两个客户端验证友伤、击杀计分、复活、胜负及退房。验证原生 AK 与有限容量的备弹箱实际到玩家背包；该用例以 `/damage` 驱动战斗事件，不拿它代替真实弹道。 |
| 05：真实客户端开火 | 真客户端打开并操作表单，通过 TaCZ 的瞄准和攻击输入消耗弹药。出生保护期间实际命中不掉血、不点燃；时限结束后同枪命中降低生命值并点燃；真实头部击中在 SQLite 记录一次爆头击杀。 |
| 06：其余三种模式 | DOM 占点、争夺与产分，跨维度相同坐标不算占点；SND 安装、拆除与回合胜负；FFA 没有队伍按钮、个人结算、击杀点解锁且不重复收费。 |
| 07：原生 3D 改枪 | 真客户端以 TaCZ 3D 改枪界面安装真实 ACOG 并保存；下一会话卸下后取消，保留已保存方案。沙盒断线留下活动快照；完整重启测试客户端并登录，逐槽核对恢复并确认活动快照清除。 |
| 08：实物只读预览 | 非 OP 的真实客户端在实际箱子交互距离外打开原生预览箱。将收到的 TaCZ AK47 物品类型、数量和完整 NBT 与实物逐项比较；关闭后玩家背包和源箱库存不变。本用例验证查看和关闭路径，不声称覆盖所有自定义客户端的库存操作。 |

构建没有发现必需且未导出的 MCNAPI 符号，因此本次没有向上游提交符号请求。

### 当时的部署边界

- 原生 3D 改枪、爆头和命中前保护按[匹配的 TaCZ 服务端与客户端](<../compat/tacz/README.md>)验收，不兼容的能力不会靠配置强制打开。实际枪械和配件用例基于默认枪包；不要推断第三方枪包或其他加载器版本自动兼容。
- 基准是真实 Windows 客户端和回环测试世界；不以表单路由测试宣称 Android、iOS、主机支持 TaCZ，也不做公网负载或任意其他插件的热卸载保证。
