// WuhuMotion NX: orientation of a Joy-Con from its gyro and accelerometer.
// Copyright (C) 2026 WuhuMotion NX contributors. GPL-3.0-only.
//
// Sensor frame (libnx): x right, y the tip, z out of the button face; lying face up the accelerometer reads -1 g on z.
// Rates in rad/s, acceleration in g. The room's z is up.
//
// An error-state Kalman filter over twelve values: attitude, gyro bias, accelerometer offset, and the velocity of the hand.
// The last is what makes it work for games. A hand always comes to rest again, so whatever a swing adds to the velocity
// it takes away again: gravity is what is left. No threshold has to decide when the accelerometer may be believed, and a
// fast swing does not tip the room over.
//
// The accelerometer offset is here because real Joy-Cons have one. In console logs one controller read 0.90 g at rest
// and another, faulty one between 0.8 and 3.5 g depending on how it was held. Without this state every new pose pulls
// "down" to a slightly different place, seconds after the movement: the player sees a pointer that creeps.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#ifndef WUHU_TUNED
#define WUHU_TUNED static constexpr
#endif

namespace fusion {
struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Norm(V3 a) { return std::sqrt(Dot(a, a)); }
inline float Wrap(float a) { return std::remainder(a, 6.28318531f); }

struct Quat { float w = 1, x = 0, y = 0, z = 0; };
inline Quat operator*(const Quat& a, const Quat& b) {
  return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Quat Conj(const Quat& q) { return {q.w, -q.x, -q.y, -q.z}; }
inline Quat Unit(Quat q) {
  const float n = 1.0f / std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
  return {q.w * n, q.x * n, q.y * n, q.z * n};
}
inline Quat Turned(V3 r) {  // rotation vector
  const float a = Norm(r), k = a > 1e-4f ? std::sin(a * 0.5f) / a : 0.5f - a * a / 48.0f;
  return {std::cos(a * 0.5f), r.x * k, r.y * k, r.z * k};
}
inline V3 Rotate(const Quat& q, V3 v) {
  const V3 u{q.x, q.y, q.z}, t = Cross(u, v) * 2.0f;
  return v + t * q.w + Cross(u, t);
}
inline V3 Back(const Quat& q, V3 v) { return Rotate(Conj(q), v); }
// The shortest turn that takes `from` to `to` (unit vectors).
inline Quat Between(V3 from, V3 to) {
  const float d = Dot(from, to);
  if (d < -0.9999f) {
    const V3 axis = std::fabs(from.x) < 0.7f ? Cross(from, {1, 0, 0}) : Cross(from, {0, 1, 0});
    return Unit({0, axis.x, axis.y, axis.z});
  }
  const V3 c = Cross(from, to);
  return Unit({1 + d, c.x, c.y, c.z});
}

// The time each report covers, by the console's own numbering: a report seen twice counts once, and what a radio
// gap swallowed is still turned (at the rate after it) instead of being missing for good.
struct SampleClock {
  uint64_t last = 0;
  bool started = false;
  // `newest`: the highest number in the buffer. A controller that reconnects starts to count anew.
  void Look(uint64_t newest) { if (started && newest < last) started = false; }
  float Take(uint64_t number, uint64_t deltaNs) {  // 0: known already
    if (started && number <= last) return 0;
    const uint64_t steps = started ? number - last : 1;
    last = number;
    started = true;
    const double one = deltaNs >= 1000000 && deltaNs <= 30000000 ? deltaNs * 1e-9 : 0.005;
    return static_cast<float>(std::min(one * static_cast<double>(steps), 0.25));
  }
};

class Estimator {
 public:
  Quat q;               // hand -> room
  V3 bias, offset;      // rad/s; g, in the sign of the specific force (up at rest)
  V3 velocity;          // m/s
  float seconds = 0;

  // One sample: `rate` as measured, `acc` as libnx gives it. Returns the rate without the bias.
  void Update(V3 rate, V3 acc, float dt) {
    const V3 force = acc * -1.0f;
    if (seconds == 0) Begin(force);
    const V3 w = rate - bias;
    const V3 before = seconds > 0 ? lastRate : w;
    // Midpoint with the coning term: exact to third order for a fast, curved swing.
    const V3 turn = (w + before) * (0.5f * dt) + Cross(before, w) * (dt * dt / 12.0f);
    const Quat middle = Unit(q * Turned(turn * 0.5f));
    q = Unit(q * Turned(turn));
    lastRate = w;
    seconds += dt;

    const V3 felt = Rotate(middle, force - offset);
    velocity = velocity + (felt - V3{0, 0, 1}) * (kG * dt);

    // What the window adds up for the covariance.
    for (int i = 0; i < 3; ++i) axes[i] = axes[i] + Rotate(middle, Unit3(i)) * dt;
    push = push + felt * dt;
    window += dt;
    turned += Norm(w) * dt;
    const float most = std::max({std::fabs(acc.x), std::fabs(acc.y), std::fabs(acc.z)});
    const float hard = Norm(force - offset);
    fastest = std::max(fastest, Norm(w));
    // A cut with a straight arm pulls over 30 g and the sensor ends at 8: beyond that it says nothing. Inside its range
    // it is off by a couple of percent of what it reads.
    if (most > 7.6f) clipped = 0.02f;
    rough += (clipped > 0 ? kClipped : 0.004f + 0.02f * std::fabs(hard - 1.0f)) * dt;
    clipped -= dt;
    Watch(w, force, dt);
    spin = Unit(spin * Turned(turn));
    // Only from a hand that has hardly turned for a moment: a swing's own pull is as large as what is sought here.
    busy = std::max(Norm(w), busy * (1.0f - std::min(dt * 6.0f, 1.0f)));
    if (busy < kEasy) Gather(force, dt);
    if (window >= kWindow) Correct();
  }

  // A measurement of the gyro's rate at rest. It is a sure one: far from what was thought, it is the thought that was wrong.
  void MeasureBias(V3 rate, float sigma) {
    const float far = Norm(rate - bias);
    if (far > 2.0f * BiasDoubt()) SetDiagonal(kB, far);
    const float z[3] = {rate.x - bias.x, rate.y - bias.y, rate.z - bias.z};
    for (int i = 0; i < 3; ++i) Scalar(kB + i, z[i], sigma * sigma);
    Apply();
    certain = bias;
  }
  // The rest rate this Joy-Con had the last time it was measured (joycon_memory.h): near the truth, not sure.
  void Know(V3 rate) {
    bias = certain = rate;
    SetDiagonal(kB, kKnownBias);
  }
  float BiasDoubt() const { return std::sqrt(std::max({p[kB][kB], p[kB + 1][kB + 1], p[kB + 2][kB + 2]})); }
  float OffsetDoubt() const { return std::sqrt(std::max({p[kO][kO], p[kO + 1][kO + 1], p[kO + 2][kO + 2]})); }
  bool Faulty() const { return faulty; }
  V3 Certain() const { return certain; }  // the rest rate as it was last measured, or known from before

#ifdef WUHU_TUNING
 public:
#else
 private:
#endif
  static constexpr int kN = 12, kT = 0, kB = 3, kO = 6, kV = 9;
  static constexpr float kG = 9.81f;
  static constexpr float kWindow = 0.0195f;     // s
  WUHU_TUNED float kEasy = 0.5f;           // rad/s
  WUHU_TUNED float kMemory = 20.0f;       // s
  static constexpr float kFirstBias = 0.005f;   // rad/s: 0.3 deg/s
  static constexpr float kKnownBias = 0.002f;   // rad/s, for one known from another day
  static constexpr float kByGravity = 0.15f;    // how much of a correction by gravity the rest rate gets
  static constexpr float kBiasWalk = 5e-5f;     // rad/s per root second
  static constexpr float kFirstOffset = 0.05f;  // g
  WUHU_TUNED float kOffsetWalk = 4e-4f;   // g per root second
  WUHU_TUNED float kGyroNoise = 4e-4f;    // rad per root second
  WUHU_TUNED float kScale = 0.004f;       // the gyro's scale error, by the angle turned
  // How fast a hand is when it is not swinging, and for how long at a time.
  WUHU_TUNED float kPace = 0.7f, kPaceTime = 0.35f;
  WUHU_TUNED float kArm = 1.0f;       // m: a swing's speed by its rate
  WUHU_TUNED float kClipped = 25.0f;  // g
  float p[kN][kN]{};
  float dx[kN]{};
  V3 lastRate, axes[3], push;
  float window = 0, turned = 0, rough = 0, fastest = 0, clipped = 0;
  // A quiet controller must read 1 g.
  V3 calmForce;
  float calm = 0;
  bool faulty = false;
  V3 certain;  // the rest rate as it was last measured
  // The accelerometer turns out to be faulty: what was learnt by it does not count.
  void Faulted() {
    if (!faulty) bias = certain, SetDiagonal(kB, kFirstBias);
    faulty = true;
  }
  // Gravity and offset at once, for a sensor that is far off. With the gyro's own turning known (`spin`), every
  // reading is f = spin^T u + o: linear in both, so no first guess is needed, only a few different poses.
  Quat spin;
  float weight = 0, meanTurn[3][3]{};
  V3 meanForce, meanFelt;
  void Gather(V3 force, float dt) {
    weight = std::min(weight + dt, kMemory);
    const float k = dt / weight;
    const V3 c[3] = {Rotate(spin, {1, 0, 0}), Rotate(spin, {0, 1, 0}), Rotate(spin, {0, 0, 1})};
    for (int j = 0; j < 3; ++j) {
      const float v[3] = {c[j].x, c[j].y, c[j].z};
      for (int i = 0; i < 3; ++i) meanTurn[i][j] += (v[i] - meanTurn[i][j]) * k;
    }
    meanForce = meanForce + (force - meanForce) * k;
    meanFelt = meanFelt + (Rotate(spin, force) - meanFelt) * k;
  }
  // False while the poses are too much alike to tell the two apart.
  bool Solve(V3& up, V3& off) const {
    const auto& r = meanTurn;
    float m[3][4];
    const float f[3] = {meanForce.x, meanForce.y, meanForce.z}, g[3] = {meanFelt.x, meanFelt.y, meanFelt.z};
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) {
        m[i][j] = i == j ? 1.0f : 0.0f;
        for (int k = 0; k < 3; ++k) m[i][j] -= r[k][i] * r[k][j];
      }
      m[i][3] = f[i];
      for (int k = 0; k < 3; ++k) m[i][3] -= r[k][i] * g[k];
    }
    for (int c = 0; c < 3; ++c) {
      int best = c;
      for (int i = c + 1; i < 3; ++i) if (std::fabs(m[i][c]) > std::fabs(m[best][c])) best = i;
      if (std::fabs(m[best][c]) < 0.05f) return false;
      std::swap(m[best], m[c]);
      for (int i = 0; i < 3; ++i) {
        if (i == c) continue;
        const float k = m[i][c] / m[c][c];
        for (int j = c; j < 4; ++j) m[i][j] -= k * m[c][j];
      }
    }
    off = {m[0][3] / m[0][0], m[1][3] / m[1][1], m[2][3] / m[2][2]};
    const V3 turnedOff{r[0][0] * off.x + r[0][1] * off.y + r[0][2] * off.z, r[1][0] * off.x + r[1][1] * off.y + r[1][2] * off.z,
                       r[2][0] * off.x + r[2][1] * off.y + r[2][2] * off.z};
    up = meanFelt - turnedOff;
    return std::fabs(Norm(up) - 1.0f) < 0.12f;
  }
  // For a faulty sensor only: take the direct solution when the filter has lost its way.
  void Rescue() {
    V3 up, off;
    // The solution leans on the gyro's turning over many seconds: a drift not yet measured makes up an error by itself.
    const float least = 0.4f + 80.0f * BiasDoubt();
    if (weight < 1.0f || !Solve(up, off) || (!faulty && Norm(off) < least)) return;
    solved = true;
    Faulted();
    const V3 here = Back(spin, up * (1.0f / Norm(up)));  // up, in the hand
    const V3 thought = Rotate(q, here);
    const float lean = std::acos(std::clamp(thought.z, -1.0f, 1.0f));
    if (lean < 0.30f && Norm(off - offset) < 0.35f) return;
    q = Unit(Between(thought, {0, 0, 1}) * q);
    offset = off;
    SetDiagonal(kT, 0.12f);
    SetDiagonal(kO, 0.15f);
    SetDiagonal(kV, 1.0f);
    velocity = {};
  }
  bool solved = false;
  float sinceRescue = 0, busy = 0;

  static V3 Unit3(int i) { return {i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f}; }
  static float Sq(float v) { return v * v; }
  void SetDiagonal(int at, float sigma) {
    for (int i = at; i < at + 3; ++i) {
      for (int j = 0; j < kN; ++j) p[i][j] = p[j][i] = 0;
      p[i][i] = sigma * sigma;
    }
  }
  void Begin(V3 force) {
    const float n = Norm(force);
    const float off = std::fabs(n - 1.0f);
    if (n > 0.2f) q = Between(force * (1.0f / n), {0, 0, 1});
    SetDiagonal(kT, 0.15f + std::min(off, 1.0f));
    SetDiagonal(kB, kFirstBias);
    SetDiagonal(kO, kFirstOffset);
    SetDiagonal(kV, 0.5f);
  }
  // A hand cannot push steadily by a fifth of a g for most of a second: it would be going at 1.6 m/s. A controller that
  // reads so has a sensor that is off by more than the small error the filter follows by itself.
  void Watch(V3 w, V3 force, float dt) {
    if (Dot(w, w) > 0.15f * 0.15f || Norm(force - calmForce) > 0.08f) {
      calm = 0;
      calmForce = force;
      return;
    }
    calmForce = calmForce + (force - calmForce) * std::min(dt * 5.0f, 1.0f);
    calm += dt;
    if (calm < 0.8f) return;
    calm = 0;
    const V3 left = calmForce - offset;
    const float n = Norm(left), off = std::fabs(n - 1.0f);
    if (off < 0.20f || n < 0.05f) return;
    Faulted();
    if (solved) return;  // Rescue looks after it
    // Shortest way back to 1 g; how the controller is turned later tells the rest.
    const V3 unit = left * (1.0f / n);
    const bool lost = seconds < 3.0f;
    offset = offset + unit * (n - 1.0f);
    SetDiagonal(kO, std::max(OffsetDoubt(), off));
    if (lost) q = Unit(Between(Rotate(q, unit), {0, 0, 1}) * q);
    SetDiagonal(kT, std::max(std::sqrt(std::max(p[0][0], p[1][1])), std::min(off, 0.6f) * (lost ? 1.0f : 0.1f)));
    SetDiagonal(kV, 0.1f);
    velocity = {};
  }

  void Correct() {
    const float t = window;
    Predict(t);
    if ((sinceRescue += t) > 0.5f) sinceRescue = 0, Rescue();
    // Correlated from one window to the next, so each counts for its share of the time it stays the same.
    const bool quiet = calm > 0.25f;  // starts over at 0.8
    const float pace = quiet ? 0.06f : kPace + kArm * fastest;
    const float rv = pace * pace * (kPaceTime / t);
    const float v[3] = {-velocity.x, -velocity.y, -velocity.z};
    for (int i = 0; i < 3; ++i) Scalar(kV + i, v[i], rv);
    Apply();
    for (V3& a : axes) a = {};
    push = {};
    window = turned = rough = fastest = 0;
  }

  // Error dynamics over the window. Attitude error in the room: th' = th - A db; dv' = dv - g [push]x th - g A do.
  // A: the hand's axes in the room, over time.
  void Predict(float t) {
    float f[kN][kN]{};
    for (int i = 0; i < kN; ++i) f[i][i] = 1;
    const float a[3][3] = {{axes[0].x, axes[1].x, axes[2].x}, {axes[0].y, axes[1].y, axes[2].y}, {axes[0].z, axes[1].z, axes[2].z}};
    const float c[3][3] = {{0, -push.z, push.y}, {push.z, 0, -push.x}, {-push.y, push.x, 0}};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) {
        f[kT + i][kB + j] = -a[i][j];
        f[kV + i][kT + j] = -kG * c[i][j];
        f[kV + i][kO + j] = -kG * a[i][j];
      }
    float fp[kN][kN];
    for (int i = 0; i < kN; ++i) {
      for (int j = 0; j < kN; ++j) fp[i][j] = p[i][j];
      const int first = i >= kV ? 0 : i < 3 ? kB : kN, last = i >= kV ? kO + 3 : i < 3 ? kO : 0;
      for (int k = first; k < last; ++k)
        if (k != i && f[i][k] != 0)
          for (int j = 0; j < kN; ++j) fp[i][j] += f[i][k] * p[k][j];
    }
    for (int i = 0; i < kN; ++i)
      for (int j = i; j < kN; ++j) {
        float v = fp[i][j];
        const int first = j >= kV ? 0 : j < 3 ? kB : kN, last = j >= kV ? kO + 3 : j < 3 ? kO : 0;
        for (int k = first; k < last; ++k)
          if (k != j && f[j][k] != 0) v += fp[i][k] * f[j][k];
        p[i][j] = p[j][i] = v;
      }
    const float th = Sq(kGyroNoise) * t + Sq(kScale * turned), ve = Sq(kG * rough) + 1e-6f;
    const float walk = faulty ? 20.0f : 1.0f;
    for (int i = 0; i < 3; ++i) {
      p[kT + i][kT + i] += th;
      p[kB + i][kB + i] = std::min(p[kB + i][kB + i] + Sq(kBiasWalk) * t, Sq(0.02f));
      p[kO + i][kO + i] += Sq(kOffsetWalk * walk) * t;
      p[kV + i][kV + i] += ve;
    }
  }

  // One direct measurement of one state. The corrections gather in dx.
  void Scalar(int at, float z, float r) {
    const float left = z - dx[at];
    float s = p[at][at] + r;
    const float far = left * left / s;
    if (far > 9.0f) s += r * (far / 9.0f - 1.0f) + p[at][at] * (far / 9.0f - 1.0f);  // an outlier pulls no harder than 3 sigma
    float k[kN];
    for (int i = 0; i < kN; ++i) k[i] = p[i][at] / s;
    if (at >= kV) {
      // The hand model is only a model. What it cannot see, the direction about the vertical, it may not turn. Of the
      // gyro's rest rate it may correct a little, and only what gravity shows: a tilt the gyro reports and gravity does
      // not. The part about the vertical, where a slow aim looks just the same, is measured at rest (Rest) and nowhere
      // else, so no way of moving the hand can be taken for a sensor error.
      k[2] = 0;
      const bool plain = !faulty && seconds > 8.0f && fastest < 1.0f && Norm(offset) < 0.25f;
      const V3 up = Back(q, {0, 0, 1});
      V3 b{k[kB], k[kB + 1], k[kB + 2]};
      b = (b - up * Dot(b, up)) * (plain ? kByGravity : 0.0f);
      k[kB] = b.x, k[kB + 1] = b.y, k[kB + 2] = b.z;
    }
    for (int i = 0; i < kN; ++i) dx[i] += k[i] * left;
    float row[kN];
    for (int i = 0; i < kN; ++i) row[i] = p[at][i];
    for (int i = 0; i < kN; ++i)
      for (int j = i; j < kN; ++j) p[i][j] = p[j][i] = p[i][j] - k[i] * row[j] - row[i] * k[j] + k[i] * k[j] * s;
    for (int i = 0; i < kN; ++i) p[i][i] = std::max(p[i][i], 1e-11f);
  }
  void Apply() {
    q = Unit(Turned({dx[0], dx[1], dx[2]}) * q);
    const auto keep = [](float v, float most) { return std::clamp(v, -most, most); };
    bias = {keep(bias.x + dx[3], 0.09f), keep(bias.y + dx[4], 0.09f), keep(bias.z + dx[5], 0.09f)};
    offset = {keep(offset.x + dx[6], 7), keep(offset.y + dx[7], 7), keep(offset.z + dx[8], 7)};
    velocity = velocity + V3{dx[9], dx[10], dx[11]};
    for (float& v : dx) v = 0;
  }
};
// A Joy-Con that lies still. Only here is the gyro's rest rate ("bias") measured. Held in a hand it is never still: a
// hand sways and trembles, and a slow aim is a movement the player means. Four signs, all for kLong seconds: the rate
// keeps to one value sample by sample, its smoothed value (a hand's tremor and sway) even more so, the acceleration
// does not change, and gravity stays where it was between the two halves (a slow tilt).
struct Rest {
  static constexpr float kLong = 1.5f;       // s
  static constexpr float kMost = 0.09f;      // rad/s, 5 deg/s: no sensor's rest rate is larger
  static constexpr float kNoise = 0.022f;    // rad/s, one sample against the mean
  static constexpr float kSway = 0.0045f;    // rad/s, the smoothed rate against the mean
  static constexpr float kShake = 0.020f;    // g
  static constexpr float kTilt = 0.0022f;    // g, one half against the other: 0.13 degrees
  V3 slow;             // the rate over the last third of a second
  V3 found;            // the measured rest rate, when `ready`
  bool ready = false;  // for one sample; the caller may still ask the system before it is used
  float still = 0;     // s
  uint32_t times = 0;  // measurements so far
  void Update(V3 r, V3 acc, float dt) {
    ready = false;
    slow = slow + (r - slow) * std::min(dt * 3.0f, 1.0f);
    soft = still > 0 ? soft + (r - soft) * std::min(dt * 30.0f, 1.0f) : r;
    if (dt > 0.02f || Norm(r) > kMost || (still > 0 && (Norm(r - mean) > kNoise || Norm(acc - meanAcc) > kShake || (still > 0.4f && Norm(soft - mean) > kSway)))) {
      still = 0;
      return;
    }
    if (still == 0) mean = r, meanAcc = acc, soft = r, first = second = {}, firstTime = secondTime = 0;
    still += dt;
    const float k = std::min(dt / still, 1.0f);
    mean = mean + (r - mean) * k;
    meanAcc = meanAcc + (acc - meanAcc) * k;
    if (still < kLong * 0.5f) first = first + acc * dt, firstTime += dt;
    else second = second + acc * dt, secondTime += dt;
    if (still < kLong) return;
    still = 0;
    if (firstTime <= 0 || secondTime <= 0 || Norm(first * (1.0f / firstTime) - second * (1.0f / secondTime)) > kTilt) return;
    found = mean;
    ready = true;
    ++times;
  }

 private:
  V3 mean, meanAcc, soft, first, second;
  float firstTime = 0, secondTime = 0;
};

// What the rest of the program sees: one per Joy-Con.
struct Tracker {
  Estimator filter;
  Rest rest;
  V3 bias, rate, last;  // rad/s; `rate` without the bias, `last` the one before
  V3 pull;              // rad/s^2, how the rate changes
  V3 force;             // g, up at rest: the acceleration without the sensor's offset
  float seconds = 0;
  uint32_t measured = 0;  // how often the rest rate was
  // Known from another day; one measured since is better.
  void Know(V3 rate) { if (measured == 0) filter.Know(rate); }
  // `sure`: asked when the controller seems to lie still, before its rate is taken for the rest rate.
  template <typename Sure>
  void Update(V3 raw, V3 acc, float dt, Sure sure) {
    rest.Update(raw, acc, dt);
    if (rest.ready && sure()) filter.MeasureBias(rest.found, 0.0004f), ++measured;
    last = seconds > 0 ? rate : raw - filter.bias;
    filter.Update(raw, acc, dt);
    bias = filter.bias;
    rate = raw - bias;
    force = acc * -1.0f - filter.offset;
    pull = dt > 0.02f || seconds <= 0 ? V3{} : (rate - last) * (1.0f / dt);
    seconds += dt;
  }
  void Update(V3 raw, V3 acc, float dt) {
    Update(raw, acc, dt, [] { return true; });
  }
  Quat Attitude() const { return filter.q; }
  V3 Up() const { return Back(filter.q, {0, 0, 1}); }
  // The attitude `ahead` seconds from the last sample, by the rate and by how it changes: a hand is quick to speed up and
  // to brake, and a straight line would be off by a quarter of a degree after 15 ms. A braking hand comes to a stop and
  // is never turned back.
  Quat Ahead(float ahead, float dt, float most = 0.2f) const {
    constexpr float kTurn = 0.030f;  // s: no hand changes its speed or its direction altogether in less
    const float speed = Norm(rate);
    if (ahead <= 0 || dt <= 0 || dt > 0.02f || speed < 1e-4f) return filter.q;
    const V3 way = rate * (1.0f / speed);
    float gain = Dot(pull, way);
    V3 bend = pull - way * gain;                       // the part that changes the direction
    const float turn = Norm(bend), sharp = speed / kTurn;  // none left in a hand that has stopped
    if (turn > sharp) bend = bend * (sharp / turn);
    gain = std::min(gain, speed / kTurn);
    const float now = std::max(speed + gain * dt * 0.5f, 0.0f);  // a sample's rate is the mean over its time
    float t = ahead;
    if (gain < 0) t = std::min(t, now / -gain);
    V3 lead = way * (now * t + 0.5f * gain * t * t) + bend * (0.5f * t * (dt + t));
    const float far = Norm(lead);
    if (far > most) lead = lead * (most / far);
    return Unit(filter.q * Turned(lead));
  }
};
}  // namespace fusion
