// The remaining boss taunt exchanges (Sun 29 Nov 2026), on the shared path taunt_exchange_Sun29Nov.cpp (the Outpost
// comebacks' model): the boss's recorded taunt, Rare's TAUNT / INSULT / RIDICULE prompt after it, Jo's recorded answer
// with Jo as the speaker, the boss's reaction where one was recorded. Lines only: no gameplay effect.
//
// A. Zhang Li, the Arena (pdz_restore_zhangli_taunts_Sun29Nov). His boss tick (82385298, script r3; Zhang = script
//    +0x10) counts his talk timer +0xBC down and, when it runs out and he is not busy (his queue +0x28: Rare's
//    8217F928 tests for 0x2A / 0x2B / 0x2F), resets it to 31.5-38.5 s and says a health line. Our taunts start at the
//    MIDPOINT of each reset (the audit's choice: every health line of his kept), with Rare's same busy test, each once
//    in order: LV14_SPEECH_ZHANGLI_TAUNT_A-E, Jo's LV14_SPEECH_JO_A-E (A answers A ...), then his recorded
//    ZHANGLI_TAUNT_COMEBACK.
// B. Mai Hem, the Mansion's virtual battle (pdz_restore_maihem_mansion_Sun29Nov). Zhang's commentary scheduler
//    (8232C0E8, script r3) waits in state 1 until 10 s (82088424) have passed since script +0x678 (a double, the AI
//    clock), then goes to state 2 and a comment. Every third time it is about to, a taunt takes the slot instead and
//    +0x678 is pushed forward while the exchange runs, so his next comment only moves back and none is lost:
//    LV04_SPEECH_MAIHEM_TAUNT_A-D, Jo's LV04_SPEECH_JO_E-H (E answers A ...). No reaction (none recorded). The Mai Hem
//    who speaks is picked as Rare's 8232BA20 picks her (822F5410 on script +0x970, index 0 or 1; either at random when
//    both are there). Zhang's TAUNTS_TRAPPED stays unused (no trap exists).
// C. The Brothers, Trinity Infiltration (pdz_restore_brothers_taunts_Sun29Nov). Each twin's BROTHERS_BOSS_SCRIPT starts
//    a new plan through 821BB798 (script, plan) when the last one has ended. Right after a plan starts that is not
//    plan 2 (the flashbang) or 3, the twin says his next taunt: Virgil VIRGIL_TAUNT_A-C with Jo's LV08_SPEECH_JO_A-C,
//    Clay CLAY_TAUNT_D-F with Jo's LV08_SPEECH_JO_D-F; the first 20 s into the fight, then at least 30 s apart. No
//    reaction (their TAUNT_COMEBACK sets are their blinded lines). pdz_restore_brothers_flashbang_Sun29Nov: at plan 2's
//    throw (821BA4D0 with item type 0x1E, from 821BB978) the thrower says his recorded FLASHBANG line ("Look away from
//    the light, brother!" / "Cover your eyes, brother!"), through the radio queue with him as the speaker, 1 s to
//    start or not at all.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

#include "guest_readable_Sat21Nov.h"
#include "lab_stealth.h"
#include "speech_polish_Sun29Nov.h"
#include "taunt_exchange_Sun29Nov.h"

REXCVAR_DEFINE_BOOL(pdz_restore_zhangli_taunts_Sun29Nov, true, "Gameplay",
                    "Arena, Zhang Li (Sun 29 Nov): his five recorded taunts, halfway between his own lines, each once; "
                    "Rare's TAUNT / INSULT / RIDICULE prompt after each, Jo's recorded answer, then his recorded reaction. "
                    "Off = Rare's fight")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_maihem_mansion_Sun29Nov, true, "Gameplay",
                    "Mansion, Mai Hem's virtual battle (Sun 29 Nov): her four recorded taunts in every third of Zhang's "
                    "comment slots (his next comment waits); Rare's prompt after each and Jo's recorded answer. Off = "
                    "Rare's battle")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_brothers_taunts_Sun29Nov, true, "Gameplay",
                    "Trinity Infiltration, the Brothers (Sun 29 Nov): Virgil's and Clay's recorded taunts between their "
                    "fight plans; Rare's prompt after each and Jo's recorded answer. Off = Rare's fight")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_brothers_flashbang_Sun29Nov, true, "Gameplay",
                    "Trinity Infiltration, the Brothers (Sun 29 Nov): a twin who really throws a flashbang says his "
                    "recorded line for it (\"Look away from the light, brother!\"), as one of his own barks, at most once "
                    "per 20 s per brother. Off = silent, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_taunts_log_Sun29Nov, false, "Debug",
                    "Boss taunts (Sun 29 Nov): log each Brothers' plan start (with his flashbang and hands), each change "
                    "of his holding a flashbang, Rare's throw orders, and why no taunt comes on his turn")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_test_brothers_taunt_now_Sun29Nov, false, "Testing",
                    "TESTING TOOL (Sun 29 Nov): the Brothers' taunts without the 20 s / 30 s spacing (the twin whose turn "
                    "it is taunts as soon as he may)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_brothers_plan_Sun29Nov, -1, "Testing",
                     "TESTING TOOL (Sun 29 Nov night): every plan a Brother starts is this one (2 = his flashbang plan); "
                     "-1 = Rare's choice")
    .range(-1, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_brothers_flashbang_line_Sun29Nov, 0, "Testing",
                     "TESTING TOOL (Sun 29 Nov night): each new value says the flashbang line as if the twin had just "
                     "thrown (1 Virgil, 2 Clay; the 20 s per-brother rule and the never-over-his-own-line rule apply)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82385298); // Zhang Li's boss tick (r3 script, f1 dt)
REX_EXTERN(__imp__sub_8232C0E8); // the Mansion's commentary scheduler (r3 the level script)
REX_EXTERN(__imp__sub_821BB798); // the Brothers: start a plan (r3 boss script, r4 plan)
REX_EXTERN(__imp__sub_821BC648); // the Brothers: mark the attack task just made (r3 boss script, r4 the task)
REX_EXTERN(sub_824F6478);        // a held item by type (r3 character +5164, r4 type, r5 &out, r6 0)
REX_EXTERN(sub_8262B250);        // a bark starts (r3 voice object = character +0x3190, r4 cue reference, r5 placed, r6 group)
REX_EXTERN(sub_82202D20);        // cue reference (ref, name)
REX_EXTERN(sub_8217F928);        // a queue's channels busy (queue, mask) -> r3
REX_EXTERN(sub_822F5410);        // the Mansion battle's participant (list, index) -> r3

namespace
{
  constexpr uint32_t kAiClock = 0x82E2F334, kHealth = 120;
  constexpr uint32_t kTrinityScript = 0x8209EB00;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = L32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }
  double LD(const uint8_t *base, uint32_t a)
  {
    uint64_t v;
    std::memcpy(&v, base + a, 8);
    v = _byteswap_uint64(v);
    double d;
    std::memcpy(&d, &v, 8);
    return d;
  }
  void SD(uint8_t *base, uint32_t a, double d)
  {
    uint64_t v;
    std::memcpy(&v, &d, 8);
    v = _byteswap_uint64(v);
    std::memcpy(base + a, &v, 8);
  }
  float Now(const uint8_t *base) { return LF(base, kAiClock); }
  uint32_t Call(PPCContext &ctx, uint8_t *base, PPCFunc *f, uint64_t a, uint64_t b)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = a;
    frame.ctx.r4.u64 = b;
    f(frame.ctx, base);
    return frame.ctx.r3.u32;
  }

  // Night of Sun 29 Nov: a taunt that gave way to Rare's own line before its prompt is said again, once per taunt.
  void Reclaim(int &next, const char *const *cues, uint32_t &retried)
  {
    if (next > 0 && !(retried & (1u << (next - 1))) && pdz::tauntx::WasCut(cues[next - 1]))
    {
      retried |= 1u << (next - 1);
      --next;
      REXLOG_INFO("pdz_taunts: {} gave way to Rare's own line: it comes again at the next chance (once)", cues[next] + 15);
    }
  }

  // ---- A. Zhang Li ----
  struct Zhang
  {
    uint32_t script = 0, gen = 0, retried = 0;
    float last = 0.0f, reset = 0.0f;
    bool fired = true;
    int next = 0;
  };
  Zhang gz;
  const char *const kZhangTaunt[5] = {"XACT_SOUNDBANK_LV14_SPEECH_ZHANGLI_TAUNT_A", "XACT_SOUNDBANK_LV14_SPEECH_ZHANGLI_TAUNT_B",
                                      "XACT_SOUNDBANK_LV14_SPEECH_ZHANGLI_TAUNT_C", "XACT_SOUNDBANK_LV14_SPEECH_ZHANGLI_TAUNT_D",
                                      "XACT_SOUNDBANK_LV14_SPEECH_ZHANGLI_TAUNT_E"};
  const char *const kZhangJo[5] = {"XACT_SOUNDBANK_LV14_SPEECH_JO_A", "XACT_SOUNDBANK_LV14_SPEECH_JO_B", "XACT_SOUNDBANK_LV14_SPEECH_JO_C",
                                   "XACT_SOUNDBANK_LV14_SPEECH_JO_D", "XACT_SOUNDBANK_LV14_SPEECH_JO_E"};
  const char *const kZhangTag[5] = {"Arena, Zhang Li TAUNT_A", "Arena, Zhang Li TAUNT_B", "Arena, Zhang Li TAUNT_C",
                                    "Arena, Zhang Li TAUNT_D", "Arena, Zhang Li TAUNT_E"};

  void ZhangTick(PPCContext &ctx, uint8_t *base, uint32_t script)
  {
    // (Night of Sun 29 Nov: a mission restart keeps his script's address; the level-start count tells the new fight.)
    if (script != gz.script || pdz::speech29::LevelGen() != gz.gen)
    {
      gz = Zhang{};
      gz.script = script;
      gz.gen = pdz::speech29::LevelGen();
      gz.last = LF(base, script + 0xBC);
      REXLOG_INFO("pdz_taunts: Arena: Zhang Li's boss script {:08X} found (level start {}); his five taunts from the first, at the "
                  "midpoint of his talk timer (pdz_restore_zhangli_taunts_Sun29Nov)",
                  script, gz.gen);
    }
    Reclaim(gz.next, kZhangTaunt, gz.retried);
    const float t = LF(base, script + 0xBC);
    if (t > gz.last + 1.0f)
    {
      gz.reset = t; // Rare has just reset it after his line (31.5-38.5 s)
      gz.fired = false;
    }
    gz.last = t;
    if (gz.fired || gz.next >= 5 || gz.reset <= 0.0f || t > gz.reset * 0.5f)
    {
      return;
    }
    if (t < gz.reset * 0.25f)
    {
      gz.fired = true; // the way was not clear for a quarter of the timer: this cycle is left to Rare
      return;
    }
    const uint32_t queue = L32(base, script + 0x28);
    const uint32_t zhang = L32(base, script + 0x10);
    if (!Ok(base, queue, 0x100) || !Ok(base, zhang, 0x100))
    {
      return;
    }
    for (uint32_t busy : {0x2Au, 0x2Bu, 0x2Fu}) // Rare's own test before his lines (82385338-82385370)
    {
      if (Call(ctx, base, sub_8217F928, queue, busy) & 0xFF)
      {
        return;
      }
    }
    pdz::tauntx::Spec spec;
    spec.tag = kZhangTag[gz.next];
    spec.boss_cue = kZhangTaunt[gz.next];
    spec.jo_cue = kZhangJo[gz.next];
    spec.reaction = "XACT_SOUNDBANK_LV14_SPEECH_ZHANGLI_TAUNT_COMEBACK";
    if (pdz::tauntx::Start(ctx, base, spec, zhang))
    {
      gz.fired = true;
      ++gz.next;
    }
  }

  // ---- B. Mai Hem in the Mansion ----
  struct Mansion
  {
    uint32_t script = 0, gen = 0, state_seen = 0, retried = 0;
    int slots = 0, next = 0;
    bool ours = false; // the exchange under way is hers
  };
  Mansion gm;
  const char *const kMaiTaunt[4] = {"XACT_SOUNDBANK_LV04_SPEECH_MAIHEM_TAUNT_A", "XACT_SOUNDBANK_LV04_SPEECH_MAIHEM_TAUNT_B",
                                    "XACT_SOUNDBANK_LV04_SPEECH_MAIHEM_TAUNT_C", "XACT_SOUNDBANK_LV04_SPEECH_MAIHEM_TAUNT_D"};
  const char *const kMaiJo[4] = {"XACT_SOUNDBANK_LV04_SPEECH_JO_E", "XACT_SOUNDBANK_LV04_SPEECH_JO_F", "XACT_SOUNDBANK_LV04_SPEECH_JO_G",
                                 "XACT_SOUNDBANK_LV04_SPEECH_JO_H"};
  const char *const kMaiTag[4] = {"Mansion, Mai Hem TAUNT_A", "Mansion, Mai Hem TAUNT_B", "Mansion, Mai Hem TAUNT_C",
                                  "Mansion, Mai Hem TAUNT_D"};

  // The Mai Hem who speaks, as Rare's 8232BA20 picks her.
  uint32_t MaiHem(PPCContext &ctx, uint8_t *base, uint32_t script)
  {
    const uint32_t a = Call(ctx, base, sub_822F5410, script + 0x970, 0), b = Call(ctx, base, sub_822F5410, script + 0x970, 1);
    static std::mt19937 rng{std::random_device{}()};
    if (a && b)
    {
      return (rng() & 1) ? b : a;
    }
    return a ? a : b;
  }

  void MansionBefore(PPCContext &ctx, uint8_t *base, uint32_t script)
  {
    if (script != gm.script || pdz::speech29::LevelGen() != gm.gen)
    {
      gm = Mansion{};
      gm.script = script;
      gm.gen = pdz::speech29::LevelGen();
    }
    if (L32(base, script + 0x9A4) != gm.state_seen)
    {
      const uint32_t was = gm.state_seen;
      gm.state_seen = L32(base, script + 0x9A4);
      if (was == 0)
      {
        REXLOG_INFO("pdz_taunts: Mansion: the battle's commentary starts (Zhang's scheduler state {}, level start {}); Mai Hem's four "
                    "taunts from the first, in every third comment slot (pdz_restore_maihem_mansion_Sun29Nov)",
                    gm.state_seen, gm.gen);
      }
    }
    const uint32_t words = L32(base, script + 0x3EC);
    if (!Ok(base, words, 0x10) || (L32(base, words + 8) & 0x10)) // the battle is over (Rare's own test, 8232C10C)
    {
      return;
    }
    const float now = Now(base);
    Reclaim(gm.next, kMaiTaunt, gm.retried);
    if (gm.ours)
    {
      if (pdz::tauntx::Busy())
      {
        SD(base, script + 0x678, double(now)); // his next comment waits for the exchange
        return;
      }
      gm.ours = false;
      SD(base, script + 0x678, double(now)); // ... and comes 10 s after it
      return;
    }
    if (L32(base, script + 0x9A4) != 1 || double(now) - LD(base, script + 0x678) <= 10.0)
    {
      return;
    }
    // His next comment is due now: every third one is a taunt of hers.
    if (++gm.slots % 3 != 0 || gm.next >= 4)
    {
      return;
    }
    const uint32_t mai = MaiHem(ctx, base, script);
    pdz::tauntx::Spec spec;
    spec.tag = kMaiTag[gm.next];
    spec.boss_cue = kMaiTaunt[gm.next];
    spec.jo_cue = kMaiJo[gm.next];
    if (mai && pdz::tauntx::Start(ctx, base, spec, mai))
    {
      ++gm.next;
      gm.ours = true;
      SD(base, script + 0x678, double(now));
      REXLOG_INFO("pdz_taunts: Mansion: Zhang's comment slot {} is Mai Hem's taunt; his next comment waits", gm.slots);
    }
  }

  // ---- C. The Brothers ----
  // Night of Sun 29 Nov:
  //   - TAUNTS IN TURN. Log 124: only Clay taunted. The taunt hung on a plan START that was not plan 2 or 3, with one
  //     30 s gap shared by both, so whichever twin happened to start a plan first after the gap took every taunt. Now
  //     the twins take turns (Virgil first): when a taunt is due (20 s into the fight, 30 s since the last), the twin
  //     whose turn it is says his next one as soon as his current plan is not 2 or 3, his flashbang is not in hand
  //     and he is quiet; a twin who is down or has said his three passes the turn.
  //   - THE FLASHBANG LINE ON A REAL THROW. Plan 2's start (821BB798 case 2) only hands him a flashbang (8254C378
  //     when he has none) and asks his hands for it (821BA4D0 with type 30) and sets +144; his update (821BAC68)
  //     orders the throw later (821BC308 / 821BC648 at 821BB0CC-821BB0D8) only once the flashbang is in his hand
  //     (+4076) and his channels 26 / 52 are free, and gives the plan up when it is not (the Laptop gun still in
  //     hand, 821BB0E0-821BB1A8). Log 124: ten plan-2 starts in 46 s, no throw. The line is now said when the
  //     flashbang is really thrown: the flashbang he held leaves his inventory (Rare's own look-up 824F6478 with type
  //     30, read each frame; run s2b: 0.9 s after Rare's throw order) or his flashbang throw animation raises an event
  //     (Rare's dispatcher; not seen in any run), whichever comes first; at most once per 20 s per brother. It is said as one of his own barks (Rare's bark start 8262B250 on his
  //     voice object, character +0x3190), so it never ducks the music, as none of his barks does, and only when he is
  //     saying nothing else. (Rare's say entry 8262AA40 with an event was tried first, run s2: queued, never started.)
  struct Brothers
  {
    uint32_t level = 0, gen = 0;
    float start = -1.0f, last = -1e9f, tick_at = -1e9f;
    int next[2] = {0, 0};  // Virgil, Clay: his next taunt
    int turn = 0;          // whose taunt comes next (0 Virgil)
    uint32_t boss_script[2] = {0, 0};
    uint32_t plan[2] = {0xFF, 0xFF}; // the plan he started last
    // the flashbang
    bool had[2] = {false, false};             // he held a flashbang at the last look
    float order_at[2] = {-1e9f, -1e9f};       // Rare ordered his throw
    uint32_t retried[2] = {0, 0};
    float said_at[2] = {-1e9f, -1e9f};
    float why_at = -1e9f;
  };
  Brothers gb;
  std::atomic<int64_t> g_flash_pending[2] = {0, 0}; // steady ns: his HIT_BLINDING_SOLO lookup is answered with FLASHBANG
  std::atomic<int> g_throw_anim{-1};                // a throw animation event seen for this twin (0 / 1), for the tick
  const char *const kVirgilTaunt[3] = {"XACT_SOUNDBANK_VIRGIL_TAUNT_A", "XACT_SOUNDBANK_VIRGIL_TAUNT_B", "XACT_SOUNDBANK_VIRGIL_TAUNT_C"};
  const char *const kClayTaunt[3] = {"XACT_SOUNDBANK_CLAY_TAUNT_D", "XACT_SOUNDBANK_CLAY_TAUNT_E", "XACT_SOUNDBANK_CLAY_TAUNT_F"};
  const char *const kBrotherJo[6] = {"XACT_SOUNDBANK_LV08_SPEECH_JO_A", "XACT_SOUNDBANK_LV08_SPEECH_JO_B", "XACT_SOUNDBANK_LV08_SPEECH_JO_C",
                                     "XACT_SOUNDBANK_LV08_SPEECH_JO_D", "XACT_SOUNDBANK_LV08_SPEECH_JO_E", "XACT_SOUNDBANK_LV08_SPEECH_JO_F"};
  const char *const kBrotherTag[6] = {"Trinity, Virgil TAUNT_A", "Trinity, Virgil TAUNT_B", "Trinity, Virgil TAUNT_C",
                                      "Trinity, Clay TAUNT_D",   "Trinity, Clay TAUNT_E",   "Trinity, Clay TAUNT_F"};
  const char *const kTwinName[2] = {"Virgil", "Clay"};
  constexpr float kFlashCooldownS = 20.0f;
  constexpr uint32_t kFlashbang = 30, kVoice = 0x3190, kVoiceQueued = 0xD8, kBlindedEvent = 119;

  int64_t SteadyNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  // Which twin (0 Virgil, 1 Clay, -1 neither) by the Trinity script's own references (+0x51C Virgil, +0x514 Clay).
  int Twin(const uint8_t *base, uint32_t twin)
  {
    const uint32_t script = pdz::tauntx::Script(base);
    if (!script || L32(base, script) != kTrinityScript || !Ok(base, script, 0x520))
    {
      return -1;
    }
    return twin == L32(base, script + 0x51C) ? 0 : twin == L32(base, script + 0x514) ? 1 : -1;
  }
  uint32_t TwinOf(const uint8_t *base, int who)
  {
    const uint32_t script = pdz::tauntx::Script(base);
    if (!script || L32(base, script) != kTrinityScript || !Ok(base, script, 0x520))
    {
      return 0;
    }
    const uint32_t twin = L32(base, script + (who == 0 ? 0x51C : 0x514));
    return Ok(base, twin, 0x3300) ? twin : 0;
  }
  // The type of the weapon in one of his hand slots (+4076 / +4080), as Rare's update reads it; -1 = none.
  int32_t HandType(const uint8_t *base, uint32_t twin, uint32_t slot)
  {
    const uint32_t item = L32(base, twin + slot);
    const uint32_t cls = Ok(base, item, 864) ? L32(base, item + 8) : 0;
    if (!Ok(base, cls, 4) || !((L32(base, cls) >> 4) & 1))
    {
      return -1;
    }
    const uint32_t params = L32(base, item + 860);
    return Ok(base, params, 1148) ? int32_t(L32(base, params + 1144)) : -1;
  }
  // Rare's own look-up of a held item by type (824F6478 on character +5164, as the plan's start asks it).
  bool HasFlashbang(PPCContext &ctx, uint8_t *base, uint32_t twin)
  {
    rex::CallFrame frame(ctx);
    const uint32_t zero = 0;
    const uint32_t out = rex::ppc::stack_push(frame.ctx, base, &zero, 4);
    frame.ctx.r3.u64 = twin + 5164;
    frame.ctx.r4.u64 = kFlashbang;
    frame.ctx.r5.u64 = out;
    frame.ctx.r6.u64 = 0;
    sub_824F6478(frame.ctx, base);
    return L32(base, out) != 0;
  }

  // The fight's state, kept per level start.
  bool FightSync(const uint8_t *base, float now, bool start_it)
  {
    const uint32_t level = pdz::tauntx::Script(base);
    const uint32_t gen = pdz::speech29::LevelGen();
    if (level != gb.level || gen != gb.gen || now + 1.0f < gb.start)
    {
      if (!start_it)
      {
        return false;
      }
      gb = Brothers{};
      gb.level = level;
      gb.gen = gen;
      gb.start = now;
      g_throw_anim.store(-1);
      REXLOG_INFO("pdz_taunts: Trinity: the Brothers' fight (their first plan seen); taunts in turn, Virgil first "
                  "(pdz_restore_brothers_taunts_Sun29Nov)");
    }
    return gb.start >= 0.0f;
  }

  void BrothersPlan(PPCContext &ctx, uint8_t *base, uint32_t boss_script, uint32_t plan)
  {
    const uint32_t twin = L32(base, boss_script + 0x10);
    const int who = Twin(base, twin);
    if (who < 0)
    {
      return;
    }
    const float now = Now(base);
    FightSync(base, now, true);
    gb.boss_script[who] = boss_script;
    gb.plan[who] = plan;
    if (REXCVAR_GET(pdz_taunts_log_Sun29Nov))
    {
      REXLOG_INFO("pdz_taunts: Trinity: {} starts plan {} ({:.0f} s into the fight); a flashbang held {}, in hand +4076 type {}, +4080 "
                  "type {}, his flashbang flag (+144) {}, plan-2 count (+248) {}",
                  kTwinName[who], plan, now - gb.start, HasFlashbang(ctx, base, twin) ? "yes" : "no", HandType(base, twin, 4076),
                  HandType(base, twin, 4080), int(base[boss_script + 144]), L32(base, boss_script + 248));
    }
  }

  // He has really thrown: his FLASHBANG line as one of his barks.
  void FlashThrown(PPCContext &ctx, uint8_t *base, int who, uint32_t twin, const char *sign)
  {
    const float now = Now(base);
    if (!REXCVAR_GET(pdz_restore_brothers_flashbang_Sun29Nov) || lab_stealth::CounterOpGameNow())
    {
      return;
    }
    if (now - gb.said_at[who] < kFlashCooldownS && now >= gb.said_at[who])
    {
      REXLOG_INFO("pdz_taunts: Trinity: {} throws a flashbang ({}): his line was said {:.0f} s ago (at most one per {:.0f} s): not said",
                  kTwinName[who], sign, now - gb.said_at[who], kFlashCooldownS);
      return;
    }
    const uint32_t comp = twin + kVoice;
    if (!pdz::tauntx::SpeakerQuiet(base, twin) || L32(base, comp + kVoiceQueued) != 0)
    {
      REXLOG_INFO("pdz_taunts: Trinity: {} throws a flashbang ({}): he is saying something else (or has a line waiting): his "
                  "line is not said",
                  kTwinName[who], sign);
      return;
    }
    // His bark, started the way Rare's voice code starts one (8262B250: the voice object = character +0x3190, the cue
    // reference, placed at him, the line's group): his speech component plays it, with Rare's own bookkeeping.
    bool ok = false;
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r1.u64 = (ctx.r1.u32 - 0x400) & ~0xFu;
      constexpr uint32_t kRef = 260;
      const std::string zeros(kRef, 0);
      const uint32_t ref = rex::ppc::stack_push(frame.ctx, base, zeros.data(), kRef);
      const std::string name = who == 0 ? "XACT_SOUNDBANK_VIRGIL_FLASHBANG" : "XACT_SOUNDBANK_CLAY_FLASHBANG";
      const uint32_t str = rex::ppc::stack_push(frame.ctx, base, name.c_str(), uint32_t(name.size() + 1));
      frame.ctx.r3.u64 = ref;
      frame.ctx.r4.u64 = str;
      sub_82202D20(frame.ctx, base);
      if (L32(base, ref + 256) != 0xFFFFFFFFu)
      {
        frame.ctx.r3.u64 = comp;
        frame.ctx.r4.u64 = ref;
        frame.ctx.r5.u64 = 1;  // placed at him
        frame.ctx.r6.u64 = 16; // the line's group (Rare's group with no per-level limit)
        sub_8262B250(frame.ctx, base);
        ok = (frame.ctx.r3.u32 & 0xFF) != 0;
      }
    }
    if (ok)
    {
      gb.said_at[who] = now;
    }
    REXLOG_INFO("pdz_taunts: Trinity: {} throws a flashbang ({}): his {}_FLASHBANG {} (one of his own barks, Rare's bark start: no "
                "music duck; pdz_restore_brothers_flashbang_Sun29Nov)",
                kTwinName[who], sign, who == 0 ? "VIRGIL" : "CLAY", ok ? "is said" : "did NOT start (no loaded bank has it, or no sound)");
  }

  void BrothersTick(PPCContext &ctx, uint8_t *base)
  {
    const float now = Now(base);
    if (!FightSync(base, now, false))
    {
      return;
    }
    gb.tick_at = now;
    // The test tool: the line now, as if he had thrown.
    if (static int32_t seen = 0; REXCVAR_GET(pdz_test_brothers_flashbang_line_Sun29Nov) != seen)
    {
      seen = REXCVAR_GET(pdz_test_brothers_flashbang_line_Sun29Nov);
      const int who = seen == 2 ? 1 : 0;
      if (const uint32_t twin = seen > 0 ? TwinOf(base, who) : 0)
      {
        FlashThrown(ctx, base, who, twin, "pdz_test_brothers_flashbang_line_Sun29Nov");
      }
    }
    // The flashbang: a real throw.
    const int anim = g_throw_anim.exchange(-1);
    for (int who = 0; who < 2; ++who)
    {
      const uint32_t twin = TwinOf(base, who);
      const bool alive = twin && LF(base, twin + kHealth) > 0.0f;
      if (!alive || !gb.boss_script[who] || !REXCVAR_GET(pdz_restore_brothers_flashbang_Sun29Nov))
      {
        gb.had[who] = false;
        continue;
      }
      const bool has = HasFlashbang(ctx, base, twin);
      if (anim == who)
      {
        FlashThrown(ctx, base, who, twin, "his flashbang throw animation");
      }
      else if (gb.had[who] && !has && now - gb.order_at[who] < 3.0f && now >= gb.order_at[who])
      {
        // (Runs s2b / s2c / s6: 0.9-1.4 s after Rare's throw order, the length of a throw; a flashbang that goes any
        // other way, or one Rare never ordered thrown, is not a throw.)
        FlashThrown(ctx, base, who, twin, "the flashbang he held left his hands after Rare's throw order");
      }
      if (has != gb.had[who] && REXCVAR_GET(pdz_taunts_log_Sun29Nov))
      {
        REXLOG_INFO("pdz_taunts: Trinity: {} {} ({:.0f} s into the fight; in hand +4076 type {}, +4080 type {}; Rare ordered a throw "
                    "{:.1f} s ago)",
                    kTwinName[who], has ? "now holds a flashbang" : "no longer holds a flashbang", now - gb.start,
                    HandType(base, twin, 4076), HandType(base, twin, 4080), now - gb.order_at[who]);
      }
      gb.had[who] = has;
    }
    // The taunts, in turn.
    if (!REXCVAR_GET(pdz_restore_brothers_taunts_Sun29Nov))
    {
      return;
    }
    const bool test = REXCVAR_GET(pdz_test_brothers_taunt_now_Sun29Nov);
    Reclaim(gb.next[0], kVirgilTaunt, gb.retried[0]);
    Reclaim(gb.next[1], kClayTaunt, gb.retried[1]);
    const char *no = nullptr;
    int who = gb.turn;
    uint32_t twin = 0;
    for (int tries = 0; tries < 2; ++tries, who = 1 - who)
    {
      twin = TwinOf(base, who);
      if (gb.next[who] < 3 && twin && LF(base, twin + kHealth) > 0.0f)
      {
        break;
      }
      twin = 0;
    }
    if (!twin)
    {
      return; // both have said their three, or are down
    }
    const uint32_t bs = gb.boss_script[who];
    no = now - gb.start < 20.0f && !test                 ? "under 20 s into the fight"
         : now - gb.last < 30.0f && !test                ? "under 30 s since the last taunt"
         : !bs                                           ? "his fight script is not known yet"
         : gb.plan[who] == 2 || gb.plan[who] == 3        ? "he is in plan 2 or 3 (his flashbang / a rush)"
         : base[bs + 144] != 0 || HandType(base, twin, 4076) == int32_t(kFlashbang) ? "his flashbang is in hand"
         : !pdz::tauntx::SpeakerQuiet(base, twin)        ? "he is saying something else"
         : !pdz::tauntx::CanStart(ctx, base)             ? "not now (a line, a cutscene, a conversation or a prompt)"
                                                         : nullptr;
    if (no)
    {
      if (REXCVAR_GET(pdz_taunts_log_Sun29Nov) && now - gb.why_at > 5.0f)
      {
        gb.why_at = now;
        REXLOG_INFO("pdz_taunts: Trinity: {}'s turn ({:.0f} s into the fight, his plan {}): no taunt yet: {}", kTwinName[who],
                    now - gb.start, int32_t(gb.plan[who]), no);
      }
      return;
    }
    pdz::tauntx::Spec spec;
    const int k = who * 3 + gb.next[who];
    spec.tag = kBrotherTag[k];
    spec.boss_cue = who == 0 ? kVirgilTaunt[gb.next[who]] : kClayTaunt[gb.next[who]];
    spec.jo_cue = kBrotherJo[k];
    if (pdz::tauntx::Start(ctx, base, spec, twin))
    {
      ++gb.next[who];
      gb.last = now;
      gb.turn = 1 - who;
    }
  }
} // namespace

// The Brothers' flashbang line (restore_small_Sun29Nov.cpp's cue-name hook): the twin's HIT_BLINDING_SOLO cue asked
// for within 3 s of our say is his FLASHBANG line. `who` 0 Virgil, 1 Clay. True once per say.
bool PdzBrothersFlashbangAsked(int who)
{
  const int64_t at = g_flash_pending[who].load();
  if (!at || SteadyNs() - at > 3'000'000'000LL)
  {
    return false;
  }
  g_flash_pending[who].store(0);
  return true;
}

// sounds_Wed25Nov.cpp's hook of Rare's animation event dispatcher: is the Brothers' fight on (ticked within 1 s) with
// a twin holding a flashbang? Then an event of a flashbang throw animation is looked at.
bool PdzBrothersWatchThrow(const uint8_t *base)
{
  return gb.start >= 0.0f && (gb.had[0] || gb.had[1]) && Now(base) - gb.tick_at < 1.0f && Now(base) >= gb.tick_at;
}
// restore_small_Sun29Nov.cpp's cue-name hook: a flashbang cue (GUNS_FBANG_...) is asked for. While the Brothers' fight
// runs: logged (pdz_taunts_log_Sun29Nov); a THROW cue within 6 s of Rare's throw order for a twin is his throw.
void PdzBrothersFbangCue(const uint8_t *base, const char *cue)
{
  if (gb.start < 0.0f || Now(base) - gb.tick_at > 1.0f || Now(base) < gb.tick_at)
  {
    return;
  }
  const float now = Now(base);
  int who = -1;
  if (std::strstr(cue, "THROW"))
  {
    for (int k = 0; k < 2; ++k)
    {
      if (now - gb.order_at[k] < 6.0f && now >= gb.order_at[k] && (who < 0 || gb.order_at[k] > gb.order_at[who]))
      {
        who = k;
      }
    }
  }
  if (REXCVAR_GET(pdz_taunts_log_Sun29Nov))
  {
    REXLOG_INFO("pdz_taunts: Trinity: the flashbang cue {} is asked for ({:.0f} s into the fight; Rare's last throw orders: Virgil "
                "{:.1f} s ago, Clay {:.1f} s ago): {}",
                cue, now - gb.start, now - gb.order_at[0], now - gb.order_at[1],
                who < 0 ? "not taken as a twin's throw" : kTwinName[who]);
  }
  // (Log only. Run s2b: a twin's real throw asks for no GUNS_FBANG cue; they are the player's own hand sounds, run
  // a_blinded. So the cue is not taken as a sign: it would only mistake Jo's own throw for his.)
  (void)who;
}
void PdzBrothersThrowAnim(const uint8_t *base, uint32_t owner, uint32_t owner2, const char *anim)
{
  int who = Twin(base, owner);
  if (who < 0)
  {
    who = Twin(base, owner2);
  }
  if (who < 0 && Ok(base, owner, 0x60))
  {
    who = Twin(base, L32(base, owner + 0x5C));
  }
  if (REXCVAR_GET(pdz_taunts_log_Sun29Nov))
  {
    REXLOG_INFO("pdz_taunts: Trinity: an event of the animation '{}' for owner {:08X} / {:08X}: {}", anim, owner, owner2,
                who < 0 ? "not a twin" : kTwinName[who]);
  }
  if (who >= 0)
  {
    g_throw_anim.store(who);
  }
}

// A. Zhang Li's boss tick: Rare's first, then the midpoint test and the exchange's frame.
REX_HOOK_RAW(sub_82385298)
{
  const uint32_t script = ctx.r3.u32;
  __imp__sub_82385298(ctx, base);
  if (!REXCVAR_GET(pdz_restore_zhangli_taunts_Sun29Nov) || !Ok(base, script, 0xC0))
  {
    return;
  }
  pdz::tauntx::Tick(ctx, base);
  if (Ok(base, L32(base, script + 0x10), 0x100) && LF(base, L32(base, script + 0x10) + kHealth) > 0.0f)
  {
    ZhangTick(ctx, base, script);
  }
}

// B. The Mansion's commentary scheduler: the exchange's frame and the taunt slot before Rare's scheduler runs.
REX_HOOK_RAW(sub_8232C0E8)
{
  const uint32_t script = ctx.r3.u32;
  if (REXCVAR_GET(pdz_restore_maihem_mansion_Sun29Nov) && Ok(base, script, 0x9A8))
  {
    pdz::tauntx::Tick(ctx, base);
    MansionBefore(ctx, base, script);
    ctx.r3.u64 = script;
  }
  __imp__sub_8232C0E8(ctx, base);
}

// C. A Brothers' plan starts: Rare's start first; the plan is noted for his turn's taunt and the log.
REX_HOOK_RAW(sub_821BB798)
{
  const uint32_t boss_script = ctx.r3.u32;
  if (const int forced = REXCVAR_GET(pdz_test_brothers_plan_Sun29Nov); forced >= 0)
  {
    ctx.r4.u64 = uint32_t(forced);
  }
  const uint32_t plan = ctx.r4.u32;
  __imp__sub_821BB798(ctx, base);
  if ((REXCVAR_GET(pdz_restore_brothers_taunts_Sun29Nov) || REXCVAR_GET(pdz_restore_brothers_flashbang_Sun29Nov)) &&
      Ok(base, boss_script, 0x100))
  {
    BrothersPlan(ctx, base, boss_script, plan);
  }
}

// C. Rare's update orders the flashbang throw (821BC648 from 821BB0D8, after the attack task 821BC308): noted for
// the log; the line itself waits for the real throw.
REX_HOOK_RAW(sub_821BC648)
{
  const uint32_t boss_script = ctx.r3.u32, lr = uint32_t(ctx.lr);
  __imp__sub_821BC648(ctx, base);
  if (lr == 0x821BB0DCu && Ok(base, boss_script, 0x100))
  {
    const int who = Twin(base, L32(base, boss_script + 0x10));
    if (who >= 0)
    {
      gb.order_at[who] = Now(base);
      if (REXCVAR_GET(pdz_taunts_log_Sun29Nov))
      {
        REXLOG_INFO("pdz_taunts: Trinity: Rare orders {}'s flashbang throw (his attack task with the flashbang in hand)", kTwinName[who]);
      }
    }
  }
}

// C. The frame in Trinity Infiltration: carroll_orders_Sat28Nov.cpp's hook on the level script's update calls this.
void PdzBossTauntsTrinityTick(PPCContext &ctx, uint8_t *base)
{
  if (REXCVAR_GET(pdz_restore_brothers_taunts_Sun29Nov))
  {
    pdz::tauntx::Tick(ctx, base);
  }
  if (REXCVAR_GET(pdz_restore_brothers_taunts_Sun29Nov) || REXCVAR_GET(pdz_restore_brothers_flashbang_Sun29Nov))
  {
    BrothersTick(ctx, base);
  }
}
