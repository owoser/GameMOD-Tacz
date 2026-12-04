#pragma once

#include <functional>
#include <memory>

class Player;

namespace gamemod_tacz {

struct PlayerProtectionState {
    bool inRoom           = false;
    bool inSetup          = false;
    bool inGunsmith       = false;
    bool inProtectedLobby = false;
};

using PlayerStateQueryFn   = std::function<PlayerProtectionState(Player const&)>;
using ProtectedAreaQueryFn = std::function<bool(int dim, float x, float y, float z)>;

class ArenaProtector {
public:
    static ArenaProtector& getInstance();

    ArenaProtector(ArenaProtector const&)            = delete;
    ArenaProtector& operator=(ArenaProtector const&) = delete;

    void setCallbacks(PlayerStateQueryFn playerQuery, ProtectedAreaQueryFn areaQuery);
    void enable();
    void disable();

    // Server-side precondition before inventory snapshot/replace. The fake menu is separate.
    [[nodiscard]] static bool hasOpenVanillaScreen(Player const& player);
    [[nodiscard]] PlayerProtectionState playerState(Player const& player) const;
    [[nodiscard]] bool shouldBlockDrop(Player const& player) const;
    [[nodiscard]] bool isProtectedArea(int dim, float x, float y, float z) const;

private:
    ArenaProtector();
    ~ArenaProtector();

    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace gamemod_tacz
