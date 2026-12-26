// WuhuMotion Lab: shows and records what a Joy-Con really reports, for the questions a PC cannot answer:
//   - how far the gyro drifts with each of the system's own drift corrections, and next to the system's own fusion;
//   - whether the right Joy-Con's infrared camera sees a sensor bar, how far away, and how the picture lies.
// Same headers as the games (source/motion). No game code, no game data.
// Copyright (C) 2026 WuhuMotion NX contributors. GPL-3.0-only.
#include <switch.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include "joycon_ir.h"
#include "motion_fusion.h"
#include "motion_pointing.h"
#include "sensor_bar.h"

namespace {
constexpr float kTau = 6.28318531f, kDegrees = 57.29578f;
constexpr const char* kFolder = "sdmc:/switch/wuhumotion-lab";
const char* const kDrift[3] = {"loose", "standard", "tight"};
const char* const kPlace[3] = {"off", "bar above the TV", "bar below the TV"};
constexpr int kLeft = 1, kTop = 14, kWide = 62, kHigh = 24;  // the camera's picture, in characters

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
  bool started = false, right = false, turned = false;  // turned: the camera's edge faces the TV
  u32 style = 0;
  int npad = HidNpadIdType_No1, drift = 0;
  s64 last = -1;
  fusion::Tracker tracker;
  pointing::SampleAge age;
  pointing::Pointer pointer;
  bar::Tracker bar;
  joycon_ir::Cameras cameras;
  joycon_ir::Picture picture;
  HidSixAxisSensorState raw{};
  fusion::Quat start;
  HidDirectionState nativeStart{};
  u64 samples = 0, missed = 0, invented = 0, pictures = 0;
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
    cameras.Want(0, -1);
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
    cameras.Want(0, right ? npad : -1);
  }
  void Reset() {
    hidSetGyroscopeZeroDriftMode(handle, static_cast<HidGyroscopeZeroDriftMode>(drift));
    tracker = {};
    age = {};
    pointer = {};
    bar.history = {};
    bar.seen = false;
    last = -1;
    samples = missed = invented = 0;
  }
  void Centre() {
    start = tracker.Attitude();
    nativeStart = raw.direction;
    pointer.Centre(start, true, false);
    if (turned) bar.Calibrate(pointer, joycon_ir::Now());
  }
  void Read() {
    if (!started) return;
    HidSixAxisSensorState states[16];
    const size_t n = hidGetSixAxisSensorStates(handle, states, 16);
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
      if (turned) w = bar::CameraGrip(w), a = bar::CameraGrip(a);
      tracker.Update(w, a, dt);
      age.Take(dt);
      fresh = true;
      bar.history.Add(age.device + age.least, tracker.Attitude());
      if (!pointer.placed && tracker.seconds > 0.3f) Centre();
      if (pointer.placed) pointer.Update(tracker, dt, 35 / kDegrees, 25 / kDegrees, 0);
      if (record) {
        const fusion::Quat q = tracker.Attitude();
        const auto& d = s.direction;
        std::fprintf(record, "s,%.6f,%llu,%.6f,%u,%.6f,%.6f,%.6f,%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\n",
                     joycon_ir::Now(), static_cast<unsigned long long>(s.sampling_number), dt, s.attributes, s.angular_velocity.x,
                     s.angular_velocity.y, s.angular_velocity.z, s.acceleration.x, s.acceleration.y, s.acceleration.z, q.w, q.x, q.y, q.z,
                     d.direction[0][0], d.direction[0][1], d.direction[0][2], d.direction[1][0], d.direction[1][1], d.direction[1][2],
                     d.direction[2][0], d.direction[2][1], d.direction[2][2]);
      }
    }
    if (fresh) age.Arrived(joycon_ir::Now());
    joycon_ir::Picture news[4];
    const int got = cameras.Take(0, news, 4);
    for (int i = 0; i < got; ++i) {
      ++pictures;
      picture = news[i];
      if (turned) bar.Look(picture.dots, picture.count, picture.time);
      if (record) {
        std::fprintf(record, "p,%.6f,%d", picture.time, picture.count);
        for (int k = 0; k < picture.count; ++k)
          std::fprintf(record, ",%.2f,%.2f,%.1f,%d", picture.dots[k].u, picture.dots[k].v, picture.dots[k].light, picture.dots[k].pixels);
        std::fputc('\n', record);
      }
    }
    if (turned) bar.Guide(pointer, 1.0f / 60, joycon_ir::Now());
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
      std::fprintf(record, "# WuhuMotion Lab. s: time,number,dt,attributes,gyro xyz (turns/s),acc xyz (g),our quaternion wxyz,the system's direction (9)\n"
                           "# p: time of the infrared picture,dots,then for each u,v,light,pixels\n# system drift correction: %s, camera edge to the TV: %d\n",
                   kDrift[drift], turned);
  }
  // The first 5 s after a change are for the system to settle.
  void Weigh(fusion::V3 w) {
    const double t = joycon_ir::Now() - testFrom;
    if (fusion::Norm(w - tracker.bias) > 0.10f) stirred = true;
    if (t > 5) sum = sum + w, ++counted;
  }
  void Test() {
    if (test < 0) return;
    if (joycon_ir::Now() - testFrom < 20) return;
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
    testFrom = joycon_ir::Now();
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
    const auto& o = cameras.options;
    consoleClear();
    At(1, 1, "WuhuMotion Lab    %s Joy-Con    + leaves", started ? right ? "right" : "left / other" : "no");
    At(2, 1, "Stick click: centre   X: system drift correction (%s)   Y: %s", kDrift[drift], record ? "STOP RECORDING" : "record");
    At(3, 1, "A: camera edge to the TV (%s)   B: %s   Minus: table test, 60 s", turned ? "yes" : "no", kPlace[static_cast<int>(bar.Where())]);
    At(4, 1, "Stick up/down: light needed (%u)   left/right: gain (%u)", o.light, o.gain);
    const fusion::V3 b = tracker.bias * kDegrees, off = tracker.filter.offset;
    const float g = std::sqrt(raw.acceleration.x * raw.acceleration.x + raw.acceleration.y * raw.acceleration.y + raw.acceleration.z * raw.acceleration.z);
    At(6, 1, "samples %llu  missed %llu  made up by the system %llu  newest %.1f ms old", static_cast<unsigned long long>(samples),
       static_cast<unsigned long long>(missed), static_cast<unsigned long long>(invented), age.Age(joycon_ir::Now()) * 1000);
    At(7, 1, "acceleration %.3f g (still: 1.000)  sensor off by %+.3f %+.3f %+.3f g%s", g, off.x, off.y, off.z, tracker.filter.Faulty() ? "  RECALIBRATE IT" : "");
    At(8, 1, "gyro error found %+.3f %+.3f %+.3f deg/s", b.x, b.y, b.z);
    At(9, 1, "turned since the centre: ours %6.2f   the system's %6.2f degrees", OurTurn(), NativeTurn());
    At(10, 1, "pointer %+.2f %+.2f", pointer.x, pointer.y);
    if (test >= 0) At(11, 1, "TABLE TEST: leave it lying. %s, %2.0f s left", kDrift[test], 20 - (joycon_ir::Now() - testFrom));
    At(12, 1, "infrared: %s (0x%x)  pictures %llu  dots %d  camera %s  bar %s", joycon_ir::Name(cameras.state[0]), cameras.result.load(),
       static_cast<unsigned long long>(pictures), picture.count, bar.camera.learnt ? "learnt" : "not learnt", bar.seen ? "FOUND" : "-");
    if (bar.camera.learnt) At(13, 1, "ray = %.5f %.5f / %.5f %.5f   lights %.1f degrees apart", bar.camera.a, bar.camera.b, bar.camera.c, bar.camera.d, bar.apart * kDegrees);
    for (int row = 0; row <= kHigh; row += kHigh) At(kTop + row, kLeft, "+%s+", std::string(kWide, '-').c_str());
    for (int row = 1; row < kHigh; ++row) At(kTop + row, kLeft, "|"), At(kTop + row, kLeft + kWide + 1, "|");
    for (int i = 0; i < picture.count; ++i) {
      const bar::Dot& d = picture.dots[i];
      const int col = kLeft + 1 + std::clamp(static_cast<int>(d.u / 320 * kWide), 0, kWide - 1);
      const int row = kTop + 1 + std::clamp(static_cast<int>(d.v / 240 * (kHigh - 1)), 0, kHigh - 2);
      At(row, col, "%c", d.pixels > 100 ? '@' : d.pixels > 15 ? 'O' : 'o');
      if (i < 9) At(kTop + 1 + i, kLeft + kWide + 3, "%3.0f %3.0f %3.0f", d.u, d.v, d.light);
    }
    for (int i = 0; i < 3; ++i) if (!results[i].empty()) At(kTop + kHigh + 1 + i, 1, "%s", results[i].c_str());
  }
  bool Step() {
    padUpdate(&pad);
    const u64 down = padGetButtonsDown(&pad);
    if (down & HidNpadButton_Plus) return false;
    Attach();
    if (down & (HidNpadButton_StickL | HidNpadButton_StickR)) Centre();
    if (test < 0) {
      if (down & HidNpadButton_X) drift = (drift + 1) % 3, Reset();
      if (down & HidNpadButton_A) turned = !turned, Reset();
      if (down & HidNpadButton_B) bar.SetPlace(static_cast<bar::Place>((static_cast<int>(bar.Where()) + 1) % 3));
      if (down & HidNpadButton_Minus) Begin(0);
    }
    if (down & HidNpadButton_Y) Record();
    auto& o = cameras.options;
    const u32 light = o.light, gain = o.gain;
    if (down & HidNpadButton_AnyUp) o.light = std::min(o.light + 20, 250u);
    if (down & HidNpadButton_AnyDown) o.light = o.light > 20 ? o.light - 20 : 1;
    if (down & HidNpadButton_AnyRight) o.gain = std::min(o.gain + 1, 16u);
    if (down & HidNpadButton_AnyLeft) o.gain = std::max(o.gain, 2u) - 1;
    if (o.light != light || o.gain != gain) cameras.Again(0);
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
  g_lab.cameras.Stop();
  if (g_lab.started) hidStopSixAxisSensor(g_lab.handle);
  consoleExit(nullptr);
  return 0;
}
