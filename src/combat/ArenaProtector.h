#pragma once

#include <functional>
#include <memory>

class BlockPos;
class BlockSource;
class Player;

namespace gamemod_tacz {

struct PlayerProtectionState {
    bool inRoom  = false;
    bool inSetup = false;
    bool isOp    = false;
    bool isInspecting = false;
};

struct RoomDestructionPolicy {
    bool allowExplosionDestroy = false;
    bool allowGlassBreak        = false;
};

using PlayerStateQueryFn   = std::function<PlayerProtectionState(Player const&)>;
using ProtectedAreaQueryFn = std::function<bool(int dim, float x, float y, float z)>;
// Return effective permissions only for a position in an active arena; otherwise return {}.
using RoomDestructionPolicyQueryFn = std::function<RoomDestructionPolicy(int dim, float x, float y, float z)>;
// Called synchronously before the original block can change. Do not mutate the world from this callback.
using DirtyBlockCallback = std::function<void(BlockSource const& region, BlockPos const& pos)>;

class ArenaProtector {
public:
    static ArenaProtector& getInstance();

    ArenaProtector(ArenaProtector const&)            = delete;
    ArenaProtector& operator=(ArenaProtector const&) = delete;

    void setCallbacks(PlayerStateQueryFn playerQuery, ProtectedAreaQueryFn areaQuery);
    void setRoomDestructionPolicy(RoomDestructionPolicyQueryFn query, DirtyBlockCallback onDirtyBlock);
    void enable();
    void disable();

    // Server-side precondition before inventory snapshot/replace. The fake menu is separate.
    [[nodiscard]] static bool hasOpenVanillaScreen(Player const& player);
    [[nodiscard]] PlayerProtectionState playerState(Player const& player) const;
    [[nodiscard]] bool shouldBlockDrop(Player const& player) const;
    [[nodiscard]] bool isProtectedArea(int dim, float x, float y, float z) const;

private:
    friend struct ArenaBulletBlockDestroyHook;
    friend struct ArenaExplodeComponentHook;
    friend struct ArenaExplosionBlocksHook;
    friend struct ArenaProtectedFirePlacementHook;
    friend struct ArenaExplosionFirePlacementHook;

    [[nodiscard]] RoomDestructionPolicy destructionPolicy(int dim, float x, float y, float z) const;
    [[nodiscard]] bool recordDirtyBlock(BlockSource const& region, BlockPos const& pos) const;
    [[nodiscard]] bool allowExplosionFire(BlockSource const& region, BlockPos const& pos) const;

    ArenaProtector();
    ~ArenaProtector();

    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace gamemod_tacz
