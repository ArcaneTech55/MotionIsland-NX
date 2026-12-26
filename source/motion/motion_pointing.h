// WuhuMotion NX: when a sample was taken, and where the controller points on the screen.
// Copyright (C) 2026 WuhuMotion NX contributors. GPL-3.0-only.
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

// Where the hand means to point, and its tremble, told apart. Two ways of moving are followed side by side, one of a hand
// that stands and one of a hand that moves; which of them is right shows in how well it foretells the next sample. In both
// the tremble is a swinging of its own, some ten times a second, laid over the movement. A filter that only smooths has to
// wait to tell the two apart, and up to 1.8 a small, slow move of the pointer came 13 to 29 ms late for it.
struct Hand {
  struct Way { double x[2][4]{}, p[4][4]{}; };  // across and up: place, speed and the two parts of the tremble; its doubt
  Way way[2];                                   // standing, moving
  double share[2]{0.9, 0.1};
  bool on = false;
  static constexpr double kHz = 10.1646, kBand = 0.9267;  // the tremble, and how quickly it changes
  static constexpr double kStrong = 0.6;  // its strength by the usual rate
  static constexpr double kStand = 1.5189, kMove = 20;  // how strongly the hand speeds up
  static constexpr double kStandTime = 0.3123, kMoveTime = 0.1943;  // s, how long a speed lasts
  static constexpr double kStart = 0.7815, kStop = 0.5598;  // s, how often a hand sets out and stops
  static constexpr double kFast = 29.8669;  // more for a fast hand
  static constexpr double kSensor = 1.5e-4;                    // rad
  double Mean(int axis, int what) const { return share[0] * way[0].x[axis][what] + share[1] * way[1].x[axis][what]; }
  // One sample: the place in the plane of the screen (tangents), the usual tremble and the speed in rad/s.
  void Step(double across, double up, double dt, double tremble, double speed) {
    constexpr double kTurn = 6.283185307;
    if (!on) {
      for (Way& k : way) {
        k = {};
        k.x[0][0] = across, k.x[1][0] = up;
        k.p[0][0] = k.p[2][2] = k.p[3][3] = 1e-6, k.p[1][1] = 1e-3;
      }
      share[0] = 0.9, share[1] = 0.1;
      on = true;
    }
    dt = std::clamp(dt, 0.001, 0.05);
    const double go[2][2] = {{1 - dt / kStart, dt / kStart}, {dt / kStop, 1 - dt / kStop}};
    double due[2]{};
    for (int j = 0; j < 2; ++j) due[j] = go[0][j] * share[0] + go[1][j] * share[1];
    const double size = kStrong * std::max(tremble, 0.003) / (kTurn * kHz), keep = std::exp(-0.5 * kTurn * kBand * dt);
    const double c = keep * std::cos(kTurn * kHz * dt), s = keep * std::sin(kTurn * kHz * dt);
    Way next[2];
    double fit[2];
    for (int j = 0; j < 2; ++j) {
      Way& k = next[j];
      for (int i = 0; i < 2; ++i) {
        const double u = go[i][j] * share[i] / due[j];
        for (int a = 0; a < 2; ++a)
          for (int r = 0; r < 4; ++r) k.x[a][r] += u * way[i].x[a][r];
      }
      for (int i = 0; i < 2; ++i) {
        const double u = go[i][j] * share[i] / due[j];
        for (int r = 0; r < 4; ++r)
          for (int q = 0; q < 4; ++q) {
            double off = 0;
            for (int a = 0; a < 2; ++a) off += 0.5 * (way[i].x[a][r] - k.x[a][r]) * (way[i].x[a][q] - k.x[a][q]);
            k.p[r][q] += u * (way[i].p[r][q] + off);
          }
      }
      const double last = j ? kMoveTime : kStandTime, e = std::exp(-dt / last), g = last * (1 - e);
      const double f[4][4] = {{1, g, 0, 0}, {0, e, 0, 0}, {0, 0, c, -s}, {0, 0, s, c}};
      double fp[4][4]{}, p[4][4]{};
      for (int a = 0; a < 2; ++a) {
        const double* x = k.x[a];
        const double y[4] = {x[0] + g * x[1], e * x[1], c * x[2] - s * x[3], s * x[2] + c * x[3]};
        for (int r = 0; r < 4; ++r) k.x[a][r] = y[r];
      }
      for (int r = 0; r < 4; ++r)
        for (int q = 0; q < 4; ++q)
          for (int t = r & 2; t < (r & 2) + 2; ++t) fp[r][q] += f[r][t] * k.p[t][q];
      for (int r = 0; r < 4; ++r)
        for (int q = 0; q < 4; ++q)
          for (int t = q & 2; t < (q & 2) + 2; ++t) p[r][q] += fp[r][t] * f[q][t];
      const double fast = std::max(speed - 3.0 * tremble, 0.0);
      const double push = j ? kMove * (1 + kFast * std::pow(fast, 1.0518)) : kStand, noise = push * push * dt * 0.01;
      p[0][0] += noise * dt * dt / 3, p[0][1] += noise * dt / 2, p[1][0] += noise * dt / 2, p[1][1] += noise;
      const double swing = size * size * (1 - keep * keep);
      p[2][2] += swing, p[3][3] += swing;
      double gain[4];
      for (int r = 0; r < 4; ++r) gain[r] = p[r][0] + p[r][2];
      const double doubt = gain[0] + gain[2] + kSensor * kSensor;
      double miss = 0;
      for (int a = 0; a < 2; ++a) {
        const double z = (a ? up : across) - k.x[a][0] - k.x[a][2];
        miss += z * z / doubt;
        for (int r = 0; r < 4; ++r) k.x[a][r] += gain[r] / doubt * z;
      }
      for (int r = 0; r < 4; ++r)
        for (int q = 0; q < 4; ++q) k.p[r][q] = p[r][q] - gain[r] * gain[q] / doubt;
      fit[j] = std::exp(-0.5 * std::min(miss, 60.0)) / doubt;
    }
    const double a = due[0] * fit[0] + 1e-30, b = due[1] * fit[1] + 1e-30;
    share[0] = std::clamp(a / (a + b), 1e-4, 1 - 1e-4), share[1] = std::clamp(b / (a + b), 1e-4, 1 - 1e-4);
    way[0] = next[0], way[1] = next[1];
  }
};

// A pointer like a mouse's: it stands when the hand means to stand, follows at once when it moves, and stops where the
// hand stops. A hand always trembles, 7 to 12 times a second. Up to 1.7 the filter opened with the speed of that tremble
// and the lead made it twice as large. Here the movement that is meant is told from the tremble by its direction: over a
// tenth of a second a tremble adds up to nothing. What sticks out of the usual tremble opens the filter within a sample.
struct Steady {
  float x = 0, y = 0;
  bool on = false;
  fusion::V3 meant{}, mid{};     // rad/s, the rate without the tremble
  float tremble = 0.02f;         // rad/s, how strong it usually is
  float sure = 0;                // 0 standing, 1 moving
  static constexpr float kStill = 1.2f;     // Hz, for a hand at rest
  static constexpr float kLag = 0.00247f;   // rad: 0.14 degrees
  static constexpr float kSmooth = 4.0f;    // Hz
  static constexpr float kOut = 4.26f;       // times the usual tremble
  // Before Project: what of the rate is meant.
  void Watch(fusion::V3 rate, float dt) {
    const float k = 1.0f - std::exp(-6.2831853f * kSmooth * dt);
    mid = mid + (rate - mid) * k;
    meant = meant + (mid - meant) * k;
    const float rest = fusion::Norm(rate - meant), flow = fusion::Norm(meant);
    // Learnt only while the hand goes nowhere: braking is no tremble.
    if (flow < 0.12f) tremble += (std::min(rest, 0.25f) - tremble) * std::min(dt * 2.0f, 1.0f);
    const float out = fusion::Norm(rate) - kOut * tremble - 0.01f;
    const float want = std::clamp(std::max(out / (0.0102f + tremble), (flow - 0.557f * tremble - 0.003f) / (0.021f + 0.5f * tremble)), 0.0f, 1.0f);
    sure = want > sure ? want : sure + (want - sure) * std::min(dt * 14.3f, 1.0f);
  }
  void Update(float toX, float toY, float speed, float dt) {  // the target; speed in rad/s
    const float open = 6.2831853f * kStill + std::max(fusion::Norm(meant), speed * sure) / kLag;
    const float k = on ? 1.0f - std::exp(-open * dt) : 1.0f;
    x += (toX - x) * k;
    y += (toY - y) * k;
    on = true;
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
  Hand hand;
  Steady usual;                    // only for the strength of the tremble before any of it is taken away
  float rayX = 0, rayY = 0;        // the last sample's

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
    steady.on = hand.on = false;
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
  void Update(const fusion::Tracker& t, float dt, float yawSpan, float pitchSpan, float ahead) {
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
    const fusion::V3 across = t.rate - axis * fusion::Dot(t.rate, axis);
    const float speed = fusion::Norm(across), spanX = std::tan(yawSpan), spanY = std::tan(pitchSpan);
    if (!hand.on) rayX = x, rayY = y;
    hand.Step(x * spanX, y * spanY, dt, usual.tremble, speed);
    usual.Watch(across, dt);
    // The ray's speed in the plane of the screen, less the tremble's.
    constexpr float kSwing = static_cast<float>(6.283185307 * Hand::kHz) * 1.0f;
    const fusion::V3 seen = dt > 0 ? fusion::V3{(x - rayX) * spanX / dt + kSwing * static_cast<float>(hand.Mean(0, 3)),
                                               (y - rayY) * spanY / dt + kSwing * static_cast<float>(hand.Mean(1, 3)), 0}
                                   : fusion::V3{};
    rayX = x;
    rayY = y;
    steady.Watch(seen, dt);
    float toX = x, toY = y;
    Project(t.Ahead(ahead * std::pow(steady.sure, 0.618f), dt, 0.1f), yawSpan, pitchSpan, toX, toY);
    // A standing hand's tremble is taken off the place too, and what the filter below trails by is given back in the
    // direction of the movement, as far as the hand surely moves.
    const float calmly = 0.813f * std::pow(1.0f - steady.sure, 0.692f);
    const float back = 0.1043f * Steady::kLag * std::pow(steady.sure, 0.446f) / (fusion::Norm(steady.mid) + 0.2f);
    toX += (steady.mid.x * back - static_cast<float>(hand.Mean(0, 2)) * calmly) / spanX;
    toY += (steady.mid.y * back - static_cast<float>(hand.Mean(1, 2)) * calmly) / spanY;
    steady.Update(toX, toY, fusion::Norm(seen), dt);
    aheadX = steady.x;
    aheadY = steady.y;
  }
};
}  // namespace pointing
