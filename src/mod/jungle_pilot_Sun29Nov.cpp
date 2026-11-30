// The Jungle's captured pilot (Eagle Two), Sun 29 Nov 2026.
//
// A. The "pilot down" line (pdz_fix_jungle_pilot_down_Sun29Nov). Carrington's LV10_SPEECH_CARRINGTON_04 ("our pilot's
//    down") plays when word2 bit 0x1000 of the Jungle script is newly set (its consequences, 823169B0). Two level
//    messages set it, both from a character's "Destroyed" trigger in the level data:
//      - {8, 13} from the captured pilot s31capturedpilot (handler 82313814): a player as the killer gives
//        CARRINGTON_03 ("You killed our pilot!", bit 0x800), anyone else CARRINGTON_04 and fails objective 2 (0x400);
//      - {8, 38} from Eagle One's pilot at the landing zone, s30pilot1 (823138A0): the same test, toggling the bits.
//    A "Destroyed" trigger can be sent for a character who is not dead. With the switch on, either message is dropped
//    when its sender (r5, the character whose trigger it is) is a character with health left; a real death goes
//    through as Rare made it. Every {8, 11 / 13 / 23 / 38 / 43} is logged with its sender and instigator.
//
// B. Orders after his rescue (pdz_pilot_orders_Sun29Nov) and the jetpack choice (pdz_pilot_choice_Sun29Nov).
//    His task is the escort task (class 820A2298, update 8230A2F8; variant +0x64 = 4; +0x38 state; +0x60 rescued;
//    +0x74 message bits; +0x48 the time of his last line). Rare's states used: 5 = follow Jo (his own walk-up and his
//    lines every 30 s; bit 3 of +0x74, set by message 23 when Jo boards the jetpack, makes him send {8, 43}, say
//    PILOT_07 through the level and walk to pad 0x6CF, then state 8, his hold for good). Ours: 12, an empty slot of
//    his state table (states above 11 skip the switch; Rare's combat above it still runs).
//      - The prompt (Rare's CommsRing, through ally_talk_Sun29Nov.cpp as Dr Carroll's): LEFT HOLD, UP FOLLOW, the right
//        slot empty. It shows from his rescue on (state 5, our 12, or after Rare's jetpack hold while Jo is not in the
//        jetpack) while Jo's crosshair is green on him (Rare's colour test) within 15 m, nobody speaking, no fight near, no cutscene
//        (if Rare's colour test does not make him green, him under her crosshair, not red); it hides 0.3 s after.
//      - The exchange: Rare's conversation task on him with our list: Jo's LV10_SPEECH_JO_03 (hold) / _04 (follow),
//        his TROOPER2_AFFIRMATIVE (the bank picks the take).
//      - HOLD parks his task in 12 (he looks at Jo and stays); FOLLOW gives back Rare's state 5.
//      - Orders stick: a fight is Rare's sub-task on top of his task; the state stays 12, so the hold is there when
//        the fight is over. If bit 3 (the jetpack) comes while he holds, he is handed to Rare's state 5 at once so
//        Rare's own hold line and walk happen.
//      - The choice: after Rare's jetpack hold (state 8), while Jo is not in the jetpack, FOLLOW gives back state 5
//        (Rare's following, as if she had not taken it) and HOLD parks him. Jo boarding again:
//        Rare's pieces of his hold branch again: the level's "PILOT_07 said" bit changes (the level's consequences say
//        PILOT_07), Rare's walk to pad 0x6CF and look at 0x6D4, state 8.
//
// Test tool pdz_test_pilot_Sun29Nov ("action[,tag]", once per new value): captors (the game's kill on the four
// escort-task captors), clear (the game's kill on everyone else within 60 m of Jo), goto (Jo 2.5 m from the pilot on her side of him, aimed at him), bring (the pilot 1.2 m behind Jo, Jo
// aimed at him), board / exit (Rare's mount on the nearest jetpack / Rare's exit ask), kill (the game's kill on the
// pilot: part A's real death).
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "ally_talk_Sun29Nov.h"
#include "speech_polish_Sun29Nov.h"
#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_fix_jungle_pilot_down_Sun29Nov, true, "Gameplay",
                    "Jungle (Sun 29 Nov): Carrington's \"our pilot's down\" only for a pilot who has died. The level's "
                    "'pilot destroyed' messages are dropped when the pilot they come from is alive")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pilot_orders_Sun29Nov, true, "Gameplay",
                    "Jungle (Sun 29 Nov): orders for the rescued pilot. With Jo's crosshair green on him: D-pad LEFT "
                    "HOLD (Jo's recorded \"Hold position\", he stays), UP FOLLOW (\"Follow me\", Rare's own following). "
                    "He answers with his recorded acknowledgement. Off = Rare's game")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pilot_choice_Sun29Nov, true, "Gameplay",
                    "Jungle (Sun 29 Nov): after the pilot stays back at the jetpack (Rare's hold), while Jo is not in the "
                    "jetpack he takes orders again: FOLLOW and he follows her as if she had not taken it. Boarding the "
                    "jetpack again sends him back to his spot with his own line. Off = Rare's hold for good")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pilot_log_Sun29Nov, false, "Debug",
                    "Jungle pilot (Sun 29 Nov): log his task's state changes and why the prompt is not up (every 2 s)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_test_pilot_Sun29Nov, "", "Testing",
                      "TESTING TOOL (Sun 29 Nov, Jungle): \"action[,tag]\", once per new value: captors (kill the four "
                      "captors), goto (Jo 2.5 m from the pilot on her side of him, aimed at him), bring (the pilot 1.2 m behind Jo), "
                      "board / exit (Rare's mount on the nearest jetpack / Rare's exit), kill (kill the pilot)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_8230A2F8); // the Jungle escort task's update (r3 task)
REX_EXTERN(sub_8217F928);        // a queue's channels are busy (queue, mask) -> r3
REX_EXTERN(sub_822011B0);        // a radio line playing (0, lane mask) -> r3
REX_EXTERN(sub_8252DE88);        // the game's kill (character, killer, 5, 1)
REX_EXTERN(sub_825AD148);        // move a character (character, &position, 0)
REX_EXTERN(sub_825AD3B0);        // set a human's look (character, f1 pitch, f2 yaw, radians)
REX_EXTERN(sub_8266A8E8);        // mount: (controller, character, seat, flag) -> bool
REX_EXTERN(sub_8266ADE0);        // ask a seat's exit: (controller, seat) -> bool
REX_EXTERN(sub_8216A5D8);        // an AI pad by its number (number) -> pad
REX_EXTERN(sub_821784F0);        // small task memory (bytes)
REX_EXTERN(sub_821A3438);        // go-to-pad task (memory, pad, hurry, 0, 0, 0)
REX_EXTERN(sub_821A14A0);        // look-at-point task (memory, &point, 1, 0, 0)
REX_EXTERN(sub_8217F0F0);        // push a task on a task queue (queue, task)
REX_EXTERN(sub_8254E1C0);        // Rare's crosshair colour (viewer, object under the crosshair) -> 0 / 1 red / 2 green

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kAiClock = 0x82E2F334, kPlayerOne = 0x82E3C3E4;
  constexpr uint32_t kScriptVtable = 0x820A21F4, kEscortVtable = 0x820A2298;
  constexpr uint32_t kGuardVtable = 0x820C45A0, kVehicleVtable = 0x820CA9E0, kJetpackCtrlVtable = 0x820CABC0;
  constexpr uint32_t kPosition = 48, kHealth = 120, kViewYaw = 0x1670, kParent = 0x5C, kHidden = 6272;
  constexpr uint32_t kEvents = 0x1874, kAlert = 0x186C, kScheduler = 0x18D4, kJoSpeaking = 0x1EA0, kSpeaking = 0x3194;
  constexpr uint32_t kStackTop = 1320; // a character's task stack: the task on top
  constexpr uint32_t kPropController = 0x364;
  // the escort task
  constexpr uint32_t kTaskCharacter = 0x10, kTaskQueue = 0x28, kTaskState = 0x38, kTaskLineAt = 0x48, kTaskRescued = 0x60;
  constexpr uint32_t kTaskVariant = 0x64, kTaskBits = 0x74;
  constexpr uint32_t kStFollow = 5, kStRareHold = 8, kStHold = 12; // 12: an empty slot of Rare's table (8208F480)
  constexpr uint32_t kBitJetpack = 0x8;
  constexpr uint32_t kSaidHoldLine = 0x00200000; // script word4: PILOT_07 said (set by {8, 43}, 82314484)
  // ours
  constexpr uint32_t kIdHold = 0x5A5A0011, kIdFollow = 0x5A5A0012;
  constexpr uint8_t kResHold = 0x21, kResFollow = 0x22, kResNone = 0x2F; // never 1 (Rare's "fail")

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    v = _byteswap_ulong(v);
    std::memcpy(base + a, &v, 4);
  }
  inline float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = L32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  inline void SF(uint8_t *base, uint32_t a, float f)
  {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    S32(base, a, v);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }
  inline bool Log() { return REXCVAR_GET(pdz_pilot_log_Sun29Nov); }
  float Now(const uint8_t *base) { return LF(base, kAiClock); }

  uint32_t Call(PPCContext &ctx, uint8_t *base, PPCFunc *f, uint64_t a, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = a;
    frame.ctx.r4.u64 = b;
    frame.ctx.r5.u64 = c;
    frame.ctx.r6.u64 = d;
    f(frame.ctx, base);
    return frame.ctx.r3.u32;
  }

  uint32_t Script(const uint8_t *base)
  {
    const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
    const uint32_t b = Ok(base, a + 0x2D8, 4) ? L32(base, a + 0x2D8) : 0;
    const uint32_t s = Ok(base, b + 0x74, 4) ? L32(base, b + 0x74) : 0;
    return Ok(base, s, 0x900) && L32(base, s) == kScriptVtable ? s : 0;
  }
  uint32_t Jo(const uint8_t *base)
  {
    const uint32_t jo = L32(base, kPlayerOne);
    return Ok(base, jo, 0x3300) ? jo : 0;
  }
  float Dist(const uint8_t *base, uint32_t a, uint32_t b)
  {
    const float dx = LF(base, a + kPosition) - LF(base, b + kPosition), dy = LF(base, a + kPosition + 4) - LF(base, b + kPosition + 4),
                dz = LF(base, a + kPosition + 8) - LF(base, b + kPosition + 8);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  bool CutscenePlaying(const uint8_t *base)
  {
    const uint32_t player = L32(base, kGame + 68);
    return Ok(base, player, 16) && L32(base, player + 12) == 3;
  }
  uint32_t ConversationCount(const uint8_t *base)
  {
    const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
    return Ok(base, a + 0x2F9, 1) ? base[a + 0x2F9] : 0;
  }
  // The jetpack a character sits on (his parent is a vehicle prop whose controller is a jetpack's), or 0.
  uint32_t JetpackOf(const uint8_t *base, uint32_t c)
  {
    const uint32_t prop = Ok(base, c, kParent + 4) ? L32(base, c + kParent) : 0;
    if (!Ok(base, prop, kPropController + 4) || L32(base, prop) != kVehicleVtable)
    {
      return 0;
    }
    const uint32_t ctrl = L32(base, prop + kPropController);
    return Ok(base, ctrl, 0x400) && L32(base, ctrl) == kJetpackCtrlVtable ? ctrl : 0;
  }

  enum class Order
  {
    kNone,
    kHold,
  };

  struct State
  {
    uint32_t list = 0;
    uint32_t task = 0, pilot = 0, script = 0;
    uint32_t captors[4] = {};
    float last_tick = -1e9f, status_at = -1e9f;
    uint32_t last_state = 0xFFFFFFFFu;
    bool rescued_seen = false, rare_hold_seen = false, riding = false, fighting = false;
    Order order = Order::kNone;
    // the prompt
    bool shown = false;
    float green_at = -1e9f, sight_at = -1e9f, fight_at = -1e9f, jo_hurt_at = -1e9f, cooldown_until = -1e9f;
    float jo_health = -1.0f;
    bool sight = false, fight = false, last_his = false;
    uint32_t last_colour = 0xFFFFFFFFu;
    const char *why_not = "";
    // the conversation
    uint32_t conv = 0;
    float conv_started = -1e9f, conv_seen = -1e9f;
    pdz::allytalk::Saved saved;
    bool talk_over = false;
    uint32_t talk_result = 0;
    // the test tool
    std::string tool_seen;
  };
  State g;

  bool Build(uint8_t *base)
  {
    if (g.list)
    {
      return true;
    }
    if (!pdz::allytalk::SetLabel(kIdHold, "HOLD") || !pdz::allytalk::SetLabel(kIdFollow, "FOLLOW"))
    {
      return false;
    }
    using pdz::allytalk::Slot;
    g.list = pdz::allytalk::BuildList(base, "XACT_SOUNDBANK_TROOPER2_AFFIRMATIVE",
                                      Slot{kIdHold, "XACT_SOUNDBANK_LV10_SPEECH_JO_03", kResHold},
                                      Slot{kIdFollow, "XACT_SOUNDBANK_LV10_SPEECH_JO_04", kResFollow}, Slot{});
    return g.list != 0;
  }

  uint32_t Queue(const uint8_t *base, uint32_t task)
  {
    const uint32_t q = L32(base, task + kTaskQueue);
    return Ok(base, q, 0x1200) ? q : 0;
  }
  void SetState(uint8_t *base, uint32_t task, uint32_t st) { S32(base, task + kTaskState, st); }

  void Hide(PPCContext &ctx, uint8_t *base, const char *why)
  {
    if (!g.shown)
    {
      return;
    }
    g.shown = false;
    if (g.script && Script(base) == g.script)
    {
      pdz::allytalk::HidePrompt(ctx, base, g.script);
    }
    REXLOG_INFO("pdz_pilot_orders: prompt hidden ({})", why);
  }

  void GiveHold(PPCContext &ctx, uint8_t *base, uint32_t jo, const char *why)
  {
    pdz::allytalk::ClearQueue(ctx, base, Queue(base, g.task));
    pdz::allytalk::LookAt(ctx, base, Queue(base, g.task), jo);
    SetState(base, g.task, kStHold);
    g.order = Order::kHold;
    REXLOG_INFO("pdz_pilot_orders: HOLD: his task parked in state 12 (he stays and looks at Jo), {:.1f} m from her ({})",
                Dist(base, g.pilot, jo) / 100.0f, why);
  }
  void GiveFollow(PPCContext &ctx, uint8_t *base, const char *why)
  {
    pdz::allytalk::ClearQueue(ctx, base, Queue(base, g.task));
    SetState(base, g.task, kStFollow);
    g.order = Order::kNone;
    // Sun 29 Nov polish: his pace as Rare sets it before his following (state 4, 8230A9A0: tuning entry 0x6D); Rare's
    // jetpack hold had set the walk (0x6C), so after it he only walked.
    const float pace = pdz::allytalk::SetMovePace(ctx, base, g.pilot, 0x6D);
    REXLOG_INFO("pdz_pilot_orders: FOLLOW: his task in Rare's state 5 (his own following), his pace Rare's 0x6D ({:.2f}) ({})", pace,
                why);
  }

  // Rare's jetpack hold again (Jo boards after FOLLOW or HOLD), with Rare's own pieces as his state 5's hold branch
  // uses them (8230AE34-8230AF60): the level's "PILOT_07 said" bit (word4 0x00200000) changes, so the level's
  // consequences (82315BA0, given the changed bits) say RESCUED_PILOT_07 on him; Rare's go-to-pad task to his pad 0x6CF
  // (821A3438, hurry 1) and his look at pad 0x6D4 (821A14A0) go on his queue; his task goes to state 8, Rare's hold.
  // (Message 43 itself only sets that bit, and the bit is set already after the first hold.)
  void RareHoldAgain(PPCContext &ctx, uint8_t *base, const char *why)
  {
    const uint32_t q = Queue(base, g.task);
    pdz::allytalk::ClearQueue(ctx, base, q);
    pdz::allytalk::SetMovePace(ctx, base, g.pilot, 0x6C); // (as Rare's hold branch: 8230AEB8, tuning entry 0x6C)
    const uint32_t words = g.script ? L32(base, g.script + 0x3EC) : 0;
    if (Ok(base, words, 0x14))
    {
      S32(base, words + 0x10, L32(base, words + 0x10) ^ kSaidHoldLine);
    }
    const uint32_t pad = Call(ctx, base, sub_8216A5D8, 0x6CF), face = Call(ctx, base, sub_8216A5D8, 0x6D4);
    const uint32_t m = q && Ok(base, pad, 0x70) ? Call(ctx, base, sub_821784F0, 0x60) : 0;
    if (Ok(base, m, 0x60))
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = m;
      frame.ctx.r4.u64 = pad;
      frame.ctx.r5.u64 = 1;
      frame.ctx.r6.u64 = 0;
      frame.ctx.r7.u64 = 0;
      frame.ctx.r8.u64 = 0;
      sub_821A3438(frame.ctx, base);
      Call(ctx, base, sub_8217F0F0, q, frame.ctx.r3.u32);
    }
    const uint32_t l = q && Ok(base, face, 0x70) ? Call(ctx, base, sub_821784F0, 0x50) : 0;
    if (Ok(base, l, 0x50))
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = l;
      frame.ctx.r4.u64 = face + 0x10;
      frame.ctx.r5.u64 = 1;
      frame.ctx.r6.u64 = 0;
      frame.ctx.r7.u64 = 0;
      sub_821A14A0(frame.ctx, base);
      Call(ctx, base, sub_8217F0F0, q, frame.ctx.r3.u32);
    }
    SetState(base, g.task, kStRareHold);
    g.order = Order::kNone;
    REXLOG_INFO("pdz_pilot_orders: Jo boards the jetpack again ({}): Rare's hold again: his line (the level's PILOT_07 bit "
                "changed), Rare's walk to his pad 0x6CF {}, state 8",
                why, Ok(base, m, 0x60) ? "queued" : "NOT queued (no pad)");
  }

  void StartConversation(PPCContext &ctx, uint8_t *base, uint32_t jo, uint32_t pick)
  {
    const uint8_t code = pdz::allytalk::PickCode(pick == kIdHold ? 0 : 1);
    const uint32_t m = pdz::allytalk::StartTalk(ctx, base, g.pilot, jo, g.list, code, g.saved);
    if (!m)
    {
      return;
    }
    g.conv = m;
    g.conv_started = g.conv_seen = Now(base);
    REXLOG_INFO("pdz_pilot_orders: pick {} ({}): Rare's conversation task {:08X} on the pilot {:08X}; Jo's cue "
                "XACT_SOUNDBANK_LV10_SPEECH_JO_0{}, his reply XACT_SOUNDBANK_TROOPER2_AFFIRMATIVE; his task state {}",
                pick == kIdHold ? "LEFT" : "UP", pick == kIdHold ? "HOLD" : "FOLLOW", m, g.pilot, pick == kIdHold ? 3 : 4,
                L32(base, g.task + kTaskState));
  }

  void ConversationOver(uint8_t *base, uint32_t result, const char *how)
  {
    const float now = Now(base);
    g.conv = 0;
    g.cooldown_until = now + 2.0f;
    pdz::allytalk::RestoreSpeaker(base, g.pilot, g.saved);
    REXLOG_INFO("pdz_pilot_orders: conversation over ({}): result {:#x} ({}), {:.1f} s", how, result,
                result == kResHold ? "HOLD" : result == kResFollow ? "FOLLOW" : "no order", now - g.conv_started);
    g.talk_over = true;
    g.talk_result = result;
  }

  // ---- the test tool ----
  void TestTool(PPCContext &ctx, uint8_t *base, uint32_t jo)
  {
    const std::string want = REXCVAR_GET(pdz_test_pilot_Sun29Nov);
    if (want == g.tool_seen)
    {
      return;
    }
    g.tool_seen = want;
    const std::string action = want.substr(0, want.find(','));
    if (action.empty() || !jo)
    {
      return;
    }
    static uint32_t scratch = 0;
    if (!scratch)
    {
      scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(32);
    }
    if (action == "captors")
    {
      int killed = 0;
      for (uint32_t c : g.captors)
      {
        if (Ok(base, c, 0x3300) && LF(base, c + kHealth) > 0.0f)
        {
          Call(ctx, base, sub_8252DE88, c, jo, 5, 1);
          ++killed;
        }
      }
      REXLOG_INFO("pdz_test: pilot tool: {} captor(s) killed with the game's own kill (Jo the killer)", killed);
    }
    else if ((action == "goto" || action == "bring") && Ok(base, g.pilot, 0x3300))
    {
      const bool go = action == "goto";
      const uint32_t mover = go ? jo : g.pilot, fixed = go ? g.pilot : jo;
      // goto: 2.5 m from the pilot on Jo's side of him (towards where she stands: no ledge in front of his facing);
      // bring: 1.2 m behind Jo, on ground she has just stood on.
      float sx, sz;
      if (go)
      {
        const float dx = LF(base, jo + kPosition) - LF(base, g.pilot + kPosition), dz = LF(base, jo + kPosition + 8) - LF(base, g.pilot + kPosition + 8);
        const float len = std::sqrt(dx * dx + dz * dz);
        sx = len > 1.0f ? dx / len : 0.0f, sz = len > 1.0f ? dz / len : 1.0f;
      }
      else
      {
        const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f;
        sx = -std::sin(yaw), sz = -std::cos(yaw);
      }
      // "goto,tag,metres": another distance than 2.5 m (Sun 29 Nov polish: the run test)
      float far_cm = go ? 250.0f : 120.0f;
      if (const size_t c2 = want.find(',', want.find(',') + 1); go && c2 != std::string::npos)
      {
        far_cm = std::clamp(float(std::atof(want.c_str() + c2 + 1)) * 100.0f, 100.0f, 6000.0f);
      }
      SF(base, scratch, LF(base, fixed + kPosition) + far_cm * sx);
      SF(base, scratch + 4, LF(base, fixed + kPosition + 4));
      SF(base, scratch + 8, LF(base, fixed + kPosition + 8) + far_cm * sz);
      Call(ctx, base, sub_825AD148, mover, scratch, 0);
      {
        // Jo's look from the planned places (the move takes effect next frame): at the pilot
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = jo;
        frame.ctx.f1.f64 = 3.0 * 3.14159265 / 180.0;
        frame.ctx.f2.f64 = double(std::atan2(-sx, -sz)) + (go ? 0.0 : 3.14159265);
        sub_825AD3B0(frame.ctx, base);
      }
      REXLOG_INFO("pdz_test: pilot tool: {}: {} put {:.1f} m {} {}, Jo aimed at him ({:.1f} m apart before the move)", action,
                  go ? "Jo" : "the pilot", far_cm / 100.0f, go ? "(on her side) from" : "behind", go ? "the pilot" : "Jo",
                  Dist(base, jo, g.pilot) / 100.0f);
    }
    else if (action == "clear")
    {
      // the game's kill on every live guard-class character within 60 m of Jo but the pilot (a quiet test)
      constexpr uint32_t kWorldFirst = 43212, kWorldEnd = 43216;
      const uint32_t world = L32(base, kGame + 24);
      int killed = 0;
      if (Ok(base, world + kWorldFirst, 8))
      {
        const uint32_t end = L32(base, world + kWorldEnd);
        uint32_t node = L32(base, world + kWorldFirst);
        for (int i = 0; node != end && Ok(base, node, 16) && i < 16384; ++i, node = L32(base, node + 12))
        {
          const uint32_t o = L32(base, node + 4);
          if (o != g.pilot && o != jo && Ok(base, o, kHidden + 4) && L32(base, o) == kGuardVtable && !(L32(base, o + kHidden) & 0x10) &&
              LF(base, o + kHealth) > 0.0f && Dist(base, o, jo) < 6000.0f)
          {
            Call(ctx, base, sub_8252DE88, o, jo, 5, 1);
            ++killed;
          }
        }
      }
      REXLOG_INFO("pdz_test: pilot tool: clear: {} character(s) within 60 m of Jo killed (the pilot kept)", killed);
    }
    else if (action == "kill" && Ok(base, g.pilot, 0x3300))
    {
      Call(ctx, base, sub_8252DE88, g.pilot, 0, 5, 1);
      REXLOG_INFO("pdz_test: pilot tool: the pilot {:08X} killed with the game's own kill (no killer)", g.pilot);
    }
    else if (action == "board" || action == "exit")
    {
      uint32_t ctrl = JetpackOf(base, jo);
      if (action == "board")
      {
        // the nearest jetpack prop in the world list
        constexpr uint32_t kWorldFirst = 43212, kWorldEnd = 43216;
        const uint32_t world = L32(base, kGame + 24);
        float best = 1e30f;
        if (Ok(base, world + kWorldFirst, 8))
        {
          const uint32_t end = L32(base, world + kWorldEnd);
          uint32_t node = L32(base, world + kWorldFirst);
          for (int i = 0; node != end && Ok(base, node, 16) && i < 16384; ++i, node = L32(base, node + 12))
          {
            const uint32_t o = L32(base, node + 4);
            if (!Ok(base, o, kPropController + 4) || L32(base, o) != kVehicleVtable)
            {
              continue;
            }
            const uint32_t c = L32(base, o + kPropController);
            const float dx = LF(base, o + 0x30) - LF(base, jo + kPosition), dz = LF(base, o + 0x38) - LF(base, jo + kPosition + 8);
            if (Ok(base, c, 0x400) && L32(base, c) == kJetpackCtrlVtable && dx * dx + dz * dz < best)
            {
              best = dx * dx + dz * dz, ctrl = c;
            }
          }
        }
        const uint32_t ok = ctrl ? Call(ctx, base, sub_8266A8E8, ctrl, jo, 0, 0) & 0xFF : 0;
        REXLOG_INFO("pdz_test: pilot tool: board: the nearest jetpack controller {:08X} ({:.1f} m): Rare's mount {}", ctrl,
                    std::sqrt(best) / 100.0f, ok ? "took her" : "refused");
      }
      else
      {
        const uint32_t ok = ctrl ? Call(ctx, base, sub_8266ADE0, ctrl, 0) & 0xFF : 0;
        REXLOG_INFO("pdz_test: pilot tool: exit: jetpack controller {:08X}: Rare's exit ask {}", ctrl, ok ? "accepted" : "refused");
      }
    }
    else
    {
      REXLOG_INFO("pdz_test: pilot tool: '{}' not done (unknown, or no pilot yet)", want);
    }
  }

  // ---- the frame's work, before Rare's update of the pilot's task ----
  void Tick(PPCContext &ctx, uint8_t *base, uint32_t task)
  {
    const float now = Now(base);
    const uint32_t pilot = L32(base, task + kTaskCharacter);
    if (!Ok(base, pilot, 0x3300))
    {
      return;
    }
    // (Night of Sun 29 Nov: a mission restart keeps his task's and his own address and the AI clock runs on: the
    // level-start count tells the new attempt.)
    static uint32_t level_gen = 0;
    const bool level_start = pdz::speech29::LevelGen() != level_gen;
    level_gen = pdz::speech29::LevelGen();
    if (g.task != task || g.pilot != pilot || now + 1.0f < g.last_tick || level_start)
    {
      const uint32_t list = g.list;
      const std::string tool = g.tool_seen;
      uint32_t captors[4];
      std::memcpy(captors, g.captors, sizeof captors);
      g = State{};
      g.list = list;
      g.tool_seen = tool;
      std::memcpy(g.captors, captors, sizeof captors);
      g.task = task;
      g.pilot = pilot;
      REXLOG_INFO("pdz_pilot_orders: the pilot's task {:08X} (character {:08X}) found; orders {} (pdz_pilot_orders_Sun29Nov), "
                  "the jetpack choice {} (pdz_pilot_choice_Sun29Nov)",
                  task, pilot, REXCVAR_GET(pdz_pilot_orders_Sun29Nov) ? "on" : "off", REXCVAR_GET(pdz_pilot_choice_Sun29Nov) ? "on" : "off");
    }
    g.last_tick = now;
    g.script = Script(base);
    const uint32_t jo = Jo(base);
    uint32_t st = L32(base, task + kTaskState);
    const bool rescued = base[task + kTaskRescued] != 0;
    if (st != g.last_state)
    {
      REXLOG_INFO("pdz_pilot_orders: his task state {} -> {} (rescued {}, order {}, {:.1f} m from Jo)", int32_t(g.last_state), st,
                  rescued ? "yes" : "no", g.order == Order::kHold ? "HOLD" : "none", jo ? Dist(base, pilot, jo) / 100.0f : -1.0f);
      g.last_state = st;
    }
    if (rescued && !g.rescued_seen)
    {
      g.rescued_seen = true;
      REXLOG_INFO("pdz_pilot_orders: he is rescued (objective 2 done): orders from now on");
    }
    if (st == kStRareHold && !g.rare_hold_seen)
    {
      g.rare_hold_seen = true;
      REXLOG_INFO("pdz_pilot_orders: Rare's jetpack hold (state 8: PILOT_07, his pad 0x6CF)");
    }
    const bool riding = jo && JetpackOf(base, jo) != 0;
    const bool boarded = riding && !g.riding;
    if (riding != g.riding)
    {
      REXLOG_INFO("pdz_pilot_orders: Jo {} the jetpack (his task state {})", riding ? "is in" : "is out of", st);
      g.riding = riding;
    }
    if (Log() && now - g.status_at >= 2.0f)
    {
      g.status_at = now;
      REXLOG_INFO("pdz_pilot_orders: status: state {}, rescued {}, bits {:#x}, {:.1f} m from Jo, prompt {}{}{}", st, rescued ? "yes" : "no",
                  L32(base, task + kTaskBits), jo ? Dist(base, pilot, jo) / 100.0f : -1.0f, g.shown ? "up" : "not up",
                  g.shown || !*g.why_not ? "" : ": ", g.shown ? "" : g.why_not);
    }
    const bool orders_on = REXCVAR_GET(pdz_pilot_orders_Sun29Nov);
    const bool choice_on = REXCVAR_GET(pdz_pilot_choice_Sun29Nov);
    if (!orders_on && !g.shown && !g.conv && !g.talk_over && g.order == Order::kNone)
    {
      return; // off and nothing of ours under way: Rare's game
    }
    if (!Build(base) || !g.script)
    {
      return;
    }

    // A conversation of ours: his task is not on top of his stack while it runs.
    if (g.conv)
    {
      if (now - g.conv_seen > 1.5f)
      {
        ConversationOver(base, kResNone, "its task is gone without an end");
      }
      return;
    }
    if (g.talk_over)
    {
      g.talk_over = false;
      if (!jo || !orders_on)
      {
        // nothing
      }
      else if (st != kStFollow && st != kStHold && st != kStRareHold)
      {
        REXLOG_INFO("pdz_pilot_orders: his own task took him during the talk (state {}): no order", st);
      }
      else if (g.talk_result == kResHold)
      {
        GiveHold(ctx, base, jo, "Jo's order");
      }
      else if (g.talk_result == kResFollow)
      {
        GiveFollow(ctx, base, "Jo's order");
      }
      st = L32(base, task + kTaskState);
    }

    // The order under way.
    if (g.order == Order::kHold)
    {
      if (st != kStHold)
      {
        REXLOG_INFO("pdz_pilot_orders: HOLD is over: Rare's own task took him (state 12 -> {})", st);
        g.order = Order::kNone;
      }
      else if (!orders_on)
      {
        GiveFollow(ctx, base, "pdz_pilot_orders_Sun29Nov is off: Rare's following");
      }
      else if (L32(base, task + kTaskBits) & kBitJetpack)
      {
        // Rare's jetpack message came while he holds: Rare's state 5 reads it (his hold line and his pad).
        SetState(base, task, kStFollow);
        pdz::allytalk::SetMovePace(ctx, base, pilot, 0x6D); // (his following pace, as before the hold)
        g.order = Order::kNone;
        REXLOG_INFO("pdz_pilot_orders: HOLD ends: Rare's jetpack message (bit 3): his task in state 5 for Rare's own hold");
      }
      else
      {
        // the task on top of his stack (as carroll_orders_Sat28Nov.cpp's TopTask reads it: entries of 132 bytes)
        const uint32_t sched = pilot + kScheduler, end = L32(base, sched + kStackTop);
        const uint32_t top = end > sched && end <= sched + kStackTop && (end - sched) % 132 == 0 ? L32(base, end - 132) : 0;
        const bool fight = Ok(base, top, 4) && top != task;
        if (fight != g.fighting)
        {
          g.fighting = fight;
          REXLOG_INFO("pdz_pilot_orders: HOLD {}", fight ? "kept under Rare's fight (a task of Rare's on top of his)"
                                                         : "goes on: Rare's fight is over, his task is on top again");
        }
      }
    }

    // The jetpack choice: boarding again after Rare's hold.
    if (boarded && choice_on && rescued && g.rare_hold_seen && (st == kStFollow || st == kStHold))
    {
      RareHoldAgain(ctx, base, g.order == Order::kHold ? "he held" : "he followed");
      st = L32(base, task + kTaskState);
    }

    // The prompt.
    const bool open_state = st == kStFollow || st == kStHold || (st == kStRareHold && choice_on);
    const char *no = nullptr;
    float d = 0.0f;
    if (!orders_on)
    {
      no = "the switch is off";
    }
    else if (!jo)
    {
      no = "no player";
    }
    else if (!rescued)
    {
      no = "not rescued yet";
    }
    else if (!open_state)
    {
      no = "his task is in one of Rare's own states (the rescue talk, or Rare's hold with the choice off)";
    }
    else if (riding)
    {
      no = "Jo is in the jetpack";
    }
    else if (now < g.cooldown_until)
    {
      no = "the cooldown after the last order";
    }
    else if (CutscenePlaying(base))
    {
      no = "a cutscene";
    }
    else if (ConversationCount(base) != 0)
    {
      no = "a conversation is running";
    }
    else if (L32(base, pilot + kSpeaking) != 0 || L32(base, jo + kJoSpeaking) != 0)
    {
      no = "one of them is speaking";
    }
    // (His queue's channel 2 is no speech test here: in state 5 Rare keeps a look task on it whenever he stands.)
    else if ((Call(ctx, base, sub_822011B0, 0, 0xFF) & 0xFF) != 0)
    {
      no = "a radio line is playing";
    }
    else if ((L32(base, pilot + kEvents) & 0x2) || (L32(base, pilot + kAlert) & 0x30))
    {
      no = "shooting near him / he is alerted";
    }
    else
    {
      d = Dist(base, pilot, jo);
      // Rare's green crosshair on him; if Rare's colour test does not make him green (2), his being under her crosshair
      // (Rare's aim ray: he or a part of his) with a colour that is not red counts (Carroll 1b's aim-line fallback).
      const uint32_t under = L32(base, jo + 0x1F34);
      const bool his = under == pilot || (Ok(base, under, 0x60) && L32(base, under + 0x5C) == pilot);
      const uint32_t colour = his ? Call(ctx, base, sub_8254E1C0, jo, under) : 0xFFu;
      const bool green = his && colour != 1;
      if (his != g.last_his || (his && colour != g.last_colour))
      {
        g.last_his = his;
        g.last_colour = colour;
        REXLOG_INFO("pdz_pilot_orders: under Jo's crosshair: {} (object {:08X}); Rare's colour {}", his ? "the pilot" : "not the pilot",
                    under, his ? (colour == 2 ? "2 (green, a friend)" : colour == 1 ? "1 (red)" : "0 (the crosshair's own: the aim-line fallback)") : "-");
      }
      // Sun 29 Nov polish: once up, kept while her aim stays near his body.
      const bool near_aim = g.shown && pdz::allytalk::AimOffDeg(base, jo, pilot) <= pdz::allytalk::KeepDeg();
      if (green || near_aim)
      {
        g.green_at = now;
      }
      if (d > 1500.0f + (g.shown ? 50.0f : 0.0f))
      {
        no = "too far";
      }
      else if (!(green || (g.shown && now - g.green_at < float(pdz::allytalk::GraceS()))))
      {
        no = "Jo's crosshair is not green on him";
      }
      else
      {
        const float hp = LF(base, jo + kHealth);
        if (g.jo_health >= 0.0f && hp < g.jo_health - 0.001f)
        {
          g.jo_hurt_at = now;
        }
        g.jo_health = hp;
        if (now - g.fight_at > 0.3f)
        {
          g.fight_at = now;
          g.fight = pdz::allytalk::FightNear(base, jo, pilot);
        }
        if (g.fight || now - g.jo_hurt_at < 4.0f)
        {
          no = "a fight (someone alerted sees an enemy within 25 m, or Jo was just hurt)";
        }
        // (No separate sight test: the object under her crosshair comes from Rare's aim ray. Rare's room test said "not
        // in sight" at 3 m by his jetpack pad after she got out.)
      }
    }
    if (no)
    {
      g.why_not = no;
      if (g.shown)
      {
        Hide(ctx, base, no);
      }
      return;
    }
    if (!g.shown)
    {
      if (!pdz::allytalk::ShowPrompt(ctx, base, g.script, kIdHold, kIdFollow, 0, jo, pilot))
      {
        return;
      }
      g.shown = true;
      REXLOG_INFO("pdz_pilot_orders: prompt shown (Rare's CommsRing: LEFT HOLD, UP FOLLOW): the pilot {:.1f} m from Jo, under "
                  "her crosshair (Rare's colour {}); his task state {}",
                  d / 100.0f, g.last_colour, st);
      return;
    }
    const uint32_t pick = pdz::allytalk::Pick(base, g.script);
    if (pick == kIdHold || pick == kIdFollow)
    {
      Hide(ctx, base, "a pick");
      StartConversation(ctx, base, jo, pick);
    }
  }
} // namespace

// The escort task's update: the captors' tasks are noted (the test tool), the pilot's gets our tick first.
REX_HOOK_RAW(sub_8230A2F8)
{
  const uint32_t task = ctx.r3.u32;
  if (Ok(base, task, 0x80) && L32(base, task) == kEscortVtable)
  {
    const uint32_t variant = L32(base, task + kTaskVariant);
    if (variant < 4)
    {
      g.captors[variant] = L32(base, task + kTaskCharacter);
    }
    else if (variant == 4)
    {
      Tick(ctx, base, task);
      if (const uint32_t jo = Jo(base))
      {
        TestTool(ctx, base, jo);
      }
      ctx.r3.u64 = task;
    }
  }
  __imp__sub_8230A2F8(ctx, base);
}

// A. Called first by the hook on the Jungle script's message handler (counter_op.cpp, sub_82311AB0). True: dropped.
bool PdzJunglePilotMessage(PPCContext &ctx, uint8_t *base)
{
  const uint32_t rec = ctx.r8.u32;
  if (!Ok(base, rec, 4) || base[rec + 1] != 8)
  {
    return false;
  }
  const uint32_t number = base[rec + 2];
  if (number != 10 && number != 11 && number != 13 && number != 23 && number != 33 && number != 38 && number != 43)
  {
    return false;
  }
  const uint32_t sender = ctx.r5.u32, instigator = ctx.r6.u32;
  const bool character = Ok(base, sender, kHidden + 4) && L32(base, sender) == kGuardVtable;
  const float health = character ? LF(base, sender + kHealth) : 0.0f;
  const uint32_t jo = Jo(base);
  const char *what = number == 10   ? "the escort restarts (a volume near the rescue objective)"
                     : number == 33 ? "the escort walks to its pads (a volume on the way)"
                     : number == 11 ? "a captor's death (the count)"
                     : number == 13 ? "the captured pilot destroyed (s31capturedpilot)"
                     : number == 38 ? "Eagle One's pilot destroyed (s30pilot1, the landing zone)"
                     : number == 23 ? "Jo boards the jetpack (the pilot's bit 3)"
                                    : "the pilot's jetpack hold (PILOT_07)";
  const bool down = number == 13 || number == 38;
  const bool drop = down && REXCVAR_GET(pdz_fix_jungle_pilot_down_Sun29Nov) && character && health > 0.0f &&
                    !(L32(base, sender + kHidden) & 0x10);
  REXLOG_INFO("pdz_jungle_msg: message {{8, {}}}: {}; sender {:08X} ({}{}), instigator {:08X}{}{}", number, what, sender,
              character ? "a character" : "not a character", character ? fmt::format(", health {:.1f}", health) : std::string(),
              instigator, instigator && instigator == jo ? " (Jo)" : "",
              down ? (drop ? ": DROPPED, the pilot is alive (pdz_fix_jungle_pilot_down_Sun29Nov)"
                           : ": passed to Rare (Carrington's line and the objective as Rare made them)")
                   : "");
  return drop;
}

// Called by the hook on Rare's conversation update (lab_cut_content.cpp), before and after Rare's code.
bool PdzPilotOrdersConversationBefore(PPCContext &ctx, uint8_t *base, uint32_t task)
{
  (void)ctx;
  if (!g.conv || task != g.conv || !Ok(base, task, 0x70) || L32(base, task) != pdz::allytalk::kConvVtable ||
      L32(base, task + pdz::allytalk::kConvCharacter) != g.pilot)
  {
    return false;
  }
  if (std::fabs(Now(base) - g.conv_seen) > 5.0f)
  {
    g.conv = 0; // a leftover of an earlier level start
    return false;
  }
  g.conv_seen = Now(base);
  const char *note = pdz::allytalk::PrepareTalk(base, task, kResNone);
  if (*note)
  {
    REXLOG_INFO("pdz_pilot_orders: conversation {:08X} {}", task, note);
  }
  pdz::allytalk::SetInTalk(true);
  return true;
}
void PdzPilotOrdersConversationAfter(PPCContext &ctx, uint8_t *base, uint32_t task, uint8_t state_before)
{
  (void)ctx;
  pdz::allytalk::SetInTalk(false);
  if (task != g.conv || !Ok(base, task, 0x70))
  {
    return;
  }
  const uint8_t state = base[task + pdz::allytalk::kConvState];
  if (state != state_before)
  {
    REXLOG_INFO("pdz_pilot_orders: conversation {:08X} state {} -> {} (node {}, result {:#x})", task, state_before, state,
                base[task + pdz::allytalk::kConvNode], L32(base, task + pdz::allytalk::kConvResult));
  }
  if (L32(base, task + pdz::allytalk::kConvStatus) == 2)
  {
    ConversationOver(base, L32(base, task + pdz::allytalk::kConvResult), "Rare's task ended it");
  }
}
