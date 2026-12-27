// The direction of the hand as KPAD hands it to Wii Sports Resort.
#pragma once
#include <cstring>
#include "motion_fusion.h"

namespace heading {
// The attitude as the game's MotionPlus code wants it. Scripted PC input also fills the fields for the Wii's sensor bar.
// They have no authority over the physical pose on either platform.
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

// Is the hand in a swing? The thumb lies on the stick, and a cut pushes it: in a player's recording two of the four times
// Down came in Speed Slice the hand was turning at over 1000 degrees a second, every recentring the player meant came
// under 180. One of those cuts turned forward by 98 degrees, and it stayed 26 off through the next two sports.
struct Swing {
  static constexpr float kFast = 5.2f;   // rad/s, 300 degrees a second
  static constexpr float kAfter = 0.2f;  // s: a cut begins and ends slower than that
  float left = 0;
  void Update(fusion::V3 rate, float dt) { left = fusion::Norm(rate) > kFast ? kAfter : std::max(left - dt, 0.0f); }
  bool Now() const { return left > 0; }
};

struct Pose {
  std::array<float, 9> previous{};
  float offset = 0;
  bool active = false;

  // The game can reset its direction between samples: "wherever the hand is now, that is forward". Some sports do so on
  // their own, bowling with every ball, and on the Wii the sensor bar put it right again. Here it would leave forward
  // wherever the hand happened to be. So it counts only when the player pressed a button for it (`asked`): "hold the
  // remote at the TV and press A and B", the club at its address, the grip on a ball. Then the yaw change is matched
  // across all three axes, even with the remote upright; pitch and roll always come from the physical tracker. With the
  // hand far away from where the player centred the pointer (`tv`) it cannot be at the TV: then that centre counts.
  void ObserveReset(const std::array<float, 9>& current, const float* tv, bool asked) {
    if (!active || !asked || current == previous) return;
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
  // Forward is where the player's pointer has its centre.
  void Face(float tv) { offset = Wrap(-tv); }
};
}  // namespace heading

