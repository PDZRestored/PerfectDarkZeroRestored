// (Fri 4 Dec 2026, path tracing part 5) NVIDIA DLSS Ray Reconstruction for full path tracing: it takes the noisy traced
// picture and its guides and gives back a clean one, at the same size or larger. NVIDIA's SDK is not part of this
// repository (CMake: PDZ_DLSS_SDK); without it every function here says "not there" and our own denoiser is used.
#pragma once
#include <cstdint>
#include <d3d12.h>

namespace pdz::native
{
  class NativeDevice;
  namespace dlss
  {
    // The switch is on, path tracing is on, and this PC can do it (found out once, at the first call that needs it).
    bool RrWanted(NativeDevice &dev);
  bool SwitchedOn(); // the switch alone

    struct Inputs
    {
      ID3D12Resource *colour = nullptr, *output = nullptr, *depth = nullptr, *motion = nullptr;
      ID3D12Resource *diffuse_albedo = nullptr, *specular_albedo = nullptr, *normal_roughness = nullptr, *hit_distance = nullptr;
      ID3D12Resource *reflection_motion = nullptr; // how the reflected picture moves (null: worked out from hit_distance and the matrices)
      ID3D12Resource *colour_before_transparency = nullptr; // (Mon 7 Dec) the picture before Rare's see-through layers (null: none)
      ID3D12Resource *follow = nullptr; // (Sat 5 Dec) where the picture should follow faster, 0..1 (null: nowhere)
      uint32_t in_w = 0, in_h = 0, out_w = 0, out_h = 0;
      float jitter[2] = {};
      float world_to_view[16] = {}, view_to_clip[16] = {};
      float frame_ms = 16.0f;
      bool reset = false;
    };
    // Records the evaluation. Inputs in NON_PIXEL_SHADER_RESOURCE, the output in UNORDERED_ACCESS. False: not recorded.
    // The list's descriptor heaps are put back; everything else the list had bound is forgotten (ListStateChanged).
    bool Evaluate(NativeDevice &dev, const Inputs &in);
    // The last evaluation that ran failed, or the feature could not be made: our own denoiser from now on.
    bool Failed();
    // (Wed 9 Dec, safe exit) releases Ray Reconstruction and shuts NGX down; no evaluation after it. GPU idle first.
    void Close();
  } // namespace dlss
} // namespace pdz::native
