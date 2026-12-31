// developer_Sun20Dec.cpp - (Sun 20 Dec night, B3) the developer tools behind ONE setting, pdz_developer, OFF for players.
// The owner's own play folders switch it on in settings\developer.toml (a file of its own: never hardware.toml), read with the
// other settings files (utils.h LoadSettingsFiles). Applied once, after the settings files are read at the start:
//   - the keys of the developer tools do nothing (their binds are unregistered): F4 settings console, ` (backtick) log
//     console, F12 marks, Pause material inspector, F9 native / emulated output, F6 light reach steps, F7 long shadows,
//     F1 / Insert water A / B, Home lab blackout, Page Up / Page Down / End animation viewer, and the A / B keys of older
//     builds (F2, F5, F8, F10, F11) where they exist;
//   - both stick clicks together no longer open the material inspector, so a single stick click is never held back
//     (pdz_pt_inspector_pad_combo_Mon07Dec off);
//   - the press and pace logs players don't need are off (pdz_press_log_Wed16Dec, pdz_press_log_all_Sat19Dec,
//     pdz_rare_pace_log_Sat19Dec).
// Kept for everyone: Delete and R3 (path tracing off / on), F3 (frame rate), F7's achievements overlay where it has the key.
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/keybinds.h>

REXCVAR_DEFINE_BOOL(pdz_developer, false, "Debug",
                    "Developer tools (Sun 20 Dec night, B3): on = the test keys (F4 console, F12 marks, Pause inspector, F1 / F6 / F7 "
                    "/ F9 / Insert / Home / Page Up / Page Down / End), the stick-click inspector and the press logs. Off (players) = "
                    "none of them. Set it in settings\\developer.toml. Read at the start");
REXCVAR_DECLARE(bool, pdz_pt_inspector_pad_combo_Mon07Dec);
REXCVAR_DECLARE(bool, pdz_press_log_Wed16Dec);
REXCVAR_DECLARE(bool, pdz_press_log_all_Sat19Dec);
REXCVAR_DECLARE(bool, pdz_rare_pace_log_Sat19Dec);

namespace pdz::developer
{
  void Apply()
  {
    if (REXCVAR_GET(pdz_developer))
    {
      REXLOG_INFO("pdz_developer: ON (settings\\developer.toml): the test keys, the stick-click inspector and the press logs are there");
      return;
    }
    static constexpr const char *kBinds[] = {
        "bind_settings",           "bind_console",          "bind_mark_spot",        "bind_pt_inspector_Mon07Dec",
        "bind_native_output",      "bind_light_draw_distance", "bind_long_shadows",  "bind_transparency_water_ab",
        "bind_water_loop_ab",      "bind_test_lab_blackout", "bind_anim_viewer_next", "bind_anim_viewer_prev",
        "bind_anim_viewer_reset",  "bind_look_ab",          "bind_aim_ab",           "bind_ai_cover_ab",
        "bind_controls_ab",        "bind_game_fixes_ab",    "bind_latency_ab",       "bind_river_test_Fri25Dec"};
    for (const char *b : kBinds)
    {
      rex::ui::UnregisterBind(b);
    }
    REXCVAR_SET(pdz_pt_inspector_pad_combo_Mon07Dec, false);
    REXCVAR_SET(pdz_press_log_Wed16Dec, false);
    REXCVAR_SET(pdz_press_log_all_Sat19Dec, false);
    REXCVAR_SET(pdz_rare_pace_log_Sat19Dec, false);
    REXLOG_INFO("pdz_developer: off (players): {} test keys do nothing, the stick-click inspector and the press logs are off "
                "(settings\\developer.toml with pdz_developer = true brings them back)",
                sizeof(kBinds) / sizeof(kBinds[0]));
  }
} // namespace pdz::developer
