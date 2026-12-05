// Controller vibration on / off (Mon 30 Nov 2026; pdz_rumble, on by default). Players asked for a way to turn rumble
// off.
//
// Rare's own vibration setting is the Xbox profile's dashboard option (XPROFILE_OPTION_CONTROLLER_VIBRATION,
// 0x10040003, one of the eight profile settings Rare reads at 82508B98). There is no vibration option in the game's own
// menus, and on PC the SDK's profile always answers 3 ("on"), so in our build it can't be turned off from the game.
//
// Every guest rumble goes through one path: XamInputSetState -> the SDK's InputSystem::SetState, which zeroes the motor
// speeds for every pad while the SDK's own `vibration` setting is false (ModifyVibrationLevel). pdz_rumble drives that
// setting: from the settings file at start (the change callback, and once more after the settings reload) and live from
// the settings window's Controls tab. A rumble already running stops at the game's next motor update.
#include <string>
#include <string_view>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(pdz_rumble, true, "Input",
                    "Controller vibration (rumble) on every pad: campaign, co-op, Counter-Op, multiplayer and menus. Off = "
                    "no pad ever vibrates. The settings window's Controls tab: Vibration")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::rumble
{
  // The SDK's `vibration` setting (it lives in the SDK's DLL: set by name) follows pdz_rumble.
  void Apply()
  {
    const std::string want = REXCVAR_GET(pdz_rumble) ? "true" : "false";
    if (rex::cvar::GetFlagByName("vibration") != want)
    {
      rex::cvar::SetFlagByName("vibration", want);
      REXLOG_INFO("pdz_rumble: controller vibration {} (pdz_rumble)", want == "true" ? "ON" : "OFF: no pad vibrates");
    }
  }
} // namespace pdz::rumble

namespace
{
  [[maybe_unused]] const bool g_rumble_callback = [] {
    rex::cvar::RegisterChangeCallback("pdz_rumble", [](std::string_view, std::string_view) { pdz::rumble::Apply(); });
    return true;
  }();
} // namespace
