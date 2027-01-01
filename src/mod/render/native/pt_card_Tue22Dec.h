// (Tue 22 Dec, T4 gold; the owner 22:40) Can this PC run path tracing? One answer for the settings window's Path tracing row (greyed
// out with the reason when it cannot) and for the game's start (the switch is taken off for the session, so a settings file that
// asks for it on a card that cannot run it never stops the game from starting). Defined in native_cvars.cpp.
#pragma once

#include <string>

namespace pdz::native
{
  struct PtCard
  {
    bool ok = false;
    std::string card;   // the graphics card the answer is about (its name as Windows gives it)
    std::string reason; // when not ok: why, in plain words (the row shows it)
    // (Tue 29 Dec) the Frame generation row: can this PC make extra pictures (NVIDIA DLSS Frame Generation)? Asked from the card's
    // name, Windows' graphics scheduling setting and the files in the game's folder; the game's own start has the last word.
    bool fg_ok = false;
    std::string fg_reason; // when not fg_ok: why, in plain words
    // (Fri 1 Jan 2027, 2.0.3) the row's 3x, 4x and Auto: an RTX 50 card or newer (by the card's name; the game's start and NVIDIA's
    // own answer have the last word). An RTX 40 card makes one picture between two: 2x only.
    bool fg_multi = false;
  };
  const PtCard &PathTracingCard(); // asked once (a few tenths of a second on an NVIDIA card: it asks Direct3D for ray tracing)
  void PathTracingStartGuard();    // at the start, after the settings window: pdz_pt_full_Thu03Dec off for a PC that cannot run it
  void PathTracingLogStart();      // once the log file is open: the check's lines (it runs before that)
} // namespace pdz::native
