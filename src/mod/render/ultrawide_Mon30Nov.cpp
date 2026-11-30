// Ultrawide (21:9 and wider) picture, Mon 30 Nov 2026. Setting pdz_ultrawide_Mon30Nov. TU3 addresses.
//
// The game draws a 1280x720 frame for a 16:9 screen. On a wider window that frame was shown at 16:9 with black bars at
// the sides. Here, in play, the same frame holds a WIDER view (more to the left and right, the same up and down:
// "Hor+"), and the presenter shows it at the wide aspect, so it fills an ultrawide window. The display mode, the
// resolution and the refresh rate are never touched: only what is drawn into the frame and the aspect it is shown at.
//
// The parts:
//   - Rare's camera asks sub_82653FC0(camera) for its aspect ((its viewport's w / h) / (the screen's w / h) x the
//     camera's own aspect; split screen is already in there). While the picture is wide the answer is multiplied by
//     the factor (wide aspect / 16:9) for everything that builds the picture: the projection (826536F8, the call at
//     8265376C), the camera manager's view set-up (8220D7E0 ...), the field-of-view getters. A camera rebuilds its
//     projection only when its dirty byte (+0x54) is set: the rebuild's hook sets it when the factor has changed.
//   - Two of Rare's helpers turn a place on the SCREEN into a direction and back (826546B8: screen -> view, used by
//     the unproject 826544A8: the shot's direction, the aim; 826547D0: view -> screen, used for what the HUD pins to
//     things in the world). The game's 2D layer still thinks in a 16:9 screen (it is drawn squeezed into the middle,
//     below), so these two keep the 16:9 aspect: with Hor+ a 16:9 screen position through the 16:9 aspect is exactly
//     the same direction as the true position through the wide one. The weapon's spread (82240BAC) compares the
//     camera's aspect with the screen's: it keeps 16:9 too, so the spread is Rare's.
//   - The presenter (native_present.cpp) is given the frame's width x the factor as the display aspect: it letterboxes
//     or fills as it does for any aspect. On a 16:9 screen a wide setting therefore shows the wide picture with bars
//     above and below: the preview.
//   - The 2D layer (HUD, text, prompts) is drawn by the native renderer 1 / factor as wide about the middle of the
//     screen, so it keeps its shape and sits in the middle 16:9 of the wide picture (pdz_ultrawide_hud_Mon30Nov).
//     Shapes that span the whole screen (fades, flashes) are left at full width.
//   - Menus, loading screens and cutscenes stay 16:9 (pillarboxed on a wide window): they are composed for 16:9.
//     Split screen stays 16:9 too (each view's HUD would have to be squeezed about its own middle).
#include "ultrawide_Mon30Nov.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <tuple>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>

#include "../guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_STRING(pdz_ultrawide_Mon30Nov, "auto", "Render",
                      "Ultrawide picture in play (Mon 30 Nov): \"auto\" = when the game's window is wider than 16:9 the "
                      "view is widened to fill it (more to the left and right, the same up and down), \"off\" = always "
                      "16:9 with bars at the sides, or an aspect to force: \"21:9\", \"32:9\", \"2.39\". A forced aspect on "
                      "a 16:9 screen shows the wide picture with bars above and below (a preview). Menus, loading "
                      "screens and cutscenes stay 16:9. The display mode is never changed")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_ultrawide_hud_Mon30Nov, "centre", "Render",
                      "Ultrawide: the HUD and other 2D parts. \"centre\" = they keep their shape, in the middle 16:9 of "
                      "the wide picture; \"stretch\" = stretched over the whole width (as the frame is)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_ultrawide_cutscenes_Mon30Nov, false, "Render",
                    "Ultrawide: cutscenes wide too. Off = cutscenes at 16:9, as they were composed (things outside "
                    "the 16:9 frame were never meant to be seen)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_ultrawide_log_Mon30Nov, false, "Debug",
                    "Ultrawide: log each change of the picture's aspect with the reason, and the window's size")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_ultrawide_census_Mon30Nov, false, "Debug",
                    "Ultrawide (development): every 5 s, one frame's draws counted by call site, kind, vertex shader and "
                    "position format, with whether each is treated as 2D")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82653FC0); // a camera's aspect (camera) -> f1
REX_EXTERN(__imp__sub_826536F8); // a camera's projection, rebuilt when its dirty byte (+0x54) is set (camera)

namespace
{
  constexpr float kBase = 16.0f / 9.0f;
  constexpr uint32_t kGame = 0x82D6BFD8, kPlayerOne = 0x82E3C3E4;
  std::atomic<float> g_factor{1.0f};
  std::atomic<bool> g_hud_centre{true};
  std::atomic<uint32_t> g_generation{1}; // bumped when the factor changes (cameras rebuild)

  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }

  // The game's window (this process's largest visible top-level window): its client area's aspect. UI-free: Win32
  // reads only, once a second.
  struct Find
  {
    DWORD pid;
    HWND best;
    LONG area;
  };
  BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lp)
  {
    Find *f = reinterpret_cast<Find *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != f->pid || !IsWindowVisible(hwnd))
    {
      return TRUE;
    }
    RECT rc;
    if (GetClientRect(hwnd, &rc) && (rc.right * rc.bottom) > f->area)
    {
      f->area = rc.right * rc.bottom;
      f->best = hwnd;
    }
    return TRUE;
  }
  float WindowAspect(int *w, int *h)
  {
    static HWND window = nullptr;
    if (!window || !IsWindow(window) || !IsWindowVisible(window))
    {
      Find f{GetCurrentProcessId(), nullptr, 0};
      EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&f));
      window = f.best;
    }
    RECT rc{};
    if (!window || !GetClientRect(window, &rc) || rc.bottom < 100 || rc.right < 100)
    {
      *w = *h = 0;
      return 0.0f;
    }
    *w = int(rc.right), *h = int(rc.bottom);
    return float(rc.right) / float(rc.bottom);
  }

  // The setting as an aspect: 0 = off, -1 = auto, else the aspect (at least 16:9, at most 32:9).
  float Wanted(const std::string &text)
  {
    std::string t;
    for (char c : text)
    {
      if (c != ' ' && c != '"')
      {
        t += char(std::tolower(static_cast<unsigned char>(c)));
      }
    }
    if (t.empty() || t == "off" || t == "false" || t == "0" || t == "16:9")
    {
      return 0.0f;
    }
    if (t == "auto" || t == "true" || t == "on")
    {
      return -1.0f;
    }
    float aspect = 0.0f;
    const size_t colon = t.find(':');
    try
    {
      if (colon != std::string::npos)
      {
        const float a = std::stof(t.substr(0, colon)), b = std::stof(t.substr(colon + 1));
        // "21:9" is the trade name of 64:27 panels (2560x1080; 3440x1440 is 2.39)
        aspect = (a == 21.0f && b == 9.0f) ? 64.0f / 27.0f : b > 0.0f ? a / b : 0.0f;
      }
      else
      {
        aspect = std::stof(t);
      }
    }
    catch (...)
    {
      return 0.0f;
    }
    return aspect < kBase * 1.02f ? 0.0f : std::min(aspect, 32.0f / 9.0f);
  }
} // namespace

namespace
{
  // The 2D layer, by who draws it (a census of a frame's draws by call site, Subway, 30 Nov):
  //   - Rare's 2D library (call sites 827B552C / 827B58FC / 827B592C / 827B5C30, vertex shader B112C5F1F7D11ADF):
  //     panels, bars, frames, plain shapes;
  //   - the game's own HUD quads (82266334: the ammo bars, icons; 822723F0; vertex shader C5C7750AF6B23832);
  //   - the font drawer (826A5D3C, vertex shader D85D6FC7E336C147): all text and digits.
  // Not 2D: the 3D scene's own screen-space passes (glow, resolves, post effects: 825Fxxxx-8262xxxx) and the
  // whole-screen pass from 8240B3E0: they are part of the picture.
  bool Is2D(uint32_t caller, uint64_t vs_hash)
  {
    return (caller >= 0x827B0000u && caller < 0x827C0000u) || vs_hash == 0xB112C5F1F7D11ADFull ||
           vs_hash == 0xC5C7750AF6B23832ull || vs_hash == 0xD85D6FC7E336C147ull;
  }
} // namespace

namespace pdz::ultrawide
{
  float Factor() { return g_factor.load(std::memory_order_relaxed); }

  uint32_t DisplayWidth(uint32_t front_width)
  {
    const float f = Factor();
    return f > 1.0f ? uint32_t(std::lround(float(front_width) * f)) : front_width;
  }

  void OnSwap(const uint8_t *base)
  {
    // (Swaps come from the game's thread in play and from the loading thread during a load: one at a time here)
    static std::mutex swap_mutex;
    std::lock_guard swap_lock(swap_mutex);
    static std::string seen_text;
    static float wanted = -2.0f;
    static float window_aspect = 0.0f;
    static int window_w = 0, window_h = 0;
    static auto window_read = std::chrono::steady_clock::time_point{};
    const std::string text = REXCVAR_GET(pdz_ultrawide_Mon30Nov);
    if (wanted == -2.0f || text != seen_text)
    {
      seen_text = text;
      wanted = Wanted(text);
    }
    {
      const std::string hud = REXCVAR_GET(pdz_ultrawide_hud_Mon30Nov);
      g_hud_centre.store(hud != "stretch", std::memory_order_relaxed);
    }
    float aspect = 0.0f;
    const char *why = "off";
    if (wanted != 0.0f)
    {
      // In play: player 1 is a human player's character in a level, and no cutscene plays.
      const uint32_t player = L32(base, kPlayerOne);
      const bool in_level = Guest(player) && L32(base, player + 12) == 2;
      const uint32_t cutscene_player = L32(base, kGame + 68);
      const bool cutscene = Guest(cutscene_player) && L32(base, cutscene_player + 12) == 3;
      // Split screen (two or more local players): 16:9. Each view's HUD sits in its own part of the screen, and the
      // 2D layer is drawn about the middle of the whole screen: not handled.
      static uint32_t local_players = 0, counted = 0;
      if (in_level && counted++ % 60 == 0)
      {
        uint32_t users = 0, node = L32(base, 0x82E34224);
        for (uint32_t n = 0; Guest(node) && (node & 3u) == 0 && n < 64 && pdz::guestmem::Ok(base, node, 1684);
             node = L32(base, node + 4), ++n)
        {
          const uint32_t user = L32(base, node + 1680);
          if (L32(base, node + 944) == 2 && user < 4)
          {
            users |= 1u << user;
          }
        }
        local_players = 0;
        for (; users; users &= users - 1)
        {
          ++local_players;
        }
      }
      // A level's first second: the player exists before the opening cutscene starts (measured: 0.9 s). Wide only
      // once the level has run for a second, or as soon as a cutscene has played in it, so the picture does not
      // go wide, back to 16:9 for the cutscene, and wide again.
      static auto level_since = std::chrono::steady_clock::time_point{};
      static bool was_in_level = false, cutscene_seen = false;
      const auto now_level = std::chrono::steady_clock::now();
      if (in_level && !was_in_level)
      {
        level_since = now_level;
        cutscene_seen = false;
      }
      was_in_level = in_level;
      cutscene_seen = cutscene_seen || (in_level && cutscene);
      const bool settling = in_level && !cutscene_seen && now_level - level_since < std::chrono::milliseconds(1200);
      if (!in_level)
      {
        counted = 0;
        why = "not in a level (menu / loading): 16:9";
      }
      else if (settling)
      {
        why = "a level's first second: 16:9";
      }
      else if (local_players > 1)
      {
        why = "split screen: 16:9";
      }
      else if (cutscene && !REXCVAR_GET(pdz_ultrawide_cutscenes_Mon30Nov))
      {
        why = "a cutscene: 16:9";
      }
      else if (wanted > 0.0f)
      {
        aspect = wanted;
        why = "the forced aspect";
      }
      else
      {
        const auto now = std::chrono::steady_clock::now();
        if (now - window_read > std::chrono::seconds(1))
        {
          window_read = now;
          window_aspect = WindowAspect(&window_w, &window_h);
        }
        if (window_aspect >= kBase * 1.02f)
        {
          aspect = std::min(window_aspect, 32.0f / 9.0f);
          why = "the window is wider than 16:9";
        }
        else
        {
          why = "the window is 16:9 or narrower";
        }
      }
    }
    const float factor = aspect > 0.0f ? aspect / kBase : 1.0f;
    const float old = g_factor.load(std::memory_order_relaxed);
    if (std::fabs(factor - old) > 0.0005f)
    {
      g_factor.store(factor, std::memory_order_relaxed);
      g_generation.fetch_add(1, std::memory_order_relaxed);
      static int said = 0;
      if (REXCVAR_GET(pdz_ultrawide_log_Mon30Nov) || said < 6)
      {
        ++said;
        REXLOG_INFO("pdz_ultrawide: the picture is now {:.3f}:1 ({}; {:.3f} x 16:9; setting '{}'; window {} x {}); the HUD {}",
                    factor * kBase, why, factor, text, window_w, window_h,
                    g_hud_centre.load() ? "keeps its shape in the middle" : "is stretched");
      }
    }
  }

  bool CensusOn() { return REXCVAR_GET(pdz_ultrawide_census_Mon30Nov); }

  bool SqueezeDraw(uint32_t caller, uint32_t kind, uint64_t vs_hash, uint32_t vte_flags, uint32_t rt0, uint32_t frame,
                   float x_lo, float x_hi, bool textured)
  {
    const float f = Factor();
    // A plain (untextured) shape over the whole screen is a fade or a flash: it must cover the wide picture too. A
    // textured one (a scope's rings, a menu's panel) keeps its shape in the middle like the rest.
    // (x_lo / x_hi are the vertices' own x: the 2D layer's shaders take a 640-wide screen, 0 at the left.)
    const bool full_width = !textured && x_lo <= x_hi && x_lo <= 13.0f && x_hi >= 627.0f;
    const bool two_d = Is2D(caller, vs_hash);
    if (REXCVAR_GET(pdz_ultrawide_census_Mon30Nov))
    {
      static std::mutex mu;
      static std::map<std::tuple<uint32_t, uint32_t, uint64_t, uint32_t, uint32_t>, uint32_t> counts;
      static uint32_t census_frame = 0;
      static int detail = 0;
      static auto last = std::chrono::steady_clock::time_point{};
      std::lock_guard lock(mu);
      const auto now = std::chrono::steady_clock::now();
      if (census_frame == 0 && now - last > std::chrono::seconds(5))
      {
        census_frame = frame;
        last = now;
        counts.clear();
        detail = 0;
      }
      if (census_frame != 0)
      {
        if (frame == census_frame)
        {
          ++counts[{caller, kind, vs_hash, vte_flags, rt0}];
          if ((two_d || caller < 0x82500000u || caller > 0x82630000u) && caller != 0x82710E30u && detail++ < 140)
          {
            REXLOG_INFO("pdz_ultrawide: census frame {}: draw from {:08X}: x from {:.1f} to {:.1f} (its own units), {}{}", census_frame,
                        caller, x_lo, x_hi, textured ? "textured" : "plain", x_lo > x_hi ? " (not known)" : full_width ? " (the whole width: not squeezed)" : "");
          }
        }
        else
        {
          for (const auto &[key, n] : counts)
          {
            const uint32_t c = std::get<0>(key), flags = std::get<3>(key);
            REXLOG_INFO("pdz_ultrawide: census frame {}: {} draw(s) from {:08X}, kind {}, VS {:016x}, position format {:#x}, "
                        "target {:08X}: {}",
                        census_frame, n, c, std::get<1>(key), std::get<2>(key), flags, std::get<4>(key),
                        Is2D(c, std::get<2>(key)) ? "2D" : "picture");
          }
          census_frame = 0;
        }
      }
    }
    return two_d && !full_width && f > 1.0f && g_hud_centre.load(std::memory_order_relaxed);
  }
} // namespace pdz::ultrawide

// sub_82653FC0(camera) -> f1: the camera's aspect.
REX_HOOK_RAW(sub_82653FC0)
{
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_82653FC0(ctx, base);
  const float f = g_factor.load(std::memory_order_relaxed);
  if (f == 1.0f)
  {
    return;
  }
  // 16:9 for the screen <-> direction helpers and the weapon spread (see the top of the file); wide for the rest.
  if (lr == 0x826546D8u || lr == 0x826547F4u || lr == 0x82240BB0u)
  {
    return;
  }
  ctx.f1.f64 = double(float(ctx.f1.f64) * f);
}

// sub_826536F8(camera): rebuilds the projection when the camera's dirty byte is set. A camera that has not been
// rebuilt since the factor changed is marked dirty first.
REX_HOOK_RAW(sub_826536F8)
{
  struct Seen
  {
    uint32_t camera, generation;
  };
  static thread_local Seen seen[32] = {};
  const uint32_t camera = ctx.r3.u32, generation = g_generation.load(std::memory_order_relaxed);
  if (Guest(camera))
  {
    Seen &s = seen[(camera >> 4) & 31];
    if (s.camera != camera || s.generation != generation)
    {
      // (a camera first seen at generation 1 was never widened: nothing to redo)
      if (!(s.camera != camera && generation == 1))
      {
        base[camera + 0x54] = 1;
      }
      s.camera = camera;
      s.generation = generation;
    }
  }
  __imp__sub_826536F8(ctx, base);
}
