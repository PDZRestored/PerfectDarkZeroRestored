// Sun 29 Nov (night): the Subway mechanic and the Trinity Infiltration "Father" consoles, two of Rare's shipped
// three-way conversations (the Jo-AI conversation task 821E1740 and the CommsRing 82151F48, as the Mansion intercom).
//
// What Rare built (read in the TU3 image and the level packages):
//   - Trinity Infiltration: three "personnel consoles" (hackable props, Interact slot -> level special message 4 with
//     the area 0 R&R / 1 Biohabitats / 2 Archaeology). The level script's handler 822C5EB0 (case 4) starts the talk on a
//     hidden voice character (script +0x81C / +0x82C / +0x824, a remote speaker like the Mansion's intercom guard) while
//     that area's "scientists moved" bit is clear (flags [script +0x3EC] +4: 0x40 / 0x80 / 0x100). The right answer
//     sends message 0x12 / 0x13 / 0x14 (the area's scientists walk off), a wrong one 0x16 (the alarm).
//
// This file: a log of those steps (pdz_convos_log_Sun29Nov), for proving the conversations in a run.
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

REXCVAR_DEFINE_BOOL(pdz_convos_log_Sun29Nov, false, "Debug",
                    "Conversations (Sun 29 Nov): a log line when Rare's conversation task starts, when the three-way "
                    "prompt shows, for each Subway mechanic / Trinity console line asked for, and for the Trinity "
                    "console messages")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82151F48); // show the CommsRing (script, id left, id up, id right, target, speaker)
REX_EXTERN(__imp__sub_821E1740); // Jo-AI conversation task: ctor (memory, r4)
REX_EXTERN(__imp__sub_822C5EB0); // the Trinity Infiltration script: message handler (script, .., r6 sender, r8 message)

namespace
{
  bool Log() { return REXCVAR_GET(pdz_convos_log_Sun29Nov); }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
} // namespace

namespace convos29
{
  // cut_scenarios.cpp's hook on cue_name_to_ref (82202D20): r4 = the name asked for. Log only, no change.
  void CueName(const uint8_t *base, uint32_t name, uint32_t lr)
  {
    if (!Log() || !Guest(name))
    {
      return;
    }
    const char *s = reinterpret_cast<const char *>(base + name);
    if (std::strncmp(s, "XACT_SOUNDBANK_LV0", 18) != 0)
    {
      return;
    }
    if (std::strstr(s, "LV08_SPEECH_FATHER") || std::strstr(s, "LV08_SPEECH_JO_0") || std::strstr(s, "LV02_SPEECH_WORKER") ||
        std::strstr(s, "LV02_SPEECH_JO_0"))
    {
      REXLOG_INFO("pdz_convos: line asked for: {} (from {:08X})", s + 15, lr);
    }
  }
} // namespace convos29

namespace pdz::speech29
{
  void ConversationPrompt(); // speech_polish_Sun29Nov.cpp (Mon 30 Nov: pdz_fix_conversation_duck_hold_Mon30Nov)
}
REX_HOOK_RAW(sub_82151F48)
{
  pdz::speech29::ConversationPrompt();
  // (Rare's conversation task calls this every frame while its prompt is up: one line per showing.)
  static uint32_t last_speaker = 0;
  static std::chrono::steady_clock::time_point last_call{};
  const auto now = std::chrono::steady_clock::now();
  const bool again = ctx.r8.u32 == last_speaker && now - last_call < std::chrono::seconds(1);
  last_call = now;
  last_speaker = ctx.r8.u32;
  if (Log() && !again)
  {
    REXLOG_INFO("pdz_convos: PROMPT SHOWN (Rare's 82151F48): script {:08X}, labels {:X} / {:X} / {:X}, target {:08X}, speaker "
                "{:08X} (from {:08X})",
                ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, uint32_t(ctx.lr));
  }
  __imp__sub_82151F48(ctx, base);
}

REX_HOOK_RAW(sub_821E1740)
{
  if (Log())
  {
    REXLOG_INFO("pdz_convos: Rare's conversation task made (821E1740): task {:08X}, r4 {} (from {:08X})", ctx.r3.u32, ctx.r4.u32,
                uint32_t(ctx.lr));
  }
  __imp__sub_821E1740(ctx, base);
}

REX_HOOK_RAW(sub_822C5EB0)
{
  const uint32_t script = ctx.r3.u32, msg = ctx.r8.u32, sender = ctx.r6.u32;
  uint8_t type = 0, number = 0, arg = 0;
  bool ours = false;
  if (Log() && Guest(msg) && Guest(script))
  {
    type = base[msg + 1], number = base[msg + 2], arg = base[msg + 3];
    ours = type == 8 && (number == 4 || (number >= 0x12 && number <= 0x16) || number == 0x19);
  }
  uint32_t before = 0;
  if (ours)
  {
    const uint32_t flags = L32(base, script + 0x3EC);
    before = Guest(flags) ? L32(base, flags + 4) : 0;
  }
  __imp__sub_822C5EB0(ctx, base);
  if (ours)
  {
    static const char *const kWhat[] = {"console used (A)", "", "", "", "", "", "", "", "", "", "", "", "", "",
                                        "R&R scientists move", "Biohabitats scientists move", "Archaeology scientists move",
                                        "walk-in volume (Agent)", "wrong answer: alarm", "", "", "Data Thief hack finished"};
    const uint32_t flags = L32(base, script + 0x3EC);
    const uint32_t after = Guest(flags) ? L32(base, flags + 4) : 0;
    const uint32_t voice[3] = {L32(base, script + 0x81C), L32(base, script + 0x82C), L32(base, script + 0x824)};
    REXLOG_INFO("pdz_convos: Trinity message {:#x} arg {} ({}), sender {:08X}: moved bits (R&R 0x40, Bio 0x80, Arch 0x100) "
                "{:03X} -> {:03X}; Carroll's area {}; voice characters {:08X} / {:08X} / {:08X}, their words +0x187C {:08X} / "
                "{:08X} / {:08X}",
                number, arg, kWhat[number - 4], sender, before & 0x1C0, after & 0x1C0, L32(base, script + 0x3FC), voice[0],
                voice[1], voice[2], Guest(voice[0]) ? L32(base, voice[0] + 0x187C) : 0,
                Guest(voice[1]) ? L32(base, voice[1] + 0x187C) : 0, Guest(voice[2]) ? L32(base, voice[2] + 0x187C) : 0);
  }
}

// ---- Subway: the mechanic (character 'lor1', level script slot 6 = script +0x38) ----
REX_EXTERN(__imp__sub_82362808); // the Subway level script: update (r3 script)
REX_EXTERN(__imp__sub_82367190); // the Subway level script: conversation result (script, manager, character, result)
REX_EXTERN(sub_8254BC28);        // "this character holds a weapon" (r3 character) -> r3

namespace
{
  float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = L32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
} // namespace

namespace pdz::animsnd
{
  void WatchSlots(PPCContext &ctx, uint8_t *base, uint32_t owner); // sounds_Wed25Nov.cpp (pdz_snd_mechanic_typing_Mon30Nov)
}
REX_HOOK_RAW(sub_82362808)
{
  const uint32_t script = ctx.r3.u32;
  __imp__sub_82362808(ctx, base);
  if (Guest(script) && Guest(L32(base, script + 0x38)))
  {
    PPCContext c2 = ctx;
    pdz::animsnd::WatchSlots(c2, base, L32(base, script + 0x38)); // Mon 30 Nov: the mechanic's typing sound
  }
  if (!Log() || !Guest(script))
  {
    return;
  }
  static int frames = 0;
  static uint32_t last_word = 0xFFFFFFFFu;
  const uint32_t him = L32(base, script + 0x38);
  const uint32_t word = Guest(him) ? L32(base, him + 0x187C) : 0;
  if (++frames % 120 != 0 && word == last_word)
  {
    return;
  }
  last_word = word;
  const uint32_t jo = L32(base, 0x82E3C3E4);
  if (!Guest(him) || !Guest(jo))
  {
    REXLOG_INFO("pdz_convos: Subway: the mechanic's slot (script {:08X} +0x38) is {:08X}; Jo {:08X}", script, him, jo);
    return;
  }
  rex::CallFrame frame(ctx);
  frame.ctx.r3.u64 = jo;
  sub_8254BC28(frame.ctx, base);
  const bool armed = frame.ctx.r3.u32 != 0;
  const float dx = LF(base, him + 48) - LF(base, jo + 48), dy = LF(base, him + 52) - LF(base, jo + 52),
              dz = LF(base, him + 56) - LF(base, jo + 56);
  const uint32_t flags = L32(base, script + 0x3EC);
  REXLOG_INFO("pdz_convos: Subway: the mechanic {:08X} at ({:.0f} {:.0f} {:.0f}), {:.1f} m from Jo ({:.0f} {:.0f} {:.0f}); "
              "health {:.2f}, hidden word {:08X}; word +0x187C {:08X} (sees Jo 0x00400000 {}, talk over 0x80000000 {}); "
              "alert word +0x186C {:08X}; stimuli {:08X} {:08X}; list +0x3280 {:08X}; Jo {}; lifter bit 0x40 {}",
              him, LF(base, him + 48), LF(base, him + 52), LF(base, him + 56), std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0f,
              LF(base, jo + 48), LF(base, jo + 52), LF(base, jo + 56), LF(base, him + 120), L32(base, him + 6272), word,
              (word & 0x00400000u) ? "yes" : "no", (word & 0x80000000u) ? "yes" : "no", L32(base, him + 0x186C),
              L32(base, him + 0x1874), L32(base, him + 0x1878), L32(base, him + 0x3280), armed ? "ARMED" : "empty-handed",
              Guest(flags) && (L32(base, flags + 4) & 0x40) ? "set" : "clear");
}

REX_HOOK_RAW(sub_82367190)
{
  if (Log())
  {
    REXLOG_INFO("pdz_convos: Subway: conversation ended: character {:08X}, result {} (3 = the right answer: he reprograms the "
                "lifter; 1 = failed)",
                ctx.r5.u32, ctx.r6.u32);
  }
  __imp__sub_82367190(ctx, base);
}
// ---- Trinity Infiltration: test tools for the personnel consoles ----
REXCVAR_DEFINE_INT32(pdz_test_trinity_console_Sun29Nov, 0, "Testing",
                     "TESTING TOOL (Sun 29 Nov): each new value 1-3 sends Rare's own Interact trigger (825178B0, what the "
                     "A press on a usable prop runs) to a Trinity Infiltration personnel console with player 1 as the "
                     "user: 1 R&R, 2 Biohabitats, 3 Archaeology. 0 = off")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REX_EXTERN(sub_825178B0); // a prop's trigger (prop, user, trigger number): 3 = Interact

namespace convos29
{
  // Once a frame (the Swap, game thread). With the log on: the object player 1's A press would use (player +0x1A30,
  // stored by Rare's prompt routine) whenever it changes, and in Trinity Infiltration the three consoles' state.
  void TestFrame(PPCContext &ctx, uint8_t *base)
  {
    const int32_t want = REXCVAR_GET(pdz_test_trinity_console_Sun29Nov);
    static int32_t sent = 0;
    if (!Log() && want == sent)
    {
      return;
    }
    const uint32_t jo = L32(base, 0x82E3C3E4);
    const uint32_t a = L32(base, 0x82D6BFD8 + 0x1C);
    const uint32_t manager = Guest(a) ? L32(base, a + 0x2D8) : 0;
    const uint32_t script = Guest(manager) ? L32(base, manager + 0x74) : 0;
    if (!Guest(jo) || !Guest(script))
    {
      return;
    }
    if (Log())
    {
      static uint32_t last_target = 0xFFFFFFFFu;
      const uint32_t target = L32(base, jo + 0x1A30);
      if (target != last_target)
      {
        last_target = target;
        if (Guest(target))
        {
          REXLOG_INFO("pdz_convos: player 1's A target (+0x1A30) is now {:08X} (vtable {:08X}, at {:.0f} {:.0f} {:.0f}, word "
                      "+0x40 {:08X}); Jo at ({:.0f} {:.0f} {:.0f})",
                      target, L32(base, target), LF(base, target + 48), LF(base, target + 52), LF(base, target + 56),
                      L32(base, target + 0x40), LF(base, jo + 48), LF(base, jo + 52), LF(base, jo + 56));
        }
        else
        {
          REXLOG_INFO("pdz_convos: player 1's A target (+0x1A30) is now none");
        }
      }
    }
    if (L32(base, script) != 0x8209EB00u) // the Trinity Infiltration script
    {
      return;
    }
    const uint32_t props = L32(base, manager + 8);
    if (!Guest(props))
    {
      return;
    }
    static const uint32_t kSlot[3] = {0xC4, 0xCC, 0xD4};
    static const char *const kArea[3] = {"R&R", "Biohabitats", "Archaeology"};
    if (Log())
    {
      static uint32_t last_words[3] = {1, 1, 1};
      for (int i = 0; i < 3; ++i)
      {
        const uint32_t prop = L32(base, props + kSlot[i]);
        const uint32_t word = Guest(prop) ? L32(base, prop + 0x40) : 0;
        if (word != last_words[i])
        {
          last_words[i] = word;
          if (Guest(prop))
          {
            REXLOG_INFO("pdz_convos: Trinity console {} ({}): prop {:08X} at ({:.0f} {:.0f} {:.0f}), word +0x40 {:08X} (0x800 "
                        "usable, 0x2000 hackable, 0x200 cleared by a use)",
                        i + 1, kArea[i], prop, LF(base, prop + 48), LF(base, prop + 52), LF(base, prop + 56), word);
          }
        }
      }
    }
    if (want != sent)
    {
      sent = want;
      if (want >= 1 && want <= 3)
      {
        const uint32_t prop = L32(base, props + kSlot[want - 1]);
        if (Guest(prop))
        {
          REXLOG_INFO("pdz_test: Trinity console {} ({}): Rare's Interact trigger sent to prop {:08X} with player 1 as the user "
                      "(pdz_test_trinity_console_Sun29Nov)",
                      want, kArea[want - 1], prop);
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = prop;
          frame.ctx.r4.u64 = jo;
          frame.ctx.r5.u64 = 3;
          sub_825178B0(frame.ctx, base);
        }
      }
    }
  }
} // namespace convos29
