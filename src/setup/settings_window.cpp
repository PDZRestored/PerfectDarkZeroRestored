// PDZ Restored: the settings launch window (see settings_window.h).
#include "../mod/gameplay_preset_Fri04Dec.h"
#include "../mod/mp_music_custom.h"
#include "screens_Fri04Dec.h"
#include "disc_languages_Wed02Dec.h"
#include "settings_window.h"
#include "../pdz_version.h"

#include "map_packs.h"
#include "setup_window.h"
#include "theme.h"
#include "update_check.h"
#include "../utils.h" // SettingsDir (SaveSettingLine)
#include "../mod/render/native/native_dxc.h" // DeveloperBuild
#include "../mod/render/native/pt_card_Tue22Dec.h" // (Tue 22 Dec) the Path tracing row: can this PC run it
#include "../mod/minigame_input.h"            // the Locktopus: the shared pick step and Rare's pin rules

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <fmt/xchar.h>
#include <rex/cvar.h>
#include <rex/graphics/video_mode_util.h> // the Resolution row reads a saved size as the game does
#include <rex/logging.h>
#include <rex/ui/keybinds.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "uxtheme.lib")

REXCVAR_DEFINE_BOOL(pdz_settings_show, true, "Setup",
                    "The settings window before every start (PDZ Restored Settings); its \"Don't show this again\" "
                    "sets it false. Shift held at launch, or --pdz_settings_open, shows it anyway");
REXCVAR_DEFINE_BOOL(pdz_settings_open, false, "Setup",
                    "Show the settings window at this start (the \"PDZ Restored Settings\" launcher passes it)");
REXCVAR_DEFINE_STRING(pdz_map_packs_install, "", "Setup",
                      "Map pack package files to install at this start, separated by ';' (the same checks and repairs "
                      "as the settings window's Add; for scripts and tests). One line per file in the log");
REXCVAR_DEFINE_STRING(pdz_settings_test_tab_flash, "", "Testing",
                      "TESTING TOOL: the settings window clicks each tab in turn and writes what the window shows "
                      "after every message it handles next (each control's own paint) as flash_tab<N>_<step>.bmp "
                      "into this folder, then closes without saving. Shows whether a tab change draws the new page "
                      "in one go or control by control");
REXCVAR_DEFINE_STRING(pdz_settings_test_pad, "", "Testing",
                      "TESTING TOOL: 'file|items': controller presses played into the settings window instead of a "
                      "real pad's (items: LB RB UP DOWN LEFT RIGHT A B END, comma separated, one every 0.5 s), with "
                      "one line per press written to the file: the tab, the control that has the focus and the "
                      "Gameplay choice before the press is handled. Empty = off");
REXCVAR_DEFINE_STRING(pdz_settings_test_capture, "", "Testing",
                      "TESTING TOOL: the settings window shows each tab in turn, writes it as tab<N>.bmp into this "
                      "folder and closes itself (the close box: the game doesn't start)");
REXCVAR_DEFINE_STRING(pdz_settings_test_rebind, "", "Testing",
                      "TESTING TOOL: the settings window rebinds on the Controls tab through its own capture path and "
                      "then presses Play. ';'-separated '<keybind cvar>[:2]=<input>', input one of LButton, RButton, "
                      "MButton, XButton1, XButton2, WheelUp, WheelDown, WheelLeft, WheelRight (posted as the Windows "
                      "messages), Key:<vk hex>:<scan hex>[:ext] (a WM_KEYDOWN), Raw:<button 6-32> (a Raw Input button "
                      "state), Esc. A clash is answered with pdz_settings_test_answer. Every step is logged");
REXCVAR_DEFINE_INT32(pdz_settings_test_dpi, 0, "Testing",
                     "TESTING TOOL: lay the settings window, the setup windows and the message boxes out for this "
                     "DPI (96 = 100 %, 144 = 150 %) instead of the screen's; 0 = the screen's");
REXCVAR_DEFINE_INT32(pdz_settings_test_refresh_hz, 0, "Testing",
                     "TESTING TOOL: the Frame rate tab's Campaign note describes a screen of this refresh rate (e.g. "
                     "144) instead of the monitor's; 0 = the monitor's. Only the note's text: nothing else changes");
REXCVAR_DEFINE_STRING(pdz_settings_test_answer, "swap", "Testing",
                      "TESTING TOOL: the answer pdz_settings_test_rebind gives when an input is already used: swap, "
                      "both or cancel");
REXCVAR_DEFINE_STRING(pdz_settings_test_dial, "", "Testing",
                      "TESTING TOOL: the settings window plays the Locktopus tab's practice dial by itself, "
                      "';'-separated runs of keys, mouse, ignore (the inputs the Mouse / Keys choice leaves out must "
                      "not move the pick) or click (Click to test: the dial's own click, Esc, Space and focus "
                      "messages; mouse counts must move the pick only while it is active), each on a new lock from a "
                      "fixed seed, through the dial's own step (the game's steering code and Rare's pin rules) with "
                      "simulated keys or mouse counts. Every step that matters is logged; with "
                      "pdz_settings_test_capture each run's end is captured as dial_<n>.bmp")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_setup_quiet);
REXCVAR_DECLARE(bool, pdz_fix_minigame_keyboard);
REXCVAR_DECLARE(std::string, pdz_minigame_inputs);
REXCVAR_DECLARE(double, pdz_minigame_mouse_counts);
REXCVAR_DECLARE(bool, pdz_update_check);
REXCVAR_DECLARE(bool, pdz_setup_restarted); // first_run.cpp: setup's own restart after adding TU3

namespace pdz::settings_ui
{
  namespace fs = std::filesystem;

  namespace
  {
    // ---- the settings files: only the lines the window owns ----

    std::vector<std::string> ReadLines(const fs::path &p)
    {
      std::vector<std::string> lines;
      std::ifstream f(p, std::ios::binary);
      std::string line;
      while (std::getline(f, line))
      {
        if (!line.empty() && line.back() == '\r')
        {
          line.pop_back();
        }
        lines.push_back(line);
      }
      return lines;
    }

    bool LineIsKey(const std::string &line, const std::string &key)
    {
      size_t i = line.find_first_not_of(" \t");
      if (i == std::string::npos || line.compare(i, key.size(), key) != 0)
      {
        return false;
      }
      i += key.size();
      while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
      {
        ++i;
      }
      return i < line.size() && line[i] == '=';
    }

    // `key = value` in place of `line`, keeping the line's trailing comment (at its column where it fits).
    std::string ReplaceValue(const std::string &line, const std::string &key, const std::string &value)
    {
      std::string out = key + " = " + value;
      const size_t eq = line.find('=');
      size_t v = eq == std::string::npos ? std::string::npos : line.find_first_not_of(" \t", eq + 1);
      size_t end = line.size();
      if (v != std::string::npos)
      {
        if (line[v] == '"')
        {
          end = v + 1;
          while (end < line.size() && line[end] != '"')
          {
            end += line[end] == '\\' ? 2 : 1;
          }
          end = std::min(end + 1, line.size());
        }
        else
        {
          end = line.find_first_of(" \t#", v);
          end = end == std::string::npos ? line.size() : end;
        }
      }
      const size_t hash = line.find('#', end);
      if (hash != std::string::npos)
      {
        out += std::string(out.size() + 1 < hash ? hash - out.size() : 1, ' ') + line.substr(hash);
      }
      return out;
    }

    // Sets `key = value` (value already TOML: "\"x\"", "true", "2.0") in place where the key is (its comment kept),
    // else after the window's section marker (or at the end); an empty value removes the line. Everything else stays
    // as it is.
    void WriteKeys(const fs::path &p, const std::vector<std::pair<std::string, std::string>> &keys)
    {
      std::vector<std::string> lines = ReadLines(p);
      const std::string marker = "# --- Settings window (PDZ Restored Settings) ---";
      for (const auto &[key, value] : keys)
      {
        bool done = false;
        for (size_t i = 0; i < lines.size(); ++i)
        {
          if (LineIsKey(lines[i], key))
          {
            if (value.empty())
            {
              lines.erase(lines.begin() + ptrdiff_t(i));
            }
            else
            {
              lines[i] = ReplaceValue(lines[i], key, value);
            }
            done = true;
            break;
          }
        }
        if (done || value.empty())
        {
          continue;
        }
        auto at = std::find(lines.begin(), lines.end(), marker);
        if (at == lines.end())
        {
          lines.push_back("");
          lines.push_back(marker);
          at = lines.end() - 1;
        }
        // After the marker and its comment lines.
        auto insert = at + 1;
        while (insert != lines.end() && !insert->empty() && (*insert)[0] == '#')
        {
          ++insert;
        }
        while (insert != lines.end() && !insert->empty())
        {
          ++insert;
        }
        lines.insert(insert, key + " = " + value);
      }
      std::ofstream f(p, std::ios::binary | std::ios::trunc);
      for (const std::string &line : lines)
      {
        f << line << "\r\n";
      }
    }

    // The value of `key` in the settings file (the line WriteKeys would replace; quotes and a trailing comment
    // dropped), or "" if the file has no such line.
    std::string FileValue(const fs::path &p, const std::string &key)
    {
      for (const std::string &line : ReadLines(p))
      {
        if (!LineIsKey(line, key))
        {
          continue;
        }
        const size_t v = line.find_first_not_of(" \t", line.find('=') + 1);
        if (v == std::string::npos)
        {
          return {};
        }
        if (line[v] == '"')
        {
          const size_t end = line.find('"', v + 1);
          return line.substr(v + 1, end == std::string::npos ? std::string::npos : end - v - 1);
        }
        const size_t end = line.find_first_of(" \t#", v);
        return line.substr(v, end == std::string::npos ? std::string::npos : end - v);
      }
      return {};
    }

    // A setting's saved value as the window shows it, or "" when it isn't set (the compiled default applies).
    // - Registered now (the exe's and the core's settings): its value, "" while it is still the compiled default.
    // - Not registered yet (the GPU plugin's, e.g. vsync: the window opens before rexgpu-xenos.dll loads, so the
    //   registry has no value for it; the SDK applies the file's value when the plugin registers it): the file's.
    std::string SavedValue(const fs::path &settings_file, const std::string &key)
    {
      if (rex::cvar::GetFlagInfo(key))
      {
        return rex::cvar::GetFlagSource(key) == rex::cvar::Source::kDefault ? std::string()
                                                                            : rex::cvar::GetFlagByName(key);
      }
      return FileValue(settings_file, key);
    }

    // Render scale's choices (100% = no line: the native renderer's own pick for the screen) as pdz_native_scale
    // for a screen of this height. 75% and 50% are never the same value where a smaller one exists (at 2160p both
    // used to give 2), so a saved choice reads back as itself.
    int ScaleForChoice(int choice, int screen_height)
    {
      const int base = std::clamp(int((screen_height + 360) / 720), 1, 3);
      const int v75 = std::max(1, int(std::lround(base * 0.75)));
      const int v50 = std::max(1, int(std::lround(base * 0.5)));
      return choice == 1 ? v75 : choice == 2 ? (v50 == v75 && v75 > 1 ? v75 - 1 : v50) : base;
    }

    // The Render scale row's segments, left to right: 200%, 150%, 100%, 75%, 50%. A "choice" is the segment's
    // distance from 100%: -2 and -1 = supersampling (pdz_supersample 200 / 150; pdz_native_scale stays the screen's
    // own), 0 = 100%, 1 and 2 = ScaleForChoice.
    constexpr int kScaleSeg100 = 2;

    std::wstring W(const std::string &s) { return std::wstring(s.begin(), s.end()); }

    // A text value as TOML writes it, and back (a folder's backslashes).
    std::string TomlText(const std::string &s)
    {
      std::string out = "\"";
      for (char c : s)
      {
        if (c == '\\' || c == '"')
        {
          out += '\\';
        }
        out += c;
      }
      return out + "\"";
    }
    std::string FromTomlText(const std::string &v)
    {
      if (v.size() < 2 || v.front() != '"' || v.back() != '"')
      {
        return v;
      }
      std::string out;
      for (size_t i = 1; i + 1 < v.size(); ++i)
      {
        i += v[i] == '\\' && i + 2 < v.size() ? 1 : 0;
        out += v[i];
      }
      return out;
    }

    // ---- the PC ----

    struct Monitor
    {
      std::wstring device, label;
      DWORD width = 0, height = 0, hz = 0;
      bool primary = false;
    };

    std::vector<Monitor> Monitors()
    {
      std::vector<Monitor> out;
      for (const pdz::screens::Screen &s : pdz::screens::All())
      {
        Monitor mon;
        mon.device = s.device;
        mon.width = s.width;
        mon.height = s.height;
        mon.hz = s.hz;
        mon.primary = s.primary;
        mon.label = fmt::format(L"{}{}: {} x {}, {} Hz", s.name.empty() ? fmt::format(L"Screen {}", out.size() + 1) : s.name,
                                mon.primary ? L" (main)" : L"", mon.width, mon.height, mon.hz);
        out.push_back(mon);
      }
      return out;
    }

    std::vector<std::pair<DWORD, DWORD>> Modes(const std::wstring &device)
    {
      std::set<std::pair<DWORD, DWORD>> modes;
      DEVMODEW m{};
      m.dmSize = sizeof(m);
      for (DWORD i = 0; EnumDisplaySettingsW(device.c_str(), i, &m); ++i)
      {
        if (m.dmPelsWidth >= 1280 && m.dmPelsHeight >= 720)
        {
          modes.insert({m.dmPelsWidth, m.dmPelsHeight});
        }
      }
      std::vector<std::pair<DWORD, DWORD>> v(modes.rbegin(), modes.rend());
      return v;
    }

    // Field of view: pdz_fov_scale multiplies Rare's 58 degree 4:3 horizontal FOV (fov_tuning.cpp); across a 16:9
    // screen that is 2 atan(4/3 tan(29 deg x scale)): 72.9 degrees at 1.0 (Rare's), 103.4 at the cvar's 1.5.
    constexpr int kFovMinDegrees = 73;  // Rare's (scale 1.0, 72.9 across 16:9)
    constexpr int kFovMaxDegrees = 103; // scale 1.494
    constexpr double kPi = 3.14159265358979323846;

    double FovDegreesOfScale(double scale)
    {
      return 2.0 * std::atan(4.0 / 3.0 * std::tan(29.0 * scale * kPi / 180.0)) * 180.0 / kPi;
    }

    double FovScaleOfDegrees(double degrees)
    {
      return 2.0 * std::atan(0.75 * std::tan(degrees * 0.5 * kPi / 180.0)) * 180.0 / kPi / 58.0;
    }

    // The slider's position: whole degrees, Rare's at the left end.
    int FovPositionOfScale(double scale)
    {
      return scale <= 1.0005 ? kFovMinDegrees
                             : std::clamp(int(std::lround(FovDegreesOfScale(scale))), kFovMinDegrees, kFovMaxDegrees);
    }

    double FovScaleOfPosition(int position)
    {
      return position <= kFovMinDegrees ? 1.0 : FovScaleOfDegrees(double(std::min(position, kFovMaxDegrees)));
    }

    std::wstring FovText(int position)
    {
      return position <= kFovMinDegrees ? fmt::format(L"{}\u00B0 (Rare's)", kFovMinDegrees)
                                        : fmt::format(L"{}\u00B0", position);
    }

    // Guard voices: pdz_guard_voice_db (voice_volume.cpp: every character's speech, XACT speech_characters), whole dB.
    constexpr int kVoiceMinDb = -12, kVoiceMaxDb = 9, kVoiceDefaultDb = 0;
    std::wstring VoiceText(int db)
    {
      return db == 0 ? std::wstring(L"0 dB (Rare's)") : fmt::format(L"{:+d} dB", db);
    }

    // Music: the player's own MP3s (pdz_mp_music_custom_volume_db), whole dB over the game's own music level.
    constexpr int kMusicMinDb = -30, kMusicMaxDb = 12;

    std::wstring AutoNote(DWORD hz)
    {
      if (hz >= 239)
      {
        return fmt::format(L"Your screen runs at {} Hz, so the campaign plays at 120 fps, on every other refresh.", hz);
      }
      if (hz > 122)
      {
        // No display switch since VSync Auto went (2026-11-06): On plays at half the refresh.
        return fmt::format(L"Your screen runs at {} Hz. With VSync On the campaign plays at {:.0f} fps. Choose VRR on "
                           L"the Display tab if G-Sync or FreeSync is on in your graphics driver, or set your screen "
                           L"to 120 Hz in Windows for 120 fps.",
                           hz, hz / 2.0);
      }
      if (hz >= 119)
      {
        return fmt::format(L"Your screen runs at {} Hz, so the campaign plays at 120 fps.", hz);
      }
      return fmt::format(L"Your screen runs at {} Hz, so the campaign plays at 60 fps.", hz);
    }
    // The Campaign row's note: the Auto note, then co-op's rule (game_pace.cpp: co-op levels keep the 60 divider and
    // the Split screen cap; only single player levels run at the paced 120).
    std::wstring CampaignNote(DWORD hz)
    {
      if (REXCVAR_GET(pdz_settings_test_refresh_hz) > 0)
      {
        hz = DWORD(REXCVAR_GET(pdz_settings_test_refresh_hz));
      }
      return AutoNote(hz) + L"\nCo-op shares the screen, so it uses the Split screen setting.";
    }

    // ---- the window ----

    // The VSync / VRR choices' help lines: On (pdz_present_pacing fixed), VRR (vrr), Off (vsync off).
    constexpr const wchar_t *kVsyncHelp[3] = {
        L"Recommended. Locked to your screen's refresh: smooth at 60 and 120 Hz. On a 144 / 165 Hz screen without VRR "
        L"this runs at 72 fps; use VRR there if your screen and driver have it.",
        L"Only if G-Sync or FreeSync really works for this display (switched on in the graphics driver and the TV). If "
        L"it doesn't, frames repeat a few times a second and the picture skips: choose On.",
        L"Off can cause tearing and judder. Only turn it off for testing.",
    };

    enum Tab
    {
      kTabDisplay,
      kTabGraphics, // 0.9.5: what changes the look
      kTabPathTracing, // (Wed 30 Dec) directly under Graphics: Path tracing, Frame generation, DLSS
      kTabFrameRate,
      kTabGameplay, // 0.9.5: what changes play
      kTabMusic,    // (Fri 4 Dec) the player's own music in multiplayer
      kTabPacks,
      kTabControls,
      kTabLocktopus, // (Mon 30 Nov night) the Locktopus group, moved off the Controls tab to a tab of its own
      kTabAdvanced,
      kTabCount,
    };

    enum Id
    {
      kTabs = 100,
      kTabButton0 = 180, // ..188: the side bar's tabs (clear of every other id)
      kMonitor = 101,
      kMode,
      kResolution,
      kScale,
      kVsync,
      kFov,
      kFovValue,
      kFovDefault,
      kWindowedNote,
      kCampaign,
      kCampaignNote,
      kMultiplayer,
      kMultiplayerNote,
      kSplitCap,     // Frame rate: Split screen Auto / 60 / 40 / 30 (pdz_splitscreen_cap)
      kSplitCapNote,
      kPackName0 = 200,
      kPackMaps0 = 210,
      kPackStatus0 = 220,
      kPackButton0 = 230,
      kPackAddFiles = 240,
      kPackCheck,
      kSensitivity = 300,
      kSensitivityLabel,
      kInvert,
      kZoomSteps,
    kVibration, // (Mon 30 Nov) pdz_rumble
      kWheelZoom, // (1.0.3.1: Mouse wheel zoom, pdz_mouse_wheel_zoom)
      kBindList,
      kBindChange1,
      kBindChange2,
      kBindClear,
      kBindReset,
      kBindWarning, // Controls: the Start-has-no-menu-key warning line (empty when there is nothing to say)
      kLockHeading, // the Locktopus group's heading: no control since it has its own tab (Mon 30 Nov night); the id stays reserved
      kLockInputsLabel,
      kLockInputs,  // Mouse / Keys / Both (pdz_minigame_inputs)
      kLockSensLabel,
      kLockSens,    // the mouse sensitivity trackbar (pdz_minigame_mouse_counts)
      kLockLow,
      kLockHigh,
      kLockKeys,    // the keys, as text
      kLockDial,    // the practice dial (owner-drawn)
      kLockNewLock,
      kLockDifficulty, // the practice dial's Agent / Secret Agent / Perfect Agent (Rare's radius)
      kLockName,    // the practice lock's name, under the dial
      kOpenSettings = 400,
      kOpenLogs,
      kRebuild,
      kReset,
      kNetwork,
      kUpdateCheck, // Advanced: "Check for updates" (pdz_update_check)
      kUpdateOpen,  // the side bar: "Open download page", shown when a newer release is out
      kHelp = 500,
      kDontShow,
      kSafe,
      kPlay,
      kVoiceVol = 600, // Gameplay (under Stealth): Guard voices slider (pdz_guard_voice_db)
      kVoiceVolValue,
      kVoiceVolDefault,
      // Graphics (0.9.5). Render scale (kScale) is on this tab too.
      kGfxUpscale = 640, // Smooth / Sharpen / FSR (present_effect)
      kGfxAA,            // None / FXAA / SMAA (swap_post_effect)
      kGfxMsaaUnused,    // was the 2x MSAA switch (native_2x_msaa does nothing in this game); the id stays reserved
      kGfxAniso,         // Rare's / 2x / 4x / 8x / 16x (anisotropic_override)
      kGfxFar,           // switch (pdz_far_lighting)
      kGfxFarBeams,      // no control since the Visual preset row (pdz_far_lighting_beams: on with either preset); the id stays reserved
      kGfxLongShadows,   // Off / 40 m / 60 m / 80 m (pdz_long_shadows, pdz_long_shadows_distance 2 / 3 / 4)
      kGfxPreset,        // Visual preset: Performance / Quality / Custom (the four rows below show for Custom only)
      kGfxBeamsFull,     // switch (pdz_far_lighting_beams_no_fade)
      kGfxSpRate,        // Auto / 120 fps / 60 fps (pdz_sp_auto, pdz_sp_120: the same choices as the Frame rate tab's Campaign row; each follows the other)
      kGfxLookUnused,    // was the Look row (not ready: no row since Fri 4 Dec); the id stays reserved
      // Gameplay (0.9.5).
      kPlayPreset = 660, // Restored / Original / Custom (Thu 19 Nov): the gameplay switches at once; Custom shows them
      kPlayNote,
      kPlayCover,        // switch (pdz_ai_cover_fixes)
      kPlayStealth,      // switch (pdz_lab_guard_stealth)
      kPlayAim,          // switch (pdz_aim_still_lock, pdz_aim_respect_headshots, pdz_aim_assist_zoomed)
      kPlaySounds,       // switch (pdz_restored_sounds) (Thu 19 Nov)
      kPlayModes,        // switch (pdz_restored_modes_maps_Thu03Dec) (Thu 3 Dec): always shown, not part of Restored / Original
      kPlaySnapAim,      // switch (pdz_snap_aim_Sat19Dec) (Sat 19 Dec; Sun 20 Dec: one of Custom's rows)
      kPlayRolls,        // switch (the cover rolls: kRollKeys) (Sun 20 Dec): one of Custom's rows
      // Display (Wed 2 Dec).
      kUltrawide = 690,  // Aspect ratio: Auto / 16:9 / 16:10 / 21:9 / 32:9 (pdz_ultrawide_Mon30Nov)
      kLanguage = 691,   // (Wed 2 Dec) the languages on the disc (user_language)
      kHudIcon = 692,    // switch (pdz_hud_briefing_icon_Sun20Dec) (Sun 20 Dec)
      // Graphics (Tue 22 Dec, the owner 22:40): the Path tracing row and the line under it.
      kGfxPathTracing = 693, // switch (pdz_pt_full_Thu03Dec, with pdz_pt_recommended and pdz_pt_glass_slots_Mon07Dec when turned on)
      kGfxPathTracingNote = 694, // (no control since Tue 29 Dec: the reason shows in the help strip; the id stays reserved)
      // (Tue 29 Dec) two more path tracing rows, for slower cards
      kGfxDlss = 695,     // Quality / Balanced / Performance / Ultra Performance (pdz_pt_dlss_quality_Fri04Dec)
      kGfxFrameGen = 696, // Off / 2x / 3x / 4x / Auto (pdz_pt_frame_gen_Sat05Dec: "0", "1", "2", "3", "auto"; a row of choices since 2.0.3)
      // Music (Fri 4 Dec).
      kMusicFolder = 700, kMusicBrowse, kMusicOpen, kMusicDefault, kMusicCount, kMusicVol, kMusicVolValue, kMusicVolDefault, kMusicNote,
    };

    struct Ui
    {
      Context ctx;
      std::vector<int> languages; // (Wed 2 Dec) the Language row's user_language per item
      HWND window = nullptr, tabs = nullptr, help = nullptr;
      HFONT font = nullptr, bold = nullptr;
      int dpi = 96;
      int tab = kTabDisplay;
      std::vector<HWND> page[kTabCount];
      std::map<HWND, std::wstring> help_of;
      std::wstring tab_help[kTabCount];
      std::vector<Monitor> monitors;
      std::vector<std::pair<DWORD, DWORD>> modes;
      bool res_extra = false; // modes' last entry is the settings file's size, not one this display lists
      Choice choice = Choice::kQuit;
      bool done = false;
      bool save_on_close = true; // the close box saves like Play (0.9.2); the capture test closes without saving
      // Controls: each row's bind tokens (keybind value split at ','), and the rebind in progress.
      HWND list = nullptr;
      std::vector<std::vector<std::string>> binds;
      int cap_row = -1, cap_slot = 0;
      bool cap_by_click = false; // started by a click on the row (its double-click's second click is ignored)
      DWORD cap_started = 0;
      unsigned long raw_prev = 0;
      bool raw_registered = false;
      bool testing = false; // pdz_settings_test_rebind: no message boxes, answers from pdz_settings_test_answer
      // The look (theme.h): fonts, segmented choices (group id -> its buttons and choice), switches, button styles.
      theme::Fonts tf;
      struct Segmented
      {
        std::vector<HWND> parts;
        std::vector<std::wstring> labels;
        int sel = 0;
      };
      std::map<int, Segmented> segs;
      std::map<int, int> seg_group; // a segment button's id -> its group's id
      std::map<int, bool> toggles;  // a switch's id -> on
      // Graphics, Visual preset: the Custom rows' controls (hidden for Performance / Quality), Custom picked by hand
      // (it then stays whatever the rows say), the hidden-room beams' value (no row), and "a row was touched".
      std::vector<HWND> gfx_custom;
      bool pt_can = false, fg_can = false; // (Tue 29 Dec) this PC can run path tracing / frame generation (pt_card_Tue22Dec.h)
      bool fg_multi = false;               // (Fri 1 Jan 2027) the card can make more than one picture between two (3x, 4x, Auto)
      bool gfx_custom_pick = false, gfx_far_beams = true, gfx_touched = false;
      bool gfx_earlier_quality = false; // the saved values are the earlier Quality preset (Auto): opened as Quality (60)
      // Gameplay (Thu 19 Nov): the rows shown for Custom only, and Custom picked by hand (kept while it is open).
      std::vector<HWND> play_custom;
      bool play_picked = false; // (Fri 4 Dec) the Game row was clicked: only then is the choice written
      bool play_reset = false;  // Reset to defaults was pressed: the Custom switches are written too
      int play_own = 0;         // gameplay settings of the player's own in the settings file (not used by Original / Restored)
      std::string music_dir;    // (Fri 4 Dec) pdz_mp_music_custom_dir as shown (UTF-8; "" = the "music" folder)
      struct Drop
      {
        std::vector<std::wstring> items;
        int sel = 0;
      };
      std::map<int, Drop> drops; // our drop-down lists (Monitor, Resolution), by id
      HWND list_scroll = nullptr; // the key list's scroll bar (ours; the list's own is clipped off)
      int list_scroll_top = -1;   // the top row it last showed
      bool list_placed = false;   // PlaceKeyList has run once
      // The Frame rate tab's rows under the Campaign note, each with its gap (px) below the note (FitCampaignNote).
      std::vector<std::pair<HWND, int>> rate_below;
      HWND tab_buttons[kTabCount] = {};
      // The Locktopus tab's practice dial: the game's pick (minigame_input.h's shared step) on a lock of 2-3
      // pins with Rare's rules (the Secret Agent radius, a 1 s hold).
      struct Dial
      {
        HWND wnd = nullptr;
        pdz::minigame::Pick pick;
        struct Pin
        {
          double x = 0.0, y = 0.0; // stick position, x right, y up
          bool set = false;
        };
        std::vector<Pin> pins;
        int cur = 0;
        double hold = pdz::minigame::kPinHoldSeconds;
        double radius = pdz::minigame::kPinRadiusSecretAgent;
        bool done = false;
        bool captured = false;     // active: a click (or Space) holds the mouse and it steers; a click or Esc lets go
        bool hover = false;        // the pointer is over it
        double mdx = 0.0, mdy = 0.0; // raw mouse counts since the last step
        LARGE_INTEGER last{};
        std::mt19937 rng{12345u};
        int locks = 0;
        bool test = false;         // pdz_settings_test_dial: the inputs below instead of the keyboard and mouse
        double tkx = 0.0, tky = 0.0, tdx = 0.0, tdy = 0.0;
        bool tslow = false;
        double elapsed = 0.0;      // seconds in this lock
        int lock = -1;             // kRareLocks index of the lock on the dial
        int force_lock = -1;       // pdz_settings_test_dial: this lock for the next New lock
      } dial;
      // The update check (update_check.h): the newer release, once known, shown in the side bar.
      std::string update_version, update_page;
      // The help strip's height on each tab (logical px): the Graphics and Gameplay tabs' help lines are longer than
      // two lines, so their strip is taller (their pages are short).
      int help_h[kTabCount] = {};
      // The Graphics and Gameplay rows as loaded: Save writes a row's lines only when the row was changed.
      struct Extras
      {
        int upscale = 0, aa = 0, aniso = 0;
        bool far_lighting = true, far_beams = true, cover = true, stealth = true, aim = true, sounds = true;
        bool modes = true; // (Thu 3 Dec) Restored modes and maps
        bool snap_aim = true; // (Sat 19 Dec) Snap aim
        bool rolls = false, hud_icon = true; // (Sun 20 Dec) Cover rolls; the flashing briefing icon
        bool pt = false;                     // (Tue 22 Dec) Path tracing
        int dlss = 0;                        // (Tue 29 Dec) DLSS: 0 Quality .. 3 Ultra Performance, -1 another value set by hand (kept)
        int frame_gen = 1;                   // (Fri 1 Jan 2027) Frame generation: 0 Off, 1 2x, 2 3x, 3 4x, 4 Auto
        int long_shadows = 0; // 0 off, 1 / 2 / 3 = 40 / 60 / 80 m
        int ultrawide = 0;    // Aspect ratio: 0 Auto, 1 16:9, 2 16:10, 3 21:9, 4 32:9, -1 another value set by hand (kept)
        int music_db = 0;     // (Fri 4 Dec) the Music volume as loaded
        int language = 1;     // (Wed 2 Dec) user_language as loaded
        bool beams_full = false, skip_none = false;
        bool custom = false; // pdz_visual_custom: the saved values say the Visual preset row is on Custom
      } loaded;
      int px(int v) const { return MulDiv(v, dpi, 96); }
    };
    // The layout (logical pixels at 96 dpi): side bar, content, help strip, footer. Page controls end above the help
    // strip: their y (from kContentDy) + height <= kWindowH - kFooterH - kHelpH - kContentDy = 500 (444 with
    // the taller strip).
    constexpr int kWindowW = 880, kWindowH = 680, kSideW = 200, kFooterH = 72, kHelpH = 68;
    constexpr int kHelpTallH = 124; // the Graphics and Gameplay tabs' strip: up to six lines
    // Page controls are laid out from (28, 48) as before; they sit right of the side bar and under the heading.
    constexpr int kContentDx = kSideW + 4, kContentDy = 40;
    // Every tab (Fri 4 Dec): rows on one pitch, labels at x = 28, controls at 240; a row's choices fill one width.
    constexpr int kRow0 = 48, kRowPitch = 44, kChoiceW = 380;
    constexpr int RowY(int row) { return kRow0 + row * kRowPitch; }
    // The Controls tab: the key list starts under the five rows and its buttons (and the Start warning) end at the
    // page's foot, above the help strip.
    constexpr int kKeyListTop = RowY(5) - 4;
    constexpr int kKeyListFoot = kWindowH - kFooterH - kHelpH - kContentDy - 8;
    constexpr COLORREF kPanelAlt = RGB(0x12, 0x22, 0x4F); // every other row of the key list
    Ui *g_ui = nullptr;
    std::string g_summary; // logged once logging is up (LogSummary): the window runs before it

    HWND Add(Ui &ui, int tab, const wchar_t *cls, const std::wstring &text, DWORD style, int x, int y, int w, int h,
             int id, const std::wstring &help = L"")
    {
      if (tab >= 0)
      {
        x += kContentDx;
        y += kContentDy;
      }
      HWND c = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | style, ui.px(x), ui.px(y), ui.px(w), ui.px(h), ui.window,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
      SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), TRUE);
      if (tab >= 0)
      {
        ui.page[tab].push_back(c);
      }
      else
      {
        ShowWindow(c, SW_SHOW);
      }
      if (!help.empty())
      {
        ui.help_of[c] = help;
      }
      return c;
    }

    // The help strip's text (owner-drawn: up to two lines, centred beside the info icon).
    void SetHelp(Ui &ui, const std::wstring &text)
    {
      wchar_t shown[1024] = {};
      GetWindowTextW(ui.help, shown, 1024);
      if (text != shown)
      {
        SetWindowTextW(ui.help, text.c_str());
        InvalidateRect(ui.help, nullptr, FALSE);
      }
    }

    // The Locktopus group's helpers (defined with the dial, below).
    void RefreshLockText(Ui &ui);
    void DialRelease(Ui &ui);
    double LockCountsOfPos(int pos);
    int LockPosOfCounts(double counts);
    pdz::minigame::PickInputs LockInputsOfSel(int sel);

    HWND Label(Ui &ui, int tab, const std::wstring &text, int x, int y, int w, bool bold = false)
    {
      HWND c = Add(ui, tab, L"STATIC", text, SS_LEFT, x, y, w, 22, 0);
      if (bold)
      {
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui.bold), TRUE);
      }
      return c;
    }

    // A drop-down list drawn by us: a button showing the choice and a cyan chevron; clicking it opens OpenDrop's list.
    HWND Combo(Ui &ui, int tab, int x, int y, int w, int id, const std::vector<std::wstring> &items, int sel,
               const std::wstring &help)
    {
      HWND c = Add(ui, tab, L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP, x, y - 4, w, 34, id, help);
      theme::EnableHover(c);
      Ui::Drop &d = ui.drops[id];
      d.items = items;
      d.sel = items.empty() ? 0 : std::clamp(sel, 0, int(items.size()) - 1);
      return c;
    }

    // The Frame rate tab: the Campaign note as tall as its text (it differs per screen: the 144 / 165 Hz one is the
    // longest), and the rows under it moved to keep their gaps below it. Run when the tab is built and when the
    // monitor changes.
    void FitCampaignNote(Ui &ui)
    {
      HWND note = GetDlgItem(ui.window, kCampaignNote);
      if (!note)
      {
        return;
      }
      auto rect_of = [&](HWND c)
      {
        RECT r;
        GetWindowRect(c, &r);
        MapWindowPoints(nullptr, ui.window, reinterpret_cast<POINT *>(&r), 2);
        return r;
      };
      const RECT nr = rect_of(note);
      const auto &page = ui.page[kTabFrameRate];
      if (ui.rate_below.empty())
      {
        const auto at = std::find(page.begin(), page.end(), note);
        for (auto it = at == page.end() ? page.end() : at + 1; it != page.end(); ++it)
        {
          ui.rate_below.push_back({*it, int(rect_of(*it).top - nr.bottom)});
        }
      }
      wchar_t text[1024] = {};
      GetWindowTextW(note, text, 1024);
      HDC dc = GetDC(note);
      HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(note, WM_GETFONT, 0, 0)));
      RECT tr{0, 0, nr.right - nr.left, 0};
      DrawTextW(dc, text, -1, &tr, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
      SelectObject(dc, old);
      ReleaseDC(note, dc);
      const int h = int(tr.bottom) + ui.px(2);
      MoveWindow(note, nr.left, nr.top, nr.right - nr.left, h, TRUE);
      for (const auto &[c, gap] : ui.rate_below)
      {
        const RECT r = rect_of(c);
        MoveWindow(c, r.left, nr.top + h + gap, r.right - r.left, r.bottom - r.top, TRUE);
      }
    }

    // ---- the open list of a drop-down ----
    struct DropList
    {
      Ui *ui = nullptr;
      const Ui::Drop *drop = nullptr;
      int hover = 0, top = 0, rows = 1, row_h = 30, result = -2; // result: -2 open, -1 cancelled, else the choice
    };

    void DropListScrollTo(DropList &dl, int index)
    {
      const int n = int(dl.drop->items.size());
      if (index < dl.top)
      {
        dl.top = index;
      }
      if (index >= dl.top + dl.rows)
      {
        dl.top = index - dl.rows + 1;
      }
      dl.top = std::clamp(dl.top, 0, std::max(0, n - dl.rows));
    }

    LRESULT CALLBACK DropListProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
      DropList *dl = reinterpret_cast<DropList *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      if (!dl)
      {
        return DefWindowProcW(hwnd, msg, wp, lp);
      }
      const int n = int(dl->drop->items.size());
      switch (msg)
      {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
      {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        theme::FillRect(dc, rc, theme::kPanel);
        for (int i = 0; i < dl->rows && dl->top + i < n; ++i)
        {
          const int item = dl->top + i;
          RECT r{1, 1 + i * dl->row_h, rc.right - 1, 1 + (i + 1) * dl->row_h};
          const bool on = item == dl->hover;
          if (on)
          {
            theme::FillRect(dc, r, theme::kBlue);
          }
          RECT t = r;
          t.left += dl->ui->px(10);
          theme::Text(dc, dl->drop->items[size_t(item)], t, item == dl->drop->sel ? dl->ui->tf.body_bold : dl->ui->tf.body,
                      on ? RGB(255, 255, 255) : theme::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        HPEN pen = CreatePen(PS_SOLID, 1, theme::kBorder);
        HGDIOBJ old_pen = SelectObject(dc, pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, 0, 0, rc.right, rc.bottom);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(pen);
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_MOUSEMOVE:
      {
        const int y = GET_Y_LPARAM(lp);
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (y >= 0 && y < rc.bottom && GET_X_LPARAM(lp) >= 0 && GET_X_LPARAM(lp) < rc.right)
        {
          const int item = std::clamp(dl->top + (y - 1) / dl->row_h, 0, n - 1);
          if (item != dl->hover)
          {
            dl->hover = item;
            InvalidateRect(hwnd, nullptr, FALSE);
          }
        }
        return 0;
      }
      case WM_LBUTTONDOWN:
      {
        RECT rc;
        GetClientRect(hwnd, &rc);
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        dl->result = PtInRect(&rc, pt) ? std::clamp<int>(dl->top + int(pt.y - 1) / dl->row_h, 0, n - 1) : -1;
        return 0;
      }
      case WM_MOUSEWHEEL:
        dl->top = std::clamp(dl->top - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA, 0, std::max(0, n - dl->rows));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      case WM_CAPTURECHANGED:
        if (dl->result == -2 && reinterpret_cast<HWND>(lp) != hwnd)
        {
          dl->result = -1;
        }
        return 0;
      default:
        return DefWindowProcW(hwnd, msg, wp, lp);
      }
    }

    // Opens the list under the drop-down `id` and waits for a choice. Returns the item or -1 (Esc, a click outside).
    int OpenDrop(Ui &ui, int id)
    {
      auto it = ui.drops.find(id);
      HWND button = GetDlgItem(ui.window, id);
      if (it == ui.drops.end() || it->second.items.empty() || !button)
      {
        return -1;
      }
      static bool registered = false;
      if (!registered)
      {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DropListProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = L"PDZRestoredList";
        wc.style = CS_DROPSHADOW;
        registered = RegisterClassW(&wc) != 0;
      }
      DropList dl;
      dl.ui = &ui;
      dl.drop = &it->second;
      dl.row_h = ui.px(30);
      dl.rows = std::min<int>(int(it->second.items.size()), 10);
      dl.hover = it->second.sel;
      DropListScrollTo(dl, dl.hover);
      RECT br;
      GetWindowRect(button, &br);
      HWND list = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"PDZRestoredList", L"", WS_POPUP, br.left,
                                  br.bottom + ui.px(2), br.right - br.left, dl.rows * dl.row_h + 2, ui.window, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
      if (!list)
      {
        return -1;
      }
      SetWindowLongPtrW(list, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&dl));
      ShowWindow(list, SW_SHOWNA);
      SetCapture(list);
      SetTimer(list, 1, 100, nullptr);
      const int n = int(it->second.items.size());
      MSG msg;
      while (dl.result == -2 && GetMessageW(&msg, nullptr, 0, 0) > 0)
      {
        if (msg.message == WM_TIMER && msg.hwnd == list)
        {
          // A controller: up / down move, A chooses, B closes.
          const UINT vk = theme::PollController(ui.window);
          if (vk == VK_UP || vk == VK_DOWN)
          {
            SetFocus(button); // PollController moved the focus; it belongs to the drop-down while the list is open
            msg.message = WM_KEYDOWN;
            msg.wParam = vk;
          }
          else if (vk == VK_RETURN || vk == VK_ESCAPE)
          {
            dl.result = vk == VK_RETURN ? dl.hover : -1;
            break;
          }
          else
          {
            continue;
          }
        }
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN)
        {
          switch (msg.wParam)
          {
          case VK_UP:
          case VK_DOWN:
          case VK_PRIOR:
          case VK_NEXT:
          case VK_HOME:
          case VK_END:
          {
            const int step = msg.wParam == VK_UP ? -1 : msg.wParam == VK_DOWN ? 1 : msg.wParam == VK_PRIOR ? -dl.rows
                             : msg.wParam == VK_NEXT                          ? dl.rows
                             : msg.wParam == VK_HOME                          ? -n
                                                                              : n;
            dl.hover = std::clamp(dl.hover + step, 0, n - 1);
            DropListScrollTo(dl, dl.hover);
            InvalidateRect(list, nullptr, FALSE);
            break;
          }
          case VK_RETURN:
          case VK_SPACE:
            dl.result = dl.hover;
            break;
          case VK_ESCAPE:
          case VK_TAB:
          case VK_F4:
            dl.result = -1;
            break;
          default:
            break;
          }
          continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      if (GetCapture() == list)
      {
        ReleaseCapture();
      }
      KillTimer(list, 1);
      SetWindowLongPtrW(list, GWLP_USERDATA, 0);
      DestroyWindow(list);
      SetFocus(button);
      return dl.result >= 0 ? dl.result : -1;
    }

    // Every button is drawn by us (WM_DRAWITEM); a check box becomes a switch (Ui::toggles).
    HWND Button(Ui &ui, int tab, const std::wstring &text, int x, int y, int w, int id, const std::wstring &help,
                DWORD extra = BS_PUSHBUTTON)
    {
      const bool toggle = (extra & 0xF) == BS_AUTOCHECKBOX;
      HWND b = Add(ui, tab, L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP, x, y - 2, w, 32, id, help);
      theme::EnableHover(b);
      if (toggle)
      {
        ui.toggles[id] = false;
      }
      return b;
    }

    // A choice of a few options as side-by-side buttons (replaces a drop-down list; same id for Sel / SetSel).
    void Segments(Ui &ui, int tab, int x, int y, int id, const std::vector<std::wstring> &items, int sel,
                  const std::wstring &help, bool disabled = false, const std::vector<int> &widths = {})
    {
      Ui::Segmented &g = ui.segs[id];
      g.labels = items;
      g.sel = std::clamp(sel, 0, int(items.size()) - 1);
      int left = x;
      for (size_t i = 0; i < items.size(); ++i)
      {
        const int part = 2000 + id * 8 + int(i);
        // an equal share of the row's width, or the segment's own (a long label)
        const int n = int(items.size()), k = int(i);
        const int w = i < widths.size() ? widths[i] : kChoiceW * (k + 1) / n - kChoiceW * k / n;
        HWND b = Add(ui, tab, L"BUTTON", items[i], BS_OWNERDRAW | WS_TABSTOP, left, y - 4, w + 1, 34, part, help);
        left += w;
        theme::EnableHover(b);
        EnableWindow(b, !disabled);
        g.parts.push_back(b);
        ui.seg_group[part] = id;
      }
    }

    int Sel(Ui &ui, int id)
    {
      if (auto d = ui.drops.find(id); d != ui.drops.end())
      {
        return d->second.sel;
      }
      auto it = ui.segs.find(id);
      return it != ui.segs.end() ? it->second.sel : int(SendMessageW(GetDlgItem(ui.window, id), CB_GETCURSEL, 0, 0));
    }

    void SetSel(Ui &ui, int id, int sel)
    {
      if (auto d = ui.drops.find(id); d != ui.drops.end())
      {
        d->second.sel = std::clamp(sel, 0, std::max(0, int(d->second.items.size()) - 1));
        InvalidateRect(GetDlgItem(ui.window, id), nullptr, FALSE);
        return;
      }
      auto it = ui.segs.find(id);
      if (it == ui.segs.end())
      {
        SendMessageW(GetDlgItem(ui.window, id), CB_SETCURSEL, WPARAM(sel), 0);
        return;
      }
      it->second.sel = sel;
      for (HWND b : it->second.parts)
      {
        InvalidateRect(b, nullptr, FALSE);
      }
    }

    bool Checked(Ui &ui, int id)
    {
      auto it = ui.toggles.find(id);
      return it != ui.toggles.end() ? it->second
                                    : SendMessageW(GetDlgItem(ui.window, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
    }

    void SetChecked(Ui &ui, int id, bool on)
    {
      ui.toggles[id] = on;
      InvalidateRect(GetDlgItem(ui.window, id), nullptr, FALSE);
    }

    // Our message box with a Windows MessageBox's flags.
    int Box(HWND owner, const std::wstring &text, const std::wstring &caption, UINT flags)
    {
      return theme::ShowMessage(owner, text, caption, flags & MB_ICONMASK, flags & MB_TYPEMASK);
    }

    // A switch with its bold label on the left; the switch itself reads On / Off.
    HWND Switch(Ui &ui, int tab, const std::wstring &label, int x, int y, int label_w, int cx, int id, bool on,
                const std::wstring &help, bool bold = true)
    {
      Label(ui, tab, label, x, y + 4, label_w, bold);
      HWND b = Button(ui, tab, on ? L"On" : L"Off", cx, y, 110, id, help, BS_AUTOCHECKBOX);
      ui.toggles[id] = on;
      return b;
    }

    void SetSwitch(Ui &ui, int id, bool on)
    {
      SetWindowTextW(GetDlgItem(ui.window, id), on ? L"On" : L"Off");
      SetChecked(ui, id, on);
    }

    // Gameplay (Fri 4 Dec): the Game row. Original and Restored set every gameplay switch when the game starts
    // (gameplay_preset_Wed02Dec.cpp); Custom = each switch as set, here and in the settings file. The switches below show
    // for Custom only. The row's choice is written only when it was clicked. No graphics setting is changed by it.
    constexpr int kPlaySwitches[] = {kPlayCover, kPlayStealth, kPlayAim, kPlaySounds, kPlaySnapAim};
    // (Sun 20 Dec) the Cover rolls row: roll out of cover, into it, from one to the next, crouched stays crouched, the camera
    constexpr const char *kRollKeys[] = {"pdz_cover_roll_out_Tue01Dec", "pdz_cover_roll_into_cover_Wed02Dec", "pdz_cover_roll_chain_Wed02Dec",
                                         "pdz_cover_roll_keep_crouch_Wed02Dec", "pdz_cover_roll_camera_Tue01Dec"};
    // The choices as shown, left to right: Original, Restored, Custom.
    constexpr const wchar_t *kPlayPresetHelp[3] = {
        L"Rare's Xbox 360 game exactly as it shipped, with only higher resolution, higher frame rate, mouse and "
        L"keyboard, and fixes for crashes and game-breaking problems.",
        L"Rare's game with its bugs fixed, better guard cover, quiet play that works, help with "
        L"aiming on a controller, and sounds Rare recorded but never used.",
        L"You choose. The options below and any gameplay lines in the settings file are used exactly as you set them."};
    void ShowPlayRows(Ui &ui)
    {
      const bool show = ui.tab == kTabGameplay && Sel(ui, kPlayPreset) == 2;
      for (HWND c : ui.play_custom)
      {
        ShowWindow(c, show ? SW_SHOW : SW_HIDE);
      }
    }
    // The line under the row: what is active, and that Original / Restored set the switches.
    void SetPlayNote(Ui &ui)
    {
      const int sel = Sel(ui, kPlayPreset);
      std::wstring text = sel == 2 ? L"Active: Custom. Every gameplay setting counts as you set it."
                                   : (sel == 0 ? L"Active: Original. The game plays as it did on the Xbox 360. To change gameplay settings yourself, pick Custom."
                                              : L"Active: Restored. The game plays with bug fixes and enhancements. To change gameplay settings yourself, pick Custom.");
      if (sel != 2 && ui.play_own > 0)
      {
        text += L" Your custom settings are saved and will be active any time you select Custom mode.";
      }
      SetWindowTextW(GetDlgItem(ui.window, kPlayNote), text.c_str());
    }
    void SetPlayPreset(Ui &ui, int sel)
    {
      SetSel(ui, kPlayPreset, sel);
      SetPlayNote(ui);
      ShowPlayRows(ui);
    }

    // ---- Music (Fri 4 Dec): the player's own MP3s

    fs::path MusicFolder(const Ui &ui)
    {
      return ui.music_dir.empty() ? mp_music_custom::DefaultFolder() : fs::u8path(ui.music_dir);
    }
    void RefreshMusic(Ui &ui)
    {
      const fs::path dir = MusicFolder(ui);
      SetWindowTextW(GetDlgItem(ui.window, kMusicFolder), dir.wstring().c_str());
      std::error_code ec;
      const bool there = fs::is_directory(dir, ec);
      const int n = there ? mp_music_custom::CountIn(dir) : 0;
      SetWindowTextW(GetDlgItem(ui.window, kMusicCount), !there ? L"This folder doesn't exist"
                                                         : n == 0 ? L"No MP3 files yet"
                                                                  : fmt::format(L"{} MP3 file{} found", n, n == 1 ? L"" : L"s").c_str());
    }

    // Graphics, the Visual preset row (Mon 16 Nov). Performance: far lighting with the hidden-room beams, Rare's
    // shadows and beams, single player at 120 fps. Quality: the same plus long shadows to 60 m and full
    // streetlight beams, single player at a fixed 60 fps on every level (Tue 17 Nov: the paced 60, pdz_sp_120 off;
    // Auto is a Custom choice only). Custom: the four rows below it, shown only then. The presets set
    // those rows (and the Frame rate tab's Campaign row), so Save writes the same lines whichever way a value was set.
    constexpr const wchar_t *kVisualPresetHelp[3] = {
        L"Rare's look with distant lights fixed, at up to 120 fps.",
        L"Extra detail: longer shadows and full streetlight beams, at a steady 60 fps. Applies the next time you "
        L"start the game.",
        L"Choose each option below yourself."};

    // What the rows say: 0 Performance, 1 Quality, 2 neither.
    int VisualPresetOfRows(Ui &ui)
    {
      const int shadows = Sel(ui, kGfxLongShadows);
      const bool full = Checked(ui, kGfxBeamsFull);
      const int rate = Sel(ui, kCampaign); // 0 Auto, 1 120 fps, 2 60 fps
      if (!Checked(ui, kGfxFar) || !ui.gfx_far_beams)
      {
        return 2;
      }
      return shadows == 0 && !full && rate == 1 ? 0 : shadows == 2 && full && rate == 2 ? 1 : 2; // Quality: 60 fps
    }

    // (Tue 29 Dec) the DLSS row and the Frame generation switch: greyed out while Path tracing is off or cannot run here
    // (Frame generation also on a card that cannot make extra pictures).
    void RefreshPathTracingRows(Ui &ui)
    {
      const bool on = ui.pt_can && Checked(ui, kGfxPathTracing);
      if (auto g = ui.segs.find(kGfxDlss); g != ui.segs.end())
      {
        for (HWND b : g->second.parts)
        {
          EnableWindow(b, on);
          InvalidateRect(b, nullptr, FALSE);
        }
      }
      // (Fri 1 Jan 2027) a row of choices: 3x, 4x and Auto only on a card that makes more than one picture between two
      if (auto g = ui.segs.find(kGfxFrameGen); g != ui.segs.end())
      {
        for (size_t i = 0; i < g->second.parts.size(); ++i)
        {
          EnableWindow(g->second.parts[i], on && ui.fg_can && (i < 2 || ui.fg_multi));
          InvalidateRect(g->second.parts[i], nullptr, FALSE);
        }
      }
    }

    void ShowVisualRows(Ui &ui)
    {
      const bool show = false; // (Wed 30 Dec) the Visual preset row and Custom's rows are never shown
      for (HWND c : ui.gfx_custom)
      {
        ShowWindow(c, show ? SW_SHOW : SW_HIDE);
      }
    }

    // After a Custom row or the Frame rate tab's Campaign row was changed by hand: the two frame rate rows agree, and
    // the preset shown follows the rows (Custom once they match neither preset, or once Custom was picked).
    void RefreshVisualPreset(Ui &ui)
    {
      ui.gfx_touched = true;
      SetSel(ui, kGfxSpRate, Sel(ui, kCampaign));
      const int preset = VisualPresetOfRows(ui);
      ui.gfx_custom_pick = ui.gfx_custom_pick || preset == 2;
      SetSel(ui, kGfxPreset, ui.gfx_custom_pick ? 2 : preset);
      ShowVisualRows(ui);
    }

    // A click on Performance / Quality / Custom (and Restore defaults: Performance).
    void ApplyVisualPreset(Ui &ui, int preset, bool help = true)
    {
      ui.gfx_touched = true;
      ui.gfx_custom_pick = preset == 2;
      if (preset != 2)
      {
        const bool quality = preset == 1;
        SetSwitch(ui, kGfxFar, true);
        ui.gfx_far_beams = true;
        SetSel(ui, kGfxLongShadows, quality ? 2 : 0);
        SetSwitch(ui, kGfxBeamsFull, quality);
        SetSel(ui, kGfxSpRate, quality ? 2 : 1); // Quality: a fixed 60 fps (Tue 17 Nov). Performance: 120 fps
        SetSel(ui, kCampaign, quality ? 2 : 1);
      }
      SetSel(ui, kGfxPreset, preset);
      ShowVisualRows(ui);
      if (help)
      {
        SetHelp(ui, kVisualPresetHelp[preset]);
      }
    }

    // Mon 23 Nov (1.0.0): a tab change flashed. Every control of the new page was shown on its own (ShowWindow), so
    // Windows erased each one to a blank rectangle and painted them one message at a time (41 to 300 paints a tab,
    // recorded with pdz_settings_test_tab_flash) while the old page's controls were still on screen. Now the window's
    // drawing is held (WM_SETREDRAW) while the page is swapped, and the whole window, children included, is drawn in
    // one pass straight after. Only while the window is on screen: before its first show nothing is drawn anyway, and
    // WM_SETREDRAW would mark it visible. Layout, controls, focus and the help line are as before.
    void ShowTab(Ui &ui, int tab)
    {
      DialRelease(ui);
      const bool held = ui.window && IsWindowVisible(ui.window) != 0;
      if (held)
      {
        SendMessageW(ui.window, WM_SETREDRAW, FALSE, 0);
      }
      ui.tab = tab;
      if (ui.help)
      {
        // The help strip at this tab's height.
        const int h = ui.help_h[tab] > 0 ? ui.help_h[tab] : kHelpH;
        MoveWindow(ui.help, ui.px(kSideW + 60), ui.px(kWindowH - kFooterH - h + 4), ui.px(kWindowW - kSideW - 60 - 24),
                   ui.px(h - 8), FALSE);
      }
      for (HWND b : ui.tab_buttons)
      {
        InvalidateRect(b, nullptr, FALSE);
      }
      InvalidateRect(ui.window, nullptr, FALSE);
      for (int t = 0; t < kTabCount; ++t)
      {
        for (HWND c : ui.page[t])
        {
          ShowWindow(c, t == tab ? SW_SHOW : SW_HIDE);
        }
      }
      ShowVisualRows(ui); // Graphics: the Custom rows only with Custom
      ShowPlayRows(ui);   // Gameplay: the same (Thu 19 Nov)
      SetHelp(ui, ui.tab_help[tab]);
      if (held)
      {
        SendMessageW(ui.window, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(ui.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
      }
    }

    void RefreshPacks(Ui &ui, bool deep)
    {
      const fs::path root = map_packs::TitleRoot(ui.ctx.user_data_root);
      for (size_t i = 0; i < map_packs::Packs().size(); ++i)
      {
        const map_packs::State st = map_packs::StateOf(root, i, deep);
        const bool installed_copy = st.status == map_packs::Status::kInstalled ||
                                    st.status == map_packs::Status::kInstalledRepaired;
        if (ui.ctx.packs_on_disc)
        {
          // The US Platinum Hits: the pack is on the disc. A copy installed before (from another disc's setup) can
          // still be removed; nothing can be added.
          SetWindowTextW(GetDlgItem(ui.window, kPackStatus0 + int(i)), L"Included on your disc");
          // "Included" (not "Add...", whose accent style is drawn bright even when disabled): a greyed panel button.
          SetWindowTextW(GetDlgItem(ui.window, kPackButton0 + int(i)), installed_copy ? L"Remove" : L"Included");
          EnableWindow(GetDlgItem(ui.window, kPackButton0 + int(i)), installed_copy ? TRUE : FALSE);
          continue;
        }
        const std::wstring status = st.status == map_packs::Status::kInstalled          ? L"Installed"
                                    : st.status == map_packs::Status::kInstalledRepaired ? L"Installed (repaired)"
                                    : st.status == map_packs::Status::kDidNotVerify
                                        ? L"Didn't verify: " + W(st.reason.substr(0, 60))
                                        : L"Not installed";
        SetWindowTextW(GetDlgItem(ui.window, kPackStatus0 + int(i)), status.c_str());
        const bool installed = st.status == map_packs::Status::kInstalled ||
                               st.status == map_packs::Status::kInstalledRepaired;
        SetWindowTextW(GetDlgItem(ui.window, kPackButton0 + int(i)), installed ? L"Remove" : L"Add...");
      }
    }

    void AddPackFiles(Ui &ui)
    {
      if (ui.ctx.packs_on_disc)
      {
        // Installing them on top would only add a second copy of maps the disc already has.
        Box(ui.window, L"Your disc already includes both map packs, so there's nothing to add.",
            L"PDZ Restored Settings", MB_OK | MB_ICONINFORMATION);
        return;
      }
      fs::path file;
      if (!setup_ui::PickFile(L"Choose a map pack file",
                              {{L"Map pack files", L"*.*"}}, file))
      {
        return;
      }
      int index = -1;
      std::string log;
      const bool ok = map_packs::Install(file, map_packs::TitleRoot(ui.ctx.user_data_root), index, log);
      RefreshPacks(ui, false);
      const std::wstring name = index >= 0 ? W(map_packs::Packs()[size_t(index)].name) : L"This file";
      Box(ui.window, (name + L": " + W(log)).c_str(), L"PDZ Restored Settings",
                  MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    }

    // ---- Controls: one row per action, two bindings each ----

    struct BindRow
    {
      const char *cvar;
      const wchar_t *label; // the game's name, the pad button in brackets
      const char *defaults; // settings\mapping.toml's committed value
      const wchar_t *help;
    };

    const BindRow kBindRows[] = {
        {"keybind_right_trigger", L"Fire (RT)", "LMB", L"Fires your weapon. Hold for automatic fire."},
        {"keybind_left_trigger", L"Aim / zoom (LT)", "RMB",
         L"Aim or zoom while held. The mouse slows down to match the zoom."},
        {"keybind_x", L"Reload (X)", "R", L"Reloads your weapon."},
        {"keybind_a", L"Use / open / take cover (A)", "Space,E",
         L"Use switches, open doors, pick things up and take cover against walls. PDZ has no jump button."},
        {"keybind_lstick_press", L"Crouch (L3)", "Control,C", L"Crouch, or stand back up."},
        {"keybind_left_shoulder", L"Dodge (LB)", "Shift,Mouse5",
         L"Roll in the direction you're moving. Hold a movement key at the same time."},
        {"keybind_b", L"Melee (B)", "V,Mouse4", L"Hit with the weapon in your hand."},
        {"keybind_y", L"Switch weapon (Y)", "Q,WheelUp,WheelDown",
         L"Switches weapon. PDZ only has one switch button, so both wheel directions do the same."},
        {"keybind_right_shoulder", L"Secondary mode (RB)", "F,MMB",
         L"Switches your weapon to its secondary mode. Every gun has its own."},
        {"keybind_start", L"Pause (Start)", "Escape,P",
         L"Pauses the game. P is Start in menus too (Esc goes back there)."},
        {"keybind_back", L"Objectives / scores (Back)", "Tab",
         L"Shows your objectives, or the scores in multiplayer."},
        {"keybind_lstick_up", L"Move forward (left stick up)", "W", L"Walk forward."},
        {"keybind_lstick_down", L"Move back (left stick down)", "S", L"Walk back."},
        {"keybind_lstick_left", L"Strafe left (left stick left)", "A", L"Step to the left."},
        {"keybind_lstick_right", L"Strafe right (left stick right)", "D", L"Step to the right."},
        {"keybind_dpad_up", L"Gadget up (D-pad up)", "1,Up", L"Gadget and item slot. Also moves up in menus."},
        {"keybind_dpad_right", L"Gadget right (D-pad right)", "2,Right",
         L"Gadget and item slot. Also moves right in menus."},
        {"keybind_dpad_down", L"Gadget down (D-pad down)", "3,Down",
         L"Gadget and item slot. Also moves down in menus."},
        {"keybind_dpad_left", L"Gadget left (D-pad left)", "4,Left",
         L"Gadget slot, used for the Data Thief. Also moves left in menus."},
        {"keybind_rstick_up", L"Look up with keys (right stick up)", "Numpad8",
         L"For looking around with the keyboard instead of the mouse. The mouse still works too."},
        {"keybind_rstick_down", L"Look down with keys (right stick down)", "Numpad2",
         L"For looking around with the keyboard instead of the mouse. The mouse still works too."},
        {"keybind_rstick_left", L"Turn left with keys (right stick left)", "Numpad4",
         L"For looking around with the keyboard instead of the mouse. The mouse still works too."},
        {"keybind_rstick_right", L"Turn right with keys (right stick right)", "Numpad6",
         L"For looking around with the keyboard instead of the mouse. The mouse still works too."},
        {"keybind_rstick_press", L"Right stick click (R3)", "Z", L"Same as pressing in the right stick."},
    };
    constexpr int kBindRowCount = int(sizeof(kBindRows) / sizeof(kBindRows[0]));
    const wchar_t *const kWaiting = L"Press a key or mouse button, or Esc to cancel";

    std::vector<std::string> SplitTokens(const std::string &value)
    {
      std::vector<std::string> out;
      std::stringstream ss(value);
      std::string t;
      while (std::getline(ss, t, ','))
      {
        const size_t a = t.find_first_not_of(' '), b = t.find_last_not_of(' ');
        if (a != std::string::npos)
        {
          out.push_back(t.substr(a, b - a + 1));
        }
      }
      return out;
    }

    std::string JoinTokens(const std::vector<std::string> &tokens)
    {
      std::string out;
      for (const auto &t : tokens)
      {
        out += (out.empty() ? "" : ",") + t;
      }
      return out;
    }

    // "Shift+X" -> modifiers "Shift+", key "X".
    std::pair<std::string, std::string> SplitModifiers(const std::string &token)
    {
      const size_t plus = token.rfind('+');
      if (plus == std::string::npos || plus == 0 || plus + 1 >= token.size())
      {
        return {std::string(), token};
      }
      return {token.substr(0, plus + 1), token.substr(plus + 1)};
    }

    std::wstring TokenName(const std::string &token)
    {
      const auto [mods, key] = SplitModifiers(token);
      const uint16_t code = rex::ui::ParseInputCode(key);
      return W(mods) + (code ? W(rex::ui::InputCodeDisplayName(code)) : W(key) + L" (?)");
    }

    // The same input, whatever its spelling ("Control" / "Ctrl"): bare keys by code, tokens with modifiers as text.
    bool SameInput(const std::string &a, const std::string &b)
    {
      const auto [ma, ka] = SplitModifiers(a);
      const auto [mb, kb] = SplitModifiers(b);
      if (!ma.empty() || !mb.empty())
      {
        return a == b;
      }
      const uint16_t ca = rex::ui::ParseInputCode(ka), cb = rex::ui::ParseInputCode(kb);
      if (!ca)
      {
        return a == b;
      }
      if (ca == cb)
      {
        return true;
      }
      // One key under both names: "Ctrl" (either side) is pressed by Right Ctrl too, Enter by Numpad Enter.
      auto overlaps = [](uint16_t generic, uint16_t sided)
      {
        const int sc = sided >= rex::ui::kInputCodeScancodeBase ? sided - rex::ui::kInputCodeScancodeBase : -1;
        switch (generic)
        {
        case 0x10: // Shift
          return sc == 225 || sc == 229; // SDL_SCANCODE_LSHIFT / RSHIFT
        case 0x11: // Control
          return sc == 224 || sc == 228; // LCTRL / RCTRL
        case 0x12: // Alt
          return sc == 226 || sc == 230; // LALT / RALT
        case 0x0D: // Enter
          return sc == 88;               // KP_ENTER
        default:
          return false;
        }
      };
      return overlaps(ca, cb) || overlaps(cb, ca);
    }

    std::wstring SlotText(const Ui &ui, int row, int slot)
    {
      if (row == ui.cap_row && slot == ui.cap_slot)
      {
        return L"Press a key or mouse button...";
      }
      const auto &t = ui.binds[size_t(row)];
      if (slot == 0)
      {
        return t.empty() ? L"" : TokenName(t[0]);
      }
      std::wstring out;
      for (size_t i = 1; i < t.size(); ++i)
      {
        out += (i > 1 ? L", " : L"") + TokenName(t[i]);
      }
      return out;
    }

    void SetCell(HWND list, int row, int col, const std::wstring &text)
    {
      LVITEMW it{};
      it.iSubItem = col;
      it.pszText = const_cast<wchar_t *>(text.c_str());
      SendMessageW(list, LVM_SETITEMTEXTW, WPARAM(row), reinterpret_cast<LPARAM>(&it));
    }

    // The menus' own keys (the SDK's mnk menu mode, mnk_input_driver.cpp kMenuKeys: left / right click, Enter, Esc,
    // the wheel; Numpad Enter is Enter to it). While a menu is up those keys do the menu's work and no bind sees them,
    // so a Start bound only to them gives no Start in menus (the multiplayer setup screen needs one). A modifier
    // doesn't help: the key itself is masked.
    bool MenuReservedInput(const std::string &token)
    {
      const auto [mods, key] = SplitModifiers(token);
      const uint16_t code = rex::ui::ParseInputCode(key);
      return code == 0x01 /* LMB */ || code == 0x02 /* RMB */ || code == 0x0D /* Enter */ || code == 0x1B /* Esc */ ||
             code == rex::ui::kInputCodeWheelUp || code == rex::ui::kInputCodeWheelDown ||
             code == rex::ui::kInputCodeScancodeBase + 88 /* SDL_SCANCODE_KP_ENTER */;
    }

    // The Controls tab's warning line: shown while Start (keybind_start) has no key the menus leave alone (or no key
    // at all); empty otherwise. Called with every change of the rows (RefreshBinds).
    // The key list and its buttons (logical units, tab coordinates): with the Start warning the warning sits at the
    // page's foot under the buttons; without it the list takes the warning's room. (Mon 30 Nov night: the list starts
    // under the Controls grid, kKeyListTop, and takes the height the Locktopus group left; it was 118, 112 / 152
    // tall.) The list's own scroll bar is clipped off by a window region (ours sits over its place), and the columns
    // fill its client width, so there is never a horizontal scroll bar.
    void PlaceKeyList(Ui &ui, bool warning)
    {
      if (!ui.list)
      {
        return;
      }
      const int warning_h = 40, warning_y = kKeyListFoot - warning_h;
      const int x = 28, y = kKeyListTop, w = 604;
      const int by = (warning ? warning_y - 4 : kKeyListFoot) - 30, h = by - 8 - y; // the buttons: by - 2 .. by + 30
      auto at = [&](HWND c, int cx, int cy, int cw, int ch)
      {
        MoveWindow(c, ui.px(cx + kContentDx), ui.px(cy + kContentDy), ui.px(cw), ui.px(ch), TRUE);
      };
      at(ui.list, x, y, w, h);
      at(GetDlgItem(ui.window, kBindChange1), x, by - 2, 120, 32);
      at(GetDlgItem(ui.window, kBindChange2), x + 128, by - 2, 120, 32);
      at(GetDlgItem(ui.window, kBindClear), x + 256, by - 2, 80, 32);
      at(GetDlgItem(ui.window, kBindReset), x + 404, by - 2, 200, 32);
      // The warning's own place, or nothing (an empty static over the buttons would paint over them).
      if (HWND w_line = GetDlgItem(ui.window, kBindWarning))
      {
        at(w_line, x, warning_y, 604, warning ? warning_h : 0);
      }
      RECT wr, cr;
      GetWindowRect(ui.list, &wr);
      MapWindowPoints(nullptr, ui.window, reinterpret_cast<POINT *>(&wr), 2);
      GetClientRect(ui.list, &cr);
      // The list's own vertical scroll bar (always there: more rows than fit), at the DPI the list itself uses; the
      // client width is taken from it, not from GetClientRect, which may not count the bar until the list repaints.
      const int border = 1;
      const int sb = GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(ui.list));
      cr.right = std::max<LONG>(0, (wr.right - wr.left) - 2 * border - sb);
      SetWindowRgn(ui.list, CreateRectRgn(0, 0, (wr.right - wr.left) - sb - border, wr.bottom - wr.top), TRUE);
      if (ui.list_scroll)
      {
        MoveWindow(ui.list_scroll, wr.right - sb - border, wr.top, sb + border, wr.bottom - wr.top, TRUE);
      }
      const int client = int(cr.right) - 1;
      const int action = client * 45 / 100, key = (client - action) / 2;
      SendMessageW(ui.list, LVM_SETCOLUMNWIDTH, 0, action);
      SendMessageW(ui.list, LVM_SETCOLUMNWIDTH, 1, key);
      SendMessageW(ui.list, LVM_SETCOLUMNWIDTH, 2, client - action - key);
      ui.list_scroll_top = -1;
      if (ui.list_scroll)
      {
        InvalidateRect(ui.list_scroll, nullptr, FALSE);
      }
    }

    void UpdateStartWarning(Ui &ui)
    {
      HWND warning = GetDlgItem(ui.window, kBindWarning);
      if (!warning)
      {
        return;
      }
      std::wstring text;
      for (int r = 0; r < kBindRowCount && r < int(ui.binds.size()); ++r)
      {
        if (std::string(kBindRows[r].cvar) != "keybind_start")
        {
          continue;
        }
        const auto &tokens = ui.binds[size_t(r)];
        const bool usable = std::any_of(tokens.begin(), tokens.end(),
                                        [](const std::string &t) { return !MenuReservedInput(t); });
        if (!usable)
        {
          text = tokens.empty()
                     ? L"Start has no key, so the menus have no Start and a multiplayer match can't be started. Add a "
                       L"plain key such as P (P is Start in menus by default)."
                     : L"Start only has keys the menus use for other things (Enter, Esc, the mouse buttons), so the "
                       L"menus have no Start and a multiplayer match can't be started. Add a plain key such as P.";
        }
      }
      wchar_t shown[512] = {};
      GetWindowTextW(warning, shown, 512);
      if (text != shown || !ui.list_placed)
      {
        SetWindowTextW(warning, text.c_str());
        InvalidateRect(warning, nullptr, TRUE);
        ui.list_placed = true;
        PlaceKeyList(ui, !text.empty());
        InvalidateRect(ui.window, nullptr, FALSE);
      }
    }

    void RefreshBinds(Ui &ui)
    {
      for (int r = 0; r < kBindRowCount; ++r)
      {
        SetCell(ui.list, r, 1, SlotText(ui, r, 0));
        SetCell(ui.list, r, 2, SlotText(ui, r, 1));
      }
      UpdateStartWarning(ui);
      RefreshLockText(ui);
    }

    int SelectedRow(const Ui &ui)
    {
      return int(SendMessageW(ui.list, LVM_GETNEXTITEM, WPARAM(-1), LVNI_SELECTED));
    }

    void Note(const std::string &line)
    {
      g_summary += (g_summary.empty() ? "" : "\n") + line;
    }

    void RawMouse(Ui &ui, bool on)
    {
      if (on == ui.raw_registered)
      {
        return;
      }
      RAWINPUTDEVICE d{};
      d.usUsagePage = 0x01; // generic desktop
      d.usUsage = 0x02;     // mouse
      d.dwFlags = on ? 0 : RIDEV_REMOVE;
      d.hwndTarget = on ? ui.window : nullptr;
      ui.raw_registered = RegisterRawInputDevices(&d, 1, sizeof(d)) ? on : false;
      ui.raw_prev = 0;
    }

    void EndCapture(Ui &ui)
    {
      const int row = ui.cap_row;
      ui.cap_row = -1;
      if (GetCapture() == ui.window)
      {
        ReleaseCapture();
      }
      RawMouse(ui, false);
      if (row >= 0)
      {
        RefreshBinds(ui);
      }
      SetHelp(ui, ui.tab_help[kTabControls]);
    }

    void StartCapture(Ui &ui, int row, int slot, bool by_click = false)
    {
      if (row < 0 || row >= kBindRowCount)
      {
        return;
      }
      ui.cap_row = row;
      ui.cap_slot = slot;
      ui.cap_by_click = by_click;
      ui.cap_started = GetTickCount();
      SendMessageW(ui.list, LVM_ENSUREVISIBLE, WPARAM(row), FALSE);
      RefreshBinds(ui);
      SetHelp(ui, std::wstring(kWaiting));
      SetFocus(ui.list);
      SetCapture(ui.window);
      RawMouse(ui, true);
    }

    // The captured input: put it in the row's slot, after asking when another action already has it.
    void Captured(Ui &ui, uint16_t code)
    {
      const int row = ui.cap_row, slot = ui.cap_slot;
      if (row < 0)
      {
        return;
      }
      const std::string token = rex::ui::InputCodeToken(code);
      if (token.empty())
      {
        EndCapture(ui);
        Note("pdz_settings: rebind: that input has no name the game reads; nothing changed");
        if (!ui.testing)
        {
          Box(ui.window, L"That key can't be used. Try another one.", L"PDZ Restored Settings",
                      MB_OK | MB_ICONWARNING);
        }
        return;
      }
      EndCapture(ui);
      auto &mine = ui.binds[size_t(row)];
      const std::string old = slot == 0 ? (mine.empty() ? std::string() : mine[0])
                                        : (mine.size() > 1 ? mine[1] : std::string());
      // Already this action's: the other slot gives it up.
      for (size_t i = 0; i < mine.size(); ++i)
      {
        if (SameInput(mine[i], token) && int(std::min<size_t>(i, 1)) != slot)
        {
          mine.erase(mine.begin() + ptrdiff_t(i));
          break;
        }
      }
      // Another action's: swap, both, or cancel.
      for (int other = 0; other < kBindRowCount; ++other)
      {
        auto &theirs = ui.binds[size_t(other)];
        auto it = std::find_if(theirs.begin(), theirs.end(), [&](const std::string &t) { return SameInput(t, token); });
        if (other == row || it == theirs.end())
        {
          continue;
        }
        const std::wstring name = W(rex::ui::InputCodeDisplayName(code));
        const std::wstring q = name + L" is already used for " + kBindRows[other].label +
                               L".\n\nYes: swap them.\nNo: use it for both.\nCancel: leave it as it was.";
        int answer = IDYES;
        if (ui.testing)
        {
          const std::string a = REXCVAR_GET(pdz_settings_test_answer);
          answer = a == "both" ? IDNO : a == "cancel" ? IDCANCEL : IDYES;
          Note(fmt::format("pdz_settings: rebind: {} is already {}: answered {}", rex::ui::InputCodeDisplayName(code),
                           kBindRows[other].cvar, a));
        }
        else
        {
          answer = Box(ui.window, q.c_str(), L"PDZ Restored Settings", MB_YESNOCANCEL | MB_ICONQUESTION);
        }
        if (answer == IDCANCEL)
        {
          RefreshBinds(ui);
          return;
        }
        if (answer == IDYES)
        {
          if (old.empty())
          {
            theirs.erase(it);
          }
          else
          {
            *it = old;
          }
        }
        break;
      }
      if (slot == 0 || mine.empty())
      {
        if (mine.empty())
        {
          mine.push_back(token);
        }
        else
        {
          mine[0] = token;
        }
      }
      else
      {
        mine.resize(1); // the second slot holds one input; any further ones it showed go
        mine.push_back(token);
      }
      RefreshBinds(ui);
      Note(fmt::format("pdz_settings: rebind: {} key {} = {} [{}] -> \"{}\"", kBindRows[row].cvar, slot + 1,
                       rex::ui::InputCodeDisplayName(code), token, JoinTokens(mine)));
    }

    // While a rebind waits: every key, mouse button and wheel message goes to it (true = swallowed).
    bool CaptureMessage(Ui &ui, MSG &msg)
    {
      if (ui.cap_row < 0)
      {
        return false;
      }
      switch (msg.message)
      {
      case WM_KEYDOWN:
      case WM_SYSKEYDOWN:
      {
        if (msg.lParam & (1 << 30))
        {
          return true; // auto-repeat (the Enter that started this, held)
        }
        if (msg.wParam == VK_ESCAPE)
        {
          EndCapture(ui);
          Note("pdz_settings: rebind: cancelled (Esc)");
          return true;
        }
        const int sc = rex::ui::Win32KeyMessageToScancode(uintptr_t(msg.wParam), intptr_t(msg.lParam));
        Captured(ui, rex::ui::InputCodeForScancode(sc));
        return true;
      }
      case WM_KEYUP:
      case WM_SYSKEYUP:
        if (msg.wParam == VK_SNAPSHOT)
        {
          // Print Screen sends only its key-up.
          Captured(ui, rex::ui::InputCodeForScancode(
                           rex::ui::Win32KeyMessageToScancode(uintptr_t(msg.wParam), intptr_t(msg.lParam))));
        }
        return true;
      case WM_CHAR:
      case WM_SYSCHAR:
      case WM_DEADCHAR:
      case WM_SYSDEADCHAR:
        return true;
      case WM_LBUTTONDOWN:
      case WM_LBUTTONDBLCLK:
      case WM_NCLBUTTONDOWN:
        // The second click of a double-click on the row isn't the answer.
        if (ui.cap_by_click && GetTickCount() - ui.cap_started < GetDoubleClickTime())
        {
          return true;
        }
        Captured(ui, rex::ui::InputCodeForMouseButton(1));
        return true;
      case WM_RBUTTONDOWN:
      case WM_RBUTTONDBLCLK:
      case WM_NCRBUTTONDOWN:
        Captured(ui, rex::ui::InputCodeForMouseButton(2));
        return true;
      case WM_MBUTTONDOWN:
      case WM_MBUTTONDBLCLK:
      case WM_NCMBUTTONDOWN:
        Captured(ui, rex::ui::InputCodeForMouseButton(3));
        return true;
      case WM_XBUTTONDOWN:
      case WM_XBUTTONDBLCLK:
      case WM_NCXBUTTONDOWN:
        Captured(ui, rex::ui::InputCodeForMouseButton(HIWORD(msg.wParam) == XBUTTON2 ? 5 : 4));
        return true;
      case WM_MOUSEWHEEL:
        Captured(ui, short(HIWORD(msg.wParam)) > 0 ? rex::ui::kInputCodeWheelUp : rex::ui::kInputCodeWheelDown);
        return true;
      case WM_MOUSEHWHEEL:
        Captured(ui, short(HIWORD(msg.wParam)) > 0 ? rex::ui::kInputCodeWheelRight : rex::ui::kInputCodeWheelLeft);
        return true;
      case WM_LBUTTONUP:
      case WM_RBUTTONUP:
      case WM_MBUTTONUP:
      case WM_XBUTTONUP:
        return true;
      default:
        return false;
      }
    }

    // Raw Input's button state (bit n = button n + 1): a newly held button 6-32 is the capture.
    void RawButtons(Ui &ui, unsigned long buttons)
    {
      const unsigned long extra = buttons & ~0x1Ful;
      const unsigned long pressed = extra & ~ui.raw_prev;
      ui.raw_prev = extra;
      for (int bit = 5; bit < 32 && ui.cap_row >= 0; ++bit)
      {
        if (pressed & (1ul << bit))
        {
          Captured(ui, rex::ui::InputCodeForMouseButton(bit + 1));
        }
      }
    }

    void ResetBinds(Ui &ui)
    {
      for (int r = 0; r < kBindRowCount; ++r)
      {
        ui.binds[size_t(r)] = SplitTokens(kBindRows[r].defaults);
      }
      RefreshBinds(ui);
    }

    // The keybind lines that changed: (key, TOML value).
    std::vector<std::pair<std::string, std::string>> ChangedBinds(Ui &ui)
    {
      std::vector<std::pair<std::string, std::string>> out;
      for (int r = 0; r < kBindRowCount; ++r)
      {
        const std::string v = JoinTokens(ui.binds[size_t(r)]);
        if (v != rex::cvar::GetFlagByName(kBindRows[r].cvar))
        {
          out.push_back({kBindRows[r].cvar, "\"" + v + "\""});
        }
      }
      return out;
    }

    void Save(Ui &ui)
    {
      std::vector<std::pair<std::string, std::string>> keys;
      const int mon = Sel(ui, kMonitor);
      keys.push_back({"monitor", fmt::format("{}", mon <= 0 ? 0 : mon + 1)});
      const int mode = Sel(ui, kMode); // 0 borderless, 1 fullscreen, 2 windowed
      keys.push_back({"fullscreen", mode == 2 ? "false" : "true"});
      keys.push_back({"fullscreen_exclusive", mode == 1 ? "true" : "false"});
      // Sun 22 Nov: the row is always written, so the file holds what the window shows. "Desktop resolution" removes
      // the line (it wrote nothing before, and an old size stayed: exclusive fullscreen then ran at that size while
      // the window said Desktop). A listed size is written in every screen mode (it applies in Fullscreen).
      const int res = Sel(ui, kResolution);
      if (res > 0 && size_t(res - 1) < ui.modes.size())
      {
        keys.push_back({"resolution", fmt::format("\"{}x{}\"", ui.modes[size_t(res - 1)].first,
                                                  ui.modes[size_t(res - 1)].second)});
      }
      else
      {
        keys.push_back({"resolution", ""});
      }
      // Render scale: the native renderer's integer scale, from the desktop height as its auto profile (100% = auto).
      const Monitor &m = ui.monitors.empty() ? Monitor{} : ui.monitors[size_t(std::max(0, mon))];
      const int scale_sel = Sel(ui, kScale) < 0 ? 0 : Sel(ui, kScale) - kScaleSeg100; // -2 .. 2, see kScaleSeg100
      keys.push_back({"pdz_native_scale",
                      scale_sel <= 0 ? std::string() : fmt::format("{}", ScaleForChoice(scale_sel, int(m.height)))});
      // Above 100%: supersampling (the native renderer draws at a higher scale and shrinks the frame).
      keys.push_back({"pdz_supersample", scale_sel == -1 ? std::string("150") : scale_sel == -2 ? std::string("200")
                                                                                                : std::string()});
      if (scale_sel >= 0 && rex::cvar::GetFlagSource("pdz_supersample") == rex::cvar::Source::kConfig)
      {
        rex::cvar::ResetToDefault("pdz_supersample"); // off for this start too, as the scale below
      }
      if (scale_sel <= 0 && rex::cvar::GetFlagSource("pdz_native_scale") == rex::cvar::Source::kConfig)
      {
        // 100%: the line is removed, and the value the file had is dropped for this start too, so the native
        // renderer's own pick applies now (not one start later). A command-line value is left alone.
        rex::cvar::ResetToDefault("pdz_native_scale");
      }
      const int vs = Sel(ui, kVsync); // on (fixed), vrr, off (vsync off; the pacing stays fixed)
      {
        // On keeps a hand-set "present" / "latch" (Steam Deck / Proton, A/B tests): the window only offers On and VRR.
        const std::string had = rex::cvar::GetFlagByName("pdz_present_pacing");
        const bool keep = vs != 1 && (had == "present" || had == "latch");
        keys.push_back({"pdz_present_pacing", vs == 1 ? "\"vrr\"" : keep ? "\"" + had + "\"" : "\"fixed\""});
      }
      keys.push_back({"vsync", vs == 2 ? "false" : "true"});
      const int fov_pos = int(SendMessageW(GetDlgItem(ui.window, kFov), TBM_GETPOS, 0, 0));
      keys.push_back({"pdz_fov_scale", fmt::format("{:.3f}", FovScaleOfPosition(fov_pos))});
      // (Wed 2 Dec) Language: the user_language of the row's pick, written only when it was changed
      if (const int ls = Sel(ui, kLanguage); ls >= 0 && size_t(ls) < ui.languages.size() && ui.languages[size_t(ls)] != ui.loaded.language)
      {
        keys.push_back({"user_language", fmt::format("{}", ui.languages[size_t(ls)])});
        ui.loaded.language = ui.languages[size_t(ls)];
      }
      // Aspect ratio: written only when the row was changed (a hand-set aspect such as "2.39" is kept)
      if (const int uw = Sel(ui, kUltrawide); uw >= 0 && uw != ui.loaded.ultrawide)
      {
        static const char *const kUw[] = {"\"auto\"", "\"16:9\"", "\"16:10\"", "\"21:9\"", "\"32:9\""};
        keys.push_back({"pdz_ultrawide_Mon30Nov", kUw[std::clamp(uw, 0, 4)]});
        ui.loaded.ultrawide = uw;
      }
      // Music (Fri 4 Dec): written only when changed; the "music" folder next to the game = no line
      if (ui.music_dir != rex::cvar::GetFlagByName("pdz_mp_music_custom_dir"))
      {
        keys.push_back({"pdz_mp_music_custom_dir", ui.music_dir.empty() ? std::string("\"\"") : TomlText(ui.music_dir)});
      }
      if (const int db = int(SendMessageW(GetDlgItem(ui.window, kMusicVol), TBM_GETPOS, 0, 0)); db != ui.loaded.music_db)
      {
        keys.push_back({"pdz_mp_music_custom_volume_db", fmt::format("{}.0", db)});
        ui.loaded.music_db = db;
      }
      const int voice_db = int(SendMessageW(GetDlgItem(ui.window, kVoiceVol), TBM_GETPOS, 0, 0));
      keys.push_back({"pdz_guard_voice_db", fmt::format("{}.0", voice_db)});
      const int fps = Sel(ui, kCampaign); // auto (120, the paced 60 on a level that cannot keep it), 120, 60
      keys.push_back({"pdz_sp_120", fps == 2 ? "false" : "true"});
      keys.push_back({"pdz_sp_auto", fps == 0 ? "true" : "false"});
      const int split = Sel(ui, kSplitCap); // auto, 60, 40, 30 (pdz_splitscreen_cap: 0 = auto)
      keys.push_back({"pdz_splitscreen_cap", split == 1 ? "60" : split == 2 ? "40" : split == 3 ? "30" : "0"});
      keys.push_back({"pdz_settings_show", Checked(ui, kDontShow) ? "false" : "true"});
      keys.push_back({"pdz_update_check", Checked(ui, kUpdateCheck) ? "true" : "false"});
      // Graphics and Gameplay (0.9.5): a row's lines are written only when the row was changed in the window, so a
      // player who never touches a row gets no change in the file (and a hand-set value stays).
      {
        std::string changed;
        auto set = [&](const char *key, const std::string &value)
        {
          keys.push_back({key, value});
          changed += fmt::format("{}{} = {}", changed.empty() ? "" : ", ", key, value);
        };
        auto flag = [](bool on) { return std::string(on ? "true" : "false"); };
        if (const int sel = Sel(ui, kGfxUpscale); sel >= 0 && sel != ui.loaded.upscale)
        {
          set("present_effect", sel == 0 ? "\"bilinear\"" : sel == 1 ? "\"cas\"" : "\"fsr\"");
        }
        if (const int sel = Sel(ui, kGfxAA); sel >= 0 && sel != ui.loaded.aa)
        {
          set("swap_post_effect", sel == 0 ? "\"none\"" : sel == 1 ? "\"fxaa\"" : "\"smaa\"");
        }
        if (const int sel = Sel(ui, kGfxAniso); sel >= 0 && sel != ui.loaded.aniso)
        {
          set("anisotropic_override", fmt::format("{}", sel == 0 ? -1 : sel + 1)); // Rare's -1, 2x 2 .. 16x 5
        }
        if (Checked(ui, kGfxFar) != ui.loaded.far_lighting)
        {
          set("pdz_far_lighting", flag(Checked(ui, kGfxFar)));
        }
        if (ui.gfx_far_beams != ui.loaded.far_beams)
        {
          set("pdz_far_lighting_beams", flag(ui.gfx_far_beams));
        }
        const int shadows = Sel(ui, kGfxLongShadows); // off, 40 m, 60 m, 80 m; -1: a hand-set distance, kept
        if (shadows >= 0 && shadows != ui.loaded.long_shadows)
        {
          if ((shadows > 0) != (ui.loaded.long_shadows > 0) || ui.loaded.long_shadows < 0)
          {
            set("pdz_long_shadows", flag(shadows > 0));
          }
          if (shadows > 0)
          {
            set("pdz_long_shadows_distance", fmt::format("{}.0", shadows + 1));
          }
        }
        if (Checked(ui, kGfxBeamsFull) != ui.loaded.beams_full)
        {
          set("pdz_far_lighting_beams_no_fade", flag(Checked(ui, kGfxBeamsFull)));
        }
        // Long shadows at 60 fps or on Auto: on every level, Outpost included (the 60 fps cap leaves the room, and
        // Auto drops to it where 120 does not hold). At a fixed 120 the line is removed, so the default list (Outpost
        // keeps Rare's shadows) applies. Only once a row was touched.
        const bool skip_none = shadows > 0 && Sel(ui, kCampaign) != 1;
        if (ui.gfx_touched && skip_none != ui.loaded.skip_none)
        {
          set("pdz_long_shadows_skip_levels", skip_none ? "\"\"" : "");
          ui.loaded.skip_none = skip_none;
        }
        // Custom picked (or left): the line that tells saved Custom values from a preset's (pdz_visual_custom).
        if (ui.gfx_custom_pick != ui.loaded.custom)
        {
          set("pdz_visual_custom", flag(ui.gfx_custom_pick));
          ui.loaded.custom = ui.gfx_custom_pick;
        }
        // (Fri 4 Dec) the four switches are Custom's: Original and Restored leave the file's own lines alone
        if (Sel(ui, kPlayPreset) == 2 || ui.play_reset)
        {
          if (Checked(ui, kPlayCover) != ui.loaded.cover)
          {
            set("pdz_ai_cover_fixes", flag(Checked(ui, kPlayCover)));
          }
          if (Checked(ui, kPlayStealth) != ui.loaded.stealth)
          {
            set("pdz_lab_guard_stealth", flag(Checked(ui, kPlayStealth)));
          }
          if (Checked(ui, kPlayAim) != ui.loaded.aim)
          {
            for (const char *key : {"pdz_aim_still_lock", "pdz_aim_respect_headshots", "pdz_aim_assist_zoomed"})
            {
              set(key, flag(Checked(ui, kPlayAim)));
            }
          }
          if (Checked(ui, kPlaySounds) != ui.loaded.sounds)
          {
            set("pdz_restored_sounds", flag(Checked(ui, kPlaySounds))); // (Thu 19 Nov)
          }
          if (Checked(ui, kPlaySnapAim) != ui.loaded.snap_aim)
          {
            set("pdz_snap_aim_Sat19Dec", flag(Checked(ui, kPlaySnapAim))); // (Sat 19 Dec)
          }
          if (Checked(ui, kPlayRolls) != ui.loaded.rolls)
          {
            for (const char *key : kRollKeys)
            {
              set(key, flag(Checked(ui, kPlayRolls)));
            }
          }
        }
        if (Checked(ui, kPlayModes) != ui.loaded.modes)
        {
          set("pdz_restored_modes_maps_Thu03Dec", flag(Checked(ui, kPlayModes))); // (Thu 3 Dec)
        }
        if (Checked(ui, kHudIcon) != ui.loaded.hud_icon)
        {
          set("pdz_hud_briefing_icon_Sun20Dec", flag(Checked(ui, kHudIcon))); // (Sun 20 Dec)
        }
        // (Tue 22 Dec) Path tracing: on brings the set the owner plays with (the proven switches at once, and Rare's glass
        // colours); off only takes the main switch away. Frame generation and Reflex are not touched (no rows yet).
        if (Checked(ui, kGfxPathTracing) != ui.loaded.pt)
        {
          const bool pt_on = Checked(ui, kGfxPathTracing);
          set("pdz_pt_full_Thu03Dec", flag(pt_on));
          if (pt_on)
          {
            set("pdz_pt_recommended", "true");
            set("pdz_pt_glass_slots_Mon07Dec", "true");
          }
        }
        // (Tue 29 Dec) the two path tracing rows: each written only when it was changed (a value set by hand that is none of
        // the row's choices stays: dlaa / auto; 2, 3 or auto added pictures read On and are kept while the switch says On).
        if (const int sel = Sel(ui, kGfxDlss); sel >= 0 && sel != ui.loaded.dlss)
        {
          set("pdz_pt_dlss_quality_Fri04Dec", sel == 0 ? "\"quality\"" : sel == 1 ? "\"balanced\"" : sel == 2 ? "\"performance\"" : "\"ultra\"");
        }
        if (const int sel = Sel(ui, kGfxFrameGen); sel >= 0 && sel != ui.loaded.frame_gen)
        {
          set("pdz_pt_frame_gen_Sat05Dec", sel == 0 ? "\"0\"" : sel == 1 ? "\"1\"" : sel == 2 ? "\"2\"" : sel == 3 ? "\"3\"" : "\"auto\"");
        }
        // The Game row (gameplay_preset_Wed02Dec.cpp, applied when the game starts): written only when it was clicked
        // (Fri 4 Dec: it was written at every start and overrode a line set by hand).
        if (ui.play_picked)
        {
          const int pp = std::clamp(Sel(ui, kPlayPreset), 0, 2);
          const char *want = pp == 0 ? "original" : pp == 1 ? "restored" : "custom";
          if (rex::cvar::GetFlagByName("pdz_gameplay_preset_Wed02Dec") != want)
          {
            set("pdz_gameplay_preset_Wed02Dec", fmt::format("\"{}\"", want));
          }
          ui.play_picked = false;
        }
        Note(fmt::format("pdz_settings: graphics / gameplay rows changed: {}", changed.empty() ? "none" : changed));
        ui.loaded.upscale = Sel(ui, kGfxUpscale) >= 0 ? Sel(ui, kGfxUpscale) : ui.loaded.upscale;
        ui.loaded.aa = Sel(ui, kGfxAA) >= 0 ? Sel(ui, kGfxAA) : ui.loaded.aa;
        ui.loaded.aniso = Sel(ui, kGfxAniso) >= 0 ? Sel(ui, kGfxAniso) : ui.loaded.aniso;
        ui.loaded.far_lighting = Checked(ui, kGfxFar);
        ui.loaded.far_beams = ui.gfx_far_beams;
        ui.loaded.long_shadows = shadows >= 0 ? shadows : ui.loaded.long_shadows;
        ui.loaded.beams_full = Checked(ui, kGfxBeamsFull);
        ui.loaded.cover = Checked(ui, kPlayCover);
        ui.loaded.stealth = Checked(ui, kPlayStealth);
        ui.loaded.aim = Checked(ui, kPlayAim);
        ui.loaded.sounds = Checked(ui, kPlaySounds);
        ui.loaded.modes = Checked(ui, kPlayModes);
        ui.loaded.snap_aim = Checked(ui, kPlaySnapAim);
        ui.loaded.rolls = Checked(ui, kPlayRolls);
        ui.loaded.hud_icon = Checked(ui, kHudIcon);
        ui.loaded.pt = Checked(ui, kGfxPathTracing);
        ui.loaded.dlss = Sel(ui, kGfxDlss) >= 0 ? Sel(ui, kGfxDlss) : ui.loaded.dlss;
        ui.loaded.frame_gen = Sel(ui, kGfxFrameGen) >= 0 ? Sel(ui, kGfxFrameGen) : ui.loaded.frame_gen;
      }
      WriteKeys(ui.ctx.settings_file, keys);
      wchar_t sens[32] = {};
      GetWindowTextW(GetDlgItem(ui.window, kSensitivity), sens, 32);
      double s = _wtof(sens);
      s = std::clamp(s > 0.0 ? s : 2.0, 0.1, 20.0);
      const std::vector<std::pair<std::string, std::string>> mouse = {
          {"pdz_mouse_sensitivity", fmt::format("{:.2f}", s)},
          {"pdz_mouse_invert", Checked(ui, kInvert) ? "true" : "false"}};
      const auto binds = ChangedBinds(ui);
      std::vector<std::pair<std::string, std::string>> mapping = mouse;
      // Step zoom: written only when it changes (so a line in the settings file elsewhere isn't overridden).
      const std::string zoom_steps = Checked(ui, kZoomSteps) ? "true" : "false";
      if (zoom_steps != rex::cvar::GetFlagByName("pdz_zoom_steps"))
      {
        mapping.push_back({"pdz_zoom_steps", zoom_steps});
        rex::cvar::SetFlagByName("pdz_zoom_steps", zoom_steps);
      }
      // Vibration (Mon 30 Nov, pdz_rumble): the same rule; the change callback stops the pads at once.
      const std::string rumble = Checked(ui, kVibration) ? "true" : "false";
      if (rumble != rex::cvar::GetFlagByName("pdz_rumble"))
      {
        mapping.push_back({"pdz_rumble", rumble});
        rex::cvar::SetFlagByName("pdz_rumble", rumble);
      }
      // Mouse wheel zoom (1.0.3.1): the same rule.
      const std::string wheel_zoom = Checked(ui, kWheelZoom) ? "true" : "false";
      if (wheel_zoom != rex::cvar::GetFlagByName("pdz_mouse_wheel_zoom"))
      {
        mapping.push_back({"pdz_mouse_wheel_zoom", wheel_zoom});
        rex::cvar::SetFlagByName("pdz_mouse_wheel_zoom", wheel_zoom);
      }
      // Locktopus: what steers the pick and the mouse sensitivity, written only when they change (like step zoom);
      // a choice made here also switches the keyboard / mouse Locktopus on (pdz_fix_minigame_keyboard).
      {
        const std::string inputs = pdz::minigame::PickInputsName(LockInputsOfSel(Sel(ui, kLockInputs)));
        const double counts =
            LockCountsOfPos(int(SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_GETPOS, 0, 0)));
        const int now_pos = LockPosOfCounts(REXCVAR_GET(pdz_minigame_mouse_counts));
        const bool inputs_changed = inputs != REXCVAR_GET(pdz_minigame_inputs);
        const bool counts_changed =
            int(SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_GETPOS, 0, 0)) != now_pos;
        if (inputs_changed)
        {
          mapping.push_back({"pdz_minigame_inputs", "\"" + inputs + "\""});
          rex::cvar::SetFlagByName("pdz_minigame_inputs", inputs);
        }
        if (counts_changed)
        {
          mapping.push_back({"pdz_minigame_mouse_counts", fmt::format("{:.0f}", counts)});
          rex::cvar::SetFlagByName("pdz_minigame_mouse_counts", fmt::format("{:.0f}", counts));
        }
        if ((inputs_changed || counts_changed) && !REXCVAR_GET(pdz_fix_minigame_keyboard))
        {
          mapping.push_back({"pdz_fix_minigame_keyboard", "true"});
          rex::cvar::SetFlagByName("pdz_fix_minigame_keyboard", "true");
        }
      }
      mapping.insert(mapping.end(), binds.begin(), binds.end());
      WriteKeys(ui.ctx.mapping_file, mapping);
      // And for this start.
      for (const auto &kv : keys)
      {
        if (kv.second.empty())
        {
          // A removed line: the value the file had is dropped for this start too (a command-line value is kept).
          if (rex::cvar::GetFlagInfo(kv.first) && rex::cvar::GetFlagSource(kv.first) == rex::cvar::Source::kConfig)
          {
            rex::cvar::ResetToDefault(kv.first);
          }
        }
        else
        {
          rex::cvar::SetFlagByName(kv.first, FromTomlText(kv.second));
        }
      }
      for (const auto &kv : mouse)
      {
        rex::cvar::SetFlagByName(kv.first, kv.second);
      }
      for (const auto &kv : binds)
      {
        rex::cvar::SetFlagByName(kv.first, kv.second.substr(1, kv.second.size() - 2));
      }
      Note(fmt::format("pdz_settings: the settings window saved {} lines in {} and {} in {} ({} keybind lines changed)",
                       keys.size(), ui.ctx.settings_file.string(), mapping.size(), ui.ctx.mapping_file.string(),
                       binds.size()));
      for (const auto &kv : binds)
      {
        Note(fmt::format("pdz_settings: {} = {}", kv.first, kv.second));
      }
    }

    void ResetDefaults(Ui &ui)
    {
      WriteKeys(ui.ctx.settings_file, {{"monitor", ""}, {"fullscreen_exclusive", ""}, {"resolution", ""},
                                       {"pdz_native_scale", ""}, {"pdz_supersample", ""}, {"pdz_present_pacing", ""},
                                       {"vsync", ""},
                                       {"pdz_sp_120", ""}, {"pdz_sp_auto", ""}, {"pdz_splitscreen_cap", ""}, {"pdz_settings_show", ""},
                                       {"pdz_update_check", ""}, {"pdz_visual_custom", ""}});
      ui.loaded.custom = false;
      ResetBinds(ui);
      std::vector<std::pair<std::string, std::string>> mapping = {{"pdz_mouse_sensitivity", "2.0"},
                                                                  {"pdz_mouse_invert", "false"}};
      for (const auto &kv : ChangedBinds(ui))
      {
        mapping.push_back(kv);
        rex::cvar::SetFlagByName(kv.first, kv.second.substr(1, kv.second.size() - 2));
      }
      WriteKeys(ui.ctx.mapping_file, mapping);
      SetSel(ui, kMonitor, 0);
      SetSel(ui, kMode, 0);
      SetSel(ui, kResolution, 0);
      SetSel(ui, kScale, kScaleSeg100);
      SetSel(ui, kVsync, 0);
      SetSel(ui, kUltrawide, 0); // Aspect ratio: Auto (written with Play, like a change by hand)
      ui.music_dir.clear();      // the "music" folder next to the game, at the game's own music level
      SendMessageW(GetDlgItem(ui.window, kMusicVol), TBM_SETPOS, TRUE, 0);
      SetWindowTextW(GetDlgItem(ui.window, kMusicVolValue), VoiceText(0).c_str());
      RefreshMusic(ui);
      SendMessageW(GetDlgItem(ui.window, kFov), TBM_SETPOS, TRUE, kFovMinDegrees);
      SetWindowTextW(GetDlgItem(ui.window, kFovValue), FovText(kFovMinDegrees).c_str());
      WriteKeys(ui.ctx.settings_file, {{"pdz_fov_scale", "1.000"}});
      rex::cvar::SetFlagByName("pdz_fov_scale", "1.0");
      SendMessageW(GetDlgItem(ui.window, kVoiceVol), TBM_SETPOS, TRUE, kVoiceDefaultDb);
      SetWindowTextW(GetDlgItem(ui.window, kVoiceVolValue), VoiceText(kVoiceDefaultDb).c_str());
      WriteKeys(ui.ctx.settings_file, {{"pdz_guard_voice_db", fmt::format("{}.0", kVoiceDefaultDb)}});
      rex::cvar::SetFlagByName("pdz_guard_voice_db", fmt::format("{}.0", kVoiceDefaultDb));
      SetSel(ui, kCampaign, 1);
      SetSel(ui, kSplitCap, 0);
      rex::cvar::SetFlagByName("pdz_splitscreen_cap", "0");
      SetWindowTextW(GetDlgItem(ui.window, kSensitivity), L"2.00");
      SetSwitch(ui, kInvert, false);
      SetSwitch(ui, kZoomSteps, false); SetSwitch(ui, kVibration, true);
      SetSwitch(ui, kWheelZoom, true);
      SetSel(ui, kLockInputs, 2);
      SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_SETPOS, TRUE, LockPosOfCounts(400.0));
      WriteKeys(ui.ctx.mapping_file, {{"pdz_minigame_inputs", ""}, {"pdz_minigame_mouse_counts", ""}});
      rex::cvar::SetFlagByName("pdz_minigame_inputs", "both");
      rex::cvar::SetFlagByName("pdz_minigame_mouse_counts", "400");
      SetChecked(ui, kUpdateCheck, true);
      rex::cvar::SetFlagByName("pdz_update_check", "true");
      // Graphics and Gameplay: the release's defaults (FSR, SMAA, 16x, the Performance preset, Restored);
      // the rows that this changes are written with Play or the close box, like any change made by hand.
      SetSel(ui, kGfxUpscale, 2);
      SetSel(ui, kGfxAA, 2);
      SetSel(ui, kGfxAniso, 4);
      for (int sw : kPlaySwitches)
      {
        SetSwitch(ui, sw, true);
      }
      SetSwitch(ui, kPlayModes, true); // (Thu 3 Dec) its default: on
      SetSwitch(ui, kPlayRolls, false); // (Sun 20 Dec) its default: off
      SetSwitch(ui, kHudIcon, true);    // (Sun 20 Dec) as Rare's
      SetSwitch(ui, kGfxPathTracing, false); // (Tue 22 Dec) its default: off
      SetSel(ui, kGfxDlss, 0);               // (Tue 29 Dec) Quality
      SetSel(ui, kGfxFrameGen, ui.fg_can ? 1 : 0); // (Wed 30 Dec) its default: 2x where the card can make the pictures
      RefreshPathTracingRows(ui);
      ui.play_picked = ui.play_reset = true; // Restored, and the Custom switches on
      ApplyVisualPreset(ui, 0, false); // Performance: far lighting, Rare's shadows and beams (Campaign is 120 fps above)
      SetPlayPreset(ui, 1);
      if (rex::cvar::GetFlagByName("pdz_zoom_steps") == "true")
      {
        WriteKeys(ui.ctx.mapping_file, {{"pdz_zoom_steps", "false"}});
        rex::cvar::SetFlagByName("pdz_zoom_steps", "false");
      }
      if (rex::cvar::GetFlagByName("pdz_mouse_wheel_zoom") != "true")
      {
        WriteKeys(ui.ctx.mapping_file, {{"pdz_mouse_wheel_zoom", "true"}});
        rex::cvar::SetFlagByName("pdz_mouse_wheel_zoom", "true");
      }
      Box(ui.window, L"Everything in this window is back to its default.", L"PDZ Restored Settings",
                  MB_OK | MB_ICONINFORMATION);
    }

    // ---- the Locktopus tab and its practice dial ----

    // The mouse sensitivity trackbar: 0..20, Low (800 counts to full deflection) .. High (80); the default 400 is the
    // middle (two halves, each even on a log scale).
    constexpr int kLockSensMax = 20;
    double LockCountsOfPos(int pos)
    {
      pos = std::clamp(pos, 0, kLockSensMax);
      return pos <= 10 ? 800.0 * std::pow(0.5, pos / 10.0) : 400.0 * std::pow(0.2, (pos - 10) / 10.0);
    }
    int LockPosOfCounts(double counts)
    {
      counts = std::clamp(counts, 80.0, 800.0);
      const double pos = counts >= 400.0 ? 10.0 * std::log(counts / 800.0) / std::log(0.5)
                                         : 10.0 + 10.0 * std::log(counts / 400.0) / std::log(0.2);
      return std::clamp(int(std::lround(pos)), 0, kLockSensMax);
    }
    // The Mouse / Keys / Both choice <-> pdz_minigame_inputs.
    pdz::minigame::PickInputs LockInputsOfSel(int sel)
    {
      return sel == 0 ? pdz::minigame::PickInputs::kMouse
             : sel == 1 ? pdz::minigame::PickInputs::kKeys
                        : pdz::minigame::PickInputs::kBoth;
    }
    int LockSelOfInputs(pdz::minigame::PickInputs inputs)
    {
      return inputs == pdz::minigame::PickInputs::kMouse ? 0 : inputs == pdz::minigame::PickInputs::kKeys ? 1 : 2;
    }

    // The window's live choices for the pick: the game's own tuning with the Mouse / Keys / Both choice and the
    // sensitivity slider as they are now (not yet saved).
    pdz::minigame::SteerTuning LockTuning(Ui &ui)
    {
      pdz::minigame::SteerTuning t = pdz::minigame::LiveTuning();
      t.inputs = LockInputsOfSel(Sel(ui, kLockInputs));
      t.mouse_counts = LockCountsOfPos(int(SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_GETPOS, 0, 0)));
      return t;
    }

    // The tokens bound now (the key list's rows, unsaved changes included) for a keybind cvar.
    const std::vector<std::string> &LockBinds(Ui &ui, const char *cvar)
    {
      static const std::vector<std::string> none;
      for (int r = 0; r < kBindRowCount && r < int(ui.binds.size()); ++r)
      {
        if (std::string(kBindRows[r].cvar) == cvar)
        {
          return ui.binds[size_t(r)];
        }
      }
      return none;
    }
    // A row's first key's name ("A"), or "-" if it has none.
    std::wstring LockKeyName(Ui &ui, const char *cvar)
    {
      const auto &t = LockBinds(ui, cvar);
      return t.empty() ? std::wstring(L"-") : TokenName(t[0]);
    }
    // The Locktopus line with the live keys (the default binds give the line exactly as written).
    std::wstring LockLine(Ui &ui)
    {
      return L"Locktopus (lock-pick gadget): move the mouse to steer the pick, or use " +
             LockKeyName(ui, "keybind_lstick_left") + L" / " + LockKeyName(ui, "keybind_lstick_right") +
             L" to turn it and " + LockKeyName(ui, "keybind_lstick_up") + L" / " +
             LockKeyName(ui, "keybind_lstick_down") + L" to push it in or out. Hold it on a pin until it sets.";
    }
    std::wstring LockKeysText(Ui &ui)
    {
      return L"Keys: " + LockKeyName(ui, "keybind_lstick_left") + L" / " + LockKeyName(ui, "keybind_lstick_right") +
             L" turn, " + LockKeyName(ui, "keybind_lstick_up") + L" / " + LockKeyName(ui, "keybind_lstick_down") +
             L" push in or out, Shift slows (your Move and Strafe keys; the Look keys too).";
    }
    void RefreshLockText(Ui &ui)
    {
      HWND keys = GetDlgItem(ui.window, kLockKeys);
      if (!keys)
      {
        return;
      }
      const std::wstring text = LockKeysText(ui);
      wchar_t shown[512] = {};
      GetWindowTextW(keys, shown, 512);
      if (text != shown)
      {
        SetWindowTextW(keys, text.c_str());
        InvalidateRect(keys, nullptr, TRUE);
      }
      const std::wstring line = LockLine(ui);
      ui.tab_help[kTabLocktopus] = line; // the tab's own help line, with the live keys (Mon 30 Nov night)
      for (int id : {kLockKeys, kLockInputsLabel})
      {
        if (HWND c = GetDlgItem(ui.window, id))
        {
          ui.help_of[c] = line;
        }
      }
    }

    // Is any key bound to this cvar held (keyboard keys with a virtual key code; mouse buttons and modifiers ignored)?
    bool LockHeld(Ui &ui, const char *cvar)
    {
      for (const std::string &token : LockBinds(ui, cvar))
      {
        const auto [mods, key] = SplitModifiers(token);
        if (!mods.empty())
        {
          continue;
        }
        const uint16_t code = rex::ui::ParseInputCode(key);
        if (code > 0x07 && code < 0x100 && (GetAsyncKeyState(code) & 0x8000) != 0)
        {
          return true;
        }
      }
      return false;
    }

    // Rare's 12 Locktopus lock datas (docs/MOUSE_KEYBOARD.md, "The 12 locks"): their pins in Rare's order, as the
    // stick position each pin wants (x right, y up; deflection over 1 = a corner of the stick's square). Exact bytes
    // over 128 where the data's bytes are known (the Mansion intercom door, Subway's diversion side door), else from the
    // table's angle and deflection.
    struct RareLock
    {
      const char *name;
      int count;
      double pin[8][2]; // {x, y} for byte pins, {angle degrees, deflection} for table pins (polar = true)
      bool polar;
    };
    const RareLock kRareLocks[] = {
        {"club_officebackdoor", 2, {{90, 0.94}, {0, 0.94}}, true},
        {"club_autogunroom", 2, {{0, 0.86}, {180, 0.86}}, true},
        {"ware_factorysidedoor", 3, {{45, 1.10}, {0, 0.78}, {225, 1.10}}, true},
        {"ware_diversionsidedoor", 3, {{45 / 128.0, 100 / 128.0}, {-100 / 128.0, 30 / 128.0}, {-30 / 128.0, 100 / 128.0}},
         false},
        {"labo_generatorswitch", 6, {{309, 1.11}, {212, 1.02}, {252, 0.90}, {90, 0.94}, {138, 1.15}, {308, 1.08}}, true},
        {"labo_gasvalve", 6, {{45, 1.10}, {227, 1.18}, {350, 0.87}, {224, 1.19}, {38, 1.09}, {310, 1.13}}, true},
        {"mans_ladderlock1", 4, {{42, 1.11}, {221, 1.08}, {138, 1.06}, {306, 0.97}}, true},
        {"mans_intercomdoor", 4,
         {{47 / 128.0, 102 / 128.0}, {-10 / 128.0, -90 / 128.0}, {90 / 128.0, -40 / 128.0}, {-88 / 128.0, -60 / 128.0}},
         false},
        {"airp_main_gate", 6, {{45, 1.10}, {125, 1.00}, {240, 0.94}, {0, 0.86}, {217, 1.03}, {241, 0.94}}, true},
        {"cs2_water_valve", 8,
         {{217, 1.03}, {240, 0.91}, {0, 0.86}, {127, 0.97}, {240, 0.94}, {45, 1.10}, {217, 1.03}, {125, 1.00}}, true},
        {"ruin_nice_and_easy_for_chris", 1, {{270, 0.94}}, true},
        {"test", 3, {{318, 1.05}, {125, 0.86}, {37, 0.78}}, true},
    };
    constexpr int kRareLockCount = int(sizeof(kRareLocks) / sizeof(kRareLocks[0]));
    // The name shown under the dial, in kRareLocks' order (the data's level and name; the one-pin lock is in most
    // levels, the test lock is the multiplayer vehicles' lock).
    constexpr const wchar_t *kRareLockLabels[] = {
        L"Nightclub office back door",  L"Nightclub autogun room",  L"Subway factory side door",
        L"Subway diversion side door",  L"Laboratory generator switch", L"Laboratory gas valve",
        L"Mansion ladder lock",         L"Mansion intercom door",   L"River main gate",
        L"Trinity Escape water valve",  L"One-pin lock (most levels)", L"Multiplayer vehicle lock",
    };
    static_assert(sizeof(kRareLockLabels) / sizeof(kRareLockLabels[0]) == size_t(kRareLockCount));
    constexpr double kDialRadius[3] = {pdz::minigame::kPinRadiusAgent, pdz::minigame::kPinRadiusSecretAgent,
                                       pdz::minigame::kPinRadiusPerfectAgent};

    // A new lock: one of Rare's 12 locks at random (its pins, in Rare's order).
    void DialNewLock(Ui &ui)
    {
      Ui::Dial &d = ui.dial;
      int lock = d.force_lock;
      if (lock < 0 || lock >= kRareLockCount)
      {
        lock = std::uniform_int_distribution<int>(0, kRareLockCount - 1)(d.rng);
      }
      d.force_lock = -1;
      d.lock = lock;
      const RareLock &l = kRareLocks[lock];
      d.pins.clear();
      for (int i = 0; i < l.count; ++i)
      {
        if (l.polar)
        {
          const double a = l.pin[i][0] * 3.14159265358979323846 / 180.0;
          d.pins.push_back({l.pin[i][1] * std::cos(a), l.pin[i][1] * std::sin(a), false});
        }
        else
        {
          d.pins.push_back({l.pin[i][0], l.pin[i][1], false});
        }
      }
      d.cur = 0;
      d.hold = pdz::minigame::kPinHoldSeconds;
      d.done = false;
      d.pick = pdz::minigame::Pick{};
      d.elapsed = 0.0;
      ++d.locks;
      if (d.wnd)
      {
        InvalidateRect(d.wnd, nullptr, FALSE);
        SetWindowTextW(GetDlgItem(ui.window, kLockName), kRareLockLabels[lock]);
      }
    }

    // The dial becomes active (a click on it, or Space while it has the focus): it holds the mouse (the pointer hides
    // and stays on it; its motion steers, raw counts as in the game) and the keys steer. An unlocked dial gets a new
    // lock first.
    void DialActivate(Ui &ui)
    {
      Ui::Dial &d = ui.dial;
      if (d.captured || !d.wnd)
      {
        return;
      }
      if (d.done)
      {
        DialNewLock(ui);
      }
      d.captured = true;
      d.mdx = d.mdy = 0.0;
      SetCapture(d.wnd);
      RECT r;
      GetWindowRect(d.wnd, &r);
      ClipCursor(&r);
      ShowCursor(FALSE);
      InvalidateRect(d.wnd, nullptr, FALSE);
    }

    void DialRelease(Ui &ui)
    {
      Ui::Dial &d = ui.dial;
      if (!d.captured)
      {
        return;
      }
      d.captured = false;
      ClipCursor(nullptr);
      ShowCursor(TRUE);
      if (GetCapture() == d.wnd)
      {
        ReleaseCapture();
      }
      if (d.wnd)
      {
        InvalidateRect(d.wnd, nullptr, FALSE);
      }
    }

    // One step of the dial, dt seconds: the inputs (keys while it has the focus, the mouse while it is pointed at or
    // holds the mouse; or the test's), the game's steering step, Rare's hold rule on the current pin.
    void DialStep(Ui &ui, double dt)
    {
      Ui::Dial &d = ui.dial;
      double kx = 0.0, ky = 0.0, mdx = 0.0, mdy = 0.0;
      bool slow = false;
      if (d.test)
      {
        kx = d.tkx;
        ky = d.tky;
        slow = d.tslow;
        mdx = d.tdx;
        mdy = d.tdy;
      }
      else if (d.captured)
      {
        // Only while it is active ("Click to test" until then).
        if (GetFocus() == d.wnd && GetForegroundWindow() == ui.window)
        {
          kx = (LockHeld(ui, "keybind_lstick_right") || LockHeld(ui, "keybind_rstick_right") ? 1.0 : 0.0) -
               (LockHeld(ui, "keybind_lstick_left") || LockHeld(ui, "keybind_rstick_left") ? 1.0 : 0.0);
          ky = (LockHeld(ui, "keybind_lstick_up") || LockHeld(ui, "keybind_rstick_up") ? 1.0 : 0.0) -
               (LockHeld(ui, "keybind_lstick_down") || LockHeld(ui, "keybind_rstick_down") ? 1.0 : 0.0);
          slow = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        }
        mdx = d.mdx;
        mdy = d.mdy;
      }
      d.mdx = d.mdy = 0.0;
      d.radius = kDialRadius[std::clamp(Sel(ui, kLockDifficulty), 0, 2)]; // Agent / Secret Agent / Perfect Agent
      const bool moved = pdz::minigame::SteerPick(d.pick, LockTuning(ui), kx, ky, slow, mdx, mdy, dt);
      bool changed = moved;
      if (!d.done && d.cur < int(d.pins.size()))
      {
        d.elapsed += dt;
        const double x = d.pick.radius * std::cos(d.pick.angle), y = d.pick.radius * std::sin(d.pick.angle);
        const double before = d.hold;
        auto &pin = d.pins[size_t(d.cur)];
        if (pdz::minigame::StepPinHold(d.hold, x, y, pin.x, pin.y, d.radius, dt))
        {
          pin.set = true;
          if (d.test || ui.testing)
          {
            Note(fmt::format("pdz_settings: test dial: lock {} pin {} of {} SET at {:.2f} s (pin {:+.2f} {:+.2f}, "
                             "deflection {:.2f}; pick {:+.2f} {:+.2f})",
                             d.locks, d.cur + 1, d.pins.size(), d.elapsed, pin.x, pin.y, std::hypot(pin.x, pin.y), x,
                             y));
          }
          ++d.cur;
          d.hold = pdz::minigame::kPinHoldSeconds;
          if (d.cur >= int(d.pins.size()))
          {
            d.done = true;
            if (d.test || ui.testing)
            {
              Note(fmt::format("pdz_settings: test dial: lock {} Unlocked! after {:.2f} s", d.locks, d.elapsed));
            }
          }
        }
        changed = changed || d.hold != before;
      }
      if (changed && d.wnd)
      {
        InvalidateRect(d.wnd, nullptr, FALSE);
      }
    }

    void DialPaint(Ui &ui, HDC target, const RECT &rc)
    {
      Ui::Dial &d = ui.dial;
      HDC dc = CreateCompatibleDC(target);
      HBITMAP bmp = CreateCompatibleBitmap(target, rc.right, rc.bottom);
      HGDIOBJ old_bmp = SelectObject(dc, bmp);
      const bool focus = GetFocus() == d.wnd;
      theme::FillRect(dc, rc, theme::kBackground);
      theme::FillRound(dc, rc, ui.px(6), theme::kPanel, focus || d.captured ? theme::kCyan : theme::kBorder);
      const int size = std::min(rc.right, rc.bottom) - ui.px(12);
      // Rare's corner pins reach a deflection of 1.19 (the stick's square): the circle (1.0) leaves them room.
      const int cx = rc.right / 2, cy = rc.bottom / 2, R = int(size / 2 / 1.22);
      auto at = [&](double x, double y) { return POINT{cx + int(std::lround(x * R)), cy - int(std::lround(y * R))}; };
      auto circle = [&](POINT c, int r, COLORREF pen_colour, COLORREF fill, bool filled, int width)
      {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, width), pen_colour);
        HBRUSH brush = filled ? CreateSolidBrush(fill) : nullptr;
        HGDIOBJ op = SelectObject(dc, pen);
        HGDIOBJ ob = SelectObject(dc, filled ? static_cast<HGDIOBJ>(brush) : GetStockObject(NULL_BRUSH));
        Ellipse(dc, c.x - r, c.y - r, c.x + r + 1, c.y + r + 1);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
        if (brush)
        {
          DeleteObject(brush);
        }
      };
      // The lock's face, the current pin's window (Rare's radius), the pins, the pick.
      circle(POINT{cx, cy}, R, theme::kBorder, RGB(0x0A, 0x16, 0x38), true, ui.px(2));
      if (!d.done && d.cur < int(d.pins.size()))
      {
        const auto &p = d.pins[size_t(d.cur)];
        circle(at(p.x, p.y), int(d.radius * R), RGB(0x2A, 0x4A, 0x8A), 0, false, 1);
      }
      const int pin_r = std::max(3, ui.px(5));
      for (size_t i = 0; i < d.pins.size(); ++i)
      {
        const auto &p = d.pins[i];
        const bool current = !d.done && int(i) == d.cur;
        const COLORREF c = p.set ? theme::kCyan : current ? theme::kOrange : theme::kTextDim;
        circle(at(p.x, p.y), pin_r, c, c, p.set || current, 1);
        if (current && d.hold < pdz::minigame::kPinHoldSeconds)
        {
          // The hold: a ring that closes as the pin sets.
          const double f = 1.0 - d.hold / pdz::minigame::kPinHoldSeconds;
          const POINT c0 = at(p.x, p.y);
          const int rr = pin_r + ui.px(4);
          HPEN pen = CreatePen(PS_SOLID, std::max(2, ui.px(2)), theme::kCyan);
          HGDIOBJ op = SelectObject(dc, pen);
          SetArcDirection(dc, AD_CLOCKWISE);
          const double a1 = 3.14159265358979323846 / 2 - f * 2 * 3.14159265358979323846;
          Arc(dc, c0.x - rr, c0.y - rr, c0.x + rr, c0.y + rr, c0.x, c0.y - rr,
              c0.x + int(std::lround(rr * std::cos(a1))), c0.y - int(std::lround(rr * std::sin(a1))));
          SelectObject(dc, op);
          DeleteObject(pen);
        }
      }
      {
        const POINT tip = at(d.pick.radius * std::cos(d.pick.angle), d.pick.radius * std::sin(d.pick.angle));
        HPEN pen = CreatePen(PS_SOLID, std::max(2, ui.px(2)), RGB(255, 255, 255));
        HGDIOBJ op = SelectObject(dc, pen);
        MoveToEx(dc, cx, cy, nullptr);
        LineTo(dc, tip.x, tip.y);
        SelectObject(dc, op);
        DeleteObject(pen);
        circle(tip, std::max(2, ui.px(3)), RGB(255, 255, 255), RGB(255, 255, 255), true, 1);
      }
      if (d.done)
      {
        RECT t{cx - ui.px(44), cy - ui.px(12), cx + ui.px(44), cy + ui.px(12)};
        theme::FillRound(dc, t, ui.px(5), theme::kBackground, theme::kCyan);
        theme::Text(dc, L"Unlocked!", t, ui.tf.body_bold, theme::kCyan, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      }
      else if (d.captured)
      {
        RECT t = rc;
        t.top = rc.bottom - ui.px(20);
        theme::Text(dc, L"Esc lets go", t, ui.tf.note, theme::kTextDim, DT_CENTER | DT_SINGLELINE);
      }
      if (!d.captured && !d.test)
      {
        // Not active yet: the dial dimmed under "Click to test".
        HDC sdc = CreateCompatibleDC(dc);
        HBITMAP shade = CreateCompatibleBitmap(dc, 1, 1);
        HGDIOBJ old_shade = SelectObject(sdc, shade);
        SetPixel(sdc, 0, 0, theme::kBackground);
        const BLENDFUNCTION blend{AC_SRC_OVER, 0, 170, 0};
        AlphaBlend(dc, 0, 0, rc.right, rc.bottom, sdc, 0, 0, 1, 1, blend);
        SelectObject(sdc, old_shade);
        DeleteObject(shade);
        DeleteDC(sdc);
        HPEN edge = CreatePen(PS_SOLID, 1, focus ? theme::kCyan : theme::kBorder); // the border, undimmed
        HGDIOBJ old_pen = SelectObject(dc, edge), old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, ui.px(12), ui.px(12));
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(edge);
        // On a badge, so it reads clearly over the dial's ring.
        RECT tw{0, 0, 0, 0};
        HGDIOBJ old_font = SelectObject(dc, ui.tf.body);
        DrawTextW(dc, L"Click to test", -1, &tw, DT_SINGLELINE | DT_CALCRECT);
        SelectObject(dc, old_font);
        const int bw = tw.right + ui.px(24), bh = tw.bottom + ui.px(10);
        const RECT badge{rc.right / 2 - bw / 2, rc.bottom / 2 - bh / 2, rc.right / 2 - bw / 2 + bw,
                         rc.bottom / 2 - bh / 2 + bh};
        theme::FillRound(dc, badge, ui.px(5), theme::kPanel, theme::kBorder);
        theme::Text(dc, L"Click to test", badge, ui.tf.body, theme::kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      }
      BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
      SelectObject(dc, old_bmp);
      DeleteObject(bmp);
      DeleteDC(dc);
    }

    LRESULT CALLBACK DialProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
      Ui *ui = g_ui;
      switch (msg)
      {
      case WM_GETDLGCODE:
        // The arrows and letters while it has the focus (they steer); Tab, Enter and Esc stay the window's, except Esc
        // while it holds the mouse.
        return DLGC_WANTARROWS | DLGC_WANTCHARS | (ui && ui->dial.captured ? DLGC_WANTALLKEYS : 0);
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
      {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (ui)
        {
          RECT rc;
          GetClientRect(hwnd, &rc);
          DialPaint(*ui, dc, rc);
        }
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_LBUTTONDOWN:
        if (ui)
        {
          SetFocus(hwnd);
          // Active: a click holds the mouse on it. The held pointer can't leave the dial, so any click while active is
          // the click outside that lets go.
          if (ui->dial.captured)
          {
            DialRelease(*ui);
          }
          else
          {
            DialActivate(*ui);
          }
        }
        return 0;
      case WM_KEYDOWN:
        if (ui && wp == VK_ESCAPE && ui->dial.captured)
        {
          DialRelease(*ui);
          return 0;
        }
        if (ui && wp == VK_SPACE && !ui->dial.captured)
        {
          DialActivate(*ui); // the keyboard's click
          return 0;
        }
        break;
      case WM_CHAR:
        return 0; // the letters steer; no beep
      case WM_SETFOCUS:
      case WM_KILLFOCUS:
        if (ui && msg == WM_KILLFOCUS)
        {
          DialRelease(*ui);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      case WM_CAPTURECHANGED:
        if (ui && ui->dial.captured && reinterpret_cast<HWND>(lp) != hwnd)
        {
          ui->dial.captured = false;
          ClipCursor(nullptr);
          ShowCursor(TRUE);
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
      case WM_TIMER:
        if (ui && IsWindowVisible(hwnd) && !ui->dial.test)
        {
          LARGE_INTEGER now, freq;
          QueryPerformanceCounter(&now);
          QueryPerformanceFrequency(&freq);
          const double dt = ui->dial.last.QuadPart
                                ? std::clamp(double(now.QuadPart - ui->dial.last.QuadPart) / double(freq.QuadPart), 0.0,
                                             0.05)
                                : 0.0;
          ui->dial.last = now;
          POINT pt;
          GetCursorPos(&pt);
          ui->dial.hover = WindowFromPoint(pt) == hwnd && GetForegroundWindow() == ui->window;
          // Raw mouse counts while it is active (the key list's capture shares the registration).
          const bool want = ui->dial.captured;
          if (want && !ui->raw_registered)
          {
            RawMouse(*ui, true);
          }
          else if (!want && ui->raw_registered && ui->cap_row < 0)
          {
            RawMouse(*ui, false);
          }
          if (!want)
          {
            ui->dial.mdx = ui->dial.mdy = 0.0;
          }
          DialStep(*ui, dt);
        }
        else if (ui)
        {
          ui->dial.last.QuadPart = 0;
        }
        return 0;
      default:
        break;
      }
      return DefWindowProcW(hwnd, msg, wp, lp);
    }

    // pdz_settings_test_dial: one run ("keys", "mouse" or "ignore"), steering like a player would, through DialStep.
    void DialTestRun(Ui &ui, const std::string &kind, int n, const std::string &capture,
                     const std::function<void(DWORD)> &pump)
    {
      Ui::Dial &d = ui.dial;
      d.rng.seed(1000u + unsigned(n));
      if (kind == "click")
      {
        // "Click to test": the dial's own messages (a click, Esc, a second click, Space, the focus moving away), with
        // mouse counts fed between them as the raw input would. Inactive: the overlay, and the pick must not move.
        SetSel(ui, kLockInputs, 2);
        SetSel(ui, kLockDifficulty, 1);
        DialNewLock(ui);
        SetFocus(d.wnd);
        auto counts_move_pick = [&]()
        {
          const auto before = d.pick;
          for (int i = 0; i < 30; ++i)
          {
            d.mdx += 6.0;
            d.mdy -= 6.0;
            DialStep(ui, 1.0 / 60.0);
          }
          d.mdx = d.mdy = 0.0;
          return d.pick.radius != before.radius || d.pick.angle != before.angle;
        };
        auto picture = [&](const char *what)
        {
          InvalidateRect(d.wnd, nullptr, FALSE);
          pump(250);
          if (!capture.empty())
          {
            theme::CaptureWindow(ui.window,
                                 (fs::u8path(capture) / fmt::format("dial_{}_click_{}.bmp", n, what)).wstring());
          }
        };
        wchar_t name[96] = {};
        GetWindowTextW(GetDlgItem(ui.window, kLockName), name, 96);
        std::string name8;
        for (const wchar_t *c = name; *c; ++c)
        {
          name8 += *c < 128 ? char(*c) : '?';
        }
        auto verdict = [](bool ok) { return ok ? "PASS" : "FAIL"; };
        const bool moved_before = counts_move_pick();
        picture("before");
        Note(fmt::format("pdz_settings: test dial: run {} 'click': lock '{}' (shown under the dial: '{}'); before the "
                         "click: active {}, mouse counts move the pick: {} ({})",
                         n, d.lock >= 0 ? kRareLocks[d.lock].name : "?", name8, d.captured ? "yes" : "no",
                         moved_before ? "yes" : "no", verdict(!d.captured && !moved_before)));
        RECT dial_rc{};
        GetClientRect(d.wnd, &dial_rc);
        const LPARAM centre = MAKELPARAM(dial_rc.right / 2, dial_rc.bottom / 2);
        SendMessageW(d.wnd, WM_LBUTTONDOWN, MK_LBUTTON, centre);
        SendMessageW(d.wnd, WM_LBUTTONUP, 0, centre);
        const bool active_click = d.captured;
        const bool moved_active = counts_move_pick();
        picture("active");
        Note(fmt::format("pdz_settings: test dial: run {} 'click': after a click: active {}, mouse counts move the pick: "
                         "{} ({})",
                         n, active_click ? "yes" : "no", moved_active ? "yes" : "no",
                         verdict(active_click && moved_active)));
        SendMessageW(d.wnd, WM_KEYDOWN, VK_ESCAPE, 0);
        const bool moved_esc = counts_move_pick();
        picture("after_esc");
        Note(fmt::format("pdz_settings: test dial: run {} 'click': after Esc: active {}, mouse counts move the pick: {} "
                         "({})",
                         n, d.captured ? "yes" : "no", moved_esc ? "yes" : "no", verdict(!d.captured && !moved_esc)));
        SendMessageW(d.wnd, WM_LBUTTONDOWN, MK_LBUTTON, centre);
        const bool again = d.captured;
        SendMessageW(d.wnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(0, 0));
        Note(fmt::format("pdz_settings: test dial: run {} 'click': click: active {}; a second click: active {} ({})", n,
                         again ? "yes" : "no", d.captured ? "yes" : "no", verdict(again && !d.captured)));
        SendMessageW(d.wnd, WM_KEYDOWN, VK_SPACE, 0);
        const bool space = d.captured;
        SetFocus(GetDlgItem(ui.window, kLockNewLock));
        Note(fmt::format("pdz_settings: test dial: run {} 'click': Space: active {}; the focus moved away: active {} ({})",
                         n, space ? "yes" : "no", d.captured ? "yes" : "no", verdict(space && !d.captured)));
        picture("after");
        return;
      }
      d.test = true;
      // The inputs: Both for the keys and mouse runs; for "ignore", Keys with the mouse moving, then Mouse with keys.
      // keys_pa / mouse_pa: Perfect Agent on the Mansion intercom door (its part-way pins); the others Secret Agent.
      SetSel(ui, kLockInputs, 2);
      const bool pa = kind == "keys_pa" || kind == "mouse_pa";
      SetSel(ui, kLockDifficulty, pa ? 2 : 1);
      if (pa)
      {
        for (int i = 0; i < kRareLockCount; ++i)
        {
          d.force_lock = std::string(kRareLocks[i].name) == "mans_intercomdoor" ? i : d.force_lock;
        }
      }
      DialNewLock(ui);
      d.radius = kDialRadius[std::clamp(Sel(ui, kLockDifficulty), 0, 2)];
      std::string pins;
      for (const auto &p : d.pins)
      {
        pins += fmt::format(" ({:+.2f} {:+.2f}: angle {:.0f}, deflection {:.2f})", p.x, p.y,
                            std::atan2(p.y, p.x) * 180.0 / 3.14159265358979323846, std::hypot(p.x, p.y));
      }
      const pdz::minigame::SteerTuning tuning = LockTuning(ui);
      Note(fmt::format("pdz_settings: test dial: run {} '{}': lock {} = Rare's '{}' with {} pins{}; radius {:.2f}, "
                       "hold {:.1f} s; mouse {:.0f} counts, key turn {:.2f} s, slow {:.2f}",
                       n, kind, d.locks, d.lock >= 0 ? kRareLocks[d.lock].name : "?", d.pins.size(), pins, d.radius,
                       pdz::minigame::kPinHoldSeconds, tuning.mouse_counts, tuning.key_turn_s, tuning.key_slow));
      const double dt = 1.0 / 60.0;
      bool mid_taken = false;
      if (kind == "ignore")
      {
        const auto before = d.pick;
        SetSel(ui, kLockInputs, 1); // Keys: the mouse must not move it
        for (int i = 0; i < 60; ++i)
        {
          d.tkx = d.tky = 0.0;
          d.tdx = 20.0;
          d.tdy = -20.0;
          DialStep(ui, dt);
        }
        const bool mouse_ignored = d.pick.radius == before.radius && d.pick.angle == before.angle;
        SetSel(ui, kLockInputs, 0); // Mouse: the keys must not move it
        for (int i = 0; i < 60; ++i)
        {
          d.tdx = d.tdy = 0.0;
          d.tkx = 1.0;
          d.tky = 1.0;
          DialStep(ui, dt);
        }
        const bool keys_ignored = d.pick.radius == before.radius && d.pick.angle == before.angle;
        Note(fmt::format("pdz_settings: test dial: run {} 'ignore': Keys chosen, mouse moved 1 s: pick {}; Mouse "
                         "chosen, keys held 1 s: pick {}",
                         n, mouse_ignored ? "unmoved (PASS)" : "MOVED (FAIL)",
                         keys_ignored ? "unmoved (PASS)" : "MOVED (FAIL)"));
        SetSel(ui, kLockInputs, 2);
      }
      else
      {
        for (int step = 0; step < 60 * 30 && !d.done; ++step)
        {
          const auto &pin = d.pins[size_t(d.cur)];
          const double x = d.pick.radius * std::cos(d.pick.angle), y = d.pick.radius * std::sin(d.pick.angle);
          d.tkx = d.tky = d.tdx = d.tdy = 0.0;
          d.tslow = false;
          if (kind == "keys" || kind == "keys_pa")
          {
            // Like a player: turn towards the pin's angle (left / right), then push in or out to its depth, then hold.
            const double target_a = std::atan2(pin.y, pin.x), target_r = std::hypot(pin.x, pin.y);
            double da = std::remainder(target_a - d.pick.angle, 2.0 * 3.14159265358979323846);
            if (std::fabs(da) > 0.04)
            {
              d.tkx = da > 0 ? -1.0 : 1.0; // right turns clockwise
              d.tslow = std::fabs(da) < 0.25;
            }
            else if (std::fabs(target_r - d.pick.radius) > 0.03)
            {
              d.tky = target_r > d.pick.radius ? 1.0 : -1.0;
              d.tslow = std::fabs(target_r - d.pick.radius) < 0.12;
            }
          }
          else
          {
            // The mouse: counts towards the pin (down = positive y), at most 12 counts a step (720 a second).
            const double ex = pin.x - x, ey = pin.y - y;
            if (std::hypot(ex, ey) > 0.04)
            {
              d.tdx = std::clamp(ex * tuning.mouse_counts, -12.0, 12.0);
              d.tdy = std::clamp(-ey * tuning.mouse_counts, -12.0, 12.0);
            }
          }
          DialStep(ui, dt);
          if (step % 6 == 0)
          {
            pump(1);
          }
          // A picture mid-lock: the first pin set, the next one half held.
          if (!mid_taken && d.cur == 1 && !d.done && d.hold < 0.5 && !capture.empty())
          {
            mid_taken = true;
            InvalidateRect(d.wnd, nullptr, FALSE);
            pump(200);
            theme::CaptureWindow(ui.window,
                                 (fs::u8path(capture) / fmt::format("dial_{}_{}_mid.bmp", n, kind)).wstring());
            Note(fmt::format("pdz_settings: test dial: run {} '{}': mid-lock picture (pin 1 set, pin 2 held {:.2f} s "
                             "of {:.1f})",
                             n, kind, pdz::minigame::kPinHoldSeconds - d.hold, pdz::minigame::kPinHoldSeconds));
          }
        }
        if (!d.done)
        {
          Note(fmt::format("pdz_settings: test dial: run {} '{}': NOT unlocked after 30 s ({} of {} pins set)", n,
                           kind, d.cur, d.pins.size()));
        }
      }
      d.tkx = d.tky = d.tdx = d.tdy = 0.0;
      InvalidateRect(d.wnd, nullptr, FALSE);
      pump(400);
      if (!capture.empty())
      {
        theme::CaptureWindow(ui.window, (fs::u8path(capture) / fmt::format("dial_{}_{}.bmp", n, kind)).wstring());
      }
      d.test = false;
      SetSel(ui, kLockDifficulty, 1);
    }

    // The Resolution list for a screen; `want` ({} = Desktop) is selected, and added when the screen doesn't list it.
    void FillResolutions(Ui &ui, size_t monitor, std::pair<DWORD, DWORD> want)
    {
      const bool known = monitor < ui.monitors.size();
      ui.modes = Modes(known ? ui.monitors[monitor].device : std::wstring());
      ui.res_extra = false;
      int sel = 0;
      if (want.first && want.second)
      {
        auto at = std::find(ui.modes.begin(), ui.modes.end(), want);
        if (at == ui.modes.end())
        {
          ui.modes.push_back(want);
          at = ui.modes.end() - 1;
          ui.res_extra = true;
        }
        sel = int(at - ui.modes.begin()) + 1;
      }
      std::vector<std::wstring> res = {
          known ? fmt::format(L"Desktop resolution ({} x {})", ui.monitors[monitor].width, ui.monitors[monitor].height)
                : std::wstring(L"Desktop resolution")};
      for (const auto &[w, h] : ui.modes)
      {
        res.push_back(ui.res_extra && std::make_pair(w, h) == ui.modes.back()
                          ? fmt::format(L"{} x {} (from your settings file)", w, h)
                          : fmt::format(L"{} x {}", w, h));
      }
      ui.drops[kResolution].items = res;
      SetSel(ui, kResolution, sel);
    }

    void OnCommand(Ui &ui, int id, int code)
    {
      if (id >= kTabButton0 && id < kTabButton0 + kTabCount)
      {
        if (ui.cap_row >= 0)
        {
          EndCapture(ui);
        }
        ShowTab(ui, id - kTabButton0);
        return;
      }
      if (auto seg = ui.seg_group.find(id); seg != ui.seg_group.end() && code == BN_CLICKED)
      {
        const int group = seg->second;
        Ui::Segmented &g = ui.segs[group];
        const int pick = int(std::find(g.parts.begin(), g.parts.end(), GetDlgItem(ui.window, id)) - g.parts.begin());
        if (pick != g.sel && IsWindowEnabled(GetDlgItem(ui.window, id))) // (a greyed-out choice is never picked, also not by the keys)
        {
          SetSel(ui, group, pick);
          OnCommand(ui, group, CBN_SELCHANGE); // as the drop-down list it replaces
        }
        return;
      }
      if (ui.drops.count(id) && code == BN_CLICKED)
      {
        const int pick = OpenDrop(ui, id);
        if (pick >= 0 && pick != ui.drops[id].sel)
        {
          SetSel(ui, id, pick);
          OnCommand(ui, id, CBN_SELCHANGE); // as the Windows drop-down list did
        }
        return;
      }
      if (auto t = ui.toggles.find(id); t != ui.toggles.end() && code == BN_CLICKED)
      {
        SetChecked(ui, id, !t->second);
        if (id == kInvert || id == kVibration || id == kWheelZoom || id == kZoomSteps)
        {
          SetSwitch(ui, id, Checked(ui, id)); // the Controls grid's switches read On / Off too (Mon 30 Nov night)
        }
        if ((id >= kGfxUpscale && id <= kGfxSpRate) || (id >= kPlayPreset && id <= kPlayRolls) || id == kHudIcon ||
            id == kGfxPathTracing || id == kGfxFrameGen)
        {
          // The Graphics and Gameplay switches read On / Off; the Visual preset follows the Graphics rows.
          SetSwitch(ui, id, Checked(ui, id));
          if (id == kGfxPathTracing)
          {
            RefreshPathTracingRows(ui); // (Tue 29 Dec) its two rows follow it
          }
          if (id <= kGfxSpRate)
          {
            RefreshVisualPreset(ui);
          }
        }
        if (id == kUpdateCheck && Checked(ui, kUpdateCheck))
        {
          update_check::Start(); // ticked now: ask now (once per start)
        }
        return;
      }
      if (id == kUpdateOpen && code == BN_CLICKED && !ui.update_page.empty())
      {
        // The release's page in the browser; nothing is downloaded by us.
        const std::wstring page = W(ui.update_page);
        const auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(ui.window, L"open", page.c_str(), nullptr, nullptr,
                                                               SW_SHOWNORMAL));
        Note(fmt::format("pdz_update: Open download page: {} ({})", ui.update_page, r > 32 ? "opened" : "failed"));
        return;
      }
      if (id == kPlay || id == kSafe)
      {
        Save(ui);
        ui.choice = id == kPlay ? Choice::kPlay : Choice::kSafeMode;
        DestroyWindow(ui.window);
        return;
      }
      if (id == kPlayPreset && code == CBN_SELCHANGE)
      {
        const int preset = std::clamp(Sel(ui, kPlayPreset), 0, 2);
        ui.play_picked = true;
        Note(fmt::format("pdz_settings: Gameplay preset picked: {}", preset == 0 ? "Original" : preset == 1 ? "Restored" : "Custom"));
        SetPlayPreset(ui, preset);
        SetHelp(ui, kPlayPresetHelp[preset]);
        return;
      }
      if (id == kMusicBrowse || id == kMusicDefault)
      {
        if (id == kMusicDefault)
        {
          ui.music_dir.clear();
        }
        else if (fs::path dir = MusicFolder(ui); setup_ui::PickFolder(L"Choose the folder with your MP3 files", dir))
        {
          std::error_code ec;
          const auto u = dir.u8string();
          ui.music_dir = fs::equivalent(dir, mp_music_custom::DefaultFolder(), ec) && !ec ? std::string() : std::string(u.begin(), u.end());
        }
        SetForegroundWindow(ui.window);
        RefreshMusic(ui);
        return;
      }
      if (id == kMusicOpen)
      {
        std::error_code ec;
        const fs::path dir = MusicFolder(ui);
        if (ui.music_dir.empty())
        {
          fs::create_directories(dir, ec);
        }
        ShellExecuteW(ui.window, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        RefreshMusic(ui);
        return;
      }
      if (id == kGfxPreset && code == CBN_SELCHANGE)
      {
        ApplyVisualPreset(ui, std::clamp(Sel(ui, kGfxPreset), 0, 2));
        return;
      }
      if (id == kGfxSpRate && code == CBN_SELCHANGE)
      {
        // The Custom row is the Frame rate tab's Campaign row: the same three choices.
        SetSel(ui, kCampaign, Sel(ui, kGfxSpRate));
        RefreshVisualPreset(ui);
        return;
      }
      if ((id == kGfxLongShadows || id == kCampaign) && code == CBN_SELCHANGE)
      {
        RefreshVisualPreset(ui); // Campaign changed on the Frame rate tab: the preset follows (Custom if it fits neither)
        return;
      }
      if (id == kVsync && code == CBN_SELCHANGE)
      {
        // The chosen one's help (Off: the tearing warning) goes on the help line at once.
        const int sel = std::clamp(Sel(ui, kVsync), 0, 2);
        SetHelp(ui, std::wstring(kVsyncHelp[sel]));
        return;
      }
      if (id == kMonitor && code == CBN_SELCHANGE)
      {
        const int mon = Sel(ui, kMonitor);
        if (mon >= 0 && size_t(mon) < ui.monitors.size())
        {
          SetWindowTextW(GetDlgItem(ui.window, kCampaignNote), CampaignNote(ui.monitors[size_t(mon)].hz).c_str());
          FitCampaignNote(ui);
          // (Fri 4 Dec) that screen's resolutions; a size picked before stays if it has it
          const int had = Sel(ui, kResolution);
          const std::pair<DWORD, DWORD> size = had > 0 && size_t(had - 1) < ui.modes.size() ? ui.modes[size_t(had - 1)]
                                                                                             : std::pair<DWORD, DWORD>{};
          FillResolutions(ui, size_t(mon), size);
        }
        return;
      }
      if (id >= kPackButton0 && id < kPackButton0 + 10)
      {
        const size_t i = size_t(id - kPackButton0);
        const fs::path root = map_packs::TitleRoot(ui.ctx.user_data_root);
        const auto st = map_packs::StateOf(root, i, false);
        if (st.status == map_packs::Status::kInstalled || st.status == map_packs::Status::kInstalledRepaired)
        {
          if (Box(ui.window, (W(map_packs::Packs()[i].name) + L": remove it from PDZ Restored? Your own copy "
                                                               L"isn't touched.").c_str(),
                          L"PDZ Restored Settings", MB_OKCANCEL | MB_ICONQUESTION) == IDOK)
          {
            map_packs::Remove(root, i);
          }
          RefreshPacks(ui, false);
        }
        else
        {
          AddPackFiles(ui);
        }
        return;
      }
      switch (id)
      {
      case kPackAddFiles:
        AddPackFiles(ui);
        break;
      case kPackCheck:
        RefreshPacks(ui, true);
        break;
      case kOpenSettings:
        ShellExecuteW(ui.window, L"open", L"notepad.exe", ui.ctx.settings_file.wstring().c_str(), nullptr, SW_SHOW);
        break;
      case kFovDefault:
        SendMessageW(GetDlgItem(ui.window, kFov), TBM_SETPOS, TRUE, kFovMinDegrees);
        SetWindowTextW(GetDlgItem(ui.window, kFovValue), FovText(kFovMinDegrees).c_str());
        break;
      case kVoiceVolDefault:
        SendMessageW(GetDlgItem(ui.window, kVoiceVol), TBM_SETPOS, TRUE, kVoiceDefaultDb);
        SetWindowTextW(GetDlgItem(ui.window, kVoiceVolValue), VoiceText(kVoiceDefaultDb).c_str());
        break;
      case kMusicVolDefault:
        SendMessageW(GetDlgItem(ui.window, kMusicVol), TBM_SETPOS, TRUE, 0);
        SetWindowTextW(GetDlgItem(ui.window, kMusicVolValue), VoiceText(0).c_str());
        break;
      case kBindChange1:
      case kBindChange2:
        StartCapture(ui, std::max(0, SelectedRow(ui)), id == kBindChange2 ? 1 : 0);
        break;
      case kBindClear:
      {
        const int row = SelectedRow(ui);
        if (row >= 0)
        {
          ui.binds[size_t(row)].clear();
          RefreshBinds(ui);
        }
        break;
      }
      case kBindReset:
        ResetBinds(ui);
        SetWindowTextW(GetDlgItem(ui.window, kSensitivity), L"2.00");
        SetSwitch(ui, kInvert, false);
        SetSwitch(ui, kZoomSteps, false); SetSwitch(ui, kVibration, true);
        SetSwitch(ui, kWheelZoom, true);
        SetSel(ui, kLockInputs, 2);
        SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_SETPOS, TRUE, LockPosOfCounts(400.0));
        break;
      case kLockNewLock:
        DialNewLock(ui);
        SetFocus(ui.dial.wnd);
        break;
      case kLockDifficulty:
        if (code == CBN_SELCHANGE)
        {
          ui.dial.hold = pdz::minigame::kPinHoldSeconds;
          ui.dial.radius = kDialRadius[std::clamp(Sel(ui, kLockDifficulty), 0, 2)];
          InvalidateRect(ui.dial.wnd, nullptr, FALSE);
        }
        break;
      case kOpenLogs:
      {
        std::error_code ec;
        fs::create_directories(ui.ctx.logs_dir, ec);
        ShellExecuteW(ui.window, L"open", ui.ctx.logs_dir.wstring().c_str(), nullptr, nullptr, SW_SHOW);
        break;
      }
      case kRebuild:
      {
        std::error_code ec;
        fs::remove(ui.ctx.cache_root / "native_shaders" / "generated.json", ec);
        Box(ui.window, L"The game's graphics are rebuilt from your game files next time you start. It takes a few "
                       L"seconds.",
                    L"PDZ Restored Settings", MB_OK | MB_ICONINFORMATION);
        break;
      }
      case kReset:
        ResetDefaults(ui);
        break;
      default:
        break;
      }
    }

    // ---- the key list's header and scroll bar ----

    // The key list's scroll position: top row, rows on a page, the row height.
    struct ListMetrics
    {
      int top = 0, page = 1, count = 0, row_h = 1, header_h = 0;
    };

    ListMetrics MetricsOf(HWND list)
    {
      ListMetrics m;
      m.top = int(SendMessageW(list, LVM_GETTOPINDEX, 0, 0));
      m.page = std::max(1, int(SendMessageW(list, LVM_GETCOUNTPERPAGE, 0, 0)));
      m.count = int(SendMessageW(list, LVM_GETITEMCOUNT, 0, 0));
      RECT r{};
      r.left = LVIR_BOUNDS;
      if (SendMessageW(list, LVM_GETITEMRECT, 0, reinterpret_cast<LPARAM>(&r)))
      {
        m.row_h = std::max<int>(1, r.bottom - r.top);
      }
      RECT hr{};
      GetWindowRect(reinterpret_cast<HWND>(SendMessageW(list, LVM_GETHEADER, 0, 0)), &hr);
      m.header_h = hr.bottom - hr.top;
      return m;
    }

    // The thumb's rectangle in the scroll bar (client coordinates), below the header strip.
    RECT ThumbRect(const RECT &rc, const ListMetrics &m)
    {
      const int track_top = m.header_h, track_h = std::max<int>(1, rc.bottom - m.header_h - 1);
      if (m.count <= m.page)
      {
        return RECT{rc.left + 2, track_top + 1, rc.right - 2, rc.bottom - 2};
      }
      const int thumb_h = std::max(track_h * m.page / m.count, track_h / 8);
      const int y = track_top + (track_h - thumb_h) * m.top / std::max(1, m.count - m.page);
      return RECT{rc.left + 3, y + 1, rc.right - 3, y + thumb_h - 1};
    }

    void ScrollListTo(HWND list, int top)
    {
      const ListMetrics m = MetricsOf(list);
      top = std::clamp(top, 0, std::max(0, m.count - m.page));
      if (top != m.top)
      {
        SendMessageW(list, LVM_SCROLL, 0, (top - m.top) * m.row_h);
      }
    }

    LRESULT CALLBACK ScrollProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
      Ui *ui = reinterpret_cast<Ui *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      static int drag_from_y = -1, drag_from_top = 0;
      if (!ui || !ui->list)
      {
        return DefWindowProcW(hwnd, msg, wp, lp);
      }
      switch (msg)
      {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
      {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const ListMetrics m = MetricsOf(ui->list);
        theme::FillRect(dc, rc, theme::kSideBar);
        theme::FillRect(dc, RECT{rc.left, m.header_h, rc.right, rc.bottom}, theme::kPanel);
        theme::FillRect(dc, RECT{rc.left, m.header_h - 1, rc.right, m.header_h}, theme::kBorder);
        theme::FillRect(dc, RECT{rc.right - 1, rc.top, rc.right, rc.bottom}, theme::kBorder);
        theme::FillRect(dc, RECT{rc.left, rc.top, rc.right, rc.top + 1}, theme::kBorder);
        theme::FillRect(dc, RECT{rc.left, rc.bottom - 1, rc.right, rc.bottom}, theme::kBorder);
        if (m.count > m.page)
        {
          const RECT t = ThumbRect(rc, m);
          theme::FillRound(dc, t, std::max(1, int(t.right - t.left) / 2),
                           drag_from_y >= 0 ? theme::kBlue : RGB(0x2E, 0x50, 0x96),
                           drag_from_y >= 0 ? theme::kBlue : RGB(0x2E, 0x50, 0x96));
        }
        ui->list_scroll_top = m.top;
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_LBUTTONDOWN:
      {
        RECT rc;
        GetClientRect(hwnd, &rc);
        const ListMetrics m = MetricsOf(ui->list);
        const RECT t = ThumbRect(rc, m);
        const int y = GET_Y_LPARAM(lp);
        if (y >= t.top && y < t.bottom)
        {
          drag_from_y = y;
          drag_from_top = m.top;
          SetCapture(hwnd);
        }
        else if (y >= m.header_h)
        {
          ScrollListTo(ui->list, m.top + (y < t.top ? -m.page : m.page)); // a page up / down
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      case WM_MOUSEMOVE:
        if (drag_from_y >= 0)
        {
          RECT rc;
          GetClientRect(hwnd, &rc);
          const ListMetrics m = MetricsOf(ui->list);
          const RECT t = ThumbRect(rc, m);
          const int track = std::max<int>(1, (rc.bottom - m.header_h) - (t.bottom - t.top));
          ScrollListTo(ui->list,
                       drag_from_top + (GET_Y_LPARAM(lp) - drag_from_y) * std::max(1, m.count - m.page) / track);
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
      case WM_LBUTTONUP:
      case WM_CAPTURECHANGED:
        if (drag_from_y >= 0)
        {
          drag_from_y = -1;
          if (msg == WM_LBUTTONUP)
          {
            ReleaseCapture();
          }
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
      case WM_MOUSEWHEEL:
        SendMessageW(ui->list, msg, wp, lp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      default:
        return DefWindowProcW(hwnd, msg, wp, lp);
      }
    }

    // The key list's header: the side bar's colour, the column names in silver in the display font, border lines.
    LRESULT CALLBACK ListProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data)
    {
      Ui *ui = reinterpret_cast<Ui *>(data);
      if (msg == WM_NOTIFY && ui)
      {
        NMHDR *nm = reinterpret_cast<NMHDR *>(lp);
        HWND header = reinterpret_cast<HWND>(SendMessageW(hwnd, LVM_GETHEADER, 0, 0));
        if (nm->hwndFrom == header && nm->code == NM_CUSTOMDRAW)
        {
          NMCUSTOMDRAW *cd = reinterpret_cast<NMCUSTOMDRAW *>(lp);
          if (cd->dwDrawStage == CDDS_PREPAINT)
          {
            RECT rc;
            GetClientRect(header, &rc);
            theme::FillRect(cd->hdc, rc, theme::kSideBar);
            theme::FillRect(cd->hdc, RECT{rc.left, rc.bottom - 1, rc.right, rc.bottom}, theme::kBorder);
            return CDRF_NOTIFYITEMDRAW;
          }
          if (cd->dwDrawStage == CDDS_ITEMPREPAINT)
          {
            RECT r = cd->rc;
            theme::FillRect(cd->hdc, r, theme::kSideBar);
            theme::FillRect(cd->hdc, RECT{r.left, r.bottom - 1, r.right, r.bottom}, theme::kBorder);
            theme::FillRect(cd->hdc, RECT{r.right - 1, r.top, r.right, r.bottom}, theme::kBorder);
            wchar_t text[64] = {};
            HDITEMW item{};
            item.mask = HDI_TEXT;
            item.pszText = text;
            item.cchTextMax = 64;
            SendMessageW(header, HDM_GETITEMW, cd->dwItemSpec, reinterpret_cast<LPARAM>(&item));
            std::wstring upper = text;
            CharUpperBuffW(upper.data(), DWORD(upper.size()));
            r.left += ui->px(8);
            theme::Text(cd->hdc, upper, r, ui->tf.display_small, theme::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE,
                        ui->px(1));
            return CDRF_SKIPDEFAULT;
          }
          return CDRF_DODEFAULT;
        }
      }
      if (msg == WM_NCDESTROY)
      {
        RemoveWindowSubclass(hwnd, ListProc, 1);
      }
      return DefSubclassProc(hwnd, msg, wp, lp);
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
      Ui *ui = g_ui;
      switch (msg)
      {
      case WM_COMMAND:
        if (ui)
        {
          OnCommand(*ui, LOWORD(wp), HIWORD(wp));
        }
        return 0;
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
      {
        PAINTSTRUCT ps;
        HDC target = BeginPaint(hwnd, &ps);
        if (ui)
        {
          RECT rc;
          GetClientRect(hwnd, &rc);
          HDC dc = CreateCompatibleDC(target);
          HBITMAP bmp = CreateCompatibleBitmap(target, rc.right, rc.bottom);
          HGDIOBJ old = SelectObject(dc, bmp);
          const int help_h = ui->px(ui->help_h[ui->tab] > 0 ? ui->help_h[ui->tab] : kHelpH);
          const int side = ui->px(kSideW), footer = rc.bottom - ui->px(kFooterH), help = footer - help_h;
          theme::FillRect(dc, rc, theme::kBackground);
          theme::FillRect(dc, RECT{0, 0, side, footer}, theme::kSideBar);
          theme::FillRect(dc, RECT{side - 1, 0, side, footer}, theme::kBorder);
          theme::DrawTitle(dc, RECT{ui->px(22), ui->px(24), side, ui->px(56)}, ui->tf.title_side, ui->dpi, 1);
          theme::Text(dc, W(std::string("Version ") + PDZ_RESTORED_VERSION), RECT{ui->px(22), ui->px(54), side,
                      ui->px(74)}, ui->tf.note, theme::kTextDim, DT_LEFT | DT_SINGLELINE);
          if (!ui->update_version.empty())
          {
            // (under the ninth tab)
            theme::Text(dc, W("Version " + ui->update_version + " is available"),
                        RECT{ui->px(14), ui->px(530), side - ui->px(8), ui->px(564)}, ui->tf.note, theme::kCyan,
                        DT_LEFT | DT_WORDBREAK);
          }
          const wchar_t *headings[kTabCount] = {L"DISPLAY",   L"GRAPHICS", L"PATH TRACING", L"FRAME RATE", L"GAMEPLAY", L"MUSIC",
                                                L"MAP PACKS", L"CONTROLS", L"LOCKTOPUS",  L"ADVANCED"};
          theme::Text(dc, headings[ui->tab], RECT{side + ui->px(32), ui->px(22), rc.right, ui->px(60)}, ui->tf.display,
                      theme::kText, DT_LEFT | DT_SINGLELINE, ui->px(2));
          theme::FillRect(dc, RECT{side, help, rc.right, footer}, theme::kSideBar);
          theme::FillRect(dc, RECT{side, help, rc.right, help + 1}, theme::kBorder);
          theme::DrawInfoIcon(dc, side + ui->px(32), help + (help_h - ui->px(18)) / 2, ui->px(18),
                              theme::kCyan);
          theme::FillRect(dc, RECT{0, footer, rc.right, rc.bottom}, theme::kSideBar);
          theme::FillRect(dc, RECT{0, footer, rc.right, footer + 1}, theme::kBorder);
          BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
          SelectObject(dc, old);
          DeleteObject(bmp);
          DeleteDC(dc);
        }
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_DRAWITEM:
        if (ui)
        {
          const DRAWITEMSTRUCT *di = reinterpret_cast<const DRAWITEMSTRUCT *>(lp);
          const int id = int(di->CtlID);
          HWND b = di->hwndItem;
          if (di->CtlType == ODT_STATIC && id == kHelp)
          {
            // The help strip's text: up to two lines (six on the Graphics and Gameplay tabs' taller strip; longer
            // text is cut at the last), centred on the info icon.
            wchar_t help_text[1024] = {};
            GetWindowTextW(b, help_text, 1024);
            theme::FillRect(di->hDC, di->rcItem, theme::kSideBar);
            RECT need = di->rcItem;
            HGDIOBJ of = SelectObject(di->hDC, ui->tf.note);
            DrawTextW(di->hDC, help_text, -1, &need, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
            SelectObject(di->hDC, of);
            RECT t = di->rcItem;
            const int h = std::min<int>(need.bottom - need.top, t.bottom - t.top);
            t.top += ((t.bottom - t.top) - h) / 2;
            t.bottom = t.top + h;
            theme::Text(di->hDC, help_text, t, ui->tf.note, RGB(0xC9, 0xD3, 0xE6),
                        DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
            return TRUE;
          }
          wchar_t text[256] = {};
          GetWindowTextW(b, text, 256);
          const bool hot = theme::IsHot(b), pressed = (di->itemState & ODS_SELECTED) != 0,
                     focus = (di->itemState & ODS_FOCUS) != 0, disabled = !IsWindowEnabled(b);
          // What is behind the button: the side bar / footer, or the page.
          RECT wr;
          GetWindowRect(b, &wr);
          MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT *>(&wr), 2);
          RECT client;
          GetClientRect(hwnd, &client);
          const bool on_bar = wr.left < ui->px(kSideW) || wr.top >= client.bottom - ui->px(kFooterH);
          theme::FillRect(di->hDC, di->rcItem, on_bar ? theme::kSideBar : theme::kBackground);
          if (id >= kTabButton0 && id < kTabButton0 + kTabCount)
          {
            theme::DrawButton(di->hDC, di->rcItem, theme::ButtonStyle::kTab, text, ui->tf, ui->dpi,
                              id - kTabButton0 == ui->tab, hot, pressed, focus, false);
          }
          else if (auto seg = ui->seg_group.find(id); seg != ui->seg_group.end())
          {
            const Ui::Segmented &g = ui->segs[seg->second];
            const int i = int(std::find(g.parts.begin(), g.parts.end(), b) - g.parts.begin());
            theme::DrawSegment(di->hDC, di->rcItem, text, ui->tf, ui->dpi, i == g.sel, hot, focus, disabled, i == 0,
                               i == int(g.parts.size()) - 1);
          }
          else if (auto d = ui->drops.find(id); d != ui->drops.end())
          {
            // Panel, border (cyan with the focus), the choice in silver, a cyan chevron.
            const RECT r = di->rcItem;
            theme::FillRound(di->hDC, r, ui->px(6), hot ? theme::kPanelHot : theme::kPanel,
                             focus ? theme::kCyan : theme::kBorder);
            RECT t = r;
            t.left += ui->px(12);
            t.right -= ui->px(36);
            const std::wstring shown =
                d->second.items.empty() ? std::wstring() : d->second.items[size_t(d->second.sel)];
            theme::Text(di->hDC, shown, t, ui->tf.body, theme::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            const int cx = r.right - ui->px(20), cy = (r.top + r.bottom) / 2, k = ui->px(5);
            HPEN pen = CreatePen(PS_SOLID, std::max(1, ui->px(2)), theme::kCyan);
            HGDIOBJ old = SelectObject(di->hDC, pen);
            MoveToEx(di->hDC, cx - k, cy - k / 2, nullptr);
            LineTo(di->hDC, cx, cy + k / 2);
            LineTo(di->hDC, cx + k + 1, cy - k / 2 - 1);
            SelectObject(di->hDC, old);
            DeleteObject(pen);
          }
          else if (auto t = ui->toggles.find(id); t != ui->toggles.end())
          {
            RECT r = di->rcItem;
            theme::FillRect(di->hDC, r, on_bar ? theme::kSideBar : theme::kBackground);
            if (disabled)
            {
              // (Tue 22 Dec) a switch that cannot be used here (Path tracing on a card that cannot run it): greyed out
              theme::DrawButton(di->hDC, r, theme::ButtonStyle::kPanel, text, ui->tf, ui->dpi, false, false, false, false, true);
            }
            else
            {
              theme::DrawToggle(di->hDC, r, text, ui->tf, ui->dpi, t->second, hot, focus);
            }
          }
          else
          {
            const std::wstring label = text;
            const theme::ButtonStyle style =
                id == kPlay                                    ? theme::ButtonStyle::kPrimary
                : id == kSafe                                  ? theme::ButtonStyle::kSecondary
                : id == kReset || id == kBindReset || label == L"Remove" ? theme::ButtonStyle::kDanger
                : label == L"Add..."                           ? theme::ButtonStyle::kAccent
                                                               : theme::ButtonStyle::kPanel;
            theme::DrawButton(di->hDC, di->rcItem, style, label, ui->tf, ui->dpi, false, hot, pressed, focus, disabled);
          }
          return TRUE;
        }
        break;
      case WM_CTLCOLOREDIT:
      case WM_CTLCOLORLISTBOX:
      {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, theme::kText);
        SetBkColor(dc, theme::kPanel);
        return reinterpret_cast<LRESULT>(theme::Brush(theme::kPanel));
      }
      case WM_NOTIFY:
      {
        const NMHDR *nm = reinterpret_cast<NMHDR *>(lp);
        if (ui && nm->code == NM_CUSTOMDRAW && (nm->idFrom == kFov || nm->idFrom == kVoiceVol || nm->idFrom == kMusicVol || nm->idFrom == kLockSens))
        {
          // The field of view and guard voices sliders in the theme: a panel channel, a blue thumb with a cyan edge, no ticks.
          NMCUSTOMDRAW *cd = reinterpret_cast<NMCUSTOMDRAW *>(lp);
          if (cd->dwDrawStage == CDDS_PREPAINT)
          {
            return CDRF_NOTIFYITEMDRAW;
          }
          if (cd->dwDrawStage == CDDS_ITEMPREPAINT)
          {
            if (cd->dwItemSpec == TBCD_CHANNEL)
            {
              RECT r = cd->rc;
              InflateRect(&r, 0, ui->px(2));
              theme::FillRound(cd->hdc, r, ui->px(3), theme::kPanel, theme::kBorder);
            }
            else if (cd->dwItemSpec == TBCD_THUMB)
            {
              theme::FillRound(cd->hdc, cd->rc, ui->px(3), theme::kBlue, theme::kCyan);
            }
            return CDRF_SKIPDEFAULT;
          }
          return CDRF_DODEFAULT;
        }
        if (ui && nm->code == NM_CUSTOMDRAW && nm->idFrom == kBindList)
        {
          // The key list's rows: the selected row in blue, the row waiting for a key lighter.
          NMLVCUSTOMDRAW *cd = reinterpret_cast<NMLVCUSTOMDRAW *>(lp);
          if (cd->nmcd.dwDrawStage == CDDS_PREPAINT)
          {
            return CDRF_NOTIFYITEMDRAW;
          }
          if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
          {
            const int row = int(cd->nmcd.dwItemSpec);
            const bool selected = row == SelectedRow(*ui);
            cd->nmcd.uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS);
            cd->clrText = selected || row == ui->cap_row ? RGB(255, 255, 255) : theme::kText;
            cd->clrTextBk = row == ui->cap_row ? theme::kPanelHot
                            : selected         ? theme::kBlue
                            : row % 2          ? kPanelAlt
                                               : theme::kPanel;
            return CDRF_NEWFONT | CDRF_NOTIFYPOSTPAINT;
          }
          if (cd->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT)
          {
            // The grid: a line under the row and between the columns, in the border colour.
            RECT r{};
            r.left = LVIR_BOUNDS;
            SendMessageW(ui->list, LVM_GETITEMRECT, cd->nmcd.dwItemSpec, reinterpret_cast<LPARAM>(&r));
            HPEN pen = CreatePen(PS_SOLID, 1, theme::kBorder);
            HGDIOBJ old = SelectObject(cd->nmcd.hdc, pen);
            MoveToEx(cd->nmcd.hdc, r.left, r.bottom - 1, nullptr);
            LineTo(cd->nmcd.hdc, r.right, r.bottom - 1);
            int x = r.left;
            for (int c = 0; c < 2; ++c)
            {
              x += int(SendMessageW(ui->list, LVM_GETCOLUMNWIDTH, WPARAM(c), 0));
              MoveToEx(cd->nmcd.hdc, x - 1, r.top, nullptr);
              LineTo(cd->nmcd.hdc, x - 1, r.bottom);
            }
            SelectObject(cd->nmcd.hdc, old);
            DeleteObject(pen);
            return CDRF_DODEFAULT;
          }
          return CDRF_DODEFAULT;
        }
        if (ui && nm->idFrom == kBindList && nm->code == NM_CLICK && ui->cap_row < 0)
        {
          // A click on the Key 2 column changes the second binding; anywhere else on the row, the first.
          const NMITEMACTIVATE *ia = reinterpret_cast<const NMITEMACTIVATE *>(lp);
          LVHITTESTINFO hit{};
          hit.pt = ia->ptAction;
          SendMessageW(ui->list, LVM_SUBITEMHITTEST, 0, reinterpret_cast<LPARAM>(&hit));
          if (hit.iItem >= 0)
          {
            StartCapture(*ui, hit.iItem, hit.iSubItem == 2 ? 1 : 0, true);
          }
        }
        return 0;
      }
      case WM_INPUT:
        if (ui && ui->cap_row < 0 && ui->dial.captured)
        {
          RAWINPUT raw{};
          UINT size = sizeof(raw);
          if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) !=
                  UINT(-1) &&
              raw.header.dwType == RIM_TYPEMOUSE && (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0)
          {
            ui->dial.mdx += raw.data.mouse.lLastX;
            ui->dial.mdy += raw.data.mouse.lLastY;
          }
        }
        if (ui && ui->cap_row >= 0)
        {
          RAWINPUT raw{};
          UINT size = sizeof(raw);
          if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) !=
                  UINT(-1) &&
              raw.header.dwType == RIM_TYPEMOUSE)
          {
            RawButtons(*ui, raw.data.mouse.ulRawButtons);
          }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
      case WM_ACTIVATE:
        if (ui && LOWORD(wp) == WA_INACTIVE && ui->cap_row >= 0 && !ui->testing)
        {
          EndCapture(*ui);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
      case WM_CAPTURECHANGED:
        if (ui && ui->cap_row >= 0 && reinterpret_cast<HWND>(lp) != hwnd && !ui->testing)
        {
          EndCapture(*ui);
        }
        return 0;
      case WM_TIMER:
        if (ui && ui->update_version.empty())
        {
          // The update check (a background thread): a newer release shows the notice and the button.
          const update_check::Result r = update_check::Get();
          if (r.state == update_check::State::kNewer)
          {
            ui->update_version = r.version;
            ui->update_page = r.page;
            ShowWindow(GetDlgItem(hwnd, kUpdateOpen), SW_SHOW);
            InvalidateRect(hwnd, nullptr, FALSE);
          }
        }
        if (ui)
        {
          // A controller: up / down move the focus, A presses, LB / RB change tabs, left / right change a choice.
          const UINT vk = theme::PollController(hwnd);
          if (vk && theme::TestPadActive())
          {
            // TESTING TOOL (pdz_settings_test_pad): the state each press meets (so the next line shows what it did).
            const std::string spec = REXCVAR_GET(pdz_settings_test_pad);
            const int focus_id = GetDlgCtrlID(GetFocus());
            const auto group = ui->seg_group.find(focus_id);
            const auto preset = ui->segs.find(kPlayPreset);
            wchar_t text[64] = {};
            GetWindowTextW(GetFocus(), text, 64);
            std::string label;
            for (const wchar_t *p = text; *p; ++p)
            {
              label += *p < 128 ? char(*p) : '?';
            }
            std::ofstream(spec.substr(0, spec.find('|')), std::ios::app)
                << "press " << (vk == VK_PRIOR ? "LB" : vk == VK_NEXT ? "RB" : vk == VK_UP ? "UP" : vk == VK_DOWN ? "DOWN"
                                : vk == VK_LEFT ? "LEFT" : vk == VK_RIGHT ? "RIGHT" : vk == VK_RETURN ? "A"
                                : vk == VK_ESCAPE ? "B" : "END")
                << " meets: tab " << ui->tab << ", focus on control " << focus_id << " '" << label << "'"
                << (group != ui->seg_group.end() ? (group->second == kPlayPreset ? " (the Gameplay choice row)" : " (a choice row)") : "")
                << ", Gameplay choice selected: " << (preset != ui->segs.end() ? preset->second.sel : -1) << "\n";
          }
          if (vk == VK_PRIOR || vk == VK_NEXT)
          {
            OnCommand(*ui, kTabButton0 + (ui->tab + (vk == VK_NEXT ? 1 : kTabCount - 1)) % kTabCount, BN_CLICKED);
          }
          else if (vk == VK_LEFT || vk == VK_RIGHT)
          {
            const int focus_id = GetDlgCtrlID(GetFocus());
            if (auto seg = ui->seg_group.find(focus_id); seg != ui->seg_group.end())
            {
              const Ui::Segmented &g = ui->segs[seg->second];
              // Fri 20 Nov (round 16, item 13): the Gameplay preset changes every gameplay row at once, so on a
              // controller left / right only move the focus along it and A picks: one stray D-pad or stick push
              // after LB / RB used to pick Original (every row off) by itself. Every other choice changes at once.
              const bool preset = seg->second == kPlayPreset;
              const int from = preset ? std::clamp(focus_id - (2000 + seg->second * 8), 0, int(g.parts.size()) - 1)
                                      : g.sel;
              const int next = std::clamp(from + (vk == VK_RIGHT ? 1 : -1), 0, int(g.parts.size()) - 1);
              SetFocus(g.parts[size_t(next)]);
              if (!preset)
              {
                SendMessageW(g.parts[size_t(next)], BM_CLICK, 0, 0);
              }
            }
          }
          else if (vk == VK_ESCAPE && ui->cap_row >= 0)
          {
            EndCapture(*ui);
          }
        }
        if (ui && ui->list && ui->list_scroll && IsWindowVisible(ui->list_scroll) &&
            int(SendMessageW(ui->list, LVM_GETTOPINDEX, 0, 0)) != ui->list_scroll_top)
        {
          InvalidateRect(ui->list_scroll, nullptr, FALSE);
        }
        if (ui && ui->cap_row < 0)
        {
          // The help line: the control under the mouse, else the one with the keyboard focus.
          POINT pt;
          GetCursorPos(&pt);
          HWND under = WindowFromPoint(pt);
          auto it = ui->help_of.find(under);
          if (it == ui->help_of.end() && under == ui->window)
          {
            // (Tue 29 Dec) a greyed-out control is not found by WindowFromPoint: its help line (with the reason) shows all the same
            POINT c = pt;
            ScreenToClient(ui->window, &c);
            HWND child = ChildWindowFromPointEx(ui->window, c, CWP_SKIPINVISIBLE);
            if (child && child != ui->window && !IsWindowEnabled(child))
            {
              under = child;
              it = ui->help_of.find(under);
            }
          }
          if (it == ui->help_of.end() || !IsWindowVisible(under))
          {
            it = ui->help_of.find(GetFocus());
          }
          static HWND shown = nullptr;
          static int shown_row = -1;
          HWND key = it != ui->help_of.end() ? it->first : nullptr;
          // The key list: the row under the mouse, else the selected one.
          int row = -1;
          if (key && key == ui->list)
          {
            LVHITTESTINFO hit{};
            hit.pt = pt;
            ScreenToClient(ui->list, &hit.pt);
            row = under == ui->list ? int(SendMessageW(ui->list, LVM_HITTEST, 0, reinterpret_cast<LPARAM>(&hit))) : -1;
            row = row >= 0 ? row : SelectedRow(*ui);
          }
          if (key != shown || row != shown_row)
          {
            shown = key;
            shown_row = row;
            const std::wstring text =
                row >= 0 && row < kBindRowCount
                    ? std::wstring(kBindRows[row].help) + L" Click Key 1 or Key 2 (or press Enter) to change it."
                    : std::wstring(key ? it->second : ui->tab_help[ui->tab]);
            SetHelp(*ui, text);
          }
        }
        return 0;
      case WM_HSCROLL:
        if (ui && reinterpret_cast<HWND>(lp) == GetDlgItem(hwnd, kFov))
        {
          const int pos = int(SendMessageW(reinterpret_cast<HWND>(lp), TBM_GETPOS, 0, 0));
          SetWindowTextW(GetDlgItem(hwnd, kFovValue), FovText(pos).c_str());
        }
        if (ui && reinterpret_cast<HWND>(lp) == GetDlgItem(hwnd, kVoiceVol))
        {
          const int pos = int(SendMessageW(reinterpret_cast<HWND>(lp), TBM_GETPOS, 0, 0));
          SetWindowTextW(GetDlgItem(hwnd, kVoiceVolValue), VoiceText(pos).c_str());
        }
        if (ui && reinterpret_cast<HWND>(lp) == GetDlgItem(hwnd, kMusicVol))
        {
          const int pos = int(SendMessageW(reinterpret_cast<HWND>(lp), TBM_GETPOS, 0, 0));
          SetWindowTextW(GetDlgItem(hwnd, kMusicVolValue), VoiceText(pos).c_str());
        }
        return 0;
      case WM_CTLCOLORBTN:
      {
        // Mon 23 Nov: an owner-drawn button is erased with this brush before its WM_DRAWITEM. The default is the
        // system's pale button face, which showed as a blank rectangle for a moment; ours is what lies behind it.
        RECT wr;
        GetWindowRect(reinterpret_cast<HWND>(lp), &wr);
        MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT *>(&wr), 2);
        RECT client;
        GetClientRect(hwnd, &client);
        const bool on_bar = ui && (wr.left < ui->px(kSideW) || wr.top >= client.bottom - ui->px(kFooterH));
        return reinterpret_cast<LRESULT>(theme::Brush(on_bar ? theme::kSideBar : theme::kBackground));
      }
      case WM_CTLCOLORSTATIC:
      {
        // Labels on the page; the help line on its strip; notes in the dimmer or the info colour.
        HDC dc = reinterpret_cast<HDC>(wp);
        const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lp));
        const bool strip = id == kHelp;
        COLORREF text = theme::kText;
        if (id >= kPackStatus0 && id < kPackStatus0 + 10)
        {
          // A pack's status: installed in the info colour, not installed dimmer, didn't verify as a warning.
          wchar_t status[16] = {};
          GetWindowTextW(reinterpret_cast<HWND>(lp), status, 16);
          text = wcsncmp(status, L"Installed", 9) == 0 || wcsncmp(status, L"Included", 8) == 0 ? theme::kCyan
                 : wcsncmp(status, L"Didn't", 6) == 0  ? theme::kOrange
                                                       : theme::kTextDim;
        }
        else if (id == kCampaignNote || id == kMusicCount)
        {
          text = theme::kCyan;
        }
        else if (id == kMultiplayerNote || id == kSplitCapNote || (id >= kPackMaps0 && id < kPackMaps0 + 10) ||
                 id == kWindowedNote || id == kPlayNote || id == kMusicNote)
        {
          text = theme::kTextDim;
        }
        else if (id == kBindWarning)
        {
          text = theme::kOrange; // the Controls tab's warning (Start without a menu key)
        }
        else if (strip)
        {
          text = RGB(0xC9, 0xD3, 0xE6);
        }
        SetTextColor(dc, text);
        SetBkColor(dc, strip ? theme::kSideBar : theme::kBackground);
        SetBkMode(dc, OPAQUE);
        return reinterpret_cast<LRESULT>(theme::Brush(strip ? theme::kSideBar : theme::kBackground));
      }
      case WM_CLOSE:
        // The close box (or Alt+F4): the settings are saved as with Play, and the game doesn't start (kQuit).
        if (ui && ui->save_on_close && !ui->done)
        {
          Save(*ui);
          Note("pdz_settings: the settings window was closed without playing: settings saved, the game doesn't start");
        }
        DestroyWindow(hwnd);
        return 0;
      case WM_DESTROY:
        if (ui)
        {
          ui->done = true;
        }
        PostQuitMessage(0);
        return 0;
      default:
        return DefWindowProcW(hwnd, msg, wp, lp);
      }
    }

    // The capture test's layout check (every DPI it runs at): text that doesn't fit its control, controls that run into
    // the help strip, off the window or into each other, help lines longer than the strip's two lines. One line per
    // problem, then a count ("layout check: 0 problems" = nothing clipped or overlapping).
    void CheckLayout(Ui &ui)
    {
      int problems = 0;
      auto narrow = [](const std::wstring &w)
      {
        std::string out;
        for (wchar_t c : w)
        {
          out += c < 128 ? char(c) : '?';
        }
        return out.size() > 70 ? out.substr(0, 70) + "..." : out;
      };
      HDC dc = GetDC(ui.window);
      auto text_height = [&](const std::wstring &text, HFONT font, int width, UINT extra)
      {
        RECT r{0, 0, width, 0};
        HGDIOBJ of = SelectObject(dc, font);
        DrawTextW(dc, text.c_str(), -1, &r, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | extra);
        SelectObject(dc, of);
        return int(r.bottom);
      };
      auto text_width = [&](const std::wstring &text, HFONT font)
      {
        RECT r{0, 0, 0, 0};
        HGDIOBJ of = SelectObject(dc, font);
        DrawTextW(dc, text.c_str(), -1, &r, DT_LEFT | DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
        SelectObject(dc, of);
        return int(r.right);
      };
      RECT client;
      GetClientRect(ui.window, &client);
      const int strip_top = client.bottom - ui.px(kFooterH) - ui.px(kHelpH);
      auto rect_of = [&](HWND c)
      {
        RECT r;
        GetWindowRect(c, &r);
        MapWindowPoints(nullptr, ui.window, reinterpret_cast<POINT *>(&r), 2);
        return r;
      };
      const int normal_strip_top = strip_top;
      for (int t = 0; t < kTabCount; ++t)
      {
        // This tab's help strip (taller on the Graphics and Gameplay tabs).
        const int strip_top = ui.help_h[t] > 0 ? client.bottom - ui.px(kFooterH) - ui.px(ui.help_h[t]) : normal_strip_top;
        std::vector<std::pair<HWND, RECT>> rects;
        for (HWND c : ui.page[t])
        {
          if (c == ui.list_scroll)
          {
            continue;
          }
          const RECT r = rect_of(c);
          wchar_t cls[32] = {}, text[512] = {};
          GetClassNameW(c, cls, 32);
          GetWindowTextW(c, text, 512);
          const int w = r.right - r.left, h = r.bottom - r.top;
          if (r.bottom > strip_top)
          {
            Note(fmt::format("pdz_settings: layout check: tab {} '{}' runs into the help strip ({} px)", t,
                             narrow(text), r.bottom - strip_top));
            ++problems;
          }
          if (r.right > client.right - ui.px(8))
          {
            Note(fmt::format("pdz_settings: layout check: tab {} '{}' runs off the right edge", t, narrow(text)));
            ++problems;
          }
          const HFONT font = reinterpret_cast<HFONT>(SendMessageW(c, WM_GETFONT, 0, 0));
          if (_wcsicmp(cls, L"Static") == 0 && text[0])
          {
            const int need = text_height(text, font ? font : ui.font, w,
                                         (GetWindowLongW(c, GWL_STYLE) & SS_NOPREFIX) ? DT_NOPREFIX : 0);
            if (need > h)
            {
              Note(fmt::format("pdz_settings: layout check: tab {} text '{}' needs {} px, has {}", t, narrow(text), need,
                               h));
              ++problems;
            }
          }
          if (_wcsicmp(cls, L"Button") == 0 && text[0])
          {
            const bool toggle = ui.toggles.count(GetDlgCtrlID(c)) != 0;
            const int room = toggle ? w - ui.px(2 + 40 + 12) : w - ui.px(16);
            const int need = text_width(text, toggle ? ui.tf.body : ui.tf.body_bold);
            if (need > room)
            {
              Note(fmt::format("pdz_settings: layout check: tab {} button '{}' needs {} px, has {}", t, narrow(text),
                               need, room));
              ++problems;
            }
          }
          rects.push_back({c, r});
        }
        for (size_t i = 0; i < rects.size(); ++i)
        {
          for (size_t j = i + 1; j < rects.size(); ++j)
          {
            RECT a = rects[i].second, b = rects[j].second, x{};
            InflateRect(&a, -ui.px(2), -ui.px(2));
            InflateRect(&b, -ui.px(2), -ui.px(2));
            if (IntersectRect(&x, &a, &b))
            {
              wchar_t ta[128] = {}, tb[128] = {};
              GetWindowTextW(rects[i].first, ta, 128);
              GetWindowTextW(rects[j].first, tb, 128);
              Note(fmt::format("pdz_settings: layout check: tab {} '{}' overlaps '{}' (ids {} / {})", t, narrow(ta),
                               narrow(tb), GetDlgCtrlID(rects[i].first), GetDlgCtrlID(rects[j].first)));
              ++problems;
            }
          }
        }
      }
      // The Campaign note for every screen it can describe (this PC shows one of them; FitCampaignNote sizes it and
      // moves the rows under it): the tab's last row still above the help strip with the tallest note.
      {
        HWND c = GetDlgItem(ui.window, kCampaignNote);
        const RECT r = rect_of(c);
        const HFONT font = reinterpret_cast<HFONT>(SendMessageW(c, WM_GETFONT, 0, 0));
        int lowest = r.bottom;
        for (const auto &below : ui.rate_below)
        {
          lowest = std::max(lowest, int(rect_of(below.first).bottom));
        }
        for (DWORD hz : {60u, 120u, 144u, 165u, 240u})
        {
          const int need = text_height(CampaignNote(hz), font ? font : ui.font, r.right - r.left, 0) + ui.px(2);
          const int bottom = lowest + need - (r.bottom - r.top);
          if (bottom > strip_top)
          {
            Note(fmt::format("pdz_settings: layout check: with the Campaign note for {} Hz ({} px) the Frame rate "
                             "tab runs into the help strip ({} px)",
                             hz, need, bottom - strip_top));
            ++problems;
          }
        }
      }
      // The footer's controls inside the window.
      for (int id : {kDontShow, kSafe, kPlay})
      {
        HWND c = GetDlgItem(ui.window, id);
        wchar_t text[256] = {};
        GetWindowTextW(c, text, 256);
        const RECT r = rect_of(c);
        const bool toggle = ui.toggles.count(id) != 0;
        const int room = toggle ? (r.right - r.left) - ui.px(2 + 40 + 12) : (r.right - r.left) - ui.px(16);
        const int need = text_width(text, toggle ? ui.tf.body : ui.tf.button);
        if (r.left < 0 || r.right > client.right || need > room)
        {
          Note(fmt::format("pdz_settings: layout check: footer '{}' doesn't fit ({} px of text, {} of room, left {})",
                           narrow(text), need, room, r.left));
          ++problems;
        }
      }
      // Help lines: two at most on the strip; on the Graphics and Gameplay tabs' taller strip, as many as it holds.
      RECT hr;
      GetClientRect(ui.help, &hr);
      const int line = text_height(L"Ag", ui.tf.note, hr.right, DT_NOPREFIX);
      const int tall_lines = std::max(2, ui.px(kHelpTallH - 8) / std::max(1, line));
      std::map<std::wstring, int> helps; // text -> the lines its strip holds
      auto add_help = [&](const std::wstring &text, int lines)
      {
        auto it = helps.find(text);
        if (it == helps.end())
        {
          helps[text] = lines;
        }
        else
        {
          it->second = std::min(it->second, lines);
        }
      };
      for (const auto &kv : ui.help_of)
      {
        int lines = 2;
        for (int t = 0; t < kTabCount; ++t)
        {
          if (ui.help_h[t] > kHelpH && std::find(ui.page[t].begin(), ui.page[t].end(), kv.first) != ui.page[t].end())
          {
            lines = tall_lines;
          }
        }
        add_help(kv.second, lines);
      }
      for (int t = 0; t < kTabCount; ++t)
      {
        add_help(ui.tab_help[t], ui.help_h[t] > kHelpH ? tall_lines : 2);
      }
      for (int r = 0; r < kBindRowCount; ++r)
      {
        add_help(std::wstring(kBindRows[r].help) + L" Click Key 1 or Key 2 (or press Enter) to change it.", 2);
      }
      for (const wchar_t *v : kVsyncHelp)
      {
        add_help(v, 2);
      }
      for (const wchar_t *v : kVisualPresetHelp)
      {
        add_help(v, tall_lines);
      }
      add_help(kWaiting, 2);
      for (const auto &[h, lines] : helps)
      {
        const int need = text_height(h, ui.tf.note, hr.right, DT_NOPREFIX);
        if (need > lines * line)
        {
          Note(fmt::format("pdz_settings: layout check: help line '{}' is {} lines ({} at most)", narrow(h),
                           (need + line - 1) / line, lines));
          ++problems;
        }
      }
      ReleaseDC(ui.window, dc);
      Note(fmt::format("pdz_settings: layout check at {} dpi: {} help lines, {} problem(s)", ui.dpi, helps.size(),
                       problems));
    }

    // The common controls' current look for this window only (a comctl32 v6 manifest in the exe's resources, id 3,
    // activated around the window: the rest of the process keeps its own).
    struct VisualStyles
    {
      HANDLE ctx = INVALID_HANDLE_VALUE;
      ULONG_PTR cookie = 0;
      VisualStyles()
      {
        ACTCTXW a{};
        a.cbSize = sizeof(a);
        a.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID | ACTCTX_FLAG_HMODULE_VALID;
        a.hModule = GetModuleHandleW(nullptr);
        a.lpResourceName = MAKEINTRESOURCEW(3);
        ctx = CreateActCtxW(&a);
        if (ctx != INVALID_HANDLE_VALUE)
        {
          ActivateActCtx(ctx, &cookie);
        }
      }
      ~VisualStyles()
      {
        if (ctx != INVALID_HANDLE_VALUE)
        {
          DeactivateActCtx(0, cookie);
          ReleaseActCtx(ctx);
        }
      }
    };

    // Wed 18 Nov night: after Play the settings window is gone before the game window exists, so Windows hands the
    // foreground to whatever lies behind and the game window then opens BEHIND it (focus-stealing prevention). While
    // this process still has the foreground it allows itself to set it again, and a helper thread brings the game's
    // own window to the front once, as soon as it shows (30 s at most; nothing after that).
    void GameWindowToFront()
    {
      AllowSetForegroundWindow(GetCurrentProcessId());
      std::thread([] {
        struct Find
        {
          HWND window = nullptr;
        };
        for (int i = 0; i < 300; ++i)
        {
          Sleep(100);
          Find f;
          EnumWindows(
              [](HWND w, LPARAM p) -> BOOL {
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                RECT r{};
                // Sun 22 Nov: only the game's own (SDL) window; after a new build the renderer's progress window
                // came first and was brought to the front instead.
                wchar_t cls[64] = {};
                if (pid == GetCurrentProcessId() && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == nullptr &&
                    GetClassNameW(w, cls, 64) > 0 && std::wstring(cls) == L"SDL_app" &&
                    GetWindowTextLengthW(w) > 0 && GetWindowRect(w, &r) && r.right - r.left >= 320 && r.bottom - r.top >= 200)
                {
                  reinterpret_cast<Find *>(p)->window = w;
                  return FALSE;
                }
                return TRUE;
              },
              reinterpret_cast<LPARAM>(&f));
          if (!f.window)
          {
            continue;
          }
          const HWND front = GetForegroundWindow();
          bool ok = front == f.window;
          if (!ok)
          {
            ok = SetForegroundWindow(f.window) != FALSE;
          }
          if (!ok && front)
          {
            // (The right has lapsed: join the foreground window's input queue for the one call, as Windows allows.)
            const DWORD theirs = GetWindowThreadProcessId(front, nullptr), mine = GetCurrentThreadId();
            if (theirs && theirs != mine && AttachThreadInput(mine, theirs, TRUE))
            {
              BringWindowToTop(f.window);
              ok = SetForegroundWindow(f.window) != FALSE;
              AttachThreadInput(mine, theirs, FALSE);
            }
          }
          REXLOG_INFO("pdz_settings: the game window is brought to the front after the settings window ({}, {:.1f} s after "
                      "Play)",
                      ok ? "done" : "Windows refused: it may open behind another window", 0.1 * (i + 1));
          return;
        }
      }).detach();
    }

    Choice Run(const Context &ctx, bool packs_tab)
    {
      VisualStyles styles;
      INITCOMMONCONTROLSEX icc{sizeof(icc),
                               ICC_TAB_CLASSES | ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES};
      InitCommonControlsEx(&icc);
      Ui ui;
      ui.ctx = ctx;
      g_ui = &ui;
      HDC screen = GetDC(nullptr);
      ui.dpi = GetDeviceCaps(screen, LOGPIXELSY);
      {
        // (Fri 4 Dec) A small screen at a large scaling: the window is laid out smaller so it fits.
        RECT work{};
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) && work.bottom - work.top > 400)
        {
          ui.dpi = std::min(ui.dpi, MulDiv(work.bottom - work.top, 96, kWindowH + 40));
        }
      }
      if (REXCVAR_GET(pdz_settings_test_dpi) > 0)
      {
        ui.dpi = REXCVAR_GET(pdz_settings_test_dpi); // test aid: lay the window out as at another scaling
      }
      ReleaseDC(nullptr, screen);
      ui.tf = theme::MakeFonts(ui.dpi);
      ui.font = ui.tf.body;
      ui.bold = ui.tf.body_bold;

      WNDCLASSEXW wc{sizeof(wc)};
      wc.lpfnWndProc = WndProc;
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
      // The class gets a brush of its own, never the cached theme::Brush: UnregisterClassW (below) deletes a class's
      // background brush, and with the cached one deleted every later kBackground fill failed, so the shader
      // progress window and message boxes after the settings window were left white (2026-11-06).
      wc.hbrBackground = CreateSolidBrush(theme::kBackground);
      wc.lpszClassName = L"PDZRestoredSettings";
      wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
      if (!RegisterClassExW(&wc))
      {
        DeleteObject(wc.hbrBackground); // already registered: that registration's brush stays in use
      }
      const int width = ui.px(kWindowW), height = ui.px(kWindowH);
      RECT r{0, 0, width, height};
      AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, FALSE);
      const std::wstring window_title = W(std::string("PDZ Restored ") + PDZ_RESTORED_VERSION + " Settings");
      ui.window = CreateWindowExW(0, wc.lpszClassName, window_title.c_str(),
                                  WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                                  CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                                  wc.hInstance, nullptr);
      if (!ui.window)
      {
        g_ui = nullptr;
        return Choice::kPlay;
      }
      // Centre on the primary display.
      RECT wr;
      GetWindowRect(ui.window, &wr);
      SetWindowPos(ui.window, nullptr, (GetSystemMetrics(SM_CXSCREEN) - (wr.right - wr.left)) / 2,
                   (GetSystemMetrics(SM_CYSCREEN) - (wr.bottom - wr.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);

      theme::ThemeTitleBar(ui.window);
      // The side bar: the title (painted), then the tabs.
      const wchar_t *names[kTabCount] = {L"Display",   L"Graphics", L"Path tracing", L"Frame rate", L"Gameplay", L"Music",
                                         L"Map packs", L"Controls", L"Locktopus",  L"Advanced"};
      ui.help_h[kTabGraphics] = ui.help_h[kTabPathTracing] = ui.help_h[kTabGameplay] = kHelpTallH;
      for (int t = 0; t < kTabCount; ++t)
      {
        ui.tab_buttons[t] = Add(ui, -1, L"BUTTON", names[t], BS_OWNERDRAW | WS_TABSTOP, 12, 96 + t * 43, kSideW - 24,
                                40, kTabButton0 + t); // (Wed 30 Dec) ten tabs: 43 apart, 40 high (were 48 / 44)
        theme::EnableHover(ui.tab_buttons[t]);
      }
      const int x = 28, lw = 200, cx = 240, cw = kChoiceW;

      // Display.
      ui.monitors = Monitors();
      std::vector<std::wstring> mons;
      for (size_t i = 0; i < ui.monitors.size(); ++i)
      {
        mons.push_back(ui.monitors[i].label);
      }
      if (mons.empty())
      {
        mons.push_back(L"Main screen");
      }
      // "monitor": 0 = the main screen, else counted from 1 in this list's order (the game's own)
      const int cur_mon = std::clamp(std::atoi(rex::cvar::GetFlagByName("monitor").c_str()) - 1, 0, int(mons.size()) - 1);
      Label(ui, kTabDisplay, L"Monitor", x, RowY(0) + 4, lw, true);
      Combo(ui, kTabDisplay, cx, RowY(0), cw, kMonitor, mons, cur_mon,
            L"The screen the game opens on. The game times itself to this screen's refresh rate. Your screens' own settings "
            L"are never changed.");
      Label(ui, kTabDisplay, L"Screen mode", x, RowY(1) + 4, lw, true);
      const bool exclusive = rex::cvar::GetFlagByName("fullscreen_exclusive") == "true";
      const bool windowed = rex::cvar::GetFlagByName("fullscreen") == "false";
      Segments(ui, kTabDisplay, cx, RowY(1), kMode, {L"Borderless", L"Fullscreen", L"Windowed"},
               windowed ? 2 : exclusive ? 1 : 0,
               L"Borderless fills the screen and lets you Alt+Tab instantly. Fullscreen takes over the screen "
               L"completely. Windowed runs the game in a window.");
      // Sun 22 Nov: the saved size is shown (it always showed Desktop). A size this display does not list is added
      // at the end, so it is shown and kept as it is; a value that is no size shows Desktop (the game ignores it).
      Label(ui, kTabDisplay, L"Resolution", x, RowY(2) + 4, lw, true);
      Combo(ui, kTabDisplay, cx, RowY(2), cw, kResolution, {L"Desktop resolution"}, 0,
            L"Leave this on your desktop resolution unless you have a reason. Other sizes only apply in Fullscreen.");
      {
        const std::string saved = SavedValue(ui.ctx.settings_file, "resolution");
        int32_t sw = 0, sh = 0;
        const bool size = !saved.empty() && rex::graphics::video_mode_util::TryParseResolutionPreset(saved, sw, sh) && sw > 0 && sh > 0;
        FillResolutions(ui, size_t(cur_mon), size ? std::make_pair(DWORD(sw), DWORD(sh)) : std::pair<DWORD, DWORD>{});
        Note(fmt::format("pdz_settings: Resolution: the settings file has {}: shown as {}", saved.empty() ? std::string("none") : "\"" + saved + "\"",
                         !size ? std::string(saved.empty() ? "Desktop resolution" : "Desktop resolution (not a size)")
                               : fmt::format("{} x {}{}", sw, sh, ui.res_extra ? " (added: not a mode this display lists)" : "")));
      }
      // Render scale: on the Graphics tab since 0.9.5 (it changes the look).
      Label(ui, kTabGraphics, L"Render scale", x, RowY(0) + 4, lw, true);
      // The saved choice (no line = 100%), matched against the choices for the screen Play saves for.
      int scale_sel = 0;
      {
        const std::string saved = SavedValue(ui.ctx.settings_file, "pdz_native_scale");
        const int mon_index = cur_mon;
        const int height = ui.monitors.empty() ? 0 : int(ui.monitors[size_t(mon_index)].height);
        const int value = saved.empty() ? 0 : std::atoi(saved.c_str());
        scale_sel = value <= 0 ? 0 : value == ScaleForChoice(1, height) ? 1 : value == ScaleForChoice(2, height) ? 2 : 0;
        if (value > 0 && scale_sel == 0)
        {
          Note(fmt::format("pdz_settings: pdz_native_scale = {} matches no Render scale choice for this screen: shown "
                           "as 100%",
                           value));
        }
        // Supersampling (pdz_supersample 150 / 200) shows as the 150% / 200% segment; it wins over a lower scale.
        const std::string super_saved = SavedValue(ui.ctx.settings_file, "pdz_supersample");
        const int super_percent = super_saved.empty() ? 0 : std::atoi(super_saved.c_str());
        if (super_percent > 100)
        {
          scale_sel = super_percent >= 175 ? -2 : -1;
        }
      }
      Segments(ui, kTabGraphics, cx, RowY(0), kScale, {L"200%", L"150%", L"100%", L"75%", L"50%"},
               scale_sel + kScaleSeg100,
               L"Draws the game at a lower resolution and scales it up. Lower is faster on weaker graphics cards, but a "
               L"bit softer.");
      for (int i = 0; i < kScaleSeg100; ++i)
      {
        // Above 100%: each of the two explains itself.
        ui.help_of[ui.segs[kScale].parts[size_t(i)]] =
            L"Draws the game at a higher resolution and shrinks it to fit your screen: sharper and smoother edges, at "
            L"a large performance cost.";
      }
      Label(ui, kTabDisplay, L"VSync / VRR", x, RowY(3) + 4, lw, true);
      const std::string pacing = rex::cvar::GetFlagByName("pdz_present_pacing");
      // vsync is the GPU plugin's: not registered yet when the window opens, so it is read from the settings file.
      const bool vsync = SavedValue(ui.ctx.settings_file, "vsync") != "false";
      // On = fixed (the default; an old "auto" reads as fixed), VRR = vrr, Off = vsync off. No Auto (2026-11-06): the
      // EDID says whether a display can do VRR, not whether the driver has it on (a FreeSync EDID with VRR off in the
      // driver juddered at 117 fps Present(0) on a fixed 120 Hz display).
      Segments(ui, kTabDisplay, cx, RowY(3), kVsync, {L"On", L"VRR (G-Sync / FreeSync)", L"Off"},
               !vsync ? 2 : pacing == "vrr" ? 1 : 0, kVsyncHelp[0], false, {80, 220, 80});
      for (size_t i = 0; i < ui.segs[kVsync].parts.size(); ++i)
      {
        ui.help_of[ui.segs[kVsync].parts[i]] = kVsyncHelp[i]; // each choice explains itself
      }
      Label(ui, kTabDisplay, L"Field of view", x, RowY(4) + 4, lw, true);
      {
        const std::wstring help = L"How much you can see around you. Rare's default is 73\u00B0. Scopes keep the same "
                                  L"zoom. Vehicles, turrets and cutscenes always use Rare's view.";
        HWND fov = Add(ui, kTabDisplay, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, cx, RowY(4) + 2, 176, 30,
                       kFov, help);
        SendMessageW(fov, TBM_SETRANGE, FALSE, MAKELPARAM(kFovMinDegrees, kFovMaxDegrees));
        SendMessageW(fov, TBM_SETTICFREQ, 5, 0);
        SendMessageW(fov, TBM_SETPAGESIZE, 0, 5);
        // The capture test shows Rare's default unless its rebind script sets a field of view.
        const bool capture_default = !REXCVAR_GET(pdz_settings_test_capture).empty() &&
                                     REXCVAR_GET(pdz_settings_test_rebind).find("pdz_fov_degrees") == std::string::npos;
        const int pos = capture_default
                            ? kFovMinDegrees
                            : FovPositionOfScale(std::atof(rex::cvar::GetFlagByName("pdz_fov_scale").c_str()));
        SendMessageW(fov, TBM_SETPOS, TRUE, pos);
        Add(ui, kTabDisplay, L"STATIC", FovText(pos), SS_LEFT, cx + 182, RowY(4) + 4, 102, 22, kFovValue, help);
        Button(ui, kTabDisplay, L"Default", cx + 290, RowY(4), 90, kFovDefault,
               L"Back to Rare's 73\u00B0.");
      }
      // Aspect ratio: what the view does on a window that isn't 16:9. Never changes the display mode.
      {
        const std::string uw = rex::cvar::GetFlagByName("pdz_ultrawide_Mon30Nov");
        ui.loaded.ultrawide = uw == "auto" || uw == "true" || uw == "on" ? 0
                              : uw == "16:9" || uw == "off" || uw == "false" || uw.empty() ? 1
                              : uw == "16:10" ? 2 : uw == "21:9" ? 3 : uw == "32:9" ? 4 : -1;
        Label(ui, kTabDisplay, L"Aspect ratio", x, RowY(5) + 4, lw, true);
        Segments(ui, kTabDisplay, cx, RowY(5), kUltrawide, {L"Auto", L"16:9", L"16:10", L"21:9", L"32:9"}, std::max(0, ui.loaded.ultrawide),
                 L"Auto: the view fills your screen, whatever its shape (wider screens see more to the sides). The others "
                 L"are always that shape. Menus, videos and cutscenes stay 16:9, as Rare made them.");
        if (ui.loaded.ultrawide < 0)
        {
          SetSel(ui, kUltrawide, -1);
        }
      }
      // (Wed 2 Dec) Language: only the languages on the player's disc (all twelve when that can't be read)
      {
        std::string had = SavedValue(ui.ctx.settings_file, "user_language");
        if (had.empty())
        {
          had = rex::cvar::GetFlagByName("user_language");
        }
        ui.loaded.language = had.empty() ? 1 : std::atoi(had.c_str());
        auto list = pdz::languages::OnDisc(ui.ctx.game_data_root);
        const bool known = !list.empty();
        if (!known)
        {
          list = pdz::languages::All();
        }
        std::vector<std::wstring> names;
        int sel = 0;
        ui.languages.clear();
        for (const auto &l : list)
        {
          if (l.id == ui.loaded.language)
          {
            sel = int(names.size());
          }
          names.push_back(l.name);
          ui.languages.push_back(l.id);
        }
        ui.loaded.hud_icon = rex::cvar::GetFlagByName("pdz_hud_briefing_icon_Sun20Dec") != "false";
        Switch(ui, kTabDisplay, L"Flashing briefing icon", x, RowY(7), lw, cx, kHudIcon, ui.loaded.hud_icon,
               L"The small picture that flashes above the ammo counter until you have read the briefing notes. Off: it is not shown; "
               L"the rest of the display stays the same.");
        Label(ui, kTabDisplay, L"Language", x, RowY(6) + 4, lw, true);
        Combo(ui, kTabDisplay, cx, RowY(6), cw, kLanguage, names, sel,
              known ? L"The game's language (menus, text, subtitles, speech). Only your disc's languages are listed. "
                      L"Applies when the game starts."
                    : L"The game's language (menus, text, subtitles, speech); English if your disc lacks it. Applies "
                      L"when the game starts.");
      }
      ui.tab_help[kTabDisplay] = L"Point at a setting to see what it does.";

      // Graphics (0.9.5): what changes the look. Render scale (above) is its first row. swap_post_effect
      // and anisotropic_override are the GPU plugin's (not registered while the window is open): they
      // are read from the settings file, like vsync. A value set by hand that is none of a row's choices shows no
      // choice and is kept unless one is picked.
      {
        // (Tue 22 Dec) one more row (Path tracing, with a line under it): this tab's rows sit a little closer than RowY's, so
        // all of them still end above the help strip. Row 0 (Render scale, above) is where it was.
        // (Tue 29 Dec) the note under Path tracing gave its place to the DLSS row (Frame generation sits on the Path tracing
        // row, to its right); a PC that cannot run path tracing reads the reason in the help strip.
        constexpr int kGfxPitch = 36;
        auto GfxY = [](int row) { return kRow0 + row * kGfxPitch; };
        const int preset_y = GfxY(6);
        const std::string effect = SavedValue(ui.ctx.settings_file, "present_effect");
        ui.loaded.upscale = effect.empty() || effect == "bilinear" ? 0 : effect == "cas" ? 1 : effect == "fsr" ? 2 : -1;
        Label(ui, kTabGraphics, L"Upscaling", x, GfxY(1) + 4, lw, true);
        Segments(ui, kTabGraphics, cx, GfxY(1), kGfxUpscale, {L"Smooth", L"Sharpen", L"FSR"}, ui.loaded.upscale,
                 L"How the picture is fitted to your screen. FSR gives the sharpest picture, most of all with Render "
                 L"scale at 75% or 50%. Sharpen is a lighter sharpening pass. Smooth: plain scaling, as on the Xbox "
                 L"360.");
        const std::string aa = SavedValue(ui.ctx.settings_file, "swap_post_effect");
        ui.loaded.aa = aa.empty() || aa == "none" ? 0 : aa == "fxaa" ? 1 : aa == "smaa" ? 2 : -1;
        Label(ui, kTabGraphics, L"Anti-aliasing", x, GfxY(2) + 4, lw, true);
        Segments(ui, kTabGraphics, cx, GfxY(2), kGfxAA, {L"None", L"FXAA", L"SMAA"}, ui.loaded.aa,
                 L"Smooths jagged edges. SMAA is the cleanest. FXAA is cheaper and a little softer. None: no "
                 L"smoothing, as on the Xbox 360.");
        // No 2x MSAA row: native_2x_msaa does nothing in this game (it draws no multisampled surfaces). The line stays
        // in the settings file and is never written by the window.
        const std::string aniso = SavedValue(ui.ctx.settings_file, "anisotropic_override");
        const int aniso_value = aniso.empty() ? 3 : std::atoi(aniso.c_str());
        ui.loaded.aniso = aniso_value == -1 ? 0 : aniso_value >= 2 && aniso_value <= 5 ? aniso_value - 1 : -1;
        Label(ui, kTabGraphics, L"Anisotropic filtering", x, GfxY(3) + 4, lw, true);
        Segments(ui, kTabGraphics, cx, GfxY(3), kGfxAniso, {L"Rare's", L"2x", L"4x", L"8x", L"16x"}, ui.loaded.aniso,
                 L"Keeps floors, walls and roads sharp when you see them at a shallow angle. 16x is the sharpest and "
                 L"costs little on a recent graphics card. Rare's: the game's own texture filtering, as on the Xbox "
                 L"360.");
        // Visual preset, then the rows it sets (shown for Custom only: ShowVisualRows). The preset shown on opening
        // is what the saved values say; anything that fits neither preset is Custom.
        ui.loaded.far_lighting = rex::cvar::GetFlagByName("pdz_far_lighting") != "false";
        ui.loaded.far_beams = ui.gfx_far_beams = rex::cvar::GetFlagByName("pdz_far_lighting_beams") != "false";
        {
          const bool on = rex::cvar::GetFlagByName("pdz_long_shadows") == "true";
          const double d = std::atof(rex::cvar::GetFlagByName("pdz_long_shadows_distance").c_str());
          ui.loaded.long_shadows = !on ? 0 : d == 2.0 ? 1 : d == 3.0 || d == 0.0 ? 2 : d == 4.0 ? 3 : -1;
        }
        ui.loaded.beams_full = rex::cvar::GetFlagByName("pdz_far_lighting_beams_no_fade") == "true";
        ui.loaded.skip_none = rex::cvar::GetFlagByName("pdz_long_shadows_skip_levels").empty();
        // 0 Auto (pdz_sp_auto), 1 120 fps, 2 60 fps: the Frame rate tab's Campaign row reads the same below.
        int sp_rate = rex::cvar::GetFlagByName("pdz_sp_120") == "false"  ? 2
                      : rex::cvar::GetFlagByName("pdz_sp_auto") == "true" ? 0
                                                                          : 1;
        // Tue 17 Nov: saved values that are the earlier Quality preset (Auto with 60 m shadows and full beams) and do
        // not say Custom open as Quality, which is a fixed 60 now (the game runs them the same way: game_pace.cpp
        // MigrateEarlierQuality). Save then writes the 60 fps lines.
        ui.loaded.custom = rex::cvar::GetFlagByName("pdz_visual_custom") == "true";
        ui.gfx_earlier_quality = !ui.loaded.custom && sp_rate == 0 && ui.loaded.far_lighting && ui.loaded.far_beams &&
                                 ui.loaded.long_shadows == 2 && ui.loaded.beams_full;
        if (ui.gfx_earlier_quality)
        {
          sp_rate = 2;
        }
        // (Tue 22 Dec, the owner 22:40) Path tracing: off by default. A PC that cannot run it shows the row greyed out with the reason
        // (the game's start asks the same question: PathTracingStartGuard).
        {
          const pdz::native::PtCard &card = pdz::native::PathTracingCard();
          ui.loaded.pt = card.ok && rex::cvar::GetFlagByName("pdz_pt_full_Thu03Dec") == "true";
          const std::wstring pt_help =
              card.ok ? L"Lights the whole game by path tracing: real shadows, reflections and bounced light. It needs a strong "
                        L"NVIDIA RTX graphics card. The first start with it on takes a few minutes while the game prepares. In "
                        L"the game, Delete (or R3 on the pad) switches it off and on. Off: Rare's own picture. Applies the "
                        L"next time you start the game."
                      : L"Path tracing can't be used on this PC: " + W(card.reason) + L".";
          HWND pt_switch = Switch(ui, kTabPathTracing, L"Path tracing", x, RowY(0), lw, cx, kGfxPathTracing, ui.loaded.pt, pt_help);
          // (Wed 30 Dec) its own tab, with the short note under the row again
          Add(ui, kTabPathTracing, L"STATIC",
              card.ok ? std::wstring(L"An NVIDIA RTX graphics card is needed. In the game, Delete or R3 swaps the picture.")
                      : L"Not available on this PC: " + W(card.reason) + L".",
              SS_LEFT | SS_NOPREFIX, x, RowY(0) + 36, 604, 40, kGfxPathTracingNote, pt_help);
          if (!card.ok)
          {
            EnableWindow(pt_switch, FALSE);
          }
          // (Tue 29 Dec) two rows for slower cards. Each shows what the settings say; a value set by hand that is none of a
          // row's choices shows no choice (DLSS) or On (Frame generation: 2, 3 or auto added pictures) and is kept.
          ui.pt_can = card.ok;
          ui.fg_can = card.fg_ok;
          const std::string fg = rex::cvar::GetFlagByName("pdz_pt_frame_gen_Sat05Dec");
          // (Fri 1 Jan 2027, 2.0.3) a row of choices; what the settings file says is shown as its own choice ("default", never
          // chosen = 2x where the card can). A PC that cannot make the pictures shows Off, greyed out, and the line is kept.
          ui.fg_multi = card.fg_multi;
          ui.loaded.frame_gen = !card.fg_ok || fg == "0" ? 0 : fg == "2" ? 2 : fg == "3" ? 3 : fg == "auto" ? 4 : 1;
          const std::wstring fg_help =
              std::wstring(card.fg_ok ? L"" : L"Frame generation can't be used on this PC: " + W(card.fg_reason) + L". ") +
              L"With path tracing: the graphics card adds pictures between the game's own, so motion looks smoother. 2x adds "
              L"one, 3x two, 4x three; Auto lets NVIDIA choose. Higher looks smoother, but on a 120 Hz screen the controls "
              L"respond a little slower. 2x needs an RTX 40 card or newer; 3x, 4x and Auto an RTX 50 card. Applies the next "
              L"time you start the game.";
          Label(ui, kTabPathTracing, L"Frame generation", x, RowY(2) + 4, lw, true);
          Segments(ui, kTabPathTracing, cx, RowY(2), kGfxFrameGen, {L"Off", L"2x", L"3x", L"4x", L"Auto"}, ui.loaded.frame_gen,
                   fg_help);
          const std::string dlss = rex::cvar::GetFlagByName("pdz_pt_dlss_quality_Fri04Dec");
          ui.loaded.dlss = dlss == "quality" ? 0 : dlss == "balanced" ? 1 : dlss == "performance" ? 2 : dlss == "ultra" ? 3 : -1;
          Label(ui, kTabPathTracing, L"DLSS", x, RowY(3) + 4, lw, true);
          Segments(ui, kTabPathTracing, cx, RowY(3), kGfxDlss, {L"Quality", L"Balanced", L"Performance", L"Ultra Performance"},
                   ui.loaded.dlss,
                   std::wstring(card.ok ? L"" : L"Path tracing can't be used on this PC: " + W(card.reason) + L". ") +
                       L"With path tracing: how large the picture is drawn before NVIDIA DLSS brings it up to your screen's size. "
                       L"Quality looks best. Balanced, Performance and Ultra Performance are each faster and each softer, with "
                       L"more shimmer on fine detail: try them if path tracing runs slowly on your card. On a screen of 1440p or "
                       L"less, Balanced is the same as Quality. Applies the next time you start the game.",
                   false, {72, 84, 106, 148}); // (Wed 30 Dec) the full name "Ultra Performance"
          if (ui.loaded.dlss < 0)
          {
            SetSel(ui, kGfxDlss, -1); // dlaa or auto, set by hand: nothing selected, kept unless one is picked
          }
          RefreshPathTracingRows(ui);
          Note(fmt::format("pdz_settings: Path tracing row: {} (the settings file says {}){}; DLSS row: {} (the settings say {}); "
                           "Frame generation: {} (the settings say {}){}",
                           ui.loaded.pt ? "On" : "Off", rex::cvar::GetFlagByName("pdz_pt_full_Thu03Dec"),
                           card.ok ? std::string() : ", greyed out: " + card.reason,
                           ui.loaded.dlss < 0 ? "no choice shown" : ui.loaded.dlss == 0 ? "Quality" : ui.loaded.dlss == 1 ? "Balanced"
                                                                    : ui.loaded.dlss == 2 ? "Performance" : "Ultra Performance",
                           dlss, ui.loaded.frame_gen == 0 ? "Off" : ui.loaded.frame_gen == 1 ? "2x" : ui.loaded.frame_gen == 2 ? "3x"
                                 : ui.loaded.frame_gen == 3 ? "4x" : "Auto",
                           fg, card.fg_ok ? (card.fg_multi ? std::string() : std::string(", 3x / 4x / Auto greyed out: the card makes one picture between two"))
                                          : ", greyed out: " + card.fg_reason));
        }
        // (Wed 30 Dec) the Visual preset row and the rows Custom showed are not shown any more: two looks, the normal picture
        // (Performance's values) and path tracing. The controls are still made, hidden, so saved Custom and hand-set
        // values are read and written exactly as before; the switches stay in the settings file.
        const size_t preset_from = ui.page[kTabGraphics].size();
        Label(ui, kTabGraphics, L"Visual preset", x, preset_y + 4, lw, true);
        Segments(ui, kTabGraphics, cx, preset_y, kGfxPreset, {L"Performance", L"Quality", L"Custom"}, 0,
                 kVisualPresetHelp[0]);
        for (int i = 0; i < 3; ++i)
        {
          ui.help_of[ui.segs[kGfxPreset].parts[size_t(i)]] = kVisualPresetHelp[i]; // each choice explains itself
        }
        Switch(ui, kTabGraphics, L"Far lighting", x, preset_y + kGfxPitch, lw, cx, kGfxFar, ui.loaded.far_lighting,
               L"Keeps distant lights and windows lit. Off: as on the Xbox 360, where far lights only switch on as you "
               L"get close.");
        Label(ui, kTabGraphics, L"Long shadows", x, preset_y + 2 * kGfxPitch + 4, lw, true);
        Segments(ui, kTabGraphics, cx, preset_y + 2 * kGfxPitch, kGfxLongShadows, {L"Off", L"40 m", L"60 m", L"80 m"},
                 std::max(0, ui.loaded.long_shadows),
                 L"Shadows reach further, so trees and buildings don't suddenly turn dark as you walk up to them. "
                 L"Longer costs more performance. Off: as on the Xbox 360. Applies the next time you start the game.");
        Switch(ui, kTabGraphics, L"Full streetlight beams", x, preset_y + 3 * kGfxPitch, lw, cx, kGfxBeamsFull, ui.loaded.beams_full,
               L"Draws every light beam at full size instead of shrinking the distant ones. Costs some performance. "
               L"Off: as on the Xbox 360.");
        Label(ui, kTabGraphics, L"Single-player frame rate", x, preset_y + 4 * kGfxPitch + 4, lw + 8, true);
        Segments(ui, kTabGraphics, cx, preset_y + 4 * kGfxPitch, kGfxSpRate, {L"Auto", L"120 fps", L"60 fps"}, sp_rate,
                 L"120 fps is smoother. 60 fps leaves more room for extra detail.");
        // Auto explains itself (the other two keep the row's line).
        ui.help_of[ui.segs[kGfxSpRate].parts[0]] =
            L"Aims for 120 fps. If a level keeps missing it, that level drops to 60.";
        ui.gfx_custom.assign(ui.page[kTabGraphics].begin() + std::ptrdiff_t(preset_from), ui.page[kTabGraphics].end());
        if (ui.loaded.long_shadows < 0)
        {
          SetSel(ui, kGfxLongShadows, -1); // a hand-set distance: nothing selected, kept unless one is picked
        }
        {
          // The preset the saved values are (the Campaign row is made further down: sp_rate stands in for it here).
          const int rows = ui.loaded.custom || !ui.loaded.far_lighting || !ui.loaded.far_beams         ? 2
                           : ui.loaded.long_shadows == 0 && !ui.loaded.beams_full && sp_rate == 1     ? 0
                           : ui.loaded.long_shadows == 2 && ui.loaded.beams_full && sp_rate == 2      ? 1
                                                                                                        : 2;
          ui.gfx_custom_pick = rows == 2;
          SetSel(ui, kGfxPreset, rows);
        }
        // A hand-set value outside a row's choices: nothing selected.
        if (ui.loaded.upscale < 0)
        {
          SetSel(ui, kGfxUpscale, -1);
        }
        if (ui.loaded.aa < 0)
        {
          SetSel(ui, kGfxAA, -1);
        }
        if (ui.loaded.aniso < 0)
        {
          SetSel(ui, kGfxAniso, -1);
        }
      }
      ui.tab_help[kTabGraphics] = L"Point at a setting to see what it does. Changes apply from the next start of the "
                                  L"game.";
      ui.tab_help[kTabPathTracing] = L"Point at a setting to see what it does. Changes apply from the next start of the "
                                     L"game.";
      if (!ui.pt_can)
      {
        // (Tue 29 Dec) the reason the three path tracing controls are greyed out
        ui.tab_help[kTabPathTracing] += L" Path tracing can't be used on this PC: " + W(pdz::native::PathTracingCard().reason) + L".";
      }

      // Gameplay (0.9.5): what changes play. Restored / Original sets the three switches below (no graphics setting).
      {
        auto on = [](const char *name) { return rex::cvar::GetFlagByName(name) != "false"; };
        ui.loaded.cover = on("pdz_ai_cover_fixes");
        // The stealth layer's master switch (lab_stealth.cpp): off = every part of the layer off on all four levels.
        ui.loaded.stealth = on("pdz_lab_guard_stealth");
        ui.loaded.aim = on("pdz_aim_still_lock") && on("pdz_aim_respect_headshots") && on("pdz_aim_assist_zoomed");
        ui.loaded.sounds = on("pdz_restored_sounds");
        // Three choices; the switches show for Custom only (ShowPlayRows).
        Label(ui, kTabGameplay, L"Game", x, RowY(0) + 4, lw, true);
        Segments(ui, kTabGameplay, cx, RowY(0), kPlayPreset, {L"Original", L"Restored", L"Custom"}, 1, kPlayPresetHelp[0]);
        for (int i = 0; i < 3; ++i)
        {
          ui.help_of[ui.segs[kPlayPreset].parts[size_t(i)]] = kPlayPresetHelp[i]; // each choice explains itself
        }
        // (Sat 5 Dec) Room for four lines: the Active line and the saved-custom line (the rows below are one row lower).
        Add(ui, kTabGameplay, L"STATIC", L"", SS_LEFT, cx, RowY(1) - 6, cw, 88, kPlayNote);
        // Guard voices (0.9.5 rc: moved here from the Display tab; the same control ids, setting, default and help).
        // Always shown: it is a volume, not part of Restored / Original.
        Label(ui, kTabGameplay, L"Guard voices", x, RowY(3) + 4, lw, true);
        {
          const std::wstring help = L"How loud guards and other characters speak, on top of the game's sound volume. "
                                    L"0 dB, the default, is Rare's level.";
          HWND vol = Add(ui, kTabGameplay, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, cx, RowY(3) + 2, 176, 30,
                         kVoiceVol, help);
          SendMessageW(vol, TBM_SETRANGE, FALSE, MAKELPARAM(kVoiceMinDb, kVoiceMaxDb));
          SendMessageW(vol, TBM_SETTICFREQ, 3, 0);
          SendMessageW(vol, TBM_SETPAGESIZE, 0, 3);
          const std::string saved = rex::cvar::GetFlagByName("pdz_guard_voice_db");
          const int pos = saved.empty() ? kVoiceDefaultDb
                                        : std::clamp(int(std::lround(std::atof(saved.c_str()))), kVoiceMinDb, kVoiceMaxDb);
          SendMessageW(vol, TBM_SETPOS, TRUE, pos);
          Add(ui, kTabGameplay, L"STATIC", VoiceText(pos), SS_LEFT, cx + 182, RowY(3) + 4, 102, 22, kVoiceVolValue, help);
          Button(ui, kTabGameplay, L"Default", cx + 290, RowY(3), 90, kVoiceVolDefault, L"Back to 0 dB, Rare's level.");
        }
        // (Thu 3 Dec) Restored modes and maps: always shown, on by default, NOT changed by Restored / Original / Custom. gameplay_preset_Wed02Dec.cpp applies it at start.
        ui.loaded.modes = on("pdz_restored_modes_maps_Thu03Dec");
        Switch(ui, kTabGameplay, L"Restored modes and maps", x, RowY(4), lw, cx, kPlayModes, ui.loaded.modes,
               L"The modes and maps PDZ Restored adds to the menus: Counter Operative, Rare's cut multiplayer scenarios "
               L"and their bots, bots in DarkOps Sabotage, 32-player Infection, and Rare's map packs if you have "
               L"installed them. This row is separate from Restored / Original above: Original keeps them unless you "
               L"turn this off. Off: only the modes and maps of the Xbox 360 disc.");
        // (the six Custom rows sit closer together below it, so the page still ends above the help strip)
        constexpr int kCustomY = RowY(5), kCustomPitch = 29;
        const size_t custom_from = ui.page[kTabGameplay].size();
        Switch(ui, kTabGameplay, L"Guard cover fixes", x, kCustomY, lw, cx, kPlayCover, ui.loaded.cover,
               L"Fixes bugs in how enemies use cover in Rare's original code: guards no longer snap out of cover, get "
               L"stuck peeking, or leave cover too soon. Off: guards use cover exactly as on the Xbox 360.");
        Switch(ui, kTabGameplay, L"Stealth", x, kCustomY + kCustomPitch, lw, cx, kPlayStealth, ui.loaded.stealth,
               L"Stealth for the quiet parts of Nightclub, Subway, Mansion and the Laboratory. While guards "
               L"are calm they notice you more slowly in the dark at a distance, investigate noises, lamps and "
               L"bodies, and can be crept up on from behind. The moment a guard sees you in plain view or you go "
               L"loud (an unsilenced shot, an explosion, an alarm, a fight near him) he goes back to Rare's normal behaviour "
               L"and fights exactly as on the Xbox 360. Off: guards behave as on the Xbox 360 all the time.");
        Switch(ui, kTabGameplay, L"Aim enhancements", x, kCustomY + 2 * kCustomPitch, lw, cx, kPlayAim, ui.loaded.aim,
               L"Aim assist keeps working while zoomed in, auto-aim holds while you stand still, and headshots stay at "
               L"head height. Designed for controller play. Off: aiming as on the Xbox 360.");
        Switch(ui, kTabGameplay, L"Restored sounds", x, kCustomY + 3 * kCustomPitch, lw, cx, kPlaySounds, ui.loaded.sounds,
               L"Sounds Rare recorded for things in the game that the Xbox 360 game never plays. Off: only the sounds "
               L"the Xbox 360 game plays.");
        // (Sun 20 Dec) the owner: snap aim and the cover rolls are Custom's own rows. Original sets both off; Restored leaves them as set
        ui.loaded.snap_aim = on("pdz_snap_aim_Sat19Dec");
        Switch(ui, kTabGameplay, L"Snap aim (left trigger)", x, kCustomY + 4 * kCustomPitch, lw, cx, kPlaySnapAim, ui.loaded.snap_aim,
               L"Controller only. When you pull the left trigger, the view turns onto the enemy nearest your crosshair, if one "
               L"is in sight close to it. It is a short, soft turn, not a lock: moving the right stick cancels it, and the "
               L"game's own aim assist carries on afterwards. Never with a scoped gun, with the mouse, or against human "
               L"players. Off: the left trigger only aims and zooms, as on the Xbox 360.");
        ui.loaded.rolls = on("pdz_cover_roll_out_Tue01Dec") && on("pdz_cover_roll_into_cover_Wed02Dec");
        Switch(ui, kTabGameplay, L"Cover rolls", x, kCustomY + 5 * kCustomPitch, lw, cx, kPlayRolls, ui.loaded.rolls,
               L"Dodge rolls you out of cover, and the cover button during a roll takes you into the cover ahead, so you can roll from "
               L"one wall to the next. Rolling out needs Toggle Cover Mode. Off: no rolls in or out of cover, as on the Xbox 360.");
        ui.play_custom.assign(ui.page[kTabGameplay].begin() + std::ptrdiff_t(custom_from), ui.page[kTabGameplay].end());
        {
          const int shown = pdz::gameplay_preset::Shown(); // 0 Restored, 1 Original, 2 Custom
          ui.play_own = pdz::gameplay_preset::OwnSwitches(nullptr);
          SetPlayPreset(ui, shown == 1 ? 0 : shown == 0 ? 1 : 2);
        }
        // Diagnostic (Fri 20 Nov): what the saved file made of the tab when it opened; a later change is logged by the preset click.
        Note(fmt::format("pdz_settings: Gameplay tab opened: preset {} (cover {}, stealth {}, aim {}, sounds {}); Restored modes "
                         "and maps {}",
                         pdz::gameplay_preset::ShownName(),
                         ui.loaded.cover, ui.loaded.stealth, ui.loaded.aim, ui.loaded.sounds, ui.loaded.modes ? "On" : "Off"));
      }
      ui.tab_help[kTabGameplay] = L"Point at a setting to see what it does.";

      // Music (Fri 4 Dec): the player's own MP3s in multiplayer matches (mp_music_custom.cpp).
      {
        const std::wstring help = L"Put your MP3 files here. They appear in the multiplayer Music choice (the MUSIC row on the "
                                  L"match setup screen).";
        ui.music_dir = rex::cvar::GetFlagByName("pdz_mp_music_custom_dir");
        Label(ui, kTabMusic, L"Your music folder", x, RowY(0) + 4, lw, true);
        Add(ui, kTabMusic, L"STATIC", L"", SS_LEFT | SS_NOPREFIX | SS_PATHELLIPSIS, cx, RowY(0) + 4, cw, 22, kMusicFolder, help);
        Button(ui, kTabMusic, L"Browse...", cx, RowY(1), 120, kMusicBrowse, L"Pick another folder for your MP3 files.");
        Button(ui, kTabMusic, L"Open folder", cx + 130, RowY(1), 120, kMusicOpen, L"Opens the folder, so you can copy your MP3 files into it.");
        Button(ui, kTabMusic, L"Default", cx + 260, RowY(1), 120, kMusicDefault, L"Back to the \"music\" folder next to PDZRestored.exe.");
        Label(ui, kTabMusic, L"Found", x, RowY(2) + 4, lw, true);
        Add(ui, kTabMusic, L"STATIC", L"", SS_LEFT, cx, RowY(2) + 4, cw, 22, kMusicCount, help);
        Label(ui, kTabMusic, L"Volume", x, RowY(3) + 4, lw, true);
        const std::wstring vol_help = L"How loud your music plays. 0 dB is the level of Rare's own music.";
        HWND vol = Add(ui, kTabMusic, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, cx, RowY(3) + 2, 176, 30, kMusicVol,
                       vol_help);
        SendMessageW(vol, TBM_SETRANGE, FALSE, MAKELPARAM(kMusicMinDb, kMusicMaxDb));
        SendMessageW(vol, TBM_SETTICFREQ, 6, 0);
        SendMessageW(vol, TBM_SETPAGESIZE, 0, 3);
        ui.loaded.music_db = std::clamp(int(std::lround(std::atof(rex::cvar::GetFlagByName("pdz_mp_music_custom_volume_db").c_str()))),
                                        kMusicMinDb, kMusicMaxDb);
        SendMessageW(vol, TBM_SETPOS, TRUE, ui.loaded.music_db);
        Add(ui, kTabMusic, L"STATIC", VoiceText(ui.loaded.music_db), SS_LEFT, cx + 182, RowY(3) + 4, 102, 22, kMusicVolValue, vol_help);
        Button(ui, kTabMusic, L"Default", cx + 290, RowY(3), 90, kMusicVolDefault, L"Back to the level of Rare's own music.");
        Add(ui, kTabMusic, L"STATIC",
            L"Multiplayer only. Put your MP3 files in the folder and start a match: they are in the MUSIC row on the match setup "
            L"screen, after the game's own tracks. The Original game has no MUSIC row (Gameplay tab).",
            SS_LEFT, cx, RowY(4) + 4, cw, 84, kMusicNote);
        RefreshMusic(ui);
        ui.tab_help[kTabMusic] = help;
      }

      // Frame rate.
      const int campaign_sel = rex::cvar::GetFlagByName("pdz_sp_120") == "false" || ui.gfx_earlier_quality ? 2
                               : rex::cvar::GetFlagByName("pdz_sp_auto") == "true"                          ? 0
                                                                                                            : 1;
      Label(ui, kTabFrameRate, L"Campaign", x, RowY(0) + 4, lw, true);
      Segments(ui, kTabFrameRate, cx, RowY(0), kCampaign, {L"Auto", L"120 fps", L"60 fps"}, campaign_sel,
               L"The frame rate for single player. Auto aims for 120 fps; a level that keeps missing it drops to 60.");
      Label(ui, kTabFrameRate, L"Multiplayer", x, RowY(1) + 4, lw, true);
      Segments(ui, kTabFrameRate, cx, RowY(1), kMultiplayer, {L"60 fps"}, 0,
               L"Multiplayer always runs at 60 fps. The game's timing and bots were built for it.", true, {126});
      Add(ui, kTabFrameRate, L"STATIC", L"Locked at 60.", SS_LEFT, cx + 138, RowY(1) + 4, 220, 22, kMultiplayerNote);
      // Split screen (pdz_splitscreen_cap, 2026-11-08): the frame rate while 2 or more players share the screen.
      Label(ui, kTabFrameRate, L"Split screen", x, RowY(2) + 4, lw, true);
      const std::string split_cap = rex::cvar::GetFlagByName("pdz_splitscreen_cap");
      const int split_sel = split_cap == "60" ? 1 : split_cap == "40" ? 2 : split_cap == "30" ? 3 : 0;
      Segments(ui, kTabFrameRate, cx, RowY(2), kSplitCap, {L"Auto", L"60 fps", L"40 fps", L"30 fps"}, split_sel,
               L"The frame rate while two or more of you share the screen, in co-op or multiplayer. With three or "
               L"four players a steady 40 or 30 is smoother than dropped frames.");
      Add(ui, kTabFrameRate, L"STATIC",
          CampaignNote(ui.monitors.empty() ? 60 : ui.monitors[size_t(cur_mon)].hz),
          SS_LEFT, cx, RowY(3), cw, 56, kCampaignNote); // FitCampaignNote sizes it to its text, the note below follows
      Add(ui, kTabFrameRate, L"STATIC",
          L"Split screen applies only while 2 or more players share the screen. Auto: 60 fps with 2 players, "
          L"40 fps with 3 or 4 on a 120 Hz screen.",
          SS_LEFT, cx, RowY(3) + 70, cw, 70, kSplitCapNote);
      FitCampaignNote(ui);
      ui.tab_help[kTabFrameRate] = L"Point at a setting to see what it does.";

      // Map packs.
      Add(ui, kTabPacks, L"STATIC",
          ctx.packs_on_disc
              ? L"Your disc is the Platinum Hits edition: both map packs and their six extra maps are already on it."
              : L"Optional. Add the map packs from your own Xbox 360 to get their six extra maps.",
          SS_LEFT, x, 48, 600, 34, 0);
      for (size_t i = 0; i < map_packs::Packs().size(); ++i)
      {
        const int y = RowY(1) + int(i) * 2 * kRowPitch; // (two lines of text each: two rows)
        Label(ui, kTabPacks, W(map_packs::Packs()[i].name), x, y, 200, true);
        Add(ui, kTabPacks, L"STATIC", W(map_packs::Packs()[i].maps), SS_LEFT, x, y + 20, 300, 22, kPackMaps0 + int(i));
        Add(ui, kTabPacks, L"STATIC", L"", SS_LEFT, 340, y, 200, 36, kPackStatus0 + int(i),
            L"Installed (repaired): your copy had a known fault, and it's been fixed. Not installed: its maps won't "
            L"show up in multiplayer.");
        Button(ui, kTabPacks, L"Add...", 550, y, 90, kPackButton0 + int(i),
               L"Add: pick the pack's file. Remove: takes it out of PDZ Restored only. Your own copy isn't touched.");
      }
      Button(ui, kTabPacks, L"Add pack files...", x, RowY(5), 180, kPackAddFiles,
             L"Pick the pack files you copied from your Xbox 360: Content\\0000000000000000\\4D5307D3\\00000002 "
             L"on its drive. They're checked, and fixed if needed.");
      Button(ui, kTabPacks, L"Check installed packs", x + 190, RowY(5), 180, kPackCheck,
             L"Checks the installed packs again, for example after you've moved the game folder.");
      ui.tab_help[kTabPacks] =
          ctx.packs_on_disc ? L"Both map packs are included on your disc. There's nothing to add."
          : packs_tab       ? L"Got the map packs? Add them now, or any time later from Settings."
                            : L"Point at a pack or button to see what it does.";
      if (ctx.packs_on_disc)
      {
        EnableWindow(GetDlgItem(ui.window, kPackAddFiles), FALSE);
        EnableWindow(GetDlgItem(ui.window, kPackCheck), FALSE);
      }

      // Controls (Mon 30 Nov night): one grid, labels at x and controls at cx, the rows every tab has: Mouse
      // sensitivity, then a switch per row (the same switches, ids, settings and help as the check boxes they were).
      {
        auto row_y = [](int row) { return RowY(row); };
        Label(ui, kTabControls, L"Mouse sensitivity", x, row_y(0) + 4, lw, true);
        Add(ui, kTabControls, WC_EDITW,
            fmt::format(L"{:.2f}", std::atof(rex::cvar::GetFlagByName("pdz_mouse_sensitivity").c_str())),
            ES_LEFT | WS_BORDER | WS_TABSTOP, cx, row_y(0) + 2, 70, 24, kSensitivity,
            L"How fast the view turns when you move the mouse. 2.0 is the default. Aiming down a scope is slower to "
            L"match.");
        Switch(ui, kTabControls, L"Invert up / down", x, row_y(1), lw, cx, kInvert,
               rex::cvar::GetFlagByName("pdz_mouse_invert") == "true", L"Mouse up looks down.");
        Switch(ui, kTabControls, L"Vibration", x, row_y(2), lw, cx, kVibration,
               rex::cvar::GetFlagByName("pdz_rumble") != "false",
               L"Controller vibration (rumble) on every pad. Off: no controller vibrates, in the campaign, multiplayer "
               L"and menus.");
        Switch(ui, kTabControls, L"Mouse wheel zoom", x, row_y(3), lw, cx, kWheelZoom,
               rex::cvar::GetFlagByName("pdz_mouse_wheel_zoom") != "false",
               L"Right click zooms to your gun's first zoom level and the mouse wheel steps the levels; while aiming "
               L"the wheel doesn't switch weapons.");
        Switch(ui, kTabControls, L"Pad step zoom (R3)", x, row_y(4), lw, cx, kZoomSteps,
               rex::cvar::GetFlagByName("pdz_zoom_steps") == "true",
               L"On a controller, LT zooms to your gun's first zoom level and R3 steps the levels. Off: the trigger's "
               L"depth picks the level, as Rare made it.");
      }
      // The key list under the grid; PlaceKeyList (UpdateStartWarning, below) gives it the height down to its buttons.
      ui.list = Add(ui, kTabControls, WC_LISTVIEWW, L"",
                    LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_BORDER | WS_TABSTOP, x,
                    kKeyListTop, 604, 148, kBindList, L"");
      const wchar_t *const list_help = L"Click Key 1 or Key 2, then press the key or mouse button you want. In menus, "
                                       L"Enter or left click selects, and Esc or right click goes back.";
      ui.help_of[ui.list] = list_help;
      SendMessageW(ui.list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                   LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
      SetWindowTheme(ui.list, L"DarkMode_Explorer", nullptr);
      SetWindowTheme(reinterpret_cast<HWND>(SendMessageW(ui.list, LVM_GETHEADER, 0, 0)), L"DarkMode_ItemsView", nullptr);
      SendMessageW(ui.list, LVM_SETBKCOLOR, 0, theme::kPanel);
      SendMessageW(ui.list, LVM_SETTEXTBKCOLOR, 0, theme::kPanel);
      SendMessageW(ui.list, LVM_SETTEXTCOLOR, 0, theme::kText);
      SetWindowSubclass(ui.list, ListProc, 1, reinterpret_cast<DWORD_PTR>(&ui));
      {
        // Our scroll bar over the list's right edge; the list's own is clipped off (its window region).
        RECT lr;
        GetWindowRect(ui.list, &lr);
        MapWindowPoints(nullptr, ui.window, reinterpret_cast<POINT *>(&lr), 2);
        const int sb = GetSystemMetrics(SM_CXVSCROLL);
        const int w = lr.right - lr.left, h = lr.bottom - lr.top;
        SetWindowRgn(ui.list, CreateRectRgn(0, 0, w - sb - 1, h), FALSE);
        static bool registered = false;
        if (!registered)
        {
          WNDCLASSW wc{};
          wc.lpfnWndProc = ScrollProc;
          wc.hInstance = GetModuleHandleW(nullptr);
          wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
          wc.lpszClassName = L"PDZRestoredScroll";
          registered = RegisterClassW(&wc) != 0;
        }
        ui.list_scroll = CreateWindowExW(0, L"PDZRestoredScroll", L"", WS_CHILD, lr.right - sb - 1, lr.top, sb + 1, h,
                                         ui.window, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(ui.list_scroll, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ui));
        ui.page[kTabControls].push_back(ui.list_scroll);
      }
      {
        const wchar_t *cols[3] = {L"Action", L"Key 1", L"Key 2"};
        const int widths[3] = {262, 160, 160};
        for (int c = 0; c < 3; ++c)
        {
          LVCOLUMNW col{};
          col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
          col.pszText = const_cast<wchar_t *>(cols[c]);
          col.cx = ui.px(widths[c]);
          col.iSubItem = c;
          SendMessageW(ui.list, LVM_INSERTCOLUMNW, WPARAM(c), reinterpret_cast<LPARAM>(&col));
        }
        for (int r = 0; r < kBindRowCount; ++r)
        {
          ui.binds.push_back(SplitTokens(rex::cvar::GetFlagByName(kBindRows[r].cvar)));
          LVITEMW it{};
          it.mask = LVIF_TEXT;
          it.iItem = r;
          it.pszText = const_cast<wchar_t *>(kBindRows[r].label);
          SendMessageW(ui.list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&it));
        }
        RefreshBinds(ui);
        LVITEMW sel{};
        sel.stateMask = sel.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(ui.list, LVM_SETITEMSTATE, 0, reinterpret_cast<LPARAM>(&sel));
      }
      Button(ui, kTabControls, L"Change key 1", x, 238, 120, kBindChange1,
             L"Change this action's first key.");
      Button(ui, kTabControls, L"Change key 2", x + 128, 238, 120, kBindChange2,
             L"Change this action's second key.");
      Button(ui, kTabControls, L"Clear", x + 256, 238, 80, kBindClear, L"Removes both keys from this action.");
      Button(ui, kTabControls, L"Reset controls to defaults", x + 404, 238, 200, kBindReset,
             L"Puts all keys, mouse sensitivity, invert, vibration and the two zoom options back to their defaults, "
             L"and the Locktopus tab's steering and mouse sensitivity too.");
      // The warning line under the buttons (orange, WM_CTLCOLORSTATIC): Start without a key the menus leave alone.
      // Empty when there is nothing to say; UpdateStartWarning sets it with every change of the rows. Two lines.
      Add(ui, kTabControls, L"STATIC", L"", SS_LEFT, x, 274, 604, 40, kBindWarning);
      ui.tab_help[kTabControls] = list_help;

      // Locktopus (the lock-pick gadget): its own tab since Mon 30 Nov night (it was a group under the key list), laid
      // out on the same two columns as the other tabs. The same controls, ids, settings and help; the page's heading
      // replaces the group's own LOCKTOPUS line.
      {
        Add(ui, kTabLocktopus, L"STATIC", L"Steer with", SS_LEFT, x, RowY(0) + 4, lw, 22, kLockInputsLabel);
        SendMessageW(GetDlgItem(ui.window, kLockInputsLabel), WM_SETFONT, reinterpret_cast<WPARAM>(ui.bold), TRUE);
        Segments(ui, kTabLocktopus, cx, RowY(0), kLockInputs, {L"Mouse", L"Keys", L"Both"},
                 LockSelOfInputs(pdz::minigame::PickInputsFromName(REXCVAR_GET(pdz_minigame_inputs))),
                 L"What steers the pick: the mouse, the keys, or both together. A controller always works.");
        const std::wstring sens_help =
            L"How far the pick moves for a mouse movement. High: a small movement moves it further.";
        HWND sens_label = Add(ui, kTabLocktopus, L"STATIC", L"Mouse sensitivity", SS_LEFT, x, RowY(1) + 4, lw, 22,
                              kLockSensLabel, sens_help);
        SendMessageW(sens_label, WM_SETFONT, reinterpret_cast<WPARAM>(ui.bold), TRUE);
        Add(ui, kTabLocktopus, L"STATIC", L"Low", SS_LEFT, cx, RowY(1) + 4, 32, 22, kLockLow, sens_help);
        HWND sens = Add(ui, kTabLocktopus, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, cx + 32, RowY(1) + 2,
                        300, 30, kLockSens, sens_help);
        SendMessageW(sens, TBM_SETRANGE, FALSE, MAKELPARAM(0, kLockSensMax));
        SendMessageW(sens, TBM_SETPAGESIZE, 0, 2);
        SendMessageW(sens, TBM_SETPOS, TRUE, LockPosOfCounts(REXCVAR_GET(pdz_minigame_mouse_counts)));
        Add(ui, kTabLocktopus, L"STATIC", L"High", SS_LEFT, cx + 338, RowY(1) + 4, 42, 22, kLockHigh, sens_help);
        HWND keys = Add(ui, kTabLocktopus, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, cx, RowY(2) - 4, cw, 40, kLockKeys);
        SendMessageW(keys, WM_SETFONT, reinterpret_cast<WPARAM>(ui.tf.note), TRUE);
        static bool dial_class = false;
        if (!dial_class)
        {
          WNDCLASSW wc{};
          wc.lpfnWndProc = DialProc;
          wc.hInstance = GetModuleHandleW(nullptr);
          wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
          wc.lpszClassName = L"PDZRestoredLockDial";
          dial_class = RegisterClassW(&wc) != 0;
        }
        const std::wstring dial_help = L"Practice lock: click it (or press Space) to steer the pick with the mouse or "
                                       L"the keys. Click again or press Esc to let go.";
        Label(ui, kTabLocktopus, L"Practice lock", x, RowY(3) + 4, lw, true);
        ui.dial.wnd = Add(ui, kTabLocktopus, L"PDZRestoredLockDial", L"", WS_TABSTOP, cx, RowY(3) - 4, 220, 86, kLockDial,
                          dial_help);
        SetTimer(ui.dial.wnd, 1, 15, nullptr);
        // The lock's name, small, under the dial (DialNewLock sets it).
        HWND lock_name = Add(ui, kTabLocktopus, L"STATIC", L"", SS_CENTER | SS_NOPREFIX, cx, RowY(3) + 83, 220, 20,
                             kLockName, dial_help);
        SendMessageW(lock_name, WM_SETFONT, reinterpret_cast<WPARAM>(ui.tf.note), TRUE);
        Label(ui, kTabLocktopus, L"Difficulty", x, RowY(6) + 4, lw, true);
        Combo(ui, kTabLocktopus, cx, RowY(6), 186, kLockDifficulty, {L"Agent", L"Secret Agent", L"Perfect Agent"}, 1,
              L"The practice lock's difficulty: how close the pick has to be to a pin.");
        Button(ui, kTabLocktopus, L"New lock", cx + 194, RowY(6), 186, kLockNewLock,
               L"A new practice lock: the pins of one of Rare's own locks, picked at random.");
        ui.dial.rng.seed(GetTickCount());
        DialNewLock(ui);
      }
      UpdateStartWarning(ui);
      RefreshLockText(ui);

      // Advanced.
      Button(ui, kTabAdvanced, L"Open settings file", x, RowY(0), 200, kOpenSettings,
             L"Opens the settings file in Notepad. It has extra settings this window doesn't show.");
      Button(ui, kTabAdvanced, L"Open logs folder", x + 220, RowY(0), 200, kOpenLogs,
             L"Opens the logs folder. Send the newest log with any bug report.");
      Button(ui, kTabAdvanced, L"Rebuild shaders", x, RowY(1), 200, kRebuild,
             L"Rebuilds the game's graphics from your game files. It takes a few seconds. Only needed if the picture "
             L"looks wrong after an update.");
      Button(ui, kTabAdvanced, L"Reset to defaults", x + 220, RowY(1), 200, kReset,
             L"Puts everything in this window back to its default. Your saves and map packs aren't touched.");
      // Network play isn't offered: system link isn't there yet (the SDK's networking is stubbed). net_lan stays off
      // by default (no firewall question) and the window leaves it alone.
      Button(ui, kTabAdvanced, L"Check for updates", x, RowY(2), 420, kUpdateCheck,
             L"When this window opens, asks GitHub whether a newer PDZ Restored is out and shows it here, with a "
             L"button to its download page. Nothing about you or your PC is sent, and nothing is ever downloaded.",
             BS_AUTOCHECKBOX);
      SetChecked(ui, kUpdateCheck, REXCVAR_GET(pdz_update_check));
      ui.tab_help[kTabAdvanced] = L"Point at a button to see what it does.";

      // Bottom: help line, don't show, buttons.
      // The help strip along the bottom of the content area (its info icon is painted), then the footer.
      ui.help = Add(ui, -1, L"STATIC", L"", SS_OWNERDRAW, kSideW + 60, kWindowH - kFooterH - kHelpH + 4,
                    kWindowW - kSideW - 60 - 24, kHelpH - 8, kHelp);
      SendMessageW(ui.help, WM_SETFONT, reinterpret_cast<WPARAM>(ui.tf.note), TRUE);
      Button(ui, -1, L"Don't show this again (hold Shift when starting to bring it back)", 24,
             kWindowH - kFooterH + 22, 500,
             kDontShow, L"", BS_AUTOCHECKBOX);
      HWND safe = Button(ui, -1, L"Safe mode", kWindowW - 24 - 150 - 12 - 130, kWindowH - kFooterH + 16, 130, kSafe,
                         L"Starts with a slower, simpler renderer at 60 fps. Try it if the game won't start or looks "
                         L"wrong.");
      HWND play = Button(ui, -1, L"Play", kWindowW - 24 - 150, kWindowH - kFooterH + 16, 150, kPlay,
                         L"Start the game.");
      for (HWND big : {safe, play})
      {
        RECT br;
        GetWindowRect(big, &br);
        MapWindowPoints(nullptr, ui.window, reinterpret_cast<POINT *>(&br), 2);
        MoveWindow(big, br.left, br.top, br.right - br.left, ui.px(42), FALSE);
      }
      HWND update = Button(ui, -1, L"Open download page", 12, 568, kSideW - 24, kUpdateOpen,
                           L"Opens the new version's page on GitHub in your browser. Download it from there.");
      RefreshPacks(ui, false);
      // After setup it opens on Map packs (their optional last step), unless the disc already has them.
      ShowTab(ui, packs_tab && !ctx.packs_on_disc ? kTabPacks : kTabDisplay);
      ShowWindow(update, SW_HIDE); // until the update check finds a newer release
      if (REXCVAR_GET(pdz_update_check))
      {
        update_check::Start(); // in the background; the window and the game never wait for it
      }
      SetTimer(ui.window, 1, 100, nullptr);
      if (const std::string pad = REXCVAR_GET(pdz_settings_test_pad); pad.find('|') != std::string::npos)
      {
        theme::SetTestPad(pad.substr(pad.find('|') + 1)); // TESTING TOOL: played controller presses
      }
      ShowWindow(ui.window, SW_SHOW);
      SetForegroundWindow(ui.window);
      SetFocus(play);
      // pdz_settings_test_rebind: the rebinds through the capture path, then Play.
      const std::string rebind = REXCVAR_GET(pdz_settings_test_rebind);
      const bool capture_too = !REXCVAR_GET(pdz_settings_test_capture).empty();
      if (!rebind.empty())
      {
        ui.testing = true;
        ShowTab(ui, kTabControls);
        auto pump = [&](DWORD ms)
        {
          for (const DWORD until = GetTickCount() + ms; GetTickCount() < until && !ui.done;)
          {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            {
              if (CaptureMessage(ui, m))
              {
                continue;
              }
              TranslateMessage(&m);
              DispatchMessageW(&m);
            }
            Sleep(5);
          }
        };
        std::stringstream items(rebind);
        std::string item;
        bool close_after = false;
        while (std::getline(items, item, ';'))
        {
          const size_t eq = item.find('=');
          if (eq == std::string::npos)
          {
            continue;
          }
          std::string cvar = item.substr(0, eq), input = item.substr(eq + 1);
          int slot = 0;
          if (cvar.size() > 2 && cvar.compare(cvar.size() - 2, 2, ":2") == 0)
          {
            slot = 1;
            cvar.resize(cvar.size() - 2);
          }
          if (cvar == "close")
          {
            // close=1: the script ends with the close box (saves, the game doesn't start) instead of Play.
            close_after = true;
            continue;
          }
          if (cvar == "click")
          {
            // click=<control id>: a mouse click on that control (a segment's own id is 2000 + group x 8 + index).
            const int id = std::atoi(input.c_str());
            SendMessageW(GetDlgItem(ui.window, id), BM_CLICK, 0, 0);
            Note(fmt::format("pdz_settings: test: clicked control {}: tab now {}, Screen mode {}, Render scale {}; "
                             "graphics: upscaling {} aa {} aniso {} far lighting {} beams {}; gameplay: "
                             "preset {} cover {} stealth {} aim {} sounds {} (rows shown {})",
                             id, ui.tab, Sel(ui, kMode), Sel(ui, kScale), Sel(ui, kGfxUpscale), Sel(ui, kGfxAA),
                             Sel(ui, kGfxAniso), Checked(ui, kGfxFar),
                             ui.gfx_far_beams, Sel(ui, kPlayPreset), Checked(ui, kPlayCover),
                             Checked(ui, kPlayStealth), Checked(ui, kPlayAim), Checked(ui, kPlaySounds),
                             IsWindowVisible(GetDlgItem(ui.window, kPlayCover)) ? "yes" : "no"));
            continue;
          }
          if (cvar == "lock_inputs" || cvar == "lock_sens")
          {
            // The Locktopus group: lock_inputs=mouse|keys|both clicks that segment, lock_sens=<0..20> moves the slider.
            if (cvar == "lock_inputs")
            {
              const int sel = input == "mouse" ? 0 : input == "keys" ? 1 : 2;
              SendMessageW(GetDlgItem(ui.window, 2000 + kLockInputs * 8 + sel), BM_CLICK, 0, 0);
            }
            else
            {
              SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_SETPOS, TRUE, std::atoi(input.c_str()));
            }
            Note(fmt::format("pdz_settings: test: Locktopus: steer with {}, sensitivity position {} ({:.0f} counts)",
                             pdz::minigame::PickInputsName(LockInputsOfSel(Sel(ui, kLockInputs))),
                             int(SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_GETPOS, 0, 0)),
                             LockCountsOfPos(int(SendMessageW(GetDlgItem(ui.window, kLockSens), TBM_GETPOS, 0, 0)))));
            continue;
          }
          if (cvar == "pdz_fov_degrees")
          {
            // The slider moved the way a player moves it (its position, then the scroll notification).
            HWND fov = GetDlgItem(ui.window, kFov);
            SendMessageW(fov, TBM_SETPOS, TRUE, std::atoi(input.c_str()));
            SendMessageW(ui.window, WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, 0), reinterpret_cast<LPARAM>(fov));
            wchar_t shown[64] = {};
            GetWindowTextW(GetDlgItem(ui.window, kFovValue), shown, 64);
            Note(fmt::format("pdz_settings: test: field of view slider {} -> \"{}\", pdz_fov_scale {:.3f}",
                             int(SendMessageW(fov, TBM_GETPOS, 0, 0)), std::string(shown, shown + wcslen(shown)),
                             FovScaleOfPosition(int(SendMessageW(fov, TBM_GETPOS, 0, 0)))));
            continue;
          }
          if (cvar == "resolution")
          {
            // resolution=<entry>: the Resolution list's entry picked the way a player picks it (0 = Desktop).
            SetSel(ui, kResolution, std::atoi(input.c_str()));
            SendMessageW(ui.window, WM_COMMAND, MAKEWPARAM(kResolution, CBN_SELCHANGE),
                         reinterpret_cast<LPARAM>(GetDlgItem(ui.window, kResolution)));
            const std::wstring &shown = ui.drops[kResolution].items[size_t(Sel(ui, kResolution))];
            Note(fmt::format("pdz_settings: test: Resolution entry {} picked: \"{}\"", Sel(ui, kResolution),
                             std::string(shown.begin(), shown.end())));
            continue;
          }
          if (cvar == "pdz_mouse_wheel_zoom")
          {
            // The Mouse wheel zoom check box, clicked the way a player clicks it.
            const bool want = input == "true";
            if (Checked(ui, kWheelZoom) != want)
            {
              SendMessageW(GetDlgItem(ui.window, kWheelZoom), BM_CLICK, 0, 0);
            }
            Note(fmt::format("pdz_settings: test: Mouse wheel zoom check box {}", Checked(ui, kWheelZoom) ? "on" : "off"));
            continue;
          }
          if (cvar == "pdz_zoom_steps")
          {
            // The Pad step zoom (R3) check box, clicked the way a player clicks it.
            const bool want = input == "true";
            if (Checked(ui, kZoomSteps) != want)
            {
              SendMessageW(GetDlgItem(ui.window, kZoomSteps), BM_CLICK, 0, 0);
            }
            Note(fmt::format("pdz_settings: test: Pad step zoom check box {}", Checked(ui, kZoomSteps) ? "on" : "off"));
            continue;
          }
          int row = -1;
          for (int r = 0; r < kBindRowCount; ++r)
          {
            row = cvar == kBindRows[r].cvar ? r : row;
          }
          if (row < 0)
          {
            Note("pdz_settings: test rebind: no row " + cvar);
            continue;
          }
          LVITEMW sel{};
          sel.stateMask = sel.state = LVIS_SELECTED | LVIS_FOCUSED;
          SendMessageW(ui.list, LVM_SETITEMSTATE, WPARAM(row), reinterpret_cast<LPARAM>(&sel));
          // Started the way the Change key buttons start it.
          SendMessageW(ui.window, WM_COMMAND, MAKEWPARAM(slot ? kBindChange2 : kBindChange1, BN_CLICKED), 0);
          wchar_t help[128] = {};
          GetWindowTextW(ui.help, help, 128);
          Note(fmt::format("pdz_settings: test rebind: {} key {}: waiting (help line: \"{}\"), input {}", cvar,
                           slot + 1, std::string(help, help + wcslen(help)), input));
          auto hex = [](const std::string &h) { return unsigned(std::strtoul(h.c_str(), nullptr, 16)); };
          if (input == "LButton" || input == "RButton" || input == "MButton")
          {
            PostMessageW(ui.window, input == "LButton" ? WM_LBUTTONDOWN : input == "RButton" ? WM_RBUTTONDOWN
                                                                                              : WM_MBUTTONDOWN,
                         0, 0);
          }
          else if (input == "XButton1" || input == "XButton2")
          {
            PostMessageW(ui.window, WM_XBUTTONDOWN, MAKEWPARAM(0, input == "XButton1" ? XBUTTON1 : XBUTTON2), 0);
          }
          else if (input == "WheelUp" || input == "WheelDown")
          {
            PostMessageW(ui.list, WM_MOUSEWHEEL, MAKEWPARAM(0, input == "WheelUp" ? WHEEL_DELTA : -WHEEL_DELTA), 0);
          }
          else if (input == "WheelLeft" || input == "WheelRight")
          {
            PostMessageW(ui.list, WM_MOUSEHWHEEL, MAKEWPARAM(0, input == "WheelRight" ? WHEEL_DELTA : -WHEEL_DELTA),
                         0);
          }
          else if (input == "Esc")
          {
            PostMessageW(ui.list, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
          }
          else if (input.rfind("Key:", 0) == 0)
          {
            // Key:<vk>:<scan>[:ext] -> WM_KEYDOWN with that scan code in lParam (bit 24 = extended).
            std::stringstream parts(input.substr(4));
            std::string vk, scan, ext;
            std::getline(parts, vk, ':');
            std::getline(parts, scan, ':');
            std::getline(parts, ext, ':');
            const LPARAM lparam = LPARAM(1 | (hex(scan) & 0xFF) << 16 | (ext == "ext" ? 1u << 24 : 0u));
            PostMessageW(ui.list, WM_KEYDOWN, WPARAM(hex(vk)), lparam);
          }
          else if (input.rfind("Raw:", 0) == 0)
          {
            // What WM_INPUT hands on: the device's raw button state with button n held.
            const int n = std::atoi(input.c_str() + 4);
            if (n >= 6 && n <= 32)
            {
              RawButtons(ui, 1ul << (n - 1));
              RawButtons(ui, 0);
            }
          }
          pump(300);
          if (ui.cap_row >= 0)
          {
            Note("pdz_settings: test rebind: still waiting after 300 ms: cancelled");
            EndCapture(ui);
          }
        }
        auto narrow = [](const std::wstring &w)
        {
          std::string out;
          for (wchar_t c : w)
          {
            out += c < 128 ? char(c) : '?';
          }
          return out;
        };
        for (int r = 0; r < kBindRowCount; ++r)
        {
          Note(fmt::format("pdz_settings: test rebind: row {}: {} = \"{}\" (shown: {} | {})", r, kBindRows[r].cvar,
                           JoinTokens(ui.binds[size_t(r)]), narrow(SlotText(ui, r, 0)), narrow(SlotText(ui, r, 1))));
        }
        // With a capture folder too, the tabs are captured next (the Controls tab with these binds) and the window
        // closes without saving; else Play saves and starts.
        if (!capture_too)
        {
          if (close_after)
          {
            PostMessageW(ui.window, WM_CLOSE, 0, 0);
          }
          else
          {
            PostMessageW(ui.window, WM_COMMAND, MAKEWPARAM(kPlay, BN_CLICKED), 0);
          }
        }
      }
      // pdz_settings_test_dial: the practice dial played by its own test steering (logged), each run captured.
      const std::string dial_test = REXCVAR_GET(pdz_settings_test_dial);
      if (!dial_test.empty())
      {
        ui.testing = true;
        ShowTab(ui, kTabLocktopus);
        auto pump = [&](DWORD ms)
        {
          for (const DWORD until = GetTickCount() + ms; GetTickCount() < until && !ui.done;)
          {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            {
              TranslateMessage(&m);
              DispatchMessageW(&m);
            }
            Sleep(5);
          }
        };
        pump(300);
        std::stringstream runs(dial_test);
        std::string run;
        int n = 0;
        while (std::getline(runs, run, ';'))
        {
          DialTestRun(ui, run, ++n, REXCVAR_GET(pdz_settings_test_capture), pump);
        }
        DialNewLock(ui);
        ui.testing = !REXCVAR_GET(pdz_settings_test_rebind).empty();
      }
      // pdz_settings_test_tab_flash (Mon 23 Nov): what the window shows after each message that follows a tab click.
      if (const std::string flash = REXCVAR_GET(pdz_settings_test_tab_flash); !flash.empty())
      {
        std::error_code ec;
        fs::create_directories(fs::u8path(flash), ec);
        // The window's own surface as it is now (the top-level window's DC: what has been painted so far).
        const auto grab = [&](const std::string &name)
        {
          RECT wr2;
          GetWindowRect(ui.window, &wr2);
          const int cw = wr2.right - wr2.left, ch = wr2.bottom - wr2.top;
          HDC wdc = GetWindowDC(ui.window), mdc = CreateCompatibleDC(wdc);
          BITMAPINFO bi{};
          bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
          bi.bmiHeader.biWidth = cw;
          bi.bmiHeader.biHeight = ch;
          bi.bmiHeader.biPlanes = 1;
          bi.bmiHeader.biBitCount = 32;
          void *bits = nullptr;
          HBITMAP bmp = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
          HGDIOBJ old = SelectObject(mdc, bmp);
          BitBlt(mdc, 0, 0, cw, ch, wdc, 0, 0, SRCCOPY);
          GdiFlush();
          BITMAPFILEHEADER fh{};
          fh.bfType = 0x4D42;
          fh.bfOffBits = sizeof(fh) + sizeof(bi.bmiHeader);
          fh.bfSize = fh.bfOffBits + DWORD(cw) * DWORD(ch) * 4;
          std::ofstream out(fs::u8path(flash) / name, std::ios::binary);
          out.write(reinterpret_cast<const char *>(&fh), sizeof(fh));
          out.write(reinterpret_cast<const char *>(&bi.bmiHeader), sizeof(bi.bmiHeader));
          out.write(static_cast<const char *>(bits), std::streamsize(size_t(cw) * size_t(ch) * 4));
          SelectObject(mdc, old);
          DeleteObject(bmp);
          DeleteDC(mdc);
          ReleaseDC(ui.window, wdc);
        };
        const auto settle = [&](DWORD ms)
        {
          for (const DWORD until = GetTickCount() + ms; GetTickCount() < until;)
          {
            MSG pump;
            while (PeekMessageW(&pump, nullptr, 0, 0, PM_REMOVE))
            {
              TranslateMessage(&pump);
              DispatchMessageW(&pump);
            }
            Sleep(10);
          }
        };
        settle(400);
        const int order[kTabCount] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0};
        for (const int t : order)
        {
          SendMessageW(ui.tab_buttons[t], BM_CLICK, 0, 0); // the click's own path (pressed, WM_COMMAND, ShowTab)
          int steps = 0;
          grab(fmt::format("flash_tab{}_{:03d}_after_click.bmp", t, steps));
          for (int idle = 0; steps < 300 && idle < 4;)
          {
            MSG m;
            if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            {
              TranslateMessage(&m);
              DispatchMessageW(&m);
              grab(fmt::format("flash_tab{}_{:03d}_msg{:04X}.bmp", t, ++steps, m.message));
              idle = 0;
            }
            else
            {
              ++idle;
              Sleep(4);
            }
          }
          settle(300);
          grab(fmt::format("flash_tab{}_999_settled.bmp", t));
          Note(fmt::format("pdz_settings: test: tab flash: tab {}: {} message(s) handled before the page was complete", t, steps));
        }
        ui.save_on_close = false;
        PostMessageW(ui.window, WM_CLOSE, 0, 0);
      }
      // pdz_settings_test_capture: every tab to a .bmp, then close.
      const std::string capture = REXCVAR_GET(pdz_settings_test_capture);
      if (!capture.empty())
      {
        std::error_code ec;
        fs::create_directories(fs::u8path(capture), ec);
        CheckLayout(ui);
        for (int t = 0; t < kTabCount; ++t)
        {
          ShowTab(ui, t);
          UpdateWindow(ui.window);
          // PrintWindow's full content is the last frame DWM composed: let it compose this tab first.
          for (const DWORD until = GetTickCount() + 300; GetTickCount() < until;)
          {
            MSG pump;
            while (PeekMessageW(&pump, nullptr, 0, 0, PM_REMOVE))
            {
              TranslateMessage(&pump);
              DispatchMessageW(&pump);
            }
            Sleep(10);
          }
          RECT wr2;
          GetWindowRect(ui.window, &wr2);
          const int cw = wr2.right - wr2.left, ch = wr2.bottom - wr2.top;
          HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc);
          BITMAPINFO bi{};
          bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
          bi.bmiHeader.biWidth = cw;
          bi.bmiHeader.biHeight = ch;
          bi.bmiHeader.biPlanes = 1;
          bi.bmiHeader.biBitCount = 32;
          void *bits = nullptr;
          HBITMAP bmp = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
          HGDIOBJ old = SelectObject(mdc, bmp);
          PrintWindow(ui.window, mdc, 2 /* PW_RENDERFULLCONTENT */);
          BITMAPFILEHEADER fh{};
          fh.bfType = 0x4D42;
          fh.bfOffBits = sizeof(fh) + sizeof(bi.bmiHeader);
          fh.bfSize = fh.bfOffBits + DWORD(cw) * DWORD(ch) * 4;
          std::ofstream out(fs::u8path(capture) / fmt::format("tab{}.bmp", t), std::ios::binary);
          out.write(reinterpret_cast<const char *>(&fh), sizeof(fh));
          out.write(reinterpret_cast<const char *>(&bi.bmiHeader), sizeof(bi.bmiHeader));
          out.write(static_cast<const char *>(bits), std::streamsize(size_t(cw) * size_t(ch) * 4));
          SelectObject(mdc, old);
          DeleteObject(bmp);
          DeleteDC(mdc);
          ReleaseDC(nullptr, sdc);
        }
        ui.save_on_close = false; // a capture test changes nothing
        PostMessageW(ui.window, WM_CLOSE, 0, 0);
      }
      MSG msg;
      while (!ui.done && GetMessageW(&msg, nullptr, 0, 0) > 0)
      {
        if (CaptureMessage(ui, msg))
        {
          continue;
        }
        // The key list: Enter changes the selected action's first key, Delete clears it (before the dialog
        // manager, which would press Play on Enter).
        if (msg.hwnd == ui.list && msg.message == WM_KEYDOWN && (msg.wParam == VK_RETURN || msg.wParam == VK_DELETE))
        {
          if (msg.wParam == VK_RETURN)
          {
            StartCapture(ui, std::max(0, SelectedRow(ui)), 0);
          }
          else
          {
            SendMessageW(ui.window, WM_COMMAND, MAKEWPARAM(kBindClear, BN_CLICKED), 0);
          }
          continue;
        }
        // Enter on a control that isn't a button (a list, the sensitivity box): Play, the default button.
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd != ui.list)
        {
          wchar_t cls[32] = {};
          GetClassNameW(msg.hwnd, cls, 32);
          if (_wcsicmp(cls, L"Button") == 0)
          {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0); // a focused button: Enter presses it
            continue;
          }
          if (_wcsicmp(cls, L"ComboBox") != 0)
          {
            SendMessageW(ui.window, WM_COMMAND, MAKEWPARAM(kPlay, BN_CLICKED), 0);
            continue;
          }
        }
        if (!IsDialogMessageW(ui.window, &msg))
        {
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
      }
      RawMouse(ui, false);
      if (!capture.empty())
      {
        std::ofstream lines(fs::u8path(capture) / "settings_test.txt", std::ios::binary | std::ios::trunc);
        lines << g_summary << "\n";
      }
      theme::FreeFonts(ui.tf);
      g_ui = nullptr;
      UnregisterClassW(wc.lpszClassName, wc.hInstance);
      if (ui.choice == Choice::kPlay)
      {
        GameWindowToFront(); // (Wed 18 Nov night: the game window used to open behind other windows after this one)
      }
      return ui.choice;
    }
  } // namespace

  void SaveSettingLine(const std::string &key, const std::string &toml_value)
  {
    const fs::path p = utils::SettingsDir() / "hardware.toml";
    std::error_code ec;
    if (!fs::exists(p, ec))
    {
      return;
    }
    std::string now = toml_value;
    if (now.size() >= 2 && now.front() == '"' && now.back() == '"')
    {
      now = now.substr(1, now.size() - 2);
    }
    if (FileValue(p, key) == now)
    {
      return;
    }
    WriteKeys(p, {{key, toml_value}});
  }

  void LogSummary()
  {
    std::stringstream lines(g_summary);
    std::string line;
    while (std::getline(lines, line))
    {
      REXLOG_INFO("{}", line);
    }
    update_check::LoggingReady(); // the update check's line, now or when it comes
  }

  // (Wed 30 Dec) the Visual preset row is gone: two looks, the normal picture (Performance's values) and path tracing.
  // A player whose saved values are exactly the Quality preset (the one of today, a fixed 60, or the earlier one on
  // Auto) and do not say Custom goes to Performance's values once: the settings file is copied first
  // (hardware.toml.bak_before_quality_to_performance), the four lines are written, one log line. Custom and hand-set
  // values are left alone. Once: after it the values are Performance's.
  static void QualityToPerformanceOnce()
  {
    using rex::cvar::GetFlagByName;
    if (GetFlagByName("pdz_visual_custom") == "true")
    {
      return;
    }
    const double distance = std::atof(GetFlagByName("pdz_long_shadows_distance").c_str());
    const bool rate_60 = GetFlagByName("pdz_sp_120") == "false";
    const bool rate_auto = !rate_60 && GetFlagByName("pdz_sp_auto") == "true"; // the earlier Quality
    if (GetFlagByName("pdz_far_lighting") == "false" || GetFlagByName("pdz_far_lighting_beams") == "false" ||
        GetFlagByName("pdz_long_shadows") != "true" || (distance != 3.0 && distance != 0.0) ||
        GetFlagByName("pdz_far_lighting_beams_no_fade") != "true" || !(rate_60 || rate_auto))
    {
      return;
    }
    const fs::path p = utils::SettingsDir() / "hardware.toml";
    std::error_code ec;
    bool copied = false, written = false;
    if (fs::exists(p, ec))
    {
      const fs::path bak = utils::SettingsDir() / "hardware.toml.bak_before_quality_to_performance";
      copied = fs::exists(bak, ec) || fs::copy_file(p, bak, fs::copy_options::skip_existing, ec);
      if (copied)
      {
        WriteKeys(p, {{"pdz_long_shadows", "false"}, {"pdz_far_lighting_beams_no_fade", "false"}, {"pdz_sp_120", "true"},
                      {"pdz_sp_auto", "false"}});
        written = true;
      }
    }
    rex::cvar::SetFlagByName("pdz_long_shadows", "false");
    rex::cvar::SetFlagByName("pdz_far_lighting_beams_no_fade", "false");
    rex::cvar::SetFlagByName("pdz_sp_120", "true");
    rex::cvar::SetFlagByName("pdz_sp_auto", "false");
    Note(fmt::format("pdz_settings: the saved values were the Quality preset, which is gone: now Performance's values (long shadows off, "
                     "streetlight beams as Rare's, Campaign at 120 fps); settings file {}",
                     written ? "copied to hardware.toml.bak_before_quality_to_performance, then its four lines written"
                             : "not written (no file, or its copy could not be made): the values hold for this run"));
  }

  Choice MaybeShow(const Context &context, bool after_first_setup)
  {
    QualityToPerformanceOnce(); // (Wed 30 Dec) before the window reads the values
    // pdz_map_packs_install: packages given on the command line, before anything is shown.
    const std::string install = REXCVAR_GET(pdz_map_packs_install);
    for (size_t at = 0; at < install.size();)
    {
      const size_t semi = install.find(';', at);
      const std::string one = install.substr(at, semi == std::string::npos ? std::string::npos : semi - at);
      at = semi == std::string::npos ? install.size() : semi + 1;
      if (one.empty())
      {
        continue;
      }
      if (context.packs_on_disc)
      {
        g_summary += fmt::format("{}pdz_map_packs: not installed: the US Platinum Hits disc already has both map "
                                 "packs ({})",
                                 g_summary.empty() ? "" : "\n", one);
        continue;
      }
      int index = -1;
      std::string log;
      const bool ok = map_packs::Install(fs::u8path(one), map_packs::TitleRoot(context.user_data_root), index, log);
      g_summary += fmt::format("{}pdz_map_packs: {}: {} ({})", g_summary.empty() ? "" : "\n",
                               index >= 0 ? map_packs::Packs()[size_t(index)].name : "?", log, one);
      (void)ok;
    }
    if (!pdz::native::DeveloperBuild())
    {
      // (Fri 4 Dec) A settings file from 1.0.4 or older: the few lines 1.0.5 changed for everybody, once.
      const auto &lines = pdz::gameplay_preset::MigratedLines();
      std::error_code ec;
      if (!lines.empty() && fs::is_regular_file(context.settings_file, ec))
      {
        WriteKeys(context.settings_file, lines);
        rex::cvar::SetFlagByName("pdz_settings_version_Fri04Dec", "105");
        g_summary += fmt::format("{}pdz_settings: a settings file from an older release: {} line(s) brought up to 1.0.5",
                                 g_summary.empty() ? "" : "\n", lines.size());
      }
      // The player's own music goes here (the Music tab).
      fs::create_directories(mp_music_custom::DefaultFolder(), ec);
    }
    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool show = REXCVAR_GET(pdz_settings_open) || shift || after_first_setup || REXCVAR_GET(pdz_settings_show);
    // A rebind test shows it even in a quiet test run (it presses Play itself).
    const bool test = !REXCVAR_GET(pdz_settings_test_rebind).empty();
    if ((!show || REXCVAR_GET(pdz_setup_quiet) || REXCVAR_GET(pdz_setup_restarted)) && !test ||
        pdz::native::DeveloperBuild())
    {
      return Choice::kPlay;
    }
    const Choice c = Run(context, after_first_setup);
    g_summary += fmt::format("{}pdz_settings: settings window closed with {}", g_summary.empty() ? "" : "\n",
                             c == Choice::kPlay ? "Play" : c == Choice::kSafeMode ? "Safe mode" : "the close box (quit)");
    return c;
  }
} // namespace pdz::settings_ui
