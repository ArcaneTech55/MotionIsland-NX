// PC test input for Wii Sports: simulated remotes driven by pad.txt in the run folder (same format as Resort's PC input).
// pad.txt: x y buttons(hex) wx wy wz(deg/s, Joy-Con frame) seconds seq ; a new seq starts the swing.
// Button bits above 16: 20000 pointer of remotes 2 and 4 on the other half; 40000 / 80000 remote hangs down (z -1 / +1, golf);
// 100000 / 200000 punch with the remote / the Nunchuk, once a seq. PC_PLAYERS=2..4, PC_NUNCHUK=1.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include "hle_stubs.h"
#include "kpad_motion.h"
#include "memory.h"
#include "ppc_runtime.h"
namespace aurora::gx { extern std::atomic<int> aurora_diag_trace; extern std::atomic<int> aurora_diag_dump_draws; }
struct WinMsg { void* w; unsigned m; unsigned long long wp; long long lp; unsigned t; long x, y; unsigned p; };
extern "C" __declspec(dllimport) int __stdcall PeekMessageW(WinMsg*, void*, unsigned, unsigned, unsigned);
extern "C" __declspec(dllimport) long long __stdcall DispatchMessageW(const WinMsg*);
namespace {
constexpr float kTau = 6.28318531f;
constexpr uint32_t kChannels = 4, kMaxSamples = 16, kStatusSize = 0xF0, kStateBase = 0x8044F808u, kStateStride = 0x688u;
struct Vec { float x = 0, y = 0, z = 0; };
struct Sample { Vec acc, nunchuk; float x = 0, y = 0; };
void WriteFloat(uint32_t a, float v) { uint32_t b; std::memcpy(&b, &v, 4); Memory::Write32(a, b); }
float ReadFloat(uint32_t a) { const uint32_t b = Memory::Read32(a); float v; std::memcpy(&v, &b, 4); return v; }
void WriteVec(uint32_t a, float x, float y, float z) { WriteFloat(a, x); WriteFloat(a + 4, y); WriteFloat(a + 8, z); }
void Zero(uint32_t a) { for (uint32_t o = 0; o < kStatusSize; o += 4) Memory::Write32(a + o, 0); }
struct Pad { float x = 0, y = 0; uint32_t hold = 0; Vec w; float dur = 0.2f; int seq = 0; } g_pad;
const uint32_t g_players = [] { const char* v = std::getenv("PC_PLAYERS"); return std::clamp<uint32_t>(v ? std::atoi(v) : 1, 1, kChannels); }();
const bool g_nun = std::getenv("PC_NUNCHUK") != nullptr;
Vec g_grav{0, 0, -1};
Sample g_s[kMaxSamples]; uint32_t g_count = 1, g_batch = 0, g_pose = 0;
double g_last = 0, g_swing = -100;
kpad::Motion g_motions[kChannels];
double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
bool OnScreen(float x, float y) { return std::fabs(x) <= 1.1f && std::fabs(y) <= 1.1f; }
// pad.txt and trace.txt are read on a thread of their own: opening a file takes 0.1-50 ms on Windows, which must not count as game time.
std::mutex g_padLock; Pad g_padNew; std::atomic<int> g_traceNew{0};
void ReadFiles() {
  for (;; std::this_thread::sleep_for(std::chrono::milliseconds(4))) {
    if (static int turn = 0; ++turn % 50 == 0) if (std::FILE* t = std::fopen("trace.txt", "r")) {  // number of draws to dump
      int k = 0; (void)std::fscanf(t, "%d", &k); std::fclose(t); std::remove("trace.txt"); g_traceNew = k;
    }
    std::FILE* f = std::fopen("pad.txt", "r"); if (!f) continue;
    Pad p; const int n = std::fscanf(f, "%f %f %x %f %f %f %f %d", &p.x, &p.y, &p.hold, &p.w.x, &p.w.y, &p.w.z, &p.dur, &p.seq);
    std::fclose(f); if (n == 8) { std::lock_guard l(g_padLock); g_padNew = p; }
  }
}
void Load() {
  static const bool started = (std::thread(ReadFiles).detach(), true); (void)started;  // PC only
  Pad p; { std::lock_guard l(g_padLock); p = g_padNew; }
  if (p.seq != g_pad.seq) g_swing = Now();
  g_pad = p;
  const uint32_t pose = p.hold & 0xC0000;
  if (pose != g_pose) { g_pose = pose; g_grav = pose == 0x40000 ? Vec{0, -1, 0} : pose == 0x80000 ? Vec{0, 1, 0} : Vec{0, 0, -1}; }
}
void Update() {
  const double now = Now(); if (now - g_last < 0.010) return;
  if (const int k = g_traceNew.exchange(0)) { aurora::gx::aurora_diag_trace.store(k); aurora::gx::aurora_diag_dump_draws.store(k); }
  for (WinMsg m; PeekMessageW(&m, nullptr, 0, 0, 1);) DispatchMessageW(&m);  // the worker pumps on its own thread
  Load(); const uint32_t n = std::clamp<int>(int((now - g_last) / 0.005), 1, 8);
  const float dt = float(std::min(now - g_last, 0.05) / n); g_last = now; ++g_batch; g_count = n;
  static Vec was{};
  for (uint32_t i = n; i-- > 0;) {
    Sample& s = g_s[i]; const float t = float(now - g_swing) - i * dt, d = g_pad.dur;
    float k = 0; if (t > 0 && t < d) k = std::sin(kTau / 2 * t / d); else if (t > d + 0.4f && t < 5 * d + 0.4f) k = -0.25f * std::sin(kTau / 2 * (t - d - 0.4f) / (4 * d));
    const float r = k * kTau / 360; const Vec w{g_pad.w.x * r, g_pad.w.y * r, g_pad.w.z * r}; Vec& g = g_grav;
    const Vec m{(w.x + was.x) / 2, (w.y + was.y) / 2, (w.z + was.z) / 2}, dw{(w.x - was.x) / dt, 0, (w.z - was.z) / dt}; was = w;
    if (const float mean = std::sqrt(m.x * m.x + m.y * m.y + m.z * m.z); mean > 1e-6f) {  // turn of -mean * dt about m
      const Vec u{m.x / mean, m.y / mean, m.z / mean}; const float a = -mean * dt, cs = std::cos(a), sn = std::sin(a), along = (u.x * g.x + u.y * g.y + u.z * g.z) * (1 - cs);
      g = {g.x * cs + (u.y * g.z - u.z * g.y) * sn + u.x * along, g.y * cs + (u.z * g.x - u.x * g.z) * sn + u.y * along, g.z * cs + (u.x * g.y - u.y * g.x) * sn + u.z * along};
    }
    const float l = std::sqrt(g.x * g.x + g.y * g.y + g.z * g.z); g = {g.x / l, g.y / l, g.z / l};
    const float arm = 0.4f / 9.81f, pull = (w.x * w.x + w.z * w.z) * arm;  // centripetal, along the remote; dw across it
    const auto c = [](float v, float lim) { return std::clamp(v, -lim, lim); };
    const float punch = t > 0 && t < 0.25f ? 3.0f * std::sin(kTau * t / 0.25f) : 0.0f, pr = g_pad.hold & 0x100000 ? punch : 0, pn = g_pad.hold & 0x200000 ? punch : 0;
    s.acc = {c(-g.x - dw.z * arm, 3.4f), c(g.z - dw.x * arm, 3.4f), c(g.y + pull + pr, 3.4f)}; s.nunchuk = {0, -1, c(pn, 2.1f)}; s.x = g_pad.x; s.y = g_pad.y;
  }
}
}  // namespace
// perf.cfg in the run folder: the same file as on the SD card.
extern "C" int kartpad_opt(const char* key, int fallback) {
  static struct { char k[48]; int v; } t[96]; static int n = [] {
    int c = 0; char line[256]; std::FILE* f = std::fopen("perf.cfg", "r"); if (!f) return 0;
    while (c < 96 && std::fgets(line, sizeof line, f)) if (line[0] != '#' && std::sscanf(line, "%47s %d", t[c].k, &t[c].v) == 2) ++c;
    std::fclose(f); std::fprintf(stderr, "[pc] perf.cfg: %d settings\n", c); return c;
  }();
  for (int i = 0; i < n; ++i) if (!std::strcmp(t[i].k, key)) return t[i].v;
  return fallback;
}
extern "C" bool WsportsProbe(uint32_t chan, uint32_t* type) { if (chan >= g_players) return false; if (type) *type = g_nun ? 1 : 0; return true; }
extern "C" bool WsportsOnGuestThread() { return true; }
extern "C" int WsportsDrawDoneMode() { return 0; }
extern "C" void WsportsNoteDiscFile(const char*) {}
extern "C" void WsportsDrawMenu() {}
extern "C" void WsportsUpdateCheck() {}
extern "C" int WsportsToastLines(char (*)[64], int) { return 0; }
extern "C" void WsportsSyncMiis() {}
extern "C" int32_t KPADReadEx_HLE(uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t) {
  if (buf == 0 || len == 0) return 0;
  if (chan >= g_players) { Zero(buf); Memory::Write8(buf + 0x5C, 0xFD); Memory::Write8(buf + 0x5D, 0xFF); if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(-2)); return 0; }
  Update();
  static struct { uint32_t buf, batch, prev; } readers[kChannels][8]; auto* rd = &readers[chan][0];
  for (auto& q : readers[chan]) if (q.buf == buf || q.buf == 0) { rd = &q; break; }
  rd->buf = buf;
  if (rd->batch == g_batch) { if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(-1)); return 0; }
  rd->batch = g_batch;
  const uint32_t n = std::min(len, g_count), hold = g_pad.hold & 0xFFFF, trig = hold & ~rd->prev, rel = rd->prev & ~hold; rd->prev = hold;
  const uint32_t state = kStateBase + chan * kStateStride; float radius = ReadFloat(state + 0x108), sens = ReadFloat(state + 0x10C);
  if (!(sens > 0 && sens <= 1 && radius >= 0)) radius = 0, sens = 1;
  static uint32_t stepped[kChannels]{}; static kpad::Motion last[kChannels][kMaxSamples];
  if (stepped[chan] != g_batch) {  // the filter runs once a sample, however many read it
    stepped[chan] = g_batch;
    for (uint32_t i = g_count; i-- > 0;) { const Sample& s = g_s[i]; kpad::Step(g_motions[chan], {s.acc.x, s.acc.y, s.acc.z}, {s.nunchuk.x, s.nunchuk.y, s.nunchuk.z}, radius, sens); last[chan][i] = g_motions[chan]; }
  }
  for (uint32_t i = n; i-- > 0;) {
    const Sample& s = g_s[i]; const kpad::Motion& m = last[chan][i]; const uint32_t a = buf + i * kStatusSize; Zero(a);
    const float x = chan == 0 ? s.x : (g_pad.hold & 0x20000) && chan % 2 ? -s.x : s.x + 0.03f * chan;
    Memory::Write32(a, hold); Memory::Write32(a + 4, trig); Memory::Write32(a + 8, rel);
    WriteVec(a + 0x0C, m.acc.x, m.acc.y, m.acc.z); WriteFloat(a + 0x18, m.accValue); WriteFloat(a + 0x1C, m.accSpeed);
    WriteFloat(a + 0x20, x); WriteFloat(a + 0x24, s.y); WriteFloat(a + 0x34, 1); WriteFloat(a + 0x48, 2);
    WriteFloat(a + 0x54, m.verticalX); WriteFloat(a + 0x58, m.verticalY);
    Memory::Write8(a + 0x5E, OnScreen(x, s.y) ? 2 : 0);
    Memory::Write8(a + 0x5C, g_nun ? 1 : 0); Memory::Write8(a + 0x5F, g_nun ? 5 : 2);
    if (g_nun) { WriteVec(a + 0x68, m.nunchuk.x, m.nunchuk.y, m.nunchuk.z); WriteFloat(a + 0x74, m.nunchukValue); WriteFloat(a + 0x78, m.nunchukSpeed); }
  }
  for (uint32_t o = 0; o < kStatusSize; o += 4) Memory::Write32(state + o, Memory::Read32(buf + o));
  if (errPtr) Memory::Write32(errPtr, 0);
  return static_cast<int32_t>(n);
}
PPC_NATIVE_OVERRIDE(800DB150, KPADReadEx_HLE, int32_t,
                    (uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t keepLast),
                    (chan, buf, len, errPtr, keepLast));
extern "C" uint32_t WPADIsDpdEnabled_HLE(uint32_t chan) { return chan < g_players ? 1u : 0u; }
PPC_NATIVE_OVERRIDE(800E5A80, WPADIsDpdEnabled_HLE, uint32_t, (uint32_t chan), (chan));
