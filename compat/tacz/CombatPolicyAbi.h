// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>

namespace gamemod_tacz::combat_abi {

inline constexpr std::uint32_t Version = 1;
inline constexpr char ExportName[] = "gamemod_tacz_combat_policy_v1";

enum class Action : std::uint32_t { Emit = 1, Entity = 2, Block = 3, BlastTerrain = 4 };
enum class Decision : std::uint32_t { Deny = 0, Allow = 1, RoomShot = 2 };

// Authenticated native objects are borrowed only for this synchronous server-thread call.
struct Request {
    std::uint32_t size;
    Action action;
    void* shooter;       // Player* or nullptr (owner no longer exists)
    void const* bullet;  // Actor*
    void const* target;  // Actor* or nullptr, iff not Entity
    std::uint32_t roomShot;
    std::int32_t dimension;
    float x, y, z, radius;
};

struct DamageContext {
    std::uint32_t size;
    std::uint32_t headshot;
    void const* bullet;
    void const* target;
};

using Authorize = Decision (__cdecl*)(void* owner, Request const*) noexcept;

struct Api {
    std::uint32_t size;
    std::uint32_t version;
    std::uint32_t (__cdecl* install)(void* owner, std::uint64_t generation, Authorize) noexcept;
    std::uint32_t (__cdecl* clear)(void* owner, std::uint64_t generation) noexcept;
    // Only present while TaCZ synchronously invokes Actor::hurt for these actors.
    std::uint32_t (__cdecl* currentDamage)(DamageContext*) noexcept;
};

using Query = Api const* (__cdecl*)() noexcept;

static_assert(sizeof(void*) == 8);
static_assert(sizeof(Request) == 56);
static_assert(sizeof(DamageContext) == 24);
static_assert(sizeof(Api) == 32);

} // namespace gamemod_tacz::combat_abi
