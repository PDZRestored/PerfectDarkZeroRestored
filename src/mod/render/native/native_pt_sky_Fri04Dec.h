// Native renderer: full path tracing (Fri 4 Dec), Rare's own sky picture as the traced scene's sky.
// Rare draws its sky with three unlit programs, one after the other: the dome, the blended layer over it and the disc
// (the moon or the sun). The same draws are issued again into the sides of a cube map turned to the world's axes, with
// Rare's programs, textures and blending. Rays that leave the traced scene read it. OFF with path tracing off.
#pragma once

#include <cstdint>

#include <d3d12.h>

namespace pdz::native
{
  class NativeDevice;
  struct HostViewport;
}
namespace pdz::native::pt::sky
{
  bool On(); // one test per draw
  // is this one of Rare's sky layers: 1 = the dome, 2 = the blended layer, 3 = the disc (0 = none)
  int Layer(uint64_t ps_hash);
  constexpr uint32_t kMaxFaces = 12; // six sides of the soft cube, then this frame's sides of the sharp one
  struct Face
  {
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    uint32_t size = 0;
    float rows[16] = {}; // the replaced c[7..10] (clip x, y, z, w of a model point)
  };
  // The sides this layer is drawn into now (transitions and clears included: at the frame's first layer). c7: Rare's
  // c[7..10] of the draw, native order. Returns their number (0 = not now).
  uint32_t Begin(NativeDevice &dev, int layer, uint32_t record_sequence, const float c7[16], Face faces[kMaxFaces]);
  DXGI_FORMAT Format();
  void Forget();
  uint32_t Pieces(); // (Sat 5 Dec) pieces of the sky the game drew in a frame (the turn log) // a new level
  // For the traced passes: the sharp and the soft cube (staging descriptors), the constants (x 1 = there is a sky,
  // y the cube's z sign). False: no sky picture.
  bool ForTrace(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE srv[2], float constants[4]);
  D3D12_CPU_DESCRIPTOR_HANDLE NullCube(NativeDevice &dev);
} // namespace pdz::native::pt::sky
