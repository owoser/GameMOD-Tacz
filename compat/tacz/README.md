# TaCZ 官方接入与旧兼容层说明

当前 GameMOD 只部署官方 [TaCZ-Bedrock](https://github.com/MRUIAW/TACZ-Bedrock)；客户端和服务端使用同一官方版本各自对应的构建，**不再构建或安装 GameMOD 自维护的 TaCZ DLL**。如果之前替换过 DLL，关服并彻底退出客户端后恢复两端官方文件，保留原清单、资源包、配置和枪包。菜单式配装不依赖私有 ABI。

以前 1.0.0 的配对二进制、对应源码和验收是历史记录，见该版本的[正式发行页](https://github.com/owoser/GameMOD-Tacz/releases/tag/v1.0.0)。当前仓库不再发现或调用这些私有导出、不开启 3D 改枪沙盒或权威爆头统计；旧接口声明暂用于内部保护逻辑和恢复既有快照，不是受支持的上游契约。

官方 `dev` 的 SDK 暂不接入生产构建。已根据 [d4a79c7](https://github.com/MRUIAW/TACZ-Bedrock/commit/d4a79c7ffacbdb023f861575b3bded2ea3fd2a04) 静态核对，并提交 [#1 托管改枪授权与隔离](https://github.com/MRUIAW/TACZ-Bedrock/issues/1)、[#2 爆炸各效果授权](https://github.com/MRUIAW/TACZ-Bedrock/issues/2)、[#3 弹体发射归因](https://github.com/MRUIAW/TACZ-Bedrock/issues/3)、[#4 有效配件及容量查询](https://github.com/MRUIAW/TACZ-Bedrock/issues/4)。普通开火、直击命中前、爆头标记与直接方块命中已公开，未重复请求。等上游发布正式 SDK，再按发布的头文件和导入库核对并做端到端验收。
