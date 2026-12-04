# TaCZ 枪战竞技游戏插件（GameMOD-Tacz）详细技术设计文档

> **文档状态**：保留设计、数据结构草案和验收要求。命令和部署以[使用指南](<../README.md>)为准；原生改装与预览实现分别见 [TaCZ 兼容层说明](<../compat/tacz/README.md>)、[HologramLib 兼容层说明](<../compat/hologramlib/README.md>)。实测范围见[验收记录](<VERIFICATION.md>)。文档中的草案接口、Schema 示例不作为运行时或迁移契约。
> **模组名称**：`GameMOD-Tacz`  
> **GitHub 仓库**：`https://github.com/owoser/GameMOD-Tacz`（Public，含 `README.md`，满足 `LiteLDev/mcapi-requests` 提交前提）  
> **工作区路径**：`E:\code\LL3\Plugins\Game`  
> **目标平台**：Minecraft Bedrock Dedicated Server `1.26.60.x` · LeviLamina `26.60.x`（推荐 `>=26.60.12 <26.61.0`）· Windows x64 · C++23 (`clang-cl` + `xmake`)

---

## 目录

- [1. 项目目标与运行环境矩阵](#1-项目目标与运行环境矩阵)
- [2. 总体架构与模块划分](#2-总体架构与模块划分)
- [3. 核心 C++ 数据结构设计](#3-核心-c-数据结构设计)
- [4. 多端 UI 自适应与双渲染引擎设计](#4-多端-ui-自适应与双渲染引擎设计)
- [5. 军械库、预设套装与高自由度改枪系统](#5-军械库预设套装与高自由度改枪系统)
- [6. 房间状态机、通用选点与跨维度大厅机制](#6-房间状态机通用选点与跨维度大厅机制)
- [7. 团队死斗战斗规则与 TaCZ-Bedrock 专项适配](#7-团队死斗战斗规则与-tacz-bedrock-专项适配)
- [8. 配置文件格式与 SQLite 数据库 Schema](#8-配置文件格式与-sqlite-数据库-schema)
- [9. 指令体系与权限规划](#9-指令体系与权限规划)
- [10. C++ 工程目录结构与构建配置](#10-c-工程目录结构与构建配置)
- [11. 基于 Be.D.D. 0.4.0 + bedboo 的 AI 自动化测试方案](#11-基于-bedd-040--bedboo-的-ai-自动化测试方案)
- [12. MCNAPI 缺失符号编译门禁与 mcapi-requests 上报规范](#12-mcnapi-缺失符号编译门禁与-mcapi-requests-上报规范)
- [13. 分期实施路线图与开发前技术验证（Spike）](#13-分期实施路线图与开发前技术验证spike)

---

## 1. 项目目标与运行环境矩阵

### 1.1 核心需求摘要

1. **游戏玩法**：基于 TaCZ-Bedrock 枪械体系做枪战竞技。采用通用设点和独立计分/胜负规则，支持团队死斗（`td`）、据点争夺（`dom`）、爆破（`snd`）、个人死斗（`ffa`）。
2. **多端自适应 UI（PC 优先 + 移动端预留）**：
   - 服务端根据 LeviLamina 提供的客户端平台信息（`Player::mBuildPlatform`，辅助参考 `InputMode`）自动判断终端类型。
   - **默认策略（`Auto`）**：PC 端（Windows / macOS / Linux）默认使用 **箱子 UI（HologramLib `IContainerMenu`）**；移动/手柄端（Android / iOS / 主机）默认使用 **原生表单（`ll::form::SimpleForm` / `CustomForm`）**。
   - **玩家自主切换**：支持玩家手动覆盖偏好为「自动 / 箱子 UI / 表单 UI」并持久化，满足同一玩家在 PC 与未来安卓客户端之间切换游玩的需求。
3. **高自由度武器自定义**：
   - 管理员可在游戏内「所见即所得」上架**预设套装**、**成品枪**、**裸枪**、**配件白名单**与**战术物品**。
   - 玩家既可以**基于管理员预设套装/成品枪进行二次改造**，也可以**从裸枪出发自由装配各部位配件**，并同时提供**菜单式装配**与 **TaCZ 原生 3D 改枪沙盒**（带服务端严格 NBT 白名单审计）。
4. **跨维度与统一全局大厅**：
   - 所有地图点位（集结区、红蓝出生点池、扩展点位、战区围栏）均完整携带 `dimension` 维度编号，支持主世界远距隔离地图及下界/末地等主题维度地图。
   - 所有玩家退出房间、对局结束、异常断线重连或服务器崩溃恢复后，均安全还原原背包与基础状态，并**统一传送回全局大厅（`/game setlobby`）**。
5. **AI 自动化测试闭环**：深度集成 LeviMC 官方 **Be.D.D. 0.4.0**（驱动真实客户端 + 托管测试 BDS）与 **bedboo**（无头多玩家机器人），形成可重复执行、低 Token 消耗的端到端自动化验证体系。

### 1.2 依赖与版本矩阵

| 组件 | 版本要求 | 安装侧 | 职责与关键约束 |
| --- | --- | --- | --- |
| **Minecraft BDS** | `1.26.60.2+`（协议 `2225`） | 服务端 | 游戏服务端内核 |
| **LeviLamina** | `>=26.60.12 <26.61.0` | 服务端 + 客户端 | 原生 C++ 模组加载器（注：TaCZ-Bedrock 要求 `>=26.60.12`；本机客户端基础实例已为 `26.60.13`） |
| **TaCZ-Bedrock** | `1.2.0-beta.1+` | 服务端 + 客户端 | 枪械/配件/弹药 NBT 体系、服务端权威弹道、客户端原生 3D 改枪界面 |
| **URDE** | `>=1.1.0` | 服务端 + 客户端 | TaCZ-Bedrock 前置（视距与远距实体同步扩展） |
| **HologramLib** | `>=26.60.4`（API `>=0x012B00`，ABI stamp `2`） | 服务端 | `IContainerMenu`、`IContainerPreview`、`ISidebar`、`IBossBar`、`IHologramText`、`IShapeDrawer`、`IFormControl`、`IPlayerVisibility`、`IActorEffect`、`IActorEffectFilter`、`IPlayerRespawn`（**注意：`ILocatorBar` 已在 `26.60.3` 移除，严禁调用**） |
| **nlohmann_json** | `v3.12.0` | 服务端（静态/头文件） | 全局配置、房间定义、军械库与套装 JSON 序列化 |
| **SQLite3** | xmake 官方包 | 服务端（静态链接） | 玩家偏好、自定义配装方案、原背包崩溃保护快照、个人战绩与对局历史 |
| **Be.D.D. / bedboo** | Be.D.D. `0.4.0`（protocol `2`）+ Node.js `>=24` | 开发/测试机 | 自动化端到端测试与多玩家模拟 |

---

## 2. 总体架构与模块划分

插件采用**分层 + 接口解耦**架构，将“房间调度与状态机”“玩法模式规则”“UI 呈现方式”“HologramLib/TaCZ 外部集成”“持久化存储”彻底隔离：

```mermaid
flowchart TD
    subgraph Entry["入口层 (Entry & Routing)"]
        CMD["CommandRegistrar<br/>/game 指令树"]
        EVT["EventBridge<br/>LL 玩家/伤害/交互/断线事件"]
        HLCLK["HologramLib ClickListener<br/>虚拟容器点击回调"]
    end

    subgraph Presentation["多端表现层 (UI & HUD)"]
        DET["DeviceDetector<br/>BuildPlatform + InputMode"]
        UIA["IUiRouter (抽象门面)"]
        CHEST["ChestUiRenderer<br/>IContainerMenu + IContainerPreview"]
        FORM["FormUiRenderer<br/>SimpleForm / CustomForm"]
        HUD["HudService<br/>ISidebar / IBossBar / IFormControl"]
    end

    subgraph Domain["核心业务层 (Domain Engine)"]
        RM["RoomManager & Room<br/>五阶段状态机 + 定时器"]
        MODE["IGameMode 策略接口<br/>TeamDeathmatchMode (首期)"]
        SETUP["SetupSessionManager<br/>通用选点向导 + 3D 标点可视化"]
        COMBAT["CombatEngine<br/>伤害拦截 / 助攻 / 智能复活 / 呼吸回血"]
        ARM["Armory & LoadoutService<br/>预设套装 / 散件装配 / 3D 改枪沙盒"]
        AUDIT["TaczNbtCodec & WhitelistAuditor<br/>完整 NBT 编解码 + 配件合规审计"]
    end

    subgraph Infra["基础设施与持久化层 (Storage & Safety)"]
        SNAP["PlayerSnapshotStore<br/>原背包/状态事务快照 + 崩服恢复"]
        CFG["Config & RoomRepository (JSON)"]
        DB["SqliteRepository (WAL 模式)"]
        TACZ["TaczAdapter<br/>枪械校验 / 防破坏 / 弹药补给"]
        HOLO["HologramLibFacade<br/>ABI 门控 + 生命周期清理"]
    end

    CMD --> RM
    CMD --> SETUP
    CMD --> ARM
    CMD --> UIA
    EVT --> RM
    EVT --> SETUP
    EVT --> COMBAT
    EVT --> SNAP
    HLCLK --> CHEST

    UIA --> DET
    UIA --> CHEST
    UIA --> FORM
    CHEST --> HOLO
    HUD --> HOLO
    SETUP --> HOLO

    RM --> MODE
    RM --> COMBAT
    RM --> HUD
    RM --> SNAP
    COMBAT --> TACZ
    ARM --> AUDIT
    AUDIT --> TACZ

    RM --> CFG
    ARM --> CFG
    ARM --> DB
    SNAP --> DB
    DET --> DB
```

### 模块职责边界

| 模块 | 核心职责 | 严守边界 |
| --- | --- | --- |
| `core/` | 通用值对象（`Location`、`ArenaBounds`、时间/ID 类型）、全局配置、日志与线程调度封装 | 不依赖具体游戏模式与 UI |
| `room/` | 房间生命周期管理、五阶段状态机、倒计时协程、队伍平衡、补位（JIP）、挂机检测 | 不直接拼装表单/箱子或发包 |
| `mode/` | `IGameMode` 抽象接口与 `TeamDeathmatchMode` 实现（击杀得分、胜负条件、复活点评分） | 通过回调与 `Room` 交互，便于横向扩展新模式 |
| `setup/` | OP 选点会话、热键工具组发放/拦截、撤销栈、HologramLib 3D 悬浮字与线框预览、保存前校验 | 与运行态房间彻底隔离 |
| `armory/` | 军械库单品管理、预设套装管理、玩家自定义配装方案、TaCZ NBT 编解码、原生改枪沙盒与白名单审计 | 所有发往玩家背包的武器必须经此模块审计生成 |
| `ui/` | 终端平台识别（`DeviceDetector`）、`IUiRouter`、PC 端 `ChestUiRenderer`、移动/表单端 `FormUiRenderer` | 两个渲染器共享同一套 `UiViewModel`，业务逻辑零重复 |
| `hud/` | 逐玩家 `ISidebar`、`IBossBar`、Title/ActionBar、强制关闭表单 `IFormControl`、维度切换后 HUD 重建 | 封装玩家离线/跨维时的资源自动回收 |
| `combat/` | 原生伤害钩子、兼容版 TaCZ 命中前策略、助攻窗口、无缝复活、出生保护、呼吸回血及越界警告 | 竞技死亡不触发原版死亡或掉落流程 |
| `storage/` | JSON 仓储（配置/房间/军械库/套装）+ SQLite 仓储（偏好/方案/原背包快照/战绩） | 快照落盘先于清包，保障崩服可 100% 恢复 |
| `integration/` | `HologramLibFacade`（启动时校验 `HOLOGLIB_API_VERSION >= 0x012B00` 与 `abiCompatible`）与 `TaczAdapter` | 集中处理外部前置库的 ABI 与协议兼容 |

---

## 3. 核心 C++ 数据结构设计

> 所有 LeviLamina 26.60 类型均已核对本地 SDK 头文件（`mc/deps/core/platform/BuildPlatform.h`、`mc/deps/input/InputMode.h`、`mc/deps/nbt/CompoundTag.h`、`mc/world/actor/Actor.h`、`mc/world/item/SaveContextFactory.h`）。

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
    bool        inGunsmithSandbox      = false;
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

enum class UiStylePreference : uint8_t {
    Auto  = 0, // 自动判断：Desktop -> Chest, Mobile/Console -> Form
    Chest = 1, // 强制使用 HologramLib 虚拟箱子 UI
    Form  = 2, // 强制使用 LeviLamina 原生表单 UI
};

enum class EffectiveUiMode : uint8_t {
    Chest = 0,
    Form  = 1,
};

struct PlayerUiProfile {
    std::string          uuid;
    UiStylePreference    preference       = UiStylePreference::Auto;
    BuildPlatform        lastPlatform     = BuildPlatform::Unknown;
    ClientDeviceCategory detectedCategory = ClientDeviceCategory::Unknown;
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
    std::string    subCategory;         // 细分标签："AR" / "SMG" / "SR" / "SG" / "HG" / "SCOPE" 等
    std::string    iconItemId           = "minecraft:iron_horse_armor"; // 用于 IContainerMenu 图标展示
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
    std::string                  iconItemId          = "minecraft:iron_chestplate";
    bool                         isDefault           = false; // 超时强开/新手兜底套装
    bool                         allowCustomizeBase  = true;  // 允许玩家作为模板复制并二次改造
    std::vector<KitSlotItem>     items;
    std::optional<BlockLocation> previewChestLoc;    // 绑定真实模板箱坐标（IContainerPreview 只读预览实物）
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

## 4. 多端 UI 自适应与双渲染引擎设计

### 4.1 终端平台判定逻辑（`DeviceDetector`）

在 LeviLamina `26.60.x` 中，每个 `Player` 实例内嵌 `mBuildPlatform`（定义于 `mc/deps/core/platform/BuildPlatform.h`），同时可在 `PlayerConnectEvent` 读取 `ConnectionRequest` 中的输入设备信息。分类映射如下：

| `BuildPlatform` 枚举值 | 整数值 | 判定分类 (`ClientDeviceCategory`) | `Auto` 模式下默认 UI | 说明 |
| --- | --- | --- | --- | --- |
| `Win32` | `8` | `Desktop` | **Chest UI** | Windows GDK 正式版（当前 LeviLamina 客户端主力平台） |
| `UwpDeprecated` / `Osx` / `Linux` | `7 / 3 / 15` | `Desktop` | **Chest UI** | 桌面端兼容映射 |
| `Google` | `1` | `Mobile` | **Form UI** | Android（**预留，待 LL 安卓加载器发布后自动生效**） |
| `IOS` / `Amazon` / `WindowsPhoneDeprecated` | `2 / 4 / 14` | `Mobile` | **Form UI** | 移动触屏端预留 |
| `Sony` / `Nintendo` / `Xbox` | `11 / 12 / 13` | `Console` | **Form UI** | 手柄端预留 |
| `Unknown` / 其他 | `-1` | `Unknown` | **Form UI** | 安全兜底，防止未知终端箱子交互困难 |

**最终生效模式解析算法**：
```cpp
EffectiveUiMode resolveEffectiveUi(Player const& player, UiStylePreference pref) {
    if (pref == UiStylePreference::Chest) return EffectiveUiMode::Chest;
    if (pref == UiStylePreference::Form)  return EffectiveUiMode::Form;
    // Auto 模式
    auto category = classifyPlatform(*player.mBuildPlatform);
    return (category == ClientDeviceCategory::Desktop)
        ? EffectiveUiMode::Chest
        : EffectiveUiMode::Form;
}
```
- 玩家可通过 `/game ui auto|chest|form` 或直接在主菜单右下角按钮一键切换界面风格，**下次打开界面立即生效**，并持久化至 `player_preferences` 表。
- 预留扩展点：`DeviceDetector` 额外缓存 `InputMode`（`Mouse` / `Touch` / `GamePad`），未来安卓端接入外接键鼠时可支持“按输入模式判断”配置项。

### 4.2 抽象 `IUiRouter` 与 ViewModel 解耦

业务代码（房间管理、配装系统、等待区指南针）**永不直接调用 `SimpleForm` 或 `IContainerMenu`**，只构造纯数据 `ViewModel` 并调用 `IUiRouter`：

```cpp
class IUiRenderer {
public:
    virtual ~IUiRenderer() = default;
    virtual void showRoomBrowser(Player& p, RoomBrowserVm const& vm)         = 0;
    virtual void showWaitingHub(Player& p, WaitingHubVm const& vm)           = 0;
    virtual void showTeamSelect(Player& p, TeamSelectVm const& vm)           = 0;
    virtual void showLoadoutCenter(Player& p, LoadoutCenterVm const& vm)     = 0;
    virtual void showPresetKitList(Player& p, PresetKitListVm const& vm)     = 0;
    virtual void showCustomEditor(Player& p, CustomEditorVm const& vm)       = 0;
    virtual void showArmoryPicker(Player& p, ArmoryPickerVm const& vm)       = 0;
    virtual void showAttachmentPicker(Player& p, AttachmentPickerVm const& vm) = 0;
    virtual void showRespawnLoadoutQuickSwitch(Player& p, LoadoutCenterVm const& vm) = 0;
    virtual void showSettingsMenu(Player& p, PlayerSettingsVm const& vm)     = 0;
};
```

### 4.3 PC 端 Chest UI 布局设计（HologramLib `IContainerMenu` + `IContainerPreview`）

基于 HologramLib `26.60.4` 已验证特性制定以下工程约束：
- **不闪烁切页**：首次打开菜单调用 `containerMenus().open(playerName, spec)`（`openDelayTicks = 7`，**不得小于 7**），后续翻页、进入二级菜单、返回上一级全部使用 `containerMenus().update(menuId, newSpec)` 原地刷新，**零 350ms 重开延迟、零闪烁**；局部状态变化（如点击“准备”切换红/绿羊毛）调用 `setItem(menuId, slot, item)` 单格秒刷。
- **NBT 展示规避与实物预览互补**：
  - `ContainerMenuItem` 仅支持 `type / count / damage / name / lore`，不支持 TaCZ 自定义 NBT；因此在 `IContainerMenu` 中，武器/配件采用**分类型原版图标映射**（如步枪→铁剑/弩、狙击→望远镜、霰弹→三叉戟、瞄具→玻璃板、枪口→避雷针、弹匣→铁锭）+ **详细彩色 Lore**（显示枪名、口径、当前 6 槽配件、是否可改）。
  - 凡支持实物查看的预设套装，在套装详情位额外放一颗**「实物预览（末影之眼）」**：点击后先 `close(menuId)`，延迟 2 tick 调用 `containerPreview().preview(playerName, dim, x, y, z, title)` 打开对应隐藏模板箱，**完整呈现 TaCZ 枪械真实 3D/2D 图标、已装配件与弹药数据**，且客户端完全只读不可取走。

#### 典型 Chest UI 页面规划（54 格大箱 / 27 格小箱）

1. **等待区主菜单（27 格 · `rows = 3`）**：
   - `Slot 10`（红/蓝/白旗帜）：选择队伍（Lore 显示红蓝实时人数与当前阵营）
   - `Slot 12`（铁砧/装备架）：武器配装中心（当前已选套装或自定义方案名）
   - `Slot 14`（绿宝石块 / 灰染料）：准备 / 取消准备（点击后 `setItem` 即时切色）
   - `Slot 16`（铁门/红床）：退出当前房间
   - `Slot 22`（命名牌）：界面风格切换（`自动(当前:箱子)` / `强制箱子` / `强制表单`）
   - `Slot 26`（末影之眼）：预览当前装备实物（若已选套装绑定了预览箱，或动态预览箱）
2. **自定义配装与二次改造工作台（54 格 · `rows = 6`）**：
   - 第 1 行（`0..8`）：方案槽位标签（方案 1~5，当前选中高亮）+ 「从管理员预设复制改造」+ 「从裸枪新建」
   - 第 2~3 行：主武器槽（`11`）及其右侧 6 个配件槽（`12` 瞄具、`13` 枪口、`14` 握把、`15` 枪托、`16` 扩容弹匣、`17` 镭射）；副武器槽（`20`）及配件槽；战术物品槽（`29, 30`）
   - 第 5 行（`38` 工作台图标）：**进入 3D 原生改枪沙盒**（发放临时枪械+白名单配件，直接用 TaCZ 原生改枪 UI 实时看 3D 模型装配！）
   - 第 6 行：`45` 返回、`49` 保存并设为当前出战装备、`53` 重置为模板默认值

### 4.4 移动/表单端 Form UI 设计（预留并同步可用）

- 与 `ChestUiRenderer` 实现同一 `IUiRenderer` 接口，使用 `ll::form::SimpleForm`（列表导航、选队、选武器、选配件、切换方案）与 `ll::form::CustomForm`（给方案命名、管理员编辑房间参数）。
- 注意：**管理员编辑房间复杂数值参数（如目标分、局时、友伤开关）无论 PC 还是手机统一使用 `CustomForm`**，输入数字与开关远比箱子高效。
- 开局冲刺倒计时结束瞬间，统一调用 `HologramLib::formControl().closeForm(playerName)` 和 `containerMenus().close(menuId)` 强制关闭所有残留 UI，防止带着菜单进战场。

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

**服务端无损序列化链路（已核对 LL 26.60.10 SDK）**：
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

> **重要兼容性策略**：对“菜单式改枪”，插件先从源武器（裸枪或管理员成品枪）的 `rawItemNbtB64` 解码出 `CompoundTag`，再直接按 `Attachment*` 键替换/删除对应子标签（从军械库中该配件的 `rawItemNbtB64` 提取 `tag` 字段或按 TaCZ-Bedrock 实测结构构造），确保**既不依赖手写 JSON，也与 TaCZ-Bedrock 实际 NBT 格式完全对齐**。

### 5.2 管理员上架流（零手写配置）

1. **上架单品到军械库**：
   - **裸枪上架**：手持一把未装配件的枪械，执行 `/game armory add primary m4a1_bare "M4A1 卡宾枪(裸枪)" --bare --ammo tacz:556x45`（若背包副手或第 2 格放有对应弹药，可自动识别 `AmmoId` 无需手打）。
   - **管理员成品枪上架**：手持管理员已经装好瞄具/枪口/握把的枪，执行 `/game armory add primary m4a1_tac "M4A1 战术特化版" --modifiable true`（默认允许玩家二次改造；传入 `--modifiable false` 则锁定为不可改成品枪）。
   - **配件白名单上架**：手持配件执行 `/game armory add attachment scope_acog "ACOG 4x 瞄具"`，或面对装满配件的箱子执行 `/game armory import-chest attachment` 一键批量导入全箱配件！
   - **战术道具/近战上架**：同上，`category` 设为 `tactical` 或 `melee`。
2. **上架预设套装（Preset Kit）**：
   - 管理员在自己背包（或面前箱子）中摆好整套装备（含主枪、副枪、弹药/弹药盒、近战、战术道具），执行 `/game kit create assault "突击步枪手" --from hand|inv|chest [--default]`。
   - 若使用 `--from chest`，插件自动记录该模板箱坐标到 `previewChestLoc`，玩家在 UI 中即可直接用 `IContainerPreview` 预览真实箱内 TaCZ 装备！

### 5.3 玩家双轨改枪机制（兼顾易用性与原生 3D 体验）

玩家在等待区（或大厅配装台）选择「自定义方案 1~5」时，可任选起点：
- **起点 A · 预设二次改造**：选择任一 `allowCustomizeBase == true` 的管理员预设套装（或成品枪），完整拷贝其武器与当前配件到自己的方案槽，然后替换其中任意不满意的配件或副武器/战术物。
- **起点 B · 裸枪自由改造**：从军械库挑选裸枪，从零自由配置 6 大配件槽、副武器与战术物。

支持两种改造交互方式（数据完全互通，写入同一条 `PlayerCustomLoadout`）：

| 改造方式 | 适用场景 | 核心实现与安全防刷机制 |
| --- | --- | --- |
| **菜单式装配**（Chest UI / Form UI） | 快速换枪换镜、手机端兼容、零动画延迟 | 在 UI 中逐槽位从军械库白名单挑选配件 -> 服务端校验兼容与白名单 -> 直接合并写入 `bakedItemNbtB64` 并存 SQLite。 |
| **原生 3D 改枪沙盒**（TaCZ Refit Screen） | PC 端深度体验 TaCZ 原生 3D 模型预览与实时开镜体验 | 1. 仅限玩家处于**等待区**或**大厅**时可进入 `GunsmithSandboxSession`。<br>2. 锁定移动至安全隔间/禁止丢弃物品/禁止与外部容器交互/禁用伤害输出。<br>3. 清空等待区工具栏，**仅发放**：槽 0 = 待改目标枪械（含当前配件，标记 `gamemod_tacz_sandbox: 1b`）、槽 1~26 = 军械库中该枪可用的白名单配件（各 1 个，全部打上沙盒临时标记）。<br>4. 玩家使用 TaCZ 原生改枪键打开 3D 改枪界面自由插拔配件。<br>5. 点击快捷栏第 8 格「保存并退出」（或输入 `/game gunsmith save`）时，服务端调用 **`WhitelistAuditor::auditGunStack()`** 校验：<br>&nbsp;&nbsp;- 物品 ID 必须为 `tacz:modern_kinetic_gun` 且 `GunId` 与沙盒初始武器严格一致；<br>&nbsp;&nbsp;- 6 个 `Attachment*` 槽中每一个已装配件的 `AttachmentId` 必须存在于军械库已启用白名单（及该枪 `allowedAttachmentIds`）中，且子标签 `Count` 强制规范为 `1b`（杜绝刷配件漏洞）；<br>&nbsp;&nbsp;- 移除沙盒临时标签，重置合法满弹数量，将序列化后的 NBT 写入 SQLite；<br>&nbsp;&nbsp;- **彻底清空沙盒内所有临时枪械与配件，还原等待区工具栏**。<br>6. 任何异常退出（开局倒计时归零、`/game quit`、断线、崩服重启）自动触发强制清包回收，**绝不泄漏任何一把沙盒枪械/配件**。 |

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
     - 若玩家正处于 `GunsmithSandboxSession`，强制中止沙盒并丢弃未保存的临时改动，沿用其上次已保存方案或默认套装。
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
    - `PlayerDisconnectEvent`：若玩家在房内或编辑模式/改枪沙盒中，立即从房间移除并触发人数/胜负重算，**但保留 SQLite 中 `ACTIVE` 快照**。
    - `PlayerJoinEvent`：上线时检查 `player_snapshots` 中的 `ACTIVE` 记录，先解码校验整份快照，再清理临时物品、还原背包与基础状态。房间恢复回全局大厅；选点及独立改枪沙盒按各自上下文恢复。服务端确认玩家数据持久化后才删除快照，失败时保留快照待排查。

---

## 7. 团队死斗战斗规则与 TaCZ-Bedrock 专项适配

### 7.1 伤害拦截、击杀归属与无缝复活流程

1. **原生伤害入口**：`ActorHurtEvent` 不覆盖所有 native 路径。玩家使用已导出的 `Player::$_hurt`，非玩家补拦 `Actor::hurt`。兼容版 TaCZ 会更早在枪弹/爆炸副作用前请求授权；伤害层再次核对：
   - 房内未到战斗阶段的玩家、复活等待的玩家以及受保护大厅/沙盒中的玩家不参与 PvP；正常世界中不受 GameMOD 管理的玩家保留原版规则。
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

### 7.2 局内 HUD（HologramLib）

- **逐玩家侧边栏（`ISidebar`）**：互不干扰，多房间并行各自显示：
  ```text
  §6§l⚔ 攻坚训练场 §r§7(TDM)
  §7剩余时间: §f08:42
  §7----------------
  §c■ 红队: §f32 §7/ 50
  §9■ 蓝队: §f28 §7/ 50
  §7----------------
  §e击杀/死亡: §a8 §7/ §c3
  §e连杀数: §63
  §7配装: §bM4A1 战术版
  ```
- **顶部进度条（`IBossBar`）**：
  - `Preparing`：`§e等待玩家准备中 (4/8 已就绪) · 超时剩余 01:45`（黄色进度条）
  - `Countdown`：`§a全员就绪！游戏将在 7 秒后开始`（绿色进度条）
  - `InGame`：`§c红队 32 §7vs §928 蓝队 §7| §f目标 50`（颜色随领先方动态切换）

### 7.3 TaCZ-Bedrock 专项接入与防护要点

| 专项议题 | 处理策略 |
| --- | --- |
| **子弹/爆炸物破坏地图** | 1. 在 TaCZ 自身关闭碎玻璃、爆炸地形破坏和点火；<br>2. GameMOD 用房间边界和大厅/点位附近的保护范围拦截原版破坏、放置和爆炸写入；匹配兼容版 TaCZ 会额外在枪弹、爆炸回调执行前授权。边界禁止跨维度，不承担未知第三方插件直接写世界的保证。 |
| **爆头与击杀武器名称识别** | 在弹体发射时锁定武器和房间代次；兼容版 TaCZ 在同步伤害调用中提供精确的爆头标志。普通 TaCZ 不提供此标志，不以伤害倍数猜测。击杀播报使用发射时的武器名（如 `§cPlayerA §7[M4A1] ☠ §9PlayerB`）。 |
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
    └── game.db              # SQLite3（WAL 模式：偏好 / 玩家方案 / 防崩快照 / 战绩）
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
  "ui": {
    "defaultPreference": "auto",
    "desktopDefault": "chest",
    "mobileDefault": "form",
    "consoleDefault": "form",
    "chestOpenDelayTicks": 7,
    "allowPlayerSwitchStyle": true
  },
  "loadout": {
    "maxCustomSlotsPerPlayer": 5,
    "allowGunsmithSandbox": true,
    "sandboxTimeoutSec": 180,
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
    "enableSetupVisuals": true,
    "enableSidebar": true,
    "enableBossBar": true,
    "enableContainerPreview": true
  },
  "debug": {
    "verboseLog": false,
    "enableTestHooks": false
  }
}
```
> 注：`76544` 即 `0x012B00`（HologramLib API `1.37.0` / `26.60.4`）。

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
      "iconItemId": "minecraft:iron_sword",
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
      "iconItemId": "minecraft:diamond_sword",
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
      "iconItemId": "minecraft:spyglass",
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
      "iconItemId": "minecraft:iron_chestplate",
      "isDefault": true,
      "allowCustomizeBase": true,
      "previewChestLoc": { "dimension": 0, "x": 1002, "y": 60, "z": 1002 },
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
-- 1. 玩家终端与 UI 风格偏好
CREATE TABLE IF NOT EXISTS player_preferences (
    uuid                TEXT PRIMARY KEY,
    last_name           TEXT NOT NULL,
    ui_style_pref       TEXT NOT NULL DEFAULT 'auto', -- 'auto' | 'chest' | 'form'
    last_build_platform INTEGER NOT NULL DEFAULT -1,  -- BuildPlatform enum int
    last_loadout_ref    TEXT NOT NULL DEFAULT '',     -- 上次使用的配装引用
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
    context_type      TEXT NOT NULL, -- 'room' | 'setup' | 'gunsmith'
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

-- 5. 历史对局记录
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

---

## 9. 指令体系与权限规划

使用 LeviLamina `ll::command::CommandRegistrar` 注册主命令 `/game`（权限分级：`CommandPermissionLevel::Any` vs `CommandPermissionLevel::GameDirectors`）。

### 9.1 玩家指令（所有人可用）

| 指令 | 行为说明 |
| --- | --- |
| `/game` 或 `/game menu` | 按玩家当前生效 UI 模式（PC 默认箱子 / 手机默认表单）打开房间浏览主菜单 |
| `/game list` | 聊天栏打印所有已启用房间及着色状态：<br>· `攻坚训练场 [TDM] 16/16 满员`（`§c` 红）<br>· `靶场 [TDM] 8/16 可加入`（`§a` 绿）<br>· `核弹小镇 [TDM] 10/16 激战中(可补位)`（`§e` 黄）<br>· `货轮 [TDM] 12/16 进行中(已锁)`（`§6` 橙） |
| `/game go <roomName>` | 加入指定房间，备份原背包快照并传送至集结区（支持跨维度），发放等待区指南针工具栏 |
| `/game quit` | 退出当前房间（或改枪沙盒），清空临时装备、还原原背包并统一传送回全局大厅 |
| `/game ready` | 等待区内一键切换准备 / 取消准备（未选队或未选装时提示并自动打开对应菜单） |
| `/game ui [auto\|chest\|form]` | 查询或切换个人界面风格偏好（无参数打印当前平台判定结果与生效模式） |
| `/game loadout` | 在等待区或大厅快捷打开配装中心 |
| `/game gunsmith [save\|cancel]` | 在改枪沙盒中保存当前改造方案或取消退出 |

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
| `/game kit create\|update <kitId> <displayName> [--from inv\|chest\|hand] [--default]` | 从 OP 背包或准星所指箱子创建/更新预设套装（`chest` 自动绑定 `IContainerPreview` 预览箱） |
| `/game kit delete\|list` | 删除或列出预设套装 |
| `/game reload` | 热重载 `config.json`、`armory.json`、`kits.json`（不中断正在进行的对局） |

---

## 10. C++ 工程目录结构与构建配置

### 10.1 目录规划 (`E:\code\LL3\Plugins\Game`)

```text
E:\code\LL3\Plugins\Game\
├── docs/
│   └── TECHNICAL_DESIGN.md              # 本技术设计文档
├── manifest.json                        # LeviLamina 插件清单（声明依赖 HologramLib、TaCZ）
├── xmake.lua                            # clang-cl + C++23 + LL 26.60.* + HologramLib + SQLite3 + JSON
├── third_party/
│   └── hologramlib/                     # HologramLib 26.60.4+ 头文件与导入库 (或通过环境变量 HOLOGRAMLIB_DIR 引入)
│       ├── include/hologramlib/...
│       └── lib/HologramLib.lib
├── src/
│   ├── mod/
│   │   ├── Entry.h / Entry.cpp          # NativeMod 入口 (load / enable / disable / unload) + ABI 版本校验
│   ├── core/
│   │   ├── Types.h                      # Location / ArenaBounds / GlobalLobbyConfig
│   │   ├── Config.h / Config.cpp        # config.json 读写与热重载
│   │   ├── Base64.h / Base64.cpp        # BinaryNBT <-> Base64 编解码
│   │   └── TickScheduler.h / .cpp       # 基于 ll::coro + ServerThreadExecutor 的可靠调度器
│   ├── room/
│   │   ├── RoomTypes.h                  # RoomConfig / RoomState / RoomPlayer / MatchRules
│   │   ├── Room.h / Room.cpp            # 单房状态机、玩家进退、准备/超时/倒计时、JIP、AFK
│   │   └── RoomManager.h / .cpp         # 多房注册表、玩家->房间映射、统一清理
│   ├── mode/
│   │   ├── IGameMode.h                  # 玩法模式策略接口
│   │   ├── TeamDeathmatchMode.h / .cpp  # TDM 完整实现（计分/胜负/MVP）
│   │   └── SpawnSelector.h / .cpp       # 远离敌人 + 防重复智能选点算法
│   ├── setup/
│   │   ├── SetupSession.h / .cpp        # 选点会话、工具栏、撤销栈、点位校验
│   │   └── SetupVisualizer.h / .cpp     # HologramLib 3D 悬浮字/朝向箭头/边界框渲染
│   ├── armory/
│   │   ├── LoadoutTypes.h               # ArmoryItem / PresetKit / PlayerCustomLoadout
│   │   ├── TaczNbtCodec.h / .cpp        # ItemStack <-> BinaryNBT + TaCZ GunId/Attachment* 解析合成
│   │   ├── WhitelistAuditor.h / .cpp    # 配件白名单 + Count 规范化 + 反篡改审计
│   │   ├── ArmoryManager.h / .cpp       # 军械库与预设套装管理 + 箱子批量导入
│   │   └── GunsmithSandbox.h / .cpp     # 原生 3D 改枪沙盒生命周期与强制没收保护
│   ├── ui/
│   │   ├── UiTypes.h                    # ClientDeviceCategory / UiStylePreference / ViewModels
│   │   ├── DeviceDetector.h / .cpp      # BuildPlatform + InputMode 检测与策略解析
│   │   ├── IUiRenderer.h                # 渲染器抽象接口
│   │   ├── ChestUiRenderer.h / .cpp     # HologramLib IContainerMenu + IContainerPreview 实现
│   │   ├── FormUiRenderer.h / .cpp      # ll::form::SimpleForm / CustomForm 实现
│   │   └── UiRouter.h / .cpp            # 根据玩家偏好分发渲染器 + 统一关窗
│   ├── hud/
│   │   └── HudService.h / .cpp          # ISidebar / IBossBar / Title / 跨维度重建
│   ├── combat/
│   │   ├── CombatEngine.h / .cpp        # 原生伤害拦截、友伤、助攻、复活、呼吸回血
│   │   └── ArenaProtector.h / .cpp      # 越界检测、防破坏/爆炸拦截、防丢弃与防容器交互
│   ├── storage/
│   │   ├── JsonStorage.h / .cpp         # 房间 / 军械库 / 套装原子写盘（写临时文件后 rename）
│   │   ├── SqliteDb.h / .cpp            # SQLite 连接与迁移管理 (WAL)
│   │   └── PlayerSnapshotStore.h / .cpp # 原背包快照落盘、归还全局大厅、崩服自愈
│   ├── command/
│   │   └── GameCommand.h / .cpp         # /game 完整指令树与补全
│   └── integration/
│       ├── HologramLibFacade.h / .cpp   # 单例获取、ABI 检查、降级容错
│       └── TaczAdapter.h / .cpp         # TaCZ 伤害源解析、防碎玻璃/爆炸保护、弹药配发
└── tests/
    ├── unit/                            # C++ 离线单元测试（状态机 / 选点算法 / NBT 审计）
    └── e2e/                             # Be.D.D. 0.4.0 + bedboo 自动化测试套件 (Node.js 24+)
        ├── package.json
        ├── scripts/
        │   ├── env-setup.ps1            # 一键初始化 BeDD 测试服与客户端克隆（含部署插件）
        │   └── deploy-mod.ps1           # 编译后拷贝 GameMOD-Tacz.dll 到 BeDD 测试服 mods\
        ├── lib/
        │   ├── bedd-client.mjs          # 封装 BeDD WebSocket (kind=server / kind=client)
        │   └── bot-pool.mjs             # 封装 bedboo 多机器人连接池 (offline + nethernet)
        └── specs/
            ├── 01-room-lifecycle.test.mjs   # 建房校验、状态机、120s 超时(timescale加速)、退房回大厅
            ├── 02-ui-adaptive.test.mjs      # PC 默认箱子 UI、/game ui form 切换、ContainerPreview
            ├── 03-armory-gunsmith.test.mjs  # 预设二次改造、裸枪改枪、3D 沙盒防刷配件审计
            └── 04-tdm-combat.test.mjs       # 跨维传送、TaCZ 实弹交火、友伤屏蔽、无红屏复活、MVP 结算
```

### 10.2 `xmake.lua` 与 `manifest.json` 核心草案

与当前工作区兄弟插件（`IP_addr`、`ServerListEnhancer`）保持一致的现代 LeviLamina `26.60.*` 构建配置：

```lua
-- xmake.lua (核心片段)
add_rules("mode.debug", "mode.release")

if is_plat("windows") then
    set_toolchains("clang-cl")
end

add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")

option("ll_version")
    set_default("26.60.*") -- 实际编译时推荐 xmake repo -u 锁定 >=26.60.12 与 TaCZ-Bedrock 对齐
    set_showmenu(true)
option_end()

option("hologramlib_dir")
    set_default("third_party/hologramlib")
    set_showmenu(true)
    set_description("Path to HologramLib SDK (include/ and lib/)")
option_end()

add_requires("levilamina " .. (get_config("ll_version") or "26.60.*"), { configs = { target_type = "server" } })
add_requires("levibuildscript")
add_requires("nlohmann_json v3.12.0")
add_requires("sqlite3")

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

target("GameMOD-Tacz")
    set_default(true)
    set_kind("shared")
    set_languages("c++23")
    set_symbols("debug")
    add_rules("@levibuildscript/linkrule")
    add_rules("@levibuildscript/modpacker", {
        pluginName = "GameMOD-Tacz",
        modFile    = "GameMOD-Tacz.dll"
    })
    add_packages("levilamina", "nlohmann_json", "sqlite3")

    local holoDir = get_config("hologramlib_dir") or "third_party/hologramlib"
    add_includedirs("src", path.join(holoDir, "include"))
    add_linkdirs(path.join(holoDir, "lib"))
    add_links("HologramLib")

    add_defines("LL_PLAT_S", "NOMINMAX", "UNICODE")
    add_cxflags("/utf-8", "/W4", "/EHs", { tools = { "clang_cl" } })
    add_headerfiles("src/**.h")
    add_files("src/**.cpp")
```

```json
// manifest.json
{
  "name": "${pluginName}",
  "entry": "${modFile}",
  "version": "${modVersion}",
  "type": "native",
  "dependencies": [
    {
      "name": "HologramLib"
    }
  ],
  "optionalDependencies": [
    {
      "name": "TACZ-Bedrock"
    }
  ]
}
```
> 注：将 `TACZ-Bedrock` 放在 `optionalDependencies`（同时运行期检测其是否已加载）有一个巨大好处：**在纯服务端逻辑冒烟测试（无需加载枪包）时插件仍能正常加载并跑通房间/UI/快照测试**，而在完整枪战测试与生产服中自动启用全部 TaCZ 适配能力。

---

## 11. 基于 Be.D.D. 0.4.0 + bedboo 的 AI 自动化测试方案

> 本章节基于 [Be.D.D. 官方文档](https://levimc.org/zh-Hans/tutorials/automate/bedd/)、[Be.D.D. 世界模式](https://levimc.org/zh-Hans/BeDD/guide/modes.html)、[Be.D.D. WebSocket 接口](https://levimc.org/zh-Hans/BeDD/reference/websocket.html)、[bedboo 驱动指南](https://levimc.org/zh-Hans/bedboo/guide/bedd.html) 及本机环境实测编制。

### 11.1 本机已就绪环境核查结果

已确认当前开发机环境状态：
- **Be.D.D. 路径与版本**：`C:\Users\WLK-GAMES\AppData\Local\Programs\BeDD\BeDD.exe`
  - `Be.D.D. 0.4.0`（`protocol 2`，编译基线 `game 1.26.60, LeviLamina 26.60.7`）
  - 数据根目录：`C:\Users\WLK-GAMES\AppData\Local\BeDD`
- **LeviLauncher 基础客户端实例**：`1.26.60.05`（`gdk release`，已安装 LeviLamina **`26.60.13`**，天然满足 TaCZ-Bedrock `>=26.60.12` 要求，可直接被 `BeDD.exe launch` 克隆使用）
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
    RUNNER -- "操控真实玩家(OP/PC玩家): UI树点击箱子与表单、look/button实弹射击" --> CWS
    RUNNER -- "并发控制多玩家选队/准备/移动/退房/断线" --> BOTS
    REAL <-- "NetherNet 127.0.0.1" --> BDS
    BOTS <-- "NetherNet 127.0.0.1" --> BDS
```

**分工优势**：
1. **服务端 WebSocket (`kind: "server"`)**：无需模拟控制台输入即可同步执行 `{ op: "command", command: "..." }` 并拿到结构化 `output[]`；最关键的是可通过 `{ op: "timescale", scale: 10 }`（范围 `0.05..20`）把 **120 秒等待超时**压缩到 **12 秒内**完成真实验证！
2. **1 个 Be.D.D. 真实客户端 (`slot 1`)**：扮演主力视角玩家（可充当 OP 建房选点，也可充当普通 PC 玩家），真实渲染并验证 **HologramLib 虚拟箱子 UI、`IContainerPreview` 预览、原生表单切换、侧边栏/Boss条、3D 悬浮字、TaCZ 3D 改枪界面与实弹射击**。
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
   - `BeDD.exe server init tacz-e2e` 使用 `lip` 安装 BDS 与 LeviLamina；初始化完成后检查测试服 `mods\LeviLamina` 版本，若低于 `26.60.12`，通过 `lip` 升级测试服 LeviLamina 至 `>=26.60.12` 以匹配 `TACZ-Bedrock` 依赖。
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
| **L2 · 真客户端 UI 与改枪 E2E** | `~60s` | `BeDD.exe server` + 1 个 `BeDD` 真客户端 (`slot 1`) + 1 个 `bedboo` 机器人 | ① 真客户端连入后断言识别为 `BuildPlatform::Win32 -> Chest UI`，右键指南针通过 `tap`/`ui` 校验打开 27 格虚拟箱子菜单；② 点击红队羊毛、选择预设套装、点击实物预览触发 `IContainerPreview` 且尝试拿取失败；③ 执行 `/game ui form` 切换为表单模式，用 `ui` 树读取 `SimpleForm` 按钮并按 `[eN]` ref 点击完成选队与准备；④ 测试**基于预设二次改造**与**裸枪改造**并验证持久化；⑤ 进入 3D 改枪沙盒，验证保存合法配件通过、开局强退自动没收临时物品；⑥ 开局瞬间验证 `IFormControl::closeForm` 强关残留表单，验证 `ISidebar` / `IBossBar` 正常下发。 |
| **L3 · TaCZ-Bedrock 实战交火 E2E** | `~60s` | 同 L2（服务端与客户端均加载 `TACZ-Bedrock` + 默认枪包） | ① 开局收到完整 NBT 的 TaCZ 枪械与自动配发弹药；② 对同队机器人开火验证**友军免伤**；③ `look` 瞄准敌对机器人并 `button: attack/use` 实弹击杀，验证击杀数/比分更新、Killfeed、**无原版死亡界面**、3 秒后安全选点复活与 2.5s 出生保护；④ 脱战 5 秒验证呼吸回血；⑤ 达成目标击杀后进入 `Ending` 播报 MVP，8 秒后全员恢复原背包并统一传送回全局大厅。 |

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

  // 验证切换表单 UI 后用 UI 控件树读取与点击（不依赖截图像素）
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
4. **L1/L2/L3 自动化验证**：执行 `node --test tests/e2e/specs/*.test.mjs`，全部基于结构化断言（命令回显、数据包、UI 树、玩家坐标/背包 NBT）。
5. **自动化取证**：若任一用例失败，自动收集服务端 `logs\console.log`、客户端 `logs\latest.log`、当前 `ui` 控件树文本，仅在视觉/箱子渲染异常时按需抓一张 `screenshot` 定位，修复后复跑至全绿。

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
     - `### Platform`：`Server for Windows`（注：官方下拉枚举固定为 `Server for Windows` / `Client for Windows` / `Client for Android`）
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

### 12.2 核心接口 `MCAPI` / `MCNAPI` 预审计（基于 `levilamina 26.60.10` SDK）

在编码启动前已对本设计核心依赖的 BDS 头文件完成首轮静态排查，**目前核心主链路全部落在 `LLAPI` / `MCAPI` 安全区**，并明确标出需避开的相邻 `MCNAPI` 陷阱：

| 业务能力 | 推荐调用的已导出符号 | 导出状态 | 需避开的相邻 `MCNAPI` 陷阱 |
| --- | --- | --- | --- |
| 跨维度带朝向传送 | `Actor::teleport(Vec3 const&, DimensionType, Vec2 const&)` | `LLAPI` | `Actor::chorusFruitTeleport` (`MCNAPI`) |
| 终端平台识别 | `Player::mBuildPlatform`（成员字段，`BuildPlatform.h`） | 字段可读 | — |
| 血量/治疗/清效果/改名 | `Actor::getHealth` / `getMaxHealth` / `heal` / `removeAllEffects` / `setNameTag` | `LLNDAPI` / `MCAPI` | — |
| 背包与快捷栏 | `Player::getInventory` / `getSelectedItem` / `getSelectedItemSlot` / `addAndRefresh` / `Mob::refreshInventory` | `LLNDAPI` / `LLAPI` | — |
| 护甲与副手读写 | `Actor::getArmor` / `getOffhandSlot` / `Player::$setArmor` / `Player::$setOffhandSlot`（虚调用 `Player::setArmor` / `setOffhandSlot`） | `LLNDAPI` / `MCAPI` | **`Actor::$setOffhandSlot` 为 `MCNAPI`**，必须经 `Player` 虚接口调用 |
| 切换冒险/生存模式 | `Player::setPlayerGameType(GameType)`（`Player::$setPlayerGameType`） | `MCAPI` | **`Player::_setPlayerGameType` 为 `MCNAPI`**，禁止调用内部下划线版 |
| 完整物品 NBT 序列化 | `SaveContextFactory::createCloneSaveContext()` + `ItemStackBase::save(SaveContext const&)` + `ItemStack::fromTag(CompoundTag const&)` + `CompoundTag::toBinaryNbt` / `fromBinaryNbt` | `MCAPI` / `LLNDAPI` | — |
| 原生表单与事件 | `ll::form::SimpleForm` / `CustomForm`、`ll::event::*`、`ll::command::CommandRegistrar` | `LLAPI` | — |
| 虚拟箱子/预览/HUD/隐身/复活 | 启动时校验 `HologramLib.dll` 导出的 ABI 后调用纯虚接口；不依赖 `.lib` | 独立前置 DLL | `ILocatorBar` 已移除，严禁调用 |

> **重点留意的高风险区（后续编码需实测验证）**：`Explosion` 爆炸破坏方块拦截、`Player` 丢弃物品/容器移动拦截、饱食度/饱和度直接属性写入（`MutableAttribute`）、以及 `TaCZ-Bedrock` 伤害源深层追踪。这些区域一旦在编译时触发任何 `MCNAPI` `LNK2019`，即刻触发 12.1 停机上报流程。

---

## 13. 分期实施路线图与开发前技术验证（Spike）

### 13.1 编码前 3 项快速技术验证（Spike，预计 0.5 天）

在写主业务代码前，优先用极小验证代码/测试服跑通 3 个外部集成未知点，避免返工：

1. **Spike-1（TaCZ-Bedrock 伤害源与防破坏实测）**：
   - 在 BeDD 测试服中加载 `TACZ-Bedrock` + 极简监听插件，实弹射击一次机器人，打印 `ActorHurtEvent` 的 `source().getCause()`、`getDamagingEntityUniqueID()`、`getEntityUniqueID()` 以及子弹击碎玻璃/手雷爆炸触发的事件类型，确认友伤拦截与爆头判定的精确方式。
2. **Spike-2（TaCZ-Bedrock 物品 NBT 结构与改枪合成验证）**：
   - 对游戏内真实 `tacz:modern_kinetic_gun`、`tacz:attachment`、`tacz:ammo_box` 调用 `ItemStack::save()` 并导出 SNBT，确认 `Attachment*` 子标签在基岩版 `TaCZ-Bedrock` 中的精确键名与结构（验证是直接存于 `UserData` 还是嵌套 `tag` 内）。
3. **Spike-3（HologramLib 26.60.4 SDK 链接与 BeDD 多模组联调）**：
   - 获取 HologramLib 26.60.4 头文件与 `.lib`，完成 `GameMOD-Tacz` 空壳编译，在 `BeDD` 测试服验证 `--allow-firewall-prompt` 下 `BeDD-server` + `HologramLib` + `TACZ-Bedrock` + `GameMOD-Tacz` 四模组协同启动无报错，并验证 `IContainerMenu` 与 `IContainerPreview` 在真客户端 `slot 1` 正常渲染。

### 13.2 里程碑交付计划

| 阶段 | 交付内容 | 自动化验收标准（Be.D.D.） |
| --- | --- | --- |
| **M0 · 脚手架与测试底座** | `xmake.lua`、`manifest.json`、HologramLib ABI 接入、SQLite/JSON 基础设施、`tests/e2e` 初始化脚本 + 3 项 Spike 结论落盘 | 插件成功加载，BeDD `ClientServer` + `bedboo` 连通 |
| **M1 · 房间与通用选点 MVP** | 全局大厅 (`/game setlobby`)、`/game new` 与通用选点工具栏（含 HologramLib 3D 可视化）、跨维度支持、五阶段状态机（含 120s 超时强开）、原背包快照与崩服自愈 | 通过 `L0` + `L1` 全部用例（含 `timescale=10` 超时强开与断线回大厅） |
| **M2 · 双端 UI 与军械库基础** | `DeviceDetector` (`BuildPlatform` 自动判断 + `/game ui` 手动切换)、`ChestUiRenderer` (`IContainerMenu` + `IContainerPreview`)、`FormUiRenderer`、管理员军械库与预设套装上架 | 通过 `L2` 选队/选装/箱子与表单互切/容器只读预览用例 |
| **M3 · 高自由度改枪系统** | 玩家 5 套自定义方案、预设二次改造、裸枪自由装配（菜单式 + 原生 3D 改枪沙盒）、`WhitelistAuditor` 配件白名单与防刷审计、弹药自动配发 | 通过 `L2` 改枪保存、非白名单配件拦截、异常退出沙盒零泄露用例 |
| **M4 · 团队死斗战斗闭环** | `TeamDeathmatchMode`、TaCZ 伤害归属/友伤屏蔽/防破坏、无红屏无缝复活、智能防堵复活点、呼吸回血、侧边栏/Boss条、MVP 结算与战绩入库 | 通过 `L3` 实弹交火全流程回归测试，达成可开服公测状态 |
| **M5 · 扩展玩法** | 据点争夺 (`dom`)、爆破 (`snd`)、个人死斗 (`ffa`)、击杀点与武器解锁 | Be.D.D. 多人对局验证模式目标、结算及击杀点；解锁持久化与防重复扣费由单测验证 |

Android 端 LeviLamina/TaCZ 客户端支持及触屏专项验收取决于对应运行时正式可用，不是本 Windows x64 交付的兼容承诺。
