// Jo's scripted moves at the frame rate (Thu 26 Nov 2026; pdz_fix_scripted_smooth, on). TU3.
//
// The cause: Rare plays the player's scripted-move clips (getting on a mounted gun: 2.2 s by its A prompt, 0.833 s by a
// direct Use; River's hardpoints the same) in the animation library's interpolation mode 0, "none": each key (30 a
// second) is held until the next. The clips' time moves every frame, the sample does not, so at 60 her pose changed on
// every 2nd frame and at 120 on every 4th, and her body (+48), which follows the sampled root, jumped as often. The
// camera of these moves, the animated camera mode (vtable 82095C38, update 822127F0), plays its own clip (60 keys a
// second) the same way: at 120 the view moved on every 2nd frame.
//
// The fix: Rare's own linear mode 1, call by call, written back to 0 after each call.
//   - While player 1's animated move runs (mount_step_Tue24Nov.cpp's hook of sub_821EA010 inside the mover's
//     animation-driven routine 82697B88 saw her animation object this frame or the one before), every slot of hers in
//     mode 0 with a real clip (2-1000 keys, 0.05-60 s, 10-70 keys a second) for the bones call (sub_821E9000) and, with
//     pdz_fix_scripted_smooth_root, for the time / root call (sub_821E8F70).
//   - The animated camera mode's clip call (sub_821EA3F0 from 82212820) while it is the top mode of player 1's camera
//     manager.
//   Nothing is extrapolated (at a key's time the linear sample is the key); the clocks, lengths and events are Rare's,
//   the move ends where Rare's ends (measured to 0.01 cm). The four hooks are in render/cutscene_smooth.cpp.
//
// Rare's animation object (character +72 = A): [A + 0] the skeleton (+8 bones), [A + 4] = S, the slots: S +12 the list
// (8-byte nodes {+2 next, +4 slot}, +8 the head), S +48 the final local pose (48 bytes a bone: rotation quaternion,
// translation, scale), written by sub_821E9000 (each slot sampled by sub_821EB5A0 -> sub_8271F7B8, blended, copied to
// S +48 at 821E9764 / 821E97F4). A slot: +0 id, +12 on, +16 its sampler (library 8271xxxx: +96 the sampled root,
// +148 t 0..1, +160 rate, +164 interpolation 0 none / 1 linear / 2 cubic, +168 play mode), +292 / +296 weights.
//
// Logs (log only): pdz_skel_log (player 1 every frame: slots, key fractions, pose movement, root, camera modes),
// pdz_skel_census (every object's mode-0 clips). Test aids: pdz_test_jo_turret, pdz_test_jo_list_near, pdz_test_jo_ladder.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_skel_log, false, "Debug",
                    "Log only (Thu 26 Nov): player 1's animation every frame: the step, each slot's time / "
                    "interpolation / weights, the key fraction sampled and how far her final pose moved")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_skel_census, false, "Debug",
                    "Log only (Thu 26 Nov): one line the first time any animated object (guards, player 2, props, "
                    "cutscene characters) plays a clip in Rare's mode 0 (keys held): its class, the clip's keys / "
                    "length, the slot, and whether a cutscene is playing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_fix_scripted_smooth, true, "Gameplay",
                    "Jo's scripted moves (getting on a mounted gun or hardpoint, and other moves the game animates for "
                    "her) and their camera are smooth at 60 / 120: Rare plays these animations without interpolation "
                    "(each 1/30 s key held, the camera's 1/60 s), so her body and the view moved in steps. They are now "
                    "sampled with Rare's own linear mode between the same keys. The move's timing, events and end "
                    "position stay Rare's. Off = Rare's steps")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_fix_scripted_smooth_root, true, "Gameplay",
                    "With pdz_fix_scripted_smooth: her root (where the animation puts her body) is sampled the same way, "
                    "so her body doesn't jump every 1/30 s either. The animation's movement then arrives every frame "
                    "instead of in 1/30 s lumps; at each of Rare's keys she is exactly where Rare puts her, and the move "
                    "ends in the same place. Off = only her pose is smoothed")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Mon 30 Nov (catch-up job): other characters' scripted clips. Jack's mount on River stepped at 30 Hz like Jo's turret
// mount did: the same held-key mode 0. The Thu 26 Nov census saw mode 0 outside cutscenes only on the mount clips (Jo's,
// Counter-Op player 2's); inside cutscenes the 8-key blocks (render/cutscene_smooth.cpp has those). So for any other
// character (class 33 NPC or 2 player at +12), outside a cutscene, every slot in mode 0 with a real clip of more than 8
// keys (10-70 keys a second) gets Rare's linear mode for the bones call and (with pdz_fix_scripted_smooth_root) the
// time / root call, written back after each, exactly as for Jo.
REXCVAR_DEFINE_BOOL(pdz_fix_scripted_smooth_others_Mon30Nov, true, "Gameplay",
                    "With pdz_fix_scripted_smooth: other characters' scripted moves (Jack getting on the hovercraft on "
                    "River, Counter-Op player 2's turret mount) are smooth at 60 / 120 too. Rare plays these clips "
                    "without interpolation (each 1/30 s key held); they are now sampled with Rare's own linear mode "
                    "between the same keys, outside cutscenes. Timing, events and end positions stay Rare's. Off = "
                    "only Jo's moves are smoothed")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Thu 26 Nov evening: the ladder. While Jo climbs (player 1's camera top mode is the ladder mode 82095F70), her climb clip
// (main slot: 26 keys / 0.833 s, rate 1.8, cubic, play mode 1 = stop at the end) is restarted at t = 0 by Rare's ladder
// code each time it ends. Rare's step (rate x step) does not divide the clip: at 60 the 34th frame only has 0.008 of t
// left (t 0.992 -> 1, stopped there), so Jo (and the camera, which follows her) moves a quarter of a frame's distance on
// that frame, about twice a second. The fix keeps Rare's cycle (the same number of frames to the clip's end as Rare's
// steps take at this frame rate) and spaces those frames evenly: each frame's step is (1 - t) / (frames left at Rare's
// step), via the slot's rate for the time call only (written back after). The clip still ends at t = 1 exactly on
// Rare's frame, nothing carries over, her climb speed is Rare's.
REXCVAR_DEFINE_BOOL(pdz_fix_ladder_camera_smooth, true, "Gameplay",
                    "Climbing a ladder is smooth at 60 / 120: Jo's climb animation ends on a part-step once a cycle (about "
                    "twice a second), so she and the camera moved a quarter of a frame's distance on that frame. The "
                    "cycle's frames are now spaced evenly; the cycle's length, her climb speed and where she ends stay "
                    "Rare's. Off = Rare's steps")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_ladder_camera_log, false, "Debug",
                    "Log only (Thu 26 Nov evening): while Jo is on a ladder (camera mode 82095F70), one line a frame: her "
                    "climb clip's t, Rare's step and the step used, and how far the ladder camera's eye and target moved")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_test_jo_turret, 0, "Testing",
                     "TESTING TOOL (Thu 26 Nov): each time the value changes to N > 0, player 1 is made the gunner of "
                     "the Nth nearest free stationary turret (class 0x2E, not on a vehicle) by Rare's own Use of it "
                     "(8258FA50; it has no distance test); her A press gets her off. Every turret is listed")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_test_jo_list_near, 0, "Testing",
                     "TESTING TOOL (Thu 26 Nov): each time the value changes to N > 0, every world object within N metres "
                     "of player 1 is logged (address, class +12, vtable, position, distance), and her mover's ladder "
                     "words (+408 / +412) and mode byte (+605)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_test_jo_ladder, 0, "Testing",
                     "TESTING TOOL (Thu 26 Nov): each time the value changes to N > 0, Rare's own Use (8259A3F8) of the "
                     "nearest class 32 object (a ladder: Nightclub's at 1558 438 1611) is called for player 1")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_test_jo_list_class, 0, "Testing",
                     "TESTING TOOL (Thu 26 Nov evening): each time the value changes to N > 0, every world object of class "
                     "N (+12) in the level is logged with its vtable, position and distance from player 1 (32 = ladders)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_8258FA50);
REX_EXTERN(sub_8259A3F8); // a class 32 object's (ladder's) Use (object, user)
namespace pdz::mountlog
{
  uint32_t MoverOf(uint32_t character); // mount_log_Tue24Nov.cpp (with pdz_mount_log on)
}
 // a hardpoint turret's Use (turret, user)

namespace
{
  constexpr uint32_t kPlayerOne = 0x82E3C3E4, kFrames = 0x82D6BFD8 + 136;
  constexpr uint32_t kMaxBones = 160;
  uint32_t L32(const uint8_t *b, uint32_t a)
  {
    const uint8_t *p = b + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  uint16_t L16(const uint8_t *b, uint32_t a) { return uint16_t((b[a] << 8) | b[a + 1]); }
  float LF(const uint8_t *b, uint32_t a)
  {
    const uint32_t v = L32(b, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  uint32_t g_lines = 0;
  constexpr uint32_t kMaxLines = 40000;
  thread_local bool t_in = false;   // inside player 1's bones call
  thread_local std::string t_keys;  // key lookups seen in it
  std::vector<float> g_prev_pose;   // the final pose of the frame before
  uint32_t g_prev_frame = 0;
  // The animated move (mount_step_Tue24Nov.cpp's hook of sub_821EA010 inside the mover's animation-driven routine): the
  // player's animation object and the frame it was last seen in.
  std::atomic<uint32_t> g_move_anim{0}, g_move_frame{0};
  thread_local uint32_t t_held[8];
  thread_local int t_nheld = 0;
  thread_local uint32_t t_root_held[8];
  std::atomic<uint32_t> g_cam_smoothed{0};
  thread_local int t_root_n = 0;

  uint32_t PlayerOne(const uint8_t *base)
  {
    return pdz::guestmem::Ok(base, kPlayerOne, 4) ? L32(base, kPlayerOne) : 0;
  }

  // The ladder: player 1's camera top mode is the ladder mode (vtable 82095F70; b2_nightclub_ladder: on from getting on
  // to getting off, nowhere else).
  constexpr uint32_t kLadderCamera = 0x82095F70u;
  bool OnLadder(const uint8_t *base, uint32_t ch)
  {
    if (!pdz::guestmem::Ok(base, ch, 0x19A8))
      return false;
    const uint32_t mgr = L32(base, ch + 0x19A4);
    if (!pdz::guestmem::Ok(base, mgr, 0x448))
      return false;
    const uint32_t top = L32(base, mgr + 0x444);
    if (top < mgr + 0x18 || top > mgr + 0x14 + 4 * 64)
      return false;
    const uint32_t mode = L32(base, top - 4);
    return pdz::guestmem::Ok(base, mode, 4) && L32(base, mode) == kLadderCamera;
  }
  thread_local uint32_t t_rate_at[4];
  thread_local uint32_t t_rate_old[4];
  thread_local int t_rate_n = 0;
  uint32_t g_ladder_lines = 0;
  bool LadderLog() { return REXCVAR_GET(pdz_ladder_camera_log) && g_ladder_lines < 30000; }
  float g_ladder_eye[3] = {0, 0, 0}, g_ladder_target[3] = {0, 0, 0};
  uint32_t g_ladder_cam_frame = 0;
  // the even-step counters since the last camera line
  uint32_t g_ladder_even = 0;

  // Before player 1's time call on a ladder: each play-mode-1 slot (stops at its clip's end) gets the even step.
  void LadderBefore(uint8_t *base, uint32_t obj, double step)
  {
    t_rate_n = 0;
    const bool fix = REXCVAR_GET(pdz_fix_ladder_camera_smooth), log = LadderLog();
    if ((!fix && !log) || !(step > 1e-4 && step < 0.2) || !OnLadder(base, obj))
      return;
    const uint32_t A = L32(base, obj + 72);
    if (!pdz::guestmem::Ok(base, A, 8))
      return;
    const uint32_t S = L32(base, A + 4);
    if (!pdz::guestmem::Ok(base, S, 64))
      return;
    const uint32_t nodes = L32(base, S + 12), head = L32(base, S + 20);
    if (!head || !pdz::guestmem::Ok(base, nodes, 8))
      return;
    int32_t i = int16_t(int32_t(head - nodes) >> 3);
    std::string line;
    for (int g = 0; i != -1 && g < 24; ++g)
    {
      const uint32_t node = nodes + uint32_t(i) * 8;
      if (!pdz::guestmem::Ok(base, node, 8))
        break;
      const uint32_t slot = L32(base, node + 4);
      i = int16_t(L16(base, node + 2));
      if (!pdz::guestmem::Ok(base, slot, 340))
        continue;
      const uint32_t smp = slot + 16, clip = L32(base, smp);
      if (L32(base, smp + 168) != 1 || !pdz::guestmem::Ok(base, clip, 68))
        continue;
      const float t = LF(base, smp + 148), rate = LF(base, smp + 160), len = LF(base, clip + 28);
      const uint32_t keys = L16(base, clip + 34);
      if (!(t >= 0.0f && t < 1.0f) || !(rate > 0.01f && rate < 20.0f) || !(len > 0.05f && len < 60.0f) || keys < 2)
        continue;
      const double rare = double(rate) * step, left = 1.0 - double(t);
      // frames to the end at Rare's step (Rare's t reaches 1 on the n-th, stopped there)
      const double n = std::max(1.0, std::ceil(left / rare - 1e-3));
      const double even = left / n;
      const bool use = fix && n >= 2.0 && t_rate_n < 4;
      if (use)
      {
        t_rate_at[t_rate_n] = smp + 160;
        t_rate_old[t_rate_n] = L32(base, smp + 160);
        ++t_rate_n;
        const float r = float(even / step);
        uint32_t v;
        std::memcpy(&v, &r, 4);
        uint8_t *p = base + smp + 160;
        p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
        ++g_ladder_even;
      }
      if (log)
        line += fmt::format(" [slot {} keys {} len {:.3f} t {:.4f} rate {:.3f}: Rare's step {:.4f}, {} frame(s) to the end, step used {:.4f}]",
                            base[slot], keys, len, t, rate, rare, int(n), use ? even : rare);
    }
    if (log && !line.empty())
    {
      ++g_ladder_lines;
      REXLOG_INFO("pdz_ladder: f {} climb step {:.5f}{}", L32(base, kFrames), step, line);
    }
  }
  void LadderAfter(uint8_t *base)
  {
    for (int k = 0; k < t_rate_n; ++k)
    {
      uint8_t *p = base + t_rate_at[k];
      const uint32_t v = t_rate_old[k];
      p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
    }
    t_rate_n = 0;
  }
  bool Logging() { return REXCVAR_GET(pdz_skel_log) && g_lines < kMaxLines; }

  std::string Slots(const uint8_t *base, uint32_t ch)
  {
    std::string s;
    const uint32_t A = L32(base, ch + 72);
    if (!pdz::guestmem::Ok(base, A, 8))
      return s;
    const uint32_t S = L32(base, A + 4);
    if (!pdz::guestmem::Ok(base, S, 64))
      return s;
    const uint32_t nodes = L32(base, S + 12), head = L32(base, S + 20);
    if (!head || !pdz::guestmem::Ok(base, nodes, 8))
      return s;
    int32_t i = int16_t(int32_t(head - nodes) >> 3);
    for (int g = 0; i != -1 && g < 24; ++g)
    {
      const uint32_t node = nodes + uint32_t(i) * 8;
      if (!pdz::guestmem::Ok(base, node, 8))
        break;
      const uint32_t slot = L32(base, node + 4);
      i = int16_t(L16(base, node + 2));
      if (!pdz::guestmem::Ok(base, slot, 340))
        continue;
      const uint32_t clip = L32(base, slot + 16);
      const bool c = pdz::guestmem::Ok(base, clip, 68);
      s += fmt::format(" [id {} on {} t {:.4f} rate {:.3f} interp {} play {} w {:.2f}/{:.2f} st {}/{} keys {} len {:.3f} kstep {:.2f} smp {:08X}]",
                       base[slot], base[slot + 12], LF(base, slot + 16 + 148), LF(base, slot + 16 + 160),
                       L32(base, slot + 16 + 164), L32(base, slot + 16 + 168), LF(base, slot + 292), LF(base, slot + 296),
                       L32(base, slot + 280), L32(base, slot + 284), c ? L16(base, clip + 34) : 0, c ? LF(base, clip + 28) : 0.f,
                       c ? LF(base, clip + 64) : 0.f, slot + 16);
    }
    return s;
  }
} // namespace

namespace pdz::skel
{
  int Linearize(uint8_t *base, uint32_t obj, uint32_t *held, int max);

  int LinearizeOther(uint8_t *base, uint32_t obj, uint32_t *held, int max);

  void TimeBefore(uint8_t *base, uint32_t obj, double step)
  {
    t_root_n = 0;
    t_rate_n = 0;
    if (obj != PlayerOne(base))
    {
      if (REXCVAR_GET(pdz_fix_scripted_smooth) && REXCVAR_GET(pdz_fix_scripted_smooth_root) &&
          REXCVAR_GET(pdz_fix_scripted_smooth_others_Mon30Nov))
        t_root_n = LinearizeOther(base, obj, t_root_held, 8);
      return;
    }
    if (REXCVAR_GET(pdz_fix_scripted_smooth) && REXCVAR_GET(pdz_fix_scripted_smooth_root))
      t_root_n = Linearize(base, obj, t_root_held, 8);
    LadderBefore(base, obj, step);
    if (!Logging() || obj != PlayerOne(base))
      return;
    ++g_lines;
    REXLOG_INFO("pdz_skel: f {} time step {:.5f} root {:.1f} {:.1f} {:.1f} before:{}", L32(base, kFrames), step,
                LF(base, obj + 48), LF(base, obj + 52), LF(base, obj + 56), Slots(base, obj));
  }

  void OnAnimatedMove(const uint8_t *base, uint32_t anim)
  {
    g_move_anim.store(anim, std::memory_order_relaxed);
    g_move_frame.store(L32(base, kFrames), std::memory_order_relaxed);
  }

  // The slots of player 1's animation object that Rare samples in mode 0 with a real clip, during her animated move (seen
  // this frame or the one before): each is put in linear mode 1; *held gets them (the caller writes 0 back).
  int Linearize(uint8_t *base, uint32_t obj, uint32_t *held, int max)
  {
    int n = 0;
    if (!pdz::guestmem::Ok(base, obj, 76))
      return 0;
    const uint32_t A = L32(base, obj + 72);
    const uint32_t f = L32(base, kFrames);
    if (A != g_move_anim.load(std::memory_order_relaxed) || f - g_move_frame.load(std::memory_order_relaxed) > 1 ||
        !pdz::guestmem::Ok(base, A, 8))
      return 0;
    const uint32_t S = L32(base, A + 4);
    if (!pdz::guestmem::Ok(base, S, 64))
      return 0;
    const uint32_t nodes = L32(base, S + 12), head = L32(base, S + 20);
    if (!head || !pdz::guestmem::Ok(base, nodes, 8))
      return 0;
    int32_t i = int16_t(int32_t(head - nodes) >> 3);
    for (int g = 0; i != -1 && g < 24 && n < max; ++g)
    {
      const uint32_t node = nodes + uint32_t(i) * 8;
      if (!pdz::guestmem::Ok(base, node, 8))
        break;
      const uint32_t slot = L32(base, node + 4);
      i = int16_t(L16(base, node + 2));
      if (!pdz::guestmem::Ok(base, slot, 340))
        continue;
      const uint32_t smp = slot + 16, clip = L32(base, smp);
      if (L32(base, smp + 164) != 0 || !pdz::guestmem::Ok(base, clip, 68))
        continue;
      // a real clip: 2..1000 keys over 0.05..60 s, 10..70 keys a second (the scripted moves: 30)
      const float len = LF(base, clip + 28);
      const uint32_t keys = L16(base, clip + 34);
      if (!(len > 0.05f && len < 60.0f) || keys < 2 || keys > 1000 || keys / len < 10.0f || keys / len > 70.0f)
        continue;
      base[smp + 167] = 1;
      held[n++] = smp;
    }
    return n;
  }

  // pdz_fix_scripted_smooth_others_Mon30Nov: another character (class 33 NPC / 2 player), outside a cutscene: each slot
  // in mode 0 with a real clip of more than 8 keys (the cutscene blocks have 8) at 10-70 keys a second is put in linear
  // mode 1; *held gets them (the caller writes 0 back). One log line per character and clip (up to 200).
  int LinearizeOther(uint8_t *base, uint32_t obj, uint32_t *held, int max)
  {
    int n = 0;
    if (!pdz::guestmem::Ok(base, obj, 76))
      return 0;
    const uint32_t cls = L32(base, obj + 12);
    if (cls != 33 && cls != 2)
      return 0;
    const uint32_t cs = L32(base, 0x82D6BFD8u + 68);
    if (pdz::guestmem::Ok(base, cs, 16) && L32(base, cs + 12) == 3)
      return 0; // (a cutscene plays: render/cutscene_smooth.cpp's)
    const uint32_t A = L32(base, obj + 72);
    if (!pdz::guestmem::Ok(base, A, 8))
      return 0;
    const uint32_t S = L32(base, A + 4);
    if (!pdz::guestmem::Ok(base, S, 64))
      return 0;
    const uint32_t nodes = L32(base, S + 12), head = L32(base, S + 20);
    if (!head || !pdz::guestmem::Ok(base, nodes, 8))
      return 0;
    int32_t i = int16_t(int32_t(head - nodes) >> 3);
    for (int g = 0; i != -1 && g < 24 && n < max; ++g)
    {
      const uint32_t node = nodes + uint32_t(i) * 8;
      if (!pdz::guestmem::Ok(base, node, 8))
        break;
      const uint32_t slot = L32(base, node + 4);
      i = int16_t(L16(base, node + 2));
      if (!pdz::guestmem::Ok(base, slot, 340))
        continue;
      const uint32_t smp = slot + 16, clip = L32(base, smp);
      if (L32(base, smp + 164) != 0 || !pdz::guestmem::Ok(base, clip, 68))
        continue;
      const float len = LF(base, clip + 28);
      const uint32_t keys = L16(base, clip + 34);
      if (!(len > 0.05f && len < 60.0f) || keys <= 8 || keys > 1000 || keys / len < 10.0f || keys / len > 70.0f)
        continue;
      base[smp + 167] = 1;
      held[n++] = smp;
      static std::mutex mu;
      static std::vector<uint64_t> seen;
      static std::atomic<uint32_t> lines{0};
      if (lines.load(std::memory_order_relaxed) < 200)
      {
        std::lock_guard<std::mutex> lock(mu);
        const uint64_t k = (uint64_t(obj) << 32) | clip;
        if (lines < 200 && std::find(seen.begin(), seen.end(), k) == seen.end())
        {
          seen.push_back(k);
          ++lines;
          REXLOG_INFO("pdz_skel: {} {:08X} (class {}) plays a scripted clip in Rare's held-key mode: {} keys / {:.3f} s, slot id {}: "
                      "sampled in Rare's linear mode (pdz_fix_scripted_smooth_others_Mon30Nov)",
                      cls == 33 ? "character" : "player", obj, cls, keys, len, base[slot]);
        }
      }
    }
    return n;
  }

  // Player 1's bones call during an animated move (seen this frame or the one before): every slot sampled with mode 0
  // (none) gets Rare's linear mode 1 for this call only; the time / root call keeps Rare's mode.
  void Census(const uint8_t *base, uint32_t obj)
  {
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);
    static std::vector<uint64_t> seen;
    static uint32_t lines = 0;
    if (lines >= 400 || !pdz::guestmem::Ok(base, obj, 76))
      return;
    const uint32_t A = L32(base, obj + 72);
    const uint32_t S = pdz::guestmem::Ok(base, A, 8) ? L32(base, A + 4) : 0;
    if (!pdz::guestmem::Ok(base, S, 64))
      return;
    const uint32_t nodes = L32(base, S + 12), head = L32(base, S + 20);
    if (!head || !pdz::guestmem::Ok(base, nodes, 8))
      return;
    int32_t i = int16_t(int32_t(head - nodes) >> 3);
    for (int g = 0; i != -1 && g < 24; ++g)
    {
      const uint32_t node = nodes + uint32_t(i) * 8;
      if (!pdz::guestmem::Ok(base, node, 8))
        break;
      const uint32_t slot = L32(base, node + 4);
      i = int16_t(L16(base, node + 2));
      if (!pdz::guestmem::Ok(base, slot, 340))
        continue;
      const uint32_t smp = slot + 16, clip = L32(base, smp);
      const float t = LF(base, smp + 148);
      if (L32(base, smp + 164) != 0 || !pdz::guestmem::Ok(base, clip, 68) || !(t > 0.0f && t < 0.999f))
        continue;
      const float len = LF(base, clip + 28);
      const uint32_t keys = L16(base, clip + 34);
      if (!(len > 0.05f && len < 60.0f) || keys < 2 || keys > 4000)
        continue;
      const uint64_t k = (uint64_t(obj) << 32) | clip;
      if (std::find(seen.begin(), seen.end(), k) != seen.end())
        continue;
      if (seen.size() > 4000)
        seen.clear();
      seen.push_back(k);
      ++lines;
      const uint32_t cs = L32(base, 0x82D6BFD8u + 68);
      REXLOG_INFO("pdz_skel_census: object {:08X} class {} vtable {:08X}{}: slot id {} plays a clip in mode 0: {} keys / {:.3f} s "
                  "({:.0f} keys a second), t {:.3f}; cutscene {}",
                  obj, L32(base, obj + 12), L32(base, obj), obj == PlayerOne(base) ? " (player 1)" : "", base[slot], keys, len, keys / len, t,
                  pdz::guestmem::Ok(base, cs, 16) && L32(base, cs + 12) == 3 ? "playing" : "no");
    }
  }

  void BonesBefore(uint8_t *base, uint32_t obj)
  {
    t_nheld = 0;
    if (REXCVAR_GET(pdz_skel_census))
      Census(base, obj);
    const bool fix = REXCVAR_GET(pdz_fix_scripted_smooth), log = Logging();
    if (!fix && !log)
      return;
    if (obj != PlayerOne(base))
    {
      if (fix && REXCVAR_GET(pdz_fix_scripted_smooth_others_Mon30Nov))
        t_nheld = LinearizeOther(base, obj, t_held, 8);
      return;
    }
    if (log)
    {
      t_in = true;
      t_keys.clear();
    }
    if (fix)
      t_nheld = Linearize(base, obj, t_held, 8);
  }

  void KeyAfter(const uint8_t *base, uint32_t sampler, uint32_t frac_at, uint32_t idx_at)
  {
    if (!t_in || t_keys.size() > 600 || !pdz::guestmem::Ok(base, frac_at, 4) || !pdz::guestmem::Ok(base, idx_at, 16))
      return;
    t_keys += fmt::format(" {:08X}:{:.3f}/{},{},{},{}", sampler, LF(base, frac_at), L32(base, idx_at), L32(base, idx_at + 4),
                          L32(base, idx_at + 8), L32(base, idx_at + 12));
  }

  void TimeAfter(uint8_t *base, uint32_t obj)
  {
    const int rooted = t_root_n;
    for (int k = 0; k < t_root_n; ++k)
      base[t_root_held[k] + 167] = 0;
    t_root_n = 0;
    LadderAfter(base);
    if (!Logging() || obj != PlayerOne(base))
      return;
    const uint32_t A = L32(base, obj + 72);
    const uint32_t S = pdz::guestmem::Ok(base, A, 8) ? L32(base, A + 4) : 0;
    const uint32_t smp = pdz::guestmem::Ok(base, S, 44) ? L32(base, S + 40) : 0; // the main sampler (sub_821EB730 sets it)
    std::string r;
    if (pdz::guestmem::Ok(base, smp, 120))
      r = fmt::format(" main smp {:08X} root {:.2f} {:.2f} {:.2f} | +64.. {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f}", smp, LF(base, smp + 96),
                      LF(base, smp + 100), LF(base, smp + 104), LF(base, smp + 64), LF(base, smp + 68), LF(base, smp + 72), LF(base, smp + 76),
                      LF(base, smp + 80), LF(base, smp + 84), LF(base, smp + 88), LF(base, smp + 92));
    ++g_lines;
    REXLOG_INFO("pdz_skel: f {} time after{}: body {:.2f} {:.2f} {:.2f} x-axis {:.3f} {:.3f} {:.3f} z-axis {:.3f} {:.3f} {:.3f}{}", L32(base, kFrames),
                rooted ? " (root linear)" : "", LF(base, obj + 48), LF(base, obj + 52), LF(base, obj + 56), LF(base, obj + 0), LF(base, obj + 4), LF(base, obj + 8),
                LF(base, obj + 32), LF(base, obj + 36), LF(base, obj + 40), r);
  }

  void BonesAfter(uint8_t *base, uint32_t obj)
  {
    const int nheld = t_nheld;
    for (int k = 0; k < t_nheld; ++k)
    {
      uint8_t *p = base + t_held[k] + 164;
      p[0] = 0, p[1] = 0, p[2] = 0, p[3] = 0;
    }
    t_nheld = 0;
    if (!t_in)
      return;
    t_in = false;
    const uint32_t A = L32(base, obj + 72);
    const uint32_t skel = pdz::guestmem::Ok(base, A, 8) ? L32(base, A) : 0;
    const uint32_t S = pdz::guestmem::Ok(base, A, 8) ? L32(base, A + 4) : 0;
    const uint32_t bones = pdz::guestmem::Ok(base, skel, 12) ? L32(base, skel + 8) : 0;
    const uint32_t pose = pdz::guestmem::Ok(base, S, 52) ? L32(base, S + 48) : 0;
    std::string moved;
    if (bones && bones <= kMaxBones && pdz::guestmem::Ok(base, pose, bones * 48))
    {
      std::vector<float> now(bones * 12);
      for (uint32_t k = 0; k < bones * 12; ++k)
        now[k] = LF(base, pose + 4 * k);
      const uint32_t f = L32(base, kFrames);
      if (g_prev_pose.size() == now.size())
      {
        float dq = 0, dt = 0;
        uint32_t n = 0, worst = 0;
        for (uint32_t b = 0; b < bones; ++b)
        {
          float q = 0, t = 0;
          for (int c = 0; c < 4; ++c)
            q = std::max(q, std::fabs(now[b * 12 + c] - g_prev_pose[b * 12 + c]));
          for (int c = 4; c < 7; ++c)
            t = std::max(t, std::fabs(now[b * 12 + c] - g_prev_pose[b * 12 + c]));
          if (q > 1e-5f || t > 1e-3f)
            ++n;
          if (q > dq)
            dq = q, worst = b;
          dt = std::max(dt, t);
        }
        moved = fmt::format("{} of {} bones moved (max quat {:.4f} at bone {}, max trans {:.3f}) since f {}", n, bones, dq, worst,
                            dt, g_prev_frame);
      }
      else
        moved = fmt::format("{} bones (first)", bones);
      // bone 0's translation and a few bones' first quaternion component, to plot
      moved += fmt::format(" | b0 {:.2f} {:.2f} {:.2f} | q1 {:.4f} q5 {:.4f} q10 {:.4f}", now[4], now[5], now[6], bones > 1 ? now[12] : 0.f,
                           bones > 5 ? now[60] : 0.f, bones > 10 ? now[120] : 0.f);
      g_prev_pose.swap(now);
      g_prev_frame = f;
    }
    // the matrix buffers [A + 60 + 4 x g] (g = [82FBE3C0], sub_821EB9C8): bone 0's first floats of the one in use
    std::string pal;
    if (pdz::guestmem::Ok(base, A, 72))
    {
      const uint32_t g = L32(base, 0x82FBE3C0u);
      const uint32_t m = g < 2 ? L32(base, A + 60 + 4 * g) : 0;
      if (pdz::guestmem::Ok(base, m, 64))
        pal = fmt::format(" pal g {} {:08X}: {:.2f} {:.2f} {:.2f} {:.2f} / {:.2f} {:.2f} {:.2f} {:.2f} / {:.2f} {:.2f} {:.2f} {:.2f}", g, m,
                          LF(base, m), LF(base, m + 4), LF(base, m + 8), LF(base, m + 12), LF(base, m + 16), LF(base, m + 20), LF(base, m + 24),
                          LF(base, m + 28), LF(base, m + 48), LF(base, m + 52), LF(base, m + 56), LF(base, m + 60));
    }
    ++g_lines;
    REXLOG_INFO("pdz_skel: f {} bones: {} | smooth {} |{} | keys{} | after:{}", L32(base, kFrames), moved, nheld ? "on" : "off", pal, t_keys,
                Slots(base, obj));
  }
  // The animated camera mode (vtable 82095C38; its update 822127F0 samples the mode's camera clip, sampler = mode +128,
  // through sub_821EA3F0 from 82212820): Rare's mode 0 too (the clips have 60 keys a second: at 120 the view moved on
  // every second frame). While it is the top mode of player 1's camera manager, the call samples in linear mode 1.
  bool ChannelBefore(uint8_t *base, uint32_t sampler, uint32_t ret)
  {
    if (ret != 0x82212824u || !REXCVAR_GET(pdz_fix_scripted_smooth) || !pdz::guestmem::Ok(base, sampler, 220))
      return false;
    const uint32_t mode = sampler - 128;
    const uint32_t ch = PlayerOne(base);
    if (!pdz::guestmem::Ok(base, ch, 0x19A8))
      return false;
    const uint32_t mgr = L32(base, ch + 0x19A4);
    if (!pdz::guestmem::Ok(base, mgr, 0x448))
      return false;
    const uint32_t top = L32(base, mgr + 0x444);
    if (top < mgr + 0x18 || top > mgr + 0x14 + 4 * 64 || L32(base, top - 4) != mode)
      return false;
    const uint32_t clip = L32(base, sampler);
    if (L32(base, sampler + 164) != 0 || !pdz::guestmem::Ok(base, clip, 68))
      return false;
    const float len = LF(base, clip + 28);
    const uint32_t keys = L16(base, clip + 34);
    if (!(len > 0.05f && len < 60.0f) || keys < 2 || keys > 4000 || keys / len < 10.0f || keys / len > 130.0f)
      return false;
    base[sampler + 167] = 1;
    g_cam_smoothed.fetch_add(1, std::memory_order_relaxed);
    return true;
  }

  void ChannelAfter(uint8_t *base, uint32_t sampler, bool smoothed)
  {
    if (smoothed)
      base[sampler + 167] = 0;
  }

  // pdz_skel_log: player 1's camera manager after Rare's update (sub_8220C0D8; counter_op_spectate_Sat21Nov.cpp's hook):
  // the step, the mode stack (+0x14 .. [+0x444]), the top mode's eye (+4) / target (+16), the manager's view eye /
  // target (+948 / +972, from the last view build).
  void OnCamera(PPCContext &ctx, uint8_t *base, uint32_t mgr, double step)
  {
    static int32_t s_turret = 0;
    const int32_t want = REXCVAR_GET(pdz_test_jo_turret);
    if (want != s_turret)
    {
      s_turret = want;
      const uint32_t ch = PlayerOne(base);
      if (want > 0 && pdz::guestmem::Ok(base, ch, 0x19A8) && L32(base, ch + 0x19A4) == mgr)
      {
        // the world's object list (82D6BFD8 + 24: +43212 first node, +43216 end; node +4 object, +12 next)
        struct T
        {
          float d;
          uint32_t o;
        };
        std::vector<T> list;
        const uint32_t world = L32(base, 0x82D6BFD8u + 24);
        const uint32_t end = pdz::guestmem::Ok(base, world, 43220) ? L32(base, world + 43216) : 0;
        uint32_t node = pdz::guestmem::Ok(base, world, 43220) ? L32(base, world + 43212) : 0;
        for (int i = 0; pdz::guestmem::Ok(base, node, 16) && node != end && i < 16384; ++i, node = L32(base, node + 12))
        {
          const uint32_t o = L32(base, node + 4);
          if (!pdz::guestmem::Ok(base, o, 0x5C8) || L32(base, o + 12) != 0x2E)
            continue;
          const uint32_t parent = L32(base, o + 0x5C);
          if (pdz::guestmem::Ok(base, parent, 4) && L32(base, parent) == 0x820CA9E0u)
            continue; // on a vehicle
          const float dx = LF(base, o + 48) - LF(base, ch + 48), dy = LF(base, o + 52) - LF(base, ch + 52), dz = LF(base, o + 56) - LF(base, ch + 56);
          const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
          REXLOG_INFO("pdz_test_jo_turret: turret {:08X} at ({:.0f}, {:.0f}, {:.0f}), {:.1f} m, state {}, usable {}, gunner {:08X}", o,
                      LF(base, o + 48), LF(base, o + 52), LF(base, o + 56), d / 100.0f, L32(base, o + 0x500), L32(base, o + 0x48C) & 1,
                      L32(base, o + 0x5C4));
          if (L32(base, o + 0x500) == 0 && (L32(base, o + 0x48C) & 1))
            list.push_back({d, o});
        }
        std::sort(list.begin(), list.end(), [](const T &a, const T &b) { return a.d < b.d; });
        if (size_t(want) <= list.size())
        {
          const uint32_t t = list[want - 1].o;
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = t;
          frame.ctx.r4.u64 = ch;
          sub_8258FA50(frame.ctx, base);
          REXLOG_INFO("pdz_test_jo_turret: Rare's Use of turret {:08X} ({:.1f} m) for player 1: her parent is now {:08X}", t,
                      list[want - 1].d / 100.0f, L32(base, ch + 0x5C));
        }
        else
          REXLOG_INFO("pdz_test_jo_turret: no free usable stationary turret number {} ({} found)", want, list.size());
      }
    }
    static int32_t s_class = 0;
    if (const int32_t want_class = REXCVAR_GET(pdz_test_jo_list_class); want_class != s_class)
    {
      s_class = want_class;
      const uint32_t ch = PlayerOne(base);
      if (want_class > 0 && pdz::guestmem::Ok(base, ch, 0x19A8) && L32(base, ch + 0x19A4) == mgr)
      {
        const uint32_t world = L32(base, 0x82D6BFD8u + 24);
        const uint32_t end = pdz::guestmem::Ok(base, world, 43220) ? L32(base, world + 43216) : 0;
        uint32_t node = pdz::guestmem::Ok(base, world, 43220) ? L32(base, world + 43212) : 0;
        int listed = 0;
        for (int i = 0; pdz::guestmem::Ok(base, node, 16) && node != end && i < 16384; ++i, node = L32(base, node + 12))
        {
          const uint32_t o = L32(base, node + 4);
          if (!pdz::guestmem::Ok(base, o, 64) || L32(base, o + 12) != uint32_t(want_class) || listed >= 100)
            continue;
          ++listed;
          const float dx = LF(base, o + 48) - LF(base, ch + 48), dy = LF(base, o + 52) - LF(base, ch + 52), dz = LF(base, o + 56) - LF(base, ch + 56);
          REXLOG_INFO("pdz_test_jo_list_class: {:08X} class {} vtable {:08X} at ({:.0f}, {:.0f}, {:.0f}), {:.1f} m from player 1",
                      o, want_class, L32(base, o), LF(base, o + 48), LF(base, o + 52), LF(base, o + 56),
                      std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0f);
        }
        REXLOG_INFO("pdz_test_jo_list_class: {} object(s) of class {}; player 1 at ({:.0f}, {:.0f}, {:.0f})", listed, want_class,
                    LF(base, ch + 48), LF(base, ch + 52), LF(base, ch + 56));
      }
    }
    static int32_t s_near = 0, s_use = 0;
    const int32_t near = REXCVAR_GET(pdz_test_jo_list_near), use = REXCVAR_GET(pdz_test_jo_ladder) > 0 ? 32 + REXCVAR_GET(pdz_test_jo_ladder) : 0;
    if (near != s_near || use != s_use)
    {
      const bool do_near = near != s_near && near > 0, do_use = use != s_use && use > 0;
      s_near = near, s_use = use;
      const uint32_t ch = PlayerOne(base);
      if ((do_near || do_use) && pdz::guestmem::Ok(base, ch, 0x19A8) && L32(base, ch + 0x19A4) == mgr)
      {
        const uint32_t world = L32(base, 0x82D6BFD8u + 24);
        const uint32_t end = pdz::guestmem::Ok(base, world, 43220) ? L32(base, world + 43216) : 0;
        uint32_t node = pdz::guestmem::Ok(base, world, 43220) ? L32(base, world + 43212) : 0;
        int listed = 0;
        uint32_t best = 0;
        float best_d = 1e30f;
        for (int i = 0; pdz::guestmem::Ok(base, node, 16) && node != end && i < 16384; ++i, node = L32(base, node + 12))
        {
          const uint32_t o = L32(base, node + 4);
          if (o == ch || !pdz::guestmem::Ok(base, o, 64))
            continue;
          const float dx = LF(base, o + 48) - LF(base, ch + 48), dy = LF(base, o + 52) - LF(base, ch + 52), dz = LF(base, o + 56) - LF(base, ch + 56);
          const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
          if (do_use && L32(base, o + 12) == 32 && L32(base, o) == 0x820C66B8u && d < best_d)
            best = o, best_d = d;
          if (do_near && d <= near * 100.0f && listed < 200)
          {
            ++listed;
            const uint32_t vt = L32(base, o);
            REXLOG_INFO("pdz_test_jo_list_near: {:08X} class {} vtable {:08X} (+0x94 {:08X}) at ({:.0f}, {:.0f}, {:.0f}), {:.2f} m, parent {:08X}", o,
                        L32(base, o + 12), vt, pdz::guestmem::Ok(base, vt, 0x98) ? L32(base, vt + 0x94) : 0u, LF(base, o + 48), LF(base, o + 52), LF(base, o + 56), d / 100.0f, L32(base, o + 0x5C));
          }
        }
        if (do_use)
        {
          if (best)
          {
            rex::CallFrame frame(ctx);
            frame.ctx.r3.u64 = best;
            frame.ctx.r4.u64 = ch;
            sub_8259A3F8(frame.ctx, base);
          }
          const uint32_t mv = pdz::mountlog::MoverOf(ch);
          REXLOG_INFO("pdz_test_jo_ladder: Rare's Use 8259A3F8 of {:08X} ({:.1f} m) for player 1{}; mover ladder {:08X} / {:08X} mode {}", best,
                      best_d / 100.0f, best ? "" : ": NO class 32 object", pdz::guestmem::Ok(base, mv, 0x260) ? L32(base, mv + 408) : 0u,
                      pdz::guestmem::Ok(base, mv, 0x260) ? L32(base, mv + 412) : 0u, pdz::guestmem::Ok(base, mv, 0x260) ? base[mv + 605] : 0);
        }
        if (do_near)
        {
          const uint32_t mv = pdz::mountlog::MoverOf(ch);
          REXLOG_INFO("pdz_test_jo_list_near: {} object(s) within {} m of player 1 at ({:.0f}, {:.0f}, {:.0f}); mover {:08X}{}", listed, near,
                      LF(base, ch + 48), LF(base, ch + 52), LF(base, ch + 56), mv,
                      pdz::guestmem::Ok(base, mv, 0x260) ? fmt::format(" ladder {:08X} / {:08X} mode {}", L32(base, mv + 408), L32(base, mv + 412),
                                                                       base[mv + 605])
                                                         : std::string());
        }
      }
    }
    if (LadderLog())
    {
      const uint32_t p1 = PlayerOne(base);
      if (pdz::guestmem::Ok(base, p1, 0x19A8) && L32(base, p1 + 0x19A4) == mgr && OnLadder(base, p1))
      {
        const uint32_t f = L32(base, kFrames);
        const float e[3] = {LF(base, mgr + 948), LF(base, mgr + 952), LF(base, mgr + 956)};
        const float g[3] = {LF(base, mgr + 972), LF(base, mgr + 976), LF(base, mgr + 980)};
        const bool prev = g_ladder_cam_frame + 1 == f;
        const float de = prev ? std::sqrt((e[0] - g_ladder_eye[0]) * (e[0] - g_ladder_eye[0]) + (e[1] - g_ladder_eye[1]) * (e[1] - g_ladder_eye[1]) +
                                          (e[2] - g_ladder_eye[2]) * (e[2] - g_ladder_eye[2]))
                              : -1.0f;
        const float dg = prev ? std::sqrt((g[0] - g_ladder_target[0]) * (g[0] - g_ladder_target[0]) +
                                          (g[1] - g_ladder_target[1]) * (g[1] - g_ladder_target[1]) +
                                          (g[2] - g_ladder_target[2]) * (g[2] - g_ladder_target[2]))
                              : -1.0f;
        ++g_ladder_lines;
        REXLOG_INFO("pdz_ladder: f {} camera step {:.5f}: the ladder camera {} (eye moved {:.2f} cm, target {:.2f} cm) eye {:.2f} {:.2f} {:.2f} "
                    "target {:.2f} {:.2f} {:.2f}; even steps {}",
                    f, step, !prev ? "(first frame)" : de > 0.01f || dg > 0.01f ? "MOVED" : "STILL", de, dg, e[0], e[1], e[2], g[0], g[1], g[2],
                    REXCVAR_GET(pdz_fix_ladder_camera_smooth) ? "on" : "off");
        std::memcpy(g_ladder_eye, e, sizeof e);
        std::memcpy(g_ladder_target, g, sizeof g);
        g_ladder_cam_frame = f;
      }
    }
    if (!Logging())
      return;
    const uint32_t ch = PlayerOne(base);
    if (!pdz::guestmem::Ok(base, ch, 0x19A8) || L32(base, ch + 0x19A4) != mgr || !pdz::guestmem::Ok(base, mgr, 0x448))
      return;
    const uint32_t top = L32(base, mgr + 0x444);
    std::string st;
    uint32_t last = 0;
    for (uint32_t a = mgr + 0x14; a < top && a < mgr + 0x14 + 4 * 16; a += 4)
    {
      last = L32(base, a);
      st += fmt::format(" {:08X}", pdz::guestmem::Ok(base, last, 4) ? L32(base, last) : 0u);
    }
    std::string tm;
    if (pdz::guestmem::Ok(base, last, 400) && L32(base, last) == 0x82095C38u)
    {
      const uint32_t smp = last + 128, clip = L32(base, smp);
      if (pdz::guestmem::Ok(base, clip, 68))
        tm += fmt::format(" anim cam t {:.4f} interp {} keys {} len {:.3f} kstep {:.2f} smoothed {}", LF(base, smp + 148), L32(base, smp + 164),
                          L16(base, clip + 34), LF(base, clip + 28), LF(base, clip + 64), g_cam_smoothed.load(std::memory_order_relaxed));
      else
        tm += fmt::format(" anim cam clip {:08X} interp {} t {:.4f}", clip, L32(base, smp + 164), LF(base, smp + 148));
    }
    if (pdz::guestmem::Ok(base, last, 32))
      tm += fmt::format(" top eye {:.2f} {:.2f} {:.2f} target {:.2f} {:.2f} {:.2f}", LF(base, last + 4), LF(base, last + 8), LF(base, last + 12),
                       LF(base, last + 16), LF(base, last + 20), LF(base, last + 24));
    ++g_lines;
    REXLOG_INFO("pdz_skel: f {} camera step {:.5f} modes{}{} | view eye {:.2f} {:.2f} {:.2f} target {:.2f} {:.2f} {:.2f}", L32(base, kFrames), step, st,
                tm, LF(base, mgr + 948), LF(base, mgr + 952), LF(base, mgr + 956), LF(base, mgr + 972), LF(base, mgr + 976), LF(base, mgr + 980));
  }
} // namespace pdz::skel
