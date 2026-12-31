// Mon 7 Dec, track A chunk 3 (pdz_pt_glass_slots_Mon07Dec): what the glass log found the tracer did not read.
// kPtGlowConst: per material-pass program (sorted) that adds a CONSTANT colour unlit, Rare's c[a] x c[b] (no texture, not
// times the light buffer): "rA = c[a]; rB.xyz = rA.xyz * c[b].xyz + rB.xyz", rB added after the lit colour. Found by
// scripts\const_glow_scan_Mon07Dec.py (the job's folder) over every material program of the coverage census (7 of 283),
// among them the Nightclub's front windows (2358E6F4: c8 x c9 = 0.054 0.084 0.101, a dim blue, read in Rare's draw).
#pragma once
#include <cstdint>
namespace pdz::native::pt
{
  struct GlowConst
  {
    uint64_t hash;
    uint8_t a, b;
  };
  inline constexpr GlowConst kPtGlowConst[] = {
      {0x2358e6f4715f8302ull, 8, 9}, // Nightclub: the front windows
      {0x2c167e5e56bacddcull, 8, 9}, // Mansion
      {0x6f6948cc6c24f822ull, 7, 8}, // levels 5, 11
      {0x72f7e1acd0d1fb7eull, 7, 8}, // level 6
      {0xa81b58edea6922d3ull, 7, 8}, // Mansion, level 6
      {0xae258fd2a2e199b6ull, 7, 8}, // Nightclub, Subway, levels 7, 8
      {0xbb5155571b2c9c0bull, 8, 9}, // 12 levels
  };
} // namespace pdz::native::pt
