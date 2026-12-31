// (Wed 30 Dec 2026) Changes that act on named campaign levels only. The owner's rule for the 2.0 build: a fault seen
// on one level is changed on that level only. The running campaign level's id is noted in the present step
// (game_pace.cpp PdzFrontendPace): game state +25, solo or co-op. 0 Datacore, 1 Nightclub, 2 Subway, 3 Rooftops,
// 4 Mansion, 5 Laboratory, 6 River, 7 Trinity Infiltration, 8 Trinity Escape, 9 Jungle, 10 Temple, 11 Outpost,
// 12 Bridge, 13 Arena. -1 = the front end or multiplayer (single player and multiplayer levels share their ids).
#pragma once

#include <atomic>

namespace pdz::level_only
{
  inline std::atomic<int> g_campaign_level{-1};
  inline int CampaignLevel() { return g_campaign_level.load(std::memory_order_relaxed); }
  // pdz_pt_named_parts_kept_copy_Mon28Dec (the black glass panels): the Nightclub and Trinity Escape
  inline bool PanelsLevel(int level) { return level == 1 || level == 8; }
  // pdz_fix_hifps_movement_Mon14Dec: the levels it was made for (the Nightclub, Rooftops, the Laboratory)
  inline bool HifpsMovementLevel(int level) { return level == 1 || level == 3 || level == 5; }
  // (Thu 31 Dec) pdz_pt_broken_parts_levels_Thu31Dec (a smashed pane leaves the traced scene): the levels of the list
  // pdz_pt_broken_parts_level_list_Thu31Dec (Subway 2, Rooftops 3, the Laboratory 5, River 6), one bit a level, set by
  // transparency_water.cpp when the text changes. Never the Mansion (4), the Nightclub (1) or Trinity Escape (8), whatever
  // the text says
  inline std::atomic<unsigned> g_broken_parts_levels{(1u << 2) | (1u << 3) | (1u << 5) | (1u << 6)};
  inline bool BrokenPartsLevel(int level)
  {
    return level >= 0 && level <= 13 && level != 1 && level != 4 && level != 8 && ((g_broken_parts_levels.load(std::memory_order_relaxed) >> level) & 1u) != 0u;
  }
} // namespace pdz::level_only
