// MotionIsland NX: when a sample was taken, and where the controller points on the screen.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
#pragma once
#include "motion_fusion.h"

namespace pointing {
// Samples come over the radio three at a time, every 15 ms; a frame lasts 16.7. The newest sample a frame finds is
// therefore between 0 and 15 ms old, another age every frame, and a steady movement looks uneven. The controller's own
// sample count gives an even clock; the least delay ever seen between it and the console's clock ties the two together.
struct SampleAge {
  double device = 0;  // s, the time covered by all samples so far
  double least = 0;   // s, console clock minus device clock, at the quickest arrival
  bool started = false;
  void Take(float dt) { device += dt; }
  // After a batch was taken in at `now` (s).
  void Arrived(double now) {
    const double off = now - device;
    if (!started || off < least || off > least + 0.25) least = off, started = true;  // the last: a gap or a new controller
    else least += std::min(off - least, 2e-6);  // the clocks run apart by some parts in a hundred thousand
  }
  float Age(double now) const { return started ? static_cast<float>(std::clamp(now - device - least, 0.0, 0.030)) : 0.0f; }
};

// How fast the hand means to turn. The speed is averaged over a tremble, because a tremble goes nowhere; a sudden start
// sticks out of the player's usual tremble and does not wait for the average.
struct Intent {
  fusion::V3 mid{}, meant{};  // rad/s, the rate averaged once and twice
  float tremble = 0.02f;      // rad/s, how strong it usually is
  static constexpr float kMean = 5.0f;    // Hz, of the average
  static constexpr float kStill = 0.6f;   // Hz, for a hand at rest
  static constexpr float kOpen = 140.0f;  // Hz for every rad/s
  static constexpr float kKnee = 0.08f;   // rad/s: below it a hand that is held still only sways
  static constexpr float kOut = 3.5f;     // times the usual tremble
  static float Share(float hz, float dt) { return 1.0f - std::exp(-6.2831853f * hz * dt); }
  // How much of the way to go with this sample. There is no dead zone: what is shown always arrives, and in a slow, steady
  // aim it is never more than about 0.16 degrees behind, at any speed.
  static float Follow(float flow, float dt) { return Share(kStill + kOpen * flow * flow / (flow + kKnee), dt); }
  float Flow(fusion::V3 rate, float dt) {
    const float k = Share(kMean, dt);
    mid = mid + (rate - mid) * k;
    meant = meant + (mid - meant) * k;
    const float slow = fusion::Norm(meant);
    if (slow < 0.12f) tremble += (std::min(fusion::Norm(rate - meant), 0.25f) - tremble) * std::min(dt * 2.0f, 1.0f);
    return std::max(slow, fusion::Norm(rate) - kOut * tremble);
  }
};

// The pointer: a hand that stands gives a pointer that stands, and one that moves is followed at once.
struct Steady : Intent {
  float x = 0, y = 0;
  bool on = false;
  void Update(float toX, float toY, float flow, float dt) {
    const float k = on ? Follow(flow, dt) : 1.0f;
    x += (toX - x) * k;
    y += (toY - y) * k;
    on = true;
  }
};

// The same for what the hand holds in the game: a sword, a paddle, a club. It has nothing to do with the pointer, and only
// the direction that is shown goes through it. The rate and the acceleration, by which a game judges a swing, do not.
struct Hold : Intent {
  static constexpr float kFar = 0.026f;  // rad, 1.5 degrees: never further from the hand than this
  fusion::Quat q;
  bool on = false;
  const fusion::Quat& Update(const fusion::Tracker& t, float ahead, float dt) {
    const float flow = Flow(t.rate, dt);
    // The age of a report is another one every frame. Bringing a tremble forward by it would make the tremble larger.
    const fusion::Quat to = t.Ahead(ahead * std::min(flow * 10.0f, 1.0f), dt, 0.5f);
    if (!on || dt > 0.02f) {
      on = true;
      return q = to;
    }
    fusion::Quat way = fusion::Conj(q) * to;
    if (way.w < 0) way = {-way.w, -way.x, -way.y, -way.z};
    const fusion::V3 half{way.x, way.y, way.z};
    const float n = fusion::Norm(half), far = 2.0f * std::atan2(n, way.w);
    if (far < 1e-6f) return q;
    const float left = std::min(far * (1.0f - Follow(flow, dt)), kFar);  // what stays behind
    return q = fusion::Unit(to * fusion::Turned(half * (-left / n)));
  }
};

// The player presses "this is forward". In a player's 315 presses the hand was often still on its way: in 40 within 0.2 s of a
// swing, 8 of them in the middle of one, and forward was then anywhere, until the next press. So it counts when the hand has
// arrived: at once if it is calm, else within a quarter of a second, and never during a swing.
struct Press {
  bool wanted = false;
  float waited = 0;
  void Ask() { wanted = true, waited = 0; }
  bool Due(fusion::V3 rate, float dt) {
    if (!wanted) return false;
    waited += dt;
    const float speed = fusion::Norm(rate);
    if (speed > 5.2f ? waited < 1.5f : speed > 0.8f && waited < 0.25f) return false;
    wanted = false;
    return true;
  }
};

// The pointer is a ray from the hand through the screen's plane. `home` turns the room so that the TV is straight
// ahead; it is a turn about the vertical only, so up and down always come from gravity and cannot drift. Nothing here
// ever flows back into the attitude.
struct Pointer {
  fusion::V3 axis{0, 1, 0};  // in the hand, level when centred: the tip of a remote, the back of a console held upright
  fusion::Quat home;
  float heading = 0;         // of `home`, left positive
  float pitch = 0;           // rad, height of the screen's centre as seen from the hand
  float calm = 0, onScreen = 0;
  bool placed = false, chosen = false;  // centred at all; by the player, or proved by use
  float x = 0, y = 0;                   // where it points now; the screen's edges are 1
  float aheadX = 0, aheadY = 0;         // the same when the picture is seen, steadied: what the game is given
  Steady steady;

  void SetHeading(float h) {
    heading = fusion::Wrap(h);
    home = fusion::Turned({0, 0, -heading});
  }
  static void Angles(const fusion::Quat& q, fusion::V3 axis, float& h, float& p) {
    const fusion::V3 d = fusion::Rotate(q, axis);
    h = std::atan2(-d.x, d.y);
    p = std::asin(std::clamp(d.z, -1.0f, 1.0f));
  }
  void Centre(const fusion::Quat& q, bool byPlayer, bool anyGrip) {
    const fusion::V3 up = fusion::Back(q, {0, 0, 1});
    float grip = std::atan2(-up.y, std::fabs(up.z));  // turned by this about x, the tip would be level
    if (!byPlayer && !anyGrip) grip = std::clamp(grip, -0.35f, 0.35f);  // it may be lying anywhere yet
    axis = {0, std::cos(grip), up.z < 0 ? -std::sin(grip) : std::sin(grip)};
    // Straight ahead of the tip but level, also with the wrist rolled; upright there is no such direction.
    const fusion::V3 tip = fusion::Rotate(q, {0, 1, 0});
    const float flat = std::sqrt(tip.x * tip.x + tip.y * tip.y);
    if (byPlayer && flat > 0.5f) axis = fusion::Back(q, {tip.x / flat, tip.y / flat, 0});
    float h = 0;
    Angles(q, axis, h, pitch);
    SetHeading(h);
    if (!byPlayer && !anyGrip) pitch = 0;
    placed = true;
    chosen = byPlayer;
    calm = onScreen = 0;
    steady.on = false;
  }
  // The ray through the plane of the screen, in units of its half width and half height.
  void Project(const fusion::Quat& q, float yawSpan, float pitchSpan, float& outX, float& outY) const {
    const fusion::V3 d = fusion::Rotate(fusion::Turned({-pitch, 0, 0}) * home * q, axis);
    // Beside or behind the player there is no such point; from 80 degrees on it stays far off the screen on that side.
    const float ahead = std::max(d.y, 0.17f);
    outX = std::clamp(d.x / ahead / std::tan(yawSpan), -5.0f, 5.0f);
    outY = std::clamp(-d.z / ahead / std::tan(pitchSpan), -5.0f, 5.0f);
  }
  // `ahead`: seconds from the last sample until the picture is seen. The spans: radians from the centre to an edge.
  template <typename Tracker>  // fusion's or engine's
  void Update(const Tracker& t, float dt, float yawSpan, float pitchSpan, float ahead) {
    const fusion::Quat q = t.Attitude();
    // Just connected, the controller may have been pointing anywhere: until the pointer has been in use, the edge comes
    // to a calm hand beside the screen. From then on the centre is the player's, and nothing drags it.
    if (!chosen) {
      float h = 0, p = 0;
      Angles(q, axis, h, p);
      const float offH = fusion::Wrap(h - heading), offP = p - pitch;
      calm = fusion::Norm(t.rest.slow - t.bias) < 0.06f ? calm + dt : 0.0f;
      if (std::fabs(offH) < yawSpan && std::fabs(offP) < pitchSpan && (onScreen += dt) > 3.0f) chosen = true;
      if (calm > 0.3f && std::fabs(p) < 0.8f) {
        const float k = std::min(dt * 1.5f, 1.0f), most = 1.05f;
        SetHeading(heading + (offH - std::clamp(offH, -most * yawSpan, most * yawSpan)) * k);
        pitch += (offP - std::clamp(offP, -most * pitchSpan, most * pitchSpan)) * k;
      }
    }
    Project(q, yawSpan, pitchSpan, x, y);
    // A turn about the ray itself does not move the pointer.
    const float flow = steady.Flow(t.rate - axis * fusion::Dot(t.rate, axis), dt);
    // Brought forward to the moment it is seen, but not a tremble: that would only grow.
    float toX = x, toY = y;
    Project(t.Ahead(ahead * std::min(flow * 10.0f, 1.0f), dt, 0.1f), yawSpan, pitchSpan, toX, toY);
    steady.Update(toX, toY, flow, dt);
    aheadX = steady.x;
    aheadY = steady.y;
  }
};
}  // namespace pointing
