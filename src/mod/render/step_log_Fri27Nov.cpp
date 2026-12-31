// Fri 27 Nov evening (VRR skipping): pdz_step_log_Fri27Nov, log only, default off. One 'Z' row per game frame in the
// SDK's frame_pacing.csv (needs --frame_pacing_log=true), so each frame's game time step can be set against the time
// it is on screen (the 'P' present rows and 'D' shown rows of the same file, same clock).
//
// The game's frame clock: sub_82140500 (once per frame on the game thread, at the start of the frame's update) reads
// the CPU timebase and writes the frame's dt at 82D6BFD8 +120 (float s, capped at 0.1), the frame counter +136. The
// hook below runs after it and writes the row:
//   Z, t (steady clock, the time this frame's dt was sampled), a = frame counter, b = dt ns,
//   c = the previous frame's cutscene step ns (pdz::pace::LastCutsceneStep, f31 of sub_8221ED68; 0 = none),
//   d = flags: 1 the previous frame had a cutscene update, 2 that update was "behind its clock" (catch-up step),
//       4 in a level (state 21),
//   e = the guest vblank counter (82D3DB00 +0),
//   f = 82D3DB00 +108 (vblanks of the last frame) | +144 (Rare's adaptive extra wait) << 8 | the wait's on byte
//       82E2F30C << 16 | +104 (vblanks since the gate) << 24.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ui/frame_pacing.h>
#include <rex/graphics/null_gpu.h>
#include <atomic>
#include "native/native_streamline_Sat05Dec.h"
#include "../hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)

#include "game_pace.h"

REXCVAR_DEFINE_BOOL(pdz_step_log_Fri27Nov, false, "Render",
                    "Log only: one 'Z' row per game frame in frame_pacing.csv (needs frame_pacing_log): the frame's "
                    "game time step (and the cutscene step) beside the presents, to count frames whose step doesn't "
                    "match their time on screen")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Test only (part 4, the can't-keep-up case without touching the display): each game frame starts no sooner than
// pdz_test_frame_ms_Fri27Nov after the previous one (a frame-time floor: 10 = 100 fps, 11.1 = 90, 13.9 = 72), plus up
// to pdz_test_frame_jitter_ms_Fri27Nov ms more (a fixed pseudo-random sequence), as if the frame's work took longer.
// The wait is before the game's clock reads the timebase, so its dt includes it, as a slow frame's does. Default 0.
REXCVAR_DEFINE_DOUBLE(pdz_test_frame_ms_Fri27Nov, 0.0, "Testing",
                      "Test only: the game's frames take at least this many ms (100 fps = 10, 90 = 11.1, 72 = 13.9), to "
                      "measure pacing below the cap without touching the display. 0 = off")
    .range(0.0, 50.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_test_frame_jitter_ms_Fri27Nov, 0.0, "Testing",
                      "Test only: each game frame waits up to this many ms more (pseudo-random), uneven frame times as "
                      "on a PC that can't keep up. 0 = off")
    .range(0.0, 30.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Fri 27 Nov evening (VRR gameplay skipping): pdz_vrr_even_steps_Fri27Nov (OFF, an experiment that measured worse; only with
// pdz_present_pacing vrr in a level at its cap): each frame is presented a steady latency after the moment the game
// read its clock for it (the SDK's vrr_even_present on the game clock), instead of on an even grid of its own. Under
// VRR the display shows a frame when it is presented, so the frames are then as far apart on screen as the moments of
// the game they show. The clock read's time goes with the frame: pushed at its Swap (game thread), taken where the
// frame is handed to the presenter (the native Swap, on the record thread when that is on). Fixed pacing never reads it.
REXCVAR_DEFINE_BOOL(pdz_vrr_even_steps_Fri27Nov, false, "Render",
                    "EXPERIMENT, off (Fri 27 Nov evening: measured worse than the default): VRR (pdz_present_pacing vrr) "
                    "only: each frame is presented a steady time after the moment of the game it shows (the game's "
                    "clock read), after waiting for its GPU work. The wait sits inside the native renderer's lock and "
                    "the presenter's paint lock, so it stalls the game thread and the window's input thread: the mouse "
                    "turn's error over 1 ms rose from 5 to 11-14 a second. Needs a present thread that waits outside "
                    "those locks. Off = the even present grid (vrr_even_present). Fixed pacing is never affected")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Fri 27 Nov night (VRR night job): 'A' rows with pdz_step_log_Fri27Nov: at each frame's clock read, player 1's view
// as the previous frame's look update (sub_825B3AC0, on foot) left it: a = the game's frame counter, b = yaw (float
// bits, degrees), c = pitch (float bits), d = us since that look update, e = the look update's player.
// Fri 27 Nov night (VRR night job): pdz_vrr_present_thread_Fri27Nov (on; does anything only with pdz_present_pacing
// vrr in a level at its cap): the SDK presenter's present thread (vrr_even_Fri27Nov.inc) takes each frame from the
// record thread, waits for its GPU work (a fence event) and presents it a steady latency after the moment the game read
// its clock for it, outside the render and paint locks: under VRR a frame is then on screen as far from the next as
// the moments of the game they show, at the cap and below it, and nothing the game or input threads do waits on it.
// Fixed pacing never uses it.
REXCVAR_DEFINE_BOOL(pdz_vrr_present_thread_Fri27Nov, true, "Render",
                    "VRR (pdz_present_pacing vrr) only: each frame is shown a steady time after the moment of the game "
                    "it shows: a present thread waits for the frame's GPU work and presents it then, without holding up "
                    "the game, the renderer or the input. Fixes the uneven motion while the camera turns under VRR "
                    "(at the 117 cap and below it). Off = the even present grid (Fri 27 Nov). Fixed pacing is never "
                    "affected")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Fri 27 Nov night (approach C): pdz_vrr_gpu_gate_Fri27Nov (on; only while the VRR present thread is active): before
// the game reads its clock for frame k + 1 it waits until the GPU has finished frame k - 1 (null_gpu::WaitGpuFrames, the
// present thread's fence, at most 50 ms); frame k may still be on the GPU. The GPU then never runs a frame
// behind: the clock-to-screen time stays at one frame's work instead of flipping between ~11 and ~18 ms whenever the GPU
// queue grows by a frame (the VRR judder's main cause, Mansion / Trinity at 4K). A frame that waits takes the wait into
// its dt, as a slow frame does.
REXCVAR_DEFINE_BOOL(pdz_vrr_gpu_gate_Fri27Nov, false, "Render",
                    "VRR (pdz_present_pacing vrr) with pdz_vrr_present_thread_Fri27Nov only: a new game frame starts "
                    "only once the GPU has finished the frame before the last, so the time from the game's moment to the "
                    "screen stays the same instead of jumping by a GPU frame (the judder while turning). Off = the GPU "
                    "may run a frame behind")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Fri 27 Nov night: pdz_vrr_record_gate_Fri27Nov (on; only while the VRR present thread is active): the clock-to-screen
// time flipped between ~11 and ~17 ms because the record thread (pdz_native_record_thread) may run one frame behind the
// game thread and, once behind, stays behind (Mansion at 4K: the frame reached the presenter 15 ms after its clock
// instead of 9). Before the game reads its clock for frame k + 1 it waits until the record thread has reached Swap k
// (the native Swap took that frame's clock: the clock ring's read count catches up with its write count); in the short
// mode it already has, so no wait; after a slow frame the pipeline drops back at once instead of staying a frame deep.
REXCVAR_DEFINE_BOOL(pdz_vrr_record_gate_Fri27Nov, true, "Render",
                    "VRR (pdz_present_pacing vrr) with pdz_vrr_present_thread_Fri27Nov only: a new game frame starts "
                    "only once the renderer's record thread has finished the frame before, so the time from the "
                    "game's moment to the screen stays the same instead of jumping by a frame (the judder while "
                    "turning). Off = the record thread may run a frame behind")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_vrr_gpu_gate_log_Fri27Nov, false, "Debug",
                    "Log only: every 10 s, how often and how long pdz_vrr_gpu_gate_Fri27Nov waited")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Sat 28 Nov night: pdz_vrr_frame_floor_Sat28Nov (on; only while the VRR present thread is active). A display under
// VRR can't show two frames closer together than its fastest refresh (8.33 ms at 120 Hz). At the 117 cap 4-7 % of the
// game's frames started sooner than that after the one before (its vblank timer's jitter), and 7-9 % of the presents
// came sooner: each such frame waited in the display's flip queue and pushed the frames after it back, a backlog of
// up to ~4 ms that drains only 0.2 ms a frame at 117 (the turn on screen out of step with the game for 10-20 frames).
// DXGI's frame statistics don't show it (their shown times under VRR follow the presents, and 40 % are missing); the
// display's own vblanks (IDXGIOutput::WaitForVBlank) do. Now each frame starts (reads its clock) no sooner than one
// fastest refresh + pdz_vrr_frame_floor_margin_ms_Sat28Nov after the one before; the present thread presents each a
// steady time after its clock read, so the presents are as far apart. The wait counts in the frame's own time, as a
// slow frame's does; the average rate stays the cap. Off = exactly the Fri 27 Nov night behaviour. (Tried and dropped
// the same night: the present thread also holding each present that long after its previous one: after one early
// frame every following frame was held, a backlog that drained even slower than the display's own.)
// Sat 28 Nov night: pdz_vrr_Sat28Nov, the one switch for all of the Sat 28 Nov night VRR changes (on): off = exactly
// the Fri 27 Nov night build's VRR (present thread + record gate as they were). Each change also has its own switch:
// pdz_vrr_frame_floor_Sat28Nov (below) and pdz_vrr_mouse_clock_Sat28Nov (mouse_look.cpp); the SDK presenter's
// pdz_vrr_drop_late_Sat28Nov (an experiment, off) needs the display period this file hands it.
REXCVAR_DEFINE_BOOL(pdz_vrr_Sat28Nov, true, "Render",
                    "VRR (pdz_present_pacing vrr) only: the Sat 28 Nov night changes (no frame sooner than the display "
                    "can show it; the mouse turn taken at each frame's own moment). Off = exactly the Fri 27 Nov night "
                    "VRR")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_vrr_frame_floor_Sat28Nov, true, "Render",
                    "VRR (pdz_present_pacing vrr) with pdz_vrr_present_thread_Fri27Nov only: no frame starts sooner "
                    "after the one before than the display's fastest refresh (8.33 ms at 120 Hz) plus "
                    "a small margin, so no frame has to wait for the display and push the next ones back (the uneven "
                    "turn at the 117 cap). Off = as on Fri 27 Nov night")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_vrr_frame_floor_margin_ms_Sat28Nov, 0.12, "Render",
                      "pdz_vrr_frame_floor_Sat28Nov's margin over the display's fastest refresh, ms")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82140500);
namespace pdz::fixedsteps
{
  void AfterFrameClock(PPCContext &ctx, uint8_t *base); // fixed_steps_Sat28Nov.cpp
  void FreezeStep(PPCContext &ctx, uint8_t *base);      // fixed_steps_Sat28Nov.cpp (pdz_test_freeze_Tue01Dec)
}

namespace
{
  constexpr uint32_t kClock = 0x82D6BFD8;
  constexpr uint32_t kVblank = 0x82D3DB00;
  constexpr uint32_t kAdaptiveWaitFlag = 0x82E2F30C;

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  uint64_t g_last_cs_calls = 0;
  std::atomic<int64_t> g_clock_ns{0};            // the steady time of the game's last clock read
  std::atomic<int64_t> g_clock_prev_ns{0};       // Sat 28 Nov night: the one before it
  int64_t g_clock_pushed_ns = 0;                 // the clock read the last Swap took
  uint64_t g_clock_swap_late = 0;                // Swaps that came after the next frame's clock read
  std::atomic<uint32_t> g_look_owner{0};
  std::atomic<int64_t> g_look_ns{0};
  std::atomic<int64_t> g_clock_ring[16] = {};    // pushed at each Swap, taken at the native Swap
  std::atomic<uint64_t> g_ring_w{0}, g_ring_r{0};
  int64_t g_floor_last_ns = 0;
  uint32_t g_jitter_lcg = 12345u;
  uint64_t g_vfloor_frames = 0, g_vfloor_waits = 0; // Sat 28 Nov night: pdz_vrr_frame_floor_Sat28Nov (log figures)
  double g_vfloor_wait_ms = 0.0;
  int64_t g_vfloor_log_ns = 0;

  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  void TestFrameFloor()
  {
    const double floor_ms = REXCVAR_GET(pdz_test_frame_ms_Fri27Nov);
    const double jitter_ms = REXCVAR_GET(pdz_test_frame_jitter_ms_Fri27Nov);
    if (floor_ms <= 0.0 && jitter_ms <= 0.0)
    {
      g_floor_last_ns = 0;
      return;
    }
    int64_t extra = 0;
    if (jitter_ms > 0.0)
    {
      g_jitter_lcg = g_jitter_lcg * 1664525u + 1013904223u;
      extra = int64_t(double(g_jitter_lcg >> 8) / double(1u << 24) * jitter_ms * 1e6);
    }
    const int64_t now = NowNs();
    int64_t target = g_floor_last_ns ? g_floor_last_ns + int64_t(floor_ms * 1e6) + extra : now + extra;
    if (target < now)
    {
      target = now + (floor_ms > 0.0 ? 0 : extra);
    }
    for (int64_t remaining; (remaining = target - NowNs()) > 0;)
    {
      if (remaining > 2'000'000)
      {
        std::this_thread::sleep_for(std::chrono::microseconds((remaining - 1'500'000) / 1000));
      }
      else
      {
        std::this_thread::yield();
      }
    }
    g_floor_last_ns = NowNs();
  }
} // namespace

// (Sat 19 Dec, round 6) Rare's mode (path tracing off), in a level: one line a second with the longest frame in it, from the game's own
// clock reads (one a frame). Log only.
REXCVAR_DEFINE_BOOL(pdz_rare_pace_log_Sat19Dec, true, "Debug",
                    "Log only: in Rare's mode (path tracing off) one line a second in a level: how many frames, the mean and the longest, "
                    "and how many took over 1.5 times the mean")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace pdz::native::pt
{
  bool FullOn();
}
static void RarePace(const uint8_t *base)
{
  static int64_t s_last = 0, s_from = 0;
  static float s_ms[512];
  static uint32_t s_n = 0;
  const int64_t now = g_clock_ns.load(std::memory_order_relaxed), was = s_last;
  s_last = now;
  const uint32_t so = Load32(base, kClock + 0);
  const bool level = so >= 0x10000u && so < 0xF0000000u && Load32(base, so + 8) == 21;
  if (!level || pdz::native::pt::FullOn() || !REXCVAR_GET(pdz_rare_pace_log_Sat19Dec) || !was || now - was > 2'000'000'000ll)
  {
    s_n = 0;
    s_from = now;
    return;
  }
  if (s_n < 512)
  {
    s_ms[s_n++] = float(double(now - was) * 1e-6);
  }
  if (now - s_from < 1'000'000'000ll || s_n == 0)
  {
    return;
  }
  float sum = 0.0f, most = 0.0f;
  for (uint32_t i = 0; i < s_n; ++i)
  {
    sum += s_ms[i];
    most = std::max(most, s_ms[i]);
  }
  const float mean = sum / float(s_n);
  uint32_t late = 0;
  for (uint32_t i = 0; i < s_n; ++i)
  {
    late += s_ms[i] > 1.5f * mean ? 1u : 0u;
  }
  REXLOG_INFO("pdz_rare_pace: Rare's mode, 1 s: {} frames, mean {:.2f} ms, longest {:.2f} ms, {} over 1.5x the mean", s_n, mean, most, late);
  s_n = 0;
  s_from = now;
}

REX_HOOK_RAW(sub_82140500)
{
  TestFrameFloor();
  if (REXCVAR_GET(pdz_vrr_record_gate_Fri27Nov) && REXCVAR_GET(pdz_vrr_present_thread_Fri27Nov) &&
      rex::graphics::null_gpu::PresentThread() && rex::graphics::null_gpu::GuestVblankCapHz() >= 30.0)
  {
    static uint64_t s_frames = 0, s_waits = 0;
    static int64_t s_wait_us = 0, s_max_us = 0, s_log_ns = 0;
    const uint64_t want = g_ring_w.load(std::memory_order_acquire);
    if (g_ring_r.load(std::memory_order_acquire) < want)
    {
      const int64_t t0 = NowNs(), limit = t0 + 20'000'000;
      while (g_ring_r.load(std::memory_order_acquire) < want && NowNs() < limit)
      {
        std::this_thread::yield();
      }
      const int64_t us = (NowNs() - t0) / 1000;
      ++s_waits;
      s_wait_us += us;
      s_max_us = std::max(s_max_us, us);
    }
    ++s_frames;
    if (REXCVAR_GET(pdz_vrr_gpu_gate_log_Fri27Nov))
    {
      const int64_t now = NowNs();
      if (now >= s_log_ns)
      {
        if (s_log_ns)
        {
          REXLOG_INFO("pdz_vrr_record_gate: last 10 s: {} frames, {} waited for the record thread (mean {:.2f} ms, "
                      "longest {:.2f} ms)",
                      s_frames, s_waits, s_waits ? double(s_wait_us) / 1000.0 / double(s_waits) : 0.0,
                      double(s_max_us) / 1000.0);
        }
        s_frames = s_waits = 0;
        s_wait_us = s_max_us = 0;
        s_log_ns = now + 10'000'000'000ll;
      }
    }
  }
  if (REXCVAR_GET(pdz_vrr_gpu_gate_Fri27Nov) && REXCVAR_GET(pdz_vrr_present_thread_Fri27Nov))
  {
    static uint64_t s_frames = 0, s_waits = 0;
    static int64_t s_wait_us = 0, s_max_us = 0, s_log_ns = 0;
    // the frame two Swaps back (frame k - 1 when frame k + 1 starts): its GPU work done
    const uint64_t pushed = g_ring_w.load(std::memory_order_relaxed);
    const int64_t prev2 = pushed >= 2 ? g_clock_ring[(pushed - 2) & 15].load(std::memory_order_relaxed) : 0;
    const int64_t w = rex::graphics::null_gpu::WaitGpuFrames(prev2, 50);
    if (w >= 0)
    {
      ++s_frames;
      if (w > 0)
      {
        ++s_waits;
        s_wait_us += w;
        s_max_us = std::max(s_max_us, w);
      }
    }
    if (REXCVAR_GET(pdz_vrr_gpu_gate_log_Fri27Nov))
    {
      const int64_t now = NowNs();
      if (now >= s_log_ns)
      {
        if (s_log_ns && s_frames)
        {
          REXLOG_INFO("pdz_vrr_gpu_gate: last 10 s: {} frames, {} waited for the GPU (mean {:.2f} ms, longest {:.2f} ms)",
                      s_frames, s_waits, s_waits ? double(s_wait_us) / 1000.0 / double(s_waits) : 0.0,
                      double(s_max_us) / 1000.0);
        }
        s_frames = s_waits = 0;
        s_wait_us = s_max_us = 0;
        s_log_ns = now + 10'000'000'000ll;
      }
    }
  }
  // Sat 28 Nov night: pdz_vrr_frame_floor_Sat28Nov (after the record gate: the floor is from the last clock read)
  {
    const bool thread = REXCVAR_GET(pdz_vrr_Sat28Nov) && REXCVAR_GET(pdz_vrr_present_thread_Fri27Nov) &&
                        rex::graphics::null_gpu::PresentThread() && rex::graphics::null_gpu::GuestVblankCapHz() >= 30.0;
    const double display_hz = pdz::pace::VrrDisplayHz();
    // the display's fastest refresh, for the present thread's late-frame rule (0 = the rule off)
    rex::graphics::null_gpu::SetVrrDisplayPeriodNs(thread && display_hz >= 30.0 ? int64_t(1e9 / display_hz) : 0);
    const bool active = thread && REXCVAR_GET(pdz_vrr_frame_floor_Sat28Nov);
    if (active && display_hz >= 30.0)
    {
      const int64_t min_ns = int64_t(1e9 / display_hz + REXCVAR_GET(pdz_vrr_frame_floor_margin_ms_Sat28Nov) * 1e6);
      const int64_t last = g_clock_ns.load(std::memory_order_relaxed);
      const int64_t target = last + min_ns;
      ++g_vfloor_frames;
      if (last && NowNs() < target && target - NowNs() < 4 * min_ns)
      {
        const int64_t t0 = NowNs();
        for (int64_t remaining; (remaining = target - NowNs()) > 0;)
        {
          if (remaining > 2'000'000)
          {
            std::this_thread::sleep_for(std::chrono::microseconds((remaining - 1'500'000) / 1000));
          }
          else
          {
            std::this_thread::yield();
          }
        }
        ++g_vfloor_waits;
        g_vfloor_wait_ms += double(NowNs() - t0) * 1e-6;
      }
      if (REXCVAR_GET(pdz_vrr_gpu_gate_log_Fri27Nov))
      {
        const int64_t now = NowNs();
        if (now >= g_vfloor_log_ns)
        {
          if (g_vfloor_log_ns)
          {
            REXLOG_INFO("pdz_vrr_frame_floor: last 10 s: {} frames, {} started later to keep {:.3f} ms from the one "
                        "before (mean wait {:.3f} ms); {} Swaps after the next frame's clock read (took the one before)",
                        g_vfloor_frames, g_vfloor_waits, double(min_ns) * 1e-6,
                        g_vfloor_waits ? g_vfloor_wait_ms / double(g_vfloor_waits) : 0.0, g_clock_swap_late);
            g_clock_swap_late = 0;
          }
          g_vfloor_frames = g_vfloor_waits = 0;
          g_vfloor_wait_ms = 0.0;
          g_vfloor_log_ns = now + 10'000'000'000ll;
        }
      }
    }
  }
  pdz::native::streamline::FrameStart(); // (Sat 5 Dec) Reflex's wait, before the game reads its clock
  __imp__sub_82140500(ctx, base);
  // Sat 28 Nov: pdz_fixed_even_steps_Sat28Nov (fixed pacing: the step = the refreshes the frame is shown), before
  // anything below reads the step
  pdz::fixedsteps::AfterFrameClock(ctx, base);
  pdz::fixedsteps::FreezeStep(ctx, base);
  g_clock_prev_ns.store(g_clock_ns.load(std::memory_order_relaxed), std::memory_order_relaxed);
  g_clock_ns.store(NowNs(), std::memory_order_relaxed);
  pdz::native::streamline::FrameClock(g_clock_ns.load(std::memory_order_relaxed));
  RarePace(base);
  rex::graphics::null_gpu::SetPresentOnFrameClock(REXCVAR_GET(pdz_vrr_even_steps_Fri27Nov));
  rex::graphics::null_gpu::SetPresentThread(REXCVAR_GET(pdz_vrr_present_thread_Fri27Nov));
  if (!REXCVAR_GET(pdz_step_log_Fri27Nov) || !rex::ui::frame_pacing::Enabled())
  {
    return;
  }
  const uint32_t dt_bits = Load32(base, kClock + 120);
  float dt = 0.0f;
  std::memcpy(&dt, &dt_bits, 4);
  const uint32_t frames = Load32(base, kClock + 136);
  const uint32_t so = Load32(base, kClock + 0);
  const bool level = so >= 0x10000u && so < 0xF0000000u && Load32(base, so + 8) == 21;
  uint64_t calls = 0, cs_ns = 0, flags = level ? 4u : 0u;
  uint32_t picture = 0, clock = 0;
  double step_s = 0.0, sound_ms = 0.0;
  if (pdz::pace::LastCutsceneStep(calls, picture, clock, step_s, sound_ms) && calls != g_last_cs_calls)
  {
    flags |= 1u;
    if (uint32_t(clock + 66u) > picture)
    {
      flags |= 2u;
    }
    cs_ns = step_s > 0.0 ? uint64_t(step_s * 1e9 + 0.5) : 0u;
  }
  g_last_cs_calls = calls;
  const uint64_t waits = uint64_t(Load32(base, kVblank + 108) & 0xFFu) | (uint64_t(Load32(base, kVblank + 144) & 0xFFu) << 8) |
                         (uint64_t(base[kAdaptiveWaitFlag]) << 16) | (uint64_t(Load32(base, kVblank + 104) & 0xFFu) << 24);
  if (const uint32_t owner = g_look_owner.load(std::memory_order_relaxed);
      owner >= 0x10000u && owner < 0xC0000000u && (owner & 3u) == 0)
  {
    const int64_t look_ns = g_look_ns.load(std::memory_order_relaxed);
    rex::ui::frame_pacing::Record(rex::ui::frame_pacing::Event('A'), frames, Load32(base, owner + 5744),
                                  Load32(base, owner + 5748),
                                  look_ns ? uint64_t(std::max<int64_t>(0, NowNs() - look_ns) / 1000) : 0u, owner);
  }
  rex::ui::frame_pacing::Record(rex::ui::frame_pacing::Event('Z'), frames,
                                dt > 0.0f ? uint64_t(double(dt) * 1e9 + 0.5) : 0u, cs_ns, flags,
                                Load32(base, kVblank + 0), waits);
}

namespace pdz::steps
{
  // Sat 28 Nov night: the steady time of the game's last clock read (the frame being made), and whether the VRR
  // present thread is active (pdz_present_pacing vrr in a level at its cap, the switch on).
  int64_t FrameClockNs() { return g_clock_ns.load(std::memory_order_relaxed); }
  bool VrrSat28NovOn() { return REXCVAR_GET(pdz_vrr_Sat28Nov); }
  bool VrrThreadActive()
  {
    return REXCVAR_GET(pdz_vrr_present_thread_Fri27Nov) && rex::graphics::null_gpu::PresentThread() &&
           rex::graphics::null_gpu::GuestVblankCapHz() >= 30.0 &&
           rex::graphics::null_gpu::GetPresentPacing() == rex::graphics::null_gpu::PresentPacing::kImmediate;
  }
  // The game thread's Swap (shadow_hooks.cpp, sub_826DF960): this frame's clock read goes with it.
  void PushFrameClock()
  {
    const uint64_t w = g_ring_w.load(std::memory_order_relaxed);
    int64_t clock = g_clock_ns.load(std::memory_order_relaxed);
    // Sat 28 Nov night (pdz_vrr_Sat28Nov): the game's Swap of frame k sometimes comes just after its clock read for
    // frame k + 1 (Trinity Escape at the cap: 'Z' 0.1 ms before 'W', then for frames on end): the newest clock read
    // is then the next frame's, and the frame went to the present thread 2 ms "old", was shown at once and the
    // frames after it backed up on the display. A clock read under 2 ms before the Swap, with the one before it
    // not yet taken by a Swap, is the next frame's: this Swap takes the one before.
    if (REXCVAR_GET(pdz_vrr_Sat28Nov) && VrrThreadActive())
    {
      const int64_t prev = g_clock_prev_ns.load(std::memory_order_relaxed);
      if (clock && prev && prev != g_clock_pushed_ns && NowNs() - clock < 2'000'000)
      {
        clock = prev;
        ++g_clock_swap_late;
      }
    }
    g_clock_pushed_ns = clock;
    g_clock_ring[w & 15].store(clock, std::memory_order_relaxed);
    g_ring_w.store(w + 1, std::memory_order_release);
    pdz::native::streamline::GameDone(clock);
  }
  // The native Swap (native_present.cpp OnSwap, before the frame is handed to the presenter): its clock read.
  void PopFrameClock()
  {
    const uint64_t w = g_ring_w.load(std::memory_order_acquire);
    uint64_t r = g_ring_r.load(std::memory_order_relaxed);
    if (r >= w)
    {
      rex::graphics::null_gpu::SetFrameClockNs(0); // (nothing pushed: unknown)
      return;
    }
    if (w - r > 8)
    {
      r = w - 1; // (fallen behind: the newest)
    }
    rex::graphics::null_gpu::SetFrameClockNs(g_clock_ring[r & 15].load(std::memory_order_relaxed));
    g_ring_r.store(r + 1, std::memory_order_relaxed);
  }
} // namespace pdz::steps

namespace pdz::steps
{
  // The gameplay look update (look_tuning.cpp, on foot): player 1's view and when it was updated (log only).
  void NoteLook(uint32_t owner)
  {
    if (!REXCVAR_GET(pdz_step_log_Fri27Nov))
      return;
    g_look_owner.store(owner, std::memory_order_relaxed);
    g_look_ns.store(NowNs(), std::memory_order_relaxed);
  }
} // namespace pdz::steps
