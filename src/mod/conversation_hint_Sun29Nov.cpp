// Sun 29 Nov (night): Chandra's unused tutorial line for Rare's three-way prompt, CHAN_01_GEN_CONVERSATION_HINT
// (3 takes: "Remember what Jack taught you? If people are friendly, charm them. If they're confused, bluff them. And
// if they're nervous, threaten them."), as the hint for the game's first conversation.
//
// Order: (1) Chandra's hint, (2) Rare's conversation as it is (the character's opening line, whose tone tells the
// right choice), (3) Rare's prompt.
// When: the Subway mechanic's conversation. He starts Rare's conversation task (update 821E1B48) himself when he sees
// Jo. On the task's first frames (its state 0, before the walk-up, the gun rule and his opening line), with Jo
// empty-handed, the task is held: its update is not run. Chandra's line waits for his current mutter and a quiet
// radio, goes through the radio queue as Rare queues her lines, and when the radio is quiet again the task runs on
// from its start. The prompt's answer time (Rare's timer starts only when the prompt shows: a reminder after 9 s, the
// fail line after 18 s) is untouched. Once per mission.
// A player who never got the hint at the mechanic (a small file in the user data root remembers that it was said)
// gets it the same way at the first conversation prompt of the Mansion (the intercom, the radio, the voice check),
// where Chandra is still on the radio, before that conversation's opening line.
// Nothing else changes: Rare's list, labels, lines, timer and results are untouched.
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_BOOL(pdz_restore_conversation_hint_Sun29Nov, true, "Gameplay",
                    "Conversation hint (Sun 29 Nov): at the game's first three-way conversation, the Subway mechanic's, "
                    "Chandra says her recorded hint for it once (CHAN_01_GEN_CONVERSATION_HINT: \"If people are friendly, "
                    "charm them. If they're confused, bluff them. And if they're nervous, threaten them.\") before the "
                    "prompt shows; the prompt waits for her. A player who never got it there hears it at the Mansion's "
                    "first conversation instead. Once per mission. Off = no hint, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_conversation_hint_again_Sun29Nov, false, "Testing",
                    "TESTING TOOL (Sun 29 Nov): the Mansion's conversation hint plays even when the hint was already "
                    "said at the Subway mechanic (the file in the user data root is ignored)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_82202D20); // cue reference (r3 = ref {char name[256]; cue}, r4 = name)
REX_EXTERN(sub_822014B8); // the radio queue: a line (r3 ref, f1 time to start, f2 delay, r6 priority, r7 speaker, r8)
REX_EXTERN(sub_822011B0); // a radio line playing (r3 0, r4 lane mask) -> r3
REX_EXTERN(sub_82201268); // a radio line queued (r3 0) -> r3
REX_EXTERN(sub_8254BC28); // "this character holds a weapon" (r3 character) -> r3

namespace
{
  constexpr uint32_t kSubwayVtable = 0x820A6030, kMansionVtable = 0x820A3BD0;
  constexpr uint32_t kLevelClock = 0x82E2F334; // the level's clock (float seconds), as the scripts read it
  constexpr uint32_t kSoundRefSize = 260;
  // Rare's conversation task (update 821E1B48).
  constexpr uint32_t kTaskCharacter = 0x10, kTaskState = 0x38, kTaskPlayer = 0x68;
  constexpr uint32_t kCharAlert = 0x186C, kCharSpeechBusy = 0x3194;

  struct Hint
  {
    int phase = 0;        // 0 none, 1 waits for a quiet radio, 2 Chandra's line queued / playing
    uint32_t task = 0;    // the conversation task held
    int64_t since = 0, quiet_since = 0;
    bool heard_busy = false;
    uint32_t done_script = 0; // said in this run of this level script
    float last_clock = 0.0f;
    int said_before = -1; // the file: -1 not read, 0 no, 1 yes
  };
  Hint g;

  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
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
  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  uint32_t LevelScript(const uint8_t *base)
  {
    const uint32_t a = L32(base, 0x82D6BFD8 + 0x1C);
    const uint32_t b = Guest(a) ? L32(base, a + 0x2D8) : 0;
    return Guest(b) ? L32(base, b + 0x74) : 0;
  }
  std::filesystem::path SaidFile()
  {
    auto *rt = rex::Runtime::instance();
    return (rt ? rt->user_data_root() : std::filesystem::path()) / "conversation_hint_Sun29Nov.txt";
  }
  bool SaidBefore()
  {
    if (g.said_before < 0)
    {
      std::error_code ec;
      g.said_before = std::filesystem::exists(SaidFile(), ec) ? 1 : 0;
    }
    return g.said_before == 1;
  }
  void RememberSaid()
  {
    if (g.said_before == 1)
    {
      return;
    }
    g.said_before = 1;
    std::ofstream file(SaidFile());
    file << "Chandra's conversation hint was said at the Subway mechanic or the Mansion (PDZ Restored).\n";
  }
  bool RadioBusy(PPCContext &ctx, uint8_t *base)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = 0;
    frame.ctx.r4.u64 = 0xFF;
    sub_822011B0(frame.ctx, base);
    bool busy = (frame.ctx.r3.u32 & 0xFF) != 0;
    frame.ctx.r3.u64 = 0;
    sub_82201268(frame.ctx, base);
    return busy || (frame.ctx.r3.u32 & 0xFF) != 0;
  }
  // Chandra's line into the radio queue, as Rare queues her lines (the radio's own speaker).
  bool QueueHint(PPCContext &ctx, uint8_t *base)
  {
    static uint32_t name = 0;
    if (!name)
    {
      static const char kName[] = "XACT_SOUNDBANK_CHAN_01_GEN_CONVERSATION_HINT";
      name = REX_KERNEL_MEMORY()->SystemHeapAlloc(sizeof(kName));
      if (!name)
      {
        return false;
      }
      std::memcpy(REX_KERNEL_MEMORY()->TranslateVirtual(name), kName, sizeof(kName));
    }
    rex::CallFrame frame(ctx);
    const std::string zeros(kSoundRefSize, 0);
    const uint32_t ref = rex::ppc::stack_push(frame.ctx, base, zeros.data(), kSoundRefSize);
    frame.ctx.r3.u64 = ref;
    frame.ctx.r4.u64 = name;
    sub_82202D20(frame.ctx, base);
    if (L32(base, ref + 256) == 0xFFFFFFFFu)
    {
      return false; // not in a loaded bank
    }
    frame.ctx.r3.u64 = ref;
    frame.ctx.f1.f64 = 12.0; // time to start
    frame.ctx.f2.f64 = 0.0;
    frame.ctx.r6.u64 = 0;
    frame.ctx.r7.u64 = 0;
    frame.ctx.r8.u64 = 0;
    sub_822014B8(frame.ctx, base);
    return true;
  }
} // namespace

namespace convos29
{
  // Once a frame (the Swap, game thread): a level clock that ran back = a new run of a mission.
  void HintFrame(const uint8_t *base)
  {
    const float clock = LF(base, kLevelClock);
    if (clock + 1.0f < g.last_clock)
    {
      g.done_script = 0;
      g.phase = 0;
    }
    g.last_clock = clock;
  }

  // lab_cut_content.cpp's hook on Rare's conversation task update (821E1B48), before Rare's code. True = the task is
  // held this frame (Chandra's hint comes before its prompt): Rare's update is not run.
  bool HoldConversation(PPCContext &ctx, uint8_t *base, uint32_t task)
  {
    if (!REXCVAR_GET(pdz_restore_conversation_hint_Sun29Nov) || !Guest(task))
    {
      g.phase = 0;
      return false;
    }
    const uint32_t character = L32(base, task + kTaskCharacter);
    if (g.phase != 0)
    {
      if (task != g.task)
      {
        return false;
      }
      const int64_t now = NowNs();
      const double waited = double(now - g.since) * 1e-9;
      if (!Guest(character) || (L32(base, character + kCharAlert) & 0x20))
      {
        REXLOG_INFO("pdz_convos: hint: the character was alerted while Chandra's hint was due: Rare's task runs on");
        g.phase = 0;
        return false;
      }
      const bool busy = RadioBusy(ctx, base);
      if (busy)
      {
        g.heard_busy = true;
        g.quiet_since = 0;
      }
      else if (!g.quiet_since)
      {
        g.quiet_since = now;
      }
      const bool quiet = !busy && now - g.quiet_since > 300'000'000LL; // 0.3 s of a quiet radio
      if (g.phase == 1)
      {
        // (his own speech: the mutter he may be in the middle of; Rare's state 9 reads the same word)
        const bool talking = L32(base, character + kCharSpeechBusy) != 0;
        if ((!quiet || talking) && waited < 10.0)
        {
          return true;
        }
        if (!quiet || talking || !QueueHint(ctx, base))
        {
          REXLOG_INFO("pdz_convos: hint: Chandra's CHAN_01_GEN_CONVERSATION_HINT not said ({}): Rare's conversation starts now",
                      talking ? "the character kept talking for 10 s" : quiet ? "not in a loaded bank" : "the radio stayed busy for 10 s");
          g.phase = 0;
          return false;
        }
        RememberSaid();
        REXLOG_INFO("pdz_convos: hint: Chandra's CHAN_01_GEN_CONVERSATION_HINT queued on the radio ({:.1f} s after Rare's "
                    "conversation task started); the conversation waits for her (pdz_restore_conversation_hint_Sun29Nov)",
                    waited);
        g.phase = 2;
        g.since = now;
        g.heard_busy = false;
        g.quiet_since = 0;
        return true;
      }
      // phase 2: until her line has played (it is 8-12 s), or 3 s if it never started, or 16 s at most
      if ((g.heard_busy && quiet) || (!g.heard_busy && waited > 3.0) || waited > 16.0)
      {
        REXLOG_INFO("pdz_convos: hint: Chandra's line {} after {:.1f} s: Rare's conversation starts now (opening line, then "
                    "the prompt with its whole answer time)",
                    g.heard_busy ? "ended" : "never started", waited);
        g.phase = 0;
        return false;
      }
      return true;
    }
    // Is this the start of Rare's task (state 0: before the walk-up, the gun rule and the opening line)?
    if (base[task + kTaskState] != 0 || !Guest(character) || (L32(base, character + kCharAlert) & 0x20))
    {
      return false;
    }
    const uint32_t script = LevelScript(base);
    if (!Guest(script) || g.done_script == script)
    {
      return false;
    }
    const uint32_t vtable = L32(base, script);
    const bool subway = vtable == kSubwayVtable, mansion = vtable == kMansionVtable;
    if (!subway && !mansion)
    {
      return false;
    }
    if (subway && character != L32(base, script + 0x38)) // script slot 6: the mechanic
    {
      return false;
    }
    if (mansion && SaidBefore() && !REXCVAR_GET(pdz_test_conversation_hint_again_Sun29Nov))
    {
      g.done_script = script; // (said at the mechanic on this profile: nothing here)
      return false;
    }
    // Jo empty-handed (with a gun out Rare's task says "put the gun away" first; the hint then comes when she has).
    const uint32_t player = L32(base, task + kTaskPlayer);
    if (!Guest(player))
    {
      return false;
    }
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = player;
      sub_8254BC28(frame.ctx, base);
      if (frame.ctx.r3.u32 != 0)
      {
        return false;
      }
    }
    g.done_script = script;
    g.phase = 1;
    g.task = task;
    g.since = NowNs();
    g.quiet_since = 0;
    g.heard_busy = false;
    REXLOG_INFO("pdz_convos: hint: {}: Rare's conversation task starts (task {:08X}, character {:08X}), Jo empty-handed: held "
                "for Chandra's hint",
                subway ? "Subway, the mechanic" : "Mansion", task, character);
    return true;
  }
} // namespace convos29
