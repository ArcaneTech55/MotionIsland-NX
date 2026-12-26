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

  // A measurement of the gyro's rate at rest.
  void MeasureBias(V3 rate, float sigma) {
    const float z[3] = {rate.x - bias.x, rate.y - bias.y, rate.z - bias.z};
    for (int i = 0; i < 3; ++i) Scalar(kB + i, z[i], sigma * sigma);
    Apply();
  }
  float BiasDoubt() const { return std::sqrt(std::max({p[kB][kB], p[kB + 1][kB + 1], p[kB + 2][kB + 2]})); }
  float OffsetDoubt() const { return std::sqrt(std::max({p[kO][kO], p[kO + 1][kO + 1], p[kO + 2][kO + 2]})); }
  bool Faulty() const { return faulty; }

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
  static constexpr float kBiasWalk = 5e-5f;     // rad/s per root second
  static constexpr float kFirstOffset = 0.05f;  // g
  WUHU_TUNED float kOffsetWalk = 4e-4f;   // g per root second
  WUHU_TUNED float kGyroNoise = 4e-4f;    // rad per root second
  WUHU_TUNED float kScale = 0.004f;       // the gyro's scale error, by the angle turned
  // How fast a hand is when it is not swinging, and for how long at a time.
  WUHU_TUNED float kPace = 0.7f, kPaceTime = 0.35f;
  WUHU_TUNED float kStir = 0.003f;
  WUHU_TUNED float kLean = 0.0010f;   // rad/s
  WUHU_TUNED float kArm = 1.0f;       // m: a swing's speed by its rate
  WUHU_TUNED float kClipped = 25.0f;  // g
  float p[kN][kN]{};
  float dx[kN]{};
  V3 lastRate, axes[3], push;
  float window = 0, turned = 0, rough = 0, fastest = 0, clipped = 0, stirred = 0;
  // A quiet controller must read 1 g.
  V3 calmForce;
  float calm = 0;
  bool faulty = false;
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
    if (weight < 1.0f || !Solve(up, off) || (!faulty && Norm(off) < 0.4f)) return;
    solved = faulty = true;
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
    faulty = true;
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
    stirred = stirred * std::exp(-t / 1.5f) + turned;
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
      // The hand model is only a model. What it cannot see, the direction about the vertical, it may not turn; and the
      // lean that swings leave in it is no gyro bias, however often it is seen.
      k[2] = 0;
      for (int i = kB; i < kB + 3; ++i) k[i] *= std::max(1.0f - Sq(kLean + kStir * stirred) / p[i][i], 0.0f);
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
// Lying on a table, or held as still as a hand can. The table is a sure measurement; a quiet hand may well be
// turning slowly, so it is a weak one that only many such moments add up.
struct Rest {
  V3 mean, meanAcc;
  float still = 0;
  static constexpr float kFirst = 3.0f, kLongest = 6.0f, kPatience = 30.0f;  // s
  static constexpr float kQuiet = 0.007f, kAim = 12.0f, kSway = 1.5f, kAlike = 0.003f, kBrief = 0.008f, kMoving = 0.06f, kSlow = 3.0f, kHalves = 0.5f, kEven = 0.02f, kSpan = 0.08f;  // rad/s: the first moment's doubt
  V3 alike;          // what the quiet moments have shown lately,
  float agreed = 0;  // and for how many seconds of them
  V3 firstUp;
  bool otherPose = false;
  float turned = 0;  // rad about the vertical at that same rate, if it was a turn
  // Gravity shows every turn but one about the vertical, so only that part can be an aim taken for an error.
  static constexpr float kDeliberate = 0.006f;  // rad/s: nobody aims more slowly than that on purpose
  static constexpr float kTooFar = 0.7f;        // rad: nor at one unchanging rate across more than a screen
  V3 slow, sum, sumSlow, early, firstAcc, lastAcc;
  float seconds = 0, weight = 0, split = 0, square = 0;
  float period = kFirst;  // of this quiet moment: longer and longer until the hand moves
  void Update(V3 r, V3 acc, float dt, Estimator& rate) {
    if (Norm(r) > 0.09f || (still > 0 && (Norm(r - mean) > 0.010f || Norm(acc - meanAcc) > 0.015f))) {
      mean = r;
      meanAcc = acc;
      still = 0;
    } else {
      still += dt;
      const float k = std::min(dt / still, 1.0f);
      mean = mean + (r - mean) * k;
      meanAcc = meanAcc + (acc - meanAcc) * k;
      if (still >= 1.0f) {
        rate.MeasureBias(mean, 0.0003f);
        still = agreed = 0;
        seconds = 0;
        return;
      }
    }
    const float g = Norm(acc);
    slow = slow + (r - slow) * std::min(dt * kSlow, 1.0f);
    if (dt > 0.02f || Norm(r - rate.bias) > 0.30f || Norm(slow - rate.bias) > kMoving || std::fabs(g - 1.0f) > 0.25f || (seconds > 0.2f && Norm(lastAcc - firstAcc) > kSpan)) {
      seconds = 0;
      period = kFirst;
      return;
    }
    if (seconds == 0) {
      firstAcc = lastAcc = acc;
      sum = sumSlow = early = {};
      weight = split = square = 0;
    }
    // Tapered at both ends: a fraction of a tremor's cycle there otherwise looks like a steady turn.
    const float u = std::min((seconds + 0.5f * dt) / period, 1.0f);
    const float shape = u * (1.0f - u), w = dt * shape * shape;
    sum = sum + r * w;
    sumSlow = sumSlow + slow * w;
    square += Dot(slow, slow) * w;
    weight += w;
    seconds += dt;
    if (seconds <= period * 0.5f) early = sum, split = weight;
    if (seconds <= 0.2f) firstAcc = firstAcc + (acc - firstAcc) * (dt / seconds);
    lastAcc = lastAcc + (acc - lastAcc) * std::min(dt / 0.1f, 1.0f);
    if (seconds < period) return;
    seconds = 0;
    if (split <= 0 || weight <= split) return;
    const V3 measured = sum * (1.0f / weight), a = early * (1.0f / split), b = (sum - early) * (1.0f / (weight - split));
    // A hand that keeps its place wanders about it, so the mean over a longer moment is surer by its length. The
    // faster it seems to turn, the more likely it is a slow aim: that counts for little, and as much to either side.
    float doubt = kQuiet * kFirst / period;
    const float known = rate.BiasDoubt(), off = Norm(measured - rate.bias);
    const float uneven = Norm(a - b);
    const bool steady = uneven < kEven && Norm(measured) < 0.025f;
    const V3 middle = sumSlow * (1.0f / weight);
    const float sway = std::sqrt(std::max(square / weight - Dot(middle, middle), 0.0f));
    const float part = kFirst / period;  // a sway cancels out over several of its cycles
    doubt = std::max({doubt, kBrief * part * part, kSway * sway * part * part, kHalves * uneven});
    // Nobody turns at one and the same slow rate for long, in this pose and the next: that is the sensor's own error.
    bool mayAim = true;
    if (steady) {
      const bool same = Norm(measured - alike) < std::max(kAlike, doubt);
      agreed = same ? agreed + period : period;
      // A sensor's error belongs to the sensor, a slow turn to the room: only when the hand has been held in another way
      // meanwhile, and the rate in the hand's own axes is still the same, can the two be told apart.
      const V3 up = lastAcc * (-1.0f / std::max(Norm(lastAcc), 0.1f));
      if (!same) firstUp = up, otherPose = false;
      else if (Dot(up, firstUp) < 0.90f) otherPose = true;
      alike = same ? alike + (measured - alike) * (period / std::min(agreed, 30.0f)) : measured;
      const float aside = std::fabs(Dot(alike, up));
      turned = same ? turned + aside * period : aside * period;
      mayAim = aside > kDeliberate && turned < kTooFar;
    }
    if (agreed < kPatience || (!otherPose && mayAim)) {
      doubt = std::max(doubt, kAim * Norm(measured));
      if (off > 2.0f * std::sqrt(known * known + doubt * doubt)) doubt = std::max(doubt, 2.0f * off);
    }
    if (steady) rate.MeasureBias(measured, doubt);
    // An uneven moment is looked at for longer, not simply again: short ones would only ever catch a sway at its crest.
    period = std::min(period * 2.0f, kLongest);
  }
};

// What the rest of the program sees: one per Joy-Con.
struct Tracker {
  Estimator filter;
  Rest rest;
  V3 bias, rate, last;  // rad/s; `rate` without the bias, `last` the one before
  V3 force;             // g, up at rest: the acceleration without the sensor's offset
  float seconds = 0;
  void Update(V3 raw, V3 acc, float dt) {
    rest.Update(raw, acc, dt, filter);
    last = seconds > 0 ? rate : raw - filter.bias;
    filter.Update(raw, acc, dt);
    bias = filter.bias;
    rate = raw - bias;
    force = acc * -1.0f - filter.offset;
    seconds += dt;
  }
  Quat Attitude() const { return filter.q; }
  V3 Up() const { return Back(filter.q, {0, 0, 1}); }
  // The attitude `ahead` seconds from the last sample. A hand that brakes will have stopped by then, so the lead shrinks
  // with the braking and never turns a stopping hand back.
  Quat Ahead(float ahead, float dt, float most = 0.2f) const {
    const float speed2 = Dot(rate, rate);
    if (ahead <= 0 || dt <= 0 || dt > 0.02f || speed2 < 1e-8f) return filter.q;
    const float braking = Dot(last - rate, rate) / dt;
    float lead = ahead;
    if (braking > 0) {
      const float stop = speed2 / braking;
      lead = std::min(lead, stop);
      lead *= 1.0f - 0.5f * lead / stop;
    }
    if (speed2 * lead * lead > most * most) lead = most / std::sqrt(speed2);
    return Unit(filter.q * Turned(rate * lead));
  }
};
}  // namespace fusion
