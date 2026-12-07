# GameMOD-Tacz

面向 **Minecraft 基岩版（LeviLamina）+ [TaCZ-Bedrock](https://github.com/MRUIAW/TACZ-Bedrock)** 的**专用枪战竞技小游戏双端模组**。支持团队死斗（`td`）、据点争夺（`dom`）、爆破（`snd`）、个人死斗（`ffa`）、地图模板动态开房、内置 `SimulatedPlayer` AI 假人、房间观战、可视化枪匠改枪、商城与物资中心，以及专属 FPS HUD。

> **架构定位与强准入说明**：
> - **专用枪战小游戏服**：专为独立枪战竞技服务器设计，不再兼容原版生存服/混合服背包托管；玩家进出房间、结算或停服崩溃重启后均清空临时物品并统一回到全局大厅。
> - **双端配套安装（强准入，无箱子/表单回退）**：`GameMOD-Tacz` 采用 **Windows x64 专用服务端 + Windows 配套客户端** 协同架构。客户端必须安装匹配的 **TaCZ-Bedrock + 枪包 + 配套客户端模组**（`Optional = false` 强准入校验）；所有玩家界面（玩家中心、房间大厅、选队、枪匠改枪台、商城、物资中心、FPS HUD、Kill Feed、Tab 战绩板与 Ping 显示）全部由配套客户端原生渲染，**全面废弃箱子 UI 与表单 UI**。
> - **当前代码进度**：仓库中已编译并完成实机验证的是前期服务端核心基线（实测范围见[验收记录](docs/VERIFICATION.md)）；双端客户端底座、模板动态开房、内置假人、观战与专属物品体系均已完成详细设计定稿与美术素材归档（见[技术设计文档](docs/TECHNICAL_DESIGN.md)），正按里程碑推进重构落地。

---

## 核心特性一览

| 模块 | 核心设计（定稿规范） |
| --- | --- |
| **地图模板动态开房** | 彻底替代静态常驻房间。外部地图/建筑导入交由服主自由选择第三方建筑工具（推荐 `CALL` 等）摆放到世界，GameMOD 仅负责框选保存相对坐标地图模板（基于 [Cascatelle/StructGenPack](https://github.com/Cascatelle/StructGenPack) **`v1.3.0` 源码接入**、纯 MIT 协议、高压缩 `.sgpk` + `.json`）与动态房间全生命周期；玩家随时选图排队建房，由固定槽位网格池自动分配（默认生成在**距大厅 `3000` 格开外**，且两房净距 **`≥ 600` 格**，严格大于 URDE 512 格上限）。后台工作线程经 `sgpk::Reader` 解码并跳过空气，主线程按 **64×64 宏块滚动租约 + 毫秒时间片微批**写块（3-Pass 含水层与延迟方块实体、容器拆除先逐槽清空防掉落，MSPT 自适应降速硬保 20 TPS）。支持**同图热复用缓存（默认，3~5 分钟秒开 + 脏块精准还原）**与**立刻拆除**双策略。 |
| **6 位房间码与房主控制** | 每个动态房间生成唯一 **6 位纯数字房间码**，无论房间是否设密均可凭码免密直入（私密 AI 练枪房除外）。房主可配置密码、访问权限、模式、AI 假人数量与难度（支持 1v5 等非对称练枪）、爆炸破坏与碎玻璃独立开关（严格受管理员模板上限约束）。 |
| **房间观战系统** | 房主建房及局内可随时开关「允许观战 / 禁止观战」，房间大厅实时展示观战状态并提供 **「加入战斗」 / 「观看对局」** 双按钮。开启观战时**无视房间密码与满员状态**直入观看；观战者保持 `Adventure` 完整物品栏（槽 8 保留撤离信标）、飞行穿墙无碰撞、折叠碰撞箱绝不挡 TaCZ 子弹，并通过 HologramLib `IViewOverride` 实现**参战者不可见、观战者互相可见**。 |
| **内置 AI 假人补位** | 基于 BDS 原生 `SimulatedPlayer` 与 `TaCZ 1.2.0-beta.2+` 官方 `IGunOperator` 内置轻量 `BotManager`，零第三方假人插件依赖。支持手动投放、自动补位、真人中途加入优先顶替退出，以及从管理员预设套装池随机抽装；单人/私密 AI 练枪房**不计入全服战绩榜与经济奖励**。 |
| **16 件专属功能物品** | 全面弃用原版替代物品，采用定稿 **套装 A（战术军工像素风，32×32）** 专属 `gamemod:*` 物品（见 [manifest.json](resources/items/manifest.json) 与 [定稿预览图](resources/items/preview_set_a_final.png)）。全员禁创造破坏、锁槽不可丢弃、状态切换幂等重发防重复；对局内全员**槽 8 保留撤离信标（二次确认防误触）**，房主**槽 7 保留房主控制台**。 |
| **可视化枪匠 / 商城 / 物资中心** | 配套客户端三栏 COD 风格枪匠台（6 大配件槽自由装配 + TaCZ 官方 SDK 实时属性条 + 受保护大厅手持 3D 检视），服务端 `WhitelistAuditor` 100% 权威校验 + `AttachmentLock` 锁枪防绕过；内置击杀点与竞技币双币种商城与物资中心，所有交易走 SQLite 原子事务与审计流水。 |
| **优雅停服与崩服自愈** | 拦截原生 `stop` 控制台指令并提供 `/gamestop`：拒绝新连接 → 销毁 Bot → 优雅踢出全员 → 0 玩家高速模式清空全部动态/缓存地图 → 落盘退出 BDS；硬崩重启由 `slot_ledger.json` 自动后台清理烂尾槽位，玩家重启首次重连一律清空残留物品并传送回全局大厅。 |
| **中文指令注释与 `i18n`** | 所有指令注册均提供中文注释（自动补全可见），服务端走 `ll::i18n::I18n`（`zh_CN` / `en_US`），专属物品与客户端界面走双端本地化资源表。 |

---

## 环境要求与专服部署建议

### 目标版本矩阵

| 组件 | 目标版本 | 安装侧 | 说明 |
| --- | --- | --- | --- |
| **Minecraft BDS / 客户端** | 服务端 `1.26.60.6` · Windows 客户端 `1.26.60.05` | 服务端 + 客户端 | 不要混搭 `26.60.*` 补丁版本 |
| **LeviLamina** | **`>=26.60.14 <26.61.0`**（含已合入的 `mcapi-requests#393`；见 [lip.toml](lip.toml)） | 服务端 + 客户端 | 服务端与客户端分别按对应 `target_type` 构建（待 `26.60.14` 发版后同步切换 SDK） |
| **HologramLib** | 官方 [26.60.8](https://ieckseyr.github.io/HologramLib/abi/levilamina/) | 服务端 | 用于 OP 选点 3D 可视化、复活隐身、观战定向隐身（`IViewOverride`）与受击表现；不用于箱子/侧边栏 UI |
| **TaCZ-Bedrock** | 官方 **[>=1.2.0-beta.2 <2.0.0](https://github.com/MRUIAW/TACZ-Bedrock/releases/tag/v1.2.0-beta.2)** | 服务端 + 客户端 | 含正式 C++ API SDK（`tacz::api`）；需双端同步一致的枪包，不维护私有 TaCZ 分支 |
| **URDE** | `1.1.0`（`>=1.1.0 <2.0.0`） | 服务端 + 客户端 | TaCZ-Bedrock 官方前置（支持最高 512 格远距实体渲染/同步且不拉高 `tick-distance`） |
| **StructGenPack (`SGPK`)** | **`v1.3.0`**（纯 MIT 协议，**源码接入**） | 服务端（源码编入） | 零 BDS 依赖的高性能 `.sgpk` 结构编解码库（[Cascatelle/StructGenPack](https://github.com/Cascatelle/StructGenPack)），与主工程 C++23 统一编译 |
| **GameMOD-Tacz** | 服务端 + 配套客户端（同仓同步版本） | **服务端 + 客户端（强制）** | 客户端强制准入，不提供无客户端回退 |

### 部署与运维注意事项

- **专服存档与性能强烈推荐（由服主自行配置，插件不自动修改世界生成器）**：
  - 强烈建议使用**虚空超平坦存档**（仅保留全局大厅岛屿，其余为空地），以获得最快的动态地图生成/清理速度与最小的 LevelDB 存档体积；
  - 建议在专服关闭原版生物自然生成（`/gamerule domobspawning false`）、**火焰蔓延（`/gamerule dofiretick false`）**、天气变化与日夜循环，避免实体与火焰扩散干扰对局或拉低 TPS；
  - **模拟距离与远距狙击最优配置**：在 `server.properties` 中保持 **`tick-distance = 4`（最低 CPU 损耗）** 与 `view-distance = 12~16`（覆盖单张地图跨度）；配合双端官方 `URDE`（最高 512 格实体同步与渲染）及动态房间 `≥ 600` 格边界净距，既可低开销远距狙击，又能彻底隔绝相邻房间的实体包泄漏。
- **安装与更新**：
  - 仓库已提供 `lip` format 4 清单 [lip.toml](lip.toml)（锁定双端依赖 `LeviLamina >=26.60.14 <26.61.0`、`TACZ-Bedrock >=1.2.0-beta.2 <2.0.0`）；服务端另需安装官方 `HologramLib 26.60.8+`（`lip install github.com/Ieckseyr/HologramLib` 或手动解压）。亦可从 [GitHub Releases](https://github.com/owoser/GameMOD-Tacz/releases) 手动解压服务端/客户端包至 `mods/`；
  - 更新前务必备份世界与 `plugins/GameMOD-Tacz/config/`、`data/`，不要热卸载 DLL；停服推荐直接使用 `stop` 或 `/gamestop`，等待动态地图清理完成后自动退出。
- **TaCZ 破坏配置说明**：
  - 接入 `TaCZ 1.2.0-beta.2+` 与动态模板体系后，TaCZ 可保持 `destroyGlass = true`、`explosiveAmmoDestroysBlock = true`，由 GameMOD 按**管理员模板上限 + 房主独立开关**逐房裁决爆炸破坏与碎玻璃（全局大厅与默认房间均关闭）；火焰蔓延建议由服主通过 `/gamerule dofiretick false` 关闭。
- **素材授权提示**：
  - TaCZ 默认枪包及部分内置素材适用非商业、禁止演绎许可（CC BY-NC-ND 4.0）；商用服务器请先确认枪包、地图及其他素材各自的授权。

---

## 核心玩法与管理流程

### 管理员：大厅、军械库与地图模板

1. **设置全局大厅与保护区**：站在大厅出生点执行 `/game setlobby`，或使用 `/game lobby edit`（专属框选仪 + 3D 线框实时预览）精确框选 `globalLobby.bounds` 3D 保护盒体，`/game save` 保存。
2. **上架军械库与预设套装**：
   - `/game armory add <category> <id> <name> [--bare|--preset]` 或对准箱子 `/game armory import-chest <category>` 批量上架裸枪、成品枪、配件白名单与战术道具；
   - `/game kit create <kitId> <displayName> --from inv|chest|hand [--default]` 创建管理员预设套装（同时作为内置 AI 假人的随机抽装池）。
3. **制作与发布地图模板**：
   - 在模板制作区（外部建筑/存档可由服主使用 `CALL` 等工具自由导入，本模组不负责外部存档导入）执行 `/game template create <templateId> <展示名> <支持模式...>`，手持专属 `gamemod:*` 编辑工具（不可破坏方块、不可丢弃）框选建筑包围盒，标注相对集结区、红/蓝/中立出生点与模式目标点；
   - 通过 `/game template set <templateId> allowExplosionDestroy|allowGlassBreak true|false` 设定该模板允许房主开启的破坏能力上限；
   - 执行 `/game save` 自动通过 `StructGenPack` 导出高压缩 `.sgpk` 模板存档并换算相对坐标落盘。

| 模式 | 模板点位要求 | 核心玩法 |
| --- | --- | --- |
| `td` 团队死斗 | 红/蓝出生点各 ≥ 1 | 击杀敌方得分，先达目标分或时间结束结算 |
| `dom` 据点争夺 | 红/蓝出生点 + 据点 A（B/C 可选） | 占领并防守据点持续产分 |
| `snd` 爆破模式 | 红/蓝出生点 + 包点 A（B 可选） | 攻守回合制、一回合一命、安装/拆除炸弹 |
| `ffa` 个人死斗 | 中立出生点池 | 各自为战，按个人击杀数决胜 |

### 玩家：大厅开房、6 位房间码、配装与观战

- **大厅快捷栏**：槽 0 `战局终端`（选图开房 / 房间列表 / 输 6 位码加入 / 选房进入战斗或观战）、槽 1 `枪匠工具箱`、槽 2 `军需补给卡`（OP 槽 8 另带 `管理员终端`）。
- **开房与邀请**：在房间大厅选择地图模板排队建房，实时查看进度条，生成完毕自动传送至等待区。分享房间 **6 位数字房间码**，好友无需密码即可通过客户端或 `/game code <6位码>` 直入房间。
- **房主专属控制**：等待区槽 4 / 对局中**槽 7** 固定保留 `房主控制台`，可随时调整密码、观战开关、AI 假人数量与难度、爆炸/碎玻璃开关（受模板上限约束）、踢人或转让房主。
- **观战与防误触撤离**：支持观战的房间在大厅点击「观看对局」或 `/game spectate <房间|6位码>` 即可免密自由飞行穿墙观战；等待区、对局中及观战态的**槽 8** 均固定保留 `撤离信标`，点击强制弹出二次确认防误触，确认后安全返回全局大厅。

---

## 构建与验证

```powershell
xmake f -p windows -a x64 -m release -y
xmake build -y
pwsh -NoProfile -File tests/unit/run_unit_tests.ps1
```

需要 `xmake`、LLVM `clang-cl` 和 MSVC 工具链。后续正式目标支持 **LeviLamina `>=26.60.14 <26.61.0`**（见 [lip.toml](lip.toml)，`26.60.14` 预计发布后同步将 `xmake.lua` 与 `version.json` 切换至 `26.60.14` / `26.60.14001`）；在 `26.60.14` 入库前，当前仓库暂保 LeviLamina `26.60.13` 构建基线（[版本配置](version.json) `26.60.13001`，构建产物位于 `bin/GameMOD-Tacz/`，开发构建不代表已正式发布）。

### 相关文档与素材索引

- [详细技术设计文档（全双端架构与 17 章完整规范）](docs/TECHNICAL_DESIGN.md)
- [实测与验收记录](docs/VERIFICATION.md)
- [Be.D.D. 0.4.0 + bedboo 自动化测试说明](tests/e2e/README.md)
- [配套客户端 75 枚定稿军工图标清单](resources/client/icons/manifest.json)
- [16 件专属功能物品定稿清单（套装 A · 战术军工像素风）](resources/items/manifest.json) · [定稿预览图](resources/items/preview_set_a_final.png)
