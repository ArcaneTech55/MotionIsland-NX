// MotionIsland NX: the hand of table tennis and swordplay in Wii Sports Resort (NTSC-U addresses).
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
//
// Every other sport takes the direction KPAD's MotionPlus code gives it. These two (and the showdown) keep an
// orientation of their own: once per sample 8037C7F4 turns it by the measured rate, for as long as the console's clock
// says a sample lasts on average, pulls it to gravity by up to 1 %, and pulls it to the pointer by up to 3 % a frame,
// the wrist's roll to the horizon of the two infrared lights included. There are no lights here and the horizon is
// always level: whenever the pointer was on the screen the paddle was turned back towards flat, 36 degrees for a hand
// at 76, and past 90 to the other side. Swordplay also draws a fast sword towards the middle to hide its drift.
//
// The tracker knows the orientation better than all of that, so it is put into the game's samples right after the game
// has made them, in the same three axes (rows: the remote's x, y and z in the room).
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include "motion_recorder.h"

namespace hands {
// A hand: +8 player, +12 in use, +20 what is left of the pull to the pointer (3x3), +184 sixteen samples of 136 bytes,
// +2360 the newest one, +2364 how many this frame brought. A sample: +44 the orientation, +116 infrared lights seen.
constexpr uint32_t kPlayer = 8, kInUse = 12, kPull = 20, kSamples = 184, kNewest = 2360, kFresh = 2364;
constexpr uint32_t kSampleSize = 136, kRing = 16, kTurn = 44, kUsed = 80, kLights = 116;  // +80: what the sport uses
// A player's controller: +28 buttons just pressed, +4436 the MotionPlus samples (+4 channel, +12 blocks of 60 bytes,
// newest first; in a block +24 the direction).
constexpr uint32_t kTrigger = 28, kMotionPlus = 4436, kChannel = 4, kBlocks = 12, kBlockSize = 60, kDirection = 24;
constexpr uint32_t kDown = 4;

inline bool Good(uint32_t a, uint32_t size) { return a >= 0x80000000u && Memory::Contains(a, size); }
inline float Float(uint32_t a) {
  const uint32_t bits = Memory::Read32(a);
  float v;
  std::memcpy(&v, &bits, 4);
  return v;
}
inline uint32_t Sample(uint32_t hand, uint32_t newest, uint32_t back) {
  const uint32_t at = (newest - hand - kSamples) / kSampleSize;
  return hand + kSamples + (at + kRing - back % kRing) % kRing * kSampleSize;
}
inline bool Direction(uint32_t block, uint32_t (&out)[9]) {
  for (int row = 0; row < 3; ++row) {
    float length = 0;
    for (int i = 0; i < 3; ++i) {
      const uint32_t a = block + kDirection + (row * 3 + i) * 4;
      out[row * 3 + i] = Memory::Read32(a);
      length += Float(a) * Float(a);
    }
    if (!(std::fabs(length - 1.0f) < 0.05f)) return false;  // not measured yet
  }
  return true;
}
inline recorder::Turn TurnAt(uint32_t matrix) {
  float m[9];
  for (uint32_t i = 0; i < 9; ++i) m[i] = Float(matrix + i * 4);
  return recorder::Pack(recorder::FromRows(m));
}
// After the game has worked through this frame's samples. `motion`: the player's MotionPlus samples.
inline bool Follow(uint32_t hand, uint32_t motion) {
  if (!Good(hand, kFresh + 4) || !Good(motion, kBlocks + kRing * kBlockSize) || Memory::Read32(hand + kInUse) == 0) return false;
  const uint32_t newest = Memory::Read32(hand + kNewest), fresh = Memory::Read32(hand + kFresh);
  if (newest < hand + kSamples || newest >= hand + kSamples + kRing * kSampleSize || fresh > kRing) return false;
  bool any = false;
  for (uint32_t back = 0; back < fresh; ++back) {
    uint32_t turn[9];
    if (!Direction(motion + kBlocks + back * kBlockSize, turn)) continue;
    const uint32_t sample = Sample(hand, newest, back);
    for (uint32_t i = 0; i < 9; ++i) Memory::Write32(sample + kTurn + i * 4, turn[i]);
    any = true;
  }
  if (any) for (uint32_t i = 0; i < 9; ++i) Memory::Write32(hand + kPull + i * 4, i % 4 == 0 ? 0x3F800000u : 0u);
  return any;
}
// Before the game sets the hand straight, at the start of a match or when the player presses Down: it shall not take
// the horizon from lights that are not there. Without lights it makes the tip's direction the middle.
inline void ForgetLights(uint32_t hand) {
  if (Good(hand, kFresh + 4)) for (uint32_t i = 0; i < kRing; ++i) Memory::Write32(hand + kSamples + i * kSampleSize + kLights, 0);
}
}  // namespace hands

extern "C" {
void func_8037D2E4(CpuContext* ctx);         // player -> controller
void __real_func_8037D390(CpuContext* ctx);  // the samples of all four hands
void __real_func_8037D344(CpuContext* ctx);  // Down pressed? For all four
void __real_func_8037BE7C(CpuContext* ctx);  // sets one hand straight at the start of a match
void WsportsHandReset(uint32_t chan);        // a match starts: the player holds the hand at the TV
void WsportsHandDown(uint32_t chan);         // the player pressed Down for "this is forward"
bool WsportsHandSwings(uint32_t chan);       // then it does not (heading::Swing)
void WsportsHandUsed(uint32_t chan);         // paddle or sword is in play with this one

static uint32_t HandController(CpuContext* ctx, uint32_t hand) {
  uint32_t gpr[13];
  for (int i = 0; i < 13; ++i) gpr[i] = ctx->gpr[i];
  const auto cr = ctx->cr, xer = ctx->xer, ctr = ctx->ctr, lr = ctx->lr;
  ctx->gpr[3] = Memory::Read32(hand + hands::kPlayer);
  func_8037D2E4(ctx);
  const uint32_t controller = ctx->gpr[3];
  for (int i = 0; i < 13; ++i) ctx->gpr[i] = gpr[i];
  ctx->cr = cr, ctx->xer = xer, ctx->ctr = ctr, ctx->lr = lr;
  return controller;
}
static uint32_t HandMotion(uint32_t controller) {
  return hands::Good(controller, hands::kMotionPlus + 4) ? Memory::Read32(controller + hands::kMotionPlus) : 0;
}
void __wrap_func_8037D390(CpuContext* ctx) {
  const uint32_t all = ctx->gpr[3];
  recorder::GameRecord record[4];
  const bool on = recorder::g_on && hands::Good(all, 24);
  const auto newest = [](uint32_t hand) {
    const uint32_t at = hands::Good(hand, hands::kFresh + 4) ? Memory::Read32(hand + hands::kNewest) : 0;
    return at >= hand + hands::kSamples && at < hand + hands::kSamples + hands::kRing * hands::kSampleSize ? at : 0u;
  };
  for (uint32_t i = 0; on && i < 4; ++i)
    if (const uint32_t at = newest(Memory::Read32(all + 8 + i * 4))) record[i].last = hands::TurnAt(at + hands::kUsed);
  __real_func_8037D390(ctx);
  if (!hands::Good(all, 24)) return;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t hand = Memory::Read32(all + 8 + i * 4);
    if (hands::Good(hand, hands::kFresh + 4) && Memory::Read32(hand + hands::kInUse) != 0) {
      const uint32_t motion = HandMotion(HandController(ctx, hand));
      if (hands::Good(motion, 12)) WsportsHandUsed(Memory::Read32(motion + hands::kChannel));
      const uint32_t at = on ? newest(hand) : 0;
      if (at) record[i].own = hands::TurnAt(at + hands::kTurn);
      hands::Follow(hand, motion);
      if (at && hands::Good(motion, 12)) {
        record[i].who = static_cast<uint8_t>(Memory::Read32(motion + hands::kChannel) & 3);
        record[i].fresh = static_cast<uint8_t>(Memory::Read32(hand + hands::kFresh));
        record[i].given = hands::TurnAt(at + hands::kTurn);
        recorder::Add(record[i]);
      }
    }
  }
}
void __wrap_func_8037D344(CpuContext* ctx) {
  const uint32_t all = ctx->gpr[3];
  uint32_t swung[4]{};  // controllers whose Down is a thumb slipping in a cut: the game does not get to see it here
  for (uint32_t i = 0; hands::Good(all, 24) && i < 4; ++i) {
    const uint32_t hand = Memory::Read32(all + 8 + i * 4);
    if (!hands::Good(hand, hands::kFresh + 4) || Memory::Read32(hand + hands::kInUse) == 0) continue;
    const uint32_t controller = HandController(ctx, hand), motion = HandMotion(controller);
    if (!hands::Good(motion, 12) || !(Memory::Read32(controller + hands::kTrigger) & hands::kDown)) continue;
    if (WsportsHandSwings(Memory::Read32(motion + hands::kChannel))) {
      Memory::Write32(controller + hands::kTrigger, Memory::Read32(controller + hands::kTrigger) & ~hands::kDown);
      swung[i] = controller;
      continue;
    }
    hands::ForgetLights(hand);
    WsportsHandDown(Memory::Read32(motion + hands::kChannel));
  }
  __real_func_8037D344(ctx);
  for (const uint32_t controller : swung)
    if (controller != 0) Memory::Write32(controller + hands::kTrigger, Memory::Read32(controller + hands::kTrigger) | hands::kDown);
}
void __wrap_func_8037BE7C(CpuContext* ctx) {
  const uint32_t hand = ctx->gpr[3];
  if (hands::Good(hand, hands::kFresh + 4)) {
    const uint32_t motion = HandMotion(HandController(ctx, hand));
    hands::ForgetLights(hand);
    if (hands::Good(motion, 12) && !WsportsHandSwings(Memory::Read32(motion + hands::kChannel))) WsportsHandReset(Memory::Read32(motion + hands::kChannel));
  }
  __real_func_8037BE7C(ctx);
}
}
