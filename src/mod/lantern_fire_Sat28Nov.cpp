// Sat 28 Nov (final 1.0.3): pdz_snd_lantern_fire_Sat28Nov (on). The Mansion's lanterns (level scenery: a flame in a
// four-sided glass cube, "_trans_LanternGlass") are silent; the game never asks for a fire sound on the Mansion. Each
// lantern's flame is one of Rare's placed emitters of the template aid_xml_emitter_level_4fire1 (the Mansion's level
// data names it 129 times). Here each such flame plays Rare's own STOCK_TORCH_FIRE (the loop Rare plays at its placed
// torch emitters on the multiplayer map Ruin) at the flame. Only the nearest few play (pdz_snd_lantern_fire_max_Sat28Nov, 3).
//   - Loudness (Sat 28 Nov, last fixes): full within 1 m beside the flame (pdz_snd_lantern_fire_range_m_Sat28Nov;
//     measured from the listener, the camera, as 1 m plus the height between them: most flames sit low), then a
//     straight fade to silence over the next 1.5 m (pdz_snd_lantern_fire_fade_m_Sat28Nov). Rare's engine has only
//     its own straight-line fade (zero at the sound's range, +324), so the range is set to the end of our fade and
//     the loudness is lifted inside it: every game frame the sound manager copies a sound's loudness (+332) into its
//     group (+96), which the 3D pass multiplies in (walls_Fri20Nov.cpp), so +332 is set each frame to
//     wanted / Rare's fade at this distance (at most pdz_snd_lantern_fire_lift_max_Sat28Nov). The send to the group
//     keeps the start's 1.0.
//   - Glass intact: muffled (Rare's low-pass, the amount the 3D pass's wall rule sub_821FD928 returns for the sound's
//     group raised to pdz_snd_lantern_fire_glass_lowpass_Sat28Nov) and quieter (pdz_snd_lantern_fire_glass_volume_
//     Sat28Nov). Both are OFF by default since 1.0.3 (low-pass 0, loudness 1.0: the muffle hid the fire's crackle),
//     so the glass rule below then changes nothing.
//     NOTE (Sat 28 Nov): shooting a lantern's glass does not reach the glass test below (no glass impact, no OPEN
//     line): the detection does not fire. To look at later; harmless while the muffle is off.
//   - Glass shot out: a bullet whose impact is glass (the surface record's impact cue names GLASS; Rare's impact
//     routine sub_8223F6B8, the hit data pdz_snd_hit_surface logs) within 0.5 m of a lantern's flame marks that
//     lantern OPEN for the rest of the level: unmuffled, normal loudness.
// How a flame is found: an emitter's template is at emitter +0x9C (the emitter tick sub_82613498 reads its velocity
// from template +0x144); the template is the level package's record, which the package stores right after its
// librarian path ("...\emitter\level\4fire1\default.xml"). Each new template pointer is checked once (the path within
// 512 bytes before it, memory checked readable); the lanterns are the emitters with that template, their world place
// (+0x64) as the emitter tick leaves it. Emitter ticks come from more than one thread: the list is behind a mutex and
// the sounds are started / stopped only on the game thread (Frame, from the physics manager's update).
// Logs: one line per lantern found (its place), one when a lantern opens, one when a loop starts (at most one per
// lantern every 5 s). Off = silent as before.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

#include "guest_readable_Sat21Nov.h"
#include "restored_voice_Wed18Nov.h"
#include "render/game_pace.h"

REXCVAR_DECLARE(bool, pdz_restored_sounds);
REXCVAR_DEFINE_BOOL(pdz_snd_lantern_fire_Sat28Nov, true, "Gameplay",
                    "Restored sound (Sat 28 Nov): the Mansion's lanterns play Rare's own torch fire loop at their flame "
                    "(within about 1 m)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_lantern_fire_range_m_Sat28Nov, 1.0, "Gameplay",
                      "pdz_snd_lantern_fire_Sat28Nov: full loudness within this many metres beside the flame (plus the "
                      "height between the flame and the listener)")
    .range(0.3, 5.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_lantern_fire_fade_m_Sat28Nov, 1.5, "Gameplay",
                      "pdz_snd_lantern_fire_Sat28Nov: past the full-loudness distance, the fire fades to silence over "
                      "this many metres (a straight fade)")
    .range(0.2, 5.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_lantern_fire_lift_max_Sat28Nov, 6.0, "Gameplay",
                      "pdz_snd_lantern_fire_Sat28Nov: the most the loudness is lifted over Rare's own straight-line "
                      "fade to give the full-then-fade curve")
    .range(1.0, 10.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_lantern_fire_glass_volume_Sat28Nov, 1.0, "Gameplay",
                      "pdz_snd_lantern_fire_Sat28Nov: the loudness behind intact glass (1.0 = as without glass; "
                      "0.707 = -3 dB)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_lantern_fire_glass_lowpass_Sat28Nov, 0.0, "Gameplay",
                      "pdz_snd_lantern_fire_Sat28Nov: the low-pass behind intact glass (Rare's wall-rule amount, 0 = none "
                      "(the default: no muffle) to 1 = the most; the game's own value is kept when it is higher)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_snd_lantern_fire_max_Sat28Nov, 3, "Gameplay",
                     "pdz_snd_lantern_fire_Sat28Nov: how many of the nearest lanterns may play at once")
    .range(1, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_snd_lantern_fire_log_Sat28Nov, false, "Debug",
                    "Log only: pdz_snd_lantern_fire_Sat28Nov's search (each new emitter template on the Mansion with the "
                    "emitter path found in front of it) and, for each playing fire, its loudness each time it changes "
                    "by a tenth (at most twice a second)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Thu 10 Dec, p38) the lantern flames on the Mansion are proven (gate + 14-level PROTECT); other levels' fire emitters
// (Bridge 12fire/12flame, Nightclub 2fire, Jungle 9fire/9flame, Arena 13fire1, MP Temple / Desert) are not: behind this
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_flames_all_levels_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec), with pdz_pt_lantern_flames_Wed09Dec: also every OTHER level's fire "
                    "emitters (Rare's emitter/level/<n>fire<k> / <n>flame<k>, candles, torches, braziers): the lamp of "
                    "Rare's nearest a flame (within 90 cm) moves onto it. Off = the Mansion's lantern flames (4fire1) only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_821FD928); // the 3D pass's wall rule for a sound group (r3 = the group) -> f1 the low-pass amount
REX_EXTERN(sub_824F4E68);        // the surface record of a surface id (r3) -> r3

namespace
{
  constexpr const char *kCue = "XACT_SOUNDBANK_STOCK_TORCH_FIRE";
  constexpr char kPath[] = "emitter\\level\\4fire1\\default.xml";
  constexpr float kOpenHitCm = 50.0f;
  constexpr int kMuffleSlots = 8;
  // The sound's send to its group is set from +332 when it joins the group (the heard-level meter: 1.04 for a start
  // written 1.05 on the next frame), so the loudness stays the start's 1.0 until then; the curve applies after it.
  constexpr int64_t kJoinMs = 400;

  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LF(const uint8_t *base, uint32_t a) { return std::bit_cast<float>(L32(base, a)); }
  void WF(uint8_t *base, uint32_t a, float v)
  {
    const uint32_t b = std::bit_cast<uint32_t>(v);
    uint8_t *p = base + a;
    p[0] = uint8_t(b >> 24), p[1] = uint8_t(b >> 16), p[2] = uint8_t(b >> 8), p[3] = uint8_t(b);
  }
  constexpr uint32_t kSoundRange = 324, kSoundVolume = 332; // a sound's range (cm) and loudness (restored_voice)
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u && (a & 3u) == 0; }
  int64_t NowMs()
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  struct Lantern
  {
    uint32_t em = 0;
    float pos[3] = {};
    int64_t seen_ms = 0;
    int index = 0;
    bool open = false;
    // game thread only
    uint32_t sound = 0;
    bool sound_open = false;
    int64_t logged_ms = -100000;
    int64_t retry_ms = 0; // after a refusal: not asked again before this
    int64_t level_ms = -100000; // the loudness log (pdz_snd_lantern_fire_log_Sat28Nov)
    int level_tenth = -1;
    int64_t start_ms = 0; // the loop's start: its loudness is held at 1.0 for kJoinMs (the group's send is taken then)
  };

  std::mutex g_mu;
  std::vector<Lantern> g_lanterns;                  // the Mansion's flames this level
  std::unordered_map<uint32_t, bool> g_templates;   // template pointer -> is the lantern flame's
  std::atomic<bool> g_level_on{false};              // the Mansion is running and the switch is on
  int g_found = 0;
  std::string g_level;
  int64_t g_level_check_ms = 0;
  std::atomic<uint32_t> g_muffle[kMuffleSlots] = {}; // sound groups of the lanterns behind glass (game thread)
  std::atomic<uint32_t> g_lowpass_bits{0};
  std::atomic<uint32_t> g_probe_em[2] = {}; // the two flames nearest the listener within 3 m (the fx probe's lines)
  // (Wed 9 Dec night, pdz_pt_lantern_flames_Wed09Dec, the renderer's lantern candles) every flame of the level seen
  // since it began, kept for the level (scenery does not move): world places, one per flame (Rare makes a flame's
  // emitter record anew when it comes back into range, so a place within 5 cm of a known one is that flame). Filled
  // while the Mansion runs and the renderer asks (pdz::lantern::Flames), whatever the sound switches say. Under g_mu.
  // (Thu 10 Dec, the owner 00:05 item 2) EVERY level: an emitter of the level whose template's path names a fire (fire, flame,
  // candle, torch, brazier, lantern under emitter\level\), the Mansion's 4fire1 too. kind = its path's index in g_fire_paths.
  struct FlameAt
  {
    std::array<float, 3> pos;
    uint16_t kind;
  };
  std::vector<FlameAt> g_flames;
  std::vector<std::string> g_fire_paths;                // this level's fire templates' paths (the census)
  std::unordered_map<uint32_t, int> g_fire_templates;   // template pointer -> index in g_fire_paths, -1 = not a fire
  std::atomic<bool> g_flames_want{false};
  std::atomic<bool> g_is_mansion{false};
  // the template's path (the "emitter..." text Rare keeps in the 2 KB before it), "" when none
  std::string TemplatePath(const uint8_t *base, uint32_t tmpl)
  {
    if (!Guest(tmpl) || tmpl <= 0x10000u + 2100u || !pdz::guestmem::Ok(base, tmpl - 2048u, 2048u))
    {
      return {};
    }
    const char *p = reinterpret_cast<const char *>(base + tmpl - 2048u);
    // (Thu 10 Dec) the nearest LEVEL path ("emitter\level\..."): the plain "emitter_ParticleEmitter123" next to it is the
    // placed emitter's own name, which says nothing of what it is
    for (size_t i = 2048 - 15; i-- > 0;)
    {
      if (std::memcmp(p + i, "emitter\\level\\", 14) == 0 || std::memcmp(p + i, "emitter/level/", 14) == 0 ||
          std::memcmp(p + i, "Emitter\\Level\\", 14) == 0 || std::memcmp(p + i, "emitter\\Level\\", 14) == 0)
      {
        size_t e = i;
        while (e < 2048 && p[e] >= 32 && p[e] < 127)
        {
          ++e;
        }
        return std::string(p + i, e - i);
      }
    }
    return {};
  }
  bool FirePath(std::string path)
  {
    for (char &ch : path)
    {
      ch = char(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (path.rfind("emitter\\level\\", 0) != 0 && path.rfind("emitter/level/", 0) != 0)
    {
      return false; // (weapons' and explosions' fires are not the level's fittings)
    }
    // (Thu 10 Dec) not a fitting's fire: fireflies (1, 10), fireworks (4), 10firerat1, the flare (078flarefire)
    for (const char *w : {"firefl", "firework", "firerat", "flarefire"})
    {
      if (path.find(w) != std::string::npos)
      {
        return false;
      }
    }
    for (const char *w : {"fire", "flame", "candle", "torch", "brazier", "lantern"})
    {
      if (path.find(w) != std::string::npos)
      {
        return true;
      }
    }
    return false;
  }

  bool IsLanternTemplate(const uint8_t *base, uint32_t tmpl)
  {
    // Each placed emitter has its own record (+0x9C), with its template's values at the template's offsets (the tick
    // reads the velocity at +0x144 for both). The lantern flame's template (4fire1) is told apart by three of its
    // values no other Mansion emitter template has: its two colours (+0x154, +0x198) and +0xAC = 1.2.
    if (Guest(tmpl) && pdz::guestmem::Ok(base, tmpl, 0x1A0) && L32(base, tmpl + 0x154) == 0xFF8040FFu &&
        L32(base, tmpl + 0x198) == 0xFFECC6FFu && L32(base, tmpl + 0xAC) == 0x3F99999Au)
    {
      return true;
    }
    if (!Guest(tmpl) || tmpl < 0x10000u + 520u || !pdz::guestmem::Ok(base, tmpl - 512u, 512u))
    {
      return false;
    }
    const char *p = reinterpret_cast<const char *>(base + tmpl - 512u);
    const size_t n = sizeof(kPath) - 1;
    for (size_t i = 0; i + n <= 512u; ++i)
    {
      if (std::memcmp(p + i, kPath, n) == 0)
      {
        return true;
      }
    }
    return false;
  }

  void StopAll(PPCContext &ctx, uint8_t *base)
  {
    for (Lantern &l : g_lanterns)
    {
      if (l.sound)
      {
        pdz::snd::Stop(ctx, base, l.sound);
      }
    }
    for (auto &m : g_muffle)
    {
      m.store(0, std::memory_order_relaxed);
    }
  }
} // namespace

namespace pdz::lantern
{
  // The emitter tick (fx_probe_Fri27Nov.cpp, after Rare's tick; any thread).
  void OnEmitter(const uint8_t *base, uint32_t em)
  {
    const bool sound = g_level_on.load(std::memory_order_relaxed);
    const bool light = g_flames_want.load(std::memory_order_relaxed); // (Thu 10 Dec: every level)
    if ((!sound && !light) || !Guest(em))
    {
      return;
    }
    const uint32_t tmpl = L32(base, em + 0x9C);
    std::lock_guard lock(g_mu);
    if (light)
    {
      // (Thu 10 Dec, item 2) the renderer's candles on every level: is this emitter a fire of the level's?
      auto ft = g_fire_templates.find(tmpl);
      if (ft == g_fire_templates.end())
      {
        const std::string path = TemplatePath(base, tmpl);
        int idx = -1;
        if (IsLanternTemplate(base, tmpl) || (REXCVAR_GET(pdz_pt_lantern_flames_all_levels_Thu10Dec) && FirePath(path)))
        {
          idx = int(g_fire_paths.size());
          g_fire_paths.push_back(path.empty() ? std::string("(4fire1 by its colours)") : path);
          REXLOG_INFO("pdz_pt_lantern_flames: fire template {:08X} on level '{}': {}", tmpl, g_level, g_fire_paths.back());
        }
        ft = g_fire_templates.emplace(tmpl, idx).first;
      }
      if (ft->second >= 0)
      {
        const float x = LF(base, em + 0x64), y = LF(base, em + 0x68), z = LF(base, em + 0x6C);
        // this flame's place (an emitter record made anew at a place within 5 cm keeps the entry: the newest place kept)
        bool known = false;
        for (auto &f : g_flames)
        {
          if ((f.pos[0] - x) * (f.pos[0] - x) + (f.pos[1] - y) * (f.pos[1] - y) + (f.pos[2] - z) * (f.pos[2] - z) < 5.0f * 5.0f)
          {
            f.pos = {x, y, z};
            known = true;
            break;
          }
        }
        if (!known && g_flames.size() < 512)
        {
          g_flames.push_back({{x, y, z}, uint16_t(ft->second)});
        }
      }
    }
    if (!sound)
    {
      return;
    }
    auto t = g_templates.find(tmpl);
    if (t == g_templates.end())
    {
      t = g_templates.emplace(tmpl, IsLanternTemplate(base, tmpl)).first;
      if (REXCVAR_GET(pdz_snd_lantern_fire_log_Sat28Nov) && g_templates.size() <= 64)
      {
        std::string path = "(no path in the 2 KB before it)";
        if (Guest(tmpl) && tmpl > 0x10000u + 2100u && pdz::guestmem::Ok(base, tmpl - 2048u, 2048u))
        {
          const char *p = reinterpret_cast<const char *>(base + tmpl - 2048u);
          for (size_t i = 2048 - 8; i-- > 0;)
          {
            if (std::memcmp(p + i, "emitter", 7) == 0)
            {
              size_t e = i;
              while (e < 2048 && p[e] >= 32 && p[e] < 127) ++e;
              path = std::string(p + i, e - i) + fmt::format(" ({} bytes before)", 2048 - i);
              break;
            }
          }
        }
        const bool rd = Guest(tmpl) && pdz::guestmem::Ok(base, tmpl, 0x1A0);
        REXLOG_INFO("pdz_snd_lantern_fire: template {:08X} (emitter {:08X} at ({:.0f} {:.0f} {:.0f})): {} | +AC {:08X} +154 {:08X} "
                    "+198 {:08X} -> {}", tmpl, em, LF(base, em + 0x64), LF(base, em + 0x68), LF(base, em + 0x6C), path,
                    rd ? L32(base, tmpl + 0xAC) : 0u, rd ? L32(base, tmpl + 0x154) : 0u, rd ? L32(base, tmpl + 0x198) : 0u,
                    t->second ? "a lantern flame" : "not");
      }
    }
    if (!t->second)
    {
      return;
    }
    const float x = LF(base, em + 0x64), y = LF(base, em + 0x68), z = LF(base, em + 0x6C);
    for (Lantern &l : g_lanterns)
    {
      if (l.em == em)
      {
        l.pos[0] = x, l.pos[1] = y, l.pos[2] = z;
        l.seen_ms = NowMs();
        return;
      }
    }
    if (g_lanterns.size() >= 512)
    {
      return;
    }
    Lantern l;
    l.em = em;
    l.pos[0] = x, l.pos[1] = y, l.pos[2] = z;
    l.seen_ms = NowMs();
    l.index = ++g_found;
    g_lanterns.push_back(l);
    REXLOG_INFO("pdz_snd_lantern_fire: lantern {} found: Rare's flame emitter {:08X} (4fire1) at ({:.0f} {:.0f} {:.0f})", l.index,
                em, x, y, z);
  }

  // (Wed 9 Dec night, pdz_pt_lantern_flames_Wed09Dec; the renderer's thread) the Mansion's flames seen so far this level,
  // world cm. want = the renderer's switch: the list is kept only while it asks. Empty off the Mansion.
  // (Thu 10 Dec) every level; kinds[i] = the flame's template path (the census). collect = keep finding flames (path tracing
  // on: emitters tick only while the world runs, so the list is kept ready for when the switch goes on); want = give them
  void Flames(bool collect, bool want, std::vector<std::array<float, 3>> &out, std::vector<std::string> *kinds)
  {
    out.clear();
    if (kinds)
    {
      kinds->clear();
    }
    g_flames_want.store(collect || want, std::memory_order_relaxed);
    if (!want)
    {
      return;
    }
    std::lock_guard lock(g_mu);
    out.reserve(g_flames.size());
    for (const FlameAt &f : g_flames)
    {
      out.push_back(f.pos);
      if (kinds)
      {
        kinds->push_back(f.kind < g_fire_paths.size() ? g_fire_paths[f.kind] : std::string());
      }
    }
  }

  bool NearProbe(uint32_t em)
  {
    return em && (g_probe_em[0].load(std::memory_order_relaxed) == em || g_probe_em[1].load(std::memory_order_relaxed) == em);
  }

  bool IsLantern(uint32_t em)
  {
    if (!g_level_on.load(std::memory_order_relaxed))
    {
      return false;
    }
    std::lock_guard lock(g_mu);
    for (const Lantern &l : g_lanterns)
    {
      if (l.em == em)
      {
        return true;
      }
    }
    return false;
  }

  // Rare's bullet impact (restored_sounds_r2_Tue17Nov.cpp's hook of sub_8223F6B8, before Rare's code; game thread):
  // object 0 = the level itself (the lanterns are level scenery), where = the hit place.
  void OnBulletHit(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t surface, uint32_t where)
  {
    if (!g_level_on.load(std::memory_order_relaxed) || Guest(object) || !Guest(where))
    {
      return;
    }
    const float hit[3] = {LF(base, where), LF(base, where + 4), LF(base, where + 8)};
    std::lock_guard lock(g_mu);
    Lantern *near = nullptr;
    float best = kOpenHitCm;
    for (Lantern &l : g_lanterns)
    {
      const float d = std::sqrt((l.pos[0] - hit[0]) * (l.pos[0] - hit[0]) + (l.pos[1] - hit[1]) * (l.pos[1] - hit[1]) +
                                (l.pos[2] - hit[2]) * (l.pos[2] - hit[2]));
      if (!l.open && d < best)
      {
        best = d;
        near = &l;
      }
    }
    if (!near)
    {
      return;
    }
    uint32_t record = 0;
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = surface;
      sub_824F4E68(frame.ctx, base);
      record = frame.ctx.r3.u32;
    }
    const uint32_t name = Guest(record) && pdz::guestmem::Ok(base, record, 144) ? L32(base, record + 140) : 0;
    if (!Guest(name) || !pdz::guestmem::Ok(base, name, 48))
    {
      return;
    }
    const char *t = reinterpret_cast<const char *>(base + name);
    const std::string cue(t, strnlen(t, 48));
    if (cue.find("GLASS") == std::string::npos)
    {
      return;
    }
    near->open = true;
    const bool rule = REXCVAR_GET(pdz_snd_lantern_fire_glass_lowpass_Sat28Nov) > 0.0 ||
                      REXCVAR_GET(pdz_snd_lantern_fire_glass_volume_Sat28Nov) < 1.0;
    REXLOG_INFO("pdz_snd_lantern_fire: lantern {} OPEN: its glass was shot ({}, {:.0f} cm from the flame): {}", near->index,
                cue, best,
                rule ? "its fire is clear and at full loudness for the rest of the level"
                     : "no effect (the glass muffle is off: low-pass 0, loudness 1.0)");
  }

  // Once a frame on the game thread (prop_motion_rate.cpp, the physics manager's update).
  void Frame(PPCContext &ctx, uint8_t *base)
  {
    const int64_t now = NowMs();
    if (now - g_level_check_ms >= 1000 || now < g_level_check_ms)
    {
      g_level_check_ms = now;
      const std::string level = pdz::pace::SpLevelName(base);
      const bool on = REXCVAR_GET(pdz_snd_lantern_fire_Sat28Nov) && REXCVAR_GET(pdz_restored_sounds) && level == "mansion";
      g_is_mansion.store(level == "mansion", std::memory_order_relaxed);
      if ((level != g_level && !level.empty()) || !on)
      {
        std::lock_guard lock(g_mu);
        if (level != g_level && !level.empty())
        {
          StopAll(ctx, base);
          g_lanterns.clear();
          g_flames.clear();
          g_fire_paths.clear();
          g_fire_templates.clear();
          g_templates.clear();
          g_found = 0;
          g_level = level;
        }
        else if (!on)
        {
          StopAll(ctx, base);
        }
      }
      g_level_on.store(on, std::memory_order_relaxed);
    }
    if (!g_level_on.load(std::memory_order_relaxed))
    {
      return;
    }
    g_lowpass_bits.store(std::bit_cast<uint32_t>(float(REXCVAR_GET(pdz_snd_lantern_fire_glass_lowpass_Sat28Nov))),
                         std::memory_order_relaxed);
    const float range_cm = float(REXCVAR_GET(pdz_snd_lantern_fire_range_m_Sat28Nov)) * 100.0f;
    const int max_n = REXCVAR_GET(pdz_snd_lantern_fire_max_Sat28Nov);
    std::lock_guard lock(g_mu);
    // the flames gone from Rare's list (not ticked for 3 s): their sound stops, they are forgotten
    for (size_t i = g_lanterns.size(); i-- > 0;)
    {
      if (now - g_lanterns[i].seen_ms > 3000)
      {
        if (g_lanterns[i].sound)
        {
          pdz::snd::Stop(ctx, base, g_lanterns[i].sound);
        }
        g_lanterns.erase(g_lanterns.begin() + std::ptrdiff_t(i));
      }
    }
    // the nearest few within reach of the listener: started 30 cm past the range, stopped 80 cm past it
    // The range is the 1 m beside the flame plus the height between it and the listener (the camera, about a metre
    // over a standing player's feet; most flames sit low), at most 2.5 m more: started just inside it, stopped 50 cm
    // past it.
    // full = that reach, end = full + the fade: the sound's range is the end (Rare's fade reaches zero there).
    const float fade_cm = float(REXCVAR_GET(pdz_snd_lantern_fire_fade_m_Sat28Nov)) * 100.0f;
    std::vector<std::pair<float, size_t>> near;
    std::vector<float> reach(g_lanterns.size(), range_cm), dist(g_lanterns.size(), -1.0f);
    for (size_t i = 0; i < g_lanterns.size(); ++i)
    {
      float where[3] = {};
      const float d = pdz::snd::ListenerCm(base, g_lanterns[i].pos, where);
      dist[i] = d;
      if (d < 0.0f)
      {
        continue;
      }
      reach[i] = range_cm + std::clamp(std::fabs(where[1] - g_lanterns[i].pos[1]), 0.0f, 250.0f);
      if (d < reach[i] + fade_cm + (g_lanterns[i].sound ? 50.0f : -5.0f))
      {
        near.emplace_back(d, i);
      }
    }
    std::sort(near.begin(), near.end());
    {
      uint32_t pe[2] = {};
      int k = 0;
      for (const auto &[d, i] : near)
      {
        if (k < 2 && d < 300.0f)
        {
          pe[k++] = g_lanterns[i].em;
        }
      }
      g_probe_em[0].store(pe[0], std::memory_order_relaxed);
      g_probe_em[1].store(pe[1], std::memory_order_relaxed);
    }
    std::vector<bool> keep(g_lanterns.size(), false);
    for (size_t k = 0; k < near.size() && int(k) < max_n; ++k)
    {
      keep[near[k].second] = true;
    }
    int muffled = 0;
    for (size_t i = 0; i < g_lanterns.size(); ++i)
    {
      Lantern &l = g_lanterns[i];
      if (l.sound && (!keep[i] || !pdz::snd::Alive(base, l.sound) || l.sound_open != l.open))
      {
        pdz::snd::Stop(ctx, base, l.sound);
      }
      if (keep[i] && !l.sound && now >= l.retry_ms)
      {
        pdz::snd::Result why = pdz::snd::Result::kStarted;
        pdz::snd::NextRangeM((reach[i] + fade_cm) / 100.0f);
        l.sound = pdz::snd::Start(ctx, base, kCue, l.pos, 1.0f, why, 16); // (the send stays 1.0; the loudness below)
        pdz::snd::NextRangeM(0.0f);
        l.sound_open = l.open;
        l.start_ms = now;
        if (!l.sound)
        {
          l.retry_ms = now + 500;
        }
        if (now - l.logged_ms >= 5000 || now < l.logged_ms)
        {
          l.logged_ms = now;
          const float d = pdz::snd::ListenerCm(base, l.pos);
          REXLOG_INFO("pdz_snd_lantern_fire: lantern {} {}: {} at {:.2f} m from the listener (full loudness within {:.2f} m: "
                      "1 m beside the flame + the height to the listener; silent from {:.2f} m), {}", l.index,
                      l.sound ? "loop started" : "loop NOT started", kCue, d / 100.0f, reach[i] / 100.0f,
                      (reach[i] + fade_cm) / 100.0f,
                      l.sound ? (l.open ? std::string("glass shot out: clear, full loudness")
                                 : (REXCVAR_GET(pdz_snd_lantern_fire_glass_lowpass_Sat28Nov) > 0.0 ||
                                    REXCVAR_GET(pdz_snd_lantern_fire_glass_volume_Sat28Nov) < 1.0)
                                     ? fmt::format("behind its glass: muffled (low-pass {:.2f}), loudness {:.3f}",
                                                   REXCVAR_GET(pdz_snd_lantern_fire_glass_lowpass_Sat28Nov),
                                                   REXCVAR_GET(pdz_snd_lantern_fire_glass_volume_Sat28Nov))
                                     : std::string("no muffle (glass low-pass 0, loudness 1.0: the glass rule has no "
                                                   "effect)"))
                              : std::string(pdz::snd::Text(why)));
        }
      }
      if (l.sound && dist[i] >= 0.0f && now - l.start_ms >= kJoinMs)
      {
        // wanted: 1 within full, a straight fade to 0 at end; Rare's own fade at this distance: 1 - d / range
        const float d = dist[i], full = reach[i], end = reach[i] + fade_cm;
        const float wanted = d <= full ? 1.0f : std::max(0.0f, (end - d) / fade_cm);
        const float range = LF(base, l.sound + kSoundRange);
        const float rare = range > 1.0f ? std::max(0.0f, 1.0f - d / range) : 0.0f;
        const float lift_max = float(REXCVAR_GET(pdz_snd_lantern_fire_lift_max_Sat28Nov));
        const float lift = rare > 0.001f ? std::min(lift_max, wanted / rare) : 0.0f;
        const float gain = l.open ? 1.0f : float(REXCVAR_GET(pdz_snd_lantern_fire_glass_volume_Sat28Nov));
        WF(base, l.sound + kSoundVolume, gain * lift);
        const int tenth = int(std::lround(std::min(wanted, rare * lift) * 10.0f));
        if (REXCVAR_GET(pdz_snd_lantern_fire_log_Sat28Nov) && tenth != l.level_tenth &&
            (now - l.level_ms >= 500 || now < l.level_ms))
        {
          l.level_tenth = tenth;
          l.level_ms = now;
          REXLOG_INFO("pdz_snd_lantern_fire: lantern {} loudness {:.2f} of full at {:.2f} m (full within {:.2f} m, silent from "
                      "{:.2f} m; Rare's fade {:.2f} x our lift {:.2f}, x {:.3f} for the glass: loudness +332 = {:.3f})",
                      l.index, rare * lift, d / 100.0f, full / 100.0f, end / 100.0f, rare, lift, gain, gain * lift);
        }
      }
      if (l.sound && !l.open && muffled < kMuffleSlots)
      {
        // the sound's group (sound +0 -> +12): the 3D pass's low-pass is raised for it (the hook below)
        const uint32_t s0 = L32(base, l.sound);
        const uint32_t group = Guest(s0) ? L32(base, s0 + 12) : 0;
        if (Guest(group))
        {
          g_muffle[muffled++].store(group, std::memory_order_relaxed);
        }
      }
    }
    for (int m = muffled; m < kMuffleSlots; ++m)
    {
      g_muffle[m].store(0, std::memory_order_relaxed);
    }
  }
} // namespace pdz::lantern

// The 3D pass's wall rule (sub_821FCFE0 -> sub_821FD928, once per sound group per audio update): its result (f1) is
// the low-pass amount the next call (sub_82208638) applies. For a lantern behind its glass it is at least the glass
// value. A compare against at most 8 words: no locks, no calls.
REX_HOOK_RAW(sub_821FD928)
{
  const uint32_t group = ctx.r3.u32;
  __imp__sub_821FD928(ctx, base);
  if (!g_level_on.load(std::memory_order_relaxed))
  {
    return;
  }
  for (const auto &m : g_muffle)
  {
    if (m.load(std::memory_order_relaxed) == group && group)
    {
      const double lp = double(std::bit_cast<float>(g_lowpass_bits.load(std::memory_order_relaxed)));
      if (ctx.f1.f64 < lp)
      {
        ctx.f1.f64 = lp;
      }
      return;
    }
  }
}
