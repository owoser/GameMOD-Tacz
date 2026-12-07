# TaCZ 官方接入与旧兼容层说明

当前 GameMOD 只部署官方 [TaCZ-Bedrock](https://github.com/MRUIAW/TACZ-Bedrock)；客户端和服务端使用同一官方版本各自对应的构建，**不再构建或安装 GameMOD 自维护的 TaCZ DLL**。如果之前替换过 DLL，关服并彻底退出客户端后恢复两端官方文件，保留原清单、资源包、配置和枪包。菜单式配装不依赖私有 ABI。

以前 1.0.0 的配对二进制、对应源码和验收是历史记录，见该版本的[正式发行页](https://github.com/owoser/GameMOD-Tacz/releases/tag/v1.0.0)。当前仓库不再发现或调用这些私有导出、不开启 3D 改枪沙盒或权威爆头统计；旧接口声明暂用于内部保护逻辑和恢复既有快照，不是受支持的上游契约。

官方 [TaCZ-Bedrock v1.2.0-beta.2](https://github.com/MRUIAW/TACZ-Bedrock/releases/tag/v1.2.0-beta.2)（`20cacd6`）已正式发布完整 C++ API SDK（`TACZ-Bedrock-sdk-windows-x64.zip`，命名空间 `tacz::api`）。此前提交的 4 项反馈状态如下：[#4 有效配件及容量查询](https://github.com/MRUIAW/TACZ-Bedrock/issues/4) 已由上游完成并关闭（`IGun::allowAttachment` 支持 `#tag` 与转接座并修复大写槽位后缀，新增 `IGun::getMaxAmmoCount`）；[#1 托管改枪授权与隔离](https://github.com/MRUIAW/TACZ-Bedrock/issues/1)、[#2 爆炸各效果授权](https://github.com/MRUIAW/TACZ-Bedrock/issues/2)、[#3 弹体发射归因](https://github.com/MRUIAW/TACZ-Bedrock/issues/3) 为 `not_planned`，按既定方案由 GameMOD 侧通过 `AttachmentLock`、`ExplodeComponent::explode`、`Level::$destroyBlock` 与 `Actor::$lerpMotion`（[LiteLDev/mcapi-requests#393](https://github.com/LiteLDev/mcapi-requests/issues/393)，已合并关闭，随 LL `26.60.14` 发版导出）实现。接入细节与注意事项（如使用 `getBaseAmount()` 替代 `@Obsolete` 的 `getAmount()`、禁止取消 `AmmoHitBlockEvent` 防碎玻璃）见[技术设计文档第 14.4 节](../../docs/TECHNICAL_DESIGN.md#144-与-tacz-官方正式-sdkbeta2的对齐接入规划)。
