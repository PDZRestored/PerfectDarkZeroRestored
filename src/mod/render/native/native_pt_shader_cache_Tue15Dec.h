// Native renderer, path tracing (Tue 15 Dec 2026, item 6: the 72-second wait at every launch).
//
// The path tracer's programs (native_fx_rt_Tue01Dec.cpp: 5 base, 8 path-tracing, 16 full-path-tracing passes, the NEE cache's
// update) were compiled with DXC one after another on the render thread at their first use, i.e. at the first frame of a
// level, at EVERY launch: 70 to 73 s (median 71.4 s over 80 runs of the night of Mon 14 Dec), then another 8 s of pipeline
// creation by the driver. Nothing was kept.
//
// pdz_pt_shader_cache_Tue15Dec (one switch for all of it):
//   1. Every compiled program is saved in <native cache>\pt_shaders\<key>.dxil. The key is a hash of the program's whole
//      text, the compile arguments and the compiler DLLs (depth20e4::CompileIdentity): a changed shader has another key and
//      is compiled again by itself; an unchanged one is read back in under a millisecond, in a new build too.
//   2. The programs are fetched in the background from the moment the renderer starts (the menus): read from disk, or
//      compiled on up to 4 below-normal threads, each with its own compiler. A pass that is needed before its program is
//      there waits for it (running) or compiles it itself as before (not started).
//   3. Every pipeline the driver makes for these programs is saved too (<key>.pso, ID3D12PipelineState::GetCachedBlob) and
//      handed back to the driver at the next launch (CachedPSO). Its key holds both programs, the root signature, the
//      targets, the GPU and the driver version; the driver itself refuses a blob that is not its own.
// Files are written under a temporary name and renamed. A file that is missing, short, damaged or made for something else
// is ignored and made again; nothing here can fail a pass that would have worked without it. Files not used for 30 days
// go, and the oldest go when the folder passes 256 MB.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <d3d12.h>

namespace pdz::native::ptcache
{
  // pdz_pt_shader_cache_Tue15Dec
  bool On();
  uint64_t Hash(const void *data, size_t size);

  struct Source
  {
    std::string source;
    const char *what = ""; // a literal: its name in the log
  };
  // Once, when the renderer starts with full path tracing on: these programs are read or compiled on worker threads.
  void Prewarm(std::vector<Source> list);

  // (Wed 16 Dec, A1) the background's work is done (or was never started): waits up to max_s seconds. Any thread but the workers.
  bool WaitBackground(double max_s);
  // (Fri 18 Dec, item A: the loading bar) how many of the listed programs are there; the build step (pdz_pt_programs_make_Fri18Dec)
  void Progress(uint32_t &done, uint32_t &listed);
  bool MakeMode();
  // (Fri 18 Dec, item A) the pipelines ever asked for on this PC (their keys), kept beside the cache for the next start
  void NotePso(uint64_t key);
  std::vector<uint64_t> NotedPsos();

  // A program's DXIL: the background's result, the disk cache, or compiled here (and saved). Render thread (the
  // compile path is depth20e4::CompilePixelShader's, as before). False with `errors`: it does not compile.
  bool Dxil(const std::string &source, std::vector<uint8_t> &out, const char *what, std::string &errors);

  // CreateGraphicsPipelineState for one of the path tracer's passes, through the saved pipelines. `root_id`: Hash of
  // the serialized root signature of `d` (0: no cache). Any thread. nullptr: the driver could not make it.
  ID3D12PipelineState *MakePso(ID3D12Device *device, D3D12_GRAPHICS_PIPELINE_STATE_DESC &d, uint64_t root_id, uint32_t pass);

  // One line: where the programs asked for so far came from, and the seconds.
  void LogSummary(const char *group);
} // namespace pdz::native::ptcache
