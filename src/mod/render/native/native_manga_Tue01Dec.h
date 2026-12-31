// Native renderer: the optional "manga look" (Tue 1 Dec 2026), a homage to the game's early manga-influenced art
// direction. OFF by default (pdz_manga_look_Tue01Dec). native_manga_Tue01Dec.cpp.
//
// Part A, one post pass on the finished 3D picture BEFORE the 2D layer (HUD, text, menus): Rare draws the scene into
// the back buffer with one full-screen copy draw (guest return address 0x826216BC, sub_826215E0); everything 2D is
// drawn after it into the same target. Right after that draw: ink outlines from the scene depth (captured at the
// depth resolves), solid black for the darkest values, dot screentone in the mid shadows, colour bands, saturation,
// then a light sharpen. Part B (material switches, only while the look is on): DXN normal maps read a flat normal,
// and the textured specular exponents (a (shader hash, slot) table) read 0. Shaders and the game's own pipeline /
// shader caches are never changed.
//
// Off: every hook is one bool test (resolves, ambient draws, SRV tables) or one int compare (draws); nothing is
// allocated, compiled or drawn. Resources made while it was on are released at the first copy draw after it went off.
//
// Part C (cel lighting inside Rare's shaders, on with this switch and the presets): native_manga_cel_Tue01Dec.h.
#pragma once

#include <cstdint>
#include <string>
#include <d3d12.h>

#include "../shadow_record.h"
#include "native_device.h"
#include "native_surfaces.h"
#include "native_textures.h"

namespace pdz::native::manga
{
  // Rare's scene-to-back-buffer copy draw (TU3).
  constexpr uint32_t kSceneCopyCaller = 0x826216BCu;

  // The master switch (pdz_manga_look_Tue01Dec).
  bool On();
  // (Wed 2 Dec) the Comic preset: "comic" (its public name) or "xiii" (the internal value the settings window writes)
  inline bool IsComicPreset(const std::string &p) { return p == "xiii" || p == "comic"; }
  // (Part D, Wed 2 Dec) "manga" is Noir (stark black-and-white ink, red the only colour); "noir" and the retired
  // "reveal" / "rareart" are the same
  inline bool IsNoirPreset(const std::string &p) { return p == "manga" || p == "noir" || p == "reveal" || p == "rareart"; }
  // Comic's flat materials and hard sun shadows: Comic and Noir
  inline bool IsFlatPreset(const std::string &p) { return IsComicPreset(p) || IsNoirPreset(p); }
  // pdz_manga_look_log_Tue01Dec (and the master switch): the frame-order / depth / state log.
  bool LogOn();

  // H1: Surfaces::Resolve, after a depth resolve was copied into its mirror (render lock held, in command order).
  // sx..h in guest pixels (the source rect's origin, the destination point, the size copied).
  void OnDepthResolve(NativeDevice &dev, const HostSurface &src, HostTexture &dst, const FetchDecoded &dst_fetch,
                      int32_t sx, int32_t sy, int32_t dx, int32_t dy, int32_t w, int32_t h);

  // H2: after Rare's sun / ambient light draw (pixel shader a95c4b61c177a282, one per view): the view's rect (the
  // draw's host viewport in its target) and Rare's depth-linearising constant c0.
  void OnAmbientDraw(const shadow::DrawRecord &r, const uint8_t *ps_constants, const HostSurface *target,
                     const D3D12_VIEWPORT &viewport, const D3D12_RECT &scissor);

  // H3: right after the copy draw (r.caller == kSceneCopyCaller) was recorded into `target` (the back buffer).
  // Records the look's passes when on (the list's pipeline, root signature and targets are then the pass's own; the
  // next draw binds its state again). When off, releases what an earlier "on" made.
  void AfterSceneCopy(NativeDevice &dev, uint8_t *base, const shadow::DrawRecord &r, HostSurface *target,
                      const D3D12_VIEWPORT &viewport, const D3D12_RECT &scissor);

  // Log only (LogOn): every draw's colour target 0 (guest surface), for the HUD-split order check.
  void NoteDraw(const shadow::DrawRecord &r, uint32_t rt0_guest);
  // (overnight C4) Comic's inked effects: the draw is one of the effect draws (its clone writes the effect mask as
  // render target 6), and the binding of that target for its clones.
  bool EffectDraw(uint32_t caller, const HostSurface *rt0, uint32_t rt_count, uint32_t blendcontrol0);
  void BindFxTarget(NativeDevice &dev, const Surfaces::Bound &bound, uint32_t rt_count);
  // (overnight C4) before a draw: Comic's effect pass once a frame, just before the first non-effect draw after Rare's
  // particles on the back buffer (the HUD)
  void BeforeDraw(const HostSurface *rt0, bool fx_draw);
  // (overnight Tue 1 Dec, C1) pdz_manga_split_log_Tue01Dec: the draw sequence (log only)
  bool SplitLogOn();
  void SplitLogDraw(const shadow::DrawRecord &r, const HostSurface *rt0);

  // Part B. Salt for the per-frame SRV table key: 0 when no material switch is active, else a value per switch set
  // (a mid-frame toggle never reuses a table built under the other state).
  uint64_t MaterialSalt();
  // Part B, for each pixel shader slot while MaterialSalt() != 0: a substitute SRV (staging descriptor) for this
  // slot, or ptr 0 = keep the game's texture. `kind` = 0 Texture2D, 1 Texture3D, 2 Texture2DArray (the table placement
  // the caller uses).
  D3D12_CPU_DESCRIPTOR_HANDLE MaterialSubstitute(NativeDevice &dev, uint64_t ps_hash, uint32_t slot,
                                                 const FetchDecoded &fetch, uint32_t kind, bool skinned);

  // ---- round 2 (Tue 1 Dec): object ids and the view model ----
  // The draw is one the object-id target takes (the look on and wanting ids, the scene's colour target, opaque,
  // depth-tested): the draw then uses the shader clone with the id output (manga::DrawVariant).
  bool IdDraw(const HostSurface *rt0, uint32_t rt_count, uint32_t blendcontrol0, uint32_t depthcontrol);
  // g_Reserved.z for a manga clone's draw: low half = the object id (Rare's drawable instance tag from the record,
  // + 0x4000 when alpha-tested), high half = the view model's depth threshold as this draw's host depth (a half float).
  // (styles) the 90s preset's rim wants the object ids; this frame's id target (none: {}), its size.
  bool FxWantsIds();
  D3D12_CPU_DESCRIPTOR_HANDLE IdsForFx(NativeDevice &dev, uint32_t &w, uint32_t &h);
  uint32_t SystemWord(const shadow::DrawRecord &r, uint8_t manga_flags, float ndc_scale_z, float ndc_offset_z, bool alpha_test,
                      bool skinned);
  // Right before an id draw's Draw call: its targets again with the object-id target as render target 7 (cleared at
  // its first use in a frame). The next draw binds its own targets.
  void BindIdTarget(NativeDevice &dev, const Surfaces::Bound &bound, uint32_t rt_count);
} // namespace pdz::native::manga
