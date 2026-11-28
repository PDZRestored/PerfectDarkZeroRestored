// Which values step at 30 Hz during the game's scripted moves (Thu 26 Nov 2026; log only, pdz_scripted_scan). TU3.
//
// While pdz_scripted_scan is on, after each update of player 1's camera manager (Rare's 8220C0D8, once a game frame,
// the hook in counter_op_spectate_Sat21Nov.cpp) every 4-byte word of five blocks is compared with the frame before:
// her character (0..0x1A00), her camera manager (character +0x19A4, 0..0x600), her mover (from pdz_mount_log's
// record, 0..0x300), her body's model instance (character +0x48, 0..0x400) and the first view (82D69048, 0..0x400).
// When the switch goes off, a report: for each block the floats that changed on about one frame in N (N = the frame
// rate / 30: a value Rare updates at 30 Hz) and how many change every frame. Each listed word: offset, the share of
// frames it changed in, its first / last value.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "guest_readable_Sat21Nov.h"
#include "render/game_pace.h" // EffectiveHz

REXCVAR_DEFINE_BOOL(pdz_scripted_scan, false, "Debug",
                    "Log only (Thu 26 Nov): while on, which of player 1's character / camera manager / mover / body "
                    "instance / view words change only every few frames (Rare's 30 Hz values); the report is written "
                    "when it is turned off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::mountlog
{
  uint32_t MoverOf(uint32_t character); // mount_log_Tue24Nov.cpp (with pdz_mount_log on)
}

namespace
{
  constexpr uint32_t kPlayerOne = 0x82E3C3E4, kViews = 0x82D69048, kManagerOf = 0x19A4, kBodyInstance = 0x48;
  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float AsF(uint32_t v)
  {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  struct Block
  {
    const char *name;
    uint32_t size;
    uint32_t addr = 0;
    std::vector<uint32_t> last, first, changes;
    std::vector<uint8_t> run; // (unused)
    uint32_t frames = 0;
  };
  Block g_blocks[8] = {{"character", 0x1A00}, {"camera manager", 0x600}, {"mover", 0x300}, {"body instance", 0x400}, {"view", 0x400},
                       {"animation controller", 0x200}, {"controller +4 object", 0x400}, {"root-motion layer", 0x140}};
  uint32_t g_ctrl = 0, g_layer = 0;
  bool g_on = false;
  uint32_t g_hz = 0;

  void Report()
  {
    const double want = g_hz ? 30.0 / double(g_hz) : 0.5;
    REXLOG_INFO("pdz_scripted_scan: report ({} Hz game frames; a 30 Hz value changes on {:.2f} of them)", g_hz, want);
    for (Block &b : g_blocks)
    {
      if (b.frames < 20)
      {
        REXLOG_INFO("pdz_scripted_scan: {}: {} frames only", b.name, b.frames);
        continue;
      }
      std::string tick, every;
      int n_tick = 0, n_every = 0, n_other = 0;
      for (size_t i = 0; i < b.changes.size(); ++i)
      {
        const double r = double(b.changes[i]) / double(b.frames - 1);
        const float f0 = AsF(b.first[i]), f1 = AsF(b.last[i]);
        const bool is_float = std::isfinite(f0) && std::isfinite(f1) && std::fabs(f0) < 1e7f && std::fabs(f1) < 1e7f &&
                              (std::fabs(f0) > 1e-6f || std::fabs(f1) > 1e-6f);
        if (b.changes[i] < 6 || !is_float)
          continue;
        if (r > 0.9)
        {
          ++n_every;
          if (n_every <= 40)
            every += fmt::format(" +{:X}({:.0f}..{:.0f})", i * 4, f0, f1);
        }
        else if (std::fabs(r - want) < 0.12)
        {
          ++n_tick;
          if (n_tick <= 80)
            tick += fmt::format(" +{:X}[{:.2f}]({:.1f}..{:.1f})", i * 4, r, f0, f1);
        }
        else
          ++n_other;
      }
      REXLOG_INFO("pdz_scripted_scan: {} {:08X}, {} frames: {} float(s) change at about 30 Hz:{}", b.name, b.addr, b.frames, n_tick, tick);
      REXLOG_INFO("pdz_scripted_scan: {} {:08X}: {} float(s) change every frame (first 40):{}; {} other changing", b.name, b.addr,
                  n_every, every, n_other);
    }
  }
} // namespace

REX_EXTERN(sub_821EB640); // the layer object of an animation's layer list (list, index)
namespace pdz::sscan
{
  // mount_step_Tue24Nov.cpp's hook of the root-motion read (sub_821EA010), a player's animation-driven move: the
  // controller and its layer object (as Rare's routine finds it: [controller + 4] + 12, layer index).
  void OnRootMotion(PPCContext &ctx, uint8_t *base, uint32_t mover, uint32_t controller, uint32_t layer_index)
  {
    if (!REXCVAR_GET(pdz_scripted_scan) || !pdz::guestmem::Ok(base, controller, 8))
      return;
    const uint32_t obj = Load32(base, controller + 4);
    if (!pdz::guestmem::Ok(base, obj, 16))
      return;
    g_ctrl = controller;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = obj + 12;
    frame.ctx.r4.u64 = layer_index;
    sub_821EB640(frame.ctx, base);
    g_layer = frame.ctx.r3.u32;
    (void)mover;
  }

  void OnCameraUpdate(const uint8_t *base, uint32_t manager)
  {
    const bool want = REXCVAR_GET(pdz_scripted_scan);
    if (!want)
    {
      if (g_on)
      {
        g_on = false;
        Report();
      }
      return;
    }
    const uint32_t ch = pdz::guestmem::Ok(base, kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
    if (!pdz::guestmem::Ok(base, ch, 0x1A00) || Load32(base, ch + kManagerOf) != manager)
      return;
    if (!g_on)
    {
      g_on = true;
      g_hz = pdz::pace::EffectiveHz();
      for (Block &b : g_blocks)
        b.addr = 0, b.frames = 0;
    }
    const uint32_t view = pdz::guestmem::Ok(base, kViews, 4) ? Load32(base, kViews) : 0;
    const uint32_t ctrl_obj = g_ctrl && pdz::guestmem::Ok(base, g_ctrl, 8) ? Load32(base, g_ctrl + 4) : 0;
    const uint32_t addrs[8] = {ch, manager, pdz::mountlog::MoverOf(ch), Load32(base, ch + kBodyInstance), view, g_ctrl, ctrl_obj, g_layer};
    // Only the frames of the move: her place (+48) or her mover's feet (+360) differ from the frame before.
    static uint32_t s_prev[6] = {};
    const uint32_t mv = addrs[2];
    const uint32_t now[6] = {Load32(base, ch + 48), Load32(base, ch + 52), Load32(base, ch + 56),
                             mv && pdz::guestmem::Ok(base, mv, 0x170) ? Load32(base, mv + 360) : 0u,
                             mv && pdz::guestmem::Ok(base, mv, 0x170) ? Load32(base, mv + 364) : 0u,
                             mv && pdz::guestmem::Ok(base, mv, 0x170) ? Load32(base, mv + 368) : 0u};
    const bool active = std::memcmp(now, s_prev, sizeof(now)) != 0;
    std::memcpy(s_prev, now, sizeof(now));
    if (!active)
      return;
    for (int k = 0; k < 8; ++k)
    {
      Block &b = g_blocks[k];
      const uint32_t a = addrs[k];
      if (!a || !pdz::guestmem::Ok(base, a, b.size))
        continue;
      const uint32_t n = b.size / 4;
      if (a != b.addr)
      {
        b.addr = a, b.frames = 0;
        b.last.assign(n, 0), b.first.assign(n, 0), b.changes.assign(n, 0);
      }
      for (uint32_t i = 0; i < n; ++i)
      {
        const uint32_t v = Load32(base, a + 4 * i);
        if (b.frames == 0)
          b.first[i] = v;
        else if (v != b.last[i])
          ++b.changes[i];
        b.last[i] = v;
      }
      ++b.frames;
    }
  }
} // namespace pdz::sscan
