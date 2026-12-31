// Full path tracing: every light of the level, read from the game's own light objects once a frame on the game's
// thread (nothing is written), in world space. The game draws only the lights its camera can see; the traced scene
// needs all of them, the same ones whichever way the camera looks.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace pdz::native::pt::lights
{
  struct Light
  {
    uint32_t id = 0;
    bool spot = false, no_highlight = false, drawn = false, pattern = false;
    float pos[3] = {}, dir[3] = {}, col[3] = {}, fall[4] = {}, reach = 0.0f, layer = 0.0f;
    float m[3][4] = {}; // the projected picture: world position (or direction) to its coordinates
    uint8_t fetch[24] = {};
  };
  // (Sat 5 Dec) a laser tripwire that is on: the game draws it as a line between two points, in this colour
  struct Laser
  {
    float a[3] = {}, b[3] = {}, col[3] = {};
  };
  struct Set
  {
    std::vector<Laser> lasers;
    std::vector<Light> lights;
    uint32_t placed = 0;
  };
  bool On();
  bool Sourceless();
  void Gather(const uint8_t *base);                        // game thread, when the game has built view 0's light list
  std::shared_ptr<const Set> ForDrawing(const uint8_t *base); // the list that belongs to the frame being drawn
} // namespace pdz::native::pt::lights
