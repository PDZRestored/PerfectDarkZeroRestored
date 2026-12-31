// Native renderer: the effects lab (Tue 1 Dec 2026), "90s CG" first. Every effect is OFF by default, each on its own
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
#include <string>
#include <d3d12.h>

#include "../shadow_record.h"
#include "native_device.h"
#include "native_surfaces.h"
#include "native_textures.h"

namespace pdz::native::passes
{
  struct BlitDesc;
}
namespace pdz::native::fx
{
  // (Thu 3 Dec, part 2) the traced planar reflection view of this frame (0 = none: Rare's own view is used)
  D3D12_CPU_DESCRIPTOR_HANDLE PlanarView(uint64_t frame);
  uint64_t PlanarAge(uint64_t frame); // (Mon 7 Dec, testing) frames since the traced planar view was made (~0: never)
  void PlanarWanted(uint64_t frame);  // (Mon 7 Dec) a water draw the pixel trace did not take reads the planar view this frame
  bool WaterReady(uint64_t frame, float w, float h); // (part 5) Rare's water traced pixel by pixel (w, h: the draw's viewport)
  void WaterReadyWhy(uint64_t &wt_frame, uint32_t &nw, uint32_t &nh, uint32_t &ww, uint32_t &wh); // (Thu 10 Dec night, testing)
  D3D12_CPU_DESCRIPTOR_HANDLE WaterView();
  // (Thu 10 Dec, the owner 12:57) Rare's adapted luminance: the texture Rare's tone map (EDCCE21F) reads in its slot 2
  void NoteRareLa(NativeDevice &dev, HostTexture *t, uint64_t frame);
  void NoteRareLaUv(float u, float v);
  void WaterReset(NativeDevice &dev);
  D3D12_CPU_DESCRIPTOR_HANDLE WaterBegin(NativeDevice &dev);
  // (Mon 7 Dec, TRACK B, pdz_pt_water_mask_Mon07Dec) after WaterBegin: the depth target that marks this draw's pixels (no handle: none)
  D3D12_CPU_DESCRIPTOR_HANDLE WaterMaskBegin(NativeDevice &dev, DXGI_FORMAT format, bool depth_tested);
  void WaterTrace(NativeDevice &dev, bool waterfall = false, bool through = false, bool fresnel = false, bool bare = false, bool whole_ripple = false); // (through: pdz_pt_water_through_Fri11Dec; fresnel: pdz_pt_water_fresnel_Fri11Dec)
  // (Fri 4 Dec, part 4) was this frame's (or the last one's) picture path traced? Not in menus or in split screen
  bool PathTraced(uint64_t frame);
  constexpr uint64_t kAmbientShader = 0xA95C4B61C177A282ull;
  // (Fri 4 Dec, part 5) the same program with the sun's colour through a moving pattern (Datacore past its first round
  // door, River, Trinity): a level's directional light with a projected picture
  constexpr uint64_t kAmbientPatternShader = 0xEF56EE41A2906E05ull;
  inline bool IsAmbientShader(uint64_t h) { return h == kAmbientShader || h == kAmbientPatternShader; }
  constexpr uint32_t kLightPassSlot = 31; // the sun / ambient clone's table slot (space 0) for our texture

  // Any effect of the lab is on (the draw path's test).
  bool On();
  // An RT effect was on at start (the root signature's stream-output flag) / an RT effect wants the scene now.
  bool RtAtStart();
  bool SgiOn(); // (Wed 2 Dec) the late-90s SGI style (pdz_fx_sgi_Wed02Dec, or the old pdz_fx_cg90_Tue01Dec)
  // (styles, Tue 1 Dec) the cg90 preset's specular boost is wanted (shader clones of the light passes, flag 8).
  bool SpecBoostOn();
  bool RtCapture();
  // Rare's deferred local-light shaders (point / spot volumes into the light buffer).
  bool IsLightShader(uint64_t hash);
  // Right before such a light draw: its visibility traced (pdz_fx_rt_local_shadows_Tue01Dec, the frame's first N
  // lights); LightDrawFlags() then says whether this draw takes the clone that multiplies by it (4) or not (0).
  void BeforeLightDraw(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be);
  uint8_t LightDrawFlags();
  // The texture a clone's slot 31 reads: the AO / contact texture (flags 1 / 2) or the light's visibility (flag 4).
  D3D12_CPU_DESCRIPTOR_HANDLE SlotSrv(uint8_t fx_flags);
  // A scene depth resolve (native_surfaces.cpp): the last one of the frame is the final depth (forward surfaces in it).
  bool FineMotion(); // path tracing with DLSS (known at the game's start): the motion picture is kept in 16 bits
  bool FineNormals(); // path tracing (known at the game's start): the surfaces' directions are kept in 16 bits too
  // the game copies its directions out: ours goes to the same place at full precision (copy: that very copy)
  void OnNormalResolve(NativeDevice &dev, const HostTexture &dst, uint32_t address, const passes::BlitDesc &copy);
  void OnMotionResolve(NativeDevice &dev, HostSurface &src); // Rare's per-pixel motion of the frame is complete
  void OnDepthResolve(NativeDevice &dev, HostTexture &dst, const FetchDecoded &dst_fetch);
  // The sun / ambient clone's sites: bit 0 = ambient occlusion, bit 1 = contact shadows (0 = no clone needed).
  uint8_t LightPassFlags();
  // Right before Rare's sun / ambient draw (ps a95c4b61) is recorded: the AO / contact pass into our texture, from
  // the draw's own depth (fetch slot 2) and G-buffer normal (slot 0) and its constants c0 (depth) and c2 (the sun's
  // view-space direction). The list's pipeline / targets are then ours (the caller's draw binds its own after).
  void BeforeAmbientDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be);
  // (Sat 19 Dec, snap aim) Rare's depth under the game thread's points, at the main view's sun / ambient draw (snap_aim_Sat19Dec.h)
  void SnapAimDepth(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be);
  // (Sat 19 Dec, cover round A) Rare's depth at the crosshair (a small area at the middle), for the pop-out's aim point (cover4_Tue01Dec.cpp)
  void CoverCrosshairDepth(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be);
  // The texture the clone reads at slot 31 (a staging SRV; ptr 0 when nothing was made this frame: the clone then
  // reads a null view = 0, so the caller only uses the clone when this is valid).
  D3D12_CPU_DESCRIPTOR_HANDLE LightPassSrv();
  // (Wed 2 Dec) path tracing: 0x20 when this frame's bounce is ready for the sun / ambient draw (its clone adds it to
  // the ambient term from table slot 30), and its view.
  uint8_t BounceFlags();
  std::string PtDiag(); // (diagnostic)
  // (styles fix) the scene / depth-surface scale for a pass's constants (defined in the .cpp)
  void SceneScale(float *out, bool depth_layout);
  D3D12_CPU_DESCRIPTOR_HANDLE BounceSrv();
  bool GunTraced(uint64_t frame); // (Sat 5 Dec) the first-person gun's surface is traced in this frame
  // (Step 3, full) 0x40 for a local light's draw while the photo mode's light replaces Rare's (its colour dropped,
  // its specular kept)
  uint8_t PhotoLightFlags();
  // At Rare's scene copy (manga::kSceneCopyCaller), after the manga look's passes: SSR and the debug views.
  void AfterSceneCopy(NativeDevice &dev, HostSurface *target);
  // (Fri 4 Dec) before a draw of Rare's picture passes that reads the scene buffer (0x82600EB4)
  // (part 5) DLSS upscaling: the host scale the next frame's scene is drawn at (0 = as ever). At the frame's end.
  float NextSceneScale(uint64_t frame);
  // While a frame's scene is drawn for DLSS: how far it is shifted, in pixels of its size (right, down). Render only:
  // the game's camera, aim and everything it reads stay as they are.
  bool SceneJitter(float out[2]);
  // The textures' level of detail while DLSS brings a smaller scene up to size: log2(drawn size / full size), else 0.
  float SceneMipBias();
  void SceneJitterUv(float out[2]); // the same for the tracing passes, in scene uv
  void BeforeScenePost(NativeDevice &dev, const shadow::DrawRecord &r);
  void BeforeVisionPass(NativeDevice &dev, const shadow::DrawRecord &r); // (Sat 5 Dec) Rare's vision filter reads the scene
  void BeforeSeeThrough(NativeDevice &dev, HostSurface &s); // (Mon 7 Dec) Rare's see-through depth rebuild: the picture before them
  uint32_t SceneBase();
  // (Wed 9 Dec 12:20, TRACK B) the final scene picture's resolve (its EDRAM surface, its rule), as noted when Rare's post passes started
  bool SceneResolve(ColourResolveNote &out);
  // (Wed 16 Dec, B7: pdz_pt_seethrough_light_Wed16Dec) Rare's light picture averaged for its see-through draws: the surface its sun /
  // ambient draw lights (noted), whether a texture is resolved from it, the passes (once a frame; true = the list's state was used),
  // the picture of this frame
  void NoteLightTarget(uint32_t guest, uint64_t frame);
  bool IsLightPicture(uint32_t base, uint64_t frame);
  std::string LightPictureDiag(uint32_t base, uint64_t frame); // (log)
  bool SeeThroughLight(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE light);
  D3D12_CPU_DESCRIPTOR_HANDLE SeeThroughSrv(uint64_t frame);
  // (Tue 22 Dec night, T2 item B, part 2: pdz_pt_layer_guide_Tue22Dec) the picture Rare's blended layers are drawn into once more for
  // Ray Reconstruction's colour guide (cleared at the frame's first; no handle: none), and the white light they are drawn in
  D3D12_CPU_DESCRIPTOR_HANDLE LayerGuideBegin(NativeDevice &dev, uint32_t w, uint32_t h);
  D3D12_CPU_DESCRIPTOR_HANDLE LayerGuideWhite(NativeDevice &dev);
  // (13:20, TRACK B: pdz_pt_rr_particles_Wed09Dec) the layer an effect draw is drawn into once more (cleared at the frame's first); no handle: none
  D3D12_CPU_DESCRIPTOR_HANDLE EffectsLayerBegin(NativeDevice &dev, DXGI_FORMAT format, uint32_t w, uint32_t h); // (Wed 9 Dec, TRACK B) the address of the texture Rare's post passes read the scene's picture from (0: not known)
  // (Wed 9 Dec, TRACK B: pdz_pt_rr_particles_Wed09Dec) the same, from the surface the scene's picture is resolved from, through
  // that resolve's own rule (its exponent scale, its 7e3 / fixed-point clamp), so the copy is in the scene picture's units
  void BeforeSeeThroughResolved(NativeDevice &dev, HostSurface &s, float exp_scale, bool source_7e3, bool source_fixed16);
  void NotePicturePass(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash); // (Sat 5 Dec, testing)
  // (Sat 5 Dec, night, testing) the inset view's light pass: where it is drawn and in what order against the main view's
  void NoteInsetPass(NativeDevice &dev, const shadow::DrawRecord &r, float vx, float vy, float vw, float vh);
  // (Sat 5 Dec, night) the inset view traced (pdz_pt_inset_Sat05Dec): at its sun / ambient draw; true = its light is traced
  // and the state is the inset's until InsetEnd (after its light pass)
  bool InsetBegin(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be, float vx, float vy, float vw,
                  float vh);
  void InsetEnd(NativeDevice &dev);
  bool InsetActive();
  void InsetComposite(NativeDevice &dev); // (stage 2) its light pass is over: its reflections wait for Rare's copy of its picture
  // a colour resolve (Rare copying a surface's area into a texture): the inset's traced reflections go in there
  void OnColourResolve(NativeDevice &dev, HostSurface &src, HostTexture &dst, int32_t sx, int32_t sy, int32_t w, int32_t h, int32_t dst_x,
                       int32_t dst_y, float dst_scale, bool plain);
  void InsetNoteScene(NativeDevice &dev, const HostSurface *s); // the surface the first draw after its light pass draws into
  bool LetterboxLogFrame(NativeDevice &dev); // (Sun 6 Dec, testing) a frame whose draws after Ray Reconstruction are logged
  void InsetNoteTarget(NativeDevice &dev, HostSurface *s); // the colour surface its light pass draws into
  const HostSurface *InsetTargetForLog(); // (testing)
  void NoteInsetFallback(NativeDevice &dev); // (testing) an inset light draw after the traced inset had ended
} // namespace pdz::native::fx
