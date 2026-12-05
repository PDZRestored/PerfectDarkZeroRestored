// Ultrawide (21:9 and wider) picture, Mon 30 Nov 2026. See ultrawide_Mon30Nov.cpp.
#pragma once

#include <cstdint>

namespace pdz::ultrawide
{
  // How much wider than 16:9 the picture is for the frame being made now: 1.0 = 16:9 (off, a menu, a cutscene),
  // 1.333 = 21:9 (64:27). Any thread.
  float Factor();
  // Once a frame, the game thread (the Swap): decides the next frame's picture.
  void OnSwap(const uint8_t *base);
  // The presenter's display aspect for a guest frame of this width: the width x the factor (the height is kept).
  uint32_t DisplayWidth(uint32_t front_width);
  // The native renderer, for every draw (the replay thread): true = this draw is the game's 2D layer (HUD, text,
  // prompts) and the picture is wide: its x is to be drawn 1 / Factor() as wide about the middle, so it keeps its shape.
  // caller: the draw's guest call site; vte_flags: HostViewport::vte_flags; rt0: the first render target.
  // x_lo / x_hi: the x range of the draw's own vertices, in their own units (x_lo > x_hi: not known).
  // (Wed 2 Dec) y_lo / y_hi: the y range likewise (a thin rule across the screen is not a fade); ps_hash: the pixel
  // shader. Returns the anchor: 0 = not squeezed, 1 = the middle 16:9, 2 = the left edge, 3 = the right edge.
  int SqueezeDraw(uint32_t caller, uint32_t kind, uint64_t vs_hash, uint32_t vte_flags, uint32_t rt0, uint32_t frame,
                  float x_lo, float x_hi, bool textured, float y_lo, float y_hi, uint64_t ps_hash);
  bool CensusOn(); // pdz_ultrawide_census_Mon30Nov
} // namespace pdz::ultrawide
