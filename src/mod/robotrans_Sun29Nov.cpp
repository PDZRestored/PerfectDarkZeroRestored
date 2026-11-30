// Sun 29 Nov (night): the Subway's robot lifter, the unused half of Rare's sound set STOCK_ROBOTRANS_*.
//
// What Rare built (read in the level package and the TU3 image, see the job's research_lifter_sounds.md): the level
// has one lifter (the prop 'hackabletransport'). Once it is reprogrammed (the mechanic, or the Data Thief) it plays one
// 68 s animation, autoloader_objectivemove, into the warehouse. That animation's own events are its only sounds:
//   - TRACKSHIFT_START (a 2.3 s loop) played when the tracks start moving, stopped (event type 0x1A) when they stop,
//     with TRACKSHIFT_STOP at each stop: 0.02-0.83 s (a turn), 1.67-36.93 s (the drive to the door), 43.58-61.85 s
//     (through the door to its place);
//   - a message event at 35.20 s: Door_Open to door 26, the warehouse door (the lifter then waits 6.6 s for it);
//   - ARMLIFT_START (loop) 63.20-65.63 s and ARMLIFT_STOP.
// The set's other five recordings are named nowhere in the game: ENGINE (loop, 7.7 s), TRACKSQUEAK (loop, 4.1 s),
// REVERSEBEEP (loop, 1 s), HANDSHAKE_QUESTION (2 s), HANDSHAKE_ANSWER (1 s).
//
// What this adds (pdz_snd_robotrans_Sun29Nov, off), each tied to Rare's own events on the same prop and played by
// Rare's own animation-event dispatcher (821EDD40), exactly as the tracks loop is:
//   - ENGINE: started with the lifter's first tracks event, stopped when its last movement ends (Rare's stop event of
//     the arm loop). It runs through the wait at the door.
//   - TRACKSQUEAK: started and stopped with every TRACKSHIFT_START play / stop event (while the tracks move).
//   - HANDSHAKE_QUESTION at the animation's Door_Open message (the lifter asks the door), HANDSHAKE_ANSWER 2 s later
//     (the question's length), both at the lifter, which stands at the door then.
//   - REVERSEBEEP is not wired: the lifter never reverses in Rare's animation.
// The placements are fits to Rare's events; no data of Rare's names these five recordings.
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "restored_voice_Wed18Nov.h"

REXCVAR_DEFINE_BOOL(pdz_snd_robotrans_Sun29Nov, false, "Sound",
                    "Subway, the robot lifter (Sun 29 Nov): the unused recordings of Rare's lifter set on its drive into "
                    "the warehouse: the engine loop under the whole drive, the track squeak while its tracks move, and "
                    "the handshake beeps when it asks the warehouse door to open (question, then answer). Tied to the "
                    "sound events of Rare's own animation. Off = Rare's tracks and arm sounds only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_robotrans_engine_Sun29Nov, true, "Sound",
                    "pdz_snd_robotrans_Sun29Nov: the engine loop (STOCK_ROBOTRANS_ENGINE)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_robotrans_squeak_Sun29Nov, true, "Sound",
                    "pdz_snd_robotrans_Sun29Nov: the track squeak loop (STOCK_ROBOTRANS_TRACKSQUEAK)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_robotrans_handshake_Sun29Nov, true, "Sound",
                    "pdz_snd_robotrans_Sun29Nov: the handshake at the warehouse door (STOCK_ROBOTRANS_HANDSHAKE_QUESTION / "
                    "_ANSWER)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snd_robotrans_log_Sun29Nov, false, "Debug",
                    "The robot lifter's sounds (Sun 29 Nov): a log line for each of Rare's lifter sound events and each "
                    "sound this adds")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_821EDD40); // Rare's animation event dispatcher (owner, event)

namespace
{
  constexpr char kPrefix[] = "XACT_SOUNDBANK_STOCK_ROBOTRANS_";
  constexpr char kEngine[] = "XACT_SOUNDBANK_STOCK_ROBOTRANS_ENGINE";
  constexpr char kSqueak[] = "XACT_SOUNDBANK_STOCK_ROBOTRANS_TRACKSQUEAK";
  constexpr char kQuestion[] = "XACT_SOUNDBANK_STOCK_ROBOTRANS_HANDSHAKE_QUESTION";
  constexpr char kAnswer[] = "XACT_SOUNDBANK_STOCK_ROBOTRANS_HANDSHAKE_ANSWER";

  uint32_t g_engine_owner = 0; // the lifter whose engine loop we started
  uint32_t g_squeak_owner = 0;

  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    uint8_t *p = base + a;
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  }
  float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = L32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  bool Log() { return REXCVAR_GET(pdz_snd_robotrans_log_Sun29Nov); }

  // One of our cue names in guest memory (kept for the run).
  uint32_t Name(uint8_t *base, const char *cue)
  {
    static const char *known[4] = {};
    static uint32_t at[4] = {};
    for (int i = 0; i < 4; ++i)
    {
      if (known[i] == cue)
      {
        return at[i];
      }
      if (!known[i])
      {
        const uint32_t n = uint32_t(std::strlen(cue)) + 1;
        const uint32_t g = REX_KERNEL_MEMORY()->SystemHeapAlloc((n + 15) & ~15u);
        if (!g)
        {
          return 0;
        }
        std::memcpy(base + g, cue, n);
        known[i] = cue, at[i] = g;
        return g;
      }
    }
    return 0;
  }
  // An event record of ours handed to Rare's dispatcher for the lifter: type 8 plays the cue at the owner (a looping
  // cue is kept in Rare's list for that owner), type 0x1A stops that owner's loop of the cue.
  void Dispatch(PPCContext &ctx, uint8_t *base, uint32_t owner, const char *cue, uint32_t type)
  {
    static uint32_t event = 0;
    if (!event)
    {
      event = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
    }
    const uint32_t name = Name(base, cue);
    if (!event || !name)
    {
      return;
    }
    S32(base, event, 0);
    S32(base, event + 4, type << 16);
    S32(base, event + 8, name);
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = owner;
    frame.ctx.r4.u64 = event;
    __imp__sub_821EDD40(frame.ctx, base);
    if (Log())
    {
      REXLOG_INFO("pdz_snd_robotrans: {} {} at the lifter {:08X} ({:.0f} {:.0f} {:.0f})", type == 8 ? "plays" : "stops", cue + 15,
                  owner, LF(base, owner + 0x30), LF(base, owner + 0x34), LF(base, owner + 0x38));
    }
  }
} // namespace

namespace pdz::robotrans
{
  // counter_op_jetpack.cpp's hook on Rare's animation event dispatcher (821EDD40), before Rare's code. Every
  // animation event of the game passes here: one type test, then a short name compare.
  void OnEvent(PPCContext &ctx, uint8_t *base, uint32_t owner, uint32_t ev)
  {
    if (!Guest(ev) || !Guest(owner))
    {
      return;
    }
    const uint32_t type = (uint32_t(base[ev + 4]) << 8) | base[ev + 5];
    if (type != 8 && type != 0x1A && type != 0x19)
    {
      return;
    }
    if (type == 0x19)
    {
      // The lifter's own message to the warehouse door (Door_Open, door 26), only while its engine runs.
      if (owner != g_engine_owner || L32(base, ev + 6) != 0x00331A00u)
      {
        return;
      }
      if (Log())
      {
        REXLOG_INFO("pdz_snd_robotrans: Rare's event: the lifter {:08X} sends Door_Open to the warehouse door", owner);
      }
      if (REXCVAR_GET(pdz_snd_robotrans_Sun29Nov) && REXCVAR_GET(pdz_snd_robotrans_handshake_Sun29Nov))
      {
        Dispatch(ctx, base, owner, kQuestion, 8);
        const float at[3] = {LF(base, owner + 0x30), LF(base, owner + 0x34), LF(base, owner + 0x38)};
        const pdz::snd::Result r = pdz::snd::Once(ctx, base, kAnswer, at, -1.0f, 2.0f);
        if (Log())
        {
          REXLOG_INFO("pdz_snd_robotrans: HANDSHAKE_ANSWER 2 s later at the lifter: {}", pdz::snd::Text(r));
        }
      }
      return;
    }
    const uint32_t name = L32(base, ev + 8);
    if (!Guest(name) || std::strncmp(reinterpret_cast<const char *>(base + name), kPrefix, sizeof(kPrefix) - 1) != 0)
    {
      return;
    }
    const char *what = reinterpret_cast<const char *>(base + name) + sizeof(kPrefix) - 1;
    const float fraction = LF(base, ev);
    if (Log())
    {
      REXLOG_INFO("pdz_snd_robotrans: Rare's event: {} {} at {:.1f} s of the lifter's move (lifter {:08X})",
                  type == 8 ? "play" : "stop", what, fraction * 68.166f, owner);
    }
    const bool on = REXCVAR_GET(pdz_snd_robotrans_Sun29Nov);
    if (std::strcmp(what, "TRACKSHIFT_START") == 0)
    {
      if (type == 8)
      {
        if (fraction < 0.01f)
        {
          g_engine_owner = g_squeak_owner = 0; // the move's first event: a new move (a mission restart)
        }
        if (on && REXCVAR_GET(pdz_snd_robotrans_engine_Sun29Nov) && g_engine_owner != owner)
        {
          Dispatch(ctx, base, owner, kEngine, 8);
        }
        g_engine_owner = owner; // (also with the engine off: the door message is the lifter's)
        if (on && REXCVAR_GET(pdz_snd_robotrans_squeak_Sun29Nov) && g_squeak_owner != owner)
        {
          Dispatch(ctx, base, owner, kSqueak, 8);
          g_squeak_owner = owner;
        }
      }
      else if (g_squeak_owner == owner)
      {
        Dispatch(ctx, base, owner, kSqueak, 0x1A);
        g_squeak_owner = 0;
      }
    }
    else if (std::strcmp(what, "ARMLIFT_START") == 0 && type == 0x1A && g_engine_owner == owner)
    {
      // The arm has stopped: the lifter's last movement. (A stop for a loop that never started does nothing.)
      Dispatch(ctx, base, owner, kEngine, 0x1A);
      g_engine_owner = 0;
    }
  }
} // namespace pdz::robotrans
