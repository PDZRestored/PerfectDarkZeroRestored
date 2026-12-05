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
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <fmt/format.h>
#include <rex/runtime.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "ally_talk_Sun29Nov.h"
#include "guest_function.h"
#include "guest_readable_Sat21Nov.h"
#include "lab_stealth.h"
#include "mouse_look.h"
#include "squad_orders_Sun29Nov.h"
#include "taunt_exchange_Sun29Nov.h"
#include "squad_cross_Mon30Nov.h"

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
REXCVAR_DEFINE_DOUBLE(pdz_squad_blanket_m_Mon30Nov, 30.0, "Gameplay",
                      "Squad orders (Mon 30 Nov): BLANKET ORDERS: an order given to any squad man goes to every man of the "
                      "squad present within this many metres of the man aimed at. One man answers (Jonathan if he is "
                      "among them, else the man aimed at); the rest act without a word. 0 = as before (the man aimed at, "
                      "and Jonathan's relay to his men)")
    .range(0.0, 200.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_stick_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov): orders stick. While a man is under COVER or STORM, Rare's pad group stage "
                    "messages (sent as Jo walks through the level) are held back; the last one is given back through "
                    "Rare's own handler when the order ends or a story step takes him. Rare's story stages always pass "
                    "(Outpost 6 and 7, the Bridge squad's release, and any stage while a story step is due). Off = Rare's "
                    "stages move the men as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_storm_move_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov): STORM moves the men. Out of a fight they move up to Rare's next pad group "
                    "stage ahead of Jo (Rare's own positions, picked every 4 s while STORM lasts). The Bridge's first "
                    "squad are handed to their ordinary AI (Rare's own hand-over at objective 0: they leave cover and "
                    "hunt); COVER brings them back to their home pads. Off = STORM only lifts Rare's fight limits")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_storm_fight_ai_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov): STORM in a fight: a man with an enemy target is given Rare's ordinary "
                    "guard AI on top of his squad task (the root task every enemy guard runs, with its own combat "
                    "advance and cover), as Rare does for the Bridge's first squad at objective 0. Taken off again "
                    "when he has had no target for 6 s, when the order ends, or when a story step is due. Off = he "
                    "fights from where he is with Rare's limits lifted")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cover_seek_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov): COVER with no pad group of Rare's: the man walks to the nearest free "
                    "cover pad of Rare's (a pad with Rare's cover flag, within 15 m over open links) and crouches there. "
                    "No cover pad near: he crouches where he is, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cover_stand_Wed02Dec, false, "Gameplay",
                    "Squad orders (Wed 2 Dec): COVER at TALL cover (Rare's wall cover pads: doorways, walls, pillars) "
                    "plays Rare's standing back-to-wall cover poses (the ones the allies' own scripts use on Outpost "
                    "and the Bridge, with their look round the corner first); the men crouch only behind LOW cover. "
                    "false = they crouch at every cover pad, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_storm_cover_only_Wed02Dec, false, "Gameplay",
                    "Squad orders (Wed 2 Dec): STORM's bound always ends in cover: a free cover pad 6-15 m forward, "
                    "else the nearest free cover pad forward of him up to 25 m, else he stays at the cover he is at "
                    "(and fights from there). false = the bound could end on open ground in a line when no cover pad "
                    "was found")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cover_keep_pad_Thu03Dec, false, "Gameplay",
                    "Squad orders (Thu 3 Dec): a man our COVER sent to a cover pad keeps that pad and its pose on every "
                    "level: after each fight of Rare's (which clears his queue) he walks back to the pad if he left it, "
                    "turns out and takes the pad's pose again (standing back to the wall at TALL cover, crouched at LOW "
                    "cover). Before, the Bridge's Jonathan was put in the pad-less crouch after every fight (crouched "
                    "near a door instead of standing cover), and the bridge squad got nothing. false = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_first_no_follow_Thu03Dec, false, "Gameplay",
                    "Squad orders (Thu 3 Dec): the Bridge's first squad never takes FOLLOW. Rare gives these six no "
                    "following (static defenders of their home pads), so FOLLOW does not reach them, the cross does not "
                    "list them for it, and it no longer recalls them to their home pads: they keep the order they have. "
                    "false = as before (FOLLOW recalled them to their home pads, up to 40 m back)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_first_cover_near_Thu03Dec, false, "Gameplay",
                    "Squad orders (Thu 3 Dec): the Bridge's first squad on COVER away from their home pads take the "
                    "nearest free cover pad near where they ARE (forward or level with them, tall cover first), and "
                    "that pad becomes the home pad Rare's own hold uses (Rare's walk, Rare's wall cover and fight rules "
                    "at a tall pad; crouched at a low one). No cover pad within 15 m: they crouch where they are. "
                    "false = as before (Rare's walk back to the first home pad, up to 13 m backwards)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_storm_bound_fallback_Thu03Dec, false, "Gameplay",
                    "Squad orders (Thu 3 Dec): a STORM bound that fails never leaves the man in the open. A man who has "
                    "not moved 1 m in the first 6 s of his bound is stopped then (before: after 12 s); a bound that "
                    "ends short of its pad is followed by one run to the nearest free cover pad within 10 m of him; "
                    "only then, or with no such pad, Rare's combat AI takes him. false = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_story_release_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov): story steps win early. The Bridge: Jonathan's order ends as Jo heads for "
                    "door 11; Outpost: a man held more than 30 m away ends his order once Jo is in the courtyard. When "
                    "the story takes Jonathan he says Rare's JON_ADVANCE_TEAM. A released man far away and out of every "
                    "player's view is moved by Rare's own unseen catch-up move (as Trinity Escape's teleports): the "
                    "Bridge's Jonathan to his door 11 button pad, Outpost's men to the palace door buttons")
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
REX_EXTERN(sub_821A1538);        // look-at-object task (memory, object, 1, 0, 0) (polish2: facing out of cover)
REX_EXTERN(sub_8219BE08);        // animation task (memory, name, 4, 0, 0, 0, 0)
REX_EXTERN(sub_8254B7C8);        // the weapon in a character's hand (character, 1) -> id
REX_EXTERN(sub_8214E520);        // a message to the level script (level manager, 0, 0, 0, &{0, type, id, param})
REX_EXTERN(sub_8252DE88);        // the game's kill (character, killer, 5, 1)
REX_EXTERN(sub_825AD148);        // move a character (character, &position, 0)
REX_EXTERN(sub_825AD3B0);        // set a human's look (character, f1 pitch, f2 yaw, radians)
REX_EXTERN(__imp__sub_8236F6A8); // Outpost: the squad task's message handler (r3 task, r4 &message)
REX_EXTERN(__imp__sub_82297F00); // the Bridge: the bridge squad task's message handler (r3 task, r4 &message)
REX_EXTERN(sub_82153AB8);        // does any human player see this point (&position) -> r3 (Rare's spawners' test)
REX_EXTERN(sub_8216A5D8);        // an AI pad by its number -> pad
REX_EXTERN(sub_821A3438);        // go-to-pad task constructor (memory, pad, hurry, 0, 0, 0)
REX_EXTERN(sub_8239D740);        // Rare's task memory (bytes, 10) -> memory
REX_EXTERN(sub_821D00B8);        // Rare's ordinary guard AI root task (DEFAULT, class 82092A8C) constructor (memory, 0)
REX_EXTERN(sub_82171210);        // run a task on top of the character's current one (scheduler, task)
REX_EXTERN(sub_82173088);        // end the top layer of a character's task stack (scheduler): its tasks deleted, layer popped

REXCVAR_DEFINE_BOOL(pdz_squad_cover_face_Mon30Nov, false, "Gameplay",
                    "Squad orders fix (Mon 30 Nov, polish 2): a man sent to cover turns to face out of it with Rare's own "
                    "turn (no snapping): to the enemy he knows of, else away from the wall (the open side of Rare's pad "
                    "links around his cover pad), else the way Jo is looking; while COVER holds he keeps turning to a new "
                    "enemy. Off = he crouches facing wherever the walk left him")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_storm_advance_Mon30Nov, false, "Gameplay",
                    "Squad orders fix (Mon 30 Nov, polish 2): STORM with no stage of Rare's near Jo (e.g. following her "
                    "into Outpost's village) sends the men to Rare's next stage ahead of Jo's area (up to 70 m), or, if "
                    "there is none, 10-15 m ahead along Jo's view on Rare's own pads, where they hold facing out. Fights "
                    "stay Rare's combat AI; story steps still win. Off = STORM does nothing until a stage is near")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);REXCVAR_DEFINE_BOOL(pdz_squad_storm_first_move_Mon30Nov, false, "Gameplay",
                    "Squad orders fix (Mon 30 Nov, polish 2): the Bridge's white-armoured first squad on STORM first MOVE "
                    "forward together (towards the enemy they know of, else Rare's next stage up the bridge, else 12.5 m "
                    "along Jo's view), on Rare's pads with Rare's walk, facing out; only once there (or after 10 s) are "
                    "they handed to Rare's combat AI. COVER sends them back to their home pads. Off = Rare's combat AI at "
                    "once, fighting from where they stand")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_storm_context_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov night): STORM is context sensitive. It sends the men at the enemies near Jo "
                    "(those she can see, or within 25 m of her; nearest to where she looks first), wherever she has led "
                    "them: every man in range moves up on them together on Rare's pads, facing out, then fights with Rare's "
                    "own combat AI. Only when no enemy is near Jo does STORM take Rare's next stage ahead of her (or move "
                    "up along her view). Outpost and the Bridge, Jonathan and the first squad included. Off = the earlier "
                    "STORM")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_follow_recall_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov night): FOLLOW is a radio recall. It reaches every squad man our orders hold "
                    "anywhere on the level, at any distance (COVER and STORM keep the blanket range), and the command "
                    "cross stays usable for it while any of our orders holds a man. Off = FOLLOW only within the range")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_first_giveback_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov night): the Bridge's first squad stay ours after STORM handed them to Rare's "
                    "combat AI (state 16): COVER or FOLLOW gives them back to their squad task (their home pads), unless "
                    "Rare's own objective 0 has handed them over for real (its task message 0x15). Off = after STORM they "
                    "stay Rare's for good")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_layer_end_rare_Mon30Nov, false, "Gameplay",
                    "Squad orders fix (Mon 30 Nov, catch-up job): the guard AI that STORM gives a man is taken off by "
                    "marking its task layers finished, so Rare's own scheduler ends them and resumes his squad task in its "
                    "own update; stage messages wait until the layers are gone. Off = the previous direct end of the "
                    "layer from the level tick (it crashed in log 133: a combat plan ran with its goal gone)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_cross_joined_Mon30Nov, false, "Gameplay",
                    "Squad command cross (Mon 30 Nov evening): a man counts for the cross (and its tutorial) only once he "
                    "has joined Jo (free in his companion state, near her, at least once), and only while he is on her "
                    "floor (within 4 m up or down). Captive or not-yet-met men never show it. Off = any squad man within "
                    "the blanket range")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_gun_byte_fix_Mon30Nov, false, "Gameplay",
                    "Squad orders fix (Mon 30 Nov evening): on Outpost a man is orderable without Rare's gun-ready byte "
                    "(+0x72). Rare clears it during the palace door sequence and sets it again only for the two button "
                    "men, so the third man stayed 'not free' for the rest of the level (log 133, trooper B)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_story_any_order_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov, cross job): Rare's story always wins under ANY order, FOLLOW included. A "
                    "message of the level code to a man (Outpost's door sequence, button errands, crates, the plateau, the "
                    "console; the Bridge squad's release; Outpost's story stages 6, 7, 42) or a story step due in his task "
                    "ends his order, checked every frame even while his squad task is not running. Rare's ordinary guard "
                    "AI given by STORM is taken off with Rare's own end of a task layer (82173088), and no leftover of it "
                    "may stay on top of his squad task. Off = as build 40d1fbe9e641 (its removal did not work: the Outpost "
                    "soft lock of log 130)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_squad_storm_bound_Tue01Dec, false, "Gameplay",
                    "Squad orders (Tue 1 Dec): STORM in a fight is a bound forward. With an enemy near Jo, each man on STORM "
                    "leaves Rare's fight for one advance: he runs to a free cover pad of Rare's between him and that enemy, "
                    "6-15 m further forward (reserved as Rare's own AI reserves its pads), or, with none, 8-12 m along the "
                    "line towards the enemy, in a line with the others. Jonathan goes first, each other man about 0.5 s "
                    "later. On arrival Rare's combat AI takes him again and fights from there. Holding STORM again makes the "
                    "next bound. Story steps still win. Off = as before (Rare's combat AI from where he stands)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_squad_storm_fight_Tue01Dec, false, "Gameplay",
                    "Squad orders (overnight Tue 1 / Wed 2 Dec): STORM must fight. After any STORM advance (with or "
                    "without an enemy near Jo) each man is handed to Rare's combat AI on arrival instead of holding, so he "
                    "fights whatever he sees or hears from there. STORM's enemy check also counts the enemies any squad "
                    "member knows of (his target) and the hostiles targeting Jo or the squad, up to 150 m away (the "
                    "Bridge fights at long range), not only those Jo can see within 60 m or that are within 25 m of her. "
                    "A man on the way or holding who is shot at, or has a target within 15 m, gets Rare's combat AI at "
                    "once. Story steps still win. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_82178558); // Rare's task memory for a layer's root (bytes) (as 823326B0)
REX_EXTERN(sub_821CF178); // Rare's one-step sequence task (class 820929F0) constructor (memory, 0, 0, 0)
REX_EXTERN(sub_821CF770); // put a task in that sequence (sequence, task)
REX_EXTERN(sub_8252D378); // Rare's pad reservation (character, pad): his old one freed, pad flag 0x80, owner at +0x182C
REX_EXTERN(sub_8252D3C8); // free a character's reserved pad (character)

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
  // (catch-up job) Layers of Rare's ordinary AI (DEFAULT 82092A8C / SEARCH 820933D0) still above the man's squad task
  // (with whatever they started on top): Rare's scheduler has not ended them yet.
  int OurLayersAbove(const uint8_t *base, uint32_t c, uint32_t task)
  {
    const uint32_t sched = c + kScheduler;
    const uint32_t top = Ok(base, sched + 0x528, 4) ? L32(base, sched + 0x528) : 0;
    if (!task || top < sched || top > sched + 0x528)
    {
      return 0;
    }
    const int depth = int((top - sched) / 0x84);
    int at = -1, lowest = -1;
    for (int k = 0; k < depth; ++k)
    {
      const uint32_t t = L32(base, sched + 0x84 * uint32_t(k));
      const uint32_t vt = Ok(base, t, 0x20) ? L32(base, t) : 0;
      at = t == task ? k : at;
      if (at >= 0 && k > at && lowest < 0 && (vt == 0x82092A8Cu || vt == 0x820933D0u))
      {
        lowest = k;
      }
    }
    return lowest >= 0 ? depth - lowest : 0;
  }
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
    // Mon 30 Nov
    uint8_t held_msg[4] = {};    // pdz_squad_stick_Mon30Nov: the last stage message held back
    bool has_held = false;
    float storm_pick_at = -1e9f; // pdz_squad_storm_move_Mon30Nov: the last stage pick
    int storm_stage = -1;        // the stage we sent last
    bool storm_ai = false;       // Rare's ordinary AI given to him (the first squad's state 16, or a DEFAULT of ours)
    uint32_t storm_default = 0;  // the DEFAULT task we pushed (0 for the first squad: Rare's state 16 pushed it)
    float storm_target_at = 0.0f, unstorm_until = -1e9f;
    uint32_t cover_pad = 0;      // pdz_squad_cover_seek_Mon30Nov: the cover pad he was sent to
    float cover_check_at = -1.0f; // (Wed 2 Dec) when to log whether he ended in cover (pad, height, pose)
    int cover_checks = 0;         // (Wed 2 Dec) the checks logged (at 4 s and 12 s)
    float cover_retry_at = 0.0f;  // (Wed 2 Dec) the walk to the cover pad queued again (a fight cleared it)
    int cover_retries = 0;
    const char *cover_pose = "";
    bool story_released = false; // the Bridge's Jonathan: released for door 11 (no more orders)
    // Mon 30 Nov (cross job): pdz_squad_story_any_order_Mon30Nov
    bool ever_default = false;   // a DEFAULT of ours was put on him this level (its leftovers are swept)
    int story_msg = -1;          // a story message of the level code reached him (its id; ends his order)
    double saved_arrival = 0.0;  // Outpost FOLLOW: Rare's stage arrival time (+0xD8) when the group was withheld
    bool joined = false;         // (evening) he has been free and near Jo at least once (pdz_squad_cross_joined_Mon30Nov)
    bool replay_due = false;     // (catch-up) a held stage waits for Rare's scheduler to end the guard AI's layers
    int layers_gone_ticks = 0;   // (catch-up) level ticks in a row with none of those layers above his squad task
    uint32_t face_target = 0;    // (polish2) the enemy he was last turned to (pdz_squad_cover_face_Mon30Nov)
    float face_at = -1e9f;
    uint32_t storm_pad = 0;      // (polish2) the pad STORM advanced him to (pdz_squad_storm_advance_Mon30Nov)
    bool storm_moving = false;   // (polish2) the Bridge's first squad: STORM's move-up before Rare's combat AI
    bool storm_moved = false;
    float storm_move_at = 0.0f;
    // (night2) pdz_squad_storm_context_Mon30Nov / pdz_squad_first_giveback_Mon30Nov
    bool handed_by_us = false;   // the Bridge's first squad: our STORM put him in Rare's state 16
    float storm_stage_at = -1e9f;
    uint32_t ctx_enemy = 0;      // the enemy near Jo he was sent at
    // (Tue 1 Dec) pdz_squad_storm_bound_Tue01Dec: STORM's bound forward in a fight
    float bound_asked_at = -1.0f; // STORM given (the stagger counts from here); < 0 none asked
    uint32_t bound_w = 0;         // our layer on his stack: Rare's one-step sequence (820929F0) ...
    uint32_t bound_go = 0;        // ... holding Rare's go-to-pad task
    uint32_t bound_pad = 0, bound_enemy = 0;
    bool bound_cover = false;     // a cover pad (reserved), else the line's pad
    bool bound_seen = false;      // the layer has been seen on his stack (Rare's push may hold it back a moment)
    float bound_at = 0.0f, bound_gone_at = -1.0f;
    float bound_round = -1.0f;    // the STORM it belongs to (the stagger's turns are counted among the men of one STORM)
    // (overnight Tue 1 Dec) pdz_squad_storm_fight_Tue01Dec
    float storm_health = -1.0f;   // his health at the last tick (a drop = he was shot)
    float report_at = -1.0f;      // the after-arrival report is due (his state, Rare's fight, his target)
    // (Thu 3 Dec)
    bool cover_was_fighting = false; // CoverUpkeep without a fight-start stamp: the fight's end is the edge
    uint32_t home_orig = 0;          // the Bridge's first squad: Rare's first home pad, before COVER moved it
    bool bound_retried = false;      // STORM's bound: the one fallback run has been made
    uint32_t bound_fail_pad = 0;     // the pad of a bound that ended short (the fallback is due)
    float bound_x0 = 0.0f, bound_z0 = 0.0f; // where the bound started (the "has not moved" test)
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
    // Mon 30 Nov: blanket orders (pdz_squad_blanket_m_Mon30Nov): the men who take it, and who answers
    bool blanket = false;
    uint32_t members = 0; // bit per man
    float advance_said_at = -1e9f;
    int teleports = 0;
    bool bridge_caught = false; // the Bridge: Jonathan's catch-up move done
    float phase_at = 0.0f;
    uint32_t bark = 0;
    bool in_task = false; // inside Rare's update of a man's squad task (his stack is not touched then)
    // Mon 30 Nov (cross job): the squad command cross (pdz_squad_cross_Mon30Nov)
    bool cross_order = false; // the order being given came from the cross (blanket range measured from Jo)
    bool cross_recall_only = false; // (night2) the cross is up for the FOLLOW recall only
    bool cross_aside = false;       // (night2) the cross has stepped aside for Rare's text
    bool cross_shown = false, cross_grey = false;
    std::string cross_why;
    // the test tool
    std::string tool_seen;
    int aim_man = -1; // the test tool's aim search: Jo's look stepped until Rare's aim ray is on the man
    float aim_pitch = 0.0f, aim_until = 0.0f;
    bool watching = false, speaking = false;
    float asked_at = 0.0f, spoke_at = 0.0f;
    std::string cue;
    bool tut_always_shown = false; // (Tue 1 Dec) pdz_test_squad_tutorial_always_Tue01Dec: shown in this level
  };
  State g;

  // (Tue 1 Dec) the man's bound layer (pdz_squad_storm_bound_Tue01Dec) is still on his task stack (not yet ended by
  // Rare's scheduler)
  bool BoundUp(const uint8_t *base, const Man &m)
  {
    const uint32_t c = m.character, sched = c + kScheduler;
    if (!m.bound_w || !Ok(base, sched + 0x528, 4))
    {
      return false;
    }
    const uint32_t top = L32(base, sched + 0x528);
    if (top < sched || top > sched + 0x528)
    {
      return false;
    }
    for (uint32_t k = 0; k < (top - sched) / 0x84; ++k)
    {
      if (L32(base, sched + 0x84 * k) == m.bound_w)
      {
        return Ok(base, m.bound_w, 80) && L32(base, m.bound_w) == 0x820929F0u;
      }
    }
    return false;
  }
  bool AnyBoundUp(const uint8_t *base, uint32_t c)
  {
    for (int j = 0; j < g.count && j < kMaxMen; ++j)
    {
      if (g.men[j].character == c && BoundUp(base, g.men[j]))
      {
        return true;
      }
    }
    return false;
  }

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
      return (st == 0 || (st == kOutParked && m.parked)) && base[task + kOutReleased] &&
             (base[task + kOutFree] || REXCVAR_GET(pdz_squad_gun_byte_fix_Mon30Nov)) && !base[task + kOutCrate] &&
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
        return (st == 3 || st == 6 || st == 10 || (st == kBriParkedA && m.parked)) && !(bits & 0x2) && !m.story_released;
      }
      // the first squad: holding their pads (0 / 1), free fire (4), or our following (3); not once Rare has handed
      // them to its generic AI (message 0x15, state 16)
      // (Mon 30 Nov: or Rare's state 16, his ordinary AI, while our STORM has given it: pdz_squad_storm_move_Mon30Nov)
      return base[task + 0x48] >= 1 && base[task + 0x48] <= 6 &&
             (st == 0 || st == 1 || st == 4 || (st == 3 && m.follow_state) || (st == 16 && m.storm_ai) || (st == kBriParkedA && m.parked)) && !(bits & (1u << 0x15));
    }
    if (level == kBridge && L32(base, task) == kBriTaskB)
    {
      return st == 0 || (st == 1 && m.parked); // the bridge squad has no scripted states
    }
    return false;
  }

  // Mon 30 Nov (cross job): a story step of Rare's is due in the man's squad task: one of its scripted messages is
  // pending, or Rare's script has him in a scripted state (anything but his companion states). The flags Rare clears
  // and sets in passing (Outpost's "free" byte) do not count: they only pause an order.
  const char *StoryDue(const uint8_t *base, int level, uint32_t task, const Man &m)
  {
    const uint32_t st = L32(base, task + kTaskState);
    if (level == kOutpost)
    {
      const uint32_t b = task + kOutBits;
      return Bit(base, b, 26)                                                 ? "Rare turns the squad on Jo"
             : Bit(base, b, 0) && !Bit(base, b, 10)                           ? "the palace door sequence (task message 0)"
             : Bit(base, b, 7) && !Bit(base, b, 10)                           ? "a door button errand (task message 7)"
             : base[task + kOutCrate] || (Bit(base, b, 11) && !Bit(base, b, 12) && !Bit(base, b, 13)) ? "the crate errand (task message 0x0B)"
             : Bit(base, b, 16) && !Bit(base, b, 18) && !Bit(base, b, 25)     ? "the console errand (task message 0x10)"
             : !(st == 0 || (st == kOutParked && m.parked))                   ? "a scripted state of Rare's"
                                                                              : nullptr;
    }
    if (level == kBridge && L32(base, task) == kBriTaskA)
    {
      const uint32_t bits = L32(base, task + kBriABits);
      if (base[task + 0x48] == 0)
      {
        return (bits & 0x2)          ? "his run to door 11 (task message 1)"
               : m.story_released    ? "Jo heads for door 11"
               : !(st == 3 || st == 6 || st == 10 || (st == kBriParkedA && m.parked)) ? "a scripted state of Rare's"
                                     : nullptr;
      }
      return (bits & (1u << 0x15)) ? "Rare's hand-over at objective 0 (task message 0x15)"
             : !(st == 0 || st == 1 || st == 4 || (st == 3 && m.follow_state) || (st == 16 && m.storm_ai) || (st == kBriParkedA && m.parked)) ? "a scripted state of Rare's"
                                   : nullptr;
    }
    return nullptr; // the bridge squad has no scripted states (its release is a message: NoteStory)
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

  // (Wed 2 Dec, pdz_squad_cover_stand_Wed02Dec) the pose at a cover pad: at a TALL pad (Rare's wall cover, flag 0x4,
  // not low 0x8) Rare's standing back-to-wall clips, played by name as the allies' own scripts play them on the
  // Bridge (sub_82294680) and Outpost: the look round the corner once (on the first arrival), then the back-to-wall
  // idle, held. Left / right by the pad's open side (0x100 = side 1 = left, 0x200 = right; the enemy's wall peeks use
  // the same sides). Pistol set for the pistol / the magsec (weapon 2 / 7, as the crouch), else the rifle set. A LOW pad
  // or none: Rare's fallback crouch. Returns the pose's name for the log.
  const char *QueueCoverPose(PPCContext &ctx, uint8_t *base, uint32_t task, uint32_t c, uint32_t pad, bool look_first)
  {
    const uint32_t flags = Ok(base, pad, 0x40) ? L32(base, pad + 0x34) : 0;
    if (!REXCVAR_GET(pdz_squad_cover_stand_Wed02Dec) || !(flags & 0x4) || (flags & 0x8))
    {
      QueueCrouch(ctx, base, task, c);
      return flags & 0x8 ? "crouched behind low cover (Rare's crouched aim idle)" : "crouched (no tall cover pad: Rare's crouched aim idle)";
    }
    const uint32_t q = Queue(base, task);
    const uint32_t weapon = Call(ctx, base, sub_8254B7C8, c, 1);
    const bool pistol = weapon == 2 || weapon == 7;
    const bool left = (flags & 0x100) && !(flags & 0x200);
    // "aid_anim_chars_cover_wall_..." in the exe image (the allies' scripts name them)
    const uint32_t idle = pistol ? (left ? 0x8209BA5Cu : 0x8209BA90u) : (left ? 0x8209B858u : 0x8209B88Cu);
    const uint32_t look = pistol ? (left ? 0x8209B9F8u : 0x8209BAC8u) : (left ? 0x8209B8C0u : 0x8209B8F0u);
    const auto play = [&](uint32_t name, uint32_t mode, bool hold) {
      const uint32_t anim = q ? Call(ctx, base, sub_821784F0, 0x58) : 0;
      if (!Ok(base, anim, 0x58))
      {
        return false;
      }
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = anim;
      frame.ctx.r4.u64 = name;
      frame.ctx.r5.u64 = mode;
      frame.ctx.r6.u64 = 0;
      frame.ctx.r7.u64 = 0;
      frame.ctx.r8.u64 = 0;
      frame.ctx.r9.u64 = 0;
      sub_8219BE08(frame.ctx, base);
      const uint32_t tk = frame.ctx.r3.u32;
      if (!Ok(base, tk, 0x58))
      {
        return false;
      }
      if (hold)
      {
        S16(base, tk + 0x3C, L16(base, tk + 0x3C) | 0x200);
      }
      Call(ctx, base, sub_8217F0F0, q, tk);
      return true;
    };
    if (look_first)
    {
      play(look, 1, false);
    }
    if (!play(idle, 4, true))
    {
      QueueCrouch(ctx, base, task, c);
      return "crouched (the standing clip could not be queued)";
    }
    return pistol ? (left ? (look_first ? "standing back to the wall, left (pistol 43backleftlook, then 43backleftintoidle)" : "standing back to the wall, left (pistol 43backleftintoidle)")
                          : (look_first ? "standing back to the wall, right (pistol 44backrightlook, then 44backrightintoidle)" : "standing back to the wall, right (pistol 44backrightintoidle)"))
                  : (left ? (look_first ? "standing back to the wall, left (rifle 41leftbacklook, then 41leftbackintoidle)" : "standing back to the wall, left (rifle 41leftbackintoidle)")
                          : (look_first ? "standing back to the wall, right (rifle 42rightbacklook, then 42rightbackintoidle)" : "standing back to the wall, right (rifle 42rightbackintoidle)"));
  }
  const char *PadHeight(const uint8_t *base, uint32_t pad)
  {
    const uint32_t f = Ok(base, pad, 0x40) ? L32(base, pad + 0x34) : 0;
    return (f & 0x8) ? "LOW cover (Rare's flag 0x8)" : (f & 0x4) ? "TALL cover (Rare's wall flag 0x4)" : "not a cover pad";
  }

  bool FirstSquad(const uint8_t *base, int level, uint32_t task); // (below)
  // ---- Mon 30 Nov: helpers of the squad job ----
  uint32_t Scratch()
  {
    static uint32_t s = 0;
    if (!s)
    {
      s = REX_KERNEL_MEMORY()->SystemHeapAlloc(64);
    }
    return s;
  }
  // A stage message {0, 0, id, param} handed to Rare's own handler of the man's squad task (Outpost / the bridge
  // squad), past our hold.
  // (catch-up job, pdz_squad_layer_end_rare_Mon30Nov) Not while a layer of Rare's ordinary AI is still above his squad
  // task (marked finished, not yet ended by Rare's scheduler): false = not sent, the caller tries again later.
  bool SendStage(PPCContext &ctx, uint8_t *base, int level, uint32_t task, uint8_t id, uint8_t param)
  {
    const uint32_t s = Scratch();
    if (!s || !Ok(base, task, 0x100))
    {
      return false;
    }
    if (REXCVAR_GET(pdz_squad_layer_end_rare_Mon30Nov) &&
        (OurLayersAbove(base, L32(base, task + kTaskCharacter), task) > 0 || AnyBoundUp(base, L32(base, task + kTaskCharacter))))
    {
      return false; // (Tue 1 Dec: nor while STORM's bound layer is up: it is ended by Rare's scheduler, never in the same frame)
    }
    base[s + 32] = 0;
    base[s + 33] = 0;
    base[s + 34] = id;
    base[s + 35] = param;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = task;
    frame.ctx.r4.u64 = s + 32;
    if (level == kOutpost)
    {
      __imp__sub_8236F6A8(frame.ctx, base);
    }
    else if (level == kBridge && L32(base, task) == kBriTaskB)
    {
      __imp__sub_82297F00(frame.ctx, base);
    }
    return true;
  }
  // pdz_squad_stick_Mon30Nov: the held stage given back (the order ends, or a story step takes him).
  void ReplayHeld(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task, const char *why)
  {
    Man &m = g.men[i];
    if (!m.has_held || !task)
    {
      return;
    }
    if (!SendStage(ctx, base, level, task, m.held_msg[2], m.held_msg[3]))
    {
      if (!m.replay_due)
      {
        REXLOG_INFO("pdz_squad_orders: {}: Rare's held stage message (id {}, param {}) waits until Rare's scheduler has ended the "
                    "guard AI's layers ({})",
                    ManName(level, i), m.held_msg[2], m.held_msg[3], why);
      }
      m.replay_due = true; // (MonTick gives it back once they are gone)
      return;
    }
    m.has_held = false;
    m.replay_due = false;
    REXLOG_INFO("pdz_squad_orders: {}: Rare's held stage message (id {}, param {}) given back through Rare's handler ({})",
                ManName(level, i), m.held_msg[2], m.held_msg[3], why);
  }
  // Rare's spawners' test (82153AB8, as counter_op_guards.cpp calls it): does any human player see this point?
  bool SeenAt(PPCContext &ctx, uint8_t *base, const float p[3])
  {
    const uint32_t s = Scratch();
    if (!s)
    {
      return true;
    }
    SF(base, s + 48, p[0]);
    SF(base, s + 52, p[1]);
    SF(base, s + 56, p[2]);
    rex::CallFrame frame(ctx);
    frame.ctx.r1.u64 = (ctx.r1.u32 - 0x800) & ~0xFu;
    frame.ctx.r3.u64 = s + 48;
    sub_82153AB8(frame.ctx, base);
    return (frame.ctx.r3.u32 & 0xFF) != 0;
  }
  bool SeenMan(PPCContext &ctx, uint8_t *base, uint32_t c)
  {
    const float p[3] = {LF(base, c + kPosition), LF(base, c + kPosition + 4) + 100.0f, LF(base, c + kPosition + 8)};
    return SeenAt(ctx, base, p);
  }
  uint32_t PadNumber(PPCContext &ctx, uint8_t *base, uint32_t number)
  {
    const uint32_t pad = Call(ctx, base, sub_8216A5D8, number);
    return Ok(base, pad, 0x40) ? pad : 0;
  }
  // Rare's catch-up move of Trinity Escape's teleports (822D9DBC-822D9DE8): the man's movement object (+0x30F0),
  // its vtable +0x24 (movement, &pad position, &zero offset, 0).
  void TeleportToPad(PPCContext &ctx, uint8_t *base, uint32_t c, uint32_t pad)
  {
    const uint32_t mv = L32(base, c + 0x30F0), s = Scratch();
    if (!s || !Ok(base, mv, 0x40) || !Ok(base, pad, 0x40))
    {
      return;
    }
    const uint32_t fn = L32(base, L32(base, mv) + 0x24);
    SF(base, s + 16, 0.0f);
    SF(base, s + 20, 0.0f);
    SF(base, s + 24, 0.0f);
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = mv;
    frame.ctx.r4.u64 = pad + 0x10;
    frame.ctx.r5.u64 = s + 16;
    frame.ctx.r6.u64 = 0;
    if (PPCFunc *f = pdz::GuestFunction(fn, "squad catch-up move"))
    {
      f(frame.ctx, base);
    }
  }
  float PadDist(const uint8_t *base, uint32_t pad, uint32_t c)
  {
    const float dx = LF(base, pad + 0x10) - LF(base, c + kPosition), dy = LF(base, pad + 0x14) - LF(base, c + kPosition + 4),
                dz = LF(base, pad + 0x18) - LF(base, c + kPosition + 8);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  // pdz_squad_cover_seek_Mon30Nov: the nearest free cover pad of Rare's (pad +0x34 flags 0x4 / 0x8 = cover, as Rare's
  // cover planner tests them; 0x90 = taken) reached over open links from his own pad (+0xB4), within 15 m of him, and
  // not already picked for another of the men.
  // (Thu 3 Dec) options: use_dir = only pads forward of or level with him along (fx, fz) (a pad within 3 m counts
  // whatever its direction); exclude = a pad never taken; reach in cm; tall_only = Rare's wall cover pads only. A pad
  // he has reserved himself counts as free (Rare's flag 0x80 with him as the owner).
  uint32_t CoverPadNear(const uint8_t *base, int i, bool use_dir = false, float fx = 0.0f, float fz = 0.0f, uint32_t exclude = 0,
                        float reach = 1500.0f, bool tall_only = false)
  {
    const uint32_t c = g.men[i].character, from = L32(base, c + 0xB4);
    if (!Ok(base, from, 0x40))
    {
      return 0;
    }
    const bool own_ok = REXCVAR_GET(pdz_squad_cover_keep_pad_Thu03Dec);
    const uint32_t mine = Ok(base, c, 0x3300) ? L32(base, c + 0x182C) : 0;
    uint32_t seen[320];
    int depth[320];
    int n = 0;
    seen[n] = from;
    depth[n++] = 0;
    uint32_t best = 0;
    float best_d = reach;
    for (int k = 0; k < n; ++k)
    {
      const uint32_t pad = seen[k];
      const uint32_t flags = L32(base, pad + 0x34);
      const bool free_pad = !(flags & 0x90) || (own_ok && pad == mine && !(flags & 0x10));
      if ((flags & 0xC) && free_pad && pad != exclude && !(tall_only && (!(flags & 0x4) || (flags & 0x8))))
      {
        bool taken = false;
        for (int j = 0; j < g.count; ++j)
        {
          taken = taken || (j != i && (g.men[j].cover_pad == pad || (own_ok && g.men[j].bound_pad == pad)));
        }
        const float d = PadDist(base, pad, c);
        bool dir_ok = true;
        if (use_dir && d > 300.0f)
        {
          const float dx = LF(base, pad + 0x10) - LF(base, c + kPosition), dz = LF(base, pad + 0x18) - LF(base, c + kPosition + 8);
          const float d2 = std::sqrt(dx * dx + dz * dz);
          dir_ok = d2 < 1.0f || (dx * fx + dz * fz) / d2 >= -0.25f;
        }
        if (!taken && dir_ok && d < best_d)
        {
          best = pad, best_d = d;
        }
      }
      if (depth[k] >= 12)
      {
        continue;
      }
      uint32_t link = L32(base, pad + 8);
      for (int q = 0; Ok(base, link, 16) && q < 32 && n < 320; ++q, link = L32(base, link + 4))
      {
        const uint32_t to = L32(base, link);
        if (base[link + 14] != 0 || base[link + 15] == 0 || !Ok(base, to, 0x40) || PadDist(base, to, c) > 2500.0f)
        {
          continue;
        }
        bool dup = false;
        for (int z = 0; z < n && !dup; ++z)
        {
          dup = seen[z] == to;
        }
        if (!dup)
        {
          seen[n] = to;
          depth[n++] = depth[k] + 1;
        }
      }
    }
    return best;
  }
  // Rare's go-to-pad task (821A3438, as lab_stealth's walks) pushed on the squad task's own queue, before the crouch.
  bool QueueGoToPad(PPCContext &ctx, uint8_t *base, uint32_t task, uint32_t pad)
  {
    const uint32_t q = Queue(base, task);
    const uint32_t go = q ? Call(ctx, base, sub_821784F0, 96) : 0;
    if (!Ok(base, go, 96))
    {
      return false;
    }
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = go;
      frame.ctx.r4.u64 = pad;
      frame.ctx.r5.u64 = 1; // Rare's hurry byte (the chase route's)
      frame.ctx.r6.u64 = 0;
      frame.ctx.r7.u64 = 0;
      frame.ctx.r8.u64 = 0;
      sub_821A3438(frame.ctx, base);
    }
    Call(ctx, base, sub_8217F0F0, q, go);
    return true;
  }
  // pdz_squad_cover_face_Mon30Nov: which way is out of cover at a pad: the open side of Rare's pad links around it
  // (the mean direction to its linked pads; a pad against a wall has its links on the open side). False when the links
  // don't lean one way (no wall to read).
  bool OpenSide(const uint8_t *base, uint32_t pad, float &ox, float &oz)
  {
    float sx = 0.0f, sz = 0.0f;
    int n = 0;
    uint32_t link = L32(base, pad + 8);
    for (int q = 0; Ok(base, link, 16) && q < 32; ++q, link = L32(base, link + 4))
    {
      const uint32_t to = L32(base, link);
      if (!Ok(base, to, 0x40))
      {
        continue;
      }
      const float dx = LF(base, to + 0x10) - LF(base, pad + 0x10), dz = LF(base, to + 0x18) - LF(base, pad + 0x18);
      const float d = std::sqrt(dx * dx + dz * dz);
      if (d > 1.0f)
      {
        sx += dx / d, sz += dz / d, ++n;
      }
    }
    const float len = std::sqrt(sx * sx + sz * sz);
    if (n == 0 || len / float(n) < 0.3f)
    {
      return false;
    }
    ox = sx / len, oz = sz / len;
    return true;
  }
  // Rare's look task constructors (memory, object or &point, 1, 0, 0): five arguments.
  uint32_t LookTask(PPCContext &ctx, uint8_t *base, PPCFunc *f, uint32_t mem, uint32_t what)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = mem;
    frame.ctx.r4.u64 = what;
    frame.ctx.r5.u64 = 1;
    frame.ctx.r6.u64 = 0;
    frame.ctx.r7.u64 = 0;
    f(frame.ctx, base);
    return frame.ctx.r3.u32;
  }
  // pdz_squad_cover_face_Mon30Nov: Rare's own turn, as his states queue it: the look-at-object task (821A1538) at the
  // enemy he knows of, else the look-at-point task (821A14A0, it copies the point) 5 m out from the pad. Queued after
  // the walk and before the crouch. Returns what he faces (for the log), or nullptr.
  const char *QueueFaceOut(PPCContext &ctx, uint8_t *base, int i, uint32_t task, uint32_t pad)
  {
    Man &m = g.men[i];
    const uint32_t q = Queue(base, task), c = m.character;
    const uint32_t mem = q ? Call(ctx, base, sub_821784F0, 0x50) : 0;
    if (!Ok(base, mem, 0x50))
    {
      return nullptr;
    }
    m.face_at = Now(base);
    const uint32_t enemy = L32(base, c + kTarget);
    if (Ok(base, enemy, 0x100) && Alive(base, enemy))
    {
      const uint32_t look = LookTask(ctx, base, sub_821A1538, mem, enemy);
      Call(ctx, base, sub_8217F0F0, q, look);
      m.face_target = enemy;
      return "the enemy he knows of";
    }
    m.face_target = 0;
    const uint32_t at = Ok(base, pad, 0x40) ? pad + 0x10 : c + kPosition;
    float ox = 0.0f, oz = 1.0f;
    const char *why = nullptr;
    if (Ok(base, pad, 0x40) && OpenSide(base, pad, ox, oz))
    {
      why = "away from the wall (the open side of Rare's pad links)";
    }
    else if (const uint32_t jo = Jo(base))
    {
      const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f;
      ox = std::sin(yaw), oz = std::cos(yaw);
      why = "the way Jo is looking";
    }
    const uint32_t s = Scratch();
    if (!why || !s)
    {
      return nullptr;
    }
    SF(base, s + 48, LF(base, at) + 500.0f * ox);
    SF(base, s + 52, LF(base, at + 4));
    SF(base, s + 56, LF(base, at + 8) + 500.0f * oz);
    const uint32_t look = LookTask(ctx, base, sub_821A14A0, mem, s + 48);
    Call(ctx, base, sub_8217F0F0, q, look);
    return why;
  }
  // COVER with no pad group: to the nearest cover pad and crouch there; none near: crouch here.
  void CoverHere(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task)
  {
    Man &m = g.men[i];
    m.cover_pad = 0;
    if (REXCVAR_GET(pdz_squad_cover_seek_Mon30Nov))
    {
      const uint32_t pad = CoverPadNear(base, i);
      if (pad && QueueGoToPad(ctx, base, task, pad))
      {
        m.cover_pad = pad;
        REXLOG_INFO("pdz_squad_orders: {}: COVER: to Rare's cover pad {:08X} (number {}, flags {:08X}, {}) {:.1f} m away",
                    ManName(level, i), pad, L16(base, pad + 0x40), L32(base, pad + 0x34), PadHeight(base, pad),
                    PadDist(base, pad, m.character) / 100.0f);
      }
      else
      {
        REXLOG_INFO("pdz_squad_orders: {}: COVER: no free cover pad of Rare's within 15 m: he crouches where he is", ManName(level, i));
      }
    }
    if (REXCVAR_GET(pdz_squad_cover_face_Mon30Nov))
    {
      const char *faces = QueueFaceOut(ctx, base, i, task, m.cover_pad);
      REXLOG_INFO("pdz_squad_orders: {}: COVER: he turns to face out of cover with Rare's own turn: {}", ManName(level, i),
                  faces ? faces : "no way out found (left as it is)");
    }
    m.cover_pose = QueueCoverPose(ctx, base, task, m.character, m.cover_pad, true);
    m.cover_check_at = Now(base) + 4.0f;
    m.cover_checks = 0;
    m.cover_retries = 0;
    m.cover_retry_at = Now(base) + 4.0f; // (the first walk's own time first)
    REXLOG_INFO("pdz_squad_orders: {}: COVER: the pose: {}", ManName(level, i), m.cover_pose);
  }
  // (Thu 3 Dec, pdz_squad_cover_keep_pad_Thu03Dec) COVER held by us at a cover pad (his task parked): the upkeep,
  // once per update of his task, the same on every level (it was Outpost's alone; the Bridge's Jonathan got the
  // pad-less crouch after every fight, whatever his pad). Rare's fight on top of his task clears his queue (the walk
  // to the pad and the pose with it). have_fs: the task keeps a fight-start stamp (its change = a fight began and the
  // queue went); without one the fight's end is the edge.
  //   - the queue was cleared: the walk to his pad again if he is away from it, the turn out, the pad's own pose
  //     (standing back to the wall at a TALL pad, crouched at a LOW one or with no pad);
  //   - out of the fight and away from the pad: the same, at most every 4 s;
  //   - a new enemy he knows of while he is at the pad: Rare's turn to him.
  void CoverUpkeep(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task, bool have_fs, double fs)
  {
    Man &m = g.men[i];
    const uint32_t c = m.character;
    const float now = Now(base);
    const float d = m.cover_pad ? PadDist(base, m.cover_pad, c) : -1.0f;
    if (m.cover_check_at > 0.0f && now > m.cover_check_at)
    {
      m.cover_check_at = ++m.cover_checks < 2 ? now + 8.0f : -1.0f;
      const uint32_t enemy = L32(base, c + kTarget);
      REXLOG_INFO("pdz_squad_orders: {}: COVER check ({} s on): pad {:08X} ({}), pose {}: {}{}", ManName(level, i),
                  m.cover_checks == 1 ? 4 : 12, m.cover_pad, PadHeight(base, m.cover_pad), m.cover_pose,
                  !m.cover_pad ? "no cover pad (held where he was)" : d < 150.0f ? fmt::format("IN COVER ({:.1f} m from the pad)", d / 100.0f)
                                                                     : fmt::format("NOT at the pad ({:.1f} m from it)", d / 100.0f),
                  Ok(base, enemy, 0x100) && Alive(base, enemy) ? fmt::format("; facing the enemy he knows of {:08X}", enemy) : std::string("; no enemy known"));
    }
    const bool fighting = Fighting(base, c);
    const bool cleared = have_fs ? fs != m.fight_start_seen : (m.cover_was_fighting && !fighting);
    if (have_fs)
    {
      m.fight_start_seen = fs;
    }
    m.cover_was_fighting = fighting;
    const bool face = REXCVAR_GET(pdz_squad_cover_face_Mon30Nov);
    const bool away = m.cover_pad && REXCVAR_GET(pdz_squad_cover_stand_Wed02Dec) && d > 150.0f;
    if (cleared || (away && !fighting && now > m.cover_retry_at && m.cover_retries < 20))
    {
      const bool walk = away && (cleared || m.cover_retries < 20);
      if (!cleared)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
      }
      const bool walking = walk && QueueGoToPad(ctx, base, task, m.cover_pad);
      if (face)
      {
        QueueFaceOut(ctx, base, i, task, m.cover_pad);
      }
      const char *pose = QueueCoverPose(ctx, base, task, c, away && !walking ? 0 : m.cover_pad, false);
      if (walking)
      {
        m.cover_retry_at = now + 4.0f;
        ++m.cover_retries;
      }
      if (walking || cleared)
      {
        static uint32_t logged = 0;
        if (logged++ < 400)
        {
          REXLOG_INFO("pdz_squad_orders: {}: COVER kept ({}): {}the turn out and the pose again: {}", ManName(level, i),
                      cleared ? "a fight of Rare's cleared his queue" : "out of the fight and not at his cover pad",
                      walking ? fmt::format("the walk back to his cover pad {:08X} ({:.1f} m, try {}), ", m.cover_pad, d / 100.0f, m.cover_retries)
                              : std::string(),
                      pose);
        }
      }
      return;
    }
    if (face)
    {
      // (polish2) a new enemy he knows of while COVER holds: Rare's turn to him, once he is at his pad
      const uint32_t enemy = L32(base, c + kTarget);
      const bool there = !m.cover_pad || d < 120.0f;
      if (there && enemy != m.face_target && Ok(base, enemy, 0x100) && Alive(base, enemy) && now - m.face_at > 2.0f)
      {
        pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
        QueueFaceOut(ctx, base, i, task, m.cover_pad);
        QueueCoverPose(ctx, base, task, c, m.cover_pad, false);
        REXLOG_INFO("pdz_squad_orders: {}: COVER: he turns to the enemy he knows of ({:08X}) with Rare's own turn", ManName(level, i), enemy);
      }
    }
  }
  // What a parked COVER ended as, for the log.
  std::string CoverHeld(const uint8_t *base, const Man &m)
  {
    return m.cover_pad ? fmt::format("he holds at Rare's cover pad {:08X} ({}), pose: {}", m.cover_pad, PadHeight(base, m.cover_pad), m.cover_pose)
                       : std::string("no free cover pad of Rare's near: he holds here, crouched (Rare's fallback crouch)");
  }
  // Rare's ordinary AI on top of his squad task (STORM): the tasks of the classes DEFAULT (82092A8C) and SEARCH
  // (820933D0) above the squad task on his stack, taken off with Rare's own removal (82171508).
  int RemoveStormAi(PPCContext &ctx, uint8_t *base, uint32_t c, uint32_t task)
  {
    const uint32_t sched = c + kScheduler;
    const uint32_t top = L32(base, sched + 0x528);
    if (top < sched || top > sched + 0x528)
    {
      return 0;
    }
    const int depth = int((top - sched) / 0x84);
    int at = -1;
    for (int k = 0; k < depth; ++k)
    {
      at = L32(base, sched + 0x84 * uint32_t(k)) == task ? k : at;
    }
    if (REXCVAR_GET(pdz_squad_story_any_order_Mon30Nov) || REXCVAR_GET(pdz_squad_layer_end_rare_Mon30Nov))
    {
      // Mon 30 Nov (cross job): DEFAULT and SEARCH are layers of the stack, not sub-tasks of the top layer, so Rare's
      // sub-task removal (82171508) never found them (log 130: one "removal" per frame, the layer stayed on top and his
      // squad task stopped running). Rare's own end of the top layer (82173088: its tasks deleted, the layer popped,
      // the layer below resumed) is called down to the lowest DEFAULT / SEARCH layer above his squad task, with
      // everything that layer started on top of it. Never inside Rare's update of his own stack.
      if (at < 0)
      {
        return 0;
      }
      int lowest = -1;
      for (int k = at + 1; k < depth && lowest < 0; ++k)
      {
        const uint32_t t = L32(base, sched + 0x84 * uint32_t(k));
        const uint32_t vt = Ok(base, t, 0x20) ? L32(base, t) : 0;
        lowest = vt == 0x82092A8Cu || vt == 0x820933D0u ? k : -1;
      }
      if (REXCVAR_GET(pdz_squad_layer_end_rare_Mon30Nov))
      {
        // Mon 30 Nov (catch-up job, the crash of log 133): our direct call of 82173088 from the level tick popped the
        // layers but never resumed the layer below (Rare's 82173268 does: vtable +36 of its tasks), and Jonathan's
        // combat plan then ran with its goal gone (821B9DC0: read of null + 0x18). Now each layer from the lowest
        // DEFAULT / SEARCH up is only marked finished (task status +12 = 2, as Rare's own tasks finish themselves);
        // Rare's scheduler (82172B28) ends a finished top layer and resumes the one below, in its own update.
        int marked = 0;
        for (int k = lowest; lowest >= 0 && k < depth; ++k)
        {
          const uint32_t t = L32(base, sched + 0x84 * uint32_t(k));
          if (Ok(base, t, 0x10) && L32(base, t + 12) != 2)
          {
            S32(base, t + 12, 2);
            ++marked;
          }
        }
        return marked;
      }
      if (g.in_task)
      {
        return 0;
      }
      int popped = 0, d = depth;
      while (lowest >= 0 && d > lowest && popped < 16)
      {
        Call(ctx, base, sub_82173088, sched);
        const uint32_t now_top = L32(base, sched + 0x528);
        const int nd = now_top >= sched && now_top <= sched + 0x528 ? int((now_top - sched) / 0x84) : 0;
        if (nd >= d)
        {
          break; // (nothing was popped: stop)
        }
        ++popped;
        d = nd;
      }
      return popped;
    }
    int removed = 0;
    for (int k = depth - 1; k > at && k >= 0; --k)
    {
      const uint32_t t = L32(base, sched + 0x84 * uint32_t(k));
      const uint32_t vt = Ok(base, t, 0x20) ? L32(base, t) : 0;
      if (vt == 0x82092A8Cu || vt == 0x820933D0u)
      {
        Call(ctx, base, sub_82171508, sched, t);
        ++removed;
      }
    }
    return removed;
  }
  // STORM in a fight (pdz_squad_storm_fight_ai_Mon30Nov): Rare's ordinary guard AI root (DEFAULT) on top of his task,
  // made as Rare's state 16 makes it (8229528C-822952E4).
  uint32_t PushDefault(PPCContext &ctx, uint8_t *base, uint32_t c)
  {
    const uint32_t mem = Call(ctx, base, sub_8239D740, 0x58, 10);
    if (!Ok(base, mem, 0x58))
    {
      return 0;
    }
    const uint32_t t = Call(ctx, base, sub_821D00B8, mem, 0);
    if (!Ok(base, t, 0x58))
    {
      return 0;
    }
    Call(ctx, base, sub_82171210, c + kScheduler, t);
    return t;
  }
  void EndStormAi(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task, const char *why)
  {
    Man &m = g.men[i];
    if (!m.storm_ai)
    {
      return;
    }
    m.storm_ai = false;
    m.storm_default = 0;
    if (task && FirstSquad(base, level, task) && (L32(base, task + kBriABits) & (1u << 0x15)) &&
        REXCVAR_GET(pdz_squad_story_any_order_Mon30Nov))
    {
      // Mon 30 Nov (cross job): Rare's own hand-over at objective 0 (message 0x15) has come: state 16 and its AI are
      // Rare's now, left as they are
      REXLOG_INFO("pdz_squad_orders: {}: STORM's hand-over ends ({}): Rare's own hand-over at objective 0 has come, his AI stays", ManName(level, i),
                  why);
      return;
    }
    const int removed = task ? RemoveStormAi(ctx, base, m.character, task) : 0;
    m.unstorm_until = Now(base) + 3.0f; // (a SEARCH's end queues a fresh DEFAULT: swept for 3 s)
    if (task && FirstSquad(base, level, task))
    {
      S32(base, task + kBriABits, L32(base, task + kBriABits) & ~0x400000u); // Rare's "state 16 done" bit
      if (L32(base, task + kTaskState) == 16)
      {
        S32(base, task + kTaskState, 0); // Rare's hold of his home pad, in its wall cover
      }
    }
    REXLOG_INFO("pdz_squad_orders: {}: Rare's ordinary AI taken off him ({}): {} layer(s) {}{}", ManName(level, i), why, removed, REXCVAR_GET(pdz_squad_layer_end_rare_Mon30Nov) ? "marked finished for Rare's scheduler to end" : "removed",
                task && FirstSquad(base, level, task) ? "; back to Rare's hold of his home pad (state 0)" : "");
  }

  // (Tue 1 Dec) STORM's bound ends early (the order ends, a story step): its layer marked finished for Rare's scheduler
  // to end in its own update (never ended from here: the catch-up crash rule), and the pad he reserved freed.
  void BoundAbort(PPCContext &ctx, uint8_t *base, int level, int i, const char *why)
  {
    Man &m = g.men[i];
    const uint32_t c = m.character;
    const bool up = BoundUp(base, m);
    if (up && L32(base, m.bound_w + 12) != 2)
    {
      S32(base, m.bound_w + 12, 2);
    }
    if (m.bound_w || m.bound_asked_at >= 0.0f)
    {
      REXLOG_INFO("pdz_squad_orders: {}: STORM bound: stopped ({}){}", ManName(level, i), why,
                  up ? ": its layer marked finished for Rare's scheduler to end" : "");
    }
    if (m.bound_cover && m.bound_pad && Ok(base, c, 0x3300) && L32(base, c + 0x182C) == m.bound_pad)
    {
      Call(ctx, base, sub_8252D3C8, c); // the pad he reserved, freed as Rare frees it
    }
    m.bound_w = m.bound_go = m.bound_pad = m.bound_enemy = 0;
    m.bound_cover = false;
    m.bound_fail_pad = 0; // (Thu 3 Dec)
    m.bound_asked_at = m.bound_gone_at = -1.0f;
  }

  // ---- an order's start and end on one man (his task in hand) ----
  void EndOrder(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task, const char *why, bool replay = true)
  {
    Man &m = g.men[i];
    if (m.order == Order::kNone)
    {
      return;
    }
    BoundAbort(ctx, base, level, i, why); // (Tue 1 Dec)
    // Mon 30 Nov: Rare's ordinary AI given by STORM comes off; the held stage is given back
    EndStormAi(ctx, base, level, i, task, why);
    if (replay)
    {
      ReplayHeld(ctx, base, level, i, task, why);
    }
    m.cover_pad = 0;
    m.storm_stage = -1;
    m.storm_pad = 0; // (polish2)
    m.storm_moving = m.storm_moved = false;
    m.face_target = 0;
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

  // (night2, pdz_squad_first_giveback_Mon30Nov) a first-squad man our STORM put in Rare's state 16 (Rare's combat AI),
  // still there after our order ended, and not handed over by Rare's own objective 0 (task message 0x15: its bit 21;
  // Rare's state 16 itself only sets bit 22, 82295258).
  bool OursSixteen(const uint8_t *base, int level, uint32_t task, const Man &m)
  {
    return REXCVAR_GET(pdz_squad_first_giveback_Mon30Nov) && task && FirstSquad(base, level, task) && m.handed_by_us &&
           L32(base, task + kTaskState) == 16 && !(L32(base, task + kBriABits) & (1u << 0x15));
  }
  // (night2) STORM by the context (StormContextTick) instead of the earlier STORM
  bool StormContextOn()
  {
    return REXCVAR_GET(pdz_squad_storm_context_Mon30Nov) && REXCVAR_GET(pdz_squad_storm_move_Mon30Nov);
  }
  // (night2, pdz_squad_follow_recall_Mon30Nov) FOLLOW as a radio recall reaches him at any distance: a man one of our
  // orders holds, or a first-squad man our STORM left in Rare's state 16
  bool Recallable(const uint8_t *base, int level, uint32_t task, const Man &m)
  {
    // (Thu 3 Dec) not the Bridge's first squad: Rare gives them no following, so FOLLOW does not reach or list them
    if (task && REXCVAR_GET(pdz_squad_first_no_follow_Thu03Dec) && FollowOff(base, level, task))
    {
      return false;
    }
    return REXCVAR_GET(pdz_squad_follow_recall_Mon30Nov) && task &&
           ((m.order != Order::kNone && Allowed(base, level, task, m)) || OursSixteen(base, level, task, m));
  }
  // ... given back to his squad task: the combat AI's layers marked finished for Rare's scheduler, "state 16 done"
  // cleared, Rare's state 0 (the hold of his home pad).
  void GiveBackFirst(PPCContext &ctx, uint8_t *base, int i, uint32_t task, const char *why)
  {
    Man &m = g.men[i];
    const int n = RemoveStormAi(ctx, base, m.character, task);
    S32(base, task + kBriABits, L32(base, task + kBriABits) & ~0x400000u);
    S32(base, task + kTaskState, 0);
    m.storm_ai = m.storm_moving = m.storm_moved = m.parked = false;
    m.handed_by_us = false;
    m.storm_default = 0;
    REXLOG_INFO("pdz_squad_orders: {}: given back to his squad task ({}): Rare's combat AI off ({} layer(s)), Rare's hold of his home pad "
                "(state 0)",
                ManName(kBridge, i), why, n);
  }
  void GiveOrder(PPCContext &ctx, uint8_t *base, int level, int i, Order order, const char *why)
  {
    Man &m = g.men[i];
    const uint32_t task = TaskOf(base, level, m.character);
    if (!task)
    {
      return;
    }
    if (order == Order::kFollow && FollowOff(base, level, task) && REXCVAR_GET(pdz_squad_first_no_follow_Thu03Dec))
    {
      // (Thu 3 Dec) Rare gives the first squad no following: FOLLOW changes nothing for him (no recall to his home pad)
      REXLOG_INFO("pdz_squad_orders: {} does not take FOLLOW ({}): Rare gives the first squad no following; he keeps {}", ManName(level, i), why,
                  m.order == Order::kNone ? "his own task" : Name(m.order));
      return;
    }
    const bool gave_back = OursSixteen(base, level, task, m);
    if (gave_back)
    {
      GiveBackFirst(ctx, base, i, task, fmt::format("{} given", Name(order)).c_str()); // (night2)
    }
    if (order == Order::kFollow && FollowOff(base, level, task))
    {
      if (gave_back && m.order == Order::kNone)
      {
        return; // (night2) the recall has given him back to his home pad: nothing more to end
      }
      if (REXCVAR_GET(pdz_squad_follow_recall_Mon30Nov) && m.order != Order::kNone)
      {
        // (night2) the recall: his order ends, back to his squad task (his home pad)
        EndOrder(ctx, base, level, i, task, "FOLLOW: recalled to his home pad (the first squad's following is switched off)");
        return;
      }
      REXLOG_INFO("pdz_squad_orders: {} does not take FOLLOW ({}): the first squad's following is switched off", ManName(level, i), why);
      return;
    }
    if (m.order != Order::kNone && m.order != order)
    {
      // (COVER <-> STORM: Rare's held stage stays held; FOLLOW gives it back)
      EndOrder(ctx, base, level, i, task, "a new order", order == Order::kFollow);
    }
    else if (m.order == order && order == Order::kCover)
    {
      m.real_cover = false; // the same COVER again: looked at afresh
    }
    m.order = order;
    m.paused = false;
    m.storm_pick_at = -1e9f;
    const bool bound = order == Order::kStorm && REXCVAR_GET(pdz_squad_storm_bound_Tue01Dec);
    if (bound)
    {
      m.bound_asked_at = m.bound_round = Now(base); // (Tue 1 Dec) STORM's bound: started by MonTick, staggered by his place
    }
    const uint32_t group = GroupOf(base, level, task);
    REXLOG_INFO("pdz_squad_orders: {} takes {} ({}): task {:08X} state {}, Rare's pad group {}, {:.1f} m from Jo{}", ManName(level, i),
                Name(order), why, task, L32(base, task + kTaskState), group, Jo(base) ? Dist(base, m.character, Jo(base)) / 100.0f : -1.0f,
                !Fighting(base, m.character) ? ""
                : bound ? "; he is fighting (Rare's fight task on top): with an enemy near Jo, STORM's bound goes on top of the fight"
                        : "; he is fighting (Rare's fight task on top): it takes hold after the fight");
  }

  void StoryTakes(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task); // (below, after the speech part)
  void MonTick(PPCContext &ctx, uint8_t *base, int level);                          // (at the end of the file)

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
    if (Bit(base, task + kOutBits, 26))
    {
      // Mon 30 Nov: one of the three was killed by a player and Rare turns the squad on Jo (8237A0EC): no orders
      EndOrder(ctx, base, kOutpost, i, task, "Rare turns the squad on Jo");
      return;
    }
    const bool allowed = Allowed(base, kOutpost, task, m);
    if (allowed == m.paused)
    {
      m.paused = !allowed;
      REXLOG_INFO("pdz_squad_orders: {}: {} {} (task state {}, bits {:08X})", ManName(kOutpost, i), Name(m.order),
                  allowed ? "resumes: his companion state is back" : "pauses: a scripted move of Rare's", st, L32(base, task + kOutBits));
      if (!allowed)
      {
        StoryTakes(ctx, base, kOutpost, i, task);
      }
    }
    if (allowed && m.has_held && L32(base, task + 0x88) == 1)
    {
      SD(base, task + 0xD8, double(now)); // research rule 5: his own move-up (8,0x2B,2) is not sent every frame meanwhile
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
        m.saved_arrival = LD(base, task + 0xD8);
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
      // Mon 30 Nov (pdz_squad_cover_seek_Mon30Nov): Rare's pad cover only when he is at his group's pads; away from
      // them (following Jo, or walking) the nearest cover pad instead, so the order shows at once.
      const bool real = group != 0 && (!REXCVAR_GET(pdz_squad_cover_seek_Mon30Nov) || base[task + kOutOnPad] || m.real_cover);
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
          CoverHere(ctx, base, kOutpost, i, task);
          S32(base, task + kTaskState, kOutParked);
          m.parked = true;
          m.park_state = kOutParked;
          m.home_state = 0;
          m.fight_start_seen = LD(base, task + kOutFightStart);
          REXLOG_INFO("pdz_squad_orders: {}: COVER with no pad group of Rare's: {}; his task parked in state {}", ManName(kOutpost, i),
                      CoverHeld(base, m), kOutParked);
        }
      }
      if (m.parked)
      {
        SD(base, task + kOutNearJo, double(now)); // he defends himself while Jo is away
        CoverUpkeep(ctx, base, kOutpost, i, task, true, LD(base, task + kOutFightStart)); // (Thu 3 Dec: shared)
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
    // (a stage message inside the update has set its own group: Rare's handler stamps its arrival time +0xD8. Mon 30
    // Nov, cross job: a stage 0 there (follow Jo, e.g. the door sequence's) was overwritten by the old group before)
    const bool stage_came = REXCVAR_GET(pdz_squad_story_any_order_Mon30Nov) && LD(base, task + 0xD8) != m.saved_arrival;
    if (L32(base, task + kOutGroup) == 0 && !stage_came)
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
  bool FirstSquadMoveUp(PPCContext &ctx, uint8_t *base, int i, uint32_t task); // (polish2, below)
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
      if (!allowed && jon)
      {
        StoryTakes(ctx, base, kBridge, i, task);
      }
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
      CoverHere(ctx, base, kBridge, i, task); // Mon 30 Nov: to the nearest cover pad, then crouched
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
        if (StormContextOn() && m.parked)
        {
          // (night2) the context STORM's move-up holds him at its pad (StormContextTick): not unparked here
          SD(base, task + kBriANearJo, double(now));
          return;
        }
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
          REXLOG_INFO("pdz_squad_orders: Jonathan: COVER, his own state 6 cover not held by Rare just now: {}; his task parked in "
                      "Rare's own parked state 0x11",
                      CoverHeld(base, m));
        }
      }
      if (m.parked)
      {
        SD(base, task + kBriANearJo, double(now)); // he defends himself while Jo is away
        const double fs = LD(base, task + 0x90);
        if (REXCVAR_GET(pdz_squad_cover_keep_pad_Thu03Dec))
        {
          // (Thu 3 Dec) his pad and its pose kept (the pad-less crouch here overrode the standing cover after every fight)
          CoverUpkeep(ctx, base, kBridge, i, task, true, fs);
        }
        else if (fs != m.fight_start_seen)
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
      if (m.parked)
      {
        // (Thu 3 Dec) held by us at a low cover pad, or crouched with no pad near: the shared upkeep
        if (!m.real_cover)
        {
          m.real_cover = true;
          REXLOG_INFO("pdz_squad_orders: {}: COVER again: {}", ManName(kBridge, i), CoverHeld(base, m));
        }
        SD(base, task + kBriANearJo, double(now));
        CoverUpkeep(ctx, base, kBridge, i, task, true, LD(base, task + 0x90));
        return;
      }
      if (!m.real_cover)
      {
        m.real_cover = true;
        const uint32_t home = L32(base, task + kBriAHome);
        if (REXCVAR_GET(pdz_squad_first_cover_near_Thu03Dec) && Ok(base, home, 0x60) && PadDist(base, home, c) > 300.0f)
        {
          // (Thu 3 Dec) away from his home pad (STORM moved him): not back to it (up to 13 m backwards) but the nearest
          // free cover pad near where he is, forward of or level with him: towards the enemy he knows of, else along
          // Jo's view. Tall cover first (Rare's hold plays the standing wall cover). That pad becomes his home pad
          // (+0x9C): Rare's own resume (82294458) walks a first-squad man to +0x9C after every sub-task, and Rare's
          // state 0 holds it with the wall cover and its fight rules.
          float fx = 0.0f, fz = 0.0f;
          bool dir = false;
          const uint32_t enemy = L32(base, c + kTarget);
          if (Ok(base, enemy, 0x100) && Alive(base, enemy))
          {
            fx = LF(base, enemy + kPosition) - LF(base, c + kPosition), fz = LF(base, enemy + kPosition + 8) - LF(base, c + kPosition + 8);
          }
          else if (const uint32_t jo = Jo(base))
          {
            const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f;
            fx = std::sin(yaw), fz = std::cos(yaw);
          }
          const float fl = std::sqrt(fx * fx + fz * fz);
          if (fl > 0.01f)
          {
            fx /= fl, fz /= fl, dir = true;
          }
          const char *how = "forward of or level with him, tall cover";
          uint32_t pad = CoverPadNear(base, i, dir, fx, fz, 0, 1500.0f, true);
          if (!pad)
          {
            pad = CoverPadNear(base, i, dir, fx, fz, 0, 1500.0f, false);
            how = "forward of or level with him (no tall cover there)";
          }
          if (!pad)
          {
            pad = CoverPadNear(base, i, false, 0.0f, 0.0f, 0, 1500.0f, false);
            how = "none forward of or level with him: the nearest in any direction";
          }
          if (!m.home_orig)
          {
            m.home_orig = home;
          }
          const uint32_t pflags = pad ? L32(base, pad + 0x34) : 0;
          const bool tall = pad && (pflags & 0x4) && !(pflags & 0x8);
          pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
          if (tall && QueueGoToPad(ctx, base, task, pad))
          {
            S32(base, task + kBriAHome, pad);
            m.cover_pad = pad;
            const char *faces = REXCVAR_GET(pdz_squad_cover_face_Mon30Nov) ? QueueFaceOut(ctx, base, i, task, pad) : nullptr;
            REXLOG_INFO("pdz_squad_orders: {}: COVER: {:.1f} m from his home pad {:08X}: not back to it; Rare's cover pad {:08X} (number {}, "
                        "flags {:08X}, {}; {}) {:.1f} m from him is his home pad now: Rare's walk, facing {}, then Rare's own hold "
                        "with its wall cover (his state {})",
                        ManName(kBridge, i), PadDist(base, home, c) / 100.0f, home, pad, L16(base, pad + 0x40), pflags, PadHeight(base, pad), how,
                        PadDist(base, pad, c) / 100.0f, faces ? faces : "as he is", L32(base, task + kTaskState));
            return;
          }
          // a low pad, or none: held by us (Rare's hold would play the standing wall cover there), crouched; the pad he
          // stands at is his home pad, so Rare's resume does not walk him back
          const uint32_t here = L32(base, c + 0xB4);
          m.cover_pad = 0;
          if (pad && QueueGoToPad(ctx, base, task, pad))
          {
            m.cover_pad = pad;
            S32(base, task + kBriAHome, pad);
          }
          else if (Ok(base, here, 0x60))
          {
            S32(base, task + kBriAHome, here);
          }
          if (REXCVAR_GET(pdz_squad_cover_face_Mon30Nov))
          {
            QueueFaceOut(ctx, base, i, task, m.cover_pad);
          }
          m.cover_pose = QueueCoverPose(ctx, base, task, c, m.cover_pad, true);
          m.cover_check_at = now + 4.0f;
          m.cover_checks = 0;
          m.cover_retries = 0;
          m.cover_retry_at = now + 4.0f;
          S32(base, task + kTaskState, kBriParkedA);
          m.parked = true;
          m.park_state = kBriParkedA;
          m.home_state = 0;
          m.fight_start_seen = LD(base, task + 0x90);
          REXLOG_INFO("pdz_squad_orders: {}: COVER: {:.1f} m from his home pad {:08X}: not back to it ({}); {}; his task parked in Rare's "
                      "parked state 0x11",
                      ManName(kBridge, i), PadDist(base, home, c) / 100.0f, home, pad ? how : "no free cover pad of Rare's within 15 m",
                      CoverHeld(base, m));
          return;
        }
        REXLOG_INFO("pdz_squad_orders: {}: COVER = Rare's own hold of his home pad with its wall cover (his state {})", ManName(kBridge, i),
                    L32(base, task + kTaskState));
        // (polish2, pdz_squad_storm_first_move_Mon30Nov) away from his home pad (STORM moved him): Rare's walk back to it,
        // facing out
        if (REXCVAR_GET(pdz_squad_storm_first_move_Mon30Nov) && Ok(base, home, 0x60) && PadDist(base, home, c) > 300.0f)
        {
          pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
          if (QueueGoToPad(ctx, base, task, home))
          {
            const char *faces = REXCVAR_GET(pdz_squad_cover_face_Mon30Nov) ? QueueFaceOut(ctx, base, i, task, home) : nullptr;
            REXLOG_INFO("pdz_squad_orders: {}: COVER: back to his home pad {:08X} ({:.1f} m) with Rare's walk, facing {}", ManName(kBridge, i),
                        home, PadDist(base, home, c) / 100.0f, faces ? faces : "as he is");
          }
        }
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
      if (StormContextOn())
      {
        // (night2) StormContextTick moves him up (on the enemy near Jo, or Rare's next stage) and hands him to Rare's
        // combat AI there; here only "near Jo" kept fresh
        SD(base, task + kBriANearJo, double(now));
        return;
      }
      if (REXCVAR_GET(pdz_squad_storm_move_Mon30Nov) && !m.storm_ai && REXCVAR_GET(pdz_squad_storm_first_move_Mon30Nov))
      {
        // (polish2) first the move up together, then Rare's hand-over below
        if (!m.storm_moving && !m.storm_moved)
        {
          if (FirstSquadMoveUp(ctx, base, i, task))
          {
            m.storm_moving = true;
            m.storm_move_at = now;
            return;
          }
          m.storm_moved = true; // (nowhere to move to: Rare's combat AI at once)
        }
        if (m.storm_moving)
        {
          SD(base, task + kBriANearJo, double(now));
          const bool there = m.storm_pad && PadDist(base, m.storm_pad, c) < 150.0f;
          if (!there && now - m.storm_move_at < 10.0f)
          {
            return;
          }
          m.storm_moving = false;
          m.storm_moved = true;
          pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
          m.parked = false;
          REXLOG_INFO("pdz_squad_orders: {}: STORM: {}: Rare's combat AI takes him from here", ManName(kBridge, i),
                      there ? "moved up to his pad" : "10 s on the way");
        }
      }
      if (REXCVAR_GET(pdz_squad_storm_move_Mon30Nov) && !m.storm_ai)
      {
        // Mon 30 Nov: Rare's own hand-over at objective 0 (message 0x15 -> state 16, 82295258): his ordinary AI (DEFAULT
        // and SEARCH) on top of this task; he leaves his home pad and hunts with Rare's own movement and aim. COVER
        // takes it off again (EndStormAi).
        S32(base, task + kBriABits, L32(base, task + kBriABits) & ~0x400000u);
        S32(base, task + kTaskState, 16);
        m.storm_ai = true;
        m.handed_by_us = true; // (night2, pdz_squad_first_giveback_Mon30Nov)
        m.storm_default = 0;
        REXLOG_INFO("pdz_squad_orders: {}: STORM = Rare's own hand-over to his ordinary AI (state 16: DEFAULT + SEARCH), as at objective 0: "
                    "he leaves his home pad and hunts",
                    ManName(kBridge, i));
        return;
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
      // Mon 30 Nov: Rare's pad cover only at his group's pads; away from them the nearest cover pad (as on Outpost)
      const bool real = group != 0 && (!REXCVAR_GET(pdz_squad_cover_seek_Mon30Nov) || base[task + kBriBOnPad] || m.real_cover);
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
          CoverHere(ctx, base, kBridge, i, task); // Mon 30 Nov
          S32(base, task + kTaskState, 1); // any state but 0 skips all but Rare's fight (82297808)
          m.parked = true;
          m.park_state = 1;
          m.home_state = 0;
          REXLOG_INFO("pdz_squad_orders: {}: COVER with no pad group of Rare's: {}; his task held (state 1)", ManName(kBridge, i),
                      CoverHeld(base, m));
        }
      }
      if (m.parked && REXCVAR_GET(pdz_squad_cover_keep_pad_Thu03Dec))
      {
        CoverUpkeep(ctx, base, kBridge, i, task, false, 0.0); // (Thu 3 Dec) this class keeps no fight-start stamp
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

  // ---- Mon 30 Nov: story steps win (pdz_squad_story_release_Mon30Nov) ----
  // Jonathan says Rare's JON_ADVANCE_TEAM (voice event 89) when the story takes him from an order (once in 20 s).
  void SayAdvance(PPCContext &ctx, uint8_t *base, int level, const char *why)
  {
    const float now = Now(base);
    const uint32_t c = g.men[0].character;
    if (!REXCVAR_GET(pdz_squad_story_release_Mon30Nov) || !Alive(base, c) || now - g.advance_said_at < 20.0f)
    {
      return;
    }
    g.advance_said_at = now;
    SayEvent(ctx, base, c, kEvAdvance, 0.3);
    REXLOG_INFO("pdz_squad_orders: {}: the story takes Jonathan ({}): he says Rare's ADVANCE_TEAM (voice event 89)", LevelName(level), why);
  }
  // A story step takes a man under an order (his companion state ended): Rare's held stage back to him, Jonathan's
  // line, and on Outpost's palace door sequence Rare's unseen catch-up move to the door buttons when he is far away.
  void StoryTakes(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task)
  {
    Man &m = g.men[i];
    if (m.order == Order::kNone)
    {
      return;
    }
    ReplayHeld(ctx, base, level, i, task, "a story step takes him");
    EndStormAi(ctx, base, level, i, task, "a story step takes him");
    if (i == 0)
    {
      SayAdvance(ctx, base, level, "a scripted move of Rare's");
    }
    const uint32_t jo = Jo(base);
    if (level == kOutpost && REXCVAR_GET(pdz_squad_story_release_Mon30Nov) && jo && Bit(base, task + kOutBits, 0) &&
        !Bit(base, task + kOutBits, 10) && Dist(base, m.character, jo) > 3000.0f)
    {
      // the door sequence (task message 0): Rare's two button pads by door 4 (0x282, 0x276)
      const uint32_t pad = PadNumber(ctx, base, g.teleports % 2 == 0 ? 0x282 : 0x276);
      // (Rare's own teleports test only where the man is now: 82153C00 on his current pad)
      if (pad && !SeenMan(ctx, base, m.character))
      {
        TeleportToPad(ctx, base, m.character, pad);
        ++g.teleports;
        REXLOG_INFO("pdz_squad_orders: Outpost: {} was {:.0f} m away and out of every player's view: Rare's catch-up move to the palace door "
                    "button pad {:X} (as Trinity Escape's teleports)",
                    ManName(level, i), Dist(base, m.character, jo) / 100.0f, L16(base, pad + 0x40));
      }
    }
  }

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
    // Mon 30 Nov: blanket orders: every man of the squad present within the range of the man aimed at takes it; one
    // answers (Jonathan if he is among them, else the man aimed at). No relay bark.
    const float reach = float(REXCVAR_GET(pdz_squad_blanket_m_Mon30Nov)) * 100.0f;
    g.blanket = reach > 0.0f;
    g.members = 0;
    if (g.blanket)
    {
      g.relay = false;
      std::string who;
      // (the cross: every man within the range of Jo herself)
      const uint32_t from = g.cross_order && jo ? jo : g.men[i].character;
      for (int k = 0; k < g.count; ++k)
      {
        const Man &o = g.men[k];
        const uint32_t task = Alive(base, o.character) ? TaskOf(base, level, o.character) : 0;
        // (evening: a cross order goes only to men who have joined Jo and are on her floor)
        const bool cross_ok = !g.cross_order || !REXCVAR_GET(pdz_squad_cross_joined_Mon30Nov) ||
                              (o.joined && std::fabs(LF(base, o.character + kPosition + 4) - LF(base, jo + kPosition + 4)) <= 400.0f);
        // (night2) FOLLOW = a radio recall: every man our orders hold, at any distance; COVER / FOLLOW also reach a
        // first-squad man our STORM left in Rare's state 16 (he is given back to his squad task)
        const bool recall = order == Order::kFollow && Recallable(base, level, task, o);
        const bool ours16 = task && order != Order::kStorm && OursSixteen(base, level, task, o);
        if (task &&
            (recall || (cross_ok && (k == i || Dist(base, o.character, from) <= reach) && (Allowed(base, level, task, o) || ours16) &&
                        !(order == Order::kFollow && FollowOff(base, level, task)))))
        {
          g.members |= 1u << k;
          const float dk = jo ? Dist(base, o.character, jo) : 0.0f;
          who += fmt::format("{}{}{}", who.empty() ? "" : ", ", ManName(level, k),
                             recall && dk > reach ? fmt::format(" (radio recall, {:.0f} m)", dk / 100.0f) : std::string());
        }
      }
      if (g.members && !((g.members >> i) & 1u))
      {
        // (night2) the man aimed at is not among them (a recall from the cross): one of them answers
        for (int k = 0; k < g.count; ++k)
        {
          if ((g.members >> k) & 1u)
          {
            i = k;
            break;
          }
        }
      }
      g.seq_man = (g.members & 1u) ? 0 : i; // the one who answers
      REXLOG_INFO("pdz_squad_orders: blanket {} ({:.0f} m from {}): {} take it; {} answers", Name(order), reach / 100.0f,
                  from == jo ? "Jo" : ManName(level, i), who.empty() ? std::string("nobody") : who, ManName(level, g.seq_man));
    }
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
      if (g.blanket)
      {
        for (int k = 0; k < g.count; ++k)
        {
          if ((g.members >> k) & 1u)
          {
            GiveOrder(ctx, base, level, k, g.seq_order, k == g.seq_man ? "Jo's order (blanket, he answers)" : "Jo's order (blanket)");
          }
        }
        SayEvent(ctx, base, m.character, kEvAffirmative);
        REXLOG_INFO("pdz_squad_orders: {} answers for the squad: Rare's voice event 90 (AFFIRMATIVE) asked", ManName(level, g.seq_man));
        next(2);
        return;
      }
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

  // ---- Mon 30 Nov (cross job): the squad command cross (pdz_squad_cross_Mon30Nov, squad_cross_Mon30Nov.h) ----
  // Shown while squad men are within the blanket range of Jo on Outpost and the Bridge (Escape has its own switch, off
  // by your setting); greyed while Rare's script has all of them; the order most of them have lit. A D-pad hold is an
  // order to every orderable man in range (blanket orders as before: one answer, Jo's line, sticky, story wins).
  void CrossTick(PPCContext &ctx, uint8_t *base, int level)
  {
    const uint32_t jo = Jo(base);
    const char *no = !pdz::squad::LevelOn(level)               ? "the switch is off"
                     : level == kEscape                       ? "Trinity Escape"
                     : !jo                                    ? "no player"
                     : lab_stealth::CounterOpGameNow()        ? "a Counter-Op game"
                     : CutscenePlaying(base)                  ? "a cutscene"
                     : ConversationCount(base) != 0           ? "a conversation"
                     : pdz::squadcross::SplitScreen(base)     ? "split screen (no room)"
                     : L32(base, jo + 0xC) != 2               ? "not a human player"
                                                              : nullptr;
    const float reach = float(REXCVAR_GET(pdz_squad_blanket_m_Mon30Nov)) * 100.0f;
    int in_range = 0, orderable = 0, best = -1;
    int votes[4] = {};
    float best_d = 1e30f;
    const bool joined_rule = REXCVAR_GET(pdz_squad_cross_joined_Mon30Nov);
    for (int i = 0; !no && i < g.count; ++i)
    {
      Man &m = g.men[i];
      const uint32_t task = Alive(base, m.character) ? TaskOf(base, level, m.character) : 0;
      const float d = task ? Dist(base, m.character, jo) : 1e30f;
      // (evening) on Jo's floor: within 4 m up or down
      const bool floor = task && std::fabs(LF(base, m.character + kPosition + 4) - LF(base, jo + kPosition + 4)) <= 400.0f;
      if (!task || d > reach || (joined_rule && !floor))
      {
        continue;
      }
      const bool allowed = Allowed(base, level, task, m);
      if (allowed && !m.joined)
      {
        m.joined = true; // free and near Jo: he has joined her
        REXLOG_INFO("pdz_squad_cross: {} has joined Jo ({:.1f} m, on her floor): he counts for the cross from now on", ManName(level, i), d / 100.0f);
      }
      if (joined_rule && !m.joined)
      {
        continue; // (captive, or not met yet)
      }
      ++in_range;
      ++votes[int(m.order)];
      if (allowed)
      {
        ++orderable;
        const float rank = i == 0 ? -1.0f : d; // (Jonathan answers when he is among them)
        if (rank < best_d)
        {
          best_d = rank, best = i;
        }
      }
    }
    // (night2, pdz_squad_follow_recall_Mon30Nov) nobody in range, but our orders hold a man somewhere on the level: the
    // cross stays up for FOLLOW (the radio recall) only
    bool recall_only = false;
    if (!no && in_range == 0 && REXCVAR_GET(pdz_squad_follow_recall_Mon30Nov))
    {
      for (int i = 0; i < g.count; ++i)
      {
        const Man &m = g.men[i];
        const uint32_t task = Alive(base, m.character) ? TaskOf(base, level, m.character) : 0;
        if (task && Recallable(base, level, task, m))
        {
          const float rank = i == 0 ? -1.0f : Dist(base, m.character, jo);
          if (rank < best_d)
          {
            best_d = rank, best = i;
          }
          ++in_range, ++orderable, ++votes[int(m.order)];
          recall_only = true;
        }
      }
    }
    if (!no && in_range == 0)
    {
      no = joined_rule ? "no squad man who has joined Jo within the blanket range on her floor" : "no squad man within the blanket range";
    }
    if (recall_only != g.cross_recall_only)
    {
      g.cross_recall_only = recall_only;
      if (recall_only)
      {
        REXLOG_INFO("pdz_squad_cross: nobody in range, but our orders hold {} man/men elsewhere on the level: up for FOLLOW (the radio recall) only",
                    in_range);
      }
    }
    const int order = pdz::squadcross::TakeOrder(); // (taken every frame: a hold made while orders were taken)
    if (no)
    {
      if (g.cross_shown)
      {
        pdz::squadcross::Hide(ctx, base, jo);
        REXLOG_INFO("pdz_squad_cross: hidden ({})", no);
      }
      g.cross_shown = false;
      g.cross_why = no;
      pdz::squadcross::SetAccepting(false);
      return;
    }
    const bool grey = orderable == 0;
    const bool busy = g.phase != 0 || pdz::tauntx::Busy();
    pdz::squadcross::Look look;
    look.left = kIdCover, look.up = kIdFollow, look.right = kIdStorm;
    look.grey = grey;
    // the order most of the men in range have (an order being given: that one)
    const Order lit = g.phase ? g.seq_order
                      : votes[int(Order::kCover)] + votes[int(Order::kFollow)] + votes[int(Order::kStorm)] == 0 ? Order::kNone
                      : votes[int(Order::kCover)] >= votes[int(Order::kFollow)] && votes[int(Order::kCover)] >= votes[int(Order::kStorm)] ? Order::kCover
                      : votes[int(Order::kFollow)] >= votes[int(Order::kStorm)] ? Order::kFollow
                                                                                : Order::kStorm;
    look.lit = lit == Order::kCover ? 0 : lit == Order::kFollow ? 1 : lit == Order::kStorm ? 2 : -1;
    // (evening, pdz_squad_cross_steady_Mon30Nov: a held direction lights nothing until the order is given; a tap never)
    float frac = 0.0f;
    look.holding = pdz::squadcross::Steady() ? -1 : pdz::squadcross::Holding(frac);
    const char *why = "";
    // (night2, pdz_squad_cross_text_aside_Mon30Nov) Rare's text on screen: the ring fades out (Rare's own close) and
    // comes back when the text has gone; a hold still gives the order meanwhile
    const char *text = pdz::squadcross::TextAsideOn() ? pdz::squadcross::RareTextUp(base, jo) : nullptr;
    if ((text != nullptr) != g.cross_aside)
    {
      g.cross_aside = text != nullptr;
      REXLOG_INFO("pdz_squad_cross: {}{}", text ? "steps aside (fades out): Rare's text on screen: " : "back: Rare's text has gone", text ? text : "");
    }
    bool up = false;
    if (text)
    {
      pdz::squadcross::Hide(ctx, base, jo);
      why = text;
    }
    else
    {
      up = pdz::squadcross::Draw(ctx, base, jo, look, why);
      if (up != g.cross_shown || (up && grey != g.cross_grey))
      {
        REXLOG_INFO("pdz_squad_cross: {} ({} man/men in {:.0f} m, {} orderable{})", up ? (grey ? "shown, greyed: Rare's script has them" : "shown") : "not up",
                    in_range, reach / 100.0f, orderable, up ? "" : fmt::format("; {}", why));
      }
    }
    g.cross_shown = up;
    g.cross_grey = grey;
    g.cross_why = up ? "" : why;
    const bool usable = up || text;
    pdz::squadcross::SetAccepting(usable && !grey && !busy);
    if (order < 0 || !usable || grey || busy || best < 0)
    {
      return;
    }
    const Order o = order == 0 ? Order::kCover : order == 1 ? Order::kFollow : Order::kStorm;
    int target = best;
    if (recall_only && o != Order::kFollow)
    {
      REXLOG_INFO("pdz_squad_cross: {} held, but nobody is in range: only FOLLOW (the radio recall) reaches the men our orders hold", Name(o));
      return;
    }
    if (o == Order::kFollow && Recallable(base, level, TaskOf(base, level, g.men[target].character), g.men[target]))
    {
      // (night2) the recall reaches him whatever the first squad's following switch says
    }
    else if (o == Order::kFollow && FollowOff(base, level, TaskOf(base, level, g.men[target].character)))
    {
      target = -1; // (the Bridge's first squad with following switched off: another man answers)
      for (int i = 0; i < g.count && target < 0; ++i)
      {
        const Man &m = g.men[i];
        const uint32_t task = Alive(base, m.character) ? TaskOf(base, level, m.character) : 0;
        if (task && Dist(base, m.character, jo) <= reach && Allowed(base, level, task, m) && !FollowOff(base, level, task))
        {
          target = i;
        }
      }
      if (target < 0)
      {
        REXLOG_INFO("pdz_squad_cross: FOLLOW held, but no man in range can follow (the Bridge's first squad's following is off)");
        return;
      }
    }
    g.cross_order = true;
    StartExchange(ctx, base, level, target, o, o == Order::kCover ? "hold LEFT (the cross)" : o == Order::kFollow ? "hold UP (the cross)" : "hold RIGHT (the cross)");
    g.cross_order = false;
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
      if (fighting != m.fighting && !m.bound_w) // (Tue 1 Dec: not while STORM's bound layer is on top of the fight)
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
    if (pdz::squadcross::On())
    {
      // Mon 30 Nov (cross job): the command cross replaces the green-crosshair prompt (squads only)
      if (g.shown)
      {
        Hide(ctx, base, "the squad command cross is on");
      }
      CrossTick(ctx, base, level);
    }
    else
    {
      if (g.cross_shown && Jo(base))
      {
        pdz::squadcross::Hide(ctx, base, Jo(base));
        g.cross_shown = false;
      }
      pdz::squadcross::SetAccepting(false);
      PromptTick(ctx, base, level);
    }
    if (LevelOn(level))
    {
      MonTick(ctx, base, level); // Mon 30 Nov: STORM's moves, story steps, the tutorial
    }
  }

  void TaskBefore(PPCContext &ctx, uint8_t *base, int level, uint32_t task)
  {
    g.in_task = true; // (until TaskAfter: the hooks always call both)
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
    g.in_task = false;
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

// ---- Mon 30 Nov: the squad job's per-frame part ----
REXCVAR_DEFINE_BOOL(pdz_squad_tutorial_Mon30Nov, false, "Gameplay",
                    "Squad orders (Mon 30 Nov): the first time a squad man's crosshair goes green (once per profile: the file "
                    "squad_tutorial_Mon30Nov.txt in the user data folder), Rare's own tutorial pop-up (its text box and the "
                    "blue gamepad picture with the D-pad lit, as on Datacore) says how orders work, with the keyboard keys "
                    "when the keyboard / mouse was used last")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_squad_tutorial_again_Mon30Nov, false, "Testing",
                    "TESTING TOOL (Mon 30 Nov): the squad orders tutorial shows again even when this profile has seen it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_squad_tutorial_always_Tue01Dec, false, "Testing",
                    "TESTING TOOL (Tue 1 Dec): the command cross's tutorial shows every time the cross first becomes usable "
                    "in a level, whether or not this profile has seen it. The profile's seen mark is neither read nor "
                    "written (nor cleared) while this is on")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_squad_tutorial_mark_Mon30Nov, false, "Testing",
                    "TESTING TOOL (Mon 30 Nov night): an F12 mark (the game frame's picture) 1 s after the cross's "
                    "tutorial is shown")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(int32_t, pdz_test_mark); // native_present.cpp

REX_EXTERN(sub_822F6DA0); // Rare's tutorial pop-up (character, &{u32 text id, wchar* hint scene})

namespace
{
  // Stage centres (the mean of each stage's pad set volumes; research Mon 30 Nov, tables\*_stages_Mon30Nov.md).
  struct StageAt
  {
    int n;
    float x, y, z;
  };
  constexpr StageAt kOutStages[] = {
      {2, 4269.f, 556.f, -5379.f},   {3, 7283.f, 558.f, -3462.f},   {4, 4017.f, 76.f, -8511.f},    {5, 5623.f, 76.f, -8588.f},
      {8, -4807.f, 243.f, 543.f},    {9, -5554.f, 954.f, 290.f},    {10, -6183.f, 238.f, 603.f},   {11, -8745.f, 583.f, 2387.f},
      {12, -7951.f, 571.f, 4132.f},  {13, -4730.f, 583.f, 3762.f},  {14, -4116.f, 933.f, 5826.f},  {15, -7631.f, 655.f, 5731.f},
      {16, -4302.f, 928.f, 7254.f},  {17, -7447.f, 952.f, 7283.f},  {18, -6372.f, 924.f, 7778.f},  {19, -6003.f, 1274.f, 11080.f},
      {20, -5088.f, 1281.f, 11985.f}, {21, -1864.f, 932.f, 8982.f}, {22, -1563.f, 1291.f, 10574.f}, {23, -2324.f, 1290.f, 10482.f},
      {24, -4991.f, 1275.f, 13187.f}, {25, -3848.f, 1272.f, 13394.f}, {26, -2720.f, 1275.f, 13093.f}, {27, -1189.f, 1269.f, 13413.f},
      {28, 79.f, 1289.f, 13405.f},   {29, 2157.f, 1540.f, 12636.f}, {30, 2633.f, 1574.f, 11685.f}, {31, 2471.f, 1603.f, 10980.f},
      {32, 673.f, 1919.f, 8135.f},   {33, 82.f, 2210.f, 8379.f},    {34, -3768.f, 1581.f, 12254.f}, {35, -2775.f, 1589.f, 12094.f},
      {36, -1639.f, 1934.f, 11995.f}, {37, -1302.f, 1927.f, 14466.f}, {38, 6676.f, 556.f, -3436.f}, {39, 7183.f, 556.f, -5346.f},
      {40, 7399.f, 78.f, -8557.f},   {41, 6029.f, -253.f, -7354.f}};
  constexpr StageAt kBriStages[] = {{1, 5363.f, 1807.f, 12933.f}, {2, 6769.f, 1804.f, 13030.f}, {3, 7599.f, 1804.f, 12984.f},
                                    {4, 8591.f, 1849.f, 13013.f}, {5, 10090.f, 1804.f, 13035.f}, {6, 11649.f, 1808.f, 12959.f}};

  // (polish2, pdz_squad_storm_advance_Mon30Nov) Outpost's stages with pad sets but no plane of their own (research
  // table: stage 6 = the bridge into the village, 7 = the village entrance; centres of their pad sets 16-18 / 19-21).
  constexpr StageAt kOutStagesMore[] = {{6, 3667.f, -336.f, -1034.f}, {7, -2997.f, 242.f, 376.f}};

  // (polish2) STORM with no stage of Rare's near: Rare's pad nearest the point 12.5 m ahead along Jo's view (at most
  // 2.5 m from it, about Jo's height, 10-15 m from her), reached over open links from his own pad; Rare's go-to-pad
  // walk there, facing out (pdz_squad_cover_face_Mon30Nov's turn), crouched, held in our parked state.
  uint32_t PadNearPoint(const uint8_t *base, uint32_t c, float tx, float ty, float tz, float jx, float jz, float min_jo = 1000.0f,
                        float max_jo = 1500.0f, float reach = 3000.0f)
  {
    const uint32_t from = L32(base, c + 0xB4);
    if (!Ok(base, from, 0x40))
    {
      return 0;
    }
    uint32_t seen[700];
    int depth[700];
    int n = 0;
    seen[n] = from;
    depth[n++] = 0;
    uint32_t best = 0;
    float best_d = 250.0f;
    for (int k = 0; k < n; ++k)
    {
      const uint32_t pad = seen[k];
      const float px = LF(base, pad + 0x10), py = LF(base, pad + 0x14), pz = LF(base, pad + 0x18);
      const float d = std::sqrt((px - tx) * (px - tx) + (pz - tz) * (pz - tz));
      const float from_jo = std::sqrt((px - jx) * (px - jx) + (pz - jz) * (pz - jz));
      if (d < best_d && std::fabs(py - ty) < 250.0f && from_jo >= min_jo && from_jo <= max_jo && !(L32(base, pad + 0x34) & 0x90))
      {
        best = pad, best_d = d;
      }
      if (depth[k] >= 16)
      {
        continue;
      }
      uint32_t link = L32(base, pad + 8);
      for (int q = 0; Ok(base, link, 16) && q < 32 && n < 700; ++q, link = L32(base, link + 4))
      {
        const uint32_t to = L32(base, link);
        if (base[link + 14] != 0 || base[link + 15] == 0 || !Ok(base, to, 0x40) || PadDist(base, to, c) > reach)
        {
          continue;
        }
        bool dup = false;
        for (int z = 0; z < n && !dup; ++z)
        {
          dup = seen[z] == to;
        }
        if (!dup)
        {
          seen[n] = to;
          depth[n++] = depth[k] + 1;
        }
      }
    }
    return best;
  }
  void StormAdvance(PPCContext &ctx, uint8_t *base, int i, uint32_t task, float fx, float fz)
  {
    Man &m = g.men[i];
    const uint32_t jo = Jo(base), c = m.character;
    if (!jo || !Ok(base, c, 0x3300))
    {
      return;
    }
    const float jx = LF(base, jo + kPosition), jy = LF(base, jo + kPosition + 4), jz = LF(base, jo + kPosition + 8);
    // the three men spread across the view: 0 on the line, 1 left, 2 right (2 m)
    const float side = i == 1 ? -200.0f : i == 2 ? 200.0f : 0.0f;
    const float tx = jx + 1250.0f * fx + side * fz, tz = jz + 1250.0f * fz - side * fx;
    const uint32_t pad = PadNearPoint(base, c, tx, jy, tz, jx, jz);
    if (!pad)
    {
      return;
    }
    const auto flat = [&](uint32_t a, uint32_t b) {
      const float dx = LF(base, a + 0x10) - LF(base, b + 0x10), dz = LF(base, a + 0x18) - LF(base, b + 0x18);
      return std::sqrt(dx * dx + dz * dz);
    };
    if (m.storm_pad && flat(pad, m.storm_pad) < 600.0f)
    {
      return; // (already going to / holding about there)
    }
    for (int j = 0; j < g.count; ++j)
    {
      if (j != i && g.men[j].storm_pad == pad)
      {
        return; // (another man has it: again on the next pick)
      }
    }
    pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
    EndFollowTask(ctx, base, task);
    if (!QueueGoToPad(ctx, base, task, pad))
    {
      return;
    }
    const char *faces = REXCVAR_GET(pdz_squad_cover_face_Mon30Nov) ? QueueFaceOut(ctx, base, i, task, pad) : nullptr;
    QueueCoverPose(ctx, base, task, c, pad, false);
    if (!m.parked)
    {
      m.home_state = 0;
      m.fight_start_seen = LD(base, task + kOutFightStart);
    }
    S32(base, task + kTaskState, kOutParked);
    m.parked = true;
    m.park_state = kOutParked;
    m.storm_pad = pad;
    const float dx = LF(base, pad + 0x10) - jx, dz = LF(base, pad + 0x18) - jz;
    REXLOG_INFO("pdz_squad_orders: {}: STORM: no stage of Rare's ahead of Jo: he advances to Rare's pad {:08X} (number {}) {:.1f} m "
                "ahead of her along her view and holds there, facing {}",
                ManName(kOutpost, i), pad, L16(base, pad + 0x40), std::sqrt(dx * dx + dz * dz) / 100.0f, faces ? faces : "as he is");
  }

  // (polish2, pdz_squad_storm_first_move_Mon30Nov) the Bridge's first squad on STORM: a point ahead (the enemy he knows
  // of: up to 12 m towards him, stopping 6 m short; else Rare's next stage up the bridge from Jo's, within 45 m; else
  // 12.5 m along Jo's view), each man his own place in a 3-wide line 2.5 m apart; Rare's pad there, Rare's walk, the
  // facing-out turn, his task held in Rare's parked state meanwhile.
  bool FirstSquadMoveUp(PPCContext &ctx, uint8_t *base, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const uint32_t jo = Jo(base), c = m.character;
    if (!jo || !Ok(base, c, 0x3300))
    {
      return false;
    }
    const float cx = LF(base, c + kPosition), cy = LF(base, c + kPosition + 4), cz = LF(base, c + kPosition + 8);
    const float jx = LF(base, jo + kPosition), jy = LF(base, jo + kPosition + 4), jz = LF(base, jo + kPosition + 8);
    float px = 0.0f, py = cy, pz = 0.0f;
    const char *why = nullptr;
    const uint32_t enemy = L32(base, c + kTarget);
    if (Ok(base, enemy, 0x100) && Alive(base, enemy))
    {
      const float ex = LF(base, enemy + kPosition), ez = LF(base, enemy + kPosition + 8);
      const float dx = ex - cx, dz = ez - cz, d = std::sqrt(dx * dx + dz * dz);
      const float step = std::min(1200.0f, d - 600.0f);
      if (step >= 300.0f)
      {
        px = cx + dx / d * step, pz = cz + dz / d * step;
        why = "towards the enemy he knows of";
      }
    }
    if (!why)
    {
      const StageAt *at = nullptr, *next = nullptr;
      float at_d = 1e9f;
      for (const StageAt &s : kBriStages)
      {
        const float d = std::sqrt((s.x - jx) * (s.x - jx) + (s.z - jz) * (s.z - jz));
        if (std::fabs(s.y - jy) <= 800.0f && d < at_d && d < 6000.0f)
        {
          at = &s, at_d = d;
        }
      }
      for (const StageAt &s : kBriStages)
      {
        if (at && s.n == at->n + 1 && std::sqrt((s.x - jx) * (s.x - jx) + (s.z - jz) * (s.z - jz)) <= 4500.0f)
        {
          next = &s;
        }
      }
      if (next)
      {
        px = next->x, py = next->y, pz = next->z;
        why = "Rare's next stage up the bridge";
      }
    }
    if (!why)
    {
      const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f;
      px = jx + 1250.0f * std::sin(yaw), py = jy, pz = jz + 1250.0f * std::cos(yaw);
      why = "12.5 m along Jo's view";
    }
    // his place in the line: across the move (from where Jo stands), 3 wide, 2.5 m apart
    int rank = 0;
    for (int j = 0; j < i; ++j)
    {
      rank += g.men[j].order == Order::kStorm && g.men[j].character && FirstSquad(base, kBridge, TaskOf(base, kBridge, g.men[j].character)) ? 1 : 0;
    }
    float ux = px - jx, uz = pz - jz;
    const float ul = std::sqrt(ux * ux + uz * uz);
    ux = ul > 1.0f ? ux / ul : 0.0f, uz = ul > 1.0f ? uz / ul : 1.0f;
    const float side = float(rank % 3 - 1) * 250.0f, back = float(rank / 3) * 250.0f;
    const float tx = px + side * uz - back * ux, tz = pz - side * ux - back * uz;
    const uint32_t pad = PadNearPoint(base, c, tx, py, tz, jx, jz, 0.0f, 1e9f, 5000.0f);
    if (!pad || PadDist(base, pad, c) < 200.0f)
    {
      return false;
    }
    pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
    if (!QueueGoToPad(ctx, base, task, pad))
    {
      return false;
    }
    const char *faces = REXCVAR_GET(pdz_squad_cover_face_Mon30Nov) ? QueueFaceOut(ctx, base, i, task, pad) : nullptr;
    S32(base, task + kTaskState, kBriParkedA);
    m.parked = true;
    m.park_state = kBriParkedA;
    m.home_state = 0;
    m.storm_pad = pad;
    REXLOG_INFO("pdz_squad_orders: {}: STORM: first he moves up ({}) to Rare's pad {:08X} {:.1f} m away with Rare's walk, facing {}; "
                "then Rare's combat AI",
                ManName(kBridge, i), why, pad, PadDist(base, pad, c) / 100.0f, faces ? faces : "as he is");
    return true;
  }
  // STORM out of a fight: Rare's next pad group stage ahead of Jo (6 to 45 m away, within 60 degrees of where she
  // looks, about her height), the nearest such; Rare's own stage message for it through his handler.
  void StormPick(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const uint32_t jo = Jo(base);
    if (!jo)
    {
      return;
    }
    const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f, fx = std::sin(yaw), fz = std::cos(yaw);
    const float jx = LF(base, jo + kPosition), jy = LF(base, jo + kPosition + 4), jz = LF(base, jo + kPosition + 8);
    int current = -1;
    if (level == kOutpost)
    {
      current = int(L32(base, task + 0x88));
    }
    else
    {
      const uint32_t group = L32(base, task + kBriBGroup);
      current = group ? int((group - 1 - base[task + 0x4C]) / 10) : 0;
    }
    const StageAt *list = level == kOutpost ? kOutStages : kBriStages;
    const size_t count = level == kOutpost ? std::size(kOutStages) : std::size(kBriStages);
    const StageAt *best = nullptr;
    float best_d = 4500.0f;
    const auto refused = [&](const StageAt &s) {
      // Rare's own filter (8236F73C): while his area is 6 to 37, stages below 6 and 38 to 41 are ignored
      return level == kOutpost && current >= 6 && current <= 37 && (s.n < 6 || (s.n >= 38 && s.n <= 41));
    };
    // Jo's own stage: the stage centre nearest her (about her height).
    const StageAt *at_jo = nullptr;
    float jo_d = 1e9f;
    for (size_t k = 0; k < count; ++k)
    {
      const StageAt &s = list[k];
      const float dx = s.x - jx, dz = s.z - jz, d = std::sqrt(dx * dx + dz * dz);
      if (std::fabs(s.y - jy) <= 800.0f && d < jo_d)
      {
        at_jo = &s, jo_d = d;
      }
    }
    // The next stage in Rare's route order after Jo's (the planes are numbered along the way), within 45 m of her
    // and about her height; never one behind the man's own stage.
    for (size_t k = 0; at_jo && k < count; ++k)
    {
      const StageAt &s = list[k];
      const float dx = s.x - jx, dz = s.z - jz, d = std::sqrt(dx * dx + dz * dz);
      if (s.n > at_jo->n && s.n >= current && !refused(s) && d <= 4500.0f && std::fabs(s.y - jy) <= 800.0f && (!best || s.n < best->n))
      {
        best = &s, best_d = d;
      }
    }
    const bool advance = REXCVAR_GET(pdz_squad_storm_advance_Mon30Nov) && level == kOutpost;
    const bool gate = REXCVAR_GET(pdz_squad_layer_end_rare_Mon30Nov) && m.layers_gone_ticks < 2; // (catch-up: never in the frame of a layer end)
    if (!best && advance)
    {
      // (polish2) Rare's next stage ahead of Jo's area, further out (70 m), the stages without planes (6, 7) included:
      // e.g. on the bridge into the village (Jo's area stage 6) the village entrance (stage 7)
      const bool following = L32(base, task + kOutGroup) == 0; // (his old stage number doesn't hold him back then)
      const StageAt *jo_at = at_jo;
      for (const StageAt &s : kOutStagesMore)
      {
        const float dx = s.x - jx, dz = s.z - jz, d = std::sqrt(dx * dx + dz * dz);
        if (std::fabs(s.y - jy) <= 800.0f && d < jo_d)
        {
          jo_at = &s, jo_d = d;
        }
      }
      const auto consider = [&](const StageAt &s) {
        const float dx = s.x - jx, dz = s.z - jz, d = std::sqrt(dx * dx + dz * dz);
        if (jo_at && s.n > jo_at->n && (s.n >= current || following) && !refused(s) && d <= 7000.0f && std::fabs(s.y - jy) <= 800.0f &&
            (!best || s.n < best->n))
        {
          best = &s, best_d = d;
        }
      };
      for (size_t k = 0; k < count; ++k)
      {
        consider(list[k]);
      }
      for (const StageAt &s : kOutStagesMore)
      {
        consider(s);
      }
    }
    if (best && (best->n == current || best->n == m.storm_stage))
    {
      return;
    }
    if (!best)
    {
      if (advance && !gate)
      {
        StormAdvance(ctx, base, i, task, fx, fz);
      }
      return;
    }
    const uint8_t param = uint8_t(level == kOutpost ? 3 * best->n - 2 : 10 * best->n - 9);
    if (gate)
    {
      m.storm_pick_at = Now(base) - 3.5f; // (catch-up job: the guard AI's layers are still up; again in half a second)
      return;
    }
    if (m.parked && level == kOutpost && L32(base, task + kTaskState) == kOutParked)
    {
      // (polish2) held at an advance pad: back to Rare's state 0 for Rare's own stage move
      pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
      S32(base, task + kTaskState, 0);
      m.parked = false;
      m.storm_pad = 0;
    }
    if (!SendStage(ctx, base, level, task, uint8_t(100 + best->n), param))
    {
      m.storm_pick_at = Now(base) - 3.5f;
      return;
    }
    m.storm_stage = best->n;
    m.has_held = false; // (ours is newer than any held one)
    m.replay_due = false;
    REXLOG_INFO("pdz_squad_orders: {}: STORM moves up to Rare's stage {} ahead of Jo ({:.0f} m from her; his stage was {})",
                ManName(level, i), best->n, best_d / 100.0f, current);
  }

  // ---- (night2) pdz_squad_storm_context_Mon30Nov: STORM at the enemies near Jo ----
  // Rare's hostile guards (vtable 820C45A0, alive, not hidden, not dying, Jo's team in their enemy mask: the masks
  // camera_roll_Sun29Nov.cpp reads) that Jo can see (Rare's spawners' test, SeenAt) within 60 m, or within 25 m of her;
  // the one nearest to where she looks first (angle off her view, then distance). Looked up at most twice a second.
  uint32_t EnemyNearJo(PPCContext &ctx, uint8_t *base)
  {
    static uint32_t s_enemy = 0, s_logged = 0;
    static float s_at = -1e9f, s_d = 0.0f;
    static const char *s_why = "";
    const float now = Now(base);
    if (now - s_at < 0.5f && now >= s_at)
    {
      return Alive(base, s_enemy) ? s_enemy : 0;
    }
    s_at = now;
    s_enemy = 0;
    const uint32_t jo = Jo(base);
    const uint32_t world = L32(base, 0x82D6BFD8u + 24);
    if (!jo || !Ok(base, world + 43212, 8))
    {
      return 0;
    }
    const uint32_t jo_team = (uint32_t(base[jo + 128]) << 8) | base[jo + 129];
    const float jx = LF(base, jo + kPosition), jy = LF(base, jo + kPosition + 4), jz = LF(base, jo + kPosition + 8);
    const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f, fx = std::sin(yaw), fz = std::cos(yaw);
    float best_score = 1e30f;
    const uint32_t end = L32(base, world + 43216);
    uint32_t node = L32(base, world + 43212);
    for (int k = 0; node != end && Ok(base, node, 16) && k < 16384; ++k, node = L32(base, node + 12))
    {
      const uint32_t o = L32(base, node + 4);
      if (!Ok(base, o, kHidden + 4) || L32(base, o) != 0x820C45A0u || (L32(base, o + kHidden) & 0x10) || !(LF(base, o + kHealth) > 0.0f) ||
          (L32(base, o + 0x44) & 8))
      {
        continue;
      }
      const uint32_t team = (uint32_t(base[o + 128]) << 8) | base[o + 129], enemies = (uint32_t(base[o + 132]) << 8) | base[o + 133];
      if ((team & 4) || !(enemies & jo_team))
      {
        continue;
      }
      const float dx = LF(base, o + kPosition) - jx, dy = LF(base, o + kPosition + 4) - jy, dz = LF(base, o + kPosition + 8) - jz;
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      // (overnight Tue 1 Dec, pdz_squad_storm_fight_Tue01Dec) an enemy a squad member knows of (his target), or one
      // whose target is Jo or a squad member, counts up to 150 m without Jo seeing him
      const char *known = nullptr;
      if (REXCVAR_GET(pdz_squad_storm_fight_Tue01Dec))
      {
        const uint32_t his = L32(base, o + kTarget);
        if (his == jo)
        {
          known = "he targets Jo";
        }
        for (int k = 0; k < g.count && !known; ++k)
        {
          const uint32_t man = g.men[k].character;
          if (man && Alive(base, man) && (L32(base, man + kTarget) == o || his == man))
          {
            known = L32(base, man + kTarget) == o ? "a squad member's target" : "he targets a squad member";
          }
        }
      }
      if (d > (known ? 15000.0f : 6000.0f))
      {
        continue;
      }
      if (d > 2500.0f && !known)
      {
        const float p[3] = {LF(base, o + kPosition), LF(base, o + kPosition + 4) + 120.0f, LF(base, o + kPosition + 8)};
        if (!SeenAt(ctx, base, p))
        {
          continue;
        }
      }
      const float flat = std::sqrt(dx * dx + dz * dz);
      const float cosang = flat > 1.0f ? (dx * fx + dz * fz) / flat : 1.0f;
      const float angle = std::acos(std::clamp(cosang, -1.0f, 1.0f)) * 57.2958f;
      const float score = angle + d / 100.0f * 0.5f;
      if (score < best_score)
      {
        best_score = score, s_enemy = o, s_why = known ? known : d <= 2500.0f ? "within 25 m of Jo" : "Jo sees him";
        s_d = d;
      }
    }
    // (overnight Tue 1 Dec) the squad's own targets, taken directly (an enemy a man is fighting need not pass the
    // world list's tests above: measured on the Bridge, the men faced "the enemy he knows of" while the list found
    // none), up to 150 m from Jo; and once every 5 s a line per man: his target and why it counts or not
    if (REXCVAR_GET(pdz_squad_storm_fight_Tue01Dec))
    {
      static float s_diag = -1e9f;
      const bool diag = Log() && now - s_diag >= 5.0f;
      if (diag)
      {
        s_diag = now;
      }
      for (int k = 0; k < g.count; ++k)
      {
        const uint32_t man = g.men[k].character;
        if (!man || !Ok(base, man, 0x3300) || !(LF(base, man + kHealth) > 0.0f))
        {
          continue;
        }
        const uint32_t o = L32(base, man + kTarget);
        const bool ok = Ok(base, o, 0x100);
        const float dx = ok ? LF(base, o + kPosition) - jx : 0.0f, dy = ok ? LF(base, o + kPosition + 4) - jy : 0.0f,
                    dz = ok ? LF(base, o + kPosition + 8) - jz : 0.0f;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        const bool alive = ok && Alive(base, o);
        const uint32_t team = ok ? (uint32_t(base[o + 128]) << 8) | base[o + 129] : 0;
        const bool counts = alive && d <= 15000.0f && !(team & 4) && o != jo;
        if (diag && o)
        {
          REXLOG_INFO("pdz_squad_orders: STORM's enemy check: {}'s target {:08X}: vtable {:08X}, {}, team {:04X}, {:.1f} m from Jo: {}",
                      ManName(g.level, k), o, ok ? L32(base, o) : 0u, alive ? "alive" : "not alive / not a guard", team, d / 100.0f,
                      counts ? "counts" : "does not count");
        }
        if (!counts)
        {
          continue;
        }
        const float flat = std::sqrt(dx * dx + dz * dz);
        const float cosang = flat > 1.0f ? (dx * fx + dz * fz) / flat : 1.0f;
        const float score = std::acos(std::clamp(cosang, -1.0f, 1.0f)) * 57.2958f + d / 100.0f * 0.5f;
        if (score < best_score)
        {
          best_score = score, s_enemy = o, s_why = "a squad member's target";
          s_d = d;
        }
      }
    }
    if (s_enemy != s_logged && Log())
    {
      s_logged = s_enemy;
      if (s_enemy)
      {
        REXLOG_INFO("pdz_squad_orders: STORM's enemy check: {:08X}, {:.1f} m from Jo ({})", s_enemy, s_d / 100.0f, s_why);
      }
      else
      {
        REXLOG_INFO("pdz_squad_orders: STORM's enemy check: none");
      }
    }
    return s_enemy;
  }

  // Each man his own place in a 3-wide line 2.5 m apart across the move, rows 2.5 m back (by his rank among the men on
  // STORM); Rare's pad there (over open links, 50 m reach), Rare's walk, the facing-out turn, his task held in our /
  // Rare's parked state. False: no pad, or he is already there.
  bool MoveUpTo(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task, float px, float py, float pz, const char *why)
  {
    Man &m = g.men[i];
    const uint32_t jo = Jo(base), c = m.character;
    if (!jo || !Ok(base, c, 0x3300))
    {
      return false;
    }
    const float jx = LF(base, jo + kPosition), jz = LF(base, jo + kPosition + 8);
    int rank = 0;
    for (int j = 0; j < i; ++j)
    {
      rank += g.men[j].order == Order::kStorm && Alive(base, g.men[j].character) ? 1 : 0;
    }
    float ux = px - jx, uz = pz - jz;
    const float ul = std::sqrt(ux * ux + uz * uz);
    ux = ul > 1.0f ? ux / ul : 0.0f, uz = ul > 1.0f ? uz / ul : 1.0f;
    const float side = float(rank % 3 - 1) * 250.0f, back = float(rank / 3) * 250.0f;
    const float tx = px + side * uz - back * ux, tz = pz - side * ux - back * uz;
    const uint32_t pad = PadNearPoint(base, c, tx, py, tz, jx, jz, 0.0f, 1e9f, 5000.0f);
    if (!pad || PadDist(base, pad, c) < 200.0f)
    {
      return false;
    }
    if (m.storm_pad && m.storm_pad != pad)
    {
      const float ddx = LF(base, pad + 0x10) - LF(base, m.storm_pad + 0x10), ddz = LF(base, pad + 0x18) - LF(base, m.storm_pad + 0x18);
      if (std::sqrt(ddx * ddx + ddz * ddz) < 600.0f && PadDist(base, m.storm_pad, c) < 300.0f)
      {
        return false; // (already holding about there)
      }
    }
    pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
    EndFollowTask(ctx, base, task);
    if (!QueueGoToPad(ctx, base, task, pad))
    {
      return false;
    }
    const char *faces = REXCVAR_GET(pdz_squad_cover_face_Mon30Nov) ? QueueFaceOut(ctx, base, i, task, pad) : nullptr;
    const bool jon_bridge = level == kBridge && base[task + 0x48] == 0;
    const uint32_t park = level == kOutpost ? kOutParked : kBriParkedA;
    if (!m.parked)
    {
      m.home_state = level == kOutpost ? 0 : jon_bridge ? 3 : 0;
      m.fight_start_seen = LD(base, task + (level == kOutpost ? kOutFightStart : 0x90));
    }
    S32(base, task + kTaskState, park);
    m.parked = true;
    m.park_state = park;
    m.storm_pad = pad;
    m.storm_moving = true;
    m.storm_move_at = Now(base);
    REXLOG_INFO("pdz_squad_orders: {}: STORM: he moves up ({}) to Rare's pad {:08X} {:.1f} m away with Rare's walk, facing {}", ManName(level, i), why,
                pad, PadDist(base, pad, c) / 100.0f, faces ? faces : "as he is");
    return true;
  }

  // Rare's combat AI for him: the first squad by Rare's own hand-over (state 16), Jonathan and Outpost's men by Rare's
  // ordinary guard AI (DEFAULT) on top of their squad task (held at the pad they reached).
  void HandToCombat(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task, const char *why)
  {
    Man &m = g.men[i];
    m.storm_target_at = Now(base);
    if (FirstSquad(base, level, task))
    {
      pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
      m.parked = false;
      S32(base, task + kBriABits, L32(base, task + kBriABits) & ~0x400000u);
      S32(base, task + kTaskState, 16);
      m.storm_ai = true;
      m.handed_by_us = true;
      m.storm_default = 0;
    }
    else
    {
      m.storm_default = PushDefault(ctx, base, m.character);
      m.storm_ai = m.storm_default != 0;
      m.ever_default = m.ever_default || m.storm_ai;
    }
    REXLOG_INFO("pdz_squad_orders: {}: STORM: Rare's combat AI takes him ({}){}", ManName(level, i), why,
                m.storm_ai ? "" : ": NOT given (Rare's task could not be made)");
  }

  // Once a level tick per man on STORM (Outpost, the Bridge's Jonathan and first squad), outside Rare's update.
  void StormContextTick(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const float now = Now(base);
    const uint32_t c = m.character;
    const bool gate = REXCVAR_GET(pdz_squad_layer_end_rare_Mon30Nov) && m.layers_gone_ticks < 2; // (the catch-up crash rule)
    const uint32_t target = L32(base, c + kTarget);
    if (Ok(base, target, 0x100) && Alive(base, target))
    {
      m.storm_target_at = now;
    }
    const bool fight_on = REXCVAR_GET(pdz_squad_storm_fight_Tue01Dec);
    // (overnight Tue 1 Dec) the after-arrival report: his state, Rare's fight on top, his target
    if (m.report_at >= 0.0f && now >= m.report_at)
    {
      m.report_at = -1.0f;
      const uint32_t t = L32(base, c + kTarget);
      const bool has = Ok(base, t, 0x100) && Alive(base, t);
      const float tdx = has ? LF(base, t + kPosition) - LF(base, c + kPosition) : 0.0f, tdz = has ? LF(base, t + kPosition + 8) - LF(base, c + kPosition + 8) : 0.0f;
      REXLOG_INFO("pdz_squad_orders: {}: STORM report 3 s after the hand-over: task state {}, {}, {}, target {}", ManName(level, i),
                  int32_t(L32(base, task + kTaskState)), m.storm_ai ? "Rare's combat AI given" : "NO combat AI", Fighting(base, c) ? "FIGHTING (Rare's fight task on top)" : "not fighting",
                  has ? fmt::format("{:08X} {:.1f} m away", t, std::sqrt(tdx * tdx + tdz * tdz) / 100.0f) : std::string("none"));
    }
    // (overnight Tue 1 Dec) our move / hold never keeps Rare's fight from starting: shot at, or a target within 15 m
    if (fight_on && !m.storm_ai && (m.storm_moving || m.parked))
    {
      const float hp = LF(base, c + kHealth);
      const bool shot = m.storm_health > 0.0f && hp < m.storm_health - 0.01f;
      m.storm_health = hp;
      const bool near_enemy = Ok(base, target, 0x100) && Alive(base, target) &&
                        std::fabs(LF(base, target + kPosition) - LF(base, c + kPosition)) + std::fabs(LF(base, target + kPosition + 8) - LF(base, c + kPosition + 8)) < 1500.0f;
      if ((shot || near_enemy) && !gate)
      {
        m.storm_moving = false;
        m.ctx_enemy = Ok(base, target, 0x100) && Alive(base, target) ? target : m.ctx_enemy;
        HandToCombat(ctx, base, level, i, task, shot ? "he was shot at on the way / holding: Rare's fight starts" : "an enemy within 15 m: Rare's fight starts");
        m.report_at = now + 3.0f;
        return;
      }
    }
    else
    {
      m.storm_health = -1.0f;
    }
    if (m.storm_moving)
    {
      const bool there = m.storm_pad && PadDist(base, m.storm_pad, c) < 150.0f;
      if (!there && now - m.storm_move_at < 10.0f)
      {
        return;
      }
      m.storm_moving = false;
      if (m.ctx_enemy)
      {
        HandToCombat(ctx, base, level, i, task, there ? "moved up on the enemy" : "10 s on the way to the enemy");
        m.report_at = now + 3.0f;
      }
      else if (fight_on)
      {
        // (overnight Tue 1 Dec) no holding: Rare's combat AI fights whatever he sees or hears from there
        HandToCombat(ctx, base, level, i, task, there ? "moved up: he fights from there" : "10 s on the way: he fights from where he is");
        m.report_at = now + 3.0f;
      }
      else
      {
        REXLOG_INFO("pdz_squad_orders: {}: STORM: {}; he holds there, facing out", ManName(level, i), there ? "moved up" : "10 s on the way");
      }
      return;
    }
    const uint32_t enemy = EnemyNearJo(ctx, base);
    if (m.storm_ai)
    {
      if (!enemy && now - m.storm_target_at > 6.0f)
      {
        if (FirstSquad(base, level, task))
        {
          // the fight is over: off Rare's combat AI, held where he stands (not walked home), facing out
          RemoveStormAi(ctx, base, c, task);
          S32(base, task + kBriABits, L32(base, task + kBriABits) & ~0x400000u);
          pdz::allytalk::ClearQueue(ctx, base, Queue(base, task));
          const uint32_t here = L32(base, c + 0xB4);
          QueueFaceOut(ctx, base, i, task, Ok(base, here, 0x40) ? here : 0);
          S32(base, task + kTaskState, kBriParkedA);
          m.parked = true;
          m.park_state = kBriParkedA;
          m.home_state = 0;
          m.storm_ai = false;
          m.handed_by_us = false;
          m.storm_pad = Ok(base, here, 0x40) ? here : 0;
          REXLOG_INFO("pdz_squad_orders: {}: STORM: no enemy near Jo for 6 s: off Rare's combat AI, he holds where he is", ManName(level, i));
        }
        else
        {
          EndStormAi(ctx, base, level, i, task, "no enemy near Jo for 6 s");
        }
        m.ctx_enemy = 0;
        m.storm_pick_at = -1e9f;
        m.storm_stage_at = -1e9f;
      }
      return;
    }
    if (gate || now - m.storm_pick_at < 1.0f)
    {
      return;
    }
    m.storm_pick_at = now;
    if (enemy)
    {
      m.ctx_enemy = enemy;
      const float ex = LF(base, enemy + kPosition), ey = LF(base, enemy + kPosition + 4), ez = LF(base, enemy + kPosition + 8);
      const float cx = LF(base, c + kPosition), cz = LF(base, c + kPosition + 8);
      const float dx = ex - cx, dz = ez - cz, d = std::sqrt(dx * dx + dz * dz);
      const float step = std::min(1200.0f, d - 600.0f);
      if (step >= 300.0f &&
          MoveUpTo(ctx, base, level, i, task, cx + dx / d * step, ey, cz + dz / d * step,
                   fmt::format("on the enemy near Jo {:08X}, {:.0f} m from him", enemy, d / 100.0f).c_str()))
      {
        return;
      }
      HandToCombat(ctx, base, level, i, task, fmt::format("the enemy near Jo {:08X} is {:.0f} m from him", enemy, d / 100.0f).c_str());
      m.report_at = now + 3.0f;
      return;
    }
    m.ctx_enemy = 0;
    if (now - m.storm_stage_at < 4.0f)
    {
      return;
    }
    m.storm_stage_at = now;
    if (level == kOutpost)
    {
      StormPick(ctx, base, level, i, task); // Rare's next stage ahead of Jo, or the move-up along her view
      return;
    }
    // the Bridge's Jonathan / first squad: Rare's next stage up the bridge from Jo's, else 12.5 m along her view
    const uint32_t jo = Jo(base);
    if (!jo)
    {
      return;
    }
    const float jx = LF(base, jo + kPosition), jy = LF(base, jo + kPosition + 4), jz = LF(base, jo + kPosition + 8);
    const StageAt *at = nullptr, *next = nullptr;
    float at_d = 1e9f;
    for (const StageAt &s : kBriStages)
    {
      const float d = std::sqrt((s.x - jx) * (s.x - jx) + (s.z - jz) * (s.z - jz));
      if (std::fabs(s.y - jy) <= 800.0f && d < at_d && d < 6000.0f)
      {
        at = &s, at_d = d;
      }
    }
    for (const StageAt &s : kBriStages)
    {
      if (at && s.n == at->n + 1 && std::sqrt((s.x - jx) * (s.x - jx) + (s.z - jz) * (s.z - jz)) <= 4500.0f)
      {
        next = &s;
      }
    }
    if (next)
    {
      MoveUpTo(ctx, base, level, i, task, next->x, next->y, next->z, "Rare's next stage up the bridge");
      return;
    }
    const float yaw = LF(base, jo + kViewYaw) * 3.14159265f / 180.0f;
    MoveUpTo(ctx, base, level, i, task, jx + 1250.0f * std::sin(yaw), jy, jz + 1250.0f * std::cos(yaw), "12.5 m along Jo's view");
  }

  // ---- (Tue 1 Dec) pdz_squad_storm_bound_Tue01Dec: STORM's bound forward in a fight ----
  // A free cover pad of Rare's (flags 0x4 wall / 0x8 low; not reserved by another: flag 0x80 with a different owner, nor
  // 0x10) reached over open links from his own pad, between him and the enemy: 6-15 m further forward along the line to
  // the enemy, short of the enemy by 2.5 m, no wider off the line than 0.75 x its forward distance (+1.5 m), on his floor.
  // Nearest the line around 10 m forward wins. Not a pad another man is bounding to or in cover at.
  // (Wed 2 Dec) wide = the second search: any free cover pad forward of him (more than 1 m) up to 25 m, nearest first.
  uint32_t BoundCoverPad(const uint8_t *base, int i, float ux, float uz, float de, bool wide = false)
  {
    const uint32_t c = g.men[i].character, from = L32(base, c + 0xB4);
    if (!Ok(base, from, 0x40))
    {
      return 0;
    }
    const float cx = LF(base, c + kPosition), cy = LF(base, c + kPosition + 4), cz = LF(base, c + kPosition + 8);
    const uint32_t mine = L32(base, c + 0x182C);
    uint32_t seen[500];
    int depth[500];
    int n = 0;
    seen[n] = from;
    depth[n++] = 0;
    uint32_t best = 0;
    float best_score = 1e30f;
    for (int k = 0; k < n; ++k)
    {
      const uint32_t pad = seen[k];
      const uint32_t flags = L32(base, pad + 0x34);
      if ((flags & 0xC) && !((flags & 0x80) && pad != mine) && !(flags & 0x10))
      {
        const float dx = LF(base, pad + 0x10) - cx, dz = LF(base, pad + 0x18) - cz, dy = LF(base, pad + 0x14) - cy;
        const float f = dx * ux + dz * uz, lat = std::fabs(dx * uz - dz * ux);
        bool taken = false;
        for (int j = 0; j < g.count && !taken; ++j)
        {
          taken = j != i && (g.men[j].bound_pad == pad || g.men[j].cover_pad == pad);
        }
        const bool ok = wide ? (f >= 100.0f && std::sqrt(dx * dx + dz * dz) <= 2500.0f && f <= de - 150.0f && std::fabs(dy) <= 300.0f)
                             : (f >= 600.0f && f <= 1500.0f && f <= de - 250.0f && lat <= 0.75f * f + 150.0f && std::fabs(dy) <= 300.0f);
        if (!taken && ok)
        {
          const float score = wide ? std::sqrt(dx * dx + dz * dz) : lat + 0.5f * std::fabs(f - 1000.0f);
          if (score < best_score)
          {
            best = pad, best_score = score;
          }
        }
      }
      if (depth[k] >= 20)
      {
        continue;
      }
      uint32_t link = L32(base, pad + 8);
      for (int q = 0; Ok(base, link, 16) && q < 32 && n < 500; ++q, link = L32(base, link + 4))
      {
        const uint32_t to = L32(base, link);
        if (base[link + 14] != 0 || base[link + 15] == 0 || !Ok(base, to, 0x40) || PadDist(base, to, c) > 2500.0f)
        {
          continue;
        }
        bool dup = false;
        for (int z = 0; z < n && !dup; ++z)
        {
          dup = seen[z] == to;
        }
        if (!dup)
        {
          seen[n] = to;
          depth[n++] = depth[k] + 1;
        }
      }
    }
    return best;
  }
  // Rare's own way to put a walk on top of whatever a man is doing (823326B0): a one-step sequence task (820929F0,
  // 821CF178) holding Rare's go-to-pad task (821A3438, the hurry byte set: he runs), pushed as a new layer of his task
  // stack (82171210). The fight below is suspended; when the walk ends the sequence finishes itself (status 2) and
  // Rare's scheduler ends the layer and resumes the fight.
  uint32_t PushBound(PPCContext &ctx, uint8_t *base, uint32_t c, uint32_t pad, uint32_t &go_out)
  {
    const uint32_t w = Call(ctx, base, sub_82178558, 80);
    const uint32_t go = Call(ctx, base, sub_821784F0, 96);
    if (!Ok(base, w, 80) || !Ok(base, go, 96))
    {
      return 0;
    }
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = w;
      frame.ctx.r4.u64 = 0;
      frame.ctx.r5.u64 = 0;
      frame.ctx.r6.u64 = 0;
      sub_821CF178(frame.ctx, base);
    }
    uint32_t walk = 0;
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = go;
      frame.ctx.r4.u64 = pad;
      frame.ctx.r5.u64 = 1;
      frame.ctx.r6.u64 = 0;
      frame.ctx.r7.u64 = 0;
      frame.ctx.r8.u64 = 0;
      sub_821A3438(frame.ctx, base);
      walk = frame.ctx.r3.u32;
    }
    if (!Ok(base, walk, 96))
    {
      return 0;
    }
    Call(ctx, base, sub_821CF770, w, walk);
    Call(ctx, base, sub_82171210, c + kScheduler, w);
    go_out = walk;
    return w;
  }
  // Each tick for a man on STORM (Rare allows him the order). True = the bound has him this tick (waiting for his turn,
  // running, just ended, handing back): the rest of STORM's logic leaves him alone.
  bool BoundTick(PPCContext &ctx, uint8_t *base, int level, int i, uint32_t task)
  {
    Man &m = g.men[i];
    const float now = Now(base);
    const uint32_t c = m.character;
    if (m.bound_w)
    {
      if (BoundUp(base, m))
      {
        m.bound_seen = true;
        // (Thu 3 Dec) not moved 1 m in the first 6 s (s01g stood 12 s, 13.8 m from his pad): stopped now. Not sooner: a
        // man at wall cover takes up to about 4 s to leave it before he runs (log 152's bounds arrived after 4-6 s; a
        // 3 s limit stopped four good bounds of six in the smoke run)
        if (REXCVAR_GET(pdz_squad_storm_bound_fallback_Thu03Dec) && now - m.bound_at > 6.0f && now - m.bound_at <= 12.0f &&
            L32(base, m.bound_w + 12) != 2 && m.bound_pad && PadDist(base, m.bound_pad, c) > 200.0f)
        {
          const float mx = LF(base, c + kPosition) - m.bound_x0, mz = LF(base, c + kPosition + 8) - m.bound_z0;
          if (mx * mx + mz * mz < 100.0f * 100.0f)
          {
            S32(base, m.bound_w + 12, 2);
            REXLOG_INFO("pdz_squad_orders: {}: STORM bound: FAILED: he has not moved 1 m in {:.1f} s ({:.1f} m from the pad): the layer "
                        "marked finished for Rare's scheduler to end",
                        ManName(level, i), now - m.bound_at, PadDist(base, m.bound_pad, c) / 100.0f);
          }
        }
        if (now - m.bound_at > 12.0f && L32(base, m.bound_w + 12) != 2)
        {
          S32(base, m.bound_w + 12, 2);
          REXLOG_INFO("pdz_squad_orders: {}: STORM bound: FAILED: not at the pad after 12 s ({:.1f} m from it): the layer marked "
                      "finished for Rare's scheduler to end",
                      ManName(level, i), m.bound_pad ? PadDist(base, m.bound_pad, c) / 100.0f : -1.0f);
        }
        return true;
      }
      if (!m.bound_seen)
      {
        // Rare's push (82171210) may put the layer on the scheduler's pending list first (its own update pushes it):
        // not on the stack yet is not "ended". Never seen within 1.5 s: Rare did not take it.
        if (now - m.bound_at < 1.5f)
        {
          return true;
        }
        REXLOG_INFO("pdz_squad_orders: {}: STORM bound: FAILED: Rare's scheduler never put the layer on his stack (1.5 s)", ManName(level, i));
      }
      const float d = m.bound_pad ? PadDist(base, m.bound_pad, c) : 1e9f;
      REXLOG_INFO("pdz_squad_orders: {}: STORM bound: {} pad {:08X} ({}) after {:.1f} s ({:.1f} m from it): Rare's scheduler ended the "
                  "layer; {}",
                  ManName(level, i), d < 200.0f ? "ARRIVED at" : "ended SHORT of", m.bound_pad, PadHeight(base, m.bound_pad),
                  now - m.bound_at, d / 100.0f,
                  d < 200.0f && m.bound_cover ? "IN COVER (Rare's combat AI fights from the pad, its own poses)" : "NOT in cover");
      m.bound_w = m.bound_go = 0;
      m.bound_gone_at = now;
      if (d >= 200.0f && REXCVAR_GET(pdz_squad_storm_bound_fallback_Thu03Dec))
      {
        // (Thu 3 Dec) short of the pad: its reservation freed; one run to the nearest free cover pad is due (below)
        if (m.bound_cover && m.bound_pad && Ok(base, c, 0x3300) && L32(base, c + 0x182C) == m.bound_pad)
        {
          Call(ctx, base, sub_8252D3C8, c);
        }
        m.bound_fail_pad = m.bound_retried ? 0 : m.bound_pad;
        m.bound_pad = 0;
        m.bound_cover = false;
      }
      return true;
    }
    if (m.bound_gone_at >= 0.0f)
    {
      if (now - m.bound_gone_at < 0.1f)
      {
        return true; // (the hand-back never in the frame Rare's scheduler ended the layer)
      }
      if (m.bound_fail_pad)
      {
        // (Thu 3 Dec) the fallback: one run to the nearest free cover pad within 10 m of him (not the pad that failed)
        const uint32_t failed = m.bound_fail_pad;
        m.bound_fail_pad = 0;
        m.bound_retried = true;
        const uint32_t pad = m.order == Order::kStorm ? CoverPadNear(base, i, false, 0.0f, 0.0f, failed, 1000.0f, false) : 0;
        uint32_t go = 0;
        const uint32_t w = pad && PadDist(base, pad, c) > 150.0f ? PushBound(ctx, base, c, pad, go) : 0;
        if (w)
        {
          Call(ctx, base, sub_8252D378, c, pad);
          const bool reserved = (L32(base, pad + 0x34) & 0x80) && L32(base, c + 0x182C) == pad;
          m.bound_w = w;
          m.bound_go = go;
          m.bound_pad = pad;
          m.bound_cover = true;
          m.bound_at = now;
          m.bound_seen = BoundUp(base, m);
          m.bound_gone_at = -1.0f;
          m.bound_x0 = LF(base, c + kPosition), m.bound_z0 = LF(base, c + kPosition + 8);
          REXLOG_INFO("pdz_squad_orders: {}: STORM bound: FALLBACK after the bound to pad {:08X} ended short: the nearest free cover pad "
                      "{:08X} (number {}, flags {:08X}, {}{}) {:.1f} m from him; he runs there (layer {:08X})",
                      ManName(level, i), failed, pad, L16(base, pad + 0x40), L32(base, pad + 0x34), PadHeight(base, pad),
                      reserved ? ", reserved as Rare's AI reserves it" : ", NOT reserved (Rare refused)", PadDist(base, pad, c) / 100.0f, w);
          return true;
        }
        REXLOG_INFO("pdz_squad_orders: {}: STORM bound: FALLBACK after the bound to pad {:08X} ended short: {}: Rare's combat AI takes "
                    "him where he is",
                    ManName(level, i), failed,
                    pad ? (PadDist(base, pad, c) <= 150.0f ? "he is already at the nearest free cover pad" : "Rare's tasks could not be made")
                        : "no free cover pad of Rare's within 10 m");
      }
      m.bound_gone_at = -1.0f;
      m.ctx_enemy = m.bound_enemy;
      m.storm_moving = false;
      if (m.storm_ai)
      {
        REXLOG_INFO("pdz_squad_orders: {}: STORM bound: hand-back: Rare's combat AI (his already) takes him again, from the pad", ManName(level, i));
      }
      else
      {
        HandToCombat(ctx, base, level, i, task, "hand-back after the bound, fighting from the pad");
      }
      m.report_at = now + 3.0f;
      return true;
    }
    if (m.bound_asked_at < 0.0f || !REXCVAR_GET(pdz_squad_storm_bound_Tue01Dec))
    {
      return false;
    }
    const uint32_t enemy = EnemyNearJo(ctx, base);
    if (!enemy)
    {
      m.bound_asked_at = -1.0f; // no fight near Jo: STORM's ordinary move (Rare's next stage, or along her view)
      return false;
    }
    // his turn: Jonathan first, then each man after him (by the squad's order) about 0.5 s later
    int rank = 0;
    for (int j = 0; j < i; ++j)
    {
      rank += g.men[j].order == Order::kStorm && Alive(base, g.men[j].character) && std::fabs(g.men[j].bound_round - m.bound_round) < 0.1f ? 1 : 0;
    }
    if (now < m.bound_asked_at + 0.5f * float(rank))
    {
      return true;
    }
    if (!m.storm_ai && OurLayersAbove(base, c, task) > 0 && now < m.bound_asked_at + 0.5f * float(rank) + 3.0f)
    {
      return true; // (a guard AI of ours is still being ended by Rare's scheduler: not on top of it)
    }
    m.bound_asked_at = -1.0f;
    const float cx = LF(base, c + kPosition), cy = LF(base, c + kPosition + 4), cz = LF(base, c + kPosition + 8);
    const float ex = LF(base, enemy + kPosition), ez = LF(base, enemy + kPosition + 8);
    float ux = ex - cx, uz = ez - cz;
    const float de = std::sqrt(ux * ux + uz * uz);
    if (de < 1.0f)
    {
      return false;
    }
    ux /= de, uz /= de;
    uint32_t pad = BoundCoverPad(base, i, ux, uz, de);
    bool cover = pad != 0;
    const char *kind = "a free cover pad 6-15 m forward";
    const bool cover_only = REXCVAR_GET(pdz_squad_storm_cover_only_Wed02Dec);
    if (!pad && cover_only)
    {
      // (Wed 2 Dec) never the open ground: the nearest free cover pad forward of him up to 25 m, else he stays
      pad = BoundCoverPad(base, i, ux, uz, de, true);
      cover = pad != 0;
      kind = "the nearest free cover pad forward (none 6-15 m)";
    }
    if (!pad && !cover_only)
    {
      // no cover pad: 8-12 m along the line towards the enemy, his own place in a 3-wide line 2.5 m apart across it
      const float step = std::min(1200.0f, de - 400.0f);
      if (step >= 800.0f)
      {
        const float side = float(rank % 3 - 1) * 250.0f, back = float(rank / 3) * 250.0f;
        const float tx = cx + ux * (step - back) + side * uz, tz = cz + uz * (step - back) - side * ux;
        const uint32_t jo = Jo(base);
        pad = PadNearPoint(base, c, tx, cy, tz, jo ? LF(base, jo + kPosition) : cx, jo ? LF(base, jo + kPosition + 8) : cz, 0.0f, 1e9f, 3000.0f);
        kind = "no cover pad: Rare's pad in the line";
      }
    }
    if (!pad)
    {
      const uint32_t mine = L32(base, c + 0x182C), at = L32(base, c + 0xB4);
      const bool in_cover = (Ok(base, mine, 0x40) && PadDist(base, mine, c) < 200.0f) ||
                            (Ok(base, at, 0x40) && (L32(base, at + 0x34) & 0xC) && PadDist(base, at, c) < 200.0f);
      REXLOG_INFO("pdz_squad_orders: {}: STORM bound: {} (the enemy near Jo {:08X} is {:.1f} m from him): he stays {} and Rare's "
                  "combat AI fights from there",
                  ManName(level, i), cover_only ? "no free cover pad forward within 25 m" : de < 850.0f ? "no room for a bound, the enemy is too close" : "no pad for a bound",
                  enemy, de / 100.0f, in_cover ? "at the cover he is at (IN COVER)" : "where he stands (NOT at a cover pad: none forward)");
      if (!m.storm_ai)
      {
        HandToCombat(ctx, base, level, i, task, "no pad for a bound");
      }
      m.report_at = now + 3.0f;
      return true;
    }
    const char *under = Fighting(base, c) ? "Rare's fight" : m.storm_ai ? "Rare's combat AI" : "his task";
    uint32_t go = 0;
    const uint32_t w = PushBound(ctx, base, c, pad, go);
    if (!w)
    {
      REXLOG_INFO("pdz_squad_orders: {}: STORM bound: Rare's tasks could not be made: Rare's combat AI from where he stands", ManName(level, i));
      if (!m.storm_ai)
      {
        HandToCombat(ctx, base, level, i, task, "the bound could not be made");
      }
      m.report_at = now + 3.0f;
      return true;
    }
    bool reserved = false;
    if (cover)
    {
      Call(ctx, base, sub_8252D378, c, pad);
      reserved = (L32(base, pad + 0x34) & 0x80) && L32(base, c + 0x182C) == pad;
    }
    m.bound_w = w;
    m.bound_go = go;
    m.bound_pad = pad;
    m.bound_cover = cover;
    m.bound_enemy = enemy;
    m.bound_at = now;
    m.bound_retried = false; // (Thu 3 Dec)
    m.bound_fail_pad = 0;
    m.bound_x0 = cx, m.bound_z0 = cz;
    m.bound_seen = BoundUp(base, m);
    m.storm_moving = false;
    const float dx = LF(base, pad + 0x10) - cx, dz = LF(base, pad + 0x18) - cz;
    REXLOG_INFO("pdz_squad_orders: {}: STORM bound (turn {}): {} {:08X} (number {}, flags {:08X}){}: {:.1f} m away, {:.1f} m forward towards "
                "the enemy near Jo {:08X} ({:.1f} m from him); he runs there on top of {} (layer {:08X}, step +56 {:08X} +60 {:08X})",
                ManName(level, i), rank, kind, pad, L16(base, pad + 0x40), L32(base, pad + 0x34),
                cover ? (reserved ? ", reserved as Rare's AI reserves it" : ", NOT reserved (Rare refused)") : "", PadDist(base, pad, c) / 100.0f,
                (dx * ux + dz * uz) / 100.0f, enemy, de / 100.0f, under,
                w, L32(base, w + 56), L32(base, w + 60));
    return true;
  }
  // The tutorial (pdz_squad_tutorial_Mon30Nov): Rare's pop-up 822F6DA0 with our text id (the text-by-id hook answers it)
  // and Rare's own gadget hint scene (the pad with the D-pad lit, 820A0910).
  std::filesystem::path TutorialFile()
  {
    auto *rt = rex::Runtime::instance();
    return (rt ? rt->user_data_root() : std::filesystem::path()) / "squad_tutorial_Mon30Nov.txt";
  }
  std::string KeyOf(const char *cvar)
  {
    std::string v = rex::cvar::GetFlagByName(cvar);
    for (char &ch : v)
    {
      ch = ch == ',' ? '/' : ch;
    }
    return v.empty() ? "?" : v;
  }
  void TutorialTick(PPCContext &ctx, uint8_t *base, int level)
  {
    static int s_done = -1; // -1 not read yet
    static bool s_again = false;
    const bool again = REXCVAR_GET(pdz_test_squad_tutorial_again_Mon30Nov);
    if (again != s_again)
    {
      s_again = again;
      if (again)
      {
        s_done = 0;
      }
    }
    if (!REXCVAR_GET(pdz_squad_tutorial_Mon30Nov) || !g.shown || (Jo(base) && pdz::squadcross::RareTextUp(base, Jo(base))))
    {
      return; // (Mon 30 Nov, cross job: never over a message of Rare's)
    }
    if (s_done < 0)
    {
      std::error_code ec;
      s_done = std::filesystem::exists(TutorialFile(), ec) ? 1 : 0;
    }
    if (s_done)
    {
      return;
    }
    const uint32_t jo = Jo(base), s = Scratch();
    if (!jo || !s || L32(base, jo + 0xC) != 2)
    {
      return;
    }
    s_done = 1;
    const bool keys = pdz::mouse::MouseIsLastDevice();
    constexpr uint32_t kIdPad = 0x5A5A0031, kIdKeys = 0x5A5A0032;
    pdz::allytalk::SetLabel(kIdPad, "SQUAD ORDERS: look at a team mate until your crosshair goes green, then press D-pad LEFT for "
                                    "COVER, UP for FOLLOW, RIGHT for STORM. An order goes to the whole squad.");
    const std::string k = fmt::format("SQUAD ORDERS: look at a team mate until your crosshair goes green, then press {} for COVER, {} "
                                      "for FOLLOW, {} for STORM (the D-pad). An order goes to the whole squad.",
                                      KeyOf("keybind_dpad_left"), KeyOf("keybind_dpad_up"), KeyOf("keybind_dpad_right"));
    static std::string s_keys_text;
    if (s_keys_text.empty())
    {
      s_keys_text = k;
      pdz::allytalk::SetLabel(kIdKeys, s_keys_text.c_str());
    }
    const uint32_t id = keys ? kIdKeys : kIdPad;
    S32(base, s + 40, id);
    S32(base, s + 44, 0x820A0910); // Rare's 'gadget' hint scene: the pad with the D-pad lit
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.r4.u64 = s + 40;
      sub_822F6DA0(frame.ctx, base);
    }
    if (!again)
    {
      std::ofstream file(TutorialFile());
      file << "The squad orders tutorial was shown on this profile (Mon 30 Nov squad job). Delete this file to see it again.\n";
    }
    REXLOG_INFO("pdz_squad_orders: {}: the squad orders tutorial shown in Rare's pop-up ({} text){}", LevelName(level),
                keys ? "keyboard" : "controller", again ? " (test: shown again)" : "; marked as seen for this profile");
  }

  // Mon 30 Nov (cross job): the cross's tutorial, once per profile (its own file, so a profile that saw the old one
  // sees this one), the first time the cross is up and orders can be given, and only while no message of Rare's is on
  // screen (it waits). Rare's pop-up as before.
  std::filesystem::path CrossTutorialFile()
  {
    auto *rt = rex::Runtime::instance();
    return (rt ? rt->user_data_root() : std::filesystem::path()) / "squad_cross_tutorial2_Mon30Nov.txt"; // (evening: new name)
  }
  void CrossTutorialTick(PPCContext &ctx, uint8_t *base, int level)
  {
    static int s_done = -1;
    static bool s_again = false;
    static float s_waiting_said = -1e9f;
    const bool again = REXCVAR_GET(pdz_test_squad_tutorial_again_Mon30Nov);
    if (again != s_again)
    {
      s_again = again;
      if (again)
      {
        s_done = 0;
      }
    }
    // (evening) after it is shown: what Rare's hint box holds at 0.2, 1 and 3 s (log 133: shown, but no words seen);
    // if Rare's hint entry is gone within the first second, it is sent once more
    static float s_shown_at = -1e9f;
    static int s_checks = 0;
    static bool s_resent = false;
    if (s_checks > 0 && Jo(base))
    {
      const float since = Now(base) - s_shown_at;
      const float at[3] = {0.2f, 1.0f, 3.0f};
      const int k = 3 - s_checks;
      if (since >= at[k])
      {
        --s_checks;
        bool has_text = false;
        if (k == 1 && REXCVAR_GET(pdz_test_squad_tutorial_mark_Mon30Nov))
        {
          REXCVAR_SET(pdz_test_mark, REXCVAR_GET(pdz_test_mark) + 1000); // (night2 test) the frame 1 s after it showed
          REXLOG_INFO("pdz_squad_cross: the tutorial 1 s after it was shown: a mark of this frame asked (pdz_test_squad_tutorial_mark_Mon30Nov)");
        }
        const std::string st = pdz::squadcross::HintState(ctx, base, Jo(base), has_text);
        REXLOG_INFO("pdz_squad_cross: the tutorial {:.1f} s after it was shown: {}", since, st);
        if (!has_text && since < 1.5f && !s_resent && Scratch())
        {
          s_resent = true;
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = Jo(base);
          frame.ctx.r4.u64 = Scratch() + 40;
          sub_822F6DA0(frame.ctx, base);
          s_shown_at = Now(base);
          s_checks = 3;
          REXLOG_INFO("pdz_squad_cross: the tutorial's text was gone from Rare's hint box: sent once more");
        }
      }
    }
    // (Tue 1 Dec) pdz_test_squad_tutorial_always_Tue01Dec: once per level, the seen mark left as it is
    const bool always = REXCVAR_GET(pdz_test_squad_tutorial_always_Tue01Dec);
    if ((!REXCVAR_GET(pdz_squad_tutorial_Mon30Nov) && !always) || !g.cross_shown || g.cross_grey)
    {
      return;
    }
    if (s_done < 0)
    {
      std::error_code ec;
      s_done = std::filesystem::exists(CrossTutorialFile(), ec) ? 1 : 0;
    }
    const uint32_t jo = Jo(base), s = Scratch();
    if ((always ? g.tut_always_shown : s_done != 0) || !jo || !s)
    {
      return;
    }
    if (const char *rare = pdz::squadcross::RareTextUp(base, jo))
    {
      if (Now(base) - s_waiting_said > 10.0f)
      {
        s_waiting_said = Now(base);
        REXLOG_INFO("pdz_squad_cross: the tutorial waits: {} of Rare's is on screen", rare);
      }
      return;
    }
    if (always)
    {
      g.tut_always_shown = true;
    }
    else
    {
      s_done = 1;
    }
    const bool keys = pdz::mouse::MouseIsLastDevice();
    constexpr uint32_t kIdPad = 0x5A5A0035, kIdKeys = 0x5A5A0036; // (evening: the brief's own short wording)
    pdz::allytalk::SetLabel(kIdPad, "Hold the D-pad to give your squad orders");
    static std::string s_keys_text;
    if (s_keys_text.empty())
    {
      s_keys_text = fmt::format("Hold {} / {} / {} to give your squad orders", KeyOf("keybind_dpad_left"), KeyOf("keybind_dpad_up"),
                                KeyOf("keybind_dpad_right"));
      pdz::allytalk::SetLabel(kIdKeys, s_keys_text.c_str());
    }
    S32(base, s + 40, keys ? kIdKeys : kIdPad);
    S32(base, s + 44, 0x820A0910); // Rare's 'gadget' hint scene: the pad with the D-pad lit
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.r4.u64 = s + 40;
      sub_822F6DA0(frame.ctx, base);
    }
    s_shown_at = Now(base);
    s_checks = 3;
    s_resent = false;
    if (!again && !always)
    {
      std::ofstream file(CrossTutorialFile());
      file << "The squad command cross tutorial was shown on this profile (Mon 30 Nov cross job). Delete this file to see it again.\n";
    }
    REXLOG_INFO("pdz_squad_cross: {}: the cross's tutorial shown in Rare's pop-up ({} text){}", LevelName(level), keys ? "keyboard" : "controller",
                always ? " (test: shown every level, pdz_test_squad_tutorial_always_Tue01Dec; the seen mark untouched)"
                : again ? " (test: shown again)" : "; marked as seen for this profile");
  }

  void MonTick(PPCContext &ctx, uint8_t *base, int level)
  {
    const float now = Now(base);
    const uint32_t jo = Jo(base);
    TutorialTick(ctx, base, level);
    CrossTutorialTick(ctx, base, level);
    for (int i = 0; i < g.count; ++i)
    {
      Man &m = g.men[i];
      if (!Alive(base, m.character))
      {
        m.bound_w = m.bound_go = m.bound_pad = 0; // (Tue 1 Dec: his bound, if any, went with him)
        m.bound_asked_at = m.bound_gone_at = -1.0f;
        continue;
      }
      const uint32_t task = TaskOf(base, level, m.character);
      if (!task)
      {
        continue;
      }
      m.layers_gone_ticks = OurLayersAbove(base, m.character, task) == 0 && !BoundUp(base, m) ? std::min(m.layers_gone_ticks + 1, 100) : 0;
      if (m.replay_due && m.has_held && m.layers_gone_ticks >= 2)
      {
        ReplayHeld(ctx, base, level, i, task, "the guard AI's layers are gone"); // (catch-up job: not in the frame they ended)
      }
      const bool any_order = REXCVAR_GET(pdz_squad_story_any_order_Mon30Nov);
      if (any_order && (level == kOutpost || level == kBridge))
      {
        // Mon 30 Nov (cross job): Rare's story wins under any order, FOLLOW included, checked here every frame (Rare's
        // update of his squad task may not be running: log 130's soft lock). A message of the level code, or a story
        // step due in his task, ends the order: the held stage back, Rare's ordinary AI off, Jonathan's ADVANCE_TEAM,
        // the unseen catch-up move to Outpost's door buttons.
        const char *due = m.order != Order::kNone ? StoryDue(base, level, task, m) : nullptr;
        if (m.order != Order::kNone && (m.story_msg >= 0 || due))
        {
          const std::string why = m.story_msg >= 0 ? fmt::format("Rare's level code sent him message {}", m.story_msg) : std::string(due);
          REXLOG_INFO("pdz_squad_orders: {}: the story wins: {}; his {} ends", ManName(level, i), why, Name(m.order));
          StoryTakes(ctx, base, level, i, task);
          EndOrder(ctx, base, level, i, task, "the story wins", false);
        }
        m.story_msg = -1;
      }
      // a SEARCH taken off queues a fresh DEFAULT: swept for a few seconds after STORM's AI came off (Mon 30 Nov,
      // cross job: and at any time while a DEFAULT of ours may be left on him, unless Rare has turned the squad on Jo
      // or handed the Bridge's first squad to its own AI)
      const bool rare_ai = (level == kOutpost && Bit(base, task + kOutBits, 26)) ||
                           (FirstSquad(base, level, task) && (L32(base, task + kBriABits) & (1u << 0x15)));
      if (!m.storm_ai && !rare_ai && (now < m.unstorm_until || (any_order && m.ever_default)))
      {
        if (const int n = RemoveStormAi(ctx, base, m.character, task))
        {
          REXLOG_INFO("pdz_squad_orders: {}: {} layer(s) of Rare's ordinary AI left after STORM: marked finished / removed", ManName(level, i), n);
        }
      }
      if (m.order != Order::kStorm)
      {
        continue;
      }
      const bool allowed = Allowed(base, level, task, m);
      const bool first = FirstSquad(base, level, task);
      // (Tue 1 Dec) STORM's bound forward in a fight (pdz_squad_storm_bound_Tue01Dec): every level part, before the rest
      if (!allowed && (m.bound_w || m.bound_asked_at >= 0.0f))
      {
        BoundAbort(ctx, base, level, i, "Rare's script has him (a scripted step)");
      }
      if (allowed && BoundTick(ctx, base, level, i, task))
      {
        continue;
      }
      if (REXCVAR_GET(pdz_squad_storm_context_Mon30Nov) && (level == kOutpost || (level == kBridge && L32(base, task) == kBriTaskA)))
      {
        // (night2) STORM at the enemies near Jo, then Rare's next stage: Outpost, the Bridge's Jonathan and first squad
        if (!allowed)
        {
          if (m.storm_ai && !first)
          {
            EndStormAi(ctx, base, level, i, task, "a story step is due");
          }
        }
        else if (REXCVAR_GET(pdz_squad_storm_move_Mon30Nov))
        {
          StormContextTick(ctx, base, level, i, task);
        }
        continue;
      }
      if (m.storm_ai && !first && (!allowed || !REXCVAR_GET(pdz_squad_storm_fight_ai_Mon30Nov)))
      {
        EndStormAi(ctx, base, level, i, task, !allowed ? "a story step is due" : "switched off");
        continue;
      }
      if (!allowed || first || !REXCVAR_GET(pdz_squad_storm_move_Mon30Nov) || (level == kBridge && L32(base, task) == kBriTaskA))
      {
        continue;
      }
      const uint32_t target = L32(base, m.character + kTarget);
      const bool has_target = Alive(base, target);
      if (has_target)
      {
        m.storm_target_at = now;
      }
      if (REXCVAR_GET(pdz_squad_storm_fight_ai_Mon30Nov))
      {
        if (has_target && !m.storm_ai)
        {
          m.storm_default = PushDefault(ctx, base, m.character);
          m.storm_ai = m.storm_default != 0;
          m.ever_default = m.ever_default || m.storm_ai;
          REXLOG_INFO("pdz_squad_orders: {}: STORM in a fight: Rare's ordinary guard AI (DEFAULT {:08X}) on top of his task: Rare's own "
                      "combat advance on target {:08X}",
                      ManName(level, i), m.storm_default, target);
          continue;
        }
        if (m.storm_ai && now - m.storm_target_at > 6.0f)
        {
          EndStormAi(ctx, base, level, i, task, "no target for 6 s");
          m.storm_pick_at = -1e9f;
        }
      }
      if (!m.storm_ai && now - m.storm_pick_at >= 4.0f)
      {
        m.storm_pick_at = now;
        StormPick(ctx, base, level, i, task);
      }
    }
    if (!REXCVAR_GET(pdz_squad_story_release_Mon30Nov) || !jo)
    {
      return;
    }
    const float jx = LF(base, jo + kPosition), jy = LF(base, jo + kPosition + 4), jz = LF(base, jo + kPosition + 8);
    if (level == kBridge && g.count > 0 && Alive(base, g.men[0].character))
    {
      // Jonathan must never stay held once Jo heads for door 11: the 7/28 box at x = -3030 (level flag word 0 bit
      // 0x01000000), or Jo past x = -4000 on the approach (z 11000 to 15300). Case 10 (his run, flag bit 0x40000000)
      // not yet come.
      Man &jon = g.men[0];
      const uint32_t flags = L32(base, g.script + 0xA14);
      const uint32_t w0 = Ok(base, flags, 4) ? L32(base, flags) : 0;
      const bool approach = (w0 & 0x01000000u) || (jx > -4000.0f && jx < -300.0f && jz > 11000.0f && jz < 15300.0f);
      const bool ran = (w0 & 0x40000000u) != 0;
      if (approach && !ran && !jon.story_released)
      {
        jon.story_released = true;
        const uint32_t task = TaskOf(base, level, jon.character);
        if (jon.order != Order::kNone)
        {
          EndOrder(ctx, base, level, 0, task, "the story: Jo heads for door 11");
        }
        SayAdvance(ctx, base, level, "door 11");
      }
      if (jon.story_released && !ran && !g.bridge_caught && Dist(base, jon.character, jo) > 3000.0f && !SeenMan(ctx, base, jon.character))
      {
        // Rare's catch-up move to his button pad 0x9AA, then the plane's own level message 8/10 (case 10: his run)
        const uint32_t pad = PadNumber(ctx, base, 0x9AA);
        const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
        const uint32_t manager = Ok(base, a + 0x2D8, 4) ? L32(base, a + 0x2D8) : 0;
        const uint32_t s = Scratch();
        if (pad && Ok(base, manager, 0x80) && s)
        {
          g.bridge_caught = true;
          const float was = Dist(base, jon.character, jo) / 100.0f;
          TeleportToPad(ctx, base, jon.character, pad);
          base[s + 60] = 0;
          base[s + 61] = 8;
          base[s + 62] = 10;
          base[s + 63] = 0;
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = manager;
          frame.ctx.r4.u64 = 0;
          frame.ctx.r5.u64 = 0;
          frame.ctx.r6.u64 = 0;
          frame.ctx.r7.u64 = s + 60;
          sub_8214E520(frame.ctx, base);
          REXLOG_INFO("pdz_squad_orders: the Bridge: Jonathan was {:.0f} m behind and out of every player's view: Rare's catch-up move to "
                      "his door 11 button pad 9AA, and the plane's level message 8/10 (his run) sent",
                      was);
        }
      }
    }
    if (level == kOutpost)
    {
      // Jo in the palace courtyard (the door sequence's area): a man held more than 30 m away is released.
      const bool courtyard = jy < -250.0f && jx > 3500.0f && jx < 7800.0f && jz > -8900.0f && jz < -2800.0f;
      for (int i = 0; courtyard && i < g.count; ++i)
      {
        Man &m = g.men[i];
        const bool held = m.order == Order::kCover || m.order == Order::kStorm ||
                          (m.order == Order::kFollow && REXCVAR_GET(pdz_squad_story_any_order_Mon30Nov));
        if (held && Alive(base, m.character) && Dist(base, m.character, jo) > 3000.0f)
        {
          EndOrder(ctx, base, level, i, TaskOf(base, level, m.character), "the story: Jo is in the palace courtyard, the door needs the squad");
          if (i == 0)
          {
            SayAdvance(ctx, base, level, "the palace courtyard");
          }
        }
      }
    }
  }

  // Mon 30 Nov (cross job, pdz_squad_story_any_order_Mon30Nov): a message of the level code to a man's squad task that
  // is a story step: on Outpost every task message below 100 (door sequence, errands, crates, plateau, console, the
  // squad turned on Jo) and the story stages 6, 7, 42; the bridge squad's release. Noted here (inside Rare's message
  // call), acted on in MonTick: his order ends.
  void NoteStory(const uint8_t *base, int level, uint32_t task, uint32_t msg)
  {
    if (g.level != level || !REXCVAR_GET(pdz_squad_story_any_order_Mon30Nov) || !Ok(base, msg, 4) || !Ok(base, task, 0x100) ||
        L32(base, task) != (level == kOutpost ? kOutTask : kBriTaskB) || !pdz::squad::LevelOn(level))
    {
      return;
    }
    const uint8_t id = base[msg + 2], param = base[msg + 3];
    const bool story = level == kOutpost ? (id < 100 || id - 100 == 6 || id - 100 == 7 || id - 100 == 42) : (id >= 100 && param == 0);
    const int i = story ? ManOfTask(base, task) : -1;
    if (i >= 0 && g.men[i].order != Order::kNone)
    {
      g.men[i].story_msg = id;
    }
  }

  // pdz_squad_stick_Mon30Nov: Rare's stage message to a man's squad task (Outpost 8236F6A8, the bridge squad
  // 82297F00). True = held back (Rare's handler not called).
  bool HoldStage(uint8_t *base, int level, uint32_t task, uint32_t msg)
  {
    if (g.level != level || !REXCVAR_GET(pdz_squad_stick_Mon30Nov) || !Ok(base, msg, 4) || !Ok(base, task, 0x100) ||
        L32(base, task) != (level == kOutpost ? kOutTask : kBriTaskB) || !pdz::squad::LevelOn(level))
    {
      return false;
    }
    const uint8_t id = base[msg + 2], param = base[msg + 3];
    if (id < 100)
    {
      return false;
    }
    const int i = ManOfTask(base, task);
    if (i < 0)
    {
      return false;
    }
    Man &m = g.men[i];
    bool pass = (m.order != Order::kCover && m.order != Order::kStorm) || m.paused || !Allowed(base, level, task, m);
    if (level == kOutpost)
    {
      const int n = id - 100;
      pass = pass || n == 6 || n == 7 || n == 42; // story stages (level code only)
    }
    else
    {
      pass = pass || param == 0; // the bridge squad's release (sent once)
    }
    if (pass)
    {
      if (m.has_held && m.order != Order::kNone)
      {
        REXLOG_INFO("pdz_squad_orders: {}: a newer stage of Rare's passes (id {}, param {}): the held one is dropped", ManName(level, i), id, param);
      }
      m.has_held = false;
      return false;
    }
    if (!m.has_held || m.held_msg[2] != id || m.held_msg[3] != param)
    {
      REXLOG_INFO("pdz_squad_orders: {}: Rare's stage message (id {}, param {}) held back: {} sticks", ManName(level, i), id, param, Name(m.order));
    }
    std::memcpy(m.held_msg, base + msg, 4);
    m.has_held = true;
    return true;
  }
} // namespace

REX_HOOK_RAW(sub_8236F6A8)
{
  NoteStory(base, kOutpost, ctx.r3.u32, ctx.r4.u32);
  if (HoldStage(base, kOutpost, ctx.r3.u32, ctx.r4.u32))
  {
    return;
  }
  __imp__sub_8236F6A8(ctx, base);
}
REX_HOOK_RAW(sub_82297F00)
{
  NoteStory(base, kBridge, ctx.r3.u32, ctx.r4.u32);
  if (HoldStage(base, kBridge, ctx.r3.u32, ctx.r4.u32))
  {
    return;
  }
  __imp__sub_82297F00(ctx, base);
}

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
