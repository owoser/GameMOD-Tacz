#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "tacz/api/Macro.h"

namespace tacz::api::resource {

/// 附属模组可在自己的 `load()` 中注册目录，让枪包在游戏启动时可用，并在后续 `/tacz reload` 时继续参与扫描。
/// 注册与查询可在任意线程调用。启动后的新注册在下一次枪包重载时生效。
/// 与 Java 不同：Java 会把注册的文件夹解压/导出到枪包安装目录再加载，这里直接从注册的路径原地加载，不复制文件。
/// 对应 Java：com.tacz.guns.api.resource.ResourceManager
class ResourceManager {
public:
    /// 一个已注册的额外枪包条目。
    /// 对应 Java：com.tacz.guns.api.resource.ResourceManager.ExtraEntry
    struct ExtraEntry {
        /// 注册方模组名（Java 中为模组主类 `modMainClass`）。
        std::string           modName;
        /// 注册的目录路径。
        std::filesystem::path srcPath;
        /// `srcPath` 的最后一级目录名（UTF-8）。
        std::string           extraDirName;
    };

    /// 可传入含 `gunpack.meta.json` 的枪包根目录，也可传入其直接子项为枪包目录或 ZIP 的父目录。
    /// 先扫描默认目录，再按注册顺序扫描外部目录。每个父目录内沿用文件系统枚举顺序。
    /// 空路径会被忽略。同一路径重复注册只保留第一次。扫描时跳过不存在的目录。
    TACZ_API static void registerExportResource(std::string const& modName, std::filesystem::path const& extraFolderPath);

    /// 旧名字的别名，行为与 `registerExportResource` 完全相同。
    /// 与 Java 不同：Java 中该方法已弃用、只打印警告不做任何事；这里仍会注册。
    TACZ_API static void registerExtraGunPack(std::string const& modName, std::filesystem::path const& extraFolderPath);

    /// 返回全部已注册额外枪包条目的快照（按注册顺序）。对应 Java 的 `EXTRA_ENTRIES`。
    TACZ_NDAPI static std::vector<ExtraEntry> getExtraEntries();

    /// 在调用线程同步合并默认目录和已注册目录，并原子发布新的枪包注册表。
    /// 只执行 `/tacz reload` 中的枪包注册表重载步骤。此方法为基岩版扩展。
    TACZ_API static void reload();
};

} // namespace tacz::api::resource
