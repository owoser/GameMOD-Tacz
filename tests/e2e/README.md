# 基岩行动 (Bedrock Ops) 隔离端到端测试

只在**专用、可丢弃的回环测试世界**运行。这些用例会授予测试身份 OP，创建建筑、SGPK 模板和套装，修改测试世界和 BedrockOps 数据，有些用例会重启 BDS。不要使用生产存档、常用客户端或真实玩家数据，不要复用测试产物开服；一次只运行一套测试。

## 环境与部署

| 组件 | E2E 精确基线 |
| --- | --- |
| Be.D.D. | `0.4.0`（管理协议 `2`），Node.js `>=24`，LiteLDev/bedboo |
| Minecraft | BDS `1.26.60.6`，Windows 客户端 `1.26.60.05` |
| LeviLamina | 双端 `26.60.14` |
| TaCZ-Bedrock | 双端官方 `1.2.0-beta.2`，同一版原厂测试枪包；双端 URDE `1.1.0` |
| HologramLib | 服务端官方 `26.60.8` |
| BedrockOps | 双端版本从 [version.json](<../../version.json>) 动态读取：服务端 `BedrockOps-server-v*.zip` + 同版本配套客户端 `BedrockOps-client-v*.mcmod` |

1. 创建停止状态的 `tacz-e2e` Be.D.D. 专用服务器槽。用默认 BedrockOps 设置（主世界槽位、离大厅 ≥3000 格、友伤关闭、复活保护 2.5 秒），在楼层 `y=79` 附近留够虚空空间，不要让原始地形占用动态槽。配置 `server-ip=127.0.0.1`、`enable-lan-visibility=false`、`online-mode=false`、`allow-cheats=true`、`server-port=19140`、`server-udp-ports=127.0.0.1:19142-19155:19142-19155`。如果回环 NetherNet 被 STUN 阻塞，检查该测试槽的 `targeted.netherNetPatch`；不要改成公网监听。
2. 按[根目录说明](<../../README.md>)构建、安装服务端。LeviLamina 从 `mods/BedrockOps/` 自动加载 `behavior_packs/bedrockops_bp` 和 `resource_packs/bedrockops_rp`；不要在世界中手动注册这两份包。若使用 [deploy-mod.ps1](<scripts/deploy-mod.ps1>)，请确认测试槽已停止，再从**服务端**产物目录部署。脚本会移除旧模组目录和手动安装的测试包。两个 `xmake` 目标共享 `bin/BedrockOps/`，不要用客户端产物覆盖 BDS。用例会关闭火焰蔓延和自然刷怪。
3. 在 `tests/e2e/` 执行 `npm run setup:bedboo`（需要 pnpm），或用 `BEDBOO_ENTRY` 指向已安装的 bedboo。可用 `BEDD_EXE` 指定 Be.D.D. CLI、`E2E_SERVER_NAME` 指定另一个以 `-e2e` 结尾的独立回环槽。

```powershell
$env:E2E_RUN = '1'
npm test
```

默认未设置 `E2E_RUN=1` 时，`npm test` 只发现用例，不启动 BDS；兼容显式设置 `E2E_REQUIRE_MOD=1`。开启测试后，缺少/mod 版本不匹配、网络失败、用例超时均为失败，不当作通过。测试只关闭它启动的 BDS PID；fixture 会留在这个可丢弃槽，重复测试前建议恢复空白测试世界与 BedrockOps 测试数据。使用 Node.js 语法检查不需要部署：

```powershell
Get-ChildItem -Recurse -File -Filter *.mjs | ForEach-Object {
    node --check $_.FullName
    if ($LASTEXITCODE -ne 0) { throw "Syntax check failed: $($_.FullName)" }
}
```

| 用例 | 验收范围 |
| --- | --- |
| `00` | 只注册官方 TaCZ、不注册 BedrockOps 的 bedboo 必须被拒绝（超时不算）；注册包但应用层协议错误也拒入；匹配协议可获得 Welcome 和原生玩家中心。 |
| `01` | OP `/bo template create` → 框选/标点 → `/bo save` 确认真实 `.sgpk`，`/bo template rule` 修改破坏上限；`/bo create` 生成动态房，`/bo join` 使用 6 位码验证房间密码后加入，离房清临时包。 |
| `02` | 准备门槛、倒计时及战斗状态；原生撤离确认取消、断线重连回大厅及 `bedrockops:lobby_hub` 重发。 |
| `03` | 用官方 TaCZ 真实预设录入军械；`/bo loadout`、`/bo shop`、`/bo supply` 检查原生页面数据包、枪械目录的 TaCZ 类型、预设及钱包。 |
| `04` / `06` | TDM 友伤、团队计分、待复活热栏和无原版死亡流程复活，DOM 争夺/占领、SND 安装取消与拆弹、FFA 个人计分，通过原生 HUD/战绩包断言。有针对性使用 `/damage` 验证规则，**不是实弹验收**。 |
| `05` | 真实配套客户端截图：枪匠台武器类型、独立阵营选择、双栏候场、房主控制台 Bot 禁用态、待复活重新部署；另用 Be.D.D. 真实输入触发 TaCZ AK/RPG，记录弹药消耗、敌方 HP/位移、禁炸房方块及爆炸表现包。 |
| `07` | 管理员完整工作流，含军械库类型和商品上架/下架状态、局内商城/物资/玩家中心门禁；`E2E_REAL_CLIENT=1` 时另截原生管理页并点击已上架军械的「编辑商品」。 |
| `08` | `/bostop --force` 留账，重启后清槽/旧码失效、玩家归位；普通 `/bostop` 清槽后退出。 |

bedboo 的正例实现必要的 LeviLamina 注册和 BedrockOps 协议，是网络/逻辑测试夹具，不是实际显示 UI 的客户端；用例 `05` 才覆盖发布件。服务端/客户端核心包均为 `Optional=false`，不以旧箱子界面、表单或绕过准入作为替代。

## 真实客户端与 Spike-4

将配套客户端 `.mcmod` **直接导入 LeviLauncher/对应 `lip` 客户端工作区**（包内根平铺）；使用专用 Be.D.D. 客户端副本，配置 `ClientServer` 或 `Remote`、启用 tap 与允许管理端 `command_request`，将 `BEDD_INSTANCES_DIR` 指向该副本根目录（槽位由 `E2E_REAL_CLIENT_SLOT` 指定，默认 1）。脚本核对双端文件版本/侧别，不会刷新副本中的模组。需要可交互的 Windows 桌面；不要并行打开同一客户端。手工加入真实客户端前应停掉其它 E2E 流程。

```powershell
$env:E2E_REAL_CLIENT = '1'
node --test specs/05-real-client.test.mjs
node --test specs/07-op-full-workflow.test.mjs
```

逐个运行，等上一用例结束并确认隔离槽与客户端退出后再启动下一条。`05` 可设置 `E2E_REAL_CLIENT_PROBE_ONLY=1` 只做非对局原生界面/截图探针（不生成待复活截图）。截图位于 `out/native-*.png`，人工复核阵营大卡、候场双栏、待复活主副武器预览，以及管理端军械库类型筛选、徽章和操作。开启实弹路径后，必须观察真实鼠标攻击、原厂弹药消耗和服务端结果；**不得**用 `/damage`、原版 TNT、发伪射击包或修改官方枪包代替。

### Spike-4 发布验收矩阵

自动化正对照是：正常敌方中 AK 扣血；正常敌方位于 RPG 爆心侧面、不被弹体直接命中，仍扣血且有位移；房主关闭爆炸破坏时，测试玻璃不损毁但能收到同位置爆炸特效包。其他场景需要在同一套隔离环境中进行下列**人工实机补验**；不要把语法检查或上述单个对照当作矩阵全绿。

| 条件 | 必须观察并记录 |
| --- | --- |
| 同队，友伤关闭 | 真实爆炸发生，爆心内队友 **0 HP 变化、0 击退**；另用普通敌方证明同一爆点有伤害和击退。 |
| 敌方处于开局出生保护 | 在服务器保护时段内发生真实爆炸，目标 **0 HP 变化、0 击退**；保护结束后在相同摆位复测正对照。 |
| 敌方刚被真实击杀并完成复活 | 确认目标已复活、第二发真实爆炸落在复活保护时段，再验证 **0 HP 变化、0 击退**；区分爆炸击退和复活传送。 |
| 禁炸房 / 允许爆炸破坏的房 | 两者均可见/听到同位置的真实爆炸；禁炸房方块零变化；先在未使用模板上用 `/bo template rule <模板ID> allowExplosionDestroy true` 放开上限，再在配套客户端房主控制台打开该房间开关，验证有方块被炸毁。退房等待热复用后，用同图重开确认是同一槽，比较标记方块和邻块已精确还原。 |
| 分离碎玻璃与爆炸权限 | 保持爆炸开关不变，用真实普通子弹击中玻璃；分别验证模板/房主的碎玻璃许可关闭和开启，不能用一次爆炸推断玻璃规则。 |

记录双端版本、房码/槽 ID、队伍与保护状态、瞄点、弹药前后、受击者 HP/位置、爆炸表现截图/包、标记方块前后及复用结果。HP 和位置按爆炸前后的服务器更新取样，不以回血/瞬移之后的最终值替代。测试结束后用 `/bostop` 清理地图并退出。
