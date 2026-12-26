// Loading without stopping the game (Wii Sports).
//
// A level load used to hold the only guest core for most of a second: ~230 ms of SD card reads inside DVDReadPrio, then the
// unpacking of its Yaz0 archives, while the main thread, long since ready to go on, could not get the core back (console
// log of 1.1: 16 loads, each with 0.88 s of frozen picture and an empty sound queue). On a Wii the loader sleeps during a
// disc read and the rest of the game goes on. So here: one host thread reads and unpacks, and the guest thread that asked
// sleeps on it with OS_HLE_WaitHostWork, only where a Wii thread may sleep (the live context, interrupts on, scheduler not
// locked). Anywhere else everything runs on the spot, as before.
//
// perf.cfg: dvd_async (1), yaz0_native (1; 0 the translated decoder, 2 both, compared).
#include "hle/gx/gx_internal.h"
#include "wsports_loading.h"

#include "abi_bridge.h"
#include "hle/dvd_contract.h"
#include "isa/ppc_isa_context.h"
#include "memory.h"
#include "os_host_thread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

extern "C" {
int kartpad_opt(const char* key, int fallback) __attribute__((weak));
int kartpad_perf_int(const char* key, int fallback) __attribute__((weak));
int kartpad_thread_apply(int role, int index) __attribute__((weak));
bool OS_HLE_WaitHostWork(CpuContext* ctx, const std::atomic<bool>* done);  // os_sleep.cpp
bool WsportsOnGuestThread();
void __real_func_800BD4A4(CpuContext* ctx);
}
extern "C" bool kartpad_loading_stop(int maxMs);
bool OS_HLE_InterruptsEnabled() noexcept;

namespace {
int Opt(const char* key, int fallback) {
#if !defined(__SWITCH__)  // the PC test build has no perf.cfg
    if (const char* value = std::getenv(key)) return std::atoi(value);
#endif
    return kartpad_opt ? kartpad_opt(key, fallback) : fallback;
}

// ---- the loading thread ----------------------------------------------------------------------------------------------
class Loader {
public:
    static Loader& Instance() {
        static Loader* instance = new Loader();  // never destroyed: its thread lives as long as the process
        return *instance;
    }

    // Runs `job` on the loading thread and returns when it is done. False: it was not started.
    bool Run(std::function<void()> job) {
        CpuContext* ctx = TryGetCpuContext();
        if (ctx == nullptr || ctx != &GetPersistentCpuContext() || !WsportsOnGuestThread() || OsHostThread::OnHostedThread() ||
            !OS_HLE_InterruptsEnabled())
            return false;
        std::atomic<bool>* done;
        {
            std::lock_guard lock(m_mutex);
            if (m_stop || !Start()) return false;
            // Static marks: a guest thread that is cancelled while it sleeps leaves its pointer behind in os_sleep.cpp.
            done = &m_marks[m_next++ % m_marks.size()];
            done->store(false, std::memory_order_relaxed);
            m_jobs.push_back({std::move(job), done});
        }
        m_cv.notify_all();
        const CpuContext saved = *ctx;  // the caller expects no register to change
        if (!OS_HLE_WaitHostWork(ctx, done)) {
            std::unique_lock lock(m_mutex);  // no other guest thread may run now: wait here
            m_cv.wait(lock, [&] { return done->load(std::memory_order_acquire); });
        }
        *ctx = saved;
        return true;
    }

    bool Stopping() const { return m_stop.load(std::memory_order_relaxed); }

    // On the way out of the program: no new job, and at most `maxMs` for the current one.
    bool Stop(int maxMs) {
        std::unique_lock lock(m_mutex);
        m_stop = true;
        return m_cv.wait_for(lock, std::chrono::milliseconds(maxMs), [&] { return !m_busy && m_jobs.empty(); });
    }

private:
    struct Job {
        std::function<void()> work;
        std::atomic<bool>* done;
    };

    bool Start() {
        if (m_thread != nullptr) return true;
        if (m_failed) return false;
        try {
            m_thread = new std::thread([this] { Main(); });  // never joined, never detached (it throws on the Switch)
        } catch (...) {
            m_failed = true;
            std::fprintf(stderr, "[load] no loading thread: reads stay on the game thread\n");
        }
        return !m_failed;
    }

    void Main() {
        // The movie decoder's place: the cores beside the game's, below the graphics and sound threads there.
        if (kartpad_thread_apply) kartpad_thread_apply(9 /* video decode */, 0);
        std::unique_lock lock(m_mutex);
        for (;;) {
            m_cv.wait(lock, [&] { return !m_jobs.empty(); });  // also after Stop: nobody waits for a job that never runs
            Job job = std::move(m_jobs.front());
            m_jobs.pop_front();
            m_busy = true;
            lock.unlock();
            job.work();
            job.work = nullptr;
            job.done->store(true, std::memory_order_release);
            lock.lock();
            m_busy = false;
            m_cv.notify_all();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;
    std::array<std::atomic<bool>, 16> m_marks{};
    uint32_t m_next = 0;
    std::thread* m_thread = nullptr;
    std::atomic<bool> m_stop{false};
    bool m_busy = false;
    bool m_failed = false;
};

// ---- disc reads ------------------------------------------------------------------------------------------------------
// Smaller reads take a few milliseconds and keep the path with the read-ahead for streams.
constexpr uint32_t kParkedReadMin = 32u * 1024u;
constexpr uint32_t kChunk = 1024u * 1024u;  // a music stream's read gets its turn on the card in between

// Loading thread only, with its own handles: the game thread's must not wait for a 10 MB read.
bool ReadFile(const std::string& path, uint64_t offset, uint32_t length, uint8_t* dest) {
    using namespace DvdReadContract;
    static auto& files = *new std::array<CachedHostFile, 4>;  // never destroyed, like their thread
    static auto& chunk = *new std::vector<uint8_t>(kChunk);
    static uint64_t clock = 0;
    CachedHostFile* slot = &files[0];
    for (CachedHostFile& f : files) {
        if (f.file != nullptr && f.path == path) { slot = &f; break; }
        if (f.lastUse < slot->lastUse) slot = &f;
    }
    if (slot->file == nullptr || slot->path != path) {
        CloseCachedHostFile(*slot);
        HostReadFailure failure = HostReadFailure::None;
        if (!OpenHostFileSlot(*slot, path, failure)) return false;
    }
    slot->lastUse = ++clock;
    bool good = offset <= slot->size && length <= slot->size - offset &&
                std::fseek(slot->file, static_cast<long>(offset), SEEK_SET) == 0;
#if !defined(__SWITCH__)  // PC test of the way out: loading_stop_test N stops during read N, which is slowed down
    static const int stopAt = Opt("loading_stop_test", 0);
    static int reads = 0;
    const bool slow = stopAt != 0 && ++reads >= stopAt;
    if (slow && reads == stopAt) {
        new std::thread([] {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            const uint64_t start = WsportsStall::Now();
            const bool ended = kartpad_loading_stop(300);
            std::fprintf(stderr, "[load] stop test: %s after %.1f ms\n", ended ? "ended" : "STILL BUSY",
                         static_cast<double>(WsportsStall::Now() - start) / 1e6);
        });
    }
#endif
    // Through a buffer: the card's driver does not take the guest memory mapping as a destination.
    for (uint32_t at = 0; good && at < length;) {
        const uint32_t n = std::min(kChunk, length - at);
#if !defined(__SWITCH__)
        if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(50));
#endif
        good = !Loader::Instance().Stopping() && std::fread(chunk.data(), 1, n, slot->file) == n;
        if (good) std::memcpy(dest + at, chunk.data(), n);
        at += n;
    }
    if (!good) CloseCachedHostFile(*slot);
    return good;
}

// ---- Yaz0 ------------------------------------------------------------------------------------------------------------
// What the game's decoder (800BD554) does, to the byte: no check of its own, a run that starts before the output or passes its end is copied like
// any other. False when it would leave guest memory: the translated code then has its own way with it.
constexpr uint32_t kLongestRun = 255u + 18u;

template <bool kApart>
bool Decode(const uint8_t* src, uint32_t srcSize, uint8_t* dst, uint32_t size) {
    uint32_t in = 16, out = 0;
    while (out < size) {
        if (srcSize - in < 1u + 8u * 3u) return false;
        const uint32_t flags = src[in++];
        if constexpr (kApart) {
            if (flags == 0xFFu && size - out >= 8) {
                std::memcpy(dst + out, src + in, 8);
                in += 8;
                out += 8;
                continue;
            }
        }
        for (uint32_t mask = 0x80; mask != 0 && out < size; mask >>= 1) {
            if (flags & mask) {
                dst[out++] = src[in++];
                continue;
            }
            const uint32_t pair = static_cast<uint32_t>(src[in]) << 8 | src[in + 1];
            in += 2;
            const uint32_t distance = (pair & 0xFFFu) + 1u;
            uint32_t n = pair >> 12;
            n = n != 0 ? n + 2 : src[in++] + 18u;
            uint8_t* to = dst + out;
            const uint8_t* from = to - distance;
            out += n;
            if (kApart && distance >= 8) {
                for (; n >= 8; n -= 8, to += 8, from += 8) std::memcpy(to, from, 8);
            }
            for (; n != 0; --n) *to++ = *from++;
        }
    }
    return true;
}

// Bytes of guest memory from `address` to the end of its region, at most `most`.
uint32_t Reach(uint32_t address, uint64_t most) {
    const uint32_t end = address >= 0x90000000u ? 0x94000000u : 0x81800000u;
    if (address < 0x80000000u || address >= end) return 0;
    const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(most, end - address));
    return Memory::Contains(address, n) ? n : 0;
}

struct Unpack {
    const uint8_t* src;
    uint8_t* dst;
    uint32_t srcSize, size;
    bool apart;
    bool Run() const { return apart ? Decode<true>(src, srcSize, dst, size) : Decode<false>(src, srcSize, dst, size); }
};

bool Prepare(uint32_t src, uint32_t dst, Unpack& u) {
    if (Reach(src, 16) < 16) return false;
    const uint8_t* head = Memory::GetPointer(src, 16);
    if (head == nullptr) return false;
    u.size = static_cast<uint32_t>(head[4]) << 24 | static_cast<uint32_t>(head[5]) << 16 | static_cast<uint32_t>(head[6]) << 8 | head[7];
    if (std::memcmp(head, "Yaz", 3) != 0 || static_cast<int32_t>(u.size) <= 0) return false;
    // Runs may reach 4 KiB back and one run past the end.
    const uint64_t dstNeed = uint64_t{u.size} + kLongestRun + 4096u;
    if (dst < 0x80001000u || Reach(dst - 4096u, dstNeed) != dstNeed) return false;
    u.srcSize = Reach(src, uint64_t{u.size} + u.size / 8u + 64u);
    if (u.srcSize < 64) return false;
    u.src = Memory::GetPointer(src, u.srcSize);
    uint8_t* const base = Memory::GetPointer(dst - 4096u, static_cast<size_t>(dstNeed));
    if (u.src == nullptr || base == nullptr) return false;
    u.dst = base + 4096;
    u.apart = uint64_t{src} + u.srcSize <= dst - 4096u || uint64_t{dst} + u.size + kLongestRun <= src;
    return true;
}
}  // namespace

bool WsportsReadParked(const std::string& hostPath, uint64_t offset, uint32_t length, uint32_t guestDest) {
    static const bool on = Opt("dvd_async", 1) != 0;
    if (!on || length < kParkedReadMin) return false;
    uint8_t* const dest = Memory::GetPointer(guestDest, length);
    if (dest == nullptr) return false;
    // The job outlives a caller that is cancelled while it sleeps.
    auto good = std::make_shared<bool>(false);
    const WsportsStall::Scope time(WsportsStall::kDiscParked);
    const uint64_t start = WsportsStall::Now();
    if (!Loader::Instance().Run([=] { *good = ReadFile(hostPath, offset, length, dest); })) {
        static int lines = 0;
        if (Opt("logging", 1) != 0 && lines++ < 8)
            std::fprintf(stderr, "[load] %u KiB read on the game thread (interrupts %s)\n", length / 1024u, OS_HLE_InterruptsEnabled() ? "on" : "off");
        return false;
    }
    if (*good) {
        auto& c = DvdReadContract::Counters().v;  // [stages] "dvd": these too, though the game thread went on meanwhile
        c[0].fetch_add(1, std::memory_order_relaxed);
        c[1].fetch_add(length, std::memory_order_relaxed);
        c[2].fetch_add(WsportsStall::Now() - start, std::memory_order_relaxed);
    }
    return *good;
}

extern "C" {
// main_switch.cpp, before the other threads are paused.
bool kartpad_loading_stop(int maxMs) { return Loader::Instance().Stop(maxMs); }

// EGG::Decomp::decode(src, dst) -> unpacked size. It looks at the first three bytes and goes on in the decoder for them; the
// translator put 800BD554, the one for Yaz0, inside this function, so that one has no call of its own to replace.
void __wrap_func_800BD4A4(CpuContext* ctx) {
    static const int mode = Opt("yaz0_native", 1);
    const WsportsStall::Scope time(WsportsStall::kUnpack);
    const uint32_t src = ctx->gpr[3], dst = ctx->gpr[4];
    Unpack u{};
    if (mode == 0 || !Prepare(src, dst, u)) {
        __real_func_800BD4A4(ctx);
        return;
    }
    auto good = std::make_shared<bool>(false);
    if (!Loader::Instance().Run([=] { *good = u.Run(); })) *good = u.Run();
    if (!*good) {
        std::fprintf(stderr, "[load] Yaz0 at 0x%08x runs out of memory: left to the game's own code\n", src);
        __real_func_800BD4A4(ctx);
        return;
    }
    if (mode == 2) {
        static uint32_t files = 0, bad = 0;
        const std::vector<uint8_t> mine(u.dst, u.dst + u.size + kLongestRun);
        std::memset(u.dst, 0xA5, u.size);
        const uint64_t start = WsportsStall::Now();
        __real_func_800BD4A4(ctx);
        const uint64_t theirs = WsportsStall::Now() - start, again = WsportsStall::Now();
        std::vector<uint8_t> scratch(u.size + kLongestRun + 4096u);
        Unpack v = u;
        v.dst = scratch.data() + 4096;
        v.Run();
        const uint64_t ours = WsportsStall::Now() - again;
        ++files;
        const bool same = ctx->gpr[3] == u.size && std::memcmp(mine.data(), u.dst, mine.size()) == 0;
        bad += !same;
        std::fprintf(stderr, "[load] yaz0 check %u: %u bytes %s, native %.1f ms, translated %.1f ms; %u different so far\n", files,
                     u.size, same ? "same" : "DIFFERENT", static_cast<double>(ours) / 1e6, static_cast<double>(theirs) / 1e6, bad);
        return;
    }
    ctx->gpr[3] = u.size;
}
}

// ---- long frames -----------------------------------------------------------------------------------------------------
namespace WsportsStall {
namespace {
constexpr const char* kNames[kPartCount] = {"drain", "decode thread", "begin frame", "copy", "frame thread", "end frame", "events",
                                            "other", "disc", "disc beside", "unpack", "idle"};
constexpr uint64_t kLong = 100'000'000;
std::atomic<uint64_t> g_ns[kPartCount];
std::atomic<uint32_t> g_inside{kPartCount};
std::atomic<uint64_t> g_insideSince{0};
struct Slot { uint32_t thread; uint64_t ns; };
std::array<Slot, 12> g_slots{};  // guest core only, like the rest here
uint32_t g_thread = 0;
uint64_t g_since = 0, g_lastFrame = 0;
std::array<uint64_t, kPartCount> g_seen{};

void Settle(uint64_t now) {
    if (g_since != 0) {
        for (Slot& s : g_slots) {
            if (s.ns != 0 && s.thread != g_thread) continue;
            s.thread = g_thread;
            s.ns += now - g_since;
            break;
        }
    }
    g_since = now;
}
}  // namespace

void Add(Part part, uint64_t ns) noexcept { g_ns[part].fetch_add(ns, std::memory_order_relaxed); }
void Begin(Part part, uint64_t now) noexcept {
    g_insideSince.store(now, std::memory_order_relaxed);
    g_inside.store(part, std::memory_order_release);
}
void End() noexcept { g_inside.store(kPartCount, std::memory_order_relaxed); }
uint64_t GxPartsNs() noexcept {
    uint64_t sum = 0;
    for (uint32_t i = 0; i <= kEvents; ++i) sum += g_ns[i].load(std::memory_order_relaxed);
    return sum;
}

void NoteGxGroup(uint64_t ns, void (*const* calls)(const void*), uint32_t count) noexcept {
    g_ns[kGxOther].fetch_add(ns, std::memory_order_relaxed);
    static int lines = 0;
    if (ns < kLong || lines >= 20 || (kartpad_perf_int && kartpad_perf_int("logging", 1) == 0)) return;
    ++lines;
    char text[300];
    int at = std::snprintf(text, sizeof(text), "[stall] gx_hle: %.0f ms in one of these calls:", static_cast<double>(ns) / 1e6);
    for (uint32_t i = 0; i < count && at < 270; ++i) {
        bool before = calls[i] == nullptr;
        for (uint32_t k = 0; k < i; ++k) before |= calls[k] == calls[i];
        if (!before) at += std::snprintf(text + at, sizeof(text) - at, " %p", reinterpret_cast<void*>(calls[i]));
    }
    std::fprintf(stderr, "%s (End is at %p)\n", text, reinterpret_cast<void*>(&End));
}

void GuestSwitch(uint32_t thread) noexcept {
    Settle(Now());
    g_thread = thread;
}

void Frame() noexcept {
    const uint64_t now = Now(), period = now - g_lastFrame;
    Settle(now);
    std::array<uint64_t, kPartCount> part;
    for (uint32_t i = 0; i < kPartCount; ++i) {
        const uint64_t v = g_ns[i].load(std::memory_order_relaxed);
        part[i] = v - g_seen[i];
        g_seen[i] = v;
    }
    const bool first = g_lastFrame == 0;
    g_lastFrame = now;
    static uint64_t minute = 0;
    static int lines = 0;
    if (!first && period > kLong && !(kartpad_perf_int && kartpad_perf_int("logging", 1) == 0)) {
        if (now - minute > 60'000'000'000ull) { minute = now; lines = 0; }
        if (++lines <= 8) {
            char text[640];
            int at = std::snprintf(text, sizeof(text), "[stall] frame of %.0f ms | game core:", static_cast<double>(period) / 1e6);
            for (const Slot& s : g_slots) {
                uint32_t priority = 0;
                if (s.ns < 5'000'000 || at > 300) continue;
                Memory::TryRead32(s.thread + 0x2D0u, priority);
                at += std::snprintf(text + at, sizeof(text) - at, " %08x(prio %u) %.0f", s.thread, priority, static_cast<double>(s.ns) / 1e6);
            }
            for (uint32_t i = kDiscSync; i < kPartCount; ++i)
                if (part[i] >= 1'000'000) at += std::snprintf(text + at, sizeof(text) - at, ", %s %.0f", kNames[i], static_cast<double>(part[i]) / 1e6);
            at += std::snprintf(text + at, sizeof(text) - at, " | gx_hle:");
            for (uint32_t i = 0; i < kDiscSync; ++i)
                if (part[i] >= 1'000'000) at += std::snprintf(text + at, sizeof(text) - at, " %s %.0f", kNames[i], static_cast<double>(part[i]) / 1e6);
            const uint32_t inside = g_inside.load(std::memory_order_acquire);
            if (inside < kPartCount)
                std::snprintf(text + at, sizeof(text) - at, " now in %s for %.0f", kNames[inside],
                              static_cast<double>(now - std::min(now, g_insideSince.load(std::memory_order_relaxed))) / 1e6);
            std::fprintf(stderr, "%s\n", text);
        }
    }
    for (Slot& s : g_slots) s.ns = 0;
}
}  // namespace WsportsStall

// ---------------------------------------------------------------------------------------------------------------------
// GXDrawCylinder (80101D50, one caller: 801F675C, seen in Golf). It saves the vertex layout, draws and puts the layout
// back. With the layout tracking off (no SetupGP strip) its reads would empty the whole GX queue, so the GX thread
// saves and restores its own state, as GX__DrawSphere does; the vertices still come from the game's code.
// perf.cfg gx_cylinder 0: the game's own way; 2: the game's own way, and the GX thread compares
// before and after; 3: as 1, compared the same way.
// ---------------------------------------------------------------------------------------------------------------------
extern bool g_vtxLayoutBorrowed;
bool GxVtxLayoutNeedsDrain();
extern "C" void __real_func_80101D50(CpuContext* ctx);
extern "C" void GX__ClearVtxDesc_800fcc10();
extern "C" void GX__SetVtxDesc_800fc360(uint32_t a, uint32_t t);
extern "C" void GX__SetVtxAttrFmt_800fcc50(uint32_t vf, uint32_t a, uint32_t c, uint32_t t, uint32_t fr);

namespace {
struct Layout {  // GX thread only
    GXAttrType desc[GX_VA_MAX_ATTR];
    VtxAttrFmt fmt[GX_VA_MAX_ATTR];
} g_cylinderSaved;
uint32_t g_cylinders = 0, g_cylindersOff = 0;

bool CylinderCodeKnown() {
    uint64_t hash = 0xcbf29ce484222325ull;
    for (uint32_t a = 0x80101D50u; a < 0x80102590u; a += 4) hash = (hash ^ Memory::Read32(a)) * 0x100000001b3ull;
    const bool same = hash == 0xebd6f37d44bcfa99ull;
    std::fprintf(stderr, "[gx_hle] cylinder layout %s\n", same ? "kept on the GX thread" : "read back: other code at 0x80101D50");
    return same;
}

void SaveLayout() {
    std::memcpy(g_cylinderSaved.desc, g_hleGxState.vtxDesc, sizeof(g_cylinderSaved.desc));
    std::memcpy(g_cylinderSaved.fmt, g_hleGxState.vtxAttrFmt[GX_VTXFMT3], sizeof(g_cylinderSaved.fmt));
}

void RestoreLayout() {
    GX__ClearVtxDesc_800fcc10();
    for (uint32_t a = 0; a < GX_VA_MAX_ATTR; ++a)
        if (g_cylinderSaved.desc[a] != GX_NONE) GX__SetVtxDesc_800fc360(a, static_cast<uint32_t>(g_cylinderSaved.desc[a]));
    for (uint32_t a = GX_VA_POS; a <= GX_VA_TEX7; ++a) {
        const VtxAttrFmt& f = g_cylinderSaved.fmt[a];
        GX__SetVtxAttrFmt_800fcc50(GX_VTXFMT3, a, static_cast<uint32_t>(f.cnt), static_cast<uint32_t>(f.type), f.frac);
    }
}

void CompareLayout() {
    bool same = true;
    for (uint32_t a = 0; a < GX_VA_MAX_ATTR; ++a) {
        const GXAttrType want = g_cylinderSaved.desc[a], got = g_hleGxState.vtxDesc[a];
        const VtxAttrFmt x = g_cylinderSaved.fmt[a], y = g_hleGxState.vtxAttrFmt[GX_VTXFMT3][a];
        const bool format = a >= GX_VA_POS && a <= GX_VA_TEX7;
        if (want == got && (!format || (x.cnt == y.cnt && x.type == y.type && x.frac == y.frac))) continue;
        if (g_cylindersOff < 8)
            std::fprintf(stderr, "[gx_hle] cylinder %u attribute %u: type %d -> %d, format %d %d %d -> %d %d %d\n", g_cylinders, a, int(want),
                         int(got), int(x.cnt), int(x.type), int(x.frac), int(y.cnt), int(y.type), int(y.frac));
        same = false;
    }
    g_cylindersOff += !same;
    if (++g_cylinders % 3000 == 1) std::fprintf(stderr, "[gx_hle] cylinder check: %u, layout different %u\n", g_cylinders, g_cylindersOff);
}
}  // namespace

extern "C" void __wrap_func_80101D50(CpuContext* ctx) {
    static const int mode = Opt("gx_cylinder", 1);
    if (mode == 0 || !GxVtxLayoutNeedsDrain()) return __real_func_80101D50(ctx);
    static const bool known = CylinderCodeKnown();
    if (!known) return __real_func_80101D50(ctx);
    GxHle::Submit([] { SaveLayout(); });
    if (mode == 2) {
        __real_func_80101D50(ctx);
        GxHle::Submit([] { CompareLayout(); });
        return;
    }
    g_vtxLayoutBorrowed = true;
    __real_func_80101D50(ctx);
    g_vtxLayoutBorrowed = false;
    GxHle::Submit([] { RestoreLayout(); });
    if (mode == 3) GxHle::Submit([] { CompareLayout(); });  // our own restore, checked the same way
}
