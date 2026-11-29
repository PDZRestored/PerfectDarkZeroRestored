// The audioscope's zoom on the mouse wheel (Sun 29 Nov 2026, pdz_mouse_scope_wheel_Sun29Nov, on).
//
// Reported on Discord (mouse and keyboard): with the audioscope up, after a "manual zoom", the press that should tag
// a target brought up a weapon instead. The default binds give the mouse wheel to Y ("select a weapon"), so a wheel
// notch with the scope up asked the game for a weapon and the scope was put away. On the pad the scope's zoom is the
// left trigger's depth: Rare's zoom routine (825C3D48) turns the depth into one of six stops, 0 / 0.2 / 0.4 / 0.6 /
// 0.8 / 1. The right click is a full pull, so with the mouse there was no way to choose a stop.
//
// Now, while the local player's audioscope is up, the wheel is taken from its binds (the SDK's zoom wheel, as
// pdz_zoom_steps takes it for guns) and each notch moves the scope one of Rare's stops: up = in, down = out, never
// below the first stop. The right click alone still gives the full zoom. The stop is given to Rare's own routine as
// the trigger depth it asks for (the player's vtable +0x1F8, asked from 825C3E1C), so the zoom, its field of view and
// its sound are Rare's. Only with the mouse and keyboard as the last device used; the wheel is unchanged otherwise.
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
                    "Audioscope with the mouse (Sun 29 Nov): while the audioscope is up (the aim / zoom key held) the "
                    "mouse wheel changes its zoom, one of Rare's six stops a notch (up = in), and no longer goes to its "
                    "own binds (by default Y: select a weapon, which put the scope away). The aim key alone gives the "
                    "full zoom, as before. Off = as in 1.0.3")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_825ABFF8); // the player's left-trigger depth (player) -> f1 (vtable +0x1F8)

namespace
{
  constexpr uint32_t kZoomDepthReturn = 0x825C3E20; // the scope's zoom routine asks for the depth here (825C3E1C)
  constexpr int kStops = 5; // Rare's stops above "no zoom": 0.2, 0.4, 0.6, 0.8, 1

  std::atomic<int64_t> g_ran_ns{0}; // when the local player's scope last ran its zoom
  std::atomic<int> g_stop{kStops};  // the stop the wheel chose (kStops = the full zoom, Rare's answer to a full pull)
  uint64_t g_wheel_lines = 0;

  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
} // namespace

namespace pdz::scope29
{
  // zoom_steps.cpp (the player's zoom update, every frame): the wheel belongs to the audioscope now.
  bool WheelWanted()
  {
    return REXCVAR_GET(pdz_mouse_scope_wheel_Sun29Nov) && NowNs() - g_ran_ns.load(std::memory_order_relaxed) < 300'000'000LL;
  }

  // restored_sounds_r2_Tue17Nov.cpp's hook on the scope's zoom routine, before Rare's code, for the local player's
  // audioscope (the routine only runs while the scope is up).
  void ZoomRuns()
  {
    const int64_t now = NowNs();
    const int64_t before = g_ran_ns.exchange(now, std::memory_order_relaxed);
    if (!REXCVAR_GET(pdz_mouse_scope_wheel_Sun29Nov))
    {
      g_stop.store(kStops, std::memory_order_relaxed);
      return;
    }
    if (now - before > 500'000'000LL)
    {
      g_stop.store(kStops, std::memory_order_relaxed); // the scope was down: it comes up at the full zoom, as before
      rex::input::mnk::TakeZoomWheelSteps();           // (and notches from before it was up are not its)
      return;
    }
    const int steps = rex::input::mnk::TakeZoomWheelSteps();
    if (steps == 0)
    {
      return;
    }
    const int was = g_stop.load(std::memory_order_relaxed);
    const int now_stop = std::clamp(was + steps, 1, kStops);
    g_stop.store(now_stop, std::memory_order_relaxed);
    if (++g_wheel_lines <= 40 || (g_wheel_lines & (g_wheel_lines - 1)) == 0)
    {
      REXLOG_INFO("pdz_audioscope: wheel {} ({} notch{}): zoom stop {} -> {} of {} (zoom {:.1f}); the wheel's own binds are not "
                  "pressed while the scope is up (pdz_mouse_scope_wheel_Sun29Nov)",
                  steps > 0 ? "up" : "down", std::abs(steps), std::abs(steps) == 1 ? "" : "es", was, now_stop, kStops, 0.2f * float(now_stop));
    }
  }
} // namespace pdz::scope29

// The player's left-trigger depth. Asked by the audioscope's zoom routine (and only there) a full pull of the mouse's
// aim key becomes the stop the wheel chose.
REX_HOOK_RAW(sub_825ABFF8)
{
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_825ABFF8(ctx, base);
  if (lr != kZoomDepthReturn)
  {
    return;
  }
  const int stop = g_stop.load(std::memory_order_relaxed);
  if (stop < kStops && ctx.f1.f64 >= 0.9 && REXCVAR_GET(pdz_mouse_scope_wheel_Sun29Nov) && pdz::mouse::MouseIsLastDevice())
  {
    ctx.f1.f64 = 0.2 * double(stop);
  }
}
