// Mon 21 Dec (snow job, Part 3): Rare's live snow flakes for the path tracer (pdz_pt_snow_traced_Mon21Dec, OFF).
// rare_snow_Mon21Dec.cpp reads them from Rare's own particle buffers at his draw; nothing is simulated here.
#pragma once
#include <cstdint>
#include <vector>

namespace pdz::snow
{
  struct Flake
  {
    float at[3];   // world place now (+0)
    float last[3]; // world place at the last tick (+12)
    float size;    // Rare's size now (his size at birth -> his size at the end, by age)
    float age;     // 0..1 of its life
  };
  // pdz_pt_snow_traced_Mon21Dec
  bool TracedOn();
  // The newest set of live flakes (read at Rare's draw of this game frame). Returns a number that changes with each new
  // set; 0 = Rare's snow is not running (out is emptied).
  uint32_t Flakes(std::vector<Flake> &out);
  // The renderer: the traced flakes are in this frame's picture. Rare's drawn snow is left out only while this keeps
  // coming (so a frame the tracer cannot draw them in still has his).
  void TracedShown();
} // namespace pdz::snow
