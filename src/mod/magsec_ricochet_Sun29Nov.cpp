// The Magsec's secondary fire: Rare's unused laser ricochet on its bounces (Sun 29 Nov 2026, night). TU3 addresses.
// Switch pdz_snd_magsec_laser_ricochet_Sun29Nov.
//
// The bouncing shot is Rare's routine 8224E270 (r3 the shooter, r4 the gun, r5 the start, r6 the aim point, r7
// flags). It fires the first stretch through Rare's shot routine 8223FC00 (the call at 8224E3B0), and every stretch
// after a bounce through the same routine (the call at 8224E520, with the gun's +1072 bit 0x800 set and flags | 0x24);
// between stretches it turns the shot off the surface, towards a target if Rare's 8224E8C8 finds one. Each stretch's
// end on the level goes through Rare's impact routine 8223F6B8 from the shot routine (the call at 822403E0), a prop's
// through the same routine from 825EEF08: the surface's impact sound every time (821FFDE0) and its ricochet about 4
// times in 10 (821FFE60: GUNS_RICOCHET_NORMAL, _METAL or GUNS_RICOHET_WOOD by surface).
//
// Here: while the bouncing routine runs for a gun of type 15 (the Magsec), the ricochet call of each impact plays
// GUNS_RICOCHET_LASER (five takes, recorded with the ricochet set and named nowhere in the game) at the impact's
// place, the way Rare's ricochet call plays its cue (cue reference 82202D20, placed start 821FF3C8), on EVERY impact,
// not 4 in 10. The surface's impact sound stays Rare's. A hit on a living character without armour keeps no
// ricochet (pdz_fix_character_hit_sound). The primary fire and every other gun never enter the bouncing routine with
// a Magsec, so they are untouched. A hit on a character (Rare's character hit routine, the call at 82549C24) is not a
// bounce: it keeps Rare's sounds.
//
// pdz_snd_hit_log names each impact made inside a Magsec bouncing shot ("Magsec secondary, impact n"), and one line
// at the shot's end counts its impacts and laser ricochets.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_snd_magsec_laser_ricochet_Sun29Nov, true, "Gameplay",
                    "Restored sound (Sun 29 Nov night): every bounce of a Magsec secondary shot plays Rare's unused laser "
                    "ricochet (GUNS_RICOCHET_LASER, five takes) in place of the surface's ricochet (normal / metal / "
                    "wood). The surface's impact sound stays. Primary fire and every other gun unchanged. Needs "
                    "pdz_restored_sounds. Off = Rare's surface ricochets (about 4 hits in 10)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_magsec_ricochet_timed_Mon30Nov, true, "Gameplay",
                    "Magsec secondary (Mon 30 Nov): each bounce's laser ricochet starts when the visible shot gets "
                    "there, not all in the frame the trigger is pulled. Rare works the whole bounce path out at once; "
                    "its tracers then fly it one stretch after the other at the tracer's speed. Each sound is given "
                    "the path's length up to its bounce divided by that speed as Rare's own start delay. Off = all "
                    "at once, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_snd_magsec_ricochet_max_Mon30Nov, 0, "Gameplay",
                     "Magsec secondary: at most this many laser ricochet sounds for one shot (the first bounces). "
                     "0 = every bounce Rare makes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_magsec_ricochet_speed_mps_Mon30Nov, 0.0, "Gameplay",
                      "Magsec secondary: the shot's speed for the bounce sounds' timing, metres a second. 0 = the speed "
                      "of Rare's own tracer for the gun (150 m/s if the gun's tracer has no travel speed)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_magsec_ricochet_gap_ms_Mon30Nov, 0.0, "Gameplay",
                      "Magsec secondary: at least this many milliseconds between one bounce sound of a shot and the "
                      "next. 0 = the shot's own timing only (Rare's tracer flies 200 m/s: bounces a few metres apart "
                      "are 10-50 ms apart, and two bounces in a corner come within a millisecond). Try 60 to hear "
                      "every bounce apart")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_restored_sounds);
REXCVAR_DECLARE(bool, pdz_snd_hit_log);

REX_EXTERN(__imp__sub_8224E270); // Rare's bouncing shot (r3 shooter, r4 gun, r5 start, r6 aim point, r7 flags)
REX_EXTERN(sub_82202D20);        // cue reference (ref, name)
REX_EXTERN(sub_821FF3C8);        // a placed sound started and forgotten (ref, &place, r6 0, r7 0, f1 0)

namespace
{
  constexpr uint32_t kMagsec = 15;
  thread_local int t_shot = 0;     // inside a Magsec bouncing shot
  thread_local int t_impacts = 0;  // its impact calls so far
  thread_local int t_laser = 0;    // its laser ricochets so far
  thread_local bool t_body = false; // the impact being made is a hit on a character (Rare's character hit routine)
  // Mon 30 Nov: the path so far (for each bounce sound's start delay)
  thread_local uint32_t t_gun = 0;
  thread_local float t_last[3] = {0, 0, 0}; // the shot's start, then the last impact's place
  thread_local bool t_last_ok = false;
  thread_local float t_path_cm = 0.0f;
  thread_local float t_last_delay = -1.0f; // the start delay of the shot's last bounce sound (-1: none yet)

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return a >= 0x10000u && a < 0xC0000000u && pdz::guestmem::Ok(base, a, n); }
  void LoadPlace(const uint8_t *base, uint32_t a, float out[3])
  {
    for (int i = 0; i < 3; ++i)
    {
      const uint32_t v = L32(base, a + 4 * i);
      std::memcpy(&out[i], &v, 4);
    }
  }
  // Rare's tracer for a gun (the effect the bouncing routine makes for every stretch, 822419F0): the tracer manager
  // [[game +0x30] +0x2C], its types [manager +4] (72 bytes each: +0 the kind, +4 a float), the gun's type
  // [[gun +0x4E0] +0x6F0]. Kind 0 is a tracer that flies: the update (82241E18) takes type +4 x dt off its remaining
  // length every frame, and a tracer linked to an earlier one (each stretch after a bounce) waits until that one has
  // arrived. Returns the flying speed in cm/s, or 0 when the gun's tracer is of another kind or cannot be read.
  float TracerSpeed(const uint8_t *base, uint32_t gun, int *kind_out, float *raw_out)
  {
    *kind_out = -1;
    *raw_out = 0.0f;
    const uint32_t a = Ok(base, 0x82D6BFD8 + 0x30, 4) ? L32(base, 0x82D6BFD8 + 0x30) : 0;
    const uint32_t manager = Ok(base, a, 0x30) ? L32(base, a + 0x2C) : 0;
    const uint32_t params = Ok(base, gun, 0x4E4) ? L32(base, gun + 0x4E0) : 0;
    if (!Ok(base, manager, 8) || !Ok(base, params, 0x6F4))
    {
      return 0.0f;
    }
    const uint32_t count = L32(base, manager), types = L32(base, manager + 4), index = L32(base, params + 0x6F0);
    if (index >= count || !Ok(base, types + index * 72, 72))
    {
      return 0.0f;
    }
    *kind_out = int(L32(base, types + index * 72));
    const uint32_t v = L32(base, types + index * 72 + 4);
    float speed;
    std::memcpy(&speed, &v, 4);
    *raw_out = speed;
    return *kind_out == 0 && speed > 100.0f && speed < 1.0e6f ? speed : 0.0f;
  }
  uint32_t GunType(const uint8_t *base, uint32_t gun)
  {
    const uint32_t params = Ok(base, gun, 864) ? L32(base, gun + 860) : 0;
    return Ok(base, params, 1148) ? L32(base, params + 1144) : 0xFFFFFFFFu;
  }
} // namespace

namespace pdz::magsec
{
  void PathBegin(uint8_t *base, uint32_t shooter, uint32_t start, uint32_t aim, uint32_t flags); // magsec_path_log_Mon30Nov.cpp
  void PathEnd(uint8_t *base);
  void PathHomingBefore(uint8_t *base, uint32_t start, uint32_t dir, uint32_t bounces); // (catch-up: the path log rides on
  void PathHomingAfter(uint8_t *base, uint32_t target);                                // the release's homing hooks)
  void PathLeaveOut(uint32_t shooter, uint32_t was);
}
// Fix (Mon 30 Nov): the Magsec secondary's homing turn after a bounce (8224E8C8, only called from the bouncing routine)
// asks Rare's target query 8224E9A8 for the nearest character in its cone. The query has its own leave-out slot
// (query +0x18, compared with every candidate at 8224E1B0) but the homing turn leaves it empty, so it could bend the next
// stretch straight back into the shooter (every self-hit in a log of 96 shots). The shooter now goes in that slot. Plain
// bounces can still hit the shooter.
REXCVAR_DEFINE_BOOL(pdz_fix_magsec_homing_shooter_Mon30Nov, true, "Gameplay",
                    "Fix (Mon 30 Nov): the Magsec secondary's homing turn after a bounce never picks the shooter (Rare's "
                    "target query has a leave-out slot the turn left empty, so a bounced shot could fly back into Jo's "
                    "head). Plain bounces can still hit the shooter. Off = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REX_EXTERN(__imp__sub_8224E8C8); // the homing turn (r3 &start, r4 &direction, r5 bounces so far) -> a character or 0
REX_EXTERN(__imp__sub_8224E9A8); // its target query (r3 the character tree, r4 &query; +0x18 = leave out)
namespace
{
  thread_local uint32_t t_shooter = 0; // inside a bouncing shot: its shooter
  thread_local bool t_homing = false;  // inside Rare's homing turn
} // namespace
REX_HOOK_RAW(sub_8224E8C8)
{
  pdz::magsec::PathHomingBefore(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  t_homing = true;
  __imp__sub_8224E8C8(ctx, base);
  t_homing = false;
  pdz::magsec::PathHomingAfter(base, ctx.r3.u32);
}
REX_HOOK_RAW(sub_8224E9A8)
{
  const uint32_t query = ctx.r4.u32;
  if (t_homing && t_shooter && REXCVAR_GET(pdz_fix_magsec_homing_shooter_Mon30Nov) && Ok(base, query, 0x1C) && L32(base, query + 0x18) == 0)
  {
    pdz::magsec::PathLeaveOut(t_shooter, 0);
    uint8_t *p = base + query + 0x18;
    p[0] = uint8_t(t_shooter >> 24), p[1] = uint8_t(t_shooter >> 16), p[2] = uint8_t(t_shooter >> 8), p[3] = uint8_t(t_shooter);
  }
  __imp__sub_8224E9A8(ctx, base);
}

REX_HOOK_RAW(sub_8224E270)
{
  const uint32_t shooter_before = t_shooter;
  t_shooter = ctx.r3.u32; // (pdz_fix_magsec_homing_shooter_Mon30Nov)
  struct Restore
  {
    uint32_t v;
    ~Restore() { t_shooter = v; }
  } restore{shooter_before};
  const uint32_t gun = ctx.r4.u32;
  const uint32_t type = GunType(base, gun);
  if (type != kMagsec)
  {
    if (REXCVAR_GET(pdz_snd_hit_log))
    {
      static int said = 0;
      if (said < 20)
      {
        ++said;
        REXLOG_INFO("pdz_snd_magsec: Rare's bouncing shot routine ran for a gun of type {} (not the Magsec): untouched (line {} of 20)",
                    int32_t(type), said);
      }
    }
    __imp__sub_8224E270(ctx, base);
    return;
  }
  const int shot_before = t_shot, impacts_before = t_impacts, laser_before = t_laser;
  t_gun = gun;
  t_last_delay = -1.0f;
  t_path_cm = 0.0f;
  t_last_ok = Ok(base, ctx.r5.u32, 12);
  if (t_last_ok)
  {
    LoadPlace(base, ctx.r5.u32, t_last);
  }
  t_shot = 1;
  t_impacts = 0;
  t_laser = 0;
  pdz::magsec::PathBegin(base, ctx.r3.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32); // Mon 30 Nov: pdz_magsec_path_log_Mon30Nov
  __imp__sub_8224E270(ctx, base);
  pdz::magsec::PathEnd(base);
  if (REXCVAR_GET(pdz_snd_hit_log))
  {
    REXLOG_INFO("pdz_snd_magsec: a Magsec secondary shot ended: {} impact call(s) of Rare's impact routine, {} laser ricochet(s) played "
                "(pdz_snd_magsec_laser_ricochet_Sun29Nov {})",
                t_impacts, t_laser, REXCVAR_GET(pdz_snd_magsec_laser_ricochet_Sun29Nov) ? "on" : "off");
  }
  t_shot = shot_before;
  t_impacts = impacts_before;
  t_laser = laser_before;
}

namespace pdz::magsec
{
  // restored_sounds_r2_Tue17Nov.cpp's hook of the impact routine (8223F6B8), before Rare's routine: the impact's
  // number inside a Magsec bouncing shot (1, 2, ...), 0 outside one.
  int OnImpact(uint32_t caller)
  {
    t_body = caller == 0x82549C28u; // the character hit routine's call: not a bounce off a surface
    return t_shot ? ++t_impacts : 0;
  }
  int Impact() { return t_shot ? t_impacts : 0; }

  // The same file's hook of the impact routine's ricochet call (821FFE60 from 8223F774; r3 the surface, r4 the
  // place), after its mutes: true = the laser ricochet was played here and Rare's surface ricochet is left out.
  bool Ricochet(PPCContext &ctx, uint8_t *base)
  {
    const uint32_t place = ctx.r4.u32;
    if (!t_shot || !Ok(base, place, 12))
    {
      return false;
    }
    // The path's length up to this impact (every impact of the shot, a hit on a character too).
    float here[3];
    LoadPlace(base, place, here);
    if (t_last_ok)
    {
      t_path_cm += std::sqrt((here[0] - t_last[0]) * (here[0] - t_last[0]) + (here[1] - t_last[1]) * (here[1] - t_last[1]) +
                             (here[2] - t_last[2]) * (here[2] - t_last[2]));
    }
    std::memcpy(t_last, here, sizeof here);
    t_last_ok = true;
    if (t_body || !REXCVAR_GET(pdz_snd_magsec_laser_ricochet_Sun29Nov) || !REXCVAR_GET(pdz_restored_sounds))
    {
      return false;
    }
    const int cap = REXCVAR_GET(pdz_snd_magsec_ricochet_max_Mon30Nov);
    if (cap > 0 && t_laser >= cap)
    {
      if (REXCVAR_GET(pdz_snd_hit_log))
      {
        REXLOG_INFO("pdz_snd_magsec: Magsec secondary, impact {}: no laser ricochet, {} played for this shot already "
                    "(pdz_snd_magsec_ricochet_max_Mon30Nov); Rare's surface ricochet stays",
                    t_impacts, t_laser);
      }
      return false;
    }
    // When the visible shot gets here: the path so far at the speed of Rare's own tracer for this gun.
    int kind = -1;
    float raw = 0.0f;
    const float rare_speed = TracerSpeed(base, t_gun, &kind, &raw);
    const double asked_mps = REXCVAR_GET(pdz_snd_magsec_ricochet_speed_mps_Mon30Nov);
    const float speed = asked_mps > 0.0 ? float(asked_mps * 100.0) : rare_speed > 0.0f ? rare_speed : 15000.0f;
    const char *source = asked_mps > 0.0     ? "the setting"
                         : rare_speed > 0.0f ? "Rare's tracer speed"
                                             : "150 m/s: the gun's tracer has no travel speed";
    float delay = REXCVAR_GET(pdz_snd_magsec_ricochet_timed_Mon30Nov) ? std::min(3.0f, t_path_cm / speed) : 0.0f;
    if (const double gap_ms = REXCVAR_GET(pdz_snd_magsec_ricochet_gap_ms_Mon30Nov);
        gap_ms > 0.0 && t_last_delay >= 0.0f && REXCVAR_GET(pdz_snd_magsec_ricochet_timed_Mon30Nov))
    {
      delay = std::min(3.0f, std::max(delay, t_last_delay + float(gap_ms / 1000.0)));
    }
    t_last_delay = delay;
    rex::CallFrame frame(ctx);
    constexpr uint32_t kRef = 260;
    const std::string zeros(kRef, 0);
    const uint32_t ref = rex::ppc::stack_push(frame.ctx, base, zeros.data(), kRef);
    static const char kName[] = "XACT_SOUNDBANK_GUNS_RICOCHET_LASER";
    const uint32_t str = rex::ppc::stack_push(frame.ctx, base, kName, uint32_t(sizeof kName));
    frame.ctx.r3.u64 = ref;
    frame.ctx.r4.u64 = str;
    sub_82202D20(frame.ctx, base);
    if (L32(base, ref + 256) == 0xFFFFFFFFu)
    {
      static bool said = false;
      if (!said)
      {
        said = true;
        REXLOG_INFO("pdz_snd_magsec: GUNS_RICOCHET_LASER is in no loaded bank: Rare's surface ricochet stays");
      }
      return false;
    }
    frame.ctx.r3.u64 = ref;
    frame.ctx.r4.u64 = place;
    frame.ctx.r6.u64 = 0;
    frame.ctx.r7.u64 = 0;
    frame.ctx.f1.f64 = double(delay); // Rare's own start delay (821FF3C8 hands it to the play call 822061C8)
    sub_821FF3C8(frame.ctx, base);
    ++t_laser;
    static int said = 0;
    if (said < 12 || REXCVAR_GET(pdz_snd_hit_log))
    {
      ++said;
      const float *at = here;
      REXLOG_INFO("pdz_snd_magsec: Magsec secondary, impact {} at ({:.0f} {:.0f} {:.0f}): GUNS_RICOCHET_LASER in place of the surface's "
                  "ricochet (pdz_snd_magsec_laser_ricochet_Sun29Nov), to start in {:.3f} s: {:.1f} m of path at {:.0f} m/s ({}; the "
                  "gun's tracer: kind {}, value {:.1f}) (pdz_snd_magsec_ricochet_timed_Mon30Nov {})",
                  t_impacts, at[0], at[1], at[2], delay, t_path_cm / 100.0f, speed / 100.0f, source, kind, raw,
                  REXCVAR_GET(pdz_snd_magsec_ricochet_timed_Mon30Nov) ? "on" : "off");
    }
    return true;
  }
} // namespace pdz::magsec
