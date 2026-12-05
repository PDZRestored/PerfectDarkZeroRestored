// Camera per game frame (Wed 25 Nov 2026, log only: pdz_camera_frame_log). TU3 addresses.
//
// For the ladder camera question: does the view move every game frame, or only every second one, while Jo climbs and
// the player pans? Each game frame (the physics manager's update, prop_motion_rate.cpp's hook, once a frame) writes one
// 'pdz_camframe:' line: the game's frame counter (82D6BFD8 +136), the QPC time, player 1's view yaw / pitch
// (character +0x1670 / +0x1674, what the pad turns), her position, and the rendered view's eye (the first view of
// 82D69048, +948 x y z: what the picture is drawn from). Lines for pdz_camera_frame_log_s seconds after it is turned
// on, then it turns itself off.
#include <bit>
#include <chrono>
#include <cstdint>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_camera_frame_log, false, "Debug",
                    "Log only (Wed 25 Nov): one 'pdz_camframe:' line per game frame (frame counter, time, player 1's "
                    "view yaw / pitch, her position, the rendered view's eye) for pdz_camera_frame_log_s seconds")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_camera_frame_log_s, 20.0, "Debug", "pdz_camera_frame_log: how many seconds it logs")
    .range(1.0, 120.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kPlayerOne = 0x82E3C3E4, kViews = 0x82D69048;
  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LoadF(const uint8_t *base, uint32_t a) { return std::bit_cast<float>(Load32(base, a)); }
  bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return a >= 0x10000u && (a & 3u) == 0 && pdz::guestmem::Ok(base, a, n); }
  bool g_on = false;
  std::chrono::steady_clock::time_point g_until{};
} // namespace

namespace pdz::camlog
{
  void Tick(PPCContext &, uint8_t *base)
  {
    const bool want = REXCVAR_GET(pdz_camera_frame_log);
    const auto now = std::chrono::steady_clock::now();
    if (want && !g_on)
    {
      g_on = true;
      g_until = now + std::chrono::milliseconds(int(1000.0 * REXCVAR_GET(pdz_camera_frame_log_s)));
    }
    if (!want)
    {
      g_on = false;
      return;
    }
    if (now > g_until)
    {
      rex::cvar::SetFlagByName("pdz_camera_frame_log", "false");
      g_on = false;
      return;
    }
    const uint32_t c = Ok(base, kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
    const uint32_t view = Ok(base, kViews, 4) ? Load32(base, kViews) : 0;
    if (!Ok(base, c, 0x1D80) || !Ok(base, view, 960))
      return;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    // (overnight Tue 1 Dec, the roll-out camera): the cover state +0x1CA4, the stance height +0x1684 (< 0 crouched),
    // the roll timer +0xF14 (> 0 rolling) and the cover camera blend +0x1CA0
    REXLOG_INFO("pdz_camframe: frame {} qpc {} yaw {:.4f} pitch {:.4f} pos {:.1f} {:.1f} {:.1f} eye {:.1f} {:.1f} {:.1f} cover {} "
                "stance {:.2f} roll {:.3f} blend {:.3f}",
                Load32(base, kGame + 136), q.QuadPart, LoadF(base, c + 0x1670), LoadF(base, c + 0x1674), LoadF(base, c + 48),
                LoadF(base, c + 52), LoadF(base, c + 56), LoadF(base, view + 948), LoadF(base, view + 952), LoadF(base, view + 956),
                Load32(base, c + 0x1CA4), LoadF(base, c + 0x1684), LoadF(base, c + 0xF14), LoadF(base, c + 0x1CA0));
  }
} // namespace pdz::camlog
