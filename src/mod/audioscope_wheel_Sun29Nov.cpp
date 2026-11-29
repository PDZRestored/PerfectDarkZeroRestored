// The audioscope's zoom on the mouse wheel (Sun 29 Nov 2026, 1.0.3.1, pdz_mouse_scope_wheel_Sun29Nov, on).
//
// Reported on Discord (mouse and keyboard): with the audioscope out, the press that should tag a target sometimes
// brought up a weapon instead. The default binds give the mouse wheel to Y ("select a weapon"), so a wheel notch (a
// player trying to zoom) asked the game for a weapon and the scope was put away. On the pad the scope's zoom is the
// left trigger's depth: Rare's zoom routine (825C3D48) turns it into one of six stops, 0 / 0.2 / 0.4 / 0.6 / 0.8 / 1.
// The right click is a full pull, so with the mouse there was no way to choose a stop.
//
// Rare's audioscope (measured in the game, mode at +1356): the D-pad brings it up to Jo's eyes (mode 3 while it comes
// up, about 2 s), then the overlay is up (mode 6, zoom 0); the trigger / right click zooms within the overlay (the
// zoom +1704 follows the trigger's depth: Rare's stops); B cancels, Y / Q switches weapon (mode 4, then 2).
//
// Now, whenever the local player's audioscope is out, the wheel is the scope's and never selects a weapon (the SDK's
// zoom wheel at any time); Q (Y's key) still selects a weapon and B still cancels, as in Rare's game.
// - The wheel never brings the scope up (the D-pad's job): while it comes up (mode 3) notches are dropped.
// - Wheel up in the overlay (mode 6): into the trigger's zoom at the first stop, then one stop a notch.
// - Wheel down: one stop out; at the last one back to no zoom (the plain overlay); at no zoom, nothing.
// - A wheel zoom stays at its stop with no input until the wheel steps it out, or B / Q puts the scope away.
// - Right click: Rare's, a full pull (the deepest stop) while held, none on release; the wheel steps while it is held.
// - The left click tags at any zoom (Rare's fire input, not touched).
// The stop is given to Rare's own zoom routine as the trigger depth it asks for (the player's vtable +0x1F8, asked from
// 825C3E1C), so the zoom, its field of view and its sound are Rare's. The pad is unchanged.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>

#include "mouse_look.h"

REXCVAR_DEFINE_BOOL(pdz_mouse_scope_wheel_Sun29Nov, true, "Mouse",
                    "Audioscope with the mouse (1.0.3.1): whenever the audioscope is out, the mouse wheel zooms it and "
                    "never selects a weapon (Q still does, B still cancels): in its overlay wheel up zooms in one of "
                    "Rare's stops a notch and the zoom stays there, wheel down zooms out to the plain overlay. The wheel "
                    "never brings the scope up (the D-pad does). The right click is Rare's: full zoom while held, none "
                    "on release. Off = as in 1.0.3 (the wheel selects a weapon, which put the scope away)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_825ABFF8); // the player's left-trigger depth (player) -> f1 (vtable +0x1F8)

namespace
{
  constexpr uint32_t kZoomDepthReturn = 0x825C3E20; // the scope's zoom routine asks for the depth here (825C3E1C)
  constexpr uint32_t kOwner = 0x5C, kMode = 1356;   // the scope's player; its mode (3 coming up, 6 the overlay)
  constexpr int kStops = 5;                         // Rare's stops above "no zoom": 0.2, 0.4, 0.6, 0.8, 1

  std::atomic<int64_t> g_out_ns{0};    // when the local player's audioscope was last seen out
  std::atomic<uint32_t> g_player{0};   // that player
  std::atomic<int> g_stop{0};          // the stop the wheel chose (0 = no zoom)
  std::atomic<bool> g_wheel{false};    // the wheel has set the zoom since the scope was raised / the right click
  std::atomic<bool> g_full_was{false}; // the trigger / right click was a full pull at the last ask
  uint64_t g_lines = 0;

  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }

  void Line(const char *what, int was, int now)
  {
    if (++g_lines <= 60 || (g_lines & (g_lines - 1)) == 0)
    {
      REXLOG_INFO("pdz_audioscope: {}: zoom stop {} -> {} of {} (zoom {:.1f}); the wheel doesn't select a weapon while "
                  "the scope is out (pdz_mouse_scope_wheel_Sun29Nov)", what, was, now, kStops, 0.2f * float(now));
    }
  }
} // namespace

namespace pdz::scope29
{
  // zoom_steps.cpp (every frame): the wheel belongs to the audioscope while it is out.
  bool WheelWanted()
  {
    return REXCVAR_GET(pdz_mouse_scope_wheel_Sun29Nov) && NowNs() - g_out_ns.load(std::memory_order_relaxed) < 300'000'000LL;
  }

  // restored_sounds_r2_Tue17Nov.cpp's hook on the scope's update (825C1BC0), before Rare's update, for the local
  // player's audioscope (owner flag +64 bit 2). Game thread.
  void BeforeUpdate(PPCContext &ctx, uint8_t *base, uint32_t scope)
  {
    (void)ctx;
    const uint32_t mode = L32(base, scope + kMode);
    const bool on = REXCVAR_GET(pdz_mouse_scope_wheel_Sun29Nov);
    rex::input::mnk::SetZoomWheelAnyTime(on && (mode == 3 || mode == 6));
    if (!on || (mode != 3 && mode != 6))
    {
      g_stop.store(0, std::memory_order_relaxed); // (B / Q: lowering, put away; WheelWanted runs out 0.3 s later)
      g_wheel.store(false, std::memory_order_relaxed);
      return;
    }
    const int64_t now = NowNs();
    const int64_t before = g_out_ns.exchange(now, std::memory_order_relaxed);
    const uint32_t player = L32(base, scope + kOwner);
    g_player.store(player, std::memory_order_relaxed);
    if (now - before > 500'000'000LL)
    {
      rex::input::mnk::TakeZoomWheelSteps(); // brought out now: notches from before are not its
      g_stop.store(0, std::memory_order_relaxed);
      g_wheel.store(false, std::memory_order_relaxed);
      g_full_was.store(false, std::memory_order_relaxed);
      return;
    }
    const int steps = rex::input::mnk::TakeZoomWheelSteps();
    if (steps == 0)
    {
      return;
    }
    const int was = g_stop.load(std::memory_order_relaxed);
    if (mode == 3)
    {
      // Coming up to Jo's eyes (the D-pad's bring-up): the wheel doesn't zoom yet, and doesn't bring it up.
      g_stop.store(0, std::memory_order_relaxed);
      g_wheel.store(false, std::memory_order_relaxed);
      Line("wheel while the scope comes up: dropped", 0, 0);
      return;
    }
    if (steps < 0 && was == 0)
    {
      Line("wheel down at no zoom: nothing", 0, 0);
      return;
    }
    const int now_stop = std::clamp(was + steps, 0, kStops);
    g_stop.store(now_stop, std::memory_order_relaxed);
    g_wheel.store(true, std::memory_order_relaxed);
    Line(steps > 0 ? (was == 0 ? "wheel up: into the zoom" : "wheel up") : (now_stop == 0 ? "wheel down: back to the plain overlay" : "wheel down"),
         was, now_stop);
  }
} // namespace pdz::scope29

// The player's left-trigger depth. Asked by the audioscope's zoom routine (and only there), it becomes the stop the
// wheel chose; the right click (a full pull) starts at the deepest stop, its release goes back to no zoom.
REX_HOOK_RAW(sub_825ABFF8)
{
  const uint32_t lr = uint32_t(ctx.lr);
  const uint32_t player = ctx.r3.u32;
  __imp__sub_825ABFF8(ctx, base);
  if (lr != kZoomDepthReturn || player != g_player.load(std::memory_order_relaxed) ||
      !REXCVAR_GET(pdz_mouse_scope_wheel_Sun29Nov) || !pdz::mouse::MouseIsLastDevice())
  {
    return;
  }
  const double real = ctx.f1.f64;
  const bool full = real >= 0.9;
  const bool full_was = g_full_was.exchange(full, std::memory_order_relaxed);
  if (full && !full_was)
  {
    g_stop.store(kStops, std::memory_order_relaxed); // the right click: the deepest stop, as before
    g_wheel.store(false, std::memory_order_relaxed);
  }
  else if (!full && full_was && real < 0.1)
  {
    g_stop.store(0, std::memory_order_relaxed); // let go: no zoom, as before
    g_wheel.store(false, std::memory_order_relaxed);
  }
  if (full || g_wheel.load(std::memory_order_relaxed))
  {
    const int stop = g_stop.load(std::memory_order_relaxed);
    ctx.f1.f64 = stop <= 0 ? 0.0 : std::min(1.0, 0.2 * double(stop) + 0.05); // (+0.05: inside the stop's band)
  }
}
