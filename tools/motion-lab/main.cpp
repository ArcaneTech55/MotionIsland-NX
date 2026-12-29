// MotionIsland Lab: shows and records what a Joy-Con really reports, for the questions a PC cannot answer:
//   - how far the gyro drifts with each of the system's own drift corrections, and next to the system's own fusion;
//   - whether the rest test of the games takes a hand for a table, or a table for a hand.
// Same headers as the games (source/motion). No game code, no game data.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
#include <switch.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include "motion_fusion.h"
#include "motion_pointing.h"
#include "sensor_reader.h"

namespace {
constexpr float kTau = 6.28318531f, kDegrees = 57.29578f;
constexpr const char* kFolder = "sdmc:/switch/motionisland-lab";
const char* const kDrift[3] = {"loose", "standard", "tight"};

inline double Now() { return armTicksToNs(armGetSystemTick()) * 1e-9; }

void At(int row, int col, const char* format, ...) {
  char text[128];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  std::printf("\x1b[%d;%dH%s", row, col, text);
}

struct Lab {
  PadState pad;
  HidSixAxisSensorHandle handle{};
  bool started = false, right = false;
  u32 style = 0;
  int npad = HidNpadIdType_No1, drift = 0;  // the games' own choice
  s64 last = -1;
  fusion::Tracker tracker;
  pointing::SampleAge age;
  pointing::Pointer pointer;
  HidSixAxisSensorState raw{};
  fusion::Quat start;
  HidDirectionState nativeStart{};
  u64 samples = 0, missed = 0, invented = 0, measured = 0;
  std::FILE* record = nullptr;
  int records = 0;
  // The table test: 20 s with each correction.
  int test = -1;
  double testFrom = 0;
  fusion::V3 sum, first;
  int counted = 0;
  bool stirred = false;
  std::string results[3];

  void Attach() {
    const u32 now = padGetStyleSet(&pad), sides = padGetAttributes(&pad);
    const int id = now & HidNpadStyleTag_NpadHandheld ? HidNpadIdType_Handheld : HidNpadIdType_No1;
    if (started && now == style && id == npad) return;
    if (started) hidStopSixAxisSensor(handle);
    started = false;
    style = now;
    npad = id;
    HidSixAxisSensorHandle h[2]{};
    Result rc = 1;
    if (now & HidNpadStyleTag_NpadJoyDual) {
      rc = hidGetSixAxisSensorHandles(h, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual);
      right = sides & HidNpadAttribute_IsRightConnected;
      handle = h[right ? 1 : 0];
    } else if (now & HidNpadStyleTag_NpadJoyRight) {
      rc = hidGetSixAxisSensorHandles(&handle, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyRight), right = true;
    } else if (now & HidNpadStyleTag_NpadJoyLeft) {
      rc = hidGetSixAxisSensorHandles(&handle, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyLeft), right = false;
    } else if (now & HidNpadStyleTag_NpadFullKey) {
      rc = hidGetSixAxisSensorHandles(&handle, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey), right = false;
    } else if (now & HidNpadStyleTag_NpadHandheld) {
      rc = hidGetSixAxisSensorHandles(&handle, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld), right = false;
    }
    if (R_FAILED(rc) || R_FAILED(hidStartSixAxisSensor(handle))) return;
    started = true;
    Reset();
  }
  // As in the games: the system must agree that it lies still; if it cannot say, our own test decides.
  bool AtRest() const {
    bool rest = false;
    return R_FAILED(hidIsSixAxisSensorAtRest(handle, &rest)) || rest;
  }
  void Reset() {
    hidSetGyroscopeZeroDriftMode(handle, static_cast<HidGyroscopeZeroDriftMode>(drift));
    tracker = {};
    age = {};
    pointer = {};
    last = -1;
    samples = missed = invented = measured = 0;
  }
  void Centre() {
    start = tracker.Attitude();
    nativeStart = raw.direction;
    pointer.Centre(start, true, false);
  }
  void Read() {
    if (!started) return;
    HidSixAxisSensorState states[16];
    const HidNpadSixAxisSensorLifo* list = sensor::ListOf(handle);
    const size_t n = list == nullptr ? 0 : sensor::Newest(*list, states, 16, last >= 0 ? last : 0);
    bool fresh = false;
    for (size_t i = n; i-- > 0;) {
      const HidSixAxisSensorState& s = states[i];
      if (last >= 0 && static_cast<s64>(s.sampling_number) <= last) continue;
      if (last >= 0) missed += static_cast<s64>(s.sampling_number) - last - 1;
      const float dt = s.delta_time > 0 && s.delta_time < 100'000'000 ? s.delta_time * 1e-9f : 0.005f;
      last = s.sampling_number;
      raw = s;
      ++samples;
      invented += (s.attributes & HidSixAxisSensorAttribute_IsInterpolated) != 0;
      fusion::V3 w{s.angular_velocity.x * kTau, s.angular_velocity.y * kTau, s.angular_velocity.z * kTau};
      fusion::V3 a{s.acceleration.x, s.acceleration.y, s.acceleration.z};
      if (test >= 0) Weigh(w);
      tracker.Update(w, a, dt, [this] { return AtRest() && ++measured; });
      age.Take(dt);
      fresh = true;
      if (!pointer.placed && tracker.seconds > 0.3f) Centre();
      if (pointer.placed) pointer.Update(tracker, dt, 35 / kDegrees, 25 / kDegrees, 0);
      if (record) {
        const fusion::Quat q = tracker.Attitude();
        const auto& d = s.direction;
        std::fprintf(record, "s,%.6f,%llu,%.6f,%u,%.6f,%.6f,%.6f,%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\n",
                     Now(), static_cast<unsigned long long>(s.sampling_number), dt, s.attributes, s.angular_velocity.x,
                     s.angular_velocity.y, s.angular_velocity.z, s.acceleration.x, s.acceleration.y, s.acceleration.z, q.w, q.x, q.y, q.z,
                     d.direction[0][0], d.direction[0][1], d.direction[0][2], d.direction[1][0], d.direction[1][1], d.direction[1][2],
                     d.direction[2][0], d.direction[2][1], d.direction[2][2]);
      }
    }
    if (fresh) age.Arrived(Now());
  }
  void Record() {
    if (record) {
      std::fclose(record);
      record = nullptr;
      return;
    }
    mkdir(kFolder, 0777);
    char path[96];
    do std::snprintf(path, sizeof(path), "%s/motion-%02d.csv", kFolder, ++records);
    while (records < 99 && access(path, F_OK) == 0);
    record = std::fopen(path, "w");
    if (record)
      std::fprintf(record, "# MotionIsland Lab. s: time,number,dt,attributes,gyro xyz (turns/s),acc xyz (g),our quaternion wxyz,the system's direction (9)\n"
                           "# system drift correction: %s\n",
                   kDrift[drift]);
  }
  // The first 5 s after a change are for the system to settle.
  void Weigh(fusion::V3 w) {
    const double t = Now() - testFrom;
    if (fusion::Norm(w - tracker.bias) > 0.10f) stirred = true;
    if (t > 5) sum = sum + w, ++counted;
  }
  void Test() {
    if (test < 0) return;
    if (Now() - testFrom < 20) return;
    const fusion::V3 mean = sum * (kDegrees / std::max(counted, 1));
    char text[96];
    std::snprintf(text, sizeof(text), "%-8s left over %+.3f %+.3f %+.3f deg/s%s", kDrift[test], mean.x, mean.y, mean.z, stirred ? "  (it was moved)" : "");
    results[test] = text;
    if (++test > 2) {
      test = -1;
      drift = 0;
      mkdir(kFolder, 0777);
      if (std::FILE* f = std::fopen((std::string(kFolder) + "/table-test.txt").c_str(), "a")) {
        std::fprintf(f, "%s Joy-Con\n%s\n%s\n%s\n", right ? "right" : "left", results[0].c_str(), results[1].c_str(), results[2].c_str());
        std::fclose(f);
      }
      Reset();
      return;
    }
    Begin(test);
  }
  void Begin(int which) {
    test = drift = which;
    testFrom = Now();
    sum = {};
    counted = 0;
    stirred = false;
    Reset();
  }
  // How far each fusion says the hand has turned since the stick click. The size of a turn is the same number whichever
  // axes and order the system's matrix uses, which is not documented.
  float NativeTurn() const {
    float trace = 0;
    for (int i = 0; i < 3; ++i)
      for (int k = 0; k < 3; ++k) trace += raw.direction.direction[i][k] * nativeStart.direction[i][k];
    return std::acos(std::clamp((trace - 1) * 0.5f, -1.0f, 1.0f)) * kDegrees;
  }
  float OurTurn() const {
    const fusion::Quat q = tracker.Attitude();
    return 2 * std::acos(std::min(std::fabs(q.w * start.w + q.x * start.x + q.y * start.y + q.z * start.z), 1.0f)) * kDegrees;
  }
  void Draw() {
    consoleClear();
    At(1, 1, "MotionIsland Lab    %s Joy-Con    + leaves", started ? right ? "right" : "left / other" : "no");
    At(2, 1, "Stick click: centre   X: system drift correction (%s)   Y: %s", kDrift[drift], record ? "STOP RECORDING" : "record");
    At(3, 1, "Minus: table test, 60 s");
    const fusion::V3 b = tracker.bias * kDegrees, off = tracker.filter.offset;
    const float g = std::sqrt(raw.acceleration.x * raw.acceleration.x + raw.acceleration.y * raw.acceleration.y + raw.acceleration.z * raw.acceleration.z);
    At(6, 1, "samples %llu  missed %llu  made up by the system %llu  newest %.1f ms old", static_cast<unsigned long long>(samples),
       static_cast<unsigned long long>(missed), static_cast<unsigned long long>(invented), age.Age(Now()) * 1000);
    At(7, 1, "acceleration %.3f g (still: 1.000)  sensor off by %+.3f %+.3f %+.3f g%s", g, off.x, off.y, off.z, tracker.filter.level.Sure() && fusion::Norm(tracker.filter.level.offset) > 0.1f ? "  RECALIBRATE IT" : "");
    At(8, 1, "gyro error found %+.3f %+.3f %+.3f deg/s", b.x, b.y, b.z);
    At(9, 1, "turned since the centre: ours %6.2f   the system's %6.2f degrees", OurTurn(), NativeTurn());
    At(10, 1, "pointer %+.2f %+.2f", pointer.x, pointer.y);
    if (test >= 0) At(11, 1, "TABLE TEST: leave it lying. %s, %2.0f s left", kDrift[test], 20 - (Now() - testFrom));
    At(12, 1, "at rest: ours %s, the system %s   gyro error measured %llu times (in the hand it must stay 0)", tracker.rest.still > 0.5f ? "yes" : "no ",
       started && AtRest() ? "yes" : "no ", static_cast<unsigned long long>(measured));
    for (int i = 0; i < 3; ++i) if (!results[i].empty()) At(14 + i, 1, "%s", results[i].c_str());
  }
  bool Step() {
    padUpdate(&pad);
    const u64 down = padGetButtonsDown(&pad);
    if (down & HidNpadButton_Plus) return false;
    Attach();
    if (down & (HidNpadButton_StickL | HidNpadButton_StickR)) Centre();
    if (test < 0) {
      if (down & HidNpadButton_X) drift = (drift + 1) % 3, Reset();
      if (down & HidNpadButton_Minus) Begin(0);
    }
    if (down & HidNpadButton_Y) Record();
    Read();
    Test();
    return true;
  }
};
Lab g_lab;
}  // namespace

int main() {
  consoleInit(nullptr);
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&g_lab.pad);
  for (int frame = 0; appletMainLoop() && g_lab.Step(); ++frame) {
    if (frame % 3 == 0) g_lab.Draw();
    consoleUpdate(nullptr);
  }
  if (g_lab.record) std::fclose(g_lab.record);
  if (g_lab.started) hidStopSixAxisSensor(g_lab.handle);
  consoleExit(nullptr);
  return 0;
}
