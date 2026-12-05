// Fri 4 Dec 2026: Rare's two random number generators (sub_82702540, whole numbers; sub_82702860, 0 to 1) keep a table and
// two indexes each and have no lock, but the game's main thread and its render thread both call them (the vision modes).
// Two calls at once can take the second one's index past the end it stops at (it only tests for exactly 0): it then writes
// down through memory, over the first one's indexes, and the next whole number is read from far outside the table (a crash
// report from Trinity Infiltration: a guard's idle face). One short lock per generator, around Rare's code only.
#pragma once

#include <atomic>

#include <windows.h>

namespace pdz
{
  struct RandLock
  {
    explicit RandLock(std::atomic_flag &f) : flag(f)
    {
      for (int i = 0; i < 20000; ++i) // bounded: a holder that was stopped can't stop the game
      {
        if (!flag.test_and_set(std::memory_order_acquire))
        {
          held = true;
          return;
        }
        if ((i & 63) == 63)
        {
          SwitchToThread();
        }
        else
        {
          YieldProcessor();
        }
      }
    }
    ~RandLock()
    {
      if (held)
      {
        flag.clear(std::memory_order_release);
      }
    }
    RandLock(const RandLock &) = delete;
    RandLock &operator=(const RandLock &) = delete;

    std::atomic_flag &flag;
    bool held = false;
  };
} // namespace pdz
