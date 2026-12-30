// Wii Sports: Joy-Cons as Wii Remotes and Nunchuks, delivered at KPADReadEx.
//
// The game reads KPAD once a frame and uses every sample of the batch, newest first. Accelerometer
// samples are passed one by one, in g, so gesture detection stays the game's own. The pointer is
// gyro aiming; there is no IR camera involved.
//
// Sensor frame and units: libnx reports acceleration in g and rate in turns per second. The axis
// conversion follows nezumiiruka (GPLv2+): a remote lying face up reads -1 g on the sensor's Z.
// Every sign can be overridden in sdmc:/switch/wiisports/controls.cfg without rebuilding.
//
// Players (source/motion/joycon_players.h): a right and a left Joy-Con are one player, Wii Remote and Nunchuk, whether
// the system paired them or they came one by one. Nothing has to be pressed for it. Whoever drops out keeps the
// number. Players with one Joy-Con each: the players menu (hold + for 1.5 s), or SL + SR held for a second; kept in
// sdmc:/switch/wiisports/grip.cfg.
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
#include "hle_stubs.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "wsports_menu.h"

extern "C" int64_t WsportsMsSinceXfbPresent();
extern "C" void WsportsDumpGuestThreads();
extern "C" int64_t WsportsMsSinceDiscLoad();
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
constexpr uint32_t kKpadStateBase = 0x8044F808u, kKpadStateStride = 0x688u;  // KPAD's own block per channel
constexpr uint8_t kDevCore = 0, kDevFreestyle = 1, kDevNotFound = 0xFD;
constexpr uint8_t kFmtCoreAccDpd = 2, kFmtFreestyleAccDpd = 5;
constexpr int32_t kKpadErrNone = 0, kKpadErrNoController = -2;
constexpr float kTau = 6.2831853f;

enum : uint32_t {
  kBtnLeft = 0x0001, kBtnRight = 0x0002, kBtnDown = 0x0004, kBtnUp = 0x0008, kBtnPlus = 0x0010,
  kBtn2 = 0x0100, kBtn1 = 0x0200, kBtnB = 0x0400, kBtnA = 0x0800, kBtnMinus = 0x1000, kBtnZ = 0x2000,
  kBtnC = 0x4000, kBtnHome = 0x8000,
};

struct Settings {
  bool leftIsRemote = false;  // with a pair: which Joy-Con is the remote
  bool leftAccTurn = false;  // test: the run60 half turn on a left remote's accelerometer
  float accSign[3] = {-1, 1, 1};
  float accClamp = 3.4f;  // the remote's sensor saturates around here
  // Metres from the Joy-Con's sensor towards its tip: where tennis takes the acceleration (controls.cfg sensor_ahead, in cm).
  // Only for tennis, see g_tennis.
  float sensorAhead = 0.03f;
  // Degrees from the centre to the screen's edge. 35 and 25 up to 2.1, twice what aiming a Wii Remote at a TV takes.
  float pointerYaw = 20.0f, pointerPitch = 14.0f;
  bool recordMotion = false;  // test: write every sample to wsports_motion.bin
  int gpuHandheld = 0;  // the menu's Console tab: 0 the game's default (1.1: 460), or 307, 384 or 460 MHz handheld
  int cpuMhz = 0;  // the same tab: 0 the system's, 1224 or 1428 MHz
  int fakeMotion = 0;  // test: 1 sensors off and L or R punches, 2 real sensors but one sample a frame
  float pointerAhead = 0.008f;  // seconds the pointer is shown ahead of the frame's read (controls.cfg pointer_ahead, in ms)
  // The console corrects the gyro's rest rate itself: 0 loosely, 1 its standard, 2 tightly. -1: as the motion in use wants it
  // (motion_engine.h), A 0 and B 1. controls.cfg gyro_zero_drift sets one for both.
  int zeroDrift = -1;
  bool motionB = true;  // controls.cfg motion_b: which motion a player starts with
  bool motionSwitch = false;  // controls.cfg motion_switch: holding the stick in changes the motion
  int recordMb = 64;    // controls.cfg record_mb: how much the recordings may take on the card, 0 = none
  bool startMenu = false;  // controls.cfg players_menu 1: the players menu opens at the start, as up to 1.7
};
Settings g_settings;

void LoadSettings() {
  std::FILE* f = std::fopen("sdmc:/switch/wiisports/controls.cfg", "r");
  if (!f) return;
  char key[32];
  float value;
  while (std::fscanf(f, "%31s %f", key, &value) == 2) {
    if (!std::strcmp(key, "left_remote")) g_settings.leftIsRemote = value != 0;
    else if (!std::strcmp(key, "left_acc_turn")) g_settings.leftAccTurn = value != 0;
    else if (!std::strcmp(key, "acc_sign_x")) g_settings.accSign[0] = value;
    else if (!std::strcmp(key, "acc_sign_y")) g_settings.accSign[1] = value;
    else if (!std::strcmp(key, "acc_sign_z")) g_settings.accSign[2] = value;
    else if (!std::strcmp(key, "acc_clamp")) g_settings.accClamp = value;
    else if (!std::strcmp(key, "sensor_ahead")) g_settings.sensorAhead = std::clamp(value, 0.0f, 10.0f) / 100.0f;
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
  }
  std::fclose(f);
}

enum class Grip : int { Pair = 0, Single = 1 };
constexpr const char* kGripPath = "sdmc:/switch/wiisports/grip.cfg";
std::atomic<Grip> g_grip{Grip::Pair};
std::atomic<uint32_t> g_assignment{0};  // bumped when the applet may have moved controllers
// Only boxing plays with the Nunchuk; the others stop at "Unplug the extension controller" (run64).
// Told by the game's own state, see UpdateNunchukNeed.
std::atomic<bool> g_nunchukScene{false};

// Tennis tells a stroke from the acceleration alone (80282998): it begins when the pull along the remote passes 1.075 g, and it
// counts once the pull across it has swept 1.725 g squared; the way it swept is forehand or backhand. In a swing both come from
// the turning and grow with the distance between the wrist and the sensor, the second one with its square. A Joy-Con is shorter
// than a Wii Remote. In a player's recordings its sensor sat 5 cm from the turning point, and 22 to 64 % of the swings over
// 10 rad/s did not count. So tennis gets the acceleration a little further out (Tracker::ForceAt). With 3 cm 15 to 37 % are
// missed and more have the right side. Further out fewer are missed, but winding up counts as a stroke: 11 % of the time at most
// with 3 cm, up to 17 with 5, 26 with 7. Not from tennis itself: the recordings are of other sports.
// Which sport it is, the files say that only its scene reads. /Common/ is read for all of them at the start.
std::atomic<bool> g_tennis{false};
bool InTennis(const u32 style) {
  constexpr u32 kJoyCon = HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight;
  return g_tennis.load(std::memory_order_relaxed) && (style & kJoyCon) != 0;
}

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

// The left Joy-Con's pointer direction. Three guesses were wrong on the console (run64 accelerometer
// turn, run65 raw, run67 half a turn about its length), so the player picks it: D-pad down on a left
// remote (nothing in the game) steps through the four sign pairs and the choice is kept here.
// Bit 0 flips up/down (hid x), bit 1 left/right (hid z). run68: the pointer is right with 0,
// the raw sensor, so 0 is the default.
// 2026-12-12: a single press changed it by accident (even the press that joined the game) and it was saved, so
// the motion came back inverted. It now takes a 1.5 s hold, and the file has a new name to start from 0 again.
constexpr const char* kLeftAimPath = "sdmc:/switch/wiisports/left_pointer.cfg";
std::atomic<int> g_leftAim{0};

void LoadLeftAim() {
  std::FILE* f = std::fopen(kLeftAimPath, "r");
  if (!f) return;
  int value = 0;
  if (std::fscanf(f, "left_aim %d", &value) == 1 && value >= 0 && value <= 3) g_leftAim = value;
  std::fclose(f);
}

void SaveLeftAim(int value) {
  std::FILE* f = std::fopen(kLeftAimPath, "w");
  if (!f) return;
  std::fprintf(f, "left_aim %d\n", value);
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

// run60 read the left Joy-Con as the right one turned half a turn about the face normal (baseball,
// tip up y +0.6..+0.8 against -0.67), but in run68 its gyro was right raw (pointer option 1) and tennis
// swings only registered held upside down with the turn applied. Gyro and accelerometer share one
// frame, so both stay raw now. controls.cfg left_acc_turn 1 puts the run60 turn back.
HidVector RightJoyConFrame(const HidVector& v, bool left) {
  return left && g_settings.leftAccTurn ? HidVector{-v.x, -v.y, v.z} : v;
}

// KPAD frame: x right, y down, z backwards; at rest face up it reads (0, -1, 0).
Vec ToKpad(const HidVector& a) {
  const float c = std::max(g_settings.accClamp, 0.0f);
  return {std::clamp(a.x * g_settings.accSign[0], -c, c), std::clamp(a.z * g_settings.accSign[1], -c, c),
          std::clamp(a.y * g_settings.accSign[2], -c, c)};
}

struct Sample {
  Vec acc{0, -1, 0}, nunchukAcc{0, -1, 0};
  kpad::Motion motion;  // KPAD's own filter as of this sample
  float posX = 0, posY = 0;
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
  u64 aimHoldStart = 0;  // D-pad down held on a left remote
  bool aimHoldUsed = false;
  u64 lastSampling = 0;
  float posX = 0, posY = 0;
  engine::Tracker tracker, otherHand;
  int useB = -1;           // the player's choice of motion, -1: not asked yet
  u64 clickStart = 0;      // the recentre stick is held in since then
  bool clickUsed = false;  // and has changed the motion
  u64 stateAt = 0, readAt = 0;  // the recorder's last state line; the last time reports were taken
  uint32_t slowReads = 0;
  pointing::Pointer pointer;
  bool recentrePointer = false;  // with the next sample
  pointing::Press press;
  bool tellKnown[2] = {false, false};  // another remote or Nunchuk, which g_known has not heard of yet
  float toldAt[2] = {0, 0};            // when g_known last heard what was learnt, by the tracker's own time
  uint32_t toldRest[2] = {0, 0};       // and how many measurements at rest it knows of
  u64 seenNunchuk = 0;
  std::vector<Report> reports, nunchukReports;
  input::Partner<Vec, 64> partner;  // the pair's other Joy-Con, in KPAD's frame
  // Every sample made from a report, until the game read it. One batch a frame, as before, was lost whenever
  // something asked for the controller's type 10 ms ahead of the read: the read then got the two samples since.
  std::array<Sample, 64> made{};
  u64 madeCount = 0;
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
  // For the log line: reads, those that had to repeat a sample, samples given; time from the reports to the samples.
  uint32_t reads = 0, repeats = 0, given = 0, works = 0;
  u64 workTicks = 0, worstTicks = 0;
};
std::array<Channel, kChannels> g_channels;
fusion::Learnt g_learnt, g_learntB;  // of every controller, by motion A and B
known::Memory g_known, g_knownB;    // each Joy-Con's own calibration, from the evenings before
// 2.5 wrote calibration.cfg with a rest rate it had guessed from the hand: nobody reads that one any more.
constexpr const char* kKnownPath = "sdmc:/switch/wiisports/calibration_a.cfg";
constexpr const char* kKnownPathB = "sdmc:/switch/wiisports/calibration_b.cfg";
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
uint32_t KindOf(u32 style, bool left, bool nunchuk = false) {
  return style & HidNpadStyleTag_NpadHandheld ? 3 : style & HidNpadStyleTag_NpadFullKey ? 2 : left ? (nunchuk ? 4 : 0) : 1;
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
  if (c.hasNunchuk) Keep(c.nunchuk.player_number, KindOf(before, !wasLeft, true), c.otherHand);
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
  if (c.hasNunchuk) Give(c.nunchuk.player_number, KindOf(style, !c.remoteIsLeft, true), c.otherHand);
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
    c.recentrePointer = false;
    c.motion = {};
    c.last = {};
    c.samples[0] = {};
    c.count = 0;
    c.madeCount = 0;
    for (Reader& reader : g_readers)
      if (reader.chan == chan) reader.seen = reader.when = 0;  // a button held all along is no new press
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
constexpr const char* kButtonsPath = "sdmc:/switch/wiisports/buttons.cfg";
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
  constexpr const char* kPath = "sdmc:/switch/wiisports/controls.cfg";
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

// With one Joy-Con boxing still gets a Nunchuk, emulated: without it the game would not start.
bool NunchukShown(const Channel&) { return g_nunchukScene.load(std::memory_order_relaxed); }

// The rule of the game's extension check (8021B560): sport 3, or event 7 of the fitness test, needs the
// Nunchuk and any other refuses it. Read live: the scene archives used before say nothing while the
// menus are up, because baseball's and boxing's are both read at start-up.
void UpdateNunchukNeed() {
  const auto read = [](uint32_t a) {
    uint32_t v = 0;
    return a >= 0x80000000u && Memory::TryRead32(a, v) ? v : 0u;
  };
  const uint32_t title = read(0x804F9810), menu = read(0x804F9A38), fitness = read(0x804F9828);
  bool need = false;
  if (title != 0 && menu != 0 && read(title + 12) == 0)
    need = read(menu + 8) == 2 ? fitness != 0 && read(fitness + 8) == 7 : read(menu + 4) == 3;
  if (g_nunchukScene.exchange(need) != need)
    std::fprintf(stderr, "[wiimote] Nunchuk %s: mode %u sport %u event %u\n", need ? "shown" : "hidden",
                 read(menu + 8), read(menu + 4), fitness ? read(fitness + 8) : 0u);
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

// Autopilot: sdmc:/switch/wiisports/wsports_script.txt plays a Wii Remote with a Nunchuk on channel 0.
// Each line is "seconds x y buttons", buttons in hex, held until the next line; bit 16 is a punch.
// The clock stops while the game loads, so a script timed anywhere works on a slower machine, and the
// reads go through the normal status path with several samples a frame, as real Joy-Cons do.
// A sdmc:/switch/wiisports/wsports_motion.bin (recorded with record_motion 1) replaces the synthetic punch.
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
  std::FILE* f = std::fopen("sdmc:/switch/wiisports/wsports_script.txt", "r");
  if (!f) return;
  ScriptStep s{};
  while (g_scriptLength < 1024 && std::fscanf(f, "%f %f %f %x", &s.time, &s.x, &s.y, &s.buttons) == 4)
    g_script[g_scriptLength++] = s;
  std::fclose(f);
  std::fprintf(stderr, "[auto] script: %u steps\n", g_scriptLength);
  if (std::FILE* m = std::fopen("sdmc:/switch/wiisports/wsports_motion.bin", "rb")) {
    MotionFrame frame;
    while (std::fread(&frame, sizeof(frame), 1, m) == 1) g_motion.push_back(frame);
    std::fclose(m);
    std::fprintf(stderr, "[auto] motion: %zu samples\n", g_motion.size());
  }
}

void RecordSample(const Sample& s) {
  if (!g_settings.recordMotion) return;
  if (!g_motionOut) g_motionOut = std::fopen("sdmc:/switch/wiisports/wsports_motion.bin", "wb");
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

void WriteFloat(uint32_t a, float v);
float ReadFloat(uint32_t a);

// Boxing takes a punch's strength from the whole acceleration, by one rule for both fists. A Nunchuk ends at 2.1 g, so the left
// fist came out weaker than it was; a Joy-Con measures more, so both fists have the remote's limit.
// KPAD's acceleration filter. KPADSetAccParam still runs as the game's own code and leaves its values here.
void FilterSample(Channel& c, uint32_t chan, Sample& s) {
  const uint32_t state = kKpadStateBase + chan * kKpadStateStride;
  float radius = ReadFloat(state + 0x108), sensitivity = ReadFloat(state + 0x10C);
  if (!(sensitivity > 0.0f && sensitivity <= 1.0f && radius >= 0.0f)) radius = 0.0f, sensitivity = 1.0f;
  kpad::Step(c.motion, {s.acc.x, s.acc.y, s.acc.z}, {s.nunchukAcc.x, s.nunchukAcc.y, s.nunchukAcc.z}, radius, sensitivity,
             g_settings.accClamp);
  s.motion = c.motion;
}

// For a read without a new report, and while a menu has the controller: then it stays as the game last saw it. Never no
// sample at all: the game would keep the last status with its button edges, a second press, and boxing puts one of its
// own in the place of the missing one, a fist straight up (8032D74C).
Sample HeldSample(Channel& c, uint32_t chan) {
  Sample s = c.paused ? c.samples[0] : c.last;
  // A second reader or a late radio packet must not run either fist
  // through the filter twice, nor repeat the last impact's speed.
  s.motion.accSpeed = s.motion.nunchukSpeed = 0;
  return s;
}

// Does the game get this sensor turned by half a turn (RightJoyConFrame)?
bool Turned(const Channel& c, int which) {
  const bool left = which == 0 ? c.remoteIsLeft : c.hasNunchuk && !c.remoteIsLeft;
  return left && g_settings.leftAccTurn && which == 1;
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
void TakeMotion(uint32_t chan, Channel& c) {
  const u64 start = armGetSystemTick();
  Remember(chan, c);
  pointing::SampleAge age;
  const size_t got = c.hasRemote ? TakeReports(chan, 0, c.lastSampling, c.reports, &age) : 0;
  const size_t gotNunchuk = c.hasNunchuk ? TakeReports(chan, 1, c.seenNunchuk, c.nunchukReports) : 0;
  const bool anyGrip = c.style & (HidNpadStyleTag_NpadHandheld | HidNpadStyleTag_NpadFullKey);
  const int flip = c.remoteIsLeft ? g_leftAim.load(std::memory_order_relaxed) : 0;
  const bool oneFist = !c.hasNunchuk && NunchukShown(c);
  constexpr float kRadians = kTau / 360.0f;
  // The newest sample is up to 15 ms old, another age every frame: what is shown is brought to the moment of the read.
  const float behind = age.Age(Now());
  for (size_t i = gotNunchuk; i-- > 0;) {
    const HidSixAxisSensorState& other = c.nunchukReports[i].state;
    const HidVector turn = RightJoyConFrame(other.angular_velocity, !c.remoteIsLeft), acc = RightJoyConFrame(other.acceleration, !c.remoteIsLeft);
    c.otherHand.Update({turn.x * kTau, turn.y * kTau, turn.z * kTau}, {acc.x, acc.y, acc.z}, c.nunchukReports[i].dt,
                       [&c] { return AtRest(c.nunchuk); });
    RecordReport(chan, c, c.nunchukReports[i], true);
    c.partner.Add(ToKpad(Hid(c.otherHand.force * -1.0f)));
  }
  // Newest first in the lists; worked through oldest to newest, each with its own time.
  float covered = 0;
  for (size_t i = got; i-- > 0;) {
    const float dt = c.reports[i].dt;
    covered += dt;
    const HidSixAxisSensorState& state = c.reports[i].state;
    const fusion::V3 turn = InHand(state.angular_velocity), acc = InHand(state.acceleration);
    c.tracker.Update({turn.x * kTau, turn.y * kTau, turn.z * kTau}, {acc.x, acc.y, acc.z}, dt, [&c] { return AtRest(c.remote); });
    RecordReport(chan, c, c.reports[i], false);
    if (c.press.Due(c.tracker.rate, dt)) c.recentrePointer = true;
    const fusion::Quat attitude = c.tracker.Attitude();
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
      c.posX = flip & 2 ? -c.pointer.aheadX : c.pointer.aheadX;
      c.posY = flip & 1 ? -c.pointer.aheadY : c.pointer.aheadY;
    }
    Sample s;
    const fusion::V3 felt = c.tracker.useB && InTennis(c.style) ? c.tracker.ForceAt({0, g_settings.sensorAhead, 0}) : c.tracker.force;
    s.acc = ToKpad(RightJoyConFrame(Hid(felt * -1.0f), c.remoteIsLeft));  // without the sensor's own offset
    if (c.hasNunchuk) {
      c.partner.Next(c.prevNunchuk);
      s.nunchukAcc = c.prevNunchuk;
    } else if (oneFist) {
      // Boxing with one Joy-Con: it is the right fist, and the left one while its shoulder is held. The other fist
      // is held as this one is (gravity without the hand's own movement): the game leans the boxer by the mean of
      // both, and a fist lying flat gave half of every dodge. Until 1.1 it got this hand's last frame instead while
      // the shoulder was held, so both fists punched.
      const fusion::V3 up = c.tracker.Up();
      s.nunchukAcc = ToKpad(RightJoyConFrame({-up.x, -up.y, -up.z}, c.remoteIsLeft));
      if (c.hold & kBtnZ) std::swap(s.acc, s.nunchukAcc);
    }
    RecordSample(s);
    s.posX = c.posX;
    s.posY = c.posY;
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
    n.who = Who(chan, c), n.ms = Milliseconds(), n.reports = static_cast<uint8_t>(got), n.mode = 0;
    n.since = static_cast<uint16_t>(std::min<u64>(between / 100'000, 65535)), n.age = static_cast<uint16_t>(behind * 10000);
    n.work = static_cast<uint16_t>(std::min<u64>(armTicksToNs(armGetSystemTick() - start) / 1000, 65535));
    n.ahead = recorder::Short(0.0f * 10000), n.shown = recorder::Pack(c.tracker.Attitude()), n.forward = recorder::Short(0.0f * 10000);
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
    if (g_scriptLength == 0 && c.hasRemote) TakeMotion(chan, c);  // the hand moves on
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
  const u64 pressed = padGetButtonsDown(&c.pad);
  WatchMotionStick(chan, c, held, now);
  if (!c.remoteIsLeft || !(held & HidNpadButton_Down)) {
    c.aimHoldStart = 0;
    c.aimHoldUsed = false;
  } else if (c.aimHoldStart == 0) {
    c.aimHoldStart = now;
  } else if (!c.aimHoldUsed && armTicksToNs(now - c.aimHoldStart) >= 1'500'000'000) {
    c.aimHoldUsed = true;
    static const char* const kNames[4] = {"Left pointer 1/4 (normal)", "Left pointer 2/4 (up-down flipped)",
                                          "Left pointer 3/4 (left-right flipped)", "Left pointer 4/4 (both flipped)"};
    const int mode = (g_leftAim.load() + 1) % 4;
    g_leftAim.store(mode);
    SaveLeftAim(mode);
    c.recentrePointer = true;
    SetToast(kChannels, kNames[mode]);
    std::fprintf(stderr, "[wiimote] left aim %d\n", mode);
  }
  // A pair: the Nunchuk half's stick. One Joy-Con: its own, for the emulated Nunchuk.
  const bool ownStick = !c.hasNunchuk && !(c.style & (HidNpadStyleTag_NpadHandheld | HidNpadStyleTag_NpadFullKey));
  const HidAnalogStickState stick = padGetStickPos(&c.pad, c.remoteIsLeft != ownStick ? 1 : 0);
  c.stickX = stick.x / 32767.0f;
  c.stickY = stick.y / 32767.0f;

  TakeMotion(chan, c);
  if (!due || (c.batch % 120) != 1 || !c.works) return;
  // Every two seconds and every player, with the acceleration as the game gets it (kpad) beside the raw Joy-Con one.
  const Sample& s = c.last;
  const HidSixAxisSensorState raw = c.reports.empty() ? HidSixAxisSensorState{} : c.reports[0].state;
  const fusion::V3 b = c.tracker.bias * (360.0f / kTau);
  std::fprintf(stderr, "[wiimote] chan %u%s batch %u held 0x%llx hold 0x%x pos %.2f %.2f kpad %.2f %.2f %.2f rate %.3f %.3f acc %.2f %.2f %.2f bias %.2f %.2f %.2f deg/s\n",
               chan, c.remoteIsLeft ? "L" : "R", c.batch, static_cast<unsigned long long>(held), c.hold, c.posX, c.posY,
               s.motion.acc.x, s.motion.acc.y, s.motion.acc.z, raw.angular_velocity.x, raw.angular_velocity.z,
               raw.acceleration.x, raw.acceleration.y, raw.acceleration.z, b.x, b.y, b.z);
  if (c.batch % 600 != 1) return;
  std::fprintf(stderr, "[wiimote] chan %u reads %u repeated %u samples %u, reports lost %llu + %llu, other hand waiting %zu dropped %llu, work %.0f us a time, worst %.0f\n",
               chan, c.reads, c.repeats, c.given, static_cast<unsigned long long>(g_rings[chan][0].lost),
               static_cast<unsigned long long>(g_rings[chan][1].lost), c.partner.Waiting(),
               static_cast<unsigned long long>(c.partner.dropped), armTicksToNs(c.workTicks) / 1000.0 / c.works,
               armTicksToNs(c.worstTicks) / 1000.0);
  c.reads = c.repeats = c.given = c.works = 0;
  c.workTicks = c.worstTicks = 0;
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
// What a very late frame has too many of (80 ms) comes with the next one, so a swing keeps its middle; only the
// pointer and the buttons are always the newest.
void Deliver(uint32_t chan, Channel& c, Reader& reader) {
  const u64 now = armGetSystemTick();
  const u64 fresh = std::min<u64>(c.madeCount - std::min(reader.seen, c.madeCount), c.paused ? 0 : 2 * kMaxSamples);
  const u64 taken = std::min<u64>(fresh, kMaxSamples), end = c.madeCount - (fresh - taken);
  reader.when = now;
  reader.seen = end;
  ++c.reads;
  if (fresh == 0) {
    c.samples[0] = HeldSample(c, chan);
    c.count = 1;
    ++c.repeats;
  } else {
    c.count = static_cast<uint32_t>(taken);
    for (uint32_t i = 0; i < c.count; ++i) c.samples[i] = c.made[(end - 1 - i) % c.made.size()];
    c.samples[0].posX = c.last.posX;
    c.samples[0].posY = c.last.posY;
    c.given += c.count;
  }
  if (g_settings.fakeMotion == 2) c.count = 1;
  if (g_settings.fakeMotion == 1) FakeSwing(c, chan, now);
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
}

}  // namespace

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
    // Sleep mode freezes every thread, this one included, and the focus state never changes: run63
    // woke after 72 min, saw "no frame for 4315 s" before the first new frame and aborted. A loop that
    // took far longer than its half second means the console slept; wait for the next frame again.
    const bool slept = lastLoopMs != 0 && now - lastLoopMs > 3000;
    lastLoopMs = now;
    if (slept) {
      armed = false;
      warned = 0;
      lastProgressMs = now;
      std::fprintf(stderr, "[diag] console resumed (watchdog paused until the next frame)\n");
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
    if (queued && now - lastProgressMs < kCompileProgressMs) continue;
    if (since > kWarnMs && warned == 0) {
      warned = 1;
      std::fprintf(stderr, "[diag] no frame for %lld ms\n", static_cast<long long>(since));
      // Not the guest thread list: it changes while it is read from this thread, which crashed the game.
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
  if (std::FILE* f = std::fopen("sdmc:/switch/wiisports/motion.txt", "w")) {  // how good the radio was: about 200 reports a second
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
      if (c.hasNunchuk) Keep(c.nunchuk.player_number, KindOf(c.style, !c.remoteIsLeft, true), c.otherHand);
    }
    for (const auto& e : g_learnt.entries) {
      if (e.when == 0) continue;
      const fusion::V3 o = e.level.offset, k = e.level.Gain();
      static const char* const kKinds[5] = {"left Joy-Con", "right Joy-Con", "Pro Controller", "handheld", "left Joy-Con as Nunchuk"};
      std::fprintf(f, "%s, player number %u: accelerometer zero %.3f %.3f %.3f g, gyro gain %.3f %.3f %.3f\n", kKinds[std::min(e.kind, 4u)], e.player,
                   o.x, o.y, o.z, k.x, k.y, k.z);
    }
    std::fclose(f);
  }
  if (g_resetAssignment) ResetAssignment();
  RestoreGpuProfile();
  RestoreCpu();
  stopped = true;
}

// perf_diag.cpp tells every file the game reads.
extern "C" void WsportsSceneFile(const char* path) {
  if (path == nullptr || std::strstr(path, "Common/") != nullptr) return;
  const char* scene = std::strstr(path, "/RP");
  if (scene == nullptr || std::strncmp(scene + 6, "Scene/", 6) != 0) return;
  g_tennis.store(std::strncmp(scene + 3, "Tns", 3) == 0, std::memory_order_relaxed);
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
    recorder::Start("wiisports", "3.0.1", g_settings.recordMb);
    LoadButtons();
    ApplyGpuProfile("start");
    LoadGrip();
    LoadLeftAim();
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
  UpdateNunchukNeed();
  Step(chan, read);
  const Channel& c = g_channels[chan];
  if (!c.hasRemote) return false;
  *type = NunchukShown(c) ? kDevFreestyle : kDevCore;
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
  Deliver(chan, c, reader);
  const uint32_t n = std::min({len, kMaxSamples, c.count});
  // KPAD works the buttons out once per read and gives every sample the same edges (its default mode, which neither
  // game changes). Baseball's VS screen does not look at the newest sample: with the edges only there it saw a press
  // just when a read happened to hold a single one.
  const uint32_t trig = c.hold & ~reader.prevHold, release = reader.prevHold & ~c.hold;
  for (uint32_t i = 0; i < n; ++i) {
    // Every press the game is handed, with the guest code that asked (baseball's VS screen ignored
    // presses that the 2-second batch log could not show, run61).
    static uint32_t pressLines = 0;
    if (i == 0 && trig != 0 && pressLines < 1500) {
      ++pressLines;
      const Vec& k = c.samples[0].acc;
      std::fprintf(stderr, "[kpad] chan %u%s trig 0x%x hold 0x%x buf 0x%08x n %u lr 0x%08x dev %s kpad %.2f %.2f %.2f\n", chan,
                   c.remoteIsLeft ? "L" : "R", trig, c.hold, buf, n, GetPersistentCpuContext().lr,
                   NunchukShown(c) ? "nunchuk" : "core", k.x, k.y, k.z);
    }
    WriteStatus(buf + i * kStatusSize, c, c.samples[i], i + 1 < n ? &c.samples[i + 1] : nullptr, trig, release);
  }
  reader.prevHold = c.hold;
  if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(kKpadErrNone));
  return static_cast<int32_t>(n);
}
PPC_NATIVE_OVERRIDE(800DB150, KPADReadEx_HLE, int32_t,
                    (uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t keepLast),
                    (chan, buf, len, errPtr, keepLast));

// WPADInit is replaced, so the control blocks this getter reads do not exist.
extern "C" uint32_t WPADIsDpdEnabled_HLE(uint32_t chan) {
  uint32_t type = 0;
  return WsportsProbe(chan, &type) ? 1u : 0u;
}
PPC_NATIVE_OVERRIDE(800E5A80, WPADIsDpdEnabled_HLE, uint32_t, (uint32_t chan), (chan));

// dvd.cpp, every disc read. The Nunchuk no longer follows it (UpdateNunchukNeed).

// perf.cfg decides how GXDrawDone waits. Up to 1.7 + and - pressed together changed the thread layout, a leftover test.
extern "C" int WsportsDrawDoneMode() { return -1; }
