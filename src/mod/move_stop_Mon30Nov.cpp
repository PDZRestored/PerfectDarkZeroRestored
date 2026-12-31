// Jo creeps on after the stick is let go (pdz_fix_move_stop_Mon30Nov, Mon 30 Nov 2026).
//
// The report: at 120 fps Jo keeps moving very slowly (about 1 cm/s) in the direction she last moved, for as long as the
// stick is left alone. The stick and Rare's stick filter both read zero (pdz_move_stick_log_Sun29Nov).
//
// What Rare's code does (TU3; the player's speed-driven move, sub_82698258(character, mover, f1 = dt)):
//   - the speed asked for this frame is the mover's speed input (mover +372 / +380, in her own frame; used when the
//     byte at +620 is set). The control code eases it towards the stick's speed before each move: with the stick let
//     go, it is multiplied by 0.9 for every 1/60 s (measured: 0.9487 a frame at 120), so the stop is the same at any
//     frame rate;
//   - the move adds speed x dt to her position (mover +360, 32-bit floats);
//   - then the speed is READ BACK from the move she actually made: (position after - position before) / dt
//     (82698560-82698658), and that is what the control code eases next frame. That is how walls take her speed away.
// The position is a 32-bit float: 10000 cm from the level's origin its smallest step is 0.001 cm, which at 120 fps is
// 0.12 cm/s of speed. A speed of 8 or 9 such steps, multiplied by 0.9487, rounds back to the same number of steps when
// it is added to the position, so the speed read back is the speed of the frame before: it never gets lower. At
// 30 fps the same happens only at 2 steps of a 4 times smaller size (0.06 cm/s), which nobody sees; at 120 it is
// about 1 cm/s (more further from the origin).
//
// The fix: when the speed read back differs from the speed asked for by no more than the position's rounding can
// explain (four steps of the position's size per frame), her speed is the one asked for, in the direction she really moved. Nothing
// else changes: a wall, a slope edge, a push or a hit changes her move by far more than that and is read
// back as Rare reads it. With the stick let go her speed now falls by Rare's factor every frame, exactly, and reaches
// zero: the stop is Rare's curve without the rounding (stopping distance as at 30 fps to within a millimetre).
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include "hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)

REXCVAR_DEFINE_BOOL(pdz_fix_move_stop_Mon30Nov, true, "Gameplay",
                    "Jo stops when the stick is let go: above 30 fps she kept creeping about 1 cm/s in the direction she "
                    "last moved, because the game reads her speed back from her position each frame and the position's "
                    "rounding kept the last few steps of speed alive. Her speed after a free move (no wall, no push) "
                    "is now the speed the game asked for, so it falls to zero on Rare's own curve. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82698258); // the player's speed-driven move (character, mover, f1 = dt)

namespace
{
  constexpr uint32_t kPlayerVtable = 0x820C7DE0, kPlayerOne = 0x82E3C3E4;
  constexpr uint32_t kMoverPosition = 360, kMoverInput = 372, kMoverInputUsed = 620, kMoverState = 328;

  uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  float LF(const uint8_t *base, uint32_t a)
  {
    const uint32_t v = L32(base, a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  void SF(uint8_t *base, uint32_t a, float f)
  {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    v = _byteswap_ulong(v);
    std::memcpy(base + a, &v, 4);
  }
  float Step(float v) // the smallest step of a 32-bit float at this size
  {
    const float a = std::fabs(v);
    return std::nextafter(a, 1.0e30f) - a;
  }

  std::atomic<uint64_t> g_feet_xz{0}; // player 1's feet (x, z) after her last move, for the stick log
  std::atomic<uint32_t> g_feet_moves{0};
  uint64_t g_fixed = 0, g_calls = 0;
} // namespace

namespace pdz::movestop
{
  // look_tuning.cpp (pdz_move_stick_log_Sun29Nov): player 1's feet after her last speed-driven move, and how many
  // such moves there have been (the eye position that log read before sways with her idle breathing).
  void Move(PPCContext &ctx, uint8_t *base);
  bool Feet(float *x, float *z, uint32_t *moves)
  {
    const uint64_t v = g_feet_xz.load(std::memory_order_relaxed);
    const uint32_t xi = uint32_t(v >> 32), zi = uint32_t(v);
    std::memcpy(x, &xi, 4);
    std::memcpy(z, &zi, 4);
    *moves = g_feet_moves.load(std::memory_order_relaxed);
    return *moves != 0;
  }
} // namespace pdz::movestop

// (Mon 14 Dec) the hook on sub_82698258 is hifps_movement_Mon14Dec.cpp's (one hook a function): it calls this for every
// run of Rare's move, per frame or in its 1/30 s steps
void pdz::movestop::Move(PPCContext &ctx, uint8_t *base)
{
  const uint32_t character = ctx.r3.u32, mover = ctx.r4.u32;
  const float dt = float(ctx.f1.f64);
  const bool player = character >= 0x10000u && mover >= 0x10000u && character < 0xF0000000u && mover < 0xF0000000u &&
                      L32(base, character) == kPlayerVtable;
  if (!player)
  {
    __imp__sub_82698258(ctx, base);
    return;
  }
  const bool used = base[mover + kMoverInputUsed] != 0;
  const float ax = used ? LF(base, mover + kMoverInput) : 0.0f, az = used ? LF(base, mover + kMoverInput + 8) : 0.0f;
  __imp__sub_82698258(ctx, base);
  const float px = LF(base, mover + kMoverPosition), pz = LF(base, mover + kMoverPosition + 8);
  if (character == L32(base, kPlayerOne))
  {
    uint32_t xi, zi;
    std::memcpy(&xi, &px, 4);
    std::memcpy(&zi, &pz, 4);
    g_feet_xz.store((uint64_t(xi) << 32) | zi, std::memory_order_relaxed);
    g_feet_moves.fetch_add(1, std::memory_order_relaxed);
  }
  if (!REXCVAR_GET(pdz_fix_move_stop_Mon30Nov) || !(dt > 0.0f) || dt > 0.1f)
  {
    return; // (dt 0: Rare's teleport runs the move with no time and reads no speed back)
  }
  ++g_calls;
  // The speed Rare read back (the move's state, copied to the input when that is used).
  const float rx = LF(base, mover + kMoverState), rz = LF(base, mover + kMoverState + 8);
  const float read = std::hypot(rx, rz), asked = std::hypot(ax, az);
  if (read == 0.0f || read == asked)
  {
    return;
  }
  // What rounding can explain: the position goes through the collision code on its way (the ground probe and the wall
  // check), which works at the size of the whole position vector, so the step is that of its length, not of x or z
  // alone (measured: moves of 9 steps of 0.00024 along x at x = 1209, y = 2276, z = 3309). Four steps a frame.
  const float py = LF(base, mover + kMoverPosition + 4);
  const float rounding = 4.0f * Step(std::sqrt(px * px + py * py + pz * pz)) / dt;
  if (std::fabs(read - asked) > rounding)
  {
    return; // a wall, an edge, a push: Rare's reading stands
  }
  const float scale = asked / read;
  const float nx = rx * scale, nz = rz * scale;
  SF(base, mover + kMoverState, nx);
  SF(base, mover + kMoverState + 8, nz);
  if (used)
  {
    SF(base, mover + kMoverInput, nx);
    SF(base, mover + kMoverInput + 8, nz);
  }
  if (++g_fixed == 1)
  {
    REXLOG_INFO("pdz_fix_move_stop_Mon30Nov: Jo's speed after a free move is the speed asked for ({:.4f} cm/s asked, "
                "{:.4f} read back from her position; the position's rounding is worth {:.4f} cm/s at dt {:.4f})",
                asked, read, rounding / 4.0f, dt);
  }
}
