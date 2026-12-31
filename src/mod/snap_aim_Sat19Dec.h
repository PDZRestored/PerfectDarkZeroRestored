// Snap aim (Sat 19 Dec 2026, the owner: "an optional pull LEFT TRIGGER to SNAP AIM ... CALL OF DUTY STYLE, where it snaps to
// the enemy you're aiming CLOSEST to"). See snap_aim_Sat19Dec.cpp.
#pragma once
#include <cstdint>

struct PPCContext;

namespace pdz::snap
{
  // The look update's last step (mouse_look.cpp's hook on sub_825AF590: player, view, f2 = dt). Game thread.
  void LookStep(PPCContext &ctx, uint8_t *base, uint32_t player, uint32_t view, double dt);
  // (round 2) From cover: cover4_Tue01Dec.cpp asks at Rare's capture for a lean-out (from = the cover camera, dir = its crosshair
  // line). True = out is the point (on the enemy nearest the crosshair) the pop-out should end on.
  // (round 5) ray = the bullets' ray (from, to, hit out; true = something was hit), asked only when Rare's depth has no answer.
  using CoverRay = bool (*)(PPCContext &ctx, uint8_t *base, const float from[3], const float to[3], float hit[3]);
  bool CoverPoint(PPCContext &ctx, uint8_t *base, uint32_t player, const float from[3], const float dir[3], float out[3], CoverRay ray);
  // (Mon 21 Dec) who the newest snap from cover took (for the cover work's one line per lean). Game thread.
  const char *CoverWho(uint32_t player);
  // (round 5) The renderer's notes for the "no answer" log lines (see g_depth_note in the .cpp).
  void DepthNote(int what);
  // (cover round A) a snap turn is running now (for the every-button press log).
  bool TurningNow();
  // (round 3) Every frame from the player's auto-aim update (aim_assist.cpp): in cover it asks Rare's depth about the enemies
  // near the crosshair, as the look step does out of cover (the look step does not run while Jo rests in cover).
  void AimStep(PPCContext &ctx, uint8_t *base, uint32_t player, uint32_t autoaim);

  // --- the "is he DRAWN there" test: three threads, nothing of it depends on path tracing ---
  // True while the depth probes are wanted (the switch is on and a pad player asked within the last second).
  bool DepthWanted();
  // Rare's light pre-pass, the guest's render thread (lab_dark_patches.cpp's hook on sub_826043E0): the view's
  // world-to-view matrix (16 big-endian floats), kept with the draw record counter.
  void NoteViewMatrix(const uint8_t *base, uint32_t matrix);
  // The matrix of the pass a draw record belongs to: view = rot * world + pos (rot: 3 rows of 3). False = none noted.
  bool ViewFor(uint32_t record_sequence, float rot[9], float pos[3]);

  constexpr uint32_t kMaxProbes = 48; // (round 6: 8 enemies, was 4)
  struct Probe
  {
    float world[3] = {};
    uint32_t who = 0; // the character
    uint32_t part = 0; // which of his six points (0 head .. 5 shins)
  };
  struct ProbeSet
  {
    uint32_t serial = 0;
    uint32_t count = 0;
    Probe p[kMaxProbes];
  };
  // The host's render thread (native_fx_Tue01Dec.cpp, at Rare's sun / ambient draw of the main view): the newest points.
  bool TakeProbes(ProbeSet &out);
  struct Answer
  {
    uint32_t who = 0, part = 0;
    bool on_screen = false; // the point is in front of the camera and inside the picture
    float expected_cm = 0.0f; // the point's distance along the view
    float drawn_cm = -1.0f;   // what Rare's depth holds at its pixel (-1 = nothing drawn there / not read)
    float u = 0.0f, v = 0.0f; // where in the picture (0..1)
    float near_cm = -1.0f; // (round 6) a small far target: of the pixels round it, the drawn depth nearest to his own (-1 = not read)
  };
  // (round 6) The small area round the points of an enemy at this distance: pixels each way of a 1280 wide picture (0 = the one pixel).
  float FarAreaPx(float expected_cm);
  void PutAnswers(uint32_t serial, const Answer *answers, uint32_t count);
  int32_t DepthXSign(); // testing: pdz_snap_aim_depth_x_sign_Sat19Dec
} // namespace pdz::snap
