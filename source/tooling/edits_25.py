"""Closing a game, both games. Every recorded quit on the console ended "on a worker thread: the main thread did not take
over within 1.5 s": the graphics thread, which notices the request, waited for the game's thread, and the game's thread
waited for a picture from the graphics thread. The program then went back to the homebrew loader on the wrong thread, with
the graphics chip still at work, its driver session open and the stacks of the paused threads taken out of the memory the
next program gets. Now the graphics thread only leaves a note and goes on, and the game's thread ends everything in order.
last_exit.txt gets a line at every step: the last one is how far it came.

A thread's stack is memory of the heap that is mapped away while it runs. Only threadClose gives it back, or here svcUnmapMemory for
a paused one. 2.5 passed Thread::stack_sz, which is no multiple of a page (libnx takes its start arguments off): the system
refused, and all of them stayed away from the homebrew loader. The size is now asked from the system."""
from pathlib import Path

from edits_18 import _change

EVENTS = [
    ("[[noreturn]] inline void ExitForAuroraWindowClose() noexcept {\n    WindowPlacementPersistence::Flush(true);\n",
     "#if defined(__SWITCH__)\n"
     "// Only leaves the note (main_switch.cpp): the game's thread needs this one until it ends the program.\n"
     'extern "C" void kartpad_quit_later();\n'
     "inline void ExitForAuroraWindowClose() noexcept { kartpad_quit_later(); }\n"
     "#else\n"
     "[[noreturn]] inline void ExitForAuroraWindowClose() noexcept {\n    WindowPlacementPersistence::Flush(true);\n"),
    ("    std::_Exit(EXIT_SUCCESS);\n#endif\n}\n", "    std::_Exit(EXIT_SUCCESS);\n#endif\n}\n#endif\n"),
]

GX = [
    ("#include <chrono>\n", "#include <chrono>\n#include <thread>\n"),
    ("} // namespace GxHle\n\n// out: [0]=records",
     "} // namespace GxHle\n\n"
     "// Quitting, on the game's thread: Quiesce() that gives up after `maxMs`. True when the graphics thread has nothing left.\n"
     'extern "C" bool kartpad_gx_quiesce(int maxMs) {\n'
     "    using namespace GxHle;\n    using namespace GxHle::ring;\n"
     "    if (!detail::g_active.load(std::memory_order_acquire)) return true;\n"
     "    if (!Deferring()) return false;\n"
     "    CloseStream();\n    Publish();\n"
     "    const uint64_t target = g_pos;\n"
     "    for (int i = 0; g_read.load(std::memory_order_acquire) < target; ++i) {\n"
     "        if (i >= maxMs) return false;\n"
     "        WakeWorker();\n"
     "        std::this_thread::sleep_for(std::chrono::milliseconds(1));\n"
     "    }\n"
     "    if (aurora_gx_worker_wake_batch) aurora_gx_worker_wake_batch(1);\n"
     "    detail::g_active.store(false, std::memory_order_release);\n"
     "    return true;\n}\n\n// out: [0]=records"),
]

AURORA = [
    ("void aurora_shutdown() { aurora::shutdown(); }\n",
     "void aurora_shutdown() { aurora::shutdown(); }\n"
     "#if defined(__SWITCH__) && defined(AURORA_GFX_DEKO3D)\n"
     "// Quitting: whoever draws or presents ends, the GPU finishes what it was given, the window gets its pictures back.\n"
     "// Nothing else is torn down: the memory goes with the process.\n"
     'extern "C" void aurora_gx_worker_sync(void);\n'
     'extern "C" void aurora_switch_dk_shutdown(void);\n'
     'extern "C" void kartpad_gpu_stop() {\n'
     "  aurora_gx_worker_sync();\n  aurora::stop_frame_worker();\n  aurora::stop_presenter();\n  aurora_switch_dk_shutdown();\n}\n"
     "#endif\n"),
]

MAIN = [
    ("// Pauses every other thread for good. hbl unmaps this NRO",
     """// How far the end of the program came, a line for every step.
void Mark(const char* step, bool first = false) {
  static u64 from = 0;
  if (first || from == 0) from = armGetSystemTick(), first = true;
  if (std::FILE* f = std::fopen("sdmc:/switch/@GAME@/last_exit.txt", first ? "w" : "a")) {
    std::fprintf(f, "%5llu ms  %s\\n", static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - from) / 1000000), step);
    std::fclose(f);
  }
}

// The stack of a thread that is paused for good or has ended goes back to the heap. The system knows how much it is.
void TakeStackBack(Thread* t) {
  if (t->stack_mem == nullptr || t->stack_mirror == nullptr || t->stack_mirror == t->stack_mem) return;
  MemoryInfo info{};
  u32 page = 0;
  if (R_FAILED(svcQueryMemory(&info, &page, reinterpret_cast<u64>(t->stack_mirror)))) return;
  if (info.addr == reinterpret_cast<u64>(t->stack_mirror) && (info.type & MemState_Type) == MemType_MappedMemory)
    svcUnmapMemory(t->stack_mirror, t->stack_mem, info.size);
}

// Pauses every other thread for good. hbl unmaps this NRO"""),
    ("  Thread* self = threadGetSelf();\n  for (Thread* t = *head; t != nullptr; t = t->next)\n"
     "    if (t != self) svcSetThreadActivity(t->handle, ThreadActivity_Paused);\n}\n",
     """  Thread* self = threadGetSelf();
  for (Thread* t = *head; t != nullptr; t = t->next)
    if (t != self) svcSetThreadActivity(t->handle, ThreadActivity_Paused);
  // A stack is heap memory lent to its thread. Left lent, the next program the loader starts in this process gets a heap
  // with holes it may not touch. A paused thread never runs again, so it can be taken back.
  for (Thread* t = *head; t != nullptr; t = t->next)
    if (t != self) TakeStackBack(t);
}

// Runs `work` beside this thread and waits at most `maxMs`: a step of the shutdown that hangs must not keep the player
// from leaving. One that did not end is paused for good.
bool RunFor(void (*work)(), int maxMs) {
  struct Job {
    void (*work)();
    std::atomic<bool> done{false};
  };
  static Job jobs[2];
  static Thread threads[2];
  alignas(0x1000) static u8 stacks[2][0x20000];  // not from malloc: a paused thread may hold its lock
  static int used = 0;  // the ending thread only
  if (used >= 2) return false;
  void* const stack = stacks[used];
  Job& job = jobs[used];
  Thread& thread = threads[used++];
  job.work = work;
  const auto entry = [](void* arg) {
    kartpad_sync_clang_tls();
    static_cast<Job*>(arg)->work();
    static_cast<Job*>(arg)->done = true;
  };
  if (R_FAILED(threadCreate(&thread, entry, &job, stack, sizeof(stacks[0]), 0x2C, -2))) return false;
  if (R_FAILED(threadStart(&thread))) {
    threadClose(&thread);
    return false;
  }
  for (int i = 0; i < maxMs && !job.done; ++i) svcSleepThread(1'000'000);
  if (!job.done) {
    svcSetThreadActivity(thread.handle, ThreadActivity_Paused);
    TakeStackBack(&thread);
    return false;
  }
  threadWaitForExit(&thread);
  threadClose(&thread);
  return true;
}

// The graphics driver's session. Open, it outlived the game in the homebrew loader's process, and so did the memory it
// holds, which the loader hands to the next program.
void CloseGpuDriver() {
  for (int i = 0; i < 16 && serviceIsActive(nvGetServiceSession()); ++i) nvExit();
}

// Memory the GPU used is marked uncached, and the loader cannot place a program there.
void MakeHeapPlain() {
  u64 at = 0;
  for (int i = 0; i < 100000; ++i) {
    MemoryInfo info{};
    u32 page = 0;
    if (R_FAILED(svcQueryMemory(&info, &page, at)) || info.addr + info.size <= at) return;
    if ((info.type & MemState_Type) == MemType_Heap && info.attr == MemAttr_IsUncached)
      svcSetMemoryAttribute(reinterpret_cast<void*>(info.addr), info.size, 8, 0);
    at = info.addr + info.size;
  }
}
"""),
    ('extern "C" void kartpad_poll_quit() {\n',
     """extern "C" void kartpad_audio_silence() __attribute__((weak));  // runtime/src/audio_backend.cpp
namespace {
// The game's thread never came by (a long load, or it hangs): the program ends without it, before the system loses patience.
void EndWithoutTheMainThread(void*) {
  kartpad_sync_clang_tls();
  for (int i = 0; i < 5000 && g_endingThread.load() == INVALID_HANDLE; ++i) svcSleepThread(1'000'000);
  if (g_endingThread.load() == INVALID_HANDLE) Mark("the game did not answer for 5 s");
  kartpad_request_return_to_launcher();
  std::_Exit(EXIT_SUCCESS);
}
}  // namespace
extern "C" void kartpad_quit_later() {
  if (g_quitPending.exchange(true)) return;
  Mark("asked to close", true);
  if (kartpad_audio_silence) kartpad_audio_silence();
  static Thread thread;
  if (R_SUCCEEDED(threadCreate(&thread, EndWithoutTheMainThread, nullptr, nullptr, 0x40000, 0x2C, -2))) threadStart(&thread);
}

extern "C" void kartpad_poll_quit() {
"""),
    ('}\n\nextern "C" void kartpad_audio_silence() __attribute__((weak));  // runtime/src/audio_backend.cpp\n'
     'extern "C" void kartpad_request_return_to_launcher() {\n',
     '}\n\nextern "C" bool kartpad_gx_quiesce(int maxMs) __attribute__((weak));  // runtime/src/hle/gx/gx_hle_thread.cpp\n'
     'extern "C" void kartpad_gpu_stop() __attribute__((weak));  // aurora-main/lib/aurora.cpp\n'
     'extern "C" void kartpad_request_return_to_launcher() {\n'),
    ("  if (kartpad_nand_finish_saves) kartpad_nand_finish_saves();  // the save thread is parked below too\n",
     "  Mark(onMain ? \"ending on the game's thread\" : \"ending on ANOTHER thread\");\n"
     "  if (kartpad_nand_finish_saves) kartpad_nand_finish_saves();  // the save thread is parked below too\n  Mark(\"saves written\");\n"),
    ("  if (kartpad_sensors_stop) kartpad_sensors_stop();\n  // Every exit path",
     "  Mark(\"sound thread stopped\");\n  if (kartpad_sensors_stop) kartpad_sensors_stop();\n  Mark(\"Joy-Cons and recorder stopped\");\n  // Every exit path"),
    ("  if (!onMain) {\n    g_quitPending = true;\n", "  if (!onMain && !g_quitPending.exchange(true)) {\n"),
    ("  kartpad_log_shutdown();\n  LoadLauncherNext();\n  ParkOtherThreads();\n",
     """  // The GPU, in the order of the normal end of the program: the graphics thread runs dry, the threads that submit and
  // present end, the GPU finishes, the window is given back. Only the game's thread can do that.
  const bool gpuStopped = onMain && kartpad_gx_quiesce && kartpad_gpu_stop && kartpad_gx_quiesce(1000) && RunFor(kartpad_gpu_stop, 1500);
  Mark(gpuStopped ? "graphics stopped" : "graphics NOT stopped");
  kartpad_log_shutdown();
  LoadLauncherNext();
  Mark("log closed; next: threads, driver, sound, end");
  ParkOtherThreads();
  if (gpuStopped && RunFor(CloseGpuDriver, 1000)) MakeHeapPlain();
"""),
]


SCENE = [
    ('extern "C" void WsportsNoteDiscFile(const char* path) {\n',
     '#if defined(__SWITCH__)\nextern "C" void WsportsSceneFile(const char* path);  // wsports_wiimote.cpp: which sport it is\n#endif\n'
     'extern "C" void WsportsNoteDiscFile(const char* path) {\n#if defined(__SWITCH__)\n    WsportsSceneFile(path);\n#endif\n'),
]


def apply(ws):
    ws = Path(ws)
    game = "wiisportsresort" if ws.name.startswith("ws-wsr") else "wiisports"
    tree = ws / "build/wiicompiled-fpscr"
    _change(tree / "runtime/include/aurora_events.h", EVENTS, "kartpad_quit_later")
    _change(tree / "runtime/src/hle/gx/gx_hle_thread.cpp", GX, "kartpad_gx_quiesce")
    _change(tree / "aurora-main/lib/aurora.cpp", AURORA, "kartpad_gpu_stop")
    if game == "wiisports":
        _change(tree / "runtime/src/perf_diag.cpp", SCENE, "WsportsSceneFile")
    _change(ws / "switch/src/main_switch.cpp", [(a, b.replace("@GAME@", game)) for a, b in MAIN], "kartpad_gpu_stop")
