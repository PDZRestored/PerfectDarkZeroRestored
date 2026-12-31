// Mon 14 Dec (job Part 0): the scripted MOTION test (testing tool, off unless pdz_test_motion_Mon14Dec is set).
// See motion_test_Mon14Dec.cpp. Everything here is read only by tests; with the cvar empty nothing changes.
#pragma once
#include <cstdint>

struct PPCContext;

namespace pdz::motion
{
  // Game thread, once a game frame (music tick, beside pdz_test_warp): turns the view, walks, crouches, logs.
  void Tick(PPCContext &ctx, uint8_t *base);
  // XInputGetState for user 0 (the input script's pad): the motion's walk stick and crouch press over the script's.
  void PadOverride(int16_t sticks[4], uint16_t &buttons);
  // True while a motion runs (and for its settle time after): other modules log their per-frame numbers then.
  bool Active();
  // The motion's game frame number (counts from 1 at each motion's start; 0 = none yet).
  uint32_t Frame();
  // The motion's tag (as given in the cvar; "" = none).
  const char *Tag();
  void LastEye(float out[8]); // (Tue 15 Dec) with ForceLook on: her place, the rendered eye, her look (degrees) this game frame
  void ForceLook(bool on, float yaw, float pitch); // (Tue 15 Dec, pdz_test_audit_Tue15Dec) her look held at these degrees every game frame
} // namespace pdz::motion
