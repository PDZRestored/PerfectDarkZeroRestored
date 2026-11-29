// The audioscope's zoom on the mouse wheel (Sun 29 Nov 2026, 1.0.3.1, pdz_mouse_scope_wheel_Sun29Nov, on).
//
// Reported on Discord (mouse and keyboard): with the audioscope out, the press that should tag a target sometimes
// brought up a weapon instead. The default binds give the mouse wheel to Y ("select a weapon"), so a wheel notch (a
// player trying to zoom) asked the game for a weapon and the scope was put away. On the pad the scope's zoom is the
// left trigger's depth: Rare's zoom routine (825C3D48) turns it into one of six stops, 0 / 0.2 / 0.4 / 0.6 / 0.8 / 1.
// The right click is a full pull, so with the mouse there was no way to choose a stop.
//
// Now, whenever the local player's audioscope is out (brought up, raised or not), the wheel is the scope's and never
// selects a weapon (the SDK's zoom wheel at any time); Q (Y's key) still selects a weapon and B still cancels, as in
// Rare's game.
// - Wheel up: if the scope is not raised, it is raised the way the trigger / right click raises it (Rare's own raise,
//   825C35B0, then mode 6, as Rare's event handler 825C2F78 does), at the first zoom stop; then one stop a notch.
// - Wheel down: one stop out; at no zoom, nothing.
// - Right click: as before, a full pull (the deepest stop) while held, and the wheel steps from there; let go, the
//   zoom goes back to none (Rare's), the scope stays raised as Rare keeps it.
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
                    "never selects a weapon (Q still does, B still cancels): wheel up raises it if needed and zooms in "
                    "one of Rare's stops a notch, wheel down zooms out. The right click alone gives the full zoom, as "
                    "before. Off = as in 1.0.3 (the wheel selects a weapon, which put the scope away)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_825ABFF8); // the player's left-trigger depth (player) -> f1 (vtable +0x1F8)
REX_EXTERN(sub_825C35B0);        // the audioscope's raise (scope, player)

namespace
{
  constexpr uint32_t kZoomDepthReturn = 0x825C3E20; // the scope's zoom routine asks for the depth here (825C3E1C)
  constexpr uint32_t kOwner = 0x5C, kMode = 1356;   // the scope's player; its mode (3 out, 6 raised)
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
    const uint32_t mode = L32(base, scope + kMode);
    const bool on = REXCVAR_GET(pdz_mouse_scope_wheel_Sun29Nov);
    rex::input::mnk::SetZoomWheelAnyTime(on && (mode == 3 || mode == 6));
    if (!on || (mode != 3 && mode != 6))
    {
      return; // (lowering / put away: WheelWanted runs out 0.3 s after the last out frame)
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
      if (steps < 0)
      {
        return; // not raised: wheel down does nothing
      }
      // Rare's raise, as its event handler (825C2F78) does it on the trigger: the player (when its info flag bit 1
      // is set, else nothing is raised), then mode 6.
      const uint32_t info = Guest(player) ? L32(base, player + 8) : 0;
      if (!Guest(info) || !((L32(base, info) >> 1) & 1))
      {
        return;
      }
      PPCContext saved = ctx;
      saved.r3.u64 = scope;
      saved.r4.u64 = player;
      sub_825C35B0(saved, base);
      S32(base, scope + kMode, 6);
      const int now_stop = std::clamp(steps, 1, kStops);
      g_stop.store(now_stop, std::memory_order_relaxed);
      g_wheel.store(true, std::memory_order_relaxed);
      Line("wheel up: raised the scope", 0, now_stop);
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
    Line(steps > 0 ? "wheel up" : "wheel down", was, now_stop);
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
