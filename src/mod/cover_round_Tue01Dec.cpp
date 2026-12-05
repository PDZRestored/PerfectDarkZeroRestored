// Cover round (Tue 1 Dec 2026): Rare's slips in the player's cover code, the feel package and the roll out of cover.
// Addresses: the cover audit of Tue 1 Dec (sections 2, 5, 6, runs); all TU3.
//
// PART 1, Rare's slips (pure fixes; stateless, so every human player). (Fri 4 Dec) 1.0.5 plays cover as 1.0.4 did:
// every switch here is off by default; B1 and B2 got switches of their own (pdz_cover_rescan_fix_Fri04Dec,
// pdz_cover_null_clip_guard_Fri04Dec), under pdz_game_fixes as before:
//   B1  the in-cover rescan (82501238-825013AC) stores the side it picked (sub_82504F68's answer) into the TYPE field
//       +0x1CB0 (825012AC). Every later rescan then differs from the one-bit "type": the idle is re-played at the
//       anchor every cycle (321 times in one 29.5 s stay), and the side switch and crouch toggle are dead for the
//       stay. Fixed: the type field gets the new type, the side field +0x1CB4 the side (what every other caller of
//       sub_82504F68 does). When the side Jo is at is still in the new reading she is not re-posed (825012B4 ->
//       825013B0): in-cover readings flicker at some walls, and Rare's re-pick (side A first) would move her each
//       time. A rescan that finds nothing still stores 0 (Rare's exit: the stay ends), as before.
//   B2  two clip plays without a null test: the rescan re-pose (82501340: the Counter-Op crash) and the crouch /
//       stand toggle (8250161C). An empty clip skips the play and what reads the clip after it, as Rare's other sites
//       do: the re-pose is skipped (825013B0, the end of that branch); the toggle takes Rare's own "play failed"
//       path (82501920).
//   B8  the side switch (Toggle Cover Mode: the move stick's X past +-0.9, 82500854 / 825008A8). A firm push of
//       30000 / 32767 reads 0.89 and does nothing. pdz_cover_side_switch_threshold_Tue01Dec (0.7; 0.9 = Rare's).
//       Both directions keep their own test (going from B to A needs the stick the other way), so a held push cannot
//       flip back; C5 (cover_log_tu3.cpp) uses the same threshold for its fresh-push rule.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/runtime.h>
#include "hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)

#include "../game_cvars.h"
#include <fmt/format.h>
#include <string>
#include <mutex>
#include <unordered_set>
#include "guest_function.h" // the camera owner's vtable slot (roll-out camera)

REXCVAR_DEFINE_DOUBLE(pdz_cover_side_switch_threshold_Tue01Dec, 0.9, "Gameplay",
                      "In cover (Toggle Cover Mode): how far the move stick must be pushed sideways to switch to the "
                      "other end of the cover, 0.3..1.0. 0.9 = Rare's (a firm push of a worn stick often reads less "
                      "and does nothing). The other direction needs its own push, so a held stick never flips back")
    .range(0.3, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DECLARE(bool, pdz_cover_roll_out_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_cover_roll_keep_crouch_Wed02Dec);
REXCVAR_DECLARE(bool, pdz_cover_roll_chain_Wed02Dec);
REXCVAR_DEFINE_BOOL(pdz_cover_rescan_fix_Fri04Dec, false, "Gameplay",
                    "In cover: Rare's rescan stores the cover's side and its type in the right fields (Rare's own slip: "
                    "the idle pose restarts and the side switch can go dead). Off = as 1.0.4 and the Xbox 360")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_null_clip_guard_Fri04Dec, false, "Gameplay",
                    "In cover: two animation plays are skipped when their clip is missing (a rare crash). Off = as 1.0.4")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kCoverType = 0x1CB0; // the type bits of the stay (low-pass A 0x01 / B 0x02, low top 0x04, ...)
  constexpr uint32_t kCoverSide = 0x1CB4; // the side in use (one of the type bits)

  uint8_t *Base() { return rex::Runtime::instance()->virtual_membase(); }
  uint32_t Load32(const uint8_t *b, uint32_t a)
  {
    const uint8_t *p = b + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void Store32(uint8_t *b, uint32_t a, uint32_t v)
  {
    b[a] = uint8_t(v >> 24);
    b[a + 1] = uint8_t(v >> 16);
    b[a + 2] = uint8_t(v >> 8);
    b[a + 3] = uint8_t(v);
  }
  bool Ptr(uint32_t a) { return a >= 0x10000u; }
  bool Fixes() { return REXCVAR_GET(pdz_game_fixes) && REXCVAR_GET(pdz_cover_rescan_fix_Fri04Dec); }
  bool NullGuard() { return REXCVAR_GET(pdz_game_fixes) && REXCVAR_GET(pdz_cover_null_clip_guard_Fri04Dec); }

  uint32_t g_b1_fixed = 0, g_b2_skipped = 0;
  bool g_b1_keep_pose = false; // set by B1's store hook, read by the very next hook (825012B4) in the same call
} // namespace

// The side switch threshold (B8), also for C5's fresh-push test in cover_log_tu3.cpp.
float PdzCoverSideSwitchThreshold() { return float(REXCVAR_GET(pdz_cover_side_switch_threshold_Tue01Dec)); }

// B1, before 825012AC (stw r3,0x1CB0(r31)): r3 = the side sub_82504F68 picked, r29 -> the rescan's new type, r31 =
// the player. True: our stores done, Rare's store skipped (825012B0: the beq on cr0 = r3 == 0, set before, still runs).
bool PdzCoverRescanType_Tue01Dec(PPCRegister &r3, PPCRegister &r29, PPCRegister &r31)
{
  if (!Fixes() || r3.u32 == 0 || !Ptr(r29.u32) || !Ptr(r31.u32))
  {
    return false; // side 0 = nothing found: Rare's store of 0 (the stay ends) stays
  }
  uint8_t *b = Base();
  const uint32_t type = Load32(b, r29.u32);
  const uint32_t side_now = Load32(b, r31.u32 + kCoverSide);
  Store32(b, r31.u32 + kCoverType, type);
  // The side Jo is at is still in the new reading: the type is updated (the switch and the crouch toggle follow it),
  // Jo stays as she is (Rare's re-pick prefers side A and would re-pose her). In-cover readings flicker at some walls
  // (Tue 1 Dec, the 0x1b wall: 0x1b / 0x1a / 0x2 ...), so only a side that is really gone moves her.
  const bool keep = (type & side_now) != 0;
  Store32(b, r31.u32 + kCoverSide, keep ? side_now : r3.u32);
  g_b1_keep_pose = keep;
  if (g_b1_fixed++ < 12)
  {
    REXLOG_INFO("pdz_cover: B1 in-cover rescan: type {:#x} kept in the type field (Rare stored the side there); side "
                "{:#x} {}",
                type, keep ? side_now : r3.u32, keep ? "still there: no re-pose" : "gone: Rare's new side and re-pose");
  }
  return true;
}

// B1, before 825012B4 (the re-pose that follows a changed reading): true skips it (to 825013B0) when B1 kept the side.
bool PdzCoverRescanKeepPose_Tue01Dec()
{
  const bool skip = g_b1_keep_pose;
  g_b1_keep_pose = false;
  return skip;
}

// B2, before 82501340 (the rescan re-pose's play, clip r30): an empty clip skips the play and the lines after it that
// read the clip (to 825013B0).
bool PdzCoverRescanPlayNull_Tue01Dec(PPCRegister &r30)
{
  // Every re-pose of a rescan comes through here: counted (B1's proof), one line at most every 2 s.
  {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point last{};
    static uint32_t since = 0, total = 0;
    ++since;
    ++total;
    const auto now = Clock::now();
    if (now - last > std::chrono::seconds(2))
    {
      REXLOG_INFO("pdz_cover: in-cover rescan re-pose (82501340): {} in the last {:.1f} s ({} in all)", since,
                  last.time_since_epoch().count() ? std::chrono::duration<double>(now - last).count() : 0.0, total);
      last = now;
      since = 0;
    }
  }
  if (!NullGuard() || r30.u32 != 0)
  {
    return false;
  }
  if (g_b2_skipped++ < 8)
  {
    REXLOG_WARN("pdz_cover: B2 the in-cover rescan's re-pose has no clip: not played (Rare plays it unchecked)");
  }
  return true;
}

// B2, before 8250161C (the crouch / stand toggle's play, clip r30): an empty clip takes Rare's "play failed" path.
bool PdzCoverCrouchPlayNull_Tue01Dec(PPCRegister &r30)
{
  if (!NullGuard() || r30.u32 != 0)
  {
    return false;
  }
  if (g_b2_skipped++ < 8)
  {
    REXLOG_WARN("pdz_cover: B2 the crouch / stand toggle has no clip: not played (Rare plays it unchecked)");
  }
  return true;
}

// B8, before 82500854 (fcmpu f29, f0 = -0.9: at side B, a push below goes to A) and 825008A8 (f0 = +0.9: at side A,
// a push above goes to B): f0 = -+ the threshold.
void PdzCoverSideSwitchLeft_Tue01Dec(PPCRegister &f0) { f0.f64 = -double(PdzCoverSideSwitchThreshold()); }
void PdzCoverSideSwitchRight_Tue01Dec(PPCRegister &f0) { f0.f64 = double(PdzCoverSideSwitchThreshold()); }

// ======================================================================================================================
// PART 2, the feel package (each on its own switch, on by default; off = Rare's). Jo only: player 1 in a single player
// game (enemies and co-op players read the same code and data: never the shared constants, only the read sites).
//   C1  pdz_cover_snappy_Tue01Dec: Rare's timings read at their read sites, replaced for Jo: enter 0.5 -> 0.35 s
//       (824FDA64, f0), lean-out 0.25 -> 0.18 s (824FFCEC, f13), fire-release wait 0.35 -> 0.25 s (824FF964, f0),
//       lean-back 0.8 -> 0.5 s (824FFEC8, f0; 8208A3E0 is also every gun's trigger threshold: never patched), camera
//       blend 0.3 -> 0.22 s (its start 82504C60 and its 1 / 0.3 weight factor 824FD6D4 / 82500CA4 together, so the
//       blend still starts at weight 1).
//   C2  pdz_cover_queued_fire_Tue01Dec: a trigger tap released during the lean-out is lost today (the gun's hand lock,
//       bit 23, is held until the pop-out frame). The tap is latched in the cover fire test (sub_824FF930) and fed to
//       the gun's trigger read (before 82587AE4) on the pop-out frame, once; Jo then stays out the fire-release wait.
//       A held trigger already fires on the pop-out frame (Rare): left alone.
//       (Wed 2 Dec evening, Part 2) a SECONDARY mode (RB) fired nothing: Rare's fire step (sub_82587A68) starts a shot
//       only through the gun's fire object (gun +0x500) when its press latch +45 is clear, and the object's handlers
//       act only in a ready state (+4 = 1 or 12; in any other state the press is only queued, 82239F14). The pop-out
//       frame comes while the gun is still coming up from the lean, so the press was spent on a gun that was not ready
//       and the replay's later frames could not press again (+45 is cleared only on a frame without the trigger,
//       vt+64). Now the replay watches the fire object: a shot started (+4 = 2, the primary's shot, or 4, Rare's
//       secondary anim 5) or the ammo going down ends it; with no shot when the held frames are over, the trigger is
//       let go for one frame (Rare clears +45) and pressed again as soon as the object is ready, up to 3 times within
//       0.5 s, Jo kept out meanwhile (the fire-release wait renewed). Every replay ends with one line: how it fired.
//   B5  pdz_cover_look_in_leans_Tue01Dec: the look stick during the leans. Every camera hold (the lean-out and
//       lean-back transitions, the crouch toggle) takes Rare's own edge-step blend (the byte +0x1C78 read at 82500C80,
//       forced at 82500C84): the camera eases while the stick keeps aiming. The shoulder-swap zeroing of the aim
//       (824FFD50 / 824FFD54, the CV16 snap) is skipped with it, or the aim would jump straight out of the wall.
// ======================================================================================================================

REXCVAR_DEFINE_BOOL(pdz_cover_snappy_Tue01Dec, false, "Gameplay",
                    "Cover, snappier timings for Jo: entering 0.35 s (Rare 0.5), leaning out 0.18 s (0.25), staying "
                    "out after a shot 0.25 s (0.35), leaning back 0.5 s (0.8), camera 0.22 s (0.3). Enemies keep "
                    "Rare's. false = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_snappy_enter_s_Tue01Dec, 0.35, "Gameplay", "Advanced: snappy cover, entering (s)")
    .range(0.1, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_snappy_lean_out_s_Tue01Dec, 0.18, "Gameplay", "Advanced: snappy cover, leaning out (s)")
    .range(0.05, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_snappy_fire_wait_s_Tue01Dec, 0.25, "Gameplay",
                      "Advanced: snappy cover, staying out after a shot (s)")
    .range(0.05, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_snappy_lean_back_s_Tue01Dec, 0.5, "Gameplay", "Advanced: snappy cover, leaning back (s)")
    .range(0.1, 1.5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_snappy_camera_s_Tue01Dec, 0.22, "Gameplay", "Advanced: snappy cover, camera blend (s)")
    .range(0.05, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_queued_fire_Tue01Dec, false, "Gameplay",
                    "Cover: a trigger tap released while Jo is still leaning out fires the moment she is out (Rare "
                    "drops it). A held trigger already fires then. false = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_look_in_leans_Tue01Dec, false, "Gameplay",
                    "Cover: the look stick keeps aiming while Jo leans out and back (Rare freezes the view for the "
                    "lean); the camera still eases. false = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kPlayerOne = 0x82E3C3E4;     // -> player 1's character
  constexpr uint32_t kGameInfo = 0x82D6BFD8;      // -> +40 game type (0 single player)
  constexpr uint32_t kFrameCounter = 0x82D6C060;  // the game's frame counter
  constexpr uint32_t kCoverState = 0x1CA4;        // 0 none, 1 entering, 2 transition, 3 in cover, 4 out, 5 leaving
  constexpr uint32_t kCoverTarget = 0x1CAC;       // the transition's target state
  constexpr uint32_t kFireWait = 0x1CE0;          // the fire-release wait counting down (s)
  constexpr uint32_t kCoverBusy = 0x1D2D;         // u8: fire lock B held (the lean)
  constexpr uint32_t kInputBlock = 0x19A0;        // -> the input block
  constexpr uint32_t kInputPressed = 0x720;       // -> u32: actions pressed this frame (bit n = action n; RT = 0)
  constexpr uint32_t kGunHand = 0x4C4;            // gun: 0 = hand 0 (+0xFEC), 1 = the main gun (+0xFF0, lock bit 23)
  constexpr uint32_t kMainGun = 0xFF0;            // player: the main gun

  bool SoloPlayerOne(const uint8_t *b, uint32_t player)
  {
    if (!Ptr(player) || player != Load32(b, kPlayerOne))
    {
      return false;
    }
    const uint32_t game = Load32(b, kGameInfo);
    return Ptr(game) && Load32(b, game + 40) == 0;
  }
  // The actions pressed this frame: the input block holds a pointer to the bits (Rare: lwz +0x720, lwz 0).
  uint32_t PressedBits(const uint8_t *b, uint32_t input)
  {
    const uint32_t bits = Ptr(input) ? Load32(b, input + kInputPressed) : 0;
    return Ptr(bits) ? Load32(b, bits) : 0;
  }
  bool Snappy(uint32_t player) { return REXCVAR_GET(pdz_cover_snappy_Tue01Dec) && SoloPlayerOne(Base(), player); }

  // C2's latch. (overnight Tue 1 Dec, A2) The tap is replayed as the player made it: the pad's trigger bits seen
  // while it was held (the held-actions mask: the fire action and the trigger's own bit) and how many frames it was
  // held, at least kReplayMin, from the pop-out frame: the held mask gets the bits (the pressed mask on the first
  // frame) and the gun's trigger read reads 1.0. A one-frame trigger alone fired the primary but not every mode.
  constexpr uint32_t kReplayMin = 4, kReplayMax = 30;
  constexpr uint32_t kTriggerBits = 0x30000001u; // fire (action 0), the pad's LT 0x10000000 / RT 0x20000000
  struct Queued
  {
    bool armed = false;
    uint32_t frame = 0, gun = 0;
    std::chrono::steady_clock::time_point at{};
    uint32_t fed = 0, dropped = 0, latched = 0;
    uint32_t held_bits = 0, held_frames = 0, last_held_frame = 0; // the tap as the player made it
    uint32_t replay_from = 0, replay_frames = 0;                   // the replay: first frame, length (0 = none)
    // (Part 2) the replay against the gun's fire object
    uint32_t hold_frames = 0, presses = 0, release_frame = 0, state0 = 0, ammo0 = 0, first_frame = 0, held_word = 0;
    uint32_t state_last = 0;
    bool releasing = false, shot = false;
    std::string states; // the object's states seen, in order
  };
  Queued g_queued;

  void DropQueued(const char *why)
  {
    if (g_queued.armed)
    {
      g_queued.armed = false;
      ++g_queued.dropped;
      REXLOG_INFO("pdz_cover: C2 queued tap dropped ({}); {} fed, {} dropped so far", why, g_queued.fed, g_queued.dropped);
    }
  }
} // namespace

// ---- C1: the read sites (f0 / f13 hold Rare's value; r31 = the player)
void PdzCoverEnterTime_Tue01Dec(PPCRegister &f0, PPCRegister &r31)
{
  if (Snappy(r31.u32))
  {
    f0.f64 = REXCVAR_GET(pdz_cover_snappy_enter_s_Tue01Dec);
  }
}
void PdzCoverLeanOutTime_Tue01Dec(PPCRegister &f13, PPCRegister &r31)
{
  if (Snappy(r31.u32))
  {
    f13.f64 = REXCVAR_GET(pdz_cover_snappy_lean_out_s_Tue01Dec);
  }
}
void PdzCoverFireWaitTime_Tue01Dec(PPCRegister &f0, PPCRegister &r31)
{
  if (Snappy(r31.u32))
  {
    f0.f64 = REXCVAR_GET(pdz_cover_snappy_fire_wait_s_Tue01Dec);
  }
}
void PdzCoverLeanBackTime_Tue01Dec(PPCRegister &f0, PPCRegister &r31)
{
  if (Snappy(r31.u32))
  {
    f0.f64 = REXCVAR_GET(pdz_cover_snappy_lean_back_s_Tue01Dec);
  }
}
void PdzCoverCameraStart_Tue01Dec(PPCRegister &f0, PPCRegister &r31)
{
  if (Snappy(r31.u32))
  {
    f0.f64 = REXCVAR_GET(pdz_cover_snappy_camera_s_Tue01Dec);
  }
}
void PdzCoverCameraFactor_Tue01Dec(PPCRegister &f0, PPCRegister &r31)
{
  if (Snappy(r31.u32))
  {
    f0.f64 = 1.0 / std::max(0.05, double(REXCVAR_GET(pdz_cover_snappy_camera_s_Tue01Dec)));
  }
}

int PdzCoverKeepAimSteer_Tue01Dec(uint32_t player); // cover4_Tue01Dec.cpp

// ---- B5: before 82500C84 (cmplwi r11,0 on the blend byte +0x1C78): every hold takes the edge-step blend.
void PdzCoverLookInLeans_Tue01Dec(PPCRegister &r11, PPCRegister &r31)
{
  uint8_t *b = Base();
  if (!SoloPlayerOne(b, r31.u32))
  {
    return;
  }
  // with the cover log: how far the view turned during each hold (a hold = consecutive frames through here)
  if (REXCVAR_GET(pdz_cover_log))
  {
    static uint32_t last_frame = 0, frames = 0, logged = 0;
    static float yaw0 = 0.0f, yaw_last = 0.0f;
    const uint32_t frame = Load32(b, kFrameCounter);
    const uint32_t bits = Load32(b, r31.u32 + 0x1670);
    float yaw;
    std::memcpy(&yaw, &bits, 4);
    if (frame - last_frame > 2)
    {
      if (frames > 0 && logged++ < 40)
      {
        REXLOG_INFO("pdz_cover: B5 camera hold: {} frames, the view turned {:+.1f} deg ({})", frames, yaw_last - yaw0,
                    REXCVAR_GET(pdz_cover_look_in_leans_Tue01Dec) ? "look in leans on: Rare's edge-step blend"
                                                                   : "Rare's hold");
      }
      yaw0 = yaw;
      frames = 0;
    }
    ++frames;
    yaw_last = yaw;
    last_frame = frame;
  }
  // (overnight Tue 1 Dec, A1: cover4_Tue01Dec.cpp) keeping the aim point: Rare's own steering to the held point (the
  // hold branch), unless the player has aimed during this lean
  if (PdzCoverKeepAimSteer_Tue01Dec(r31.u32) == 1)
  {
    r11.u64 = 0;
    return;
  }
  if (REXCVAR_GET(pdz_cover_look_in_leans_Tue01Dec))
  {
    r11.u64 = 1;
  }
}
// B5: before 824FFD50 (the shoulder-swap zeroing of +0x1674 / +0x1670): true skips it (to 824FFD58).
bool PdzCoverKeepAimOnSwap_Tue01Dec(PPCRegister &r31)
{
  return REXCVAR_GET(pdz_cover_look_in_leans_Tue01Dec) && SoloPlayerOne(Base(), r31.u32);
}

void PdzCoverRecordPose_Wed02Dec(PPCContext &ctx, uint8_t *base, uint32_t player); // (below)
// ---- C2: the latch, in the cover fire test sub_824FF930 (player r3), called every frame of states 2, 3 and 4.
REX_EXTERN(__imp__sub_824FF930);
REX_HOOK_RAW(sub_824FF930)
{
  const uint32_t player = ctx.r3.u32;
  if (SoloPlayerOne(base, player))
  {
    if (REXCVAR_GET(pdz_cover_roll_out_Tue01Dec) || REXCVAR_GET(pdz_cover_roll_keep_crouch_Wed02Dec) || REXCVAR_GET(pdz_cover_roll_chain_Wed02Dec))
    {
      PdzCoverRecordPose_Wed02Dec(ctx, base, player);
    }
  }
  if (REXCVAR_GET(pdz_cover_queued_fire_Tue01Dec) && SoloPlayerOne(base, player))
  {
    const uint32_t state = Load32(base, player + kCoverState), target = Load32(base, player + kCoverTarget);
    const uint32_t input = Load32(base, player + kInputBlock);
    const bool rt_pressed = (PressedBits(base, input) & 1u) != 0;
    const uint32_t gun = Load32(base, player + kMainGun);
    const auto now = std::chrono::steady_clock::now();
    if (g_queued.armed && (gun != g_queued.gun || now - g_queued.at > std::chrono::milliseconds(600)))
    {
      DropQueued(gun != g_queued.gun ? "weapon changed" : "older than 0.6 s");
    }
    if (g_queued.armed && state == 2 && target == 3)
    {
      DropQueued("leaning back");
    }
    // a press in cover (it starts the lean-out) or during a lean-out
    const uint32_t frame = Load32(base, kFrameCounter);
    if (rt_pressed && Ptr(gun) && (state == 3 || (state == 2 && target == 4)))
    {
      g_queued.armed = true;
      g_queued.frame = frame;
      g_queued.gun = gun;
      g_queued.at = now;
      g_queued.held_bits = 0;
      g_queued.held_word = 0;
      g_queued.held_frames = 0;
      g_queued.replay_frames = 0;
      g_queued.releasing = false;
      ++g_queued.latched;
    }
    // (A2) how it is held while the lean runs
    const uint32_t held_p = Ptr(input) ? Load32(base, input + 0x718) : 0;
    const uint32_t held = Ptr(held_p) ? Load32(base, held_p) : 0;
    if (g_queued.armed && (held & kTriggerBits) && frame != g_queued.last_held_frame && (state == 3 || (state == 2 && target == 4)))
    {
      g_queued.held_bits |= held & kTriggerBits;
      g_queued.held_word |= held; // (Part 2) every action held with the tap, for the log
      ++g_queued.held_frames;
      g_queued.last_held_frame = frame;
    }
    // (A2) the replay frames: the held mask (and the pressed mask on the first) carry the tap's bits
    if (g_queued.replay_frames && frame - g_queued.replay_from < g_queued.replay_frames && state == 4)
    {
      const uint32_t pressed_p = Ptr(input) ? Load32(base, input + kInputPressed) : 0;
      if (Ptr(held_p))
      {
        Store32(base, held_p, held | g_queued.held_bits);
      }
      if (frame == g_queued.replay_from && Ptr(pressed_p))
      {
        Store32(base, pressed_p, Load32(base, pressed_p) | g_queued.held_bits);
      }
    }
  }
  __imp__sub_824FF930(ctx, base);
}

// C2: the feed, before 82587AE4 in the gun fire step (f1 = this hand's trigger, r28 = the owner, r30 = the gun).
void PdzCoverQueuedFire_Tue01Dec(PPCRegister &f1, PPCRegister &r28, PPCRegister &r30)
{
  if (!g_queued.armed || !REXCVAR_GET(pdz_cover_queued_fire_Tue01Dec))
  {
    return;
  }
  uint8_t *b = Base();
  const uint32_t player = r28.u32;
  if (!SoloPlayerOne(b, player) || r30.u32 != g_queued.gun || Load32(b, r30.u32 + kGunHand) != 1)
  {
    return;
  }
  const uint32_t state = Load32(b, player + kCoverState);
  if (state == 0 || state == 5)
  {
    DropQueued("left cover");
    return;
  }
  if (state != 4 || b[player + kCoverBusy] != 0)
  {
    return; // still leaning out: the hand lock is on
  }
  const uint32_t frame = Load32(b, kFrameCounter);
  Queued &q = g_queued;
  const uint32_t mech = Load32(b, r30.u32 + 0x500);
  const uint32_t mstate = Ptr(mech) ? Load32(b, mech + 4) : 0xFFFFFFFFu;
  const uint32_t ammo = Load32(b, r30.u32 + 0x524);
  const auto keep_out = [&]() {
    const float wait = float(REXCVAR_GET(pdz_cover_snappy_Tue01Dec) ? REXCVAR_GET(pdz_cover_snappy_fire_wait_s_Tue01Dec) : 0.35);
    uint32_t bits;
    std::memcpy(&bits, &wait, 4);
    Store32(b, player + kFireWait, bits);
  };
  const auto finish = [&](const char *how) {
    q.replay_frames = 0;
    q.armed = false;
    REXLOG_INFO("pdz_cover: C2 replay over after {} frames: {}; {} press(es); the fire object's states {} (it was {} at "
                "the pop-out), ammo {} -> {}; held with the tap: {:08X}",
                frame - q.first_frame, how, q.presses, q.states, q.state0, int32_t(q.ammo0), int32_t(ammo), q.held_word);
  };
  if (q.replay_frames)
  {
    // the object's state changes, for the log
    if (q.states.size() < 120 && mstate != q.state_last)
    {
      q.states += fmt::format(">{}", mstate);
      q.state_last = mstate;
    }
    if (!q.shot && (mstate == 2 || mstate == 4 || int32_t(ammo) < int32_t(q.ammo0)))
    {
      q.shot = true;
    }
    if (q.releasing)
    {
      // let go for one frame (Rare's vt+64 clears the press latch), then press again once the object is ready
      const bool ready = mstate == 1 || mstate == 12;
      if (frame != q.release_frame && ready)
      {
        q.releasing = false;
        ++q.presses;
        q.replay_from = frame;
        q.replay_frames = q.hold_frames;
        keep_out();
        f1.f64 = 1.0;
      }
      else if (frame - q.first_frame > 60)
      {
        finish("NO SHOT: the gun never became ready (gave up after 0.5 s)");
      }
      return;
    }
    if (frame - q.replay_from < q.replay_frames)
    {
      f1.f64 = std::max(f1.f64, 1.0); // the replay's later frames: the trigger still reads pulled
      return;
    }
    // the held frames are over
    if (q.shot || q.presses >= 3 || frame - q.first_frame > 60)
    {
      finish(q.shot ? (q.presses > 1 ? "the shot came on a fresh press once the gun was ready" : "fired")
                    : "NO SHOT (3 presses or 0.5 s)");
      return;
    }
    q.releasing = true;
    q.release_frame = frame;
    keep_out();
    return; // this frame: the player's own trigger (normally released)
  }
  if (f1.f64 > 0.8)
  {
    q.armed = false;
    return; // still held: Rare fires it (the pop-out frame)
  }
  f1.f64 = 1.0;
  ++q.fed;
  q.replay_from = q.first_frame = frame;
  q.hold_frames = q.replay_frames = std::clamp(q.held_frames, kReplayMin, kReplayMax);
  q.presses = 1;
  q.releasing = false;
  q.shot = false;
  q.state0 = mstate;
  q.ammo0 = ammo;
  q.states = fmt::format("{}", mstate);
  q.state_last = mstate;
  // stay out the fire-release wait, as a shot made out of cover does
  keep_out();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - q.at).count();
  REXLOG_INFO("pdz_cover: C2 queued tap fired on the pop-out frame ({:.0f} ms after the press, {} frames), replayed as "
              "held for {} frames (the player held it {}; pad bits {:08X}); the gun's fire object in state {}{}; {} fed, "
              "{} dropped so far",
              ms, frame - q.frame, q.replay_frames, q.held_frames, q.held_bits, mstate,
              mstate == 1 || mstate == 12 ? " (ready)" : " (NOT ready: pressed again when it is, if no shot)", q.fed,
              q.dropped);
}

// ======================================================================================================================
// PART 3, roll out of cover (pdz_cover_roll_out_Tue01Dec, on; Toggle Cover Mode only; Jo only: solo player 1).
//   Today, in Toggle Cover Mode, Dodge (LB, action 15) pressed in cover does nothing: cover locks the roll (ability
//   bit 5) from the entry until the exit has fully ended, and Toggle mode's cover code never reads action 15 (Hold
//   mode uses it for the jump to the other end, 825007AC: untouched).
//   Now, in cover (state 3) or popped out (state 4), an LB press:
//     1. sets Rare's "exit wanted" (8250034C, r11) and steers state 3 into Rare's INSTANT exit branch (82500394 ->
//        825004F4, the branch states 1 / 2 / 4 take): everything unlocked at once (82500650), state 0, Rare's 0.3 s
//        camera transition from the cover pose back to the gameplay camera (a 0.55 s one was tried: at a tall wall,
//        where the view faces the wall, it only held the wall close-up longer);
//     2. on the next roll tick (the roll runs before the cover update each frame) the roll start (sub_82506198) is
//        given the press (825066CC, r30) and a direction: the move stick's, or, when the stick is centred or points
//        into the wall, straight away from the wall. Rare's roll does the rest (its clip, its third-person offset
//        under the running camera transition: one swing, not a cut).
//   The roll tick is watched (sub_82506198) to log where the roll ended: distance from the wall before / after.
// ======================================================================================================================

REXCVAR_DEFINE_BOOL(pdz_cover_roll_out_Tue01Dec, false, "Gameplay",
                    "Cover (Toggle Cover Mode only): Dodge (LB) in cover leaves cover with a roll, in the move stick's "
                    "direction, or straight away from the wall when the stick is centred or points into it. In Hold "
                    "Cover Mode LB keeps Rare's jump to the other end. Single player. false = Rare's (LB does nothing "
                    "in cover)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_chain_Wed02Dec, false, "Gameplay",
                    "Cover (Wed 2 Dec): roll out of cover straight into the next one. After a roll OUT of cover the "
                    "1 s wait before the next cover prompt is skipped, and an A pressed during that roll is kept: when "
                    "the roll ends, if Rare's own scan offers cover where Jo is, she takes it with Rare's normal entry. "
                    "No cover there = nothing happens; no A = a plain roll. false = Rare's 1 s wait, and A pressed "
                    "during the roll is lost (as on the 360)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_keep_crouch_Wed02Dec, false, "Gameplay",
                    "Cover (Wed 2 Dec evening): a roll out of cover from a crouched position (low cover, or crouched at "
                    "a tall wall) is Rare's crouched dive (Dodge_Crouch_Forwards) and Jo stays crouched, so a roll "
                    "into the next cover enters it crouched. Standing positions keep Rare's standing dive. false = as "
                    "before (from low cover the standing dive, and Jo stands up at the end of the roll)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_into_cover_Wed02Dec, false, "Gameplay",
                    "Cover (Wed 2 Dec evening): roll (LB) towards cover from open ground while HOLDING A: at "
                    "the end of the roll Jo goes straight into the cover the roll heads at, with Rare's own cover "
                    "entry (Rare's scan from where she lands, along the roll; the end she enters by the roll's "
                    "direction, or the nearer end). Without A held it is a normal roll; no cover in reach = nothing "
                    "happens. false = Rare's (A held during a roll does nothing)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_side_cover_Thu03Dec, false, "Gameplay",
                    "Cover (Thu 3 Dec): a roll that should end in cover (the chain out of cover, or the roll into "
                    "cover) also takes cover BESIDE where Jo lands: Rare's scan is made along the roll, 45 degrees to "
                    "each side of it and straight to each side. Cover ahead is preferred; the end is still picked by "
                    "the roll's direction. false = only along the roll (and, for the chain, the wall she left and the "
                    "view)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_entry_hold_a_Thu03Dec, false, "Gameplay",
                    "Cover (Thu 3 Dec): after a roll has taken Jo into cover (the chain or the roll into cover), an A "
                    "still held from the roll is not read as Rare's leave-cover press until it has been released "
                    "once. false = Rare's read")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_camera_log_Wed02Dec, false, "Debug",
                    "Log only (Wed 2 Dec, Stage 3): one line per frame for the first 40 frames of every roll out of "
                    "cover (and, with the roll into cover on, every roll): the camera position, Jo's view yaw / pitch, "
                    "her height, Rare's roll camera offset and the camera vector")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_camera_Tue01Dec, false, "Gameplay",
                    "Cover (overnight Tue 1 Dec): a roll out of STANDING tall cover takes the camera from the cover view "
                    "straight to the roll's chase view behind Jo. Rare's 0.3 s exit blend aimed at the gameplay camera, "
                    "which early in a roll is still at her eye, so the camera swept through her at hip height. Crouched "
                    "and low cover keep Rare's. false = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_8220CF68); // a camera mode of a camera owner (owner, id): mode 0 = the gameplay camera
REX_EXTERN(sub_825AAAD0); // Rare's cover press (player, target = player): the candidate's entry (cover_log_tu3's hook)
REX_EXTERN(sub_82505528); // Rare's world ray (r3 &from, r4 &to, r5 &hit out, r6 the player): r3 = hit
REX_EXTERN(sub_82276AD0); // Rare's height blend (r3 &blend, f1 from, f2 to, f3 time; time <= 0 = set now)
REX_EXTERN(__imp__sub_82504F68); // (type, crouched, &set) -> side: the entry's end pick
REX_EXTERN(__imp__sub_82501A00); // Rare's cover scanner, one probe step a call (cover_log_tu3.cpp has the hook)
REX_EXTERN(__imp__sub_825AAAD0); // Rare's cover press without cover_log_tu3's C3 refusal (we check freshness here)
REX_EXTERN(sub_82151210);        // (character) -> &position, as Rare's detection reads it
REX_EXTERN(sub_824FFFC0);        // (player) -> the cover pose clip (12 / 14 low corners, 16 / 18 tall crouched, 20 low top)
uint32_t PdzCoverCommitFrame_Wed02Dec(uint32_t player); // cover_log_tu3.cpp

namespace
{
  constexpr uint32_t kInputCoverMode = 0x6F6; // input byte: 0 = Hold Cover Mode, else Toggle
  constexpr uint32_t kDodgeBit = 1u << 15;    // action 15 = Dodge (LB)
  constexpr uint32_t kViewYaw = 0x1670;       // degrees
  constexpr uint32_t kWallYaw = 0x1CE8;       // radians: the direction into the wall
  constexpr uint32_t kCoverAnchor = 0x1CF0;   // vec3: where the cover pose is anchored
  constexpr uint32_t kPosition = 0x30;        // vec3
  constexpr uint32_t kRollTimer = 0xF14;      // float: > 0 while rolling

  struct RollOut
  {
    bool pending = false;  // exit made this frame: the roll start gets the press on the next roll tick
    bool tracking = false; // a roll from cover is running (log its end)
    bool seen_rolling = false;
    uint32_t frame = 0, player = 0;
    float wall_yaw = 0.0f; // radians, into the wall
    float anchor[3] = {}, start[3] = {};
    float stick[2] = {}, used[2] = {};
    const char *why = "";
    uint32_t count = 0;
    bool tall_standing = false; // (overnight A3) from standing tall cover: the chase camera is held back early
    bool crouched_pose = false; // (Wed 2 Dec evening, Part 4) the cover position was a crouched one
    bool cam_hold = false;
    uint32_t cam_frames = 0;
  };
  RollOut g_roll;

  // (Thu 3 Dec) after a roll's cover entry: the A held through the roll is not Rare's leave-cover press (Toggle mode:
  // action 18 pressed, read at 825002FC) until it has been let go once.
  constexpr uint32_t kLeaveBits = (1u << 18) | (1u << 7); // the cover action and the context action (both on A)
  struct HoldA
  {
    bool on = false;
    uint32_t player = 0, frame = 0, swallowed = 0;
  };
  HoldA g_hold_a;
  struct ExitCause
  {
    uint32_t frame = 0, logged = 0;
  };
  ExitCause g_exit_cause;

  // 1b (Wed 2 Dec): the chain into the next cover. The cooldown (+0x1D60, TU3's 1 s after an exit: the instant exit
  // at 825006F4 sets it; it is not counted down while rolling) is cleared during a roll-out roll; an A (action 7)
  // pressed during that roll is kept and, when the roll ends, given to Rare's context action (sub_825AA9C0, at
  // 825A7C1C, right after the cover tick that raised the prompt) on a frame where Rare's prompt (+6696) and a cover
  // candidate (+7500) are up: Rare's own press path, Rare's own entry.
  constexpr uint32_t kCoverCooldown = 0x1D60; // float, s
  constexpr uint32_t kPrompt = 0x1A28;        // +6696: the context prompt raised this tick
  constexpr uint32_t kCandidate = 0x1D4C;     // +7500: the cover on offer
  constexpr uint32_t kActionA = 1u << 7;      // action 7 = the context action (A)
  bool ChainOn() { return REXCVAR_GET(pdz_cover_roll_chain_Wed02Dec); }
  bool RollInOn() { return REXCVAR_GET(pdz_cover_roll_into_cover_Wed02Dec); }
  bool KeepCrouchOn() { return REXCVAR_GET(pdz_cover_roll_keep_crouch_Wed02Dec); }

  // ---- (Wed 2 Dec evening) Parts 3-5: a roll that ends in cover, and the crouched roll-out
  constexpr uint32_t kHeight = 0x1678;          // +5752 Rare's height blend: +0 the height now, +4 time left
  constexpr uint32_t kHeightDir = 0x1684;       // +5764 = the blend's +12: < 0 after a move down (crouching / crouched)
  constexpr uint32_t kRollWasCrouched = 0xF34;  // +3892 u8: crouched at the roll's start (no stand-up at its end)
  constexpr uint32_t kHeightTable = 0x82D6BFDC; // -> +12 -> +56 the standing height, +60 the crouch height
  constexpr uint32_t kCandidateYaw = 0x1D5C;    // +7516 the candidate wall's yaw (radians, into the wall)
  constexpr uint32_t kLatchOrigin = 0x18EC;     // +6380 where the committed candidate's scan was made
  constexpr uint32_t kInputHeld = 0x718;        // -> u32: actions held this frame
  constexpr float kFreshCm = 40.0f;             // a scan from where Jo stands (C3's distance)

  // One roll of player 1 (any roll), watched in the roll tick.
  struct RollTrack
  {
    bool rolling = false, from_cover = false, crouched = false, a_pressed = false, a_held = false;
    uint32_t player = 0, start_frame = 0, a_frame = 0, count = 0;
    float start[3] = {};
  };
  RollTrack g_track;

  // A roll that should end in Rare's cover entry: kind 1 = the chain (a roll out of cover with A pressed during it),
  // kind 2 = the roll INTO cover (a roll from open ground with A held at its end).
  struct RollEntry
  {
    bool armed = false, waiting_logged = false, crouched = false, refused_logged = false;
    int kind = 0, yaw_calls = 0;
    uint32_t player = 0, roll_start = 0, roll_end = 0, a_frame = 0;
    float dir[2] = {}, end[3] = {}, latch_at_end[3] = {};
    std::chrono::steady_clock::time_point end_at{};
  };
  RollEntry g_entry;
  uint32_t g_counts[3][2] = {}; // per kind: armed, entered
  uint32_t g_side_want = 0;     // 1 = A, 2 = B: the entry's end pick sees only that end's bits (around our press)
  uint32_t g_side_before = 0, g_side_after = 0, g_side_got = 0;
  const char *KindName(int kind) { return kind == 1 ? "ROLL CHAIN" : "ROLL-IN"; }

  float LoadF(const uint8_t *b, uint32_t a); // (defined below)
  bool Heights(const uint8_t *b, float &stand, float &crouch)
  {
    const uint32_t t = Load32(b, kHeightTable);
    const uint32_t h = Ptr(t) ? Load32(b, t + 12) : 0;
    if (!Ptr(h))
    {
      return false;
    }
    stand = LoadF(b, h + 56);
    crouch = LoadF(b, h + 60);
    return true;
  }
  std::string HeightText(const uint8_t *b, uint32_t ch)
  {
    float stand = 0.0f, crouch = 0.0f;
    const bool ok = Heights(b, stand, crouch);
    const float h = LoadF(b, ch + kHeight), dir = LoadF(b, ch + kHeightDir);
    return fmt::format("height {:.1f} ({}; stand {:.1f}, crouch {:.1f}), +5764 {:+.2f} ({})", h,
                       !ok ? "?" : h == crouch ? "CROUCHED" : h == stand ? "standing" : "between", stand, crouch, dir,
                       dir < 0.0f ? "crouch state" : "stand state");
  }

  float LoadF(const uint8_t *b, uint32_t a)
  {
    const uint32_t v = Load32(b, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  void StoreF(uint8_t *b, uint32_t a, float f)
  {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    Store32(b, a, v);
  }
  // Distance from the wall plane through the anchor, along the away-from-wall direction (cm; larger = farther).
  float AwayDistance(const float p[3], const float anchor[3], float wall_yaw)
  {
    const float ax = -std::sin(wall_yaw), az = -std::cos(wall_yaw); // away = minus "into the wall" (yaw: atan2(x, z))
    return (p[0] - anchor[0]) * ax + (p[2] - anchor[2]) * az;
  }
} // namespace

// (Stage 3) Rare's cover pose clip, recorded every frame of states 2-4 (the cover fire test hook below), and the
// crouched dive for a roll out of a crouched pose.
namespace
{
  uint32_t g_pose = 0, g_pose_player = 0, g_pose_frame = 0;
  bool g_force_crouch_dive = false; // set around the roll tick that starts a roll out of a crouched pose
  uint32_t g_force_player = 0;
} // namespace
bool PdzCoverCrouchedPose_Wed02Dec(uint32_t player)
{
  const uint8_t *b = Base();
  if (player != g_pose_player || Load32(b, kFrameCounter) - g_pose_frame > 4)
  {
    return false; // unknown: Rare's standing dive
  }
  return g_pose == 12 || g_pose == 14 || g_pose == 16 || g_pose == 18 || g_pose == 20;
}
// Before 8250677C / 825067C4 in the roll start: f0 = Jo's height, f13 = the crouch height (equal = the crouched dive).
void PdzCoverCrouchDive_Wed02Dec(PPCRegister &f0, PPCRegister &f13, PPCRegister &r31)
{
  if (g_force_crouch_dive && r31.u32 == g_force_player)
  {
    f0.f64 = f13.f64;
  }
}

void PdzCoverRecordPose_Wed02Dec(PPCContext &ctx, uint8_t *base, uint32_t player)
{
  rex::CallFrame f(ctx);
  f.ctx.r3.u64 = player;
  sub_824FFFC0(f.ctx, base);
  g_pose = f.ctx.r3.u32;
  g_pose_player = player;
  g_pose_frame = Load32(base, kFrameCounter);
}

// 1. Before 8250034C (clrlwi r28,r11,24: r11 = "exit wanted"), r31 = the player.
void PdzCoverRollOutRequest_Tue01Dec(PPCRegister &r11, PPCRegister &r31)
{
  uint8_t *b = Base();
  const uint32_t player = r31.u32;
  if (!SoloPlayerOne(b, player))
  {
    return;
  }
  const uint32_t state = Load32(b, player + kCoverState);
  const uint32_t input = Load32(b, player + kInputBlock);
  // (Thu 3 Dec) the A held through a roll that ended in cover: not a leave-cover press until released once
  if (g_hold_a.on && g_hold_a.player == player)
  {
    const uint32_t frame = Load32(b, kFrameCounter);
    const uint32_t held_p = Ptr(input) ? Load32(b, input + 0x718) : 0;
    const uint32_t held = Ptr(held_p) ? Load32(b, held_p) : 0;
    if (!REXCVAR_GET(pdz_cover_roll_entry_hold_a_Thu03Dec) || !(held & kLeaveBits) || frame - g_hold_a.frame > 1200)
    {
      g_hold_a.on = false;
      REXLOG_INFO("pdz_cover: ROLL ENTRY: A {} {} frames after the entry ({} leave-cover press(es) from the held A not "
                  "passed on): A leaves cover again as Rare's",
                  (held & kLeaveBits) ? "watch ended" : "let go", frame - g_hold_a.frame, g_hold_a.swallowed);
    }
    else if ((r11.u32 & 0xFF) != 0 && Ptr(input) && b[input + 0x6F6] != 0)
    {
      r11.u64 = 0;
      if (g_hold_a.swallowed++ == 0)
      {
        REXLOG_INFO("pdz_cover: ROLL ENTRY: Rare read the A held since the roll as a leave-cover press {} frames after "
                    "the entry (state {}): not passed on (Jo stays; let go of A and press again to leave)",
                    frame - g_hold_a.frame, state);
      }
    }
  }
  // (Thu 3 Dec) why a stay ends, one line: Rare's leave-cover press, or the cover lost (the in-cover rescan found none)
  if (state >= 2 && state <= 4)
  {
    const bool wanted = (r11.u32 & 0xFF) != 0, lost = Load32(b, player + kCoverType) == 0;
    const uint32_t frame = Load32(b, kFrameCounter);
    if ((wanted || lost) && frame - g_exit_cause.frame > 60 && g_exit_cause.logged < 300)
    {
      ++g_exit_cause.logged;
      REXLOG_INFO("pdz_cover: EXIT cause (state {}): {}", state,
                  wanted && lost ? "the leave-cover press, and the cover type is 0"
                  : wanted       ? "Rare's leave-cover press (A in Toggle mode, A let go in Hold mode)"
                                 : "COVER LOST: the in-cover rescan from the latched place found no cover (type 0)");
    }
    if (wanted || lost)
    {
      g_exit_cause.frame = frame;
    }
  }
  if (!REXCVAR_GET(pdz_cover_roll_out_Tue01Dec))
  {
    return;
  }
  if ((state != 3 && state != 4) || !Ptr(input) || b[input + kInputCoverMode] == 0 ||
      !(PressedBits(b, input) & kDodgeBit))
  {
    return; // not in cover, Hold Cover Mode (LB is Rare's jump there), or no Dodge press this frame
  }
  r11.u64 = 1;
  g_roll.pending = true;
  {
    const uint32_t side = Load32(b, player + 0x1CB4);
    g_roll.tall_standing = (side == 0x08 || side == 0x10) && LoadF(b, player + 0x1684) >= 0.0f;
    // (Part 4) a crouched position: crouched at a tall wall (+0x1684 < 0), or any low cover (no upper-height pass
    // in the type: the low wall's top and the low corners are crouched poses while the stance itself stays standing)
    // (Stage 3) from Rare's pose clip, recorded each cover frame: the crouched positions only (the low wall's top
    // 20, the low corners 12 / 14, crouched at a tall wall 16 / 18). Standing tall cover is never one.
    g_roll.crouched_pose = PdzCoverCrouchedPose_Wed02Dec(player);
    g_roll.cam_hold = false;
    g_roll.cam_frames = 0;
  }
  g_roll.tracking = false;
  g_roll.frame = Load32(b, kFrameCounter);
  g_roll.player = player;
  g_roll.wall_yaw = LoadF(b, player + kWallYaw);
  for (int i = 0; i < 3; ++i)
  {
    g_roll.anchor[i] = LoadF(b, player + kCoverAnchor + 4 * i);
    g_roll.start[i] = LoadF(b, player + kPosition + 4 * i);
  }
  REXLOG_INFO("pdz_cover: ROLL-OUT requested (LB in cover, state {}): instant exit; wall yaw {:.0f} deg, view yaw {:.0f} "
              "deg, at ({:.0f} {:.0f} {:.0f}), {:.0f} cm from the wall line",
              state, g_roll.wall_yaw * 57.29578f, LoadF(b, player + kViewYaw), g_roll.start[0], g_roll.start[1],
              g_roll.start[2], AwayDistance(g_roll.start, g_roll.anchor, g_roll.wall_yaw));
}

// 1b. Before 82500394 (cmpwi cr6,r7,3: state 3 takes the animated exit): true = Rare's instant exit (825004F4).
bool PdzCoverRollOutInstant_Tue01Dec(PPCRegister &r31)
{
  return g_roll.pending && r31.u32 == g_roll.player && Load32(Base(), kFrameCounter) == g_roll.frame;
}

// (Wed 2 Dec evening) Rare's world ray (mask 2, the world, not characters): true = something hit between from and to.
namespace
{
  bool WorldRay(PPCContext &ctx, uint8_t *b, uint32_t player, const float from[3], const float to[3])
  {
    const uint32_t buf = (ctx.r1.u32 - 0x600) & ~0xFu;
    for (int i = 0; i < 3; ++i)
    {
      StoreF(b, buf + 4 * i, from[i]);
      StoreF(b, buf + 16 + 4 * i, to[i]);
    }
    rex::CallFrame f(ctx);
    f.ctx.r1.u64 = buf - 0x800;
    f.ctx.r3.u64 = buf;
    f.ctx.r4.u64 = buf + 16;
    f.ctx.r5.u64 = buf + 32;
    f.ctx.r6.u64 = player;
    sub_82505528(f.ctx, b);
    return (f.ctx.r3.u32 & 0xFF) != 0;
  }

  // How far the wall goes from where Jo stands towards one end (sign +1 = the A end): rays into the wall every 20 cm
  // along it, at the height in use; the first miss is the end. False = not within 4 m.
  bool EndDistance(PPCContext &ctx, uint8_t *b, uint32_t player, float sign, bool upper, float wall_yaw, float &out)
  {
    const float ix = std::sin(wall_yaw), iz = std::cos(wall_yaw);                  // into the wall
    const float ax = -std::cos(wall_yaw) * sign, az = std::sin(wall_yaw) * sign; // along it, towards that end
    float p[3];
    for (int i = 0; i < 3; ++i)
    {
      p[i] = LoadF(b, player + kPosition + 4 * i);
    }
    const float h = upper ? 120.0f : 45.0f;
    for (float s = 20.0f; s <= 400.0f; s += 20.0f)
    {
      const float from[3] = {p[0] + ax * s - ix * 20.0f, p[1] + h, p[2] + az * s - iz * 20.0f};
      const float to[3] = {from[0] + ix * 190.0f, from[1], from[2] + iz * 190.0f};
      if (!WorldRay(ctx, b, player, from, to))
      {
        out = s;
        return true;
      }
    }
    return false;
  }

  // The end Rare's entry should take (1 = A, 2 = B, 0 = Rare's own pick) and why.
  uint32_t PickEnd(PPCContext &ctx, uint8_t *b, uint32_t player, const RollEntry &e, std::string &why)
  {
    const uint32_t type = Load32(b, player + kCandidate) & 0xFF;
    const bool upper = (type & 0x18) == 0x18;                                          // both upper ends (tall cover)
    const bool low = (type & 0x18) == 0 && (type & 0x04) == 0 && (type & 0x03) == 0x03; // both low corners, no top
    if (!upper && !low)
    {
      why = (type & 0x18) ? "one end only: Rare's pick"
            : (type & 0x04) ? "the low wall's top: Rare's pick (over the top)"
                            : "one end only: Rare's pick";
      return 0;
    }
    const float w = LoadF(b, player + kCandidateYaw);
    // The A end along the wall: (-cos w, +sin w) in x / z (from the owner's logs 151 / 152: wall yaw 0 -> the A end at
    // -x; wall yaw 90 -> at +z)
    const float ax = -std::cos(w), az = std::sin(w);
    const float d = e.dir[0] * ax + e.dir[1] * az;
    if (std::fabs(d) >= 0.34f)
    {
      why = fmt::format("by the roll's direction ({:.0f} deg along the wall, towards the {} end)",
                        std::asin(std::min(1.0f, std::fabs(d))) * 57.29578f, d > 0.0f ? "A" : "B");
      return d > 0.0f ? 1u : 2u;
    }
    float da = 0.0f, db = 0.0f;
    const bool fa = EndDistance(ctx, b, player, 1.0f, upper, w, da);
    const bool fb = EndDistance(ctx, b, player, -1.0f, upper, w, db);
    if (fa || fb)
    {
      const uint32_t end = fa && (!fb || da <= db) ? 1u : 2u;
      why = fmt::format("the roll heads straight at the wall: the nearer end ({}; A {}, B {})", end == 1 ? "A" : "B",
                        fa ? fmt::format("{:.0f} cm", da) : std::string("over 4 m"),
                        fb ? fmt::format("{:.0f} cm", db) : std::string("over 4 m"));
      return end;
    }
    why = "the roll heads straight at the wall and neither end is within 4 m: Rare's pick (side A first)";
    return 0;
  }
} // namespace

// (Wed 2 Dec evening, Parts 3 / 5) the entry's end pick (sub_82504F68 from the entry sub_824FD738: the set at 824FD86C,
// the side at 824FDC18). Around our press it sees only the wanted end's bits; every other call is Rare's.
REX_HOOK_RAW(sub_82504F68)
{
  const uint32_t lr = uint32_t(ctx.lr);
  if (g_side_want == 0 || (lr != 0x824FD870u && lr != 0x824FDC1Cu))
  {
    __imp__sub_82504F68(ctx, base);
    return;
  }
  const uint32_t type = ctx.r3.u32;
  const uint32_t keep = type & (g_side_want == 1 ? ~0x12u : ~0x09u);
  if (keep & 0x1Fu)
  {
    ctx.r3.u64 = keep;
  }
  __imp__sub_82504F68(ctx, base);
  if (lr == 0x824FDC1Cu)
  {
    g_side_before = type;
    g_side_after = keep;
    g_side_got = ctx.r3.u32;
  }
}

// 2. Before 825066CC in the roll start (r30 = Dodge pressed this tick; the move stick at r1 +112 (x) / +108 (y)).
void PdzCoverRollOutStart_Tue01Dec(PPCRegister &r1, PPCRegister &r30, PPCRegister &r31)
{
  if (!g_roll.pending || r31.u32 != g_roll.player)
  {
    return;
  }
  uint8_t *b = Base();
  const uint32_t frame = Load32(b, kFrameCounter);
  if (frame - g_roll.frame > 3)
  {
    g_roll.pending = false;
    REXLOG_INFO("pdz_cover: ROLL-OUT: no roll tick within 3 frames of the exit: plain exit");
    return;
  }
  g_roll.pending = false;
  const float sx = LoadF(b, r1.u32 + 112), sy = LoadF(b, r1.u32 + 108);
  g_roll.stick[0] = sx;
  g_roll.stick[1] = sy;
  // the wall's "away" direction in the stick's frame (forward = the view yaw; right = view yaw + 90 degrees)
  const float view = LoadF(b, r31.u32 + kViewYaw) * 0.0174533f;
  const float away = g_roll.wall_yaw + 3.14159265f;
  const float rel = away - view;
  // The stick's x is mirrored against this yaw convention (measured Tue 1 Dec: with x = +sin the centred roll went 64
  // degrees off the away direction, and stick-right rolls went into the wall).
  const float ax = -std::sin(rel), ay = std::cos(rel);
  const float len = std::sqrt(sx * sx + sy * sy);
  const float into = sx * ax + sy * ay; // < 0: the stick has a part towards the wall
  float ux = sx, uy = sy;
  if (len < 0.3f)
  {
    ux = ax;
    uy = ay;
    g_roll.why = "stick centred: away from the wall";
  }
  else if (into < 0.0f)
  {
    // the part towards the wall taken out: a mostly sideways push rolls along the wall, the rest straight away
    const float tx = sx - into * ax, ty = sy - into * ay;
    const float tl = std::sqrt(tx * tx + ty * ty);
    if (tl >= 0.5f * len)
    {
      ux = tx / tl * len;
      uy = ty / tl * len;
      g_roll.why = "stick partly into the wall: along the wall";
    }
    else
    {
      ux = ax;
      uy = ay;
      g_roll.why = "stick into the wall: away from the wall instead";
    }
  }
  else
  {
    g_roll.why = "the move stick's direction";
  }
  StoreF(b, r1.u32 + 112, ux);
  StoreF(b, r1.u32 + 108, uy);
  g_roll.used[0] = ux;
  g_roll.used[1] = uy;
  r30.u64 = 1;
  g_roll.tracking = true;
  g_roll.seen_rolling = false;
  ++g_roll.count;
  REXLOG_INFO("pdz_cover: ROLL-OUT roll started {} frame(s) after the exit: stick ({:+.2f} {:+.2f}) -> ({:+.2f} {:+.2f}), "
              "{}; view yaw {:.0f} deg, away-from-wall in the stick's frame ({:+.2f} {:+.2f})",
              frame - g_roll.frame, sx, sy, ux, uy, g_roll.why, view * 57.29578f, ax, ay);
}

// (Wed 2 Dec evening, Parts 3 / 5) Rare's context actions for the player, at 825A7C1C right after the cover tick (the
// detection has run this frame). A roll that should end in cover (the chain, or the roll INTO cover) waits here until
// Rare's own scan has found cover from where Jo landed: the candidate's scan origin within 40 cm of her and committed
// at or after the roll's end (the chain used to take the candidate on offer at once: one scanned up to 2 m back, at
// the previous position). Then the end is picked by the roll's direction (or the nearer end) and Rare's cover press
// (sub_825AAAD0 -> the entry sub_824FD738) runs. Nothing fresh within 0.6 s = nothing happens.
// Also here: the stance at each cover exit (the mid-November report: the view crouched while the body stands).
REX_EXTERN(__imp__sub_825AA9C0);
namespace
{
  // (Stage 3) Rare's scanner run by us: from where Jo stands, along one yaw, its whole cycle (at most 15 calls), with
  // every field it keeps (probe / step / slots / scan origin / latch, its stamp, its outputs) put back afterwards, so
  // Rare's own detection is not disturbed. True when the cycle completed; o.type = 0: nothing found.
  struct ScanOut
  {
    uint32_t type = 0;
    float point[3] = {}, wall_yaw = 0.0f, yaw = 0.0f, dist = 0.0f;
    // (Thu 3 Dec) what the scanner itself latches for the cycle (+6360 the place, +6376 the height argument): Rare's
    // commit copies these, and the in-cover rescan scans from them
    float origin[3] = {}, height = 0.0f;
    int calls = 0;
  };
  bool OurScan(PPCContext &ctx, uint8_t *b, uint32_t player, float yaw, ScanOut &o)
  {
    constexpr uint32_t kFrom = 0x183C, kTo = 0x1904; // probe .. grace
    uint8_t save[kTo - kFrom], stamp[4], outs[20];
    std::memcpy(save, b + player + kFrom, sizeof(save));
    std::memcpy(stamp, b + player + 6212, 4);
    std::memcpy(outs, b + player + 7480, 20);
    Store32(b, player + 0x183C, 0);
    Store32(b, player + 0x1840, 0);
    uint32_t posp = 0;
    {
      rex::CallFrame f(ctx);
      f.ctx.r3.u64 = player;
      sub_82151210(f.ctx, b);
      posp = f.ctx.r3.u32;
    }
    const uint32_t buf = (ctx.r1.u32 - 0xA00) & ~0xFu; // +0 position, +16 yaw, +20 type out, +24 point out, +40 wall yaw
    const uint32_t sp = buf - 0x400;
    for (int i = 0; i < 3; ++i)
    {
      Store32(b, buf + 4 * i, Ptr(posp) ? Load32(b, posp + 4 * i) : Load32(b, player + kPosition + 4 * i));
    }
    StoreF(b, buf + 16, yaw);
    Store32(b, buf + 20, 0);
    Store32(b, sp + 84, buf + 40);
    bool complete = false;
    o = ScanOut{};
    o.yaw = yaw;
    for (int i = 0; i < 3; ++i)
    {
      o.origin[i] = LoadF(b, buf + 4 * i);
    }
    o.height = LoadF(b, player + 52) - LoadF(b, buf + 4);
    for (int c = 0; c < 15 && !complete; ++c)
    {
      rex::CallFrame f(ctx);
      f.ctx.r1.u64 = sp;
      f.ctx.r3.u64 = player;
      f.ctx.f1.f64 = 1.0 / 120.0;
      f.ctx.f2.f64 = double(o.height);
      f.ctx.r5.u64 = buf;
      f.ctx.r6.u64 = buf + 16;
      f.ctx.r8.u64 = player + 6212;
      f.ctx.r9.u64 = buf + 20;
      f.ctx.r10.u64 = buf + 24;
      __imp__sub_82501A00(f.ctx, b);
      ++o.calls;
      complete = (f.ctx.r3.u32 & 0xFF) != 0;
    }
    if (complete)
    {
      o.type = Load32(b, buf + 20);
      for (int i = 0; i < 3; ++i)
      {
        o.point[i] = LoadF(b, buf + 24 + 4 * i);
      }
      o.wall_yaw = LoadF(b, buf + 40);
      const float dx = o.point[0] - LoadF(b, buf), dz = o.point[2] - LoadF(b, buf + 8);
      o.dist = std::sqrt(dx * dx + dz * dz);
    }
    std::memcpy(b + player + kFrom, save, sizeof(save));
    std::memcpy(b + player + 6212, stamp, 4);
    std::memcpy(b + player + 7480, outs, 20);
    return complete;
  }
  // What Rare's detection commits (82501FBC-82501FF4): the candidate, its scan's place / yaw / height argument (Rare
  // copies the scanner's own +6360 / +6372 / +6376), the grace cleared.
  // (Thu 3 Dec) the place is the SCAN's (the model position sub_82151210 gives, about 65 cm below the player origin
  // +0x30) and the height argument is the scan's. Stage 3 stored the player origin and left the height: the in-cover
  // rescan (82501238: from +6380, along +6392, height +6396) then ran 65 cm too high, passed over every low wall,
  // found nothing and ended the stay: Jo popped out 1.2 s after every roll entry at low cover.
  void Commit(uint8_t *b, uint32_t player, const ScanOut &o)
  {
    Store32(b, player + kCandidate, o.type);
    for (int i = 0; i < 3; ++i)
    {
      StoreF(b, player + 0x1D50 + 4 * i, o.point[i]);
      StoreF(b, player + kLatchOrigin + 4 * i, o.origin[i]);
    }
    StoreF(b, player + kCandidateYaw, o.wall_yaw);
    StoreF(b, player + 6392, o.yaw);
    StoreF(b, player + 6396, o.height);
    b[player + 6400] = 0;
  }
  float AngleDeg(float a, float c)
  {
    float d = std::fmod((a - c) * 57.29578f, 360.0f);
    d = d > 180.0f ? d - 360.0f : d < -180.0f ? d + 360.0f : d;
    return d;
  }
  // The best of Rare's scan along the given yaws: the nearest cover point. (Thu 3 Dec) the first n_ahead yaws are
  // "ahead": the nearest of those wins unless cover in another direction is more than 60 cm nearer.
  bool BestScan(PPCContext &ctx, uint8_t *b, uint32_t player, const float *yaws, int n, ScanOut &best, std::string &tried,
                int n_ahead = 0)
  {
    bool found = false, found_ahead = false;
    ScanOut ahead;
    for (int i = 0; i < n; ++i)
    {
      ScanOut o;
      const bool ok = OurScan(ctx, b, player, yaws[i], o);
      tried += fmt::format("{}{:.0f} deg: {}", tried.empty() ? "" : ", ", yaws[i] * 57.29578f,
                           !ok ? std::string("no complete cycle")
                           : o.type ? fmt::format("type {:#x} at {:.0f} cm", o.type, o.dist)
                                    : std::string("nothing"));
      if (ok && o.type && (!found || o.dist < best.dist))
      {
        best = o;
        found = true;
      }
      if (ok && o.type && i < n_ahead && (!found_ahead || o.dist < ahead.dist))
      {
        ahead = o;
        found_ahead = true;
      }
    }
    if (found_ahead && ahead.dist <= best.dist + 60.0f)
    {
      best = ahead;
    }
    return found;
  }
  struct PreScan
  {
    bool have = false;
    ScanOut o;
    uint32_t frame = 0;
  };
  PreScan g_prescan;
  constexpr float kReachCm = 170.0f; // Rare's cover rays reach about 1.7 m

  struct ExitWatch
  {
    uint32_t last_state = 0, exit_frame = 0, logged = 0;
    bool pending_after = false;
  };
  ExitWatch g_exit;
  float Dist2d(const float a[3], const float c[3])
  {
    return std::sqrt((a[0] - c[0]) * (a[0] - c[0]) + (a[2] - c[2]) * (a[2] - c[2]));
  }
} // namespace
REX_HOOK_RAW(sub_825AA9C0)
{
  const uint32_t player = ctx.r3.u32;
  if (!SoloPlayerOne(base, player))
  {
    __imp__sub_825AA9C0(ctx, base);
    return;
  }
  const uint32_t frame = Load32(base, kFrameCounter);
  const uint32_t state = Load32(base, player + kCoverState);
  // the stance at a cover exit and 1 s after it (log only)
  {
    ExitWatch &x = g_exit;
    if (state == 0 && x.last_state != 0 && x.logged < 200)
    {
      ++x.logged;
      x.exit_frame = frame;
      x.pending_after = true;
      REXLOG_INFO("pdz_cover: EXIT (state {} -> 0): {}", x.last_state, HeightText(base, player));
    }
    else if (x.pending_after && state == 0 && frame - x.exit_frame >= 120)
    {
      x.pending_after = false;
      REXLOG_INFO("pdz_cover: EXIT +1 s: {}{}", HeightText(base, player),
                  LoadF(base, player + kRollTimer) > 0.0f ? " (rolling)" : "");
    }
    else if (state != 0)
    {
      x.pending_after = false;
    }
    x.last_state = state;
  }
  RollEntry &e = g_entry;
  // (Stage 3) the last frames of a roll that may end in cover: Rare's scan along the roll from where Jo is
  {
    const RollTrack &r = g_track;
    const float left = LoadF(base, player + kRollTimer);
    const bool intent = r.rolling && r.player == player &&
                        ((r.from_cover && ChainOn() && r.a_pressed) || (!r.from_cover && RollInOn() && r.a_held));
    if (intent && left > 0.0f && left <= 0.15f)
    {
      const float dx = LoadF(base, player + kPosition) - r.start[0], dz = LoadF(base, player + kPosition + 8) - r.start[2];
      if (dx * dx + dz * dz > 100.0f)
      {
        ScanOut o;
        const float yaw = std::atan2(dx, dz);
        if (OurScan(ctx, base, player, yaw, o) && o.type)
        {
          g_prescan.have = true;
          g_prescan.o = o;
          g_prescan.frame = frame;
        }
      }
    }
    else if (!r.rolling && !e.armed)
    {
      g_prescan.have = false;
    }
  }
  if (!e.armed || player != e.player)
  {
    __imp__sub_825AA9C0(ctx, base);
    return;
  }
  const char *what = KindName(e.kind);
  const bool on = e.kind == 1 ? ChainOn() : RollInOn();
  const float since_ms = float(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - e.end_at).count());
  float here[3];
  for (int i = 0; i < 3; ++i)
  {
    here[i] = LoadF(base, player + kPosition + 4 * i);
  }
  // TU3's 1 s cover block (+0x1D60) is lifted while a roll that should end in cover is armed
  if (on && LoadF(base, player + kCoverCooldown) > 0.0f)
  {
    StoreF(base, player + kCoverCooldown, 0.0f);
  }
  const float roll_yaw = std::atan2(e.dir[0], e.dir[1]);
  if (!on || state != 0 || since_ms > 600.0f)
  {
    e.armed = false;
    std::string fan;
    if (on && state == 0)
    {
      // what Rare's scan could see from here, all round (every 45 degrees)
      float yaws[8];
      for (int k = 0; k < 8; ++k)
      {
        yaws[k] = roll_yaw + float(k) * 0.785398f;
      }
      ScanOut best;
      std::string tried;
      if (BestScan(ctx, base, player, yaws, 8, best, tried))
      {
        fan = fmt::format("; the nearest cover Rare's scan sees from here: type {:#x}, {:.0f} cm away, {:+.0f} deg from "
                          "the roll", best.type, best.dist, AngleDeg(best.yaw, roll_yaw));
      }
      else
      {
        fan = "; Rare's scan sees no cover from here in any direction (every 45 deg)";
      }
    }
    REXLOG_INFO("pdz_cover: {}: {} ({} frames after the roll's end): nothing happens (a plain roll){}", what,
                !on ? "switched off" : state != 0 ? "cover was taken another way" : "NO COVER within 0.6 s", frame - e.roll_end,
                fan);
    __imp__sub_825AA9C0(ctx, base);
    return;
  }
  // Rare's scan from where Jo landed: along the roll; for the chain also towards the wall she left and along the view
  // (Thu 3 Dec) and to the sides: 45 degrees each side of the roll (still "ahead"), then straight left and right
  // (cover right beside where she lands). The side scans run on the first frame and every 4th after it.
  float yaws[7];
  int n = 0, n_ahead = 1;
  yaws[n++] = roll_yaw;
  const bool sides = REXCVAR_GET(pdz_cover_roll_side_cover_Thu03Dec) && (frame - e.roll_end) % 4 == 0;
  if (sides)
  {
    yaws[n++] = roll_yaw + 0.785398f;
    yaws[n++] = roll_yaw - 0.785398f;
    n_ahead = 3;
    yaws[n++] = roll_yaw + 1.570796f;
    yaws[n++] = roll_yaw - 1.570796f;
  }
  if (e.kind == 1)
  {
    yaws[n++] = g_roll.wall_yaw;
    yaws[n++] = LoadF(base, player + kViewYaw) * 0.0174533f;
  }
  ScanOut best;
  std::string tried, source;
  bool found = BestScan(ctx, base, player, yaws, n, best, tried, n_ahead);
  if (found && best.dist > kReachCm)
  {
    found = false; // out of reach of Rare's entry
    tried += fmt::format(" (the nearest is {:.0f} cm away: out of reach)", best.dist);
  }
  if (found)
  {
    source = fmt::format("Rare's scan from where Jo landed ({})", tried);
    Commit(base, player, best);
  }
  else
  {
    // the candidate already on offer, when its cover point is within reach of where Jo landed
    const uint32_t ctype = Load32(base, player + kCandidate);
    float cp[3];
    for (int i = 0; i < 3; ++i)
    {
      cp[i] = LoadF(base, player + 0x1D50 + 4 * i);
    }
    const float cd = Dist2d(cp, here);
    if (ctype && cd <= kReachCm)
    {
      found = true;
      best.type = ctype;
      best.dist = cd;
      source = fmt::format("the candidate on offer (its cover point {:.0f} cm from Jo; our scan: {})", cd, tried);
    }
    else if (g_prescan.have && frame - g_prescan.frame < 30)
    {
      const float pd = Dist2d(g_prescan.o.point, here);
      if (pd <= kReachCm)
      {
        found = true;
        best = g_prescan.o;
        best.dist = pd;
        source = fmt::format("Rare's scan in the roll's last frames ({} frames before its end; from here: {})",
                             e.roll_end - g_prescan.frame, tried);
        Commit(base, player, best);
      }
    }
  }
  if (!found)
  {
    if (!e.waiting_logged)
    {
      e.waiting_logged = true;
      REXLOG_INFO("pdz_cover: {}: no cover from where Jo landed yet (Rare's scan: {}); trying each frame for 0.6 s", what,
                  tried);
    }
    __imp__sub_825AA9C0(ctx, base);
    return;
  }
  std::string why;
  const uint32_t want = PickEnd(ctx, base, player, e, why);
  g_side_want = want;
  g_side_before = g_side_after = g_side_got = 0;
  {
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = player;
    f.ctx.r4.u64 = player;
    __imp__sub_825AAAD0(f.ctx, base); // Rare's cover press (the freshness is checked above)
  }
  g_side_want = 0;
  const uint32_t st = Load32(base, player + kCoverState);
  if (st == 0 && since_ms <= 500.0f)
  {
    // (Thu 3 Dec) Rare's press did not enter (the entry refused this frame): tried again each frame of the 0.6 s
    if (!e.refused_logged)
    {
      e.refused_logged = true;
      REXLOG_INFO("pdz_cover: {}: Rare's cover press did not enter {} frames after the roll's end (type {:#x} {:.0f} cm "
                  "from Jo, from {}): trying again each frame", what, frame - e.roll_end,
                  Load32(base, player + kCandidate), best.dist, source);
    }
    __imp__sub_825AA9C0(ctx, base);
    return;
  }
  e.armed = false;
  g_prescan.have = false;
  if (st == 1)
  {
    ++g_counts[e.kind][1];
    // the A held through the roll must not leave the cover again (PdzCoverRollOutRequest_Tue01Dec)
    const uint32_t input = Load32(base, player + kInputBlock);
    const uint32_t held_p = Ptr(input) ? Load32(base, input + kInputHeld) : 0;
    if (REXCVAR_GET(pdz_cover_roll_entry_hold_a_Thu03Dec) && Ptr(held_p) && (Load32(base, held_p) & kLeaveBits))
    {
      g_hold_a = HoldA{.on = true, .player = player, .frame = frame};
    }
  }
  REXLOG_INFO("pdz_cover: {}: Rare's cover entry {} frames after the roll's end (A at +{} frames of the roll), type {:#x} "
              "{:.0f} cm from Jo, from {}: {}; end: {}{}; {} ({} of {} such rolls entered)",
              what, frame - e.roll_end, e.a_frame - e.roll_start, Load32(base, player + kCandidate), best.dist, source,
              st == 1 ? "Jo enters the cover" : "Rare did not enter (no cover taken)", why,
              g_side_got ? fmt::format(" -> side {:#x} (type {:#x} given as {:#x})", g_side_got, g_side_before, g_side_after)
                         : std::string(),
              LoadF(base, player + kHeightDir) < 0.0f ? "crouched" : "standing", g_counts[e.kind][1], g_counts[e.kind][0]);
  __imp__sub_825AA9C0(ctx, base);
}

// (Part 5) the roll-in's detection scan along the roll (cover_log_tu3.cpp asks for each detection scan).
int PdzCoverRollScanYaw_Wed02Dec(uint32_t player, float *yaw)
{
  RollEntry &e = g_entry;
  if (!e.armed || e.kind != 2 || player != e.player || !RollInOn())
  {
    return 0;
  }
  *yaw = std::atan2(e.dir[0], e.dir[1]);
  return e.yaw_calls++ == 0 ? 2 : 1;
}

// The roll tick: the end of a roll from cover is logged (where she ended, against the wall).
REX_EXTERN(__imp__sub_82506198);
namespace
{
  // (Stage 3) mode 0, the gameplay camera, of a character (0 = none): the roll writes its offset (+160..+168) and its
  // camera vector follows (+172..+180) at 10 m/s.
  uint32_t Mode0(PPCContext &ctx, uint8_t *b, uint32_t ch)
  {
    const uint32_t vt = Load32(b, ch);
    PPCFunc *owner_fn = Ptr(vt) ? pdz::GuestFunction(Load32(b, vt + 656), "the camera owner (roll-out camera)") : nullptr;
    if (!owner_fn)
    {
      return 0;
    }
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = ch;
    owner_fn(f.ctx, b);
    const uint32_t owner = f.ctx.r3.u32;
    if (!Ptr(owner))
    {
      return 0;
    }
    rex::CallFrame g(ctx);
    g.ctx.r3.u64 = owner;
    g.ctx.r4.u64 = 0;
    sub_8220CF68(g.ctx, b);
    return Ptr(g.ctx.r3.u32) ? g.ctx.r3.u32 : 0;
  }
  // (Stage 3) the per-frame roll camera log (pdz_cover_roll_camera_log_Wed02Dec), first 20 frames of a roll.
  struct CamLog
  {
    uint32_t roll = 0, frames = 0;
  };
  CamLog g_camlog;
  void LogRollCamera(PPCContext &ctx, uint8_t *b, uint32_t ch, uint32_t roll, bool from_cover, float timer)
  {
    if (g_camlog.roll != roll)
    {
      g_camlog = CamLog{.roll = roll};
    }
    if (g_camlog.frames >= 40)
    {
      return;
    }
    ++g_camlog.frames;
    const uint32_t views = Load32(b, 0x82D69048);
    const uint32_t m0 = Mode0(ctx, b, ch);
    REXLOG_INFO("pdz_cover: ROLL CAM roll {} ({}) frame {}: camera ({:.0f} {:.0f} {:.0f}); view yaw {:.1f} pitch {:.1f}; Jo "
                "at ({:.0f} {:.0f} {:.0f}) height {:.1f}; Rare's roll offset ({:.0f} {:.0f} {:.0f}) camera vector ({:.0f} "
                "{:.0f} {:.0f}); roll time left {:.3f} s; cover state {}",
                roll, from_cover ? "out of cover" : "open ground", g_camlog.frames,
                Ptr(views) ? LoadF(b, views + 948) : 0.0f, Ptr(views) ? LoadF(b, views + 952) : 0.0f,
                Ptr(views) ? LoadF(b, views + 956) : 0.0f, LoadF(b, ch + kViewYaw), LoadF(b, ch + kViewYaw + 4),
                LoadF(b, ch + kPosition), LoadF(b, ch + kPosition + 4), LoadF(b, ch + kPosition + 8), LoadF(b, ch + kHeight),
                m0 ? LoadF(b, m0 + 160) : 0.0f, m0 ? LoadF(b, m0 + 164) : 0.0f, m0 ? LoadF(b, m0 + 168) : 0.0f,
                m0 ? LoadF(b, m0 + 172) : 0.0f, m0 ? LoadF(b, m0 + 176) : 0.0f, m0 ? LoadF(b, m0 + 180) : 0.0f, timer,
                Load32(b, ch + kCoverState));
  }

  // Every roll of player 1: its start, the A button during it, its end; a roll that should end in cover is armed.
  void TrackRoll(uint8_t *b, uint32_t ch, float timer)
  {
    RollTrack &r = g_track;
    const uint32_t frame = Load32(b, kFrameCounter);
    const uint32_t input = Load32(b, ch + kInputBlock);
    const uint32_t held_p = Ptr(input) ? Load32(b, input + kInputHeld) : 0;
    const bool a_held = Ptr(held_p) && (Load32(b, held_p) & kActionA);
    const bool a_pressed = (PressedBits(b, input) & kActionA) != 0;
    if (!r.rolling && timer > 0.0f)
    {
      r = RollTrack{.count = r.count + 1};
      r.rolling = true;
      r.player = ch;
      r.start_frame = frame;
      r.from_cover = g_roll.tracking && g_roll.player == ch && frame - g_roll.frame <= 4;
      r.crouched = b[ch + kRollWasCrouched] != 0;
      for (int i = 0; i < 3; ++i)
      {
        r.start[i] = LoadF(b, ch + kPosition + 4 * i);
      }
      if (r.from_cover || RollInOn())
      {
        REXLOG_INFO("pdz_cover: ROLL {} started{}: {} at the start ({}); {}", r.count,
                    r.from_cover ? " (out of cover)" : " (open ground)", r.crouched ? "CROUCHED" : "standing",
                    r.crouched ? "Rare: no stand-up at the end" : "Rare stands her up at the end", HeightText(b, ch));
      }
      return;
    }
    if (!r.rolling || ch != r.player)
    {
      return;
    }
    if (timer > 0.0f)
    {
      if (a_pressed && !r.a_pressed)
      {
        r.a_pressed = true;
        r.a_frame = frame;
      }
      r.a_held = a_held;
      return;
    }
    // the roll's end
    r.rolling = false;
    float p[3];
    for (int i = 0; i < 3; ++i)
    {
      p[i] = LoadF(b, ch + kPosition + 4 * i);
    }
    const float dx = p[0] - r.start[0], dz = p[2] - r.start[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    const int kind = r.from_cover ? (ChainOn() && r.a_pressed ? 1 : 0) : (RollInOn() && (r.a_held || a_held) ? 2 : 0);
    if (r.from_cover || RollInOn())
    {
      REXLOG_INFO("pdz_cover: ROLL {} ended after {} frames: moved {:.0f} cm; {}; A {}{}", r.count, frame - r.start_frame,
                  len, HeightText(b, ch),
                  r.a_held || a_held ? "held at the end" : r.a_pressed ? "pressed during it" : "not pressed",
                  kind == 1   ? ": the chain into the next cover is armed"
                  : kind == 2 ? ": the roll INTO cover is armed"
                              : "");
    }
    if (kind == 0 || !(len > 1.0f))
    {
      return;
    }
    RollEntry &e = g_entry;
    e = RollEntry{};
    e.armed = true;
    e.kind = kind;
    e.player = ch;
    e.roll_start = r.start_frame;
    e.roll_end = frame;
    e.a_frame = r.a_pressed ? r.a_frame : frame;
    e.dir[0] = dx / len;
    e.dir[1] = dz / len;
    e.crouched = LoadF(b, ch + kHeightDir) < 0.0f;
    for (int i = 0; i < 3; ++i)
    {
      e.end[i] = p[i];
      e.latch_at_end[i] = LoadF(b, ch + kLatchOrigin + 4 * i);
    }
    e.end_at = std::chrono::steady_clock::now();
    ++g_counts[kind][0];
  }
} // namespace

REX_HOOK_RAW(sub_82506198)
{
  const uint32_t ch = ctx.r3.u32;
  const double roll_dt = ctx.f1.f64; // the roll tick's dt
  // (Part 4, Stage 3) the roll out of a crouched pose starts in this tick: Rare's crouched dive (its height test made
  // to pass, 8250677C / 825067C4), Rare's own crouch at Rare's speed (sub_82507158 -> sub_825AF1E0, 0.5 s), and no
  // stand-up at the end (+3892 = 1 once the roll has started). The height is never set at once.
  const bool force = g_roll.pending && ch == g_roll.player && g_roll.crouched_pose && KeepCrouchOn() &&
                     SoloPlayerOne(base, ch) && LoadF(base, ch + kRollTimer) <= 0.0f;
  std::string before;
  if (force)
  {
    before = HeightText(base, ch);
    g_force_crouch_dive = true;
    g_force_player = ch;
  }
  __imp__sub_82506198(ctx, base);
  if (force)
  {
    g_force_crouch_dive = false;
    if (LoadF(base, ch + kRollTimer) > 0.0f)
    {
      const bool was = base[ch + kRollWasCrouched] != 0;
      base[ch + kRollWasCrouched] = 1;
      REXLOG_INFO("pdz_cover: ROLL-OUT from a crouched pose ({}): Rare's crouched dive, Rare's crouch at its own speed, "
                  "no stand-up at the end{} (at the start: {}; now: {})",
                  g_pose, was ? "" : " (+3892 set)", before, HeightText(base, ch));
    }
  }
  if (SoloPlayerOne(base, ch))
  {
    const float tnow = LoadF(base, ch + kRollTimer);
    TrackRoll(base, ch, tnow);
    if (REXCVAR_GET(pdz_cover_roll_camera_log_Wed02Dec) && g_track.rolling && (g_track.from_cover || RollInOn()))
    {
      LogRollCamera(ctx, base, ch, g_track.count, g_track.from_cover, tnow);
    }
  }
  if (!g_roll.tracking || ch != g_roll.player)
  {
    return;
  }
  const float timer = LoadF(base, ch + kRollTimer);
  if (ChainOn() && LoadF(base, ch + kCoverCooldown) > 0.0f)
  {
    StoreF(base, ch + kCoverCooldown, 0.0f); // 1b: no 1 s prompt block after a roll OUT of cover
  }
  // (overnight A3) a roll out of standing tall cover: mode 0's camera vector (+172 x / +176 y / +180 z, z back
  // negative) is kept at least the roll's peak distance behind (225 cm) until Rare's own offset (+160..+168) has come
  // out that far; Rare's height and side stay. The 0.3 s exit blend then swings from the cover view to a point behind
  // her instead of through her.
  // (Stage 3) the hold sets Rare's roll OFFSET (+168, the target), not the camera vector: mode 0's own 10 m/s follow
  // then eases the camera back, as in Rare's roll (the vector set at once was a pop on the roll's first frame).
  if (timer > 0.0f && g_roll.tall_standing && REXCVAR_GET(pdz_cover_roll_camera_Tue01Dec) && (!g_roll.seen_rolling || g_roll.cam_hold))
  {
    const uint32_t mode0 = Mode0(ctx, base, ch);
    if (Ptr(mode0))
    {
      constexpr float kHoldBack = -225.0f;
      const float target_z = LoadF(base, mode0 + 168), vec_z = LoadF(base, mode0 + 180);
      g_roll.cam_hold = target_z > kHoldBack + 1.0f; // Rare's offset not yet out that far
      if (g_roll.cam_hold)
      {
        StoreF(base, mode0 + 168, kHoldBack);
        // mode 0's follow does not run under the exit transition (measured: the vector stays 0 for 20+ frames), so
        // the vector is moved back here at Rare's own follow rate (+212 = 1000 cm/s) times this tick's dt
        const float step = 1000.0f * std::clamp(float(roll_dt), 0.001f, 0.05f);
        if (vec_z > kHoldBack)
        {
          StoreF(base, mode0 + 180, std::max(kHoldBack, vec_z - step));
        }
      }
      if (g_roll.cam_frames++ == 0)
      {
        REXLOG_INFO("pdz_cover: ROLL-OUT camera from standing tall cover: Rare's roll offset held at {:.0f} cm behind "
                    "until its own gets there (it was {:.0f} cm; the camera vector {:.0f} cm moved back at Rare's 10 m/s)",
                    -kHoldBack, -target_z, -vec_z);
      }
    }
  }
  if (timer > 0.0f)
  {
    g_roll.seen_rolling = true;
    return;
  }
  if (!g_roll.seen_rolling && Load32(base, kFrameCounter) - g_roll.frame < 10)
  {
    return; // not started yet
  }
  g_roll.tracking = false;
  float p[3];
  for (int i = 0; i < 3; ++i)
  {
    p[i] = LoadF(base, ch + kPosition + 4 * i);
  }
  const float d0 = AwayDistance(g_roll.start, g_roll.anchor, g_roll.wall_yaw);
  const float d1 = AwayDistance(p, g_roll.anchor, g_roll.wall_yaw);
  const float moved = std::sqrt((p[0] - g_roll.start[0]) * (p[0] - g_roll.start[0]) + (p[2] - g_roll.start[2]) * (p[2] - g_roll.start[2]));
  REXLOG_INFO("pdz_cover: ROLL-OUT roll ended {} frames after the exit{}: moved {:.0f} cm, from the wall line {:.0f} -> {:.0f} cm "
              "({}), at ({:.0f} {:.0f} {:.0f}); {}",
              Load32(base, kFrameCounter) - g_roll.frame, g_roll.seen_rolling ? "" : " (NO ROLL SEEN)", moved,
              d0, d1, d1 >= d0 - 5.0f ? "away or along" : "TOWARDS THE WALL", p[0], p[1], p[2], g_roll.why);
}
