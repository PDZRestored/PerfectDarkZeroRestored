// The PC's screens (Fri 4 Dec 2026): in the order the game's "monitor" setting counts them, with their names. Reads only:
// nothing here ever changes a display's mode.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pdz::screens
{
  struct Screen
  {
    std::wstring device; // \\.\DISPLAY1
    std::wstring name;   // "LG TV SSCR2"; "" when Windows has none
    uint32_t width = 0, height = 0, hz = 0;
    bool primary = false;
  };
  // The main screen first, then the others as Windows lists them: the window library's order, which the "monitor" setting
  // counts from 1.
  std::vector<Screen> All();
  // The device the game opens on ("monitor": 0 = the main screen). "" = none could be read.
  std::wstring Chosen();
  // A windowed game that would open bigger than its screen (window sizes count in Windows' scaled points: 1920x1080 is
  // 5760x3240 pixels at 300%) gets the largest size of the same shape that fits. Nothing else is changed.
  void FitWindow();
  void LogFit(); // its line, once the log is up
  // The device the game's window is on now; "" = no window yet.
  std::wstring OfGameWindow();
} // namespace pdz::screens
