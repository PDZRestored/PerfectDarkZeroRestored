// The audioscope's target log (Sun 29 Nov 2026).
//
// (The audioscope's mouse wheel, pdz_mouse_scope_wheel_Sun29Nov, was first written here. Its final form, as
// released in 1.0.3.1, is audioscope_wheel_Sun29Nov.cpp: that file holds the one definition since the 1.0.4 merge.)
//
// pdz_audioscope_target_log_Sun29Nov (off): one line whenever the scope's lock state or target changes: who, where,
// how far off the middle of the view, and what Rare's state machine did (DP_SoundAlyser, update 825C1BC0: state
// +0x580, target +0x568, the fire input's flag +0x68E, the lock's timer +0x6A4).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>

#include "guest_readable_Sat21Nov.h"
#include "mouse_look.h"

REXCVAR_DEFINE_BOOL(pdz_audioscope_target_log_Sun29Nov, false, "Debug",
                    "Audioscope target log (Sun 29 Nov): one 'pdz_audioscope:' line whenever the local player's "
                    "audioscope changes its lock state or its target: who it is on, where he is, how far off the "
                    "middle of the view, and what the scope's state machine did")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kScopeOwner = 0x5C, kScopeMode = 1356, kScopeState = 0x580, kScopeTarget = 0x568;
  constexpr uint32_t kScopeFire = 0x68E, kScopeTimer = 0x6A4, kScopeZoom = 0x6A8;
  constexpr uint32_t kActiveCamera = 0x82D69048, kCtrlEye = 948, kCtrlTarget = 972;


  int64_t NowNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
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

  std::string IdOf(const uint8_t *base, uint32_t c)
  {
    const uint32_t data = Ok(base, c, 0x58) ? L32(base, c + 0x54) : 0;
    const uint32_t text = Ok(base, data, 0x38) ? L32(base, data + 0x34) : 0;
    std::string s;
    if (Ok(base, text, 32))
    {
      for (int i = 0; i < 31 && base[text + i] >= 32 && base[text + i] < 127; ++i)
      {
        s += char(base[text + i]);
      }
    }
    return s.empty() ? fmt::format("{:08X}", c) : s;
  }
} // namespace

namespace pdz::scope29
{
  void AfterUpdate(const uint8_t *base, uint32_t scope)
  {
    if (!REXCVAR_GET(pdz_audioscope_target_log_Sun29Nov) || !Ok(base, scope, 0x700))
    {
      return;
    }
    const uint32_t owner = L32(base, scope + kScopeOwner);
    if (!Ok(base, owner, 68) || !(L32(base, owner + 64) & 2)) // (the local player's: Rare's own test)
    {
      return;
    }
    static uint32_t last_state = ~0u, last_target = ~0u, last_mode = ~0u;
    static uint8_t last_fire = 0;
    static uint64_t lines = 0;
    const uint32_t state = L32(base, scope + kScopeState), target = L32(base, scope + kScopeTarget), mode = L32(base, scope + kScopeMode);
    const uint8_t fire = base[scope + kScopeFire];
    const bool let_go_on_nothing = last_fire && !fire && state == 0 && last_state == 0;
    if (state == last_state && target == last_target && mode == last_mode && !let_go_on_nothing)
    {
      last_fire = fire;
      return;
    }
    const char *what = let_go_on_nothing ? "the fire input was let go with NOTHING under the reticle: no lock (Rare's ray from the "
                                           "middle of the view found no character)"
                       : mode != last_mode && mode != 6 ? "the scope is put down"
                       : mode != last_mode             ? "the scope is up"
                       : last_state == 0 && state == 1 ? "the fire input was let go with a character under the reticle: the lock starts"
                       : last_state == 1 && state == 2 ? "the lock's time ran out with him still held: LOCKED, the scan starts"
                       : state == 5                    ? "Rare's state 5: the lock is given up (he left the view, or is out of range)"
                       : state == 0                    ? "back to no lock"
                                                       : "a state change of Rare's";
    std::string who = "nobody";
    if (Ok(base, target, 0x60))
    {
      const float px = LF(base, target + 48), py = LF(base, target + 52), pz = LF(base, target + 56);
      who = fmt::format("{} ({:08X}, class {:08X}) at ({:.0f} {:.0f} {:.0f})", IdOf(base, target), target, L32(base, target), px, py, pz);
      const uint32_t ctrl = L32(base, kActiveCamera);
      if (Ok(base, ctrl, 1000))
      {
        const float ex = LF(base, ctrl + kCtrlEye), ey = LF(base, ctrl + kCtrlEye + 4), ez = LF(base, ctrl + kCtrlEye + 8);
        float fx = LF(base, ctrl + kCtrlTarget) - ex, fy = LF(base, ctrl + kCtrlTarget + 4) - ey, fz = LF(base, ctrl + kCtrlTarget + 8) - ez;
        // his middle: about a metre above his feet
        float tx = px - ex, ty = py + 100.0f - ey, tz = pz - ez;
        const float fl = std::sqrt(fx * fx + fy * fy + fz * fz), tl = std::sqrt(tx * tx + ty * ty + tz * tz);
        if (fl > 1.0f && tl > 1.0f)
        {
          const float c = std::clamp((fx * tx + fy * ty + fz * tz) / (fl * tl), -1.0f, 1.0f);
          who += fmt::format(", {:.1f} m from the camera, his middle {:.1f} degrees off the middle of the view", tl / 100.0f,
                             std::acos(c) * 57.29578f);
        }
      }
    }
    if (++lines <= 2000)
    {
      REXLOG_INFO("pdz_audioscope: {} | state {} -> {}, target {} | scope mode {} (6 = up), zoom {:.2f}, fire input held {}, lock timer "
                  "{:.2f} s",
                  what, int32_t(last_state), state, who, int32_t(mode), LF(base, scope + kScopeZoom), fire, LF(base, scope + kScopeTimer));
    }
    last_state = state;
    last_target = target;
    last_mode = mode;
    last_fire = fire;
  }
} // namespace pdz::scope29
