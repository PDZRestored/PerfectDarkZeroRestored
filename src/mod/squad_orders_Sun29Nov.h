// Squad orders (Sun 29 Nov 2026 night): orders for Jonathan and the Institute troopers in Outpost, Trinity Escape and
// the Bridge. See squad_orders_Sun29Nov.cpp (the orders) and squad_bank_Sun29Nov.cpp (Jo's cue table jo_01_gen).
#pragma once

#include <cstdint>

#include <rex/ppc/context.h>

namespace pdz::squad
{
  constexpr int kOutpost = 12, kEscape = 9, kBridge = 13; // Rare's level numbers (LV12 / LV09 / LV13)

  constexpr const char *kCueFollow = "XACT_SOUNDBANK_JO_01_GEN_JO_FOLLOW_COMMAND";
  constexpr const char *kCueStorm = "XACT_SOUNDBANK_JO_01_GEN_JO_STORM_COMMAND";
  constexpr const char *kCueCover = "XACT_SOUNDBANK_JO_01_GEN_JO_COVER_COMMAND";

  // pdz_squad_orders_Sun29Nov and the level's own switch.
  bool LevelOn(int level);
  // Each frame from the level script's update: jo_01_gen loaded while the level's switch is on (released when off).
  // True while the table is loaded.
  bool BankTick(PPCContext &ctx, uint8_t *base, int level);
  void BankRelease(PPCContext &ctx, uint8_t *base, const char *why);
  // A cue name resolves in a loaded cue table.
  bool CueLoaded(PPCContext &ctx, uint8_t *base, const char *cue);

  // The level script's update (after Rare's): the bank, the test tool, the orders' frame.
  void LevelTick(PPCContext &ctx, uint8_t *base, int level);
  // Before / after Rare's update of a squad task (Outpost 8236C4C0, Escape 822CF218, the Bridge 82294680 and
  // 82297620), called by the hooks on them.
  void TaskBefore(PPCContext &ctx, uint8_t *base, int level, uint32_t task);
  void TaskAfter(PPCContext &ctx, uint8_t *base, int level, uint32_t task);
} // namespace pdz::squad
