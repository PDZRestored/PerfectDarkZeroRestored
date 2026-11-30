// Squad orders (Sun 29 Nov 2026 night): orders for Jonathan and the Institute troopers in Outpost, Trinity Escape and
// the Bridge.
//
// The prompt. Rare's CommsRing on the level script (through ally_talk_Sun29Nov.cpp, as Dr Carroll's and the Jungle
// pilot's): LEFT COVER, UP FOLLOW, RIGHT STORM. It shows while Jo's crosshair is green (Rare's colour test) on ONE ally
// who is in his companion state in Rare's script, within 15 m, with the shared module's hysteresis; never in a
// cutscene, a conversation, while a radio line plays or one of the two is speaking, or in a Counter-Op game.
//
// The exchange. No task is put on the ally (he may be fighting): Jo's recorded order from jo_01_gen
// (squad_bank_Sun29Nov.cpp) goes through the level's radio queue with Jo as the speaker, as Rare plays Jo's own level
// lines; when it has ended the ally answers with Rare's voice event 90 (AFFIRMATIVE: JON_AFFIRMATIVE, TROOPERn_
// AFFIRMATIVE by his own voice) and takes the order. If he is Jonathan and men of his are near, he then passes it on
// with Rare's unused squad-leader barks (voice events 99 COUNTER_FOLLLOW_ORDER, 100 COUNTER_HIDE_ORDER, 101 COUNTER_
// HOLD_ORDER; 89 ADVANCE_TEAM for STORM, which has no bark of its own), they take the same order, and one of them
// answers AFFIRMATIVE (Rare's own reply routine if they are his squad, else asked by us).
//
// The orders, with Rare's own behaviours of each level's squad task (one task per man; see the level parts below):
//   FOLLOW  Rare's own following of Jo (the task's go-to-Jo), which Rare runs only while the man has no pad group:
//           the group is withheld around Rare's update (and put back after it, so Rare's messages still land).
//   STORM   Rare's own fight task with its limits lifted (the "near Jo" rule and the pauses between bursts).
//   COVER   if Rare's script has given him a cover pad group: Rare's own pad cover (FOLLOW's withholding ends, he
//           walks to his pad and plays Rare's wall / crouch cover). With no group: he stays where he is, crouched and
//           aiming (Rare's own fallback crouch), his task parked or held.
// Rare wins: orders are given and applied only in the task's companion state; a scripted move (doors, consoles, the
// hostage room, lifts) pauses the order and it resumes when the companion state is back. A fight is a task of Rare's
// on top of his task: the order's fields stay, so it is still there after the fight.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "ally_talk_Sun29Nov.h"
#include "guest_readable_Sat21Nov.h"
#include "lab_stealth.h"
#include "squad_orders_Sun29Nov.h"
#include "taunt_exchange_Sun29Nov.h"

REXCVAR_DEFINE_BOOL(pdz_squad_orders_in_fights_Sun29Nov, true, "Gameplay",
                    "Squad orders (Sun 29 Nov): the prompt also shows during a fight (STORM and COVER are fight orders). "
                    "Off = as Dr Carroll's and the pilot's prompt: not while a fight is near")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_jon_affirm_Sun29Nov, true, "Gameplay",
                    "Squad orders (Sun 29 Nov): Jonathan answers with his own acknowledgement before he passes the order "
                    "on to his men. Off = his bark to the men is his answer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_squad_orders_relay_m_Sun29Nov, 25.0, "Gameplay",
                      "Squad orders (Sun 29 Nov): Jonathan passes an order on to his men within this many metres of him")
    .range(0.0, 200.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_unmute_Sun29Nov, false, "Gameplay",
                    "Squad orders (Sun 29 Nov): a man whose voice Rare's level has limited (Outpost's two freed troopers, "
                    "Jonathan in Trinity Escape) still says his recorded answer to an order. Off = he takes the order silently")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_bridge_first_follow_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov): the Bridge's first squad (the six defenders at the start) can be told to "
                    "FOLLOW. Rare gives them no following of their own: they are put in Jonathan's following state. Off = "
                    "their prompt has COVER and STORM only, and Jonathan's FOLLOW is not passed on to them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_radio_lines_Mon30Nov, true, "Gameplay",
                    "Squad orders (Mon 30 Nov): a man's answer to an order, and Jonathan's order to his men, play through "
                    "the level's radio queue with him as the speaker, as Jo's order and every other restored radio line "
                    "do, so Rare's radio rule lowers the music under them. Off = one of his own barks (no music change)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_orders_log_Sun29Nov, false, "Debug",
                    "Squad orders (Sun 29 Nov): log each man's task state every 2 s and why the prompt is not up")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_test_squad_Sun29Nov, "", "Testing",
                      "TESTING TOOL (Sun 29 Nov, Outpost / Trinity Escape / the Bridge): \"action[,args]\", once per new "
                      "value: say_follow / say_storm / say_cover (Jo's order cue alone); status; goto,<man>[,metres] (Jo "
                      "beside man 0 / 1 / 2.., aimed at him); aim,<man> (her look only); order,<cover|follow|storm>,<man> (the exchange as if "
                      "picked); clear (the game's kill on hostile characters within 60 m); rescue (Outpost: the hostage "
                      "room's release flag); bring,<man> (the man 1.5 m behind Jo); msg,<type>,<id>,<param> (a level message)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_822D7360); // Trinity Escape's level script update
REX_EXTERN(__imp__sub_8229CF88); // the Bridge's level script update
REX_EXTERN(__imp__sub_82297620); // the Bridge: the bridge squad's task update (r3 task)
REX_EXTERN(__imp__sub_822CEBB8); // Trinity Escape: "end the fight burst?" (r3 squad task, r4 the fight task) -> r3
REX_EXTERN(sub_8262AA40);        // say a voice event (character + 0x3190, event, 1, 1 = skip the gap rules, f1 delay)
REX_EXTERN(sub_822011B0);        // a radio line playing (0, lane mask) -> r3
REX_EXTERN(sub_82201268);        // a radio line queued (0) -> r3
REX_EXTERN(sub_8254E1C0);        // Rare's crosshair colour (viewer, object under the crosshair) -> 0 / 1 red / 2 green
REX_EXTERN(sub_82171508);        // remove a sub-task (scheduler, task)
REX_EXTERN(sub_8217F0F0);        // push a task on a task queue (queue, task)
REX_EXTERN(sub_821784F0);        // small task memory (bytes)
REX_EXTERN(sub_821A14A0);        // look-at-point task (memory, &point, 1, 0, 0)
REX_EXTERN(sub_8219BE08);        // animation task (memory, name, 4, 0, 0, 0, 0)
REX_EXTERN(sub_8254B7C8);        // the weapon in a character's hand (character, 1) -> id
REX_EXTERN(sub_8214E520);        // a message to the level script (level manager, 0, 0, 0, &{0, type, id, param})
REX_EXTERN(sub_8252DE88);        // the game's kill (character, killer, 5, 1)
REX_EXTERN(sub_825AD148);        // move a character (character, &position, 0)
REX_EXTERN(sub_825AD3B0);        // set a human's look (character, f1 pitch, f2 yaw, radians)

namespace
{
  using pdz::squad::kBridge;
  using pdz::squad::kEscape;
  using pdz::squad::kOutpost;

  constexpr uint32_t kGame = 0x82D6BFD8, kAiClock = 0x82E2F334, kPlayerOne = 0x82E3C3E4;
  constexpr uint32_t kGuardVtable = 0x820C45A0, kFightVtable = 0x820924F4;
  constexpr uint32_t kPosition = 48, kHealth = 120, kViewYaw = 0x1670, kHidden = 6272;
  constexpr uint32_t kTeam = 128, kEnemies = 132;
  constexpr uint32_t kEvents = 0x1874, kAlert = 0x186C, kScheduler = 0x18D4, kJoSpeaking = 0x1EA0, kVoice = 0x3190, kSpeaking = 0x3194;
  constexpr uint32_t kTarget = 0x316C, kPadGroupCopy = 0x18CC;
  constexpr uint32_t kTaskCharacter = 0x10, kTaskScheduler = 0x24, kTaskQueue = 0x28, kTaskState = 0x38, kTaskFollow = 0x40;
  constexpr uint32_t kEvAdvance = 89, kEvAffirmative = 90, kEvFollowOrder = 99, kEvHideOrder = 100, kEvHoldOrder = 101;
  constexpr uint32_t kIdCover = 0x5A5A0021, kIdFollow = 0x5A5A0022, kIdStorm = 0x5A5A0023;
  constexpr int kMaxMen = 16;

  // Outpost (script 820A6A50; squad task 820A6A8C, update 8236C4C0: research\outpost.md)
  constexpr uint32_t kOutScript = 0x820A6A50, kOutTask = 0x820A6A8C;
  constexpr uint32_t kOutMen[3] = {0x544, 0x54C, 0x554}; // Jonathan (s30p), s30a, s30b
  constexpr uint32_t kOutReleased = 0x70, kOutFree = 0x72, kOutCrate = 0x73, kOutOnPad = 0x77, kOutFought = 0x7C, kOutBlocked = 0x7D;
  constexpr uint32_t kOutVariant = 0x80, kOutGroup = 0x84, kOutNearJo = 0xB0, kOutFightStart = 0x100, kOutCover = 0x138, kOutBits = 0x148;
  constexpr uint32_t kOutParked = 17; // states above 16 skip Rare's switch; the update's first part (the fight) still runs
  // Trinity Escape (script 8209F8D8; squad task 8209F914, update 822CF218: research\escape.md)
  constexpr uint32_t kEscScript = 0x8209F8D8, kEscTask = 0x8209F914;
  constexpr uint32_t kEscMen[3] = {0x5B0, 0x5B8, 0x5C0}; // Jonathan (s30p), s30a (the explosives), s30b (the valve)
  constexpr uint32_t kEscInPosition = 0x54, kEscDropFollow = 0x55, kEscHeld = 0x59, kEscVariant = 0x5B, kEscSet = 0x60;
  constexpr uint32_t kEscFollowStart = 0x6C, kEscFightAllowed = 0xD9, kEscCover = 0xDC, kEscBits = 0xE0;

  // The Bridge (script 8209C7E4: researchridge.md). Two squad task classes: 8209C820 (update 82294680) for Jonathan
  // and the first squad at the start (s01b-s01g, static defenders on home pads); 8209C888 (update 82297620) for the
  // squad that crosses the bridge with Jo (s35a-s35i, the pad group design).
  constexpr uint32_t kBriScript = 0x8209C7E4, kBriTaskA = 0x8209C820, kBriTaskB = 0x8209C888;
  constexpr uint32_t kBriJonathan = 0x578, kBriFirst = 0x588, kBriSquad = 0x830; // +8 per man: 6 of the first squad, 9 of the bridge squad
  constexpr uint32_t kBriAFightA = 0x4A, kBriAFightB = 0x4B, kBriANearJo = 0x60, kBriASpoke = 0x68, kBriAHome = 0x9C, kBriAFollow = 0xAC, kBriABits = 0xE4;
  constexpr uint32_t kBriBOnPad = 0x5B, kBriBGroup = 0x98, kBriBStance = 0xA0;
  constexpr uint32_t kBriParkedA = 0x11; // Rare's own parked value for Jonathan (8229CEF0); states above 16 skip the switch

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline uint16_t L16(const uint8_t *base, uint32_t a)
  {
    uint16_t v;
    std::memcpy(&v, base + a, 2);
    return _byteswap_ushort(v);
  }
  inline void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    v = _byteswap_ulong(v);
    std::memcpy(base + a, &v, 4);
  }
  inline void S16(uint8_t *base, uint32_t a, uint16_t v)
  {
    v = _byteswap_ushort(v);
    std::memcpy(base + a, &v, 2);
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
  inline double LD(const uint8_t *base, uint32_t a)
  {
    uint64_t v;
    std::memcpy(&v, base + a, 8);
    v = _byteswap_uint64(v);
    double d;
    std::memcpy(&d, &v, 8);
    return d;
  }
  inline void SD(uint8_t *base, uint32_t a, double d)
  {
    uint64_t v;
    std::memcpy(&v, &d, 8);
    v = _byteswap_uint64(v);
    std::memcpy(base + a, &v, 8);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }
  inline bool Log() { return REXCVAR_GET(pdz_squad_orders_log_Sun29Nov); }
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
  bool Alive(const uint8_t *base, uint32_t c)
  {
    return Ok(base, c, 0x3300) && L32(base, c) == kGuardVtable && LF(base, c + kHealth) > 0.0f && !(L32(base, c + kHidden) & 0x10);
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
  const char *LevelName(int level) { return level == kOutpost ? "Outpost" : level == kEscape ? "Trinity Escape" : "the Bridge"; }

  uint32_t ScriptVtable(int level) { return level == kOutpost ? kOutScript : level == kEscape ? kEscScript : kBriScript; }
  bool TaskClass(const uint8_t *base, int level, uint32_t t)
  {
    const uint32_t v = Ok(base, t, 0xB8) ? L32(base, t) : 0;
    return level == kOutpost ? v == kOutTask : level == kEscape ? v == kEscTask : v == kBriTaskA || v == kBriTaskB;
  }
  uint32_t Script(const uint8_t *base, int level)
  {
    const uint32_t s = pdz::tauntx::Script(base);
    return Ok(base, s, 0x900) && ScriptVtable(level) && L32(base, s) == ScriptVtable(level) ? s : 0;
  }
  // The man's squad task: the task that takes his messages (the scheduler's receiver list, else the task on top), as
  // Rare's level code finds it (8236BCB0); it is found under a fight task too.
  uint32_t TaskOf(const uint8_t *base, int level, uint32_t c)
  {
    if (!Ok(base, c, 0x3300))
    {
      return 0;
    }
    const uint32_t m = c + kScheduler, end = L32(base, m + 0x554);
    uint32_t t = 0;
    if (end != m + 0x52C && end > m + 0x52C && end <= m + 0x554)
    {
      t = L32(base, end - 4);
    }
    else
    {
      const uint32_t top = L32(base, m + 0x528);
      t = top > m && top <= m + 0x528 ? L32(base, top - 0x84) : 0;
    }
    return TaskClass(base, level, t) ? t : 0;
  }
  bool Fighting(const uint8_t *base, uint32_t c)
  {
    const uint32_t m = c + kScheduler, top = L32(base, m + 0x528);
    const uint32_t t = top > m && top <= m + 0x528 ? L32(base, top - 0x84) : 0;
    return Ok(base, t, 0x50) && L32(base, t) == kFightVtable;
  }
  bool Bit(const uint8_t *base, uint32_t words, uint32_t n) { return (L32(base, words + 4 * (n >> 5)) >> (n & 31)) & 1; }
  // Rare's pad group of a man's task (0 = none: Rare's following), for the log and for COVER.
  uint32_t GroupOf(const uint8_t *base, int level, uint32_t task)
  {
    if (!task)
    {
      return 0;
    }
    return level == kOutpost ? L32(base, task + kOutGroup) : level == kEscape ? L32(base, task + kEscSet) : L32(base, task) == kBriTaskB ? L32(base, task + kBriBGroup) : 0;
  }
  uint32_t FollowField(const uint8_t *base, int level, uint32_t task) { return level == kBridge && L32(base, task) == kBriTaskA ? kBriAFollow : kTaskFollow; }

  enum class Order
  {
    kNone,
    kFollow,
    kStorm,
    kCover,
  };
  const char *Name(Order o) { return o == Order::kFollow ? "FOLLOW" : o == Order::kStorm ? "STORM" : o == Order::kCover ? "COVER" : "none"; }

  struct Man
  {
    uint32_t character = 0;
    Order order = Order::kNone;
    bool paused = false;     // Rare's script has him (a scripted move): the order waits
    bool parked = false;     // Outpost COVER with no pad group: his task is in our parked state
    bool real_cover = false; // COVER: Rare's own pad cover (he has a pad group)
    bool held = false;       // Escape COVER with no pad set: held around Rare's update
    bool fighting = false;
    // around Rare's update
    uint32_t saved_group = 0, saved_cover = 0, saved_copy = 0;
    float saved_follow_start = 0.0f;
    bool withheld = false, hold_written = false;
    double fight_start_seen = 0.0;
    uint32_t last_state = 0xFFFFFFFFu;
    uint32_t park_state = 0, home_state = 0; // parked: our state value, and Rare's state to give back
    uint32_t saved_home = 0;                 // the Bridge's first squad under FOLLOW: Rare's home pad
    bool follow_state = false, bit0_set = false;
  };

  struct State
  {
    int level = 0;
    uint32_t script = 0;
    float last_tick = -1e9f, status_at = -1e9f;
    Man men[kMaxMen];
    int count = 0;
    bool labels = false, bank_ok = false;
    // the prompt
    bool shown = false;
    int target = -1;
    float green_at = -1e9f, cooldown_until = -1e9f, fight_at = -1e9f;
    bool fight = false;
    const char *why_not = "";
    // the exchange
    int phase = 0; // 1 Jo's line, 2 the man's answer, 3 Jonathan's bark, 4 a trooper's answer
    Order seq_order = Order::kNone;
    int seq_man = -1;
    bool relay = false, spoke = false;
    float phase_at = 0.0f;
    uint32_t bark = 0;
    // the test tool
    std::string tool_seen;
    int aim_man = -1; // the test tool's aim search: Jo's look stepped until Rare's aim ray is on the man
    float aim_pitch = 0.0f, aim_until = 0.0f;
    bool watching = false, speaking = false;
    float asked_at = 0.0f, spoke_at = 0.0f;
    std::string cue;
  };
  State g;

  const char *ManName(int level, int i)
  {
    static const char *const kBridgeNames[kMaxMen] = {"Jonathan", "first-squad trooper s01b", "first-squad trooper s01c", "first-squad trooper s01d",
                                                      "first-squad trooper s01e", "first-squad trooper s01f", "first-squad trooper s01g",
                                                      "bridge-squad trooper s35a", "bridge-squad trooper s35b", "bridge-squad trooper s35c",
                                                      "bridge-squad trooper s35d", "bridge-squad trooper s35e", "bridge-squad trooper s35f",
                                                      "bridge-squad trooper s35g", "bridge-squad trooper s35h", "bridge-squad trooper s35i"};
    if (level == kBridge)
    {
      return i >= 0 && i < kMaxMen ? kBridgeNames[i] : "a trooper";
    }
    return i == 0 ? "Jonathan" : i == 1 ? "trooper A (s30a)" : i == 2 ? "trooper B (s30b)" : "a trooper";
  }

  // The level's men (characters), from the level script.
  int Collect(const uint8_t *base, int level, uint32_t script, uint32_t out[kMaxMen])
  {
    int n = 0;
    if (level == kOutpost || level == kEscape)
    {
      const uint32_t *at = level == kOutpost ? kOutMen : kEscMen;
      for (int i = 0; i < 3; ++i)
      {
        const uint32_t c = L32(base, script + at[i]);
        out[n++] = Ok(base, c, 0x3300) && L32(base, c) == kGuardVtable ? c : 0;
      }
    }
    else if (level == kBridge)
    {
      // 0 Jonathan, 1-6 the first squad, 7-15 the bridge squad
      for (int i = 0; i < kMaxMen; ++i)
      {
        const uint32_t at = i == 0 ? kBriJonathan : i <= 6 ? kBriFirst + 8 * (i - 1) : kBriSquad + 8 * (i - 7);
        const uint32_t c = L32(base, script + at);
        out[n++] = Ok(base, c, 0x3300) && L32(base, c) == kGuardVtable ? c : 0;
      }
    }
    return n;
  }

  // Rare's script has the man in his companion state and none of its scripted moves is due.
  bool Allowed(const uint8_t *base, int level, uint32_t task, const Man &m)
  {
    const uint32_t st = L32(base, task + kTaskState);
    if (level == kOutpost)
    {
      const uint32_t b = task + kOutBits;
      return (st == 0 || (st == kOutParked && m.parked)) && base[task + kOutReleased] && base[task + kOutFree] && !base[task + kOutCrate] &&
             !(Bit(base, b, 0) && !Bit(base, b, 10)) && !(Bit(base, b, 7) && !Bit(base, b, 10)) &&
             !(Bit(base, b, 11) && !Bit(base, b, 12) && !Bit(base, b, 13)) && !(Bit(base, b, 16) && !Bit(base, b, 18) && !Bit(base, b, 25));
    }
    if (level == kEscape)
    {
      const uint32_t b = task + kEscBits;
      const bool due = (Bit(base, b, 0x1E) && !Bit(base, b, 0x1D)) || (Bit(base, b, 0x17) && !Bit(base, b, 0x19)) ||
                       (Bit(base, b, 0) && Bit(base, b, 0x0C) && !Bit(base, b, 2)) || (Bit(base, b, 3) && !Bit(base, b, 4) && !Bit(base, b, 5)) ||
                       (Bit(base, b, 0x0D) && !Bit(base, b, 0x0E) && !Bit(base, b, 0x0F)) ||
                       (Bit(base, b, 6) && !Bit(base, b, 7) && !Bit(base, b, 8)) || (Bit(base, b, 9) && !Bit(base, b, 10) && !Bit(base, b, 11));
      return st == 0 && !due && base[task + kEscFightAllowed] && !base[task + kEscHeld] && !Bit(base, b, 0x20);
    }
    if (level == kBridge && L32(base, task) == kBriTaskA)
    {
      const uint32_t bits = L32(base, task + kBriABits);
      if (base[task + 0x48] == 0)
      {
        // Jonathan: his companion states (3 follow, 6 at a cover pad, 10 a cover-zone fight); never once Rare's message 1
        // (his scripted run to the bunker) has come
        return (st == 3 || st == 6 || st == 10 || (st == kBriParkedA && m.parked)) && !(bits & 0x2);
      }
      // the first squad: holding their pads (0 / 1), free fire (4), or our following (3); not once Rare has handed
      // them to its generic AI (message 0x15, state 16)
      return base[task + 0x48] >= 1 && base[task + 0x48] <= 6 && (st == 0 || st == 1 || st == 4 || (st == 3 && m.follow_state)) &&
             !(bits & (1u << 0x15));
    }
    if (level == kBridge && L32(base, task) == kBriTaskB)
    {
      return st == 0 || (st == 1 && m.parked); // the bridge squad has no scripted states
    }
    return false;
  }

  uint32_t Queue(const uint8_t *base, uint32_t task)
  {
    const uint32_t q = L32(base, task + kTaskQueue);
    return Ok(base, q, 0x1200) ? q : 0;
  }
  // Rare's own removal of the task's go-to-Jo (8236C9xx, 822CF288).
  void EndFollowTask(PPCContext &ctx, uint8_t *base, uint32_t task)
  {
    const uint32_t f = L32(base, task + FollowField(base, g.level, task)), m = L32(base, task + kTaskScheduler);
    if (Ok(base, f, 0x90) && Ok(base, m, 0x600))
    {
      Call(ctx, base, sub_82171508, m, f);
    }
  }
  // Rare's fallback crouch (Outpost 8236DF6C-8236E02C): the crouched aim idle for the weapon in his hand, held.
  void QueueCrouch(PPCContext &ctx, uint8_t *base, uint32_t task, uint32_t c)
  {
    const uint32_t q = Queue(base, task);
    const uint32_t weapon = Call(ctx, base, sub_8254B7C8, c, 1);
    const uint32_t anim = q ? Call(ctx, base, sub_821784F0, 0x58) : 0;
    if (!Ok(base, anim, 0x58))
    {
      return;
    }
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = anim;
    frame.ctx.r4.u64 = weapon == 2 || weapon == 7 ? 0x8209A620 : 0x8209BC5C; // ..pistol_front_crouch1handaimidle / ..mp5_front_crouchaimidle
    frame.ctx.r5.u64 = 4;
    frame.ctx.r6.u64 = 0;
    frame.ctx.r7.u64 = 0;
    frame.ctx.r8.u64 = 0;
    frame.ctx.r9.u64 = 0;
    sub_8219BE08(frame.ctx, base);
    const uint32_t t = frame.ctx.r3.u32;
    if (Ok(base, t, 0x58))
    {
      S16(base, t + 0x3C, L16(base, t + 0x3C) | 0x200);
      Call(ctx, base, sub_8217F0F0, q, t);
    }
  }

  // ---- an order's start and end on one man (his task in hand) ----
  void EndOrder(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task, const char *why)
  {
    Man &m = g.men[i];
    if (m.order == Order::kNone)
    {
      return;
    }
    if (task)
    {
      if (m.order == Order::kFollow)
      {
        EndFollowTask(ctx, base, task);
      }
      if (m.parked && L32(base, task + kTaskState) == m.park_state)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        S32(base, task + kTaskState, m.home_state);
      }
      if (level == kBridge && m.order == Order::kStorm && L32(base, task) == kBriTaskA && base[task + 0x48] != 0 &&
          L32(base, task + kTaskState) == 4 && !(L32(base, task + kBriABits) & 1))
      {
        S32(base, task + kTaskState, 0); // the Bridge's first squad: STORM's free fire ends, Rare's hold of the home pad again
      }
      if (m.follow_state)
      {
        // the Bridge's first squad: back to Rare's hold of his home pad
        if (L32(base, task + kTaskState) == 3)
        {
          S32(base, task + kTaskState, 0);
        }
        S32(base, task + kBriAHome, m.saved_home);
        m.follow_state = false;
      }
      if (m.held)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
      }
    }
    REXLOG_INFO("pdz_squad_orders: {}: {} ends ({})", ManName(level, i), Name(m.order), why);
    m.order = Order::kNone;
    m.paused = m.parked = m.real_cover = m.held = false;
  }

  // The Bridge's first squad (class 8209C820, variants 1-6): Rare gives them no following.
  bool FirstSquad(const uint8_t *base, int level, uint32_t task)
  {
    return level == kBridge && Ok(base, task, 0x50) && L32(base, task) == kBriTaskA && base[task + 0x48] >= 1;
  }
  bool FollowOff(const uint8_t *base, int level, uint32_t task)
  {
    return FirstSquad(base, level, task) && !REXCVAR_GET(pdz_squad_orders_bridge_first_follow_Mon30Nov);
  }

  void GiveOrder(PPCContext &ctx, uint8_t *base, int level, int i, Order order, const char *why)
  {
    Man &m = g.men[i];
    const uint32_t task = TaskOf(base, level, m.character);
    if (!task)
    {
      return;
    }
    if (order == Order::kFollow && FollowOff(base, level, task))
    {
      REXLOG_INFO("pdz_squad_orders: {} does not take FOLLOW ({}): the first squad's following is switched off", ManName(level, i), why);
      return;
    }
    if (m.order != Order::kNone && m.order != order)
    {
      EndOrder(ctx, base, level, i, task, "a new order");
    }
    m.order = order;
    m.paused = false;
    const uint32_t group = GroupOf(base, level, task);
    REXLOG_INFO("pdz_squad_orders: {} takes {} ({}): task {:08X} state {}, Rare's pad group {}, {:.1f} m from Jo{}", ManName(level, i),
                Name(order), why, task, L32(base, task + kTaskState), group, Jo(base) ? Dist(base, m.character, Jo(base)) / 100.0f : -1.0f,
                Fighting(base, m.character) ? "; he is fighting (Rare's fight task on top): it takes hold after the fight" : "");
  }

  // ---- before / after Rare's update of a man's task ----
  void OutpostBefore(PPCContext &ctx, uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const uint32_t c = m.character;
    const float now = Now(base);
    const uint32_t st = L32(base, task + kTaskState);
    if (m.parked && st != kOutParked && st != 0)
    {
      // Rare's own message took him (0x18: his patrol): the order is over
      m.parked = false;
      EndOrder(ctx, base, kOutpost, i, task, "Rare's script took him from our hold");
      return;
    }
    const bool allowed = Allowed(base, kOutpost, task, m);
    if (allowed == m.paused)
    {
      m.paused = !allowed;
      REXLOG_INFO("pdz_squad_orders: {}: {} {} (task state {}, bits {:08X})", ManName(kOutpost, i), Name(m.order),
                  allowed ? "resumes: his companion state is back" : "pauses: a scripted move of Rare's", st, L32(base, task + kOutBits));
    }
    if (!allowed)
    {
      if (m.parked && st == kOutParked)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        S32(base, task + kTaskState, 0); // Rare's state 0 reads the bits and starts its move
        m.parked = false;
      }
      return;
    }
    const uint32_t group = L32(base, task + kOutGroup);
    if (m.order == Order::kFollow)
    {
      if (group)
      {
        // withheld for this update only: Rare's state 0 follows Jo when the man has no pad group (8236E070)
        m.saved_group = group;
        m.saved_cover = L32(base, task + kOutCover);
        m.saved_copy = L32(base, c + kPadGroupCopy);
        S32(base, task + kOutGroup, 0);
        S32(base, task + kOutCover, 0);
        S32(base, c + kPadGroupCopy, 0);
        base[task + kOutOnPad] = 0;
        base[task + kOutBlocked] = 0;
        m.withheld = true;
      }
      return;
    }
    if (m.order == Order::kStorm)
    {
      // Rare's fight rule (8236C724): an enemy, and "near Jo in the last 10 s", and 3 s since the last fight ended
      SD(base, task + kOutNearJo, double(now));
      base[task + kOutFought] = 0;
      return;
    }
    if (m.order == Order::kCover)
    {
      const bool real = group != 0;
      if (real != m.real_cover || (!real && !m.parked))
      {
        m.real_cover = real;
        if (real)
        {
          if (m.parked && st == kOutParked)
          {
            pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
            S32(base, task + kTaskState, 0);
          }
          m.parked = false;
          REXLOG_INFO("pdz_squad_orders: {}: COVER = Rare's own pad cover: pad group {} (cover type {}), his task in Rare's state 0",
                      ManName(kOutpost, i), group, L32(base, task + kOutCover));
        }
        else
        {
          pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
          EndFollowTask(ctx, base, task);
          QueueCrouch(ctx, base, task, c);
          S32(base, task + kTaskState, kOutParked);
          m.parked = true;
          m.park_state = kOutParked;
          m.home_state = 0;
          m.fight_start_seen = LD(base, task + kOutFightStart);
          REXLOG_INFO("pdz_squad_orders: {}: COVER with no pad group of Rare's: he holds here, crouched (Rare's fallback crouch), his "
                      "task parked in state {}",
                      ManName(kOutpost, i), kOutParked);
        }
      }
      if (m.parked)
      {
        SD(base, task + kOutNearJo, double(now)); // he defends himself while Jo is away
        const double fs = LD(base, task + kOutFightStart);
        if (fs != m.fight_start_seen)
        {
          m.fight_start_seen = fs; // a fight of Rare's cleared his queue: the crouch again
          QueueCrouch(ctx, base, task, c);
        }
      }
    }
  }
  void OutpostAfter(uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    if (!m.withheld)
    {
      return;
    }
    m.withheld = false;
    if (L32(base, task + kOutGroup) == 0) // (a message inside the update would have set its own)
    {
      S32(base, task + kOutGroup, m.saved_group);
      S32(base, task + kOutCover, m.saved_cover);
      S32(base, m.character + kPadGroupCopy, m.saved_copy);
    }
  }

  void EscapeBefore(PPCContext &ctx, uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const uint32_t st = L32(base, task + kTaskState);
    const bool allowed = Allowed(base, kEscape, task, m);
    if (allowed == m.paused)
    {
      m.paused = !allowed;
      REXLOG_INFO("pdz_squad_orders: {}: {} {} (task state {:#x}, bits {:08X} {:08X})", ManName(kEscape, i), Name(m.order),
                  allowed ? "resumes: his companion state is back" : "pauses: a scripted move of Rare's", st, L32(base, task + kEscBits),
                  L32(base, task + kEscBits + 4));
      if (!allowed && m.held)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        m.held = false;
      }
    }
    if (!allowed)
    {
      return;
    }
    const uint32_t set = L32(base, task + kEscSet);
    if (m.order == Order::kFollow)
    {
      if (set)
      {
        // withheld for this update only: Rare's state 0 follows Jo when the man has no pad set (822CFB40)
        m.saved_group = set;
        m.saved_cover = L32(base, task + kEscCover);
        S32(base, task + kEscSet, 0);
        S32(base, task + kEscCover, 0);
        base[task + kEscInPosition] = 0;
        m.withheld = true;
      }
      return;
    }
    if (m.order == Order::kCover)
    {
      const bool real = set != 0;
      if (real != m.real_cover || (!real && !m.held))
      {
        m.real_cover = real;
        if (real)
        {
          if (m.held)
          {
            pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
          }
          m.held = false;
          REXLOG_INFO("pdz_squad_orders: {}: COVER = Rare's own pad cover: pad set {} (cover type {})", ManName(kEscape, i), set,
                      L32(base, task + kEscCover));
        }
        else
        {
          m.held = true;
          base[task + kEscDropFollow] = 1; // Rare's update removes a running go-to-Jo (822CF288)
          REXLOG_INFO("pdz_squad_orders: {}: COVER with no pad set of Rare's: he holds here, crouched (Rare's pad-less crouch "
                      "aim, cover type 5), no following",
                      ManName(kEscape, i));
        }
      }
      if (m.held)
      {
        // for this update only: "in position", Rare's cover type 5 (crouch aim, needs no pad), and no follow start
        m.saved_follow_start = LF(base, task + kEscFollowStart);
        SF(base, task + kEscFollowStart, 1.0e12f);
        base[task + kEscInPosition] = 1;
        S32(base, task + kEscCover, 5);
        m.hold_written = true;
      }
    }
  }
  void EscapeAfter(uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    if (m.withheld)
    {
      m.withheld = false;
      if (L32(base, task + kEscSet) == 0)
      {
        S32(base, task + kEscSet, m.saved_group);
        S32(base, task + kEscCover, m.saved_cover);
      }
    }
    if (m.hold_written)
    {
      m.hold_written = false;
      SF(base, task + kEscFollowStart, m.saved_follow_start);
      if (L32(base, task + kEscSet) == 0)
      {
        base[task + kEscInPosition] = 0;
        S32(base, task + kEscCover, 0);
      }
    }
  }

  // The Bridge, class 8209C820: Jonathan (variant 0) and the first squad (1-6).
  void BridgeABefore(PPCContext &ctx, uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const uint32_t c = m.character;
    const float now = Now(base);
    const uint32_t st = L32(base, task + kTaskState);
    const bool jon = base[task + 0x48] == 0;
    const bool allowed = Allowed(base, kBridge, task, m);
    if (allowed == m.paused)
    {
      m.paused = !allowed;
      REXLOG_INFO("pdz_squad_orders: {}: {} {} (task state {}, bits {:08X})", ManName(kBridge, i), Name(m.order),
                  allowed ? "resumes: his companion state is back" : "pauses: Rare's script has him", st, L32(base, task + kBriABits));
    }
    if (!allowed)
    {
      if (m.parked && st == m.park_state)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        S32(base, task + kTaskState, m.home_state); // Rare's state reads its bits (message 1: his run to the bunker)
        m.parked = false;
      }
      if (m.follow_state)
      {
        S32(base, task + kBriAHome, m.saved_home);
        m.follow_state = false; // (message 0x15 has written state 16 itself)
      }
      return;
    }
    const auto unpark = [&] {
      if (m.parked && st == m.park_state)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        S32(base, task + kTaskState, m.home_state);
      }
      m.parked = false;
    };
    const auto park = [&](uint32_t home) {
      pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
      EndFollowTask(ctx, base, task);
      QueueCrouch(ctx, base, task, c);
      S32(base, task + kTaskState, kBriParkedA);
      m.parked = true;
      m.park_state = kBriParkedA;
      m.home_state = home;
      m.fight_start_seen = LD(base, task + 0x90);
    };
    if (jon)
    {
      if (m.order == Order::kFollow)
      {
        unpark(); // Rare's state 3 is his following
        return;
      }
      if (m.order == Order::kStorm)
      {
        unpark();
        // Rare's message 0 (objective 0 done) turns his cover-zone mode off: the plain following and the full fight.
        // Its bit for this update only (put back after it unless Rare has sent it), and "near Jo" kept fresh.
        m.bit0_set = !(L32(base, task + kBriABits) & 1);
        if (m.bit0_set)
        {
          S32(base, task + kBriABits, L32(base, task + kBriABits) | 1);
        }
        base[task + 0x4C] = 0;
        SD(base, task + kBriANearJo, double(now));
        return;
      }
      // COVER: at a cover pad of Rare's (state 6) that is Rare's own cover; else he holds here, crouched
      const bool real = st == 6 || st == 10;
      if (real != m.real_cover || (!real && !m.parked))
      {
        m.real_cover = real;
        if (real)
        {
          REXLOG_INFO("pdz_squad_orders: Jonathan: COVER = Rare's own cover pad (his state {})", st);
        }
        else if (st == 3)
        {
          park(3);
          REXLOG_INFO("pdz_squad_orders: Jonathan: COVER away from Rare's cover pads: he holds here, crouched, his task parked in "
                      "Rare's own parked state 0x11");
        }
      }
      if (m.parked)
      {
        SD(base, task + kBriANearJo, double(now)); // he defends himself while Jo is away
        const double fs = LD(base, task + 0x90);
        if (fs != m.fight_start_seen)
        {
          m.fight_start_seen = fs;
          QueueCrouch(ctx, base, task, c);
        }
      }
      return;
    }
    // the first squad
    if (m.order == Order::kCover)
    {
      if (m.follow_state)
      {
        EndFollowTask(ctx, base, task);
        if (st == 3)
        {
          S32(base, task + kTaskState, 0);
        }
        S32(base, task + kBriAHome, m.saved_home);
        m.follow_state = false;
      }
      if (!m.real_cover)
      {
        m.real_cover = true;
        REXLOG_INFO("pdz_squad_orders: {}: COVER = Rare's own hold of his home pad with its wall cover (his state {})", ManName(kBridge, i),
                    L32(base, task + kTaskState));
      }
      return;
    }
    if (m.order == Order::kStorm)
    {
      if (m.follow_state)
      {
        EndFollowTask(ctx, base, task);
        S32(base, task + kBriAHome, m.saved_home);
        m.follow_state = false;
        S32(base, task + kTaskState, 4);
      }
      // what Rare's message 0 does for them: free fire (state 4, both fight flags), and "near Jo" kept fresh
      base[task + kBriAFightA] = 1;
      base[task + kBriAFightB] = 1;
      if (st == 0 || st == 1)
      {
        S32(base, task + kTaskState, 4);
      }
      SD(base, task + kBriANearJo, double(now));
      return;
    }
    if (m.order == Order::kFollow)
    {
      // Rare gives them no following of their own: Jonathan's state 3 (its following is not tied to him; its cover
      // zone and its scripted exit are his alone), his lines kept silent, and the home pad moved along
      if (!m.follow_state && (st == 0 || st == 1 || st == 4))
      {
        m.follow_state = true;
        m.saved_home = L32(base, task + kBriAHome);
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        base[task + kBriAFightA] = 1;
        base[task + kBriAFightB] = 1;
        S32(base, task + kTaskState, 3);
        REXLOG_INFO("pdz_squad_orders: {}: FOLLOW: his task in Jonathan's following state 3 (Rare's go-to-Jo), home pad {:08X} kept",
                    ManName(kBridge, i), m.saved_home);
      }
      if (m.follow_state)
      {
        SD(base, task + kBriASpoke, double(now));
        const uint32_t pad = L32(base, c + 0xB4);
        if (Ok(base, pad, 0x60))
        {
          S32(base, task + kBriAHome, pad);
        }
      }
    }
  }
  void BridgeAAfter(uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    if (m.bit0_set)
    {
      m.bit0_set = false;
      S32(base, task + kBriABits, L32(base, task + kBriABits) & ~1u);
    }
  }

  // The Bridge, class 8209C888: the squad that crosses the bridge (the pad group design).
  void BridgeBBefore(PPCContext &ctx, uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const uint32_t c = m.character;
    const uint32_t st = L32(base, task + kTaskState);
    const uint32_t group = L32(base, task + kBriBGroup);
    const auto withhold = [&] {
      m.saved_group = group;
      m.saved_cover = L32(base, task + kBriBStance);
      m.saved_copy = L32(base, c + kPadGroupCopy);
      S32(base, task + kBriBGroup, 0);
      m.withheld = true;
    };
    if (m.order != Order::kCover && m.parked)
    {
      if (st == 1)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        S32(base, task + kTaskState, 0);
      }
      m.parked = false;
    }
    if (m.order == Order::kFollow)
    {
      if (group)
      {
        // withheld for this update only: Rare's update follows Jo when the man has no pad group (822979A0)
        withhold();
        S32(base, task + kBriBStance, 0);
        S32(base, c + kPadGroupCopy, 0);
        base[task + kBriBOnPad] = 0;
      }
      return;
    }
    if (m.order == Order::kStorm)
    {
      // Rare's rule: no fight while he walks to a new group (822976AC). With a target he fights at once.
      if (group && !base[task + kBriBOnPad] && Ok(base, L32(base, c + kTarget), 0x100))
      {
        withhold();
      }
      return;
    }
    if (m.order == Order::kCover)
    {
      const bool real = group != 0;
      if (real != m.real_cover || (!real && !m.parked))
      {
        m.real_cover = real;
        if (real)
        {
          if (m.parked && st == 1)
          {
            pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
            S32(base, task + kTaskState, 0);
          }
          m.parked = false;
          REXLOG_INFO("pdz_squad_orders: {}: COVER = Rare's own pad cover: pad group {} (stance {})", ManName(kBridge, i), group,
                      L32(base, task + kBriBStance));
        }
        else
        {
          pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
          EndFollowTask(ctx, base, task);
          QueueCrouch(ctx, base, task, c);
          S32(base, task + kTaskState, 1); // any state but 0 skips all but Rare's fight (82297808)
          m.parked = true;
          m.park_state = 1;
          m.home_state = 0;
          REXLOG_INFO("pdz_squad_orders: {}: COVER with no pad group of Rare's: he holds here, crouched, his task held (state 1)",
                      ManName(kBridge, i));
        }
      }
    }
  }
  void BridgeBAfter(uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    if (!m.withheld)
    {
      return;
    }
    m.withheld = false;
    if (L32(base, task + kBriBGroup) == 0)
    {
      S32(base, task + kBriBGroup, m.saved_group);
      if (m.order == Order::kFollow)
      {
        S32(base, task + kBriBStance, m.saved_cover);
        S32(base, m.character + kPadGroupCopy, m.saved_copy);
      }
    }
  }

  int ManOfTask(const uint8_t *base, uint32_t task)
  {
    const uint32_t c = L32(base, task + kTaskCharacter);
    for (int i = 0; i < g.count; ++i)
    {
      if (g.men[i].character && g.men[i].character == c)
      {
        return i;
      }
    }
    return -1;
  }

  // ---- speech ----
  // The cue Rare's speech would build for a voice event of this man: his voice set's name (the index at +12704 into
  // Rare's set order) and the event's name (Rare's table of 171 names at 82D2ADE8), e.g. JON_AFFIRMATIVE.
  std::string EventCue(const uint8_t *base, uint32_t c, uint32_t event)
  {
    static const char *const kSets[] = {"CARRINGTON", "CHANDRA", "CLAY",     "DRCARROL", "ELITE1",   "ELITE2",   "ELITE3",
                                        "GANGSTA1",   "GANGSTA2", "GANGSTA3", "JACK",     "JO",       "JON",      "KILLIAN",
                                        "MAIHEM",     "SCI1",     "SCI2",     "TROOPER1", "TROOPER2", "TROOPER3", "VIRGIL",
                                        "WOMAN1",     "WOMAN2",   "ZEIGLER",  "ZHANGLI"};
    constexpr uint32_t kVoiceIndex = 12704, kEventNames = 0x82D2ADE8;
    const uint32_t set = Ok(base, c, 0x3300) ? L32(base, c + kVoiceIndex) : 0xFFFFFFFFu;
    const uint32_t text = event < 171 && Ok(base, kEventNames + 4 * event, 4) ? L32(base, kEventNames + 4 * event) : 0;
    if (set >= std::size(kSets) || !Ok(base, text, 48))
    {
      return {};
    }
    std::string cue = std::string("XACT_SOUNDBANK_") + kSets[set] + "_";
    for (int i = 0; i < 48 && base[text + i] >= 0x20 && base[text + i] < 0x7F; ++i)
    {
      cue += char(base[text + i]);
    }
    return cue;
  }

  void SayEvent(PPCContext &ctx, uint8_t *base, uint32_t c, uint32_t event, double delay_s = 0.0)
  {
    // Merge of Mon 30 Nov: a line WE ask of a man goes through the level's radio queue with him as the speaker
    // (pdz::tauntx::Say: the one path of Jo's order, the boss taunts and their reactions), so Rare's radio rule lowers
    // the music under it exactly as under those. A man Rare's level has silenced speaks only with the unmute switch
    // on, as before. If his cue is not in a loaded table, the line is one of his barks as before.
    if (REXCVAR_GET(pdz_squad_orders_radio_lines_Mon30Nov))
    {
      const bool limited = Ok(base, c, 0x3300) && ((L32(base, c + 0x187C) & 0x4) != 0 || (L32(base, c + 0x1880) & 0x00800000u) != 0);
      if (limited && !REXCVAR_GET(pdz_squad_orders_unmute_Sun29Nov))
      {
        REXLOG_INFO("pdz_squad_orders: voice event {} on {:08X}: Rare's level has limited his voice (the unmute switch is off): not said", event, c);
        return;
      }
      const std::string cue = EventCue(base, c, event);
      if (!cue.empty() && pdz::tauntx::Say(ctx, base, cue.c_str(), c, 2.0))
      {
        REXLOG_INFO("pdz_squad_orders: voice event {} on {:08X}: {} queued on the level's radio queue with him as the speaker{}", event, c,
                    cue.c_str() + 15, limited ? " (Rare's voice limit on him does not apply to radio lines)" : "");
        return;
      }
      REXLOG_INFO("pdz_squad_orders: voice event {} on {:08X}: {} is not in a loaded cue table: one of his barks instead", event, c,
                  cue.empty() ? "(no cue name)" : cue.c_str() + 15);
    }
    // Rare's say-event refuses every event but 111-117 for a character whose flag word +0x187C has bit 0x4 (8262AAA4):
    // Outpost's two freed troopers carry it. For our one line the bit is lifted around the call.
    // It also refuses every event for a character with bit 0x00800000 in +0x1880 (8262AAE0): Jonathan carries it in
    // Trinity Escape (his lines there come from the level script).
    const uint32_t flags = L32(base, c + 0x187C), flags2 = L32(base, c + 0x1880);
    const bool muted = ((flags & 0x4) != 0 || (flags2 & 0x00800000u) != 0) && REXCVAR_GET(pdz_squad_orders_unmute_Sun29Nov);
    if (muted)
    {
      S32(base, c + 0x187C, flags & ~0x4u);
      S32(base, c + 0x1880, flags2 & ~0x00800000u);
    }
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = c + kVoice;
    frame.ctx.r4.u64 = event;
    frame.ctx.r5.u64 = 1;
    frame.ctx.r6.u64 = 1; // Rare's own "skip the speaker's gap rules" (8262AA40)
    frame.ctx.f1.f64 = delay_s;
    sub_8262AA40(frame.ctx, base);
    if (muted)
    {
      S32(base, c + 0x187C, L32(base, c + 0x187C) | (flags & 0x4));
      S32(base, c + 0x1880, L32(base, c + 0x1880) | (flags2 & 0x00800000u));
    }
    REXLOG_INFO("pdz_squad_orders: voice event {} on {:08X}{}: {} (his pending event {}, voice flags {:08X} / {:08X})", event, c,
                muted ? " (Rare's voice limit on him lifted for this line)" : "",
                L32(base, c + kVoice + 216) == event ? "taken by Rare's speech" : "NOT taken", L32(base, c + kVoice + 216), L32(base, c + 0x187C),
                L32(base, c + 0x1880));
  }
  // (Rare's speech update drops a new request while the last line's speech task still lives, speech +64: 8262A5D8)
  // (Mon 30 Nov: or a radio line of his plays or waits)
  bool Speaking(const uint8_t *base, uint32_t c)
  {
    return Ok(base, c, 0x3300) && (L32(base, c + kSpeaking) != 0 || L32(base, c + kVoice + 64) != 0 || !pdz::tauntx::SpeakerQuiet(base, c));
  }
  const char *CueOf(Order o) { return o == Order::kFollow ? pdz::squad::kCueFollow : o == Order::kStorm ? pdz::squad::kCueStorm : pdz::squad::kCueCover; }

  // Jonathan's men near him who can take an order now.
  int RelayMen(const uint8_t *base, int level, int out[kMaxMen])
  {
    int n = 0;
    const float reach = float(REXCVAR_GET(pdz_squad_orders_relay_m_Sun29Nov)) * 100.0f;
    for (int i = 1; i < g.count; ++i)
    {
      const Man &m = g.men[i];
      const uint32_t task = Alive(base, m.character) ? TaskOf(base, level, m.character) : 0;
      if (task && Alive(base, g.men[0].character) && Dist(base, m.character, g.men[0].character) <= reach && Allowed(base, level, task, m))
      {
        out[n++] = i;
      }
    }
    return n;
  }

  void StartExchange(PPCContext &ctx, uint8_t *base, int level, int i, Order order, const char *how)
  {
    const uint32_t jo = Jo(base);
    const char *cue = CueOf(order);
    const bool said = jo && pdz::tauntx::Say(ctx, base, cue, jo, 2.0);
    int men[kMaxMen];
    g.phase = 1;
    g.seq_order = order;
    g.seq_man = i;
    g.relay = i == 0 && RelayMen(base, level, men) > 0;
    g.spoke = false;
    g.phase_at = Now(base);
    REXLOG_INFO("pdz_squad_orders: {} ({}): {} for {}; Jo's cue {} {}{}", how, LevelName(level), Name(order), ManName(level, i), cue,
                said ? "queued on the radio queue with Jo as the speaker" : "NOT queued (not in a loaded cue table)",
                g.relay ? "; Jonathan will pass it on to his men" : "");
  }

  void ExchangeTick(PPCContext &ctx, uint8_t *base, int level)
  {
    if (!g.phase)
    {
      return;
    }
    const float now = Now(base), t = now - g.phase_at;
    const uint32_t jo = Jo(base);
    Man &m = g.men[g.seq_man];
    if (!jo || !Alive(base, m.character))
    {
      REXLOG_INFO("pdz_squad_orders: the exchange is dropped (the player or the man is gone)");
      g.phase = 0;
      return;
    }
    const auto next = [&](int phase) {
      g.phase = phase;
      g.phase_at = now;
      g.spoke = false;
    };
    // a line: started within 3 s (else given up), then ended; 9 s at most
    const auto line_over = [&](bool speaking, float start_wait) {
      if (speaking)
      {
        g.spoke = true;
      }
      return (g.spoke && !speaking) || (!g.spoke && t > start_wait) || t > 9.0f;
    };
    if (g.phase == 1)
    {
      // (her line goes through the level's radio queue: Rare's own "a line is playing / queued" tests, as the boss
      // exchanges use them; her speech field +0x1EA0 stays 0 on this path)
      const bool speaking = L32(base, jo + kJoSpeaking) != 0 || (Call(ctx, base, sub_822011B0, 0, 0xFF) & 0xFF) != 0 ||
                            (Call(ctx, base, sub_82201268, 0) & 0xFF) != 0;
      if (!line_over(speaking, 3.5f))
      {
        return;
      }
      REXLOG_INFO("pdz_squad_orders: Jo's line {} ({:.1f} s)", g.spoke ? "ended" : "was NOT seen on the radio queue", t);
      GiveOrder(ctx, base, level, g.seq_man, g.seq_order, "Jo's order");
      if (g.seq_man != 0 || !g.relay || REXCVAR_GET(pdz_squad_orders_jon_affirm_Sun29Nov))
      {
        SayEvent(ctx, base, m.character, kEvAffirmative);
        REXLOG_INFO("pdz_squad_orders: {} answers: Rare's voice event 90 (AFFIRMATIVE) asked", ManName(level, g.seq_man));
      }
      next(2);
      return;
    }
    if (g.phase == 2)
    {
      if (!line_over(Speaking(base, m.character), 2.5f))
      {
        return;
      }
      REXLOG_INFO("pdz_squad_orders: {}'s answer {} ({:.1f} s)", ManName(level, g.seq_man), g.spoke ? "ended" : "was not heard to start", t);
      int men[kMaxMen];
      const int n = g.relay ? RelayMen(base, level, men) : 0;
      if (!n)
      {
        g.phase = 0;
        g.cooldown_until = now + 1.5f;
        return;
      }
      // Jonathan's bark to his men: Rare's unused squad-leader events
      g.bark = g.seq_order == Order::kFollow  ? kEvFollowOrder
               : g.seq_order == Order::kStorm ? kEvAdvance
               : m.real_cover || GroupOf(base, level, TaskOf(base, level, m.character)) ? kEvHideOrder
                                                                                                                         : kEvHoldOrder;
      SayEvent(ctx, base, m.character, g.bark, 0.2);
      for (int k = 0; k < n; ++k)
      {
        GiveOrder(ctx, base, level, men[k], g.seq_order, "Jonathan's relay");
      }
      REXLOG_INFO("pdz_squad_orders: Jonathan passes it on: Rare's voice event {} ({}) asked; {} of his men take {}", g.bark,
                  g.bark == kEvFollowOrder ? "COUNTER_FOLLLOW_ORDER" : g.bark == kEvHideOrder ? "COUNTER_HIDE_ORDER"
                                                                    : g.bark == kEvHoldOrder ? "COUNTER_HOLD_ORDER" : "ADVANCE_TEAM",
                  n, Name(g.seq_order));
      next(3);
      return;
    }
    if (g.phase == 3)
    {
      if (!line_over(Speaking(base, m.character), 2.5f))
      {
        return;
      }
      REXLOG_INFO("pdz_squad_orders: Jonathan's bark {} ({:.1f} s)", g.spoke ? "ended" : "was not heard to start", t);
      next(4);
      return;
    }
    // 4: a trooper's answer: Rare's own reply routine (8262B040) answers a squad leader's order half a second later
    // if they are one squad; if nobody has started after 1.2 s, the nearest man is asked by us.
    bool any = false;
    for (int i = 1; i < g.count; ++i)
    {
      any = any || Speaking(base, g.men[i].character);
    }
    if (any)
    {
      REXLOG_INFO("pdz_squad_orders: a trooper answers ({:.1f} s after the bark{})", t, g.spoke ? ", asked by us" : ": Rare's own reply routine");
      g.phase = 0;
      g.cooldown_until = now + 1.5f;
      return;
    }
    if (!g.spoke && t > 1.2f)
    {
      int men[kMaxMen];
      const int n = RelayMen(base, level, men);
      int best = -1;
      for (int k = 0; k < n; ++k)
      {
        if (best < 0 || Dist(base, g.men[men[k]].character, m.character) < Dist(base, g.men[best].character, m.character))
        {
          best = men[k];
        }
      }
      if (best >= 0)
      {
        SayEvent(ctx, base, g.men[best].character, kEvAffirmative);
        REXLOG_INFO("pdz_squad_orders: no answer from Rare's reply routine: {} asked for voice event 90 (AFFIRMATIVE)", ManName(level, best));
      }
      g.spoke = true; // (asked)
    }
    if (t > 4.0f)
    {
      REXLOG_INFO("pdz_squad_orders: no trooper was heard to answer");
      g.phase = 0;
      g.cooldown_until = now + 1.5f;
    }
  }

  // ---- the prompt ----
  void Hide(PPCContext &ctx, uint8_t *base, const char *why)
  {
    if (!g.shown)
    {
      return;
    }
    g.shown = false;
    pdz::allytalk::HidePrompt(ctx, base, g.script);
    REXLOG_INFO("pdz_squad_orders: prompt hidden ({})", why);
  }

  void PromptTick(PPCContext &ctx, uint8_t *base, int level)
  {
    const float now = Now(base);
    const uint32_t jo = Jo(base);
    const char *no = nullptr;
    int who = -1;
    if (!pdz::squad::LevelOn(level))
    {
      no = "the switch is off";
    }
    else if (!jo)
    {
      no = "no player";
    }
    else if (!g.bank_ok)
    {
      no = "jo_01_gen is not loaded";
    }
    else if (lab_stealth::CounterOpGameNow())
    {
      no = "a Counter-Op game";
    }
    else if (g.phase)
    {
      no = "an order is being given";
    }
    else if (pdz::tauntx::Busy())
    {
      no = "a boss taunt exchange is running"; // Mon 30 Nov merge: Outpost's Mai Hem exchange uses the same prompt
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
    else if (L32(base, jo + kJoSpeaking) != 0)
    {
      no = "Jo is speaking";
    }
    else if ((Call(ctx, base, sub_822011B0, 0, 0xFF) & 0xFF) != 0)
    {
      no = "a radio line is playing";
    }
    else
    {
      // the man under Jo's crosshair (Rare's aim ray: he or a part of his), green by Rare's colour test
      const uint32_t under = L32(base, jo + 0x1F34);
      const uint32_t owner = Ok(base, under, 0x60) ? L32(base, under + 0x5C) : 0;
      for (int i = 0; i < g.count; ++i)
      {
        const uint32_t c = g.men[i].character;
        if (c && (under == c || owner == c))
        {
          const uint32_t colour = Call(ctx, base, sub_8254E1C0, jo, under);
          static uint32_t s_last = 0xFFFFFFFFu;
          if (s_last != ((uint32_t(i) << 8) | colour))
          {
            s_last = (uint32_t(i) << 8) | colour;
            REXLOG_INFO("pdz_squad_orders: under Jo's crosshair: {} (object {:08X}); Rare's colour {} ({})", ManName(level, i), under, colour,
                        colour == 2 ? "green, a friend" : colour == 1 ? "red" : "the crosshair's own");
          }
          if (colour == 2)
          {
            who = i;
          }
        }
      }
      if (Log())
      {
        static uint32_t s_under = 0xFFFFFFFFu;
        if (under != s_under)
        {
          s_under = under;
          REXLOG_INFO("pdz_squad_orders: under Jo's crosshair: object {:08X} (class {:08X}, its owner {:08X})", under,
                      Ok(base, under, 4) ? L32(base, under) : 0, owner);
        }
      }
      if (who >= 0 && who != g.target && g.shown)
      {
        Hide(ctx, base, "the crosshair is on another man");
      }
      if (who < 0 && g.shown && g.target >= 0 &&
          (pdz::allytalk::AimOffDeg(base, jo, g.men[g.target].character) <= pdz::allytalk::KeepDeg() ||
           now - g.green_at < float(pdz::allytalk::GraceS())))
      {
        who = g.target; // kept: her aim is still near him, or within the grace time
        if (pdz::allytalk::AimOffDeg(base, jo, g.men[g.target].character) <= pdz::allytalk::KeepDeg())
        {
          g.green_at = now;
        }
      }
      else if (who >= 0)
      {
        g.green_at = now;
      }
      if (who < 0)
      {
        no = "Jo's crosshair is not green on one of the men";
      }
      else
      {
        const Man &m = g.men[who];
        const uint32_t task = Alive(base, m.character) ? TaskOf(base, level, m.character) : 0;
        if (!task)
        {
          no = "he is dead or has no squad task";
        }
        else if (!Allowed(base, level, task, m))
        {
          no = "Rare's script has him (a scripted move, or not released yet)";
        }
        else if (Dist(base, m.character, jo) > 1500.0f + (g.shown ? 50.0f : 0.0f))
        {
          no = "too far";
        }
        else if (!g.shown && Speaking(base, m.character))
        {
          no = "he is speaking"; // (it does not come up over a line of his; once up it stays: men bark all through a fight)
        }
        else if (!REXCVAR_GET(pdz_squad_orders_in_fights_Sun29Nov))
        {
          if (now - g.fight_at > 0.3f)
          {
            g.fight_at = now;
            g.fight = pdz::allytalk::FightNear(base, jo, m.character) || Fighting(base, m.character);
          }
          if (g.fight || (L32(base, m.character + kEvents) & 0x2) || (L32(base, m.character + kAlert) & 0x30))
          {
            no = "a fight (pdz_squad_orders_in_fights_Sun29Nov is off)";
          }
        }
      }
    }
    if (no)
    {
      g.why_not = no;
      Hide(ctx, base, no);
      return;
    }
    if (!g.shown)
    {
      // (the Bridge's first squad with its following switched off: the UP slot stays empty)
      const uint32_t up = FollowOff(base, level, TaskOf(base, level, g.men[who].character)) ? 0 : kIdFollow;
      if (!pdz::allytalk::ShowPrompt(ctx, base, g.script, kIdCover, up, kIdStorm, jo, g.men[who].character))
      {
        g.why_not = "another prompt is up";
        return;
      }
      g.shown = true;
      g.target = who;
      REXLOG_INFO("pdz_squad_orders: prompt shown (Rare's CommsRing: LEFT COVER, UP FOLLOW, RIGHT STORM) on {} ({:08X}), {:.1f} m "
                  "from Jo, Rare's crosshair colour 2 (green); his order now: {}{}",
                  ManName(level, who), g.men[who].character, Dist(base, g.men[who].character, jo) / 100.0f, Name(g.men[who].order),
                  Fighting(base, g.men[who].character) ? "; he is fighting" : "");
      return;
    }
    const uint32_t pick = pdz::allytalk::Pick(base, g.script);
    if (pick == kIdCover || pick == kIdFollow || pick == kIdStorm)
    {
      Hide(ctx, base, "a pick");
      StartExchange(ctx, base, level, g.target, pick == kIdCover ? Order::kCover : pick == kIdFollow ? Order::kFollow : Order::kStorm,
                    pick == kIdCover ? "pick LEFT" : pick == kIdFollow ? "pick UP" : "pick RIGHT");
    }
  }

  // ---- the test tool ----
  void TestTool(PPCContext &ctx, uint8_t *base, int level)
  {
    const float now = Now(base);
    const uint32_t jo = Jo(base);
    if (g.watching && jo)
    {
      const bool speaking = L32(base, jo + kJoSpeaking) != 0;
      if (speaking && !g.speaking)
      {
        g.spoke_at = now;
        REXLOG_INFO("pdz_test: squad tool: Jo's speech component is speaking {} ({:.2f} s after the ask)", g.cue, now - g.asked_at);
      }
      else if (!speaking && g.speaking)
      {
        g.watching = false;
        REXLOG_INFO("pdz_test: squad tool: Jo's line {} ended: {:.2f} s long", g.cue, now - g.spoke_at);
      }
      else if (!speaking && now - g.asked_at > 15.0f)
      {
        g.watching = false;
        REXLOG_INFO("pdz_test: squad tool: Jo never spoke {} (15 s)", g.cue);
      }
      g.speaking = speaking;
    }
    if (g.aim_man >= 0 && jo)
    {
      const uint32_t c = g.aim_man < g.count ? g.men[g.aim_man].character : 0;
      const uint32_t under = L32(base, jo + 0x1F34);
      const bool on = c && (under == c || (Ok(base, under, 0x60) && L32(base, under + 0x5C) == c));
      if (on || !c || now > g.aim_until)
      {
        REXLOG_INFO("pdz_test: squad tool: aim search for {}: {} (pitch {:.0f} deg)", ManName(level, g.aim_man),
                    on ? "Rare's aim ray is on him" : "given up", g.aim_pitch);
        g.aim_man = -1;
      }
      else
      {
        g.aim_pitch = g.aim_pitch >= 24.0f ? -24.0f : g.aim_pitch + 1.0f;
        const float dx = LF(base, c + kPosition) - LF(base, jo + kPosition), dz = LF(base, c + kPosition + 8) - LF(base, jo + kPosition + 8);
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = jo;
        frame.ctx.f1.f64 = double(g.aim_pitch) * 3.14159265 / 180.0;
        frame.ctx.f2.f64 = double(std::atan2(dx, dz));
        sub_825AD3B0(frame.ctx, base);
      }
    }
    const std::string want = REXCVAR_GET(pdz_test_squad_Sun29Nov);
    if (want == g.tool_seen)
    {
      return;
    }
    g.tool_seen = want;
    std::string part[4];
    {
      size_t at = 0;
      for (int k = 0; k < 4 && at <= want.size(); ++k)
      {
        const size_t c = want.find(',', at);
        part[k] = want.substr(at, c == std::string::npos ? std::string::npos : c - at);
        at = c == std::string::npos ? want.size() + 1 : c + 1;
      }
    }
    const std::string &action = part[0];
    if (action.empty() || !jo)
    {
      return;
    }
    static uint32_t scratch = 0;
    if (!scratch)
    {
      scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(32);
    }
    const char *cue = action == "say_follow"  ? pdz::squad::kCueFollow
                      : action == "say_storm" ? pdz::squad::kCueStorm
                      : action == "say_cover" ? pdz::squad::kCueCover
                                              : nullptr;
    if (cue)
    {
      const bool found = pdz::squad::CueLoaded(ctx, base, cue);
      const bool said = found && pdz::tauntx::Say(ctx, base, cue, jo, 1.0);
      g.watching = false; // (her line goes through the radio queue: the speech field stays 0)
      g.speaking = false;
      g.asked_at = now;
      g.cue = cue;
      REXLOG_INFO("pdz_test: squad tool ({}): '{}': cue {} {}; {}", LevelName(level), want, cue,
                  found ? "found in a loaded cue table" : "NOT FOUND (jo_01_gen is not loaded)",
                  said ? "queued on the level's radio queue with Jo as the speaker" : "not queued");
      return;
    }
    if (action == "status")
    {
      for (int i = 0; i < g.count; ++i)
      {
        const Man &m = g.men[i];
        const uint32_t task = TaskOf(base, level, m.character);
        REXLOG_INFO("pdz_test: squad tool: status: {}: character {:08X} {}, task {:08X} state {}, pad group {}, order {}{}, {} for an order, "
                    "{:.1f} m from Jo{}",
                    ManName(level, i), m.character, Alive(base, m.character) ? "alive" : "dead / hidden / none", task,
                    task ? int(L32(base, task + kTaskState)) : -1, task ? GroupOf(base, level, task) : 0,
                    Name(m.order), m.paused ? " (paused)" : "", task && Allowed(base, level, task, m) ? "free" : "NOT free",
                    m.character ? Dist(base, m.character, jo) / 100.0f : -1.0f, m.character && Fighting(base, m.character) ? ", fighting" : "");
      }
      return;
    }
    if (action == "clear")
    {
      constexpr uint32_t kWorldFirst = 43212, kWorldEnd = 43216;
      const uint32_t world = L32(base, kGame + 24);
      int killed = 0;
      if (Ok(base, world + kWorldFirst, 8))
      {
        const uint32_t end = L32(base, world + kWorldEnd);
        uint32_t node = L32(base, world + kWorldFirst);
        for (int k = 0; node != end && Ok(base, node, 16) && k < 16384; ++k, node = L32(base, node + 12))
        {
          const uint32_t o = L32(base, node + 4);
          bool ours = o == jo;
          for (int i = 0; i < g.count; ++i)
          {
            ours = ours || g.men[i].character == o;
          }
          // hostile: Jo's team in his enemy word, and not of the friends' team bit
          if (!ours && Alive(base, o) && (L16(base, o + kEnemies) & L16(base, jo + kTeam)) && !(L16(base, o + kTeam) & 0x4) &&
              Dist(base, o, jo) < 6000.0f)
          {
            Call(ctx, base, sub_8252DE88, o, jo, 5, 1);
            ++killed;
          }
        }
      }
      REXLOG_INFO("pdz_test: squad tool: clear: {} hostile character(s) within 60 m of Jo killed with the game's own kill", killed);
      return;
    }
    if (action == "msg")
    {
      // a level message, as the level's own data sends them: msg,<type>,<id>,<param>
      const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
      const uint32_t manager = Ok(base, a + 0x2D8, 4) ? L32(base, a + 0x2D8) : 0;
      if (Ok(base, manager, 0x80))
      {
        base[scratch + 16] = 0;
        base[scratch + 17] = uint8_t(std::atoi(part[1].c_str()));
        base[scratch + 18] = uint8_t(std::atoi(part[2].c_str()));
        base[scratch + 19] = uint8_t(std::atoi(part[3].c_str()));
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = manager;
        frame.ctx.r4.u64 = 0;
        frame.ctx.r5.u64 = 0;
        frame.ctx.r6.u64 = 0;
        frame.ctx.r7.u64 = scratch + 16;
        sub_8214E520(frame.ctx, base);
        REXLOG_INFO("pdz_test: squad tool: level message {{{}, {}, {}}} sent through Rare's sub_8214E520", base[scratch + 17], base[scratch + 18],
                    base[scratch + 19]);
      }
      return;
    }
    if (action == "rescue" && level == kOutpost)
    {
      // the hostage room's release flag (Rare's message (8, 12) sets it when the room's guards are dealt with); Rare's
      // update then sends (8, 8) once Jo stands in the room (zone 3)
      const uint32_t flags = L32(base, g.script + 0x404);
      if (Ok(base, flags, 0x18))
      {
        const uint32_t w = L32(base, flags + 0xC);
        S32(base, flags + 0xC, w | 0x20);
        REXLOG_INFO("pdz_test: squad tool: rescue: the level's flag word +0xC {:08X} -> {:08X} (bit 0x20: the hostage room is clear); "
                    "Rare's update releases the three once Jo stands in the room",
                    w, w | 0x20);
      }
      return;
    }
    const int who = part[action == "order" ? 2 : 1].empty() ? 0 : std::atoi(part[action == "order" ? 2 : 1].c_str());
    if (who < 0 || who >= g.count || !Ok(base, g.men[who].character, 0x3300))
    {
      REXLOG_INFO("pdz_test: squad tool: '{}' not done (no such man in this level now)", want);
      return;
    }
    const uint32_t c = g.men[who].character;
    if (action == "aim")
    {
      // no move: Jo's look stepped until Rare's aim ray is on the man (4 s at most)
      g.aim_man = who;
      g.aim_pitch = -3.0f;
      g.aim_until = now + 4.0f;
      REXLOG_INFO("pdz_test: squad tool: aim: Jo's look is turned to {} ({:.1f} m away)", ManName(level, who), Dist(base, jo, c) / 100.0f);
      return;
    }
    if (action == "goto" || action == "bring")
    {
      const bool go = action == "goto";
      const uint32_t mover = go ? jo : c, fixed = go ? c : jo;
      float sx, sz;
      if (go)
      {
        const float dx = LF(base, jo + kPosition) - LF(base, c + kPosition), dz = LF(base, jo + kPosition + 8) - LF(base, c + kPosition + 8);
        const float len = std::sqrt(dx * dx + dz * dz);
        sx = len > 1.0f ? dx / len : 0.0f, sz = len > 1.0f ? dz / len : 1.0f;
      }
      else
      {
        const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f;
        sx = -std::sin(yaw), sz = -std::cos(yaw);
      }
      float far_cm = go ? 250.0f : 150.0f;
      if (go && !part[2].empty())
      {
        far_cm = std::clamp(float(std::atof(part[2].c_str())) * 100.0f, 100.0f, 6000.0f);
      }
      SF(base, scratch, LF(base, fixed + kPosition) + far_cm * sx);
      SF(base, scratch + 4, LF(base, fixed + kPosition + 4));
      SF(base, scratch + 8, LF(base, fixed + kPosition + 8) + far_cm * sz);
      Call(ctx, base, sub_825AD148, mover, scratch, 0);
      {
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = jo;
        frame.ctx.f1.f64 = 3.0 * 3.14159265 / 180.0;
        frame.ctx.f2.f64 = double(std::atan2(-sx, -sz)) + (go ? 0.0 : 3.14159265);
        sub_825AD3B0(frame.ctx, base);
      }
      g.aim_man = who; // then her look is stepped until Rare's aim ray is on him (3 s at most)
      g.aim_pitch = -3.0f;
      g.aim_until = now + 3.0f;
      REXLOG_INFO("pdz_test: squad tool: {}: {} put {:.1f} m {} {}, Jo aimed at him ({:.1f} m apart before)", action, go ? "Jo" : ManName(level, who),
                  far_cm / 100.0f, go ? "from" : "behind", go ? ManName(level, who) : "Jo", Dist(base, jo, c) / 100.0f);
      return;
    }
    if (action == "order")
    {
      const Order o = part[1] == "cover" ? Order::kCover : part[1] == "follow" ? Order::kFollow : part[1] == "storm" ? Order::kStorm : Order::kNone;
      const uint32_t task = TaskOf(base, level, c);
      if (o == Order::kNone || !task || g.phase || !Allowed(base, level, task, g.men[who]))
      {
        REXLOG_INFO("pdz_test: squad tool: '{}' not done ({})", want,
                    o == Order::kNone ? "unknown order" : !task ? "no squad task" : g.phase ? "an exchange is running" : "Rare's script has him");
        return;
      }
      StartExchange(ctx, base, level, who, o, "the test tool");
      return;
    }
    REXLOG_INFO("pdz_test: squad tool: '{}' not done (unknown action)", want);
  }
} // namespace

namespace pdz::squad
{
  void LevelTick(PPCContext &ctx, uint8_t *base, int level)
  {
    const float now = Now(base);
    const uint32_t script = Script(base, level);
    const bool bank = BankTick(ctx, base, level);
    if (!script)
    {
      return;
    }
    if (g.level != level || g.script != script || now + 1.0f < g.last_tick)
    {
      const std::string tool = g.tool_seen;
      const bool labels = g.labels;
      g = State{};
      g.tool_seen = tool;
      g.labels = labels;
      g.level = level;
      g.script = script;
      REXLOG_INFO("pdz_squad_orders: {}: level script {:08X}; squad orders {} (pdz_squad_orders_Sun29Nov and the level's switch)",
                  LevelName(level), script, LevelOn(level) ? "on" : "off");
    }
    g.last_tick = now;
    g.bank_ok = bank;
    if (!g.labels)
    {
      g.labels = pdz::allytalk::SetLabel(kIdCover, "COVER") && pdz::allytalk::SetLabel(kIdFollow, "FOLLOW") && pdz::allytalk::SetLabel(kIdStorm, "STORM");
    }
    // the men
    uint32_t chars[kMaxMen] = {};
    g.count = Collect(base, level, script, chars);
    for (int i = 0; i < g.count; ++i)
    {
      Man &m = g.men[i];
      if (m.character != chars[i])
      {
        if (m.order != Order::kNone)
        {
          REXLOG_INFO("pdz_squad_orders: {} is gone: his order {} is dropped", ManName(level, i), Name(m.order));
        }
        m = Man{};
        m.character = chars[i];
        if (chars[i])
        {
          REXLOG_INFO("pdz_squad_orders: {}: character {:08X}", ManName(level, i), chars[i]);
        }
      }
      if (m.character && m.order != Order::kNone && !Alive(base, m.character))
      {
        REXLOG_INFO("pdz_squad_orders: {} is dead: his order {} is dropped", ManName(level, i), Name(m.order));
        m.order = Order::kNone;
        m.paused = m.parked = m.real_cover = m.held = false;
      }
      if (m.character && m.order != Order::kNone && !LevelOn(level))
      {
        EndOrder(ctx, base, level, i, TaskOf(base, level, m.character), "the switch is off");
      }
      const bool fighting = m.character && Fighting(base, m.character);
      if (fighting != m.fighting)
      {
        m.fighting = fighting;
        if (m.order != Order::kNone)
        {
          REXLOG_INFO("pdz_squad_orders: {}: {} {}", ManName(level, i), Name(m.order),
                      fighting ? "kept under Rare's fight (Rare's fight task on top of his task)" : "goes on: Rare's fight is over");
        }
      }
    }
    if (Log() && now - g.status_at >= 4.0f)
    {
      g.status_at = now;
      for (int i = 0; i < g.count; ++i)
      {
        const Man &m = g.men[i];
        const uint32_t task = TaskOf(base, level, m.character);
        const uint32_t st = task ? L32(base, task + kTaskState) : 0xFFFFFFFFu;
        REXLOG_INFO("pdz_squad_orders: status: {}: state {}, group {}, order {}{}, {}{}", ManName(level, i), int32_t(st),
                    task ? GroupOf(base, level, task) : 0, Name(m.order), m.paused ? " (paused)" : "",
                    task && Allowed(base, level, task, m) ? "free" : "not free", m.fighting ? ", fighting" : "");
      }
      REXLOG_INFO("pdz_squad_orders: status: prompt {}{}{}", g.shown ? "up" : "not up", g.shown || !*g.why_not ? "" : ": ", g.shown ? "" : g.why_not);
      if (const uint32_t jo = Jo(base))
      {
        std::string aim;
        for (int i = 0; i < g.count; ++i)
        {
          if (g.men[i].character)
          {
            aim += fmt::format(" [{}: {:.1f} m, aim off {:.0f} deg, {:+.0f} cm up]", i, Dist(base, g.men[i].character, jo) / 100.0f,
                               pdz::allytalk::AimOffDeg(base, jo, g.men[i].character),
                               LF(base, g.men[i].character + kPosition + 4) - LF(base, jo + kPosition + 4));
          }
        }
        REXLOG_INFO("pdz_squad_orders: status: Jo at {:.0f} {:.0f} {:.0f}, view yaw {:.0f} pitch {:.0f}, under her crosshair {:08X};{}",
                    LF(base, jo + kPosition), LF(base, jo + kPosition + 4), LF(base, jo + kPosition + 8), LF(base, jo + kViewYaw),
                    LF(base, jo + kViewYaw + 4), L32(base, jo + 0x1F34), aim);
      }
    }
    TestTool(ctx, base, level);
    ExchangeTick(ctx, base, level);
    PromptTick(ctx, base, level);
  }

  void TaskBefore(PPCContext &ctx, uint8_t *base, int level, uint32_t task)
  {
    if (g.level != level || !TaskClass(base, level, task))
    {
      return;
    }
    const int i = ManOfTask(base, task);
    if (i < 0)
    {
      return;
    }
    Man &m = g.men[i];
    const uint32_t st = L32(base, task + kTaskState);
    if (st != m.last_state)
    {
      if (Log() || m.order != Order::kNone)
      {
        REXLOG_INFO("pdz_squad_orders: {}: task state {} -> {} (order {})", ManName(level, i), int32_t(m.last_state), st, Name(m.order));
      }
      m.last_state = st;
    }
    if (m.order == Order::kNone)
    {
      return;
    }
    if (level == kOutpost)
    {
      OutpostBefore(ctx, base, i, task);
    }
    else if (level == kEscape)
    {
      EscapeBefore(ctx, base, i, task);
    }
    else if (L32(base, task) == kBriTaskA)
    {
      BridgeABefore(ctx, base, i, task);
    }
    else
    {
      BridgeBBefore(ctx, base, i, task);
    }
  }

  void TaskAfter(PPCContext &ctx, uint8_t *base, int level, uint32_t task)
  {
    (void)ctx;
    if (g.level != level || !TaskClass(base, level, task))
    {
      return;
    }
    const int i = ManOfTask(base, task);
    if (i < 0)
    {
      return;
    }
    if (level == kOutpost)
    {
      OutpostAfter(base, i, task);
    }
    else if (level == kEscape)
    {
      EscapeAfter(base, i, task);
    }
    else if (L32(base, task) == kBriTaskA)
    {
      BridgeAAfter(base, i, task);
    }
    else
    {
      BridgeBAfter(base, i, task);
    }
  }
} // namespace pdz::squad

// Trinity Escape's and the Bridge's level script updates: Rare's update first, then ours. (Outpost's is hooked in
// maihem_outpost_Sun29Nov.cpp, which calls pdz::squad::LevelTick the same way.)
REX_HOOK_RAW(sub_822D7360)
{
  __imp__sub_822D7360(ctx, base);
  pdz::squad::LevelTick(ctx, base, pdz::squad::kEscape);
}
REX_HOOK_RAW(sub_8229CF88)
{
  __imp__sub_8229CF88(ctx, base);
  pdz::squad::LevelTick(ctx, base, pdz::squad::kBridge);
}

// Trinity Escape: Rare's "end the fight burst?" test (5 s bursts with 3 s between). Under STORM the burst goes on while
// his target is a live character; everything else is Rare's.
REX_HOOK_RAW(sub_822CEBB8)
{
  const uint32_t task = ctx.r3.u32, fight = ctx.r4.u32;
  if (g.level == kEscape && Ok(base, task, 0xF8) && L32(base, task) == kEscTask && Ok(base, fight, 0x50))
  {
    const int i = ManOfTask(base, task);
    const uint32_t c = L32(base, fight + 0x10);
    const uint32_t target = Ok(base, c, 0x3300) ? L32(base, c + kTarget) : 0;
    if (i >= 0 && g.men[i].order == Order::kStorm && !g.men[i].paused && base[task + kEscFightAllowed] && Alive(base, target))
    {
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_822CEBB8(ctx, base);
}

// The Bridge: the update of the bridge squad's task (class 8209C888), with the orders' calls before and after it.
REX_HOOK_RAW(sub_82297620)
{
  const uint32_t task = ctx.r3.u32;
  pdz::squad::TaskBefore(ctx, base, pdz::squad::kBridge, task);
  ctx.r3.u64 = task;
  __imp__sub_82297620(ctx, base);
  pdz::squad::TaskAfter(ctx, base, pdz::squad::kBridge, task);
}
