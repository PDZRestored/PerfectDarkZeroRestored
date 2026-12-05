// Small restorations (Sun 29 Nov 2026): Rare's own recordings, at moments that exist in Rare's game, under Rare's own
// conditions. Each part on its own switch; one log switch (pdz_restore_log_Sun29Nov) for a line when each restored
// line is asked for.
//
// A. Nightclub radio lead-ins (pdz_restore_nightclub_radio_Sun29Nov) and the club-entrance boat reminder
//    (pdz_restore_chan49_Sun29Nov). Rare's Nightclub flag handler (822B7A98, level-script vtable 8209D57C +0x14) plays
//    each radio line with cue_name_to_ref (82202D20) into a stack reference, then the radio queue (822014B8: up to 10
//    lines, one after another). Rare plays CHAN_48 (the powerboat) and CHAN_03 (the smuggling op) only on Perfect /
//    Dark Agent (difficulty [82D6BFD8]+4 >= 2), the moment Jo walks into the boathouse (introduceboatobj) or IDs the
//    first enforcer. Jo's own report was recorded for both and never asked for: LV01_SPEECH_JO_02 ("I just spotted a
//    power boat") before CHAN_48 ("I got ya..."), LV01_SPEECH_JO_01 / _03 ("...Killian's smuggling operation")
//    before CHAN_03. Here Jo's line is put in the radio queue just before Rare puts Chandra's, so Chandra's reply waits
//    for it; everything else (the difficulty gate, the objective, the 2 s "no speech" gap) stays Rare's.
//    The radio queue (lane update 822017A8) has two lanes that play at the same time; each line waits its delay
//    (item +0x108, the call's f2), then has f1 seconds (item +0x104; the handler passes 1.0) to start, or it is
//    dropped. Rare's own CHAN_48 is dropped that way: the same boathouse volume also sends {8, 33}, the padlock line
//    CHAN_55 / CHAN_56, in the same lane at the same moment, so CHAN_48 never starts (seen with this switch off).
//    With the switch on, Rare's queue call for Chandra's line is held back, and a small sequencer of ours (on the
//    frame's Swap) waits until no radio line is playing or queued (822011B0 / 82201268, Rare's own tests), queues
//    Jo's line, waits until it has ended (6 s at most), then queues Chandra's; both get 12 s to start (Rare: 1).
//    The club entrance (special message 2, 822B2E44): when the enforcers' nag (CHAN_23) doesn't apply, on PA / DA with
//    the powerboat objective active, Rare sets a flag (word +8 bit 0x40) whose line is CHAN_50 ("...before
//    proceeding"), the same line as at the top floor. CHAN_49 was recorded for this moment ("Before you head inside I
//    need you to sink Killian's powerboat"): at that one call (822B8CE8) the name becomes CHAN_49.
// B. Killian's taunt list, Rooftops (pdz_restore_killian_list_Sun29Nov). His Jo speech list (killiantauntsolo, at his
//    character +0x3280; Killian = Rooftops script +0x8C8) has five nodes: 0 TAUNT_A, 1 TAUNT_C, 2 TAUNT_D (each with
//    three options all playing Jo's matching LV03_SPEECH_JO_A / C / D, then node 3), 3 TAUNT_ANGER (result 6, level
//    message 23: answered), 4 TAUNT_B (the header's no-answer node: result 6, message 36). The level update
//    (82345418) picks the opener with rand(1,3) over entry slots +0x14..+0x16 (nodes 0-2) 20 s into the fight, once.
//    So taunt B never opens and Jo's LV03_SPEECH_JO_B never plays, and TAUNT_TIMEOUT ("Nothing to say for
//    yourself?") is named nowhere. Restored: node 5 = TAUNT_B with Jo's JO_B on its options, then node 3 (as the
//    others); entry slot +0x17 = 5; the no-answer node 4 says TAUNT_TIMEOUT (its result and message stay Rare's:
//    message 36 still tightens his aim, and Rare's dispatcher then says TAUNT_B, so "Nothing to say for yourself?" is
//    followed by "Quit while you're still breathin'."). When Rare's timer picks the opener (his talk-now bit set),
//    one time in four the opener becomes node 5. Rare's gameplay effect (+0x1378: 1.0 quick answer, 0.4 none) and the
//    20 s timer are untouched.
// C. The Brothers' blinded lines, Trinity Infiltration (pdz_restore_brothers_blinded_Sun29Nov). A character caught by a
//    flashbang raises voice event 119, HIT_BLINDING_SOLO, and the game asks for <VOICE>_HIT_BLINDING_SOLO. clay.xsb and
//    virgil.xsb have no cue of that name, but their TAUNT_COMEBACK takes say the blinded lines every other voice says
//    there ("I can't see a damn thing!", "MY EYES!"). When the game asks for CLAY_ / VIRGIL_HIT_BLINDING_SOLO, it gets
//    CLAY_ / VIRGIL_TAUNT_COMEBACK.
// D. elite1's retreat line: nothing here. It is cue_fixes.cpp's G5 (since 22 Oct, pdz_fix_speech_names): the cue's
//    real name has a DEL byte (0x7F) for the second underscore, which the cue tables print as "RETREATSTEAM".
// E. Trinity Infiltration's scientist chat (pdz_restore_scientist_comeback_Sun29Nov). Two scientists at a console
//    chat by Rare's behaviour 822BDCF0 (task r3: +0x10 the character, +0x28 its task queue): the questioner picks
//    rand(1,7) from the table 82D34900 (questions, answers at +0x20) and says it; when it has ended (his queue's
//    channels 0x25 free) he sends the index to his partner, who says the answer. CONV_04 has a third recording, the
//    questioner's COMEBACK ("Anytime that machine wants, I'll show him who's the daddy."), which nothing plays. Here:
//    the cue lookups for CONV_04's question and answer, made inside that behaviour, tell us the two tasks; once the
//    answerer's channels 0x25 are free, the questioner (still in his chat behaviour, channels 2 and 0x25 free, as Rare
//    checks before a question) is given the comeback the way Rare gives a question: a speech task (821AE548: f1 1.0,
//    r6 4, r7 1) and a talky animation (8219BE08), pushed on his queue (8217F0F0).
// F. Dr Carroll after a mission restart (probe). After a pause-menu restart his task stays in state 0 (never meets
//    Jo). pdz_test_carroll_probe_Sun29Nov logs, once a second while his task is in state 0 and Jo is within 5 m, each
//    of state 0's conditions (822BD0C8-822BD1A4): the player he would pick, Rare's room-visibility test 82517410 and
//    the cutscene-held bit, the distance, the task bytes, and the meeting check 8252D048 with its parts (Rare's
//    player-slot list, each slot's +0x3C4 and that character's crosshair object +0x1F34). Reads and Rare's read-only
//    tests only.
#include "render/ultrawide_Mon30Nov.h"
#include "render/frame_rate_Fri04Dec.h"
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>
#include <rex/system/kernel_state.h>

#include "speech_polish_Sun29Nov.h"

REXCVAR_DEFINE_BOOL(pdz_restore_log_Sun29Nov, false, "Debug",
                    "Small restorations (Sun 29 Nov): a log line each time a restored line is asked for (and why)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_nightclub_radio_Sun29Nov, true, "Gameplay",
                    "Nightclub (Perfect / Dark Agent, as Rare made it): Jo's own radio reports before Chandra's replies "
                    "(LV01_SPEECH_JO_02 'I just spotted a power boat' before CHAN_48; JO_01 / JO_03 'Killian's "
                    "smuggling operation' before CHAN_03). Chandra waits for Jo's line. Off = Chandra alone, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_chan49_Sun29Nov, true, "Gameplay",
                    "Nightclub (Perfect / Dark Agent): at the club entrance, while the powerboat still floats, Chandra "
                    "says the reminder recorded for it (CHAN_49 'Before you head inside I need you to sink Killian's "
                    "powerboat') instead of the top floor's CHAN_50, which Rare plays there too. Off = CHAN_50 there")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_test_difficulty_log_Sun29Nov, 0, "Testing",
                     "TESTING TOOL (Sun 29 Nov): each new value logs the mission difficulty Rare's code reads "
                     "([82D6BFD8]+4: 0 Agent, 1 Secret Agent, 2 Perfect Agent, 3 Dark Agent) at the next sound asked for")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_test_difficulty_Sun29Nov, -1, "Testing",
                     "TESTING TOOL (Sun 29 Nov): each new value 0-3 writes the mission difficulty Rare's code reads "
                     "([82D6BFD8]+4) at the next sound asked for, so a scripted run can test Perfect Agent moments; the "
                     "level itself was loaded at the menu's difficulty. -1 = off")
    .range(-1, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_restore_killian_list_Sun29Nov, true, "Gameplay",
                    "Rooftops, Killian's taunt (Sun 29 Nov): his taunt B (\"Quit while you're still breathin'\") becomes a "
                    "fourth opener with Jo's recorded answers (LV03_SPEECH_JO_B), and when Jo doesn't answer he says his "
                    "recorded TAUNT_TIMEOUT (\"Nothing to say for yourself?\") before Rare's own TAUNT_B. Rare's timer (one "
                    "taunt, 20 s into the fight) and the effect on his aim are unchanged. Off = Rare's list")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_killian_opener_Sun29Nov, -1, "Testing",
                     "TESTING TOOL (Sun 29 Nov): Killian's taunt opener node when Rare's timer fires (0 A, 1 C, 2 D, 5 B "
                     "with the restored list); -1 = Rare's random pick (and our 1-in-4 B)")
    .range(-1, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_restore_brothers_blinded_Sun29Nov, true, "Gameplay",
                    "Trinity Infiltration, the Brothers (Sun 29 Nov): when a flashbang catches Clay or Virgil, he says his "
                    "recorded blinded line (filed by Rare as TAUNT_COMEBACK: \"I can't see a damn thing!\"); Rare asks for "
                    "HIT_BLINDING_SOLO, which their banks don't have, so he was silent. Off = silent, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_STRING(pdz_test_cue_resolve_Sun29Nov, "", "Testing",
                      "TESTING TOOL (Sun 29 Nov): a cue name (without XACT_SOUNDBANK_) looked up once through the game's own "
                      "cue-name lookup, with every alias of ours, on the next frame; the log says which cue it found (or "
                      "none in the loaded banks). Change the name to look up again")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_restore_scientist_comeback_Sun29Nov, true, "Gameplay",
                    "Trinity Infiltration, the scientists' chat (Sun 29 Nov): after \"What is it with all this Father crap?\" "
                    "and its answer, the scientist who asked says his recorded comeback (\"Anytime that machine wants, I'll "
                    "show him who's the daddy.\"). Off = the chat ends at the answer, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_scientist_conv_Sun29Nov, 0, "Testing",
                     "TESTING TOOL (Sun 29 Nov): the Trinity scientists' chat asks this question (1-7 of Rare's table "
                     "82D34900, 4 = CONV_04) instead of Rare's rand(1,7), and without Rare's wait between questions; 0 = "
                     "Rare's pick")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_test_scientists_where_Sun29Nov, false, "Testing",
                    "TESTING TOOL (Sun 29 Nov): in Trinity Infiltration, logs once (per new true) where the 23 characters "
                    "the level script gives a chat behaviour stand (script +0x6AC, 8 bytes apart) and their chat role")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_test_carroll_probe_Sun29Nov, false, "Testing",
                    "TESTING TOOL (Sun 29 Nov): in Trinity Infiltration, once a second while Dr Carroll's task waits to "
                    "meet Jo (state 0) and she is within 5 m, logs each of Rare's meeting conditions (read-only)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REX_EXTERN(sub_82517410); // character sees object, by rooms (character, object, 1) -> r3
REX_EXTERN(sub_8252D048); // a player's crosshair is on this character, in range (character, f1 range squared) -> r3
REX_EXTERN(sub_824AA9F0); // player-slot iterator: begin (iterator, 2, 0, 2)
REX_EXTERN(sub_824AAB10); // player-slot iterator: next (iterator)
REX_EXTERN(sub_8251EBD0); // a friend (character, other) -> r3

REXCVAR_DEFINE_INT32(pdz_test_mix_Sun29Nov, 0, "Testing",
                     "TESTING TOOL (Sun 29 Nov): each new non-zero value logs Rare's sound category table (the radio "
                     "queue's ducking), for comparing how lines are mixed")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_822BDCF0); // Trinity scientists' chat behaviour (r3 the task)
REX_EXTERN(sub_821784F0);        // allocate (r3 size) -> r3
REX_EXTERN(sub_821AE548);        // speech task ctor (r3 mem, r4 cue name, f1, r6, r7, r8, r9)
REX_EXTERN(sub_8219BE08);        // animation task ctor (r3 mem, r4 anim name, r5, r6..r9)
REX_EXTERN(sub_8217F0F0);        // push a task on a task queue (r3 queue, r4 task)
REX_EXTERN(sub_8217F928);        // a queue's channels are busy (r3 queue, r4 mask) -> r3
REX_EXTERN(__imp__sub_82345418); // Rooftops level script: update (r3 script)
REX_EXTERN(sub_82202D20); // cue reference (r3 = ref {char name[256]; cue}, r4 = name)
REX_EXTERN(sub_822014B8); // the radio queue: a line (r3 ref, f1 time to start, f2 delay, r6 priority, r7, r8)
REX_EXTERN(sub_822011B0); // a radio line playing (r3 0, r4 lane mask) -> r3
REX_EXTERN(sub_82201268); // a radio line queued (r3 0) -> r3

namespace
{
  constexpr uint32_t kSoundRefSize = 260;
  // Return addresses of the Nightclub flag handler's cue_name_to_ref calls.
  constexpr uint32_t kLrChan48 = 0x822B9704;     // CHAN_48 (bl at 822B9700)
  constexpr uint32_t kLrChan03 = 0x822B836C;     // CHAN_03 (bl at 822B8368)
  constexpr uint32_t kLrEntranceBoat = 0x822B8CEC; // word +8 bit 0x40: CHAN_50 at the club entrance (bl at 822B8CE8)
  // Return addresses of the handler's radio-queue calls for the same lines.
  constexpr uint32_t kLrQueueChan48 = 0x822B9720;   // bl at 822B971C
  constexpr uint32_t kLrQueueChan03 = 0x822B8388;   // bl at 822B8384
  constexpr uint32_t kLrQueueEntrance = 0x822B8D08; // bl at 822B8D04
  constexpr double kWaitS = 12.0;                    // time to start for the entrance reminder (Rare: 1 s)

  // The lead-in sequencer (game thread: the cue hook and the Swap).
  struct LeadIn
  {
    int phase = 0;              // 0 none, 1 Jo's line waits for a quiet radio, 2 Jo's line queued
    uint32_t jo = 0, chan = 0;  // guest cue names (Chandra's: Rare's own string in the exe)
    uint32_t skip_lr = 0;       // Rare's queue call to hold back
    double delay = 0.0;         // the handler's f2 for Chandra's line
    double volume = 1.0;        // the handler's f1
    int64_t since = 0, quiet_since = 0;
    bool heard_busy = false;
  };
  LeadIn g_lead;

  bool Log() { return REXCVAR_GET(pdz_restore_log_Sun29Nov); }

  // Our cue names in guest memory (the system heap, kept for the run).
  uint32_t GuestString(const char *s)
  {
    const uint32_t n = uint32_t(std::strlen(s)) + 1;
    const uint32_t a = REX_KERNEL_MEMORY()->SystemHeapAlloc(n);
    if (a)
    {
      std::memcpy(REX_KERNEL_MEMORY()->TranslateVirtual(a), s, n);
    }
    return a;
  }
  uint32_t Name(int which)
  {
    static uint32_t names[4] = {};
    static const char *const kNames[4] = {"XACT_SOUNDBANK_LV01_SPEECH_JO_02", "XACT_SOUNDBANK_LV01_SPEECH_JO_01",
                                          "XACT_SOUNDBANK_LV01_SPEECH_JO_03", "XACT_SOUNDBANK_LV01_SPEECH_CHAN_49"};
    if (!names[which])
    {
      names[which] = GuestString(kNames[which]);
    }
    return names[which];
  }
  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  uint32_t VoiceName(int which)
  {
    static uint32_t names[4] = {};
    static const char *const kNames[4] = {"XACT_SOUNDBANK_CLAY_TAUNT_COMEBACK", "XACT_SOUNDBANK_VIRGIL_TAUNT_COMEBACK",
                                          "XACT_SOUNDBANK_CLAY_FLASHBANG", "XACT_SOUNDBANK_VIRGIL_FLASHBANG"};
    if (!names[which])
    {
      names[which] = GuestString(kNames[which]);
    }
    return names[which];
  }
  // E: the scientists' chat (game thread).
  struct Chat
  {
    int state = 0; // 0 none, 1 CONV_04 asked, 2 answered (answer playing), 3 answer ended
    uint32_t asker = 0, answerer = 0; // their chat behaviour tasks
    int64_t since = 0;
  };
  Chat g_chat;
  uint32_t g_chat_cur = 0; // the chat behaviour task now running (inside 822BDCF0)
  const char *GuestText(const uint8_t *base, uint32_t a)
  {
    return a >= 0x10000u && a < 0x90000000u ? reinterpret_cast<const char *>(base + a) : "";
  }

  // Jo's line into the radio queue, as Rare queues Chandra's (same volume and second value the handler passes).
  bool QueueRadio(PPCContext &ctx, uint8_t *base, uint32_t name, double start_s, double delay_s, uint32_t priority,
                  uint32_t speaker = 0)
  {
    rex::CallFrame frame(ctx);
    const std::string zeros(kSoundRefSize, 0);
    const uint32_t ref = rex::ppc::stack_push(frame.ctx, base, zeros.data(), kSoundRefSize);
    frame.ctx.r3.u64 = ref;
    frame.ctx.r4.u64 = name;
    sub_82202D20(frame.ctx, base);
    uint32_t cue;
    std::memcpy(&cue, base + ref + 256, 4);
    if (cue == 0xFFFFFFFFu)
    {
      return false; // not in a loaded bank
    }
    frame.ctx.r3.u64 = ref;
    frame.ctx.f1.f64 = start_s;
    frame.ctx.f2.f64 = delay_s;
    frame.ctx.r6.u64 = priority;
    frame.ctx.r7.u64 = speaker; // (Sun 29 Nov polish: Jo's lines with Jo as speaker, as Rare queues its own Jo level lines)
    frame.ctx.r8.u64 = 0;
    sub_822014B8(frame.ctx, base);
    return true;
  }
} // namespace

bool PdzBrothersFlashbangAsked(int who); // boss_taunts_Sun29Nov.cpp
void PdzBrothersFbangCue(const uint8_t *base, const char *cue);
namespace
{
  // Night of Sun 29 Nov: a level start (a first load, a mission restart, a reload): the lead-in sequencer, the
  // scientists' chat and Killian's list forget the attempt before. From the hooks that use them (the game's thread).
  uint32_t g_restore_gen = 0;
  void KillianReset();
  void SyncLevel29()
  {
    const uint32_t gen = pdz::speech29::LevelGen();
    if (gen == g_restore_gen)
    {
      return;
    }
    g_restore_gen = gen;
    if (g_lead.phase != 0 && Log())
    {
      REXLOG_INFO("pdz_restore: Nightclub: a level start: the lead-in under way is dropped");
    }
    g_lead = LeadIn{};
    g_chat = Chat{};
    KillianReset();
  }
} // namespace
namespace restore29
{
  // cut_scenarios.cpp's hook on cue_name_to_ref (82202D20), before Rare's lookup: r4 = the name asked for.
  uint32_t CueName(PPCContext &ctx, uint8_t *base, uint32_t name)
  {
    const uint32_t lr = uint32_t(ctx.lr);
    if (static int32_t diff_set = -1; REXCVAR_GET(pdz_test_difficulty_Sun29Nov) != diff_set)
    {
      diff_set = REXCVAR_GET(pdz_test_difficulty_Sun29Nov);
      const uint32_t game = L32(base, 0x82D6BFD8);
      if (diff_set >= 0 && game >= 0x10000u && game < 0xF0000000u)
      {
        uint8_t *p = base + game + 4;
        p[0] = p[1] = p[2] = 0;
        p[3] = uint8_t(diff_set);
        REXLOG_INFO("pdz_test: difficulty set to {} (pdz_test_difficulty_Sun29Nov)", diff_set);
      }
    }
    if (static int32_t diff_seen = 0; REXCVAR_GET(pdz_test_difficulty_log_Sun29Nov) != diff_seen)
    {
      diff_seen = REXCVAR_GET(pdz_test_difficulty_log_Sun29Nov);
      const uint32_t game = L32(base, 0x82D6BFD8);
      REXLOG_INFO("pdz_test: difficulty (pdz_test_difficulty_log_Sun29Nov {}): {} (0 Agent, 1 Secret Agent, 2 Perfect Agent, 3 "
                  "Dark Agent)", diff_seen, game >= 0x10000u && game < 0xF0000000u ? int32_t(L32(base, game + 4)) : -1);
    }
    if (name >= 0x10000u && name < 0x90000000u && base[name + 15] != 0 &&
        std::memcmp(base + name, "XACT_SOUNDBANK_", 15) == 0)
    {
      // C (and D below): voice-event names with no cue of their own (a cheap first-letter test first: this hook sees
      // every cue asked for).
      const char *t = reinterpret_cast<const char *>(base + name + 15);
      if (const int forced = REXCVAR_GET(pdz_test_scientist_conv_Sun29Nov);
          t[0] == 'L' && g_chat_cur && forced > 0 && std::strncmp(t, "LV08_SPEECH_SCIENTIST_", 22) == 0 &&
          std::strstr(t, "_QUESTION") != nullptr)
      {
        // Testing: this question instead of Rare's pick; the pick byte (+0x7D) is what he sends his partner.
        base[g_chat_cur + 0x7D] = uint8_t(forced);
        name = L32(base, 0x82D34900 + 4 * uint32_t(forced));
        t = reinterpret_cast<const char *>(base + name + 15);
        REXLOG_INFO("pdz_test: the Trinity scientists' chat asks {} (pdz_test_scientist_conv_Sun29Nov)", t);
      }
      if (t[0] == 'L' && g_chat_cur && REXCVAR_GET(pdz_restore_scientist_comeback_Sun29Nov))
      {
        if (std::strcmp(t, "LV08_SPEECH_SCIENTIST_CONV_04_QUESTION") == 0)
        {
          g_chat = Chat{};
          g_chat.state = 1;
          g_chat.asker = g_chat_cur;
          g_chat.since = NowNs();
        }
        else if (std::strcmp(t, "LV08_SPEECH_SCIENTIST_CONV_04_ANSWER") == 0 && g_chat.state == 1 && g_chat_cur != g_chat.asker)
        {
          g_chat.state = 2;
          g_chat.answerer = g_chat_cur;
          g_chat.since = NowNs();
          if (Log())
          {
            REXLOG_INFO("pdz_restore: Trinity Infiltration: the scientists' CONV_04 (question, answer) is playing; the "
                        "comeback follows the answer (pdz_restore_scientist_comeback_Sun29Nov)");
          }
        }
      }
      if (t[0] == 'G' && std::strncmp(t, "GUNS_FBANG", 10) == 0)
      {
        PdzBrothersFbangCue(base, t); // (night of Sun 29 Nov: a real flashbang throw of a Brother)
      }
      if (t[0] == 'C' || t[0] == 'V')
      {
        const bool clay = std::strcmp(t, "CLAY_HIT_BLINDING_SOLO") == 0;
        if ((clay || std::strcmp(t, "VIRGIL_HIT_BLINDING_SOLO") == 0) && PdzBrothersFlashbangAsked(clay ? 1 : 0))
        {
          // (Night of Sun 29 Nov: our say for a real flashbang throw, boss_taunts_Sun29Nov.cpp: the same event's cue.)
          return VoiceName(clay ? 2 : 3);
        }
        if ((clay || std::strcmp(t, "VIRGIL_HIT_BLINDING_SOLO") == 0) && REXCVAR_GET(pdz_restore_brothers_blinded_Sun29Nov))
        {
          REXLOG_INFO("pdz_restore: Trinity Infiltration: {} is blinded (voice event 119): his recorded blinded line {} "
                      "(pdz_restore_brothers_blinded_Sun29Nov)",
                      clay ? "Clay" : "Virgil", clay ? "CLAY_TAUNT_COMEBACK" : "VIRGIL_TAUNT_COMEBACK");
          return VoiceName(clay ? 0 : 1);
        }
      }
    }
    if ((lr == kLrChan48 || lr == kLrChan03) && REXCVAR_GET(pdz_restore_nightclub_radio_Sun29Nov) && g_lead.phase == 0)
    {
      static std::mt19937 rng{std::random_device{}()};
      const int pick = lr == kLrChan48 ? 0 : ((rng() & 1) ? 1 : 2);
      g_lead = LeadIn{};
      g_lead.phase = 1;
      g_lead.jo = Name(pick);
      g_lead.chan = name;
      g_lead.skip_lr = lr == kLrChan48 ? kLrQueueChan48 : kLrQueueChan03;
      g_lead.delay = ctx.f31.f64;
      g_lead.volume = ctx.f30.f64;
      g_lead.since = NowNs();
      if (Log())
      {
        REXLOG_INFO("pdz_restore: Nightclub: Rare asks for Chandra's {} ({}, Perfect / Dark Agent): Jo's {} first, "
                    "then Chandra's (pdz_restore_nightclub_radio_Sun29Nov)",
                    GuestText(base, name), lr == kLrChan48 ? "the boathouse" : "the first enforcer's ID",
                    GuestText(base, g_lead.jo));
      }
    }
    else if (lr == kLrEntranceBoat && REXCVAR_GET(pdz_restore_chan49_Sun29Nov) &&
             std::strcmp(GuestText(base, name), "XACT_SOUNDBANK_LV01_SPEECH_CHAN_50") == 0)
    {
      REXLOG_INFO("pdz_restore: Nightclub: club entrance with the powerboat afloat: Chandra's CHAN_49 (recorded for this "
                  "moment) instead of CHAN_50 (pdz_restore_chan49_Sun29Nov)");
      return Name(3);
    }
    return name;
  }
} // namespace restore29

namespace restore29
{
  // cut_scenarios.cpp's hook on the radio queue (822014B8), before Rare's code: Chandra's reply that follows Jo's
  // restored line (and the entrance reminder) gets 12 s to start instead of 1, so it is not dropped while the line
  // before it plays.
  // True: Rare's call is held back (the sequencer queues the line later).
  bool QueueAdjust(PPCContext &ctx)
  {
    const uint32_t lr = uint32_t(ctx.lr);
    if (g_lead.phase == 1 && g_lead.skip_lr && lr == g_lead.skip_lr)
    {
      g_lead.skip_lr = 0;
      ctx.r3.u64 = 0;
      return true;
    }
    if (lr == kLrQueueEntrance && REXCVAR_GET(pdz_restore_chan49_Sun29Nov))
    {
      ctx.f1.f64 = kWaitS;
      if (Log())
      {
        REXLOG_INFO("pdz_restore: Nightclub: Chandra's reminder queued with {:.0f} s to start (Rare: 1 s), after the line before it",
                    kWaitS);
      }
    }
    return false;
  }

  // The frame's Swap (shadow_hooks.cpp), game thread.
  void OnSwap(PPCContext &ctx, uint8_t *base)
  {
    pdz::ultrawide::OnSwap(base); // Mon 30 Nov: the next frame's picture (16:9 or wide)
    pdz::framerate::OnSwap();     // Fri 4 Dec: the debug overlay's frame rate, the window's screen
    pdz::speech29::DuckTick(ctx, base); // Mon 30 Nov: pdz_fix_conversation_duck_hold_Mon30Nov's own release
    pdz::speech29::Frame(base); // Sun 29 Nov night: pdz_duck_log_Sun29Nov's sampler (one switch read when off)
    // Sun 29 Nov polish (test aid, log only): Rare's sound category table (82E67C48, 32 bytes each; the radio queue's
    // ducking sets them through 821FBF08 / 821FBE08), bytes +0x1C..+0x1F of each, on each new value.
    if (static int32_t mix_seen = 0; REXCVAR_GET(pdz_test_mix_Sun29Nov) != mix_seen)
    {
      mix_seen = REXCVAR_GET(pdz_test_mix_Sun29Nov);
      if (mix_seen != 0)
      {
        std::string line;
        for (uint32_t i = 0; i < 32; ++i)
        {
          const uint32_t c = 0x82E67C48 + 32 * i;
          line += fmt::format("{}{:02X}:{:02X}{:02X}{:02X}{:02X}", i ? " " : "", i, base[c + 0x1C], base[c + 0x1D], base[c + 0x1E], base[c + 0x1F]);
        }
        REXLOG_INFO("pdz_test: mix {} (category: +0x1C..+0x1F): {}", mix_seen, line);
      }
    }
    if (static std::string seen; REXCVAR_GET(pdz_test_cue_resolve_Sun29Nov) != seen)
    {
      seen = REXCVAR_GET(pdz_test_cue_resolve_Sun29Nov);
      if (!seen.empty())
      {
        const std::string full = "XACT_SOUNDBANK_" + seen;
        rex::CallFrame frame(ctx);
        const std::string zeros(kSoundRefSize, 0);
        const uint32_t ref = rex::ppc::stack_push(frame.ctx, base, zeros.data(), kSoundRefSize);
        const uint32_t str = rex::ppc::stack_push(frame.ctx, base, full.c_str(), uint32_t(full.size() + 1));
        frame.ctx.r3.u64 = ref;
        frame.ctx.r4.u64 = str;
        sub_82202D20(frame.ctx, base);
        const char *found = reinterpret_cast<const char *>(base + ref);
        std::string kept(found, strnlen(found, 255));
        for (char &c : kept)
        {
          c = (c == 0x7F) ? '#' : c; // (a DEL byte, as in G5's name, shown as #)
        }
        REXLOG_INFO("pdz_test: cue lookup '{}' (pdz_test_cue_resolve_Sun29Nov): name after our aliases '{}', {}", seen, kept,
                    L32(base, ref + 256) == 0xFFFFFFFFu ? "NOT in a loaded bank" : "found in a loaded bank");
      }
    }
    if (static bool where_seen = false; REXCVAR_GET(pdz_test_scientists_where_Sun29Nov) != where_seen)
    {
      where_seen = REXCVAR_GET(pdz_test_scientists_where_Sun29Nov);
      const uint32_t a = L32(base, 0x82D6BFD8 + 0x1C); // (as carroll_orders_Sat28Nov.cpp finds it)
      const uint32_t b = Guest(a) ? L32(base, a + 0x2D8) : 0;
      const uint32_t script = Guest(b) ? L32(base, b + 0x74) : 0;
      if (where_seen && Guest(script) && L32(base, script) == 0x8209EB00)
      {
        static constexpr int kRole[23] = {0, 5, 15, 6, 16, 0, 0, 0, 3, 13, 0, 0, 4, 14, 0, -1, -1, -1, -1, -1, -1, -1, -1};
        for (uint32_t i = 0; i < 23; ++i)
        {
          const uint32_t who = L32(base, script + 0x6AC + 8 * i);
          if (!Guest(who))
          {
            continue;
          }
          float pos[3];
          for (int k = 0; k < 3; ++k)
          {
            const uint32_t w = L32(base, who + 48 + 4 * k);
            std::memcpy(&pos[k], &w, 4);
          }
          const uint32_t top = L32(base, who + 0x18D4 + 4); // (the first task the char_add_task list holds, if any)
          REXLOG_INFO("pdz_test: Trinity chat character {} (script +0x{:X}) {:08X} at ({:.0f} {:.0f} {:.0f}), role {} (1/3/5 "
                      "asks, above 10 answers; -1 = not read); hidden word {:08X} (0x10 = hidden), +0x187C {:08X}, task list "
                      "+0x18D4: {:08X} {:08X} {:08X}",
                      i, 0x6AC + 8 * i, who, pos[0], pos[1], pos[2], kRole[i], L32(base, who + 6272), L32(base, who + 0x187C),
                      L32(base, who + 0x18D4), top, Guest(top) ? L32(base, top) : 0);
        }
      }
      else if (where_seen)
      {
        REXLOG_INFO("pdz_test: Trinity chat characters: not in Trinity Infiltration (no level script: {:08X} {:08X} {:08X}, "
                    "vtable {:08X})", a, b, script, Guest(script) ? L32(base, script) : 0);
      }
    }
  }

  // The lead-in sequencer, after the Nightclub script's update (Sun 29 Nov polish: the game's own thread, not the
  // Swap's: Jo is the speaker of her line now).
  void LeadTick(PPCContext &ctx, uint8_t *base)
  {
    SyncLevel29();
    if (g_lead.phase == 0)
    {
      return;
    }
    const int64_t now = NowNs();
    bool busy;
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = 0;
      frame.ctx.r4.u64 = 0xFF;
      sub_822011B0(frame.ctx, base);
      busy = (frame.ctx.r3.u32 & 0xFF) != 0;
      frame.ctx.r3.u64 = 0;
      sub_82201268(frame.ctx, base);
      busy = busy || (frame.ctx.r3.u32 & 0xFF) != 0;
    }
    const double waited = double(now - g_lead.since) * 1e-9;
    if (busy)
    {
      g_lead.heard_busy = true;
      g_lead.quiet_since = 0;
    }
    else if (!g_lead.quiet_since)
    {
      g_lead.quiet_since = now;
    }
    const bool quiet = !busy && now - g_lead.quiet_since > 300'000'000LL; // 0.3 s of a quiet radio
    if (g_lead.phase == 1 && (quiet || waited > 15.0))
    {
      const uint32_t jo = L32(base, 0x82E3C3E4);
      const bool ok = QueueRadio(ctx, base, g_lead.jo, kWaitS, 0.0, 0, Guest(jo) ? jo : 0);
      REXLOG_INFO("pdz_restore: Nightclub: Jo's {} {} ({:.1f} s after Rare asked for Chandra's {})", GuestText(base, g_lead.jo),
                  ok ? "queued" : "NOT in a loaded bank", waited, GuestText(base, g_lead.chan));
      g_lead.phase = 2;
      g_lead.since = now;
      g_lead.heard_busy = false;
      g_lead.quiet_since = 0;
    }
    else if (g_lead.phase == 2 && ((g_lead.heard_busy && quiet) || waited > 6.0))
    {
      // (After Jo's line, or 6 s at most: her lines are 4 s. Chandra's then has 12 s to start in her lane, so a line
      // Rare queues meanwhile delays it instead of dropping it.)
      QueueRadio(ctx, base, g_lead.chan, std::max(g_lead.volume, kWaitS), g_lead.delay, 0);
      if (Log())
      {
        REXLOG_INFO("pdz_restore: Nightclub: Chandra's {} queued after Jo's line ({:.1f} s later)", GuestText(base, g_lead.chan),
                    waited);
      }
      g_lead = LeadIn{};
    }
  }
} // namespace restore29

// ---- B. Killian's taunt list ----
namespace
{
  constexpr uint32_t kKillianOfScript = 0x8C8, kJoList = 0x3280, kEntryNode = 0x3292, kAiFlags = 0x187C;
  constexpr uint32_t kTalkNow = 0x01000000;
  constexpr uint32_t kHeader = 0x28, kNode = 0x50;
  uint32_t g_killian_list = 0;   // the list we patched (patched once per list and level start)
  bool g_killian_taunt_seen = false;
  uint32_t KillianName(int which)
  {
    static uint32_t names[3] = {};
    static const char *const kNames[3] = {"XACT_SOUNDBANK_LV03_SPEECH_KILLIAN_TAUNT_B", "XACT_SOUNDBANK_LV03_SPEECH_JO_B",
                                          "XACT_SOUNDBANK_LV03_SPEECH_KILLIAN_TAUNT_TIMEOUT"};
    if (!names[which])
    {
      names[which] = GuestString(kNames[which]);
    }
    return names[which];
  }
  void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  }
  bool LineIs(const uint8_t *base, uint32_t list, uint32_t node, const char *tail)
  {
    const uint32_t line = L32(base, list + kHeader + kNode * node + 8);
    if (!Guest(line))
    {
      return false;
    }
    const char *t = reinterpret_cast<const char *>(base + line);
    const size_t n = strnlen(t, 96), m = std::strlen(tail);
    return n >= m && std::memcmp(t + n - m, tail, m) == 0;
  }
  // Killian's list, checked to be Rare's killiantauntsolo as shipped, gets node 5 and the new no-answer line.
  void PatchKillianList(uint8_t *base, uint32_t list)
  {
    if (LineIs(base, list, 4, "KILLIAN_TAUNT_TIMEOUT") && LineIs(base, list, 5, "KILLIAN_TAUNT_B") && base[list + 0x17] == 5)
    {
      REXLOG_INFO("pdz_restore: Rooftops: Killian's list {:08X} still carries our node 5 and TAUNT_TIMEOUT (the level start kept "
                  "the list): nothing to do",
                  list);
      return;
    }
    if (!LineIs(base, list, 0, "KILLIAN_TAUNT_A") || !LineIs(base, list, 1, "KILLIAN_TAUNT_C") ||
        !LineIs(base, list, 2, "KILLIAN_TAUNT_D") || !LineIs(base, list, 3, "KILLIAN_TAUNT_ANGER") ||
        !LineIs(base, list, 4, "KILLIAN_TAUNT_B"))
    {
      REXLOG_INFO("pdz_restore: Rooftops: Killian's list {:08X} is not the one Rare shipped: left as it is", list);
      return;
    }
    const uint32_t n0 = list + kHeader, n5 = list + kHeader + kNode * 5, n4 = list + kHeader + kNode * 4;
    std::memcpy(base + n5, base + n0, kNode); // node A's shape: three options to node 3
    base[n5 + 0] = 5;
    base[n5 + 1] = 0;
    base[n5 + 2] = 0;
    base[n5 + 3] = 0x7F;
    S32(base, n5 + 8, KillianName(0));
    for (uint32_t k = 0; k < 3; ++k)
    {
      S32(base, n5 + 0x14 + 20 * k + 4, KillianName(1));
      base[n5 + 0x14 + 20 * k + 10] = 3;
    }
    S32(base, n4 + 8, KillianName(2)); // the no-answer node's line (result 6, message 36 stay)
    base[list + 0x17] = 5;            // the free entry slot
    REXLOG_INFO("pdz_restore: Rooftops: Killian's list {:08X}: node 5 = TAUNT_B -> Jo's LV03_SPEECH_JO_B -> TAUNT_ANGER; the "
                "no-answer node says TAUNT_TIMEOUT (pdz_restore_killian_list_Sun29Nov)",
                list);
  }
} // namespace

namespace
{
  void KillianReset()
  {
    g_killian_list = 0;
    g_killian_taunt_seen = false;
  }
} // namespace

// The Rooftops level update: after it, Killian's list is patched once, and when Rare's 20 s timer has just picked the
// opener (his talk-now bit), one time in four it becomes node 5 (taunt B).
REX_HOOK_RAW(sub_82345418)
{
  const uint32_t script = ctx.r3.u32;
  __imp__sub_82345418(ctx, base);
  SyncLevel29();
  if (!REXCVAR_GET(pdz_restore_killian_list_Sun29Nov) || !Guest(script))
  {
    return;
  }
  const uint32_t killian = L32(base, script + kKillianOfScript);
  if (!Guest(killian))
  {
    return;
  }
  const uint32_t list = L32(base, killian + kJoList);
  if (Guest(list) && list != g_killian_list)
  {
    g_killian_list = list;
    g_killian_taunt_seen = false;
    PatchKillianList(base, list);
  }
  if (Log())
  {
    // Rare's timer conditions (8234657C): flag 37 set (fight started), 46 clear (fight over), 38 clear (taunted), lane
    // 0 of the radio quiet, more than 20 s since script +0x448; and the level-failed bit 82E426F8 bit 2.
    static int64_t last = 0;
    const int64_t now = NowNs();
    if (now - last > 2'000'000'000LL)
    {
      last = now;
      const uint32_t flags = L32(base, script + 0x3EC);
      const uint32_t w4 = Guest(flags) ? L32(base, flags + 4) : 0;
      double stamp;
      uint64_t bits = (uint64_t(L32(base, script + 0x448)) << 32) | L32(base, script + 0x44C);
      std::memcpy(&stamp, &bits, 8);
      uint32_t clock_bits = L32(base, 0x82E2F334);
      float clock;
      std::memcpy(&clock, &clock_bits, 4);
      REXLOG_INFO("pdz_restore: Rooftops: Killian's taunt timer: fight started (flag 37) {}, fight over (46) {}, taunted (38) {}, "
                  "level failed bit {}, {:.1f} s since +0x448; his talk-now {}",
                  (w4 >> 5) & 1, (w4 >> 14) & 1, (w4 >> 6) & 1, (base[0x82E426F8] >> 1) & 1, double(clock) - stamp,
                  (L32(base, killian + kAiFlags) >> 24) & 1);
    }
  }
  const bool talk = (L32(base, killian + kAiFlags) & kTalkNow) != 0;
  if (talk && !g_killian_taunt_seen)
  {
    g_killian_taunt_seen = true;
    static std::mt19937 rng{std::random_device{}()};
    const int forced = REXCVAR_GET(pdz_test_killian_opener_Sun29Nov);
    const int rare = base[killian + kEntryNode];
    const bool b = forced >= 0 ? forced == 5 : (rng() % 4) == 3;
    if (forced >= 0)
    {
      base[killian + kEntryNode] = uint8_t(forced);
    }
    else if (b && base[list + 0x17] == 5)
    {
      base[killian + kEntryNode] = 5;
    }
    REXLOG_INFO("pdz_restore: Rooftops: Killian's taunt starts (Rare's 20 s timer): Rare picked node {}, opener now node {} "
                "({}){}",
                rare, int(base[killian + kEntryNode]),
                base[killian + kEntryNode] == 5 ? "TAUNT_B, restored" : "Rare's",
                forced >= 0 ? " (pdz_test_killian_opener_Sun29Nov)" : "");
  }
  else if (!talk)
  {
    g_killian_taunt_seen = false; // (re-armed: Rare taunts once a fight; a new talk-now would be a new taunt)
  }
}

// ---- E. The scientists' chat ----
namespace
{
  uint32_t Call(PPCContext &ctx, uint8_t *base, void (*fn)(PPCContext &, uint8_t *), uint32_t r3, uint32_t r4)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = r3;
    frame.ctx.r4.u64 = r4;
    fn(frame.ctx, base);
    return frame.ctx.r3.u32;
  }
  bool QueueBusy(PPCContext &ctx, uint8_t *base, uint32_t queue, uint32_t mask)
  {
    return (Call(ctx, base, sub_8217F928, queue, mask) & 0xFF) != 0;
  }
  // The comeback on the questioner's queue, as Rare gives a question (822BE558-822BE6CC).
  bool GiveComeback(PPCContext &ctx, uint8_t *base, uint32_t queue)
  {
    static uint32_t name = 0;
    if (!name)
    {
      name = GuestString("XACT_SOUNDBANK_LV08_SPEECH_SCIENTIST_CONV_04_COMEBACK");
    }
    const uint32_t mem = Call(ctx, base, sub_821784F0, 0x60, 0);
    if (!mem)
    {
      return false;
    }
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = mem;
      frame.ctx.r4.u64 = name;
      frame.ctx.f1.f64 = 1.0;
      frame.ctx.r6.u64 = 4;
      frame.ctx.r7.u64 = 1;
      frame.ctx.r8.u64 = 0;
      frame.ctx.r9.u64 = 0;
      sub_821AE548(frame.ctx, base);
      Call(ctx, base, sub_8217F0F0, queue, frame.ctx.r3.u32);
    }
    static std::mt19937 rng{std::random_device{}()};
    static constexpr uint32_t kTalky[3] = {0x82092438, 0x82092460, 0x82092488}; // talking_pistol_talky1-3
    const uint32_t anim = Call(ctx, base, sub_821784F0, 0x58, 0);
    if (anim)
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = anim;
      frame.ctx.r4.u64 = kTalky[rng() % 3];
      frame.ctx.r5.u64 = 2;
      frame.ctx.r6.u64 = 0;
      frame.ctx.r7.u64 = 0;
      frame.ctx.r8.u64 = 0;
      frame.ctx.r9.u64 = 0;
      sub_8219BE08(frame.ctx, base);
      Call(ctx, base, sub_8217F0F0, queue, frame.ctx.r3.u32);
    }
    return true;
  }
} // namespace

REX_HOOK_RAW(sub_822BDCF0)
{
  const uint32_t task = ctx.r3.u32;
  if (const int forced = REXCVAR_GET(pdz_test_scientist_conv_Sun29Nov); forced > 0 && Guest(task))
  {
    // Testing: Rare's wait between questions (+0x78, compared with the time since +0x60) to nothing (the question is
    // swapped in the cue hook).
    uint32_t zero = 0;
    std::memcpy(base + task + 0x78, &zero, 4);
  }
  if (Log() && Guest(task))
  {
    // Where the chat pairs are (the first tick of each chat task).
    static std::vector<uint32_t> seen;
    if (std::find(seen.begin(), seen.end(), task) == seen.end() && seen.size() < 64)
    {
      seen.push_back(task);
      const uint32_t who = L32(base, task + 0x10);
      float pos[3] = {};
      for (int k = 0; k < 3 && Guest(who); ++k)
      {
        const uint32_t w = L32(base, who + 48 + 4 * k);
        std::memcpy(&pos[k], &w, 4);
      }
      REXLOG_INFO("pdz_restore: Trinity Infiltration: a scientists' chat task {:08X} ticks: character {:08X} at ({:.0f} "
                  "{:.0f} {:.0f}), role {} (1/3/5 asks, above 10 answers)",
                  task, who, pos[0], pos[1], pos[2], int(base[task + 0x7C]));
    }
  }
  SyncLevel29();
  g_chat_cur = task;
  __imp__sub_822BDCF0(ctx, base);
  g_chat_cur = 0;
  if (g_chat.state < 2 || !REXCVAR_GET(pdz_restore_scientist_comeback_Sun29Nov))
  {
    if (g_chat.state == 1 && NowNs() - g_chat.since > 30'000'000'000LL)
    {
      g_chat = Chat{}; // the answer never came
    }
    return;
  }
  const double waited = double(NowNs() - g_chat.since) * 1e-9;
  if (waited > 15.0)
  {
    REXLOG_INFO("pdz_restore: Trinity Infiltration: the scientists' CONV_04 comeback dropped ({}: {:.0f} s)",
                g_chat.state == 2 ? "the answer did not end in their chat" : "the questioner left his chat", waited);
    g_chat = Chat{};
    return;
  }
  const uint32_t queue = L32(base, task + 0x28);
  if (!Guest(queue))
  {
    return;
  }
  if (g_chat.state == 2 && task == g_chat.answerer && !QueueBusy(ctx, base, queue, 0x25))
  {
    g_chat.state = 3; // the answer has ended
  }
  else if (g_chat.state == 3 && task == g_chat.asker && !QueueBusy(ctx, base, queue, 2) && !QueueBusy(ctx, base, queue, 0x25))
  {
    const bool ok = GiveComeback(ctx, base, queue);
    REXLOG_INFO("pdz_restore: Trinity Infiltration: the scientist who asked CONV_04 says his comeback "
                "LV08_SPEECH_SCIENTIST_CONV_04_COMEBACK{} (pdz_restore_scientist_comeback_Sun29Nov)",
                ok ? "" : ": NOT given (no memory)");
    g_chat = Chat{};
  }
}

// ---- F. The Carroll restart probe ----
namespace restore29
{
  // carroll_orders_Sat28Nov.cpp's hook on Carroll's task update (822BCE90), before it runs.
  void CarrollProbe(PPCContext &ctx, uint8_t *base, uint32_t task)
  {
    if (!REXCVAR_GET(pdz_test_carroll_probe_Sun29Nov) || L32(base, task + 0x58) != 0)
    {
      return;
    }
    static int64_t last = 0;
    const int64_t now = NowNs();
    if (now - last < 1'000'000'000LL)
    {
      return;
    }
    const uint32_t carroll = L32(base, task + 0x10);
    const uint32_t p1 = L32(base, 0x82E3C3E4);
    if (!Guest(carroll) || !Guest(p1))
    {
      return;
    }
    auto pos = [&](uint32_t o, int k) {
      const uint32_t w = L32(base, o + 48 + 4 * k);
      float f;
      std::memcpy(&f, &w, 4);
      return double(f);
    };
    auto d2 = [&](uint32_t o) {
      const double dx = pos(o, 0) - pos(carroll, 0), dy = pos(o, 1) - pos(carroll, 1), dz = pos(o, 2) - pos(carroll, 2);
      return dx * dx + dy * dy + dz * dz;
    };
    const uint32_t p2 = L32(base, p1 + 0x1A88);
    const uint32_t r25 = Guest(p2) && d2(p2) < d2(p1) ? p2 : p1;
    if (d2(r25) > 250000.0)
    {
      return;
    }
    last = now;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = carroll;
    frame.ctx.r4.u64 = r25;
    frame.ctx.r5.u64 = 1;
    sub_82517410(frame.ctx, base);
    const uint32_t sees = frame.ctx.r3.u32 & 0xFF;
    frame.ctx.r3.u64 = carroll;
    frame.ctx.f1.f64 = 3.4e38;
    sub_8252D048(frame.ctx, base);
    const uint32_t meets = frame.ctx.r3.u32 & 0xFF;
    frame.ctx.r3.u64 = carroll;
    frame.ctx.r4.u64 = r25;
    sub_8251EBD0(frame.ctx, base);
    const uint32_t mate = frame.ctx.r3.u32 & 0xFF;
    // Rare's slot walk as 8252D048 makes it (iterator at r1+0x50 there: vtable 820900B4, begin (it, 2, 0, 2); current
    // +0xC, end +0x10).
    std::string slots;
    {
      uint8_t zeros[0x40] = {};
      const uint32_t it = rex::ppc::stack_push(frame.ctx, base, zeros, sizeof zeros);
      S32(base, it, 0x820900B4);
      frame.ctx.r3.u64 = it;
      frame.ctx.r4.u64 = 2;
      frame.ctx.r5.u64 = 0;
      frame.ctx.r6.u64 = 2;
      sub_824AA9F0(frame.ctx, base);
      for (int n = 0; n < 8; ++n)
      {
        const uint32_t cur = L32(base, it + 0xC), end = L32(base, it + 0x10);
        if (cur == end || cur == 0)
        {
          break;
        }
        const uint32_t obj = L32(base, cur + 0x3C4);
        uint32_t who = 0;
        if (Guest(obj))
        {
          const uint32_t cls = L32(base, obj + 8);
          who = Guest(cls) && (L32(base, cls) & 4) ? obj : 0;
        }
        slots += fmt::format(" [slot {:08X}: +0x3C4 {:08X}, character {:08X}{}, its +0x1F34 {:08X}{}]", cur, obj, who,
                             who == p1 ? " (= Jo)" : "", Guest(who) ? L32(base, who + 0x1F34) : 0,
                             Guest(who) && L32(base, who + 0x1F34) == carroll ? " (= Carroll)" : "");
        frame.ctx.r3.u64 = it;
        sub_824AAB10(frame.ctx, base);
      }
    }
    const uint32_t game = L32(base, 0x82D6BFD8);
    const uint32_t aim = L32(base, p1 + 0x1F34);
    REXLOG_INFO("pdz_test: carroll probe (state 0, pdz_test_carroll_probe_Sun29Nov): Jo {:08X}, next player {:08X}, picked "
                "{:08X} at {:.1f} m; sees by rooms (82517410) {}, picked +0x40 {:08X} (0x00100000 = held by a cutscene), "
                "rooms Carroll {:08X} picked {:08X}; task +0x78 {:02X} +0x7A {:02X} +0x7C {:02X}; game +0x20 {:08X} +0x28 "
                "{:08X}; friend {}; Jo's +0x1F34 {:08X}{} +0xFF8 {}; meeting check (8252D048) {}; slots:{}",
                p1, p2, r25, std::sqrt(d2(r25)) / 100.0, sees, L32(base, r25 + 0x40), L32(base, carroll + 0x354),
                L32(base, r25 + 0x354), int(base[task + 0x78]), int(base[task + 0x7A]), int(base[task + 0x7C]),
                Guest(game) ? L32(base, game + 0x20) : 0, Guest(game) ? L32(base, game + 0x28) : 0, mate, aim,
                aim == carroll ? " (= Carroll)" : (Guest(aim) && L32(base, aim + 0x5C) == carroll ? " (a part of Carroll)" : ""),
                int32_t(L32(base, p1 + 0xFF8)), meets, slots.empty() ? " none" : slots);
  }
} // namespace restore29

// The Nightclub's level script update (vtable 8209D57C +0x0C): Rare's update, then the lead-in sequencer.
REX_EXTERN(__imp__sub_822AE948);
REX_HOOK_RAW(sub_822AE948)
{
  __imp__sub_822AE948(ctx, base);
  restore29::LeadTick(ctx, base);
}
