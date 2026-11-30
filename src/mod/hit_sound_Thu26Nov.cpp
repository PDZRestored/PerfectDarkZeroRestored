// Bullet hit sounds on characters (Thu 26 Nov 2026). TU3 addresses.
//
// pdz_snd_hit_log (off, log only): for every call of Rare's impact routine sub_8223F6B8 (r3 the shooter, r4 the object
// hit or 0 = the level, r5 the hit record's +56, r6 its surface (+108), r7 the hit place, r8 its normal) one
// 'pdz_snd_hit:' line: the shooter, what was hit (a living character: class 33 NPC / 2 player at character +12; a
// corpse: 43; one of a character's attached pieces (type 0x19 children; +0x3C8 set = an armour piece) and its
// character; any other prop; the level), the character's setup name (+136) and model ([+84] +140), the record value,
// the surface and the impact / ricochet cues its record names (+140 / +144), the caller, the distance to the
// listener and the walls our wall cut counts there (pdz::walls). Every bullet-hit cue that starts (DarkAudioSound
// Prime, cue_fixes.cpp) gets a 'pdz_snd_hit_cue:' line: its name, whether it started inside that impact call (#id)
// or elsewhere, and the address that asked.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

#include "guest_function.h"
#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_snd_hit_log, false, "Debug",
                    "Log only (Thu 26 Nov): a 'pdz_snd_hit:' line for every bullet impact (shooter, what was hit: a "
                    "living character, a corpse, an armour piece, a prop or the level; the character's name and model, "
                    "the surface and its cues, distance and walls to the listener) and a 'pdz_snd_hit_cue:' line for "
                    "every bullet-hit sound that starts (inside which impact, and who asked). At most 3000 lines a session")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// The fix (Thu 26 Nov). Rare's character hit routine (82549040) calls the impact routine (82549C24) with the hit
// record's surface, which is 0 for every character hit (Rare's hit shapes of characters carry no material): surface
// 0's record names GUNS_BULLETHIT_STONE (and the ricochet GUNS_RICOCHET_NORMAL, about 4 hits in 10). Rare's flesh sound
// comes separately, from the hit reaction (GUNS_HIT_FLESH asked from 8254FE9C, often a second one from 8262A6B8 /
// 825AEDB4) for living characters and corpses alike; a corpse's hit never reaches the impact routine, so it is flesh
// alone. On a living character the stone hit (the louder, sharper one) is heard over the flesh: concrete.
// Here: for that one call (caller 82549C28, surface 0, a living character: class 33 NPC or 2 player) the impact and
// ricochet sounds are not made (sub_821FFDE0 / sub_821FFE60 from 8223F760 / 8223F774 skipped, as the water bottom mute
// does), unless the character still wears armour (Rare's armour value, vtable +340, above 0, and for an NPC at least
// one armour piece on him: type 0x19 children with +0x3C8): a hit on armour keeps the game's hard sound. The flesh
// sound is Rare's own call, untouched; the particles of surface 0 are none.
REXCVAR_DEFINE_BOOL(pdz_fix_character_hit_sound, true, "Gameplay",
                    "Restored sound (Thu 26 Nov): a bullet hit on a living character without armour sounds like flesh "
                    "(the game's own flesh hit, as on a corpse) instead of a bullet hitting concrete. Hits on a "
                    "character still wearing armour keep the game's hard sound. Needs pdz_restored_sounds")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Mon 30 Nov evening: on the 360 a shot guard sounds like flesh (seen in testing: the Nightclub docks guard, armoured), so the
// hard hit kept for armour above is ours, not Rare's. Where the surface comes from: Rare's hit report 8223F2A0 copies
// it from word +28 of the model's hit-sphere entry (32 bytes: +8 body part, +12 centre, +24 radius, +28 surface; table
// [[hit geometry]+0]+32 / +36), and that word was 0 in every character hit logged. Why it is 0 in ours was not found
// within the hour, so every hit on a living character is flesh only.
REXCVAR_DEFINE_BOOL(pdz_fix_character_hit_flesh_only_Mon30Nov, true, "Gameplay",
                    "Restored sound (Mon 30 Nov evening): a bullet hit on ANY living character sounds like flesh, armoured "
                    "or not, as on the 360 (the Nightclub docks guard). Off = an armoured character keeps the hard hit "
                    "(pdz_fix_character_hit_sound's armour exception)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_restored_sounds);

namespace pdz::magsec
{
  int Impact(); // magsec_ricochet_Sun29Nov.cpp: this impact's number inside a Magsec secondary shot, 0 outside one
}
namespace pdz::walls
{
  int Count(PPCContext &ctx, uint8_t *base, const float src[3], const float ears[3], int *straight_out, int *storeys_out);
  float Factor(int walls);
}

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kListeners = 0x82D3EBD4, kPlayerOne = 0x82E3C3E4;
  constexpr uint32_t kClass = 12, kPos = 48, kParent = 0x5C, kChildFirst = 0x58, kChildNext = 0x60;
  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LoadF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = Load32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  bool Ok(const uint8_t *base, uint32_t a, uint32_t n)
  {
    return a >= 0x10000u && a < 0xC0000000u && pdz::guestmem::Ok(base, a, n);
  }
  std::string Text(const uint8_t *base, uint32_t a)
  {
    if (!Ok(base, a, 1))
      return "";
    std::string s;
    for (uint32_t i = 0; i < 48 && ((a + i) & 0xFFFu ? true : Ok(base, a + i, 1)) && base[a + i]; ++i)
    {
      const char c = char(base[a + i]);
      s += (c >= 0x20 && c < 0x7F) ? c : '?';
    }
    return s;
  }
  std::string Who(const uint8_t *base, uint32_t ch)
  {
    if (!Ok(base, ch, 0x8C))
      return "?";
    const uint32_t setup = Load32(base, ch + 84);
    return Text(base, Load32(base, ch + 136)) + " / " + (Ok(base, setup, 0x90) ? Text(base, Load32(base, setup + 140)) : std::string("?"));
  }
  const char *ClassName(uint32_t c)
  {
    return c == 33 ? "living NPC" : c == 2 ? "living player" : c == 43 ? "corpse" : "";
  }
  int ArmourPieces(const uint8_t *base, uint32_t ch)
  {
    int n = 0;
    uint32_t child = Ok(base, ch, kChildFirst + 4) ? Load32(base, ch + kChildFirst) : 0;
    for (int k = 0; Ok(base, child, 0x3CC) && k < 64; ++k)
    {
      if (Load32(base, child + kClass) == 0x19 && Load32(base, child + 0x3C8) != 0)
        ++n;
      child = Load32(base, child + kChildNext);
    }
    return n;
  }
  std::atomic<int> g_lines{0};
  thread_local uint32_t t_hit = 0; // inside the impact call of hit #t_hit
  std::atomic<uint32_t> g_next{0};
  bool Room() { return g_lines.fetch_add(1, std::memory_order_relaxed) < 3000; }
  double NowMs()
  {
    LARGE_INTEGER q, f;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&f);
    return double(q.QuadPart) * 1000.0 / double(f.QuadPart);
  }
} // namespace

namespace pdz::hitsnd
{
  // The impact routine's hook (restored_sounds_r2_Tue17Nov.cpp), before Rare's routine runs; returns the previous id.
  uint32_t Begin(PPCContext &ctx, uint8_t *base, uint32_t surface_record)
  {
    const uint32_t prev = t_hit;
    if (!REXCVAR_GET(pdz_snd_hit_log) || !Room())
    {
      t_hit = 0;
      return prev;
    }
    const uint32_t id = g_next.fetch_add(1, std::memory_order_relaxed) + 1;
    t_hit = id;
    const uint32_t shooter = ctx.r3.u32, object = ctx.r4.u32, value = ctx.r5.u32, surface = ctx.r6.u32, where = ctx.r7.u32;
    const uint32_t caller = uint32_t(ctx.lr);
    std::string what = "the level";
    uint32_t ch = 0;
    float at[3] = {0, 0, 0};
    if (Ok(base, where, 12))
      for (int i = 0; i < 3; ++i) at[i] = LoadF(base, where + 4 * i);
    if (Ok(base, object, 0x60))
    {
      const uint32_t cls = Load32(base, object + kClass);
      if (*ClassName(cls))
      {
        ch = object;
        what = fmt::format("{} {:08X} ({}), armour pieces on {}", ClassName(cls), object, Who(base, object), ArmourPieces(base, object));
      }
      else
      {
        const uint32_t parent = Load32(base, object + kParent);
        const uint32_t pcls = Ok(base, parent, 0x60) ? Load32(base, parent + kClass) : 0;
        if (*ClassName(pcls))
        {
          ch = parent;
          const bool armour = cls == 0x19 && Ok(base, object, 0x3CC) && Load32(base, object + 0x3C8) != 0;
          what = fmt::format("{} piece {:08X} (type {:X}{}) of the {} {:08X} ({})", armour ? "an ARMOUR" : "a", object, cls,
                             armour ? ", +0x3C8 set" : "", ClassName(pcls), parent, Who(base, parent));
        }
        else
        {
          what = fmt::format("a prop {:08X} (vtable {:08X}, type {:X}, {})", object, Load32(base, object), cls, Who(base, object));
        }
      }
      // an object's hit place is in its own space: the object's place for the distance
      for (int i = 0; i < 3; ++i) at[i] = LoadF(base, (ch ? ch : object) + kPos + 4 * i);
    }
    const uint32_t listener = Ok(base, kListeners, 4) ? Load32(base, kListeners) : 0;
    float ears[3] = {0, 0, 0};
    if (Ok(base, listener, 140))
      for (int i = 0; i < 3; ++i) ears[i] = LoadF(base, listener + 128 + 4 * i);
    const float dx = at[0] - ears[0], dy = at[1] - ears[1], dz = at[2] - ears[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0f;
    int walls = -1;
    if (Ok(base, listener, 140))
      walls = pdz::walls::Count(ctx, base, at, ears, nullptr, nullptr);
    const uint32_t jo = Ok(base, kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
    // The hit record: every caller passes r8 = record + 92 (the normal); its words +40..+124 for a character's hit.
    std::string rec;
    const uint32_t record = ctx.r8.u32 - 92;
    if (ch && Ok(base, record, 128))
    {
      rec = " | record";
      for (uint32_t o = 40; o < 128; o += 4)
        rec += fmt::format(" +{}={:X}", o, Load32(base, record + o));
    }
    REXLOG_INFO("pdz_snd_hit: #{} t {:.0f} shooter {:08X}{} hit {} | record +56 = {:08X} ({}) | surface {} (impact {}, ricochet {}) | "
                "caller {:08X} | at ({:.0f} {:.0f} {:.0f}), {:.1f} m from the listener, walls {} (our cut x{:.2f}){}{}",
                id, NowMs(), shooter, shooter && shooter == jo ? " (Jo)" : "", what, value, int32_t(value), surface,
                Ok(base, surface_record, 148) ? Text(base, Load32(base, surface_record + 140)) : std::string("?"),
                Ok(base, surface_record, 148) ? Text(base, Load32(base, surface_record + 144)) : std::string("?"), caller, at[0],
                at[1], at[2], dist, walls, walls >= 0 ? pdz::walls::Factor(walls) : 1.0f, rec,
                pdz::magsec::Impact() ? fmt::format(" | Magsec secondary, impact {}", pdz::magsec::Impact()) : std::string());
    return prev;
  }
  void End(uint32_t prev) { t_hit = prev; }

  // pdz_fix_character_hit_sound: is this impact call (the hook's ctx, before Rare's routine) a hit on a living,
  // unarmoured character whose stone sound is to be left out?
  bool MuteCharacterImpact(PPCContext &ctx, uint8_t *base)
  {
    if (uint32_t(ctx.lr) != 0x82549C28u || ctx.r6.u32 != 0 || !REXCVAR_GET(pdz_fix_character_hit_sound) ||
        !REXCVAR_GET(pdz_restored_sounds))
      return false;
    const uint32_t ch = ctx.r4.u32;
    if (!Ok(base, ch, 0x60))
      return false;
    const uint32_t cls = Load32(base, ch + kClass);
    if (cls != 33 && cls != 2)
      return false;
    const uint32_t vt = Load32(base, ch);
    float armour = 0.0f;
    if (vt >= 0x82000000u && vt < 0x83000000u && Ok(base, vt + 340, 4))
    {
      if (PPCFunc *fn = pdz::GuestFunction(Load32(base, vt + 340), "hit sound: armour"))
      {
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = ch;
        frame.ctx.r4.u64 = 0;
        fn(frame.ctx, base);
        armour = float(frame.ctx.f1.f64);
      }
    }
    const int pieces = ArmourPieces(base, ch);
    const bool armoured = armour > 0.0f && (pieces > 0 || cls == 2) && !REXCVAR_GET(pdz_fix_character_hit_flesh_only_Mon30Nov);
    if (REXCVAR_GET(pdz_snd_hit_log) && Room())
      REXLOG_INFO("pdz_fix_character_hit_sound: #{} the {} {:08X}: armour {:.2f}, armour pieces {}: {}", t_hit, ClassName(cls), ch,
                  armour, pieces, armoured ? "the game's hard hit kept (armour)"
                                  : armour > 0.0f && pieces > 0 ? "armoured, but flesh only (pdz_fix_character_hit_flesh_only_Mon30Nov)"
                                                                : "stone impact and ricochet left out (flesh only, as on a corpse)");
    return !armoured;
  }

  // DarkAudioSound::Prime (cue_fixes.cpp), after Rare's routine: a bullet-hit cue that started.
  void OnPrime(const uint8_t *base, uint32_t sound, uint32_t started, uint32_t stack)
  {
    if (!REXCVAR_GET(pdz_snd_hit_log) || !Ok(base, sound, 312))
      return;
    std::string name = Text(base, sound + 52);
    if (name.rfind("XACT_SOUNDBANK_", 0) == 0)
      name.erase(0, 15);
    if (name.find("HIT") == std::string::npos && name.find("RICO") == std::string::npos && name.find("FLESH") == std::string::npos &&
        name.find("BULLE") == std::string::npos && name.find("ARMOUR") == std::string::npos && name.find("ARMOR") == std::string::npos)
      return;
    if (!Room())
      return;
    const uint32_t frame = Ok(base, stack, 4) ? Load32(base, stack) : 0;
    const uint32_t caller = Ok(base, frame - 8, 4) ? Load32(base, frame - 8) : 0;
    const uint32_t frame2 = Ok(base, frame, 4) ? Load32(base, frame) : 0;
    const uint32_t caller2 = Ok(base, frame2 - 8, 4) ? Load32(base, frame2 - 8) : 0;
    REXLOG_INFO("pdz_snd_hit_cue: t {:.0f} {} {} {} | asked from {:08X} < {:08X}", NowMs(), name, started ? "started" : "NOT started",
                t_hit ? fmt::format("inside impact #{}", t_hit) : std::string("outside any impact call"), caller, caller2);
  }
} // namespace pdz::hitsnd
