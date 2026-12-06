# TaCZ 枪战竞技游戏插件（GameMOD-Tacz）详细技术设计文档

> **文档状态**：确立**全配套客户端原生 UI + 服务端 100% 权威**架构，涵盖服务端核心引擎、数据结构、测试验收以及双端配套客户端设计。命令和部署以[使用指南](<../README.md>)为准；当前仓库已编译实测的为前期服务端核心基线（实测范围见[验收记录](<VERIFICATION.md>)），早期过渡用的箱子 UI 与表单 UI 方案已正式废弃，所有交互界面（含改枪、选队、选房、套装预览、商城、物资中心与局内 HUD）全部由配套客户端全面接管，不再使用箱子与表单。
>
> - **模组名称**：`GameMOD-Tacz`（双目标：`GameMOD-Tacz` 服务端 + 规划中的 `GameMOD-Tacz` 配套客户端）
> - **GitHub 仓库**：`https://github.com/owoser/GameMOD-Tacz`（Public，含 `README.md`，满足 `LiteLDev/mcapi-requests` 提交前提）
> - **工作区路径**：`E:\code\LL3\Plugins\Game`
> - **目标平台**：Minecraft BDS `1.26.60.6` + Windows 客户端 `1.26.60.05` · LeviLamina `26.60.13` · Windows x64 · C++23 (`clang-cl` + `xmake`)

---

## 目录

- [1. 项目目标与运行环境矩阵](#1-项目目标与运行环境矩阵)
- [2. 总体架构与模块划分](#2-总体架构与模块划分)
- [3. 核心 C++ 数据结构设计](#3-核心-c-数据结构设计)
- [4. 配套客户端强准入与 UI 呈现架构](#4-配套客户端强准入与-ui-呈现架构)
- [5. 军械库、预设套装与高自由度改枪系统](#5-军械库预设套装与高自由度改枪系统)
- [6. 房间状态机、通用选点与跨维度大厅机制](#6-房间状态机通用选点与跨维度大厅机制)
- [7. 团队死斗战斗规则与 TaCZ-Bedrock 专项适配](#7-团队死斗战斗规则与-tacz-bedrock-专项适配)
- [8. 配置文件格式与 SQLite 数据库 Schema](#8-配置文件格式与-sqlite-数据库-schema)
- [9. 指令体系与权限规划](#9-指令体系与权限规划)
- [10. C++ 工程目录结构与构建配置](#10-c-工程目录结构与构建配置)
- [11. 基于 Be.D.D. 0.4.0 + bedboo 的 AI 自动化测试方案](#11-基于-bedd-040--bedboo-的-ai-自动化测试方案)
- [12. MCNAPI 缺失符号编译门禁与 mcapi-requests 上报规范](#12-mcnapi-缺失符号编译门禁与-mcapi-requests-上报规范)
- [13. 分期实施路线图与开发前技术验证（Spike）](#13-分期实施路线图与开发前技术验证spike)
- [14. 配套客户端模组架构：UI、枪匠/商城/物资中心、FPS HUD 与 RTT 延迟系统](#14-配套客户端模组架构ui枪匠商城物资中心fps-hud-与-rtt-延迟系统)

---

## 1. 项目目标与运行环境矩阵

### 1.1 核心需求摘要

1. **游戏玩法**：基于 TaCZ-Bedrock 枪械体系做枪战竞技。采用通用设点和独立计分/胜负规则，支持团队死斗（`td`）、据点争夺（`dom`）、爆破（`snd`）、个人死斗（`ffa`）。
2. **全量配套客户端原生 UI（全面废弃箱子与表单 UI）**：
   - **所有玩家界面全面由配套客户端 `GameMOD-Tacz-Client` 原生 UI（`ModalScene + MinecraftUIRenderContext`）接管**——包括玩家中心、房间大厅、等待区选队/准备、预设套装浏览与预览、可视化枪匠改枪台、枪械商城、物资中心、设置页以及局内 FPS HUD。
   - **彻底取消箱子 UI（`IContainerMenu` / `IContainerPreview`）与原生表单 UI（`ll::form::SimpleForm` / `CustomForm`）**：不设计、不维护、也不提供任何箱子或表单回退入口（仓库早期纯服务端原型中遗留的箱子/表单过渡代码将在客户端底座接入阶段一并清理移除）。
3. **高自由度可视化枪匠改枪（客户端全权接管 + 服务端权威校验）**：
   - 管理员可在游戏内「所见即所得」通过指令上架**预设套装**、**成品枪**、**裸枪**、**配件白名单**与**战术物品**（支持从手持、背包或箱子批量采集数据入库）。
   - 玩家统一通过**配套客户端三栏可视化枪匠台**改造管理员预设套装/成品枪或从裸枪自由装配 6 大配件槽，并结合 TaCZ 正式 SDK 实时预览属性对比条及受保护大厅手持 3D 检视；全部白名单、兼容性与方案保存由服务端权威审核。彻底弃用箱子/表单改枪与原生 `Z` 键 3D 改枪沙盒。
4. **跨维度与统一全局大厅**：
   - 所有地图点位（集结区、红蓝出生点池、扩展点位、战区围栏）均完整携带 `dimension` 维度编号，支持主世界远距隔离地图及下界/末地等主题维度地图。
   - 所有玩家退出房间、对局结束、异常断线重连或服务器崩溃恢复后，均安全还原原背包与基础状态，并**统一传送回全局大厅（`/game setlobby`）**。
5. **AI 自动化测试闭环**：深度集成 LeviMC 官方 **Be.D.D. 0.4.0**（驱动真实客户端 + 托管测试 BDS）与 **bedboo**（无头多玩家机器人），形成可重复执行、低 Token 消耗的端到端自动化验证体系。
6. **配套客户端硬性准入与网络遥测**：
   - 面向 LeviLamina + TaCZ-Bedrock 客户端在同一仓库构建配套客户端模组，与服务端采用**强准入双向校验（`Optional = false` + 协议版本握手）**：
     - **没装客户端不得进入（硬性限制，不做回退）**：未安装配套客户端、缺少必需自定义包或协议版本不兼容的玩家，在进服连接/握手阶段直接拒绝并断开提示下载/更新，**禁止任何无客户端降级放行**；
     - **玩家中心 / 房间大厅 / 等待区**：选房、选队、准备、套装预览、战绩、排行榜、本地快捷键与 HUD 设置；
     - **可视化枪匠改枪台**：6 槽配件自由装卸、基于 TaCZ 正式 SDK 的实时属性对比条、纯服务端校验保存与手持 3D 实时检视（无需发放临时实体配件）；
     - **物资中心与枪械商城**：永久武器/配件库、消耗型物资、击杀点/竞技币原子交易与流水审计；
     - **FPS 专属 HUD 与 Ping 网络延迟系统**：常驻 `Ping`（含抖动/丢包/FPS）状态条、按住 `Tab` 的全房实时战绩板（含全员权威 `Ping` 列）、右上角 COD 风格击杀播报（Kill Feed）与模式进度 HUD（内部以双源 RTT 探针精确测算，游戏内统一向玩家展示为 **`Ping`**）。

### 1.2 依赖与版本矩阵

| 组件 | 目标版本 | 安装侧 | 职责与关键约束 |
| --- | --- | --- | --- |
| **Minecraft BDS / 客户端** | 服务端 `1.26.60.6` · Windows 客户端 `1.26.60.05` | 服务端 + 客户端 | 游戏运行内核 |
| **LeviLamina** | `26.60.13` | 服务端 + 客户端 | 原生 C++ 模组加载器；主插件固定使用同版本服务端 SDK，配套客户端使用同版本客户端 SDK（`target_type=client`） |
| **TaCZ-Bedrock** | 当前基线：官方 `1.2.0-beta.1`；演进目标：含 Phase 1–4 C++ SDK 的官方正式版 | 服务端 + 客户端 | 枪械、配件、弹药与枪包；待官方正式 SDK 发布后接入 `IGun`/`TimelessAPI`/`GunItemBuilder`/`AttachmentPropertyManager`/事件总线（不将未发布 `dev` 接进正式构建） |
| **URDE** | `1.1.0` | 服务端 + 客户端 | TaCZ-Bedrock 前置（视距与远距实体同步扩展） |
| **HologramLib** | 官方 `26.60.8`（API 门槛 `0x012B00`；ABI stamp 若导出须为 `2`） | 服务端 | **仅用于 OP 选点 3D 可视化（`IHologramText`/`IShapeDrawer`）、复活隐身（`IPlayerVisibility`）与无红屏受击效果（`IActorEffect`）**；**不再使用** `IContainerMenu` / `IContainerPreview` / `ISidebar` / `IBossBar` 承担任何玩家 UI 或 HUD。`ILocatorBar` 已移除，不调用。 |
| **GameMOD-Tacz-Client** | 同仓 `version.json` 同步版本（规划构建） | Windows 客户端（**强制安装**） | **全量接管所有玩家界面**（玩家中心 / 房间大厅 / 选队 / 套装预览 / 可视化枪匠台 / 物资中心 / 商城）、FPS HUD 与 RTT 主动探针；未安装或版本不匹配不得进服，不做回退（客户端零信任，仅做展示与发请求，详见第 14 节） |
| **nlohmann_json** | `v3.12.0` | 服务端 + 客户端（规划） | 配置、房间、军械库、套装、商城目录与客户端本地设置 JSON 序列化 |
| **SQLite3** | xmake 官方包 | 服务端（静态链接） | 玩家偏好、自定义配装方案、原背包崩溃保护快照、战绩、对局历史、解锁/物资库存与交易流水 |
| **Be.D.D. / bedboo** | Be.D.D. `0.4.0`（protocol `2`）+ Node.js `>=24` | 开发/测试机 | 自动化端到端测试、硬准入拒入拦截验证与多玩家模拟 |

---

## 2. 总体架构与模块划分

插件采用**服务端权威 + 全配套客户端原生 UI（无箱子/表单 UI，无回退）+ 分层解耦**架构，将“房间调度与状态机”“玩法模式规则”“经济/商城与物资中心”“配套客户端原生 UI 与 FPS HUD”“HologramLib/TaCZ 外部集成”“持久化存储”彻底隔离：

```mermaid
flowchart TD
    subgraph ClientMod["配套客户端模组 (src-client/, Windows x64 · 强制准入 · 接管全部 UI & HUD)"]
        C_UI["ModalScene + MinecraftUIRenderContext<br/>玩家中心 / 大厅 / 等待区选队 / 套装预览 / 枪匠台 / 物资中心 / 商城"]
        C_HUD["FPS HUD & Telemetry<br/>顶部比分条 / Kill Feed / Tab 战绩板 / Ping 延迟条"]
        C_NET["ClientNetSession<br/>LL CustomPacket (Optional=false) + RTT 探针"]
        C_TACZ["TaCZ Client SDK (可选软联动)<br/>实时属性预览 / 枪包 2D 剪影 / 手持态协同"]
        C_UI --> C_NET
        C_HUD --> C_NET
        C_UI --> C_TACZ
    end

    subgraph Entry["服务端入口层 (Entry & Routing)"]
        CMD["CommandRegistrar<br/>/game 指令树 (含 ping/shop/supply)"]
        EVT["EventBridge<br/>LL 玩家/伤害/交互/断线事件"]
        S_NET["ServerNetGateway<br/>强制准入握手 / 限流 / RTT 聚合与广播"]
    end

    subgraph Presentation["服务端表现层 (纯数据包驱动 · 无箱子/表单渲染)"]
        DET["ClientGate & DeviceDetector<br/>强制配套客户端校验 + 设备布局信息"]
        UIA["IUiRouter (客户端视图门面)"]
        C_RENDER["ClientNativeUiRenderer<br/>下发结构化 Snapshot 给配套客户端"]
        HUD["HudService<br/>纯发包驱动客户端 FPS HUD"]
    end

    subgraph Domain["服务端核心业务层 (Domain Engine · 100% 权威)"]
        RM["RoomManager & Room<br/>五阶段状态机 + 定时器"]
        MODE["IGameMode 策略接口<br/>TDM / DOM / SND / FFA"]
        SETUP["SetupSessionManager<br/>通用选点向导 + 3D 标点可视化"]
        COMBAT["CombatEngine<br/>伤害拦截 / 助攻 / 局部防炸免击退 / 无缝复活 / 呼吸回血"]
        ARM["Armory & LoadoutService<br/>预设套装 / 枪匠装配校验与方案持久化"]
        ECON["Shop & SupplyService<br/>商城目录 / 物资库存 / 原子交易"]
        AUDIT["TaczNbtCodec & WhitelistAuditor<br/>完整 NBT 编解码 + 配件合规审计 + AttachmentLock"]
    end

    subgraph Infra["基础设施与持久化层 (Storage & Safety)"]
        SNAP["PlayerSnapshotStore<br/>原背包/状态事务快照 + 崩服恢复"]
        CFG["Config / Room / Shop JSON 仓储"]
        DB["SqliteRepository (WAL 模式)"]
        TACZ["TaczAdapter<br/>枪械校验 / 防破坏 / 弹药配发 / 官方 SDK 对接"]
        NETSTAT["PeerTelemetryCollector<br/>NetworkSystem::getPeerForUser + 探针聚合"]
        HOLO["HologramLibFacade<br/>仅限 OP 3D 选点可视化 / 复活隐身 / 无红屏受击"]
    end

    C_NET <-->|"二进制自定义包 (Optional=false · 强准入)"| S_NET
    S_NET --> DET
    S_NET --> RM
    S_NET --> ARM
    S_NET --> ECON
    S_NET --> NETSTAT
    S_NET --> C_RENDER

    CMD --> RM
    CMD --> SETUP
    CMD --> ARM
    CMD --> ECON
    CMD --> UIA
    EVT --> RM
    EVT --> SETUP
    EVT --> COMBAT
    EVT --> SNAP

    UIA --> DET
    UIA --> C_RENDER
    C_RENDER --> S_NET
    HUD --> S_NET
    SETUP --> HOLO
    COMBAT --> HOLO

    RM --> MODE
    RM --> COMBAT
    RM --> HUD
    RM --> SNAP
    RM --> NETSTAT
    COMBAT --> TACZ
    ARM --> AUDIT
    ARM --> ECON
    AUDIT --> TACZ

    RM --> CFG
    ARM --> CFG
    ECON --> CFG
    ARM --> DB
    ECON --> DB
    SNAP --> DB
    DET --> DB
```

### 模块职责边界

| 模块 | 核心职责 | 严守边界 |
| --- | --- | --- |
| `src-common/` | 双端共享协议版本号、能力掩码、枚举、自定义数据包编解码与静态回归断言 | 不引入服务端/客户端专有 BDS 头文件；保持纯 POD / 可离线单测 |
| `src-client/` | 客户端 `ModalScene` UI（玩家中心/大厅/等待区选队/套装预览/可视化枪匠台/物资中心/商城/管理员参数面板）、`MinecraftUIRenderContext` 渲染、FPS HUD、Kill Feed、Tab 战绩板、RTT 主动探针与本地键位配置 | **零业务权威**：不做本地扣费、不直接篡改背包 NBT、所有操作发 `C2S` 请求待服务端回执 |
| `core/` | 通用值对象（`Location`、`ArenaBounds`、时间/ID 类型）、全局配置、日志与线程调度封装 | 不依赖具体游戏模式与 UI |
| `room/` | 房间生命周期管理、五阶段状态机、倒计时、队伍平衡、补位（JIP）、挂机检测、全房 RTT 与战绩板聚合 | 不直接拼装客户端渲染细节；强制校验客户端握手状态 |
| `mode/` | `IGameMode` 抽象接口与 TDM / DOM / SND / FFA 规则实现（计分、胜负条件、复活点评分） | 通过回调与 `Room` 交互，便于横向扩展新模式 |
| `setup/` | OP 选点会话、热键工具组发放/拦截、撤销栈、HologramLib 3D 悬浮字与线框预览、保存前校验 | 与运行态房间彻底隔离 |
| `armory/` | 军械库单品管理、预设套装管理、玩家自定义配装方案、TaCZ NBT 编解码与白名单审计 | 自定义出战装备从可信模板重建并写入 `AttachmentLock`；绝不接受客户端传入的原始物品 NBT |
| `economy/` | 枪械商城（`data/shop.json`）、物资中心（永久解锁 + 消耗型物资）、多币种钱包与幂等原子交易流水 | 全部校验与扣费在服务端 SQLite 事务内完成；兼容既有 `player_weapon_unlocks` 击杀点模型 |
| `net/` | 服务端自定义包网关（**强制握手校验与拒入**、每玩家令牌桶限流、目录哈希缓存、RTT Pong 回复与 `NetworkPeer` 采样、UI/HUD/KillFeed/Scoreboard 广播） | 核心数据包声明 `Optional = false`，未装或版本不匹配客户端直接拒绝入服，不做任何回退 |
| `ui/` | 服务端视图组装与客户端网关收口（`ClientGate`、`DeviceDetector`、`ClientNativeUiRenderer`、`GameUi`、`UiRouter`） | **全面移除箱子与表单渲染器**（前期原型遗留的 `ChestUiRenderer` / `FormUiRenderer` 在客户端落地时剥离）；业务代码只构造 `ViewModel` 发往配套客户端 |
| `hud/` | 纯数据包驱动的局内 HUD 同步服务（向配套客户端下发顶部模式进度、Kill Feed、Tab 战绩板与命中反馈） | 不再调用 HologramLib `ISidebar`/`IBossBar`；开局/离房统一下发关闭面板指令 |
| `combat/` | BDS 伤害钩子、TaCZ 官方 SDK 战斗事件、局部防炸与爆炸击退抑制、助攻窗口、无缝复活、出生保护、呼吸回血及越界警告 | 竞技死亡不触发原版死亡或掉落流程；全部 Hook 严格走公开 `MCAPI` |
| `storage/` | JSON 仓储（配置/房间/军械库/套装/商城）+ SQLite 仓储（偏好/方案/原背包快照/战绩/解锁与交易流水） | 快照落盘先于清包，保障崩服可 100% 恢复 |
| `integration/` | `HologramLibFacade`（启动校验 `HOLOGLIB_API_VERSION >= 0x012B00` 与 `abiCompatible`，仅用于 3D 选点/隐身/受击）与 `TaczAdapter`（延迟加载对接官方 TaCZ SDK） | 集中处理外部前置库的 ABI 与协议兼容 |

---

## 3. 核心 C++ 数据结构设计

> 示例中的 LeviLamina/BDS 类型应以当前 26.60.13 SDK 的头文件为准；草案不能替代编译、链接或运行验证。

### 3.1 空间坐标、跨维度与全局大厅 (`src/core/Types.h`)

```cpp
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/dimension/Dimension.h" // DimensionType

namespace gamemod_tacz {

struct Location {
    int   dimension = 0; // 0: Overworld, 1: Nether, 2: TheEnd, 或自定义维度 ID
    float x         = 0.0f;
    float y         = 0.0f;
    float z         = 0.0f;
    float yaw       = 0.0f; // 水平朝向 (-180 ~ 180)
    float pitch     = 0.0f; // 俯仰角 (-90 ~ 90)

    [[nodiscard]] Vec3          toVec3() const noexcept { return {x, y, z}; }
    [[nodiscard]] Vec2          toRot() const noexcept { return {pitch, yaw}; } // BDS Vec2 = {x=pitch, y=yaw}
    [[nodiscard]] DimensionType toDimType() const noexcept { return DimensionType{dimension}; }
};

struct BlockLocation {
    int dimension = 0;
    int x         = 0;
    int y         = 0;
    int z         = 0;

    [[nodiscard]] BlockPos toBlockPos() const noexcept { return {x, y, z}; }
};

struct ArenaBounds {
    bool  enabled           = false;
    int   dimension         = 0;
    float minX              = 0.0f;
    float minY              = -64.0f;
    float minZ              = 0.0f;
    float maxX              = 0.0f;
    float maxY              = 320.0f;
    float maxZ              = 0.0f;
    int   outOfBoundsGraceS = 5; // 越界警告倒计时（秒）

    [[nodiscard]] bool contains(int dim, Vec3 const& pos) const noexcept {
        if (!enabled) return true;
        return dim == dimension
            && pos.x >= minX && pos.x <= maxX
            && pos.y >= minY && pos.y <= maxY
            && pos.z >= minZ && pos.z <= maxZ;
    }
};

struct GlobalLobbyConfig {
    bool     configured        = false;
    Location spawn             = {};
    bool     protectLobby      = true;  // 大厅内禁止破坏/PVP
    bool     healOnReturn      = true;  // 返回大厅时恢复满血满饥饿并清除负面效果
    bool     giveLobbyCompass  = false; // 旧设计保留字段；仅在加入房间后发放菜单指南针，避免修改大厅玩家原背包
};

} // namespace gamemod_tacz
```

### 3.2 房间、通用点位与玩家运行态 (`src/room/RoomTypes.h`)

```cpp
#pragma once
#include "core/Types.h"
#include <chrono>
#include <unordered_set>

namespace gamemod_tacz {

enum class GameModeType : uint8_t {
    TeamDeathmatch   = 0, // "td"  团队死斗（首期）
    Domination       = 1, // "dom" 据点争夺（预留）
    SearchAndDestroy = 2, // "snd" 经典爆破（预留）
    FreeForAll       = 3, // "ffa" 个人死斗（预留）
};

enum class RoomState : uint8_t {
    Unconfigured = 0, // 正在新建/未完成必填点位
    Waiting      = 1, // 等待达到最小开始人数
    Preparing    = 2, // 已达最小人数，进行等待超时倒计时（默认 120s），全员就绪提前跳过
    Countdown    = 3, // 开局冲刺倒计时（默认 10s）
    InGame       = 4, // 对局进行中
    Ending       = 5, // 结算展示期（默认 8s）
    Maintenance  = 6, // 管理员编辑中，禁止加入
};

enum class TeamId : uint8_t {
    None      = 0,
    Red       = 1,
    Blue      = 2,
    Spectator = 3,
};

// 通用设点角色：扩展新模式时直接复用同一套 SetupSession 与 JSON 存储
enum class PointRole : uint8_t {
    Gather       = 0, // 等待集结区（单点）
    RedSpawn     = 1, // 红队复活点池（多点，至少 1 个）
    BlueSpawn    = 2, // 蓝队复活点池（多点，至少 1 个）
    NeutralSpawn = 3, // 个人模式复活点池（预留）
    CaptureA     = 4, // 占点 A（预留）
    CaptureB     = 5, // 占点 B（预留）
    CaptureC     = 6, // 占点 C（预留）
    BombSiteA    = 7, // 爆破点 A（预留）
    BombSiteB    = 8, // 爆破点 B（预留）
};

struct MatchRules {
    int   targetScore            = 50;    // TDM 目标击杀数
    int   matchDurationSec       = 600;   // 单局时长（秒）
    int   endingDurationSec      = 8;     // 结算展示时长（秒）
    int   respawnDelaySec        = 3;     // 死亡复活等待（秒）
    float spawnProtectionSec     = 2.5f;  // 复活无敌保护（开火立即解除）
    float regenDelaySec          = 5.0f;  // 脱战呼吸回血延迟（秒）
    float regenHpPerSec          = 4.0f;  // 呼吸回血速率（HP/秒）
    bool  friendlyFire           = false; // 友军伤害
    bool  allowJoinInProgress    = true;  // 允许中途补位（JIP）
    float jipMaxProgressRatio    = 0.75f; // 超过局时或目标分 75% 后锁定补位
    bool  enforceTeamBalance     = true;  // 选队时限制两队人数差 <= 1
    int   afkKickSec             = 45;    // 局内零操作自动踢出（0 表示关闭）
    int   emptyTeamForfeitSec    = 15;    // 某队全员退光后宽限判负秒数
    int   assistWindowSec        = 5;     // 助攻判定窗口（秒）
    bool  refillAmmoOnRespawn    = true;  // 复活补满弹药
    bool  bonusMagOnKill         = true;  // 击杀回复 1 个弹匣备弹
    bool  equipTeamArmorMarker   = true;  // 佩戴不可脱下队色头盔识别阵营
};

struct RoomConfig {
    std::string  id;                    // 唯一房间标识（支持中文名直接做 key 或规范化 ID）
    std::string  displayName;           // 展示名，如 "攻坚训练场"
    GameModeType mode           = GameModeType::TeamDeathmatch;
    int          maxPlayers     = 16;   // 团队模式必须 >= 2 且为偶数
    int          minPlayers     = 2;    // >= 2 且 <= maxPlayers
    int          countdownSec   = 10;   // 全员就绪或超时后的开局冲刺倒计时
    int          waitTimeoutSec = 120;  // 达 minPlayers 后的最长等待时间（防挂机卡房）
    bool         enabled        = true; // 是否对玩家开放

    std::optional<Location>                        gatherPoint;
    std::unordered_map<PointRole, std::vector<Location>> rolePoints;
    ArenaBounds                                    bounds;
    MatchRules                                     rules;
};

struct PlayerMatchStats {
    int   kills       = 0;
    int   deaths      = 0;
    int   assists     = 0;
    int   headshots   = 0;
    int   streak      = 0;
    int   maxStreak   = 0;
    float damageDealt = 0.0f;
};

struct DamageRecord {
    std::string attackerUuid;
    float       damage     = 0.0f;
    uint64_t    serverTick = 0;
};

struct RoomPlayer {
    std::string uuid;
    std::string xuid;
    std::string name;
    TeamId      team                   = TeamId::None;
    std::string activeLoadoutRef;      // "kit:<kitId>" 或 "custom:<slot1..5>"
    std::string pendingRespawnLoadout; // 局内死亡切装，下次复活生效
    bool        ready                  = false;
    bool        alive                  = false;
    uint64_t    respawnAtTick          = 0;
    uint64_t    spawnProtectUntilTick  = 0;
    uint64_t    lastDamagedTick        = 0;
    uint64_t    lastActiveTick         = 0; // AFK 检测
    uint64_t    outOfBoundsSinceTick   = 0;
    PlayerMatchStats          stats;
    std::vector<DamageRecord> recentDamagers;
};

} // namespace gamemod_tacz
```

### 3.3 多端 UI 偏好与军械库/改枪模型 (`src/armory/LoadoutTypes.h`, `src/ui/UiTypes.h`)

```cpp
#pragma once
#include "core/Types.h"
#include "mc/deps/core/platform/BuildPlatform.h"
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace gamemod_tacz {

// --- UI 终端适配 ---
enum class ClientDeviceCategory : uint8_t {
    Desktop = 0, // Win32 / UWP / macOS / Linux
    Mobile  = 1, // Google(Android) / iOS / Amazon / WindowsPhone
    Console = 2, // Xbox / Sony / Nintendo
    Unknown = 3,
};

struct PlayerClientProfile {
    std::string          uuid;
    BuildPlatform        lastPlatform     = BuildPlatform::Unknown;
    ClientDeviceCategory detectedCategory = ClientDeviceCategory::Unknown;
    std::uint32_t        protocolVersion  = 0;
    std::uint32_t        capabilityFlags  = 0; // 客户端上报能力掩码（如 TaCZ SDK、3D 检视等）
};

// --- TaCZ 配件与武器结构 ---
enum class AttachmentSlot : uint8_t {
    Scope       = 0, // NBT: AttachmentSCOPE
    Muzzle      = 1, // NBT: AttachmentMUZZLE
    Stock       = 2, // NBT: AttachmentSTOCK
    Grip        = 3, // NBT: AttachmentGRIP
    ExtendedMag = 4, // NBT: AttachmentEXTENDED_MAG
    Laser       = 5, // NBT: AttachmentLASER
    Count       = 6,
};

enum class ArmoryCategory : uint8_t {
    Primary    = 0, // 主武器（步枪/冲锋枪/狙击/霰弹/机枪）
    Secondary  = 1, // 副武器（手枪/微型冲锋）
    Melee      = 2, // 近战/战术匕首
    Tactical   = 3, // 投掷物/医疗绷带/战术装备
    Attachment = 4, // 可装配配件（用于白名单改造）
};

struct TaczGunMeta {
    std::string                                        gunId;           // 如 "tacz:m4a1"
    std::string                                        fireMode;        // "AUTO" / "SEMI" / "BURST"
    int                                                ammoCount = 0;   // 弹匣当前子弹
    bool                                               hasBulletInBarrel = true;
    std::array<std::string, 6>                         attachmentIds;   // 对应 AttachmentSlot 0..5，空串=未装
};

struct ArmoryItem {
    std::string    id;                  // 军械库唯一 ID，如 "m4a1_bare", "m4a1_tactical", "scope_acog"
    ArmoryCategory category             = ArmoryCategory::Primary;
    std::string    displayName;         // 如 "§fM4A1 卡宾枪 (裸枪)"
    std::string    subCategory;         // 细分标签："AR" / "SMG" / "LMG" / "SR" / "SG" / "HG" / "SCOPE" 等
    std::string    iconKey;             // 客户端展示图标键（为空时由客户端自动索引 TaCZ 枪包 hud/slot 贴图或内置剪影图标）
    std::vector<std::string> lore;      // 展示描述

    bool           isBareGun            = false; // true=裸枪；false=管理员成品配置枪
    bool           allowModify          = true;  // 是否允许玩家在其基础上二次改造
    std::optional<AttachmentSlot> attachmentSlot; // 仅当 category == Attachment 时有效
    std::string    taczEntityId;        // GunId / AttachmentId / ItemTypeId
    std::string    defaultAmmoId;       // 自动配发弹药 ID，如 "tacz:556x45"
    int            defaultAmmoStacks    = 3;     // 自动配发弹药组数（或弹药盒数量）
    std::vector<std::string> allowedAttachmentIds; // 为空=使用全局军械库白名单；非空=限定该枪可用配件子集
    std::string    rawItemNbtB64;       // ItemStack::save() -> CompoundTag::toBinaryNbt() -> Base64
    bool           enabled              = true;
};

struct KitSlotItem {
    int         hotbarSlot = 0; // 0..8 快捷栏，或 9..35 背包槽位
    std::string rawItemNbtB64;
    std::string armoryItemId;   // 可选：关联军械库 ID，支持基于此套装二次改造
};

struct PresetKit {
    std::string                  id;                 // 如 "assault_default"
    std::string                  displayName;        // 如 "§a突击步枪手"
    std::string                  description;
    std::string                  iconKey             = "hud_preset_kit"; // 客户端内置剪影图标或主枪贴图
    bool                         isDefault           = false; // 超时强开/新手兜底套装
    bool                         allowCustomizeBase  = true;  // 允许玩家作为模板复制并二次改造
    std::vector<KitSlotItem>     items;
    bool                         enabled             = true;
};

struct CustomizedWeaponSpec {
    std::string                baseArmoryId; // 源武器（裸枪或管理员成品枪）
    std::string                gunId;        // 冗余校验用
    std::string                fireMode      = "AUTO";
    std::array<std::string, 6> attachments;  // 6 个槽位已选 AttachmentId
    std::string                bakedItemNbtB64; // 经服务端审计合成后的完整 ItemStack NBT(Base64)
};

enum class LoadoutSourceType : uint8_t {
    FromBareGun     = 0, // 从裸枪从零改造
    FromPresetClone = 1, // 从管理员预设套装复制后二次改造
};

struct PlayerCustomLoadout {
    std::string       uuid;
    int               slotIndex = 1; // 1..5
    std::string       name      = "自定义方案";
    LoadoutSourceType source    = LoadoutSourceType::FromBareGun;
    std::string       baseKitId;     // 若从预设复制，记录源 kitId

    std::optional<CustomizedWeaponSpec> primary;
    std::optional<CustomizedWeaponSpec> secondary;
    std::string                         meleeArmoryId;
    std::vector<std::string>            tacticalArmoryIds; // 最多 2~3 格战术物
    int64_t                             updatedAtEpoch = 0;
};

} // namespace gamemod_tacz
```

---

## 4. 配套客户端强准入与全原生 UI 呈现架构

### 4.1 强制客户端准入门禁（`ClientGate` & `DeviceDetector`）

- **全量配套客户端原则（彻底废弃箱子 UI 与原生表单）**：所有交互界面（玩家中心、房间大厅、等待区选队与准备、预设套装预览、可视化枪匠改枪台、枪械商城、物资中心、管理员参数面板及局内 FPS HUD）**100% 由配套客户端 `ModalScene + MinecraftUIRenderContext` 呈现**，**不再使用或保留任何 HologramLib 虚拟箱子 UI（`IContainerMenu` / `IContainerPreview`）与 LeviLamina 表单 UI（`ll::form::SimpleForm` / `CustomForm`）**。
- **硬性准入机制（无回退）**：
  1. **协议注册硬拦截**：所有核心业务自定义包在 LeviLamina `PacketRegistrar` 中固定声明 `Optional = false`，缺少配套包的客户端在进服握手阶段即被加载器拒绝。
  2. **应用层会话握手兜底**：连接建立后须在 `handshakeTimeoutMs`（默认 `5000ms`）内完成 `ClientHelloPacket` → `ServerWelcomePacket(accepted = true)` 校验；未通过或版本不匹配者由服务端立即断开连接（`disconnect`），并提示安装/升级对应版本 `GameMOD-Tacz` 客户端。
  3. **未来多平台扩展前提**：若后续支持 Android 或其他平台，同样以**安装对应平台配套客户端并通过相同强制握手**为前提，不开放无客户端降级入服。

**准入与路由逻辑**：
```cpp
enum class ClientGateResult : std::uint8_t {
    AllowedClientNative      = 0, // 已通过 Optional=false 与版本握手，统一走配套客户端原生 UI
    RejectMissingOrOldClient = 1, // 没装客户端或版本不匹配，直接断开拒入（无回退）
};

ClientGateResult evaluateClientEntry(ClientSessionState const& session) {
    if (!session.requiredPacketsNegotiated || !session.welcomeAccepted) {
        return ClientGateResult::RejectMissingOrOldClient;
    }
    return ClientGateResult::AllowedClientNative;
}
```
- 玩家可通过配套客户端设置页调整内部布局、FPS HUD 显示项、Kill Feed 位置、快捷键与 `Ping` 状态条样式；`/game ui` 仅用于查看协议与本机客户端连接状态，不再提供箱子/表单切换。
- 预留扩展点：`DeviceDetector` 缓存 `BuildPlatform` 与 `InputMode`（`Mouse` / `Touch` / `GamePad`），供配套客户端适配高 DPI 缩放、指针/触屏命中区或键位预设使用。

### 4.2 服务端视图抽象（`IUiRouter`）与全客户端页面映射

业务代码（房间管理、配装系统、等待区指南针、商店与物资中心）只构造纯数据 `ViewModel` 并经由 `IUiRouter` → `ClientNativeUiRenderer` 序列化为自定义数据包发送给配套客户端，服务端不渲染任何箱子或表单界面：

```cpp
class IUiRenderer {
public:
    virtual ~IUiRenderer() = default;
    virtual void showPlayerCenter(Player& p, PlayerCenterVm const& vm)               = 0;
    virtual void showRoomBrowser(Player& p, RoomBrowserVm const& vm)                 = 0;
    virtual void showWaitingHub(Player& p, WaitingHubVm const& vm)                   = 0;
    virtual void showTeamSelect(Player& p, TeamSelectVm const& vm)                   = 0;
    virtual void showGunsmith(Player& p, GunsmithVm const& vm)                       = 0;
    virtual void showPresetKitPreview(Player& p, PresetKitPreviewVm const& vm)       = 0;
    virtual void showShop(Player& p, ShopCatalogVm const& vm)                        = 0;
    virtual void showSupplyCenter(Player& p, SupplyCenterVm const& vm)               = 0;
    virtual void showRespawnLoadoutQuickSwitch(Player& p, LoadoutQuickVm const& vm)  = 0;
    virtual void showAdminRoomSettings(Player& p, AdminRoomSettingsVm const& vm)     = 0;
    virtual void closeAllScreens(Player& p)                                          = 0;
};
```

### 4.3 配套客户端核心页面规划（全面替代原箱子与表单界面）

| 页面模块 | 替代的旧设计 | 客户端原生交互与渲染要点 |
| --- | --- | --- |
| **等待区中枢 & 选队面板** | 原 27 格等待区箱子 / `SimpleForm` | 点击槽 0 指南针或执行 `/game` 直接呼出客户端全屏/半透明模态页：左栏展示红/蓝阵营徽章（`team_red_crest` / `team_blue_crest`）、实时人数与队伍平衡提示并一键选队；中栏显示当前出战套装或自定义方案卡片（带主枪 2D 剪影与配件摘要），一键跳转**枪匠台**或切换套装；右栏提供醒目**准备 / 取消准备**按钮、倒计时进度条与退出房间按钮。 |
| **预设套装详情预览** | 原模板箱 `IContainerMenu` 只读预览 | 客户端直接基于服务端下发的 `PresetKitPreviewVm` 展示整套主武器、副武器、弹药/弹药盒、近战与战术物清单，复用本地 TaCZ 枪包 `hud`/`slot` 贴图与 6 槽已装配件标签，并支持在大厅/等待区点击「手持 3D 检视」预览锁定展示枪；**彻底淘汰模板箱虚拟容器预览**。 |
| **可视化枪匠改枪台** | 原 54 格箱子装配台 / 表单改枪 | 唯一改枪入口（详见 [14.3 节](#143-客户端-ui-渲染与交互方案modalscene--minecraftuirendercontext)）：三栏 COD 风格布局（左侧 1~5 方案槽与克隆预设/裸枪新建，中部 6 大配件空槽与白名单筛选网格，右侧 TaCZ SDK 实时属性对比条与 3D 检视按钮）；所有保存请求经服务端 `WhitelistAuditor` 验真落库。 |
| **复活快捷换装面板** | 原复活表单 | 局内阵亡 3 秒复活读秒期间，按快捷键可呼出轻量浮层一键切换 1~5 自定义方案或预设套装，下次复活生效，绝不卡住复活流程。 |
| **OP 房间参数编辑** | 原 OP `CustomForm` | 管理员可通过 `/game set <room> <key> <value>` 指令或在配套客户端管理员面板中直接调整目标分、局时、复活秒数、友伤与补位开关，不再使用 `ll::form`。 |

### 4.4 统一开局关窗与旧原型代码退场策略

- **开局强制关窗**：冲刺倒计时结束瞬间，服务端向全房玩家下发 `OpenClientScreenPacket(CloseAll)`，客户端立即弹出当前所有 `ModalScene` 模态页面并归还视角控制权，确保不会带着菜单进战场。
- **历史过渡代码清理**：仓库前期 M0–M5 纯服务端阶段曾用于独立验收的 `ChestUiRenderer`、`FormUiRenderer`、`HologramLib::containerMenus()`、`ISidebar`/`IBossBar` 及 `ll::form` 调用，将在配套客户端底座（M7）接入时统一剥离移除，避免双套逻辑并存。

---

## 5. 军械库、预设套装与高自由度改枪系统

### 5.1 TaCZ-Bedrock 物品 NBT 结构与无损编解码（`TaczNbtCodec`）

TaCZ-Bedrock 1.2.0 延续 Java TaCZ 的统一物品 ID + NBT 驱动模型：

| 物品类型 | 物品 ID | 关键 `CompoundTag` 字段 |
| --- | --- | --- |
| 枪械 | `tacz:modern_kinetic_gun` | `GunId` (String), `GunFireMode` (`"AUTO"`/`"SEMI"`/`"BURST"`), `GunCurrentAmmoCount` (Int), `HasBulletInBarrel` (Byte `0/1`), `AttachmentSCOPE` / `AttachmentMUZZLE` / `AttachmentSTOCK` / `AttachmentGRIP` / `AttachmentEXTENDED_MAG` / `AttachmentLASER`（子 Compound：`{id:"tacz:attachment", Count:1b, tag:{AttachmentId:"..."}}`） |
| 配件 | `tacz:attachment` | `AttachmentId` (String，如 `"tacz:scope_acog_ta31"`) |
| 弹药 | `tacz:ammo` | `AmmoId` (String，如 `"tacz:556x45"`) |
| 弹药盒 | `tacz:ammo_box` | `Level` (Int `0/1/2`), `AmmoId` (String), `AmmoCount` (Int), `Creative` (Byte), `AllTypeCreative` (Byte) |

**服务端物品序列化示例**（配装和快照持久化使用，不是预览的传输格式）：
```cpp
// 导出完整 ItemStack NBT 为 Base64（100% 保留 TaCZ 全部自定义标签与未来字段）
std::string encodeItemStack(ItemStack const& stack) {
    auto ctx = SaveContextFactory::createCloneSaveContext();
    std::unique_ptr<CompoundTag> tag = stack.save(*ctx);
    std::string bin = tag->toBinaryNbt(/*isLittleEndian=*/true);
    return base64Encode(bin);
}

// 从 Base64 还原完整 ItemStack
std::optional<ItemStack> decodeItemStack(std::string const& b64) {
    auto bin = base64Decode(b64);
    auto tag = CompoundTag::fromBinaryNbt(bin, /*isLittleEndian=*/true);
    if (!tag) return std::nullopt;
    return ItemStack::fromTag(*tag);
}
```

> **重要兼容性策略**：对客户端可视化枪匠台提交的改枪方案，服务端先从源武器（裸枪或管理员成品枪）的 `rawItemNbtB64` 解码出 `CompoundTag`，再经 `WhitelistAuditor` 审核并按 `Attachment*` 键替换/删除对应子标签（待 M6 接入 TaCZ 正式 SDK 后直接改用 `GunItemBuilder` 与 `IGun::allowAttachment`/`getMaxAmmoCount`/`setAttachmentLock`），确保**既不依赖手写 JSON，也绝不信任客户端上传的原始 NBT**。

### 5.2 管理员上架流（零手写配置）

1. **上架单品到军械库**：
   - **裸枪上架**：手持一把未装配件的枪械，执行 `/game armory add primary m4a1_bare "M4A1 卡宾枪(裸枪)" --bare --ammo tacz:556x45`（若背包副手或第 2 格放有对应弹药，可自动识别 `AmmoId` 无需手打）。
   - **管理员成品枪上架**：手持管理员已经装好瞄具/枪口/握把的枪，执行 `/game armory add primary m4a1_tac "M4A1 战术特化版" --modifiable true`（默认允许玩家二次改造；传入 `--modifiable false` 则锁定为不可改成品枪）。
   - **配件白名单上架**：手持配件执行 `/game armory add attachment scope_acog "ACOG 4x 瞄具"`，或面对装满配件的箱子执行 `/game armory import-chest attachment` 一键批量导入全箱配件入库！
   - **战术道具/近战上架**：同上，`category` 设为 `tactical` 或 `melee`。
2. **上架预设套装（Preset Kit）**：
   - 管理员在自己背包（或面前箱子）中摆好整套装备（含主枪、副枪、弹药/弹药盒、近战、战术道具），执行 `/game kit create assault "突击步枪手" --from hand|inv|chest [--default]`。
   - `--from chest` 仅用于在创建瞬间一次性读取箱内完整物品 NBT 入库 `kits.json`，**不再绑定世界模板箱或使用箱子 UI 预览**；玩家浏览与预览套装全部在配套客户端界面内完成（含大厅手持 3D 锁定检视）。

### 5.3 配套客户端可视化枪匠改枪（全面接管配装流程）

玩家在大厅或等待区通过配套客户端打开**可视化枪匠台**选择「自定义方案 1~5」时，可任选起点：
- **起点 A · 预设二次改造**：选择任一 `allowCustomizeBase == true` 的管理员预设套装（或成品枪），完整拷贝其武器与当前配件到自己的方案槽，然后在客户端三栏枪匠界面中自由替换任意配件、副武器或战术物。
- **起点 B · 裸枪自由改造**：从军械库挑选裸枪，从零自由配置 6 大配件槽（瞄具 / 枪口 / 握把 / 枪托 / 扩容弹匣 / 镭射）、副武器与战术物。

**全面取消箱子菜单与表单改枪**，统一遵循「客户端可视化编辑 + 服务端权威落库」闭环：
1. 客户端本地读取 TaCZ 枪包图标与（M6+）官方 `AttachmentPropertyManager::computeGunSnapshot()` 实时刷新 11 项属性对比条；点击「手持 3D 检视」时向服务端请求在大厅/等待区槽 0 临时发放一把 `AttachmentLock=true`、无弹不可开火、带背包快照保护的展示枪，关闭即自动还原原背包；
2. 点击保存时，客户端仅提交结构化的 `GunsmithSaveRequestPacket`（方案槽位、基础枪 ID、各槽位配件 ID），服务端经 `WhitelistAuditor` 校验解锁权限、军械库白名单与枪包兼容关系，从可信模板重建规范物品并写入 `PlayerCustomLoadout`（同时在出战发放时写入 `AttachmentLock=true`）；绝不接受客户端直接上传的物品 NBT，彻底弃用箱子/表单改枪和原生 `Z` 键 3D 改枪沙盒。

### 5.4 弹药自动配发策略

为避免玩家改枪后忘带对应口径子弹导致进场打空气：
- 管理员在军械库上架每把枪时登记 `defaultAmmoId` 与 `defaultAmmoStacks`（主武器默认 3 组，副武器 2 组）。`tacz.provideSpareAmmoInBoxes` 可把每种合适弹药的一部分先装入一个非创造弹药盒，剩余以散装发放。盒子等级为 `0..2`，装量取上游允许范围的保守下界。
- 玩家保存自定义方案或出战发放装备时，系统根据主武器、副武器的 `defaultAmmoId` **自动生成配套满弹匣 + 备弹/弹药盒** 放入背包固定区间（槽位 `9..17`），完全无需玩家手动挑子弹。

---

## 6. 房间状态机、通用选点与跨维度大厅机制

### 6.1 五阶段状态机精确转换表

```mermaid
stateDiagram-v2
    [*] --> Waiting: 房间保存上线
    Waiting --> Preparing: 人数 >= minPlayers
    Preparing --> Waiting: 玩家退出导致人数 < minPlayers
    Preparing --> Countdown: 全员已选队+选装+准备 且 两队均>=1人\n(立即提前触发)
    Preparing --> Countdown: waitTimeoutSec(120s) 归零\n(强分配未选队者至人少队 + 赋予默认套装)
    Countdown --> Waiting: 退出导致人数 < minPlayers
    Countdown --> Preparing: 退出导致某队人数=0 且 仍有总人数 >= minPlayers
    Countdown --> InGame: countdownSec(10s) 归零\n(强关表单/箱子 + 传送出生点 + 发装)
    InGame --> Ending: 达成目标击杀 / 局时耗尽 / 某队退光超时 / OP 强停
    Ending --> Waiting: endingDurationSec(8s) 归零\n(还原快照 + 全员回全局大厅 + 清理战场)
```

#### 边界条件精确处理

1. **人数校验规则**：
   - `td` / `dom` / `snd` 等双队模式：`maxPlayers >= 2 && maxPlayers % 2 == 0`；`minPlayers >= 2 && minPlayers <= maxPlayers`。单数 `maxPlayers` 直接报错并提示合法示例。
   - `ffa` 等个人模式（预留）：`maxPlayers >= 2`，无偶数限制。
2. **120s 等待超时强开细节**：
   - 倒计时归零瞬间，遍历房内全部玩家：
     - 未选队玩家按**平衡优先**原则依次分配至当前人数更少的队伍（若两队相等则交替/随机分配），确保不会超过 `maxPlayers / 2` 且两队均至少有 1 人。
     - 未选装备玩家自动绑定标记为 `isDefault == true` 的预设套装（若管理员尚未设默认套装，取第一个已启用预设套装；若预设为空则阻止开局并向全房与控制台告警）。
3. **准备就绪触发条件**：
   - 房内**所有在线玩家**均满足 `team != None && !activeLoadoutRef.empty() && ready == true`，且两队均 `>= 1` 人，且总人数 `>= minPlayers` 时，立即结束 `Preparing` 阶段并进入 `Countdown`（默认 10s）。
   - 进入 `Countdown` 后若有人点「取消准备」且当前并非由超时强开触发，可选回退到 `Preparing`（保留剩余超时时间，防止反复取消准备恶意卡房！）。
4. **中途补位（JIP）**：
   - 房间处于 `InGame`、未满员、启用 `allowJoinInProgress`、且时间与比分进度均 `< jipMaxProgressRatio (0.75)` 时，玩家执行 `/game go <房间>` 可直接加入当前人数较少的一队，默认使用其最近一次使用的配装（或默认套装），3 秒后在己方安全出生点入场。

### 6.2 通用选点与可视化编辑模式（`SetupSession`）

输入 `/game new td 攻坚训练场 16 2 10 120` 或 `/game edit 攻坚训练场` 后，OP 进入选点会话：

1. **背包保护**：先将 OP 当前背包写入临时快照（或内存+SQLite 备份），清空并发放锁定不可丢弃的**选点工具栏**：
   - **槽 0（信标/木棍）· 集结区传送点**：右键方块或空气（脚下），设置等待区坐标；**同时记录 OP 当前 `dimension`、`yaw`、`pitch`**。
   - **槽 1（红色染料）· 红队出生点池**：右键方块**追加**红队复活点（自动将 Y 抬高 `+1.0` 至方块顶面并对齐中心 `.5`，记录 OP 朝向）；**潜行+右键**移除距准星最近（2.5 格内）的红队点位。
   - **槽 2（蓝色染料）· 蓝队出生点池**：同上管理蓝队复活点池。
   - **槽 3（木斧）· 战场边界围栏（可选）**：两次右键框选 `ArenaBounds`（自动校验两点位于同一维度）。
   - **槽 4 · 模式点位工具**：`dom` / `snd` 用于设置据点或包点（潜行右键切换目标），`ffa` 用于添加或删除中立出生点，`td` 不使用。
   - **槽 7（屏障）· 撤销上一步**（基于 `SetupAction` 命令栈，支持撤回误点）。
   - **槽 8（绿宝石）· 打开房间参数表单 / 校验并保存**（与 `/game save` 等效）。
2. **HologramLib 实时 3D 标点**：
   - 每增删一个点位，调用 `IHologramText` 在点位上方 `y + 1.8` 渲染悬浮字（如 `§e[集结区]`、`§c[红队出生点 #1]`、`§9[蓝队出生点 #2]`），并用 `IShapeDrawer` 绘制朝向箭头（`createArrow`）与脚下标记方框（`createBox`/`createLine`）；若设置了 `ArenaBounds`，同步绘制半透明边界线框。
   - 退出编辑（`/game save` / `/game cancel` / OP 断线）时立即清理全部编辑期悬浮字与线框并还原 OP 原背包。
3. **保存前强校验**：
   - `gatherPoint.has_value()` 必须为真；
   - `td` 模式下 `RedSpawn.size() >= 1` 且 `BlueSpawn.size() >= 1`（建议给出提示：若每队少于 4 点则在聊天栏提示“建议每队设 4~8 个复活点以防堵泉水”，但不阻塞保存，方便快速搭建测试房）。
   - 若选点跨越了不同维度（例如集结区在主世界、战场在下界），校验各队列内所有出生点是否与 `ArenaBounds`（若启用）维度一致，合法即通过！

### 6.3 跨维度传送与全局大厅安全快照闭环

- **跨维度传送处理**：
  - 使用 LeviLamina 原生 `player.teleport(loc.toVec3(), loc.toDimType(), loc.toRot())`。
  - **关键时序**：跨维度传送后客户端会重建场景并清空本地部分 HUD / 实体显示。插件在检测到 `oldDim != targetDim` 时，标记该玩家 `pendingHudSync = true`，延迟 `15~20 tick`（或监听维度切换完成信号后）再重新下发 `ISidebar`、`IBossBar`、队色装备刷新与 `IPlayerVisibility` 状态，杜绝跨维后计分板消失。
- **全局大厅与防吞包双保险**：
  - **进房前原子快照**：玩家加入房间前，先将原背包 36 格、护甲 4 格、副手 1 格（全部 via `ItemStack::save()` -> `toBinaryNbt()`）、血量、饱食度、经验等级、游戏模式、原坐标与维度写入 SQLite `player_snapshots` 表（`state = 'ACTIVE'`），**确认写盘成功后再清空背包并传送至房间集结区**。
  - **退房/结算统一归位**：
    1. 关闭虚拟容器/表单，移除侧边栏/Boss 条，恢复可见性与 HUD 元素；
    2. 彻底清空局内所有枪械/配件/工具栏物品；
    3. 从 SQLite 读取快照，还原原背包、护甲、副手、血量、经验、游戏模式；
    4. **统一传送至全局大厅 `globalLobby.spawn`**（若 OP 尚未执行 `/game setlobby`，则安全兜底回快照记录的原坐标并向控制台输出警告日志）；
    5. 将快照标记为 `RESTORED` 并删除。
  - **断线重连 / 服务器崩服自愈**：
    - `PlayerDisconnectEvent`：释放玩家的房间或编辑会话，按需重算房间人数/胜负，**但保留 SQLite 中 `ACTIVE` 快照**。
    - `PlayerJoinEvent`：上线时检查 `player_snapshots` 中的 `ACTIVE` 记录，先解码校验整份快照，再清理临时物品、还原背包与基础状态。房间恢复回全局大厅，选点按原上下文恢复。服务端确认玩家数据持久化后才删除快照，失败时保留快照待排查。

---

## 7. 团队死斗战斗规则与 TaCZ-Bedrock 专项适配

### 7.1 伤害拦截、击杀归属与无缝复活流程

1. **BDS 伤害入口**：`ActorHurtEvent` 不覆盖所有原生路径。玩家使用已导出的 `Player::$_hurt`，非玩家补拦 `Actor::hurt`。这些是 BDS 伤害层的判定，不能代替历史 TaCZ 配对补丁的命中前授权。
   - 房内未到战斗阶段的玩家、复活等待的玩家以及受保护大厅中的玩家不参与 PvP；正常世界中不受 GameMOD 管理的玩家保留原版规则。
   - 若处于 `InGame`：
     - 解析真实攻击者：从 `ActorDamageSource` 提取伤害实体 ID 与所属者 ID，交叉校验弹体的发射者、房间、回合及出生代次，不以命中时手上的枪代替发射记录。
     - **友军免伤**：同队且禁用友伤时拒绝伤害；`ffa` 不以队伍决定敌我。
     - **出生无敌保护**：当前 tick 尚在保护窗口时拒绝受保护者遭到攻击；受保护玩家主动攻击他人或实际发射弹体会提前结束自己的保护。
     - **记录助攻与脱战计时**：写入 `victim.recentDamagers`（保留最近 `assistWindowSec` 内伤害记录），更新 `victim.lastDamagedTick`。
     - **致死拦截（不进入原版死亡流程）**：当插件判定为竞技死亡时：
       1. 不调用原版致死伤害，从而避免进入原版死亡和掉落流程；
       2. 立即把 `victim` 设为 `alive = false`，恢复满血以避免客户端血条抖动，用短暂受伤动画提示（不发原版死亡动画包，避免客户端切入死亡流程）；
       3. 调用 `HologramLib::playerVisibility().setHidden(victimName, true)` 隐身并短暂固定视角/冻结移动，向受害者显示 Title：`§c你被 [击杀者] 击杀` / `§e等待复活（点击指南针可切换下次配装；爆破等待下一回合）`；
       4. 结算击杀者 `+1` 击杀、更新连杀、队伍比分 `+1`、给助攻窗口内其他友军 `+1` 助攻、向全房推送 Killfeed；若启用 `bonusMagOnKill`，给击杀者补发 1 个对应弹匣备弹；
       5. 检查是否达到 `targetScore`，若达到立即转入 `Ending`；否则注册 `respawnDelaySec` 后执行智能复活。
2. **智能防堵复活点选点算法（`SpawnSelector`）**：
   - 对己方出生点池中的每个候选点 $p_i$ 计算得分：
     $$S(p_i) = \min_{e \in \text{AliveEnemies}} \text{dist}(p_i, e) \times 1.0 - \text{recentUsedPenalty}(p_i) - \text{enemyLoSPenalty}(p_i)$$
   - 优先选择距离所有存活敌人最远、且最近 5 秒未被连续使用的点位；若仅配置了 1 个复活点则直接使用并依赖 `spawnProtectionSec (2.5s)` 防止落地秒杀。
3. **呼吸回血与体力锁定**：
   - 房间 10 tick（0.5s）心跳中检查存活玩家：锁定满饱食度（确保持续疾跑）；若 `currentTick - lastDamagedTick >= regenDelaySec * 20` 且未满血，按 `regenHpPerSec * 0.5` 平滑回血。

### 7.2 局内 FPS 专属 HUD（全量由配套客户端接管）

- **全量客户端 HUD 呈现（不再使用 HologramLib `ISidebar` / `IBossBar`）**：所有进入服务器的玩家均已通过配套客户端强制握手。局内由服务端统一下发结构化 `MatchHudStatePacket` / `KillFeedEventPacket` / `ScoreboardSyncPacket` / `RoomLatencySyncPacket`，**交由配套客户端原生绘制顶部比分与模式进度条、右上角 COD 风格 Kill Feed（含 TaCZ 枪械剪影与爆头图标）、按住 `Tab` 全房实时战绩板、准星命中反馈（HitMarker）与常驻 `Ping` 状态条**（详见 [14.5](#145-rtt-网络延迟与遥测系统端到端精确测量--全房可见) 与 [14.6](#146-局内-fps-专属-hud-与-hologramlib-配置规则)）。服务端不再向玩家推送侧边栏与 BossBar。

### 7.3 TaCZ-Bedrock 专项接入与防护要点

| 专项议题 | 处理策略 |
| --- | --- |
| **子弹/爆炸物破坏地图与爆炸击退隔离** | 现阶段（`TaCZ 1.2.0-beta.1`）仍建议在纯对战服配置中关闭碎玻璃、爆炸破坏和点火，同时 GameMOD 已通过 `Explosion::explode` / `ExplosionStartedEvent` / `Level::$destroyBlock` / `BlockSource::$setBlock` 对房间边界与受保护大厅做区域防护。由于上游 TaCZ 明确不再提供专属的爆炸前置事件（原 `#2`），GameMOD 在服务端自行落地双层方案（全走 `MCAPI`，不强迫混合服全局关炸）：① **局部防炸/防点火**：Hook `MCAPI ExplodeComponent::explode(Actor&, Vec3 const&)`，凡 `actor` 为房间内 `ShotStamp` 弹体或爆炸球体与任一受保护区域（房间/大厅）相交，执行前动态将 `mBreaksBlocks = false`、`mCausesFire = false`，保留爆炸特效与音效且不影响野外/生存区正常爆炸；② **友伤/无敌/致死免爆炸击退**：`AmmoExplosion` 扣血仍由 `Player::$_hurt` 拦截，针对其随后独立调用的 `lerpMotion + sendMotionPacketIfNeeded`，在 `Player::$_hurt` 拒伤/致死拦截时记录受保护玩家的原速度 `savedPosDelta`，并在 `SetActorMotionPacket` 发送入口拦截冲量包并回滚 `StateVectorComponent::mPosDelta`（详见 [14.4 节](#144-与-tacz-官方正式-sdkbeta2的对齐接入规划)）。 |
| **爆头与击杀武器识别（Kill Feed 图标源）** | 现阶段（`TaCZ 1.2.0-beta.1`）在子弹生成 Hook（`CommandUtils::spawnEntityAt`）时从发射者主手 NBT 锁定 `weaponName`、`GunId` 与可选涂装 `GunDisplayId` 存入 `ShotStamp`，已可直接驱动配套客户端绘制**枪包自带 2D `hud` 枪械剪影图标**（详见 [14.6 节](#146-局内-fps-专属-hud-与-hologramlib-配置规则)）。爆头标志方面，当前发布的 `beta.1` 尚未导出事件接口，GameMOD 不以伤害倍数猜测爆头；待 TaCZ 官方发布含 `dev` SDK 的正式版后，通过 `EntityHurtByGunEvent::Pre::isHeadShot()` 接入权威爆头判定。 |
| **禁止房内拾取/丢弃/交互** | 监听 `PlayerPickUpItemEvent`、丢弃物品包、`PlayerInteractBlockEvent`（阻断打开地图装饰箱子、工作台、TaCZ 枪匠台），房间内设为 `GameType::Adventure` 冒险模式，防止任何地图污染。 |
| **敌我阵营辨识** | 启用 `equipTeamArmorMarker` 时，给头盔槽强制穿戴不可脱下的红/蓝染色皮革帽（附带不可破坏与自定义名），并在聊天/计分板/悬浮名显示队色前缀；同时评估对 TaCZ 爆头伤害的护甲减伤影响（必要时保持无护甲减伤或统一红蓝双方完全等价护甲值，保证公平）。 |

---

## 8. 配置文件格式与 SQLite 数据库 Schema

所有数据文件统一位于 `plugins/GameMOD-Tacz/`（由 `NativeMod::getDataDir()` 与 `getConfigDir()` 管理）：

```text
plugins/GameMOD-Tacz/
├── config/
│   └── config.json          # 全局配置（全局大厅、默认规则、UI策略、TaCZ适配、测试开关）
└── data/
    ├── rooms/
    │   ├── 攻坚训练场.json   # 每个房间独立 JSON，方便单图备份、迁移与热管理
    │   └── 靶场.json
    ├── armory.json          # 管理员上架的裸枪 / 成品枪 / 配件白名单 / 战术道具
    ├── kits.json            # 管理员预设套装（含可选预览箱坐标）
    ├── shop.json            # (规划中 M8) 枪械商城与物资中心商品目录（价格、币种、前置解锁、限购）
    └── game.db              # SQLite3（WAL 模式：偏好 / 玩家方案 / 防崩快照 / 战绩 / 解锁与交易流水）
```

### 8.1 `config/config.json`

```json
{
  "schemaVersion": 1,
  "commandPrefix": "game",
  "language": "zh_CN",
  "globalLobby": {
    "configured": false,
    "spawn": {
      "dimension": 0,
      "x": 0.5,
      "y": 65.0,
      "z": 0.5,
      "yaw": 0.0,
      "pitch": 0.0
    },
    "protectLobby": true,
    "healOnReturn": true,
    "giveLobbyCompass": false
  },
  "clientMod": {
    "enforceClientMod": true,
    "minProtocolVersion": 1,
    "handshakeTimeoutMs": 5000,
    "telemetryProbeIntervalMs": 1000,
    "inGameProbeIntervalMs": 500,
    "scoreboardSyncIntervalMs": 1000,
    "maxClientPacketsPerSec": 30
  },
  "loadout": {
    "maxCustomSlotsPerPlayer": 5,
    "strictAttachmentWhitelist": true,
    "autoProvideAmmo": true
  },
  "defaults": {
    "maxPlayers": 16,
    "minPlayers": 2,
    "countdownSec": 10,
    "waitTimeoutSec": 120,
    "targetScore": 50,
    "matchDurationSec": 600,
    "respawnDelaySec": 3,
    "spawnProtectionSec": 2.5,
    "regenDelaySec": 5.0,
    "regenHpPerSec": 4.0,
    "friendlyFire": false,
    "allowJoinInProgress": true,
    "enforceTeamBalance": true
  },
  "tacz": {
    "blockExplosiveTerrainDamage": true,
    "blockBulletGlassBreak": true,
    "provideSpareAmmoInBoxes": false,
    "defaultAmmoBoxLevel": 1,
    "gunItemId": "tacz:modern_kinetic_gun",
    "attachmentItemId": "tacz:attachment",
    "ammoItemId": "tacz:ammo",
    "ammoBoxItemId": "tacz:ammo_box"
  },
  "hologramLib": {
    "minApiVersion": 76544,
    "enableSetupVisuals": true
  },
  "debug": {
    "verboseLog": false,
    "enableTestHooks": false
  }
}
```
> 注：`76544` 即 HologramLib API 门槛 `0x012B00`；不代表旧版 HologramLib 已验收。全面迁至配套客户端原生 UI 后，移除原 `ui` 箱子/表单切换项及 `hologramLib.enableSidebar` / `enableBossBar` / `enableContainerPreview`，HologramLib 仅保留 OP 选点 3D 可视化、复活隐身与受击效果。

### 8.2 `data/rooms/攻坚训练场.json`

```json
{
  "schemaVersion": 1,
  "id": "攻坚训练场",
  "displayName": "攻坚训练场",
  "mode": "td",
  "enabled": true,
  "maxPlayers": 16,
  "minPlayers": 2,
  "countdownSec": 10,
  "waitTimeoutSec": 120,
  "gatherPoint": {
    "dimension": 0,
    "x": 1000.5,
    "y": 72.0,
    "z": 1000.5,
    "yaw": 90.0,
    "pitch": 0.0
  },
  "rolePoints": {
    "red_spawn": [
      { "dimension": 1, "x": 120.5, "y": 65.0, "z": 80.5, "yaw": 0.0, "pitch": 0.0 },
      { "dimension": 1, "x": 124.5, "y": 65.0, "z": 80.5, "yaw": 0.0, "pitch": 0.0 }
    ],
    "blue_spawn": [
      { "dimension": 1, "x": 120.5, "y": 65.0, "z": 160.5, "yaw": 180.0, "pitch": 0.0 },
      { "dimension": 1, "x": 124.5, "y": 65.0, "z": 160.5, "yaw": 180.0, "pitch": 0.0 }
    ]
  },
  "bounds": {
    "enabled": true,
    "dimension": 1,
    "minX": 90.0,
    "minY": 55.0,
    "minZ": 60.0,
    "maxX": 160.0,
    "maxY": 110.0,
    "maxZ": 180.0,
    "outOfBoundsGraceSec": 5
  },
  "rules": {
    "targetScore": 50,
    "matchDurationSec": 600,
    "endingDurationSec": 8,
    "respawnDelaySec": 3,
    "spawnProtectionSec": 2.5,
    "regenDelaySec": 5.0,
    "regenHpPerSec": 4.0,
    "friendlyFire": false,
    "allowJoinInProgress": true,
    "jipMaxProgressRatio": 0.75,
    "enforceTeamBalance": true,
    "afkKickSec": 45,
    "emptyTeamForfeitSec": 15,
    "assistWindowSec": 5,
    "refillAmmoOnRespawn": true,
    "bonusMagOnKill": true,
    "equipTeamArmorMarker": true
  }
}
```
> 示例展示了「集结区在主世界 (`dimension: 0`)，战场在下界 (`dimension: 1`)」的完全跨维度配置能力。

### 8.3 `data/armory.json` 与 `data/kits.json`

```json
// data/armory.json
{
  "schemaVersion": 1,
  "items": [
    {
      "id": "m4a1_bare",
      "category": "primary",
      "subCategory": "AR",
      "displayName": "§fM4A1 卡宾枪 (裸枪)",
      "iconKey": "",
      "lore": ["§7口径: 5.56x45mm", "§a支持全部 6 槽自由改枪"],
      "isBareGun": true,
      "allowModify": true,
      "taczEntityId": "tacz:m4a1",
      "defaultAmmoId": "tacz:556x45",
      "defaultAmmoStacks": 3,
      "allowedAttachmentIds": [],
      "rawItemNbtB64": "<Base64(BinaryNBT)>",
      "enabled": true
    },
    {
      "id": "m4a1_cqb_preset",
      "category": "primary",
      "subCategory": "AR",
      "displayName": "§bM4A1 近战特化版",
      "iconKey": "",
      "lore": ["§7预装: 红点瞄具 + 消音器 + 垂直握把", "§e支持在此基础上二次改造"],
      "isBareGun": false,
      "allowModify": true,
      "taczEntityId": "tacz:m4a1",
      "defaultAmmoId": "tacz:556x45",
      "defaultAmmoStacks": 3,
      "allowedAttachmentIds": [],
      "rawItemNbtB64": "<Base64(BinaryNBT)>",
      "enabled": true
    },
    {
      "id": "scope_acog",
      "category": "attachment",
      "subCategory": "SCOPE",
      "attachmentSlot": "scope",
      "displayName": "§eACOG 4x 光学瞄具",
      "iconKey": "slot_scope",
      "lore": ["§7槽位: 瞄具 (SCOPE)"],
      "taczEntityId": "tacz:scope_acog_ta31",
      "rawItemNbtB64": "<Base64(BinaryNBT)>",
      "enabled": true
    }
  ]
}
```

```json
// data/kits.json
{
  "schemaVersion": 1,
  "kits": [
    {
      "id": "assault_default",
      "displayName": "§a标准突击手",
      "description": "M4A1 战术版 + Glock 17 + 破片手雷，适合新手与中距离交火",
      "iconKey": "hud_preset_kit",
      "isDefault": true,
      "allowCustomizeBase": true,
      "items": [
        { "hotbarSlot": 0, "armoryItemId": "m4a1_cqb_preset", "rawItemNbtB64": "<Base64>" },
        { "hotbarSlot": 1, "armoryItemId": "glock17_bare",    "rawItemNbtB64": "<Base64>" },
        { "hotbarSlot": 9, "armoryItemId": "",                "rawItemNbtB64": "<AmmoBoxBase64>" }
      ],
      "enabled": true
    }
  ]
}
```

### 8.4 SQLite Schema (`data/game.db`)

开启 `PRAGMA journal_mode=WAL;` 与 `PRAGMA synchronous=NORMAL;` 确保并发读写与崩服安全：

```sql
-- 1. 玩家终端与默认配装偏好（全面客户端原生 UI 后不再区分箱子/表单；旧列保留兼容既有库迁移）
CREATE TABLE IF NOT EXISTS player_preferences (
    uuid                TEXT PRIMARY KEY,
    last_name           TEXT NOT NULL,
    ui_style_pref       TEXT NOT NULL DEFAULT 'client', -- 固定 'client'（历史列兼容，不再切箱子/表单）
    last_build_platform INTEGER NOT NULL DEFAULT -1,    -- BuildPlatform enum int
    last_loadout_ref    TEXT NOT NULL DEFAULT '',       -- 上次使用的配装引用
    updated_at          INTEGER NOT NULL
);

-- 2. 玩家自定义配装方案（每人 1..5 槽，支持裸枪改造与预设二次改造）
CREATE TABLE IF NOT EXISTS player_loadouts (
    uuid           TEXT NOT NULL,
    slot_index     INTEGER NOT NULL CHECK (slot_index BETWEEN 1 AND 5),
    name           TEXT NOT NULL,
    source_type    TEXT NOT NULL, -- 'bare_gun' | 'preset_clone'
    base_kit_id    TEXT NOT NULL DEFAULT '',
    primary_json   TEXT NOT NULL DEFAULT '{}', -- CustomizedWeaponSpec JSON
    secondary_json TEXT NOT NULL DEFAULT '{}',
    melee_id       TEXT NOT NULL DEFAULT '',
    tacticals_json TEXT NOT NULL DEFAULT '[]',
    updated_at     INTEGER NOT NULL,
    PRIMARY KEY (uuid, slot_index)
);

-- 3. 原背包与状态安全快照（进房/选点前先落盘，崩服重启上线自动恢复并回大厅）
CREATE TABLE IF NOT EXISTS player_snapshots (
    uuid              TEXT PRIMARY KEY,
    xuid              TEXT NOT NULL,
    player_name       TEXT NOT NULL,
    context_type      TEXT NOT NULL, -- 'room' | 'setup'（旧数据可能含 'gunsmith'）
    room_id           TEXT NOT NULL DEFAULT '',
    state             TEXT NOT NULL DEFAULT 'ACTIVE', -- 'ACTIVE' | 'RESTORED'
    inventory_nbt     BLOB NOT NULL, -- 36 格完整 BinaryNBT
    armor_nbt         BLOB NOT NULL, -- 4 格护甲 BinaryNBT
    offhand_nbt       BLOB NOT NULL, -- 副手 BinaryNBT
    health            REAL NOT NULL,
    food              INTEGER NOT NULL,
    xp_level          INTEGER NOT NULL,
    gamemode          INTEGER NOT NULL,
    origin_dim        INTEGER NOT NULL,
    origin_x          REAL NOT NULL,
    origin_y          REAL NOT NULL,
    origin_z          REAL NOT NULL,
    origin_yaw        REAL NOT NULL,
    origin_pitch      REAL NOT NULL,
    created_at        INTEGER NOT NULL
);

-- 4. 玩家个人战绩统计
CREATE TABLE IF NOT EXISTS player_stats (
    uuid           TEXT PRIMARY KEY,
    last_name      TEXT NOT NULL,
    matches_played INTEGER NOT NULL DEFAULT 0,
    wins           INTEGER NOT NULL DEFAULT 0,
    kills          INTEGER NOT NULL DEFAULT 0,
    deaths         INTEGER NOT NULL DEFAULT 0,
    assists        INTEGER NOT NULL DEFAULT 0,
    headshots      INTEGER NOT NULL DEFAULT 0,
    best_streak    INTEGER NOT NULL DEFAULT 0,
    updated_at     INTEGER NOT NULL
);

-- 5. 玩家击杀点武器解锁记录（当前已实现；可用击杀点 = kills - SUM(points_paid)）
CREATE TABLE IF NOT EXISTS player_weapon_unlocks (
    uuid        TEXT NOT NULL,
    item_id     TEXT NOT NULL,
    points_paid INTEGER NOT NULL DEFAULT 0,
    unlocked_at INTEGER NOT NULL,
    PRIMARY KEY (uuid, item_id)
);

-- 6. 历史对局记录
CREATE TABLE IF NOT EXISTS match_history (
    match_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    room_id       TEXT NOT NULL,
    mode          TEXT NOT NULL,
    winner_team   TEXT NOT NULL, -- 'red' | 'blue' | 'draw'
    red_score     INTEGER NOT NULL,
    blue_score    INTEGER NOT NULL,
    mvp_uuid      TEXT NOT NULL DEFAULT '',
    mvp_name      TEXT NOT NULL DEFAULT '',
    duration_sec  INTEGER NOT NULL,
    finished_at   INTEGER NOT NULL
);
```

> 配套客户端阶段（M7–M8）新增的 `clientMod` / `economy` 配置项、`data/shop.json` 目录格式，以及向后兼容 `player_weapon_unlocks` 的多币种钱包、消耗型物资库存和幂等交易流水表设计，见 [14.7 数据库与配置文件扩展](#147-数据库与配置文件扩展向后兼容现有-gamedb)。

---

## 9. 指令体系与权限规划

使用 LeviLamina `ll::command::CommandRegistrar` 注册主命令 `/game`（权限分级：`CommandPermissionLevel::Any` vs `CommandPermissionLevel::GameDirectors`）。

### 9.1 玩家指令（所有人可用）

| 指令 | 行为说明 |
| --- | --- |
| `/game` 或 `/game menu` | 向配套客户端下发 `OpenClientScreenPacket`，直接打开**玩家中心 / 房间大厅**（若已在房间等待区则打开等待区中枢） |
| `/game list` | 聊天栏打印所有已启用房间及着色状态：<br>· `攻坚训练场 [TDM] 16/16 满员`（`§c` 红）<br>· `靶场 [TDM] 8/16 可加入`（`§a` 绿）<br>· `核弹小镇 [TDM] 10/16 激战中(可补位)`（`§e` 黄）<br>· `货轮 [TDM] 12/16 进行中(已锁)`（`§6` 橙） |
| `/game go <roomName>` | 加入指定房间，备份原背包快照并传送至集结区（支持跨维度），发放等待区指南针工具栏 |
| `/game quit` | 退出当前房间，清空临时装备、还原原背包并统一传送回全局大厅 |
| `/game ready` | 等待区内一键切换准备 / 取消准备（未选队或未选装时提示并自动呼出配套客户端对应面板） |
| `/game ui [status]` | 查询当前连接的配套客户端协议版本、能力掩码与本机 HUD 状态（**已取消箱子/表单切换**） |
| `/game loadout` | 在等待区或大厅快捷呼出配套客户端**可视化枪匠改枪台** |
| `/game ping [player]` | 聊天栏查询本人或指定玩家的权威 `Ping` 延迟、抖动与丢包率（面向玩家统一显示为 `Ping`）；房内不传参同时列出本房全员 `Ping` |
| `/game shop` / `/game supply` | 通过配套客户端快捷打开枪械商城或个人物资中心（无箱子/表单回退） |

### 9.2 管理员指令（仅 OP 可用）

| 指令 | 行为说明 |
| --- | --- |
| `/game new <mode> <roomName> [maxPlayers=16] [minPlayers=2] [countdownSec=10] [waitTimeoutSec=120]` | 创建房间并进入选点模式（完全兼容 `/game new td 攻坚训练场 16 2 10 120`）。校验偶数人数与参数合法性 |
| `/game edit <roomName>` | 重新进入已有房间的选点模式与参数编辑（若房间正在运行会先安全中止） |
| `/game set <roomName> <key> <value>` | 修改房间规则项（`targetScore` / `matchTime` / `respawnDelay` / `friendlyFire` / `allowJip` / `maxPlayers` 等） |
| `/game save` / `/game cancel` | 校验点位并保存上线房间 / 放弃修改并还原 OP 背包 |
| `/game remove <roomName>` | 安全清空房内玩家回大厅，删除房间配置 |
| `/game force <start\|stop> <roomName>` | 强制立即开局 / 强制结束当前对局 |
| `/game setlobby` | 将 OP 当前所在**维度 + 坐标 + 朝向**设为全局大厅出生点 |
| `/game armory add <category> <id> <displayName> [bare\|preset]` | 手持物品上架到军械库（自动抓取完整 TaCZ NBT）；支持 `import-chest <category>` 批量导入目标箱内全部配件/武器 |
| `/game armory remove\|list [category]` | 下架或查看军械库条目 |
| `/game kit create\|update <kitId> <displayName> [--from inv\|chest\|hand] [--default]` | 从 OP 背包、准星所指箱子或手持物品采集物品数据并创建/更新预设套装（`--from chest` 仅作一次性采集入库，不再绑定模板箱预览） |
| `/game kit delete\|list` | 删除或列出预设套装 |
| `/game shop add\|price\|toggle\|list ...` *(规划中 M8)* | 将已上架军械库单品、套装或补给物资配置为商城商品（设置币种、价格、前置击杀/依赖与限购） |
| `/game currency give\|take\|set <player> <currency> <amount> [reason]` *(规划中 M8)* | 管理员发放/扣除竞技币或物资，强制记录 `player_economy_ledger` 审计流水 |
| `/game reload` | 热重载 `config.json`、`armory.json`、`kits.json`、`shop.json`（不中断正在进行的对局） |

---

## 10. C++ 工程目录结构与构建配置

### 10.1 目录规划 (`E:\code\LL3\Plugins\Game`)

> 标注 `*(规划中)*` 的目录为配套客户端路线（M7–M9）的演进结构；当前已实现并纳入构建的是服务端源码 `src/`、`tests/` 与 `third_party/hologramlib/`。

```text
E:\code\LL3\Plugins\Game\
├── docs/
│   ├── TECHNICAL_DESIGN.md              # 本技术设计文档（含服务端基线与配套客户端架构）
│   └── VERIFICATION.md                  # 当前与历史版本实测范围记录
├── manifest.json                        # 服务端模板：HologramLib 必需，TaCZ 可选
├── manifest-client.json                 # *(规划中 M7)* 客户端模板：platform=client，TaCZ 可选
├── version.json                         # 双端共用的构建版本、LL SDK 版本与修订号
├── xmake.lua                            # clang-cl + C++23 + LL 26.60.13 + SQLite3 + JSON（规划支持 target_type=server|client）
├── third_party/
│   └── hologramlib/
│       └── include/hologramlib/...      # 公开 ABI 头文件，不链接 HologramLib.lib
├── src-common/                          # *(规划中 M7)* 双端共享：纯协议定义/编解码、能力掩码、经济/商城共享枚举
├── src-client/                          # *(规划中 M7–M9)* 配套客户端模组
│   ├── ClientEntry.h / .cpp             # 客户端 NativeMod 入口、版本门禁、连接生命周期清理
│   ├── net/                             # ClientNetSession、协议握手、RTT 主动探针、快照缓存
│   ├── ui/                              # ModalScene 宿主、玩家中心、可视化枪匠台、商城、物资中心
│   ├── hud/                             # FPS HUD（顶部比分条 / Kill Feed / Tab 战绩板 / RTT 遥测条）
│   └── integration/                     # TaCZ Client SDK 软联动（/DELAYLOAD:tacz.dll，实时属性快照）
├── src/                                 # 当前服务端业务与核心实现（演进期共用或逐步拆分至 src-server/）
│   ├── mod/
│   │   ├── Entry.h / Entry.cpp          # NativeMod 入口 (load / enable / disable / unload) + ABI 版本校验
│   │   └── MemoryOperators.cpp          # LeviLamina 统一内存分配运算符
│   ├── core/
│   │   ├── Types.h                      # Location / ArenaBounds / GlobalLobbyConfig
│   │   ├── Config.h / Config.cpp        # config.json 读写与热重载
│   │   ├── Base64.h / Base64.cpp        # BinaryNBT <-> Base64 编解码
│   │   └── Logger.h                     # 原生模组日志封装
│   ├── room/
│   │   ├── RoomTypes.h                  # RoomConfig / RoomState / RoomPlayer / MatchRules
│   │   ├── Room.h / Room.cpp            # 单房状态机、玩家进退、准备/超时/倒计时、JIP、AFK
│   │   └── RoomManager.h / .cpp         # 多房注册表、玩家->房间映射、统一清理
│   ├── mode/
│   │   ├── IGameMode.h                  # 玩法模式策略接口
│   │   ├── TeamDeathmatchMode.h / .cpp  # TDM 实现（计分/胜负/MVP）
│   │   ├── ObjectiveRules.h / .cpp      # DOM / SND / FFA 规则机
│   │   ├── SpawnSelector.h / .cpp       # 远离敌人 + 防重复 + 视线暴露选点算法
│   │   └── SpawnVisibility.h / .cpp     # 基于方块碰撞视线的出生点暴露采样
│   ├── setup/
│   │   ├── SetupSession.h / .cpp        # 选点会话、工具栏、撤销栈、点位校验
│   │   └── SetupVisualizer.h / .cpp     # HologramLib 3D 悬浮字/朝向箭头/边界框渲染
│   ├── armory/
│   │   ├── LoadoutTypes.h               # ArmoryItem / PresetKit / PlayerCustomLoadout
│   │   ├── PackJson.h / TaczPackCatalog.* # TaCZ 枪包解析与兼容/弹容索引
│   │   ├── TaczNbtCodec.h / .cpp        # ItemStack <-> BinaryNBT + TaCZ GunId/Attachment* 解析合成
│   │   ├── WhitelistAuditor.h / .cpp    # 配件白名单 + Count 规范化 + 反篡改审计
│   │   ├── WeaponProgression.h          # 击杀点查询与解锁门面
│   │   ├── GunsmithSandbox.h / .cpp     # 沙盒隔离逻辑（官方 TaCZ 下等待正式授权接口保持关闭）
│   │   └── ArmoryManager.h / .cpp       # 军械库与预设套装管理 + 箱子批量导入
│   ├── economy/                         # *(规划中 M8)* 枪械商城目录、物资中心库存、原子交易服务
│   ├── net/                             # *(规划中 M7)* 服务端自定义包网关、强准入握手校验、Peer 延迟采样与 HUD 广播
│   ├── ui/
│   │   ├── UiTypes.h                    # ClientDeviceCategory / UiStylePreference / ViewModels
│   │   ├── DeviceDetector.h / .cpp      # BuildPlatform + InputMode 检测（供配套客户端布局/缩放适配）
│   │   ├── IUiRenderer.h                # 客户端视图渲染抽象接口
│   │   ├── ClientNativeUiRenderer.*     # 下发结构化 ViewModel 给配套客户端（全面取代原 Chest/Form 渲染器）
│   │   ├── GameUi.h / .cpp              # 视图组装与通用操作回调编排
│   │   └── UiRouter.h / .cpp            # 准入校验与渲染路由（强制收口至配套客户端；旧原型 Chest/Form 代码随 M7 移除）
│   ├── hud/
│   │   └── HudService.h / .cpp          # 纯数据包驱动配套客户端 FPS HUD（不再推送 ISidebar/IBossBar）
│   ├── combat/
│   │   ├── CombatEngine.h / .cpp        # 原生伤害拦截、友伤、助攻、复活、呼吸回血
│   │   └── ArenaProtector.h / .cpp      # 越界检测、防破坏/爆炸拦截、防丢弃与防容器交互
│   ├── storage/
│   │   ├── JsonStorage.h / .cpp         # 房间 / 军械库 / 套装 / 商城原子写盘
│   │   ├── SqliteDb.h / .cpp            # SQLite 连接与迁移管理 (WAL)
│   │   └── PlayerSnapshotStore.h / .cpp # 原背包快照落盘、归还全局大厅、崩服自愈
│   ├── command/
│   │   └── GameCommand.h / .cpp         # /game 完整指令树与补全
│   └── integration/
│       ├── HologramLibFacade.h / .cpp   # 单例获取、ABI 检查、降级容错
│       ├── TaczAdapter.h / .cpp         # TaCZ 存在性探测、容器读取、武器名与弹药补给
│       ├── TaczCombatPolicy.h / .cpp    # 原生战斗策略占位（待官方 SDK 事件）
│       └── TaczRuntimePolicy.h / .cpp   # 原生沙盒准入占位（待官方 SDK 授权）
└── tests/
    ├── unit/                            # C++ 离线单元测试（规则 / 选点 / 持久化 / 协议编解码）
    └── e2e/                             # Be.D.D. 0.4.0 + bedboo 自动化测试套件 (Node.js 24+)
        ├── package.json
        ├── scripts/
        │   └── deploy-mod.ps1           # 部署服务端 DLL（规划同步支持客户端 DLL 至测试克隆）
        ├── lib/
        │   ├── bedd-client.mjs          # 封装 BeDD WebSocket (kind=server / kind=client)
        │   ├── bot-swarm.mjs            # 封装 bedboo 多机器人连接池 (offline + nethernet)
        │   ├── ll-custom-packets.mjs    # 协议包协商辅助
        │   └── real-client.mjs          # 真实客户端启停与状态等待封装
        └── specs/                       # 建房、UI、菜单配装、实弹、多模式、预览与双端客户端用例
```

### 10.2 构建和版本校验

- [构建配置](<../xmake.lua>) 固定使用 LeviLamina `26.60.13` SDK。当前默认构建 `server` 目标（`clang-cl` + C++23，`LL_PLAT_S`）；HologramLib 通过公开头文件和运行时 ABI 接入，不链接其导入库。引入配套客户端时参考相邻项目 `ServerListEnhancer` 增加 `target_type=server|client` 配置开关，两端**串行配置并分别打包**到 `bin/GameMOD-Tacz/`，避免混合目标宏与中间产物。
- [版本记录](<../version.json>) 使用 `version`、`leviLaminaVersion`、`revision`。打包器核对 SDK 版本一致，按「`LL主版本.LL次版本.(LL补丁版本 × 1000 + 修订号)`」生成的身份须与 `version` 一致。当前 `26.60.13`、修订 `1` 对应 `26.60.13001`。服务端与客户端模组共用同一版本号与协议协商版本。
- 打包器将构建身份填入[清单模板](<../manifest.json>)（及规划中的客户端清单 `manifest-client.json`）。服务端声明 `HologramLib` 为必需、`tacz` 为可选；客户端声明 `platform: "client"`、`tacz` 为可选（搭配 `/DELAYLOAD:tacz.dll` 实现未装枪包环境亦可运行基础大厅与延迟测试）。
- **双端部署方式与分发**：配套客户端只包含展示界面、FPS HUD 与网络探针，**玩家无需安装 HologramLib**，但必须安装 `GameMOD-Tacz-Client`（并建议安装匹配的 TaCZ 与枪包）；**M7+ 强制配套客户端模式下，未安装或版本不匹配的客户端一律拒绝进服，不做回退**。

---

## 11. 基于 Be.D.D. 0.4.0 + bedboo 的 AI 自动化测试方案

> 本章节基于 [Be.D.D. 官方文档](https://levimc.org/zh-Hans/tutorials/automate/bedd/)、[Be.D.D. 世界模式](https://levimc.org/zh-Hans/BeDD/guide/modes.html)、[Be.D.D. WebSocket 接口](https://levimc.org/zh-Hans/BeDD/reference/websocket.html)、[bedboo 驱动指南](https://levimc.org/zh-Hans/bedboo/guide/bedd.html) 及本机环境实测编制。

### 11.1 本机已就绪环境核查结果

已确认当前开发机环境状态：
- **Be.D.D. 路径与版本**：`C:\Users\WLK-GAMES\AppData\Local\Programs\BeDD\BeDD.exe`
  - `Be.D.D. 0.4.0`（`protocol 2`，编译基线 `game 1.26.60, LeviLamina 26.60.7`）
  - 数据根目录：`C:\Users\WLK-GAMES\AppData\Local\BeDD`
- **LeviLauncher 客户端克隆目标**：基岩版 `1.26.60.05`（Windows GDK）和 LeviLamina `26.60.13`；在专用克隆安装官方 TaCZ beta.1 与匹配枪包。
- **BeDD 托管专用服目录**：`C:\Users\WLK-GAMES\AppData\Local\BeDD\servers` 当前为空，待测试环境初始化脚本创建专用测试服（例如命名为 `tacz-e2e`）。

### 11.2 为什么必须采用「Be.D.D. 真客户端 + bedboo 无头机器人」混合拓扑？

结合 Be.D.D. 0.4.0 与 Minecraft `1.26.60` NetherNet 协议特性，单靠纯真客户端多开测试多人枪战房间存在一个**核心限制**：
- 官方明确说明：真实客户端经 NetherNet 联机需走 Microsoft 在线信令，**同一台电脑共用同一账号时不可同时开多个真客户端加入同一服务器**（否则会触发 `Blaze` / `Multiplayer Connection Failed … NetherNet` 互相顶号，且真客户端联机需加 `--exclusive-signaling`）。
- 同时，枪战小游戏最少需要 **2~4 名并发玩家**才能测试选队平衡、准备条件、120 秒强制均分、友军免伤、击杀积分、智能选点复活与中途补位！

因此，本项目设计**官方生态原生互补的混合测试架构**：

```mermaid
flowchart LR
    RUNNER["Node.js 24 测试编排器 / AI Agent<br/>(tests/e2e)"]

    subgraph BDS["Be.D.D. 托管 BDS (servers/tacz-e2e)<br/>online-mode=false, transport=nethernet, 127.0.0.1:19140"]
        MODS["mods/: BeDD-server + HologramLib +<br/>TACZ-Bedrock + URDE + GameMOD-Tacz.dll"]
        SWS["Server WebSocket (kind=server)<br/>command / server / timescale"]
    end

    subgraph REAL["Be.D.D. 真实客户端 (slot 1: 1.26.60.05-1)<br/>mode=ClientServer, 装有 TaCZ-Bedrock 客户端"]
        CWS["Client WebSocket (kind=client)<br/>bedboo操作 / UI树 / 模拟输入 / tap"]
    end

    subgraph BOTS["bedboo 离线协议机器人池 (Bot_Red2, Bot_Blue1, Bot_Blue2)<br/>transport=nethernet, auth=offline, version=1.26.60"]
        B1["Bot 1..N"]
    end

    RUNNER -- "发控制台指令 / 调 timescale=10 / 查在线列表" --> SWS
    RUNNER -- "操控真实玩家(OP/PC玩家): 配套客户端 ModalScene 交互、look/button 实弹射击" --> CWS
    RUNNER -- "并发控制多玩家选队/准备/移动/退房/断线" --> BOTS
    REAL <-- "NetherNet 127.0.0.1" --> BDS
    BOTS <-- "NetherNet 127.0.0.1" --> BDS
```

**分工优势**：
1. **服务端 WebSocket (`kind: "server"`)**：无需模拟控制台输入即可同步执行 `{ op: "command", command: "..." }` 并拿到结构化 `output[]`；最关键的是可通过 `{ op: "timescale", scale: 10 }`（范围 `0.05..20`）把 **120 秒等待超时**压缩到 **12 秒内**完成真实验证！
2. **1 个 Be.D.D. 真实客户端 (`slot 1`)**：扮演主力视角玩家（可充当 OP 建房选点，也可充当普通 PC 玩家），用于验证 HologramLib 虚拟箱子、只读套装预览、原生表单切换、侧边栏/Boss 条、3D 悬浮字和官方 TaCZ 实弹射击。
3. **1~N 个 `bedboo` 离线协议机器人**：以独立玩家名连接同一 `127.0.0.1` 的 `online-mode=false` BDS，不受 Microsoft 账号单会话限制，低内存高并发模拟队友与敌手！

### 11.3 Be.D.D. 操作优先级与 AI Token 优化规范

严格遵守 [Be.D.D. 操作模式规范](https://levimc.org/zh-Hans/BeDD/guide/operation-modes.html)，避免不稳定像素点击与高额截图 Token 消耗：

| 优先级 | 操作层 | 适用场景 | 典型命令 |
| --- | --- | --- | --- |
| **P1（首选）** | **bedboo 操作 / 服务端 WS** | 移动、转视角瞄准、切快捷栏、开火/交互、查坐标与实体、发指令、调 `timescale`、抓数据包（`tap`） | `world`, `look`, `input`, `slot`, `button`, `send`, `stack`, `join`, `command`, `timescale` |
| **P2（次选）** | **UI 控件树 (`ui`)** | 读取和点击原生表单（`SimpleForm`/`CustomForm`）、箱子界面按钮、确认弹窗（`Trust this server?`） | `{ op: "ui" }` 获取 `[eN]` ref -> `{ op: "ui", action: "click", ref: "e1" }`（仅数百字符，不依赖窗口分辨率） |
| **P3（兜底）** | **模拟输入与截图 (`input` / `screenshot`)** | 仅当 TaCZ 自定义渲染界面或 HologramLib 3D 悬浮字/箱子渲染视觉异常、UI 树无法表达时按需使用 | `key`, `mouse`, `screenshot`（建议 `format: "jpeg"` + `region` 裁切，仅在断言失败或视觉抽检时抓取） |

### 11.4 关键避坑清单（针对本插件 + TaCZ + HologramLib）

1. **必须传 `--allow-firewall-prompt` 启动多模组测试服**：
   - Be.D.D. 文档明确规定：`BeDD.exe server start <name>` 一旦检测到 `mods\` 下存在除 `BeDD-server` 外的其他模组，会为避免 Windows 防火墙弹窗而**拒绝启动**。
   - 本插件测试服必须安装 `BeDD-server` + `HologramLib` + `TACZ-Bedrock` + `URDE` + `GameMOD-Tacz`，因此启动脚本**必须传入 `--allow-firewall-prompt`**，同时通过 `server init` 默认的 `server-ip=127.0.0.1` 与 `BeDD-server` 的 `"loopbackOnly": true` 保证仅本机回环暴露。
2. **测试服 LeviLamina 版本对齐**：
   - `BeDD.exe server init tacz-e2e` 使用 `lip` 安装 BDS 与 LeviLamina；联调前核对测试服为 BDS `1.26.60.6` 和 LeviLamina `26.60.13`，确认 HologramLib 与客户端、服务端 TaCZ 都使用对应官方版，而不是旧兼容 DLL。
3. **客户端克隆独立安装客户端模组，绝不污染基础实例**：
   - 先执行 `BeDD.exe instance clone --slot 1` 生成 `1.26.60.05-1`；再把客户端版 `TACZ-Bedrock`、`URDE` 与测试枪包复制到 `(BeDD.exe instance path 1.26.60.05-1)\mods\`；并将世界模式设为 `ClientServer`：
     ```powershell
     BeDD.exe mod config 1.26.60.05-1 --world-mode ClientServer
     BeDD.exe mod config 1.26.60.05-1 --set clientWidth=1280 --set clientHeight=720
     ```
   - 保持 `BEDD_INSTANCES_DIR` 与 `%LOCALAPPDATA%\LeviLauncher\Instances` 在同一盘符，确保硬链接秒级克隆（避免跨盘 GB 级复制）。
4. **每次启动必须动态读取 `url` 与 `token`**：
   - Token 为每次启动随机生成的 64 位十六进制串；客户端/服务端均通过 `BeDD.exe ps --json` 或 `%LOCALAPPDATA%\BeDD\run\<pid>.json`（按 `kind: "server" | "client"` 与 `instance`/`name` 匹配）获取，切勿硬编码或按进程名 `Minecraft.Windows` 杀进程。
5. **时间加速 (`timescale`) 仅用于计时器验证，战斗前务必复原为 `1.0`**：
   - 验证 `Preparing (120s)` 超时强开、AFK 踢出、局时耗尽时切至 `scale: 10`；进入 TaCZ 弹道、反冲与复活交互测试前务必恢复 `scale: 1`。
6. **无头 CI / 无人值守运行设置**：
   - 若 AI 在无人值守后台跑测试，避免 30 秒无管理窗口自关，可对专用测试槽配置 `BeDD.exe mod config <instance> --set manager=false`，并在测试 `finally` 块中始终调用 `BeDD.exe stop --pid <pid>` 与 `BeDD.exe server stop tacz-e2e`。

### 11.5 分层自动化测试矩阵（`tests/`）

| 层级 | 运行耗时 | 依赖环境 | 覆盖用例 |
| --- | --- | --- | --- |
| **L0 · C++ 单元测试** | `< 3s` | 仅编译器（无需启游戏） | ① `/game new` 偶数与范围参数校验；② 五阶段状态机全分支迁移；③ `SpawnSelector` 远离敌人评分算法；④ `WhitelistAuditor` 配件白名单校验与 `Count != 1` 篡改拦截；⑤ Base64 / JSON / SQLite 读写与快照恢复逻辑。 |
| **L1 · 服务端指令与多机器人逻辑 E2E** | `~25s` | `BeDD.exe server` + 2~4 个 `bedboo` 机器人 | ① `/game setlobby` 与 `/game new td 测试场 4 2 10 120`；② 单数上限 `/game new td 错误房 3` 被拒绝；③ 4 名机器人入房、选队平衡限制（3 人无法全挤红队）；④ `/game list` 满员红色/可加入绿色输出校验；⑤ 开启 `timescale: 10` 验证 120s 等待超时强制均分与赋予默认套装；⑥ 中途 `/game quit` 及断线重连后**原背包恢复 + 强制传回全局大厅**；⑦ 跨维度（主世界集结区 -> 下界战场）传送坐标校验。 |
| **L2 · 配套客户端界面、选队与枪匠改枪 E2E** | `~60s` | `BeDD.exe server` + 1 个装有 `GameMOD-Tacz-Client` 的 `BeDD` 真客户端 (`slot 1`) + 1 个注册协议包的 `bedboo` 对手 | ① 验证大厅玩家中心、等待区选队/准备与预设套装客户端详情预览（含受保护大厅手持 3D 锁定检视与原库存不变）；② 验证可视化枪匠台预设二次改造与裸枪 6 槽装配、白名单校验与持久化（不再测试任何箱子/表单 UI）；③ 验证开局 `OpenClientScreenPacket(CloseAll)` 关闭残留面板，客户端 FPS HUD 正常接管。 |
| **L3 · TaCZ-Bedrock 实战交火 E2E** | `~60s` | 同 L2（服务端与客户端均加载 `TACZ-Bedrock` + 默认枪包） | ① 开局收到完整 NBT 的 TaCZ 枪械与自动配发弹药；② 对同队机器人开火验证**友军免伤**；③ `look` 瞄准敌对机器人并 `button: attack/use` 实弹击杀，验证击杀数/比分更新、Killfeed、**无原版死亡界面**、3 秒后安全选点复活与 2.5s 出生保护；④ 脱战 5 秒验证呼吸回血；⑤ 达成目标击杀后进入 `Ending` 播报 MVP，8 秒后全员恢复原背包并统一传送回全局大厅。 |
| **L4 · 配套客户端双端联动、硬准入与遥测 E2E** *(规划中 M7–M9)* | `~90s` | 服务端部署 `GameMOD-Tacz`；`slot 1` 同步部署 `GameMOD-Tacz-Client`；另有未注册模组包的 `bedboo` 对照客户端与已注册测试协议包的 `bedboo` 对手 | ① **硬性拒入验证**：未装配套客户端（未注册必需包或版本不匹配）的连接在进服/握手阶段直接被拒入并断开（无 Chest/Form 回退）；② 验证双端握手、目录增量同步与多人联调；③ 验证玩家中心、可视化枪匠台改枪提交与防篡改、商城幂等购买（连点不双扣）与物资中心扣减；④ 验证 `TelemetryPing/Pong` 与 `NetworkPeer` 聚合 RTT（含 `/game ping` 与 Tab 战绩板显示）；⑤ 验证客户端专属 FPS HUD 全量接管对局展示（Kill Feed / Tab 战绩板 / 模式条），且不再依赖或回退到服务端侧边栏/BossBar。 |

### 11.6 测试环境一键初始化与编排脚本骨架

#### 1) 环境初始化 (`tests/e2e/scripts/env-setup.ps1`)

```powershell
# 1. 初始化 BeDD 专用测试服（自动分配 19140+ 端口，关闭 online-mode，启用 nethernet 与 cheats）
BeDD.exe server init tacz-e2e `
  --set online-mode=false `
  --set transport=nethernet `
  --set allow-cheats=true `
  --set difficulty=normal `
  --set gamemode=survival

$serverDir = (BeDD.exe server path tacz-e2e).Trim()
Write-Host "Server dir: $serverDir"
# 注：在此将编译好的 GameMOD-Tacz.dll、HologramLib、TACZ-Bedrock(服务端)、URDE(服务端) 部署到 "$serverDir\mods\"

# 2. 克隆真实客户端槽位 1 并配置 ClientServer 模式
BeDD.exe instance clone --slot 1
$clientInst = (BeDD.exe instance list --json | ConvertFrom-Json | Where-Object { $_.slot -eq 1 }).name
$clientDir  = (BeDD.exe instance path $clientInst).Trim()
BeDD.exe mod config $clientInst --world-mode ClientServer
BeDD.exe mod config $clientInst --set clientWidth=1280 --set clientHeight=720
# 注：在此将客户端版 TACZ-Bedrock、URDE 与枪包同步到 "$clientDir\mods\"
```

#### 2) Node.js 24 端到端测试编排示例 (`tests/e2e/specs/01-room-lifecycle.test.mjs`)

```js
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import bedboo from 'bedboo';

// 通用 BeDD WebSocket RPC 封装
async function connectBeDD(url, token) {
  const ws = new WebSocket(`${url}?token=${token}`);
  const pending = new Map();
  let nextId = 1;
  ws.onmessage = (ev) => {
    if (typeof ev.data !== 'string') return;
    const msg = JSON.parse(ev.data);
    pending.get(msg.id)?.(msg);
    pending.delete(msg.id);
  };
  await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
  return {
    call: (op, fields = {}) => new Promise((res, rej) => {
      const id = nextId++;
      pending.set(id, (r) => (r.ok ? res(r) : rej(new Error(`${op}: ${r.code ?? ''} ${r.error}`))));
      ws.send(JSON.stringify({ id, op, ...fields }));
    }),
    close: () => ws.close(),
  };
}

// 1. 启动托管测试服（带 --allow-firewall-prompt 允许加载多模组）
const srvInfo = JSON.parse(execFileSync(
  'BeDD.exe', ['server', 'start', 'tacz-e2e', '--allow-firewall-prompt', '--json'], { encoding: 'utf8' }
));
const srv = await connectBeDD(srvInfo.url, srvInfo.token);

// 2. 启动 BeDD 真实客户端（独占信令锁）并接入本地测试服
const cliInfo = JSON.parse(execFileSync(
  'BeDD.exe', ['launch', '--slot', '1', '--label', 'tacz-e2e', '--exclusive-signaling', '--json'], { encoding: 'utf8' }
));
const cli = await connectBeDD(cliInfo.url, cliInfo.token);

let bot2;
try {
  // 配置全局大厅与房间测试夹具
  const lobbyRes = await srv.call('command', { command: 'game setlobby 0 0 65 0' });
  assert.equal(lobbyRes.success, true);

  // 单数人数必须被拒绝
  const badRoom = await srv.call('command', { command: 'game new td 非法房 3 2 10 120' });
  assert.equal(badRoom.success, false);

  // 客户端通过 BeDD join 直连测试服，再附加 1 个 bedboo 离线机器人组成 1v1
  await cli.call('join', { host: '127.0.0.1', port: srvInfo.port, wait: true, timeoutMs: 60000 });
  bot2 = bedboo.createBot({
    host: '127.0.0.1', port: srvInfo.port,
    username: 'E2E_Bot_2', version: '1.26.60',
    transport: 'nethernet', auth: 'offline',
  });
  await new Promise((res) => bot2.once('spawn', res));

  // 验证 120s 超时强制开局（使用服务端 timescale=10 加速至 ~12 秒）
  await srv.call('timescale', { scale: 10 });
  // ... 双方 /game go 攻坚训练场 -> 验证自动分配红蓝队 -> 倒计时归零进场 ...
  await srv.call('timescale', { scale: 1 });

  // 验证配套客户端界面呼出后读取客户端状态与 UI 栈
  const { view } = await cli.call('ui');
  assert.ok(typeof view === 'string' && view.length > 0);
} finally {
  bot2?.quit();
  cli.close();
  srv.close();
  execFileSync('BeDD.exe', ['stop', '--pid', String(cliInfo.pid)]);
  execFileSync('BeDD.exe', ['server', 'stop', 'tacz-e2e']);
}
```

### 11.7 AI 开发-验证闭环工作流

每次功能迭代或缺陷修复时，AI Agent 遵循固定闭环：
1. **编译**：`xmake f -p windows -a x64 -m release && xmake`
2. **L0 快速门禁**：运行 C++ 离线单元测试（秒级暴露逻辑/审计错误）。
3. **部署**：`deploy-mod.ps1` 将新构建的 `GameMOD-Tacz.dll` 与 `manifest.json` 同步到 `C:\Users\WLK-GAMES\AppData\Local\BeDD\servers\tacz-e2e\mods\GameMOD-Tacz\`。
4. **L1/L2/L3/L4 自动化验证**：执行 `node --test tests/e2e/specs/*.test.mjs`，全部基于结构化断言（命令回显、数据包、状态快照、玩家坐标/背包 NBT）。
5. **自动化取证**：若任一用例失败，自动收集服务端 `logs\console.log`、客户端 `logs\latest.log`、当前 `ui` 控件树文本，仅在客户端自绘 HUD/面板视觉异常时按需抓一张 `screenshot` 定位，修复后复跑至全绿。

---

## 12. `MCNAPI` 缺失符号编译门禁与 `mcapi-requests` 上报规范

在 LeviLamina 原生 C++ 开发中，BDS 头文件里的成员函数分为已导出的 `MCAPI` / `LLAPI` / `LLNDAPI` 与**未导出的 `MCNAPI`**。`MCNAPI` 在源码编写和头文件解析阶段不会报错，只有在**编译链接期（`lld-link`）才会暴露 `LNK2019: unresolved external symbol`**。

### 12.1 硬性停机与上报流程

开发过程中一旦遇到链接期 `LNK2019` 并确认命中 `MCNAPI` 符号，必须严格执行以下 5 步，**严禁私自硬编码内存偏移、手写未导出符号垫片或脏 Hook 强行绕过**：

1. **立即暂停当前特性编码与链接绕过尝试**，避免在脆弱偏移上堆砌业务代码。
2. **先查同级 `MCAPI` / `LLAPI` 合法替代**：核对同类的虚函数包装或 LeviLamina 扩展接口（例如见下表 12.2）。
3. **一次性全量清点本阶段所需缺失符号**：把待编译目标中所有可能触及的 `MCNAPI` 函数一并编出完整 `LNK2019` 清单，统一收集 **MSVC 修饰名（Mangled Name，`?...@@...`）** 与 **所需成员变量的类名**（遵守官方上限：类 + 符号合计 `<= 64` 条），避免零散多次提 Issue。
4. **按官方模板生成 `LiteLDev/mcapi-requests` Issue 草案**（参考同组织前例：[LiteLDev/mcapi-requests#352](https://github.com/LiteLDev/mcapi-requests/issues/352) 及仓库 `.github/ISSUE_TEMPLATE/request.yaml`）：
   - **前提检查**：确认公开仓库 `https://github.com/owoser/GameMOD-Tacz` 已包含最新 `README.md`。
   - **字段规范**：
     - `Title`：`Request symbols for GameMOD-Tacz`
     - `### Mod`：`https://github.com/owoser/GameMOD-Tacz`
     - `### Platform`：`Server for Windows`（或配套客户端目标缺符号时填写 `Client for Windows`；注：官方下拉枚举固定为 `Server for Windows` / `Client for Windows` / `Client for Android`）
     - `### Justification`：精炼说明模组功能、为什么必须使用这些符号、为何现有 `MCAPI`/`LLAPI` 无法替代、实测 LeviLamina 版本与 `LNK2019` 报错（**严格控制在 200 tokens 以内**）。
     - `### Classes`：仅填需要直接访问成员变量的类名（每行 1 个，无则留空）。
     - `### Symbols`：逐行粘贴 `lld-link` 报错中的精确 MSVC 修饰符号名（如 `?someFunc@SomeClass@@QEAA...`）。
5. **向维护者汇报并提交 Issue**：整理完毕后立即停下向用户展示完整符号清单与 Issue 正文，经确认（或按授权执行 `gh issue create --repo LiteLDev/mcapi-requests`）提交，待上游合并并发布新版 LeviLamina SDK 后，再执行 `xmake repo -u` 升级依赖恢复编译。

#### 标准 `mcapi-requests` 提交模板（直接复用）

```markdown
Title: Request symbols for GameMOD-Tacz

### Mod

https://github.com/owoser/GameMOD-Tacz

### Platform

Server for Windows

### Justification

GameMOD-Tacz 是基于 LeviLamina + TaCZ-Bedrock 的枪战竞技小游戏服务端插件。<此处精炼说明业务需求、为何这些函数为唯一可靠路径、已有 MCAPI 替代为何不满足；实测 LeviLamina 26.60.xx 链接报 LNK2019。总字数 ≤ 200 tokens>

### Classes

<如需访问未导出成员变量则每行填一个类名，否则留空>

### Symbols

<每行一个精确的 MSVC mangled symbol，直接取自 lld-link LNK2019 输出>
```

### 12.2 核心接口 `MCAPI` / `MCNAPI` 预审计（目标 SDK：LeviLamina `26.60.13`）

下表作为核对 `26.60.13` 头文件和链接结果的清单：服务端符号已对照 `26.60.13` 头文件并经当前构建链接校验；客户端扩展符号先核对本机已缓存的 `26.60.8` 客户端头文件与同仓参考实现（`ServerListEnhancer` / `TaCZ-Bedrock`），**`26.60.13` 客户端目标以 M7 实际 `target_type=client` 编译链接为准**。

| 业务能力 | 推荐调用的已导出符号 | 导出状态 | 需避开的相邻 `MCNAPI` 陷阱 |
| --- | --- | --- | --- |
| 跨维度带朝向传送 | `Actor::teleport(Vec3 const&, DimensionType, Vec2 const&)` | `LLAPI` | `Actor::chorusFruitTeleport` (`MCNAPI`) |
| 终端平台识别 | `Player::mBuildPlatform`（成员字段，`BuildPlatform.h`） | 字段可读 | — |
| 血量/治疗/清效果/改名 | `Actor::getHealth` / `getMaxHealth` / `heal` / `removeAllEffects` / `setNameTag` | `LLNDAPI` / `MCAPI` | — |
| 背包与快捷栏 | `Player::getInventory` / `getSelectedItem` / `getSelectedItemSlot` / `addAndRefresh` / `Mob::refreshInventory` | `LLNDAPI` / `LLAPI` | — |
| 护甲与副手读写 | `Actor::getArmor` / `getOffhandSlot` / `Player::$setArmor` / `Player::$setOffhandSlot`（虚调用 `Player::setArmor` / `setOffhandSlot`） | `LLNDAPI` / `MCAPI` | **`Actor::$setOffhandSlot` 为 `MCNAPI`**，必须经 `Player` 虚接口调用 |
| 切换冒险/生存模式 | `Player::setPlayerGameType(GameType)`（`Player::$setPlayerGameType`） | `MCAPI` | **`Player::_setPlayerGameType` 为 `MCNAPI`**，禁止调用内部下划线版 |
| 完整物品 NBT 序列化 | `SaveContextFactory::createCloneSaveContext()` + `ItemStackBase::save(SaveContext const&)` + `ItemStack::fromTag(CompoundTag const&)` + `CompoundTag::toBinaryNbt` / `fromBinaryNbt` | `MCAPI` / `LLNDAPI` | — |
| 事件与指令注册 | `ll::event::*`、`ll::command::CommandRegistrar` | `LLAPI` | 不再使用 `ll::form::SimpleForm` / `CustomForm` |
| 双端自定义包协商与收发 | `ll::network::PacketBase<T>`、`PacketHandlerBase`、`Packet::canSendTo` / `canSendToServer`、`sendTo` / `sendToServer` | `LLAPI` / `LLNDAPI` | 核心包声明 **`Optional = false`**（严格校验），保证未装配套客户端在连接阶段即被拒绝进服，不做任何降级回退 |
| 传输层 RTT 与丢包采样 | `ll::service::getNetworkSystem()` → `NetworkSystem::getPeerForUser(NetworkIdentifier const&)` → `NetworkPeer::getNetworkStatus()` | `LLNDAPI` / `MCAPI` / 纯虚 | 不读取未导出的连接内部私有结构，且须判空 `NetworkPeer*` |
| 模板箱采集入库（仅 OP 上架） | `Level::getDimension` → `Dimension::getBlockSourceFromMainChunkSource` → `BlockSource::getBlockEntity` → `BlockActor::_getMainComponent` → 组件的 `getContainer` | BDS SDK | 仅用于 `/game armory import-chest` 与 `/game kit create --from chest` 一次性采数；不对 BDS 对象使用 C++ RTTI；不写容器；不再用于箱子预览 |
| 3D 选点 / 隐身 / 无红屏受击 | 启动时校验官方 `HologramLib.dll` 的 ABI 后调用纯虚接口（`IHologramText` / `IShapeDrawer` / `IPlayerVisibility` / `IActorEffect`），不依赖 `.lib` | 官方前置 DLL | `ILocatorBar` 已移除，严禁调用；**不再调用 `IContainerMenu` / `IContainerPreview` / `ISidebar` / `IBossBar`** |
| 爆炸局部地形防炸/防点火 | `ExplodeComponent::explode(Actor&, Vec3 const&)`（读取/修改 `mBreaksBlocks`、`mCausesFire`、`mExplosionPower`） | `MCAPI` *(已核实 LL `26.60.13`)* | `ExplodeComponent::addAdditionalSaveData` / `readAdditionalSaveData` 为 `MCNAPI`，勿调用 |
| 爆炸击退运动包抑制与速度回滚 | `ServerPlayer::$sendNetworkPacket(Packet&)`、`LoopbackPacketSender::$sendToClient`、`Dimension::$sendPacketForEntity` + `SetActorMotionPacket` / `StateVectorComponent::mPosDelta` | `MCAPI` / 公开结构体 *(已核实 LL `26.60.13`)* | **`Actor::$lerpMotion`、`Actor::$sendMotionPacketIfNeeded`、`Player::$sendMotionPacketIfNeeded`、`SetActorMotionPacketPayload::$ctor` 均为 `MCNAPI`**，禁止直接 Hook 或构造 |
| *(规划中 M7)* 客户端模态宿主 | `ll::service::getClientInstance()`、`IClientInstance::getSceneFactory()`、`SceneFactory::createCommonDialogInfoScreen`、`ISceneStack::pushScreen` / `schedulePopScreen`、`UIScene::$render` / `$renderGameBehind` / `$onScreenExit` / `$onScreenEntrance` / `$handleTextChar` | `LLNDAPI` / `MCAPI` *(待 `26.60.13` 客户端编译确认)* | **`UIScene::$handleButtonPress` / `$handlePointerLocation` / `$handlePointerPressed` / `$handleRawInputEvent` 均为 `MCNAPI`**，禁止 Hook |
| *(规划中 M7)* 客户端 UI 绘制与输入 | `ll::event::BeforeUIRenderEvent` / `AfterUIRenderEvent`、`ll::event::input::{KeyInputEvent, MouseInputEvent}`、`MinecraftUIRenderContext` 虚函数（`drawText` / `fillRectangle` / `flushText` / `flushImages`） | `LLAPI` / 虚调用 *(待 `26.60.13` 客户端编译确认)* | **`MinecraftUIRenderContext::$drawText` / `$fillRectangle` / `$flushImages` 为 `MCNAPI`**，只能通过事件里的多态引用做虚调用，禁止静态 `$` Hook |

> **重点留意的高风险区（后续编码需实测验证）**：`Explosion` 爆炸破坏方块拦截、`Player` 丢弃物品/容器移动拦截、饱食度/饱和度直接属性写入（`MutableAttribute`）、`TaCZ-Bedrock` 伤害源深层追踪，以及 M7 首次启用 `target_type=client` 编译 `MinecraftUIRenderContext` 纹理绘制/字体测量接口时的符号覆盖。这些区域一旦在编译时触发任何 `MCNAPI` `LNK2019`，即刻触发 12.1 停机上报流程。

---

## 13. 分期实施路线图与开发前技术验证（Spike）

### 13.1 编码前 3 项快速技术验证（Spike，预计 0.5 天）

在写主业务代码前，优先用极小验证代码/测试服跑通 3 个外部集成未知点，避免返工：

1. **Spike-1（TaCZ-Bedrock 伤害源与防破坏实测）**：
   - 在 Be.D.D. 测试服用官方 TaCZ 实弹验证伤害归属，并区分 BDS 伤害/地形事件与 TaCZ 自身副作用。官方版没有历史补丁的权威爆头标记，验收不以伤害倍数推断爆头。
2. **Spike-2（TaCZ-Bedrock 物品 NBT 结构与改枪合成验证）**：
   - 对游戏内真实 `tacz:modern_kinetic_gun`、`tacz:attachment`、`tacz:ammo_box` 调用 `ItemStack::save()` 并导出 SNBT，确认 `Attachment*` 子标签在基岩版 `TaCZ-Bedrock` 中的精确键名与结构（验证是直接存于 `UserData` 还是嵌套 `tag` 内）。
3. **Spike-3（官方 HologramLib 与 Be.D.D. 联调）**：
   - 启动装有官方 HologramLib、TaCZ 及其前置的隔离测试服，确认公开 ABI 绑定，并验证 OP 3D 选点悬浮字/线框、复活隐身与受击效果正常。

### 13.2 里程碑交付计划

| 阶段 | 交付内容 | 自动化验收标准（Be.D.D.） |
| --- | --- | --- |
| **M0 · 脚手架与测试底座** | `xmake.lua`、`manifest.json`、HologramLib ABI 接入、SQLite/JSON 基础设施、`tests/e2e` 初始化脚本 + 3 项 Spike 结论落盘 | 插件成功加载，BeDD `ClientServer` + `bedboo` 连通 |
| **M1 · 房间与通用选点 MVP** | 全局大厅 (`/game setlobby`)、`/game new` 与通用选点工具栏（含 HologramLib 3D 可视化）、跨维度支持、五阶段状态机（含 120s 超时强开）、原背包快照与崩服自愈 | 通过 `L0` + `L1` 全部用例（含 `timescale=10` 超时强开与断线回大厅） |
| **M2 · 军械库、预设套装与白名单底座** | 军械库单品上架（裸枪/成品枪/配件白名单/箱子批量采数）、预设套装采集入库与持久化（早期验证用的临时箱子/表单原型代码在 M7 全面清理退场） | 单测与 E2E 校验军械库/套装 CRUD 与完整 NBT 编解码无损 |
| **M3 · 服务端改枪审计与自动配弹** | 玩家 5 套自定义方案、预设二次改造与裸枪 6 槽装配服务端引擎、`WhitelistAuditor` 配件白名单与兼容审计、弹药自动配发（交互入口由 M8 配套客户端可视化枪匠台全面接管） | 验证方案持久化、防篡改及拒绝未上架或不兼容配件 |
| **M4 · 团队死斗战斗闭环** | `TeamDeathmatchMode`、TaCZ 伤害归属/友伤屏蔽/防破坏、无红屏无缝复活、智能防堵复活点、呼吸回血、MVP 结算与战绩入库 | 通过 `L3` 实弹交火全流程回归测试 |
| **M5 · 扩展玩法** | 据点争夺 (`dom`)、爆破 (`snd`)、个人死斗 (`ffa`)、击杀点与武器解锁 | Be.D.D. 多人对局验证模式目标、结算及击杀点；解锁持久化与防重复扣费由单测验证 |
| **M6 · TaCZ 官方 SDK 对接与自研爆炸/锁枪防护** *(待官方正式版发布)* | 接入官方 `GunItemBuilder`/`AmmoBoxItemBuilder`、`IGun::allowAttachment`/`getMaxAmmoCount`（上游 `#4` 已合入 `dev`）/`setAttachmentLock`、`EntityHurtByGunEvent::Pre`（含原生爆头）、`AmmoHitBlockEvent`、`IGunOperator::cancelReload`；并落地 GameMOD 自研的局部爆炸防破坏与友伤/无敌免爆炸击退（替代原 `#2`）及对局/预览枪械 `AttachmentLock` 封锁（替代原 `#1`） | L0–L3 回归全绿；真实客户端实弹验证原生爆头、装备构建、局部防炸保留特效与友军/无敌零爆炸击退，全程无私有 TaCZ 补丁依赖 |
| **M7 · 配套客户端底座 + 强准入 + RTT + 大厅/等待区全面接管** *(规划中)* | `src-common/` 协议与握手（`Optional=false` 强制准入，未装客户端拒入无回退）、`target_type=client` 构建、双源 RTT 延迟与 `/game ping`、`ModalScene` 宿主、玩家中心（大厅选房/战绩/排行榜/设置）与等待区选队/准备/套装预览面板；**同时彻底清理移除服务端历史箱子/表单/侧边栏代码** | 通过 `L4` 强准入拒入拦截（未装客户端不得进服）、双端握手、RTT 探针与全客户端大厅/选队/预览交互验证 |
| **M8 · 可视化枪匠台、枪械商城与物资中心** *(规划中)* | COD 风格三栏枪匠台（全面接管全部改枪流程：6 槽配件、TaCZ `AttachmentPropertyManager::computeGunSnapshot` 实时属性对比 + 安全大厅手持 3D 预览）、`data/shop.json` 商城、多币种钱包、物资中心库存与幂等交易流水 | 单测校验并发/重复幂等流水防双扣；`L2`/`L4` 验证枪匠保存白名单审计、购买扣费与物资使用 |
| **M9 · 局内 FPS 专属 HUD 与全房遥测面板** *(规划中)* | 右上角 Kill Feed（TaCZ 枪械剪影 + 爆头图标）、按住 `Tab` 全房实时战绩板（含全员权威 `Ping` 列）、顶部模式进度 HUD、准星命中反馈、`Ping` / 抖动 / FPS 状态条 | `L4` 验证对局 HUD 接管、死亡与爆头播报、Tab 战绩板、`Ping` 标签展示、退出房间恢复大厅与无箱子/表单/侧边栏残留 |

Android 端 LeviLamina/TaCZ 客户端支持及触屏专项验收取决于对应运行时正式可用，不是本 Windows x64 交付的兼容承诺。

---

## 14. 配套客户端模组架构：UI、枪匠/商城/物资中心、FPS HUD 与 RTT 延迟系统

> 本章节为 **M6–M9 配套客户端路线** 的工程架构设计。目标是为 Windows x64 玩家提供**全量由配套客户端原生 UI 接管**的完整竞技界面（玩家中心、等待区选队/准备/套装预览、COD 风格可视化枪匠改枪台、物资中心、枪械商城、OP 房间参数面板、FPS 专属 HUD 与实时 `Ping` 网络遥测）；**全阶段确立“未安装配套客户端不得进入，彻底取消箱子 UI、表单 UI 与服务端侧边栏/BossBar”的单一架构**（仓库早期纯服务端原型的箱子/表单代码随 M7 底座落地一并清理移除）。

### 14.1 双端协同原则、硬性准入与客户端零信任边界

1. **同仓双目标，单版本线**：
   - 在当前仓库内通过 `xmake.lua` 的 `target_type=server|client` 构建服务端 `GameMOD-Tacz.dll` 与配套客户端 `GameMOD-Tacz.dll`（客户端清单 `manifest-client.json` 声明 `platform: "client"`），共用 `version.json` 版本号。
   - **客户端不安装 HologramLib**；服务端 HologramLib **仅保留** OP 选点 3D 可视化（`IHologramText`/`IShapeDrawer`）、复活隐身（`IPlayerVisibility`）与无红屏受击效果（`IActorEffect`），**不再用于任何玩家 UI、箱子预览或 HUD**。
   - 对 `tacz` 采用可选依赖 + `/DELAYLOAD:tacz.dll` 软联动：未装 TaCZ 的纯测试客户端也能加载并验证客户端握手与 RTT；正式对战客户端安装 TaCZ 正式 SDK 后解锁枪械属性面板与本地资源索引读取。
2. **强准入限制（`Optional = false` + 版本握手，严禁无客户端进入与回退）**：
   - **没装客户端不得进入**：所有 `GameMOD-Tacz` 核心自定义数据包在 LeviLamina `PacketRegistrar` 中固定声明 **`Optional = false`**（参考 `TaCZ-Bedrock/src/net/PacketContract.cpp`）。未安装配套客户端（或未注册对应数据包）的玩家在进服协商阶段即被拒绝，**不存在无客户端回退通道**。
   - **应用层版本/协议门禁**：允许连接的玩家必须在 `handshakeTimeoutMs`（默认 `5000ms`）内完成 `ClientHelloPacket` → `ServerWelcomePacket(accepted = true)` 握手且主协议版本一致；超时或版本不匹配时服务端立即调用断线接口踢出（`disconnect`），明确提示缺少或需更新 `GameMOD-Tacz` 客户端。
   - **业务层二次锁死**：`Room::canJoin`、玩家中心、枪匠台、商城与物资中心均要求 `clientSession.verified == true`；**彻底取消箱子 UI、表单 UI、侧边栏的普通玩家回退模式**。
3. **客户端零信任铁律**：
   - **客户端永远没有业务裁决权**：所有金币/击杀点余额、武器/配件解锁状态、消耗品库存、商城价格、配装白名单、房间状态与击杀/胜负判定 100% 由服务端计算并落盘 SQLite。
   - **绝不接收客户端提交的完整 `ItemStack` NBT**：客户端枪匠台只发送「目标方案槽位 + 武器 ID + 各配件槽期望的军械库 ID」，由服务端 `WhitelistAuditor` 从可信模板重建并验证。
   - **幂等请求 + 速率限制**：购买、解锁、使用物资和保存配装等写操作必须携带客户端单调 `txNonce`；服务端按 `(uuid, networkId)` 做令牌桶限流和校验，防止连点重复扣费或伪造发包压垮主线程。

---

### 14.2 双端自定义通信协议 (`src-common/net/`)

全部网络包继承 `ll::network::PacketBase<Derived>`，统一使用命名空间前缀 `gamemod_tacz::net::*` 与 `PacketVersion` 编译期静态断言（参考 `TaCZ-Bedrock/src/net/PacketContract.cpp`），**显式声明 `static constexpr bool Optional = false`**；编码采用 Bedrock `BinaryStream` / `ReadOnlyBinaryStream`，大文本清单做长度上限与 UTF-8 校验。

| 包名 | 方向 | `PacketVersion` | 可靠性 | 核心载荷与职责 |
| --- | --- | --- | --- | --- |
| `ClientHelloPacket` | `C2S` | `1` | `ReliableOrdered` | `clientModVersion`、`protocolVersion`、`capabilityFlags`（支持 UI / HUD / RTT / TaCZ SDK）、本地资源包摘要、客户端 `hudEnabled` 偏好 |
| `ServerWelcomePacket` | `S2C` | `1` | `ReliableOrdered` | `accepted`、`serverProtocolVersion`、`serverCapabilities`、`armoryCatalogHash`、`shopCatalogHash`、`telemetryIntervalMs`、`hudActive` |
| `TelemetryPingPacket` | `C2S` | `1` | `Unreliable` | `seq`（单调序号）、`clientSendNs`（`steady_clock` 纳秒）、`lastReportedRttMs`、`lastReportedJitterMs`、`clientFps` |
| `TelemetryPongPacket` | `S2C` | `1` | `Unreliable` | `seq`、`echoClientSendNs`、`serverRecvToSendUs`（主线程排队+处理耗时微秒）、`serverTickRate`、`peerRttMs`（服务端 `NetworkPeer` 观测值）、`peerLossPct` |
| `RoomLatencySyncPacket` | `S2C` | `1` | `Unreliable` | 当前房间/全局在线玩家的权威延迟列表 `[{ uuid/name, authoritativeRttMs, jitterMs, lossPct, source }]`（`1~2s` 节流广播） |
| `OpenClientScreenPacket` | `S2C` | `1` | `ReliableOrdered` | `screenKind`（`PlayerCenter` / `WaitingHub` / `TeamSelect` / `KitPreview` / `Gunsmith` / `Shop` / `Supply` / `RoomBrowser` / `RespawnQuickSwitch` / `AdminRoomSettings` / `CloseAll`）、`contextSlot`、`roomId` |
| `WaitingRoomActionPacket` | `C2S` | `1` | `ReliableOrdered` | `txNonce`、`roomId`、`action`（`SelectTeam` / `ToggleReady` / `SelectLoadout` / `QuitRoom` / `RequestKitPreview`）、对应参数（全面取代原箱子点击与表单提交） |
| `PlayerCenterSyncPacket` | `S2C` | `1` | `ReliableOrdered` | 个人生涯战绩、钱包余额（击杀点 + 竞技币）、房间浏览列表、最近 10 场对局历史、排行榜 Top 20 |
| `LoadoutSnapshotSyncPacket` | `S2C` | `1` | `ReliableOrdered` | 玩家 1..5 号自定义方案、可用预设套装、当前生效出战引用、军械库白名单（按 `armoryCatalogHash` 缓存跳过重复全量传输） |
| `GunsmithMutateRequestPacket` | `C2S` | `1` | `ReliableOrdered` | `txNonce`、`slotIndex`（1..5）、`action`（设主/副/近战/战术、装卸配件、克隆预设、重命名、设为出战、触发大厅持枪预览） |
| `GunsmithMutateResultPacket` | `S2C` | `1` | `ReliableOrdered` | `txNonce`、`ok`、`errorCode`、`message`、更新后的对应 `PlayerCustomLoadout` 摘要 |
| `ShopCatalogSyncPacket` | `S2C` | `1` | `ReliableOrdered` | `shopCatalogHash`、分页/全量商品目录（仅在 Hash 变化或客户端首次请求时下发） |
| `ShopPurchaseRequestPacket` | `C2S` | `1` | `ReliableOrdered` | `txNonce`、`goodsId`、`quantity`、`expectedCurrency`、`expectedUnitPrice`（防止热重载改价瞬间误买） |
| `ShopPurchaseResultPacket` | `S2C` | `1` | `ReliableOrdered` | `txNonce`、`ok`、`message`、最新钱包余额、新解锁 ID 或最新物资数量 |
| `SupplyActionRequestPacket` | `C2S` | `1` | `ReliableOrdered` | `txNonce`、`supplyId`、`action`（激活局前加成/兑换补给/查明细）与可选目标房间 |
| `SupplySnapshotSyncPacket` | `S2C` | `1` | `ReliableOrdered` | 玩家已解锁永久武器/配件清单、消耗型物资库存及当前激活的局前增益 |
| `MatchHudStatePacket` | `S2C` | `1` | `ReliableOrdered` | 房间阶段、剩余秒数、队伍/个人分、目标分、模式态（DOM A/B/C 归属与占领进度；SND 回合/炸弹倒计时）、自身血量/连杀/复活倒计时/命中标记（HitMarker/Headshot/Kill） |
| `KillFeedEventPacket` | `S2C` | `1` | `ReliableOrdered` | `killerName`、`killerTeam`、`killerUuid`、`victimName`、`victimTeam`、`victimUuid`、`weaponDisplayName`、`taczGunId`、`gunDisplayId`（可为空，供匹配枪包皮肤/剪影）、`killCause`（`Gun`/`Melee`/`Explosion`/`Other`）、`isHeadshot`（`beta.1` 恒 `false`，M6 接入 `dev` SDK 后由 `EntityHurtByGunEvent::Pre` 填入）、`serverTick` |
| `ScoreboardSyncPacket` | `S2C` | `1` | `ReliableOrdered` | 房间全部在线成员阵营、存活状态、K/D/A、爆头数、得分、连杀与权威 RTT（`1s` 增量/节流，打开 Tab 时可触发立即拉取） |

> **安全边界**：进入 `InGame` 瞬间服务端发送 `OpenClientScreenPacket(CloseAll)`，客户端立刻弹出所有模态屏幕并恢复游戏视角捕获；如果玩家在 `InGame`（非等待复活状态）发来枪匠/商城修改请求，服务端直接拒绝。

---

### 14.3 客户端 UI 宿主、渲染管线与四大核心界面 (`src-client/`)

#### 1) 客户端原生渲染与输入架构

基于已在 `ServerListEnhancer` 与 `TaCZ-Bedrock` 中验证通过的 LeviLamina 客户端路径构建轻量自绘 UI 框架：

- **模态容器宿主**：
  - 通过 `IClientInstance::getSceneFactory().createCommonDialogInfoScreen("GameMOD", "")` 创建空原版对话框场景，推入 `ISceneStack::pushScreen(scene, false)`。
  - Hook `UIScene::$renderGameBehind` 对自有模态返回 `true`（背景可保持模糊暗化或透明穿透，允许在大厅枪匠预览时直接看到手里举着的 3D 枪械），Hook `UIScene::$onScreenExit` / `ClientExitLevelEvent` 保证断线、切服或 `ESC` 关闭时彻底释放状态并清理本地缓存，绝不卡死鼠标焦点。
- **绘制管线**：
  - 监听 `ll::event::BeforeUIRenderEvent`，通过 `MinecraftUIRenderContext` 虚表调用 `fillRectangle`、`drawText`、`drawImage`（配合资源包/内置图标纹理）与 `flushText` / `flushImages`，按 `ScreenView` 逻辑尺寸动态自适应 1080p/2K/4K 与窗口缩放，完整支持 Minecraft 字体及中文搜索输入。
- **输入处理（避开 `MCNAPI` 陷阱）**：
  - 使用公开 `KeyInputEvent`、`MouseInputEvent` 和 `MCAPI UIScene::$handleTextChar` 驱动按钮悬停、点击、列表滚轮、分页、快捷搜索框及 `ESC` 返回；不触碰任何 `MCNAPI` 的 `UIScene::$handleButtonPress` 或 `$handlePointerLocation`。
  - 默认快捷键规划（可在客户端本地设置重映射）：`F6` 打开/关闭玩家中心、`Tab` 按住呼出局内战绩板、等待区或大厅点击第 1 格指南针或执行 `/game` 由服务端发 `OpenClientScreenPacket` 呼出。

#### 2) 核心功能界面布局（全面替代原箱子与表单）

| 界面模块 | 界面结构与核心交互 | 数据来源与安全约束 |
| --- | --- | --- |
| **玩家中心 (Player Center)** | 顶部导航 Tab：总览 / 房间大厅 / 个人战绩 / 排行榜 / 设置。<br>· **房间大厅**：卡片式展示房间模式（TDM/DOM/SND/FFA）、人数、阶段状态、当前地图与一键「加入房间 / 观战 / 退出」；<br>· **战绩与历史**：K/D/A、爆头率、胜率、最长连杀、最近 10 场对局及击杀点/竞技币余额；<br>· **本机设置**：FPS HUD 显示项、Kill Feed 位置、`Ping` 延迟条样式与热键绑定（无箱子/表单选项）。 | 战绩、房间与榜单来自 `PlayerCenterSyncPacket`；加入/退房经服务端校验并按现有快照安全流执行；客户端热键与显示开关存于客户端 `config/config.json`。 |
| **等待区中枢 & 套装预览 (Waiting Hub)** | 进入房间或点击槽 0 指南针呼出：<br>· **阵营选择与平衡**：红/蓝阵营徽章卡片、实时人数与一键选队；<br>· **出战方案与套装预览**：卡片浏览管理员预设套装与个人 1~5 号方案，展示主/副枪 2D 剪影、配件摘要与「手持 3D 检视」，一键直达枪匠台；<br>· **准备与退房**：大按钮切换准备/取消准备、实时显示倒计时与超时进度条。 | 操作经 `WaitingRoomActionPacket` 发送至服务端校验状态机与队伍平衡；不再依赖模板箱或 `IContainerMenu`。 |
| **可视化枪匠改枪台 (Gunsmith)** | **三栏 COD 枪匠布局（唯一改枪入口）**：<br>· **左栏**：自定义方案 1~5 切换、改名、从预设模板克隆、裸枪新建、设为当前出战；主武器 / 副武器 / 近战 / 战术切换；<br>· **中栏**：当前枪械 6 大配件槽（瞄具 / 枪口 / 握把 / 枪托 / 扩容弹匣 / 镭射）卡片 + 右下角可检索白名单配件列表（已解锁高亮 / 未解锁显示所需击杀点或跳转商城）；<br>· **右栏**：调用 TaCZ 官方 SDK `AttachmentPropertyManager::computeGunSnapshot()` 绘制**实时属性对比条**（RPM、单发伤害、穿甲、爆头倍率、有效射程、弹速、开镜时间、重量、消音距离、实际弹容，绿色增益/红色减益）；<br>· **实时 3D 预览联动**：在**受保护全局大厅或等待区**打开「手持检视」时，服务端临时在槽 0 刷新一把**锁定不可改 (`setAttachmentLock(true)`)、无弹不可开火 (`GunShootEvent` 拦截)、带安全快照**的展示枪，关闭即还原原背包；无需发放任何实体配件物品。 | 白名单配件、兼容关系与方案保存 100% 由服务端 `WhitelistAuditor` 审核并存 SQLite；预览展示枪走既有快照保护与 `ArenaProtector`，0 刷配件漏洞。 |
| **枪械商城 (Armory Shop)** | **分类货架 + 详情购买页**：<br>· 分类：主武器、副武器、近战、战术道具、战术配件、预设套装、补给物资；<br>· 支持按名称/口径/标签搜索、按价格排序、仅看可购买筛选；<br>· 商品卡片显示币种图标（击杀点 / 竞技币）、折扣/原价、前置条件（如需先解锁基础枪）、限购余量；<br>· 点击购买弹出二次确认（核对 `expectedUnitPrice` + `txNonce`），到账立即解锁对应枪械/配件或入账物资中心。 | 价格与上架目录完全由服务端 `data/shop.json` 权威下发；交易核验在服务端 SQLite 事务内执行。 |
| **物资中心 (Supply Center)** | **永久装备库 + 局外消耗品仓库**：<br>· **永久资产页**：汇总玩家已解锁的所有枪械、配件与套装，显示来源（商城购入 / 击杀点解锁 / 管理员发放），支持点击「去枪匠台装配」直接跳转；<br>· **消耗/功能物资页**：管理补给券、备弹增强包、双倍击杀点卡（限时/限场次）、局前战术补给包等，显示当前余量、有效期与激活状态，支持一键在等待区或大厅启用下一局生效。 | 物资发放、消耗扣减与激活均记录 `player_economy_ledger` 审计流水，禁止客户端单方面修改。 |

---

### 14.4 与 TaCZ 官方正式 SDK（Beta.2+）的对齐接入规划

基于对 `TaCZ-Bedrock dev`（核对至 `ba79e67`，含 `90042f9` 对原 `#4` 需求的修复合入；原 `#1`/`#2` 需求上游明确由附属插件自行实现，已主动关闭，`#4` 待上游发布后由作者自行关闭）公开头文件与服务端实现的核对，后续官方发布带有完整 Phase 1–4 C++ SDK 的版本后，双端按以下方式**免魔改、仅走官方导出符号与公开 BDS `MCAPI`** 接入：

1. **客户端软联动（`/DELAYLOAD:tacz.dll`）**：
   - 使用 `tacz::api::TimelessAPI` 读取本地已加载枪包元数据（名称、图标路径、类型、简介），减少服务端同步冗余文本；
   - 使用 `tacz::api::item::builder::GunItemBuilder` 在内存中构造临时 `ItemStack` 并传入 `tacz::api::modifier::AttachmentPropertyManager::computeGunSnapshot(gun)`，在客户端枪匠台零网络延迟实时预览不同配件组合后的精确属性数值条（最终保存仍由服务端重算并验真）。
2. **服务端正式对齐（基于已核对的 `TaCZ-Bedrock dev` SDK，替代临时猜测与兼容占位）**：
   - **物品构建与规则校验（上游 `#4` 已在 `90042f9` 落地 `dev`）**：使用 `GunItemBuilder` / `AmmoBoxItemBuilder` 生成规范物品；直接调用修复后的 `IGun::allowAttachment`（含 `#tag` 展开与槽位转接座规则）和 `IGun::getMaxAmmoCount`（含扩容弹匣与枪械专属覆写）替换自维护解析逻辑；
   - **战斗归因、爆头与控制**：当前 `1.2.0-beta.1` 尚无公开爆头事件，而上游 `dev` 已实装并由 `TACZ_API` 导出 `EntityHurtByGunEvent::Pre/Post`（提供 `isHeadShot()`、`getHeadshotMultiplier()`、`getGunId()`、`getGunDisplayId()`）和 `EntityKillByGunEvent`。**关键接入约束**：在 `BulletSystem.cpp` 中，`EntityKillByGunEvent` 仅在受害者触发原版死亡（`isDead() || !isAlive()`）时发布；由于 GameMOD 采用**拦截致死伤害、免红屏无缝复活**设计，服务端必须在 **`EntityHurtByGunEvent::Pre`** 阶段缓存子弹关联的 `isHeadShot()` 与 `getGunDisplayId()`，供随后的 `Player::$_hurt` 致死拦截与正常击杀共同读取，并同时接入 `GunShootEvent`、`AmmoHitBlockEvent` 与 `IGunOperator::cancelReload()`。
3. **原上游 `#1` / `#2` 需求的 GameMOD 自研落地方案（零 TaCZ 私有补丁、零 `MCNAPI`）**：
   - **方案 A · 替代原 `#1`（`GunRefitEvent::Pre` 服务端改枪前事件）——官方 `AttachmentLock` 全封锁 + 自研枪匠台**：
     - **架构分工**：彻底弃用原生 `Z` 键 3D 改枪沙盒，并**全面取消箱子菜单与表单改枪**。全部配装、选配件与方案编辑统一由 GameMOD 配套客户端三栏 COD 风格可视化枪匠台全面接管，全部配件白名单校验、解锁核验与方案保存走 GameMOD 自定义协议 + 服务端 `WhitelistAuditor`，根本不经由 TaCZ `RefitRequestPacket`。
     - **服务端强封锁（已核实 TaCZ `dev` 源码）**：对所有**房间配发枪械**与**大厅/等待区手持 3D 预览枪**统一写入 **`IGun::setAttachmentLock(gun, true)`**（即 NBT `AttachmentLock = 1b`，在 `beta.1` 阶段即可直接通过 NBT 写入）。经核对 TaCZ `dev` 的 `src/nbt/AttachmentItem.cpp` 与 `src/nbt/RefitChange.cpp`，`Refit` 全部 6 种操作（`Install`、`Unload`、`InstallVirtual`、`SetVariant`、`SetAdapter`、`SetLaserColor`）均会前置检查 `hasAttachmentLock()` 并直接返回 `AttachmentRejection::Locked` / `Status::Refused`。
     - **纵深防护与体验闭环**：服务端仍由 `ArenaProtector` 禁止向玩家房间背包发放散装 `tacz:attachment` 实体物品、阻断丢弃与外部容器转移，并通过 `GunShootEvent` / 0 弹匣确保大厅预览枪不可开火；M7+ 配套客户端额外在房间与预览态下屏蔽对锁定枪械触发原生 `Z` 改枪界面，提示/引导至 GameMOD 枪匠台。
   - **方案 B · 替代原 `#2`（`AmmoExplodeEvent` 爆炸弹结算前事件）——`ExplodeComponent` 局部防炸 + `SetActorMotionPacket` 击退抑制**：
     - **子方案 B1 · 局部地形防炸与防点火（不强迫混合服全局关炸）**：
       - 经核对 TaCZ `dev` `src-server/server/AmmoExplosion.cpp:154-169`，爆炸弹地形与声光统一构造局部 `ExplodeComponent` 后调用 `effect.explode(*bullet, center)`（其中 `mDamageScaling = 0`、`mKnockbackScaling = 0`，仅执行破坏方块、点火与粒子/音效）。
       - GameMOD 直接 Hook 已核实的 **`MCAPI ExplodeComponent::explode(Actor& source, Vec3 const& explosionPosition)`**（LL `26.60.13` `ExplodeComponent.h:45`）：
         1. 若 `source` 为房间内已记录 `ShotStamp` 的 `tacz:bullet`，**或**爆炸球体 `(source.getDimensionId(), explosionPosition, this->mExplosionPower)` 与任一受保护区域（房间 `ArenaBounds`、点位半径或全局大厅，复用 `RoomManager::blastMayReachProtectedArea`）相交，则在调用 `origin(source, explosionPosition)` 前将 `this->mBreaksBlocks = false`、`this->mCausesFire = false`；
         2. 若爆炸发生在野外/生存区且远离所有受保护区域，保持 `mBreaksBlocks` / `mCausesFire` 原值放行。
       - 效果：房间与受保护大厅 100% 免疫爆炸破坏与火焰，**完整保留爆炸粒子与音效**，同时不干扰生存区正常爆炸；且与现有 `ExplosionBlocksHook`（`ExplosionStartedEvent` 逐方块裁剪）及 `ExplosionFirePlacementHook` 构成双层兜底（连带覆盖原版 TNT/苦力怕）。
     - **子方案 B2 · 友伤 / 重生无敌 / 保护区 / 致死复活免爆炸击退（零 `MCNAPI`）**：
       - 爆炸扣血本身已由 `CombatEngine` 的 `ArenaPlayerHurtHook`（`MCAPI Player::$_hurt`）拦截。针对 `AmmoExplosion.cpp:144-147` 在 `hurt()` 被拒绝或已拦截致死后仍单独调用 `target->lerpMotion(...)` + `target->sendMotionPacketIfNeeded()`（两者 `$` 符号均为 `MCNAPI`，不可直接 Hook）的问题，采用 **同调用栈/同 tick 速度快照 + 运动包拦截回滚**：
         1. **记录抑制上下文**：在 `ArenaPlayerHurtHook`（`Player::$_hurt`）处理 `source.mCause == ActorDamageCause::EntityExplosion` 时，凡命中「友伤屏蔽 / 出生无敌 / 大厅与沙盒保护 / 跨房隔离 / 致死已触发无缝复活」而拒绝本次原生伤害的玩家，立即向 `thread_local` 抑制表写入 `{ actorUniqueId, runtimeId, savedPosDelta, tick }`（若因致死已传送复活，`savedPosDelta` 置零 `{0, 0, 0}`；其余保护场景保存拒伤前的 `victim->getPosDelta()`）。
         2. **拦截冲量运动包并回滚服务端速度**：Hook **`MCAPI ServerPlayer::$sendNetworkPacket(Packet&)`**、**`MCAPI LoopbackPacketSender::$sendToClient`**（双重载）及 **`MCAPI Dimension::$sendPacketForEntity`**（均已核实为 `MCAPI`）。当发出 `packet.getId() == MinecraftPacketIds::SetActorMotion` 且 `SetActorMotionPacketPayload::mRuntimeId` 命中当前 tick 的抑制表条目时：
            - 将对应玩家实体的 `mBuiltInComponents->mStateVectorComponent->mPosDelta` 恢复为 `savedPosDelta`；
            - 直接拦截（丢弃不发往该客户端及周边观测者）本次由爆炸冲量触发的 `SetActorMotionPacket`，杜绝受保护玩家被炸飞或复活瞬间带走旧爆炸惯性。
         3. **精确清理窗口**：在紧随 `targets` 循环之后执行的 `ExplodeComponent::explode`（当 `source.getTypeName() == "tacz:bullet"`）中完成残留速度兜底回滚并清空当前抑制表；并在 `ServerLevelTickEvent` 末尾做过期 tick 兜底清理，确保抑制窗口严格局限在单次爆炸结算内，不影响玩家正常移动、跳跃或后续正常受击。
         4. **M6 前置实机验收项（Spike-4）**：实现 B2 时在隔离 Be.D.D. 测试服用真实客户端 + 爆炸弹（如 RPG/榴弹）实测确认：① `Player::sendMotionPacketIfNeeded()` 实际命中的 `MCAPI` 发包路径（`ServerPlayer::$sendNetworkPacket` vs `LoopbackPacketSender::$sendToClient`）；② 同队玩家、重生无敌玩家与刚致死复活玩家在爆心处均表现为 **0 扣血 + 0 位移击退**；③ 敌方正常存活玩家仍正常承受伤害与爆炸击退；④ 竞技场内 0 方块损毁且有爆炸特效，竞技场外正常炸毁方块。

---

### 14.5 RTT 网络延迟与遥测系统（端到端精确测量 + 全房可见）

为避免客户端虚报低延迟且准确反映主线程调度卡顿，采用 **“服务端传输层基线 + 客户端应用层主动探针”双源对账方案**：

```mermaid
sequenceDiagram
    participant C as 配套客户端 (ClientTelemetry)
    participant S as 服务端网关 (ServerNetGateway)
    participant P as BDS Peer (NetworkPeer::getNetworkStatus)

    Note over C,S: 每 1000ms（局内可设 500ms）发送一次应用层主动探针
    C->>S: TelemetryPingPacket(seq, clientSendNs, clientFps)
    S->>P: getNetworkSystem()->getPeerForUser(netId)->getNetworkStatus()
    P-->>S: peerPingMs(current/avg), peerLoss(0..1)
    S-->>C: TelemetryPongPacket(seq, echoClientSendNs, serverProcUs, peerPingMs, peerLossPct)
    Note over C: appRttMs = (clientRecvNs - echoClientSendNs)/1e6 - serverProcUs/1e3<br/>维护 16 样本滑动窗口计算 EWMA / Jitter / 丢包率
    S->>C: RoomLatencySyncPacket (每 1~2s 广播全房全员权威 RTT 快照)
```

1. **双源指标定义与防伪造**：
   - **传输层权威基线**：服务端每秒采样一次 `NetworkSystem::getPeerForUser(player.getNetworkIdentifier())`，读取 `NetworkPeer::NetworkStatus` 的 `mCurrentPing`（ms）、`mAveragePing`（ms）与 `mCurrentPacketLoss`（`0.0..1.0`），用于全房校验对账（含测试网段中的 `bedboo` 压测机器人）。
   - **应用层主动探针**：通过 `TelemetryPingPacket` / `TelemetryPongPacket` 测得包含事件队列与主线程调度在内的端到端往返时延（扣除服务端记录的 `serverProcUs`），并由序列号缺口与超时统计应用层丢包率、连续差值绝对值的指数平滑计算网络抖动（Jitter）。
   - **权威融合规则**：服务端在生成全房 `RoomLatencySyncPacket` 和 `ScoreboardSyncPacket` 时，优先采信本端实测 `NetworkPeer` 与服务端侧可验证时间戳推算的 RTT（客户端自报值仅作辅助对账与本地详显；若客户端上报 `RTT` 明显低于服务端 `mCurrentPing` 下限，权威广播以传输层基线为准，杜绝客户端虚标低延迟）。
2. **玩家可视与分级配色**：
   - **颜色阈值**：
     - `0 ~ 59 ms` 且丢包 `< 0.5%`：`§a` 绿色（极佳）
     - `60 ~ 119 ms` 且丢包 `< 2%`：`§e` 黄色（良好）
     - `120 ~ 199 ms`：`§6` 橙色（偏高）
     - `>= 200 ms` 或丢包 `>= 2%` 或探针超时：`§c` 红色（高延迟/卡顿）
   - **展示入口（游戏内统一显示 `Ping`，不向普通玩家界面展示 `RTT` 专业术语）**：
     - 配套客户端：屏幕角标常驻 `Ping 28ms · ±3ms · 0.0% · 144 FPS`（可配置隐藏抖动/FPS 或仅战局显示，默认统一使用 `Ping` 字样）；`Tab` 战绩板表头固定为 `Ping`，每位玩家最右侧显示延迟数值（ms）与信号格；
     - 服务端指令：`/game ping [player]` 在聊天栏输出 `Ping 28ms`（含可选抖动与丢包明细），便于排障与日志留档。

---

### 14.6 局内 FPS 专属 HUD 与 HologramLib 配置规则

1. **客户端 FPS HUD 模块（`AfterUIRenderEvent`，M7+ 强制客户端全量接管）**：
   - **顶部战局记分条**：模式徽章（TDM/DOM/SND/FFA）、倒计时、两队比分进度条 / FFA 个人第一名差距、DOM 据点 A/B/C 实时占领色块、SND 攻防回合比分与 C4 读秒。
   - **右上角击杀播报（Kill Feed · 支持 `击杀者 [枪械剪影] 受害者`）**：保留最近 5 条（存活 4 秒淡出），按以下管线直接复用 TaCZ 枪包原生 2D 资产渲染，**当前 `1.2.0-beta.1` 即可支持枪械图标（无需等官方新版导出，仅爆头图标随 M6 到位）**：
     - **纹理索引与加载**：配套客户端启动或枪包重载时扫描本地 `mods/tacz/gunpacks/`（目录及 `.zip` 包）中的 `assets/<ns>/display/guns/*.json`，为每把枪和皮肤变体（`gunDisplayId`）优先索引 `"hud"` 贴图（如 `tacz:gun/hud/ak47`，标准 `384×128` 3:1 横向灰白半透明剪影），若无 `"hud"` 则回退索引 `"slot"` 贴图（如 `tacz:gun/slot/ak47`）。首次命中某把枪时解码 PNG 并上传缓存至 `mce::TextureGroup`，通过 `MinecraftUIRenderContext::drawImage` + `flushImages` 渲染。
     - **视觉布局与高亮**：单条呈 **`击杀者(队色)  [横向枪械剪影 ~36×12px] [爆头图标(M6+)]  受害者(队色)`**；通过 `flushImages` 对自己参与的击杀条附加高亮底框或金色剪影着色。
     - **兜底与渲染选型**：近战/爆炸等非枪械击杀或客户端缺少对应枪包图标时，平滑回退至内置通用图标或 `[weaponDisplayName]` 文本（不产生白块）。不采用实时 3D 枪模网格绘制到右上角（小像素尺寸易锯齿发糊，且增加 UI Pass 材质与 Mesh 批次冲突风险；3D 持枪检视统一留给枪匠台）。
   - **按住 `Tab` 全房实时战绩板**：按红队 / 蓝队（或 FFA 排名）分栏展示玩家名、状态（存活 / 复活倒计时 / 观战）、`K / D / A`、爆头数、连杀、当前得分、**`Ping`（权威延迟 ms，不直接显示 `RTT`）**。
   - **准星微反馈与状态提示**：收到 `MatchHudStatePacket` 的命中/爆头/击杀脉冲时，在准星外围短暂渲染 150ms 命中斜线（红标爆头），绝不遮挡中心准星；无敌保护与切弹冷却在底栏弱提示。
2. **与服务端 HologramLib 的职责边界（无回退切换）**：
   - 局内信息展示与全部玩家交互界面完全由配套客户端承担，服务端不再向玩家推送 HologramLib `ISidebar`、`IBossBar`、`IContainerMenu` 或 `ll::form` 表单；
   - 服务端 HologramLib 仅保留 OP 选点 3D 悬浮字/边界框（`SetupVisualizer`）、复活期间隐身（`IPlayerVisibility`）与无红屏受击效果（`IActorEffect`）。
3. **配套客户端定稿图标资产库（`resources/client/icons/`）**：
   - 风格锁定为**战地 × COD 融合军工扁平剪影风**，统一导出为 `64×64` RGBA 纯白直通 Alpha 遮罩 PNG（`a > 0` 像素恒为 `#FFFFFF`），由 `MinecraftUIRenderContext::flushImages` 动态着色且无黑边晕染；
   - 清单：[resources/client/icons/manifest.json](<../resources/client/icons/manifest.json>)（`schemaVersion: 2`，共 **75 枚**，覆盖 Kill Feed 击杀与进阶勋标、HitMarker、8 大武器类别、枪匠 6 槽与 11 项属性对比栏、局内机制/物资中心 HUD、阵营徽章与战备状态、Ping 信号格、玩家中心/商城与四大模式徽章），**主爆头图标定稿为 `kill_headshot.png`（爆头 F · 弹道穿颅）**，由 `scripts/generate_client_icons.py` 确定性重建。

---

### 14.7 数据库与配置文件扩展（向后兼容现有 `game.sqlite3`）

#### 1) `config/config.json` 新增区块草案

```json
{
  "clientMod": {
    "enforceClientMod": true,
    "minProtocolVersion": 1,
    "handshakeTimeoutMs": 5000,
    "telemetryProbeIntervalMs": 1000,
    "inGameProbeIntervalMs": 500,
    "scoreboardSyncIntervalMs": 1000,
    "maxClientPacketsPerSec": 30
  },
  "economy": {
    "enabled": true,
    "primaryCurrency": "arena_coin",
    "matchFinishRewardCoin": 30,
    "matchWinBonusCoin": 50,
    "killRewardCoin": 10,
    "headshotBonusCoin": 5,
    "dailyCoinCap": 2000
  }
}
```

#### 2) `data/shop.json` 商城目录结构草案

```json
{
  "schemaVersion": 1,
  "goods": [
    {
      "id": "shop_m4a1_bare",
      "displayName": "§bM4A1 卡宾枪（永久解锁）",
      "category": "primary",
      "rewardType": "armory_unlock",
      "targetId": "m4a1_bare",
      "currency": "arena_coin",
      "price": 500,
      "requiredKills": 0,
      "maxOwned": 1,
      "enabled": true
    },
    {
      "id": "shop_spare_ammo_ticket",
      "displayName": "§a战术备弹补充券 x5",
      "category": "supply",
      "rewardType": "consumable_supply",
      "targetId": "supply_extra_ammo_pack",
      "quantityPerBuy": 5,
      "currency": "arena_coin",
      "price": 120,
      "maxOwned": 99,
      "enabled": true
    }
  ]
}
```

#### 3) SQLite 增量表结构（向后兼容既有表 1–6）

继续保留 `player_preferences`、`player_loadouts`、`player_snapshots`、`player_stats`、`player_weapon_unlocks` 与 `match_history`；采用 `SqliteDb` 现有的幂等 `CREATE TABLE IF NOT EXISTS` 与 `addColumn` 方式增量扩展以下表：

```sql
-- 7. 玩家多币种钱包（击杀点仍由 player_stats.kills - player_weapon_unlocks 计算，兼容旧解锁记录）
CREATE TABLE IF NOT EXISTS player_wallets (
    uuid       TEXT NOT NULL,
    currency   TEXT NOT NULL, -- 如 'arena_coin'
    balance    INTEGER NOT NULL DEFAULT 0 CHECK (balance >= 0),
    updated_at INTEGER NOT NULL,
    PRIMARY KEY (uuid, currency)
);

-- 8. 物资中心消耗品 / 功能道具库存
CREATE TABLE IF NOT EXISTS player_supply_inventory (
    uuid       TEXT NOT NULL,
    supply_id  TEXT NOT NULL,
    quantity   INTEGER NOT NULL DEFAULT 0 CHECK (quantity >= 0),
    expires_at INTEGER NOT NULL DEFAULT 0, -- 0 表示永久有效，直到消耗
    updated_at INTEGER NOT NULL,
    PRIMARY KEY (uuid, supply_id)
);

-- 9. 经济与解锁审计流水（含 tx_nonce 幂等去重索引，防止连点重复扣费）
CREATE TABLE IF NOT EXISTS player_economy_ledger (
    ledger_id    INTEGER PRIMARY KEY AUTOINCREMENT,
    uuid         TEXT NOT NULL,
    tx_nonce     TEXT NOT NULL,
    tx_type      TEXT NOT NULL, -- 'match_reward' | 'shop_buy' | 'unlock' | 'supply_use' | 'admin_adjust'
    currency     TEXT NOT NULL,
    delta_amount INTEGER NOT NULL,
    balance_after INTEGER NOT NULL,
    ref_id       TEXT NOT NULL DEFAULT '',
    reason       TEXT NOT NULL DEFAULT '',
    created_at   INTEGER NOT NULL,
    UNIQUE (uuid, tx_nonce)
);
```

---

### 14.8 客户端侧与双端安全边界汇总

1. **未装客户端或版本不匹配硬拒入**：核心包声明 `Optional = false` 在连接前即拦截未装客户端；若协议主版本或 `ClientHello` 不兼容，服务端直接回发 `ServerWelcomePacket(accepted = false)` 并断开连接（`disconnect`），明确提示安装或更新至匹配版本的配套客户端，**绝不降级放行**。
2. **目录摘要一致性检查**：下单请求附带 `expectedUnitPrice` 与 `shopCatalogHash`；若管理员刚执行 `/game reload` 调价，旧页面请求直接安全失败并返回最新目录，避免按旧价扣费或产生客诉纠纷。
3. **预览与背包隔离不变**：在大厅或等待区通过枪匠台触发「手持 3D 展示枪预览」前，依然严格调用 `PlayerSnapshotStore::captureAndSave` 完成 WAL + `synchronous=FULL` 快照落盘；退出界面、进入房间或断线重连立即清理展示枪并恢复原背包，与既有房间背包安全闭环完全一致。
4. **反作弊边界**：服务端不依赖客户端上报的伤害、击中部位、弹道或玩家位置；客户端只负责界面交互、本地渲染与可信遥测展示。
