// WuhuMotion NX: a real sensor bar, seen by the right Joy-Con's infrared camera.
// Copyright (C) 2026 WuhuMotion NX contributors. GPL-3.0-only.
//
// The camera looks out of the bottom edge of the right Joy-Con, so that edge has to face the TV. In the hand's frame
// used here (after CameraGrip) the camera looks along +y, x is right and z is out of the button face.
//
// The bar never steers the pointer. The gyro does, at full speed; the bar says where the TV really is, and that slowly
// moves the pointer's centre. So nothing jumps when the bar comes into view, and nothing is lost when it leaves.
#pragma once
#include "motion_pointing.h"

namespace bar {
enum class Place : int { Off = 0, AboveTv = 1, BelowTv = 2 };

struct Dot { float u = 0, v = 0, light = 0; int pixels = 0; };  // picture coordinates, light 0-255

// The Joy-Con turned round, buttons still up: half a turn about z.
inline fusion::V3 CameraGrip(fusion::V3 v) { return {-v.x, -v.y, v.z}; }

// Pixels to directions: ray = (a u' + b v', 1, c u' + d v'), u' and v' from the picture's middle. How the picture lies
// in the housing and how wide it sees is not documented. A dot that stands still in the room moves in the picture just
// as the gyro says the hand turned: that gives all four numbers, mirrored or turned as they may be.
struct Camera {
  static constexpr float kWidth = 320, kHeight = 240;
  float a = 0.0033f, b = 0, c = 0, d = -0.0033f;  // a first guess: about 55 degrees across. Learn() replaces it.
  bool learnt = false;
  fusion::V3 Ray(float u, float v) const {
    u -= kWidth / 2, v -= kHeight / 2;
    return {a * u + b * v, 1, c * u + d * v};
  }
  // Sums of a least squares fit of the picture's movement to the hand's, which is the cleaner of the two.
  float xx = 0, xz = 0, zz = 0, xu = 0, xv = 0, zu = 0, zv = 0, uu = 0;
  int count = 0, stage = 0;
  // `du, dv`: how a dot moved in the picture; `x, z`: how a still ray moved in the hand meanwhile, by the gyro.
  void Learn(float du, float dv, float x, float z) {
    xx += x * x, xz += x * z, zz += z * z;
    xu += x * du, xv += x * dv, zu += z * du, zv += z * dv;
    uu += du * du + dv * dv;
    ++count;
  }
  // True when it has a new answer: a first one after a few movements, a better one after many.
  bool Settle() {
    const float need = stage == 0 ? 0.012f : 0.15f, det = xx * zz - xz * xz;
    if (stage > 1 || count < 40 || std::min(xx, zz) < need || det < 0.1f * xx * zz) return false;
    const float ux = (xu * zz - zu * xz) / det, uz = (zu * xx - xu * xz) / det;
    const float vx = (xv * zz - zv * xz) / det, vz = (zv * xx - xv * xz) / det;
    const float left = uu - (ux * xu + uz * zu + vx * xv + vz * zv), size = ux * vz - uz * vx, focal = std::sqrt(std::fabs(size));
    // A pinhole's picture is turned or mirrored, not sheared: both directions must be equally long.
    const float even = std::hypot(ux, vx) / std::max(std::hypot(uz, vz), 1.0f);
    const bool good = left < 0.15f * uu && focal > 80 && focal < 1000 && even > 0.75f && even < 1.33f;
    if (good) a = vz / size, b = -uz / size, c = -vx / size, d = ux / size, learnt = true, ++stage;
    if (!good || stage > 1) xx = xz = zz = xu = xv = zu = zv = uu = 0, count = 0;
    return good;
  }
};

// The attitudes of the last quarter second: a picture is older than the gyro's newest sample.
struct History {
  std::array<fusion::Quat, 64> q{};
  std::array<double, 64> t{};
  uint32_t n = 0;
  void Add(double time, const fusion::Quat& v) { q[n % 64] = v, t[n % 64] = time, ++n; }
  bool At(double time, fusion::Quat& out) const {
    if (n == 0) return false;
    const uint32_t have = std::min(n, 64u);
    for (uint32_t i = 0; i < have; ++i) {
      const uint32_t k = (n - 1 - i) % 64;
      if (t[k] <= time) {
        out = q[k];
        if (i > 0) {  // between this one and the next
          const uint32_t m = (n - i) % 64;
          const float part = t[m] > t[k] ? static_cast<float>((time - t[k]) / (t[m] - t[k])) : 0.0f;
          const fusion::Quat& e = q[m];
          const float s = out.w * e.w + out.x * e.x + out.y * e.y + out.z * e.z < 0 ? -1.0f : 1.0f;
          out = fusion::Unit({out.w + (s * e.w - out.w) * part, out.x + (s * e.x - out.x) * part,
                              out.y + (s * e.y - out.y) * part, out.z + (s * e.z - out.z) * part});
        }
        return true;
      }
    }
    return false;
  }
};

struct Tracker {
  Camera camera;
  History history;
  bool seen = false;           // now, or within the last kHold seconds
  float heading = 0, height = 0, apart = 0;  // of the bar's middle, in the gyro's room; rad
  float sideways = 0, below = 1.6f;          // the screen's middle: beside the bar, and under it in units of `apart`
  uint32_t pictures = 0, found = 0;

  static constexpr float kHold = 0.4f;                      // s
  static constexpr float kNear = 0.030f, kWide = 0.55f;     // the two lights apart: 0.2 m seen from about 6 to 0.4 m
  static constexpr float kLevel = 0.21f;                    // a bar lies level to 12 degrees
  static constexpr float kFar = 0.10f;                      // from one picture to the next, in the room

  void SetPlace(Place p) { place = p; below = p == Place::AboveTv ? 1.6f : -1.6f; sideways = 0; }
  Place Where() const { return place; }

  // One picture, taken at `time` (s, the clock of History).
  void Look(const Dot* dots, int count, double time) {
    ++pictures;
    fusion::Quat q;
    if (place == Place::Off || !history.At(time, q)) return;
    count = std::min(count, 16);
    LearnFrom(dots, count, q, time);
    float h[16], e[16];
    for (int i = 0; i < count; ++i) {
      fusion::V3 r = fusion::Rotate(q, camera.Ray(dots[i].u, dots[i].v));
      r = r * (1.0f / fusion::Norm(r));
      h[i] = std::atan2(-r.x, r.y);
      e[i] = std::asin(std::clamp(r.z, -1.0f, 1.0f));
    }
    const bool locked = seen && time - lastSeen < kHold;
    float best = 1e9f, bh = 0, be = 0, ba = 0;
    for (int i = 0; i < count; ++i)
      for (int j = i + 1; j < count; ++j) {
        const float dh = fusion::Wrap(h[i] - h[j]), de = e[i] - e[j], far = std::sqrt(dh * dh + de * de);
        if (far < kNear || far > kWide || std::fabs(de) > kLevel * far) continue;
        const float mh = fusion::Wrap(h[j] + dh * 0.5f), me = (e[i] + e[j]) * 0.5f;
        const float light = std::fabs(dots[i].light - dots[j].light) / std::max(dots[i].light + dots[j].light, 1.0f);
        float score = std::fabs(de) / far * 2 + light;
        if (locked) {
          const float move = std::hypot(fusion::Wrap(mh - heading), me - height), grow = std::fabs(far - apart) / apart;
          if (move > kFar || grow > 0.35f) continue;
          score += move * 10 + grow * 2;
        }
        if (score < best) best = score, bh = mh, be = me, ba = far;
      }
    if (best > 1e8f && locked) {  // one light left in view: the other one is where it was
      float nearest = 0.03f;
      for (int i = 0; i < count; ++i)
        for (int side = -1; side <= 1; side += 2) {
          const float mh = fusion::Wrap(h[i] - side * apart * 0.5f), move = std::hypot(fusion::Wrap(mh - heading), e[i] - height);
          if (move < nearest) nearest = move, best = 0, bh = mh, be = e[i], ba = apart;
        }
    }
    if (best > 1e8f) {
      if (!locked) seen = false, sure = 0;
      return;
    }
    ++found;
    const float k = locked ? 0.35f : 1.0f;
    heading = fusion::Wrap(heading + fusion::Wrap(bh - heading) * k);
    height += (be - height) * k;
    apart += (ba - apart) * k;
    // Two reflections can pass for a bar in one picture; they do not stand still in the room for a third of a second.
    sure = locked ? sure + static_cast<float>(time - lastSeen) : 0.0f;
    seen = true;
    lastSeen = time;
  }
  bool Trusted(double now) const { return seen && sure > 0.3f && now - lastSeen < kHold && place != Place::Off; }

  // The player points at the middle of the screen and says so: where the bar is from there.
  bool Calibrate(const pointing::Pointer& p, double now) {
    if (!Trusted(now)) return false;
    sideways = fusion::Wrap(p.heading - heading);
    below = std::clamp((height - p.pitch) / apart, -4.0f, 4.0f);
    return true;
  }
  // Moves the pointer's centre towards where the bar says it is. Returns how far the heading was moved.
  float Guide(pointing::Pointer& p, float dt, double now) const {
    if (!Trusted(now) || !p.placed) return 0;
    const float k = 1.0f - std::exp(-dt / 0.5f);
    const float by = fusion::Wrap(heading + sideways - p.heading) * k;
    p.SetHeading(p.heading + by);
    p.pitch += (height - below * apart - p.pitch) * k;
    p.chosen = true;
    return by;
  }

 private:
  Place place = Place::Off;
  double lastSeen = -1;
  float sure = 0;
  Dot was[16];
  int wasCount = 0;
  fusion::Quat wasQ;
  double wasTime = -1;
  // From every light that stands still in the room, the bar's or a lamp's.
  void LearnFrom(const Dot* dots, int count, const fusion::Quat& q, double time) {
    if (camera.stage > 1 || (wasTime >= 0 && time - wasTime < 0.055)) return;
    if (wasTime >= 0 && time - wasTime < 0.15) {
      // Where the middle ray of the earlier picture is in the hand now.
      const fusion::V3 r = fusion::Back(q, fusion::Rotate(wasQ, {0, 1, 0}));
      for (int k = 0; k < wasCount && r.y > 0.9f; ++k) {
        float least = 1e9f, next = 1e9f;
        int at = -1;
        for (int i = 0; i < count; ++i) {
          const float far = std::hypot(dots[i].u - was[k].u, dots[i].v - was[k].v);
          if (far < least) next = least, least = far, at = i;
          else if (far < next) next = far;
        }
        if (at >= 0 && least < 25 && next > least * 1.8f + 4) camera.Learn(dots[at].u - was[k].u, dots[at].v - was[k].v, r.x / r.y, r.z / r.y);
      }
    }
    for (int i = 0; i < count; ++i) was[i] = dots[i];
    wasCount = count;
    wasQ = q;
    wasTime = time;
    if (camera.Settle()) seen = false, sure = 0;
  }
};
}  // namespace bar
