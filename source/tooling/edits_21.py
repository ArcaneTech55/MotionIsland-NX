"""After v2.0: what perf.cfg `logging 1` records, both games. Nothing here changes what is drawn or played. Every line goes
to memory and one low-priority thread takes it to the card (log_switch.cpp), so the game never waits for it."""
from pathlib import Path

from edits_18 import _change


def _draws(lib):
    """Draws that are left out, and pictures that differ from both their neighbours: what a player sees as flicker."""
    _change(lib / "gfx/common.hpp", [
        ("extern uint32_t g_mergedDrawCallCount;\n",
         "extern uint32_t g_mergedDrawCallCount;\n"
         "// For the log (edits_21.py): draws left out by reason, pictures unlike both neighbours, fullest buffers.\n"
         "struct Watch {\n"
         "  std::atomic<uint64_t> noStorage{0}, notReady{0}, damaged{0}, cut{0}, flickers{0};\n"
         "  std::atomic<uint64_t> peakStorage{0}, peakVertex{0}, peakUniform{0}, peakIndex{0}, peakTexture{0};\n"
         "};\n"
         "extern Watch g_watch;\n"),
        ("#pragma once\n", "#pragma once\n#include <atomic>\n"),
    ], "g_watch")
    _change(lib / "gfx/common.cpp", [
        ("uint32_t g_mergedDrawCallCount = 0;\n",
         "uint32_t g_mergedDrawCallCount = 0;\n"
         "Watch g_watch;\n"
         "static void watch_frame(bool last) {\n"
         "  const auto peak = [](std::atomic<uint64_t>& most, uint64_t now) {\n"
         "    if (now > most.load(std::memory_order_relaxed)) most.store(now, std::memory_order_relaxed);\n"
         "  };\n"
         "  peak(g_watch.peakStorage, g_stats.lastStorageSize);\n"
         "  peak(g_watch.peakVertex, g_stats.lastVertSize);\n"
         "  peak(g_watch.peakUniform, g_stats.lastUniformSize);\n"
         "  peak(g_watch.peakIndex, g_stats.lastIndexSize);\n"
         "  peak(g_watch.peakTexture, g_stats.lastTextureUploadSize);\n"
         "  static uint32_t sum = 0, picture = 0;\n"
         "  static int64_t before = -1, middle = -1;\n"
         "  sum += g_drawCallCount + g_mergedDrawCallCount;\n"
         "  if (!last) return;\n"
         "  const int64_t now = sum;\n"
         "  sum = 0;\n"
         "  ++picture;\n"
         "  const int64_t apart = std::abs(now - before), away = std::min(std::abs(middle - before), std::abs(middle - now));\n"
         "  if (before >= 0 && away > 2 && away > 4 * apart) {\n"
         "    const uint64_t n = g_watch.flickers.fetch_add(1, std::memory_order_relaxed);\n"
         "    if (n < 4000) std::fprintf(stderr, \"[flicker] picture %u: %lld draws between %lld and %lld\\n\", picture - 1,\n"
         "                               static_cast<long long>(middle), static_cast<long long>(before), static_cast<long long>(now));\n"
         "  }\n"
         "  before = middle;\n"
         "  middle = now;\n"
         "}\n"),
        ('  g_stats.lastStorageSize = writeBuffer(g_storage, g_storageBuffer, StorageBufferSize, "Storage");\n',
         '  g_stats.lastStorageSize = writeBuffer(g_storage, g_storageBuffer, StorageBufferSize, "Storage");\n'
         "  watch_frame(advanceFrame);\n"),
        ("  if (!pipelineReady) {\n    return false;\n",
         "  if (!pipelineReady) {\n    g_watch.notReady.fetch_add(1, std::memory_order_relaxed);\n    return false;\n"),
    ], "watch_frame")
    path = lib / "gfx/common.cpp"
    with open(path, "ab") as f:
        if b"aurora_watch_counters" not in path.read_bytes():
            f.write(b"""
// Sums since the start, then the fullest each buffer was since the last call (bytes).
extern "C" void aurora_watch_counters(uint64_t* out) {
  auto& w = aurora::gfx::g_watch;
  for (auto* sum : {&w.noStorage, &w.notReady, &w.damaged, &w.cut, &w.flickers}) *out++ = sum->load(std::memory_order_relaxed);
  for (auto* peak : {&w.peakStorage, &w.peakVertex, &w.peakUniform, &w.peakIndex, &w.peakTexture})
    *out++ = peak->exchange(0, std::memory_order_relaxed);
}
""")
    _change(lib / "gx/command_processor.cpp", [
        ("        return;  // the frame's storage is full: this draw is left out, not the game\n",
         "        gfx::g_watch.noStorage.fetch_add(1, std::memory_order_relaxed);\n"
         "        return;  // the frame's storage is full: this draw is left out, not the game\n"),
        ("  if (!pipelineState.drawable) UNLIKELY {\n",
         "  if (!pipelineState.drawable) UNLIKELY {\n    gfx::g_watch.damaged.fetch_add(1, std::memory_order_relaxed);\n"),
        ("  static u32 truncatedDrawLogCount = 0;\n",
         "  gfx::g_watch.cut.fetch_add(1, std::memory_order_relaxed);\n  static u32 truncatedDrawLogCount = 0;\n"),
    ], "g_watch")
    _change(lib / "gfx/pipeline_cache.cpp", [("? ++waited : ++missed; n <= 40)", "? ++waited : ++missed; n <= 2000)")], "n <= 2000")


def _reporter(src):
    """One line a second gets the counts above, the texture copies that ended, the memory left and the time."""
    _change(src / "hle/gx/gx_copy.cpp", [
        ("    for (const uint32_t copyAddr : retired) {\n",
         "    kartpad_copies_ended.fetch_add(retired.size(), std::memory_order_relaxed);\n"
         "    for (const uint32_t copyAddr : retired) {\n"),
        ("std::map<uint32_t, uint64_t> g_efbCopySamples;\n",
         "std::map<uint32_t, uint64_t> g_efbCopySamples;\n"
         "}\nstd::atomic<uint64_t> kartpad_copies_ended{0};  // the game wrote over a texture copy: perf_diag.cpp\nnamespace {\n"),
    ], "kartpad_copies_ended")
    _change(src / "perf_diag.cpp", [
        ('#include "memory_access.h"      // race tick counters ([stages] race)\n',
         '#include "memory_access.h"      // race tick counters ([stages] race)\n#include <atomic>\n#include <ctime>\n'
         'extern "C" void aurora_watch_counters(uint64_t* out);  // edits_21.py\n'
         "extern std::atomic<uint64_t> kartpad_copies_ended;\n"
         "#if defined(__SWITCH__)\n#include <unistd.h>\n"
         'extern "C" char* fake_heap_end;\n#endif\n'),
        ('    line += "\\n";\n    return line;\n}\n\nvoid ReporterLoop() {\n',
         "    {\n"
         "        static uint64_t last[5] = {}, lastEnded = 0;\n"
         "        uint64_t w[10] = {};\n"
         "        aurora_watch_counters(w);\n"
         "        const uint64_t ended = kartpad_copies_ended.load(std::memory_order_relaxed);\n"
         "        char clock[16] = {};\n"
         "        const std::time_t now = std::time(nullptr);\n"
         '        std::strftime(clock, sizeof(clock), "%H:%M:%S", std::localtime(&now));\n'
         "        long long left = -1;\n"
         "#if defined(__SWITCH__)\n"
         "        left = (fake_heap_end - static_cast<char*>(sbrk(0))) >> 20;\n"
         "#endif\n"
         "        auto d = [&](int i) { return static_cast<unsigned long long>(w[i] - last[i]); };\n"
         "        auto kb = [&](int i) { return static_cast<unsigned long long>(w[i] >> 10); };\n"
         "        std::snprintf(part, sizeof(part),\n"
         '                      " | left out full=%llu unready=%llu damaged=%llu cut=%llu flicker=%llu"\n'
         '                      " | most KB storage=%llu vertex=%llu uniform=%llu index=%llu texture=%llu"\n'
         '                      " | copies ended=%llu | heap left MB=%lld | at %s",\n'
         "                      d(0), d(1), d(2), d(3), d(4), kb(5), kb(6), kb(7), kb(8), kb(9),\n"
         "                      static_cast<unsigned long long>(ended - lastEnded), left, clock);\n"
         "        line += part;\n"
         "        std::copy(w, w + 5, last);\n"
         "        lastEnded = ended;\n"
         "    }\n"
         '    line += "\\n";\n    return line;\n}\n\nvoid ReporterLoop() {\n'),
        ('extern "C" void WsportsNoteDiscFile(const char* path) { SpeedReport::Instance().File(path); }',
         'extern "C" void WsportsNoteDiscFile(const char* path) {\n'
         '    if (path != nullptr) std::fprintf(stderr, "[file] %s\\n", path);\n'
         "    SpeedReport::Instance().File(path);\n}"),
    ], "aurora_watch_counters")


def apply_tree(tree):
    _draws(Path(tree) / "aurora-main/lib")
    _reporter(Path(tree) / "runtime/src")


def apply(ws):
    apply_tree(Path(ws) / "build/wiicompiled-fpscr")
    # The last eight sessions stay: a crash is often noticed one start later.
    _change(Path(ws) / "switch/src/log_switch.cpp", [
        ("  char prev[256];\n  std::snprintf(prev, sizeof(prev), \"%s.prev\", path);\n  ::unlink(prev);\n  ::rename(path, prev);\n",
         "  char prev[256], older[256];\n"
         "  for (int i = 8; i >= 1 && !g_muted; --i) {\n"
         "    std::snprintf(older, sizeof(older), \"%s.%d\", path, i);\n"
         "    std::snprintf(prev, sizeof(prev), i > 1 ? \"%s.%d\" : \"%s\", path, i - 1);\n"
         "    ::unlink(older);\n"
         "    ::rename(prev, older);\n  }\n"),
    ], "older[256]")
    # The statistics are in the log already; opening and syncing perf.txt beside it every second is not needed.
    _change(Path(ws) / "build/wiicompiled-fpscr/runtime/src/perf_diag.cpp", [
        ("    if (!LoggingOn()) return;\n#if defined(__SWITCH__)\n", "    if (!LoggingOn()) return;\n#if 0  // perf.txt\n"),
        ("#else\n    if (std::FILE* f = std::fopen(\"perf.txt\", \"a\")) {\n",
         "#elif !defined(__SWITCH__)\n    if (std::FILE* f = std::fopen(\"perf.txt\", \"a\")) {\n"),
    ], "#if 0  // perf.txt")
