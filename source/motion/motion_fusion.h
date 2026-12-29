// MotionIsland NX: orientation of a Joy-Con from its gyro and accelerometer.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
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

// What the console's calibration left over: the accelerometer's zero and the gyro's gain on each axis, constants of a sensor.
// Two things can be known without guessing: held calmly it must read 1 g in every pose, and from one calm moment to the next
// gravity must have turned as the gyro did. Both are kept as one sum of squares. In a player's recordings the zeros were off
// by 0.16 to 0.3 g, "down" by 9 to 21 degrees, and the right Joy-Con's gyro by +6 % in pitch and -7 % in roll, the same in
// every session: a full swing and back then ends 6 degrees from where the hand is.
struct Level {
  static constexpr float kCalm = 0.1f;     // s
  static constexpr float kSlow = 0.6f;     // rad/s
  static constexpr float kShake = 0.05f;   // g
  static constexpr float kGuess = 0.15f;   // g: how far off a sensor is before anything is known
  static constexpr float kLength = 0.02f;  // g: a calm hand still sways, and the scale is not perfect either
  static constexpr float kSure = 0.03f;    // g: 1.7 degrees
  static constexpr float kGainGuess = 0.05f, kGainSure = 0.02f, kGainMost = 0.12f;
  static constexpr float kFull = 31.2f;    // rad/s: the console reports no more than 5 turns a second on an axis
  static constexpr int kPoses = 24;
  V3 offset, gain;     // g; the share the gyro reads too little
  float doubt = kGuess, misfit = 0;  // g
  V3 gainDoubt{kGainGuess, kGainGuess, kGainGuess};
  V3 down;             // the last calm reading, as measured
  bool fresh = false;  // a calm moment ended with this sample
  bool dropped = false;  // it was another sensor than the one learnt: all of it is forgotten
  // Only an answer that fits every pose, and of a size a sound sensor can have. Further off it is broken: Rescue's case.
  bool Sure() const { return doubt < kSure && misfit < 0.08f && Norm(offset) < 0.6f; }
  // What to multiply a measured rate by; 1 on an axis that is not known yet.
  V3 Gain() const {
    const auto one = [&](float g, float d) { return Sure() && d < kGainSure ? 1.0f + std::clamp(g, -kGainMost, kGainMost) : 1.0f; };
    return {one(gain.x, gainDoubt.x), one(gain.y, gainDoubt.y), one(gain.z, gainDoubt.z)};
  }
  // The same sensor after the controller was attached anew: what was learnt stays, the movement it was in does not.
  // `other`: perhaps not the same one after all; then a few movements outweigh what is kept.
  Level Kept(bool other) const {
    Level l = *this;
    if (other) {
      for (auto& row : l.a) for (float& v : row) v *= 0.2f;
      for (float& v : l.b) v *= 0.2f;
    }
    l.since = l.within = {};
    l.time = l.turned = l.passed = 0;
    l.haveLast = l.fresh = false;
    for (V3& s : l.swept) s = {};
    return l;
  }
  // What an earlier evening learnt. It counts as much as a few minutes of play: a sensor the console has calibrated anew
  // since then outweighs it, and Estimator::Doubt replaces it when what is learnt now says otherwise.
  static Level From(V3 offset, V3 gain, bool gainKnown) {
    constexpr float kOffset = 0.015f, kGain = 0.015f;
    Level l;
    const float x[kN] = {offset.x, offset.y, offset.z, gain.x, gain.y, gain.z};
    for (int i = 0; i < (gainKnown ? kN : 3); ++i) {
      const float s = i < 3 ? kOffset : kGain;
      l.a[i][i] = 1.0f / (s * s);
      // With the first guess's share, or every evening would bring it a little nearer to nothing.
      l.b[i] = (l.a[i][i] + 1.0f / (i < 3 ? kGuess * kGuess : kGainGuess * kGainGuess)) * x[i];
    }
    l.Solve();
    return l;
  }
  bool GainSure() const { return Sure() && std::max({gainDoubt.x, gainDoubt.y, gainDoubt.z}) < kGainSure; }
  // `rate` without its rest rate but with the gain as measured; `step` the turn made from it.
  void Update(V3 rate, V3 force, Quat step, float dt) {
    fresh = dropped = false;
    const Quat middle = since;
    since = Unit(since * step);
    if (haveLast) {
      turned += Norm(rate) * dt;
      passed += dt;
      const float r[3] = {rate.x * dt, rate.y * dt, rate.z * dt};
      const V3 one[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
      for (int i = 0; i < 3; ++i) swept[i] = swept[i] + (Rotate(middle, one[i]) + Rotate(since, one[i])) * (0.5f * r[i]);
    }
    // Reports are missing or the gyro was at its end: nobody knows how it turned.
    if (dt > 0.02f || std::max({std::fabs(rate.x), std::fabs(rate.y), std::fabs(rate.z)}) > kFull) haveLast = false;
    if (dt > 0.02f || Norm(force) < 0.2f || Dot(rate, rate) > kSlow * kSlow || (time > 0 && Norm(force - mean) > kShake)) {
      time = 0;
      return;
    }
    if (time == 0) mean = force, within = {};
    within = Unit(within * step);
    time += dt;
    mean = mean + (force - mean) * std::min(dt / time, 1.0f);
    if (time < kCalm) return;
    time = 0;
    down = mean;
    fresh = true;
    // Clearly not the sensor that was learnt: start again.
    if (Sure() && std::fabs(Norm(mean - offset) - 1.0f) > 0.12f) {
      if (++wrong >= 12) *this = {}, dropped = true;
      return;
    }
    wrong = 0;
    if (haveLast && turned > 0.35f && turned < 25.0f && passed < 6.0f) Turn();
    haveLast = true;
    last = mean;
    since = {};
    for (V3& s : swept) s = {};
    turned = passed = 0;
    Pose();
    Solve();
  }

 private:
  static constexpr int kN = 6;  // offset, gain
  V3 mean, last, swept[3];      // swept: how far it turned about each of its axes, in the pose of the last calm moment
  Quat since, within;
  float time = 0, turned = 0, passed = 0;
  bool haveLast = false;
  int wrong = 0, poses = 0, next = 0;
  V3 pose[kPoses];
  float a[kN][kN]{}, b[kN]{};  // the movements' share: a x = b
  // now - o = R^T (last - o), R the turn between them; a gain error turns R by `swept` times the gain.
  void Turn() {
    const V3 one[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, y = mean - Back(since, last), v = last - offset;
    float g[3][kN];
    for (int i = 0; i < 3; ++i) {
      const V3 o = one[i] - Back(since, one[i]), k = Back(since, Cross(v, swept[i]));
      g[0][i] = o.x, g[1][i] = o.y, g[2][i] = o.z;
      g[0][3 + i] = k.x, g[1][3 + i] = k.y, g[2][3 + i] = k.z;
    }
    const float s = 0.03f + 0.006f * turned, w = 1.0f / (s * s), z[3] = {y.x, y.y, y.z};
    // A movement that fits nothing (a knock, a slipped report) does not count.
    if (Sure()) {
      const float x[kN] = {offset.x, offset.y, offset.z, gain.x, gain.y, gain.z};
      float far = 0;
      for (int k = 0; k < 3; ++k) {
        float e = z[k];
        for (int i = 0; i < kN; ++i) e -= g[k][i] * x[i];
        far += e * e;
      }
      if (far > 16.0f * s * s) return;
    }
    for (int i = 0; i < kN; ++i) {
      for (int j = 0; j < kN; ++j)
        for (int k = 0; k < 3; ++k) a[i][j] += w * g[k][i] * g[k][j];
      for (int k = 0; k < 3; ++k) b[i] += w * g[k][i] * z[k];
    }
  }
  // One entry for every 14 degrees of pose, so that a long rest in one does not outweigh the others.
  void Pose() {
    const float n = Norm(mean);
    for (int i = 0; i < poses; ++i)
      if (Dot(pose[i], mean) > 0.97f * n * Norm(pose[i])) {
        pose[i] = pose[i] + (mean - pose[i]) * 0.2f;
        return;
      }
    pose[next] = mean;
    next = (next + 1) % kPoses;
    poses = std::min(poses + 1, kPoses);
  }
  void Solve() {
    float x[kN] = {offset.x, offset.y, offset.z, gain.x, gain.y, gain.z};
    double m[kN][2 * kN];
    for (int round = 0; round < 4; ++round) {
      double r[kN];
      for (int i = 0; i < kN; ++i) {
        const double prior = i < 3 ? 1.0 / (kGuess * kGuess) : 1.0 / (kGainGuess * kGainGuess);
        r[i] = b[i] - prior * x[i];
        for (int j = 0; j < kN; ++j) {
          m[i][j] = a[i][j] + (i == j ? prior : 0.0);
          m[i][kN + j] = i == j;
          r[i] -= static_cast<double>(a[i][j]) * x[j];
        }
      }
      for (int p = 0; p < poses; ++p) {
        const V3 d = pose[p] - V3{x[0], x[1], x[2]};
        const float n = std::max(Norm(d), 0.05f), e = n - 1.0f, u[3] = {d.x / n, d.y / n, d.z / n};
        const float w = 1.0f / (kLength * kLength) * std::min(1.0f, 0.05f / std::max(std::fabs(e), 1e-4f));
        for (int i = 0; i < 3; ++i) {
          r[i] += w * u[i] * e;
          for (int j = 0; j < 3; ++j) m[i][j] += w * u[i] * u[j];
        }
      }
      // Symmetric and, with the prior, positive: no pivoting.
      for (int c = 0; c < kN; ++c) {
        const double d = 1.0 / m[c][c];
        for (int j = 0; j < 2 * kN; ++j) m[c][j] *= d;
        for (int i = 0; i < kN; ++i) {
          const double k = m[i][c];
          if (i == c || k == 0) continue;
          for (int j = 0; j < 2 * kN; ++j) m[i][j] -= k * m[c][j];
        }
      }
      for (int i = 0; i < kN; ++i)
        for (int j = 0; j < kN; ++j) x[i] += static_cast<float>(m[i][kN + j] * r[j]);
    }
    offset = {x[0], x[1], x[2]};
    gain = {x[3], x[4], x[5]};
    const auto root = [&](int i) { return static_cast<float>(std::sqrt(m[i][kN + i])); };
    doubt = static_cast<float>(std::sqrt(m[0][kN] + m[1][kN + 1] + m[2][kN + 2]));
    gainDoubt = {root(3), root(4), root(5)};
    misfit = 0;
    for (int p = 0; p < poses; ++p) misfit = std::max(misfit, std::fabs(Norm(pose[p] - offset) - 1.0f));
  }
};

// What the gyro reads too much while it moves. The console corrects the rest rate itself and holds a Joy-Con that lies still at
// exactly 0, so a measurement at rest says nothing: in a player's recordings 0.2 to 0.8 degrees a second were left in movement.
// Gravity shows it. Between two moments in which the hand is really calm it must have turned as the gyro says; a slow turn that
// is meant moves gravity as well and is no error. It is told by the past ten minutes, as it changes with the evening.
struct Drift {
  static constexpr float kCalm = 0.15f, kSlow = 0.35f, kShake = 0.04f, kOff = 0.03f;  // s, rad/s, g, g
  WUHU_TUNED float kGuess = 0.006f;                                                 // rad/s
  WUHU_TUNED float kMemory = 600.0f;                                                // s
  static constexpr float kMoves = 0.017f;                                           // rad/s: slower, the console holds it at 0
  V3 bias;  // rad/s, nearer to 0 the less is known
  uint32_t seen = 0;
  // The console's zero is one: nothing is taken off a Joy-Con that lies still.
  static float Share(V3 raw) { const float n = Dot(raw, raw); return n / (n + kMoves * kMoves); }
  // `rate`: with the gain, without this. `force`: without the sensor's zero. `known`: that zero is.
  void Update(V3 rate, V3 raw, V3 force, bool known, float dt) {
    if (dt > 0.02f || !known) {
      have = false;
      calm = 0;
      before = rate;
      return;
    }
    const V3 step = (rate + before) * (0.5f * dt) + Cross(before, rate) * (dt * dt / 12.0f);
    const Quat middle = Unit(q * Turned(step * 0.5f));
    q = Unit(q * Turned(step));
    before = rate;
    turned += Norm(rate) * dt;
    passed += dt;
    const float share = Share(raw) * dt;
    const V3 one[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; ++i) lasted[i] = lasted[i] + Rotate(middle, one[i]) * share;
    if (Dot(rate, rate) > kSlow * kSlow || std::fabs(Norm(force) - 1.0f) > kOff || (calm > 0 && Norm(force - mean) > kShake)) {
      calm = 0;
      return;
    }
    if (calm == 0) mean = force;
    calm += dt;
    mean = mean + (force - mean) * std::min(dt / calm, 1.0f);
    if (calm < kCalm) return;
    calm = 0;
    if (have && passed < 10.0f) {
      if (turned < 0.35f && passed < 1.5f) return;
      Learn();
    }
    have = true;
    last = mean;
    q = {};
    turned = passed = 0;
    for (V3& l : lasted) l = {};
  }

 private:
  Quat q;
  V3 before, last, mean, lasted[3];
  float calm = 0, turned = 0, passed = 0, a[3][3]{}, b[3]{};
  bool have = false;
  void Learn() {
    const V3 y = mean - Back(q, last);
    V3 g[3];
    for (int i = 0; i < 3; ++i) g[i] = Back(q, Cross(last, lasted[i])) * -1.0f;
    const float s = 0.012f + 0.004f * turned, off = Norm(y - g[0] * bias.x - g[1] * bias.y - g[2] * bias.z);
    const float w = 1.0f / (s * s) * std::min(1.0f, 3.0f * s / std::max(off, 1e-6f)), fade = std::exp(-passed / kMemory);
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) a[i][j] = a[i][j] * fade + w * Dot(g[i], g[j]);
      b[i] = b[i] * fade + w * Dot(g[i], y);
    }
    const float p = 1.0f / (kGuess * kGuess);
    const V3 m[3] = {{a[0][0] + p, a[0][1], a[0][2]}, {a[1][0], a[1][1] + p, a[1][2]}, {a[2][0], a[2][1], a[2][2] + p}}, r{b[0], b[1], b[2]};
    const V3 c0 = Cross(m[1], m[2]), c1 = Cross(m[2], m[0]), c2 = Cross(m[0], m[1]);
    bias = (c0 * r.x + c1 * r.y + c2 * r.z) * (1.0f / Dot(m[0], c0));
    ++seen;
  }
};

class Estimator {
 public:
  Quat q;               // hand -> room
  V3 bias, offset;      // rad/s; g, in the sign of the specific force (up at rest)
  V3 velocity;          // m/s
  float seconds = 0;
  Level level;
  Drift drift;
#ifdef WUHU_TUNING
  bool useDrift = true;
#else
  static constexpr bool useDrift = true;
#endif

  // One sample: `rate` as measured, `acc` as libnx gives it. Returns the rate without the bias.
  void Update(V3 rate, V3 acc, float dt) {
    const V3 force = acc * -1.0f;
    if (seconds == 0) {
      if (level.Sure()) offset = level.offset;
      Begin(force - offset);
      if (level.Sure()) SetDiagonal(kO, 0.01f), known = true;
    }
    const V3 scale = level.Gain(), calm = Zeroed(rate, rate - bias);
    drift.Update({calm.x * scale.x, calm.y * scale.y, calm.z * scale.z}, rate, force - level.offset, level.Sure(), dt);
    const V3 plain = Settled(rate);
    const V3 w{plain.x * scale.x, plain.y * scale.y, plain.z * scale.z};
    const V3 before = seconds > 0 ? lastRate : w, plainBefore = seconds > 0 ? lastPlain : plain;
    lastPlain = plain;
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
    // The console reports at most 5 turns a second on an axis and 7 g: beyond that a sensor says little.
    const bool full = std::max({std::fabs(rate.x), std::fabs(rate.y), std::fabs(rate.z)}) > Level::kFull;
    turned += Norm(w) * dt * (full ? 15.0f : 1.0f);
    const float most = std::max({std::fabs(acc.x), std::fabs(acc.y), std::fabs(acc.z)});
    const float hard = Norm(force - offset);
    fastest = std::max(fastest, Norm(w));
    // A cut with a straight arm pulls over 30 g. Inside its range the sensor is off by a couple of percent of what it reads.
    if (most > 6.9f) clipped = 0.02f;
    rough += (clipped > 0 ? kClipped : 0.004f + 0.02f * std::fabs(hard - 1.0f)) * dt;
    clipped -= dt;
    Watch(w, force, dt);
    spin = Unit(spin * Turned(turn));
    // Only from a hand that has hardly turned for a moment: a swing's own pull is as large as what is sought here.
    busy = std::max(Norm(w), busy * (1.0f - std::min(dt * 6.0f, 1.0f)));
    if (busy < kEasy) Gather(force, dt);
    level.Update(plain, force, Turned((plain + plainBefore) * (0.5f * dt) + Cross(plainBefore, plain) * (dt * dt / 12.0f)), dt);
    if (doubted) Doubt(plain, force, dt, plainBefore);
    if (level.dropped && known) {
      known = false;
      offset = {};
      SetDiagonal(kO, kFirstOffset);
    }
    if (level.fresh && level.Sure()) Known();
    else if (level.fresh && !faulty) Upright();
    if (window >= kWindow) Correct();
  }
  // `level` is from another evening. The console may have been calibrated since, and held in one way a wrong zero can still
  // read 1 g. So the sensor is learnt from nothing beside it, and what is learnt now wins if the two do not agree.
  void Remember(const Level& kept) { level = kept, rival = {}, doubted = true; }
  bool Proven() const { return !doubted; }
  V3 Up() const { return Back(q, {0, 0, 1}); }
  // How it really turns: without the rest rate, and with the gain as far as that is known.
  V3 Rate(V3 raw) const {
    const V3 r = Settled(raw), g = level.Gain();
    return {r.x * g.x, r.y * g.y, r.z * g.z};
  }
  // An exact 0 is the console saying "it lies still", with the bias already gone. Taking the bias off again would turn a
  // Joy-Con on a table backwards, by its whole rest rate.
  V3 Settled(V3 raw) const {
    return Zeroed(raw, raw - bias - (useDrift ? drift.bias * Drift::Share(raw) : V3{}));
  }
  static V3 Zeroed(V3 raw, V3 r) { return {raw.x == 0 ? 0 : r.x, raw.y == 0 ? 0 : r.y, raw.z == 0 ? 0 : r.z}; }
  // What the accelerometer says without its own error, as far as that is known.
  V3 Force(V3 force) const { return force - (level.Sure() ? level.offset : offset); }

  // A measurement of the gyro's rate at rest. It is a sure one: far from what was thought, it is the thought that was wrong.
  void MeasureBias(V3 rate, float sigma) {
    const float far = Norm(rate - bias);
    if (far > 2.0f * BiasDoubt()) SetDiagonal(kB, far);
    const float z[3] = {rate.x - bias.x, rate.y - bias.y, rate.z - bias.z};
    for (int i = 0; i < 3; ++i) Scalar(kB + i, z[i], sigma * sigma);
    Apply();
    certain = bias;
    drift = {};  // it was guessed from movements; this is the sensor's own word
  }
  // The rest rate of an earlier evening: a start, until the Joy-Con lies still again. A sensor changes a little with its warmth.
  void RememberBias(V3 rate) {
    bias = certain = rate;
    SetDiagonal(kB, 0.003f);
  }
  float BiasDoubt() const { return std::sqrt(std::max({p[kB][kB], p[kB + 1][kB + 1], p[kB + 2][kB + 2]})); }
  float OffsetDoubt() const { return std::sqrt(std::max({p[kO][kO], p[kO + 1][kO + 1], p[kO + 2][kO + 2]})); }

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
  WUHU_TUNED float kArm = 1.0f;       // m: a swing's speed by its rate
  WUHU_TUNED float kClipped = 25.0f;  // g
  bool known = false;
  Level rival;
  bool doubted = false;
  void Doubt(V3 plain, V3 force, float dt, V3 before) {
    rival.Update(plain, force, Turned((plain + before) * (0.5f * dt) + Cross(before, plain) * (dt * dt / 12.0f)), dt);
    if (!rival.fresh || !rival.Sure()) return;
    doubted = false;
    if (Norm(rival.offset - level.offset) > 0.08f) level = rival;
  }
  // The sensor's error is known: from here on it is a constant. The hand is calm at this moment, so "down" is what it reads.
  void Known() {
    offset = level.offset;
    SetDiagonal(kO, 0.004f);
    if (known) {
      // A calm hand and a sensor that is known: if "down" is elsewhere than thought (reports were missing, a hard cut), the
      // thought was too sure of itself. It then follows within a few samples.
      const V3 felt = level.down - offset;
      const float lean = std::acos(std::clamp(Dot(Up(), felt * (1.0f / Norm(felt))), -1.0f, 1.0f));
      if (lean > 0.035f && lean > 2.0f * std::sqrt(std::max(p[0][0], p[1][1]))) {
        SetDiagonal(kT, lean);
        SetDiagonal(kV, 0.1f);
        velocity = {};
      }
      return;
    }
    known = true;
    const V3 up = level.down - offset;
    q = Unit(Between(Rotate(q, up * (1.0f / Norm(up))), {0, 0, 1}) * q);
    SetDiagonal(kT, 0.03f);
    SetDiagonal(kV, 0.1f);
    velocity = {};
    // bias as it was: it was never touched by the accelerometer
  }
  // Attached in the middle of a movement, the first sample's "down" can be anywhere. The first calm moment tells.
  void Upright() {
    const V3 felt = level.down - offset;
    const float n = Norm(felt);
    if (std::fabs(n - 1.0f) > 0.2f) return;
    const V3 thought = Rotate(q, felt * (1.0f / n));
    const float lean = std::acos(std::clamp(thought.z, -1.0f, 1.0f));
    if (lean < 0.6f) return;
    q = Unit(Between(thought, {0, 0, 1}) * q);
    SetDiagonal(kT, 0.3f);
    SetDiagonal(kV, 0.3f);
    velocity = {};
  }
  float p[kN][kN]{};
  float dx[kN]{};
  V3 lastRate, lastPlain, axes[3], push;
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
    if (known || weight < 1.0f || !Solve(up, off) || (!faulty && Norm(off) < least)) return;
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
    if (Norm(certain) == 0) SetDiagonal(kB, kFirstBias);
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
    if (known || off < 0.20f || n < 0.05f) return;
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
      // The hand model is only a model. What it cannot see, the direction about the vertical, it may not turn, and the
      // gyro is taken at its word: its rest rate is measured at rest (Rest) and nowhere else, so no way of moving the
      // hand can be taken for a sensor error.
      k[2] = k[kB] = k[kB + 1] = k[kB + 2] = 0;
      if (known) k[kO] = k[kO + 1] = k[kO + 2] = 0;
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
  uint32_t masked = 0;  // times it lay still, but the console had put 0 in the place of the rate
  void Update(V3 r, V3 acc, float dt) {
    ready = false;
    slow = slow + (r - slow) * std::min(dt * 3.0f, 1.0f);
    soft = still > 0 ? soft + (r - soft) * std::min(dt * 30.0f, 1.0f) : r;
    if (dt > 0.02f || Norm(r) > kMost || (still > 0 && (Norm(r - mean) > kNoise || Norm(acc - meanAcc) > kShake || (still > 0.4f && Norm(soft - mean) > kSway)))) {
      still = 0;
      return;
    }
    if (still == 0) mean = r, meanAcc = acc, soft = r, first = second = {}, firstTime = secondTime = 0, zeros = samples = 0;
    // No gyro reads exactly 0 on an axis again and again. That is the console's own correction, and says nothing about the rate
    // the sensor has as soon as it moves. Up to 2.2 it was taken for a perfect measurement: "no drift", and very sure of it.
    ++samples;
    if (r.x == 0 || r.y == 0 || r.z == 0) ++zeros;
    still += dt;
    const float k = std::min(dt / still, 1.0f);
    mean = mean + (r - mean) * k;
    meanAcc = meanAcc + (acc - meanAcc) * k;
    if (still < kLong * 0.5f) first = first + acc * dt, firstTime += dt;
    else second = second + acc * dt, secondTime += dt;
    if (still < kLong) return;
    still = 0;
    if (firstTime <= 0 || secondTime <= 0 || Norm(first * (1.0f / firstTime) - second * (1.0f / secondTime)) > kTilt) return;
    if (zeros * 10 > samples) {
      ++masked;
      return;
    }
    found = mean;
    ready = true;
    ++times;
  }

 private:
  V3 mean, meanAcc, soft, first, second;
  float firstTime = 0, secondTime = 0;
  int zeros = 0, samples = 0;
};

// What the rest of the program sees: one per Joy-Con.
struct Tracker {
  Estimator filter;
  Rest rest;
  V3 bias, rate, last;  // rad/s; `rate` without the bias, `last` the one before
  V3 pull;              // rad/s^2, how the rate changes
  V3 force;             // g, up at rest: the acceleration without the sensor's own error
  float seconds = 0;
  uint32_t measured = 0;  // how often the rest rate was
  // `sure`: asked when the controller seems to lie still, before its rate is taken for the rest rate.
  template <typename Sure>
  void Update(V3 raw, V3 acc, float dt, Sure sure) {
    // An empty report: the sensor is starting or stopping. Taken for a measurement it would mean free fall.
    if (acc.x == 0 && acc.y == 0 && acc.z == 0) {
      last = rate = pull = {};
      return;
    }
    rest.Update(raw, acc, dt);
    if (rest.ready && sure()) filter.MeasureBias(rest.found, 0.0004f), ++measured;
    last = seconds > 0 ? rate : filter.Rate(raw);
    filter.Update(raw, acc, dt);
    bias = filter.bias;
    rate = filter.Rate(raw);
    force = filter.Force(acc * -1.0f);
    pull = dt > 0.02f || seconds <= 0 ? V3{} : (rate - last) * (1.0f / dt);
    seconds += dt;
  }
  void Update(V3 raw, V3 acc, float dt) {
    Update(raw, acc, dt, [] { return true; });
  }
  // The same Joy-Con as before, attached anew.
  void Know(const Level& learnt, bool other = false) { filter.level = learnt.Kept(other); }
  // What an earlier evening learnt of this Joy-Con. While it plays already, the filter takes it over at the next calm moment.
  void Remember(const Level& kept) { filter.Remember(kept); }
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

// What was learnt of each controller while the program runs. The players menu, a Nunchuk that comes or goes and the
// sleep mode attach the sensors anew; each time the games got one to five minutes of a room tipped by the sensor's error.
struct Learnt {
  struct Entry { uint32_t player = 0, kind = 0; uint64_t when = 0; Level level; };
  std::array<Entry, 12> entries{};
  uint64_t clock = 0;
  // `kind`: which hand's Joy-Con, or another controller. Both only have to tell controllers apart.
  void Keep(uint32_t player, uint32_t kind, const Tracker& t) {
    if (!t.filter.level.Sure() || !t.filter.Proven()) return;
    Entry* at = &entries[0];
    for (Entry& e : entries) {
      if (e.when != 0 && e.player == player && e.kind == kind) { at = &e; break; }
      if (e.when < at->when) at = &e;
    }
    *at = {player, kind, ++clock, t.filter.level};
  }
  // The one last seen in this place, or, when the players menu moved it, the last one of its kind.
  void Give(uint32_t player, uint32_t kind, Tracker& t) const {
    const Entry* best = nullptr;
    for (const Entry& e : entries) {
      if (e.when == 0 || e.kind != kind) continue;
      if (e.player == player) { t.Know(e.level); return; }
      if (best == nullptr || e.when > best->when) best = &e;
    }
    if (best != nullptr) t.Know(best->level, true);
  }
};
}  // namespace fusion
