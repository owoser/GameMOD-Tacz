#pragma once

#include <cstdint>

#include "ll/api/event/Cancellable.h"
#include "ll/api/event/Event.h"

#include "tacz/api/Macro.h"
#include "tacz/api/ResourceLocation.h"
#include "tacz/api/event/common/KubeJSGunEventPoster.h"

class Actor;
class Block;
class BlockSource;

namespace tacz::api::event::server {

/// 子弹击中方块时发布的事件，目前只在服务端发布（无 `LogicalSide`，不会转发到客户端）。
///
/// 服务端子弹每 tick 移动时，先处理路径上命中的实体，若最终停在方块上则发布本事件（爆炸弹也一样），
/// 早于方块受击效果、弹孔、爆炸和子弹移除。
/// 可取消：与 Java 一样，取消后跳过这次方块命中的全部效果，子弹不会被移除，而是照常前进（相当于穿过该方块）。
/// 与 Java 不同：Java 传递 `Level` / `BlockHitResult` / `BlockState` / `EntityKineticBullet`，这里拆成基岩版的
/// `BlockSource`、方块、坐标、命中点、命中面，并额外提供枪械 id 和弹药 id。
/// 用 LeviLamina 的 `ll::event::EventBus::getInstance().emplaceListener<AmmoHitBlockEvent>(...)` 监听
/// （需在 TaCZ 的 `load()` 之后注册）。
/// 对应 Java：com.tacz.guns.api.event.server.AmmoHitBlockEvent
class AmmoHitBlockEvent final
    : public ll::event::Cancellable<ll::event::Event>
    , public common::KubeJSGunEventPoster<AmmoHitBlockEvent> {
    BlockSource&     mRegion;
    Actor&           mAmmo;
    Block const&     mBlock;
    int              mBlockX;
    int              mBlockY;
    int              mBlockZ;
    float            mHitX;
    float            mHitY;
    float            mHitZ;
    uint8_t          mHitFace;
    ResourceLocation mGunId;
    ResourceLocation mAmmoId;

public:
    /// 由 TaCZ 内部构造并发布，第三方一般不需要自己构造。
    TACZ_API AmmoHitBlockEvent(
        BlockSource&     region,
        Actor&           ammo,
        Block const&     block,
        int              blockX,
        int              blockY,
        int              blockZ,
        float            hitX,
        float            hitY,
        float            hitZ,
        uint8_t          hitFace,
        ResourceLocation gunId,
        ResourceLocation ammoId
    );

    /// 子弹所在维度的 `BlockSource`（对应 Java `getLevel`）。
    [[nodiscard]] BlockSource&            getBlockSource() const noexcept { return mRegion; }
    /// 子弹实体（对应 Java `getAmmo`）。
    [[nodiscard]] Actor&                  getAmmo() const noexcept { return mAmmo; }
    /// 被击中的方块（对应 Java `getState`）。
    [[nodiscard]] Block const&            getBlock() const noexcept { return mBlock; }
    /// 被击中方块的 X 坐标（方块坐标）。
    [[nodiscard]] int                     getBlockX() const noexcept { return mBlockX; }
    /// 被击中方块的 Y 坐标（方块坐标）。
    [[nodiscard]] int                     getBlockY() const noexcept { return mBlockY; }
    /// 被击中方块的 Z 坐标（方块坐标）。
    [[nodiscard]] int                     getBlockZ() const noexcept { return mBlockZ; }
    /// 命中点的世界 X 坐标（格，对应 Java `getHitResult().getLocation()`）。
    [[nodiscard]] float                   getHitX() const noexcept { return mHitX; }
    /// 命中点的世界 Y 坐标（格）。
    [[nodiscard]] float                   getHitY() const noexcept { return mHitY; }
    /// 命中点的世界 Z 坐标（格）。
    [[nodiscard]] float                   getHitZ() const noexcept { return mHitZ; }
    /// 命中的方块面，取基岩版 `FacingID` 的值（0 下、1 上、2 北、3 南、4 西、5 东），对应 Java `getHitResult().getDirection()`。
    [[nodiscard]] uint8_t                 getHitFace() const noexcept { return mHitFace; }
    /// 发射该子弹的枪械 id。
    [[nodiscard]] ResourceLocation const& getGunId() const noexcept { return mGunId; }
    /// 子弹的弹药 id；解析失败时为空弹药 id（`DefaultAssets::emptyAmmoId()`）。
    [[nodiscard]] ResourceLocation const& getAmmoId() const noexcept { return mAmmoId; }

    /// 与 Java `isCanceled` 同名的别名，等价于 `isCancelled()`。
    [[nodiscard]] bool isCanceled() { return isCancelled(); }
    /// 与 Java `setCanceled` 同名的别名，等价于 `setCancelled(canceled)`。
    void               setCanceled(bool canceled) { setCancelled(canceled); }
};

} // namespace tacz::api::event::server
