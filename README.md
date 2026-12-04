# GameMOD-Tacz

基于 **LeviLamina 26.60.\***、**[TaCZ-Bedrock](https://levimc.org/zh-Hans/mods/github.com/MRUIAW/TACZ-Bedrock/)** 与 **[HologramLib](https://ieckseyr.github.io/HologramLib/abi/levilamina/)** 构建的 Minecraft 基岩版枪战竞技小游戏原生 C++ 插件。

## 核心特性（规划中）

- **类 COD 团队死斗（TDM）与可扩展模式架构**：首期实现团队死斗（`td`），底层通过 `IGameMode` 策略接口与通用选点系统，支持后续扩展据点争夺（`dom`）、爆破（`snd`）、个人死斗（`ffa`）。
- **多端自适应 UI（PC 优先 + 移动端预留）**：基于 LeviLamina `BuildPlatform` 自动识别终端类型——PC 端默认使用 HologramLib 虚拟箱子 UI（`IContainerMenu` + `IContainerPreview`），移动/主机端默认使用原生表单（`ll::form`），玩家可随时通过 `/game ui auto|chest|form` 自由切换并持久化。
- **高自由度武器配装与二次改造**：支持管理员游戏内一键上架裸枪、成品枪、配件白名单与预设套装；玩家既可基于管理员套装/成品枪二次改造，也可从裸枪自由改装（菜单装配 + TaCZ 原生 3D 改枪沙盒 + 服务端严格 NBT 白名单防刷审计）。
- **跨维度地图与全局统一大厅**：全部点位显式携带维度坐标，支持跨维度地图部署；进房前 SQLite 持久化原背包快照，退房、结算、断线或崩服重启后自动还原原背包并统一传回全局大厅（`/game setlobby`）。
- **Be.D.D. 0.4.0 + bedboo 自动化测试**：支持真客户端 UI/射击回归与多机器人并发状态机 E2E 验证。

## 运行环境要求

- **BDS**：`1.26.60.2+`（Windows x64）
- **LeviLamina**：`>=26.60.12 <26.61.0`
- **必装前置**：`HologramLib >=26.60.4`（API `>=0x012B00`，ABI stamp `2`）
- **联动模组**：`TaCZ-Bedrock >=1.2.0-beta.1`（及 `URDE >=1.1.0`，服务端与客户端均需安装）

## 文档

- [详细技术设计文档](docs/TECHNICAL_DESIGN.md)（架构、数据结构、配置/数据库 Schema、C++ 工程布局、Be.D.D. 自动化测试与 `MCNAPI` 符号治理规范）

## 仓库状态

当前处于 **架构设计与技术验证阶段**，即将启动 M0 工程脚手架搭建。
