# GameMOD-Tacz 隔离端到端测试

只对专用可丢弃测试世界运行：用例会授予机器人 OP、修改测试方块、写测试房间和装备数据。不要用生产设置、日常客户端或真实玩家背包。多人机器人联调使用只监听回环地址的 NetherNet 测试服；关闭在线认证只限该环境。

## 准备

1. 使用 Be.D.D. 0.4.0 创建 `tacz-e2e` 专用槽位：BDS 1.26.60.6、LeviLamina 26.60.13、官方 HologramLib 26.60.8、官方 TaCZ-Bedrock 1.2.0-beta.1 和 UtilityRenderDistanceExpansion 1.1.0。打开测试世界作弊和 BeDD-server 管理连接。示例属性：`server-ip=127.0.0.1`、`server-port=19140`、`server-udp-ports=127.0.0.1:19142-19155:19142-19155`。多个客户端需要独立 UDP 端口；若只监听回环时 STUN 导致启动失败，检查测试槽的 `targeted.netherNetPatch` 与 STUN 配置。
2. 在仓库根执行 `xmake build -y`。在此目录执行 `npm run setup:bedboo`（需要 Node.js 24+、pnpm），然后执行：

```powershell
pwsh -NoProfile -File scripts/deploy-mod.ps1
$env:E2E_REQUIRE_MOD = '1'
node --test --test-concurrency=1 specs/*.test.mjs
```

工具默认查找本机 Be.D.D. 和 bedboo；可用 `BEDD_EXE`、`BEDBOO_ENTRY` 指定路径。

- `00`–`03`：启动、配置与设点、两人准备与超时、退房和断线恢复、箱式菜单与表单、官方 TaCZ 物品入库。
- `04`、`06`：四种模式的多人玩法、计分、结算与库存恢复；`/damage` 不代表实弹。
- `05`：真实客户端操作表单，按实际攻击输入、弹药变化及服务器生命值核对真实枪弹。
- `08`：真实客户端从远处通过表单打开官方 HologramLib 的只读虚拟箱，核对枪械摘要、查看者背包和真实来源库存。此处的展示条目不是 TaCZ NBT 的复制。

## 真实客户端

准备专用 Be.D.D. 客户端克隆（基岩版 1.26.60.05、LeviLamina 26.60.13、官方 TaCZ beta.1），并把 `BEDD_INSTANCES_DIR` 指向克隆根目录；默认槽位为 1，也可通过 `E2E_REAL_CLIENT_SLOT` 指定。需要独立测试机或可用的交互式 Windows 桌面，不能并行占用同一服务器或客户端槽位。

```powershell
$env:E2E_REQUIRE_MOD = '1'
$env:E2E_REAL_CLIENT = '1'
$env:E2E_CONTAINER_PREVIEW = '1'
node --test --test-concurrency=1 specs/05-real-client.test.mjs specs/08-container-preview.test.mjs
```

不部署旧私有兼容 DLL，不将旧版本的 3D 改枪、权威爆头和原生副作用验收套到当前官方组合。
