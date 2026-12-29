// MotionIsland NX: each Joy-Con's own calibration, kept from one evening to the next.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
//
// The accelerometer's zero and the gyro's gain (fusion::Level) belong to the sensor and take minutes of play to learn. What
// is kept is only a start: the filter goes on learning, and Estimator::Doubt throws it out if the sensor reads otherwise.
// The game's thread leaves and takes notes and never waits; `Serve`, on a background thread, asks the system which Joy-Con
// it is and reads and writes the file.
#pragma once
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include "motion_fusion.h"

namespace known {
struct Entry {
  uint64_t id = 0;  // of the Joy-Con, 0: none
  fusion::V3 zero, gain;
  bool gainKnown = false;
  fusion::V3 rest;        // rad/s, the gyro's rate at rest
  int restMode = -1;      // measured with this drift correction of the console, -1: never
  bool zeroKnown = false;
};

struct Book {
  std::array<Entry, 16> list;  // the one learnt last comes first
  // The games are built with -ffast-math, where std::isfinite is always true and a float that is handed over by value is taken
  // to be finite: so by its bits, from where it lies in memory.
  static bool Number(const float& v) {
    volatile uint32_t bits;
    uint32_t copy;
    std::memcpy(&copy, &v, sizeof copy);
    bits = copy;
    return (bits & 0x7f800000u) != 0x7f800000u;
  }
  static bool Sane(const Entry& e) {
    const auto fine = [](const fusion::V3& v, float most) { return Number(v.x) && Number(v.y) && Number(v.z) && fusion::Norm(v) < most; };
    return e.id != 0 && fine(e.zero, 0.6f) && fine(e.gain, 0.2f) && fine(e.rest, 0.09f);
  }
  const Entry* Find(uint64_t id) const {
    for (const Entry& e : list)
      if (id && e.id == id) return &e;
    return nullptr;
  }
  // True if it is worth writing down.
  bool Learn(Entry e) {
    if (!Sane(e)) return false;
    size_t at = 0;
    while (at + 1 < list.size() && list[at].id != e.id) ++at;
    const Entry old = list[at].id == e.id ? list[at] : Entry{};
    // One of the two may not be known yet this evening.
    if (old.id && !e.zeroKnown) e.zero = old.zero, e.gain = old.gain, e.gainKnown = old.gainKnown, e.zeroKnown = old.zeroKnown;
    if (old.id && e.restMode < 0) e.rest = old.rest, e.restMode = old.restMode;
    if (old.id && old.zeroKnown == e.zeroKnown && old.restMode == e.restMode && fusion::Norm(old.rest - e.rest) < 2e-4f &&
        fusion::Norm(old.zero - e.zero) < 0.005f && old.gainKnown == e.gainKnown && fusion::Norm(old.gain - e.gain) < 0.005f) return false;
    std::move_backward(list.begin(), list.begin() + at, list.begin() + at + 1);
    list[0] = e;
    return true;
  }
  void Read(const char* path) {
    std::FILE* f = std::fopen(path, "r");
    if (!f) return;
    char line[200];
    size_t n = 0;
    while (n < list.size() && std::fgets(line, sizeof line, f)) {
      Entry e;
      int gain = 0, zero = 0, end = 0;
      if (std::sscanf(line, "sensor %" SCNx64 " zero %f %f %f gain %f %f %f known %d %d rest %f %f %f mode %d end%n", &e.id, &e.zero.x, &e.zero.y, &e.zero.z, &e.gain.x,
                      &e.gain.y, &e.gain.z, &zero, &gain, &e.rest.x, &e.rest.y, &e.rest.z, &e.restMode, &end) == 13 && end > 0 &&
          (e.zeroKnown = zero != 0, e.gainKnown = gain != 0, Sane(e)) && !Find(e.id)) list[n++] = e;
    }
    std::fclose(f);
  }
  // Beside the old one first: a console that is switched off meanwhile leaves one of the two whole.
  void Write(const char* path) const {
    const std::string fresh = std::string(path) + ".new";
    std::FILE* f = std::fopen(fresh.c_str(), "w");
    if (!f) return;
    bool good = std::fputs("# Each Joy-Con's own calibration, learnt while playing: the accelerometer's zero (g), the gyro's gain,\n"
                           "# and the gyro's rate at rest (rad/s), measured whenever the Joy-Con lies still.\n"
                           "# Written by the game. Delete this file to learn it anew.\n", f) >= 0;
    for (const Entry& e : list)
      if (e.id) good &= std::fprintf(f, "sensor %016" PRIx64 " zero %.4f %.4f %.4f gain %.4f %.4f %.4f known %d %d rest %.6f %.6f %.6f mode %d end\n", e.id, e.zero.x, e.zero.y,
                                     e.zero.z, e.gain.x, e.gain.y, e.gain.z, e.zeroKnown, e.gainKnown, e.rest.x, e.rest.y,
                                     e.rest.z, e.restMode) > 0;
    if ((std::fclose(f) == 0) & good) std::remove(path), std::rename(fresh.c_str(), path);
    else std::remove(fresh.c_str());
  }
};

struct Memory {
  // One for each sensor of a player: 0 the remote, 1 the Nunchuk.
  struct Note {
    uint32_t asked = 0, answered = 0;  // counted up with every controller that is attached
    int where = 0, side = 0, tries = 0;
    uint64_t id = 0;
    bool found = false, learnt = false;
    Entry kept, now;
  };
  std::array<std::array<Note, 2>, 4> notes;
  std::mutex lock;
  static fusion::V3 Raw(fusion::V3 v, bool turned) { return turned ? fusion::V3{-v.x, -v.y, v.z} : v; }

  // The game's thread. A lock that is taken puts it off to the next frame: false. `side` below 0: no Joy-Con there.
  bool Attached(uint32_t chan, int which, int where, int side) {
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return false;
    Note& n = notes[chan][which];
    const uint32_t next = n.asked + 1;
    n = {};
    n.asked = next;
    n.answered = side < 0 ? next : next - 1;
    n.where = where, n.side = side;
    return true;
  }
  // What is known from before, once.
  // `turned`: the game gets this sensor turned by half a turn about z. The file has it as the sensor itself reads.
  bool Take(uint32_t chan, int which, bool turned, int mode, fusion::Tracker& t) {
    std::unique_lock guard(lock, std::try_to_lock);
    Note& n = notes[chan][which];
    if (!guard || !n.found) return false;
    n.found = false;
    if (n.kept.zeroKnown) t.Remember(fusion::Level::From(Raw(n.kept.zero, turned), n.kept.gain, n.kept.gainKnown));
    if (n.kept.restMode == mode && t.measured == 0) t.filter.RememberBias(Raw(n.kept.rest, turned));
    return true;
  }
  bool Learnt(uint32_t chan, int which, bool turned, int mode, const fusion::Tracker& t) {
    const fusion::Level& level = t.filter.level;
    const bool zero = level.Sure() && t.filter.Proven(), rest = t.measured > 0;
    if (!zero && !rest) return true;
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return false;
    Note& n = notes[chan][which];
    n.now = {};
    if (zero) n.now.zero = Raw(level.offset, turned), n.now.zeroKnown = true, n.now.gainKnown = level.GainSure();
    if (n.now.gainKnown) n.now.gain = level.gain;
    if (rest) n.now.rest = Raw(t.filter.bias, turned), n.now.restMode = mode;
    n.learnt = true;
    return true;
  }

  // The background thread. `who(where, side)`: the Joy-Con's id, 0 while the system does not say.
  template <typename Who>
  void Serve(const char* path, Who who) {
    if (!std::exchange(read, true)) book.Read(path);
    bool write = false;
    for (auto& pair : notes)
      for (Note& note : pair) {
        Note n;
        {
          std::scoped_lock guard(lock);
          n = note;
        }
        if (n.answered != n.asked) {
          const uint64_t id = who(n.where, n.side);
          const Entry* e = book.Find(id);
          std::scoped_lock guard(lock);
          if (note.asked != n.asked) continue;  // another controller meanwhile
          if (!id && ++note.tries < 20) continue;
          note.answered = note.asked;
          note.id = id;
          if (e) note.kept = *e, note.found = true;
        } else if (n.learnt && n.id) {
          n.now.id = n.id;
          write |= book.Learn(n.now);
          std::scoped_lock guard(lock);
          if (note.asked == n.asked) note.learnt = false;
        }
      }
    if (write) book.Write(path);
  }

 private:
  Book book;  // the background thread's
  bool read = false;
};

#ifdef __SWITCH__
// `where`: the HidNpadIdType; `side`: 0 left, 1 right, 2 a Pro Controller. A Joy-Con is known by its radio address, kept only as a hash.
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
        type != (side == 2 ? HidsysUniquePadType_FullKeyController : side ? HidsysUniquePadType_RightController : HidsysUniquePadType_LeftController) ||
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
