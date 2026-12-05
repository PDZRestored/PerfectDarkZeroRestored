// The gameplay preset (gameplay_preset_Wed02Dec.cpp) as the settings window and the app use it (Fri 4 Dec 2026).
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace pdz::gameplay_preset
{
  int Shown();             // 0 Restored, 1 Original, 2 Custom: what the settings say now
  const char *ShownName();
  int OwnSwitches(std::string *list); // how many gameplay switches are not at their Restored value now
  void Migrate();          // before the settings window: an older release's settings file
  // The settings file's lines to write for it, once (empty = the file is this release's already).
  const std::vector<std::pair<std::string, std::string>> &MigratedLines();
  void Apply();            // after the settings window
  void LogStart();
} // namespace pdz::gameplay_preset
