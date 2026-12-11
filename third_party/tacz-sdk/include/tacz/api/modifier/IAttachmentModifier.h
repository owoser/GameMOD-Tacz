#pragma once

#include <any>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "tacz/api/modifier/AttachmentCacheProperty.h"
#include "tacz/api/modifier/CacheValue.h"
#include "tacz/api/modifier/JsonProperty.h"

class ItemStackBase;

namespace tacz::api::modifier {

/// 改装界面属性条数据。
/// 与 Java 不同：`modifier` 固定为 `double`（Java 为 `Number`）。改装界面按修改器注册顺序绘制这些属性条。
/// 对应 Java：com.tacz.guns.api.modifier.IAttachmentModifier.DiagramsData
struct DiagramsData {
    /// 默认枪械值百分比。
    double      defaultPercent  = 0.0;
    /// 修改值百分比。
    double      modifierPercent = 0.0;
    /// 修改值，用于与默认值做对比判断。
    double      modifier        = 0.0;
    /// 属性名称语言文件 key。
    std::string titleKey;
    /// 大于默认数值时显示的文本。
    std::string positivelyString;
    /// 小于默认数值时显示的文本。
    std::string negativeString;
    /// 等于默认数值时显示的文本。
    std::string defaultString;
    /// 为 true 时大于默认数值显示为绿色，否则显示为红色。
    bool        positivelyBetter = true;
};

/// 配件修改器的非模板基类，供 `AttachmentPropertyManager` 的注册表存储（基岩版特有，Java 用通配泛型）。
/// 不要直接继承它，请继承 `IAttachmentModifier<T, K>`。
class IAttachmentModifierBase {
public:
    virtual ~IAttachmentModifierBase() = default;

    /// 配件属性修改器的 id，同时也是从配件 Json 读取时识别的字段名，以及 `AttachmentCacheProperty::custom` 的键。
    /// 为空的修改器不会被注册。
    [[nodiscard]] virtual std::string              getId() const = 0;
    /// 可选字段，为了兼容旧版本 json 文件设立：配件数据含有其中任一字段名时也会交给该修改器读取。
    /// 与 Java 不同：直接返回字段名列表（相当于 Java 的 `getOptionalFieldList()`），默认为空。
    [[nodiscard]] virtual std::vector<std::string> getOptionalFields() const { return {}; }
    /// 可供修改器实现复用的标题语言键（基岩版扩展）。界面使用每条 `DiagramsData::titleKey`。
    [[nodiscard]] virtual std::string              getDiagramsTitleKey() const { return {}; }

    /// 类型擦除后的 `AttachmentCacheProperty.eval` 步骤，由 `IAttachmentModifier<T, K>` 实现，不要自行重写：
    /// 先 `initCache`，再对每个含有该 id 或可选字段的已装配件数据调用 `readJson`，然后用这些值调用 `eval`
    /// （没有任何值时跳过）。结果以 `getId()` 为键存入 `AttachmentCacheProperty::custom`。
    [[nodiscard]] virtual std::any initCacheErased(ItemStackBase const& /*gun*/) const { return {}; }
    /// 同上，`eval` 部分：`attachmentJsons` 是各配件数据对象序列化后的 Json 文本，`cache` 存放类型为 `K` 的缓存。
    virtual void evalErased(std::vector<std::string> const& /*attachmentJsons*/, std::any& /*cache*/) const {}

    /// 声明在改装界面为此修改器预留的属性条数。实际返回更多行时，界面会扩展面板以容纳它们。
    [[nodiscard]] virtual int getDiagramsDataSize() const { return 0; }
    /// 类型擦除的图表入口，由 `IAttachmentModifier<T, K>` 读取并转发本修改器的缓存。
    [[nodiscard]] virtual std::vector<DiagramsData> getPropertyDiagramsDataErased(
        ItemStackBase const& /*gun*/, AttachmentCacheProperty const& /*cache*/
    ) const {
        return {};
    }
};

/// 配件属性修改器。继承它并通过 `AttachmentPropertyManager::registerModifier` 注册，即可让配件 Json 中的自定义字段
/// 参与配件属性缓存的计算；结果用 `AttachmentCacheProperty::getCustomCache<K>(getId())` 读取。
/// 模板参数 `T` 是 Json 读取后处理的数据类型，`K` 是配件缓存属性值的类型。
/// 每次缓存重建（见 `AttachmentPropertyManager::postChangeEvent`）时，在服务端和客户端都可能被调用。
/// 对应 Java：com.tacz.guns.api.modifier.IAttachmentModifier
template <typename T, typename K>
class IAttachmentModifier : public IAttachmentModifierBase {
public:
    /// Json 读取后的数据类型 `T`。
    using PropertyType = T;
    /// 缓存值类型 `K`。
    using CacheType    = K;

    /// 从 Json 读取数据。`json` 是单个配件的完整数据对象（不只是本修改器的字段），需要自己取出对应字段。
    /// 返回读取后经过处理的 Json 对象；返回 `nullptr` 表示该配件不提供值（会被跳过）。
    /// 返回后会先调用其 `initComponents()`，再取 `getValue()` 交给 `eval`。
    [[nodiscard]] virtual std::shared_ptr<JsonProperty<T>> readJson(std::string_view json) const = 0;
    /// 初始化缓存，用于填入枪械的默认数据。每次求值都会调用，即使没有配件提供数据。
    /// 与 Java 不同：没有 `GunData` 参数，需要时从 `gun` 自行读取。
    [[nodiscard]] virtual CacheValue<K>                    initCache(ItemStackBase const& gun) const = 0;
    /// 计算：将各个配件的数据值 `modifiedValues` 与缓存的枪械默认数值 `cache` 求值，结果直接写回 `cache`。
    /// `modifiedValues` 至少有一个元素（没有配件提供数据时不会调用）。
    virtual void eval(std::vector<T> const& modifiedValues, CacheValue<K>& cache) const = 0;

    /// 从本修改器自己的缓存生成改装界面属性条，默认为空。
    [[nodiscard]] virtual std::vector<DiagramsData> getPropertyDiagramsData(
        ItemStackBase const& /*gun*/,
        CacheValue<K> const& /*cache*/
    ) const {
        return {};
    }

    /// 需要读取整份配件属性缓存时可重写此方法。默认转发给 `getPropertyDiagramsData`。
    [[nodiscard]] virtual std::vector<DiagramsData> getPropertyDiagramsDataFromCache(
        ItemStackBase const& gun, AttachmentCacheProperty const& /*cacheProperty*/, CacheValue<K> const& cache
    ) const {
        return getPropertyDiagramsData(gun, cache);
    }

    /// 缓存缺少本修改器的键或值的类型不匹配时，返回空列表。
    [[nodiscard]] std::vector<DiagramsData> getPropertyDiagramsDataErased(
        ItemStackBase const& gun, AttachmentCacheProperty const& cache
    ) const final {
        if (auto const* value = cache.getCustomCache<K>(getId())) {
            return getPropertyDiagramsDataFromCache(gun, cache, CacheValue<K>{*value});
        }
        return {};
    }

    /// 类型擦除的 `initCache`，见 `IAttachmentModifierBase`。
    [[nodiscard]] std::any initCacheErased(ItemStackBase const& gun) const final {
        return std::any(initCache(gun).getValue());
    }

    /// 类型擦除的读取 + `eval`：`readJson` 返回空的配件被跳过；没有任何值或 `cache` 不是 `K` 时保持 `cache` 不变。
    void evalErased(std::vector<std::string> const& attachmentJsons, std::any& cache) const final {
        std::vector<T> values;
        for (auto const& json : attachmentJsons) {
            if (auto property = readJson(json)) {
                property->initComponents();
                values.push_back(property->getValue());
            }
        }
        auto* current = std::any_cast<K>(&cache);
        if (values.empty() || !current) return;
        CacheValue<K> value(*current);
        eval(values, value);
        cache = std::any(value.getValue());
    }
};

} // namespace tacz::api::modifier
