// (Wed 16 Dec, D6; the owner: "controls sometimes unresponsive when going into cover or crouching, the press does not take")
// LOG ONLY, pdz_press_log_Wed16Dec: every press of A and of the left stick (crouch) as the game's own pad poll got it, and
// what came of it within half a second:
//   pdz_press: #7 A, not in cover: TAKEN after 17 ms (cover state 1) | cover on offer at the press: type 0x1b | held 83 ms | ...
//   pdz_press: #8 A, not in cover: NOTHING within 500 ms | no cover on offer at the press (last offered 23 ms before it, next
//   17 ms after it) | held 64 ms | longest frame 17.4 ms | path tracing on
// "No cover on offer" is ordinary for an A pressed at a door or a button. One offered a frame or two before AND after the press
// is the flicker of the cover scan, not a lost press. A press that is not in this list at all never reached the game: the SDK's
// 'pad_tap' lines count those (a press and its release between two polls).
// The game polls the pads once a frame (sub_82723F40, task "JoyThreadEndFrame" sub_822741E0, right after the frame's clock and
// Reflex's wait, before the player's own tick) and works out the edges there from its record of the poll before.
// The same hook tells the SDK that a poll begins (rex::ui::frame_pacing::NoteTitlePadPoll), for pdz_keep_short_presses_Wed16Dec.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ui/frame_pacing.h>
#include "guest_readable_Sat21Nov.h"
#include "hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)

REXCVAR_DEFINE_BOOL(pdz_press_log_Wed16Dec, true, "Debug",
                    "Log only: one line per press of A (cover) and of the left stick (crouch): whether the game took it, how "
                    "soon, whether a cover was on offer, how long it was held and the longest frame around it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Sat 19 Dec, cover round A, part 1; the owner: "controls don't feel responsive, it feels like my RELOAD press is getting swallowed")
// LOG ONLY, pdz_press_log_all_Sat19Dec: EVERY button and both triggers, one 'pdz_press_all:' line per press:
//   pdz_press_all: #41 X: first change after 34 ms: the gun's state 1 -> 7 | Rare's actions raised in the 2 frames after it: bits 9 |
//   at the press: not in cover, standing, gun state 1 (ready), ammo 6, zoom 0.00 | held 85 ms | longest frame 17.3 ms
//   pdz_press_all: #42 X: NOTHING within 500 ms | Rare's actions raised ...: NONE | at the press: ..., gun state 7 (not ready: ...)
// "First change" is the first of these to differ from the press: Jo's cover state, a roll starting, crouch / stand, the gun in hand,
// the gun's fire object's state (+0x500 -> +4: 1 or 12 = ready, 2 = a shot), its ammo, the zoom. It is what CHANGED after the press,
// which is not proof the press caused it (a reload that was already running ends by itself). "Rare's actions raised" is the game's
// own pressed-actions word (player +0x19A0 -> +0x720 -> word; bit 0 fire, 7 the context action (A), 15 dodge, 18 cover) as read at the
// two polls after the press: NONE = the game's input step made no action of it. No input is changed.
REXCVAR_DEFINE_BOOL(pdz_press_log_all_Sat19Dec, true, "Debug",
                    "Log only: one 'pdz_press_all:' line per press of EVERY button and trigger: the first thing that changed for Jo "
                    "and how many ms after the press, or NOTHING within 500 ms, with her state at the press (cover, crouch, roll, the "
                    "gun's state, a snap turn, a queued tap), how long it was held and the longest frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace pdz::snap
{
  bool TurningNow(); // snap_aim_Sat19Dec.cpp
}
bool PdzCoverQueuedActive_Sat19Dec(); // cover_round_Tue01Dec.cpp: a queued tap (C2) is waiting or being replayed

REX_EXTERN(__imp__sub_82723F40);

namespace
{
  using Clock = std::chrono::steady_clock;

  constexpr uint32_t kPadRecord = 0x82E2B700; // the poll's XINPUT_STATE per user, 16 bytes (+4 buttons)
  constexpr uint32_t kPlayerOne = 0x82E3C3E4; // player 1's character (cover_log_tu3.cpp)
  constexpr uint32_t kHeightDir = 0x1684;     // float: < 0 after a move down (crouching / crouched), > 0 standing
  constexpr uint32_t kCoverState = 0x1CA4;    // 0 not in cover, 1 entering, 3 in cover, 4 popped out, 5 leaving
  constexpr uint32_t kCandidateType = 0x1D4C; // the cover on offer (0 = none)
  constexpr double kGiveUpMs = 500.0;

  uint32_t Load32(const uint8_t *b, uint32_t a)
  {
    const uint8_t *p = b + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LoadF(const uint8_t *b, uint32_t a)
  {
    const uint32_t bits = Load32(b, a);
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
  }
  double Ms(Clock::time_point from, Clock::time_point to)
  {
    return std::chrono::duration<double, std::milli>(to - from).count();
  }

  struct Press
  {
    const char *name;
    uint16_t bit;
    bool on = false;
    uint32_t id = 0;
    Clock::time_point at;
    uint32_t state = 0, offer = 0;
    bool down = false; // crouched at the press
    double offered_before = -1.0, offered_after = -1.0, held = -1.0, longest = 0.0, taken = -1.0;
    uint32_t taken_state = 0;
  };
  Press g_press[2] = {{"A", 0x1000}, {"left stick click", 0x0040}};
  uint16_t g_buttons = 0;
  uint32_t g_count = 0;
  Clock::time_point g_last_poll, g_last_offer;
  bool g_had_offer = false;

  const char *StateName(uint32_t s)
  {
    return s == 0 ? "not in cover" : s == 1 ? "entering cover" : s == 3 ? "in cover" : s == 4 ? "leaning out" : s == 5 ? "leaving cover" : "moving in cover";
  }

  void Finish(Press &p)
  {
    std::string what = p.taken >= 0.0
                           ? (p.bit == 0x1000 ? fmt::format("TAKEN after {:.0f} ms ({})", p.taken, StateName(p.taken_state))
                                              : fmt::format("TAKEN after {:.0f} ms ({})", p.taken, p.down ? "standing up" : "crouching"))
                           : fmt::format("NOTHING within {:.0f} ms", kGiveUpMs);
    std::string offer;
    if (p.bit == 0x1000 && p.state == 0)
    {
      offer = p.offer ? fmt::format(" | cover on offer at the press: type {:#x}", p.offer)
                      : fmt::format(" | no cover on offer at the press (last offered {}, next {})",
                                    p.offered_before >= 0.0 && p.offered_before < 2000.0 ? fmt::format("{:.0f} ms before it", p.offered_before) : "long before",
                                    p.offered_after >= 0.0 ? fmt::format("{:.0f} ms after it", p.offered_after) : "not within 500 ms");
    }
    REXLOG_INFO("pdz_press: #{} {}, {}{}: {}{} | {} | longest frame {:.1f} ms | path tracing {}", p.id, p.name, StateName(p.state),
                p.down ? ", crouched" : "", what, offer, p.held >= 0.0 ? fmt::format("held {:.0f} ms", p.held) : std::string("still held"),
                p.longest, rex::cvar::GetFlagByName("pdz_pt_full_Thu03Dec") == "true" ? "on" : "off");
    p.on = false;
  }

  void AfterPoll(const uint8_t *base)
  {
    const auto now = Clock::now();
    const double frame = g_last_poll == Clock::time_point{} ? 0.0 : Ms(g_last_poll, now);
    g_last_poll = now;
    const uint16_t buttons = uint16_t((uint16_t(base[kPadRecord + 4]) << 8) | base[kPadRecord + 5]);
    const uint16_t pressed = uint16_t(buttons & ~g_buttons);
    g_buttons = buttons;
    const uint32_t player = Load32(base, kPlayerOne);
    if (player < 0x10000u || (player & 3u) != 0 || !pdz::guestmem::Ok(base, player + kHeightDir, kCandidateType + 4 - kHeightDir))
    {
      g_press[0].on = g_press[1].on = false;
      g_had_offer = false;
      return;
    }
    const uint32_t state = Load32(base, player + kCoverState);
    const uint32_t offer = Load32(base, player + kCandidateType);
    const bool down = LoadF(base, player + kHeightDir) < 0.0f;
    for (Press &p : g_press)
    {
      if (p.on)
      {
        const double ms = Ms(p.at, now);
        p.longest = std::max(p.longest, frame);
        if (p.held < 0.0 && !(buttons & p.bit))
        {
          p.held = ms;
        }
        if (offer && p.offered_after < 0.0)
        {
          p.offered_after = ms;
        }
        if (p.taken < 0.0 && (p.bit == 0x1000 ? state != p.state : down != p.down || state != p.state))
        {
          p.taken = ms;
          p.taken_state = state;
        }
        if (ms >= kGiveUpMs || (pressed & p.bit))
        {
          Finish(p);
        }
      }
      if (pressed & p.bit)
      {
        p.on = true;
        p.id = ++g_count;
        p.at = now;
        p.state = state;
        p.offer = offer;
        p.down = down;
        p.offered_before = g_had_offer ? Ms(g_last_offer, now) : -1.0;
        p.offered_after = p.held = p.taken = -1.0;
        p.longest = frame;
        p.taken_state = 0;
      }
    }
    if (offer)
    {
      g_had_offer = true;
      g_last_offer = now;
    }
  }

  // ---- (Sat 19 Dec) every button
  constexpr uint32_t kRollTimer = 0xF14, kMainGun = 0xFF0, kZoom = 0x1A9C, kInputBlock = 0x19A0;
  struct Jo
  {
    uint32_t cover = 0, gun = 0, gun_state = 0xFFFFFFFFu, ammo = 0, actions = 0;
    bool down = false, rolling = false;
    float zoom = 0.0f;
  };
  Jo ReadJo(const uint8_t *b, uint32_t player)
  {
    Jo j;
    j.cover = Load32(b, player + kCoverState);
    j.down = LoadF(b, player + kHeightDir) < 0.0f;
    j.rolling = LoadF(b, player + kRollTimer) > 0.0f;
    j.zoom = LoadF(b, player + kZoom);
    j.gun = Load32(b, player + kMainGun);
    if (pdz::guestmem::Ok(b, j.gun, 0x528))
    {
      const uint32_t mech = Load32(b, j.gun + 0x500);
      j.gun_state = pdz::guestmem::Ok(b, mech, 8) ? Load32(b, mech + 4) : 0xFFFFFFFFu;
      j.ammo = Load32(b, j.gun + 0x524);
    }
    else
    {
      j.gun = 0;
    }
    const uint32_t input = Load32(b, player + kInputBlock);
    const uint32_t bits = pdz::guestmem::Ok(b, input, 0x724) ? Load32(b, input + 0x720) : 0;
    j.actions = pdz::guestmem::Ok(b, bits, 4) ? Load32(b, bits) : 0;
    return j;
  }
  uint32_t Ammo(uint32_t v) { return v >= 0x10000u ? v >> 16 : v; }
  std::string GunText(const Jo &j)
  {
    if (!j.gun || j.gun_state == 0xFFFFFFFFu)
    {
      return "no gun";
    }
    return fmt::format("gun state {}{}, ammo {}", j.gun_state,
                       j.gun_state == 1 || j.gun_state == 12 ? " (ready)" : j.gun_state == 2 ? " (firing)" : " (NOT ready: Rare only queues a press)",
                       Ammo(j.ammo));
  }
  std::string Bits(uint32_t v)
  {
    if (!v)
    {
      return "NONE";
    }
    std::string t = "bits";
    for (int i = 0; i < 32; ++i)
    {
      if (v & (1u << i))
      {
        t += fmt::format(" {}", i);
      }
    }
    return t;
  }
  std::string Changes(const Jo &a, const Jo &j)
  {
    std::string w;
    const auto add = [&](const std::string &t) {
      w += w.empty() ? "" : ", ";
      w += t;
    };
    if (j.cover != a.cover)
    {
      add(fmt::format("cover: {} -> {}", StateName(a.cover), StateName(j.cover)));
    }
    if (j.rolling && !a.rolling)
    {
      add("a roll started");
    }
    if (j.down != a.down)
    {
      add(j.down ? "crouching" : "standing up");
    }
    if (j.gun != a.gun)
    {
      add("the gun in hand changed");
    }
    else
    {
      // (1 and 12 are both "ready": the gun going from one to the other is not something the press did, and must not end the watch)
      const auto ready = [](uint32_t st) { return st == 1 || st == 12; };
      if (j.gun_state != a.gun_state && !(ready(j.gun_state) && ready(a.gun_state)))
      {
        add(fmt::format("the gun's state {} -> {}{}", a.gun_state, j.gun_state, j.gun_state == 2 ? " (a shot)" : ""));
      }
      if (j.ammo != a.ammo)
      {
        add(fmt::format("ammo {} -> {}", Ammo(a.ammo), Ammo(j.ammo)));
      }
    }
    if (std::fabs(j.zoom - a.zoom) > 0.01f)
    {
      add(fmt::format("zoom {:.2f} -> {:.2f}", a.zoom, j.zoom));
    }
    return w;
  }
  struct All
  {
    const char *name;
    uint32_t bit;
    bool on = false;
    uint32_t id = 0, polls = 0, actions = 0, deepest = 0;
    Clock::time_point at;
    Jo jo;
    bool snap = false, replay = false;
    double held = -1.0, longest = 0.0, change = -1.0;
    std::string what;
  };
  constexpr uint32_t kLT = 0x10000u, kRT = 0x20000u;
  All g_all[] = {{"A", 0x1000},           {"B", 0x2000},          {"X", 0x4000},          {"Y", 0x8000},
                 {"LB", 0x0100},          {"RB", 0x0200},         {"left stick click", 0x0040}, {"right stick click", 0x0080},
                 {"D-pad up", 0x0001},    {"D-pad down", 0x0002}, {"D-pad left", 0x0004}, {"D-pad right", 0x0008},
                 {"Start", 0x0010},       {"Back", 0x0020},       {"LT (left trigger)", kLT}, {"RT (right trigger)", kRT}};
  uint32_t g_all_buttons = 0, g_all_count = 0;
  Clock::time_point g_all_last;

  // (Sun 20 Dec, B3; the owner: "just had a swallowed L3", and no click in the log) The controller itself, read 250 times a second by a thread of its
  // own while the press log is on: every click of the left stick with how far the stick was pushed, and whether Rare's poll (once a
  // frame) saw it. Log only: nothing it reads goes into the game.
  std::atomic<int64_t> g_poll_click_ns{0}; // the last left stick click Rare's poll saw
  int64_t ClockNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }
  void RawStickClicks()
  {
#ifdef _WIN32
    static std::atomic<bool> s_started{false};
    if (s_started.exchange(true))
    {
      return;
    }
    std::thread([] {
      struct RawPad
      {
        uint32_t packet;
        uint16_t buttons;
        uint8_t lt, rt;
        int16_t lx, ly, rx, ry;
      };
      using GetState = unsigned long(__stdcall *)(unsigned long, RawPad *);
      const HMODULE lib = LoadLibraryW(L"xinput1_4.dll");
      const GetState get = lib ? reinterpret_cast<GetState>(GetProcAddress(lib, "XInputGetState")) : nullptr;
      if (!get)
      {
        return;
      }
      bool down = false, waiting = false;
      int64_t at = 0, up = 0;
      int lx = 0, ly = 0;
      unsigned long user = 0;
      while (true)
      {
        RawPad s{};
        const bool on = REXCVAR_GET(pdz_press_log_all_Sat19Dec) && get(user, &s) == 0;
        if (!on)
        {
          user = (user + 1) & 3; // (an empty place is slow to ask: look again in half a second)
          down = waiting = false;
          std::this_thread::sleep_for(std::chrono::milliseconds(500));
          continue;
        }
        const int64_t now = ClockNs();
        const bool click = (s.buttons & 0x40) != 0;
        if (click && !down)
        {
          at = now, up = 0, lx = s.lx, ly = s.ly, waiting = true;
        }
        if (!click && down)
        {
          up = now;
        }
        down = click;
        if (waiting && now - at > 250000000ll)
        {
          waiting = false;
          const int64_t seen = g_poll_click_ns.load();
          const bool took = seen > at - 5000000ll;
          const double push = std::min(1.0, std::sqrt(double(lx) * lx + double(ly) * ly) / 32767.0);
          REXLOG_INFO("pdz_press_raw: LEFT STICK CLICK at the controller, the stick pushed {:.0f} % ({:+d} {:+d}), held {}: {}", push * 100.0, lx, ly,
                      up ? fmt::format("{:.0f} ms", double(up - at) / 1e6) : std::string("over 250 ms"),
                      took ? fmt::format("the game's poll saw it {:.0f} ms later", double(seen - at) / 1e6) : std::string("THE GAME'S POLL NEVER SAW IT"));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    }).detach();
#endif
  }

  void FinishAll(All &p)
  {
    const bool trigger = p.bit == kLT || p.bit == kRT;
    REXLOG_INFO("pdz_press_all: #{} {}: {} | Rare's actions raised in the 2 frames after it: {} | at the press: {}{}{}, {}, zoom {:.2f}{}{} | {}{} | "
                "longest frame {:.1f} ms",
                p.id, p.name, p.change >= 0.0 ? fmt::format("first change after {:.0f} ms: {}", p.change, p.what) : fmt::format("NOTHING within {:.0f} ms", kGiveUpMs),
                Bits(p.actions), p.jo.cover == 0 ? std::string("not in cover") : fmt::format("{} (cover state {})", StateName(p.jo.cover), p.jo.cover),
                p.jo.down ? ", crouched" : ", standing", p.jo.rolling ? ", ROLLING" : "", GunText(p.jo), p.jo.zoom, p.snap ? ", a SNAP TURN running" : "",
                p.replay ? ", a QUEUED TAP waiting or being replayed" : "", p.held >= 0.0 ? fmt::format("held {:.0f} ms", p.held) : std::string("still held"),
                trigger ? fmt::format(", deepest {} of 255", p.deepest) : std::string(), p.longest);
    p.on = false;
  }

  void AllAfterPoll(const uint8_t *base)
  {
    const auto now = Clock::now();
    const double frame = g_all_last == Clock::time_point{} ? 0.0 : Ms(g_all_last, now);
    g_all_last = now;
    const uint32_t lt = base[kPadRecord + 6], rt = base[kPadRecord + 7];
    // a trigger counts as pressed past 30 of 255 (XInput's own threshold) and as let go below 20
    uint32_t buttons = uint32_t((uint32_t(base[kPadRecord + 4]) << 8) | base[kPadRecord + 5]);
    buttons |= (lt > 30 || ((g_all_buttons & kLT) && lt >= 20)) ? kLT : 0;
    buttons |= (rt > 30 || ((g_all_buttons & kRT) && rt >= 20)) ? kRT : 0;
    const uint32_t pressed = buttons & ~g_all_buttons;
    RawStickClicks();
    if (pressed & 0x0040)
    {
      g_poll_click_ns.store(ClockNs());
    }
    g_all_buttons = buttons;
    const uint32_t player = Load32(base, kPlayerOne);
    if (player < 0x10000u || (player & 3u) != 0 || !pdz::guestmem::Ok(base, player + kRollTimer, kCandidateType + 4 - kRollTimer))
    {
      for (All &p : g_all)
      {
        p.on = false;
      }
      return;
    }
    bool any = pressed != 0;
    for (const All &p : g_all)
    {
      any = any || p.on;
    }
    if (!any)
    {
      return; // (nothing pressed and nothing watched: no reads)
    }
    const Jo j = ReadJo(base, player);
    for (All &p : g_all)
    {
      if (p.on)
      {
        const double ms = Ms(p.at, now);
        p.longest = std::max(p.longest, frame);
        ++p.polls;
        if (p.polls <= 2)
        {
          p.actions |= j.actions;
        }
        if (p.bit == kLT || p.bit == kRT)
        {
          p.deepest = std::max(p.deepest, p.bit == kLT ? lt : rt);
        }
        if (p.held < 0.0 && !(buttons & p.bit))
        {
          p.held = ms;
        }
        if (p.change < 0.0)
        {
          const std::string what = Changes(p.jo, j);
          if (!what.empty())
          {
            p.change = ms;
            p.what = what;
          }
        }
        if (ms >= kGiveUpMs || (pressed & p.bit))
        {
          FinishAll(p);
        }
      }
      if (pressed & p.bit)
      {
        p.on = true;
        p.id = ++g_all_count;
        p.at = now;
        p.jo = j;
        p.polls = p.actions = 0;
        p.deepest = p.bit == kLT ? lt : p.bit == kRT ? rt : 0;
        p.snap = pdz::snap::TurningNow();
        p.replay = PdzCoverQueuedActive_Sat19Dec();
        p.held = p.change = -1.0;
        p.longest = frame;
        p.what.clear();
      }
    }
  }
} // namespace

// sub_82723F40(f1 = the poll's step): reads XInput for users 0 to 3 into its record and commits the edges.
REX_HOOK_RAW(sub_82723F40)
{
  rex::ui::frame_pacing::NoteTitlePadPoll();
  __imp__sub_82723F40(ctx, base);
  if (REXCVAR_GET(pdz_press_log_Wed16Dec))
  {
    AfterPoll(base);
  }
  if (REXCVAR_GET(pdz_press_log_all_Sat19Dec))
  {
    AllAfterPoll(base);
  }
}
