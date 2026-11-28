// Fri 27 Nov evening: the security camera's and the sentry gun's motor whirr (Rare's STOCK_SEC_CAM_MOTOR_LP), which
// played on the Xbox 360 the whole time a camera sweeps and was silent here. pdz_fix_camera_motor_Fri27Nov (on).
//
// Rare's code (TU3), the same in both:
//   - the security camera's update sub_825BE5D0 (prop vtable 820C9028), f27 = the frame's dt: it loads the head's
//     two angles (prop +964, +960) at the start, turns the head, then (825BEFF4-825BF020) compares how far each angle
//     moved this frame with a fixed amount (the float at 82073FDC): either one more = turning: if no motor sound is
//     kept at prop +1128, the cue is made (sub_82202D20, sub_821FF428 with the camera as its place) and played
//     (sub_822061C8); both no more = still: the kept sound is stopped and freed (sub_822055C0, sub_82205BD0).
//   - the sentry gun (DP_AutoGun) update sub_825320D8 (vtable 820BE9A8), f28 = dt: the same test on its angles
//     (prop +2576, +2572) against the float at 820A8770 (82532F00-82532F2C), the sound kept at prop +2960, the same
//     cue (the string at 820BE97C). So the sentry's whirr IS the camera motor cue; it plays while the gun turns.
// Two things of ours kept it silent:
//   1. The test is per frame against a fixed amount: the amount a head turns in one frame at the Xbox's 30 fps. At
//      120 fps a frame turns a quarter as far, so a sweeping camera counts as still in most frames: the sound is
//      stopped and made again over and over, or never made. Fixed here: the move is measured per Rare frame
//      (this frame's move x (1 / pdz_camera_motor_ref_hz) / dt) before Rare's compare (mid-function hooks before the
//      first fcmpu: camera 825BF014, sentry 82532F20; f13 / f12 = the two moves, f0 = Rare's amount). At 30 fps
//      nothing changes.
//   2. pdz_snd_group_ranges (Fri 20 Nov) gives the "machine hums" 5 m over Rare's 50 m default, and the camera motor
//      was in that group; a camera on a ceiling is usually more than 5 m from the listener, so the sound manager
//      refused it ("asked" rows in the census). With this switch on the motor keeps Rare's own range
//      (restored_voice_Wed18Nov.cpp's range picker asks CameraMotorRareRange()).
// The loudness is Rare's own (nothing here touches it). Stopping when the camera is destroyed is Rare's own
// (sub_825BFCA0 stops the sound at +1128); leaving its range is the sound manager's.
//
// pdz_camera_motor_log_Fri27Nov (log only, off): every 2 s a line per camera / sentry seen: its place, the
// listener's distance, the last move per frame and per Rare frame against Rare's amount, dt, the kept sound and its
// state word (+340), and how many frames it counted as turning / still and the sound changes since the last line.
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/runtime.h>

#include "restored_voice_Wed18Nov.h" // ListenerCm

REXCVAR_DEFINE_BOOL(pdz_fix_camera_motor_Fri27Nov, true, "Gameplay",
                    "The security cameras' and sentry guns' motor whirr (Rare's STOCK_SEC_CAM_MOTOR_LP) plays while "
                    "they turn, as on the Xbox 360: Rare's turning test is measured per Xbox frame (at 120 fps a "
                    "frame turns too little and the sound was stopped at once), and the motor keeps Rare's own range "
                    "instead of our 5 m machine-hum rule. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_camera_motor_ref_hz, 30.0, "Gameplay",
                      "pdz_fix_camera_motor_Fri27Nov: the frame rate Rare's turning amount is for (the Xbox's 30 fps)")
    .range(15.0, 120.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_camera_motor_hold_s, 0.067, "Gameplay",
                      "pdz_fix_camera_motor_Fri27Nov: a head that turned within this many seconds still counts as turning, "
                      "so the whirr carries on through the head's short pauses (at 120 fps some frames show no move; the "
                      "camera also pauses about 0.1 s every 2 s and the sentry several times a second, where Rare's rule "
                      "stopped and restarted the loop); the long stop at a sweep's end still ends it. 0 = Rare's per-frame rule")
    .range(0.0, 0.5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_camera_motor_log_Fri27Nov, false, "Debug",
                    "Log only: every 2 s a line per security camera / sentry gun: listener distance, the head's move "
                    "against Rare's turning amount, the motor sound kept and its state")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kSoundState = 340;

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LoadF(const uint8_t *base, uint32_t a) { return std::bit_cast<float>(Load32(base, a)); }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xC0000000u && (a & 3u) == 0; }

  uint8_t *Base()
  {
    auto *rt = rex::Runtime::instance();
    return rt ? rt->virtual_membase() : nullptr;
  }

  struct Motor
  {
    uint32_t prop = 0;
    bool sentry = false;
    uint32_t turning = 0, still = 0, made = 0, stopped = 0;
    uint32_t last_sound = 0, held = 0;
    int64_t last_turn_ms = 0;
    float move = 0.0f, scaled = 0.0f, amount = 0.0f, dt = 0.0f;
  };
  Motor g_motors[48];
  int64_t g_last_log_ms = 0;

  int64_t NowMs()
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  Motor *Find(uint32_t prop, bool sentry)
  {
    Motor *free_slot = nullptr;
    for (Motor &m : g_motors)
    {
      if (m.prop == prop)
      {
        return &m;
      }
      if (!m.prop && !free_slot)
      {
        free_slot = &m;
      }
    }
    if (!free_slot)
    {
      free_slot = &g_motors[(prop >> 4) % 48]; // (full, e.g. after many levels: reuse one)
    }
    {
      *free_slot = Motor{};
      free_slot->prop = prop;
      free_slot->sentry = sentry;
    }
    return free_slot;
  }

  void LogAll(const uint8_t *base)
  {
    const int64_t now = NowMs();
    if (now - g_last_log_ms < 2000)
    {
      return;
    }
    g_last_log_ms = now;
    for (Motor &m : g_motors)
    {
      if (!m.prop)
      {
        continue;
      }
      if (!Guest(m.prop))
      {
        m.prop = 0;
        continue;
      }
      const float at[3] = {LoadF(base, m.prop + 48), LoadF(base, m.prop + 52), LoadF(base, m.prop + 56)};
      const uint32_t sound = Load32(base, m.prop + (m.sentry ? 2960u : 1128u));
      const int32_t state = Guest(sound) ? int32_t(Load32(base, sound + kSoundState)) : -1;
      REXLOG_INFO("pdz_camera_motor: {} {:08X} at ({:.0f} {:.0f} {:.0f}), listener {:.1f} m: move {:.6f} a frame "
                  "({:.6f} per Rare frame) vs Rare's {:.6f}, dt {:.5f} s; last 2 s: {} frames turning, {} still; "
                  "motor sound {:08X} state {} (made {}, stopped {}; frames held as turning {})",
                  m.sentry ? "sentry" : "camera", m.prop, at[0], at[1], at[2],
                  pdz::snd::ListenerCm(base, at) / 100.0f, m.move, m.scaled, m.amount, m.dt, m.turning, m.still,
                  sound, state, m.made, m.stopped, m.held);
      m.turning = m.still = m.made = m.stopped = m.held = 0;
    }
  }

  // Before Rare's first compare: f13 / f12 = this frame's two moves (absolute), f0 = Rare's amount, dt, the prop.
  void Test(PPCRegister &f13, PPCRegister &f12, double dt, double amount, uint32_t prop, bool sentry)
  {
    const bool fix = REXCVAR_GET(pdz_fix_camera_motor_Fri27Nov);
    const bool log = REXCVAR_GET(pdz_camera_motor_log_Fri27Nov);
    if (!fix && !log)
    {
      return;
    }
    const double move = std::max(f13.f64, f12.f64);
    double scale = 1.0;
    if (dt > 0.0005 && dt < 0.1)
    {
      scale = (1.0 / REXCVAR_GET(pdz_camera_motor_ref_hz)) / dt;
    }
    if (fix && scale > 1.0)
    {
      f13.f64 = double(float(f13.f64 * scale));
      f12.f64 = double(float(f12.f64 * scale));
    }
    Motor *m = Find(prop, sentry);
    bool held = false;
    if (fix && m)
    {
      // a head that turned a moment ago still turns (a 120 fps frame without a move is not a stop)
      const int64_t now_ms = NowMs();
      if (std::max(f13.f64, f12.f64) > amount)
        m->last_turn_ms = now_ms;
      else if (m->last_turn_ms && now_ms - m->last_turn_ms <= int64_t(REXCVAR_GET(pdz_camera_motor_hold_s) * 1000.0))
      {
        f13.f64 = amount * 2.0;
        held = true;
      }
    }
    if (!log || !m)
    {
      return;
    }
    uint8_t *base = Base();
    if (!base)
    {
      return;
    }
    m->move = float(move);
    m->scaled = float(move * scale);
    m->amount = float(amount);
    m->dt = float(dt);
    const bool turning = (fix ? std::max(f13.f64, f12.f64) : move) > amount;
    (turning ? m->turning : m->still)++;
    m->held += held;
    const uint32_t sound = Load32(base, prop + (sentry ? 2960u : 1128u));
    if (sound != m->last_sound)
    {
      (sound ? m->made : m->stopped)++;
      m->last_sound = sound;
    }
    LogAll(base);
  }
} // namespace

namespace pdz::snd
{
  // restored_voice_Wed18Nov.cpp's range picker: the camera motor keeps Rare's own range (not the 5 m group rule).
  bool CameraMotorRareRange() { return REXCVAR_GET(pdz_fix_camera_motor_Fri27Nov); }
} // namespace pdz::snd

// Mid-function hooks (midasm_hooks_tu3.toml), before the first fcmpu of the turning test.
void PdzCameraMotorTest(PPCRegister &f13, PPCRegister &f12, PPCRegister &f0, PPCRegister &f27, PPCRegister &r31)
{
  Test(f13, f12, f27.f64, f0.f64, r31.u32, false);
}
void PdzSentryMotorTest(PPCRegister &f13, PPCRegister &f12, PPCRegister &f0, PPCRegister &f28, PPCRegister &r31)
{
  Test(f13, f12, f28.f64, f0.f64, r31.u32, true);
}
