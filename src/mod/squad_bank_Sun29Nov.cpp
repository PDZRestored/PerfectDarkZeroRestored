// Squad orders (Sun 29 Nov 2026 night), part 1: Jo's generic order lines.
//
// Rare recorded three orders for Jo in the cue table jo_01_gen (JO_01_GEN_JO_FOLLOW_COMMAND / _STORM_COMMAND /
// _COVER_COMMAND). The table is named in Audio\cuelist_speech.txt, so its cue names are registered, and its waves are in
// the wave bank jo_gen_s that Jo's voice loads everywhere; but no level's list names the table, so it is never loaded
// and the cues resolve to nothing.
//
// Here the table is loaded with Rare's own loader (sub_821F9A00, the call the level lists and the voice loader use,
// with the "D:\audio\<name>.xsb" form of the level lists) in Outpost, Trinity Escape and the Bridge only, from the
// level script's update (the game's thread), and released with Rare's own release (sub_821F9B20) when the level's own
// cue tables are released (sub_821F9D40) or the switches go off.
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>
#include <rex/system/kernel_state.h>

#include "guest_readable_Sat21Nov.h"
#include "squad_orders_Sun29Nov.h"

REXCVAR_DEFINE_BOOL(pdz_squad_orders_Sun29Nov, false, "Gameplay",
                    "Squad orders (Sun 29 Nov): orders for Jonathan and the Institute troopers in Outpost, Trinity "
                    "Escape and the Bridge. With Jo's crosshair green on one of them: D-pad LEFT COVER, UP FOLLOW, RIGHT "
                    "STORM, with Jo's recorded order and his recorded answer; Jonathan passes the order on to his men. "
                    "Each level also has its own switch. Off = Rare's game")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_outpost_Sun29Nov, false, "Gameplay", "Squad orders (Sun 29 Nov): in Outpost")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_escape_Sun29Nov, false, "Gameplay", "Squad orders (Sun 29 Nov): in Trinity Escape")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_bridge_Sun29Nov, false, "Gameplay", "Squad orders (Sun 29 Nov): on the Bridge")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_821F9D40); // release a list of cue tables (list)
REX_EXTERN(sub_821F9A00);        // load a cue table (name) -> handle
REX_EXTERN(sub_821F9B20);        // release a cue table (&handle)
REX_EXTERN(sub_82202D20);        // a cue by its name (ref of 260 bytes, name): ref +256 = -1 if no loaded table has it

namespace
{
  constexpr uint32_t kAudioManager = 0x82D6BFF8; // [82D6BFD8 + 32]: the audio manager (+56: 149 cue tables of 12 bytes)
  uint32_t g_handle = 0;                         // ours, while loaded
  int g_level = 0;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }

  // The cue table's entry in Rare's table of names (name, handle, ...), or 0.
  uint32_t Entry(const uint8_t *base)
  {
    const uint32_t manager = L32(base, kAudioManager);
    for (uint32_t i = 0; manager && i < 149; ++i)
    {
      const uint32_t e = manager + 56 + 12 * i;
      if (!Ok(base, e, 12))
      {
        break;
      }
      const uint32_t name = L32(base, e);
      if (Ok(base, name, 16) && _stricmp(reinterpret_cast<const char *>(base + name), "jo_01_gen") == 0)
      {
        return e;
      }
    }
    return 0;
  }
} // namespace

namespace pdz::squad
{
  bool LevelOn(int level)
  {
    if (!REXCVAR_GET(pdz_squad_orders_Sun29Nov))
    {
      return false;
    }
    return level == kOutpost  ? REXCVAR_GET(pdz_squad_orders_outpost_Sun29Nov)
           : level == kEscape ? REXCVAR_GET(pdz_squad_orders_escape_Sun29Nov)
           : level == kBridge ? REXCVAR_GET(pdz_squad_orders_bridge_Sun29Nov)
                              : false;
  }

  bool CueLoaded(PPCContext &ctx, uint8_t *base, const char *cue)
  {
    rex::CallFrame frame(ctx);
    const std::string zeros(260, 0);
    const uint32_t ref = rex::ppc::stack_push(frame.ctx, base, zeros.data(), 260);
    const std::string n(cue);
    frame.ctx.r3.u64 = ref;
    frame.ctx.r4.u64 = rex::ppc::stack_push(frame.ctx, base, n.c_str(), uint32_t(n.size() + 1));
    sub_82202D20(frame.ctx, base);
    return L32(base, ref + 256) != 0xFFFFFFFFu;
  }

  void BankRelease(PPCContext &ctx, uint8_t *base, const char *why)
  {
    if (!g_handle)
    {
      return;
    }
    const uint32_t entry = Entry(base);
    if (entry && L32(base, entry + 4) == g_handle) // still ours (Rare's own release clears the entry)
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = rex::ppc::stack_push<uint32_t>(frame.ctx, base, g_handle);
      sub_821F9B20(frame.ctx, base);
      REXLOG_INFO("pdz_squad_orders: jo_01_gen released ({}): handle {:08X}, Rare's release sub_821F9B20; the table's "
                  "entry now {:08X}",
                  why, g_handle, L32(base, entry + 4));
    }
    else
    {
      REXLOG_INFO("pdz_squad_orders: jo_01_gen: handle {:08X} is no longer in Rare's table ({}): nothing to release",
                  g_handle, why);
    }
    g_handle = 0;
    g_level = 0;
  }

  bool BankTick(PPCContext &ctx, uint8_t *base, int level)
  {
    if (!LevelOn(level))
    {
      BankRelease(ctx, base, "the switch is off");
      return false;
    }
    const uint32_t entry = Entry(base);
    if (!entry)
    {
      return false;
    }
    if (g_handle && L32(base, entry + 4) == g_handle)
    {
      return true;
    }
    if (L32(base, entry + 4))
    {
      return true; // loaded by someone else: Rare's
    }
    static float s_tried_at = -1e9f;
    const float now = [&] {
      const uint32_t v = L32(base, 0x82E2F334);
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    }();
    if (g_handle == 0 && now >= s_tried_at && now - s_tried_at < 10.0f)
    {
      return false; // refused a moment ago: not every frame
    }
    s_tried_at = now;
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = rex::ppc::stack_push_string(frame.ctx, base, "D:\\audio\\jo_01_gen.xsb");
      sub_821F9A00(frame.ctx, base);
      g_handle = frame.ctx.r3.u32;
    }
    g_level = level;
    const bool a = CueLoaded(ctx, base, kCueFollow), b = CueLoaded(ctx, base, kCueStorm), c = CueLoaded(ctx, base, kCueCover);
    REXLOG_INFO("pdz_squad_orders: jo_01_gen loaded with Rare's loader sub_821F9A00 in {}: handle {:08X}, the table's entry "
                "{:08X}; cues found: FOLLOW {}, STORM {}, COVER {}",
                level == kOutpost ? "Outpost" : level == kEscape ? "Trinity Escape" : "the Bridge", g_handle,
                L32(base, entry + 4), a ? "yes" : "NO", b ? "yes" : "NO", c ? "yes" : "NO");
    return g_handle != 0;
  }
} // namespace pdz::squad

// The release of a list of cue tables (the level's own, at its end): ours goes first.
REX_HOOK_RAW(sub_821F9D40)
{
  const uint32_t list = ctx.r3.u32;
  pdz::squad::BankRelease(ctx, base, "the level's cue tables are being released");
  ctx.r3.u64 = list;
  __imp__sub_821F9D40(ctx, base);
}
