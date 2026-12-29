// MotionIsland NX: which controller belongs to which player. Rules only, no system calls, so a PC can test them.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
//
// - A right and a left Joy-Con are one player: the right one is the Wii Remote, the left one its Nunchuk. That holds for
//   a pair the system made and for two that came one by one.
// - A player who has joined keeps the number. A controller that is gone (battery, sleep, distance) leaves the place
//   empty, and the next one of its kind to come gets that place back; the others never move up.
// - The system's number of a controller, which its lights show, is made the same as the player's.
// - Players who want one Joy-Con each say so once (the players menu, or SL + SR held); that is remembered.
#pragma once
#include <array>
#include <cstdint>
#include <utility>

namespace players {
enum What : uint8_t { kNone, kLeft, kRight, kPair, kWhole };  // on one system number; kWhole: Pro Controller, the console itself
constexpr int kPlayers = 4, kPlaces = 5, kHandheld = 4;       // system numbers 1 to 4, and the console with its Joy-Cons attached
using Seen = std::array<What, kPlaces>;
constexpr bool Lone(What w) { return w == kLeft || w == kRight; }
constexpr bool Opposite(What a, What b) { return Lone(a) && Lone(b) && a != b; }

struct Player {
  bool in = false;    // has joined and keeps the place
  bool here = false;  // the controller is connected
  int at = -1;        // the system number it is, or was, on
  What had = kNone;
};
// What the caller has to ask of the system; the table already counts on it.
struct Order {
  enum Kind { kNothing, kMerge, kSwap } kind = kNothing;
  int a = -1, b = -1;  // merge: b joins a. swap: the two change places
  int player = -1;
};

struct Table {
  std::array<Player, kPlayers> player;
  std::array<bool, kPlaces> ignored{};  // taken off the list in the menu, until it disconnects
  bool pairUp = true;                   // two single ones that fit are one player
  bool swaps = true;                    // off once the system refused one
  int mergeFailures = 0;

  int Owner(int place) const {
    for (int i = 0; i < kPlayers; ++i)
      if (player[i].in && player[i].here && player[i].at == place) return i;
    return -1;
  }
  void Clear() { player = {}; }
  // The next step for what is connected now. Call again once the system has done what was asked, until kNothing.
  Order Look(const Seen& seen) {
    for (Player& p : player) {
      if (!p.in) continue;
      p.here = p.here && seen[p.at] != kNone;  // somebody else's may come on the number of one who is away: see Missing
      if (p.here) p.had = seen[p.at];
    }
    for (int f = 0; f < kPlaces; ++f) {
      if (seen[f] == kNone) ignored[f] = false;
      if (seen[f] == kNone || ignored[f] || Owner(f) >= 0) continue;
      const What w = seen[f];
      if (Player* p = Missing(w, f)) {
        Give(*p, f, w);
        continue;
      }
      if (pairUp && Lone(w) && mergeFailures < 3)
        for (int i = 0; i < kPlayers; ++i)
          if (player[i].in && player[i].here && Opposite(player[i].had, w)) return {Order::kMerge, player[i].at, f, i};
      Player* p = Missing(kNone, f);
      for (int i = 0; i < kPlayers && p == nullptr; ++i)
        if (!player[i].in) p = &player[i];
      if (p != nullptr) Give(*p, f, w);
    }
    for (int i = 0; swaps && i < kPlayers; ++i) {
      const Player& p = player[i];
      if (!p.in || !p.here || p.at == i || p.at == kHandheld) continue;
      return {Order::kSwap, p.at, i, i};
    }
    return {};
  }
  // How it went. After a merge or a swap the numbers are as asked for.
  void Done(const Order& o, bool worked) {
    if (o.kind == Order::kMerge) {
      mergeFailures = worked ? 0 : mergeFailures + 1;
      if (worked) player[o.player].had = kPair;
    } else if (o.kind == Order::kSwap) {
      if (!worked) swaps = false;
      else for (Player& p : player) if (p.in) p.at = p.at == o.a ? o.b : p.at == o.b ? o.a : p.at;
      if (worked) std::swap(ignored[o.a], ignored[o.b]);
    }
  }
  // The first free place for the controller on system number `at`; -1 when all four are taken.
  int Join(int at, What w) {
    for (int i = 0; i < kPlayers; ++i)
      if (!player[i].in) return Give(player[i], at, w), i;
    return -1;
  }
  // After the menu or SL + SR: do two single Joy-Cons that would fit belong to two players?
  void Learn() {
    pairUp = true;
    for (const Player& a : player)
      for (const Player& b : player)
        if (a.in && b.in && a.here && b.here && Opposite(a.had, b.had)) pairUp = false;
  }

 private:
  static void Give(Player& p, int at, What w) { p = {true, true, at, w}; }
  // The player who waits for such a controller: best the one who had the same, on this number; then the same anywhere;
  // then half of a pair. kNone: whoever waits.
  Player* Missing(What w, int at) {
    Player* best = nullptr;
    int most = 0;
    for (Player& p : player) {
      if (!p.in || p.here) continue;
      const int fit = w == kNone ? 1 : p.had == w ? 2 : Lone(w) && p.had == kPair ? 1 : 0;
      const int score = fit * 2 + (fit != 0 && p.at == at ? 1 : 0);
      if (score > most) most = score, best = &p;
    }
    return best;
  }
};
}  // namespace players
