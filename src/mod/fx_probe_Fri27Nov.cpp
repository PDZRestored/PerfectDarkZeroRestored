// Fri 27 Nov (day job, part 4): the effects system per frame (pdz_fx_probe_log, log only, off). TU3 addresses, from a
// read of Rare's particle code (this job's research):
//   - the task "particleSystemTick" (sub_82610D50, from the main tick's task table at 82D33F30) runs once a game frame
//     with the frame's dt: sub_82610AC8 ticks every emitter (sub_82613498(emitter, dt): rotation, life, spawning
//     along the segment from its last world place +0x64 to its new one) and every particle buffer
//     (sub_82615258(buffer, dt): +0x4410 gathers dt, the particles move only when it passes the buffer's threshold
//     +0x4414, which sub_826197F0 sets to 0 for a buffer drawn the frame before and 0.5 s for one that was not);
//   - an attached emitter (parent link +0xB4 / +0xB8, bone +0xBC) takes its world place from its parent's model
//     matrices at tick time (sub_8260F558 / sub_82618BA0);
//   - the quads are built on the CPU at draw time from Rare's camera record (sub_82619100).
// This log counts, per buffer, the frames whose call moved its particles and, per attached emitter, the frames its
// world place changed and the gaps between changes (1 = every frame; 4 = every fourth frame: 30 Hz at 120). A summary
// every 10 s; with pdz_fx_probe_frames a per-frame line for the first attached emitters (place, step, parent's place).
// Changes nothing in the game. One cvar read per call when off.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <mutex>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>

#include "guest_readable_Sat21Nov.h"
#include "restored_voice_Wed18Nov.h"

REXCVAR_DEFINE_BOOL(pdz_fx_probe_log, false, "Debug",
                    "Log only (Fri 27 Nov): Rare's effects per frame: per particle buffer, the frames its particles "
                    "moved; per attached emitter (on a vehicle, a jetpack, a character), the frames its world place "
                    "changed and the gaps between changes. A summary every 10 s")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_fx_probe_frames, 0, "Debug",
                     "Log only (Fri 27 Nov, needs pdz_fx_probe_log): a per-frame line for this many attached emitters "
                     "(their world place, its step, their parent's place)")
    .range(0, 16)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DECLARE(bool, pdz_fix_effects_smooth); // cutscene_smooth.cpp

// Sat 28 Nov (1.0.3 last fixes): the Mansion's lantern flames jumped now and then in play. Rare's rule (below): a
// particle buffer that the draw did not build the frame before gets a 0.5 s threshold, so its particles stand still
// and then catch up in one step. The fx probe beside a lantern: its flame's buffer went 14 and 70+ frames without the
// drawn mark (at the view's edge, turning or strafing past it), then caught up in one lump as it came back into view.
// With this switch, in play as in cutscenes, a buffer whose emitter is within pdz_fix_fx_near_m_Sat28Nov of the
// listener (the camera) keeps the drawn buffer's threshold of 0: its particles move every frame, seen or not, so a
// flame never shows a held state. Far effects keep Rare's rule (their lumps are small on screen, and the CPU is saved).
REXCVAR_DEFINE_BOOL(pdz_fix_fx_near_smooth_Sat28Nov, true, "Render",
                    "Effects near the camera (within pdz_fix_fx_near_m_Sat28Nov) move every frame in play, also on a "
                    "frame the game did not draw them: no catch-up jump when a flame comes back into view (the "
                    "Mansion's lanterns). Off = the game's own rule: 0.5 s steps for an effect not drawn the frame before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fix_fx_near_m_Sat28Nov, 12.0, "Render",
                      "pdz_fix_fx_near_smooth_Sat28Nov: how near the camera (metres) an effect must be to move every frame")
    .range(1.0, 100.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82610D50);
namespace pdz::lantern
{
  void OnEmitter(const uint8_t *base, uint32_t em); // lantern_fire_Sat28Nov.cpp
  bool IsLantern(uint32_t em);                      // ... one of the Mansion's lantern flames (any thread)
  bool NearProbe(uint32_t em);                      // ... one of the two nearest the listener (within 3 m)
}
REXCVAR_DEFINE_BOOL(pdz_fx_probe_lantern_frames_Sat28Nov, false, "Debug",
                    "Log only (Sat 28 Nov, needs pdz_fx_probe_log): a per-frame line for the two lantern flames nearest "
                    "the listener: the emitter's tick (place, dt) and its particle buffer's tick (drawn mark, threshold, "
                    "moved)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REX_EXTERN(__imp__sub_82619100);
REX_EXTERN(__imp__sub_82613498);
REX_EXTERN(__imp__sub_82615258);

namespace
{
  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LF(const uint8_t *base, uint32_t a) { return std::bit_cast<float>(L32(base, a)); }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u && (a & 3u) == 0; }

  bool On() { return REXCVAR_GET(pdz_fx_probe_log); }
  // Fri 27 Nov day: the ticks come from more than one thread (runs with the probe on ended in a heap corruption,
  // 0xC0000374, from the maps below): every use of the probe's state takes this lock.
  std::mutex g_mu;
  uint32_t g_frame = 0;
  struct Buf
  {
    uint32_t calls = 0, moved = 0, last_moved = 0, gaps[8] = {};
  };
  struct Em
  {
    uint32_t parent = 0, bone = 0;
    float pos[3] = {};
    bool have = false;
    uint32_t frames = 0, moved = 0, last_move = 0, gaps[8] = {}, lines = 0, order = 0;
    float path = 0.0f, max_step = 0.0f;
  };
  std::unordered_map<uint32_t, Buf> g_bufs;
  std::unordered_map<uint32_t, Em> g_ems;
  // Sat 28 Nov (last fixes): the lantern flames' buffers (buffer +0x440C = its emitter) and the draws between ticks
  // (sub_82619100 builds the quads at draw time and marks the buffers it builds drawn, +0x4420; particleSystemTick turns
  // the marks into this frame's thresholds and then clears all 200).
  struct LBuf
  {
    uint32_t em = 0, calls = 0, moved = 0, drawn = 0, run = 0, max_run = 0, last_moved = 0, gaps[8] = {};
  };
  std::unordered_map<uint32_t, LBuf> g_lbufs;
  uint32_t g_draws_since_tick = 0, g_ticks_by_draws[3] = {}, g_draw_calls = 0;
  uint32_t g_em_order = 0, g_lines = 0;
  std::chrono::steady_clock::time_point g_next{};

  std::string Gaps(const uint32_t g[8])
  {
    std::string s;
    for (uint32_t i = 0; i < 8; ++i)
      s += fmt::format(" {}{}:{}", i + 1, i == 7 ? "+" : "", g[i]);
    return s;
  }

  void Summary()
  {
    uint32_t every = 0, part = 0, idle = 0;
    std::vector<std::pair<uint32_t, Buf>> slow;
    for (auto &[b, s] : g_bufs)
    {
      if (!s.calls)
        continue;
      if (s.moved == s.calls)
        ++every;
      else if (s.moved == 0)
        ++idle;
      else
      {
        ++part;
        if (slow.size() < 8)
          slow.push_back({b, s});
      }
    }
    std::string sl;
    for (auto &[b, s] : slow)
      sl += fmt::format(" [{:08X}: moved on {} of {} frames, gaps{}]", b, s.moved, s.calls, Gaps(s.gaps));
    REXLOG_INFO("pdz_fx_probe: last 10 s, {} frames: particle buffers ticked {}: particles moved every frame {}, on some frames {}, "
                "never {}{}",
                g_frame, g_bufs.size(), every, part, idle, sl);
    std::vector<std::pair<uint32_t, Em>> ems(g_ems.begin(), g_ems.end());
    std::sort(ems.begin(), ems.end(), [](const auto &a, const auto &b) { return a.second.path > b.second.path; });
    uint32_t n = 0;
    for (auto &[e, s] : ems)
    {
      if (s.path < 20.0f || n >= 24)
        continue;
      ++n;
      REXLOG_INFO("pdz_fx_probe: emitter {:08X} (parent {:08X} bone {}): {} frames, its world place changed on {} ({:.0f}%), "
                  "path {:.0f} cm, largest step {:.1f} cm; gaps between changes (frames):{}",
                  e, s.parent, int32_t(s.bone), s.frames, s.moved, 100.0 * s.moved / std::max(1u, s.frames), s.path, s.max_step,
                  Gaps(s.gaps));
    }
    REXLOG_INFO("pdz_fx_probe: {} emitters ticked, {} moved over 20 cm", g_ems.size(), n);
    REXLOG_INFO("pdz_fx_probe: draws (quad builds, sub_82619100) between two ticks: none {} ticks, one {}, two or more {} "
                "({} quad-build calls)", g_ticks_by_draws[0], g_ticks_by_draws[1], g_ticks_by_draws[2], g_draw_calls);
    if (!g_lbufs.empty())
    {
      uint32_t calls = 0, moved = 0, drawn = 0, max_run = 0, gaps[8] = {};
      for (auto &[b, l] : g_lbufs)
      {
        calls += l.calls, moved += l.moved, drawn += l.drawn, max_run = std::max(max_run, l.max_run);
        for (int i = 0; i < 8; ++i)
          gaps[i] += l.gaps[i];
      }
      REXLOG_INFO("pdz_fx_probe: lantern flames: {} buffers, {} buffer ticks: marked drawn the frame before {}, particles moved "
                  "{}; longest run of not-drawn ticks {}; gaps between moves (frames):{}",
                  g_lbufs.size(), calls, drawn, moved, max_run, Gaps(gaps));
      std::vector<std::pair<uint32_t, LBuf>> v(g_lbufs.begin(), g_lbufs.end());
      std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.drawn > b.second.drawn; });
      for (size_t i = 0; i < v.size() && i < 6; ++i)
        REXLOG_INFO("pdz_fx_probe: lantern buffer {:08X} (emitter {:08X}): {} ticks, drawn before {}, moved {}, longest not-drawn "
                    "run {}; gaps{}", v[i].first, v[i].second.em, v[i].second.calls, v[i].second.drawn,
                    v[i].second.moved, v[i].second.max_run, Gaps(v[i].second.gaps));
    }
    g_lbufs.clear();
    g_ticks_by_draws[0] = g_ticks_by_draws[1] = g_ticks_by_draws[2] = 0, g_draw_calls = 0;
    g_bufs.clear();
    g_ems.clear();
    g_frame = 0, g_em_order = 0;
  }
} // namespace

namespace pdz::snow
{
  void Frame(PPCContext &ctx, uint8_t *base);
  uint32_t DrawBegin(uint8_t *base); // (part 3) the traced flakes
  void DrawEnd(uint8_t *base, uint32_t em);
}

// particleSystemTick: once a game frame.
REX_HOOK_RAW(sub_82610D50)
{
  pdz::snow::Frame(ctx, base); // Mon 21 Dec: pdz_restore_rare_snow_Mon21Dec (rare_snow_Mon21Dec.cpp)
  if (On())
  {
    std::lock_guard lock(g_mu);
    const auto now = std::chrono::steady_clock::now();
    if (g_next == std::chrono::steady_clock::time_point{})
      g_next = now + std::chrono::seconds(10);
    if (now >= g_next)
    {
      g_next = now + std::chrono::seconds(10);
      Summary();
    }
    ++g_frame;
    ++g_ticks_by_draws[std::min<uint32_t>(g_draws_since_tick, 2u)];
    g_draws_since_tick = 0;
  }
  __imp__sub_82610D50(ctx, base);
}

// The quad build at draw time (marks each buffer it builds drawn: +0x4420 = 1). Probe only: counted per tick.
REX_HOOK_RAW(sub_82619100)
{
  if (On())
  {
    std::lock_guard lock(g_mu);
    ++g_draws_since_tick, ++g_draw_calls;
  }
  const uint32_t snow = pdz::snow::DrawBegin(base); // Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec
  __imp__sub_82619100(ctx, base);
  pdz::snow::DrawEnd(base, snow);
}

// An emitter's tick (r3 = the emitter, f1 = dt): after it, +0x64 is its world place this frame.
REX_HOOK_RAW(sub_82613498)
{
  const uint32_t em = ctx.r3.u32;
  __imp__sub_82613498(ctx, base);
  pdz::lantern::OnEmitter(base, em); // Sat 28 Nov: pdz_snd_lantern_fire_Sat28Nov (the Mansion's lantern flames)
  if (!On() || !Guest(em))
    return;
  if (REXCVAR_GET(pdz_fx_probe_lantern_frames_Sat28Nov) && pdz::lantern::NearProbe(em))
  {
    std::lock_guard lock(g_mu);
    if (g_lines < 200000)
    {
      ++g_lines;
      REXLOG_INFO("pdz_fx_probe: L f {} emitter {:08X} tick: at {:.3f} {:.3f} {:.3f} dt {:.5f} parent {:08X}", g_frame, em,
                  LF(base, em + 0x64), LF(base, em + 0x68), LF(base, em + 0x6C), ctx.f1.f64, L32(base, em + 0xB8));
    }
  }
  std::lock_guard lock(g_mu);
  // (every emitter, attached or not: a cutscene's emitters are placed by the scene, with no parent)
  const uint32_t parent = Guest(L32(base, em + 0xB8)) ? L32(base, em + 0xB8) : 0;
  if (!g_ems.count(em) && g_ems.size() >= 2048)
    return;
  Em &s = g_ems[em];
  float p[3];
  for (int i = 0; i < 3; ++i)
    p[i] = LF(base, em + 0x64 + 4 * i);
  if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
    return;
  if (!s.have)
  {
    // (Fri 27 Nov evening: the per-frame lines go to the first emitters that MOVE, the jets' and jetpacks' flames)
    s.have = true, s.parent = parent, s.bone = L32(base, em + 0xBC), s.order = 0xFFFFFFFFu;
    std::memcpy(s.pos, p, sizeof p);
    s.last_move = g_frame;
    return;
  }
  ++s.frames;
  const float d = std::sqrt((p[0] - s.pos[0]) * (p[0] - s.pos[0]) + (p[1] - s.pos[1]) * (p[1] - s.pos[1]) + (p[2] - s.pos[2]) * (p[2] - s.pos[2]));
  if (d > 0.01f)
  {
    if (s.order == 0xFFFFFFFFu)
      s.order = g_em_order++;
    ++s.moved;
    ++s.gaps[std::min<uint32_t>(std::max<uint32_t>(g_frame - s.last_move, 1u), 8u) - 1];
    s.last_move = g_frame;
    s.path += d, s.max_step = std::max(s.max_step, d);
  }
  if (s.order != 0xFFFFFFFFu && s.order < uint32_t(std::max(0, REXCVAR_GET(pdz_fx_probe_frames))) && g_lines < 200000)
  {
    ++g_lines;
    const bool pp = Guest(parent);
    REXLOG_INFO("pdz_fx_probe: f {} emitter {:08X} at {:.2f} {:.2f} {:.2f} step {:.2f} cm | parent {:08X} at {:.2f} {:.2f} {:.2f}", g_frame, em, p[0],
                p[1], p[2], d, parent, pp ? LF(base, parent + 48) : 0.0f, pp ? LF(base, parent + 52) : 0.0f, pp ? LF(base, parent + 56) : 0.0f);
  }
  std::memcpy(s.pos, p, sizeof p);
}

// Fri 27 Nov day (pdz_fix_effects_smooth): in cutscenes Rare's "drawn the frame before" flag (buffer +0x4420, set by
// the draw) is not set for the scene's effects (Outpost intro: 0 of 24-41 buffers moved every frame, all every 0.5 s;
// the Laboratory intro the same; in play after the Bridge intro 161-177 every frame), so sub_826197F0 gives them the
// 0.5 s threshold of an effect out of view and their particles move twice a second in 0.5 s lumps: the jet exhausts and
// the lighter flame stepped. While a cutscene plays every buffer's threshold is 0 for its tick, as for a drawn one.
static bool CutscenePlaying(const uint8_t *base)
{
  constexpr uint32_t kClockCutscene = 0x82D6BFD8 + 68, kCsState = 12, kCsPlaying = 3;
  const uint32_t player = L32(base, kClockCutscene);
  return Guest(player) && L32(base, player + kCsState) == kCsPlaying;
}

// A particle buffer's tick (r3 = the buffer, f1 = dt): its particles move when +0x4410 + dt passes +0x4414.
REX_HOOK_RAW(sub_82615258)
{
  const uint32_t buf = ctx.r3.u32;
  if (REXCVAR_GET(pdz_fix_effects_smooth) && Guest(buf) && CutscenePlaying(base) && LF(base, buf + 0x4414) > 0.0f)
  {
    uint8_t *p = base + buf + 0x4414;
    p[0] = p[1] = p[2] = p[3] = 0; // (0.0f)
  }
  else if (REXCVAR_GET(pdz_fix_fx_near_smooth_Sat28Nov) && Guest(buf) && LF(base, buf + 0x4414) > 0.0f)
  {
    // (only buffers Rare is holding this frame: one look-up of the buffer's emitter, +0x440C, and its world place)
    const uint32_t em = L32(base, buf + 0x440C);
    if (Guest(em) && pdz::guestmem::Ok(base, em + 0x64, 12))
    {
      const float at[3] = {LF(base, em + 0x64), LF(base, em + 0x68), LF(base, em + 0x6C)};
      if (std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2]))
      {
        const float d = pdz::snd::ListenerCm(base, at);
        if (d >= 0.0f && d < float(REXCVAR_GET(pdz_fix_fx_near_m_Sat28Nov)) * 100.0f)
        {
          uint8_t *p = base + buf + 0x4414;
          p[0] = p[1] = p[2] = p[3] = 0; // (0.0f: as for a buffer drawn the frame before)
        }
      }
    }
  }
  if (!On() || !Guest(buf))
  {
    __imp__sub_82615258(ctx, base);
    return;
  }
  const float acc = LF(base, buf + 0x4410), thr = LF(base, buf + 0x4414);
  const bool moves = acc + float(ctx.f1.f64) > thr;
  const bool drawn = base[buf + 0x4420] != 0;
  const uint32_t em = L32(base, buf + 0x440C);
  __imp__sub_82615258(ctx, base);
  const bool lantern = Guest(em) && pdz::lantern::IsLantern(em);
  const bool near = lantern && REXCVAR_GET(pdz_fx_probe_lantern_frames_Sat28Nov) && pdz::lantern::NearProbe(em);
  std::lock_guard lock(g_mu);
  if (near && g_lines < 200000)
  {
    ++g_lines;
    REXLOG_INFO("pdz_fx_probe: L f {} buffer {:08X} (emitter {:08X}) tick: drawn mark {} threshold {:.3f} gathered {:.4f} "
                "dt {:.5f} -> {}", g_frame, buf, em, drawn ? 1 : 0, thr, acc, ctx.f1.f64, moves ? "moved" : "held");
  }
  if (lantern)
  {
    LBuf &l = g_lbufs[buf];
    ++l.calls, l.em = em;
    l.drawn += drawn ? 1u : 0u;
    l.run = drawn ? 0u : l.run + 1u;
    l.max_run = std::max(l.max_run, l.run);
    if (moves)
    {
      ++l.moved;
      if (l.last_moved)
        ++l.gaps[std::min<uint32_t>(std::max<uint32_t>(g_frame - l.last_moved, 1u), 8u) - 1];
      l.last_moved = g_frame;
    }
  }
  Buf &s = g_bufs[buf];
  ++s.calls;
  if (moves)
  {
    ++s.moved;
    if (s.last_moved)
      ++s.gaps[std::min<uint32_t>(std::max<uint32_t>(g_frame - s.last_moved, 1u), 8u) - 1];
    s.last_moved = g_frame;
  }
}
