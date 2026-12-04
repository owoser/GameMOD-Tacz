# GameMOD-Tacz 隔离端到端测试

只对专用的可丢弃测试世界运行：用例会授予机器人 OP、修改方块、写房间与装备数据并重启服务器。不要用真实地图、生产配置或真实背包。多人机器人测试需要 **仅监听回环地址** 的 NetherNet 测试服；关闭在线认证仅限该环境。

## 准备与运行

1. 使用 Be.D.D. 0.4.0 创建 `tacz-e2e` 专用服务器槽位，安装 BDS 1.26.60.6、LeviLamina 26.60.13、HologramLib 26.60.8、TaCZ-Bedrock 1.2.0-beta.1 和 UtilityRenderDistanceExpansion 1.1.0。保证回环 NetherNet 可用，打开测试世界作弊，配置 BeDD-server 管理连接。多人测试需要给各连接留出独立的 UDP 端口：本机联调用 `server-ip=127.0.0.1`、`server-port=19140` 和 `server-udp-ports=127.0.0.1:19142-19155:19142-19155`，不要把 UDP 范围设成单端口。若仅本机测试因 STUN / 联网信令而启动失败，检查测试槽的 LeviLamina `targeted.netherNetPatch` 和 STUN 配置。
2. 在仓库根执行 `xmake build -y`。在此目录执行 `npm run setup:bedboo` 安装机器人依赖（需要 Node.js 24+ 和 pnpm），然后执行：

```powershell
npm run deploy
$env:E2E_REQUIRE_MOD = '1'
npm test
```

如果本机的 npm 用户配置损坏，可以直接运行：

```powershell
pwsh -NoProfile -File scripts/deploy-mod.ps1
$env:E2E_REQUIRE_MOD = '1'
node --test --test-concurrency=1 specs/*.test.mjs
```

工具默认查找本机 Be.D.D. 和 bedboo；必要时通过 `BEDD_EXE`、`BEDBOO_ENTRY` 指定路径。用例分为以下几层：

- `00`–`02`：启动、房间选点及配置、多人准备与超时、退房和断线快照恢复。
- `03`：箱子菜单与表单协议，使用实际 TaCZ 物品验证军械库和预设捕获。
- `04`、`06`：多人 TDM、DOM、SND、FFA，覆盖计分、结算、补位规则和背包恢复；`/damage` 不等同真实枪弹。
- `05`：真实 Windows 客户端验证可操作的表单，并使用 TaCZ 的实际开火输入、弹药变化和服务端生命值证明真实命中。
- `07`：仅匹配兼容版 TaCZ 的真实客户端 3D 改枪用例；需要明确指定两端二进制哈希并准备大厅和沙盒配置。
- `08`：真实客户端打开 HologramLib 实物预览，核对枪械 NBT 和预览前后库存；部署 [HologramLib 兼容版](<../../compat/hologramlib/README.md>)到停止的隔离测试服，保留原 manifest，再通过 `E2E_CONTAINER_PREVIEW=1` 启用。

## 真实客户端与兼容版 TaCZ

配置 Be.D.D. 0.4.0 的专用客户端克隆（基岩版 1.26.60.05、LeviLamina 26.60.13、`Remote` 或 `ClientServer`），将 `BEDD_INSTANCES_DIR` 指向克隆根目录。必须是在独立测试机或当前可用的交互式 Windows 桌面上运行，不能在同一时间启动另一个测试进程或使用测试槽。真实客户端默认槽位 1，可通过 `E2E_REAL_CLIENT_SLOT` 指定其他槽。运行普通真实客户端用例：

```powershell
$env:E2E_REQUIRE_MOD = '1'
$env:E2E_REAL_CLIENT = '1'
node --test specs/05-real-client.test.mjs
```

对兼容版，先按[兼容层说明](<../../compat/tacz/README.md>)分别构建 TaCZ 的服务端及客户端。在**专用测试服和专用客户端克隆**的根目录各放一个 `.gamemod-native-e2e`，内容为 `GameMOD-TaCZ native E2E`。退出这一对进程后，使用 [专用部署脚本](<scripts/deploy-native-provider.ps1>)，脚本会确认回环专用服、安装版本、客户端目录、原 DLL 备份和两端二进制哈希，不会停止已有进程：

```powershell
$artifacts = ./scripts/deploy-native-provider.ps1 -ServerDll '<服务端 tacz.dll>' -ClientDll '<客户端 tacz.dll>' -BackupName native-test
$env:E2E_NATIVE_REFIT_SERVER_SHA256 = $artifacts.ServerSha256
$env:E2E_NATIVE_REFIT_CLIENT_SHA256 = $artifacts.ClientSha256
$env:E2E_REAL_CLIENT = '1'
$env:E2E_NATIVE_COMBAT = '1'
$env:E2E_NATIVE_REFIT = '1'
$env:E2E_CONTAINER_PREVIEW = '1'
node --test --test-concurrency=1 specs/05-real-client.test.mjs specs/07-native-refit.test.mjs specs/08-container-preview.test.mjs
```

执行 `07` 前先在测试服设置主世界的安全全局大厅，确认大厅保护、表单样式切换和 `loadout.allowGunsmithSandbox` 均已开启；真实账号应为非 OP、处于生存模式、使用 1 号空白配装方案及默认 `Z` 改枪键。保留正常游戏存档，不要拷贝到该克隆。恢复两端普通 DLL 时，先停服和退出克隆，再执行 `./scripts/deploy-native-provider.ps1 -Restore -BackupName native-test`。这些是精确版本测试，并不覆盖所有枪包或移动端加载器。
