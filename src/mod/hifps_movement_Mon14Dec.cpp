// Jo's movement at high frame rates (pdz_fix_hifps_movement_Mon14Dec, Mon 14 Dec 2026; GitHub issue #10, the owner's
// spots: the Nightclub dance pit, Rooftops' concrete tunnel, Containment's prison doors).
//
// ROOT CAUSE (step logs of the Nightclub pit at 30 / 60 / 120, the collision report in the developer's notes and the Mon 14 Dec
// hand-over): Rare's player move (sub_82698258) resolves each frame's move with a ground probe (a ray from the higher of
// the previous and target heights + the step allowance down to the target) and a wall sweep (a sphere that slides along
// what it meets). Jo gets over a rim or low edge in TWO frames: one frame's sweep slides her up the edge's slope by an
// amount that grows with how deep that frame's move pushes into it, then the next frame's probe, cast from that lifted
// height + the step allowance, reaches the top. Rare tuned this at 30 fps: a run frame is 15-20 cm, the sweep lifts her
// 10 cm (the pit: 27.8 -> 38.0), the probe finds the rim top 53 cm up and she is out. At 120 a frame is 3-5 cm: each
// sweep lifts her 1-2 cm, the next probe puts her feet back on the pit floor, her speed bleeds away against the slope
// (the speed is read back from the achieved move) and she never rises past 35 cm: stuck. The per-frame quantity is the
// move size the sweep and the probe see; the 1.0.5 carry (pdz_fix_ramp_step: the blocked part carried, the sweep started
// from 1/30 s back) does not give the depth into the slope that the lift needs (its 120 fps pit run stays stuck).
//
// THE FIX: above 30 fps the player's move runs at Rare's own 30 Hz (the whole move, with 1/30 s as its dt, from the
// time saved up), and the drawn position is set every frame between the last two results. The look and aim are not in
// this move and stay per frame; the yaw keeps turning every frame. Cost: one 1/30 s step of movement delay (the shown
// position is the simulation's previous step to the latest one). This is the "fixed 30 Hz, interpolated" option, taken
// because a per-frame rule cannot give the sweep Rare's depth into an edge without moving her ahead of her input.
// LEAD (pdz_hifps_movement_lead_Mon14Dec, default on): the 9 Nov design ran each step at the END of its 1/30 s and drew
// her between the last two results, a whole step behind (4-7 frames from stick to movement at 120). Lead runs the step
// at the START of its 1/30 s with the stick read then, and draws her moving from the previous result to the new one
// over that 1/30 s: what is drawn at the end of the 1/30 s is the step's own result, at the same time a per-frame move
// would show it. The cost left is that the stick is read once per 1/30 s (0-3 frames at 120, 0-1 at 60).
// Ported from the parked fix-player-collision-30hz branch (1dd028a, 9 Nov; round-3 runs: the Subway ramp run, stairs,
// steps and kerb as at 30 fps); in 1.0.5 the move also carries pdz_fix_move_stop_Mon30Nov (move_stop_Mon30Nov.cpp), so
// every call of Rare's move here goes through pdz::movestop::Move.
//
// (The parked branch's notes follow.)
// (9 Nov 2026, pdz_fix_player_collision_30hz)
//
// Why (the collision report, "Subway ramp"): whether Jo gets over the low edge at the foot of Subway's
// end-train ramp depends on how far one frame's move carries her while the wall sweep has lifted her, because the
// ground probe puts her feet back on the track bed every frame. Rare tuned that at 30 fps (a 1/30 s move per frame);
// at 60 / 120 each frame's move is a half or a quarter of it and she stalls. The per-frame carry of pdz_fix_ramp_step
// (player_move.cpp) treats the symptom at the sweep; this switch removes the cause: the whole ground move runs at
// Rare's rate.
//
// What runs at 30 Hz: sub_82698258(character, mover, f1 = dt), the player's move, called once per frame by the mover
// update sub_82697088 (which player_move.cpp hooks; a function can carry only one hook, so this file hooks the move
// itself). The mover update has two move routines: sub_82697B88 for animation-driven characters (root motion from the
// animation; chosen when sub_82698A70(character) or the character's +948 / +950 flags say so) and sub_82698258 for
// velocity-driven ones, the local human player included (the first version of this file hooked sub_82697B88 and
// never saw the player). sub_82698258 does, in this order (generated code, perfectdarkzerorecomp_recomp.*.cpp):
//   - copies the position (mover +360) to the previous position (mover +76; sub_82518AD8);
//   - the controller's shaping of the local velocity (mover +328..336, via sub_82698FB0 / sub_82695838) and, airborne,
//     gravity: vy += -1177.2 * dt (820F0000 - 19228);
//   - yaw (mover +320) += yaw rate (+352) * dt, wrapped (sub_82703490); +428 likewise;
//   - target = position + rotate(yaw) * local velocity * dt (sub_82156340);
//   - the Havok phantom follows the target (sub_825DBEA0), then the resolve sub_8269C580(character, type,
//     &previous): the ground probe sub_8269CEF0 and the wall sweep sub_8269C8F0 -> sub_8269EE40 -> sub_8225E518;
//     sub_8269CD70, sub_8269CAE0;
//   - the velocity feedback: local velocity = rotate back(achieved) / dt (vy clipped on the ground), +88..108 from
//     (resolved - previous) and its change.
// Every term that depends on the frame length is inside it, so calling it once per 1/30 s of game time with that
// 1/30 s as dt is Rare's own 30 fps move: the gravity drop, the acceleration shaping, the probe's reach, the sweep's
// move size and the velocity feedback all see Rare's dt. The yaw is the exception: it must not turn in 1/30 s steps,
// so on the skipped frames this file adds yaw rate * dt to +320 and +428 itself, and after a step it replaces the
// step's yaw rate * 1/30 by yaw rate * this frame's dt (the move direction was built from the yaw before the step, as
// in Rare's code). The mover update around the move (landing / airborne flags, timers, the knock-back impulse at
// +504..516, the push accumulator at +372) keeps running every frame as before. Look and aim are not in this function
// and are untouched.
//
// Between steps the position (mover +360: the resolve writes it through the controller's state object, (mover +320)
// +40 = +360, sub_82215ED8 / sub_82151210) is set each frame to a point between the last two step results, so the
// drawn Jo, her camera and her gun (which follow the position) move smoothly: shown = prev + (latest - prev) * (time
// since the step / the step), the drawn position being the simulation's position 1/30 s ago. Interpolation was chosen
// over extrapolate-and-snap because it never shows a position Rare's collision did not produce (no snaps back out of
// a wall at the step). Cost: the movement on screen lags the simulation by one 1/30 s step. The character's root
// transform (what is drawn, and what the view base character +48 follows) is moved to the shown position every frame
// through Rare's own getter / setter (ShowAt below); the move sets it only on step frames. Input to movement, from
// the first frame of a group to the frame the step is fully shown: 2-3 frames at 60 (33-50 ms, the 60 fps build
// without the switch: 1), 4-7 frames at 120 (33-58 ms; without: 1); against the Xbox at 30 fps: + one frame of 33 ms.
//
// The step: game time (the f1 dt the mover is given; the same clock pdz_sp_60_levels and 120 run on) is added up; when
// it reaches 1/30 s (within 0.1 ms) the move runs with exactly 1/30 s and the remainder carries, so 60 steps every
// second frame, 120 every fourth, odd rates alternate (75 fps: 3, 2, 3, ...). A frame of 1/30 s or longer (a hitch, or
// 30 fps) runs the move at once with all the time saved up, as Rare's variable step does; 8 such frames in a row =
// the game runs at 30 fps or below: the switch disengages and nothing is changed until the frames get short again.
// Disengaged also (Rare's per-frame move, with the saved-up time flushed into one last step first): the player is in a
// hovercraft / jetpack / turret (controller context, participant +1688, != 0), a cutscene plays (kGame +68 -> +12 ==
// 3), or the switch is turned off. Re-synced (prev = latest = the position found, time dropped):
// the position was changed by something other than this file since the last frame (a warp, pdz_test_warp included,
// a scripted move, Havok pushing the proxy, the knock-back impulse: anything over 0.05 cm), or the move was not
// called for 0.25 s (a vehicle, death, a level change). One slot per mover (4): every local human player (Counter-Op
// player 2, split screen) gets its own cadence; bots and guards are other classes and untouched.
//
// pdz_hifps_movement_log_Mon14Dec (default off): one line per step (the time stepped and the frames it covered, the yaw,
// the position before / after, the achieved move and speed, dy, the interpolation fraction shown this
// frame) and one line at each engage / disengage / re-sync. The probe's ground height and the sweep's removal are
// not visible from this file (those hooks are player_move.cpp's): run pdz_step_log alongside; its line on a step
// frame carries them (and its "intended" is this step's whole move).
//
// Not proven before the runs: that character +48 (the view's base) is refreshed from mover +360 after this hook in
// the same frame (the log of player_move.cpp shows them equal within a frame, so it is expected); that the yaw rate at
// +352 is the only per-frame turn input of this routine for a first-person player (the step log of a run with the
// switch on shows whether the view turns smoothly); what the Havok character proxy does with a position that moves a
// 1/30 s step at a time; the landing / airborne flags the mover update sets around a move that did not run this frame.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include "hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)

#include <rex/system/kernel_state.h> // REX_KERNEL_MEMORY: 64 bytes of guest scratch for the root transform

#include "level_only_Wed30Dec.h" // (Wed 30 Dec) the fix runs on the levels it was made for
#include "render/game_pace.h" // EffectiveHz (off when paced at 30 or below; log lines)
#include "guest_readable_Sat21Nov.h" // (Thu 24 Dec) pdz::guestmem::Ok for the watch lines' pointer reads (cached, no OS call a frame)

// (Sun 20 Dec, the owner: "it's our bug") on in Restored and in Original alike: not a row of the gameplay preset.
REXCVAR_DEFINE_BOOL(pdz_fix_hifps_movement_levels_Wed30Dec, true, "Gameplay",
                    "(Wed 30 Dec) pdz_fix_hifps_movement_Mon14Dec runs only on the levels it was made for: the Nightclub (the dance "
                    "pit), Rooftops (the concrete tunnel) and the Laboratory (the prison doors). On every other level, and in "
                    "multiplayer, Jo moves as with that switch off: on Trinity Escape the fix stopped the squad following her. "
                    "Off = the fix runs on every level, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fix_hifps_movement_Mon14Dec, true, "Gameplay",
                    "Above 30 fps, Jo's ground movement and collision (the ground check and the wall check) run at Rare's "
                    "own 30 times a second with the time saved up, so rims, edges and steps behave as on the Xbox (the "
                    "Nightclub dance pit, Subway's end-train ramp; GitHub issue #10); her drawn position is smoothed "
                    "between the steps, which adds one 1/30 s step of movement delay (look and aim are not affected). "
                    "Off in vehicles, turrets and cutscenes, and at 30 fps or below. Off = Rare's per-frame move")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_hifps_movement_lead_Mon14Dec, true, "Gameplay",
                    "With pdz_fix_hifps_movement_Mon14Dec: each 1/30 s step runs at the START of its 1/30 s (with the "
                    "stick read then) and Jo is drawn moving towards its result during that 1/30 s, so her drawn "
                    "position is not behind; the stick is read 30 times a second (0-3 frames at 120). Off = the step "
                    "runs at the end of its 1/30 s and she is drawn one step behind (the 9 Nov design)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Sun 20 Dec night, A2; the owner 19:39: the camera turns when mounting and dismounting ladders, "a bug fixed a while ago") The ladder's mount,
// climb and dismount are Rare's animated moves; before f55 this fix was off in the owner's builds and they ran Rare's per-frame move. On a ladder
// (mover +412, the ladder Rare's climb is on, set from the mount until the dismount starts) and for 1 s after it is let go, the fix stands
// aside as it does in vehicles and cutscenes.
REXCVAR_DEFINE_BOOL(pdz_hifps_movement_ladder_rare_Sun20Dec, true, "Gameplay",
                    "With pdz_fix_hifps_movement_Mon14Dec: on ladders (getting on, climbing, getting off) Jo moves by Rare's own per-frame code, as "
                    "before the fix. false = the fix also runs on ladders")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_jo_watch_log_Thu24Dec, true, "Diagnostics",
                    "Log lines about where Jo is, on by default, none of them every frame: a move of more than 1.5 m in one frame or "
                    "while leaving cover, a fall of more than 2.5 m, her height changing while she stands still (a lift or platform "
                    "under her), the 30 Hz movement fix coming on, standing aside and re-syncing, and on Datacore the level "
                    "script's state words and its lifts when they change. No behaviour change")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_hifps_movement_log_Mon14Dec, false, "Diagnostics",
                    "Log the player's 30 Hz movement steps (pdz_fix_hifps_movement_Mon14Dec): time and frames per step, "
                    "the move, the position before / after, the interpolation fraction, and when the switch engages, "
                    "disengages or re-syncs")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Tue 15 Dec, the repair) THE YAW. The look's left / right turn goes through the move: the controller writes the
// turn rate into the mover's input every frame (+372..+384; +384 is the yaw rate, used only while +620 is set), Rare's
// move copies it into +352 at its start and turns: yaw (+320) = wrap(yaw + rate * dt), +428 likewise, and the view yaw
// (character +0x1670) takes the turn the move made that frame. Monday's code read the rate from +352 BEFORE the move,
// i.e. the rate of the last 1/30 s step: on the skipped frames the yaw turned by a rate up to 3 frames old, and on a
// step frame "old rate * (1/30 - dt)" was taken off a yaw that Rare had turned by the NEW rate * 1/30. In a steady
// turn old = new and nothing shows; when the right stick is let go the view ran on for up to 3 frames and snapped back
// at the next step (run mv2_d1: 0.38 degrees at a slow turn; the owner, 14 Dec 20:20: the view judders on release). Now
// every frame, step or not, turns exactly as Rare's move would have with this frame's dt: the rate is this frame's
// input, the sum and the wrap are Rare's own (sub_82703490), from the yaw as it stood before the hook. Pitch never
// went through the move. 0 = Monday's behaviour (to compare).
REXCVAR_DEFINE_BOOL(pdz_hifps_movement_yaw_Tue15Dec, true, "Gameplay",
                    "With pdz_fix_hifps_movement_Mon14Dec: Jo's body turn is worked out every frame exactly as Rare's "
                    "own move does it (this frame's turn rate, this frame's length), so look and aim are the same as "
                    "with the fix off. Off = Monday's version (the turn rate read once per 1/30 s: the view judders "
                    "when the right stick is let go)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Tue 15 Dec, the repair) THE TOUCH TEST. After its collision step Rare's move asks "what is Jo touching":
// sub_8269CAE0(character) lists what overlaps her body volume (the Havok phantom, character +452) plus the contacts
// saved up at +7964, picks the nearest, and calls that object's "touched" (vtable +140). A gun on the floor answers
// (sub_825845F8 -> sub_82586238 "can she take it" -> sub_824F7508) by naming itself in her weapon manager (character
// +5780 -> +84) as the gun the change-gun prompt is for; the game clears that every frame; ammunition is picked up
// there too. With the move run once per 1/30 s the test ran on one frame in four at 120 fps: the gun was named on that
// frame and not on the other three (run mv2_d4: on 63 of 249 frames, 125 on/off changes in 2 s; the owner, 14 Dec 20:20:
// the change-gun prompt flickers), and the body volume stood at the step's result on step frames and at the drawn
// position on the others. Now the test is left out of the 1/30 s step and run by this file on EVERY frame, as with
// the fix off, with the body volume at the one position everything else reads that frame (the drawn one: mover +360,
// the root transform, character +48). 0 = Monday's behaviour (to compare).
REXCVAR_DEFINE_BOOL(pdz_hifps_movement_touch_Tue15Dec, true, "Gameplay",
                    "With pdz_fix_hifps_movement_Mon14Dec: Rare's 'what is Jo touching' test (pick-ups, the change-gun "
                    "prompt) runs every frame at the position she is drawn at, as with the fix off. Off = Monday's "
                    "version (the test once per 1/30 s: the change-gun prompt flickers)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Tue 15 Dec) TESTING TOOL for the repair's proof runs, read only while pdz_hifps_frame_log_Tue15Dec is on.
REXCVAR_DEFINE_STRING(pdz_test_warp_to_gun_Tue15Dec, "", "Testing",
                      "TESTING TOOL (with pdz_hifps_frame_log_Tue15Dec): \"distance angle\" (cm, degrees): sets "
                      "pdz_test_warp to a place that far from the nearest gun a guard has dropped (Subway's "
                      "guards; else the nearest thing to pick up), on that bearing from it, facing it. Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_hifps_frame_log_Tue15Dec, false, "Diagnostics",
                    "Log only (Tue 15 Dec): one 'pdz_hifps_frame:' line per frame of the player's move, with the fix on "
                    "or off: frame length, step or skipped frame, the body yaw before / after, the turn rate, the view "
                    "yaw / pitch, the rendered camera's yaw / pitch, the positions, the prompts and pick-up tests asked "
                    "since the last line, and the gun the change-gun prompt is for before / after the move")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82698258); // the player's move (character, mover, f1 = dt): velocity, yaw, target, probe, sweep
namespace pdz::movestop
{
  void Move(PPCContext &ctx, uint8_t *base); // move_stop_Mon30Nov.cpp: Rare's move with pdz_fix_move_stop_Mon30Nov around it
}
REX_EXTERN(sub_82518580); // player vtable +16: the character's root transform (character, &4x4 out; translation at +48)
REX_EXTERN(__imp__sub_8269CAE0); // Rare's "what is the character touching" (character), called by the move
REX_EXTERN(sub_825DBEA0);        // the Havok phantom to a position (phantom, &position, 0, 0), as the move calls it
REX_EXTERN(sub_82703490); // Rare's angle wrap (f1 -> f1), as the move uses it for +320 and +428
REX_EXTERN(sub_82518650); // player vtable +12: set the root transform (character, &4x4): the animation's root, the bone
                          // caches; the move calls it with its result, and the view base (character +48) follows it

namespace
{
  constexpr uint32_t kHumanVtable = 0x820C7DE0;          // TU3's player class (local humans; bots are other classes)
  constexpr uint32_t kCharacterType = 12;                // logged only (not the type: see the hook)
  constexpr uint32_t kCharacterParticipant = 6560;       // -> participant (mouse_look.cpp, mnk_layout.cpp)
  constexpr uint32_t kParticipantController = 1680;      // Rare's controller object, embedded
  constexpr uint32_t kControllerContext = 8;             // 0 on foot, 2 hovercraft, 4 jetpack, 6 turret (mnk_layout.cpp)
  constexpr uint32_t kMoverPosition = 360;               // the position the move works on ((mover +320) +40)
  constexpr uint32_t kGame = 0x82D6BFD8;                 // +68 -> the cutscene player (counter_op.cpp InCutscene)
  constexpr uint32_t kMoverYaw = 320;                    // yaw (radians), += yaw rate * dt in the move
  constexpr uint32_t kMoverYawRate = 352;                // yaw rate (radians / s)
  constexpr uint32_t kMoverYaw2 = 428;                   // a second angle integrated from the same rate
  constexpr uint32_t kMoverInput = 372;                  // the mover's input: velocity x y z, +12 the yaw rate
  constexpr uint32_t kMoverInputOn = 620;                // a byte: 0 = the move takes zeros in place of the input
  constexpr uint32_t kViewYaw = 0x1670, kViewPitch = 0x1674; // the character's view angles (degrees; the pad turns them)
  constexpr uint32_t kViews = 0x82D69048, kViewEye = 948, kViewTarget = 972; // the rendered camera (audioscope_fixes)

  constexpr double kStep = 1.0 / 30.0;  // Rare's frame
  constexpr double kStepEps = 1e-4;     // 0.1 ms: two 1/60 or four 1/120 frames add up to 1/30 within float rounding
  constexpr float kExternalMove = 0.05f; // cm: the position changed by something other than this file
  constexpr double kGapSeconds = 0.25;   // no move update for this long = a fresh start
  constexpr int kSlowFramesOff = 8;      // this many frames of 1/30 s or longer in a row = 30 fps or below: off

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LoadF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = Load32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  void StoreF(uint8_t *base, uint32_t a, float f)
  {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  }
  bool IsGuestPointer(uint32_t a) { return a >= 0x00010000u && a < 0xFFFF0000u; }
  struct V3
  {
    float x = 0, y = 0, z = 0;
  };
  V3 LoadV(const uint8_t *base, uint32_t a) { return {LoadF(base, a), LoadF(base, a + 4), LoadF(base, a + 8)}; }
  void StoreV(uint8_t *base, uint32_t a, const V3 &v)
  {
    StoreF(base, a, v.x);
    StoreF(base, a + 4, v.y);
    StoreF(base, a + 8, v.z);
  }
  float Horizontal(const V3 &a, const V3 &b) { return std::hypot(b.x - a.x, b.z - a.z); }
  float Distance(const V3 &a, const V3 &b) { return std::hypot(Horizontal(a, b), b.y - a.y); }
  V3 Lerp(const V3 &a, const V3 &b, float t)
  {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
  }

  using Clock = std::chrono::steady_clock;
  thread_local bool t_in_step = false;

  bool YawPerFrame() { return REXCVAR_GET(pdz_hifps_movement_yaw_Tue15Dec); }
  bool FrameLog() { return REXCVAR_GET(pdz_hifps_frame_log_Tue15Dec); }
  bool TouchPerFrame() { return REXCVAR_GET(pdz_hifps_movement_touch_Tue15Dec); }

  // The turn rate Rare's move would use this frame (what it copies into +352 at its start)
  float InputYawRate(const uint8_t *base, uint32_t mover)
  {
    return base[mover + kMoverInputOn] ? LoadF(base, mover + kMoverInput + 12) : 0.0f;
  }
  // Rare's own turn of one angle over dt: float(rate * dt + angle) (the move's fmadds), then its wrap
  float RareTurn(PPCContext &ctx, uint8_t *base, float angle, float rate, double dt)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.f1.f64 = double(float(std::fma(double(rate), dt, double(angle))));
    sub_82703490(frame.ctx, base);
    return float(frame.ctx.f1.f64);
  }

  // ---- pdz_hifps_frame_log_Tue15Dec (log only)
  struct Seen
  {
    uint32_t lr = 0, a = 0, b = 0, c = 0;
  };
  Seen g_prompts[6], g_pickups[6];
  uint32_t g_prompt_n = 0, g_pickup_n = 0;
  uint64_t g_log_frames = 0;
  struct Pre
  {
    float yaw = 0, yaw2 = 0, rate = 0;
    uint32_t inv[5] = {};
  };
  // The character's weapon manager (character +5780): +80 = the gun at her feet that the change-gun prompt is for
  // (sub_824F7508, from the gun's "touched"), +84 / +88 beside it, +100 / +104 moved along by the touch test
  void ReadInv(const uint8_t *base, uint32_t character, uint32_t out[5])
  {
    const uint32_t inv = Load32(base, character + 5780);
    const bool ok = IsGuestPointer(inv) && inv < 0xFFFF0000u - 128;
    constexpr uint32_t kAt[5] = {80, 84, 88, 100, 104};
    for (int i = 0; i < 5; ++i)
    {
      out[i] = ok ? Load32(base, inv + kAt[i]) : 0;
    }
  }
  void FrameLine(const uint8_t *base, uint32_t character, uint32_t mover, double dt, const char *tag, const Pre &pre)
  {
    ++g_log_frames;
    float cy = 0, cp = 0;
    const uint32_t view = Load32(base, kViews);
    if (IsGuestPointer(view) && view < 0xFFFF0000u - 1024)
    {
      const V3 eye = LoadV(base, view + kViewEye), at = LoadV(base, view + kViewTarget);
      const float dx = at.x - eye.x, dy = at.y - eye.y, dz = at.z - eye.z;
      cy = std::atan2(dx, dz) * 57.29578f;
      cp = std::atan2(dy, std::hypot(dx, dz)) * 57.29578f;
    }
    std::string pr, pk;
    for (uint32_t i = 0; i < std::min<uint32_t>(g_prompt_n, 6); ++i)
    {
      pr += fmt::format(" {:08X}:{}:{:X}:{}", g_prompts[i].lr, g_prompts[i].a, g_prompts[i].b, g_prompts[i].c);
    }
    for (uint32_t i = 0; i < std::min<uint32_t>(g_pickup_n, 6); ++i)
    {
      pk += fmt::format(" {:08X}:{:08X}:{:08X}", g_pickups[i].lr, g_pickups[i].a, g_pickups[i].b);
    }
    const V3 pos = LoadV(base, mover + kMoverPosition), root = LoadV(base, character + 48);
    uint32_t now[5];
    ReadInv(base, character, now);
    REXLOG_INFO("pdz_hifps_frame: n {} dt {:.5f} tag {} | myaw {:.6f} {:.6f} y2 {:.6f} {:.6f} rate {:.5f} {:.5f} in {:.5f} on {} | "
                "view {:.5f} {:.5f} | cam {:.4f} {:.4f} | pos {:.3f} {:.3f} {:.3f} | root {:.3f} {:.3f} {:.3f} | prio {} prop {:08X} | "
                "prompts {}{} | pickups {}{} | inv {:X} {:X} {:X} {:X} {:X} > {:X} {:X} {:X} {:X} {:X}",
                g_log_frames, dt, tag, pre.yaw, LoadF(base, mover + kMoverYaw), pre.yaw2, LoadF(base, mover + kMoverYaw2), pre.rate,
                LoadF(base, mover + kMoverYawRate), LoadF(base, mover + kMoverInput + 12), int(base[mover + kMoverInputOn]),
                LoadF(base, character + kViewYaw), LoadF(base, character + kViewPitch), cy, cp, pos.x, pos.y, pos.z, root.x, root.y,
                root.z, int32_t(Load32(base, character + 0x1A28)), Load32(base, character + 0x1A30), g_prompt_n, pr, g_pickup_n, pk, pre.inv[0], pre.inv[1], pre.inv[2],
                pre.inv[3], pre.inv[4], now[0], now[1], now[2], now[3], now[4]);
    g_prompt_n = g_pickup_n = 0;
  }

  struct State
  {
    uint32_t mover = 0, character = 0;
    bool engaged = false;
    V3 prev, latest, shown; // the last two step results; what this file last wrote to the position
    double acc = 0.0;       // game time since the last step (s)
    double step_dt = kStep; // the last step's dt
    int pending_frames = 0; // the frames skipped since the last step
    int slow_frames = 0;    // frames of 1/30 s or longer in a row
    bool resynced = false;  // the previous frame re-synced (log each run of re-syncs once)
    int run_n = 0;          // (Thu 24 Dec, always-on line) the run of re-syncs now under way: frames, cm moved by something else
    float run_cm = 0.0f, run_first = 0.0f;
    V3 run_from;
    Clock::time_point run_start{};
    uint64_t steps = 0, frames = 0, resyncs = 0;
    Clock::time_point last{};
  };
  State g_states[4];
  int g_engaged = 0; // slots engaged (the off path only looks at the slots while this is > 0)

  bool Log() { return REXCVAR_GET(pdz_hifps_movement_log_Mon14Dec); }

  // (Thu 24 Dec) the always-on lines: at most `most` of one kind in any 10 s; what was left out is counted into the next line
  bool Watch() { return REXCVAR_GET(pdz_jo_watch_log_Thu24Dec); }
} // namespace
bool PdzJoWatchOn_Thu24Dec() { return REXCVAR_GET(pdz_jo_watch_log_Thu24Dec); } // (counter_op_triggers.cpp: the level messages)
namespace
{
  struct Limit
  {
    Clock::time_point start{};
    int n = 0, left_out = 0;
    bool Take(int most)
    {
      const Clock::time_point now = Clock::now();
      if (now - start > std::chrono::seconds(10))
      {
        start = now;
        n = 0;
      }
      if (n >= most)
      {
        ++left_out;
        return false;
      }
      ++n;
      return true;
    }
    std::string More()
    {
      const int k = left_out;
      left_out = 0;
      return k ? fmt::format(" ({} more line(s) of this kind left out before this one)", k) : std::string();
    }
  };
  Limit g_limit_fix, g_limit_run;
  void RunLine(State &s, const V3 &now_at)
  {
    if (s.run_n > 0 && Watch() && g_limit_run.Take(8))
    {
      REXLOG_INFO("pdz_watch: movement fix: something else moved Jo in {} frame(s) in a row over {:.2f} s ({:.1f} cm in all, {:.1f} cm in "
                  "the first): from ({:.0f} {:.0f} {:.0f}) to ({:.0f} {:.0f} {:.0f}); the fix started again from her new place each "
                  "time{}",
                  s.run_n, std::chrono::duration<double>(Clock::now() - s.run_start).count(), s.run_cm, s.run_first, s.run_from.x, s.run_from.y,
                  s.run_from.z, now_at.x, now_at.y, now_at.z, g_limit_run.More());
    }
    s.run_n = 0;
    s.run_cm = s.run_first = 0.0f;
  }

  State &SlotFor(uint32_t mover)
  {
    State *free = nullptr, *oldest = &g_states[0];
    for (State &s : g_states)
    {
      if (s.mover == mover)
      {
        return s;
      }
      if (!s.engaged && !free)
      {
        free = &s;
      }
      if (s.last < oldest->last)
      {
        oldest = &s;
      }
    }
    State &s = free ? *free : *oldest;
    if (s.engaged)
    {
      --g_engaged;
    }
    s = State{};
    s.mover = mover;
    return s;
  }

  void Engage(State &s, uint32_t character, const V3 &pos, double dt)
  {
    s.character = character;
    s.prev = s.latest = s.shown = pos;
    s.acc = 0.0;
    s.step_dt = kStep;
    s.pending_frames = 0;
    s.slow_frames = 0;
    s.resynced = false;
    if (!s.engaged)
    {
      s.engaged = true;
      ++g_engaged;
      if (Watch() && g_limit_fix.Take(6))
      {
        REXLOG_INFO("pdz_watch: movement fix ON (Jo's move in 1/30 s steps) at ({:.0f} {:.0f} {:.0f}), frame {:.1f} ms{}", pos.x, pos.y, pos.z,
                    dt * 1000.0, g_limit_fix.More());
      }
      if (Log())
      {
        REXLOG_INFO("pdz_hifps_move: engaged: mover {:08X} character {:08X} at ({:.2f}, {:.2f}, {:.2f}), frame dt {:.5f} "
                    "({} Hz paced), step {:.5f} s",
                    s.mover, character, pos.x, pos.y, pos.z, dt, pdz::pace::EffectiveHz(), kStep);
      }
    }
  }

  // (Sun 20 Dec night, A2) on a ladder (mover +412 set) or within 1 s of leaving one
  bool OnLadderOrLeaving(const uint8_t *base, uint32_t mover)
  {
    static std::chrono::steady_clock::time_point s_left{};
    static uint32_t s_mover = 0;
    const uint32_t ladder = Load32(base, mover + 412);
    const auto now = std::chrono::steady_clock::now();
    if (ladder != 0)
    {
      s_mover = mover;
      s_left = now;
      return true;
    }
    return s_mover == mover && now - s_left < std::chrono::milliseconds(1000);
  }
  void Disengage(State &s, const char *why)
  {
    if (!s.engaged)
    {
      return;
    }
    s.engaged = false;
    --g_engaged;
    RunLine(s, s.shown);
    if (Watch() && g_limit_fix.Take(6))
    {
      REXLOG_INFO("pdz_watch: movement fix STANDS ASIDE (Rare's own move every frame): {}; at ({:.0f} {:.0f} {:.0f}); it had run {} steps "
                  "over {} frames with {} fresh start(s){}",
                  why, s.shown.x, s.shown.y, s.shown.z, s.steps, s.frames, s.resyncs, g_limit_fix.More());
    }
    if (Log())
    {
      REXLOG_INFO("pdz_hifps_move: off: {} (mover {:08X}, {} steps over {} frames, {} re-syncs)", why, s.mover, s.steps,
                  s.frames, s.resyncs);
    }
  }

  // Rare's controller context for a human player: 0 on foot; 2 hovercraft, 4 jetpack, 6 turret, others seen as
  // "not on foot" too. -1 when the participant can't be read (treated as not on foot: the switch stays out).
  int32_t ControllerContext(const uint8_t *base, uint32_t character)
  {
    const uint32_t participant = Load32(base, character + kCharacterParticipant);
    if (!IsGuestPointer(participant) || participant >= 0xFFFF0000u - kParticipantController - 16)
    {
      return -1;
    }
    return int32_t(Load32(base, participant + kParticipantController + kControllerContext));
  }

  bool InCutscene(const uint8_t *base)
  {
    const uint32_t player = Load32(base, kGame + 68);
    return IsGuestPointer(player) && Load32(base, player + 12) == 3;
  }

  // Rare's move once, from the last step's result, over `step` seconds of game time. The yaw's integration inside the
  // move (yaw rate * step) is replaced by this frame's (yaw rate * frame_dt). Leaves the mover's position at the new
  // result (the caller shows what it wants).
  void RunStep(PPCContext &ctx, uint8_t *base, State &s, double step, double frame_dt, const char *tag)
  {
    const uint32_t mover = ctx.r4.u32;
    StoreV(base, mover + kMoverPosition, s.latest);
    const int covered = s.pending_frames + 1;
    const float yaw0 = LoadF(base, mover + kMoverYaw), yaw2_0 = LoadF(base, mover + kMoverYaw2);
    const float rate = LoadF(base, mover + kMoverYawRate);
    ctx.f1.f64 = step;
    t_in_step = true; // (pdz_fix_ramp_step stays out of a 1/30 s step: player_move.cpp)
    pdz::movestop::Move(ctx, base);
    t_in_step = false;
    const float yaw_rare = LoadF(base, mover + kMoverYaw);
    if (YawPerFrame())
    {
      // (Tue 15 Dec) this frame's turn exactly as Rare's move makes it with this frame's dt: from the yaw before the
      // move, by the rate the move has just taken from the input (+352 now)
      const float used = LoadF(base, mover + kMoverYawRate);
      if (std::isfinite(used))
      {
        StoreF(base, mover + kMoverYaw, RareTurn(ctx, base, yaw0, used, frame_dt));
        StoreF(base, mover + kMoverYaw2, RareTurn(ctx, base, yaw2_0, used, frame_dt));
      }
    }
    else if (std::isfinite(rate) && rate != 0.0f)
    {
      // The move added rate * step (then wrapped); this frame is worth rate * frame_dt. The difference is at most
      // |rate| / 30 s, so no re-wrap is needed (the next step's wrap takes it).
      const float fix = rate * float(frame_dt - step);
      StoreF(base, mover + kMoverYaw, yaw_rare + fix);
      StoreF(base, mover + kMoverYaw2, LoadF(base, mover + kMoverYaw2) + fix);
    }
    s.prev = s.latest;
    s.latest = LoadV(base, mover + kMoverPosition);
    s.step_dt = step;
    s.pending_frames = 0;
    ++s.steps;
    if (Log())
    {
      const float moved = Horizontal(s.prev, s.latest);
      REXLOG_INFO("pdz_hifps_move: step #{} {} dt {:.5f} ({} frames, frame dt {:.5f}) | from ({:.2f}, {:.2f}, {:.2f}) to "
                  "({:.2f}, {:.2f}, {:.2f}) | achieved {:.2f} cm ({:.0f} cm/s) dy {:.2f} | yaw {:.4f} -> {:.4f} (rate "
                  "{:.3f}, Rare's {:.4f}; +428 {:.4f}) | remainder {:.5f} s",
                  s.steps, tag, step, covered, frame_dt, s.prev.x, s.prev.y, s.prev.z, s.latest.x, s.latest.y,
                  s.latest.z, moved, step > 0 ? moved / step : 0.0, s.latest.y - s.prev.y, yaw0,
                  LoadF(base, mover + kMoverYaw), rate, yaw_rare, yaw2_0, std::max(0.0, s.acc - step));
    }
  }

  // A skipped frame: Rare's move doesn't run; the yaw still turns by this frame's rate * dt (the wrap waits for the
  // next step's move).
  void TurnOnly(PPCContext &ctx, uint8_t *base, uint32_t mover, double dt)
  {
    if (YawPerFrame())
    {
      // (Tue 15 Dec) as Rare's move would this frame: the input's rate into +352, the turn and the wrap
      const float used = InputYawRate(base, mover);
      StoreF(base, mover + kMoverYawRate, used);
      if (std::isfinite(used))
      {
        StoreF(base, mover + kMoverYaw, RareTurn(ctx, base, LoadF(base, mover + kMoverYaw), used, dt));
        StoreF(base, mover + kMoverYaw2, RareTurn(ctx, base, LoadF(base, mover + kMoverYaw2), used, dt));
      }
      return;
    }
    const float rate = LoadF(base, mover + kMoverYawRate);
    if (std::isfinite(rate) && rate != 0.0f)
    {
      StoreF(base, mover + kMoverYaw, LoadF(base, mover + kMoverYaw) + rate * float(dt));
      StoreF(base, mover + kMoverYaw2, LoadF(base, mover + kMoverYaw2) + rate * float(dt));
    }
  }

  // The drawn character follows the root transform the move sets (sub_82518650: the animation's root and the bone
  // caches; the view base, character +48, is derived from it), and the move runs only on step frames. So every frame
  // the root transform's translation is set to the shown position through Rare's own getter / setter (vtable +16 /
  // +12), the rotation left as it is. Without this the camera height moved in 1/30 s steps on slopes (first run:
  // 1.5 cm every fourth frame at 120 fps up the ramp).
  uint32_t g_matrix = 0; // 64 bytes of guest memory
  void ShowAt(PPCContext &ctx, uint8_t *base, uint32_t character, const V3 &shown)
  {
    if (!g_matrix)
    {
      g_matrix = REX_KERNEL_MEMORY()->SystemHeapAlloc(64);
      if (!g_matrix)
      {
        return;
      }
    }
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = character;
      frame.ctx.r4.u64 = g_matrix;
      sub_82518580(frame.ctx, base);
    }
    StoreV(base, g_matrix + 48, shown);
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = character;
      frame.ctx.r4.u64 = g_matrix;
      sub_82518650(frame.ctx, base);
    }
  }

  // (Tue 15 Dec) Rare's touch test for this frame, at the drawn position: the body volume is put there the way the
  // move does it, then Rare's own sub_8269CAE0 runs (the hook below keeps it out of the 1/30 s step).
  constexpr uint32_t kCharacterPhantom = 452;
  void TouchNow(PPCContext &ctx, uint8_t *base, uint32_t character, uint32_t mover)
  {
    if (!TouchPerFrame())
    {
      return;
    }
    if (const uint32_t phantom = Load32(base, character + kCharacterPhantom); IsGuestPointer(phantom))
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = phantom;
      frame.ctx.r4.u64 = mover + kMoverPosition;
      frame.ctx.r5.u64 = 0;
      frame.ctx.r6.u64 = 0;
      sub_825DBEA0(frame.ctx, base);
    }
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = character;
    __imp__sub_8269CAE0(frame.ctx, base);
  }

  // (Tue 15 Dec) TESTING TOOL pdz_test_warp_to_gun_Tue15Dec: the nearest gun lying in the level -> pdz_test_warp
  std::string g_gun_applied;
  void WarpToGun(const uint8_t *base, uint32_t character)
  {
    const std::string value = REXCVAR_GET(pdz_test_warp_to_gun_Tue15Dec);
    if (value == g_gun_applied)
    {
      return;
    }
    g_gun_applied = value;
    float dist = 0, angle = 0;
    if (value.empty() || std::sscanf(value.c_str(), "%f %f", &dist, &angle) < 1)
    {
      return;
    }
    const uint32_t world = Load32(base, kGame + 24);
    if (!IsGuestPointer(world) || world >= 0xFFFF0000u - 43220)
    {
      return;
    }
    const uint32_t end = Load32(base, world + 43216);
    // Class 4 = things to pick up. Vtable 820C4EA0 = the Subway guards' gun (parent = the guard while he holds it,
    // 0 once he has dropped it); others seen there: 820C0F10, 820C1910 (placed in the level), 820C2090 (Jo's own, parent
    // = Jo). A guard's dropped gun is preferred, and the one chosen first is kept while it lies there.
    constexpr uint32_t kWeaponVtable = 0x820C4EA0;
    static uint32_t s_gun = 0;
    uint32_t node = Load32(base, world + 43212), best = 0;
    const V3 jo = LoadV(base, character + 48);
    float best_d = 1e30f;
    bool best_weapon = false, kept = false;
    int seen = 0;
    for (int i = 0; IsGuestPointer(node) && node != end && i < 16384; ++i, node = Load32(base, node + 12))
    {
      const uint32_t o = Load32(base, node + 4);
      if (!IsGuestPointer(o) || Load32(base, o + 12) != 4)
      {
        continue;
      }
      const V3 at = LoadV(base, o + 48);
      const float d = Distance(at, jo);
      if (++seen <= 40)
      {
        REXLOG_INFO("pdz_test_warp_to_gun: class 4 object {:08X} vtable {:08X} parent {:08X} flags {:08X} at ({:.1f}, {:.1f}, {:.1f}), "
                    "{:.2f} m", o, Load32(base, o), Load32(base, o + 0x5C), Load32(base, o + 64), at.x, at.y, at.z, d / 100.0f);
      }
      const bool weapon = Load32(base, o) == kWeaponVtable;
      if (Load32(base, o + 0x5C) != 0 || kept || d < 50.0f && o != s_gun)
      {
        continue;
      }
      if (o == s_gun || !best || weapon && !best_weapon || weapon == best_weapon && d < best_d)
      {
        best_d = d;
        best = o;
        best_weapon = weapon;
        kept = o == s_gun;
      }
    }
    if (!best)
    {
      REXLOG_INFO("pdz_test_warp_to_gun: no gun lying in the level ({} class 4 objects)", seen);
      return;
    }
    s_gun = best;
    const V3 gun = LoadV(base, best + 48);
    const float rad = angle / 57.29578f;
    const float x = gun.x + dist * std::sin(rad), z = gun.z + dist * std::cos(rad);
    // facing the gun: the view yaw is atan2(dx, dz) of the view direction, in degrees
    const float yaw = dist > 0.0f ? std::atan2(gun.x - x, gun.z - z) * 57.29578f : 0.0f;
    const std::string warp = fmt::format("{:.1f} {:.1f} {:.1f} {:.1f} 0", x, gun.y + 25.0f, z, yaw);
    REXLOG_INFO("pdz_test_warp_to_gun: gun {:08X} at ({:.1f}, {:.1f}, {:.1f}), {:.2f} m of {} class 4 objects: pdz_test_warp \"{}\"",
                best, gun.x, gun.y, gun.z, best_d / 100.0f, seen, warp);
    rex::cvar::SetFlagByName("pdz_test_warp", warp);
  }
} // namespace

namespace pdz::hifps
{
  // player_move.cpp: pdz_fix_ramp_step's per-frame carry stays out of a 1/30 s step (the step is Rare's 30 fps move)
  bool InStep() { return t_in_step; }
  // (Tue 15 Dec, log only) counter_op_hud.cpp's hook of Rare's "offer a context prompt" and counter_op.cpp's hook of
  // Rare's "can this character pick this item up?" report here while pdz_hifps_frame_log_Tue15Dec is on
  bool FrameLogOn() { return FrameLog(); }
  void NotePrompt(uint32_t lr, uint32_t kind, uint32_t text, uint32_t offered)
  {
    if (g_prompt_n < 6)
    {
      g_prompts[g_prompt_n] = {lr, kind, text, offered};
    }
    ++g_prompt_n;
  }
  void NotePickup(uint32_t lr, uint32_t item, uint32_t answer)
  {
    if (g_pickup_n < 6)
    {
      g_pickups[g_pickup_n] = {lr, item, answer, 0};
    }
    ++g_pickup_n;
  }
} // namespace pdz::hifps

// sub_82698258(r3 = character, r4 = mover, f1 = dt): the player's move. For a local human player with the
// switch on: run once per 1/30 s of game time, the position shown between the steps.
namespace
{
const char *PlayerMove(PPCContext &ctx, uint8_t *base)
{
  const uint32_t character = ctx.r3.u32, mover = ctx.r4.u32;
  const double dt = ctx.f1.f64;
  // The player class by its vtable, as player_move.cpp and counter_op.cpp do (the first version also asked for
  // character +12 == 2 and never engaged: that field is not the type).
  const bool human = IsGuestPointer(character) && IsGuestPointer(mover) && Load32(base, character) == kHumanVtable;
  if (!human)
  {
    pdz::movestop::Move(ctx, base);
    return "other";
  }
  if (Log())
  {
    static uint32_t seen = 0;
    if (seen != character)
    {
      seen = character;
      REXLOG_INFO("pdz_hifps_move: player character {:08X} (+12 = {}), mover {:08X}, frame dt {:.5f}, switch {}", character,
                  Load32(base, character + kCharacterType), mover, dt,
                  REXCVAR_GET(pdz_fix_hifps_movement_Mon14Dec) ? "on" : "off");
    }
  }
  // (Wed 30 Dec) on a level the fix was not made for: the path of "switch off"
  if (!REXCVAR_GET(pdz_fix_hifps_movement_Mon14Dec) ||
      (REXCVAR_GET(pdz_fix_hifps_movement_levels_Wed30Dec) &&
       !pdz::level_only::HifpsMovementLevel(pdz::level_only::CampaignLevel())))
  {
    if (g_engaged > 0)
    {
      for (State &s : g_states)
      {
        Disengage(s, "switch off");
      }
    }
    pdz::movestop::Move(ctx, base);
    return "off";
  }

  State &s = SlotFor(mover);
  const char *why = nullptr;
  if (!(dt > 0.0) || !std::isfinite(dt) || dt > 0.1)
  {
    why = "frame dt out of range";
  }
  else if (ControllerContext(base, character) != 0)
  {
    why = "in a vehicle / turret (controller context != 0)";
  }
  else if (InCutscene(base))
  {
    why = "cutscene";
  }
  else if (REXCVAR_GET(pdz_hifps_movement_ladder_rare_Sun20Dec) && OnLadderOrLeaving(base, mover))
  {
    why = "on a ladder (mount, climb, dismount: Rare's own per-frame move)";
  }
  else if (pdz::pace::EffectiveHz() <= 31)
  {
    why = "paced at 30 fps or below"; // (Mon 14 Dec: at 30 the frames are 1/30 s +- jitter, so the frame-count test
                                      // below never tripped and the switch ran its steps at 30 fps)
  }
  else if (dt >= kStep - kStepEps && ++s.slow_frames >= kSlowFramesOff)
  {
    why = "30 fps or below (8 frames of 1/30 s or longer)";
  }
  if (why)
  {
    if (s.engaged)
    {
      // The position was moved by something else since the last frame (Rare's teleport sub_825AD148 -> sub_825DA540
      // sets it and then runs this move once with dt 0, which lands here as "dt out of range"; pdz_test_warp uses
      // it): trust it, run Rare's move from there, drop the time saved up. The first version wrote the last step's
      // position back first and undid every warp.
      const V3 found = LoadV(base, mover + kMoverPosition);
      const float moved = Distance(found, s.shown);
      if (moved > kExternalMove)
      {
        if (Log())
        {
          REXLOG_INFO("pdz_hifps_move: moved by something else at the switch-off ({:.2f} cm: shown ({:.2f}, {:.2f}, {:.2f}), "
                      "found ({:.2f}, {:.2f}, {:.2f})): Rare's move from the new position, {:.5f} s dropped",
                      moved, s.shown.x, s.shown.y, s.shown.z, found.x, found.y, found.z, s.acc);
        }
        s.acc = 0.0;
        s.pending_frames = 0;
        pdz::movestop::Move(ctx, base);
      }
      else if (!REXCVAR_GET(pdz_hifps_movement_lead_Mon14Dec) && (s.acc > 0.0 || s.pending_frames > 0))
      {
        // Flush: the time saved up goes into one last step, so no movement is lost, then Rare's per-frame move
        // continues from the real position.
        s.acc += dt;
        RunStep(ctx, base, s, s.acc, dt, "flush");
        s.acc = 0.0;
      }
      else if (REXCVAR_GET(pdz_hifps_movement_lead_Mon14Dec))
      {
        // Lead: the step already ran for the time still being drawn; she goes on from where she is drawn (what is
        // left of that step's move, at most one 1/30 s of it, is dropped: nothing jumps on screen).
        StoreV(base, mover + kMoverPosition, s.shown);
        pdz::movestop::Move(ctx, base);
      }
      else
      {
        StoreV(base, mover + kMoverPosition, s.latest);
        pdz::movestop::Move(ctx, base);
      }
      Disengage(s, why);
    }
    else
    {
      pdz::movestop::Move(ctx, base);
    }
    return "out";
  }
  if (dt < kStep - kStepEps)
  {
    s.slow_frames = 0;
  }

  const V3 pos = LoadV(base, mover + kMoverPosition);
  const Clock::time_point now = Clock::now();
  if (s.engaged)
  {
    const double gap = std::chrono::duration<double>(now - s.last).count();
    const float moved = Distance(pos, s.shown);
    if (gap > kGapSeconds || moved > kExternalMove)
    {
      // Something else moved her (a warp, a script, Havok, the knock-back impulse) or the move wasn't called for a
      // while: start again from where she is. Logged once per run of re-syncs.
      ++s.resyncs;
      if (Log() && !s.resynced)
      {
        REXLOG_INFO("pdz_hifps_move: re-sync: {} (mover {:08X}: shown ({:.2f}, {:.2f}, {:.2f}), found ({:.2f}, {:.2f}, "
                    "{:.2f}), {:.2f} cm; {:.3f} s since the last move)",
                    gap > kGapSeconds ? "no move update lately" : "the position was moved by something else", s.mover,
                    s.shown.x, s.shown.y, s.shown.z, pos.x, pos.y, pos.z, moved, gap);
      }
      if (s.run_n == 0)
      {
        s.run_start = now;
        s.run_from = s.shown;
        s.run_first = moved;
      }
      ++s.run_n;
      s.run_cm += moved;
      s.resynced = true;
      Engage(s, character, pos, dt); // already engaged: resets the state only
    }
    else
    {
      s.resynced = false;
      if (s.run_n > 0)
      {
        RunLine(s, pos);
      }
    }
  }
  else
  {
    Engage(s, character, pos, dt);
  }
  s.last = now;
  ++s.frames;
  if (REXCVAR_GET(pdz_hifps_movement_lead_Mon14Dec))
  {
    // Lead (Mon 14 Dec): s.acc = the time of the latest step not drawn yet. When it is used up, the next step runs
    // now, from the latest result, with this frame's stick, and the drawn position moves from the previous result to
    // the new one over the next 1/30 s. A hitch runs up to 3 steps; past that the rest of the time is dropped.
    s.acc -= dt;
    int n = 0;
    while (s.acc <= kStepEps && n < 3)
    {
      // (Rare's move leaves other values in r3 / r4: a second step in the same frame needs them again; the first
      // version crashed in the menus at 30 fps, where frame-length jitter made two steps in one frame)
      ctx.r3.u64 = character;
      ctx.r4.u64 = mover;
      RunStep(ctx, base, s, kStep, n == 0 ? dt : 0.0, n == 0 ? "lead" : "lead+");
      s.acc += kStep;
      ++n;
    }
    if (s.acc <= kStepEps)
    {
      s.acc = kStep;
    }
    if (n == 0)
    {
      TurnOnly(ctx, base, mover, dt);
      ++s.pending_frames;
    }
    const double alpha = std::clamp(1.0 - s.acc / kStep, 0.0, 1.0);
    s.shown = Lerp(s.prev, s.latest, float(alpha));
    StoreV(base, mover + kMoverPosition, s.shown);
    ShowAt(ctx, base, character, s.shown);
    TouchNow(ctx, base, character, mover);
    return n > 0 ? "step" : "skip";
  }
  s.acc += dt;
  bool stepped9 = false;

  if (s.acc + kStepEps >= kStep)
  {
    // The step. A frame of 1/30 s or longer, or more than two steps saved up (a hitch), runs one step over all the
    // time saved up, as Rare's variable step would at that frame length.
    const bool hitch = dt >= kStep - kStepEps || s.acc >= 2.0 * kStep;
    const double step = hitch ? s.acc : kStep;
    RunStep(ctx, base, s, step, dt, hitch ? "hitch" : "step");
    stepped9 = true;
    s.acc = std::max(0.0, s.acc - step);
    if (s.acc + kStepEps >= kStep)
    {
      s.acc = 0.0; // can't happen after a whole-time step; keep the remainder bounded anyway
    }
  }
  else
  {
    // A skipped frame: Rare's move doesn't run; the yaw still turns.
    TurnOnly(ctx, base, mover, dt);
    ++s.pending_frames;
  }

  // Shown: between the last two step results, by the time since the step (the drawn position is one step behind).
  const double alpha = s.step_dt > 0.0 ? std::clamp(s.acc / s.step_dt, 0.0, 1.0) : 1.0;
  s.shown = Lerp(s.prev, s.latest, float(alpha));
  StoreV(base, mover + kMoverPosition, s.shown);
  ShowAt(ctx, base, character, s.shown);
  TouchNow(ctx, base, character, mover);
  return stepped9 ? "step9" : "skip9";
}
} // namespace

// ======================================================================================================================
// (Thu 24 Dec, the tester's order of 12:20 after Datacore: no cutscene at the round door's platform, then "I just fell out the
// level", cause not found in the code) Always-on lines about where Jo is. Memory reads only, nothing written to the game,
// no line per frame. Called once a frame after player 1's move.
// ======================================================================================================================
namespace
{
  constexpr uint32_t kWatchPlayerOne = 0x82E3C3E4;                     // -> player 1's character
  constexpr uint32_t kWatchCoverState = 0x1CA4, kWatchCoverPlace = 0x1CF0, kWatchLeavePlace = 0x1D08;
  constexpr uint32_t kWatchLevelOwner = 0x82D6BFF4, kWatchLevelTarget = 0x2D8, kWatchTargetScript = 0x74;
  constexpr uint32_t kWatchDatacoreVtable = 0x820A1610, kWatchScriptWords = 0x3E0; // (counter_op_guards.cpp, counter_op_spider.cpp)
  struct WatchState
  {
    uint32_t character = 0, cover = 0;
    V3 pos;
    Clock::time_point t{}, window_t{}, fall_t{}, carry_t{}, leave_t{};
    V3 window_pos, fall_from, carry_from, leave_from, leave_place, leave_cover;
    bool falling = false, fall_said = false, fall_far = false, carried = false, leaving = false;
    int carried_still = 0;
    uint32_t leave_state = 0, n = 0;
    // Datacore
    uint32_t script = 0, words[10] = {}, lift[2] = {}, slot_one = 0, slot_for = 0;
    int32_t lift_state[2] = {};
    bool have_words = false;
  };
  WatchState g_watch;
  Limit g_limit_jump, g_limit_fall, g_limit_carry, g_limit_leave, g_limit_script;

  void WatchDatacore(const uint8_t *base, WatchState &w, const V3 &pos)
  {
    const uint32_t level = Load32(base, kWatchLevelOwner);
    const uint32_t target = pdz::guestmem::Ok(base, level, kWatchLevelTarget + 4) ? Load32(base, level + kWatchLevelTarget) : 0;
    const uint32_t script = pdz::guestmem::Ok(base, target, kWatchTargetScript + 4) ? Load32(base, target + kWatchTargetScript) : 0;
    if (!pdz::guestmem::Ok(base, script, 0x27C0) || Load32(base, script) != kWatchDatacoreVtable)
    {
      w.script = 0;
      w.have_words = false;
      return;
    }
    if (script != w.script)
    {
      w.script = script;
      w.have_words = false;
      w.lift[0] = w.lift[1] = 0;
      w.slot_one = w.slot_for = 0;
    }
    // The script takes its per-player events (150..186: the tips, the cutscene's trigger 156) only from the character it holds at
    // +10164 (player 1) or +10172 (player 2) (822FDE98's compare at 822FE9xx). Said when that is not player 1's character.
    {
      const uint32_t slot = Load32(base, script + 10164);
      if (slot != w.slot_one || w.character != w.slot_for)
      {
        w.slot_one = slot;
        w.slot_for = w.character;
        if (g_limit_script.Take(40))
        {
          REXLOG_INFO("pdz_watch: datacore script {:08X}: the character it takes player 1's events from (+10164) is {:08X}; player 1's character "
                      "is {:08X}: {}{}",
                      script, slot, w.character, slot == w.character ? "the same" : slot == 0 ? "not set yet" : "NOT THE SAME: her tips and the cutscene's trigger will not be taken",
                      g_limit_script.More());
        }
      }
    }
    const uint32_t words = Load32(base, script + kWatchScriptWords);
    if (pdz::guestmem::Ok(base, words, 40))
    {
      // (two bits are the script's own timers ticking: +12 0x10 and +20 0x400, toggled by 822F1D00 / 822F1DE0: not shown)
      static constexpr uint32_t kQuiet[10] = {0, 0, 0, 0x10, 0, 0x400, 0, 0, 0, 0};
      uint32_t v[10];
      std::string what;
      for (uint32_t i = 0; i < 10; ++i)
      {
        v[i] = Load32(base, words + 4 * i);
        if (w.have_words && ((v[i] ^ w.words[i]) & ~kQuiet[i]) != 0)
        {
          what += fmt::format(" +{} {:08X} -> {:08X}", 4 * i, w.words[i], v[i]);
        }
      }
      if (!w.have_words || !what.empty())
      {
        const bool was = w.have_words;
        const uint32_t stage = v[8], trigger = (v[4] & 0x8u) | (v[6] & 0x200u);
        const uint32_t trigger_was = was ? ((w.words[4] & 0x8u) | (w.words[6] & 0x200u)) : trigger;
        const uint32_t flagged_was = was ? (w.words[8] & 0x20u) : (stage & 0x20u);
        std::string note;
        if (was && (v[0] ^ w.words[0]) != 0)
        {
          note += fmt::format("; area bits (word +0) {:03X} -> {:03X}: Jo entered or left one of the level's area volumes", w.words[0] & 0x1FF,
                              v[0] & 0x1FF);
        }
        if (trigger != trigger_was)
        {
          note += trigger ? "; ONE OF THE TWO BITS THAT MAKE THE SCRIPT FLAG ITS CUTSCENE IS NOW SET (+16 0x8 / +24 0x200)" : "; the cutscene's two trigger bits are clear again";
        }
        if ((stage & 0x20u) != flagged_was)
        {
          note += (stage & 0x20u) ? "; THE SCRIPT HAS FLAGGED ITS CUTSCENE (stage word +32 bit 0x20)" : "; the cutscene flag is cleared (the cutscene's end message)";
        }
        std::memcpy(w.words, v, sizeof(v));
        w.have_words = true;
        if (g_limit_script.Take(40))
        {
          REXLOG_INFO("pdz_watch: datacore script {:08X}: {}{}; stage word {:08X} (0x20 cutscene flagged, 0x40 / 0x80 / 0x100 the stages){}; Jo at "
                      "({:.0f} {:.0f} {:.0f}){}",
                      script, was ? "state words changed:" : "state words now:", was ? what : fmt::format(" {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X}", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9]),
                      stage, note, pos.x, pos.y, pos.z, g_limit_script.More());
        }
      }
    }
    // The two lift props the script holds (+0x2768 the shaft lift, +0x276C): state at +0x464 (0 parked at the top, 5 doors,
    // 3 moving, 6 arriving, 1 down), place at +0x30, travel at +0x360 (counter_op_spider.cpp).
    for (uint32_t i = 0; i < 2; ++i)
    {
      const uint32_t prop = Load32(base, script + 0x2768 + 4 * i);
      if (!pdz::guestmem::Ok(base, prop, 0x468))
      {
        w.lift[i] = 0;
        continue;
      }
      const int32_t state = int32_t(Load32(base, prop + 0x464));
      if (prop != w.lift[i] || state != w.lift_state[i])
      {
        const bool first = prop != w.lift[i];
        const int32_t before = w.lift_state[i];
        w.lift[i] = prop;
        w.lift_state[i] = state;
        if (g_limit_script.Take(40))
        {
          REXLOG_INFO("pdz_watch: datacore lift {} ({:08X}): state {}{} at ({:.0f} {:.0f} {:.0f}), travel {:.2f}; Jo at ({:.0f} {:.0f} {:.0f}), "
                      "{:.0f} cm from it level, {:+.0f} cm in height{}",
                      i, prop, first ? std::string("now ") : fmt::format("{} -> ", before), state, LoadF(base, prop + 0x30), LoadF(base, prop + 0x34),
                      LoadF(base, prop + 0x38), LoadF(base, prop + 0x360), pos.x, pos.y, pos.z,
                      std::hypot(pos.x - LoadF(base, prop + 0x30), pos.z - LoadF(base, prop + 0x38)), pos.y - LoadF(base, prop + 0x34),
                      g_limit_script.More());
        }
      }
    }
  }

  void WatchFrame(const uint8_t *base, uint32_t character, uint32_t mover, const char *tag)
  {
    if (!Watch() || !IsGuestPointer(character) || !IsGuestPointer(mover) || character != Load32(base, kWatchPlayerOne) ||
        Load32(base, character) != kHumanVtable)
    {
      return;
    }
    WatchState &w = g_watch;
    const V3 pos = LoadV(base, mover + kMoverPosition);
    const Clock::time_point now = Clock::now();
    const uint32_t cover = Load32(base, character + kWatchCoverState);
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
    {
      return;
    }
    if (character != w.character || now - w.t > std::chrono::seconds(2))
    {
      const bool same = character == w.character;
      const V3 was = w.pos;
      const double gap = std::chrono::duration<double>(now - w.t).count();
      const uint32_t had = w.character;
      w = WatchState{};
      w.character = character;
      w.cover = cover;
      w.pos = w.window_pos = pos;
      w.t = w.window_t = now;
      if (had)
      {
        REXLOG_INFO("pdz_watch: player 1 is moved again after {:.1f} s without a move ({}): now at ({:.0f} {:.0f} {:.0f}); last seen at "
                    "({:.0f} {:.0f} {:.0f})",
                    gap, same ? "the same character" : "a new character: a level start, a restart or a death", pos.x, pos.y, pos.z, was.x,
                    was.y, was.z);
      }
      return;
    }
    const double gap = std::chrono::duration<double>(now - w.t).count();
    const float d = Distance(pos, w.pos);
    // 1. more than 1.5 m in one frame
    if (d > 150.0f && g_limit_jump.Take(10))
    {
      const V3 lp = LoadV(base, character + kWatchLeavePlace), cp = LoadV(base, character + kWatchCoverPlace);
      REXLOG_INFO("pdz_watch: JUMP: Jo moved {:.0f} cm in one frame ({:.1f} ms): from ({:.0f} {:.0f} {:.0f}) to ({:.0f} {:.0f} {:.0f}); cover state "
                  "{} (before {}); stored leave place ({:.0f} {:.0f} {:.0f}), cover place ({:.0f} {:.0f} {:.0f}); movement fix this frame: {}{}",
                  d, gap * 1000.0, w.pos.x, w.pos.y, w.pos.z, pos.x, pos.y, pos.z, cover, w.cover, lp.x, lp.y, lp.z, cp.x, cp.y, cp.z, tag,
                  g_limit_jump.More());
    }
    // 2. leaving cover: where Rare's step out is going, and how far she had gone when it ended
    if (cover != w.cover)
    {
      if (w.cover >= 2 && w.cover <= 4 && (cover == 5 || cover == 0))
      {
        w.leaving = cover == 5;
        w.leave_t = now;
        w.leave_from = w.pos;
        w.leave_state = w.cover;
        w.leave_place = LoadV(base, character + kWatchLeavePlace);
        w.leave_cover = LoadV(base, character + kWatchCoverPlace);
        const float apart = Horizontal(w.leave_place, w.leave_cover);
        if (cover == 5 && !(apart < 150.0f) && g_limit_leave.Take(10))
        {
          REXLOG_INFO("pdz_watch: LEAVING COVER: Rare's step out is going to a place {:.0f} cm from the cover: stored leave place ({:.0f} {:.0f} "
                      "{:.0f}), cover place ({:.0f} {:.0f} {:.0f}), Jo at ({:.0f} {:.0f} {:.0f}), cover state {} -> 5{}",
                      apart, w.leave_place.x, w.leave_place.y, w.leave_place.z, w.leave_cover.x, w.leave_cover.y, w.leave_cover.z, w.pos.x, w.pos.y,
                      w.pos.z, w.leave_state, g_limit_leave.More());
        }
      }
      else if (w.leaving && cover != 5)
      {
        w.leaving = false;
        const float gone = Distance(pos, w.leave_from);
        if (gone > 150.0f && g_limit_leave.Take(10))
        {
          REXLOG_INFO("pdz_watch: LEFT COVER AND WAS MOVED {:.0f} cm in {:.2f} s: from ({:.0f} {:.0f} {:.0f}) to ({:.0f} {:.0f} {:.0f}); stored leave "
                      "place ({:.0f} {:.0f} {:.0f}), cover place ({:.0f} {:.0f} {:.0f}); cover state {} -> 5 -> {}{}",
                      gone, std::chrono::duration<double>(now - w.leave_t).count(), w.leave_from.x, w.leave_from.y, w.leave_from.z, pos.x, pos.y,
                      pos.z, w.leave_place.x, w.leave_place.y, w.leave_place.z, w.leave_cover.x, w.leave_cover.y, w.leave_cover.z, w.leave_state,
                      cover, g_limit_leave.More());
        }
      }
    }
    // 3. a fall: dropping faster than 3 m/s; said once it has dropped 2.5 m, again at 20 m, and when it ends
    const double vy = gap > 1e-4 ? double(pos.y - w.pos.y) / gap : 0.0;
    if (vy < -300.0)
    {
      if (!w.falling)
      {
        w.falling = true;
        w.fall_said = w.fall_far = false;
        w.fall_t = w.t;
        w.fall_from = w.pos;
      }
      const float drop = w.fall_from.y - pos.y;
      if ((!w.fall_said && drop > 250.0f) || (!w.fall_far && drop > 2000.0f))
      {
        w.fall_far = w.fall_said && drop > 2000.0f;
        w.fall_said = true;
        if (g_limit_fall.Take(10))
        {
          REXLOG_INFO("pdz_watch: FALL: Jo has dropped {:.0f} cm in {:.2f} s ({:.0f} cm/s now): she left the ground at ({:.0f} {:.0f} {:.0f}), now "
                      "({:.0f} {:.0f} {:.0f}); cover state {}; movement fix this frame: {}; the mover's +606 / +607 bytes {} {} and +440 {:.0f} "
                      "(Rare's fall flags and last ground height, if this is that object){}",
                      drop, std::chrono::duration<double>(now - w.fall_t).count(), -vy, w.fall_from.x, w.fall_from.y, w.fall_from.z, pos.x, pos.y,
                      pos.z, cover, tag, uint32_t(base[mover + 606]), uint32_t(base[mover + 607]), LoadF(base, mover + 440), g_limit_fall.More());
        }
      }
    }
    else if (w.falling && vy > -50.0)
    {
      w.falling = false;
      if (w.fall_said && g_limit_fall.Take(10))
      {
        REXLOG_INFO("pdz_watch: FALL ended: Jo dropped {:.0f} cm in {:.2f} s, from ({:.0f} {:.0f} {:.0f}) to ({:.0f} {:.0f} {:.0f}){}",
                    w.fall_from.y - pos.y, std::chrono::duration<double>(now - w.fall_t).count(), w.fall_from.x, w.fall_from.y, w.fall_from.z,
                    pos.x, pos.y, pos.z, g_limit_fall.More());
      }
    }
    // 4. the ground under her moves: over a quarter of a second she did not move sideways and her height changed
    if (now - w.window_t >= std::chrono::milliseconds(250))
    {
      const double span = std::chrono::duration<double>(now - w.window_t).count();
      const float side = Horizontal(pos, w.window_pos), up = pos.y - w.window_pos.y;
      const bool still = side < 3.0f && !w.falling;
      if (still && std::fabs(up) > 2.0f && std::fabs(up) / span < 300.0)
      {
        w.carried_still = 0;
        if (!w.carried)
        {
          w.carried = true;
          w.carry_t = w.window_t;
          w.carry_from = w.window_pos;
          if (g_limit_carry.Take(10))
          {
            REXLOG_INFO("pdz_watch: GROUND MOVES: Jo is standing still and her height changes at {:+.0f} cm/s (a lift or a platform under her): "
                        "from ({:.0f} {:.0f} {:.0f}); movement fix this frame: {}{}",
                        up / span, w.window_pos.x, w.window_pos.y, w.window_pos.z, tag, g_limit_carry.More());
          }
        }
      }
      else if (w.carried && still && std::fabs(up) < 0.5f && ++w.carried_still >= 2)
      {
        w.carried = false;
        if (g_limit_carry.Take(10))
        {
          REXLOG_INFO("pdz_watch: GROUND STOPPED: Jo's height changed by {:+.0f} cm in {:.1f} s (she moved {:.0f} cm sideways meanwhile): from "
                      "({:.0f} {:.0f} {:.0f}) to ({:.0f} {:.0f} {:.0f}); movement fix this frame: {}{}",
                      pos.y - w.carry_from.y, std::chrono::duration<double>(now - w.carry_t).count(), Horizontal(pos, w.carry_from), w.carry_from.x,
                      w.carry_from.y, w.carry_from.z, pos.x, pos.y, pos.z, tag, g_limit_carry.More());
        }
      }
      w.window_t = now;
      w.window_pos = pos;
    }
    w.pos = pos;
    w.t = now;
    w.cover = cover;
    // 5. Datacore's script, every 4th frame
    if ((++w.n & 3u) == 0)
    {
      WatchDatacore(base, w, pos);
    }
  }
} // namespace

// (Tue 15 Dec) Rare's touch test stays out of a 1/30 s step of this file: TouchNow runs it once per frame instead
REX_HOOK_RAW(sub_8269CAE0)
{
  if (t_in_step && TouchPerFrame())
  {
    return;
  }
  __imp__sub_8269CAE0(ctx, base);
}

REX_HOOK_RAW(sub_82698258)
{
  const uint32_t watch_character = ctx.r3.u32, watch_mover = ctx.r4.u32; // (Thu 24 Dec) for the always-on watch lines
  if (!FrameLog())
  {
    const char *watch_tag = PlayerMove(ctx, base);
    WatchFrame(base, watch_character, watch_mover, watch_tag);
    return;
  }
  // (Tue 15 Dec, log only) one line per frame of a human player's move, fix on or off
  const uint32_t character = ctx.r3.u32, mover = ctx.r4.u32;
  const double dt = ctx.f1.f64;
  const bool human = IsGuestPointer(character) && IsGuestPointer(mover) && Load32(base, character) == kHumanVtable;
  Pre pre;
  if (human)
  {
    WarpToGun(base, character);
    pre.yaw = LoadF(base, mover + kMoverYaw);
    pre.yaw2 = LoadF(base, mover + kMoverYaw2);
    pre.rate = LoadF(base, mover + kMoverYawRate);
    ReadInv(base, character, pre.inv);
  }
  const char *tag = PlayerMove(ctx, base);
  if (human)
  {
    FrameLine(base, character, mover, dt, tag, pre);
  }
  WatchFrame(base, watch_character, watch_mover, tag);
}
