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

REX_EXTERN(__imp__sub_82610D50);
namespace pdz::lantern
{
  void OnEmitter(const uint8_t *base, uint32_t em); // lantern_fire_Sat28Nov.cpp
}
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
    g_bufs.clear();
    g_ems.clear();
    g_frame = 0, g_em_order = 0;
  }
} // namespace

// particleSystemTick: once a game frame.
REX_HOOK_RAW(sub_82610D50)
{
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
  }
  __imp__sub_82610D50(ctx, base);
}

// An emitter's tick (r3 = the emitter, f1 = dt): after it, +0x64 is its world place this frame.
REX_HOOK_RAW(sub_82613498)
{
  const uint32_t em = ctx.r3.u32;
  __imp__sub_82613498(ctx, base);
  pdz::lantern::OnEmitter(base, em); // Sat 28 Nov: pdz_snd_lantern_fire_Sat28Nov (the Mansion's lantern flames)
  if (!On() || !Guest(em))
    return;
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
  if (!On() || !Guest(buf))
  {
    __imp__sub_82615258(ctx, base);
    return;
  }
  const float acc = LF(base, buf + 0x4410), thr = LF(base, buf + 0x4414);
  const bool moves = acc + float(ctx.f1.f64) > thr;
  __imp__sub_82615258(ctx, base);
  std::lock_guard lock(g_mu);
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
