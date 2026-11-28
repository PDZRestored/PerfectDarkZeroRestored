// Fri 27 Nov (day job): pdz_spike_probe_log (Debug, off): the host time of each of the mod's per-frame pieces (the
// sound modules' ticks, the cutscene smoothing, ...), one line for every call over pdz_spike_probe_ms and every 10 s
// the largest per piece. With the switch off a piece costs one cvar read more.
#pragma once
#include <cstdint>

namespace pdz::spike
{
  bool On();
  int64_t Now();                                 // QueryPerformanceCounter ticks
  void Done(const char *name, int64_t started);  // (any thread)

  struct Scope
  {
    const char *name;
    int64_t t0;
    explicit Scope(const char *n) : name(n), t0(On() ? Now() : 0) {}
    ~Scope()
    {
      if (t0)
        Done(name, t0);
    }
  };
} // namespace pdz::spike
