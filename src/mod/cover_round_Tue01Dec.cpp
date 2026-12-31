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
#include "guest_readable_Sat21Nov.h" // (Tue 22 Dec, D: the body log follows pointers)

REXCVAR_DEFINE_DOUBLE(pdz_cover_side_switch_threshold_Tue01Dec, 0.7, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets 0.9)
                      "In cover (Toggle Cover Mode): how far the move stick must be pushed sideways to switch to the "
                      "other end of the cover, 0.3..1.0. 0.9 = Rare's (a firm push of a worn stick often reads less "
                      "and does nothing). The other direction needs its own push, so a held stick never flips back")
    .range(0.3, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DECLARE(bool, pdz_cover_roll_out_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_cover_roll_keep_crouch_Wed02Dec);
REXCVAR_DECLARE(bool, pdz_cover_roll_chain_Wed02Dec);
REXCVAR_DECLARE(bool, pdz_cover_roll_same_facing_Tue22Dec);
REXCVAR_DECLARE(double, pdz_cover_roll_same_facing_deg_Tue22Dec);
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

REXCVAR_DEFINE_BOOL(pdz_cover_snappy_Tue01Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets false)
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
REXCVAR_DEFINE_BOOL(pdz_cover_queued_fire_Tue01Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets false)
                    "Cover: a trigger tap released while Jo is still leaning out fires the moment she is out (Rare "
                    "drops it). A held trigger already fires then. false = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_look_in_leans_Tue01Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets false)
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
    std::chrono::steady_clock::time_point wait_at{}; // (Sat 19 Dec) Jo out, the shot waiting for the crosshair to be on the point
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

// (Sat 19 Dec, the every-button press log) a queued tap is waiting for the pop-out or being replayed.
bool PdzCoverQueuedActive_Sat19Dec() { return g_queued.armed || g_queued.replay_frames != 0; }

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
bool PdzCoverShotMayLeave_Sat19Dec(uint8_t *base, uint32_t player, float &deg); // cover4_Tue01Dec.cpp
bool PdzCoverRareHold_Sun20Dec(uint32_t player);                                 // cover4_Tue01Dec.cpp
bool PdzCoverAimRare_Sun20Dec();                                                 // cover4_Tue01Dec.cpp (Sun 20 Dec night, A1)

void PdzCoverPopOutHoldFrame_Mon21Dec(uint32_t player, bool forced); // cover4_Tue01Dec.cpp (Mon 21 Dec: the line per pop-out)
void PdzCoverLeanTrack_Mon28Dec(uint32_t player, bool rare_hold); // cover4_Tue01Dec.cpp (Mon 28 Dec: the stick moves the lean's point)
static void LookInLeansInner(PPCRegister &r11, PPCRegister &r31);
// ---- B5: before 82500C84 (cmplwi r11,0 on the blend byte +0x1C78): every hold takes the edge-step blend.
void PdzCoverLookInLeans_Tue01Dec(PPCRegister &r11, PPCRegister &r31)
{
  const uint64_t rare = r11.u64;
  LookInLeansInner(r11, r31);
  PdzCoverPopOutHoldFrame_Mon21Dec(r31.u32, rare == 0 && r11.u64 != 0); // (Rare's byte said steer, we sent it down the stick's branch)
  PdzCoverLeanTrack_Mon28Dec(r31.u32, r11.u64 == 0); // (Mon 28 Dec, item 7) the look stick moves the point Rare's hold steers at
}
static void LookInLeansInner(PPCRegister &r11, PPCRegister &r31)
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
                    REXCVAR_GET(pdz_cover_look_in_leans_Tue01Dec) && !PdzCoverAimRare_Sun20Dec() ? "look in leans on: Rare's edge-step blend"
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
  if (PdzCoverRareHold_Sun20Dec(r31.u32))
  {
    return; // (Sun 20 Dec, B1) Rare's own hold: the byte as Rare set it
  }
  if (PdzCoverKeepAimSteer_Tue01Dec(r31.u32) == 1)
  {
    r11.u64 = 0;
    return;
  }
  if (REXCVAR_GET(pdz_cover_look_in_leans_Tue01Dec) && !PdzCoverAimRare_Sun20Dec())
  {
    r11.u64 = 1;
  }
}
// B5: before 824FFD50 (the shoulder-swap zeroing of +0x1674 / +0x1670): true skips it (to 824FFD58).
bool PdzCoverKeepAimOnSwap_Tue01Dec(PPCRegister &r31)
{
  return REXCVAR_GET(pdz_cover_look_in_leans_Tue01Dec) && !PdzCoverAimRare_Sun20Dec() && SoloPlayerOne(Base(), r31.u32);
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
      g_queued.wait_at = {};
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

// (Sat 19 Dec, cover round B) the gun whose fire step is being given a kept reload press right now (0 = none).
static uint32_t g_reload_giving = 0;

// C2: the feed, before 82587AE4 in the gun fire step (f1 = this hand's trigger, r28 = the owner, r30 = the gun).
void PdzCoverQueuedFire_Tue01Dec(PPCRegister &f1, PPCRegister &r28, PPCRegister &r30)
{
  if (g_reload_giving != 0 && r30.u32 == g_reload_giving)
  {
    f1.f64 = 0.0; // the trigger is read first in this step: a new shot would make the gun refuse the reload
    return;
  }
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
  // (Sat 19 Dec, cover round A) Jo is out: the shot leaves once the crosshair is on the lean's point (cover4: Rare's steering turns the
  // view at it on every frame of the lean), at most 0.25 s later. A trigger still held waits the same way.
  float off_deg = -1.0f;
  double waited_ms = 0.0;
  {
    const auto now = std::chrono::steady_clock::now();
    if (q.wait_at == std::chrono::steady_clock::time_point{})
    {
      q.wait_at = now;
    }
    waited_ms = std::chrono::duration<double, std::milli>(now - q.wait_at).count();
    if (!PdzCoverShotMayLeave_Sat19Dec(b, player, off_deg) && waited_ms < 250.0)
    {
      q.at = std::max(q.at, now - std::chrono::milliseconds(300)); // (not dropped as "older than 0.6 s" while it waits)
      keep_out();
      f1.f64 = 0.0;
      return;
    }
  }
  const std::string on_point = off_deg < 0.0f ? std::string("no point to wait for")
                                              : fmt::format("the crosshair {:.2f} deg off the point{}", off_deg,
                                                            waited_ms > 1.0 ? fmt::format(", waited {:.0f} ms for it", waited_ms) : std::string());
  if (f1.f64 > 0.8)
  {
    q.armed = false;
    if (waited_ms > 1.0)
    {
      REXLOG_INFO("pdz_cover: C2 held trigger: Rare's shot let go {:.0f} ms after Jo was out ({})", waited_ms, on_point);
    }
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
  REXLOG_INFO("pdz_cover: C2 queued tap fired {} ({:.0f} ms after the press, {} frames; {}), replayed as "
              "held for {} frames (the player held it {}; pad bits {:08X}); the gun's fire object in state {}{}; {} fed, "
              "{} dropped so far",
              waited_ms > 1.0 ? "once the crosshair was on the point" : "on the pop-out frame", ms, frame - q.frame, on_point, q.replay_frames,
              q.held_frames, q.held_bits, mstate, mstate == 1 || mstate == 12 ? " (ready)" : " (NOT ready: pressed again when it is, if no shot)",
              q.fed, q.dropped);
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

REXCVAR_DEFINE_BOOL(pdz_cover_roll_out_Tue01Dec, true, "Gameplay", // (Wed 30 Dec, 2.0, the owner 15:27: the rolls are on in Restored; Original sets false)
                    "Cover (Toggle Cover Mode only): Dodge (LB) in cover leaves cover with a roll, in the move stick's "
                    "direction, or straight away from the wall when the stick is centred or points into it. In Hold "
                    "Cover Mode LB keeps Rare's jump to the other end. Single player. false = Rare's (LB does nothing "
                    "in cover)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_chain_Wed02Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: on in Restored; Original sets false)
                    "Cover (Wed 2 Dec): roll out of cover straight into the next one. After a roll OUT of cover the "
                    "1 s wait before the next cover prompt is skipped, and an A pressed during that roll is kept: when "
                    "the roll ends, if Rare's own scan offers cover where Jo is, she takes it with Rare's normal entry. "
                    "No cover there = nothing happens; no A = a plain roll. false = Rare's 1 s wait, and A pressed "
                    "during the roll is lost (as on the 360)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_keep_crouch_Wed02Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets false)
                    "Cover (Wed 2 Dec evening): a roll out of cover from a crouched position (low cover, or crouched at "
                    "a tall wall) is Rare's crouched dive (Dodge_Crouch_Forwards) and Jo stays crouched, so a roll "
                    "into the next cover enters it crouched. Standing positions keep Rare's standing dive. false = as "
                    "before (from low cover the standing dive, and Jo stands up at the end of the roll)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_into_cover_Wed02Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: on in Restored; Original sets false)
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
REXCVAR_DEFINE_BOOL(pdz_cover_roll_camera_Tue01Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets false)
                    "Cover (overnight Tue 1 Dec): a roll out of STANDING tall cover takes the camera from the cover view "
                    "straight to the roll's chase view behind Jo. Rare's 0.3 s exit blend aimed at the gameplay camera, "
                    "which early in a roll is still at her eye, so the camera swept through her at hip height. Crouched "
                    "and low cover keep Rare's. false = Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_8220CF68); // a camera mode of a camera owner (owner, id): mode 0 = the gameplay camera
REX_EXTERN(sub_825AAAD0); // Rare's cover press (player, target = player): the candidate's entry (cover_log_tu3's hook)
REX_EXTERN(sub_82505528); // Rare's world ray (r3 &from, r4 &to, r5 &hit out, r6 the player): r3 = hit
REX_EXTERN(sub_82276AD0); // Rare's height blend (r3 &blend, f1 from, f2 to, f3 time; time <= 0 = set now)
REXCVAR_DEFINE_BOOL(pdz_cover_roll_low_crouched_Sun20Dec, true, "Gameplay",
                    "A roll into low cover goes straight into the crouched cover position. false = Jo stands up at the end of the roll and crouches "
                    "down again for the low cover")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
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
    bool cut = false;      // (Sat 19 Dec) the roll was ended early for the cover along cut_yaw
    float cut_yaw = 0.0f;
  };
  RollEntry g_entry;
  // (Sat 19 Dec, cover round B, part 2) cover came within reach during a roll with A pressed: the next roll tick ends the roll.
  struct RollCut
  {
    bool want = false, done = false;
    uint32_t player = 0, frame = 0, roll = 0;
    float yaw = 0.0f, dist = 0.0f, moved = 0.0f, timer = 0.0f;
    uint32_t type = 0;
  };
  RollCut g_cut;
  struct CutSeen // what the scans of this roll saw (log)
  {
    uint32_t roll = 0, scans = 0, seen = 0, type = 0;
    float nearest = 0.0f;
  };
  CutSeen g_cut_seen;
  struct FaceRefused // (Tue 22 Dec) the roll whose refused face was logged
  {
    uint32_t roll = 0;
  };
  FaceRefused g_face_refused;
  uint32_t g_counts[3][2] = {}; // per kind: armed, entered
  uint32_t g_side_want = 0;     // 1 = A, 2 = B: the entry's end pick sees only that end's bits (around our press)
  uint32_t g_side_before = 0, g_side_after = 0, g_side_got = 0;
  uint32_t g_low_entry = 0;      // (Sun 20 Dec, B2) the player whose roll enters low cover right now
  bool g_low_entry_done = false;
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
  // (Tue 22 Dec; the owner's drawing 08:24: at a corridor mouth a roll out of cover across the opening sometimes ended on the
  // INSIDE of the corridor's far wall, facing across the corridor, in the enemies' view.) A roll out of cover takes only a
  // cover face that faces as the cover just left (Rare's own wall yaw of each face, at most
  // pdz_cover_roll_same_facing_deg_Tue22Dec apart) and that lies along the roll (not behind where the roll began). A face
  // turned across the roll or into the opening is not taken: no such face = Rare's plain end of the roll. Rolls from open
  // ground are not touched.
  bool SameFacingOn() { return REXCVAR_GET(pdz_cover_roll_same_facing_Tue22Dec); }
  bool ChainFaceOk(const float point[3], float wall_yaw, const float start[3], float dir_x, float dir_z, std::string *why)
  {
    if (!SameFacingOn())
    {
      return true;
    }
    const float turned = std::fabs(AngleDeg(wall_yaw, g_roll.wall_yaw));
    if (turned > float(REXCVAR_GET(pdz_cover_roll_same_facing_deg_Tue22Dec)))
    {
      if (why)
      {
        *why = fmt::format("faces {:.0f} deg away from the cover Jo left: not taken", turned);
      }
      return false;
    }
    const float along = (point[0] - start[0]) * dir_x + (point[2] - start[2]) * dir_z;
    if (along < 0.0f)
    {
      if (why)
      {
        *why = fmt::format("{:.0f} cm behind where the roll began: not taken", -along);
      }
      return false;
    }
    return true;
  }
  struct ChainRule // the rule's inputs for the scans at a roll's end (null = not a roll out of cover)
  {
    float start[3] = {}, dir_x = 0.0f, dir_z = 0.0f;
  };
  // The best of Rare's scan along the given yaws: the nearest cover point. (Thu 3 Dec) the first n_ahead yaws are
  // "ahead": the nearest of those wins unless cover in another direction is more than 60 cm nearer.
  bool BestScan(PPCContext &ctx, uint8_t *b, uint32_t player, const float *yaws, int n, ScanOut &best, std::string &tried,
                int n_ahead = 0, const ChainRule *rule = nullptr)
  {
    bool found = false, found_ahead = false;
    ScanOut ahead;
    for (int i = 0; i < n; ++i)
    {
      ScanOut o;
      bool ok = OurScan(ctx, b, player, yaws[i], o);
      tried += fmt::format("{}{:.0f} deg: {}", tried.empty() ? "" : ", ", yaws[i] * 57.29578f,
                           !ok ? std::string("no complete cycle")
                           : o.type ? fmt::format("type {:#x} at {:.0f} cm", o.type, o.dist)
                                    : std::string("nothing"));
      std::string not_taken;
      if (ok && o.type && rule && !ChainFaceOk(o.point, o.wall_yaw, rule->start, rule->dir_x, rule->dir_z, &not_taken))
      {
        tried += fmt::format(" ({})", not_taken);
        ok = false;
      }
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
    uint32_t last_state = 0, exit_frame = 0, logged = 0, player = 0;
    bool pending_after = false;
    bool camera_pending = false, camera_checked = false; // (Sat 19 Dec) part 3: the line after an exit; this stay's check was made
    std::chrono::steady_clock::time_point exit_at{}, settled_at{};
  };
  ExitWatch g_exit;
  float Dist2d(const float a[3], const float c[3])
  {
    return std::sqrt((a[0] - c[0]) * (a[0] - c[0]) + (a[2] - c[2]) * (a[2] - c[2]));
  }
} // namespace

// ======================================================================================================================
// (Sat 19 Dec, cover round A, part 3; the owner: "plenty of times I go for cover and pressing A does nothing; it needs to be more
// responsive") pdz_cover_responsive_Sat19Dec.
// How Rare takes the press (sub_825AA9C0, once a tick, right after the cover tick): only on the ONE frame of the A edge, and only
// if the cover tick raised its prompt on that same frame (+6696, target +6708 = Jo herself). The prompt is not raised during TU3's
// 1 s block after leaving cover (+0x1D60), nor while the cover on offer is unconfirmed (Jo turned over 40 deg or moved over 1.3 m
// from where it was found). Any other frame: the press is lost, there is no memory of it.
// The press log (the owner's logs 025 + 028, 26 presses with a cover on offer and nothing): 17 were made DURING A ROLL (the roll's own
// rule takes them at its end: 0.6 s or more later, the next round's job); 4 came 0.4 to 1.0 s after leaving cover (the 1 s block);
// 2 had a cover on offer that was found 1 to 3 m back (no prompt); 3 are not explained by those logs (the prompt's state at the
// press was not logged: it is now).
// Now, for Jo (player 1, single player), an A pressed out of cover that Rare does not take on its frame is KEPT for
// pdz_cover_buffer_ms_Sat19Dec: the 1 s block is lifted at once, and on the first tick Rare's own prompt for cover is up the press
// is given to Rare's own path (the pressed-actions bit 7 is set for that one call; if Rare's entry still has not started, Rare's
// cover press sub_825AAAD0 is called, as the roll into cover does). Rare's prompt decides what "on offer" is: the reach is not
// widened. Not kept: a press that starts a roll, a press while another prompt (a door, a pick-up) owns A, a press in cover.
// One 'pdz_cover: PRESS KEPT' line per kept press: why Rare did not take it, and what came of it.
// ======================================================================================================================
REXCVAR_DEFINE_BOOL(pdz_cover_responsive_Sat19Dec, true, "Gameplay",
                    "Cover: an A press that Rare does not take on its own frame (its prompt was not up on that exact frame, or within "
                    "the 1 s after leaving cover) is kept for pdz_cover_buffer_ms_Sat19Dec and Jo takes cover the moment Rare offers "
                    "one. The reach is Rare's. Single player. false = Rare's (the press is lost)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_buffer_ms_Sat19Dec, 250.0, "Gameplay",
                      "Cover, pdz_cover_responsive_Sat19Dec: how long (ms) an A press out of cover is kept while no cover is on offer")
    .range(0.0, 1000.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// ======================================================================================================================
// (Sat 19 Dec, cover round B; the owner: "lots of swallowed reloads"; "rolling into cover only seems to work if Jo is at the END of her
// roll"; "sometimes coming out of cover you've rolled into sets the first-person camera back up in the wrong place")
// PART 1, pdz_reload_buffer_Sat19Dec. Rare reads the reload press (action 2) in the gun's fire step (sub_82587A68, 82587D94) on the
//   frame of the press only, and the gun takes it only in the fire object's states 1, 5, 6 and 12; a roll locks the hand. Any other
//   frame: the press is lost. Now such a press is kept: for pdz_reload_buffer_ms_Sat19Dec (the clock stands still while Jo rolls),
//   and on the first frame the gun is ready and the hand is free the pressed-actions bit 2 is set around that one fire step, with
//   the trigger read as let go for that step. Not kept: a press with the gun ready (Rare's own answer: a reload, or nothing with a
//   full magazine) and a press during a reload (state 10).
// PART 2, pdz_cover_roll_any_Sat19Dec. Rare has no roll into cover at all: a roll locks the context action (mask 8 is in the lock
//   set 02C50C0C C5E0823F of sub_825071B0), so A is dead until the roll ends. Taking cover at the roll's END was OUR rule (2 Dec).
//   Now, with A pressed or held during the roll, Rare's scan is made every frame from where Jo is; when it finds cover within reach,
//   the roll's clip is put at its end before Rare's next roll tick (the tick works the time left out of the clip: (1 - slot +164) x
//   length), so Rare's OWN end of a roll runs (unlock, stand up, camera offset), and the entry follows on the same frame as at a
//   roll's normal end. The wall she has just rolled out of does not count.
// PART 3, pdz_cover_roll_exit_cam_Sat19Dec. The roll moves the gameplay camera (mode 0) back by a vector (+172) that follows a target
//   (+160) at 10 m/s, only while mode 0 is the camera in use. At the roll's end Rare clears the TARGET; the vector needs another
//   0.2 s. A cover entry on that frame puts the cover camera on top: the vector stays where it was (about 2 m behind her), and
//   neither the cover camera's end nor mode 0's return (its +32, sub_82215D00) clears it. So the first-person camera came back 2 m
//   behind Jo. Rare never meets this (no roll into cover): our roll entry made it. Now both are cleared, as Rare's own reset
//   (sub_82215E50) does, once Jo is settled in cover (the cover camera has the picture) and again at the frame she leaves.
// ======================================================================================================================
REXCVAR_DEFINE_BOOL(pdz_reload_buffer_Sat19Dec, true, "Gameplay",
                    "A reload press while the gun is not ready (firing, being raised or lowered) or while Jo rolls is kept and given to "
                    "the gun on the first frame it is ready. Single player. false = Rare's (the press is lost)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_reload_buffer_ms_Sat19Dec, 500.0, "Gameplay",
                      "pdz_reload_buffer_Sat19Dec: how long (ms) the reload press is kept; the time a roll takes is not counted")
    .range(0.0, 2000.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_same_facing_Tue22Dec, true, "Gameplay",
                    "Cover rolls: a roll OUT of cover takes only cover that faces the same way as the cover Jo left and lies along the "
                    "roll; never a wall turned across the roll (the inside of a corridor she rolls past). No such cover = a plain roll. "
                    "false = the nearest cover in reach, whatever way it faces")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_roll_same_facing_deg_Tue22Dec, 45.0, "Gameplay",
                      "Cover rolls, pdz_cover_roll_same_facing_Tue22Dec: how far (degrees) the new cover's facing may differ from the cover left")
    .range(0.0, 180.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_any_Sat19Dec, true, "Gameplay",
                    "Cover: A pressed or held during a roll takes cover at ANY point of the roll, the moment a wall is within reach (the "
                    "roll ends there). Needs the roll into cover / the roll chain. false = only where the roll ends")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_roll_any_reach_cm_Sat19Dec, 120.0, "Gameplay",
                      "Cover, pdz_cover_roll_any_Sat19Dec: how near (cm) the cover ahead must be to end the roll there (45 degrees to "
                      "a side: 3/4 of it). At the roll's normal end the reach stays 170")
    .range(30.0, 170.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_roll_exit_cam_Sat19Dec, true, "Gameplay",
                    "Cover: after a roll into cover, the roll's camera offset is cleared while Jo is in cover, so the first-person camera "
                    "is at her eyes when she leaves. false = the offset is left over (the camera starts about 2 m behind her)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REX_EXTERN(__imp__sub_82587A68); // the gun's fire step (gun)
REX_EXTERN(sub_8254DAB8);        // (character, lock mask) -> 1 = not locked
REX_EXTERN(sub_821EB640);        // (&slots, id) -> the animation slot
namespace
{
  constexpr uint32_t kActionReload = 1u << 2; // action 2 = reload (X)
  struct KeptReload
  {
    bool kept = false, rolled = false;
    uint32_t n = 0, player = 0, gun = 0, state = 0, gives = 0;
    std::chrono::steady_clock::time_point at{}, clock{}, last_give{};
  };
  KeptReload g_reload;
  uint32_t FireState(const uint8_t *b, uint32_t gun)
  {
    const uint32_t mech = Ptr(gun) ? Load32(b, gun + 0x500) : 0;
    return Ptr(mech) ? Load32(b, mech + 4) : 0xFFFFFFFFu;
  }
  // gun +0x524 = ammo (high half: the magazine), params (+0x35C) +154 = the magazine's size
  bool MagazineFull(const uint8_t *b, uint32_t gun)
  {
    const uint32_t params = Load32(b, gun + 0x35C);
    if (!Ptr(params))
    {
      return false;
    }
    const uint32_t size = (uint32_t(b[params + 154]) << 8) | b[params + 155], in = Load32(b, gun + 0x524) >> 16;
    return size != 0 && in >= size;
  }
  bool TakesReload(uint32_t st) { return st == 1 || st == 5 || st == 6 || st == 12; }
  double SinceMs(std::chrono::steady_clock::time_point t)
  {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
  }
  std::string ReloadText(const KeptReload &k)
  {
    return fmt::format("RELOAD KEPT {}: pressed {} with the gun in state {}{}", k.n, k.rolled ? "in a ROLL" : "while the gun was not ready", int32_t(k.state),
                       k.state == 2 || k.state == 3 ? " (firing)" : "");
  }
  // Once a tick (the context action hook): a new press that Rare loses is kept; a kept one that worked or ran out ends.
  void ReloadTick(const uint8_t *b, uint32_t player)
  {
    KeptReload &k = g_reload;
    if (!REXCVAR_GET(pdz_reload_buffer_Sat19Dec))
    {
      k.kept = false;
      return;
    }
    const uint32_t gun = Load32(b, player + kMainGun);
    const uint32_t st = FireState(b, gun);
    const bool rolling = LoadF(b, player + kRollTimer) > 0.0f;
    const auto now = std::chrono::steady_clock::now();
    if (PressedBits(b, Load32(b, player + kInputBlock)) & kActionReload)
    {
      if (st != 0xFFFFFFFFu && st != 10 && (rolling || !TakesReload(st)))
      {
        if (!k.kept) // (a second press while one is kept only renews its time)
        {
          k.kept = true;
          ++k.n;
          k.at = now;
          k.gives = 0;
          k.rolled = rolling;
          k.state = st;
          k.last_give = {};
        }
        k.player = player;
        k.gun = gun;
        k.clock = now;
        return;
      }
    }
    if (!k.kept || k.player != player)
    {
      k.kept = false;
      return;
    }
    if (st == 10)
    {
      k.kept = false;
      REXLOG_INFO("pdz_reload: {}: RELOADED {:.0f} ms after the press ({})", ReloadText(k), SinceMs(k.at),
                  k.gives ? "the kept press" : "the gun's own: the kept press was not needed");
      return;
    }
    if (rolling)
    {
      k.clock = now;
      return;
    }
    if (SinceMs(k.clock) > REXCVAR_GET(pdz_reload_buffer_ms_Sat19Dec))
    {
      k.kept = false;
      REXLOG_INFO("pdz_reload: {}: NO RELOAD: {} ({:.0f} ms after the press; the gun in state {} now{})", ReloadText(k),
                  k.gives ? fmt::format("the gun was ready but refused it {} time(s) (a full magazine or no spare ammo)", k.gives)
                          : std::string("the gun never became ready in time"),
                  SinceMs(k.at), int32_t(st), k.gun != gun ? ", another gun in hand" : "");
    }
  }
  // (Tue 22 Dec, D) the slot EndRollClip acts on (0 = none)
  uint32_t RollClipSlot(PPCContext &ctx, uint8_t *b, uint32_t ch)
  {
    const uint32_t anim = Load32(b, ch + 72);
    const uint32_t set = Ptr(anim) ? Load32(b, anim + 4) : 0;
    if (!Ptr(set))
    {
      return 0;
    }
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = set + 12;
    f.ctx.r4.u64 = 0;
    sub_821EB640(f.ctx, b);
    return Ptr(f.ctx.r3.u32) ? f.ctx.r3.u32 : 0;
  }
  // Put the roll's clip at its end, so that Rare's roll tick (called right after) ends the roll itself.
  bool EndRollClip(PPCContext &ctx, uint8_t *b, uint32_t ch, float &was)
  {
    const uint32_t anim = Load32(b, ch + 72);
    const uint32_t set = Ptr(anim) ? Load32(b, anim + 4) : 0;
    if (!Ptr(set))
    {
      return false;
    }
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = set + 12;
    f.ctx.r4.u64 = 0;
    sub_821EB640(f.ctx, b);
    const uint32_t slot = f.ctx.r3.u32;
    if (!Ptr(slot))
    {
      return false;
    }
    was = LoadF(b, slot + 164);
    if (!(was >= 0.0f && was <= 1.0f))
    {
      return false;
    }
    StoreF(b, slot + 164, 1.0f);
    return true;
  }
  // Every frame of a roll with A pressed or held: is there cover within reach from where Jo is now?
  void RollAnyScan(PPCContext &ctx, uint8_t *b, uint32_t player, uint32_t frame)
  {
    const RollTrack &r = g_track;
    const float left = LoadF(b, player + kRollTimer);
    if (!REXCVAR_GET(pdz_cover_roll_any_Sat19Dec) || !r.rolling || r.player != player || !(r.a_pressed || r.a_held) ||
        !(r.from_cover ? ChainOn() : RollInOn()) || left <= 0.0f || g_cut.want)
    {
      return;
    }
    const float dx = LoadF(b, player + kPosition) - r.start[0], dz = LoadF(b, player + kPosition + 8) - r.start[2];
    const float moved = std::sqrt(dx * dx + dz * dz);
    if (moved < 20.0f)
    {
      return; // her direction is not known yet
    }
    const float yaw = std::atan2(dx, dz), reach = float(REXCVAR_GET(pdz_cover_roll_any_reach_cm_Sat19Dec));
    const bool sides = REXCVAR_GET(pdz_cover_roll_side_cover_Thu03Dec);
    // ahead every frame, and 45 degrees to one side of it in turn (a wall met at an angle); with pdz_cover_roll_side_cover also
    // straight to each side
    const float turn[4] = {0.785398f, -0.785398f, 1.570796f, -1.570796f};
    const float yaws[2] = {yaw, yaw + turn[frame & (sides ? 3u : 1u)]};
    if (g_cut_seen.roll != r.count)
    {
      g_cut_seen = CutSeen{.roll = r.count};
    }
    for (int i = 0; i < 2; ++i)
    {
      ScanOut o;
      ++g_cut_seen.scans;
      if (!OurScan(ctx, b, player, yaws[i], o) || !o.type)
      {
        continue;
      }
      if (!g_cut_seen.seen++ || o.dist < g_cut_seen.nearest)
      {
        g_cut_seen.nearest = o.dist;
        g_cut_seen.type = o.type;
      }
      if (o.dist > (i == 0 ? reach : 0.75f * reach))
      {
        continue;
      }
      std::string not_taken;
      if (r.from_cover && !ChainFaceOk(o.point, o.wall_yaw, r.start, dx / moved, dz / moved, &not_taken))
      {
        if (g_face_refused.roll != r.count) // one line a roll
        {
          g_face_refused.roll = r.count;
          REXLOG_INFO("pdz_cover: ROLL {} (out of cover): cover in reach during the roll (type {:#x}, {:.0f} cm, {:.0f} cm into the roll) {}; the roll goes on",
                      r.count, o.type, o.dist, moved, not_taken);
        }
        continue;
      }
      if (r.from_cover && std::fabs(AngleDeg(o.wall_yaw, g_roll.wall_yaw)) < 35.0f &&
          std::fabs(AwayDistance(o.point, g_roll.anchor, g_roll.wall_yaw)) < 70.0f)
      {
        continue; // the wall she has just rolled out of
      }
      g_cut = RollCut{.want = true, .player = player, .frame = frame, .roll = r.count, .yaw = yaws[i], .dist = o.dist, .moved = moved, .timer = left, .type = o.type};
      g_prescan.have = true;
      g_prescan.o = o;
      g_prescan.frame = frame;
      return;
    }
  }
  // A roll's camera offset left over in mode 0 while the cover camera has the picture (part 3).
  uint32_t Mode0(PPCContext &ctx, uint8_t *b, uint32_t ch); // (defined below)
  void ClearRollCamera(PPCContext &ctx, uint8_t *b, uint32_t player, const char *when)
  {
    const uint32_t m0 = Mode0(ctx, b, player);
    if (!Ptr(m0))
    {
      return;
    }
    const float ox = LoadF(b, m0 + 160), oy = LoadF(b, m0 + 164), oz = LoadF(b, m0 + 168);
    const float vx = LoadF(b, m0 + 172), vy = LoadF(b, m0 + 176), vz = LoadF(b, m0 + 180);
    const float o = std::sqrt(ox * ox + oy * oy + oz * oz), v = std::sqrt(vx * vx + vy * vy + vz * vz);
    if (!(o > 0.5f) && !(v > 0.5f))
    {
      return;
    }
    const bool fix = REXCVAR_GET(pdz_cover_roll_exit_cam_Sat19Dec);
    if (fix)
    {
      for (uint32_t i = 0; i < 7; ++i)
      {
        StoreF(b, m0 + 160 + 4 * i, 0.0f); // +160 the target, +172 the vector, +184: as Rare's reset sub_82215E50
      }
    }
    REXLOG_INFO("pdz_cover: ROLL CAMERA left over {}: the first-person camera was {:.0f} cm off Jo's eyes (side {:.0f}, up {:.0f}, back {:.0f}; its target "
                "{:.0f} cm): {}", when, v, vx, vy, -vz, o, fix ? "cleared" : "LEFT (pdz_cover_roll_exit_cam_Sat19Dec is off)");
  }
} // namespace
// The gun's fire step: a kept reload press is given on the first frame the gun is ready and the hand is free.
REX_HOOK_RAW(sub_82587A68)
{
  KeptReload &k = g_reload;
  const uint32_t gun = ctx.r3.u32;
  if (!k.kept || !SoloPlayerOne(base, k.player) || gun != Load32(base, k.player + kMainGun) || !TakesReload(FireState(base, gun)) ||
      LoadF(base, k.player + kRollTimer) > 0.0f || g_queued.armed || g_queued.replay_frames != 0 ||
      k.gives >= 3 || (k.gives != 0 && SinceMs(k.last_give) < 50.0) || MagazineFull(base, gun))
  {
    __imp__sub_82587A68(ctx, base);
    return;
  }
  const uint32_t input = Load32(base, k.player + kInputBlock);
  const uint32_t bits_p = Ptr(input) ? Load32(base, input + kInputPressed) : 0;
  const auto free = [&](uint32_t mask) {
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = k.player;
    f.ctx.r4.u64 = mask;
    sub_8254DAB8(f.ctx, base);
    return (f.ctx.r3.u32 & 0xFF) != 0;
  };
  if (!Ptr(bits_p) || !free(0x80000000u) || !free(1u)) // (the two locks this step tests: the hand, and the reload)
  {
    __imp__sub_82587A68(ctx, base);
    return;
  }
  const uint32_t had = Load32(base, bits_p) & kActionReload;
  Store32(base, bits_p, Load32(base, bits_p) | kActionReload);
  ++k.gives;
  k.last_give = std::chrono::steady_clock::now();
  g_reload_giving = gun;
  __imp__sub_82587A68(ctx, base);
  g_reload_giving = 0;
  if (!had)
  {
    Store32(base, bits_p, Load32(base, bits_p) & ~kActionReload);
  }
}

namespace
{
  constexpr uint32_t kPromptFlags = 0x1A2C;  // +6700: bit 0 must be set for Rare to act on the prompt
  constexpr uint32_t kPromptTarget = 0x1A34; // +6708: whose prompt it is (Jo herself = cover)
  struct KeptPress
  {
    bool kept = false, lifted = false;
    uint32_t n = 0, player = 0, gives = 0;
    std::chrono::steady_clock::time_point at{};
    std::string why;
  };
  KeptPress g_kept;
} // namespace
static void PdzCoverContextActions_Wed02Dec(PPCContext &ctx, uint8_t *base);
REX_HOOK_RAW(sub_825AA9C0)
{
  const uint32_t player = ctx.r3.u32;
  KeptPress &k = g_kept;
  if (!REXCVAR_GET(pdz_cover_responsive_Sat19Dec) || !SoloPlayerOne(base, player))
  {
    k.kept = false;
    PdzCoverContextActions_Wed02Dec(ctx, base);
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  const uint32_t input = Load32(base, player + kInputBlock);
  const uint32_t bits_p = Ptr(input) ? Load32(base, input + kInputPressed) : 0;
  const uint32_t bits0 = Ptr(bits_p) ? Load32(base, bits_p) : 0;
  const bool a_pressed = (bits0 & kActionA) != 0;
  const uint32_t state0 = Load32(base, player + kCoverState);
  // (read before Rare's routine: it clears the prompt at its end)
  const uint32_t prompt = Load32(base, player + kPrompt), target = Load32(base, player + kPromptTarget), flags = Load32(base, player + kPromptFlags);
  const uint32_t cand = Load32(base, player + kCandidate);
  const float cool = LoadF(base, player + kCoverCooldown);
  const bool rolling0 = LoadF(base, player + kRollTimer) > 0.0f;
  const bool cover_prompt = prompt != 0 && target == player;
  const double buffer = REXCVAR_GET(pdz_cover_buffer_ms_Sat19Dec);
  const double ms = k.kept ? std::chrono::duration<double, std::milli>(now - k.at).count() : 0.0;
  // a kept press and Rare's prompt for cover is up on this tick: Rare is given the press now
  const bool give = k.kept && k.player == player && !a_pressed && state0 == 0 && !rolling0 && ms <= buffer && cover_prompt && Ptr(bits_p);
  if (give)
  {
    Store32(base, bits_p, bits0 | kActionA);
  }
  PdzCoverContextActions_Wed02Dec(ctx, base);
  if (give)
  {
    Store32(base, bits_p, Load32(base, bits_p) & ~kActionA);
    ++k.gives;
    const char *how = "Rare's own press path";
    if (Load32(base, player + kCoverState) == 0 && Load32(base, player + kCandidate) != 0)
    {
      rex::CallFrame f(ctx);
      f.ctx.r3.u64 = player;
      f.ctx.r4.u64 = player;
      __imp__sub_825AAAD0(f.ctx, base); // Rare's cover press (its prompt for cover was up on this tick)
      how = "Rare's cover press called directly (its own press path did not start the entry)";
    }
    const uint32_t st = Load32(base, player + kCoverState);
    if (st != 0)
    {
      k.kept = false;
      REXLOG_INFO("pdz_cover: PRESS KEPT {}: cover TAKEN {:.0f} ms after the press, by {}; at the press: {}", k.n, ms, how, k.why);
    }
    return;
  }
  const uint32_t state1 = Load32(base, player + kCoverState);
  const bool rolling1 = LoadF(base, player + kRollTimer) > 0.0f;
  if (a_pressed && state0 == 0)
  {
    // a new A press out of cover: kept unless Rare took it, a roll runs, or another prompt owns A
    k.kept = false;
    if (state1 != 0 || rolling0 || rolling1 || (prompt != 0 && Ptr(target) && target != player))
    {
      return;
    }
    k.kept = true;
    k.player = player;
    k.at = now;
    k.gives = 0;
    ++k.n;
    k.lifted = cool > 0.0f;
    k.why = cover_prompt ? fmt::format("Rare's prompt for cover WAS up (flags {:#x}, cover type {:#x}) and yet its entry did not start", flags, cand)
            : cool > 0.0f ? fmt::format("Rare's block after leaving cover had {:.2f} s left (lifted now){}", cool, cand ? fmt::format("; cover type {:#x} on offer", cand) : std::string("; no cover on offer"))
            : cand        ? fmt::format("a cover (type {:#x}) was on offer but Rare's prompt was not up (unconfirmed: Jo turned or moved from where it was found)", cand)
                          : std::string("no cover on offer, no prompt");
    if (k.lifted)
    {
      StoreF(base, player + kCoverCooldown, 0.0f);
    }
    return;
  }
  if (!k.kept || k.player != player)
  {
    return;
  }
  if (state1 != 0)
  {
    k.kept = false;
    REXLOG_INFO("pdz_cover: PRESS KEPT {}: cover was taken another way {:.0f} ms after the press (Rare's own); at the press: {}", k.n, ms, k.why);
    return;
  }
  if (rolling1)
  {
    k.kept = false;
    REXLOG_INFO("pdz_cover: PRESS KEPT {}: the press started a ROLL (the roll's own rules from here); at the press: {}", k.n, k.why);
    return;
  }
  if (ms > buffer)
  {
    k.kept = false;
    REXLOG_INFO("pdz_cover: PRESS KEPT {}: NOTHING within {:.0f} ms: Rare offered no cover (its prompt for cover never came up; given to Rare {} "
                "time(s)); at the press: {}; now: cover type {:#x} on offer, prompt {:#x} of {}, block {:.2f} s",
                k.n, buffer, k.gives, k.why, Load32(base, player + kCandidate), prompt,
                !prompt ? "nobody" : target == player ? "Jo (cover)" : "another object (a door, a pick-up)", LoadF(base, player + kCoverCooldown));
    return;
  }
  if (LoadF(base, player + kCoverCooldown) > 0.0f)
  {
    StoreF(base, player + kCoverCooldown, 0.0f); // (the block stays lifted while the press is kept)
  }
}
static void PdzCoverContextActions_Wed02Dec(PPCContext &ctx, uint8_t *base)
{
  const uint32_t player = ctx.r3.u32;
  if (!SoloPlayerOne(base, player))
  {
    __imp__sub_825AA9C0(ctx, base);
    return;
  }
  ReloadTick(base, player);
  const uint32_t frame = Load32(base, kFrameCounter);
  const uint32_t state = Load32(base, player + kCoverState);
  // the stance at a cover exit and 1 s after it (log only)
  {
    ExitWatch &x = g_exit;
    x.player = player;
    if (state == 0 && x.last_state != 0 && x.logged < 200)
    {
      ++x.logged;
      x.exit_frame = frame;
      x.pending_after = true;
      x.camera_pending = true;
      x.exit_at = std::chrono::steady_clock::now();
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
    // (Sat 19 Dec, part 3) the roll's camera offset: once settled in cover, and again on the frame she leaves
    const bool rolling = LoadF(base, player + kRollTimer) > 0.0f;
    if (state != 3 || rolling)
    {
      x.settled_at = std::chrono::steady_clock::now();
    }
    if (state == 3 && !x.camera_checked && !rolling && SinceMs(x.settled_at) > 500.0) // (the blend into the cover camera is over)
    {
      x.camera_checked = true;
      ClearRollCamera(ctx, base, player, "in cover");
    }
    else if (state == 0 && x.last_state != 0 && !rolling)
    {
      ClearRollCamera(ctx, base, player, "on leaving cover");
    }
    if (state == 0 || state == 1)
    {
      x.camera_checked = false;
    }
    if (state != 0 || rolling)
    {
      x.camera_pending = false;
    }
    else if (x.camera_pending && SinceMs(x.exit_at) > 350.0)
    {
      // (the 0.3 s exit blend is over) where the picture is taken from, against Jo
      x.camera_pending = false;
      const uint32_t views = Load32(base, 0x82D69048);
      if (Ptr(views) && x.logged < 200)
      {
        const float cx = LoadF(base, views + 948) - LoadF(base, player + kPosition), cy = LoadF(base, views + 952) - LoadF(base, player + kPosition + 4),
                    cz = LoadF(base, views + 956) - LoadF(base, player + kPosition + 8);
        REXLOG_INFO("pdz_cover: EXIT camera {:.0f} ms after leaving: {:.0f} cm beside Jo's position, {:.0f} cm above it; view yaw {:.0f} pitch {:.0f}",
                    SinceMs(x.exit_at), std::sqrt(cx * cx + cz * cz), cy, LoadF(base, player + kViewYaw), LoadF(base, player + kViewYaw + 4));
      }
    }
    x.last_state = state;
  }
  RollAnyScan(ctx, base, player, frame);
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
        const float len = std::sqrt(dx * dx + dz * dz);
        if (OurScan(ctx, base, player, yaw, o) && o.type &&
            (!r.from_cover || ChainFaceOk(o.point, o.wall_yaw, r.start, dx / len, dz / len, nullptr)))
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
  if (e.cut)
  {
    // (Sat 19 Dec) the roll was ended for the cover along this yaw: not the wall she left, nor another one beside her
    yaws[0] = e.cut_yaw;
    n = 1;
    n_ahead = 1;
  }
  ScanOut best;
  std::string tried, source;
  ChainRule rule;
  if (e.kind == 1)
  {
    // where the roll began: its end less its length is not kept, so the place of the exit (the roll starts there)
    for (int i = 0; i < 3; ++i)
    {
      rule.start[i] = g_roll.start[i];
    }
    rule.dir_x = e.dir[0];
    rule.dir_z = e.dir[1];
  }
  const ChainRule *rule_p = e.kind == 1 ? &rule : nullptr;
  bool found = BestScan(ctx, base, player, yaws, n, best, tried, n_ahead, rule_p);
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
    std::string not_taken;
    if (ctype && cd <= kReachCm && rule_p &&
        !ChainFaceOk(cp, LoadF(base, player + kCandidateYaw), rule.start, rule.dir_x, rule.dir_z, &not_taken))
    {
      tried += fmt::format("; the candidate on offer ({:.0f} cm from Jo) {}", cd, not_taken);
    }
    else if (ctype && cd <= kReachCm)
    {
      found = true;
      best.type = ctype;
      best.dist = cd;
      source = fmt::format("the candidate on offer (its cover point {:.0f} cm from Jo; our scan: {})", cd, tried);
    }
    else if (g_prescan.have && frame - g_prescan.frame < 30)
    {
      const float pd = Dist2d(g_prescan.o.point, here);
      if (pd <= kReachCm &&
          (!rule_p || ChainFaceOk(g_prescan.o.point, g_prescan.o.wall_yaw, rule.start, rule.dir_x, rule.dir_z, nullptr)))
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
  const uint32_t low_type = Load32(base, player + kCandidate);
  const bool low = REXCVAR_GET(pdz_cover_roll_low_crouched_Sun20Dec) && low_type != 0 && (low_type & 0x18u) == 0;
  g_low_entry = low ? player : 0;
  g_low_entry_done = false;
  {
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = player;
    f.ctx.r4.u64 = player;
    __imp__sub_825AAAD0(f.ctx, base); // Rare's cover press (the freshness is checked above)
  }
  g_low_entry = 0;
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
              g_low_entry_done                        ? "low cover: Rare's CROUCHED entry, straight from the roll"
              : LoadF(base, player + kHeightDir) < 0.0f ? "crouched"
                                                       : "standing", g_counts[e.kind][1], g_counts[e.kind][0]);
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

// (Sun 20 Dec, B2) around Rare's entry (sub_824FD738, hooked in cover_log_tu3.cpp): from a roll into LOW cover the entry sees Jo crouched, as
// when she walks into it crouched: his crouched clip straight from the roll's end, and no stand-up first. Her stance itself (the sign of
// +0x1684) is put back when the entry has started, so on leaving she stands or crouches as before.
float PdzCoverLowEntryBegin_Sun20Dec(uint8_t *base, uint32_t player)
{
  const float dir = LoadF(base, player + kHeightDir);
  if (g_low_entry == 0 || player != g_low_entry || dir < 0.0f)
  {
    return 0.0f;
  }
  StoreF(base, player + kHeightDir, dir > 0.0f ? -dir : -1.0f);
  return dir > 0.0f ? dir : 1.0f;
}
void PdzCoverLowEntryEnd_Sun20Dec(uint8_t *base, uint32_t player, float dir)
{
  if (dir > 0.0f)
  {
    StoreF(base, player + kHeightDir, dir); // (held through the entry it drove her height down to 6 cm: run b8_nc)
    g_low_entry_done = Load32(base, player + kCoverState) == 1;
  }
}

// (Sun 20 Dec, B3) Rare's crouch step (sub_825AEDD0: action 8 pressed = crouch / stand). It does nothing while Jo rolls, so a click of the
// left stick during the roll was lost. It is kept, as the press for cover is, and given once the roll has ended.
REXCVAR_DEFINE_BOOL(pdz_crouch_in_roll_Sun20Dec, true, "Gameplay",
                    "Crouch pressed while Jo rolls is kept and takes effect as the roll ends. false = it is lost, as in the original")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace
{
  constexpr uint32_t kActionCrouch = 1u << 8;
  struct KeptCrouch
  {
    bool seen = false, kept = false, was_down = false;
    uint32_t player = 0, gives = 0;
    std::chrono::steady_clock::time_point pressed{}, end{};
  };
  KeptCrouch g_crouch;
} // namespace
REX_EXTERN(__imp__sub_825AEDD0);
REX_HOOK_RAW(sub_825AEDD0)
{
  KeptCrouch &k = g_crouch;
  const uint32_t player = ctx.r3.u32;
  if (!k.seen && !k.kept)
  {
    __imp__sub_825AEDD0(ctx, base);
    return;
  }
  const uint32_t input = player == k.player ? Load32(base, player + kInputBlock) : 0;
  const uint32_t bits_p = Ptr(input) ? Load32(base, input + kInputPressed) : 0;
  const auto now = std::chrono::steady_clock::now();
  if (player != k.player || !Ptr(bits_p) || k.seen || LoadF(base, player + kRollTimer) > 0.0f)
  {
    __imp__sub_825AEDD0(ctx, base);
    return;
  }
  const double ms = std::chrono::duration<double, std::milli>(now - k.end).count();
  if (Load32(base, player + kCoverState) != 0 || ms > 400.0 || (Load32(base, bits_p) & kActionCrouch))
  {
    REXLOG_INFO("pdz_crouch: the click kept during the roll was not used: {}", Load32(base, player + kCoverState) != 0 ? "the roll ended in cover"
                                                                              : ms > 400.0 ? "the crouch did not start within 0.4 s" : "a new click came");
    k = KeptCrouch{};
    __imp__sub_825AEDD0(ctx, base);
    return;
  }
  Store32(base, bits_p, Load32(base, bits_p) | kActionCrouch);
  __imp__sub_825AEDD0(ctx, base);
  Store32(base, bits_p, Load32(base, bits_p) & ~kActionCrouch);
  ++k.gives;
  const bool down = LoadF(base, player + kHeightDir) < 0.0f;
  if (down != k.was_down)
  {
    REXLOG_INFO("pdz_crouch: the click made during the roll TAKEN {:.0f} ms after the roll's end ({:.0f} ms after the click): {}", ms,
                std::chrono::duration<double, std::milli>(now - k.pressed).count(), down ? "crouching" : "standing up");
    k = KeptCrouch{};
  }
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

  // (Sun 20 Dec, B3) the left stick clicked during a roll (end false), and the roll's end (end true)
  void PdzCrouchInRoll_Sun20Dec(uint8_t *b, uint32_t ch, bool end)
  {
    KeptCrouch &k = g_crouch;
    if (!end)
    {
      k = KeptCrouch{};
      k.seen = true;
      k.player = ch;
      k.pressed = std::chrono::steady_clock::now();
      REXLOG_INFO("pdz_crouch: the left stick was clicked during a roll: kept until the roll ends");
    }
    else if (k.seen)
    {
      k.seen = false;
      k.kept = ch == k.player;
      k.end = std::chrono::steady_clock::now();
      k.was_down = LoadF(b, ch + kHeightDir) < 0.0f;
    }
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
      if (REXCVAR_GET(pdz_crouch_in_roll_Sun20Dec) && (PressedBits(b, input) & (1u << 8)))
      {
        PdzCrouchInRoll_Sun20Dec(b, ch, false); // (Sun 20 Dec, B3)
      }
      return;
    }
    // the roll's end
    r.rolling = false;
    PdzCrouchInRoll_Sun20Dec(b, ch, true);
    float p[3];
    for (int i = 0; i < 3; ++i)
    {
      p[i] = LoadF(b, ch + kPosition + 4 * i);
    }
    const float dx = p[0] - r.start[0], dz = p[2] - r.start[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    const bool any = REXCVAR_GET(pdz_cover_roll_any_Sat19Dec); // (Sat 19 Dec) a tap of A anywhere in the roll counts, not only A held at its end
    const int kind = r.from_cover ? (ChainOn() && (r.a_pressed || (any && r.a_held)) ? 1 : 0)
                                  : (RollInOn() && (r.a_held || a_held || (any && r.a_pressed)) ? 2 : 0);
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
    e.cut = g_cut.done && g_cut.player == ch && g_cut.roll == r.count;
    e.cut_yaw = g_cut.yaw;
    if (!e.cut && any)
    {
      REXLOG_INFO("pdz_cover: ROLL {} was not cut short: {} scan(s) during it with A pressed, cover seen in {}{}", r.count,
                  g_cut_seen.roll == r.count ? g_cut_seen.scans : 0, g_cut_seen.roll == r.count ? g_cut_seen.seen : 0,
                  g_cut_seen.roll == r.count && g_cut_seen.seen ? fmt::format(" (the nearest: type {:#x} at {:.0f} cm)", g_cut_seen.type, g_cut_seen.nearest) : std::string());
    }
    g_cut = RollCut{};
    ++g_counts[kind][0];
  }
} // namespace

// (Tue 22 Dec, T4 gold, D; the owner 18:49, third report: "Still looks like Jo stands up before entering low cover with a roll from a standing
// start") The log said "crouched" for those rolls: that is her STATE. This records her BODY on every frame, from each roll's start until
// 2.5 s after its end: the capsule height, the camera, the highest bone of her body and of her head (both matrix buffers: one is the
// frame being made, the other the frame before), the cover state and pose clip, and the animation slots playing with their weights.
REXCVAR_DEFINE_BOOL(pdz_cover_roll_body_log_Tue22Dec, false, "Debug",
                    "Log only (Tue 22 Dec): one line per frame from the start of every roll until 2.5 s after its end: Jo's capsule height, "
                    "the camera's height, the highest bone of her body and of her head, the cover state and the animations playing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace
{
  struct BodyLog
  {
    uint32_t roll = 0, lines = 0;
    bool was_rolling = false, live = false;
    std::chrono::steady_clock::time_point start{}, end{};
  };
  BodyLog g_body_log;
  // the bones of a model instance (or of Jo's animation object: the same layout): n = [[inst] + 8], 64 bytes a bone in the
  // buffer [inst + 60 + 4 x slot], its place at +48
  bool BonesReach(const uint8_t *b, uint32_t inst, uint32_t slot, uint32_t &n, float &lo, float &hi, uint32_t &top)
  {
    n = top = 0;
    lo = hi = 0.0f;
    if (!pdz::guestmem::Ok(b, inst, 72))
    {
      return false;
    }
    const uint32_t asset = Load32(b, inst), m = Load32(b, inst + 60 + 4 * (slot & 1u));
    if (!pdz::guestmem::Ok(b, asset, 12))
    {
      return false;
    }
    n = Load32(b, asset + 8);
    if (n == 0 || n > 256 || !pdz::guestmem::Ok(b, m, 64 * n))
    {
      n = 0;
      return false;
    }
    lo = 1e9f;
    hi = -1e9f;
    for (uint32_t k = 0; k < n; ++k)
    {
      const float y = LoadF(b, m + 64 * k + 52);
      lo = std::min(lo, y);
      if (y > hi)
      {
        hi = y;
        top = k;
      }
    }
    return true;
  }
  void RollBodyLog(PPCContext &ctx, uint8_t *b, uint32_t ch, float timer)
  {
    BodyLog &g = g_body_log;
    if (!REXCVAR_GET(pdz_cover_roll_body_log_Tue22Dec))
    {
      g.live = false;
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    const bool rolling = timer > 0.0f;
    if (rolling && !g.was_rolling)
    {
      g = BodyLog{};
      g.roll = g_track.count;
      g.live = true;
      g.start = now;
    }
    if (!rolling && g.was_rolling)
    {
      g.end = now;
    }
    g.was_rolling = rolling;
    if (!g.live || g.lines > 1500)
    {
      return;
    }
    if (!rolling && std::chrono::duration<double>(now - g.end).count() > 2.5)
    {
      g.live = false;
      REXLOG_INFO("pdz_cover: BODY roll {} end of record ({} frames)", g.roll, g.lines);
      return;
    }
    ++g.lines;
    const uint32_t views = Load32(b, 0x82D69048);
    const float jy = LoadF(b, ch + kPosition + 4), cy = Ptr(views) ? LoadF(b, views + 952) : 0.0f;
    const uint32_t body = Load32(b, ch + 72), head = Load32(b, ch + 4104), slot = Load32(b, 0x82FBE3C0u) & 1u;
    uint32_t bn[2] = {}, hn[2] = {}, bt[2] = {}, ht[2] = {};
    float blo[2] = {}, bhi[2] = {}, hlo[2] = {}, hhi[2] = {};
    for (uint32_t k = 0; k < 2; ++k) // 0 = the buffer being written, 1 = the other one
    {
      BonesReach(b, body, slot ^ k, bn[k], blo[k], bhi[k], bt[k]);
      BonesReach(b, head, slot ^ k, hn[k], hlo[k], hhi[k], ht[k]);
    }
    uint32_t pose = 0;
    if (Load32(b, ch + kCoverState) != 0)
    {
      rex::CallFrame f(ctx);
      f.ctx.r3.u64 = ch;
      sub_824FFFC0(f.ctx, b);
      pose = f.ctx.r3.u32;
    }
    std::string slots;
    const uint32_t S = pdz::guestmem::Ok(b, body, 8) ? Load32(b, body + 4) : 0;
    const uint32_t nodes = pdz::guestmem::Ok(b, S, 64) ? Load32(b, S + 12) : 0, first = nodes ? Load32(b, S + 20) : 0;
    if (pdz::guestmem::Ok(b, nodes, 8) && first)
    {
      int32_t i = int16_t(int32_t(first - nodes) >> 3);
      for (int k = 0; i != -1 && k < 24; ++k)
      {
        const uint32_t node = nodes + uint32_t(i) * 8;
        if (!pdz::guestmem::Ok(b, node, 8))
        {
          break;
        }
        const uint32_t sl = Load32(b, node + 4);
        i = int16_t((uint32_t(b[node + 2]) << 8) | b[node + 3]);
        if (!pdz::guestmem::Ok(b, sl, 340))
        {
          continue;
        }
        const uint32_t clip = Load32(b, sl + 16);
        slots += fmt::format(" [id {} on {} t {:.3f} w {:.2f}/{:.2f} len {:.2f}]", b[sl], b[sl + 12], LoadF(b, sl + 16 + 148), LoadF(b, sl + 292), LoadF(b, sl + 296),
                             pdz::guestmem::Ok(b, clip, 68) ? LoadF(b, clip + 28) : 0.0f);
      }
    }
    // the bones that were highest while she stood and while she sat in cover (70 to 72: her head), and the first one, as they are held
    float by[4] = {};
    if (const uint32_t bm = pdz::guestmem::Ok(b, body, 72) ? Load32(b, body + 60 + 4 * slot) : 0; bn[0] > 72 && pdz::guestmem::Ok(b, bm, 64 * 73))
    {
      const uint32_t which[4] = {0, 70, 71, 72};
      for (uint32_t k = 0; k < 4; ++k)
      {
        by[k] = LoadF(b, bm + 64 * which[k] + 52);
      }
    }
    REXLOG_INFO("pdz_cover: BODY roll {} f {} t {:.0f} ms {} (timer {:.3f}) | cover state {} pose {} | capsule {:.1f} (blend left {:.2f}, dir {:+.0f}) | Jo y {:.1f} | "
                "camera {:.1f} = {:+.1f} | body bones {} top {:.1f} (bone {}) low {:.1f} / other buffer top {:.1f} (bone {}) | head bones {} {:.1f}..{:.1f} / other "
                "buffer {:.1f}..{:.1f} | bones 0/70/71/72 y {:.1f} {:.1f} {:.1f} {:.1f} | slots:{}",
                g.roll, Load32(b, kFrameCounter), std::chrono::duration<double, std::milli>(now - g.start).count(), rolling ? "ROLLING" : "after", timer,
                Load32(b, ch + kCoverState), pose, LoadF(b, ch + kHeight), LoadF(b, ch + kHeight + 4), LoadF(b, ch + kHeightDir), jy, cy, cy - jy, bn[0], bhi[0], bt[0],
                blo[0], bhi[1], bt[1], hn[0], hlo[0], hhi[0], hlo[1], hhi[1], by[0], by[1], by[2], by[3], slots);
  }
} // namespace

// (Sun 20 Dec night, A3; the owner 22:38: "Still looks like jo stands up before going into low cover when rolling in") Rare stands Jo up at the end
// of every roll unless +3892 says she started it crouched; our low entry (pdz_cover_roll_low_crouched_Sun20Dec) came after that stand-up, so
// she went up and down again. Now, once a roll that is meant to end in cover (A held / pressed with the roll into cover or the chain on) has
// LOW cover ahead in reach (Rare's scan along the roll), +3892 is set for the rest of the roll, as the roll out of a crouched pose does:
// the roll ends in Rare's crouch state and the entry starts from it. Tall cover, and rolls without cover ahead, keep Rare's stand-up.
REXCVAR_DEFINE_BOOL(pdz_cover_roll_low_keep_crouch_Sun20Dec, true, "Gameplay",
                    "A roll into LOW cover ends crouched (Rare's crouch is kept through the roll's end), so Jo goes straight from the roll into the "
                    "crouched cover pose without standing up first. false = she stands up at the end of the roll, then crouches for the cover")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 22 Dec, T4 gold, D; the owner 18:49, third report) A roll cut short for cover in reach has its clip put at its END so that Rare's roll
// tick ends the roll. The end of the standing dive is Jo STANDING: her body is drawn at that pose and blends down from it into the low
// cover pose, whatever her capsule says. With this the clip goes back to where it was once Rare's tick has ended the roll (only for LOW
// cover), so what follows blends out of the tumble she was in.
// (Thu 24 Dec, the tester 12:20) 0 by default in this build: Jo was moved to another room on leaving a cover she had rolled into (12:13, clean5),
// and the tester's order is that standing up for a moment is acceptable, being moved is not. By the code this switch writes the roll clip's time
// and nothing else; the move came from the stored leave place (pdz_cover_entry_place_Thu24Dec below). It stays 0 until he has played it.
REXCVAR_DEFINE_INT32(pdz_cover_roll_low_pose_Tue22Dec, 0, "Gameplay",
                     "A roll cut short into LOW cover: 1 = the roll's animation goes back to the point where it was cut once Rare has ended the "
                     "roll, so Jo's body goes from the tumble into the crouched cover pose and never shows the dive's standing end. 0 = the "
                     "animation is left at its end (she is drawn standing for a moment)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 22 Dec, T4 gold, D; the owner's ROLL 12 at the Outpost, 18:49:19) After a lean over LOW cover Rare leaves Jo's height at standing while
// she sits behind the wall again (drawn crouched, cover pose 20). A roll out of that cover then starts from standing height and comes
// down over Rare's half second, through the first half of the dive. 1 = her height is Rare's crouch height from the roll's first frame,
// as she is drawn.
REXCVAR_DEFINE_INT32(pdz_cover_roll_out_low_height_Tue22Dec, 0, "Gameplay",
                     "A roll out of LOW cover while Rare still holds Jo's height at standing (after a lean): 1 = her height is the crouch "
                     "height from the roll's first frame, as she is drawn behind the wall. 0 = it comes down at Rare's speed during the roll")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REX_HOOK_RAW(sub_82506198)
{
  const uint32_t ch = ctx.r3.u32;
  uint32_t low_cut_slot = 0; // (Tue 22 Dec, D) the roll clip's slot when this tick cuts the roll for LOW cover
  float low_cut_was = 0.0f;
  if (REXCVAR_GET(pdz_cover_roll_low_keep_crouch_Sun20Dec) && g_track.rolling && g_track.player == ch && SoloPlayerOne(base, ch) &&
      LoadF(base, ch + kRollTimer) > 0.0f && base[ch + kRollWasCrouched] == 0 && g_prescan.have && g_prescan.o.type != 0 &&
      (g_prescan.o.type & 0x18u) == 0 && Load32(base, kFrameCounter) - g_prescan.frame < 30 &&
      ((g_track.from_cover && ChainOn() && (g_track.a_pressed || g_track.a_held)) ||
       (!g_track.from_cover && RollInOn() && (g_track.a_held || g_track.a_pressed))))
  {
    base[ch + kRollWasCrouched] = 1;
    REXLOG_INFO("pdz_cover: ROLL {} heads into LOW cover (type {:#x}, {:.0f} cm): Rare's crouch kept through the roll's end (+3892 set), {:.2f} s "
                "of the roll left; {}",
                g_track.count, g_prescan.o.type, g_prescan.o.dist, LoadF(base, ch + kRollTimer), HeightText(base, ch));
  }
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
  // (Sat 19 Dec, part 2) cover within reach: the clip at its end, so this tick is the roll's last (Rare's own end of it)
  if (g_cut.want)
  {
    float was = 0.0f;
    if (g_cut.player == ch && SoloPlayerOne(base, ch) && LoadF(base, ch + kRollTimer) > 0.0f && g_track.rolling && g_track.count == g_cut.roll)
    {
      const float left = LoadF(base, ch + kRollTimer);
      g_cut.done = EndRollClip(ctx, base, ch, was);
      if (g_cut.done && g_cut.type != 0 && (g_cut.type & 0x18u) == 0)
      {
        low_cut_slot = RollClipSlot(ctx, base, ch);
        low_cut_was = was;
      }
      REXLOG_INFO("pdz_cover: ROLL CUT: cover (type {:#x}) {:.0f} cm from Jo, {:.0f} cm into the roll, {:.2f} s of it left (the clip at {:.0f} %): {}", g_cut.type,
                  g_cut.dist, g_cut.moved, left, was * 100.0f, g_cut.done ? "the roll ends here" : "NOT ended (no roll clip found): cover at its end instead");
      g_cut.want = false;
    }
    else if (ch == g_cut.player)
    {
      g_cut = RollCut{};
    }
  }
  __imp__sub_82506198(ctx, base);
  if (low_cut_slot)
  {
    const int32_t mode = REXCVAR_GET(pdz_cover_roll_low_pose_Tue22Dec);
    const uint32_t now_slot = RollClipSlot(ctx, base, ch);
    const float timer = LoadF(base, ch + kRollTimer), at = now_slot == low_cut_slot ? LoadF(base, now_slot + 164) : -1.0f;
    const bool back = mode >= 1 && timer <= 0.0f && now_slot == low_cut_slot;
    if (back)
    {
      StoreF(base, low_cut_slot + 164, low_cut_was);
    }
    REXLOG_INFO("pdz_cover: ROLL CUT into LOW cover: after Rare's tick the roll timer is {:.2f}, the clip's slot is {} (clip at {:.0f} %): {}", timer,
                now_slot == low_cut_slot ? "still there" : now_slot ? "ANOTHER slot" : "gone", at * 100.0f,
                back ? fmt::format("the clip put back at {:.0f} % (pdz_cover_roll_low_pose_Tue22Dec)", low_cut_was * 100.0f)
                     : mode >= 1 ? "NOT put back" : "left at its end (the switch is 0)");
  }
  if (force)
  {
    g_force_crouch_dive = false;
    if (LoadF(base, ch + kRollTimer) > 0.0f)
    {
      const bool was = base[ch + kRollWasCrouched] != 0;
      base[ch + kRollWasCrouched] = 1;
      float out_stand = 0.0f, out_crouch = 0.0f; // (Tue 22 Dec, D: pdz_cover_roll_out_low_height_Tue22Dec)
      if (const float hnow = LoadF(base, ch + kHeight); Heights(base, out_stand, out_crouch) && out_crouch > 0.0f && hnow > out_crouch + 0.5f)
      {
        const bool set = REXCVAR_GET(pdz_cover_roll_out_low_height_Tue22Dec) >= 1;
        if (set)
        {
          StoreF(base, ch + kHeight, out_crouch);
        }
        REXLOG_INFO("pdz_cover: ROLL-OUT from a crouched pose with her height at {:.1f} (crouch {:.1f}, stand {:.1f}): {}", hnow, out_crouch, out_stand,
                    set ? "set to the crouch height at once (pdz_cover_roll_out_low_height_Tue22Dec)" : "left to come down at Rare's speed (the switch is 0)");
      }
      REXLOG_INFO("pdz_cover: ROLL-OUT from a crouched pose ({}): Rare's crouched dive, Rare's crouch at its own speed, "
                  "no stand-up at the end{} (at the start: {}; now: {})",
                  g_pose, was ? "" : " (+3892 set)", before, HeightText(base, ch));
    }
  }
  if (SoloPlayerOne(base, ch))
  {
    const float tnow = LoadF(base, ch + kRollTimer);
    TrackRoll(base, ch, tnow);
    RollBodyLog(ctx, base, ch, tnow); // (Tue 22 Dec, D; log only)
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

// ======================================================================================================================
// (Sat 19 Dec, round 6) After Rare's camera manager made player 1's view: the camera on leaving cover.
// ======================================================================================================================
// The owner: "the camera pops back to where Jo was when she ENTERED cover rather than where she EXITS from, especially if you're rolling
// between covers". Measured: in cover only her pose stands at the wall (anchored at +7408); Rare keeps the place where she stood when
// the stay began at +7432 (one store, sub_824FD738) and uses it on leaving (A) as the end of her step out (clip 83, 82500390) and as
// the place the first-person camera waits at (sub_82505310 -> mode 0 +144). Rare's own covers start within a step of the wall; a roll
// into cover starts up to 1.3 m away. Here it follows the cover she is at; the roll-out (at once) already leaves from there.
REXCVAR_DEFINE_BOOL(pdz_cover_exit_cam_current_Sat19Dec, true, "Gameplay",
                    "Leaving cover: Jo and the first-person camera leave from where she IS (the cover she stands at), not from where she "
                    "stood when she entered it. false = Rare's stored entry place")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Thu 24 Dec; the tester 12:13, clean5: "Left cover and it sent me back to a different room") Rare's leave with A (825003B0, 824FEB24) plays
// Jo's step out so that it ENDS at the place stored at +7432. That place has ONE writer: Rare's own cover detection (82502078), each time one
// of its scans ends while she is out of cover (the line above said sub_824FD738: that one only reads it). A roll into cover enters by OUR scan
// and Rare's press, so the place is whatever Rare's detection last wrote; in the tester's run it had been silent for 18 s and the place was 9 m
// away in the room before. The correction below then refused it as "wild" (over 6 m) four times in a row, and A carried her there.
// Now: (a) at every cover entry a stored place that is not where Jo stands is made her place, which is what Rare's detection writes when
// it runs; (b) a stored place the correction below would refuse is set to the cover itself when the cover is where Jo is.
REXCVAR_DEFINE_BOOL(pdz_cover_entry_place_Thu24Dec, true, "Gameplay",
                    "Leaving cover with A: the place Jo steps out to is always one made at THIS cover entry. Rare's own code stores it only "
                    "when its cover search has just run; after a roll into cover it could be a place from long before (another room), "
                    "and leaving carried her there. false = the stored place is used as it is")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Before Rare's cover entry (sub_824FD738's hook, cover_log_tu3.cpp).
void PdzCoverEntryPlace_Thu24Dec(PPCContext &ctx, uint8_t *base, uint32_t player)
{
  constexpr uint32_t kEntryPlace = 0x1D08;
  if (!REXCVAR_GET(pdz_cover_entry_place_Thu24Dec) || !SoloPlayerOne(base, player))
  {
    return;
  }
  uint32_t posp = 0;
  {
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = player;
    sub_82151210(f.ctx, base); // (as Rare's detection asks for her place)
    posp = f.ctx.r3.u32;
  }
  if (!Ptr(posp))
  {
    return;
  }
  const float jo[3] = {LoadF(base, posp), LoadF(base, posp + 4), LoadF(base, posp + 8)};
  const float was[3] = {LoadF(base, player + kEntryPlace), LoadF(base, player + kEntryPlace + 4), LoadF(base, player + kEntryPlace + 8)};
  const float dx = was[0] - jo[0], dy = was[1] - jo[1], dz = was[2] - jo[2], d = std::sqrt(dx * dx + dz * dz);
  if (!std::isfinite(jo[0]) || !std::isfinite(jo[1]) || !std::isfinite(jo[2]))
  {
    return;
  }
  if (std::isfinite(d) && std::isfinite(dy) && d <= 40.0f && std::fabs(dy) <= 40.0f)
  {
    return; // Rare's detection has just stored it: nothing to do
  }
  for (uint32_t i = 0; i < 3; ++i)
  {
    Store32(base, player + kEntryPlace + 4 * i, Load32(base, posp + 4 * i));
  }
  REXLOG_INFO("pdz_cover: ENTRY PLACE: the stored leave place ({:.0f} {:.0f} {:.0f}) was {:.0f} cm away from Jo ({:.0f} cm in height) at this "
              "cover entry: an old one (Rare's cover search had not run just before): set to where she stands ({:.0f} {:.0f} {:.0f}) "
              "(pdz_cover_entry_place_Thu24Dec)",
              was[0], was[1], was[2], d, std::fabs(dy), jo[0], jo[1], jo[2]);
}
REXCVAR_DEFINE_BOOL(pdz_cover_exit_cam_log_Sat19Dec, false, "Debug",
                    "Log only: one line a frame for 75 frames from the moment Jo starts to leave cover: the camera against her, the camera "
                    "modes' own places, what moved")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace
{
  struct ExitCam
  {
    uint32_t left = 0, last_state = 0, n = 0;
    float cam[3] = {}, jo[3] = {};
  };
  ExitCam g_exit_cam;
}
void PdzCoverExitCamera_Sat19Dec(PPCContext &ctx, uint8_t *base, uint32_t mgr, double step)
{
  const uint32_t player = g_exit.player;
  if (!Ptr(player) || !SoloPlayerOne(base, player) || mgr != Load32(base, 0x82D69048))
  {
    return;
  }
  ExitCam &e = g_exit_cam;
  const uint32_t state = Load32(base, player + kCoverState);
  constexpr uint32_t kEntryPlace = 0x1D08; // +7432 vec3: Jo's place when the stay began
  if (state >= 2 && state <= 4 && REXCVAR_GET(pdz_cover_exit_cam_current_Sat19Dec))
  {
    const float a[3] = {LoadF(base, player + kCoverAnchor), LoadF(base, player + kCoverAnchor + 4), LoadF(base, player + kCoverAnchor + 8)};
    const float was[3] = {LoadF(base, player + kEntryPlace), LoadF(base, player + kEntryPlace + 4), LoadF(base, player + kEntryPlace + 8)};
    const float dx = was[0] - a[0], dy = was[1] - a[1], dz = was[2] - a[2], d = std::sqrt(dx * dx + dz * dz);
    if (d > 0.5f && d < 600.0f && std::fabs(dy) < 100.0f) // (a wild value of either is left alone)
    {
      Store32(base, player + kEntryPlace, Load32(base, player + kCoverAnchor));
      Store32(base, player + kEntryPlace + 8, Load32(base, player + kCoverAnchor + 8));
      REXLOG_INFO("pdz_cover: STAY: Jo entered from ({:.0f} {:.0f} {:.0f}), {:.0f} cm from this cover ({:.0f} {:.0f} {:.0f}): she and the "
                  "first-person camera will leave from the cover itself", was[0], was[1], was[2], d, a[0], a[1], a[2]);
    }
    else if (!(d <= 0.5f && std::fabs(dy) < 100.0f) && REXCVAR_GET(pdz_cover_entry_place_Thu24Dec))
    {
      // (Thu 24 Dec) the stored place is far from this cover (or not a number). If the cover is where Jo is, the stored place is the
      // old one: it becomes the cover itself, all three numbers. If the cover is not where she is either, nothing is written.
      const float jx = LoadF(base, player + kPosition) - a[0], jy = LoadF(base, player + kPosition + 4) - a[1], jz = LoadF(base, player + kPosition + 8) - a[2];
      const float jd = std::sqrt(jx * jx + jz * jz);
      static uint32_t refused = 0;
      if (std::isfinite(jd) && std::isfinite(jy) && jd < 250.0f && std::fabs(jy) < 150.0f)
      {
        for (uint32_t i = 0; i < 3; ++i)
        {
          Store32(base, player + kEntryPlace + 4 * i, Load32(base, player + kCoverAnchor + 4 * i));
        }
        REXLOG_INFO("pdz_cover: STAY: the stored leave place ({:.0f} {:.0f} {:.0f}) is {:.0f} cm from this cover ({:.0f} {:.0f} {:.0f}), {:.0f} cm "
                    "in height: an old one. Jo is {:.0f} cm from the cover: the leave place is now the cover itself "
                    "(pdz_cover_entry_place_Thu24Dec)", was[0], was[1], was[2], d, a[0], a[1], a[2], std::fabs(dy), jd);
      }
      else if (++refused <= 20)
      {
        REXLOG_INFO("pdz_cover: STAY: the stored leave place ({:.0f} {:.0f} {:.0f}) is {:.0f} cm from this cover ({:.0f} {:.0f} {:.0f}) and Jo "
                    "herself is {:.0f} cm from it ({:.0f} in height): nothing written (logged 20 times)", was[0], was[1], was[2], d, a[0], a[1],
                    a[2], jd, std::fabs(jy));
      }
    }
  }
  if (REXCVAR_GET(pdz_cover_exit_cam_log_Sat19Dec) && state != e.last_state)
  {
    e.left = state == 5 || state == 0 ? 75 : 4;
  }
  if (REXCVAR_GET(pdz_cover_exit_cam_log_Sat19Dec) && !e.left && state != 0 && Load32(base, kFrameCounter) % 40 == 0)
  {
    e.left = 1;
  }
  float cam[3], jo[3];
  for (int i = 0; i < 3; ++i)
  {
    cam[i] = LoadF(base, mgr + 948 + 4 * i);
    jo[i] = LoadF(base, player + kPosition + 4 * i);
  }
  if (e.left)
  {
    --e.left;
    std::string modes;
    const uint32_t top = Load32(base, mgr + 1092);
    for (uint32_t a = mgr + 20; a < top && a < mgr + 60; a += 4)
    {
      const uint32_t m = Load32(base, a);
      modes += fmt::format(" [{:08X} {:.0f} {:.0f} {:.0f} | look {:.0f} {:.0f} {:.0f}]", Ptr(m) ? Load32(base, m) : 0, LoadF(base, m + 4) - jo[0], LoadF(base, m + 8) - jo[1],
                           LoadF(base, m + 12) - jo[2], LoadF(base, m + 16) - LoadF(base, m + 4), LoadF(base, m + 20) - LoadF(base, m + 8), LoadF(base, m + 24) - LoadF(base, m + 12));
    }
    const uint32_t m0 = Mode0(ctx, base, player);
    const auto moved = [](const float *a, const float *c) { return std::sqrt((a[0] - c[0]) * (a[0] - c[0]) + (a[1] - c[1]) * (a[1] - c[1]) + (a[2] - c[2]) * (a[2] - c[2])); };
    REXLOG_INFO("pdz_cover: EXIT CAM f{} state {} roll {:.2f} step {:.4f}: camera - Jo ({:.0f} {:.0f} {:.0f}), moved {:.1f}, Jo moved {:.1f}; Jo ({:.0f} {:.0f} {:.0f}); view yaw {:.1f} pitch {:.1f}; "
                "mode 0 offset ({:.0f} {:.0f} {:.0f}) vector ({:.0f} {:.0f} {:.0f}); anchor ({:.0f} {:.0f} {:.0f}) entry place ({:.0f} {:.0f} {:.0f}); modes:{}",
                75 - e.left, state, LoadF(base, player + kRollTimer), step, cam[0] - jo[0], cam[1] - jo[1], cam[2] - jo[2], moved(cam, e.cam), moved(jo, e.jo), jo[0], jo[1], jo[2],
                LoadF(base, player + kViewYaw), LoadF(base, player + kViewYaw + 4), Ptr(m0) ? LoadF(base, m0 + 160) : 0.0f, Ptr(m0) ? LoadF(base, m0 + 164) : 0.0f,
                Ptr(m0) ? LoadF(base, m0 + 168) : 0.0f, Ptr(m0) ? LoadF(base, m0 + 172) : 0.0f, Ptr(m0) ? LoadF(base, m0 + 176) : 0.0f, Ptr(m0) ? LoadF(base, m0 + 180) : 0.0f, LoadF(base, player + kCoverAnchor), LoadF(base, player + kCoverAnchor + 4), LoadF(base, player + kCoverAnchor + 8), LoadF(base, player + 7524), LoadF(base, player + 7528), LoadF(base, player + 7532), modes);
  }
  e.last_state = state;
  for (int i = 0; i < 3; ++i)
  {
    e.cam[i] = cam[i];
    e.jo[i] = jo[i];
  }
}
