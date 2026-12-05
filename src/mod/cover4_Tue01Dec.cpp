// Cover, overnight round (Tue 1 -> Wed 2 Dec 2026): keep the aim POINT on pop-out (A1) here; A2 (the queued tap
// replayed as held, its pad bits) and A3 (the roll-out camera from standing cover) are in cover_round_Tue01Dec.cpp's
// C2 and roll-out code. TU3 addresses. Jo only (player 1, single player), like the cover round's feel package;
// enemies and co-op players keep Rare's cover.
//
// A1, what Rare does (read in sub_825001F0, the cover update for states 1-4):
//   - On the first frame of a transition out of state 3 or 4 (state != previous state, the previous one not 0 / 1:
//     the lean-out start 3 -> 2 and the lean-back start 4 -> 2), Rare casts a ray (sub_82505528, collision mask 2:
//     the world, not characters) from the cover camera (+4 of the camera block r30) along the view to its look point
//     (+16 = the camera + the view x 50000 cm). The hit becomes the HELD point (+16); a hit nearer than 2 m (the cover
//     wall) is pushed out to 4x its distance (82500B38-82500BCC).
//   - While the lean runs (state 2, or the previous state 2, or the camera blend running) and the edge-step byte
//     +0x1C78 is 0, the view is recomputed every frame from the camera's position towards the held point
//     (82500CE0-82500E0C): the crosshair stays on the point while the camera slides sideways.
//   - The cover round's B5 (pdz_cover_look_in_leans_Tue01Dec, cover_round_Tue01Dec.cpp) forces the edge-step branch
//     at 82500C84 for every lean so the stick can aim: that skips Rare's steering, the view keeps its direction and
//     the crosshair lands beside a near target.
//   - Rare's ray also ignores characters (mask 2): on a guard it holds the wall behind him.
// A1, now (pdz_cover_keep_aim_point_Tue01Dec, on):
//   - The capture also casts the bullets' ray (sub_82259B80, mask 1, Rare's closest-hit collector 82090738, the F12
//     pointer's ray) along the same line up to pdz_cover_keep_aim_range_m_Tue01Dec; the nearer of the two hits is
//     held (Rare's 2 m rule unchanged). Nothing hit: Rare's far point (the direction is kept, as today).
//   - During the lean Rare's own steering runs (82500C84 sees 0), unless the look stick or the mouse moved since the
//     lean began: then B5's edge-step branch for the rest of that lean (the stick wins).
//   - The shot's auto-aim bend is held off while the view steers on to the point and on the pop-out frame (the
//     captured point wins; logged with the target the assist would have taken).
//   - Logged per pop-out (pdz_cover_aim_log_Tue01Dec): target distance, which ray held it, shoulder / position,
//     stance, cover type, scoped, assist, and the angle between the crosshair line and the point at the pop-out frame
//     and at the end of the lean (blend and scope-up done), measured from the rendered camera; and how far each shot
//     in the lean passes the point (Rare's shot follows the camera's crosshair line).
//   Measured (Nightclub docks, 4-22 m targets, both shoulders, the low wall, scoped and not): the crosshair ends
//   0.08-0.10 deg off the point (keep off: 0.9-6.8 deg, worst on near targets), the queued shot through it (0-3 cm;
//   off: 26-57 cm).
// 1a (Wed 2 Dec, pdz_cover_aim_anchor_Wed02Dec, on): the aim must not walk over repeated pop-outs. The lean-back
//   used to return the camera keeping its direction (B5's edge-step branch), so the crosshair slid off the point by
//   the camera's sideways shift, and the next pop-out captured from that drifted view: the error added up with every
//   pop-out / duck-back cycle (Outpost palace, silenced pistol, taps only). Now the first pop-out's point is the
//   cover ANCHOR: every later pop-out takes the anchor instead of a new capture, and the lean-back is steered at it
//   too (Rare's own hold, at Rare's lean-back capture), so Jo settles back in cover looking at the same point. The
//   stick or the mouse (any time in cover or in a lean), a shoulder / cover change or leaving cover drops the anchor
//   (the next pop-out captures afresh). Logged per cycle with pdz_cover_aim_log_Tue01Dec: the crosshair's angle off
//   the anchor at the end of the lean-out and settled back in cover, and the view's turn while resting in cover.
// 1b (Wed 2 Dec evening): the anchor at the RIGHT shoulder (the B end). Rare's lean-back start (sub_824FFD70,
//   824FFF30) and its lean end (82501114) re-pick the side field +0x1CB4 with sub_82504F68, which prefers side A. At a
//   wall open at both ends, Jo at the B end therefore has +0x1CB4 = A from the first lean-back on (Rare itself reads
//   the end from the pose clip, sub_82504B88 / sub_82504B28, never from +0x1CB4). 1a compared +0x1CB4 (and the whole
//   type, which the in-cover rescan can change) between captures, so at the B end the anchor was dropped as "another
//   shoulder" at every lean-back capture: the duck-back was not steered and the view slid off the point by the
//   camera's sideways move. The A end never changes under the re-pick, so the left shoulder worked. Now the stay is
//   keyed by Rare's own answer (the pose clip's end: A, B, or the low wall's top) and the stay's pose anchor +0x1CF0
//   (written once, at the entry), not +0x1CB4 / +0x1CB0. Always logged (pdz_cover: ANCHOR ...), with the shoulder.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/runtime.h>
#include "hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)

#include "../game_cvars.h"
#include "mouse_look.h" // MouseIsLastDevice: a view change between hold frames is the mouse

REXCVAR_DEFINE_BOOL(pdz_cover_keep_aim_point_Tue01Dec, false, "Gameplay",
                    "Cover: when Jo leans out (LT, or a tap of RT) the crosshair stays on the point it was on in cover "
                    "(a lantern, a guard), while the camera slides out with her, scoped or not. Moving the look stick "
                    "or the mouse during the lean takes over at once. Nothing under the crosshair (the sky): the view "
                    "keeps its direction. false = as before this switch (with pdz_cover_look_in_leans_Tue01Dec on the "
                    "view keeps its direction; off, Rare's own hold, which ignores characters)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_aim_anchor_Wed02Dec, false, "Gameplay",
                    "Cover (needs pdz_cover_keep_aim_point_Tue01Dec): repeated pop-outs keep the SAME point: the first "
                    "pop-out's point is kept for the stay and Jo's camera is steered at it on the duck back too, so "
                    "tapping fire again and again never walks the crosshair away. The stick or the mouse picks a new "
                    "point. false = each pop-out captures where the view points (the aim could drift a little per cycle)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_keep_aim_range_m_Tue01Dec, 150.0, "Gameplay",
                      "Advanced: pdz_cover_keep_aim_point_Tue01Dec looks this far (m) for the point under the crosshair")
    .range(10.0, 500.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_aim_log_Tue01Dec, false, "Debug",
                    "Log only: one 'pdz_cover_aim:' block per pop-out from cover (the point captured, which ray, the "
                    "shoulder, stance, cover type, scope, aim assist, and the crosshair's angle off the point at the "
                    "pop-out frame and at the end of the lean)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);


REX_EXTERN(__imp__sub_82505528);
REX_EXTERN(sub_82259B80); // physics ray (r3 mask, r4 from, r5 to, r6 collector, r7 1): r3 = hit
REX_EXTERN(sub_82504B88); // (player) the pose clip is at the A end (Rare's own test, through sub_824FFFC0)
REX_EXTERN(sub_82504B28); // (player) the pose clip is at the B end

namespace pdz::cover4
{
  constexpr uint32_t kPlayerOne = 0x82E3C3E4, kGameInfo = 0x82D6BFD8, kFrameCounter = 0x82D6C060, kViews = 0x82D69048;
  constexpr uint32_t kCaptureCallReturn = 0x82500B38; // sub_825001F0's capture ray returns here
  constexpr uint32_t kState = 0x1CA4, kPrevState = 0x1CA8, kTarget = 0x1CAC, kType = 0x1CB0, kSide = 0x1CB4;
  constexpr uint32_t kBlendTimer = 0x1CA0, kViewYaw = 0x1670, kViewPitch = 0x1674, kStance = 0x1684;
  constexpr uint32_t kZoom = 0x1A9C, kAutoAim = 0x1F60, kInputBlock = 0x19A0, kLookX = 0x6B4, kLookY = 0x6B8;
  constexpr uint32_t kMainGun = 0xFF0, kGunParams = 0x35C, kParamsType = 0x478;
  constexpr uint32_t kAimTarget = 0x14, kAimReticle = 0x30, kReticle = 0x38, kAimEye = 0x40, kAimPoint = 0x4C;
  constexpr uint32_t kCoverAnchor = 0x1CF0; // the stay's pose anchor (one store in the game: the entry)

  uint8_t *Base() { return rex::Runtime::instance()->virtual_membase(); }
  bool Ptr(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
  uint32_t L32(const uint8_t *b, uint32_t a)
  {
    const uint8_t *p = b + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void S32(uint8_t *b, uint32_t a, uint32_t v)
  {
    b[a] = uint8_t(v >> 24);
    b[a + 1] = uint8_t(v >> 16);
    b[a + 2] = uint8_t(v >> 8);
    b[a + 3] = uint8_t(v);
  }
  float LF(const uint8_t *b, uint32_t a) { return std::bit_cast<float>(L32(b, a)); }
  void SF(uint8_t *b, uint32_t a, float f) { S32(b, a, std::bit_cast<uint32_t>(f)); }
  struct V3
  {
    float x = 0, y = 0, z = 0;
  };
  V3 LV(const uint8_t *b, uint32_t a) { return {LF(b, a), LF(b, a + 4), LF(b, a + 8)}; }
  V3 Sub(V3 a, V3 c) { return {a.x - c.x, a.y - c.y, a.z - c.z}; }
  float Len(V3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
  float AngleDeg(V3 a, V3 c)
  {
    const float la = Len(a), lc = Len(c);
    if (!(la > 1e-3f) || !(lc > 1e-3f))
    {
      return -1.0f;
    }
    const float d = std::clamp((a.x * c.x + a.y * c.y + a.z * c.z) / (la * lc), -1.0f, 1.0f);
    return std::acos(d) * 57.29578f;
  }

  bool SoloPlayerOne(const uint8_t *b, uint32_t player)
  {
    if (!Ptr(player) || player != L32(b, kPlayerOne))
    {
      return false;
    }
    const uint32_t game = L32(b, kGameInfo);
    return Ptr(game) && L32(b, game + 40) == 0;
  }
  bool KeepOn() { return REXCVAR_GET(pdz_cover_keep_aim_point_Tue01Dec); }
  bool LogOn() { return REXCVAR_GET(pdz_cover_aim_log_Tue01Dec); }

  // The cover position by Rare's side / type / stance (the seven positions of the cover audit).
  const char *PositionName(uint32_t side, uint32_t type, bool crouched)
  {
    switch (side)
    {
    case 0x04: return "low wall, over the top (0x14)";
    case 0x08: return crouched ? "tall wall end A, crouched" : "tall wall end A, standing (0x0F)";
    case 0x10: return crouched ? "tall wall end B, crouched" : "tall wall end B, standing (0x11)";
    case 0x01: return (type & 0x18) ? "tall wall end A, crouched (0x10)" : "low corner A (0x0C)";
    case 0x02: return (type & 0x18) ? "tall wall end B, crouched (0x12)" : "low corner B (0x0E)";
    default: return "(none)";
    }
  }
  const char *Shoulder(uint32_t side) { return side == 0x08 || side == 0x01 ? "A" : side == 0x10 || side == 0x02 ? "B" : "top"; }
  // 1b: Rare's own answer for the end Jo is at (the pose clip): 1 = A (left), 2 = B (right), 0 = neither (the low
  // wall's top). Called only at a capture (inside sub_825001F0's call chain, the game thread).
  uint32_t PoseEnd(PPCContext &ctx, uint8_t *base, uint32_t player)
  {
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = player;
      sub_82504B88(frame.ctx, base);
      if ((frame.ctx.r3.u32 & 0xFF) != 0)
      {
        return 1;
      }
    }
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = player;
    sub_82504B28(frame.ctx, base);
    return (frame.ctx.r3.u32 & 0xFF) != 0 ? 2 : 0;
  }
  const char *EndName(uint32_t end) { return end == 1 ? "A (left)" : end == 2 ? "B (right)" : "top (low wall)"; }
  // One short always-on line per anchor event (set, each duck-back, dropped), at most 1500 in a session.
  bool AnchorLine()
  {
    static uint32_t n = 0;
    return n++ < 1500;
  }

  // One lean out of cover.
  struct Lean
  {
    bool active = false;      // captured, the lean (and its blend) not over yet
    bool cancelled = false;   // the stick / mouse moved: B5's branch for the rest of it
    bool steered = false;     // Rare's steering ran this lean
    bool have_point = false;  // something under the crosshair within range
    bool popped = false, measured = false;
    uint32_t player = 0, camera = 0, frame = 0;
    V3 point{}, origin{};
    float rare_m = -1.0f, bullet_m = -1.0f, held_m = -1.0f;
    const char *which = "";
    float last_yaw = 0.0f, last_pitch = 0.0f;
    bool have_last = false;
    float err_pop = -1.0f, err_end = -1.0f, zoom_last = 0.0f;
    uint32_t end = 0; // 1b: Rare's pose end at the capture
    uint32_t shots = 0;
    std::string shot_text;
    uint32_t pop_frame = 0, end_frame = 0;
    std::string assist;
    std::chrono::steady_clock::time_point at{};
    uint32_t count = 0;
  };
  Lean g_lean;

  // 1a: the anchor for one cover stay (the first pop-out's point), the lean-back steered at it, and the per-cycle
  // measurement (kept with the switch off too, for the before / after numbers).
  struct Anchor
  {
    bool valid = false;   // the anchor is used (switch on)
    bool measure = false; // a first point to measure against (with the switch on or off)
    uint32_t player = 0, side = 0, type = 0;
    uint32_t end = 0;     // 1b: Rare's end from the pose clip (1 A, 2 B, 0 the top)
    bool crouched = false;
    V3 pos{};             // 1b: the stay's pose anchor +0x1CF0
    V3 point{}, first{};
    bool back_active = false, back_cancelled = false, back_steered = false;
    uint32_t back_frame = 0;
    uint32_t cycles = 0;
    float out_err = -1.0f; // the end of this cycle's lean-out, off the first point
    float rest_yaw = 0.0f, rest_pitch = 0.0f;
    bool rest_have = false;
    uint32_t repick_logged = 0;
    float last_yaw = 0.0f, last_pitch = 0.0f;
    bool have_last = false;
    float rest_turn = 0.0f; // the view's turn while resting in cover (state 3, no steering) this cycle
  };
  Anchor g_anchor;
  bool AnchorOn() { return KeepOn() && REXCVAR_GET(pdz_cover_aim_anchor_Wed02Dec); }
  void DropAnchor(const char *why)
  {
    Anchor &a = g_anchor;
    if ((a.valid || a.measure) && LogOn())
    {
      REXLOG_INFO("pdz_cover_aim: anchor dropped after {} cycle(s): {}", a.cycles, why);
    }
    if (a.valid && AnchorLine())
    {
      REXLOG_INFO("pdz_cover: ANCHOR dropped (shoulder {}, after {} pop-out(s)): {}", EndName(a.end), a.cycles, why);
    }
    a = Anchor{};
  }

  // The bullets' ray (sub_82259B80, mask 1) from -> to; true with the hit place.
  bool BulletRay(PPCContext &ctx, uint8_t *base, V3 from, V3 to, V3 &hit)
  {
    constexpr uint32_t kPhysicsWorld = 0x82E3C2F4; // sub_82259B80 reads [82E3C2F4] and [82E3C2F0]
    if (!Ptr(L32(base, kPhysicsWorld)) || !Ptr(L32(base, kPhysicsWorld - 4)))
    {
      return false;
    }
    const uint32_t buf = (ctx.r1.u32 - 0x600) & ~0xFu;
    std::memset(base + buf, 0, 0x180);
    SF(base, buf + 0, from.x);
    SF(base, buf + 4, from.y);
    SF(base, buf + 8, from.z);
    SF(base, buf + 16, to.x);
    SF(base, buf + 20, to.y);
    SF(base, buf + 24, to.z);
    const uint32_t coll = buf + 32;
    S32(base, coll, 0x82090738); // Rare's closest-hit collector (the hitscan sub_8223FC00 builds it)
    rex::CallFrame frame(ctx);
    frame.ctx.r1.u64 = buf - 0x800;
    frame.ctx.r3.u64 = 1; // what bullets hit
    frame.ctx.r4.u64 = buf;
    frame.ctx.r5.u64 = buf + 16;
    frame.ctx.r6.u64 = coll;
    frame.ctx.r7.u64 = 1;
    sub_82259B80(frame.ctx, base);
    if ((frame.ctx.r3.u32 & 0xFF) == 0)
    {
      return false;
    }
    hit = LV(base, coll + 68);
    return true;
  }
} // namespace pdz::cover4

using namespace pdz::cover4;

// A1: Rare's capture ray at the start of a lean (r3 = &from, r4 = &to, r5 = &hit out, r6 = the player; r3 = hit).
REX_HOOK_RAW(sub_82505528)
{
  const uint32_t player = ctx.r6.u32, from_p = ctx.r3.u32, to_p = ctx.r4.u32, out_p = ctx.r5.u32;
  const bool capture = uint32_t(ctx.lr) == kCaptureCallReturn && SoloPlayerOne(base, player);
  const V3 from = capture ? LV(base, from_p) : V3{}, to = capture ? LV(base, to_p) : V3{};
  __imp__sub_82505528(ctx, base);
  if (!capture || !(KeepOn() || LogOn()))
  {
    return;
  }
  const uint32_t state = L32(base, player + kState), prev = L32(base, player + kPrevState),
                 target = L32(base, player + kTarget);
  const bool lean_out = state == 2 && target == 4;
  const bool rare_hit = (ctx.r3.u32 & 0xFF) != 0;
  const V3 rare_at = rare_hit ? LV(base, out_p) : V3{};
  const V3 dir0 = Sub(to, from);
  const float dl = Len(dir0);
  if (!(dl > 1.0f))
  {
    return;
  }
  const float range = float(REXCVAR_GET(pdz_cover_keep_aim_range_m_Tue01Dec)) * 100.0f;
  const V3 far_end{from.x + dir0.x / dl * range, from.y + dir0.y / dl * range, from.z + dir0.z / dl * range};
  V3 bullet_at{};
  const bool bullet_hit = BulletRay(ctx, base, from, far_end, bullet_at);
  const float rare_d = rare_hit ? Len(Sub(rare_at, from)) : -1.0f;
  const float bullet_d = bullet_hit ? Len(Sub(bullet_at, from)) : -1.0f;
  // The nearer of the two, Rare's 2 m rule left to Rare (a bullet hit nearer than 2 m is Jo or the cover itself).
  const bool use_bullet = bullet_hit && bullet_d >= 200.0f && (!rare_hit || rare_d < 200.0f || bullet_d < rare_d - 1.0f);
  Lean &l = g_lean;
  Anchor &an = g_anchor;
  const uint32_t side_now = L32(base, player + kSide), type_now = L32(base, player + kType);
  // 1b: the stay by Rare's pose end and the entry's pose anchor (not +0x1CB4: Rare re-picks it A-first at every
  // lean-back, so at the B end it reads A; not the type: the in-cover rescan can change it)
  const uint32_t end_now = PoseEnd(ctx, base, player);
  const V3 pos_now = LV(base, player + kCoverAnchor);
  if ((an.valid || an.measure) && (an.player != player || an.end != end_now || Len(Sub(pos_now, an.pos)) > 60.0f))
  {
    const std::string why = an.player != player ? std::string("another player")
                            : an.end != end_now ? fmt::format("the other shoulder ({} -> {})", EndName(an.end), EndName(end_now))
                                                : std::string("another cover (the pose anchor moved)");
    DropAnchor(why.c_str());
  }
  // 1a: the lean-back (4 -> 2, target 3): Rare's hold point = the anchor, and Rare's steering for the lean-back
  if (!lean_out && state == 2 && target == 3 && prev == 4 && an.valid && an.player == player && AnchorOn())
  {
    SF(base, out_p, an.point.x);
    SF(base, out_p + 4, an.point.y);
    SF(base, out_p + 8, an.point.z);
    ctx.r3.u64 = 1;
    an.back_active = true;
    an.back_cancelled = false;
    an.back_steered = false;
    an.back_frame = L32(base, kFrameCounter);
    if (side_now != an.side && an.repick_logged++ == 0 && AnchorLine())
    {
      REXLOG_INFO("pdz_cover: ANCHOR duck-back at shoulder {}: Rare re-picked the side field to {:#x} (was {:#x}); the "
                  "anchor is kept (the stay is keyed by the pose's end)",
                  EndName(an.end), side_now, an.side);
    }
    return;
  }
  // 1b: the other transition captures of an anchored stay (the end of the lean-out, state 4 after 2; the end of the
  // lean-back, state 3 after 2) hold the anchor too, so Rare's hold never switches to a point along the current view
  if (!lean_out && state != prev && an.valid && an.player == player && AnchorOn())
  {
    SF(base, out_p, an.point.x);
    SF(base, out_p + 4, an.point.y);
    SF(base, out_p + 8, an.point.z);
    ctx.r3.u64 = 1;
    return;
  }
  if (lean_out)
  {
    l = Lean{.count = l.count + 1};
    l.active = true;
    l.player = player;
    l.frame = L32(base, kFrameCounter);
    l.origin = from;
    l.rare_m = rare_d / 100.0f;
    l.bullet_m = bullet_d / 100.0f;
    l.at = std::chrono::steady_clock::now();
    l.zoom_last = LF(base, player + kZoom);
    l.end = end_now;
    if (use_bullet && bullet_d <= range)
    {
      l.have_point = true;
      l.point = bullet_at;
      l.held_m = bullet_d / 100.0f;
      l.which = rare_hit && rare_d >= 200.0f ? "the bullets' ray (nearer than Rare's world ray: a character or a thin prop)"
                                             : "the bullets' ray (Rare's world ray found nothing past 2 m)";
    }
    else if (rare_hit && rare_d >= 200.0f && rare_d <= range)
    {
      l.have_point = true;
      l.point = rare_at;
      l.held_m = rare_d / 100.0f;
      l.which = "Rare's world ray";
    }
    else
    {
      l.which = rare_hit && rare_d < 200.0f ? "nothing past 2 m (Rare pushes its near hit out x4)" : "nothing within range (the sky / far): direction kept";
    }
    // 1a: a later pop-out of the same stay takes the anchor (no new capture from a view that may have drifted)
    if (an.valid && an.player == player && AnchorOn())
    {
      l.have_point = true;
      l.point = an.point;
      l.held_m = Len(Sub(an.point, from)) / 100.0f;
      l.which = "the cover anchor (the first pop-out's point, kept)";
      SF(base, out_p, an.point.x);
      SF(base, out_p + 4, an.point.y);
      SF(base, out_p + 8, an.point.z);
      ctx.r3.u64 = 1;
      ++an.cycles;
      an.out_err = -1.0f;
      an.rest_turn = 0.0f;
      return;
    }
    if (l.have_point && !an.measure)
    {
      an = Anchor{};
      an.player = player;
      an.side = side_now;
      an.type = type_now;
      an.end = end_now;
      an.pos = pos_now;
      an.crouched = LF(base, player + kStance) < 0.0f;
      an.point = an.first = l.point;
      an.measure = true;
      an.valid = AnchorOn();
      an.cycles = 1;
      if (an.valid && AnchorLine())
      {
        REXLOG_INFO("pdz_cover: ANCHOR set at shoulder {} ({}, {}, cover type {:#x}): the point {:.1f} m away ({}); later "
                    "pop-outs and every duck-back aim at it until the stick / mouse moves or Jo leaves this end",
                    EndName(an.end), (type_now & 0x18) ? "tall cover" : "low cover", an.crouched ? "crouched" : "standing",
                    type_now, l.held_m, l.which);
      }
    }
    else if (an.measure)
    {
      ++an.cycles; // the switch off: a fresh capture, measured against the first point
      an.out_err = -1.0f;
      an.rest_turn = 0.0f;
    }
  }
  // The held point for Rare's steering: ours when it is the bullets' (only with the switch on).
  if (KeepOn() && use_bullet)
  {
    SF(base, out_p, bullet_at.x);
    SF(base, out_p + 4, bullet_at.y);
    SF(base, out_p + 8, bullet_at.z);
    ctx.r3.u64 = 1;
  }
  if (LogOn() && !lean_out)
  {
    static uint32_t n = 0;
    if (n++ < 60)
    {
      REXLOG_INFO("pdz_cover_aim: capture at a lean-back / other transition (state {} prev {} target {}): Rare's ray {} "
                  "m, bullets' ray {} m{}",
                  state, prev, target, rare_d / 100.0f, bullet_d / 100.0f, KeepOn() && use_bullet ? ": the bullets' hit held" : "");
    }
  }
}

// A1: the steering decision at 82500C84 (cover_round_Tue01Dec.cpp's B5 hook asks first): 1 = Rare's steering (r11 =
// 0), 0 = no opinion (B5 decides). r31 = the player.
int PdzCoverKeepAimSteer_Tue01Dec(uint32_t player)
{
  Lean &l = g_lean;
  Anchor &an = g_anchor;
  if (an.back_active && an.valid && player == an.player && !(l.active && !l.measured))
  {
    if (an.back_cancelled || !AnchorOn())
    {
      return 0;
    }
    an.back_steered = true;
    return 1; // (the stick is watched every frame in the aim hook: it drops the anchor and ends this)
  }
  if (!KeepOn() || !l.active || player != l.player)
  {
    return 0;
  }
  uint8_t *b = Base();
  // the stick or the mouse since the last hold frame: the player aims
  if (!l.cancelled)
  {
    const uint32_t input = L32(b, player + kInputBlock);
    const float sx = Ptr(input) ? LF(b, input + kLookX) : 0.0f, sy = Ptr(input) ? LF(b, input + kLookY) : 0.0f;
    const float yaw = LF(b, player + kViewYaw), pitch = LF(b, player + kViewPitch);
    const bool stick = sx * sx + sy * sy > 0.2f * 0.2f;
    // (only with the mouse as the last device: a shot's kick also moves the view)
    const bool moved = l.have_last && pdz::mouse::MouseIsLastDevice() &&
                       (std::fabs(yaw - l.last_yaw) > 0.05f || std::fabs(pitch - l.last_pitch) > 0.05f);
    if (stick || moved)
    {
      l.cancelled = true;
      if (LogOn())
      {
        REXLOG_INFO("pdz_cover_aim: lean {}: the player aims ({}): steering off for this lean", l.count,
                    stick ? fmt::format("look stick {:+.2f} {:+.2f}", sx, sy) : std::string("the view moved: the mouse"));
      }
    }
  }
  if (l.cancelled)
  {
    return 0;
  }
  l.steered = true;
  return 1;
}

// A1, at 82500F48 (after either branch wrote the view): the view the hold left, to see the next frame's mouse.
void PdzCoverKeepAimAfterHold_Tue01Dec(PPCRegister &r31)
{
  Lean &l = g_lean;
  if (!l.active || r31.u32 != l.player)
  {
    return;
  }
  uint8_t *b = Base();
  l.last_yaw = LF(b, r31.u32 + kViewYaw);
  l.last_pitch = LF(b, r31.u32 + kViewPitch);
  l.have_last = true;
}

// A1, after the player's auto-aim update (aim_assist.cpp's sub_824EF078 hook): the crosshair line against the held
// point (the measurement), and the bend held off while the view steers. True = drop the bend.
bool PdzCoverKeepAimAfterAim_Tue01Dec(uint8_t *base, uint32_t player, uint32_t autoaim)
{
  Lean &l = g_lean;
  Anchor &an = g_anchor;
  bool back_hold = false;
  if ((an.valid || an.measure) && player == an.player)
  {
    const uint32_t st = L32(base, player + kState), pv = L32(base, player + kPrevState);
    const uint32_t input = L32(base, player + kInputBlock);
    const float sx = Ptr(input) ? LF(base, input + kLookX) : 0.0f, sy = Ptr(input) ? LF(base, input + kLookY) : 0.0f;
    const float yaw = LF(base, player + kViewYaw), pitch = LF(base, player + kViewPitch);
    const bool steering_now = (l.active && !l.measured && !l.cancelled) || (an.back_active && !an.back_cancelled);
    const bool mouse = an.have_last && !steering_now && pdz::mouse::MouseIsLastDevice() &&
                       (std::fabs(yaw - an.last_yaw) > 0.05f || std::fabs(pitch - an.last_pitch) > 0.05f);
    an.last_yaw = yaw;
    an.last_pitch = pitch;
    an.have_last = true;
    if (st == 0 || st == 1 || st == 5)
    {
      DropAnchor(st == 5 ? "Jo left cover" : "out of cover");
    }
    else if (sx * sx + sy * sy > 0.2f * 0.2f || mouse)
    {
      DropAnchor(mouse ? "the mouse moved the view (a new point at the next pop-out)"
                       : "the look stick moved (a new point at the next pop-out)");
    }
    else
    {
      const uint32_t views = L32(base, kViews);
      const V3 cam = Ptr(views) ? LV(base, views + 948) : LV(base, autoaim + kAimEye);
      const float err = AngleDeg(Sub(LV(base, autoaim + kAimPoint), cam), Sub(an.first, cam));
      // resting in cover with nothing steering: the view should not turn (a re-pose, recoil recovery, ...)
      if (st == 3 && pv == 3 && !an.back_active && !steering_now)
      {
        if (an.rest_have)
        {
          an.rest_turn += std::fabs(yaw - an.rest_yaw) + std::fabs(pitch - an.rest_pitch);
        }
        an.rest_yaw = yaw;
        an.rest_pitch = pitch;
        an.rest_have = true;
      }
      else
      {
        an.rest_have = false;
      }
      if (l.active && l.measured && an.out_err < 0.0f && an.out_err > -1.5f)
      {
        an.out_err = err; // (against the FIRST point, whatever this lean captured)
      }
      // the lean-back is over: back in cover, the blend done
      if (an.back_active && st == 3 && LF(base, player + kBlendTimer) <= 0.0f)
      {
        an.back_active = false;
        if (an.valid && AnchorLine())
        {
          REXLOG_INFO("pdz_cover: ANCHOR duck-back {} at shoulder {} ({}): {}; the crosshair {:.2f} deg off the anchor "
                      "once back in cover (end of the lean-out: {:.2f} deg)",
                      an.cycles, EndName(an.end), LF(base, player + kStance) < 0.0f ? "crouched" : "standing",
                      an.back_cancelled ? "the player aimed (not steered)"
                                        : an.back_steered ? "steered at the anchor" : "NOT steered",
                      err, an.out_err);
        }
        if (LogOn())
        {
          REXLOG_INFO("pdz_cover_aim: cycle {} (anchor ON, shoulder {}): crosshair off the first point {:.3f} deg at the end of the "
                      "lean-out, {:.3f} deg settled back in cover ({}); the view turned {:.3f} deg while resting in "
                      "cover before this pop-out",
                      an.cycles, EndName(an.end), an.out_err, err,
                      an.back_steered ? "the lean-back steered at the anchor" : "the lean-back kept its direction",
                      an.rest_turn);
        }
      }
      else if (!an.valid && an.measure && st == 3 && pv == 3 && LF(base, player + kBlendTimer) <= 0.0f && LogOn() &&
               an.out_err >= 0.0f)
      {
        // the switch off: the line once Jo is back and settled in cover
        REXLOG_INFO("pdz_cover_aim: cycle {} (anchor off, shoulder {}): crosshair off the first point {:.3f} deg at the end of the "
                    "lean-out, {:.3f} deg back in cover; the view turned {:.3f} deg while resting in cover before this "
                    "pop-out", an.cycles, EndName(an.end), an.out_err, err, an.rest_turn);
        an.out_err = -2.0f;
      }
      back_hold = an.back_active && an.valid && !an.back_cancelled;
    }
  }
  if (!l.active || player != l.player)
  {
    return back_hold; // the lean-back steered at the anchor: no auto-aim bend either
  }
  const uint32_t state = L32(base, player + kState), prev = L32(base, player + kPrevState);
  const float timer = LF(base, player + kBlendTimer), zoom = LF(base, player + kZoom);
  const uint32_t frame = L32(base, kFrameCounter);
  // the crosshair on the screen: the rendered camera (the first view of 82D69048, +948) towards the crosshair's far
  // point (+0x4C, 250 m out along the camera's view) against the camera towards the point (the aim's eye +0x40 sits
  // ~0.4 m from the cover camera: not the line the shot takes)
  const V3 eye = LV(base, autoaim + kAimEye), aim = LV(base, autoaim + kAimPoint);
  const uint32_t views = L32(base, kViews);
  const V3 cam = Ptr(views) ? LV(base, views + 948) : eye;
  const float err = l.have_point ? AngleDeg(Sub(aim, cam), Sub(l.point, cam)) : -1.0f;

  const uint32_t tgt = L32(base, autoaim + kAimTarget);
  const bool bent = tgt && (LF(base, autoaim + kReticle) != LF(base, autoaim + kAimReticle) ||
                            LF(base, autoaim + kReticle + 4) != LF(base, autoaim + kAimReticle + 4));
  if (bent && l.assist.empty())
  {
    l.assist = fmt::format("Rare's auto-aim had target {:08X} (bend {:+.3f} {:+.3f} screen units){}", tgt,
                           LF(base, autoaim + kReticle) - LF(base, autoaim + kAimReticle),
                           LF(base, autoaim + kReticle + 4) - LF(base, autoaim + kAimReticle + 4),
                           KeepOn() && l.have_point && !l.cancelled ? ": held off (the captured point wins)" : ": left on");
  }
  const bool lean_over = state == 0 || state == 3 || state == 5 || (state == 2 && L32(base, player + kTarget) == 3);
  if (!l.popped && state == 4)
  {
    l.popped = true;
    l.pop_frame = frame;
    l.err_pop = err;
  }
  // the end of the lean: out, the blend over and the zoom settled (or 0.6 s after the pop-out)
  const bool settled = l.popped && prev == 4 && timer <= 0.0f && std::fabs(zoom - l.zoom_last) < 1e-4f;
  const bool late = l.popped && std::chrono::steady_clock::now() - l.at > std::chrono::milliseconds(900);
  l.zoom_last = zoom;
  if (!l.measured && (settled || late || lean_over))
  {
    l.measured = true;
    l.end_frame = frame;
    l.err_end = err;
    if (LogOn())
    {
      const uint32_t side = L32(base, player + kSide), type = L32(base, player + kType);
      const bool crouched = LF(base, player + kStance) < 0.0f;
      const uint32_t gun = L32(base, player + kMainGun);
      const uint32_t params = Ptr(gun) ? L32(base, gun + kGunParams) : 0;
      REXLOG_INFO("pdz_cover_aim: lean {} ({}): {} | target {} | shoulder {} | {} | {} | cover type {:#x} | {} | weapon "
                  "type {} | crosshair off the point: {} at the pop-out frame (+{} frames), {} at the end of the lean (+{} "
                  "frames{}){} | {} | {}",
                  l.count, KeepOn() ? "keep aim point ON" : "keep aim point off", l.which,
                  l.have_point ? fmt::format("{:.1f} m (Rare's ray {:.1f} m, bullets' ray {:.1f} m)", l.held_m, l.rare_m, l.bullet_m)
                               : fmt::format("none (Rare's ray {:.1f} m, bullets' ray {:.1f} m)", l.rare_m, l.bullet_m),
                  EndName(l.end), PositionName(l.end == 1 ? ((type & 0x18) && !crouched ? 0x08u : 0x01u) : l.end == 2 ? ((type & 0x18) && !crouched ? 0x10u : 0x02u) : 0x04u, type, crouched), crouched ? "crouched" : "standing", type,
                  zoom > 0.0f ? fmt::format("scoped (zoom {:.2f})", zoom) : std::string("not scoped"),
                  Ptr(params) ? int32_t(L32(base, params + kParamsType)) : -1,
                  l.err_pop >= 0.0f ? fmt::format("{:.2f} deg", l.err_pop) : std::string("-"), l.pop_frame - l.frame,
                  err >= 0.0f ? fmt::format("{:.2f} deg", err) : std::string("-"), frame - l.frame,
                  settled ? "" : late ? ", by time" : ", the lean ended",
                  l.shots ? fmt::format(" | {} shot(s) in the lean, passing the point by: {}", l.shots, l.shot_text) : std::string(), l.cancelled ? "the player aimed during it" : l.steered ? "Rare's steering ran" : "not steered",
                  l.assist.empty() ? "no auto-aim bend" : l.assist);
    }
  }
  if (l.measured && (lean_over || frame - l.end_frame > 2))
  {
    l.active = false;
  }
  // the bend held off from the capture to the end of the lean (the queued shot fires on the pop-out frame)
  return KeepOn() && l.have_point && !l.cancelled && !l.measured;
}

// A1: one hitscan shot (ai_behaviour_debug.cpp's sub_8223FC00 hook, before Rare's: r3 the shooter, r5 &origin, r6
// &aim point), log only: how far Jo's shot line passes the captured point during a lean. (Measured Tue 1 Dec night:
// Rare's shot goes along the camera's crosshair line, so a crosshair on the point is a shot through it; no correction.)
void PdzCoverKeepAimShot_Tue01Dec(uint8_t *base, uint32_t shooter, uint32_t origin_p, uint32_t aim_p)
{
  Lean &l = g_lean;
  if (!l.active || !l.have_point || l.measured || !LogOn() || !Ptr(origin_p) || !Ptr(aim_p))
  {
    return;
  }
  const uint32_t player = l.player;
  if (shooter != player && !(Ptr(shooter) && L32(base, shooter + 0x5C) == player))
  {
    return;
  }
  const V3 o = LV(base, origin_p), a = LV(base, aim_p);
  const V3 to_a = Sub(a, o), to_p = Sub(l.point, o);
  const float lp = Len(to_p);
  if (!(Len(to_a) > 1.0f) || !(lp > 1.0f))
  {
    return;
  }
  ++l.shots;
  if (l.shot_text.size() < 200)
  {
    l.shot_text += fmt::format("{}{:.0f} cm", l.shot_text.empty() ? "" : ", ", lp * std::sin(AngleDeg(to_a, to_p) * 0.0174533f));
  }
}
// ======================================================================================================================
// A2 diagnosis (log only, pdz_cover_fire_log_Tue01Dec): the gun's fire step, sub_82587A68 at 82587B7C, after the two
// inputs were read: r31 = the trigger past 0.8 and the hand free (fire now), r29 = the owner's action 1 (vcall +484,
// r4 = 1), r27 = the hand's lock test, r28 = the owner, r30 = the gun (its fire mode object at +0x500). Player 1 only,
// on frames with either input or for 1.5 s after one, at most 400 lines.
// ======================================================================================================================
REXCVAR_DEFINE_BOOL(pdz_cover_fire_log_Tue01Dec, false, "Debug",
                    "Log only: the gun's fire step for player 1 (both trigger inputs, the fire mode object, the cover "
                    "state, the pad's held / pressed bits) on frames with input and for 1.5 s after")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

void PdzCoverFireStepLog_Tue01Dec(PPCRegister &r27, PPCRegister &r28, PPCRegister &r29, PPCRegister &r30, PPCRegister &r31)
{
  if (!REXCVAR_GET(pdz_cover_fire_log_Tue01Dec))
  {
    return;
  }
  uint8_t *b = Base();
  const uint32_t player = r28.u32;
  if (!SoloPlayerOne(b, player) || !Ptr(r30.u32))
  {
    return;
  }
  static uint32_t lines = 0, last_input_frame = 0;
  const uint32_t frame = L32(b, kFrameCounter);
  const bool fire = (r31.u32 & 0xFF) != 0, alt = (r29.u32 & 0xFF) != 0;
  const uint32_t input = L32(b, player + kInputBlock);
  const uint32_t held_p = Ptr(input) ? L32(b, input + 0x718) : 0, pressed_p = Ptr(input) ? L32(b, input + 0x720) : 0;
  const uint32_t held = Ptr(held_p) ? L32(b, held_p) : 0, pressed = Ptr(pressed_p) ? L32(b, pressed_p) : 0;
  if (fire || alt || ((held | pressed) & 3u))
  {
    last_input_frame = frame;
  }
  if (frame - last_input_frame > 40 || lines >= 8000)
  {
    return;
  }
  ++lines;
  const uint32_t mode = L32(b, r30.u32 + 0x500);
  const uint32_t params = L32(b, r30.u32 + kGunParams);
  // (Wed 2 Dec evening, Part 2) the fire object's fields Rare's dispatch reads: +4 state, +8 queued, +24 mode switched,
  // +32 (2 = action 1 zooms), +45 press latch, +46 action-1 latch, +52
  REXLOG_INFO("pdz_cover_fire: frame {} gun {:08X} (type {}, hand {}) fire-now {} action1 {} lock {} | mode {:08X} (vtable "
              "{:08X}, +40 {}, state {} +8 {} +24 {} +32 {} +45 {} +46 {} +52 {}) | cover state {} target {} zoom {:.2f} | "
              "held {:08X} pressed {:08X} | ammo {} charge {:.2f}",
              frame, r30.u32, Ptr(params) ? int32_t(L32(b, params + kParamsType)) : -1, L32(b, r30.u32 + 0x4C4), fire ? 1 : 0,
              alt ? 1 : 0, r27.u32 & 0xFF, mode, Ptr(mode) ? L32(b, mode) : 0, Ptr(mode) ? int32_t(L32(b, mode + 40)) : 0,
              Ptr(mode) ? int32_t(L32(b, mode + 4)) : -1, Ptr(mode) ? int32_t(L32(b, mode + 8)) : -1,
              Ptr(mode) ? int32_t(L32(b, mode + 24)) : -1, Ptr(mode) ? int32_t(L32(b, mode + 32)) : -1,
              Ptr(mode) ? int(b[mode + 45]) : -1, Ptr(mode) ? int(b[mode + 46]) : -1, Ptr(mode) ? int(b[mode + 52]) : -1,
              L32(b, player + kState), L32(b, player + kTarget), LF(b, player + kZoom), held, pressed,
              int32_t(L32(b, r30.u32 + 0x524)), LF(b, r30.u32 + 0x554));
}
