// The debug overlay's frame rate and the window's screen (frame_rate_Fri04Dec.cpp).
#pragma once

#include <rex/ui/overlay/debug_overlay.h>

namespace pdz::framerate
{
  void OnSwap();               // the game's Swap, once a frame
  rex::ui::FrameStats Read();  // any thread
} // namespace pdz::framerate
