// PDZ Restored (Thu 3 Dec): the screens of this PC and the screen the game window is on.
//
// Read only: nothing here changes a display mode, a resolution, a refresh rate, the primary display or HDR. It lists
// the screens, and it watches which one the game window is on.
//
// The order of List_Thu03Dec is the order of the `monitor` setting (the SDK's window uses the same one): the primary
// screen first, then the others as Windows lists them. `monitor` 0 and 1 are both the primary screen, 2 is the second
// entry, and so on. The settings window's Monitor row shows this list, so the row and the window agree.
//
// The watcher (Attach_Thu03Dec) checks once a second, on a thread of its own, which screen the window is on and what
// that screen's mode is. A change (the window was moved to another screen, or the screen's mode changed) is read
// again and logged once:
//   pdz_screen: the game window is on screen 2: DELL U2720Q, 3840x2160, 60.000 Hz (it was on screen 1: ...)
// Readers on hot paths use CurrentHz_Thu03Dec / Generation_Thu03Dec: two atomic loads, no system call.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rex::ui
{
  class Window;
}

namespace pdz::window_screen
{
  struct Screen_Thu03Dec
  {
    std::wstring device;     // Windows' name of the output, e.g. \\.\DISPLAY2
    std::string name;        // the screen's own name, e.g. "DELL U2720Q"; "Display" when it reports none
    int index = 0;           // 1-based place in List_Thu03Dec (the `monitor` setting's number); 0 = not found
    uint32_t width = 0;      // the current desktop mode
    uint32_t height = 0;
    uint32_t hz_whole = 0;   // the mode's whole-number rate (119 for a 119.88 Hz signal)
    double hz = 0.0;         // the signal's exact rate when Windows gives it, else hz_whole; 0 = unknown
    bool primary = false;
    void *monitor = nullptr; // the HMONITOR
  };

  // Every screen of the desktop, the primary one first (see above). Makes system calls: not for hot paths.
  std::vector<Screen_Thu03Dec> List_Thu03Dec();

  // The screen behind an HMONITOR (empty device when it can't be read). Makes system calls.
  Screen_Thu03Dec OfMonitor_Thu03Dec(void *monitor);

  // The screen the `monitor` setting names (0 or out of range: the primary one). Makes system calls.
  Screen_Thu03Dec Chosen_Thu03Dec();

  // The HMONITOR to read at startup: the game window's screen once the window is attached, before that the screen
  // the `monitor` setting names. Never null on a PC with a screen. Makes system calls.
  void *StartupMonitor_Thu03Dec();

  // Starts the once-a-second watcher for this window (UI thread, after the window is open). Logs the screen the
  // window opened on, and whether that is the screen the Monitor row chose.
  void Attach_Thu03Dec(rex::ui::Window *window);
  // Stops the watcher (shutdown).
  void Detach_Thu03Dec();

  // The window's screen as last read by the watcher (a copy, under a short lock). Before Attach: Chosen_Thu03Dec's.
  Screen_Thu03Dec Current_Thu03Dec();
  // The exact refresh rate of the window's screen as last read by the watcher; 0 before Attach. One atomic load.
  double CurrentHz_Thu03Dec();
  // Goes up by one each time the watcher sees another screen or another mode. One atomic load.
  uint32_t Generation_Thu03Dec();
} // namespace pdz::window_screen
