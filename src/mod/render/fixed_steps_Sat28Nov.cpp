// Sat 28 Nov: pdz_fixed_even_steps_Sat28Nov (on; fixed pacing only). Each game frame's time step is the display time
// it is shown for: one refresh (8.333 ms at 120 Hz), the scene's frame period at 60 (multiplayer, front end: 2
// refreshes), and a whole number of refreshes when a frame misses one.
//
// The judder it fixes: under pdz_present_pacing fixed every frame is on screen exactly one refresh, but Rare's frame
// clock (sub_82140500) steps the game by the CPU timebase between two frame starts, and the frame starts wobble while
// the game thread is busy (Datacore at 120: dt p1 5.9 / p50 8.37 / p99 10.7 ms, 39-43 % of frames more than 0.5 ms off
// 8.333; Outpost 64-73 %). Equal screen intervals then show unequal game intervals.
//
// Where: right after Rare's frame clock (step_log_Fri27Nov.cpp's sub_82140500 hook calls AfterFrameClock), not in the
// timebase or the guest vblank timer. The clock's result is the one value every game system steps by (82D6BFD8 +120,
// the function's return f1, the 15-frame history at 82D3DB00 +12, the raw-time sum +128), on the game thread once a
// frame; the timebase also feeds the audio, XUI timers and the cutscene's own ms clock, and the vblank timer paces the
// display itself, so changing either would move things that are right today.
//
// How: the refreshes are counted, not timed. At each clock read the guest vblank counter (82D3DB00 +0, one tick per
// guest vblank, phase-locked to the display's refresh under fixed pacing) is compared with the ticks the game has been
// given so far; the frame gets max(ticks per frame, ticks owed) ticks x the tick period. A fixed-pacing Datacore trace: the
// counter moved 1 tick between clock reads on 97.2 % of level frames; 0 / 2 pairs (a clock read landing either side
// of a vblank, the "2" with a median raw dt of 9.1 ms) are 1.3 % each and come out as 1 / 1; a real miss (3+ ticks at
// 120) gets its whole number. Game time is then the display's vblank count x its period: equal to wall time over any
// stretch (the tick period is re-measured against the steady clock every 10 s, within 0.5 % of the nominal rate). Rare's
// own step is kept for a frame when the count can't be trusted: after a stall over 0.1 s (Rare's cap) or when the
// game is more than two frames ahead of the counter (the counter not moving), and re-synced there.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/graphics/null_gpu.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

#include "game_pace.h"

REXCVAR_DEFINE_BOOL(pdz_test_freeze_Tue01Dec, false, "Testing",
                    "TESTING TOOL (Tue 1 Dec): the game's frame step is 1 us while on: the world stands still and the "
                    "picture keeps being drawn (screenshot comparisons of render settings on one moment)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Sat 28 Nov (1.0.3): the settings the release's startup line reports (defined in their own files).
REXCVAR_DECLARE(bool, pdz_snd_wall_cut);
REXCVAR_DECLARE(bool, pdz_snd_group_ranges);
REXCVAR_DECLARE(bool, pdz_snd_body_fall_once);
REXCVAR_DECLARE(bool, pdz_fix_round_door_wood);
REXCVAR_DECLARE(double, pdz_guard_voice_db);
REXCVAR_DECLARE(bool, pdz_snd_sniper_set);
REXCVAR_DECLARE(bool, pdz_snd_sniper_lower);
REXCVAR_DECLARE(bool, pdz_snd_sniper_idles);
REXCVAR_DECLARE(bool, pdz_fix_effects_smooth);
REXCVAR_DECLARE(bool, pdz_fix_fx_attach_smooth_Fri27Nov);
REXCVAR_DECLARE(bool, pdz_fix_fx_near_smooth_Sat28Nov);
REXCVAR_DECLARE(bool, pdz_fix_camera_motor_Fri27Nov);
REXCVAR_DECLARE(double, pdz_camera_motor_hold_s);
REXCVAR_DECLARE(bool, pdz_fix_ladder_camera_smooth);
REXCVAR_DECLARE(bool, pdz_fix_cutscene_vehicles_smooth);
REXCVAR_DECLARE(bool, pdz_fix_scripted_smooth);
REXCVAR_DECLARE(bool, pdz_fix_character_hit_sound);
REXCVAR_DECLARE(std::string, pdz_present_pacing);
REXCVAR_DECLARE(bool, pdz_vrr_Sat28Nov);
REXCVAR_DECLARE(bool, pdz_cutscene_even_steps_Sat28Nov);
REXCVAR_DECLARE(bool, pdz_snd_lantern_fire_Sat28Nov);
REXCVAR_DECLARE(double, pdz_snd_lantern_fire_glass_lowpass_Sat28Nov);
REXCVAR_DECLARE(double, pdz_snd_lantern_fire_glass_volume_Sat28Nov);
REXCVAR_DECLARE(bool, pdz_artefact_menu);

REXCVAR_DEFINE_BOOL(pdz_fixed_even_steps_Sat28Nov, true, "Render",
                    "Fixed pacing (pdz_present_pacing fixed) only: each game frame steps by the time it is shown on the "
                    "display (8.333 ms per refresh at 120 Hz, 16.667 ms at 60; a whole number of refreshes when a frame "
                    "misses one) instead of the CPU time between two frame starts, which wobbles when the game is busy "
                    "(the steady judder on Datacore / Outpost at a locked 120). Game time stays equal to wall time. "
                    "VRR and the other pacings are never affected. Off = Rare's step")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kClock = 0x82D6BFD8;  // the game's frame clock block (sub_82140500)
  constexpr uint32_t kVblank = 0x82D3DB00; // the game's vblank block: +0 counter, +8 history index (u16), +12 history
  constexpr double kRareCap = 0.1;         // sub_82140500 caps the step at 0.1 s

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void Store32(uint8_t *base, uint32_t a, uint32_t v)
  {
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
  }
  float LoadF(const uint8_t *base, uint32_t a)
  {
    const uint32_t b = Load32(base, a);
    float f;
    std::memcpy(&f, &b, 4);
    return f;
  }
  void StoreF(uint8_t *base, uint32_t a, float f)
  {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    Store32(base, a, b);
  }
  double LoadD(const uint8_t *base, uint32_t a)
  {
    const uint64_t b = (uint64_t(Load32(base, a)) << 32) | Load32(base, a + 4);
    double d;
    std::memcpy(&d, &b, 8);
    return d;
  }
  void StoreD(uint8_t *base, uint32_t a, double d)
  {
    uint64_t b;
    std::memcpy(&b, &d, 8);
    Store32(base, a, uint32_t(b >> 32));
    Store32(base, a + 4, uint32_t(b));
  }
  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  // Game thread only.
  double g_last_even_s = 0.0; // this frame's even step (s), 0 = Rare's step or not active (EvenStepS)
  bool g_last_one_frame = false; // ... and it is one frame period (the frame missed no refresh)
  bool g_synced = false;
  uint32_t g_given = 0;        // guest vblank ticks given to game time so far (wraps with the counter)
  double g_tick_s = 0.0;       // the tick period in use (nominal, then measured)
  double g_nominal_s = 0.0;
  uint32_t g_meas_ticks0 = 0;  // the 10 s measurement's start
  int64_t g_meas_ns0 = 0;
  bool g_in_level = false;
  bool g_was_active = false;
  // the 30 s check line
  int64_t g_win_ns0 = 0, g_last_ns = 0;
  double g_win_game_s = 0.0, g_win_wall_s = 0.0;
  uint64_t g_win_frames = 0, g_win_k[4] = {}, g_win_rare = 0;

  void LogWindow(const char *why)
  {
    if (g_win_frames == 0 || g_win_wall_s <= 0.0)
    {
      return;
    }
    REXLOG_INFO("pdz_fixed_even_steps_Sat28Nov: {} {:.1f} s wall: game time {:.3f} s ({:+.3f} %), {} frames: {} one "
                "frame period, {} two, {} three, {} more; {} with Rare's step (stall / counter); tick {:.4f} ms",
                why, g_win_wall_s, g_win_game_s, (g_win_game_s / g_win_wall_s - 1.0) * 100.0, g_win_frames, g_win_k[0],
                g_win_k[1], g_win_k[2], g_win_k[3], g_win_rare, g_tick_s * 1e3);
    g_win_game_s = g_win_wall_s = 0.0;
    g_win_frames = g_win_rare = 0;
    std::fill(std::begin(g_win_k), std::end(g_win_k), 0u);
  }
} // namespace

namespace pdz::fixedsteps
{
  // (Tue 1 Dec, styles job) TESTING: pdz_test_freeze_Tue01Dec: every game frame steps by 1 us, so the world stands
  // still (guards, effects, Jo) while the picture keeps being drawn: render settings can be compared on one frozen
  // moment. Rare's own writes are redone with that step, as below.
  void FreezeStep(PPCContext &ctx, uint8_t *base)
  {
    if (!REXCVAR_GET(pdz_test_freeze_Tue01Dec))
    {
      return;
    }
    const float step = 1e-6f;
    const float raw_returned = float(ctx.f1.f64);
    StoreF(base, kClock + 120, step);
    StoreD(base, kClock + 128, LoadD(base, kClock + 128) - double(raw_returned) + double(step));
    const uint32_t idx = (uint32_t(Load32(base, kVblank + 8) >> 16) + 14u) % 15u;
    StoreF(base, kVblank + 12 + 4 * idx, step);
    ctx.f1.f64 = double(step);
  }

  // After Rare's frame clock (sub_82140500) has run, on the game thread.
  void AfterFrameClock(PPCContext &ctx, uint8_t *base)
  {
    const uint32_t so = Load32(base, kClock + 0);
    const bool level = so >= 0x10000u && so < 0xF0000000u && Load32(base, so + 8) == 21;
    const bool level_start = level && !g_in_level;
    g_in_level = level;

    const double counter_hz =
        rex::graphics::null_gpu::GuestVblankHz() / double(std::max(1u, rex::graphics::null_gpu::GuestVblankDivider()));
    const uint32_t per_frame = pdz::pace::FixedVblanksPerFrame();
    const bool active = REXCVAR_GET(pdz_fixed_even_steps_Sat28Nov) && pdz::pace::FixedPacing() && per_frame > 0 &&
                        counter_hz >= 30.0 && counter_hz <= 500.0;
    const int64_t now = NowNs();
    if (level_start)
    {
      if (g_was_active)
      {
        LogWindow("at the level start, the last");
      }
      if (active)
      {
        REXLOG_INFO("pdz_fixed_even_steps_Sat28Nov: active (fixed pacing): each frame steps by the refreshes it is shown "
                    "({:.3f} ms each, a frame every {} at {:.3f} Hz), not by the CPU time between frame starts",
                    1e3 / counter_hz, per_frame, counter_hz);
      }
      else if (REXCVAR_GET(pdz_fixed_even_steps_Sat28Nov))
      {
        REXLOG_INFO("pdz_fixed_even_steps_Sat28Nov: not active in this level (pacing {}: Rare's step)",
                    pdz::pace::FixedPacing() ? "fixed but no counter rate" : "not fixed");
      }
      g_win_ns0 = now;
    }
    g_last_even_s = 0.0;
    if (!active)
    {
      if (g_was_active)
      {
        LogWindow("stopped, the last");
      }
      g_was_active = false;
      g_synced = false;
      return;
    }
    const uint32_t counter = Load32(base, kVblank + 0);
    const double nominal = 1.0 / counter_hz;
    if (!g_was_active || nominal != g_nominal_s)
    {
      g_nominal_s = g_tick_s = nominal;
      g_meas_ticks0 = counter;
      g_meas_ns0 = now;
      g_win_ns0 = now;
      g_last_ns = now;
    }
    g_was_active = true;

    // the tick period against the steady clock, every 10 s
    if (now - g_meas_ns0 >= 10'000'000'000ll)
    {
      const uint32_t ticks = counter - g_meas_ticks0;
      if (ticks > 0)
      {
        const double meas = double(now - g_meas_ns0) * 1e-9 / double(ticks);
        if (std::fabs(meas / g_nominal_s - 1.0) < 0.005)
        {
          g_tick_s = 0.5 * g_tick_s + 0.5 * meas;
        }
      }
      g_meas_ticks0 = counter;
      g_meas_ns0 = now;
    }

    const float rare = LoadF(base, kClock + 120); // Rare's step (capped at 0.1 s)
    float step = rare;
    bool rare_kept = true;
    const int64_t owed = int64_t(int32_t(counter - g_given));
    const int64_t max_ticks = int64_t(std::floor(kRareCap / g_tick_s + 1e-9));
    if (!g_synced || owed > max_ticks || owed < -2 * int64_t(per_frame))
    {
      // first frame, a stall over Rare's cap, or the game ahead of the counter by over two frames: Rare's step, re-sync
      g_given = counter;
      g_synced = true;
    }
    else
    {
      const int64_t k = std::max<int64_t>(per_frame, owed);
      g_given += uint32_t(k);
      step = float(double(k) * g_tick_s);
      rare_kept = false;
      g_last_one_frame = k == int64_t(per_frame);
      const int64_t frames = (k + per_frame / 2) / per_frame; // in frame periods, for the log
      ++g_win_k[std::clamp<int64_t>(frames, 1, 4) - 1];
    }
    if (!rare_kept)
    {
      // Rare's own writes, redone with this frame's step: +120 the step, +128 the raw-time sum (it added the raw dt),
      // the history slot it just wrote (index +8 already moved on, mod 15), and the return value.
      const float raw_returned = float(ctx.f1.f64);
      StoreF(base, kClock + 120, step);
      StoreD(base, kClock + 128, LoadD(base, kClock + 128) - double(raw_returned) + double(step));
      const uint32_t idx = (uint32_t(Load32(base, kVblank + 8) >> 16) + 14u) % 15u;
      StoreF(base, kVblank + 12 + 4 * idx, step);
      ctx.f1.f64 = double(step);
      g_last_even_s = double(step);
    }
    else
    {
      ++g_win_rare;
    }
    ++g_win_frames;
    g_win_game_s += double(step);
    g_win_wall_s += double(now - g_last_ns) * 1e-9;
    g_last_ns = now;
    if (now - g_win_ns0 >= 30'000'000'000ll)
    {
      LogWindow("last");
      g_win_ns0 = now;
    }
  }

  // Sat 28 Nov (final 1.0.3): this frame's even step in s (the refreshes it is shown x the refresh period), 0 when
  // the frame kept Rare's step or the switch is not active. Read by the cutscene step (game_pace.cpp), same frame.
  double EvenStepS() { return g_last_even_s; }
  bool EvenStepOneFrame() { return g_last_even_s > 0.0 && g_last_one_frame; }

  // At startup (game_pace.cpp ChooseAtStartup): one line with the settings the 1.0.3 release defaults set, as read.
  void LogReleaseSettings()
  {
    REXLOG_INFO("pdz_settings_now: pacing {} (even steps {}, VRR work {}); sound mix: pdz_snd_wall_cut {}, "
                "pdz_snd_group_ranges {}, pdz_snd_body_fall_once {}, pdz_fix_round_door_wood {}, pdz_guard_voice_db {:.1f}; "
                "sniper sounds set / lower / idles {} / {} / {}; cutscene effects: pdz_fix_effects_smooth {}, "
                "pdz_fix_fx_attach_smooth_Fri27Nov {}, near effects every frame (pdz_fix_fx_near_smooth_Sat28Nov) {}; camera whirr {} (hold {:.3f} s); ladder camera {}; cutscene vehicles {}; "
                "turret mount {}; character hit sound {}; cutscene even steps {}; lantern fire {} (glass low-pass {:.2f}, "
                "glass loudness {:.3f}); artefact menu {}",
                REXCVAR_GET(pdz_present_pacing), REXCVAR_GET(pdz_fixed_even_steps_Sat28Nov), REXCVAR_GET(pdz_vrr_Sat28Nov),
                REXCVAR_GET(pdz_snd_wall_cut), REXCVAR_GET(pdz_snd_group_ranges), REXCVAR_GET(pdz_snd_body_fall_once),
                REXCVAR_GET(pdz_fix_round_door_wood), REXCVAR_GET(pdz_guard_voice_db), REXCVAR_GET(pdz_snd_sniper_set),
                REXCVAR_GET(pdz_snd_sniper_lower), REXCVAR_GET(pdz_snd_sniper_idles), REXCVAR_GET(pdz_fix_effects_smooth),
                REXCVAR_GET(pdz_fix_fx_attach_smooth_Fri27Nov), REXCVAR_GET(pdz_fix_fx_near_smooth_Sat28Nov),
                REXCVAR_GET(pdz_fix_camera_motor_Fri27Nov),
                REXCVAR_GET(pdz_camera_motor_hold_s), REXCVAR_GET(pdz_fix_ladder_camera_smooth),
                REXCVAR_GET(pdz_fix_cutscene_vehicles_smooth), REXCVAR_GET(pdz_fix_scripted_smooth),
                REXCVAR_GET(pdz_fix_character_hit_sound), REXCVAR_GET(pdz_cutscene_even_steps_Sat28Nov),
                REXCVAR_GET(pdz_snd_lantern_fire_Sat28Nov), REXCVAR_GET(pdz_snd_lantern_fire_glass_lowpass_Sat28Nov),
                REXCVAR_GET(pdz_snd_lantern_fire_glass_volume_Sat28Nov), REXCVAR_GET(pdz_artefact_menu));
  }
} // namespace pdz::fixedsteps
