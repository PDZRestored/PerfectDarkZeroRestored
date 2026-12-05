// Mon 30 Nov (squad job, part 1): a testing tool to seat player 1 in the nearest hovercraft, for scripted runs of the
// hovercraft's mouse steering (mouse_look.cpp, pdz_mouse_direct_hovercraft_Mon30Nov). Rare's own calls only: the
// character move (825AD148, as the squad and Counter-Op test tools use it) and the vehicle prop's Use (825D2E90, what
// her Use press calls; counter_op_river.cpp's board tool, value 2). Off unless the value is set.
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_INT32(pdz_test_board_hovercraft_Mon30Nov, 0, "Testing",
                     "TESTING TOOL (Mon 30 Nov): each new value above 0: player 1 is moved (Rare's move) 1.2 m above "
                     "the nearest hovercraft within 300 m, and 0.5 s later Rare's Use of that craft (what her Use press "
                     "calls) is called for her. Logged")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_825AD148); // move a character (character, &position, 0)
REX_EXTERN(sub_825D2E90); // a vehicle prop's Use (prop, user)
REX_EXTERN(__imp__sub_8266A8E8); // Rare's mount (controller, character, seat, flag), past counter_op_vehicles.cpp's gate

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kPlayerOne = 0x82E3C3E4, kVehicleVtable = 0x820CA9E0;
  constexpr uint32_t kWorldFirst = 43212, kWorldEnd = 43216, kPosition = 0x30, kPropController = 0x364;

  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = L32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  void SF(uint8_t *base, uint32_t a, float f)
  {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  }
  bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }

  int32_t g_seen = 0;
  uint32_t g_craft = 0, g_jo = 0;
  std::chrono::steady_clock::time_point g_use_at{};
} // namespace

namespace pdz::testboard
{
  // From look_tuning.cpp's hook of the look update (sub_825B3AC0), every frame of play.
  void Tick(PPCContext &ctx, uint8_t *base)
  {
    const int32_t want = REXCVAR_GET(pdz_test_board_hovercraft_Mon30Nov);
    if (g_craft && std::chrono::steady_clock::now() >= g_use_at)
    {
      const uint32_t craft = g_craft, jo = g_jo;
      g_craft = 0;
      if (Ok(base, craft, kPropController + 4) && L32(base, craft) == kVehicleVtable && Ok(base, jo, 0x100))
      {
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = craft;
        frame.ctx.r4.u64 = jo;
        sub_825D2E90(frame.ctx, base);
        REXLOG_INFO("pdz_test: board: Rare's Use of the hovercraft {:08X} called for player 1 {:08X} (returned {}); her parent "
                    "object now {:08X}",
                    craft, jo, frame.ctx.r3.u32, L32(base, jo + 0x5C));
        const uint32_t ctrl = L32(base, craft + kPropController);
        if (L32(base, jo + 0x5C) != craft && Ok(base, ctrl, 0x100))
        {
          // As counter_op_river.cpp's board tool, value 3: the driver seat's two usable bytes, then Rare's mount, seat 0.
          base[ctrl + 0x3C] = 1;
          base[ctrl + 0x3D] = 1;
          rex::CallFrame f2(ctx);
          f2.ctx.r3.u64 = ctrl;
          f2.ctx.r4.u64 = jo;
          f2.ctx.r5.u64 = 0;
          f2.ctx.r6.u64 = 0;
          __imp__sub_8266A8E8(f2.ctx, base);
          REXLOG_INFO("pdz_test: board: Rare's mount 8266A8E8 (controller {:08X}, seat 0): {}; her parent object now {:08X}", ctrl,
                      (f2.ctx.r3.u32 & 0xFF) ? "accepted" : "refused", L32(base, jo + 0x5C));
        }
      }
    }
    if (want == g_seen)
    {
      return;
    }
    g_seen = want;
    if (want <= 0)
    {
      return;
    }
    const uint32_t jo = L32(base, kPlayerOne);
    const uint32_t world = Ok(base, kGame, 4) ? L32(base, kGame + 24) : 0;
    if (!Ok(base, jo, 0x100) || !Ok(base, world + kWorldFirst, 8))
    {
      REXLOG_INFO("pdz_test: board: no player 1 or no world: nothing done");
      return;
    }
    const uint32_t end = L32(base, world + kWorldEnd);
    uint32_t node = L32(base, world + kWorldFirst), best = 0;
    float best_d = 30000.0f;
    for (int k = 0; node != end && Ok(base, node, 16) && k < 16384; ++k, node = L32(base, node + 12))
    {
      const uint32_t o = L32(base, node + 4);
      if (!Ok(base, o, kPropController + 4) || L32(base, o) != kVehicleVtable)
      {
        continue;
      }
      const float dx = LF(base, o + kPosition) - LF(base, jo + kPosition), dy = LF(base, o + kPosition + 4) - LF(base, jo + kPosition + 4),
                  dz = LF(base, o + kPosition + 8) - LF(base, jo + kPosition + 8);
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (d < best_d)
      {
        best_d = d, best = o;
      }
    }
    if (!best)
    {
      REXLOG_INFO("pdz_test: board: no hovercraft within 300 m of player 1: nothing done");
      return;
    }
    static uint32_t scratch = 0;
    if (!scratch)
    {
      scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
    }
    if (!scratch)
    {
      return;
    }
    SF(base, scratch, LF(base, best + kPosition));
    SF(base, scratch + 4, LF(base, best + kPosition + 4) + 120.0f);
    SF(base, scratch + 8, LF(base, best + kPosition + 8));
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.r4.u64 = scratch;
      frame.ctx.r5.u64 = 0;
      sub_825AD148(frame.ctx, base);
    }
    g_craft = best;
    g_jo = jo;
    g_use_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    REXLOG_INFO("pdz_test: board: player 1 moved onto the hovercraft {:08X} at ({:.0f}, {:.0f}, {:.0f}), {:.1f} m away; Rare's Use "
                "follows in 0.5 s",
                best, LF(base, best + kPosition), LF(base, best + kPosition + 4), LF(base, best + kPosition + 8), best_d / 100.0f);
  }
} // namespace pdz::testboard
