// Fri 4 Dec 2026: the frame rate shown by the debug overlay (F3), and the screen the game's window is on.
//
// The rate is the game's own: its frames (Swaps) over the last half second, at any rate. Overlays outside the game count
// what the screen shows instead, which is a different number on a VRR screen (a 60 fps frame is shown more than once).
#include "frame_rate_Fri04Dec.h"

#include <array>
#include <mutex>
#include <string>

#include <windows.h>

#include "../../setup/screens_Fri04Dec.h"
#include "game_pace.h"

namespace pdz::framerate
{
  namespace
  {
    std::mutex g_mutex;
    std::array<int64_t, 512> g_at{}; // the newest frames' times (QPC)
    uint64_t g_frames = 0;
    int64_t Now()
    {
      LARGE_INTEGER q;
      QueryPerformanceCounter(&q);
      return q.QuadPart;
    }
    int64_t Frequency()
    {
      static const int64_t f = [] {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        return q.QuadPart;
      }();
      return f;
    }
  } // namespace

  void OnSwap()
  {
    const int64_t now = Now();
    {
      std::lock_guard lock(g_mutex);
      g_at[g_frames++ % g_at.size()] = now;
    }
    // once a second: the screen the window is on (the pacing follows it)
    static int64_t next = 0;
    if (now >= next)
    {
      next = now + Frequency();
      const std::wstring device = pdz::screens::OfGameWindow();
      static std::wstring seen;
      if (!device.empty() && device != seen)
      {
        const bool first = seen.empty();
        seen = device;
        pdz::pace::OnWindowScreen(device, first);
      }
    }
  }

  rex::ui::FrameStats Read()
  {
    rex::ui::FrameStats s;
    std::lock_guard lock(g_mutex);
    const int64_t now = Now(), half = Frequency() / 2;
    int64_t newest = 0, oldest = 0;
    uint64_t n = 0;
    for (uint64_t i = 0; i < g_at.size() && i < g_frames; ++i)
    {
      const int64_t t = g_at[(g_frames - 1 - i) % g_at.size()];
      if (now - t > half)
      {
        break;
      }
      newest = newest ? newest : t;
      oldest = t;
      ++n;
    }
    if (n >= 2 && newest > oldest)
    {
      s.fps = double(n - 1) * double(Frequency()) / double(newest - oldest);
      s.frame_time_ms = 1000.0 / s.fps;
      s.frame_count = g_frames;
    }
    return s;
  }
} // namespace pdz::framerate
