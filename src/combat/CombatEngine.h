#pragma once

#include <cstdint>
#include <memory>

class BlockPos;
class BlockSource;

namespace gamemod_tacz {

class CombatEngine {
public:
    static CombatEngine& getInstance();

    CombatEngine(CombatEngine const&)            = delete;
    CombatEngine& operator=(CombatEngine const&) = delete;

    void enable();
    void disable();
    void onServerTickEnd(std::uint64_t tick);

private:
    friend struct ArenaBulletBlockDestroyHook;
    friend struct ArenaExplodeComponentHook;

    // Internal cross-hook handoff, not a room policy API.
    static bool consumeAmmoBlockHit(BlockSource const& region, BlockPos const& pos);
    static void clearExplosionMotionSuppression(std::uint64_t tick);

    CombatEngine();
    ~CombatEngine();

    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace gamemod_tacz
