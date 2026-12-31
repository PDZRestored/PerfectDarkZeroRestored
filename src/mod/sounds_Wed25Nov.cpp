// Sound round (Wed 25 Nov 2026): the okayed silent moments. TU3 addresses. Needs pdz_restored_sounds; each moment has
// its own switch (on).
//
// THE RULE (the tester's): only Rare's own recording made for the thing, at a moment that exists in Rare's game, proven
// silent by the census; played through Rare's own sound calls, so Rare's ranges, mix and our wall cut apply as for any
// of Rare's sounds. Nothing is placed in the world by hand: every sound belongs to an object of Rare's at a moment of
// Rare's.
//
// ANIMATION MOMENTS. Every animation slot start of a character or prop goes through 821EB0A0 / 821EB1E8 (hooked in
// counter_op_jetpack.cpp, which calls SlotStart here: r3 = the animation object A = the owner's +72, r4 = the entry,
// [entry] = the animation's name). Rare's own sound events are 12-byte records {f32 fraction, u16 type (8 = sound),
// u16, name} that 824FBAB0 hands to the dispatcher 821EDD40(owner, event): for type 8 it looks the name up (82202D20)
// and plays it for the owner (821FB150, Rare's sound of an animated object). These animations carry no sound event,
// although Rare recorded the sound for them:
//   pdz_snd_weapon_case   prop_container_WeaponsCaseLockbotAnim (the Locktopus weapon case's lid opening) ->
//                         STOCK_WEAPON_CHEST_OPEN; ..._WeaponsCaseLockbotClose -> STOCK_WEAPON_CHEST_CLOSE. As one of
//                         Rare's events at fraction 0 (the lid starts to move): a record of ours handed to 821EDD40.
//   pdz_snd_valve_turn    prop_electrical_Air_Pressure_Control_OpenValve (the Laboratory gas valve),
//                         prop_electrical_Waterwheel_Open (the River gate valve and the Trinity Escape water valve):
//                         STOCK_VALVE_TURN, held for as long as the valve turns (its slot plays), at the valve.
//   pdz_snd_typing        chars_interactions_Typing_* (computerdeskanim*, TypeKeyboardOnTable, TypeOnTrinityConsole)
//                         and autoloader_typeatconsole: STOCK_TYPING_LP for as long as the character types, stopped
//                         when the typing slot ends or fades out, at the character (it follows him).
// The owner of A is found once per start in Rare's world list (the object whose +72 is A).
//
// MOTORS. pdz_snd_hardpoint_motor: a hardpoint turret (class 0x2E, vtable 820C5BE0, update 8258CEA0, hooked in
//   bot_turrets.cpp, which calls Hardpoint here) plays STOCK_HARDPOINT_MOTOR while its gunner turns it and stops
//   when it stops, as Rare's camera motor loop does for the security cameras (started while the head turns, stopped
//   when it is still). Turning = the turret's own aim (yaw +928, pitch +924) changing while it has a gunner (+1476);
//   at the turret's place.
//
// ROLLING. pdz_snd_gas_cylinder_roll: a gas cylinder (model container_gas_cylinder) that rolls along the floor (its
//   horizontal speed over pdz_snd_roll_min_speed while it moves little up or down) plays STOCK_GAS_CYLINDER_ROLL,
//   following it, stopped when it stops. Rare's roll / push slot (+176) never fires for rolling props. Oil drums
//   are left silent while rolling (the tester's decision).
//
// THE BRIDGE BLAST DOORS (log only, pdz_snd_door_log): every sound the lv13 sliding doors (door10 / 11 / 12) ask for,
//   from their animation (STOCK_LABDOOR_*) and from their template's door slots (STOCK_DOOR_WOOD_*), with where Jo
//   was. The proposal (bymodel_sounds_Wed18Nov.cpp): pdz_fix_lv13_door_wood (off) drops their wooden layer as
//   pdz_fix_round_door_wood does for the round doors.
#include <algorithm>
#include <cctype>
#include <array>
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
#include <rex/system/kernel_state.h>
#include "guest_function.h" // Fri 27 Nov: pdz::GuestFunction (a gun's event handler)

#include "guest_function.h"
#include "guest_readable_Sat21Nov.h"
#include "restored_voice_Wed18Nov.h"

REXCVAR_DECLARE(bool, pdz_restored_sounds);
REXCVAR_DEFINE_BOOL(pdz_snd_weapon_case, true, "Gameplay",
                    "Restored sound (Wed 25 Nov): the Locktopus weapon cases' lids play Rare's STOCK_WEAPON_CHEST_OPEN / "
                    "_CLOSE as their open / close animations start (Bridge, Trinity Infiltration, Jungle, Rooftops)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_valve_turn, true, "Gameplay",
                    "Restored sound (Wed 25 Nov): a valve or wheel plays Rare's STOCK_VALVE_TURN while it turns (River's "
                    "gate valve, the Laboratory gas valve, the Trinity Escape water valve)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_mechanic_typing_Mon30Nov, true, "Gameplay",
                    "Restored sound (Mon 30 Nov): the Subway mechanic typing at the robot lifter's keyboard plays Rare's "
                    "STOCK_TYPING_LP from his position, at the Laboratory scientist's range (12 m), only while his typing "
                    "animation (autoloader_typeatconsole) plays: the Laboratory typing code, with his animation slots "
                    "watched each frame (his animation does not pass the slot start the scientists' does)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_typing, true, "Gameplay",
                    "Restored sound (Wed 25 Nov): a character typing at a keyboard (Rare's typing animations) plays "
                    "Rare's STOCK_TYPING_LP while he types, and stops when he stops")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_hardpoint_motor, true, "Gameplay",
                    "Restored sound (Wed 25 Nov): a mounted gun (hardpoint) plays Rare's STOCK_HARDPOINT_MOTOR while it "
                    "turns and stops when it stops, as Rare's security cameras do with their motor")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_motor_turn_min, 0.002, "Gameplay",
                      "Restored sound (Wed 25 Nov): the hardpoint motor runs while the gunner's view turns by more than "
                      "this per frame (the turret's yaw + pitch)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_gas_cylinder_roll, true, "Gameplay",
                    "Restored sound (Wed 25 Nov): a gas cylinder rolling along the floor plays Rare's "
                    "STOCK_GAS_CYLINDER_ROLL while it rolls (its falls keep Rare's own sound; oil drums stay silent)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_roll_min_speed, 40.0, "Gameplay",
                      "Restored sound (Wed 25 Nov): a gas cylinder counts as rolling above this speed along the floor "
                      "(cm/s)")
    .range(1.0, 1000.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_roll_log, false, "Debug",
                    "Log only (Thu 26 Nov): the gas cylinder scan (objects walked, cylinders found) and each watched "
                    "cylinder's speed while it moves (its own line budget)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_sniper_set, false, "Gameplay",
                    "Restored sound (Wed 25 Nov; off until heard again, Fri 27 Nov): the sniper rifle's quick raise (every draw after the first) plays Rare's "
                    "GUNS_SNIPE_RAISEFAST_RATTLE1 / _RATTLE2 at the raise's own marker (Rare's event at 0.561 of the "
                    "raise), the second pdz_snd_snipe_rattle2_s later")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snd_snipe_rattle2_s, 0.2, "Gameplay",
                      "Restored sound (Wed 25 Nov): seconds from the sniper raise's first rattle to its second")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_frag_throwunder, true, "Gameplay",
                    "Restored sound (Wed 25 Nov): the frag grenade's underarm throw plays Rare's own "
                    "GUNS_FRAG_GRENADE_THROWUNDER at its event (Rare's data gives it the flashbang's overarm sound)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_door_log, false, "Debug",
                    "Log only (Wed 25 Nov): every sound the Bridge blast doors (lv13 sliding doors) ask for, from their "
                    "animation and from their door slots, with where Jo was")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_wed25_log, false, "Debug",
                    "Log (Wed 25 Nov): one line per start / stop of the restored sounds of this round (rate-limited)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_gun_anim_log, false, "Debug",
                    "Log only (Thu 26 Nov night): the first-person gun animation player (824FB210): each channel's clip "
                    "when it changes (its name, length, time), and every event list Rare's 821F3240 builds (the caller, "
                    "each event's type, fraction and sound name)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_sniper_lower, false, "Gameplay",
                    "Restored sound (Thu 26 Nov night): putting the sniper rifle away (its lower animation) plays Rare's "
                    "GUNS_SNIPE_LOWER_RATTLE as the animation starts")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_sniper_idles, false, "Gameplay",
                    "Restored sound (Thu 26 Nov night): the sniper rifle's idle fidgets play Rare's recordings: the stretch "
                    "(liftidle) GUNS_SNIPE_IDLESTRETCH_RATTLE as it starts; the tweak (tiltidle) GUNS_SNIPE_IDLETWEEK_CLICKS "
                    "as it starts, _RATTLE1 at a third and _RATTLE2 at two thirds of it (Rare left no marker for these: "
                    "the timing is ours, check it by ear)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_frag_lower, false, "Gameplay",
                    "Restored sound (Thu 26 Nov night, off until the census proves the moment silent): putting the frag "
                    "grenade away (grenade_lower) plays Rare's GUNS_FRAG_GRENADE_LOWER as the animation starts")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_props_near_Sun20Dec, 0, "Testing",
                     "TESTING TOOL (Sun 20 Dec): each new value N > 0 lists every world object within N metres of Jo with its model and the "
                     "animations in its slots; N < 0 = every object in the level whose model name has valve or wheel in it. Objects listed within 6 m "
                     "are then watched: each new animation in their slots is logged")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_valve_own_turn_Sun20Dec, true, "Gameplay",
                    "Restored sound: the River and Rooftops wheel valves play Rare's STOCK_VALVE_TURN while their own animation turns them (needs "
                    "pdz_snd_valve_turn). false = silent, as in the original")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_anim_probe, false, "Testing",
                    "TESTING TOOL (Wed 25 Nov): log every animation slot start of a character or prop (name, object, "
                    "owner) whose name is of interest, and the watched slots' time ten times a second")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_821EDD40); // Rare's animation event dispatcher (owner, event)
REX_EXTERN(__imp__sub_821F3240); // (temp, queue, &list): the events an animation player's time passed, as a list
REX_EXTERN(__imp__sub_824FB210); // Thu 26 Nov night: the first-person gun animation player's update (log only)

namespace
{
  constexpr uint32_t kPlayerOne = 0x82E3C3E4; // player 1's character (+6792 the next human)
  constexpr uint32_t kGame = 0x82D6BFD8;
  constexpr uint32_t kWorldFirst = 43212, kWorldEnd = 43216; // world (game +24): nodes (+4 object, +12 next)
  constexpr uint32_t kSoundPos = 16;                          // a placed sound's place (sub_821FF428)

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
  bool Rd(const uint8_t *base, uint32_t a, uint32_t n) { return Guest(a) && pdz::guestmem::Ok(base, a, n); }
  uint32_t R32(const uint8_t *base, uint32_t a) { return Rd(base, a, 4) ? Load32(base, a) : 0; }
  bool On() { return REXCVAR_GET(pdz_restored_sounds); }
  bool Log() { return REXCVAR_GET(pdz_snd_wed25_log); }

  // Mon 30 Nov: true while WatchSlots (the Subway mechanic's typing) or the valve rules read a name: the text may be at any
  // alignment (as the 26 Nov model names). Elsewhere the old 4-byte rule stays as it was.
  thread_local bool t_any_alignment = false;
  std::string EntryName(const uint8_t *base, uint32_t entry)
  {
    const uint32_t text = R32(base, entry);
    if (t_any_alignment ? !(text >= 0x10000u && text < 0xF0000000u && pdz::guestmem::Ok(base, text, 96)) : !Rd(base, text, 96))
      return {};
    const char *t = reinterpret_cast<const char *>(base + text);
    return std::string(t, strnlen(t, 96));
  }
  bool Has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }

  // Thu 26 Nov: the name text may be at any alignment (as the F12 pointer reads it); the old 4-byte rule (Rd) lost
  // every model whose name is not aligned, e.g. Datacore's gas cylinders. aligned_only = the old rule (the log's count).
  std::string ModelOf(const uint8_t *base, uint32_t object, bool aligned_only = false)
  {
    const uint32_t setup = R32(base, object + 84);
    const uint32_t name = Rd(base, setup, 144) ? Load32(base, setup + 140) : 0;
    if (aligned_only ? !Rd(base, name, 96) : !pdz::guestmem::Ok(base, name, 96))
      return {};
    const char *c = reinterpret_cast<const char *>(base + name);
    std::string s;
    for (size_t n = 0; n < 95 && c[n] >= 32 && c[n] < 127; ++n)
      s.push_back(char(std::tolower(static_cast<unsigned char>(c[n]))));
    return s;
  }

  // Rare's world list, object by object (at most `cap`).
  template <typename F> void ForWorld(const uint8_t *base, uint32_t cap, F &&f)
  {
    const uint32_t world = R32(base, kGame + 24);
    if (!Rd(base, world + kWorldFirst, 8))
      return;
    const uint32_t end = Load32(base, world + kWorldEnd);
    uint32_t node = Load32(base, world + kWorldFirst);
    for (uint32_t i = 0; Rd(base, node, 16) && node != end && i < cap; ++i, node = Load32(base, node + 12))
    {
      const uint32_t o = Load32(base, node + 4);
      if (Rd(base, o, 0x60) && !f(o))
        return;
    }
  }
  uint32_t OwnerOf(const uint8_t *base, uint32_t a)
  {
    // A back-pointer in A itself (an object whose +72 is A), else Rare's world list.
    if (Rd(base, a, 0x200))
      for (uint32_t off = 0; off < 0x200; off += 4)
      {
        const uint32_t w = Load32(base, a + off);
        if (w != a && Rd(base, w, 0x60) && Load32(base, w + 72) == a)
          return w;
      }
    uint32_t found = 0;
    ForWorld(base, 16384, [&](uint32_t o) {
      if (Load32(base, o + 72) == a)
      {
        found = o;
        return false;
      }
      return true;
    });
    return found;
  }

  void Pos(const uint8_t *base, uint32_t o, float out[3])
  {
    for (int i = 0; i < 3; ++i)
      out[i] = LoadF(base, o + 48 + 4 * i);
  }
  float JoDist(const uint8_t *base, const float at[3])
  {
    const uint32_t c = R32(base, kPlayerOne);
    if (!Rd(base, c, 64))
      return -1.0f;
    float d = 0;
    for (int i = 0; i < 3; ++i)
      d += (LoadF(base, c + 48 + 4 * i) - at[i]) * (LoadF(base, c + 48 + 4 * i) - at[i]);
    return std::sqrt(d) / 100.0f;
  }

  // The slot of A playing an entry (A +4 = the slot set: +12 node array, +20 head; node +2 next, +4 the slot; slot
  // +244 the entry, +284 fade state (3 = fading out), +16 the sampler: +164 t 0..1), or 0.
  uint32_t SlotOf(const uint8_t *base, uint32_t a, uint32_t entry, const std::string &name = {})
  {
    const uint32_t set = R32(base, R32(base, a + 72) + 4); // (a = the owner: its animation object +72, the slot set +4)
    if (!Rd(base, set, 48))
      return 0;
    const uint32_t arr = Load32(base, set + 12), head = Load32(base, set + 20);
    int32_t idx = head >= arr ? int32_t((head - arr) >> 3) : -1;
    for (int n = 0; idx >= 0 && idx < 256 && n < 24; ++n)
    {
      const uint32_t node = arr + uint32_t(idx) * 8;
      if (!Rd(base, node, 8))
        break;
      const uint32_t slot = Load32(base, node + 4);
      if (Rd(base, slot, 0x140) && (Load32(base, slot + 244) == entry || (!name.empty() && EntryName(base, Load32(base, slot + 244)) == name)))
        return slot;
      idx = int16_t((uint16_t(base[node + 2]) << 8) | base[node + 3]);
    }
    return 0;
  }

  // One of Rare's sound events handed to Rare's dispatcher for an owner (type 8 at fraction 0, our name record).
  uint32_t g_event = 0;
  std::unordered_map<std::string, uint32_t> g_names;
  uint32_t GuestName(uint8_t *base, const char *name)
  {
    uint32_t &g = g_names[name];
    if (!g)
    {
      const size_t n = std::strlen(name) + 1;
      g = REX_KERNEL_MEMORY()->SystemHeapAlloc(uint32_t((n + 15) & ~size_t(15)));
      if (g)
        std::memcpy(base + g, name, n);
    }
    return g;
  }
  // Fri 27 Nov night: a sound event for a gun, the way Rare's gun update sub_8223AB78 hands its own events on: the
  // gun's handler (its vtable +272) with r3 = the gun, r4 = the event record {fraction 0, type 8, name}.
  uint32_t g_gun_event = 0;
  // Fri 27 Nov evening (log 086, 17:12:06: GUNS_SNIPE_RAISEFAST_RATTLE1 handed on twice in the same ms): a sniper
  // cue of ours is handed on once per moment, whichever way asks (the gun's two animation channels both held the raise
  // clip; the raise marker path could ask too). The same cue again within 300 ms is skipped.
  uint32_t g_snipe_dupes = 0;
  bool SniperAgain(const char *cue)
  {
    if (!std::strstr(cue, "_SNIPE_"))
      return false;
    struct Recent
    {
      const char *cue;
      std::chrono::steady_clock::time_point t;
    };
    static Recent recent[8] = {};
    const auto now = std::chrono::steady_clock::now();
    for (const Recent &r : recent)
      if (r.cue && std::strcmp(r.cue, cue) == 0 && now - r.t < std::chrono::milliseconds(300))
      {
        ++g_snipe_dupes;
        return true;
      }
    static uint32_t next = 0;
    recent[next++ % 8] = {cue, now};
    return false;
  }
  bool GunEvent(PPCContext &ctx, uint8_t *base, uint32_t gun, const char *cue)
  {
    if (SniperAgain(cue))
      return false;
    if (!Rd(base, gun, 0x40))
      return false;
    const uint32_t vtable = Load32(base, gun);
    if (vtable < 0x82000000u || vtable >= 0x83000000u || !Rd(base, vtable + 272, 4))
      return false;
    PPCFunc *fn = pdz::GuestFunction(Load32(base, vtable + 272), "a gun's event handler (vtable +272)");
    if (!g_gun_event)
      g_gun_event = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
    const uint32_t name = GuestName(base, cue);
    if (!fn || !g_gun_event || !name)
      return false;
    Store32(base, g_gun_event, 0);
    Store32(base, g_gun_event + 4, 8u << 16);
    Store32(base, g_gun_event + 8, name);
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = gun;
    frame.ctx.r4.u64 = g_gun_event;
    fn(frame.ctx, base);
    return true;
  }

  bool RareEvent(PPCContext &ctx, uint8_t *base, uint32_t owner, const char *cue)
  {
    if (SniperAgain(cue))
      return false;
    if (!g_event)
      g_event = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
    const uint32_t name = GuestName(base, cue);
    if (!g_event || !name || !Guest(owner))
      return false;
    Store32(base, g_event, 0);                    // fraction 0
    Store32(base, g_event + 4, 8u << 16);         // type 8 (u16 at +4), +6 0
    Store32(base, g_event + 8, name);             // the name
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = owner;
    frame.ctx.r4.u64 = g_event;
    __imp__sub_821EDD40(frame.ctx, base);
    return true;
  }

  // --- the held sounds of the animation moments (typing, valves) ---
  struct Held
  {
    uint32_t a = 0, entry = 0, owner = 0, sound = 0;
    const char *cue = nullptr, *what = nullptr;
    std::string name;
    std::chrono::steady_clock::time_point started{}, retry{};
    bool logged_start = false;
  };
  std::vector<Held> g_held;

  struct Rule
  {
    const char *part;
    const char *cue;
    bool held;   // held for as long as the slot plays (else one of Rare's events at the start)
    int family;  // 0 case, 1 valve, 2 typing, 3 door log
    const char *what;
  };
  // The hearing range each new cue gets (Rare's range picker has no rule of its own for them: its 50 m default),
  // from Rare's own figures (restored_voice_Wed18Nov.cpp): a lid or a valve wheel as Rare's "_DOOR_" rule (10 m);
  // typing and rolling as Rare's footsteps (12 m: a body's own movement); the hardpoint motor as the camera motor (5 m).
  float RangeM(int family) { return family == 2 || family == 5 ? 12.0f : 10.0f; }
  constexpr Rule kRules[] = {
      {"prop_container_WeaponsCaseLockbotAnim", "XACT_SOUNDBANK_STOCK_WEAPON_CHEST_OPEN", false, 0, "a weapon case opens"},
      {"prop_container_WeaponsCaseLockbotClose", "XACT_SOUNDBANK_STOCK_WEAPON_CHEST_CLOSE", false, 0, "a weapon case closes"},
      {"prop_electrical_Air_Pressure_Control_OpenValve", "XACT_SOUNDBANK_STOCK_VALVE_TURN", true, 1, "a valve turns"},
      {"prop_electrical_Waterwheel_Open", "XACT_SOUNDBANK_STOCK_VALVE_TURN", true, 1, "a wheel valve turns"},
      {"chars_interactions_Typing_", "XACT_SOUNDBANK_STOCK_TYPING_LP", true, 2, "a character types"},
      // Mon 30 Nov: the Subway mechanic at the lifter's keyboard: its own switch (family 5); his slot is found by WatchSlots
      {"interactions_autoloader_typeatconsole", "XACT_SOUNDBANK_STOCK_TYPING_LP", true, 5, "the Subway mechanic types"},
      {"prop_doors_LabDoor", nullptr, false, 3, "a lab door moves"},
  };
  bool FamilyOn(int f)
  {
    switch (f)
    {
    case 0: return REXCVAR_GET(pdz_snd_weapon_case);
    case 1: return REXCVAR_GET(pdz_snd_valve_turn);
    case 2: return REXCVAR_GET(pdz_snd_typing);
    case 3: return REXCVAR_GET(pdz_snd_door_log);
    case 5: return REXCVAR_GET(pdz_snd_mechanic_typing_Mon30Nov);
    default: return false;
    }
  }

  uint32_t g_lines = 0;
  std::chrono::steady_clock::time_point g_lines_reset{};
  bool LineOk()
  {
    const auto now = std::chrono::steady_clock::now();
    if (now - g_lines_reset > std::chrono::seconds(10))
      g_lines_reset = now, g_lines = 0;
    return g_lines++ < 40;
  }
  // Thu 26 Nov: the cylinders' lines have their own budget (the probe's lines used up the shared one).
  std::chrono::steady_clock::time_point g_roll_lines_reset{};
  uint32_t g_roll_lines = 0;
  bool RollOk()
  {
    const auto now = std::chrono::steady_clock::now();
    if (now - g_roll_lines_reset > std::chrono::seconds(10))
      g_roll_lines_reset = now, g_roll_lines = 0;
    return g_roll_lines++ < 40;
  }

  // --- the motors ---
  struct Motor
  {
    uint32_t turret = 0, sound = 0;
    float yaw = 0, pitch = 0;
    bool have = false;
    std::chrono::steady_clock::time_point last_turn{};
  };
  std::vector<Motor> g_motors;

  // --- the rolling cylinders ---
  struct Roller
  {
    uint32_t prop = 0, sound = 0;
    float at[3] = {0, 0, 0};
    std::chrono::steady_clock::time_point seen{}, last_roll{};
    bool have = false;
  };
  std::vector<Roller> g_rollers;
  uint64_t g_level = ~0ull;

  // --- gun animation events (the gun animation player: its events go 821F3240 -> 824FBAB0, owner = player +0) ---
  // The animation an event record belongs to: the "aid_r1anim_" name its record starts with (scanned back from the
  // event, at most 0x180 bytes, 4-aligned; cached per record).
  std::unordered_map<uint32_t, std::string> g_event_anim;
  const std::string &AnimOfEvent(const uint8_t *base, uint32_t ev)
  {
    auto it = g_event_anim.find(ev);
    if (it != g_event_anim.end())
      return it->second;
    if (g_event_anim.size() > 4096)
      g_event_anim.clear();
    std::string name;
    if (Rd(base, ev - 0x180, 0x180))
      for (uint32_t p = ev - 12; p > ev - 0x180; p -= 4)
        if (std::memcmp(base + p, "aid_r1anim_", 11) == 0)
        {
          name.assign(reinterpret_cast<const char *>(base + p), strnlen(reinterpret_cast<const char *>(base + p), size_t(ev - p)));
          break;
        }
    return g_event_anim.emplace(ev, name).first->second;
  }
  struct Pending
  {
    uint32_t owner = 0;
    const char *cue = nullptr;
    std::chrono::steady_clock::time_point due{};
    uint32_t gun_vtable = 0; // Fri 27 Nov: != 0 = a first-person gun's event (GunEvent; the gun must still have it)
  };
  std::vector<Pending> g_pending;
  uint32_t g_swap = 0; // our copy of the frag underarm event
  uint32_t g_gun_owner = 0; // Thu 26 Nov night: the owner Rare's dispatcher got for a first-person gun's sound event
  uint32_t g_ga_lines = 0;  // pdz_snd_gun_anim_log's line budget

  // --- the probe ---
  struct ProbeWatch
  {
    uint32_t a = 0, entry = 0;
    std::string name;
    std::chrono::steady_clock::time_point until{}, next{};
  };
  std::vector<ProbeWatch> g_probe;
  uint32_t g_probe_lines = 0;
} // namespace

namespace pdz::animsnd
{
  // From counter_op_jetpack.cpp's hooks of 821EB0A0 / 821EB1E8, after Rare's call, for a new slot.
  void SlotStart(PPCContext &ctx, uint8_t *base, uint32_t a, uint32_t entry, uint32_t lr)
  {
    const bool probe = REXCVAR_GET(pdz_snd_anim_probe);
    if (!probe && !On() && !REXCVAR_GET(pdz_snd_door_log))
      return;
    std::string n = EntryName(base, entry);
    // Mon 30 Nov (log 129: River's gate valve silent): the valve rules also match a name of any case and any
    // alignment. River's package names the valve's animation 'prop_electrical_waterwheel_open' as well as
    // '..._Waterwheel_Open', and the old match was case-sensitive and read only 4-byte-aligned names (the census never
    // saw STOCK_VALVE_TURN on River). The other rules are as before.
    t_any_alignment = true;
    const std::string any = EntryName(base, entry);
    t_any_alignment = false;
    if (n.empty() && any.empty())
      return;
    const auto lower = [](std::string s) {
      for (char &ch : s)
        ch = char(std::tolower(static_cast<unsigned char>(ch)));
      return s;
    };
    const std::string any_lower = lower(any);
    const Rule *rule = nullptr;
    for (const Rule &r : kRules)
      if ((!n.empty() && Has(n, r.part)) || (r.family == 1 && Has(any_lower, lower(r.part).c_str())))
        rule = &r;
    if (n.empty())
      n = any;
    if (probe && g_probe_lines < 600 &&
        (rule || Has(n, "prop_") || Has(n, "Typing") || Has(n, "hardpoint") || Has(n, "valve") || Has(n, "Valve")))
    {
      ++g_probe_lines;
      const uint32_t o = a;
      std::string words;
      for (uint32_t i = 0; i < 12; ++i)
        words += fmt::format(" {:08X}", R32(base, a + 4 * i));
      const uint32_t set = R32(base, a + 4);
      REXLOG_INFO("pdz_snd_probe: A {:08X} words:{}; [A+4] words: {:08X} {:08X} {:08X} {:08X} {:08X} {:08X}; entry {:08X} [entry] {:08X}",
                  a, words, R32(base, set), R32(base, set + 4), R32(base, set + 8), R32(base, set + 12), R32(base, set + 16),
                  R32(base, set + 20), entry, R32(base, entry));
      REXLOG_INFO("pdz_snd_probe: slot start {} on A {:08X}, owner {:08X} ({}) at ({:.0f} {:.0f} {:.0f}), from {:08X}", n, a, o,
                  o ? ModelOf(base, o) : "?", o ? LoadF(base, o + 48) : 0.0f, o ? LoadF(base, o + 52) : 0.0f,
                  o ? LoadF(base, o + 56) : 0.0f, lr);
      if (g_probe.size() < 32)
        g_probe.push_back({a, entry, n, std::chrono::steady_clock::now() + std::chrono::seconds(4), {}});
    }
    if (!rule || !FamilyOn(rule->family) || (rule->family != 3 && !On()))
      return;
    // r3 of the slot start is the animated object itself (its first word its class's vtable: 820C45A0 a guard,
    // 820C9E98 a spiderbot, 820CA100 a prop; logs s3b), its animation object at +72.
    const uint32_t owner = Rd(base, a, 0x60) && Load32(base, a) >= 0x82000000u && Load32(base, a) < 0x83000000u ? a : OwnerOf(base, a);
    if (!owner)
    {
      if (Log() && LineOk())
        REXLOG_INFO("pdz_snd_wed25: {} ({}): its owner is not in the world list; nothing played", rule->what, n);
      return;
    }
    float at[3];
    Pos(base, owner, at);
    if (rule->family == 3)
    {
      const std::string model = ModelOf(base, owner);
      if (Has(model, "lv13slidingdoor"))
        REXLOG_INFO("pdz_snd_door: lv13 door at ({:.0f} {:.0f} {:.0f}) starts {} (its animation's own event: STOCK_LABDOOR_{}); "
                    "Jo {:.1f} m away",
                    at[0], at[1], at[2], n.substr(n.rfind('_') + 1), Has(n, "Close") ? "CLOSE" : "OPEN", JoDist(base, at));
      return;
    }
    if (!rule->held)
    {
      pdz::snd::NextRangeM(RangeM(rule->family));
      const bool ok = RareEvent(ctx, base, owner, rule->cue);
      pdz::snd::NextRangeM(0.0f);
      if (Log() && LineOk())
        REXLOG_INFO("pdz_snd_wed25: {} at ({:.0f} {:.0f} {:.0f}), Jo {:.1f} m away: {} {} through Rare's animation event "
                    "dispatcher",
                    rule->what, at[0], at[1], at[2], JoDist(base, at), rule->cue + 15, ok ? "asked" : "NOT asked");
      return;
    }
    for (const Held &h : g_held)
      if (h.owner == owner && h.cue == rule->cue)
        return; // already held for this object (a slot change within the same moment)
    pdz::snd::Result why{};
    pdz::snd::NextRangeM(RangeM(rule->family));
    const uint32_t sound = pdz::snd::Start(ctx, base, rule->cue, at, -1.0f, why, 12);
    pdz::snd::NextRangeM(0.0f);
    if (Log() && LineOk())
      REXLOG_INFO("pdz_snd_wed25: {} ({}) at ({:.0f} {:.0f} {:.0f}), Jo {:.1f} m away: {} {}", rule->what, n.substr(n.rfind("anim_") + 5),
                  at[0], at[1], at[2], JoDist(base, at), rule->cue + 15, sound ? "started (held while it plays)" : pdz::snd::Text(why));
    // Kept while the slot plays even when Rare refused the start (out of range: Jo far away): retried every 0.5 s.
    if (g_held.size() < 48)
      g_held.push_back({a, entry, owner, sound, rule->cue, rule->what, n, std::chrono::steady_clock::now(),
                        std::chrono::steady_clock::now() + std::chrono::milliseconds(500), sound != 0});
  }

  // Mon 30 Nov: a character whose animation slots are watched each frame (convos_Sun29Nov.cpp's Subway level script
  // update: the mechanic). A slot whose animation one of the held rules names, not fading out, is handed to SlotStart
  // as if its start had been seen; from then on Tick keeps and ends the sound exactly as for the scientists.
  void WatchSlots(PPCContext &ctx, uint8_t *base, uint32_t owner)
  {
    if (!On() || !REXCVAR_GET(pdz_snd_mechanic_typing_Mon30Nov) || !Rd(base, owner, 0x60))
      return;
    const uint32_t set = R32(base, R32(base, owner + 72) + 4);
    if (!Rd(base, set, 48))
      return;
    const uint32_t arr = Load32(base, set + 12), head = Load32(base, set + 20);
    int32_t idx = head >= arr ? int32_t((head - arr) >> 3) : -1;
    static std::string s_seen;
    std::string names;
    for (int n = 0; idx >= 0 && idx < 256 && n < 24; ++n)
    {
      const uint32_t node = arr + uint32_t(idx) * 8;
      if (!Rd(base, node, 8))
        break;
      const uint32_t slot = Load32(base, node + 4);
      idx = int16_t((uint16_t(base[node + 2]) << 8) | base[node + 3]);
      if (!Rd(base, slot, 0x140))
        continue;
      const uint32_t entry = Load32(base, slot + 244);
      t_any_alignment = true;
      const std::string name = EntryName(base, entry);
      t_any_alignment = false;
      if (REXCVAR_GET(pdz_snd_anim_probe))
        names += " " + name;
      if (Load32(base, slot + 284) == 3 || !Has(name, "autoloader_typeatconsole"))
        continue;
      bool held = false;
      for (const Held &h : g_held)
        held = held || (h.owner == owner && h.entry == entry);
      if (!held)
      {
        REXLOG_INFO("pdz_snd_wed25: the Subway mechanic {:08X}: his typing animation ({}) is playing (seen in his slots): "
                    "STOCK_TYPING_LP asked (pdz_snd_mechanic_typing_Mon30Nov)",
                    owner, name);
        t_any_alignment = true;
        SlotStart(ctx, base, owner, entry, 0);
        t_any_alignment = false;
      }
    }
    if (REXCVAR_GET(pdz_snd_anim_probe) && names != s_seen)
    {
      s_seen = names;
      REXLOG_INFO("pdz_snd_probe: the Subway mechanic {:08X}: slots now:{}", owner, names);
    }
  }

  // The hardpoint turret's update (bot_turrets.cpp's hook of 8258CEA0, after Rare's).
  void Hardpoint(PPCContext &ctx, uint8_t *base, uint32_t turret)
  {
    if (!Rd(base, turret, 0x600))
      return;
    const uint32_t gunner = Load32(base, turret + 1476);
    const bool on = On() && REXCVAR_GET(pdz_snd_hardpoint_motor);
    Motor *m = nullptr;
    for (Motor &x : g_motors)
      if (x.turret == turret)
        m = &x;
    // The turret's own aim (yaw +928, pitch +924: what the mouse steering writes, mouse_look's turret path), with a
    // gunner on it (+1476): a bot gunner turns it too.
    if (!on || !Guest(gunner))
    {
      if (m)
      {
        pdz::snd::Stop(ctx, base, m->sound);
        m->have = false;
      }
      return;
    }
    if (!m)
    {
      if (g_motors.size() >= 16)
        g_motors.erase(g_motors.begin());
      g_motors.push_back({turret});
      m = &g_motors.back();
    }
    const float yaw = LoadF(base, turret + 928), pitch = LoadF(base, turret + 924);
    const auto now = std::chrono::steady_clock::now();
    const float turn = m->have ? std::fabs(yaw - m->yaw) + std::fabs(pitch - m->pitch) : 0.0f;
    m->yaw = yaw, m->pitch = pitch, m->have = true;
    float at[3];
    Pos(base, turret, at);
    if (turn > float(REXCVAR_GET(pdz_snd_motor_turn_min)) && turn < 3.0f)
    {
      m->last_turn = now;
      if (!m->sound)
      {
        pdz::snd::Result why{};
        pdz::snd::NextRangeM(5.0f);
        m->sound = pdz::snd::Start(ctx, base, "XACT_SOUNDBANK_STOCK_HARDPOINT_MOTOR", at, -1.0f, why, 12);
        pdz::snd::NextRangeM(0.0f);
        if (Log() && LineOk())
          REXLOG_INFO("pdz_snd_wed25: hardpoint {:08X} at ({:.0f} {:.0f} {:.0f}) turns (view moved {:.4f} this frame): "
                      "STOCK_HARDPOINT_MOTOR {} (gunner {:08X})",
                      turret, at[0], at[1], at[2], turn, m->sound ? "started" : pdz::snd::Text(why), gunner);
      }
    }
    else if (m->sound && now - m->last_turn > std::chrono::milliseconds(150))
    {
      pdz::snd::Stop(ctx, base, m->sound);
      if (Log() && LineOk())
        REXLOG_INFO("pdz_snd_wed25: hardpoint {:08X} stops turning: STOCK_HARDPOINT_MOTOR stopped", turret);
    }
  }

  // Fri 27 Nov: the gas cylinder search, a few objects a frame (see Tick).
  constexpr int kScanPerFrame = 16;
  struct Scan
  {
    uint32_t node = 0, steps = 0, objects = 0, cylinders = 0;
  };
  Scan g_scan;
  std::unordered_map<uint32_t, uint32_t> g_scan_seen; // object -> the setup it had when it was found not a cylinder
  // (Sun 20 Dec, B8; the owner's log 129 and 20 Dec: the River and Rooftops valves silent) These valves are doors of Rare's class 11 ("Use" opens
  // them), and their turn (prop_electrical_Waterwheel_Open) is in their slot from the level's load, standing still at 0; a press makes its
  // time run, so no slot ever starts. Each such valve is found once and its own animation's time watched: the sound plays while it moves.
  struct Wheel
  {
    uint32_t prop = 0, sound = 0;
    float t = -1.0f;
    std::chrono::steady_clock::time_point moved{}, retry{};
    bool turning = false;
  };
  std::vector<Wheel> g_wheels;
  std::string SlotNames(const uint8_t *base, uint32_t owner);

  void ScanStep(const uint8_t *base)
  {
    const uint32_t world = R32(base, kGame + 24);
    if (!Rd(base, world + kWorldFirst, 8))
    {
      g_scan = {};
      return;
    }
    const uint32_t end = Load32(base, world + kWorldEnd);
    bool restarted = false;
    for (int k = 0; k < kScanPerFrame; ++k)
    {
      if (!g_scan.node || g_scan.node == end || !Rd(base, g_scan.node, 16) || g_scan.steps >= 16384)
      {
        // A pass ended (or its node went away): the next starts at the head, at most once a frame.
        if (restarted)
          break;
        restarted = true;
        if (g_scan.steps && REXCVAR_GET(pdz_snd_roll_log))
        {
          static uint64_t s_last = ~0ull;
          const uint64_t key = (uint64_t(g_scan.cylinders) << 40) ^ (uint64_t(g_rollers.size()) << 20) ^ g_scan.objects;
          if (key != s_last && RollOk())
          {
            s_last = key;
            REXLOG_INFO("pdz_snd_roll: scan pass: {} objects walked ({} a frame), {} gas cylinders; {} watched", g_scan.objects,
                        kScanPerFrame, g_scan.cylinders, g_rollers.size());
          }
        }
        g_scan = {};
        g_scan.node = Load32(base, world + kWorldFirst);
        if (g_scan.node == end || !Rd(base, g_scan.node, 16))
        {
          g_scan.node = 0;
          break;
        }
      }
      const uint32_t o = Load32(base, g_scan.node + 4);
      g_scan.node = Load32(base, g_scan.node + 12);
      ++g_scan.steps;
      if (!Rd(base, o, 0x60))
        continue;
      ++g_scan.objects;
      bool watched = false;
      for (const Roller &r : g_rollers)
        watched |= r.prop == o;
      if (watched)
      {
        ++g_scan.cylinders;
        continue;
      }
      const uint32_t setup = Load32(base, o + 84);
      if (auto it = g_scan_seen.find(o); it != g_scan_seen.end() && it->second == setup)
        continue;
      const std::string m = ModelOf(base, o);
      if (Load32(base, o + 12) == 11 && g_wheels.size() < 16 && (Has(m, "water_level_controller") || Has(m, "valve") || Has(m, "waterwheel")))
      {
        bool known = false;
        for (const Wheel &w : g_wheels)
          known |= w.prop == o;
        if (!known)
        {
          g_wheels.push_back({o});
          REXLOG_INFO("pdz_snd_valve: wheel valve {:08X} '{}' at ({:.0f} {:.0f} {:.0f}) is watched; its animation:{}", o, m, LoadF(base, o + 48), LoadF(base, o + 52),
                      LoadF(base, o + 56), SlotNames(base, o));
        }
      }
      if (REXCVAR_GET(pdz_snd_anim_probe))
      {
        static std::unordered_map<std::string, int> s_models;
        if ((Has(m, "cylind") || Has(m, "gas") || Has(m, "oxygen") || Has(m, "bottle")) && s_models[m]++ < 2 && LineOk())
          REXLOG_INFO("pdz_snd_probe: world object {:08X} (vtable {:08X}) model {} at ({:.0f} {:.0f} {:.0f})", o, Load32(base, o), m,
                      LoadF(base, o + 48), LoadF(base, o + 52), LoadF(base, o + 56));
      }
      if (g_rollers.size() < 64 && Has(m, "container_gas_cylinder"))
      {
        ++g_scan.cylinders;
        g_rollers.push_back({o});
        if (Log() && RollOk())
          REXLOG_INFO("pdz_snd_wed25: gas cylinder {:08X} (vtable {:08X}) at ({:.0f} {:.0f} {:.0f}) watched for rolling", o,
                      Load32(base, o), LoadF(base, o + 48), LoadF(base, o + 52), LoadF(base, o + 56));
        continue;
      }
      if (g_scan_seen.size() > 32768)
        g_scan_seen.clear();
      g_scan_seen[o] = setup;
    }
  }

  // (Sun 20 Dec, B8) the animations in an object's slots now
  std::string SlotNames(const uint8_t *base, uint32_t owner)
  {
    const uint32_t set = R32(base, R32(base, owner + 72) + 4);
    if (!Rd(base, set, 48))
    {
      return {};
    }
    const uint32_t arr = Load32(base, set + 12), head = Load32(base, set + 20);
    int32_t idx = head >= arr ? int32_t((head - arr) >> 3) : -1;
    std::string names;
    t_any_alignment = true;
    for (int n = 0; idx >= 0 && idx < 256 && n < 24; ++n)
    {
      const uint32_t node = arr + uint32_t(idx) * 8;
      if (!Rd(base, node, 8))
        break;
      const uint32_t slot = Load32(base, node + 4);
      idx = int16_t((uint16_t(base[node + 2]) << 8) | base[node + 3]);
      if (Rd(base, slot, 0x140))
        names += " [" + EntryName(base, Load32(base, slot + 244)) + "]";
    }
    t_any_alignment = false;
    return names;
  }
  void PropsNear(uint8_t *base)
  {
    static int s_was = 0;
    static std::vector<std::pair<uint32_t, std::string>> s_watch;
    const int want = REXCVAR_GET(pdz_test_props_near_Sun20Dec);
    if (want != s_was)
    {
      s_was = want;
      s_watch.clear();
      if (want != 0)
        ForWorld(base, 16384, [&](uint32_t o) {
          float at[3];
          Pos(base, o, at);
          const float d = JoDist(base, at);
          const std::string model = ModelOf(base, o);
          if (want > 0 ? d <= float(want) : want < -1 ? Load32(base, o + 12) == 11 : Has(model, "valve") || Has(model, "wheel") || Has(model, "water_level"))
          {
            const std::string slots = SlotNames(base, o);
            REXLOG_INFO("pdz_test_props: {:08X} class {} model '{}' at ({:.0f} {:.0f} {:.0f}), {:.1f} m; animations:{}", o, Load32(base, o + 12), model, at[0], at[1],
                        at[2], d, slots.empty() ? " none" : slots);
            if (d <= 6.0f)
              s_watch.push_back({o, slots});
          }
          return true;
        });
    }
    if (want == 999) // Jo's place, 10 times a second
    {
      static std::chrono::steady_clock::time_point s_next{};
      const uint32_t jo = R32(base, kPlayerOne);
      if (std::chrono::steady_clock::now() >= s_next && Rd(base, jo, 0x2000))
      {
        s_next = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
        REXLOG_INFO("pdz_test_props: Jo at ({:.0f} {:.0f} {:.0f}), roll timer {:.2f}, stance {:.0f}, cover {}, height {:.1f}", LoadF(base, jo + 48), LoadF(base, jo + 52), LoadF(base, jo + 56),
                    LoadF(base, jo + 0xF14), LoadF(base, jo + 0x1684), Load32(base, jo + 0x1CA4), LoadF(base, jo + 0x1678));
      }
      return;
    }
    // a class 11 object within 6 m: every word of it, its slot and its sampler that changes, at most 4 lines each
    struct Words
    {
      uint32_t at = 0;
      std::vector<uint32_t> was;
      std::vector<int> lines;
    };
    static std::unordered_map<uint64_t, Words> s_words;
    if (s_watch.empty())
      s_words.clear();
    for (auto &w : s_watch)
    {
      if (!Rd(base, w.first, 0x400) || Load32(base, w.first + 12) != 11)
        continue;
      const uint32_t ao = R32(base, w.first + 72), set = R32(base, ao + 4);
      const uint32_t node = Rd(base, set, 48) ? Load32(base, set + 20) : 0, slot = Rd(base, node, 8) ? Load32(base, node + 4) : 0;
      const uint32_t parts[5] = {w.first, ao, set, slot, Rd(base, slot, 0x140) ? Load32(base, slot + 16) : 0};
      static const char *const kPart[5] = {"object", "anim object", "slot set", "slot", "sampler"};
      static const uint32_t kSize[5] = {0x500, 0x100, 0x80, 0x140, 0x140};
      for (int p = 0; p < 5; ++p)
      {
        if (!Rd(base, parts[p], kSize[p]))
          continue;
        Words &k = s_words[(uint64_t(w.first) << 3) | uint64_t(p)];
        const size_t n = kSize[p] / 4;
        const bool fresh = k.at != parts[p] || k.was.size() != n;
        if (fresh)
          k.at = parts[p], k.was.assign(n, 0), k.lines.assign(n, 0);
        for (size_t i = 0; i < n; ++i)
        {
          const uint32_t v = Load32(base, parts[p] + uint32_t(i) * 4);
          if (!fresh && v != k.was[i] && k.lines[i] < 4)
          {
            ++k.lines[i];
            REXLOG_INFO("pdz_test_props: {:08X} {} +{:#x}: {:08X} ({:.4f}) -> {:08X} ({:.4f})", w.first, kPart[p], i * 4, k.was[i], std::bit_cast<float>(k.was[i]), v,
                        std::bit_cast<float>(v));
          }
          k.was[i] = v;
        }
      }
    }
    for (auto &w : s_watch)
    {
      const std::string slots = Rd(base, w.first, 0x60) ? SlotNames(base, w.first) : std::string();
      if (slots != w.second)
      {
        REXLOG_INFO("pdz_test_props: {:08X} model '{}': its animations are now:{}", w.first, ModelOf(base, w.first), slots.empty() ? " none" : slots);
        w.second = slots;
      }
    }
  }

  void Tick(PPCContext &ctx, uint8_t *base)
  {
    PropsNear(base);
    const auto now = std::chrono::steady_clock::now();
    // A new level: everything of the old one is forgotten (the kept sounds were stopped by restored_voice's level end).
    {
      const uint32_t session = R32(base, kGame);
      const uint64_t level = (uint64_t(session) << 8) | (Rd(base, session, 28) ? base[session + 25] : 0xFFu);
      if (level != g_level)
      {
        g_level = level;
        for (Held &h : g_held)
          pdz::snd::Stop(ctx, base, h.sound);
        g_held.clear();
        for (Motor &m : g_motors)
          pdz::snd::Stop(ctx, base, m.sound);
        g_motors.clear();
        for (Roller &r : g_rollers)
          pdz::snd::Stop(ctx, base, r.sound);
        g_rollers.clear();
        for (Wheel &w : g_wheels)
          pdz::snd::Stop(ctx, base, w.sound);
        g_wheels.clear();
        g_scan = {};
        g_scan_seen.clear();
      }
    }
    for (Wheel &w : g_wheels)
    {
      if (!Rd(base, w.prop, 0x60))
        continue;
      const uint32_t set = R32(base, R32(base, w.prop + 72) + 4);
      const uint32_t arr = Rd(base, set, 48) ? Load32(base, set + 12) : 0, node = arr ? Load32(base, set + 20) : 0;
      const uint32_t slot = node >= arr && Rd(base, node, 8) ? Load32(base, node + 4) : 0;
      const float t = Rd(base, slot, 0x140) ? LoadF(base, slot + 0xA4) : -1.0f; // the slot's own time, 0..1 (River: 1.33 s)
      if (w.t >= 0.0f && t >= 0.0f && std::fabs(t - w.t) > 1e-6f)
        w.moved = now;
      w.t = t;
      bool held = false; // (the older rule, a slot that starts, has it already)
      for (const Held &h : g_held)
        held |= h.owner == w.prop;
      const bool turning = !held && On() && REXCVAR_GET(pdz_snd_valve_turn) && REXCVAR_GET(pdz_snd_valve_own_turn_Sun20Dec) && now - w.moved < std::chrono::milliseconds(100);
      if (turning && (!w.sound || !pdz::snd::Alive(base, w.sound)) && now >= w.retry)
      {
        w.retry = now + std::chrono::milliseconds(500);
        pdz::snd::Stop(ctx, base, w.sound);
        float at[3];
        Pos(base, w.prop, at);
        pdz::snd::Result why{};
        pdz::snd::NextRangeM(10.0f); // (Rare's "_DOOR_" rule, as the other valve rules)
        w.sound = pdz::snd::Start(ctx, base, "XACT_SOUNDBANK_STOCK_VALVE_TURN", at, -1.0f, why, 12);
        pdz::snd::NextRangeM(0.0f);
        if (!w.turning)
          REXLOG_INFO("pdz_snd_valve: the valve {:08X} at ({:.0f} {:.0f} {:.0f}) starts to turn, Jo {:.1f} m away: STOCK_VALVE_TURN {}", w.prop, at[0], at[1], at[2],
                      JoDist(base, at), w.sound ? "started" : pdz::snd::Text(why));
      }
      if (!turning && w.turning)
      {
        pdz::snd::Stop(ctx, base, w.sound);
        w.sound = 0;
        REXLOG_INFO("pdz_snd_valve: the valve {:08X} has stopped turning (at {:.3f} of its turn): the sound stops", w.prop, t);
      }
      w.turning = turning;
    }
    // The held animation sounds: stopped when the slot ends, changes or fades out; they follow their object.
    for (size_t i = 0; i < g_held.size();)
    {
      Held &h = g_held[i];
      const uint32_t slot = SlotOf(base, h.a, h.entry, h.name);
      const bool off = (Has(h.name, "autoloader_typeatconsole") ? !REXCVAR_GET(pdz_snd_mechanic_typing_Mon30Nov)
                        : h.cue && Has(h.cue, "TYPING")             ? !REXCVAR_GET(pdz_snd_typing)
                                                                    : !REXCVAR_GET(pdz_snd_valve_turn)) ||
                       !On();
      if (slot && !off && Load32(base, slot + 284) != 3 && (!h.sound || !pdz::snd::Alive(base, h.sound)))
      {
        // Not playing (refused for range, or a take that ended): asked again while the moment lasts.
        if (now >= h.retry)
        {
          h.retry = now + std::chrono::milliseconds(500);
          pdz::snd::Stop(ctx, base, h.sound);
          float at[3];
          Pos(base, h.owner, at);
          pdz::snd::Result why{};
          pdz::snd::NextRangeM(Has(h.cue, "TYPING") ? 12.0f : 10.0f);
          h.sound = pdz::snd::Start(ctx, base, h.cue, at, -1.0f, why, 12);
          pdz::snd::NextRangeM(0.0f);
          if (h.sound && !h.logged_start && Log() && LineOk())
          {
            h.logged_start = true;
            REXLOG_INFO("pdz_snd_wed25: {} at ({:.0f} {:.0f} {:.0f}), Jo {:.1f} m away: {} started (asked again while it lasts)",
                        h.what, at[0], at[1], at[2], JoDist(base, at), h.cue + 15);
          }
        }
        ++i;
        continue;
      }
      if (!slot || Load32(base, slot + 284) == 3 || off)
      {
        const bool ended = !pdz::snd::Alive(base, h.sound);
        pdz::snd::Stop(ctx, base, h.sound);
        if (Log() && LineOk())
          REXLOG_INFO("pdz_snd_wed25: {} stops after {:.1f} s: {} {}", h.what,
                      std::chrono::duration<float>(now - h.started).count(), h.cue + 15,
                      ended ? "ended by itself" : !slot ? "stopped (its animation ended)" : off ? "stopped (switched off)" : "stopped (its animation fades out)");
        g_held.erase(g_held.begin() + long(i));
        continue;
      }
      if (Rd(base, h.owner, 64) && Rd(base, h.sound, 32))
        for (int k = 0; k < 3; ++k)
          Store32(base, h.sound + kSoundPos + 4 * k, Load32(base, h.owner + 48 + 4 * k));
      ++i;
    }
    // The rolling gas cylinders.
    if (On() && REXCVAR_GET(pdz_snd_gas_cylinder_roll))
    {
      // Fri 27 Nov: the search walks kScanPerFrame objects of Rare's world list a frame from where it stopped (a pass
      // of ~810 objects takes about 50 frames), and each object's answer is kept by its setup (+84), so an object is
      // only read again when it is new or its setup changed. It used to walk the whole list (with two more walks for
      // the log) every 2 s: a long frame every 2 s (play log 085, Trinity Escape).
      ScanStep(base);
      const float min = float(REXCVAR_GET(pdz_snd_roll_min_speed));
      for (Roller &r : g_rollers)
      {
        if (!Rd(base, r.prop, 64))
          continue;
        float at[3];
        Pos(base, r.prop, at);
        if (r.have)
        {
          const float dt = std::chrono::duration<float>(now - r.seen).count();
          if (dt > 0.0f && dt < 0.5f)
          {
            const float h = std::sqrt((at[0] - r.at[0]) * (at[0] - r.at[0]) + (at[2] - r.at[2]) * (at[2] - r.at[2])) / dt;
            const float v = std::fabs(at[1] - r.at[1]) / dt;
            if ((REXCVAR_GET(pdz_snd_anim_probe) || REXCVAR_GET(pdz_snd_roll_log)) && (h > 5.0f || v > 5.0f) && RollOk())
              REXLOG_INFO("pdz_snd_roll: gas cylinder {:08X} at ({:.0f} {:.0f} {:.0f}) moves: {:.0f} cm/s along, {:.0f} cm/s up / "
                          "down (dt {:.4f} s){}",
                          r.prop, at[0], at[1], at[2], h, v, dt, r.sound ? ", its roll sound on" : "");
            if (h > min && h < 3000.0f && v < 0.5f * h + 30.0f)
            {
              r.last_roll = now;
              if (!r.sound)
              {
                pdz::snd::Result why{};
                pdz::snd::NextRangeM(12.0f);
                r.sound = pdz::snd::Start(ctx, base, "XACT_SOUNDBANK_STOCK_GAS_CYLINDER_ROLL", at, -1.0f, why, 12);
                pdz::snd::NextRangeM(0.0f);
                if (Log() && RollOk())
                  REXLOG_INFO("pdz_snd_wed25: gas cylinder {:08X} at ({:.0f} {:.0f} {:.0f}) rolls at {:.0f} cm/s, Jo {:.1f} m "
                              "away: STOCK_GAS_CYLINDER_ROLL {}",
                              r.prop, at[0], at[1], at[2], h, JoDist(base, at), r.sound ? "started" : pdz::snd::Text(why));
              }
            }
          }
        }
        std::memcpy(r.at, at, sizeof at);
        r.seen = now, r.have = true;
        if (r.sound)
        {
          if (now - r.last_roll > std::chrono::milliseconds(300) || !pdz::snd::Alive(base, r.sound))
          {
            pdz::snd::Stop(ctx, base, r.sound);
            if (Log() && RollOk())
              REXLOG_INFO("pdz_snd_wed25: gas cylinder {:08X} stops rolling: STOCK_GAS_CYLINDER_ROLL stopped", r.prop);
          }
          else if (Rd(base, r.sound, 32))
            for (int k = 0; k < 3; ++k)
              Store32(base, r.sound + kSoundPos + 4 * k, std::bit_cast<uint32_t>(at[k]));
        }
      }
    }
    else
      for (Roller &r : g_rollers)
        pdz::snd::Stop(ctx, base, r.sound);
    // Our gun events due now (the sniper raise's second rattle).
    for (size_t i = 0; i < g_pending.size();)
    {
      if (now < g_pending[i].due)
      {
        ++i;
        continue;
      }
      if (g_pending[i].gun_vtable)
      {
        if (Rd(base, g_pending[i].owner, 16) && Load32(base, g_pending[i].owner) == g_pending[i].gun_vtable)
          GunEvent(ctx, base, g_pending[i].owner, g_pending[i].cue);
      }
      else if (Rd(base, g_pending[i].owner, 16))
        RareEvent(ctx, base, g_pending[i].owner, g_pending[i].cue);
      g_pending.erase(g_pending.begin() + long(i));
    }
    // The probe's watched slots.
    for (size_t i = 0; i < g_probe.size();)
    {
      ProbeWatch &w = g_probe[i];
      if (now > w.until)
      {
        g_probe.erase(g_probe.begin() + long(i));
        continue;
      }
      if (now >= w.next)
      {
        w.next = now + std::chrono::milliseconds(100);
        const uint32_t slot = SlotOf(base, w.a, w.entry, w.name);
        const uint32_t sampler = slot ? R32(base, slot + 16) : 0;
        REXLOG_INFO("pdz_snd_probe: {} on A {:08X}: slot {:08X} t {:.3f} fade state {}", w.name, w.a, slot,
                    Rd(base, sampler, 0xB8) ? LoadF(base, sampler + 164) : -1.0f, slot ? Load32(base, slot + 284) : 0u);
      }
      ++i;
    }
  }

  // bymodel_sounds_Wed18Nov.cpp's door name hook, for the lv13 sliding doors (pdz_snd_door_log).
  void DoorAsk(const uint8_t *base, uint32_t door, const char *moment, const char *asked, const char *played)
  {
    if (!REXCVAR_GET(pdz_snd_door_log) || !Rd(base, door, 64))
      return;
    float at[3];
    Pos(base, door, at);
    REXLOG_INFO("pdz_snd_door: lv13 door at ({:.0f} {:.0f} {:.0f}), {}: its door slot asks {} -> {}; Jo {:.1f} m away", at[0], at[1],
                at[2], moment, asked, played, JoDist(base, at));
  }
} // namespace pdz::animsnd

bool PdzBrothersWatchThrow(const uint8_t *base); // boss_taunts_Sun29Nov.cpp
void PdzBrothersThrowAnim(const uint8_t *base, uint32_t owner, uint32_t owner2, const char *anim);
namespace pdz::animsnd
{
  // From counter_op_jetpack.cpp's hook of the dispatcher 821EDD40, before Rare's call: the event to hand on (ours for
  // the frag grenade's underarm throw).
  uint32_t EventSwap(PPCContext &ctx, uint8_t *base, uint32_t owner, uint32_t ev)
  {
    (void)ctx;
    // Night of Sun 29 Nov: a Brother's flashbang throw animation raises an event (only looked at while the Brothers'
    // fight runs and a twin holds a flashbang): his recorded line follows a real throw (boss_taunts_Sun29Nov.cpp).
    if (PdzBrothersWatchThrow(base) && Rd(base, ev, 12))
    {
      const std::string anim = AnimOfEvent(base, ev);
      if (Has(anim, "flashbang") && Has(anim, "throw"))
        PdzBrothersThrowAnim(base, owner, OwnerOf(base, owner), anim.c_str());
    }
    // Thu 26 Nov night (pdz_snd_door_log): every sound event Rare's dispatcher gets for a Bridge blast door, so a hand
    // test shows whether gates 2 / 3 hand theirs on at all (with pdz_snd_heard_cues STOCK_LABDOOR_: what became of it)
    if (REXCVAR_GET(pdz_snd_door_log) && Rd(base, ev, 12) && (Load32(base, ev + 4) >> 16) == 8 && Rd(base, owner, 0x60) &&
        Has(ModelOf(base, (Load32(base, owner) >= 0x82000000u && Load32(base, owner) < 0x83000000u) ? owner : (owner = OwnerOf(base, owner))),
            "lv13slidingdoor"))
    {
      const uint32_t nm = Load32(base, ev + 8);
      float at[3];
      Pos(base, owner, at);
      REXLOG_INFO("pdz_snd_door: lv13 door {:08X} at ({:.0f} {:.0f} {:.0f}): its animation hands Rare's dispatcher the sound event {} "
                  "(at {:.3f} of '{}'); Jo {:.1f} m away",
                  owner, at[0], at[1], at[2],
                  Rd(base, nm, 8) ? std::string(reinterpret_cast<const char *>(base + nm), strnlen(reinterpret_cast<const char *>(base + nm), 64)) : "?",
                  LoadF(base, ev), AnimOfEvent(base, ev), JoDist(base, at));
    }
    if (Rd(base, ev, 12) && (Load32(base, ev + 4) >> 16) == 8 && Guest(owner) && AnimOfEvent(base, ev).rfind("aid_r1anim_guns_", 0) == 0)
    {
      if (owner != g_gun_owner && REXCVAR_GET(pdz_snd_gun_anim_log) && g_ga_lines < 4000)
      {
        ++g_ga_lines;
        REXLOG_INFO("pdz_snd_gun_anim: Rare's dispatcher gets the gun's sound events for owner {:08X} (vtable {:08X}) ('{}')", owner,
                    R32(base, owner), AnimOfEvent(base, ev));
      }
      g_gun_owner = owner;
    }
    if (!On() || !REXCVAR_GET(pdz_snd_frag_throwunder) || !Rd(base, ev, 12) || (Load32(base, ev + 4) >> 16) != 8)
      return ev;
    const uint32_t name = Load32(base, ev + 8);
    if (!Rd(base, name, 48) || std::strncmp(reinterpret_cast<const char *>(base + name), "XACT_SOUNDBANK_GUNS_FBANG_THROWOVER", 40) != 0)
      return ev;
    if (AnimOfEvent(base, ev) != "aid_r1anim_guns_grenade_throwunder")
      return ev;
    if (!g_swap)
      g_swap = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
    const uint32_t ours = GuestName(base, "XACT_SOUNDBANK_GUNS_FRAG_GRENADE_THROWUNDER");
    if (!g_swap || !ours)
      return ev;
    Store32(base, g_swap, Load32(base, ev));
    Store32(base, g_swap + 4, Load32(base, ev + 4));
    Store32(base, g_swap + 8, ours);
    if (Log() && LineOk())
      REXLOG_INFO("pdz_snd_wed25: the frag grenade's underarm throw: GUNS_FBANG_THROWOVER -> GUNS_FRAG_GRENADE_THROWUNDER (its "
                  "own event)");
    return g_swap;
  }
} // namespace pdz::animsnd

// The events a gun animation player's time passed (821F3240 from 824FBAB0, return 824FBAD8: r4 = player +784, the
// list written to [r5], its count at player +792). The sniper rifle's quick raise has one event of Rare's (type 16 at
// 0.561): its rattles are played there through Rare's dispatcher for the same owner (player +0).
namespace
{
  // pdz_snd_gun_anim_log (Thu 26 Nov night): a clip's "aid_r1anim_" name, scanned around the clip (cached).
  std::unordered_map<uint32_t, std::string> g_clip_name;
  const std::string &ClipName(const uint8_t *base, uint32_t clip)
  {
    auto it = g_clip_name.find(clip);
    if (it != g_clip_name.end())
      return it->second;
    if (g_clip_name.size() > 4096)
      g_clip_name.clear();
    std::string name;
    // the clip's own fields first (pointers to its name), then the bytes around it
    for (uint32_t k = 0; k < 24 && name.empty(); ++k)
    {
      const uint32_t p = R32(base, clip + 4 * k);
      if (Rd(base, p, 16) && std::memcmp(base + p, "aid_r1anim_", 11) == 0)
        name.assign(reinterpret_cast<const char *>(base + p), strnlen(reinterpret_cast<const char *>(base + p), 96));
    }
    if (name.empty() && Rd(base, clip - 0x400, 0xC00))
      for (uint32_t d = 0; d < 0x400 && name.empty(); d += 4)
        for (const uint32_t p : {clip - d, clip + d})
          if (name.empty() && std::memcmp(base + p, "aid_r1anim_", 11) == 0)
            name.assign(reinterpret_cast<const char *>(base + p), strnlen(reinterpret_cast<const char *>(base + p), 96));
    return g_clip_name.emplace(clip, name).first->second;
  }
  uint32_t g_ga_clip[2] = {}, g_ga_player = 0;

  // ---- Thu 26 Nov night: the first-person gun's animation player (part 4a) ----
  // Rare's gun update sub_8223AB78 (r3 = the gun, kept in r30): its player X = [[gun +28] +1096], X's event queue at
  // X +1416 (sub_822371E0), the events listed by 821F3240 (return 8223ABBC) and handed to the gun's own handler. Clips
  // with no event of Rare's (the sniper's lower, quick raise and idles) never show there, so the player's samplers are
  // found by looking for clip pointers ("aid_r1anim_guns_" clips) inside X, and each one is watched for a new clip.
  // The owner for our sounds is the one Rare's dispatcher gets for the gun's own sound events (its reloads):
  // g_gun_owner, kept by EventSwap.
  struct GunRule
  {
    const char *clip;  // exact clip name
    int family;        // 0 quick raise (pdz_snd_sniper_set), 1 lower, 2 idles, 3 frag lower
    const char *cue;
    float at;          // fraction of the clip
  };
  constexpr GunRule kGunRules[] = {
      {"aid_r1anim_guns_sniperrifle_raise", 0, "XACT_SOUNDBANK_GUNS_SNIPE_RAISEFAST_RATTLE1", 0.561f},
      {"aid_r1anim_guns_sniperrifle_lower", 1, "XACT_SOUNDBANK_GUNS_SNIPE_LOWER_RATTLE", 0.0f},
      {"aid_r1anim_guns_sniperrifle_liftidle", 2, "XACT_SOUNDBANK_GUNS_SNIPE_IDLESTRETCH_RATTLE", 0.0f},
      {"aid_r1anim_guns_sniperrifle_tiltidle", 2, "XACT_SOUNDBANK_GUNS_SNIPE_IDLETWEEK_CLICKS", 0.0f},
      {"aid_r1anim_guns_sniperrifle_tiltidle", 2, "XACT_SOUNDBANK_GUNS_SNIPE_IDLETWEEK_RATTLE1", 0.333f},
      {"aid_r1anim_guns_sniperrifle_tiltidle", 2, "XACT_SOUNDBANK_GUNS_SNIPE_IDLETWEEK_RATTLE2", 0.667f},
      {"aid_r1anim_guns_grenade_lower", 3, "XACT_SOUNDBANK_GUNS_FRAG_GRENADE_LOWER", 0.0f},
  };
  bool GunFamilyOn(int f)
  {
    switch (f)
    {
    case 0: return REXCVAR_GET(pdz_snd_sniper_set);
    case 1: return REXCVAR_GET(pdz_snd_sniper_lower);
    case 2: return REXCVAR_GET(pdz_snd_sniper_idles);
    default: return REXCVAR_GET(pdz_snd_frag_lower);
    }
  }
  struct GunSlot
  {
    uint32_t off = 0, clip = 0;
    std::chrono::steady_clock::time_point start{};
    uint32_t fired = 0; // bit per kGunRules entry
  };
  struct GunPlayer
  {
    uint32_t x = 0;
    std::vector<GunSlot> slots;
    std::chrono::steady_clock::time_point scanned{};
  };
  std::vector<GunPlayer> g_guns;
  uint32_t g_gun_lines = 0;
  bool IsGunClip(const uint8_t *base, uint32_t p)
  {
    if (!Guest(p) || !Rd(base, p, 68))
      return false;
    const std::string &n = ClipName(base, p);
    return n.rfind("aid_r1anim_guns_", 0) == 0;
  }

  void GunWatch(PPCContext &ctx, uint8_t *base, uint32_t gun, uint32_t queue)
  {
    const bool log = REXCVAR_GET(pdz_snd_gun_anim_log);
    const bool any = On() && (GunFamilyOn(0) || GunFamilyOn(1) || GunFamilyOn(2) || GunFamilyOn(3));
    if (!log && !any)
      return;
    const uint32_t x = queue - 1416;
    if (!Rd(base, x, 1420))
      return;
    GunPlayer *g = nullptr;
    for (GunPlayer &p : g_guns)
      if (p.x == x)
        g = &p;
    if (!g)
    {
      if (g_guns.size() >= 12)
        g_guns.erase(g_guns.begin());
      g_guns.push_back(GunPlayer{});
      g = &g_guns.back();
      g->x = x;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - g->scanned > std::chrono::seconds(2))
    {
      g->scanned = now;
      for (uint32_t off = 4; off < 1416 && g->slots.size() < 12; off += 4)
      {
        bool known = false;
        for (const GunSlot &s : g->slots)
          known = known || s.off == off;
        if (!known && IsGunClip(base, Load32(base, x + off)))
        {
          g->slots.push_back(GunSlot{off, 0, now, 0});
          if (log && g_gun_lines < 400)
          {
            ++g_gun_lines;
            REXLOG_INFO("pdz_snd_gun_anim: gun {:08X} player {:08X}: a sampler at +{} (clip '{}')", gun, x, off, ClipName(base, Load32(base, x + off)));
          }
        }
      }
    }
    // Fri 27 Nov evening: nothing of ours while the gun reloads (any sampler of this player on a "_reload" clip of a
    // real length, started less than that length ago), and each rule once per clip start across the samplers.
    bool reloading = false;
    for (const GunSlot &s : g->slots)
    {
      const uint32_t clip = Load32(base, x + s.off);
      if (clip == s.clip && IsGunClip(base, clip))
      {
        const float len = LoadF(base, clip + 28);
        if (len > 0.05f && len < 30.0f && ClipName(base, clip).find("_reload") != std::string::npos &&
            std::chrono::duration<float>(now - s.start).count() < len)
          reloading = true;
      }
    }
    for (GunSlot &s : g->slots)
    {
      const uint32_t clip = Load32(base, x + s.off);
      if (clip != s.clip)
      {
        s.clip = clip, s.start = now, s.fired = 0;
        if (log && g_gun_lines < 4000 && IsGunClip(base, clip))
        {
          ++g_gun_lines;
          REXLOG_INFO("pdz_snd_gun_anim: gun {:08X} player {:08X} +{}: now '{}' ({:.3f} s)", gun, x, s.off, ClipName(base, clip),
                      LoadF(base, clip + 28));
        }
      }
      if (!any || !IsGunClip(base, clip))
        continue;
      const std::string &name = ClipName(base, clip);
      const float length = LoadF(base, clip + 28);
      // only a real clip record (its length at +28 plausible): the player also keeps other pointers into the
      // animation data (Rooftops run 2: +40 / +44 / +172 gave lengths of 1e32 or 278 s; the sampler at +48 0.733 s)
      if (!(length > 0.05f && length < 30.0f))
        continue;
      // Rare's time: the sampler's own time (+148 after its clip pointer, as in the player's channels; rate +160)
      // when it reads as a time in this clip, else the time since the clip was seen to start.
      const float wall_frac = std::chrono::duration<float>(now - s.start).count() / length;
      const float t_anim = Rd(base, x + s.off + 148, 16) ? LoadF(base, x + s.off + 148) : -1.0f;
      const float rate = Rd(base, x + s.off + 160, 4) ? LoadF(base, x + s.off + 160) : 0.0f;
      const bool anim_time = t_anim >= 0.0f && t_anim <= length * 1.01f && rate > 0.0f && rate < 10.0f;
      const float frac = anim_time ? t_anim / length : wall_frac;
      for (uint32_t r = 0; r < std::size(kGunRules); ++r)
      {
        const GunRule &rule = kGunRules[r];
        if ((s.fired >> r) & 1u || name != rule.clip || !GunFamilyOn(rule.family) || frac < rule.at)
          continue;
        s.fired |= 1u << r;
        if (frac > rule.at + 0.5f)
          continue; // seen too late (the watch found this sampler mid-clip): not played
        // the same rule already played for this clip from another sampler of this player (its other channel)
        bool other = false;
        for (GunSlot &o : g->slots)
          if (&o != &s && o.clip == clip && ((o.fired >> r) & 1u) && now - o.start < std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(length)))
            other = true;
        if (other || reloading)
        {
          if (Log() && LineOk())
            REXLOG_INFO("pdz_snd_wed25: {} at {:.2f} of '{}' (+{}): not handed on ({})", rule.cue + 15, frac, name, s.off,
                        other ? "the same moment from the gun's other channel" : "the gun is reloading");
          continue;
        }
        // through the gun's own event handler, as Rare's gun update hands on its sound events (at that gun: Jo's, or a
        // guard's for his gun, as Rare's own reload sounds)
        const bool ok = GunEvent(ctx, base, gun, rule.cue);
        if (rule.family == 0 && ok && g_pending.size() < 16)
          g_pending.push_back({gun, "XACT_SOUNDBANK_GUNS_SNIPE_RAISEFAST_RATTLE2",
                               now + std::chrono::milliseconds(int(1000.0 * REXCVAR_GET(pdz_snd_snipe_rattle2_s))), Load32(base, gun)});
        if (Log() && LineOk())
          REXLOG_INFO("pdz_snd_wed25: {} at {:.3f} of '{}' (+{}, {} time {:.3f} s of {:.3f}, rate {:.2f}; wall {:.3f}): {} through the "
                      "gun's own event handler (gun {:08X}; repeats skipped so far {})",
                      rule.cue + 15, frac, name, s.off, anim_time ? "its own" : "no sampler time: the wall clock's", t_anim, length,
                      rate, wall_frac, ok ? "handed on" : "not handed on", gun, g_snipe_dupes);
      }
    }
  }
} // namespace

// The first-person gun animation player's update (r3 = the player; two channels at +236 + 228 x i, each a sampler:
// +0 clip, +148 time, +160 rate; +696 the current channel): log only.
REX_HOOK_RAW(sub_824FB210)
{
  const uint32_t gp = ctx.r3.u32;
  __imp__sub_824FB210(ctx, base);
  if (!REXCVAR_GET(pdz_snd_gun_anim_log) || g_ga_lines >= 4000 || !Rd(base, gp, 800))
    return;
  if (gp != g_ga_player)
    g_ga_player = gp, g_ga_clip[0] = g_ga_clip[1] = 0;
  for (uint32_t i = 0; i < 2; ++i)
  {
    const uint32_t smp = gp + 236 + 228 * i;
    const uint32_t clip = Load32(base, smp);
    if (clip == g_ga_clip[i])
      continue;
    g_ga_clip[i] = clip;
    ++g_ga_lines;
    REXLOG_INFO("pdz_snd_gun_anim: player {:08X} (owner {:08X}) channel {} now plays clip {:08X} '{}' t {:.3f} rate {:.3f} interp {} play {}; "
                "current channel word +696 = {:08X}",
                gp, R32(base, gp), i, clip, clip ? ClipName(base, clip) : std::string("-"), LoadF(base, smp + 148), LoadF(base, smp + 160),
                Load32(base, smp + 164), Load32(base, smp + 168), Load32(base, gp + 696));
  }
}

REX_HOOK_RAW(sub_821F3240)
{
  const uint32_t queue = ctx.r4.u32, out = ctx.r5.u32, lr = uint32_t(ctx.lr);
  PPCContext saved = ctx;
  __imp__sub_821F3240(ctx, base);
  if (lr == 0x8223ABBCu) // Thu 26 Nov night: the first-person gun's update (sub_8223AB78, r30 = the gun)
    GunWatch(saved, base, saved.r30.u32, queue);
  if (REXCVAR_GET(pdz_snd_gun_anim_log) && g_ga_lines < 4000 && Rd(base, queue, 12) && Rd(base, out, 4))
  {
    const uint32_t list = Load32(base, out), n = std::min<uint32_t>(Load32(base, queue + 8), 32);
    if (n && Rd(base, list, 4 * n))
    {
      std::string evs;
      for (uint32_t i = 0; i < n; ++i)
      {
        const uint32_t ev = Load32(base, list + 4 * i);
        if (!Rd(base, ev, 12))
          continue;
        const uint32_t type = Load32(base, ev + 4) >> 16;
        const uint32_t nm = Load32(base, ev + 8);
        std::string s = type == 8 && Rd(base, nm, 8) ? std::string(reinterpret_cast<const char *>(base + nm), strnlen(reinterpret_cast<const char *>(base + nm), 64)) : "";
        evs += fmt::format(" [type {} at {:.3f} {} anim '{}']", type, LoadF(base, ev), s, AnimOfEvent(base, ev));
      }
      ++g_ga_lines;
      REXLOG_INFO("pdz_snd_gun_anim: events from 821F3240 (caller {:08X}, queue {:08X}, owner? {:08X}): {} event(s){}", lr, queue,
                  R32(base, queue - 784), n, evs);
    }
  }
  if (lr != 0x824FBAD8u || !On() || !REXCVAR_GET(pdz_snd_sniper_set) || !Rd(base, queue, 12) || !Rd(base, out, 4))
    return;
  const uint32_t list = Load32(base, out), n = std::min<uint32_t>(Load32(base, queue + 8), 32);
  const uint32_t owner = R32(base, queue - 784);
  if (!Rd(base, list, 4 * n) || !Guest(owner))
    return;
  for (uint32_t i = 0; i < n; ++i)
  {
    const uint32_t ev = Load32(base, list + 4 * i);
    if (!Rd(base, ev, 8) || (Load32(base, ev + 4) >> 16) != 16)
      continue;
    if (AnimOfEvent(base, ev) != "aid_r1anim_guns_sniperrifle_raise")
      continue;
    RareEvent(saved, base, owner, "XACT_SOUNDBANK_GUNS_SNIPE_RAISEFAST_RATTLE1");
    if (g_pending.size() < 16)
      g_pending.push_back({owner, "XACT_SOUNDBANK_GUNS_SNIPE_RAISEFAST_RATTLE2",
                           std::chrono::steady_clock::now() +
                               std::chrono::milliseconds(int(1000.0 * REXCVAR_GET(pdz_snd_snipe_rattle2_s)))});
    if (Log() && LineOk())
      REXLOG_INFO("pdz_snd_wed25: the sniper rifle's quick raise: GUNS_SNIPE_RAISEFAST_RATTLE1 at its marker (0.561), _RATTLE2 "
                  "{:.2f} s later, for owner {:08X}",
                  REXCVAR_GET(pdz_snd_snipe_rattle2_s), owner);
  }
}
