# GameMOD-Tacz 的原生 TaCZ 兼容层

普通 [TaCZ-Bedrock 1.2.0-beta.1](https://github.com/MRUIAW/TACZ-Bedrock/tree/8309caa59e55cb800e0836d4c3ab8ab659b31143) 不提供 GameMOD 原生策略接口。菜单式装配不依赖这个兼容层；3D 沙盒、TaCZ 权威爆头和命中前副作用拦截使用下面的**配对服务端及客户端**。构建与部署须使用 Windows x64；GameMOD 目前只在识别到 LeviLamina 26.60.13 及匹配策略时尝试启用。

## 安装匹配的二进制

[GameMOD-Tacz Releases](https://github.com/owoser/GameMOD-Tacz/releases) 的 `TaCZ-Bedrock-GameMOD-<版本>-windows-x64-pair.zip` 中，`server/tacz.dll` 用在服务端，`client/tacz.dll` 用在每位玩家的 Windows 客户端。先按上游说明安装对应平台的 TaCZ 1.2.0-beta.1 及其依赖，再关服、彻底退出客户端并备份原 DLL。只替换各端 `mods/tacz/tacz.dll`，保留原 manifest、配置、资源和枪包；客户端不安装 GameMOD。`corresponding-source.tar.gz` 是同版兼容二进制的对应源码，不是安装包。

## 从源码构建

在 GameMOD 仓库根执行（每次使用新的 `WorkName`）：

```powershell
pwsh -File compat/tacz/Prepare-Provider.ps1 -WorkName provider-server -WithCombatPolicy
pwsh -File compat/tacz/Prepare-Provider.ps1 -WorkName provider-client -WithCombatPolicy
```

准备脚本校验锁定的提交压缩包、补丁应用和 ABI 头文件；不修改已有检出，不安装任何东西。之后分别进入 `compat/tacz/.stage/provider-server` 和 `compat/tacz/.stage/provider-client`：

```powershell
# 在 provider-server 中执行；在 provider-client 中把 server 改为 client。
$project = (Get-Location).Path
$env:XMAKE_PROJECT_DIR = $project
xmake f -P $project -a x64 -m release -p windows --target_type=server --toolchain=clang-cl -y
xmake build -P $project -y tacz
```

保留上游构建锁定的 **LeviLamina SDK 26.60.12** 和 BedrockData。

先按上游说明安装对应平台的 TaCZ 1.2.0-beta.1 及其依赖，为原 DLL 做备份。关服、彻底退出客户端后，分别在两端用各自构建目录 `bin/tacz/tacz.dll` 替换 `mods/tacz/tacz.dll`；不要混用 server/client 文件，也不要覆盖枪包、配置或资源包。客户端只换 TaCZ，不安装 GameMOD。此补丁对改枪数据使用 rev4，未配对的原版客户端不具备 3D 沙盒资格。

启用前验证该部署的实际连通、实弹与沙盒流程。修改 GameMOD 配置的 `loadout.allowGunsmithSandbox` 为 `true` 并完整重启。用玩家身份登录，先退出背包或真实容器，在受保护全局大厅或等待区运行 `/game gunsmith` 检查。此开关不能跳过服务端与客户端的能力验证；不能热卸载兼容层，也不能在旧客户端保持连接时更换 DLL。

## 校验与授权边界

- [0001：改枪请求策略](<0001-managed-refit-policy.patch>)：使用 `gamemod_tacz_refit_policy_v1`，服务器主线程审阅经过认证的连接、subclient、actor、会话及递增序列。32 位小写十六进制会话值只绑定本次发行的物品和连接，并非客户端二进制证明。无已登记回调、超时、过期或身份不符时，不提交受管理的修改。
- [0002：原生战斗策略](<0002-native-combat-policy.patch>)：使用 `gamemod_tacz_combat_policy_v1`。在发射托管弹体时记录房间/回合/玩家/出生代次和武器，伤害前拦截跨房、友伤与出生保护，方块/点火/爆炸地形写入单独校验。爆头标记直接来自当前 TaCZ 命中计算，不从伤害倍数反推。
- [0003：沙盒隔离与提交检查](<0003-native-sandbox-ingress.patch>)：`gamemod_tacz_refit_ready_v1` 需要精确的当前改枪租约、启用的战斗策略、实时连接与无冲突的原生容器或游标；在改枪第一次库存写入前重新校验。阻断持有临时物品时 TaCZ 的开火、换弹、卸弹、换枪机、装填、原生工作台、陈列板与弹药存储等直接入口；GameMOD 另行负责原版库存、方块、结算与快照。只允许按白名单安装或卸下实际配件，扩容弹匣和变体操作留给菜单。
- 主机只从 LeviLamina 登记的对应 native 模组获取只读版本化 ABI，并持有该 DLL 引用。注销必须匹配 owner 和 generation，等待在途操作退出；先停止新会话、退役两份策略，再按房间/沙盒快照恢复。未能确认归还时保留活动快照，不做不安全的热加载。

## 来源与许可

此兼容层是对 [MRUIAW/TACZ-Bedrock 提交 8309caa](https://github.com/MRUIAW/TACZ-Bedrock/tree/8309caa59e55cb800e0836d4c3ab8ab659b31143) 的修改；源码由该上游提交、此目录的补丁、ABI 头及构建说明组成，采用 [GNU GPL 3.0](<LICENSE>)。兼容层不修改或重新授权 TaCZ 枪包；上游 TaCZ 名称、枪包及素材由各作者按其各自许可提供（默认枪包为 [CC BY-NC-ND 4.0](https://creativecommons.org/licenses/by-nc-nd/4.0/)）。不要把枪包的许可误当成程序的 GPL。
