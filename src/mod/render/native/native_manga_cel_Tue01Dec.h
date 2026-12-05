// Native renderer: the manga look's Part C, cel lighting inside Rare's own pixel shaders (Tue 1 Dec 2026). OFF unless
// the manga look is on (pdz_manga_look_Tue01Dec) and pdz_manga_cel_lighting_Tue01Dec is 1, or -1 (the default: the
// presets "manga" and "reveal" turn it on). native_manga_cel_Tue01Dec.cpp.
//
// The approach is ported from PerfectDarkZeroReworked's "GameCube look" (rexglue-sdk-v13, commit 46a2a5c, BSD-3-Clause:
// (c) 2026 Tom Clay; portions (c) 2022 Ben Vanik and Xenia project contributors): for 346 known pixel shaders (by the
// same XXH3 microcode hash we use), only the LIGHTING term is banded, so textures stay sharp. They patch their DXBC
// translator; we patch the translated HLSL text (one statement per Xenos ALU op) and compile a separate variant:
//   material combine  albedo * light + additive: light in log2 bands (N per octave, 25 % strength), albedo chroma x1.12,
//                     additive x0.15;                     forward combine: the same;
//   N.L (forward sun / sky, deferred point / spot lights): a soft N-level toon step;
//   forward ambient: hemisphere blend saturated, ambient colour x0.35;  specular exponent terms: 0;
//   material normal decode (reflection / environment only): flat;  parallax UV offset: 0;
//   scene composite: soft-light and flare glow x0.15.
// Our own extension (pdz_manga_cel_sun_Tue01Dec): the sun's N.L in the deferred sun / ambient pass a95c4b61c177a282.
//
// Off = untouched: the draw path makes one bool test (the master switch) and nothing else; no variant is built, no file
// read or written, no key changes. On: a listed shader is replaced, for the draw only, by a clone that keeps the real
// hash (hash-keyed features still work) and carries a non-zero `variant_salt`: its PSO key is hash ^ salt, it is never
// recorded in the PSO store (pso_recipes.bin / pso.lib), its 7e3 / 20e4 variants are keyed apart, and its DXIL is
// cached in <shader dir>\manga_Tue01Dec\<hash>_<salt>_<XXH3 of source>.dxil. The base shader's files are never written.
#pragma once

#include <cstdint>

namespace pdz::native
{
  struct NativeShader;
}

namespace pdz::native::manga
{
  // Cel lighting is wanted now (the master switch on, and the cel switch 1 or -1 = the preset's).
  bool CelOn();
  // (Wed 2 Dec) one log line at each pdz_mark: the clones seen / ready so far (0 / 0 while every look and effect is
  // off) and the switches that make them. Counters read from another thread: a log line only.
  void ReportAtMark_Wed02Dec();
  // The cel variant of pixel shader `ps` for this draw, or `ps` itself (not listed, not ready yet, patch failed). The
  // first request of a listed shader builds its patched source and hands the compile to the shader-prepare workers
  // (or reads the disk cache); the draws keep the stock shader until it is ready. Render thread.
  const NativeShader *CelVariant(const NativeShader *ps);
  // (Tue 1 Dec, round 2) The same with the round-2 parts: the view model's bypass of the cel sites (per pixel, by
  // depth) and, for `id_draw`, the object-id output (SV_Target7). `ps` itself when nothing applies or it is not ready.
  // `fx` (Tue 1 Dec effects lab, the sun / ambient shader only): 1 = ambient occlusion, 2 = contact shadows, read
  // from table slot 31 (native_fx_Tue01Dec.h).
  // (overnight C4) `effect`: the clone also writes Comic's effect mask (render target 6: coverage, brightness).
  // (Wed 2 Dec) character: the draw is a character's (a skinned vertex shader): Comic bands characters and the world
  // separately (pdz_manga_cel_bands_char_Wed02Dec / _world_Wed02Dec).
  // flash_site: the draw comes from one of Rare's two flash call sites (the particle path 825F1260, the mesh flash
  // 82710E30): only those draws get Comic's flash steps (the same pixel shaders also draw ordinary surfaces).
  const NativeShader *DrawVariant(const NativeShader *ps, bool id_draw, uint8_t fx = 0, bool effect = false,
                                  bool character = false, bool flash_site = false);
  // pdz_manga_cel_probe_Tue01Dec (diagnostic): every draw's pixel shader counted; a summary every 10 s.
  bool CelProbeOn();
  void CelProbe(const NativeShader *ps);
} // namespace pdz::native::manga
