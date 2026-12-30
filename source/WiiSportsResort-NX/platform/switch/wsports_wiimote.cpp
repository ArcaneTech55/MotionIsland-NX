// Wii Sports: Joy-Cons as Wii Remotes and Nunchuks, delivered at KPADReadEx.
//
// The game reads KPAD once a frame and uses every sample of the batch, newest first. Accelerometer
// samples are passed one by one, in g, so gesture detection stays the game's own. The pointer is
// gyro aiming around a centre of the player's own (source/motion).
//
// Sensor frame and units: libnx reports acceleration in g and rate in turns per second. The axis
// conversion follows nezumiiruka (GPLv2+): a remote lying face up reads -1 g on the sensor's Z.
// Every sign can be overridden in sdmc:/switch/wiisportsresort/controls.cfg without rebuilding.
//
// Players (source/motion/joycon_players.h): a right and a left Joy-Con are one player, Wii Remote and Nunchuk, whether
// the system paired them or they came one by one. Nothing has to be pressed for it. Whoever drops out keeps the
// number. Players with one Joy-Con each: the players menu (hold + for 1.5 s), or SL + SR held for a second; kept in
// sdmc:/switch/wiisportsresort/grip.cfg.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <switch.h>

#include "kpad_motion.h"
#include "motion_fusion.h"
#include "sensor_reader.h"
#include "joycon_players.h"
#include "joycon_memory.h"
#include "motion_input.h"
#include "motion_pointing.h"
#include "motion_engine.h"
#include "motion_recorder.h"
#include "motion_pose.h"
#include "abi_bridge.h"
#include "guest_interrupt_context.h"
#include "hle_stubs.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "wsports_menu.h"

extern "C" int64_t WsportsMsSinceXfbPresent();
extern "C" void WsportsDumpGuestThreads();
extern "C" int64_t WsportsMsSinceDiscLoad();
// Resort's KPAD MotionPlus code, translated: the per-sample solver and the reset the game uses to
// recentre (PAL 800CFCB0 and 800CE180 in ResortCompiled).
extern "C" void func_800D02B0(CpuContext*);

extern "C" void kartpad_fatal(const char* what, void* from) __attribute__((weak));  // main_switch.cpp
extern "C" void kartpad_note_error(const char* text) __attribute__((weak));
extern "C" char __start__;
extern "C" int kartpad_perf_int(const char* key, int fallback) __attribute__((weak));
extern "C" void kartpad_sync_clang_tls(void);  // clang_tls_switch.c: first thing on every thread made with threadCreate

namespace {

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
constexpr float kTau = 6.2831853f;

enum : uint32_t {
  kBtnLeft = 0x0001, kBtnRight = 0x0002, kBtnDown = 0x0004, kBtnUp = 0x0008, kBtnPlus = 0x0010,
  kBtn2 = 0x0100, kBtn1 = 0x0200, kBtnB = 0x0400, kBtnA = 0x0800, kBtnMinus = 0x1000, kBtnZ = 0x2000,
  kBtnC = 0x4000, kBtnHome = 0x8000,
};

struct Settings {
  bool leftIsRemote = false;  // with a pair: which Joy-Con is the remote
  bool leftTurn = false;  // test: the old half turn on a left Joy-Con
  float accSign[3] = {-1, 1, 1};
  float accClamp = 3.4f;  // the remote's sensor saturates around here
  // Degrees from the centre to the screen's edge. 35 and 25 up to 2.1, twice what aiming a Wii Remote at a TV takes.
  float pointerYaw = 20.0f, pointerPitch = 14.0f;
  bool recordMotion = false;  // test: write every sample to wsports_motion.bin
  int gpuHandheld = 0;  // the menu's Console tab: 0 the game's default (1.1: 460), or 307, 384 or 460 MHz handheld
  int cpuMhz = 0;  // the same tab: 0 the system's, 1224 or 1428 MHz
  int fakeMotion = 0;  // test: 1 sensors off and L or R punches, 2 real sensors but one sample a frame
  float gyroSign[3] = {1, 1, 1};  // MotionPlus pitch, roll and yaw axes, if a console test shows one reversed
  bool autoCentre = true;  // align once when MotionPlus is enabled
  float pointerAhead = 0.008f;  // seconds the pointer is shown ahead of the frame's read (controls.cfg pointer_ahead, in ms)
  // The console corrects the gyro's rest rate itself: 0 loosely, 1 its standard, 2 tightly. -1: as the motion in use wants it
  // (motion_engine.h), A 0 and B 1. controls.cfg gyro_zero_drift sets one for both.
  int zeroDrift = -1;
  bool motionB = true;  // controls.cfg motion_b: which motion a player starts with
  bool motionSwitch = false;  // controls.cfg motion_switch: holding the stick in changes the motion
  int recordMb = 64;    // controls.cfg record_mb: how much the recordings may take on the card, 0 = none
  bool startMenu = false;  // controls.cfg players_menu 1: the players menu opens at the start, as up to 1.7
  bool mplsLog = false;  // one line a second with what the MotionPlus sends and gets back
};
Settings g_settings;

void LoadSettings() {
  std::FILE* f = std::fopen("sdmc:/switch/wiisportsresort/controls.cfg", "r");
  if (!f) return;
  char key[32];
  float value;
  while (std::fscanf(f, "%31s %f", key, &value) == 2) {
    if (!std::strcmp(key, "left_remote")) g_settings.leftIsRemote = value != 0;
    else if (!std::strcmp(key, "left_turn")) g_settings.leftTurn = value != 0;
    else if (!std::strcmp(key, "acc_sign_x")) g_settings.accSign[0] = value;
    else if (!std::strcmp(key, "acc_sign_y")) g_settings.accSign[1] = value;
    else if (!std::strcmp(key, "acc_sign_z")) g_settings.accSign[2] = value;
    else if (!std::strcmp(key, "acc_clamp")) g_settings.accClamp = value;
    else if (!std::strcmp(key, "pointer_yaw")) g_settings.pointerYaw = value;
    else if (!std::strcmp(key, "pointer_pitch")) g_settings.pointerPitch = value;
    else if (!std::strcmp(key, "pointer_ahead")) g_settings.pointerAhead = std::clamp(value, 0.0f, 40.0f) / 1000.0f;
    else if (!std::strcmp(key, "players_menu")) g_settings.startMenu = value != 0;
    else if (!std::strcmp(key, "gyro_zero_drift")) g_settings.zeroDrift = std::clamp(static_cast<int>(value), -1, 2);
    else if (!std::strcmp(key, "motion_b")) g_settings.motionB = value != 0;
    else if (!std::strcmp(key, "motion_switch")) g_settings.motionSwitch = value != 0;
    else if (!std::strcmp(key, "record_mb")) g_settings.recordMb = std::clamp(static_cast<int>(value), 0, 1024);
    else if (!std::strcmp(key, "record_motion")) g_settings.recordMotion = value != 0;
    else if (!std::strcmp(key, "cpu_mhz")) g_settings.cpuMhz = static_cast<int>(value);
    else if (!std::strcmp(key, "gpu_handheld")) g_settings.gpuHandheld = static_cast<int>(value);
    else if (!std::strcmp(key, "fake_motion")) g_settings.fakeMotion = static_cast<int>(value);
    else if (!std::strcmp(key, "gyro_sign_pitch")) g_settings.gyroSign[0] = value;
    else if (!std::strcmp(key, "gyro_sign_roll")) g_settings.gyroSign[1] = value;
    else if (!std::strcmp(key, "gyro_sign_yaw")) g_settings.gyroSign[2] = value;
    else if (!std::strcmp(key, "mpls_log")) g_settings.mplsLog = value != 0;
    else if (!std::strcmp(key, "auto_center")) g_settings.autoCentre = value != 0;
  }
  std::fclose(f);
}

enum class Grip : int { Pair = 0, Single = 1 };
constexpr const char* kGripPath = "sdmc:/switch/wiisportsresort/grip.cfg";
std::atomic<Grip> g_grip{Grip::Pair};
std::atomic<uint32_t> g_assignment{0};  // bumped when the applet may have moved controllers

players::Table g_players;
void LoadGrip() {
  g_grip = Grip::Single;  // since 1.8 there is one way; the file only says whether two single Joy-Cons are one player
  std::FILE* f = std::fopen(kGripPath, "r");
  if (!f) return;
  char key[16];
  int value = 0;
  while (std::fscanf(f, "%15s %d", key, &value) == 2)
    if (!std::strcmp(key, "pair")) g_players.pairUp = value != 0;
  std::fclose(f);
}

void SavePairing() {
  static int saved = -1;
  if (saved == g_players.pairUp) return;
  saved = g_players.pairUp;
  std::FILE* f = std::fopen(kGripPath, "w");
  if (!f) return;
  std::fprintf(f, "grip 1\npair %d\n", saved);
  std::fclose(f);
}

// What each controller became, shown for a few seconds at the top of the screen. The overlay reads
// it on the GX thread. One line per player and one for the grip; ImGui's font has no accents.
struct ToastLine {
  char text[64] = "";
  u64 until = 0;
};
std::array<ToastLine, kChannels + 1> g_toast;
Mutex g_toastLock;

void SetToast(uint32_t slot, const char* text, uint32_t seconds = 4) {
  mutexLock(&g_toastLock);
  std::snprintf(g_toast[slot].text, sizeof(g_toast[slot].text), "%s", text);
  g_toast[slot].until = armGetSystemTick() + armNsToTicks(seconds * 1'000'000'000ull);
  mutexUnlock(&g_toastLock);
}

struct Vec { float x = 0, y = 0, z = 0; };
float Len(Vec v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

// Both Joy-Cons report in the same frame. The half turn run60 gave the left one made its motion go the
// wrong way: in the 2026-12-12 logs both read y near -1 with the tip up, and the left one's gyro agrees
// with its gravity without any turn (Wii Sports run68 found the same). controls.cfg `left_turn 1` puts it back.
HidVector RightJoyConFrame(const HidVector& v, bool left) {
  return left && g_settings.leftTurn ? HidVector{-v.x, -v.y, v.z} : v;
}

// KPAD frame: x right, y down, z backwards; at rest face up it reads (0, -1, 0).
Vec ToKpad(const HidVector& a) {
  const float c = std::max(g_settings.accClamp, 0.0f);
  return {std::clamp(a.x * g_settings.accSign[0], -c, c), std::clamp(a.z * g_settings.accSign[1], -c, c),
          std::clamp(a.y * g_settings.accSign[2], -c, c)};
}

// Joy-Con -> raw MotionPlus axes, before KPAD applies its own calibration.
// The HID values have already been converted to radians per second.
Vec ToWiiGyro(fusion::V3 v) { return {v.x, v.y, -v.z}; }

// KPAD returns calibrated rates and angles in (-x, z, y) order in turns.
Vec KpadRate(Vec gyro) { return {-gyro.x / kTau, -gyro.z / kTau, gyro.y / kTau}; }

struct Sample {
  Vec acc{0, -1, 0}, nunchukAcc{0, -1, 0};
  Vec gravity{0, -1, 0};  // KPAD frame, 1 g long: the acceleration without the hand's own (fusion::Tracker)
  kpad::Motion motion;    // KPAD's own filter as of this sample
  float posX = 0, posY = 0;
  Vec gyro;  // MotionPlus frame, rad/s, rest bias removed
  float dt = 0.005f;
  uint32_t mpls[kMplsWords]{};  // the game's solver output for this sample: KPADStatus +0xB0..+0xEC
  bool mplsValid = false;
};

// Every sensor report, kept by a small thread: the system keeps only the last 16 (80 ms), and what a longer
// frame missed was a turn the game never heard of. That error stayed until the next re-centre.
inline double Now() { return static_cast<double>(armTicksToNs(armGetSystemTick())) * 1e-9; }  // s
constexpr size_t kReports = 256;
struct Report {
  HidSixAxisSensorState state;
  float dt;  // the time it covers, with what was lost before it (fusion::SampleClock)
};
struct SensorRing {
  HidSixAxisSensorHandle handle{};
  bool on = false;
  fusion::SampleClock clock;
  pointing::SampleAge age;
  u64 total = 0, lost = 0;  // reports ever kept; numbers never seen
  u64 logged = 0;           // of total
  std::array<Report, kReports> ring{};
};
SensorRing g_rings[kChannels][2];  // remote, Nunchuk
Mutex g_ringLock;
struct Clicks { uint32_t count = 0; float turned = 0, oneWay = 0; } g_clicks;  // of the recentre stick, for motion.txt
u64 g_reportsKept = 0, g_reportsLost = 0, g_longestGap = 0;  // of all controllers since the start, for motion.txt
// kartpad_sensors_stop: no thread of this file may be in a system service when the services close.
std::atomic<bool> g_stopping{false};
UEvent g_stopEvent;
Thread g_sensorThread, g_watchdogThread;
std::atomic<bool> g_sensorThreadOn{false}, g_watchdogOn{false};
void MakeStopEvent() {
  static bool made = false;  // both threads are started by the game's thread
  if (!std::exchange(made, true)) ueventCreate(&g_stopEvent, false);
}
// False once the process is ending.
bool SleepUnlessStopping(u64 ns) {
  if (!g_stopping) waitSingle(waiterForUEvent(&g_stopEvent), ns);
  return !g_stopping;
}

void PumpRing(SensorRing& r) {
  if (!r.on || g_stopping) return;
  HidSixAxisSensorState states[16]{};
  const HidNpadSixAxisSensorLifo* list = sensor::ListOf(r.handle);
  if (list == nullptr) return;
  const size_t got = sensor::Newest(*list, states, 16, r.clock.started ? r.clock.last : 0);
  if (got == 0) return;
  // A Joy-Con that slept or reconnected counts from the start again; its reports were all taken for old ones.
  r.clock.Look(states[0].sampling_number);
  bool fresh = false;
  for (size_t i = got; i-- > 0;) {
    const u64 before = r.clock.last;
    const bool known = r.clock.started;
    const float dt = r.clock.Take(states[i].sampling_number, states[i].delta_time);
    if (dt <= 0) continue;
    if (known) {
      const u64 gap = states[i].sampling_number - before - 1;
      r.lost += gap;
      g_reportsLost += gap;
      g_longestGap = std::max(g_longestGap, gap);
    }
    ++g_reportsKept;
    r.age.Take(dt);
    r.ring[r.total++ % kReports] = {states[i], dt};
    fresh = true;
  }
  if (fresh) r.age.Arrived(Now());
}

// perf.cfg `logging 1`: every report as the Joy-Con gave it, to replay a player's own hands on a PC. Copied under the lock,
// written without it. Per report: its number (last 4 hex digits), then gyro (turns/s) and acceleration (g), 1/65536 each.
void LogReports() {
  constexpr u64 kBatch = 20;
  static Report batch[kBatch];
  static char text[kBatch * 44 + 64];
  for (uint32_t chan = 0; chan < kChannels; ++chan) {
    for (int which = 0; which < 2; ++which) {
      SensorRing& r = g_rings[chan][which];
      mutexLock(&g_ringLock);
      if (r.logged + kReports < r.total || r.logged > r.total) r.logged = r.total;
      const bool full = r.on && r.total - r.logged >= kBatch;
      for (u64 i = 0; full && i < kBatch; ++i) batch[i] = r.ring[(r.logged + i) % kReports];
      if (full) r.logged += kBatch;
      mutexUnlock(&g_ringLock);
      if (!full) continue;
      int at = std::snprintf(text, sizeof(text), "[raw] %u%c", chan, which ? 'n' : 'r');
      for (const Report& one : batch) {
        const HidSixAxisSensorState& s = one.state;
        at += std::snprintf(text + at, sizeof(text) - at, " %04x", static_cast<unsigned>(s.sampling_number & 0xFFFF));
        for (const float v : {s.angular_velocity.x, s.angular_velocity.y, s.angular_velocity.z, s.acceleration.x, s.acceleration.y, s.acceleration.z})
          at += std::snprintf(text + at, sizeof(text) - at, "%06x",
                              static_cast<unsigned>(std::lround(std::clamp(v, -120.0f, 120.0f) * 65536.0f)) & 0xFFFFFF);
      }
      std::fprintf(stderr, "%s\n", text);
    }
  }
}
void SensorMain(void*) {
  kartpad_sync_clang_tls();
  const bool log = kartpad_perf_int && kartpad_perf_int("logging", 0) != 0;
  while (SleepUnlessStopping(4'000'000)) {
    mutexLock(&g_ringLock);
    for (auto& channel : g_rings)
      for (SensorRing& r : channel) PumpRing(r);
    mutexUnlock(&g_ringLock);
    if (log) LogReports();
  }
}

void WatchSensors(uint32_t chan, bool remoteOn, HidSixAxisSensorHandle remote, bool nunchukOn, HidSixAxisSensorHandle nunchuk) {
  static bool started = false;
  mutexLock(&g_ringLock);
  g_rings[chan][0] = {};
  g_rings[chan][1] = {};
  g_rings[chan][0].handle = remote;
  g_rings[chan][0].on = remoteOn;
  g_rings[chan][1].handle = nunchuk;
  g_rings[chan][1].on = nunchukOn;
  mutexUnlock(&g_ringLock);
  if (started || g_stopping) return;
  started = true;
  MakeStopEvent();
  if (R_SUCCEEDED(threadCreate(&g_sensorThread, SensorMain, nullptr, nullptr, 0x8000, 0x2B, -2)))
    g_sensorThreadOn = R_SUCCEEDED(threadStart(&g_sensorThread));
}

// The reports since the last call, newest first.
size_t TakeReports(uint32_t chan, int which, u64& seen, std::vector<Report>& out, pointing::SampleAge* age = nullptr) {
  out.clear();
  mutexLock(&g_ringLock);
  SensorRing& r = g_rings[chan][which];
  PumpRing(r);
  if (seen > r.total) seen = 0;
  const u64 n = std::min<u64>(r.total - seen, kReports);
  for (u64 i = 0; i < n; ++i) out.push_back(r.ring[(r.total - 1 - i) % kReports]);
  seen = r.total;
  if (age != nullptr) *age = r.age;
  mutexUnlock(&g_ringLock);
  return out.size();
}

struct Channel {
  PadState pad{};
  bool padReady = false;
  u32 style = 0, sides = 0;
  uint32_t assignment = 0;
  HidSixAxisSensorHandle remote{}, nunchuk{};
  bool hasRemote = false, hasNunchuk = false, remoteIsLeft = false;
  int remoteSide = 0;  // chosen in the menu, 1 left or 2 right. Otherwise the right one, or left_remote.
  bool moved = false;  // on another system number since the last look
  u64 reportedAt = 0;  // when a report last came
  bool claimed = false;  // one Joy-Con grip: a controller pressed a button for this channel
  HidNpadIdType npad = HidNpadIdType_No1;
  u64 stickPressStart = 0;
  bool stickPressUsed = false;
  u64 prevHeld = 0;
  u64 menuHintUntil = 0;  // + pressed (the game's pause): a stick click opens the players menu
  u64 punchTick = 0;
  u64 lastSampling = 0;
  float posX = 0, posY = 0;
  engine::Tracker tracker, otherHand;
  int useB = -1;           // the player's choice of motion, -1: not asked yet
  u64 clickStart = 0;      // the recentre stick is held in since then
  bool clickUsed = false;  // and has changed the motion
  u64 stateAt = 0, readAt = 0;  // the recorder's last state line; the last time reports were taken
  uint32_t slowReads = 0;
  pointing::Pointer pointer;
  fusion::Quat shown;  // the attitude at the moment of the read
  heading::Pose pose;
  input::Partner<Vec, 64> partner;
  u64 seenNunchuk = 0;
  std::vector<Report> reports, nunchukReports;
  // Every sample made from a report, until each reader took it. One batch a frame, as before, was lost whenever
  // something asked for the controller's type 10 ms ahead of the read: the read then got the two samples since.
  std::array<Sample, 64> made{};
  u64 madeCount = 0;
  u64 handUsedAt = 0;  // when paddle or sword last took this controller's samples
  bool paused = false;  // a menu or a controller change has the input: the game sees a still hand
  std::array<Sample, kMaxSamples> samples{};  // what the last KPADRead was given, newest first
  uint32_t count = 0;
  u64 lastStep = 0;
  uint32_t batch = 0;
  uint32_t hold = 0;
  float stickX = 0, stickY = 0;
  Vec prevNunchuk{0, -1, 0};
  kpad::Motion motion;  // as of the last sample made
  Sample last;  // newest sample made, repeated while no sensor report comes
  float lastHeading = 0, turnedBy = 0;  // radians since the last log line
  bool recentre = false, recentrePointer = false;
  pointing::Press press;
  bool tellKnown[2] = {false, false};  // another remote or Nunchuk, which g_known has not heard of yet
  float toldAt[2] = {0, 0};            // when g_known last heard what was learnt, by the tracker's own time
  uint32_t toldRest[2] = {0, 0};       // and how many measurements at rest it knows of
  bool handReset = false;  // the player set the paddle or the sword straight (resort_hands.h)
  bool handDown = false;   // by the button for it
  heading::Swing swing;
  u64 pressedAt = 0;       // A or B: only then may the game say where forward is
  Vec angle;  // integrated rate in turns, for KPADStatus when the solver is not there
  uint8_t mplsMode = 0;  // gyro bias belongs to the sensor and survives mode changes
  uint32_t solved = 0, solveFailed = 0;
  // For the log line: reads, those that had to repeat a sample, samples given; time from the reports to the samples.
  uint32_t reads = 0, repeats = 0, given = 0, works = 0;
  u64 workTicks = 0, worstTicks = 0;
};
std::array<Channel, kChannels> g_channels;
fusion::Learnt g_learnt, g_learntB;  // of every controller, by motion A and B
known::Memory g_known, g_knownB;    // each Joy-Con's own calibration, from the evenings before
// 2.5 wrote calibration.cfg with a rest rate it had guessed from the hand: nobody reads that one any more.
constexpr const char* kKnownPath = "sdmc:/switch/wiisportsresort/calibration_a.cfg";
constexpr const char* kKnownPathB = "sdmc:/switch/wiisportsresort/calibration_b.cfg";
// B keeps no rest rate, only the constants of the sensor, through the same notes as A.
void Keep(uint32_t player, uint32_t kind, const engine::Tracker& t) {
  g_learnt.Keep(player, kind, t.a);
  if (!t.b.Proven()) return;
  static fusion::Tracker note;
  note = {};
  note.filter.level = t.b.level;
  g_learntB.Keep(player, kind, note);
}
void Give(uint32_t player, uint32_t kind, engine::Tracker& t) {
  g_learnt.Give(player, kind, t.a);
  static fusion::Tracker note;
  note = {};
  g_learntB.Give(player, kind, note);
  t.b.level = note.filter.level;
}
uint32_t Milliseconds() { return static_cast<uint32_t>(armTicksToNs(armGetSystemTick()) / 1000000); }
void Note(uint32_t chan, recorder::Event what, float value = 0) {
  recorder::EventRecord e;
  e.who = static_cast<uint8_t>(chan), e.what = what, e.ms = Milliseconds(), e.value = value;
  recorder::Add(e);
}
uint32_t KindOf(u32 style, bool left) {
  return style & HidNpadStyleTag_NpadHandheld ? 3 : style & HidNpadStyleTag_NpadFullKey ? 2 : left ? 0 : 1;
}

fusion::V3 InHand(const HidVector& v) { return {v.x, v.y, v.z}; }
HidVector Hid(fusion::V3 v) { return {v.x, v.y, v.z}; }
// Asked when a Joy-Con seems to lie still (fusion::Rest), before its rate is taken for the gyro's rest rate.
bool AtRest(HidSixAxisSensorHandle sensor) {
  bool rest = false;
  return R_FAILED(hidIsSixAxisSensorAtRest(sensor, &rest)) || rest;
}

struct Reader {
  uint32_t buffer = 0, chan = 0;
  u64 seen = 0, when = 0;  // samples of the channel it took or passed over; its last read
  uint32_t prevHold = 0;
};
std::array<Reader, 16> g_readers;

Reader& ReaderFor(uint32_t chan, uint32_t buffer) {
  Reader* oldest = &g_readers[0];
  for (Reader& r : g_readers) {
    if (r.buffer == buffer && r.chan == chan) return r;
    if (r.when < oldest->when) oldest = &r;
  }
  *oldest = {};
  oldest->buffer = buffer;
  oldest->chan = chan;
  const u64 made = g_channels[chan].madeCount;
  oldest->seen = made - std::min<u64>(made, 4);  // a new reader starts with a frame's worth
  return *oldest;
}

HidNpadIdType NpadOf(uint32_t chan) { return static_cast<HidNpadIdType>(HidNpadIdType_No1 + chan); }

// One Joy-Con grip: who may claim a channel.
struct Slot {
  HidNpadIdType npad;
  PadState pad{};
  bool ready = false, taken = false;
  u64 railStart = 0;  // SL + SR held
  bool railUsed = false;
  bool ignored = false;  // the player menu set it to not playing
};
Slot g_slots[] = {{HidNpadIdType_No1}, {HidNpadIdType_No2}, {HidNpadIdType_No3}, {HidNpadIdType_No4}, {HidNpadIdType_Handheld}};

// A controller that moved to another channel keeps its sensor there: the players menu hands the
// Joy-Cons around, and stopping the old handle froze the new player's pointer (gyro 0 on P2).
bool SensorUsedElsewhere(const Channel& self, HidSixAxisSensorHandle h) {
  for (const Channel& o : g_channels) {
    if (&o == &self) continue;
    if ((o.hasRemote && o.remote.type_value == h.type_value) || (o.hasNunchuk && o.nunchuk.type_value == h.type_value))
      return true;
  }
  return false;
}

void StopSensors(Channel& c) {
  if (c.hasRemote && !SensorUsedElsewhere(c, c.remote)) hidStopSixAxisSensor(c.remote);
  if (c.hasNunchuk && !SensorUsedElsewhere(c, c.nunchuk)) hidStopSixAxisSensor(c.nunchuk);
  c.hasRemote = c.hasNunchuk = false;
}

int ConsoleMode(const Channel& c) { return g_settings.zeroDrift >= 0 ? g_settings.zeroDrift : c.useB ? engine::kStandard : engine::kLoose; }
void SetConsoleMode(const Channel& c) {
  const auto mode = static_cast<HidGyroscopeZeroDriftMode>(ConsoleMode(c));
  const Result one = c.hasRemote ? hidSetGyroscopeZeroDriftMode(c.remote, mode) : 0, two = c.hasNunchuk ? hidSetGyroscopeZeroDriftMode(c.nunchuk, mode) : 0;
  std::fprintf(stderr, "[motion] player %u: motion %s, the console's drift correction %d (0x%x 0x%x)\n", static_cast<unsigned>(&c - g_channels.data()), c.useB ? "B" : "A",
               static_cast<int>(mode), one, two);
}

// Docking, undocking and reattaching a Joy-Con change the style and invalidate the handles.
void AttachSensors(Channel& c, uint32_t chan, u32 style, u32 sides) {
  const bool hadController = c.hasRemote, wasLeft = c.remoteIsLeft;
  const u32 before = c.style;
  const bool menu = c.assignment != g_assignment;
  if (c.hasRemote) Keep(c.remote.player_number, KindOf(before, wasLeft), c.tracker);
  if (c.hasNunchuk) Keep(c.nunchuk.player_number, KindOf(before, !wasLeft), c.otherHand);
  StopSensors(c);
  c.style = style;
  c.sides = sides;
  c.assignment = g_assignment;
  c.remoteIsLeft = false;
  c.lastSampling = 0;
  HidSixAxisSensorHandle h[2]{};
  if (style & HidNpadStyleTag_NpadHandheld) {
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(h, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld))) {
      c.remote = h[0];
      c.hasRemote = true;
    }
  } else if (style & HidNpadStyleTag_NpadFullKey) {
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(h, 1, c.npad, HidNpadStyleTag_NpadFullKey))) {
      c.remote = h[0];
      c.hasRemote = true;
    }
  } else if (style & HidNpadStyleTag_NpadJoyDual) {
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(h, 2, c.npad, HidNpadStyleTag_NpadJoyDual))) {
      // One Joy-Con alone also reports this style while its npad is in dual assignment.
      const bool left = sides & HidNpadAttribute_IsLeftConnected, right = sides & HidNpadAttribute_IsRightConnected;
      const bool preferLeft = g_grip == Grip::Single && c.remoteSide ? c.remoteSide == 1 : g_settings.leftIsRemote;
      c.remoteIsLeft = left && (!right || preferLeft);
      c.remote = h[c.remoteIsLeft ? 0 : 1];
      c.hasRemote = true;
      if (left && right) {
        c.nunchuk = h[c.remoteIsLeft ? 1 : 0];
        c.hasNunchuk = true;
      }
    }
  } else if (style & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) {
    const auto tag = (style & HidNpadStyleTag_NpadJoyLeft) ? HidNpadStyleTag_NpadJoyLeft : HidNpadStyleTag_NpadJoyRight;
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(h, 1, c.npad, tag))) {
      c.remote = h[0];
      c.hasRemote = true;
      c.remoteIsLeft = tag == HidNpadStyleTag_NpadJoyLeft;
    }
  }
  const Result startRemote = c.hasRemote ? hidStartSixAxisSensor(c.remote) : 0;
  const Result startNunchuk = c.hasNunchuk ? hidStartSixAxisSensor(c.nunchuk) : 0;
  if (c.useB < 0) c.useB = g_settings.motionB;
  SetConsoleMode(c);
  WatchSensors(chan, c.hasRemote, c.remote, c.hasNunchuk, c.nunchuk);
  c.moved = false;
  c.seenNunchuk = 0;
  c.otherHand = {};
  c.otherHand.useB = c.useB;
  c.tellKnown[1] = true;
  if (c.hasNunchuk) Give(c.nunchuk.player_number, KindOf(style, !c.remoteIsLeft), c.otherHand);
  c.prevNunchuk = {0, -1, 0};
  c.partner = {};
  // The same Joy-Con in the same hand: its Nunchuk came or went, or the system gave it another number. Then the
  // direction, the drift learnt and the centre stay as they are.
  constexpr u32 kJoyCon = HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight;
  const bool sameHand = !menu && hadController && c.hasRemote && c.remoteIsLeft == wasLeft && (before & kJoyCon) && (style & kJoyCon) &&
                        c.reportedAt != 0 && armTicksToNs(armGetSystemTick() - c.reportedAt) < 2'000'000'000;
  if (!sameHand) {
    // No stale grip, punch, filtered acceleration or cursor from the
    // previous assignment may be delivered to this player's next read.
    c.posX = c.posY = 0;
    c.tracker = {};
    c.tracker.useB = c.useB;
    c.tellKnown[0] = true;
    if (c.hasRemote) Give(c.remote.player_number, KindOf(style, c.remoteIsLeft), c.tracker);
    c.press = {};
    c.pointer = {};
    c.recentrePointer = c.handReset = false;
    c.motion = {};
    c.last = {};
    c.samples[0] = {};
    c.count = 0;
    c.madeCount = 0;
    for (Reader& reader : g_readers)
      if (reader.chan == chan) reader.seen = reader.when = 0;  // a button held all along is no new press
    c.pose = {};
    c.recentre = false;
    c.angle = {};
  }
  std::fprintf(stderr, "[wiimote] chan %u style 0x%x sides 0x%x grip %d remote=%d left=%d nunchuk=%d start=0x%x/0x%x\n", chan,
               style, sides, static_cast<int>(g_grip.load()), c.hasRemote, c.remoteIsLeft, c.hasNunchuk, startRemote,
               startNunchuk);
  Note(chan, recorder::kAttached, static_cast<float>(c.hasRemote + 2 * c.hasNunchuk + 4 * c.remoteIsLeft));
  if (!c.hasRemote && !hadController) return;
  const char* name = "disconnected";
  if (c.hasNunchuk) name = "Two Joy-Cons (Remote + Nunchuk)";
  else if (style & HidNpadStyleTag_NpadHandheld) name = "Handheld (Wii Remote)";
  else if (style & HidNpadStyleTag_NpadFullKey) name = "Pro Controller (Wii Remote)";
  else if (c.hasRemote) name = c.remoteIsLeft ? "Left Joy-Con (Wii Remote)" : "Right Joy-Con (Wii Remote)";
  char line[64];
  std::snprintf(line, sizeof(line), "P%u: %s", chan + 1, name);
  SetToast(chan, line);
}

void ResetAssignment() {
  for (uint32_t chan = 0; chan < kChannels; ++chan) hidSetNpadJoyAssignmentModeDual(NpadOf(chan));
}

std::atomic<bool> g_resetAssignment{false};
void ResetAssignmentAtExit() { g_resetAssignment = true; }  // single assignment outlives the process

HidNpadIdType g_splitDest[kChannels];  // where SplitJoyCons sent the other half of each npad, or itself
HidNpadJoyDeviceType g_splitKept[kChannels];
void SplitJoyCons() {
  ResetAssignmentAtExit();
  for (uint32_t chan = 0; chan < kChannels; ++chan) {
    const HidNpadIdType id = NpadOf(chan);
    const u32 device = hidGetNpadDeviceType(id);
    const bool rightOnly = (device & HidDeviceTypeBits_JoyRight) && !(device & HidDeviceTypeBits_JoyLeft);
    const HidNpadJoyDeviceType kept = rightOnly ? HidNpadJoyDeviceType_Right : HidNpadJoyDeviceType_Left;
    bool moved = false;
    HidNpadIdType dest = id;
    Result rc = hidSetNpadJoyAssignmentModeSingleWithDestination(id, kept, &moved, &dest);
    if (R_FAILED(rc)) rc = hidSetNpadJoyAssignmentModeSingle(id, kept);  // before 5.0.0
    g_splitKept[chan] = kept;
    g_splitDest[chan] = moved ? dest : id;
    std::fprintf(stderr, "[wiimote] split npad %u: rc=0x%x, other half to %d\n", chan, rc, moved ? static_cast<int>(dest) : -1);
  }
}

// Moving a stick also counts as a button in libnx; it no longer joins the game.
constexpr u64 kStickMoves = HidNpadButton_StickLLeft | HidNpadButton_StickLUp | HidNpadButton_StickLRight | HidNpadButton_StickLDown |
                            HidNpadButton_StickRLeft | HidNpadButton_StickRUp | HidNpadButton_StickRRight | HidNpadButton_StickRDown;
constexpr u64 kRailLeft = HidNpadButton_LeftSL | HidNpadButton_LeftSR, kRailRight = HidNpadButton_RightSL | HidNpadButton_RightSR;
bool RailHeld(u64 held) { return (held & kRailLeft) == kRailLeft || (held & kRailRight) == kRailRight; }

// While HID moves Joy-Cons between npads they drop out for a moment; nobody joins or leaves until then.
u64 g_settleUntil = 0;
void Settle() { g_settleUntil = armGetSystemTick() + armNsToTicks(1'000'000'000); }

// Which Joy-Con is alone on this npad: 1 left, 2 right, 0 neither (a pair, a Pro Controller, handheld).
int LoneSide(const PadState& pad) {
  const u32 style = padGetStyleSet(&pad);
  if (style & (HidNpadStyleTag_NpadHandheld | HidNpadStyleTag_NpadFullKey)) return 0;
  if (style & HidNpadStyleTag_NpadJoyDual) {
    const u32 sides = padGetAttributes(&pad);
    const bool left = sides & HidNpadAttribute_IsLeftConnected, right = sides & HidNpadAttribute_IsRightConnected;
    return left == right ? 0 : left ? 1 : 2;
  }
  return (style & HidNpadStyleTag_NpadJoyLeft) ? 1 : (style & HidNpadStyleTag_NpadJoyRight) ? 2 : 0;
}

int PlaceOf(HidNpadIdType npad) { return npad == HidNpadIdType_Handheld ? players::kHandheld : static_cast<int>(npad); }
HidNpadIdType NpadAt(int place) { return place == players::kHandheld ? HidNpadIdType_Handheld : NpadOf(static_cast<uint32_t>(place)); }

players::What WhatOf(const Slot& s) {
  if (!s.ready || !padIsConnected(&s.pad)) return players::kNone;
  const int side = LoneSide(s.pad);
  if (side != 0) return side == 1 ? players::kLeft : players::kRight;
  return padGetStyleSet(&s.pad) & HidNpadStyleTag_NpadJoyDual ? players::kPair : players::kWhole;
}

// The table's players are the game's channels.
void SyncChannels() {
  for (uint32_t i = 0; i < kChannels; ++i) {
    const players::Player& p = g_players.player[i];
    Channel& c = g_channels[i];
    if (p.in != c.claimed) std::fprintf(stderr, "[wiimote] player %u %s\n", i + 1, p.in ? "joined" : "left");
    c.claimed = p.in;
    if (!p.in || c.npad == NpadAt(p.at)) continue;
    std::fprintf(stderr, "[wiimote] player %u is on npad %d now\n", i + 1, p.at);
    c.npad = NpadAt(p.at);
    c.padReady = false;
    c.moved = true;
  }
  for (Slot& s : g_slots) s.taken = g_players.Owner(PlaceOf(s.npad)) >= 0;
}

// Two single Joy-Cons on one number. The system wants both in the same way of being assigned; which one it wants
// depends on how they were connected.
Result MergeJoyCons(HidNpadIdType keep, HidNpadIdType other) {
  Result rc = hidMergeSingleJoyAsDualJoy(keep, other);
  if (R_FAILED(rc)) {
    hidSetNpadJoyAssignmentModeDual(keep);
    hidSetNpadJoyAssignmentModeDual(other);
    rc = hidMergeSingleJoyAsDualJoy(keep, other);
  }
  if (R_FAILED(rc)) {
    for (const HidNpadIdType id : {keep, other})
      hidSetNpadJoyAssignmentModeSingle(id, (hidGetNpadDeviceType(id) & HidDeviceTypeBits_JoyLeft) ? HidNpadJoyDeviceType_Left : HidNpadJoyDeviceType_Right);
    rc = hidMergeSingleJoyAsDualJoy(keep, other);
  }
  return rc;
}

// SL + SR held on a pair: the Nunchuk becomes the next player.
void SplitPair(Slot& s, Channel& c) {
  bool moved = false;
  HidNpadIdType dest = s.npad;
  const Result rc = hidSetNpadJoyAssignmentModeSingleWithDestination(
      s.npad, c.remoteIsLeft ? HidNpadJoyDeviceType_Left : HidNpadJoyDeviceType_Right, &moved, &dest);
  std::fprintf(stderr, "[wiimote] split npad %d: rc=0x%x, other half to %d\n", static_cast<int>(s.npad), rc,
               moved ? static_cast<int>(dest) : -1);
  if (R_FAILED(rc) || !moved) return;
  ResetAssignmentAtExit();
  g_players.pairUp = false;
  SavePairing();
  Settle();
}

// What can be changed, shown once with the first pictures: the players menu no longer opens at the start.
enum Hint { kHintNone, kHintSplit, kHintJoin, kHintMenu, kHintShown };
std::atomic<int> g_hint{kHintNone};

// Every controller that is connected has a player, without a button to press; see joycon_players.h.
void ClaimControllers() {
  const u64 now = armGetSystemTick();
  static u64 lastLook = 0, seenSince = 0;
  static players::Seen seen{};
  if (lastLook != 0 && armTicksToNs(now - lastLook) > 3'000'000'000) Settle();  // slept: they come back one by one
  lastLook = now;
  for (Slot& s : g_slots) {
    if (!s.ready) {
      padInitialize(&s.pad, s.npad);
      s.ready = true;
    }
    padUpdate(&s.pad);
  }
  if (now < g_settleUntil) return;
  for (Slot& s : g_slots) {
    const u64 held = padGetButtons(&s.pad);
    if (!RailHeld(held)) {
      s.railStart = 0;
      s.railUsed = false;
    } else if (s.railStart == 0) {
      s.railStart = now;
    } else if (!s.railUsed && armTicksToNs(now - s.railStart) >= 1'000'000'000) {
      s.railUsed = true;
      const int owner = g_players.Owner(PlaceOf(s.npad));
      if (owner < 0) continue;
      if (g_channels[owner].hasNunchuk) {
        SplitPair(s, g_channels[owner]);
      } else if (!g_players.pairUp) {  // and back: this one looks for its other half
        for (int i = 0; i < players::kPlayers; ++i) {
          const players::Player &mine = g_players.player[owner], &p = g_players.player[i];
          if (i == owner || !p.in || !p.here || !players::Opposite(p.had, mine.had)) continue;
          g_players.pairUp = true;
          g_players.mergeFailures = 0;
          g_players.player[std::max(i, owner)] = {};  // both under the lower number
          break;
        }
        SavePairing();
      }
      if (now < g_settleUntil) return;
    }
  }
  players::Seen at{};
  for (const Slot& s : g_slots) at[PlaceOf(s.npad)] = WhatOf(s);
  if (at != seen) {
    seen = at;
    seenSince = now;
  }
  for (Slot& s : g_slots) g_players.ignored[PlaceOf(s.npad)] = s.ignored && padIsConnected(&s.pad);
  // A pair comes in two steps, and a Joy-Con on its way to the console is gone for a moment.
  if (armTicksToNs(now - seenSince) < 250'000'000) return;
  const players::Order order = g_players.Look(seen);
  if (order.kind != players::Order::kNothing) {
    const HidNpadIdType a = NpadAt(order.a), b = NpadAt(order.b);
    const bool merge = order.kind == players::Order::kMerge;
    const Result rc = merge ? MergeJoyCons(a, b) : hidSwapNpadAssignment(a, b);
    std::fprintf(stderr, "[wiimote] %s npads %d and %d for player %d: rc=0x%x\n", merge ? "join" : "swap", order.a, order.b,
                 order.player + 1, rc);
    g_players.Done(order, R_SUCCEEDED(rc));
    if (R_SUCCEEDED(rc)) Settle();
  }
  for (Slot& s : g_slots) s.ignored = g_players.ignored[PlaceOf(s.npad)];
  SyncChannels();
  if (g_hint == kHintNone && g_players.player[0].here)
    g_hint = g_players.player[0].had == players::kPair ? kHintSplit : !g_players.pairUp ? kHintJoin : kHintMenu;
}

// The buttons each kind of controller gives the game, in two sets: a left Joy-Con as the remote, and every other
// controller (a right Joy-Con, a Pro Controller, the console). The players menu changes them; buttons.cfg keeps them.
struct WiiButton {
  const char* name;
  uint32_t bit;
};
constexpr WiiButton kWiiButtons[] = {{"A", kBtnA}, {"B", kBtnB}, {"1", kBtn1}, {"2", kBtn2},
                                     {"+", kBtnPlus}, {"-", kBtnMinus}, {"C (Nunchuk)", kBtnC}, {"Z (Nunchuk)", kBtnZ}};
constexpr int kWiiButtonCount = 8;
constexpr int kLeftSet = 0, kRightSet = 1;
constexpr u64 kDefaultButtons[2][kWiiButtonCount] = {
    {HidNpadButton_Right, HidNpadButton_ZL, HidNpadButton_Up, HidNpadButton_Left, HidNpadButton_Minus,
     HidNpadButton_AnySL, HidNpadButton_R, HidNpadButton_ZR},
    {HidNpadButton_A, HidNpadButton_ZR, HidNpadButton_X, HidNpadButton_Y, HidNpadButton_Plus,
     HidNpadButton_B | HidNpadButton_Minus, HidNpadButton_L, HidNpadButton_ZL}};
u64 g_buttons[2][kWiiButtonCount];
constexpr const char* kButtonsPath = "sdmc:/switch/wiisportsresort/buttons.cfg";
constexpr const char* kSetNames[2] = {"left", "right"};

void LoadButtons() {
  std::memcpy(g_buttons, kDefaultButtons, sizeof(g_buttons));
  std::FILE* f = std::fopen(kButtonsPath, "r");
  if (!f) return;
  char set[16], button[16];
  unsigned long long mask = 0;
  while (std::fscanf(f, "%15s %15s %llx", set, button, &mask) == 3) {
    const int s = !std::strcmp(set, "left") ? kLeftSet : !std::strcmp(set, "right") ? kRightSet : -1;
    for (int i = 0; s >= 0 && mask != 0 && i < kWiiButtonCount; ++i) {
      char key[16];
      std::snprintf(key, sizeof(key), "%.1s", kWiiButtons[i].name);
      if (!std::strcmp(key, button)) g_buttons[s][i] = mask;
    }
  }
  std::fclose(f);
}

void SaveButtons() {
  std::FILE* f = std::fopen(kButtonsPath, "w");
  if (!f) return;
  for (int s = 0; s < 2; ++s)
    for (int i = 0; i < kWiiButtonCount; ++i)
      std::fprintf(f, "%s %.1s 0x%llx\n", kSetNames[s], kWiiButtons[i].name, static_cast<unsigned long long>(g_buttons[s][i]));
  std::fclose(f);
}

const char* HidButtonName(u64 mask) {
  if (mask == (HidNpadButton_B | HidNpadButton_Minus)) return "B or -";
  if (mask == HidNpadButton_AnySL || mask == HidNpadButton_LeftSL || mask == HidNpadButton_RightSL) return "SL";
  if (mask == HidNpadButton_AnySR || mask == HidNpadButton_LeftSR || mask == HidNpadButton_RightSR) return "SR";
  static const std::pair<u64, const char*> kNames[] = {
      {HidNpadButton_A, "A"}, {HidNpadButton_B, "B"}, {HidNpadButton_X, "X"}, {HidNpadButton_Y, "Y"},
      {HidNpadButton_StickL, "Stick click"}, {HidNpadButton_StickR, "Stick click"}, {HidNpadButton_L, "L"},
      {HidNpadButton_R, "R"}, {HidNpadButton_ZL, "ZL"}, {HidNpadButton_ZR, "ZR"}, {HidNpadButton_Plus, "+"},
      {HidNpadButton_Minus, "-"}, {HidNpadButton_Left, "Left"}, {HidNpadButton_Up, "Up"},
      {HidNpadButton_Right, "Right"}, {HidNpadButton_Down, "Down"}};
  for (const auto& [bit, name] : kNames)
    if (mask & bit) return name;
  return "(none)";
}

// controls.cfg is the player's own file: only the line for this key changes.
void SaveControlValue(const char* key, float value) {
  constexpr const char* kPath = "sdmc:/switch/wiisportsresort/controls.cfg";
  std::vector<std::string> lines;
  if (std::FILE* f = std::fopen(kPath, "r")) {
    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
      char first[32] = "";
      if (std::sscanf(line, "%31s", first) == 1 && !std::strcmp(first, key)) continue;
      lines.emplace_back(line);
      if (lines.back().empty() || lines.back().back() != '\n') lines.back() += '\n';
    }
    std::fclose(f);
  }
  char line[64];
  std::snprintf(line, sizeof(line), "%s %.1f\n", key, value);
  lines.emplace_back(line);
  std::FILE* f = std::fopen(kPath, "w");
  if (!f) return;
  for (const std::string& l : lines) std::fputs(l.c_str(), f);
  std::fclose(f);
}

// Players menu (drawn by wsports_menu_ui.cpp): who plays and with what, picked on screen without SL + SR (many
// Joy-Cons have worn ones), the buttons each kind of controller gives the game, the pointer's speed, and whether a
// newer version is out. Every controller presses a button to appear in the list. It opens at start when two or
// more controllers are connected, and with a stick pressed together with + or - for 1.5 s. The game gets no
// buttons while it is open.
//   Players: left / right changes what a controller is: a player, or the Nunchuk of a player who holds the
//            opposite Joy-Con. X (down on a left Joy-Con) takes it off the list until it presses a button again.
//   Controls: up / down picks a row, left / right changes a value, A or a stick click asks for a new button.
//   Updates: A or a stick click looks for a newer version.
// L / ZL and R / ZR change the tab; + or - plays.
struct MenuEntry {
  Slot* slot = nullptr;
  int side = 0;   // LoneSide: 1 left Joy-Con, 2 right Joy-Con, 0 anything else
  int role = -1;  // kPlayer, or k >= 0: the Nunchuk of entry k
  int kind = kWsportsOther;
  uint32_t body = 0, buttons = 0;
};
constexpr int kPlayer = -1;
constexpr int kMenuEntries = kWsportsMenuEntries;
constexpr size_t kSlotCount = sizeof(g_slots) / sizeof(g_slots[0]);
std::atomic<bool> g_menuOpen{false};
std::array<MenuEntry, kMenuEntries> g_menu;
int g_menuCount = 0, g_menuActive = -1;
int g_menuTab = kWsportsTabPlayers, g_menuFocus = 0;
int g_menuCapture = -1;  // the Controls row waiting for its new button
u64 g_menuCaptureUntil = 0;
bool g_menuRemoved[kSlotCount] = {};
u64 g_menuLastStep = 0;
Mutex g_menuLock;  // the view is drawn on the GX thread
WsportsMenuView g_menuView;
u64 g_autoMenuUntil = 0, g_autoMenuChecked = 0;

// Controls tab rows: the Wii buttons, then the pointer's speed both ways, then defaults.
constexpr int kRowSpeedX = kWiiButtonCount, kRowSpeedY = kWiiButtonCount + 1, kRowDefaults = kWiiButtonCount + 2;
constexpr int kControlRows = kWiiButtonCount + 3;
static_assert(kControlRows <= kWsportsMenuRows);
constexpr float kDefaultYaw = 20.0f, kDefaultPitch = 14.0f;

// Controllers, not npads: a Joy-Con pair counts two. The console's own Joy-Cons count one.
int CountControllers() {
  int n = 0;
  for (uint32_t chan = 0; chan < kChannels; ++chan) {
    const u32 device = hidGetNpadDeviceType(NpadOf(chan));
    const int joyCons = ((device & HidDeviceTypeBits_JoyLeft) != 0) + ((device & HidDeviceTypeBits_JoyRight) != 0);
    n += joyCons != 0 ? joyCons : (device != 0 ? 1 : 0);
  }
  if (hidGetNpadStyleSet(HidNpadIdType_Handheld) & HidNpadStyleTag_NpadHandheld) ++n;
  return n;
}

int MenuKind(const Slot& s, int side) {
  if (s.npad == HidNpadIdType_Handheld) return kWsportsHandheld;
  if (padGetStyleSet(&s.pad) & HidNpadStyleTag_NpadFullKey) return kWsportsPro;
  return side == 1 ? kWsportsLeftJoyCon : side == 2 ? kWsportsRightJoyCon : kWsportsOther;
}

const char* MenuName(const MenuEntry& e) {
  switch (e.kind) {
    case kWsportsHandheld: return "Console (handheld)";
    case kWsportsPro: return "Pro Controller";
    case kWsportsLeftJoyCon: return "Left Joy-Con";
    case kWsportsRightJoyCon: return "Right Joy-Con";
    default: return "Controller";
  }
}

// The colours the controller reports, so the menu draws it as it looks.
void ReadColours(MenuEntry& e) {
  HidNpadControllerColor left{}, right{}, single{};
  if (e.kind != kWsportsPro && R_SUCCEEDED(hidGetNpadControllerColorSplit(e.slot->npad, &left, &right))) {
    const HidNpadControllerColor& mine = e.kind == kWsportsRightJoyCon ? right : left;
    if (e.kind == kWsportsHandheld) {
      e.body = left.main;
      e.buttons = right.main;
    } else {
      e.body = mine.main;
      e.buttons = mine.sub;
    }
    if (e.body != 0) return;
  }
  if (R_SUCCEEDED(hidGetNpadControllerColorSingle(e.slot->npad, &single))) {
    e.body = single.main;
    e.buttons = single.sub;
  }
}

int MenuPlayers() {
  int n = 0;
  for (int i = 0; i < g_menuCount; ++i) n += g_menu[i].role == kPlayer;
  return n;
}

// Player numbers follow the list order, as the channels are claimed in that order.
int MenuPlayerNumber(int entry) {
  int n = 0;
  for (int i = 0; i <= entry; ++i) n += g_menu[i].role == kPlayer;
  return n;
}

int MenuIndexOf(const Slot* s) {
  for (int i = 0; i < g_menuCount; ++i)
    if (g_menu[i].slot == s) return i;
  return -1;
}

void RemoveMenuEntry(int index) {
  for (int i = index; i + 1 < g_menuCount; ++i) g_menu[i] = g_menu[i + 1];
  --g_menuCount;
  for (int i = 0; i < g_menuCount; ++i) {
    if (g_menu[i].role == index) g_menu[i].role = kPlayer;
    else if (g_menu[i].role > index) --g_menu[i].role;
  }
  if (g_menuActive >= g_menuCount) g_menuActive = g_menuCount - 1;
}

// What entry `index` can be: a player, then the Nunchuk of each player it can complete (the opposite Joy-Con,
// nobody's Nunchuk yet).
int MenuOptions(int index, int* options) {
  const MenuEntry& e = g_menu[index];
  int count = 0;
  options[count++] = kPlayer;
  for (int j = 0; j < g_menuCount; ++j) {
    const MenuEntry& other = g_menu[j];
    if (j == index || other.role != kPlayer || e.side == 0 || other.side != 3 - e.side) continue;
    bool taken = false;
    for (int k = 0; k < g_menuCount; ++k) taken = taken || (k != index && g_menu[k].role == j);
    if (!taken) options[count++] = j;
  }
  return count;
}

void CycleMenuRole(int index, int direction) {
  MenuEntry& e = g_menu[index];
  int options[kMenuEntries + 1];
  const int count = MenuOptions(index, options);
  int at = 0;
  while (at < count && options[at] != e.role) ++at;
  if (at == count) at = 0;
  for (int tries = 0; tries < count; ++tries) {
    at = (at + direction + count) % count;
    if (options[at] != kPlayer || e.role == kPlayer || MenuPlayers() < static_cast<int>(kChannels)) break;
  }
  if (options[at] == kPlayer && e.role != kPlayer && MenuPlayers() >= static_cast<int>(kChannels)) return;  // four already
  if (e.role == kPlayer && options[at] != kPlayer) {
    for (int k = 0; k < g_menuCount; ++k)
      if (g_menu[k].role == index) g_menu[k].role = kPlayer;  // its Nunchuk becomes a player of its own
  }
  e.role = options[at];
}

int MenuButtonSet() {
  return g_menuActive >= 0 && g_menu[g_menuActive].kind == kWsportsLeftJoyCon ? kLeftSet : kRightSet;
}

int SpeedPercent(float degrees, float standard) { return static_cast<int>(std::lround(standard * 100.0f / degrees)); }

void AdjustSpeed(bool sideways, int direction) {
  float& degrees = sideways ? g_settings.pointerYaw : g_settings.pointerPitch;
  const float standard = sideways ? kDefaultYaw : kDefaultPitch;
  const int percent = std::clamp(SpeedPercent(degrees, standard) / 10 * 10 + direction * 10, 30, 300);
  degrees = standard * 100.0f / percent;
  SaveControlValue(sideways ? "pointer_yaw" : "pointer_pitch", degrees);
}

// The button just pressed becomes the focused Wii button. A Wii button that had it gets this one's old button.
void CaptureButton(u64 down) {
  const int set = MenuButtonSet(), row = g_menuCapture;
  const u64 mask = down & (~down + 1);  // one button
  const u64 old = g_buttons[set][row];
  for (int i = 0; i < kWiiButtonCount; ++i) {
    if (i == row || !(g_buttons[set][i] & mask)) continue;
    g_buttons[set][i] &= ~mask;
    if (g_buttons[set][i] == 0) g_buttons[set][i] = old;
  }
  g_buttons[set][row] = mask;
  g_menuCapture = -1;
  SaveButtons();
  std::fprintf(stderr, "[wiimote] menu: %s set, Wii %s is 0x%llx\n", kSetNames[set], kWiiButtons[row].name,
               static_cast<unsigned long long>(mask));
}

void ControlsInput(int direction, int vertical, bool action) {
  if (vertical) g_menuFocus = (g_menuFocus + vertical + kControlRows) % kControlRows;
  if (g_menuFocus == kRowSpeedX || g_menuFocus == kRowSpeedY) {
    if (direction) AdjustSpeed(g_menuFocus == kRowSpeedX, direction);
  } else if (g_menuFocus == kRowDefaults) {
    if (action) {
      const int set = MenuButtonSet();
      std::memcpy(g_buttons[set], kDefaultButtons[set], sizeof(g_buttons[set]));
      SaveButtons();
      if (g_settings.pointerYaw != kDefaultYaw) SaveControlValue("pointer_yaw", g_settings.pointerYaw = kDefaultYaw);
      if (g_settings.pointerPitch != kDefaultPitch) SaveControlValue("pointer_pitch", g_settings.pointerPitch = kDefaultPitch);
    }
  } else if (action) {
    g_menuCapture = g_menuFocus;
    g_menuCaptureUntil = armGetSystemTick() + armNsToTicks(5'000'000'000);
  }
}

// Handheld GPU, picked in the menu's Console tab (controls.cfg gpu_handheld 0 = the game's default, which perf_switch.cpp
// sets to 460.8 since 1.1, or 307, 384 or 460). These are Nintendo's
// own handheld performance configurations, set through apm as KartPadNX 0.6.0 does (KawaiiBunga, GPL-3):
// 0x00020003 is the default (CPU 1020, GPU 307.2, memory 1331.2 MHz), 0x00020004 the same with the GPU at 384,
// 0x92220008 with it at 460.8. Docked uses another configuration and is not touched. sys-clk, Horizon-OC and
// similar tools can still change the clocks on top.
constexpr u32 kApmHandheldDefault = 0x00020003u, kApmHandheld384 = 0x00020004u, kApmHandheld460 = 0x92220008u;
bool g_apmReady = false, g_apmChanged = false;
Result g_apmResult = 0;

void RestoreGpuProfile() {
  if (g_apmChanged) apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, kApmHandheldDefault);
}

void ApplyGpuProfile(const char* why) {
  if (!g_apmReady) {
    g_apmResult = apmInitialize();
    if (R_FAILED(g_apmResult)) {
      std::fprintf(stderr, "[clk] apm unavailable: rc=0x%x\n", g_apmResult);
      return;
    }
    g_apmReady = true;
  }
  const int mhz = g_settings.gpuHandheld;
  if (mhz != 307 && mhz != 384 && mhz != 460) return;  // the game's default: perf_switch.cpp's own profile
  const u32 config = mhz == 460 ? kApmHandheld460 : mhz == 384 ? kApmHandheld384 : kApmHandheldDefault;
  g_apmResult = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, config);
  if (R_SUCCEEDED(g_apmResult)) g_apmChanged = true;
  std::fprintf(stderr, "[clk] handheld profile 0x%08x (GPU %d, %s): rc=0x%x\n", config, mhz ? mhz : 307, why, g_apmResult);
}

// The clocks right now, read at most twice a second while the Console tab is open.
struct Clocks {
  u32 cpu = 0, gpu = 0, emc = 0, config = 0;
  bool handheld = true;
};
Clocks ReadClocks() {
  static Clocks last;
  static u64 when = 0;
  const u64 now = armGetSystemTick();
  if (when != 0 && armTicksToNs(now - when) < 500'000'000) return last;
  when = now;
  if (R_SUCCEEDED(clkrstInitialize())) {
    const auto mhz = [](PcvModuleId id) {
      ClkrstSession s;
      u32 hz = 0;
      if (R_SUCCEEDED(clkrstOpenSession(&s, id, 3))) {
        clkrstGetClockRate(&s, &hz);
        clkrstCloseSession(&s);
      }
      return hz / 1000000u;
    };
    last.cpu = mhz(PcvModuleId_CpuBus);
    last.gpu = mhz(PcvModuleId_GPU);
    last.emc = mhz(PcvModuleId_EMC);
    clkrstExit();
  }
  last.config = 0;
  if (g_apmReady) apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &last.config);
  last.handheld = appletGetOperationMode() == AppletOperationMode_Handheld;
  return last;
}

// CPU, picked in the same tab (controls.cfg cpu_mhz 0, 1224 or 1428): set through clkrst, checked once a second
// because the system puts its own rate back (a profile change, the boot boost ending, waking up). It is only
// raised: a tool that set it higher keeps its rate. Standard puts 1020 back if this set it.
ClkrstSession g_cpuSession;
bool g_cpuSessionOk = false, g_cpuSessionFailed = false;
u32 g_cpuSetHz = 0;  // the rate this set last, 0 none

void SetCpuHz(u32 hz, const char* why) {
  const Result rc = clkrstSetClockRate(&g_cpuSession, hz);
  u32 now = 0;
  clkrstGetClockRate(&g_cpuSession, &now);
  std::fprintf(stderr, "[clk] cpu %u MHz (%s): rc=0x%x, now %u MHz\n", hz / 1000000u, why, rc, now / 1000000u);
  g_cpuSetHz = hz == 1020000000u ? 0 : now;
}

void RestoreCpu() {
  if (g_cpuSessionOk && g_cpuSetHz != 0) clkrstSetClockRate(&g_cpuSession, 1020000000u);
}

void WatchClocks(u64 now) {
  static u64 last = 0;
  if (last != 0 && armTicksToNs(now - last) < 1'000'000'000) return;
  last = now;
  const int want = g_settings.cpuMhz;
  if ((want != 1224 && want != 1428 && g_cpuSetHz == 0) || g_cpuSessionFailed) return;
  if (!g_cpuSessionOk) {
    const Result rc = clkrstInitialize();
    if (R_FAILED(rc) || R_FAILED(clkrstOpenSession(&g_cpuSession, PcvModuleId_CpuBus, 3))) {
      std::fprintf(stderr, "[clk] cpu: clkrst unavailable (0x%x)\n", rc);
      g_cpuSessionFailed = true;
      return;
    }
    g_cpuSessionOk = true;
  }
  u32 hz = 0;
  if (R_FAILED(clkrstGetClockRate(&g_cpuSession, &hz))) return;
  if (want != 1224 && want != 1428) {
    if (hz == g_cpuSetHz) SetCpuHz(1020000000u, "standard again");
    g_cpuSetHz = 0;
    return;
  }
  const u32 target = static_cast<u32>(want) * 1000000u;
  if (hz + 1000000u < target || (g_cpuSetHz != 0 && hz == g_cpuSetHz && hz != target)) SetCpuHz(target, "menu choice");
}

void ConsoleInput(int direction, int vertical) {
  if (vertical) g_menuFocus = (g_menuFocus + vertical + 2) % 2;
  if (!direction) return;
  const bool cpu = g_menuFocus == 1;
  static const int kGpu[4] = {0, 307, 384, 460}, kCpu[3] = {0, 1224, 1428};
  const int* choices = cpu ? kCpu : kGpu;
  const int count = cpu ? 3 : 4;
  int& value = cpu ? g_settings.cpuMhz : g_settings.gpuHandheld;
  int at = 0;
  while (at < count && choices[at] != value) ++at;
  if (at == count) at = 0;
  value = choices[(at + direction + count) % count];
  SaveControlValue(cpu ? "cpu_mhz" : "gpu_handheld", static_cast<float>(value));
  if (cpu) WatchClocks(armGetSystemTick() + armNsToTicks(2'000'000'000));  // at once, not in a second
  else ApplyGpuProfile("menu");
}

void Row(WsportsMenuView& v, const char* label, const char* value, bool adjustable = false, bool action = false) {
  if (v.rowCount >= kWsportsMenuRows) return;
  WsportsMenuRow& r = v.rows[v.rowCount++];
  std::snprintf(r.label, sizeof(r.label), "%s", label);
  std::snprintf(r.value, sizeof(r.value), "%s", value);
  r.adjustable = adjustable;
  r.action = action;
}

void RebuildMenuView() {
  WsportsMenuView v;
  v.open = true;
  v.tab = g_menuTab;
  v.active = g_menuActive;
  v.count = g_menuCount;
  v.players = MenuPlayers();
  for (int i = 0; i < g_menuCount; ++i) {
    const MenuEntry& e = g_menu[i];
    WsportsMenuEntry& out = v.entries[i];
    out.kind = e.kind;
    out.body = e.body;
    out.buttons = e.buttons;
    out.role = e.role;
    out.player = e.role == kPlayer ? MenuPlayerNumber(i) : 0;
  }
  const bool left = g_menuActive >= 0 && g_menu[g_menuActive].kind == kWsportsLeftJoyCon;
  const char* play = left ? "-: play" : "+: play";
  const char* act = left ? "Stick click" : "A";
  if (g_menuTab == kWsportsTabPlayers) {
    std::snprintf(v.heading, sizeof(v.heading), "%s", "Press a button on each controller");
    std::snprintf(v.help, sizeof(v.help), "Left/Right: what it is    %s: remove    L/R: tabs    %s",
                  left ? "Down" : "X", v.players > 0 ? play : "+: play (needs a player)");
  } else if (g_menuTab == kWsportsTabControls) {
    const int set = MenuButtonSet();
    std::snprintf(v.heading, sizeof(v.heading), "%s",
                  set == kLeftSet ? "Buttons of a left Joy-Con" : "Buttons of a right Joy-Con, Pro Controller or the console");
    for (int i = 0; i < kWiiButtonCount; ++i) {
      char label[40];
      std::snprintf(label, sizeof(label), "Wii %s", kWiiButtons[i].name);
      Row(v, label, g_menuCapture == i ? "press a button..." : HidButtonName(g_buttons[set][i]), false, true);
    }
    char value[16];
    std::snprintf(value, sizeof(value), "%d %%", SpeedPercent(g_settings.pointerYaw, kDefaultYaw));
    Row(v, "Pointer speed, sideways", value, true);
    std::snprintf(value, sizeof(value), "%d %%", SpeedPercent(g_settings.pointerPitch, kDefaultPitch));
    Row(v, "Pointer speed, up and down", value, true);
    Row(v, "Back to the standard buttons", "", false, true);
    v.focus = g_menuFocus;
    v.capturing = g_menuCapture >= 0;
    if (v.capturing) std::snprintf(v.help, sizeof(v.help), "%s", "Press the new button on this controller");
    else std::snprintf(v.help, sizeof(v.help), "Up/Down: pick    %s: change    Left/Right: adjust    L/R: tabs    %s", act, play);
  } else if (g_menuTab == kWsportsTabConsole) {
    const Clocks c = ReadClocks();
    std::snprintf(v.heading, sizeof(v.heading), "%s", "Console speed");
    const int mhz = g_settings.gpuHandheld;
    Row(v, "Handheld GPU", mhz == 460 ? "460 MHz" : mhz == 384 ? "384 MHz" : mhz == 307 ? "307 MHz" : "Game default", true);
    const int cpu = g_settings.cpuMhz;
    Row(v, "CPU", cpu == 1428 ? "1428 MHz" : cpu == 1224 ? "1224 MHz" : "Standard (1020 MHz)", true);
    char value[40];
    Row(v, "Playing", c.handheld ? "handheld" : "docked (not changed)");
    std::snprintf(value, sizeof(value), "%u MHz", c.cpu);
    Row(v, "CPU now", c.cpu ? value : "unknown");
    std::snprintf(value, sizeof(value), "%u MHz", c.gpu);
    Row(v, "GPU now", c.gpu ? value : "unknown");
    std::snprintf(value, sizeof(value), "%u MHz", c.emc);
    Row(v, "Memory now", c.emc ? value : "unknown");
    if (R_FAILED(g_apmResult)) {
      std::snprintf(value, sizeof(value), "refused (0x%x)", g_apmResult);
      Row(v, "Last change", value);
    }
    Row(v, "The GPU choices are retail speeds.", "");
    Row(v, "A faster CPU uses more battery.", "");
    Row(v, "sys-clk or Horizon-OC can override it.", "");
    v.focus = g_menuFocus;
    std::snprintf(v.help, sizeof(v.help), "Up/Down: pick    Left/Right: change    L/R: tabs    %s", play);
  } else {
    char installed[32], newest[32], notes[160];
    const int state = WsportsUpdateInfo(installed, newest, notes, sizeof(notes));
    std::snprintf(v.heading, sizeof(v.heading), "%s", "Updates");
    Row(v, "Installed", installed[0] ? installed : "unknown");
    const char* status = state == kWsportsUpdateChecking ? "checking..."
                         : state == kWsportsUpdateFailed ? "no connection"
                         : newest[0]                     ? newest
                                                         : "not checked yet";
    Row(v, "Newest", status);
    unsigned a[3] = {0}, b[3] = {0};
    std::sscanf(newest, "%u.%u.%u", &a[0], &a[1], &a[2]);
    std::sscanf(installed, "%u.%u.%u", &b[0], &b[1], &b[2]);
    bool newer = false;
    for (int i = 0; i < 3 && newest[0] && installed[0]; ++i)
      if (a[i] != b[i]) {
        newer = a[i] > b[i];
        break;
      }
    if (state == kWsportsUpdateDone)
      Row(v, newer ? "A new version is out" : "Up to date", newer ? "build it again with the installer" : "");
    // What's new, a row a line, broken between words.
    for (const char* rest = notes; *rest && v.rowCount < kWsportsMenuRows - 1;) {
      size_t take = std::strlen(rest);
      if (take > 39) {
        take = 39;
        while (take > 0 && rest[take] != ' ') --take;
        if (take == 0) take = 39;
      }
      char part[40];
      std::snprintf(part, sizeof(part), "%.*s", static_cast<int>(take), rest);
      Row(v, rest == notes ? "What's new" : "", part);
      rest += take;
      while (*rest == ' ') ++rest;
    }
    Row(v, "Check for updates", "", false, true);
    v.focus = v.rowCount - 1;
    std::snprintf(v.help, sizeof(v.help), "%s: check now    L/R: tabs    %s", act, play);
  }
  mutexLock(&g_menuLock);
  g_menuView = v;
  mutexUnlock(&g_menuLock);
}

// The list the menu applied last, so opening it again starts from it instead of from nothing.
struct KeptEntry {
  HidNpadIdType npad;
  int side, role, kind;
  uint32_t body, buttons;
};
KeptEntry g_kept[kMenuEntries];
int g_keptCount = 0;

Slot* SlotOf(HidNpadIdType npad) {
  for (Slot& s : g_slots)
    if (s.npad == npad) return &s;
  return nullptr;
}

// After the split each Joy-Con of a pair is on its own npad again: the kept side where the pair was, the
// other where the split sent it.
void RestoreKeptEntries() {
  int map[kMenuEntries];
  for (int i = 0; i < g_keptCount; ++i) {
    const KeptEntry& k = g_kept[i];
    map[i] = -1;
    // On a merge, both halves move to the remote's npad. SplitJoyCons
    // then keeps one there and returns the destination of the other.
    HidNpadIdType npad = k.role >= 0 ? g_kept[k.role].npad : k.npad;
    const int ch = static_cast<int>(npad) - static_cast<int>(HidNpadIdType_No1);
    const bool paired = k.role >= 0 || [&] {
      for (int j = 0; j < g_keptCount; ++j)
        if (g_kept[j].role == i) return true;
      return false;
    }();
    if (paired && ch >= 0 && ch < static_cast<int>(kChannels)) {
      const int keptSide = g_splitKept[ch] == HidNpadJoyDeviceType_Right ? 2 : 1;
      if (k.side != keptSide) npad = g_splitDest[ch];
    }
    Slot* s = SlotOf(npad);
    if (!s || g_menuCount >= kMenuEntries) continue;
    MenuEntry& e = g_menu[g_menuCount];
    e = MenuEntry{};
    e.slot = s;
    e.side = k.side;
    e.kind = k.kind;
    e.body = k.body;
    e.buttons = k.buttons;
    map[i] = g_menuCount++;
  }
  // The Nunchuk can precede the remote in the list.
  for (int i = 0; i < g_keptCount; ++i) {
    const int player = g_kept[i].role;
    if (map[i] >= 0) g_menu[map[i]].role = player >= 0 && map[player] >= 0 ? map[player] : kPlayer;
  }
  std::fprintf(stderr, "[wiimote] menu: %d of %d controllers kept from last time\n", g_menuCount, g_keptCount);
}

// The players as they are now, pairs as two entries, before the menu takes the pairs apart.
void KeepPlayers() {
  g_keptCount = 0;
  for (const Channel& c : g_channels) {
    if (!c.claimed || !c.hasRemote || g_keptCount + 2 > kMenuEntries) continue;
    MenuEntry e;
    e.slot = SlotOf(c.npad);
    if (e.slot == nullptr) continue;
    const bool joyCon = c.style & (HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight);
    const int player = g_keptCount;
    for (int half = 0; half < (c.hasNunchuk ? 2 : 1); ++half) {
      e.side = joyCon ? (c.remoteIsLeft != (half == 1) ? 1 : 2) : 0;
      e.kind = MenuKind(*e.slot, e.side);
      e.body = e.buttons = 0;
      ReadColours(e);
      g_kept[g_keptCount++] = KeptEntry{c.npad, e.side, half == 1 ? player : kPlayer, e.kind, e.body, e.buttons};
    }
  }
}

void OpenPlayerMenu() {
  if (g_menuOpen) return;
  KeepPlayers();
  SplitJoyCons();
  for (Slot& s : g_slots) {
    s.taken = false;
    s.ignored = false;
    s.railStart = 0;
  }
  for (Channel& c : g_channels) c.claimed = false;
  ++g_assignment;
  Settle();
  g_menuCount = 0;
  g_menuActive = -1;
  g_menuTab = kWsportsTabPlayers;
  g_menuFocus = 0;
  g_menuCapture = -1;
  for (bool& removed : g_menuRemoved) removed = false;
  RestoreKeptEntries();
  g_autoMenuUntil = 0;
  RebuildMenuView();
  g_menuOpen = true;
  std::fprintf(stderr, "[wiimote] player menu opened (%d controllers)\n", CountControllers());
}

void ApplyPlayerMenu() {
  // Pairs first: the Nunchuk half moves onto its player's npad.
  for (int i = 0; i < g_menuCount; ++i) {
    const MenuEntry& e = g_menu[i];
    if (e.role < 0) continue;
    Slot& remote = *g_menu[e.role].slot;
    Slot& half = *e.slot;
    const Result rc = MergeJoyCons(remote.npad, half.npad);
    std::fprintf(stderr, "[wiimote] menu: npad %d is the Nunchuk of npad %d: rc=0x%x\n", static_cast<int>(half.npad),
                 static_cast<int>(remote.npad), rc);
  }
  for (size_t i = 0; i < kSlotCount; ++i) {
    g_slots[i].taken = false;
    g_slots[i].ignored = g_menuRemoved[i];  // taken off the list: pressing a button later does not join
  }
  g_players.Clear();
  g_players.mergeFailures = 0;
  for (int i = 0; i < g_menuCount; ++i) {
    const MenuEntry& e = g_menu[i];
    if (e.role != kPlayer) continue;
    bool pair = false;
    for (int k = 0; k < g_menuCount; ++k) pair = pair || g_menu[k].role == i;
    const int chan = g_players.Join(PlaceOf(e.slot->npad), pair ? players::kPair : e.side == 1 ? players::kLeft : e.side == 2 ? players::kRight : players::kWhole);
    if (chan >= 0) g_channels[chan].remoteSide = e.side;
  }
  g_players.Learn();
  SavePairing();
  for (Channel& c : g_channels) c.claimed = false;
  SyncChannels();
  Settle();
  ++g_assignment;
  g_menuOpen = false;
  mutexLock(&g_menuLock);
  g_menuView.open = false;
  mutexUnlock(&g_menuLock);
  SetToast(kChannels, "Hold + for 1.5 s: players menu");
  std::fprintf(stderr, "[wiimote] player menu closed: %d player(s)\n", MenuPlayers());
}

void MenuStep() {
  const u64 now = armGetSystemTick();
  if (g_menuLastStep != 0 && armTicksToNs(now - g_menuLastStep) < 8'000'000) return;  // once a frame
  g_menuLastStep = now;
  for (Slot& s : g_slots) {
    if (!s.ready) {
      padInitialize(&s.pad, s.npad);
      s.ready = true;
    }
    padUpdate(&s.pad);
  }
  if (now < g_settleUntil) return;  // Joy-Cons are still being split
  bool confirm = false;
  for (int i = 0; i < g_menuCount;) {
    if (padIsConnected(&g_menu[i].slot->pad)) {
      ++i;
      continue;
    }
    if (i == g_menuActive) g_menuCapture = -1;
    RemoveMenuEntry(i);
  }
  if (g_menuCapture >= 0 && now > g_menuCaptureUntil) g_menuCapture = -1;
  constexpr u64 kConfirm = HidNpadButton_Plus | HidNpadButton_Minus;
  constexpr u64 kLeft = HidNpadButton_Left | HidNpadButton_StickLLeft | HidNpadButton_StickRLeft;
  constexpr u64 kRight = HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_StickRRight;
  constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp | HidNpadButton_StickRUp;
  constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown | HidNpadButton_StickRDown;
  constexpr u64 kAction = HidNpadButton_A | HidNpadButton_StickL | HidNpadButton_StickR;
  constexpr u64 kPrevTab = HidNpadButton_L | HidNpadButton_ZL, kNextTab = HidNpadButton_R | HidNpadButton_ZR;
  for (size_t si = 0; si < kSlotCount; ++si) {
    Slot& s = g_slots[si];
    if (!padIsConnected(&s.pad)) continue;
    const u64 down = padGetButtonsDown(&s.pad);
    if (!down) continue;
    const int index = MenuIndexOf(&s);
    if (index < 0) {
      if (!(down & ~(kStickMoves | kConfirm)) || g_menuCount >= kMenuEntries) continue;
      MenuEntry& e = g_menu[g_menuCount];
      e = MenuEntry{};
      e.slot = &s;
      e.side = LoneSide(s.pad);
      e.kind = MenuKind(s, e.side);
      e.role = kPlayer;
      ReadColours(e);
      if (MenuPlayers() >= static_cast<int>(kChannels)) {  // four players: it can only be a Nunchuk
        int options[kMenuEntries + 1];
        ++g_menuCount;
        if (MenuOptions(g_menuCount - 1, options) < 2) {
          --g_menuCount;
          continue;
        }
        e.role = options[1];
      } else {
        ++g_menuCount;
        int options[kMenuEntries + 1];
        if (g_players.pairUp && MenuOptions(g_menuCount - 1, options) > 1) g_menu[g_menuCount - 1].role = options[1];
      }
      g_menuActive = g_menuCount - 1;
      g_menuRemoved[si] = false;
      std::fprintf(stderr, "[wiimote] menu: npad %d listed (%s, colour 0x%08x)\n", static_cast<int>(s.npad), MenuName(e), e.body);
      continue;
    }
    if (g_menuCapture >= 0) {  // only the controller being set up, and any button it has
      if (index == g_menuActive && (down & ~kStickMoves)) CaptureButton(down & ~kStickMoves);
      continue;
    }
    g_menuActive = index;
    if (down & kConfirm) {
      confirm = true;
      continue;
    }
    if (down & (kPrevTab | kNextTab)) {
      g_menuTab = (g_menuTab + ((down & kNextTab) ? 1 : kWsportsTabCount - 1)) % kWsportsTabCount;
      g_menuFocus = 0;
      continue;
    }
    const int direction = (down & kRight) ? 1 : (down & kLeft) ? -1 : 0;
    const int vertical = (down & kDown) ? 1 : (down & kUp) ? -1 : 0;
    const bool action = down & kAction;
    if (g_menuTab == kWsportsTabPlayers) {
      const bool left = g_menu[index].kind == kWsportsLeftJoyCon;
      if ((down & HidNpadButton_X) || (left && (down & HidNpadButton_Down))) {
        std::fprintf(stderr, "[wiimote] menu: npad %d taken off the list\n", static_cast<int>(s.npad));
        g_menuRemoved[si] = true;
        RemoveMenuEntry(index);
      } else if (direction) {
        CycleMenuRole(index, direction);
      }
    } else if (g_menuTab == kWsportsTabControls) {
      ControlsInput(direction, vertical, action);
    } else if (g_menuTab == kWsportsTabConsole) {
      ConsoleInput(direction, vertical);
    } else if (action) {
      WsportsUpdateCheck();
    }
  }
  if (confirm && MenuPlayers() > 0) {
    ApplyPlayerMenu();
    return;
  }
  RebuildMenuView();
}

// At start the controllers may not be reported yet, so the count is looked at for a few seconds.
void WatchAutoMenu(u64 now) {
  if (g_autoMenuUntil == 0 || g_menuOpen) return;
  if (now >= g_autoMenuUntil) {
    g_autoMenuUntil = 0;
    return;
  }
  if (g_autoMenuChecked != 0 && armTicksToNs(now - g_autoMenuChecked) < 250'000'000) return;
  g_autoMenuChecked = now;
  if (g_settings.startMenu && CountControllers() >= 2) OpenPlayerMenu();
}

// Assigning controllers is a stick pressed together with + or - for 1.5 s, on whatever controller the
// player holds (each Joy-Con has one of the two). A stick alone switched grips by accident in run61:
// gripping a Joy-Con hard clicks its stick.
//
// Shorter: hold the button that gives the game + (its pause) for 1.5 s. A stick click after + opened it before,
// but a stick click also recentres the pointer.
void WatchPauseShortcut(Channel& c, u64 held, u64 now) {
  const u64 down = held & ~c.prevHeld;
  c.prevHeld = held;
  constexpr u64 kSticks = HidNpadButton_StickL | HidNpadButton_StickR;
  const u64 plus = g_buttons[c.remoteIsLeft ? kLeftSet : kRightSet][4];  // kWiiButtons[4] is +
  if (!(held & plus) || (held & kSticks)) {  // a stick with it is the older shortcut, watched below
    c.menuHintUntil = 0;
    return;
  }
  if (down & plus) {
    c.menuHintUntil = now + armNsToTicks(1'500'000'000);
    SetToast(kChannels, "Keep holding + for the players menu");
    return;
  }
  if (c.menuHintUntil != 0 && now >= c.menuHintUntil) {
    c.menuHintUntil = 0;
    std::fprintf(stderr, "[wiimote] players menu from holding + on npad %d\n", static_cast<int>(c.npad));
    OpenPlayerMenu();
  }
}

void WatchSelectorButton(Channel& c, u64 held, u64 now) {
  WatchPauseShortcut(c, held, now);
  if (!(held & (HidNpadButton_StickL | HidNpadButton_StickR)) || !(held & (HidNpadButton_Plus | HidNpadButton_Minus))) {
    c.stickPressStart = 0;
    c.stickPressUsed = false;
    return;
  }
  if (c.stickPressStart == 0) c.stickPressStart = now;
  if (!c.stickPressUsed && armTicksToNs(now - c.stickPressStart) >= 1'500'000'000) {
    c.stickPressUsed = true;
    std::fprintf(stderr, "[wiimote] grip shortcut on npad %d: held 0x%llx\n", static_cast<int>(c.npad),
                 static_cast<unsigned long long>(held));
    OpenPlayerMenu();
  }
}

// What the sport's controller check asks for (NoteExtensionCheck_HLE): 0 nothing on the MotionPlus,
// 1 the Nunchuk, 2 either. With one Joy-Con a needed Nunchuk is emulated, or the sport would not start.
std::atomic<uint32_t> g_extensionNeed{0};
bool NunchukShown(const Channel& c) {
  const uint32_t need = g_extensionNeed.load(std::memory_order_relaxed);
  return need == 1 || (need == 2 && c.hasNunchuk);
}

uint32_t MapButtons(const Channel& c, u64 held) {
  uint32_t out = 0;
  const auto map = [&](u64 mask, uint32_t button) {
    if (held & mask) out |= button;
  };
  // The players menu's Controls tab sets these (g_buttons, buttons.cfg).
  const u64* buttons = g_buttons[c.remoteIsLeft ? kLeftSet : kRightSet];
  for (int i = 0; i < kWiiButtonCount; ++i) map(buttons[i], kWiiButtons[i].bit);
  if (!c.remoteIsLeft) {
    if (c.style & (HidNpadStyleTag_NpadFullKey | HidNpadStyleTag_NpadHandheld | HidNpadStyleTag_NpadJoyDual)) {
      map(HidNpadButton_Up, kBtnUp);
      map(HidNpadButton_Down, kBtnDown);
      map(HidNpadButton_Left, kBtnLeft);
      map(HidNpadButton_Right, kBtnRight);
    }
  }
  if (NunchukShown(c) && !c.hasNunchuk) {  // the Nunchuk is emulated on the same Joy-Con
    map(c.remoteIsLeft ? HidNpadButton_L : HidNpadButton_R, kBtnZ);
    map(HidNpadButton_AnySR, kBtnC);
  }
  // Without a D-pad on this Joy-Con the stick drives the remote's.
  const bool nunchuk = NunchukShown(c) && c.hasNunchuk;
  if (held & (HidNpadButton_StickLUp | HidNpadButton_StickRUp)) out |= (nunchuk ? 0 : kBtnUp);
  if (held & (HidNpadButton_StickLDown | HidNpadButton_StickRDown)) out |= (nunchuk ? 0 : kBtnDown);
  if (held & (HidNpadButton_StickLLeft | HidNpadButton_StickRLeft)) out |= (nunchuk ? 0 : kBtnLeft);
  if (held & (HidNpadButton_StickLRight | HidNpadButton_StickRRight)) out |= (nunchuk ? 0 : kBtnRight);
  return out;
}

void PushSample(Channel& c, const Sample& s) {
  c.made[c.madeCount++ % c.made.size()] = s;
  c.last = s;
}

// Autopilot: sdmc:/switch/wiisportsresort/wsports_script.txt plays a Wii Remote with a Nunchuk on channel 0.
// Each line is "seconds x y buttons", buttons in hex, held until the next line; bit 16 is a punch.
// The clock stops while the game loads, so a script timed anywhere works on a slower machine, and the
// reads go through the normal status path with several samples a frame, as real Joy-Cons do.
// A sdmc:/switch/wiisportsresort/wsports_motion.bin (recorded with record_motion 1) replaces the synthetic punch.
struct ScriptStep { float time, x, y; uint32_t buttons; };
ScriptStep g_script[1024];
uint32_t g_scriptLength = 0, g_scriptIndex = 0;
float g_scriptClock = 0;
u64 g_scriptTick = 0, g_punchStart = 0;
bool g_scriptDone = false;

struct MotionFrame { Vec acc, nunchuk; };
std::vector<MotionFrame> g_motion;
size_t g_motionCursor = 0;
std::FILE* g_motionOut = nullptr;

void FilterSample(Channel& c, uint32_t chan, Sample& s);

void LoadScript() {
  std::FILE* f = std::fopen("sdmc:/switch/wiisportsresort/wsports_script.txt", "r");
  if (!f) return;
  ScriptStep s{};
  while (g_scriptLength < 1024 && std::fscanf(f, "%f %f %f %x", &s.time, &s.x, &s.y, &s.buttons) == 4)
    g_script[g_scriptLength++] = s;
  std::fclose(f);
  std::fprintf(stderr, "[auto] script: %u steps\n", g_scriptLength);
  if (std::FILE* m = std::fopen("sdmc:/switch/wiisportsresort/wsports_motion.bin", "rb")) {
    MotionFrame frame;
    while (std::fread(&frame, sizeof(frame), 1, m) == 1) g_motion.push_back(frame);
    std::fclose(m);
    std::fprintf(stderr, "[auto] motion: %zu samples\n", g_motion.size());
  }
}

void RecordSample(const Sample& s) {
  if (!g_settings.recordMotion) return;
  if (!g_motionOut) g_motionOut = std::fopen("sdmc:/switch/wiisportsresort/wsports_motion.bin", "wb");
  if (!g_motionOut) return;
  const MotionFrame frame{s.acc, s.nunchukAcc};
  std::fwrite(&frame, sizeof(frame), 1, g_motionOut);
  std::fflush(g_motionOut);
}

void StepScript(Channel& c, u64 now) {
  c.hasRemote = c.hasNunchuk = true;
  const float dt = g_scriptTick ? std::min(armTicksToNs(now - g_scriptTick) / 1e9f, 0.1f) : 0.0f;
  g_scriptTick = now;
  if (WsportsMsSinceXfbPresent() < 500 && WsportsMsSinceDiscLoad() > 800) g_scriptClock += dt;
  while (g_scriptIndex + 1 < g_scriptLength && g_script[g_scriptIndex + 1].time <= g_scriptClock) {
    ++g_scriptIndex;
    if (g_script[g_scriptIndex].buttons != 0) {
      std::fprintf(stderr, "[auto] t=%.1f step %u buttons %x\n", g_scriptClock, g_scriptIndex, g_script[g_scriptIndex].buttons);
    }
  }
  if (!g_scriptDone && g_scriptIndex + 1 == g_scriptLength) {
    g_scriptDone = true;
    std::fprintf(stderr, "[auto] script finished at t=%.1f\n", g_scriptClock);
  }
  const ScriptStep& step = g_script[g_scriptIndex];
  c.hold = step.buttons & 0xFFFF;
  c.posX = step.x;
  c.posY = step.y;
  c.stickX = c.stickY = 0;
  const bool punching = step.buttons & 0x10000;
  if (!punching) g_punchStart = 0;
  else if (g_punchStart == 0) g_punchStart = now;
  std::array<Sample, 4> batch{};
  for (uint32_t i = 0; i < batch.size(); ++i) {
    Sample& s = batch[i];
    s.posX = c.posX;
    s.posY = c.posY;
    s.acc = {0, -1, 0};
    s.nunchukAcc = {0, -1, 0};
    if (!punching) continue;
    if (!g_motion.empty()) {
      const MotionFrame& frame = g_motion[g_motionCursor++ % g_motion.size()];
      s.acc = frame.acc;
      s.nunchukAcc = frame.nunchuk;
      continue;
    }
    const float elapsed = armTicksToNs(now - g_punchStart) / 1e9f - i * 0.005f;
    const float thrust = 3.0f * std::sin(std::fmod(std::max(elapsed, 0.0f), 0.3f) / 0.3f * 6.2832f);
    s.acc.z = thrust;
    s.nunchukAcc.z = -thrust;
  }
  for (size_t i = batch.size(); i-- > 0;) {
    FilterSample(c, 0, batch[i]);
    PushSample(c, batch[i]);
  }
}

// ------------------------------------------------------------------------------------------ MotionPlus
void WriteFloat(uint32_t a, float v);
float ReadFloat(uint32_t a);
void WriteVec(uint32_t a, Vec v);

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

// Run the game's KPAD routine once per HID report to retain its mode,
// calibration callbacks, resets and integrated angle conventions. The native
// tracker owns rate and direction. The pointer is never a second sensor.
constexpr uint32_t kMplsRate = 0x08, kMplsDirState = 0x20, kMplsLearnZero = 0xC6, kMplsLearnRadius = 0xD4, kMplsZero = 0x178;

bool ProcessMotionPlus(uint32_t chan, Channel& c, Sample& s, uint32_t hold, bool nunchuk, bool recentre) {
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
  std::array<float, 9> current;
  for (int i = 0; i < 9; ++i) current[i] = ReadFloat(work + kMplsDirState + i * 4);
  const bool asked = c.pressedAt != 0 && armTicksToNs(armGetSystemTick() - c.pressedAt) < 500'000'000;
  c.pose.ObserveReset(current, c.pointer.chosen ? &c.pointer.heading : nullptr, asked);

  // Match the tracker's midpoint integral. Fold very fast rates into the
  // solver's range and compensate time. No Euler substeps are necessary
  // because we publish the quaternion's orthogonal basis directly.
  Sample part = s;
  part.gyro = ToWiiGyro((c.tracker.last + c.tracker.rate) * 0.5f);
  const float most = std::max({std::fabs(part.gyro.x), std::fabs(part.gyro.y), std::fabs(part.gyro.z)});
  const float fold = most > 26.0f ? 2.0f : 1.0f;
  part.gyro = {part.gyro.x / fold, part.gyro.y / fold, part.gyro.z / fold};
  // Keep the virtual IR ray out of both input structures to the solver.
  part.posX = part.posY = 5;
  WriteRaw(scratch, part, hold, true, nunchuk);
  Zero(status, kStatusSize);
  WriteVec(status + kAcc, s.gravity);
  Memory::Write32(work + kMplsRingA, scratch);
  Memory::Write32(work + kMplsRingB, scratch);
  Memory::Write32(work + kMplsRingCount, 0);
  for (uint32_t i = 0; i < 3; ++i) Memory::Write32(work + kMplsZero + i * 4, 0);
  ctx->gpr[1] = stack - 0x500;
  ctx->gpr[3] = chan;
  ctx->gpr[4] = out;
  ctx->gpr[5] = 2;
  ctx->gpr[6] = 1;
  ctx->gpr[7] = status;
  ctx->fpr[1].d = s.dt * fold;
  func_800D02B0(ctx);
  for (int i = 0; i < 3; ++i) Memory::Write32(work + kMplsRingA + i * 4, saved[i]);
  Memory::Write8(work + kMplsLearnZero, learn);
  Memory::Write32(work + kMplsLearnRadius, radius);
  const float before = c.pose.offset;
  const float* tv = c.pointer.placed ? &c.pointer.heading : nullptr;  // where its centre is, not where it points
  const auto& d = c.pose.Update(c.shown, recentre, !c.pose.active && g_settings.autoCentre, tv);
  c.turnedBy += heading::Wrap(c.pose.offset - before);
  heading::Whole(d.data(), c.lastHeading);
  WriteVec(work + kMplsRate, KpadRate(s.gyro));
  std::memcpy(s.mpls + 6, d.data(), sizeof(float) * 9);
  for (uint32_t i = 0; i < 9; ++i) Memory::Write32(work + kMplsDirState + i * 4, s.mpls[6 + i]);
  for (uint32_t i = 0; i < 3; ++i) {
    s.mpls[i] = Memory::Read32(work + kMplsRate + i * 4);
    s.mpls[3 + i] = Memory::Read32(out + (3 + i) * 4);
  }
  s.mplsValid = true;
  return true;
}

// KPAD's acceleration filter. KPADSetAccParam still runs as the game's own code and leaves its values here.
void FilterSample(Channel& c, uint32_t chan, Sample& s) {
  const uint32_t state = kKpadStateBase + chan * kKpadStateStride;
  float radius = ReadFloat(state + 0x108), sensitivity = ReadFloat(state + 0x10C);
  if (!(sensitivity > 0.0f && sensitivity <= 1.0f && radius >= 0.0f)) radius = 0.0f, sensitivity = 1.0f;
  kpad::Step(c.motion, {s.acc.x, s.acc.y, s.acc.z}, {s.nunchukAcc.x, s.nunchukAcc.y, s.nunchukAcc.z}, radius, sensitivity);
  s.motion = c.motion;
}

// For a read without a new report, and while a menu has the controller: then it stays as the game last saw it.
Sample HeldSample(Channel& c, uint32_t chan) {
  Sample s = c.paused ? c.samples[0] : c.last;  // the solver's last angles and directions
  s.gyro = {};
  // And no rate, or a sport that integrates it keeps turning. Paddle and sword take the direction from the samples
  // (resort_hands.h) and the strength of a hit from the rate: there a late radio packet, in one frame of fifty, was a hand that
  // stood still in the middle of its swing. A hand goes on for a frame or two.
  const u64 now = armGetSystemTick();
  const bool goesOn = c.useB > 0 && !c.paused && c.handUsedAt != 0 && armTicksToNs(now - c.handUsedAt) < 200'000'000 && armTicksToNs(now - c.reportedAt) < 40'000'000;
  for (int i = 0; i < 3 && !goesOn; ++i) s.mpls[i] = 0;
  // A second reader or a late radio packet must not run either fist
  // through the filter twice, nor repeat the last impact's speed.
  s.motion.accSpeed = s.motion.nunchukSpeed = 0;
  return s;
}

// Does the game get this sensor turned by half a turn (RightJoyConFrame)?
bool Turned(const Channel& c, int which) {
  const bool left = which == 0 ? c.remoteIsLeft : c.hasNunchuk && !c.remoteIsLeft;
  return left && g_settings.leftTurn;
}
// Between the game's thread and the notes on each Joy-Con's calibration (joycon_memory.h). Nothing here waits.
void Remember(uint32_t chan, Channel& c) {
  constexpr u32 kJoyCon = HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight;
  for (int which = 0; which < 2; ++which) {
    engine::Tracker& t = which == 0 ? c.tracker : c.otherHand;
    const bool there = which == 0 ? c.hasRemote : c.hasNunchuk, left = which == 0 ? c.remoteIsLeft : !c.remoteIsLeft;
    if (c.tellKnown[which]) {
      const int side = !there ? -1 : c.style & kJoyCon ? (left ? 0 : 1) : c.style & HidNpadStyleTag_NpadFullKey ? 2 : -1;
      if (g_known.Attached(chan, which, c.npad, side) && g_knownB.Attached(chan, which, c.npad, side))
        c.tellKnown[which] = false, c.toldAt[which] = 0, c.toldRest[which] = 0;
      continue;
    }
    if (!there) continue;
    if (g_known.Take(chan, which, Turned(c, which), engine::kLoose, t.a)) Note(chan, recorder::kKnown, static_cast<float>(which));
    static fusion::Tracker note;  // B's constants, as the notes take and give them
    if (t.seconds > c.toldAt[which] + 20.0f || t.a.measured != c.toldRest[which]) {
      note = {};
      if (t.b.Proven()) note.filter.level = t.b.level;
      if (g_known.Learnt(chan, which, Turned(c, which), engine::kLoose, t.a) && g_knownB.Learnt(chan, which, Turned(c, which), engine::kStandard, note))
        c.toldAt[which] = t.seconds, c.toldRest[which] = t.a.measured;
    } else if ((c.batch + chan) % 32 == 0) {
      note = {};
      if (g_knownB.Take(chan, which, Turned(c, which), engine::kStandard, note)) {
        t.b.Remember(note.filter.level);
        Note(chan, recorder::kKnown, static_cast<float>(which + 2));
      }
    }
  }
}

// How one of the two sees this channel, for the recorder (motion_recorder.h).
uint8_t Who(uint32_t chan, const Channel& c) { return static_cast<uint8_t>(chan | (c.useB ? 8 : 0) | (c.paused ? 64 : 0)); }
void RecordReport(uint32_t chan, const Channel& c, const Report& r, bool nunchuk) {
  if (!recorder::g_on) return;
  const HidSixAxisSensorState& s = r.state;
  const bool zero = s.angular_velocity.x == 0 && s.angular_velocity.y == 0 && s.angular_velocity.z == 0;
  const uint8_t who = Who(chan, c) | (nunchuk ? 4 : 0) | (zero ? 16 : 0) | (r.dt > 0.0075f ? 32 : 0);
  const recorder::Triple gyro = recorder::Pack({s.angular_velocity.x, s.angular_velocity.y, s.angular_velocity.z}, 360.0f * 16);
  const recorder::Triple acc = recorder::Pack({s.acceleration.x, s.acceleration.y, s.acceleration.z}, 4096);
  const uint16_t number = static_cast<uint16_t>(s.sampling_number), dt = static_cast<uint16_t>(r.dt * 10000 + 0.5f);
  if (nunchuk) {
    recorder::NunchukRecord n;
    n.who = who, n.number = number, n.dt = dt, n.gyro = gyro, n.acc = acc;
    return recorder::Add(n);
  }
  recorder::SampleRecord n;
  n.who = who, n.number = number, n.dt = dt, n.gyro = gyro, n.acc = acc;
  float m[9];
  for (int i = 0; i < 9; ++i) m[i] = s.direction.direction[i / 3][i % 3];
  n.system = recorder::Pack(recorder::FromRows(m));
  n.a = recorder::Pack(c.tracker.a.Attitude());
  n.b = recorder::Pack(c.tracker.b.Attitude());
  recorder::Add(n);
}
void RecordState(uint32_t chan, Channel& c, u64 now) {
  if (!recorder::g_on || (c.stateAt != 0 && armTicksToNs(now - c.stateAt) < 500'000'000)) return;
  c.stateAt = now;
  const engine::Tracker& t = c.tracker;
  recorder::StateRecord n;
  bool rest = false;
  n.who = Who(chan, c), n.ms = Milliseconds(), n.consoleMode = static_cast<uint8_t>(ConsoleMode(c));
  n.atRest = R_SUCCEEDED(hidIsSixAxisSensorAtRest(c.remote, &rest)) && rest;
  n.measured = static_cast<uint16_t>(t.a.measured);
  const auto put = [](float* to, fusion::V3 v) { to[0] = v.x, to[1] = v.y, to[2] = v.z; };
  put(n.biasA, t.a.filter.bias), n.biasDoubtA = t.a.filter.BiasDoubt();
  put(n.zeroA, t.a.filter.level.offset), n.doubtA = t.a.filter.level.doubt;
  put(n.zeroB, t.b.level.offset), n.doubtB = t.b.level.doubt;
  put(n.gainB, t.b.level.Gain());
  n.leanB = t.b.lean;
  n.lost = static_cast<uint32_t>(g_rings[chan][0].lost), n.dropped = recorder::g_ring.dropped, n.slowReads = c.slowReads;
  recorder::Add(n);
}

// Every report since the last call becomes a sample at once, whoever asked.
void TakeMotion(uint32_t chan, Channel& c, uint8_t mode) {
  const u64 start = armGetSystemTick();
  Remember(chan, c);
  pointing::SampleAge age;
  const size_t got = c.hasRemote ? TakeReports(chan, 0, c.lastSampling, c.reports, &age) : 0;
  const size_t gotNunchuk = c.hasNunchuk ? TakeReports(chan, 1, c.seenNunchuk, c.nunchukReports) : 0;
  const std::vector<Report>&states = c.reports, &nunchuk = c.nunchukReports;
  const bool shown = NunchukShown(c);
  const bool anyGrip = c.style & (HidNpadStyleTag_NpadHandheld | HidNpadStyleTag_NpadFullKey);
  constexpr float kRadians = kTau / 360.0f;
  // The newest sample is up to 15 ms old, another age every frame: what is shown is brought to the moment of the read.
  const float behind = age.Age(Now());
  for (size_t i = gotNunchuk; i-- > 0;) {
    const HidSixAxisSensorState& other = nunchuk[i].state;
    const HidVector turn = RightJoyConFrame(other.angular_velocity, !c.remoteIsLeft), acc = RightJoyConFrame(other.acceleration, !c.remoteIsLeft);
    c.otherHand.Update({turn.x * kTau, turn.y * kTau, turn.z * kTau}, {acc.x, acc.y, acc.z}, nunchuk[i].dt,
                       [&c] { return AtRest(c.nunchuk); });
    RecordReport(chan, c, nunchuk[i], true);
    c.partner.Add(ToKpad(Hid(c.otherHand.force * -1.0f)));
  }
  float covered = 0;
  // Newest first in the lists; worked through oldest to newest, each with its own time.
  for (size_t i = got; i-- > 0;) {
    const float dt = states[i].dt;
    covered += dt;
    const fusion::V3 turn = InHand(RightJoyConFrame(states[i].state.angular_velocity, c.remoteIsLeft));
    const fusion::V3 acc = InHand(RightJoyConFrame(states[i].state.acceleration, c.remoteIsLeft));
    c.tracker.Update({turn.x * kTau * g_settings.gyroSign[0], turn.y * kTau * g_settings.gyroSign[1],
                      turn.z * kTau * g_settings.gyroSign[2]}, {acc.x, acc.y, acc.z}, dt, [&c] { return AtRest(c.remote); });
    RecordReport(chan, c, states[i], false);
    c.swing.Update(c.tracker.rate, dt);
    if (c.press.Due(c.tracker.rate, dt)) {
      c.recentrePointer = true;
      c.angle = {};
      if (mode != 0) {
        c.recentre = true;
        std::fprintf(stderr, "[mpls] chan %u: recentred at heading %.0f\n", chan, c.lastHeading * 57.3f);
      }
    }
    const fusion::Quat attitude = c.tracker.Attitude();
    c.shown = c.tracker.Shown(behind, dt);
    if (i == 0 && c.handReset) {  // the player set the paddle or the sword straight
      c.handReset = false;
      // Down says "here is forward", also with the pointer on the screen: up to 2.5 its old middle counted then, and the button
      // took no drift away. The start of a match can come with the hand at a corner of the screen: there it still counts.
      if (c.tracker.useB && c.handDown) c.recentre = c.recentrePointer = true;
      else if (c.pointer.placed && std::fabs(c.pointer.x) <= 1.1f && std::fabs(c.pointer.y) <= 1.1f) c.pose.Face(c.pointer.heading);
      else c.recentre = c.recentrePointer = true;
    }
    if (!c.pointer.placed && c.tracker.seconds > 0.3f) c.pointer.Centre(attitude, false, anyGrip);
    if (i == 0 && c.recentrePointer && c.tracker.seconds > 0.1f) {
      c.recentrePointer = false;
      if (c.pointer.chosen) {  // how far "forward" had gone since the last click
        float heading = 0, height = 0;
        pointing::Pointer::Angles(attitude, c.pointer.axis, heading, height);
        const float by = fusion::Wrap(heading - c.pointer.heading) * 57.29578f;
        Note(chan, recorder::kRecentre, by);
        ++g_clicks.count, g_clicks.turned += std::fabs(by), g_clicks.oneWay += by;
      }
      c.pointer.Centre(attitude, true, anyGrip);
    }
    if (c.pointer.placed) {
      c.pointer.Update(c.tracker, dt, std::max(g_settings.pointerYaw, 1.0f) * kRadians,
                       std::max(g_settings.pointerPitch, 1.0f) * kRadians, behind + g_settings.pointerAhead);
      c.posX = c.pointer.aheadX;
      c.posY = c.pointer.aheadY;
    }
    Sample s;
    s.acc = ToKpad(Hid(c.tracker.force * -1.0f));  // without the sensor's own offset
    const fusion::V3 up = c.tracker.Up();
    s.gravity = ToKpad({-up.x, -up.y, -up.z});
    if (c.hasNunchuk) c.partner.Next(c.prevNunchuk);
    s.nunchukAcc = c.prevNunchuk;
    RecordSample(s);
    s.posX = c.posX;
    s.posY = c.posY;
    s.dt = dt;
    s.gyro = ToWiiGyro(c.tracker.rate);
    if (mode != 0) {
      const bool centre = i == 0 && c.recentre;
      if (ProcessMotionPlus(chan, c, s, c.hold, shown, centre)) {
        ++c.solved;
        if (centre) c.recentre = false;
      } else {
        ++c.solveFailed;
        // During activation there may not be a KPAD work area yet. Keep the
        // same axes and per-sample orientation as the normal path.
        heading::Pose pose = c.pose;
        const float* tv = c.pointer.placed ? &c.pointer.heading : nullptr;
        const auto& d = pose.Update(c.shown, c.recentre, !pose.active && g_settings.autoCentre, tv);
        std::memcpy(s.mpls + 6, d.data(), 9 * sizeof(float));
        const Vec rate = KpadRate(s.gyro);
        c.angle = {c.angle.x + rate.x * dt, c.angle.y + rate.y * dt, c.angle.z + rate.z * dt};
        std::memcpy(s.mpls, &rate, sizeof(rate));
        std::memcpy(s.mpls + 3, &c.angle, sizeof(c.angle));
        s.mplsValid = true;
      }
    }
    FilterSample(c, chan, s);
    PushSample(c, s);
  }
  if (got == 0) return;
  c.reportedAt = start;
  const u64 between = c.readAt ? armTicksToNs(start - c.readAt) : 0;
  c.readAt = start;
  if (between > 25'000'000) ++c.slowReads;
  if (recorder::g_on) {
    recorder::FrameRecord n;
    n.who = Who(chan, c), n.ms = Milliseconds(), n.reports = static_cast<uint8_t>(got), n.mode = mode;
    n.since = static_cast<uint16_t>(std::min<u64>(between / 100'000, 65535)), n.age = static_cast<uint16_t>(behind * 10000);
    n.work = static_cast<uint16_t>(std::min<u64>(armTicksToNs(armGetSystemTick() - start) / 1000, 65535));
    n.ahead = recorder::Short((c.useB ? 0.0f : behind) * 10000), n.shown = recorder::Pack(c.shown), n.forward = recorder::Short(c.pose.offset * 10000);
    n.x = recorder::Short(c.posX * 4096), n.y = recorder::Short(c.posY * 4096);
    recorder::Add(n);
    RecordState(chan, c, start);
  }
  c.partner.Settle(covered);
  const u64 took = armGetSystemTick() - start;
  c.workTicks += took;
  c.worstTicks = std::max(c.worstTicks, took);
  ++c.works;
}

// The stick whose click recentres. With a pair only the remote's: whoever grips the Nunchuk hard clicks that one.
u64 RecentreStick(const Channel& c) {
  return !c.hasNunchuk ? HidNpadButton_StickL | HidNpadButton_StickR : c.remoteIsLeft ? HidNpadButton_StickL : HidNpadButton_StickR;
}

// A click of that stick says "this is forward". With motion_switch 1, held in for most of a second, it changes between motion A and B instead.
void WatchMotionStick(uint32_t chan, Channel& c, u64 held, u64 now) {
  if (held & (HidNpadButton_Plus | HidNpadButton_Minus)) c.clickUsed = true;  // the way to the players menu
  if (held & RecentreStick(c)) {
    if (c.clickStart == 0) c.clickStart = now;
    if (!g_settings.motionSwitch || c.clickUsed || armTicksToNs(now - c.clickStart) < 800'000'000) return;
    c.clickUsed = true;
    c.useB = !c.useB;
    c.tracker.Use(c.useB);
    c.otherHand.Use(c.useB);
    SetConsoleMode(c);
    Note(chan, recorder::kEngine, static_cast<float>(c.useB));
    char line[64];
    std::snprintf(line, sizeof(line), "P%u: motion %s", chan + 1, c.useB ? "B (new)" : "A (2.4)");
    SetToast(chan, line);
    return;
  }
  if (c.clickStart != 0 && !c.clickUsed) c.press.Ask();
  c.clickStart = 0;
  c.clickUsed = false;
}

// Looks after the controllers at most every 10 ms, whoever asks; a KPADRead always gets the newest reports and buttons.
void Step(uint32_t chan, bool read) {
  Channel& c = g_channels[chan];
  if (g_stopping) return;
  const u64 now = armGetSystemTick();
  const bool due = c.lastStep == 0 || armTicksToNs(now - c.lastStep) >= 10'000'000;
  if (!due && !read) return;
  if (due) {
    c.lastStep = now;
    ++c.batch;
    if (chan == 0) WatchAutoMenu(now);
    if (chan == 0) WatchClocks(now);
  }
  c.paused = g_menuOpen;
  if (c.paused) {  // the player menu has every controller's input; the applet too, but it stays attached for the game
    if (due && g_menuOpen) MenuStep();
    c.hold = 0;
    if (g_scriptLength == 0 && c.hasRemote) TakeMotion(chan, c, RequestedMplsMode(chan));  // the hand moves on
    return;
  }
  if (g_scriptLength != 0) {
    if (chan == 0 && due) StepScript(c, now);
    return;
  }
  if (c.assignment != g_assignment) c.padReady = false;
  const bool single = g_grip == Grip::Single;
  if (single && chan == 0 && due) ClaimControllers();
  if (single && !c.claimed) {
    if (c.style != 0) AttachSensors(c, chan, 0, 0);
    return;
  }
  if (c.moved && now < g_settleUntil) {  // the system is still changing the numbers: somebody else may be on this one
    c.hold = 0;
    c.paused = true;
    return;
  }
  if (!c.padReady) {
    if (single) padInitialize(&c.pad, c.npad);
    else if (chan == 0) padInitializeDefault(&c.pad);
    else padInitialize(&c.pad, NpadOf(chan));
    c.padReady = true;
  }
  padUpdate(&c.pad);
  const u32 style = padIsConnected(&c.pad) ? padGetStyleSet(&c.pad) : 0;
  const u32 sides = padGetAttributes(&c.pad) & (HidNpadAttribute_IsLeftConnected | HidNpadAttribute_IsRightConnected);
  if (single && !style && c.style != 0 && now < g_settleUntil) {  // joining or splitting: no "disconnected" in the game
    c.hold = 0;
    c.paused = true;
    return;
  }
  if (style != c.style || sides != c.sides || c.moved || c.assignment != g_assignment) AttachSensors(c, chan, style, sides);
  if (!style) return;

  const u64 held = padGetButtons(&c.pad);
  WatchSelectorButton(c, held, now);
  c.hold = MapButtons(c, held);
  if (c.hold & (kBtnA | kBtnB)) c.pressedAt = now;
  const uint8_t mode = RequestedMplsMode(chan);
  if (mode != c.mplsMode) {
    std::fprintf(stderr, "[mpls] chan %u: mode %u -> %u\n", chan, c.mplsMode, mode);
    if (mode == 0 || c.mplsMode == 0) {  // from one way of measuring to another the TV stays where it is
      c.pose = {};
      c.recentre = false;
    }
    c.mplsMode = mode;
    c.angle = {};
  }
  WatchMotionStick(chan, c, held, now);
  // A pair: the Nunchuk half's stick. One Joy-Con: its own, for the emulated Nunchuk.
  const bool ownStick = !c.hasNunchuk && !(c.style & (HidNpadStyleTag_NpadHandheld | HidNpadStyleTag_NpadFullKey));
  const HidAnalogStickState stick = padGetStickPos(&c.pad, c.remoteIsLeft != ownStick ? 1 : 0);
  c.stickX = stick.x / 32767.0f;
  c.stickY = stick.y / 32767.0f;

  TakeMotion(chan, c, mode);
  if (!due) return;
  const Sample& s = c.last;
  if (chan == 0 && (c.batch % 120) == 1) {
    std::fprintf(stderr, "[wiimote] batch %u held 0x%llx hold 0x%x samples %llu pos %.2f %.2f acc %.2f %.2f %.2f\n", c.batch,
                 static_cast<unsigned long long>(held), c.hold, static_cast<unsigned long long>(c.madeCount), c.posX, c.posY,
                 s.acc.x, s.acc.y, s.acc.z);
  }
  if ((mode != 0 || g_settings.mplsLog) && (c.batch % (g_settings.mplsLog ? 60 : 600)) == 1 && c.works) {
    float rate[3]{};
    for (int i = 0; i < 3; ++i) std::memcpy(&rate[i], &s.mpls[i], 4);
    // The solver's "up" against gravity: a few degrees while the Joy-Con is still, or an axis is wrong.
    float up[3]{};
    for (int i = 0; i < 3; ++i) std::memcpy(&up[i], &s.mpls[7 + i * 3], 4);
    const float length = std::max(Len(s.acc), 0.01f);
    const float tilt = std::acos(std::clamp(-(up[0] * s.acc.x + up[1] * s.acc.y + up[2] * s.acc.z) / length, -1.0f, 1.0f)) *
                       (360.0f / kTau);
    const fusion::V3 b = c.tracker.bias * (360.0f / kTau);
    std::fprintf(stderr, "[mpls] chan %u mode %u solved %u failed %u gyro %.2f %.2f %.2f bias %.2f %.2f %.2f deg/s heading %.0f turned %.1f kpad rate %.3f %.3f %.3f tilt error %.0f g %.2f\n",
                 chan, mode, c.solved, c.solveFailed, s.gyro.x, s.gyro.y, s.gyro.z, b.x, b.y, b.z,
                 c.lastHeading * 57.3f, c.turnedBy * 57.3f, rate[0], rate[1], rate[2], tilt, length);
    std::fprintf(stderr, "[mpls] chan %u reads %u repeated %u samples %u, reports lost %llu, work %.0f us a time, worst %.0f\n",
                 chan, c.reads, c.repeats, c.given, static_cast<unsigned long long>(g_rings[chan][0].lost),
                 armTicksToNs(c.workTicks) / 1000.0 / c.works, armTicksToNs(c.worstTicks) / 1000.0);
    c.turnedBy = 0;
    c.reads = c.repeats = c.given = c.works = 0;
    c.workTicks = c.worstTicks = 0;
  }
}

// Test (fake_motion 1): a full swing every 0.3 s while a shoulder button is held.
void FakeSwing(Channel& c, uint32_t chan, u64 now) {
  const u64 held = padGetButtons(&c.pad);
  const bool punching = held & (HidNpadButton_R | HidNpadButton_L | HidNpadButton_AnySL | HidNpadButton_AnySR);
  if (punching && c.punchTick == 0) c.punchTick = now;
  if (!punching) c.punchTick = 0;
  const float phase = punching ? std::fmod(armTicksToNs(now - c.punchTick) / 1e9f, 0.3f) / 0.3f : 0.0f;
  const float thrust = punching ? 3.0f * std::sin(phase * 6.2832f) : 0.0f;
  Sample& s = c.samples[0];
  s.acc = {0, -1, thrust};
  s.nunchukAcc = {0, -1, thrust};
  FilterSample(c, chan, s);
  c.count = 1;
}

// What a KPADRead gets: every sample made since this reader's last read, newest first, at most 16 as on the Wii.
// False: it read a moment ago; what came since waits for its next read.
bool Deliver(uint32_t chan, Channel& c, Reader& reader) {
  const u64 now = armGetSystemTick();
  if (reader.when != 0 && armTicksToNs(now - reader.when) < 6'000'000) return false;
  const u64 fresh = c.madeCount - std::min(reader.seen, c.madeCount);
  if (fresh == 0 && reader.when != 0 && armTicksToNs(now - reader.when) < 10'000'000) return false;
  reader.when = now;
  reader.seen = c.madeCount;
  ++c.reads;
  if (fresh == 0 || c.paused) {  // a frame without reports still needs one status
    c.samples[0] = HeldSample(c, chan);
    c.count = 1;
    ++c.repeats;
  } else {
    c.count = static_cast<uint32_t>(std::min<u64>(fresh, kMaxSamples));
    for (uint32_t i = 0; i < c.count; ++i) c.samples[i] = c.made[(c.madeCount - 1 - i) % c.made.size()];
    c.given += c.count;
  }
  if (g_settings.fakeMotion == 2) c.count = 1;
  if (g_settings.fakeMotion == 1) FakeSwing(c, chan, now);
  return true;
}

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

void WriteStatus(uint32_t a, const Channel& c, const Sample& s, const Sample* older, uint32_t trig, uint32_t release) {
  const kpad::Motion& m = s.motion;
  for (uint32_t o = 0; o < kStatusSize; o += 4) Memory::Write32(a + o, 0);
  Memory::Write32(a + kHold, c.hold);
  Memory::Write32(a + kTrig, trig);
  Memory::Write32(a + kRelease, release);
  WriteVec(a + kAcc, Vec{m.acc.x, m.acc.y, m.acc.z});
  WriteFloat(a + kAccValue, m.accValue);
  WriteFloat(a + kAccSpeed, m.accSpeed);
  WriteFloat(a + kPos, s.posX);
  WriteFloat(a + kPos + 4, s.posY);
  if (older) {
    const float vx = s.posX - older->posX, vy = s.posY - older->posY;
    WriteFloat(a + kVec, vx);
    WriteFloat(a + kVec + 4, vy);
    WriteFloat(a + kSpeed, std::sqrt(vx * vx + vy * vy));
  }
  WriteFloat(a + kHorizon, 1.0f);
  WriteFloat(a + kDist, 2.0f);
  WriteFloat(a + kAccVertical, m.verticalX);
  WriteFloat(a + kAccVertical + 4, m.verticalY);
  Memory::Write8(a + kWpadErr, 0);
  const bool onScreen = std::fabs(s.posX) <= 1.1f && std::fabs(s.posY) <= 1.1f;
  Memory::Write8(a + kDpdValid, onScreen ? 2 : 0);
  if (NunchukShown(c)) {
    Memory::Write8(a + kDevType, kDevFreestyle);
    Memory::Write8(a + kDataFormat, kFmtFreestyleAccDpd);
    WriteFloat(a + kFsStick, c.stickX);
    WriteFloat(a + kFsStick + 4, c.stickY);
    WriteVec(a + kFsAcc, Vec{m.nunchuk.x, m.nunchuk.y, m.nunchuk.z});
    WriteFloat(a + kFsAccValue, m.nunchukValue);
    WriteFloat(a + kFsAccSpeed, m.nunchukSpeed);
  } else {
    Memory::Write8(a + kDevType, kDevCore);
    Memory::Write8(a + kDataFormat, kFmtCoreAccDpd);
  }
  if (c.mplsMode == 0) return;
  Memory::Write8(a + kDevType, NunchukShown(c) ? kDevMplsFreestyle : kDevMpls);
  Memory::Write8(a + kDataFormat, kFmtMpls);
  if (s.mplsValid) {
    for (uint32_t i = 0; i < kMplsWords; ++i) Memory::Write32(a + kMpls + i * 4, s.mpls[i]);
    return;
  }
  // No solver work area yet: rate in turns per second and its integral, remote axes unturned.
  WriteVec(a + kMpls, KpadRate(s.gyro));
  WriteVec(a + kMplsAngle, c.angle);
  WriteVec(a + kMplsDirX, Vec{1, 0, 0});
  WriteVec(a + kMplsDirX + 12, Vec{0, 1, 0});
  WriteVec(a + kMplsDirX + 24, Vec{0, 0, 1});
}

}  // namespace

// The DVD hook is shared with both titles. Physical orientation has no
// sport-specific return spring.

// Table tennis and swordplay: Down, or A and B at the start of a match, says "my hand points at the TV".
extern "C" void WsportsHandDown(uint32_t chan) {
  if (chan >= kChannels) return;
  g_channels[chan].handReset = g_channels[chan].handDown = true;
  Note(chan, recorder::kDown);
}
extern "C" void WsportsHandReset(uint32_t chan) {
  if (chan < kChannels) g_channels[chan].handDown = false, Note(chan, recorder::kMatch);
  if (chan < kChannels) g_channels[chan].handReset = true;  // with the next sample; this is the thread that takes them
}
extern "C" void WsportsHandUsed(uint32_t chan) {
  if (chan < kChannels) g_channels[chan].handUsedAt = armGetSystemTick();
}
extern "C" bool WsportsHandSwings(uint32_t chan) { return chan < kChannels && g_channels[chan].swing.Now(); }

extern "C" int WsportsToastLines(char (*lines)[64], int maxLines) {
  const int hint = g_hint;
  if (hint != kHintNone && hint != kHintShown) {
    g_hint = kHintShown;
    SetToast(kChannels, hint == kHintSplit ? "One Joy-Con each: hold SL + SR. Players menu: hold +"
                        : hint == kHintJoin ? "Both for one player: hold SL + SR. Players menu: hold +"
                                            : "Hold + for 1.5 s: players menu", 12);
  }
  const u64 now = armGetSystemTick();
  int count = 0;
  mutexLock(&g_toastLock);
  for (uint32_t i = kChannels + 1; i-- > 0 && count < maxLines;) {  // the grip first
    if (now >= g_toast[i].until) continue;
    std::memcpy(lines[count++], g_toast[i].text, sizeof(g_toast[i].text));
  }
  mutexUnlock(&g_toastLock);
  return count;
}

// The player menu's lines while it is open, for the overlay; 0 when closed.
extern "C" bool WsportsMenuSnapshot(WsportsMenuView* view) {
  if (!g_menuOpen) return false;
  mutexLock(&g_menuLock);
  *view = g_menuView;
  mutexUnlock(&g_menuLock);
  return view->open;
}

// Diagnostics that do not depend on the guest thread being alive.
extern "C" void kartpad_log_flush_sync(void) __attribute__((weak));

namespace {

void FlushLog() {
  std::fflush(stderr);
  if (kartpad_log_flush_sync) kartpad_log_flush_sync();
}

// The guest call chain from a stack pointer: back chain at 0(sp), saved LR at 4(next).
void DumpGuestStack(const char* name, uint32_t sp) {
  char line[256];
  int n = std::snprintf(line, sizeof(line), "[diag] %s sp %08x:", name, sp);
  for (int depth = 0; depth < 16 && n > 0 && n < 240; ++depth) {
    uint32_t next = 0, ret = 0;
    if (!Memory::TryRead32(sp, next) || next <= sp || !Memory::TryRead32(next + 4, ret)) break;
    n += std::snprintf(line + n, sizeof(line) - n, " %08x", ret);
    sp = next;
  }
  std::fprintf(stderr, "%s\n", line);
}

void DumpGuestContext(const char* name, const CpuContext& c) {
  std::fprintf(stderr, "[diag] %s pc %08x lr %08x ctr %08x cr %08x\n", name, c.pc, c.lr, c.ctr, c.cr);
  for (int i = 0; i < 32; i += 8) {
    std::fprintf(stderr, "[diag]  r%-2d %08x %08x %08x %08x %08x %08x %08x %08x\n", i, c.gpr[i], c.gpr[i + 1], c.gpr[i + 2],
                 c.gpr[i + 3], c.gpr[i + 4], c.gpr[i + 5], c.gpr[i + 6], c.gpr[i + 7]);
  }
  DumpGuestStack(name, c.gpr[1]);
}

// No frame for this long means a hang: log what each thread is doing, then crash on purpose so the
// system's report names the host function every thread is stuck in.
constexpr int64_t kWarnMs = 4000, kAbortMs = 10000;
// A sport's first visit compiles its shaders on the console, about a second each through uam, and the
// game waits on some of them: baseball's first entry stalled for over 10 s with 48 pipelines queued and
// one finishing every second (run59). That is progress, not a hang.
// One shader can take several seconds on its own.
constexpr int64_t kCompileProgressMs = 20000;

}  // namespace
extern "C" void aurora_switch_pipeline_counters(uint64_t* out) __attribute__((weak));
extern "C" void aurora_switch_dk_compile_boost(bool on) __attribute__((weak));
namespace {

void WatchdogMain(void*) {
  kartpad_sync_clang_tls();
  bool armed = false;
  int warned = 0;
  bool boosted = false;
  uint64_t lastCreated = 0;
  int64_t lastProgressMs = 0;
  int64_t lastLoopMs = 0;
  while (SleepUnlessStopping(500'000'000)) {
    g_known.Serve(kKnownPath, known::AskSystem);
    g_knownB.Serve(kKnownPathB, known::AskSystem);
    const int64_t since = WsportsMsSinceXfbPresent();
    const int64_t now = static_cast<int64_t>(armGetSystemTick() / (armGetSystemTickFreq() / 1000));
    // A loop that took far longer than its half second: the console slept or the game was paused in the HOME
    // menu, every thread with it. The time since the last frame then says nothing (a 24 s pause was taken
    // for a hang on 2026-12-13); wait for the next frame again.
    const bool slept = lastLoopMs != 0 && now - lastLoopMs > 3000;
    lastLoopMs = now;
    if (slept) {
      armed = false;
      lastProgressMs = now;
      continue;
    }
    uint64_t pipes[8] = {};
    if (aurora_switch_pipeline_counters) aurora_switch_pipeline_counters(pipes);
    const bool queued = pipes[6] != 0;
    if (pipes[5] != lastCreated) {
      lastCreated = pipes[5];
      lastProgressMs = now;
    }
    // While the picture waits on queued pipelines, the shader compiler gets the game thread's priority
    // (as in the boot preload); back to background once frames come again.
    if (aurora_switch_dk_compile_boost) {
      if (!boosted && queued && since > 500) {
        boosted = true;
        aurora_switch_dk_compile_boost(true);
        std::fprintf(stderr, "[diag] waiting on %llu queued pipelines: compiler boosted\n",
                     static_cast<unsigned long long>(pipes[6]));
      } else if (boosted && (!queued || since < 200)) {
        boosted = false;
        aurora_switch_dk_compile_boost(false);
      }
    }
    if (since < 1000) {
      armed = true;
      warned = 0;
    }
    // In the HOME menu (or asleep) the game stops on purpose: run61 aborted after 1106 s there. It
    // re-arms on the first frame back.
    if (appletGetFocusState() != AppletFocusState_InFocus) {
      armed = false;
      continue;
    }
    if (!armed) continue;
    // The snapshots taken here 15 s and 30 s into every run are gone: the guest thread list changes while
    // it is read from this thread, and that crashed the game (three reports of 2026-12-12).
    if (queued && now - lastProgressMs < kCompileProgressMs) continue;
    if (since > kWarnMs && warned == 0) {
      warned = 1;
      std::fprintf(stderr, "[diag] no frame for %lld ms\n", static_cast<long long>(since));
      DumpGuestContext("live", GetPersistentCpuContext());
      FlushLog();
    }
    if (since > kAbortMs) {
      std::fprintf(stderr, "[diag] hang: aborting for a crash report\n");
      DumpGuestContext("live", GetPersistentCpuContext());
      FlushLog();
      if (kartpad_fatal) kartpad_fatal("the game stopped drawing", __builtin_return_address(0));  // writes the saves first
      svcBreak(0, 0, 0);
    }
  }
}

void StartWatchdog() {
  MakeStopEvent();
  if (R_SUCCEEDED(threadCreate(&g_watchdogThread, WatchdogMain, nullptr, nullptr, 0x10000, 0x20, -2)))
    g_watchdogOn = R_SUCCEEDED(threadStart(&g_watchdogThread));
}

}  // namespace

// build_nx.py trap_nans: the first places that store a NaN or an infinity, once each.
extern "C" void wsr_nan_site(unsigned func, int line, unsigned long long bits, unsigned addr, unsigned lr) {
  static std::atomic<int> count{0};
  if (count.fetch_add(1, std::memory_order_relaxed) >= 200) return;
  std::fprintf(stderr, "[nan] func %08x line %d value %016llx to %08x lr %08x\n", func, line, bits, addr, lr);
}
// Every crash, before the system's report: which guest code was running and who called it.
extern "C" {
alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

void __libnx_exception_handler(ThreadExceptionDump* e) {
  kartpad_sync_clang_tls();  // the thread that crashed may have none: the handler then crashed too, and hid the cause
  static bool once = false;
  if (once) svcBreak(0, 0, 0);
  once = true;
  std::fprintf(stderr, "[diag] CRASH desc 0x%x pc %016llx lr %016llx sp %016llx far %016llx esr %08x\n", e->error_desc,
               static_cast<unsigned long long>(e->pc.x), static_cast<unsigned long long>(e->lr.x),
               static_cast<unsigned long long>(e->sp.x), static_cast<unsigned long long>(e->far.x), e->esr);
  for (int i = 0; i < 29; i += 4) {
    std::fprintf(stderr, "[diag]  x%-2d %016llx %016llx %016llx %016llx\n", i, static_cast<unsigned long long>(e->cpu_gprs[i].x),
                 static_cast<unsigned long long>(i + 1 < 29 ? e->cpu_gprs[i + 1].x : 0),
                 static_cast<unsigned long long>(i + 2 < 29 ? e->cpu_gprs[i + 2].x : 0),
                 static_cast<unsigned long long>(i + 3 < 29 ? e->cpu_gprs[i + 3].x : 0));
  }
  DumpGuestContext("live", GetPersistentCpuContext());
  if (const CpuContext* ambient = TryGetCpuContext()) DumpGuestContext("ambient", *ambient);
  // Translated code keeps r1 in a host register: any register that looks like a guest stack.
  int walked = 0;
  for (int i = 0; i < 29 && walked < 4; ++i) {
    const u64 v = e->cpu_gprs[i].x;
    if (v >= 0x80400000u && v < 0x81800000u && (v & 7) == 0) {
      char name[16];
      std::snprintf(name, sizeof(name), "x%d", i);
      DumpGuestStack(name, static_cast<uint32_t>(v));
      ++walked;
    }
  }
  FlushLog();  // first: the list below can fault again, and the log of the real crash was lost
  if (kartpad_note_error) {  // and beside the settings, where a player finds it
    char text[200];
    std::snprintf(text, sizeof(text), "crash 0x%x at kartpad_full + 0x%llx, called from + 0x%llx, address %llx (thread %x)", e->error_desc,
                  static_cast<unsigned long long>(e->pc.x - reinterpret_cast<u64>(&__start__)),
                  static_cast<unsigned long long>(e->lr.x - reinterpret_cast<u64>(&__start__)),
                  static_cast<unsigned long long>(e->far.x), threadGetCurHandle());
    kartpad_note_error(text);
  }
  WsportsDumpGuestThreads();
  FlushLog();
  svcBreak(0, 0, 0);
}
}

// Ends this file's threads and puts back what outlives the process (the split Joy-Cons, the clocks picked in the
// menu). Call it on every way out, before the services close and before other threads are parked; it takes at most
// about a second, any thread may call it, and a second call waits for the first. Without it the sensor thread read a closed
// hid service while the program ended (2345-0008, v1.3.2).
extern "C" void WsportsUpdateStop();   // wsports_update.cpp
extern "C" void WsportsMenuArtStop();  // wsports_menu_art.cpp
extern "C" void kartpad_sensors_stop() {
  static std::atomic<Handle> stopper{0};
  static std::atomic<bool> stopped{false};
  const Handle self = threadGetCurHandle();
  if (g_stopping.exchange(true)) {  // whoever comes second goes on to close services too: only once the first is done
    for (int i = 0; i < 1200 && !stopped && stopper != self; ++i) svcSleepThread(1'000'000);
    return;
  }
  stopper = self;
  const auto join = [self](Thread& thread, std::atomic<bool>& on) {
    // Closed as well: until then its stack is missing from the memory the homebrew loader gives to the next program.
    if (on.exchange(false) && thread.handle != self && R_SUCCEEDED(waitSingleHandle(thread.handle, 400'000'000))) threadClose(&thread);
  };
  if (g_sensorThreadOn || g_watchdogOn) ueventSignal(&g_stopEvent);
  join(g_sensorThread, g_sensorThreadOn);
  join(g_watchdogThread, g_watchdogOn);
  Note(0, recorder::kStop);
  recorder::Stop();
  WsportsUpdateStop();
  WsportsMenuArtStop();
  // The game's thread may be in the same call; the caller may be that thread itself, so not for ever.
  for (int i = 0; i < 50; ++i) {
    if (mutexTryLock(&g_ringLock)) {
      mutexUnlock(&g_ringLock);
      break;
    }
    svcSleepThread(1'000'000);
  }
  if (std::FILE* f = std::fopen("sdmc:/switch/wiisportsresort/motion.txt", "w")) {  // how good the radio was: about 200 reports a second
    std::fprintf(f, "Joy-Con motion reports: %llu received, %llu lost, longest gap %llu\n", static_cast<unsigned long long>(g_reportsKept),
                 static_cast<unsigned long long>(g_reportsLost), static_cast<unsigned long long>(g_longestGap));
    std::fprintf(f, "Recentred by the player: %u times, forward was off by %.1f degrees on average, %+.1f to one side\n", g_clicks.count,
                 g_clicks.turned / std::max(g_clicks.count, 1u), g_clicks.oneWay / std::max(g_clicks.count, 1u));
    for (uint32_t chan = 0; chan < kChannels; ++chan) {
      const Channel& c = g_channels[chan];
      for (int which = 0; which < 2; ++which) {
        const engine::Tracker& t = which == 0 ? c.tracker : c.otherHand;
        if (!(which == 0 ? c.hasRemote : c.hasNunchuk)) continue;
        const fusion::V3 a = t.a.filter.bias * 57.29578f, za = t.a.filter.level.offset, zb = t.b.level.offset;
        std::fprintf(f, "P%u %s: motion %s in use. A: rate at rest %.3f %.3f %.3f deg/s, measured %u times, hidden by the console %u times, accelerometer zero %.3f %.3f %.3f g (known to %.3f). B: zero %.3f %.3f %.3f g (known to %.3f)\n",
                     chan + 1, which == 0 ? "Remote" : "Nunchuk", t.useB ? "B" : "A", a.x, a.y, a.z, t.a.measured, t.a.rest.masked, za.x, za.y, za.z,
                     t.a.filter.level.doubt, zb.x, zb.y, zb.z, t.b.level.doubt);
      }
    }
    // What the console's calibration left over, as learnt from the player's own movements.
    for (const Channel& c : g_channels) {
      if (c.hasRemote) Keep(c.remote.player_number, KindOf(c.style, c.remoteIsLeft), c.tracker);
      if (c.hasNunchuk) Keep(c.nunchuk.player_number, KindOf(c.style, !c.remoteIsLeft), c.otherHand);
    }
    for (const auto& e : g_learnt.entries) {
      if (e.when == 0) continue;
      const fusion::V3 o = e.level.offset, k = e.level.Gain();
      static const char* const kKinds[4] = {"left Joy-Con", "right Joy-Con", "Pro Controller", "handheld"};
      std::fprintf(f, "%s, player number %u: accelerometer zero %.3f %.3f %.3f g, gyro gain %.3f %.3f %.3f\n", kKinds[e.kind & 3], e.player,
                   o.x, o.y, o.z, k.x, k.y, k.z);
    }
    std::fclose(f);
  }
  if (g_resetAssignment) ResetAssignment();
  RestoreGpuProfile();
  RestoreCpu();
  stopped = true;
}

// The host thread that runs guest code: the first one to ask for a controller.
static Handle g_guestHostThread = 0;
extern "C" bool WsportsOnGuestThread() { return g_guestHostThread != 0 && threadGetCurHandle() == g_guestHostThread; }

// wpad.cpp reports the attached device through this.
static bool Probe(uint32_t chan, uint32_t* type, bool read) {
  if (chan >= kChannels) return false;
  static bool loaded = false;
  if (!loaded) {
    loaded = true;
    g_guestHostThread = threadGetCurHandle();
    LoadSettings();
    recorder::Start("wiisportsresort", "3.0.1", g_settings.recordMb);
    LoadButtons();
    ApplyGpuProfile("start");
    LoadGrip();
    LoadScript();
    // SDL's start-up left one player configured. Remotes are held upright.
    StartWatchdog();
    padConfigureInput(kChannels, HidNpadStyleSet_NpadStandard);
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Vertical);
    for (uint32_t i = 0; i < kChannels; ++i) g_channels[i].npad = NpadOf(i);
    // The system joins Joy-Cons by itself where the numbers are for pairs, and never where each is one player.
    if (g_players.pairUp) ResetAssignment();
    else SplitJoyCons();
    Settle();
    g_autoMenuUntil = armGetSystemTick() + armNsToTicks(8'000'000'000);  // WatchAutoMenu
  }
  Step(chan, read);
  const Channel& c = g_channels[chan];
  if (!c.hasRemote) return false;
  // Every remote carries a MotionPlus; it shows up once the game switches it on (KPADEnableMpls),
  // as on the console. KPAD's solver checks this type before it touches a sample.
  if (RequestedMplsMode(chan) != 0) *type = NunchukShown(c) ? kDevMplsFreestyle : kDevMpls;
  else *type = NunchukShown(c) ? kDevFreestyle : kDevCore;
  return true;
}

extern "C" bool WsportsProbe(uint32_t chan, uint32_t* type) { return Probe(chan, type, false); }

extern "C" int32_t KPADReadEx_HLE(uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t) {
  uint32_t type = 0;
  if (buf == 0 || len == 0 || !Probe(chan, &type, true)) {
    if (buf != 0 && len != 0) {
      for (uint32_t o = 0; o < kStatusSize; o += 4) Memory::Write32(buf + o, 0);
      Memory::Write8(buf + kDevType, kDevNotFound);
      Memory::Write8(buf + kWpadErr, 0xFF);
    }
    if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(kKpadErrNoController));
    return 0;
  }
  Channel& c = g_channels[chan];
  Reader& reader = ReaderFor(chan, buf);
  if (!Deliver(chan, c, reader)) {
    if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(-1));
    return 0;
  }
  const uint32_t n = std::min({len, kMaxSamples, c.count});
  const uint32_t state = kKpadStateBase + chan * kKpadStateStride;
  // KPAD works the buttons out once per read and gives every sample the same edges (its default mode, which neither
  // game changes). Baseball's VS screen does not look at the newest sample: with the edges only there it saw a press
  // just when a read happened to hold a single one.
  const uint32_t trig = c.hold & ~reader.prevHold, release = reader.prevHold & ~c.hold;
  for (uint32_t i = 0; i < n; ++i) {
    // Every press the game is handed, with the guest code that asked (baseball's VS screen ignored
    // presses that the 2-second batch log could not show, run61).
    static uint32_t pressLines = 0;
    if (i == 0 && trig != 0 && pressLines < 400) {
      ++pressLines;
      std::fprintf(stderr, "[kpad] chan %u trig 0x%x hold 0x%x buf 0x%08x n %u lr 0x%08x dev %s\n", chan, trig, c.hold,
                   buf, n, GetPersistentCpuContext().lr, NunchukShown(c) ? "nunchuk" : "core");
    }
    WriteStatus(buf + i * kStatusSize, c, c.samples[i], i + 1 < n ? &c.samples[i + 1] : nullptr, trig, release);
  }
  reader.prevHold = c.hold;
  // KPAD keeps the newest status at the start of its channel state (KPADReadEx fills dev, err and
  // format there at 800CC208); KPAD's own getters read it.
  if (n != 0) {
    for (uint32_t o = 0; o < kStatusSize; o += 4) Memory::Write32(state + o, Memory::Read32(buf + o));
  }
  if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(kKpadErrNone));
  return static_cast<int32_t>(n);
}
PPC_NATIVE_OVERRIDE(800CBEA0, KPADReadEx_HLE, int32_t,
                    (uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t keepLast),
                    (chan, buf, len, errPtr, keepLast));

// KPADGetUnifiedWpadStatus(chan, dst, count): the raw samples behind the last read, newest first,
// 0x42 bytes each in this SDK. The game's MotionPlus and Nunchuk code check dev, err and format here.
extern "C" void KPADGetUnifiedWpadStatus_HLE(uint32_t chan, uint32_t dst, uint32_t count) {
  if (dst == 0) return;
  count = std::min<uint32_t>(count, kMaxSamples);
  const bool active = chan < kChannels && g_channels[chan].hasRemote;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t a = dst + i * kRawSize;
    if (!active) {
      Zero(a, kRawSize);
      Memory::Write8(a + kRawDev, kDevNotFound);
      Memory::Write8(a + kRawErr, 0xFF);  // WPAD_ERR_NO_CONTROLLER
      continue;
    }
    const Channel& c = g_channels[chan];
    const uint32_t idx = std::min(i, c.count ? c.count - 1 : 0u);
    WriteRaw(a, c.samples[idx], c.hold, c.mplsMode != 0, NunchukShown(c));
  }
}
PPC_NATIVE_OVERRIDE_VOID(800CDC40, KPADGetUnifiedWpadStatus_HLE, (uint32_t chan, uint32_t dst, uint32_t count),
                         (chan, dst, count));

// WPADGetMplsStatus: the MotionPlus switches at once to the mode KPADEnableMpls asked for; the game
// polls this until the two match.
extern "C" uint32_t WPADGetMplsStatus_HLE(uint32_t chan) {
  return chan < kChannels && g_channels[chan].hasRemote ? RequestedMplsMode(chan) : 0u;
}
PPC_NATIVE_OVERRIDE(80024390, WPADGetMplsStatus_HLE, uint32_t, (uint32_t chan), (chan));

// WPADControlMpls(chan, mode, callback): done at once. Without the callback KPAD stays in its short
// start-up bias learning, which swallows a held swing after about 225 ms (ResortCompiled).
extern "C" int32_t WPADControlMpls_HLE(uint32_t chan, uint32_t mode, uint32_t callback) {
  const int32_t result = chan < kChannels && g_channels[chan].hasRemote ? 0 : -1;
  std::fprintf(stderr, "[mpls] chan %u: control mode %u -> %d\n", chan, mode, result);
  if (callback != 0 && TranslatedFunctionRegistry::FindByAddressPtr(callback)) {
    GuestInterruptCallbackContext call;
    call.get()->gpr[3] = chan;
    call.get()->gpr[4] = static_cast<uint32_t>(result);
    InvokeIndirectCpu(callback, call.get());
  }
  return result;
}
PPC_NATIVE_OVERRIDE(80025570, WPADControlMpls_HLE, int32_t, (uint32_t chan, uint32_t mode, uint32_t callback),
                    (chan, mode, callback));

// WPADGetMplsCalibration(chan, fast, slow): on the console this comes over Bluetooth; WPADInit is
// replaced, so give the calibration the counts above are made with. Per axis zero then scale, pitch
// and yaw scales negative, roll positive, then the range in deg/s.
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

// WPADInit is replaced, so the control blocks this getter reads do not exist.
extern "C" uint32_t WPADIsDpdEnabled_HLE(uint32_t chan) {
  uint32_t type = 0;
  return WsportsProbe(chan, &type) ? 1u : 0u;
}
PPC_NATIVE_OVERRIDE(80023040, WPADIsDpdEnabled_HLE, uint32_t, (uint32_t chan), (chan));

// 80314D00(manager, check, players, need, flag): every controller check screen goes through it to say
// what the sport needs and to fetch the state of the four players. Same stores as the game's; the need
// is kept for NunchukShown, so nobody is asked to unplug or plug in a Nunchuk. (Not 80315818, the store
// of one player's state: the translator inlines it, so an override there never runs.)
extern "C" void NoteExtensionCheck_HLE(uint32_t manager, uint32_t check, uint32_t players, uint32_t need, uint32_t flag) {
  Memory::Write32(check + 4, players);
  Memory::Write32(check + 8, need);
  Memory::Write8(check + 12, static_cast<uint8_t>(flag));
  for (uint32_t i = 0; i < 4; ++i)
    Memory::Write32(check + 16 + i * 4, Memory::Read32(Memory::Read32(manager + 148 + i * 4) + 56));
  if (need <= 2 && g_extensionNeed.exchange(need) != need)
    std::fprintf(stderr, "[wiimote] the sport needs %s\n",
                 need == 1 ? "the Nunchuk" : need == 2 ? "a remote, Nunchuk optional" : "only the remote");
}
PPC_NATIVE_OVERRIDE_VOID(80314D00, NoteExtensionCheck_HLE,
                         (uint32_t manager, uint32_t check, uint32_t players, uint32_t need, uint32_t flag),
                         (manager, check, players, need, flag));
