#pragma once

#include <optional>

#include "ll/api/event/Event.h"

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"

class LocalPlayer;
class ItemStack;

namespace tacz::api::event::client {

/// 每帧第一人称手部渲染之前发布的客户端事件，不可取消（同 Java），用于相机动画等相关调用。
///
/// 在客户端渲染线程、`ItemInHandRenderer::renderFirstPerson` 钩子开头、手部和枪械绘制之前发布
/// （对应 Java `ItemInHandRendererMixin` 注入 `renderHandsWithItems` 的 HEAD）；只在存在本地玩家时发布，
/// 手持物品不是枪时也会发布。
/// 与 Java 不同：Java 提供 `PoseStack`，基岩版没有对应物，这里改为提供本地玩家、手持物品和枪械 id。
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<BeforeRenderHandEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.client.event.BeforeRenderHandEvent
class BeforeRenderHandEvent final : public ll::event::Event {
    LocalPlayer*                    mPlayer;
    ItemStack const*                mGunItemStack;
    std::optional<ResourceLocation> mGunId;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API BeforeRenderHandEvent(
        LocalPlayer*                    player,
        ItemStack const*                gunItemStack,
        std::optional<ResourceLocation> gunId
    );

    /// 本地玩家。TaCZ 发布时总是非空。
    [[nodiscard]] LocalPlayer*                           getPlayer() const noexcept { return mPlayer; }
    /// 本地玩家当前主手物品（不一定是枪）。TaCZ 发布时总是非空；指针只在监听器调用期间有效，不要保存。
    [[nodiscard]] ItemStack const*                       getGunItemStack() const noexcept { return mGunItemStack; }
    /// 主手枪械的 id；主手物品不是枪时为 `nullopt`。
    [[nodiscard]] std::optional<ResourceLocation> const& getGunId() const noexcept { return mGunId; }
};

} // namespace tacz::api::event::client
