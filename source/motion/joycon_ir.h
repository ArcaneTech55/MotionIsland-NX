// WuhuMotion NX: the right Joy-Con's infrared camera, read by a thread of its own (libnx irs).
// Copyright (C) 2026 WuhuMotion NX contributors. GPL-3.0-only.
//
// The camera's own lamps stay off and its filter against outside light is off too: the sensor bar is the outside light.
// The system groups bright pixels for us (ClusteringProcessor), so a picture is at most sixteen dots, not 77 KB.
// Starting the camera can take a second over the radio. That is why this is not done on the gyro's thread.
#pragma once
#include <atomic>
#include <cstdio>
#include <switch.h>
#include "sensor_bar.h"

namespace joycon_ir {
constexpr int kPlayers = 4;
enum State : int { kOff, kStarting, kRunning, kNoCamera, kFirmware, kFailed };
inline const char* Name(int s) {
  static const char* const names[] = {"off", "starting", "running", "no IR camera", "Joy-Con needs an update", "failed"};
  return names[s];
}
struct Options { u32 exposureUs = 300, gain = 8, light = 60, pixels = 1; double delay = 0.012; };
struct Picture { bar::Dot dots[16]; int count = 0; double time = 0; };

inline double Now() { return static_cast<double>(armTicksToNs(armGetSystemTick())) * 1e-9; }

class Cameras {
 public:
  Options options;
  std::atomic<int> state[kPlayers]{};
  std::atomic<u32> result{0};
  // The npad whose right Joy-Con this player holds, or -1. Any thread.
  void Want(int player, int npad) {
    want_[player] = npad;
    if (npad >= 0 && !started_.exchange(true)) {
      mutexInit(&lock_);
      ueventCreate(&stop_, false);
      if (R_FAILED(threadCreate(&thread_, Main, this, nullptr, 0x8000, 0x2D, -2)) || R_FAILED(threadStart(&thread_))) started_ = false;
      else running_ = true;
    }
  }
  // Starts the camera once more, with the options as they are now.
  void Again(int player) { again_[player] = true; }
  // The pictures since the last call, oldest first.
  int Take(int player, Picture* out, int most) {
    if (!running_) return 0;
    mutexLock(&lock_);
    Line& l = lines_[player];
    if (l.put - l.got > kKept) l.got = l.put - kKept;
    int n = 0;
    while (l.got < l.put && n < most) out[n++] = l.ring[l.got++ % kKept];
    mutexUnlock(&lock_);
    return n;
  }
  // Before the hid service closes. Waits at most half a second: the radio may not answer.
  void Stop() {
    if (!running_.exchange(false)) return;
    ending_ = true;
    ueventSignal(&stop_);
    if (thread_.handle != threadGetCurHandle()) waitSingleHandle(thread_.handle, 500'000'000);
  }

 private:
  static constexpr u32 kKept = 8;
  struct Line { Picture ring[kKept]; u32 put = 0, got = 0; };
  Line lines_[kPlayers];
  std::atomic<int> want_[kPlayers]{-1, -1, -1, -1};
  std::atomic<bool> again_[kPlayers]{};
  std::atomic<bool> started_{false}, running_{false}, ending_{false};
  Mutex lock_{};
  UEvent stop_{};
  Thread thread_{};

  State Begin(int npad, IrsIrCameraHandle& handle) {
    Result rc = irsGetIrCameraHandle(&handle, static_cast<HidNpadIdType>(npad));
    if (R_FAILED(rc)) return result = rc, kFailed;
    IrsIrCameraStatus status{};
    rc = irsGetIrCameraStatus(handle, &status);
    if (R_FAILED(rc)) return result = rc, kFailed;
    if (status != IrsIrCameraStatus_Available) return kNoCamera;
    bool old = false;
    if (R_SUCCEEDED(irsCheckFirmwareUpdateNecessity(handle, &old)) && old) return kFirmware;
    IrsClusteringProcessorConfig c;
    irsGetClusteringProcessorDefaultConfig(&c);
    c.exposure_time = static_cast<u64>(std::clamp(options.exposureUs, 7u, 600u)) * 1000;
    c.light_target = 3;  // its own lamps off
    c.gain = std::clamp(options.gain, 1u, 16u);
    c.is_negative_image_used = 0;
    c.window_of_interest = {0, 0, 320, 240};
    c.object_pixel_count_min = options.pixels;
    c.object_pixel_count_max = 4000;
    c.object_intensity_min = std::min(options.light, 255u);
    c.is_external_light_filter_enabled = 0;
    rc = irsRunClusteringProcessor(handle, &c);
    if (R_FAILED(rc)) return result = rc, kFailed;
    return kRunning;
  }
  static void Main(void* arg) { static_cast<Cameras*>(arg)->Loop(); }
  void Loop() {
    bool open = false;
    int now[kPlayers] = {-1, -1, -1, -1};
    IrsIrCameraHandle handle[kPlayers]{};
    s64 last[kPlayers]{};
    u64 retry[kPlayers]{}, heard[kPlayers]{};
    while (!ending_) {
      for (int p = 0; p < kPlayers && !ending_; ++p) {
        const int want = want_[p];
        const u64 tick = armGetSystemTick();
        if (again_[p].exchange(false) && want == now[p] && want >= 0) state[p] = kStarting, retry[p] = 0;
        if (want != now[p]) {
          if (now[p] >= 0 && state[p] == kRunning) irsStopImageProcessor(handle[p]);
          now[p] = want;
          retry[p] = 0;
          last[p] = -1;
          state[p] = want >= 0 ? kStarting : kOff;
        }
        if (now[p] < 0) continue;
        if (state[p] != kRunning) {
          if (tick < retry[p]) continue;
          retry[p] = tick + armNsToTicks(3'000'000'000ull);
          if (!open) {
            const Result rc = irsInitialize();
            open = R_SUCCEEDED(rc);
            if (!open) { result = rc; state[p] = kFailed; continue; }
          }
          state[p] = Begin(now[p], handle[p]);
          heard[p] = tick;
          std::fprintf(stderr, "[ir] player %d npad %d: %s (0x%x)\n", p + 1, now[p], Name(state[p]), result.load());
          continue;
        }
        IrsClusteringProcessorState got[5];
        s32 count = 0;
        if (R_FAILED(irsGetClusteringProcessorStates(handle[p], got, 5, &count))) count = 0;
        // A Joy-Con that slept or reconnected forgets its camera.
        if (tick > heard[p] && armTicksToNs(tick - heard[p]) > 4'000'000'000ull) state[p] = kStarting, last[p] = -1;
        const double when = Now() - options.delay;
        // Newest first, as the system's other sensors give them; sorted by number, whichever it is.
        std::sort(got, got + count, [](const auto& a, const auto& b) { return a.sampling_number < b.sampling_number; });
        for (s32 i = 0; i < count; ++i) {
          if (got[i].sampling_number <= last[p]) continue;
          last[p] = got[i].sampling_number;
          heard[p] = tick;
          Picture pic;
          pic.time = when;
          pic.count = std::min<int>(got[i].object_count, 16);
          for (int k = 0; k < pic.count; ++k) {
            const IrsClusteringData& d = got[i].data[k];
            pic.dots[k] = {d.centroid_x, d.centroid_y, d.average_intensity, static_cast<int>(d.pixel_count)};
          }
          mutexLock(&lock_);
          Line& l = lines_[p];
          l.ring[l.put++ % kKept] = pic;
          mutexUnlock(&lock_);
        }
      }
      waitSingle(waiterForUEvent(&stop_), 5'000'000);
    }
    for (int p = 0; p < kPlayers; ++p)
      if (now[p] >= 0 && state[p] == kRunning) irsStopImageProcessorAsync(handle[p]);
    if (open) irsExit();
  }
};
}  // namespace joycon_ir
