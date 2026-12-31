// (Sat 5 Dec 2026, path tracing part 5) NVIDIA Reflex and DLSS Frame Generation for full path tracing, through NVIDIA's
// Streamline. NVIDIA's files are not part of this repository (CMake: PDZ_STREAMLINE_SDK, headers only; the DLLs are read
// from beside the game). Without them, with path tracing off, or on a PC that can't: nothing here runs and the game
// presents as it always has.
//
// Reflex only makes the game start its next frame a little later when the graphics card is behind: nothing the game
// reads or works out changes. Frame generation makes pictures between the game's own from the finished picture without
// its HUD, its depth and its motion; the HUD is laid over them by NVIDIA's library and is never made up.
#pragma once
#include <cstdint>
#include <d3d12.h>

namespace pdz::native
{
  class NativeDevice;
  struct HostSurface;
  namespace streamline
  {
    // App setup, before the graphics device exists (path tracing on, NVIDIA's DLLs beside the game).
    void Install();
    // (Wed 9 Dec, safe exit) slShutdown with the GPU idle and no presents (the device-closing hook's own step).
    void Close();

    // Game thread: just before the game reads its frame clock (Reflex's wait), and after it (the frame's clock names it).
    void FrameStart();
    void FrameClock(int64_t clock_ns);
    void GameDone(int64_t clock_ns); // the game has handed the frame over for drawing

    bool FrameGenWanted(); // its inputs are needed this frame

    // Render thread, in command order: the traced scene's depth and motion (kept until the frame's output is made).
    struct Scene
    {
      ID3D12Resource *depth = nullptr, *motion = nullptr; // readable by pixel and other shaders
      uint32_t w = 0, h = 0;
      float world_to_view[16] = {}, view_to_clip[16] = {}; // row vectors
      float jitter[2] = {};
      bool reset = false;
    };
    void NoteScene(NativeDevice &dev, const Scene &scene);
    // Right after the scene's copy to the back buffer, before the first HUD draw.
    void NotePicture(NativeDevice &dev, HostSurface *target);
    // With the frame's output: the same picture without its HUD, through the same output pass.
    struct Plain
    {
      ID3D12Resource *output = nullptr; // in UNORDERED_ACCESS
      D3D12_CPU_DESCRIPTOR_HANDLE src{};
    };
    bool ShowPlain(NativeDevice &dev, uint32_t w, uint32_t h, D3D12_CPU_DESCRIPTOR_HANDLE &src); // (testing) shown in place of the finished one
    bool BeginPlain(NativeDevice &dev, uint32_t src_w, uint32_t src_h, uint32_t out_w, uint32_t out_h, Plain &plain);
    void EndPlain(NativeDevice &dev, int64_t clock_ns, bool ok);
  } // namespace streamline
} // namespace pdz::native
