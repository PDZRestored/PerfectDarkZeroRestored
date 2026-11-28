// Artefact Control (Wed 25 Nov 2026 test build): Rare's cut multiplayer mode, built on Rare's Capture the Flag.
// TU3 addresses. Notes: docs/TU3_BASE.md, "Artefact Control".
//
// The menu (cut_scenarios.cpp): "ARTEFACT CONTROL" is Deathmatch scenario value 6 in the scenario list (with
// pdz_mp_cut_scenarios and pdz_artefact_menu), on Capture the Flag's maps, with Capture the Flag's setup panel. At the
// match start (sub_82432678) a value of 6 becomes Capture the Flag (2) and this file's rules are on for that match.
// The artefact is each team's CTF flag (its look: see the job's SUMMARY.md).
//
// The rules (CTF mode object: flag state +240 + 4k (0 home, 1 carried, 2 dropped), carrier handle +100 + 4k, team
// score table +256 (4 x 4 ints: [team][flag]), summed per team at the end of the CTF tick sub_824197A0):
//   - no capture: the capture test at 82419DC0 (carrier at his base, his own flag home and uncarried) jumps to its own
//     "no" path 82419F10 (mid-function hook PdzArtefactNoCapture, midasm_hooks_tu3.toml);
//   - holding scores: every pdz_artefact_seconds_per_point seconds a flag is carried without a drop, its carrier's
//     team gets 1 in the table cell [carrier team][flag], before Rare's tick sums the table (the match's points limit
//     then ends the match as for captures); anywhere, the carrier's own base included;
//   - your own artefact can never be carried, a team-mate's touch returns a dropped one, and a dropped one nobody
//     touches goes home after Rare's delay (mode +232): all Rare's CTF, unchanged.
// The lines (multiplayer bank, Rare's cut recordings), through the cue-name hook (sub_82202D20, once per listener):
//   CAPTURE_THE_FLAG -> ARTEFACT_CONTROL (the match's opening line); FLAG_STOLEN (to the owners) -> ARTEFACT_STOLEN;
//   ENEMY_TAKEN_FLAG (to the other teams) -> ENEMY_ARTEFACT_TAKEN; ENEMY_FLAG_DROPPED (to the teams that don't own
//   it: in two teams the carrier's) -> ARTEFACT_DROPPED; FLAG_DROPPED (owners) and FLAG_RETURNED: silent;
//   ARTEFACT_SECURED is said by this file when an artefact goes home from the field (a touch or the timeout) and a
//   player on this machine is on its team.
// The bots: Rare's CTF team brain (vtable 820901FC, tick sub_8214A9F0) with its group sizes set by us
// (sub_8214B3F8(brain, sizes[3])): group 1 (Rare's defence: guard, return a dropped own flag, attack its carrier) =
// PROTECTORS, pdz_artefact_bot_protectors of the team's bots (rounded; a lone bot is a hunter); group 0 (Rare's
// attack: fetch, attack the carrier of the target flag) = HUNTERS; group 2 empty. After each brain tick, while the
// team holds the enemy artefact: protectors escort the carrier (goal 8, a human carrier too), hunters hunt the
// carrier of their own artefact if it is stolen (goal 3) or fight (goal 0); a bot carrier alternates Rare's "carry
// home" (5) for 8 s with "guard round the base" (7) for 6 s, so he keeps moving near home instead of standing on the
// pad. When the carrier drops it, Rare's next re-plan gives the roles back.
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <iterator>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>

#include "guest_function.h"
#include "guest_readable_Sat21Nov.h"
#include "mp_announcer.h"
#include "objective_bots.h"

REXCVAR_DEFINE_BOOL(pdz_artefact_menu, false, "Gameplay",
                    "Artefact Control (Wed 25 Nov test build): the multiplayer scenario list offers ARTEFACT CONTROL "
                    "on the Capture the Flag maps (with pdz_mp_cut_scenarios). Steal the other team's artefact and "
                    "hold it: your team scores while you carry it. Plain Capture the Flag is unchanged")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_artefact_seconds_per_point, 10.0, "Gameplay",
                      "Artefact Control: seconds of carrying the other team's artefact for each point")
    .range(1.0, 600.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_artefact_bot_protectors, 0.5, "Gameplay",
                      "Artefact Control: the share of each team's bots that protect their own artefact (the rest hunt "
                      "the enemy's); rounded, so 2 bots = 1 of each; a lone bot hunts")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_artefact_log, false, "Debug",
                    "Artefact Control log ('pdz_artefact:' lines): pick-ups, drops, returns (touch / timeout), every "
                    "point with its carrier and seconds held, every announcer line swapped, each bot's role and goal "
                    "every 3 s")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_artefact_glow, true, "Gameplay",
                    "Artefact Control: the artefact (the team's flag) glows with the multiplayer hack effect "
                    "(aid_xml_effect_hack2) where it lies, at its base or dropped; maps without that effect: no glow")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_artefact_test_on_ctf, false, "Testing",
                    "TESTING TOOL: Artefact Control's rules on every Capture the Flag match (scripted test matches)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_artefact_carrier_armed, true, "Gameplay",
                    "Artefact Control: the carrier keeps his weapons and gadgets. The artefact goes into his inventory "
                    "instead of his hands (Rare's CTF puts the flag in hand and locks weapon switching); he can't drop "
                    "it, it drops only at his death. Its glow follows him (maps with the hack effect)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_artefact_marker, true, "Gameplay",
                    "Artefact Control: the carrier shows on everyone's map with Rare's carried-flag icon (Rare's CTF "
                    "shows a carried flag only to the carrier's team)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_artefact_kill_points, 0, "Gameplay",
                     "Artefact Control: points a kill adds to the killer's team (0 = off; Perfect Dark's Hold the "
                     "Briefcase option)")
    .range(0, 10)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_artefact_carrier_no_armour, false, "Gameplay",
                    "Artefact Control: while carrying, the carrier can't pick up armour (Perfect Dark's Hold the "
                    "Briefcase handicap)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_824197A0); // the CTF tick (r3 = mode)
REX_EXTERN(__imp__sub_8241CFC8); // a flag put back at its base by the timeout (r3 = mode, r4 = team)
REX_EXTERN(__imp__sub_8214A9F0); // the CTF team brain's tick (r3 = brain)
REX_EXTERN(__imp__sub_8214B3F8); // a brain's group fill (r3 = brain, r4 = sizes[3])
REX_EXTERN(sub_8241D1E8);        // (mode, flag) -> the carrier participant or 0
REX_EXTERN(sub_82227C68);        // (effects, name) -> effect or 0
REX_EXTERN(sub_82228240);        // start an effect (slot, effect, &position, &up, &forward, attach, ...; stack +87/+95/+100)
REX_EXTERN(sub_82228650);        // stop an effect (slot)
REX_EXTERN(sub_824F5BD0);        // (inventory = character +5164, 0, category) -> entry (+0 item) or 0
REX_EXTERN(__imp__sub_8254BCA0); // (character, item, how): an item into the inventory (category 31 = a flag: drawn + locked)
REX_EXTERN(__imp__sub_824F8358); // (switcher, item, ...): the switch request, refused while ability bit 1 (mask 2) is locked

namespace
{
  constexpr uint32_t kParticipants = 0x82E34224; // first participant (+4 next)
  constexpr uint32_t kGameClock = 0x82E2C578;    // ms
  constexpr uint32_t kCtfBrainVtable = 0x820901FC;
  constexpr uint32_t kFlagState = 240, kFlagCarrier = 100, kScoreTable = 256, kReturnDelay = 232, kDropTime = 168;
  constexpr uint32_t kBotGoal = 12976, kBotTarget = 14068;

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void Store32(uint8_t *base, uint32_t a, uint32_t v)
  {
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  }
  float LoadF(const uint8_t *base, uint32_t a) { return std::bit_cast<float>(Load32(base, a)); }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u && (a & 3u) == 0; }
  bool Log() { return REXCVAR_GET(pdz_artefact_log); }
  uint32_t R32(const uint8_t *base, uint32_t a) { return Guest(a) && pdz::guestmem::Ok(base, a, 4) ? Load32(base, a) : 0; }

  std::atomic<bool> g_match{false};
  struct Flag
  {
    int32_t state = 0;
    uint32_t carrier = 0;     // participant
    uint32_t since_ms = 0;    // carried since (match clock)
    uint32_t points = 0;      // points given for this carry
    uint32_t dropped_ms = 0;
    bool timeout = false;     // 8241CFC8 ran (it does for a touch too: the log uses the time)
    int32_t deaths = -1;      // the carrier's death count (participant info +1292 netvar, value +12) at the pick-up
  };
  Flag g_flags[4];
  uint32_t g_mode = 0;

  // What a character holds in each hand (Rare's GunType_ names, table 82D21D28): to see whether a carrier can shoot.
  // Read as counter_op_levels13.cpp's HandGunType (Rare's character update 8252C3E0): hand item at character +4076 /
  // +4080, a gun when its class flag [[w + 8]] has 0x10, type at [w + 0x35C] + 0x478.
  std::string Hands(PPCContext &, uint8_t *base, uint32_t character)
  {
    if (!Guest(character))
      return "?";
    std::string out;
    for (uint32_t hand = 0; hand < 2; ++hand)
    {
      const uint32_t w = R32(base, character + 4076 + 4 * hand);
      const uint32_t cls = R32(base, w + 8);
      const uint32_t params = Guest(cls) && (R32(base, cls) & 0x10u) ? R32(base, w + 0x35C) : 0;
      const uint32_t type = R32(base, params + 0x478);
      if (Guest(w) && !Guest(params))
      {
        out += fmt::format("{}hand {} an item (not a gun)", hand ? ", " : "", hand);
        continue;
      }
      std::string name = fmt::format("type {}", type);
      const uint32_t text = type < 0x40 ? Load32(base, 0x82D21D28 + 4 * type) : 0;
      if (type == 0)
        name = "empty";
      else if (text >= 0x82000000u && text < 0x82140000u &&
               std::string_view(reinterpret_cast<const char *>(base + text)).rfind("GunType_", 0) == 0)
        name = fmt::format("type {} ({})", type, reinterpret_cast<const char *>(base + text) + 8);
      out += fmt::format("{}hand {} {}", hand ? ", " : "", hand, name);
    }
    return out;
  }

  bool Armed() { return REXCVAR_GET(pdz_artefact_carrier_armed); }

  // The flag item in a character's inventory (Rare's own lookup, as the flag base tick 8241C570 does), or 0.
  uint32_t FlagItemOf(PPCContext &ctx, uint8_t *base, uint32_t character)
  {
    if (!Guest(character))
      return 0;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = character + 5164;
    frame.ctx.r4.u64 = 0;
    frame.ctx.r5.u64 = 31;
    sub_824F5BD0(frame.ctx, base);
    const uint32_t entry = frame.ctx.r3.u32;
    return Guest(entry) ? Load32(base, entry) : 0;
  }

  // Item reads go through the readable-memory check: a hand or a watch can hold an item that has just been freed
  // (log b1: a stale gun of an earlier carry read unmapped memory).
  bool IsGunItem(const uint8_t *base, uint32_t w)
  {
    const uint32_t cls = R32(base, w + 8);
    return Guest(cls) && (R32(base, cls) & 0x10u) && Guest(R32(base, w + 0x35C)) && pdz::guestmem::Ok(base, w + 1316, 4);
  }
  uint32_t ClipOf(const uint8_t *base, uint32_t w) { return IsGunItem(base, w) ? (uint32_t(base[w + 1316]) << 8) | base[w + 1317] : 0; }

  // --- the glow (the same calls as cut_scenarios.cpp's Protection Data Thief glow) ---
  constexpr uint32_t kEffects = 0x82D6C020;     // -> effects manager
  constexpr uint32_t kEffectHack2 = 0x820A3C14; // "aid_xml_effect_hack2"
  constexpr uint32_t kVecUp = 0x82073C60, kVecForward = 0x82073C6C;
  constexpr uint32_t kScratchSize = 0x10000;
  uint32_t g_glow_slot[4] = {0, 0, 0, 0};
  bool g_glow_on[4] = {false, false, false, false};
  uint32_t g_scratch = 0;
  bool g_no_effect_logged = false;

  void GlowStop(PPCContext &ctx, uint8_t *base, uint32_t k)
  {
    if (!g_glow_on[k] || !g_glow_slot[k])
      return;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = g_glow_slot[k];
    sub_82228650(frame.ctx, base);
    g_glow_on[k] = false;
  }

  void GlowStart(PPCContext &ctx, uint8_t *base, uint32_t k, const float pos[3], const char *where)
  {
    if (!REXCVAR_GET(pdz_artefact_glow) || g_no_effect_logged)
      return; // off, or this map has no hack effect (logged once)
    GlowStop(ctx, base, k);
    if (!g_scratch)
      g_scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(kScratchSize);
    if (!g_glow_slot[k])
    {
      g_glow_slot[k] = REX_KERNEL_MEMORY()->SystemHeapAlloc(8);
      if (g_glow_slot[k])
        Store32(base, g_glow_slot[k], 0), Store32(base, g_glow_slot[k] + 4, 0);
    }
    if (!g_scratch || !g_glow_slot[k])
      return;
    const uint32_t effects = Load32(base, kEffects);
    uint32_t effect = 0;
    if (Guest(effects))
    {
      rex::CallFrame f(ctx);
      f.ctx.r3.u64 = effects;
      f.ctx.r4.u64 = kEffectHack2;
      sub_82227C68(f.ctx, base);
      effect = f.ctx.r3.u32;
    }
    if (!Guest(effect))
    {
      if (!g_no_effect_logged)
      {
        g_no_effect_logged = true;
        REXLOG_INFO("pdz_artefact: this map has no aid_xml_effect_hack2: the artefacts don't glow");
      }
      return;
    }
    const uint32_t position = g_scratch + kScratchSize - 16;
    for (uint32_t i = 0; i < 3; ++i)
      Store32(base, position + 4 * i, std::bit_cast<uint32_t>(pos[i]));
    const uint32_t sp = (g_scratch + kScratchSize - 0x200) & ~0xFu;
    Store32(base, sp, 0);
    base[sp + 87] = 0;
    base[sp + 95] = 1;
    Store32(base, sp + 100, 0);
    rex::CallFrame frame(ctx);
    frame.ctx.r1.u64 = sp;
    frame.ctx.r3.u64 = g_glow_slot[k];
    frame.ctx.r4.u64 = effect;
    frame.ctx.r5.u64 = position;
    frame.ctx.r6.u64 = kVecUp;
    frame.ctx.r7.u64 = kVecForward;
    frame.ctx.r8.u64 = 0;
    frame.ctx.r9.u64 = 0;
    frame.ctx.r10.u64 = 0;
    sub_82228240(frame.ctx, base);
    g_glow_on[k] = true;
    if (Log())
      REXLOG_INFO("pdz_artefact: team {}'s artefact glows {} at ({:.0f} {:.0f} {:.0f}) (effect {:08X}, {} emitter(s))", k, where,
                  pos[0], pos[1], pos[2], effect, Load32(base, g_glow_slot[k] + 4));
  }

  // The glow on a carrier: its emitters' matrices (emitter +16..+79, translation +64) moved to him every tick. The slot
  // (82228240's r3) is {entries, count}; entry = 8 bytes, +4 = the emitter (a weak link, cleared when it dies).
  void GlowMove(uint8_t *base, uint32_t k, const float pos[3])
  {
    if (!g_glow_on[k] || !g_glow_slot[k])
      return;
    const uint32_t entries = Load32(base, g_glow_slot[k]);
    const uint32_t n = std::min<uint32_t>(Load32(base, g_glow_slot[k] + 4), 16);
    for (uint32_t i = 0; Guest(entries) && i < n; ++i)
    {
      const uint32_t em = Load32(base, entries + 8 * i + 4);
      if (!Guest(em) || !pdz::guestmem::Ok(base, em + 64, 12))
        continue;
      for (uint32_t j = 0; j < 3; ++j)
        Store32(base, em + 64 + 4 * j, std::bit_cast<uint32_t>(pos[j]));
    }
  }
  constexpr float kGlowHeight = 100.0f; // cm above the carrier's feet

  uint32_t CallVirtualByte(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t slot)
  {
    if (!pdz::guestmem::Ok(base, object, 4))
      return 0xFFFFFFFFu;
    const uint32_t vt = Load32(base, object);
    if (vt < 0x82000000u || vt >= 0x83000000u)
      return 0xFFFFFFFFu;
    PPCFunc *fn = pdz::GuestFunction(Load32(base, vt + slot));
    if (!fn)
      return 0xFFFFFFFFu;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = object;
    fn(frame.ctx, base);
    return frame.ctx.r3.u32;
  }

  // A participant's team (the replicated value at info +120, as the mod's ParticipantTeam reads it), or -1.
  int Team(PPCContext &ctx, uint8_t *base, uint32_t participant)
  {
    const uint32_t info = Guest(participant) && pdz::guestmem::Ok(base, participant + 80, 4) ? Load32(base, participant + 80) : 0;
    if (!Guest(info))
      return -1;
    const uint32_t v = CallVirtualByte(ctx, base, info + 120, 24);
    return v == 0xFFFFFFFFu ? -1 : int(int8_t(v & 0xFF));
  }
  bool IsBot(const uint8_t *base, uint32_t participant) { return Load32(base, participant + 944) == 3; }
  uint32_t Character(const uint8_t *base, uint32_t participant) { return Guest(participant) ? Load32(base, participant + 964) : 0; }

  std::string Who(PPCContext &ctx, uint8_t *base, uint32_t participant)
  {
    if (!Guest(participant))
      return "nobody";
    const uint32_t c = Character(base, participant);
    return fmt::format("{} {:08X} (team {}, slot {})", IsBot(base, participant) ? "bot" : "player", c, Team(ctx, base, participant),
                       Load32(base, participant + 924));
  }

  uint32_t Carrier(PPCContext &ctx, uint8_t *base, uint32_t mode, uint32_t k)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = mode;
    frame.ctx.r4.u64 = k;
    sub_8241D1E8(frame.ctx, base);
    return Guest(frame.ctx.r3.u32) ? frame.ctx.r3.u32 : 0;
  }

  bool LocalHumanOnTeam(PPCContext &ctx, uint8_t *base, int team)
  {
    uint32_t p = Load32(base, kParticipants);
    for (int n = 0; Guest(p) && n < 64; ++n, p = Load32(base, p + 4))
    {
      if (Load32(base, p + 944) == 2 && Team(ctx, base, p) == team)
        return true;
    }
    return false;
  }

  // Guest copies of the cue names we hand to the name lookup.
  uint32_t GuestName(uint8_t *base, const char *name)
  {
    static std::unordered_map<std::string, uint32_t> names;
    uint32_t &g = names[name];
    if (!g)
    {
      const size_t n = std::strlen(name) + 1;
      g = REX_KERNEL_MEMORY()->SystemHeapAlloc(uint32_t((n + 15) & ~size_t(15)));
      if (g)
        std::memcpy(base + g, name, n);
    }
    return g;
  }

  std::string GuestString(const uint8_t *base, uint32_t a)
  {
    std::string s;
    if (!pdz::guestmem::Ok(base, a, 64))
      return s;
    for (uint32_t i = 0; i < 96 && base[a + i]; ++i)
      s += char(base[a + i]);
    return s;
  }

  // --- bot roles ---
  struct BotNote
  {
    std::chrono::steady_clock::time_point carrier_since{};
    std::chrono::steady_clock::time_point logged{};
  };
  std::unordered_map<uint32_t, BotNote> g_bots; // character -> note
  std::chrono::steady_clock::time_point g_role_log[4]{};

  // --- the carrier watch (pdz_artefact_log): his hands, shots (clip drops), reloads, switches, where the artefact is ---
  struct Watch
  {
    uint32_t c = 0;
    uint32_t gun[2] = {0, 0};
    uint32_t clip[2] = {0, 0};
    uint32_t shots = 0, reloads = 0, switches = 0; // this carry
    uint32_t shots_s = 0;                          // since the last second line
    uint32_t last_ms = 0;
  };
  Watch g_watch[4];

  std::string GunName(const uint8_t *base, uint32_t w)
  {
    if (!Guest(w))
      return "empty";
    if (!IsGunItem(base, w))
      return fmt::format("item {:08X} (category {})", w, int32_t(R32(base, w + 12)));
    const uint32_t type = R32(base, R32(base, w + 0x35C) + 0x478);
    static const char *kTypes[] = {"Null", "Ak47", "P99", "MP5", "Phoenix", "Uzi", "Flachete", "Falcon", "Laptop", "M16",
                                   "M60", "Magnum", "Shotgun", "SuperDragon", "MiniDragon", "Magsec", "Plastigun", "CMP",
                                   "Plasmarifle", "Reaper", "Rcp120", "Gauss", "Devastator", "Rocketlauncher", "Slayer",
                                   "Oocgun", "Combatshield", "Viblade", "Capacirod", "Tranquilizer", "Flashbang",
                                   "Smokegrenade", "Soundstunner", "Grenade", "Multimine", "Boomerang", "Bombbot",
                                   "Sniperrifle", "Shockwave", "Farsight", "BlueFlag", "RedFlag", "GreenFlag",
                                   "YellowFlag", "Explosives"};
    return type < std::size(kTypes) ? std::string(kTypes[type]) : fmt::format("type {}", type);
  }

  void WatchCarrier(PPCContext &ctx, uint8_t *base, uint32_t k, uint32_t c, uint32_t now, double held_s)
  {
    Watch &w = g_watch[k];
    const bool fresh = w.c != c;
    if (fresh)
    {
      w = Watch{};
      w.c = c;
      w.last_ms = now;
    }
    for (uint32_t h = 0; h < 2; ++h)
    {
      const uint32_t gun = Load32(base, c + 4076 + 4 * h);
      const uint32_t clip = ClipOf(base, gun);
      if (fresh)
      {
        w.gun[h] = gun, w.clip[h] = clip;
        continue;
      }
      if (gun != w.gun[h])
      {
        ++w.switches;
        if (Log())
          REXLOG_INFO("pdz_artefact: carrier {:08X} (team {}'s artefact, {:.1f} s held) SWITCH hand {}: {} -> {} (clip {})",
                      c, k, held_s, h, GunName(base, w.gun[h]), GunName(base, gun), clip);
        w.gun[h] = gun, w.clip[h] = clip;
      }
      else if (gun && clip < w.clip[h])
      {
        w.shots += w.clip[h] - clip, w.shots_s += w.clip[h] - clip;
        w.clip[h] = clip;
      }
      else if (gun && clip > w.clip[h])
      {
        ++w.reloads;
        if (Log())
          REXLOG_INFO("pdz_artefact: carrier {:08X} (team {}'s artefact, {:.1f} s held) RELOAD hand {} {}: clip {} -> {}",
                      c, k, held_s, h, GunName(base, gun), w.clip[h], clip);
        w.clip[h] = clip;
      }
    }
    if (Log() && (fresh || now - w.last_ms >= 1000))
    {
      const uint32_t item = FlagItemOf(ctx, base, c);
      const char *where = !item ? "NOT in his inventory"
                          : (item == Load32(base, c + 4076) || item == Load32(base, c + 4080)) ? "in his HAND"
                                                                                                : "in his inventory (hands free)";
      REXLOG_INFO("pdz_artefact: carrier {:08X} holds team {}'s artefact {:.1f} s: hand 0 {} (clip {}), hand 1 {} (clip {}); "
                  "the artefact item {:08X} is {}; flag lock byte +5438 {}; shots fired while carrying: {} in the last "
                  "second, {} in all; reloads {}, switches {}",
                  c, k, held_s, GunName(base, w.gun[0]), w.clip[0], GunName(base, w.gun[1]), w.clip[1], item, where,
                  base[c + 5438], w.shots_s, w.shots, w.reloads, w.switches);
      w.shots_s = 0;
      w.last_ms = now;
    }
  }

  // --- kills score (pdz_artefact_kill_points): each participant's kill count (info +1188 netvar, value +12), per match ---
  std::unordered_map<uint64_t, int32_t> g_kills; // (killer, victim) -> kill-matrix count

  const char *GoalName(uint32_t g)
  {
    static const char *k[] = {"roam", "1", "2", "attack carrier", "fetch", "carry home", "return dropped", "guard base", "escort"};
    return g < 9 ? k[g] : "?";
  }
} // namespace

namespace pdz::artefact
{
  bool MenuOn() { return REXCVAR_GET(pdz_artefact_menu); }

  bool Active() { return g_match.load(std::memory_order_relaxed) || REXCVAR_GET(pdz_artefact_test_on_ctf); }

  // cut_scenarios.cpp's match start hook: true when ARTEFACT CONTROL was chosen (already turned into CTF).
  void MatchStart(bool chosen)
  {
    g_match.store(chosen, std::memory_order_relaxed);
    for (Flag &f : g_flags)
      f = Flag{};
    g_mode = 0;
    g_bots.clear();
    REXLOG_INFO("pdz_artefact: match start: {}", chosen ? "ARTEFACT CONTROL (Capture the Flag with Artefact rules)"
                                                        : "not Artefact Control");
  }

  // cut_scenarios.cpp's name lookup hook: the Artefact line in place of a flag line (or a name that finds nothing).
  uint32_t CueName(PPCContext &ctx, uint8_t *base, uint32_t name)
  {
    if (!Active() || !Guest(name))
      return name;
    const std::string s = GuestString(base, name);
    constexpr const char *kPre = "XACT_SOUNDBANK_MULTIPLAYER_";
    if (s.rfind(kPre, 0) != 0)
      return name;
    const std::string cue = s.substr(std::strlen(kPre));
    const char *to = nullptr;
    const char *who = "";
    if (cue == "CAPTURE_THE_FLAG")
      to = "ARTEFACT_CONTROL", who = "everyone (the match's opening line)";
    else if (cue == "FLAG_STOLEN")
      to = "ARTEFACT_STOLEN", who = "the owners (Rare's FLAG_STOLEN listeners)";
    else if (cue == "ENEMY_TAKEN_FLAG")
      to = "ENEMY_ARTEFACT_TAKEN", who = "the other teams (Rare's ENEMY_TAKEN_FLAG listeners: the taker's team)";
    else if (cue == "ENEMY_FLAG_DROPPED")
      to = "ARTEFACT_DROPPED", who = "the teams that don't own it (Rare's ENEMY_FLAG_DROPPED listeners: the carrier's team)";
    else if (cue == "FLAG_DROPPED" || cue == "FLAG_RETURNED" || cue == "ENEMY_FLAG_CAPTURED" || cue == "FLAG_CAPTURED_BY_ENEMY")
      to = "SILENT_IN_ARTEFACT_CONTROL", who = "nobody (silenced)";
    if (!to)
      return name;
    const std::string full = std::string(kPre) + to;
    const uint32_t g = GuestName(base, full.c_str());
    if (Log())
      REXLOG_INFO("pdz_artefact: line {} -> {} for {}", cue, to, who);
    return g ? g : name;
  }
} // namespace pdz::artefact

// The capture test of the CTF tick (mid-function hook at 82419DC0): true jumps to its "no capture" path 82419F10.
bool PdzArtefactNoCapture()
{
  return pdz::artefact::Active();
}

// The timeout's return of a dropped flag (8241CFC8: mode, team): noted, so the log tells a timeout from a touch.
REX_HOOK_RAW(sub_8241CFC8)
{
  if (pdz::artefact::Active() && ctx.r4.u32 < 4)
    g_flags[ctx.r4.u32].timeout = true;
  __imp__sub_8241CFC8(ctx, base);
}

REX_HOOK_RAW(sub_824197A0)
{
  if (!pdz::artefact::Active())
  {
    __imp__sub_824197A0(ctx, base);
    return;
  }
  PPCContext saved = ctx;
  const uint32_t mode = ctx.r3.u32;
  if (Guest(mode) && pdz::guestmem::Ok(base, mode, 336))
  {
    if (mode != g_mode)
    {
      g_mode = mode;
      for (Flag &f : g_flags)
        f = Flag{};
      for (uint32_t k = 0; k < 4; ++k)
        g_glow_on[k] = false, g_watch[k] = Watch{}; // a new match: Rare cleared the old effects with its level
      g_kills.clear();
      g_no_effect_logged = false;
      if (Log())
      {
        REXLOG_INFO("pdz_artefact: the CTF mode object {:08X} runs with Artefact rules: a point every {:.0f} s held, "
                    "no capture, return delay (mode +232) {}; carrier armed {}, marker for everyone {}, kill points {}, "
                    "carrier kept off armour {}",
                    mode, REXCVAR_GET(pdz_artefact_seconds_per_point), int32_t(Load32(base, mode + kReturnDelay)),
                    Armed(), REXCVAR_GET(pdz_artefact_marker), REXCVAR_GET(pdz_artefact_kill_points),
                    REXCVAR_GET(pdz_artefact_carrier_no_armour));
        // The level's pick-up spots ([82D6BFD8 +144] +1104: count, 820-byte records; +4 team byte (4 = all,
        // 37 + team), +12 the item: category 19 = armour, as the bot's fetch-armour search 8253B438 reads them).
        const uint32_t holder = Load32(base, 0x82D6BFD8 + 144); // 8253B438: the address itself, then +144, +1104
        const uint32_t list = Guest(holder) ? Load32(base, holder + 1104) : 0;
        if (Guest(holder) && Guest(list))
        {
          const uint32_t n = std::min<uint32_t>(Load32(base, list), 512), recs = Load32(base, list + 4);
          uint32_t armour = 0;
          std::string teams;
          for (uint32_t i = 0; Guest(recs) && i < n; ++i)
          {
            const uint32_t item = Load32(base, recs + 820 * i + 12);
            if (Guest(item) && Load32(base, item + 12) == 19)
            {
              const uint32_t obj = R32(base, recs + 820 * i); // the spot's object: position +16 / +20 / +24 (8253B438)
              ++armour;
              teams += fmt::format(" {} at ({:.0f} {:.0f} {:.0f})", int(base[recs + 820 * i + 4]),
                                   Guest(obj) ? LoadF(base, obj + 16) : 0.0f, Guest(obj) ? LoadF(base, obj + 20) : 0.0f,
                                   Guest(obj) ? LoadF(base, obj + 24) : 0.0f);
            }
          }
          REXLOG_INFO("pdz_artefact: this level's pick-up spots: {}, armour (category 19) {} (team bytes:{})", n, armour,
                      teams.empty() ? " none" : teams);
        }
      }
    }
    const uint32_t now = Load32(base, kGameClock);
    const double per = REXCVAR_GET(pdz_artefact_seconds_per_point);
    for (uint32_t k = 0; k < 4; ++k)
    {
      const uint32_t b = Load32(base, mode + 4 + 4 * k);
      if (Guest(b) && !g_glow_on[k] && g_flags[k].state == 0 && int32_t(Load32(base, mode + kFlagState + 4 * k)) == 0)
      {
        const float pos[3] = {LoadF(base, b + 48), LoadF(base, b + 52), LoadF(base, b + 56)};
        GlowStart(saved, base, k, pos, "at its base");
      }
    }
    for (uint32_t k = 0; k < 4; ++k)
    {
      if (!Guest(Load32(base, mode + 4 + 4 * k)))
        continue; // no base for this team
      Flag &f = g_flags[k];
      const int32_t state = int32_t(Load32(base, mode + kFlagState + 4 * k));
      const uint32_t carrier = state == 1 ? Carrier(saved, base, mode, k) : 0;
      if (state != f.state || (state == 1 && carrier != f.carrier))
      {
        if (state == 1)
        {
          if (Log())
            REXLOG_INFO("pdz_artefact: team {}'s artefact PICKED UP {} by {} (holds: {})", k,
                        f.state == 2 ? "in the field" : "at its base", Who(saved, base, carrier),
                        Hands(saved, base, Guest(carrier) ? Load32(base, carrier + 964) : 0));
          f.since_ms = now;
          f.points = 0;
          f.deaths = int32_t(R32(base, R32(base, carrier + 80) + 1292 + 12));
          g_watch[k] = Watch{}; // a new carry: nothing kept from an earlier one
        }
        else if (state == 2)
        {
          f.dropped_ms = now;
          f.timeout = false;
          if (Log())
          {
            const int32_t deaths = int32_t(R32(base, R32(base, f.carrier + 80) + 1292 + 12));
            REXLOG_INFO("pdz_artefact: team {}'s artefact DROPPED by {} after {:.1f} s held ({} point(s)); his deaths {} -> {} ({})",
                        k, Who(saved, base, f.carrier), double(now - f.since_ms) / 1000.0, f.points, f.deaths, deaths,
                        deaths > f.deaths ? "he died" : "NOT a death");
          }
        }
        else if (state == 0 && f.state == 2)
        {
          // 8241CFC8 puts a flag home for a touch too (log a1f: home 1.4 s after the drop), so the kind comes from the
          // time against Rare's delay (mode +232), and the nearest owner is named.
          const double after = double(now - f.dropped_ms) / 1000.0;
          const double delay = double(int32_t(Load32(base, mode + 232))) / 1000.0;
          const bool by_time = delay > 0.0 && after >= delay - 0.5;
          if (Log())
          {
            const uint32_t at = mode + 184 + 12 * k;
            const float dx0 = LoadF(base, at), dy0 = LoadF(base, at + 4), dz0 = LoadF(base, at + 8);
            uint32_t nearest = 0;
            double best = 1e30;
            for (uint32_t q = Load32(base, kParticipants), n = 0; Guest(q) && n < 130; q = Load32(base, q + 4), ++n)
            {
              const uint32_t c = Load32(base, q + 964);
              if (!Guest(c) || Team(saved, base, q) != int(k))
                continue;
              const double dx = LoadF(base, c + 48) - dx0, dy = LoadF(base, c + 52) - dy0, dz = LoadF(base, c + 56) - dz0;
              const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
              if (d < best)
                best = d, nearest = q;
            }
            REXLOG_INFO("pdz_artefact: team {}'s artefact RETURNED home ({}) {:.1f} s after the drop (Rare's delay {:.1f} s); "
                        "nearest of its team to the drop place: {}",
                        k, by_time ? "by itself: Rare's timeout" : "by a team-mate's touch", after, delay,
                        nearest ? fmt::format("{} at {:.1f} m", Who(saved, base, nearest), best / 100.0) : std::string("none"));
          }
          if (LocalHumanOnTeam(saved, base, int(k)))
          {
            mp_announcer::Line(saved, base, "XACT_SOUNDBANK_MULTIPLAYER_ARTEFACT_SECURED", "artefact secured");
            if (Log())
              REXLOG_INFO("pdz_artefact: line ARTEFACT_SECURED for team {} (a player here is on it)", k);
          }
          else if (Log())
            REXLOG_INFO("pdz_artefact: line ARTEFACT_SECURED not said: no player here is on team {}", k);
        }
        else if (state == 0 && f.state == 1 && Log())
          REXLOG_INFO("pdz_artefact: team {}'s artefact went home straight from a carrier (unexpected with capture off)", k);
        f.state = state;
        f.carrier = carrier;
        if (state == 1)
        {
          const uint32_t c = Character(base, carrier);
          if (Armed() && Guest(c))
          {
            const float pos[3] = {LoadF(base, c + 48), LoadF(base, c + 52) + kGlowHeight, LoadF(base, c + 56)};
            GlowStart(saved, base, k, pos, "on its carrier");
          }
          else
            GlowStop(saved, base, k);
        }
        else
        {
          const uint32_t at = state == 2 ? mode + 184 + 12 * k : Load32(base, mode + 4 + 4 * k) + 48;
          const float pos[3] = {LoadF(base, at), LoadF(base, at + 4), LoadF(base, at + 8)};
          GlowStart(saved, base, k, pos, state == 2 ? "where it was dropped" : "at its base");
        }
      }
      if (state == 1 && Guest(carrier) && Guest(Character(base, carrier)))
      {
        const uint32_t c = Character(base, carrier);
        WatchCarrier(saved, base, k, c, now, double(now - f.since_ms) / 1000.0);
        if (Armed())
        {
          const float pos[3] = {LoadF(base, c + 48), LoadF(base, c + 52) + kGlowHeight, LoadF(base, c + 56)};
          GlowMove(base, k, pos);
        }
      }
      if (state == 1 && Guest(carrier))
      {
        const int team = Team(saved, base, carrier);
        const uint32_t due = uint32_t(double(now - f.since_ms) / (per * 1000.0));
        while (team >= 0 && team < 4 && f.points < due)
        {
          ++f.points;
          const uint32_t cell = mode + kScoreTable + 16 * uint32_t(team) + 4 * k;
          Store32(base, cell, Load32(base, cell) + 1);
          if (Log())
            REXLOG_INFO("pdz_artefact: POINT for team {}: {} has held team {}'s artefact {:.1f} s (point {} of this carry; "
                        "table [{}][{}] now {})",
                        team, Who(saved, base, carrier), k, double(now - f.since_ms) / 1000.0, f.points, team, k,
                        int32_t(Load32(base, cell)));
        }
      }
    }
    if (const int32_t per_kill = REXCVAR_GET(pdz_artefact_kill_points); per_kill > 0)
    {
      // Kills from Rare's per-participant kill matrix (participant +128 + 4 x victim slot, +1 per kill, written
      // unconditionally by the kill bookkeeping 8243F498; test_mp_setup.cpp). The kills netvar (info +1188, value
      // +12) didn't move in a CTF match (log b2b: two carriers died, no change). Enemies only: a team-mate or
      // himself scores nothing.
      std::vector<uint32_t> list;
      for (uint32_t q = Load32(base, kParticipants), n = 0; Guest(q) && n < 64; q = Load32(base, q + 4), ++n)
        list.push_back(q);
      static uint32_t s_netvar_log = 0;
      const bool netvar_log = Log() && now - s_netvar_log >= 15000;
      if (netvar_log)
        s_netvar_log = now;
      std::string nv;
      for (uint32_t killer : list)
      {
        const int kt = Team(saved, base, killer);
        if (netvar_log)
        {
          const uint32_t info = R32(base, killer + 80);
          nv += fmt::format(" | slot {} team {}: netvars kills {} deaths {} suicides {} score {}", R32(base, killer + 924), kt,
                            int32_t(R32(base, info + 1188 + 12)), int32_t(R32(base, info + 1292 + 12)),
                            int32_t(R32(base, info + 1240 + 12)), int32_t(R32(base, info + 1084 + 12)));
        }
        for (uint32_t victim : list)
        {
          const uint32_t slot = R32(base, victim + 924);
          if (victim == killer || slot >= 64 || !pdz::guestmem::Ok(base, killer + 128 + 4 * slot, 4))
            continue;
          const int32_t count = int32_t(Load32(base, killer + 128 + 4 * slot));
          const uint64_t key = (uint64_t(killer) << 32) | victim;
          auto [it, first] = g_kills.try_emplace(key, count);
          if (first || count <= it->second)
          {
            it->second = count;
            continue;
          }
          const int32_t delta = count - it->second;
          it->second = count;
          const int vt = Team(saved, base, victim);
          if (kt < 0 || kt > 3 || vt == kt)
          {
            if (Log())
              REXLOG_INFO("pdz_artefact: kill by {} of {}: no points (same team)", Who(saved, base, killer), Who(saved, base, victim));
            continue;
          }
          const uint32_t cell = mode + kScoreTable + 16 * uint32_t(kt) + 4 * uint32_t(kt);
          Store32(base, cell, Load32(base, cell) + uint32_t(delta * per_kill));
          if (Log())
            REXLOG_INFO("pdz_artefact: KILL POINTS for team {}: {} killed {} ({} in the matrix now): +{} (pdz_artefact_kill_points {})",
                        kt, Who(saved, base, killer), Who(saved, base, victim), count, delta * per_kill, per_kill);
        }
      }
      if (netvar_log)
        REXLOG_INFO("pdz_artefact: participants' netvars (kill points diagnosis){}", nv);
    }
  }
  __imp__sub_824197A0(ctx, base);
}

// A brain's group sizes: protectors = group 1, hunters = group 0, group 2 empty.
REX_HOOK_RAW(sub_8214B3F8)
{
  const uint32_t brain = ctx.r3.u32, sizes = ctx.r4.u32;
  if (pdz::artefact::Active() && Guest(brain) && Guest(sizes) && Load32(base, brain) == kCtfBrainVtable)
  {
    PPCContext saved = ctx;
    const int team = int(int32_t(Load32(base, brain + 4)));
    uint32_t bots = 0;
    uint32_t p = Load32(base, kParticipants);
    for (int n = 0; Guest(p) && n < 64; ++n, p = Load32(base, p + 4))
    {
      if (IsBot(base, p) && Guest(Character(base, p)) && Team(saved, base, p) == team)
        ++bots;
    }
    const uint32_t prot = bots <= 1 ? 0u : std::min<uint32_t>(bots, uint32_t(std::lround(REXCVAR_GET(pdz_artefact_bot_protectors) * bots)));
    const uint32_t was[3] = {Load32(base, sizes), Load32(base, sizes + 4), Load32(base, sizes + 8)};
    Store32(base, sizes, bots - prot);
    Store32(base, sizes + 4, prot);
    Store32(base, sizes + 8, 0);
    static uint32_t s_last[4] = {~0u, ~0u, ~0u, ~0u};
    if (Log() && team >= 0 && team < 4 && s_last[team] != (bots << 8 | prot))
    {
      s_last[team] = bots << 8 | prot;
      REXLOG_INFO("pdz_artefact: team {} bots {}: {} hunter(s) (group 0), {} protector(s) (group 1); Rare's split was {} / {} / {}",
                  team, bots, bots - prot, prot, was[0], was[1], was[2]);
    }
  }
  __imp__sub_8214B3F8(ctx, base);
}

// After the brain's tick: the Artefact overrides (escort, hunt, a carrier that keeps moving) and the role log.
REX_HOOK_RAW(sub_8214A9F0)
{
  const uint32_t brain = ctx.r3.u32;
  PPCContext saved = ctx;
  __imp__sub_8214A9F0(ctx, base);
  if (!pdz::artefact::Active() || !Guest(brain) || Load32(base, brain) != kCtfBrainVtable)
    return;
  const uint32_t mode = Load32(base, brain + 56);
  const uint32_t table = Load32(base, brain + 8);
  const int team = int(int32_t(Load32(base, brain + 4)));
  if (!Guest(mode) || !Guest(table) || team < 0 || team > 3)
    return;
  // Our carrier (of another team's artefact) and the thief of ours.
  uint32_t our_carrier = 0, thief = 0;
  for (uint32_t k = 0; k < 4; ++k)
  {
    if (!Guest(Load32(base, mode + 4 + 4 * k)) || int32_t(Load32(base, mode + kFlagState + 4 * k)) != 1)
      continue;
    const uint32_t c = Carrier(saved, base, mode, k);
    if (!c)
      continue;
    if (int(k) == team)
      thief = Character(base, c);
    else if (Team(saved, base, c) == team)
      our_carrier = Character(base, c);
  }
  const int32_t own_state = int32_t(Load32(base, mode + kFlagState + 4 * uint32_t(team)));
  const auto now = std::chrono::steady_clock::now();
  const bool log = Log() && now - g_role_log[team] >= std::chrono::seconds(3);
  if (log)
    g_role_log[team] = now;
  std::string lines;
  for (uint32_t g = 0; g < 2; ++g)
  {
    for (uint32_t i = 0; i < 64; ++i)
    {
      const uint32_t c = Load32(base, table + 512 * g + 8 * i + 4);
      if (!Guest(c))
        continue;
      const char *role = g == 1 ? "protector" : "hunter";
      if (c == our_carrier)
      {
        role = "CARRIER";
        BotNote &note = g_bots[c];
        if (note.carrier_since == std::chrono::steady_clock::time_point{})
          note.carrier_since = now;
        const double t = std::chrono::duration<double>(now - note.carrier_since).count();
        if (Armed())
        {
          // Round 2 (log b1): on goal 5 Rare's bot puts his gun away (hand empty for the whole 8 s) and draws it on
          // goal 7. An armed carrier stays on goal 7 (random spots round his own artefact at his base: moving, gun
          // out); with his own artefact away from home, goal 0 (Rare's normal fighting).
          objective_bots::SetGoal(saved, base, c, own_state == 0 ? 7 : 0, 0);
        }
        else
        {
          const bool patrol = own_state == 0 && std::fmod(t, 14.0) >= 8.0;
          objective_bots::SetGoal(saved, base, c, patrol ? 7 : 5, 0);
        }
      }
      else
      {
        g_bots[c].carrier_since = {};
        if (g == 1 && own_state == 0 && our_carrier)
          objective_bots::SetGoal(saved, base, c, 8, our_carrier); // protectors escort our carrier
        else if (g == 0 && thief)
          objective_bots::SetGoal(saved, base, c, 3, thief); // hunters go for the thief of ours
        else if (g == 0 && our_carrier)
          objective_bots::SetGoal(saved, base, c, 0, 0); // nothing to fetch: hunters fight
      }
      if (log)
      {
        const uint32_t goal = Load32(base, c + kBotGoal);
        lines += fmt::format(" | {:08X} {} goal {} ({}) target {:08X} at ({:.0f} {:.0f} {:.0f}){}", c, role, goal, GoalName(goal),
                             Load32(base, c + kBotTarget), LoadF(base, c + 48), LoadF(base, c + 52), LoadF(base, c + 56),
                             c == our_carrier ? " holds: " + Hands(saved, base, c) : std::string());
      }
    }
  }
  if (log)
    REXLOG_INFO("pdz_artefact: team {} bots (own artefact {}, our carrier {:08X}, thief {:08X}){}", team,
                own_state == 0 ? "home" : own_state == 1 ? "STOLEN" : "dropped", our_carrier, thief, lines);
}

// ---------------------------------------------------------------------------------------------------------------
// Round 2 (Wed 25 Nov): the carrier keeps his guns.
//
// Rare's CTF: the flag base tick (8241C570) gives the carrier a flag item (82578D88: gun type 40 + team, category 31)
// through 82579408 -> 8254BCA0, which for category 31 has the switcher (character +5780, vtable 0) draw it at once and
// locks his actions (8241D888: mask 0x1000000000000026 through 8254D8F0 / 8254D9F0, marked at +5438). Bit 1 (mask 2)
// is what the switch request (824F8358) asks for, so a CTF carrier can't switch: the flag stays in hand, no gun.
// With pdz_artefact_carrier_armed both are skipped (mid-function hook at 8254BD88, the category test, jumping to the
// function's end 8254BDDC): the flag item stays in his inventory, his gun stays in hand, nothing is locked. The flag
// can't be drawn later either (cut_scenarios.cpp's switch / hand hooks ask RefuseFlagDraw). It drops at his death as
// Rare's does (the flag item's destructor reports the drop, 82569708 -> 82578F00).
bool PdzArtefactKeepHands(PPCRegister &r26, PPCRegister &r31)
{
  if (!pdz::artefact::Active() || !Armed())
    return false;
  auto *rt = rex::Runtime::instance();
  uint8_t *base = rt ? rt->virtual_membase() : nullptr;
  if (!base || !Guest(r31.u32) || Load32(base, r31.u32 + 12) != 31)
    return false;
  if (Log())
    REXLOG_INFO("pdz_artefact: character {:08X} takes the artefact (flag item {:08X}) into his inventory; his hands stay "
                "as they are (Rare's draw and action lock skipped)",
                r26.u32, r31.u32);
  return true;
}

// The flag base tick's third loop (8241C958): every frame Rare unlocks the carrier, has the switcher draw his flag
// item again if something else is in his hand, and locks him (mask 0x1000000000000026: bit 1 = switching). For an
// armed carrier the whole step is skipped (true jumps to the next team, 8241C9F0).
bool PdzArtefactNoFlagInHand(PPCRegister &r31)
{
  (void)r31;
  return pdz::artefact::Active() && Armed();
}

namespace pdz::artefact
{
  // From cut_scenarios.cpp's switch (824F83B8) and hand (8254BA98) hooks: true = refuse drawing this item.
  bool RefuseFlagDraw(uint8_t *base, uint32_t character, uint32_t item)
  {
    if (!Active() || !Armed() || !Guest(item) || Load32(base, item + 12) != 31)
      return false;
    if (Log())
    {
      static uint64_t last = 0;
      const uint64_t key = (uint64_t(character) << 32) | item;
      if (key != last)
        REXLOG_INFO("pdz_artefact: character {:08X} may not draw the artefact (flag item {:08X}): it stays in his inventory",
                    character, item);
      last = key;
    }
    return true;
  }
} // namespace pdz::artefact

// The switch request (switcher, item): logged for carriers, to see what Rare does on "switch weapon".
REX_HOOK_RAW(sub_824F8358)
{
  const uint32_t switcher = ctx.r3.u32, item = ctx.r4.u32;
  const uint32_t lr = uint32_t(ctx.lr);
  const uint32_t c = Guest(switcher) ? Load32(base, switcher + 76) : 0;
  bool carrier = false;
  if (pdz::artefact::Active() && Log() && Guest(c))
    for (uint32_t k = 0; k < 4; ++k)
      carrier = carrier || (g_flags[k].state == 1 && g_watch[k].c == c);
  __imp__sub_824F8358(ctx, base);
  static uint64_t last_key = 0;
  const uint64_t key = (uint64_t(c) << 32) ^ item ^ (uint64_t(lr) << 1) ^ (ctx.r3.u32 & 0xFF);
  if (carrier && key != last_key)
  {
    last_key = key;
    REXLOG_INFO("pdz_artefact: carrier {:08X} asks to switch to {} from {:08X}: {} (hands now: {} / {})", c, GunName(base, item),
                lr, (ctx.r3.u32 & 0xFF) ? "accepted" : "REFUSED (Rare's action lock, mask 2, or ours for the artefact)", GunName(base, Load32(base, c + 4076)),
                GunName(base, Load32(base, c + 4080)));
  }
}

// Items into an inventory: armour (category 19) for a carrier is refused with pdz_artefact_carrier_no_armour.
REX_HOOK_RAW(sub_8254BCA0)
{
  const uint32_t c = ctx.r3.u32, item = ctx.r4.u32;
  if (pdz::artefact::Active() && Guest(item) && pdz::guestmem::Ok(base, item + 12, 4) && Load32(base, item + 12) == 19)
  {
    bool carrier = false;
    for (uint32_t k = 0; k < 4; ++k)
      carrier = carrier || (g_flags[k].state == 1 && g_watch[k].c == c);
    const bool refuse = carrier && REXCVAR_GET(pdz_artefact_carrier_no_armour);
    if (Log())
      REXLOG_INFO("pdz_artefact: armour (item {:08X}) to character {:08X}{}", item, c,
                  refuse ? ": REFUSED, he carries an artefact" : carrier ? " (he carries an artefact; allowed)" : "");
    if (refuse)
    {
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_8254BCA0(ctx, base);
}

// The map's flag loop (8226D280): a carried flag is drawn for a viewer only when Rare's friend test (8251EBD0 at
// 8226EE58: viewer, carrier) says yes. Mid-function hook at 8226EE5C (r3 = that answer, r31 = the carrier participant,
// r19 = the map: +2564 -> its viewer participant): with pdz_artefact_marker everyone sees the carrier.
void PdzArtefactMarkerAll(PPCRegister &r3, PPCRegister &r19, PPCRegister &r31)
{
  if (!pdz::artefact::Active() || !REXCVAR_GET(pdz_artefact_marker))
    return;
  const bool rare = (r3.u32 & 0xFF) != 0;
  r3.u64 = 1;
  if (!Log())
    return;
  auto *rt = rex::Runtime::instance();
  uint8_t *base = rt ? rt->virtual_membase() : nullptr;
  if (!base || !Guest(r19.u32))
    return;
  static std::unordered_map<uint32_t, uint32_t> seen; // viewer -> carrier last logged
  const uint32_t viewer = Load32(base, r19.u32 + 2564);
  if (seen.size() > 64)
    seen.clear();
  if (seen[viewer] == r31.u32)
    return;
  seen[viewer] = r31.u32;
  REXLOG_INFO("pdz_artefact: MARKER: viewer {:08X} (character {:08X}) sees carrier {:08X} (character {:08X}) on his map ({})",
              viewer, Guest(viewer) ? Load32(base, viewer + 964) : 0, r31.u32, Guest(r31.u32) ? Load32(base, r31.u32 + 964) : 0,
              rare ? "a team-mate: Rare shows it too" : "an enemy: Rare would hide it");
}
