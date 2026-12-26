// The game's own ways out: the console's reset and the Wii Menu. Neither exists here.
//
// HOME menu "Reset" ends in OSRestart (80115940), "Wii Menu" in OSReturnToMenu (80115DD0), which here ended in OSPanic.
// Reset first asks the drive whether the disc is still in (DVDCheckDiskAsync, 8015DFA0); the port's drive is emulated
// a level above that. The disc is always in. Same code as Resort's (platform/switch/wsports_exit.cpp there), whose
// instructional video this game does not have.
#include "abi_bridge.h"
#include "isa/ppc_isa_context.h"

#include <cstdio>
#include <cstdlib>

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

void __wrap_func_8015DFA0(CpuContext* ctx) {  // DVDCheckDiskAsync(block, callback)
  const uint32_t block = ctx->gpr[3], callback = ctx->gpr[4];
  if (callback != 0) {
    ctx->gpr[3] = 1;
    ctx->gpr[4] = block;
    InvokeIndirectCpu(callback, ctx);
  }
  ctx->gpr[3] = 1;
}

void __wrap_func_80115940(CpuContext*) {  // OSRestart
  std::fprintf(stderr, "[exit] reset\n");
  if (kartpad_request_restart) kartpad_request_restart();
  Leave();
}

void __wrap_func_80115DD0(CpuContext*) {  // OSReturnToMenu
  std::fprintf(stderr, "[exit] Wii Menu\n");
  Leave();
}
void __wrap_func_80115E10(CpuContext* ctx) { __wrap_func_80115DD0(ctx); }  // OSReturnToDataManager
}
