// Fri 27 Nov (day job): see spike_probe_Fri27Nov.h. Made for the stutter every 2 s (the gas cylinder scan walked
// Rare's whole object list every 2 s): every per-frame piece of the mod can be timed to find any other periodic cost.
#include "spike_probe_Fri27Nov.h"

#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

REXCVAR_DEFINE_BOOL(pdz_spike_probe_log, false, "Debug",
                    "Log only (Fri 27 Nov): time each of the mod's per-frame pieces (the sound modules, the cutscene "
                    "smoothing); a line for every call over pdz_spike_probe_ms and every 10 s the largest per piece")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_spike_probe_ms, 0.5, "Debug",
                      "Log only (Fri 27 Nov): pdz_spike_probe_log's line threshold (ms)")
    .range(0.01, 100.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::spike
{
  namespace
  {
    struct Piece
    {
      const char *name = nullptr;
      double max_ms = 0, sum_ms = 0;
      uint64_t calls = 0, over = 0;
    };
    std::mutex g_mu;
    std::array<Piece, 48> g_pieces{};
    int64_t g_freq = 0, g_next = 0;
    uint32_t g_lines = 0;
  } // namespace

  bool On() { return REXCVAR_GET(pdz_spike_probe_log); }
  int64_t Now()
  {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
  }
  void Done(const char *name, int64_t started)
  {
    const int64_t now = Now();
    std::lock_guard lock(g_mu);
    if (!g_freq)
    {
      LARGE_INTEGER f;
      QueryPerformanceFrequency(&f);
      g_freq = f.QuadPart;
      g_next = now + 10 * g_freq;
    }
    const double ms = double(now - started) * 1000.0 / double(g_freq);
    Piece *p = nullptr;
    for (Piece &q : g_pieces)
      if (q.name == name || !q.name)
      {
        p = &q;
        break;
      }
    if (!p)
      return;
    p->name = name;
    p->max_ms = ms > p->max_ms ? ms : p->max_ms;
    p->sum_ms += ms, ++p->calls;
    if (ms > REXCVAR_GET(pdz_spike_probe_ms))
    {
      ++p->over;
      if (g_lines < 2000)
      {
        ++g_lines;
        REXLOG_INFO("pdz_spike_probe: {} took {:.3f} ms", name, ms);
      }
    }
    if (now >= g_next)
    {
      g_next = now + 10 * g_freq;
      std::string s;
      for (Piece &q : g_pieces)
        if (q.name && q.calls)
        {
          s += fmt::format(" | {} max {:.3f} mean {:.4f} ms ({} calls, {} over)", q.name, q.max_ms, q.sum_ms / double(q.calls),
                           q.calls, q.over);
          q.max_ms = q.sum_ms = 0, q.calls = q.over = 0;
        }
      REXLOG_INFO("pdz_spike_probe: last 10 s:{}", s);
    }
  }
} // namespace pdz::spike
