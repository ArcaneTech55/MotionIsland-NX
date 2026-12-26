"""1.5: the game's sound thread and the sound interrupt run on a host thread of their own (os_host_thread.cpp, `wsports_snd_host`,
now on). About a seventh of the game thread's work in Showdown leaves it, and the sound no longer waits for a late frame.
What was missing for it in these games:
- a cache flush of the sound thread went past the graphics queue into tables only the graphics thread may touch: it is handed to
  the game thread now;
- calls of the sound library that relied on never running beside the sound thread take its locks (snd_guard15.h);
- a long load looped old music: the sound stops after 650 ms without the game's own threads, as the interrupt did in 1.4."""
from pathlib import Path

HERE = Path(__file__).resolve().parent
# game's own addresses: lock, unlock, sound thread object, (link, unlink), (track values)
GAMES = {
    "wsr": ("OSLockMutex_HLE_80052be0", "OSUnlockMutex_HLE_80052cc0", 0x807BE0B0, ("8015B310", "8015B380"), ("80150980",)),
    "wsports": ("OSLockMutex_HLE_80115310", "OSUnlockMutex_HLE_801153f0", 0x80428670, ("80053450", "800534C0"),
                ("80048B50", "80048C30")),
}


def symbols(game):
    return GAMES[game][3] + GAMES[game][4]


def _edit(p, pairs):
    s = p.read_bytes().decode('utf8').replace('\r\n', '\n')
    for old, new, n in pairs:
        if new in s:
            continue
        assert s.count(old) == n, (p.name, s.count(old), old[:80])
        s = s.replace(old, new)
    p.write_bytes(s.encode('utf8'))


NOTE = '''// Rare by design: names what stood still, for a log of a gap in the sound (at most 40 lines).
void NoteLong(const char* what, uint64_t ns) noexcept {
    static std::atomic<int> lines{0};
    if (lines.fetch_add(1, std::memory_order_relaxed) >= 40) return;
    const CpuContext* ctx = TryGetCpuContext();
    RT_LOGF(RT_TAG_OS, "[snd_host] %s for %.1f ms (lr 0x%08x)\\n", what, ns / 1e6, ctx ? ctx->lr : 0);
}

'''

QUEUE = '''namespace {
// Cache flushes of the hosted sound thread (os_host_thread.h). The graphics queue has one producer, the game thread, and the
// tables below belong to the thread behind it; so the game thread passes these on, with its own next flush.
std::mutex g_soundFlushMutex;
std::vector<std::pair<uint32_t, uint32_t>> g_soundFlushes;  // address, end
std::atomic<bool> g_soundFlushed{false};

void QueueSoundFlush(uint32_t addr, uint32_t size) {
    std::lock_guard<std::mutex> lock(g_soundFlushMutex);
    const uint32_t end = addr + size;
    for (auto& [from, to] : g_soundFlushes) {
        if (addr <= to && from <= end) {
            from = std::min(from, addr);
            to = std::max(to, end);
            return;
        }
    }
    if (g_soundFlushes.size() >= 256) {  // nobody took them: one range over the last two is still right
        auto& [from, to] = g_soundFlushes.back();
        from = std::min(from, addr);
        to = std::max(to, end);
        return;
    }
    g_soundFlushes.emplace_back(addr, end);
    g_soundFlushed.store(true, std::memory_order_release);
}

void PassOnSoundFlushes() {
    static std::vector<std::pair<uint32_t, uint32_t>> taken;  // game thread only
    {
        std::lock_guard<std::mutex> lock(g_soundFlushMutex);
        taken.swap(g_soundFlushes);
        g_soundFlushed.store(false, std::memory_order_relaxed);
    }
    for (const auto& [from, to] : taken) GxNotifyGuestRamDmaWrite(from, to - from);
    taken.clear();
}
}  // namespace

'''
ENTRY = '''extern "C" void GxNotifyGuestRamDmaWrite(uint32_t addr, uint32_t size) {
    if (size == 0) {
        return;
    }
'''


def _guards(src):
    loading = src / 'wsports_loading.cpp'
    s = loading.read_bytes().decode('utf8').replace('\r\n', '\n')
    if 'snd_guard15.h' in s:
        return
    lock, unlock, thread, links, tracks = GAMES[_game(src)]
    names = links + tracks
    code = ['', '// 1.5: the sound thread beside the game (soundhost15.py)', 'extern "C" {', f'void {lock}(CpuContext*);', f'void {unlock}(CpuContext*);']
    code += [f'void __real_func_{n}(CpuContext*);' for n in names]
    code += ['}', f'#define SOUND_GUARD_LOCK {lock}', f'#define SOUND_GUARD_UNLOCK {unlock}', f'#define SOUND_GUARD_THREAD {thread:#x}u',
             '#include "snd_guard15.h"']
    code += [f'extern "C" void __wrap_func_{n}(CpuContext* ctx) {{ SoundGuard::{"Link" if n in links else "Tracks"}<__real_func_{n}>(ctx); }}' for n in names]
    loading.write_bytes((s.rstrip('\n') + '\n' + '\n'.join(code) + '\n').encode('utf8'))
    (src / 'snd_guard15.h').write_bytes((HERE / 'snd_guard15.h').read_bytes())


def _game(src):
    return 'wsr' if 'OSLockMutex_HLE_80052be0' in (src / 'hle/os/os_scheduler.cpp').read_text(encoding='utf8') else 'wsports'


def apply_tree(tree):
    r = Path(tree) / 'runtime/src'
    _guards(r)
    _edit(r / 'hle/os/os_host_thread.cpp', [
        ('kartpad_opt("wsports_snd_host", 0)', 'kartpad_opt("wsports_snd_host", 1)', 1),
        ('void HeapWatchCheck() noexcept;\n\nvoid IlUnlock() noexcept {', NOTE + 'void HeapWatchCheck() noexcept;\n\nvoid IlUnlock() noexcept {', 1),
        ('        if (held > g_ilHoldMaxNs.load(', '        if (held > 20\'000\'000) NoteLong("the game held the interrupt lock", held);\n        if (held > g_ilHoldMaxNs.load(', 1),
        ('    } else {\n        g_hostedWants.fetch_sub(1, std::memory_order_relaxed);', '    } else {\n        if (waited > 20\'000\'000) NoteLong("the sound thread waited for the interrupt lock", waited);\n        g_hostedWants.fetch_sub(1, std::memory_order_relaxed);', 1),
        ('void IlLockSlow() noexcept {\n', 'void NoteLong(const char* what, uint64_t ns) noexcept;\n\nvoid IlLockSlow() noexcept {\n', 1),
        ('    Audio_HLE_HostTick(&registers);\n', '    const auto start = Clock::now();\n    Audio_HLE_HostTick(&registers);\n    if (const uint64_t took = NsSince(start); took > 30\'000\'000) NoteLong("a sound interrupt took", took);\n', 1),
        ('namespace {\n\nusing Clock = ', 'void NoteLong(const char* what, uint64_t ns) noexcept;\n\nnamespace {\n\nusing Clock = ', 1),
    ])
    p = r / 'hle/gx/gx_objects.cpp'
    s = p.read_bytes().decode('utf8').replace('\r\n', '\n')
    if 'QueueSoundFlush' not in s:
        assert s.count(ENTRY) == 1
        s = s.replace(ENTRY, ENTRY + '''    if (OsHostThread::OnHostedThread()) return QueueSoundFlush(addr, size);
    if (g_soundFlushed.load(std::memory_order_acquire) && !GxHle::OnHleThread()) [[unlikely]] PassOnSoundFlushes();
''')
        at = s.index('// Single entry point for DMA-class host writes into guest RAM')
        s = s[:at] + 'extern "C" void GxNotifyGuestRamDmaWrite(uint32_t addr, uint32_t size);\n' + QUEUE + s[at:]
        i = s.index('#include')
        s = s[:i] + '#include <algorithm>\n#include <atomic>\n#include <mutex>\n#include <utility>\n#include <vector>\n#include "os_host_thread.h"\n' + s[i:]
        p.write_bytes(s.encode('utf8'))
    _edit(r / 'hle/audio/audio.cpp', [
        ('int g_blocksSinceIdle = 0;', 'std::atomic<int> g_blocksSinceIdle{0};', 1),
        ('''    Audio_HLE_Tick(ctx, static_cast<uint32_t>(ConsumeAudioPollDeltaMicros()));
}

void Audio_HLE_Poll(''', '''    const auto delta = static_cast<uint32_t>(ConsumeAudioPollDeltaMicros());
    // The music streams are refilled by threads of the game core. While a load keeps them all waiting, a stream would
    // start over: silence is better than old music (the same limit as in RunSoundInterrupt).
    if (g_blocksSinceIdle.load(std::memory_order_relaxed) >= 650 / 3) return;
    Audio_HLE_Tick(ctx, delta);
}

void Audio_HLE_Poll(''', 1),
    ])


def apply(ws):
    tree = Path(ws) / 'build/wiicompiled-fpscr'
    apply_tree(tree)
    cmake = Path(ws) / 'switch/cmake/GraphicsLink.cmake'
    start = 'set(KARTPAD_GUEST_WRAP_SYMBOLS '
    _edit(cmake, [(start, start + ''.join(f'func_{n} ' for n in symbols(_game(tree / 'runtime/src'))), 1)])


apply_pc = apply_tree
