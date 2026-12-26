// The orientation code of version 1.5, kept to compare with. GPL-3.0-only.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// Where the controller points, from its gyro and gravity. Sensor frame (libnx): x right, y the tip, z out of the
// button face; lying face up it reads -1 g on z. Rates in rad/s, acceleration in g, the room's z is up.
//
// The tilt filter is the idea of VQF (D. Laidig and T. Seel, "VQF: Highly Accurate IMU Orientation Estimation with
// Bias Estimation and Magnetic Disturbance Rejection", 2022), written anew here: the acceleration is averaged in the
// room, not in the hand. There a movement's own acceleration cancels out (the hand stops again), so gravity can be
// followed slowly and a swing does not tip it over.
//
namespace fusion {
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

inline float Wrap(float a) { return std::remainder(a, 6.28318531f); }

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Norm(V3 a) { return std::sqrt(Dot(a, a)); }

struct Quat { float w = 1, x = 0, y = 0, z = 0; };
inline Quat operator*(const Quat& a, const Quat& b) {
  return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Quat Unit(Quat q) {
  const float n = 1.0f / std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
  return {q.w * n, q.x * n, q.y * n, q.z * n};
}
inline Quat Turned(V3 r) {  // rotation vector
  const float a = Norm(r), k = a > 1e-6f ? std::sin(a * 0.5f) / a : 0.5f;
  return {std::cos(a * 0.5f), r.x * k, r.y * k, r.z * k};
}
inline V3 Rotate(const Quat& q, V3 v) {
  const V3 u{q.x, q.y, q.z}, t = Cross(u, v) * 2.0f;
  return v + t * q.w + Cross(u, t);
}
inline V3 Back(const Quat& q, V3 v) { return Rotate({q.w, -q.x, -q.y, -q.z}, v); }

// The gyro's rest rate ("bias"), learnt in play. A wrong rest rate tips the integrated room over, and gravity shows
// that: over some seconds, however the hand moved meanwhile, the average upward direction must stay where it was.
// Only a turn about the vertical leaves no trace there, so a slow aim is never taken for a sensor error; the third
// axis shows whenever the hand is held another way. (The idea is VQF's; this is a small Kalman filter over the
// upward direction and the three rates.) Nothing here turns the pose: only the rate from now on changes.
// A controller that lies still, or a hand that holds still, is measured directly on top of that.
struct RestRate {
  V3 value;  // rad/s
  void Direct(V3 rate, float sigma) {
    float s[3][3], z[3] = {rate.x - value.x, rate.y - value.y, rate.z - value.z};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) s[i][j] = p[3 + i][3 + j] + (i == j ? sigma * sigma : 0.0f);
    Apply(s, z, 3);
  }
  float Doubt() const { return started ? std::sqrt(std::max({p[3][3], p[4][4], p[5][5]})) : kFirst; }
  // After each turn of the room: `rate` is the rest rate taken off in it.
  void Turn(const Quat& q, float dt, float angle) {
    const V3 c[3] = {Rotate(q, {1, 0, 0}), Rotate(q, {0, 1, 0}), Rotate(q, {0, 0, 1})};
    const V3 taken = Rotate(q, value);
    for (int i = 0; i < 3; ++i) sum[i] = sum[i] + c[i] * dt;
    sum[3] = sum[3] + taken * dt;
    moved += angle;
    since += dt;
  }
  // The averages follow with the same weights as the upward direction's, so the lag drops out.
  void Follow(float k, float k2, float weight) {
    for (int i = 0; i < 4; ++i) {
      mean1[i] = mean1[i] + (sum[i] - mean1[i]) * k;
      mean2[i] = mean2[i] + (mean1[i] - mean2[i]) * k2;
    }
    seen += weight;
  }
  void Look(V3 upward) {  // the averaged upward direction in the gyro's room
    if (since < kEvery || seen < 0.25f) return;
    const float n = Norm(upward);
    if (n < 0.5f) return;
    upward = upward * (1.0f / n);
    if (!started) {
      for (auto& row : p) for (float& v : row) v = 0;
      const float lean = kStir * moved;
      for (int i = 0; i < 3; ++i) p[i][i] = kUp * kUp + lean * lean, p[3 + i][3 + i] = kFirst * kFirst;
      stirred = moved;
      up = upward;
      started = true;
      Rebase();
      return;
    }
    const V3 off = mean2[0] * value.x + mean2[1] * value.y + mean2[2] * value.z - mean2[3];
    up = up + Cross(off, up);
    up = up * (1.0f / Norm(up));
    // How the upward direction moves with each rate.
    float j[3][3];
    for (int i = 0; i < 3; ++i) {
      const V3 v = Cross(mean2[i], up);
      j[0][i] = v.x, j[1][i] = v.y, j[2][i] = v.z;
    }
    float jb[3][3]{};
    for (int a = 0; a < 3; ++a)
      for (int b = 0; b < 3; ++b)
        for (int i = 0; i < 3; ++i) jb[a][b] += j[a][i] * p[3 + i][3 + b];
    float add[3][3]{};
    for (int a = 0; a < 3; ++a)
      for (int b = 0; b < 3; ++b)
        for (int i = 0; i < 3; ++i) add[a][b] += jb[a][i] * j[b][i] + j[a][i] * p[3 + i][b] + p[a][3 + i] * j[b][i];
    const float scale = moved * kScale;
    for (int a = 0; a < 3; ++a)
      for (int b = 0; b < 3; ++b) {
        p[a][b] += add[a][b] + (a == b ? scale * scale + 1e-8f : 0.0f);
        p[a][3 + b] += jb[a][b];
      }
    for (int a = 0; a < 3; ++a) {
      for (int b = 0; b < 3; ++b) p[3 + b][a] = p[a][3 + b];
      p[3 + a][3 + a] = std::min(p[3 + a][3 + a] + kWander * kWander * since, kFirst * kFirst);
    }
    // A swing's own acceleration stays in the average for a while, and leans it the same way every time.
    stirred = stirred * std::exp(-since / kSettle) + moved;
    const float lean = kStir * stirred;
    float s[3][3], z[3] = {upward.x - up.x, upward.y - up.y, upward.z - up.z};
    for (int a = 0; a < 3; ++a)
      for (int b = 0; b < 3; ++b) s[a][b] = p[a][b] + (a == b ? kUp * kUp + lean * lean : 0.0f);
    Apply(s, z, 0);
    up = up * (1.0f / Norm(up));
    Rebase();
  }

 private:
  static constexpr float kFirst = 0.004f;    // 0.23 deg/s. The Switch calibrates well: 0.04 at most in 11,000 lines of console logs
  static constexpr float kEvery = 1.0f;      // s
  static constexpr float kUp = 0.014f;       // the average of a moving hand's acceleration against gravity
  static constexpr float kLean = 0.0008f;    // rad/s
  static constexpr float kScale = 0.0014f;   // a gyro's scale error, by the angle turned
  static constexpr float kStir = 0.2f;       // by the angle turned lately,
  static constexpr float kSettle = 1.5f;     // s
  static constexpr float kWander = 2.6e-4f;  // rad/s in a second's square root: warming up
  V3 up, sum[4], mean1[4], mean2[4];  // the hand's three axes and the rate taken off, over time, in the gyro's room
  float p[6][6]{};
  float moved = 0, since = 0, seen = 0, stirred = 0;
  bool started = false;

  void Rebase() {
    for (int i = 0; i < 4; ++i) {
      sum[i] = sum[i] - mean2[i];
      mean1[i] = mean1[i] - mean2[i];
      mean2[i] = {};
    }
    moved = since = seen = 0;
  }
  // One measurement of the direction (at 0) or of the rates (at 3), with s its covariance.
  void Apply(float (&s)[3][3], const float (&z)[3], int at) {
    if (at == 3 && !started) {
      for (int i = 0; i < 3; ++i) s[i][i] += kFirst * kFirst;  // nothing known yet
      if (p[3][3] == 0.0f) for (int i = 0; i < 3; ++i) p[3 + i][3 + i] = kFirst * kFirst;
      else for (int i = 0; i < 3; ++i) s[i][i] -= kFirst * kFirst;
    }
    float inv[3][3];
    const auto invert = [&] {
      const float a = s[1][1] * s[2][2] - s[1][2] * s[2][1], b = s[1][2] * s[2][0] - s[1][0] * s[2][2], c = s[1][0] * s[2][1] - s[1][1] * s[2][0];
      const float d = 1.0f / (s[0][0] * a + s[0][1] * b + s[0][2] * c);
      inv[0][0] = a * d, inv[1][0] = b * d, inv[2][0] = c * d;
      inv[0][1] = (s[0][2] * s[2][1] - s[0][1] * s[2][2]) * d, inv[1][1] = (s[0][0] * s[2][2] - s[0][2] * s[2][0]) * d, inv[2][1] = (s[0][1] * s[2][0] - s[0][0] * s[2][1]) * d;
      inv[0][2] = (s[0][1] * s[1][2] - s[0][2] * s[1][1]) * d, inv[1][2] = (s[0][2] * s[1][0] - s[0][0] * s[1][2]) * d, inv[2][2] = (s[0][0] * s[1][1] - s[0][1] * s[1][0]) * d;
    };
    invert();
    float far = 0;
    for (int a = 0; a < 3; ++a)
      for (int b = 0; b < 3; ++b) far += z[a] * inv[a][b] * z[b];
    if (at == 0 && far > 6.0f) {  // an unusual moment counts for less
      for (int i = 0; i < 3; ++i) s[i][i] *= far / 6.0f, s[i][(i + 1) % 3] *= far / 6.0f, s[i][(i + 2) % 3] *= far / 6.0f;
      invert();
    }
    float k[6][3]{};
    for (int a = 0; a < 6; ++a)
      for (int b = 0; b < 3; ++b)
        for (int i = 0; i < 3; ++i) k[a][b] += p[a][at + i] * inv[i][b];
    if (at == 0)  // swings leave a small lean in the average that no amount of looking removes
      for (int a = 3; a < 6; ++a) {
        const float open = std::max(1.0f - kLean * kLean / p[a][a], 0.0f);
        for (float& v : k[a]) v *= open;
      }
    float step[6]{};
    for (int a = 0; a < 6; ++a)
      for (int b = 0; b < 3; ++b) step[a] += k[a][b] * z[b];
    up = up + V3{step[0], step[1], step[2]};
    const auto keep = [](float v) { return std::clamp(v, -0.09f, 0.09f); };  // 5 deg/s
    value = {keep(value.x + step[3]), keep(value.y + step[4]), keep(value.z + step[5])};
    // The form that stays right for any gain.
    float next[6][6], ks[6][3]{};
    for (int a = 0; a < 6; ++a)
      for (int b = 0; b < 3; ++b)
        for (int i = 0; i < 3; ++i) ks[a][b] += k[a][i] * s[i][b];
    for (int a = 0; a < 6; ++a)
      for (int b = 0; b < 6; ++b) {
        next[a][b] = p[a][b];
        for (int i = 0; i < 3; ++i) next[a][b] += ks[a][i] * k[b][i] - k[a][i] * p[at + i][b] - p[a][at + i] * k[b][i];
      }
    for (int a = 0; a < 6; ++a)
      for (int b = 0; b < 6; ++b) p[a][b] = a == b ? std::max(next[a][a], 1e-10f) : 0.5f * (next[a][b] + next[b][a]);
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
  V3 slow, sum, sumSlow, early, firstAcc, lastAcc;
  float seconds = 0, weight = 0, split = 0, square = 0;
  float period = kFirst;  // of this quiet moment: longer and longer until the hand moves
  void Update(V3 r, V3 acc, float dt, RestRate& rate) {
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
        rate.Direct(mean, 0.0003f);
        still = agreed = 0;
        seconds = 0;
        return;
      }
    }
    const float g = Norm(acc);
    slow = slow + (r - slow) * std::min(dt * kSlow, 1.0f);
    if (dt > 0.02f || Norm(r - rate.value) > 0.30f || Norm(slow - rate.value) > kMoving || std::fabs(g - 1.0f) > 0.25f || (seconds > 0.2f && Norm(lastAcc - firstAcc) > kSpan)) {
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
    const float known = rate.Doubt(), off = Norm(measured - rate.value);
    const float uneven = Norm(a - b);
    const bool steady = uneven < kEven && Norm(measured) < 0.025f;
    const V3 middle = sumSlow * (1.0f / weight);
    const float sway = std::sqrt(std::max(square / weight - Dot(middle, middle), 0.0f));
    const float part = kFirst / period;  // a sway cancels out over several of its cycles
    doubt = std::max({doubt, kBrief * part * part, kSway * sway * part * part, kHalves * uneven});
    // Nobody turns at one and the same slow rate for long, in this pose and the next: that is the sensor's own error.
    if (steady) {
      const bool same = Norm(measured - alike) < std::max(kAlike, doubt);
      agreed = same ? agreed + period : period;
      alike = same ? alike + (measured - alike) * (period / std::min(agreed, 30.0f)) : measured;
    }
    if (agreed < kPatience) {
      doubt = std::max(doubt, kAim * Norm(measured));
      if (off > 2.0f * std::sqrt(known * known + doubt * doubt)) doubt = std::max(doubt, 2.0f * off);
    }
    if (steady) rate.Direct(measured, doubt);
    // An uneven moment is looked at for longer, not simply again: short ones would only ever catch a sway at its crest.
    period = std::min(period * 2.0f, kLongest);
  }
};

struct Tracker {
  Quat turn, level;
  V3 slow1, slow2;
  V3 bias, rate, last;
  Rest rest;
  RestRate restRate;
  float seconds = 0, trusted = 0, calm = 0;
  void Update(V3 raw, V3 acc, float dt) {
    rest.Update(raw, acc, dt, restRate);
    bias = restRate.value;
    last = rate;
    rate = raw - bias;
    // Turned about an axis that itself turned: the cross term keeps a fast, curved swing exact.
    turn = Unit(turn * Turned((rate + (seconds > 0 ? last : rate)) * (0.5f * dt) + Cross(seconds > 0 ? last : rate, rate) * (dt * dt / 12.0f)));
    restRate.Turn(turn, dt, Norm(rate) * dt);
    const V3 up = Rotate(turn, acc * -1.0f);
    seconds += dt;
    // A fast swing pulls 15 g at the hand and the sensor ends at 8: what is left over does not cancel out, nor do
    // a swing's two ends alone. Such moments count little or not at all; the gyro carries the tilt over them.
    const float fast = std::clamp((5.0f - Norm(rate)) / 3.5f, 0.0f, 1.0f), hard = std::clamp((0.6f - std::fabs(Norm(acc) - 1.0f)) / 0.4f, 0.0f, 1.0f);
    calm = fast * hard < 0.9f ? 0.0f : calm + dt;
    // The first push of a swing is sideways and hardly changes the length: it shows against the average.
    const float push = calm > 1.5f || seconds < kFollow ? 1.0f : std::clamp((0.3f - Norm(up - slow2)) * 5.0f, 0.05f, 1.0f);
    const float trust = fast * hard * push * std::clamp(calm * 5.0f, seconds < kFollow ? 1.0f : 0.05f, 1.0f);
    trusted += dt * trust;
    if (trust <= 0) return;
    if (trusted <= dt * trust) slow1 = slow2 = up;
    const float k = std::min(dt / std::clamp(trusted, dt, kFollow), 1.0f) * trust;  // a plain mean at first
    slow1 = slow1 + (up - slow1) * k;
    const float k2 = trusted < kFollow ? 1.0f : k;
    slow2 = slow2 + (slow1 - slow2) * k2;
    restRate.Follow(k, k2, dt * trust);
    if (trusted >= kFollow) restRate.Look(slow2);
    const V3 seen = Rotate(level, slow2);
    const float n = Norm(seen);
    if (n < 0.2f) return;  // falling
    // The shortest turn that puts it upright: no heading in it.
    const V3 axis = Cross(seen * (1.0f / n), V3{0, 0, 1});
    const float sine = std::min(Norm(axis), 1.0f), angle = std::atan2(sine, seen.z / n);
    if (sine < 1e-7f) {
      // Exactly face down at attachment also needs a valid tilt.
      if (seen.z < 0) level = Unit(Quat{0, 0, 1, 0} * level);
      return;
    }
    level = Unit(Turned(axis * (angle / sine)) * level);
  }
  Quat Attitude() const { return level * turn; }
  V3 Up() const { return Back(Attitude(), {0, 0, 1}); }

  static constexpr float kFollow = 1.0f;  // s
};

// The pointer: the direction of the controller against the direction it had when it was centred, as with a real
// remote. Up and down come from gravity and cannot drift. Lowering the arm and lifting it again brings the pointer
// back; until 1.3 it crept to the edge meanwhile and took the centre along.
struct Pointer {
  V3 axis{0, 1, 0};  // level when centred: the tip of a remote, the back of a console held upright
  float heading = 0, pitch = 0;
  float calm = 0, onScreen = 0;
  bool placed = false, chosen = false;  // centred at all; by the player, or proved by use
  float x = 0, y = 0;                   // the screen's edges are 1
  float aheadX = 0, aheadY = 0;         // the same, a moment ahead: what the game is shown

  static void Look(const Quat& q, V3 axis, float& heading, float& pitch) {
    const V3 d = Rotate(q, axis);
    heading = std::atan2(-d.x, d.y);  // left positive
    pitch = std::asin(std::clamp(d.z, -1.0f, 1.0f));
  }
  void Centre(const Quat& q, bool byPlayer, bool anyGrip) {
    const V3 up = Back(q, {0, 0, 1});
    float grip = std::atan2(-up.y, std::fabs(up.z));  // turned by this about x, the tip would be level
    if (!byPlayer && !anyGrip) grip = std::clamp(grip, -0.35f, 0.35f);  // it may be lying anywhere yet
    axis = {0, std::cos(grip), up.z < 0 ? -std::sin(grip) : std::sin(grip)};
    // Straight ahead of the tip but level, also with the wrist rolled; upright there is no such direction.
    const V3 tip = Rotate(q, {0, 1, 0});
    const float flat = std::sqrt(tip.x * tip.x + tip.y * tip.y);
    if (byPlayer && flat > 0.5f) axis = Back(q, {tip.x / flat, tip.y / flat, 0});
    Look(q, axis, heading, pitch);
    if (!byPlayer && !anyGrip) pitch = 0;
    placed = true;
    chosen = byPlayer;
    calm = onScreen = 0;
  }
  // `ahead`: the turn until the picture is seen. yawSpan, pitchSpan: radians from the centre to an edge.
  void Update(const Tracker& t, float dt, float yawSpan, float pitchSpan, float ahead) {
    const Quat q = t.Attitude();
    float h = 0, p = 0;
    Look(q, axis, h, p);
    x = -Wrap(h - heading) / yawSpan;
    y = -(p - pitch) / pitchSpan;
    // Just connected, the controller may have been pointing anywhere: until the pointer has been in use, the edge
    // comes to a calm hand beside the screen. From then on the centre is the player's, and nothing drags it.
    if (!chosen) {
      calm = Norm(t.rest.slow - t.bias) < 0.06f ? calm + dt : 0.0f;
      if (std::fabs(x) < 1 && std::fabs(y) < 1 && (onScreen += dt) > 3.0f) chosen = true;
      if (calm > 0.3f && std::fabs(p) < 0.8f) {
        const float k = std::min(dt * 1.5f, 1.0f);
        const float dx = (x - std::clamp(x, -1.05f, 1.05f)) * k, dy = (y - std::clamp(y, -1.05f, 1.05f)) * k;
        heading = Wrap(heading - dx * yawSpan);
        pitch -= dy * pitchSpan;
        x -= dx;
        y -= dy;
      }
    }
    // Only the ray that is shown is led. Braking may shorten the lead but never turns a stopping pointer back.
    if (ahead > 0 && dt <= 0.02f) {
      const float speed2 = Dot(t.rate, t.rate);
      const float braking = Dot(t.last - t.rate, t.rate);
      float lead = ahead;
      if (braking > 0) {
        const float stop = speed2 * dt / braking;
        lead = std::min(lead, stop);
        if (stop > 0) lead *= 1.0f - 0.5f * lead / stop;
      }
      // Limit the extrapolation on flicks. The physical sample is not led.
      if (speed2 * lead * lead > 0.01f) lead = 0.1f / std::sqrt(speed2);
      Look(q * Turned(t.rate * lead), axis, h, p);
    }
    aheadX = std::clamp(-Wrap(h - heading) / yawSpan, -5.0f, 5.0f);
    aheadY = std::clamp(-(p - pitch) / pitchSpan, -5.0f, 5.0f);
  }
};
}  // namespace fusion

namespace input {
// The reports of the pair's other Joy-Con, in order. The two send at the same rate but not at the same moment: a frame
// finds three of one and four of the other. Matched by age, as before, one was lost here and one doubled there, and
// a jab is not twenty samples long. Now each is used once and in order; what came early waits, which settles at the
// few milliseconds the two radios are really apart.
template <typename T, size_t N>
struct Partner {
  std::array<T, N> ring{};
  uint64_t put = 0, got = 0, dropped = 0;
  void Add(const T& v) {
    ring[put++ % N] = v;
    if (put - got > N) ++got, ++dropped;
  }
  size_t Waiting() const { return static_cast<size_t>(put - got); }
  // The next one, or false: then the last one still holds.
  bool Next(T& v) {
    if (put == got) return false;
    v = ring[got++ % N];
    return true;
  }
  // After a frame's samples: how late may this hand be? Two packets at most, after a radio gap too, and what waited
  // all through some seconds is not needed to bridge anything.
  void Settle(float dt) {
    while (Waiting() > 6) ++got, ++dropped;
    least = std::min(least, Waiting());
    if ((window += dt) < 4.0f) return;
    got += least;
    dropped += least;
    window = 0;
    least = Waiting();
  }
  size_t least = 0;
  float window = 0;
};
}  // namespace input

namespace heading {
// Scripted PC input also fills the legacy sensor-bar fields. They have
// no authority over the physical pose on either platform.
struct Rules {
  bool recentre = false, revise = false, pointing = false, settle = false, busy = false;
  float reviseWeight = 0, pointerHeading = 0;
};

inline float Wrap(float a) { return std::remainder(a, 6.28318531f); }
inline float Tip(const float* d) { return std::atan2(d[6], d[8]); }
inline float TipLevel(const float* d) { return std::sqrt(d[6] * d[6] + d[8] * d[8]); }
// Heading of the whole remote, for when the tip points up or down.
inline bool Whole(const float* d, float& out) {
  const float sn = d[6] - d[2], cs = d[0] + d[8];
  if (sn * sn + cs * cs < 0.1f) return false;
  out = std::atan2(sn, cs);
  return true;
}
inline void Turn(float* d, float by) {
  const float co = std::cos(by), si = std::sin(by);
  for (int i = 0; i < 9; i += 3) {
    const float x = d[i], z = d[i + 2];
    d[i] = co * x + si * z;
    d[i + 2] = co * z - si * x;
  }
}

inline float Correction(const float* d, float, float, const Rules& r) {
  if (!r.recentre) return 0;
  float whole = 0;
  return TipLevel(d) > 0.5f ? -Tip(d) : Whole(d, whole) ? -whole : 0.0f;
}

// Convert the native six-axis attitude into the three columns KPAD
// expects. In both frames the change of basis is (x,y,z) -> (-x,z,y).
// The solver's rates in turns/s have this same ordering. Never derive
// the orientation from cursor position, screen limits or pointer speed.
inline std::array<float, 9> Axes(fusion::Quat q) {
  const fusion::V3 x = fusion::Rotate(q, {-1, 0, 0});
  const fusion::V3 y = fusion::Rotate(q, {0, 0, 1});
  const fusion::V3 z = fusion::Rotate(q, {0, 1, 0});
  return {-x.x, x.z, x.y, -y.x, y.z, y.y, -z.x, z.z, z.y};
}

struct Pose {
  std::array<float, 9> previous{};
  float offset = 0;
  bool active = false;

  // The game can reset its direction between samples. Match its yaw
  // change across all three axes, even with the paddle upright. Pitch
  // and roll always come from the physical tracker. A reset means that the
  // tip is at the TV. With the hand far away from where the player centred
  // the pointer (`tv`) that cannot be so, and the sensor bar would have put
  // it right on the Wii: then the player's centre counts.
  void ObserveReset(const std::array<float, 9>& current, const float* tv) {
    if (!active || current == previous) return;
    float sn = 0, cs = 0;
    for (int i = 0; i < 9; i += 3) {
      sn += current[i] * previous[i + 2] - current[i + 2] * previous[i];
      cs += current[i] * previous[i] + current[i + 2] * previous[i + 2];
    }
    if (sn * sn + cs * cs > 0.01f) offset = Wrap(offset + std::atan2(sn, cs));
    if (tv != nullptr && std::fabs(Wrap(offset + *tv)) > 0.8f) offset = Wrap(-*tv);
  }
  // `recentre`: the player says that the tip is at the TV now. `begin`: the sport has just switched the sensor on, with
  // the hand anywhere; then the TV is where the player's pointer has its centre (`tv`, a fixed heading in the same
  // room), if there is one.
  const std::array<float, 9>& Update(fusion::Quat q, bool recentre, bool begin, const float* tv) {
    previous = Axes(q);
    if (begin && !recentre && tv != nullptr) {
      offset = Wrap(-*tv);
    } else if (recentre || begin) {
      Rules r;
      r.recentre = true;
      offset = Correction(previous.data(), 0, 0, r);
    }
    Turn(previous.data(), offset);
    active = true;
    return previous;
  }
};
}  // namespace heading

