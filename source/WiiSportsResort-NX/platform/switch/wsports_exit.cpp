// The game's own ways out: another program from its disc, the console's reset, the Wii Menu. None of them exists here.
//
// "Instructional Video" on the title screen (and its dialog's Watch) asks for reason 9 through 80230BAC: the main loop
// then ends and OSExecs sys/mpls_movie/player.dol, a second program with a video format of its own. The port stopped
// there with abort(), and the shutdown after it showed up as a crash in the motion thread (1.3.2, 2026-12-22 20:50). The
// game has a way for "no video": with the byte at *(r13 - 0x3460) + 0x1A set, the same code goes on to the title.
//
// HOME menu "Reset" ends in OSRestart (80053210), "Wii Menu" in OSReturnToMenu (800535C0), which here ended in OSPanic.
// Reset first asks the drive whether the disc is still in (DVDCheckDiskAsync, 8009F540); the port's drive is emulated
// a level above that and the check jumped to address 0x1800000. The disc is always in.
#include "abi_bridge.h"
#include "isa/ppc_isa_context.h"

#include <cstdio>
#include <cstdlib>

#include "memory.h"

extern "C" void kartpad_nand_finish_saves() __attribute__((weak));

namespace {
[[noreturn]] void Leave() {
#if defined(__SWITCH__)
  std::exit(EXIT_SUCCESS);  // __wrap_exit: saves, threads, then the launcher or this program again
#else
  if (kartpad_nand_finish_saves) kartpad_nand_finish_saves();
  std::fflush(stderr);
  std::_Exit(EXIT_SUCCESS);  // not from a fiber through the C++ destructors
#endif
}
}  // namespace

extern "C" {
void kartpad_request_restart() __attribute__((weak));  // switch/src/main_switch.cpp: this program again after the exit
void __real_func_80230BAC(CpuContext* ctx);

void __wrap_func_80230BAC(CpuContext* ctx) {
  uint32_t system = 0;
  if (ctx->gpr[4] != 9 || !Memory::TryRead32(ctx->gpr[13] - 0x3460u, system) || !Memory::Contains(system + 0x1A, 1)) {
    __real_func_80230BAC(ctx);
    return;
  }
  std::fprintf(stderr, "[exit] the instructional video cannot be played here: back to the title\n");
  Memory::Write8(system + 0x1A, 1);
  ctx->gpr[3] = 0;  // as when another request is already under way
}

void __wrap_func_8009F540(CpuContext* ctx) {  // DVDCheckDiskAsync(block, callback)
  const uint32_t block = ctx->gpr[3], callback = ctx->gpr[4];
  if (callback != 0) {
    ctx->gpr[3] = 1;
    ctx->gpr[4] = block;
    InvokeIndirectCpu(callback, ctx);
  }
  ctx->gpr[3] = 1;
}

void __wrap_func_80053210(CpuContext*) {  // OSRestart
  std::fprintf(stderr, "[exit] reset\n");
  if (kartpad_request_restart) kartpad_request_restart();
  Leave();
}

void __wrap_func_800535C0(CpuContext*) {  // OSReturnToMenu
  std::fprintf(stderr, "[exit] Wii Menu\n");
  Leave();
}
void __wrap_func_80053600(CpuContext* ctx) { __wrap_func_800535C0(ctx); }  // OSReturnToDataManager
void __wrap_func_80053640(CpuContext* ctx) { __wrap_func_800535C0(ctx); }  // the menu's other entries
}
