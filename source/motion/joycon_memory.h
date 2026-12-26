// WuhuMotion NX: each Joy-Con's gyro drift, remembered from one evening to the next.
// Copyright (C) 2026 WuhuMotion NX contributors. GPL-3.0-only.
//
// Drift can only be measured on a Joy-Con that lies still, and one that is picked up and played with may not lie still all
// evening. It belongs to the sensor, though, and changes slowly: what was measured last time is a far better start than
// nothing. The game's thread only leaves and takes notes here and never waits; `Serve`, on a background thread, asks the
// system which Joy-Con it is and reads and writes the file.
#pragma once
#include <array>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>
#include "motion_fusion.h"

namespace known {
struct Entry {
  uint64_t id = 0;  // of the Joy-Con, 0: none
  int mode = 0;     // the system's own drift correction, which changes what is left
  fusion::V3 bias;  // rad/s
};

struct Book {
  std::array<Entry, 16> list;  // the one measured last comes first
  static constexpr float kMost = 0.09f;  // rad/s, as in fusion::Rest
  const Entry* Find(uint64_t id, int mode) const {
    for (const Entry& e : list)
      if (id && e.id == id && e.mode == mode) return &e;
    return nullptr;
  }
  static bool Sane(fusion::V3 b) { return std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.z) && fusion::Norm(b) < kMost; }
  // True if it is worth writing down.
  bool Learn(uint64_t id, int mode, fusion::V3 bias) {
    if (!id || !Sane(bias)) return false;
    size_t at = 0;
    while (at + 1 < list.size() && !(list[at].id == id && list[at].mode == mode)) ++at;
    const bool old = list[at].id == id && list[at].mode == mode;
    const fusion::V3 before = list[at].bias;
    // A cold sensor at the start of an evening and a warm one at its end differ a little: half way between them. Far
    // off, the sensor was calibrated anew.
    if (old && fusion::Norm(bias - before) < 0.01f) bias = (bias + before) * 0.5f;
    std::move_backward(list.begin(), list.begin() + at, list.begin() + at + 1);
    list[0] = {id, mode, bias};
    return !old || fusion::Norm(bias - before) > 1e-4f;
  }
  void Read(const char* path) {
    std::FILE* f = std::fopen(path, "r");
    if (!f) return;
    char line[160];
    size_t n = 0;
    while (n < list.size() && std::fgets(line, sizeof line, f)) {
      Entry e;
      if (std::sscanf(line, "joycon %" SCNx64 " mode %d drift %f %f %f end", &e.id, &e.mode, &e.bias.x, &e.bias.y, &e.bias.z) == 5 &&
          std::strstr(line, " end") && e.id && Sane(e.bias)) list[n++] = e;
    }
    std::fclose(f);
  }
  void Write(const char* path) const {
    std::FILE* f = std::fopen(path, "w");
    if (!f) return;
    std::fputs("# Gyro drift of each Joy-Con, measured while it lay still (rad/s). Written by the game; may be deleted.\n", f);
    for (const Entry& e : list)
      if (e.id) std::fprintf(f, "joycon %016" PRIx64 " mode %d drift %.6f %.6f %.6f end\n", e.id, e.mode, e.bias.x, e.bias.y, e.bias.z);
    std::fclose(f);
  }
};

struct Memory {
  // One per player.
  struct Note {
    uint32_t asked = 0, answered = 0;  // counted up with every controller that is attached
    int where = 0, side = 0, mode = 0, tries = 0;
    uint64_t id = 0;
    bool has = false, found = false, measured = false;
    fusion::V3 bias, rate;
  };
  std::array<Note, 4> notes;
  std::mutex lock;
  Book book;  // the background thread's

  // The game's thread. A lock that is taken puts it off to the next frame: false.
  bool Attached(uint32_t chan, int where, int side, int mode) {
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return false;
    Note& n = notes[chan];
    const uint32_t next = n.asked + 1;
    n = {};
    n.asked = next;
    n.answered = next - 1;
    n.where = where, n.side = side, n.mode = mode;
    return true;
  }
  bool Detached(uint32_t chan) {
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return false;
    Note& n = notes[chan];
    n.answered = n.asked;
    n.id = 0;
    n.found = n.measured = false;
    return true;
  }
  // The drift known from before, once.
  bool Take(uint32_t chan, fusion::V3& bias) {
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard || !notes[chan].found) return false;
    notes[chan].found = false;
    bias = notes[chan].bias;
    return true;
  }
  bool Measured(uint32_t chan, fusion::V3 bias) {
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return false;
    notes[chan].rate = bias;
    notes[chan].measured = true;
    return true;
  }

  // The background thread. `who(where, side)`: the Joy-Con's id, 0 while the system does not say.
  template <typename Who>
  void Serve(const char* path, Who who) {
    if (!std::exchange(read, true)) book.Read(path);
    bool write = false;
    for (Note& note : notes) {
      Note n;
      {
        std::scoped_lock guard(lock);
        n = note;
      }
      if (n.answered != n.asked) {
        const uint64_t id = who(n.where, n.side);
        const Entry* e = book.Find(id, n.mode);
        std::scoped_lock guard(lock);
        if (note.asked != n.asked || note.answered == note.asked) continue;  // another controller meanwhile
        if (!id && ++note.tries < 20) continue;
        note.answered = note.asked;
        note.id = id;
        if (e) note.bias = e->bias, note.found = true;
      } else if (n.measured && n.id) {
        write |= book.Learn(n.id, n.mode, n.rate);
        std::scoped_lock guard(lock);
        if (note.asked == n.asked && fusion::Norm(note.rate - n.rate) == 0) note.measured = false;
      }
    }
    if (write) book.Write(path);
  }

 private:
  bool read = false;
};

#ifdef __SWITCH__
// `where`: the HidNpadIdType; `side`: 0 left, 1 right. A Joy-Con is known by its radio address, kept only as a hash.
// The connection is closed each time: a game started from the homebrew menu shares its process with the next one.
inline uint64_t AskSystem(int where, int side) {
  if (R_FAILED(hidsysInitialize())) return 0;
  struct Close { ~Close() { hidsysExit(); } } close;
  HidsysUniquePadId pads[2]{};
  s32 count = 0;
  if (R_FAILED(hidsysGetUniquePadsFromNpad(static_cast<HidNpadIdType>(where), pads, 2, &count))) return 0;
  for (s32 i = 0; i < count && i < 2; ++i) {
    HidsysUniquePadType type{};
    BtdrvAddress address{};
    if (R_FAILED(hidsysGetUniquePadType(pads[i], &type)) ||
        type != (side ? HidsysUniquePadType_RightController : HidsysUniquePadType_LeftController) ||
        R_FAILED(hidsysGetUniquePadBluetoothAddress(pads[i], &address))) continue;
    uint64_t hash = 14695981039346656037ull;
    bool any = false;
    for (const u8 b : address.address) hash = (hash ^ b) * 1099511628211ull, any |= b != 0;
    if (any) return hash;
  }
  return 0;
}
#endif
}  // namespace known
