// MotionIsland NX: reads the console's list of a controller's motion reports without ever waiting for it.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sensor {
// The newest reports of a HID list, newest first, at most `most`; stops at `known`, which the caller has.
// libnx's hidGetSixAxisSensorStates starts over until the numbers of all reports follow one another. One report lost on
// the radio leaves a gap in the list for its whole length, 80 ms, and for ever when the controller goes silent after it.
// Up to 1.9 the sensor thread span in there with the lock the game's thread needs. Here a gap is just a gap
// (fusion::SampleClock knows how to bridge it), and a report that is being written over ends the list.
template <typename Lifo, typename State>
size_t Newest(const Lifo& lifo, State* out, size_t most, uint64_t known) {
  constexpr uint64_t kSlots = sizeof(lifo.storage) / sizeof(lifo.storage[0]);
  const uint64_t tail = __atomic_load_n(&lifo.header.tail, __ATOMIC_ACQUIRE);
  const uint64_t have = std::min<uint64_t>(__atomic_load_n(&lifo.header.count, __ATOMIC_ACQUIRE), kSlots - 1);
  size_t n = 0;
  for (uint64_t back = 0; back < have && n < most; ++back) {
    const auto& slot = lifo.storage[(tail % kSlots + kSlots - back) % kSlots];
    const uint64_t number = __atomic_load_n(&slot.sampling_number, __ATOMIC_ACQUIRE);
    std::memcpy(&out[n], &slot.state, sizeof(State));
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&slot.sampling_number, __ATOMIC_RELAXED) != number) break;
    if (n > 0 && out[n].sampling_number >= out[n - 1].sampling_number) break;  // from before it reconnected
    if (n > 0 && out[n].sampling_number <= known) break;
    ++n;
  }
  return n;
}

#ifdef __SWITCH__
inline const HidNpadSixAxisSensorLifo* ListOf(HidSixAxisSensorHandle h) {
  const auto* shared = static_cast<const HidSharedMemory*>(hidGetSharedmemAddr());
  const uint32_t player = h.player_number, entry = player < 8 ? player : player == HidNpadIdType_Handheld ? 8 : 10;
  if (shared == nullptr || entry > 8) return nullptr;
  const HidNpadInternalState& npad = shared->npad.entries[entry].internal_state;
  switch (h.npad_style_index) {
    case 3: return &npad.full_key_six_axis_sensor_lifo;
    case 4: return &npad.handheld_six_axis_sensor_lifo;
    case 5: return h.device_idx == 0 ? &npad.joy_dual_left_six_axis_sensor_lifo : &npad.joy_dual_right_six_axis_sensor_lifo;
    case 6: return &npad.joy_left_six_axis_sensor_lifo;
    case 7: return &npad.joy_right_six_axis_sensor_lifo;
    default: return nullptr;
  }
}
#endif
}  // namespace sensor
