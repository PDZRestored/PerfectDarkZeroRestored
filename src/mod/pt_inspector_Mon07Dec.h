// pt_inspector_Mon07Dec.h - THE MATERIAL INSPECTOR (Mon 7 Dec 2026, p25): a hand-authoring tool for path tracing's material
// table, with its own key (bind_pt_inspector_Mon07Dec, default Pause; controller: both stick clicks held half a second).
// One press opens a panel for the surface under the crosshair: the world stands still (pdz_test_freeze_Tue01Dec) and no
// input reaches the game (the SDK's UI input blocker; the mouse stays with the panel). It shows the traced material (with
// path tracing on) and Rare's own data (Rare's crosshair ray: works with tracing off and on every level), changes the
// materials table on the spot (kind for the program or the piece, shinier / duller, undo; pt_data\materials_Mon07Dec.toml with
// a dated backup) and writes the owner's notes (typed text and quick tags) with a screenshot to
// MATERIAL_NOTES_<Day><Date>.md in the notes folder (pdz_pt_inspector_notes_dir_Mon07Dec). Nothing in gameplay changes: closing gives back everything as it was.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rex::ui
{
  class ImGuiDrawer;
}
namespace rex::input
{
  class InputSystem;
}

namespace pdz::inspector
{
  // Rare's own crosshair ray (the F12 pointer, restored_sounds_r3_Wed18Nov.cpp), answered on the game thread
  struct RarePoint
  {
    bool have = false, hit = false;
    uint32_t serial = 0;
    float eye[3] = {}, at[3] = {}, jo[3] = {};
    float dist_cm = 0.0f, yaw = 0.0f, pitch = 0.0f;
    int32_t surface = -1;
    std::string impact, ricochet, object, level;
    // the gameplay state's fingerprint (the open / close check): game clock (s), Jo's health, objects, their places and health summed
    double clock = 0.0, pos_sum = 0.0, health_sum = 0.0;
    float jo_health = 0.0f;
    uint32_t objects = 0;
    struct Obj
    {
      uint32_t addr = 0, cls = 0, kind = 0;
      float p[3] = {};
    };
    std::vector<Obj> each; // every object's place (the movers check)
  };
  uint32_t AskRarePoint();   // any thread: ask for an answer on the next game frame; returns the ask's serial
  RarePoint LastRarePoint(); // the last answer

  // From OnCreateDialogs: the panel, its key and the controller combo. input: the SDK's input system (may return null)
  void Init(rex::ui::ImGuiDrawer *drawer, std::function<rex::input::InputSystem *()> input);
  bool IsOpen();
  // the game thread, each pad read (test_harness.cpp's XInputGetState hook): the controller combo (both stick clicks)
  void OnPadState(uint8_t *base, uint32_t user, uint32_t state);
} // namespace pdz::inspector
