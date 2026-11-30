// The camera's roll, logged every frame (Sun 29 Nov 2026; diagnostics, off by default).
//
// A report: after a mission restart on Nightclub the view was rolled to one side and stayed rolled after another
// restart. Nothing in the log said how the camera stood, so this line does: one per frame (per guest Swap) with the
// roll of the view the game's active camera control builds.
//
// The active camera control is at [82D69048] (cutscene_smooth.cpp: the camera render 8220D988 reads it). Its view
// routine 8220C3F8 writes the top layer's eye / target / up into +948 / +972 / +984 and the camera matrix into +1024.
// The roll is the angle between that up vector and the world's up (+y), both taken at right angles to the view
// direction: 0 for a level camera, + for a view tipped to the right. The control's layer stack (+20 .. [+1092]) is
// logged with it: its depth and each layer's class, since a layer left on the stack would explain a lasting roll.
//
// Those readings stay at 0 in Rare's death camera, which is plainly rolled on screen: the roll is put on after the
// control's matrix. So the line also carries the "view roll": the roll of the world-to-view matrix the frame's light
// pre-pass is drawn with (826043E0's r7), which is the picture's own. That is the one to judge by.
//
// pdz_test_kill_jo_Sun29Nov: a testing tool for the same job (the "die, then restart" case).
#include <algorithm>
#include <atomic>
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

#include "guest_readable_Sat21Nov.h"

REX_EXTERN(sub_825AD148); // move a character (character, &position, 0)
REX_EXTERN(sub_825AD3B0); // a human's look angles (character, f1 pitch, f2 yaw; radians)

REXCVAR_DEFINE_BOOL(pdz_camera_roll_log_Sun29Nov, false, "Debug",
                    "Camera roll log (Sun 29 Nov): one 'pdz_camera_roll:' line per frame with the roll of the game's "
                    "active camera (degrees; 0 = level), its up vector, the camera control's layer stack and whether a "
                    "cutscene plays. For input-script tests of the rolled view after a mission restart")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_camera_roll_watch_Sun29Nov, true, "Debug",
                    "Camera roll watch (Sun 29 Nov, on): when the picture is rolled by more than 2 degrees for half a "
                    "second in gameplay (no cutscene, the gameplay camera alone), one 'pdz_camera_roll: ROLLED' line "
                    "with the camera control's state (its shake and kick, its layers, Jo's look), repeated every 10 s "
                    "while it lasts, and one line when the view is level again. Also one line whenever the control's "
                    "rotation kick starts. Reads a few values a frame; writes nothing while the view is level")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fix_camera_kick_reset_Sun29Nov, true, "Gameplay",
                    "Camera fix (Sun 29 Nov): at every level start and mission restart, Rare's camera shake and its "
                    "rotation kick (a turn with roll that a hit or a blast puts on the view for a moment) are ended, so "
                    "nothing of them carries over from the attempt before (a report of a view left rolled after a "
                    "restart). They are ended the way they end by themselves: their time left is set to 0 and Rare's "
                    "own update clears them. Off = as in 1.0.3")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_kill_jo_Sun29Nov, 0, "Testing",
                     "TESTING TOOL: each new value above 0 gets player 1 killed by Rare's own hit and death path: for "
                     "up to 30 s her health is held at almost nothing and every 2 s she is put 3 m in front of the "
                     "nearest live hostile guard, facing him. For scripted 'die, then restart' runs (needs "
                     "pdz_test_god_mode off)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kActiveCamera = 0x82D69048;
  constexpr uint32_t kCtrlLayers = 20, kCtrlLayersEnd = 1092;
  constexpr uint32_t kCtrlEye = 948, kCtrlTarget = 972, kCtrlUp = 984, kCtrlMatrix = 1024;
  constexpr uint32_t kClockCutscene = 0x82D6BFD8 + 68, kCsState = 12, kCsPlaying = 3;
  constexpr uint32_t kPlayerOne = 0x82E3C3E4;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = L32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }

  struct V3
  {
    float x, y, z;
  };
  V3 Load(const uint8_t *base, uint32_t a) { return {LF(base, a), LF(base, a + 4), LF(base, a + 8)}; }
  float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
  V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
  V3 Scale(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
  V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
  bool Unit(V3 &a)
  {
    const float l = std::sqrt(Dot(a, a));
    if (!(l > 1e-6f) || !std::isfinite(l))
    {
      return false;
    }
    a = Scale(a, 1.0f / l);
    return true;
  }

  uint64_t g_frame = 0;
  // The camera matrix the frame's view was rendered with (the shadow setup's argument, sun_shadows.cpp), copied when
  // the setup ran this frame.
  float g_render[16] = {};
  bool g_render_have = false;
  // The world-to-view matrix of the frame's light pre-pass (lab_dark_patches.cpp's hook on 826043E0, the render
  // thread): (m[1], m[5], m[9]) is the world's up axis in view space, so the picture's roll is atan2(m[1], m[5]).
  std::atomic<float> g_view_m1{0.0f}, g_view_m5{1.0f}, g_view_m9{0.0f};
  std::atomic<uint32_t> g_view_count{0};
  uint32_t g_view_seen = 0;
  // the watch
  uint32_t g_watch_seen = 0;   // the light pass count the watch last read
  int g_watch_rolled = 0;      // frames in a row with the picture rolled in gameplay
  bool g_watch_on = false;     // a ROLLED line is out
  uint64_t g_watch_line_at = 0;
  uint8_t g_kick_was = 0;
  int g_kick_lines = 0;
  constexpr uint32_t kShakeOn = 0x46C, kShakeAmp = 0x45C, kShakeLeft = 0x460, kShakeLen = 0x464;
  constexpr uint32_t kKick = 0x474, kKickLeft = 0x480, kKickLen = 0x484, kKickOn = 0x488, kDrop = 0x520;

  std::string ControlState(const uint8_t *base, uint32_t ctrl)
  {
    std::string layers;
    const uint32_t first = ctrl + kCtrlLayers, end = L32(base, ctrl + kCtrlLayersEnd);
    if (end >= first && end <= first + 4 * 64 && ((end - first) & 3) == 0)
    {
      for (uint32_t a = first; a < end && a < first + 32; a += 4)
      {
        const uint32_t layer = L32(base, a);
        layers += fmt::format(" {:08X}:{:08X}", layer, Ok(base, layer, 4) ? L32(base, layer) : 0);
      }
    }
    const V3 eye = Load(base, ctrl + kCtrlEye), target = Load(base, ctrl + kCtrlTarget), up = Load(base, ctrl + kCtrlUp);
    const uint32_t jo = L32(base, kPlayerOne);
    return fmt::format("control {:08X}: shake on {} (amplitude {:.2f}, left {:.3f} of {:.3f} s) | kick on {} (angles {:.4f} {:.4f} {:.4f} rad, "
                       "left {:.3f} of {:.3f} s) | height drop {:.1f} | eye ({:.0f} {:.0f} {:.0f}) target ({:.0f} {:.0f} {:.0f}) up "
                       "({:.3f} {:.3f} {:.3f}) | layers{} | Jo {:08X} look yaw {:.1f} / {:.1f}",
                       ctrl, base[ctrl + kShakeOn], LF(base, ctrl + kShakeAmp), LF(base, ctrl + kShakeLeft), LF(base, ctrl + kShakeLen),
                       base[ctrl + kKickOn], LF(base, ctrl + kKick), LF(base, ctrl + kKick + 4), LF(base, ctrl + kKick + 8),
                       LF(base, ctrl + kKickLeft), LF(base, ctrl + kKickLen), LF(base, ctrl + kDrop), eye.x, eye.y, eye.z, target.x,
                       target.y, target.z, up.x, up.y, up.z, layers, jo, Ok(base, jo, 0x1680) ? LF(base, jo + 0x1670) : 0.0f,
                       Ok(base, jo, 0x1680) ? LF(base, jo + 0x1674) : 0.0f);
  }

  // pdz_fix_camera_kick_reset_Sun29Nov: armed at a level start; ended on the control active then, and again on the
  // gameplay camera's control the first time it is active (after the intro cutscene).
  bool g_kick_reset_armed = false;
  uint64_t g_kick_reset_lines = 0;
  void SF(uint8_t *base, uint32_t a, float f); // (defined with the kill tool, below)
  // True: something was on and has been ended.
  bool EndKickAndShake(uint8_t *base, uint32_t ctrl, const char *when)
  {
    if (!Ok(base, ctrl, kCtrlLayersEnd + 4))
    {
      return false;
    }
    const bool kick = base[ctrl + kKickOn] != 0, shake = base[ctrl + kShakeOn] != 0;
    const std::string state = (kick || shake) ? ControlState(base, ctrl) : std::string();
    if (kick)
    {
      SF(base, ctrl + kKickLeft, 0.0f); // Rare's update (8220DCB8) sees no time left and clears the kick (8220DD70)
    }
    if (shake)
    {
      SF(base, ctrl + kShakeLeft, 0.0f); // Rare's update (8220DEA8) sees no time left and ends the shake (8220E05C)
    }
    if ((kick || shake || g_kick_reset_lines < 4) && ++g_kick_reset_lines <= 200)
    {
      REXLOG_INFO("pdz_camera_kick_reset: {}: control {:08X}: rotation kick {}, shake {}{}{} (pdz_fix_camera_kick_reset_Sun29Nov)", when, ctrl,
                  kick ? "WAS ON: ended" : "off", shake ? "WAS ON: ended" : "off", state.empty() ? "" : " | before: ", state);
    }
    return kick || shake;
  }

  // The watch's frame (every guest Swap, game thread).
  void Watch(const uint8_t *base)
  {
    const uint32_t ctrl = L32(base, kActiveCamera);
    if (!Ok(base, ctrl, kCtrlLayersEnd + 4))
    {
      g_watch_rolled = 0;
      return;
    }
    const uint8_t kick = base[ctrl + kKickOn];
    if (kick && !g_kick_was && ++g_kick_lines <= 200)
    {
      REXLOG_INFO("pdz_camera_roll: the camera control's rotation kick starts (frame {}): {}", g_frame, ControlState(base, ctrl));
    }
    g_kick_was = kick;
    const uint32_t count = g_view_count.load(std::memory_order_relaxed);
    if (count == g_watch_seen)
    {
      return; // no light pass since the last frame (a menu, a loading screen)
    }
    g_watch_seen = count;
    const float m1 = g_view_m1.load(std::memory_order_relaxed), m5 = g_view_m5.load(std::memory_order_relaxed);
    const float roll = std::atan2(m1, m5) * 57.29578f;
    const uint32_t player = L32(base, kClockCutscene);
    const bool cutscene = Ok(base, player, 16) && L32(base, player + kCsState) == kCsPlaying;
    const uint32_t first = ctrl + kCtrlLayers, end = L32(base, ctrl + kCtrlLayersEnd);
    const bool gameplay = !cutscene && end == first + 4;
    if (gameplay && std::isfinite(roll) && std::fabs(roll) > 2.0f)
    {
      ++g_watch_rolled;
    }
    else
    {
      if (g_watch_on && gameplay)
      {
        REXLOG_INFO("pdz_camera_roll: level again (frame {}; roll {:+.2f}): {}", g_frame, roll, ControlState(base, ctrl));
      }
      if (gameplay || g_watch_rolled == 0)
      {
        g_watch_on = false;
      }
      g_watch_rolled = 0;
      return;
    }
    if (g_watch_rolled >= 60 && (!g_watch_on || g_frame - g_watch_line_at >= 1200))
    {
      g_watch_on = true;
      g_watch_line_at = g_frame;
      REXLOG_WARN("pdz_camera_roll: ROLLED: the picture is rolled {:+.1f} degrees in gameplay (frame {}, {} frames in a row; world up in the "
                  "view ({:.3f} {:.3f} {:.3f})): {}",
                  roll, g_frame, g_watch_rolled, m1, m5, g_view_m9.load(std::memory_order_relaxed), ControlState(base, ctrl));
    }
  }
  int32_t g_kill_seen = 0;
  float g_kill_until = -1e9f, g_kill_place_at = -1e9f;
  uint32_t g_scratch = 0;
  constexpr uint32_t kAiClock = 0x82E2F334, kWorld = 0x82D6BFD8 + 24, kWorldFirst = 43212, kWorldEnd = 43216;
  constexpr uint32_t kGuardVtable = 0x820C45A0, kHumanVtable = 0x820C7DE0;
  constexpr uint32_t kPosition = 48, kHealth = 120, kTeam = 128, kEnemies = 132, kViewYaw = 0x1670, kHidden = 6272;
  constexpr uint32_t kParticipantOf = 6560, kPartHealth = 980; // a human's participant and her health in it

  void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    v = _byteswap_ulong(v);
    std::memcpy(base + a, &v, 4);
  }
  void SF(uint8_t *base, uint32_t a, float f)
  {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    S32(base, a, v);
  }
  uint32_t Half(const uint8_t *base, uint32_t a) { return uint32_t(base[a]) << 8 | base[a + 1]; }

  // The kill tool's frame: her health held at 0.5 (as the Counter-Op test tool does: the next real hit ends the
  // life) and, every 2 s, a place 3 m in front of the nearest live hostile guard.
  void KillTick(PPCContext &ctx, uint8_t *base)
  {
    const float now = LF(base, kAiClock);
    if (now > g_kill_until || now + 5.0f < g_kill_place_at)
    {
      return;
    }
    const uint32_t jo = L32(base, kPlayerOne);
    const uint32_t part = Ok(base, jo, kParticipantOf + 4) && L32(base, jo) == kHumanVtable ? L32(base, jo + kParticipantOf) : 0;
    if (!Ok(base, part, kPartHealth + 4))
    {
      return;
    }
    const float health = LF(base, part + kPartHealth);
    if (!(health > 0.0f))
    {
      REXLOG_INFO("pdz_test: kill jo: player 1's health is {:.2f}: she is dead", health);
      g_kill_until = -1e9f;
      return;
    }
    if (health > 0.5f)
    {
      SF(base, part + kPartHealth, 0.5f);
    }
    if (now - g_kill_place_at < 2.0f)
    {
      return;
    }
    g_kill_place_at = now;
    if (!g_scratch)
    {
      g_scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
    }
    const uint32_t world = L32(base, kWorld);
    if (!g_scratch || !Ok(base, world + kWorldFirst, 8))
    {
      return;
    }
    const uint32_t jo_team = Half(base, jo + kTeam);
    const V3 at = Load(base, jo + kPosition);
    uint32_t best = 0;
    float best_d = 1e30f;
    const uint32_t end = L32(base, world + kWorldEnd);
    uint32_t node = L32(base, world + kWorldFirst);
    for (int i = 0; node != end && Ok(base, node, 16) && i < 16384; ++i, node = L32(base, node + 12))
    {
      const uint32_t o = L32(base, node + 4);
      if (!Ok(base, o, kHidden + 4) || L32(base, o) != kGuardVtable || (L32(base, o + kHidden) & 0x10) || !(LF(base, o + kHealth) > 0.0f) ||
          (L32(base, o + 0x44) & 8) || (Half(base, o + kTeam) & 4) || !(Half(base, o + kEnemies) & jo_team))
      {
        continue;
      }
      const V3 d = Sub(Load(base, o + kPosition), at);
      if (Dot(d, d) < best_d)
      {
        best_d = Dot(d, d);
        best = o;
      }
    }
    if (!best)
    {
      REXLOG_INFO("pdz_test: kill jo: no live hostile guard in the world");
      return;
    }
    const float yaw = LF(base, best + kViewYaw) * 0.0174532925f;
    const V3 g = Load(base, best + kPosition);
    SF(base, g_scratch, g.x + 300.0f * std::sin(yaw));
    SF(base, g_scratch + 4, g.y);
    SF(base, g_scratch + 8, g.z + 300.0f * std::cos(yaw));
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.r4.u64 = g_scratch;
      frame.ctx.r5.u64 = 0;
      sub_825AD148(frame.ctx, base);
    }
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.f1.f64 = 0.0;
      frame.ctx.f2.f64 = double(std::atan2(-std::sin(yaw), -std::cos(yaw)));
      sub_825AD3B0(frame.ctx, base);
    }
    REXLOG_INFO("pdz_test: kill jo: player 1 (health {:.2f}) put 3 m in front of the hostile guard {:08X} at ({:.0f} {:.0f} {:.0f})", health,
                best, g.x, g.y, g.z);
  }

  // The roll of a view looking along `f` with the up vector `u`, in degrees; false when it can't be told (a view
  // straight up or down, or bad numbers).
  bool Roll(V3 f, V3 u, float &degrees)
  {
    if (!Unit(f))
    {
      return false;
    }
    V3 r0 = Cross({0.0f, 1.0f, 0.0f}, f); // the level right of this view
    if (!Unit(r0))
    {
      return false;
    }
    const V3 u0 = Cross(f, r0); // the level up of this view
    V3 up = Sub(u, Scale(f, Dot(u, f)));
    if (!Unit(up))
    {
      return false;
    }
    degrees = std::atan2(Dot(up, r0), Dot(up, u0)) * 57.29578f;
    return std::isfinite(degrees);
  }
} // namespace

// lab_dark_patches.cpp, the light pre-pass's sun / ambient pass (render thread): its world-to-view matrix.
void PdzCameraRollOnViewMatrix(const uint8_t *base, uint32_t matrix)
{
  if ((!REXCVAR_GET(pdz_camera_roll_log_Sun29Nov) && !REXCVAR_GET(pdz_camera_roll_watch_Sun29Nov)) || !Ok(base, matrix, 48))
  {
    return;
  }
  g_view_m1.store(LF(base, matrix + 4), std::memory_order_relaxed);
  g_view_m5.store(LF(base, matrix + 20), std::memory_order_relaxed);
  g_view_m9.store(LF(base, matrix + 36), std::memory_order_relaxed);
  g_view_count.fetch_add(1, std::memory_order_relaxed);
}

// sun_shadows.cpp PdzShadowCasterBox (the shadow setup, game thread, in the frame's render): the camera matrix the
// frame's view is rendered with. One cvar read while the log is off.
void PdzCameraRollOnShadowCamera(uint32_t matrix)
{
  if (!REXCVAR_GET(pdz_camera_roll_log_Sun29Nov))
  {
    return;
  }
  const uint8_t *base = rex::Runtime::instance()->virtual_membase();
  if (!Ok(base, matrix, 64))
  {
    return;
  }
  for (uint32_t i = 0; i < 16; ++i)
  {
    g_render[i] = LF(base, matrix + 4 * i);
  }
  g_render_have = true;
}

// music_restore.cpp, Rare's level music setup (once at every level start, a mission restart included).
void PdzCameraKickResetLevelStart(PPCContext &ctx, uint8_t *base)
{
  (void)ctx;
  if (!REXCVAR_GET(pdz_fix_camera_kick_reset_Sun29Nov))
  {
    return;
  }
  g_kick_reset_armed = true;
  EndKickAndShake(base, L32(base, kActiveCamera), "level start");
}

// shadow_hooks.cpp, every guest Swap (game thread), after the guest's own Swap returned.
void PdzCameraRollOnSwap(PPCContext &ctx, uint8_t *base)
{
  ++g_frame;
  const int32_t kill = REXCVAR_GET(pdz_test_kill_jo_Sun29Nov);
  if (kill != g_kill_seen)
  {
    g_kill_seen = kill;
    if (kill > 0)
    {
      g_kill_until = LF(base, kAiClock) + 30.0f;
      g_kill_place_at = -1e9f;
      REXLOG_INFO("pdz_test: kill jo (pdz_test_kill_jo_Sun29Nov {}): her health is held at 0.5 and she is put in front of hostile guards "
                  "for up to 30 s",
                  kill);
    }
  }
  if (kill > 0)
  {
    KillTick(ctx, base);
  }
  if (g_kick_reset_armed)
  {
    // The first frame the gameplay camera's control is active (its only layer the gameplay layer, no cutscene).
    const uint32_t ctrl = L32(base, kActiveCamera);
    const uint32_t player = L32(base, kClockCutscene);
    const bool cutscene = Ok(base, player, 16) && L32(base, player + kCsState) == kCsPlaying;
    if (!REXCVAR_GET(pdz_fix_camera_kick_reset_Sun29Nov))
    {
      g_kick_reset_armed = false;
    }
    else if (!cutscene && Ok(base, ctrl, kCtrlLayersEnd + 4) && L32(base, ctrl + kCtrlLayersEnd) == ctrl + kCtrlLayers + 4 &&
             Ok(base, L32(base, ctrl + kCtrlLayers), 4) && L32(base, L32(base, ctrl + kCtrlLayers)) == 0x82095EF0u)
    {
      g_kick_reset_armed = false;
      EndKickAndShake(base, ctrl, "the gameplay camera's first frame after the level start");
    }
  }
  if (REXCVAR_GET(pdz_camera_roll_watch_Sun29Nov))
  {
    Watch(base);
  }
  if (!REXCVAR_GET(pdz_camera_roll_log_Sun29Nov))
  {
    return;
  }
  const uint32_t ctrl = L32(base, kActiveCamera);
  const uint32_t player = L32(base, kClockCutscene);
  const bool cutscene = Ok(base, player, 16) && L32(base, player + kCsState) == kCsPlaying;
  if (!Ok(base, ctrl, kCtrlLayersEnd + 4))
  {
    REXLOG_INFO("pdz_camera_roll: f {} no camera control ({:08X}); cutscene {}", g_frame, ctrl, cutscene ? 1 : 0);
    return;
  }
  const V3 eye = Load(base, ctrl + kCtrlEye), target = Load(base, ctrl + kCtrlTarget), up = Load(base, ctrl + kCtrlUp);
  float roll = 0.0f;
  const bool told = Roll(Sub(target, eye), up, roll);
  // Two more readings. The control's matrix (+1024) holds the view's axes in its columns (seen in the death camera's
  // frames: m[4] stays 0 while the view pitches), so its roll is asin(m[4]): the height of the view's right axis. The
  // render camera's matrix holds them in its rows (row 3 = the camera's place), so its roll is asin(m[1]).
  const float c4 = LF(base, ctrl + kCtrlMatrix + 16), c0 = LF(base, ctrl + kCtrlMatrix), c8 = LF(base, ctrl + kCtrlMatrix + 32);
  const float m_roll = std::asin(std::clamp(c4, -1.0f, 1.0f)) * 57.29578f;
  const bool m_told = std::isfinite(c4) && std::fabs(c0 * c0 + c4 * c4 + c8 * c8 - 1.0f) < 0.05f;
  const V3 m_right = {c0, c4, c8};
  const V3 m_up = {LF(base, ctrl + kCtrlMatrix + 4), LF(base, ctrl + kCtrlMatrix + 20), LF(base, ctrl + kCtrlMatrix + 36)};
  std::string view = "none";
  const uint32_t view_count = g_view_count.load(std::memory_order_relaxed);
  if (view_count != g_view_seen)
  {
    g_view_seen = view_count;
    const float m1 = g_view_m1.load(std::memory_order_relaxed), m5 = g_view_m5.load(std::memory_order_relaxed);
    view = fmt::format("{:+.2f} (world up in the view ({:.3f} {:.3f} {:.3f}))", std::atan2(m1, m5) * 57.29578f, m1, m5,
                       g_view_m9.load(std::memory_order_relaxed));
  }
  std::string render = "none";
  if (g_render_have)
  {
    render = fmt::format("{:+.2f} (right ({:.3f} {:.3f} {:.3f}) up ({:.3f} {:.3f} {:.3f}) at ({:.0f} {:.0f} {:.0f}); by columns {:+.2f})",
                         std::asin(std::clamp(g_render[1], -1.0f, 1.0f)) * 57.29578f, g_render[0], g_render[1], g_render[2],
                         g_render[4], g_render[5], g_render[6], g_render[12], g_render[13], g_render[14],
                         std::asin(std::clamp(g_render[4], -1.0f, 1.0f)) * 57.29578f);
    g_render_have = false;
  }
  std::string layers;
  const uint32_t first = ctrl + kCtrlLayers, end = L32(base, ctrl + kCtrlLayersEnd);
  int depth = -1;
  if (end >= first && end <= first + 4 * 64 && ((end - first) & 3) == 0)
  {
    depth = int((end - first) / 4);
    for (int i = 0; i < depth && i < 8; ++i)
    {
      const uint32_t layer = L32(base, first + 4 * uint32_t(i));
      layers += fmt::format(" {:08X}:{:08X}", layer, Ok(base, layer, 4) ? L32(base, layer) : 0);
    }
  }
  REXLOG_INFO("pdz_camera_roll: f {} roll {} matrix roll {} | up ({:.3f} {:.3f} {:.3f}) eye ({:.0f} {:.0f} {:.0f}) target ({:.0f} "
              "{:.0f} {:.0f}) | m right ({:.3f} {:.3f} {:.3f}) m up ({:.3f} {:.3f} {:.3f}) | control {:08X} layers {}{} | "
              "cutscene {} | render roll {} | view roll {}",
              g_frame, told ? fmt::format("{:+.2f}", roll) : std::string("?"), m_told ? fmt::format("{:+.2f}", m_roll) : std::string("?"),
              up.x, up.y, up.z, eye.x, eye.y, eye.z, target.x, target.y, target.z, m_right.x, m_right.y, m_right.z, m_up.x, m_up.y,
              m_up.z, ctrl, depth, layers, cutscene ? 1 : 0, render, view);
}
