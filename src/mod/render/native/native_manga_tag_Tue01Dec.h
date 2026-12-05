// Native renderer: the manga look round 2 (Tue 1 Dec 2026), the per-object tag of each draw. One bool test per mesh
// call unless the manga look is on (pdz_manga_look_Tue01Dec).
//
// Rare draws every model through one mesh drawer, sub_82710CC0 (r3 = the model, r6 = the drawable instance: the frame
// trace of 1 Dec saw 39 models and 272 instances in a Nightclub frame; characters, props, the gun and the hands each
// have their own). Our hook of it (transparency_water.cpp) sets a tag for the D3D draws it makes (same guest thread,
// inside the call): 14 bits of a hash of the instance. shadow_record.cpp stores the tag in the draw record's spare 16
// bits (DrawRecord::reserved), so the native renderer has it at the draw (native_manga_Tue01Dec.h SystemWord). Draws
// outside a mesh call (particles, the HUD, some level pieces) carry 0. Bits 14 (alpha-tested) and 15 (character) are
// the renderer's: 15 stays unset (no link from Rare's characters to their instances was found).
#pragma once

#include <cstdint>

struct PPCContext;

namespace pdz::native::manga
{
  // The tag of the draws being recorded now on this guest thread (0 = none).
  extern thread_local uint16_t g_mesh_tag;
  // Wanted: the look is on.
  bool TagsOn();
  // Around Rare's mesh drawer (transparency_water.cpp's hook of sub_82710CC0).
  void MeshCallBegin(PPCContext &ctx, uint8_t *base);
  void MeshCallEnd();
  constexpr uint16_t kTagCharacter = 0x8000;
} // namespace pdz::native::manga
