// pt_r3_toggle_Sun20Dec.cpp - (Sun 20 Dec night, B2) R3 switches path tracing off and on, as the Delete key does.
// The owner: "it could literally just be R3". Rare's input step makes no action of R3 on foot (docs/MOUSE_KEYBOARD.md: "R3 sets no
// action in the input block", single player, default controls; the press log's 'Rare's actions raised ... NONE' for R3 in his
// logs). To stay out of any layout or mode where Rare WOULD use it, the switch happens at R3's RELEASE, and only when:
//   - R3 was pressed alone (no other button, both triggers up) and let go within 0.6 s;
//   - Rare's pressed-actions word (player 1 +0x19A0 -> +0x720 -> word, as the press log reads it) stayed empty for the whole
//     press: if the game made anything of R3 (another layout, a vehicle, a menu with a player), nothing is switched;
//   - path tracing was on at the start (as the Delete key).
// The pad's state is never changed: the game sees R3 exactly as before, at the same moment, so no input waits for this.
#include <chrono>
#include <cstdint>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include "guest_readable_Sat21Nov.h"
#include "render/native/native_pt_Wed02Dec.h"

REXCVAR_DEFINE_BOOL(pdz_pt_r3_toggle_Sun20Dec, true, "Render",
                    "Path tracing (Sun 20 Dec night, B2): R3 (right stick click) on its own switches path tracing off and on, as "
                    "the Delete key does (only when it was on at the start). Switched at R3's release, and only when the game "
                    "made no action of the press; the pad's input is never changed. false = R3 is the game's alone");

namespace pdz::native::pt
{
  namespace
  {
    using Clock = std::chrono::steady_clock;
    constexpr uint32_t kPlayerOne = 0x82E3C3E4; // player 1's character (cover_log_tu3.cpp)
    constexpr uint32_t kInputBlock = 0x19A0;
    constexpr uint16_t kR3 = 0x0080;
    uint32_t Load32(const uint8_t *b, uint32_t a)
    {
      const uint8_t *p = b + a;
      return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }
    // Rare's pressed-actions word of player 1, 0 when there is no player (the menus)
    uint32_t ActionsNow(const uint8_t *b)
    {
      const uint32_t player = Load32(b, kPlayerOne);
      if (!pdz::guestmem::Ok(b, player, kInputBlock + 4))
      {
        return 0;
      }
      const uint32_t input = Load32(b, player + kInputBlock);
      const uint32_t bits = pdz::guestmem::Ok(b, input, 0x724) ? Load32(b, input + 0x720) : 0;
      return pdz::guestmem::Ok(b, bits, 4) ? Load32(b, bits) : 0;
    }
    struct Press
    {
      bool down = false, spoiled = false;
      Clock::time_point t0{};
      uint32_t actions = 0;
    } g_r3;
  } // namespace

  // The game thread: each read of pad 0 (test_harness.cpp's XInputGetState hook, after the material inspector's combo)
  void OnPadR3(uint8_t *base, uint32_t user, uint32_t state)
  {
    if (user != 0 || !REXCVAR_GET(pdz_pt_r3_toggle_Sun20Dec))
    {
      g_r3 = Press{};
      return;
    }
    const uint8_t *p = base + state + 4; // XINPUT_GAMEPAD: wButtons (big-endian), bLeftTrigger, bRightTrigger
    const uint16_t b = uint16_t((uint16_t(p[0]) << 8) | p[1]);
    const bool others = (b & uint16_t(~kR3)) != 0 || p[2] > 30 || p[3] > 30;
    const bool r3 = (b & kR3) != 0;
    Press &r = g_r3;
    if (r3)
    {
      const uint32_t actions = ActionsNow(base);
      if (!r.down)
      {
        r = Press{};
        r.down = true;
        r.t0 = Clock::now();
      }
      r.spoiled = r.spoiled || others || actions != 0;
      r.actions |= actions;
      return;
    }
    if (!r.down)
    {
      return;
    }
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - r.t0).count();
    const uint32_t after = ActionsNow(base); // (the poll of the release: anything the game made of the press shows here too)
    const Press was = r;
    r = Press{};
    if (was.spoiled || after != 0 || ms > 600.0)
    {
      REXLOG_INFO("pdz_pt_r3: R3 held {:.0f} ms: not a path tracing switch ({}; pdz_pt_r3_toggle_Sun20Dec)", ms,
                  ms > 600.0 ? "held longer than 0.6 s" : (was.actions | after) ? fmt::format("the game made actions {:08X} of it", was.actions | after)
                                                                                 : std::string("another button or a trigger with it"));
      return;
    }
    if (!FullAtStart())
    {
      return;
    }
    ToggleFullKey();
    REXLOG_INFO("pdz_pt_r3: R3 (held {:.0f} ms, no game action): path tracing switched, as the Delete key (pdz_pt_r3_toggle_Sun20Dec)", ms);
  }
} // namespace pdz::native::pt
