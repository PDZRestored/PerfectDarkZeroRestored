// Guided rocket thruster sound, LOG ONLY (Tue 24 Nov 2026 night investigation, branch night-Tue24Nov). TU3 addresses.
// Nothing here changes a sound. Off by default, no settings row.
//
// pdz_rocket_sound_log: while a guided rocket flies, ten lines a second (and one on each state change) with where the
// thruster loop is heard from. Read every frame in Rare's guided rocket controller sub_822533E8 (r3 = controller,
// +4 the rocket, +12 its loop sound, started by this controller from GUNS_RL_ROCKET_LP with sub_821FF428 at the
// rocket's place +48, owner the rocket):
//   - the rocket (state +1244: 2 in flight, 3/4 blast, 5 after; age +1060; place +48),
//   - Jo (Rare's first human player, [82E3C3E4] +48),
//   - each of Rare's six listeners (table 82D3EBD4: +160 in use, +128 place, +156 its owner),
//   - the loop sound (DarkAudioSound: kind +312, range +324, loudness +332, flags +336, state +340, place +16 when
//     flags 0x40, group +0 -> wall filter amount +24),
//   - the loudness Rare's 3D pass gives it at the first listener: loudness x (1 - distance / range), 0 past the range
//     (the Thu 19 Nov audit's reading of Rare's X3DAudio set-up: a straight line, no curve).
//
// pdz_fix_rocket_listener (TEST FIX, default off): while a guided rocket flies (state 2), the listener that was
// nearest to it on its first frame (Jo's own: owner +156 = her player) is put at the rocket's place for the length of
// Rare's sound manager update sub_822030A8 (its range refusal and its 3D pass sub_821FCFE0 both measure from the
// listeners there), and put back right after, so nothing else that reads the listener sees a change. Rare's own
// precedent: the audioscope registers a listener of its own (825C16D0); the guided rocket registers none, so its loop
// (range 100 m) fades with distance from Jo. The place +128 and the translation of the world-to-listener matrix +64
// (the one Rare's 3D pass uses) move; the listener's orientation stays Jo's. Our own wall cut (walls_Fri20Nov.cpp)
// leaves the rocket's own sounds alone while this is on (it would count walls from Jo's place).
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

REXCVAR_DEFINE_BOOL(pdz_rocket_sound_log, false, "Debug",
                    "Log only (Tue 24 Nov night): while a guided rocket flies, ten 'pdz_rocket_sound:' lines a second "
                    "with the rocket's place, Jo's place, Rare's listeners and the thruster loop's range, loudness and "
                    "the loudness that reaches the listener. Off: nothing is read")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_fix_rocket_listener, false, "Debug",
                    "TEST FIX (Tue 24 Nov night, off): while a guided rocket flies, the player's sound listener is at "
                    "the rocket during Rare's sound manager update, so the thruster and what the rocket passes are "
                    "heard from the rocket's view (Rare's own listener stays at Jo's head). Off = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_822533E8); // Rare's guided rocket controller (r3 = controller)
REX_EXTERN(__imp__sub_822030A8); // Rare's sound manager update (r3 = the manager, f1 = step)

namespace
{
  constexpr uint32_t kPlayerOne = 0x82E3C3E4;
  constexpr uint32_t kListeners = 0x82D3EBD4;
  constexpr int kListenerSlots = 6;

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LoadF(const uint8_t *base, uint32_t a) { return std::bit_cast<float>(Load32(base, a)); }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u && (a & 3u) == 0; }
  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  float Dist(const float a[3], const float b[3])
  {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
  }

  // pdz_fix_rocket_listener: the rocket in flight this frame and the listener it uses
  uint32_t g_fix_rocket = 0, g_fix_listener = 0;
  float g_fix_pos[3] = {0, 0, 0};
  int64_t g_fix_ns = 0;
  bool g_fix_logged = false;

  void NoteForFix(const uint8_t *base, uint32_t controller)
  {
    const uint32_t rocket = Guest(controller) ? Load32(base, controller + 4) : 0;
    if (!Guest(rocket) || int32_t(Load32(base, rocket + 1244)) != 2)
    {
      g_fix_rocket = 0;
      return;
    }
    const float rp[3] = {LoadF(base, rocket + 48), LoadF(base, rocket + 52), LoadF(base, rocket + 56)};
    if (rocket != g_fix_rocket)
    {
      // the active listener nearest to the rocket on its first frame in flight (Jo's own, at her head)
      uint32_t best = 0;
      float bd = 1.0e30f;
      for (int i = 0; i < kListenerSlots; ++i)
      {
        const uint32_t l = Load32(base, kListeners + 4u * uint32_t(i));
        if (!Guest(l) || !base[l + 160])
        {
          continue;
        }
        const float lp[3] = {LoadF(base, l + 128), LoadF(base, l + 132), LoadF(base, l + 136)};
        const float d = Dist(lp, rp);
        if (d < bd)
        {
          bd = d, best = l;
        }
      }
      g_fix_rocket = rocket;
      g_fix_listener = best;
      g_fix_logged = false;
    }
    g_fix_pos[0] = rp[0], g_fix_pos[1] = rp[1], g_fix_pos[2] = rp[2];
    g_fix_ns = NowNs();
  }

  uint32_t g_rocket = 0;
  int32_t g_state = -99;
  uint32_t g_sound = 0;
  int64_t g_last_ns = 0, g_first_ns = 0;

  void Report(const uint8_t *base, uint32_t controller)
  {
    const uint32_t rocket = Guest(controller) ? Load32(base, controller + 4) : 0;
    if (!Guest(rocket))
    {
      return;
    }
    const uint32_t sound = Load32(base, controller + 12);
    const int32_t state = int32_t(Load32(base, rocket + 1244));
    const int64_t now = NowNs();
    const bool fresh = rocket != g_rocket;
    if (fresh)
    {
      g_rocket = rocket;
      g_first_ns = now;
      g_state = -99;
      g_sound = 0;
    }
    if (!fresh && state == g_state && sound == g_sound && now - g_last_ns < 100000000LL)
    {
      return;
    }
    g_state = state;
    g_sound = sound;
    g_last_ns = now;
    const float rp[3] = {LoadF(base, rocket + 48), LoadF(base, rocket + 52), LoadF(base, rocket + 56)};
    const uint32_t jo = Load32(base, kPlayerOne);
    float jp[3] = {0, 0, 0};
    if (Guest(jo))
    {
      jp[0] = LoadF(base, jo + 48), jp[1] = LoadF(base, jo + 52), jp[2] = LoadF(base, jo + 56);
    }
    std::string listeners;
    float lp0[3] = {0, 0, 0};
    bool have0 = false;
    for (int i = 0; i < kListenerSlots; ++i)
    {
      const uint32_t l = Load32(base, kListeners + 4u * uint32_t(i));
      if (!Guest(l))
      {
        continue;
      }
      const float lp[3] = {LoadF(base, l + 128), LoadF(base, l + 132), LoadF(base, l + 136)};
      if (base[l + 160] && !have0)
      {
        lp0[0] = lp[0], lp0[1] = lp[1], lp0[2] = lp[2];
        have0 = true;
      }
      listeners += fmt::format(" L{}{} ({:.0f} {:.0f} {:.0f}) owner {:08X} to-rocket {:.1f} m to-Jo {:.1f} m;", i,
                               base[l + 160] ? "" : "(idle)", lp[0], lp[1], lp[2], Load32(base, l + 156),
                               Dist(lp, rp) / 100.0f, Dist(lp, jp) / 100.0f);
    }
    std::string snd = "no loop sound";
    if (Guest(sound))
    {
      const uint32_t flags = Load32(base, sound + 336);
      const float range = LoadF(base, sound + 324), loud = LoadF(base, sound + 332);
      float sp[3] = {rp[0], rp[1], rp[2]};
      if (flags & 0x40u)
      {
        sp[0] = LoadF(base, sound + 16), sp[1] = LoadF(base, sound + 20), sp[2] = LoadF(base, sound + 24);
      }
      const float d = have0 ? Dist(lp0, sp) : -1.0f;
      const float heard = (have0 && range > 0.0f) ? (d >= range ? 0.0f : loud * (1.0f - d / range)) : -1.0f;
      const uint32_t group = Load32(base, sound);
      const float wall = Guest(group) ? LoadF(base, group + 24) : -1.0f;
      snd = fmt::format("loop {:08X} kind {} range {:.1f} m loudness {:.2f} flags {:X} state {} at ({:.0f} {:.0f} {:.0f}); "
                        "distance to listener 0 {:.1f} m -> loudness there {:.3f}; wall filter {:.2f}",
                        sound, int32_t(Load32(base, sound + 312)), range / 100.0f, loud, flags,
                        int32_t(Load32(base, sound + 340)), sp[0], sp[1], sp[2], d / 100.0f, heard, wall);
    }
    REXLOG_INFO("pdz_rocket_sound: {:.2f} s rocket {:08X} state {} age {:.2f} at ({:.0f} {:.0f} {:.0f}) Jo ({:.0f} {:.0f} {:.0f}) "
                "{:.1f} m from Jo | {} |{}",
                double(now - g_first_ns) / 1e9, rocket, state, LoadF(base, rocket + 1060), rp[0], rp[1], rp[2], jp[0],
                jp[1], jp[2], Dist(rp, jp) / 100.0f, snd, listeners);
  }
} // namespace

namespace pdz::rocket_listener
{
  // The guided rocket in flight that the listener is moved to (pdz_fix_rocket_listener), or 0 (walls_Fri20Nov.cpp
  // leaves its sounds out of our wall cut, which measures from Jo's own place).
  uint32_t SteeredRocket()
  {
    return REXCVAR_GET(pdz_fix_rocket_listener) && g_fix_rocket && NowNs() - g_fix_ns <= 100000000LL ? g_fix_rocket : 0u;
  }
} // namespace pdz::rocket_listener

REX_HOOK_RAW(sub_822533E8)
{
  const bool log = REXCVAR_GET(pdz_rocket_sound_log), fix = REXCVAR_GET(pdz_fix_rocket_listener);
  if (!log && !fix)
  {
    __imp__sub_822533E8(ctx, base);
    return;
  }
  const uint32_t controller = ctx.r3.u32;
  __imp__sub_822533E8(ctx, base);
  if (fix)
  {
    NoteForFix(base, controller);
  }
  if (log)
  {
    Report(base, controller);
  }
}

REX_HOOK_RAW(sub_822030A8)
{
  if (!REXCVAR_GET(pdz_fix_rocket_listener) || !g_fix_rocket || !Guest(g_fix_listener) || NowNs() - g_fix_ns > 100000000LL)
  {
    __imp__sub_822030A8(ctx, base);
    return;
  }
  const uint32_t l = g_fix_listener;
  // Two things put the listener somewhere: its place +128 (nearest listener, range refusal, wall ray) and the
  // world-to-listener matrix at +64 (rows +64 / +80 / +96, translation +112), which Rare's 3D pass (821FD160 ->
  // 8214CCB0) applies to every sound before X3DAudio. Both are moved to the rocket; the rotation stays Jo's.
  uint32_t saved[6];
  auto put = [&](uint32_t a, float f) {
    const uint32_t v = std::bit_cast<uint32_t>(f);
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  };
  for (int k = 0; k < 3; ++k)
  {
    saved[k] = Load32(base, l + 128 + 4u * uint32_t(k));
    saved[3 + k] = Load32(base, l + 112 + 4u * uint32_t(k));
  }
  for (int k = 0; k < 3; ++k)
  {
    put(l + 128 + 4u * uint32_t(k), g_fix_pos[k]);
    const float t = -(g_fix_pos[0] * LoadF(base, l + 64 + 4u * uint32_t(k)) + g_fix_pos[1] * LoadF(base, l + 80 + 4u * uint32_t(k)) +
                      g_fix_pos[2] * LoadF(base, l + 96 + 4u * uint32_t(k)));
    put(l + 112 + 4u * uint32_t(k), t);
  }
  if (!g_fix_logged)
  {
    g_fix_logged = true;
    REXLOG_INFO("pdz_rocket_sound: pdz_fix_rocket_listener: rocket {:08X} in flight: listener {:08X} (owner {:08X}) is "
                "heard from the rocket during the sound manager's update", g_fix_rocket, l, Load32(base, l + 156));
  }
  __imp__sub_822030A8(ctx, base);
  for (int k = 0; k < 6; ++k)
  {
    uint8_t *p = base + l + (k < 3 ? 128u + 4u * uint32_t(k) : 112u + 4u * uint32_t(k - 3));
    const uint32_t v = saved[k];
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  }
}
