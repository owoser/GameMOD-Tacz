// SPDX-License-Identifier: GPL-3.0-only
// GameMOD/TaCZ refit boundary. Windows x64 C ABI; no Bedrock object or STL layout crosses it.
#ifndef GAMEMOD_TACZ_REFIT_POLICY_ABI_H
#define GAMEMOD_TACZ_REFIT_POLICY_ABI_H

#include <stdint.h>

#if defined(_MSC_VER)
#    define TACZ_REFIT_CALL __cdecl
#else
#    define TACZ_REFIT_CALL
#endif

#ifdef __cplusplus
#    define TACZ_REFIT_NOEXCEPT noexcept
extern "C" {
#else
#    define TACZ_REFIT_NOEXCEPT
#endif

#define TACZ_REFIT_POLICY_EXPORT "gamemod_tacz_refit_policy_v1"
#define TACZ_REFIT_READY_EXPORT "gamemod_tacz_refit_ready_v1"
#define TACZ_REFIT_POLICY_ABI 1u
#define TACZ_REFIT_PROTOCOL 4u
#define TACZ_REFIT_SESSION_BYTES 32u
#define TACZ_REFIT_SESSION_TAG "gamemod_tacz_refit_session"
#define TACZ_REFIT_SANDBOX_TAG "gamemod_tacz_sandbox"

enum TaczRefitKindV1 {
    TACZ_REFIT_INSTALL = 0,
    TACZ_REFIT_UNLOAD = 1,
    TACZ_REFIT_VARIANT = 2,
    TACZ_REFIT_ADAPTER = 3,
    TACZ_REFIT_LASER_COLOR = 4,
    TACZ_REFIT_VIRTUAL_INSTALL = 5,
};

enum TaczRefitDecisionV1 {
    TACZ_REFIT_DENY = 0,
    TACZ_REFIT_DELEGATE_ORDINARY = 1,
    TACZ_REFIT_ALLOW_MANAGED_PHYSICAL = 2,
};

typedef struct TaczRefitRequestV1 {
    uint32_t    size;
    uint32_t    kind;
    uint64_t    sequence;
    void const* player; // Authenticated, borrowed Player const*; server thread; never retain.
    int32_t     gunSlot;
    int32_t     argument; // Install: source slot; all other kinds: target index.
    char        session[TACZ_REFIT_SESSION_BYTES]; // all zero for ordinary, otherwise lowercase hex; no terminator.
} TaczRefitRequestV1;

// Read-only synchronous decision, no exceptions or call back into provider/loader lifecycle APIs.
// Managed decisions require host validation of the current player/session/issued inventory.
typedef uint32_t(TACZ_REFIT_CALL* TaczRefitDecideV1)(
    void* owner, uint64_t generation, TaczRefitRequestV1 const* request
) TACZ_REFIT_NOEXCEPT;

typedef struct TaczRefitPolicyV1 {
    uint32_t size;
    uint32_t abi;
    uint32_t refitProtocol;
    uint32_t reserved;
    // Installs one policy, only after a provider ServerLevelTickEvent. No takeover.
    uint32_t(TACZ_REFIT_CALL* install)(
        void* owner, uint64_t generation, TaczRefitDecideV1 decide
    ) TACZ_REFIT_NOEXCEPT;
    // Exact owner+generation only; successful return drains in-flight callback/transaction.
    uint32_t(TACZ_REFIT_CALL* clear)(void* owner, uint64_t generation) TACZ_REFIT_NOEXCEPT;
} TaczRefitPolicyV1;

typedef TaczRefitPolicyV1 const*(TACZ_REFIT_CALL* TaczRefitGetPolicyV1)(void) TACZ_REFIT_NOEXCEPT;

// Optional combined-provider readiness export. Read-only; observed server thread,
// inside the host's synchronous issuance/cleanup path, never inside callbacks.
// Player is borrowed. 1 requires the exact live refit lease, a live combat owner,
// an authenticated current peer with this refit capability, and no real native
// inventory container or pending cursor/transaction. The host must also verify
// its own combat lease and containment; this is not proof of the client binary.
// Ordinary standalone providers do not export this function.
typedef uint32_t(TACZ_REFIT_CALL* TaczRefitReadyV1)(
    void const* owner, uint64_t generation, void const* player
) TACZ_REFIT_NOEXCEPT;

#ifdef __cplusplus
} // extern "C"
#if UINTPTR_MAX == UINT64_MAX
static_assert(sizeof(TaczRefitRequestV1) == 64);
static_assert(sizeof(TaczRefitPolicyV1) == 32);
#endif
#endif
#endif
