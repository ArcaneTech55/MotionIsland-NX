#pragma once

// The sound thread on a host thread of its own (soundhost15.py) runs beside the game, not in its place. The game's sound library
// guards almost everything for that with one lock on both sides; these calls did not, because on the Wii they could not meet:
//   link, unlink a sound's callback   under the sound mutex only, while the sound interrupt walks the list under the interrupt
//                                     lock: it could follow a node that was just taken out, or call a sound that is gone
//   volume, pitch ... of music tracks with interrupts off only, while the sound thread frees tracks under the mutex
// Found with work/v15/race (every load and store of the translated code checked for a common lock).
#include "abi_bridge.h"
#include "os_host_thread.h"

namespace SoundGuard {
using Fn = void (*)(CpuContext*);

inline bool Needed() { return OsHostThread::g_ilEnabled.load(std::memory_order_relaxed) && !OsHostThread::OnHostedThread(); }

struct Mutex {  // the sound library's own, taken as the game does; it may be taken again inside
    CpuContext* ctx;
    uint32_t mutex;
    explicit Mutex(CpuContext* c, uint32_t m) : ctx(c), mutex(m) { Call(SOUND_GUARD_LOCK); }
    ~Mutex() { Call(SOUND_GUARD_UNLOCK); }
    void Call(Fn fn) {
        const uint32_t r3 = ctx->gpr[3];
        ctx->gpr[3] = mutex;
        fn(ctx);
        ctx->gpr[3] = r3;
    }
};

// (sound thread object, node)
template <Fn Real> inline void Link(CpuContext* ctx) {
    if (!Needed()) return Real(ctx);
    Mutex mutex(ctx, ctx->gpr[3] + 0x354);  // first: nobody waits for it with the interrupt lock held
    OsHostThread::IlScope interrupt;
    Real(ctx);
}
template <Fn Real> inline void Tracks(CpuContext* ctx) {
    if (!Needed()) return Real(ctx);
    Mutex mutex(ctx, SOUND_GUARD_THREAD + 0x354);
    Real(ctx);
}
}  // namespace SoundGuard
