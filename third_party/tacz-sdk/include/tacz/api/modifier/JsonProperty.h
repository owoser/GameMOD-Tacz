#pragma once

#include <string>
#include <utility>
#include <vector>

namespace tacz::api::modifier {

/// 配件描述文本中的一行（对应 Java `JsonProperty.components` 里的一个 `Component`）。
/// 基岩版没有 `Component`，改为语言键 + 已格式化文本 + 正负面标记。
struct ModifierComponent {
    /// 语言文件键。
    std::string key;
    /// 已格式化好的显示文本。
    std::string formattedText;
    /// 是否为正面效果（决定显示颜色）。
    bool        isPositive = true;
};

/// 配件从 Json 读取的数据，由 `IAttachmentModifier::readJson` 返回。
/// 模板参数 `T` 是 Json 读取后转换成的中间数据类型。
/// 对应 Java：com.tacz.guns.api.modifier.JsonProperty
template <typename T>
class JsonProperty {
public:
    /// 值初始化的属性。
    JsonProperty() = default;
    /// 用给定值构造。与 Java 不同：值不可为 null，"没有值"请让 `readJson` 返回空指针。
    explicit JsonProperty(T value) : mValue(std::move(value)) {}
    virtual ~JsonProperty() = default;

    /// 初始化文本提示，用于配件的描述文本（填充 `mComponents`）。
    /// 缓存求值时会在读取每份配件数据后调用一次。与 Java 不同：默认实现为空操作，不强制重写。
    virtual void initComponents() {}

    /// 读取的值。
    [[nodiscard]] T const& getValue() const noexcept { return mValue; }
    /// 同上，可修改的引用。
    [[nodiscard]] T&       getValue() noexcept { return mValue; }
    /// 替换读取的值。
    void                   setValue(T value) { mValue = std::move(value); }

    /// `initComponents` 生成的描述文本行。目前 TaCZ 自身的配件提示框不读取它。
    [[nodiscard]] std::vector<ModifierComponent> const& getComponents() const noexcept { return mComponents; }

protected:
    T                              mValue{};
    std::vector<ModifierComponent> mComponents;
};

} // namespace tacz::api::modifier
