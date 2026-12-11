# 基岩行动 (Bedrock Ops) 项目规范

## 开工前

- 《基岩行动》（Bedrock Ops，简称 **BO**）是面向 Minecraft 基岩版的 Windows x64 双端原生模组；模组与 DLL 使用 `BedrockOps`，GitHub 仓库与 lip 包为 [owoser/Bedrock-Ops](https://github.com/owoser/Bedrock-Ops)。服务端业务代码在 `src/`。先读 [使用说明](README.md)、[技术设计](docs/TECHNICAL_DESIGN.md) 与任务涉及的实现；测试和版本结论以 [验收记录](docs/VERIFICATION.md) 为准。不要将设计草案接口当作运行时契约。
- 主插件使用 C++23、clang-cl、xmake。[构建配置](xmake.lua) 和 [版本记录](version.json) 已固定使用官方 LeviLamina `26.60.14` SDK（含 `Actor::$lerpMotion` 导出）。[lip.toml](lip.toml) 的目标支持范围为 **LeviLamina `>=26.60.14 <26.61.0`**；运行目标是 BDS `1.26.60.6` 和基岩版客户端 `1.26.60.05`。编译目标、历史测试和本次运行验收不能混为一谈。其他补丁版本或 Android、iOS、主机支持须分别验证。
- 原生 ABI 只走核实过的公开符号或明确声明的兼容接口。若编译/链接确认功能必需且缺少 MCNAPI 导出，立即停下该开发，汇总 MSVC 修饰符号、所需类、平台和理由，按 [LiteLDev/mcapi-requests #352](https://github.com/LiteLDev/mcapi-requests/issues/352) 提报；不绕过，不使用猜测偏移或伪造导出。常规语法、依赖和工具链错误不按缺符号上报。

## 实现与数据

- 游戏玩法及房间状态由服务端决定。新点位必须携带维度；跨房、跨维度和过期会话不能互相影响。库存替换前完成持久化快照；恢复失败时保留活动快照供排查，不删除记录来解除阻塞。校验 TaCZ 白名单和会话后才能写装备，不接受客户端提供的整份枪械标签。
- 当前部署只采用官方前置：TaCZ-Bedrock 升级为官方 **`1.2.0-beta.2+`**（`>=1.2.0-beta.2 <2.0.0`，含正式 C++ SDK `tacz::api`，上游 `#4` 已关闭完成）；上游 `dev` 只用于审查，反馈需当次授权；不构建、部署或维护私有 TaCZ 分支。原上游 `#1`（改枪前事件）与 `#2`（爆炸前置事件）由插件侧自行实现（`AttachmentLock` 封锁 + `ExplodeComponent::explode` 局部防炸 + `Actor::$lerpMotion` 击退拦截，[LiteLDev/mcapi-requests#393](https://github.com/LiteLDev/mcapi-requests/issues/393) 已合并关闭，随 LL `26.60.14` 发版导出）。地图模板编解码采用 `StructGenPack (SGPK) v1.3.0`（纯 MIT 协议）**源码编入**。全部玩家 UI、改枪（枪匠台）、选队、套装预览与局内 HUD 已确立由配套客户端全面接管，不再设计或维护箱子 UI（`IContainerMenu`）与表单 UI（`ll::form`），不维护 HologramLib 兼容分支、不额外部署私有 DLL；仓库早期服务端原型中遗留的箱子/表单代码待配套客户端底座落地时清理移除。
- `build/`、`bin/`、`.xmake/`、`compat/**/.stage/`、本机 `.dsh/`、运行数据库和测试数据不纳入源码变更。临时构建/调试日志写进 `build/logs/`；发行验收日志可按版本留档，完结后可清理重复日志。

## 验证与交付

- C++ 修改跑 `xmake build -y`；核心规则和数据层跑 `pwsh -NoProfile -File tests/unit/run_unit_tests.ps1`。涉及房间、真实 TaCZ 或库存的变更，按 [Be.D.D. 测试说明](tests/e2e/README.md) 在隔离回环测试服和专用客户端克隆验证，不改生产世界、日常客户端、玩家数据或其他项目。区分 `/damage` 流程用例与真实客户端触发的枪弹用例。
- 只有当次用户明确授权才提交或推送发行版。发布前核对 [版本记录](version.json) 的 `version`、`leviLaminaVersion`、`revision` 和可选 `prerelease`，以及 [lip.toml](lip.toml) 的版本/依赖范围（`LeviLamina >=26.60.14 <26.61.0`）、构建后的 manifest、Git 标签和发行包 SHA-256。基础版本的末段按 SDK 补丁号 × 1000 + 修订号计算。当前处于 beta 预发布阶段，由 `prerelease` 拼出 `-beta<TaCZ基线>-<YYYYMMDDHHmm>`（其中 `beta2` 代表基于 TaCZ `beta.2`，末尾为构建时读取的本地系统时间，可通过 `scripts/build-release.ps1 -StampBuildTime` 自动写入），当前预发布系列为 `26.60.14001-beta2`，完整版本以构建时生成的信息为准。**在用户明确要求变更版本号规则或去掉 `-beta` 后缀前，保持该命名格式并在构建时实时刷新时间戳；不得擅自去掉后缀或改动修订号。** 不打包私有前置 DLL，不用未通过的回归冒充正式验收。

## 自动迭代与 AOCI

- 只使用本项目 [MCP 配置](.dsh/mcp.json) 的 `aoci_gamemod_tacz`（现有 MCP 服务 ID，不是模组 ID）；不得向全局 MCP 加 AOCI 或替其他项目配置。首次建立、后续治理和恢复以当前 `aoci_rules`、`aoci_overview` 及实时 Guide 为准。不得手改正式 AOCI 索引，不用文件名、符号或通用模板批量合成 Entry。
- 每次改动先落实业务与验证。稳定后只做一次维护入口检查：若受管对象变化，调用 `aoci_maintain`；有语义候选则基于实际证据提交完整当前批次，按 Guide Continue 至剩余为零并核对 Verify/Check。纯只读或只改构建产物不触发维护。遇到审批、Recovery、安全边界或证据不足，按工具结果停下或登记，不静默强推。
- 若本次工作改变了长期约束（目录、ABI、验证门槛、数据安全或发布规则），在同一任务同步更新本文件及受影响的开发文档，再做 AOCI 收尾；不把一次性执行日志写成规范。这里的自动迭代是后续 Agent 每次任务的收尾规则，不是后台定时器、不自动提交或发布。
