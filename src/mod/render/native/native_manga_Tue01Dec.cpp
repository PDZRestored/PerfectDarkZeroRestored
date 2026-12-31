// Native renderer: the optional "manga look" (native_manga_Tue01Dec.h). OFF by default.
//
// Frame flow (partA_design_Tue01Dec.md): the scene views render and resolve their depth (H1 keeps our own copy of
// each view's area), Rare's ambient light draw of each view gives its rect and depth constant (H2), the views' post
// chains end in the scene texture, and Rare's one copy draw stretches it into the back buffer (H3). Our passes run
// right after that draw, before the first HUD / text / menu draw:
//   1. copy the back buffer (what Rare's copy drew) to colour_cap,
//   2. style pass: colour_cap + depth_cap -> styled (or straight into the back buffer when sharpen is 0),
//   3. sharpen pass: styled -> back buffer.
// Root signature: [0] CBV b0 (Constants), [1] SRV table t0..t1; static samplers s0 point clamp, s1 linear clamp.
// Pipelines: one per pass and RTV format, compiled with D3DCompile at the first frame the look is on.
#include "native_manga_Tue01Dec.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/cvar.h>
#include <rex/hash.h> // XXH3_64bits
#include <rex/logging.h>

#include <fmt/format.h>

#include "native.h"
#include "native_dxc.h" // NativeCacheDir
#include "native_manga_gloss_Tue01Dec.h"

REXCVAR_DECLARE(bool, pdz_fx_cg90_Tue01Dec);
REXCVAR_DECLARE(double, pdz_fx_cg90_rim_Tue01Dec);
REXCVAR_DEFINE_BOOL(pdz_manga_look_Tue01Dec, false, "Render",
                    "Manga look (optional, off): a stylised picture in homage to the game's early manga-influenced art "
                    "direction. Ink outlines from the scene depth, solid black in the darkest places, dot screentone "
                    "in the shadows, colour bands. Applied to the 3D picture only: the HUD, text and menus stay as "
                    "Rare drew them. Off = the game exactly as Rare made it (nothing of this runs). Hot-reloadable");
REXCVAR_DEFINE_STRING(pdz_manga_preset_Tue01Dec, "manga", "Render",
                      "Manga look preset: \"manga\" = Noir, stark black-and-white ink with red as the only colour "
                      "(bold black lines, every pixel cut to white or solid black around the picture's own brightness, "
                      "the scene's reds kept as one flat red; the pdz_manga_noir_* lines tune it); \"comic\" = a "
                      "hand-inked comic-book style: bold black lines, flat colour and hard shadows (flat normals, no "
                      "specular; the settings window's Look row sets it); \"original\" = the early cel-shaded look: "
                      "clearly two-tone light, bright toon glints, clean saturated colour, no lines. Each pdz_manga_* "
                      "value left at -1 takes the preset's value; any other value overrides it. Testing only: "
                      "\"round2\" = the round-2 manga, for comparisons")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_rim_Tue01Dec, -1.0, "Render",
                      "Manga look (styles, Tue 1 Dec): a thin light rim where a surface turns away from the camera, "
                      "strongest at silhouettes against a farther background, 0..1; -1 = the preset's (manga 0.2, "
                      "original 0.2, comic 0)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_paint_Tue01Dec, -1.0, "Render",
                      "Manga look (styles, Tue 1 Dec): paint smoothing before the bands, a Kuwahara filter (the calmest "
                      "of four quadrants) that removes the photographic texture grain and keeps edges, 0..1, its radius "
                      "scaled with the resolution; -1 = the preset's (manga 0.8, original 0.2, comic 0)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_gamma_Tue01Dec, -1.0, "Render",
                      "Manga look (styles): the tone curve on the lightness (below 1 = brighter, above 1 = darker); -1 = "
                      "the preset's (manga 0.8, comic 0.8, original 1.0)")
    .range(-1.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_crease_px_Tue01Dec, -1.0, "Render",
                      "Manga look (styles): the width of crease and inner lines in 720p pixels (the outlines take "
                      "pdz_manga_outline_px_Tue01Dec), so silhouettes can be thick and inner lines thin; -1 = the "
                      "preset's (manga 1.1, others = the outline width)")
    .range(-1.0, 8.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_shadow_tint_Tue01Dec, -1.0, "Render",
                      "Manga look (styles): a cool tint in the shadows (lit colours untouched), 0..1; -1 = the preset's "
                      "(manga 0.4, original 0.25, comic 0)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_shadow_hue_Tue01Dec, -1.0, "Render",
                      "Manga look (styles): the shadow tint's hue in degrees (OkLab: 260 = blue, 300 = purple); -1 = "
                      "the preset's (285)")
    .range(-1.0, 360.0)
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_strength_Tue01Dec, -1.0, "Render",
                      "Manga look: blend with Rare's picture, 0 (Rare's) .. 1 (fully styled); -1 = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_outline_px_Tue01Dec, -1.0, "Render",
                      "Manga look: ink line half-width in 720p pixels (scaled with the resolution; thicker up close, "
                      "thinner far away); 0 = no outlines; -1 = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_outline_fade_m_Tue01Dec, -1.0, "Render",
                      "Manga look: outlines fade out towards this distance in metres (from half of it), so far "
                      "foliage is not noise; -1 = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_tone_density_Tue01Dec, -1.0, "Render",
                      "Manga look: dot screentone strength in the shadows, 0 (none) .. 1 (dots fill the darkest "
                      "shadows); -1 = the preset's");
REXCVAR_DEFINE_INT32(pdz_manga_bands_Tue01Dec, -1, "Render",
                     "Manga look: lightness bands (2..12; 0 = no banding); -1 = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_saturation_Tue01Dec, -1.0, "Render",
                      "Manga look: colour saturation factor (0 grey, 1 Rare's, 1.5 strong); -1 = the preset's");
REXCVAR_DEFINE_BOOL(pdz_manga_mono_Tue01Dec, false, "Render",
                    "Manga look: black and white (greyscale) picture");
REXCVAR_DEFINE_DOUBLE(pdz_manga_ink_level_Tue01Dec, -1.0, "Render",
                      "Manga look (advanced): lightness under which the picture is solid black ink (OkLab L, "
                      "0.02 .. 0.4); -1 = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_edge_Tue01Dec, -1.0, "Render",
                      "Manga look (advanced): outline sensitivity threshold (relative depth curvature; lower = more "
                      "lines, e.g. 0.004 also inks creases, 0.05 only silhouettes); -1 = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_sharpen_Tue01Dec, -1.0, "Render",
                      "Manga look (advanced): sharpening after the style pass, 0 (off) .. 0.5; -1 = the preset's");
REXCVAR_DEFINE_INT32(pdz_manga_debug_Tue01Dec, 0, "Debug",
                     "Manga look (testing): 0 = normal, 1 = ink lines only (on white), 2 = linear depth (grey), "
                     "3 = object ids (a colour per object; grey = untagged, red tint = character, green tint = "
                     "alpha-tested), 4 = surface directions, 5 = which lines (on white: yellow = depth, magenta = "
                     "object, cyan = crease), 6 = the view model (red), 7 = Comic's effect mask (red coverage, green "
                     "brightness)")
    .range(0, 8);
REXCVAR_DEFINE_BOOL(pdz_manga_flat_normals_Tue01Dec, false, "Render",
                    "Manga look (only while it is on): flat materials: every DXN normal map reads a flat normal, so "
                    "surfaces lose their lit relief (painted parallax shift stays). Shaders are not changed");
REXCVAR_DEFINE_BOOL(pdz_manga_no_specular_Tue01Dec, false, "Render",
                    "Manga look (only while it is on): no textured shine: the specular-exponent textures of the "
                    "deferred materials (176 known shader slots) read 0. Partial: materials with a constant "
                    "exponent, forward-drawn surfaces and reflections keep their shine");
// ---- round 2 (Tue 1 Dec) ----
REXCVAR_DEFINE_DOUBLE(pdz_manga_crease_Tue01Dec, -1.0, "Render",
                      "Manga look round 2: crease lines from Rare's own surface directions (the G-buffer normals; "
                      "things drawn after the G-buffer use directions rebuilt from the depth): ink where the surface "
                      "turns by more than this many degrees across the line width (and still at 2.5 x it, so normal-map "
                      "grain does not count). Thickness and fade as the outlines. 0 = none; -1 = the preset's");
REXCVAR_DEFINE_INT32(pdz_manga_object_lines_Tue01Dec, -1, "Render",
                     "Manga look round 2: a line round every object (Rare's drawable instance of each draw, as Rare's "
                     "mesh drawer draws it), where the neighbouring object's surface also breaks (never along a seam "
                     "inside a flat wall). -1 = the preset's, 0 = off, 1 = on")
    .range(-1, 1);
REXCVAR_DEFINE_DOUBLE(pdz_manga_char_outline_scale_Tue01Dec, -1.0, "Render",
                      "Manga look round 2: line width on characters against the world's (1 = the same, 1.5 = half as "
                      "thick again); -1 = the preset's. Characters are told by their skinned meshes "
                      "(pdz_manga_char_link_Tue01Dec)");
REXCVAR_DEFINE_BOOL(pdz_manga_char_link_Tue01Dec, true, "Render",
                    "Manga look (styles, Tue 1 Dec): a draw whose mesh is skinned (several bones, Rare's characters) "
                    "counts as a character's: thicker outlines (pdz_manga_char_outline_scale_Tue01Dec) and more rim. "
                    "Off = no draw is a character's (round 2's behaviour)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_foliage_lines_Tue01Dec, -1.0, "Render",
                      "Manga look round 2: line strength on alpha-tested draws (foliage, fences, hair, grates), 0 "
                      "(none) .. 1 (as everything else); -1 = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_texture_lines_Tue01Dec, 0.0, "Render",
                      "Manga look round 2 (optional, off): thin lines where Rare's texture colour changes sharply, 0 "
                      "(none) .. 1");
REXCVAR_DEFINE_DOUBLE(pdz_manga_exposure_Tue01Dec, -99.0, "Render",
                      "Manga look round 2: brightness lift in stops (0 = Rare's, 0.5 = half a stop brighter, -0.5 "
                      "darker); -99 (any value below -10) = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_warmth_Tue01Dec, -99.0, "Render",
                      "Manga look round 2: colour warmth, -1 (cool, blue) .. 1 (warm, orange), 0 = Rare's; -99 (any "
                      "value below -10) = the preset's");
REXCVAR_DEFINE_DOUBLE(pdz_manga_viewmodel_cm_Tue01Dec, 60.0, "Render",
                      "Manga look round 2 (advanced): the first-person view model (Jo's arms and gun) is everything "
                      "nearer than this many centimetres (the gun is within about 50 cm); it keeps Rare's lighting "
                      "unless pdz_manga_cel_viewmodel_Tue01Dec")
    .range(10.0, 200.0);
REXCVAR_DECLARE(int32_t, pdz_native_7e3_blend);
REXCVAR_DEFINE_DOUBLE(pdz_manga_char_crease_Tue01Dec, -1.0, "Render",
                      "Manga look (overnight Tue 1 Dec): the crease angle on characters, in degrees (higher = smooth skin "
                      "and faces stay clean, only real folds and features ink); 0 = the same as everything else; -1 = "
                      "the preset's (Comic 48)")
    .range(-1.0, 89.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 2 Dec, Part 6) Comic: ink from Rare's normal maps on the world (panel seams, grooves, rivets, carved edges), and
// cavity ink in grooves and recesses. Characters keep their own creases.
REXCVAR_DEFINE_DOUBLE(pdz_manga_normal_ink_Wed02Dec, -1.0, "Render",
                      "Comic look: ink where Rare's own normal-map detail on the world changes sharply (panel seams, "
                      "grooves, rivets, carved edges), 0..1; -1 = the preset's (Comic 0.7, others 0)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_cavity_Wed02Dec, -1.0, "Render",
                      "Comic look: ink shading in grooves and recesses of the world (from Rare's normal maps), 0..1; -1 = "
                      "the preset's (Comic 0.5, others 0)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_manga_char_folds_Tue01Dec, -1, "Render",
                     "Manga look (overnight Tue 1 Dec): characters keep their normal maps under flat materials, and their "
                     "creases read Rare's own surface directions (cloth folds, seams, belts, mask edges) instead of the "
                     "directions rebuilt from the depth (which ink a face's polygon facets). -1 = the preset's (Comic on), "
                     "0 off, 1 on")
    .range(-1, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_noir_cut_Tue01Dec, 0.0, "Render",
                      "Manga look, the \"manga\" preset (Noir: stark black-and-white ink with red as the only colour): "
                      "where the cut between white and black sits, in stops around the picture's own average "
                      "brightness (it follows each place's light, so night levels do not go all black); + = more black, "
                      "- = more white")
    .range(-3.0, 3.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_noir_red_Tue01Dec, 1.0, "Render",
                      "Manga look, Noir: how strongly the scene's reds (blood, damage, red lights, laser sights) stay, as "
                      "one flat strong red, 0..1 (0 = black and white only)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_noir_red_hue_tolerance_Tue01Dec, 14.0, "Render",
                      "Manga look, Noir: how far from pure red a colour's hue may be and still count as red, in degrees "
                      "(oranges start past about 20: orange lamps and their reflections stay black / white)")
    .range(2.0, 60.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_noir_streaks_Tue01Dec, 0.25, "Render",
                      "Manga look, Noir: a rough print, thin white scratches and speed streaks in the black areas, 0..1 "
                      "(0 = clean black)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_fx_ink_Tue01Dec, -1.0, "Render",
                      "Manga look (overnight Tue 1 Dec): inked effects. Muzzle flashes, explosions, sparks and impacts as "
                      "hard-edged flat colour shapes with a black ink outline, 0..1; -1 = the preset's (0: WORK IN "
                      "PROGRESS, the effect mask is not yet reliable). Effect timing and size stay Rare's")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_manga_fx_bands_Tue01Dec, -1, "Render",
                     "Manga look (overnight Tue 1 Dec): the hard steps inside an inked effect (2..4: a white-hot core, "
                     "then the effect's own colour, brighter and deeper); -1 = the preset's (3)")
    .range(-1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_manga_fx_smoke_Tue01Dec, -1.0, "Render",
                      "Manga look (overnight Tue 1 Dec): smoke and dust as flat grey steps with a soft, light outline, "
                      "0..1; -1 = the preset's (0: work in progress)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_manga_fx_callers_Tue01Dec, "825F1260", "Render",
                      "Advanced: the draw callers (hex return addresses, comma separated) whose see-through draws count "
                      "as effects for pdz_manga_fx_ink_Tue01Dec (Rare's particle batches)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_manga_split_log_Tue01Dec, false, "Debug",
                    "Log only (overnight Tue 1 Dec): every 5 s, three frames' draw sequences (caller, colour target, "
                    "pixel shader, count), to find where a level brings its 3-D picture to the back buffer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_manga_look_log_Tue01Dec, false, "Debug",
                    "Manga look: diagnostic log every 5 s (frame order around Rare's scene copy, depth captures, "
                    "view constants, centre depth, material swaps)");

namespace pdz::native::manga
{
  namespace
  {
    const char kSource[] = R"HLSL(
cbuffer Constants : register(b0)
{
  float4 out_size; // target host w, h, 1 / w, 1 / h
  float4 dep_size; // back-buffer uv -> depth-copy uv scale (x, y): the scene area's share of the depth surface; 0, 0
  float4 rect[4];  // each view's rect in depth uv: x0, y0, x1, y1
  float4 c0[4];    // Rare's per-view depth constant: 1 / P00, 1 / P11, 1 - P22, P32
  float4 p0;       // strength, outline radius (host px), fade distance (cm), tone density
  float4 p1;       // bands, saturation, mono, sharpen
  float4 p2;       // ink level (L), tone top (L), tone cell (host px), dot x aspect
  float4 p3;       // edge threshold, lightness gamma, colour gate, view count (0 = no depth: no outlines)
  float4 p4;       // busy damping, ink colour, debug view, host pixels per 720p pixel
  float4 p5;       // the output's gamma ramp as an exponent (back buffer -> displayed), its inverse, dot darkness, band mix
  float4 p6;       // (round 2) crease threshold (1 - cos angle; 0 = none), object lines (0 / 1), character line scale, foliage lines
  float4 p7;       // (round 2) texture lines (0..1), view model nearer than (cm), surface directions (0 none, 1 Rare's + depth, 2 depth only), ids captured
  float4 p8;       // (round 2) exposure (linear factor), warmth (-1..1), id target w, h
  float4 p9;       // (styles) rim strength, rim power, paint smoothing (0..1), crease width / outline width
  float4 p10;      // (styles) shadow tint strength, its OkLab a, b direction, -
  float4 p11;      // (overnight C) character crease threshold (1 - cos; 0 = p6.x), characters' creases from Rare's own
                   // surface directions (1), foliage lines only on clump silhouettes (1), -
  float4 p12;      // (overnight C4) effect ink (0..1), effect steps, smoke (0..1), effect mask present (1)
  float4 p13;      // (D) Noir on (1), the cut's bias (stops), red strength, red hue tolerance (radians)
  float4 p14;      // (D) Noir streaks (0..1), (Wed 2 Dec) normal-map ink (0..1), cavity ink (0..1), even line weight (1)
};
Texture2D<float4> t_scene : register(t0);
Texture2D<float> t_depth : register(t1);
Texture2D<float4> t_norm : register(t2); // Rare's G-buffer normals (RT1 resolve: view-space xy * 0.5 + 0.5, w = flip)
Texture2D<float> t_gdep : register(t3);  // the G-buffer pass's depth (what the light passes read)
Texture2D<uint> t_ids : register(t4);    // object ids: bits 0-13 Rare's drawable instance, 14 alpha-tested, 15 character
Texture2D<float4> t_fx : register(t5);   // (overnight C4) effect mask: r coverage, g brightness (Rare's particle draws)
SamplerState s_pt : register(s0);
SamplerState s_lin : register(s1);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
  float2 p = float2((id << 1) & 2, id & 2);
  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// The view a depth uv belongs to (split screen); its index into rect / c0.
uint ViewOf(float2 duv)
{
  uint v = 0u;
  [unroll] for (uint i = 1u; i < 4u; ++i)
  {
    if (float(i) < p3.w && all(duv >= rect[i].xy) && all(duv < rect[i].zw))
    {
      v = i;
    }
  }
  return v;
}

// 1 / view z (1 / cm) at a back-buffer uv; 0 = no geometry there (sky).
float InvZ(float2 uv)
{
  float2 duv = uv * dep_size.xy;
  uint v = ViewOf(duv);
  float k = t_depth.SampleLevel(s_pt, duv, 0.0) + c0[v].z;
  return k > 0.0 ? k / abs(c0[v].w) : 0.0;
}
// The same from the G-buffer pass's depth (in the scene texture's own layout: the back-buffer uv).
float InvZg(float2 uv)
{
  uint v = ViewOf(uv * dep_size.xy);
  float k = t_gdep.SampleLevel(s_pt, uv, 0.0) + c0[v].z;
  return k > 0.0 ? k / abs(c0[v].w) : 0.0;
}
// View-space position (cm) at a uv from the final depth.
float3 PosAt(float2 uv)
{
  float w = InvZ(uv);
  float z = w > 0.0 ? 1.0 / w : 1e6;
  uint v = ViewOf(uv * dep_size.xy);
  float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
  return float3(ndc * c0[v].xy * z, z);
}
// The surface direction at a uv: Rare's G-buffer normal where the G-buffer has this pixel, else rebuilt from the depth
// (forward-drawn things drawn after the G-buffer: hair, foliage, glass).
float3 NormalAtM(float2 uv, bool gbuf)
{
  float wf = InvZ(uv), wg = gbuf ? InvZg(uv) : -1.0;
  if (wf > 0.0 && abs(wf - wg) <= 0.004 * wf)
  {
    float4 t = t_norm.SampleLevel(s_lin, uv + 0.5 * out_size.zw, 0.0); // 2 x 2 texels: normal-map grain averaged
    // The texture holds Rare's RT1 bytes in host order; the game reads it through the fetch swizzle 3012 (x = z):
    // normal x / y = host z / y, the exponent = host x, the flip = host w.
    float2 xy = t.zy * 2.0 - 1.0;
    xy = t.w > 0.0 ? -xy : xy;
    return float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
  }
  float2 dx = float2(out_size.z, 0.0), dy = float2(0.0, out_size.w);
  float3 n = cross(PosAt(uv + dx) - PosAt(uv - dx), PosAt(uv - dy) - PosAt(uv + dy));
  float l = length(n);
  return l > 0.0 ? n / l : float3(0.0, 0.0, 1.0);
}
float3 NormalAt(float2 uv) { return NormalAtM(uv, p7.z < 1.5); }
// How far the surface turns across a uv at radius r (host px): 1 - cos of the larger turn of the two axes.
float TurnAtM(float2 uv, float r, bool gbuf)
{
  float2 dx = float2(r * out_size.z, 0.0), dy = float2(0.0, r * out_size.w);
  float a = 1.0 - dot(NormalAtM(uv - dx, gbuf), NormalAtM(uv + dx, gbuf));
  float b = 1.0 - dot(NormalAtM(uv - dy, gbuf), NormalAtM(uv + dy, gbuf));
  return max(a, b);
}
float TurnAt(float2 uv, float r) { return TurnAtM(uv, r, p7.z < 1.5); }
uint IdAt(float2 uv) { return t_ids.Load(int3(min(uv * p8.zw, p8.zw - 1.0), 0)); }
// (Wed 2 Dec fix, Mansion #80) the depth for the depth lines. A see-through surface drawn after the G-buffer (Rare fades
// a rock that blocks the third-person camera; glass) writes depth but no object id: where the final depth is nearer
// than the G-buffer's and the pixel's id is not an alpha-tested or character draw's (the opaque forward draws:
// foliage, hair), the lines take the G-buffer's depth (the surface seen through it), so the faded rock's polygon edges
// are not inked across the picture. (Only here: in InvZ itself the compiler's inlining overflowed its stack.)
float InvZL(float2 uv)
{
  float w = InvZ(uv);
  // (Wed 2 Dec fix, Mansion #79) hairline cracks between Rare's mesh pieces (1-2 px of the far background showing
  // through) were inked as thin straight lines across smooth rock: a sample with nearer surfaces 2 px to both sides
  // (or above and below) takes the nearer of them
  {
    float2 ox = float2(2.0 * out_size.z, 0.0), oy = float2(0.0, 2.0 * out_size.w);
    float h = min(InvZ(uv - ox), InvZ(uv + ox)), vv = min(InvZ(uv - oy), InvZ(uv + oy));
    w = max(w, max(h, vv));
  }
  [branch] if (p7.z > 0.5 && p7.z < 1.5 && p7.w > 0.5 && w > 0.0)
  {
    float wg = InvZg(uv);
    if (wg >= 0.0 && w > wg * 1.01 + 1e-6 && (IdAt(uv) & 0xC000u) == 0u)
    {
      return wg;
    }
  }
  return w;
}

float3 SrgbToLinear(float3 c) { c = saturate(c); return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float3 LinearToSrgb(float3 c) { c = saturate(c); return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }
float3 ToOkLab(float3 c)
{
  float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
  float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
  float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
  l = pow(max(l, 0.0), 1.0 / 3.0); m = pow(max(m, 0.0), 1.0 / 3.0); s = pow(max(s, 0.0), 1.0 / 3.0);
  return float3(0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
                1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
                0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s);
}
float3 FromOkLab(float3 c)
{
  float l = c.x + 0.3963377774 * c.y + 0.2158037573 * c.z;
  float m = c.x - 0.1055613458 * c.y - 0.0638541728 * c.z;
  float s = c.x - 0.0894841775 * c.y - 1.2914855480 * c.z;
  l = l * l * l; m = m * m * m; s = s * s * s;
  return float3(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
               -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
               -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
}
// Rare's colour as displayed (the present applies the game's gamma ramp after this pass), then our exposure and
// warmth, in linear light.
float3 Graded(float3 c)
{
  float3 lin = SrgbToLinear(pow(saturate(c), p5.x)) * p8.x;
  return max(lin * float3(1.0 + 0.12 * p8.y, 1.0 + 0.02 * p8.y, 1.0 - 0.12 * p8.y), 0.0);
}
float3 HashColour(uint id)
{
  uint h = id * 2654435761u;
  return float3(float((h >> 8) & 255u), float((h >> 16) & 255u), float((h >> 24) & 255u)) / 255.0;
}

float4 ps_style(float4 pos : SV_Position) : SV_Target
{
  float2 uv = pos.xy * out_size.zw;
  float4 s4 = t_scene.Load(int3(pos.xy, 0));
  float3 src = s4.rgb;
  bool have_n = p7.z > 0.5, have_id = p7.w > 0.5;
  // (styles) Paint smoothing before the bands: a Kuwahara filter. Four quadrants around the pixel (3 x 3 bilinear
  // taps each, radius 1.5 .. 3.5 720p pixels, scaled with the resolution); the pixel takes the mean of the calmest
  // quadrant, so the photographic texture grain goes and edges stay where they are.
  float3 rare = src;
  if (p9.z > 0.0)
  {
    float2 d = (1.5 + 2.0 * p9.z) * p4.w * out_size.zw / 2.0;
    float3 best = src;
    float best_v = 1e9;
    [unroll] for (int qd = 0; qd < 4; ++qd)
    {
      float2 sg = float2((qd & 1) != 0 ? 1.0 : -1.0, (qd & 2) != 0 ? 1.0 : -1.0);
      float3 m = 0.0, m2 = 0.0;
      [unroll] for (int yy = 0; yy < 3; ++yy)
      {
        [unroll] for (int xx = 0; xx < 3; ++xx)
        {
          float3 c = t_scene.SampleLevel(s_lin, uv + sg * float2(xx, yy) * d, 0.0).rgb;
          m += c;
          m2 += c * c;
        }
      }
      m /= 9.0;
      float v = dot(m2 / 9.0 - m * m, float3(0.3, 0.59, 0.11));
      if (v < best_v)
      {
        best_v = v;
        best = m;
      }
    }
    src = lerp(src, best, p9.z);
  }

  float ink = 0.0, ink_depth = 0.0, ink_crease = 0.0, ink_obj = 0.0;
  float depth_view = 1.0;
  bool vm = false;
  uint idc = 0u;
  if (p3.w > 0.5)
  {
    float wc = InvZL(uv);
    depth_view = wc > 0.0 ? saturate(log2(1.0 / wc / 50.0) / 10.0) : 1.0;
    vm = wc > 0.0 && 1.0 / wc < p7.y;
    if (have_id)
    {
      idc = IdAt(uv);
    }
    if (p0.y > 0.0 && wc > 0.0)
    {
      // thicker up close (3 m reference), thinner far away; (Wed 2 Dec) Comic (p14.w): an even weight, the range narrowed
      float r = p0.y * (p14.w > 0.5 ? clamp(300.0 * wc, 0.8, 1.3) : clamp(300.0 * wc, 0.5, 2.0));
      // Characters (round 2): their lines a little thicker; alpha-tested draws (foliage) take the foliage setting.
      bool chr = false, fol = false, cchr = false;
      uint ia = 0u, ib = 0u, ic = 0u, ie = 0u;
      if (have_id)
      {
        float rc = r * p6.z;
        float2 ex = float2(rc * out_size.z, 0.0), ey = float2(0.0, rc * out_size.w);
        ia = IdAt(uv - ex); ib = IdAt(uv + ex); ic = IdAt(uv - ey); ie = IdAt(uv + ey);
        chr = ((idc | ia | ib | ic | ie) & 0x8000u) != 0u;
        cchr = (idc & 0x8000u) != 0u;
        fol = (idc & 0x4000u) != 0u;
        r = chr ? rc : r;
      }
      float2 dx = float2(r * out_size.z, 0.0), dy = float2(0.0, r * out_size.w);
      float wl = InvZL(uv - dx), wr = InvZL(uv + dx), wu = InvZL(uv - dy), wd = InvZL(uv + dy);
      float wa = InvZL(uv - dx - dy), wb = InvZL(uv + dx + dy), we = InvZL(uv + dx - dy), wf = InvZL(uv - dx + dy);
      float e = max(max(abs(wl + wr - 2.0 * wc), abs(wu + wd - 2.0 * wc)),
                    0.7 * max(abs(wa + wb - 2.0 * wc), abs(we + wf - 2.0 * wc))) / wc;
      ink_depth = smoothstep(p3.x, 2.0 * p3.x, e);
      // Busy places (alpha-tested foliage): most neighbours jump; damp the lines there.
      float j = 0.2 * wc;
      float jumps = step(j, abs(wl - wc)) + step(j, abs(wr - wc)) + step(j, abs(wu - wc)) + step(j, abs(wd - wc)) +
                    step(j, abs(wa - wc)) + step(j, abs(wb - wc)) + step(j, abs(we - wc)) + step(j, abs(wf - wc));
      float damp = jumps > 4.5 ? p4.x : 1.0;
      damp = fol ? min(damp, p6.w) : damp;
      // (overnight C6) foliage: lines only on a clump's silhouette (a neighbour that is not foliage, the sky, or much
      // farther), never between the leaves inside a clump
      if (fol && p11.z > 0.5)
      {
        bool nf = ((ia & ib & ic & ie) & 0x4000u) == 0u;
        float wmin = min(min(min(wl, wr), min(wu, wd)), min(min(wa, wb), min(we, wf)));
        bool edge = nf || wmin <= 0.0 || wmin < 0.6 * wc;
        damp = edge ? damp : 0.0;
      }
      // Colour gate: a depth edge with no colour edge (hidden by smoke, glass, a flat-coloured corner) inks less.
      if (p3.z > 0.0)
      {
        float3 cl = t_scene.SampleLevel(s_lin, uv - dx, 0.0).rgb, cr = t_scene.SampleLevel(s_lin, uv + dx, 0.0).rgb;
        float3 cu = t_scene.SampleLevel(s_lin, uv - dy, 0.0).rgb, cd = t_scene.SampleLevel(s_lin, uv + dy, 0.0).rgb;
        float g = max(max(length(cl - cr), length(cu - cd)), max(length(cl - src), length(cu - src)));
        ink_depth *= lerp(1.0 - p3.z, 1.0, saturate(g * 8.0));
      }
      // Creases (round 2): where Rare's surface direction turns sharply, across half the line width and across 1.5 x it
      // (a turn that holds at both scales is a real edge; normal-map grain does not hold).
      float turn = 0.0;
      bool need_turn = have_n && (p6.x > 0.0 || (have_id && p6.y > 0.5));
      if (need_turn)
      {
        // (directions from the depth alone have no texture grain: one scale is enough there)
        float rcr = r * p9.w; // (styles) the crease / inner lines' own width
        // (overnight C2 / C3) characters: their creases from Rare's own surface directions (their normal maps: cloth
        // folds, seams, belts, mask edges) even with flat materials, at both scales (grain does not hold), and a
        // higher angle (smooth skin does not ink); the depth-rebuilt directions inked the faces' polygon facets
        bool gchr = cchr && p11.y > 0.5;
        // (the larger of that and the directions rebuilt from the depth: a bone-attached prop's hard edges, ~90 deg, still
        // ink at the character angle; a face's polygon facets, well under it, do not)
        // (a real branch: HLSL's ?: evaluates both sides, which doubled the pass's cost)
        [branch] if (gchr)
        {
          turn = max(min(TurnAtM(uv, 0.5 * rcr, true), TurnAtM(uv, 1.5 * rcr, true)), TurnAtM(uv, rcr, false));
        }
        else
        {
          [branch] if (p7.z > 1.5)
          {
            turn = TurnAt(uv, rcr);
          }
          else
          {
            turn = min(TurnAt(uv, 0.5 * rcr), TurnAt(uv, 1.5 * rcr));
          }
        }
        float th = cchr && p11.x > 0.0 ? p11.x : p6.x;
        ink_crease = th > 0.0 ? smoothstep(th, 1.6 * th, turn) : 0.0;
        // (Wed 2 Dec fix, Mansion #79) the world's creases from Rare's normals also caught the normal maps' seams: thin
        // straight hairlines across smooth rock, where the surface itself does not bend. A world crease now needs the
        // surface rebuilt from the depth to turn about as much as Rare's directions do (a real corner does; a seam on
        // smoothly curved rock does not).
        [branch] if (!gchr && !cchr && p7.z < 1.5 && ink_crease > 0.0)
        {
          float tz = TurnAtM(uv, rcr, false);
          ink_crease *= smoothstep(0.3, 0.6, tz / max(turn, 1e-4)) * smoothstep(0.5 * th, 0.8 * th, tz);
        }
      }
      // Object lines (round 2): a different object at a neighbour, where the surface also breaks (a small depth step,
      // a bend, a turn of the normal): never along a seam inside one flat wall or floor.
      if (have_id && p6.y > 0.5)
      {
        uint i1 = IdAt(uv - dx), i2 = IdAt(uv + dx), i3 = IdAt(uv - dy), i4 = IdAt(uv + dy);
        uint m = 0x3FFFu;
        // (overnight C2) a character's parts (face, eyes, mouth, hair, body, the gun in hand) are one object: no line
        // between them (the depth outline still goes round the figure); and (AA) the line's strength follows how many
        // neighbours differ, so its edge steps less
        float n_other = (((i1 ^ idc) & m) != 0u && (i1 & idc & 0x8000u) == 0u ? 1.0 : 0.0) +
                        (((i2 ^ idc) & m) != 0u && (i2 & idc & 0x8000u) == 0u ? 1.0 : 0.0) +
                        (((i3 ^ idc) & m) != 0u && (i3 & idc & 0x8000u) == 0u ? 1.0 : 0.0) +
                        (((i4 ^ idc) & m) != 0u && (i4 & idc & 0x8000u) == 0u ? 1.0 : 0.0);
        bool other = n_other > 0.5;
        float step_z = max(max(abs(wl - wc), abs(wr - wc)), max(abs(wu - wc), abs(wd - wc))) / wc;
        float brk = max(max(smoothstep(0.1 * p3.x, 0.3 * p3.x, e), smoothstep(0.01, 0.03, step_z)),
                        need_turn ? smoothstep(0.005, 0.02, turn) : 0.0);
        ink_obj = other ? brk * saturate(0.4 + 0.3 * n_other) : 0.0;
      }
      ink = max(max(ink_depth, ink_crease), ink_obj) * damp;
      // Fade with the distance of the nearest side; outlines against the sky (skyline, mountains) reach 4 x as far.
      float wn = max(wc, max(max(max(wl, wr), max(wu, wd)), max(max(wa, wb), max(we, wf))));
      float wsky = min(min(min(wl, wr), min(wu, wd)), min(min(wa, wb), min(we, wf)));
      float fade = wsky > 0.0 ? p0.z : 4.0 * p0.z;
      float near = 1.0 - smoothstep(0.5 * fade, fade, 1.0 / wn);
      ink *= near;
      // Texture lines (round 2, optional): thin lines where Rare's texture colour changes sharply.
      if (p7.x > 0.0)
      {
        float2 tx = float2(out_size.z, 0.0), ty = float2(0.0, out_size.w);
        float3 k = float3(0.2126, 0.7152, 0.0722);
        float la = dot(t_scene.SampleLevel(s_pt, uv - tx, 0.0).rgb, k), lb = dot(t_scene.SampleLevel(s_pt, uv + tx, 0.0).rgb, k);
        float lc = dot(t_scene.SampleLevel(s_pt, uv - ty, 0.0).rgb, k), ld = dot(t_scene.SampleLevel(s_pt, uv + ty, 0.0).rgb, k);
        float g = length(float2(lb - la, ld - lc));
        ink = max(ink, smoothstep(0.12, 0.3, g) * p7.x * damp * near);
      }
      // (Wed 2 Dec) Comic: the world's normal-map detail (Rare's G-buffer directions with their bumps): a turn that holds
      // at one and two 720p pixels is a seam, groove or carved edge (grain does not hold at both); and the cavity: the
      // directions converging into a groove or a recess (left side facing right, right side facing left, and so on)
      [branch] if (have_n && !cchr && !fol && (p14.y > 0.0 || p14.z > 0.0))
      {
        float s1 = p4.w, s2 = 2.0 * p4.w;
        [branch] if (p14.y > 0.0)
        {
          float nt = min(TurnAtM(uv, s1, true), TurnAtM(uv, s2, true));
          // (Wed 2 Dec fix, Mansion #79) a groove has the same surface on both sides; a normal map's UV seam is a step
          // (each side keeps its own direction) and drew long straight hairlines: the turn must not hold 4 px out
          nt *= 1.0 - smoothstep(0.5, 0.9, TurnAtM(uv, 4.0 * s1, true) / max(nt, 1e-4));
          // (Wed 2 Dec, even weight) only clear grooves and edges, and never heavier than a mid-grey stroke: rough rock's
          // bumps turn at both scales too, and inked them as thick black scribbles heavier than the outlines
          ink = max(ink, smoothstep(0.09, 0.2, nt) * 0.6 * p14.y * near);
        }
        [branch] if (p14.z > 0.0)
        {
          float2 ox = float2(s1 * out_size.z, 0.0), oy = float2(0.0, s1 * out_size.w);
          float3 nl = NormalAtM(uv - ox, true), nr = NormalAtM(uv + ox, true);
          float3 nu = NormalAtM(uv - oy, true), nd = NormalAtM(uv + oy, true);
          float conc = (nl.x - nr.x) + (nd.y - nu.y); // > 0: the surface folds in (a groove, a recess)
          ink = max(ink, smoothstep(0.12, 0.4, conc) * 0.45 * p14.z * near);
        }
      }
    }
  }

  // Tone: OkLab lightness with a gamma (manga darker, reveal brighter), bands, saturation.
  float3 lab = ToOkLab(Graded(src));
  float L = pow(saturate(lab.x), p3.y);
  float Lb = L;
  if (p1.x >= 1.0)
  {
    // The bands follow a slightly blurred lightness (texture grain does not break them up); the grain is added back
    // at half strength.
    float2 o = 0.75 * p4.w * out_size.zw;
    float3 blur = 0.25 * (t_scene.SampleLevel(s_lin, uv + float2(o.x, o.y), 0.0).rgb +
                          t_scene.SampleLevel(s_lin, uv + float2(-o.x, o.y), 0.0).rgb +
                          t_scene.SampleLevel(s_lin, uv + float2(o.x, -o.y), 0.0).rgb +
                          t_scene.SampleLevel(s_lin, uv + float2(-o.x, -o.y), 0.0).rgb);
    float Ls = pow(saturate(ToOkLab(Graded(blur)).x), p3.y);
    float f = Ls * p1.x - 0.5; // each band shows its middle value: the mean lightness is kept
    float b = floor(f);
    float band = saturate((b + smoothstep(0.4, 0.6, f - b) + 0.5) / p1.x);
    Lb = lerp(L, saturate(band + 0.5 * (L - Ls)), p5.w);
  }
  lab.x = Lb;
  lab.yz *= p1.z > 0.5 ? 0.0 : p1.y;
  // (styles) cool shadows: the darker the pixel, the more its chroma leans towards the tint's hue (lit colours keep
  // theirs)
  if (p10.x > 0.0)
  {
    float sh = (1.0 - smoothstep(0.18, 0.62, Lb)) * p10.x;
    lab.yz = lerp(lab.yz, lab.yz * 0.6 + p10.yz * 0.07, sh);
  }
  float3 col = LinearToSrgb(FromOkLab(lab));
  // (styles) A light rim where the surface turns away from the camera, strongest at silhouettes against a farther
  // background: characters and props get it, flat walls barely.
  if (p9.x > 0.0 && have_n && p3.w > 0.5 && !vm)
  {
    float wc = InvZ(uv);
    if (wc > 0.0)
    {
      // the view ray in Rare's view space (the G-buffer normals' space: z negative ahead, x against the screen's u)
      uint vv = ViewOf(uv * dep_size.xy);
      float zr = -1.0 / wc;
      float3 P = float3((1.0 - 2.0 * uv.x) * c0[vv].x * zr, (1.0 - 2.0 * uv.y) * c0[vv].y * zr, zr);
      float3 N = NormalAt(uv);
      float rim = pow(1.0 - saturate(dot(N, -normalize(P))), p9.y);
      float2 o = 3.0 * p4.w * out_size.zw;
      float wfar = min(min(InvZ(uv - float2(o.x, 0.0)), InvZ(uv + float2(o.x, 0.0))),
                       min(InvZ(uv - float2(0.0, o.y)), InvZ(uv + float2(0.0, o.y))));
      float sil = smoothstep(0.04, 0.2, (wc - wfar) / wc);
      col = saturate(col + rim * p9.x * lerp(0.2, 1.0, sil));
    }
  }

  // Darkest values: solid ink. Mid shadows: screen-aligned dots at 45 degrees, dot area = coverage.
  // (round 2) The view model (Jo's arms and gun) keeps its shape: solid ink only in its darkest third, no dots.
  float ink_level = vm ? 0.3 * p2.x : p2.x;
  // (Wed 2 Dec) Comic: solid ink is for true spot blacks, never on a character (their shadow side is a darker version
  // of their own colour)
  ink_level = (p14.w > 0.5 && (idc & 0x8000u) != 0u) ? 0.0 : ink_level;
  float solid = 1.0 - smoothstep(ink_level - 0.025, ink_level + 0.025, L);
  float cov = vm ? 0.0 : 0.5 * p0.w * (1.0 - smoothstep(p2.x, p2.y, L)); // at most half a cell: shadows stay readable
  float dots = 0.0;
  if (cov > 0.002)
  {
    float2 q = float2(pos.x * p2.w, pos.y);
    float2 g = float2(q.x + q.y, q.y - q.x) * (0.70710678 / p2.z);
    float d = length(frac(g) - 0.5);
    float rr = sqrt(saturate(cov) * 0.31830989);
    float aa = 0.75 / p2.z;
    dots = (1.0 - smoothstep(rr - aa, rr + aa, d)) * p5.z;
  }
  float3 outc = lerp(col, p4.y.xxx, saturate(max(max(solid, ink), dots)));
  // (Part D) Noir: stark black-and-white ink with red as the only colour. The cut sits around the picture's own average
  // brightness (16 taps spread over the frame, the same for every pixel: a night level is cut around its own light),
  // with the bias in stops; the scene's reds stay as one flat strong red; the ink lines stay black; optional thin white
  // scratches and streaks in the black areas.
  if (p13.x > 0.5)
  {
    float mean = 0.0;
    [unroll] for (int ti = 0; ti < 16; ++ti)
    {
      float2 tuv = float2(((ti & 3) + 0.5) * 0.25, ((ti >> 2) + 0.5) * 0.25);
      mean += dot(Graded(t_scene.SampleLevel(s_lin, tuv, 0.0).rgb), float3(0.2126, 0.7152, 0.0722));
    }
    mean /= 16.0;
    float cut = clamp(mean * 0.85 * exp2(p13.y), 0.012, 0.5);
    float lum = dot(Graded(src), float3(0.2126, 0.7152, 0.0722));
    float white = smoothstep(cut * 0.88, cut * 1.12, lum);
    float3 labr = ToOkLab(Graded(src));
    float chroma = length(labr.yz);
    float hue = atan2(labr.z, labr.y); // OkLab: pure red near 0.5 rad
    float dh = abs(atan2(sin(hue - 0.5), cos(hue - 0.5)));
    float redness = smoothstep(0.08, 0.14, chroma) * (1.0 - smoothstep(0.7 * p13.w, p13.w, dh)) * p13.z;
    float3 nc = lerp(white.xxx, float3(0.86, 0.06, 0.05), redness);
    if (p14.x > 0.0)
    {
      // thin white scratches: long, slightly slanted streaks on a sparse random set of lines, broken along their
      // length, only where the picture is black
      float2 q = pos.xy / max(p4.w, 1.0);
      float lane = floor(q.y * 0.5 + q.x * 0.035);
      float h = frac(sin(lane * 12.9898) * 43758.5453);
      float along = frac(sin(floor(q.x / 37.0 + h * 17.0) * 78.233 + lane) * 24634.6345);
      float across = abs(frac(q.y * 0.5 + q.x * 0.035) - 0.5);
      float streak = step(h, 0.07 * p14.x) * step(0.45, along) * (1.0 - smoothstep(0.03, 0.09, across));
      nc = lerp(nc, 1.0.xxx, streak * (1.0 - white) * (1.0 - redness) * 0.9);
    }
    outc = lerp(nc, p4.y.xxx, saturate(ink));
  }
  // (overnight C4) Inked effects (Rare's particle draws wrote their coverage r and brightness g into t_fx): inside an
  // effect, flat colour in hard steps by its brightness (a white-hot core, then the effect's own hue, bright, then
  // deeper); a black ink line where the effect's edge crosses; smoke and dust (coverage without light) as flat grey
  // steps with a soft, light line. Timing and size stay Rare's: only how the pixels are painted changes.
  int dbg = int(p4.z + 0.5);
  if (dbg == 2)
  {
    outc = depth_view.xxx;
  }
  else if (dbg == 1)
  {
    outc = (1.0 - ink).xxx;
  }
  else if (dbg == 3)
  {
    outc = have_id ? (idc == 0u ? float3(0.5, 0.5, 0.5) : HashColour(idc & 0x3FFFu)) : float3(1.0, 0.0, 1.0);
    outc = (idc & 0x8000u) != 0u ? lerp(outc, float3(1.0, 0.0, 0.0), 0.6) : outc;
    outc = (idc & 0x4000u) != 0u ? lerp(outc, float3(0.0, 1.0, 0.0), 0.6) : outc;
    outc = lerp(outc, 0.0.xxx, saturate(ink));
  }
  else if (dbg == 4)
  {
    outc = have_n && p3.w > 0.5 ? NormalAt(uv) * 0.5 + 0.5 : float3(1.0, 0.0, 1.0);
  }
  else if (dbg == 5)
  {
    outc = float3(1.0 - ink_crease, 1.0 - ink_obj, 1.0 - ink_depth);
  }
  else if (dbg == 6)
  {
    outc = vm ? float3(1.0, 0.3, 0.3) : col;
  }

  // The display gamma's inverse back (the present applies it again).
  return float4(lerp(src, pow(saturate(outc), p5.y), dbg >= 2 ? 1.0 : p0.x), s4.a);
}

// (overnight C4) Comic's inked effects, on the back buffer after Rare's particles (ps_fx): t_fx holds what Rare's particle
// draws covered (r) and how bright they were there (g). Inside an effect: flat colour in hard steps by its brightness (a
// white-hot core, then the effect's own hue, bright, then deeper); a black ink line where its edge crosses; smoke and
// dust (coverage without light) as flat grey steps with a soft, light line. Timing and size stay Rare's.
float3 FxInk(float2 uv, float3 col, inout float3 fx_dbg)
{
  float3 outc = col;
  if (p12.w > 0.5 && (p12.x > 0.0 || p12.z > 0.0))
  {
    // the hot part (r: coverage, g: brightness x coverage): inside where the brightness passes 0.3; smoke: dense
    // coverage (r past 0.45) with little light of its own (g under 0.12)
    float rr = 1.5 * p4.w;
    float2 ex = float2(rr * out_size.z, 0.0), ey = float2(0.0, rr * out_size.w);
    float4 m0 = t_fx.SampleLevel(s_lin, uv, 0.0);
    float4 ma = t_fx.SampleLevel(s_lin, uv - ex, 0.0), mb = t_fx.SampleLevel(s_lin, uv + ex, 0.0);
    float4 mc = t_fx.SampleLevel(s_lin, uv - ey, 0.0), md = t_fx.SampleLevel(s_lin, uv + ey, 0.0);
    const float th = 0.3;
    float gmx = max(max(max(ma.g, mb.g), max(mc.g, md.g)), m0.g), gmn = min(min(min(ma.g, mb.g), min(mc.g, md.g)), m0.g);
    // a hard iso-line: Rare's glows are soft and wide, so the line is where the thresholded mask changes within the
    // radius (whatever the gradient), not where the brightness changes fast
    float hot_edge = (gmx >= th && gmn < th) ? 1.0 : 0.0;
    bool hot = m0.g >= th;
    float sm0 = m0.r * (1.0 - smoothstep(0.08, 0.16, m0.g));
    float smx = max(max(max(ma.r, mb.r), max(mc.r, md.r)), m0.r), smn = min(min(min(ma.r, mb.r), min(mc.r, md.r)), m0.r);
    float smoke_edge = (smx >= 0.45 && smn < 0.45 && gmx < 0.16) ? 1.0 : 0.0;
    if (hot && p12.x > 0.0)
    {
      float3 lab = ToOkLab(col);
      float2 hue = length(lab.yz) > 1e-4 ? normalize(lab.yz) : float2(0.12, 0.08); // no hue: a warm orange
      float steps = clamp(p12.y, 2.0, 4.0);
      float band = floor(saturate((m0.g - th) / (1.0 - th)) * steps * 0.999); // 0 .. steps - 1
      float top = steps - 1.0;
      float Lb = band >= top ? 0.99 : lerp(0.66, 0.9, band / max(top - 1.0, 1.0));
      float ch = band >= top ? 0.0 : lerp(0.2, 0.14, band / max(top - 1.0, 1.0));
      outc = lerp(outc, max(FromOkLab(float3(Lb, hue * ch)), 0.0), p12.x);
    }
    else if (sm0 > 0.45 && p12.z > 0.0)
    {
      float g = dot(col, float3(0.2126, 0.7152, 0.0722));
      float lv = (floor(saturate(pow(g, 0.45)) * 3.0 * 0.999) + 0.5) / 3.0;
      float grey = 0.3 + 0.5 * lv;
      outc = lerp(outc, (grey * grey).xxx, 0.5 * p12.z);
    }
    outc = lerp(outc, 0.0.xxx, saturate(hot_edge * p12.x));
    outc = lerp(outc, 0.3.xxx, saturate(smoke_edge * 0.5 * p12.z));
    fx_dbg = float3(hot ? 1.0 : 0.0, hot_edge, sm0 > 0.45 ? 1.0 : 0.0);
  }
  return outc;
}

float4 ps_fx(float4 pos : SV_Position) : SV_Target
{
  float2 uv = pos.xy * out_size.zw;
  float4 s4 = t_scene.Load(int3(pos.xy, 0));
  float rr = 1.6 * p4.w;
  float2 ex = float2(rr * out_size.z, 0.0), ey = float2(0.0, rr * out_size.w);
  float m = max(max(t_fx.SampleLevel(s_lin, uv, 0.0).r, t_fx.SampleLevel(s_lin, uv, 0.0).g),
                max(max(t_fx.SampleLevel(s_lin, uv - ex, 0.0).r, t_fx.SampleLevel(s_lin, uv + ex, 0.0).r),
                    max(t_fx.SampleLevel(s_lin, uv - ey, 0.0).r, t_fx.SampleLevel(s_lin, uv + ey, 0.0).r)));
  int dbg = int(p4.z + 0.5);
  if (m < 0.02 && dbg != 7)
  {
    return s4; // no effect here: the picture as it is
  }
  float3 col = SrgbToLinear(pow(saturate(s4.rgb), p5.x));
  float3 fx_dbg = 0.0;
  float3 outc = FxInk(uv, col, fx_dbg);
  if (dbg == 7)
  {
    outc = fx_dbg + col * 0.25; // red: an effect's hot inside, green: its inked edge, blue: smoke
  }
  else if (dbg == 8)
  {
    outc = lerp(outc, float3(1.0, 0.0, 1.0), 0.5); // the pixels this pass looks at (magenta)
  }
  return float4(pow(LinearToSrgb(outc), p5.y), s4.a);
}

float4 ps_sharpen(float4 pos : SV_Position) : SV_Target
{
  int2 p = int2(pos.xy);
  int2 hi = int2(out_size.xy) - 1;
  float4 c4 = t_scene.Load(int3(p, 0));
  float3 c = c4.rgb;
  float3 n = t_scene.Load(int3(clamp(p + int2(0, -1), 0, hi), 0)).rgb;
  float3 s = t_scene.Load(int3(clamp(p + int2(0, 1), 0, hi), 0)).rgb;
  float3 e = t_scene.Load(int3(clamp(p + int2(1, 0), 0, hi), 0)).rgb;
  float3 w = t_scene.Load(int3(clamp(p + int2(-1, 0), 0, hi), 0)).rgb;
  float k = p1.w;
  float3 o = c * (1.0 + 4.0 * k) - k * (n + s + e + w);
  float3 mn = min(c, min(min(n, s), min(e, w))), mx = max(c, max(max(n, s), max(e, w)));
  return float4(clamp(o, mn, mx), c4.a);
}
)HLSL";

    struct Constants
    {
      float out_size[4];
      float dep_size[4];
      float rect[4][4];
      float c0[4][4];
      float p0[4], p1[4], p2[4], p3[4], p4[4], p5[4];
      float p6[4], p7[4], p8[4]; // round 2
      float p9[4];               // styles: rim, rim power, paint smoothing, crease width / outline width
      float p10[4];              // styles: shadow tint, its OkLab a / b direction, -
      float p11[4];              // overnight C: character crease threshold, characters' own directions, foliage silhouettes, -
      float p12[4];              // overnight C4: effect ink, effect steps, smoke, mask present
      float p13[4];              // D: Noir on, cut bias, red strength, red hue tolerance
      float p14[4];              // D: Noir streaks
    };
    static_assert(sizeof(Constants) == 25 * 16);

    // The look's values after the preset and the user's overrides.
    struct Look
    {
      bool reveal = false;
      float strength = 1.0f;
      float outline_px = 1.5f; // 720p pixels
      float fade_m = 40.0f;
      float tone = 1.0f;
      int32_t bands = 4;
      float saturation = 0.6f;
      bool mono = false;
      float ink_level = 0.08f;
      float tone_top = 0.42f;
      float tone_cell_px = 4.0f; // 720p pixels
      float edge = 0.01f;
      float gamma = 0.8f;
      float colour_gate = 0.5f;
      float busy = 0.4f;
      float ink_colour = 0.03f;
      float sharpen = 0.2f;
      float dot_dark = 0.8f;  // how dark a dot is (1 = ink)
      float band_mix = 0.75f; // how much of the banded lightness replaces Rare's
      // round 2
      bool xiii = false;
      float crease_deg = 45.0f; // 0 = none
      bool object_lines = true;
      float char_scale = 1.3f;
      float foliage = 0.4f;
      float texture_lines = 0.0f;
      float exposure = 0.0f; // stops
      float warmth = 0.0f;
      // styles (Tue 1 Dec)
      float rim = 0.0f;
      float rim_power = 3.0f;
      float paint = 0.0f;
      float crease_px = -1.0f; // -1 = the outline width
      float shadow_tint = 0.0f;
      float shadow_hue = 285.0f;
      // overnight C (Tue 1 / Wed 2 Dec)
      float char_crease_deg = 0.0f; // characters' own crease angle (0 = the crease angle)
      bool char_folds = false;      // characters keep their normal maps and their creases read them
      bool foliage_silhouette = false; // foliage lines only on clump silhouettes
      bool noir = false;      // (D) the manga preset: stark black-and-white ink, red the only colour
      float fx_ink = 0.0f;    // (C4) inked effects
      float normal_ink = 0.0f; // (Wed 2 Dec) ink from the world's normal maps
      float cavity = 0.0f;     // (Wed 2 Dec) cavity ink
      int32_t fx_bands = 3;
      float fx_smoke = 0.0f;
    };

    Look Resolve()
    {
      Look k;
      const std::string &preset = REXCVAR_GET(pdz_manga_preset_Tue01Dec);
      // (styles, Tue 1 Dec) the presets are manga / xiii / original: "reveal" and "rareart" mean manga now
      k.reveal = false;
      k.xiii = preset == "xiii" || preset == "comic"; // (Wed 2 Dec) "comic": the public name of "xiii"
      // "round2" (testing only, not in the list): the cover build's manga exactly (the struct's values), for
      // side-by-side shots on one frozen moment
      if (preset == "round2")
      {
        k.char_scale = 1.0f; // characters could not be told apart then
      }
      else if (IsNoirPreset(preset))
      {
        // (Part D, Wed 2 Dec) "manga" is now Noir: stark black-and-white ink with red as the only colour. Comic's line
        // work, thicker and bolder (characters, foliage and creases as in Comic), then every pixel cut to white or
        // solid black around the picture's own average brightness, the scene's reds kept as one flat strong red.
        k.xiii = true; // Comic's materials (flat normals, no shine) and line rules
        k.noir = true;
      }
      else if (!k.xiii && preset != "original")
      {
        // "manga": a drawn manga / illustration style. Thick, fully black silhouettes and object outlines with
        // thinner inner lines; the cel lighting's 2-3 tones (native_manga_cel_Tue01Dec.cpp) and its crisp toon
        // highlights; cool shadows; a thin rim; paint smoothing that removes the photographic grain; solid black
        // spot shadows; light screentone only in the mid-to-deep shadows; clean, slightly richer colour (no colour
        // bands: the light is banded, not the textures). Tuned by eye on the styles spots.
        k.strength = 1.0f;
        k.outline_px = 2.6f;
        k.fade_m = 90.0f;
        k.tone = 0.55f;
        k.bands = 0;
        k.saturation = 1.12f;
        k.ink_level = 0.06f;
        k.tone_top = 0.3f;
        k.tone_cell_px = 3.5f;
        k.edge = 0.01f;
        k.gamma = 0.8f;
        k.colour_gate = 0.15f;
        k.busy = 0.45f;
        k.ink_colour = 0.0f;
        k.sharpen = 0.1f;
        k.dot_dark = 0.55f;
        k.band_mix = 0.0f;
        k.crease_deg = 40.0f;
        k.object_lines = true;
        k.char_scale = 1.5f;
        k.foliage = 0.4f;
        k.rim = 0.2f;
        k.rim_power = 3.0f;
        k.paint = 0.8f;
        k.crease_px = 1.1f;
        k.shadow_tint = 0.4f;
      }
      if (k.reveal)
      {
        k.strength = 1.0f;
        k.outline_px = 2.0f;
        k.fade_m = 60.0f;
        k.tone = 0.0f;
        k.bands = 5;
        k.saturation = 1.35f;
        k.ink_level = 0.06f;
        k.tone_top = 0.35f;
        k.edge = 0.012f;
        k.gamma = 0.9f;
        k.colour_gate = 0.4f;
        k.busy = 0.5f;
        k.ink_colour = 0.04f;
        k.sharpen = 0.15f;
        k.dot_dark = 0.6f;
        k.band_mix = 0.85f;
        k.crease_deg = 35.0f;
        k.foliage = 0.5f;
      }
      if (k.xiii)
      {
        // Round 2: bright, warm and flat; bold black lines everywhere (outlines, creases, objects), no screentone, no
        // bands. Started from the brief's numbers (tone 0, outline 3.0, fade 100, edge 0.6, bands 0, saturation 1.3,
        // ink 0.03, sharpen 0.25) and tuned by eye on the round-2 spots.
        k.strength = 1.0f;
        k.outline_px = 2.0f; // (Wed 2 Dec round 2) bold, not chunky at 4K (was 3.0)
        k.crease_px = 1.0f;
        k.fade_m = 100.0f;
        k.tone = 0.0f;
        k.bands = 0;
        k.saturation = 1.3f;
        k.ink_level = 0.03f;
        k.tone_top = 0.08f;
        k.edge = 0.6f;
        k.gamma = 0.8f;
        k.colour_gate = 0.3f;
        k.busy = 0.5f;
        k.ink_colour = 0.02f;
        k.sharpen = 0.25f;
        k.dot_dark = 0.0f;
        k.band_mix = 0.0f;
        k.crease_deg = 50.0f; // (Wed 2 Dec round 2) a smooth rock's facets are not inked (was 35; 45 let one back)
        k.foliage = 0.5f;
        k.exposure = 1.0f;
        k.warmth = 0.45f;
        // (overnight C) "Comic": thinner lines on characters (hands and guns not swallowed), their folds and seams
        // from their own normal maps, smooth skin left clean; foliage inked on its clumps' silhouettes only
        k.char_scale = 1.0f; // (Wed 2 Dec round 2) Jo's arms and hair not swallowed (was 1.1)
        k.char_crease_deg = 48.0f;
        k.char_folds = true;
        k.foliage_silhouette = true;
        // (Wed 2 Dec) Rare's world detail back as ink: seams, grooves and carvings from the normal maps, cavities
        k.normal_ink = 0.7f;
        k.cavity = 0.5f;
        // (C4, unfinished: the effect mask comes back nearly empty at the effects pass; SUMMARY.md) inked effects off in
        // the preset, pdz_manga_fx_ink_Tue01Dec = 1 to try them
        k.fx_ink = 0.0f;
        k.fx_smoke = 0.0f;
      }
      if (k.noir)
      {
        k.outline_px = 4.2f;  // thicker and bolder than Comic's 3.0
        k.crease_px = 2.0f;
        k.char_scale = 1.0f;
        k.fade_m = 140.0f;
        k.exposure = 0.3f;
        k.warmth = 0.0f;
        k.ink_level = 0.0f;   // the cut decides black
        k.sharpen = 0.0f;
      }
      auto take = [](double v, float &out, double lo, double hi) {
        if (v >= 0.0)
        {
          out = float(std::clamp(v, lo, hi));
        }
      };
      if (preset == "original")
      {
        // The early cel-shaded look (styles, Tue 1 Dec): only the lighting is banded (cel lighting, 3 levels) and the
        // highlights are toon shapes (native_manga_cel_Tue01Dec.cpp); here: no lines, no screentone, no colour bands,
        // clean, slightly richer colour, a light rim, a touch of paint smoothing. Tuned by eye.
        k.strength = 1.0f;
        k.outline_px = 0.0f;
        k.tone = 0.0f;
        k.bands = 0;
        k.saturation = 1.18f;
        k.ink_level = 0.015f;
        k.tone_top = 0.06f;
        k.edge = 0.6f;
        k.gamma = 1.0f;
        k.colour_gate = 0.0f;
        k.ink_colour = 0.02f;
        k.sharpen = 0.08f;
        k.dot_dark = 0.0f;
        k.band_mix = 0.0f;
        k.crease_deg = 0.0f;
        k.object_lines = false;
        k.foliage = 0.0f;
        k.saturation = 1.25f;
        k.rim = 0.2f;
        k.rim_power = 4.5f; // a thin rim: a cel highlight, not an outline
        k.paint = 0.2f;
        k.shadow_tint = 0.25f;
      }
      take(REXCVAR_GET(pdz_manga_strength_Tue01Dec), k.strength, 0.0, 1.0);
      take(REXCVAR_GET(pdz_manga_outline_px_Tue01Dec), k.outline_px, 0.0, 8.0);
      take(REXCVAR_GET(pdz_manga_outline_fade_m_Tue01Dec), k.fade_m, 1.0, 1000.0);
      take(REXCVAR_GET(pdz_manga_tone_density_Tue01Dec), k.tone, 0.0, 1.0);
      take(REXCVAR_GET(pdz_manga_saturation_Tue01Dec), k.saturation, 0.0, 3.0);
      take(REXCVAR_GET(pdz_manga_ink_level_Tue01Dec), k.ink_level, 0.0, 0.5);
      take(REXCVAR_GET(pdz_manga_edge_Tue01Dec), k.edge, 0.0005, 1.0);
      take(REXCVAR_GET(pdz_manga_sharpen_Tue01Dec), k.sharpen, 0.0, 0.5);
      if (const int32_t b = REXCVAR_GET(pdz_manga_bands_Tue01Dec); b >= 0)
      {
        k.bands = std::clamp(b, 0, 12) == 1 ? 2 : std::clamp(b, 0, 12);
        k.band_mix = k.bands > 0 && k.band_mix <= 0.0f ? 0.75f : k.band_mix; // (styles) manga / original have none
      }
      k.mono = REXCVAR_GET(pdz_manga_mono_Tue01Dec);
      k.tone_top = std::max(k.tone_top, k.ink_level + 0.05f);
      take(REXCVAR_GET(pdz_manga_crease_Tue01Dec), k.crease_deg, 0.0, 89.0);
      if (const int32_t o = REXCVAR_GET(pdz_manga_object_lines_Tue01Dec); o >= 0)
      {
        k.object_lines = o != 0;
      }
      take(REXCVAR_GET(pdz_manga_char_outline_scale_Tue01Dec), k.char_scale, 0.25, 4.0);
      take(REXCVAR_GET(pdz_manga_foliage_lines_Tue01Dec), k.foliage, 0.0, 1.0);
      k.texture_lines = float(std::clamp(REXCVAR_GET(pdz_manga_texture_lines_Tue01Dec), 0.0, 1.0));
      if (const double e = REXCVAR_GET(pdz_manga_exposure_Tue01Dec); e >= -10.0)
      {
        k.exposure = float(std::clamp(e, -4.0, 4.0));
      }
      if (const double w = REXCVAR_GET(pdz_manga_warmth_Tue01Dec); w >= -10.0)
      {
        k.warmth = float(std::clamp(w, -1.0, 1.0));
      }
      take(REXCVAR_GET(pdz_manga_rim_Tue01Dec), k.rim, 0.0, 1.0);
      take(REXCVAR_GET(pdz_manga_paint_Tue01Dec), k.paint, 0.0, 1.0);
      take(REXCVAR_GET(pdz_manga_crease_px_Tue01Dec), k.crease_px, 0.0, 8.0);
      take(REXCVAR_GET(pdz_manga_char_crease_Tue01Dec), k.char_crease_deg, 0.0, 89.0);
      take(REXCVAR_GET(pdz_manga_fx_ink_Tue01Dec), k.fx_ink, 0.0, 1.0);
      take(REXCVAR_GET(pdz_manga_fx_smoke_Tue01Dec), k.fx_smoke, 0.0, 1.0);
      if (REXCVAR_GET(pdz_manga_fx_bands_Tue01Dec) >= 2)
      {
        k.fx_bands = REXCVAR_GET(pdz_manga_fx_bands_Tue01Dec);
      }
      take(REXCVAR_GET(pdz_manga_normal_ink_Wed02Dec), k.normal_ink, 0.0, 1.0);
      take(REXCVAR_GET(pdz_manga_cavity_Wed02Dec), k.cavity, 0.0, 1.0);
      if (REXCVAR_GET(pdz_manga_char_folds_Tue01Dec) >= 0)
      {
        k.char_folds = REXCVAR_GET(pdz_manga_char_folds_Tue01Dec) == 1;
      }
      take(REXCVAR_GET(pdz_manga_gamma_Tue01Dec), k.gamma, 0.3, 2.0);
      take(REXCVAR_GET(pdz_manga_shadow_tint_Tue01Dec), k.shadow_tint, 0.0, 1.0);
      take(REXCVAR_GET(pdz_manga_shadow_hue_Tue01Dec), k.shadow_hue, 0.0, 360.0);
      return k;
    }

    struct View
    {
      float rect[4]; // host pixels of the ambient draw's target (the scene-sized light buffer = the scene texture)
      float c0[4];
      uint32_t target_w, target_h; // that target's host size
    };

    struct Colour
    {
      ID3D12Resource *res = nullptr;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
      D3D12_CPU_DESCRIPTOR_HANDLE srv{}, rtv{};
    };

    struct State
    {
      // pipelines
      bool init_tried = false, ok = false;
      ID3D12RootSignature *root = nullptr;
      ID3DBlob *vs = nullptr, *ps_style = nullptr, *ps_sharpen = nullptr, *ps_fx = nullptr;
      std::unordered_map<uint32_t, ID3D12PipelineState *> pso_style, pso_sharpen, pso_fx;
      // depth copy (H1)
      ID3D12Resource *depth = nullptr;
      D3D12_RESOURCE_STATES depth_state = D3D12_RESOURCE_STATE_COMMON;
      D3D12_CPU_DESCRIPTOR_HANDLE depth_srv{};
      DXGI_FORMAT depth_format = DXGI_FORMAT_UNKNOWN;
      uint32_t depth_w = 0, depth_h = 0;
      uint64_t depth_frame = ~0ull; // device frame of the last capture
      uint32_t depth_guest = 0;     // the source surface
      // colour copies (H3)
      Colour cap, styled;
      DXGI_FORMAT colour_format = DXGI_FORMAT_UNKNOWN;
      uint32_t colour_w = 0, colour_h = 0;
      // views (H2)
      View views[4];
      uint32_t view_count = 0;
      uint64_t views_frame = ~0ull;
      // Part B substitutes: [value 0.5 / 0][kind 2D / 3D / 2D array]
      ID3D12Resource *sub_res[2][2] = {};
      D3D12_CPU_DESCRIPTOR_HANDLE sub_srv[2][3] = {};
      bool sub_tried = false;
      // stats
      uint64_t passes = 0;
      bool logged_first = false;
      bool any = false; // something to release
      // log window
      uint32_t win_copies = 0, win_fresh = 0, win_stale = 0, win_tone_only = 0;
      uint32_t win_captures = 0, win_capture_rejects = 0, win_ambient = 0;
      uint64_t win_normal_swaps = 0, win_signed_dxn = 0, win_gloss_swaps = 0, win_dxn_3d = 0, win_dxn_array = 0;
      bool log_resolves_next = true;
      uint64_t log_resolves_frame = ~0ull;
      // centre depth readback (log)
      ID3D12Resource *readback = nullptr;
      uint64_t readback_frame = 0;
      bool readback_pending = false;
      float readback_c0[4] = {};
      // frame order (log): draws into the back buffer around the copy
      uint32_t ord_frame = ~0u, ord_bb = 0;
      uint32_t ord_copies = 0, ord_before = 0, ord_after = 0, ord_first_after = 0;
      uint32_t win_frames = 0, win_f0 = 0, win_f1 = 0, win_f2 = 0;
      uint64_t win_before = 0, win_after = 0;
      uint32_t win_first_after = 0;
      std::unordered_set<uint64_t> swap_seen;
      // round 2: Rare's G-buffer normals and depth (copied at the ambient draw), the object-id target, null views
      Colour norm, gdep;
      DXGI_FORMAT norm_format = DXGI_FORMAT_UNKNOWN, gdep_format = DXGI_FORMAT_UNKNOWN;
      uint32_t norm_w = 0, norm_h = 0, gdep_w = 0, gdep_h = 0;
      uint64_t norm_frame = ~0ull;
      Colour ids;
      uint32_t ids_w = 0, ids_h = 0;
      uint64_t ids_frame = ~0ull; // cleared in this frame
      D3D12_CPU_DESCRIPTOR_HANDLE null_rtv{}, null_f4{}, null_f1{}, null_u1{};
      bool nulls_made = false;
      uint64_t want_frame = ~0ull;
      bool want_ids = false, want_normals = false;
      bool char_folds = false; // (overnight C3) characters keep their normal maps under flat materials
      // (overnight C4) the effect mask (render target 6 of the effect clones): r coverage, g brightness
      Colour fx;
      uint32_t fx_w = 0, fx_h = 0;
      uint64_t fx_frame = ~0ull;
      bool want_fx = false;
      Constants last_c{};
      uint64_t copy_frame = ~0ull, fx_pass_frame = ~0ull;
      const HostSurface *copy_target = nullptr;
      uint32_t win_fx_passes = 0;
      std::string fx_callers_text;
      std::vector<uint32_t> fx_callers;
      std::unordered_map<uint32_t, uint32_t> win_blended; // blended scene draws by caller (look log)
      uint32_t win_fx_draws = 0;
      std::chrono::steady_clock::time_point seg_start{}, seg_last{}; // (overnight C1) the per-level line
      uint32_t seg_frames = 0, seg_copies = 0, seg_lines = 0;
      bool seg_logged = false;
      uint64_t win_id_draws = 0, win_tagged = 0, win_gcaptures = 0;
    };
    State g;

    // (Wed 2 Dec) a compiled shader kept on disk: the look's main shader takes the compiler 15-20 s (it inlines every
    // line and tone function), which froze the game at the first look-on of every launch; now only once per build
    struct MemBlob final : ID3DBlob
    {
      std::vector<uint8_t> data;
      ULONG refs = 1;
      HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **out) override
      {
        *out = nullptr;
        return E_NOINTERFACE;
      }
      ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
      ULONG STDMETHODCALLTYPE Release() override
      {
        const ULONG r = --refs;
        if (!r)
        {
          delete this;
        }
        return r;
      }
      LPVOID STDMETHODCALLTYPE GetBufferPointer() override { return data.data(); }
      SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return data.size(); }
    };

    ID3DBlob *Compile(NativeDevice &dev, const char *entry, const char *target)
    {
      const uint64_t key = XXH3_64bits(kSource, sizeof(kSource) - 1) ^ XXH3_64bits(entry, std::strlen(entry)) * 31u ^
                           XXH3_64bits(target, std::strlen(target)) * 131u;
      std::filesystem::path file;
      {
        std::error_code ec;
        const std::string dir = NativeCacheDir();
        if (!dir.empty())
        {
          file = std::filesystem::path(dir) / "manga_look_Wed02Dec" / fmt::format("{}_{:016x}.dxbc", entry, key);
          std::ifstream in(file, std::ios::binary);
          if (in)
          {
            auto *b = new MemBlob;
            b->data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (!b->data.empty())
            {
              return b;
            }
            b->Release();
          }
        }
      }
      const auto t0 = std::chrono::steady_clock::now();
      ID3DBlob *code = nullptr;
      ID3DBlob *errors = nullptr;
      const HRESULT hr = dev.d3d_compile()(kSource, sizeof(kSource) - 1, "pdz_native_manga", nullptr, nullptr, entry,
                                           target, 0, 0, &code, &errors);
      REXLOG_INFO("pdz_native: manga look shader {} compiled in {:.1f} s (kept on disk for the next starts)", entry,
                  std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
      if (SUCCEEDED(hr) && code && !file.empty())
      {
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (out)
        {
          out.write(static_cast<const char *>(code->GetBufferPointer()), std::streamsize(code->GetBufferSize()));
        }
      }
      if (FAILED(hr))
      {
        REXLOG_ERROR("pdz_native: manga look D3DCompile({}, {}) failed: 0x{:08X} {}", entry, target, uint32_t(hr),
                     errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        code = nullptr;
      }
      if (errors)
      {
        errors->Release();
      }
      return code;
    }

    bool Init(NativeDevice &dev)
    {
      if (g.init_tried)
      {
        return g.ok;
      }
      g.init_tried = true;
      if (!dev.d3d_compile() || !dev.serialize_root_signature())
      {
        return false;
      }
      const auto t0 = std::chrono::steady_clock::now();
      D3D12_DESCRIPTOR_RANGE srv_range{};
      srv_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      srv_range.NumDescriptors = 6; // round 2: t2 normals, t3 G-buffer depth, t4 ids; (overnight C4) t5 effect mask
      srv_range.BaseShaderRegister = 0;
      srv_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
      D3D12_ROOT_PARAMETER params[2]{};
      params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[0].Descriptor.ShaderRegister = 0;
      params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      params[1].DescriptorTable.NumDescriptorRanges = 1;
      params[1].DescriptorTable.pDescriptorRanges = &srv_range;
      params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_STATIC_SAMPLER_DESC samplers[2]{};
      for (uint32_t i = 0; i < 2; ++i)
      {
        samplers[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
        samplers[i].ShaderRegister = i;
        samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      }
      D3D12_ROOT_SIGNATURE_DESC rs{};
      rs.NumParameters = 2;
      rs.pParameters = params;
      rs.NumStaticSamplers = 2;
      rs.pStaticSamplers = samplers;
      ID3DBlob *blob = nullptr;
      ID3DBlob *errors = nullptr;
      HRESULT hr = dev.serialize_root_signature()(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
      if (FAILED(hr))
      {
        REXLOG_ERROR("pdz_native: manga look root signature failed: 0x{:08X} {}", uint32_t(hr),
                     errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        if (errors)
        {
          errors->Release();
        }
        return false;
      }
      hr = dev.device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&g.root));
      blob->Release();
      if (FAILED(hr))
      {
        REXLOG_ERROR("pdz_native: manga look CreateRootSignature failed: 0x{:08X}", uint32_t(hr));
        g.root = nullptr;
        return false;
      }
      g.vs = Compile(dev, "vs_main", "vs_5_0");
      g.ps_style = Compile(dev, "ps_style", "ps_5_0");
      g.ps_sharpen = Compile(dev, "ps_sharpen", "ps_5_0");
      g.ps_fx = Compile(dev, "ps_fx", "ps_5_0"); // (overnight C4)
      g.ok = g.vs && g.ps_style && g.ps_sharpen && g.ps_fx;
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      REXLOG_INFO("pdz_native: manga look passes {} ({:.1f} ms to compile; pdz_manga_look_Tue01Dec)",
                  g.ok ? "ready" : "FAILED", ms);
      return g.ok;
    }

    ID3D12PipelineState *Pso(NativeDevice &dev, bool sharpen, DXGI_FORMAT format, bool fx = false)
    {
      auto &map = fx ? g.pso_fx : sharpen ? g.pso_sharpen : g.pso_style;
      if (auto it = map.find(uint32_t(format)); it != map.end())
      {
        return it->second;
      }
      ID3DBlob *ps = fx ? g.ps_fx : sharpen ? g.ps_sharpen : g.ps_style;
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
      d.pRootSignature = g.root;
      d.VS.pShaderBytecode = g.vs->GetBufferPointer();
      d.VS.BytecodeLength = g.vs->GetBufferSize();
      d.PS.pShaderBytecode = ps->GetBufferPointer();
      d.PS.BytecodeLength = ps->GetBufferSize();
      d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      d.SampleMask = UINT_MAX;
      d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.DepthClipEnable = TRUE;
      d.DepthStencilState.DepthEnable = FALSE;
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      d.NumRenderTargets = 1;
      d.RTVFormats[0] = format;
      d.SampleDesc.Count = 1;
      ID3D12PipelineState *pso = nullptr;
      if (FAILED(dev.device()->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
      {
        REXLOG_ERROR("pdz_native: manga look {} PSO for format {} failed", sharpen ? "sharpen" : "style",
                     uint32_t(format));
        pso = nullptr;
      }
      map.emplace(uint32_t(format), pso);
      return pso;
    }

    float LoadBeF(const uint8_t *p)
    {
      const uint32_t v = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    }
    uint32_t LoadBeU(const uint8_t *p)
    {
      return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }

    void FreeColour(NativeDevice &dev, Colour &c)
    {
      if (c.res)
      {
        dev.ReleaseLater(c.res);
      }
      dev.FreeStagingSrv(c.srv);
      dev.FreeRtv(c.rtv);
      c = Colour{};
    }

    void ReleaseAll(NativeDevice &dev)
    {
      FreeColour(dev, g.cap);
      FreeColour(dev, g.styled);
      FreeColour(dev, g.fx); // (overnight C4)
      g.colour_w = g.colour_h = 0;
      g.colour_format = DXGI_FORMAT_UNKNOWN;
      if (g.depth)
      {
        dev.ReleaseLater(g.depth);
        g.depth = nullptr;
      }
      dev.FreeStagingSrv(g.depth_srv);
      g.depth_srv = {};
      g.depth_w = g.depth_h = 0;
      g.depth_frame = ~0ull;
      g.depth_state = D3D12_RESOURCE_STATE_COMMON;
      for (auto &row : g.sub_res)
      {
        for (ID3D12Resource *&r : row)
        {
          if (r)
          {
            dev.ReleaseLater(r);
            r = nullptr;
          }
        }
      }
      for (auto &row : g.sub_srv)
      {
        for (auto &h : row)
        {
          dev.FreeStagingSrv(h);
          h = {};
        }
      }
      g.sub_tried = false;
      FreeColour(dev, g.norm);
      FreeColour(dev, g.gdep);
      FreeColour(dev, g.ids);
      g.norm_w = g.norm_h = g.gdep_w = g.gdep_h = g.ids_w = g.ids_h = 0;
      g.norm_format = g.gdep_format = DXGI_FORMAT_UNKNOWN;
      g.norm_frame = g.ids_frame = ~0ull;
      if (g.readback)
      {
        dev.ReleaseLater(g.readback);
        g.readback = nullptr;
        g.readback_pending = false;
      }
      // The pipelines and shaders are small and kept (compiled once).
      g.any = false;
      REXLOG_INFO("pdz_native: manga look off: its textures released");
    }

    bool MakeColour(NativeDevice &dev, Colour &c, DXGI_FORMAT format, uint32_t w, uint32_t h, bool rtv,
                    const char *name)
    {
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = w;
      desc.Height = h;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.Format = format;
      desc.SampleDesc.Count = 1;
      desc.Flags = rtv ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
      c.res = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, name);
      if (!c.res)
      {
        return false;
      }
      c.state = D3D12_RESOURCE_STATE_COPY_DEST;
      c.srv = dev.AllocStagingSrv();
      if (c.srv.ptr)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(c.res, &srv, c.srv);
      }
      if (rtv)
      {
        c.rtv = dev.AllocRtv();
        if (c.rtv.ptr)
        {
          D3D12_RENDER_TARGET_VIEW_DESC rd{};
          rd.Format = format;
          rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
          dev.device()->CreateRenderTargetView(c.res, &rd, c.rtv);
        }
      }
      g.any = true;
      return c.srv.ptr && (!rtv || c.rtv.ptr);
    }

    // Part B: a 4x4 (x4) R16G16B16A16_FLOAT texture of one value, 2D or 3D, uploaded now (in the open list).
    ID3D12Resource *MakeConstantTexture(NativeDevice &dev, bool volume, uint16_t half)
    {
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = volume ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = 4;
      desc.Height = 4;
      desc.DepthOrArraySize = volume ? 4 : 1;
      desc.MipLevels = 1;
      desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
      desc.SampleDesc.Count = 1;
      ID3D12Resource *res = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "pdz_manga flat");
      if (!res)
      {
        return nullptr;
      }
      D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
      UINT64 total = 0;
      dev.device()->GetCopyableFootprints(&desc, 0, 1, 0, &fp, nullptr, nullptr, &total);
      const UploadSlice slice = dev.Upload(uint32_t(total), D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
      if (!slice.cpu)
      {
        dev.ReleaseLater(res);
        return nullptr;
      }
      const uint16_t texel[4] = {half, half, half, half};
      for (uint32_t z = 0; z < fp.Footprint.Depth; ++z)
      {
        for (uint32_t y = 0; y < 4; ++y)
        {
          for (uint32_t x = 0; x < 4; ++x)
          {
            std::memcpy(static_cast<uint8_t *>(slice.cpu) + fp.Offset + (z * 4 + y) * fp.Footprint.RowPitch + x * 8,
                        texel, 8);
          }
        }
      }
      D3D12_TEXTURE_COPY_LOCATION dst{};
      dst.pResource = res;
      dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      D3D12_TEXTURE_COPY_LOCATION src{};
      src.pResource = slice.resource;
      src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      src.PlacedFootprint = fp;
      src.PlacedFootprint.Offset += slice.offset;
      dev.list()->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
      D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
      dev.Transition(res, st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
      return res;
    }

    bool EnsureSubstitutes(NativeDevice &dev)
    {
      if (g.sub_tried)
      {
        return g.sub_srv[0][0].ptr != 0;
      }
      g.sub_tried = true;
      const uint16_t values[2] = {0x3800, 0x0000}; // 0.5 (unsigned flat normal), 0 (signed flat normal, gloss)
      for (uint32_t v = 0; v < 2; ++v)
      {
        g.sub_res[v][0] = MakeConstantTexture(dev, false, values[v]);
        g.sub_res[v][1] = MakeConstantTexture(dev, true, values[v]);
        if (!g.sub_res[v][0] || !g.sub_res[v][1])
        {
          return false;
        }
        for (uint32_t kind = 0; kind < 3; ++kind)
        {
          D3D12_CPU_DESCRIPTOR_HANDLE h = dev.AllocStagingSrv();
          if (!h.ptr)
          {
            return false;
          }
          D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
          srv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
          srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          if (kind == 0)
          {
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Texture2D.MipLevels = 1;
          }
          else if (kind == 1)
          {
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            srv.Texture3D.MipLevels = 1;
          }
          else
          {
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            srv.Texture2DArray.MipLevels = 1;
            srv.Texture2DArray.ArraySize = 1;
          }
          dev.device()->CreateShaderResourceView(g.sub_res[v][kind == 1 ? 1 : 0], &srv, h);
          g.sub_srv[v][kind] = h;
        }
      }
      g.any = true;
      REXLOG_INFO("pdz_native: manga look material substitutes ready (flat normal 0.5 / 0, 2D, 3D, 2D array)");
      return true;
    }

    // ---- round 2 (Tue 1 Dec) ----
    DXGI_FORMAT SrvFormatOf(DXGI_FORMAT f)
    {
      switch (f)
      {
      case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
      case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
      case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
      case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
      case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
      default: return f;
      }
    }
    // Null views for the pass's table slots that have nothing this frame, and the null render target view for the
    // unused slots 4..6 of an id draw (made once).
    void MakeNulls(NativeDevice &dev)
    {
      if (g.nulls_made)
      {
        return;
      }
      g.nulls_made = true;
      const DXGI_FORMAT formats[3] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16_UINT};
      D3D12_CPU_DESCRIPTOR_HANDLE *out[3] = {&g.null_f4, &g.null_f1, &g.null_u1};
      for (uint32_t i = 0; i < 3; ++i)
      {
        *out[i] = dev.AllocStagingSrv();
        if (out[i]->ptr)
        {
          D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
          srv.Format = formats[i];
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
          srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          srv.Texture2D.MipLevels = 1;
          dev.device()->CreateShaderResourceView(nullptr, &srv, *out[i]);
        }
      }
      g.null_rtv = dev.AllocRtv();
      if (g.null_rtv.ptr)
      {
        D3D12_RENDER_TARGET_VIEW_DESC rd{};
        rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        dev.device()->CreateRenderTargetView(nullptr, &rd, g.null_rtv);
      }
    }
    // A copy of one of Rare's textures (a resolve mirror) the size and format of the source, kept in `c`.
    bool CopyMirror(NativeDevice &dev, HostTexture &src, Colour &c, DXGI_FORMAT &format, uint32_t &w, uint32_t &h,
                    const char *name)
    {
      if (!src.resource)
      {
        return false;
      }
      const D3D12_RESOURCE_DESC sd = src.resource->GetDesc();
      if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D)
      {
        return false;
      }
      if (!c.res || w != uint32_t(sd.Width) || h != sd.Height || format != sd.Format)
      {
        FreeColour(dev, c);
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = sd.Width;
        desc.Height = sd.Height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = sd.Format;
        desc.SampleDesc.Count = 1;
        c.res = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, name);
        if (!c.res)
        {
          return false;
        }
        c.state = D3D12_RESOURCE_STATE_COPY_DEST;
        c.srv = dev.AllocStagingSrv();
        if (c.srv.ptr)
        {
          D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
          srv.Format = SrvFormatOf(sd.Format);
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
          srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          srv.Texture2D.MipLevels = 1;
          dev.device()->CreateShaderResourceView(c.res, &srv, c.srv);
        }
        w = uint32_t(sd.Width);
        h = sd.Height;
        format = sd.Format;
        g.any = true;
        REXLOG_INFO("pdz_native: manga look round 2: {} copy {}x{} format {}", name, w, h, uint32_t(format));
      }
      Textures::Get().Transition(src, D3D12_RESOURCE_STATE_COPY_SOURCE);
      dev.Transition(c.res, c.state, D3D12_RESOURCE_STATE_COPY_DEST);
      D3D12_TEXTURE_COPY_LOCATION to{};
      to.pResource = c.res;
      to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      D3D12_TEXTURE_COPY_LOCATION from{};
      from.pResource = src.resource;
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      return true;
    }
    // What round 2 needs this frame (worked out once a frame).
    void Wants(NativeDevice &dev)
    {
      if (g.want_frame == dev.frame_index())
      {
        return;
      }
      g.want_frame = dev.frame_index();
      // (overnight C1) once per level (a level is the frames between two gaps of 1.5 s with no frame: a load), 10 s
      // in: how many look-on frames reached Rare's scene copy (where the post pass runs) and how many of those had the
      // fresh depth the lines need (else tone only)
      {
        const auto now = std::chrono::steady_clock::now();
        if (g.seg_last.time_since_epoch().count() == 0 || now - g.seg_last > std::chrono::milliseconds(1500))
        {
          g.seg_start = now;
          g.seg_frames = g.seg_copies = g.seg_lines = 0;
          g.seg_logged = false;
        }
        g.seg_last = now;
        ++g.seg_frames;
        if (!g.seg_logged && now - g.seg_start > std::chrono::seconds(10))
        {
          g.seg_logged = true;
          REXLOG_INFO("pdz_manga: this level (10 s with the look on): {} frames, Rare's scene copy (the split point the "
                      "post pass runs at) in {} ({}), lines in {} ({}), preset {}",
                      g.seg_frames, g.seg_copies,
                      g.seg_copies == 0 ? "NOT FOUND: the look's lines and tones do not run here" : g.seg_copies + 10 >= g.seg_frames ? "found" : "found in part",
                      g.seg_lines, g.seg_lines + 10 >= g.seg_copies ? "fresh depth" : "some frames tone only (depth not fresh)",
                      REXCVAR_GET(pdz_manga_preset_Tue01Dec));
        }
      }
      const Look k = Resolve();
      const int32_t dbg = REXCVAR_GET(pdz_manga_debug_Tue01Dec);
      g.want_ids = (On() && k.strength > 0.0f && k.outline_px > 0.0f &&
                    (k.object_lines || k.char_scale != 1.0f || k.foliage < 1.0f || dbg == 3)) ||
                   FxWantsIds();
      g.want_normals = k.strength > 0.0f && k.outline_px > 0.0f && (k.crease_deg > 0.0f || k.object_lines || dbg == 4 || dbg == 5);
      g.char_folds = On() && k.char_folds; // (overnight C3) read by MaterialSubstitute on the draws
      g.want_fx = On() && k.strength > 0.0f && k.fx_ink > 0.0f; // (overnight C4)
      if (const std::string &cs = REXCVAR_GET(pdz_manga_fx_callers_Tue01Dec); cs != g.fx_callers_text)
      {
        g.fx_callers_text = cs;
        g.fx_callers.clear();
        size_t a = 0;
        while (a < cs.size())
        {
          const size_t b = cs.find(',', a);
          const std::string part = cs.substr(a, b == std::string::npos ? std::string::npos : b - a);
          if (const uint32_t v = uint32_t(std::strtoul(part.c_str(), nullptr, 16)))
          {
            g.fx_callers.push_back(v);
          }
          a = b == std::string::npos ? cs.size() : b + 1;
        }
      }
    }
    // A float as an IEEE half (round to nearest; no NaN / denormal care: thresholds are 0.01..1).
    uint16_t Half(float f)
    {
      uint32_t x;
      std::memcpy(&x, &f, 4);
      const uint32_t sign = (x >> 16) & 0x8000u;
      int32_t e = int32_t((x >> 23) & 0xFFu) - 127 + 15;
      uint32_t m = (x >> 13) & 0x3FFu;
      if ((x & 0x1000u) != 0u && ++m == 0x400u)
      {
        m = 0;
        ++e;
      }
      if (e <= 0)
      {
        return uint16_t(sign);
      }
      if (e >= 31)
      {
        return uint16_t(sign | 0x7BFFu);
      }
      return uint16_t(sign | (uint32_t(e) << 10) | m);
    }

    // The periodic log line (LogOn), at a copy draw.
    void LogWindow(NativeDevice &dev, uint8_t *base, const shadow::DrawRecord &r, const HostSurface *target,
                   const D3D12_VIEWPORT &vp, const D3D12_RECT &sc, const Look &k)
    {
      // Centre depth read back from the previous window's request.
      std::string centre = "n/a";
      if (g.readback && g.readback_pending && dev.completed_fence() >= g.readback_frame)
      {
        void *mapped = nullptr;
        D3D12_RANGE range{0, 4};
        if (SUCCEEDED(g.readback->Map(0, &range, &mapped)) && mapped)
        {
          float d;
          std::memcpy(&d, mapped, 4);
          D3D12_RANGE none{0, 0};
          g.readback->Unmap(0, &none);
          const float kk = d + g.readback_c0[2];
          centre = fmt::format("raw {:.7f} + c0.z = {:.7f} -> z {}", d, kk,
                               kk > 0.0f ? fmt::format("{:.1f}", g.readback_c0[3] / kk) : std::string("SKY (none)"));
        }
        g.readback_pending = false;
      }
      // Rare's branch inputs (sub_82620E98): the frame sizes and the "3D picture this frame" byte.
      const uint32_t dim15c = LoadBeU(base + 0x82E1C15Cu), dim154 = LoadBeU(base + 0x82E1C154u);
      const uint32_t scene_byte = base[0x82E3C69Du];
      const FetchDecoded src = DecodeFetch(r.fetch_be);
      std::string views;
      for (uint32_t i = 0; i < g.view_count; ++i)
      {
        const View &v = g.views[i];
        views += fmt::format(" [{}: px {:.0f},{:.0f}..{:.0f},{:.0f} c0 {:.4f} {:.4f} {:.6f} {:.3f}]", i, v.rect[0],
                             v.rect[1], v.rect[2], v.rect[3], v.c0[0], v.c0[1], v.c0[2], v.c0[3]);
      }
      // The copy's 4 UP vertices (static data, stride 20).
      std::string verts;
      for (uint32_t i = 0; i < 4; ++i)
      {
        const uint8_t *p = base + 0x82FBE230u + 20u * i;
        verts += fmt::format(" ({:.1f} {:.1f} {:.2f} | {:.3f} {:.3f})", LoadBeF(p), LoadBeF(p + 4), LoadBeF(p + 8),
                             LoadBeF(p + 12), LoadBeF(p + 16));
      }
      REXLOG_INFO("pdz_manga_log: window {} copies: depth fresh {} stale {} tone-only {} | captures {} rejected {} "
                  "ambient draws {} | views {}{} | depth copy {}x{} fmt {} from surface {:08X} | centre {} | "
                  "order: frames {} with 0 copies {} 1 copy {} 2+ copies {}, back-buffer draws before the copy {} "
                  "after {} (sums), first caller after {:08X} | copy: rt0 {:08X} {}x{} host {}x{} fmt {} vp "
                  "{:.0f},{:.0f} {:.0f}x{:.0f} scissor {},{}..{},{} src tex {:08X} fmt {} {}x{} verts{} | branch dims "
                  "[82E1C15C] {:08X} [82E1C154] {:08X} scene byte {} | preset {} strength {:.2f} outline {:.2f} fade "
                  "{:.0f} m tone {:.2f} bands {} sat {:.2f} display exponent {:.3f} | swaps: normals {} (signed {}, 3D {}, array {}) gloss {}",
                  g.win_copies, g.win_fresh, g.win_stale, g.win_tone_only, g.win_captures, g.win_capture_rejects,
                  g.win_ambient, g.view_count, views, g.depth_w, g.depth_h, uint32_t(g.depth_format), g.depth_guest,
                  centre, g.win_frames, g.win_f0, g.win_f1, g.win_f2, g.win_before, g.win_after, g.win_first_after,
                  target->guest, target->width, target->height, target->host_width, target->host_height,
                  uint32_t(target->view_format), vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, sc.left, sc.top,
                  sc.right, sc.bottom, src.base_address, src.format, src.width, src.height, verts, dim15c, dim154,
                  scene_byte, k.reveal ? "reveal" : "manga", k.strength, k.outline_px, k.fade_m, k.tone, k.bands,
                  k.saturation, DisplayExponent(), g.win_normal_swaps, g.win_signed_dxn, g.win_dxn_3d, g.win_dxn_array, g.win_gloss_swaps);
      REXLOG_INFO("pdz_manga_log: round 2: id draws {} (tagged by Rare's mesh drawer {}), G-buffer normal / depth copies {}, "
                  "normals {}x{} fmt {}, G-buffer depth {}x{} fmt {}, ids {}x{}, wants ids {} normals {}",
                  g.win_id_draws, g.win_tagged, g.win_gcaptures, g.norm_w, g.norm_h, uint32_t(g.norm_format), g.gdep_w, g.gdep_h,
                  uint32_t(g.gdep_format), g.ids_w, g.ids_h, g.want_ids, g.want_normals);
      // (overnight C4) the see-through scene draws by caller (the effect callers are a setting) and the effect draws
      {
        std::vector<std::pair<uint32_t, uint32_t>> v(g.win_blended.begin(), g.win_blended.end());
        std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
        std::string s;
        for (size_t i = 0; i < v.size() && i < 16; ++i)
        {
          s += fmt::format(" {:08X} x{}", v[i].first, v[i].second);
        }
        REXLOG_INFO("pdz_manga_log: see-through scene draws by caller:{} | effect draws (Comic's inked effects) {}, effect "
                    "passes {}", s, g.win_fx_draws, g.win_fx_passes);
        g.win_blended.clear();
        g.win_fx_draws = g.win_fx_passes = 0;
      }
      g.win_id_draws = g.win_tagged = g.win_gcaptures = 0;
      g.win_copies = g.win_fresh = g.win_stale = g.win_tone_only = 0;
      g.win_captures = g.win_capture_rejects = g.win_ambient = 0;
      g.win_frames = g.win_f0 = g.win_f1 = g.win_f2 = 0;
      g.win_before = g.win_after = 0;
      g.win_normal_swaps = g.win_signed_dxn = g.win_gloss_swaps = g.win_dxn_3d = g.win_dxn_array = 0;
      g.log_resolves_next = true; // the next frame's depth resolves and ambient draws, all of them
      // Request the centre depth of view 0 (read at the next window).
      if (g.depth && g.view_count && !g.readback_pending)
      {
        if (!g.readback)
        {
          g.readback = dev.CreateBuffer(256, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST,
                                        D3D12_RESOURCE_FLAG_NONE, "pdz_manga readback");
        }
        if (g.readback)
        {
          const View &v = g.views[0];
          const uint32_t x = std::min(g.depth_w - 1, uint32_t((v.rect[0] + v.rect[2]) * 0.5f));
          const uint32_t y = std::min(g.depth_h - 1, uint32_t((v.rect[1] + v.rect[3]) * 0.5f));
          dev.Transition(g.depth, g.depth_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
          D3D12_TEXTURE_COPY_LOCATION dst{};
          dst.pResource = g.readback;
          dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
          dst.PlacedFootprint.Footprint.Format = g.depth_format;
          dst.PlacedFootprint.Footprint.Width = 1;
          dst.PlacedFootprint.Footprint.Height = 1;
          dst.PlacedFootprint.Footprint.Depth = 1;
          dst.PlacedFootprint.Footprint.RowPitch = 256;
          D3D12_TEXTURE_COPY_LOCATION srcl{};
          srcl.pResource = g.depth;
          srcl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
          const D3D12_BOX box{x, y, 0, x + 1, y + 1, 1};
          dev.list()->CopyTextureRegion(&dst, 0, 0, 0, &srcl, &box);
          std::memcpy(g.readback_c0, v.c0, sizeof(g.readback_c0));
          g.readback_frame = dev.last_signalled_fence() + 2; // this frame's fence or later
          g.readback_pending = true;
        }
      }
    }
  } // namespace

  bool On() { return REXCVAR_GET(pdz_manga_look_Tue01Dec); }

  // (styles, Tue 1 Dec) the effects lab's 90s preset weights its rim by the object ids (characters: full): the id
  // target is also written while only that preset is on.
  bool FxWantsIds() { return REXCVAR_GET(pdz_fx_cg90_Tue01Dec) && REXCVAR_GET(pdz_fx_cg90_rim_Tue01Dec) > 0.0; }

  D3D12_CPU_DESCRIPTOR_HANDLE IdsForFx(NativeDevice &dev, uint32_t &w, uint32_t &h)
  {
    if (!g.ids.res || g.ids_frame != dev.frame_index())
    {
      return {};
    }
    dev.Transition(g.ids.res, g.ids.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    w = g.ids_w;
    h = g.ids_h;
    return g.ids.srv;
  }

  bool LogOn() { return REXCVAR_GET(pdz_manga_look_Tue01Dec) && REXCVAR_GET(pdz_manga_look_log_Tue01Dec); }
  bool SplitLogOn() { return REXCVAR_GET(pdz_manga_split_log_Tue01Dec); }

  void OnDepthResolve(NativeDevice &dev, const HostSurface &src, HostTexture &dst, const FetchDecoded &dst_fetch,
                      int32_t sx, int32_t sy, int32_t dx, int32_t dy, int32_t w, int32_t h)
  {
    const bool log = LogOn() && (g.log_resolves_next || g.log_resolves_frame == dev.frame_index());
    if (log && g.log_resolves_next)
    {
      g.log_resolves_next = false;
      g.log_resolves_frame = dev.frame_index();
    }
    // The scene depth: k_24_8_FLOAT (23) from a D24FS8 surface at least 1000 x 500 (the shadow maps are format 22
    // 1344 x 1344 from D24S8; planar reflections are small).
    const bool want = dst_fetch.format == 23 && src.depth_format == 1 && src.width >= 1000 && src.height >= 500 &&
                      float(dst.width) >= float(dx + w) * dst.scale;
    if (log)
    {
      REXLOG_INFO("pdz_manga_log: depth resolve {:08X} {}x{} (depth format {}, scale {}) rect {},{} {}x{} -> {:08X} "
                  "fmt {} {}x{} at {},{} mirror fmt {}: {}",
                  src.guest, src.width, src.height, src.depth_format, src.scale, sx, sy, w, h, dst_fetch.base_address,
                  dst_fetch.format, dst_fetch.width, dst_fetch.height, dx, dy, uint32_t(dst.resource_format),
                  want ? "captured" : "skipped");
    }
    if (!want)
    {
      ++g.win_capture_rejects;
      return;
    }
    const uint32_t hw = src.host_width, hh = src.host_height;
    if (!g.depth || g.depth_w != hw || g.depth_h != hh || g.depth_format != dst.resource_format)
    {
      if (g.depth)
      {
        dev.ReleaseLater(g.depth);
        g.depth = nullptr;
      }
      dev.FreeStagingSrv(g.depth_srv);
      g.depth_srv = {};
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = hw;
      desc.Height = hh;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.Format = dst.resource_format;
      desc.SampleDesc.Count = 1;
      g.depth = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "pdz_manga depth");
      if (!g.depth)
      {
        return;
      }
      g.depth_state = D3D12_RESOURCE_STATE_COPY_DEST;
      g.depth_w = hw;
      g.depth_h = hh;
      g.depth_format = dst.resource_format;
      g.depth_srv = dev.AllocStagingSrv();
      if (g.depth_srv.ptr)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = dst.resource_format == DXGI_FORMAT_R32_TYPELESS ? DXGI_FORMAT_R32_FLOAT : dst.resource_format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(g.depth, &srv, g.depth_srv);
      }
      g.any = true;
      REXLOG_INFO("pdz_native: manga look depth copy {}x{} format {} (scene depth {:08X} {}x{} scale {})", hw, hh,
                  uint32_t(dst.resource_format), src.guest, src.width, src.height, src.scale);
    }
    // The resolved area, from the mirror (at the destination point) to the view's own place in the surface.
    const float ds = dst.scale, ss = src.scale;
    uint32_t left = uint32_t(float(dx) * ds), top = uint32_t(float(dy) * ds);
    uint32_t cw = uint32_t(float(w) * ss), ch = uint32_t(float(h) * ss);
    const uint32_t ox = uint32_t(float(sx) * ss), oy = uint32_t(float(sy) * ss);
    if (left >= dst.width || top >= dst.height || ox >= hw || oy >= hh)
    {
      return;
    }
    cw = std::min({cw, dst.width - left, hw - ox});
    ch = std::min({ch, dst.height - top, hh - oy});
    Textures::Get().Transition(dst, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.depth, g.depth_state, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = g.depth;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = dst.resource;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX box{left, top, 0, left + cw, top + ch, 1};
    dev.list()->CopyTextureRegion(&to, ox, oy, 0, &from, &box);
    g.depth_frame = dev.frame_index();
    g.depth_guest = src.guest;
    ++g.win_captures;
  }

  void OnAmbientDraw(const shadow::DrawRecord &r, const uint8_t *ps_constants, const HostSurface *target,
                     const D3D12_VIEWPORT &viewport, const D3D12_RECT &scissor)
  {
    NativeDevice *dev = NativeDevice::Existing();
    if (!dev || !target || !ps_constants || !target->host_width || !target->host_height)
    {
      return;
    }
    if (g.views_frame != dev->frame_index())
    {
      g.views_frame = dev->frame_index();
      g.view_count = 0;
    }
    ++g.win_ambient;
    const bool log = LogOn() && g.log_resolves_frame == dev->frame_index();
    float c0[4];
    for (int i = 0; i < 4; ++i)
    {
      c0[i] = LoadBeF(ps_constants + 4 * i);
    }
    if (log)
    {
      const FetchDecoded fetch = DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes);
      REXLOG_INFO("pdz_manga_log: ambient draw #{} target {:08X} {}x{} host {}x{} vp {:.1f},{:.1f} {:.1f}x{:.1f} "
                  "scissor {},{}..{},{} c0 {:.5f} {:.5f} {:.7f} {:.4f} depth slot 2 {:08X} fmt {} {}x{}",
                  r.sequence, target->guest, target->width, target->height, target->host_width, target->host_height,
                  viewport.TopLeftX, viewport.TopLeftY, viewport.Width, viewport.Height, scissor.left, scissor.top,
                  scissor.right, scissor.bottom, c0[0], c0[1], c0[2], c0[3], fetch.base_address, fetch.format,
                  fetch.width, fetch.height);
    }
    if (g.view_count >= 4)
    {
      return;
    }
    // The view's rect: the viewport clipped by the scissor, in host pixels of the target (the scene-sized light buffer).
    float x0 = std::max(viewport.TopLeftX, float(scissor.left)), y0 = std::max(viewport.TopLeftY, float(scissor.top));
    float x1 = std::min(viewport.TopLeftX + viewport.Width, float(scissor.right));
    float y1 = std::min(viewport.TopLeftY + viewport.Height, float(scissor.bottom));
    View &v = g.views[g.view_count++];
    const float tw = float(target->host_width), th = float(target->host_height);
    v.rect[0] = std::clamp(x0, 0.0f, tw);
    v.rect[1] = std::clamp(y0, 0.0f, th);
    v.rect[2] = std::clamp(x1, 0.0f, tw);
    v.rect[3] = std::clamp(y1, 0.0f, th);
    v.target_w = target->host_width;
    v.target_h = target->host_height;
    std::memcpy(v.c0, c0, sizeof(c0));
    // Round 2: Rare's G-buffer normals (slot 0, the RT1 resolve) and the G-buffer pass's depth (slot 2), copied whole
    // at each view's ambient draw (the last copy holds every view's area).
    Wants(*dev);
    if (g.want_normals)
    {
      HostTexture *n = Textures::Get().FindMirror(DecodeFetch(r.fetch_be));
      HostTexture *d = Textures::Get().FindMirror(DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes));
      if (n && d)
      {
        dev->GpuMark(GpuPass::kMangaCopy);
        const bool ok = CopyMirror(*dev, *n, g.norm, g.norm_format, g.norm_w, g.norm_h, "pdz_manga normals") &&
                        CopyMirror(*dev, *d, g.gdep, g.gdep_format, g.gdep_w, g.gdep_h, "pdz_manga gbuffer depth");
        dev->GpuMark(GpuPass::kOtherDraw);
        Surfaces::Get().ForgetBoundTargets(); // the next draw binds (and marks) its own targets
        if (ok)
        {
          g.norm_frame = dev->frame_index();
          ++g.win_gcaptures;
        }
      }
    }
  }

  // (overnight Tue 1 Dec, C1) pdz_manga_split_log_Tue01Dec: one frame's draw sequence every 5 s (runs of the same
  // caller and colour target: caller, target guest address and size, the pixel shader, the draw count), 3 frames,
  // to find where a level brings its 3-D picture to the back buffer when Rare's scene copy (826216BC) is not used.
  void SplitLogDraw(const shadow::DrawRecord &r, const HostSurface *rt0)
  {
    struct Run
    {
      uint32_t caller, rt, w, h, count;
      uint64_t ps;
    };
    static std::vector<Run> runs;
    static uint32_t frame = ~0u, logged = 0;
    static std::chrono::steady_clock::time_point next{};
    static bool taking = false;
    if (r.frame != frame)
    {
      if (taking && !runs.empty())
      {
        std::string s;
        for (const Run &u : runs)
        {
          s += fmt::format(" [{:08X} rt {:08X} {}x{} ps {:016X} x{}]", u.caller, u.rt, u.w, u.h, u.ps, u.count);
        }
        REXLOG_INFO("pdz_manga_split: frame {}: {} runs:{}", frame, runs.size(), s);
        ++logged;
      }
      runs.clear();
      frame = r.frame;
      const auto now = std::chrono::steady_clock::now();
      taking = logged < 3 && now >= next;
      if (taking && logged == 2)
      {
        next = now + std::chrono::seconds(5);
        logged = 0;
      }
    }
    if (!taking)
    {
      return;
    }
    const uint32_t rt = rt0 ? rt0->guest : 0, w = rt0 ? rt0->host_width : 0, h = rt0 ? rt0->host_height : 0;
    if (!runs.empty() && runs.back().caller == r.caller && runs.back().rt == rt)
    {
      ++runs.back().count;
      return;
    }
    if (runs.size() < 400)
    {
      runs.push_back({r.caller, rt, w, h, 1, r.ps_hash});
    }
  }

  void NoteDraw(const shadow::DrawRecord &r, uint32_t rt0_guest)
  {
    if (r.frame != g.ord_frame)
    {
      if (g.ord_frame != ~0u)
      {
        ++g.win_frames;
        (g.ord_copies == 0 ? g.win_f0 : g.ord_copies == 1 ? g.win_f1 : g.win_f2)++;
        g.win_before += g.ord_before;
        g.win_after += g.ord_after;
        if (g.ord_first_after)
        {
          g.win_first_after = g.ord_first_after;
        }
      }
      g.ord_frame = r.frame;
      g.ord_copies = g.ord_before = g.ord_after = g.ord_first_after = 0;
    }
    if (r.caller == kSceneCopyCaller)
    {
      ++g.ord_copies;
      g.ord_bb = rt0_guest;
      return;
    }
    if (rt0_guest == 0 || rt0_guest != g.ord_bb)
    {
      return;
    }
    if (g.ord_copies == 0)
    {
      ++g.ord_before;
    }
    else
    {
      if (g.ord_after++ == 0)
      {
        g.ord_first_after = r.caller;
      }
    }
  }

  void AfterSceneCopy(NativeDevice &dev, uint8_t *base, const shadow::DrawRecord &r, HostSurface *target,
                      const D3D12_VIEWPORT &viewport, const D3D12_RECT &scissor)
  {
    if (!On())
    {
      if (g.any && !FxWantsIds())
      {
        ReleaseAll(dev);
      }
      return;
    }
    if (!target || !target->view.ptr || !target->resource || !target->host_width || !target->host_height ||
        target->depth)
    {
      return;
    }
    const Look k = Resolve();
    ++g.win_copies;
    const bool log = REXCVAR_GET(pdz_manga_look_log_Tue01Dec);
    if (log && g.win_copies >= 300)
    {
      LogWindow(dev, base, r, target, viewport, scissor, k);
    }
    if (k.strength <= 0.0f || !Init(dev))
    {
      return;
    }
    const DXGI_FORMAT fmt = target->view_format;
    ID3D12PipelineState *pso_style = Pso(dev, false, fmt);
    ID3D12PipelineState *pso_sharpen = k.sharpen > 0.0f ? Pso(dev, true, fmt) : nullptr;
    if (!pso_style || (k.sharpen > 0.0f && !pso_sharpen))
    {
      return;
    }
    const uint32_t w = target->host_width, h = target->host_height;
    if (!g.cap.res || g.colour_w != w || g.colour_h != h || g.colour_format != target->resource_format)
    {
      FreeColour(dev, g.cap);
      FreeColour(dev, g.styled);
      g.colour_w = w;
      g.colour_h = h;
      g.colour_format = target->resource_format;
      const bool ok = MakeColour(dev, g.cap, target->resource_format, w, h, false, "pdz_manga colour") &&
                      MakeColour(dev, g.styled, target->resource_format, w, h, true, "pdz_manga styled");
      REXLOG_INFO("pdz_native: manga look colour copies {}x{} format {}{}", w, h, uint32_t(target->resource_format),
                  ok ? "" : " FAILED");
      if (!ok)
      {
        FreeColour(dev, g.cap);
        FreeColour(dev, g.styled);
        g.colour_w = g.colour_h = 0;
        return;
      }
    }
    // Depth: the views of this frame (or the last frame: a paused / held picture keeps its lines).
    const uint64_t frame = dev.frame_index();
    const bool fresh = g.depth && g.depth_srv.ptr && g.view_count > 0 && g.depth_frame != ~0ull &&
                       frame - g.depth_frame <= 2 && g.views_frame != ~0ull && frame - g.views_frame <= 2;
    (fresh ? g.win_fresh : (g.depth ? g.win_stale : g.win_tone_only))++;
    ++g.seg_copies;
    g.seg_lines += fresh ? 1u : 0u;

    MakeNulls(dev);
    const bool have_n = fresh && g.norm.res && g.gdep.res && g.norm_frame != ~0ull && frame - g.norm_frame <= 2;
    const bool have_ids = fresh && g.ids.res && g.ids_frame == frame;
    const bool have_fx = g.fx.res && g.fx_frame == frame; // (overnight C4) an effect was drawn this frame
    UploadSlice cb = dev.Upload(sizeof(Constants), 256);
    Descriptor table = dev.AllocSrv(6);
    Descriptor table2 = k.sharpen > 0.0f ? dev.AllocSrv(6) : Descriptor{};
    if (!cb.cpu || !table.cpu.ptr || (k.sharpen > 0.0f && !table2.cpu.ptr))
    {
      return;
    }
    const float px = float(h) / 720.0f; // host pixels per 720p pixel
    Constants c{};
    c.out_size[0] = float(w);
    c.out_size[1] = float(h);
    c.out_size[2] = 1.0f / float(w);
    c.out_size[3] = 1.0f / float(h);
    if (fresh)
    {
      // Rare's copy stretches the whole scene texture (the light buffer's size, e.g. 1216 x 640) over the back buffer;
      // the scene depth surface is larger (1280 x 720) with the scene in its top-left corner.
      const float iw = 1.0f / float(g.depth_w), ih = 1.0f / float(g.depth_h);
      c.dep_size[0] = float(g.views[0].target_w) * iw;
      c.dep_size[1] = float(g.views[0].target_h) * ih;
      for (uint32_t i = 0; i < g.view_count; ++i)
      {
        const View &v = g.views[i];
        c.rect[i][0] = v.rect[0] * iw;
        c.rect[i][1] = v.rect[1] * ih;
        c.rect[i][2] = v.rect[2] * iw;
        c.rect[i][3] = v.rect[3] * ih;
        std::memcpy(c.c0[i], v.c0, 16);
      }
    }
    c.p0[0] = k.strength;
    c.p0[1] = k.outline_px * px;
    c.p0[2] = k.fade_m * 100.0f; // Rare's view space is in cm
    c.p0[3] = k.tone;
    c.p1[0] = float(k.bands);
    c.p1[1] = k.saturation;
    c.p1[2] = k.mono ? 1.0f : 0.0f;
    c.p1[3] = k.sharpen * k.strength;
    c.p2[0] = k.ink_level;
    c.p2[1] = k.tone_top;
    c.p2[2] = std::max(3.0f, k.tone_cell_px * px);
    c.p2[3] = 1.0f; // the presenter keeps the back buffer's aspect (ultrawide: the scene is drawn wider, not stretched)
    c.p3[0] = k.edge;
    c.p3[1] = k.gamma;
    c.p3[2] = k.colour_gate;
    c.p3[3] = fresh ? float(g.view_count) : 0.0f;
    c.p4[0] = k.busy;
    c.p4[1] = k.ink_colour;
    c.p4[2] = float(REXCVAR_GET(pdz_manga_debug_Tue01Dec));
    c.p4[3] = px;
    const float ex = std::clamp(DisplayExponent(), 0.2f, 5.0f);
    c.p5[0] = ex;
    c.p5[1] = 1.0f / ex;
    c.p5[2] = k.dot_dark;
    c.p5[3] = k.band_mix;
    // round 2
    c.p6[0] = k.crease_deg > 0.0f ? 1.0f - std::cos(k.crease_deg * 3.14159265f / 180.0f) : 0.0f;
    c.p6[1] = k.object_lines ? 1.0f : 0.0f;
    c.p6[2] = k.char_scale;
    c.p6[3] = k.foliage;
    c.p7[0] = k.texture_lines;
    c.p7[1] = float(REXCVAR_GET(pdz_manga_viewmodel_cm_Tue01Dec));
    // Flat materials (Part B's switch, or xiii) leave Rare's G-buffer normals all facing the camera (the normal maps feed
    // them): the creases then come from directions rebuilt from the depth.
    const bool flat = REXCVAR_GET(pdz_manga_flat_normals_Tue01Dec) || k.xiii;
    c.p7[2] = !fresh ? 0.0f : (have_n && !flat) ? 1.0f : 2.0f;
    c.p7[3] = have_ids ? 1.0f : 0.0f;
    c.p8[0] = std::exp2(k.exposure);
    c.p8[1] = k.warmth;
    c.p8[2] = float(std::max(g.ids_w, 1u));
    c.p8[3] = float(std::max(g.ids_h, 1u));
    c.p9[0] = k.rim;
    c.p9[1] = k.rim_power;
    c.p9[2] = k.paint;
    c.p9[3] = k.crease_px >= 0.0f && k.outline_px > 0.0f ? k.crease_px / k.outline_px : 1.0f;
    c.p10[0] = k.shadow_tint;
    c.p10[1] = std::cos(k.shadow_hue * 0.0174533f);
    c.p10[2] = std::sin(k.shadow_hue * 0.0174533f);
    c.p10[3] = 0.0f;
    c.p11[0] = k.char_crease_deg > 0.0f ? 1.0f - std::cos(k.char_crease_deg * 3.14159265f / 180.0f) : 0.0f;
    c.p11[1] = k.char_folds && have_n ? 1.0f : 0.0f;
    c.p11[2] = k.foliage_silhouette ? 1.0f : 0.0f;
    c.p11[3] = 0.0f;
    c.p12[0] = k.fx_ink;
    c.p12[1] = float(k.fx_bands);
    c.p12[2] = k.fx_smoke;
    c.p12[3] = have_fx ? 1.0f : 0.0f;
    c.p13[0] = k.noir ? 1.0f : 0.0f;
    c.p13[1] = float(REXCVAR_GET(pdz_manga_noir_cut_Tue01Dec));
    c.p13[2] = float(REXCVAR_GET(pdz_manga_noir_red_Tue01Dec));
    c.p13[3] = float(REXCVAR_GET(pdz_manga_noir_red_hue_tolerance_Tue01Dec)) * 0.0174533f;
    c.p14[0] = float(REXCVAR_GET(pdz_manga_noir_streaks_Tue01Dec));
    c.p14[1] = k.normal_ink; // (Wed 2 Dec)
    c.p14[2] = k.cavity;
    c.p14[3] = k.xiii && !k.noir ? 1.0f : 0.0f; // (Wed 2 Dec) Comic: an even line weight
    if (have_fx)
    {
      dev.Transition(g.fx.res, g.fx.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    std::memcpy(cb.cpu, &c, sizeof(c));
    std::memcpy(&g.last_c, &c, sizeof(c)); // (overnight C4) the effects pass takes the same constants
    g.copy_frame = frame;
    g.copy_target = target;

    RecList *list = dev.list();
    // 1. The copy of what Rare's copy drew.
    dev.GpuMark(GpuPass::kMangaCopy);
    Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.cap.res, g.cap.state, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(g.cap.res, target->resource);
    dev.Transition(g.cap.res, g.cap.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (fresh)
    {
      dev.Transition(g.depth, g.depth_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    const uint32_t inc = dev.srv_descriptor_size();
    auto slot = [&](const Descriptor &d, uint32_t i) {
      D3D12_CPU_DESCRIPTOR_HANDLE h = d.cpu;
      h.ptr += inc * i;
      return h;
    };
    dev.CopySrv(slot(table, 0), g.cap.srv);
    dev.CopySrv(slot(table, 1), fresh ? g.depth_srv : g.null_f1); // not read without depth (view count 0)
    if (have_n)
    {
      dev.Transition(g.norm.res, g.norm.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      dev.Transition(g.gdep.res, g.gdep.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (have_ids)
    {
      dev.Transition(g.ids.res, g.ids.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    dev.CopySrv(slot(table, 2), have_n ? g.norm.srv : g.null_f4);
    dev.CopySrv(slot(table, 3), have_n ? g.gdep.srv : g.null_f1);
    dev.CopySrv(slot(table, 4), have_ids ? g.ids.srv : g.null_u1);
    dev.CopySrv(slot(table, 5), have_fx ? g.fx.srv : g.null_f4); // (overnight C4)

    // 2. The style pass.
    dev.GpuMark(GpuPass::kMangaStyle);
    dev.ListStateChanged(); // the draw path re-binds its own root signature / PSO / targets after this
    const bool sharpen = k.sharpen > 0.0f;
    D3D12_CPU_DESCRIPTOR_HANDLE out1 = target->view;
    if (sharpen)
    {
      dev.Transition(g.styled.res, g.styled.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      out1 = g.styled.rtv;
    }
    else
    {
      Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    const D3D12_VIEWPORT full_vp{0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f};
    const D3D12_RECT full_sc{0, 0, LONG(w), LONG(h)};
    list->SetPipelineState(pso_style);
    list->SetGraphicsRootSignature(g.root);
    list->SetGraphicsRootConstantBufferView(0, cb.gpu);
    list->SetGraphicsRootDescriptorTable(1, table.gpu);
    list->OMSetRenderTargets(1, &out1, FALSE, nullptr);
    list->RSSetViewports(1, &full_vp);
    list->RSSetScissorRects(1, &full_sc);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);

    // 3. The sharpen pass, into the back buffer.
    if (sharpen)
    {
      dev.GpuMark(GpuPass::kMangaSharpen);
      dev.Transition(g.styled.res, g.styled.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_RENDER_TARGET);
      dev.CopySrv(slot(table2, 0), g.styled.srv);
      dev.CopySrv(slot(table2, 1), g.null_f1);
      dev.CopySrv(slot(table2, 2), g.null_f4);
      dev.CopySrv(slot(table2, 3), g.null_f1);
      dev.CopySrv(slot(table2, 4), g.null_u1);
      dev.CopySrv(slot(table2, 5), g.null_f4);
      list->SetPipelineState(pso_sharpen);
      list->SetGraphicsRootDescriptorTable(1, table2.gpu);
      list->OMSetRenderTargets(1, &target->view, FALSE, nullptr);
      list->DrawInstanced(3, 1, 0, 0);
    }
    dev.GpuMark(GpuPass::kOtherDraw); // the next target bind marks its own kind
    Surfaces::Get().ForgetBoundTargets();
    ++g.passes;
    if (!g.logged_first)
    {
      g.logged_first = true;
      REXLOG_INFO("pdz_native: manga look: first use (draw #{}, back buffer {:08X} {}x{} host {}x{} format {}, depth "
                  "{}, {} view(s), preset {}, outline {:.2f} host px, sharpen {:.2f})",
                  r.sequence, target->guest, target->width, target->height, w, h, uint32_t(fmt),
                  fresh ? "captured" : "none yet", g.view_count, k.reveal ? "reveal" : "manga", c.p0[1], c.p1[3]);
    }
  }

  uint64_t MaterialSalt()
  {
    if (!REXCVAR_GET(pdz_manga_look_Tue01Dec))
    {
      return 0;
    }
    // round 2: xiii was flat and without shine; (Wed 2 Dec) Comic keeps Rare's bumps and specular (its ink reads the
    // normal maps, its glints the specular): only Noir stays flat
    const bool xiii = IsNoirPreset(REXCVAR_GET(pdz_manga_preset_Tue01Dec));
    const uint64_t s = (REXCVAR_GET(pdz_manga_flat_normals_Tue01Dec) || xiii ? 1u : 0u) |
                       (REXCVAR_GET(pdz_manga_no_specular_Tue01Dec) || xiii ? 2u : 0u);
    return s ? s * 0xD6E8FEB86659FD93ull : 0;
  }

  D3D12_CPU_DESCRIPTOR_HANDLE MaterialSubstitute(NativeDevice &dev, uint64_t ps_hash, uint32_t slot,
                                                 const FetchDecoded &fetch, uint32_t kind, bool skinned)
  {
    uint32_t value = 2; // none
    const bool xiii = IsNoirPreset(REXCVAR_GET(pdz_manga_preset_Tue01Dec)); // (Wed 2 Dec: Comic keeps its normal maps)
    // (overnight C3) a character (skinned draw) keeps its normal map with the Comic folds on: its creases read the
    // cloth folds, seams and belts stored there (its lighting gets them too)
    if (fetch.format == 49 && (REXCVAR_GET(pdz_manga_flat_normals_Tue01Dec) || xiii) && !(skinned && g.char_folds)) // k_DXN: a normal map
    {
      bool is_signed = false;
      for (uint32_t i = 0; i < 4; ++i)
      {
        is_signed |= ((fetch.signs >> (2 * i)) & 3u) == 1u;
      }
      value = is_signed ? 1 : 0;
      ++g.win_normal_swaps;
      g.win_signed_dxn += is_signed ? 1 : 0;
      g.win_dxn_3d += kind == 1 ? 1 : 0;
      g.win_dxn_array += kind == 2 ? 1 : 0;
    }
    else if (kind == 0 && (REXCVAR_GET(pdz_manga_no_specular_Tue01Dec) || xiii))
    {
      const GlossSlot key{ps_hash, slot};
      const auto it = std::lower_bound(std::begin(kGlossSlots), std::end(kGlossSlots), key,
                                       [](const GlossSlot &a, const GlossSlot &b) {
                                         return a.ps != b.ps ? a.ps < b.ps : a.slot < b.slot;
                                       });
      if (it != std::end(kGlossSlots) && it->ps == ps_hash && it->slot == slot)
      {
        value = 1;
        ++g.win_gloss_swaps;
      }
    }
    if (value == 2 || !EnsureSubstitutes(dev))
    {
      return {};
    }
    if (REXCVAR_GET(pdz_manga_look_log_Tue01Dec))
    {
      const uint64_t id = ps_hash ^ (uint64_t(slot) << 56) ^ (uint64_t(kind) << 61) ^ (uint64_t(value) << 63);
      if (g.swap_seen.size() < 400 && g.swap_seen.insert(id).second)
      {
        REXLOG_INFO("pdz_manga_log: swap ps {:016x} slot {} kind {} fmt {} {}x{} signs {:o} -> {}", ps_hash, slot,
                    kind == 0 ? "2D" : kind == 1 ? "3D" : "2D array", fetch.format, fetch.width, fetch.height,
                    fetch.signs, fetch.format == 49 ? (value ? "flat normal (signed, 0)" : "flat normal (0.5)")
                                                    : "gloss 0");
      }
    }
    return g.sub_srv[value][kind];
  }

  // ---- round 2 (Tue 1 Dec) ----
  bool IdDraw(const HostSurface *rt0, uint32_t rt_count, uint32_t blendcontrol0, uint32_t depthcontrol)
  {
    NativeDevice *dev = NativeDevice::Existing();
    if (!(On() || FxWantsIds()) || !dev || !rt0 || rt0->depth || rt_count == 0 || rt_count > 4)
    {
      return false;
    }
    Wants(*dev);
    // The scene's colour target (7e3, the scene's size), opaque (Rare's ONE / ZERO blend), depth-tested; never with
    // the 7e3 ROV path (no RTV there).
    return g.want_ids && (rt0->color_format == 3 || rt0->color_format == 12) && rt0->width >= 1000 && rt0->height >= 500 &&
           blendcontrol0 == 0x00010001u && (depthcontrol & 2u) != 0u && ((depthcontrol >> 4) & 7u) != 7u &&
           REXCVAR_GET(pdz_native_7e3_blend) != 2; // (z func ALWAYS: Rare's full-screen post passes, never ids)
  }

  uint32_t SystemWord(const shadow::DrawRecord &r, uint8_t manga_flags, float ndc_scale_z, float ndc_offset_z, bool alpha_test,
                      bool skinned)
  {
    uint32_t w = 0;
    if (manga_flags & 2u)
    {
      // (styles, Tue 1 Dec) the character bit (15): the draw's vertex shader is skinned (a character's body)
      w |= (uint32_t(r.reserved) & 0x3FFFu) | (alpha_test ? 0x4000u : 0u) |
           (skinned && !alpha_test && REXCVAR_GET(pdz_manga_char_link_Tue01Dec) ? 0x8000u : 0u); // (foliage sways on bones too)
      ++g.win_id_draws;
      g.win_tagged += r.reserved != 0 ? 1u : 0u;
    }
    if ((manga_flags & 1u) && g.view_count > 0)
    {
      // The view model: guest depth d = |c0.w| / z - c0.z at z = the setting (cm), as the host's depth of this draw.
      const float *c0 = g.views[0].c0;
      const float z = float(REXCVAR_GET(pdz_manga_viewmodel_cm_Tue01Dec));
      const float d = std::fabs(c0[3]) / z - c0[2];
      if (d > 0.0f && d < 1.0f && ndc_scale_z != 0.0f)
      {
        const float host = d * ndc_scale_z + ndc_offset_z;
        w |= uint32_t(Half(ndc_scale_z > 0.0f ? std::max(host, 1e-4f) : -std::max(host, 1e-4f))) << 16;
      }
    }
    return w;
  }

  // (overnight C4) An effect draw for Comic's inked effects: the look on and wanting effects, the scene's colour target,
  // a see-through draw (not Rare's opaque ONE / ZERO), from one of the listed callers (Rare's particle batches).
  // Counted by caller for the look log either way.
  bool EffectDraw(uint32_t caller, const HostSurface *rt0, uint32_t rt_count, uint32_t blendcontrol0)
  {
    if (!On() || !rt0 || rt0->depth || rt_count == 0 || rt_count > 4 || blendcontrol0 == 0x00010001u ||
        !(rt0->color_format == 3 || rt0->color_format == 12) || rt0->width < 1000 || rt0->height < 500)
    {
      return false;
    }
    if (REXCVAR_GET(pdz_manga_look_log_Tue01Dec) && g.win_blended.size() < 256)
    {
      ++g.win_blended[caller];
    }
    if (!g.want_fx || std::find(g.fx_callers.begin(), g.fx_callers.end(), caller) == g.fx_callers.end())
    {
      return false;
    }
    ++g.win_fx_draws;
    return true;
  }

  // (overnight C4) Rare draws its particles on the back buffer after its scene copy (after our style pass): Comic's
  // effect treatment runs once a frame just before the first draw after them on that back buffer that is not one
  // (the HUD), over what they drew: the back buffer copied, ps_fx with the effect mask, written back.
  void BeforeDraw(const HostSurface *rt0, bool fx_draw)
  {
    NativeDevice *dev = NativeDevice::Existing();
    if (!dev || fx_draw || !g.want_fx || !g.ok || !rt0 || rt0 != g.copy_target || !g.cap.res || !g.fx.res)
    {
      return;
    }
    const uint64_t frame = dev->frame_index();
    if (g.copy_frame != frame || g.fx_frame != frame || g.fx_pass_frame == frame || !rt0->resource ||
        rt0->host_width != g.colour_w || rt0->host_height != g.colour_h)
    {
      return;
    }
    g.fx_pass_frame = frame;
    ID3D12PipelineState *pso = Pso(*dev, false, rt0->view_format, true);
    UploadSlice cb = dev->Upload(sizeof(Constants), 256);
    Descriptor table = dev->AllocSrv(6);
    if (!pso || !cb.cpu || !table.cpu.ptr)
    {
      return;
    }
    Constants c = g.last_c;
    c.p12[3] = 1.0f;
    std::memcpy(cb.cpu, &c, sizeof(c));
    MakeNulls(*dev);
    RecList *list = dev->list();
    dev->GpuMark(GpuPass::kMangaCopy);
    Surfaces::Get().Transition(*const_cast<HostSurface *>(rt0), D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev->Transition(g.cap.res, g.cap.state, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(g.cap.res, rt0->resource);
    dev->Transition(g.cap.res, g.cap.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev->Transition(g.fx.res, g.fx.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    const uint32_t inc = dev->srv_descriptor_size();
    auto slot = [&](uint32_t i) {
      D3D12_CPU_DESCRIPTOR_HANDLE h = table.cpu;
      h.ptr += SIZE_T(i) * inc;
      return h;
    };
    dev->CopySrv(slot(0), g.cap.srv);
    dev->CopySrv(slot(1), g.null_f1);
    dev->CopySrv(slot(2), g.null_f4);
    dev->CopySrv(slot(3), g.null_f1);
    dev->CopySrv(slot(4), g.null_u1);
    dev->CopySrv(slot(5), g.fx.srv);
    dev->GpuMark(GpuPass::kMangaStyle);
    dev->ListStateChanged(); // the draw path re-binds its own root signature / PSO / targets after this
    Surfaces::Get().Transition(*const_cast<HostSurface *>(rt0), D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_VIEWPORT full_vp{0.0f, 0.0f, float(rt0->host_width), float(rt0->host_height), 0.0f, 1.0f};
    const D3D12_RECT full_sc{0, 0, LONG(rt0->host_width), LONG(rt0->host_height)};
    list->SetPipelineState(pso);
    list->SetGraphicsRootSignature(g.root);
    list->SetGraphicsRootConstantBufferView(0, cb.gpu);
    list->SetGraphicsRootDescriptorTable(1, table.gpu);
    list->OMSetRenderTargets(1, &rt0->view, FALSE, nullptr);
    list->RSSetViewports(1, &full_vp);
    list->RSSetScissorRects(1, &full_sc);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    dev->GpuMark(GpuPass::kOtherDraw);
    Surfaces::Get().ForgetBoundTargets();
    ++g.win_fx_passes;
  }

  void BindFxTarget(NativeDevice &dev, const Surfaces::Bound &bound, uint32_t rt_count)
  {
    const HostSurface *rt0 = bound.rt[0];
    if (!rt0)
    {
      return;
    }
    MakeNulls(dev);
    const uint32_t w = rt0->host_width, h = rt0->host_height;
    if (!g.fx.res || g.fx_w != w || g.fx_h != h)
    {
      FreeColour(dev, g.fx);
      g.fx_w = g.fx_h = 0;
      if (!MakeColour(dev, g.fx, DXGI_FORMAT_R8G8_UNORM, w, h, true, "pdz_manga effects"))
      {
        FreeColour(dev, g.fx);
        return;
      }
      g.fx_w = w;
      g.fx_h = h;
      g.fx_frame = ~0ull;
      REXLOG_INFO("pdz_native: manga look (Comic's inked effects): effect target {}x{}", w, h);
    }
    dev.Transition(g.fx.res, g.fx.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (g.fx_frame != dev.frame_index())
    {
      g.fx_frame = dev.frame_index();
      const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      dev.list()->ClearRenderTargetView(g.fx.rtv, zero, 0, nullptr);
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[7];
    for (uint32_t i = 0; i < 6; ++i)
    {
      rtvs[i] = (i < rt_count && bound.rt[i]) ? bound.rt[i]->view : g.null_rtv;
    }
    rtvs[6] = g.fx.rtv;
    dev.list()->OMSetRenderTargets(7, rtvs, FALSE, bound.ds ? &bound.ds->view : nullptr);
    Surfaces::Get().ForgetBoundTargets();
  }

  void BindIdTarget(NativeDevice &dev, const Surfaces::Bound &bound, uint32_t rt_count)
  {
    const HostSurface *rt0 = bound.rt[0];
    if (!rt0)
    {
      return;
    }
    MakeNulls(dev);
    const uint32_t w = rt0->host_width, h = rt0->host_height;
    if (!g.ids.res || g.ids_w != w || g.ids_h != h)
    {
      FreeColour(dev, g.ids);
      g.ids_w = g.ids_h = 0;
      if (!MakeColour(dev, g.ids, DXGI_FORMAT_R16_UINT, w, h, true, "pdz_manga object ids"))
      {
        FreeColour(dev, g.ids);
        return;
      }
      g.ids_w = w;
      g.ids_h = h;
      g.ids_frame = ~0ull;
      REXLOG_INFO("pdz_native: manga look round 2: object-id target {}x{} (scene colour {:08X} {}x{})", w, h, rt0->guest,
                  rt0->width, rt0->height);
    }
    dev.Transition(g.ids.res, g.ids.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (g.ids_frame != dev.frame_index())
    {
      g.ids_frame = dev.frame_index();
      const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      dev.list()->ClearRenderTargetView(g.ids.rtv, zero, 0, nullptr);
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[8];
    for (uint32_t i = 0; i < 7; ++i)
    {
      rtvs[i] = (i < rt_count && bound.rt[i]) ? bound.rt[i]->view : g.null_rtv;
    }
    rtvs[7] = g.ids.rtv;
    dev.list()->OMSetRenderTargets(8, rtvs, FALSE, bound.ds ? &bound.ds->view : nullptr);
    Surfaces::Get().ForgetBoundTargets(); // the next draw sets its own targets again
  }
} // namespace pdz::native::manga
