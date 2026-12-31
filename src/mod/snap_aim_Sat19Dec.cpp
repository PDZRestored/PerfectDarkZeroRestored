// Snap aim, round 1 (Sat 19 Dec 2026). Title Update 3 addresses. The owner: "an optional pull LEFT TRIGGER to SNAP AIM. Frame
// generation is going to add some input lag that's unavoidable. It would mitigate it and keep the game fun to play. CALL OF
// DUTY STYLE, where it snaps to the enemy you're aiming CLOSEST to." A soft snap, not a lock-on.
//
// WHAT IT DOES. On the PRESS of the left trigger (the moment Rare's own aim / zoom input goes down: the player's input block
// +1756, the depth Rare's zoom routine 825AC408 reads; we only read it, the zoom and everything else the trigger does stay
// Rare's) it looks for a living ENEMY within a cone round the crosshair and within range who is DRAWN, picks the one nearest
// the crosshair by angle, and turns the view (player +0x1670 yaw / +0x1674 pitch, degrees, the fields the stick and the mouse
// turn) onto his chest over a short eased time. Then Rare's own aim assist carries on as always. Right-stick input during the
// turn cancels it. A cooldown from one snap to the next.
//
// WHO IS AN ENEMY: Rare's own answer. Every character of Rare's character list (82E454A0 +0x710 .. +0x714) that is a living
// NPC or player (class word +12: 33 / 2; 43 = dead) is asked through Rare's crosshair colour routine sub_8254E1C0(viewer,
// object): 1 = the red of an enemy, 2 = the green of a friend, 0 = neither (dead, hidden, civilians Rare does not paint red).
// Only 1 counts. This is NOT Rare's "what is under the crosshair" test: the routine is asked about each character in the cone.
//
// WHO IS VISIBLE: he is DRAWN there. Four points down his body (head, chest, hips, legs: Rare's own aim point on him, the point
// Rare's auto-aim bends shots to, and 35 cm above / 30 and 60 cm below it) go to the renderer every frame; at Rare's sun /
// ambient draw of the main view it projects them with that pass's own world-to-view matrix and the draw's c0, copies the one
// depth pixel under each (as the cover work of 18 Dec reads the crosshair's) and three frames later compares Rare's depth there
// with the point's own distance. A wall or a prop in front is nearer; nothing of him drawn there is farther. No collision ray
// is asked. It reads Rare's depth, so it works the same with path tracing on or off. Split screen: the halves are not read in
// this round, so there is no snap in split screen.
//
// SCOPES (the owner, 10:49; round 2, 11:43: "ALL the scope-less weapons zoom a tiny bit ... I just meant exclude the OBVIOUSLY
// SCOPED guns"). A gun is SCOPED when its strongest zoom in Rare's own zoom data (gun +860 its record, +32 / +36 its zoom
// amounts, as Rare's zoom routine reads them) magnifies x2.5 or more (pdz_snap_aim_scope_zoom_x_Sat19Dec): the P9P's scope is
// x5. With a scoped gun in hand there is no snap. The small zoom the left trigger gives every other gun (the player's live zoom
// +0x1A9C rises to about 0.16 = x1.19; it is not in the gun's record) never blocks or stops a snap: the live zoom counts only
// from the same x2.5 on. pdz_snap_aim_scoped_Sat19Dec true lifts both. Each gun's verdict is logged the first time it is in hand.
//
// FROM COVER (the owner, 11:48 / 11:49: "they use the SAME CROSSHAIR ... pick the target exactly as out of cover ... the pop-out keeps
// the crosshair exactly on that point (that is what our cover anchor is for)"). In cover the left trigger pops Jo out. At Rare's
// own capture for that lean-out (cover4_Tue01Dec.cpp, sub_82505528: the cover camera and its crosshair line) CoverPoint picks
// the enemy as out of cover (the cone round the crosshair line of the camera on screen, range, drawn in Rare's depth, nearest by
// angle) and his point becomes Rare's held point and the stay's cover anchor: Rare's own steering keeps the crosshair on it
// while the camera slides out, and every later pop-out and duck-back of the stay aims at it. This file turns nothing itself in
// cover, so the lean and the snap cannot fight. The same cooldown and scoped rule; the right stick ends the steering (the cover
// work's own rule). It needs the cover aim switch (pdz_cover_keep_aim_point_Tue01Dec); pdz_snap_aim_cover_Sat19Dec false = none.
// ROUND 3 (the owner, 12:07 / 12:09, f44):
// - "it seems to pull towards the LEGS": Rare's auto-aim point sat 17-31 cm above a guard's position (his shins). The body
//   points now come from his height (+0x1678, 164 for a guard) above his position (+0x30, his feet): head 0.92, chest 0.72,
//   hips 0.55, legs 0.30 of it. Rare's depth still decides which of them is in sight. No bone reader is known for a character's
//   chest / head in world space, so the skeleton is not used. Each snap's line gives the aimed height above his position.
// - "it doesn't seem to work FROM COVER": the look step (sub_825AF590) does not run while Jo rests in cover, so nobody asked
//   Rare's depth about the enemies there. In cover (Rare's cover states 2-4) AimStep asks instead, every frame, from the
//   player's auto-aim update (sub_824EF078, which runs in cover): the rendered camera and its crosshair line, the same crosshair.
// - the cancel rule: right-stick movement already there at the press never cancels. A turn ends early only on a NEW push: the
//   stick pdz_snap_aim_cancel_push_Sat19Dec (0.35 of full tilt) further out than at the press, or two frames running of the stick
//   turning the view AWAY from him (not counted when it was already doing that at the press, no harder). Anything smaller is
//   ignored until the turn ends. The stick's size at the press and at a cancel is in the snap's line.
// ROUND 4 (the owner, 12:58, f45: "aiming ABOVE PEOPLE'S HEADS. I think it should just go for CENTRE MASS").
// What the three play logs show about a character's position (+0x30): it is NOT his feet, it sits about 60 cm above them.
//   f43 aimed 36-57 cm above it (Rare's auto-aim point): "not bad at all".   f44 aimed 15-46 cm above it (the same point, on
//   other guards): "towards the legs rather than the midsection".   f45 aimed 49 / 90 / 118 / 151 cm above it (parts of the
//   height field): red crosshair 6 of 8 / 11 of 17 / 0 of 3: over their heads.
// The rule now:
// - the snap always aims at CENTRE MASS: Rare's OWN auto-aim point on him (the player's auto-aim object: target +0x14, point
//   +0x24), read live every frame, while he is Rare's auto-aim target. Rare's point follows his pose. When he is not Rare's
//   target (Rare's auto-aim takes him only near the crosshair), the middle of his body AS DRAWN: of the six points up his
//   upright line (95 cm above his position down to 50 below it) those where Rare's depth shows him (within 45 cm in front,
//   18 behind), and the aim 0.62 of the way up from the lowest to the highest. Never the height field.
// - the six points are otherwise used only to decide whether he is in sight.
// - the aim point is worked out again every frame of the turn (the turn already closed on a moving point).
// - pdz_snap_aim_target_Sat19Dec: "centre" (the rule above) or "body" (always the middle of his drawn body, to compare).
// ROUND 5 (the owner, 13:49, f46: "It just doesn't work AT ALL FROM COVER. And plenty of times I pressed the trigger with NO SNAP").
// - His log has "press: no snap in split screen" in a single player game: the split screen guess (a second pointer in the views
//   table 82D69048) is sometimes set with one player. While it was set, every press was refused without a line (it was logged
//   once) and the cover step sent no points, so Rare's depth had nothing to answer ("NO ANSWER" at every cover pop-out). The
//   guess is gone: in a real split screen the renderer reads no depth (its view is a half), so there is no answer and no snap.
// - From cover, when Rare's depth still has no answer at the pop-out, the bullets' ray (cover4's, Rare's own "what bullets
//   hit" cast) from the cover camera to his aim point decides whether he is in sight. The line says which test decided.
// - EVERY left-trigger press writes one line: a SNAP line, or "press: no snap: <why>" with the nearest enemy's angle and
//   distance when none is in the cone, which check failed when none is in sight, cooldown, scoped gun, mouse, cover state.
#include "snap_aim_Sat19Dec.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

#include "guest_readable_Sat21Nov.h"
#include "mouse_look.h" // MouseIsLastDevice: controller only

REXCVAR_DEFINE_BOOL(pdz_snap_aim_Sat19Dec, true, "Gameplay",
                    "Snap aim (controller): at the press of the left trigger the view turns onto the enemy nearest the crosshair, "
                    "if one is in sight inside a small cone. A soft snap, not a lock: the right stick cancels it and Rare's own aim "
                    "assist carries on afterwards. Never with a scoped gun, the mouse, or against human players. Off = the left "
                    "trigger only does what it always did")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_cone_deg_Sat19Dec, 12.0, "Gameplay",
                      "Snap aim: how far from the crosshair (degrees) an enemy may be and still be snapped to")
    .range(1.0, 45.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_time_s_Sat19Dec, 0.12, "Gameplay", "Snap aim: how long the turn takes (seconds, eased)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_range_m_Sat19Dec, 70.0, "Gameplay", "Snap aim: how far away (m) an enemy may be")
    .range(2.0, 300.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (round 6, Sat 19 Dec; the owner: "snap aim didn't seem to work very well with enemies far away", and "nearest the crosshair" = the smallest
// angle between the crosshair and his BODY on screen, never the nearest to the player)
REXCVAR_DEFINE_BOOL(pdz_snap_aim_far_Sat19Dec, true, "Gameplay",
                    "Snap aim at distance: enemies up to pdz_snap_aim_range_m_Sat19Dec away, the 8 whose bodies are nearest the crosshair "
                    "are checked (was 4, by the chest), and from 20 m a small area round each of his points is looked at: two such points "
                    "clear is enough. false = round 5 (at most 40 m, 4 enemies, single pixels)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_far_area_px_Sat19Dec, 3.0, "Gameplay",
                      "Snap aim at distance: how many pixels each way round a far enemy's point are looked at (of a 1280 wide picture)")
    .range(0.0, 5.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_cooldown_s_Sat19Dec, 0.4, "Gameplay",
                      "Snap aim: the shortest time (seconds) from one snap to the next, so tapping the trigger cannot chain from "
                      "enemy to enemy")
    .range(0.0, 5.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_snap_aim_target_Sat19Dec, "centre", "Gameplay",
                      "Snap aim: where on the enemy the view turns to. centre = his centre mass: the game's own auto-aim point on "
                      "him while he is its target, else the middle of his body as drawn. body = always the middle of his drawn body")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snap_aim_vs_humans_Sat19Dec, false, "Gameplay",
                    "Snap aim: also snap to HUMAN players in multiplayer. Off = bots and guards only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snap_aim_scoped_Sat19Dec, false, "Gameplay",
                    "Snap aim: also snap with a SCOPED gun in hand (in Rare's own zoom data its strongest zoom magnifies "
                    "pdz_snap_aim_scope_zoom_x_Sat19Dec or more) and while the view is zoomed that far. Off = no snap with a scoped gun")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_scope_zoom_x_Sat19Dec, 2.5, "Gameplay",
                      "Advanced (snap aim): a gun counts as scoped when its strongest zoom in Rare's data magnifies this much or "
                      "more (2.5: the obviously scoped guns; the small zoom of every other gun never counts)")
    .range(1.0, 50.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snap_aim_open_Sun20Dec, true, "Gameplay",
                    "Snap aim: an enemy with nothing drawn in front of him counts as in sight, and from cover a press up to 0.3 s before Jo leans out "
                    "still snaps. false = as on 19 Dec")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snap_aim_cover_Sat19Dec, true, "Gameplay",
                    "Snap aim from cover: the left trigger's pop-out ends on the enemy nearest the crosshair (his point goes to "
                    "the cover anchor). Off = pop-outs as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_cancel_push_Sat19Dec, 0.35, "Gameplay",
                      "Snap aim: the turn is cancelled when the right stick is pushed this much further (of full tilt) than it "
                      "was when the trigger was pulled. Stick movement already there at the pull never cancels")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_snap_aim_log_Sat19Dec, false, "Debug",
                    "Log only (snap aim): every press with every enemy in the cone, what Rare's depth showed at his points, and "
                    "why there was no snap. The line for a snap itself is always logged")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_snap_aim_depth_x_sign_Sat19Dec, 1, "Testing",
                     "Testing (snap aim): the sign of the picture's x in the depth test (1 = Rare's own; -1 mirrors it)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_test_face_Sat19Dec, 0.0, "Testing",
                      "Testing (snap aim): a new value other than 0 turns player 1's view ONCE to this many degrees beside the "
                      "enemy picked by pdz_snap_aim_test_pick_Sat19Dec (and half as many above him), so a scripted trigger press "
                      "has a target a known angle off the crosshair")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_snap_aim_test_near_Sat19Dec, 0.0, "Testing",
                      "Testing (snap aim): a new value other than 0 moves player 1 ONCE (through pdz_test_warp) to this many metres in "
                      "front of the enemy picked by pdz_snap_aim_test_pick_Sat19Dec, looking at him")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_snap_aim_test_pick_Sat19Dec, 0, "Testing",
                     "Testing (snap aim): which enemy pdz_snap_aim_test_face_Sat19Dec faces: 0 the nearest in range, 1 the next ..")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_8254E1C0); // Rare's crosshair colour (viewer, object) -> 0 / 1 red (an enemy) / 2 green (a friend)

namespace pdz::shadow
{
  uint32_t RecordHead(); // shadow_record.cpp: the next draw record's number
}

namespace pdz::snap
{
  namespace
  {
    constexpr uint32_t kCharList = 0x82E454A0, kListFirst = 0x710, kListEnd = 0x714;
    constexpr uint32_t kViews = 0x82D69048; // 4 pointers: a second one = split screen
    constexpr uint32_t kHumanVtable = 0x820C7DE0;
    constexpr uint32_t kClass = 12, kPos = 0x30, kData = 0x54;
    constexpr uint32_t kViewYaw = 0x1670, kViewPitch = 0x1674, kEyeHeight = 0x1678;
    constexpr uint32_t kPlayerInput = 0x19A0, kInputPad = 0x690, kInputLook = 0x6B4, kInputZoomDepth = 1756;
    constexpr uint32_t kUnder = 0x1F34, kAutoAim = 0x1F60, kAimEye = 0x40, kAimCross = 0x4C;
    constexpr uint32_t kCoverState = 0x1CA4; // Rare's cover state: 2 a lean, 3 resting in cover, 4 leaned out; 0, 1, 5 = out of cover
    constexpr double kCoverWatchS = 1.0;     // how long after a cover snap the crosshair's colour is watched for the log
    constexpr uint32_t kPlayerZoom = 0x1A9C; // Rare's live zoom amount: 0 = not zoomed (the view's tangent x (1 - this))
    constexpr uint32_t kHand0 = 4076, kHand1 = 4080, kGunRecord = 860, kRecMost = 32, kRecLeast = 36, kRecLevels = 40, kRecType = 1144;
    constexpr float kDeg = 57.29578f;
    // (round 4) Six points up an enemy's upright line, in cm from his position (+0x30: about 60 cm above his feet). They say
    // whether he is in sight, and how much of him is drawn; they are never the aim point themselves.
    constexpr uint32_t kParts = 6;
    constexpr float kPartDy[kParts] = {95.0f, 65.0f, 35.0f, 5.0f, -25.0f, -50.0f}; // head, chest, belly, hips, thighs, shins
    constexpr float kCentreDy = 35.0f;  // the aim when nothing of him was read: about the middle of a standing guard
    constexpr float kCentreUp = 0.62f;  // centre mass: this far up from the lowest to the highest drawn point
    constexpr uint32_t kAimTarget = 0x14, kAimPoint = 0x24; // the auto-aim object: its target, and Rare's aim point on him
    constexpr float kPressDown = 0.12f, kPressUp = 0.06f; // of the trigger's travel, as Rare reads it (0..1)
    constexpr double kRedWatchS = 0.30;                   // how long after the turn the crosshair's colour is watched for the log
    constexpr int kMaxCandidates = 8; // x kParts points = the 48 depth points a frame
    constexpr float kFarCm = 2000.0f; // (round 6) from here on the small area counts
    bool FarOn() { return REXCVAR_GET(pdz_snap_aim_far_Sat19Dec); }
    int Cap() { return FarOn() ? kMaxCandidates : 4; }
    float RangeCm() { return 100.0f * (FarOn() ? float(REXCVAR_GET(pdz_snap_aim_range_m_Sat19Dec)) : std::min(40.0f, float(REXCVAR_GET(pdz_snap_aim_range_m_Sat19Dec)))); }

    uint32_t L32(const uint8_t *b, uint32_t a)
    {
      const uint8_t *p = b + a;
      return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }
    float LF(const uint8_t *b, uint32_t a) { return std::bit_cast<float>(L32(b, a)); }
    void SF(uint8_t *b, uint32_t a, float f)
    {
      const uint32_t v = std::bit_cast<uint32_t>(f);
      b[a] = uint8_t(v >> 24);
      b[a + 1] = uint8_t(v >> 16);
      b[a + 2] = uint8_t(v >> 8);
      b[a + 3] = uint8_t(v);
    }
    bool Ptr(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
    bool Fin(float v) { return v > -1e7f && v < 1e7f; }
    float Wrap(float d)
    {
      while (d > 180.0f)
      {
        d -= 360.0f;
      }
      while (d < -180.0f)
      {
        d += 360.0f;
      }
      return d;
    }
    struct V3
    {
      float x = 0, y = 0, z = 0;
    };
    V3 LV(const uint8_t *b, uint32_t a) { return {LF(b, a), LF(b, a + 4), LF(b, a + 8)}; }
    V3 Sub(V3 a, V3 c) { return {a.x - c.x, a.y - c.y, a.z - c.z}; }
    float Len(V3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
    bool FinV(V3 v) { return Fin(v.x) && Fin(v.y) && Fin(v.z); }
    float AngleDeg(V3 a, V3 c)
    {
      const float la = Len(a), lc = Len(c);
      if (!(la > 1e-3f) || !(lc > 1e-3f))
      {
        return 180.0f;
      }
      return std::acos(std::clamp((a.x * c.x + a.y * c.y + a.z * c.z) / (la * lc), -1.0f, 1.0f)) * kDeg;
    }

    std::string Id(const uint8_t *base, uint32_t c)
    {
      const uint32_t data = pdz::guestmem::Ok(base, c, kData + 4) ? L32(base, c + kData) : 0;
      const uint32_t text = pdz::guestmem::Ok(base, data, 0x38) ? L32(base, data + 0x34) : 0;
      std::string s;
      if (pdz::guestmem::Ok(base, text, 24))
      {
        for (int i = 0; i < 23 && base[text + i] >= 32 && base[text + i] < 127; ++i)
        {
          s += char(base[text + i]);
        }
      }
      return s.empty() ? fmt::format("{:08X}", c) : fmt::format("{} ({:08X})", s, c);
    }

    // Rare's names for the GunTypes (record +1144; zoom_steps.cpp / cut_scenarios.cpp).
    const char *GunName(uint32_t type)
    {
      static const char *kNames[] = {
          "Null",       "Ak47",         "P99",          "MP5",          "Phoenix",      "Uzi",        "Flachete",
          "Falcon",     "Laptop",       "M16",          "M60",          "Magnum",       "Shotgun",    "SuperDragon",
          "MiniDragon", "Magsec",       "Plastigun",    "CMP",          "Plasmarifle",  "Reaper",     "Rcp120",
          "Gauss",      "Devastator",   "Rocketlauncher", "Slayer",     "Oocgun",       "Combatshield", "Viblade",
          "Capacirod",  "Tranquilizer", "Flashbang",    "Smokegrenade", "Soundstunner", "Grenade",    "Multimine",
          "Boomerang",  "Bombbot",      "Sniperrifle",  "Shockwave",    "Farsight",     "BlueFlag",   "RedFlag",
          "GreenFlag",  "YellowFlag",   "Explosives"};
      return type < sizeof(kNames) / sizeof(kNames[0]) ? kNames[type] : "?";
    }

    // --- the depth test's shared state (game thread <-> the two render threads) ---
    std::mutex g_lock;
    ProbeSet g_probes;         // the newest points (game thread writes)
    bool g_probes_new = false; // not yet taken by the renderer
    struct Answers
    {
      uint32_t serial = 0, count = 0;
      Answer a[kMaxProbes];
      int64_t at_ns = 0;
    };
    Answers g_answers;
    struct ViewNote
    {
      uint32_t sequence = 0;
      float rot[9] = {}, pos[3] = {};
      bool have = false;
    };
    ViewNote g_views[16];
    uint32_t g_view_next = 0;
    std::atomic<int64_t> g_asked_ns{0};
    std::atomic<uint64_t> g_answer_sets{0};
    // (round 5) what the renderer did with the depth check, for the "no answer" lines: 0 sun / ambient draws seen while asked,
    // 1 of them too small a view (a half, an inset), 2 no depth texture, 3 no points waiting, 4 no view matrix, 5 sets copied
    std::atomic<uint32_t> g_depth_note[6]{};
    // (cover round A, Sat 19 Dec) when the newest snap turn ends, for the every-button press log (read only there)
    std::atomic<int64_t> g_turn_until_ns{0};

    int64_t NowNs()
    {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // --- the game thread ---
    struct Candidate
    {
      uint32_t who = 0;
      V3 pos, chest; // his position (+0x30, his feet) and his chest point
      float h = 164.0f; // his height field (+0x1678)
      float angle = 0.0f; // of his chest off the crosshair (deg)
      float dist = 0.0f;  // cm, eye to chest
      bool human = false;
    };
    struct State
    {
      uint32_t player = 0;
      bool lt_down = false;
      int64_t cover_press_ns = 0; // (Sun 20 Dec, B4) the last press of the left trigger in cover
      double cooldown = 0.0;
      // the turn
      bool turning = false;
      uint32_t target = 0;
      uint32_t part = 1;
      double t = 0.0, T = 0.0, s_prev = 0.0;
      // the log line of this snap
      bool watching = false;
      double watch_t = 0.0;
      std::string who;
      std::string sight; // (round 6) how he was in sight, when not by a single pixel
      float angle0 = 0.0f, dist0 = 0.0f, end_err = -1.0f;
      double turned_s = 0.0;
      bool cancelled = false;
      std::string how = "not cancelled";
      // (round 3) the right stick: its size at the press, the most during the turn, whether it already turned the view away from him
      // at the press, and how many frames running it has done so since
      float stick0 = 0.0f, stick_max = 0.0f;
      bool away0 = false;
      int away_frames = 0;
      float aim_cm = 0.0f, height = 0.0f; // the aimed point above his position, and his height field
      // (round 4) the aim point as last worked out: which rule gave it, his drawn body, Rare's own point
      bool aim_rare = false, rare_have = false;
      float rare_dy = 0.0f, body_lo = 0.0f, body_hi = 0.0f;
      int body_drawn = 0;
      // the view as this step last left it (what Rare's look update turned it by since = the stick)
      float last_yaw = 0.0f, last_pitch = 0.0f;
      bool have_last = false;
      const char *part_name = "chest";
      uint32_t count = 0;
      bool said_on = false;
      // from cover: the cooldown by the clock (the look step may not run every frame there) and the log's watch
      int64_t cover_cool_until_ns = 0;
      bool cover_watching = false;
      int64_t cover_watch_start_ns = 0;
      uint32_t cover_count = 0;
      std::string cover_who;
    };
    State g_state[4];
    // +1: a positive pitch field looks up; -1: down; 0 = not measured yet in this run (taken as -1: the first test run measured
    // "the pitch field -13.90 deg looks +13.90 deg up" against Rare's own crosshair line, Sat 19 Dec 11:14)
    int g_pitch_sign = 0;
    std::set<uint32_t> g_guns_logged;
    double g_test_face_done = 0.0, g_test_near_done = 0.0;

    // Rare's live zoom amount (+0x1A9C: 0 = none, 0.16 = the left trigger's small zoom, 0.8 = the P9P's scope): a scope's?
    bool ZoomIsScope(float zoom)
    {
      return Fin(zoom) && zoom > 0.004f && zoom < 1.0f &&
             1.0 / (1.0 - double(zoom)) >= REXCVAR_GET(pdz_snap_aim_scope_zoom_x_Sat19Dec) - 0.004;
    }

    State &StateOf(uint32_t player)
    {
      for (State &s : g_state)
      {
        if (s.player == player)
        {
          return s;
        }
      }
      for (State &s : g_state)
      {
        if (!s.player)
        {
          s.player = player;
          return s;
        }
      }
      g_state[3] = State{};
      g_state[3].player = player;
      return g_state[3];
    }

    uint32_t Colour(PPCContext &ctx, uint8_t *base, uint32_t viewer, uint32_t object)
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = viewer;
      frame.ctx.r4.u64 = object;
      frame.ctx.r5.u64 = 0;
      frame.ctx.r6.u64 = 0;
      sub_8254E1C0(frame.ctx, base);
      return frame.ctx.r3.u32;
    }

    float PitchSign() { return g_pitch_sign > 0 ? 1.0f : -1.0f; }
    V3 Forward(float yaw_deg, float pitch_deg)
    {
      const float y = yaw_deg / kDeg, p = PitchSign() * pitch_deg / kDeg;
      return {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
    }
    // The yaw / pitch fields that look along d.
    void FieldsFor(V3 d, float &yaw, float &pitch)
    {
      const float flat = std::sqrt(d.x * d.x + d.z * d.z);
      yaw = std::atan2(d.x, d.z) * kDeg;
      pitch = PitchSign() * std::atan2(d.y, std::max(flat, 1e-3f)) * kDeg;
    }

    struct Gun
    {
      bool ok = false, scoped = false;
      uint32_t record = 0, type = 0, levels = 0;
      float most = 0.0f, least = 0.0f;
    };
    // The gun Rare's zoom routine takes its zoom from (the first hand's weapon, else the second's), and whether its strongest
    // zoom is a scope's.
    Gun HeldGun(const uint8_t *base, uint32_t player)
    {
      Gun g;
      auto weapon = [&](uint32_t item) {
        if (!pdz::guestmem::Ok(base, item, kGunRecord + 4))
        {
          return false;
        }
        const uint32_t info = L32(base, item + 8);
        return pdz::guestmem::Ok(base, info, 4) && (L32(base, info) & 0x10) != 0;
      };
      uint32_t gun = L32(base, player + kHand0);
      if (!weapon(gun))
      {
        gun = L32(base, player + kHand1);
      }
      if (!weapon(gun))
      {
        return g;
      }
      g.record = L32(base, gun + kGunRecord);
      if (!pdz::guestmem::Ok(base, g.record, kRecType + 4))
      {
        return g;
      }
      g.type = L32(base, g.record + kRecType);
      g.levels = L32(base, g.record + kRecLevels);
      g.most = LF(base, g.record + kRecMost);
      g.least = LF(base, g.record + kRecLeast);
      g.ok = g.type < 64 && g.levels >= 1 && g.levels <= 8 && g.most >= 0.0f && g.most < 1.0f && g.least >= 0.0f && g.least < 1.0f;
      if (g.ok)
      {
        const double x = 1.0 / std::max(0.001, 1.0 - double(std::max(g.most, g.least)));
        g.scoped = x >= REXCVAR_GET(pdz_snap_aim_scope_zoom_x_Sat19Dec) - 0.004;
        if (g_guns_logged.insert(g.record).second)
        {
          REXLOG_INFO("pdz_snap: gun {} (GunType {}): {} zoom level{}, x{:.2f} .. x{:.2f} in Rare's data: {}", GunName(g.type), g.type,
                      g.levels, g.levels == 1 ? "" : "s", 1.0 / std::max(0.001, 1.0 - double(g.least)), x,
                      g.scoped ? "SCOPED (no snap unless pdz_snap_aim_scoped_Sat19Dec is on)" : "not scoped (snap)");
        }
      }
      return g;
    }

    // Every living enemy of the player within `range_cm` and `cone_deg` of the view, nearest the crosshair first.
    // target_alive: the character `target` is still a living character of the list.
    int Enemies(PPCContext &ctx, uint8_t *base, uint32_t player, V3 eye, V3 fwd, float range_cm, float cone_deg, Candidate *out, int cap,
                uint32_t target, bool *target_alive)
    {
      int n = 0;
      if (target_alive)
      {
        *target_alive = false;
      }
      if (!pdz::guestmem::Ok(base, kCharList + kListFirst, 8))
      {
        return 0;
      }
      uint32_t node = L32(base, kCharList + kListFirst);
      const uint32_t end = L32(base, kCharList + kListEnd);
      const bool humans = REXCVAR_GET(pdz_snap_aim_vs_humans_Sat19Dec);
      for (int i = 0; Ptr(node) && node != end && i < 512; ++i)
      {
        if (!pdz::guestmem::Ok(base, node, 12))
        {
          break;
        }
        const uint32_t c = L32(base, node);
        node = L32(base, node + 8);
        if (c == player || !pdz::guestmem::Ok(base, c, kEyeHeight + 4))
        {
          continue;
        }
        const uint32_t cls = L32(base, c + kClass);
        if (cls != 33 && cls != 2)
        {
          continue;
        }
        if (c == target && target_alive)
        {
          *target_alive = true;
        }
        Candidate k;
        k.who = c;
        k.pos = LV(base, c + kPos);
        if (!FinV(k.pos))
        {
          continue;
        }
        k.h = LF(base, c + kEyeHeight);
        if (!(k.h > 40.0f && k.h < 260.0f))
        {
          k.h = 164.0f;
        }
        k.chest = {k.pos.x, k.pos.y + kCentreDy, k.pos.z};
        const V3 to = Sub(k.chest, eye);
        k.dist = Len(to);
        if (!(k.dist > 30.0f) || k.dist > range_cm)
        {
          continue;
        }
        k.angle = AngleDeg(fwd, to);
        if (FarOn())
        {
          // (round 6) how far his BODY is from the crosshair: the nearest of his upright line, shins to head
          for (int j = 0; j <= 8; ++j)
          {
            const V3 q{k.pos.x, k.pos.y + kPartDy[kParts - 1] + (kPartDy[0] - kPartDy[kParts - 1]) * float(j) / 8.0f, k.pos.z};
            k.angle = std::min(k.angle, AngleDeg(fwd, Sub(q, eye)));
          }
        }
        if (k.angle > cone_deg)
        {
          continue;
        }
        k.human = L32(base, c) == kHumanVtable;
        if (k.human && !humans)
        {
          continue;
        }
        if (Colour(ctx, base, player, c) != 1)
        {
          continue; // a friend, a civilian, dead or hidden: Rare would not paint the crosshair red over him
        }
        // keep the `cap` nearest the crosshair, sorted
        int at = n < cap ? n : cap - 1;
        if (n >= cap && out[at].angle <= k.angle)
        {
          continue;
        }
        while (at > 0 && out[at - 1].angle > k.angle)
        {
          out[at] = out[at - 1];
          --at;
        }
        out[at] = k;
        n = std::min(n + 1, cap);
      }
      return n;
    }

    // What Rare's depth said about one point: -1 no answer, 0 hidden (something nearer is drawn there, or nothing of him), 1 he
    // is drawn there.
    int Seen(const Answers &ans, uint32_t who, uint32_t part, float *expected = nullptr, float *drawn = nullptr)
    {
      for (uint32_t i = 0; i < ans.count; ++i)
      {
        const Answer &a = ans.a[i];
        if (a.who != who || a.part != part)
        {
          continue;
        }
        if (expected)
        {
          *expected = a.expected_cm;
        }
        if (drawn)
        {
          *drawn = a.drawn_cm;
        }
        if (!a.on_screen || !(a.drawn_cm > 0.0f))
        {
          return 0;
        }
        const float near_tol = 60.0f + 0.02f * a.expected_cm, far_tol = 45.0f + 0.02f * a.expected_cm;
        return a.drawn_cm >= a.expected_cm - near_tol && a.drawn_cm <= a.expected_cm + far_tol ? 1 : 0;
      }
      return -1;
    }

    // (round 6) Of a far enemy: in how many of his points' small areas is he drawn?
    int AreaClear(const Answers &ans, uint32_t who)
    {
      int c = 0;
      for (uint32_t i = 0; FarOn() && i < ans.count; ++i)
      {
        const Answer &a = ans.a[i];
        c += a.who == who && a.on_screen && a.near_cm > 0.0f && a.near_cm >= a.expected_cm - (60.0f + 0.02f * a.expected_cm) &&
                     a.near_cm <= a.expected_cm + (45.0f + 0.02f * a.expected_cm)
                 ? 1
                 : 0;
      }
      return c;
    }

    // (Sun 20 Dec, B4; the owner's log 09:13:14 / 09:13:18) Nothing is drawn in front of him: at four or more of his points on the screen the
    // drawn surface is BEHIND him (Rare's depth of a moment ago, or he stands a little beside his points). Nothing hides him: in sight.
    bool NothingInFront(const Answers &ans, uint32_t who)
    {
      int on = 0;
      for (uint32_t i = 0; REXCVAR_GET(pdz_snap_aim_open_Sun20Dec) && i < ans.count; ++i)
      {
        const Answer &a = ans.a[i];
        if (a.who != who || !a.on_screen || !(a.drawn_cm > 0.0f))
        {
          continue;
        }
        if (a.drawn_cm < a.expected_cm - (60.0f + 0.02f * a.expected_cm))
        {
          return false;
        }
        ++on;
      }
      return on >= 4;
    }

    V3 PartOf(const Candidate &k, uint32_t part) { return {k.pos.x, k.pos.y + kPartDy[part < kParts ? part : 2], k.pos.z}; }
    const char *PartName(uint32_t part)
    {
      static const char *const names[kParts] = {"head", "chest", "belly", "hips", "thighs", "shins"};
      return names[part < kParts ? part : 2];
    }

    // (round 4) Where the snap aims on him: his centre mass.
    struct Aim
    {
      V3 p{};
      float dy = 0.0f;             // the aim point above his position (cm)
      bool rare = false;           // it is Rare's own auto-aim point on him, read live
      bool rare_have = false;      // he is Rare's auto-aim target now (whatever the aim uses)
      float rare_dy = 0.0f;
      int drawn = 0;               // how many of his six points Rare's depth shows him at
      float lo = 0.0f, hi = 0.0f;  // his drawn body from .. to (cm from his position)
    };
    Aim AimOf(const uint8_t *base, uint32_t player, const Candidate &k, const Answers &ans, bool fresh)
    {
      Aim a;
      float lo = 1e9f, hi = -1e9f, lo2 = 1e9f, hi2 = -1e9f;
      int loose = 0;
      for (uint32_t i = 0; fresh && i < ans.count; ++i)
      {
        const Answer &q = ans.a[i];
        if (q.who != k.who || q.part >= kParts || !q.on_screen || !(q.drawn_cm > 0.0f))
        {
          continue;
        }
        const float dy = kPartDy[q.part];
        // him, not what stands behind him: the drawn surface within 45 cm in front of his upright line and 18 behind it
        if (q.drawn_cm >= q.expected_cm - 45.0f && q.drawn_cm <= q.expected_cm + 18.0f)
        {
          lo = std::min(lo, dy);
          hi = std::max(hi, dy);
          ++a.drawn;
        }
        // (the in-sight test's wider limits, when no point passes the narrow ones)
        if (q.drawn_cm >= q.expected_cm - (60.0f + 0.02f * q.expected_cm) && q.drawn_cm <= q.expected_cm + (45.0f + 0.02f * q.expected_cm))
        {
          lo2 = std::min(lo2, dy);
          hi2 = std::max(hi2, dy);
          ++loose;
        }
      }
      if (a.drawn == 0 && loose > 0)
      {
        lo = lo2;
        hi = hi2;
      }
      a.dy = kCentreDy;
      if (hi >= lo)
      {
        a.lo = lo;
        a.hi = hi;
        a.dy = lo + kCentreUp * (hi - lo);
      }
      a.p = {k.pos.x, k.pos.y + a.dy, k.pos.z};
      // Rare's own point, while he is Rare's auto-aim target
      if (L32(base, player + kAutoAim + kAimTarget) == k.who)
      {
        const V3 pt = LV(base, player + kAutoAim + kAimPoint);
        const float flat = std::sqrt((pt.x - k.pos.x) * (pt.x - k.pos.x) + (pt.z - k.pos.z) * (pt.z - k.pos.z)), rdy = pt.y - k.pos.y;
        if (FinV(pt) && flat < 90.0f && rdy > -70.0f && rdy < 130.0f)
        {
          a.rare_have = true;
          a.rare_dy = rdy;
          if (std::string(REXCVAR_GET(pdz_snap_aim_target_Sat19Dec)) != "body")
          {
            a.p = pt;
            a.dy = rdy;
            a.rare = true;
          }
        }
      }
      return a;
    }

    // (round 5) Why one enemy in the cone is not in sight, by what Rare's depth said at his six points.
    std::string WhyHidden(const Answers &ans, bool fresh, const Candidate &k)
    {
      if (!fresh)
      {
        return "no answer";
      }
      int asked = 0, on = 0;
      float front = 0.0f, behind = 0.0f; // the most the drawn surface is in front of / behind his line (cm)
      for (uint32_t i = 0; i < ans.count; ++i)
      {
        const Answer &q = ans.a[i];
        if (q.who != k.who)
        {
          continue;
        }
        ++asked;
        if (!q.on_screen || !(q.drawn_cm > 0.0f))
        {
          continue;
        }
        ++on;
        front = std::max(front, q.expected_cm - q.drawn_cm);
        behind = std::max(behind, q.drawn_cm - q.expected_cm);
      }
      if (asked == 0)
      {
        return "his points were not asked";
      }
      if (on == 0)
      {
        return "his points are off the screen";
      }
      return fmt::format("blocked ({} of 6 points on screen; what is drawn there is up to {:.0f} cm in front of him, up to {:.0f} cm behind{})", on,
                         front, behind, FarOn() && k.dist >= kFarCm ? fmt::format("; {} clear within the small area, 2 needed", AreaClear(ans, k.who)) : std::string());
    }
    // The state of the depth check, for a line that says "no answer".
    std::string DepthState(const Answers &ans)
    {
      const int64_t now = NowNs();
      const uint32_t views = 0x82D69048u;
      (void)views;
      return fmt::format("the last answers are {} old, the points were last sent {:.2f} s ago; renderer: {} sun draws seen, {} too small a view, "
                         "{} no depth texture, {} no points waiting, {} no view matrix, {} sets copied, {} answered",
                         ans.at_ns ? fmt::format("{:.2f} s", double(now - ans.at_ns) / 1e9) : std::string("never"),
                         double(now - g_asked_ns.load(std::memory_order_relaxed)) / 1e9, g_depth_note[0].load(std::memory_order_relaxed),
                         g_depth_note[1].load(std::memory_order_relaxed), g_depth_note[2].load(std::memory_order_relaxed),
                         g_depth_note[3].load(std::memory_order_relaxed), g_depth_note[4].load(std::memory_order_relaxed),
                         g_depth_note[5].load(std::memory_order_relaxed), g_answer_sets.load(std::memory_order_relaxed));
    }

    void NoteAim(State &s, const Aim &a)
    {
      s.aim_cm = a.dy;
      s.aim_rare = a.rare;
      s.rare_have = a.rare_have;
      s.rare_dy = a.rare_dy;
      s.body_lo = a.lo;
      s.body_hi = a.hi;
      s.body_drawn = a.drawn;
    }
    std::string AimText(bool rare, float dy, int drawn, float lo, float hi, bool rare_have, float rare_dy)
    {
      return fmt::format("aimed at {}: {:+.0f} cm from his position (which is about 60 cm above his feet); his drawn body {}; Rare's own point {}",
                         rare ? "Rare's own aim point" : "the middle of his drawn body", dy,
                         drawn > 0 ? fmt::format("{:+.0f} .. {:+.0f} ({} of 6 points)", lo, hi, drawn) : std::string("not read"),
                         rare_have ? fmt::format("{:+.0f}", rare_dy) : std::string("none (he is not Rare's auto-aim target)"));
    }
    void LogSnap(State &s, const char *red)
    {
      REXLOG_INFO("pdz_snap: SNAP {} player {:08X} -> {} | {:.1f} deg off the crosshair | {:.1f} m | turn {:.3f} s of {:.3f} s | {} | "
                  "ended {:.2f} deg from the point | crosshair red: {} | {} | right stick {:.2f} at the press, {:.2f} at most in the turn{}",
                  s.count, s.player, s.who, s.angle0, s.dist0 / 100.0f, s.turned_s, s.T, s.how, s.end_err, red,
                  AimText(s.aim_rare, s.aim_cm, s.body_drawn, s.body_lo, s.body_hi, s.rare_have, s.rare_dy), s.stick0, s.stick_max, s.sight);
    }

    // The enemies' body points go to the renderer, which asks Rare's depth about each (the main view only).
    void Publish(const Candidate *cand, int n)
    {
      g_asked_ns.store(NowNs(), std::memory_order_relaxed);
      std::lock_guard<std::mutex> hold(g_lock);
      g_probes.serial += 1;
      g_probes.count = 0;
      for (int i = 0; i < n; ++i)
      {
        for (uint32_t part = 0; part < kParts && g_probes.count < kMaxProbes; ++part)
        {
          const V3 p = PartOf(cand[i], part);
          Probe &q = g_probes.p[g_probes.count++];
          q.world[0] = p.x, q.world[1] = p.y, q.world[2] = p.z;
          q.who = cand[i].who;
          q.part = part;
        }
      }
      g_probes_new = true;
    }

    // Does the stick's own turn of the view (d) run against the way to the target (r)? Degrees of yaw and pitch.
    bool TurnsAway(float d_yaw, float d_pitch, float r_yaw, float r_pitch)
    {
      const float dl = std::sqrt(d_yaw * d_yaw + d_pitch * d_pitch), rl = std::sqrt(r_yaw * r_yaw + r_pitch * r_pitch);
      return Fin(dl) && Fin(rl) && dl > 0.02f && rl > 0.3f && (d_yaw * r_yaw + d_pitch * r_pitch) / (dl * rl) < -0.3f;
    }
  } // namespace

  int32_t DepthXSign() { return REXCVAR_GET(pdz_snap_aim_depth_x_sign_Sat19Dec) < 0 ? -1 : 1; }

  bool DepthWanted()
  {
    return REXCVAR_GET(pdz_snap_aim_Sat19Dec) && NowNs() - g_asked_ns.load(std::memory_order_relaxed) < 1000000000LL;
  }

  void NoteViewMatrix(const uint8_t *base, uint32_t matrix)
  {
    if (matrix < 0x10000u || !REXCVAR_GET(pdz_snap_aim_Sat19Dec) ||
        NowNs() - g_asked_ns.load(std::memory_order_relaxed) >= 1000000000LL)
    {
      return;
    }
    float m[16];
    for (int i = 0; i < 16; ++i)
    {
      m[i] = LF(base, matrix + 4 * i);
    }
    ViewNote n;
    n.sequence = pdz::shadow::RecordHead();
    // As native_pt_Wed02Dec.cpp's NoteViewMatrix: row i of the rotation is m[4i .. 4i+2]; the translation is the fourth column,
    // or, when that is empty and the fourth row is not, the matrix is the camera's own: view = R (p - row 3).
    const bool camera_form = std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]) < 1e-4f &&
                             std::fabs(m[12]) + std::fabs(m[13]) + std::fabs(m[14]) > 1e-4f;
    for (int i = 0; i < 3; ++i)
    {
      for (int k = 0; k < 3; ++k)
      {
        n.rot[3 * i + k] = m[4 * i + k];
      }
      n.pos[i] = camera_form ? -(m[4 * i] * m[12] + m[4 * i + 1] * m[13] + m[4 * i + 2] * m[14]) : m[4 * i + 3];
    }
    n.have = true;
    std::lock_guard<std::mutex> hold(g_lock);
    g_views[g_view_next++ % 16u] = n;
  }

  bool ViewFor(uint32_t record_sequence, float rot[9], float pos[3])
  {
    std::lock_guard<std::mutex> hold(g_lock);
    const ViewNote *best = nullptr;
    uint32_t best_age = 0xFFFFFFFFu;
    for (const ViewNote &n : g_views)
    {
      const uint32_t age = record_sequence - n.sequence; // the note comes before the draws its pass records
      if (n.have && age < 4096u && age < best_age)
      {
        best_age = age;
        best = &n;
      }
    }
    if (!best)
    {
      return false;
    }
    std::memcpy(rot, best->rot, sizeof(best->rot));
    std::memcpy(pos, best->pos, sizeof(best->pos));
    return true;
  }

  bool TurningNow() { return NowNs() < g_turn_until_ns.load(std::memory_order_relaxed); }
  const char *CoverWho(uint32_t player) { return StateOf(player).cover_who.c_str(); }

  void DepthNote(int what)
  {
    if (what >= 0 && what < 6)
    {
      g_depth_note[what].fetch_add(1, std::memory_order_relaxed);
    }
  }

  bool TakeProbes(ProbeSet &out)
  {
    std::lock_guard<std::mutex> hold(g_lock);
    if (!g_probes_new || !g_probes.count)
    {
      return false;
    }
    out = g_probes;
    g_probes_new = false;
    return true;
  }

  float FarAreaPx(float expected_cm)
  {
    return expected_cm >= kFarCm && REXCVAR_GET(pdz_snap_aim_far_Sat19Dec) ? std::clamp(float(REXCVAR_GET(pdz_snap_aim_far_area_px_Sat19Dec)), 0.0f, 5.0f) : 0.0f;
  }
  void PutAnswers(uint32_t serial, const Answer *answers, uint32_t count)
  {
    std::lock_guard<std::mutex> hold(g_lock);
    g_answers.serial = serial;
    g_answers.count = std::min(count, kMaxProbes);
    std::copy(answers, answers + g_answers.count, g_answers.a);
    g_answers.at_ns = NowNs();
    g_answer_sets.fetch_add(1, std::memory_order_relaxed);
  }

  void LookStep(PPCContext &ctx, uint8_t *base, uint32_t player, uint32_t view, double dt)
  {
    if (!REXCVAR_GET(pdz_snap_aim_Sat19Dec) || !base || !pdz::guestmem::Ok(base, player, 0x2000))
    {
      return;
    }
    if (player != view)
    {
      static bool s_said = false;
      if (!s_said)
      {
        s_said = true;
        REXLOG_INFO("pdz_snap: a steered view (player {:08X}, view {:08X}: a turret, the CamSpy, a vehicle): no snap there", player, view);
      }
      return;
    }
    const uint32_t input = L32(base, player + kPlayerInput);
    if (!pdz::guestmem::Ok(base, input, 0x720))
    {
      return;
    }
    const int32_t pad = int32_t(L32(base, input + kInputPad));
    if (pad < 0 || pad > 3)
    {
      return; // no pad: not a human at this console
    }
    State &s = StateOf(player);
    if (!s.said_on)
    {
      s.said_on = true;
      REXLOG_INFO("pdz_snap: ON for player {:08X} (pad {}): cone {:.1f} deg, range {:.0f} m, turn {:.2f} s, cooldown {:.2f} s, target {}, "
                  "against humans {}, with scopes {} (a scope = x{:.2f} or more in Rare's zoom data), from cover {}",
                  player, pad, REXCVAR_GET(pdz_snap_aim_cone_deg_Sat19Dec), REXCVAR_GET(pdz_snap_aim_range_m_Sat19Dec),
                  REXCVAR_GET(pdz_snap_aim_time_s_Sat19Dec), REXCVAR_GET(pdz_snap_aim_cooldown_s_Sat19Dec),
                  std::string(REXCVAR_GET(pdz_snap_aim_target_Sat19Dec)), REXCVAR_GET(pdz_snap_aim_vs_humans_Sat19Dec) ? "yes" : "no",
                  REXCVAR_GET(pdz_snap_aim_scoped_Sat19Dec) ? "yes" : "no", REXCVAR_GET(pdz_snap_aim_scope_zoom_x_Sat19Dec),
                  REXCVAR_GET(pdz_snap_aim_cover_Sat19Dec) ? "yes" : "no");
    }
    if (static bool s_depth_said = false; !s_depth_said && g_answer_sets.load(std::memory_order_relaxed) > 0)
    {
      s_depth_said = true;
      REXLOG_INFO("pdz_snap: Rare's depth answers arrive (the drawn test works in this mode)");
    }
    dt = std::clamp(dt, 0.0, 0.1);
    s.cooldown = std::max(0.0, s.cooldown - dt);
    const float depth = LF(base, input + kInputZoomDepth);
    const bool was_down = s.lt_down;
    s.lt_down = Fin(depth) && depth > (was_down ? kPressUp : kPressDown);
    const bool mouse = pad == 0 && pdz::mouse::MouseIsLastDevice(); // controller only
    const bool log = REXCVAR_GET(pdz_snap_aim_log_Sat19Dec);

    const float yaw = LF(base, player + kViewYaw), pitch = LF(base, player + kViewPitch);
    const V3 feet = LV(base, player + kPos);
    if (!Fin(yaw) || !Fin(pitch) || !FinV(feet))
    {
      return;
    }
    // (round 3) what Rare's own look update (the right stick) turned the view by since this step last left it
    const float d_yaw = s.have_last ? Wrap(yaw - s.last_yaw) : 0.0f, d_pitch = s.have_last ? pitch - s.last_pitch : 0.0f;
    s.last_yaw = yaw;
    s.last_pitch = pitch;
    s.have_last = true;
    // in cover the auto-aim step asks Rare's depth (AimStep): this step does not run every frame there
    const uint32_t cover_state = L32(base, player + kCoverState);
    const bool cover_owned = REXCVAR_GET(pdz_snap_aim_cover_Sat19Dec) && cover_state >= 2 && cover_state <= 4;
    // The eye: the one Rare's own aim uses (the auto-aim object's), else her eye height above her feet.
    float my_eh = LF(base, player + kEyeHeight);
    if (!(my_eh > 40.0f && my_eh < 260.0f))
    {
      my_eh = 160.0f;
    }
    V3 eye{feet.x, feet.y + my_eh, feet.z};
    const V3 aim_eye = LV(base, player + kAutoAim + kAimEye), aim_cross = LV(base, player + kAutoAim + kAimCross);
    const bool aim_ok = FinV(aim_eye) && FinV(aim_cross) && Len(Sub(aim_eye, eye)) < 400.0f && Len(Sub(aim_cross, aim_eye)) > 1000.0f;
    if (aim_ok)
    {
      eye = aim_eye;
      // Which way the pitch field runs, measured once from Rare's own crosshair line (the yaw is atan2(x, z), as the guards').
      const float pa = std::asin(std::clamp(Sub(aim_cross, aim_eye).y / Len(Sub(aim_cross, aim_eye)), -1.0f, 1.0f)) * kDeg;
      if (g_pitch_sign == 0 && std::fabs(pitch) > 3.0f && std::fabs(pa) > 3.0f)
      {
        g_pitch_sign = (pitch > 0.0f) == (pa > 0.0f) ? 1 : -1;
        const V3 d = Sub(aim_cross, aim_eye);
        REXLOG_INFO("pdz_snap: view check: the pitch field {:+.2f} deg looks {:+.2f} deg up, so a positive field looks {}; the yaw "
                    "field {:.2f} against Rare's crosshair line {:.2f}",
                    pitch, pa, g_pitch_sign > 0 ? "UP" : "DOWN", yaw, std::atan2(d.x, d.z) * kDeg);
      }
    }
    const V3 fwd = Forward(yaw, pitch);
    const float range_cm = RangeCm();
    const float cone = float(REXCVAR_GET(pdz_snap_aim_cone_deg_Sat19Dec));

    // Testing: stand in front of an enemy, once per new value.
    if (const double near_m = REXCVAR_GET(pdz_snap_aim_test_near_Sat19Dec); near_m != g_test_near_done && pad == 0)
    {
      g_test_near_done = near_m;
      if (near_m != 0.0)
      {
        Candidate all[kMaxCandidates];
        const int n = Enemies(ctx, base, player, eye, fwd, range_cm, 181.0f, all, Cap(), 0, nullptr);
        std::sort(all, all + n, [](const Candidate &a, const Candidate &b) { return a.dist < b.dist; });
        const int pick = std::clamp(int(REXCVAR_GET(pdz_snap_aim_test_pick_Sat19Dec)), 0, std::max(0, n - 1));
        if (n > 0)
        {
          const float gy = LF(base, all[pick].who + kViewYaw);
          const V3 f = all[pick].pos;
          const V3 spot{f.x + std::sin(gy / kDeg) * float(near_m) * 100.0f, f.y, f.z + std::cos(gy / kDeg) * float(near_m) * 100.0f};
          const std::string warp = fmt::format("{:.1f} {:.1f} {:.1f} {:.1f} 0", spot.x, spot.y, spot.z, Wrap(gy + 180.0f));
          rex::cvar::SetFlagByName("pdz_test_warp", warp);
          REXLOG_INFO("pdz_snap: test: {} enemies within {:.0f} m; moving to {:.1f} m in front of {} (he stands at {:.0f} {:.0f} {:.0f}, "
                      "facing {:.1f}): pdz_test_warp \"{}\"",
                      n, range_cm / 100.0f, near_m, Id(base, all[pick].who), f.x, f.y, f.z, gy, warp);
        }
        else
        {
          REXLOG_INFO("pdz_snap: test: no living enemy within {:.0f} m to stand in front of", range_cm / 100.0f);
        }
        return;
      }
    }
    // Testing: face an enemy a known angle off, once per new value.
    if (const double face = REXCVAR_GET(pdz_snap_aim_test_face_Sat19Dec); face != g_test_face_done && pad == 0)
    {
      g_test_face_done = face;
      if (face != 0.0)
      {
        Candidate all[kMaxCandidates];
        const int n = Enemies(ctx, base, player, eye, fwd, range_cm, 181.0f, all, Cap(), 0, nullptr);
        // by distance here (the list comes by angle)
        std::sort(all, all + n, [](const Candidate &a, const Candidate &b) { return a.dist < b.dist; });
        const int pick = std::clamp(int(REXCVAR_GET(pdz_snap_aim_test_pick_Sat19Dec)), 0, std::max(0, n - 1));
        if (n > 0)
        {
          float ty, tp;
          FieldsFor(Sub(all[pick].chest, eye), ty, tp);
          SF(base, player + kViewYaw, Wrap(ty + float(face)));
          SF(base, player + kViewPitch, std::clamp(tp + float(face) * 0.5f, -80.0f, 80.0f));
          REXLOG_INFO("pdz_snap: test: {} enemies within {:.0f} m; faced {:.1f} deg beside and {:.1f} deg off the height of {} at {:.1f} m "
                      "(yaw {:.2f} -> {:.2f}, pitch {:.2f} -> {:.2f})",
                      n, range_cm / 100.0f, face, face * 0.5, Id(base, all[pick].who), all[pick].dist / 100.0f, yaw, Wrap(ty + float(face)),
                      pitch, std::clamp(tp + float(face) * 0.5f, -80.0f, 80.0f));
        }
        else
        {
          REXLOG_INFO("pdz_snap: test: no living enemy within {:.0f} m", range_cm / 100.0f);
        }
        return;
      }
    }

    // The enemies near the crosshair (a wider cone than the snap's, so one who enters the cone already has an answer).
    Candidate cand[kMaxCandidates];
    bool target_alive = false;
    const int n = mouse ? 0
                        : Enemies(ctx, base, player, eye, fwd, range_cm, std::min(45.0f, cone * 2.0f + 4.0f), cand, Cap(),
                                  s.turning ? s.target : 0, &target_alive);
    // Their points go to the renderer (the main view only: split screen is not read in this round).
    if (!mouse && !cover_owned)
    {
      Publish(cand, n);
    }

    // The log line of the last snap: the crosshair's colour, watched for a moment after the turn.
    if (s.watching)
    {
      s.watch_t += dt;
      const uint32_t under = L32(base, player + kUnder);
      const bool red = Ptr(under) && Colour(ctx, base, player, under) == 1;
      if (red || s.watch_t >= kRedWatchS)
      {
        s.watching = false;
        LogSnap(s, red ? fmt::format("YES ({:.2f} s after the turn)", s.watch_t).c_str()
                       : fmt::format("no (watched {:.2f} s)", s.watch_t).c_str());
      }
    }

    // The turn in progress.
    if (s.turning)
    {
      const float lx = LF(base, input + kInputLook), ly = LF(base, input + kInputLook + 4);
      const float stick = std::sqrt(lx * lx + ly * ly);
      const Candidate *k = nullptr;
      for (int i = 0; i < n; ++i)
      {
        if (cand[i].who == s.target)
        {
          k = &cand[i];
        }
      }
      // (round 4) his centre mass, worked out again every frame of the turn
      Answers turn_ans;
      {
        std::lock_guard<std::mutex> hold(g_lock);
        turn_ans = g_answers;
      }
      const bool turn_fresh = turn_ans.at_ns != 0 && NowNs() - turn_ans.at_ns < 500000000LL;
      const Aim aim_now = k ? AimOf(base, player, *k, turn_ans, turn_fresh) : Aim{};
      if (k)
      {
        NoteAim(s, aim_now);
      }
      // (round 3) the stick: a NEW push only. Is it turning the view away from him now (two frames running to count)?
      bool away = false;
      if (k && Fin(stick) && stick >= 0.2f)
      {
        float ay, ap;
        FieldsFor(Sub(aim_now.p, eye), ay, ap);
        away = TurnsAway(d_yaw, d_pitch, Wrap(ay - yaw), ap - pitch);
      }
      if (away && s.away0 && stick <= s.stick0 + 0.1f)
      {
        away = false; // it was already doing that when the trigger was pulled, no harder now
      }
      s.away_frames = away ? s.away_frames + 1 : 0;
      if (Fin(stick))
      {
        s.stick_max = std::max(s.stick_max, stick);
      }
      const float push = float(REXCVAR_GET(pdz_snap_aim_cancel_push_Sat19Dec));
      // (round 2) only a SCOPE's zoom stops a turn; the left trigger's small zoom (0.16) never does
      const float zoom_live = LF(base, player + kPlayerZoom);
      if (!REXCVAR_GET(pdz_snap_aim_scoped_Sat19Dec) && ZoomIsScope(zoom_live))
      {
        s.turning = false;
        s.cancelled = true;
        s.how = "STOPPED: the view zoomed as far as a scope";
        s.turned_s = s.t;
        s.end_err = k ? AngleDeg(fwd, Sub(aim_now.p, eye)) : -1.0f;
        LogSnap(s, "not watched (stopped)");
      }
      else if ((Fin(stick) && stick > s.stick0 + push) || s.away_frames >= 2)
      {
        s.turning = false;
        s.cancelled = true;
        s.how = s.away_frames >= 2 ? fmt::format("CANCELLED: the right stick turned away from him ({:.2f} at the press, {:.2f} now)", s.stick0, stick)
                                   : fmt::format("CANCELLED by a new push of the right stick ({:.2f} at the press, {:.2f} now)", s.stick0, stick);
        s.turned_s = s.t;
        s.end_err = k ? AngleDeg(fwd, Sub(aim_now.p, eye)) : -1.0f;
        LogSnap(s, "not watched (cancelled)");
      }
      else if (!k || !target_alive)
      {
        // he died, left the list or the wider cone: the turn ends where it is
        s.turning = false;
        s.turned_s = s.t;
        s.end_err = -1.0f;
        s.watching = true;
        s.watch_t = 0.0;
      }
      else
      {
        s.t += dt;
        const double x = s.T > 1e-4 ? std::min(1.0, s.t / s.T) : 1.0;
        const double e = x * x * (3.0 - 2.0 * x); // eased
        const double frac = s.s_prev < 0.9999 ? std::clamp((e - s.s_prev) / (1.0 - s.s_prev), 0.0, 1.0) : 1.0;
        s.s_prev = e;
        float ty, tp;
        const V3 to = Sub(aim_now.p, eye);
        FieldsFor(to, ty, tp);
        const float ry = Wrap(ty - yaw), rp = tp - pitch;
        SF(base, player + kViewYaw, Wrap(yaw + ry * float(frac)));
        SF(base, player + kViewPitch, std::clamp(pitch + rp * float(frac), -85.0f, 85.0f));
        s.last_yaw = Wrap(yaw + ry * float(frac));
        s.last_pitch = std::clamp(pitch + rp * float(frac), -85.0f, 85.0f);
        if (x >= 1.0)
        {
          s.turning = false;
          s.turned_s = s.t;
          s.end_err = AngleDeg(Forward(Wrap(yaw + ry * float(frac)), std::clamp(pitch + rp * float(frac), -85.0f, 85.0f)), to);
          s.watching = true;
          s.watch_t = 0.0;
        }
      }
      return;
    }

    // The press.
    if (!s.lt_down || was_down)
    {
      return;
    }
    // (2 a lean, 3 resting in cover, 4 leaned out; the cover work counts 0, 1 and 5 as out of cover)
    if (const uint32_t cover = L32(base, player + kCoverState); cover >= 2 && cover <= 4)
    {
      s.cover_press_ns = NowNs(); // (Sun 20 Dec, B4)
      REXLOG_INFO("pdz_snap: press: in cover (Rare's cover state {}): no turn here; the pop-out picks the target (its own 'cover pop-out' "
                  "or 'COVER SNAP' line follows if a lean-out starts)", cover);
      return;
    }
    if (mouse)
    {
      REXLOG_INFO("pdz_snap: press: no snap: the mouse is the last device used");
      return;
    }
    if (s.cooldown > 0.0)
    {
      REXLOG_INFO("pdz_snap: press: no snap: cooldown, {:.2f} s left", s.cooldown);
      return;
    }
    const Gun gun = HeldGun(base, player);
    if (!REXCVAR_GET(pdz_snap_aim_scoped_Sat19Dec))
    {
      if (gun.ok && gun.scoped)
      {
        REXLOG_INFO("pdz_snap: press: no snap: the {} is a SCOPED gun (x{:.2f} in Rare's data; pdz_snap_aim_scoped_Sat19Dec is off)",
                    GunName(gun.type), 1.0 / std::max(0.001, 1.0 - double(std::max(gun.most, gun.least))));
        return;
      }
      const float zoom_now = LF(base, player + kPlayerZoom);
      if (ZoomIsScope(zoom_now))
      {
        REXLOG_INFO("pdz_snap: press: no snap: the view is zoomed as far as a scope (Rare's zoom x{:.2f}; pdz_snap_aim_scoped_Sat19Dec is off)",
                    1.0 / std::max(0.001, 1.0 - double(zoom_now)));
        return;
      }
    }
    Answers ans;
    {
      std::lock_guard<std::mutex> hold(g_lock);
      ans = g_answers;
    }
    const double age_s = double(NowNs() - ans.at_ns) / 1e9;
    const bool fresh = ans.at_ns != 0 && age_s < 0.5;
    const Candidate *best = nullptr;
    int in_cone = 0;
    for (int i = 0; i < n; ++i)
    {
      const Candidate &k = cand[i];
      if (k.angle > cone)
      {
        continue;
      }
      ++in_cone;
      // (round 4) his six points only say whether he is in sight
      int seen_n = 0;
      std::string txt;
      for (uint32_t part = 0; part < kParts; ++part)
      {
        float ex = 0.0f, dr = 0.0f;
        const int sn = fresh ? Seen(ans, k.who, part, &ex, &dr) : -1;
        seen_n += sn == 1 ? 1 : 0;
        if (log)
        {
          txt += fmt::format(" {} {} ({:.0f} / drawn {:.0f})", PartName(part), sn, ex, dr);
        }
      }
      if (log)
      {
        const Aim a = AimOf(base, player, k, ans, fresh);
        REXLOG_INFO("pdz_snap: press: {} at {:.1f} deg, {:.1f} m:{}; {}; answers {:.3f} s old{}", Id(base, k.who), k.angle, k.dist / 100.0f, txt,
                    AimText(a.rare, a.dy, a.drawn, a.lo, a.hi, a.rare_have, a.rare_dy), age_s, seen_n > 0 ? " -> IN SIGHT" : "");
      }
      const int area_n = seen_n > 0 || !fresh ? 0 : AreaClear(ans, k.who);
      const bool open = seen_n == 0 && area_n < 2 && fresh && NothingInFront(ans, k.who);
      if ((seen_n > 0 || area_n >= 2 || open) && !best)
      {
        s.sight = open ? std::string(" | nothing drawn in front of him: in sight") : seen_n > 0 ? std::string() : fmt::format(" | far and small: {} of his 6 points clear within {:.0f} pixels", area_n, REXCVAR_GET(pdz_snap_aim_far_area_px_Sat19Dec));
        best = &k; // the list is sorted by angle: the first in sight is the nearest the crosshair
        if (!log)
        {
          break;
        }
      }
    }
    if (!best)
    {
      // (round 5) every press says why
      if (in_cone > 0)
      {
        std::string each;
        for (int i = 0; i < n; ++i)
        {
          if (cand[i].angle <= cone)
          {
            each += fmt::format("{}{} at {:.1f} deg, {:.1f} m: {}", each.empty() ? "" : "; ", Id(base, cand[i].who), cand[i].angle,
                                cand[i].dist / 100.0f, WhyHidden(ans, fresh, cand[i]));
          }
        }
        REXLOG_INFO("pdz_snap: press: no snap: {} enem{} within {:.0f} deg and {:.0f} m, none in sight: {}{}", in_cone, in_cone == 1 ? "y" : "ies",
                    cone, range_cm / 100.0f, each, fresh ? std::string() : " | NO ANSWER from Rare's depth: " + DepthState(ans));
      }
      else
      {
        Candidate wide[kMaxCandidates];
        const int wn = Enemies(ctx, base, player, eye, fwd, 20000.0f, 181.0f, wide, Cap(), 0, nullptr);
        if (wn == 0)
        {
          REXLOG_INFO("pdz_snap: press: no snap: no enemy within {:.0f} deg and {:.0f} m; no living enemy within 200 m at all", cone,
                      range_cm / 100.0f);
        }
        else
        {
          REXLOG_INFO("pdz_snap: press: no snap: no enemy within {:.0f} deg and {:.0f} m; the nearest to the crosshair is {} at {:.1f} deg, {:.1f} m "
                      "(within 2x the cone: {}; within the range: {})",
                      cone, range_cm / 100.0f, Id(base, wide[0].who), wide[0].angle, wide[0].dist / 100.0f,
                      wide[0].angle <= 2.0f * cone ? "yes" : "no", wide[0].dist <= range_cm ? "yes" : "no");
        }
      }
      return;
    }
    const Aim aim0 = AimOf(base, player, *best, ans, fresh);
    s.turning = true;
    g_turn_until_ns.store(NowNs() + int64_t(std::max(0.02, double(REXCVAR_GET(pdz_snap_aim_time_s_Sat19Dec))) * 1e9), std::memory_order_relaxed);
    s.target = best->who;
    s.t = 0.0;
    s.T = REXCVAR_GET(pdz_snap_aim_time_s_Sat19Dec);
    s.s_prev = 0.0;
    s.cooldown = REXCVAR_GET(pdz_snap_aim_cooldown_s_Sat19Dec);
    s.cancelled = false;
    s.how = "not cancelled";
    s.watching = false;
    s.who = Id(base, best->who);
    s.angle0 = AngleDeg(fwd, Sub(aim0.p, eye));
    s.dist0 = best->dist;
    s.end_err = -1.0f;
    s.count += 1;
    {
      // (round 3) the stick as it is at the press: this much never cancels
      const float lx0 = LF(base, input + kInputLook), ly0 = LF(base, input + kInputLook + 4);
      const float st0 = std::sqrt(lx0 * lx0 + ly0 * ly0);
      s.stick0 = Fin(st0) ? st0 : 0.0f;
      s.stick_max = s.stick0;
      float ay, ap;
      const V3 pt = aim0.p;
      FieldsFor(Sub(pt, eye), ay, ap);
      s.away0 = s.stick0 >= 0.2f && TurnsAway(d_yaw, d_pitch, Wrap(ay - yaw), ap - pitch);
      s.away_frames = 0;
      s.height = best->h;
      NoteAim(s, aim0);
    }
  }

  // From cover (cover4_Tue01Dec.cpp, Rare's capture at the start of a lean-out; the game thread): the point the pop-out should
  // end on, picked as out of cover but along the cover camera's own crosshair line. False = no snap (the pop-out as before).
  bool CoverPoint(PPCContext &ctx, uint8_t *base, uint32_t player, const float from[3], const float dir[3], float out[3], CoverRay ray)
  {
    if (!REXCVAR_GET(pdz_snap_aim_Sat19Dec) || !REXCVAR_GET(pdz_snap_aim_cover_Sat19Dec) || !base || !pdz::guestmem::Ok(base, player, 0x2000))
    {
      return false;
    }
    const uint32_t input = L32(base, player + kPlayerInput);
    if (!pdz::guestmem::Ok(base, input, 0x720))
    {
      return false;
    }
    const int32_t pad = int32_t(L32(base, input + kInputPad));
    if (pad < 0 || pad > 3)
    {
      return false;
    }
    State &s = StateOf(player);
    const bool log = REXCVAR_GET(pdz_snap_aim_log_Sat19Dec);
    const float depth = LF(base, input + kInputZoomDepth);
    // (a shot's pop-out has the trigger at 0; Rare may start the lean before the trigger reaches this file's own press line)
    // (Sun 20 Dec, B4) a press let go again less than 0.3 s before the lean-out started still counts
    const bool just_pressed = REXCVAR_GET(pdz_snap_aim_open_Sun20Dec) && s.cover_press_ns != 0 && NowNs() - s.cover_press_ns < 300000000ll;
    if (!(Fin(depth) && depth > 0.02f) && !just_pressed)
    {
      if (log)
      {
        REXLOG_INFO("pdz_snap: cover pop-out: no snap (the left trigger is not down: {:.2f}; a shot's pop-out)", depth);
      }
      return false;
    }
    const uint32_t cover_now = L32(base, player + kCoverState);
    if (pad == 0 && pdz::mouse::MouseIsLastDevice())
    {
      REXLOG_INFO("pdz_snap: cover pop-out (state {}): no snap: the mouse is the last device used", cover_now);
      return false;
    }
    const int64_t now = NowNs();
    if (now < s.cover_cool_until_ns)
    {
      REXLOG_INFO("pdz_snap: cover pop-out (state {}): no snap: cooldown, {:.2f} s left", cover_now, double(s.cover_cool_until_ns - now) / 1e9);
      return false;
    }
    if (!REXCVAR_GET(pdz_snap_aim_scoped_Sat19Dec))
    {
      const Gun gun = HeldGun(base, player);
      if (gun.ok && gun.scoped)
      {
        REXLOG_INFO("pdz_snap: cover pop-out: no snap: the {} is a SCOPED gun (x{:.2f} in Rare's data; pdz_snap_aim_scoped_Sat19Dec is off)",
                    GunName(gun.type), 1.0 / std::max(0.001, 1.0 - double(std::max(gun.most, gun.least))));
        return false;
      }
      if (ZoomIsScope(LF(base, player + kPlayerZoom)))
      {
        REXLOG_INFO("pdz_snap: cover pop-out (state {}): no snap: the view is zoomed as far as a scope", cover_now);
        return false;
      }
    }
    const V3 eye{from[0], from[1], from[2]};
    V3 fwd{dir[0], dir[1], dir[2]};
    const float fl = Len(fwd);
    if (!FinV(eye) || !FinV(fwd) || !(fl > 1e-3f))
    {
      return false;
    }
    fwd = {fwd.x / fl, fwd.y / fl, fwd.z / fl};
    const float cone = std::clamp(float(REXCVAR_GET(pdz_snap_aim_cone_deg_Sat19Dec)), 0.5f, 45.0f);
    const float range_cm = RangeCm();
    Candidate cand[kMaxCandidates];
    const int n = Enemies(ctx, base, player, eye, fwd, range_cm, cone, cand, Cap(), 0, nullptr);
    Answers ans;
    {
      std::lock_guard<std::mutex> hold(g_lock);
      ans = g_answers;
    }
    const double age_s = double(now - ans.at_ns) / 1e9;
    const bool fresh = ans.at_ns != 0 && age_s < 0.5;
    const Candidate *best = nullptr;
    const char *by = "Rare's depth";
    int asked = 0;
    for (int i = 0; i < n && !best; ++i)
    {
      for (uint32_t part = 0; part < kParts; ++part)
      {
        const int seen = fresh ? Seen(ans, cand[i].who, part) : -1;
        asked += seen >= 0 ? 1 : 0;
        if (seen == 1)
        {
          best = &cand[i]; // sorted by angle: the first in sight is the nearest the crosshair
          break;
        }
      }
      if (!best && fresh && AreaClear(ans, cand[i].who) >= 2)
      {
        best = &cand[i]; // (round 6) far and small: two of his points clear within a few pixels
        by = "Rare's depth, in the small area round his points";
      }
      if (!best && fresh && NothingInFront(ans, cand[i].who))
      {
        best = &cand[i];
        by = "Rare's depth: nothing drawn in front of him";
      }
    }
    // (round 5) Rare's depth has no answer about them (or was not asked about them): the bullets' ray from the cover camera to his aim
    // point decides. It starts 2 m out (Jo and her own cover stand nearer: Rare's own 2 m rule for this ray); a hit within 80 cm
    // of his point, or none, is him in sight.
    if (!best && n > 0 && (!fresh || asked == 0) && ray)
    {
      for (int i = 0; i < n && !best; ++i)
      {
        const V3 to = AimOf(base, player, cand[i], ans, false).p;
        const V3 d = Sub(to, eye);
        const float dl = Len(d);
        if (!(dl > 1.0f))
        {
          continue;
        }
        bool clear = dl < 280.0f;
        if (!clear)
        {
          const float a3[3] = {eye.x + d.x / dl * 200.0f, eye.y + d.y / dl * 200.0f, eye.z + d.z / dl * 200.0f}, b3[3] = {to.x, to.y, to.z};
          float h3[3] = {};
          clear = !ray(ctx, base, a3, b3, h3) || Len(Sub(V3{h3[0], h3[1], h3[2]}, to)) < 80.0f;
        }
        if (clear)
        {
          best = &cand[i];
          by = "the bullets' ray (Rare's depth had no answer)";
        }
      }
    }
    if (!best)
    {
      // every pop-out by the left trigger says why
      if (n > 0)
      {
        std::string each;
        for (int i = 0; i < n; ++i)
        {
          each += fmt::format("{}{} at {:.1f} deg, {:.1f} m: {}", each.empty() ? "" : "; ", Id(base, cand[i].who), cand[i].angle,
                              cand[i].dist / 100.0f, (!fresh || asked == 0) ? (ray ? "no answer, and the bullets' ray is blocked" : "no answer")
                                                                               : WhyHidden(ans, fresh, cand[i]).c_str());
        }
        REXLOG_INFO("pdz_snap: cover pop-out (state {}): no snap: {} enem{} within {:.0f} deg of the cover camera's crosshair and {:.0f} m, none in "
                    "sight: {}{}",
                    cover_now, n, n == 1 ? "y" : "ies", cone, range_cm / 100.0f, each,
                    (!fresh || asked == 0) ? " | Rare's depth: " + DepthState(ans) : std::string());
      }
      else
      {
        Candidate wide[kMaxCandidates];
        const int wn = Enemies(ctx, base, player, eye, fwd, 20000.0f, 181.0f, wide, Cap(), 0, nullptr);
        if (wn == 0)
        {
          REXLOG_INFO("pdz_snap: cover pop-out (state {}): no snap: no enemy within {:.0f} deg and {:.0f} m; no living enemy within 200 m at all",
                      cover_now, cone, range_cm / 100.0f);
        }
        else
        {
          REXLOG_INFO("pdz_snap: cover pop-out (state {}): no snap: no enemy within {:.0f} deg of the cover camera's crosshair and {:.0f} m; the "
                      "nearest to the crosshair is {} at {:.1f} deg, {:.1f} m (within 2x the cone: {}; within the range: {})",
                      cover_now, cone, range_cm / 100.0f, Id(base, wide[0].who), wide[0].angle, wide[0].dist / 100.0f,
                      wide[0].angle <= 2.0f * cone ? "yes" : "no", wide[0].dist <= range_cm ? "yes" : "no");
        }
      }
      return false;
    }
    const Aim aim = AimOf(base, player, *best, ans, fresh); // (round 4) his centre mass, as out of cover
    const V3 pt = aim.p;
    out[0] = pt.x, out[1] = pt.y, out[2] = pt.z;
    const double cool = std::max(0.0, double(REXCVAR_GET(pdz_snap_aim_cooldown_s_Sat19Dec)));
    s.cover_cool_until_ns = now + int64_t(cool * 1e9);
    s.cooldown = cool;
    s.turning = false;
    s.cover_count += 1;
    s.cover_who = Id(base, best->who);
    s.cover_watching = true;
    s.cover_watch_start_ns = now;
    REXLOG_INFO("pdz_snap: COVER SNAP {} player {:08X} -> {} | {:.1f} deg off the cover camera's crosshair | {:.1f} m | in sight by {} | {} | "
                "his point is the point this pop-out's lean holds the crosshair on (one step at its start; Rare's own steering turns the view)",
                s.cover_count, player, s.cover_who, AngleDeg(fwd, Sub(pt, eye)), Len(Sub(pt, eye)) / 100.0f, by,
                AimText(aim.rare, aim.dy, aim.drawn, aim.lo, aim.hi, aim.rare_have, aim.rare_dy));
    return true;
  }

  // (round 3) In cover the look step does not run every frame, so the enemies' points are asked from here: the player's auto-aim
  // update (aim_assist.cpp's sub_824EF078 hook; the game thread), which runs in cover. The rendered camera and its crosshair
  // line (the auto-aim object's far crosshair point): the one crosshair, in cover as out of it.
  void AimStep(PPCContext &ctx, uint8_t *base, uint32_t player, uint32_t autoaim)
  {
    if (!REXCVAR_GET(pdz_snap_aim_Sat19Dec) || !REXCVAR_GET(pdz_snap_aim_cover_Sat19Dec) || !base || !pdz::guestmem::Ok(base, player, 0x2000) ||
        !pdz::guestmem::Ok(base, autoaim, 0x60) || autoaim != player + kAutoAim)
    {
      return;
    }
    const uint32_t input = L32(base, player + kPlayerInput);
    if (!pdz::guestmem::Ok(base, input, 0x720))
    {
      return;
    }
    const int32_t pad = int32_t(L32(base, input + kInputPad));
    if (pad < 0 || pad > 3)
    {
      return;
    }
    State &s = StateOf(player);
    const uint32_t cover = L32(base, player + kCoverState);
    // the log line of the last snap from cover: did the pop-out end with a red crosshair
    if (s.cover_watching)
    {
      const double t = double(NowNs() - s.cover_watch_start_ns) / 1e9;
      const uint32_t under = L32(base, player + kUnder);
      const bool red = Ptr(under) && Colour(ctx, base, player, under) == 1;
      if (red || t >= kCoverWatchS)
      {
        s.cover_watching = false;
        REXLOG_INFO("pdz_snap: COVER SNAP {} -> {}: crosshair red: {}", s.cover_count, s.cover_who,
                    red ? fmt::format("YES ({:.2f} s after the pop-out began)", t) : fmt::format("no (watched {:.2f} s; cover state {} now)", t, cover));
      }
    }
    if (cover < 2 || cover > 4)
    {
      return;
    }
    if (pad == 0 && pdz::mouse::MouseIsLastDevice())
    {
      return; // the mouse
    }
    const uint32_t views = L32(base, kViews);
    const V3 cam = pdz::guestmem::Ok(base, views, 960) ? LV(base, views + 948) : LV(base, autoaim + kAimEye);
    V3 fwd = Sub(LV(base, autoaim + kAimCross), cam);
    const float fl = Len(fwd);
    if (!FinV(cam) || !FinV(fwd) || !(fl > 1000.0f))
    {
      return;
    }
    fwd = {fwd.x / fl, fwd.y / fl, fwd.z / fl};
    const float cone = std::clamp(float(REXCVAR_GET(pdz_snap_aim_cone_deg_Sat19Dec)), 0.5f, 45.0f);
    const float range_cm = RangeCm();
    Candidate cand[kMaxCandidates];
    const int n = Enemies(ctx, base, player, cam, fwd, range_cm, std::min(45.0f, cone * 2.0f + 4.0f), cand, Cap(), 0, nullptr);
    Publish(cand, n);
    if (static bool s_said = false; !s_said)
    {
      s_said = true;
      REXLOG_INFO("pdz_snap: in cover (Rare's cover state {}): the enemies' points are asked from the auto-aim step now ({} enem{} near the "
                  "crosshair of the rendered camera)", cover, n, n == 1 ? "y" : "ies");
    }
  }
} // namespace pdz::snap
