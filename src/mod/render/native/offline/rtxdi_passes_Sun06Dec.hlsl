// (Sun 6 Dec) NVIDIA RTXDI's ReSTIR DI for the full path tracing (pdz_pt_rtxdi_Sun06Dec): our side of it (what RTXDI
// calls the application bridge: the RAB_ functions) and its five passes. Compiled at build time by pt_dxil_Sun06Dec.py,
// after the renderer's shared path tracing text (kCommon + kPtCommon + kPfCommon); RTXDI's own headers come from a copy
// of NVIDIA's RTXDI library (PDZ_RTXDI_SDK) and are not part of this repository. Only the compiled program ships.
//
// Space: RTXDI's "world" here is THIS frame's view space (the space the rest of the path tracing works in). Last frame's
// surfaces are kept as world positions and brought into this frame's view when read, so a lamp or a level's glowing panel
// that has not moved is the same record in both frames.
//
// Lights: index 0 .. lamps-1 = Rare's placed lights (lts); lamps .. lamps+triangles-1 = the triangles of the glowing pieces
// of the static level scene (the light list rl: the pieces with their first triangle). Moving glowing pieces are not in
// the list: the bounce still finds them.
//
// Passes (full-screen, the path tracer's root): main_ris (RTXDI's tiles of lights picked by power: ours, no PDF texture),
// main_initial, main_temporal, main_spatial (pairwise MIS), main_shade (the final pick's light with its shadow ray, into
// rx_light, which the trace pass reads).

//
// (Mon 7 Dec, part 6) PDZ_RX2 (set by offline/rtxdi2_passes_Mon07Dec.hlsl, which includes this file): ReSTIR DI done properly
// (pdz_pt_restir_di2_Mon07Dec). The same bridge and passes with NVIDIA's world-space light cells (ReGIR, its "onion": cells
// round the camera that grow with distance, each with 512 lights picked for that place), a pass that fills the cells
// (main_cells), a glowing triangle weighed by its glow map at the point in every pass, a pick along the surface's own
// directions (RTXDI's BRDF sample), the shade pass's shadow answer kept in the reservoir and used again, and the power
// tiles reweighed by each light's real strength. Without PDZ_RX2 this file compiles to the passes of Sun 6 Dec as before.

#ifdef PDZ_RX2
#define RTXDI_REGIR_MODE RTXDI_REGIR_ONION
#endif
#include "Rtxdi/RtxdiParameters.h"
#include "Rtxdi/DI/ReSTIRDIParameters.h"
#include "Rtxdi/LightSampling/RISBufferSegmentParameters.h"
#ifdef PDZ_RX2
#include "Rtxdi/ReGIR/ReGIRParameters.h"
#endif
#include "Rtxdi/Utils/RandomSamplerState.hlsli"

cbuffer RX : register(b1)
{
  RTXDI_RuntimeParameters rx_runtime;
  RTXDI_ReservoirBufferParameters rx_res_params;
  RTXDI_DIBufferIndices rx_buf;
  RTXDI_DIInitialSamplingParameters rx_initial;
  RTXDI_DITemporalResamplingParameters rx_temporal;
  RTXDI_DISpatialResamplingParameters rx_spatial;
  RTXDI_LightBufferParameters rx_lights;
  RTXDI_RISBufferSegmentParameters rx_ris_local;
  RTXDI_RISBufferSegmentParameters rx_ris_env;
  uint4 rx_frame; // x: the surface records' array this frame (0 / 1), y: 1 = last frame's records are valid, z: lights in all, w: RIS entries
#ifdef PDZ_RX2
  uint4 rx_more;  // x: the parts that are on (pdz_pt_restir_di2_parts_Mon07Dec), y: proposals for each tile entry, z: light slots in all the cells, w: the most frames a shadow answer is used again
  ReGIR_Parameters rx_regir; // NVIDIA's light cells (its own layout)
#endif
};
#ifdef PDZ_RX2
bool RxPart(uint bit) { return (rx_more.x & bit) != 0u; }
#endif
StructuredBuffer<float2> rx_offsets : register(t24);                 // the spatial pass's neighbour offsets (RTXDI's rule)
ByteAddressBuffer rl : register(t25);                                // the light list (below)
RWStructuredBuffer<RTXDI_PackedDIReservoir> rx_res : register(u3);   // RTXDI's reservoirs (3 arrays)
RWStructuredBuffer<uint2> rx_ris : register(u4);                     // RTXDI's RIS tiles: light index, 1 / its pick pdf
RWByteAddressBuffer rx_surf : register(u5);                          // the surface records, 32 bytes a pixel, two arrays
RWByteAddressBuffer rx_light : register(u6);                         // the shade pass's answer: rgb + 1, 16 bytes a pixel
#define RTXDI_LIGHT_RESERVOIR_BUFFER rx_res
#define RTXDI_RIS_BUFFER rx_ris
#define RTXDI_NEIGHBOR_OFFSETS_BUFFER rx_offsets

// ---- the light list (rl), made by the host each frame ----
// header (64 bytes): lamps, pieces, triangles, lamps last frame, pieces last frame, triangles last frame, where the lamp
// entries start, the piece entries, last frame's lamp entries, last frame's piece entries (byte offsets)
// lamp (16): the same lamp's index last frame (~0 = none), its pick probability, the running sum (lamps first, then pieces)
// piece (32): geometry, first triangle (from 0), triangles, the same piece last frame (~0 = none), its pick probability
//   (all its triangles), the running sum, 0, 0
// last frame's lamp (4): its index this frame (~0 = none); last frame's piece (16): first triangle, triangles, its index
//   this frame (~0 = none), 0
uint RlLamps() { return rl.Load(0); }
uint RlPieces() { return rl.Load(4); }
uint RlLampsLast() { return rl.Load(12); }
uint RlPiecesLast() { return rl.Load(16); }
uint RlLampAt(uint i) { return rl.Load(24) + i * 16; }
uint RlPieceAt(uint p) { return rl.Load(28) + p * 32; }
uint RlLampLastAt(uint i) { return rl.Load(32) + i * 4; }
uint RlPieceLastAt(uint p) { return rl.Load(36) + p * 16; }
// the piece a triangle number (from 0) belongs to: the last piece whose first triangle is not after it
uint RlFindPiece(uint t, uint n, bool last)
{
  uint lo = 0, hi = n;
  [loop] while (hi - lo > 1)
  {
    uint mid = (lo + hi) >> 1;
    uint first = rl.Load(last ? RlPieceLastAt(mid) : RlPieceAt(mid) + 4);
    if (first <= t)
    {
      lo = mid;
    }
    else
    {
      hi = mid;
    }
  }
  return lo;
}

// ---- view <-> world (w2v may carry a mirror or a scale: a full inverse) ----
float3 RxV2W(float3 v)
{
  float3 r0 = w2v[0].xyz, r1 = w2v[1].xyz, r2 = w2v[2].xyz;
  float3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
  float3 d = v - float3(w2v[0].w, w2v[1].w, w2v[2].w);
  return (c0 * d.x + c1 * d.y + c2 * d.z) / dot(r0, c0);
}
float3 RxV2WDir(float3 v)
{
  float3 r0 = w2v[0].xyz, r1 = w2v[1].xyz, r2 = w2v[2].xyz;
  // (the determinant's sign matters: the view's x is mirrored, pdz_fx_view_x_sign_Tue01Dec)
  return normalize((cross(r1, r2) * v.x + cross(r2, r0) * v.y + cross(r0, r1) * v.z) / dot(r0, cross(r1, r2)));
}
float3 RxW2V(float3 w) { return float3(dot(w2v[0].xyz, w) + w2v[0].w, dot(w2v[1].xyz, w) + w2v[1].w, dot(w2v[2].xyz, w) + w2v[2].w); }
float3 RxW2VDir(float3 w) { return normalize(float3(dot(w2v[0].xyz, w), dot(w2v[1].xyz, w), dot(w2v[2].xyz, w))); }
float3 RxW2LastV(float3 w) { return float3(dot(pw2v[0].xyz, w) + pw2v[0].w, dot(pw2v[1].xyz, w) + pw2v[1].w, dot(pw2v[2].xyz, w) + pw2v[2].w); }
// scene uv -> this pass's pixel position (the inverse of SceneUv: pixel centres at .5)
float2 RxUvToPixel(float2 uv) { return (uv + jit.xy) * (scn.z > 0.5 ? scn.xy : float2(1.0, 1.0)) * size.xy; }
// a unit vector in 32 bits (octahedral, 16 bits a side)
uint RxOct(float3 n)
{
  float2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
  p = n.z < 0.0 ? (1.0 - abs(p.yx)) * float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0) : p;
  uint2 q = uint2(round(saturate(p * 0.5 + 0.5) * 65535.0));
  return q.x | (q.y << 16);
}
float3 RxUnOct(uint v)
{
  float2 p = float2(v & 0xFFFFu, v >> 16) / 65535.0 * 2.0 - 1.0;
  float3 n = float3(p, 1.0 - abs(p.x) - abs(p.y));
  float t = saturate(-n.z);
  n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
  return normalize(n);
}

// ---- RTXDI's application bridge ----
struct RAB_Material
{
  uint dummy;
};
struct RAB_Surface
{
  float3 P;    // the surface point (this frame's view), where the light is reckoned
  float3 N;    // its normal
  float3 o;    // where its rays start (lifted off the surface)
  float depth; // its distance along the view axis in ITS frame's camera
  bool valid;
};
struct RAB_LightInfo
{
  uint kind; // 0 none, 1 one of Rare's placed lamps, 2 a glowing triangle
  uint index;
  uint gi;
  uint prim;
  float3 A, B, C;
  float glow; // (a glowing triangle) its piece's glow strength (Rare's material)
};
struct RAB_LightSample
{
  float3 x;       // the point on the light (the lamp's shadow point, or the triangle's point)
  float3 c;       // the light's contribution at the surface for this point, unshadowed (per unit of RTXDI's sample uv)
  float near_cm;  // a lamp's fixture zone
  float sa_pdf;   // a triangle point's solid-angle density
  uint kind;
  uint index;
};
RAB_Surface RAB_EmptySurface()
{
  RAB_Surface s;
  s.P = s.N = s.o = float3(0.0, 0.0, 0.0);
  s.depth = 0.0;
  s.valid = false;
  return s;
}
RAB_Material RAB_EmptyMaterial()
{
  RAB_Material m;
  m.dummy = 0;
  return m;
}
RAB_LightInfo RAB_EmptyLightInfo()
{
  RAB_LightInfo l;
  l.kind = l.index = l.gi = l.prim = 0;
  l.A = l.B = l.C = float3(0.0, 0.0, 0.0);
  l.glow = 0.0;
  return l;
}
RAB_LightSample RAB_EmptyLightSample()
{
  RAB_LightSample s;
  s.x = s.c = float3(0.0, 0.0, 0.0);
  s.near_cm = s.sa_pdf = 0.0;
  s.kind = s.index = 0;
  return s;
}
// the surface records: world point, world ray start, world normal (oct), flags (1 = valid)
uint RxSurfAt(int2 px, bool last)
{
  uint arr = last ? 1u - rx_frame.x : rx_frame.x;
  return (arr * uint(size.x) * uint(size.y) + uint(px.y) * uint(size.x) + uint(px.x)) * 32u;
}
void RxStoreSurface(int2 px, RAB_Surface s)
{
  uint at = RxSurfAt(px, false);
  float3 wp = RxV2W(s.P), wo = RxV2W(s.o);
  rx_surf.Store4(at, uint4(asuint(wp), asuint(wo.x)));
  rx_surf.Store4(at + 16, uint4(asuint(wo.y), asuint(wo.z), RxOct(RxV2WDir(s.N)), s.valid ? 1u : 0u));
}
RAB_Surface RAB_GetGBufferSurface(int2 px, bool previous)
{
  RAB_Surface s = RAB_EmptySurface();
  if (any(px < 0) || px.x >= int(size.x) || px.y >= int(size.y) || (previous && rx_frame.y == 0u))
  {
    return s;
  }
  uint at = RxSurfAt(px, previous);
  uint4 a = rx_surf.Load4(at), b = rx_surf.Load4(at + 16);
  if ((b.w & 1u) == 0u)
  {
    return s;
  }
  float3 wp = asfloat(a.xyz), wo = float3(asfloat(a.w), asfloat(b.x), asfloat(b.y));
  s.P = RxW2V(wp);
  s.o = RxW2V(wo);
  s.N = RxW2VDir(RxUnOct(b.z));
  s.depth = previous ? -RxW2LastV(wp).z : -s.P.z;
  s.valid = true;
  return s;
}
RAB_Material RAB_GetGBufferMaterial(int2 px, bool previous) { return RAB_EmptyMaterial(); }
RAB_Material RAB_GetMaterial(RAB_Surface s) { return RAB_EmptyMaterial(); }
bool RAB_AreMaterialsSimilar(RAB_Material a, RAB_Material b) { return true; } // (the similarity test is off)
bool RAB_IsSurfaceValid(RAB_Surface s) { return s.valid; }
float3 RAB_GetSurfaceWorldPos(RAB_Surface s) { return s.P; }
float3 RAB_GetSurfaceNormal(RAB_Surface s) { return s.N; }
float RAB_GetSurfaceLinearDepth(RAB_Surface s) { return s.depth; }
int2 RAB_ClampSamplePositionIntoView(int2 px, bool previous) { return clamp(px, int2(0, 0), int2(size.xy) - 1); }

RAB_LightInfo RxLoadLight(uint index)
{
  RAB_LightInfo l = RAB_EmptyLightInfo();
  uint lamps = RlLamps();
  if (index < lamps)
  {
    l.kind = 1u;
    l.index = index;
    return l;
  }
  uint t = index - lamps, np = RlPieces();
  if (np == 0u || t >= rx_frame.z - lamps)
  {
    return l;
  }
  uint p = RlFindPiece(t, np, false);
  uint4 e = rl.Load4(RlPieceAt(p));
  if (t < e.y || t - e.y >= e.z)
  {
    return l;
  }
  l.kind = 2u;
  l.index = index;
  l.gi = e.x;
  l.prim = t - e.y;
  l.glow = asfloat(rl.Load(RlPieceAt(p) + 24));
  PfTriangleAt(l.gi, l.prim, l.A, l.B, l.C);
  return l;
}
int RAB_TranslateLightIndex(uint index, bool current_to_last)
{
  if (current_to_last)
  {
    uint lamps = RlLamps();
    if (index < lamps)
    {
      uint m = rl.Load(RlLampAt(index));
      return m == 0xFFFFFFFFu ? -1 : int(m);
    }
    uint np = RlPieces(), t = index - lamps;
    if (np == 0u)
    {
      return -1;
    }
    uint p = RlFindPiece(t, np, false);
    uint4 e = rl.Load4(RlPieceAt(p));
    if (e.w == 0xFFFFFFFFu || t < e.y || t - e.y >= e.z)
    {
      return -1;
    }
    uint3 q = rl.Load3(RlPieceLastAt(e.w));
    return t - e.y < q.y ? int(RlLampsLast() + q.x + (t - e.y)) : -1;
  }
  uint lamps_last = RlLampsLast();
  if (index < lamps_last)
  {
    uint m = rl.Load(RlLampLastAt(index));
    return m == 0xFFFFFFFFu ? -1 : int(m);
  }
  uint npl = RlPiecesLast(), tl = index - lamps_last;
  if (npl == 0u)
  {
    return -1;
  }
  uint pl = RlFindPiece(tl, npl, true);
  uint3 ql = rl.Load3(RlPieceLastAt(pl));
  if (ql.z == 0xFFFFFFFFu || tl < ql.x || tl - ql.x >= ql.y)
  {
    return -1;
  }
  uint4 e = rl.Load4(RlPieceAt(ql.z));
  return tl - ql.x < e.z ? int(RlLamps() + e.y + (tl - ql.x)) : -1;
}
// last frame's lights are taken as they are now (found by their identity): a lamp that moved since is weighed where it is
// now in the temporal pass's bias correction (RTXDI's guide allows this where last frame's scene is not kept)
RAB_LightInfo RAB_LoadLightInfo(uint index, bool previous)
{
  if (previous)
  {
    int now = RAB_TranslateLightIndex(index, false);
    if (now < 0)
    {
      return RAB_EmptyLightInfo();
    }
    return RxLoadLight(uint(now));
  }
  return RxLoadLight(index);
}
RAB_LightInfo RAB_LoadCompactLightInfo(uint at) { return RAB_EmptyLightInfo(); }
bool RAB_StoreCompactLightInfo(uint at, RAB_LightInfo l) { return false; }
float RAB_EvaluateLocalLightSourcePdf(uint index)
{
  uint lamps = RlLamps();
  if (index < lamps)
  {
    return asfloat(rl.Load(RlLampAt(index) + 4));
  }
  uint np = RlPieces(), t = index - lamps;
  if (np == 0u)
  {
    return 0.0;
  }
  uint4 e = rl.Load4(RlPieceAt(RlFindPiece(t, np, false)));
  return asfloat(rl.Load(RlPieceAt(RlFindPiece(t, np, false)) + 16)) / float(max(e.z, 1u));
}

// (Sun 6 Dec) the lantern search (PfLampPoint's rays to a glowing shade round a lamp) only where the light is finally
// shaded: the candidates and their reuse weigh a lamp by its light at the pixel, which the search barely changes, and its
// up to three rays per candidate made the passes cost ~55 ms a frame. Set by main_shade.
static bool rx_shade_search = false;
// (Mon 7 Dec, part 6) a glowing triangle's light is Rare's glow map read at the point (not the piece's strength): set by a
// pass of PDZ_RX2 (every pass with part 8; its shade pass always). Never set without PDZ_RX2
static bool rx_exact_glow = false;
#ifdef PDZ_RX2
// ---- (part 6) a light's strength in one unit for lamps and glowing triangles: the light it gives a surface that faces it
// from 1 cm (so about strength / d^2 from d cm). Only steers which lights are looked at: RTXDI weighs every pick by its
// real light at the pixel. Never 0 for a light that can give light ----
float RxLampStrength(uint i, out float reach)
{
  float4 lp = asfloat(lts.Load4(i * 128));
  float4 lc = asfloat(lts.Load4(i * 128 + 16));
  float4 lf = asfloat(lts.Load4(i * 128 + 32));
  float tab = asfloat(lts.Load(i * 128 + 60));
  reach = 0.0;
  if (tab < 0.0 || (tab == 0.0 && lp.w < 0.5 && (uint(rxo.w + 0.5) & 1u) == 0u))
  {
    return 0.0; // (the table's "no light"; one of Rare's fill lights: PfLight gives them nothing)
  }
  if (tab > 0.0)
  {
    // the lights table: intensity / d^2 in Rare's hue (brightest channel 1), out to the table's reach
    float3 hue = PfDec(lc.rgb);
    hue /= max(max(hue.r, max(hue.g, hue.b)), 1e-6);
    reach = max(lp.w, 1.0);
    return tab * PfLum(hue);
  }
  // Rare's own fall-off (a straight line down to nothing at its reach): its light half-way out, as intensity / d^2
  reach = lf.x < -1e-6 ? clamp(-lf.y / lf.x, 1.0, 20000.0) : 2000.0;
  float half_way = 0.5 * reach;
  return max(PfLum(PfDec(lc.rgb * saturate(half_way * lf.x + lf.y))) * half_way * half_way, 1e-12);
}
// the share of a glowing triangle that glows: its glow map's mean about the triangle's middle, as wide as the triangle
// (0.02 at least: a thin lit strip on a large dark triangle must still be found). The static level scene's pieces (the list
// holds no others); the map's coordinate as PtSurface finds it (the second per-vertex slot, a sliding picture's matrix)
// (TRACK B, the ReSTIR check: part 256) the same mean in colour: what NVIDIA's mesh light processing keeps for each
// triangle (its emissive texture over the triangle, one sample). A constant glow without a map (Rare's constant-glow
// programs: bit 28 of the mask-map word, not glass) is 1, as PtSurface has it; before, such a triangle had strength 0
// here, so the cells never offered it
float3 RxTriangleMean(RAB_LightInfo l)
{
  uint gf = geo.Load(l.gi * 4);
  uint2 m0 = mats.Load2(l.gi * 96);
  uint gt = m0.y >> 16;
  if (!(m0.y & 16u) || gt == 0u)
  {
    bool constant = RxPart(256u) && (m0.y & 16u) != 0u && (mats.Load(l.gi * 96 + 60) & 0x10000000u) != 0u && (m0.y & 512u) == 0u;
    return constant ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0); // (no glow map bound: no glow, as PtSurface)
  }
  if (!(gf & 0x80000000u))
  {
    return float3(1.0, 1.0, 1.0);
  }
  uint v0 = (gf & 0x7FFFFFFFu) + l.prim * 3;
  float2 ua = asfloat(svtx.Load2(v0 * 20 + 12)), ub = asfloat(svtx.Load2(v0 * 20 + 32)), uc = asfloat(svtx.Load2(v0 * 20 + 52));
  float2 ga = ua, gb = ub, gc = uc;
  uint2 sw = mats.Load2(l.gi * 96 + 72);
  if (sw.x != 0u && (sw.y & 12u) != 0u)
  {
    uint q0 = (sw.x - 1u + l.prim * 3u) * 8u;
    ga = asfloat(sec2.Load2(q0));
    gb = asfloat(sec2.Load2(q0 + 8u));
    gc = asfloat(sec2.Load2(q0 + 16u));
    if ((sw.y & 8u) != 0u)
    {
      ua = ga;
      ub = gb;
      uc = gc;
    }
  }
  uint sl = (m0.y >> 12) & 15u;
  if (sl != 0u)
  {
    uint mb;
    mats.GetDimensions(mb);
    uint sa = mb - 15u * 24u + (sl - 1u) * 24u;
    float3 sx = asfloat(mats.Load3(sa)), sy = asfloat(mats.Load3(sa + 12));
    ga = float2(dot(sx, float3(ua, 1.0)), dot(sy, float3(ua, 1.0)));
    gb = float2(dot(sx, float3(ub, 1.0)), dot(sy, float3(ub, 1.0)));
    gc = float2(dot(sx, float3(uc, 1.0)), dot(sy, float3(uc, 1.0)));
  }
  Texture2D<float4> gx = albedo_tex[NonUniformResourceIndex(gt - 1u)];
  float gw, gh;
  gx.GetDimensions(gw, gh);
  float2 e1 = gb - ga, e2 = gc - ga;
  float texels = 0.5 * abs(e1.x * e2.y - e1.y * e2.x) * gw * gh;
  return gx.SampleLevel(s_wrap, (ga + gb + gc) / 3.0, max(0.5 * log2(max(texels, 1.0)), 0.0)).rgb;
}
float RxTriangleLit(RAB_LightInfo l)
{
  float3 mean = RxTriangleMean(l);
  float top = max(mean.r, max(mean.g, mean.b));
  return top <= 0.0 ? 0.0 : clamp(top, 0.02, 1.0);
}
float RxLightStrength(RAB_LightInfo l, out float3 centre, out float reach)
{
  centre = float3(0.0, 0.0, 0.0);
  reach = 1e9;
  if (l.kind == 1u)
  {
    centre = asfloat(lts.Load3(l.index * 128));
    return RxLampStrength(l.index, reach);
  }
  if (l.kind == 2u)
  {
    centre = (l.A + l.B + l.C) / 3.0;
    float area = 0.5 * length(cross(l.B - l.A, l.C - l.A));
    // (the map's lit share x the material's glow colour as light: a map of lit strips on black gives its strips' light)
    float le = PfLum(PfDec(asfloat(mats.Load3(l.gi * 96 + 20)) * sgi.w));
    return area * le * RxTriangleLit(l) / 3.14159265 * pad[0].x;
  }
  return 0.0;
}
#endif
// a point of the light for this surface. uv: RTXDI's two numbers (kept in its reservoirs)
RAB_LightSample RAB_SamplePolymorphicLight(RAB_LightInfo l, RAB_Surface s, float2 uv)
{
  RAB_LightSample r = RAB_EmptyLightSample();
  r.kind = l.kind;
  r.index = l.index;
  if (l.kind == 1u)
  {
    // one of Rare's lamps: its light here (fall-off, cone, pattern: Rare's), and the point its shadow ray goes to (the
    // shade search's own rays fixed by uv, so the same uv gives the same point)
    float w;
    float4 lp;
    r.c = PfDec(PfLight(l.index, s.P, s.N, w, lp));
    if (rx_shade_search)
    {
      uint sd = PtHash(asuint(uv.x) * 747796405u ^ PtHash(asuint(uv.y) ^ (l.index * 2891336453u)));
      r.x = PfLampPoint(l.index, lp.xyz, uv, sd, r.near_cm);
    }
    else
    {
      // (PfLampPoint's own point on the lamp's sphere, without the search)
      float z = uv.x * 2.0 - 1.0, a = 6.2831853 * uv.y, rr = sqrt(saturate(1.0 - z * z));
      r.x = lp.xyz + sgi.x * float3(rr * cos(a), rr * sin(a), z);
      r.near_cm = sgi.y;
    }
    return r;
  }
  if (l.kind == 2u)
  {
    // a point on the glowing triangle (even over its area), Rare's glow map read there
    float r1 = sqrt(uv.x), r2 = uv.y;
    float2 bc = float2(r1 * (1.0 - r2), r1 * r2);
    float3 x = l.A + (l.B - l.A) * bc.x + (l.C - l.A) * bc.y;
    float3 nx = cross(l.B - l.A, l.C - l.A);
    float a2 = length(nx);
    float3 dv = x - s.o;
    float d2 = dot(dv, dv);
    r.x = x;
    if (a2 <= 1e-6 || d2 < 1.0)
    {
      return r;
    }
    float d = sqrt(d2);
    float3 w = dv / d;
    float cs = dot(s.N, w), cx = abs(dot(nx / a2, w));
    if (cs <= 0.0 || cx <= 0.0)
    {
      return r;
    }
    float area = 0.5 * a2;
    float3 le;
    if (rx_shade_search || rx_exact_glow)
    {
      PtHit h = PtSurface(s.o, w, d, l.gi, l.prim, bc, 0.002);
      if (!(h.flags & 16u) || PfCardOnLamp(h.P))
      {
        return r; // (a lamp's own shade: that lamp's light is Rare's placed light)
      }
#ifdef PDZ_RX2
      if (PfGlowUnlitRule() && PfRareLitAt(h.P))
      {
        return r; // (pdz_pt_glow_where_unlit_Sun06Dec, as the bounce has it: Rare placed a light for that place)
      }
#endif
      le = PfDec(h.emissive * sgi.w);
    }
    else
    {
      // (Sun 6 Dec) the candidates' weight: the piece's own glow strength (Rare's material), not its glow map at the point;
      // ReSTIR stays unbiased with any weight that is not zero where there is light, and the shade pass reads the map
      le = PfDec(l.glow.xxx * sgi.w);
#ifdef PDZ_RX2
      if (RxPart(256u))
      {
        // (TRACK B, the ReSTIR check) NVIDIA's rule for a mesh light: the triangle's own average radiance (Rare's glow
        // colour x its glow map's mean over the triangle; never 0 where the triangle can glow)
        float3 mean = RxTriangleMean(l);
        le = max(mean.r, max(mean.g, mean.b)) <= 0.0 ? float3(0.0, 0.0, 0.0)
                                                     : PfDec(asfloat(mats.Load3(l.gi * 96 + 20)) * sgi.w * max(mean, 0.02));
      }
#endif
    }
    r.c = le * cs * cx * area / (3.14159265 * d2) * pad[0].x;
    r.sa_pdf = d2 / (cx * area);
  }
  return r;
}
float RAB_GetLightSampleTargetPdfForSurface(RAB_LightSample ls, RAB_Surface s) { return PfLum(ls.c); }
#ifdef PDZ_RX2
// (part 6) how much a light matters to a cell of NVIDIA's light cells (centre and radius in this frame's view space): its
// strength over the squared distance (no nearer than the cell's radius); nothing from a lamp that does not reach the cell
float RAB_GetLightTargetPdfForVolume(RAB_LightInfo l, float3 centre, float radius)
{
  float3 at;
  float reach;
  float strength = RxLightStrength(l, at, reach);
  float d = length(at - centre);
  if (strength <= 0.0 || d - radius > reach)
  {
    return 0.0;
  }
  d = max(d, radius);
  return strength / max(d * d, 1.0);
}
#else
float RAB_GetLightTargetPdfForVolume(RAB_LightInfo l, float3 centre, float radius) { return 0.0; } // (ReGIR is off)
#endif
void RAB_GetLightDirDistance(RAB_Surface s, RAB_LightSample ls, out float3 dir, out float dist)
{
  float3 d = ls.x - s.o;
  dist = length(d);
  dir = d / max(dist, 1e-4);
}
bool RAB_IsAnalyticLightSample(RAB_LightSample ls) { return ls.kind == 1u; }
float RAB_LightSampleSolidAnglePdf(RAB_LightSample ls) { return ls.sa_pdf; }
// the shadow ray, as the path tracing's own (a lamp's fixture rules for lamps)
bool RxVisible(RAB_Surface s, RAB_LightSample ls)
{
  if (ls.kind == 1u)
  {
    return PfLampVisAt(ls.index, s.o, ls.x, ls.near_cm) > 0.5;
  }
  if (ls.kind == 2u)
  {
    float3 d = ls.x - s.o;
    float l = length(d);
    return PfVis(s.o, d / max(l, 1e-4), max(l - 1.0, 0.0)) > 0.5;
  }
  return false;
}
bool RAB_GetConservativeVisibility(RAB_Surface s, RAB_LightSample ls) { return RxVisible(s, ls); }
// (last frame's scene is not kept: this frame's, from the current surface; RTXDI's guide allows it)
bool RAB_GetTemporalConservativeVisibility(RAB_Surface s, RAB_Surface last, RAB_LightSample ls) { return RxVisible(s, ls); }
// no environment light (the sky is the trace's own)
float2 RAB_GetEnvironmentMapRandXYFromDir(float3 d) { return float2(0.0, 0.0); }
float RAB_EvaluateEnvironmentMapSamplingPdf(float3 d) { return 0.0; }
// the surface's own light directions (the bounce's: cosine)
float RAB_SurfaceEvaluateBrdfPdf(RAB_Surface s, float3 d) { return max(dot(s.N, d), 0.0) / 3.14159265; }
bool RAB_SurfaceImportanceSampleBrdf(RAB_Surface s, inout RTXDI_RandomSamplerState rng, out float3 d)
{
  float u1 = RTXDI_GetNextRandom(rng), u2 = RTXDI_GetNextRandom(rng);
  float r = sqrt(u1), a = 6.2831853 * u2;
  float3 t = abs(s.N.z) < 0.999 ? normalize(cross(s.N, float3(0.0, 0.0, 1.0))) : float3(1.0, 0.0, 0.0);
  float3 b = cross(s.N, t);
  d = normalize(t * (r * cos(a)) + b * (r * sin(a)) + s.N * sqrt(max(1.0 - u1, 0.0)));
  return true;
}
// (Mon 7 Dec, part 6) where the surface's own rays start (lifted off it, as the trace's bounce): set by the initial pass of
// PDZ_RX2 before RTXDI's BRDF sample (RTXDI hands the surface point itself)
#ifdef PDZ_RX2
// (Mon 7 Dec, TRACK B, step 6: part 64) the glowing objects' candidates come from the surface's own area's list
// (pdz_pt_light_areas_Mon07Dec's, the buffer `gobj`), their pieces left out of the power list by the host
bool RxAreaLists() { return RxPart(64u) && trb.z > 0.5 && trb.w > 0.5 && gobj.Load(0) != 0u; }
#endif
static float3 rx_ray_o = float3(0.0, 0.0, 0.0);
static bool rx_ray_o_set = false;
// a ray that may meet a listed glowing triangle: its light index and the uv that gives that point
bool RAB_TraceRayForLocalLight(float3 origin, float3 dir, float tmin, float tmax, out uint index, out float2 uv)
{
  index = RTXDI_InvalidLightIndex;
  uv = float2(0.0, 0.0);
  RayDesc r;
  r.Origin = rx_ray_o_set ? rx_ray_o : origin;
  r.Direction = dir;
  r.TMin = rx_ray_o_set ? 0.0 : tmin;
  r.TMax = tmax;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  PT_PROCEED_GLOW(q, 150.0);
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return false;
  }
  uint gi = q.CommittedInstanceID() + q.CommittedGeometryIndex(), np = RlPieces();
#ifdef PDZ_RX2
  if (RxAreaLists() && PfObjListed(gi))
  {
    return true; // (TRACK B, step 6) an objects' piece: the areas' lists pick it (RxAreaGlow), with no pick density here
  }
#endif
  uint lo = 0, hi = np;
  [loop] while (lo < hi)
  {
    uint mid = (lo + hi) >> 1;
    uint g = rl.Load(RlPieceAt(mid));
    if (g == gi)
    {
      uint4 e = rl.Load4(RlPieceAt(mid));
      float2 bc = q.CommittedTriangleBarycentrics();
      float r1 = bc.x + bc.y;
      index = RlLamps() + e.y + q.CommittedPrimitiveIndex();
      uv = float2(r1 * r1, r1 > 0.0 ? bc.y / r1 : 0.0);
      return true;
    }
    if (g < gi)
    {
      lo = mid + 1;
    }
    else
    {
      hi = mid;
    }
  }
  return true; // (something else: no light)
}

// the temporal pass's bias correction up to ray traced (RTXDI defines it only in its spatial file, included later)
#define RTXDI_ALLOWED_BIAS_CORRECTION RTXDI_BIAS_CORRECTION_RAY_TRACED
#include "Rtxdi/LightSampling/PresamplingFunctions.hlsli"
#include "Rtxdi/DI/InitialSampling.hlsli"
#include "Rtxdi/DI/TemporalResampling.hlsli"
#include "Rtxdi/DI/SpatialResampling.hlsli"
#include "Rtxdi/DI/ReservoirStorage.hlsli"

// ---- the surface of this pixel (as the trace pass finds it) ----
RAB_Surface RxPrimary(float4 pos)
{
  RAB_Surface s = RAB_EmptySurface();
  float2 uv = SceneUv(pos);
  if (any(uv > 1.0))
  {
    return s;
  }
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || P.z > PF_NEAR || !PfNearWorld(P))
  {
    return s; // (the sky, or too near: the gun keeps the trace's own light)
  }
  float3 N = pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv);
  P = PfStart(P, N);
  float3 o = P + N * PfLift(P.z);
  s.o = PfSeen(P, o);
  s.P = P;
  s.N = N;
  s.depth = -P.z;
  s.valid = true;
  return s;
}

// ---- the passes ----
// RTXDI's tiles: each entry a light picked by its power (lamps and pieces in one running sum; a piece's triangle evenly)
// one light by the host's running sum (lamps first, then pieces; a piece's triangle evenly): its index and its probability
#ifdef PDZ_RX2
// (Mon 7 Dec, TRACK B, step 6) `cands` glowing triangles from the area's list of the surface: an object by its share
// there, a triangle of it by area; each weighed by its real light at the surface (as every candidate of RTXDI's), one
// kept. The reservoir is finished as RTXDI finishes its own groups of lights (infinite lights, the environment)
RTXDI_DIReservoir RxAreaGlow(inout RTXDI_RandomSamplerState rng, RAB_Surface s, uint cands, inout RAB_LightSample kept)
{
  RTXDI_DIReservoir st = RTXDI_EmptyDIReservoir();
  uint obj_off = gobj.Load(12), tri_off = gobj.Load(16);
  uint first = 0, count = 0;
  bool area = PfObjArea(s.P, first, count);
  uint lamps = RlLamps(), np = RlPieces();
  if (np == 0u || cands == 0u || gobj.Load(0) == 0u)
  {
    return st;
  }
  [loop] for (uint c = 0u; c < cands; ++c)
  {
    float um = RTXDI_GetNextRandom(rng), u = RTXDI_GetNextRandom(rng), ut = RTXDI_GetNextRandom(rng);
    float2 uv = float2(RTXDI_GetNextRandom(rng), RTXDI_GetNextRandom(rng));
    float rk = RTXDI_GetNextRandom(rng);
    float po = 0.0;
    uint oi = PfObjPick(area, first, count, um, u, po);
    uint3 og = gobj.Load3(obj_off + oi * 48u + 16u); // geometry, first triangle, triangles
    if (po <= 0.0 || og.z == 0u)
    {
      continue;
    }
    // the triangle by area, and its share of the object
    uint tl = 0, th = og.z - 1u;
    [loop] while (tl < th)
    {
      uint mid = (tl + th) >> 1;
      if (asfloat(gobj.Load(tri_off + (og.y + mid) * 8 + 4)) > ut)
      {
        th = mid;
      }
      else
      {
        tl = mid + 1;
      }
    }
    uint2 te = gobj.Load2(tri_off + (og.y + tl) * 8);
    float pt = asfloat(te.y) - (tl > 0u ? asfloat(gobj.Load(tri_off + (og.y + tl - 1u) * 8 + 4)) : 0.0);
    // the triangle's light index: its piece in the light list (by geometry)
    uint pl = 0, ph = np;
    uint at = 0xFFFFFFFFu;
    [loop] while (pl < ph)
    {
      uint mid = (pl + ph) >> 1;
      uint g = rl.Load(RlPieceAt(mid));
      if (g == og.x)
      {
        at = mid;
        break;
      }
      if (g < og.x)
      {
        pl = mid + 1;
      }
      else
      {
        ph = mid;
      }
    }
    if (at == 0xFFFFFFFFu || pt <= 0.0)
    {
      continue;
    }
    uint4 pe = rl.Load4(RlPieceAt(at));
    if (te.x >= pe.z)
    {
      continue;
    }
    RAB_LightInfo l = RAB_EmptyLightInfo();
    l.kind = 2u;
    l.index = lamps + pe.y + te.x;
    l.gi = og.x;
    l.prim = te.x;
    l.glow = asfloat(rl.Load(RlPieceAt(at) + 24));
    PfTriangleAt(l.gi, l.prim, l.A, l.B, l.C);
    RAB_LightSample ls = RAB_SamplePolymorphicLight(l, s, uv);
    float tp = RAB_GetLightSampleTargetPdfForSurface(ls, s);
    if (RTXDI_StreamSample(st, l.index, uv, rk, tp, 1.0 / (po * pt)))
    {
      kept = ls;
    }
  }
  RTXDI_FinalizeResampling(st, 1.0, float(cands));
  st.M = 1;
  return st;
}
#endif
void RxPowerPick(inout RTXDI_RandomSamplerState rng, out uint index, out float pdf)
{
  float u = RTXDI_GetNextRandom(rng);
  uint lamps = RlLamps(), np = RlPieces();
  // the running sum: lamps first, then pieces
  index = RTXDI_InvalidLightIndex;
  pdf = 0.0;
  uint lo = 0, hi = lamps;
  if (lamps > 0u && asfloat(rl.Load(RlLampAt(lamps - 1u) + 8)) > u)
  {
    [loop] while (lo < hi)
    {
      uint mid = (lo + hi) >> 1;
      if (asfloat(rl.Load(RlLampAt(mid) + 8)) > u)
      {
        hi = mid;
      }
      else
      {
        lo = mid + 1;
      }
    }
    index = lo;
    pdf = asfloat(rl.Load(RlLampAt(lo) + 4));
  }
  else if (np > 0u)
  {
    lo = 0;
    hi = np - 1u;
    [loop] while (lo < hi)
    {
      uint mid = (lo + hi) >> 1;
      if (asfloat(rl.Load(RlPieceAt(mid) + 20)) > u)
      {
        hi = mid;
      }
      else
      {
        lo = mid + 1;
      }
    }
    uint4 pe = rl.Load4(RlPieceAt(lo));
    uint tri = min(uint(RTXDI_GetNextRandom(rng) * float(pe.z)), pe.z - 1u);
    index = lamps + pe.y + tri;
    pdf = asfloat(rl.Load(RlPieceAt(lo) + 16)) / float(max(pe.z, 1u));
  }
}
float4 main_ris(float4 pos : SV_Position) : SV_Target
{
  uint e = uint(pos.y) * uint(size.x) + uint(pos.x);
  if (e >= rx_frame.w)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  RTXDI_RandomSamplerState rng = RTXDI_InitRandomSampler(uint2(e & 0xFFFu, e >> 12), rx_runtime.frameIndex, 7u);
  uint index;
  float pdf;
#ifdef PDZ_RX2
  // (part 6, part 16) the host's sums know a lamp's colour and reach and a piece's glow colour, not its glow map nor its
  // triangles' sizes: several proposals by those sums, one kept by the light's real strength (RxLightStrength), with the
  // weight that keeps the sum over all lights right (resampling, as NVIDIA's cells do with these entries)
  uint proposals = RxPart(16u) ? clamp(rx_more.y, 1u, 16u) : 1u;
  if (proposals > 1u)
  {
    uint kept = RTXDI_InvalidLightIndex;
    float kept_strength = 0.0, sum = 0.0;
    [loop] for (uint k = 0u; k < proposals; ++k)
    {
      RxPowerPick(rng, index, pdf);
      if (pdf <= 0.0)
      {
        continue;
      }
      float3 at;
      float reach;
      float strength = RxLightStrength(RxLoadLight(index), at, reach);
      float w = strength / (pdf * float(proposals));
      sum += w;
      if (RTXDI_GetNextRandom(rng) * sum < w)
      {
        kept = index;
        kept_strength = strength;
      }
    }
    rx_ris[e] = kept_strength > 0.0 ? uint2(kept, asuint(sum / kept_strength)) : uint2(0u, 0u);
    return float4(0.0, 0.0, 0.0, 0.0);
  }
#endif
  RxPowerPick(rng, index, pdf);
  rx_ris[e] = pdf > 0.0 ? uint2(index, asuint(1.0 / pdf)) : uint2(0u, 0u);
  return float4(0.0, 0.0, 0.0, 0.0);
}
#ifdef PDZ_RX2
// (part 6) NVIDIA's light cells: each target pixel fills one light slot of a cell (RTXDI's own ReGIR build: several lights
// from the tiles above, one kept by how much it matters to that cell). After main_ris, before main_initial
float4 main_cells(float4 pos : SV_Position) : SV_Target
{
  uint slot = uint(pos.y) * uint(size.x) + uint(pos.x);
  if (slot >= rx_more.z)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  RTXDI_RandomSamplerState rng = RTXDI_InitRandomSampler(uint2(slot & 0xFFFFu, slot >> 16), rx_runtime.frameIndex, 8u);
  RTXDI_RandomSamplerState coherent = RTXDI_InitRandomSampler(uint2(slot >> 8, 0u), rx_runtime.frameIndex, 9u);
  RTXDI_PresampleLocalLightsForReGIR(rng, coherent, slot, rx_lights.localLightBufferRegion, rx_ris_local, rx_regir);
  return float4(0.0, 0.0, 0.0, 0.0);
}
#endif
float4 main_initial(float4 pos : SV_Position) : SV_Target
{
  int2 px = int2(pos.xy);
  RAB_Surface s = RxPrimary(pos);
  RxStoreSurface(px, s);
  RTXDI_DIReservoir r = RTXDI_EmptyDIReservoir();
  if (s.valid)
  {
    RTXDI_RandomSamplerState rng = RTXDI_InitRandomSampler(uint2(px), rx_runtime.frameIndex, 1u);
    RTXDI_RandomSamplerState coherent = RTXDI_InitRandomSampler(uint2(px) / RTXDI_TILE_SIZE_IN_PIXELS, rx_runtime.frameIndex, 1u);
    RAB_LightSample ls = RAB_EmptyLightSample();
    // (RTXDI tests the pick's visibility itself here: enableInitialVisibility)
#ifdef PDZ_RX2
    rx_exact_glow = RxPart(8u);
    rx_ray_o = s.o;
    rx_ray_o_set = true;
    // (TRACK B, step 6) with the areas' lists: RTXDI's own picks (lamps, glow outside the objects) without their shadow
    // ray, joined with the area's glow pick as RTXDI joins its own groups of lights, then the one shadow ray
    bool by_area = RxAreaLists();
    RTXDI_DIInitialSamplingParameters ip = rx_initial;
    if (by_area)
    {
      ip.enableInitialVisibility = 0;
    }
    r = RTXDI_SampleLightsForSurface(rng, coherent, s, ip, rx_lights, rx_ris_local, rx_ris_env, rx_regir, ls);
    if (by_area)
    {
      RAB_LightSample gs = RAB_EmptyLightSample();
      RTXDI_DIReservoir gr = RxAreaGlow(rng, s, 4u, gs);
      RTXDI_DIReservoir both = RTXDI_EmptyDIReservoir();
      RTXDI_CombineDIReservoirs(both, r, 0.5, r.targetPdf);
      if (RTXDI_CombineDIReservoirs(both, gr, RTXDI_GetNextRandom(rng), gr.targetPdf))
      {
        ls = gs;
      }
      RTXDI_FinalizeResampling(both, 1.0, 1.0);
      both.M = 1;
      r = both;
      if (rx_initial.enableInitialVisibility != 0 && RTXDI_IsValidDIReservoir(r) && !RAB_GetConservativeVisibility(s, ls))
      {
        RTXDI_StoreVisibilityInDIReservoir(r, 0, true);
      }
    }
#else
    r = RTXDI_SampleLightsForSurface(rng, coherent, s, rx_initial, rx_lights, rx_ris_local, rx_ris_env, ls);
#endif
  }
  RTXDI_StoreDIReservoir(r, rx_res_params, uint2(px), rx_buf.initialSamplingOutputBufferIndex);
  return float4(0.0, 0.0, 0.0, 0.0);
}
float4 main_temporal(float4 pos : SV_Position) : SV_Target
{
  int2 px = int2(pos.xy);
  RAB_Surface s = RAB_GetGBufferSurface(px, false);
  RTXDI_DIReservoir r = RTXDI_LoadDIReservoir(rx_res_params, uint2(px), rx_buf.initialSamplingOutputBufferIndex);
  if (s.valid && rx_frame.y != 0u)
  {
    // where this surface was last frame (the scene's own points do not move: the camera's motion)
    float3 lv = RxW2LastV(RxV2W(s.P));
    float3 motion = float3(RxUvToPixel(ToUv(lv)) - (float2(px) + 0.5), -lv.z - s.depth);
    RTXDI_RandomSamplerState rng = RTXDI_InitRandomSampler(uint2(px), rx_runtime.frameIndex, 2u);
#ifdef PDZ_RX2
    rx_exact_glow = RxPart(8u);
#endif
    int2 tpos;
    RAB_LightSample sel = RAB_EmptyLightSample();
    r = RTXDI_DITemporalResampling(uint2(px), s, r, rng, rx_runtime, rx_res_params, motion, rx_buf.temporalResamplingInputBufferIndex,
                                   rx_temporal, tpos, sel);
  }
  RTXDI_StoreDIReservoir(r, rx_res_params, uint2(px), rx_buf.temporalResamplingOutputBufferIndex);
  return float4(0.0, 0.0, 0.0, 0.0);
}
float4 main_spatial(float4 pos : SV_Position) : SV_Target
{
  int2 px = int2(pos.xy);
  RAB_Surface s = RAB_GetGBufferSurface(px, false);
  RTXDI_DIReservoir r = RTXDI_LoadDIReservoir(rx_res_params, uint2(px), rx_buf.spatialResamplingInputBufferIndex);
  if (s.valid)
  {
    RTXDI_RandomSamplerState rng = RTXDI_InitRandomSampler(uint2(px), rx_runtime.frameIndex, 3u);
#ifdef PDZ_RX2
    rx_exact_glow = RxPart(8u);
#endif
    RAB_LightSample sel = RAB_EmptyLightSample();
    r = RTXDI_DISpatialResamplingWithPairwiseMIS(uint2(px), s, r, rng, rx_runtime, rx_res_params, rx_buf.spatialResamplingInputBufferIndex,
                                                 rx_spatial, sel);
  }
  RTXDI_StoreDIReservoir(r, rx_res_params, uint2(px), rx_buf.spatialResamplingOutputBufferIndex);
  return float4(0.0, 0.0, 0.0, 0.0);
}
#ifdef PDZ_RX2
// (TRACK B, the ReSTIR check: part 128) NVIDIA's boiling filter, run where its guide puts it, straight after the temporal
// pass. What it is for: now and then a pixel finds a very unlikely light that matters to a wide area, and reuse then
// spreads that one pick to its neighbours as a flash. Such a pick stands out by its weight, so the rule is: take the
// average weight of the picks of a 16 x 16 block that
// have one, and a pick heavier than that average x (10 / strength - 9) is dropped. NVIDIA's is one compute pass with
// shared memory; here two full-screen passes do the same sums: main_boil_a a pixel a block (size.xy the blocks' grid,
// size.zw the picture's size; the averages go to the start of rx_light, which the shade pass writes afresh later),
// main_boil_b every pixel. Strength: NVIDIA's default
#define RX_BOIL_STRENGTH 0.2
float4 main_boil_a(float4 pos : SV_Position) : SV_Target
{
  uint2 b = uint2(pos.xy), full = uint2(size.zw + 0.5);
  float sum = 0.0;
  uint n = 0u;
  [loop] for (uint y = 0u; y < 16u; ++y)
  {
    [loop] for (uint x = 0u; x < 16u; ++x)
    {
      uint2 px = b * 16u + uint2(x, y);
      if (px.x < full.x && px.y < full.y)
      {
        RTXDI_DIReservoir r = RTXDI_LoadDIReservoir(rx_res_params, px, rx_buf.temporalResamplingOutputBufferIndex);
        if (r.weightSum > 0.0)
        {
          sum += r.weightSum;
          ++n;
        }
      }
    }
  }
  rx_light.Store((b.y * uint(size.x + 0.5) + b.x) * 16u, asuint(n > 0u ? sum / float(n) : 0.0));
  return float4(0.0, 0.0, 0.0, 0.0);
}
float4 main_boil_b(float4 pos : SV_Position) : SV_Target
{
  uint2 px = uint2(pos.xy);
  RTXDI_DIReservoir r = RTXDI_LoadDIReservoir(rx_res_params, px, rx_buf.temporalResamplingOutputBufferIndex);
  uint bw = (uint(size.x + 0.5) + 15u) / 16u;
  float average = asfloat(rx_light.Load(((px.y / 16u) * bw + px.x / 16u) * 16u));
  if (r.weightSum > average * (10.0 / RX_BOIL_STRENGTH - 9.0))
  {
    RTXDI_StoreDIReservoir(RTXDI_EmptyDIReservoir(), rx_res_params, px, rx_buf.temporalResamplingOutputBufferIndex);
  }
  return float4(0.0, 0.0, 0.0, 0.0);
}
#endif
// the final pick: its light with a full shadow ray; a pick found in shadow is dropped from the reservoir (it is the next
// frame's temporal input), as RTXDI's own shading does
float4 main_shade(float4 pos : SV_Position) : SV_Target
{
  int2 px = int2(pos.xy);
  RAB_Surface s = RAB_GetGBufferSurface(px, false);
  float3 c = float3(0.0, 0.0, 0.0);
  uint kind = 0u; // (Mon 7 Dec, part 6) what the answer is: 1 a lamp's light, 2 a glowing triangle's (the noise measurement splits by it)
  uint hist = 0u; // (part 6, testing) the samples this pixel's pick stands on (the reservoir's M): the measurement's proof that reuse adds up
#ifdef PDZ_RX2
  // (part 6) RTXDI's own shading rule: a shadow answer found in the last frames (at most rx_more.w old, within 16 pixels)
  // is used again and no ray is traced; else the full shadow ray (a lamp's lantern search with it), its answer kept in the
  // reservoir for the next frames, a pick found in shadow dropped from it
  rx_exact_glow = true;
  if (s.valid)
  {
    RTXDI_DIReservoir r = RTXDI_LoadDIReservoir(rx_res_params, uint2(px), rx_buf.shadingInputBufferIndex);
    hist = uint(clamp(r.M, 0.0, 65535.0));
    if (RTXDI_IsValidDIReservoir(r))
    {
      RAB_LightInfo l = RAB_LoadLightInfo(RTXDI_GetDIReservoirLightIndex(r), false);
      RAB_LightSample ls = RAB_SamplePolymorphicLight(l, s, RTXDI_GetDIReservoirSampleUV(r));
      kind = ls.kind;
      RTXDI_VisibilityReuseParameters again;
      again.maxAge = rx_more.w;
      again.maxDistance = 16.0;
      float3 seen = float3(0.0, 0.0, 0.0);
      if (!(RxPart(4u) && RTXDI_GetDIReservoirVisibility(r, again, seen)))
      {
        if (ls.kind == 1u)
        {
          rx_shade_search = true; // (the lamp's shadow point with the lantern search)
          ls = RAB_SamplePolymorphicLight(l, s, RTXDI_GetDIReservoirSampleUV(r));
        }
        seen = RxVisible(s, ls) ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
        RTXDI_StoreVisibilityInDIReservoir(r, seen, true);
        RTXDI_StoreDIReservoir(r, rx_res_params, uint2(px), rx_buf.shadingInputBufferIndex);
      }
      c = ls.c * seen * RTXDI_GetDIReservoirInvPdf(r);
    }
  }
#else
  rx_shade_search = true;
  if (s.valid)
  {
    RTXDI_DIReservoir r = RTXDI_LoadDIReservoir(rx_res_params, uint2(px), rx_buf.shadingInputBufferIndex);
    hist = uint(clamp(r.M, 0.0, 65535.0));
    if (RTXDI_IsValidDIReservoir(r))
    {
      RAB_LightInfo l = RAB_LoadLightInfo(RTXDI_GetDIReservoirLightIndex(r), false);
      RAB_LightSample ls = RAB_SamplePolymorphicLight(l, s, RTXDI_GetDIReservoirSampleUV(r));
      kind = ls.kind;
      if (RxVisible(s, ls))
      {
        c = ls.c * RTXDI_GetDIReservoirInvPdf(r);
      }
      else
      {
        RTXDI_StoreVisibilityInDIReservoir(r, 0.0, true);
        RTXDI_StoreDIReservoir(r, rx_res_params, uint2(px), rx_buf.shadingInputBufferIndex);
      }
    }
  }
#endif
  // (Tue 8 Dec, TRACK B: part 2048) RTXDI's rule for its reservoirs (a weight that is not a finite number is discarded
  // when a reservoir is loaded), kept here for the answer too: a light that is not a finite number is not written (0),
  // and its pick is dropped from the reservoir, so it is not the next frame's temporal input
#ifdef PDZ_RX2
  if (RxPart(2048u) && (any(isnan(c)) || any(isinf(c))))
  {
    c = float3(0.0, 0.0, 0.0);
    RTXDI_StoreDIReservoir(RTXDI_EmptyDIReservoir(), rx_res_params, uint2(px), rx_buf.shadingInputBufferIndex);
  }
#endif
  rx_light.Store4((uint(px.y) * uint(size.x) + uint(px.x)) * 16u, uint4(asuint(c), (s.valid ? 1u : 0u) | (kind << 8) | (hist << 16)));
  return float4(c, 1.0);
}
