// Mon 30 Nov (squad job, part 4): a LOG of every Magsec secondary shot's full path, for pictures (no change to the
// game). pdz_magsec_path_log_Mon30Nov, off.
//
// What Rare does (research_magsec_Mon30Nov.md, read in the TU3 image): the bouncing shot 8224E270 works the whole path
// out in one call, up to 5 stretches, each a call of the shot routine 8223FC00 (r5 &start, r6 &aim, r7 flags, r9 the
// hit record it fills, 0x74 bytes: +0x00 the object hit (0 = the level), +0x44 hit point and +0x5C normal, in the
// object's own space when +0x00 is set (82518E60 / 82518F08 turn them into world space), +0x6C surface id, +0x70 hit).
// From the second stretch on the shooter is no longer left out of the ray (flag 0x20), and once a path is under 40 m
// the homing turn 8224E8C8 (r3 &start, r4 &direction, r5 bounces so far -> a character or 0) may aim the next stretch at
// any character, the shooter included.
//
// Lines (one shot = one number), all with plain numbers so the squad job's magsec_path_Mon30Nov.py can draw them:
//   pdz_magsec_path: shot=N begin ...    pdz_magsec_path: shot=N stretch=K ...
//   pdz_magsec_path: shot=N homing ...   pdz_magsec_path: shot=N end ...
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_magsec_path_log_Mon30Nov, false, "Debug",
                    "Log (Mon 30 Nov): every Magsec secondary shot's full path: each stretch's start, aim and end, the "
                    "surface and its normal, what was hit, the homing turns, and the player's place, reach radius and "
                    "health before and after. For pictures with tools\\magsec_path_Mon30Nov.py. Changes nothing in the game")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (catch-up job) pdz_fix_magsec_homing_shooter_Mon30Nov and the homing hooks are the 1.0.4 release's, in
// magsec_ricochet_Sun29Nov.cpp; this log rides on them (PathHomingBefore / After, PathLeaveOut).

REX_EXTERN(sub_82518E60);        // object space -> world space, a point (object, &in, &out)
REX_EXTERN(sub_82518F08);        // object space -> world space, a direction (object, &in, &out)

namespace
{
  constexpr uint32_t kPlayerOne = 0x82E3C3E4;
  thread_local int t_shot = 0;        // the shot being logged (0 = none)
  thread_local int t_stretch = 0;
  thread_local float t_jo_hp = 0.0f;
  thread_local uint32_t t_jo = 0;
  int g_shots = 0;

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
  bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return a >= 0x10000u && pdz::guestmem::Ok(base, a, n); }
  std::string V(const uint8_t *base, uint32_t a)
  {
    return Ok(base, a, 12) ? fmt::format("{:.1f},{:.1f},{:.1f}", LF(base, a), LF(base, a + 4), LF(base, a + 8)) : std::string("0,0,0");
  }
  uint32_t Scratch()
  {
    static uint32_t s = 0;
    if (!s)
    {
      s = REX_KERNEL_MEMORY()->SystemHeapAlloc(64);
    }
    return s;
  }
  // A character (Rare's class word [[obj+8]+0] bit 0x2), or a part of one (class bit 0x02000000, its parent +0x5C).
  uint32_t CharacterOf(const uint8_t *base, uint32_t obj)
  {
    if (!Ok(base, obj, 0x60) || !Ok(base, L32(base, obj + 8), 4))
    {
      return 0;
    }
    const uint32_t cls = L32(base, L32(base, obj + 8));
    if (cls & 0x2)
    {
      return obj;
    }
    const uint32_t parent = L32(base, obj + 0x5C);
    if ((cls & 0x02000000u) && Ok(base, parent, 0x60) && Ok(base, L32(base, parent + 8), 4) && (L32(base, L32(base, parent + 8)) & 0x2))
    {
      return parent;
    }
    return 0;
  }
  const char *What(const uint8_t *base, uint32_t obj, uint32_t jo)
  {
    if (!obj)
    {
      return "level";
    }
    const uint32_t c = CharacterOf(base, obj);
    return c && c == jo ? "jo" : c ? "character" : "object";
  }
  int64_t Ms()
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
} // namespace

namespace pdz::magsec
{
  // magsec_ricochet_Sun29Nov.cpp's hook of 8224E270, a Magsec shot: before Rare's call (args as Rare's) and after it.
  void PathBegin(uint8_t *base, uint32_t shooter, uint32_t start, uint32_t aim, uint32_t flags)
  {
    if (!REXCVAR_GET(pdz_magsec_path_log_Mon30Nov))
    {
      t_shot = 0;
      return;
    }
    t_shot = ++g_shots;
    t_stretch = 0;
    t_jo = L32(base, kPlayerOne);
    const bool jo_ok = Ok(base, t_jo, 0x80);
    t_jo_hp = jo_ok ? LF(base, t_jo + 120) : 0.0f;
    REXLOG_INFO("pdz_magsec_path: shot={} begin ms={} shooter={:08X} shooter_is_jo={} start={} aim={} flags={:X} jo={:08X} jo_pos={} "
                "jo_r={:.1f} jo_hp={:.2f}",
                t_shot, Ms(), shooter, shooter == t_jo ? 1 : 0, V(base, start), V(base, aim), flags, t_jo,
                jo_ok ? V(base, t_jo + 0x30) : std::string("0,0,0"), jo_ok ? LF(base, t_jo + 0x3C) : 0.0f, t_jo_hp);
  }
  void PathEnd(uint8_t *base)
  {
    if (!t_shot)
    {
      return;
    }
    const float hp = Ok(base, t_jo, 0x80) ? LF(base, t_jo + 120) : 0.0f;
    REXLOG_INFO("pdz_magsec_path: shot={} end stretches={} jo_hp_before={:.2f} jo_hp_after={:.2f} jo_hurt={}", t_shot, t_stretch, t_jo_hp,
                hp, hp < t_jo_hp ? 1 : 0);
    t_shot = 0;
  }
  bool PathOn() { return t_shot != 0; }

  // ai_behaviour_debug.cpp's hook of the shot routine 8223FC00, after Rare's call, inside a logged Magsec shot: the
  // stretch's arguments (read before the call) and the hit record it filled.
  void PathStretch(PPCContext &ctx, uint8_t *base, const float start[3], const float aim[3], uint32_t flags, uint32_t record)
  {
    if (!t_shot)
    {
      return;
    }
    ++t_stretch;
    const bool rec = Ok(base, record, 0x74);
    const uint32_t obj = rec ? L32(base, record) : 0;
    const bool hit = rec && base[record + 0x70] != 0;
    float p[3] = {0, 0, 0}, n[3] = {0, 0, 0};
    for (int i = 0; rec && i < 3; ++i)
    {
      p[i] = LF(base, record + 0x44 + 4 * i);
      n[i] = LF(base, record + 0x5C + 4 * i);
    }
    const uint32_t s = Scratch();
    if (hit && obj && Ok(base, obj, 0x60) && s)
    {
      // object space -> world space (Rare's own transforms, as 8224E5D8-8224E60C do)
      for (int i = 0; i < 3; ++i)
      {
        SF(base, s + 4 * i, p[i]);
        SF(base, s + 16 + 4 * i, n[i]);
      }
      {
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = obj;
        frame.ctx.r4.u64 = s;
        frame.ctx.r5.u64 = s + 32;
        sub_82518E60(frame.ctx, base);
      }
      {
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = obj;
        frame.ctx.r4.u64 = s + 16;
        frame.ctx.r5.u64 = s + 48;
        sub_82518F08(frame.ctx, base);
      }
      for (int i = 0; i < 3; ++i)
      {
        p[i] = LF(base, s + 32 + 4 * i);
        n[i] = LF(base, s + 48 + 4 * i);
      }
    }
    const uint32_t ch = CharacterOf(base, obj);
    REXLOG_INFO("pdz_magsec_path: shot={} stretch={} ms={} from={:.1f},{:.1f},{:.1f} aim={:.1f},{:.1f},{:.1f} flags={:X} shooter_in_ray={} "
                "hit={} at={:.1f},{:.1f},{:.1f} normal={:.3f},{:.3f},{:.3f} surface={} object={:08X} character={:08X} what={} jo_pos={} "
                "jo_hp={:.2f}",
                t_shot, t_stretch, Ms(), start[0], start[1], start[2], aim[0], aim[1], aim[2], flags, (flags & 0x20) ? 1 : 0, hit ? 1 : 0,
                p[0], p[1], p[2], n[0], n[1], n[2], rec ? int32_t(L32(base, record + 0x6C)) : -1, obj, ch, What(base, obj, t_jo),
                Ok(base, t_jo, 0x80) ? V(base, t_jo + 0x30) : std::string("0,0,0"), Ok(base, t_jo, 0x80) ? LF(base, t_jo + 120) : 0.0f);
  }
} // namespace pdz::magsec

namespace pdz::magsec
{
  // magsec_ricochet_Sun29Nov.cpp's hooks of the homing turn (8224E8C8) and its target query (8224E9A8).
  namespace
  {
    thread_local std::string t_from, t_dir;
    thread_local uint32_t t_bounces = 0;
  } // namespace
  void PathHomingBefore(uint8_t *base, uint32_t start, uint32_t dir, uint32_t bounces)
  {
    if (t_shot)
    {
      t_from = V(base, start);
      t_dir = V(base, dir);
      t_bounces = bounces;
    }
  }
  void PathHomingAfter(uint8_t *base, uint32_t target)
  {
    if (t_shot)
    {
      REXLOG_INFO("pdz_magsec_path: shot={} homing bounces={} from={} dir={} target={:08X} what={} target_pos={}", t_shot, t_bounces, t_from,
                  t_dir, target, target ? What(base, target, t_jo) : "none",
                  target && Ok(base, target, 0x60) ? V(base, target + 0x30) : std::string("0,0,0"));
    }
  }
  void PathLeaveOut(uint32_t shooter, uint32_t was)
  {
    if (t_shot)
    {
      REXLOG_INFO("pdz_magsec_path: shot={} homing leaves the shooter {:08X} out (Rare's leave-out slot{})", t_shot, shooter,
                  was ? fmt::format(" already held {:08X}: kept", was) : std::string(""));
    }
  }
} // namespace pdz::magsec