// Native renderer: the effects lab (Tue 1 Dec 2026). Every effect is OFF by default, each on its own
// switch; with all of them off nothing here runs (one bool test per sun / ambient draw and per scene copy, no texture,
// no pass, no shader clone) and the picture is Rare's. native_fx_Tue01Dec.cpp.
//
// Light-pass effects (screen space, before Rare's sun / ambient draw a95c4b61c177a282, the first draw into the light
// pre-pass buffer):
//   pdz_fx_ao_Tue01Dec               ambient occlusion from the G-buffer depth and normals (GTAO-style horizon samples,
//                                    blurred), multiplied into ONLY the ambient (hemisphere) term of Rare's sun /
//                                    ambient shader: direct sun, local lights, emissives and fog are untouched;
//   pdz_fx_contact_shadows_Tue01Dec  short screen-space shadow rays towards the sun, multiplied into ONLY the sun's
//                                    visibility (the G-buffer RT0.x Rare's shadow mask wrote).
// Both reach the shader through one clone of it (manga::DrawVariant: "fx" sites) that reads our RG8 texture at the
// table's slot 31 (space 0, never used by that shader).
// Post effects (at Rare's scene copy into the back buffer, before the HUD): pdz_fx_ssr_Tue01Dec (screen-space
// reflections on glossy surfaces: Rare's G-buffer exponent), and the debug views.
#pragma once

#include <cstdint>
#include <d3d12.h>

#include "../shadow_record.h"
#include "native_device.h"
#include "native_surfaces.h"
#include "native_textures.h"

namespace pdz::native::fx
{
  constexpr uint64_t kAmbientShader = 0xA95C4B61C177A282ull;
  constexpr uint32_t kLightPassSlot = 31; // the sun / ambient clone's table slot (space 0) for our texture

  // Any effect of the lab is on (the draw path's test).
  bool On();
  // The texture a clone's slot 31 reads: the AO / contact texture (flags 1 / 2).
  D3D12_CPU_DESCRIPTOR_HANDLE SlotSrv(uint8_t fx_flags);
  // The sun / ambient clone's sites: bit 0 = ambient occlusion, bit 1 = contact shadows (0 = no clone needed).
  uint8_t LightPassFlags();
  // Right before Rare's sun / ambient draw (ps a95c4b61) is recorded: the AO / contact pass into our texture, from
  // the draw's own depth (fetch slot 2) and G-buffer normal (slot 0) and its constants c0 (depth) and c2 (the sun's
  // view-space direction). The list's pipeline / targets are then ours (the caller's draw binds its own after).
  void BeforeAmbientDraw(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be);
  // The texture the clone reads at slot 31 (a staging SRV; ptr 0 when nothing was made this frame: the clone then
  // reads a null view = 0, so the caller only uses the clone when this is valid).
  D3D12_CPU_DESCRIPTOR_HANDLE LightPassSrv();
  // At Rare's scene copy (manga::kSceneCopyCaller), after the manga look's passes: SSR and the debug views.
  void AfterSceneCopy(NativeDevice &dev, HostSurface *target);
} // namespace pdz::native::fx
