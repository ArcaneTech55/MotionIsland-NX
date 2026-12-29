// The motion part of KPADRead as both games' own KPAD library computes it (Wii Sports 800D8250, 800D84B0, 800D85E0;
// Resort 800C8FA0, 800C9200). KPADRead is replaced as a whole, because the rest of it talks to a Bluetooth remote.
#pragma once
#include <algorithm>
#include <cmath>

namespace kpad {
struct Axes {
  float x, y, z;
};
struct Motion {
  Axes acc{0, 0, 0}, nunchuk{0, 0, 0};
  float accValue = 0, accSpeed = 0, nunchukValue = 0, nunchukSpeed = 0;
  float verticalX = 1, verticalY = 0;  // acc_vertical: how far the remote's nose points up or down
};

// KPADSetAccParam: within `radius` of the last value a change is mostly taken for trembling.
inline float Follow(float now, float target, float radius, float sensitivity) {
  const float off = target - now;
  float k = std::fabs(off) >= radius ? 1.0f : std::fabs(off) / radius;
  k *= k;
  return now + k * k * sensitivity * off;
}

inline float Length(Axes v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

inline void FollowAll(Axes& now, float& value, float& speed, Axes to, float limit, float radius, float sensitivity) {
  const Axes was = now;
  now.x = Follow(was.x, std::clamp(to.x, -limit, limit), radius, sensitivity);
  now.y = Follow(was.y, std::clamp(to.y, -limit, limit), radius, sensitivity);
  now.z = Follow(was.z, std::clamp(to.z, -limit, limit), radius, sensitivity);
  value = Length(now);
  speed = Length({was.x - now.x, was.y - now.y, was.z - now.z});
}

// One sample, oldest first. The limits are what the remote's and the Nunchuk's sensors can report.
inline void Step(Motion& m, Axes acc, Axes nunchuk, float radius, float sensitivity, float nunchukMost = 2.1f) {
  FollowAll(m.acc, m.accValue, m.accSpeed, acc, 3.4f, radius, sensitivity);
  FollowAll(m.nunchuk, m.nunchukValue, m.nunchukSpeed, nunchuk, nunchukMost, radius, sensitivity);
  // Gravity's direction, from the raw reading. The further from 1 g, the less it counts; at 0 or 2 g not at all.
  const Axes a{std::clamp(acc.x, -3.4f, 3.4f), std::clamp(acc.y, -3.4f, 3.4f), std::clamp(acc.z, -3.4f, 3.4f)};
  const float length = Length(a);
  if (length == 0.0f || length >= 2.0f) return;
  const float trust = length > 1.0f ? 2.0f - length : length;
  const float weight = trust * trust * 0.05f;
  const float x = m.verticalX + weight * (std::sqrt(a.x * a.x + a.y * a.y) / length - m.verticalX);
  const float y = m.verticalY + weight * (-a.z / length - m.verticalY);
  const float size = std::sqrt(x * x + y * y);
  if (size == 0.0f) return;
  m.verticalX = x / size;
  m.verticalY = y / size;
}
}  // namespace kpad
