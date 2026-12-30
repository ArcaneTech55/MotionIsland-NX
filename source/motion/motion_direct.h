// MotionIsland NX: motion B. The hand's orientation is the gyro's own turning, and gravity keeps it level.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
//
// 1. The console takes the gyro's rest rate off by itself (HidGyroscopeZeroDriftMode_Standard, what every Switch game gets). Here
//    nothing is learnt about it a second time. 2.4 switched that correction off, and 2.5 learnt a rate from the hand instead: in a
//    player's recordings such a guess was further off (0.3 to 0.8 degrees a second) than none at all.
// 2. Every report turns the attitude once, by the mean of two rates with the coning term.
// 3. "Down" is the acceleration averaged in the room, not in the hand (as in VQF, Laidig and Seel 2022). Hard moments do not count.
// 4. The attitude goes to that "down" by a share of the hand's own turning (as in GamepadMotionHelpers, Julian Smart): nobody sees
//    a correction inside a movement, and a hand that is still has a paddle that is still.
// No smoothing, no prediction, no dead zone. Nothing here ever turns the heading.
//
// Judged by gravity in calm moments of three evenings (recorded in the console's Standard mode): the tilt is off by 1.7 to 2.6
// degrees in the middle, 2.4: 2.2 to 3.2; in a calm hand the paddle turns by itself 0.3 to 0.4 degrees a second, 2.4: 0.4 to 1.1.
// The heading creeps as much as with 2.4's filter in the same mode: gravity says nothing about it.
#pragma once
#include "motion_fusion.h"

namespace direct {
using fusion::Back; using fusion::Cross; using fusion::Dot; using fusion::Norm; using fusion::Quat;
using fusion::Rotate; using fusion::Turned; using fusion::Unit; using fusion::V3;

struct Tracker {
  static constexpr float kDown = 0.4f;      // s, the time "down" is averaged over
  static constexpr float kShare = 0.15f;    // of the hand's own turning may be correction
  static constexpr float kCreep = 0.0035f;  // rad/s, 0.2 degrees a second: in a hand that is still
  Quat q;                                   // hand -> room
  V3 rate, last, pull, force;               // rad/s, the one before, how it changes; g, up at rest, without the sensor's error
  fusion::Level level;                      // the accelerometer's zero and the gyro's gain, constants of a Joy-Con
  float seconds = 0, lean = 0;              // rad, how far off "down" was
  int zeros = 0;                            // reports in a row that the console held at exactly 0: it takes it for lying still
  bool lost = true;                         // the tilt is not known: the first quiet moment tells
  Quat Attitude() const { return q; }
  void Remember(const fusion::Level& kept) { level = kept, rival = {}, doubted = true; }
  bool Proven() const { return !doubted; }
  // For the pointer only, which is drawn for the moment the picture is seen.
  Quat Ahead(float ahead, float dt, float most) const {
    if (ahead <= 0 || dt <= 0 || dt > 0.02f) return q;
    V3 lead = rate * ahead;
    const float n = Norm(lead);
    if (n > most) lead = lead * (most / n);
    return Unit(q * Turned(lead));
  }
  void Update(V3 raw, V3 acc, float dt) {
    if (acc.x == 0 && acc.y == 0 && acc.z == 0) {  // an empty report: the sensor starts or stops
      last = rate = pull = plainBefore = {};
      return;
    }
    const V3 f = acc * -1.0f, gain = level.Gain();
    // The best guess so far, not only a sure one: a zero that is off by 0.3 g tips the room by 17 degrees until then.
    force = level.misfit < 0.12f ? f - level.offset : f;
    zeros = raw.x == 0 && raw.y == 0 && raw.z == 0 ? std::min(zeros + 1, 1000000) : 0;
    const V3 w{raw.x * gain.x, raw.y * gain.y, raw.z * gain.z}, before = seconds > 0 ? rate : w;
    const V3 turn = (w + before) * (0.5f * dt) + Cross(before, w) * (dt * dt / 12.0f);
    last = before, rate = w;
    pull = dt > 0.02f || seconds <= 0 ? V3{} : (w - before) * (1.0f / dt);
    if (seconds == 0) {
      const float n = Norm(force);
      if (n > 0.2f) q = fusion::Between(force * (1.0f / n), {0, 0, 1});
      plainBefore = raw;
    }
    // Reports were missing, or it turned faster than the gyro can say: where it ended up is not known.
    if (dt > 0.03f || std::max({std::fabs(raw.x), std::fabs(raw.y), std::fabs(raw.z)}) > fusion::Level::kFull) lost = true, weight = 0;
    const Quat middle = Unit(q * Turned(turn * 0.5f));
    q = Unit(q * Turned(turn));
    Straighten(Rotate(middle, force), Norm(turn), dt);
    const Quat step = Turned((raw + plainBefore) * (0.5f * dt) + Cross(plainBefore, raw) * (dt * dt / 12.0f));
    level.Update(raw, f, step, dt);
    if (doubted) Doubt(raw, f, step, dt);
    plainBefore = raw;
    seconds += dt;
  }

 private:
  V3 plainBefore;
  V3 down{0, 0, 1};  // "up" in the room, by the accelerometer
  float weight = 0;  // s of it
  float hard = 0;    // s until the acceleration counts again
  fusion::Level rival;  // `level` is from another evening: learnt anew beside it, and the new one wins (Estimator::Doubt)
  bool doubted = false;
  void Doubt(V3 raw, V3 f, Quat step, float dt) {
    rival.Update(raw, f, step, dt);
    if (!rival.fresh || !rival.Sure()) return;
    doubted = false;
    if (Norm(rival.offset - level.offset) > 0.08f) level = rival;
  }
  void Straighten(V3 felt, float turned, float dt) {
    const float speed = turned / std::max(dt, 1e-4f), n = Norm(felt);
    if (std::fabs(n - 1.0f) > 0.35f || speed > 6.0f) hard = 0.06f;
    else hard = std::max(hard - dt, 0.0f);
    if (hard <= 0 && dt < 0.05f) {
      const float w = 1.0f / (1.0f + (n - 1.0f) * (n - 1.0f) * 100.0f + speed * speed * 0.25f);
      weight = std::min(weight + dt * w, kDown);
      down = down + (felt - down) * std::min(dt * w / std::max(weight, dt), 1.0f);
    }
    const float length = Norm(down);
    if (length < 0.3f) return;
    const V3 u = down * (1.0f / length);
    lean = std::acos(std::clamp(u.z, -1.0f, 1.0f));
    if (lean < 1e-5f) return;
    float most = kCreep * dt + kShare * turned;
    if (lost && weight > 0.1f) {
      most = std::max(most, lean * std::min(dt * 10.0f, 1.0f));
      if (weight > 0.3f && lean < 0.05f) lost = false;
    }
    const float step = std::min(lean * std::min(dt * 4.0f, 1.0f), most);
    const V3 axis = Cross(u, {0, 0, 1});  // level: the heading stays
    const float a = Norm(axis);
    if (a < 1e-6f) return;
    const Quat by = Turned(axis * (step / a));
    q = Unit(by * q);
    down = Rotate(by, down);  // the average is carried along
  }
};
}  // namespace direct
