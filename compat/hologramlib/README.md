# HologramLib：使用官方发行版

服务端安装 [HologramLib v26.60.8](https://github.com/Ieckseyr/HologramLib/releases/tag/v26.60.8)，保留其原 DLL、清单和配置。若装过 1.0.0 附带的替换 DLL，关服后恢复官方 DLL，再启动服务端。GameMOD 不再构建、打包或维护替换版本。

官方文档的 [IContainerPreview](https://ieckseyr.github.io/HologramLib/abi/levilamina/misc-interfaces/#icontainerpreview) 已明确支持按坐标只读预览；只读本身不需要修改 HologramLib。我们曾把“预览要透传完整 TaCZ ItemStack NBT”作为额外需求，才引入替换 DLL。官方 v26.60.8 的坐标预览只映射类型、数量、附加值、名称及描述，并通过 C++ RTTI 获取容器；它没有承诺通用 NBT 透传。

当前 GameMOD 复用套装导入的已加载容器读取路径，读取来源箱里的物品，再调用官方 [IContainerMenu](https://ieckseyr.github.io/HologramLib/abi/levilamina/container-menu/) 打开 `interactive=false` 的展示窗口。窗口没有服务器侧容器且不绑定发装动作；无需再为预览新增物品移动钩子。TaCZ 物品以原版图标和名称/配件摘要展示；查看不会改写真实箱子，不等同于发放真实枪械或渲染原始模型。来源箱没加载、被移除或不能读取时，只提示错误。
