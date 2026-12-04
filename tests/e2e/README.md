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

工具默认查找本机 Be.D.D. 和 bedboo；必要时通过 `BEDD_EXE`、`BEDBOO_ENTRY` 指定路径。真实客户端用例为可选路径，不适合无人值守服务器。测试服联调通过不代表已经验证实际枪弹、每种枪包或不同设备的显示效果。

- L1：服务器启动、插件加载、房间配置与状态流转。
- L2：表单与箱子菜单协议测试；另通过 TaCZ 默认枪包创建实际枪械和弹药，验证上架和预设保存。协议断言并不覆盖真实客户端渲染。
- L3：三人对局验证实际 TaCZ 套装下发，并用 `/damage` 验证友伤、计分、复活、结算和背包恢复；实际开火、枪包配件兼容和真实客户端操作仍需验收。
