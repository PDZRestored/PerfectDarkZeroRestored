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
  // (Thu 3 Dec, full path tracing) the draws being recorded now belong to a room added for the traced scene only:
  // their record carries kTagCaptureOnly (bit 14 of the record's spare word, never set by the tag itself) and the
  // native renderer captures them without drawing a pixel.
  extern thread_local bool g_capture_only;
  constexpr uint16_t kTagCaptureOnly = 0x4000;
  // (Thu 3 Dec, day: full path tracing's static level scene) marks of the draws being recorded now: kTagRoom = a draw
  // of a room's block in Rare's mesh drawer (the level's fixed geometry), kTagScan = and that room is being taken
  // into the static scene this frame. Only recorded while the manga look's own tag is 0 (they share the word).
  extern thread_local uint16_t g_pt_tags;
  constexpr uint16_t kTagRoom = 0x8000, kTagScan = 0x2000;
  // kTagScanOdd: the batch's number is odd (a batch is marked every frame until the renderer has it; the renderer
  // tells its repeats from the next batch by this bit)
  constexpr uint16_t kTagScanOdd = 0x1000;
  // (Thu 3 Dec, day: Rare's model objects, pt_objects_Thu03Dec.cpp) the object whose draws are being recorded now
  // (the record's pt_info word): bits 0-11 its pool slot + 1 (0 = none), bits 24-31 its change number, and:
  // kObjSkip = it does not move and the renderer has it in the static scene, kObjScan = it does not move: take it,
  // kObjPlayer = the player's own body in first person (capture only; rays from the eye do not see it).
  extern thread_local uint32_t g_pt_object;
  // (Sat 5 Dec, testing) the model the mesh drawer is drawing now (bit 0: the level's own model), for the frame census
  extern thread_local uint32_t g_census_model; // (Wed 16 Dec, B5) bit 3 (8): the part is one of Rare's breakable panes
  constexpr uint32_t kObjSkip = 0x10000, kObjScan = 0x20000, kObjPlayer = 0x40000;
  // kObjHidden = one of Rare's shadow casters that its own view does not draw (behind the camera, off the picture):
  // drawn for the traced scene only (capture only), an ordinary opaque object there
  constexpr uint32_t kObjHidden = 0x80000;
} // namespace pdz::native::manga
