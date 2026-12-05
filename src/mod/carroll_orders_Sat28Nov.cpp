// Ally orders, round 1 (Sat 28 Nov 2026): Dr Carroll in Trinity | Infiltration, with Rare's 3-way context prompt.
//
// Rare recorded Jo's three escort orders for him (LV08_SPEECH_JO_01 wait, _02 follow, _03 lead on) and his reply
// (LV08_SPEECH_CAROLL_01); nothing in the game asks for them, and there is no order input or order state anywhere.
// What Rare did ship is used here as it is:
//   - the prompt: the CommsRing, shown by Rare's own show routine (sub_82151F48: level script, three label ids, the
//     player, the speaker) and hidden by sub_82152050; the pick comes back in script +0x3C8 as the label id;
//   - the exchange: Rare's Jo-AI conversation task (class 82093470, ctor sub_821E1740, update sub_821E1B48) on Carroll
//     with Jo as its target, walking an in-memory speech list in Rare's own format (header 0x28 bytes, then 80-byte
//     nodes): node 0's three options carry Jo's cue and the id of the reply node; a reply node carries his line and a
//     result value;
//   - his behaviour: Carroll's own task (class 8209EB3C, update sub_822BCE90, state at +0x58). States 5 / 6 / 7 are
//     Rare's leading (walk to pad 0xD82 with a go-to-pad task in his queue; stop when Jo is over 14 m behind; go on
//     when she is back within 10 m, with CAROLL_AHEAD_IDLES). States 1, 3 and 4 do nothing in Rare's table: an order
//     parks his task in one of them, so everything his update does before its state switch still runs every frame
//     (shooting near him -> state 9, his cower; the "same room" message; his health toggles). The moment Rare's code
//     takes his state anywhere else, the order is over.
//
// Two switches (both on; off = the level exactly as before):
//   pdz_carroll_orders_prompt_Sat28Nov  the prompt and the spoken exchange
//   pdz_carroll_orders_ai_Sat28Nov      what he does with the order
//
// Not Rare's (ours, kept as small as the job allows):
//   - the three labels WAIT / FOLLOW / LEAD ON (no such text exists: the text lookup sub_8264FF00 answers three ids
//     of our own, 0x5A5A0001-3, in the CommsRing's own text elements);
//   - when the prompt shows: Carroll has met Jo and is in Rare's leading or under an order, within the range and in
//     her view, nobody fighting or talking, no cutscene, and the cooldown after the last order is over;
//   - the prompt is shown BEFORE the conversation task exists and the task is started at the pick, on Jo's line.
//     Rare's task shows the prompt itself, but it is built for a one-off talk: while it waits for a pick it holds the
//     speaker in the conversation (his own task off the top of his stack), ducks the sound mix and counts as a
//     conversation. A prompt that is there whenever Jo stands by him would stop his leading each time;
//   - no walk-up and no "put your gun away": the task starts in its speak state (as an alerted speaker's does), and
//     Rare's weapon test (sub_8254BC28) answers "unarmed" inside this task's update only;
//   - FOLLOW: Rare's go-to-object task (sub_821D5678, the walk the conversation task brings a speaker up to Jo
//     with) has no queue channel (its channel slot is the empty base one), so it runs on top of his task stack, as
//     Rare queues it, and his own task waits under it: his reaction to shooting waits too. So the walk is short (to
//     within the companion distance, then his own task runs again and starts the next walk when Jo has moved off)
//     and it is watched every frame from the level script's update: shooting near him ends the walk at once, the way
//     it ends by itself, and his own task takes him (FollowWatch). pdz_carroll_orders_follow_walk_Sat28Nov = 0 is
//     the other way, all inside his own task: a go-to-pad task (sub_821A3438) in his queue, to the AI pad nearest
//     Jo. It never takes his task off the top, but it stops short where she stands away from the pads (6.9 m seen).
//   - While the conversation task is on top of his stack (2 to 3 s: Jo's line, his reply) his own task does not
//     run either. The order is given at his task's first update after it.
//
// Seen in the level (runs of 29 Nov): the setup puts him to sleep (out of the world, no AI) with 36 others of his
// wing; the script's handler wakes them on message type 7, number 5 (822C9B28), when Jo reaches the wing. He meets
// her (state 0xB, 3 s), says CAROLL_MEET_JO_REPLY and leads at a jog (about 3.5 m/s while she is within 7 m).
//
// Test tools (off): pdz_test_carroll_goto_Sat28Nov (each new non-zero value sends that wake message if he sleeps
// and puts Jo two metres from him), pdz_test_carroll_clear_Sat28Nov (kills the hostile guards near him, for
// scripted runs in which nobody fights).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>

#include "speech_polish_Sun29Nov.h"
#include "ally_talk_Sun29Nov.h" // Sun 29 Nov: the prompt, labels, list and conversation parts shared with the Jungle pilot
#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_carroll_orders_prompt_Sat28Nov, false, "Gameplay",
                    "Dr Carroll's orders (Trinity Infiltration, Sat 28 Nov): once he has met Jo, Rare's 3-way prompt "
                    "shows while he is close and in view (D-pad LEFT = WAIT, UP = FOLLOW, RIGHT = LEAD ON); a pick plays "
                    "Jo's recorded order and his recorded reply through Rare's conversation task. Off = no prompt, as "
                    "before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_carroll_orders_ai_Sat28Nov, false, "Gameplay",
                    "Dr Carroll's orders: what he does with an order. WAIT: he stays and looks at Jo. FOLLOW: he walks "
                    "after her (Rare's go-to-pad walk, to her pad) and stops at the companion distance. LEAD ON: Rare's "
                    "own leading to his lab again. Shooting near him, his lab and Rare's own task always win. Off = the "
                    "lines play, he carries on as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_carroll_orders_resume_Sun29Nov, false, "Gameplay",
                    "Dr Carroll's orders (round 1b, Sun 29 Nov): orders stick. Shooting near him still makes him cower "
                    "exactly as Rare made him (his SEES_SHOOTING line, 8 s down, his COWER_IDLE line), but when the cower "
                    "is over he goes back to the last order (WAIT or FOLLOW) instead of Rare's leading. He leads again "
                    "only after LEAD ON, or when his script takes him (his lab, a cutscene). Off = the order ends at the "
                    "cower, as in round 1")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_carroll_orders_crosshair_Sun29Nov, false, "Gameplay",
                    "Dr Carroll's orders (round 1b, Sun 29 Nov): the prompt shows only while Jo's crosshair is green on "
                    "him (Rare's own friend colour: the object under her crosshair is him and Rare's colour test says "
                    "friend), he is within pdz_carroll_orders_range_m_Sat28Nov and in sight; it goes the moment the "
                    "crosshair leaves him (after 0.3 s), so the D-pad is hers again at once. Off = round 1's trigger: "
                    "within 3 m and within pdz_carroll_orders_view_deg_Sat28Nov of the middle of her view")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_carroll_orders_range_m_Sat28Nov, 15.0, "Gameplay",
                      "Dr Carroll's orders: with the crosshair prompt (pdz_carroll_orders_crosshair_Sun29Nov) the prompt "
                      "shows while he is within this many metres (round 1b: 15; it was 3 with round 1's view cone, which "
                      "keeps 3 m when the crosshair switch is off)")
    .range(1.0, 10.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_carroll_orders_view_deg_Sat28Nov, 35.0, "Gameplay",
                      "Dr Carroll's orders: the prompt shows while he is within this many degrees of the middle of "
                      "Jo's view (the prompt takes the D-pad while it is up, so it only shows when she looks at him)")
    .range(5.0, 90.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_carroll_orders_cooldown_s_Sat28Nov, 5.0, "Gameplay",
                      "Dr Carroll's orders: seconds after an order before the prompt shows again")
    .range(0.0, 60.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_carroll_orders_follow_m_Sat28Nov, 3.9, "Gameplay",
                      "Dr Carroll's orders, FOLLOW: he stops this many metres from Jo (Rare's companion distance)")
    .range(1.5, 15.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_carroll_orders_follow_walk_Sat28Nov, 1, "Gameplay",
                     "Dr Carroll's orders, FOLLOW: how he walks after Jo. 1 = Rare's go-to-object walk (the one the "
                     "conversation task walks a speaker up to Jo with) to within the companion distance, on top of his "
                     "own task while he walks; 0 = Rare's go-to-pad walk in his own task's queue, to the AI pad nearest "
                     "Jo (he stops short where she stands away from the pads)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_carroll_orders_log_Sat28Nov, false, "Debug",
                    "Dr Carroll's orders: log lines (the prompt shown / hidden and why, the pick, the conversation's "
                    "steps, his task's state changes, his walks)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_carroll_goto_Sat28Nov, 0, "Testing",
                     "TESTING TOOL: in Trinity Infiltration each new non-zero value puts player 1 two metres in front "
                     "of Dr Carroll (a value below 0: two metres behind him), looking at him (Rare's own move, as "
                     "pdz_test_warp), once his task runs and no cutscene plays. In the settings file it acts once at "
                     "each start of the level")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_DOUBLE(pdz_test_carroll_goto_m_Sun29Nov, 2.0, "Testing",
                      "TESTING TOOL (round 1b): how far from Dr Carroll pdz_test_carroll_goto_Sat28Nov puts player 1, in "
                      "metres (2 = as before)")
    .range(0.5, 40.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_test_carroll_goto_aim_off_deg_Sun29Nov, 0.0, "Testing",
                      "TESTING TOOL (round 1b): pdz_test_carroll_goto_Sat28Nov turns player 1 this many degrees to the "
                      "side of Dr Carroll (0 = straight at him)")
    .range(-90.0, 90.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_test_carroll_goto_pitch_deg_Sun29Nov, 0.0, "Testing",
                      "TESTING TOOL (round 1b): the look pitch pdz_test_carroll_goto_Sat28Nov gives player 1, in degrees "
                      "(0 = level, as before)")
    .range(-45.0, 45.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_carroll_clear_Sat28Nov, 0, "Testing",
                     "TESTING TOOL: in Trinity Infiltration each new value above 0 kills every live character hostile "
                     "to player 1 within that many metres of Dr Carroll with the game's own kill (never him, never a "
                     "friend), so a scripted run can let him walk on where the player would have fought")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_822BCE90); // Carroll's task: update (r3 task, f1 dt)
REX_EXTERN(__imp__sub_822C3FF8); // the Trinity Infiltration script: update (r3 script)
REX_EXTERN(__imp__sub_8254BC28); // "this character holds a weapon" (r3 character) -> r3
REX_EXTERN(__imp__sub_8264FF00); // text by id (r3 id, r4 string object) -> r3 the object
REX_EXTERN(sub_82151F48);        // show the CommsRing (script, id left, id up, id right, target, speaker)
REX_EXTERN(sub_82152050);        // hide it (script)
REX_EXTERN(sub_821E1740);        // Jo-AI conversation task: ctor (memory, r4 0 as the Laboratory's task passes)
REX_EXTERN(sub_82171210);        // add a task to a character (scheduler, task)
REX_EXTERN(sub_821433D8);        // weak reference: assign (reference, object)
REX_EXTERN(sub_8239D740);        // Rare's allocator (bytes, tag 10)
REX_EXTERN(sub_821784F0);        // small task memory (bytes)
REX_EXTERN(sub_821A1538);        // look-at-object task (memory, object, 1, 0, 0)
REX_EXTERN(sub_821CA7E0);        // composite task: ctor (memory, 0, 0, 0)
REX_EXTERN(sub_821CA8C0);        // composite task: its parts (composite, go-to, look-at, animation, 0)
REX_EXTERN(sub_821D5678);        // go-to-object task: ctor (memory, object, 1, 0, .., f1 distance squared)
REX_EXTERN(sub_821A3438);        // go-to-pad task (memory, pad, hurry, 0, 0, 0)
REX_EXTERN(sub_8217F0F0);        // push a task on a task queue (queue, task)
REX_EXTERN(sub_8217FF00);        // clear a task queue (queue)
REX_EXTERN(sub_8217F928);        // a queue's channel is busy (queue, channel mask) -> r3
REX_EXTERN(sub_82517410);        // character sees object (character, object, 1) -> r3
REX_EXTERN(sub_8254E1C0);        // Rare's crosshair colour state (viewer, object under the crosshair) -> 0 / 1 red / 2 green
REX_EXTERN(sub_8259ED70);        // room number of a pad's room record (r3 = [pad + 0x60]) -> r3
REX_EXTERN(sub_8262F330);        // Rare's string object: assign (object, UTF-16, length, 1 = not owned)
REX_EXTERN(sub_8252DE88);        // the game's kill (character, killer, 5, 1): the guard class's vtable +0x2E4
REX_EXTERN(sub_822C5EB0);        // the Trinity Infiltration script: message handler (script, .., r8 message)
REX_EXTERN(sub_825AD148);        // move a character (character, &position, 0)
REX_EXTERN(sub_825AD3B0);        // set a human's look (character, f1 pitch, f2 yaw, radians)

namespace
{
  // ---- Rare's addresses and offsets ----
  constexpr uint32_t kGame = 0x82D6BFD8;
  constexpr uint32_t kAiClock = 0x82E2F334;      // float seconds, the level's AI clock
  constexpr uint32_t kPlayerOne = 0x82E3C3E4;    // player 1's character
  constexpr uint32_t kTaskPool = 0x82E5D43C;     // Rare's task pool (+4 free list, +16 count)
  constexpr uint32_t kScriptVtable = 0x8209EB00; // the Trinity Infiltration script
  constexpr uint32_t kCarrollVtable = 0x8209EB3C;
  constexpr uint32_t kConvVtable = 0x82093470;
  // characters
  constexpr uint32_t kPosition = 48;       // vec3, cm
  constexpr uint32_t kPad = 0xB4;          // the character's current AI pad
  constexpr uint32_t kHealth = 120;        // float
  constexpr uint32_t kViewYaw = 0x1670;    // degrees; forward = (sin, cos) in x / z
  // Round 1b: the object under a player's crosshair (written by the player's update every frame; Rare's crosshair
  // colour reads it through the holder's vtable +0x2AC = sub_8254E1C0, see counter_op_reticle_Fri20Nov.cpp).
  constexpr uint32_t kUnderCrosshair = 0x1F34;
  constexpr uint32_t kGreen = 2;
  constexpr uint32_t kAlert = 0x186C;      // bits 0x10 / 0x20: alerted
  constexpr uint32_t kEvents = 0x1874;     // bit 0x2: Carroll's own "shooting near me" test (822BCEE4)
  constexpr uint32_t kAiFlags = 0x187C;    // bit 0x00400000 sees a live hostile; bit 0x80000000 conversation done
  constexpr uint32_t kBreak = 0x1884;      // bit 0x1: set by a conversation that ended with result 1
  constexpr uint32_t kScheduler = 0x18D4;  // the character's task stack
  constexpr uint32_t kJoSpeaking = 0x1EA0; // a player's speech component: the line being said (0 = none)
  constexpr uint32_t kSpeaking = 0x3194;   // an NPC's speech component: the line being said
  constexpr uint32_t kJoList = 0x3280;     // the character's Jo speech list
  constexpr uint32_t kEntryNode = 0x3292;  // byte: the list's entry node (the task's start copies it)
  constexpr uint32_t kHidden = 6272;       // bit 0x10 (as the guard walks of the test tools read it)
  constexpr uint32_t kGuardVtable = 0x820C45A0;
  // Carroll's task
  constexpr uint32_t kTaskCharacter = 0x10, kTaskQueue = 0x28, kTaskState = 0x58;
  constexpr uint32_t kTaskMetJo = 0x7A; // byte: CAROLL_MEET_JO_REPLY has been said (state 2)
  constexpr uint32_t kTaskFlags = 0x78; // bytes +0x78 .. +0x7C
  constexpr uint32_t kStLeadWalk = 5, kStLeadStart = 6, kStLeadWait = 7, kStAtLab = 8;
  constexpr uint32_t kStCowerStart = 9, kStCower = 10; // Rare's cower: SEES_SHOOTING + the loop, 8 s, then state 0
  constexpr uint32_t kStWait = 1, kStFollow = 3, kStTalk = 4; // empty slots of Rare's state table (822BD814)
  constexpr uint32_t kLabRoom = 0x1C;                         // state 5 hands over to the script in this room
  // the conversation task
  constexpr uint32_t kConvStatus = 0xC, kConvCharacter = 0x10, kConvResult = 0x20, kConvState = 0x38;
  constexpr uint32_t kConvRepeatDone = 0x45, kConvPick = 0x49, kConvTarget = 0x64;
  // the script
  constexpr uint32_t kScriptPick = 0x3C8, kScriptPromptTarget = 0x3D0;
  // ours
  constexpr uint32_t kIdWait = 0x5A5A0001, kIdFollow = 0x5A5A0002, kIdLead = 0x5A5A0003;
  constexpr uint32_t kResWait = 0x11, kResFollow = 0x12, kResLead = 0x13, kResNone = 0x1F; // never 1 (Rare's "fail")
  constexpr float kFollowPlanS = 0.35f; // Rare's companion re-plans at this rate
  constexpr uint32_t kCompositeVtable = 0x820922A4, kGoToObjectVtable = 0x82092E88;
  constexpr uint32_t kGoDistanceSq = 0x4C; // the go-to-object task: its arrive distance, squared
  constexpr uint32_t kStackTop = 1320, kStackEntry = 132, kStackWaiting = 1552; // a character's task stack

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
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }
  inline bool Log() { return REXCVAR_GET(pdz_carroll_orders_log_Sat28Nov); }

  enum class Order
  {
    kNone,
    kWait,
    kFollow,
  };
  const char *Name(Order o) { return o == Order::kWait ? "WAIT" : o == Order::kFollow ? "FOLLOW" : "none (Rare's leading)"; }

  struct State
  {
    // guest memory of ours (the system heap: kept for the run)
    uint32_t list = 0;         // the speech list
    uint32_t scratch = 0;      // 32 bytes for the test tool (a position, a script message)
    // the level's Carroll
    uint32_t task = 0, carroll = 0, script = 0;
    float last_tick = -1e9f;
    float status_at = -1e9f;
    float first_tick = -1e9f;  // the AI clock (a session clock: it runs on across level starts) when his task was found
    bool met = false;          // he has met Jo (seen once: the flag is Rare's)
    uint32_t last_state = 0xFFFFFFFFu;
    float state_at = -1e9f;    // when his task's state last changed
    // the prompt
    bool shown = false;
    float cooldown_until = -1e9f;
    float sight_at = -1e9f;
    float green_at = -1e9f;    // round 1b: Jo's crosshair last green on him
    float shot_at = -1e9f;     // round 1b: Rare's "shooting near me" bit last seen (the frame his task sees it)
    uint32_t shot_word = 0;
    std::string shot_cause;
    bool sight = false;
    float fight_at = -1e9f;
    bool fight = false;
    float jo_health = -1.0f;
    float jo_hurt_at = -1e9f;
    const char *why_not = "";
    // the conversation
    uint32_t conv = 0;
    float conv_started = -1e9f, conv_seen = -1e9f;
    uint32_t conv_pick = 0;
    bool talk_over = false;        // a conversation ended: its order is given at his task's next update
    uint32_t talk_result = 0;
    Order before = Order::kNone;   // what he was doing when it started
    pdz::allytalk::Saved saved_talk; // his list, entry node and the two bits the task's start and end touch
    uint8_t saved_flags[5] = {};
    // the order
    Order order = Order::kNone;
    float follow_at = -1e9f;
    uint32_t follow_task = 0, follow_go = 0; // FOLLOW's walk under way: the composite on his stack, its go-to part
    float follow_walk_at = -1e9f, follow_retry_at = -1e9f;
    bool follow_ended = false;
    uint32_t follow_pad = 0;
    bool follow_walking = false;
    float look_at = -1e9f;
    // round 1b (pdz_carroll_orders_resume_Sun29Nov): the order Rare's cower interrupted, given back when it is over
    Order resume = Order::kNone;
    float resume_hold_until = -1e9f; // FOLLOW: no walk of ours until his COWER_IDLE line has played
    // test tool
  };
  State g;

  float Now(const uint8_t *base) { return LF(base, kAiClock); }

  bool IsCarrollTask(const uint8_t *base, uint32_t task)
  {
    return Ok(base, task, 0x90) && L32(base, task) == kCarrollVtable;
  }

  uint32_t Script(const uint8_t *base)
  {
    const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
    const uint32_t b = Ok(base, a + 0x2D8, 4) ? L32(base, a + 0x2D8) : 0;
    const uint32_t s = Ok(base, b + 0x74, 4) ? L32(base, b + 0x74) : 0;
    return Ok(base, s, 0x400) && L32(base, s) == kScriptVtable ? s : 0;
  }
  // Rare's global count of running Jo-AI conversations ([82D6BFF4] + 0x2F9, bumped by the task's start).
  uint32_t ConversationCount(const uint8_t *base)
  {
    const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
    return Ok(base, a + 0x2F9, 1) ? base[a + 0x2F9] : 0;
  }
  bool CutscenePlaying(const uint8_t *base)
  {
    const uint32_t player = L32(base, kGame + 68);
    return Ok(base, player, 16) && L32(base, player + 12) == 3;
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

  // ---- our guest memory: the list in Rare's format, the labels ----
  uint32_t PutString(uint8_t *base, uint32_t &at, const char *s)
  {
    const uint32_t a = at;
    const size_t n = std::strlen(s) + 1;
    std::memcpy(base + a, s, n);
    at += uint32_t((n + 3) & ~size_t(3));
    return a;
  }
  bool Build(uint8_t *base)
  {
    State &s = g;
    if (s.list)
    {
      return true;
    }
    if (!pdz::allytalk::SetLabel(kIdWait, "WAIT") || !pdz::allytalk::SetLabel(kIdFollow, "FOLLOW") ||
        !pdz::allytalk::SetLabel(kIdLead, "LEAD ON"))
    {
      return false;
    }
    using pdz::allytalk::Slot;
    const uint32_t m = pdz::allytalk::BuildList(base, "XACT_SOUNDBANK_LV08_SPEECH_CAROLL_01",
                                                Slot{kIdWait, "XACT_SOUNDBANK_LV08_SPEECH_JO_01", uint8_t(kResWait)},
                                                Slot{kIdFollow, "XACT_SOUNDBANK_LV08_SPEECH_JO_02", uint8_t(kResFollow)},
                                                Slot{kIdLead, "XACT_SOUNDBANK_LV08_SPEECH_JO_03", uint8_t(kResLead)});
    if (!m)
    {
      return false;
    }
    s.scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(32);
    s.list = m;
    return true;
  }

  // ---- Rare's calls ----
  uint32_t Call1(PPCContext &ctx, uint8_t *base, PPCFunc *f, uint64_t a, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0,
                 uint64_t e = 0, uint64_t f6 = 0)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = a;
    frame.ctx.r4.u64 = b;
    frame.ctx.r5.u64 = c;
    frame.ctx.r6.u64 = d;
    frame.ctx.r7.u64 = e;
    frame.ctx.r8.u64 = f6;
    frame.ctx.r9.u64 = 0;
    frame.ctx.r10.u64 = 0;
    f(frame.ctx, base);
    return frame.ctx.r3.u32;
  }
  uint32_t PoolTask(PPCContext &ctx, uint8_t *base, uint32_t bytes)
  {
    const uint32_t head = L32(base, kTaskPool + 4);
    if (Ok(base, head, 4))
    {
      S32(base, kTaskPool + 4, L32(base, head));
      S32(base, kTaskPool + 16, L32(base, kTaskPool + 16) + 1);
      return head;
    }
    const uint32_t m = Call1(ctx, base, sub_8239D740, bytes, 10);
    return Ok(base, m, bytes) ? m : 0;
  }
  uint32_t Queue(const uint8_t *base, uint32_t task)
  {
    const uint32_t q = L32(base, task + kTaskQueue);
    return Ok(base, q, 0x1200) ? q : 0;
  }
  void ClearQueue(PPCContext &ctx, uint8_t *base, uint32_t task)
  {
    if (const uint32_t q = Queue(base, task))
    {
      Call1(ctx, base, sub_8217FF00, q);
    }
  }
  // He turns to an object: Rare's look task, as his own state 0 queues it (822BD168-822BD19C).
  void LookAt(PPCContext &ctx, uint8_t *base, uint32_t task, uint32_t object)
  {
    const uint32_t q = Queue(base, task);
    const uint32_t m = q ? Call1(ctx, base, sub_821784F0, 0x50) : 0;
    if (!Ok(base, m, 0x50))
    {
      return;
    }
    const uint32_t look = Call1(ctx, base, sub_821A1538, m, object, 1, 0, 0);
    Call1(ctx, base, sub_8217F0F0, q, look);
  }
  // He walks to a pad: Rare's go-to-pad task, as his own state 6 queues it (822BD4A0-822BD4D8).
  bool WalkToPad(PPCContext &ctx, uint8_t *base, uint32_t task, uint32_t pad)
  {
    const uint32_t q = Queue(base, task);
    const uint32_t m = q && Ok(base, pad, 0x70) ? Call1(ctx, base, sub_821784F0, 0x60) : 0;
    if (!Ok(base, m, 0x60))
    {
      return false;
    }
    const uint32_t go = Call1(ctx, base, sub_821A3438, m, pad, 0, 0, 0, 0);
    Call1(ctx, base, sub_8217F0F0, q, go);
    return true;
  }
  bool Walking(PPCContext &ctx, uint8_t *base, uint32_t task)
  {
    const uint32_t q = Queue(base, task);
    return q && (Call1(ctx, base, sub_8217F928, q, 0x10) & 0xFF) != 0; // Rare's own test in state 5 (822BD5D0)
  }
  uint32_t Room(PPCContext &ctx, uint8_t *base, uint32_t character)
  {
    const uint32_t pad = L32(base, character + kPad);
    if (!Ok(base, pad, 0x64))
    {
      return 0;
    }
    return Call1(ctx, base, sub_8259ED70, L32(base, pad + 0x60)); // as state 5 reads it (822BD51C-822BD52C)
  }

  // ---- the prompt's conditions ----
  void Hide(PPCContext &ctx, uint8_t *base, const char *why)
  {
    State &s = g;
    if (!s.shown)
    {
      return;
    }
    s.shown = false;
    if (s.script && Script(base) == s.script)
    {
      Call1(ctx, base, sub_82152050, s.script);
    }
    if (Log())
    {
      REXLOG_INFO("pdz_carroll_orders: prompt hidden ({})", why);
    }
  }

  // ---- the orders ----
  void SetState(uint8_t *base, uint32_t task, uint32_t state) { S32(base, task + kTaskState, state); }

  // Round 1b: what was near him when Rare's shooting test (822BCEE4: events +0x1874 bit 0x2, the perception's
  // "shooting near me") sent him into his cower: the nearest live hostile of the guard class and how far Jo was.
  std::string ShootingCause(const uint8_t *base, uint32_t carroll, uint32_t jo)
  {
    const uint32_t world = L32(base, kGame + 24);
    std::string near_text = "no live hostile in the world list";
    if (jo && Ok(base, world + 43212, 8))
    {
      const auto half = [&](uint32_t a) { return uint32_t(base[a]) << 8 | base[a + 1]; };
      const uint32_t jo_team = half(jo + 128);
      const uint32_t end = L32(base, world + 43216);
      uint32_t node = L32(base, world + 43212), best = 0;
      float best_d = 1e30f;
      int within20 = 0;
      for (int i = 0; node != end && Ok(base, node, 16) && i < 16384; ++i, node = L32(base, node + 12))
      {
        const uint32_t o = L32(base, node + 4);
        if (o == carroll || o == jo || !Ok(base, o, kHidden + 4) || L32(base, o) != kGuardVtable || (L32(base, o + kHidden) & 0x10) ||
            !(LF(base, o + kHealth) > 0.0f) || (L32(base, o + 0x44) & 8))
        {
          continue;
        }
        if ((half(o + 128) & 4) != 0 || (jo_team & half(o + 132)) == 0)
        {
          continue; // a friend (Dr Carroll, the scientists)
        }
        const float d = Dist(base, o, carroll);
        within20 += d <= 2000.0f;
        if (d < best_d)
        {
          best_d = d, best = o;
        }
      }
      if (best)
      {
        near_text = fmt::format("the nearest live hostile {:08X} {:.1f} m from him ({} within 20 m)", best, best_d / 100.0f,
                                within20);
      }
    }
    return fmt::format("events word {:08X} (bit 0x2 = Rare's 'shooting near me'); {}; Jo {:.1f} m from him",
                       L32(base, carroll + kEvents), near_text, jo ? Dist(base, carroll, jo) / 100.0f : -1.0f);
  }

  void HandBack(PPCContext &ctx, uint8_t *base, const char *why)
  {
    State &s = g;
    s.resume = Order::kNone;
    if (IsCarrollTask(base, s.task))
    {
      const uint32_t st = L32(base, s.task + kTaskState);
      if (st == kStWait || st == kStFollow || st == kStTalk)
      {
        ClearQueue(ctx, base, s.task);
        SetState(base, s.task, kStLeadStart); // Rare's state 6: his go-to-pad to the lab and his speed, then state 5
      }
    }
    if (Log() || s.order != Order::kNone)
    {
      REXLOG_INFO("pdz_carroll_orders: he is Rare's again ({}): his task goes on from state 6 (his lead to his lab)", why);
    }
    s.order = Order::kNone;
  }
  void GiveWait(PPCContext &ctx, uint8_t *base, uint32_t jo)
  {
    State &s = g;
    s.resume = Order::kNone;
    ClearQueue(ctx, base, s.task);
    LookAt(ctx, base, s.task, jo);
    SetState(base, s.task, kStWait);
    s.order = Order::kWait;
    s.look_at = Now(base);
    REXLOG_INFO("pdz_carroll_orders: WAIT: his walk is cleared, he looks at Jo, his task waits in state {} at ({:.0f} {:.0f} "
                "{:.0f}) until the next order, shooting near him or his script",
                kStWait, LF(base, s.carroll + kPosition), LF(base, s.carroll + kPosition + 4), LF(base, s.carroll + kPosition + 8));
  }
  void GiveFollow(PPCContext &ctx, uint8_t *base)
  {
    State &s = g;
    s.resume = Order::kNone;
    s.resume_hold_until = -1e9f;
    ClearQueue(ctx, base, s.task);
    SetState(base, s.task, kStFollow);
    s.order = Order::kFollow;
    s.follow_at = -1e9f;
    s.follow_pad = 0;
    s.follow_walking = false;
    s.follow_task = s.follow_go = 0;
    s.follow_retry_at = -1e9f;
    REXLOG_INFO("pdz_carroll_orders: FOLLOW: his task waits in state {}; {} and stops {:.1f} m from her", kStFollow,
                REXCVAR_GET(pdz_carroll_orders_follow_walk_Sat28Nov) == 1
                    ? "he walks after Jo with Rare's go-to-object walk (a new one each time she moves off)"
                    : "he walks to Jo's pad (Rare's go-to-pad, renewed as she moves)",
                REXCVAR_GET(pdz_carroll_orders_follow_m_Sat28Nov));
  }
  void GiveLead(PPCContext &ctx, uint8_t *base)
  {
    State &s = g;
    s.resume = Order::kNone;
    ClearQueue(ctx, base, s.task);
    SetState(base, s.task, kStLeadStart);
    s.order = Order::kNone;
    REXLOG_INFO("pdz_carroll_orders: LEAD ON: his task is in Rare's state 6 again (his go-to-pad to the lab, then his own "
                "leading: state 5)");
  }

  // The task on top of a character's stack (the one Rare's scheduler updates).
  uint32_t TopTask(const uint8_t *base, uint32_t c)
  {
    const uint32_t sched = c + kScheduler, top = L32(base, sched + kStackTop);
    if (top <= sched || top > sched + kStackTop || (top - sched) % kStackEntry != 0)
    {
      return 0;
    }
    return L32(base, top - kStackEntry);
  }
  // FOLLOW's walk: Rare's composite task (class 820922A4) of a go-to-object part on Jo, with the companion distance,
  // and a look-at part, queued on top of his own task as the conversation task queues its walk up to Jo
  // (821E1E80-821E1F30) and as a guard's SEE_BODY reaction queues a walk to a body. It ends by itself within the
  // distance and his own task runs again.
  bool StartFollowWalk(PPCContext &ctx, uint8_t *base, uint32_t jo, float keep_cm)
  {
    State &s = g;
    const uint32_t composite = PoolTask(ctx, base, 96);
    if (!composite)
    {
      return false;
    }
    Call1(ctx, base, sub_821CA7E0, composite, 0, 0, 0);
    S32(base, composite, kCompositeVtable);
    uint32_t look = Call1(ctx, base, sub_821784F0, 80);
    look = Ok(base, look, 80) ? Call1(ctx, base, sub_821A1538, look, jo, 1, 0, 0) : 0;
    const uint32_t go = PoolTask(ctx, base, 144);
    if (go)
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = go;
      frame.ctx.r4.u64 = jo;
      frame.ctx.r5.u64 = 1;
      frame.ctx.r6.u64 = 0;
      frame.ctx.r7.u64 = 0;
      frame.ctx.r8.u64 = 0;
      frame.ctx.r9.u64 = 0;
      frame.ctx.r10.u64 = 0;
      frame.ctx.f1.f64 = double(keep_cm) * double(keep_cm);
      sub_821D5678(frame.ctx, base);
      S32(base, go, kGoToObjectVtable);
    }
    Call1(ctx, base, sub_821CA8C0, composite, go, look, 0, 0, 0);
    // Sun 29 Nov polish: his pace by Rare's own rule for his walks with Jo (his leading, 822BD540-822BD58C): tuning
    // entry 0x6E while she is within 7.07 m (500000 squared), else 0x6D. Before, a FOLLOW walk kept whatever his last
    // leading had set.
    {
      const float dx = LF(base, jo + kPosition) - LF(base, s.carroll + kPosition), dy = LF(base, jo + kPosition + 4) - LF(base, s.carroll + kPosition + 4),
                  dz = LF(base, jo + kPosition + 8) - LF(base, s.carroll + kPosition + 8);
      const uint32_t entry = dx * dx + dy * dy + dz * dz < 500000.0f ? 0x6E : 0x6D;
      const float pace = pdz::allytalk::SetMovePace(ctx, base, s.carroll, entry);
      if (Log())
      {
        REXLOG_INFO("pdz_carroll_orders: FOLLOW walk: his pace Rare's {:#x} ({:.2f})", entry, pace);
      }
    }
    Call1(ctx, base, sub_82171210, s.carroll + kScheduler, composite);
    s.follow_task = composite;
    s.follow_go = go;
    s.follow_walk_at = Now(base);
    s.follow_ended = false;
    return true;
  }
  // While that walk is on top of his stack his own task does not run, and with it his reaction to shooting. Called
  // every frame from the level script's update: shooting near him (the test his own task makes, 822BCEE4), the
  // switch going off or a walk of over 30 s end the walk the way it ends by itself (its arrive distance is made
  // huge, so the task arrives at its next update).
  void FollowWatch(uint8_t *base)
  {
    State &s = g;
    if (!s.follow_task)
    {
      return;
    }
    const float now = Now(base);
    if (std::fabs(now - s.follow_walk_at) > 40.0f || !Ok(base, s.carroll, 0x3300))
    {
      s.follow_task = s.follow_go = 0;
      return;
    }
    if (s.follow_ended || TopTask(base, s.carroll) != s.follow_task || !Ok(base, s.follow_go, 0x90) ||
        L32(base, s.follow_go) != kGoToObjectVtable)
    {
      return;
    }
    const char *why = (L32(base, s.carroll + kEvents) & 0x2)             ? "shooting near him: his own task takes him"
                      : !REXCVAR_GET(pdz_carroll_orders_ai_Sat28Nov)     ? "pdz_carroll_orders_ai_Sat28Nov is off"
                      : now - s.follow_walk_at > 30.0f                   ? "a walk of over 30 s"
                                                                         : nullptr;
    if (!why)
    {
      return;
    }
    const float huge = 1.0e12f;
    uint32_t bits;
    std::memcpy(&bits, &huge, 4);
    S32(base, s.follow_go + kGoDistanceSq, bits);
    s.follow_ended = true;
    REXLOG_INFO("pdz_carroll_orders: FOLLOW: his walk after Jo is ended ({})", why);
  }

  void FollowTick(PPCContext &ctx, uint8_t *base, uint32_t jo, float now)
  {
    State &s = g;
    if (now - s.follow_at < kFollowPlanS || now < s.resume_hold_until)
    {
      return;
    }
    s.follow_at = now;
    const float keep = float(REXCVAR_GET(pdz_carroll_orders_follow_m_Sat28Nov)) * 100.0f;
    const float d = Dist(base, s.carroll, jo);
    if (REXCVAR_GET(pdz_carroll_orders_follow_walk_Sat28Nov) == 1)
    {
      if (s.follow_task)
      {
        // (His own task is running, so a walk of ours is either still waiting to go on his stack or over.)
        if (L32(base, s.carroll + kScheduler + kStackWaiting) != 0 || TopTask(base, s.carroll) == s.follow_task)
        {
          return;
        }
        if (Log())
        {
          REXLOG_INFO("pdz_carroll_orders: FOLLOW: his walk is over after {:.1f} s: he stands {:.1f} m from Jo, at ({:.0f} "
                      "{:.0f} {:.0f})",
                      now - s.follow_walk_at, d / 100.0f, LF(base, s.carroll + kPosition), LF(base, s.carroll + kPosition + 4),
                      LF(base, s.carroll + kPosition + 8));
        }
        if (d > keep + 100.0f && now - s.follow_walk_at < 1.0f)
        {
          s.follow_retry_at = now + 2.0f; // over at once and still far: no way to her just now
        }
        s.follow_task = s.follow_go = 0;
      }
      // A metre of slack, so he does not shuffle while she stands at the distance. Not while there is shooting near
      // him: his own task (the update that follows this tick) decides first.
      if (d <= keep + 100.0f || now < s.follow_retry_at || (L32(base, s.carroll + kEvents) & 0x2))
      {
        return;
      }
      ClearQueue(ctx, base, s.task);
      if (StartFollowWalk(ctx, base, jo, keep) && Log())
      {
        REXLOG_INFO("pdz_carroll_orders: FOLLOW: he walks after Jo ({:.1f} m away; Rare's go-to-object walk {:08X} to within "
                    "{:.1f} m; he is at ({:.0f} {:.0f} {:.0f}))",
                    d / 100.0f, s.follow_task, keep / 100.0f, LF(base, s.carroll + kPosition), LF(base, s.carroll + kPosition + 4),
                    LF(base, s.carroll + kPosition + 8));
      }
      return;
    }
    const bool walking = Walking(ctx, base, s.task);
    const uint32_t pad = L32(base, jo + kPad);
    if (d <= keep)
    {
      if (walking)
      {
        ClearQueue(ctx, base, s.task); // as Rare stops him in state 5 (822BD5B0)
        LookAt(ctx, base, s.task, jo);
        if (Log())
        {
          REXLOG_INFO("pdz_carroll_orders: FOLLOW: he stops {:.1f} m from Jo, at ({:.0f} {:.0f} {:.0f})", d / 100.0f,
                      LF(base, s.carroll + kPosition), LF(base, s.carroll + kPosition + 4), LF(base, s.carroll + kPosition + 8));
        }
      }
      s.follow_walking = false;
      s.follow_pad = 0;
      return;
    }
    // Over the distance: a walk to her pad, a new one when her pad has changed. A metre of slack before the first
    // step, so he does not shuffle while she stands at the distance.
    if (!Ok(base, pad, 0x70) || pad == s.follow_pad || (!walking && !s.follow_walking && d < keep + 100.0f))
    {
      return;
    }
    ClearQueue(ctx, base, s.task);
    if (WalkToPad(ctx, base, s.task, pad))
    {
      if (Log())
      {
        REXLOG_INFO("pdz_carroll_orders: FOLLOW: he walks to Jo's pad {:08X} ({:.1f} m away; he is at ({:.0f} {:.0f} {:.0f}))",
                    pad, d / 100.0f, LF(base, s.carroll + kPosition), LF(base, s.carroll + kPosition + 4),
                    LF(base, s.carroll + kPosition + 8));
      }
      s.follow_pad = pad;
      s.follow_walking = true;
    }
  }
  void WaitTick(PPCContext &ctx, uint8_t *base, uint32_t jo, float now)
  {
    State &s = g;
    if (now - s.look_at > 2.0f)
    {
      s.look_at = now;
      LookAt(ctx, base, s.task, jo); // he keeps facing her as she moves round him
    }
  }

  // ---- the conversation ----
  void ConversationOver(PPCContext &ctx, uint8_t *base, uint32_t result, const char *how)
  {
    State &s = g;
    const float now = Now(base);
    s.conv = 0;
    s.cooldown_until = now + float(REXCVAR_GET(pdz_carroll_orders_cooldown_s_Sat28Nov));
    const bool task_ok = IsCarrollTask(base, s.task) && L32(base, s.task + kTaskCharacter) == s.carroll;
    if (Ok(base, s.carroll, 0x3300))
    {
      // His list and its entry node as they were (he has none of his own); the two bits the task's end touches as
      // they were before it: "conversation done" and the break bit a failed talk leaves.
      pdz::allytalk::RestoreSpeaker(base, s.carroll, s.saved_talk);
    }
    const uint32_t st = task_ok ? L32(base, s.task + kTaskState) : 0xFFFFFFFFu;
    REXLOG_INFO("pdz_carroll_orders: conversation over ({}): result {:#x} ({}), {:.1f} s; his task state {}", how, result,
                result == kResWait ? "WAIT" : result == kResFollow ? "FOLLOW" : result == kResLead ? "LEAD ON" : "no order",
                now - s.conv_started, st);
    s.order = Order::kNone;
    // The order itself is given at the next update of his own task (ApplyTalk): Rare's scheduler has still to take
    // the conversation off his stack, and it may start his task afresh when it does.
    s.talk_over = task_ok;
    s.talk_result = result;
  }

  // The first update of Carroll's own task after a conversation of ours: the order the talk came to.
  void ApplyTalk(PPCContext &ctx, uint8_t *base)
  {
    State &s = g;
    s.talk_over = false;
    const uint32_t result = s.talk_result;
    const uint32_t st = L32(base, s.task + kTaskState);
    // Rare's start routine for his task (822BCE58) puts the state and the five flags back to 0 when the task is
    // started again: without them he would meet Jo all over again.
    if (base[s.task + kTaskMetJo] == 0 && s.saved_flags[2] != 0)
    {
      std::memcpy(base + s.task + kTaskFlags, s.saved_flags, 5);
      if (st == 0)
      {
        SetState(base, s.task, kStTalk);
      }
      REXLOG_INFO("pdz_carroll_orders: Rare's scheduler started his task again after the talk (state {}, flags cleared): "
                  "its flags are put back, so he does not meet Jo a second time",
                  st);
    }
    const uint32_t st2 = L32(base, s.task + kTaskState);
    if (st2 != kStTalk)
    {
      // Rare's own code moved him meanwhile (shooting: state 9): nothing of ours.
      REXLOG_INFO("pdz_carroll_orders: his own task took him during the talk (state {}): no order", st2);
      return;
    }
    const uint32_t jo = Jo(base);
    const bool ai = REXCVAR_GET(pdz_carroll_orders_ai_Sat28Nov);
    if (ai && jo && result == kResWait)
    {
      GiveWait(ctx, base, jo);
    }
    else if (ai && jo && result == kResFollow)
    {
      GiveFollow(ctx, base);
    }
    else if (ai && result == kResLead)
    {
      GiveLead(ctx, base);
    }
    else if (ai && jo && s.before == Order::kWait)
    {
      GiveWait(ctx, base, jo);
    }
    else if (ai && jo && s.before == Order::kFollow)
    {
      GiveFollow(ctx, base);
    }
    else
    {
      HandBack(ctx, base, ai ? "no order came of the talk" : "pdz_carroll_orders_ai_Sat28Nov is off");
    }
  }

  // The pick: Rare's conversation task on Carroll, Jo its target, started on Jo's line for that option.
  void StartConversation(PPCContext &ctx, uint8_t *base, uint32_t jo, uint32_t pick)
  {
    State &s = g;
    const float now = Now(base);
    const uint8_t code = pick == kIdWait ? 2 : pick == kIdLead ? 3 : 4; // 821E2188-821E21C0: +0x1C -> 2, +0x24 -> 3, +0x20 -> 4
    const uint32_t st = L32(base, s.task + kTaskState);
    const Order before = st == kStWait ? Order::kWait : st == kStFollow ? Order::kFollow : Order::kNone;
    uint8_t flags[5];
    std::memcpy(flags, base + s.task + kTaskFlags, 5);
    // He stops and turns to her; his task waits in an empty state while they talk (in round 1b's order: before the talk).
    ClearQueue(ctx, base, s.task);
    LookAt(ctx, base, s.task, jo);
    SetState(base, s.task, kStTalk);
    // Rare's conversation task on him, Jo its target, our list (the shared module saves his list and bits).
    const uint32_t m = pdz::allytalk::StartTalk(ctx, base, s.carroll, jo, s.list, code, s.saved_talk);
    if (!m)
    {
      SetState(base, s.task, st); // (no memory for the task: as he was)
      return;
    }
    s.before = before;
    std::memcpy(s.saved_flags, flags, 5);
    s.order = Order::kNone;
    s.conv = m;
    s.conv_pick = pick;
    s.conv_started = s.conv_seen = now;
    REXLOG_INFO("pdz_carroll_orders: pick {} ({}): Rare's conversation task {:08X} on Carroll {:08X}, target Jo {:08X}, list "
                "{:08X}, option code {}; Jo's cue XACT_SOUNDBANK_LV08_SPEECH_JO_0{}, his reply "
                "XACT_SOUNDBANK_LV08_SPEECH_CAROLL_01; he was {}",
                pick == kIdWait ? "LEFT" : pick == kIdFollow ? "UP" : "RIGHT",
                pick == kIdWait ? "WAIT" : pick == kIdFollow ? "FOLLOW" : "LEAD ON", m, s.carroll, jo, s.list, code,
                pick == kIdWait ? 1 : pick == kIdFollow ? 2 : 3, s.before == Order::kNone ? "in Rare's leading" : Name(s.before));
  }

  // ---- the test tool ----
  // Runs from the level script's update: his own task does not run while Jo is far from him, so he is found
  // through the script's reference to him (script +0x524, the character the setup gives his task to: 822C1E3C).
  struct GotoState
  {
    int32_t seen = 0;
    uint32_t carroll = 0, done_for = 0, woke_for = 0;
    float first = -1e9f;
    // Sun 29 Nov: a level start is seen by a new player 1 (a mission restart keeps Dr Carroll's address but makes a
    // new Jo); the tool then waits 10 s, and 2 s after any cutscene, before it wakes or moves anything. Acting 2-3 s
    // into a restarted level (before its setup and intro had run) froze the intro's camera: Jo had no control, her
    // crosshair object stayed empty, and his meeting check (8252D048) never passed.
    uint32_t jo = 0;
    float level_from = -1e9f, cutscene_at = -1e9f;
    bool in_cutscene = false;
  };
  GotoState g_goto;
  float g_diag_at = -1e9f;
  void Diag(const uint8_t *base, uint32_t carroll, uint32_t jo)
  {
    const auto half = [&](uint32_t a) { return uint32_t(base[a]) << 8 | base[a + 1]; };
    const uint32_t sched = carroll + kScheduler;
    const uint32_t a = L32(base, sched + 0x528), b = L32(base, sched + 0x554);
    const uint32_t t1 = Ok(base, a - 0x84, 4) ? L32(base, a - 0x84) : 0, t2 = Ok(base, b - 4, 4) ? L32(base, b - 4) : 0;
    REXLOG_INFO("pdz_test: carroll diag: class {:08X} type {} at ({:.0f} {:.0f} {:.0f}) yaw {:.1f} health {:.2f} | +0x80 {:04X} "
                "+0x82 {:04X} +0x84 {:04X} hidden-word {:08X} | +0x186C {:08X} +0x1874 {:08X} +0x187C {:08X} +0x1880 {:08X} "
                "+0x1884 {:08X} | pad {:08X} | stack: base task {:08X} (class {:08X}), top {:08X} (class {:08X}), +0x52C.. "
                "{:08X} {:08X} | Jo at ({:.0f} {:.0f} {:.0f}) yaw {:.1f}, "
                "{:.1f} m",
                L32(base, carroll), L32(base, carroll + 12), LF(base, carroll + kPosition), LF(base, carroll + kPosition + 4),
                LF(base, carroll + kPosition + 8), LF(base, carroll + kViewYaw), LF(base, carroll + kHealth), half(carroll + 0x80),
                half(carroll + 0x82), half(carroll + 0x84), L32(base, carroll + kHidden), L32(base, carroll + kAlert),
                L32(base, carroll + kEvents), L32(base, carroll + kAiFlags), L32(base, carroll + 0x1880), L32(base, carroll + kBreak),
                L32(base, carroll + kPad), t1, Ok(base, t1, 4) ? L32(base, t1) : 0, t2, Ok(base, t2, 4) ? L32(base, t2) : 0,
                L32(base, sched + 0x52C), L32(base, sched + 0x530),
                jo ? LF(base, jo + kPosition) : 0.0f, jo ? LF(base, jo + kPosition + 4) : 0.0f, jo ? LF(base, jo + kPosition + 8) : 0.0f,
                jo ? LF(base, jo + kViewYaw) : 0.0f, jo ? Dist(base, carroll, jo) / 100.0f : -1.0f);
  }
  int32_t g_clear_seen = 0;
  void TestClear(PPCContext &ctx, uint8_t *base, uint32_t script)
  {
    const int32_t want = REXCVAR_GET(pdz_test_carroll_clear_Sat28Nov);
    if (want == g_clear_seen)
    {
      return;
    }
    g_clear_seen = want;
    const uint32_t jo = Jo(base);
    const uint32_t carroll = Ok(base, script, 0x528) && L32(base, script) == kScriptVtable ? L32(base, script + 0x524) : 0;
    const uint32_t world = L32(base, kGame + 24);
    if (want <= 0 || !jo || !Ok(base, carroll, 0x3300) || !Ok(base, world + 43212, 8) || L32(base, kGuardVtable + 0x2E4) != 0x8252DE88u)
    {
      return;
    }
    const auto half = [&](uint32_t a) { return uint32_t(base[a]) << 8 | base[a + 1]; };
    const uint32_t jo_team = half(jo + 128);
    uint32_t list[64];
    int n = 0, seen = 0;
    std::string triples;
    const uint32_t end = L32(base, world + 43216);
    uint32_t node = L32(base, world + 43212);
    for (int i = 0; node != end && Ok(base, node, 16) && i < 16384 && n < 64; ++i, node = L32(base, node + 12))
    {
      const uint32_t o = L32(base, node + 4);
      if (o == carroll || o == jo || !Ok(base, o, kHidden + 4) || L32(base, o) != kGuardVtable || (L32(base, o + kHidden) & 0x10) ||
          !(LF(base, o + kHealth) > 0.0f) || (L32(base, o + 0x44) & 8))
      {
        continue;
      }
      ++seen;
      // Hostile: Jo's team is among its enemy bits, and it is not one of the characters the level's setup marks
      // with team bit 4 (822C23B8: Dr Carroll and the scientists).
      // (Seen in this level: guards 0001 / FFFF / 0002, Dr Carroll and the scientists 0005 / FFFF / 0002, Jo 0002.)
      const bool friendly = (half(o + 128) & 4) != 0 || (jo_team & half(o + 132)) == 0;
      if (triples.size() < 220)
      {
        triples += fmt::format(" {:04X}/{:04X}/{:04X}{}", half(o + 128), half(o + 130), half(o + 132), friendly ? "f" : "");
      }
      if (friendly || Dist(base, o, carroll) > float(want) * 100.0f)
      {
        continue;
      }
      list[n++] = o;
    }
    for (int i = 0; i < n; ++i)
    {
      Call1(ctx, base, sub_8252DE88, list[i], jo, 5, 1);
    }
    REXLOG_INFO("pdz_test: carroll clear (pdz_test_carroll_clear_Sat28Nov {}): {} hostile character(s) within {} m of Dr Carroll "
                "killed with the game's own kill ({} live characters of the guard class in the world; Jo's team bits {:04X}; their "
                "team/allies/enemies, f = friend:{})",
                want, n, want, seen, jo_team, triples);
  }

  void TestGoto(PPCContext &ctx, uint8_t *base, uint32_t script)
  {
    State &s = g;
    GotoState &t = g_goto;
    const int32_t want = REXCVAR_GET(pdz_test_carroll_goto_Sat28Nov);
    const float now = Now(base);
    const uint32_t jo = Jo(base);
    if (jo && jo != t.jo)
    {
      t.jo = jo;
      t.level_from = now;
      t.done_for = 0;
      t.woke_for = 0;
    }
    if (const bool cs = CutscenePlaying(base); cs != t.in_cutscene)
    {
      t.in_cutscene = cs;
      if (Log())
      {
        REXLOG_INFO("pdz_test: carroll goto: a cutscene {} ({:.1f} s after the level start)", cs ? "starts" : "ends",
                    now - t.level_from);
      }
    }
    if (t.in_cutscene)
    {
      t.cutscene_at = now;
    }
    if (want == 0)
    {
      t.seen = 0;
      return;
    }
    const uint32_t carroll = Ok(base, script, 0x528) && L32(base, script) == kScriptVtable ? L32(base, script + 0x524) : 0;
    if (!Ok(base, carroll, 0x3300) || !Build(base))
    {
      return;
    }
    const uint32_t flags = L32(base, script + 0x3EC);
    const bool woken = Ok(base, flags, 4) && (L32(base, flags) & 0x1000) != 0;
    if (carroll != t.carroll || now + 1.0f < t.first || (t.done_for == carroll && !woken && (L32(base, carroll + kHidden) & 0x10)))
    {
      t.carroll = carroll;
      t.first = now;
      t.done_for = 0;
      t.woke_for = 0;
      REXLOG_INFO("pdz_test: carroll goto: the level script {:08X} names Dr Carroll {:08X}, at ({:.0f} {:.0f} {:.0f})", script, carroll,
                  LF(base, carroll + kPosition), LF(base, carroll + kPosition + 4), LF(base, carroll + kPosition + 8));
    }
    if (Log() && std::fabs(now - g_diag_at) >= 30.0f)
    {
      g_diag_at = now;
      Diag(base, carroll, jo);
    }
    if ((want == t.seen && t.done_for == carroll) || !jo || !s.scratch || now - t.first < 2.0f || CutscenePlaying(base) ||
        now - t.level_from < 10.0f || now - t.cutscene_at < 2.0f)
    {
      return;
    }
    if ((L32(base, carroll + kHidden) & 0x10) && t.woke_for != carroll)
    {
      t.woke_for = carroll;
      // The level keeps him and 36 others of his wing asleep (out of the world, no AI) until Jo walks into the
      // wing: the script's own handler wakes them on message type 7, number 5, once (822C9B28-822CA0F8). The tool
      // sends that message, so the wing is as it is when the player gets there on foot.
      std::memset(base + s.scratch + 16, 0, 16);
      base[s.scratch + 17] = 7;
      base[s.scratch + 18] = 5;
      Call1(ctx, base, sub_822C5EB0, script, 0, 0, 0, 0, s.scratch + 16);
      REXLOG_INFO("pdz_test: carroll goto: he was asleep (the level wakes his wing when Jo reaches it): the script's own wake "
                  "message (type 7, number 5) sent; he is {} now",
                  (L32(base, carroll + kHidden) & 0x10) ? "STILL ASLEEP" : "awake");
      t.first = now - 1.0f; // the move a second later, once he is in the world
      return;
    }
    t.seen = want;
    t.done_for = carroll;
    const uint32_t task_state = IsCarrollTask(base, s.task) && s.carroll == carroll ? L32(base, s.task + kTaskState) : 0xFFFFFFFFu;
    const float yaw = LF(base, carroll + kViewYaw) * 3.14159265f / 180.0f;
    const float metres = float(REXCVAR_GET(pdz_test_carroll_goto_m_Sun29Nov));
    const float side = (want > 0 ? 100.0f : -100.0f) * metres;
    const float aim_off = float(REXCVAR_GET(pdz_test_carroll_goto_aim_off_deg_Sun29Nov)) * 3.14159265f / 180.0f;
    const float x = LF(base, carroll + kPosition) + side * std::sin(yaw), y = LF(base, carroll + kPosition + 4),
                z = LF(base, carroll + kPosition + 8) + side * std::cos(yaw);
    const auto put = [&](uint32_t a, float f) {
      uint32_t bits;
      std::memcpy(&bits, &f, 4);
      S32(base, a, bits);
    };
    put(s.scratch, x);
    put(s.scratch + 4, y);
    put(s.scratch + 8, z);
    Call1(ctx, base, sub_825AD148, jo, s.scratch, 0);
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.f1.f64 = double(REXCVAR_GET(pdz_test_carroll_goto_pitch_deg_Sun29Nov)) * 3.14159265 / 180.0;
      // back along his facing (or along it, from behind): at him
      frame.ctx.f2.f64 = (want > 0 ? double(std::atan2(-std::sin(yaw), -std::cos(yaw))) : double(std::atan2(std::sin(yaw), std::cos(yaw)))) +
                         double(aim_off);
      sub_825AD3B0(frame.ctx, base);
    }
    REXLOG_INFO("pdz_test: carroll goto (pdz_test_carroll_goto_Sat28Nov {}): player 1 put at ({:.0f} {:.0f} {:.0f}), {:.1f} m {} "
                "Dr Carroll, aimed {:.0f} deg off him, at ({:.0f} {:.0f} {:.0f}) (his task state {}; -1 = his task has not run yet)",
                want, LF(base, jo + kPosition), LF(base, jo + kPosition + 4), LF(base, jo + kPosition + 8), metres,
                want > 0 ? "in front of" : "behind", aim_off * 180.0f / 3.14159265f, LF(base, carroll + kPosition), LF(base, carroll + kPosition + 4), LF(base, carroll + kPosition + 8),
                int32_t(task_state));
  }

  // ---- the frame's work, before Rare's update of Carroll's task ----
  void Tick(PPCContext &ctx, uint8_t *base, uint32_t task)
  {
    State &s = g;
    const float now = Now(base);
    const uint32_t carroll = L32(base, task + kTaskCharacter);
    if (!Ok(base, carroll, 0x3300))
    {
      return;
    }
    const bool restarted = s.met && !s.conv && !s.talk_over && base[task + kTaskMetJo] == 0;
    // (Night of Sun 29 Nov: and Rare's level setup having run again, whatever his flags say.)
    static uint32_t level_gen = 0;
    const bool level_start = pdz::speech29::LevelGen() != level_gen;
    level_gen = pdz::speech29::LevelGen();
    if (s.task != task || s.carroll != carroll || now + 1.0f < s.last_tick || restarted || level_start)
    {
      // A new level start (or his task is a new one): nothing of the last run is kept. No call into the HUD here:
      // the script the prompt was shown on may be gone. (A mission restart keeps his task's and his own address and
      // the AI clock runs on: it is seen by Rare's "has met Jo" flag being clear again after it was set. His task's
      // start routine clears it too when the scheduler starts the task afresh after a talk; that case is ApplyTalk's.)
      const uint32_t list = s.list, scratch = s.scratch;
      s = State{};
      s.list = list;
      s.scratch = scratch;
      s.task = task;
      s.carroll = carroll;
      s.first_tick = now;
      REXLOG_INFO("pdz_carroll_orders: Dr Carroll's task {:08X} (character {:08X}) found; prompt {} "
                  "(pdz_carroll_orders_prompt_Sat28Nov), orders {} (pdz_carroll_orders_ai_Sat28Nov)",
                  task, carroll, REXCVAR_GET(pdz_carroll_orders_prompt_Sat28Nov) ? "on" : "off",
                  REXCVAR_GET(pdz_carroll_orders_ai_Sat28Nov) ? "on" : "off");
    }
    s.last_tick = now;
    s.script = Script(base);
    uint32_t state = L32(base, task + kTaskState);
    const uint32_t jo = Jo(base);
    const bool cower_over = s.last_state == kStCower && state == 0; // (round 1b: Rare's 822BD80C)
    if (L32(base, carroll + kEvents) & 0x2)
    {
      // Round 1b: Rare's "shooting near me" is up this frame (his update, which follows, sends him into his cower
      // unless he is cowering already): what was near him now.
      if (now - s.shot_at > 0.5f)
      {
        s.shot_word = L32(base, carroll + kEvents);
        s.shot_cause = ShootingCause(base, carroll, jo);
      }
      s.shot_at = now;
    }
    if (state != s.last_state)
    {
      if (Log())
      {
        REXLOG_INFO("pdz_carroll_orders: his task state {} -> {} (order {}; he is at ({:.0f} {:.0f} {:.0f}), {:.1f} m from Jo)",
                    int32_t(s.last_state), state, Name(s.order), LF(base, carroll + kPosition), LF(base, carroll + kPosition + 4),
                    LF(base, carroll + kPosition + 8), jo ? Dist(base, carroll, jo) / 100.0f : -1.0f);
      }
      s.last_state = state;
      s.state_at = now;
    }
    s.met = s.met || base[task + kTaskMetJo] != 0;
    if (Log() && now - s.status_at >= 2.0f)
    {
      s.status_at = now;
      REXLOG_INFO("pdz_carroll_orders: status: task state {}, order {}, he is at ({:.0f} {:.0f} {:.0f}) in room {:#x}, {:.1f} m "
                  "from Jo, walking {}, met {}, prompt {}{}{}",
                  state, Name(s.order), LF(base, carroll + kPosition), LF(base, carroll + kPosition + 4),
                  LF(base, carroll + kPosition + 8), Room(ctx, base, carroll), jo ? Dist(base, carroll, jo) / 100.0f : -1.0f,
                  Walking(ctx, base, task) ? "yes" : "no", s.met ? "yes" : "no", s.shown ? "up" : "not up",
                  s.shown || !*s.why_not ? "" : ": ", s.shown ? "" : s.why_not);
    }
    const bool prompt_on = REXCVAR_GET(pdz_carroll_orders_prompt_Sat28Nov);
    const bool ai_on = REXCVAR_GET(pdz_carroll_orders_ai_Sat28Nov);
    if (!prompt_on && !ai_on && !s.shown && !s.conv && !s.talk_over && s.order == Order::kNone)
    {
      return; // both switches off and nothing of ours under way: the level as before
    }
    if (s.talk_over && !s.conv)
    {
      ApplyTalk(ctx, base);
      state = s.last_state = L32(base, task + kTaskState);
    }
    if (!Build(base) || !s.script)
    {
      return;
    }

    // A conversation of ours under way: Carroll's task is not on top of his stack while it runs, so this is only
    // reached when the conversation is gone without its end having been seen (its update is our other tick).
    if (s.conv)
    {
      if (now - s.conv_seen > 1.5f)
      {
        ConversationOver(ctx, base, kResNone, "its task is gone without an end");
      }
      return;
    }

    // Round 1b (pdz_carroll_orders_resume_Sun29Nov): Rare's cower is over (state 10 -> 0: he has queued his
    // COWER_IDLE line). This tick runs before his update, so state 0 (his meeting / leading) has not run yet: the
    // interrupted order is given back instead. Anything else his task does meanwhile drops it.
    if (s.resume != Order::kNone && s.order == Order::kNone)
    {
      const char *drop = !REXCVAR_GET(pdz_carroll_orders_resume_Sun29Nov) ? "pdz_carroll_orders_resume_Sun29Nov is off"
                         : !ai_on                                           ? "pdz_carroll_orders_ai_Sat28Nov is off"
                         : !jo                                              ? "no Jo"
                         : (state != kStCowerStart && state != kStCower && state != 0) ? "his task moved on"
                                                                            : nullptr;
      if (drop)
      {
        if (Log())
        {
          REXLOG_INFO("pdz_carroll_orders: the {} to give back after his cower is dropped ({}; state {})", Name(s.resume), drop,
                      state);
        }
        s.resume = Order::kNone;
      }
      else if (state == 0 && cower_over)
      {
        const Order o = s.resume;
        s.resume = Order::kNone;
        if (o == Order::kWait)
        {
          LookAt(ctx, base, task, jo); // (queued after his COWER_IDLE line: the queue is not cleared)
          SetState(base, task, kStWait);
          s.order = Order::kWait;
          s.look_at = now;
        }
        else
        {
          SetState(base, task, kStFollow);
          s.order = Order::kFollow;
          s.follow_at = -1e9f;
          s.follow_pad = 0;
          s.follow_walking = false;
          s.follow_task = s.follow_go = 0;
          s.follow_retry_at = -1e9f;
          s.resume_hold_until = now + 3.0f; // his COWER_IDLE line first
        }
        state = s.last_state = L32(base, task + kTaskState);
        if (Log())
        {
          REXLOG_INFO("pdz_carroll_orders: {} resumes: Rare's cower is over (state 10 -> 0, his COWER_IDLE line queued); his task "
                      "is in state {} again instead of Rare's meeting and leading ({:.1f} m from Jo)",
                      Name(o), state, Dist(base, carroll, jo) / 100.0f);
        }
      }
    }

    // An order under way: it lasts while his task sits in the state we gave it.
    if (s.order != Order::kNone)
    {
      const uint32_t want = s.order == Order::kWait ? kStWait : kStFollow;
      if (state != want)
      {
        REXLOG_INFO("pdz_carroll_orders: {} is over: Rare's own task took him (state {} -> {})", Name(s.order), want, state);
        const bool cower = state == kStCowerStart || state == kStCower;
        if (cower && REXCVAR_GET(pdz_carroll_orders_resume_Sun29Nov))
        {
          s.resume = s.order; // given back when the cower is over
        }
        if (Log())
        {
          REXLOG_INFO("pdz_carroll_orders: {} ends: {}{}", Name(s.order),
                      cower ? "Rare's cower (shooting near him): " : "his task moved on: ",
                      cower ? (now - s.shot_at < 1.0f ? s.shot_cause + " (seen on the frame Rare's test read it)"
                                                      : ShootingCause(base, carroll, jo) + " (read after the cower started)") +
                                  (s.resume != Order::kNone ? "; the order is given back when the cower is over"
                                                                                             : "; pdz_carroll_orders_resume_Sun29Nov is off: Rare's leading next")
                            : fmt::format("state {}", state));
        }
        s.order = Order::kNone;
        s.follow_task = s.follow_go = 0;
      }
      else if (!ai_on || !jo)
      {
        HandBack(ctx, base, "pdz_carroll_orders_ai_Sat28Nov is off");
      }
      else if (Room(ctx, base, carroll) == kLabRoom)
      {
        // His lab: Rare's state 5 sees the room and hands him to the script (state 8, the level's message).
        ClearQueue(ctx, base, task);
        SetState(base, task, kStLeadWalk);
        REXLOG_INFO("pdz_carroll_orders: {} is over: he is in his lab (room {:#x}); his task is in Rare's state 5 and the "
                    "script takes him",
                    Name(s.order), kLabRoom);
        s.order = Order::kNone;
      }
      else if (s.order == Order::kFollow)
      {
        FollowTick(ctx, base, jo, now);
      }
      else
      {
        WaitTick(ctx, base, jo, now);
      }
    }
    else if (state == kStWait || state == kStFollow || state == kStTalk)
    {
      HandBack(ctx, base, "his task sat in one of our states with no order"); // never expected
    }

    // The prompt.
    const uint32_t st = L32(base, task + kTaskState);
    // Not in his wait-for-Jo state (7): the moment she is back within 10 m he says his AHEAD_IDLES line and walks on.
    const bool with_jo = s.met && (st == kStLeadWalk || st == kStLeadStart || st == kStWait || st == kStFollow);
    const char *no = nullptr;
    float d = 0.0f;
    if (!prompt_on)
    {
      no = "the switch is off";
    }
    else if (!jo)
    {
      no = "no player";
    }
    else if (!with_jo)
    {
      no = st == kStAtLab ? "he is at his lab (the script has him)"
                           : st == kStLeadWait ? "he is waiting for Jo to catch up (his own line comes first)"
                                               : "he is not with Jo (not met, or cowering)";
    }
    else if (now < s.cooldown_until)
    {
      no = "the cooldown after the last order";
    }
    else if ((st == kStLeadWalk || st == kStLeadStart) && now - s.state_at < 0.75f)
    {
      no = "he has just set off (a line of his own may come first)";
    }
    else if (CutscenePlaying(base))
    {
      no = "a cutscene";
    }
    else if (ConversationCount(base) != 0)
    {
      no = "a conversation is running";
    }
    else if (L32(base, carroll + kSpeaking) != 0 || L32(base, jo + kJoSpeaking) != 0)
    {
      no = "one of them is speaking";
    }
    else if (Queue(base, task) && (Call1(ctx, base, sub_8217F928, Queue(base, task), 2) & 0xFF) != 0)
    {
      no = "a line of his is queued (his task's speech channel is busy)";
    }
    else if ((L32(base, carroll + kEvents) & 0x2) || (L32(base, carroll + kAlert) & 0x30))
    {
      no = "shooting near him / he is alerted";
    }
    else
    {
      d = Dist(base, carroll, jo);
      const bool crosshair = REXCVAR_GET(pdz_carroll_orders_crosshair_Sun29Nov);
      const float range = (crosshair ? float(REXCVAR_GET(pdz_carroll_orders_range_m_Sat28Nov)) : 3.0f) * 100.0f + (s.shown ? 50.0f : 0.0f);
      const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f;
      const float dx = LF(base, carroll + kPosition) - LF(base, jo + kPosition), dz = LF(base, carroll + kPosition + 8) - LF(base, jo + kPosition + 8);
      const float len = std::sqrt(dx * dx + dz * dz);
      const float half = (float(REXCVAR_GET(pdz_carroll_orders_view_deg_Sat28Nov)) + (s.shown ? 10.0f : 0.0f)) * 3.14159265f / 180.0f;
      // Round 1b: Rare's green crosshair. The object under Jo's crosshair (+0x1F34) is he, or a part of his (+0x5C),
      // and Rare's own colour test for it (holder vtable +0x2AC, sub_8254E1C0) answers green (2, a friend).
      bool green = false;
      if (crosshair)
      {
        green = pdz::allytalk::GreenOn(ctx, base, jo, carroll);
        // Sun 29 Nov polish: once up, kept while her aim stays near his body (he sways in his idle).
        const bool near_aim = s.shown && pdz::allytalk::AimOffDeg(base, jo, carroll) <= pdz::allytalk::KeepDeg();
        if (green || near_aim)
        {
          s.green_at = now;
        }
      }
      if (d > range)
      {
        no = "too far";
      }
      else if (crosshair && !(green || (s.shown && now - s.green_at < float(pdz::allytalk::GraceS()))))
      {
        no = "Jo's crosshair is not green on him";
      }
      else if (!crosshair && len > 1.0f && (dx * std::sin(yaw) + dz * std::cos(yaw)) / len < std::cos(half))
      {
        no = "he is not in her view";
      }
      else
      {
        // Jo's health going down counts as a fight for 4 s.
        const float hp = LF(base, jo + kHealth);
        if (s.jo_health >= 0.0f && hp < s.jo_health - 0.001f)
        {
          s.jo_hurt_at = now;
        }
        s.jo_health = hp;
        if (now - s.fight_at > 0.3f)
        {
          s.fight_at = now;
          s.fight = pdz::allytalk::FightNear(base, jo, carroll); // (shared since Sun 29 Nov)
        }
        if (now - s.sight_at > 0.25f)
        {
          s.sight_at = now;
          s.sight = (Call1(ctx, base, sub_82517410, carroll, jo, 1) & 0xFF) != 0; // Rare's sight test, as his own states use it
        }
        if (s.fight || now - s.jo_hurt_at < 4.0f)
        {
          no = "a fight (someone alerted sees an enemy within 25 m, or Jo was just hurt)";
        }
        else if (!s.sight)
        {
          no = "no line of sight between them";
        }
      }
    }
    if (no)
    {
      s.why_not = no;
      if (s.shown)
      {
        Hide(ctx, base, no);
      }
      return;
    }
    if (!s.shown)
    {
      if (L32(base, s.script + kScriptPromptTarget) != 0)
      {
        return; // another prompt is up (Rare's own conversation): his wins
      }
      Call1(ctx, base, sub_82151F48, s.script, kIdWait, kIdFollow, kIdLead, jo, carroll);
      if (L32(base, s.script + kScriptPromptTarget) == 0)
      {
        return;
      }
      s.shown = true;
      REXLOG_INFO("pdz_carroll_orders: prompt shown (Rare's CommsRing: LEFT WAIT, UP FOLLOW, RIGHT LEAD ON): Carroll {:.1f} m "
                  "from Jo, {} and in sight, his task state {}, order {}",
                  d / 100.0f, REXCVAR_GET(pdz_carroll_orders_crosshair_Sun29Nov) ? "her crosshair green on him" : "in view", st,
                  Name(s.order));
      return;
    }
    const uint32_t pick = L32(base, s.script + kScriptPick);
    if (pick == kIdWait || pick == kIdFollow || pick == kIdLead)
    {
      Hide(ctx, base, "a pick");
      StartConversation(ctx, base, jo, pick);
    }
  }
} // namespace

// Carroll's task update: our frame tick, then Rare's code unchanged.
namespace restore29
{
  void CarrollProbe(PPCContext &ctx, uint8_t *base, uint32_t task); // restore_small_Sun29Nov.cpp (Sun 29 Nov probe)
}
REX_HOOK_RAW(sub_822BCE90)
{
  const uint32_t task = ctx.r3.u32;
  if (IsCarrollTask(base, task))
  {
    const double dt = ctx.f1.f64;
    restore29::CarrollProbe(ctx, base, task);
    Tick(ctx, base, task);
    ctx.r3.u64 = task;
    ctx.f1.f64 = dt;
  }
  __imp__sub_822BCE90(ctx, base);
}

// The Trinity Infiltration script's update: a prompt of ours never stays up once Carroll's task has stopped running
// (a cutscene, his death, the level's end).
void PdzBossTauntsTrinityTick(PPCContext &ctx, uint8_t *base); // boss_taunts_Sun29Nov.cpp (Sun 29 Nov: the Brothers)
REX_HOOK_RAW(sub_822C3FF8)
{
  State &s = g;
  FollowWatch(base);
  {
    const uint32_t script = ctx.r3.u32;
    const double f1 = ctx.f1.f64;
    PdzBossTauntsTrinityTick(ctx, base);
    ctx.r3.u64 = script;
    ctx.f1.f64 = f1;
  }
  if (s.shown || REXCVAR_GET(pdz_test_carroll_goto_Sat28Nov) != 0 || REXCVAR_GET(pdz_test_carroll_clear_Sat28Nov) != g_clear_seen)
  {
    const uint32_t script = ctx.r3.u32;
    const double f1 = ctx.f1.f64;
    if (s.shown && (Now(base) - s.last_tick > 0.25f || Now(base) + 1.0f < s.last_tick))
    {
      s.script = script;
      Hide(ctx, base, "his task stopped running");
    }
    TestGoto(ctx, base, script);
    TestClear(ctx, base, script);
    ctx.r3.u64 = script;
    ctx.f1.f64 = f1;
  }
  __imp__sub_822C3FF8(ctx, base);
}

// (Rare's "holds a weapon" test and the text-by-id hook for our labels: ally_talk_Sun29Nov.cpp, shared since Sun 29 Nov.)

// Called by the hook on Rare's conversation update (lab_cut_content.cpp), before and after Rare's code.
bool PdzCarrollOrdersConversationBefore(PPCContext &ctx, uint8_t *base, uint32_t task)
{
  State &s = g;
  if (!s.conv || task != s.conv || !Ok(base, task, 0x70) || L32(base, task) != kConvVtable ||
      L32(base, task + kConvCharacter) != s.carroll)
  {
    return false;
  }
  (void)ctx;
  if (std::fabs(Now(base) - s.conv_seen) > 5.0f)
  {
    s.conv = 0; // a leftover of an earlier level start: not ours any more
    return false;
  }
  s.conv_seen = Now(base);
  const char *note = pdz::allytalk::PrepareTalk(base, task, kResNone); // (shared: state 0 -> 7, a fail -> no order)
  if (Log() && *note)
  {
    REXLOG_INFO("pdz_carroll_orders: conversation {:08X} {} (pick code {})", task, note, base[task + kConvPick]);
  }
  pdz::allytalk::SetInTalk(true);
  return true;
}
void PdzCarrollOrdersConversationAfter(PPCContext &ctx, uint8_t *base, uint32_t task, uint8_t state_before)
{
  State &s = g;
  pdz::allytalk::SetInTalk(false);
  if (task != s.conv || !Ok(base, task, 0x70))
  {
    return;
  }
  const uint8_t state = base[task + kConvState];
  if (Log() && state != state_before)
  {
    REXLOG_INFO("pdz_carroll_orders: conversation {:08X} state {} -> {} (node {}, result {:#x}; Carroll speaking {:08X}, Jo "
                "speaking {:08X})",
                task, state_before, state, base[task + 0x48], L32(base, task + kConvResult), L32(base, s.carroll + kSpeaking),
                Jo(base) ? L32(base, Jo(base) + kJoSpeaking) : 0);
  }
  if (L32(base, task + kConvStatus) == 2)
  {
    ConversationOver(ctx, base, L32(base, task + kConvResult), "Rare's task ended it");
  }
}
