#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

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
