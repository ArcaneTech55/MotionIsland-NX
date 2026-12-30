// MotionIsland NX: two ways to follow a Joy-Con side by side, to be compared in the middle of a game.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
//
// A is what 2.4 had: its Kalman filter, its prediction and its steadying, with the console's drift correction loose. B is
// motion_direct.h, with the console's standard correction. Both get every report and keep their own state; one of them
// is in the game. The room a player sees does not turn when the other one takes over: the heading of the new one is matched to the
// old one's, once, and what the two think of gravity is evened out over a moment.
#pragma once
#include "motion_direct.h"
#include "motion_pointing.h"

namespace engine {
using fusion::Quat; using fusion::V3;
enum : int { kLoose = 0, kStandard = 1 };

struct Tracker {
  fusion::Tracker a;
  direct::Tracker b;
  bool useB = true;
  // What the pointer and the games read, of the one in use.
  V3 rate, last, pull, force, bias;
  float seconds = 0;
  struct { V3 slow; } rest;  // the rate over a third of a second

  int ConsoleMode() const { return useB ? kStandard : kLoose; }
  // `sure`: fusion::Tracker asks before it takes a rate for the rest rate.
  template <typename Sure>
  void Update(V3 raw, V3 acc, float dt, Sure sure) {
    // While B plays, the console takes the rest rate off itself. A knows it from its own mode: with it put back, A goes on as if in that
    // one, and learns no false one.
    if (useB) a.Update(raw + a.filter.bias, acc, dt, [] { return false; });
    else a.Update(raw, acc, dt, sure);
    b.Update(raw, acc, dt);
    if (easeLeft > 0) easeLeft = std::max(easeLeft - dt / kEase, 0.0f);
    rest.slow = a.rest.slow;
    seconds += dt;
    Read();
  }
  Quat Attitude() const { return Room() * (useB ? b.q : a.Attitude()); }
  Quat Ahead(float ahead, float dt, float most = 0.2f) const { return Room() * (useB ? b.Ahead(ahead, dt, most) : a.Ahead(ahead, dt, most)); }
  V3 Up() const { return fusion::Back(Attitude(), {0, 0, 1}); }
  // What a sport gets as the hand's direction. B: the measured one of each report, at its own time. A brings every report of a
  // packet forward by the age of the newest one, another age every frame; in recorded swings that turned the paddle
  // backwards in one report of 27, by 4 degrees, up to 11.
  Quat Shown(float behind, float dt) {
    const Quat steady = steadyA.Update(a, behind, dt);  // keeps its state while B plays
    return useB ? Attitude() : Room() * steady;
  }
  // The acceleration `r` metres from the sensor in the same rigid thing.
  V3 ForceAt(V3 r) const { return force + (fusion::Cross(pull, r) + fusion::Cross(rate, fusion::Cross(rate, r))) * (1.0f / 9.81f); }
  void Use(bool other) {
    if (other == useB) return;
    const Quat was = Attitude();
    useB = other;
    const Quat now = useB ? b.q : a.Attitude();
    const Quat d = was * fusion::Conj(now);
    // The turn about the vertical in it, and what is left.
    const float n = std::sqrt(d.w * d.w + d.z * d.z);
    align = n > 1e-3f ? Quat{d.w / n, 0, 0, d.z / n} : Quat{};
    ease = fusion::Unit(was * fusion::Conj(align * now));
    if (ease.w < 0) ease = {-ease.w, -ease.x, -ease.y, -ease.z};
    easeLeft = 1;
    Read();
  }

 private:
  static constexpr float kEase = 0.4f;  // s
  Quat align, ease;
  float easeLeft = 0;
  pointing::Hold steadyA;
  void Read() {
    if (useB) rate = b.rate, last = b.last, pull = b.pull, force = b.force, bias = {};
    else rate = a.rate, last = a.last, pull = a.pull, force = a.force, bias = a.bias;
  }
  Quat Room() const {
    if (easeLeft <= 0) return align;
    const float k = easeLeft * easeLeft * (3 - 2 * easeLeft);
    return fusion::Unit(Quat{1 - k + ease.w * k, ease.x * k, ease.y * k, ease.z * k}) * align;
  }
};
}  // namespace engine
