// Mon 14 Dec (job Part 0): the scripted MOTION test. A testing tool: with pdz_test_motion_Mon14Dec empty (the default)
// nothing here changes the game.
//
// Our tests had only checked frozen frames; the faults of this job (the RCP-90's glass trailing the gun, the sea's
// patches, Jo caught at high frame rates) only show in motion. Turning with the right stick by script moved Jo instead
// (Rare's look has acceleration and the stick's dead zone), so the look is driven directly here:
//
//   pdz_test_motion_Mon14Dec = "yaw=90 pitch=0 secs=1.5 walk=300 stick=1 strafe=0 crouch=0.4,1.2 settle=0.5 tag=turn1"
//
// - yaw0 / pitch0: (optional) the look to start from, degrees (else the look she has).
// - yaw / pitch: degrees a second, from the look she has when the value is set. Each game frame the look is set to
//   start + rate x (real time since the start) through Rare's own setter sub_825AD3B0 (what pdz_test_warp uses), so the
//   turn is the same speed at 30, 60 or 120 fps, and her body follows as Rare's look does. 0 = the look is left alone.
// - walk: cm; the left stick is held forward (stick = 0..1 of full, default 1) until she is that far (on the ground
//   plane) from where she started, or the time ends. strafe: -1..1 of full sideways at the same time (0 = none).
// - crouch: times in seconds from the start (comma list) at which the crouch button (left stick click) is pressed
//   for 0.15 s: crouch toggles there.
// - secs: how long the motion lasts (default 2). settle: seconds of logging after it (default 0.5; look and stick
//   left alone then).
// - tag: a name for the log lines.
// Each new value starts a new motion (an empty value stops the one running).
//
// Logged every game frame of the motion and its settle time:
//   pdz_motion: <tag> n <frame> t <s> dt <ms> pos (x y z) eye (x y z) yaw <deg> pitch <deg> stance <h> roll <t>
//               moved <cm> step <cm> speed <cm/s> stick <lx ly> buttons <hex>
// pos is her position (cm), eye the rendered view's eye, stance Rare's height direction (+0x1684, < 0 crouched), roll
// her roll timer (+0xF14, > 0 rolling), moved the ground distance from the start, step this frame's ground distance.
// pdz::motion::Active() / Frame() let other modules log their own per-frame numbers with the same frame number.
#include "motion_test_Mon14Dec.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>

#include "guest_readable_Sat21Nov.h" // pdz::guestmem::Ok

REX_EXTERN(sub_825AD3B0); // a human's look angles (character, f1 pitch, f2 yaw; radians): pdz_test_warp's setter

REXCVAR_DEFINE_STRING(pdz_test_motion_Mon14Dec, "", "Testing",
                      "TESTING TOOL (Mon 14 Dec): a scripted motion, \"yaw=<deg/s> pitch=<deg/s> secs=<s> walk=<cm> "
                      "stick=<0..1> strafe=<-1..1> crouch=<s,s> settle=<s> tag=<name>\": the look is turned by script "
                      "(Rare's own setter, not the stick), the left stick walks a set distance, crouch is pressed at the "
                      "given times; every game frame is logged (pdz_motion lines). Each new value starts one. Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::motion
{
  namespace
  {
    constexpr uint32_t kPlayerOne = 0x82E3C3E4;
    constexpr uint32_t kViews = 0x82D69048;
    constexpr uint32_t kPosition = 48, kYaw = 0x1670, kPitch = 0x1674, kStance = 0x1684, kRoll = 0xF14;

    struct Spec
    {
      double yaw = 0.0, pitch = 0.0, secs = 2.0, walk = 0.0, stick = 1.0, strafe = 0.0, settle = 0.5;
      double yaw0 = 1e9, pitch0 = 1e9; // (absolute starting look, degrees; 1e9 = the look she has)
      std::vector<double> crouch;
      std::string tag;
    };

    struct State
    {
      std::mutex m;
      std::string applied;
      bool on = false;
      Spec spec;
      std::chrono::steady_clock::time_point t0, last;
      float yaw0 = 0.0f, pitch0 = 0.0f;
      float start[3] = {}, prev[3] = {};
      uint32_t character = 0;
      bool walking = false;
      double moved = 0.0;
      int16_t stick[2] = {};
      uint16_t buttons = 0;
    } g;

    std::atomic<bool> g_active{false};
    std::atomic<uint32_t> g_frame{0};
    char g_tag[64] = {};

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

    bool Parse(const std::string &value, Spec &s)
    {
      std::stringstream ss(value);
      std::string tok;
      bool any = false;
      while (ss >> tok)
      {
        const size_t eq = tok.find('=');
        if (eq == std::string::npos)
        {
          return false;
        }
        const std::string k = tok.substr(0, eq), v = tok.substr(eq + 1);
        try
        {
          if (k == "yaw") s.yaw = std::stod(v);
          else if (k == "pitch") s.pitch = std::stod(v);
          else if (k == "yaw0") s.yaw0 = std::stod(v);
          else if (k == "pitch0") s.pitch0 = std::clamp(std::stod(v), -85.0, 85.0);
          else if (k == "secs") s.secs = std::clamp(std::stod(v), 0.05, 60.0);
          else if (k == "walk") s.walk = std::max(0.0, std::stod(v));
          else if (k == "stick") s.stick = std::clamp(std::stod(v), 0.0, 1.0);
          else if (k == "strafe") s.strafe = std::clamp(std::stod(v), -1.0, 1.0);
          else if (k == "settle") s.settle = std::clamp(std::stod(v), 0.0, 10.0);
          else if (k == "tag") s.tag = v.substr(0, 60);
          else if (k == "crouch")
          {
            std::stringstream cs(v);
            std::string c;
            while (std::getline(cs, c, ','))
            {
              if (!c.empty()) s.crouch.push_back(std::stod(c));
            }
          }
          else
          {
            return false;
          }
        }
        catch (...)
        {
          return false;
        }
        any = true;
      }
      return any;
    }
  } // namespace

  bool Active() { return g_active.load(std::memory_order_relaxed); }
  uint32_t Frame() { return g_frame.load(std::memory_order_relaxed); }
  const char *Tag() { return g_tag; }

  void PadOverride(int16_t sticks[4], uint16_t &buttons)
  {
    if (!g_active.load(std::memory_order_relaxed))
    {
      return;
    }
    std::lock_guard<std::mutex> lock(g.m);
    if (!g.on)
    {
      return;
    }
    if (g.walking)
    {
      sticks[0] = g.stick[0];
      sticks[1] = g.stick[1];
    }
    buttons |= g.buttons;
  }

  namespace
  {
    std::atomic<bool> g_force{false};
    std::atomic<float> g_force_yaw{0.0f}, g_force_pitch{0.0f};
    std::atomic<float> g_last_eye[8];
  } // namespace
  void LastEye(float out[8])
  {
    for (int i = 0; i < 8; ++i) out[i] = g_last_eye[i].load(std::memory_order_relaxed);
  }
  void ForceLook(bool on, float yaw, float pitch)
  {
    g_force_yaw.store(yaw, std::memory_order_relaxed);
    g_force_pitch.store(pitch, std::memory_order_relaxed);
    g_force.store(on, std::memory_order_release);
  }

  void Tick(PPCContext &ctx, uint8_t *base)
  {
    if (g_force.load(std::memory_order_acquire))
    {
      const uint32_t c = pdz::guestmem::Ok(base, kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
      if (pdz::guestmem::Ok(base, c, 0x1D80))
      {
        constexpr double kRad = 3.14159265358979323846 / 180.0;
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = c;
        frame.ctx.f1.f64 = double(g_force_pitch.load(std::memory_order_relaxed)) * kRad;
        frame.ctx.f2.f64 = double(g_force_yaw.load(std::memory_order_relaxed)) * kRad;
        sub_825AD3B0(frame.ctx, base);
        const uint32_t view = pdz::guestmem::Ok(base, kViews, 4) ? Load32(base, kViews) : 0;
        const bool view_ok = pdz::guestmem::Ok(base, view, 960);
        for (int i = 0; i < 3; ++i)
        {
          g_last_eye[i].store(LoadF(base, c + kPosition + 4 * i), std::memory_order_relaxed);
          g_last_eye[3 + i].store(view_ok ? LoadF(base, view + 948 + 4 * i) : 0.0f, std::memory_order_relaxed);
        }
        g_last_eye[6].store(LoadF(base, c + kYaw), std::memory_order_relaxed);
        g_last_eye[7].store(LoadF(base, c + kPitch), std::memory_order_relaxed);
      }
    }
    const std::string value = REXCVAR_GET(pdz_test_motion_Mon14Dec);
    std::unique_lock<std::mutex> lock(g.m);
    if (value != g.applied)
    {
      g.applied = value;
      g.on = false;
      g_active.store(false, std::memory_order_relaxed);
      if (value.empty())
      {
        return;
      }
      Spec s;
      if (!Parse(value, s))
      {
        REXLOG_ERROR("pdz_motion: '{}' not understood (pdz_test_motion_Mon14Dec)", value);
        return;
      }
      const uint32_t c = pdz::guestmem::Ok(base, kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
      if (!pdz::guestmem::Ok(base, c, 0x1D80))
      {
        REXLOG_ERROR("pdz_motion: '{}': no player 1 yet", value);
        return;
      }
      g.spec = s;
      g.character = c;
      g.t0 = g.last = std::chrono::steady_clock::now();
      g.yaw0 = s.yaw0 < 1e8 ? float(s.yaw0) : LoadF(base, c + kYaw);
      g.pitch0 = s.pitch0 < 1e8 ? float(s.pitch0) : LoadF(base, c + kPitch);
      for (int i = 0; i < 3; ++i)
      {
        g.start[i] = g.prev[i] = LoadF(base, c + kPosition + 4 * i);
      }
      g.moved = 0.0;
      g.walking = s.walk > 0.0;
      g.stick[0] = int16_t(std::lround(s.strafe * 32767.0));
      g.stick[1] = int16_t(std::lround(s.stick * 32767.0));
      g.buttons = 0;
      g.on = true;
      std::snprintf(g_tag, sizeof(g_tag), "%s", s.tag.c_str());
      g_frame.store(0, std::memory_order_relaxed);
      g_active.store(true, std::memory_order_relaxed);
      REXLOG_INFO("pdz_motion: {} START '{}': yaw {:.2f} pitch {:.2f} at ({:.1f} {:.1f} {:.1f}); turn {:.1f} / {:.1f} deg/s for {:.2f} s, walk {:.0f} cm "
                  "(stick {:.2f}, strafe {:.2f}), {} crouch press(es), settle {:.2f} s",
                  s.tag, value, g.yaw0, g.pitch0, g.start[0], g.start[1], g.start[2], s.yaw, s.pitch, s.secs, s.walk, s.stick, s.strafe,
                  s.crouch.size(), s.settle);
    }
    if (!g.on)
    {
      return;
    }
    const uint32_t c = pdz::guestmem::Ok(base, kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
    if (c != g.character || !pdz::guestmem::Ok(base, c, 0x1D80))
    {
      g.on = false;
      g_active.store(false, std::memory_order_relaxed);
      REXLOG_INFO("pdz_motion: {} STOPPED: player 1 changed", g.spec.tag);
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    const double t = std::chrono::duration<double>(now - g.t0).count();
    const double dt_ms = std::chrono::duration<double, std::milli>(now - g.last).count();
    g.last = now;
    const Spec &s = g.spec;
    const bool moving = t < s.secs;
    if (!moving && t >= s.secs + s.settle)
    {
      g.on = false;
      g_active.store(false, std::memory_order_relaxed);
      REXLOG_INFO("pdz_motion: {} END after {} frames: moved {:.1f} cm, yaw {:.2f} pitch {:.2f}", s.tag, Frame(), g.moved, LoadF(base, c + kYaw),
                  LoadF(base, c + kPitch));
      return;
    }
    const uint32_t n = g_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    // the look: start + rate x time (Rare's setter; radians, f1 pitch, f2 yaw)
    if ((moving && (s.yaw != 0.0 || s.pitch != 0.0)) || (n <= 2 && (s.yaw0 < 1e8 || s.pitch0 < 1e8)))
    {
      constexpr double kRad = 3.14159265358979323846 / 180.0;
      const double tt = moving ? t : s.secs;
      const double yaw = double(g.yaw0) + s.yaw * tt;
      const double pitch = std::clamp(double(g.pitch0) + s.pitch * tt, -85.0, 85.0);
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = c;
      frame.ctx.f1.f64 = pitch * kRad;
      frame.ctx.f2.f64 = yaw * kRad;
      sub_825AD3B0(frame.ctx, base);
    }
    float pos[3];
    for (int i = 0; i < 3; ++i)
    {
      pos[i] = LoadF(base, c + kPosition + 4 * i);
    }
    const double step = std::hypot(double(pos[0] - g.prev[0]), double(pos[2] - g.prev[2]));
    g.moved = std::hypot(double(pos[0] - g.start[0]), double(pos[2] - g.start[2]));
    std::memcpy(g.prev, pos, sizeof(pos));
    g.walking = moving && s.walk > 0.0 && g.moved < s.walk;
    g.buttons = 0;
    for (const double tc : s.crouch)
    {
      if (t >= tc && t < tc + 0.15)
      {
        g.buttons |= 0x0040; // the left stick's click: crouch
      }
    }
    const uint32_t view = pdz::guestmem::Ok(base, kViews, 4) ? Load32(base, kViews) : 0;
    const bool view_ok = pdz::guestmem::Ok(base, view, 960);
    REXLOG_INFO("pdz_motion: {} n {} t {:.4f} dt {:.2f} pos ({:.2f} {:.2f} {:.2f}) eye ({:.2f} {:.2f} {:.2f}) yaw {:.3f} pitch {:.3f} stance {:.2f} roll {:.3f} "
                "moved {:.1f} step {:.2f} speed {:.0f} stick {} {} buttons {:04X}",
                s.tag, n, t, dt_ms, pos[0], pos[1], pos[2], view_ok ? LoadF(base, view + 948) : 0.0f, view_ok ? LoadF(base, view + 952) : 0.0f,
                view_ok ? LoadF(base, view + 956) : 0.0f, LoadF(base, c + kYaw), LoadF(base, c + kPitch), LoadF(base, c + kStance),
                LoadF(base, c + kRoll), g.moved, step, dt_ms > 0.0 ? step / (dt_ms / 1000.0) : 0.0, g.walking ? g.stick[0] : 0,
                g.walking ? g.stick[1] : 0, g.buttons);
  }
} // namespace pdz::motion
