// Native renderer: the manga look's Part C, cel lighting (native_manga_cel_Tue01Dec.h). OFF by default.
//
// The site rules and the formulas are ported from PerfectDarkZeroReworked (rexglue-sdk-v13, commit 46a2a5c):
// include/rex/graphics/pdz_stylized.h (which instruction of which shader), pdz_stylized_dxbc.h (EmitPdzLightingBands,
// EmitPdzStylizedVector, EmitPdzStylizedSpecular) and src/graphics/pipeline/shader/dxbc_translator_alu.cpp (the chroma
// boost and the x0.15 terms), re-expressed as text patches of our translator's HLSL. Those files are:
//
//   Copyright (c) 2026, Tom Clay <tomc@tctechstuff.com>
//   Portions of this software are derived from the Xenia project:
//   Copyright (c) 2022, Ben Vanik and Xenia project contributors
//   All rights reserved.
//   BSD-3-Clause; the full notice is in native_manga_cel_tables_Tue01Dec.h and licenses/perfectdarkzeroreworked/LICENSE.
//
// Everything else here (the text patcher, the variant cache, the switches, the probe, the sun extension) is ours.
//
// Each Xenos ALU operation is one HLSL statement on its own line in our translator's output, so a ucode site of the
// reference is one whole line here. Every site is matched by its exact text (destination, mask, operation, source
// registers), and the count the reference implies must hold (1 for each site, 0 or 1 for the specular exponents); any
// mismatch keeps the stock shader (logged once). Sites (r<n> as in the inventory):
//   material  "r1.xyz = r1.xyz * r0.xyz + r<add>.xyz;"   -> MangaCombine (bands the light r0, chroma, additive x0.15)
//             "r<n>.xy = r<n>.xy * cl0.?? + -cl0.??;"     -> + "r<n>.xy = 0.0;" (Rare's z rebuild gives (0, 0, 1))
//             parallax "r5.xy = r2.?? * r2.?? + r5.xy;"   -> removed (no UV offset)
//             normal list: "ps = exp2(..)" stored to r5.w -> "ps = 0.0;"
//   forward   "r8.xyz = r8.xyz * r9.xyz + r10.xyz;"       -> MangaCombine
//             "r1.w = r1.w * c0|c1.? + same;"              -> + saturate
//             "r1.xyz = (-)r1.? * c[25].xyz + r1.xyz;"     -> + x0.35
//             "r12.z = saturate(dot(r2.xyz, r12.xyz));"   -> + MangaStep
//             "r6.zw = saturate(dot(r2.xyz, c[28].xyz));" -> + MangaStep
//             exp2 stored to r12.y / r0.w                  -> "ps = 0.0;"
//   local     "r0.w = saturate(dot(r3.xyz, r2.xyz));"     -> + MangaStep; exp2 stored to r1.w -> "ps = 0.0;"
//   composite "r0.xyz = r0.xyz + r1.xyz;"                 -> r1 x0.15 (80x60 soft light)
//             "oC0.? = r2.? * cl3.? + r0.?;"              -> r2 x0.15 (160x120 flare)
//   sun (ours, pdz_manga_cel_sun_Tue01Dec) a95c4b61c177a282: "r4.xyz = r4.xyz * r0.www + r0.xyz;" (sun colour x N.L +
//             ambient) -> N.L through MangaStep. r0.w keeps the smooth N.L for Rare's specular normalisation after it.
#include "native_manga_cel_Tue01Dec.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <regex>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hash.h> // XXH3_64bits: the on-disk variant cache key
#include <rex/logging.h>

#include "native_depth20e4.h" // CompilePixelShader / IsSignedDxil / SaveCacheFile / ahead: the variants' compiler
#include "native_manga_cel_tables_Tue01Dec.h"
#include "native_manga_Tue01Dec.h" // IsComicPreset
#include "native_shaders.h"

REXCVAR_DECLARE(bool, pdz_manga_look_Tue01Dec);
REXCVAR_DECLARE(std::string, pdz_manga_preset_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_manga_look_log_Tue01Dec);

REXCVAR_DEFINE_INT32(pdz_manga_cel_lighting_Tue01Dec, -1, "Render",
                     "Manga look: cel lighting inside Rare's own shaders (only the lighting is banded, textures stay "
                     "sharp; ported from PerfectDarkZeroReworked's GameCube look). Only while the manga look is on. "
                     "-1 = the preset's (on in every preset), 0 = off, 1 = on. The first use of each "
                     "shader compiles a variant on the shader-prepare workers (the stock shader is drawn until it is "
                     "ready; cached on disk after that)")
    .range(-1, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_manga_cel_bands_Tue01Dec, -1, "Render",
                     "Manga look, cel lighting: light steps per octave and N.L levels (2..8; 3 = the reference); -1 = "
                     "the preset's (3)")
    .range(-1, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 2 Dec, Part 6) Comic: characters and the world banded separately. The reference look shaded characters in two
// tones (lit / unlit, a hard edge where the surface turns from the light) and left the world's lighting smooth: the
// comic feel came from the outlines and the ink.
REXCVAR_DEFINE_INT32(pdz_manga_cel_bands_char_Wed02Dec, -1, "Render",
                     "Comic look: light tones on characters (2 = lit / unlit with a hard edge, up to 8; 0 = Rare's smooth "
                     "lighting); -1 = the preset's (Comic 2; the other presets pdz_manga_cel_bands_Tue01Dec)")
    .range(-1, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_manga_cel_bands_world_Wed02Dec, -1, "Render",
                     "Comic look: light tones on the world (0 = Rare's normal smooth lighting, 2-8 = stepped); -1 = the "
                     "preset's (Comic 0; the other presets pdz_manga_cel_bands_Tue01Dec)")
    .range(-1, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 2 Dec, Part 6) Comic: Rare's muzzle flashes, sparks and fire sprites flattened into hard colour steps. Found
// with the split log on a frozen shot (Nightclub, shotgun and pistol): the first-person flash and its sparks are
// Rare's particle draws (caller 825F1260) with pixel shaders 89234B6DE1ED46CC / 041B3BEF1C5AACEB (about 100 draws a
// shot), plus a mesh flash (caller 82710E30, 213F58F0D6D315A9, about 20 draws). The same shaders draw other sparks,
// fire and explosion sprites. Their shape, size and timing stay Rare's.
REXCVAR_DEFINE_DOUBLE(pdz_manga_char_shadow_Wed02Dec, -1.0, "Render",
                      "Comic look: the least light on a character's shadow side, so it is a darker version of the surface "
                      "colour (never solid black, never black skin); in Rare's light units, 0 = none, -1 = the preset's "
                      "(Comic 0.14)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_manga_flash_steps_Wed02Dec, -1, "Render",
                     "Comic look: muzzle flashes, sparks and fire sprites in 2-3 hard colour steps from their own hue "
                     "(a white-hot core, yellow, orange) with hard edges, Rare's shapes, sizes and timing kept. -1 = the "
                     "preset's (Comic on), 0 = off, 1 = on")
    .range(-1, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_shadow_dark_Tue01Dec, -1.0, "Render",
                      "Manga look (overnight Tue 1 Dec): the sun's cast shadows hard-edged and this much darker, 0..1 "
                      "(the shadow side of the sun's light and the ambient there); -1 = the preset's (Comic 0.45, others "
                      "Rare's soft shadow)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_shadow_ink_Tue01Dec, 0.0, "Render",
                      "Manga look (overnight Tue 1 Dec): an ink line along the sun's cast-shadow edges, 0..1 (0 = off)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_manga_cel_sun_Tue01Dec, true, "Render",
                    "Manga look, cel lighting: also step the sun's N.L in Rare's deferred sun / ambient light pass "
                    "(a95c4b61; not in the reference's lists). Only while cel lighting is on")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_manga_cel_viewmodel_Tue01Dec, false, "Render",
                    "Manga look round 2 (Tue 1 Dec): cel lighting also on the first-person view model (Jo's arms and "
                    "gun: the pixels nearer than pdz_manga_viewmodel_cm_Tue01Dec). false = the view model keeps Rare's own "
                    "lighting, shine and reflections inside the cel-lit material and forward shaders (it went near-black "
                    "in round 1); it still gets the ink lines")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_toon_spec_Tue01Dec, -1.0, "Render",
                      "Manga look (styles, Tue 1 Dec): toon highlights: Rare's own specular cut into crisp white shapes "
                      "with a flat bright top, in the light passes (only with cel lighting on). -1 = the preset's "
                      "(manga 1.8, original 2.4, comic off), 0 = off (cel lighting drops the specular), > 0 = brightness")
    .range(-1.0, 4.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_toon_spec_threshold_Tue01Dec, -1.0, "Render",
                      "Manga look (styles): where the toon highlight's edge sits on Rare's specular (0..1; lower = bigger "
                      "shapes); -1 = the preset's (manga 0.48, original 0.42)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_glow_Tue01Dec, 1.0, "Render",
                      "Manga look (styles): Rare's glow (lamps, lanterns, screens: the composite passes' glow) under the "
                      "look, 0..1. 1 = Rare's (default: the glow survives every preset); the round-1 reference used 0.15")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(double, pdz_fx_cg90_spec_boost_Tue01Dec);
REXCVAR_DECLARE(double, pdz_fx_cg90_spec_tightness_Tue01Dec);
REXCVAR_DEFINE_BOOL(pdz_manga_cel_probe_Tue01Dec, false, "Debug",
                    "Manga look, cel lighting (testing): count every draw's pixel shader while cel lighting is on and "
                    "log the coverage of the patched shaders every 10 s")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::manga
{
  namespace
  {
    namespace T = cel_tables;

    constexpr uint64_t kSunShader = 0xA95C4B61C177A282ull; // Rare's deferred sun / ambient light pass (our extension)
    constexpr uint64_t kSunPatternShader = 0xEF56EE41A2906E05ull; // (part 5) the same with a moving pattern on the sun
    constexpr uint64_t kSaltBase = 0x6D616E6761434C00ull;  // "mangaCL"

    template <size_t N>
    bool In(const uint64_t (&list)[N], uint64_t h)
    {
      return std::binary_search(std::begin(list), std::end(list), h);
    }

    const T::MaterialProgram *Material(uint64_t h)
    {
      const auto it = std::lower_bound(std::begin(T::kMaterialPrograms), std::end(T::kMaterialPrograms), h,
                                       [](const T::MaterialProgram &m, uint64_t v) { return m.hash < v; });
      return it != std::end(T::kMaterialPrograms) && it->hash == h ? &*it : nullptr;
    }

    enum Kind : uint32_t
    {
      kNone = 0,
      kMaterial = 1,
      kForward = 2,
      kLocal = 4,
      kComposite = 8,
      kSun = 16,
    };

    uint32_t KindOf(uint64_t h, bool sun)
    {
      uint32_t k = 0;
      k |= Material(h) ? kMaterial : 0u;
      k |= In(T::kForwardShaders, h) ? kForward : 0u;
      k |= In(T::kLocalLightShaders, h) ? kLocal : 0u;
      k |= In(T::kCompositeShaders, h) ? kComposite : 0u;
      k |= (sun && h == kSunShader) ? kSun : 0u;
      return k;
    }

    // (Wed 2 Dec) the flash / spark / fire sprite shaders Comic steps
    bool FlashShader(uint64_t h)
    {
      return h == 0x89234B6DE1ED46CCull || h == 0x041B3BEF1C5AACEBull || h == 0x213F58F0D6D315A9ull;
    }
    bool FlashOn()
    {
      // (Wed 2 Dec fix) only while the look itself is on: the preset alone (Comic chosen, the look switched off, an
      // effects-lab style on) stepped Rare's flashes and sparks
      if (!REXCVAR_GET(pdz_manga_look_Tue01Dec))
      {
        return false;
      }
      const int32_t v = REXCVAR_GET(pdz_manga_flash_steps_Wed02Dec);
      return v < 0 ? IsComicPreset(REXCVAR_GET(pdz_manga_preset_Tue01Dec)) : v == 1;
    }
    // the steps, put in front of the shader's alpha test (its colour and alpha are final there)
    std::string FlashSteps(const std::string &src, int &count)
    {
      // (the brightness that shows is the colour times its alpha: a sprite's soft fringe is dim even where its colour
      // is bright; the first pass stepped the colour alone and a whole flash went white)
      static const char *kSteps =
          "{ float pdzA = saturate(oC0.w); float pdzL = max(max(oC0.x, oC0.y), oC0.z); float pdzE = pdzL * pdzA; "
          "float3 pdzH = oC0.xyz / max(pdzL, 1e-4); "
          "float3 pdzC = pdzE >= 0.9 ? float3(1.0, 0.97, 0.86) "
          ": pdzE >= 0.4 ? lerp(pdzH, float3(1.0, 0.82, 0.25), 0.55) * 0.85 "
          ": pdzE >= 0.12 ? lerp(pdzH, float3(1.0, 0.42, 0.08), 0.65) * 0.5 : 0.0.xxx; "
          "oC0.xyz = pdzC; oC0.w = pdzE >= 0.12 ? 1.0 : 0.0; } // (Wed 2 Dec) Comic flash steps\n";
      std::string out;
      out.reserve(src.size() + 1024);
      size_t pos = 0;
      count = 0;
      for (;;)
      {
        const size_t at = src.find("alphaTest(oC0.w);", pos);
        if (at == std::string::npos)
        {
          break;
        }
        const size_t bol = src.rfind('\n', at) + 1;
        out.append(src, pos, bol - pos);
        out.append(src, bol, at - bol); // the line's indent
        out += kSteps;
        out.append(src, bol, at - bol);
        out += "alphaTest(oC0.w);";
        pos = at + 17;
        ++count;
      }
      out.append(src, pos, std::string::npos);
      return out;
    }

    int32_t Bands()
    {
      const int32_t b = REXCVAR_GET(pdz_manga_cel_bands_Tue01Dec);
      // (styles) "original": clearly two-tone light; the others the reference's 3
      return b < 0 ? (REXCVAR_GET(pdz_manga_preset_Tue01Dec) == "original" ? 2 : 3) : std::clamp(b, 2, 8);
    }
    // (Wed 2 Dec) the bands for a character's draw or the world's (0 = Rare's smooth lighting: no stepping)
    int32_t BandsFor(bool character)
    {
      const int32_t v = character ? REXCVAR_GET(pdz_manga_cel_bands_char_Wed02Dec) : REXCVAR_GET(pdz_manga_cel_bands_world_Wed02Dec);
      if (v >= 0)
      {
        return v < 2 ? 0 : std::min(v, 8);
      }
      if (IsComicPreset(REXCVAR_GET(pdz_manga_preset_Tue01Dec)))
      {
        return character ? 2 : 0;
      }
      return Bands();
    }

    // ---------------------------------------------------------------- the text patch

    // (styles) Rare's glow under the look: the setting; the testing preset "round2" keeps round 2's 15 %.
    float EffectiveGlow()
    {
      return REXCVAR_GET(pdz_manga_preset_Tue01Dec) == "round2" ? 0.15f : float(REXCVAR_GET(pdz_manga_glow_Tue01Dec));
    }

    // (styles, Tue 1 Dec) The toon highlight's settings: 0 gain = off.
    struct Toon
    {
      float gain = 0.0f, threshold = 0.5f, soft = 0.05f;
      // (overnight C5) the sun's cast shadow: edge half-width (0 = Rare's soft shadow), the shadow side's darkness
      // (0..1), an ink band along the shadow's edge (0..1)
      float shadow_edge = 0.0f, shadow_dark = 0.0f, shadow_ink = 0.0f;
      float char_floor = 0.0f; // (Wed 2 Dec) a character's least light (its material combine), 0 = none
    };
    Toon ToonSettings()
    {
      Toon s;
      const std::string &preset = REXCVAR_GET(pdz_manga_preset_Tue01Dec);
      if (preset == "original")
      {
        s = Toon{2.4f, 0.42f, 0.02f}; // bright glints
      }
      else if (preset == "round2")
      {
        return s; // testing: the round-2 manga (no toon highlights, no override)
      }
      else if (IsComicPreset(preset))
      {
        // (Wed 2 Dec) Comic: small, subtle white glints from Rare's own specular; (round 2) only the shiniest spots
        // (0.62 also cut glossy snow and cloth into flat pale patches and streaks)
        s = Toon{0.45f, 0.82f, 0.03f};
      }
      else if (!IsFlatPreset(preset)) // (Noir: no toon highlights)
      {
        s = Toon{1.8f, 0.48f, 0.025f}; // manga: crisp white highlight shapes on suits, guns and metal
      }
      const double v = REXCVAR_GET(pdz_manga_toon_spec_Tue01Dec);
      if (v >= 0.0)
      {
        s.gain = float(v);
      }
      const double th = REXCVAR_GET(pdz_manga_toon_spec_threshold_Tue01Dec);
      if (th >= 0.0)
      {
        s.threshold = float(th);
      }
      // (overnight C5) Comic: hard-edged shadows in a flat darker tone
      if (IsFlatPreset(preset)) // (Noir too: hard shadows feed its cut)
      {
        s.shadow_edge = 0.06f;
        s.shadow_dark = 0.45f;
      }
      if (const double d = REXCVAR_GET(pdz_manga_shadow_dark_Tue01Dec); d >= 0.0)
      {
        s.shadow_dark = float(std::min(d, 1.0));
        s.shadow_edge = s.shadow_edge > 0.0f ? s.shadow_edge : 0.06f;
      }
      if (const double k = REXCVAR_GET(pdz_manga_shadow_ink_Tue01Dec); k > 0.0)
      {
        s.shadow_ink = float(std::min(k, 1.0));
        s.shadow_edge = s.shadow_edge > 0.0f ? s.shadow_edge : 0.06f;
      }
      return s;
    }

    std::string Helpers(int32_t bands, bool vm, const Toon &toon = Toon{})
    {
      // (Tue 1 Dec, round 2) The view model test: the pixel's own depth against the threshold the draw puts in
      // g_Reserved.z's high half (a half float: > 0 = nearer when larger, < 0 = nearer when smaller, 0 = no test).
      const char *vm_helper = R"HLSL(
bool MangaVM_Tue01Dec(float z)
{
  float t = f16tof32(g_Reserved.z >> 16);
  return t > 0.0 ? z > t : (t < 0.0 ? z < -t : false);
}
)HLSL";
      return (vm ? std::string(vm_helper) : std::string()) + fmt::format(R"HLSL(
// Cel lighting (manga look Part C), ported from PerfectDarkZeroReworked (rexglue-sdk-v13 pdz_stylized_dxbc.h, commit
// 46a2a5c). BSD-3-Clause: Copyright (c) 2026, Tom Clay; portions Copyright (c) 2022, Ben Vanik and Xenia project
// contributors.
static const float kMangaBands_Tue01Dec = {}.0;
static const float kMangaToonGain_Tue01Dec = {:.4f};
static const float kMangaToonT_Tue01Dec = {:.4f};
static const float kMangaToonW_Tue01Dec = {:.4f};
static const float kMangaCharFloor_Tue01Dec = {:.4f}; // (Wed 2 Dec) a character's least light (0 = none)
static float g_pdzShadowEdge_Tue01Dec = 0.0; // (overnight C5) 1 on the sun shadow's edge (the optional ink band)
// EmitPdzLightingBands: log2 steps of the light, hue kept, a quarter of the step's strength, no floor added.
float3 MangaLight_Tue01Dec(float3 L)
{{
  if (kMangaBands_Tue01Dec < 2.0) return L; // (Wed 2 Dec) no bands: Rare's smooth light
  float lvl = max(max(max(L.r, L.g), L.b), 1e-4);
  float band = exp2(floor(log2(lvl) * kMangaBands_Tue01Dec) / kMangaBands_Tue01Dec);
  return L * ((band / lvl) * 0.25 + 0.75);
}}
// EmitPdzStylizedVector (Diffuse): N-level toon step with 0.06-wide soft edges (3 levels: edges at 0.25 / 0.75).
float MangaStep_Tue01Dec(float x)
{{
  if (kMangaBands_Tue01Dec < 2.0) return x; // (Wed 2 Dec) no bands: Rare's smooth N.L
  float s = 0.0;
  [unroll] for (float k = 1.0; k < kMangaBands_Tue01Dec; k += 1.0)
  {{
    float t = (k - 0.5) / (kMangaBands_Tue01Dec - 1.0);
    s += saturate((x - (t - 0.03)) / 0.06);
  }}
  return s / (kMangaBands_Tue01Dec - 1.0);
}}
// (styles, ours) The toon highlight: Rare's Blinn term (N.H to the material's power) cut at a threshold into a crisp
// shape with a flat top at Rare's own peak, times the gain. Rare's normalisation after it is unchanged.
float MangaToonSpec_Tue01Dec(float x)
{{
  return smoothstep(kMangaToonT_Tue01Dec - kMangaToonW_Tue01Dec, kMangaToonT_Tue01Dec + kMangaToonW_Tue01Dec, x) * kMangaToonGain_Tue01Dec;
}}
// The material combine (dxbc_translator_alu.cpp): banded light, albedo chroma x1.12 around Rec.709 luma, additive x0.15.
float3 MangaCombine_Tue01Dec(float3 albedo, float3 light, float3 add)
{{
  light = MangaLight_Tue01Dec(light);
  // (Wed 2 Dec) Comic: a character's shadow side is a darker version of its own colour, never black
  light = max(light, kMangaCharFloor_Tue01Dec.xxx);
  float y = dot(albedo, float3(0.2126, 0.7152, 0.0722));
  albedo = max((albedo - y) * 1.12 + y, 0.0);
  return albedo * light + add * 0.15;
}}

)HLSL",
                         bands, toon.gain, toon.threshold, std::max(toon.soft, 0.001f), toon.char_floor);
    }

    struct Line
    {
      std::string indent, text, eol; // text = the statement without leading / trailing white space
    };

    bool StartsWith(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }

    // The patched source, or "" with `why` (the site counts) when the shader does not have the expected shape.
    std::string Patch(const std::string &src, uint64_t hash, uint32_t kind, int32_t bands, bool vm, bool id, uint8_t fx,
                      std::string &report, const Toon &toon = Toon{})
    {
      const bool light_spec = (kind & kLocal) || In(T::kLocalLightShaders, hash) || hash == kSunShader;
      // (styles fix, Tue 1 Dec) an id-only clone (cel lighting off: kind none, e.g. the 90s preset's rim wanting the
      // object ids) keeps Rare's shading exactly: no material / normal sites (before: the combine site was rewritten
      // without the helpers, the compile failed and the draw had no id)
      const T::MaterialProgram *mat = kind != kNone ? Material(hash) : nullptr;
      // Normal decode registers: the inventory's, plus the reference's lists (they agree for every listed shader).
      uint32_t normal_regs = 0;
      if (mat)
      {
        normal_regs |= 1u << mat->normal;
      }
      if (kind != kNone && (In(T::kNormalShaders, hash) || In(T::kAdditionalNormalShaders, hash)))
      {
        normal_regs |= 1u << 6;
      }
      if (kind != kNone && In(T::kAlternateNormalShaders, hash))
      {
        normal_regs |= 1u << (hash == 0x0A82EBB8AEAA55E6ull ? 7 : 4);
      }
      // Specular exponent stores (the scalar EXP's destination).
      std::vector<std::string> spec;
      // the deferred light passes' Blinn term (local lights; the sun's too for the toon highlight and the boost)
      if ((kind & kLocal) || (light_spec && (toon.gain > 0.0f && kind != kNone || (fx & 8u))))
      {
        spec.push_back("r1.w = ps;");
      }
      if (kind != kNone && In(T::kNormalShaders, hash)) spec.push_back("r5.w = ps;");
      if (kind & kForward)
      {
        spec.push_back("r12.y = ps;");
        spec.push_back("r0.w = ps;");
      }

      static const std::regex kNormal(R"(r([0-9]+)\.xy = r\1\.xy \* (cl0|c\[0\])\.\w\w \+ -?(cl0|c\[0\])\.\w\w;)");
      static const std::regex kParallax(R"(r5\.xy = r2\.\w+ \* r2\.\w+ \+ r5\.xy;)");
      static const std::regex kAmbBlend(R"(r1\.w = r1\.w \* ((cl[01]|c\[[01]\])\.\w) \+ \1;)");
      static const std::regex kAmbColour(R"(r1\.xyz = -?r1\.\w+ \* c\[25\]\.xyz \+ r1\.xyz;)");
      static const std::regex kGlowMad(R"(oC0\.\w+ = (r2\.\w+) \* (cl3|c\[3\])\.\w+ \+ r0\.\w+;)");

      const std::string combine = mat ? fmt::format("r1.xyz = r1.xyz * r0.xyz + r{}.xyz;", mat->additive) : "";
      struct Count
      {
        const char *name;
        uint32_t n = 0;
        uint32_t lo = 1, hi = 1;
        bool wanted = false;
      };
      enum
      {
        cCombine, cNormal, cParallax, cFwdCombine, cAmbBlend, cAmbColour, cDiffR12, cDiffC28, cDiffLocal, cGlowAdd,
        cGlowMad, cSpec, cSun, cFxAo, cFxCs, cFxLight, cFxPhoto, cCount
      };
      Count c[cCount] = {{"combine"}, {"normal"}, {"parallax"}, {"forward combine"}, {"ambient blend"},
                         {"ambient colour"}, {"diffuse r12.z"}, {"diffuse c28"}, {"diffuse local"}, {"glow add"},
                         {"glow mad"}, {"specular"}, {"sun N.L"}, {"fx ambient"}, {"fx contact"}, {"fx light"}, {"fx photo"}};
      c[cCombine].wanted = mat != nullptr;
      c[cNormal].wanted = normal_regs != 0;
      c[cNormal].lo = c[cNormal].hi = uint32_t(__builtin_popcount(normal_regs));
      c[cParallax].wanted = mat && mat->parallax;
      for (int i : {cFwdCombine, cAmbBlend, cAmbColour, cDiffR12, cDiffC28})
      {
        c[i].wanted = (kind & kForward) != 0;
      }
      c[cDiffLocal].wanted = (kind & kLocal) != 0;
      const float glow = EffectiveGlow();
      c[cGlowAdd].wanted = c[cGlowMad].wanted = (kind & kComposite) != 0 && glow < 0.999f;
      c[cSpec].wanted = !spec.empty();
      c[cSpec].lo = 0;
      c[cSpec].hi = uint32_t(spec.size());
      c[cSun].wanted = (kind & kSun) != 0;
      c[cFxAo].wanted = (fx & 0x21u) != 0; // (Wed 2 Dec) the same site: AO and / or the bounce
      c[cFxCs].wanted = (fx & 2u) != 0;
      c[cFxLight].wanted = (fx & 4u) != 0;
      c[cFxPhoto].wanted = (fx & 0x40u) != 0;

      // Split into lines.
      std::vector<Line> lines;
      lines.reserve(1024);
      size_t pos = 0;
      while (pos < src.size())
      {
        size_t end = src.find('\n', pos);
        const bool last = end == std::string::npos;
        if (last)
        {
          end = src.size();
        }
        std::string raw = src.substr(pos, end - pos);
        Line l;
        l.eol = last ? "" : "\n";
        if (!raw.empty() && raw.back() == '\r')
        {
          raw.pop_back();
          l.eol = last ? "\r" : "\r\n";
        }
        const size_t a = raw.find_first_not_of(" \t");
        l.indent = raw.substr(0, a == std::string::npos ? raw.size() : a);
        l.text = a == std::string::npos ? std::string() : raw.substr(a);
        while (!l.text.empty() && (l.text.back() == ' ' || l.text.back() == '\t'))
        {
          l.text.pop_back();
        }
        lines.push_back(std::move(l));
        pos = end + 1;
      }

      std::vector<Line> out;
      out.reserve(lines.size() + 32);
      size_t last_ps = SIZE_MAX; // index in `out` of the latest "ps = ..." line
      size_t insert_at = SIZE_MAX;
      auto after = [&](const Line &l, std::string text) {
        out.push_back(l);
        Line extra{l.indent, std::move(text), l.eol.empty() ? "\n" : l.eol};
        out.push_back(std::move(extra));
      };
      auto replaced = [&](const Line &l, std::string text) {
        Line r{l.indent, std::move(text), l.eol};
        out.push_back(std::move(r));
      };
      std::smatch m;
      for (const Line &l : lines)
      {
        const std::string &t = l.text;
        if (insert_at == SIZE_MAX && (StartsWith(t, "[shader(\"pixel\")]") || StartsWith(t, "void main(")))
        {
          insert_at = out.size();
        }
        if (StartsWith(t, "ps = "))
        {
          last_ps = out.size();
          out.push_back(l);
          continue;
        }
        if (c[cCombine].wanted && t == combine)
        {
          ++c[cCombine].n;
          replaced(l, vm ? fmt::format("r1.xyz = MangaVM_Tue01Dec(iPos.z) ? (r1.xyz * r0.xyz + r{0}.xyz) : "
                                       "MangaCombine_Tue01Dec(r1.xyz, r0.xyz, r{0}.xyz);",
                                       mat->additive)
                         : fmt::format("r1.xyz = MangaCombine_Tue01Dec(r1.xyz, r0.xyz, r{}.xyz);", mat->additive));
          continue;
        }
        if (c[cNormal].wanted && StartsWith(t, "r") && t.find(".xy = r") != std::string::npos &&
            std::regex_match(t, m, kNormal))
        {
          const int reg = std::stoi(m[1].str());
          if (reg < 32 && (normal_regs >> reg) & 1u)
          {
            ++c[cNormal].n;
            after(l, vm ? fmt::format("if (!MangaVM_Tue01Dec(iPos.z)) r{}.xy = 0.0; // cel: flat material normal", reg)
                        : fmt::format("r{}.xy = 0.0; // cel: flat material normal", reg));
            continue;
          }
        }
        if (c[cParallax].wanted && StartsWith(t, "r5.xy = r2.") && std::regex_match(t, kParallax))
        {
          ++c[cParallax].n;
          replaced(l, vm ? "if (MangaVM_Tue01Dec(iPos.z)) { " + t + " } // cel: parallax UV offset removed (not on the view model)"
                         : std::string("// cel: parallax UV offset removed"));
          continue;
        }
        if (kind & kForward)
        {
          if (t == "r8.xyz = r8.xyz * r9.xyz + r10.xyz;")
          {
            ++c[cFwdCombine].n;
            replaced(l, vm ? "r8.xyz = MangaVM_Tue01Dec(iPos.z) ? (r8.xyz * r9.xyz + r10.xyz) : MangaCombine_Tue01Dec(r8.xyz, r9.xyz, r10.xyz);"
                           : "r8.xyz = MangaCombine_Tue01Dec(r8.xyz, r9.xyz, r10.xyz);");
            continue;
          }
          if (StartsWith(t, "r1.w = r1.w * ") && std::regex_match(t, kAmbBlend))
          {
            ++c[cAmbBlend].n;
            after(l, vm ? "if (!MangaVM_Tue01Dec(iPos.z)) r1.w = saturate(r1.w);" : "r1.w = saturate(r1.w);");
            continue;
          }
          if (StartsWith(t, "r1.xyz = ") && std::regex_match(t, kAmbColour))
          {
            ++c[cAmbColour].n;
            after(l, vm ? "if (!MangaVM_Tue01Dec(iPos.z)) r1.xyz = r1.xyz * 0.35;" : "r1.xyz = r1.xyz * 0.35;");
            continue;
          }
          if (t == "r12.z = saturate(dot(r2.xyz, r12.xyz));")
          {
            ++c[cDiffR12].n;
            after(l, vm ? "if (!MangaVM_Tue01Dec(iPos.z)) r12.z = MangaStep_Tue01Dec(r12.z);" : "r12.z = MangaStep_Tue01Dec(r12.z);");
            continue;
          }
          if (t == "r6.zw = saturate(dot(r2.xyz, c[28].xyz));" || t == "r6.zw = saturate(dot(r2.xyz, c[28].xyz)).xx;")
          {
            ++c[cDiffC28].n;
            after(l, vm ? "if (!MangaVM_Tue01Dec(iPos.z)) r6.zw = MangaStep_Tue01Dec(r6.z).xx;" : "r6.zw = MangaStep_Tue01Dec(r6.z).xx;");
            continue;
          }
        }
        if ((kind & kLocal) && t == "r0.w = saturate(dot(r3.xyz, r2.xyz));")
        {
          ++c[cDiffLocal].n;
          after(l, "r0.w = MangaStep_Tue01Dec(r0.w);");
          continue;
        }
        if ((kind & kComposite) && c[cGlowAdd].wanted)
        {
          if (t == "r0.xyz = r0.xyz + r1.xyz;")
          {
            ++c[cGlowAdd].n;
            replaced(l, fmt::format("r0.xyz = r0.xyz + r1.xyz * {:.3f};", glow));
            continue;
          }
          if (StartsWith(t, "oC0.") && std::regex_match(t, m, kGlowMad))
          {
            ++c[cGlowMad].n;
            std::string r = t;
            r.replace(size_t(m.position(1)), size_t(m.length(1)), fmt::format("{:.3f} * ", glow) + m[1].str());
            replaced(l, r);
            continue;
          }
        }
        // (Tue 1 Dec, effects lab) the sun / ambient pass: our texture at table slot 31 (r = AO, g = contact light)
        // (effects lab) a local light: its whole output times the ray-traced visibility (slot 31), before the alpha test
        // (Wed 2 Dec, path tracing photo) Rare's diffuse light replaced: the sun / ambient draw writes the photo's light
        // (slot 30), a local light adds no colour (its specular, alpha, kept)
        if ((fx & 0x40u) && t == "alphaTest(oC0.w);")
        {
          ++c[cFxPhoto].n;
          // (Mon 7 Dec, track A chunk 4, pdz_pt_rare_highlight_Mon07Dec: fx 0x80) the highlight amount (alpha) scaled so that the
          // material's highlight (light colour x amount) has Rare's own light's strength: the traced light's alpha carries 1 +
          // (Rare's light / the traced light) there (kPfExpose); 1 or less = no factor
          const bool sun_draw = (kind & kSun) || hash == kSunShader || hash == kSunPatternShader;
          out.push_back(Line{l.indent, (fx & 0x80u) ? (sun_draw ? "{ float4 pdzPt = g_Texture2D[30].Load(int3(iPos.xy, 0)); if (pdzPt.w >= 0.0) { oC0.w *= pdzPt.w > 1.0 ? pdzPt.w - 1.0 : 1.0; oC0.xyz = pdzPt.xyz; } } // path tracing: Rare's diffuse light replaced, its highlight at Rare's strength"
                                                                    : "{ float4 pdzPt = g_Texture2D[30].Load(int3(iPos.xy, 0)); if (pdzPt.w >= 0.0) { oC0.w *= pdzPt.w > 1.0 ? pdzPt.w - 1.0 : 1.0; oC0.xyz = 0.0; } } // path tracing: this light's colour is in the traced light, its highlight at Rare's strength")
                                        : sun_draw
                                           ? "{ float4 pdzPt = g_Texture2D[30].Load(int3(iPos.xy, 0)); if (pdzPt.w >= 0.0) oC0.xyz = pdzPt.xyz; } // path tracing photo: Rare's diffuse light replaced (not the sky or the gun)"
                                           : "if (g_Texture2D[30].Load(int3(iPos.xy, 0)).w >= 0.0) oC0.xyz = 0.0; // path tracing photo: this light's colour is in the photo's own light",
                             l.eol});
          if (!(fx & 4u))
          {
            out.push_back(l);
            continue;
          }
        }
        if ((fx & 4u) && t == "alphaTest(oC0.w);")
        {
          ++c[cFxLight].n;
          out.push_back(Line{l.indent, "oC0 = oC0 * g_Texture2D[31].Load(int3(iPos.xy, 0)).x; // fx lab: ray-traced shadow of this light", l.eol});
          out.push_back(l);
          continue;
        }
        if ((fx & 0x21u) && t == "r0.xyz = r0.xyz * r2.yyy;")
        {
          ++c[cFxAo].n;
          std::string add;
          if (fx & 1u)
          {
            add += "r0.xyz = r0.xyz * g_Texture2D[31].Load(int3(iPos.xy, 0)).x; ";
          }
          if (fx & 0x20u)
          {
            add += "r0.xyz = r0.xyz + g_Texture2D[30].Load(int3(iPos.xy, 0)).xyz; ";
          }
          // fx lab: ambient occlusion (the ambient term only); (Wed 2 Dec) path tracing: the bounce added to it
          after(l, add + "// fx lab: the ambient term");
          continue;
        }
        if ((fx & 2u) && StartsWith(t, "r2.xyz = tfetch2D(g_Texture2D[3], "))
        {
          ++c[cFxCs].n;
          after(l, "r2.x = r2.x * g_Texture2D[31].Load(int3(iPos.xy, 0)).y; // fx lab: contact shadows (the sun's visibility only)");
          continue;
        }
        // (overnight C5) the sun's cast shadow (r2.x, texture 3's visibility): a hard edge, the shadow side darker
        // (the shadow-side sun term c[3] and the ambient), an optional ink band where Rare's soft shadow crossed 0.5
        if ((kind & kSun) && toon.shadow_edge > 0.0f && t == "r4.xyz = -r2.xxx * c[3].xyz + c[3].xyz;")
        {
          out.push_back(Line{l.indent, fmt::format("g_pdzShadowEdge_Tue01Dec = 1.0 - saturate(abs(r2.x - 0.5) / {:.4f}); // comic: the shadow's edge", toon.shadow_edge), l.eol});
          out.push_back(Line{l.indent, fmt::format("r2.x = smoothstep({:.4f}, {:.4f}, r2.x); // comic: a hard-edged shadow", 0.5f - toon.shadow_edge, 0.5f + toon.shadow_edge), l.eol});
          out.push_back(l);
          out.push_back(Line{l.indent, fmt::format("r4.xyz = r4.xyz * {:.4f}; // comic: the shadow side darker", 1.0f - toon.shadow_dark), l.eol});
          continue;
        }
        if ((kind & kSun) && t == "r4.xyz = r4.xyz * r0.www + r0.xyz;")
        {
          ++c[cSun].n;
          if (toon.shadow_edge > 0.0f)
          {
            replaced(l, fmt::format("r4.xyz = (r4.xyz * MangaStep_Tue01Dec(r0.w).xxx + r0.xyz * lerp({:.4f}, 1.0, r2.x)) * (1.0 - {:.4f} * "
                                    "g_pdzShadowEdge_Tue01Dec); // comic: darker in the shadow, the edge inked",
                                    1.0f - 0.5f * toon.shadow_dark, toon.shadow_ink));
          }
          else
          {
            replaced(l, "r4.xyz = r4.xyz * MangaStep_Tue01Dec(r0.w).xxx + r0.xyz;");
          }
          continue;
        }
        if (c[cSpec].wanted && std::find(spec.begin(), spec.end(), t) != spec.end() && last_ps != SIZE_MAX &&
            StartsWith(out[last_ps].text, "ps = exp2("))
        {
          ++c[cSpec].n;
          std::string e = out[last_ps].text.substr(5); // "ps = <expr>;"
          if (!e.empty() && e.back() == ';')
          {
            e.pop_back();
          }
          const std::string arg = e.size() > 6 ? e.substr(5, e.size() - 6) : std::string(); // exp2(<arg>)
          if (light_spec && (fx & 8u) && !arg.empty())
          {
            // (styles) the late-90s CG look: Rare's highlight tighter (the power times T) and brighter (times B)
            const double b = REXCVAR_GET(pdz_fx_cg90_spec_boost_Tue01Dec), tt = REXCVAR_GET(pdz_fx_cg90_spec_tightness_Tue01Dec);
            // only glossy materials: Rare's exponent (r3.w, 0..255) below 8 = matt (wood, cloth, stone, no gloss
            // entry = 0) gets Rare's own specular unchanged; the boost and tightness fade in up to 24
            out[last_ps].text = fmt::format("ps = exp2(({0}) * lerp(1.0, {1:.4f}, smoothstep(8.0, 24.0, r3.w))) * "
                                            "lerp(1.0, {2:.4f}, smoothstep(8.0, 24.0, r3.w)); // cg90: glossy specular boosted",
                                            arg, std::max(tt, 0.1), std::max(b, 0.0));
          }
          else if (light_spec && toon.gain > 0.0f && kind != kNone)
          {
            out[last_ps].text = "ps = MangaToonSpec_Tue01Dec(" + e + "); // toon highlight";
          }
          else if (!light_spec && toon.gain > 0.0f)
          {
            // the material's own exponent stays (the light passes need it for the toon highlight)
          }
          else if (vm && !(kind & kLocal))
          {
            out[last_ps].text = "ps = MangaVM_Tue01Dec(iPos.z) ? (" + e + ") : 0.0; // cel: no specular (not on the view model)";
          }
          else
          {
            out[last_ps].text = "ps = 0.0; // cel: no specular (was " + out[last_ps].text + ")";
          }
          last_ps = SIZE_MAX;
          out.push_back(l);
          continue;
        }
        out.push_back(l);
      }

      bool ok = insert_at != SIZE_MAX;
      report.clear();
      for (const Count &k : c)
      {
        if (!k.wanted)
        {
          continue;
        }
        const bool good = k.n >= k.lo && k.n <= k.hi;
        ok = ok && good;
        report += fmt::format("{}{} {}{}", report.empty() ? "" : ", ", k.name, k.n, good ? "" : " (MISMATCH)");
      }
      if (insert_at == SIZE_MAX)
      {
        report += ", no main() found";
      }
      // (Tue 1 Dec, round 2) The object id: main() gets "out uint oPdzId_Tue01Dec : SV_Target7" after its last output
      // and writes the draw's id (g_Reserved.z's low half) first thing; a discarded pixel writes none.
      size_t id_after_brace = SIZE_MAX;
      if (ok && id)
      {
        size_t close = SIZE_MAX;
        for (size_t i = insert_at; i < out.size(); ++i)
        {
          if (out[i].text == ")")
          {
            close = i;
            break;
          }
        }
        if (close == SIZE_MAX || close == 0 || !StartsWith(out[close - 1].text, "out ") || close + 1 >= out.size() ||
            out[close + 1].text != "{")
        {
          report += ", main()'s outputs not found (no object id)";
          ok = false;
        }
        else
        {
          out[close - 1].text += ",";
          out.insert(out.begin() + std::ptrdiff_t(close), Line{out[close - 1].indent, "out uint oPdzId_Tue01Dec : SV_Target7", out[close - 1].eol});
          id_after_brace = close + 2; // the "{" moved one down
        }
      }
      // (overnight C4) Comic's inked effects: main() gets "out float4 oPdzFx_Tue01Dec : SV_Target6" after its last
      // output and writes, last thing, the effect's coverage (r = its alpha) and brightness (g = its brightest channel
      // times its alpha) into render target 6 (blend MAX).
      size_t fx_before_close = SIZE_MAX;
      if (ok && (fx & 0x10u))
      {
        size_t close = SIZE_MAX;
        for (size_t i = insert_at; i < out.size(); ++i)
        {
          if (out[i].text == ")")
          {
            close = i;
            break;
          }
        }
        size_t last = SIZE_MAX;
        for (size_t i = out.size(); i-- > 0;)
        {
          if (out[i].text == "}")
          {
            last = i;
            break;
          }
        }
        if (close == SIZE_MAX || close == 0 || !StartsWith(out[close - 1].text, "out ") || last == SIZE_MAX || last <= close ||
            src.find("oC0") == std::string::npos)
        {
          report += ", main()'s outputs or end not found (no effect mask)";
          ok = false;
        }
        else
        {
          out[close - 1].text += ",";
          out.insert(out.begin() + std::ptrdiff_t(close), Line{out[close - 1].indent, "out float4 oPdzFx_Tue01Dec : SV_Target6", out[close - 1].eol});
          if (id_after_brace != SIZE_MAX && id_after_brace >= close)
          {
            ++id_after_brace;
          }
          fx_before_close = last + 1; // the closing brace moved one down
        }
      }
      if (vm && src.find("iPos") == std::string::npos)
      {
        report += ", no iPos (no view-model test)";
        ok = false;
      }
      if (!ok)
      {
        return {};
      }
      std::string result;
      result.reserve(src.size() + 2048);
      for (size_t i = 0; i < out.size(); ++i)
      {
        if (i == insert_at && kind != kNone)
        {
          result += Helpers(bands, vm, toon);
        }
        if (i == fx_before_close)
        {
          result += out[i].indent + "\toPdzFx_Tue01Dec = float4(saturate(oC0.w), saturate(max(max(oC0.x, oC0.y), oC0.z) * saturate(oC0.w)), "
                    "0.0, 0.0); // comic: the effect mask" + out[i].eol;
        }
        result += out[i].indent;
        result += out[i].text;
        result += out[i].eol;
        if (i == id_after_brace)
        {
          result += out[i].indent + "\toPdzId_Tue01Dec = g_Reserved.z & 0xFFFFu; // manga look round 2: the object id" + out[i].eol;
        }
      }
      return result;
    }

    // ---------------------------------------------------------------- the variants

    bool FileExists(const std::string &path)
    {
      std::error_code ec;
      return std::filesystem::is_regular_file(path, ec);
    }

    bool ReadText(const std::string &path, std::string &out)
    {
      std::ifstream f(path, std::ios::binary);
      if (!f)
      {
        return false;
      }
      out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
      return true;
    }

    // A whole, signed DXIL container (the workers write atomically; the size field is checked anyway).
    bool ReadDxil(const std::string &path, std::vector<uint8_t> &out)
    {
      std::ifstream f(path, std::ios::binary);
      if (!f)
      {
        return false;
      }
      out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
      uint32_t size = 0;
      if (out.size() < 32 || std::memcmp(out.data(), "DXBC", 4) != 0)
      {
        out.clear();
        return false;
      }
      std::memcpy(&size, out.data() + 24, 4);
      if (size != out.size() || !depth20e4::IsSignedDxil(out))
      {
        out.clear();
        return false;
      }
      return true;
    }

    std::string FindHlsl(const NativeShader *ps)
    {
      const std::string name = fmt::format("{:016x}.hlsl", ps->hash);
      for (const std::string &d : {ps->source, ShaderCache::Get().directory(), ShaderCache::Get().fallback_directory()})
      {
        if (!d.empty() && FileExists(d + "\\" + name))
        {
          return d + "\\" + name;
        }
      }
      return {};
    }

    using Clock = std::chrono::steady_clock;

    enum State : uint8_t
    {
      kPending = 0,
      kReady = 1,
      kFailed = 2,
    };

    struct Entry
    {
      State state = kPending;
      std::unique_ptr<NativeShader> clone;
      std::string source, cache_path;
      Clock::time_point started, next_check;
      bool from_disk = false;
    };

    struct Global
    {
      std::unordered_map<uint64_t, Entry> entries;                         // by hash ^ salt
      std::unordered_map<uint64_t, const NativeShader *> done; // (shader, id draw) resolved for the current settings
      uint64_t salt = 0;
      // Counters (since start).
      uint32_t listed = 0, ready = 0, from_disk = 0, compiled = 0, patch_failed = 0, compile_failed = 0, sync = 0;
      uint32_t logged_failures = 0;
      uint64_t calls = 0;
      Clock::time_point last_summary{};
      uint32_t summary_ready = ~0u, summary_pending = ~0u;
      // Probe window.
      std::unordered_map<uint64_t, uint64_t> probe_draws; // by hash
      uint64_t probe_cel_draws = 0, probe_total = 0, probe_calls = 0;
      Clock::time_point probe_start{};
    };
    Global g;

    void MakeReady(Entry &e, const NativeShader *ps, uint64_t salt, std::vector<uint8_t> &&dxil)
    {
      auto c = std::make_unique<NativeShader>(*ps);
      c->dxil = std::move(dxil);
      c->coissue_hlsl = e.source; // the 7e3 / 20e4 variants of the clone start from the cel source
      c->coissue_checked = true;
      c->variant_salt = salt;
      c->variant_base = ps;
      c->load_ms = 0.0f;
      e.clone = std::move(c);
      e.state = kReady;
      std::string().swap(e.source);
      ++g.ready;
    }

    void Fail(Entry &e, uint64_t hash, const std::string &why, bool patch)
    {
      e.state = kFailed;
      std::string().swap(e.source);
      ++(patch ? g.patch_failed : g.compile_failed);
      if (g.logged_failures++ < 64)
      {
        REXLOG_WARN("pdz_manga_cel: ps {:016x} kept stock: {}", hash, why);
      }
    }

    // Pending: the worker's file is there (ready), or after 20 s the compile is done here (the worker failed or never
    // started: this also gives the compiler's errors).
    void Poll(Entry &e, const NativeShader *ps, uint64_t salt, Clock::time_point now)
    {
      e.next_check = now + std::chrono::milliseconds(100);
      std::vector<uint8_t> dxil;
      if (ReadDxil(e.cache_path, dxil))
      {
        ++g.compiled;
        MakeReady(e, ps, salt, std::move(dxil));
        if (REXCVAR_GET(pdz_manga_look_log_Tue01Dec))
        {
          REXLOG_INFO("pdz_manga_cel: ps {:016x} cel variant ready after {} ms (compiled on a worker)", ps->hash,
                      std::chrono::duration_cast<std::chrono::milliseconds>(now - e.started).count());
        }
        return;
      }
      if (now - e.started < std::chrono::seconds(20))
      {
        return;
      }
      std::string errors;
      ++g.sync;
      if (depth20e4::CompilePixelShader(e.source, dxil, errors))
      {
        depth20e4::SaveCacheFile(e.cache_path, dxil);
        ++g.compiled;
        MakeReady(e, ps, salt, std::move(dxil));
      }
      else
      {
        Fail(e, ps->hash, "compile: " + errors.substr(0, 600), false);
      }
    }

    void Summary(Clock::time_point now)
    {
      if (now - g.last_summary < std::chrono::seconds(10))
      {
        return;
      }
      g.last_summary = now;
      uint32_t pending = 0;
      for (const auto &[k, e] : g.entries)
      {
        pending += e.state == kPending ? 1u : 0u;
      }
      if (g.ready == g.summary_ready && pending == g.summary_pending)
      {
        return;
      }
      g.summary_ready = g.ready;
      g.summary_pending = pending;
      // (Wed 2 Dec) say whether these clones are cel-lit at all: with the look off they are only the effects lab's
      // (its sites in Rare's sun / light shaders, Rare's shading otherwise kept)
      REXLOG_INFO("pdz_manga_cel: {} listed shaders seen, {} variants ready ({} from the disk cache, {} compiled; {} "
                  "compiled on the draw thread), {} pending, kept stock: {} (patch {}, compile {}), {}",
                  g.listed, g.ready, g.from_disk, g.compiled, g.sync, pending, g.patch_failed + g.compile_failed,
                  g.patch_failed, g.compile_failed,
                  CelOn() ? fmt::format("cel lighting on: bands {} (characters {}, world {}), sun {}", Bands(), BandsFor(true),
                                        BandsFor(false), REXCVAR_GET(pdz_manga_cel_sun_Tue01Dec) ? "on" : "off")
                          : std::string("cel lighting OFF (look off): effects-lab clones only, Rare's shading kept"));
    }
  } // namespace

  bool CelOn() { return REXCVAR_GET(pdz_manga_look_Tue01Dec) && REXCVAR_GET(pdz_manga_cel_lighting_Tue01Dec) != 0; }

  void ReportAtMark_Wed02Dec()
  {
    REXLOG_INFO("pdz_manga_cel: at this mark: {} shaders seen, {} variants ready (since start); look {}, cel lighting {}, "
                "flash steps {}",
                g.listed, g.ready, REXCVAR_GET(pdz_manga_look_Tue01Dec) ? "on" : "off", CelOn() ? "on" : "off",
                FlashOn() ? "on" : "off");
  }

  const NativeShader *CelVariant(const NativeShader *ps) { return DrawVariant(ps, false, 0, false); }

  // (Tue 1 Dec, round 2) One clone per (shader, what it needs): the cel sites (a listed shader, cel lighting on), the
  // view model's bypass of them (material / forward shaders, pdz_manga_cel_viewmodel_Tue01Dec off), and the object-id
  // output (the draw is one of the scene's opaque draws and round 2 wants ids).
  const NativeShader *DrawVariant(const NativeShader *ps, bool id_draw, uint8_t fx, bool effect, bool character, bool flash_site)
  {
    // (Tue 15 Dec day, item 2) 0xEF, was 0x6F: the mask cut bit 0x80 off, so the highlight factor of the light clones (fx 0x80:
    // pdz_pt_rare_highlight_Mon07Dec, pdz_pt_highlight_shadow_Tue15Dec) never reached a clone and those switches did nothing.
    // 0x80 is only ever passed with one of the two switches on, so nothing changes with both off
    fx = uint8_t((fx & 0xEFu) | (effect ? 0x10u : 0u)); // (overnight C4) 0x10: the clone writes Comic's effect mask
    if (!ps || !ps->usable || ps->dxil.empty() || ps->variant_salt != 0 || depth20e4::batch::Collecting())
    {
      return ps;
    }
    // Presets: "manga", "reveal" and "xiii" all use the reference's 3 bands (-1); an explicit value overrides.
    const bool cel_on = CelOn();
    // (Wed 2 Dec) a character's material / forward draw takes the character bands; everything else (the world, and the
    // screen-space light passes, which light the world) the world bands
    const int32_t bands_char = BandsFor(true), bands_world = BandsFor(false);
    const int32_t bands = character ? bands_char : bands_world;
    const bool sun = REXCVAR_GET(pdz_manga_cel_sun_Tue01Dec);
    const bool vm_setting = !REXCVAR_GET(pdz_manga_cel_viewmodel_Tue01Dec);
    // (styles) the toon highlight and the cg90 boost are baked into the clones: their numbers are part of the salt
    Toon toon = cel_on ? ToonSettings() : Toon{};
    if (cel_on && character)
    {
      const double f = REXCVAR_GET(pdz_manga_char_shadow_Wed02Dec);
      toon.char_floor = float(f >= 0.0 ? f : (IsComicPreset(REXCVAR_GET(pdz_manga_preset_Tue01Dec)) ? 0.14 : 0.0));
    }
    const double boost = REXCVAR_GET(pdz_fx_cg90_spec_boost_Tue01Dec), tight = REXCVAR_GET(pdz_fx_cg90_spec_tightness_Tue01Dec);
    const uint64_t styles = uint64_t(int64_t(toon.gain * 1000.0f)) * 0x9E3779B1ull ^ uint64_t(int64_t(toon.threshold * 1000.0f)) * 0x85EBCA77ull ^
                            uint64_t(int64_t(toon.soft * 1000.0f)) * 0xC2B2AE3Dull ^ uint64_t(int64_t(boost * 1000.0)) * 0x27D4EB2Full ^
                            uint64_t(int64_t(tight * 1000.0)) * 0x165667B1ull ^
                            uint64_t(int64_t(EffectiveGlow() * 1000.0f)) * 0xD3A2646Cull ^
                            uint64_t(int64_t(toon.shadow_edge * 1000.0f)) * 0x9E3779B97F4A7C15ull ^
                            uint64_t(int64_t(toon.char_floor * 1000.0f)) * 0x7FEB352Dull ^
                            uint64_t(int64_t(toon.shadow_dark * 1000.0f)) * 0xBF58476D1CE4E5B9ull ^
                            uint64_t(int64_t(toon.shadow_ink * 1000.0f)) * 0x94D049BB133111EBull;
    const uint64_t settings = kSaltBase ^ (uint64_t(bands_char) << 4) ^ (uint64_t(bands_world) << 8) ^ (sun ? 1u : 0u) ^ (vm_setting ? 0x100u : 0u) ^ (cel_on ? 0x800u : 0u) ^
                              (styles << 20);
    if (settings != g.salt)
    {
      g.salt = settings;
      g.done.clear();
    }
    // (Wed 2 Dec fix) the flash steps only at Rare's flash call sites (FlashShader's shaders also draw the docks'
    // crates and Datacore's doors: they came out flat orange with black blotches)
    const bool flash = flash_site && FlashShader(ps->hash) && FlashOn();
    // (Wed 2 Dec, path tracing) every fx bit in the key: the bounce (0x20) and photo (0x40) bits were cut off by "fx & 31",
    // so a shader first seen without them kept its stock version after they came on
    const uint64_t done_key = (uint64_t(reinterpret_cast<uintptr_t>(ps)) << 16) | (id_draw ? 1u : 0u) | (uint64_t(fx) << 1) |
                              (character ? 0x200u : 0u) | (flash ? 0x400u : 0u);
    if (const auto d = g.done.find(done_key); d != g.done.end())
    {
      return d->second;
    }
    const uint64_t hash = ps->hash;
    uint32_t kind = cel_on ? KindOf(hash, sun) : uint32_t(kNone);
    // (Wed 2 Dec) no bands for this draw's material / forward shading: Rare's own (the light passes keep their sites
    // for the hard shadows and the glints, with the steps off)
    if (bands < 2)
    {
      kind &= ~uint32_t(kMaterial | kForward);
    }
    const bool vm = kind != kNone && (kind & (kMaterial | kForward)) != 0 && vm_setting;
    if (kind == kNone && !id_draw && fx == 0 && !flash)
    {
      g.done.emplace(done_key, ps);
      return ps;
    }
    const uint64_t salt = settings ^ (id_draw ? 0x200u : 0u) ^ (vm ? 0x400u : 0u) ^ (kind == kNone ? 0x1000u : 0u) ^
                          (uint64_t(fx) << 16) ^ (uint64_t(bands + 1) * 0x2545F4914F6CDD1Dull) ^ (flash ? 0x4000u : 0u);
    const uint8_t flags = uint8_t((vm ? 1u : 0u) | (id_draw ? 2u : 0u) | ((fx & 0x10u) ? 4u : 0u));
    const Clock::time_point now = Clock::now();
    if ((++g.calls & 63u) == 0)
    {
      Summary(now);
    }
    const uint64_t key = hash ^ salt;
    auto it = g.entries.find(key);
    if (it != g.entries.end())
    {
      Entry &e = it->second;
      if (e.state == kPending && now >= e.next_check)
      {
        Poll(e, ps, salt, now);
      }
      if (e.state == kPending)
      {
        return ps;
      }
      if (e.state == kReady)
      {
        e.clone->manga_flags = flags;
        e.clone->fx_flags = uint8_t(fx & 0x6Fu);
      }
      const NativeShader *r = e.state == kReady ? e.clone.get() : ps;
      g.done.emplace(done_key, r);
      return r;
    }

    // First request of this shader with these settings.
    Entry &e = g.entries[key];
    ++g.listed;
    e.started = now;
    e.next_check = now + std::chrono::milliseconds(100);
    std::string base = ps->coissue_hlsl;
    if (base.empty())
    {
      const std::string path = FindHlsl(ps);
      if (path.empty() || !ReadText(path, base))
      {
        Fail(e, hash, "no .hlsl next to the shader", true);
        g.done.emplace(done_key, ps);
        return ps;
      }
    }
    std::string report;
    e.source = kind == kNone && !id_draw && fx == 0 ? base : Patch(base, hash, kind, bands, vm, id_draw, fx, report, toon);
    if (flash && !e.source.empty())
    {
      int n = 0;
      e.source = FlashSteps(e.source, n);
      if (n == 0)
      {
        e.source.clear();
        report = "no alpha test site for the flash steps";
      }
    }
    if (e.source.empty())
    {
      Fail(e, hash, fmt::format("site counts {} ({} source)", report,
                                ps->coissue_hlsl.empty() ? "the fork's" : "the co-issue patched"),
           true);
      g.done.emplace(done_key, ps);
      return ps;
    }
    if (REXCVAR_GET(pdz_manga_look_log_Tue01Dec))
    {
      REXLOG_INFO("pdz_manga_cel: ps {:016x} ({}{}{}{}{}{}{}) patched on the {} source: {}", hash,
                  (kind & kMaterial) ? "material " : "", (kind & kForward) ? "forward " : "",
                  (kind & kLocal) ? "local light " : "", (kind & kComposite) ? "composite " : "",
                  (kind & kSun) ? "sun " : "", vm ? "view-model bypass " : "", id_draw ? "object id" : "",
                  ps->coissue_hlsl.empty() ? "fork's" : "co-issue patched", report.empty() ? "-" : report);
    }
    e.cache_path = fmt::format("{}\\manga_Tue01Dec\\{:016x}_{}_{:016x}.dxil", ShaderCache::Get().directory(), hash,
                               bands, XXH3_64bits(e.source.data(), e.source.size()));
    std::vector<uint8_t> dxil;
    if (ReadDxil(e.cache_path, dxil))
    {
      ++g.from_disk;
      e.from_disk = true;
      MakeReady(e, ps, salt, std::move(dxil));
      e.clone->manga_flags = flags;
      e.clone->fx_flags = uint8_t(fx & 0x6Fu);
      g.done.emplace(done_key, e.clone.get());
      return e.clone.get();
    }
    // To the shader-prepare workers (they write the cache file); the stock shader is drawn meanwhile.
    const bool began = !depth20e4::ahead::Collecting() && depth20e4::ahead::Begin(false);
    if (depth20e4::ahead::Collecting())
    {
      std::vector<uint8_t> placeholder;
      std::string errors;
      depth20e4::CompilePixelShader(e.source, placeholder, errors, &e.cache_path);
      if (began)
      {
        depth20e4::ahead::End();
      }
      return ps;
    }
    // No workers (no compiler): compiled here.
    std::string errors;
    ++g.sync;
    if (depth20e4::CompilePixelShader(e.source, dxil, errors))
    {
      depth20e4::SaveCacheFile(e.cache_path, dxil);
      ++g.compiled;
      MakeReady(e, ps, salt, std::move(dxil));
      e.clone->manga_flags = flags;
      e.clone->fx_flags = uint8_t(fx & 0x6Fu);
      g.done.emplace(done_key, e.clone.get());
      return e.clone.get();
    }
    Fail(e, hash, "compile: " + errors.substr(0, 600), false);
    g.done.emplace(done_key, ps);
    return ps;
  }

  bool CelProbeOn() { return REXCVAR_GET(pdz_manga_cel_probe_Tue01Dec); }

  void CelProbe(const NativeShader *ps)
  {
    if (!ps)
    {
      return;
    }
    ++g.probe_total;
    ++g.probe_draws[ps->hash];
    g.probe_cel_draws += ps->variant_salt != 0 ? 1u : 0u;
    if ((++g.probe_calls & 1023u) != 0)
    {
      return;
    }
    const Clock::time_point now = Clock::now();
    if (g.probe_start == Clock::time_point{})
    {
      g.probe_start = now;
      return;
    }
    if (now - g.probe_start < std::chrono::seconds(10))
    {
      return;
    }
    const bool sun = REXCVAR_GET(pdz_manga_cel_sun_Tue01Dec);
    uint32_t listed = 0;
    uint64_t listed_draws = 0, by_kind[5] = {};
    std::vector<std::pair<uint64_t, uint64_t>> unlisted;
    for (const auto &[h, n] : g.probe_draws)
    {
      const uint32_t k = KindOf(h, sun);
      if (k == kNone)
      {
        unlisted.emplace_back(n, h);
        continue;
      }
      ++listed;
      listed_draws += n;
      for (uint32_t i = 0; i < 5; ++i)
      {
        by_kind[i] += (k >> i) & 1u ? n : 0u;
      }
    }
    std::sort(unlisted.rbegin(), unlisted.rend());
    std::string top;
    for (size_t i = 0; i < unlisted.size() && i < 20; ++i)
    {
      top += fmt::format(" {:016x} {}", unlisted[i].second, unlisted[i].first);
    }
    REXLOG_INFO("pdz_manga_cel_probe: {:.1f} s: PS drawn {} (draws {}), listed {} (draws {}: material {} / forward {} / "
                "local {} / composite {} / sun {}), drawn with the cel variant {} draws; unlisted top 20 by draws:{}",
                std::chrono::duration<double>(now - g.probe_start).count(), g.probe_draws.size(), g.probe_total, listed,
                listed_draws, by_kind[0], by_kind[1], by_kind[2], by_kind[3], by_kind[4], g.probe_cel_draws, top);
    g.probe_draws.clear();
    g.probe_total = g.probe_cel_draws = 0;
    g.probe_start = now;
  }
} // namespace pdz::native::manga
