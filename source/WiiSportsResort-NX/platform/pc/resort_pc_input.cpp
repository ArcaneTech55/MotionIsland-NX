// PC test input: a simulated Joy-Con driven by pad.txt in the run folder, through the console's own MotionPlus code.
// pad.txt: x y buttons(hex) wx wy wz(deg/s, Joy-Con frame) seconds seq ; a new seq starts the swing.
#include <atomic>
#include <mutex>
#include <thread>
#include "os_host_thread.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "kpad_motion.h"
#include "motion_pose.h"
#include "abi_bridge.h"
#include "guest_interrupt_context.h"
#include "hle_stubs.h"
#include "memory.h"
#include "ppc_runtime.h"
#include <atomic>
namespace aurora::gx { extern std::atomic<int> aurora_diag_trace; extern std::atomic<int> aurora_diag_dump_draws; }
extern "C" void func_800D02B0(CpuContext*);
struct WinMsg { void* w; unsigned m; unsigned long long wp; long long lp; unsigned t; long x, y; unsigned p; };
extern "C" __declspec(dllimport) int __stdcall PeekMessageW(WinMsg*, void*, unsigned, unsigned, unsigned);
extern "C" __declspec(dllimport) long long __stdcall DispatchMessageW(const WinMsg*);
namespace {
constexpr float kTau = 6.28318531f;
constexpr uint32_t kChannels = 4;
constexpr uint32_t kMaxSamples = 16;

// KPADStatus of this SDK: 0xF0 bytes (KPADReadEx multiplies by 240).
constexpr uint32_t kStatusSize = 0xF0;
constexpr uint32_t kHold = 0x00, kTrig = 0x04, kRelease = 0x08, kAcc = 0x0C, kAccValue = 0x18, kAccSpeed = 0x1C,
                   kPos = 0x20, kVec = 0x28, kSpeed = 0x30, kHorizon = 0x34, kDist = 0x48, kAccVertical = 0x54,
                   kDevType = 0x5C, kWpadErr = 0x5D, kDpdValid = 0x5E, kDataFormat = 0x5F, kFsStick = 0x60,
                   kFsAcc = 0x68, kFsAccValue = 0x74, kFsAccSpeed = 0x78;
constexpr uint8_t kDevCore = 0, kDevFreestyle = 1, kDevNotFound = 0xFD;
constexpr uint8_t kFmtCoreAccDpd = 2, kFmtFreestyleAccDpd = 5;
constexpr int32_t kKpadErrNone = 0, kKpadErrNoController = -2;

// MotionPlus. The pack's KPAD is a newer SDK than the PAL disc ResortCompiled reads, so its layout
// was read again from this DOL (notes/PLAN.md, section 3):
//   KPAD state: lis 0x8077 / addi 0x240, mulli 0x688 (PAL 0x8076A718, 0x668); KPADEnableMpls
//   (800CCF40) stores the mode the game wants at +0x679 (PAL +0x659).
//   Solver work area: pointer at r13-0x3B38 (PAL -15184), 0xDB0 bytes a channel as in PAL; the
//   raw-sample ring it reads is at +0xDA0 / +0xDA4 with its count at +0xDA8.
//   KPADUnifiedWpadStatus: 0x42 bytes (PAL 0x40). MotionPlus fields are where PAL has them, the
//   format byte moved to +0x40 (the game's own checks at 80278760 and 800CC234).
constexpr uint32_t kKpadStateBase = 0x80770240u, kKpadStateStride = 0x688u, kKpadMplsMode = 0x679u;
constexpr int32_t kMplsWorkPtr = -0x3B38;
constexpr uint32_t kMplsWorkSize = 0xDB0u, kMplsRingA = 0xDA0u, kMplsRingB = 0xDA4u, kMplsRingCount = 0xDA8u;
constexpr uint32_t kRawSize = 0x42u;
constexpr uint32_t kRawButton = 0x00, kRawAcc = 0x02, kRawObj = 0x08, kRawDev = 0x28, kRawErr = 0x29,
                   kRawMpStat = 0x36, kRawMpPitch = 0x38, kRawMpYaw = 0x3A, kRawMpRoll = 0x3C, kRawFmt = 0x40;
constexpr uint32_t kMpls = 0xB0, kMplsAngle = 0xBC, kMplsDirX = 0xC8, kMplsWords = 15;
constexpr uint8_t kDevMpls = 5, kDevMplsFreestyle = 6, kFmtMpls = 0x10;
struct Vec { float x = 0, y = 0, z = 0; };
struct Sample { Vec acc, nunchukAcc; float posX = 0, posY = 0; Vec gyro; float dt = 0.005f; uint32_t mpls[kMplsWords]{}; bool mplsValid = false; Vec gravity{0, -1, 0}; };
void WriteFloat(uint32_t a, float v) {
  uint32_t bits;
  std::memcpy(&bits, &v, 4);
  Memory::Write32(a, bits);
}

float ReadFloat(uint32_t a) {
  const uint32_t bits = Memory::Read32(a);
  float v;
  std::memcpy(&v, &bits, 4);
  return v;
}

void WriteVec(uint32_t a, Vec v) {
  WriteFloat(a, v.x);
  WriteFloat(a + 4, v.y);
  WriteFloat(a + 8, v.z);
}

uint8_t RequestedMplsMode(uint32_t chan) {
  return chan < kChannels ? Memory::Read8(kKpadStateBase + chan * kKpadStateStride + kKpadMplsMode) : 0;
}

void Zero(uint32_t a, uint32_t size) {
  uint32_t o = 0;
  for (; o + 4 <= size; o += 4) Memory::Write32(a + o, 0);
  for (; o < size; ++o) Memory::Write8(a + o, 0);
}

// MotionPlus counts: 14 bits centred on 8192, 4352 counts at 270 deg/s (slow) or 1200 (fast). The
// same scale as the calibration below and as Dolphin's emulated MotionPlus.
struct RawAxis { uint16_t value; bool slow; };
RawAxis EncodeRate(float radPerSec) {
  const float degrees = radPerSec * (180.0f / 3.14159265f);
  const bool slow = std::fabs(degrees) < 8192.0f * 270.0f / 4352.0f;
  const float scale = 4352.0f / (slow ? 270.0f : 1200.0f);
  return {static_cast<uint16_t>(std::clamp(std::lround(8192.0f + degrees * scale), 0l, 16383l)), slow};
}

uint16_t RawAcc(float g) { return static_cast<uint16_t>(std::clamp(std::lround(512.0f + g * 100.0f), 0l, 1023l)); }

// One KPADUnifiedWpadStatus. The game reads err, dev and format from it; KPAD's solver reads the
// MotionPlus counts. Accelerometer and pointer follow ResortCompiled.
void WriteRaw(uint32_t a, const Sample& s, uint32_t hold, bool mpls, bool nunchuk) {
  Zero(a, kRawSize);
  Memory::Write16(a + kRawButton, static_cast<uint16_t>(hold & 0xFFFF));
  Memory::Write16(a + kRawAcc + 0, RawAcc(-s.acc.x));
  Memory::Write16(a + kRawAcc + 2, RawAcc(s.acc.z));
  Memory::Write16(a + kRawAcc + 4, RawAcc(-s.acc.y));
  const bool onScreen = std::fabs(s.posX) <= 1.1f && std::fabs(s.posY) <= 1.1f;
  for (uint32_t i = 0; i < 4; ++i) {  // two sensor-bar dots on the 1024x768 camera image, mirrored
    const uint32_t o = a + kRawObj + i * 8;
    if (i < 2 && onScreen) {
      const float cx = 512.0f - s.posX * 384.0f + (i == 0 ? -90.0f : 90.0f), cy = 384.0f - s.posY * 288.0f;
      Memory::Write16(o + 0, static_cast<uint16_t>(std::clamp(cx, 0.0f, 1023.0f)));
      Memory::Write16(o + 2, static_cast<uint16_t>(std::clamp(cy, 0.0f, 767.0f)));
      Memory::Write16(o + 4, 4);
      Memory::Write8(o + 6, static_cast<uint8_t>(i));
    } else {
      Memory::Write16(o + 0, 0x3FF);
      Memory::Write16(o + 2, 0x3FF);
    }
  }
  Memory::Write8(a + kRawDev, mpls ? (nunchuk ? kDevMplsFreestyle : kDevMpls) : (nunchuk ? kDevFreestyle : kDevCore));
  Memory::Write8(a + kRawErr, 0);
  if (mpls) {
    const RawAxis pitch = EncodeRate(s.gyro.x), roll = EncodeRate(s.gyro.y), yaw = EncodeRate(s.gyro.z);
    // Slow-mode flags as the solver tests them: roll 2, pitch 4, yaw 8 (800CF350 and the next two).
    Memory::Write8(a + kRawMpStat, 0x01 | (roll.slow ? 2 : 0) | (pitch.slow ? 4 : 0) | (yaw.slow ? 8 : 0));
    Memory::Write16(a + kRawMpPitch, pitch.value);
    Memory::Write16(a + kRawMpYaw, yaw.value);
    Memory::Write16(a + kRawMpRoll, roll.value);
  }
  Memory::Write8(a + kRawFmt, mpls ? kFmtMpls : (nunchuk ? kFmtFreestyleAccDpd : kFmtCoreAccDpd));
}

// Runs Resort's own MotionPlus solver on one sample, as KPADReadEx does on the console: it turns the
// rates into the angles and direction vectors the sports read, with the game's calibration and its
// direction-revise settings. The sample is handed in through the solver's raw-sample ring, which
// points at a scratch copy below the guest stack for the length of the call.
// The same as wsports_wiimote.cpp (v1.4, see the note there): zero learning off, fast rates folded, big turns in steps.
constexpr uint32_t kMplsRate = 0x08, kMplsLearnZero = 0xC6, kMplsLearnRadius = 0xD4, kMplsAccWeight = 0xE4, kMplsZero = 0x178;
float Len(Vec v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
Vec g_prevGyro[4], g_prevGravity[4]{{0, -1, 0}, {0, -1, 0}, {0, -1, 0}, {0, -1, 0}};

bool ProcessMotionPlus(uint32_t chan, Sample& s, uint32_t hold, bool nunchuk) {
  if (TryGetCpuContext() == nullptr) return false;  // only from guest code, which has its registers live
  GuestInterruptCallbackContext call;
  CpuContext* ctx = call.get();
  uint32_t base = 0;
  if (!Memory::TryRead32(ctx->gpr[13] + kMplsWorkPtr, base) || base == 0) return false;
  const uint32_t work = base + chan * kMplsWorkSize;
  if (!Memory::Contains(work, kMplsWorkSize) || !Memory::Contains(ctx->gpr[1] - 0x800, 0x800)) return false;
  const uint32_t stack = ctx->gpr[1], scratch = stack - 0x400;  // raw sample +0, KPADStatus +0x50, result +0x140
  const uint32_t status = scratch + 0x50, out = scratch + 0x140;
  uint32_t saved[3];
  for (int i = 0; i < 3; ++i) saved[i] = Memory::Read32(work + kMplsRingA + i * 4);
  const uint8_t learn = Memory::Read8(work + kMplsLearnZero);
  const uint32_t radius = Memory::Read32(work + kMplsLearnRadius);
  Memory::Write8(work + kMplsLearnZero, 0);
  Memory::Write32(work + kMplsLearnRadius, 0);
  const Vec from = g_prevGyro[chan], to = s.gyro;
  g_prevGyro[chan] = to;
  const int steps = std::clamp(static_cast<int>(std::ceil(std::max(Len(to) * s.dt / 0.04f, s.dt / 0.0101f))), 1, 25);
  const uint32_t weight = Memory::Read32(work + kMplsAccWeight);
  WriteFloat(work + kMplsAccWeight, std::min(ReadFloat(work + kMplsAccWeight) * s.dt / (0.005f * steps), 1.0f));
  const Vec down = g_prevGravity[chan];
  g_prevGravity[chan] = s.gravity;
  Sample part = s;
  for (int step = 0; step < steps; ++step) {
    const float k = (step + 0.5f) / steps;
    part.gyro = {from.x + (to.x - from.x) * k, from.y + (to.y - from.y) * k, from.z + (to.z - from.z) * k};
    const float most = std::max({std::fabs(part.gyro.x), std::fabs(part.gyro.y), std::fabs(part.gyro.z)});
    const float fold = most > 26.0f ? 2.0f : 1.0f;  // rad/s: 1490 deg/s
    part.gyro = {part.gyro.x / fold, part.gyro.y / fold, part.gyro.z / fold};
    WriteRaw(scratch, part, hold, true, nunchuk);
    Zero(status, kStatusSize);
    const float done = (step + 1.0f) / steps;
    Vec g{down.x + (s.gravity.x - down.x) * done, down.y + (s.gravity.y - down.y) * done, down.z + (s.gravity.z - down.z) * done};
    const float length = std::max(Len(g), 0.01f);
    WriteVec(status + kAcc, Vec{g.x / length, g.y / length, g.z / length});
    Memory::Write8(status + kDpdValid, 0);  // the gyro pointer is no optical fix: no direction revise from it
    Memory::Write32(work + kMplsRingA, scratch);
    Memory::Write32(work + kMplsRingB, scratch);
    Memory::Write32(work + kMplsRingCount, 0);
    for (uint32_t i = 0; i < 3; ++i) Memory::Write32(work + kMplsZero + i * 4, 0);
    // solver(chan, out, 2, 1, status) with the sample time in f1: one new sample, at ring index 0.
    ctx->gpr[1] = stack - 0x500;
    ctx->gpr[3] = chan;
    ctx->gpr[4] = out;
    ctx->gpr[5] = 2;
    ctx->gpr[6] = 1;
    ctx->gpr[7] = status;
    ctx->fpr[1].d = s.dt * fold / steps;
    func_800D02B0(ctx);
    if (fold != 1.0f) {
      for (uint32_t i = 0; i < 3; ++i) {
        WriteFloat(out + i * 4, ReadFloat(out + i * 4) * fold);
        WriteFloat(work + kMplsRate + i * 4, ReadFloat(work + kMplsRate + i * 4) * fold);
      }
    }
  }
  for (int i = 0; i < 3; ++i) Memory::Write32(work + kMplsRingA + i * 4, saved[i]);
  Memory::Write8(work + kMplsLearnZero, learn);
  Memory::Write32(work + kMplsLearnRadius, radius);
  Memory::Write32(work + kMplsAccWeight, weight);
  for (uint32_t i = 0; i < kMplsWords; ++i) s.mpls[i] = Memory::Read32(out + i * 4);
  s.mplsValid = true;
  return true;
}


// The console's CorrectHeading; PC_SETTLE=1 for a sport played facing the TV, button bit 16 is the stick click.
float g_heading = 0, g_turned = 0; bool g_revising = false; uint32_t g_clicks = 0;
static bool g_handReset[4];
static heading::Swing g_swings[4];
void CorrectHeading(uint32_t chan, Sample& s, uint32_t hold) {
  g_swings[chan].Update({s.gyro.x, s.gyro.y, s.gyro.z}, s.dt);  // rad/s
  static const bool settle = std::getenv("PC_SETTLE") != nullptr; static uint32_t befores[4]{}; uint32_t& before = befores[chan];
  uint32_t base = 0; const CpuContext* ctx = TryGetCpuContext();
  if (ctx == nullptr || !Memory::TryRead32(ctx->gpr[13] + kMplsWorkPtr, base) || base == 0) return;
  base += chan * kMplsWorkSize;
  float d[9]; std::memcpy(d, &s.mpls[6], sizeof(d)); heading::Rules r;
  r.recentre = (hold & 0x10000) && !(before & 0x10000); before = hold; if (g_handReset[chan]) r.recentre = true, g_handReset[chan] = false; g_clicks += r.recentre;
  r.revise = g_revising = Memory::Read8(base + 0xC9) != 0; r.reviseWeight = ReadFloat(base + 0xEC);
  r.pointing = std::fabs(s.posX) <= 1.1f && std::fabs(s.posY) <= 1.1f; r.pointerHeading = -s.posX * 35.0f * (kTau / 360);
  r.settle = settle; r.busy = hold & 0x2C00;
  const float by = heading::Correction(d, std::sqrt(s.gyro.x * s.gyro.x + s.gyro.y * s.gyro.y + s.gyro.z * s.gyro.z), s.dt, r);
  if (by != 0) { heading::Turn(d, by); std::memcpy(&s.mpls[6], d, sizeof(d)); g_turned += by;
    for (uint32_t i = 0; i < 9; ++i) Memory::Write32(base + 0x20 + i * 4, s.mpls[6 + i]); }
  g_heading = heading::Tip(d);
}
// [turn]: how much of a movement of pad.txt comes out of the solver, player 1. The rows of the solver's result are the
// remote's axes in the room, so before * after^T is the turn in the remote's own frame; corrections of the heading drop out.
struct Turned {
  float before[9]{}, total[9]{1, 0, 0, 0, 1, 0, 0, 0, 1}; double path = 0, in = 0; bool have = false; int said = 2;
  static float Angle(const float* m) { return std::acos(std::clamp((m[0] + m[4] + m[8] - 1) / 2, -1.0f, 1.0f)) * 57.29578f; }
  void Begin() { path = in = 0; said = 0; for (int i = 0; i < 9; ++i) total[i] = i % 4 == 0; }
  void Out(const Sample& s) {
    float now[9]; std::memcpy(now, &s.mpls[6], sizeof(now));
    if (have) {
      float step[9]{}, next[9]{};
      for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k) step[i * 3 + j] += before[i * 3 + k] * now[j * 3 + k];
      for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k) next[i * 3 + j] += total[i * 3 + k] * step[k * 3 + j];
      // The sine of small angles: the trace alone is too coarse in floats.
      const float a = step[5] - step[7], b = step[6] - step[2], c = step[1] - step[3];
      path += std::atan2(std::sqrt(a * a + b * b + c * c), step[0] + step[4] + step[8] - 1) * 57.29578;
      std::memcpy(total, next, sizeof(total)); in += std::sqrt(s.gyro.x * s.gyro.x + s.gyro.y * s.gyro.y + s.gyro.z * s.gyro.z) * s.dt * 57.29578;
    }
  }
  void After(const Sample& s) { std::memcpy(before, &s.mpls[6], sizeof(before)); have = true; }
} g_turn;
struct Pad { float x = 0, y = 0; uint32_t hold = 0; Vec w; float dur = 0.2f; int seq = 0; } g_pad;
Vec g_grav{0, 0, -1};
// PC_PLAYERS=2..4: more remotes, which do what the first one does (pointers a little apart).
const uint32_t g_players = [] { const char* v = std::getenv("PC_PLAYERS"); return std::clamp<uint32_t>(v ? std::atoi(v) : 1, 1, kChannels); }();
std::array<std::array<Sample, kMaxSamples>, kChannels> g_ss; uint32_t g_count = 1, g_batch = 0;
double g_last = 0, g_swing = -100; uint8_t g_modes[kChannels]{}; bool g_nun = std::getenv("PC_NUNCHUK") != nullptr;
kpad::Motion g_motions[kChannels]; uint32_t g_solved = 0, g_failed = 0;
double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// Opening a file takes 0.1-200 ms on Windows, and the game reads its remotes with interrupts off: that must count neither as
// game time nor hold up the sound thread.
std::mutex g_padMutex; Pad g_padRead; bool g_padNew = false; std::atomic<int> g_traceAsked{-1};
void ReadFiles() {
  for (;; std::this_thread::sleep_for(std::chrono::milliseconds(4))) {
    if (static int turn = 0; ++turn % 50 == 0) if (std::FILE* t = std::fopen("trace.txt", "r")) { int k = 0; (void)std::fscanf(t, "%d", &k); std::fclose(t); std::remove("trace.txt"); g_traceAsked = k; }
    std::FILE* f = std::fopen("pad.txt", "r"); if (!f) continue;
    Pad p; const int n = std::fscanf(f, "%f %f %x %f %f %f %f %d", &p.x, &p.y, &p.hold, &p.w.x, &p.w.y, &p.w.z, &p.dur, &p.seq);
    std::fclose(f); if (n != 8) continue;
    std::lock_guard<std::mutex> lock(g_padMutex); g_padRead = p; g_padNew = true;
  }
}
void Load() {
  static const bool started = (std::thread(ReadFiles).detach(), true); (void)started;  // PC only
  Pad p; { std::lock_guard<std::mutex> lock(g_padMutex); if (!g_padNew) return; p = g_padRead; }
  if (p.seq != g_pad.seq) g_swing = Now(), g_turn.Begin();
  g_pad = p;
}
void Update() {
  const double now = Now(); if (now - g_last < 0.010) return;
  if (const int k = g_traceAsked.exchange(-1); k >= 0) {  // number of draws to dump
    std::fprintf(stderr, "[trace] %d draws\n", k); aurora::gx::aurora_diag_trace.store(k); aurora::gx::aurora_diag_dump_draws.store(k);
  }
  const uint32_t held = OsHostThread::IlReleaseAll();  // a screenshot is served in here
  for (WinMsg m; PeekMessageW(&m, nullptr, 0, 0, 1);) DispatchMessageW(&m);
  OsHostThread::IlRestoreAll(held);  // the worker pumps on its own thread
  Load(); const uint32_t n = std::clamp<int>(int((now - g_last) / 0.005), 1, 8);
  const float each = float(std::min(now - g_last, 0.05) / n); g_last = now;  // all of the time: whole 5 ms samples lost a tenth of every turn
  ++g_batch; g_count = n;
  for (uint32_t c = 0; c < g_players; ++c) g_modes[c] = RequestedMplsMode(c);
  for (uint32_t i = n; i-- > 0;) {
    Sample& s = g_ss[0][i]; const float dt = each, t = float(now - g_swing) - i * dt, d = g_pad.dur;
    float k = 0; if (t > 0 && t < d) k = std::sin(kTau / 2 * t / d); else if (t > d + 0.4f && t < 5 * d + 0.4f) k = -0.25f * std::sin(kTau / 2 * (t - d - 0.4f) / (4 * d));
    const float r = k * kTau / 360; const Vec w{g_pad.w.x * r, g_pad.w.y * r, g_pad.w.z * r}; Vec& g = g_grav;
    static Vec was{}; const Vec m{(w.x + was.x) / 2, (w.y + was.y) / 2, (w.z + was.z) / 2}; was = w;
    if (const float mean = Len(m); mean > 1e-6f) {  // turn of -mean * dt about m
      const Vec u{m.x / mean, m.y / mean, m.z / mean}; const float a = -mean * dt, cs = std::cos(a), sn = std::sin(a), along = (u.x * g.x + u.y * g.y + u.z * g.z) * (1 - cs);
      g = {g.x * cs + (u.y * g.z - u.z * g.y) * sn + u.x * along, g.y * cs + (u.z * g.x - u.x * g.z) * sn + u.y * along, g.z * cs + (u.x * g.y - u.y * g.x) * sn + u.z * along};
    }
    const float l = std::sqrt(g.x * g.x + g.y * g.y + g.z * g.z); g = {g.x / l, g.y / l, g.z / l};
    const float pull = (w.x * w.x + w.z * w.z) * 0.4f / 9.81f; const auto c = [](float v) { return std::clamp(v, -3.4f, 3.4f); };
    s.acc = {c(-g.x), c(g.z), c(g.y + pull)}; s.gravity = {-g.x, g.z, g.y}; s.nunchukAcc = {0, -1, 0}; s.posX = g_pad.x; s.posY = g_pad.y; s.dt = dt;
    s.gyro = {w.x, w.y, -w.z}; s.mplsValid = false;
    for (uint32_t c = 1; c < g_players; ++c) g_ss[c][i] = s, g_ss[c][i].posX = (g_pad.hold & 0x20000) && c % 2 ? -s.posX : s.posX + 0.03f * c;  // button bit 17: the other side of the screen
    for (uint32_t c = 0; c < g_players; ++c)
      if (!g_modes[c]) g_prevGyro[c] = {}; else { if (ProcessMotionPlus(c, g_ss[c][i], g_pad.hold & 0xFFFF, g_nun)) {
        ++g_solved; if (c == 0) g_turn.Out(g_ss[c][i]);
        CorrectHeading(c, g_ss[c][i], g_pad.hold); if (c == 0) g_turn.After(g_ss[c][i]);
      } else ++g_failed; }
  }
  if (!g_modes[0]) g_turn.have = false;
  const float ask = std::sqrt(g_pad.w.x * g_pad.w.x + g_pad.w.y * g_pad.w.y + g_pad.w.z * g_pad.w.z) * g_pad.dur * 2 / 3.14159265f;
  const double since = now - g_swing;
  if (g_modes[0] && ask > 1 && ((g_turn.said == 0 && since > g_pad.dur + 0.1) || (g_turn.said == 1 && since > 5 * g_pad.dur + 0.5))) {
    const float whole = std::fabs(std::remainder(ask, 360.0f));
    std::fprintf(stderr, "[turn] %s w %.0f %.0f %.0f dur %.2f: asked %.1f deg, samples %.1f, solver path %.1f | end angle asked %.1f got %.1f\n",
                 g_turn.said ? "back" : "out ", g_pad.w.x, g_pad.w.y, g_pad.w.z, g_pad.dur, g_turn.said ? 2 * ask : ask, g_turn.in, g_turn.path,
                 g_turn.said ? 0.0f : whole, Turned::Angle(g_turn.total));
    ++g_turn.said;
  }
  if (g_modes[0] && g_batch % 20 == 1) {
    uint32_t base = 0; if (const CpuContext* ctx = TryGetCpuContext()) Memory::TryRead32(ctx->gpr[13] + kMplsWorkPtr, base);
    std::fprintf(stderr, "[head] t %.2f heading %.1f turned %.1f revise %d weight %.3f pos %.2f clicks %u\n", now - g_swing, g_heading * 57.3f, g_turned * 57.3f, g_revising, base ? ReadFloat(base + 0xEC) : 0.0f, g_pad.x, g_clicks); }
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
extern "C" bool WsportsProbe(uint32_t chan, uint32_t* type) { if (chan >= g_players) return false; if (type) *type = RequestedMplsMode(chan) ? (g_nun ? kDevMplsFreestyle : kDevMpls) : (g_nun ? 1 : 0); return true; }
extern "C" bool WsportsOnGuestThread() { return true; }
extern "C" int WsportsToastLines(char (*)[64], int) { return 0; }
extern "C" void WsportsSyncMiis() {}
extern "C" int32_t KPADReadEx_HLE(uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t) {
  if (buf == 0 || len == 0) return 0;
  if (chan >= g_players) { Zero(buf, kStatusSize); Memory::Write8(buf + kDevType, 0xFD); Memory::Write8(buf + kWpadErr, 0xFF);
    if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(-2)); return 0; }
  Update();
  static struct { uint32_t buf, batch, prev; } readers[32]; auto* rd = &readers[0];
  for (auto& q : readers) { if (q.buf == buf || q.buf == 0) { rd = &q; break; } }
  rd->buf = buf;
  if (rd->batch == g_batch) { if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(-1)); return 0; }
  rd->batch = g_batch;
  const uint32_t n = std::min(len, g_count), hold = g_pad.hold & 0xFFFF, trig = hold & ~rd->prev, rel = rd->prev & ~hold; rd->prev = hold;
  const uint32_t state = kKpadStateBase + chan * kKpadStateStride; const uint8_t g_mode = g_modes[chan]; float radius = ReadFloat(state + 0x108), sens = ReadFloat(state + 0x10C);
  if (!(sens > 0 && sens <= 1 && radius >= 0)) radius = 0, sens = 1;
  for (uint32_t i = n; i-- > 0;) {
    const Sample& s = g_ss[chan][i]; const uint32_t a = buf + i * kStatusSize; Zero(a, kStatusSize);
    kpad::Step(g_motions[chan], {s.acc.x, s.acc.y, s.acc.z}, {0, -1, 0}, radius, sens); const auto& m = g_motions[chan];
    Memory::Write32(a, hold); Memory::Write32(a + kTrig, trig); Memory::Write32(a + kRelease, rel);
    WriteVec(a + kAcc, Vec{m.acc.x, m.acc.y, m.acc.z}); WriteFloat(a + kAccValue, m.accValue); WriteFloat(a + kAccSpeed, m.accSpeed);
    WriteFloat(a + kPos, s.posX); WriteFloat(a + kPos + 4, s.posY); WriteFloat(a + kHorizon, 1); WriteFloat(a + kDist, 2);
    WriteFloat(a + kAccVertical, m.verticalX); WriteFloat(a + kAccVertical + 4, m.verticalY);
    Memory::Write8(a + kDpdValid, std::fabs(s.posX) <= 1.1f && std::fabs(s.posY) <= 1.1f ? 2 : 0);
    if (g_nun) WriteVec(a + kFsAcc, Vec{0, -1, 0}), WriteFloat(a + kFsAccValue, 1);
    Memory::Write8(a + kDevType, g_mode ? (g_nun ? kDevMplsFreestyle : kDevMpls) : (g_nun ? kDevFreestyle : kDevCore));
    Memory::Write8(a + kDataFormat, g_mode ? kFmtMpls : (g_nun ? kFmtFreestyleAccDpd : kFmtCoreAccDpd));
    if (!g_mode) continue;
    if (s.mplsValid) for (uint32_t k = 0; k < kMplsWords; ++k) Memory::Write32(a + kMpls + k * 4, s.mpls[k]);
    else { WriteVec(a + kMplsDirX, Vec{1, 0, 0}); WriteVec(a + kMplsDirX + 12, Vec{0, 1, 0}); WriteVec(a + kMplsDirX + 24, Vec{0, 0, 1}); }
  }
  for (uint32_t o = 0; o < kStatusSize; o += 4) Memory::Write32(state + o, Memory::Read32(buf + o));
  if (errPtr) Memory::Write32(errPtr, 0);
  return static_cast<int32_t>(n);
}
PPC_NATIVE_OVERRIDE(800CBEA0, KPADReadEx_HLE, int32_t,
                    (uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t keepLast),
                    (chan, buf, len, errPtr, keepLast));
extern "C" void KPADGetUnifiedWpadStatus_HLE(uint32_t chan, uint32_t dst, uint32_t count) {
  if (dst == 0) return;
  for (uint32_t i = 0; i < count && i < 16; ++i) {
    const uint32_t a = dst + i * kRawSize;
    if (chan >= g_players) { Zero(a, kRawSize); Memory::Write8(a + kRawDev, 0xFD); Memory::Write8(a + kRawErr, 0xFF); continue; }
    WriteRaw(a, g_ss[chan][std::min(i, g_count - 1)], g_pad.hold & 0xFFFF, g_modes[chan] != 0, g_nun);
  }
}
PPC_NATIVE_OVERRIDE_VOID(800CDC40, KPADGetUnifiedWpadStatus_HLE, (uint32_t chan, uint32_t dst, uint32_t count),
                         (chan, dst, count));
extern "C" uint32_t WPADGetMplsStatus_HLE(uint32_t chan) { return chan >= g_players ? 0u : RequestedMplsMode(chan); }
PPC_NATIVE_OVERRIDE(80024390, WPADGetMplsStatus_HLE, uint32_t, (uint32_t chan), (chan));
extern "C" int32_t WPADControlMpls_HLE(uint32_t chan, uint32_t, uint32_t callback) {
  const int32_t result = chan >= g_players ? -1 : 0;
  if (callback != 0 && TranslatedFunctionRegistry::FindByAddressPtr(callback)) {
    GuestInterruptCallbackContext call; call.get()->gpr[3] = chan; call.get()->gpr[4] = static_cast<uint32_t>(result);
    InvokeIndirectCpu(callback, call.get());
  }
  return result;
}
PPC_NATIVE_OVERRIDE(80025570, WPADControlMpls_HLE, int32_t, (uint32_t chan, uint32_t mode, uint32_t callback),
                    (chan, mode, callback));
extern "C" void WPADGetMplsCalibration_HLE(uint32_t chan, uint32_t fast, uint32_t slow) {
  if (chan >= kChannels) return;
  for (int b = 0; b < 2; ++b) {
    const uint32_t out = b ? slow : fast;
    if (out == 0) continue;
    for (uint32_t axis = 0; axis < 3; ++axis) {
      WriteFloat(out + axis * 8, 8192.0f);
      WriteFloat(out + axis * 8 + 4, axis == 2 ? 4352.0f : -4352.0f);
    }
    Memory::Write32(out + 24, b ? 270u : 1200u);
  }
}
PPC_NATIVE_OVERRIDE_VOID(800258E0, WPADGetMplsCalibration_HLE, (uint32_t chan, uint32_t fast, uint32_t slow),
                         (chan, fast, slow));
extern "C" uint32_t WPADIsDpdEnabled_HLE(uint32_t chan) { return chan < g_players ? 1u : 0u; }
PPC_NATIVE_OVERRIDE(80023040, WPADIsDpdEnabled_HLE, uint32_t, (uint32_t chan), (chan));
// Table tennis and Swordplay take our direction, as on the console. Link with --wrap for func_8037D390, func_8037D344 and func_8037BE7C.
extern "C" void WsportsHandReset(uint32_t chan) { if (chan < 4) g_handReset[chan] = true; }
extern "C" bool WsportsHandSwings(uint32_t chan) { return chan < 4 && g_swings[chan].Now(); }
extern "C" void WsportsHandDown(uint32_t chan) { WsportsHandReset(chan); }
extern "C" void WsportsHandUsed(uint32_t) {}
#include "resort_hands.h"
