#pragma once
// wsports_loading.cpp: disc reads and unpacking beside the game thread, and the line that explains a long frame.
#include <chrono>
#include <cstdint>
#include <string>

// Reads [offset, offset + length) of a disc file into guest memory on the loading thread while the calling guest thread
// sleeps, as DVDReadPrio does on a Wii. False: not possible here or failed, nothing is settled, read it the usual way.
bool WsportsReadParked(const std::string& hostPath, uint64_t offset, uint32_t length, uint32_t guestDest);

namespace WsportsStall {
enum Part : uint32_t { kDrain, kWorkerSync, kBeginFrame, kCopy, kFrameWorker, kEndFrame, kEvents, kGxOther, kDiscSync, kDiscParked,
                       kUnpack, kIdle, kPartCount };
inline uint64_t Now() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch()).count());
}
void Add(Part part, uint64_t ns) noexcept;
void Begin(Part part, uint64_t now) noexcept;  // what the GX HLE thread is inside of, for a frame that ends meanwhile
void End() noexcept;
uint64_t GxPartsNs() noexcept;                 // GX HLE thread: time in the parts above so far
void NoteGxGroup(uint64_t ns, void (*const* calls)(const void*), uint32_t count) noexcept;
void GuestSwitch(uint32_t thread) noexcept;    // the guest core changes threads
void Frame() noexcept;                         // the game handed over a frame
struct Scope {
    const Part part;
    const uint64_t start = Now();
    explicit Scope(Part p) noexcept : part(p) {}
    ~Scope() { Add(part, Now() - start); }
};
struct GxScope {
    const Part part;
    const uint64_t start = Now();
    explicit GxScope(Part p) noexcept : part(p) { Begin(p, start); }
    ~GxScope() { Add(part, Now() - start); End(); }
};
}  // namespace WsportsStall
