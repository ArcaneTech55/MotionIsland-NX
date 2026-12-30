// MotionIsland NX: records the hands while a game runs, also while nothing moves, to look at on a PC (tools/motion_report.py).
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
//
// The game's thread copies a few dozen bytes per report into a ring of fixed size and never waits: when the ring is full the
// record is dropped and counted. A thread of its own writes to the SD card twice a second. Files of 8 MB; the oldest go
// when all of them together would pass the limit (controls.cfg record_mb, 64; 0 records nothing). No names, no addresses.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "motion_fusion.h"

namespace recorder {
#pragma pack(push, 1)
struct Turn { int16_t w, x, y, z; };          // quaternion, 1/32767
struct Triple { int16_t x, y, z; };
struct SampleRecord {                         // every report of a remote
  uint8_t type = 'S', who = 0;                // who: bits 0-1 player, 2 Nunchuk, 3 motion B in use, 4 the console holds it at 0, 5 reports lost before, 6 menu
  uint16_t number = 0, dt = 0;                // the console's number; 0.1 ms, with what was lost
  Triple gyro, acc;                           // as the console gives them: 1/16 deg/s, 1/4096 g
  Turn system, a, b;                          // the console's own fusion, 2.4's filter, motion B
};
struct NunchukRecord { uint8_t type = 'N', who = 0; uint16_t number = 0, dt = 0; Triple gyro, acc; };
struct FrameRecord {                          // every time the game took reports
  uint8_t type = 'F', who = 0;
  uint32_t ms = 0;                            // since the start
  uint8_t reports = 0, mode = 0;              // how many; the MotionPlus mode
  uint16_t since = 0, age = 0, work = 0;      // 0.1 ms: the time before; of the newest report; us: the time it took here
  int16_t ahead = 0;                          // 0.1 ms the hand was predicted
  Turn shown;                                 // the hand in the room, before the player's "forward"
  int16_t forward = 0;                        // 1/10000 rad: "forward"
  int16_t x = 0, y = 0;                       // the pointer, 1/4096 of half a screen
};
struct GameRecord {                           // table tennis and swordplay, every frame
  uint8_t type = 'G', who = 0, fresh = 0;
  Turn own, given, last;                      // the game's own estimate; what it got in its place; what the sport used a frame ago
};
struct EventRecord { uint8_t type = 'E', who = 0, what = 0; uint32_t ms = 0; float value = 0; };
struct StateRecord {                          // twice a second
  uint8_t type = 'C', who = 0;
  uint32_t ms = 0;
  uint8_t consoleMode = 0, atRest = 0;        // drift correction 0 loose, 1 standard; what the console says
  uint16_t measured = 0;                      // times 2.4's filter measured a rest rate
  float biasA[3]{}, biasDoubtA = 0;           // rad/s
  float zeroA[3]{}, doubtA = 0, zeroB[3]{}, doubtB = 0, gainB[3]{};  // g
  float leanB = 0;                            // rad
  uint32_t lost = 0, dropped = 0, slowReads = 0;  // reports lost by the radio; records dropped here; reads later than 25 ms
};
#pragma pack(pop)
enum Event : uint8_t { kRecentre = 1, kDown = 2, kMatch = 3, kEngine = 4, kAttached = 5, kKnown = 6, kStop = 7, kReset = 8 };

inline int16_t Short(float v) { return static_cast<int16_t>(std::lround(std::clamp(v, -32767.0f, 32767.0f))); }
inline Turn Pack(const fusion::Quat& q) { return {Short(q.w * 32767), Short(q.x * 32767), Short(q.y * 32767), Short(q.z * 32767)}; }
inline Triple Pack(fusion::V3 v, float k) { return {Short(v.x * k), Short(v.y * k), Short(v.z * k)}; }
// Of a matrix whose rows are the axes x, y and z of the thing in the room.
inline fusion::Quat FromRows(const float* m) {
  const float t[4] = {1 + m[0] + m[4] + m[8], 1 + m[0] - m[4] - m[8], 1 - m[0] + m[4] - m[8], 1 - m[0] - m[4] + m[8]};
  int k = 0;
  for (int i = 1; i < 4; ++i) if (t[i] > t[k]) k = i;
  if (!(t[k] > 0.1f)) return {0, 0, 0, 0};
  const float s = 0.5f / std::sqrt(t[k]), x = (m[5] - m[7]) * s, y = (m[6] - m[2]) * s, z = (m[1] - m[3]) * s;
  switch (k) {
    case 0: return {t[0] * s, x, y, z};
    case 1: return {x, t[1] * s, (m[1] + m[3]) * s, (m[6] + m[2]) * s};
    case 2: return {y, (m[1] + m[3]) * s, t[2] * s, (m[5] + m[7]) * s};
    default: return {z, (m[6] + m[2]) * s, (m[5] + m[7]) * s, t[3] * s};
  }
}

// One writer, one reader, no lock and no memory from the heap.
struct Ring {
  static constexpr uint32_t kSize = 1u << 19;  // half a minute of four players
  std::array<uint8_t, kSize> bytes;
  std::atomic<uint32_t> put{0}, got{0};
  std::atomic<uint32_t> dropped{0};
  std::atomic_flag busy = ATOMIC_FLAG_INIT;    // two game threads at once: the second one's record is dropped, nobody waits
  bool Add(const void* data, uint32_t size) {
    if (busy.test_and_set(std::memory_order_acquire)) {
      dropped.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    const uint32_t at = put.load(std::memory_order_relaxed);
    const bool fits = at - got.load(std::memory_order_acquire) + size <= kSize;
    if (fits) {
      const uint32_t from = at % kSize, first = std::min(size, kSize - from);
      std::memcpy(&bytes[from], data, first);
      std::memcpy(&bytes[0], static_cast<const uint8_t*>(data) + first, size - first);
      put.store(at + size, std::memory_order_release);
    } else {
      dropped.fetch_add(1, std::memory_order_relaxed);
    }
    busy.clear(std::memory_order_release);
    return fits;
  }
  uint32_t Take(uint8_t* out, uint32_t most) {
    const uint32_t at = got.load(std::memory_order_relaxed), n = std::min(most, put.load(std::memory_order_acquire) - at);
    const uint32_t from = at % kSize, first = std::min(n, kSize - from);
    std::memcpy(out, &bytes[from], first);
    std::memcpy(out + first, &bytes[0], n - first);
    got.store(at + n, std::memory_order_release);
    return n;
  }
};
inline Ring g_ring;
inline std::atomic<bool> g_on{false};
template <typename T>
inline void Add(const T& record) {
  if (g_on.load(std::memory_order_relaxed)) g_ring.Add(&record, sizeof(record));
}
}  // namespace recorder

#ifdef __SWITCH__
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>
extern "C" void kartpad_sync_clang_tls(void);

namespace recorder {
struct Files {
  static constexpr uint32_t kFile = 8u << 20;
  char folder[64] = "";
  uint32_t limit = 64u << 20;
  std::array<uint32_t, 512> numbers{};  // of the files that are there, oldest first
  std::array<uint32_t, 512> sizes{};
  size_t count = 0;
  int file = -1;
  uint32_t written = 0;
  uint32_t EachFile() const { return std::clamp(limit / 8, 1u << 20, kFile); }
  void Name(char* out, size_t size, uint32_t number) const { std::snprintf(out, size, "%s/rec-%05u.bin", folder, static_cast<unsigned>(number)); }
  void Look() {
    mkdir(folder, 0777);
    count = 0;
    DIR* dir = opendir(folder);
    if (dir == nullptr) return;
    while (const dirent* e = readdir(dir)) {
      unsigned n = 0;
      int end = 0;
      if (std::sscanf(e->d_name, "rec-%5u.bin%n", &n, &end) != 1 || end == 0 || e->d_name[end] != 0 || count >= numbers.size()) continue;
      char path[96];
      Name(path, sizeof path, n);
      struct stat s{};
      size_t at = count++;
      for (; at > 0 && numbers[at - 1] > n; --at) numbers[at] = numbers[at - 1], sizes[at] = sizes[at - 1];
      numbers[at] = n;
      sizes[at] = stat(path, &s) == 0 ? static_cast<uint32_t>(s.st_size) : 0;
    }
    closedir(dir);
  }
  void Forget() {  // the oldest one
    char path[96];
    Name(path, sizeof path, numbers[0]);
    unlink(path);
    --count;
    for (size_t i = 0; i < count; ++i) numbers[i] = numbers[i + 1], sizes[i] = sizes[i + 1];
  }
  bool Open(const char* game, const char* version) {
    Close();
    uint64_t all = 0;
    for (size_t i = 0; i < count; ++i) all += sizes[i];
    while (count > 0 && (all + EachFile() > limit || count >= numbers.size())) all -= sizes[0], Forget();
    const uint32_t number = count ? numbers[count - 1] + 1 : 1;
    char path[96], head[128]{};
    Name(path, sizeof path, number);
    file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (file < 0) return false;
    u64 now = 0;
    if (R_FAILED(timeGetCurrentTime(TimeType_LocalSystemClock, &now))) now = 0;
    std::snprintf(head, sizeof head, "MotionIsland motion 1\n%s %s\nstarted %llu\nclock %u\n", game, version, static_cast<unsigned long long>(now),
                  static_cast<unsigned>(armTicksToNs(armGetSystemTick()) / 1000000));
    numbers[count] = number, sizes[count] = 0;
    ++count;
    written = 0;
    return Put(head, sizeof head);
  }
  bool Put(const void* data, uint32_t size) {
    if (file < 0 || write(file, data, size) != static_cast<ssize_t>(size)) return false;
    written += size;
    sizes[count - 1] = written;
    return true;
  }
  void Close() {
    if (file >= 0) close(file);
    file = -1;
  }
};
inline Files g_files;
inline Thread g_thread;
inline UEvent g_stop;
inline std::atomic<bool> g_started{false}, g_stopping{false}, g_done{false};
inline char g_game[32], g_version[16];

inline void Main(void*) {
  kartpad_sync_clang_tls();
  static uint8_t block[1u << 16];
  g_files.Look();
  uint32_t sinceSync = 0;
  int failed = 0;
  for (bool last = false; !last;) {
    waitSingle(waiterForUEvent(&g_stop), 500'000'000);
    last = g_stopping;
    for (;;) {
      // A block starts with its length and what was dropped so far: a file that ends in the middle can still be read.
      struct { char mark[4]; uint32_t size, dropped; } head{{'B', 'L', 'K', '1'}, 0, g_ring.dropped.load()};
      const uint32_t n = g_ring.Take(block, sizeof block);
      if (n == 0) break;
      if (g_files.file < 0 || g_files.written + n > g_files.EachFile())
        if (!g_files.Open(g_game, g_version)) ++failed;
      head.size = n;
      if (g_files.file >= 0 && (!g_files.Put(&head, sizeof head) || !g_files.Put(block, n))) g_files.Close(), ++failed;
      if (n < sizeof block) break;
    }
    if (failed > 5) {  // the card is full or gone
      g_on = false;
      break;
    }
    // On the card for good every few seconds: a crash or a flat battery costs no more than that.
    if (++sinceSync >= 10 && g_files.file >= 0) sinceSync = 0, fsync(g_files.file);
  }
  g_files.Close();
  g_done = true;
}
// From the game's thread, once.
inline void Start(const char* game, const char* version, int megabytes) {
  if (megabytes <= 0 || g_started.exchange(true)) return;
  std::snprintf(g_game, sizeof g_game, "%s", game);
  std::snprintf(g_version, sizeof g_version, "%s", version);
  std::snprintf(g_files.folder, sizeof g_files.folder, "sdmc:/switch/%s/motion-log", game);
  g_files.limit = static_cast<uint32_t>(std::clamp(megabytes, 8, 1024)) << 20;
  ueventCreate(&g_stop, false);
  alignas(0x1000) static u8 stack[0x20000];  // the thread-local storage is taken from it
  if (R_FAILED(threadCreate(&g_thread, Main, nullptr, stack, sizeof stack, 0x3B, -2))) return;
  if (R_FAILED(threadStart(&g_thread))) {
    threadClose(&g_thread);
    return;
  }
  g_on = true;
}
// Before the card's service closes. Writes what is left; a card that does not answer does not hold the player up.
inline void Stop() {
  if (!g_on.exchange(false) && !g_started) return;
  g_stopping = true;
  ueventSignal(&g_stop);
  if (g_thread.handle != 0 && R_SUCCEEDED(waitSingleHandle(g_thread.handle, 600'000'000))) threadClose(&g_thread), g_thread = {};
}
}  // namespace recorder
#endif
