// The squad command cross, its input part (Mon 30 Nov 2026, cross job). See squad_cross_Mon30Nov.h.
#include "squad_cross_Mon30Nov.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

#include "ally_talk_Sun29Nov.h"
#include "guest_readable_Sat21Nov.h"
#include "mouse_look.h"

REXCVAR_DEFINE_DOUBLE(pdz_squad_cross_scale_Mon30Nov, 0.6, "Gameplay",
                      "Squad command cross: its size, as a share of Rare's own CommsRing (1 = Rare's size)")
    .range(0.3, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_squad_cross_nudge_Mon30Nov, "0,0", "Gameplay",
                      "Squad command cross: moves it by \"x,y\" HUD pixels from its place in the bottom-left corner (x to "
                      "the right, y down), e.g. \"0,-40\" = 40 up")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cross_steady_Mon30Nov, false, "Gameplay",
                    "Squad command cross (Mon 30 Nov evening): steady. Nothing on the cross changes while a D-pad direction "
                    "is held or tapped: only an order actually given lights its label. Off = the held direction lights "
                    "at once")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cross_rare_ring_Mon30Nov, false, "Gameplay",
                    "Squad command cross (Mon 30 Nov night): Rare's own CommsRing at Rare's own size and place (no smaller "
                    "copy moved to the left edge). Off = the small cross in the bottom-left corner "
                    "(pdz_squad_cross_scale_Mon30Nov / _nudge_Mon30Nov)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cross_text_aside_Mon30Nov, false, "Gameplay",
                    "Squad command cross (Mon 30 Nov night): the ring steps aside (fades out) while Rare has text on "
                    "screen (an objective title or line, the d-PAL notice, a centred notice such as mission complete / "
                    "failed, an info line, subtitles, the tutorial pop-up) and comes back when the text has gone. Holding "
                    "a D-pad direction still gives the order meanwhile. Off = the ring stays up over Rare's text")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cross_fade_Mon30Nov, false, "Gameplay",
                    "Squad command cross (Mon 30 Nov night): when the ring goes away it fades out over a quarter of a "
                    "second, as Rare's own HUD messages do. Off = it vanishes at once")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cross_log_Mon30Nov, false, "Debug",
                    "Squad command cross: log the HUD's layout once per HUD scene, each placement of the cross, and why "
                    "it is not up")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_823B2E38); // Rare: draw the CommsRing (hud, label id left, up, right): HUD kind 3, the labels
REX_EXTERN(__imp__sub_823E2F08); // Rare: a CommsButton's pick poll (button object) -> 0
REX_EXTERN(sub_823B2B50);        // HUD messages of a kind off (hud, kind, 0 = fade out / 1 = at once)
REX_EXTERN(sub_8278A4C8);        // XUI: first child (h, &out)
REX_EXTERN(sub_8278A5B8);        // XUI: next sibling (h, &out)
REX_EXTERN(sub_8277B7F8);        // XUI: property id by name (h, name, &id)
REX_EXTERN(sub_8277F928);        // XUI: get property (h, id, 0, &val)
REX_EXTERN(sub_8277FA28);        // XUI: set property (h, id, 0, &val)
REX_EXTERN(sub_82794EC0);        // XUIElementPropVal clear

REXCVAR_DEFINE_BOOL(pdz_squad_cross_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov, cross job): the SQUAD COMMAND CROSS. A small cross in the bottom-left "
                    "corner (Rare's own CommsRing, its labels and font) while squad men are within the blanket range on "
                    "Outpost and the Bridge, greyed while Rare's script has them, the current order lit. HOLD a D-pad "
                    "direction to give an order to the whole squad in range (LEFT COVER, UP FOLLOW, RIGHT STORM); a tap "
                    "still does what the D-pad does in the game. No aiming at a man. Off = the green-crosshair prompt")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_squad_hold_s_Mon30Nov, 0.3, "Gameplay",
                      "Squad command cross: how long a D-pad direction must be held to give an order (seconds). A "
                      "shorter press is given to the game as a normal tap when it is released")
    .range(0.1, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint16_t kBits[3] = {0x0004, 0x0001, 0x0008}; // XINPUT_GAMEPAD_DPAD_LEFT, _UP, _RIGHT
  constexpr int64_t kTapMs = 70; // a re-given tap stays down this long (several of the game's frames at any rate)

  enum class St
  {
    kIdle,    // passed through
    kHolding, // a new press held back, the threshold not reached
    kOrdered, // the threshold reached: an order; held back until released
    kTap,     // released early: given to the game as a press until tap_until
  };
  struct Btn
  {
    St st = St::kIdle;
    int64_t t0 = 0, tap_until = 0;
    bool was_down = false;
  };
  struct Pad
  {
    Btn b[3];
  };
  std::mutex g_mutex;
  Pad g_pads[4];
  std::atomic<bool> g_accepting{false};
  std::atomic<int64_t> g_accept_ms{0}; // when the game thread last said; older than 250 ms = not accepting (a pause
                                       // menu, another level: the squad tick no longer runs)
  std::atomic<std::thread::id> g_game_thread{}; // the thread of the squad tick (the game's own logic)
  std::atomic<int> g_other_masked{0};
  std::atomic<int> g_order{-1};
  std::atomic<int> g_holding{-1};
  std::atomic<int64_t> g_holding_t0{0};

  int64_t NowMs()
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  const char *SlotName(int k) { return k == 0 ? "LEFT (COVER)" : k == 1 ? "UP (FOLLOW)" : "RIGHT (STORM)"; }
} // namespace

namespace pdz::squadcross
{
  bool On() { return REXCVAR_GET(pdz_squad_cross_Mon30Nov); }
  bool Steady() { return REXCVAR_GET(pdz_squad_cross_steady_Mon30Nov); }

  void SetAccepting(bool accepting)
  {
    g_accepting.store(accepting && On(), std::memory_order_relaxed);
    g_accept_ms.store(NowMs(), std::memory_order_relaxed);
    g_game_thread.store(std::this_thread::get_id(), std::memory_order_relaxed);
  }

  int TakeOrder() { return g_order.exchange(-1); }

  int Holding(float &fraction)
  {
    const int k = g_holding.load();
    if (k < 0)
    {
      fraction = 0.0f;
      return -1;
    }
    const double hold_ms = REXCVAR_GET(pdz_squad_hold_s_Mon30Nov) * 1000.0;
    fraction = float(std::min(1.0, double(NowMs() - g_holding_t0.load()) / hold_ms));
    return k;
  }

  void OnPadState(uint8_t *base, uint32_t user, uint32_t state)
  {
    if (user > 3 || !pdz::guestmem::Ok(base, state + 4, 2))
    {
      return;
    }
    const int64_t now = NowMs();
    const bool accepting = g_accepting.load(std::memory_order_relaxed) && now - g_accept_ms.load(std::memory_order_relaxed) < 250;
    uint16_t buttons = uint16_t((uint16_t(base[state + 4]) << 8) | base[state + 5]);
    const uint16_t before = buttons;
    const int64_t hold_ms = int64_t(REXCVAR_GET(pdz_squad_hold_s_Mon30Nov) * 1000.0);
    if (accepting && pdz::squadcross::Steady() && std::this_thread::get_id() != g_game_thread.load(std::memory_order_relaxed))
    {
      // (evening: a read of the pad by another thread than the game's own logic, e.g. the HUD's XUI input, which can
      // move the ring buttons' focus: it never sees LEFT / UP / RIGHT while the cross takes orders; the game's own read
      // below still gets every tap)
      const uint16_t masked = uint16_t(buttons & ~(kBits[0] | kBits[1] | kBits[2]));
      if (masked != buttons)
      {
        base[state + 4] = uint8_t(masked >> 8);
        base[state + 5] = uint8_t(masked);
        if (g_other_masked.fetch_add(1) == 0)
        {
          REXLOG_INFO("pdz_squad_cross: a pad read by another thread than the game's own logic: its D-pad LEFT / UP / RIGHT is kept "
                      "from it while the cross takes orders (logged once)");
        }
      }
      return;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    Pad &pad = g_pads[user];
    int holding = -1;
    for (int k = 0; k < 3; ++k)
    {
      Btn &b = pad.b[k];
      const bool down = (buttons & kBits[k]) != 0;
      switch (b.st)
      {
      case St::kIdle:
        if (down && !b.was_down && accepting)
        {
          b.st = St::kHolding; // a new press while orders are taken: held back
          b.t0 = now;
          buttons = uint16_t(buttons & ~kBits[k]);
        }
        break;
      case St::kHolding:
        if (!accepting)
        {
          b.st = St::kIdle; // the cross went away mid-press: the game gets the press from now on
        }
        else if (!down)
        {
          b.st = St::kTap; // released early: a normal tap for the game
          b.tap_until = now + kTapMs;
          buttons = uint16_t(buttons | kBits[k]);
          REXLOG_INFO("pdz_squad_cross: D-pad {} tapped ({} ms): given to the game as a normal press", SlotName(k), now - b.t0);
        }
        else if (now - b.t0 >= hold_ms)
        {
          b.st = St::kOrdered;
          g_order.store(k);
          buttons = uint16_t(buttons & ~kBits[k]);
          REXLOG_INFO("pdz_squad_cross: D-pad {} held {} ms: an order (the game never sees this press)", SlotName(k), now - b.t0);
        }
        else
        {
          buttons = uint16_t(buttons & ~kBits[k]);
          holding = k;
        }
        break;
      case St::kOrdered:
        if (!down)
        {
          b.st = St::kIdle;
        }
        else
        {
          buttons = uint16_t(buttons & ~kBits[k]);
        }
        break;
      case St::kTap:
        if (now < b.tap_until)
        {
          buttons = uint16_t(buttons | kBits[k]);
        }
        else
        {
          b.st = St::kIdle; // (the pad's own state from now on)
        }
        break;
      }
      b.was_down = down;
    }
    if (holding >= 0 && user == 0)
    {
      if (g_holding.load() != holding)
      {
        g_holding_t0.store(pad.b[holding].t0);
      }
      g_holding.store(holding);
    }
    else if (user == 0)
    {
      g_holding.store(-1);
    }
    if (buttons != before)
    {
      base[state + 4] = uint8_t(buttons >> 8);
      base[state + 5] = uint8_t(buttons);
    }
  }
} // namespace pdz::squadcross

// ---- the drawing ----
namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kHudTable = 0x82E2F594, kLocalPlayers = 0x82E2F5A4, kRingExists = 0x82D2817C;
  constexpr uint32_t kParticipantOf = 0x19A0, kPadOf = 0x690;
  constexpr uint32_t kPropValSize = 20, kPropBool = 1, kPropFloat = 4, kPropString = 5, kPropVector = 7;
  constexpr uint32_t kKind3Count = 0x9C, kRingIds = 0x194;

  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    base[a] = uint8_t(v >> 24), base[a + 1] = uint8_t(v >> 16), base[a + 2] = uint8_t(v >> 8), base[a + 3] = uint8_t(v);
  }
  float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t u = L32(base, a);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  }
  void SF(uint8_t *base, uint32_t a, float f)
  {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    S32(base, a, u);
  }
  bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return a >= 0x10000u && a < 0xF0000000u && pdz::guestmem::Ok(base, a, n); }
  bool Log() { return REXCVAR_GET(pdz_squad_cross_log_Mon30Nov); }

  // Rare's XUI calls on a frame of their own (as counter_op_hud.cpp's HudXui).
  struct Xui
  {
    rex::CallFrame frame;
    uint8_t *base;
    uint32_t val, out;
    Xui(PPCContext &ctx, uint8_t *b) : frame(ctx), base(b)
    {
      val = rex::ppc::stack_push(frame.ctx, base, std::string(kPropValSize, '\0').data(), kPropValSize);
      out = rex::ppc::stack_push<uint32_t>(frame.ctx, base, 0);
    }
    uint32_t PropId(uint32_t h, const char *name)
    {
      const uint32_t saved = frame.ctx.r1.u32;
      S32(base, out, 0xFFFFFFFFu);
      std::string bytes; // big-endian UTF-16
      for (const char *p = name; *p; ++p)
      {
        bytes += '\0';
        bytes += *p;
      }
      bytes.append(2, '\0');
      frame.ctx.r3.u64 = h;
      frame.ctx.r4.u64 = rex::ppc::stack_push(frame.ctx, base, bytes.data(), uint32_t(bytes.size()));
      frame.ctx.r5.u64 = out;
      sub_8277B7F8(frame.ctx, base);
      frame.ctx.r1.u32 = saved;
      return int32_t(frame.ctx.r3.u32) < 0 ? 0xFFFFFFFFu : L32(base, out);
    }
    bool Call(PPCFunc *fn, uint32_t h, const char *name)
    {
      const uint32_t id = PropId(h, name);
      if (id == 0xFFFFFFFFu)
      {
        return false;
      }
      frame.ctx.r3.u64 = h;
      frame.ctx.r4.u64 = id;
      frame.ctx.r5.u64 = 0;
      frame.ctx.r6.u64 = val;
      fn(frame.ctx, base);
      return int32_t(frame.ctx.r3.u32) >= 0;
    }
    std::string Text(uint32_t h, const char *name)
    {
      std::memset(base + val, 0, kPropValSize);
      std::string s;
      if (Call(sub_8277F928, h, name) && L32(base, val) == kPropString)
      {
        const uint32_t t = L32(base, val + 4);
        for (uint32_t i = 0; Ok(base, t + i * 2, 2) && i < 64; ++i)
        {
          const uint16_t c = uint16_t(base[t + i * 2] << 8 | base[t + i * 2 + 1]);
          if (!c)
          {
            break;
          }
          s += c < 128 ? char(c) : '?';
        }
      }
      frame.ctx.r3.u64 = val;
      sub_82794EC0(frame.ctx, base);
      return s;
    }
    bool GetFloat(uint32_t h, const char *name, float &v)
    {
      std::memset(base + val, 0, kPropValSize);
      const bool ok = Call(sub_8277F928, h, name) && L32(base, val) == kPropFloat;
      if (ok)
      {
        v = LF(base, val + 4);
      }
      return ok;
    }
    bool SetFloat(uint32_t h, const char *name, float v)
    {
      std::memset(base + val, 0, kPropValSize);
      S32(base, val, kPropFloat);
      SF(base, val + 4, v);
      return Call(sub_8277FA28, h, name);
    }
    bool GetVec(uint32_t h, const char *name, float &x, float &y)
    {
      std::memset(base + val, 0, kPropValSize);
      const bool ok = Call(sub_8277F928, h, name) && L32(base, val) == kPropVector;
      if (ok)
      {
        x = LF(base, val + 4);
        y = LF(base, val + 8);
      }
      return ok;
    }
    bool SetVec(uint32_t h, const char *name, float x, float y)
    {
      std::memset(base + val, 0, kPropValSize);
      S32(base, val, kPropVector);
      SF(base, val + 4, x);
      SF(base, val + 8, y);
      return Call(sub_8277FA28, h, name);
    }
    uint32_t Child(uint32_t h, bool first)
    {
      S32(base, out, 0);
      frame.ctx.r3.u64 = h;
      frame.ctx.r4.u64 = out;
      if (first)
      {
        sub_8278A4C8(frame.ctx, base);
      }
      else
      {
        sub_8278A5B8(frame.ctx, base);
      }
      return int32_t(frame.ctx.r3.u32) < 0 ? 0 : L32(base, out);
    }
    uint32_t Find(uint32_t h, const char *id, int depth = 0)
    {
      int n = 0;
      for (uint32_t c = depth > 8 ? 0 : Child(h, true); c && n < 256; c = Child(c, false), ++n)
      {
        if (Text(c, "Id") == id)
        {
          return c;
        }
        if (const uint32_t f = Find(c, id, depth + 1))
        {
          return f;
        }
      }
      return 0;
    }
    void Tree(uint32_t h, int depth)
    {
      int n = 0;
      for (uint32_t c = depth > 3 ? 0 : Child(h, true); c && n < 100; c = Child(c, false), ++n)
      {
        float w = -1, hh = -1, x = 0, y = 0, sx = 1, sy = 1;
        GetFloat(c, "Width", w);
        GetFloat(c, "Height", hh);
        GetVec(c, "Position", x, y);
        GetVec(c, "Scale", sx, sy);
        REXLOG_INFO("pdz_squad_cross: HUD layout: {}'{}' {:.0f} x {:.0f} at {:.0f},{:.0f} scale {:.2f}", std::string(size_t(depth) * 2, ' '),
                    Text(c, "Id"), w, hh, x, y, sx);
        Tree(c, depth + 1);
      }
    }
  };

  struct Layout
  {
    uint32_t hud = 0, scene = 0, ring = 0, kid[4] = {}; // commsLeft, commsUp, commsRight, the D-pad picture
    bool found = false, placed = false;
    float ox = 0, oy = 0, osx = 1, osy = 1;            // the ring's own place and scale
    float kop[4] = {1, 1, 1, 1};                       // the labels' own opacities
    float set_op[4] = {-1, -1, -1, -1};
    float scale = 0, nudge_x = 0, nudge_y = 0;
    bool hidden = false;
  };
  Layout g_lay;
  std::atomic<bool> g_ours{false};

  uint32_t HudOf(const uint8_t *base, uint32_t player)
  {
    const uint32_t part = Ok(base, player, kParticipantOf + 4) ? L32(base, player + kParticipantOf) : 0;
    const uint32_t pad = Ok(base, part, kPadOf + 4) ? (L32(base, part + kPadOf) & 0xFF) : 4;
    const uint32_t hud = pad < 4 ? L32(base, kHudTable + pad * 4) : 0;
    return Ok(base, hud, 0x1A0) ? hud : 0;
  }

  // The ring's own place, size and look back (before anything else uses it).
  void Restore(PPCContext &ctx, uint8_t *base, const char *why)
  {
    if (!g_lay.placed || !g_lay.found)
    {
      return;
    }
    Xui x(ctx, base);
    x.SetVec(g_lay.ring, "Position", g_lay.ox, g_lay.oy);
    x.SetVec(g_lay.ring, "Scale", g_lay.osx, g_lay.osy);
    for (int k = 0; k < 4; ++k)
    {
      if (g_lay.kid[k])
      {
        x.SetFloat(g_lay.kid[k], "Opacity", g_lay.kop[k]);
      }
      g_lay.set_op[k] = -1;
    }
    g_lay.placed = false;
    if (Log())
    {
      REXLOG_INFO("pdz_squad_cross: Rare's ring back to its own place and size ({})", why);
    }
  }

  bool FindRing(PPCContext &ctx, uint8_t *base)
  {
    Xui x(ctx, base);
    g_lay.ring = x.Find(g_lay.scene, "textCommsRing");
    if (!g_lay.ring)
    {
      return false;
    }
    static const char *const kKids[4] = {"commsLeft", "commsUp", "commsRight", "XuiImage1"};
    for (int k = 0; k < 4; ++k)
    {
      g_lay.kid[k] = x.Find(g_lay.ring, kKids[k]);
      if (!g_lay.kid[k] || !x.GetFloat(g_lay.kid[k], "Opacity", g_lay.kop[k]))
      {
        g_lay.kop[k] = 1.0f;
      }
    }
    x.GetVec(g_lay.ring, "Position", g_lay.ox, g_lay.oy);
    if (!x.GetVec(g_lay.ring, "Scale", g_lay.osx, g_lay.osy))
    {
      g_lay.osx = g_lay.osy = 1.0f;
    }
    if (Log())
    {
      x.Tree(g_lay.scene, 0);
    }
    REXLOG_INFO("pdz_squad_cross: Rare's CommsRing found in the HUD scene {:08X}: at {:.0f},{:.0f}, scale {:.2f}; labels {} {} {}, D-pad "
                "picture {}",
                g_lay.scene, g_lay.ox, g_lay.oy, g_lay.osx, g_lay.kid[0] ? "yes" : "NO", g_lay.kid[1] ? "yes" : "NO",
                g_lay.kid[2] ? "yes" : "NO", g_lay.kid[3] ? "yes" : "no");
    return g_lay.kid[0] && g_lay.kid[1] && g_lay.kid[2];
  }

  // The bottom-left corner: the cross's labels and picture, scaled, with their lower-left corner just above Rare's
  // left ammo bar (the HUD's own bottom-left element) and lined up with its left edge.
  void Place(PPCContext &ctx, uint8_t *base)
  {
    Xui x(ctx, base);
    const float s = float(REXCVAR_GET(pdz_squad_cross_scale_Mon30Nov));
    float nx = 0, ny = 0;
    std::sscanf(REXCVAR_GET(pdz_squad_cross_nudge_Mon30Nov).c_str(), "%f,%f", &nx, &ny);
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int k = 0; k < 4; ++k)
    {
      float px = 0, py = 0, w = 0, h = 0;
      if (g_lay.kid[k] && x.GetVec(g_lay.kid[k], "Position", px, py) && x.GetFloat(g_lay.kid[k], "Width", w) && x.GetFloat(g_lay.kid[k], "Height", h))
      {
        minx = std::min(minx, px), miny = std::min(miny, py), maxx = std::max(maxx, px + w), maxy = std::max(maxy, py + h);
      }
    }
    if (minx > maxx)
    {
      minx = miny = 0, maxx = maxy = 200;
    }
    float pvx = 0, pvy = 0;
    const bool pivot = x.GetVec(g_lay.ring, "Pivot", pvx, pvy);
    // Left: lined up with Rare's left ammo bar (the HUD's bottom-left element). Bottom: 8 pixels above the highest of
    // Rare's lower elements (one-player HUD, logged Mon 30 Nov: the left ammo bar y 570, the pick-up lines 562, the
    // objective title 543 and d-PAL line 523, the centred notice 472), so it never covers them.
    const uint32_t ammo = x.Find(g_lay.scene, "AmmoBarL");
    float ax = 0, ay = 0;
    const bool anchored = ammo && x.GetVec(ammo, "Position", ax, ay);
    float top_of_lower = anchored ? ay : 1e9f;
    std::string under;
    for (const char *id : {"textScrollerInfo3", "textObjectiveTitle", "textObjectiveMessages", "textNotification"})
    {
      float ex = 0, ey = 0;
      const uint32_t e = x.Find(g_lay.scene, id);
      if (e && x.GetVec(e, "Position", ex, ey) && ey > 300.0f && ey < top_of_lower)
      {
        top_of_lower = ey;
        under = id;
      }
    }
    // (no left ammo bar: Rare's own ring place, moved left by its width and down by half its height)
    const float left = anchored ? ax : g_lay.ox + minx - (maxx - minx) * 0.5f;
    const float bottom = top_of_lower < 1e8f ? top_of_lower - 8.0f : g_lay.oy + maxy + 100.0f;
    const float px = left - pvx - (minx - pvx) * s + nx, py = bottom - pvy - (maxy - pvy) * s + ny;
    x.SetVec(g_lay.ring, "Scale", s, s);
    x.SetVec(g_lay.ring, "Position", px, py);
    g_lay.placed = true;
    g_lay.scale = s, g_lay.nudge_x = nx, g_lay.nudge_y = ny;
    REXLOG_INFO("pdz_squad_cross: placed at {:.0f},{:.0f} scale {:.2f} (Rare's ring {:.0f},{:.0f}; its labels and picture {:.0f},{:.0f} to "
                "{:.0f},{:.0f}; pivot {}; {} {:.0f},{:.0f}; nudge {:.0f},{:.0f})",
                px, py, s, g_lay.ox, g_lay.oy, minx, miny, maxx, maxy, pivot ? fmt::format("{:.0f},{:.0f}", pvx, pvy) : std::string("none"),
                anchored ? fmt::format("left edge on Rare's left ammo bar, bottom above '{}': corner at", under.empty() ? "AmmoBarL" : under)
                         : std::string("NO left ammo bar found: from Rare's ring place"),
                left, bottom, nx, ny);
  }

  bool Visible(const uint8_t *base, uint32_t hud, uint32_t kind, float now)
  {
    const uint32_t count = L32(base, hud + 0x84 + kind * 8), list = L32(base, hud + 0x80 + kind * 8);
    for (uint32_t i = 0; i < count && i < 8; ++i)
    {
      const uint32_t e = list + i * 0x1C;
      if (!Ok(base, e, 0x1C))
      {
        return count > 0;
      }
      const float end = LF(base, e + 0x18);
      if (end < 0.0f || end > now)
      {
        return true;
      }
    }
    return false;
  }
} // namespace

namespace pdz::squadcross
{
  bool Ours() { return g_ours.load(); }
  bool TextAsideOn() { return REXCVAR_GET(pdz_squad_cross_text_aside_Mon30Nov); }

  bool SplitScreen(const uint8_t *base) { return Ok(base, kLocalPlayers, 4) && L32(base, kLocalPlayers) > 1; }

  const char *RareTextUp(const uint8_t *base, uint32_t player)
  {
    const uint32_t hud = HudOf(base, player);
    if (!hud)
    {
      return nullptr;
    }
    const float now = LF(base, kGame + 0x6C);
    struct Kind
    {
      uint32_t kind;
      const char *name;
    };
    static constexpr Kind kKinds[] = {{0x14, "an objective title"}, {0x15, "an objective line"}, {0x16, "the d-PAL notice"},
                                      {0x10, "a centred notice"},   {0x11, "an info line"},      {0x02, "an action line"},
                                      {0x12, "a subtitle"},         {0x13, "a subtitle"},        {0x04, "Rare's hint box"}};
    for (const Kind &k : kKinds)
    {
      if (Visible(base, hud, k.kind, now))
      {
        return k.name;
      }
    }
    if (L32(base, hud + kKind3Count) > 0 && !g_ours.load())
    {
      return "a prompt on Rare's ring";
    }
    if (Ok(base, 0x82D6C81A, 1) && base[0x82D6C81A] != 0 && LF(base, 0x82E742F8) > now)
    {
      return "a subtitle";
    }
    return nullptr;
  }

  std::string HintState(PPCContext &ctx, uint8_t *base, uint32_t player, bool &has_text)
  {
    has_text = false;
    const uint32_t hud = HudOf(base, player);
    if (!hud || !Ok(base, L32(base, hud), 4))
    {
      return "no HUD";
    }
    const float now = LF(base, kGame + 0x6C);
    const uint32_t count = L32(base, hud + 0x84 + 4 * 8), list = L32(base, hud + 0x80 + 4 * 8);
    std::string s = fmt::format("kind 4 entries {}, Rare's element-exists byte {}", count, Ok(base, 0x82D2818C, 1) ? base[0x82D2818C] : -1);
    for (uint32_t i = 0; i < count && i < 4 && Ok(base, list + i * 0x1C, 0x1C); ++i)
    {
      const float start = LF(base, list + i * 0x1C + 0x14), end = LF(base, list + i * 0x1C + 0x18);
      s += fmt::format(" [start {:+.2f} s, end {:+.2f} s]", start - now, end < 0.0f ? -1.0f : end - now);
      has_text = has_text || end < 0.0f || end > now;
    }
    Xui x(ctx, base);
    const uint32_t hint = x.Find(L32(base, hud), "textHint");
    if (!hint)
    {
      return s + "; textHint NOT found";
    }
    float op = -1.0f;
    x.GetFloat(hint, "Opacity", op);
    std::memset(base + x.val, 0, kPropValSize);
    const bool show_ok = x.Call(sub_8277F928, hint, "Show") && L32(base, x.val) == kPropBool;
    const bool shown = show_ok && L32(base, x.val + 4) != 0;
    const std::string text = x.Text(hint, "Text");
    // (night2, Part 3) where the words are drawn: the label's box, its children (the hint picture scene) and the shown
    // elements after it in the HUD (drawn over it)
    const auto box = [&](uint32_t h) {
      float px = 0, py = 0, sx = 1, sy = 1, w = 0, hh = 0, o = -1;
      x.GetVec(h, "Position", px, py);
      x.GetVec(h, "Scale", sx, sy);
      x.GetFloat(h, "Width", w);
      x.GetFloat(h, "Height", hh);
      x.GetFloat(h, "Opacity", o);
      std::memset(base + x.val, 0, kPropValSize);
      const bool sh = x.Call(sub_8277F928, h, "Show") && L32(base, x.val) == kPropBool && L32(base, x.val + 4) != 0;
      return fmt::format("{:.0f},{:.0f} {:.0f}x{:.0f} scale {:.2f} opacity {:.2f} {}", px, py, w, hh, sx, o, sh ? "shown" : "hidden");
    };
    std::string kids, after;
    for (uint32_t c = x.Child(hint, true), n = 0; c && n < 8; c = x.Child(c, false), ++n)
    {
      kids += fmt::format(" [{}]", box(c));
    }
    for (uint32_t c = x.Child(hint, false), n = 0; c && n < 24; c = x.Child(c, false), ++n)
    {
      after += fmt::format(" ['{}' {}]", x.Text(c, "Id"), box(c));
    }
    return s + fmt::format("; textHint Show {}, Opacity {:.2f}, its text ({} chars) '{}'; box {}; its children{}; after it{}",
                           show_ok ? (shown ? "on" : "off") : "?", op, text.size(), text.substr(0, 60), box(hint),
                           kids.empty() ? " none" : kids, after.empty() ? " none" : after);
  }

  bool Draw(PPCContext &ctx, uint8_t *base, uint32_t player, const Look &look, const char *&why)
  {
    const uint32_t hud = HudOf(base, player);
    if (!hud || !Ok(base, L32(base, hud), 4))
    {
      why = "no HUD";
      return false;
    }
    if (!Ok(base, kRingExists, 1) || base[kRingExists] == 0)
    {
      why = "Rare's ring element is not there";
      return false;
    }
    const uint32_t scene = L32(base, hud);
    if (hud != g_lay.hud || scene != g_lay.scene)
    {
      g_lay = Layout{};
      g_lay.hud = hud;
      g_lay.scene = scene;
      g_lay.found = FindRing(ctx, base);
      g_ours = false;
    }
    if (!g_lay.found)
    {
      why = "Rare's ring or its labels not found in the HUD";
      return false;
    }
    const uint32_t count = L32(base, hud + kKind3Count);
    if (count > 0 && !g_ours.load())
    {
      why = "another prompt is on Rare's ring";
      return false;
    }
    const bool same = L32(base, hud + kRingIds) == look.left && L32(base, hud + kRingIds + 4) == look.up && L32(base, hud + kRingIds + 8) == look.right;
    if (!g_ours.load() || count == 0 || !same || g_lay.hidden)
    {
      if (Log())
      {
        REXLOG_INFO("pdz_squad_cross: Rare's ring drawn with our labels ({})", !g_ours.load() ? "not ours before" : count == 0 ? "the ring had no entry"
                                                                                            : !same                   ? "other labels on it"
                                                                                                                      : "after our fade");
      }
      g_ours = true;
      g_lay.hidden = false;
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = hud;
      frame.ctx.r4.u64 = look.left;
      frame.ctx.r5.u64 = look.up;
      frame.ctx.r6.u64 = look.right;
      __imp__sub_823B2E38(frame.ctx, base);
      for (float &o : g_lay.set_op)
      {
        o = -1; // (Rare's draw shows the labels afresh)
      }
    }
    float nx = 0, ny = 0;
    std::sscanf(REXCVAR_GET(pdz_squad_cross_nudge_Mon30Nov).c_str(), "%f,%f", &nx, &ny);
    if (REXCVAR_GET(pdz_squad_cross_rare_ring_Mon30Nov))
    {
      // (night2) Rare's own size and place: an earlier move / scale of ours put back, nothing else
      if (g_lay.placed)
      {
        Restore(ctx, base, "pdz_squad_cross_rare_ring_Mon30Nov: Rare's own place and size");
      }
    }
    else if (!g_lay.placed || g_lay.scale != float(REXCVAR_GET(pdz_squad_cross_scale_Mon30Nov)) || nx != g_lay.nudge_x || ny != g_lay.nudge_y)
    {
      Place(ctx, base);
    }
    Xui x(ctx, base);
    for (int k = 0; k < 4; ++k)
    {
      const bool lit = k < 3 && (k == look.holding || (look.holding < 0 && k == look.lit));
      const float op = look.grey ? 0.3f : k == 3 ? 1.0f : lit ? 1.0f : (look.lit < 0 && look.holding < 0) ? 0.85f : 0.45f;
      if (g_lay.kid[k] && op != g_lay.set_op[k])
      {
        x.SetFloat(g_lay.kid[k], "Opacity", op);
        g_lay.set_op[k] = op;
      }
    }
    why = "";
    return true;
  }

  void Hide(PPCContext &ctx, uint8_t *base, uint32_t player)
  {
    const uint32_t hud = HudOf(base, player);
    if (!g_ours.load() || g_lay.hidden || hud != g_lay.hud || L32(base, hud + kKind3Count) == 0)
    {
      return;
    }
    g_lay.hidden = true; // (our labels stay in the ring while it fades: Rare's pick poll stays blocked)
    if (REXCVAR_GET(pdz_squad_cross_fade_Mon30Nov))
    {
      // (night2) Rare's own fade-out: Rare's HUD update fades an entry over its last 0.25 s (823B2300: opacity
      // min(1, (now - start) * 4, (end - now) * 4)) and drops it at its end (823B2390). 823B2B50 sets end = now (gone
      // at once), so each ring entry's end is set to now + 0.25 s instead.
      const float now = LF(base, kGame + 0x6C);
      const uint32_t count = L32(base, hud + 0x84 + 3 * 8), list = L32(base, hud + 0x80 + 3 * 8);
      for (uint32_t i = 0; i < count && i < 8; ++i)
      {
        const uint32_t e = list + i * 0x1C;
        if (!Ok(base, e, 0x1C))
        {
          break;
        }
        const float end = LF(base, e + 0x18);
        if (end < 0.0f || end > now + 0.25f)
        {
          const float v = now + 0.25f;
          uint32_t bits;
          std::memcpy(&bits, &v, 4);
          S32(base, e + 0x18, bits);
        }
      }
      return;
    }
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = hud;
    frame.ctx.r4.u64 = 3;
    frame.ctx.r5.u64 = 0;
    sub_823B2B50(frame.ctx, base);
  }
} // namespace pdz::squadcross

// Rare's ring drawn by anything else (Rare's prompt, Dr Carroll's / the pilot's / a taunt prompt): its own place, size
// and look first.
REX_HOOK_RAW(sub_823B2E38)
{
  if (ctx.r3.u32 == g_lay.hud && g_lay.placed)
  {
    const uint32_t hud = ctx.r3.u32, l = ctx.r4.u32, u = ctx.r5.u32, r = ctx.r6.u32;
    Restore(ctx, base, "another prompt");
    ctx.r3.u64 = hud, ctx.r4.u64 = l, ctx.r5.u64 = u, ctx.r6.u64 = r;
  }
  g_ours = false;
  g_lay.hidden = false;
  __imp__sub_823B2E38(ctx, base);
}

// ---- Sun 20 Dec: two small HUD things of their own ----
// 1. pdz_hud_briefing_icon_Sun20Dec (the owner, 19 Dec 22:26): the d-PAL picture that flashes above the right ammo bar until the notes are
//    read is the HUD scene's element 'imageObjectiveMessages' (64 x 78 at 998,485). Off = its Scale is set next to nothing once; Rare's
//    own update and its flashing go on (they never write the scale), so nothing else in the HUD changes.
// 2. pdz_cover_roll_tip_Sun20Dec: one more tip after Rare's own cover tip on Datacore, in Rare's tip box (822F6DA0), about rolling into
//    and out of cover. Rare's tip is known by its picture (the {text id, picture} pairs at 82D2903C: cover toggle / hold, leave cover).
REXCVAR_DEFINE_BOOL(pdz_hud_briefing_icon_Sun20Dec, true, "Gameplay",
                    "The d-PAL picture that flashes above the right ammo counter until you have read the briefing notes. true = as Rare's. "
                    "false = not shown; the rest of the HUD is unchanged")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_tip_Sun20Dec, true, "Gameplay",
                    "Datacore: after Rare's own cover tip, one more tip in the same box about rolling into and out of cover, with the buttons "
                    "as you have them. Only while the cover rolls are on. false = Rare's tips only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_tip_Sun20Dec, 0, "Testing",
                     "TESTING TOOL (Sun 20 Dec): 1 = log the words of Rare's tips (ids 4003E..40054); 2 = as if Rare's cover tip (Toggle) were "
                     "shown now; 3 = the same for Hold. Goes back to 0 by itself")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_cover_roll_out_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_cover_roll_into_cover_Wed02Dec);
REXCVAR_DECLARE(bool, pdz_cover_roll_any_Sat19Dec);
REX_EXTERN(__imp__sub_822F6DA0); // Rare's tip box (character, &{u32 text id, wchar* picture scene})
REX_EXTERN(sub_8264FF00);        // text by id (r3 id, r4 string object)
REX_EXTERN(sub_8262E740);        // string object: made empty
REX_EXTERN(sub_8262ED18);        // string object's text: let go

namespace
{
  constexpr uint32_t kTipCoverToggle = 0x820A0A04, kTipCoverHold = 0x820A09CC, kTipLeaveToggle = 0x820A0988, kTipLeaveHold = 0x820A0948,
                     kTipDodge = 0x820A0A40;
  struct Tip
  {
    bool pending = false, toggle = false;
    uint32_t player = 0;
    float shown = 0.0f, clear = -1.0f; // Rare's clock: his tip came up; no text of his since
    int step = 0;                      // (Sun 20 Dec, B7) 0 = the first tip is next, 1 = the second
  };
  Tip g_tip; // (the game's own logic thread only)

  struct Icon
  {
    uint32_t hud = 0, scene = 0, element = 0, calls = 0;
    float sx = 1.0f, sy = 1.0f;
    bool hidden = false, looked = false;
  };
  Icon g_icon[4];

  std::string TextOfId(PPCContext &ctx, uint8_t *base, uint32_t id)
  {
    rex::CallFrame frame(ctx);
    const uint32_t s = rex::ppc::stack_push(frame.ctx, base, std::string(64, '\0').data(), 64);
    frame.ctx.r3.u64 = s;
    sub_8262E740(frame.ctx, base);
    frame.ctx.r3.u64 = id;
    frame.ctx.r4.u64 = s;
    sub_8264FF00(frame.ctx, base);
    std::string out;
    const uint32_t t = L32(base, s);
    for (uint32_t i = 0; Ok(base, t + i * 2, 2) && i < 300; ++i)
    {
      const uint16_t c = uint16_t(base[t + i * 2] << 8 | base[t + i * 2 + 1]);
      if (!c)
      {
        break;
      }
      out += c >= 32 && c < 127 ? std::string(1, char(c)) : fmt::format("<{:04X}>", c);
    }
    if (t && L32(base, s + 8) != 0xFFFFFFFFu) // (as Rare lets it go at the end of 822F6DA0)
    {
      frame.ctx.r3.u64 = t;
      sub_8262ED18(frame.ctx, base);
    }
    return out;
  }

  void IconTick(PPCContext &ctx, uint8_t *base, uint32_t hud)
  {
    const bool hide = !REXCVAR_GET(pdz_hud_briefing_icon_Sun20Dec);
    const uint32_t scene = L32(base, hud);
    Icon *ic = nullptr;
    for (Icon &i : g_icon)
    {
      ic = i.hud == hud ? &i : ic;
    }
    for (Icon &i : g_icon)
    {
      ic = !ic && !i.hud ? &i : ic;
    }
    if (!ic || (!hide && !ic->hidden))
    {
      return;
    }
    if (ic->hud != hud || ic->scene != scene)
    {
      *ic = Icon{};
      ic->hud = hud, ic->scene = scene;
    }
    if (!scene)
    {
      return;
    }
    const bool check = ic->hidden && ++ic->calls % 120 == 0; // (a new HUD scene can get the old one's handle)
    if (ic->hidden == hide && !check)
    {
      return;
    }
    Xui x(ctx, base);
    if (check && ic->hidden && hide)
    {
      float sx = 0, sy = 0;
      if (x.Text(ic->element, "Id") == "imageObjectiveMessages" && x.GetVec(ic->element, "Scale", sx, sy) && sx < 0.01f)
      {
        return;
      }
      ic->hidden = ic->looked = false;
    }
    if (!ic->looked)
    {
      ic->looked = true;
      ic->element = x.Find(scene, "imageObjectiveMessages");
      if (ic->element && (!x.GetVec(ic->element, "Scale", ic->sx, ic->sy) || ic->sx < 0.01f))
      {
        ic->sx = ic->sy = 1.0f;
      }
      REXLOG_INFO("pdz_hud_icon: the briefing picture {} in HUD {:08X} (scale {:.2f} {:.2f})", ic->element ? "found" : "NOT found", hud, ic->sx, ic->sy);
    }
    if (!ic->element)
    {
      return;
    }
    x.SetVec(ic->element, "Scale", hide ? 0.001f : ic->sx, hide ? 0.001f : ic->sy);
    ic->hidden = hide;
    float sx = -1, sy = -1;
    x.GetVec(ic->element, "Scale", sx, sy);
    REXLOG_INFO("pdz_hud_icon: the briefing picture is {} (scale now {:.3f} {:.3f})", hide ? "off" : "as Rare's", sx, sy);
  }

  std::string TipButton(const char *bind, const char *pad, bool keys)
  {
    std::string v = keys ? rex::cvar::GetFlagByName(bind) : std::string();
    if (v.empty())
    {
      return pad;
    }
    std::string out;
    for (const char c : v)
    {
      out += c == ',' ? std::string(" or ") : std::string(1, c);
    }
    return out;
  }

  void TipTick(PPCContext &ctx, uint8_t *base, uint32_t hud)
  {
    const int test = REXCVAR_GET(pdz_test_tip_Sun20Dec);
    const uint32_t game = L32(base, 0x82D6BFD8);
    if (test)
    {
      REXCVAR_SET(pdz_test_tip_Sun20Dec, 0);
      const uint32_t jo = L32(base, 0x82E3C3E4);
      if (test == 1)
      {
        for (uint32_t id = 0x4003E; id <= 0x40054; ++id)
        {
          REXLOG_INFO("pdz_cover_tip: Rare's text {:05X}: '{}'", id, TextOfId(ctx, base, id));
        }
      }
      else if (Ok(base, jo, 0x1D70))
      {
        g_tip = Tip{true, test == 2, jo, LF(base, kGame + 0x6C), -1.0f};
        REXLOG_INFO("pdz_cover_tip: test: as if Rare's cover tip ({}) came up now, level {}", test == 2 ? "Toggle" : "Hold", Ok(base, game, 26) ? base[game + 25] : 255);
      }
    }
    if (!g_tip.pending)
    {
      return;
    }
    const float now = LF(base, kGame + 0x6C);
    if (!Ok(base, g_tip.player, kParticipantOf + 4) || now < g_tip.shown || now - g_tip.shown > 120.0f)
    {
      g_tip = Tip{}; // another level, or Rare's texts never left the screen
      return;
    }
    if (HudOf(base, g_tip.player) != hud)
    {
      return;
    }
    if (pdz::squadcross::RareTextUp(base, g_tip.player))
    {
      g_tip.clear = -1.0f;
      return;
    }
    if (g_tip.clear < 0.0f)
    {
      g_tip.clear = now;
    }
    if (now - g_tip.clear < 0.5f)
    {
      return;
    }
    const uint32_t player = g_tip.player;
    const bool out = g_tip.toggle && REXCVAR_GET(pdz_cover_roll_out_Tue01Dec), in = REXCVAR_GET(pdz_cover_roll_into_cover_Wed02Dec);
    // (Sun 20 Dec, B7) two tips, one after the other: out of cover, then into it
    const bool first = out && g_tip.step == 0;
    const Tip was = g_tip;
    g_tip = Tip{};
    if (!REXCVAR_GET(pdz_cover_roll_tip_Sun20Dec) || (!out && !in))
    {
      return;
    }
    if (first && in)
    {
      g_tip = Tip{true, was.toggle, player, now, -1.0f, 1};
    }
    const bool keys = pdz::mouse::MouseIsLastDevice();
    const std::string dodge = TipButton("keybind_left_shoulder", "Left Bumper", keys), a = TipButton("keybind_a", "A", keys);
    const std::string stick = keys ? std::string("movement keys") : std::string("Left Stick");
    // (the owner's wording in Rare's own terms: his tips say "Press Left Bumper to dodge", "Left Stick", "Press and hold A")
    const std::string text = first ? fmt::format("Dodge out of cover by pressing {}. Use the {} to select your direction.", dodge, stick)
                                   : fmt::format("Hold {} while dodging to enter nearby cover.", a);
    const uint32_t id = 0x5A5A8000u | (uint32_t(std::hash<std::string>{}(text)) & 0x7FFFu);
    if (!pdz::allytalk::SetLabel(id, text.c_str()))
    {
      return;
    }
    rex::CallFrame frame(ctx);
    const uint32_t at = rex::ppc::stack_push(frame.ctx, base, std::string(8, '\0').data(), 8);
    S32(base, at, id);
    S32(base, at + 4, first ? kTipDodge : kTipCoverHold); // Rare's pictures: the dodge, and A held down for cover
    frame.ctx.r3.u64 = player;
    frame.ctx.r4.u64 = at;
    __imp__sub_822F6DA0(frame.ctx, base);
    REXLOG_INFO("pdz_cover_tip: shown after Rare's: '{}' ({})", text, keys ? "keyboard" : "controller");
  }
} // namespace

REX_HOOK_RAW(sub_822F6DA0)
{
  const uint32_t player = ctx.r3.u32, at = ctx.r4.u32;
  const uint32_t id = Ok(base, at, 8) ? L32(base, at) : 0, scene = id ? L32(base, at + 4) : 0;
  __imp__sub_822F6DA0(ctx, base);
  const bool toggle = scene == kTipCoverToggle || scene == kTipLeaveToggle, hold = scene == kTipCoverHold || scene == kTipLeaveHold;
  const uint32_t game = L32(base, 0x82D6BFD8);
  const int level = Ok(base, game, 26) ? base[game + 25] : 255;
  REXLOG_INFO("pdz_cover_tip: Rare's tip {:05X} (picture {:08X}){}, level {}", id, scene,
              toggle ? ": cover, Toggle" : hold ? ": cover, Hold" : "", level);
  if ((toggle || hold) && level == 0 && !pdz::squadcross::SplitScreen(base))
  {
    g_tip = Tip{true, toggle, player, LF(base, kGame + 0x6C), -1.0f};
  }
  else if (g_tip.pending)
  {
    g_tip.clear = -1.0f; // (another tip of his: ours waits for it)
  }
}

// Rare's HUD message update (hud), every frame per HUD: with pdz_squad_cross_log_Mon30Nov, the HUD's layout logged once
// per HUD scene, on any level (for placing the cross clear of Rare's HUD).
REX_EXTERN(__imp__sub_823B2390);
REX_HOOK_RAW(sub_823B2390)
{
  const uint32_t hud = ctx.r3.u32;
  __imp__sub_823B2390(ctx, base);
  if (Ok(base, hud, 0x1A0))
  {
    IconTick(ctx, base, hud);
    TipTick(ctx, base, hud);
  }
  static uint32_t s_dumped = 0;
  if (!Log() || !Ok(base, hud, 4))
  {
    return;
  }
  const uint32_t scene = L32(base, hud);
  if (scene && scene != s_dumped && Ok(base, scene, 4))
  {
    s_dumped = scene;
    REXLOG_INFO("pdz_squad_cross: HUD layout of HUD {:08X} (scene {:08X}):", hud, scene);
    Xui x(ctx, base);
    x.Tree(scene, 0);
  }
}

// Rare's pick poll of a ring label: nothing while the ring shows our cross (the D-pad is ours then; a tap given back
// to the game must not pick).
REX_HOOK_RAW(sub_823E2F08)
{
  if (g_ours.load() && pdz::squadcross::On())
  {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_823E2F08(ctx, base);
}
