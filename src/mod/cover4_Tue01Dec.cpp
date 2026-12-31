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
#include "snap_aim_Sat19Dec.h" // (Sat 19 Dec) snap aim from cover: CoverPoint

REXCVAR_DEFINE_BOOL(pdz_cover_keep_aim_point_Tue01Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets false)
                    "Cover: when Jo leans out (LT, or a tap of RT) the crosshair stays on the point it was on in cover "
                    "(a lantern, a guard), while the camera slides out with her, scoped or not. Moving the look stick "
                    "or the mouse during the lean takes over at once. Nothing under the crosshair (the sky): the view "
                    "keeps its direction. false = as before this switch (with pdz_cover_look_in_leans_Tue01Dec on the "
                    "view keeps its direction; off, Rare's own hold, which ignores characters)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_aim_anchor_Wed02Dec, true, "Gameplay", // (Wed 30 Dec, 2.0: Restored's value is the default; Original sets false)
                    "Cover (needs pdz_cover_keep_aim_point_Tue01Dec): repeated pop-outs keep the SAME point: the first "
                    "pop-out's point is kept for the stay and Jo's camera is steered at it on the duck back too, so "
                    "tapping fire again and again never walks the crosshair away. The stick or the mouse picks a new "
                    "point. false = each pop-out captures where the view points (the aim could drift a little per cycle)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Fri 18 Dec night, item I, the owner: "crosshair on a guard's head, popped out to the left, the shot sailed straight past him") The point
// a pop-out keeps was the first thing Rare's world ray or the bullets' ray met: a bush's hull or the cover's own edge, nearer
// than the guard the player sees. From the shoulder that nearer point lies in another direction. With this on, the point is: with
// a RED crosshair, where the crosshair's line passes the guard himself; otherwise where what is DRAWN under the crosshair is (Rare's depth).
// (Sat 19 Dec, cover round A, part 2; the owner: aimed at a LANTERN from cover, popped out, the crosshair ended on the door frame; aimed at a
// thin piece of debris, popped out, the crosshair moved off it.) His logs: the switch was OFF after a restart ("the point 7.7 m away
// (Rare's world ray)": the wall behind the lantern, which no ray hits), and with it on the one centre pixel fell in the gap beside the
// debris ("39.0 m away"). Now: ON by default; the depth is read over a small area at the crosshair's centre and the NEAREST surface
// there counts (never nearer than 2.5 m: Jo and her own cover); and what is drawn NEARER than the rays' hit counts too (a lantern or
// a strip no ray hits), not only what is farther.
// (Sun 20 Dec, B1) THE CAUSE of every "fire from cover is off" report. Measured at the Datacore lens, Rare's code as it is against ours, 60
// fps, 120 fps and path tracing with frame generation, a tap / a held pull / a pull with the look stick pushed 0.5: Rare's own hold ends
// 0.09 deg off the point with the shot 1-3 cm off it in EVERY case, because it leaves the look stick alone for the 0.2 s of the lean. Our
// pdz_cover_look_in_leans_Tue01Dec gave the stick back during the lean: 3.0-4.5 deg off and shots 38-48 cm off as soon as the stick was not
// centred, at every frame rate; the keep-aim point, the anchor and the rest were repairs on top of that. With this switch Rare's hold
// runs for the lean out and the lean back, for Jo, whatever those switches say. The stick works again the moment she is out.
// (Sun 20 Dec night, A1; the owner 23:23: "it works perfectly in the original game, I don't just want to bolt fixes on") Measured at his Bridge
// temple spot (-12488 160 6877), stick still, 10 LT pop-outs: with our cover-aim switches all off (Rare's code) each pop-out turns the view
// +2.1 deg out and -2.1 deg back, net 0; with his settings (look in leans, keep aim point, anchor, queued fire, snappy, and the hold below)
// every cycle left -3.0 deg: his drift. Alone: look in leans kept the first turn (+2.1) for good; the kept aim point left +0.1..0.2 a
// cycle; queued fire and snappy alone: net 0. So with this switch the lean is Rare's own code again: the look stick during leans, the kept
// aim point, the anchor and the Sun 20 Dec hold do not run, whatever the settings file says. Snap aim from cover only writes its target
// into Rare's held point (Rare's steering does the rest). Queued fire (a tap fires) and snappy keep their own switches: neither turns the view.
REXCVAR_DEFINE_BOOL(pdz_cover_aim_rare_Sun20Dec, true, "Gameplay",
                    "Cover: leaning out and back uses Rare's own aim code, exactly as the original game: the crosshair is held on its point during "
                    "the lean and comes back where it was, every time. Our older lean changes (the look stick during leans, the kept aim point, "
                    "the cover anchor, the Sun 20 Dec hold) do not run. false = those switches as set (they made the aim drift about 3 degrees "
                    "per pop-out)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Mon 21 Dec, fix job, item 1; the owner 12:37 / 12:39 on f63: "aim from cover still not fixed", "snap aim from cover is dead")
// 1b, the dead snap: with pdz_cover_aim_rare_Sun20Dec on, the capture hook below returned before the snap was asked (its gate listed the
//   older lean switches only), so no "COVER SNAP" line ever followed a press. Now, at Rare's capture for a lean-out, the snap's enemy
//   point is written as the point Rare's lean holds: ONE step at the start of the pop-out; everything after it is Rare's code.
// 1a, his marks 582-584 (Outpost, Jo entered from (2893 556 -4884), view yaw 5.9 pitch 0.5): reproduced to the decimal on f63 (5.90 ->
//   6.92 out -> 3.90 back, pitch 0.50 / 0.92 / -0.32, ONCE; every later pop-out 3.90 -> 6.92 -> 3.90), and the SAME with every cover
//   switch of ours off (5.90 -> 6.81 -> 3.78) and in the Original preset with path tracing off (5.90 -> 6.91 -> 3.89). It is Rare's own
//   lean: in cover the crosshair line passes the cover's edge to a point 78.7 m away; when Jo is out Rare captures again along the view
//   and finds a wall 4.6-5.7 m away under the crosshair, and the lean back is steered at that near point. Nothing of ours differs from
//   Rare's path there, so there was nothing to remove. The same again with pdz_cover_aim_rare off too, at 60 fps (5.90 -> 6.87 -> 3.84).
//   pdz_cover_lean_keeps_point_Mon21Dec (it goes beyond Rare: ON in Restored gameplay, never in the Original preset) keeps the lean-out's
//   point for the lean back when the player has not aimed while out, so the view returns where it was (the owner's pass: within 0.3 deg).
// One "pdz_cover: LEAN" line per pop-out says which code ran, the view at the press / out / back, the snap's target and Rare's points.
REXCVAR_DEFINE_BOOL(pdz_cover_snap_rare_lean_Mon21Dec, true, "Gameplay",
                    "Snap aim from cover while the lean is Rare's own code (pdz_cover_aim_rare_Sun20Dec): at the start of a left-trigger "
                    "pop-out the enemy nearest the crosshair becomes the point Rare's lean holds the crosshair on. One step, then Rare's "
                    "code alone. false = no snap from cover (as f58 to f63)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_lean_keeps_point_Mon21Dec, true, "Gameplay",
                    "Cover, BEYOND Rare (false = Rare's own lean exactly; never applied in the Original gameplay preset): the point the "
                    "crosshair was on when Jo leaned out is kept for the "
                    "lean back too, unless the look stick, the mouse or a shot moved the view while she was out, so the view comes back "
                    "exactly where it was. Rare captures a new point once she is out; where a near wall is under the crosshair then, his "
                    "lean back ends a degree or two to the side (once; the original game does the same)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_lean_line_Mon21Dec, true, "Debug",
                    "Log: one 'pdz_cover: LEAN' line per pop-out from cover: which lean code ran, the view's yaw and pitch at the press, "
                    "out and back in cover, the snap's target or none, the distance of Rare's held point at each capture, the look stick")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_cover_look_in_leans_Tue01Dec);
REXCVAR_DECLARE(std::string, pdz_gameplay_preset_Wed02Dec);
REXCVAR_DEFINE_BOOL(pdz_cover_rare_hold_Sun20Dec, false, "Gameplay",
                    "Cover: while Jo leans out (and back), the crosshair is held on the point it was on by Rare's own code, as in the original; "
                    "the look stick takes over as soon as she is out. false = the look stick also moves the view during the lean (our change of "
                    "1 Dec, which made the first shot miss)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_rare_hold_drawn_Sun20Dec, false, "Gameplay",
                    "Cover, with pdz_cover_rare_hold_Sun20Dec: when what is DRAWN at the crosshair's centre is more than 0.5 m nearer or farther than "
                    "the point Rare's ray found, Rare's code holds the crosshair on what is drawn. false = Rare's own point")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_aim_drawn_Fri18Dec, true, "Gameplay",
                    "Cover (needs pdz_cover_keep_aim_point_Tue01Dec): leaning out keeps the crosshair on what the player SEES under it: "
                    "the enemy when the crosshair is red, else what is drawn there (the nearest surface in a small area at the "
                    "crosshair's centre). Off = the first thing a ray meets, which can be an unseen hull, or the wall behind a lantern "
                    "no ray hits")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_aim_drawn_area_px_Sat19Dec, 6.0, "Gameplay",
                      "Cover, pdz_cover_aim_drawn_Fri18Dec: the depth is read this many pixels (of a 1280x720 picture) each way from the "
                      "crosshair's centre and the nearest surface there counts, so a thin object beside the centre pixel is still "
                      "taken. 0 = the centre pixel only (as before)")
    .range(0.0, 10.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_aim_drawn_nearer_Sat19Dec, true, "Gameplay",
                    "Cover, pdz_cover_aim_drawn_Fri18Dec: what is drawn under the crosshair also counts when it is NEARER than what the "
                    "rays hit (a lantern or thin debris that no ray hits), from 2.5 m away. false = only when it is farther (as before)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_shot_waits_for_aim_Sat19Dec, true, "Gameplay",
                    "Cover: the shot queued for the pop-out leaves once the crosshair is on the lean's point (within "
                    "pdz_cover_shot_on_point_deg_Sat19Dec), at most 0.25 s after Jo is out. false = on the first frame she is out")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_cover_shot_on_point_deg_Sat19Dec, 0.3, "Gameplay",
                      "Cover, pdz_cover_shot_waits_for_aim_Sat19Dec: how close (degrees) the crosshair must be to the lean's point")
    .range(0.05, 5.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace pdz::native::fx
{
  float CrosshairDrawnCm();     // (native_fx_Tue01Dec.cpp) cm along the view, -1 = nothing / not known: the centre pixel
  float CrosshairDrawnNearCm(); // the nearest surface in the small area round it that is at least 2.5 m away, -1 = none
}
int PdzCoverDrawnAreaPx_Sat19Dec() { return int(std::lround(std::clamp(double(REXCVAR_GET(pdz_cover_aim_drawn_area_px_Sat19Dec)), 0.0, 10.0))); }
REX_EXTERN(sub_8254E1C0); // Rare's crosshair colour (viewer, object under the crosshair) -> 0 / 1 red / 2 green
REXCVAR_DEFINE_DOUBLE(pdz_cover_keep_aim_range_m_Tue01Dec, 150.0, "Gameplay",
                      "Advanced: pdz_cover_keep_aim_point_Tue01Dec looks this far (m) for the point under the crosshair")
    .range(10.0, 500.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_aim_log_Tue01Dec, false, "Debug",
                    "Log only: one 'pdz_cover_aim:' block per pop-out from cover (the point captured, which ray, the "
                    "shoulder, stance, cover type, scope, aim assist, and the crosshair's angle off the point at the "
                    "pop-out frame and at the end of the lean)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
bool PdzCoverDrawnDepthWanted_Fri18Dec() { return REXCVAR_GET(pdz_cover_aim_drawn_Fri18Dec) || REXCVAR_GET(pdz_cover_aim_log_Tue01Dec); }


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
  bool AimRare() { return REXCVAR_GET(pdz_cover_aim_rare_Sun20Dec); }
  bool RareHold() { return REXCVAR_GET(pdz_cover_rare_hold_Sun20Dec) && !AimRare(); }
  bool KeepOn() { return REXCVAR_GET(pdz_cover_keep_aim_point_Tue01Dec) && !RareHold() && !AimRare(); }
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
    uint32_t hold_frames = 0, steer_frames = 0; // (Sat 19 Dec) the lean's hold frames, and those Rare's steering ran on
    bool have_point = false;  // something under the crosshair within range
    bool popped = false, measured = false;
    uint32_t player = 0, camera = 0, frame = 0;
    V3 point{}, origin{};
    float rare_m = -1.0f, bullet_m = -1.0f, held_m = -1.0f;
    std::string which;
    float last_yaw = 0.0f, last_pitch = 0.0f;
    bool have_last = false;
    float err_pop = -1.0f, err_end = -1.0f, zoom_last = 0.0f;
    uint32_t end = 0; // 1b: Rare's pose end at the capture
    uint32_t shots = 0;
    std::string shot_text;
    uint32_t pop_frame = 0, end_frame = 0;
    uint32_t guard = 0; // (item I) the enemy under the red crosshair at the capture
    std::string drawn_text; // (Sat 19 Dec) what the depth said at the capture, for the lean-out line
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

// (Sat 19 Dec, snap aim round 5) the bullets' ray for the snap from cover, when Rare's depth has no answer about an enemy.
static bool SnapCoverRay(PPCContext &ctx, uint8_t *base, const float from[3], const float to[3], float hit[3])
{
  V3 at{};
  if (!BulletRay(ctx, base, V3{from[0], from[1], from[2]}, V3{to[0], to[1], to[2]}, at))
  {
    return false;
  }
  hit[0] = at.x, hit[1] = at.y, hit[2] = at.z;
  return true;
}

// ======================================================================================================================
// (Mon 21 Dec, fix job, item 1) One pop-out as it ran: the snap's one step at its start, the optional kept point, and one line.
// ======================================================================================================================
namespace
{
  struct PopOut
  {
    bool active = false;
    uint32_t player = 0, count = 0;
    bool rare_code = false; // pdz_cover_aim_rare_Sun20Dec at the press: the lean is Rare's own code
    std::string code;       // which lean code, in words
    float yaw_press = 0, pitch_press = 0, yaw_out = 0, pitch_out = 0, yaw_back0 = 0, pitch_back0 = 0;
    bool out_seen = false, back_started = false, aimed_out = false;
    bool out4 = false;                 // Jo's first frame fully out (state 4) is in the hold's record too: the lean's last step lands on it
    float m_press = -1, m_out = -1, m_back = -1; // Rare's own point at each capture, m (-1 = his ray met nothing: the far point)
    bool have_out = false, have_back = false;
    bool snap = false, kept = false;
    std::string snap_text;
    V3 point{};                                   // the point held from the press: Rare's, or the snap's enemy
    float hold_yaw = 0, hold_pitch = 0;           // the view after the newest frame of the camera hold
    bool have_hold = false;
    uint32_t hold_frames = 0, forced_frames = 0;  // frames of the camera hold; those our look-in-leans sent down the stick's branch
    uint32_t hold_frame = 0xFFFFFFFFu;            // the game frame of the newest hold frame (82500F48 is passed on EVERY frame in cover)
    float stick_lean = 0, stick_out = 0;          // the look stick's largest push during the leans / while out
    uint32_t track_frames = 0;                    // (Mon 28 Dec) frames the look stick moved the held point on, and by how much
    float track_yaw = 0, track_pitch = 0;
  };
  PopOut g_pop;
  float Wrap(float d) { return d > 180.0f ? d - 360.0f : d < -180.0f ? d + 360.0f : d; }
  float LookStick(const uint8_t *b, uint32_t player)
  {
    const uint32_t input = L32(b, player + kInputBlock);
    if (!Ptr(input))
    {
      return 0.0f;
    }
    const float sx = LF(b, input + kLookX), sy = LF(b, input + kLookY);
    return std::sqrt(sx * sx + sy * sy);
  }
  std::string Metres(bool have, float m)
  {
    return !have ? std::string("-") : m < 0.0f ? std::string("nothing (his far point)") : fmt::format("{:.1f} m", m);
  }
  // The line, and the pop-out is over. how = nullptr: Jo is back and settled in cover.
  void PopOutLine(const uint8_t *base, const char *how)
  {
    PopOut &p = g_pop;
    if (!p.active)
    {
      return;
    }
    p.active = false;
    static uint32_t lines = 0;
    if (!REXCVAR_GET(pdz_cover_lean_line_Mon21Dec) || lines++ >= 4000)
    {
      return;
    }
    const float yaw = LF(base, p.player + kViewYaw), pitch = LF(base, p.player + kViewPitch);
    if (!p.out_seen && p.have_hold)
    {
      p.yaw_out = p.hold_yaw, p.pitch_out = p.hold_pitch, p.out_seen = true;
    }
    const float net = Wrap(yaw - p.yaw_press);
    std::string view = fmt::format("yaw {:.2f} at the press", p.yaw_press);
    if (p.out_seen)
    {
      view += fmt::format(", {:.2f} out ({:+.2f})", p.yaw_out, Wrap(p.yaw_out - p.yaw_press));
    }
    if (p.back_started && p.aimed_out)
    {
      view += fmt::format(", {:.2f} when the lean back began (the view moved while she was out: the stick, the mouse, a shot or Rare's aim assist)", p.yaw_back0);
    }
    if (how)
    {
      view += fmt::format(", {:.2f} now: {}", yaw, how);
    }
    else
    {
      view += fmt::format(", {:.2f} back in cover ({:+.2f}): net {:+.2f} deg", yaw, Wrap(yaw - (p.back_started ? p.yaw_back0 : p.yaw_out)), net);
    }
    // Rare's own step: no snap, nobody aimed, and the point he took once out is not the one he had at the press
    const bool rare_step = !how && p.rare_code && !p.snap && !p.kept && !p.aimed_out && std::fabs(net) > 0.3f && p.stick_lean < 0.2f && p.stick_out < 0.2f;
    REXLOG_INFO("pdz_cover: LEAN {} by {}: {} | pitch {:.2f} / {} / {:.2f} | snap: {} | Rare's point: {} at the press, {} once out, {} at the lean back{}{} | "
                "camera hold {} frames ({} on Rare's own branch, {} sent to the stick's branch by look in leans) | look stick at most {:.2f} in the leans, "
                "{:.2f} while out{}",
                p.count, p.code, view, p.pitch_press, p.out_seen ? fmt::format("{:.2f}", p.pitch_out) : std::string("-"), pitch,
                p.snap ? p.snap_text : std::string("none"), Metres(true, p.m_press), Metres(p.have_out, p.m_out), Metres(p.have_back, p.m_back),
                p.kept ? " (the point of the press kept for the lean back: pdz_cover_lean_keeps_point_Mon21Dec)" : "",
                rare_step ? " (RARE'S OWN STEP: once out, another surface was under the crosshair and Rare's code took it as the point)" : "",
                p.hold_frames, p.hold_frames - p.forced_frames, p.forced_frames, p.stick_lean, p.stick_out,
                p.track_frames ? fmt::format(" | the look stick moved the held point on {} frames of the leans, by {:+.2f} / {:+.2f} deg "
                                             "(pdz_cover_lean_tracks_Mon28Dec)", p.track_frames, p.track_yaw, p.track_pitch)
                               : std::string());
  }
  // At Rare's capture, after Rare's own ray (out_p = his hit, r3 = whether it hit). May replace the point (r3 = 1).
  void PopOutCapture(PPCContext &ctx, uint8_t *base, uint32_t player, V3 from, V3 to, uint32_t out_p)
  {
    PopOut &p = g_pop;
    const uint32_t state = L32(base, player + kState), prev = L32(base, player + kPrevState), target = L32(base, player + kTarget);
    const bool hit = (ctx.r3.u32 & 0xFF) != 0;
    const float m = hit ? Len(Sub(LV(base, out_p), from)) / 100.0f : -1.0f;
    const float yaw = LF(base, player + kViewYaw), pitch = LF(base, player + kViewPitch);
    const auto hold = [&](V3 at) {
      SF(base, out_p, at.x);
      SF(base, out_p + 4, at.y);
      SF(base, out_p + 8, at.z);
      ctx.r3.u64 = 1;
    };
    if (state == 2 && target == 4)
    {
      PopOutLine(base, "a new pop-out began");
      p = PopOut{.count = p.count + 1};
      p.active = true;
      p.player = player;
      p.rare_code = AimRare();
      {
        std::string on;
        const auto add = [&](bool v, const char *name) {
          if (v)
          {
            on += (on.empty() ? "" : ", ");
            on += name;
          }
        };
        add(REXCVAR_GET(pdz_cover_look_in_leans_Tue01Dec), "look in leans");
        add(REXCVAR_GET(pdz_cover_keep_aim_point_Tue01Dec), "kept aim point");
        add(REXCVAR_GET(pdz_cover_aim_anchor_Wed02Dec), "anchor");
        add(REXCVAR_GET(pdz_cover_rare_hold_Sun20Dec), "the Sun 20 Dec hold");
        p.code = p.rare_code ? fmt::format("RARE'S OWN lean code{}", on.empty() ? std::string() : fmt::format(" (on in the settings but NOT run: {})", on))
                             : (on.empty() ? std::string("RARE'S OWN lean code (pdz_cover_aim_rare_Sun20Dec off and none of our lean switches on)")
                                          : fmt::format("OUR older lean code ({})", on));
      }
      p.yaw_press = yaw, p.pitch_press = pitch;
      p.m_press = m;
      p.point = hit ? LV(base, out_p) : to;
      // 1b: the snap's one step. The enemy nearest the crosshair (picked as out of cover) becomes the point Rare's lean holds.
      const V3 d = Sub(to, from);
      const float dl = Len(d);
      if (p.rare_code && REXCVAR_GET(pdz_cover_snap_rare_lean_Mon21Dec) && dl > 1.0f)
      {
        const float f3[3] = {from.x, from.y, from.z}, d3[3] = {d.x / dl, d.y / dl, d.z / dl};
        float sp[3] = {};
        if (pdz::snap::CoverPoint(ctx, base, player, f3, d3, sp, &SnapCoverRay))
        {
          p.point = V3{sp[0], sp[1], sp[2]};
          hold(p.point);
          p.snap = true;
          p.snap_text = fmt::format("{} at {:.1f} m, {:.1f} deg off the crosshair at the press", pdz::snap::CoverWho(player),
                                    Len(Sub(p.point, from)) / 100.0f, AngleDeg(d, Sub(p.point, from)));
        }
      }
      return;
    }
    if (!p.active || p.player != player)
    {
      return;
    }
    if (state == 4 && prev == 2)
    {
      p.m_out = m, p.have_out = true; // (the end of the lean-out: Rare's capture from where she is now)
    }
    else if (state == 2 && target == 3 && prev == 4)
    {
      p.m_back = m, p.have_back = true;
      p.back_started = true;
      p.yaw_back0 = yaw, p.pitch_back0 = pitch;
      if (p.have_hold)
      {
        const float oy = p.hold_yaw, op = p.hold_pitch;
        p.yaw_out = oy, p.pitch_out = op, p.out_seen = true;
        p.aimed_out = std::fabs(Wrap(yaw - oy)) > 0.02f || std::fabs(pitch - op) > 0.02f;
      }
      // beyond Rare (Restored gameplay only): nobody aimed while she was out, so the lean back is steered at the point of the press
      if (p.rare_code && REXCVAR_GET(pdz_cover_lean_keeps_point_Mon21Dec) && REXCVAR_GET(pdz_gameplay_preset_Wed02Dec) != "original" &&
          p.have_hold && !p.aimed_out)
      {
        hold(p.point);
        p.kept = true;
      }
    }
    else if (state == 3 && prev == 2 && p.kept)
    {
      hold(p.point); // (the rest of the lean back's camera blend ends on the same point)
    }
  }
} // namespace

// (cover_round_Tue01Dec.cpp's hook before 82500C84, every frame of the cover camera's hold) forced = our look in leans sent it down the stick's branch
void PdzCoverPopOutHoldFrame_Mon21Dec(uint32_t player, bool forced)
{
  PopOut &p = g_pop;
  if (p.active && player == p.player)
  {
    p.hold_frame = L32(Base(), kFrameCounter);
    ++p.hold_frames;
    p.forced_frames += forced ? 1 : 0;
  }
}

static void LeanTrackCapture(const uint8_t *base); // (Mon 28 Dec, at the file's end)
// A1: Rare's capture ray at the start of a lean (r3 = &from, r4 = &to, r5 = &hit out, r6 = the player; r3 = hit).
REX_HOOK_RAW(sub_82505528)
{
  const uint32_t player = ctx.r6.u32, from_p = ctx.r3.u32, to_p = ctx.r4.u32, out_p = ctx.r5.u32;
  const bool capture = uint32_t(ctx.lr) == kCaptureCallReturn && SoloPlayerOne(base, player);
  const V3 from = capture ? LV(base, from_p) : V3{}, to = capture ? LV(base, to_p) : V3{};
  __imp__sub_82505528(ctx, base);
  if (capture)
  {
    LeanTrackCapture(base); // (Mon 28 Dec) the look stick does not move the point on a capture frame
    PopOutCapture(ctx, base, player, from, to, out_p); // (Mon 21 Dec) the snap's one step, the line's numbers
  }
  if (!capture || !(KeepOn() || RareHold() || LogOn()))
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
  bool seen = false; // (item I) the point comes from what is seen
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
    // (Fri 18 Dec night, item I) what the player sees under the crosshair: the enemy (red), else what is drawn
    float guard_m = -1.0f;
    // (Sat 19 Dec) the centre pixel, or the nearest surface in the small area round it when that is clearly nearer (a thin object
    // beside the centre pixel)
    const float drawn_mid = pdz::native::fx::CrosshairDrawnCm();
    const float drawn_near = PdzCoverDrawnAreaPx_Sat19Dec() > 0 ? pdz::native::fx::CrosshairDrawnNearCm() : -1.0f;
    const bool thin = drawn_near > 0.0f && (!(drawn_mid > 0.0f) || drawn_near < drawn_mid - std::max(30.0f, 0.03f * drawn_mid));
    const float drawn_cm = thin ? drawn_near : drawn_mid;
    {
      constexpr uint32_t kUnder = 0x1F34, kPosition = 48;
      const uint32_t under = L32(base, player + kUnder);
      if (Ptr(under))
      {
        rex::CallFrame frame(ctx);
        frame.ctx.r3.u64 = player;
        frame.ctx.r4.u64 = under;
        sub_8254E1C0(frame.ctx, base);
        if (frame.ctx.r3.u32 == 1)
        {
          const uint32_t owner = L32(base, under + 0x5C);
          const V3 at = LV(base, under + kPosition);
          const uint32_t who = Len(Sub(at, from)) > 1.0e5f && Ptr(owner) ? owner : under; // (a part of them: its owner)
          const V3 to_g = Sub(LV(base, who + kPosition), from);
          const float flat = dir0.x * dir0.x + dir0.z * dir0.z;
          const float t = flat > 0.05f * dl * dl ? (to_g.x * dir0.x + to_g.z * dir0.z) / flat * dl
                                                 : (to_g.x * dir0.x + to_g.y * dir0.y + to_g.z * dir0.z) / dl; // (looking steeply up or down)
          if (t > 100.0f && t <= range)
          {
            l.guard = who;
            guard_m = t / 100.0f;
          }
        }
      }
      const uint32_t views0 = L32(base, kViews);
      const V3 cam0 = Ptr(views0) ? LV(base, views0 + 948) : from;
      const float t_drawn = drawn_cm > 0.0f ? drawn_cm + ((cam0.x - from.x) * dir0.x + (cam0.y - from.y) * dir0.y + (cam0.z - from.z) * dir0.z) / dl : -1.0f;
      // what is drawn counts only when it is FARTHER than the ray's hit (an unseen hull stopped the ray). Nearer, the crosshair is on the
      // cover's own corner, a leaf or Jo, which the ray passes beside (measured at the Nightclub docks: the corner 1.6-2.2 m, the ray 2.7-8.3 m)
      // (Sat 19 Dec) and when it is NEARER than the ray's hit, from 2.5 m (Jo and her own cover's corner are nearer than that): a
      // lantern or a strip of debris that no ray hits, with the wall behind it held until now
      const bool farther = l.have_point && t_drawn > l.held_m * 100.0f + 30.0f;
      const bool nearer = REXCVAR_GET(pdz_cover_aim_drawn_nearer_Sat19Dec) && t_drawn >= 250.0f && (!l.have_point || t_drawn < l.held_m * 100.0f - 30.0f);
      const float t_seen = guard_m > 0.0f ? guard_m * 100.0f : (farther || nearer) ? t_drawn : -1.0f;
      l.drawn_text = fmt::format("drawn at the crosshair: centre pixel {:.1f} m, nearest in the area {:.1f} m; the rays' point {:.1f} m", drawn_mid / 100.0f,
                                 drawn_near / 100.0f, l.have_point ? l.held_m : -1.0f);
      if (LogOn())
      {
        REXLOG_INFO("pdz_cover_aim: pop-out {}: Rare's ray {:.1f} m, bullets' ray {:.1f} m, the enemy under the red crosshair {:.1f} m, drawn under the "
                    "crosshair {:.1f} m (centre pixel {:.1f} m, nearest in the area {:.1f} m); kept by the old rule: {:.1f} m; the new rule is {}", l.count,
                    l.rare_m, l.bullet_m, guard_m, t_drawn / 100.0f, drawn_mid / 100.0f, drawn_near / 100.0f, l.held_m,
                    REXCVAR_GET(pdz_cover_aim_drawn_Fri18Dec) ? "ON" : "off");
      }
      if (KeepOn() && REXCVAR_GET(pdz_cover_aim_drawn_Fri18Dec) && t_seen > 100.0f && t_seen <= range && !(an.valid && an.player == player && AnchorOn()))
      {
        l.have_point = true;
        l.point = V3{from.x + dir0.x / dl * t_seen, from.y + dir0.y / dl * t_seen, from.z + dir0.z / dl * t_seen};
        l.held_m = t_seen / 100.0f;
        l.which = guard_m > 0.0f ? "the enemy under the red crosshair"
                  : thin         ? "what is drawn at the crosshair: the nearest surface in the small area (a thin object beside the centre pixel)"
                  : nearer       ? "what is drawn under the crosshair (nearer than anything the rays hit)"
                                 : "what is drawn under the crosshair";
        seen = true;
      }
    }
    // (Sun 20 Dec, B1) Rare's hold, on what is drawn where his ray met something else (the centre pixel only, from 2.5 m)
    if (RareHold() && REXCVAR_GET(pdz_cover_rare_hold_drawn_Sun20Dec) && drawn_mid > 0.0f)
    {
      const uint32_t views1 = L32(base, kViews);
      const V3 cam1 = Ptr(views1) ? LV(base, views1 + 948) : from;
      const float t = drawn_mid + ((cam1.x - from.x) * dir0.x + (cam1.y - from.y) * dir0.y + (cam1.z - from.z) * dir0.z) / dl;
      if (t >= 250.0f && t <= range && (!l.have_point || std::fabs(t - l.held_m * 100.0f) > 50.0f))
      {
        l.have_point = true;
        l.point = V3{from.x + dir0.x / dl * t, from.y + dir0.y / dl * t, from.z + dir0.z / dl * t};
        l.which = fmt::format("what is drawn at the crosshair's centre (Rare's point was {:.1f} m away)", l.held_m);
        l.held_m = t / 100.0f;
        seen = true;
      }
    }
    // (Sat 19 Dec, snap aim from cover) the left trigger's pop-out ends ON the enemy nearest the crosshair: snap_aim_Sat19Dec.cpp
    // picks him as out of cover (cone, range, drawn in Rare's depth, cooldown, scoped rule) along this camera's crosshair line;
    // his point is the held point and the stay's NEW anchor (an older anchor is dropped), so the lean and the snap do not fight.
    if (KeepOn() || RareHold()) // (Mon 21 Dec: with Rare's own lean the snap's one step is PopOutCapture's, above)
    {
      const float f3[3] = {from.x, from.y, from.z}, d3[3] = {dir0.x / dl, dir0.y / dl, dir0.z / dl};
      float sp[3] = {};
      if (pdz::snap::CoverPoint(ctx, base, player, f3, d3, sp, &SnapCoverRay))
      {
        if (an.valid || an.measure)
        {
          DropAnchor("snap aim took a new target");
        }
        l.have_point = true;
        l.point = V3{sp[0], sp[1], sp[2]};
        l.held_m = Len(Sub(l.point, from)) / 100.0f;
        l.which = "snap aim: the enemy nearest the crosshair";
        seen = true; // (written to Rare's held point below)
      }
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
        REXLOG_INFO("pdz_cover: ANCHOR set: {}", l.drawn_text);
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
  if (seen)
  {
    SF(base, out_p, l.point.x);
    SF(base, out_p + 4, l.point.y);
    SF(base, out_p + 8, l.point.z);
    ctx.r3.u64 = 1;
  }
  else if (KeepOn() && use_bullet)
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

// (Sun 20 Dec night, A1) for cover_round_Tue01Dec.cpp: the lean is Rare's own code (B5's look in leans and its shoulder-swap keep do not run)
bool PdzCoverAimRare_Sun20Dec() { return AimRare(); }

// (Sun 20 Dec, B1) Rare's own hold for this frame of the cover camera's hold? Every frame of it passes here: the lean out, the lean back and
// the rest of their blend are Rare's; the swap to the other shoulder, the crouch toggle and the entry keep B5's free look.
bool PdzCoverRareHold_Sun20Dec(uint32_t player)
{
  static bool s_lean = false;
  if (!RareHold())
  {
    return false;
  }
  const uint8_t *b = Base();
  const uint32_t state = L32(b, player + kState);
  if (state == 2)
  {
    const uint32_t target = L32(b, player + kTarget);
    s_lean = target == 4 || (target == 3 && L32(b, player + kPrevState) == 4);
  }
  else if (state != 3 && state != 4)
  {
    s_lean = false;
  }
  return s_lean;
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
  ++l.hold_frames;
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
  ++l.steer_frames;
  return 1;
}

// (Sat 19 Dec, cover round A) may the shot queued for the pop-out leave now? True once the crosshair is on the lean's point (or
// there is no point to be on: nothing under the crosshair, the player aims himself, the lean is over). deg = the angle, -1 = no point.
bool PdzCoverShotMayLeave_Sat19Dec(uint8_t *base, uint32_t player, float &deg)
{
  deg = -1.0f;
  const Lean &l = g_lean;
  if (!KeepOn() || !l.active || l.player != player || !l.have_point || l.cancelled)
  {
    return true;
  }
  const uint32_t views = L32(base, kViews);
  if (!Ptr(views))
  {
    return true;
  }
  const V3 cam = LV(base, views + 948);
  deg = AngleDeg(Sub(LV(base, player + kAutoAim + kAimPoint), cam), Sub(l.point, cam));
  return !REXCVAR_GET(pdz_cover_shot_waits_for_aim_Sat19Dec) || !(deg > float(REXCVAR_GET(pdz_cover_shot_on_point_deg_Sat19Dec)));
}

// A1, at 82500F48 (after either branch wrote the view): the view the hold left, to see the next frame's mouse.
void PdzCoverKeepAimAfterHold_Tue01Dec(PPCRegister &r31)
{
  // (Mon 21 Dec) the view each frame of the HOLD left. This place is passed on every frame in cover, so only a frame the hold's own
  // test (82500C84, PdzCoverPopOutHoldFrame_Mon21Dec) was reached on counts: the view after it is the stick's, the mouse's or a shot's.
  // The first frame she is fully out counts too: the lean's last step is written on it, with the hold's test no longer reached.
  if (PopOut &p = g_pop; p.active && r31.u32 == p.player)
  {
    const uint8_t *pb = Base();
    const bool first_out = !p.back_started && !p.out4 && L32(pb, r31.u32 + kState) == 4;
    if (first_out || p.hold_frame == L32(pb, kFrameCounter))
    {
      p.hold_yaw = LF(pb, r31.u32 + kViewYaw);
      p.hold_pitch = LF(pb, r31.u32 + kViewPitch);
      p.have_hold = true;
      p.out4 = p.out4 || first_out;
    }
  }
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
  if (PopOut &p = g_pop; p.active && player == p.player) // (Mon 21 Dec) the pop-out's line: the look stick, and its end
  {
    const uint32_t st = L32(base, player + kState);
    const float stick = LookStick(base, player);
    if (st == 2)
    {
      p.stick_lean = std::max(p.stick_lean, stick);
    }
    else if (st == 4)
    {
      p.stick_out = std::max(p.stick_out, stick);
    }
    if (st == 0 || st == 1 || st == 5)
    {
      PopOutLine(base, p.back_started ? "Jo left cover during the lean back" : "Jo left cover while she was out");
    }
    else if (p.back_started && st == 3 && LF(base, player + kBlendTimer) <= 0.0f)
    {
      PopOutLine(base, nullptr);
    }
  }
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
    // (Sat 19 Dec) one always-on line per lean-out: was the view steered at the point on every frame, and where the crosshair ended
    if (KeepOn() && l.have_point && AnchorLine())
    {
      REXLOG_INFO("pdz_cover: ANCHOR lean-out {} at shoulder {}: {} ({} of {} frames); the crosshair {} off the point on the first frame out, {} "
                  "at the end of the lean-out; the point {:.1f} m away ({})",
                  l.count, EndName(l.end),
                  l.cancelled ? "the player aimed (look stick / mouse): steering stopped" : l.steer_frames == l.hold_frames && l.steer_frames ? "steered at the point on EVERY frame"
                                                                                           : l.steer_frames ? "steered on SOME frames only" : "NOT steered",
                  l.steer_frames, l.hold_frames, l.err_pop >= 0.0f ? fmt::format("{:.2f} deg", l.err_pop) : std::string("-"),
                  err >= 0.0f ? fmt::format("{:.2f} deg", err) : std::string("-"), l.held_m, l.which);
    }
    if (RareHold() && l.have_point && AnchorLine())
    {
      REXLOG_INFO("pdz_cover: RARE'S HOLD, lean-out {} at shoulder {}: the crosshair {} off the point on the first frame out, {} at the end of the "
                  "lean-out; the point {:.1f} m away ({}); {}", l.count, EndName(l.end), l.err_pop >= 0.0f ? fmt::format("{:.2f} deg", l.err_pop) : std::string("-"),
                  err >= 0.0f ? fmt::format("{:.2f} deg", err) : std::string("-"), l.held_m, l.which, l.drawn_text);
    }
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
static void LeanTrackShot(const uint8_t *base, uint32_t shooter, uint32_t origin_p, uint32_t aim_p); // (Mon 28 Dec, at the file's end; log only)
void PdzCoverKeepAimShot_Tue01Dec(uint8_t *base, uint32_t shooter, uint32_t origin_p, uint32_t aim_p)
{
  LeanTrackShot(base, shooter, origin_p, aim_p);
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
    if (Ptr(l.guard)) // (item I) how far to the side of the enemy's middle the shot's line goes
    {
      const V3 to_g = Sub(LV(base, l.guard + 48), o);
      const float flat = std::sqrt(to_a.x * to_a.x + to_a.z * to_a.z);
      l.shot_text += fmt::format(" (beside the enemy's middle: {:.0f} cm)", flat > 1.0f ? std::fabs(to_g.x * to_a.z - to_g.z * to_a.x) / flat : -1.0f);
    }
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

// ---- (Mon 28 Dec, the last job before 2.0, item 7; the owner: "her tracking left and right is stopping again as she leans in and out")
// Since Sun 20 Dec the lean is Rare's own code: for the 0.2 s of a lean out or a lean back the view is set every frame from the cover
// camera towards the point Rare holds (82500CE0-82500E0C), so what the look stick turned in that frame is thrown away: a player who follows
// a walking guard feels the tracking stop. Approved by the owner: while she leans, the stick MOVES the point Rare's lean holds.
//   - Rare's own look update (sub_825B3AC0, look_tuning.cpp's hook) still runs on every frame of the lean; what it turned the view by in
//     that frame (Rare's look model: his turn speed, acceleration, sensitivity, the cover's own scale) is noted here.
//   - On the next frame of Rare's hold the held point (+16 and +128 of the cover camera block, sub_825000E0's answer: Rare's capture
//     stores it at both, 82500BD0; a change of +16 alone did not reach the view) is turned about the cover
//     camera (+0x1C88) by exactly that yaw and pitch, at its own distance. Rare's hold then sets the view at it as always: the crosshair is
//     on the point, and the shot goes along the crosshair's line (Rare's own, untouched). Spread is not touched.
//   - Look stick at rest: nothing is written, the lean is byte for byte as before (a shot's kick and the aim assist are not the stick).
//   - Not when the held point is within 2 m of Jo's place in cover (the crosshair was on her own cover; 2 m is Rare's own measure for
//     "this is the cover wall"): seen from the cover camera a small turn of so near a point is a large one (measured: 2 deg became 7).
//   - Not on a frame Rare captured a point (the capture is along the view, which already has that frame's turn), not in the Original
//     gameplay preset, not with our older lean code (pdz_cover_aim_rare_Sun20Dec off).
REXCVAR_DEFINE_BOOL(pdz_cover_lean_tracks_Mon28Dec, true, "Gameplay",
                    "Cover, BEYOND Rare (never applied in the Original gameplay preset): while Jo leans out or back (about 0.2 s) the look "
                    "stick keeps turning the aim, at Rare's own turn speed: it moves the point Rare's lean holds the crosshair on, so "
                    "following a moving guard does not stop for the lean and the shot still goes where the crosshair is. Look stick at "
                    "rest: exactly as before. false = Rare's lean exactly (the stick does nothing during the lean)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_cover_lean_tracks_log_Mon28Dec, false, "Debug",
                    "Log: one 'pdz_cover: TRACK' line per frame of Rare's lean hold: the look stick, what Rare's look update turned the "
                    "view by, whether the held point was moved, the view")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace
{
  constexpr uint32_t kCoverCamera = 0x1C88; // the cover camera's place this frame (Rare's hold reads it into f28-f30)
  struct LeanTrack
  {
    uint32_t block_player = 0, block = 0, block_frame = 0xFFFFFFFFu; // sub_825000E0's answer this frame: the cover camera block
    uint32_t look_player = 0;
    float dyaw = 0, dpitch = 0;              // what Rare's look update turned the view by since the last frame of the hold, degrees
    uint32_t hold_frame = 0xFFFFFFFFu;       // the newest game frame Rare's hold ran on
    uint32_t capture_frame = 0xFFFFFFFFu;    // the newest game frame Rare captured a point on
  };
  LeanTrack g_track;
} // namespace
REX_EXTERN(__imp__sub_825000E0);
// The cover camera block of a player (r3): one call per frame of the cover update, before the hold.
REX_HOOK_RAW(sub_825000E0)
{
  const uint32_t player = ctx.r3.u32;
  __imp__sub_825000E0(ctx, base);
  if (player == L32(base, kPlayerOne))
  {
    g_track.block_player = player;
    g_track.block = ctx.r3.u32;
    g_track.block_frame = L32(base, kFrameCounter);
  }
}
// (look_tuning.cpp, after Rare's on-foot look update) what it turned the owner's view by, degrees
void PdzCoverLeanNoteLook_Mon28Dec(uint32_t owner, float dyaw, float dpitch)
{
  LeanTrack &t = g_track;
  if (owner != t.look_player)
  {
    t.look_player = owner;
    t.dyaw = t.dpitch = 0.0f;
  }
  t.dyaw += dyaw;
  t.dpitch += dpitch;
}
// (the capture hook above, on Rare's capture for Jo)
static void LeanTrackCapture(const uint8_t *base) { g_track.capture_frame = L32(base, kFrameCounter); }
// (cover_round_Tue01Dec.cpp's hook before 82500C84, every frame of the cover camera's hold) rare_hold = Rare's hold branch runs next
void PdzCoverLeanTrack_Mon28Dec(uint32_t player, bool rare_hold)
{
  LeanTrack &t = g_track;
  uint8_t *b = Base();
  const uint32_t frame = L32(b, kFrameCounter);
  const float dyaw = t.look_player == player ? t.dyaw : 0.0f, dpitch = t.look_player == player ? t.dpitch : 0.0f;
  t.dyaw = t.dpitch = 0.0f;
  if (!rare_hold)
  {
    return;
  }
  const uint32_t since = frame - t.hold_frame;
  t.hold_frame = frame;
  const bool log = REXCVAR_GET(pdz_cover_lean_tracks_log_Mon28Dec);
  const char *why = nullptr;
  float stick = 0.0f;
  if (since == 0)
  {
    return; // (the same game frame twice: nothing new)
  }
  if (since > 2)
  {
    why = "the first frame of this hold";
  }
  else if (t.capture_frame == frame)
  {
    why = "Rare captured a point on this frame";
  }
  else if (dyaw == 0.0f && dpitch == 0.0f)
  {
    why = "the look update turned nothing";
  }
  else if (!REXCVAR_GET(pdz_cover_lean_tracks_Mon28Dec))
  {
    why = "the switch is off";
  }
  else if (!AimRare() || REXCVAR_GET(pdz_gameplay_preset_Wed02Dec) == "original")
  {
    why = "not Rare's lean code, or the Original gameplay preset";
  }
  else if (!SoloPlayerOne(b, player) || t.block_frame != frame || t.block_player != player || !Ptr(t.block))
  {
    why = "not Jo alone, or no cover camera this frame";
  }
  else if (!((stick = LookStick(b, player)) > 0.0f))
  {
    why = "the look stick is at rest";
  }
  bool moved = false;
  if (!why)
  {
    const V3 cam = LV(b, player + kCoverCamera);
    const V3 v = Sub(LV(b, t.block + 128), cam);
    const float h = std::sqrt(v.x * v.x + v.z * v.z), d = std::sqrt(h * h + v.y * v.y);
    const float own = Len(Sub(LV(b, t.block + 128), LV(b, player + kCoverAnchor)));
    if (own < 200.0f || !(d > 1.0f))
    {
      // The point is within 2 m of Jo's own place in cover (Rare's own measure for "this is the cover wall", 82500B58): the crosshair was
      // on her own cover. From the cover camera a small turn of so near a point is a large one (measured: 2 deg became 7), so it is left alone.
      why = "the held point is within 2 m of Jo (her own cover)";
    }
    else if (std::isfinite(d) && std::isfinite(dyaw) && std::isfinite(dpitch))
    {
      // Rare's hold: yaw = the angle of (x, z) from +z, pitch = minus the rise (82500CE0-82500DF8); the view's fields are degrees
      const float k = 0.017453292f;
      const float yaw = std::atan2(v.x, v.z) + dyaw * k;
      const float pitch = std::clamp(-std::atan2(v.y, h) + dpitch * k, -1.5f, 1.5f);
      const V3 at{cam.x + d * std::sin(yaw) * std::cos(pitch), cam.y - d * std::sin(pitch), cam.z + d * std::cos(yaw) * std::cos(pitch)};
      // (Rare's capture stores the point twice, +16 and +128: 82500BD0. Measured: a change of +16 alone does not reach the view.)
      for (const uint32_t at_p : {t.block + 16, t.block + 128})
      {
        SF(b, at_p, at.x);
        SF(b, at_p + 4, at.y);
        SF(b, at_p + 8, at.z);
      }
      if (PopOut &p = g_pop; p.active && p.player == player)
      {
        p.point = at; // (the point kept for the lean back is the one the player moved)
        ++p.track_frames;
        p.track_yaw += dyaw;
        p.track_pitch += dpitch;
      }
      moved = true;
    }
    else
    {
      why = "no point to move";
    }
  }
  if (log)
  {
    static uint32_t lines = 0;
    if (lines++ < 6000)
    {
      REXLOG_INFO("pdz_cover: TRACK frame {} state {} -> {}: look stick {:.2f}, the look update turned {:+.3f} / {:+.3f} deg, view {:.3f} / {:.3f} "
                  "before the hold: {}",
                  frame, L32(b, player + kState), L32(b, player + kTarget), LookStick(b, player), dyaw, dpitch, LF(b, player + kViewYaw),
                  LF(b, player + kViewPitch), moved ? "the held point MOVED by it" : why);
    }
  }
}
// (log only, pdz_cover_lean_tracks_log_Mon28Dec) a shot by Jo on a frame of Rare's lean hold: the shot's line against the crosshair's line
// (the rendered camera towards the crosshair's far point) and against the point the lean holds
static void LeanTrackShot(const uint8_t *base, uint32_t shooter, uint32_t origin_p, uint32_t aim_p)
{
  if (!REXCVAR_GET(pdz_cover_lean_tracks_log_Mon28Dec) || !Ptr(origin_p) || !Ptr(aim_p))
  {
    return;
  }
  const LeanTrack &t = g_track;
  const uint32_t jo = L32(base, kPlayerOne);
  if (!Ptr(jo) || (shooter != jo && !(Ptr(shooter) && L32(base, shooter + 0x5C) == jo)))
  {
    return;
  }
  const uint32_t frame = L32(base, kFrameCounter);
  if (frame - t.hold_frame > 2 || !Ptr(t.block))
  {
    return;
  }
  const V3 o = LV(base, origin_p), a = LV(base, aim_p), point = LV(base, t.block + 128);
  const uint32_t views = L32(base, kViews);
  const V3 cam = Ptr(views) ? LV(base, views + 948) : o;
  const V3 cross = LV(base, jo + kAutoAim + kAimPoint);
  const float dp = Len(Sub(point, o)), dc = Len(Sub(point, cam));
  REXLOG_INFO("pdz_cover: TRACK SHOT frame {} (the hold's newest frame {}): the shot's line and the crosshair's line are {:.3f} deg apart | the held point is "
              "{:.1f} m away: the shot's line passes it by {:.1f} cm, the crosshair's line by {:.1f} cm | switch {}",
              frame, t.hold_frame, AngleDeg(Sub(a, o), Sub(cross, cam)), dp / 100.0f, dp * std::sin(AngleDeg(Sub(a, o), Sub(point, o)) * 0.0174533f),
              dc * std::sin(AngleDeg(Sub(cross, cam), Sub(point, cam)) * 0.0174533f), REXCVAR_GET(pdz_cover_lean_tracks_Mon28Dec) ? "on" : "off");
}
