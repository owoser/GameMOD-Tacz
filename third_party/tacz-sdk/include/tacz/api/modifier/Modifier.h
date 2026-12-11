#pragma once

#include <string>

namespace tacz::api::modifier {

/// 配件数据里的一条数值修改项（`addend` / `percent` / `multiplier` / `function`），双端通用。
/// 算术求值顺序与 TaCZ `AttachmentPropertyManager.eval` 一致：
///   value = (defaultValue + sum(addend)) * max(1 + sum(percent), 0) * prod(max(multiplier, 0))
/// 之后依次执行每个非空的 Lua `function` 脚本：全局变量 `x` 为当前值、`r` 为默认值，脚本把结果写入 `y`
/// （脚本编译 / 运行失败或 `y` 不是数字时，该脚本不改变当前值）。
/// 对应 Java：com.tacz.guns.resource.pojo.data.attachment.Modifier
struct Modifier {
    /// 加数，所有修改项的加数先求和再加到默认值上。
    double      addend     = 0.0;
    /// 百分比增量（0.1 表示 +10%），所有修改项求和后整体乘 `max(1 + sum, 0)`。
    double      percent    = 0.0;
    /// 乘数，各修改项连乘；负数按 0 处理。
    double      multiplier = 1.0;
    /// Lua 脚本源码，为空表示没有脚本。
    std::string function;
};

} // namespace tacz::api::modifier
