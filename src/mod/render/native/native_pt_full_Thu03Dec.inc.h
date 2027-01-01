// Native renderer: full path tracing (Thu 3 Dec), the HLSL of its passes. Included once by native_fx_rt_Tue01Dec.cpp
// (inside its anonymous namespace), after the path-tracing experiment's common text (kPtCommon). OFF by default
// (pdz_pt_full_Thu03Dec); nothing here is compiled until that switch is on.
//
// What the passes do (all our own code, written from the published techniques; nothing copied, with TWO exceptions:
//  1. the NEE cache's section of kPfCommon and kPfNeeUpdate are adapted from RTX Remix, MIT, notice there;
//  2. the function GEnvBrdf2 is the EnvBRDFApprox2 that NVIDIA's DLSS Ray Reconstruction programming guide gives every
//     integration to use (NVIDIA Streamline, docs/ProgrammingGuideDLSS_RR.md; the formula is from Ray Tracing Gems,
//     chapter 32), with only its name and the form of its numbers changed. Streamline and its documentation are under
//     the MIT licence: Copyright (c) 2023 NVIDIA CORPORATION. All rights reserved. The licence text, with its
//     permission notice, is licenses/nvidia-streamline/LICENSE.txt.
// The rest of what the passes do):
//  - kPfTrace: for every pixel of Rare's G-buffer, Rare's whole diffuse light traced: the sun through a soft shadow
//    ray, Rare's local lights through a light grid (the lights whose reach covers the point) with resampled importance
//    sampling (a weighted reservoir: one or two lights picked by their unshadowed contribution, a shadow ray to a
//    point on the lamp), the sky through rays that leave the scene, and the light coming back over several bounces
//    (Rare's albedo at every hit, emissive surfaces included).
//  - kPfTemporal: the history reprojected through the scene's last-frame vertices (camera and characters alike).
//  - kPfAtrous: an edge-stopping a-trous wavelet filter guided by depth, normal and the local variance of the light.
//  - kPfReflect: glossy reflections by Rare's G-buffer exponent (the ray spread by the surface's roughness), the hit lit
//    by the same lights; kPfReflectTemporal / the a-trous pass filter it; kPfComposite adds it to the picture.
#pragma once

// The shared text of the full path-tracing passes.
// Constants (the common cbuffer): prm.x pass flag, prm.y step / most frames, prm.z the frame counter, prm.w the lights;
// rimc: x the view (0 all, 1 direct only, 2 indirect only), y bounces, z 1 = the sky by Rare's painted sky mask,
// w -1 = close surfaces are traced;
// sgi: x a lamp's radius (cm), y the fixture round a lamp (cm), z the sun's angular radius, w the emissive scale;
// sgi2: x light samples at the first surface (1 or 2), y the sky's scale, w the
// firefly limit; pad[0].x: the indirect light's strength.
const char kPfCommon[] = R"HLSL(
// (Fri 18 Dec, the tester 14:48: a shorter first start) the testing views (8 and up) and the cost bits: left out of the programs players get
// (the driver had to make them all), in with pdz_pt_test_views_Fri18Dec
#ifndef PF_TEST
#define PF_TEST false
#endif
// (Thu 31 Dec, the fast first start: pdz_pt_start_unrolled_Thu31Dec) THE LOOPS THAT ASK "IS THIS PIXEL THE GUN" ARE REAL LOOPS. The
// pass that hands Ray Reconstruction its picture asks PfGunPixel in loops of 4, 9 and 25 turns; unrolled, every turn was a copy of
// its rays for the graphics driver to build (629 ray places in that one program, 174 as loops; 426 s -> under a minute). The
// same turns in the same order with the same numbers. [unroll] again with the switch, to compare the frame time
#ifndef PF_GUN_LOOP
#define PF_GUN_LOOP [loop]
#endif
// (Fri 4 Dec) Close surfaces. Rare draws the first-person gun and arms into the same depth buffer with a projection of
// their own (the level's depth runs 1 -> 0, the gun's 0 -> 1), so read as the level's depth a gun pixel looks like a
// surface a few centimetres to 70 cm away: the first build traced nothing nearer than 70 cm, and a wall or a crate
// right in front of the eye fell back to Rare's light. Now the trace asks the scene: a pixel nearer than 70 cm is a
// surface of the world when a ray from the eye finds the traced scene's own geometry at that depth (the gun is not in
// the traced scene). The trace's answer travels in its alpha (the view z, 0 = no surface); the later passes go by it.
// rimc.w < -0.5: on. PF_NEAR: the nearest z a later pass takes as a surface.
#define PF_NEAR (rimc.w < -0.5 ? -1.0 : -70.0)
ByteAddressBuffer lgrid : register(t15); // 48 bytes (origin xyz, cells x, 1 / cell size xyz, cells y, cells z), then first / count a cell
ByteAddressBuffer lidx : register(t16);  // the cells' light indices
Texture3D<float4> cookie_tex[32] : register(t0, space2); // Rare's projected light textures
// (Fri 11 Dec, features: caustics with frame generation, pdz_pt_pattern_lerp_Fri11Dec) Rare's stacked patterns (a layer per
// step of a moving picture: the sun's sea light, the lamps' ripples) read as Rare's own programs read them: the two layers
// around z lerped (native_hlslfix.h pdzTfetch3DS). The table's copy holds 8 slices of each layer where Rare's fetch asks
// for no filter between layers, so one sample STEPPED from layer to layer: five jumps a second on Datacore's walls, each
// followed by the history settling, where Rare's picture moves evenly every frame. ck: the table index + 1, + 64 x the
// pattern's layers (0: read as before)
uint PfCkIndex(float ck)
{
  return (uint(ck + 0.5) & 63u) - 1u;
}
float4 PfPattern(float ck, float3 q)
{
  Texture3D<float4> tx = cookie_tex[NonUniformResourceIndex(PfCkIndex(ck))];
  float n = float(uint(ck + 0.5) >> 6);
  if (n < 1.5)
  {
    return tx.SampleLevel(s_wrap, q, 0.0);
  }
  float z = q.z * n - 0.5, l = floor(z), f = z - l;
  float4 a = tx.SampleLevel(s_wrap, float3(q.xy, (l + 0.5) / n), 0.0);
  float4 b = tx.SampleLevel(s_wrap, float3(q.xy, (l + 1.5) / n), 0.0);
  return lerp(a, b, f);
}
float PfLum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
// (Sun 6 Dec) Rare's glowing pieces as lights (pdz_pt_glow_lights_Sun06Dec, the trace pass only): a count, then per piece its
// geometry, triangles, the running share of the weight, its brightness (geometry order)
ByteAddressBuffer glows : register(t23);
static bool pf_glow_lights = false; // set by the trace pass: its first bounce leaves the listed pieces' glow to the glow pick
// (Mon 7 Dec, part 6, testing: pdz_pt_noise_measure_Mon07Dec) one source of the light alone, set by the trace pass from ppx.w:
// 0 all (always, but in the measurement's own passes), 1 lamps, 2 glowing surfaces, 3 sun / moon, 4 bounced light
static int pf_only = 0;
// (Tue 8 Dec, TRACK B, testing: pdz_pt_noise_part_Tue08Dec) one part of that source alone (ppx.w / 16; 0 = the whole source):
// bounced light: 1 the sky, 2 the cache's answer, 3 the sun at the bounce's surface, 4 the lamps there; glowing surfaces: 6 a
// glow card the bounce ray meets, 7 a glowing surface it meets, 8 the glow picks at the surface seen, 9 the NEE cache's pick,
// 10 the glow objects' light at the bounce's surface
static int pf_part = 0;
bool PfPart(int part) { return pf_part == 0 || pf_part == part; }
bool PfGlowListed(uint gi)
{
  uint n = glows.Load(0), lo = 0, hi = n;
  [loop] while (lo < hi)
  {
    uint mid = (lo + hi) >> 1;
    uint g = glows.Load(16 + mid * 16);
    if (g == gi)
    {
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
  return false;
}
// a triangle's corners in this frame's view (as PtSurface)
void PfTriangleAt(uint gi, uint prim, out float3 A, out float3 B, out float3 C)
{
  uint gf = geo.Load(gi * 4);
  if (gf & 0x80000000u)
  {
    uint v0 = (gf & 0x7FFFFFFFu) + prim * 3;
    float3 wa = asfloat(svtx.Load3(v0 * 20)), wb = asfloat(svtx.Load3(v0 * 20 + 20)), wc = asfloat(svtx.Load3(v0 * 20 + 40));
    A = float3(dot(w2v[0].xyz, wa) + w2v[0].w, dot(w2v[1].xyz, wa) + w2v[1].w, dot(w2v[2].xyz, wa) + w2v[2].w);
    B = float3(dot(w2v[0].xyz, wb) + w2v[0].w, dot(w2v[1].xyz, wb) + w2v[1].w, dot(w2v[2].xyz, wb) + w2v[2].w);
    C = float3(dot(w2v[0].xyz, wc) + w2v[0].w, dot(w2v[1].xyz, wc) + w2v[1].w, dot(w2v[2].xyz, wc) + w2v[2].w);
  }
  else
  {
    uint v0 = gf + prim * 3;
    A = DynPos(asfloat(vtx.Load3(v0 * 12)));
    B = DynPos(asfloat(vtx.Load3(v0 * 12 + 12)));
    C = DynPos(asfloat(vtx.Load3(v0 * 12 + 24)));
  }
}
// (part 5) how soft the piece's painted reflection picture is (radians; kPfSoft's picture in t_d)
float PfSoftOf(uint geometry)
{
  uint place = geometry != 0xFFFFFFFFu ? mats.Load(geometry * 96 + 68) >> 16 : 0u;
  return place != 0u ? t_d.Load(int3(place - 1u, 0, 0)).x : 0.0;
}
// (Sat 12 Dec, pdz_pt_coat_gloss_Sat12Dec) the same picture READ COMPLETELY (the table's second row; kPfSoft): a picture with no
// detail is no image (4 radians), a small one is measured too, and none is sharper than its own texels
float PfSoftWhole(uint geometry)
{
  uint place = geometry != 0xFFFFFFFFu ? mats.Load(geometry * 96 + 68) >> 16 : 0u;
  return place != 0u ? t_d.Load(int3(place - 1u, 1, 0)).x : 0.0;
}
// (Sun 13 Dec overnight, Fix 7: pdz_pt_soft_whole_Sun13Dec, rf2.w value 65536) the softness a surface outside the coat rule
// reflects with: a painted picture with no image (one colour or too small to read: the whole reading's 2 radians and up; Rare shows
// only a sheen, the Nightclub's frosted panes) is the softest, as the coat rule reads it; any other picture as before
float PfSoftUsed(uint geometry)
{
  float s0 = PfSoftOf(geometry);
  if ((uint(rf2.w + 0.5) & 65536u) != 0u)
  {
    float sw = PfSoftWhole(geometry);
    s0 = sw >= 2.0 ? sw : s0;
  }
  return s0;
}
// (Wed 16 Dec, part C, pdz_pt_hair_shadow_Wed16Dec: wed.w bit 2) A character's hair on her own face, neck and chest. The rule that a
// cut-out piece nearer than 30 cm does not shadow (a leaf does not black out its own leaves) also took the hair's shadow off
// the skin under it. pf_hair_o: where the shadow rays of the surface the eye sees start (set by the trace's main), pf_hair_p: that
// surface's point. pf_hair_src: -1 not asked, 1 that surface is itself such a piece (hair on hair keeps the 30 cm rule), 0 not
static float3 pf_hair_o = float3(0.0, 0.0, 1e9);
static float3 pf_hair_p = float3(0.0, 0.0, 1e9);
static int pf_hair_src = -1;
void PfHairArm(float3 o)
{
  float3 d = o - pf_hair_o;
  pt_hair_near = false;
  pt_hair_on = (wed.w & 2u) != 0u && dot(d, d) < 1.0;
}
bool PfHairBlocks()
{
  if (!pt_hair_near)
  {
    return false;
  }
  [branch] if (pf_hair_src < 0)
  {
    // asked once a pixel, only where hair stood near a ray: which piece the eye sees there
    float lv = max(length(pf_hair_p), 1e-3), span = max(0.03 * lv, 3.0);
    RayDesc r;
    r.Origin = float3(0.0, 0.0, 0.0);
    r.Direction = pf_hair_p / lv;
    r.TMin = max(lv - span, 0.0);
    r.TMax = lv + span;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, r);
    while (q.Proceed())
    {
      if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q.CandidateTriangleFrontFace()))
      {
        uint gi = q.CandidateInstanceID() + q.CandidateGeometryIndex();
        if ((mats.Load(gi * 96 + 4) & 2560u) == 0u && PtCandidate(gi, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
        {
          q.CommitNonOpaqueTriangleHit();
        }
      }
    }
    pf_hair_src = 0;
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      uint sg = q.CommittedInstanceID() + q.CommittedGeometryIndex();
      pf_hair_src = (mats.Load(sg * 96 + 4) & 34u) == 34u && PtPerson(sg) ? 1 : 0;
    }
  }
  return pf_hair_src == 0;
}
// (Fri 4 Dec, part 4) mask: 0xFF also meets the pieces Rare keeps for its shadow map only (the directional light's rays)
// (Sun 20 Dec, C4: pdz_pt_hand_self_Sun20Dec, fri.w 1024) the first-person hands' point seen: where the round surface faces the light
// and the flat triangle under it does not, the ray starts inside the finger: its own 3 cm do not count
static float3 pf_self_o = float3(1e9, 1e9, 1e9), pf_self_g = float3(0.0, 0.0, 0.0), pf_self_s = float3(0.0, 0.0, 0.0);
float PfSelfSkip(float3 o, float3 d)
{
  return all(abs(o - pf_self_o) < 1e-4) && dot(pf_self_g, d) < 0.05 && dot(pf_self_s, d) > 0.0 ? 3.0 : 0.0;
}
float PfVisMask(float3 o, float3 d, float tmax, uint mask)
{
  RayDesc r;
  r.Origin = o;
  r.Direction = d;
  r.TMin = min(PfSelfSkip(o, d), tmax);
  r.TMax = tmax;
  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  q.TraceRayInline(tlas, 0, mask, r);
  PfHairArm(o);
  PT_PROCEED_FAR(q, 30.0);
  return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT || PfHairBlocks() ? 0.0 : 1.0;
}
float PfVis(float3 o, float3 d, float tmax) { return PfVisMask(o, d, tmax, 0xFD); }
// (Thu 3 Dec, day) A shadow ray to a lamp lq cm away. Up to the lamp's fixture zone (sgi.y cm round it) any surface
// shadows it. Inside the zone the ray is followed surface by surface (at most four): one that glows there (Rare's glow
// map: the lantern's own shade, lit from inside) lets the light through, any other (the lantern's frame, a post, a
// character standing by the lamp) shadows it; the last sgi.x cm (the lamp's own size) are free.
float PfVisLamp(float3 o, float3 d, float lq, bool spot, float near_cm, float free_cm = 0.0)
{
  float zone = max(lq - near_cm, 0.0);
  if (zone > 0.0 && PfVis(o, d, zone) < 0.5)
  {
    return 0.0;
  }
  // (a spot light or a patterned light keeps the first build's rule: Rare's spot lamps sit inside closed housings
  // (the club's patterned spotlights), whose shell is no lantern frame: followed into the zone they went dark)
  if (pad[0].w < 0.5 || spot)
  {
    return 1.0; // (the first build's rule: nothing in the zone shadows)
  }
  float t0 = zone, t1 = lq - (free_cm < 0.0 ? -free_cm : max(near_cm < sgi.y ? 2.0 : max(sgi.x, 4.0), free_cm)); // (Wed 9 Dec: a candle's own)
  [loop] for (int i = 0; i < 4 && t0 < t1; ++i)
  {
    RayDesc r;
    r.Origin = o;
    r.Direction = d;
    r.TMin = t0;
    r.TMax = t1;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, r);
    PT_PROCEED_FAR(q, 30.0);
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return 1.0;
    }
    PtHit h = PtSurface(o, d, q.CommittedRayT(), q.CommittedInstanceID() + q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex(),
                        q.CommittedTriangleBarycentrics(), 0.01);
    // (Thu 10 Dec, pdz_pt_lamp_pass_listed_Thu10Dec: flag 0x04000000 on a piece that does not glow) a named piece of the
    // lantern (its base plate) lets the lamp's light through here, as a glowing shade does. Only where the ray meets it BELOW
    // the light (the lantern's floor and what is under it): its posts and roof still shadow light going level or upward
    bool named = !(h.flags & 16u) && (mats.Load((q.CommittedInstanceID() + q.CommittedGeometryIndex()) * 96 + 4) & 0x04000000u) != 0u &&
                 h.P.y < o.y + d.y * lq - 0.5;
    if (free_cm < 0.0 && PfTueBit(2048u) && !(h.flags & 16u))
    {
      // (Tue 15 Dec night, pdz_pt_lantern_body_Tue15Dec) every lantern alike, no named pieces: the lantern's floor, foot and skirt (what lies
      // flat BELOW the flame, up and down by the world, not by the picture) let the light down, as Rare's own lamp has it; its
      // upright posts and its roof cast their shadow
      float3 upw = normalize(float3(w2v[0].y, w2v[1].y, w2v[2].y));
      // (the bridge lanterns' named piece keeps its own rule: the deck pools the tester wants, "THE EFFECT I WANT")
      named = named || (dot(upw, h.P - (o + d * lq)) < -0.5 && abs(dot(h.Ng, upw)) > 0.35);
    }
    if (!named && (!(h.flags & 16u) || PfLum(h.emissive) < 0.04))
    {
      return 0.0;
    }
    t0 = q.CommittedRayT() + 0.5;
  }
  return 1.0;
}
// (Thu 31 Dec 2026, pdz_pt_gun_over_wall_Thu31Dec: fri.w bit 23) THE GUN IS OVER THE WALL. Rare draws the first-person gun into a depth
// range of its own, and PfNearWorld reads a gun pixel's depth as the level's: where that depth happened to equal a wall's distance
// (2 cm + 5 %), the gun's pixels were taken for the wall: a band across the gun drawn as the wall, close to a wall (the owner's
// marks 72 and 73). Rare always draws the gun over the level, so when PfNearWorld is about to say "world", the gun's own camera ray
// for the same point is asked (as PfGun: the first-person pieces, flag 1024, along normalize(-P.xy / P.z * stc.w, -1)); where it
// meets one, the answer is "not world". Only after a "world" answer and only while the gun is traced (stc.w > 0). No static is
// changed (PfGun sets pt_first; this only asks). Off = as before, no ray
bool PfGunOverWall(float3 P)
{
  [branch] if ((fri.w & 0x00800000u) == 0u || stc.w <= 0.0)
  {
    return false;
  }
  RayDesc gr;
  gr.Origin = float3(0.0, 0.0, 0.0);
  gr.Direction = normalize(float3(-P.xy / P.z * stc.w, -1.0));
  gr.TMin = 0.5;
  gr.TMax = 300.0;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> gq;
  gq.TraceRayInline(tlas, 0, 0xFD, gr);
  while (gq.Proceed())
  {
    if (gq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && (mats.Load((gq.CandidateInstanceID() + gq.CandidateGeometryIndex()) * 96 + 4) & 1024u) != 0u)
    {
      gq.CommitNonOpaqueTriangleHit();
    }
  }
  return gq.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
bool PfNearWorld(float3 P)
{
  if (P.z < -70.0)
  {
    return true;
  }
  if (rimc.w > -0.5 || P.z > -1.0)
  {
    return false;
  }
  float len = length(P);
  RayDesc r;
  r.Origin = float3(0.0, 0.0, 0.0);
  r.Direction = P / len;
  r.TMin = 0.5;
  r.TMax = len * 1.05 + 3.0;
  // (Sun 13 Dec, pdz_pt_near_draws_Sun13Dec: rimc.w -2) the see-through pieces count by their texture, as for every other ray;
  // only the gun and hands (1024) and Jo's hidden body (2048), marked by their own draws when captured, and pieces Rare
  // draws into its shadow map alone, are left out
  // (Thu 17 Dec, pdz_pt_near_window_Thu17Dec: rimc.w -3) is there a surface AT that distance, whatever stands before it: in
  // multiplayer the player's own body (drawn for its shadow) surrounds the eye, and every wall and bot nearer than 70 cm was refused
  r.TMin = rimc.w < -2.5 ? max(0.5, len * 0.95 - 2.0) : r.TMin;
  if (rimc.w < -1.5)
  {
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q2;
    q2.TraceRayInline(tlas, 0, 0xFD, r);
    while (q2.Proceed())
    {
      if (q2.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q2.CandidateTriangleFrontFace()))
      {
        uint g2 = q2.CandidateInstanceID() + q2.CandidateGeometryIndex();
        uint f2 = mats.Load(g2 * 96 + 4);
        if ((f2 & 3072u) == 0u && f2 != 0x40000000u && PtCandidate(g2, q2.CandidatePrimitiveIndex(), q2.CandidateTriangleBarycentrics()))
        {
          q2.CommitNonOpaqueTriangleHit();
        }
      }
    }
    return q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT && abs(q2.CommittedRayT() - len) < 0.05 * len + 2.0 && !PfGunOverWall(P);
  }
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  q.Proceed();
  return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT && abs(q.CommittedRayT() - len) < 0.05 * len + 2.0 && !PfGunOverWall(P);
}
// (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec; nrw.x 1 = t_near is bound) THE NEAR ANSWER, ONCE A FRAME. PfNearWorld
// sends a ray from the eye for every pixel nearer than 70 cm, and each scene-size pass asked it again for the same pixel and
// the same point: the trace, the reflections, the exposure, Ray Reconstruction's guides and the gun test's own pass. Standing at a
// door or a lock, with the whole view nearer than 70 cm, that was the same 3 million rays five times a frame. Now one small pass
// before the trace (kPfRrOut, rimc.x -7) writes PfNearWorld(ViewPos(its own pixel)) for every scene pixel, and a pass whose
// pixels are those pixels reads it: the same uv, the same depth, the same point, so the same answer. A pass of another size, the
// inset's passes and a point taken from the FINAL depth (a forward-drawn surface before the G-buffer's) still send their own ray
Texture2D<float4> t_near : register(t27);
bool PfNearOwn(float4 pos, float3 P)
{
  return nrw.x > 0.5 ? t_near.Load(int3(pos.xy, 0)).r > 0.5 : PfNearWorld(P);
}
// (Sat 5 Dec) The first-person gun and hands: drawn by a camera of their own (stc.w: how much wider it sees; 0 = not traced).
// A ray along that camera's view finds the point of the gun this pixel shows.
struct PfGunHit
{
  float t;
  uint gi, prim;
  float2 bc;
};
bool PfGun(float2 uv, inout float3 P, out PfGunHit g)
{
  g.t = 0.0;
  g.gi = g.prim = 0u;
  g.bc = float2(0.0, 0.0);
  if (stc.w <= 0.0 || P.z < -75.0)
  {
    return false;
  }
  float2 ndc = UvToNdc(uv);
  RayDesc r;
  r.Origin = float3(0.0, 0.0, 0.0);
  r.Direction = normalize(float3(-ndc * c0.xy * stc.w, -1.0));
  r.TMin = 0.5;
  r.TMax = 300.0;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  while (q.Proceed())
  {
    if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q.CandidateTriangleFrontFace()) && (mats.Load((q.CandidateInstanceID() + q.CandidateGeometryIndex()) * 96 + 4) & 1024u) != 0u)
    {
      q.CommitNonOpaqueTriangleHit();
    }
  }
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return false;
  }
  g.t = q.CommittedRayT();
  g.gi = q.CommittedInstanceID() + q.CommittedGeometryIndex();
  g.prim = q.CommittedPrimitiveIndex();
  g.bc = q.CommittedTriangleBarycentrics();
  P = r.Direction * g.t;
  pt_first = true; // (from here on this pixel's rays see the gun, not the body that stands in its place)
  return true;
}
PtHit PfGunSurface(float3 P, PfGunHit g)
{
  return PtSurface(float3(0.0, 0.0, 0.0), normalize(P), g.t, g.gi, g.prim, g.bc, 2.0 * abs(c0.y) * stc.w * PxUv().y);
}
// Rare's stored direction there: of the two ways round it can mean, the one its triangle has
float3 PfGunNormal(float2 uv, float3 tri)
{
  float3 n = NormalAt(uv), m = float3(n.xy, -n.z);
  return dot(m, tri) > dot(n, tri) ? m : n;
}
// (Sun 6 Dec, GHOST: pdz_pt_rr_gun_out_Sun06Dec, rxo.w bit 32) the first-person gun and hands are kept out of Ray
// Reconstruction: it is given the world behind them (traced), and the gun is laid over its picture afterwards. With the gun in
// its picture, its history held the gun where it had just been (a reload, the sway): a see-through second gun
bool PfGunOutRule() { return (uint(rxo.w + 0.5) & 32u) != 0u; }
// a pixel of the gun or the hands (scene uv): nearer than 75 cm and not the world (the depth of a gun pixel, read as the
// level's, is a surface a few centimetres to 70 cm away; the trace tells a wall right at the eye from it)
bool PfGunPixel(float2 uv)
{
  if (OffView(uv))
  {
    return false;
  }
  float raw = max(t_fin.SampleLevel(s_pt, uv * scn.xy, 0.0), t_dep.SampleLevel(s_pt, uv * scn.xy, 0.0));
  if (raw <= 0.0)
  {
    return false;
  }
  float z = c0.w / (raw + c0.z);
  if (z < -75.0)
  {
    return false;
  }
  float3 P = float3(UvToNdc(uv) * c0.xy * z, z);
  return P.z > PF_NEAR || !PfNearWorld(P);
}
// (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) PfGunPixel for a pass's OWN scene pixel (uv = SceneUv(pos)): where the
// point comes from the G-buffer's depth (the final depth is not nearer, or not bound) it is ViewPos's point, whose answer t_near holds
bool PfGunPixelOwn(float2 uv, float4 pos)
{
  if (nrw.x < 0.5)
  {
    return PfGunPixel(uv);
  }
  if (OffView(uv))
  {
    return false;
  }
  float raw_f = t_fin.SampleLevel(s_pt, uv * scn.xy, 0.0), raw_d = t_dep.SampleLevel(s_pt, uv * scn.xy, 0.0);
  float raw = max(raw_f, raw_d);
  if (raw <= 0.0)
  {
    return false;
  }
  float z = c0.w / (raw + c0.z);
  if (z < -75.0)
  {
    return false;
  }
  float3 P = float3(UvToNdc(uv) * c0.xy * z, z);
  return P.z > PF_NEAR || !(raw_f <= raw_d ? PfNearOwn(pos, P) : PfNearWorld(P));
}
// (part 5) Where a pixel's own rays start: its point pulled towards the eye by two pixels' width. A point beside an edge can
// lie up to a pixel off, and so just behind the next wall, where it saw the light outside: bright lines along every corner.
// (Sat 5 Dec) with the check below (PfSeen) that is not needed, and it moved shadow edges by its own two pixels
float3 PfStart(float3 P, float3 N)
{
  if (fogc.w > 0.5)
  {
    // (Fri 18 Dec, item B, pdz_pt_start_depth_round_Fri18Dec: fri.y 1) patches of shadow flashed on far walls while the camera
    // turned: the shape of a wall's triangle, for one frame. The depth buffer's point is a rounded one. The game's clip z and w are
    // nearly equal far away, the host keeps 1 - z / w, and what is left of their difference (c0.w / z) is off by the last places of
    // a number near 1: an error along the eye's ray of z^2 / c0.w x 2^-24 per rounding (0.25 cm at 40 m, 6 cm at 200 m: it grows
    // with the SQUARE of the distance, the step off the surface below only with the distance), another one at every corner and
    // every turn of the camera. Where it lay behind the wall, the wall shadowed itself. The rays start in front by it: four
    // roundings (three sums of Rare's matrix row and the host's difference)
    // (Sat 26 Dec, the River rocks: pdz_pt_round_level_Sat26Dec) that step counts the distance from the eye only. With the search for
    // the traced surface switched off (pdz_pt_start_on_traced_Fri18Dec) it is all that stands between the start and the inside of
    // the wall, and it takes the level's whole rounding (PfRoundCm). With the search on, the search takes it and the point stays
    // where the depth has it: it is also the point that is lit, and the bound is 4 % of the distance at the end of the River
    [branch] if (PfRoundOn() && (fri.y & 9u) == 1u)
    {
      float len = max(length(P), 1.0);
      return P * (1.0 - min(PfRoundCm(len) / len, 0.25));
    }
    return (fri.y & 1u) != 0u ? P * (1.0 - min(4.0 * 5.9604645e-8 * abs(P.z / c0.w), 0.02)) : P;
  }
  float3 v = P / max(length(P), 1e-3);
  float foot = 2.0 * abs(c0.y) * PxUv().y * abs(P.z);
  return P - v * min(2.0 * foot / max(abs(dot(N, v)), 0.05), 0.2 * length(P));
}
// (Sat 5 Dec) ... and checked: the start o must lie on the side of everything that the eye sees. From a little nearer the eye than
// the pixel's point (in front of it, or it would not be in the picture) a short ray to o: whatever it meets on the way, o goes in
// front of. (In a groove narrower than the step off the surface, or beside a wall a little out of line, it lay behind the next
// wall and saw the sunlit outside: the glowing outlines in the Bridge.)
// How far off its surface a ray starts: the check catches a start that is behind it, so it can be close, and grooves, mouldings and
// things that touch keep their fine shadows (1 cm and 0.2 % of the distance blotted out anything flatter). Measured against an
// exact reference; a surface a ray met is known exactly.
float PfLift(float z) { return fogc.w > 0.5 ? 0.0005 * abs(z) + 0.25 : 0.002 * abs(z) + 1.0; }
float PfLiftHit(float z) { return fogc.w > 0.5 ? 0.0002 * abs(z) + 0.1 : 0.003 * abs(z) + 1.0; }
// (Mon 7 Dec, part 4, pdz_pt_fog_once_Mon07Dec: ppx.z) Rare's fog over a reflected picture. fw: Rare's fog over the whole way from
// the eye by the mirror; fs: the fog the mirror's own surface gets, which is laid over the reflection again where it goes in (the
// composite's (1 - fog), Rare's planar mirror program, the pane's share). Off: fogged over the whole way, so the stretch from the eye
// to the surface was fogged twice (a far reflection too dim and too much of the fog's colour: a milky veil). On: only the fog
// beyond the surface; with the surface's own it comes to Rare's fog over the whole way, once: (1 - fb)(1 - fs) = 1 - fw.
float3 PfFogWay(float3 L, float fw, float fs)
{
  float fb = ppx.z > 0.5 ? saturate(1.0 - (1.0 - fw) / max(1.0 - fs, 1e-3)) : fw;
  return lerp(L, fogc.rgb, fb);
}
float3 PfSeen(float3 P, float3 o)
{
  if (fogc.w < 0.5)
  {
    return o;
  }
  float len = max(length(P), 1.0);
  // (Sat 26 Dec, the River rocks: pdz_pt_round_level_Sat26Dec) the search below began 2 % + 4 cm before the depth's point and went
  // 0.5 cm + 0.5 % past it, on every level. Both ends take what the level needs where that is more (PfRoundCm: the same at the
  // Rooftops and the Bridge, six times as much at the end of the River)
  float round_cm = PfRoundOn() ? PfRoundCm(len) : 0.0;
  float back = min(max(0.02 * len, round_cm) + 4.0, 0.3 * len);
  // (Sat 26 Dec, the River rocks: pdz_pt_start_cutout_Sat26Dec, rnd.w 2) THE SEARCH PASSED CUT-OUT PIECES (leaves, a fence, a layer
  // laid on a wall as a cut-out): a pixel of such a piece got the surface behind it where that lay within the search's reach, and
  // its rays left from under the piece; within the reach or not changed with the depth's rounding, from one frame to the next.
  // The search stops at a cut-out piece where its texture is solid, by the shadow rays' own alpha test (PtCandidate), and goes on
  // where it is not. Not a character's (hair has its own rules), not a piece Rare blends by its alpha, not the gun or Jo's body
  bool cut = (uint(rnd.w + 0.5) & 2u) != 0u;
  // (Fri 18 Dec night, item C, pdz_pt_start_on_traced_Fri18Dec: fri.y 8) SHADOW EDGES THAT JUMPED FOR ONE FRAME on rock, near and far,
  // at the same camera angles in every run. The depth buffer's point is off by the rounding of Rare's clip z - w, a difference of two
  // numbers as large as the level's coordinates (17 000 cm at the Bridge, 73 000 at River's hovercraft): up to a centimetre on rock a
  // few metres away, another amount at every angle. A ray that leaves a grazing surface one centimetre higher or lower moves the
  // shadow's edge by half a metre. So the rays start from the traced surface itself: the same short ray as below, along the eye's own
  // ray and a little past the point; the start lies on it just before what it meets (nothing stands between there and the eye, and
  // no bump map's direction has a say). Nothing solid there (leaves): the check below, as before.
  [branch] if ((fri.y & 8u) != 0u)
  {
    float3 e = P / len;
    RayDesc s;
    s.Origin = e * (len - back);
    s.Direction = e;
    s.TMin = 0.0;
    s.TMax = back + 0.5 + max(0.005 * len, round_cm);
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> sq;
    sq.TraceRayInline(tlas, cut ? RAY_FLAG_NONE : RAY_FLAG_CULL_NON_OPAQUE, 0xFD, s);
    while (sq.Proceed())
    {
      if (sq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(sq.CandidateTriangleFrontFace()))
      {
        uint cgi = sq.CandidateInstanceID() + sq.CandidateGeometryIndex();
        uint cfl = mats.Load(cgi * 96 + 4);
        if ((cfl & 34u) == 34u && (cfl & 3968u) == 0u && (cfl & 4112u) != 4096u && cfl != 0x40000000u && !PtPerson(cgi) &&
            PtCandidate(cgi, sq.CandidatePrimitiveIndex(), sq.CandidateTriangleBarycentrics()))
        {
          sq.CommitNonOpaqueTriangleHit();
        }
      }
    }
    if (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      float ts = sq.CommittedRayT();
      return e * (len - back + max(ts - min(0.25 + 0.0005 * len, 0.5 * ts), 0.0));
    }
  }
  float3 Q = P * (1.0 - back / len), d = o - Q;
  float l = length(d);
  RayDesc r;
  r.Origin = Q;
  r.Direction = d / max(l, 1e-4);
  r.TMin = 0.0;
  r.TMax = l;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  q.Proceed();
  if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
  {
    float t = q.CommittedRayT();
    return Q + r.Direction * max(t - min(0.25 + 0.0005 * len, 0.5 * t), 0.0);
  }
  return o;
}
float3 PfOrtho(float3 n, float3 v)
{
  float3 t = normalize(abs(n.z) < 0.9 ? cross(n, float3(0.0, 0.0, 1.0)) : cross(n, float3(1.0, 0.0, 0.0)));
  return v.x * t + v.y * cross(n, t) + v.z * n;
}
float3 PfCosine(float3 n, inout uint seed)
{
  float u1 = PtRand(seed), u2 = PtRand(seed);
  float r = sqrt(u1), phi = 6.2831853 * u2;
  return PfOrtho(n, float3(r * cos(phi), r * sin(phi), sqrt(max(0.0, 1.0 - u1))));
}
// (Sat 5 Dec) Rare's colours and lights are screen values: twice the number is about 3.7 times the light. Light is gathered as
// light (PfDec) and handed back as a screen value (PfEnc): one lamp looks exactly as Rare has it, and light that has bounced
// keeps the strength it would have. dbg.x: the exponent (under 1 = off: added up as the screen values they are).
float3 PfDec(float3 c)
{
  return dbg.x > 1.0 ? pow(max(c, 0.0), dbg.x) : c;
}
float3 PfEnc(float3 c)
{
  return dbg.x > 1.0 ? pow(max(c, 0.0), 1.0 / dbg.x) : c;
}
// (Sun 6 Dec, B group 2) Rare's own gloss at a surface met by a ray (its record has it only with pdz_pt_hit_gloss_Sun06Dec on): its
// specular term's mirror share by the same rule as the surfaces seen directly (PfReflectMain): strength x Rare's Fresnel x the
// lobe's energy 8 / (e + 1), in the colour of its environment weight, faded in from Rare's reflect-start exponent. ca = 1 - n.v
// (Mon 7 Dec, pdz_pt_data_tables_Mon07Dec) a material the table makes physical: Schlick's Fresnel from its F0 (0.04 a
// dielectric, the table's colour a metal), rising to 1 at a grazing view; no lobe-energy loss, no painted environment term.
// ca = 1 - n.v; mask = Rare's specular map's strength (1 without one)
float3 PfPhysF(float3 f0, float ca, float mask)
{
  float c5 = ca * ca;
  c5 *= c5 * ca;
  return saturate(f0 + (1.0 - f0) * c5) * saturate(mask);
}
// (Tue 8 Dec, TRACK B, the character materials table) a ROUGH non-metal's mirror share (skin, cloth): Schlick's rise towards
// the silhouette ends at what a surface that rough can still mirror, 1 - roughness, not at 1 (the usual form for a rough
// surface lit by its surroundings: F0 + (max(1 - roughness, F0) - F0) (1 - n.v)^5). expo = Rare's gloss exponent there
float3 PfCharF(float3 f0, float ca, float mask, float expo)
{
  float c5 = ca * ca;
  c5 *= c5 * ca;
  float r = pow(2.0 / (max(expo, 0.0) + 2.0), 0.25);
  return saturate(f0 + (max(float3(1.0, 1.0, 1.0) * (1.0 - r), f0) - f0) * c5) * saturate(mask);
}
// (Mon 7 Dec, track A chunk 3, pdz_pt_glass_slots_Mon07Dec) COATED GLASS (bit 29 of the mask-map word; the CPU sets it only with the
// switch on): what Rare's program adds as its painted reflection, weight x painted picture x (1 + (1 - n.z)^2), with the picture's
// average colour in place of the picture (the traced ray brings the view itself). 0 for every other piece
float3 PfCoatF(uint gi, float3 env, float3 envm, float ca)
{
  uint cw = gi != 0xFFFFFFFFu ? mats.Load(gi * 96 + 60) : 0u;
  if (gi == 0xFFFFFFFFu || (cw & 0x20000000u) == 0u || (mats.Load(gi * 96 + 4) & 512u) != 0u)
  {
    return float3(0.0, 0.0, 0.0);
  }
  // (Wed 9 Dec, TRACK B: pdz_pt_char_coat_Wed09Dec 1, rf2.z bit 4) a character piece (bit 30): a clear lacquer coat, F0 0.04
  // (index 1.5) with Schlick's rise, wherever Rare's painted-reflection mask lies (its weight x mask, at most 1): colourless
  if ((cw & 0x40000000u) != 0u && (uint(rf2.z + 0.5) & 4u) != 0u)
  {
    float k5 = ca * ca;
    k5 = k5 * k5 * ca;
    return (saturate(max(env.r, max(env.g, env.b))) * (0.04 + 0.96 * k5)).xxx;
  }
  if (envm.x < 0.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  return min(max(env, 0.0) * max(envm, 0.0) * (1.0 + ca * ca), 1.0);
}
// (Thu 17 Dec, the tester: pdz_pt_nail_coat / pdz_pt_eye_coat / pdz_pt_lip_coat_Thu17Dec) THE BODY COATS. 1 nails (lacquer, index 1.5),
// 2 eyes (the cornea, 1.376), 3 lips (a film of water, 1.33); 0 = none. F0 = ((n - 1) / (n + 1))^2 of the LIGHT, Schlick's rise; a
// strength here multiplies screen values, so it is encoded like them (4 % of the light = 0.23, as the panes' own reflectance)
// (testing, view 36) a head's small part outside the eyes' quarter: magenta top left, yellow top right, cyan bottom right
float3 PfPartQuarter(float2 t) { t = frac(t); return t.y < 0.5 ? (t.x < 0.5 ? float3(0.8, 0.0, 0.8) : float3(0.8, 0.8, 0.0)) : float3(0.0, 0.8, 0.8); }
uint PfBodyKind(uint gi) { return gi == 0xFFFFFFFFu || (mats.Load(gi * 96 + 4) & 512u) != 0u ? 0u : (mats.Load(gi * 96 + 80) >> 22) & 3u; }
// (Fri 18 Dec, item H, pdz_pt_char_under_hair_Fri18Dec: fri.x 128) WHAT A CHARACTER WEARS IN FRONT COVERS ITS REFLECTION. Rare blends
// the hair over the face and the suit after both are lit; our reflection (the suit's, the eyes', the lips') is added to the finished
// picture, so it showed through her fringe. The share of the light from P that gets past the blended pieces (hair) between it and the
// eye: 1 - alpha of each, as Rare blends them
float PfPastHair(float3 P, uint own)
{
  float l = max(length(P), 1e-3), past = 1.0;
  RayDesc r;
  r.Origin = float3(0.0, 0.0, 0.0);
  r.Direction = P / l;
  r.TMin = (fri.w & 2u) != 0u ? 1.0 : max(l - 60.0, 0.0); // (Sat 19 Dec night: leaves stand further off than hair)
  r.TMax = max(l - 0.1 - 0.0002 * l, r.TMin);
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  while (q.Proceed())
  {
    uint gi = q.CandidateInstanceID() + q.CandidateGeometryIndex();
    uint2 m0 = mats.Load2(gi * 96);
    // (Fri 18 Dec night, item E1: pdz_pt_own_hair_Fri18Dec, fri.y 16) flag 2048 marks the PLAYER's own cut-outs: Jo's hair in
    // third person (cover) was passed over, so her eyes' coat showed through it
    if (gi == own || (m0.y & 34u) != 34u || (m0.y & ((fri.y & 16u) != 0u ? 896u : 2944u)) != 0u || (!PtPerson(gi) && (fri.w & 2u) == 0u))
    {
      continue;
    }
    // (Sat 19 Dec night) a person's hair covers within 60 cm, as before: further off it is Jo's own, round the first-person eye
    if ((PtPerson(gi) || (m0.y & 2048u) != 0u) && q.CandidateTriangleRayT() < l - 60.0)
    {
      continue;
    }
    uint gf = geo.Load(gi * 4), v0 = (gf & 0x7FFFFFFFu) + q.CandidatePrimitiveIndex() * 3;
    bool st = (gf & 0x80000000u) != 0u;
    float2 ua = asfloat(st ? svtx.Load2(v0 * 20 + 12) : so.Load2(v0 * 32 + 16)), ub = asfloat(st ? svtx.Load2(v0 * 20 + 32) : so.Load2(v0 * 32 + 48)),
           uc = asfloat(st ? svtx.Load2(v0 * 20 + 52) : so.Load2(v0 * 32 + 80)), bc = q.CandidateTriangleBarycentrics();
    past *= 1.0 - saturate(albedo_tex[NonUniformResourceIndex(m0.x)].SampleLevel(s_wrap, ua + bc.x * (ub - ua) + bc.y * (uc - ua), 0.0).a);
  }
  return past;
}
// gloss: Rare's own exponent at this pixel, as his surface pass wrote it (the nails: skin 2 to 8, nails 24 to 66)
float PfBodyCoat(uint kind, uint gi, float2 tuv, float ca, float gloss)
{
  float mask = kind == 1u ? saturate((gloss - 8.0) / 16.0) : 0.0;
  if (kind == 2u)
  {
    float2 q = frac(tuv); // (the eye's quarter of the heads' small-parts texture)
    mask = q.x < 0.5 && q.y > 0.5 ? 1.0 : 0.0;
    // (Sat 19 Dec night, the tester: "she looks like she is crying": pdz_pt_eye_cornea_Sat19Dec, fri.w 4) the cornea alone: the iris in
    // Rare's picture (the same disc in every head's texture: middle 0.25, 0.7475, radius 0.1225), fading out inside its own rim. The rest
    // of the eyeball's mesh runs under the lids, and its steep edge shone as a line of tears
    if ((fri.w & 4u) != 0u)
    {
      mask *= 1.0 - smoothstep(0.75, 1.0, length(q - float2(0.25, 0.7475)) / 0.1225);
    }
  }
  else if (kind == 3u)
  {
    uint st = mats.Load(gi * 96 + 44) & 0xFFFFu; // (the lips: the highlight map's alpha, less the compressed texture's own dirt, 0 to 3 %)
    mask = st != 0u ? albedo_tex[NonUniformResourceIndex(st - 1u)].SampleLevel(s_wrap, tuv, 0.0).a : 0.0;
    mask = mask > 0.1 ? mask : 0.0;
  }
  float f0 = kind == 1u ? 0.04 : kind == 2u ? 0.02504 : 0.02006, k5 = ca * ca;
  k5 = k5 * k5 * ca;
  f0 = (PF_TEST && int(rimc.x + 0.5) == 37) ? 1.0 : f0; // (testing, view 37: the same places as perfect mirrors, to measure the coat against)
  return PfEnc((mask * (f0 + (1.0 - f0) * k5)).xxx).x;
}
float3 PfHitSpecF(PtHit h, float ca)
{
  if (h.expo < 0.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  if (h.phys != 0u)
  {
    return PfPhysF(saturate(h.f0), ca, h.spec) * smoothstep(0.5, 1.5, h.expo / max(h.efrom, 1e-3));
  }
  float fr = ca * ca;
  fr *= fr;
  float3 f0 = saturate(h.f0);
  float3 Fs = min(max(h.spec, 0.0) * (f0 + (1.0 - f0) * fr), float3(1.0, 1.0, 1.0)) * min(1.0, 8.0 / (h.expo + 1.0));
  float em0 = max(h.env.r, max(h.env.g, h.env.b));
  Fs *= em0 > 0.02 ? h.env / em0 : float3(1.0, 1.0, 1.0);
  return Fs * smoothstep(0.5, 1.5, h.expo / max(h.efrom, 1e-3));
}
// a direction in Rare's highlight lobe of exponent e ((n . h)^e: about cos^e round the mirror direction r), above the surface n
float3 PfLobeDir(float3 r, float3 n, float e, inout uint seed)
{
  float u = PtRand(seed), a = 6.2831853 * PtRand(seed);
  float ct = pow(max(u, 1e-6), 1.0 / (e + 1.0)), st = sqrt(saturate(1.0 - ct * ct));
  float3 d = normalize(PfOrtho(r, float3(st * cos(a), st * sin(a), ct)));
  return dot(d, n) > 0.0 ? d : r;
}
// (Sat 12 Dec, the tester 13:08: pdz_pt_coat_gloss_Sat12Dec, rf2.z value 262144) THE CLEAR COAT IS AS SHARP AS RARE'S OWN REFLECTION THERE.
// The coat (pdz_pt_coat_paint_Fri11Dec) put a perfect mirror wherever Rare painted a reflection, at Rare's weight: but Rare's weight
// was set for the picture Rare painted for that material, and a perfect mirror over Rare's bump maps reads as wet chrome (the
// Subway containers; with Rare's own picture bound they are matte with an even sheen). Rare states how sharp a reflection is twice:
//   1. its highlight's exponent n (the surface pass's gloss map x the material's power, in the normal buffer), read as on Sat 5 Dec
//      (part 4, the trains and rippled panels): the mean over a patch the size of a hand, shortened by the patch's bumps (n' = n m /
//      (m + n (1 - m)), m the length of the mean normal). The lobe is the tracer's own for Rare's highlight, cos^(4 n) round the
//      mirror direction (a highlight (n . h)^n; as wide as a GGX surface of alpha = sqrt(2 / (n + 2)), the usual conversion). A true
//      mirror from Rare's exponent `mirror_from` up (the tracer's limit). A material with NO highlight (Rare's strength 0) says
//      nothing here.
//   2. the reflection picture Rare painted for the material (fetched with the plain hardware fetch in all 183 programs: no bias, no
//      blur pass, so its softness is what is painted into it): PfSoftWhole, an angle; a picture with no detail at all is no image.
// The two widths add as variances (radians^2 per axis; a cos^m lobe's is 1 / m). One rule for every level and piece; the coat's
// amount is not touched. Out: the lobe's variance; under 1.6e-5 (0.004 rad, the picture softness's own limit) a mirror.
static float pf_coat_vg = -1.0; // (Sun 13 Dec overnight, Fix 2) the patch's mixed gloss width, set by the reflection pass (< 0 = none)
static bool pf_rare_lobe = false; // (Mon 14 Dec night) Rare's rule asks for the lobe (the second reading, whatever rf2.z says)
float PfCoatVar(uint gi, float expo_n, float sp, float mirror_from, float own_n)
{
  // (Sun 13 Dec, pdz_pt_coat_mirror_Sun13Dec: rf2.z 2097152, 4194304 the pixel's own exponent too) where Rare's gloss says a true
  // mirror, the painted picture's softness does not blur it (a lens: Rare's tiny picture there has no detail)
  uint pwm = uint(rf2.z + 0.5);
  if ((pwm & 8388608u) != 0u || pf_rare_lobe)
  {
    // (Sun 13 Dec overnight, Fix 2: pdz_pt_coat_gloss2_Sun13Dec, rf2.z 8388608) the same two statements without a hard step. Rare's
    // gloss fades into a mirror over its upper half (half the mirror exponent to the mirror exponent): before, the lobe switched
    // from 1 / (4 n + 1) to nothing at the mirror exponent, so tiles whose gloss sat either side of it showed sharp and soft
    // squares (the Lab's tile wall, larger as you come closer). A painted picture with no detail (4 radians: "no image", the
    // security camera lenses' tiny pictures) says nothing about sharpness, so Rare's gloss alone decides there; a picture with
    // detail adds its softness as before (the Subway containers, the Outpost crate)
    float tg = sp > 0.0 ? smoothstep(0.5 * mirror_from, mirror_from, max(expo_n, (pwm & 4194304u) != 0u ? own_n : 0.0)) : 1.0;
    float vg = sp > 0.0 ? (pf_coat_vg >= 0.0 ? pf_coat_vg : (1.0 - tg) / (4.0 * max(expo_n, 0.0) + 1.0)) : 0.0;
    float sf2 = PfSoftWhole(gi);
    return vg + (sf2 >= 2.0 ? 0.0 : sf2 * sf2);
  }
  if ((pwm & 2097152u) != 0u && sp > 0.0 && (expo_n >= mirror_from || ((pwm & 4194304u) != 0u && own_n >= mirror_from)))
  {
    return 0.0;
  }
  float v = sp > 0.0 && expo_n < mirror_from ? 1.0 / (4.0 * max(expo_n, 0.0) + 1.0) : 0.0;
  if ((uint(rf2.z + 0.5) & 524288u) == 0u) // (testing 1: Rare's gloss alone)
  {
    float sf = PfSoftWhole(gi);
    v += sf * sf;
  }
  return v;
}
// (Mon 14 Dec night, RARE FIRST: rf2.w) ONE RULE FOR RARE'S PAINTED REFLECTION, from Rare's own data, with no table and no layer:
//   131072  pdz_pt_rare_weight_Mon14Dec: the traced reflection takes the painted picture's place at RARE'S OWN WEIGHT (weight x
//           mask x Rare's rise 1 + (1 - n.z)^2, exactly what Rare's material programs add of their picture), and is ADDED to the
//           lit paint as Rare adds its picture (the paint keeps its light). Before, that weight was also multiplied by the
//           highlight's strength (about 0.3 x the specular colour): a rule of ours that made every painted reflection weak.
//   262144  pdz_pt_rare_tint_Mon14Dec: that reflection has the colour of Rare's highlight (its specular colour, map and Fresnel:
//           the gold domes' 1.00 0.75 0.40 mirrors in gold, a grey or white specular colour mirrors white), as a metal's does.
//   bits 19-20  pdz_pt_rare_lobe_Mon14Dec: how sharp. 0 = as sharp as the painted picture (as before); 1 = Rare's two statements
//           together, its gloss exponent over a patch and the painted picture's softness (PfCoatVar's second reading: a picture
//           with no image says nothing, a surface with no highlight says nothing).
//   2097152 pdz_pt_rare_hits_Mon14Dec: the same weight and colour on surfaces met by rays (reflections of reflections, the bounce).
bool PfRareW() { return (uint(rf2.w + 0.5) & 131072u) != 0u; }
bool PfRareFull() { return (uint(rf2.w + 0.5) & 262144u) != 0u; } // (pdz_pt_rare_gilded_full_Mon14Dec: a tweak beyond Rare's data, OFF)
uint PfRareLobe() { return 0u; } // (retired: bits 19-20 are pdz_pt_refl_rays_Mon14Dec now)
float PfRayThin() { uint t = (uint(rf2.w + 0.5) >> 19) & 3u; return t == 0u ? 1.0 : t == 1u ? 0.75 : t == 2u ? 0.6 : 0.5; }
bool PfRareHits() { return (uint(rf2.w + 0.5) & 2097152u) != 0u; }
bool PfLobeShare() { return (uint(rf2.w + 0.5) & 4194304u) != 0u; }   // (pdz_pt_lobe_share_Mon14Dec: speed only)
bool PfRareNoChars() { return (uint(rf2.w + 0.5) & 8388608u) != 0u; } // (pdz_pt_rare_chars_Mon14Dec false)
// (Mon 14 Dec night, the GILDED type) how coloured Rare's highlight colour is at this pixel (0 = grey or white, towards 1 = a pure
// colour): Rare gives a tinted highlight to gold and coloured metal only. The more coloured, the more of Rare's own painted
// weight the traced reflection takes (PfRareEnv); a grey highlight (paint, steel crates, stone, panes) keeps the rule as before
float PfRareSat(float3 col)
{
  float hi = max(col.r, max(col.g, col.b)), lo = min(col.r, min(col.g, col.b));
  float s = hi > 1e-4 ? saturate((hi - lo) / hi) : 0.0;
  return PfRareFull() ? saturate(2.0 * s) : s;
}
// (Tue 15 Dec day, item 1: pdz_pt_gilded_material_Tue15Dec, tue.x bit 1) the colour that decides the gilded type and gives the
// reflection its hue, ONE PER MATERIAL: Rare's specular colour constant x the AVERAGE colour of Rare's specular map (its
// smallest mip level). Per texel (px, after the map) a greenish texel of a grey container's map counted as gilded and its
// reflection was scaled up to a full-strength green: the Outpost container's bright green flecks (mark 381).
// (The constant alone would not do: the Outpost's gold dome has a white constant, its gold is all in its map; first try, b1.)
// A material with no specular map keeps px (constant x nothing: the same for every pixel already); a piece with a row of a
// material table (characters, table metals: their colour is not constant x map) keeps px too
float3 PfRareMatCol(uint gi, float3 px)
{
  if (gi == 0xFFFFFFFFu)
  {
    return px;
  }
  uint st = mats.Load(gi * 96 + 44) & 0xFFFFu;
  if (st == 0u || st > 1024u || ((mats.Load(gi * 96 + 92) >> 13) & 3u) != 0u)
  {
    return px;
  }
  return saturate(asfloat(mats.Load3(gi * 96 + 32))) * albedo_tex[NonUniformResourceIndex(st - 1u)].SampleLevel(s_wrap, float2(0.5, 0.5), 16.0).rgb;
}
// (Tue 15 Dec night, 3.6: the rule cost 0.7 to 3.1 ms on Trinity 2) the material looked up ONCE a pixel, and only where Rare gave it a
// painted reflection (no picture: both sides of the rule are nothing); for the rays' hits only with pdz_pt_rare_hits on (before,
// every hit looked it up for a weight of nought). sat: how far the gilded type; returns the colour the reflection takes
float PfRareSatAt(uint gi, float3 px);
float3 PfRareOnce(uint gi, float3 env, float3 f0, float3 px, bool on, out float sat)
{
  sat = 0.0;
  float3 c = px;
  [branch] if (on && any(env > 0.0))
  {
    if (PfTueBit(32u) || !PfTueBit(1u))
    {
      sat = PfRareSatAt(gi, f0);
    }
    else
    {
      float3 m = PfRareMatCol(gi, float3(-1.0, -1.0, -1.0));
      bool has = m.x >= 0.0;
      sat = PfRareSat(has ? m : f0);
      c = has ? m : px;
    }
  }
  return c;
}
float3 PfRareCol(uint gi, float3 px)
{
  return PfTueBit(1u) ? PfRareMatCol(gi, px) : px;
}
// (Tue 15 Dec afternoon, item 1 again: pdz_pt_gilded_both_Tue15Dec, tue.x bit 32) how far a pixel is the gilded type: only as far
// as BOTH its own highlight colour (f28's rule) AND its material's one colour (PfRareMatCol) are coloured. A greenish texel of a
// grey material is not gilded (the Outpost flecks); a texel of a gold material is exactly as gilded as in f28, and the
// reflection keeps the texel's own hue as in f28. So no pixel ever takes more of Rare's painted weight than in f28: the
// per-material rule alone (bit 1) gave whole materials the full weight and cost 0.7-0.9 ms of reflection time on Trinity 2
float PfRareSatAt(uint gi, float3 px)
{
  if (PfTueBit(32u))
  {
    // (14:10, after gate H's Trinity 2 run: this rule cost the same 0.7 ms as bit 1, so the cost is the lookup itself, two table
    // reads and a texture read per reflection pixel, not the weight) the material is looked up only where the pixel's own colour
    // is tinted by more than T (pdz_pt_gilded_both_min_Tue15Dec, in sixteenths, tue.x bits 12-15); below T the pixel keeps
    // f28's weight (at most T), above it the weight is at most max(the material's, T): steady across T
    float s = PfRareSat(px);
    float T = float((uint(tue.x + 0.5) >> 12) & 15u) / 16.0;
    return s > T ? min(s, max(PfRareSat(PfRareMatCol(gi, px)), T)) : s;
  }
  return PfRareSat(PfRareCol(gi, px));
}
float3 PfRareEnv(float3 env, float3 hl, float rise)
{
  float hm = max(hl.r, max(hl.g, hl.b));
  float3 tint = hm > 1e-4 ? hl / hm : float3(1.0, 1.0, 1.0);
  return min(max(env, 0.0) * rise, 1.0) * tint;
}
// (Tue 15 Dec day, item 4: pdz_pt_rare_shine_Tue15Dec, tue.x bit 64) RARE'S OWN AMOUNT for a grey-highlight surface. Rare's material
// programs (b4a1832feb5b044b Jo's suit, 8d80fbf11cd9ad84 the troopers' armour, c8c90f94c271ccd5 the Subway containers: all the same
// lines) add  picture(mirror direction) x light buffer x weight (a constant, or 1 x the painted mask) x (1 + (1 - n.z)^2).
// Rare's highlight strength (0.318 x the specular colour) is NOT in that term: f28 put it there (PfEnvF's "hl") to keep the Subway
// containers from turning chrome at Rare's whole weight. What keeps them matte in Rare's own data is the PICTURE: theirs is one
// flat grey (no image), so Rare adds only an even sheen, picture level x weight x the surface's own light; the suit and the armour
// carry real pictures (256 and 128 texels) behind a painted mask. The traced ray brings "what the mirror direction shows" with
// its own light, so the picture's LEVEL (its average brightness: PtSurface's envm, read since Mon 7 Dec for coated glass) is the
// part of Rare's product the ray does not bring: amount = weight x mask x rise x level. No number here is ours.
// < 0: the switch is off or the piece has no painted picture the table knows (the rule as f28)
float PfShineLevel(float3 envm)
{
  return PfTueBit(64u) && envm.x >= 0.0 ? saturate(PfLum(max(envm, 0.0))) : -1.0;
}
float3 PfShineEnv(float3 env, float lv, float rise, float shiny)
{
  return min(max(env, 0.0) * rise * lerp(lv, 1.0, shiny), 1.0);
}
// (pdz_pt_rare_shine_hits_Tue15Dec, tue.x bit 256) the same amount on a surface met by a ray (a reflection of a reflection, the
// bounce). Off, or no picture known: f28's own expression, to the letter
float3 PfShineHit(float3 env, float3 envm, float3 hl, float rise)
{
  float lv = PfTueBit(256u) ? PfShineLevel(envm) : -1.0;
  if (lv >= 0.0)
  {
    return min(max(env, 0.0) * rise * lv, 1.0);
  }
  return min(max(env, 0.0) * rise * saturate(hl), 1.0);
}
// (pdz_pt_rare_shine_soft_Tue15Dec, tue.x bit 128) how soft the traced reflection of a surface under the rule is: a painted picture
// with NO IMAGE (one colour, or too small to read: the whole reading's 2 radians and up, kPfSoft's second row) shows no image in
// Rare's game, only the sheen, so its traced reflection is the softest there is; any other picture exactly as f28
float PfShineSoft(uint geometry)
{
  float s0 = PfSoftUsed(geometry);
  if (PfTueBit(128u))
  {
    float sw = PfSoftWhole(geometry);
    s0 = sw >= 2.0 ? sw : s0;
  }
  return s0;
}
// where the coat lies (the reflection pass's own conditions, for the guide pass): a table material (phys 1 a non-metal, 2 and up a
// metal) on which Rare painted a reflection above the polish threshold, "rare" polish, the coat and its gloss switched on
bool PfCoatGlossAt(uint gi, uint phys, float3 env)
{
  uint pw = uint(rf2.z + 0.5);
  if (gi == 0xFFFFFFFFu || phys == 0u || (pw & 327704u) != 327688u || max(env.r, max(env.g, env.b)) <= float((pw >> 5) & 127u) / 100.0)
  {
    return false;
  }
  uint cw = mats.Load(gi * 96 + 60);
  if (phys == 1u)
  {
    bool pfree = (pw & 8192u) != 0u ? (cw & 0x60000000u) != 0x20000000u : (cw & 0x60000000u) == 0u;
    return pfree && (mats.Load(gi * 96 + 4) & 512u) == 0u;
  }
  return (pw & 8192u) != 0u || (cw & 0x40000000u) == 0u;
}
static bool pf_fill = false; // (Fri 4 Dec) true only in the exposure meter: Rare's own light level counts its fill lights
// one of Rare's local lights at P (unshadowed): its light on a surface facing N, and the weight it is picked by
// (Tue 8 Dec, pdz_pt_rr_follow_patterns_Tue08Dec) the last PfLight's picture value (the largest of its rgb; 1 = no picture):
// GRestless takes the lamp's light before its picture, so the gaps of a moving ripple follow as well as its bright lines
static float pf_ck = 1.0;
float3 PfLight(uint i, float3 P, float3 N, out float w, out float4 lp)
{
  lp = asfloat(lts.Load4(i * 128));
  w = 0.0;
  pf_ck = 1.0;
  // (Mon 7 Dec, pdz_pt_data_tables_Mon07Dec) the lights table: > 0 its intensity (light d cm away = intensity / d^2, linear),
  // < 0 no light (one source per light). Not in the exposure meter, which counts Rare's own lights as Rare drew them
  float tab = asfloat(lts.Load(i * 128 + 60));
  // (Fri 11 Dec, pdz_pt_burst_lights_Fri11Dec) a burst light (a firework's: fall.w 77) is light Rare switched on that
  // reaches as far as real light does: the meter counts it on Rare's side as the traced picture has it, so a burst
  // brightens the picture (before: the meter took the burst's light for too much exposure and darkened everything else)
  if (pf_fill && !(tab > 0.0 && asfloat(lts.Load(i * 128 + 44)) == 77.0))
  {
    tab = 0.0;
  }
  if (tab < 0.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  // (Fri 4 Dec) Rare's fill lights (its diffuse-only lights: no highlight, no lamp, placed to stand in for bounced
  // light) are no light sources: the bounces are traced
  if (tab == 0.0 && lp.w < 0.5 && !pf_fill && (uint(rxo.w + 0.5) & 1u) == 0u) // (Sun 6 Dec, CLUB: rxo.w bit 1 = pdz_pt_fill_lights_Sun06Dec)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float3 L = lp.xyz - P;
  float nl = dot(N, L);
  if (nl <= 0.0)
  {
    return float3(0.0, 0.0, 0.0); // (behind the surface)
  }
  float4 lf = asfloat(lts.Load4(i * 128 + 32));
  float d = length(L);
  float att = tab > 0.0 ? 1.0 : saturate(d * lf.x + lf.y);
  if (att <= 0.0)
  {
    return float3(0.0, 0.0, 0.0); // (out of its reach)
  }
  L /= max(d, 1e-3);
  float4 lc = asfloat(lts.Load4(i * 128 + 16));
  float spot = lc.w > 0.5 ? saturate(saturate(dot(L, asfloat(lts.Load3(i * 128 + 48)))) * lf.z + lf.w) : 1.0;
  if (spot <= 0.0)
  {
    return float3(0.0, 0.0, 0.0); // (outside its cone)
  }
  float3 c = lc.rgb * (att * spot * saturate(dot(N, L)));
  if (tab > 0.0)
  {
    // Rare's hue (decoded, brightest channel 1) x intensity / d^2 (no nearer than the lamp's radius) x cone x n.l, all
    // linear; given back in Rare's screen values, as the callers decode
    float3 hue = PfDec(lc.rgb);
    hue /= max(max(hue.r, max(hue.g, hue.b)), 1e-6);
    // faded out smoothly over its last part to nothing at the table's reach (lp.w): (1 - (d / reach)^4)^2
    float fade = saturate(1.0 - pow(d / max(lp.w, 1.0), 4.0));
    float per = tab / max(d * d, sgi.x * sgi.x);
    // (Wed 16 Dec evening, pdz_pt_lamp_mid_curve_Wed16Dec: ck.y 78, no picture) matched at the middle of Rare's fade, d = dm, where
    // Rare's curve saturate(d lf.x + lf.y)^1.888 is 0.5^1.888: nearer than that Rare's own curve, not 1 / d^2
    if (lf.x < -1e-9 && asfloat(lts.Load(i * 128 + 112)) < 0.5 && asfloat(lts.Load(i * 128 + 116)) == 78.0)
    {
      float dm = max((0.5 - lf.y) / lf.x, 1.0);
      per = d < dm ? tab / (dm * dm) * pow(2.0 * saturate(d * lf.x + lf.y), 1.888) : per;
    }
    // (Wed 23 Dec, the fixes job, item 2, pdz_pt_lantern_rare_near_Wed23Dec: wed.y bit 8) a lamp on its flame (lc.w 0.2 to 0.4) has
    // the strength that gives Rare's own light where Rare's fade has fallen to half (fade^1.888 = 0.5). Nearer than that distance
    // 1 / d^2 gave up to four times Rare's light on the lantern's own alcove (the tester: the pools are too intense; the wall's red
    // was at the screen's limit, where a flicker cannot show). There the lamp follows Rare's own curve for it: the two meet at dl
    if ((wed.y & 8u) != 0u && lc.w > 0.15 && lc.w < 0.45 && lf.x < -1e-9)
    {
      float dl = max((0.6927 - lf.y) / lf.x, 1.0);
      per = d < dl ? tab / (dl * dl) * 2.0 * pow(saturate(d * lf.x + lf.y), 1.888) : per;
    }
    c = PfEnc(hue * (per * fade * fade * spot * saturate(dot(N, L))));
  }
  // Rare's projected light texture (a patterned spot light): the same projection as Rare's light program
  float3 ck = asfloat(lts.Load3(i * 128 + 112));
  if (ck.x > 0.5 && ck.z > 4.5)
  {
    // (Tue 15 Dec night, pdz_pt_fires_light_Tue15Dec) a fire: its strength is the sum of its sprites' colour x area; what their picture
    // lets through on average, as light
    float3 lin = float3(0.0, 0.0, 0.0);
    [unroll] for (int gy = 0; gy < 4; ++gy)
    {
      [unroll] for (int gx = 0; gx < 4; ++gx)
      {
        float4 s5 = cookie_tex[NonUniformResourceIndex(PfCkIndex(ck.x))].SampleLevel(s_lin, float3(0.125 + 0.25 * gx, 0.125 + 0.25 * gy, ck.y), 3.0);
        lin += PfDec(s5.rgb * s5.a);
      }
    }
    c = PfEnc(PfDec(c) * lin / 16.0); // (the whole picture's mean)
  }
  else if (ck.x > 0.5 && ck.z > 2.5)
  {
    // (day) a flash light: the mean of its sprite's flipbook frame (colour x alpha, as the sprite is drawn)
    float3 mean = float3(0.0, 0.0, 0.0);
    [unroll] for (int fy = 0; fy < 3; ++fy)
    {
      [unroll] for (int fx = 0; fx < 3; ++fx)
      {
        float4 s4 = cookie_tex[NonUniformResourceIndex(PfCkIndex(ck.x))].SampleLevel(s_lin, float3(0.25 + 0.25 * fx, 0.25 + 0.25 * fy, ck.y), 3.0);
        mean += s4.rgb * s4.a;
      }
    }
    c *= mean / 9.0;
    if (ck.z > 3.5)
    {
      c *= lf.z / (3.14159265 * d * d + lf.z) / max(att, 1e-6); // (part 4) a big effect: by its own size
    }
  }
  else if (ck.x > 0.5 && att * spot > 0.0)
  {
    float2 q;
    if (ck.z < 1.5)
    {
      float4 P1 = float4(P, 1.0);
      float qz = dot(P1, asfloat(lts.Load4(i * 128 + 96)));
      q = float2(dot(P1, asfloat(lts.Load4(i * 128 + 64))), dot(P1, asfloat(lts.Load4(i * 128 + 80)))) / (abs(qz) > 1e-6 ? qz : 1e-6);
    }
    else
    {
      // a pattern on every side of a point light: the cube instruction as the game's program runs it (S and T over twice the
      // largest axis, with that axis's sign, + 1.5, wrapped), fetched as (S, T)
      float3 Lv = lp.xyz - P;
      float3 dv = float3(dot(Lv, asfloat(lts.Load3(i * 128 + 64))), dot(Lv, asfloat(lts.Load3(i * 128 + 80))), dot(Lv, asfloat(lts.Load3(i * 128 + 96))));
      float3 av = abs(dv);
      float2 st;
      float ma;
      if (av.z >= av.x && av.z >= av.y)
      {
        ma = dv.z;
        st = float2(dv.z < 0.0 ? -dv.x : dv.x, -dv.y);
      }
      else if (av.y >= av.x)
      {
        ma = dv.y;
        st = float2(dv.x, dv.y < 0.0 ? -dv.z : dv.z);
      }
      else
      {
        ma = dv.x;
        st = float2(dv.x < 0.0 ? dv.z : -dv.z, -dv.y);
      }
      q = st / (2.0 * (abs(ma) > 1e-6 ? ma : 1e-6)) + 0.5;
    }
    float3 ckv = PfPattern(ck.x, float3(q, ck.y)).rgb; // (Rare's fetch wraps)
    c *= ckv;
    pf_ck = max(ckv.r, max(ckv.g, ckv.b));
  }
  w = PfLum(c);
  return c;
}
// Rare's local lights at P: the lights of P's grid cell resampled (one or two picked by their unshadowed light), a
// shadow ray to a point on each picked lamp. o: the ray origin (P lifted off its surface).
// (part 2, milestone C) is P within a lamp's fixture of one of Rare's own lights?
// (Sun 6 Dec, CLUB: pdz_pt_glow_where_unlit_Sun06Dec, rxo.w bit 2) does one of Rare's placed lights reach P (its distance term and
// cone; flash lights left out)? A glowing surface there is lit by Rare's lights already and gives no light of its own: Rare
// placed the light for that place
bool PfRareLitAt(float3 P)
{
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (any(cf < 0.0) || cf.x >= float(dx) || cf.y >= float(dy) || cf.z >= float(dz))
  {
    return false;
  }
  uint3 ci = uint3(cf);
  uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
  [loop] for (uint k = 0; k < fc.y; ++k)
  {
    uint i = lidx.Load((fc.x + k) * 4);
    float3 ck = asfloat(lts.Load3(i * 128 + 112));
    if (ck.x > 0.5 && ck.z > 2.5)
    {
      continue; // (a flash light)
    }
    float3 L = asfloat(lts.Load3(i * 128)) - P;
    float4 lf = asfloat(lts.Load4(i * 128 + 32));
    float d = length(L);
    if (saturate(d * lf.x + lf.y) <= 0.0)
    {
      continue;
    }
    if (asfloat(lts.Load(i * 128 + 28)) > 0.5 && saturate(saturate(dot(L / max(d, 1e-3), asfloat(lts.Load3(i * 128 + 48)))) * lf.z + lf.w) <= 0.0)
    {
      continue;
    }
    return true;
  }
  return false;
}
bool PfGlowUnlitRule() { return (uint(rxo.w + 0.5) & 2u) != 0u; }
// (Sun 6 Dec, CLUB: pdz_pt_one_jo_Sun06Dec) does a reflection's ray leaving o (view space: the eye at 0) skip Jo's own body?
bool PfBodyNear(float3 o) { return (uint(rxo.w + 0.5) & 4u) != 0u && length(o) < floor((rxo.w + 0.5) / 64.0); }
// (Sun 6 Dec, GHOST: pdz_pt_rr_gun_motion_Sun06Dec, rxo.w bit 16) the gun and the hands tell Ray Reconstruction how they moved
bool PfGunMotionRule() { return (uint(rxo.w + 0.5) & 16u) != 0u; }
// (Sun 6 Dec, CLUB detail: pdz_pt_rr_spec_albedo_Sun06Dec, rxo.w bit 8) Ray Reconstruction's reflectance guide is the surface's
// whole average specular reflectance for this view (NVIDIA's guide), never black on a surface Rare gives a highlight: Rare's
// specular colour (strength x reflectance head-on) through the usual split-sum fit for a GGX lobe of this roughness
bool PfSpecAlbedoRule() { return (uint(rxo.w + 0.5) & 8u) != 0u; }
float3 PfSpecAlbedo(float3 f0, float strength, float rough, float nv)
{
  const float4 a = float4(-1.0, -0.0275, -0.572, 0.022), b = float4(1.0, 0.0425, 1.04, -0.04);
  float4 r = rough * a + b;
  float k = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
  float2 ab = float2(-1.04, 1.04) * k + r.zw;
  return saturate(saturate(strength) * (f0 * ab.x + ab.y));
}
// (Thu 10 Dec) is P within `reach` cm of one of Rare's lights? (PfCardOnLamp's own test, its reach given: the testing views 31 / 32)
bool PfNearLampR(float3 P, float reach)
{
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (any(cf < 0.0) || cf.x >= float(dx) || cf.y >= float(dy) || cf.z >= float(dz))
  {
    return false;
  }
  uint3 ci = uint3(cf);
  uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
  // (Tue 8 Dec, TRACK B: pdz_pt_lamp_near_grid_Tue08Dec) the lamps' places in a fine hash grid behind the index list (lgrid's
  // words 36 / 40 / 44: where it starts, its cell, its buckets): the up to 8 cells the reach touches, not the area's whole list
  uint near_at = lgrid.Load(36);
  float near_cell = asfloat(lgrid.Load(40));
  if (near_at != 0u && reach <= 0.5 * near_cell)
  {
    uint hm = lgrid.Load(44) - 1u;
    int3 c0 = int3(floor((P - reach) / near_cell)), c1 = int3(floor((P + reach) / near_cell));
    [loop] for (uint n = 0u; n < 8u; ++n)
    {
      int3 c = c0 + int3(int(n & 1u), int((n >> 1) & 1u), int((n >> 2) & 1u));
      if (any(c > c1))
      {
        continue;
      }
      uint3 u = uint3(c);
      uint2 sc = lidx.Load2(near_at + (((u.x * 73856093u) ^ (u.y * 19349663u) ^ (u.z * 83492791u)) & hm) * 8u);
      [loop] for (uint m = 0u; m < sc.y; ++m)
      {
        float3 lq = asfloat(lts.Load3(lidx.Load(sc.x + m * 4u) * 128));
        if (dot(lq - P, lq - P) < reach * reach)
        {
          return true;
        }
      }
    }
    return false;
  }
  for (uint k = 0; k < fc.y; ++k)
  {
    float3 lp = asfloat(lts.Load3(lidx.Load((fc.x + k) * 4) * 128));
    if (dot(lp - P, lp - P) < reach * reach)
    {
      return true;
    }
  }
  return false;
}
// (Fri 18 Dec, pdz_pt_lamp_glass_core_Fri18Dec, fri.x bit 4) ONE SOURCE PER LIGHT where no lights table has decided it (the
// multiplayer maps): a glowing surface inside the distance up to which Rare's own lamp keeps its FULL strength (Rare's number for
// that lamp: 100 cm for the Facility's wall spots, whose glass is 23 to 38 cm from the lamp and wider than the 40 cm zone) is
// that lamp's own glass: the lamp is its light. A lamp with a table row keeps the table's verdict and the 40 cm zone
bool PfLampCoreAt(float3 P)
{
  float zone = max(sgi.y, 40.0);
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (any(cf < 0.0) || cf.x >= float(dx) || cf.y >= float(dy) || cf.z >= float(dz))
  {
    return false;
  }
  uint3 ci = uint3(cf);
  uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
  [loop] for (uint k = 0; k < fc.y; ++k)
  {
    uint i = lidx.Load((fc.x + k) * 4);
    float3 lq = asfloat(lts.Load3(i * 128));
    float reach = zone;
    float3 ck = asfloat(lts.Load3(i * 128 + 112));
    if (asfloat(lts.Load(i * 128 + 60)) == 0.0 && !(ck.x > 0.5 && ck.z > 2.5) && asfloat(lts.Load(i * 128 + 12)) > 0.5)
    {
      // (no table row, not a flash light, not a fill light) Rare's fade is saturate(d x fall.x + fall.y): full up to (1 - fall.y) / fall.x
      float2 lf = asfloat(lts.Load2(i * 128 + 32));
      reach = max(zone, lf.x < -1e-6 ? min((1.0 - lf.y) / lf.x, 300.0) : zone);
    }
    if (dot(lq - P, lq - P) < reach * reach)
    {
      return true;
    }
  }
  return false;
}
bool PfCardOnLamp(float3 P)
{
  return (fri.x & 4u) == 0u ? PfNearLampR(P, max(sgi.y, 40.0)) : PfLampCoreAt(P);
}
// (Fri 18 Dec night, item D2, pdz_pt_lamp_glass_by_lamp_Fri18Dec) does this glowing surface only show (its light comes from a
// placed lamp)? The whole piece by the tables (bit 12 of the detail word), or, in a piece drawn by Rare's lamp-table programs
// (bit 26 of the parallax word: such a piece can hold a street's lamps AND its neon signs), a surface at one of Rare's lamps
bool PfSeenOnly(uint gi, float3 P)
{
  return (mats.Load(gi * 96 + 92) & 0x1000u) != 0u || ((mats.Load(gi * 96 + 80) & 0x04000000u) != 0u && PfLampCoreAt(P));
}
// (Sun 6 Dec) the point light i's shadow ray goes to: u picks a point on the lamp (a sphere of the lamp's radius: the
// shadow's edge softens with the lamp's size and distance); a lamp in a glowing shade gives a point of the shade (seed:
// the rays that look for it). near_cm: the lamp's fixture zone for PfLampVisAt
float3 PfLampPoint(uint i, float3 lpos, float2 u, inout uint seed, out float near_cm)
{
  float z = u.x * 2.0 - 1.0, a = 6.2831853 * u.y, rr = sqrt(saturate(1.0 - z * z));
  float3 q = lpos + sgi.x * float3(rr * cos(a), rr * sin(a), z);
  float lw = asfloat(lts.Load(i * 128 + 28));
  bool cone = lw > 0.5;
  float pat = asfloat(lts.Load(i * 128 + 112)) > 0.5 ? asfloat(lts.Load(i * 128 + 120)) : 0.0;
  near_cm = sgi.y;
  // (Wed 9 Dec night, pdz_pt_lantern_flames_Wed09Dec: col.w = 0.2 + radius / 100) a lantern's lamp moved onto its flame: a
  // candle of that radius there
  if (lw > 0.15 && lw < 0.45)
  {
    float3 fv = float3(rr * cos(a), rr * sin(a), z);
    if ((wed.y & 1u) != 0u)
    {
      // (Wed 16 Dec, pdz_pt_lantern_flame_size_Wed16Dec) Rare's flame is taller than wide: the ball drawn out along the world's up
      float3 upf = normalize(float3(w2v[0].y, w2v[1].y, w2v[2].y));
      fv += upf * (dot(fv, upf) * (float((wed.y >> 8) & 255u) / 16.0 - 1.0));
    }
    return lpos + ((lw - 0.2) * 100.0) * fv;
  }
  // (Wed 9 Dec, pdz_pt_lantern_candle_Wed09Dec: rst.z = 2 + radius / 100) a lantern flame (a pattern on every side, kind 2) is a
  // candle: a small sphere at Rare's light position, not a point of the glowing shade
  // (a plain point lamp too, pattern 0: the Mansion's stone lanterns; not a projector, kind 1, nor a spot)
  if (rst.z > 1.5 && !cone && (pat < 0.5 || (pat > 1.5 && pat < 2.5)))
  {
    return lpos + (frac(rst.z) * 100.0) * float3(rr * cos(a), rr * sin(a), z);
  }
  // (Fri 4 Dec, part 4) A lamp inside a glowing shade (a lantern: Rare's glow map on its paper): the light leaves through
  // the shade, so its points are the shade's own, found by a ray from the lamp outwards. Size, soft edge and the shadow
  // of the lantern's roof and foot all come from the lantern itself
  if (!cone && pat < 2.5)
  {
    [loop] for (int tr = 0; tr < 3; ++tr)
    {
      float uz = PtRand(seed) * 2.0 - 1.0, ua = 6.2831853 * PtRand(seed), ur = sqrt(saturate(1.0 - uz * uz));
      RayDesc ir;
      ir.Origin = lpos;
      ir.Direction = float3(ur * cos(ua), ur * sin(ua), uz);
      ir.TMin = 0.0;
      ir.TMax = sgi.y;
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> iq;
      iq.TraceRayInline(tlas, 0, 0xFD, ir);
      PT_PROCEED_FAR(iq, 30.0);
      if (iq.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      {
        break; // open on a side: no shade round it
      }
      PtHit ih = PtSurface(ir.Origin, ir.Direction, iq.CommittedRayT(), iq.CommittedInstanceID() + iq.CommittedGeometryIndex(),
                           iq.CommittedPrimitiveIndex(), iq.CommittedTriangleBarycentrics(), 0.01);
      if ((ih.flags & 16u) && PfLum(ih.emissive) >= 0.04)
      {
        q = ir.Origin + ir.Direction * (iq.CommittedRayT() + 1.0);
        near_cm = min(60.0, sgi.y - 1.0);
        break;
      }
    }
  }
  return q;
}
// (Sun 6 Dec) light i's shadow ray from o to its point q (PfLampPoint): 1 = it gets through
float PfLampVisAt(uint i, float3 o, float3 q, float near_cm)
{
  float lw = asfloat(lts.Load(i * 128 + 28));
  bool cone = lw > 0.5;
  float pat = asfloat(lts.Load(i * 128 + 112)) > 0.5 ? asfloat(lts.Load(i * 128 + 120)) : 0.0;
  float3 dq = q - o;
  float lq = length(dq);
  // (Sun 13 Dec overnight, Fix 4b: pdz_pt_caustic_reach_Sun13Dec, rst.w / 2: 1 projected patterns, 2 patterns on every side, 3 both)
  // Rare's patterned lamps light without shadows (the Mansion's caustic net on the arch and over Jo): the same here
  uint crm = uint(rst.w * 0.5 + 0.01);
  if (crm != 0u && ((crm & 1u) != 0u && pat > 0.5 && pat < 1.5 || (crm & 2u) != 0u && pat > 1.5 && pat < 2.5))
  {
    return 1.0;
  }
  // (Wed 9 Dec night, pdz_pt_lantern_flames_Wed09Dec) a candle on its flame: followed through its lantern, only its own few
  // cm free (the posts, frame and roof shadow it; glowing panes let it through)
  // (Thu 31 Dec, the fast first start: ONE call of PfVisLamp at the end instead of three in branches that exclude each other; every
  // copy of it is a ray place of its own for the graphics driver. The same arguments reach it as before, case by case)
  bool one_spot = false;
  float one_near = sgi.y, one_free = 0.0;
  bool one_set = false;
  if (lw > 0.15 && lw < 0.45)
  {
    // (Wed 16 Dec, pdz_pt_lantern_flame_size_Wed16Dec: the point is on the flame's outside already, 3 cm are free, so the posts beside a
    // wide flame still cast their shadow)
    one_free = (wed.y & 1u) != 0u ? -3.0 : -((lw - 0.2) * 100.0 + 3.0);
    one_set = true;
  }
  // the lamp's own fixture (a stone lantern, a hanging bowl: Rare's lights sit inside them) is no occluder
  bool zone_free = near_cm >= sgi.y && (cone || (pat > 0.5 && pat < 2.5));
  // (Sun 6 Dec, pdz_pt_lamp_shadows_Sun06Dec: rst.z) a lamp with Rare's pattern on every side (a flame in an open stone
  // lantern) is shadowed by what stands near it (posts, a roof's edge) as other lamps are; only its own size (at least
  // 20 cm) is free
  // (only Rare's pattern on every side of a point light, kind 2: a flame in a cage; its projected patterns, kind 1, are
  // projectors in housings, which would shadow their own light: the club's floor spots went out)
  float free_cm = 0.0;
  if (!one_set && rst.z > 1.5 && !cone && (pat < 0.5 || (pat > 1.5 && pat < 2.5)))
  {
    // (Wed 9 Dec, pdz_pt_lantern_candle_Wed09Dec) a candle: followed through its fixture zone, only its own few cm free
    one_free = -(frac(rst.z) * 100.0 + 3.0);
    one_set = true;
  }
  if (!one_set)
  {
    if (rst.z > 0.5 && zone_free && !cone && pat > 1.5)
    {
      zone_free = false;
      free_cm = max(sgi.x, 20.0);
    }
    one_spot = zone_free;
    one_near = near_cm;
    one_free = free_cm;
  }
  return PfVisLamp(o, dq / max(lq, 1e-3), lq, one_spot, one_near, one_free);
}
// (Sun 6 Dec) one light's light at o with its shadow (the lamp's point drawn at random): rgb, w the shadow ray's visibility
float4 PfLampOne(uint i, float3 P, float3 N, float3 o, inout uint seed)
{
  float w;
  float4 lp;
  float3 c = PfDec(PfLight(i, P, N, w, lp));
  float2 u;
  u.x = PtRand(seed);
  u.y = PtRand(seed);
  float near_cm;
  float3 q = PfLampPoint(i, lp.xyz, u, seed, near_cm);
  float v = PfLampVisAt(i, o, q, near_cm);
  return float4(c * v, v);
}
// (Tue 8 Dec, TRACK B: pdz_pt_refl_light_ris_Tue08Dec, rf2.w) the candidates for a point a reflection shows (and the bounce
// from it): RTX Remix's risLightSampleCount for indirect rays is 7 (MIT, see the NEE cache's notice). 0 = rxo.y, as everywhere
static uint pf_cand = 0u;
// (Tue 8 Dec, TRACK B: pdz_pt_char_lamps_Tue08Dec, rxo.y / 256) EVERY lamp of the place is weighed for this point, no shortlist
// drawn at random: the pick is then exactly by each lamp's unshadowed light, which is what the shortlist only approximates.
// (Where a place has many lamps, the club's up to 96, a shortlist of 16 misses the few that matter most of the time: the
// same light on average, but as coarse grain; on a character, which moves, the filter over time cannot hide it)
static bool pf_all_lamps = false;
// (Thu 10 Dec, pdz_pt_lamp_fitting_once_Thu10Dec: rfl.w bit 8, its reach x 16) the light at a surface a BOUNCE meets (set by
// PfIndirect and the SHaRC update round their lamp light): a lamp gives none to the surfaces of its own fitting (within the
// reach): Rare's lamp is the whole lantern's light already, as its glowing shades and glow cards are
static bool pf_bounce_hit = false;
float PfFitReach() { uint b = uint(rfl.w + 0.5); return pf_bounce_hit && (b & 8u) != 0u ? float(b >> 4) : 0.0; }
float3 PfLocal(float3 P, float3 N, float3 o, inout uint seed, int samples)
{
  float fit = PfFitReach();
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (any(cf < 0.0) || cf.x >= float(dx) || cf.y >= float(dy) || cf.z >= float(dz))
  {
    return float3(0.0, 0.0, 0.0);
  }
  uint3 ci = uint3(cf);
  uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
  float wsum = 0.0, w0 = 0.0, w1 = 0.0;
  uint p0 = 0xFFFFFFFFu, p1 = 0xFFFFFFFFu;
  // (Sun 6 Dec, I: pdz_pt_light_candidates_Sun06Dec, rxo.y) a cell with more lights than that: as many candidates drawn
  // uniformly from the cell's list (with replacement), the pick among them by the same weight, and the estimate scaled by
  // (lights / candidates): resampled importance sampling, the same light on average for a fixed cost (0 = every light)
  uint cand = pf_cand > 0u ? pf_cand : (uint(rxo.y + 0.5) & 255u);
  bool ris = !pf_all_lamps && cand > 0u && fc.y > cand;
  uint looks = ris ? cand : fc.y;
  for (uint k = 0; k < looks; ++k)
  {
    uint i = lidx.Load((fc.x + (ris ? min(uint(PtRand(seed) * float(fc.y)), fc.y - 1u) : k)) * 4);
    float w;
    float4 lp;
    float3 lc = PfLight(i, P, N, w, lp);
    if (w <= 0.0 || (fit > 0.0 && dot(lp.xyz - P, lp.xyz - P) < fit * fit))
    {
      continue;
    }
    w = dbg.x > 1.0 ? max(PfLum(PfDec(lc)), 1e-9) : w;
    wsum += w;
    if (PtRand(seed) * wsum < w)
    {
      p0 = i;
      w0 = w;
    }
    if (samples > 1 && PtRand(seed) * wsum < w)
    {
      p1 = i;
      w1 = w;
    }
  }
  float3 e = float3(0.0, 0.0, 0.0);
  float share = (samples > 1 ? 0.5 : 1.0) * (ris ? float(fc.y) / float(cand) : 1.0);
  [loop] for (int s = 0; s < samples; ++s)
  {
    uint i = s == 0 ? p0 : p1;
    float wi = s == 0 ? w0 : w1;
    if (i == 0xFFFFFFFFu || wi <= 0.0)
    {
      continue;
    }
    e += (share * wsum / wi) * PfLampOne(i, P, N, o, seed).rgb;
  }
  return e;
}
// (Thu 3 Dec, day) Rare's painted sun mask for a point that is NOT in the picture (a bounce's hit behind the camera or
// round a corner): the mask of the pixel being shaded (the same room, as a rule), set by the trace before it starts;
// 0.7 (no mask) where there is none. Without it the sun came into rooms Rare keeps it out of, by way of the bounces.
static float pf_mask0 = 0.7;
// (part 5) the sun's moving pattern at P, where the level's sun has one (the record after the last light)
float3 PfSunPattern(float3 P)
{
  uint bytes;
  lts.GetDimensions(bytes);
  uint o = bytes - 128u;
  float ck = asfloat(lts.Load(o + 112));
  if (ck < 0.5)
  {
    return float3(1.0, 1.0, 1.0);
  }
  float4 P1 = float4(P, 1.0);
  float3 q = float3(dot(P1, asfloat(lts.Load4(o + 64))), dot(P1, asfloat(lts.Load4(o + 80))), dot(P1, asfloat(lts.Load4(o + 96))));
  return PfPattern(ck, q).rgb;
}
// (Tue 8 Dec, pdz_pt_sun_rare_casters_Tue08Dec) the sun's shadow ray as Rare casts its sun shadows: a piece of the kept
// level that Rare never draws into its sun shadow map while drawing that map (flag 0x08000000, set on the CPU only with
// the switch on: Datacore's window onto the sea, which lets the sea light onto the walls in Rare's picture) does not
// stop it, at a point in the picture with Rare's painted sun mask (rare). Every other ray still hits that piece. Off (no piece flagged) = PfVisMask exactly as before.
// (Fri 18 Dec night, item F2: pdz_pt_standin_cover_Fri18Dec, fri.z: cm) ANGULAR SHADOWS THAT MATCH NOTHING (slabs and triangles on the
// Bridge's sandstone). Rare draws a few simple pieces into its sun shadow map only, in place of the rocks and buildings he draws:
// here those cast their own shadows. Such a stand-in shadows only where nothing drawn stands beside the point the ray meets it at
// (within fri.z cm on either side of its face)
float3 PtGeomN(uint gi, uint prim, float3 D);
float PfStandIn(float3 o, float3 d)
{
  [branch] if (fri.z == 0u)
  {
    return 1.0;
  }
  float reach = float(fri.z), t0 = 0.0;
  [loop] for (int i = 0; i < 4; ++i)
  {
    RayDesc r;
    r.Origin = o;
    r.Direction = d;
    r.TMin = t0;
    r.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(tlas, 0, 0x02, r);
    q.Proceed();
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return 1.0;
    }
    uint gi = q.CommittedInstanceID() + q.CommittedGeometryIndex();
    if (mats.Load(gi * 96 + 4) == 0x40000000u) // (that ray's kind also holds what every other ray meets: met already)
    {
      RayDesc c;
      c.Direction = PtGeomN(gi, q.CommittedPrimitiveIndex(), d);
      c.Origin = o + d * q.CommittedRayT() - c.Direction * reach;
      c.TMin = 0.0;
      c.TMax = 2.0 * reach;
      RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> k;
      k.TraceRayInline(tlas, 0, 0xF9, c);
      k.Proceed();
      if (k.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      {
        return 0.0;
      }
    }
    t0 = q.CommittedRayT() + 1.0;
  }
  return 1.0;
}
float PfVisSunR(float3 o, float3 d, bool rare, out bool passed)
{
  passed = false;
  uint pieces = fri.z != 0u ? 0xFDu : 0xFFu; // (Fri 18 Dec night, item F2) the stand-ins are asked for themselves, last
  RayDesc r;
  r.Origin = o;
  r.Direction = d;
  r.TMin = PfSelfSkip(o, d);
  r.TMax = 1e5;
  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  q.TraceRayInline(tlas, 0, pieces, r);
  PfHairArm(o);
  PT_PROCEED_FAR(q, 30.0);
  // (Thu 31 Dec, the fast first start: the ray's free end, "hair, then the stand-ins", stands in the text ONCE, after the loop, instead
  // of twice; each copy was ray places of its own for the graphics driver. free_end 1 = the first ray met nothing, 2 = the followed
  // ray met nothing more (then `passed`, when the hair does not block): the same answers as before, case by case)
  uint free_end = 0u;
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    free_end = 1u;
  }
  else if (!rare || (mats.Load((q.CommittedInstanceID() + q.CommittedGeometryIndex()) * 96 + 4) & 0x08000000u) == 0u)
  {
    return 0.0;
  }
  // the first hit found is such a piece: follow the ray nearest hit by nearest hit (a caster before it still shadows)
  [loop] for (int i = 0; i < 6 && free_end == 0u; ++i)
  {
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> c;
    c.TraceRayInline(tlas, 0, pieces, r);
    PT_PROCEED_FAR(c, 30.0);
    if (c.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      free_end = 2u;
    }
    else
    {
      if ((mats.Load((c.CommittedInstanceID() + c.CommittedGeometryIndex()) * 96 + 4) & 0x08000000u) == 0u)
      {
        return 0.0;
      }
      r.TMin = c.CommittedRayT() + 0.5;
    }
  }
  if (free_end == 0u)
  {
    return 0.0;
  }
  if (PfHairBlocks())
  {
    return 0.0;
  }
  passed = free_end == 2u;
  return PfStandIn(o, d);
}
float PfVisSun(float3 o, float3 d)
{
  bool passed;
  return PfVisSunR(o, d, true, passed);
}
// the sun at P through a shadow ray (its direction spread by the sun's size: a soft edge)
// (Thu 10 Dec, pdz_pt_rt0_right_Thu10Dec: the sun record's ck.z) where Rare's G-buffer RT0 is in this pass: 1 = t_c (the light
// passes), 2 = t_b (the reflections: cg.w's 2), 0 = not here (the water's and the planar view's passes, whose t_c is the traced
// picture). Before, every pass with cg.w > 0.5 read t_c as RT0: a reflected point on the screen took its sun scaled by 0.7 x
// the traced picture's green there instead of Rare's painted mask (the Mansion pool's reflections several times too dark).
static int pf_rt0_in = 1;
bool PfRt0Fix()
{
  uint sb;
  lts.GetDimensions(sb);
  return asfloat(lts.Load(sb - 128u + 120u)) > 0.5;
}
bool PfHaveRt0() { return !PfRt0Fix() ? cg.w > 0.5 : pf_rt0_in == 1 ? cg.w > 0.5 : pf_rt0_in == 2 ? cg.w > 1.5 : false; }
float4 PfRt0(float2 uv) { return pf_rt0_in == 2 && PfRt0Fix() ? t_b.SampleLevel(s_pt, uv, 0.0) : t_c.SampleLevel(s_pt, uv, 0.0); }
float3 PfSun(float3 P, float3 N, float3 o, inout uint seed)
{
  float nl = dot(N, sun.xyz);
  if (nl <= 0.0 || PfLum(sunc.rgb) <= 1e-5)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float a = 6.2831853 * PtRand(seed), r = sgi.z * sqrt(PtRand(seed));
  float3 d = normalize(sun.xyz + PfOrtho(sun.xyz, float3(r * cos(a), r * sin(a), 0.0)));
  // (Tue 8 Dec) Rare's casters only where Rare's whole sun recipe is known: a point in the picture, which then takes Rare's
  // painted mask too (it keeps the sun out of the rooms under the pieces Rare does not cast); elsewhere every piece stops it
  bool in_pic = false;
  if (PfHaveRt0())
  {
    float2 hq0 = ToUv(P);
    in_pic = P.z < -1.0 && all(hq0 > 0.0) && all(hq0 < 1.0) && abs(ViewZ(hq0) - P.z) < 0.02 * abs(P.z) + 5.0;
  }
  bool passed = false;
  float v = PfVisSunR(o, d, in_pic, passed);
  // (Wed 9 Dec, pdz_pt_sun_casters_rare_map_Wed09Dec: the sun record's ck.w) a ray that got through only past pieces judged
  // outside Rare's map takes Rare's own shadow-map answer at the point (RT0.x), so a caster the judging missed still shadows
  if (passed && in_pic)
  {
    uint sbytes;
    lts.GetDimensions(sbytes);
    if (asfloat(lts.Load(sbytes - 128u + 124u)) > 0.5)
    {
      v = saturate(PfRt0(ToUv(P)).x);
    }
  }
  // Rare's own sun shadow too, where the point is in the picture (cg.w: Rare's G-buffer RT0 is in t_c): the darker
  // of the two. Rare's shadow casters are not all in the traced scene (a temple's roof), and the traced ray adds the
  // contact detail and the shadows from outside the picture.
  // Rare scales its sun by 0.7 times a mask painted into the level (its G-buffer RT0.y: places Rare keeps the sun
  // out of, whatever stands in the way); the same here where the point is in the picture, 0.7 elsewhere.
  float mask = rimc.z > 0.5 ? pf_mask0 : 0.7; // (Fri 4 Dec) the painted mask only behind its switch; 0.7 is Rare's scale of its sun
  if ((rimc.z > 0.5 || passed) && PfHaveRt0())
  {
    float2 hq = ToUv(P);
    if (P.z < -1.0 && all(hq > 0.0) && all(hq < 1.0) && abs(ViewZ(hq) - P.z) < 0.02 * abs(P.z) + 5.0)
    {
      mask = 0.7 * PfRt0(hq).y; // (the shadow itself is the traced one alone)
    }
  }
  nl *= mask;
  return v > 0.0 ? PfDec(nl * sunc.rgb * PfSunPattern(P)) * v : float3(0.0, 0.0, 0.0);
}
// The sky for a ray that leaves the scene: Rare's sky / ground light colours.
// (Fri 4 Dec) times Rare's painted sky mask of the pixel being shaded (rimc.z > 0.5; its G-buffer RT0.y, the mask its
// own sun and ambient are multiplied by: 1 in the open, 0 where its artists shut the sky out). A room with no sky in
// Rare's data gets none from a ray that slips through a gap in the traced scene (the Subway's blue patch that moved
// with the view was the sky's colour reflected in the asphalt through such gaps).
// (part 5) The sky picture is a painted backdrop: how strong and what colour the sky's LIGHT is, is Rare's own sky light
// (c5, what its programs give a surface facing up). The light comes from where the picture is bright, scaled so that a
// surface facing up gets exactly Rare's value. Reflections show the picture as it is.
static float3 pf_skys = float3(-1.0, -1.0, -1.0);
float3 PfSkyScale()
{
  if (pf_skys.x < 0.0)
  {
    float3 e = float3(0.0, 0.0, 0.0);
    [loop] for (int i = 0; i < 24; ++i)
    {
      float s2 = (float(i / 8) + 0.5) / 3.0, a = 0.7853982 * (float(i % 8) + 0.33 * float(i / 8));
      float3 d = PfOrtho(up.xyz, float3(sqrt(s2) * cos(a), sqrt(s2) * sin(a), sqrt(1.0 - s2)));
      float3 w = w2v[0].xyz * d.x + w2v[1].xyz * d.y + w2v[2].xyz * d.z;
      w.z *= skyc.y;
      e += PfDec(max(sky_soft.SampleLevel(s_lin, w, 0.0).rgb, 0.0)) / 24.0;
    }
    pf_skys = min(PfDec(hhi.rgb) / max(e, 1e-5), PfDec(float3(16.0, 16.0, 16.0)));
  }
  return pf_skys;
}
float3 PfSky(float3 d, bool soft)
{
  if (skyc.z > 0.5)
  {
    // (Fri 4 Dec) Rare's own sky picture (Rare's scene values) in this direction; the soft one, for diffuse light, leaves
    // out the moon or sun disc (that light is Rare's sun, traced by itself). A level with no sky gives nothing
    float3 w = w2v[0].xyz * d.x + w2v[1].xyz * d.y + w2v[2].xyz * d.z;
    w.z *= skyc.y;
    float3 c = soft ? sky_soft.SampleLevel(s_lin, w, 0.0).rgb : sky_sharp.SampleLevel(s_lin, w, 0.0).rgb;
    c = PfDec(max(c, 0.0));
    c *= soft && skyc.x > 0.5 && sgi2.y > 0.0 ? PfSkyScale() : float3(1.0, 1.0, 1.0);
    return skyc.x > 0.5 ? (rimc.z > 0.5 ? saturate(pf_mask0 / 0.7) : 1.0) * max(c, 0.0) : float3(0.0, 0.0, 0.0);
  }
  return sgi2.y * (rimc.z > 0.5 ? saturate(pf_mask0 / 0.7) : 1.0) * PfDec(lerp(hlo.rgb, hhi.rgb, dot(d, up.xyz) * 0.5 + 0.5));
}
// (Thu 10 Dec, TRACK C: pdz_pt_frosted_panes_Thu10Dec) a frosted pane met by a ray: the sky's light behind it comes through
// (one cosine direction out of its back, kept if nothing stops it), as a surface's bounce takes the sky
float3 PfPaneSky(float3 o, float3 N, inout uint seed)
{
  float3 d = PfCosine(-N, seed);
  bool passed;
  return PfVisSunR(o, d, false, passed) > 0.5 ? PfSky(d, true) : float3(0.0, 0.0, 0.0);
}
// (part 5) Rare's light beams, sparks and smoke along a reflected ray, up to what it hit (L, what is seen there, in screen values):
// Rare's own sums where the ray crosses each quad. A glow is added, smoke is laid over what is behind it, as Rare blends them.
static float4 fx_smoke[12]; // the nearest smoke crossed, nearest first: its colour times its opacity, its opacity
static float fx_smoke_t[12];
static uint fx_smokes;
void FxSmoke(float t, float3 c, float a)
{
  uint i = fx_smokes < 12u ? fx_smokes : 11u;
  if (fx_smokes == 12u && t >= fx_smoke_t[11])
  {
    return;
  }
  [loop] for (; i > 0u && fx_smoke_t[i - 1u] > t; --i)
  {
    fx_smoke[i] = fx_smoke[i - 1u];
    fx_smoke_t[i] = fx_smoke_t[i - 1u];
  }
  fx_smoke[i] = float4(c * a, a);
  fx_smoke_t[i] = t;
  fx_smokes = min(fx_smokes + 1u, 12u);
}
float FxThrough(float t) // how much of a glow at t the smoke before it leaves
{
  float k = 1.0;
  [loop] for (uint i = 0; i < fx_smokes && fx_smoke_t[i] < t; ++i)
  {
    k *= 1.0 - fx_smoke[i].a;
  }
  return k;
}
// (Tue 8 Dec, TRACK B: pdz_pt_refl_fx_chance_Tue08Dec) RTX Remix's rule for particles along an indirect ray (path_state.slangh,
// getSeparateUnorderedApproximationsActive; resolve.slangh: the particles' light x 1 / the chance; MIT, see the NEE cache's
// notice): the list is walked with a chance, and what it adds is counted that much stronger (pf_fx_gain). What smoke
// takes away is not weighed up (Remix's attenuation is not either).
static float pf_fx_gain = 1.0;
float3 PfEffects(float3 L, float3 O, float3 D, float far)
{
  fx_smokes = 0u;
  float3 sum = float3(0.0, 0.0, 0.0);
  uint at = uint(prm.w + 0.5);
  // the view's own space first: the smoke is there, and comes first in it
  [loop] for (uint pass = 0; pass < 2; ++pass)
  {
    uint s = 1u - pass;
    float2 hd = asfloat(lts.Load2((at + s) * 128));
    uint groups = uint(hd.x + 0.5), first = uint(hd.y + 0.5);
    if (groups == 0u)
    {
      continue;
    }
    float4 m0 = asfloat(lts.Load4((at + s) * 128 + 64)), m1 = asfloat(lts.Load4((at + s) * 128 + 80)), m2 = asfloat(lts.Load4((at + s) * 128 + 96));
    float3 o = float3(dot(m0, float4(O, 1.0)), dot(m1, float4(O, 1.0)), dot(m2, float4(O, 1.0)));
    float3 d = float3(dot(m0.xyz, D), dot(m1.xyz, D), dot(m2.xyz, D));
    bool fx_boxes = (uint(rf2.x + 0.5) & 16u) != 0u;
    // (Fri 1 Jan, the speed job: pdz_pt_fx_place_late_Fri01Jan, wed.x bit 16) A QUAD'S TEXTURE PLACE IS ASKED ONCE THE RAY HAS MET THE QUAD.
    // The place stands in the second half of the quad's row and the corners in the first; asked first, every quad of every group the
    // ray passed cost both halves, and nearly all of them are then not met (measured at Trinity Escape, mark 329: the quads' tests
    // 1.95 ms of the reflection pass, 0.78 ms less this way). The same quads are met and the same ones are left out: a quad without
    // a place was skipped before its test and is skipped after it now, and nothing is done in between. Off = asked first, as before
    bool ck_late = (wed.x & 16u) != 0u;
    // (Fri 1 Jan, the speed job: pdz_pt_fx_balls_together_Fri01Jan) THE GROUPS' BALLS STAND ONCE MORE, SEVEN TO A ROW, after the last
    // of the effects' rows (this header's col.z: the first such row, 0 = there are none; col.w: the row of the first group of both
    // spaces). A ray passes most groups by on their ball alone, and read a row of its own for each ball. The same balls, the same
    // test in the same order; a group the ray does not pass by is read from its own row as before
    float2 hb = asfloat(lts.Load2((at + s) * 128 + 24));
    bool together = hb.x > 0.5;
    uint ball0 = uint(hb.x + 0.5) * 128u, gn0 = first - uint(hb.y + 0.5);
    float3 inv = 1.0 / float3(abs(d.x) > 1e-7 ? d.x : 1e-7, abs(d.y) > 1e-7 ? d.y : 1e-7, abs(d.z) > 1e-7 ? d.z : 1e-7);
    [loop] for (uint g = 0; g < groups; ++g)
    {
      uint gn = gn0 + g;
      float4 ball = asfloat(lts.Load4(together ? ball0 + (gn / 7u) * 128u + (gn % 7u) * 16u : (first + g) * 128u));
      float3 oc = ball.xyz - o;
      float tc = clamp(dot(oc, d), 0.0, far);
      float3 nc = oc - d * tc;
      if (dot(nc, nc) > ball.w * ball.w)
      {
        continue;
      }
      if (fx_boxes)
      {
        // (Tue 8 Dec, TRACK B: pdz_pt_fx_boxes_Tue08Dec) the group's box
        float3 t0 = (asfloat(lts.Load3((first + g) * 128 + 32)) - o) * inv, t1 = (asfloat(lts.Load3((first + g) * 128 + 48)) - o) * inv;
        float3 tn = min(t0, t1), tf = max(t0, t1);
        if (max(max(tn.x, tn.y), max(tn.z, 0.0)) > min(min(tf.x, tf.y), min(tf.z, far)))
        {
          continue;
        }
      }
      float2 fc = asfloat(lts.Load2((first + g) * 128 + 16));
      uint q0 = uint(fc.x + 0.5), n = min(uint(fc.y + 0.5), 8u);
      [loop] for (uint k = 0; k < n; ++k)
      {
        uint a = (q0 + 2u * k) * 128u, b = a + 128u;
        float ck = 1.0;
        if (!ck_late)
        {
          ck = asfloat(lts.Load(a + 112));
          if (ck < 0.5)
          {
            continue; // (its texture has no place this frame)
          }
        }
        float4 v0 = asfloat(lts.Load4(a));
        float3 v1 = asfloat(lts.Load3(a + 16)), v2 = asfloat(lts.Load3(a + 32)), v3 = asfloat(lts.Load3(a + 48));
        // (Wed 30 Dec: pdz_pt_cones_in_reflections_Wed30Dec, wed.x bit 8) a cone's slice has two of its corners at the lamp's own
        // point (v0 = v1): its two sides from v0 gave no plane (nn = 0) and the slice was skipped, so no cone showed in a reflection.
        // For Rare's beams the plane now comes from the slice's two diagonals. Sprites keep the sum they have
        float3 nn = v0.w < 1.5 && (wed.x & 8u) != 0u ? cross(v3 - v0.xyz, v2 - v1) : cross(v1 - v0.xyz, v2 - v0.xyz);
        float dn = dot(nn, d);
        if (abs(dn) < 1e-9)
        {
          continue;
        }
        float t = dot(nn, v0.xyz - o) / dn;
        if (t <= 0.0 || t >= far)
        {
          continue;
        }
        float3 p = o + d * t;
        float e0 = dot(nn, cross(v1 - v0.xyz, p - v0.xyz)), e1 = dot(nn, cross(v3 - v1, p - v1)), e2 = dot(nn, cross(v2 - v3, p - v3)),
              e3 = dot(nn, cross(v0.xyz - v2, p - v2));
        if (!((e0 >= 0.0 && e1 >= 0.0 && e2 >= 0.0 && e3 >= 0.0) || (e0 <= 0.0 && e1 <= 0.0 && e2 <= 0.0 && e3 <= 0.0)))
        {
          continue;
        }
        if (ck_late)
        {
          ck = asfloat(lts.Load(a + 112));
          if (ck < 0.5)
          {
            continue; // (its texture has no place this frame)
          }
        }
        Texture3D<float4> tx = cookie_tex[NonUniformResourceIndex(PfCkIndex(ck))];
        float4 col = asfloat(lts.Load4(a + 64)), r0 = asfloat(lts.Load4(b)), r1 = asfloat(lts.Load4(b + 16)), r2 = asfloat(lts.Load4(b + 32)),
               ax = asfloat(lts.Load4(b + 48));
        if (v0.w > 1.5)
        {
          // a sprite: where the ray meets it between its corners
          float3 x = v1 - v0.xyz, y = v2 - v0.xyz, w = p - v0.xyz;
          float xx = dot(x, x), xy = dot(x, y), yy = dot(y, y), wx = dot(w, x), wy = dot(w, y), de = max(xx * yy - xy * xy, 1e-12);
          float2 st = float2(yy * wx - xy * wy, xx * wy - xy * wx) / de;
          float2 uv = r0.xy + st.x * (r1.xy - r0.xy) + st.y * (r2.xy - r0.xy);
          // (Sat 26 Dec, the flames job: pdz_pt_refl_fx_border_Sat26Dec) the flipbook with Rare's own addressing, across and down.
          // A flame's card is bigger than its picture and Rare reads nothing outside the picture (a clear border); repeating it
          // there filled the card's corners with pieces of flame: the orange squares in the water. 0 = repeated, as before
          uint aw = uint(asfloat(lts.Load(b + 96)) + 0.5);
          float edge = 1.0;
          if (aw != 0u)
          {
            aw -= 1u;
            uint tw, th, td;
            tx.GetDimensions(tw, th, td);
            float2 ts = float2(tw, th), ht = 0.5 / ts;
            uint2 am = uint2(aw & 7u, (aw >> 3) & 7u);
            float2 u1 = float2(am.x == 1u ? 1.0 - abs(1.0 - 2.0 * frac(uv.x * 0.5)) : (am.x & 1u) != 0u ? abs(uv.x) : uv.x,
                               am.y == 1u ? 1.0 - abs(1.0 - 2.0 * frac(uv.y * 0.5)) : (am.y & 1u) != 0u ? abs(uv.y) : uv.y);
            float2 uc = clamp(u1, ht, 1.0 - ht);
            float2 out_by = abs(u1 - uc) * ts; // texels past the outermost texel's centre
            edge = (am.x >= 6u ? saturate(1.0 - out_by.x) : 1.0) * (am.y >= 6u ? saturate(1.0 - out_by.y) : 1.0);
            uv = float2(am.x == 0u ? uv.x : uc.x, am.y == 0u ? uv.y : uc.y);
            if (edge <= 0.0 && (aw & 64u) == 0u)
            {
              continue; // outside the picture: Rare's clear border, nothing to see
            }
          }
          float4 c = tx.SampleLevel(s_wrap, float3(uv, ax.w), 0.0);
          if (edge < 1.0)
          {
            c = lerp((aw & 64u) != 0u ? float4(1.0, 1.0, 1.0, 1.0) : float4(0.0, 0.0, 0.0, 0.0), c, edge);
          }
          // (Tue 22 Dec night, E2: pdz_pt_refl_fx_mask_Tue22Dec) Rare's sprite program: (colour x flipbook) x (1 + c[0].y x (mask - 1)),
          // the mask at the corners' own coordinate. Without it a flame filled its whole square in every reflection
          float mk = asfloat(lts.Load(b + 112));
          if (mk > 0.5)
          {
            float4 mu = asfloat(lts.Load4(b + 64));
            float3 mv = asfloat(lts.Load3(b + 80));
            float2 muv = mu.xy + st.x * (mu.zw - mu.xy) + st.y * (mv.xy - mu.xy);
            uint mw = uint(asfloat(lts.Load(b + 92)) + 0.5); // (Rare's own addressing, across and down: 0 repeat, 1 mirrored repeat, else clamp)
            uint mwx = mw & 7u, mwy = (mw >> 3) & 7u;
            muv = float2(mwx == 0u ? frac(muv.x) : mwx == 1u ? 1.0 - abs(1.0 - 2.0 * frac(muv.x * 0.5)) : muv.x,
                         mwy == 0u ? frac(muv.y) : mwy == 1u ? 1.0 - abs(1.0 - 2.0 * frac(muv.y * 0.5)) : muv.y);
            c *= 1.0 + mv.z * (albedo_tex[NonUniformResourceIndex(uint(mk + 0.5) - 1u)].SampleLevel(s_lin, muv, 0.0).x - 1.0);
          }
          if (v0.w > 2.5)
          {
            FxSmoke(t, max(c.rgb * col.rgb, 0.0), saturate(c.a * col.a));
            continue;
          }
          sum += max(c.rgb * col.rgb, 0.0) * saturate(c.a * col.a) * FxThrough(t);
          continue;
        }
        float3 lamp = asfloat(lts.Load3(a + 80));
        float4 fade = asfloat(lts.Load4(a + 96));
        float3 to = lamp - p;
        float len = max(length(to), 1e-4), f = saturate(len * fade.x + fade.y);
        float4 p1 = float4(p, 1.0);
        float3 q = float3(dot(p1, r0), dot(p1, r1), dot(p1, r2));
        if (v0.w < 0.5)
        {
          f *= saturate(saturate(dot(to / len, ax.xyz)) * fade.z + fade.w); // towards the cone's edge
        }
        else
        {
          // the lamp's pattern, by direction: Rare's cube instruction (T, S and twice the largest axis)
          float3 av = abs(q);
          float3 ts = av.z >= av.x && av.z >= av.y ? float3(-q.y, q.z < 0.0 ? -q.x : q.x, 2.0 * q.z)
                      : av.y >= av.x ? float3(q.y < 0.0 ? -q.z : q.z, q.x, 2.0 * q.y) : float3(-q.y, q.x < 0.0 ? q.z : -q.z, 2.0 * q.x);
          q = float3(ts.yx / (abs(ts.z) > 1e-6 ? ts.z : 1e-6) + col.w, ax.w);
        }
        if (f > 0.0)
        {
          sum += max(tx.SampleLevel(s_wrap, q, 0.0).rgb * col.rgb, 0.0) * f * FxThrough(t);
        }
      }
    }
  }
  // (Sat 5 Dec) the laser tripwires: the game draws a line one pixel wide, at any distance
  float2 lz = asfloat(lts.Load2(at * 128 + 8));
  [loop] for (uint z = 0; z < uint(lz.y + 0.5); ++z)
  {
    uint za = (uint(lz.x + 0.5) + z) * 128u;
    float3 A = asfloat(lts.Load3(za)), e = asfloat(lts.Load3(za + 16)) - A, r0 = O - A;
    float ee = dot(e, e), ed = dot(e, D), er = dot(e, r0), dr = dot(D, r0), den = max(ee - ed * ed, 1e-6);
    float u = saturate((er - ed * dr) / den), t = u * ed - dr;
    if (t > 0.0 && t < far)
    {
      float off = length(O + D * t - A - e * u), half_px = abs(c0.y) * PxUv().y * (length(O) + t);
      sum += asfloat(lts.Load3(za + 32)) * saturate(1.5 - off / max(half_px, 1e-4)) * FxThrough(t);
    }
  }
  float3 o2 = L * FxThrough(1e30) + sum * pf_fx_gain;
  float k2 = 1.0;
  [loop] for (uint i = 0; i < fx_smokes; ++i)
  {
    o2 += fx_smoke[i].rgb * (k2 * pf_fx_gain);
    k2 *= 1.0 - fx_smoke[i].a;
  }
  return o2;
}
// (Sat 5 Dec) The laser tripwires' own light at P: one of them by its share, one point on it. A line has no thickness in the
// game's data: 1 cm, the only number here that is not the game's.
float3 PfLasers(float3 P, float3 N, float3 o, inout uint seed)
{
  uint at = uint(prm.w + 0.5);
  float3 lz = asfloat(lts.Load3(at * 128 + 8)); // the first, how many, whether they give light
  uint first = uint(lz.x + 0.5), n = uint(lz.y + 0.5), pick = 0xFFFFFFFFu;
  if (n == 0u || lz.z < 0.5)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float sum = 0.0, wp = 0.0;
  float4 geo = float4(0.0, 1.0, 0.0, 0.0);
  [loop] for (uint i = 0; i < n; ++i)
  {
    uint a = (first + i) * 128u;
    float3 A = asfloat(lts.Load3(a)), e = asfloat(lts.Load3(a + 16)) - A;
    float len = max(length(e), 1e-3), t0 = dot(P - A, e) / len, D = max(length(P - A - e * (t0 / len)), 0.5);
    float ta = atan(-t0 / D), tb = atan((len - t0) / D);
    float w = PfLum(PfDec(asfloat(lts.Load3(a + 32)))) * max(tb - ta, 0.0) / (3.14159265 * D);
    sum += w;
    if (w > 0.0 && PtRand(seed) * sum < w)
    {
      pick = a;
      wp = w;
      geo = float4(t0 / len, D, ta, tb);
    }
  }
  if (pick == 0xFFFFFFFFu || sum < 2e-4)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float3 A = asfloat(lts.Load3(pick)), e = asfloat(lts.Load3(pick + 16)) - A;
  float th = lerp(geo.z, geo.w, PtRand(seed));
  float3 d = A + e * (geo.x + geo.y * tan(th) / max(length(e), 1e-3)) - o;
  float r = max(length(d), 1e-3), c = dot(N, d) / r;
  if (c <= 0.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float3 L = PfDec(asfloat(lts.Load3(pick + 32))) * (c * cos(th) * (geo.w - geo.z) / (3.14159265 * geo.y) * (sum / wp));
  return L * PfVisMask(o, d / r, r, 0xFD);
}
// (Thu 10 Dec, pdz_pt_laser_seen_Thu10Dec: the lasers' header col.y) A reflection's ray that passes a laser tripwire before what
// it meets sees the beam: its colour, over the share of the ray's footprint the line covers there (the line 1 cm thick, as
// above; the footprint the pixel's spread and the ray's lobe at that distance, never under the line), so a thin line far off
// is not lost between pixels nor made brighter. No light is added anywhere else.
float3 PfLasersSeen(float3 o, float3 d, float t_end, float spread, float cone)
{
  uint at = uint(prm.w + 0.5);
  float3 lz = asfloat(lts.Load3(at * 128 + 8));
  uint first = uint(lz.x + 0.5), n = uint(lz.y + 0.5);
  if (n == 0u || lz.z < 0.5 || asfloat(lts.Load(at * 128 + 20)) < 0.5)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float3 S = float3(0.0, 0.0, 0.0);
  float tm = min(t_end, 1e5);
  [loop] for (uint i = 0; i < n; ++i)
  {
    uint a = (first + i) * 128u;
    float3 A = asfloat(lts.Load3(a)), e = asfloat(lts.Load3(a + 16)) - A;
    float3 w0 = o - A;
    float b = dot(d, e), c = max(dot(e, e), 1e-6), dd = dot(d, w0), ee = dot(e, w0), den = c - b * b;
    float u = den > 1e-6 * c ? saturate((ee - b * dd) / den) : 0.0;
    float sr = clamp(dot(A + e * u - o, d), 0.0, tm);
    u = saturate(dot(o + d * sr - A, e) / c);
    sr = clamp(dot(A + e * u - o, d), 0.0, tm);
    float dist = length(o + d * sr - (A + e * u));
    float re = max(0.5, sr * (0.5 * spread + cone));
    if (sr > 1.0 && dist < re)
    {
      S += PfDec(asfloat(lts.Load3(a + 32))) * (0.5 / re);
    }
  }
  return S;
}
// The light arriving at P (normal N) from every direction but straight from the lights: the sky through rays that
// leave the scene and the light coming back from the surfaces around, over `bounces` bounces.
// o: where the first ray starts (Sat 5 Dec: the caller's own checked start. It used to work out another one here, which could
// lie behind the next wall beside an edge and bring in the sunlit outside: the glowing outlines in the Bridge)
// (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA's SHaRC radiance cache: paths, and rough reflections, end into it.
// The programs that use it are compiled at build time with PDZ_SHARC (offline/sharc_glue_Mon07Dec.hlsli joins NVIDIA's headers);
// the programs compiled in the game have no cache (the switch off: exactly the code before).
#if defined(PDZ_SHARC)
#include "sharc_glue_Mon07Dec.hlsli"
#else
bool PfCacheOn() { return false; }
int PfShTest() { return 0; }
bool PfShPlain() { return false; }
bool PfCacheGet(float3 P, float3 N, float t, float3 glow, float3 alb, inout uint seed, out float3 R)
{
  R = float3(0.0, 0.0, 0.0);
  return false;
}
#endif
// (Mon 7 Dec, TRACK B, steps 4 and 5: pdz_pt_glow_objects_Mon07Dec, pdz_pt_light_areas_Mon07Dec) ONE LIGHT PER GLOWING OBJECT.
// The static scene's glowing pieces, split into objects on the CPU (native_pt_glow_objects_Mon07Dec.h has the buffer's
// layout): an object is a strip, a sign, a group of far windows. trb.z: its lights are on; trb.w: each area of the level
// has its own list of the objects that matter there. pf_objs: the pass's own word (the trace: not for the first-person gun)
ByteAddressBuffer gobj : register(t26);
static bool pf_objs = true;
static uint pf_obj_pick = 0xFFFFFFFFu; // (testing, view 28) the object the last PfGlowObj kept
static bool pf_obj_first = false;      // (testing) the call for the surface seen first
uint PfObjTest() { return trb.z > 1.5 ? uint(trb.z + 0.5) - 1u : 0u; } // (testing: pdz_pt_glow_objects_test_Mon07Dec)
bool PfObjOn() { return trb.z > 0.5 && pf_objs; }
// is this geometry one of the objects' pieces? Its glow is then the objects' light: a path that meets it takes none
bool PfObjListed(uint gi)
{
  if (!PfObjOn() || gi >= gobj.Load(8))
  {
    return false;
  }
  return ((gobj.Load(gobj.Load(4) + (gi >> 5) * 4) >> (gi & 31u)) & 1u) != 0u;
}
// a triangle of an object by area (u: 0..1)
uint PfObjTriangle(uint tri_off, uint first, uint count, float u)
{
  uint lo = 0, hi = count - 1u;
  [loop] while (lo < hi)
  {
    uint mid = (lo + hi) >> 1;
    if (asfloat(gobj.Load(tri_off + (first + mid) * 8 + 4)) > u)
    {
      hi = mid;
    }
    else
    {
      lo = mid + 1;
    }
  }
  return gobj.Load(tri_off + (first + lo) * 8);
}
// (step 5) the area of P (view space) and its list: the finest of the camera's grids that holds P. False: no lists, P
// outside them all, or an empty list (the pick is then from the whole level's objects)
bool PfObjArea(float3 P, out uint first, out uint count)
{
  first = 0;
  count = 0;
  uint lv_off = gobj.Load(20);
  if (trb.w < 0.5 || lv_off == 0u)
  {
    return false;
  }
  float3 v = P - float3(w2v[0].w, w2v[1].w, w2v[2].w);
  float3 pw = w2v[0].xyz * v.x + w2v[1].xyz * v.y + w2v[2].xyz * v.z;
  uint grids = gobj.Load(32), cell_off = gobj.Load(36);
  [loop] for (uint g = 0u; g < grids; ++g)
  {
    float4 og = asfloat(gobj.Load4(lv_off + g * 32u));
    uint4 dm = gobj.Load4(lv_off + g * 32u + 16u);
    float3 cf = (pw - og.xyz) * og.w;
    if (all(cf >= float3(0.0, 0.0, 0.0)) && all(cf < float3(dm.xyz)))
    {
      uint3 ci = uint3(cf);
      uint2 fc = gobj.Load2(cell_off + (dm.w + (ci.z * dm.y + ci.y) * dm.x + ci.x) * 8u);
      first = fc.x;
      count = fc.y;
      return count != 0u;
    }
  }
  return false;
}
// an object for a surface: from its area's list seven times in eight and from the whole level's objects (by their light)
// once in eight, so no object is ever left out; without a list always from the level's. um decides which, u picks.
// po: the density of that object under the two picks together
uint PfObjPick(bool area, uint first, uint count, float um, float u, out float po)
{
  uint n = gobj.Load(0), obj_off = gobj.Load(12), idx_off = gobj.Load(24), gcdf_off = gobj.Load(28);
  bool level = !area || um < 0.125;
  uint lo = 0, hi = (level ? n : count) - 1u;
  [loop] while (lo < hi)
  {
    uint mid = (lo + hi) >> 1;
    float cd = level ? asfloat(gobj.Load(gcdf_off + mid * 4u)) : asfloat(gobj.Load(idx_off + (first + mid) * 8u + 4u));
    if (cd > u)
    {
      hi = mid;
    }
    else
    {
      lo = mid + 1u;
    }
  }
  uint oi = lo;
  float pa = 0.0;
  if (!level)
  {
    uint2 e = gobj.Load2(idx_off + (first + lo) * 8u);
    oi = e.x;
    pa = asfloat(e.y) - (lo > 0u ? asfloat(gobj.Load(idx_off + (first + lo - 1u) * 8u + 4u)) : 0.0);
  }
  else if (area)
  {
    // (its share of the area's list, if it is in it)
    float before = 0.0;
    [loop] for (uint k = 0u; k < count; ++k)
    {
      uint2 e = gobj.Load2(idx_off + (first + k) * 8u);
      if (e.x == oi)
      {
        pa = asfloat(e.y) - before;
        break;
      }
      before = asfloat(e.y);
    }
  }
  float pl = asfloat(gobj.Load(obj_off + oi * 48u + 28u));
  po = area ? 0.875 * pa + 0.125 * pl : pl;
  return oi;
}
// the glowing objects' light at o (surface P, normal N): `cands` candidates (an object from the area's list, or from the whole
// level's by brightness; a triangle of it by area; a point on that), one kept by its unshadowed light there, one shadow ray.
// An object's glow: Rare's glow colour for its piece (this frame's) x the measured mean of its glow map. Not yet times the
// bounced light's strength (pad[0].x: the callers that add it to direct light do that)
float3 PfGlowObj(float3 P, float3 N, float3 o, inout uint seed, int cands)
{
  if (!PfObjOn())
  {
    return float3(0.0, 0.0, 0.0);
  }
  uint test = PfObjTest();
  if ((test & 4u) != 0u && !pf_obj_first)
  {
    return float3(0.0, 0.0, 0.0);
  }
  if ((test & 2u) != 0u)
  {
    cands = 1;
  }
  uint n = gobj.Load(0);
  if (n == 0u)
  {
    return float3(0.0, 0.0, 0.0);
  }
  uint obj_off = gobj.Load(12), tri_off = gobj.Load(16);
  uint first = 0, count = 0;
  bool area = PfObjArea(P, first, count);
  float3 yw = float3(0.0, 0.0, 1.0), yle = float3(0.0, 0.0, 0.0);
  float yd = 0.0, ycs = 0.0, ycx = 0.0, yph = 0.0, wsum = 0.0;
  uint ygi = 0xFFFFFFFFu;
  pf_obj_pick = 0xFFFFFFFFu;
  [loop] for (int c = 0; c < cands; ++c)
  {
    float po = 0.0;
    float um = PtRand(seed);
    uint oi = PfObjPick(area, first, count, um, PtRand(seed), po);
    uint ob = obj_off + oi * 48u;
    float oa = asfloat(gobj.Load(ob + 12u));
    uint3 og = gobj.Load3(ob + 16u); // geometry, first triangle, triangles
    float3 le = PfDec(asfloat(mats.Load3(og.x * 96 + 20)) * sgi.w) * asfloat(gobj.Load3(ob + 32u));
    float ll = PfLum(le);
    float r0 = PtRand(seed), r1 = sqrt(PtRand(seed)), r2 = PtRand(seed);
    if (po <= 0.0 || ll <= 0.0 || oa <= 0.0 || og.z == 0u)
    {
      continue;
    }
    uint prim = PfObjTriangle(tri_off, og.y, og.z, r0);
    float3 A, B, C;
    PfTriangleAt(og.x, prim, A, B, C);
    float3 x = A + (B - A) * (r1 * (1.0 - r2)) + (C - A) * (r1 * r2);
    float3 nx = cross(B - A, C - A);
    float a2 = length(nx);
    float3 dv = x - o;
    float d2 = dot(dv, dv);
    if (a2 <= 1e-6 || d2 < 1.0)
    {
      continue;
    }
    float d = sqrt(d2);
    float3 w = dv / d;
    float cs = dot(N, w), cx = abs(dot(nx / a2, w));
    if (cs <= 0.0 || cx <= 0.0 || ((test & 8u) != 0u && d > 3000.0))
    {
      continue;
    }
    float ph = ll * cs * cx / d2;
    float wj = ph * oa / po; // (the point's density: the object's share / its area)
    wsum += wj;
    if (PtRand(seed) * wsum < wj)
    {
      yw = w;
      yd = d;
      ycs = cs;
      ycx = cx;
      yph = ph;
      yle = le;
      ygi = og.x;
      pf_obj_pick = oi;
    }
  }
  if (wsum <= 0.0 || yph <= 0.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float3 f = yle * ycs * ycx / (3.14159265 * yd * yd);
  if ((test & 16u) != 0u)
  {
    return f * 1e-12;
  }
  if ((test & 1u) != 0u)
  {
    return f * (wsum / (float(cands) * yph));
  }
  if ((test & 64u) != 0u)
  {
    // (testing, the Datacore question) the light counts only if a ray sent the way a bounce ray goes (the nearest surface,
    // glow cards and all) really lands on the picked piece at the picked point's distance
    RayDesc tr;
    tr.Origin = o;
    tr.Direction = yw;
    tr.TMin = 0.0;
    tr.TMax = yd + 5.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> tq;
    tq.TraceRayInline(tlas, 0, 0xFD, tr);
    PT_PROCEED_GLOW(tq, 150.0);
    bool lands = tq.CommittedStatus() == COMMITTED_TRIANGLE_HIT && (tq.CommittedInstanceID() + tq.CommittedGeometryIndex()) == ygi &&
                 abs(tq.CommittedRayT() - yd) < 2.0 + 0.01 * yd;
    return lands ? f * (wsum / (float(cands) * yph)) : float3(0.0, 0.0, 0.0);
  }
  return f * (wsum / (float(cands) * yph)) * PfVis(o, yw, max(yd - 1.0, 0.0));
}
// ================================================================================================================
// (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) THE NEE CACHE: a world-space grid of cells that LEARNS which of Rare's
// glowing triangles matter in each cell, and aims one shadow ray a pixel at one of them (the tester, 21:30: "copy Remix's NEE
// cache"). This section (and kPfNeeUpdate, the cells' update pass) is ADAPTED FROM NVIDIA RTX REMIX (dxvk-remix):
// src/dxvk/shaders/rtx/algorithm/nee_cache.h, nee_cache_light.slangh, pass/nee_cache/update_nee_cache.comp.slang and
// pass/integrate/integrate_nee.comp.slang. Remix's licence (MIT) for that code:
//
//   Copyright (c) 2023-2026, NVIDIA CORPORATION. All rights reserved.
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
//   to permit persons to whom the Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions of
//   the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
//   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
//   TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
//   SOFTWARE.
//
// What is Remix's and what is changed for this renderer:
//  - the cells: Remix's hashed grid (32 x 32 x 32 = 32768 cells; a cell's size grows with its distance to the camera, e
//    times per level, `resolution` cells to a level's distance; no cells finer than those at `minRange`), its jitter of
//    the looked-up place (how neighbouring cells share what they learnt) and its numbers (minRange 400, resolution 8);
//  - a cell's memory: at most 15 runs of neighbouring triangles ("candidates"), each with how much light it has brought;
//  - learning: every find is noted in the cell's 32 "task" slots (which triangle, how much light; atomic max / add, as
//    Remix), by the bounce ray that happens to meet a glowing triangle and by the cache's own successful picks;
//  - the update (kPfNeeUpdate, once a frame): old amounts fade by the learning rate 0.02, the frame's finds are added,
//    neighbouring triangles are joined into runs, the 15 largest are kept, those under 1 % dropped;
//  - the pick: a run by its share of the cell's light, a triangle of it (5 % of the time a triangle just outside the run:
//    Remix's "triangle exploration"), a point on it, one shadow ray; weighed against the bounce ray that could have
//    found the same point (multiple importance sampling, as Remix), so the light is the same on average with or without;
//  - CHANGED: Remix's update is a compute pass with shared memory; here one pixel of a small target does a whole cell.
//    Remix keeps 16 ready-made sample points a cell; here the point is made at the pixel (Remix's own unoptimised
//    path, same result on average). Triangles are numbered through the glow list (t23: a piece's first number follows
//    the list), static level pieces only. Remix has a level-wide fallback for its lamps only (10 % of picks uniform,
//    all of them while a cell knows nothing); the same rule is used here for the triangles, with the glow list's
//    brightness x triangles pick as the level-wide one, so a cell that knows nothing yet is no worse than
//    pdz_pt_glow_lights_Sun06Dec with one candidate.
// nee: x = 1 + 2 x test bits when the cache is live for this pass (bits: 1 no exploration, 2 no sharing between cells, 4 no
// level-wide picks, 8 the bounce's finds are not noted, 16 the cache's own finds are not noted, 32 = empty the cells (the
// update pass)); y minRange (cm); z resolution; w a frame number.
RWByteAddressBuffer nee_cell : register(u10); // a cell: 16 x 8 bytes: (count, total), then 15 x (first triangle | run << 27, amount)
RWByteAddressBuffer nee_task : register(u11); // a cell: 32 x 8 bytes: (triangle | size class << 28, amount), this frame's finds
#define NEE_CELLS 32768u
#define NEE_CANDIDATES 15u
#define NEE_TASKS 32u
#define NEE_ID_MASK 0x07FFFFFFu
#define NEE_RUN_MAX 31u
#define NEE_UNIFORM 0.1          // Remix: uniformSamplingProbability
#define NEE_EXPLORE 0.05         // Remix: triangleExplorationProbability
#define NEE_EXPLORE_RATIO 0.1    // Remix: triangleExplorationRangeRatio
#define NEE_EXPLORE_MAX 20       // Remix: triangleExplorationMaxRange
#define NEE_LIGHT_UNIT 100.0     // our light is about a hundredth of Remix's numbers: amounts are noted x this, then Remix's steps
static int pf_nee_cell = -1;  // the cell of the surface the path starts on (set by the trace pass; -1: no cache for this path)
static uint pf_nee_feed = 0u; // the cell its finds are noted in (another jitter: a neighbour, most of the time)
static bool pf_nee_quiet = false;    // nothing is noted (the noise measurement's own traces)
static bool pf_nee_pick_note = true; // the cache's own finds are noted for this pixel (Remix: one pixel in four)
bool PfNeeOn() { return nee.x > 0.5; }
bool PfNeeBit(uint b) { return ((uint(nee.x + 0.5) >> 1) & b) != 0u; }
// (Tue 8 Dec, TRACK B: pdz_pt_reference_refl_Tue08Dec, the reference only) rf2.x + 32: the reflections are traced as Ray
// Reconstruction gets them (PfDbgZ 0: no sparkle mask, the gloss's own lobe); + 64: the reference's adding-up is plain
float PfDbgZ() { return (uint(rf2.x + 0.5) & 32u) != 0u ? 0.0 : dbg.z; }
bool PfRefPlain() { return (uint(rf2.x + 0.5) & 64u) != 0u; }
// (Tue 8 Dec, TRACK B, testing: pdz_pt_cost_test_Tue08Dec) parts of a pass left out to measure them (rf2.x from 128 up)
bool PfCostBit(uint b) { return PF_TEST && ((uint(rf2.x + 0.5) >> 8) & b) != 0u; }
// (pdz_pt_reference_refl_Tue08Dec + 4: rf2.x + 128) the reference's reflections are added up as light: the samples are kept
// screen-coded (PfEnc), and the mean of coded values is darker than the coded mean of the light, the more so the noisier
bool PfRefLight() { return (uint(rf2.x + 0.5) & 128u) != 0u; }
// (Tue 8 Dec, TRACK B: pdz_pt_eye_ray_short_Tue08Dec, rf2.x + 16384) a pass's own eye ray, which finds the material of the
// surface the picture shows at a pixel (len cm away by the picture's depth; a hit counts within 0.02 len + 5 cm of it), starts
// just in front of that surface, not at the eye: nothing in front of it is visited (see-through and cut-out pieces on the way
// cost a material and a texture read each, and a nearer hit was thrown away anyway)
float PfEyeStart(float len)
{
  return (uint(rf2.x + 0.5) & 16384u) != 0u ? max(len - PfEyeWin(len), 1.0) : 1.0; // (Sat 26 Dec: PfEyeWin, the level's rounding in it)
}
uint PfNeeHash(uint x)
{
  x = ((x >> 16) ^ x) * 0x45d9f3bu;
  x = ((x >> 16) ^ x) * 0x45d9f3bu;
  return (x >> 16) ^ x;
}
// a view-space point in the level's own space (the cells stay where they are as the camera turns)
float3 PfNeeWorld(float3 p)
{
  float3 v = p - float3(w2v[0].w, w2v[1].w, w2v[2].w);
  return w2v[0].xyz * v.x + w2v[1].xyz * v.y + w2v[2].xyz * v.z;
}
// Remix's NEECache.getSpatialHashValue / computeLogGridPos (base e): the cell of a view-space point. jitter: 32 random
// bits (0: none): the level and the place are shifted a little, so a pixel reads, and feeds, its neighbours' cells too
uint PfNeeCellOf(float3 P, uint jitter)
{
  float3 pw = PfNeeWorld(P);
  float dist = max(nee.y, length(P)); // (view space: the distance to the camera)
  float lr = 0.0;
  if (jitter != 0u)
  {
    lr = float(jitter & 0x7Fu) / 127.0;
    lr = lr * lr * 0.5;
    if (jitter & 0x80u)
    {
      lr = -lr;
    }
  }
  int lvl = max(int(floor(log(max(dist, 1e-30)) + lr)), -127);
  float voxel = exp(float(lvl)) / max(nee.z, 1.0);
  if (jitter != 0u)
  {
    float3 u = float3(float((jitter >> 8) & 0xFFu), float((jitter >> 16) & 0xFFu), float((jitter >> 24) & 0xFFu)) / 255.0;
    pw += (u - 0.5) * (dist / max(nee.z, 1.0));
  }
  int3 gp = int3(floor((pw + 1.6180339887) / voxel));
  uint k0 = ((uint(gp.x) & 0xFFFFu) << 16) | (uint(gp.y) & 0xFFFFu);
  uint k1 = ((uint(gp.z) & 0xFFFFu) << 16) | ((uint(lvl + 127) & 0xFFu) << 8);
  return (PfNeeHash(k0) ^ PfNeeHash(k1)) & (NEE_CELLS - 1u);
}
// the glow list (t23): a count, the triangles of all its pieces; a piece 16 bytes (geometry, triangles, the running share of
// brightness x triangles, brightness); then each piece's first triangle number
uint PfNeeFirst(uint piece) { return glows.Load(16 + glows.Load(0) * 16 + piece * 4); }
// the piece (its place in the list) of a geometry, -1: not a listed piece
int PfNeePieceOf(uint gi)
{
  uint n = glows.Load(0), lo = 0, hi = n;
  [loop] while (lo < hi)
  {
    uint mid = (lo + hi) >> 1;
    uint g = glows.Load(16 + mid * 16);
    if (g == gi)
    {
      return int(mid);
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
  return -1;
}
// the piece a triangle number lies in
uint PfNeePieceOfId(uint id)
{
  uint n = glows.Load(0), lo = 0, hi = n - 1u;
  uint at = 16 + n * 16;
  [loop] while (lo < hi)
  {
    uint mid = (lo + hi + 1u) >> 1;
    if (glows.Load(at + mid * 4) <= id)
    {
      lo = mid;
    }
    else
    {
      hi = mid - 1u;
    }
  }
  return lo;
}
// how often the level-wide pick takes one triangle of this piece
float PfNeeWidePdf(uint piece)
{
  uint4 e = glows.Load4(16 + piece * 16);
  float pg = asfloat(e.z) - (piece > 0u ? asfloat(glows.Load(16 + (piece - 1u) * 16 + 8)) : 0.0);
  return e.y > 0u ? max(pg, 0.0) / float(e.y) : 0.0;
}
// Remix's NEECell.searchCandidate: how often the cell's pick takes this triangle (0: the cell does not know it)
float PfNeeCellPdf(uint cell, uint id)
{
  uint base = cell * 128u;
  uint2 hd = nee_cell.Load2(base);
  uint count = min(hd.x, NEE_CANDIDATES);
  if (count == 0u || hd.y == 0u)
  {
    return 0.0;
  }
  [loop] for (uint i = 0u; i < count; ++i)
  {
    uint2 e = nee_cell.Load2(base + 8u + i * 8u);
    uint first = e.x & NEE_ID_MASK, run = max(e.x >> 27, 1u);
    if (id >= first && id < first + run)
    {
      return float(e.y) / float(hd.y) / float(run);
    }
  }
  return 0.0;
}
// the share of picks that go level-wide (Remix: all of them while the cell knows nothing)
float PfNeeWideShare(uint cell)
{
  uint2 hd = nee_cell.Load2(cell * 128u);
  bool knows = hd.x > 0u && hd.y > 0u;
  return PfNeeBit(4u) ? (knows ? 0.0 : -1.0) : (knows ? NEE_UNIFORM : 1.0); // (-1: nothing can be picked)
}
// Remix's NEECell.insertSlotTask: a find is noted in one of the cell's 32 slots (the larger find keeps the slot's name, the
// amounts add up; the update pass reads and empties them)
void PfNeeNote(uint cell, uint id, float amount, inout uint seed)
{
  if (id > NEE_ID_MASK || pf_nee_quiet)
  {
    return;
  }
  float q = amount * NEE_LIGHT_UNIT;
  int qi = int(clamp(q, 0.0, 1000.0) / 0.01 + PtRand(seed));
  if (qi <= 0)
  {
    return;
  }
  uint qs = uint(min(q, 50.0) / 0.001);
  uint cls = qs == 0u ? 0u : min(uint(firstbithigh(qs)), 15u); // (the find's size class: the larger find names the slot)
  uint a = cell * 256u + (PfNeeHash(id + uint(nee.w)) & (NEE_TASKS - 1u)) * 8u;
  uint was;
  nee_task.InterlockedMax(a, id | (cls << 28), was);
  nee_task.InterlockedAdd(a + 4u, uint(qi), was);
}
// The bounce ray from the path's first surface met a listed glowing triangle (gi, prim) t away along d, cs its cosine at
// the surface: the find is noted, and the answer is how much of its glow the bounce keeps (the cache's own pick brings the
// rest: Remix's calculateBRDFSampleMISWeight). 1 for a piece the cache does not serve.
float PfNeeBounceShare(uint gi, uint prim, float3 d, float t, float cs, float3 glow, inout uint seed)
{
  int piece = PfNeePieceOf(gi);
  if (piece < 0 || pf_nee_cell < 0)
  {
    return 1.0;
  }
  uint id = PfNeeFirst(uint(piece)) + prim;
  if (!PfNeeBit(8u))
  {
    PfNeeNote(pf_nee_feed, id, PfLum(glow), seed);
  }
  float3 A, B, C;
  PfTriangleAt(gi, prim, A, B, C);
  float3 nx = cross(B - A, C - A);
  float a2 = length(nx);
  float cx = a2 > 1e-6 ? abs(dot(nx / a2, d)) : 0.0;
  float wide = PfNeeWideShare(uint(pf_nee_cell));
  if (a2 <= 1e-6 || cx <= 1e-4 || wide < 0.0)
  {
    return 1.0;
  }
  float psel = (1.0 - wide) * PfNeeCellPdf(uint(pf_nee_cell), id) + wide * PfNeeWidePdf(uint(piece));
  float pn = psel / (0.5 * a2) * t * t / cx; // the cache's pick of this point, per solid angle
  float pb = max(cs, 0.0) / 3.14159265;      // the bounce's own
  return pb / max(pb + pn, 1e-30);
}
// The cache's pick for the surface at P (normal N, rays start at o): one glowing triangle by the cell's memory (or
// level-wide), a point on it, Rare's glow map read there, one shadow ray. The same quantity as PfIndirect's first bounce
// brings from a glowing surface (its glow x the cosine share), weighed against that bounce
float3 PfNeeLight(float3 P, float3 N, float3 o, inout uint seed)
{
  uint n = glows.Load(0);
  if (n == 0u || pf_nee_cell < 0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  uint cell = uint(pf_nee_cell), base = cell * 128u;
  float wide = PfNeeWideShare(cell);
  if (wide < 0.0 || PfNeeBit(512u)) // (512: testing, Tue 8 Dec: no pick at all)
  {
    return float3(0.0, 0.0, 0.0);
  }
  uint piece = 0u, prim = 0u, id = 0u;
  float pc = 0.0; // how often the cell's pick takes this triangle
  bool by_cell = PtRand(seed) >= wide, found = false; // (found: a triangle the cell itself has noted)
  if (!by_cell)
  {
    // level-wide: a piece by brightness x triangles, a triangle of it
    float u = PtRand(seed);
    uint lo = 0, hi = n - 1u;
    [loop] while (lo < hi)
    {
      uint mid = (lo + hi) >> 1;
      if (asfloat(glows.Load(16 + mid * 16 + 8)) > u)
      {
        hi = mid;
      }
      else
      {
        lo = mid + 1;
      }
    }
    piece = lo;
    uint tris = glows.Load(16 + piece * 16 + 4);
    prim = min(uint(PtRand(seed) * float(tris)), tris - 1u);
    id = PfNeeFirst(piece) + prim;
    pc = PfNeeCellPdf(cell, id);
  }
  else
  {
    // Remix's NEECell.sampleCandidate: a run by its share of the cell's light
    uint2 hd = nee_cell.Load2(base);
    uint count = min(hd.x, NEE_CANDIDATES);
    float u = PtRand(seed) * float(hd.y), acc = 0.0;
    uint2 e = uint2(0u, 0u);
    [loop] for (uint i = 0u; i < count; ++i)
    {
      e = nee_cell.Load2(base + 8u + i * 8u);
      acc += float(e.y);
      if (u <= acc)
      {
        break;
      }
    }
    uint first = e.x & NEE_ID_MASK, run = max(e.x >> 27, 1u);
    piece = PfNeePieceOfId(first);
    uint pf0 = PfNeeFirst(piece);
    int tris = int(glows.Load(16 + piece * 16 + 4));
    int tri = int(first - pf0);
    pc = float(e.y) / float(hd.y) / float(run);
    // Remix's calculateLightSampleFromCandidate: a triangle of the run; now and then one just outside it (it counts with the
    // run's own share, as in Remix: "slightly biased", by its own note)
    float z = PtRand(seed);
    if (!PfNeeBit(1u) && z < NEE_EXPLORE && run < NEE_RUN_MAX)
    {
      int gab = int(NEE_EXPLORE_RATIO * float(tris));
      float r = z / NEE_EXPLORE;
      if (r < 0.5)
      {
        tri = max(tri - min(NEE_EXPLORE_MAX, int((r / 0.5) * float(gab)) + 1), 0);
      }
      else
      {
        tri = min(tri + min(NEE_EXPLORE_MAX, int(((r - 0.5) / 0.5) * float(gab)) + 1), tris - 1);
      }
    }
    else
    {
      z = PfNeeBit(1u) ? z : (z - NEE_EXPLORE) / (1.0 - NEE_EXPLORE);
      found = true;
      tri += int(float(run) * z);
    }
    prim = uint(clamp(tri, 0, tris - 1));
    id = pf0 + prim;
  }
  float psel = (1.0 - wide) * pc + wide * PfNeeWidePdf(piece);
  uint gi = glows.Load(16 + piece * 16);
  float3 A, B, C;
  PfTriangleAt(gi, prim, A, B, C);
  float r1 = sqrt(PtRand(seed)), r2 = PtRand(seed);
  float2 bc = float2(r1 * (1.0 - r2), r1 * r2);
  float3 x = A + (B - A) * bc.x + (C - A) * bc.y;
  float3 nx = cross(B - A, C - A);
  float a2 = length(nx);
  float3 dv = x - o;
  float d2 = dot(dv, dv);
  if (a2 <= 1e-6 || psel <= 0.0 || d2 < 1.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float d = sqrt(d2);
  float3 w = dv / d;
  float cs = dot(N, w), cx = abs(dot(nx / a2, w));
  if (cs <= 0.0 || cx <= 1e-4)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float3 le = PfDec(float3(1.0, 1.0, 1.0) * sgi.w); // (testing, 256: the triangle's surface is not read)
  if (!PfNeeBit(256u))
  {
    PtHit h = PtSurface(o, w, d, gi, prim, bc, 0.002);
    // (the bounce's own rules for a glowing surface: a lamp's shade is that lamp's light, a piece the tables say only shows)
    // (testing, 128: the two rule checks left out)
    if (!(h.flags & 16u) || (!PfNeeBit(128u) && !(found && PfNeeBit(1024u)) && (PfCardOnLamp(h.P) || (PfGlowUnlitRule() && PfRareLitAt(h.P)))) ||
        PfSeenOnly(gi, h.P))
    {
      return float3(0.0, 0.0, 0.0);
    }
    le = PfDec(h.emissive * sgi.w);
  }
  float pn = psel / (0.5 * a2) * d2 / cx; // this point's pick, per solid angle
  float pb = cs / 3.14159265;             // the bounce ray's chance of the same direction
  float3 f = le * pb / (pn + pb);         // = le x (cosine share) / pn x the pick's weight pn / (pn + pb)
  if (PfLum(f) <= 0.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  if (!PfNeeBit(64u)) // (testing, 64: no shadow ray)
  {
    f *= PfVis(o, w, max(d - 1.0, 0.0));
  }
  if (!PfNeeBit(16u) && pf_nee_pick_note && PfLum(f) > 0.0)
  {
    PfNeeNote(pf_nee_feed, id, PfLum(f), seed);
  }
  return f * pad[0].x;
}
// (end of the section adapted from RTX Remix)
// ================================================================================================================
// (Tue 8 Dec, TRACK B: pdz_pt_sharc_key_normal_Tue08Dec, rf2.y) the normal the SHaRC cache's key is made with: the triangle's
// own (RTX Remix: surfaceInteraction.geometryNormal, for the update and for the query; MIT, see the NEE cache's notice).
// The key holds the signs of the normal's three parts: a bump map's or a smooth model's normal on a flat floor tips two
// of them either way, and three askings in four went to a key that is never filled.
float3 PfKeyN(PtHit h) { return rf2.y > 0.5 ? h.Ng : h.N; }
// (Sat 12 Dec, PERFORMANCE: pdz_pt_cache_lite_Sat12Dec, rf2.y 3) A ray that ends into the SHaRC cache needs nothing of the surface
// it met but the place, the triangle's own normal (the cache's key: PfKeyN with pdz_pt_sharc_key_normal_Tue08Dec) and the material
// record's flags. So the cache is asked BEFORE the surface's material is worked out (PtSurface: its colour, bump, gloss and
// reflection textures), and a ray the cache answers never works it out. The cache's answer and the random numbers used are the
// same as before, so the picture is the same; only the work is less. Not for a glow card or a glowing piece (their light is the
// material's), not with the cache's testing switches or its colour division (pdz_pt_sharc_demod_Fri11Dec needs the colour).
bool PfLite() { return rf2.y > 2.5 && PfCacheOn() && PfShTest() == 0 && PfShPlain(); }
// (exactly PtSurface's h.Ng: the hit triangle's own normal, facing the ray)
float3 PtGeomN(uint gi, uint prim, float3 D)
{
  uint gf = geo.Load(gi * 4);
  float3 A, B, C;
  if (gf & 0x80000000u)
  {
    uint v0 = (gf & 0x7FFFFFFFu) + prim * 3;
    float3 wa = asfloat(svtx.Load3(v0 * 20)), wb = asfloat(svtx.Load3(v0 * 20 + 20)), wc = asfloat(svtx.Load3(v0 * 20 + 40));
    A = float3(dot(w2v[0].xyz, wa) + w2v[0].w, dot(w2v[1].xyz, wa) + w2v[1].w, dot(w2v[2].xyz, wa) + w2v[2].w);
    B = float3(dot(w2v[0].xyz, wb) + w2v[0].w, dot(w2v[1].xyz, wb) + w2v[1].w, dot(w2v[2].xyz, wb) + w2v[2].w);
    C = float3(dot(w2v[0].xyz, wc) + w2v[0].w, dot(w2v[1].xyz, wc) + w2v[1].w, dot(w2v[2].xyz, wc) + w2v[2].w);
  }
  else
  {
    uint v0 = gf + prim * 3;
    A = DynPos(asfloat(vtx.Load3(v0 * 12)));
    B = DynPos(asfloat(vtx.Load3(v0 * 12 + 12)));
    C = DynPos(asfloat(vtx.Load3(v0 * 12 + 24)));
  }
  float3 n = cross(B - A, C - A);
  float3 N = n / max(length(n), 1e-12);
  return dot(N, D) > 0.0 ? -N : N;
}
// (Fri 11 Dec, features, TESTING: pdz_pt_sharc_test_Fri11Dec) the one source of bounced light the test keeps (PfPart's numbers:
// 1 the sky, 3 the sun, 4 the lamps; 0 = all)
int PfShSrc() { int t = PfShTest(); return t == 4 || t == 7 ? 1 : t == 5 || t == 8 ? 3 : t == 6 || t == 9 ? 4 : 0; }
bool PfShSrcIs(int s) { int v = PfShSrc(); return v == 0 || v == s; }
// (Thu 17 Dec, item 2: pdz_pt_rare_ambient_Thu17Dec, wed.w bit 4; off = 0) Rare's even light at the surface seen: its sky / ground colour
// times its baked mask. Only where the surface's own bounce ray meets the level: one that leaves it has the traced sky
static float3 pf_even = float3(0.0, 0.0, 0.0);
// (Fri 18 Dec, pdz_pt_bounce_rare_level_Fri18Dec) THE BOUNCED LIGHT'S LEVEL, PLACE BY PLACE, FROM RARE'S DATA. Rare lit its shaded
// places with an even light of its own (its sky / ground colour times its painted mask, the shadow side of its sun, its fill
// lights): how much bounced light its artists gave each place. The traced bounce of Rare's lamps came out several times
// stronger than that in some places (the Facility's cavern, the Mansion's path) and filled the darks. Here the level's own
// space is a grid of 2 m places (by the way the surface faces); each learns, from the picture's own points, the mean of Rare's
// even light and the mean of the traced bounced light there, and the bounce is scaled so that its MEAN in a place is no more
// than Rare's. Its shape, colour and shadows stay the traced ones; where the trace gives less than Rare, nothing changes; the
// light of glowing surfaces met by the first ray is direct light and is left alone. Each colour is held to Rare's by as much as
// the brightness is (the tester, Thu 17 Dec 21:49: "the snow must go blue-dark, not grey"): where nothing is taken off, the traced
// colour stays whole. It only ever takes light away: none of Rare's even light is added
// u12: 131072 places of 32 bytes (check, samples, Rare's sum rgb, the traced sum rgb; whole numbers, 2^15 = light 1), then the level's own
RWByteAddressBuffer plc : register(u12);
#define PLC_SLOTS 131072u
#define PLC_CAP 8192u
// (Tue 22 Dec, item 2a: pdz_pt_bounce_even_specks_Tue22Dec, fri.y bits 9-11 = n) THE ROCK UNDER THE MANSION'S SNOW CAPS (marks 539 / 540).
// A dark place's bounced light comes, with one path a pixel, partly as a few samples many times the place's level (the ray that
// happens to meet a lamp-lit patch far off). Ray Reconstruction takes such samples for specks and the place loses that light.
// Here a sample counts at most 2^n times its place's own traced mean, and what is cut off is not dropped: each place also learns
// the mean of its samples as limited (PLC_LO: 12 bytes a place, after the places), and the difference of the two means (the mean
// of the light cut off) is given back to every sample of the place. The place's mean stays what it was; only how it is shared
// out between the pixels changes: evenly, as light that comes from far off falls. 0 = off (f65)
#define PLC_LO ((PLC_SLOTS + 1u) * 32u)
uint PlcSpeckN() { return (fri.y >> 9) & 7u; }
static float3 plc_t = float3(0.0, 0.0, 0.0), plc_lo = float3(0.0, 0.0, 0.0); // the last PlcShare's place: its traced mean, and that of the limited samples
static bool plc_known = false;                                              // ... and whether the place had means of its own
bool PlcOn() { return (fri.x & 1u) != 0u; }
float3 PlcWorldN(float3 n) { return w2v[0].xyz * n.x + w2v[1].xyz * n.y + w2v[2].xyz * n.z; }
uint2 PlcKey(float3 pw, float size, uint face) // (first slot, check)
{
  int3 c = int3(floor(pw / size));
  uint a = PfNeeHash((uint(c.x) * 73856093u) ^ (uint(c.y) * 19349663u) ^ (uint(c.z) * 83492791u) ^ (face * 2654435761u));
  uint b = PfNeeHash((uint(c.x) & 0x7FFu) | ((uint(c.y) & 0x3FFu) << 11) | ((uint(c.z) & 0x7FFu) << 21)) ^ (face * 0x9E3779B1u);
  return uint2(a & (PLC_SLOTS - 1u), b | 1u);
}
void PlcAdd(uint at, uint3 ia, uint3 it, uint3 il)
{
  // the mean of the place's samples; from PLC_CAP on a running mean (each new one takes 1 / PLC_CAP of the sums' place), so a
  // lamp shot out or a door opened is learnt, and the sums never pass 4 x 32768 x PLC_CAP
  uint was;
  uint4 e = plc.Load4(at + 4u);
  uint3 f = plc.Load3(at + 20u);
  uint lo_at = PLC_LO + (at / 32u) * 12u;
  bool no_lo = (fri.y & 0x20000u) != 0u; // (testing, pdz_pt_plc_test_Fri25Dec bit 2: the limited sums are not kept)
  uint3 g = no_lo ? uint3(0u, 0u, 0u) : plc.Load3(lo_at);
  bool full = e.x >= PLC_CAP;
  if (!full)
  {
    plc.InterlockedAdd(at + 4u, 1u, was);
  }
  else
  {
    ia -= e.yzw / PLC_CAP;
    it -= f / PLC_CAP;
    il -= g / PLC_CAP;
  }
  if (!no_lo)
  {
    plc.InterlockedAdd(lo_at, il.x, was);
    plc.InterlockedAdd(lo_at + 4u, il.y, was);
    plc.InterlockedAdd(lo_at + 8u, il.z, was);
  }
  plc.InterlockedAdd(at + 8u, ia.x, was);
  plc.InterlockedAdd(at + 12u, ia.y, was);
  plc.InterlockedAdd(at + 16u, ia.z, was);
  plc.InterlockedAdd(at + 20u, it.x, was);
  plc.InterlockedAdd(at + 24u, it.y, was);
  plc.InterlockedAdd(at + 28u, it.z, was);
}
void PlcNote(uint2 key, uint3 ia, uint3 it, uint3 il)
{
  [loop] for (uint i = 0u; i < 4u; ++i)
  {
    uint at = ((key.x + i) & (PLC_SLOTS - 1u)) * 32u, was;
    plc.InterlockedCompareExchange(at, 0u, key.y, was);
    if (was == 0u || was == key.y)
    {
      PlcAdd(at, ia, it, il);
      return;
    }
  }
}
// one point of the picture: rare / traced = its light (not a screen value)
void PlcLearn(float3 P, float3 N, float3 rare, float3 traced, float3 limited, inout uint seed)
{
  float3 pw = PfNeeWorld(P), nw = PlcWorldN(N);
  float3 r1 = float3(PtRand(seed), PtRand(seed), PtRand(seed)), r2 = float3(PtRand(seed), PtRand(seed), PtRand(seed));
  uint3 ia = uint3(clamp(rare, 0.0, 4.0) * 32768.0 + r1), it = uint3(clamp(traced, 0.0, 4.0) * 32768.0 + r2);
  uint3 il = uint3(clamp(min(limited, traced), 0.0, 4.0) * 32768.0 + r2); // (the same rounding as the whole sample's: never above it)
  float3 w = nw * nw;
  float u = PtRand(seed) * max(w.x + w.y + w.z, 1e-6);
  uint face = u < w.x ? (nw.x < 0.0 ? 1u : 2u) : u < w.x + w.y ? (nw.y < 0.0 ? 3u : 4u) : (nw.z < 0.0 ? 5u : 6u);
  PlcNote(PlcKey(pw, 200.0, face), ia, it, il);
  PlcNote(PlcKey(pw, 800.0, 7u), ia, it, il);
  if ((PtHash(seed) & 63u) == 0u)
  {
    PlcAdd(PLC_SLOTS * 32u, ia, it, il); // (the level's own mean, for places the picture has not shown yet)
  }
}
// a place's two means (light), 0 = not known (yet)
static float3 plc_look_lo = float3(0.0, 0.0, 0.0); // the last PlcLook's place: the mean of its limited samples
static float plc_look_n = 0.0;                     // ... and how many samples its means are made of (0: no such place yet)
bool PlcLook(uint2 key, out float3 rare, out float3 traced)
{
  rare = float3(0.0, 0.0, 0.0);
  traced = float3(0.0, 0.0, 0.0);
  plc_look_lo = float3(0.0, 0.0, 0.0);
  plc_look_n = 0.0;
  [loop] for (uint i = 0u; i < 4u; ++i)
  {
    uint at = ((key.x + i) & (PLC_SLOTS - 1u)) * 32u;
    uint4 e = plc.Load4(at);
    if (e.x == key.y)
    {
      float n = float(max(e.y, 1u)) * 32768.0;
      rare = float3(plc.Load3(at + 8u)) / n;
      traced = float3(plc.Load3(at + 20u)) / n;
      plc_look_lo = (fri.y & 0x10000u) != 0u ? traced : float3(plc.Load3(PLC_LO + (at / 32u) * 12u)) / n; // (testing, pdz_pt_plc_test_Fri25Dec bit 1: not read)
      plc_look_n = float(e.y);
      return e.y >= 32u;
    }
    if (e.x == 0u)
    {
      return false;
    }
  }
  return false;
}
static float pf_direct_l = 0.0; // the direct light this pixel's path found at the surface seen (luminance); 0 elsewhere
// (Tue 22 Dec, item 2b: pdz_pt_bounce_place_blend_Tue22Dec, fri.y bits 12-14 = b, K = 64 << b samples; 0 = off, f65) THE SQUARE
// PATCHES ON THE BRIDGE'S GROUND AND ON FAR MOUNTAINS (marks 512-520, 507-511). Found at 519, world frozen: the reference picture
// (the true mean) has no squares; Ray Reconstruction's picture has them, with sharp edges on the places' own borders. A pixel
// near a border read its neighbour's means now and then (the random shift): a mix of two levels. A plain mean of that is a
// smooth ramp; Ray Reconstruction takes the rarer level for specks and keeps the commoner one, so each side of the border shows
// its own place's level alone: a step, exactly on the border. Here nothing is random: a point's share is INTERPOLATED between
// the shares of the 8 places round it (by its distance to their centres, in all three directions, so near-level ground that
// crosses a 2 m step in height has no edge there either), and every sample of a pixel gets the same share. At a place's centre
// it is that place's own share, as before; the picture's mean is what the random shift gave. A place that holds nothing (air,
// rock) is left out. A place with few samples (under K; a far one is a handful of pixels, and one bright sample makes its mean
// several times too high: the tester's "squares that fade when you get up close") counts by its samples, n / K, the rest from the
// 8 m places round it (interpolated the same way), and theirs from the level's own mean
float PlcBlendK() { uint b = (fri.y >> 12) & 7u; return b == 0u ? 0.0 : float(64u << b); }
static float plc_own = 0.0; // the last PlcShare: how much of its answer came from places' own means (0 = the level's mean alone)
float3 PlcKc(float3 R, float3 T, out float kl, out float lt)
{
  lt = max(PfLum(T), 1e-7);
  kl = saturate(PfLum(R) / lt);
  return lerp(float3(kl, kl, kl), saturate(R / max(T, 1e-7)), 1.0 - kl);
}
// the means of the 8 m places round pw (each by its samples, the rest the level's own means); own: the part that was theirs
void PlcWide(float3 pw, float kb, out float3 R, out float3 T, out float3 L, out float own)
{
  float dl = float(max(plc.Load(PLC_SLOTS * 32u + 4u), 1u)) * 32768.0;
  float3 Rl = float3(plc.Load3(PLC_SLOTS * 32u + 8u)) / dl, Tl = float3(plc.Load3(PLC_SLOTS * 32u + 20u)) / dl, Ll = float3(plc.Load3(PLC_LO + PLC_SLOTS * 12u)) / dl;
  float3 u = pw / 800.0 - 0.5, b = floor(u), f = u - b, r, t;
  R = T = L = float3(0.0, 0.0, 0.0);
  own = 0.0;
  [loop] for (uint c = 0u; c < 8u; ++c)
  {
    float3 o = float3(float(c & 1u), float((c >> 1) & 1u), float((c >> 2) & 1u));
    float3 wv = lerp(1.0 - f, f, o);
    float wc = wv.x * wv.y * wv.z, a = 0.0;
    r = Rl;
    t = Tl;
    plc_look_lo = Ll;
    [branch] if (wc > 1e-3)
    {
      PlcLook(PlcKey((b + o + 0.5) * 800.0, 800.0, 7u), r, t);
      a = saturate(plc_look_n / kb);
    }
    R += wc * lerp(Rl, r, a);
    T += wc * lerp(Tl, t, a);
    L += wc * lerp(Ll, plc_look_lo, a);
    own += wc * a;
  }
}
// the share the bounced light at P keeps, each colour (0..1)
float3 PlcShare(float3 P, float3 N, uint h)
{
  float3 pw = PfNeeWorld(P), nw = PlcWorldN(N);
  h = PtHash(h ^ 0x2545F491u);
  float3 j = float3(float(h & 1023u), float((h >> 10) & 1023u), float((h >> 20) & 1023u)) / 1023.0 - 0.5; // (a neighbour now and then: no edges between places)
  // (Fri 18 Dec night, item F3: pdz_pt_patch_blend_Fri18Dec, fri.y 64) SQUARE PATTERNS ON FAR MOUNTAINS: the shift went into the air or
  // the rock about every second time and the point's own place answered then (an edge at half strength), and the 8 m places of
  // far ground were read with no shift at all. Along the surface the shift meets the surface's other places: the same averages, blended
  bool along = (fri.y & 64u) != 0u;
  j = along ? j - nw * dot(j, nw) : j;
  float3 w = nw * nw;
  float3 r, t, R = float3(0.0, 0.0, 0.0), T = float3(0.0, 0.0, 0.0), L = float3(0.0, 0.0, 0.0);
  float got = 0.0;
  plc_known = false;
  plc_t = plc_lo = float3(0.0, 0.0, 0.0);
  float kb = PlcBlendK();
  bool blended = false;
  plc_own = 0.0;
  float3 KC = float3(0.0, 0.0, 0.0);
  float KL = 0.0, EE = 0.0;
  [branch] if (kb > 0.0 && plc.Load(PLC_SLOTS * 32u + 4u) >= 32u)
  {
    // (Tue 22 Dec, item 2b) nothing random: the share of each of the 8 places round the point, interpolated
    blended = true;
    float3 u2 = pw / 200.0 - 0.5, b2 = floor(u2), f2 = u2 - b2;
    float3 Rp = float3(0.0, 0.0, 0.0), Tp = float3(0.0, 0.0, 0.0), Lp = float3(0.0, 0.0, 0.0), Tm = float3(0.0, 0.0, 0.0), Lm = float3(0.0, 0.0, 0.0);
    float own8 = 0.0, own = 0.0, Wp = 0.0, klc, ltc;
    bool have_p = false;
    float ws = max((w.x >= 0.04 ? w.x : 0.0) + (w.y >= 0.04 ? w.y : 0.0) + (w.z >= 0.04 ? w.z : 0.0), 1e-6);
    [loop] for (uint c2 = 0u; c2 < 8u; ++c2)
    {
      float3 o2 = float3(float(c2 & 1u), float((c2 >> 1) & 1u), float((c2 >> 2) & 1u));
      float3 wv = lerp(1.0 - f2, f2, o2);
      float wc = wv.x * wv.y * wv.z;
      [branch] if (wc > 0.02) // (a place with under 2 % of the weight is not read: the others share it out)
      {
        float3 qc = (b2 + o2 + 0.5) * 200.0, Rc = float3(0.0, 0.0, 0.0), Tc = float3(0.0, 0.0, 0.0), Lc = float3(0.0, 0.0, 0.0);
        float gc = 0.0;
        [loop] for (uint fc = 0u; fc < 3u; ++fc)
        {
          float wf = fc == 0u ? w.x : fc == 1u ? w.y : w.z, nf = fc == 0u ? nw.x : fc == 1u ? nw.y : nw.z;
          [branch] if (wf >= 0.04)
          {
            PlcLook(PlcKey(qc, 200.0, 2u * fc + (nf < 0.0 ? 1u : 2u)), r, t);
            float a2 = wf * saturate(plc_look_n / kb);
            Rc += a2 * r;
            Tc += a2 * t;
            Lc += a2 * plc_look_lo;
            gc += a2;
          }
        }
        [branch] if (gc > 0.0)
        {
          float conf = saturate(gc / ws);
          Rc /= gc;
          Tc /= gc;
          Lc /= gc;
          [branch] if (conf < 0.999)
          {
            if (!have_p)
            {
              PlcWide(pw, kb, Rp, Tp, Lp, own8);
              have_p = true;
            }
            Rc = lerp(Rp, Rc, conf);
            Tc = lerp(Tp, Tc, conf);
            Lc = lerp(Lp, Lc, conf);
            conf = conf + (1.0 - conf) * own8;
          }
          float3 kcc = PlcKc(Rc, Tc, klc, ltc);
          KC += wc * kcc;
          KL += wc * klc;
          EE += wc * klc * ltc;
          Tm += wc * Tc;
          Lm += wc * Lc;
          own += wc * conf;
          Wp += wc;
        }
      }
    }
    // (where few of the places round the point hold anything, the 8 m places' answer comes in: no step where the last one ends)
    float gp = saturate(4.0 * Wp), iw = 1.0 / max(Wp, 1e-6);
    KC *= iw;
    KL *= iw;
    EE *= iw;
    Tm *= iw;
    Lm *= iw;
    own *= iw;
    [branch] if (gp < 0.999)
    {
      if (!have_p)
      {
        PlcWide(pw, kb, Rp, Tp, Lp, own8);
      }
      float3 kcp = PlcKc(Rp, Tp, klc, ltc);
      KC = lerp(kcp, KC, gp);
      KL = lerp(klc, KL, gp);
      EE = lerp(klc * ltc, EE, gp);
      Tm = lerp(Tp, Tm, gp);
      Lm = lerp(Lp, Lm, gp);
      own = lerp(own8, own, gp);
    }
    plc_own = own;
    plc_known = own > 0.0;
    plc_t = Tm;
    plc_lo = Lm;
  }
  // first the place beside it (the random shift), then its own: the shift often falls in the air before the surface or in the
  // rock behind it, which have no light of their own to tell
  [loop] for (int k = 0; k < 2 && got < 0.5 && !blended; ++k)
  {
    float3 q = k == 0 ? pw + j * 200.0 : pw;
    R = T = L = float3(0.0, 0.0, 0.0);
    got = 0.0;
    if (PlcLook(PlcKey(q, 200.0, nw.x < 0.0 ? 1u : 2u), r, t)) { R += w.x * r; T += w.x * t; L += w.x * plc_look_lo; got += w.x; }
    if (PlcLook(PlcKey(q, 200.0, nw.y < 0.0 ? 3u : 4u), r, t)) { R += w.y * r; T += w.y * t; L += w.y * plc_look_lo; got += w.y; }
    if (PlcLook(PlcKey(q, 200.0, nw.z < 0.0 ? 5u : 6u), r, t)) { R += w.z * r; T += w.z * t; L += w.z * plc_look_lo; got += w.z; }
  }
  if (blended)
  {
  }
  else if (got >= 0.1)
  {
    R /= got;
    T /= got;
    plc_known = true;
    plc_t = T;
    plc_lo = L / got;
  }
  else if (!PlcLook(PlcKey(along ? pw + j * 800.0 : pw, 800.0, 7u), R, T) && !PlcLook(PlcKey(along ? pw : pw + j * 800.0, 800.0, 7u), R, T))
  {
    uint n = plc.Load(PLC_SLOTS * 32u + 4u);
    if (n < 32u)
    {
      return float3(1.0, 1.0, 1.0);
    }
    R = float3(plc.Load3(PLC_SLOTS * 32u + 8u)) / (float(n) * 32768.0);
    T = float3(plc.Load3(PLC_SLOTS * 32u + 20u)) / (float(n) * 32768.0);
  }
  else
  {
    plc_known = true; // (an 8 m place)
    plc_t = T;
    plc_lo = plc_look_lo;
  }
  float lt = max(PfLum(T), 1e-7), kl = saturate(PfLum(R) / lt);
  float3 kc = lerp(float3(kl, kl, kl), saturate(R / max(T, 1e-7)), 1.0 - kl);
  // Rare adds its lights as screen values, so its even light brightens a lamp-lit surface by more light than it gives an unlit one:
  // where this path found direct light the same holds here, up to the bounce's own traced strength, never above it
  float e = kl * lt;
  if (blended)
  {
    kc = KC; // (Tue 22 Dec, item 2b: the interpolated places' share, how far it is under 1, and the bounce's level it leaves)
    kl = KL;
    e = EE;
  }
  // (pdz_pt_bounce_rare_lit_Fri18Dec, fri.x bit 8: for the tester to judge) the same with no upper limit: a lit surface's bounced light is
  // raised to what Rare's own sum gives there (Rare's lit snow and walls are brighter than a physical sum); the dark is untouched
  bool lit_full = (fri.x & 8u) != 0u;
  [branch] if (pf_direct_l > 0.0 && e > 1e-7 && (kl < 1.0 || lit_full))
  {
    float3 a = PfEnc(float3(pf_direct_l, e, 0.0));
    kc = kc * max(PfDec(float3(a.x + a.y, 0.0, 0.0)).x - pf_direct_l, e) / e;
    kc = lit_full ? min(kc, 16.0) : saturate(kc);
  }
  return kc;
}
static float3 pf_ind_raw = float3(0.0, 0.0, 0.0); // the last PfIndirect's bounced and sky light before its level was set
static float3 pf_ind_lim = float3(0.0, 0.0, 0.0); // (Tue 22 Dec) ... and limited to 2^n times its place's traced mean (the place learns both)
float3 PfIndirect(float3 P, float3 N, float3 o, inout uint seed, int bounces, float spread0)
{
  float3 E = float3(0.0, 0.0, 0.0);
  float3 n = N, thr = float3(1.0, 1.0, 1.0);
  float3 glow_first = float3(0.0, 0.0, 0.0); // (Fri 18 Dec) of E: glowing surfaces met by the path's first ray
  bool glow_only = int(rimc.x + 0.5) == 6 || pf_only == 2; // (day, view 6) the light of glowing surfaces alone
  int sht = PfShTest();
  bool no_glow = pf_only == 4 || (sht != 0 && sht != 3);     // (part 6, the noise measurement) the bounced light without them
  [loop] for (int k = 0; k < bounces; ++k)
  {
    float3 d = PfCosine(n, seed);
    RayDesc ray;
    ray.Origin = o;
    ray.Direction = d;
    ray.TMin = 0.0;
    ray.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, ray);
    PT_PROCEED_GLOW(q, 150.0);
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      E += glow_only || !PfPart(1) || !PfShSrcIs(1) || sht == 1 || sht == 2 ? float3(0.0, 0.0, 0.0) : thr * PfSky(d, true);
      break;
    }
    float t = q.CommittedRayT();
    E += k == 0 ? pf_even : float3(0.0, 0.0, 0.0);
    // (Sat 12 Dec, PERFORMANCE: pdz_pt_cache_lite_Sat12Dec) the cache asked first (PfLite): answered, the path ends here as it
    // would have, without the surface's material
    bool lite_asked = false;
    uint lite_gi = q.CommittedInstanceID() + q.CommittedGeometryIndex();
    uint lite_fl = mats.Load(lite_gi * 96 + 4);
    if (PfLite() && (lite_fl & 256u) == 0u) // (a glow card ends the path its own way, below)
    {
      float3 lite_n, glow_l = float3(0.0, 0.0, 0.0);
      bool lite_ok = true;
      if ((lite_fl & 16u) != 0u)
      {
        // a glowing piece: its glow alone is worked out (PtSurface with pt_lite), by the same rules as the full way below
        pt_lite = 2u;
        PtHit hl = PtSurface(o, d, t, lite_gi, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), spread0 + 0.25);
        pt_lite = 0u;
        lite_n = hl.Ng;
        if (!no_glow && PfPart(7) && !PfCardOnLamp(hl.P) && !(PfGlowUnlitRule() && PfRareLitAt(hl.P)) &&
            !PfSeenOnly(lite_gi, hl.P) && !(k == 0 && pf_glow_lights && PfGlowListed(lite_gi)) && !PfObjListed(lite_gi))
        {
          glow_l = PfDec(hl.emissive * sgi.w);
        }
        // (the NEE cache's share of a glow the path's first ray met takes a random number before the cache is asked: the full way)
        lite_ok = !(k == 0 && pf_nee_cell >= 0 && PfLum(glow_l) > 0.0);
      }
      else
      {
        lite_n = PtGeomN(lite_gi, q.CommittedPrimitiveIndex(), d);
      }
      if (lite_ok)
      {
        float3 kept_l;
        lite_asked = true;
        if (PfCacheGet(o + d * t, lite_n, t, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0), seed, kept_l))
        {
          E += thr * ((glow_only || !PfPart(2) ? float3(0.0, 0.0, 0.0) : kept_l) + glow_l);
          glow_first += k == 0 ? glow_l : float3(0.0, 0.0, 0.0);
          break;
        }
      }
    }
    // (a bounce reads the colour, the normals, the flags and the glow of what it meets, never its highlight, gloss or reflection
    // maps: pt_lite 1; a glow card ends the path with its glow alone: 2)
    pt_lite = rf2.y > 2.5 ? ((lite_fl & 256u) != 0u ? 2u : 1u) : 0u;
    PtHit h = PtSurface(o, d, t, (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(),
                        spread0 + 0.25);
    pt_lite = 0u;
    if (h.flags & 256u)
    {
      // (part 2, milestone C) one of Rare's glow cards: its picture is its light and the path ends on it. A card that
      // sits on one of Rare's own lights (a lantern's flame card round the lantern's light) gives nothing: Rare's
      // light is that lamp already
      float card_s = asfloat(mats.Load((q.CommittedInstanceID() + q.CommittedGeometryIndex()) * 96 + 20));
      if (card_s > 8.0)
      {
        E += thr * float3(4.0, 0.0, 4.0); // (testing: every card, lamp or not, as a plain magenta light)
      }
      else if (!no_glow && PfPart(6) && !PfCardOnLamp(h.P) && !(PfGlowUnlitRule() && PfRareLitAt(h.P)))
      {
        E += thr * PfDec(h.emissive * sgi.w);
        glow_first += k == 0 ? PfDec(h.emissive * sgi.w) : float3(0.0, 0.0, 0.0); // (Fri 18 Dec) direct light of a glowing surface
      }
      break;
    }
    // a glowing surface's own light (Rare's self-illumination for this material); the shade of one of Rare's own lights
    // gives none here: that light leaves through it (PfLocal), it must not count twice
    // (Mon 7 Dec, pdz_pt_data_tables_Mon07Dec) a piece the lights table marks "seen only" (a bulb whose placed light is its
    // source: one source per light) lights nothing; it is still seen, and seen in mirrors
    float3 glow_h = float3(0.0, 0.0, 0.0);
    if (!no_glow && PfPart(7) && (h.flags & 16u) && !PfCardOnLamp(h.P) && !(PfGlowUnlitRule() && PfRareLitAt(h.P)) &&
        !PfSeenOnly(q.CommittedInstanceID() + q.CommittedGeometryIndex(), h.P) &&
        !(k == 0 && pf_glow_lights && PfGlowListed(q.CommittedInstanceID() + q.CommittedGeometryIndex())) &&
        !PfObjListed(q.CommittedInstanceID() + q.CommittedGeometryIndex())) // (TRACK B, step 4: an object's piece is seen only)
    {
      glow_h = PfDec(h.emissive * sgi.w);
    }
    // (TRACK B: pdz_pt_nee_cache_Mon07Dec) the path's first ray met a glowing triangle the NEE cache serves: the find is
    // noted in the cell, and the glow counts by the bounce's share (the cache's own pick brings the rest)
    if (k == 0 && pf_nee_cell >= 0 && PfLum(glow_h) > 0.0)
    {
      glow_h *= PfNeeBounceShare(q.CommittedInstanceID() + q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex(), d, t, dot(n, d), glow_h, seed);
    }
    // (TRACK B, step 3) the path ends here, into the cache: the light this surface sends back (its colour x the sun, the lamps
    // and the bounced light on it) is kept there, averaged over frames. Not answered (a ray shorter than the cache's voxel,
    // nothing kept there yet): the path goes on as before and asks again at the next surface
    // (the noise measurement's single sources: the glow alone = this surface's own glow, the cache's part left out; without
    // the glow = the cache's part alone: the two still add up to the whole)
    if (sht == 2)
    {
      E += thr * float3(0.05, 0.05, 0.05); // (testing) the fixed grey, not through the cache
      break;
    }
    if (PfCacheOn() && sht != 3 && sht < 7)
    {
      float3 kept = float3(0.0, 0.0, 0.0);
      bool got = false;
      if (!lite_asked) // (asked above already, and not answered: the same question, the same random number)
      {
        got = PfCacheGet(h.P, PfKeyN(h), t, float3(0.0, 0.0, 0.0), PfDec(h.albedo), seed, kept);
      }
      if (got)
      {
        E += thr * ((glow_only || !PfPart(2) ? float3(0.0, 0.0, 0.0) : kept) + glow_h);
        glow_first += k == 0 ? glow_h : float3(0.0, 0.0, 0.0);
        break;
      }
      if (sht == 1)
      {
        break; // (testing) the fixed grey: a surface the cache does not answer for gives nothing
      }
    }
    E += thr * glow_h;
    glow_first += k == 0 ? glow_h : float3(0.0, 0.0, 0.0);
    thr *= PfDec(h.albedo);
    float3 ho = h.Po + h.N * PfLiftHit(h.P.z);
    if (!glow_only)
    {
      // (Thu 31 Dec, the fast first start: PfSun stands here ONCE, in a loop of one turn, or two for a frosted pane (its back), instead
      // of twice in the text. The same calls with the same arguments in the same order, so the same random numbers; the sums are
      // added in the order they were)
      bool pane_sun = (uint(rf2.z + 0.5) & 4096u) != 0u && (h.flags & 0x10000010u) == 0x10000000u;
      float3 sun_front = float3(0.0, 0.0, 0.0), sun_back = float3(0.0, 0.0, 0.0);
      [loop] for (int side = 0; side < (pane_sun ? 2 : 1); ++side)
      {
        float3 sun_side = PfSun(h.P, side == 0 ? h.N : -h.N, side == 0 ? ho : h.Po - h.N * PfLiftHit(h.P.z), seed);
        if (side == 0)
        {
          sun_front = sun_side;
        }
        else
        {
          sun_back = sun_side;
        }
      }
      float3 hit_sun = sun_front; // (the sun first, then the lamps: the random numbers in the order they always were)
      // (Thu 10 Dec, TRACK C: pdz_pt_frosted_panes_Thu10Dec) a frosted pane met by a bounce: the moon / sun behind it shines through
      if (pane_sun)
      {
        hit_sun += sun_back + PfPaneSky(h.Po - h.N * PfLiftHit(h.P.z), h.N, seed);
      }
      pf_bounce_hit = true;
      float3 hit_lamps = PfLocal(h.P, h.N, ho, seed, 1);
      pf_bounce_hit = false;
      E += thr * ((PfPart(3) && PfShSrcIs(3) ? hit_sun : float3(0.0, 0.0, 0.0)) + (PfPart(4) && PfShSrcIs(4) ? hit_lamps : float3(0.0, 0.0, 0.0)));
    }
    if (!no_glow && PfPart(10) && PfObjOn())
    {
      // (TRACK B, step 4) the glowing objects' light on this surface (their pieces give none when a path meets them)
      E += thr * PfGlowObj(h.P, h.N, ho, seed, 2);
    }
    // (Fri 4 Dec, part 4) a path that can bring little more (dark surfaces) goes on only as often as it matters, and counts for
    // the others then: the same light on average, for a fraction of the rays
    if (k + 1 < bounces)
    {
      float go = clamp(0.7 * max(thr.r, max(thr.g, thr.b)), 0.1, 1.0);
      if (PtRand(seed) >= go)
      {
        break;
      }
      thr /= go;
    }
    n = h.N;
    o = ho;
  }
  // (fireflies) a single path never carries more than the limit
  // (Mon 7 Dec, TRACK B: pdz_pt_firefly_remix_Mon07Dec, rfl.w part 1) RTX Remix's number for a path's whole light: 1000 (its
  // luminance threshold; MIT, see the NEE cache's notice): a real lamp is never cut by it
  float l = PfLum(E), lm = (uint(rfl.w + 0.5) & 1u) != 0u ? 1000.0 : PfDec(sgi2.www).x;
  E = l > lm ? E * (lm / l) : E;
  if (PlcOn() && !glow_only)
  {
    // (Fri 18 Dec, pdz_pt_bounce_rare_level_Fri18Dec) the bounced and sky light at Rare's own level for this place, at most
    float3 g1 = l > lm ? glow_first * (lm / l) : glow_first, b1 = max(E - g1, 0.0);
    pf_ind_raw = b1;
    float3 share = PlcShare(P, N, seed);
    // (Tue 22 Dec, item 2a: pdz_pt_bounce_even_specks_Tue22Dec) a sample at most 2^n times the place's traced mean; the mean of
    // what is cut off (the place's whole mean less the mean of its limited samples) goes to every sample. The places learn the
    // limited mean at n = 2 while the switch is off, so it is there when it is turned on
    uint sn = PlcSpeckN();
    float3 lim = b1;
    if (plc_known)
    {
      float top = float(1u << (sn == 0u ? 2u : sn)) * PfLum(plc_t), lb = PfLum(b1);
      lim = lb > top && top > 0.0 ? b1 * (top / lb) : b1;
    }
    pf_ind_lim = lim;
    if (sn != 0u && plc_known)
    {
      // (with the place blend: by how far the means are the places' own; the mean is the same either way)
      float3 ev = lim + max(plc_t - plc_lo, 0.0);
      b1 = PlcBlendK() > 0.0 ? lerp(b1, ev, saturate(2.0 * plc_own - 0.5)) : ev;
    }
    E = g1 + b1 * share;
  }
  return E * pad[0].x; // the indirect light's strength (1 = the physical amount)
}
// (part 5) The light at a point a reflection shows: traced there, the same way whether or not the point is also in the
// picture (before: a point in the picture took the picture's own light, so reflections changed as the camera turned).
// (Sat 5 Dec) the chance that a reflected point's bounced light is traced (divided by it: the same on average); 1 = always
static float pf_need = 1.0;
// (Mon 7 Dec, TRACK B, pdz_pt_refl_one_path_Mon07Dec: trb.x) the ray being followed left a rough surface (a spread lobe): with
// the switch its path ends at the first surface it meets (water and glass on the way still pass it on)
static bool pf_rough = false;
// (TRACK B, step 3) how wide that lobe is (radians, its half width; 0 = a mirror's ray): a spread ray's surface is answered by
// the cache once the lobe is wider there than the cache's voxel (NVIDIA's rule for glossy lobes)
static float pf_cone = 0.0;
// (Mon 7 Dec, TRACK B: pdz_pt_refl_roulette_Mon07Dec, rfl.y) RTX Remix's Russian roulette along a reflection's path, its
// throughput mode with its numbers (integrator.slangh, calculateRussianRouletteContinueProbability; MIT, see the NEE
// cache's notice): after the first surface a reflection's ray meets (Remix: pathMinBounces 1), the path goes on with the
// chance min(luminance of everything it still carries, 0.9) and is weighed up by it: the same light on average, far
// fewer rays where they would bring little (a dim reflection's reflections). pf_thr0: what the surface seen lets
// through to the eye (its reflectance over its lobe's chance; 1 = not known: the views that are mirrors themselves).
// pf_boost: the largest weight a path got (the caller's limit on one ray's light is lifted by it, so the limit cuts
// what it cut before).
static float pf_thr0 = 1.0;
static float pf_boost = 1.0;
bool PfRoulette(inout float3 thr, inout uint seed)
{
  if (rfl.y < 0.5)
  {
    return true;
  }
  float q = min(PfLum(thr) * pf_thr0, 0.9);
  if (q <= PtRand(seed))
  {
    return false; // (also a chance of 0)
  }
  thr /= q;
  pf_boost = max(pf_boost, 1.0 / q);
  return true;
}
static int pf_how = 0; // (testing, view 27) how the last PfRayLight's first lit surface was lit: 1 the cache, 2 a lobe lit the full way, 3 a mirror's ray
static int pf_why = 0; // (testing, view 29) a lobe the cache did not answer: 1 = the cache has the place (the lobe was too narrow or too short), 2 = it has nothing there
float3 PfHitExposure() { return frac(cg.w * 0.5) > 0.25 ? PfDec(t_a.Load(int3(0, 0, 0)).xxx) : float3(1.0, 1.0, 1.0); }
static bool pf_glass_pass = false; // (Wed 16 Dec, B7) the glass pass: what a pane seen directly mirrors
float3 PfHitLight(PtHit h, float3 ho, inout uint seed, int paths)
{
  uint cut = uint(rf2.x + 0.5); // (Tue 8 Dec, TRACK B, testing: pdz_pt_refl_cost_test_Tue08Dec) parts left out, to measure them
  pf_cand = uint(rf2.w + 0.5) & 255u; // (Tue 8 Dec, TRACK B: pdz_pt_refl_light_ris_Tue08Dec) for the lamps here and at the bounce from here
  // (Tue 8 Dec, TRACK B, testing: pdz_pt_refl_part_test_Tue08Dec, rf2.x's bits 16-19) the bounce from a reflected point brings
  // one part of its light alone (pf_part's numbers)
  int part_was = pf_part;
  pf_part = int((cut >> 16) & 15u);
  // (Thu 31 Dec, the fast first start: PfSun stands here ONCE, in a loop of one turn, or two for a frosted pane (its back), instead of
  // twice in the text. The same calls in the same order: the sun on the front, the lasers, the sun on the back)
  bool pane_sun = (uint(rf2.z + 0.5) & 4096u) != 0u && (h.flags & 0x10000010u) == 0x10000000u && (cut & 8u) == 0u;
  float3 sun_front = float3(0.0, 0.0, 0.0), sun_back = float3(0.0, 0.0, 0.0), las_front = float3(0.0, 0.0, 0.0);
  [loop] for (int side = 0; side < (pane_sun ? 2 : 1); ++side)
  {
    float3 sun_side = (cut & 8u) != 0u ? float3(0.0, 0.0, 0.0) : PfSun(h.P, side == 0 ? h.N : -h.N, side == 0 ? ho : h.Po - h.N * PfLiftHit(h.P.z), seed);
    if (side == 0)
    {
      sun_front = sun_side;
      las_front = PfLasers(h.P, h.N, ho, seed);
    }
    else
    {
      sun_back = sun_side;
    }
  }
  float3 E = sun_front + las_front;
  // (Thu 10 Dec, TRACK C: pdz_pt_frosted_panes_Thu10Dec, rf2.z value 4096; was 8, moved at the p42 merge: Track B polish uses 8) a frosted pane met by a ray: the moon / sun on its other side
  // shines through it (so the pane gives the room the light behind it; the sky behind it reaches the room's bounce directly)
  if (pane_sun)
  {
    E += sun_back + PfPaneSky(h.Po - h.N * PfLiftHit(h.P.z), h.N, seed);
  }
  if (PfObjOn())
  {
    E += PfGlowObj(h.P, h.N, ho, seed, 2) * pad[0].x; // (TRACK B, step 4) the glowing objects' light on a reflected point
  }
  // (Wed 16 Dec, B7: pdz_pt_glass_lamp_pick_Wed16Dec, wed.z bit 1) the glowing surfaces' light on the point a pane mirrors, as on a
  // point seen directly (the trace pass): one picked from the cache's cell there, and the bounce ray's finds below weighed with that
  // pick. Before, a small bright panel was met by the one cosine ray alone, by chance, and then counted in full: a white speck
  bool glass_nee = pf_glass_pass && (wed.z & 1u) != 0u && (cut & 2u) == 0u && PfNeeOn() && glows.Load(0) != 0u;
  [branch] if (glass_nee)
  {
    pf_nee_cell = int(PfNeeCellOf(h.P, PfNeeBit(2u) ? 0u : PtHash(seed ^ 0x9E3779B9u)));
    pf_nee_feed = PfNeeCellOf(h.P, PfNeeBit(2u) ? 0u : PtHash(seed ^ 0x7F4A7C15u));
    pf_nee_pick_note = (PtHash(seed ^ 0x51ED270Bu) & 3u) == 0u;
    E += PfNeeLight(h.P, h.N, ho, seed);
  }
  [loop] for (int i = 0; i < paths; ++i)
  {
    E += (((cut & 4u) != 0u ? float3(0.0, 0.0, 0.0) : PfLocal(h.P, h.N, ho, seed, 1)) +
          ((cut & 2u) == 0u && PtRand(seed) < pf_need ? PfIndirect(h.P, h.N, ho, seed, trb.x > 0.5 ? 1 : clamp(int(rimc.y + 0.5), 2, 4), 0.5) / pf_need : float3(0.0, 0.0, 0.0))) /
         float(paths);
  }
  if (glass_nee)
  {
    pf_nee_cell = -1; // (Wed 16 Dec, B7)
  }
  pf_cand = 0u;
  pf_part = part_was;
  return E * PfHitExposure(); // (the exposure)
}
// (Sat 5 Dec, part 6) What a reflection's ray sees: the whole material of what it meets, as a surface seen directly has it.
// Before, such a ray passed through Rare's water, its glass panes and its glow cards as if they were not there (the bed showed
// in place of the water, a lamp's glow was missing, a pane of glass seen in a mirror was no mirror), and only one further
// mirror ray was traced. Now, along the ray:
//   a glow card (256): its picture is added as light and the ray goes on (Rare draws it added on top, too);
//   Rare's water (128): it mirrors by Rare's own weight where the material has one (else by water's reflectance, 2 % straight
//     on), and the rest is the water's own colour in the traced light (no colour known: the ray goes on to the bed);
//   a pane of Rare's glass (512): the pass for glass seen directly says how much it mirrors (weight x mask x rise, under its
//     opacity) and how much of what lies behind shows; the rest is the pane's own colour in the traced light;
//   any other surface: its colour in the traced light, its own glow, and by its environment term's weight a mirror ray again.
// One way is taken at each meeting, by chance, and counted for the others (the same light on average). depth: how many times
// the ray may be sent on (pad[0].z / 1000; 0 = the code before this). Out: light (not a screen value), without fog;
// first_t: how far the first thing met is (20000: the sky).
int PfDepth() { return int(pad[0].z) / 1000; }
bool PfCandidateAll(uint gi, uint prim, float2 bc)
{
  uint f = mats.Load(gi * 96 + 4);
  if (f == 0x40000000u || PtOther(f))
  {
    return false;
  }
  if (f & 640u)
  {
    return true;
  }
  if (f & 256u)
  {
    return PtCandidateGlow(gi, prim, bc, 1.0, 0.0);
  }
  return PtCandidate(gi, prim, bc);
}
// skip0 / skip_t: kinds of surface (flags) the ray's first stretch does not meet nearer than skip_t: the water or the pane
// the ray starts on (its own wavy mesh, its other face).
float3 PfRayLight(float3 o, float3 d, inout uint seed, float spread, int paths, uint own_geometry, int depth, uint skip0, float skip_t, out float first_t)
{
  float3 L = float3(0.0, 0.0, 0.0), thr = float3(1.0, 1.0, 1.0);
  first_t = 20000.0;
  bool first = true;
  int sent = 0;
  float bump = pt_bump;
  bool rough = pf_rough && trb.x > 0.5; // (TRACK B) the path ends at the next surface
  float cone = pf_cone;                 // (TRACK B, step 3) the lobe the ray was sent into (0: a mirror's ray)
  // (a glow card passed uses a turn without being a send: room for 8 of them on top of the sends)
  [loop] for (int k = 0; k < depth + 10; ++k)
  {
    RayDesc ray;
    ray.Origin = o;
    ray.Direction = d;
    ray.TMin = 0.0;
    ray.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, ray);
    pt_body_near = PfBodyNear(o); // (Sun 6 Dec) for this traversal only (not the shadow rays from what it meets)
    // (Sun 6 Dec, I: pdz_pt_glow_one_pass_Sun06Dec, rxo.z) Rare's glow cards met on the way are added light whatever their
    // order: up to four are kept from this one traversal (the light of each nearer than what the ray stops at is added
    // after it) instead of a new ray from each card; a fifth is met as before (the ray goes on from it)
    bool one_pass = rxo.z > 0.5 || trb.x > 0.5; // (TRACK B: with reflections as one path, always)
    float gc_t[4];
    float3 gc_e[4];
    uint gc_n = 0u;
    while (q.Proceed())
    {
      if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q.CandidateTriangleFrontFace()))
      {
        uint cgi = q.CandidateInstanceID() + q.CandidateGeometryIndex();
        uint cfl = mats.Load(cgi * 96 + 4);
        bool own_start = first && skip0 != 0u && (cfl & skip0) != 0u && q.CandidateTriangleRayT() < skip_t;
        if (!own_start && one_pass && gc_n < 4u && (cfl & 256u) != 0u && (cfl & 640u) == 0u && cfl != 0x40000000u && !PtOther(cfl))
        {
          if (PtCandidateGlow(cgi, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(), 1.0, 0.0))
          {
            pt_bump = 0.0;
            pt_lite = rf2.y > 2.5 ? 2u : 0u; // (Sat 12 Dec, performance: a card's glow alone is read)
            PtHit gh = PtSurface(o, d, q.CandidateTriangleRayT(), cgi, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics(),
                                 sent == 0 ? spread : 2.0 * spread);
            pt_lite = 0u;
            gc_t[gc_n] = q.CandidateTriangleRayT();
            gc_e[gc_n] = (gh.flags & 256u) != 0u ? PfDec(gh.emissive * sgi.w) : float3(0.0, 0.0, 0.0);
            ++gc_n;
          }
        }
        else if (!own_start && PfCandidateAll(cgi, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
        {
          q.CommitNonOpaqueTriangleHit();
        }
      }
    }
    pt_body_near = false;
    {
      float t_end = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? q.CommittedRayT() : 1e30;
      for (uint c = 0u; c < gc_n; ++c)
      {
        L += gc_t[c] < t_end ? thr * gc_e[c] : float3(0.0, 0.0, 0.0);
      }
      L += thr * PfLasersSeen(o, d, t_end, sent == 0 ? spread : 2.0 * spread, cone); // (Thu 10 Dec) the tripwires seen
    }
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      L += thr * PfSky(d, false);
      break;
    }
    float t = q.CommittedRayT();
    uint gi = q.CommittedInstanceID() + q.CommittedGeometryIndex();
    // (Sat 12 Dec, PERFORMANCE: pdz_pt_cache_lite_Sat12Dec) a rough lobe's ray, which ends at what it meets (reflections as one
    // path): the cache asked first (PfLite); answered, the ray ends here as it would have, without the surface's material. Not
    // water, glass or a glow card (896), not in the testing views that show the surface met. A glowing piece: its glow alone
    bool lite_asked = false;
    uint lite_fl = mats.Load(gi * 96 + 4);
    if (PfLite() && rough && cone > 0.0 && (lite_fl & 896u) == 0u && (!PF_TEST || int(rimc.x + 0.5) != 18) && (!PF_TEST || int(rimc.x + 0.5) != 29))
    {
      float3 kept_l, lite_n, glow_l = float3(0.0, 0.0, 0.0);
      if ((lite_fl & 16u) != 0u)
      {
        pt_lite = 2u;
        PtHit hl = PtSurface(o, d, t, gi, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), sent == 0 ? spread : 2.0 * spread);
        pt_lite = 0u;
        lite_n = hl.Ng;
        glow_l = gi != own_geometry ? PfDec(hl.emissive * sgi.w) : float3(0.0, 0.0, 0.0);
      }
      else
      {
        lite_n = PtGeomN(gi, q.CommittedPrimitiveIndex(), d);
      }
      lite_asked = true;
      if (PfCacheGet(o + d * t, lite_n, min(t, 2.0 * t * cone), glow_l, float3(1.0, 1.0, 1.0), seed, kept_l))
      {
        if (first)
        {
          first_t = (lite_fl & 1024u) != 0u ? -max(t, 1.0) : max(t, 1.0);
        }
        L += thr * kept_l * PfHitExposure();
        pf_how = pf_how != 0 ? pf_how : 1;
        break;
      }
    }
    pt_bump = sent == 0 ? bump : 0.0;
    pt_lite = rf2.y > 2.5 && (lite_fl & 256u) != 0u ? 2u : 0u; // (Sat 12 Dec, performance: a glow card met adds its glow and is passed)
    PtHit h = PtSurface(o, d, t, gi, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), sent == 0 ? spread : 2.0 * spread);
    pt_lite = 0u;
    pt_bump = 0.0;
    if (h.flags & 256u)
    {
      L += thr * PfDec(h.emissive * sgi.w);
      o = h.P + d * (0.001 * t + 0.5);
      continue;
    }
    if (first)
    {
      // (negative: a piece the camera carries, the first-person gun or hands: its image moves with the camera)
      first_t = (h.flags & 1024u) != 0u ? -max(t, 1.0) : max(t, 1.0);
      first = false;
    }
    if ((PF_TEST && int(rimc.x + 0.5) == 18))
    {
      // (testing, part 6) what a reflection's ray met, by its material record: red = no material known, yellow = the first-person
      // gun or hands, green tint = cut out by its texture's alpha, blue tint = the player's body, else its own colour
      float3 c18 = (h.flags & 9u) == 0u ? float3(4.0, 0.0, 0.0) : (h.flags & 1024u) != 0u ? float3(4.0, 4.0, 0.0) : h.albedo;
      c18 = (h.flags & 9u) != 0u && (h.flags & 32u) != 0u ? lerp(c18, float3(0.0, 2.0, 0.0), 0.5) : c18;
      c18 = (h.flags & 9u) != 0u && (h.flags & 2048u) != 0u ? lerp(c18, float3(0.0, 0.0, 2.0), 0.3) : c18;
      return c18;
    }
    float3 ho = h.Po + h.N * PfLiftHit(h.P.z);
    float ca = 1.0 - saturate(dot(-d, h.N));
    bool water = (h.flags & 128u) != 0u, glass = (h.flags & 512u) != 0u;
    float3 F = float3(0.0, 0.0, 0.0); // the mirror's share
    float through = 0.0;              // how much of the rest is what lies behind
    float3 own = h.albedo;
    float gm = 0.0;     // (Sun 6 Dec, B group 2) Rare's gloss share of the mirror (PfHitSpecF): its strongest channel
    float3 Fgv = float3(0.0, 0.0, 0.0); // (its colour, within F)
    if (water)
    {
      float c5 = ca * ca;
      c5 *= c5 * ca;
      F = any(h.env > 0.0) ? min(h.env * (1.0 + ca * ca), 1.0) : (0.0201 + 0.9799 * c5).xxx;
      // (Sat 5 Dec) Rare's water program blends its colour over what lies behind by the colour's alpha (a constant: the
      // strength's place; a texture's: strength < 0), in most programs raised at a glancing view (the first reflectance value)
      through = 1.0;
      if ((h.flags & 10u) != 0u)
      {
        float wa = h.spec < 0.0 ? albedo_tex[NonUniformResourceIndex(mats.Load(gi * 96))].SampleLevel(s_wrap, h.tuv, 0.0).a : saturate(h.spec);
        wa *= h.va; // (Sun 6 Dec) Rare's per-vertex see-through value, before the rise, as in its program
        wa = h.f0.x > 0.5 ? saturate(wa + (1.0 - wa) * ca * ca) : wa;
        through = 1.0 - wa;
      }
    }
    else if (glass)
    {
      float4 ga = (h.flags & 1u) ? albedo_tex[NonUniformResourceIndex(mats.Load(gi * 96))].SampleLevel(s_wrap, h.tuv, 0.0) : float4(0.0, 0.0, 0.0, 0.0);
      float ra = ca * ca;
      float op = saturate(ga.a + (1.0 - ga.a) * ra);
      F = min(max(h.env, 0.0) * (1.0 + ra), 1.0) * op;
      through = 1.0 - op;
      own = ga.rgb;
    }
    else
    {
      // (as the second mirror ray before: Rare's environment term alone, under its highlight's strength)
      float rs_h;
      float3 rc_h = PfRareOnce(gi, h.env, h.f0, h.spec * h.f0, PfRareW() && PfRareHits(), rs_h);
      F = h.phys != 0u ? PfCoatF(gi, h.env, h.envm, ca) : lerp(PfShineHit(h.env, h.envm, h.spec * h.f0, 1.0 + ca * ca), PfRareEnv(h.env, rc_h, 1.0 + ca * ca), rs_h); // (chunk 3: coated glass)
      Fgv = PfHitSpecF(h, ca);
      F = min(F + Fgv, 1.0);
      Fgv = min(Fgv, F);
      gm = max(Fgv.r, max(Fgv.g, Fgv.b));
    }
    float fm = max(F.r, max(F.g, F.b));
    // the mirror's share of the light: Rare's weight is one of its screen values; water without one mirrors by physics (light).
    // The rest gets what is left, so the two shares always make one whole.
    float3 wm = water && !any(h.env > 0.0) ? F : PfDec(F);
    bool more = sent < depth;
    // the mirror ray: by chance, as often as it matters
    float pm = !more || fm <= (water || glass ? 0.002 : 0.02) ? 0.0 : water || glass ? clamp(fm, 0.1, 0.9) : clamp(4.0 * fm, 0.25, 1.0);
    // (Thu 31 Dec, the fast first start: PfHitLight stands in this loop ONCE instead of twice. Water's and glass's own colour (own_lit)
    // goes down to the one call below, past everything that is not its own: no cache question, no random number, nothing noted;
    // its light is added with the weight it had, and the path ends there as it did)
    bool own_lit = false;
    float3 own_w = float3(0.0, 0.0, 0.0);
    if (water || glass)
    {
      // one of three ways: the mirror, what lies behind, the surface's own colour
      float u = PtRand(seed);
      if (u < pm)
      {
        thr *= wm / pm;
        if (!PfRoulette(thr, seed))
        {
          break; // (TRACK B: Russian roulette)
        }
        d = reflect(d, h.N);
        o = ho;
        ++sent;
        continue;
      }
      thr *= (1.0 - wm) / (1.0 - pm);
      float pt_w = more ? through : 0.0;
      if (PtRand(seed) < pt_w)
      {
        // (what lies behind, as much of it as shows: through / pt_w = 1)
        if (!PfRoulette(thr, seed))
        {
          break; // (TRACK B: Russian roulette)
        }
        o = h.P + d * (0.001 * t + 0.5);
        ++sent;
        continue;
      }
      // the surface's own colour, lit (with no way on left, what lies behind is lost)
      float ws = (1.0 - through) / max(1.0 - pt_w, 1e-3);
      if (!(ws > 0.001))
      {
        break;
      }
      own_lit = true;
      own_w = thr * ws * PfDec(own);
    }
    // (a glowing piece does not light itself by way of its own mirror image: a curved trim's ray lands on the trim)
    float3 glow_c = (h.flags & 16u) && gi != own_geometry ? PfDec(h.emissive * sgi.w) : float3(0.0, 0.0, 0.0);
    float3 C = float3(0.0, 0.0, 0.0);
    // (TRACK B, step 3) a rough reflection's ray ends into the cache: what the surface it met sends back is kept there (no
    // shadow rays, no bounce from it). A mirror's ray, or a lobe still narrower than the cache's voxel here: lit as before
    bool kept_c = false;
    if (!own_lit && PfCacheOn() && cone > 0.0)
    {
      float3 kept = float3(0.0, 0.0, 0.0);
      if (!lite_asked) // (asked above already, and not answered: the same question, the same random number)
      {
        kept_c = PfCacheGet(h.P, PfKeyN(h), min(t, 2.0 * t * cone), glow_c, PfDec(h.albedo), seed, kept);
      }
      C = kept_c ? kept * PfHitExposure() : C;
    }
#if defined(PDZ_SHARC)
    if (!own_lit && (PF_TEST && int(rimc.x + 0.5) == 29) && pf_how == 0 && !kept_c && cone > 0.0)
    {
      float3 kept29;
      pf_why = PfCacheLook(h.P, PfKeyN(h), kept29) == 3 ? 1 : 2; // (testing)
    }
#endif
    pf_how = own_lit || pf_how != 0 ? pf_how : kept_c ? 1 : cone > 0.0 ? 2 : 3;
    if (own_lit || !kept_c)
    {
      float3 E = PfHitLight(h, ho, seed, !own_lit && sent == 0 ? paths : 1);
      if (own_lit)
      {
        L += own_w * E;
        break;
      }
      C = PfDec(h.albedo) * E + glow_c;
    }
    L += thr * C;
    if (rough || pm <= 0.0 || PtRand(seed) >= pm)
    {
      break;
    }
    own_geometry = gi;
    // (Sun 6 Dec, B group 2) one mirror ray for both terms, picked by their strength (gq = the gloss share's), each weighted
    // by its own colour over its chance: the gloss share spread by Rare's lobe. No gloss: gq = 0, exactly the mirror as before
    float gq = gm > 0.0 ? gm / fm : 0.0;
    bool lobe = gq > 0.0 && PtRand(seed) < gq;
    thr *= lobe ? PfDec(Fgv) / (pm * gq) : PfDec(F - Fgv) / (pm * max(1.0 - gq, 1e-4));
    if (!PfRoulette(thr, seed))
    {
      break; // (TRACK B: Russian roulette)
    }
    d = lobe ? PfLobeDir(reflect(d, h.N), h.N, h.expo, seed) : reflect(d, h.N);
    rough = lobe && trb.x > 0.5; // (TRACK B) a spread bounce: its path ends at what it meets
    cone = lobe ? max(cone, 0.6 / sqrt(max(h.expo, 0.0) + 1.0)) : cone;
    o = ho;
    ++sent;
  }
  pt_bump = 0.0;
  return L;
}
// (Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec, fri.y bit 256) Rare's live snow flakes are in the traced scene: one
// piece of tiny eight-sided hulls (instance mask 0x80, which no other instance has while they are in), world space, rebuilt
// every frame from Rare's particle buffers. A hull's mean shadow area is the flake's own (Rare's picture's opaque share of his
// quad), so every ray of the tracer (shadow, bounce, reflection) meets a flake as often as it should. Each vertex's second pair
// of numbers carries the flake: v0 (to last tick's place x, y), v1 (z, the flake's radius), v2 (age, the hull's radius).
// Seen directly (Rare's G-buffer has no flakes): a ray of the flakes' own mask from the eye; the flake is the ball inside its hull.
bool PfSnowOn() { return (fri.y & 256u) != 0u; }
struct PfFlake
{
  float t;    // along the eye's ray
  float3 c;   // its middle (view space)
  float r;    // its radius
  float ro;   // its hull's radius
  float3 dw;  // world: to its place at Rare's last tick
  float3 P;   // the point seen
  float3 N;   // the ball's normal there
  float3 col; // Rare's colour of it (the piece's material record: his flake picture's colour)
};
bool PfSnowSeen(float3 o, float3 d, float tmax, out PfFlake f)
{
  f.t = 0.0;
  f.c = f.dw = f.P = f.N = f.col = float3(0.0, 0.0, 0.0);
  f.r = f.ro = 0.0;
  RayDesc r;
  r.Origin = o;
  r.Direction = d;
  r.TMin = 2.0;
  r.TMax = tmax;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0x80, r);
  q.Proceed();
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return false;
  }
  uint sgi0 = q.CommittedInstanceID() + q.CommittedGeometryIndex();
  uint gf = geo.Load(sgi0 * 4);
  if ((gf & 0x80000000u) == 0u)
  {
    return false;
  }
  f.col = PfDec(saturate(asfloat(mats.Load3(sgi0 * 96 + 8))));
  uint v0 = (gf & 0x7FFFFFFFu) + q.CommittedPrimitiveIndex() * 3;
  float3 wa = asfloat(svtx.Load3(v0 * 20)), wb = asfloat(svtx.Load3(v0 * 20 + 20)), wc = asfloat(svtx.Load3(v0 * 20 + 40));
  float2 ua = asfloat(svtx.Load2(v0 * 20 + 12)), ub = asfloat(svtx.Load2(v0 * 20 + 32)), uc = asfloat(svtx.Load2(v0 * 20 + 52));
  float3 wm = (wa + wb + wc) / 3.0;
  float3 M = float3(dot(w2v[0].xyz, wm) + w2v[0].w, dot(w2v[1].xyz, wm) + w2v[1].w, dot(w2v[2].xyz, wm) + w2v[2].w);
  float3 wn = cross(wb - wa, wc - wa);
  float3 n = normalize(float3(dot(w2v[0].xyz, wn), dot(w2v[1].xyz, wn), dot(w2v[2].xyz, wn)));
  n = dot(n, d) > 0.0 ? -n : n; // (the face met from outside)
  f.ro = uc.y;
  f.r = ub.y;
  f.c = M - n * (f.ro * 0.57735);
  f.dw = float3(ua.x, ua.y, ub.x);
  float3 oc = o - f.c;
  float b = dot(oc, d), h = b * b - (dot(oc, oc) - f.r * f.r);
  if (h < 0.0)
  {
    return false; // (past the ball, through a corner of its hull)
  }
  f.t = -b - sqrt(h);
  if (f.t < r.TMin || f.t > tmax)
  {
    return false;
  }
  f.P = o + d * f.t;
  f.N = normalize(f.P - f.c);
  return true;
}
// The traced light a flake sends to the eye, before the exposure (Rare's light units x its colour, the caller's). A flake is a
// small white scatterer: it sends on the same share to every side, which is the mean of a matt ball's light over all its
// faces: a quarter of the light on a face turned to the lamp, for each lamp. So a flake between the eye and a lantern is lit
// too, as real ones are. Rare's sun / moon with its shadow ray; every lamp of the place (the light grid's cell at the flake)
// with a shadow ray to its middle (no chance in it: the flake is too small to average grain away); the bounced and sky
// light as two paths, up and down (ambient 1).
float3 PfSnowLight(PfFlake f, inout uint seed, int ambient)
{
  float lift = f.ro * 1.05 + 0.2; // (clear of its own hull)
  uint only = (uint(rnd.w + 0.5) >> 21) & 7u; // (Wed 30 Dec: rnd.w bits 21-23) // (testing: pdz_pt_snow_traced_view_Mon21Dec) 2 the moon / sun alone, 3 the lamps, 4 the bounced and sky light
  float3 e = only == 0u || only == 2u ? 0.25 * PfSun(f.c, sun.xyz, f.c + sun.xyz * lift, seed) : float3(0.0, 0.0, 0.0);
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (f.c - org) * inv;
  if ((only == 0u || only == 3u) && all(cf >= 0.0) && cf.x < float(dx) && cf.y < float(dy) && cf.z < float(dz))
  {
    uint3 ci = uint3(cf);
    uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
    [loop] for (uint k = 0; k < min(fc.y, 48u); ++k)
    {
      uint i = lidx.Load((fc.x + k) * 4);
      float3 tl = asfloat(lts.Load3(i * 128)) - f.c;
      float ll = length(tl);
      if (ll < 1e-3)
      {
        continue;
      }
      tl /= ll;
      float w;
      float4 lp;
      float3 c = PfDec(PfLight(i, f.c, tl, w, lp));
      if (w <= 0.0 || PfLum(c) <= 1e-7)
      {
        continue;
      }
      e += 0.25 * c * PfLampVisAt(i, f.c + tl * lift, lp.xyz, sgi.y);
    }
  }
  if ((ambient > 0 && only == 0u) || only == 4u)
  {
    // The mean over a small ball's whole surface of the light each side of it receives: sides picked evenly over the ball (so a
    // lit wall beside a flake counts as much as the sky above it; the same mean that gives a quarter for one direction's light).
    // Two sides a frame (measured: eight, in this pass and the before-see-through one, cost 1.4 ms on the flake pixels alone;
    // two cost about a quarter of that, with a little more grain on the dim flakes).
    float3 amb = float3(0.0, 0.0, 0.0);
    [loop] for (int s = 0; s < 2; ++s)
    {
      float z = 1.0 - 2.0 * PtRand(seed), a = 6.2831853 * PtRand(seed), q = sqrt(max(1.0 - z * z, 0.0));
      float3 n = float3(q * cos(a), q * sin(a), z);
      amb += PfIndirect(f.c, n, f.c + n * lift, seed, 1, 0.5);
    }
    e += 0.5 * amb;
  }
  return e;
}
// May a flake show along this ray from the eye? The mask made with the flakes each frame (after their vertices in svtx; the
// piece's geometry number + 1 in rnd.w's bits 4-19, 0 = no mask: every pixel looks): a bit for each tile of the view plane.
bool PfSnowNear(float3 d)
{
  uint g1 = (uint(rnd.w + 0.5) >> 4) & 0xFFFFu; // (Wed 30 Dec: rnd.w bits 4-19; fri.y's belong to others since 22 Dec)
  if (g1 == 0u || d.z > -1e-3)
  {
    return true;
  }
  float2 q = (d.xy / -d.z + float2(2.4, 1.44)) / 0.015;
  if (any(q < 0.0) || q.x >= 320.0 || q.y >= 192.0)
  {
    return true;
  }
  uint bit = uint(q.y) * 320u + uint(q.x);
  uint first = (geo.Load((g1 - 1u) * 4u) & 0x7FFFFFFFu) + 36864u;
  return ((svtx.Load(first * 20u + (bit >> 5) * 4u) >> (bit & 31u)) & 1u) != 0u;
}
// the flake seen at this pixel, if one is in front of Rare's surface there
bool PfSnowAtPixel(float2 su, out PfFlake f, out float3 d)
{
  float2 ndc = UvToNdc(su);
  d = normalize(float3(ndc * c0.xy * -1.0, -1.0));
  float z = ViewZ(su);
  if (!PfSnowNear(d))
  {
    f.t = 0.0;
    f.c = f.dw = f.P = f.N = f.col = float3(0.0, 0.0, 0.0);
    f.r = f.ro = 0.0;
    return false;
  }
  return PfSnowSeen(float3(0.0, 0.0, 0.0), d, min(z / d.z, 4000.0), f);
}
)HLSL";

// The trace: Rare's whole diffuse light for this pixel, one path a frame. Out: rgb the light (Rare's light-buffer
// units), a the view z (0 = no surface here: the sky, the gun).
const char kPfTrace[] = R"HLSL(
// (Sun 6 Dec) ReSTIR for Rare's placed lights (pdz_pt_restir_Sun06Dec; rst.x 1 = on, rst.y 1 = last frame's are valid):
// each pixel keeps its light pick (light, weight W, sample count M, the point's view z and normal) and takes last frame's
// pick of the same point into account; a pick whose shadow ray was blocked is kept with W 0 (others are preferred)
RWByteAddressBuffer rx_light : register(u6); // (Sun 6 Dec) RTXDI's direct light this frame (rxo.x): rgb + 1, 16 bytes a pixel
RWByteAddressBuffer rs_now : register(u1);
RWByteAddressBuffer rs_last : register(u2);
float PfTarget(uint i, float3 P, float3 N)
{
  float w;
  float4 lp;
  float3 lc = PfLight(i, P, N, w, lp);
  return w <= 0.0 ? 0.0 : (dbg.x > 1.0 ? max(PfLum(PfDec(lc)), 1e-9) : w);
}
// where a point of the static world was in last frame's view (w2v / pw2v: this frame's and last frame's camera)
float3 PfLastView(float3 p)
{
  float3 v = p - float3(w2v[0].w, w2v[1].w, w2v[2].w);
  float3 w = w2v[0].xyz * v.x + w2v[1].xyz * v.y + w2v[2].xyz * v.z;
  return float3(dot(pw2v[0].xyz, w) + pw2v[0].w, dot(pw2v[1].xyz, w) + pw2v[1].w, dot(pw2v[2].xyz, w) + pw2v[2].w);
}
uint PfLightId(uint i) { uint4 f = lts.Load4(i * 128 + 32); return (f.x * 0x9E3779B1u) ^ (f.y * 0x85EBCA77u) ^ (f.z * 0xC2B2AE3Du) ^ (i * 0x27D4EB2Fu) ^ 1u; }
// (Sun 6 Dec, batch A) the light of Rare's glowing pieces at o: four candidate points (a piece by brightness x triangles,
// a triangle of it, a point on that), one kept by its unshadowed light (brightness x the two cosines / distance^2), Rare's
// glow map read there, one shadow ray. The same light the first bounce found by chance before (it now skips them)
float3 PfGlowLight(float3 P, float3 N, float3 o, inout uint seed)
{
  uint n = glows.Load(0);
  if (n == 0u)
  {
    return float3(0.0, 0.0, 0.0);
  }
  uint ygi = 0, yprim = 0;
  float2 ybc = float2(0.0, 0.0);
  float3 yw = float3(0.0, 0.0, 1.0);
  float yd = 0.0, ycs = 0.0, ycx = 0.0, yph = 0.0, wsum = 0.0;
  [loop] for (int c = 0; c < 4; ++c)
  {
    float u = PtRand(seed);
    uint lo = 0, hi = n - 1;
    [loop] while (lo < hi)
    {
      uint mid = (lo + hi) >> 1;
      if (asfloat(glows.Load(16 + mid * 16 + 8)) > u)
      {
        hi = mid;
      }
      else
      {
        lo = mid + 1;
      }
    }
    uint4 e = glows.Load4(16 + lo * 16);
    float pg = asfloat(e.z) - (lo > 0 ? asfloat(glows.Load(16 + (lo - 1) * 16 + 8)) : 0.0);
    uint prim = min(uint(PtRand(seed) * float(e.y)), e.y - 1u);
    float3 A, B, C;
    PfTriangleAt(e.x, prim, A, B, C);
    float r1 = sqrt(PtRand(seed)), r2 = PtRand(seed);
    float2 bc = float2(r1 * (1.0 - r2), r1 * r2);
    float3 x = A + (B - A) * bc.x + (C - A) * bc.y;
    float3 nx = cross(B - A, C - A);
    float a2 = length(nx);
    float3 dv = x - o;
    float d2 = dot(dv, dv);
    if (a2 <= 1e-6 || pg <= 0.0 || d2 < 1.0)
    {
      continue;
    }
    float d = sqrt(d2);
    float3 w = dv / d;
    float cs = dot(N, w), cx = abs(dot(nx / a2, w));
    if (cs <= 0.0 || cx <= 0.0)
    {
      continue;
    }
    float pa = pg / (float(e.y) * 0.5 * a2); // the point's density over the pieces' area
    float ph = asfloat(e.w) * cs * cx / d2;
    float wj = ph / pa;
    wsum += wj;
    if (PtRand(seed) * wsum < wj)
    {
      ygi = e.x;
      yprim = prim;
      ybc = bc;
      yw = w;
      yd = d;
      ycs = cs;
      ycx = cx;
      yph = ph;
    }
  }
  if (wsum <= 0.0 || yph <= 0.0)
  {
    return float3(0.0, 0.0, 0.0);
  }
  PtHit h = PtSurface(o, yw, yd, ygi, yprim, ybc, 0.002);
  if (!(h.flags & 16u) || PfCardOnLamp(h.P))
  {
    return float3(0.0, 0.0, 0.0); // (a lamp's own shade: that lamp's light is Rare's placed light)
  }
  float3 f = PfDec(h.emissive * sgi.w) * ycs * ycx / (3.14159265 * yd * yd);
  return f * (wsum / (4.0 * yph)) * PfVis(o, yw, max(yd - 1.0, 0.0)) * pad[0].x;
}
float3 PfLocalReuse(float3 P, float3 N, float3 o, inout uint seed, float4 pos)
{
  // this frame's pick: every light of the cell, by its unshadowed light (as PfLocal)
  uint y = 0xFFFFFFFFu;
  float wsum = 0.0, py = 0.0;
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (all(cf >= 0.0) && cf.x < float(dx) && cf.y < float(dy) && cf.z < float(dz))
  {
    uint3 ci = uint3(cf);
    uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
    for (uint k = 0; k < fc.y; ++k)
    {
      uint i = lidx.Load((fc.x + k) * 4);
      float w = PfTarget(i, P, N);
      if (w <= 0.0)
      {
        continue;
      }
      wsum += w;
      if (PtRand(seed) * wsum < w)
      {
        y = i;
        py = w;
      }
    }
  }
  float M = 1.0;
  // last frame's pick of this point: where the point was in last frame's picture, if that pixel showed the same surface
  float3 Pl = PfLastView(P), Nl = PfLastView(P + N * 10.0) - Pl;
  Nl *= rsqrt(max(dot(Nl, Nl), 1e-12));
  float2 ul = ToUv(Pl);
  float2 pl = (ul + jit.xy) * (scn.z > 0.5 ? scn.xy : float2(1.0, 1.0)) * size.xy;
  if (rst.y > 0.5 && Pl.z < -1.0 && all(ul >= 0.0) && all(ul <= 1.0) && all(pl >= 0.0) && all(pl < size.xy))
  {
    uint at = (uint(pl.y) * uint(size.x) + uint(pl.x)) * 32;
    uint4 r = rs_last.Load4(at);
    uint4 g2 = rs_last.Load4(at + 16);
    float3 ns = float3(f16tof32(g2.y & 0xFFFFu), f16tof32(g2.y >> 16), asfloat(g2.z));
    if (r.x < uint(prm.w) && PfLightId(r.x) == r.w && abs(asfloat(g2.x) - Pl.z) < 0.05 * abs(Pl.z) + 5.0 && dot(ns, Nl) > 0.9)
    {
      float Mp = min(asfloat(r.z), 20.0);
      float pp = PfTarget(r.x, P, N);
      float wp = pp * asfloat(r.y) * Mp;
      M += Mp;
      if (wp > 0.0)
      {
        wsum += wp;
        if (PtRand(seed) * wsum < wp)
        {
          y = r.x;
          py = pp;
        }
      }
    }
  }
  float W = y != 0xFFFFFFFFu && py > 0.0 ? wsum / (M * py) : 0.0;
  float4 e = W > 0.0 ? PfLampOne(y, P, N, o, seed) : float4(0.0, 0.0, 0.0, 0.0);
  uint at = (uint(pos.y) * uint(size.x) + uint(pos.x)) * 32;
  rs_now.Store4(at, uint4(y, asuint(e.w > 0.0 ? W : 0.0), asuint(M), y != 0xFFFFFFFFu ? PfLightId(y) : 0u));
  rs_now.Store4(at + 16, uint4(asuint(P.z), f32tof16(N.x) | (f32tof16(N.y) << 16), asuint(N.z), 0u));
  return e.rgb * W;
}
// (Fri 18 Dec, pdz_pt_bounce_rare_level_Fri18Dec) Rare's EVEN light at a point of the picture, as light: its sky / ground
// colour times its painted mask, its sun program's shadow side, its fill lights (diffuse only) (PfRare above has the same terms)
static float3 plc_parts = float3(0.0, 0.0, 0.0); // (testing, view 39) its ambient, its sun's shadow side, its fill lights, each as light
float3 PfRareEven(float2 uv, float3 P, float3 N)
{
  float3 g0 = t_c.SampleLevel(s_pt, uv, 0.0).xyz;
  float3 even = lerp(hlo.rgb, hhi.rgb, dot(N, up.xyz) * 0.5 + 0.5) * g0.y, real = float3(0.0, 0.0, 0.0);
  float sl = dot(N, sun.xyz);
  plc_parts.r = PfLum(PfDec(max(even, 0.0)));
  float3 side = 0.7 * g0.y * (saturate(sl) * (1.0 - g0.x) * g0.y * lit.rgb + saturate(-sl) * lit.rgb), fills = float3(0.0, 0.0, 0.0);
  plc_parts.g = PfLum(PfDec(max(side, 0.0)));
  even += side;
  real += 0.7 * g0.y * saturate(sl) * g0.x * sunc.rgb * PfSunPattern(P);
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (all(cf >= 0.0) && cf.x < float(dx) && cf.y < float(dy) && cf.z < float(dz))
  {
    uint3 ci = uint3(cf);
    uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
    pf_fill = true;
    [loop] for (uint k = 0; k < fc.y; ++k)
    {
      uint i = lidx.Load((fc.x + k) * 4);
      if (asfloat(lts.Load(i * 128 + 112)) > 0.5 && asfloat(lts.Load(i * 128 + 120)) > 2.5 || asfloat(lts.Load(i * 128 + 124)) < 0.5)
      {
        continue; // (a flash light; a light Rare does not draw in this view)
      }
      float w;
      float4 lp;
      float3 li = PfLight(i, P, N, w, lp);
      even += lp.w < 0.5 ? li : float3(0.0, 0.0, 0.0);
      fills += lp.w < 0.5 ? li : float3(0.0, 0.0, 0.0);
      real += lp.w < 0.5 ? float3(0.0, 0.0, 0.0) : li;
    }
    pf_fill = false;
  }
  plc_parts.b = PfLum(PfDec(max(fills, 0.0)));
  even = max(even, 0.0);
  return PfDec(even); // (what Rare's picture has there with its lamps and its sun out)
}
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  if (rst.x > 0.5)
  {
    rs_now.Store4((uint(pos.y) * uint(size.x) + uint(pos.x)) * 32, uint4(0xFFFFFFFFu, 0u, 0u, 0u)); // (no pick here unless one is made below)
  }
  float3 P = ViewPos(uv);
  PfGunHit gh;
  bool gun = false;
  if (P.z < -1e6 || P.z > PF_NEAR || !PfNearOwn(pos, P)) // (Wed 23 Dec, FIXES item 1: the near answer, once a frame)
  {
    gun = P.z > -1e6 && PfGun(uv, P, gh);
    if (!gun)
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
  }
  float3 N = gun ? PfGunNormal(uv, PfGunSurface(P, gh).N) : pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv);
  float pz = P.z;
  // (Tue 8 Dec, TRACK B: pdz_pt_char_lamps_Tue08Dec, rxo.y / 256) which pixels weigh every lamp of their place (pf_all_lamps):
  // 1 = the moving models (characters, bodies that move, objects that move: the per-frame part of the traced scene, found by
  // a short ray from the eye round the surface seen) and the first-person gun and hands; 2 = every surface seen first
  uint chl = uint(rxo.y + 0.5) >> 8;
  bool all_lamps = chl >= 2u || (chl == 1u && gun);
  if (chl == 1u && !gun)
  {
    float lv = max(length(P), 1e-3), span = max(0.03 * lv, 3.0);
    RayDesc cr;
    cr.Origin = float3(0.0, 0.0, 0.0);
    cr.Direction = P / lv;
    cr.TMin = max(lv - span, 0.0);
    cr.TMax = lv + span;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> cq;
    cq.TraceRayInline(tlas, 0, 0xFD, cr);
    while (cq.Proceed())
    {
      if (cq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(cq.CandidateTriangleFrontFace()))
      {
        uint cgi = cq.CandidateInstanceID() + cq.CandidateGeometryIndex();
        if ((mats.Load(cgi * 96 + 4) & 2048u) == 0u && PtCandidate(cgi, cq.CandidatePrimitiveIndex(), cq.CandidateTriangleBarycentrics()))
        {
          cq.CommitNonOpaqueTriangleHit();
        }
      }
    }
    all_lamps = cq.CommittedStatus() == COMMITTED_TRIANGLE_HIT && cq.CommittedInstanceID() + cq.CommittedGeometryIndex() >= uint(stc.x + 0.5);
  }
  P = gun ? P : PfStart(P, N);
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u);
  float3 o = P + N * (gun ? 0.1 : PfLift(P.z));
  // (Wed 9 Dec, TRACK B: pdz_pt_terminator_Wed09Dec) Hanika's start at the surface seen first: its triangle found by a short ray
  // round the depth's point (as the lamp switch's), the point moved to the curve its corners' normals describe
  float3 hanika = float3(0.0, 0.0, 0.0); // (Sun 20 Dec, C4) kept past PfSeen below, which puts the start back on the triangle
  const bool first_round = (fri.w & 512u) != 0u;
  [branch] if ((PtTerminatorOn() || first_round) && !gun)
  {
    float lv = max(length(P), 1e-3), span = max(0.03 * lv, 3.0);
    RayDesc tr;
    tr.Origin = float3(0.0, 0.0, 0.0);
    tr.Direction = P / lv;
    tr.TMin = max(lv - span, 0.0);
    tr.TMax = lv + span;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> tq;
    tq.TraceRayInline(tlas, 0, 0xFD, tr);
    while (tq.Proceed())
    {
      if (tq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(tq.CandidateTriangleFrontFace()))
      {
        uint tgi = tq.CandidateInstanceID() + tq.CandidateGeometryIndex();
        if ((mats.Load(tgi * 96 + 4) & 2560u) == 0u && PtCandidate(tgi, tq.CandidatePrimitiveIndex(), tq.CandidateTriangleBarycentrics()))
        {
          tq.CommitNonOpaqueTriangleHit();
        }
      }
    }
    if (tq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      uint tgi = tq.CommittedInstanceID() + tq.CommittedGeometryIndex();
      float3 ng = N;
      float3 cA, cB, cC, na, nb, nc;
      if (PtCorners(tgi, tq.CommittedPrimitiveIndex(), ng, cA, cB, cC, na, nb, nc))
      {
        float3 fN = normalize(cross(cB - cA, cC - cA));
        fN = dot(fN, P) > 0.0 ? -fN : fN;
        float3 Pt = (P / lv) * tq.CommittedRayT(); // (the triangle's own point under the pixel)
        float3 Ph = PtTerminatorPoint(Pt, cA, cB, cC, na, nb, nc, tq.CommittedTriangleBarycentrics());
        o += (Ph - Pt) * step(0.0, dot(Ph - Pt, fN)); // (only ever up, off the surface)
        hanika = min(dot(na, ng), min(dot(nb, ng), dot(nc, ng))) > 0.5 ? (Ph - Pt) * step(0.0, dot(Ph - Pt, fN)) : hanika;
      }
    }
  }
  // (Sat 19 Dec night, item B, the tester: "odd shadows on Jo's hands", Nightclub 230: pdz_pt_hand_shadow_Sat19Dec, fri.w 8) the first-person
  // hands are a coarse mesh with smooth normals: along the edge of their own shadow whole triangles went dark (a grey diamond by the
  // thumb, wedges on the fingers). The same cure as above for them alone: the rays leave from the round surface the corners'
  // normals describe
  [branch] if (gun && (fri.w & 8u) != 0u)
  {
    float3 hA, hB, hC, ha, hb, hc, hg = N;
    if (PtCorners(gh.gi, gh.prim, hg, hA, hB, hC, ha, hb, hc))
    {
      float3 hN = normalize(cross(hB - hA, hC - hA));
      hN = dot(hN, N) < 0.0 ? -hN : hN;
      float3 Ph = PtTerminatorPoint(P, hA, hB, hC, ha, hb, hc, gh.bc);
      o += (Ph - P) * step(0.0, dot(Ph - P, hN));
      if ((fri.w & 1024u) != 0u)
      {
        pf_self_o = o;
        pf_self_g = hN;
        pf_self_s = normalize((1.0 - gh.bc.x - gh.bc.y) * ha + gh.bc.x * hb + gh.bc.y * hc);
      }
    }
  }
  o = gun ? o : PfSeen(P, o);
  [branch] if (first_round && !gun && dot(hanika, hanika) > 1e-6)
  {
    // (never through another surface: that was the Bridge rock's light leak, F12 264)
    float hl = length(hanika);
    if (PfVisMask(o, hanika / hl, hl * 1.05 + 0.2, 0xFD) > 0.5)
    {
      o += hanika;
    }
  }
  // (Sun 20 Dec, part A, the tester: "irises dark and dull": pdz_pt_eye_light_Sun20Dec, fri.w 256) an eyeball lies behind its lids and
  // the brow, which Rare's light passes through: the rays leave from in front of them. Asked near the eye only (6 m)
  [branch] if (!gun && (fri.w & 256u) != 0u && abs(P.z) < 600.0)
  {
    float el = max(length(P), 1e-3);
    RayDesc er;
    er.Origin = float3(0.0, 0.0, 0.0);
    er.Direction = P / el;
    er.TMin = max(el - 1.5, 0.0);
    er.TMax = el + 1.5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> eq;
    eq.TraceRayInline(tlas, 0, 0xFD, er);
    while (eq.Proceed())
    {
      if (eq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(eq.CandidateTriangleFrontFace()))
      {
        uint egi = eq.CandidateInstanceID() + eq.CandidateGeometryIndex();
        if ((mats.Load(egi * 96 + 4) & 2560u) == 0u && PtCandidate(egi, eq.CandidatePrimitiveIndex(), eq.CandidateTriangleBarycentrics()))
        {
          eq.CommitNonOpaqueTriangleHit();
        }
      }
    }
    if (eq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      uint egi = eq.CommittedInstanceID() + eq.CommittedGeometryIndex();
      if (PfBodyKind(egi) == 2u)
      {
        uint gf = geo.Load(egi * 4), v0 = (gf & 0x7FFFFFFFu) + eq.CommittedPrimitiveIndex() * 3;
        bool st = (gf & 0x80000000u) != 0u;
        float2 eu = frac(asfloat(st ? svtx.Load2(v0 * 20 + 12) : so.Load2(v0 * 32 + 16))); // (the eye's quarter of the small-parts texture)
        o += eu.x <= 0.5 && eu.y >= 0.5 ? N * 3.0 : float3(0.0, 0.0, 0.0);
      }
    }
  }
  if (!gun)
  {
    pf_hair_o = o; // (Wed 16 Dec, part C)
    pf_hair_p = P;
  }
  if (cg.w > 0.5)
  {
    pf_mask0 = 0.7 * t_c.SampleLevel(s_pt, uv, 0.0).y;
  }
  int view = int(rimc.x + 0.5);
  float3 E = float3(0.0, 0.0, 0.0);
#if defined(PDZ_SHARC)
  if (PF_TEST && (view == 26))
  {
    // (Mon 7 Dec, TRACK B, testing: pdz_pt_sharc_Mon07Dec) what NVIDIA's SHaRC cache keeps for the surface seen (the light it
    // sends back: its colour x the light on it), asked as a path would ask: at the point and with the normal a ray from the
    // eye finds (the cache's key has the normal's signs in it). Red = the cache is off, magenta = no entry for the place,
    // yellow = an entry with no samples yet, blue = the eye's ray met nothing
    float3 kept = float3(0.0, 0.0, 0.0);
    float3 d26 = normalize(P);
    RayDesc r26;
    r26.Origin = float3(0.0, 0.0, 0.0);
    r26.Direction = d26;
    r26.TMin = max(length(P) - max(0.03 * length(P), 3.0), 0.0); // (from just before the surface seen: the eye is inside Jo's hidden body)
    r26.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q26;
    q26.TraceRayInline(tlas, 0, 0xFD, r26);
    PT_PROCEED_GLOW(q26, 150.0);
    if (q26.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 4.0, pz);
    }
    PtHit h26 = PtSurface(r26.Origin, d26, q26.CommittedRayT(), q26.CommittedInstanceID() + q26.CommittedGeometryIndex(),
                          q26.CommittedPrimitiveIndex(), q26.CommittedTriangleBarycentrics(), 0.25);
    int why = PfCacheLook(h26.P, PfKeyN(h26), kept);
    return float4(why == 3 ? kept : why == 2 ? float3(4.0, 4.0, 0.0) : why == 1 ? float3(4.0, 0.0, 4.0) : float3(4.0, 0.0, 0.0), pz);
  }
#endif
  if (PF_TEST && (view == 21))
  {
    // (Sun 6 Dec, CLUB, testing) the glow of the surface seen, as the traced light takes it (Rare's glow colour x its glow map,
    // as light): red = that light / (1 + it), green = the glow colour alone / 16, blue = a glow card
    float3 dv = normalize(P);
    RayDesc r21;
    r21.Origin = P - dv * 10.0; // (from just before the surface: the eye stands inside the player's hidden body)
    r21.Direction = dv;
    r21.TMin = 0.0;
    r21.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q21;
    q21.TraceRayInline(tlas, 0, 0xFD, r21);
    PT_PROCEED_GLOW(q21, 150.0); // (what a bounce ray meets: glow cards and cut-outs as the light's rays take them)
    if (q21.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 0.0, pz);
    }
    uint g21 = q21.CommittedInstanceID() + q21.CommittedGeometryIndex();
    PtHit h21 = PtSurface(r21.Origin, dv, q21.CommittedRayT(), g21, q21.CommittedPrimitiveIndex(), q21.CommittedTriangleBarycentrics(), 0.001);
    float e21 = PfLum(PfDec(h21.emissive * sgi.w));
    float c21 = (mats.Load(g21 * 96 + 4) & 16u) != 0u ? PfLum(asfloat(mats.Load3(g21 * 96 + 20))) : 0.0;
    return float4(e21 / (1.0 + e21), saturate(c21 / 16.0), (h21.flags & 256u) != 0u ? 0.6 : 0.0, pz);
  }
  if (PF_TEST && (view == 44))
  {
    // (Tue 22 Dec, testing: pdz_pt_bounce_even_specks_Tue22Dec) how much of a place's bounced light comes in samples above the limit:
    // red = that share (full red = all of it), green = the place's traced mean x 32, blue = Rare's even light there x 32
    float3 k41 = float3(0.0, 0.0, 0.0);
    if (PlcOn() && cg.w > 0.5)
    {
      float3 ev41 = PfRareEven(uv, P, N);
      PlcShare(P, N, seed);
      k41 = plc_known ? float3(saturate(1.0 - PfLum(plc_lo) / max(PfLum(plc_t), 1e-7)), PfLum(plc_t) * 32.0, PfLum(ev41) * 32.0) : float3(0.0, 0.0, 1.0);
      if (((uint(pos.x) + 4u * uint(pos.y) + uint(prm.z) * 7u) & 15u) == 0u)
      {
        float3 e41 = PfIndirect(P, N, o, seed, clamp(int(rimc.y + 0.5), 1, 4), 0.0);
        PlcLearn(P, N, ev41, pf_ind_raw, pf_ind_lim, seed);
      }
    }
    return float4(PfEnc(saturate(k41)), pz);
  }
  if (PF_TEST && (view >= 38 && view <= 40))
  {
    // (Fri 18 Dec, testing: the bounced light's level by place) 38 the share the bounced light keeps (white = all of it), 39 Rare's
    // even light at this point, 40 the traced bounced light's learnt mean over this place (both as light x 4)
    float3 k38 = float3(1.0, 1.0, 1.0);
    if (PlcOn() && cg.w > 0.5)
    {
      float3 m38 = float3(0.0, 0.0, 0.0), n38 = float3(0.0, 0.0, 0.0);
      float3 ev = PfRareEven(uv, P, N);
      if (PF_TEST && (view == 38))
      {
        k38 *= PlcShare(P, N, seed);
      }
      else if (view == 39)
      {
        k38 = plc_parts * 8.0;
      }
      else
      {
        PlcLook(PlcKey(PfNeeWorld(P), 800.0, 7u), m38, n38);
        k38 = float3(PfLum(m38), PfLum(n38), 0.0) * 8.0;
      }
      if (((uint(pos.x) + 4u * uint(pos.y) + uint(prm.z) * 7u) & 15u) == 0u)
      {
        float3 e38 = PfIndirect(P, N, o, seed, clamp(int(rimc.y + 0.5), 1, 4), 0.0);
        PlcLearn(P, N, ev, pf_ind_raw, pf_ind_lim, seed);
      }
    }
    return float4(k38, pz);
  }
  if (PF_TEST && (view == 13))
  {
    // (testing) what keeps the directional light out: red = its distance (full = 20 m), green = of the static scene, blue = of this frame
    if (dot(N, sun.xyz) <= 0.0)
    {
      return float4(0.0, 0.0, 0.0, P.z);
    }
    RayDesc sr;
    sr.Origin = o;
    sr.Direction = sun.xyz;
    sr.TMin = 0.0;
    sr.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> sq;
    sq.TraceRayInline(tlas, 0, 0xFF, sr);
    sq.Proceed();
    if (sq.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.5, 0.5, 0.5, P.z);
    }
    uint sgi2 = sq.CommittedInstanceID() + sq.CommittedGeometryIndex();
    bool st2 = sgi2 < uint(stc.x + 0.5);
    float v2 = 0.2 + 0.6 * float((sgi2 * 2654435761u) >> 24) / 255.0;
    return float4(saturate(sq.CommittedRayT() / 2000.0), st2 ? v2 : 0.0, st2 ? 0.0 : v2, P.z);
  }
  if (PF_TEST && (view == 41))
  {
    // (testing, Fri 18 Dec, item B) how far the traced surface lies from the point the depth buffer gives, along the eye's ray (full
    // = 10 cm): red = the traced surface is nearer the eye, blue = further away. Green = the point's own sun ray is stopped within
    // 10 cm: full = by a piece only the shadow rays see, 0.6 = by a cut-out piece, 0.3 = by a solid one
    float lv41 = max(length(P), 1e-3), span41 = max(0.01 * lv41, 3.0);
    RayDesc r41;
    r41.Origin = float3(0.0, 0.0, 0.0);
    r41.Direction = P / lv41;
    r41.TMin = max(lv41 - span41, 0.0);
    r41.TMax = lv41 + span41;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q41;
    q41.TraceRayInline(tlas, 0, 0xFD, r41);
    while (q41.Proceed())
    {
      uint gi41 = q41.CandidateInstanceID() + q41.CandidateGeometryIndex();
      if (q41.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q41.CandidateTriangleFrontFace()) && (mats.Load(gi41 * 96 + 4) & 2560u) == 0u)
      {
        q41.CommitNonOpaqueTriangleHit();
      }
    }
    bool hit41 = q41.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    float off41 = hit41 ? q41.CommittedRayT() - lv41 : 0.0, g41 = 0.0;
    [branch] if (dot(N, sun.xyz) > 0.0)
    {
      RayDesc s41;
      s41.Origin = o;
      s41.Direction = sun.xyz;
      s41.TMin = 0.0;
      s41.TMax = 10.0;
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> a41, b41;
      a41.TraceRayInline(tlas, 0, 0xFF, s41);
      a41.Proceed();
      b41.TraceRayInline(tlas, 0, 0xFD, s41);
      b41.Proceed();
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> c41;
      c41.TraceRayInline(tlas, 0, 0xFD, s41);
      c41.Proceed();
      g41 = a41.CommittedStatus() != COMMITTED_TRIANGLE_HIT ? 0.0 : b41.CommittedStatus() != COMMITTED_TRIANGLE_HIT ? 1.0 : c41.CommittedStatus() != COMMITTED_TRIANGLE_HIT ? 0.6 : 0.3;
    }
    return hit41 ? float4(saturate(-off41 / 10.0), g41, saturate(off41 / 10.0), P.z) : float4(0.5, g41, 0.5, P.z); // (magenta = nothing traced near it)
  }
  if (PF_TEST && (view == 17))
  {
    // (testing) where a pixel's rays start: red = the edge check moved the start, by how much (full = 5 cm); green = the start
    // without that check lay behind something the eye sees; blue = how near the next thing is, straight off the surface (full = touching)
    float3 o17 = P + N * (gun ? 0.1 : PfLift(P.z));
    RayDesc r17;
    r17.Origin = o;
    r17.Direction = N;
    r17.TMin = 0.0;
    r17.TMax = 20.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> q17;
    q17.TraceRayInline(tlas, 0, 0xFD, r17);
    q17.Proceed();
    float off17 = length(o - o17);
    return float4(saturate(off17 / 5.0), off17 > 0.05 ? 0.5 : 0.0, q17.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1.0 - q17.CommittedRayT() / 20.0 : 0.0, pz);
  }
  if (PF_TEST && (view == 12))
  {
    // (testing) red = Rare's own shadow map lets the directional light through, green = the traced scene does, blue = the local lights
    float4 m4 = cg.w > 0.5 ? t_c.SampleLevel(s_pt, uv, 0.0) : float4(0.0, 0.0, 0.0, 0.0);
    float nl = dot(N, sun.xyz);
    return float4(0.6 * m4.x, nl > 0.0 ? 0.6 * PfVisSun(o, sun.xyz) : 0.0, saturate(PfLum(PfLocal(P, N, o, seed, 2))), P.z);
  }
  if (PF_TEST && (view == 10))
  {
    // (testing) the traced scene against the picture: red = the picture has a surface here and the traced scene does not
    // (or only behind it), blue = the traced scene has something in front of it, green = they agree
    RayDesc er;
    er.Origin = float3(0.0, 0.0, 0.0);
    er.Direction = normalize(P);
    er.TMin = min(100.0, 0.9 * length(P)); // (not the player's own body)
    er.TMax = 1e6;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> eq;
    eq.TraceRayInline(tlas, 0, 0xFD, er);
    PT_PROCEED_GLOW(eq, 150.0);
    float want = length(P), got = eq.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? eq.CommittedRayT() : 1e9, tol = 0.01 * want + 3.0;
    return float4(got > want + tol ? 1.0 : 0.0, abs(got - want) <= tol ? 0.25 : 0.0, got < want - tol ? 1.0 : 0.0, P.z);
  }
  if (PF_TEST && (view == 11))
  {
    // (testing) the traced scene from 3 m ahead of the eye, looking back: the player as reflections see them (texture
    // colours, evenly lit)
    float3 pd = normalize(P);
    RayDesc br;
    br.Origin = float3(0.0, -60.0, -300.0);
    br.Direction = float3(-pd.x, pd.y, -pd.z);
    br.TMin = 0.0;
    br.TMax = 600.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> bq;
    bq.TraceRayInline(tlas, 0, 0xFD, br);
    PT_PROCEED(bq);
    if (bq.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 0.1, P.z);
    }
    PtHit bh = PtSurface(br.Origin, br.Direction, bq.CommittedRayT(), bq.CommittedInstanceID() + bq.CommittedGeometryIndex(),
                         bq.CommittedPrimitiveIndex(), bq.CommittedTriangleBarycentrics(), 0.002);
    return float4((bh.albedo + 0.03) * (0.2 + 0.8 * saturate(dot(bh.N, -br.Direction))), P.z);
  }
  if (PF_TEST && (view == 9))
  {
    // (testing) gaps in the traced scene: red the sun reaches this point, green the share of rays that leave the scene
    // straight from here, blue Rare's painted mask (1 = its artists let the sun and sky in here)
    float3 d = PfCosine(N, seed);
    RayDesc gr;
    gr.Origin = o;
    gr.Direction = d;
    gr.TMin = 0.0;
    gr.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> gq;
    gq.TraceRayInline(tlas, 0, 0xFD, gr);
    PT_PROCEED_GLOW(gq, 150.0);
    float sv = dot(N, sun.xyz) > 0.0 && PfLum(sunc.rgb) > 1e-5 ? PfVisSun(o, sun.xyz) : 0.0;
    return float4(sv, gq.CommittedStatus() != COMMITTED_TRIANGLE_HIT ? 1.0 : 0.0, pf_mask0 / 0.7, P.z);
  }
  if (PF_TEST && (view == 31 || view == 32))
  {
    // (Thu 10 Dec, testing: the bounce's sources, the tester 04:19) the first bounce's light on this surface, 4 paths, as luminance:
    // red = lamp light sent back by surfaces within 100 cm (view 32: 30 cm) of one of Rare's lights (a lamp's own fitting,
    // the rail under it), green = lamp light sent back by surfaces further off, blue = the sky the rays leave to and the
    // sun / moon sent back by the surfaces met. Light (not a screen value)
    float near31 = view == 32 ? 30.0 : 100.0;
    float3 E31 = float3(0.0, 0.0, 0.0);
    [loop] for (int k31 = 0; k31 < 4; ++k31)
    {
      float3 d31 = PfCosine(N, seed);
      RayDesc r31;
      r31.Origin = o;
      r31.Direction = d31;
      r31.TMin = 0.0;
      r31.TMax = 1e5;
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q31;
      q31.TraceRayInline(tlas, 0, 0xFD, r31);
      PT_PROCEED_GLOW(q31, 150.0);
      if (q31.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      {
        E31.b += PfLum(PfSky(d31, true));
        continue;
      }
      PtHit h31 = PtSurface(o, d31, q31.CommittedRayT(), q31.CommittedInstanceID() + q31.CommittedGeometryIndex(), q31.CommittedPrimitiveIndex(),
                            q31.CommittedTriangleBarycentrics(), 0.25);
      if (h31.flags & 256u)
      {
        continue;
      }
      float3 a31 = PfDec(h31.albedo);
      float3 ho31 = h31.Po + h31.N * PfLiftHit(h31.P.z);
      E31.b += PfLum(a31 * PfSun(h31.P, h31.N, ho31, seed));
      pf_bounce_hit = true; // (pdz_pt_lamp_fitting_once_Thu10Dec, as the bounce has it)
      float lamp31 = PfLum(a31 * PfLocal(h31.P, h31.N, ho31, seed, 1));
      pf_bounce_hit = false;
      E31.r += PfNearLampR(h31.P, near31) ? lamp31 : 0.0;
      E31.g += PfNearLampR(h31.P, near31) ? 0.0 : lamp31;
    }
    return float4(E31 * 0.25 * pad[0].x, pz);
  }
  // (Sun 6 Dec, batch A) Rare's glowing pieces as lights (pdz_pt_glow_lights_Sun06Dec): picked here, so the first bounce
  // below skips them (in every view, or the light would count twice or not at all). Views: 1 (direct) and 6 (glowing
  // surfaces' light) have the pick, 2 (bounced) has not, 20 is the pick alone
  pf_glow_lights = fmod(rst.w, 2.0) > 0.5 && !gun;
  pf_objs = !gun; // (TRACK B, step 4) the glow objects: as the glow pick, not for the first-person gun's pixels
  if (PF_TEST && (view == 28))
  {
    // (TRACK B, testing) the glow objects: the object picked as this surface's light, in a colour of its own, as bright as
    // its light here
    float3 gl = PfGlowObj(P, N, o, seed, 4);
    uint hc = PtHash(pf_obj_pick * 2654435761u + 12345u);
    float3 oc = 0.15 + float3(float(hc & 255u), float((hc >> 8) & 255u), float((hc >> 16) & 255u)) / 255.0;
    return float4(pf_obj_pick == 0xFFFFFFFFu ? float3(0.0, 0.0, 0.0) : oc * saturate(0.05 + 40.0 * PfLum(gl)), pz);
  }
  // (Sun 6 Dec) RTXDI's passes found this pixel's lamp and glowing-piece light (with its shadow) already
  bool rx = rxo.x > 0.5 && !gun;
  // (Mon 7 Dec, part 4, pdz_pt_paths_Mon07Dec) 1, 2 or 4 independent paths a pixel, averaged here and handed to the denoiser as
  // one picture (NVIDIA's guide: independent samples, nothing carried over from other frames). RTXDI's and ReSTIR's answers
  // are one sample each: the first path takes them, the others pick their lamps afresh
  int paths = clamp(int(ppx.x + 0.5), 1, 4);
  // (Mon 7 Dec, part 6, testing: pdz_pt_noise_measure_Mon07Dec) the measurement's own passes trace one source of the light
  // alone (ppx.w: 1 lamps and lasers, 2 glowing surfaces, 3 sun / moon, 4 bounced light and sky); 0 = everything, as always
  int only = int(ppx.w + 0.5) & 15;
  pf_only = only;
  pf_part = (int(ppx.w + 0.5) >> 4) & 15; // (Tue 8 Dec, TRACK B, testing: pdz_pt_noise_part_Tue08Dec; 0 in the picture's own trace)
  // (Thu 10 Dec, TRACK C: pdz_pt_bounce_dark_extra_Thu10Dec, ppx.w bits 8-10) extra bounce rays where a path finds no direct light
  int dark_extra = (int(ppx.w + 0.5) >> 8) & 7;
  if (only == 5)
  {
    // (testing) 5 = no light at all: the samples RTXDI's pick of this pixel stands on (its record's fourth word, bits 16-31)
    float m = rx ? float(rx_light.Load((uint(pos.y) * uint(size.x) + uint(pos.x)) * 16u + 12u) >> 16) : 0.0;
    return float4(m, m, m, pz);
  }
  // (TRACK B: pdz_pt_nee_cache_Mon07Dec) the NEE cache: the cell this surface reads, and the cell its finds are noted in
  // (Remix's jitter: neighbours share). The noise measurement's own traces read it but note nothing
  bool nee_on = PfNeeOn() && !gun && !rx && glows.Load(0) != 0u;
  if (nee_on)
  {
    uint j1 = PfNeeBit(2u) ? 0u : PtHash(seed ^ 0x9E3779B9u), j2 = PfNeeBit(2u) ? 0u : PtHash(seed ^ 0x7F4A7C15u);
    pf_nee_cell = int(PfNeeCellOf(P, j1));
    pf_nee_feed = PfNeeCellOf(P, j2);
    pf_nee_quiet = only != 0;
    pf_nee_pick_note = ((uint(pos.x) + uint(pos.y)) & 3u) == 0u;
  }
  // (Wed 9 Dec, TRACK B: pdz_pt_leaf_through_Wed09Dec, rf2.z bit 2) Rare's foliage as a thin translucent surface: how much light
  // passes through it is Rare's own per-material amount (its G-buffer RT0.a, what its sun pass lights a leaf from behind with)
  float leaf_t = (uint(rf2.z + 0.5) & 2u) != 0u && !gun && cg.w > 0.5 ? saturate(t_c.SampleLevel(s_pt, uv, 0.0).a) : 0.0;
  // (Thu 10 Dec, TRACK C: pdz_pt_frosted_panes_Thu10Dec, rf2.z value 4096; was 8, moved at the p42 merge) a frosted pane (flag 0x10000000) is found by the same short ray
  bool frost_on = (uint(rf2.z + 0.5) & 4096u) != 0u && !gun;
  // (trackB_lf1_temple: Rare gives some STONE that value too - the Temple's walls let the sun through.) Only a cut-out piece
  // (Rare's alpha-tested leaves, flags 2 + 32; not blended hair): the surface seen, found by a short ray round the depth's point
  bool frost_hit = false; // (Tue 22 Dec, item 2c) the surface seen is a frosted pane
  [branch] if (leaf_t > 0.0 || frost_on)
  {
    float lv = max(length(P), 1e-3), span = max(0.03 * lv, 3.0);
    RayDesc lr;
    lr.Origin = float3(0.0, 0.0, 0.0);
    lr.Direction = P / lv;
    lr.TMin = max(lv - span, 0.0);
    lr.TMax = lv + span;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> lq;
    lq.TraceRayInline(tlas, 0, 0xFD, lr);
    while (lq.Proceed())
    {
      if (lq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(lq.CandidateTriangleFrontFace()))
      {
        uint lgi = lq.CandidateInstanceID() + lq.CandidateGeometryIndex();
        if ((mats.Load(lgi * 96 + 4) & 2560u) == 0u && PtCandidate(lgi, lq.CandidatePrimitiveIndex(), lq.CandidateTriangleBarycentrics()))
        {
          lq.CommitNonOpaqueTriangleHit();
        }
      }
    }
    uint lf = lq.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? mats.Load((lq.CommittedInstanceID() + lq.CommittedGeometryIndex()) * 96 + 4) : 0u;
    leaf_t = (lf & 34u) == 34u && (lf & 4112u) != 4096u ? leaf_t : 0.0;
    // (TRACK C) a frosted pane: the light on its other side passes through whole (times its colour, as the light on its front)
    leaf_t = frost_on && (lf & 0x10000010u) == 0x10000000u ? 1.0 : leaf_t;
    frost_hit = frost_on && (lf & 0x10000010u) == 0x10000000u;
  }
  float3 leaf_n = -N, leaf_o = P - N * PfLift(P.z); // (its other side: N faces the eye, as Rare's light programs turn it)
  [loop] for (int pi = 0; pi < paths; ++pi)
  {
    bool first = pi == 0;
    float3 E_was = E; // (Tue 22 Dec, item 2c) the sum before this path's light on the surface's front
    bool direct_found = true; // (Thu 10 Dec, TRACK C) false: this path's sun, lamps and lasers gave nothing here
    if (view != 2 && view != 6 && view != 20)
    {
      float3 sun_l = PfSun(P, N, o, seed); // (first: the random numbers in the order they always were)
      pf_all_lamps = all_lamps;
      float3 local = rx && first ? asfloat(rx_light.Load3((uint(pos.y) * uint(size.x) + uint(pos.x)) * 16u))
                                 : (rst.x > 0.5 && !gun && first ? PfLocalReuse(P, N, o, seed, pos) : PfLocal(P, N, o, seed, int(sgi2.x + 0.5)));
      pf_all_lamps = false;
      float3 las = PfLasers(P, N, o, seed);
      pf_direct_l = gun ? 0.0 : PfLum(max(sun_l + local + las, 0.0)); // (Fri 18 Dec)
      direct_found = max(max(sun_l + local + las, 0.0).r, max(max(sun_l + local + las, 0.0).g, max(sun_l + local + las, 0.0).b)) > 0.0;
      if (only == 0)
      {
        E += sun_l + local + las;
      }
      else
      {
        // RTXDI's one answer is a lamp's light or a glowing triangle's (its record's fourth word, bits 8-9: 1 / 2)
        uint rk = rx && first ? (rx_light.Load((uint(pos.y) * uint(size.x) + uint(pos.x)) * 16u + 12u) >> 8) & 3u : 1u;
        E += only == 1 ? (rk != 2u ? local : float3(0.0, 0.0, 0.0)) + las
                       : only == 2 ? (rk == 2u && PfPart(8) ? local : float3(0.0, 0.0, 0.0)) : only == 3 ? sun_l : float3(0.0, 0.0, 0.0);
      }
    }
    if (pf_glow_lights && view != 2 && !(rx && first) && (only == 0 || only == 2) && PfPart(8))
    {
      E += PfGlowLight(P, N, o, seed);
    }
    if (PfObjOn() && view != 2 && !(rx && first) && (only == 0 || only == 2) && PfPart(8)) // (RTXDI's answer has the glowing pieces' light)
    {
      // (TRACK B, step 4) the glowing objects' light on the surface seen: one pick of four candidates, one shadow ray
      pf_obj_first = true;
      E += PfGlowObj(P, N, o, seed, 4) * pad[0].x;
      pf_obj_first = false;
    }
    if (view != 1 && view != 20 && (only == 0 || only == 2 || only == 4))
    {
      // (Thu 10 Dec, TRACK C: pdz_pt_bounce_dark_extra_Thu10Dec) no direct light found here (a room lit only by bounce): the
      // bounced light is the mean of 1 + dark_extra independent rays. The choice depends only on the direct light's own
      // samples, never on the bounce's, so the mean is unchanged; only its grain falls (as 1 / sqrt(1 + dark_extra))
      int nb = !direct_found && !gun ? 1 + dark_extra : 1;
      float3 Ei = float3(0.0, 0.0, 0.0);
      pf_even = (wed.w & 4u) != 0u && view != 6 ? PfDec(lerp(hlo.rgb, hhi.rgb, dot(N, up.xyz) * 0.5 + 0.5) * saturate(pf_mask0 / 0.7)) : float3(0.0, 0.0, 0.0);
      [loop] for (int bi = 0; bi < nb; ++bi)
      {
        Ei += PfIndirect(P, N, o, seed, clamp(int(rimc.y + 0.5), 1, 4), 0.0);
      }
      pf_even = float3(0.0, 0.0, 0.0);
      pf_direct_l = 0.0;
      E += Ei / float(nb);
      // (Fri 18 Dec, pdz_pt_bounce_rare_level_Fri18Dec) one pixel in sixteen, another one every frame, teaches its place
      // (Fri 25 Dec, pdz_pt_bounce_learn_block_Fri25Dec: fri.y bits 19-21 = b) THE SAME PIXELS, TAUGHT IN BLOCKS. One pixel in
      // sixteen spread evenly put a teaching pixel in every group of pixels the card works through together, and the whole group
      // waits while its one pixel teaches: measured 0.5 ms a frame (Nightclub start) for a sixteenth of the pixels. With b the
      // pixels that teach in a frame are whole blocks of 2^b x 2^b, one block in sixteen, another one every frame: every pixel
      // still teaches once in sixteen frames and a place gets as many samples as before, but most groups are all teaching or
      // not at all. 0 = single pixels, as before
      uint lb = (fri.y >> 19) & 7u;
      if ((fri.x & 2u) != 0u && (fri.y & 0x40000u) == 0u && PlcOn() && first && !gun && cg.w > 0.5 && only == 0 && (((uint(pos.x) >> lb) + 4u * (uint(pos.y) >> lb) + uint(prm.z) * 7u) & 15u) == 0u) // (testing, pdz_pt_plc_test_Fri25Dec bit 4: nothing learnt here)
      {
        uint sd = PtHash(seed ^ 0x6C8E9CF5u);
        PlcLearn(P, N, PfRareEven(uv, P, N), pf_ind_raw, pf_ind_lim, sd);
      }
      if (nee_on && only != 4 && PfPart(9))
      {
        E += PfNeeLight(P, N, o, seed); // (TRACK B) the NEE cache's pick: one glowing triangle, one shadow ray
      }
    }
    // (Tue 22 Dec, item 2c: pdz_pt_frosted_pass_only_Tue22Dec, fri.y bit 15) THE MANSION'S ROUND FROSTED PANES, PALE FROM THE
    // COURTYARD (marks 545-550) where Rare's are dark. A frosted pane took the light on its front whole AND the light behind it
    // whole: twice the light there is. A thin sheet that passes a share of the light behind it can give back at most the rest
    // of the light on its front; these panes pass it whole (Track C), so the front gives none: seen from the lit side of a dark
    // room the pane is dark, seen from the room it shows the moon behind it, as before
    if (frost_hit && (fri.y & 32768u) != 0u)
    {
      E = E_was + (E - E_was) * (1.0 - leaf_t);
    }
    // (Wed 9 Dec, TRACK B: pdz_pt_leaf_through_Wed09Dec) the light on the leaf's other side, through it: the sun (one shadow ray
    // from that side) and the sky / bounced light of the hemisphere behind it (one path, one bounce)
    if (leaf_t > 0.004)
    {
      if (view != 2 && view != 6 && view != 20 && (only == 0 || only == 3))
      {
        E += leaf_t * PfSun(P, leaf_n, leaf_o, seed);
      }
      if (view != 1 && view != 20 && (only == 0 || only == 2 || only == 4))
      {
        E += leaf_t * PfIndirect(P, leaf_n, leaf_o, seed, 1, 0.0);
      }
    }
  }
  pf_nee_cell = -1;
  E /= float(paths);
  return float4(E, pz);
}
)HLSL";

// (Mon 7 Dec, part 6, testing: pdz_pt_noise_measure_Mon07Dec) The noise measurement's sums, one target pixel for every
// cg.x-th pixel of the measured picture each way. t_a the picture to measure (one frame's sample), t_b the sums so far
// (prm.x 1 = there are some), t_c the surface's colour (Ray Reconstruction's diffuse colour guide; prm.y >= 1 = the sample is
// light on a surface: times that colour, so it counts as it does in the picture), t_d the exposure (prm.y >= 2: times it).
// The value is the sample's brightness (light, not a screen value). Out: x the sum, y the sum of squares, z this frame's
// value, w the sum of squared changes from one frame to the next (half its mean is the noise's variance even where the
// scene itself changes slowly: a moving club light does not count as noise).
const char kPfNoise[] = R"HLSL(
// the measured value at a pixel of the sample: its colour as it counts in the picture
float3 NoiseValue(int2 sp)
{
  float3 c = t_a.Load(int3(sp, 0)).rgb;
  if (cg.w > 0.5)
  {
    c = PfDec(max(c, 0.0)); // (Tue 8 Dec, TRACK B) a screen-coded sample (the reflection pass's, the glass pass's): as light
  }
  if (prm.y > 0.5 && prm.y < 2.5)
  {
    c *= PfDec(t_c.Load(int3(sp, 0)).rgb);
  }
  if (prm.y > 1.5)
  {
    c *= PfDec(t_d.Load(int3(0, 0, 0)).xxx); // (prm.y 3: the exposure alone: a reflection's sample has its surface's share in it)
  }
  return c;
}
float NoiseLum(float3 c)
{
  float x = PfLum(c);
  return x == x && abs(x) < 1e12 ? x : 0.0; // (no number, or none that can be squared: nothing)
}
float4 main(float4 pos : SV_Position) : SV_Target
{
  int every = max(int(cg.x + 0.5), 1);
  int2 sp = int2(pos.xy) * every + every / 2;
  float3 c = NoiseValue(sp);
  float x = NoiseLum(c);
  if (cg.y > 0.5)
  {
    x = t_a.Load(int3(sp, 0)).a < 0.5 ? 1.0 : 0.0; // (Tue 8 Dec, TRACK B) t_a is the diffuse colour guide: its alpha's mark of a moving model
  }
  // (Tue 8 Dec, TRACK B: the speckle count) cg.z 1: the brightest sample so far (its colour, a its brightness); cg.z 2: the
  // frames above 0.25 x, 1 x, 4 x the picture's white (as light), and the frames it was a SPECKLE: above 0.05 x white and
  // above 8 x the mean of its 8 neighbours on the measurement's grid in the same frame (a sample that stands alone)
  int mode = int(cg.z + 0.5);
  if (mode == 1)
  {
    float4 best = prm.x > 0.5 ? t_b.Load(int3(int2(pos.xy), 0)) : float4(0.0, 0.0, 0.0, -1.0);
    bool fine = all(c == c) && all(abs(c) < 1e12);
    return x > best.a ? float4(fine ? c : float3(0.0, 0.0, 0.0), x) : best;
  }
  if (mode == 2)
  {
    float4 had = prm.x > 0.5 ? t_b.Load(int3(int2(pos.xy), 0)) : float4(0.0, 0.0, 0.0, 0.0);
    float round8 = 0.0;
    if (x > 0.05)
    {
      [unroll] for (int j = 0; j < 9; ++j)
      {
        if (j != 4)
        {
          int2 q = clamp(sp + int2(j % 3 - 1, j / 3 - 1) * every, int2(0, 0), int2(size.xy) * every - 1);
          round8 += NoiseLum(NoiseValue(q)) / 8.0;
        }
      }
    }
    return had + float4(x > 0.25 ? 1.0 : 0.0, x > 1.0 ? 1.0 : 0.0, x > 4.0 ? 1.0 : 0.0, x > 0.05 && x > 8.0 * round8 ? 1.0 : 0.0);
  }
  float4 last = prm.x > 0.5 ? t_b.Load(int3(int2(pos.xy), 0)) : float4(0.0, 0.0, x, 0.0);
  float d = x - last.z;
  return float4(last.x + x, last.y + x * x, x, last.w + d * d);
}
)HLSL";

// Temporal: the history reprojected through the scene itself (a primary ray finds this pixel's triangle; the same
// mesh's vertices of the last frame give where that point was). t_a the new sample (a = z), t_b the last history
// (a = frames), t_c the last frame's sample (a = its z). prm.x 1 = a valid last frame, prm.y the most frames.
// A still camera needs no ray: the same pixel's history is taken when the last frame's depth agrees and prm.x is 2.
const char kPfTemporal[] = R"HLSL(
ByteAddressBuffer pvtx : register(t13);
ByteAddressBuffer pmap : register(t14);
float4 main(float4 pos : SV_Position) : SV_Target
{
  float4 now = t_a.Load(int3(pos.xy, 0));
  if (now.a > PF_NEAR)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float2 uv = SceneUv(pos);
  float3 P = ViewPos(uv);
  float n = 0.0;
  float3 hist = float3(0.0, 0.0, 0.0);
  if (prm.x > 0.5)
  {
    bool found = false;
    float2 tp = float2(0.0, 0.0);
    float zexp = 0.0;
    if (prm.x < 1.5)
    {
      RayDesc pr;
      pr.Origin = float3(0.0, 0.0, 0.0);
      pr.Direction = normalize(P);
      pr.TMin = 1.0;
      pr.TMax = 1e6;
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
      q.TraceRayInline(tlas, PtSolidOnly(), 0xFD, pr);
      PT_PROCEED_SOLID(q);
      if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT && abs(q.CommittedRayT() - length(P)) < PfEyeWin(length(P)))
      {
        uint gi = q.CommittedInstanceID() + q.CommittedGeometryIndex();
        uint ns = uint(stc.x + 0.5);
        uint pf = gi < ns ? 0u : pmap.Load((gi - ns) * 4);
        if (pf != 0xFFFFFFFFu)
        {
          float3 Pp;
          if (gi < ns)
          {
            // (day) the static level scene does not move: the same world point through the last frame's camera
            float3 dv = pr.Direction * q.CommittedRayT() - float3(w2v[0].w, w2v[1].w, w2v[2].w);
            float3 Wp = w2v[0].xyz * dv.x + w2v[1].xyz * dv.y + w2v[2].xyz * dv.z;
            Pp = float3(dot(pw2v[0].xyz, Wp) + pw2v[0].w, dot(pw2v[1].xyz, Wp) + pw2v[1].w, dot(pw2v[2].xyz, Wp) + pw2v[2].w);
          }
          else
          {
            uint a = (pf + q.CommittedPrimitiveIndex() * 3) * 12;
            float3 A = asfloat(pvtx.Load3(a)), B = asfloat(pvtx.Load3(a + 12)), C = asfloat(pvtx.Load3(a + 24));
            float2 bc = q.CommittedTriangleBarycentrics();
            Pp = A + bc.x * (B - A) + bc.y * (C - A);
          }
          float2 up2 = ToUv(Pp);
          if (Pp.z < -1.0 && all(up2 > 0.0) && all(up2 < 1.0))
          {
            tp = up2 * scn.xy;
            zexp = Pp.z;
            found = true;
          }
        }
      }
    }
    else
    {
      tp = pos.xy * size.zw;
      zexp = now.a;
      found = true;
    }
    if (found)
    {
      // the four history pixels round the point, each only when its surface is the same (its depth agrees)
      float2 fp = tp * size.xy - 0.5;
      int2 b = int2(floor(fp));
      float2 f = fp - float2(b);
      float ws = 0.0;
      float4 acc = float4(0.0, 0.0, 0.0, 0.0);
      [unroll] for (int j = 0; j < 4; ++j)
      {
        int2 o = int2(j & 1, j >> 1);
        int2 qp = b + o;
        if (any(qp < 0) || qp.x >= int(size.x) || qp.y >= int(size.y))
        {
          continue;
        }
        float zp = t_c.Load(int3(qp, 0)).a;
        if (zp > PF_NEAR || abs(zp - zexp) > 0.03 * abs(zexp) + 3.0)
        {
          continue;
        }
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y) + 1e-3;
        acc += t_b.Load(int3(qp, 0)) * w;
        ws += w;
      }
      if (ws > 0.0)
      {
        hist = acc.rgb / ws;
        n = acc.a / ws;
      }
    }
  }
  if (PfRefPlain() && (any(isnan(now.rgb)) || any(isinf(now.rgb))))
  {
    return float4(n > 0.0 ? hist : float3(0.0, 0.0, 0.0), n); // (Tue 8 Dec, TRACK B: the reference leaves a non-finite sample out)
  }
  n = min(n + 1.0, prm.y);
  return float4(lerp(hist, now.rgb, 1.0 / n), n);
}
)HLSL";

// Spatial: one a-trous step (5x5, B3 spline) prm.y pixels apart, stopped at depth and normal edges and where the
// light differs by more than its local spread (the variance of the 3x3 round the pixel: a converged, sharp shadow edge
// has a small spread and is kept; fresh noise has a large one and is smoothed). t_a the input (a = frames), t_b this
// frame's sample (a = z). cg.x 1 = the reflection's filter (cg.y / cg.z Rare's exponents: rough / mirror). prm.x 1 = the last step: a = 1 where there is a surface, -1 where not (Rare's light stays
// there). prm.y 0 = no filter (the copy).
const char kPfAtrous[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  if (cg.w > 76.5)
  {
    // (Wed 16 Dec, B7: pdz_pt_seethrough_light_Wed16Dec) the colour of t_a with the alpha of t_b (77: Rare's light picture with the view
    // z) or of t_c (78: the averaged light with Rare's highlight)
    float2 u7 = pos.xy * size.zw;
    if (cg.w > 78.5)
    {
      // t_c Rare's copy of the scene, t_b the light it was lit with (one path a pixel), t_a that light averaged. A surface gives back
      // no more light than reaches it (Rare's materials: up to twice the light picture's value): that part of the copy gets the
      // averaged light in place of the raw one; the rest (glow, highlights) and what no light reached stay
      float4 scene7 = t_c.SampleLevel(s_pt, u7, 0.0);
      float3 ls = max(t_a.SampleLevel(s_lin, u7, 0.0).rgb, 0.0), lr = max(t_b.SampleLevel(s_pt, u7, 0.0).rgb, 0.0);
      // how much of the copy follows the light here: the slope of the copy against its light over 3 x 3 pixels (a glowing or painted
      // picture, or a highlight, follows it hardly at all and keeps its own value)
      float3 sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
      [unroll] for (int j7 = -1; j7 <= 1; ++j7)
      {
        [unroll] for (int i7 = -1; i7 <= 1; ++i7)
        {
          float2 v7 = u7 + float2(i7, j7) * size.zw;
          float3 x7 = max(t_b.SampleLevel(s_pt, v7, 0.0).rgb, 0.0), y7 = max(t_c.SampleLevel(s_pt, v7, 0.0).rgb, 0.0);
          sx += x7;
          sy += y7;
          sxx += x7 * x7;
          sxy += x7 * y7;
        }
      }
      float3 slope7 = clamp((sxy - sx * sy / 9.0) / max(sxx - sx * sx / 9.0, 1e-6), 0.0, 1.0);
      float3 lit7 = min(max(scene7.rgb, 0.0), 2.0 * slope7 * lr);
      // what the surface gives back of its light: its own where this frame's path brought light, the slope round it where it brought
      // little or none (a pixel whose path met no lamp is black in the copy, and would stay black)
      float3 k7 = 0.25 * ls + 1e-4;
      float3 back7 = (lit7 + slope7 * k7) / (lr + k7);
      return float4(max(scene7.rgb + back7 * (ls - lr), 0.0), scene7.a);
    }
    return float4(t_a.SampleLevel(s_lin, u7, 0.0).rgb, cg.w > 77.5 ? t_c.SampleLevel(s_pt, u7, 0.0).a : t_b.SampleLevel(s_pt, u7, 0.0).a);
  }
  int2 p = int2(pos.xy);
  float4 c = t_a.Load(int3(p, 0));
  float z = t_b.Load(int3(p, 0)).a;
  bool last = prm.x > 0.5;
  if (z > PF_NEAR)
  {
    return float4(0.0, 0.0, 0.0, last ? -1.0 : 0.0);
  }
  int step = int(prm.y + 0.5);
  if (step <= 0)
  {
    return float4(c.rgb, last ? 1.0 : c.a);
  }
  float3 n = NormalAt(SceneUv(pos));
  float lc = PfLum(c.rgb);
  // the local spread of the light
  float m1 = 0.0, m2 = 0.0, mw = 0.0;
  [unroll] for (int yy = -1; yy <= 1; ++yy)
  {
    [unroll] for (int xx = -1; xx <= 1; ++xx)
    {
      int2 q = clamp(p + int2(xx, yy) * step, int2(0, 0), int2(size.xy) - 1);
      float l = PfLum(t_a.Load(int3(q, 0)).rgb);
      m1 += l;
      m2 += l * l;
      mw += 1.0;
    }
  }
  m1 /= mw;
  float sd = sqrt(max(m2 / mw - m1 * m1, 0.0));
  // fewer frames behind a pixel: a wider, softer filter
  float fresh = saturate(1.0 - c.a / 12.0);
  float sl = (dbg.z > 0.0 ? dbg.z : 4.0) * (1.0 + 3.0 * fresh) * sd + 0.02 * lc + 1e-3;
  if (cg.x > 0.5)
  {
    // the reflection's filter: by the surface's roughness (a polished surface keeps its sharp mirror image)
    float rough = 1.0 - smoothstep(cg.y, cg.z, round(t_nrm.SampleLevel(s_pt, SceneUv(pos), 0.0).x * 255.0)); // (Wed 30 Dec: rounded, the fine store)
    if (rough <= 0.02)
    {
      return float4(c.rgb, last ? 1.0 : c.a);
    }
    sl *= rough;
  }
  float3 sum = float3(0.0, 0.0, 0.0);
  float wsum = 0.0;
  const float k[3] = {0.375, 0.25, 0.0625};
  [unroll] for (int y = -2; y <= 2; ++y)
  {
    [unroll] for (int x = -2; x <= 2; ++x)
    {
      int2 q = p + int2(x, y) * step;
      if (any(q < 0) || q.x >= int(size.x) || q.y >= int(size.y))
      {
        continue;
      }
      float zq = t_b.Load(int3(q, 0)).a;
      if (zq > PF_NEAR)
      {
        continue;
      }
      float3 cq = t_a.Load(int3(q, 0)).rgb;
      float3 nq = NormalAt((float2(q) + 0.5) * size.zw / scn.xy);
      float w = k[abs(x)] * k[abs(y)] * exp(-abs(zq - z) / (0.01 * abs(z) * float(step) + 1.0)) *
                pow(saturate(dot(n, nq)), lerp(64.0, 16.0, fresh)) * exp(-abs(PfLum(cq) - lc) / sl);
      sum += cq * w;
      wsum += w;
    }
  }
  return float4(sum / max(wsum, 1e-6), last ? 1.0 : c.a);
}
)HLSL";

// Reflections: on Rare's glossy surfaces one ray a pixel, spread by the surface's roughness (Rare's G-buffer specular
// exponent n: a Phong lobe round the mirror direction), the hit lit by the sun, a resampled local light (shadow rays)
// and Rare's ambient. How much a surface reflects is Rare's own: its material's specular reflectance (the constant or
// the specular map of its material pass, found through a primary ray), by Schlick's Fresnel; the rise towards grazing
// angles only as far as the surface is glossy (a rough wall does not turn into a mirror at a shallow angle).
// Out: rgb the reflected light times that share (linear, Rare's light units x albedo), a the view z (0 = none).
// prm.x: Rare's exponent from which a surface starts to reflect, prm.y: the exponent of a true mirror; cg.x strength.
const char kPfReflect[] = R"HLSL(
// Rare's environment term (Fri 4 Dec, part 4: the coat of a car, polished floors, trims). Rare's program adds
// picture(mirror direction) x light x weight x rise: "picture x light" stands for what the mirror direction shows, and
// is what the ray brings; weight (a constant or the material's painted mask) and rise (1 + (1 - n.z)^2) are the share.
// hl: how much Rare's own highlight on the same material sends back (strength x Fresnel): the polish of that paint.
// shiny: 1 = Rare made the surface a mirror (a sharp highlight; "bold" only): the weight counts in full.
float3 PfEnvF(float3 env, float3 hl, float rise, float shiny)
{
  return min(max(env, 0.0) * rise * lerp(saturate(hl), 1.0, shiny), 1.0);
}
// share: (part 5) how much of the light this surface sends back as a mirror (its own colour gets the rest)
// (Sat 12 Dec, the rocket wedge: pdz_pt_refl_side_Sat12Dec, rf2.w / 256) which side a reflecting surface faces: 0 the side fix's,
// 1 Rare's own direction only where the side fix's would send the reflection below the surface's own triangle, 2 Rare's own
// direction everywhere (the third part towards the camera; testing: it changes floors' and walls' reflections too), 3 as 1 but only
// where that reflection first meets the back of a triangle, 4 (testing) the other winding
uint PfReflSide() { return (uint(rf2.w + 0.5) >> 8) & 255u; } // (Sun 13 Dec overnight: 65536 = pdz_pt_soft_whole)
float4 PfReflectMain(float4 pos, inout float3 share)
{
  float2 uv = SceneUv(pos);
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float3 P = ViewPos(uv);
  if ((PF_TEST && int(rimc.x + 0.5) == 24))
  {
    // (testing, Mon 7 Dec, part 3, GHOST) the first-person gun: Rare's (its depth: nearer than 75 cm) against the traced one (a
    // ray along the gun's own camera meets the gun's pieces). Green both, red Rare's alone, blue the traced alone
    float3 Pg = float3(0.0, 0.0, -1.0);
    PfGunHit gq;
    bool traced = stc.w > 0.0 && PfGun(uv, Pg, gq);
    bool rare = P.z > -75.0 && P.z > -1e6;
    return float4(rare && !traced ? 1.0 : 0.0, rare && traced ? 1.0 : 0.0, traced && !rare ? 1.0 : 0.0, 100.0);
  }
  if (P.z < -1e6 || (P.z > -70.0 && t_c.SampleLevel(s_pt, uv * scn.xy, 0.0).a <= 0.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 23))
  {
    // (testing, Mon 7 Dec, part 2) Jo's hidden body as the camera would see it if a ray from the eye could meet it (RTX Remix's
    // playerModel.enableInPrimarySpace, off by default): red where it would cover the picture's surface, the "two Joannas"
    // (the camera inside her hair); blue: her body is there but behind the surface. No ray from the eye in the trace accepts it
    RayDesc br;
    br.Origin = float3(0.0, 0.0, 0.0);
    br.Direction = normalize(P);
    br.TMin = 0.0;
    br.TMax = 1e6;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> bq;
    bq.TraceRayInline(tlas, 0, 0xFF, br);
    while (bq.Proceed())
    {
      if (bq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(bq.CandidateTriangleFrontFace()) && (mats.Load((bq.CandidateInstanceID() + bq.CandidateGeometryIndex()) * 96 + 4) & 2048u) != 0u)
      {
        bq.CommitNonOpaqueTriangleHit();
      }
    }
    bool body = bq.CommittedStatus() == COMMITTED_TRIANGLE_HIT && (mats.Load((bq.CommittedInstanceID() + bq.CommittedGeometryIndex()) * 96 + 4) & 2048u) != 0u;
    bool front = body && bq.CommittedRayT() < length(P) - 1.0;
    return float4(front ? 1.0 : 0.0, 0.0, body && !front ? 1.0 : 0.0, 100.0);
  }
  PfGunHit gh;
  bool gun = stc.w > 0.0 && P.z > -75.0 && (P.z > PF_NEAR || !PfNearOwn(pos, P)) && PfGun(uv, P, gh); // (Wed 23 Dec, FIXES item 1: the near answer, once a frame)
  if (!gun && P.z > PF_NEAR)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  if (cg.w > 1.5)
  {
    pf_mask0 = 0.7 * t_b.SampleLevel(s_pt, uv, 0.0).y; // (Fri 4 Dec) Rare's painted sky mask of this pixel
  }
  float expo = round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0);
  float3 N = pad[0].y > 0.5 && !gun && PfReflSide() != 2u ? NormalFixed(uv, P) : NormalAt(uv);
  float3 V = normalize(P);
  // this pixel's material: Rare's two reflecting terms (found through a primary ray): its specular term (the
  // reflectance seen head-on and the strength) and, where the material has one, its environment term's weight
  float3 f0 = float3(0.0, 0.0, 0.0), env = float3(0.0, 0.0, 0.0);
  float3 alb = float3(0.5, 0.5, 0.5); // (TRACK B: the surface's own colour, for the lobe choice)
  float3 envm = float3(-1.0, -1.0, -1.0); // (Mon 7 Dec, chunk 3) Rare's painted picture's average colour (PfCoatF)
  float sp = 0.0;
  int found = 0; // (testing, view 7) 1 = this pixel's material was found
  float3 gN = float3(0.0, 0.0, 0.0); // the traced scene's own normal here
  uint own_geometry = 0xFFFFFFFFu; // (day) the reflecting surface's own piece: its own glow is not its reflection
  uint body_geometry = 0xFFFFFFFFu; // (Thu 17 Dec) the eye before the socket, when there is one
  float2 body_uv = float2(0.0, 0.0);
  float2 own_uv = float2(0.0, 0.0); // (Thu 17 Dec) its texture coordinate there (the body coats)
  uint phys = 0u; // (Mon 7 Dec) the materials table's kind (PfPhysF)
  float3 ch_rare = float3(0.0, 0.0, 0.0); // (Tue 8 Dec, TRACK B) a character row's non-metal: Rare's own highlight there
  if (gun)
  {
    PtHit s = PfGunSurface(P, gh);
    N = PfGunNormal(uv, s.N);
    f0 = saturate(s.f0);
    sp = max(s.spec, 0.0);
    env = max(s.env, 0.0);
    alb = s.albedo;
    found = 1;
    gN = s.N;
    own_geometry = gh.gi;
    own_uv = s.tuv;
  }
  else
  {
    RayDesc pr;
    pr.Origin = float3(0.0, 0.0, 0.0);
    pr.Direction = V;
    pr.TMin = PfEyeStart(length(P));
    pr.TMax = 1e6;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> pq;
    pq.TraceRayInline(tlas, (fri.x & 256u) != 0u ? RAY_FLAG_NONE : PtSolidOnly(), 0xFD, pr);
    while (pq.Proceed())
    {
      // (Fri 18 Dec, item C1) solid swaying cloth asks (PtCandidateFar); for this ray it is as solid as before
      uint wgi = pq.CandidateInstanceID() + pq.CandidateGeometryIndex();
      if (pq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(pq.CandidateTriangleFrontFace()) && (((mats.Load(wgi * 96 + 80) & 0x20000000u) != 0u && (mats.Load(wgi * 96 + 4) & 3042u) == 0u) || PtSheetSolid(wgi)))
      {
        pq.CommitNonOpaqueTriangleHit();
      }
    }
    bool twice_ok = true;
    if (PfCostBit(32u))
    {
      // (testing) the same ray once more: what this adds is what the ray costs
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> pq2;
      pq2.TraceRayInline(tlas, 0, 0xFD, pr);
      pq2.Proceed();
      twice_ok = pq2.CommittedStatus() != COMMITTED_TRIANGLE_HIT || pq2.CommittedRayT() >= 0.0; // (always true)
    }
    if (twice_ok && pq.CommittedStatus() == COMMITTED_TRIANGLE_HIT && abs(pq.CommittedRayT() - length(P)) < PfEyeWin(length(P)))
    {
      PtHit s = PtSurface(pr.Origin, V, pq.CommittedRayT(), (pq.CommittedInstanceID() + pq.CommittedGeometryIndex()), pq.CommittedPrimitiveIndex(),
                          pq.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * PxUv().y);
      if ((PF_TEST && int(rimc.x + 0.5) == 16))
      {
        // (testing) the traced scene's bump maps against the game's own surface directions: how far off, red with the picture's up one
        // way, green the other way, blue without the bump map
        float3 e16 = float3(0.0, 0.0, acos(clamp(dot(s.N, N), -1.0, 1.0)));
        float px16 = 2.0 * abs(c0.y) * PxUv().y;
        uint g16 = pq.CommittedInstanceID() + pq.CommittedGeometryIndex();
        pt_bump = 1.0;
        e16.x = acos(clamp(dot(PtSurface(pr.Origin, V, pq.CommittedRayT(), g16, pq.CommittedPrimitiveIndex(), pq.CommittedTriangleBarycentrics(), px16).N, N), -1.0, 1.0));
        pt_bump = -1.0;
        e16.y = acos(clamp(dot(PtSurface(pr.Origin, V, pq.CommittedRayT(), g16, pq.CommittedPrimitiveIndex(), pq.CommittedTriangleBarycentrics(), px16).N, N), -1.0, 1.0));
        return float4(saturate(2.0 * e16), 100.0);
      }
      f0 = saturate(s.f0);
      ch_rare = s.rare;
      sp = max(s.spec, 0.0);
      env = max(s.env, 0.0);
      envm = s.envm;
      alb = s.albedo;
      phys = s.phys;
        found = 1;
      gN = s.N;
      N = pad[0].y > 0.5 && PfReflSide() != 2u ? NormalSided(uv, gN) : N; // (Sat 5 Dec: by the exact triangle, at edges too)
      // (Sat 12 Dec, pdz_pt_refl_side_Sat12Dec 1) a reflection leaves a surface on the eye's side of its own triangle (s.Ng faces the
      // eye's ray): where the side fix's direction sends it below the triangle (into the object: the Datacore rocket's underside
      // under its fins, seen edge-on from far below) and Rare's own direction does not, Rare's direction; elsewhere the side fix's
      N = PfReflSide() == 1u && dot(reflect(V, N), s.Ng) <= 0.0 && dot(reflect(V, NormalAt(uv)), s.Ng) > 0.0 ? NormalAt(uv) : N;
      // (Sat 12 Dec night, pdz_pt_refl_side_Sat12Dec 3) narrower: only where that reflection, traced, first meets the BACK of a
      // triangle (it is inside an object: the rocket's underside); a reflection below a bevel's own facet that leaves into the
      // room (the elite room's wall edges: Rare's bright highlight) keeps the side fix's direction. 4 = (testing) the other
      // winding (a front face first), to learn which way Rare's meshes wind
      [branch] if (PfReflSide() >= 3u && !gun && dot(reflect(V, N), s.Ng) <= 0.0 && dot(reflect(V, NormalAt(uv)), s.Ng) > 0.0)
      {
        RayDesc tr;
        tr.Origin = PfSeen(P, PfStart(P, N) + N * PfLift(P.z));
        tr.Direction = reflect(V, N);
        tr.TMin = 0.0;
        tr.TMax = 1e5;
        RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> tq;
        tq.TraceRayInline(tlas, 0, 0xFD, tr);
        tq.Proceed();
        bool met = tq.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
        bool inside = met && (PfReflSide() == 3u ? !tq.CommittedTriangleFrontFace() : tq.CommittedTriangleFrontFace());
        N = inside ? NormalAt(uv) : N;
      }
      // (part 2) a material with Rare's planar reflection (water's neighbours: wet decks, mirror floors): Rare's own
      // program shows the traced planar view; a second reflection on top would double it
      if ((s.flags & 64u) && mir[4].w > 0.5)
      {
        return float4(0.0, 0.0, 0.0, 0.0);
      }
      own_geometry = pq.CommittedInstanceID() + pq.CommittedGeometryIndex();
      own_uv = s.tuv;
      // (Thu 17 Dec, the body coats) the eyes are cut-outs (their texture also holds the brows' strip), which the ray above skips: it
      // finds the painted socket behind them. On a person's pixel one short ray more asks whether an eye stands before it
      [branch] if (PtPerson(own_geometry) && PfBodyKind(own_geometry) != 2u)
      {
        RayDesc er;
        er.Origin = pr.Origin;
        er.Direction = V;
        er.TMin = max(length(P) - (0.02 * length(P) + 3.0), 0.5);
        er.TMax = pq.CommittedRayT() + 0.5;
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE> eq;
        eq.TraceRayInline(tlas, 0, 0xFD, er);
        while (eq.Proceed())
        {
          if (eq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(eq.CandidateTriangleFrontFace()))
          {
            uint eg = eq.CandidateInstanceID() + eq.CandidateGeometryIndex();
            if (PfBodyKind(eg) == 2u && PtCandidate(eg, eq.CandidatePrimitiveIndex(), eq.CandidateTriangleBarycentrics()))
            {
              eq.CommitNonOpaqueTriangleHit();
            }
          }
        }
        if (eq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
          body_geometry = eq.CommittedInstanceID() + eq.CommittedGeometryIndex();
          body_uv = PtSurface(er.Origin, V, eq.CommittedRayT(), body_geometry, eq.CommittedPrimitiveIndex(), eq.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * PxUv().y).tuv;
        }
      }
    }
  }
  // (Mon 7 Dec, p25, the material inspector) the tester's own roughness (shinier / duller in the game: the table's roughness_owner)
  // is the main view's too: bit 31 of the second word, its exponent in bits 16-23
  if (own_geometry != 0xFFFFFFFFu)
  {
    uint dsw = mats.Load(own_geometry * 96 + 76);
    if ((dsw & 0x80000000u) != 0u)
    {
      expo = float((dsw >> 16) & 255u);
    }
  }
  // (Tue 8 Dec, TRACK B, the character materials table) a character piece's gloss stays inside its row's roughness range
  uint ch_word = own_geometry != 0xFFFFFFFFu && (mats.Load(own_geometry * 96 + 4) & 512u) == 0u ? mats.Load(own_geometry * 96 + 60) : 0u;
  bool ch_piece = (ch_word & 0x40000000u) != 0u;
  if (ch_piece)
  {
    expo = PtCharGloss(ch_word, expo);
    // (Rare's own highlight against the row's F0 by this pixel's gloss: the share of the light its lobe carries, 8 / (n + 1))
    f0 = max(f0, saturate(ch_rare * min(1.0, 8.0 / (max(expo, 0.0) + 1.0))));
    if (gun)
    {
      // (the first-person hands and gun read Rare's rule, whatever the level's table says; a piece with a row of the
      // character table takes the row's kind: Jo's own hands are skin like her face)
      phys = (mats.Load(own_geometry * 96 + 92) >> 13) & 3u;
    }
  }
  // (Mon 7 Dec, part 2, pdz_pt_delta_layers_Mon07Dec) a material the data table marks for RTX Remix's primary surface
  // replacement (bit 15 of the detail word; bits 16-23 Rare's least gloss exponent of its glass texels): 1 = a perfect mirror,
  // 2 = clear thin glass. Remix: only authored materials, a perfect mirror's roughness below 0.001 (here: the table says so)
  uint dlt = 0u;
  bool psr_full = false; // (Mon 7 Dec, part 3, pdz_pt_psr_radiance_Mon07Dec) bit 24: no limit on what it reflects (Remix)
  if (!gun && own_geometry != 0xFFFFFFFFu)
  {
    uint dw = mats.Load(own_geometry * 96 + 92);
    if ((dw & 0x8000u) != 0u && expo >= float((dw >> 16) & 255u))
    {
      dlt = ((dw >> 13) & 3u) == 3u ? 1u : 2u;
      psr_full = (dw & 0x1000000u) != 0u;
    }
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 22))
  {
    // (testing) red a mirror, blue a glass, green Rare's gloss exponent / 255 (dark blue: the material was not found)
    return float4(found == 0 ? float3(0.0, 0.0, 0.25) : float3(dlt == 1u ? 1.0 : 0.0, expo / 255.0, dlt == 2u ? 1.0 : 0.0), 100.0);
  }
  // Rare's own Fresnel (its light programs' and material programs' Schlick term: two squarings) and its environment
  // term's rise at the silhouette (1 + (1 - n.z)^2); pad[0].z picks one term alone (testing)
  float c1 = 1.0 - saturate(dot(-V, N));
  float fr = c1 * c1;
  fr *= fr;
  int part = int(pad[0].z) - 1000 * PfDepth();
  bool bold = part >= 100; // (part 2) "bold" reflections
  // (Sat 5 Dec, batch 2) the one named exception (sgi2.z from 2, the record's mark): the vault room's wall panels keep the full
  // mirror of the chrome finish ("bold")
  if (sgi2.z > 1.5 && !gun && own_geometry != 0xFFFFFFFFu && (mats.Load(own_geometry * 96 + 4) & 512u) == 0u && (mats.Load(own_geometry * 96 + 60) >> 31) != 0u)
  {
    bold = true;
  }
  part = part >= 100 ? part - 100 : part;
  bool two = part >= 10; // (day, Step 6) a second reflection bounce
  part = part >= 10 ? part - 10 : part;
  // (Fri 4 Dec) How much a surface reflects by Rare's specular term, the same rule everywhere. Rare's highlight is
  // strength x Fresnel x (n . h)^exponent, not normalised: summed over every direction a surface with exponent e sends
  // back 8 / (e + 1) of what a mirror of the same strength would (the lobe's solid angle: 2 pi / (e + 1) in half
  // vectors, four times that in light directions, over pi). So a broad highlight (planks, cloth, stone) reflects its
  // surroundings as dimly as its highlight is spread, and nothing is boosted by colour or by guess.
  // "bold": a surface Rare made genuinely shiny (a sharp highlight: exponent from cg.z, fully at three times that) is
  // taken as the mirror its highlight suggests: Rare's strength x Fresnel, without the spread's loss.
  // (Fri 4 Dec, part 4) A rough surface is no mirror, however sharp Rare's highlight on it: over a patch the size of a hand the
  // bumps' directions spread the reflection (the known rule for a highlight's exponent over a bumpy patch: e' = e f, f = m /
  // (m + e (1 - m)), m = the length of the mean normal). Polished floors, tiles and paint keep their exponent; wet concrete
  // and cobbles, which turned into a pale layer with hard edges, reflect as broadly as their bumps say.
  float expo_patch = expo, expo_mean = expo;
  // (part 5, sgi2.z) the patch decides with its mean exponent: by the pixel's own, a gloss pattern switched the mirror on and
  // off from texel to texel (pale flickering patches on tiles)
  bool patch = fmod(sgi2.z, 2.0) > 0.5;
  [branch] if (pad[0].y > 1.5 && bold && (patch || expo > cg.z) && found != 0 && max(sp * max(f0.r, max(f0.g, f0.b)), max(env.r, max(env.g, env.b))) > 0.0)
  {
    float2 px3 = PxUv();
    float rpx = clamp(8.0 / max(2.0 * abs(c0.y) * px3.y * abs(P.z), 1e-4), 2.0, 80.0); // 8 cm
    float3 ms = N;
    float mw = 1.0, es = expo;
    [unroll] for (int m3 = 0; m3 < 8; ++m3)
    {
      float rm = rpx * sqrt((float(m3) + 0.5) / 8.0), am = 2.3999632 * float(m3);
      float2 um = uv + px3 * rm * float2(cos(am), sin(am));
      if (all(um > 0.0) && all(um < 1.0) && abs(ViewZ(um) - P.z) < 0.03 * abs(P.z) + 2.0)
      {
        float3 nm = NormalAt(um);
        nm.z = N.z < 0.0 ? -nm.z : nm.z;
        ms += nm;
        mw += 1.0;
        es += round(t_nrm.SampleLevel(s_pt, um, 0.0).x * 255.0);
      }
    }
    float ml = min(length(ms) / mw, 1.0);
    float em = patch ? es / mw : expo;
    expo_mean = em;
    expo_patch = em * ml / (ml + em * (1.0 - ml));
  }
  // (part 5) never more with less gloss: the share rises steadily from the dimmest highlight to the mirror (before, it fell and
  // rose again across a worn tile's gloss, which drew its outline)
  if (ch_piece)
  {
    expo_mean = PtCharGloss(ch_word, expo_mean);
    expo_patch = PtCharGloss(ch_word, expo_patch);
  }
  float energy = min(1.0, 8.0 / ((bold ? max(expo_mean, cg.z) : expo) + 1.0));
  float shiny = bold ? smoothstep(cg.z, 3.0 * cg.z, expo_patch) : 0.0;
  float3 Fs = part == 2 ? float3(0.0, 0.0, 0.0) : min(sp * (f0 + (1.0 - f0) * fr), float3(1.0, 1.0, 1.0)) * lerp(energy, 1.0, shiny);
  float3 Fe = part == 1 ? float3(0.0, 0.0, 0.0) : PfEnvF(env, sp * (f0 + (1.0 - f0) * fr), 1.0 + c1 * c1, shiny);
  // (Mon 14 Dec night, RARE FIRST: pdz_pt_rare_weight_Mon14Dec, the GILDED type) where Rare's highlight colour is tinted, the
  // traced reflection takes the place of Rare's painted picture at Rare's own weight, in the highlight's colour (a gold tile
  // mirrors in gold), by how coloured it is. A grey highlight keeps the rule above (Rare's full weight on steel containers
  // was chrome: Subway mark 315, proven in run k3)
  float rare_sat;
  float3 rare_c = PfRareOnce(own_geometry, env, f0, sp * f0, PfRareW() && part != 1 && !(ch_piece && PfRareNoChars()), rare_sat);
  Fe = lerp(Fe, PfRareEnv(env, rare_c, 1.0 + c1 * c1), rare_sat);
  // (Tue 15 Dec day, item 4: pdz_pt_rare_shine_Tue15Dec, tue.x bit 64; PfShineLevel) the grey-highlight share of the weight is
  // Rare's own: weight x mask x rise x the LEVEL of the picture Rare painted for the material, in place of f28's highlight
  // strength (about 0.3 x the specular colour; on Jo's suit, whose specular map is nearly black, about 0.01). The coloured
  // (gilded) share stays exactly as f28. A piece with no painted picture (hair, skin, straps, the necklace) has no weight: no change
  float3 Fe_f28 = Fe; // (testing, view 35)
  float shine_lv = part != 1 ? PfShineLevel(envm) : -1.0;
  bool shine = shine_lv >= 0.0;
  if (shine)
  {
    Fe = lerp(PfShineEnv(env, shine_lv, 1.0 + c1 * c1, shiny), PfRareEnv(env, rare_c, 1.0 + c1 * c1), rare_sat);
  }
  // (part 5) one colour: where Rare gave the material a weight for what it mirrors, its highlight's share has that colour too
  // (a gold tile mirrors in gold)
  float em0 = max(env.r, max(env.g, env.b));
  Fs *= em0 > 0.02 ? env / em0 : float3(1.0, 1.0, 1.0);
  // (Fri 11 Dec night, milestone 5: pdz_pt_coat_paint_Fri11Dec, rf2.z value 65536) A CLEAR COAT where Rare painted a reflection:
  // Rare ADDS its painted picture to the lit paint (weight x mask x its rise, 1 + (1 - n.z)^2). So the traced reflection is added
  // at that strength and the paint keeps all its light (the composite takes only the highlight's share off it), on a non-metal
  // and on a metal alike (a metal was a mirror as strong as its paint is bright: a dark paint, a dark mirror)
  bool coat = false;
  float expo_rare = expo; // (Sat 12 Dec, the coat's gloss) Rare's exponent at this pixel, before the polish rules below make it a mirror
  if (phys != 0u)
  {
    // (Mon 7 Dec, pdz_pt_data_tables_Mon07Dec) the materials table's physical rule in place of Rare's (PfPhysF)
    Fs = part == 2 ? float3(0.0, 0.0, 0.0) : ch_piece ? PfCharF(f0, c1, sp, expo) : PfPhysF(f0, c1, sp);
    Fe = part == 1 ? float3(0.0, 0.0, 0.0) : PfCoatF(own_geometry, env, envm, c1); // (chunk 3: coated glass; else 0 as before)
  }
  // (Thu 10 Dec night, TRACK B, item 4, pdz_pt_polish_Thu10Dec: rf2.z bit 8; bit 16 physical; bits 5-11 the threshold x 100)
  // POLISHED SURFACES, ONE RULE: a non-metal where Rare painted a reflection (its weight x its mask, env here, above the
  // threshold) mirrors SHARPLY: by Rare's strength, or physically (Schlick, F0 0.04; the highlight's share goes into the mirror).
  // Not glass, coated glass or a character piece (their own rules)
  bool polish = false;
  if (phys == 1u && dlt == 0u && part != 1 && own_geometry != 0xFFFFFFFFu && (uint(rf2.z + 0.5) & 8u) != 0u)
  {
    uint pw = uint(rf2.z + 0.5);
    float ew = max(env.r, max(env.g, env.b));
    // (Fri 11 Dec, TRACK B, pdz_pt_polish_all_Fri11Dec: rf2.z value 8192) a character table's piece too (bit 30, with or without its
    // coat, bit 29); only coated GLASS (bit 29 alone) keeps its own rule
    uint pcw = mats.Load(own_geometry * 96 + 60);
    bool pfree = (pw & 8192u) != 0u ? (pcw & 0x60000000u) != 0x20000000u : (pcw & 0x60000000u) == 0u;
    if (ew > float((pw >> 5) & 127u) / 100.0 && pfree && (mats.Load(own_geometry * 96 + 4) & 512u) == 0u)
    {
      float k5 = c1 * c1;
      k5 = k5 * k5 * c1;
      Fe = (pw & 16u) != 0u ? (0.04 + 0.96 * k5).xxx : min(env * (1.0 + c1 * c1), 1.0);
      Fs = (pw & 16u) != 0u ? float3(0.0, 0.0, 0.0) : Fs;
      polish = true;
      coat = (pw & 65552u) == 65536u; // (the coat: Rare's strength as above, and the paint stays)
    }
  }
  // (the same rule for a METAL: Rare painted a reflection on it, so it mirrors sharply with its own F0; Rare's gloss 0 there
  // (no exponent: the Outpost's gold domes) faded its only light, the highlight, to nothing: black)
  if (phys >= 2u && dlt == 0u && part != 2 && own_geometry != 0xFFFFFFFFu && (uint(rf2.z + 0.5) & 8u) != 0u &&
      max(env.r, max(env.g, env.b)) > float((uint(rf2.z + 0.5) >> 5) & 127u) / 100.0 &&
      ((uint(rf2.z + 0.5) & 8192u) != 0u || (mats.Load(own_geometry * 96 + 60) & 0x40000000u) == 0u))
  {
    // (Fri 11 Dec, pdz_pt_polish_rare_soft_Fri11Dec, rf2.z value 16384) Rare's gloss kept where Rare gave one (8 and up)
    if ((uint(rf2.z + 0.5) & 16384u) == 0u || expo < 8.0)
    {
      expo = 255.0;
      expo_mean = 255.0;
      expo_patch = 255.0;
    }
    Fs = PfPhysF(f0, c1, sp);
    polish = true;
    if ((uint(rf2.z + 0.5) & 65552u) == 65536u && part != 1)
    {
      // (the coat on a metal: Rare's painted strength, colourless as Rare's weight is; the metal's own tinted mirror is not added
      // twice)
      Fe = min(env * (1.0 + c1 * c1), 1.0);
      Fs = float3(0.0, 0.0, 0.0);
      coat = true;
    }
  }
  // (Sat 12 Dec, milestone 5: pdz_pt_rare_picture_Fri11Dec, rf2.z value 131072; OFF unless the tester sets it) Rare's own painted
  // reflection picture in place of the traced room: Rare's material program keeps its sphere map (pt::EnvSlotOff leaves it bound)
  // and adds it itself, lit by the traced light where Rare lit it by its light buffer. So a piece with a painted picture gets no
  // traced reflection for it here (its highlight's share stays); level pieces and characters alike
  if ((uint(rf2.z + 0.5) & 131072u) != 0u && own_geometry != 0xFFFFFFFFu && (mats.Load(own_geometry * 96 + 4) & 512u) == 0u &&
      (mats.Load(own_geometry * 96 + 68) & 0xFFFFu) != 0u)
  {
    Fe = float3(0.0, 0.0, 0.0);
  }
  // (Mon 14 Dec, pdz_pt_glass_rare_Mon14Dec: material flag 0x20000000 without flag 16) a piece Rare's data calls glass: Rare's own
  // painted picture (its program adds it), no traced reflection (its highlight's share stays, as with pdz_pt_rare_picture)
  if (own_geometry != 0xFFFFFFFFu && (mats.Load(own_geometry * 96 + 4) & 0x20000010u) == 0x20000000u)
  {
    Fe = float3(0.0, 0.0, 0.0);
  }
  bool person_lobe = false; // (Fri 18 Dec, item H)
  float chain = 0.0;        // (Sun 20 Dec) 1 = bare metal: no paint under its reflection
  // (Wed 16 Dec, part C, pdz_pt_char_rare_picture_Wed16Dec: wed.w bit 1) the same for a character's piece and a third-person gun
  // (Fri 18 Dec, pdz_pt_char_trace_room_Fri18Dec: fri.x bit 16) CHARACTERS REFLECT THE REAL ROOM: where and how much stay Rare's (its
  // weight x its mask x its rise at the edges, as Rare adds its painted picture to the lit paint; the lobe by Rare's exponent),
  // what is reflected is traced. Rare's painted picture is then not drawn for these pieces (pt::PersonKeepsPicture)
  if (own_geometry != 0xFFFFFFFFu && PtPerson(own_geometry))
  {
    if ((fri.x & 16u) != 0u)
    {
      // (Fri 18 Dec night, items D3 / D4 / E2 / E3: pdz_pt_char_rare_floor_Fri18Dec, fri.y 32) RARE'S OWN HIGHLIGHT IS THE FLOOR, THE ROOM
      // COMES ON TOP: a suit, a glove, armour and a held gun keep Rare's painted picture in every frame (pt::PersonKeepsPicture: one
      // look from every side), and the real room is added as their lacquer sends it back (4 % head-on, more at a slant; as sharp as
      // Rare's gloss). Buckles, belts and the necklace are metal (bit 27 of the parallax word): the room alone, at Rare's own
      // strength (its painted weight x mask; the necklace's specular map)
      uint pxw = mats.Load(own_geometry * 96 + 80);
      bool rare_floor = (fri.y & 32u) != 0u, lens = rare_floor && (pxw & 0x18000000u) == 0x18000000u, metal_part = rare_floor && !lens && (pxw & 0x08000000u) != 0u;
      if (metal_part && part != 1 && dlt == 0u && max(env.r, max(env.g, env.b)) <= 0.0)
      {
        float frm = c1 * c1;
        frm *= frm;
        Fe = saturate(f0) + (1.0 - saturate(f0)) * frm * max(saturate(f0).r, max(saturate(f0).g, saturate(f0).b));
        Fs = float3(0.0, 0.0, 0.0);
        coat = true;
        person_lobe = true;
        // (Sun 20 Dec: pdz_pt_chain_metal_Sun20Dec, fri.w 128) a chain or a ring: a metal has no colour under its reflection and no
        // painted highlight; what it sends back has the colour of its own picture
        if ((fri.w & 128u) != 0u && (pxw & 0x4000u) != 0u)
        {
          Fe = saturate(alb) + (1.0 - saturate(alb)) * frm * max(saturate(alb).r, max(saturate(alb).g, saturate(alb).b));
          chain = 1.0;
        }
      }
      if (part != 1 && dlt == 0u && max(env.r, max(env.g, env.b)) > 0.0)
      {
        Fe = min(env * (1.0 + c1 * c1), 1.0);
        coat = true;
        // (Fri 18 Dec, item H, pdz_pt_char_real_strength_Fri18Dec: fri.x 64) Rare's weight was made for a soft, dim painted picture;
        // on the real room it made the suit look silver. A suit, a glove, lacquered armour is a dielectric: it sends back 4 % of
        // the light head-on, more at a slant (Schlick), and never more than that here; Rare's mask still says where, and Rare's
        // exponent how sharply (the lobe below)
        // (a gun is metal: it keeps Rare's weight, and its brightness)
        person_lobe = rare_floor;
        if ((fri.x & 64u) != 0u && (rare_floor ? !metal_part : (pxw & 0x10000000u) == 0u))
        {
          float k5h = c1 * c1;
          k5h = k5h * k5h * c1;
          Fe = min(Fe, PfEnc((0.04 + 0.96 * k5h).xxx));
          person_lobe = true;
          // (Sun 20 Dec, the tester: "it reflects light but not the level"; pdz_pt_char_mirror_Sun20Dec, fri.w 32) PVC and lacquer are clear
          // coats: the ray goes straight off them, as in f38. The lobe (f39) was as wide as Rare's highlight plus the softness of
          // the picture he painted, so nothing of the room kept its shape
          person_lobe = person_lobe && (fri.w & 32u) == 0u;
          if (lens) // (Sat 19 Dec night: pdz_pt_lens_glass_Sat19Dec) glass: its own reflectance, a sharp picture
          {
            Fe = PfEnc((0.04 + 0.96 * k5h).xxx);
            person_lobe = false;
          }
        }
      }
      // (Sat 19 Dec night, item B: pdz_pt_char_gloss_room_Sat19Dec, fri.w 1) A GLOSSY PIECE WITHOUT A PAINTED REFLECTION (Carrington and
      // military armour, helmets, buckles, holsters: 70 % of Rare's character pieces have a highlight map and a gloss map and no
      // reflection term) sent nothing of the room back. The same lacquer: where = Rare's highlight (its map's colour x strength),
      // how sharp = Rare's gloss; below the gloss from which any surface reflects (prm.x) nothing, so skin and cloth stay as Rare has
      // them. Not hair (a cut-out), not the eyes (a coat of their own)
      else if ((fri.w & 1u) != 0u && rare_floor && !metal_part && part != 1 && dlt == 0u && (mats.Load(own_geometry * 96 + 4) & 34u) != 34u &&
               ((fri.w & 64u) == 0u || (pxw & 0x2000u) == 0u)) // (Sun 20 Dec: pdz_pt_skin_no_room_Sun20Dec: not skin, not hair)
      {
        float hm = saturate(ch_piece ? max(ch_rare.r, max(ch_rare.g, ch_rare.b)) : sp * max(f0.r, max(f0.g, f0.b)) / 0.04);
        if ((fri.w & 64u) != 0u && (pxw & 0x8000u) != 0u)
        {
          // (bare skin shares the material with cloth and leather: Rare's gloss there is 18 to 25, leather 8 to 18, studs and lacquer 45
          // and up: what is no glossier than his skin mirrors nothing)
          hm *= smoothstep(26.0, 45.0, expo_rare);
        }
        float k5g = c1 * c1;
        k5g = k5g * k5g * c1;
        Fe = PfEnc((hm * (0.04 + 0.96 * k5g)).xxx) * smoothstep(0.5, 1.5, expo_mean / max(prm.x, 1e-3));
        if ((fri.w & 128u) != 0u && (pxw & 0xC000u) == 0xC000u) // (the studs of Jo's club belt: metal, as the chain)
        {
          chain = smoothstep(26.0, 45.0, expo_rare);
          float frs = c1 * c1;
          frs *= frs;
          Fe = lerp(Fe, saturate(alb) + (1.0 - saturate(alb)) * frs * max(saturate(alb).r, max(saturate(alb).g, saturate(alb).b)), chain);
        }
        Fs = float3(0.0, 0.0, 0.0);
        coat = true;
        person_lobe = true;
      }
    }
    else if ((wed.w & 1u) != 0u)
    {
      Fe = float3(0.0, 0.0, 0.0);
    }
  }
  // (Thu 17 Dec, the body coats: pdz_pt_nail / eye / lip_coat_Thu17Dec) added on top of Rare's colour like the paint's coat
  if (body_geometry == 0xFFFFFFFFu)
  {
    body_geometry = own_geometry;
    body_uv = own_uv;
  }
  uint body = found != 0 ? PfBodyKind(body_geometry) : 0u;
  if (body != 0u)
  {
    float bc = PfBodyCoat(body, body_geometry, body_uv, c1, round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0));
    Fe = max(Fe, bc.xxx);
    body = bc > 0.0 ? body : 0u;
    coat = coat || body != 0u;
  }
  if ((fri.x & 128u) != 0u && body_geometry != 0xFFFFFFFFu && PtPerson(body_geometry) && max(Fs.r + Fe.r, max(Fs.g + Fe.g, Fs.b + Fe.b)) > 0.0)
  {
    float past = PfPastHair(P, body_geometry);
    Fe *= past;
    Fs *= past;
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 36))
  {
    // (testing, Thu 17 Dec) which pixels wear a body coat: red nails, green eyes, blue lips, as bright as the coat reflects here;
    // dark grey none; brown: a piece that has one, at a place outside its mask
    uint bk = found != 0 ? PfBodyKind(body_geometry) : 0u;
    float bv = 0.3 + 0.7 * max(Fe.r, max(Fe.g, Fe.b));
    return float4(bk == 0u ? float3(0.05, 0.05, 0.05) : body == 0u ? (bk == 2u ? PfPartQuarter(body_uv) : float3(0.25, 0.12, 0.0)) : float3(body == 1u ? bv : 0.0, body == 2u ? bv : 0.0, body == 3u ? bv : 0.0), 100.0);
  }
  // (Mon 14 Dec night, RARE FIRST: pdz_pt_rare_weight_Mon14Dec) Rare's rule with Rare's own weight (PfEnvF above): the reflection
  // is added to the paint as Rare adds its picture (the coat's composite: only the highlight's share comes off the paint)
  // (Tue 15 Dec day, item 4) under pdz_pt_rare_shine the whole of it is added to the paint, as Rare's program adds its picture to
  // the lit colour (colour x light + highlight + picture x light x weight). Not a table material, a coat or a polished surface
  shine = shine && phys == 0u && dlt == 0u && !coat && !polish;
  bool rare_w = (rare_sat > 0.0 || shine) && phys == 0u && dlt == 0u && !coat && max(Fe.r, max(Fe.g, Fe.b)) > 0.0;
  // a rough surface's specular term stays Rare's highlight (below the gloss the denoiser can carry); Rare's
  // environment term reflects whatever the gloss (its painted reflection was sharp too)
  // (part 5: faded in by the patch's own gloss; a hard limit texel by texel drew ragged edges into worn tiles)
  Fs *= smoothstep(0.5, 1.5, expo_mean / max(prm.x, 1e-3));
  // (a surface cannot send back more than arrives: Rare's environment weights go above 1, because Rare multiplies
  // them by the surface's own, often dim, diffuse light; the traced reflection carries its own light)
  float3 F = cg.x * min(Fs + Fe, float3(1.0, 1.0, 1.0));
  // Rare looks the environment term up sharply, whatever the material's gloss; the highlight has its own lobe. One ray a
  // pixel, shared out between the two by their strength (the filter over time sees both in their right proportions).
  float pe = max(Fe.r, max(Fe.g, Fe.b)), pt_s = max(Fs.r, max(Fs.g, Fs.b));
  uint pick = PtHash(uint(pos.x) * 2971u + uint(pos.y) * 5279u + uint(prm.z) * 17117u + 911u);
  bool sharp = PtRand(pick) * (pe + pt_s) < pe;
  float soft = sharp && body == 0u ? PfSoftUsed(own_geometry) * (1.0 - shiny) : 0.0; // (a surface Rare polished to a mirror stays one)
  soft = polish && (uint(rf2.z + 0.5) & 16384u) == 0u ? 0.0 : soft; // (Thu 10 Dec night, item 4: polished = sharp; Fri 11 Dec: unless Rare's softness is kept)
  soft = sharp && shine ? PfShineSoft(own_geometry) * (1.0 - shiny) : soft; // (Tue 15 Dec, item 4, bit 128: a picture with no image shows no image)
  if (sharp)
  {
    expo = 255.0;
  }
  // (Sat 12 Dec, pdz_pt_coat_gloss_Sat12Dec: PfCoatVar) the coat's ray goes into ONE lobe as wide as Rare's highlight at this pixel
  // and the picture Rare painted for the material together; its amount (F) stays as it is
  bool rare_lobe = rare_w && PfRareLobe() == 1u; // (Mon 14 Dec night: Rare's two statements, without the tables)
  bool coat_gloss = coat && body == 0u && dlt == 0u && ((uint(rf2.z + 0.5) & 262144u) != 0u || rare_lobe || person_lobe), coat_lobe = false;
  float coat_v = 0.0, coat_n = expo_rare;
  if (coat_gloss)
  {
    if ((uint(rf2.z + 0.5) & 1048576u) == 0u) // (testing 2: the pixel's own exponent)
    {
      // Rare's exponent as read on Sat 5 Dec (part 4, above; that reading is not made for a table material): the mean over a patch
      // the size of a hand, shortened by the patch's bumps
      float2 px7 = PxUv();
      float rp7 = clamp(8.0 / max(2.0 * abs(c0.y) * px7.y * abs(P.z), 1e-4), 2.0, 80.0); // 8 cm
      float3 ms7 = N;
      float mw7 = 1.0, es7 = expo_rare;
      [unroll] for (int m7 = 0; m7 < 8; ++m7)
      {
        float rm7 = rp7 * sqrt((float(m7) + 0.5) / 8.0), am7 = 2.3999632 * float(m7);
        float2 um7 = uv + px7 * rm7 * float2(cos(am7), sin(am7));
        if (all(um7 > 0.0) && all(um7 < 1.0) && abs(ViewZ(um7) - P.z) < 0.03 * abs(P.z) + 2.0)
        {
          float3 nm7 = NormalAt(um7);
          nm7.z = N.z < 0.0 ? -nm7.z : nm7.z;
          ms7 += nm7;
          mw7 += 1.0;
          es7 += round(t_nrm.SampleLevel(s_pt, um7, 0.0).x * 255.0);
        }
      }
      float ml7 = min(length(ms7) / mw7, 1.0), em7 = es7 / mw7;
      coat_n = em7 * ml7 / (ml7 + em7 * (1.0 - ml7));
      if (((uint(rf2.z + 0.5) & 8388608u) != 0u || rare_lobe) && !ch_piece)
      {
        // (Sun 13 Dec overnight, Fix 2: pdz_pt_coat_gloss2_Sun13Dec) the patch is 8 cm in the world at every distance (before: at
        // most 80 pixels, so close up it shrank and Rare's hard-edged gloss rectangles on the Lab's tiles showed as sharp squares that
        // grew as you came closer), and its lobes are mixed as lobes mix: the mean of their widths (variances), each tap's exponent
        // shortened by the patch's bumps; Rare's gloss fading into a mirror over the upper half of its range
        float rq7 = clamp(8.0 / max(2.0 * abs(c0.y) * px7.y * abs(P.z), 1e-4), 2.0, 600.0);
        float vs7 = 0.0, vw7 = 0.0;
        [unroll] for (int q7 = 0; q7 < 13; ++q7)
        {
          float rr7 = q7 == 0 ? 0.0 : rq7 * sqrt((float(q7) - 0.5) / 12.0), aq7 = 2.3999632 * float(q7);
          float2 uq7 = uv + px7 * rr7 * float2(cos(aq7), sin(aq7));
          if (all(uq7 > 0.0) && all(uq7 < 1.0) && abs(ViewZ(uq7) - P.z) < 0.03 * abs(P.z) + 2.0)
          {
            float nq7 = round(t_nrm.SampleLevel(s_pt, uq7, 0.0).x * 255.0);
            nq7 = nq7 * ml7 / (ml7 + nq7 * (1.0 - ml7));
            vs7 += (1.0 - smoothstep(0.5 * prm.y, prm.y, nq7)) / (4.0 * nq7 + 1.0);
            vw7 += 1.0;
          }
        }
        pf_coat_vg = vw7 > 0.0 ? vs7 / vw7 : -1.0;
      }
    }
    coat_n = ch_piece ? PtCharGloss(ch_word, coat_n) : coat_n;
    pf_rare_lobe = rare_lobe;
    coat_v = PfCoatVar(own_geometry, coat_n, sp, prm.y, ch_piece ? PtCharGloss(ch_word, expo_rare) : expo_rare);
    pf_rare_lobe = false;
    pf_coat_vg = -1.0;
    if (sharp)
    {
      soft = 0.0; // (in the lobe)
      if (coat_v > 1.6e-5)
      {
        expo = min(0.25 / coat_v, 1e5); // (the lobe as Rare's exponent: what the ray's spread, the cache and the effects go by)
        sharp = false;
        coat_lobe = true;
      }
    }
  }
  if (body == 3u && sharp)
  {
    // (the lips' film: as soft as Rare's own gloss on them, its highlight's lobe cos^(4 n) round the mirror direction)
    coat_v = 1.0 / (4.0 * max(expo_rare, 1.0) + 1.0);
    expo = min(0.25 / coat_v, 1e5);
    sharp = false;
    coat_lobe = true;
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 33))
  {
    // (testing, Sat 12 Dec) the coat's sharpness: red Rare's exponent over the patch / 255, green the roughness the coat's ray is
    // sent with (0 = a mirror), blue the painted picture's softness (radians; 1 = no image); dark grey = no coat here
    return float4(!coat ? float3(0.05, 0.05, 0.05) : float3(coat_n / 255.0, coat_gloss && coat_v > 1.6e-5 ? pow(2.0 / (min(0.25 / coat_v, 255.0) + 2.0), 0.25) : 0.0,
                                                        saturate(PfSoftWhole(own_geometry))), 100.0);
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 34))
  {
    // (testing, Sat 12 Dec) the picture Rare painted for a coated surface, laid over the screen (its texels as they are); magenta:
    // no picture known; dark grey = no coat here
    uint em7 = own_geometry != 0xFFFFFFFFu ? mats.Load(own_geometry * 96 + 68) & 0xFFFFu : 0u;
    return float4(!coat ? float3(0.05, 0.05, 0.05) : em7 == 0u ? float3(1.0, 0.0, 1.0) : albedo_tex[NonUniformResourceIndex(em7 - 1u)].SampleLevel(s_pt, uv, 0.0).rgb, 100.0);
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 35))
  {
    // (testing, Tue 15 Dec day, item 4; works with the switch off too) Rare's painted reflection as numbers: red = the weight f28
    // gives the traced reflection here, green = the weight pdz_pt_rare_shine gives it (weight x mask x rise x the picture's level;
    // the gilded share as f28), blue = the level of the picture Rare painted for the material. Magenta = Rare paints a
    // reflection here but no picture is known (the rule stays f28's); dark grey = no painted reflection at all
    float lv35 = envm.x >= 0.0 ? saturate(PfLum(max(envm, 0.0))) : -1.0;
    float3 e35 = lerp(PfShineEnv(env, max(lv35, 0.0), 1.0 + c1 * c1, shiny), PfRareEnv(env, rare_c, 1.0 + c1 * c1), rare_sat);
    return float4(max(env.r, max(env.g, env.b)) <= 0.0 || part == 1 || phys != 0u ? float3(0.05, 0.05, 0.05) : lv35 < 0.0 ? float3(1.0, 0.0, 1.0)
                  : float3(max(Fe_f28.r, max(Fe_f28.g, Fe_f28.b)), max(e35.r, max(e35.g, e35.b)), lv35), 100.0);
  }
  // a busy normal map (rough stone, cobbles) would sparkle: less where the neighbours' normals disagree
  float2 px2 = 2.0 * PxUv();
  float agree = min(min(dot(N, NormalAt(uv + float2(px2.x, 0.0))), dot(N, NormalAt(uv - float2(px2.x, 0.0)))),
                    min(dot(N, NormalAt(uv + float2(0.0, px2.y))), dot(N, NormalAt(uv - float2(0.0, px2.y)))));
  // ("bold": tiles and planks have busy normal maps and must reflect all the same; the reflections' own denoiser
  // takes the sparkle)
  // (part 5: not with Ray Reconstruction, dbg.z = 0: it carries the sparkle, and nothing is masked off)
  float calm = PfDbgZ() > 0.0 ? smoothstep(0.75, 0.97, agree) : 1.0, calm2 = PfDbgZ() > 0.0 ? smoothstep(0.2, 0.7, agree) : 1.0;
  share = F * lerp(calm, calm2, (pe + pt_s * shiny) / max(pe + pt_s, 1e-4));
  // (Fri 11 Dec night, the coat) added to the paint: only the highlight's share comes off it (PfSum: c x (1 - share))
  share = coat ? cg.x * min(Fs, float3(1.0, 1.0, 1.0)) * lerp(calm, calm2, (pe + pt_s * shiny) / max(pe + pt_s, 1e-4)) : share;
  share = lerp(share, cg.x.xxx, chain);
  if (rare_w)
  {
    // (Mon 14 Dec night) added to the paint as Rare adds its picture, by how coloured the highlight is
    share = lerp(share, cg.x * min(Fs, float3(1.0, 1.0, 1.0)) * lerp(calm, calm2, (pe + pt_s * shiny) / max(pe + pt_s, 1e-4)), shine ? 1.0 : rare_sat); // (Tue 15 Dec, item 4: all of it added)
  }
  F *= lerp(calm, calm2, sharp ? 1.0 : shiny);
  if (dlt != 0u)
  {
    // (Mon 7 Dec, part 2) Remix's delta layer: the exact mirror direction, attenuation = Schlick Fresnel with the table's f0
    // (opaque_surface_material_interaction: a mirror; translucent: thin-walled glass sums the inner reflections, a geometric
    // series: R + T^2 R / (1 - R^2) = 2R / (1 + R) without absorption). A mirror has no diffuse layer (Remix: albedo below 1/256),
    // so none of Rare's own colour stays; through glass Rare's own colour is what shows (its painted pane, 1 - the reflection).
    // Not Remix: no refracted ray (Rare's panes are painted on the wall; nothing is behind them)
    float c5 = c1 * c1;
    c5 = c5 * c5 * c1;
    float3 Fd = saturate(f0 + (1.0 - f0) * c5);
    Fd = dlt == 2u ? 2.0 * Fd / (1.0 + Fd) : Fd;
    F = cg.x * Fd;
    share = dlt == 1u ? float3(1.0, 1.0, 1.0) : Fd;
    sharp = true;
    soft = 0.0;
    expo = 255.0;
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 15))
  {
    // (testing) the surface's reflection by kind: grey none, red the game's live mirror picture (or no picture), else its
    // painted picture's width: green up to 64, blue 128, yellow 256, white more; magenta = the highlight alone
    uint em = own_geometry != 0xFFFFFFFFu ? mats.Load(own_geometry * 96 + 68) & 0xFFFFu : 0u, ew = 0, eh = 0;
    if (em != 0u) { albedo_tex[NonUniformResourceIndex(em - 1u)].GetDimensions(ew, eh); }
    bool has = max(env.r, max(env.g, env.b)) > 0.0;
    float3 c15 = !has ? (pt_s > 0.004 ? float3(1, 0, 1) : float3(0.1, 0.1, 0.1)) : em == 0u ? float3(1, 0, 0) : ew <= 64 ? float3(0, 1, 0) : ew <= 128 ? float3(0, 0, 1) : ew <= 256 ? float3(1, 1, 0) : float3(1, 1, 1);
    if (em != 0u)
    {
      float sw = PfSoftOf(own_geometry) * 0.5 * float(ew); // the blur in texels: white under 1.5, yellow to 3, green to 6, blue to 12, red more
      c15 = sw < 1.5 ? float3(1, 1, 1) : sw < 3.0 ? float3(1, 1, 0) : sw < 6.0 ? float3(0, 1, 0) : sw < 12.0 ? float3(0, 0, 1) : float3(1, 0, 0);
    }
    return float4(found == 0 ? float3(0.0, 0.4, 0.4) : c15, 100.0);
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 19))
  {
    // (testing, batch 2) magenta: the piece has the material program of the vault's wall panels; green: any other found piece
    bool vp = !gun && own_geometry != 0xFFFFFFFFu && (mats.Load(own_geometry * 96 + 4) & 512u) == 0u && (mats.Load(own_geometry * 96 + 60) >> 31) != 0u;
    return float4(vp ? float3(1.0, 0.0, 1.0) : found != 0 ? float3(0.0, 0.3, 0.0) : float3(0.0, 0.0, 0.25), 100.0);
  }
  if (int(rimc.x + 0.5) == 43)
  {
    // (testing, Sun 20 Dec) Rare's numbers here: red his highlight's strength (its map x its colour), green his gloss exponent / 255,
    // blue the weight of his painted picture; dark blue = the material was not found
    return float4(found == 0 ? float3(0.0, 0.0, 0.1) : float3(sp * max(f0.r, max(f0.g, f0.b)), expo_rare / 255.0, max(env.r, max(env.g, env.b))), 100.0);
  }
  if (int(rimc.x + 0.5) == 7)
  {
    // (testing) the reflectance itself; dark blue = the material was not found; dark red = Rare's gloss under the limit
    return float4(found == 0 ? float3(0.0, 0.0, 0.25) : expo < prm.x && max(Fe.r, max(Fe.g, Fe.b)) <= 0.0 ? float3(0.25, 0.0, 0.0) : F, 100.0);
  }
  if (max(F.r, max(F.g, F.b)) < 0.004)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 7919u);
  // (Mon 7 Dec, TRACK B: pdz_pt_refl_lobe_choice_Mon07Dec, rfl.x) RTX Remix's lobe choice at the surface seen, with its
  // numbers (opaqueSurfaceMaterialInteractionCalcLobeProbability; MIT, see the NEE cache's notice): the weight of the
  // mirror lobe is what the surface reflects in all, the weight of the diffuse lobe its colour x what is left; a weight
  // under 0.01 is none, any other at least 0.25; the reflection's ray is sent with the mirror lobe's share of the two and
  // weighed up by it (the same light on average). A wall that barely reflects sends its ray about every third frame,
  // a mirror every frame. Not a delta layer (Remix: primary surface replacement, always followed).
  // CHANGED: Remix sends ONE ray a pixel (the diffuse bounce or this one); our diffuse light is its own pass and keeps
  // its bounce every frame.
  float lobe_p = 1.0;
  if (rfl.x > 0.5 && found != 0 && dlt == 0u)
  {
    float3 sa = PfDec(saturate(F));
    float ws = PfLum(sa), wd = PfLum(PfDec(saturate(alb)) * (1.0 - sa));
    // (Mon 14 Dec night, pdz_pt_lobe_share_Mon14Dec, speed only) the mirror lobe at its true weight: a weak reflection sends its
    // ray less often and is weighed up by it (the same light on average; what one ray adds stays under the light it meets)
    ws = ws <= 0.01 ? 0.0 : PfLobeShare() ? ws : max(ws, 0.25);
    wd = wd <= 0.01 ? 0.0 : max(wd, 0.25);
    lobe_p = (ws + wd > 0.0 ? ws / (ws + wd) : 1.0) * PfRayThin(); // (pdz_pt_refl_rays_Mon14Dec: sent less often, weighed up below)
    if (lobe_p <= PtRand(seed))
    {
      return float4(0.0, 0.0, 0.0, 0.0); // (this frame the pixel's ray is the diffuse bounce's)
    }
  }
  // (Fri 4 Dec, part 4) Rare's stored normal has 8 bits a component: steps of half a degree, more where the surface is seen at
  // a shallow angle, and a mirror shows thin lights broken into blocks. The neighbours on the same surface whose stored value
  // differs by no more than the rounding are the same smooth surface: their mean is its direction between the steps.
  // (Only for a true mirror ray: a spread lobe is far wider than the steps.)
  float3 Nr = N;
  [branch] if (pad[0].y > 1.5 && (sharp || expo >= prm.y))
  {
    float3 sum = N;
    float rot = 6.2831853 * PtRand(seed);
    float2 px1 = PxUv();
    [unroll] for (int k = 0; k < 8; ++k)
    {
      float rk = 10.0 * sqrt((float(k) + 0.5) / 8.0), ak = rot + 2.3999632 * float(k);
      float2 uk = uv + px1 * rk * float2(cos(ak), sin(ak));
      float3 nk = NormalAt(uk);
      nk.z = N.z < 0.0 ? -nk.z : nk.z;
      float2 dk = abs(nk.xy - N.xy);
      float zk = ViewZ(uk);
      if (max(dk.x, dk.y) < 0.0118 && abs(zk - P.z) < 0.03 * abs(P.z))
      {
        sum += nk;
      }
    }
    Nr = normalize(sum);
    // (a flat face: the traced scene's own triangle has the exact direction; blended in by how closely the two agree, so a
    // curved panel's facets never show)
    if (found != 0 && dot(gN, N) > 0.9)
    {
      float2 off = abs(gN.xy - Nr.xy);
      Nr = normalize(lerp(Nr, gN, smoothstep(0.007, 0.003, max(off.x, off.y))));
    }
    Nr = dot(Nr, V) < 0.0 ? Nr : N;
  }
  float3 R = reflect(V, Nr);
  // the lobe: cos(theta) = u^(1 / (n + 1)) round the mirror direction; a true mirror from prm.y up
  float3 d = R;
  if (coat_lobe)
  {
    // (Sat 12 Dec, the coat's lobe: cos^(1 / variance) round the mirror direction; a direction under the surface is mirrored back
    // above it: the mirror direction itself would put a sharp image inside the soft one)
    float u7 = PtRand(seed), a7 = 6.2831853 * PtRand(seed);
    float c7 = pow(max(u7, 1e-6), 1.0 / (1.0 / coat_v + 1.0)), s7 = sqrt(saturate(1.0 - c7 * c7));
    d = normalize(PfOrtho(R, float3(s7 * cos(a7), s7 * sin(a7), c7)));
    d = dot(d, N) > 0.0 ? d : normalize(reflect(d, N) + 1e-3 * N);
  }
  else if (expo < prm.y && !sharp)
  {
    float u1 = PtRand(seed), u2 = PtRand(seed);
    // (Rare's exponent is a highlight's, measured at the half vector; round the mirror direction the same lobe is
    // four times as tight)
    float lobe = expo * dbg.w * 4.0;
    float ct = pow(u1, 1.0 / (lobe + 1.0)), st = sqrt(saturate(1.0 - ct * ct)), ph = 6.2831853 * u2;
    d = PfOrtho(R, float3(st * cos(ph), st * sin(ph), ct));
    if (dot(d, N) <= 0.0)
    {
      d = R;
    }
  }
  if (soft > 0.004)
  {
    // as soft as the picture Rare painted for this surface
    float u3 = PtRand(seed), u4 = PtRand(seed);
    float tn = tan(min(soft * sqrt(-2.0 * log(max(1.0 - u3, 1e-4))), 1.2)), p4 = 6.2831853 * u4;
    float3 ds = normalize(PfOrtho(R, float3(tn * cos(p4), tn * sin(p4), 1.0)));
    d = dot(ds, N) > 0.0 ? ds : R;
  }
  float3 o = gun ? P + N * 0.1 : PfSeen(P, PfStart(P, N) + N * PfLift(P.z));
  RayDesc ray;
  ray.Origin = o;
  ray.Direction = d;
  ray.TMin = 0.0;
  ray.TMax = 1e5;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  float3 L;
  float hit_t = 20000.0; // (the sky: far)
  bool met = false, held = false; // held: the ray met a piece the camera carries (the gun's reflection of itself)
  [branch] if (PfDepth() > 0)
  {
    // (Sat 5 Dec, part 6) the whole material of what the ray meets, and further mirrors (PfRayLight)
    float lobe_w6 = (PfDbgZ() <= 0.0 && (sharp || expo >= prm.y) ? 0.0 : 0.6 / sqrt(expo + 1.0)) + soft;
    pt_bump = dbg.y;
    pf_need = clamp(4.0 * max(F.r, max(F.g, F.b)), 0.25, 1.0);
    pf_rough = (expo < prm.y && !sharp) || soft > 0.004; // (TRACK B) this ray was sent into a spread lobe
    pf_cone = pf_rough ? lobe_w6 : 0.0;
    pf_how = 0;
    pf_why = 0;
    pf_thr0 = PfLum(PfDec(saturate(F))) / lobe_p; // (TRACK B: Russian roulette's start)
    pf_boost = 1.0;
    L = PfRayLight(o, d, seed, 2.0 * abs(c0.y) * PxUv().y + (PfDbgZ() > 0.0 ? lobe_w6 : 0.25 * lobe_w6), 1, own_geometry, PfDepth(), 0u, 0.0, hit_t);
    pf_rough = false;
    pf_cone = 0.0;
    pf_need = 1.0;
    pf_thr0 = 1.0;
    held = hit_t < 0.0;
    hit_t = abs(hit_t);
    met = hit_t < 19999.0;
  }
  else
  {
  pt_body_near = PfBodyNear(ray.Origin); // (Sun 6 Dec) a reflection leaving a surface near the eye: not her own body
  q.TraceRayInline(tlas, 0, 0xFD, ray);
  PT_PROCEED(q);
  pt_body_near = false;
  met = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    L = PfSky(d, false); // the sky
  }
  else
  {
    hit_t = max(q.CommittedRayT(), 1.0);
    // (Sat 5 Dec) what the surface's gloss does to the picture is done by the rays themselves; blurring the texture by it as well
    // took the detail out of every reflection. Without Ray Reconstruction (dbg.z > 0) the blur stays: its noise is too much there
    float lobe_w = (PfDbgZ() <= 0.0 && (sharp || expo >= prm.y) ? 0.0 : 0.6 / sqrt(expo + 1.0)) + soft;
    float spread = 2.0 * abs(c0.y) * PxUv().y + (PfDbgZ() > 0.0 ? lobe_w : 0.25 * lobe_w);
    pt_bump = dbg.y;
    PtHit h = PtSurface(o, d, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                        q.CommittedTriangleBarycentrics(), spread);
    pt_bump = 0.0;
    float3 ho = h.Po + h.N * PfLiftHit(h.P.z);
    // (Thu 31 Dec, the fast first start: PfHitLight stands in this older path (reflection depth 0) ONCE, in a loop of two turns,
    // instead of twice in the text: turn 0 the surface the ray met, turn 1 the surface its second bounce met (only where there was
    // one). The same calls in the same order with the same arguments; what follows each is what followed it)
    PtHit turn_h = h;
    float3 turn_o = ho;
    bool turn_second = false;
    float3 turn_W2 = float3(0.0, 0.0, 0.0);
    float turn_p2 = 1.0;
    uint turn_g2i = 0u, turn_geometry = 0u;
    [loop] for (int turn = 0; turn < 2; ++turn)
    {
    if (turn == 0)
    {
      pf_need = clamp(4.0 * max(F.r, max(F.g, F.b)), 0.25, 1.0); // (a faint reflection: its bounced light less often)
    }
    float3 turn_E = PfHitLight(turn_h, turn_o, seed, 1);
    if (turn == 0)
    {
    float3 E = turn_E;
    pf_need = 1.0;
    L = PfDec(h.albedo) * E;
    // (a glowing piece does not light itself by way of its own mirror image: a curved trim's ray lands on the trim)
    uint hit_geometry = q.CommittedInstanceID() + q.CommittedGeometryIndex();
    if ((h.flags & 16u) && hit_geometry != own_geometry)
    {
      L += PfDec(h.emissive * sgi.w);
    }
    // (day, Step 6) the second bounce: the hit's own environment term (Rare's weight and mask, its rise at the
    // silhouette taken against the arriving ray), one mirror ray. Rare's specular term only where the hit's gloss is
    // known (Sun 6 Dec, B group 2: Rare's exponent from its surface program, PfHitSpecF); a rough surface must not mirror.
    float c2 = 1.0 - saturate(dot(-d, h.N));
    // (water's record keeps other things in those places: its own ray path reads them)
    float3 F2 = !two || (h.flags & 128u) != 0u ? float3(0.0, 0.0, 0.0) : PfTueBit(256u) && h.phys == 0u && PfShineLevel(h.envm) >= 0.0 ? PfShineHit(h.env, h.envm, h.spec * h.f0, 1.0 + c2 * c2) : PfRareW() && !PfRareHits() ? min(max(h.env, 0.0) * (1.0 + c2 * c2) * saturate(h.spec * h.f0), 1.0) : PfEnvF(h.env, h.spec * h.f0, 1.0 + c2 * c2, 0.0); // (Tue 15 Dec, item 4: bit 256)
    float3 Fg2 = two && (h.flags & 640u) == 0u ? PfHitSpecF(h, c2) : float3(0.0, 0.0, 0.0);
    F2 = min(F2 + Fg2, 1.0);
    Fg2 = min(Fg2, F2);
    float gm2 = max(Fg2.r, max(Fg2.g, Fg2.b));
    float gq2 = gm2 > 0.0 ? gm2 / max(F2.r, max(F2.g, F2.b)) : 0.0;
    float3 W2 = F2; // (the picked term's colour over its chance; no gloss: F2 as before)
    // (Sat 5 Dec) traced with a chance that follows its strength, and divided by that chance: the same light on average
    // (Ray Reconstruction cleans the extra noise); a reflection of a reflection in a shiny room cost 10 ms a frame at the club
    float p2 = clamp(4.0 * max(F2.r, max(F2.g, F2.b)), 0.25, 1.0);
    if (max(F2.r, max(F2.g, F2.b)) > 0.02 && PtRand(seed) < p2)
    {
      RayDesc r2;
      r2.Origin = ho;
      r2.Direction = reflect(d, h.N);
      // (Sun 6 Dec, B group 2) the gloss share's ray spread by Rare's lobe, picked by the two terms' strength
      if (gq2 > 0.0 && PtRand(seed) < gq2)
      {
        r2.Direction = PfLobeDir(r2.Direction, h.N, h.expo, seed);
        W2 = Fg2 / gq2;
      }
      else if (gq2 > 0.0)
      {
        W2 = (F2 - Fg2) / max(1.0 - gq2, 1e-4);
      }
      r2.TMin = 0.0;
      r2.TMax = 1e5;
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q2;
      q2.TraceRayInline(tlas, 0, 0xFD, r2);
      PT_PROCEED(q2);
      float3 L2;
      if (q2.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      {
        L2 = PfSky(r2.Direction, false);
      }
      else
      {
        uint g2i = q2.CommittedInstanceID() + q2.CommittedGeometryIndex();
        PtHit h2 = PtSurface(ho, r2.Direction, q2.CommittedRayT(), g2i, q2.CommittedPrimitiveIndex(), q2.CommittedTriangleBarycentrics(),
                             2.0 * spread);
        float3 h2o = h2.Po + h2.N * PfLiftHit(h2.P.z);
        turn_h = h2; // (its light: the loop's second turn)
        turn_o = h2o;
        turn_second = true;
        turn_W2 = W2;
        turn_p2 = p2;
        turn_g2i = g2i;
        turn_geometry = hit_geometry;
      }
      if (!turn_second)
      {
        L += PfDec(W2 * PfEnc(L2)) / p2; // (as light, like everything else)
      }
    }
    if (!turn_second)
    {
      break;
    }
    }
    else
    {
      float3 L2 = PfDec(turn_h.albedo) * turn_E;
      if ((turn_h.flags & 16u) && turn_g2i != turn_geometry)
      {
        L2 += PfDec(turn_h.emissive * sgi.w);
      }
      L += PfDec(turn_W2 * PfEnc(L2)) / turn_p2; // (as light, like everything else)
    }
    }
  }
  }
  L = PfEnc(L);
  // (day) Rare's fog along the way: the same law as its material programs (saturate(distance x c[30].x + c[30].y)
  // towards c[31]), over the path eye -> surface -> hit. A ray that leaves the scene shows the sky as it is: Rare
  // does not fog its sky by distance (fogging it to the full fog colour turned a black van grey)
  if (met)
  {
    float way = length(P) + hit_t;
    L = PfFogWay(L, saturate(way * abs(stc.y) + stc.z), saturate(abs(P.z) * abs(stc.y) + stc.z)); // (fs: as the composite's)
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 27))
  {
    // (Mon 7 Dec, TRACK B, testing) how this reflection's ray ended
    return float4(pf_how == 1 ? float3(0.0, 1.0, 0.0) : pf_how == 2 ? float3(1.0, 0.0, 0.0) : pf_how == 3 ? float3(0.0, 0.0, 1.0)
                  : !met ? float3(0.0, 0.5, 0.5) : float3(0.2, 0.2, 0.2), 100.0);
  }
  if ((PF_TEST && int(rimc.x + 0.5) == 29))
  {
    // (Tue 8 Dec, TRACK B, testing) why this reflection's ray was or was not answered by the cache
    return float4(pf_how == 1 ? float3(0.0, 1.0, 0.0) : pf_how == 2 ? (pf_why == 1 ? float3(1.0, 0.0, 0.0) : float3(0.0, 0.0, 1.0))
                  : float3(0.0, 0.0, 0.0), 100.0);
  }
  if ((uint(rf2.x + 0.5) & 1u) == 0u) // (Tue 8 Dec, TRACK B, testing: pdz_pt_refl_cost_test_Tue08Dec 1 leaves them out)
  {
    // (Tue 8 Dec, TRACK B: pdz_pt_refl_fx_chance_Tue08Dec) Remix's chance: 1/2 behind a smooth surface to 1/16 behind a rough
    // one, by the surface's perceptual roughness (Rare's exponent n as a GGX surface: (2 / (n + 2))^(1/4)); a mirror layer
    // (Remix: primary surface replacement, a primary ray) looks every frame
    float fxp = 1.0;
    if ((uint(rf2.z + 0.5) & 1u) != 0u && dlt == 0u)
    {
      float pr = sharp || expo >= prm.y ? 0.0 : pow(2.0 / (max(expo, 0.0) + 2.0), 0.25);
      fxp = lerp(0.5, 1.0 / 16.0, saturate(pr));
    }
    if (fxp >= 1.0 || PtRand(seed) < fxp)
    {
      pf_fx_gain = 1.0 / fxp;
      L = PfEffects(L, o, d, met ? hit_t : 1e5);
      pf_fx_gain = 1.0;
    }
  }
  // (a reflected lamp is bright, but one ray must not carry more than twice full white)
  float l = PfLum(L);
  // (part 3) RTX Remix's primary surface replacement keeps the reflected radiance whole (its firefly filter acts on indirect
  // light only); the 2x white limit stays on every other reflection
  float lim = psr_full && dlt != 0u ? 1e30 : min(sgi2.w, 2.0);
  if (pf_boost > 1.0 && lim < 1e29)
  {
    lim = PfEnc(PfDec(float3(lim, lim, lim)) * min(pf_boost, 16.0)).x; // (TRACK B: a roulette survivor's weight is no firefly)
  }
  if ((uint(rfl.w + 0.5) & 2u) != 0u && lim < 1e29)
  {
    // (Mon 7 Dec, TRACK B: pdz_pt_firefly_remix_Mon07Dec, part 2) Remix's rule for the light a surface's own reflection brings
    // (its primary indirect specular signal): each colour at most 50, as light (before: twice full white on screen, 3.7
    // as light, by brightness: a lamp seen in a soft reflection lost most of its light)
    float c50 = 50.0 * min(pf_boost, 16.0);
    L = PfEnc(min(PfDec(max(L, 0.0)), float3(c50, c50, c50)));
  }
  else
  {
    L = l > lim ? L * (lim / l) : L;
  }
  pf_boost = 1.0;
  if (!(l >= 0.0 && l < 1e9))
  {
    L = float3(0.0, 0.0, 0.0); // (not a number: nothing)
  }
  // (day) a = the reflected ray's length (the denoiser's virtual image); 0 = none; negative: of a piece the camera carries
  if (lobe_p < 1.0)
  {
    return float4(PfEnc(PfDec(max(L * F, 0.0)) / lobe_p), held ? -hit_t : hit_t); // (TRACK B: weighed up as light)
  }
  return float4(L * F, held ? -hit_t : hit_t);
}
struct PfReflectOut
{
  float4 r : SV_Target0;
  float4 share : SV_Target1;
};
PfReflectOut main(float4 pos : SV_Position)
{
  pf_rt0_in = 2; // (Thu 10 Dec) where Rare's RT0 is in this pass (PfHaveRt0)
  PfReflectOut o;
  float3 share = float3(0.0, 0.0, 0.0);
  o.r = PfReflectMain(pos, share);
  o.share = float4(saturate(share), 1.0);
  return o;
}
)HLSL";

// (part 5) How soft Rare painted each reflection picture. Rare reflects a painted picture on its materials: hard-edged on car
// paint, a soft one on concrete. The traced reflection of a surface is as sharp as its picture: the width of the picture's
// main edges is its contrast over their steepness; 3 texels is what a hard edge measures. Out: the blur that makes a hard
// edge that soft, as an angle of the mirror direction (the picture's width is 2 radians at its middle). One pixel a picture.
const char kPfSoft[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  uint i = uint(prm.y + 0.5), w = 0, h = 0; // the picture's texture
  if (prm.x < 0.5)
  {
    return float4(0.0, 0.0, 0.0, 0.0); // (the switch)
  }
  albedo_tex[NonUniformResourceIndex(i)].GetDimensions(w, h);
  // (Sat 12 Dec, pdz_pt_coat_gloss_Sat12Dec: the table's second row) THE PICTURE READ COMPLETELY. The first row (as before, for
  // every rule that had it) gives 0, "a mirror", for a picture under 32 texels and for a picture of one colour: but a picture with
  // nothing in it is the softest there is (Rare shows no image at all, only a sheen: the Subway containers), and a small one is the
  // coarsest. The second row: any picture from 4 texels up is measured; one colour = no image (4 radians: wider than any lobe);
  // and no picture is sharper than its own texels (the hardware's bilinear fetch between two texels: 0.41 of a texel, a texel
  // being 2 / w radians)
  bool whole = pos.y > 1.0;
  if (whole ? (w < 4 || h < 4) : (w < 32 || h < 32))
  {
    return float4(whole ? 4.0 : 0.0, 0.0, 0.0, 0.0);
  }
  float lo = 1e9, hi = 0.0, g2 = 0.0, g4 = 0.0;
  [loop] for (int k = 0; k < 256; ++k)
  {
    float r = 0.45 * sqrt((float(k) + 0.5) / 256.0), a = 2.3999632 * float(k);
    int2 p = int2((0.5 + r * float2(cos(a), sin(a))) * float2(w - 2, h - 2));
    float c = PfLum(albedo_tex[NonUniformResourceIndex(i)].Load(int3(p, 0)).rgb);
    float dx = PfLum(albedo_tex[NonUniformResourceIndex(i)].Load(int3(p + int2(1, 0), 0)).rgb) - c;
    float dy = PfLum(albedo_tex[NonUniformResourceIndex(i)].Load(int3(p + int2(0, 1), 0)).rgb) - c;
    float g = dx * dx + dy * dy;
    lo = min(lo, c);
    hi = max(hi, c);
    g2 += g;
    g4 += g * g;
  }
  if (hi - lo < 0.02 || g4 < 1e-12)
  {
    return float4(whole ? 4.0 : 0.0, 0.0, 0.0, 0.0); // (one colour: nothing to go by, as before; read completely: no image)
  }
  float edge = (hi - lo) / sqrt(g4 / g2);
  float sf = sqrt(max(edge * edge - 9.0, 0.0)) / 2.507 * 2.0 / float(w);
  float tx = 0.41 * 2.0 / float(w);
  return float4(whole ? min(sqrt(sf * sf + tx * tx), 4.0) : sf, 0.0, 0.0, 0.0);
}
)HLSL";

// (Thu 3 Dec, part 2) Rare's planar reflection view, traced. Rare's water (and mirror-floor) programs find a pixel's
// reflection by projecting its view position P: uv = (a . P / w . P, b . P / w . P) x (0.5, -0.5) + 0.5 (a, b, w =
// mir[0..2]: the main view's own projection). A texel of the view is therefore the eye's ray through that screen
// place; what it must show is that ray mirrored at the water's plane (mir[4].xyz n, mir[3].w h: from the view matrix
// Rare sets for its own reflection pass), the hit lit as a reflected hit is. Display values, as Rare's own view holds.
const char kPfMirror[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  pf_rt0_in = 0; // (Thu 10 Dec) where Rare's RT0 is in this pass (PfHaveRt0)
  float2 uv = pos.xy * size.zw;
  float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
  float4 n1 = mir[0] - ndc.x * mir[2], n2 = mir[1] - ndc.y * mir[2];
  float3 d = cross(n1.xyz, n2.xyz);
  float dl = length(d);
  float3 n = mir[4].xyz;
  if (dl < 1e-12)
  {
    return float4(0.0, 0.0, 0.0, 1.0);
  }
  d /= dl;
  // (Rare looks the view up at the pixel's own screen position: the rows are the main view's projection, the line is the
  // eye's ray through this texel.) Forward: w . d > 0. The first of Rare's water on it (a late piece, flag 128: not opaque,
  // taken only here).
  d = dot(mir[2].xyz, d) < 0.0 ? -d : d;
  float t0 = 0.0;
  float3 o;
  {
    RayDesc er;
    er.Origin = float3(0.0, 0.0, 0.0);
    er.Direction = d;
    er.TMin = 1.0;
    er.TMax = 1e6;
    // (part 5) WATER only, whatever stands in front of it: this pass is read by water pixels the eye can see, and it is the
    // water under the texel that mirrors. (The player's own head stood round the eye: its hair, cut out by alpha, was
    // the first thing met, and the docks' water mirrored no boat.)
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE> eq;
    eq.TraceRayInline(tlas, 0, 0xFD, er);
    while (eq.Proceed())
    {
      if (eq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(eq.CandidateTriangleFrontFace()) &&
          (mats.Load((eq.CandidateInstanceID() + eq.CandidateGeometryIndex()) * 96 + 4) & 128u))
      {
        eq.CommitNonOpaqueTriangleHit();
      }
    }
    int mdbg = int(cg.z + 0.5); // (testing)
    if (mdbg == 7)
    {
      return float4(1000.0, 0.0, 1000.0, 1.0); // (part 5, testing) the source view: the traced planar view
    }
    uint egi = 0, efl = 0;
    if (eq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      egi = eq.CommittedInstanceID() + eq.CommittedGeometryIndex();
      efl = mats.Load(egi * 96 + 4);
    }
    if (mdbg == 6)
    {
      // (testing) where the water was found against Rare's own mirror plane: green within 2 %, red not, blue one of them missing
      float dn6 = dot(n, d), tp = abs(dn6) > 1e-5 ? mir[3].w / dn6 : -1.0;
      bool hw = eq.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
      return !hw || tp <= 0.0 ? float4(0.0, 0.0, 1.0, 1.0) : abs(tp - eq.CommittedRayT()) < 0.02 * tp + 5.0 ? float4(0.0, 1.0, 0.0, 1.0) : float4(1.0, 0.0, 0.0, 1.0);
    }
    if (mdbg == 1)
    {
      // (red: the eye's ray meets nothing at all; yellow: something that is no mirror; magenta: no mirror plane known)
      bool any = eq.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
      return (efl & 128u) ? float4(0.0, 0.0, 1.0, 1.0) : (efl & 64u) ? float4(0.0, 1.0, 0.0, 1.0) : any ? float4(1.0, 1.0, 0.0, 1.0) :
             mir[4].w > 0.5 && dot(n, n) > 0.5 ? float4(1.0, 0.0, 0.0, 1.0) : float4(1.0, 0.0, 1.0, 1.0);
    }
    float3 mn = n;
    float3 mp;
    if (efl & 192u)
    {
      PtHit ms = PtSurface(er.Origin, d, eq.CommittedRayT(), egi, eq.CommittedPrimitiveIndex(), eq.CommittedTriangleBarycentrics(), 2.0 * size.z);
      t0 = eq.CommittedRayT();
      mn = ms.N;
      mp = ms.P;
      // (part 5) Rare mirrors its reflection view at one level plane, and its water program adds the ripples when it reads
      // the view: the waves of the water's own mesh (as they stood when it was captured) would count them twice
      mn = mir[4].w > 0.5 && dot(n, n) > 0.5 && abs(dot(mn, n)) > 0.7 ? n : mn;
    }
    else
    {
      // (Fri 4 Dec) no mirror surface under this texel (its ripples look a little past the water's edge): the same ray
      // mirrored at Rare's own mirror plane. A ray that misses the plane (above the horizon) goes on as at the horizon
      float dn = dot(n, d);
      t0 = abs(dn) > 1e-5 ? mir[3].w / dn : -1.0;
      t0 = t0 > 0.0 ? min(t0, 1e5) : 1e5;
      mp = d * t0;
    }
    mn = dot(mn, d) > 0.0 ? -mn : mn;
    d = reflect(d, mn);
    o = mp + mn * (0.002 * t0 + 1.0) + d * 1.0;
    if (mdbg == 5)
    {
      // (testing) the mirrored ray against the world's up: green up, red down; blue = the surface's normal's up part
      float3 upv = normalize(float3(w2v[0].y, w2v[1].y, w2v[2].y));
      return float4(dot(d, upv) > 0.0 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0), 1.0) + float4(0.0, 0.0, abs(dot(mn, upv)), 0.0);
    }
  }
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 104729u);
  RayDesc ray;
  ray.Origin = o;
  ray.Direction = d;
  ray.TMin = 0.0;
  ray.TMax = 1e5;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  pt_body_near = PfBodyNear(ray.Origin); // (Sun 6 Dec) a reflection leaving a surface near the eye: not her own body
  q.TraceRayInline(tlas, 0, 0xFD, ray);
  PT_PROCEED(q);
  pt_body_near = false;
  float3 L;
  [branch] if (PfDepth() > 0 && int(cg.z + 0.5) == 0)
  {
    // (Sat 5 Dec, part 6) the whole material of what the ray meets (PfRayLight)
    float ft;
    pt_bump = (fri.w & 16u) != 0u ? -1.0 : 0.0; // (Sat 19 Dec night, pdz_pt_mirror_round_Sat19Dec) with Rare's bump map (-1: its direction, as pdz_pt_full_refl_bumps_Sat05Dec)
    L = PfEnc(PfRayLight(o, d, seed, 2.0 * size.z, 4, 0xFFFFFFFFu, PfDepth(), 128u, 1e9, ft));
    pt_bump = 0.0;
    if (ft < 19999.0)
    {
      L = PfFogWay(L, saturate((t0 + ft) * abs(stc.y) + stc.z), saturate(t0 * abs(stc.y) + stc.z));
    }
    L = PfEffects(L, o, d, ft < 19999.0 ? ft : 1e5);
    float l6 = PfLum(L);
    return float4(l6 >= 0.0 && l6 < 1e9 ? L : float3(0.0, 0.0, 0.0), 1.0);
  }
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    L = PfEnc(PfSky(d, false)); // the sky
  }
  else
  {
    PtHit h = PtSurface(o, d, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                        q.CommittedTriangleBarycentrics(), 2.0 * size.z);
    float3 ho = h.Po + h.N * PfLiftHit(h.P.z);
    float3 E = PfHitLight(h, ho, seed, 4); // (several paths: the water's view has no filter over time)
    L = PfDec(h.albedo) * E;
    if (h.flags & 16u)
    {
      L += PfDec(h.emissive * sgi.w);
    }
    L = PfEnc(L);
    // Rare's fog over the way from the eye by the mirror
    L = PfFogWay(L, saturate((t0 + q.CommittedRayT()) * abs(stc.y) + stc.z), saturate(t0 * abs(stc.y) + stc.z));
  }
  L = PfEffects(L, o, d, q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? q.CommittedRayT() : 1e5);
  if (int(cg.z + 0.5) == 4)
  {
    // (testing) what the mirrored ray hit: its texture colour (black: nothing)
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 0.0, 1.0);
    }
    PtHit hd = PtSurface(o, d, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                         q.CommittedTriangleBarycentrics(), 2.0 * size.z);
    return float4(hd.albedo, 1.0);
  }
  if (int(cg.z + 0.5) == 2)
  {
    bool hit = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    return hit ? float4(1.0, 1.0, 0.0, 1.0) : float4(0.5, 0.5, 0.5, 1.0);
  }
  float l = PfLum(L);
  if (!(l >= 0.0 && l < 1e9))
  {
    L = float3(0.0, 0.0, 0.0);
  }
  return float4(L, 1.0);
}
)HLSL";

// (part 5) What each pixel of Rare's water reflects. Rare's own program wrote its rippled normal and depth (t_d) for the pixel; a
// ray goes out by that normal, and the same program then reads the answer at the same pixel, in its own light, colour and fog.
const char kPfWater[] = R"HLSL(
static uint seed_fall = 0u;
float4 main(float4 pos : SV_Position) : SV_Target
{
  pf_rt0_in = 0; // (Thu 10 Dec) where Rare's RT0 is in this pass (PfHaveRt0)
  float4 w = t_d.Load(int3(int2(pos.xy), 0));
  float l2 = dot(w.xyz, w.xyz);
  if (w.w < 0.5 || l2 < 0.25)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float2 uv = SceneUv(pos);
  // (Mon 7 Dec, TRACK B, pdz_pt_water_mask_Mon07Dec: trb.y) this draw's pixels were marked without the game's depth test: water
  // behind a solid surface of the picture (nearer by more than 1 % + 1 cm) is not traced: the draw that follows never reads it
  if (frac(trb.y * 0.5) > 0.25) // (Thu 10 Dec night: + 2 is pdz_pt_water_normal_world_Thu10Dec)
  {
    float sz = ViewZ(uv);
    if (sz > -1e6 && -sz < w.w * 0.99 - 1.0)
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
  }
  float2 nd = UvToNdc(uv);
  float3 d = float3(-nd * c0.xy, -1.0);
  float3 P = d * w.w;
  float t0 = length(P);
  d /= length(d);
  float3 N = w.xyz / sqrt(l2);
  // (Mon 14 Dec, Part 2: pdz_pt_sea_rare_uv_Mon14Dec) a sea program wrote RARE'S OWN MIRROR PLACE (u, v, 2, depth): the place in its
  // mirror picture it reads, its pixel's own place pushed by its animated ripple texture. That texel of Rare's picture is the eye's
  // ray through that place mirrored at the water's level plane, from where it meets the plane: the ray traced below
  bool rare_uv = w.z > 1.5;
  float3 dq = d, oq = P;
  if (rare_uv)
  {
    float2 nq = float2(scn.w * (w.x * 2.0 - 1.0), 1.0 - w.y * 2.0);
    if (cg.z > 12.5 && cg.z < 13.5)
    {
      float2 dl = nq - nd;
      return float4(PfEnc(float3(0.25 + 2.0 * max(dl.x, 0.0) + 2.0 * max(-dl.y, 0.0), 0.25 + 2.0 * max(-dl.x, 0.0) + 2.0 * max(-dl.y, 0.0),
                                 0.25 + 2.0 * max(dl.y, 0.0))), 1.0);
    }
    float3 up0 = normalize(float3(w2v[0].y, w2v[1].y, w2v[2].y));
    float3 dqu = float3(-nq * c0.xy, -1.0);
    float gq = dot(up0, dqu), gp = dot(up0, P);
    float sq = abs(gq) > 1e-6 ? gp / gq : -1.0;
    dq = normalize(dqu);
    oq = sq > 0.0 ? dqu * min(sq, 1e5 / max(length(dqu), 1e-6)) : P;
    N = up0;
  }
  else if (cg.z > 12.5 && cg.z < 13.5)
  {
    return float4(PfEnc(float3(1.0, 0.0, 1.0)), 1.0);
  }
  // (Thu 10 Dec night, TRACK B, pdz_pt_water_normal_world_Thu10Dec: trb.y >= 2) Rare's rippled normal as a world direction: into the view
  uint wf3 = rare_uv ? 0u : (uint(trb.y + 0.5) >> 2) & 3u;
  if (rare_uv)
  {
  }
  else if (wf3 == 3u)
  {
    // (Sun 13 Dec, pdz_pt_water_frame_Sun13Dec 3) Rare's own space: the view's. Rare rebuilt the base normal's z as >= 0; the
    // level water's true up (up_v) has z < 0 when the camera looks up: give it back (the ripple's tilt is kept)
    float3 up_v = normalize(float3(w2v[0].y, w2v[1].y, w2v[2].y));
    if (up_v.z < 0.0 && dot(N, up_v) > 0.6)
    {
      N = normalize(N + float3(0.0, 0.0, 2.0 * up_v.z));
    }
  }
  else if ((uint(trb.y + 0.5) & 2u) != 0u)
  {
    // (Sun 13 Dec, pdz_pt_water_frame_Sun13Dec: trb.y + 4 / + 8) Rare's normal in the water's own frame (z its up) into the world
    uint wf = (uint(trb.y + 0.5) >> 2) & 3u;
    N = wf == 1u ? float3(N.x, N.z, N.y) : wf == 2u ? float3(N.x, N.z, -N.y) : N;
    N = normalize(float3(dot(w2v[0].xyz, N), dot(w2v[1].xyz, N), dot(w2v[2].xyz, N)));
  }
  if (cg.z > 6.5 && cg.z < 7.5)
  {
    return float4(0.0, 1000.0, 0.0, 1.0); // (part 5, testing) the source view: traced pixel by pixel
  }
  // the water's own plane, as far as it is level (Rare's mirror plane), else the rippled surface itself
  float3 up1 = normalize(float3(w2v[0].y, w2v[1].y, w2v[2].y));
  float3 G = abs(dot(N, up1)) > 0.8 ? up1 : N;
  G = dot(G, d) > 0.0 ? -G : G;
  N = dot(N, G) < 0.0 ? -N : N;
  // (Mon 14 Dec night, the one water rule: pdz_pt_water_ripple_rare_Mon14Dec, trb.y + 16) level water's mirror tilted by Rare's
  // ripple at Rare's own strength. Rare moves its mirror lookup by 0.25 x the ripple on the screen (0.25 x c0.y radians); a mirror
  // tilted by k x the ripple turns the ray by 2 k x the ripple: the same when k = 0.125 x c0.y. A real direction in space (the
  // normal passed through the surface's own tangents), so nothing slides when the camera turns
  // (Sun 20 Dec, C1: pdz_pt_water_painted_ripple_Sun20Dec, cg.y -3) not where Rare's program has no mirror view but looks the mirrored
  // direction itself up in a small painted picture (the Bridge, the Temple's pool): there his reflection turns by the WHOLE ripple
  if (!rare_uv && (uint(trb.y + 0.5) & 16u) != 0u && abs(dot(N, up1)) > 0.8 && cg.y < 0.9 && cg.y > -2.5)
  {
    N = normalize(G + 0.125 * abs(c0.y) * (N - G));
  }
  float nd2 = dot(N, rare_uv ? dq : d);
  N = rare_uv ? N : nd2 > -0.02 ? normalize(N - d * (nd2 + 0.02)) : N; // (a ripple's far side: seen edge-on)
  float3 r = reflect(rare_uv ? dq : d, N);
  // (Sat 5 Dec) the Mansion's waterfall (cg.y): broken water. Its small waves as steep as wind-torn water's are measured to be at
  // the speed a ten-metre fall reaches, 14 m/s (Cox and Munk: mean square slope 0.003 + 0.00512 x speed), and water's own
  // reflectance (index 1.33: 2 % straight on)
  float share = 1.0;
  // (Fri 18 Dec, item 6a: pdz_pt_waterfall_shadow_Fri18Dec, fri.x bit 32) the sun's shadow on the waterfall's sheet from the trace:
  // one shadow ray from the sheet's point, sent to Rare's waterfall program in the alpha beside the exponent (4 x (1 + 15 x seen))
  float kq = 0.0;
  if (cg.y > 0.9 && (fri.x & 32u) != 0u && dot(sun.xyz, sun.xyz) > 0.5)
  {
    kq = 4.0 * (1.0 + round(saturate(PfVisSun(P + G * (0.002 * t0 + 1.0), sun.xyz)) * 15.0));
  }
  if (cg.y > 0.9)
  {
    const float a = 0.2732; // sqrt(0.0747)
    seed_fall = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 91733u);
    float3 T = normalize(cross(abs(N.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0), N)), B = cross(N, T);
    float3 v = float3(dot(-d, T), dot(-d, B), max(dot(-d, N), 0.02));
    // one of the small faces the eye can see (Heitz 2018)
    float3 vh = normalize(float3(a * v.x, a * v.y, v.z));
    float3 t1 = vh.z < 0.9999 ? normalize(float3(-vh.y, vh.x, 0.0)) : float3(1.0, 0.0, 0.0), t2 = cross(vh, t1);
    float rad = sqrt(PtRand(seed_fall)), phi = 6.2831853 * PtRand(seed_fall);
    float p1 = rad * cos(phi), p2 = rad * sin(phi), k = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - k) * sqrt(saturate(1.0 - p1 * p1)) + k * p2;
    float3 nh = p1 * t1 + p2 * t2 + sqrt(saturate(1.0 - p1 * p1 - p2 * p2)) * vh;
    float3 hh = normalize(float3(a * nh.x, a * nh.y, max(nh.z, 1e-4)));
    float3 m = hh.x * T + hh.y * B + hh.z * N;
    r = reflect(d, m);
    float nl = dot(r, N), c5 = 1.0 - saturate(dot(-d, m));
    if (nl <= 0.0)
    {
      return float4(0.0, 0.0, 0.0, clamp(dbg.x, 1.0, 3.5) + kq); // (into the sheet: no light this way)
    }
    float fr = 0.0201 + 0.9799 * c5 * c5 * c5 * c5 * c5;
    float a2 = a * a, gl = 2.0 * nl / (nl + sqrt(a2 + (1.0 - a2) * nl * nl)), gv = 2.0 * v.z / (v.z + sqrt(a2 + (1.0 - a2) * v.z * v.z));
    share = fr * gl * gv / max(gl + gv - gl * gv, 1e-4) / max(gv, 1e-4);
  }
  float rg = dot(r, G);
  r = rg < 0.01 ? normalize(r + G * (0.01 - rg)) : r; // (a ripple would send it into the water: along the surface)
  float3 d_eye = d; // (Fri 11 Dec, pdz_pt_water_through_Fri11Dec) the way the eye looks at the water
  // (Fri 11 Dec, pdz_pt_water_fresnel_Fri11Dec, cg.y -2) water's own reflectance here (Schlick, index 1.33), for Rare's water program
  float fw1 = 1.0 - saturate(dot(-d_eye, N)), fw2 = fw1 * fw1;
  float fwater = 0.0201 + 0.9799 * fw2 * fw2 * fw1;
  share = cg.y > 0.5 && cg.y < 0.9 ? fwater : share; // (Sat 19 Dec night, pdz_pt_water_bare_Sat19Dec) water without a picture of Rare's
  d = r;
  float3 o = (rare_uv ? oq : P) + G * (0.002 * (rare_uv ? length(oq) : t0) + 1.0);
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 76801u);
  RayDesc ray;
  ray.Origin = o;
  ray.Direction = d;
  ray.TMin = 0.0;
  ray.TMax = 1e5;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  float3 L;
  float ft6 = 20000.0;
  bool met6 = false;
  // (Thu 10 Dec, testing, pdz_pt_water_source_view_Mon07Dec 2 / 3) the Mansion pool 148: 2 = every water pixel reflects the sky
  // alone (no ray), 3 = what its ray meets: red within 2 m, yellow 2-20 m, green beyond, blue the sky
  if (cg.z > 7.5 && cg.z < 8.5)
  {
    return cg.y > 0.5 ? float4(PfSky(d, false) * share, max(dbg.x, 1.0)) : float4(PfEnc(PfSky(d, false)), 1.0);
  }
  if (cg.z > 9.5) // (Thu 10 Dec, testing) 4 = a white reflection (1.0 as stored), 5 = a black one: the water program's weight and body
  {
    // 6 = the traced picture at this pixel (what lies under the water, as traced), in place of the reflection
    return cg.z < 10.5 ? float4(1.0, 1.0, 1.0, 1.0) : cg.z < 11.5 ? float4(0.0, 0.0, 0.0, 1.0) : float4(t_c.Load(int3(int2(pos.xy), 0)).xyz, 1.0);
  }
  if (cg.z > 8.5 && cg.z < 9.5)
  {
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> qd;
    qd.TraceRayInline(tlas, 0, 0xFD, ray);
    PT_PROCEED(qd);
    float td = qd.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? qd.CommittedRayT() : -1.0;
    float3 cd = td < 0.0 ? float3(0.0, 0.0, 4.0) : td < 200.0 ? float3(4.0, 0.0, 0.0) : td < 2000.0 ? float3(4.0, 4.0, 0.0) : float3(0.0, 4.0, 0.0);
    return float4(cd, cg.y > 0.5 ? max(dbg.x, 1.0) : 1.0);
  }
  // (Thu 31 Dec, the fast first start: PfRayLight stands here ONCE, in a loop of two turns, instead of twice in the text: turn 0 the
  // mirror ray, turn 1 the bent ray under a pool's water (sent only where it was sent before). Everything else is done where it
  // was and in the order it was, and each turn's ray gets the arguments it had: the same picture, half the program to build)
  float leg_Fw = 0.0;
  float3 leg_td = float3(0.0, 0.0, 0.0);
  [loop] for (int leg = 0; leg < 2; ++leg)
  {
  bool leg_go = false;
  float3 leg_o = o, leg_d = d;
  if (leg == 0)
  {
  [branch] if (PfDepth() > 0)
  {
    // (Sat 5 Dec, part 6) the whole material of what the ray meets (PfRayLight)
    pt_bump = (fri.w & 16u) != 0u ? -1.0 : 0.0; // (Sat 19 Dec night, pdz_pt_mirror_round_Sat19Dec) with Rare's bump map (-1: its direction, as pdz_pt_full_refl_bumps_Sat05Dec)
    leg_go = true;
  }
  else
  {
  pt_body_near = PfBodyNear(ray.Origin); // (Sun 6 Dec) a reflection leaving a surface near the eye: not her own body
  q.TraceRayInline(tlas, 0, 0xFD, ray);
  PT_PROCEED(q);
  pt_body_near = false;
  met6 = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  ft6 = met6 ? q.CommittedRayT() : 20000.0;
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    L = PfEnc(PfSky(d, false)); // the sky
  }
  else
  {
    PtHit h = PtSurface(o, d, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                        q.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * PxUv().y);
    float3 ho = h.Po + h.N * PfLiftHit(h.P.z);
    float3 E = PfHitLight(h, ho, seed, int(cg.x + 0.5));
    L = PfDec(h.albedo) * E;
    if (h.flags & 16u)
    {
      L += PfDec(h.emissive * sgi.w);
    }
    L = PfEnc(L);
    // Rare's fog over the way from the eye by the mirror (the waterfall's own pixel already has the fog before it)
    float f1 = saturate((t0 + q.CommittedRayT()) * abs(stc.y) + stc.z), f0 = cg.y > 0.5 ? saturate(t0 * abs(stc.y) + stc.z) : 0.0;
    L = L * (1.0 - f1) + fogc.rgb * max(f1 - f0, 0.0);
  }
  }
  }
  else
  {
  // (Mon 21 Dec night, C2: pdz_pt_water_sky_fog_Sun20Dec, fri.x 1024) water whose picture Rare mixes in AFTER its own fog (cg.y -1.25,
  // -2, -3: the Bridge's sea since f56): a reflected surface is fogged over the whole way above, but the sky it reflects was not fogged
  // at all, so the far sea stood dark and clear in front of hazed cliffs. Rare's fog over the stretch from the eye to the water, as on
  // every other surface there
  if (!met6 && (fri.x & 1024u) != 0u && cg.y < -1.125)
  {
    float fe = saturate(t0 * abs(stc.y) + stc.z);
    L = L * (1.0 - fe) + fogc.rgb * fe;
  }
  if ((fri.x & 2048u) != 0u && cg.y < -1.125)
  {
    L = fogc.rgb; // (testing, pdz_test_water_fog_Mon21Dec) the water's traced picture all fog colour: what part of the sea is it?
  }
  L = PfEffects(L, o, d, met6 ? ft6 : 1e5);
  // (Fri 11 Dec, features: pdz_pt_water_through_Fri11Dec, cg.y -1) a pool whose bed Rare shows THROUGH the water (the Mansion's
  // garden pool: the picture Rare's pool program reads is its bed, not a mirror view). The picture is water's own two parts:
  // the mirror ray's light x F and the light of what the bent ray meets under the water x (1 - F), F = water's reflectance
  // (index 1.33: 2 % straight on, Schlick), the ray bent by Snell's law at Rare's rippled normal, and the light on its way up
  // lessened by clear water's own absorption (Pope and Fry 1997, per metre: red 0.30, green 0.06, blue 0.012). Water casts
  // no shadow in the trace, so the bed has its light already
  [branch] if (cg.y < -0.5 && cg.y > -1.5 && PfDepth() > 0)
  {
    float c1 = 1.0 - saturate(dot(-d_eye, N)), c12 = c1 * c1;
    leg_Fw = 0.0201 + 0.9799 * c12 * c12 * c1;
    leg_td = refract(d_eye, N, 0.7519);
    if (dot(leg_td, leg_td) > 0.5)
    {
      float tg = dot(leg_td, G);
      leg_td = tg > -0.01 ? normalize(leg_td - G * (tg + 0.01)) : leg_td; // (a ripple would send it out of the water: along the surface)
      leg_go = true;
      leg_o = P - G * (0.002 * t0 + 1.0);
      leg_d = leg_td;
    }
  }
  }
  if (leg_go)
  {
    float leg_t = 20000.0;
    float3 leg_light = PfRayLight(leg_o, leg_d, seed, 2.0 * abs(c0.y) * PxUv().y, int(cg.x + 0.5), 0xFFFFFFFFu, PfDepth(), 128u, 1e9, leg_t);
    if (leg == 0)
    {
      ft6 = leg_t;
      L = PfEnc(leg_light);
      pt_bump = 0.0;
      met6 = ft6 < 19999.0;
      if (met6)
      {
        float f16 = saturate((t0 + ft6) * abs(stc.y) + stc.z), f06 = cg.y > 0.5 ? saturate(t0 * abs(stc.y) + stc.z) : 0.0;
        // (not where water's own reflectance mixes the picture in AFTER Rare's fog, cg.y -1.25 / -2: nothing else fogs that stretch there)
        if (PfTueBit(65536u) && cg.y <= 0.5 && cg.y > -1.125) // (Wed 16 Dec, 3.10: pdz_pt_water_fog_once_Wed16Dec) Rare's water program fogs the stretch eye to water itself
        {
          float fs6 = saturate(t0 * abs(stc.y) + stc.z);
          f16 = saturate(1.0 - (1.0 - f16) / max(1.0 - fs6, 1e-3));
        }
        L = L * (1.0 - f16) + fogc.rgb * max(f16 - f06, 0.0);
      }
    }
    else
    {
      float ftw = leg_t;
      float3 Tw = leg_light;
      float mw = (ftw < 19999.0 ? abs(ftw) : 2000.0) * 0.01;
      Tw *= exp(-float3(0.30, 0.06, 0.012) * mw);
      float lw = PfLum(Tw);
      L = PfEnc(leg_Fw * PfDec(L) + (1.0 - leg_Fw) * (lw >= 0.0 && lw < 1e9 ? Tw : float3(0.0, 0.0, 0.0)));
    }
  }
  }
  if (cg.y > 0.5)
  {
    L = PfDec(L) * share;
    float lf = PfLum(L);
    return float4(lf >= 0.0 && lf < 1e9 ? L : float3(0.0, 0.0, 0.0), clamp(dbg.x, 1.0, 3.5) + kq);
  }
  float l = PfLum(L);
  if (!(l >= 0.0 && l < 1e9))
  {
    L = float3(0.0, 0.0, 0.0);
  }
  // (the fourth channel: 1, or with cg.y -2 water's reflectance; + 2 = no exponent between screen values and light)
  return float4(L, cg.y < -1.5 ? (dbg.x > 1.0 ? fwater : 2.0 + fwater) : 1.0);
}
)HLSL";

// (Fri 4 Dec, part 4) What Rare's glass reflects. Rare's glass program shows the room behind it (refracted) under a surface of
// opacity A = a + (1 - a) (1 - n.z)^2 (a: its opacity map), and the surface carries its painted reflection: picture x light x mask
// x (1 + (1 - n.z)^2). The picture stands for what the mirror direction shows; here a ray brings that instead, and Rare's own A,
// mask and rise say how much of it there is. The view through the glass, its colour and its highlights stay Rare's.
const char kPfGlass[] = R"HLSL(
float3 PfStaticV(uint v)
{
  float3 w = asfloat(svtx.Load3(v * 20));
  return float3(dot(w2v[0].xyz, w) + w2v[0].w, dot(w2v[1].xyz, w) + w2v[1].w, dot(w2v[2].xyz, w) + w2v[2].w);
}
// (Wed 16 Dec, B7: pdz_pt_glass_mip_Wed16Dec, wed.z bit 8) the level of a pane's map at which one texel is a pixel; uv_px: the part
// of the map's square a pixel covers (0: the switch is off, level 0 as before)
float PfPaneLod(Texture2D<float4> t, float uv_px)
{
  float tw, th;
  t.GetDimensions(tw, th);
  return max(0.5 * log2(max(uv_px * tw * th, 1e-8)), 0.0);
}
float4 PfGlassMain(float4 pos)
{
  pf_glass_pass = true;
  pf_all_lamps = (wed.z & 2u) != 0u; // (Wed 16 Dec, B7: pdz_pt_glass_all_lamps_Wed16Dec)
  float2 uv = SceneUv(pos);
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  if (PfCostBit(8u))
  {
    return float4(0.0, 0.0, 0.0, 0.0); // (testing)
  }
  float3 P = ViewPos(uv);
  float2 nd = UvToNdc(uv);
  float3 d = normalize(float3(-nd * c0.xy, -1.0));
  float far = P.z < -1e6 ? 1e6 : length(P);
  RayDesc er;
  er.Origin = float3(0.0, 0.0, 0.0);
  er.Direction = d;
  er.TMin = 1.0;
  er.TMax = far;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE> eq;
  eq.TraceRayInline(tlas, 0, 0x04, er);
  while (eq.Proceed())
  {
    // (Mon 7 Dec, TRACK B: not the glass of Jo's hidden third-person gun, 512 + 2048: the camera never sees her hidden body)
    if (eq.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
    {
      continue;
    }
    uint cgi = eq.CandidateInstanceID() + eq.CandidateGeometryIndex();
    uint cfl = mats.Load(cgi * 96 + 4);
    // (Wed 16 Dec, B5: pdz_pt_glass_breakable_Wed16Dec) one of Rare's breakable panes that Rare draws as a cut-out (the Laboratory's
    // walls: the pattern is solid, the clear glass between is not drawn at all): its clear part is glass. Not at the surface
    // the pixel itself shows (the pattern)
    if ((cfl & 2560u) == 512u || ((cfl & 0x02000030u) == 0x02000020u && eq.CandidateTriangleRayT() < far * 0.999 - 0.5 &&
                                  !PtCandidate(cgi, eq.CandidatePrimitiveIndex(), eq.CandidateTriangleBarycentrics())))
    {
      eq.CommitNonOpaqueTriangleHit();
    }
  }
  if (eq.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float t0 = eq.CommittedRayT();
  uint gi = eq.CommittedInstanceID() + eq.CommittedGeometryIndex();
  uint v0 = (geo.Load(gi * 4) & 0x7FFFFFFFu) + eq.CommittedPrimitiveIndex() * 3;
  float2 bc = eq.CommittedTriangleBarycentrics();
  float3 A, e1, e2;
  if (geo.Load(gi * 4) & 0x80000000u)
  {
    A = PfStaticV(v0);
    e1 = PfStaticV(v0 + 1) - A;
    e2 = PfStaticV(v0 + 2) - A;
  }
  else
  {
    // (Wed 16 Dec, B5) a breakable cut-out pane is one of this frame's own pieces, never of the kept level
    A = DynPos(asfloat(vtx.Load3(v0 * 12)));
    e1 = DynPos(asfloat(vtx.Load3(v0 * 12 + 12))) - A;
    e2 = DynPos(asfloat(vtx.Load3(v0 * 12 + 24))) - A;
  }
  float2 ua = asfloat(svtx.Load2(v0 * 20 + 12)), u1 = asfloat(svtx.Load2(v0 * 20 + 32)) - ua, u2 = asfloat(svtx.Load2(v0 * 20 + 52)) - ua;
  float2 muv = ua + bc.x * u1 + bc.y * u2;
  float3 N = normalize(cross(e1, e2));
  N = dot(N, d) > 0.0 ? -N : N;
  uint2 m0 = mats.Load2(gi * 96);
  // (Wed 16 Dec, B5) a cut-out pane's clear part: no map and no painted weight of the pattern's, glass's own reflectance alone
  bool cut_pane = (m0.y & 0x02000230u) == 0x02000020u;
  uint nt = cut_pane ? 0u : mats.Load(gi * 96 + 68), mt = cut_pane ? 0u : mats.Load(gi * 96 + 60);
  float det = u1.x * u2.y - u1.y * u2.x;
  // (Tue 8 Dec, TRACK B: pdz_pt_glass_flat_mirror_Tue08Dec, rf2.x bits 20 and 21) Rare's bump map on a pane was drawn to
  // nudge a soft painted picture; as a sharp mirror's own shape it breaks the image of every lamp into bright shards (the
  // Datacore tunnel's cyan and yellow chips). 1 = the image is found by the pane's flat face, how much it reflects stays by
  // the bump; 2 = both by the flat face
  uint flat_mirror = (uint(rf2.x + 0.5) >> 20) & 3u;
  float3 n_flat = N;
  if (nt != 0u && abs(det) > 1e-12 && flat_mirror != 2u)
  {
    // Rare's normal map, in the directions its coordinates run over the pane
    float3 T = normalize((e1 * u2.y - e2 * u1.y) / det), B = normalize((e2 * u1.x - e1 * u2.x) / det);
    Texture2D<float4> nx = albedo_tex[NonUniformResourceIndex(nt - 1u)];
    float tw, th;
    nx.GetDimensions(tw, th);
    float foot = 2.0 * abs(c0.y) * PxUv().y * t0;
    float lod = 0.5 * log2(max(abs(det) * tw * th / max(length(cross(e1, e2)), 1e-6) * foot * foot, 1e-8));
    float2 b = nx.SampleLevel(s_wrap, muv, max(lod, 0.0)).xy * 2.0 - 1.0;
    float3 bn = normalize(b.x * T + b.y * B + sqrt(saturate(1.0 - dot(b, b))) * N);
    N = dot(bn, d) < -0.02 ? bn : N;
  }
  float pane_px = 2.0 * abs(c0.y) * PxUv().y * t0;
  float uv_px = (wed.z & 8u) != 0u ? abs(det) / max(length(cross(e1, e2)), 1e-6) * pane_px * pane_px : 0.0;
  float a = 0.0;
  if ((m0.y & 1u) && !cut_pane)
  {
    Texture2D<float4> ax = albedo_tex[NonUniformResourceIndex(m0.x)];
    a = ax.SampleLevel(s_wrap, muv, PfPaneLod(ax, uv_px)).a;
  }
  float3 w = cut_pane ? float3(0.0, 0.0, 0.0) : asfloat(mats.Load3(gi * 96 + 48));
  if (mt != 0u)
  {
    Texture2D<float4> mx = albedo_tex[NonUniformResourceIndex(mt - 1u)];
    w *= mx.SampleLevel(s_wrap, muv, PfPaneLod(mx, uv_px)).rgb;
  }
  float rise = (1.0 - abs(N.z)) * (1.0 - abs(N.z));
  float op = saturate(a + (1.0 - a) * rise);
  // (part 5) how much the pane reflects goes by the angle to the eye, not to the middle of the picture
  float ra = 1.0 - saturate(abs(dot(d, N)));
  ra *= ra;
  float3 F = min(w * (1.0 + ra), 1.0) * saturate(a + (1.0 - a) * ra);
  F *= 1.0 - saturate(t0 * abs(stc.y) + stc.z); // (Rare's fog covers the pane's surface)
  // (Fri 11 Dec, features, milestone 4: pdz_pt_glass_fresnel_Fri11Dec, rfl.z bit 4) a pane reflects by GLASS'S OWN reflectance
  // at least: 4 % seen straight on, rising to a full mirror at a glancing view (index 1.5, at the pane's flat face), where
  // Rare's painted weight x opacity gives less (a display case seen straight on: Rare's share there is nothing, so the case
  // showed no reflection at all). Not a frosted pane (its surface scatters). What shows through stays Rare's own picture
  if ((uint(rfl.z + 0.5) & 4u) != 0u && (m0.y & 0x10000010u) != 0x10000000u)
  {
    float gc = 1.0 - saturate(abs(dot(d, n_flat)));
    float gf = 0.04 + 0.96 * gc * gc * gc * gc * gc;
    F = max(F, PfEnc(float3(gf, gf, gf)) * (1.0 - saturate(t0 * abs(stc.y) + stc.z))); // (F multiplies screen values: 4 % of the light = 0.23 of them)
  }
  if (int(rimc.x + 0.5) == 7)
  {
    return float4(F, 1.0); // (testing) the reflected share
  }
  float3 L0 = float3(0.0, 0.0, 0.0);
  if (max(F.r, max(F.g, F.b)) < 0.002)
  {
    return float4(L0, max(op, 0.001));
  }
  float3 n_mirror = flat_mirror != 0u ? n_flat : N;
  float3 o = d * t0 + n_mirror * (0.002 * t0 + 1.0);
  d = reflect(d, n_mirror);
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 50021u);
  // (Mon 7 Dec, TRACK B, night: pdz_pt_glass_one_sample_Mon07Dec, rfl.z bit 1) what the pane mirrors is lit once a pixel,
  // as RTX Remix lights what its glass shows (primary surface replacement: one sample, the denoiser's work after it).
  // Before: up to four lighting samples by the pane's strength, every pixel of a pane, with nothing to average them over
  // but Ray Reconstruction, which averages one sample as well.
  int gpaths = (uint(rfl.z + 0.5) & 1u) != 0u ? 1 : clamp(int(ceil(8.0 * max(F.r, max(F.g, F.b)))), 1, 4);
  // (pdz_pt_glass_lobe_choice_Mon07Dec, rfl.z bit 2) Remix's lobe choice for glass (translucent surface material: the
  // reflection's chance is its reflectance, at least 0.3, against what passes through, at least 0.25; MIT, see the NEE
  // cache's notice). What passes through needs no ray here (Rare's own picture behind the pane), so a pixel not chosen
  // sends none; a chosen one counts 1 / chance, as light.
  float glass_p = 1.0;
  if ((uint(rfl.z + 0.5) & 2u) != 0u && (wed.z & 4u) == 0u) // (Wed 16 Dec, B7: pdz_pt_glass_every_pixel_Wed16Dec)
  {
    float fr = saturate(PfLum(PfDec(saturate(F))));
    float ws = fr <= 0.01 ? 0.0 : max(fr, 0.3), wt = 1.0 - fr <= 0.01 ? 0.0 : max(1.0 - fr, 0.25);
    glass_p = ws > 0.0 ? ws / (ws + wt) : 0.0;
    if (glass_p <= PtRand(seed))
    {
      return float4(L0, max(op, 0.001));
    }
  }
  RayDesc ray;
  ray.Origin = o;
  ray.Direction = d;
  ray.TMin = 0.0;
  ray.TMax = 1e5;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  float3 L;
  float ft6 = 20000.0;
  bool met6 = false;
  [branch] if (PfDepth() > 0)
  {
    // (Sat 5 Dec, part 6) the whole material of what the ray meets (PfRayLight)
    pt_bump = (fri.w & 16u) != 0u ? -1.0 : 0.0; // (Sat 19 Dec night, pdz_pt_mirror_round_Sat19Dec) with Rare's bump map (-1: its direction, as pdz_pt_full_refl_bumps_Sat05Dec)
    L = PfEnc(PfRayLight(o, d, seed, 2.0 * size.z, gpaths, gi, PfDepth(), 512u, 4.0, ft6));
    pt_bump = 0.0;
    met6 = ft6 < 19999.0;
    if (met6)
    {
      L = PfFogWay(L, saturate((t0 + ft6) * abs(stc.y) + stc.z), saturate(t0 * abs(stc.y) + stc.z));
    }
  }
  else
  {
  pt_body_near = PfBodyNear(ray.Origin); // (Sun 6 Dec) a reflection leaving a surface near the eye: not her own body
  q.TraceRayInline(tlas, 0, 0xFD, ray);
  PT_PROCEED(q);
  pt_body_near = false;
  met6 = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  ft6 = met6 ? q.CommittedRayT() : 20000.0;
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    L = PfEnc(PfSky(d, false)); // the sky
  }
  else
  {
    PtHit h = PtSurface(o, d, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                        q.CommittedTriangleBarycentrics(), 2.0 * size.z);
    float3 ho = h.Po + h.N * PfLiftHit(h.P.z);
    // (as many paths as the pane's share of reflection makes visible: weak glass shows a quarter of the noise)
    float3 E = PfHitLight(h, ho, seed, gpaths);
    L = PfDec(h.albedo) * E;
    if (h.flags & 16u)
    {
      L += PfDec(h.emissive * sgi.w);
    }
    L = PfEnc(L);
    // Rare's fog over the way from the eye by the mirror
    L = PfFogWay(L, saturate((t0 + q.CommittedRayT()) * abs(stc.y) + stc.z), saturate(t0 * abs(stc.y) + stc.z));
  }
  }
  L = PfEffects(L, o, d, met6 ? ft6 : 1e5);
  float l = PfLum(L);
  if (!(l >= 0.0 && l < 1e9))
  {
    L = float3(0.0, 0.0, 0.0);
  }
  if ((uint(rfl.w + 0.5) & 4u) != 0u)
  {
    // (pdz_pt_firefly_remix_Mon07Dec, part 4) Remix's limit for what a pane shows (its secondary specular signal): brightness
    // at most 1000, as light (there was none here)
    float3 gd = PfDec(max(L, 0.0));
    float gl = PfLum(gd);
    L = gl > 1000.0 ? PfEnc(gd * (1000.0 / gl)) : L;
  }
  if (glass_p < 1.0)
  {
    return float4(PfEnc(PfDec(max(L * F, 0.0)) / glass_p), max(op, 0.001)); // (weighed up as light)
  }
  return float4(L * F, max(op, 0.001));
}
// (Tue 8 Dec, TRACK B: pdz_pt_reference_refl_Tue08Dec + 8) the reference: cg.x >= 2 = this is the cg.x-th sample of a still
// camera, t_b the mean of the ones before: added up as light (the colour is kept screen-coded), a non-finite one left out
float4 main(float4 pos : SV_Position) : SV_Target
{
  float4 now = PfGlassMain(pos);
  if (cg.x >= 1.5)
  {
    float4 h = t_b.Load(int3(pos.xy, 0));
    if (any(isnan(now)) || any(isinf(now)))
    {
      return h;
    }
    float w = 1.0 / cg.x;
    return float4(PfEnc(lerp(PfDec(h.rgb), PfDec(now.rgb), w)), lerp(h.a, now.a, w));
  }
  return now;
}
)HLSL";

// (Thu 3 Dec, day) The reflections over frames. t_a this frame's reflection (a = the ray's length, 0 = none), t_b the
// last history (a = frames), t_c the last frame's diffuse trace (a = its view z: what was at a pixel last frame).
// prm.x 1 = a valid last frame, prm.y the most frames (rough gloss); cg.y / cg.z Rare's exponents: rough / mirror.
// The static world is assumed for the motion (w2v / pw2v: this frame's and the last frame's camera); what moved is
// caught by the depth test and the clamp.
const char kPrTemporal[] = R"HLSL(
float3 PrToWorld(float3 v)
{
  float3 d = v - float3(w2v[0].w, w2v[1].w, w2v[2].w);
  return w2v[0].xyz * d.x + w2v[1].xyz * d.y + w2v[2].xyz * d.z;
}
float3 PrToLast(float3 w)
{
  return float3(dot(pw2v[0].xyz, w) + pw2v[0].w, dot(pw2v[1].xyz, w) + pw2v[1].w, dot(pw2v[2].xyz, w) + pw2v[2].w);
}
float4 main(float4 pos : SV_Position) : SV_Target
{
  int2 p = int2(pos.xy);
  float4 now = t_a.Load(int3(p, 0));
  float2 uv = SceneUv(pos);
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || P.z > PF_NEAR)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  // this frame's neighbourhood (pixels that have a reflection): mean and spread, and the mean without the centre
  float3 m1 = float3(0.0, 0.0, 0.0), m2 = float3(0.0, 0.0, 0.0);
  float mw = 0.0, lo = 0.0, low = 0.0;
  [unroll] for (int yy = -2; yy <= 2; ++yy)
  {
    [unroll] for (int xx = -2; xx <= 2; ++xx)
    {
      int2 q = clamp(p + int2(xx, yy), int2(0, 0), int2(size.xy) - 1);
      float4 c = t_a.Load(int3(q, 0));
      if (c.a <= 0.0)
      {
        continue;
      }
      m1 += c.rgb;
      m2 += c.rgb * c.rgb;
      mw += 1.0;
      if (xx != 0 || yy != 0)
      {
        lo += PfLum(c.rgb);
        low += 1.0;
      }
    }
  }
  if (now.a <= 0.0 && mw < 0.5)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  m1 /= max(mw, 1.0);
  float3 sd = sqrt(max(m2 / max(mw, 1.0) - m1 * m1, 0.0));
  // a spark: one pixel far brighter than everything round it
  float ln = PfLum(now.rgb);
  float lim = 4.0 * lo / max(low, 1.0) + 0.04;
  bool plain = PfRefPlain(); // (Tue 8 Dec, TRACK B) the reference: every frame's sample as it is
  bool bad = plain && (any(isnan(now.rgb)) || any(isinf(now.rgb))); // (a non-finite sample is left out, not added)
  if (low > 3.5 && ln > lim && !plain)
  {
    now.rgb *= lim / ln;
  }
  float expo = round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0);
  float gloss = smoothstep(cg.y, cg.z, expo);
  float n = 0.0;
  float3 hist = float3(0.0, 0.0, 0.0);
  if (prm.x > 0.5)
  {
    // where the surface was last frame, and where the reflected image was (the point behind the surface at the
    // reflected ray's length, seen through last frame's camera)
    float3 W = PrToWorld(P);
    float3 Ps = PrToLast(W);
    float2 us = ToUv(Ps);
    bool oks = Ps.z < -1.0 && all(us > 0.0) && all(us < 1.0);
    if (oks)
    {
      float zp = t_c.SampleLevel(s_pt, us * scn.xy, 0.0).a;
      oks = zp < PF_NEAR && abs(zp - Ps.z) < 0.03 * abs(Ps.z) + 4.0;
    }
    bool okv = false;
    float2 uvv = us;
    if (now.a > 0.0 && now.a < 15000.0)
    {
      float3 Pv = PrToLast(PrToWorld(P + normalize(P) * now.a));
      uvv = ToUv(Pv);
      okv = Pv.z < -1.0 && all(uvv > 0.0) && all(uvv < 1.0);
      if (okv)
      {
        // (the reflector seen through that pixel last frame should be this surface, or near it)
        float zp = t_c.SampleLevel(s_pt, uvv * scn.xy, 0.0).a;
        okv = zp < PF_NEAR && abs(zp - Ps.z) < 0.15 * abs(Ps.z) + 20.0;
      }
    }
    float4 hs = oks ? t_b.SampleLevel(s_lin, us * scn.xy, 0.0) : float4(0.0, 0.0, 0.0, 0.0);
    float4 hv = okv ? t_b.SampleLevel(s_lin, uvv * scn.xy, 0.0) : float4(0.0, 0.0, 0.0, 0.0);
    oks = oks && hs.a > 0.5;
    okv = okv && hv.a > 0.5;
    // the better of the two: the one nearer this frame's local mean (a mirror's image moves with the virtual point,
    // a rough reflection sticks to its surface)
    float ds = oks ? PfLum(abs(hs.rgb - m1)) : 1e9, dv = okv ? PfLum(abs(hv.rgb - m1)) : 1e9;
    float4 h = dv < ds ? hv : hs;
    if (oks || okv)
    {
      // held to this frame's local range: wider on rough gloss (its single samples are noisy), tight on a mirror
      float k = lerp(3.0, 1.25, gloss);
      float3 lo3 = m1 - k * sd - 0.01, hi3 = m1 + k * sd + 0.01;
      hist = mw > 2.5 && !plain ? clamp(h.rgb, lo3, hi3) : h.rgb;
      n = h.a;
    }
  }
  float most = plain ? max(prm.y, 2.0) : lerp(max(prm.y, 2.0), 6.0, gloss);
  if (plain)
  {
    // (the reference) the pixel's own samples only: no neighbours' mean where a frame's ray gave nothing (that frame adds
    // black, as it was), and a non-finite sample does not count
    if (bad)
    {
      return float4(n > 0.0 ? hist : float3(0.0, 0.0, 0.0), n);
    }
    n = min(n + 1.0, most);
    float3 own = now.a != 0.0 ? now.rgb : float3(0.0, 0.0, 0.0);
    return float4(PfRefLight() ? PfEnc(lerp(PfDec(hist), PfDec(own), 1.0 / n)) : lerp(hist, own, 1.0 / n), n);
  }
  n = min(n + 1.0, most);
  float3 cur = now.a > 0.0 ? now.rgb : m1; // (a pixel whose own ray gave nothing this frame: its neighbours' mean)
  return float4(PfRefLight() ? PfEnc(lerp(PfDec(hist), PfDec(cur), 1.0 / n)) : lerp(hist, cur, 1.0 / n), n);
}
)HLSL";

// (Thu 3 Dec, day) The proof probe: eight points of the picture (their scene uv in sun / sunc / up / hhi, two a
// register; x < 0 = none), a column each. Row 0: the position rebuilt from the depth (view space), a = the raw traced
// light there; row 1: the normal, a = the filtered light; row 2: where the exact mirror ray from there lands (view
// space), a = its length (-1 = the sky); row 3: the filtered light, a = the frame number.
// t_a the raw light, t_b the filtered light.
const char kPfProbe[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  int i = int(pos.x), row = int(pos.y);
  float4 a = i < 2 ? sun : i < 4 ? sunc : i < 6 ? up : hhi;
  float2 uv = (i & 1) ? a.zw : a.xy;
  if (row == 4)
  {
    // the point's geometry (a primary ray), Rare's gloss exponent, the G-buffer's flip flag
    if (uv.x < 0.0)
    {
      return float4(-1.0, 0.0, 0.0, 0.0);
    }
    float3 Pq = ViewPos(uv);
    float4 nt = t_nrm.SampleLevel(s_pt, uv, 0.0);
    float gi = -1.0;
    if (Pq.z > -1e6)
    {
      RayDesc pr;
      pr.Origin = float3(0.0, 0.0, 0.0);
      pr.Direction = normalize(Pq);
      pr.TMin = 1.0;
      pr.TMax = 1e6;
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> pq;
      pq.TraceRayInline(tlas, 0, 0xFD, pr);
      pq.Proceed();
      if (pq.CommittedStatus() == COMMITTED_TRIANGLE_HIT && abs(pq.CommittedRayT() - length(Pq)) < PfEyeWin(length(Pq)))
      {
        gi = float(pq.CommittedInstanceID() + pq.CommittedGeometryIndex());
      }
    }
    return float4(gi, round(nt.x * 255.0), nt.w, 0.0);
  }
  if (row == 3)
  {
    return float4(uv.x < 0.0 ? float3(0.0, 0.0, 0.0) : t_b.SampleLevel(s_pt, uv * scn.xy, 0.0).rgb, prm.z);
  }
  if (uv.x < 0.0)
  {
    return float4(0.0, 0.0, 0.0, -2.0);
  }
  float3 P = ViewPos(uv);
  float3 N = pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv);
  if (row == 0)
  {
    return float4(P, PfLum(t_a.SampleLevel(s_pt, uv * scn.xy, 0.0).rgb));
  }
  if (row == 1)
  {
    return float4(N, PfLum(t_b.SampleLevel(s_pt, uv * scn.xy, 0.0).rgb));
  }
  if (P.z < -1e6)
  {
    return float4(0.0, 0.0, 0.0, -2.0);
  }
  RayDesc ray;
  ray.Origin = P + N * (0.002 * abs(P.z) + 1.0);
  ray.Direction = reflect(normalize(P), N);
  ray.TMin = 0.0;
  ray.TMax = 1e5;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  pt_body_near = PfBodyNear(ray.Origin); // (Sun 6 Dec) a reflection leaving a surface near the eye: not her own body
  q.TraceRayInline(tlas, 0, 0xFD, ray);
  PT_PROCEED(q);
  pt_body_near = false;
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return float4(ray.Origin + ray.Direction * 1000.0, -1.0);
  }
  return float4(ray.Origin + ray.Direction * q.CommittedRayT(), q.CommittedRayT());
}
)HLSL";

// The reflection into Rare's scene buffer (its own scene values), before Rare's glow and tone map: added to Rare's
// surface (the trace already weighed it by the material's reflectance). t_a the scene, t_b the filtered reflection
// (the depth layout). cg.z: 1 = the final depth is in t_fin; rimc.x the view (3: the reflection alone); rimc.yz Rare's fog.
const char kPfComposite[] = R"HLSL(
// (Sat 5 Dec) A surface's own colour (less what it sends back as a mirror: sh), what it reflects and what glass in front of it
// reflects, summed as light. Summed as screen values, one noisy ray at a time, they averaged to far less than their true sum
// (a mirror on a lit wall: 40 % of the light missing before the denoiser saw it).
float3 PfSum(float3 c, float3 sh, float3 a, float3 b)
{
  return any(a + b + sh > 0.0) ? PfEnc(PfDec(c) * (1.0 - PfDec(sh)) + PfDec(a) + PfDec(b)) : c;
}
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float4 c4 = t_a.Load(int3(pos.xy, 0));
  int view = int(rimc.x + 0.5);
  float3 P = ViewPos(uv);
  bool none = any(uv > 1.0) || P.z < -1e6 || (P.z > PF_NEAR && stc.w <= 0.0) || (P.z > -70.0 && t_c.SampleLevel(s_pt, uv * scn.xy, 0.0).a <= 0.0); // (t_c: the traced light; the gun has none)
  if (!none && cg.z > 0.5)
  {
    float zf = FinZ(uv);
    none = abs(zf - P.z) > 0.01 * abs(P.z) + 2.0; // water, glass, particles in front: Rare's own
  }
  if (PF_TEST && (view == 25))
  {
    // (testing, Mon 7 Dec, TRACK B, the ghost gun) everything the traced scene holds between the eye and Rare's picture, the sky
    // included: a ray from the eye that takes every piece (no rule about whose ray it is; not Rare's water, glow cards or
    // shadow-only pieces). Where the nearest piece stands in front of what Rare drew: red = Jo's hidden body or the gun in its
    // hands (2048), green = the first-person gun and hands (1024), yellow = a pane of Rare's glass (512), blue = a piece of
    // this frame with none of these marks, cyan = a piece of the kept level scene. Black: nothing in front. Brightness: near = bright (full at the eye, half at 2 m)
    float3 d25 = normalize(float3(-UvToNdc(uv) * c0.xy, -1.0));
    float len25 = P.z < -1e6 ? 1e6 : length(P);
    RayDesc r25;
    r25.Origin = float3(0.0, 0.0, 0.0);
    r25.Direction = d25;
    r25.TMin = 0.0;
    r25.TMax = max(len25 - (0.02 * len25 + 5.0), 0.01);
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q25;
    q25.TraceRayInline(tlas, 0, 0xFF, r25);
    while (q25.Proceed())
    {
      if (q25.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q25.CandidateTriangleFrontFace()))
      {
        uint f25 = mats.Load((q25.CandidateInstanceID() + q25.CandidateGeometryIndex()) * 96 + 4);
        if (f25 != 0x40000000u && (f25 & 384u) == 0u)
        {
          q25.CommitNonOpaqueTriangleHit();
        }
      }
    }
    if (q25.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 0.0, c4.a);
    }
    uint g25 = q25.CommittedInstanceID() + q25.CommittedGeometryIndex();
    uint m25 = mats.Load(g25 * 96 + 4);
    float b25 = 0.25 + 0.75 / (1.0 + q25.CommittedRayT() / 200.0);
    float3 c25 = (m25 & 2048u) != 0u ? float3(1.0, 0.0, 0.0) : (m25 & 1024u) != 0u ? float3(0.0, 1.0, 0.0) : (m25 & 512u) != 0u ? float3(1.0, 1.0, 0.0) : g25 >= uint(stc.x + 0.5) ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 1.0);
    return float4(c25 * b25, c4.a);
  }
  if (PF_TEST && (view == 26))
  {
    // (Sun 13 Dec overnight, testing, Fix 3) the glass pass's eye ray (this frame's pieces, panes only) without its hidden-body rule:
    // yellow = a pane, magenta = a pane marked as Jo's hidden body (2048, passed by), green = first-person (1024), the rest of the
    // marks in blue. Brightness: near = bright
    float3 d26 = normalize(float3(-UvToNdc(uv) * c0.xy, -1.0));
    RayDesc r26;
    r26.Origin = float3(0.0, 0.0, 0.0);
    r26.Direction = d26;
    r26.TMin = 0.0;
    r26.TMax = 1e6;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE> q26;
    q26.TraceRayInline(tlas, 0, 0x04, r26);
    while (q26.Proceed())
    {
      if (q26.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q26.CandidateTriangleFrontFace()) && (mats.Load((q26.CandidateInstanceID() + q26.CandidateGeometryIndex()) * 96 + 4) & 512u) != 0u)
      {
        q26.CommitNonOpaqueTriangleHit();
      }
    }
    if (q26.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 0.0, c4.a);
    }
    uint m26 = mats.Load((q26.CommittedInstanceID() + q26.CommittedGeometryIndex()) * 96 + 4);
    float b26 = 0.25 + 0.75 / (1.0 + q26.CommittedRayT() / 200.0);
    float3 c26 = (m26 & 2048u) != 0u ? float3(1.0, 0.0, 1.0) : (m26 & 1024u) != 0u ? float3(0.0, 1.0, 0.0) : (m26 & ~513u) != 0u ? float3(0.0, 0.0, 1.0) : float3(1.0, 1.0, 0.0);
    return float4(c26 * b26, c4.a);
  }
  if (PF_TEST && (view == 8))
  {
    // (testing) the traced scene's sky over Rare's, in stripes: the picture must go on from one into the other
    float2 nd = UvToNdc(uv);
    return P.z < -1e6 && frac(uv.x * 6.0) < 0.5 ? float4(PfEnc(PfSky(normalize(float3(-nd * c0.xy, -1.0)), false)), c4.a) : c4;
  }
  if (PF_TEST && (view == 14))
  {
    return c4; // (testing) the meter's idea of Rare's light, on Rare's materials
  }
  if (PF_TEST && (view == 30))
  {
    // (Wed 9 Dec, TRACK B, testing) the traced glass layer alone (the RCP-90's floating magazine glass: pdz_pt_gun_glass_Wed09Dec)
    float4 g30 = cg.y > 0.5 && !any(uv > 1.0) && !(P.z > -70.0 && t_c.SampleLevel(s_pt, uv * scn.xy, 0.0).a <= 0.0) ? t_d.SampleLevel(s_lin, (uv + jit.xy) * scn.xy, 0.0)
                                                                                                                   : float4(0.0, 0.0, 0.0, 0.0);
    return float4(g30.rgb, c4.a);
  }
  if (PF_TEST && (view >= 9))
  {
    return none ? float4(0.0, 0.0, 0.0, c4.a) : float4(t_c.SampleLevel(s_lin, (uv + jit.xy) * scn.xy, 0.0).rgb, c4.a); // (testing) gaps
  }
  // (part 4) Rare's glass in front of this pixel: what it reflects, and how much of what lies behind it still shows
  float4 gl = cg.y > 0.5 && !any(uv > 1.0) && !(P.z > -70.0 && t_c.SampleLevel(s_pt, uv * scn.xy, 0.0).a <= 0.0) ? t_d.SampleLevel(s_lin, (uv + jit.xy) * scn.xy, 0.0)
                                                                                                                  : float4(0.0, 0.0, 0.0, 0.0);
  if (none)
  {
    return view == 3 || view == 7 ? float4(gl.rgb, c4.a) : float4(PfSum(c4.rgb, 0.0, gl.rgb, 0.0), c4.a);
  }
  float3 r = max(t_b.SampleLevel(s_lin, (uv + jit.xy) * scn.xy, 0.0).rgb, 0.0);
  // Rare's fog covers the surface (its material program: saturate(view distance * c[30].x + c[30].y)): the
  // reflection fades with it (a far tower fogged to the sky's colour must not show a reflection)
  float fogf = saturate(abs(P.z) * abs(rimc.y) + rimc.z);
  r *= 1.0 - fogf;
  r *= 1.0 - saturate(gl.a);
  if (cg.w > 0.5 && view == 0)
  {
    // (part 5) one surface: the light it sends back as a mirror is missing from its own colour (before: the reflection
    // was a layer on top of the fully lit surface). Not where the fog covers it.
    float3 sh = t_e.SampleLevel(s_lin, (uv + jit.xy) * scn.xy, 0.0).rgb * (1.0 - fogf) * (1.0 - saturate(gl.a));
    // (Sun 13 Dec, pdz_pt_share_cap_Sun13Dec: cg.w + 4) the reflection takes off the surface's colour at most the light it brings
    // back (Rare adds its highlight and painted reflection and takes nothing away): a seam at a grazing angle that mirrors little
    // keeps its paint instead of turning to black ink
    bool cap = cg.w > 3.5;
    float cgw = cap ? cg.w - 4.0 : cg.w;
    if (cap)
    {
      float3 shc = cgw > 1.5 ? saturate(t_e.SampleLevel(s_lin, (uv + jit.xy) * scn.xy, 0.0).rgb * (1.0 - saturate(gl.a))) : saturate(sh);
      float3 base_c = cgw > 1.5 ? max(c4.rgb - fogf * fogc.rgb, 0.0) : c4.rgb;
      float3 take = min(PfDec(shc) * PfDec(base_c), PfDec(r));
      return float4(any(r + gl.rgb + shc > 0.0) ? PfEnc(max(PfDec(c4.rgb) - take, 0.0) + PfDec(r) + PfDec(gl.rgb)) : c4.rgb, c4.a);
    }
    if (cg.w > 1.5)
    {
      // (Sat 12 Dec night, pdz_pt_fog_share_Sat12Dec; the tester's mark 196) the share comes out of the SURFACE's part of Rare's colour
      // only, never out of Rare's fog over it: Rare's colour is (1 - f) x the surface + f x its fog colour, and the mirror's
      // share was taken from both, so where it is large (seams and ribs at a grazing angle) the teal fog was cut away with it
      // and they read as black ink through the fog. With no fog (f = 0) this is the same sum as before.
      float3 shs = saturate(t_e.SampleLevel(s_lin, (uv + jit.xy) * scn.xy, 0.0).rgb * (1.0 - saturate(gl.a)));
      float3 surf = max(c4.rgb - fogf * fogc.rgb, 0.0);
      return float4(any(r + gl.rgb + shs > 0.0) ? PfEnc(max(PfDec(c4.rgb) - PfDec(shs) * PfDec(surf), 0.0) + PfDec(r) + PfDec(gl.rgb)) : c4.rgb, c4.a);
    }
    return float4(PfSum(c4.rgb, saturate(sh), r, gl.rgb), c4.a);
  }
  if (view == 3 || view == 7)
  {
    r += gl.rgb;
    return float4(view == 7 ? saturate(r) : r, c4.a);
  }
  return float4(PfSum(c4.rgb, 0.0, r, gl.rgb), c4.a);
}
)HLSL";

// (Fri 4 Dec) The exposure meter: one number for the whole picture, so the traced light sits at the level Rare lit the
// same view at. At 640 points of the picture (moved every frame): Rare's own diffuse light there, worked out from
// Rare's data as its programs do (its sky / ground ambient, its sun with its shadow map and painted mask, every local
// light unshadowed, its fill lights too), against the traced light at the same point. The ratio of the two sums, eased
// over frames, is the exposure. It changes nothing but the level: where light falls, its colour and its shadows are
// the traced ones. t_a the last meter (x), t_b the filtered traced light, t_c Rare's G-buffer RT0 (cg.w > 0.5).
// prm.x 1 = a last meter, prm.y the easing a frame. Out: x the exposure, y this frame's ratio, z the points, a 1.
// (Fri 4 Dec, part 4) Rare's own diffuse light at a point of the picture, worked out from Rare's data as its programs do.
const char kPfRare[] = R"HLSL(
// (Tue 15 Dec, item 8: pdz_pt_exposure_rare_lamps_Tue15Dec) the part of PfRare's light that comes from a light SOURCE of Rare's:
// its sun where its shadow map and its painted mask let it through, and its lamps proper (PfLight's lp.w, Rare's own flags: a
// light with a highlight, a cone or a picture). Not in it: the ambient, the sun program's shadow-side colour, the fill lights
// (diffuse only, placed to stand in for bounced light). Written by every PfRare call; only the exposure meter reads it.
static float3 pf_rare_real = float3(0.0, 0.0, 0.0);
float3 PfRare(float2 uv, float3 P, float3 N)
{
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  pf_fill = true;
  // Rare's sun / ambient program, term by term: the ambient times its painted mask (RT0.y); the sun times 0.7 x
  // the mask, lit side: its shadow map (RT0.x) between the sun's colour and the shadow-side colour x the mask;
  // the side turned away: the shadow-side colour by how far it is turned
  float3 g0 = cg.w > 0.5 ? t_c.SampleLevel(s_pt, uv, 0.0).xyz : float3(1.0, 1.0, 0.0);
  float3 R = lerp(hlo.rgb, hhi.rgb, dot(N, up.xyz) * 0.5 + 0.5) * g0.y;
  float sl = dot(N, sun.xyz);
  float3 sp = g0.x * sunc.rgb * PfSunPattern(P); // (the sun itself, through Rare's shadow map; the same value as before)
  R += 0.7 * g0.y * (saturate(sl) * (sp + (1.0 - g0.x) * g0.y * lit.rgb) + saturate(-sl) * lit.rgb);
  pf_rare_real = 0.7 * g0.y * saturate(sl) * sp;
  float3 cf = (P - org) * inv;
  if (all(cf >= 0.0) && cf.x < float(dx) && cf.y < float(dy) && cf.z < float(dz))
  {
    uint3 ci = uint3(cf);
    uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
    [loop] for (uint k = 0; k < fc.y; ++k)
    {
      uint i = lidx.Load((fc.x + k) * 4);
      if (asfloat(lts.Load(i * 128 + 112)) > 0.5 && asfloat(lts.Load(i * 128 + 120)) > 2.5)
      {
        continue; // (a flash light: in the traced light and in Rare's alike; left out of both would be the same)
      }
      if (asfloat(lts.Load(i * 128 + 124)) < 0.5 && asfloat(lts.Load(i * 128 + 44)) != 77.0) // (Fri 11 Dec: not a burst light, see PfLight)
      {
        continue; // (part 5) a light Rare does not draw in this view: no part of Rare's own light there
      }
      float w;
      float4 lp;
      float3 li = PfLight(i, P, N, w, lp);
      R += li;
      pf_rare_real += lp.w > 0.5 ? li : float3(0.0, 0.0, 0.0); // (item 8: a lamp proper, not a fill light)
    }
  }
  return R;
}
// (Tue 15 Dec day, item 2: pdz_pt_highlight_shadow_Tue15Dec, tue.x bit 2; tue.y the least highlight amount worth a ray)
// THE SHARE OF RARE'S HIGHLIGHT AT THIS PIXEL THAT IS MADE BY LIGHT WHICH REALLY ARRIVES. Rare's light programs add a highlight
// AMOUNT per light into the light buffer's alpha with no shadow at all (its sun's shadow map shades only the sun's colour), and
// the material programs show (the light buffer's colour) x (that amount) x their strength: so a lamp or the moon behind a wall
// still draws a shine on a floor, one that moves with the camera (the Outpost's tiled floor, marks 376-379; in Rare's picture
// too). Here each light's amount is worked out as Rare's own programs do,
//   sun:  n (N.H)^n / ((S.H) max(N.V, N.S))                 where N.S > 0
//   lamp: fade x cone x (N.L) x n (N.H)^n / ((L.H) max(N.V, N.L))
// (n = Rare's exponent in its G-buffer, N its own per-pixel normal: the same grain as Rare's amount), and the sun and the two
// lamps that give the most are asked with the trace's own shadow rays (the lamp's fixture rules, the sun's size, Rare's painted
// sun mask). Out: sum(amount x seen) / sum(amount), 0..1: Rare's light programs multiply their amount by it (the 0x80 clones).
// A ratio, so the amount's fine detail stays Rare's; nothing is added anywhere, a highlight can only go where no light comes.
// A light whose amount is under tue.y is not asked (it keeps its highlight); a sun with no colour gives no traced light and
// keeps its amount (not known to be blocked)
float PfHighlightSeen(float2 uv, float3 P, float4 pos)
{
  float n = round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0);
  if (n < 1.0)
  {
    return 1.0; // (Rare's amount is times n: no highlight at exponent 0)
  }
  // (Wed 16 Dec) the gun and the hands keep Rare's: a ray from them meets Jo's own hidden body, not a wall (her glove's shine at
  // the Datacore, mark 343, was gone)
  [branch] if (P.z > -75.0)
  {
    if (PfGunPixelOwn(uv, pos)) // (Wed 23 Dec, FIXES item 1: the near answer, once a frame; uv is this pixel's own)
    {
      return 1.0;
    }
  }
  float3 N = NormalAt(uv);
  float3 V = -P / max(length(P), 1e-3);
  float nv = saturate(dot(N, V));
  float least = max(tue.y, 1e-3);
  float hs = 0.0;
  float ns = saturate(dot(N, sun.xyz));
  if (ns > 0.0)
  {
    float3 Hs = normalize(sun.xyz + V);
    hs = 0.125 * n * pow(saturate(dot(N, Hs)), n) / (max(saturate(dot(sun.xyz, Hs)), 1e-3) * max(max(nv, ns), 1e-3)); // (x 0.125: Rare's sun program)
  }
  float h0 = 0.0, h1 = 0.0, hsum = 0.0;
  uint i0 = 0xFFFFFFFFu, i1 = 0xFFFFFFFFu;
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (all(cf >= 0.0) && cf.x < float(dx) && cf.y < float(dy) && cf.z < float(dz))
  {
    uint3 ci = uint3(cf);
    uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
    [loop] for (uint k = 0; k < fc.y; ++k)
    {
      uint i = lidx.Load((fc.x + k) * 4);
      if (asfloat(lts.Load(i * 128 + 124)) < 0.5 || (asfloat(lts.Load(i * 128 + 112)) > 0.5 && asfloat(lts.Load(i * 128 + 120)) > 2.5))
      {
        continue; // (not drawn by Rare in this view, or a flash light of ours: no amount of Rare's)
      }
      float4 lp = asfloat(lts.Load4(i * 128));
      // (a fill light is diffuse only: Rare gives it no highlight. A light with a table strength keeps its reach in lp.w)
      if (lp.w < 0.5 && !(asfloat(lts.Load(i * 128 + 60)) > 0.0))
      {
        continue;
      }
      float3 L = lp.xyz - P;
      float d = length(L);
      L /= max(d, 1e-3);
      float nl = saturate(dot(N, L));
      float4 lf = asfloat(lts.Load4(i * 128 + 32));
      float att = saturate(d * lf.x + lf.y); // (Rare's own fade: the amount is Rare's, whatever the lights table says of its light)
      if (nl <= 0.0 || att <= 0.0)
      {
        continue;
      }
      float lw = asfloat(lts.Load(i * 128 + 28));
      float cone = lw > 0.5 ? saturate(saturate(dot(L, asfloat(lts.Load3(i * 128 + 48)))) * lf.z + lf.w) : 1.0;
      float3 H = normalize(L + V);
      float h = att * cone * nl * n * pow(saturate(dot(N, H)), n) / (max(saturate(dot(L, H)), 1e-3) * max(max(nv, nl), 1e-3));
      hsum += h;
      if (h > h0)
      {
        h1 = h0;
        i1 = i0;
        h0 = h;
        i0 = i;
      }
      else if (h > h1)
      {
        h1 = h;
        i1 = i;
      }
    }
  }
  float tot = hs + hsum;
  int test = int(tue.z + 0.5); // (testing, pdz_pt_highlight_shadow_test_Tue15Dec: 1 no highlight anywhere, 2 the sun's share off, 3 the lamps' share off, 4 the sun stopped by every piece)
  if (test == 1)
  {
    return 0.0;
  }
  if (tot < least)
  {
    return 1.0; // (no highlight worth a ray)
  }
  if (test == 2 || test == 3)
  {
    return saturate((test == 2 ? hsum : hs) / tot);
  }
  float3 Ng = pad[0].y > 0.5 ? NormalFixed(uv, P) : N;
  float3 Ps = PfStart(P, Ng);
  float3 o = Ps + Ng * PfLift(P.z);
  // (Sat 26 Dec, the River rocks: pdz_pt_highlight_on_traced_Sat26Dec, rnd.w 8) THESE RAYS STILL LEFT FROM THE DEPTH'S POINT. Every
  // other ray of the picture has left from the traced surface under its pixel since 18 Dec (PfSeen); these, added three days
  // before, were not moved. The depth's point is off along the eye's ray by a share of the distance that grows with the
  // camera's distance from the level's origin (PfRoundCm), another amount at every corner and every frame the camera moves: at
  // the River, 0.1 to 0.3 % in the run of things, several centimetres on rock ten metres away, against a step off the surface of
  // 0.75 cm there. Where it lay inside the rock the rock shadowed its own highlight: the shine of the ice and the snow went out
  // triangle by triangle for single frames ("textures fighting", only with path tracing, near and far). The same start as the
  // trace's own
  [branch] if ((uint(rnd.w + 0.5) & 8u) != 0u && P.z <= -75.0)
  {
    o = PfSeen(Ps, o);
  }
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 40503u);
  float seen = tot;
  if (hs >= least && PfLum(sunc.rgb) > 1e-5)
  {
    float a = 6.2831853 * PtRand(seed), r = sgi.z * sqrt(PtRand(seed));
    float3 sd = normalize(sun.xyz + PfOrtho(sun.xyz, float3(r * cos(a), r * sin(a), 0.0)));
    // The sun's highlight is seen exactly where the traced sun's own light is (PfSun's recipe: Rare's shadow casters, Rare's own
    // shadow map where a ray only got past pieces outside it, Rare's painted sun mask), so a sunlit surface never loses its sun
    // highlight and a surface the traced sun does not reach never keeps one. (Measured at the Outpost's moon wedge, mark 378,
    // run b3: this rule and "every piece stops it" (test 4) both take the wedge away, 143 -> 32 of 255)
    bool passed = false;
    float v = PfVisSunR(o, sd, test != 4 && PfHaveRt0(), passed);
    if (PfHaveRt0())
    {
      float4 g0 = PfRt0(uv);
      uint sbytes;
      lts.GetDimensions(sbytes);
      v = passed && asfloat(lts.Load(sbytes - 128u + 124u)) > 0.5 ? saturate(g0.x) : v; // (as PfSun: Rare's own shadow map there)
      v *= saturate(g0.y); // (Rare's painted sun mask: where its artists shut the sun out, no sun's highlight either)
    }
    seen -= hs * (1.0 - v);
  }
  [loop] for (int s = 0; s < 2; ++s)
  {
    uint i = s == 0 ? i0 : i1;
    float h = s == 0 ? h0 : h1;
    if (i == 0xFFFFFFFFu || h < least)
    {
      continue;
    }
    float2 u;
    u.x = PtRand(seed);
    u.y = PtRand(seed);
    float near_cm;
    float3 q = PfLampPoint(i, asfloat(lts.Load3(i * 128)), u, seed, near_cm);
    seen -= h * (1.0 - PfLampVisAt(i, o, q, near_cm));
  }
  return saturate(seen / tot);
}
)HLSL";

// Two steps: pad[0].z < 1.5 = the points, one a pixel of a 32 x 20 target (x Rare's light, y the traced light, w 1 = a lit
// surface); 2 = their sum, one pixel (t_b the points).
const char kPfMeter[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  if (pad[0].z > 1.5)
  {
    float4 last = prm.x > 0.5 ? t_a.Load(int3(0, 0, 0)) : float4(0.0, 0.0, 0.0, 0.0);
    last = last.a > 0.5 && last.x > 1e-3 ? last : float4(1.0, 1.0, 0.0, 1.0); // (a new texture is empty)
    float sr = 0.0, se = 0.0, n = 0.0;
    [loop] for (int i = 0; i < 640; ++i)
    {
      float4 c = t_b.Load(int3(i % 32, i / 32, 0));
      sr += c.x;
      se += c.y;
      n += c.w;
    }
    // too little of the picture is lit surface (the sky, a loading screen), or both are black: the last value stays
    float3 th = PfDec(float3(0.002, 0.1, 4.0));
    if (n < 24.0 || (sr < th.x * n && se < th.x * n))
    {
      return last;
    }
    // (Thu 10 Dec, the tester 12:57, pdz_pt_exposure_rare_eye_Thu10Dec: prm.y < 0) Rare's own eye: the exposure eases toward this frame's
    // Rare / traced light by Rare's exposure loop's own share (8156AB53: 1 - 0.95^(30 dt), -prm.y), every frame alike, so the
    // traced picture carries Rare's scene level into the game's loop and its tone map adapts exactly as in Rare's picture
    bool rare_eye = prm.y < 0.0;
    float ratio = clamp(PfEnc((sr / max(se, 1e-6)).xxx).x, rare_eye ? 0.125 : 0.25, rare_eye ? 8.0 : 4.0);
    // (part 5) the running mean of the whole level (in stops); a frame counts by how much light there is in it
    float x = exp2(lerp(log2(max(last.x, 1e-3)), log2(ratio), rare_eye ? saturate(-prm.y) : saturate(prm.y) * saturate((sr + se) / (th.y * n))));
    return float4(x, ratio, n, 1.0);
  }
  uint seed = PtHash(uint(prm.z) * 26699u + uint(pos.x) * 1973u + uint(pos.y) * 9277u + 17u);
  float2 uv = (floor(pos.xy) + float2(PtRand(seed), PtRand(seed))) / float2(32.0, 20.0);
  float3 P = ViewPos(uv);
  float4 e4 = t_b.SampleLevel(s_pt, uv * scn.xy, 0.0);
  if (P.z < -1e6 || P.z > -1.0 || e4.a <= 0.0 || (stc.w > 0.0 && !PfNearWorld(P)))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float3 N = pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv);
  float3 R = PfRare(uv, P, N);
  // (part 4) a camera meters what it sees: the light times the surface's own colour (found through a ray)
  float3 al = float3(1.0, 1.0, 1.0);
  if (pad[0].z > 0.5)
  {
    RayDesc pr;
    pr.Origin = float3(0.0, 0.0, 0.0);
    pr.Direction = normalize(P);
    pr.TMin = 1.0;
    pr.TMax = 1e6;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> pq;
    pq.TraceRayInline(tlas, PtSolidOnly(), 0xFD, pr);
    PT_PROCEED_SOLID(pq);
    if (pq.CommittedStatus() != COMMITTED_TRIANGLE_HIT || abs(pq.CommittedRayT() - length(P)) > PfEyeWin(length(P)))
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
    al = PtSurface(pr.Origin, pr.Direction, pq.CommittedRayT(), (pq.CommittedInstanceID() + pq.CommittedGeometryIndex()),
                   pq.CommittedPrimitiveIndex(), pq.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * PxUv().y).albedo;
  }
  float lim = PfDec(float3(4.0, 4.0, 4.0)).x;
  if (PfTueBit(1024u))
  {
    // (Tue 15 Dec, item 8: pdz_pt_exposure_rare_lamps_Tue15Dec, OFF until the tester has judged it) THE METER MATCHES ONLY WHERE RARE'S
    // REAL LAMPS AND SUN FALL. Before: the sums ran over every point alike, and Rare's side counts its flat ambient and its fill
    // lights (pf_fill), which stand in for bounced light; where the traced bounce is darker than that stand-in (a room's
    // shadows), Rare's sum was the larger, the factor rose above 1 for the WHOLE picture, and the pools of lamp light, which
    // were right already, went too bright (the Lab, marks 366-368). Now a point counts by the share of Rare's light there
    // that comes from a light source (0 in Rare's shadow and under fill light alone, towards 1 in a pool of lamp light or
    // in the sun); both sides are still the WHOLE light at the point (Rare's with its ambient, ours with its bounce), so
    // a lit surface comes out as bright as Rare's and nothing else is steered. No curve: one factor for the picture, as before.
    // The sum's fourth value is now the sum of the shares: a view with next to no lamp light in it (under 24 of 640)
    // keeps the last factor, as a view of the sky did before.
    float share = saturate(PfLum(pf_rare_real) / max(PfLum(R), 1e-6));
    return float4(min(PfLum(PfDec(R * al)), lim) * share, min(PfLum(e4.rgb * PfDec(al)), lim) * share, 0.0, share);
  }
  return float4(min(PfLum(PfDec(R * al)), lim), min(PfLum(e4.rgb * PfDec(al)), lim), 0.0, 1.0);
}
)HLSL";

// (Fri 4 Dec) The traced light times the exposure. t_a the filtered light, t_b the meter.
const char kPfExpose[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  float4 c = t_a.Load(int3(pos.xy, 0));
  if ((PF_TEST && int(rimc.x + 0.5) == 14))
  {
    // (testing) the meter's idea of Rare's own light, as a picture: to lay beside Rare's
    float2 uv = SceneUv(pos);
    float3 P = ViewPos(uv);
    return float4(P.z < -1.0 ? PfRare(uv, P, pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv)) : float3(0.0, 0.0, 0.0), c.a);
  }
  float x = t_b.Load(int3(0, 0, 0)).x;
  float3 e = PfEnc(c.rgb) * (x > 0.0 ? x : 1.0); // (no meter bound: the light as it is)
  if (prm.x > 2.5 && c.a > 0.0)
  {
    // (Tue 15 Dec day, item 2: pdz_pt_highlight_shadow_Tue15Dec) prm.x 3: the alpha carries 1 + the share of Rare's highlight
    // amount made by light that arrives (PfHighlightSeen; never exactly 1 + 0: the clones read "1 or less" as "no factor");
    // 4: times pdz_pt_rare_highlight's factor too
    float2 uv = SceneUv(pos);
    float3 P = ViewPos(uv);
    if (P.z < -1.0)
    {
      float k = 1.0;
      if (prm.x > 3.5)
      {
        float3 R = PfRare(uv, P, pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv));
        k = clamp(PfLum(R) / max(PfLum(e), 1e-3), 0.0, 16.0);
      }
      return float4(e, 1.0 + max(k * PfHighlightSeen(uv, P, pos), 1.0 / 1024.0));
    }
    return float4(e, c.a);
  }
  if (prm.x > 1.5 && c.a > 0.0)
  {
    // (Mon 7 Dec, track A chunk 4, pdz_pt_rare_highlight_Mon07Dec) Rare's material programs make their highlight as the light
    // buffer's colour x its highlight amount. The colour is now the traced light; the alpha carries 1 + (Rare's own light there /
    // the traced light), Rare's light worked out as the meter does (its sun with its shadow map in t_c, fill, lamps), and the
    // light passes scale the highlight amount by it: the highlight at Rare's strength, the traced light's colour
    float2 uv = SceneUv(pos);
    float3 P = ViewPos(uv);
    if (P.z < -1.0)
    {
      float3 R = PfRare(uv, P, pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv));
      float k = clamp(PfLum(R) / max(PfLum(e), 1e-3), 0.0, 16.0);
      return float4(e, 1.0 + k);
    }
  }
  return float4(e, c.a);
}
)HLSL";

// (part 5) What DLSS Ray Reconstruction wants to know about each pixel of the picture, in one pass. t_a this frame's traced
// reflection (a = the ray's length), t_b the traced light (a <= 0: the first-person gun and hands), t_fin the final depth.
// prm.x 1 = last frame's camera is known; sgi: last frame's depth constant; cg.y / cg.z Rare's exponents (shiny from / a
// true mirror); cg.w the first frame's gloss limit.
const char kPfGuide[] = R"HLSL(
ByteAddressBuffer pvtx : register(t13);
ByteAddressBuffer pmap : register(t14);
// (Tue 8 Dec, TRACK B, testing: pdz_pt_noise_models_Tue08Dec, rf2.x + 32768) the surface seen is a piece of the per-frame part of
// the traced scene (a character, a body, an object that moves) and not the first-person gun
static bool pf_moving = false;
struct GOut
{
  float4 nr : SV_Target0; // world normal, roughness
  float2 mv : SV_Target1; // pixels, towards last frame's place
  float dz : SV_Target2;  // Rare's depth (0 = far)
  float4 da : SV_Target3; // diffuse colour
  float4 sa : SV_Target4; // how much it reflects
  float hd : SV_Target5;  // the reflected ray's length
  float2 sm : SV_Target6; // the motion of what is reflected
  float rs : SV_Target7;  // how fast the picture should follow here (a lamp's light moves over this place), 0..1
};
// (Sat 5 Dec) How much the lamps' light on P has changed over the last few frames, against all the light there is: 0 (steady)
// to 1. The changed lamps as they were come after the last light; the last record of all says where (OldLights).
float GRestless(float2 uv, float3 P, float3 N)
{
  if (PfCostBit(1u))
  {
    return 0.0; // (testing)
  }
  uint bytes;
  lts.GetDimensions(bytes);
  uint o = bytes - 128u;
  uint first = uint(asfloat(lts.Load(o)) + 0.5), n = min(uint(asfloat(lts.Load(o + 4)) + 0.5), 64u);
  float diff = 0.0, most = 0.0, pat = 0.0, pat_most = 0.0;
  float3 at = float3(0.0, 0.0, 0.0), pat_at = float3(0.0, 0.0, 0.0);
  // (Wed 9 Dec night, pdz_pt_lamp_flicker_Tue08Dec: pad[0].z + 8) a lamp that stayed in place and only changed its light (Rare's
  // flicker): its light here, now, counts as a moving picture's (by its share)
  const bool flick = pad[0].z > 7.5;
  for (uint k = 0; k < n; ++k)
  {
    uint i = first + k;
    float w;
    float4 lp, lq;
    float3 was = PfDec(PfLight(i, P, N, w, lp)), is = float3(0.0, 0.0, 0.0);
    uint now = uint(asfloat(lts.Load(i * 128 + 124)) + 0.5);
    if (now > 0u)
    {
      float3 ise = PfLight(now - 1u, P, N, w, lq);
      float ckl = pf_ck;
      is = PfDec(ise);
      // (Tue 8 Dec, pdz_pt_rr_follow_patterns_Tue08Dec) a changed lamp that projects a picture (not a flash): its light here
      // before its picture (so a ripple's dark gaps count as well as its bright lines)
      float3 ckn = asfloat(lts.Load3((now - 1u) * 128 + 112));
      if (ckn.x > 0.5 && ckn.z < 2.5 && fmod(pad[0].z, 4.0) > 1.5) // (+ 2 alone: the lamps' own switch)
      {
        float env = PfLum(PfDec(ise / max(ckl, 1e-3)));
        pat += env;
        if (env > pat_most)
        {
          pat_most = env;
          pat_at = lq.xyz;
        }
      }
    }
    float d = abs(PfLum(is) - PfLum(was));
    if (flick && now > 0u && d > 0.0 && distance(lq.xyz, lp.xyz) < 1.0)
    {
      float env = PfLum(is);
      pat += env;
      if (env > pat_most)
      {
        pat_most = env;
        pat_at = lq.xyz;
      }
    }
    diff += d;
    if (d > most)
    {
      most = d;
      at = now > 0u ? lq.xyz : lp.xyz;
    }
  }
  // (Tue 8 Dec, pdz_pt_rr_follow_sun_pattern_Tue08Dec: pad[0].z + 4) Rare's patterned sun (Datacore's sea light): its light
  // here before its pattern, through the sun's own shadow ray, counts as a moving picture's
  const bool sun_pat = fmod(pad[0].z, 8.0) > 3.5; // (+ 8: the flicker's, below)
  if (sun_pat && asfloat(lts.Load(o + 112)) > 0.5 && dot(N, sun.xyz) > 0.0 && PfLum(sunc.rgb) > 1e-5)
  {
    float sv = PfVisSun(P + N * (0.002 * abs(P.z) + 1.0), sun.xyz);
    float env = sv * PfLum(PfDec(dot(N, sun.xyz) * 0.7 * sunc.rgb));
    pat += env;
    if (env > pat_most)
    {
      pat_most = env;
      pat_at = P + sun.xyz * 101.0; // (its shadow is in env already: the check below looks 1 cm)
    }
  }
  const bool any_pat = fmod(pad[0].z, 4.0) > 1.5 || sun_pat || flick;
  if (diff <= 1e-7 && !(any_pat && pat > 0.0)) // (Tue 8 Dec: a slowly moving picture changes little in 8 frames)
  {
    return 0.0;
  }
  // all the light here: the traced picture's own, over a few pixels
  float2 px = PxUv();
  float all = 0.0;
  for (int y = -1; y <= 1; ++y)
  {
    for (int x = -1; x <= 1; ++x)
    {
      all += PfLum(max(t_b.SampleLevel(s_pt, (uv + 2.0 * px * float2(x, y)) * scn.xy, 0.0).rgb, 0.0)) / 9.0;
    }
  }
  float rs = smoothstep(0.15, 0.6, diff / max(all, 1e-5)); // (a lantern's flicker is no reason)
  // (Tue 8 Dec, pdz_pt_rr_follow_patterns_Tue08Dec: pad[0].z + 2) Rare's moving pictures (water ripples / caustics) change
  // every frame; the history averages them flat. Follow by the share of the light here that comes from them.
  if (any_pat)
  {
    float rp = saturate(pat / max(all, 1e-5));
    if (rp > rs)
    {
      rs = rp;
      at = pat_at; // (the shadow check below: the brightest of those lamps)
    }
  }
  if (rs <= 0.0)
  {
    return 0.0;
  }
  // a lamp behind a wall changes nothing here (its own fixture is no wall)
  float3 L = at - P;
  float d = length(L);
  RayDesc sr;
  sr.Origin = P + N * (0.002 * abs(P.z) + 1.0);
  sr.Direction = L / max(d, 1e-3);
  sr.TMin = 0.0;
  sr.TMax = max(d - 100.0, 0.01);
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE> sq;
  sq.TraceRayInline(tlas, 0, 0xFD, sr);
  sq.Proceed();
  return sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : rs;
}
// (Sat 5 Dec) Is the surface seen at this pixel one Rare animates on its own, by its material (not by moving it)? Rare's water
// (its planar mirror surfaces, flag 128: their ripples scroll in the program) and a picture that slides (flag 16 with a
// sliding entry: screens, scrolling signs). With no motion and steady guides, Ray Reconstruction's history held still
// water still while the camera stood (it moved again with the camera): there, the picture must follow at once.
bool GAnimated(float3 V, float want)
{
  if (PfCostBit(2u))
  {
    return false; // (testing)
  }
  RayDesc ar;
  ar.Origin = float3(0.0, 0.0, 0.0);
  ar.Direction = V;
  ar.TMin = max(0.9 * want - 50.0, 1.0);
  ar.TMax = 1.1 * want + 50.0;
  if (PfEyeStart(want) > 1.0)
  {
    // (pdz_pt_eye_ray_short_Tue08Dec) only what can count: within 0.02 want + 5 cm of the surface seen
    ar.TMin = PfEyeStart(want);
    ar.TMax = want + PfEyeWin(want);
  }
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> aq;
  aq.TraceRayInline(tlas, 0, 0xFF, ar);
  bool anim = false;
  float best = 1e30;
  while (aq.Proceed())
  {
    if (aq.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(aq.CandidateTriangleFrontFace()))
    {
      uint gi = aq.CandidateInstanceID() + aq.CandidateGeometryIndex();
      uint f = mats.Load2(gi * 96).y;
      bool moving = (f & 128u) != 0u || ((f & 16u) != 0u && ((f >> 12) & 15u) != 0u);
      float t = aq.CandidateTriangleRayT();
      if (moving && abs(t - want) < 0.02 * want + 5.0 && t < best)
      {
        best = t;
        anim = true;
      }
    }
  }
  if (aq.CommittedStatus() == COMMITTED_TRIANGLE_HIT && aq.CommittedRayT() < best - 1.0)
  {
    // an opaque surface in front: its own material says
    uint f = mats.Load2((aq.CommittedInstanceID() + aq.CommittedGeometryIndex()) * 96).y;
    anim = (f & 16u) != 0u && ((f >> 12) & 15u) != 0u && abs(aq.CommittedRayT() - want) < 0.02 * want + 5.0;
  }
  return anim;
}
// (Mon 7 Dec, pdz_pt_rr_spec_Mon07Dec: sgi2.z 1) Ray Reconstruction's inputs as NVIDIA's DLSS-RR programming guide asks.
bool GSpec() { return (uint(sgi2.z + 0.5) & 1u) != 0u; }
// (Mon 7 Dec, part 2: pdz_pt_gun_mirror_guides_Mon07Dec, sgi2.z bit 4) the first-person gun's mirror guides
bool GGunMirror() { return (uint(sgi2.z + 0.5) & 4u) != 0u; }
// (Sat 12 Dec, the rocket wedge: pdz_pt_refl_side_Sat12Dec, sgi2.z bit 64 = value 2) the direction guide as Rare's light takes it (value 1 leaves the guides alone)
bool GNormalSide() { return (uint(sgi2.z + 0.5) & 64u) != 0u; }
// (Mon 7 Dec, TRACK B) two of RTX Remix's Ray Reconstruction extras (prepare_ray_reconstruction.comp.slang,
// preprocessInputsForRR; MIT, see the NEE cache's notice), each its own switch:
//  - pdz_pt_rr_rough_demod_Mon07Dec (sgi2.z bit 8): roughness demodulation: the specular albedo guide x 0.15 x
//    (1 / (roughness + 0.1))^1.5 (Remix's upscalerRoughnessDemodulationMultiplier and Offset): a smooth surface's
//    guide is raised, a rough one's lowered, "to enhance roughness details";
//  - pdz_pt_rr_combine_albedo_Mon07Dec (sgi2.z bit 16): where the picture shows two surfaces in one (a pane of glass and
//    what it mirrors, water and what it mirrors), the albedo guides are the first surface's + the mirrored surface's x
//    the mirror's tint, summed as Remix sums its primary and secondary surface (not shared out by how much each shows).
bool GDemod() { return (uint(sgi2.z + 0.5) & 8u) != 0u; }
bool GCombine() { return (uint(sgi2.z + 0.5) & 16u) != 0u; }
// (Tue 8 Dec, TRACK B: pdz_pt_motion_own_Tue08Dec, sgi2.z bit 32) a moving model's motion is its own triangle's place last
// frame wherever that is known, a piece of the static scene's is the still world's; Rare's motion picture only where
// neither is known (on a ragdoll lying still Rare's says "moving")
bool GOwnMotion() { return (uint(sgi2.z + 0.5) & 32u) != 0u; }
float GRoughFactor(float roughness)
{
  return GDemod() ? 0.15 * pow(1.0 / (roughness + 0.1), 1.5) : 1.0;
}
float GHitRough(PtHit h)
{
  return h.expo >= 0.0 ? pow(2.0 / (h.expo + 2.0), 0.25) : 1.0; // (a highlight of this exponent as a GGX surface; not known: rough)
}
// The guide's EnvBRDFApprox2 (as published in the DLSS-RR programming guide; Ray Tracing Gems, chapter 32): a GGX lobe's
// whole specular reflectance for this view, from the specular colour, alpha (= roughness squared) and N.V
float3 GEnvBrdf2(float3 SpecularColor, float alpha, float NoV)
{
  NoV = abs(NoV);
  float4 X;
  X.x = 1.0;
  X.y = NoV;
  X.z = NoV * NoV;
  X.w = NoV * X.z;
  float4 Y;
  Y.x = 1.0;
  Y.y = alpha;
  Y.z = alpha * alpha;
  Y.w = alpha * Y.z;
  float2x2 M1 = float2x2(0.99044, -1.28514, 1.29678, -0.755907);
  float3x3 M2 = float3x3(1.0, 2.92338, 59.4188, 20.3225, -27.0302, 222.592, 121.563, 626.13, 316.627);
  float2x2 M3 = float2x2(0.0365463, 3.32707, 9.0632, -9.04756);
  float3x3 M4 = float3x3(1.0, 3.59685, -1.36772, 9.04401, -16.3174, 9.22949, 5.56589, 19.7886, -20.2123);
  float bias = dot(mul(M1, X.xy), Y.xy) * rcp(dot(mul(M2, X.xyw), Y.xyw));
  float scale = dot(mul(M3, X.xy), Y.xy) * rcp(dot(mul(M4, X.xzw), Y.xyw));
  bias *= saturate(SpecularColor.g * 50.0); // (the guide's own fix for a specular colour of 0)
  return mad(SpecularColor, max(0.0, scale), max(0.0, bias));
}
float3 GToWorld(float3 v)
{
  return w2v[0].xyz * v.x + w2v[1].xyz * v.y + w2v[2].xyz * v.z;
}
// Rare's own motion of this pixel (its programs write this place minus last frame's, in clip space, twice, each in
// 0..1 = -0.25..0.25). False: not written here, or further than it can hold.
bool GRareMotion(float2 uv, out float2 mv)
{
  mv = float2(0.0, 0.0);
  if (rimc.z < 0.5)
  {
    return false;
  }
  float4 v = t_c.SampleLevel(s_pt, uv * scn.xy, 0.0);
  if (abs(v.x - v.z) > 2e-4 || any(abs(v.xy - 0.5) > 0.497)) // (their fourth channel is never written)
  {
    return false;
  }
  float2 d = (v.xy - 0.5) * 0.5;
  mv = float2(-d.x, d.y) * 0.5 * size.xy;
  if (any(vpt != vpl))
  {
    // (Sat 19 Dec night, item C) Rare's motion is in its view: the view itself stood elsewhere in the picture, in another size
    mv = (vpl.xy + ((uv - vpt.xy) / vpt.zw + float2(-d.x, d.y) * 0.5) * vpl.zw - uv) * size.xy;
  }
  return true;
}
float2 GLastUv(float3 p)
{
  float2 ndc = p.xy / (sgi.xy * p.z);
  return NdcToUvLast(ndc);
}
// (Sat 26 Dec, the River rocks: pdz_pt_motion_traced_Sat26Dec, rnd.w 4) WHERE A POINT OF THE STILL WORLD WAS IN LAST FRAME'S VIEW. It
// was carried into the level's space and back: p - t (t as large as the level's coordinates: 73 000 to 103 000 at the River), a
// turn, a turn back, + last frame's t. Float32 keeps 0.004 to 0.008 cm of a number that size, so the point came back up to a few
// hundredths of a cm off, a different amount at every pixel: a third of a pixel of false motion on snow one metre from the
// camera, standing still. One matrix does the same (rel: last frame's view out of this one's, made in double precision on the
// CPU): its numbers are the turn and the step between two frames, not the level's coordinates
bool GMotionTraced() { return (uint(rnd.w + 0.5) & 4u) != 0u; }
float3 GLastRel(float3 p)
{
  return float3(dot(rel[0].xyz, p) + rel[0].w, dot(rel[1].xyz, p) + rel[1].w, dot(rel[2].xyz, p) + rel[2].w);
}
float3 GLastView(float3 p)
{
  if (GMotionTraced())
  {
    return GLastRel(p);
  }
  float3 w = GToWorld(p - float3(w2v[0].w, w2v[1].w, w2v[2].w));
  return float3(dot(pw2v[0].xyz, w) + pw2v[0].w, dot(pw2v[1].xyz, w) + pw2v[1].w, dot(pw2v[2].xyz, w) + pw2v[2].w);
}
// how the reflected picture moves: it stands behind the surface, as far as the reflected thing is in front of it (a mirror's
// image); nearer behind a bulging surface (the mirror equation), nearer the surface itself the rougher it is
float2 GMirrorMotion(float2 uv, float3 P, float3 V, float3 shift, float2 surface, float hd, float rough)
{
  if (hd <= 0.0)
  {
    return surface;
  }
  float2 px = 8.0 * PxUv();
  float bend = 0.0;
  for (int k = 0; k < 2; ++k)
  {
    float2 o = k == 0 ? float2(px.x, 0.0) : float2(0.0, px.y);
    float3 pa = ViewPos(uv - o), pb = ViewPos(uv + o), dp = pb - pa;
    float far = 0.05 * abs(P.z) + 5.0;
    if (abs(pa.z - P.z) < far && abs(pb.z - P.z) < far)
    {
      bend = max(bend, dot(NormalAt(uv + o) - NormalAt(uv - o), dp) / max(dot(dp, dp), 1e-3));
    }
  }
  float image = min(hd, 20000.0);
  image /= 1.0 + 2.0 * max(bend, 0.0) * image;
  float a = rough * rough;
  image *= saturate((1.0 - a) * (sqrt(1.0 - a) + a));
  float3 last = GLastView(P + V * image) + shift;
  return last.z < -1.0 ? (GLastUv(last) - uv) * size.xy : surface;
}
// (Sat 5 Dec) a mirror the camera carries (the first-person gun): it stands still in the view while the world turns round it.
// The thing reflected stood at GLastView(its place) last frame; its image then is that place mirrored in the surface's plane
// (nearer behind a bulging or a rough surface, as GMirrorMotion). surface: the gun's own small motion in the view.
float2 GHeldMirrorMotion(float2 uv, float3 P, float3 V, float3 N, float2 surface, float hd, float rough)
{
  if (hd <= 0.0)
  {
    return surface;
  }
  float2 px = 8.0 * PxUv();
  float bend = 0.0;
  for (int k = 0; k < 2; ++k)
  {
    float2 o = k == 0 ? float2(px.x, 0.0) : float2(0.0, px.y);
    float3 pa = ViewPos(uv - o), pb = ViewPos(uv + o), dp = pb - pa;
    float far = 0.05 * abs(P.z) + 5.0;
    if (abs(pa.z - P.z) < far && abs(pb.z - P.z) < far)
    {
      bend = max(bend, dot(NormalAt(uv + o) - NormalAt(uv - o), dp) / max(dot(dp, dp), 1e-3));
    }
  }
  float way = min(hd, 20000.0);
  float image = way / (1.0 + 2.0 * max(bend, 0.0) * way);
  float a = rough * rough;
  image *= saturate((1.0 - a) * (sqrt(1.0 - a) + a));
  float3 was = GLastView(P + reflect(V, N) * way);
  float3 last = was - 2.0 * dot(was - P, N) * N;
  last = P + (last - P) * (image / way);
  last.xy /= max(stc.w, 1e-3); // (the gun's place is seen by the gun's own, wider camera; the screen place is the level camera's)
  return last.z < -1.0 ? (GLastUv(last) - uv) * size.xy + surface : surface;
}
// (Sun 6 Dec, GHOST) was the moving gun here a moment ago? A first-person piece (nearer than 75 cm) within 80 pixels that
// moved this frame (Rare's motion picture): Ray Reconstruction's history of this place may still hold the gun
bool GGunBand(float2 uv)
{
  float2 px = PxUv();
  [loop] for (int r = 0; r < 3; ++r)
  {
    float rad = r == 0 ? 16.0 : r == 1 ? 40.0 : 80.0;
    [loop] for (int a = 0; a < 8; ++a)
    {
      float ang = 0.785398 * float(a) + 0.4 * float(r);
      float2 q = uv + float2(cos(ang), sin(ang)) * rad * px;
      if (any(q < 0.0) || any(q > 1.0))
      {
        continue;
      }
      float rq = max(t_fin.SampleLevel(s_pt, q * scn.xy, 0.0), t_dep.SampleLevel(s_pt, q * scn.xy, 0.0));
      float zq = rq > 0.0 ? c0.w / (rq + c0.z) : -1e7;
      float2 mq;
      if (zq > -75.0 && GRareMotion(q, mq) && dot(mq, mq) > 1.0)
      {
        return true;
      }
    }
  }
  return false;
}
// (Wed 16 Dec, 3.1) is the glass of the gun in Jo's hands here (its pane's flag 0x4000000)? Its distance and its facing
bool GGunPane(float3 V, out float t, out float3 n)
{
  t = 0.0;
  n = -V;
  RayDesc r;
  r.Origin = float3(0.0, 0.0, 0.0);
  r.Direction = V;
  r.TMin = 0.5;
  r.TMax = 150.0;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0x04, r); // (the panes' own mask: the level is not asked)
  while (q.Proceed())
  {
    if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q.CandidateTriangleFrontFace()) && (mats.Load((q.CandidateInstanceID() + q.CandidateGeometryIndex()) * 96 + 4) & 0x4000200u) == 0x4000200u)
    {
      q.CommitNonOpaqueTriangleHit();
    }
  }
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return false;
  }
  t = q.CommittedRayT();
  float3 A, B, C;
  PfTriangleAt(q.CommittedInstanceID() + q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex(), A, B, C);
  float3 c = cross(B - A, C - A);
  float l = length(c);
  n = l > 1e-9 ? c / l : -V;
  return true;
}
GOut GMain(float4 pos)
{
  GOut o;
  float2 uv = SceneUv(pos);
  float raw_fin = t_fin.SampleLevel(s_pt, uv * scn.xy, 0.0), raw_dep = t_dep.SampleLevel(s_pt, uv * scn.xy, 0.0);
  // (Sun 13 Dec evening, THE RIOT SHIELD: pdz_pt_rr_seethrough_near_Sun13Dec, sgi2.z bit 128) a see-through first-person piece
  // (Rare's final depth nearer than 75 cm where its G-buffer holds the world or the sky: the shield's clear plate, drawn after
  // Rare's light pass) is not the surface Ray Reconstruction sees: the picture there is the world behind it, so its guides are
  // the world's (depth, direction, colour, motion), as the G-buffer has them
  if ((uint(sgi2.z + 0.5) & 128u) != 0u && raw_fin > raw_dep + 1e-6 && c0.w / (raw_fin + c0.z) > -75.0 &&
      (raw_dep <= 0.0 || c0.w / (raw_dep + c0.z) < -75.0))
  {
    raw_fin = raw_dep;
  }
  float raw = max(raw_fin, raw_dep);
  o.nr = float4(0.0, 0.0, 0.0, 0.0);
  o.mv = float2(0.0, 0.0);
  o.dz = raw;
  o.da = float4(0.5, 0.5, 0.5, 1.0);
  o.sa = float4(0.0, 0.0, 0.0, 1.0);
  o.hd = 65504.0;
  o.sm = float2(0.0, 0.0);
  o.rs = 0.0;
  float2 ndc = UvToNdc(uv);
  bool sky = raw <= 0.0 || OffView(uv);
  float z = sky ? -1e6 : c0.w / (raw + c0.z);
  float3 P = float3(ndc * c0.xy * z, z);
  float4 lt4 = t_b.SampleLevel(s_pt, uv * scn.xy, 0.0);
  float3 V = normalize(P);
  // the static world through last frame's camera
  float3 last = P;
  float3 Pm = P; // (Sat 26 Dec) the point `last` is the last-frame place of
  bool own_motion = false; // (Tue 8 Dec, TRACK B) last is a moving model's own triangle's place last frame
  if (prm.x > 0.5)
  {
    last = GLastView(P);
  }
  if (sky)
  {
    o.mv = prm.x > 0.5 && last.z < -1.0 ? (GLastUv(last) - uv) * size.xy : float2(0.0, 0.0);
    o.sm = o.mv;
    return o;
  }
  PfGunHit gh;
  // (Wed 23 Dec, FIXES item 1: the near answer, once a frame, where this point is the G-buffer depth's)
  if (P.z > -75.0 && lt4.a > 0.0 && (P.z > PF_NEAR || !(raw_fin <= raw_dep ? PfNearOwn(pos, P) : PfNearWorld(P))) && PfGun(uv, P, gh))
  {
    // the gun and the hands, traced: their own material
    PtHit s = PfGunSurface(P, gh);
    float3 N = PfGunNormal(uv, s.N);
    float expo = round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0);
    float c1 = 1.0 - saturate(dot(-normalize(P), N)), fr = c1 * c1;
    fr *= fr;
    float3 f0 = saturate(s.f0), hl = max(s.spec, 0.0) * (f0 + (1.0 - f0) * fr);
    // (Tue 8 Dec, TRACK B, the character materials table) a piece of the hands or the gun with a row: its kind and its gloss
    // range, as the reflection pass lights it (no painted reflection term)
    uint gch_word = mats.Load(gh.gi * 96 + 60);
    if ((gch_word & 0x40000000u) != 0u && ((mats.Load(gh.gi * 96 + 92) >> 13) & 3u) != 0u)
    {
      expo = PtCharGloss(gch_word, expo);
      hl = PfCharF(f0, c1, s.spec, expo);
      s.env = float3(0.0, 0.0, 0.0);
    }
    if (GGunMirror())
    {
      // (Mon 7 Dec, part 2) THE GUN'S MIRROR GUIDES, the way RTX Remix makes the guides of a mirror (its primary surface
      // replacement: the guides' albedo = the surface's own x what it lets show + the reflected surface's albedo x the
      // mirror's tint; normal, depth and motion stay the mirror's own): the gun's glass and chrome are given to Ray
      // Reconstruction as one surface of the gun, which moves with the gun. Its picture of the world counts as that
      // surface's own colour (its albedo the reflected surface's), so its history goes where the gun goes; never a second
      // layer with a motion of its own.
      // The motion: the gun's own triangle's place last frame (seen by its own, wider camera); unknown: Rare's motion
      // picture, and the picture there follows at once.
      bool known = false;
      uint gns = uint(stc.x + 0.5);
      if (prm.x > 0.5 && gh.gi >= gns)
      {
        uint gpf = pmap.Load((gh.gi - gns) * 4);
        if (gpf != 0xFFFFFFFFu)
        {
          uint ga = (gpf + gh.prim * 3) * 12;
          float3 A = asfloat(pvtx.Load3(ga)), B = asfloat(pvtx.Load3(ga + 12)), C = asfloat(pvtx.Load3(ga + 24));
          float3 gm = A + gh.bc.x * (B - A) + gh.bc.y * (C - A);
          if (gm.z < -1.0 && gm.z > -1e6)
          {
            gm.xy /= max(stc.w, 1e-3);
            o.mv = (GLastUv(gm) - uv) * size.xy;
            known = true;
          }
        }
      }
      if (!known)
      {
        float2 gv;
        o.mv = prm.x > 0.5 && GRareMotion(uv, gv) ? gv : float2(0.0, 0.0);
        o.rs = 1.0;
      }
      // the mirror's share: Rare's environment term (its painted reflection, which the tracer replaces with the traced one)
      float3 Fe = PfDec(min(max(s.env, 0.0) * (1.0 + c1 * c1), 1.0));
      float fe = saturate(max(Fe.r, max(Fe.g, Fe.b)));
      float3 ar = float3(0.5, 0.5, 0.5); // (the sky: the guide's own default)
      if (fe > 0.0)
      {
        RayDesc mr;
        mr.Origin = P + N * 0.05;
        mr.Direction = reflect(normalize(P), N);
        mr.TMin = 0.5;
        mr.TMax = 1e6;
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> mq;
        mq.TraceRayInline(tlas, 0, 0xFD, mr);
        mq.Proceed();
        if (mq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
          PtHit h = PtSurface(mr.Origin, mr.Direction, mq.CommittedRayT(), mq.CommittedInstanceID() + mq.CommittedGeometryIndex(), mq.CommittedPrimitiveIndex(),
                              mq.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * stc.w * PxUv().y);
          ar = PfDec(saturate(h.albedo));
        }
      }
      o.da = float4(PfDec(saturate(s.albedo)) * (1.0 - fe) + ar * Fe, 1.0);
      o.sa = float4(PfDec(saturate(min(hl, 1.0))), 1.0);
      o.nr = float4(GToWorld(N), pow(2.0 / (expo + 2.0), 0.25));
      o.hd = abs(t_a.SampleLevel(s_pt, uv * scn.xy, 0.0).a);
      o.sm = o.mv; // (its picture of the world goes where the gun goes)
      o.sa.rgb = saturate(o.sa.rgb * GRoughFactor(o.nr.w)); // (TRACK B: roughness demodulation)
      return o;
    }
    o.da = float4(PfDec(saturate(s.albedo)), 1.0);
    o.sa = float4(PfDec(saturate(min(hl, 1.0) + min(max(s.env, 0.0) * (1.0 + c1 * c1), 1.0))), 1.0);
    o.nr = float4(GToWorld(N), pow(2.0 / (expo + 2.0), 0.25) * (any(s.env > 0.0) ? 0.5 : 1.0));
    float gd = t_a.SampleLevel(s_pt, uv * scn.xy, 0.0).a;
    o.hd = abs(gd);
    float2 gv;
    if (prm.x > 0.5 && GRareMotion(uv, gv))
    {
      o.mv = gv;
    }
    // (Sun 6 Dec, GHOST) the gun moves on its own (a reload, its sway): Rare's motion picture has nothing there, and with no
    // motion Ray Reconstruction held last frame's gun where it was, a see-through second gun. Its own triangle's place last
    // frame, as for anything that moves; where that is not known, the picture there follows at once.
    if (PfGunMotionRule())
    {
      o.rs = 1.0;
      uint gns = uint(stc.x + 0.5);
      if (prm.x > 0.5 && gh.gi >= gns)
      {
        uint gpf = pmap.Load((gh.gi - gns) * 4);
        if (gpf != 0xFFFFFFFFu)
        {
          uint ga = (gpf + gh.prim * 3) * 12;
          float3 A = asfloat(pvtx.Load3(ga)), B = asfloat(pvtx.Load3(ga + 12)), C = asfloat(pvtx.Load3(ga + 24));
          float3 gm = A + gh.bc.x * (B - A) + gh.bc.y * (C - A);
          if (gm.z < -1.0 && gm.z > -1e6)
          {
            gm.xy /= max(stc.w, 1e-3); // (the gun's own, wider camera)
            o.mv = (GLastUv(gm) - uv) * size.xy;
            o.rs = 0.0;
          }
        }
      }
    }
    // (Sat 5 Dec) the reflection's own motion. The gun reflecting itself (a negative distance): it goes where the gun goes.
    // The gun reflecting the world: the gun is a mirror the camera carries, the world turns round it; before, that picture
    // was given the gun's own motion too, so it was held to the gun while turning
    o.sm = prm.x > 0.5 && gd > 0.0 && pad[0].w > 0.5 ? GHeldMirrorMotion(uv, P, normalize(P), N, o.mv, o.hd, o.nr.w) : o.mv;
    o.sa.rgb = saturate(o.sa.rgb * GRoughFactor(o.nr.w)); // (TRACK B: roughness demodulation)
    return o;
  }
  if (P.z > -70.0 && lt4.a <= 0.0)
  {
    // the gun and the hands: they go where the camera goes
    o.rs = PfGunMotionRule() ? 1.0 : 0.0; // (Sun 6 Dec, GHOST: not traced here, its motion unknown: the picture follows at once)
    o.nr = float4(GToWorld(NormalAt(uv)), 0.5);
    o.hd = 0.0;
    float2 gm;
    if (prm.x > 0.5 && GRareMotion(uv, gm))
    {
      o.mv = gm;
    }
    o.sm = o.mv;
    return o;
  }
  // (Wed 16 Dec, 3.1: pdz_pt_gun_pane_motion_Wed16Dec) the first-person gun's see-through glass over the world
  float3 gpn = float3(0.0, 0.0, 0.0);
  float gpt = 0.0;
  bool gun_pane = false;
  [branch] if ((uint(sgi2.z + 0.5) & 256u) != 0u && P.z > -150.0) // (the gun's glass writes its depth: only where the picture is that near)
  {
    gun_pane = GGunPane(V, gpt, gpn);
    if (gun_pane)
    {
      P = V * gpt;
      z = P.z;
    }
  }
  float2 px = PxUv();
  bool forward = gun_pane || raw_fin > raw_dep && abs(c0.w / (raw_fin + c0.z) - (raw_dep > 0.0 ? c0.w / (raw_dep + c0.z) : -1e7)) > 0.01 * abs(P.z) + 2.0;
  if (forward)
  {
    // drawn after Rare's light pass (water): its slope from the depth, a smooth surface
    float zx = c0.w / (t_fin.SampleLevel(s_pt, (uv + float2(px.x, 0.0)) * scn.xy, 0.0) + c0.z);
    float zy = c0.w / (t_fin.SampleLevel(s_pt, (uv + float2(0.0, px.y)) * scn.xy, 0.0) + c0.z);
    float3 Px = float3((ndc + float2(scn.w * 2.0 * px.x / vpt.z, 0.0)) * c0.xy * zx, zx), Py = float3((ndc - float2(0.0, 2.0 * px.y / vpt.w)) * c0.xy * zy, zy);
    float3 n = cross(Px - P, Py - P);
    float nl = length(n);
    n = nl > 1e-9 ? n / nl : -V;
    n = mir[4].w > 0.5 && abs(dot(n, mir[4].xyz)) > 0.7 ? mir[4].xyz : n; // (the water's own plane: no noise from the slope)
    n = gun_pane ? gpn : n;
    n = dot(n, V) > 0.0 ? -n : n;
    o.nr = float4(GToWorld(n), 0.1);
    o.da = float4(0.1, 0.1, 0.1, 1.0);
    o.sa = float4(0.5, 0.5, 0.5, 1.0);
    RayDesc rr;
    rr.Origin = P + n * (0.002 * abs(P.z) + 1.0);
    rr.Direction = reflect(V, n);
    rr.TMin = 0.0;
    rr.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> rq;
    rq.TraceRayInline(tlas, 0, 0xFD, rr);
    rq.Proceed();
    o.hd = rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? rq.CommittedRayT() : 20000.0;
    o.sa.rgb *= GRoughFactor(0.1); // (TRACK B: roughness demodulation, the water's own)
    if (GCombine() && rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      // (TRACK B: Remix's combined albedo) the water + the surface it mirrors (the mirror's tint: none, water is grey)
      PtHit wh = PtSurface(rr.Origin, rr.Direction, rq.CommittedRayT(), rq.CommittedInstanceID() + rq.CommittedGeometryIndex(), rq.CommittedPrimitiveIndex(),
                           rq.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * px.y);
      o.da.rgb = saturate(o.da.rgb + PfDec(saturate(wh.albedo)));
      o.sa.rgb += PfDec(saturate(max(wh.spec, 0.0) * wh.f0)) * GRoughFactor(GHitRough(wh));
    }
    o.sa.rgb = saturate(o.sa.rgb);
    o.rs = fmod(pad[0].z, 2.0) > 0.5 && GAnimated(V, length(P)) ? 1.0 : 0.0;
  }
  else
  {
    // (Sat 12 Dec, the rocket wedge: pdz_pt_refl_side_Sat12Dec 2) the guide's direction as Rare's own light takes it (its
    // stored two parts, the third facing the camera): the side fix's other side (by the depth's slope or the exact triangle)
    // is a surface seen edge-on from below (the Datacore rocket's underside under its fins), and Ray Reconstruction drew
    // such a pixel black (Rare's direction there: no wedge, the testing run w3_rocket)
    float3 N = pad[0].y > 0.5 && !GNormalSide() ? NormalFixed(uv, P) : NormalAt(uv);
    float expo = round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0);
    float rough = pow(2.0 / (expo + 2.0), 0.25); // (a highlight of this exponent as a GGX surface)
    bool demod_done = false; // (TRACK B)
    RayDesc pr;
    pr.Origin = float3(0.0, 0.0, 0.0);
    pr.Direction = V;
    pr.TMin = PfCostBit(4u) ? 0.0 : PfEyeStart(length(P)); // (testing: a ray of no length meets nothing)
    pr.TMax = PfCostBit(4u) ? 0.0 : 1e6;
    // (Sat 5 Dec, batch 1) the surface Rare shows at this pixel, pieces cut by their alpha included: a piece Rare draws
    // blended over a depth-only one (an eye, a patch on a character's clothes) is held as such a piece, and the ray that
    // left those out named what lies behind it (the dark inside of the head): Ray Reconstruction was given a black
    // colour for the pixel. Never the player's hidden body (the camera does not see it).
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, pr);
    while (q.Proceed())
    {
      if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q.CandidateTriangleFrontFace()))
      {
        uint cgi = q.CandidateInstanceID() + q.CandidateGeometryIndex();
        if ((mats.Load(cgi * 96 + 4) & 2048u) == 0u && PtCandidate(cgi, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
        {
          q.CommitNonOpaqueTriangleHit();
        }
      }
    }
    bool twice_ok = true;
    if (PfCostBit(16u))
    {
      // (testing) the same ray once more: what this adds is what the ray costs
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q2;
      q2.TraceRayInline(tlas, 0, 0xFD, pr);
      while (q2.Proceed())
      {
        if (q2.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(q2.CandidateTriangleFrontFace()))
        {
          uint cgi2 = q2.CandidateInstanceID() + q2.CandidateGeometryIndex();
          if ((mats.Load(cgi2 * 96 + 4) & 2048u) == 0u && PtCandidate(cgi2, q2.CandidatePrimitiveIndex(), q2.CandidateTriangleBarycentrics()))
          {
            q2.CommitNonOpaqueTriangleHit();
          }
        }
      }
      twice_ok = q2.CommittedStatus() != COMMITTED_TRIANGLE_HIT || q2.CommittedRayT() >= 0.0; // (always true)
    }
    if (twice_ok && q.CommittedStatus() == COMMITTED_TRIANGLE_HIT && abs(q.CommittedRayT() - length(P)) < PfEyeWin(length(P)))
    {
      uint gi = q.CommittedInstanceID() + q.CommittedGeometryIndex(), ns = uint(stc.x + 0.5);
      pf_moving = gi >= ns && (mats.Load(gi * 96 + 4) & 1024u) == 0u;
      // (Tue 8 Dec, TRACK B: pdz_pt_motion_own_Tue08Dec) a piece of the static scene (the level, and Rare's objects that have
      // not changed: a body lying still) was where the still world was: Rare's motion picture is not laid over it
      own_motion = gi < ns;
      // (Sat 26 Dec, the River rocks: pdz_pt_motion_traced_Sat26Dec) a piece of the still world: its motion from the traced surface
      // itself, not from the depth's point. That point is off along the eye's ray by the level's rounding (PfRoundCm), another
      // amount every frame, and while the camera travels the motion is off with it: the texture crawls on the rock
      if (GMotionTraced() && gi < ns && prm.x > 0.5)
      {
        Pm = V * q.CommittedRayT();
        last = GLastRel(Pm);
      }
      // (Mon 7 Dec, part 4, pdz_pt_guide_mip_Mon07Dec: ppx.y < 1) the textures at the detail the game's own draws use (their mip bias)
      PtHit s = PtSurface(pr.Origin, V, q.CommittedRayT(), gi, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * px.y * (ppx.y > 0.0 ? ppx.y : 1.0));
      o.da = float4(PfDec(saturate(s.albedo)), 1.0);
      // (Fri 25 Dec, testing: pdz_test_pt_guide_pieces_Fri25Dec, fri.y bits 22-23) WHICH TRACED PIECE THIS RAY TOOK: the guide's
      // colour is a flat colour by the piece's number (the kept scene's pieces keep theirs from frame to frame), and WHITE where
      // a piece of another number lies within 1 cm of it along the ray (2: within 5 cm): two pieces in one place
      uint gpt = (fri.y >> 22) & 3u;
      if (gpt != 0u)
      {
        uint hc = PtHash(gi * 2654435761u + 12345u);
        float3 fc = float3(float(hc & 255u), float((hc >> 8) & 255u), float((hc >> 16) & 255u)) / 255.0 * 0.55 + 0.1;
        RayDesc r3 = pr;
        float w3 = gpt == 2u ? 5.0 : 1.0;
        r3.TMin = max(q.CommittedRayT() - w3, 0.0);
        r3.TMax = q.CommittedRayT() + w3;
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_NON_OPAQUE> q3;
        q3.TraceRayInline(tlas, 0, 0xFD, r3);
        bool other = false;
        while (q3.Proceed())
        {
          other = other || (q3.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && (q3.CandidateInstanceID() + q3.CandidateGeometryIndex()) != gi);
        }
        s.albedo = other ? float3(1.0, 1.0, 1.0) : fc;
        o.da = float4(s.albedo, 1.0);
      }
      // (Tue 8 Dec, TRACK B, the character materials table) a character piece's gloss inside its row's roughness range
      uint ch_word = (mats.Load(gi * 96 + 4) & 512u) == 0u ? mats.Load(gi * 96 + 60) : 0u;
      bool ch_piece = (ch_word & 0x40000000u) != 0u;
      if (ch_piece)
      {
        expo = PtCharGloss(ch_word, expo);
        rough = pow(2.0 / (expo + 2.0), 0.25);
      }
      float c1 = 1.0 - saturate(dot(-V, N));
      float fr = c1 * c1;
      fr *= fr;
      float3 f0 = max(saturate(s.f0), saturate(s.rare * min(1.0, 8.0 / (max(expo, 0.0) + 1.0)))); // (Rare's highlight by this pixel's gloss)
      float shiny = smoothstep(cg.y, 3.0 * cg.y, expo);
      float3 hl = max(s.spec, 0.0) * (f0 + (1.0 - f0) * fr);
      float3 Fs = min(hl, 1.0) * lerp(min(1.0, 8.0 / (max(expo, cg.y) + 1.0)), 1.0, shiny); // (as the reflection pass)
      float em0 = max(s.env.r, max(s.env.g, s.env.b));
      Fs *= (em0 > 0.02 ? max(s.env, 0.0) / em0 : float3(1.0, 1.0, 1.0)) * smoothstep(0.5, 1.5, expo / max(cg.w, 1e-3));
      float shine_lv = PfShineLevel(s.envm); // (Tue 15 Dec day, item 4: pdz_pt_rare_shine_Tue15Dec, as the reflection pass)
      float3 Fe = lerp(shine_lv >= 0.0 ? PfShineEnv(s.env, shine_lv, 1.0 + c1 * c1, shiny) : min(max(s.env, 0.0) * (1.0 + c1 * c1) * lerp(saturate(hl), 1.0, shiny), 1.0), PfRareEnv(s.env, PfRareCol(gi, hl), 1.0 + c1 * c1), PfRareW() ? PfRareSatAt(gi, hl) : 0.0); // (Mon 14 Dec night: Rare's own weight, as the reflection pass)
      if (s.phys != 0u)
      {
        Fs = (ch_piece ? PfCharF(f0, c1, s.spec, expo) : PfPhysF(f0, c1, s.spec)) * smoothstep(0.5, 1.5, expo / max(cg.w, 1e-3)); // (Mon 7 Dec: the materials table)
        Fe = PfCoatF(gi, s.env, s.envm, c1); // (chunk 3: coated glass; else 0 as before)
      }
      Fe = (wed.w & 1u) != 0u && PtPerson(gi) ? float3(0.0, 0.0, 0.0) : Fe; // (Wed 16 Dec, part C, as the reflection pass)
      uint g_body = PfBodyKind(gi); // (Thu 17 Dec, the body coats, as the reflection pass)
      Fe = g_body != 0u ? max(Fe, PfBodyCoat(g_body, gi, s.tuv, c1, round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0)).xxx) : Fe;
      float pe = max(Fe.r, max(Fe.g, Fe.b)), ps = max(Fs.r, max(Fs.g, Fs.b));
      o.sa = float4(PfDec(saturate(Fs + Fe)), 1.0);
      if (GSpec())
      {
        // (Mon 7 Dec) the guide's specular albedo. A table material: its own colour and roughness (the table's exponent
        // where it gives one), as the tracer lights it. Rare's: the weight the tracer gives its reflection, never below
        // its highlight colour's whole reflectance for this view (the guide's function in place of the mobile fit)
        if (s.phys != 0u)
        {
          float n_own = s.expo >= 0.0 ? s.expo : expo;
          rough = pow(2.0 / (n_own + 2.0), 0.25);
          o.sa.rgb = GEnvBrdf2(f0, rough * rough, saturate(dot(-V, N))) * saturate(s.spec) * smoothstep(0.5, 1.5, n_own / max(cg.w, 1e-3));
          o.sa.rgb = saturate(o.sa.rgb + PfDec(Fe)); // (chunk 3: coated glass's painted-strength reflection; 0 elsewhere)
        }
        else if (s.spec > 0.0)
        {
          o.sa.rgb = max(o.sa.rgb, GEnvBrdf2(PfDec(saturate(f0 * saturate(s.spec))), rough * rough, saturate(dot(-V, N))));
        }
      }
      else if (PfSpecAlbedoRule() && s.spec > 0.0)
      {
        o.sa.rgb = max(o.sa.rgb, PfDec(PfSpecAlbedo(f0, s.spec, rough, saturate(dot(-V, N)))));
      }
      // a sharp picture of the surroundings (Rare's environment term, or a true mirror): no roughness
      float share = pe / max(pe + ps, 1e-4);
      rough *= 1.0 - max(share, smoothstep(0.5 * cg.z, cg.z, expo));
      rough = max(rough, share * (1.0 - shiny) * sqrt(saturate(0.7 * (shine_lv >= 0.0 && s.phys == 0u ? PfShineSoft(gi) : PfSoftUsed(gi))))); // (a soft picture: as rough as it is soft; Tue 15 Dec, item 4: bit 128)
      if (GSpec() && s.phys != 0u && pe <= 0.0) // (chunk 3: coated glass keeps the sharp share above, as Rare's painted look-up)
      {
        rough = pow(2.0 / ((s.expo >= 0.0 ? s.expo : expo) + 2.0), 0.25); // (Mon 7 Dec: a table material's own roughness, no rules)
      }
      // (Sat 12 Dec, pdz_pt_coat_gloss_Sat12Dec) a coated surface: the roughness of the lobe its reflection is traced into (PfCoatVar:
      // Rare's exponent over the patch as the reflection pass reads it, and the painted picture's softness), as Rare's exponent (at
      // most 255, the sharpest the guide was given before)
      bool g_rare_lobe = PfRareW() && PfRareLobe() == 1u && s.phys == 0u && pe > 0.0; // (Mon 14 Dec night: Rare's rule's lobe)
      if (PfCoatGlossAt(gi, s.phys, max(s.env, 0.0)) || g_rare_lobe)
      {
        float ce = expo;
        if ((uint(rf2.z + 0.5) & 1048576u) == 0u)
        {
          float2 px3 = PxUv();
          float rpx = clamp(8.0 / max(2.0 * abs(c0.y) * px3.y * abs(P.z), 1e-4), 2.0, 80.0); // 8 cm
          float3 ms = N;
          float mw = 1.0, es = expo;
          [unroll] for (int m3 = 0; m3 < 8; ++m3)
          {
            float rm = rpx * sqrt((float(m3) + 0.5) / 8.0), am = 2.3999632 * float(m3);
            float2 um = uv + px3 * rm * float2(cos(am), sin(am));
            if (all(um > 0.0) && all(um < 1.0) && abs(ViewZ(um) - P.z) < 0.03 * abs(P.z) + 2.0)
            {
              float3 nm = NormalAt(um);
              nm.z = N.z < 0.0 ? -nm.z : nm.z;
              ms += nm;
              mw += 1.0;
              es += round(t_nrm.SampleLevel(s_pt, um, 0.0).x * 255.0);
            }
          }
          float ml = min(length(ms) / mw, 1.0), em = es / mw;
          ce = em * ml / (ml + em * (1.0 - ml));
        }
        ce = ch_piece ? PtCharGloss(ch_word, ce) : ce;
        pf_rare_lobe = g_rare_lobe;
        float cv = PfCoatVar(gi, ce, max(s.spec, 0.0), cg.z, ch_piece ? PtCharGloss(ch_word, expo) : expo);
        pf_rare_lobe = false;
        rough = pow(2.0 / (min(0.25 / max(cv, 1e-9), 255.0) + 2.0), 0.25);
      }
      // (Mon 7 Dec, part 2, pdz_pt_delta_layers_Mon07Dec) a delta layer's guides as RTX Remix makes them under primary surface
      // replacement (preprocessInputsForRR): the albedo is what the mirror shows (the reflected surface's albedo x the
      // attenuation's tint; through glass + the far side's own: here Rare's painted pane x what it lets through); normal,
      // depth and motion stay the mirror's own (geometryResolverDLSSRROutputSurface); a perfect mirror's roughness is 0.
      // Not Remix: glass's two layers are weighted by their shares (R, 1 - R), the colour the tracer makes is that sum
      uint dw = mats.Load(gi * 96 + 92);
      if ((dw & 0x8000u) != 0u && expo >= float((dw >> 16) & 255u))
      {
        bool dmir = ((dw >> 13) & 3u) == 3u;
        float c5 = c1 * c1;
        c5 = c5 * c5 * c1;
        float3 Fd = saturate(f0 + (1.0 - f0) * c5);
        Fd = dmir ? Fd : 2.0 * Fd / (1.0 + Fd);
        float3 ar = float3(0.5, 0.5, 0.5), sr = float3(0.0, 0.0, 0.0); // (the sky: the guide's own default)
        float hr = 1.0; // (TRACK B) the mirrored surface's roughness
        float3 own_sa = o.sa.rgb; // (TRACK B) the pane's own specular albedo
        RayDesc mr;
        mr.Origin = P + N * (0.002 * abs(P.z) + 1.0);
        mr.Direction = reflect(V, N);
        mr.TMin = 0.0;
        mr.TMax = 1e6;
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> mq;
        mq.TraceRayInline(tlas, PtSolidOnly(), 0xFD, mr);
        PT_PROCEED_SOLID(mq);
        if (mq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
          PtHit h = PtSurface(mr.Origin, mr.Direction, mq.CommittedRayT(), mq.CommittedInstanceID() + mq.CommittedGeometryIndex(), mq.CommittedPrimitiveIndex(),
                              mq.CommittedTriangleBarycentrics(), 2.0 * abs(c0.y) * px.y);
          ar = PfDec(saturate(h.albedo));
          sr = PfDec(saturate(max(h.spec, 0.0) * h.f0));
          hr = GHitRough(h);
        }
        float3 tint = Fd / max(max(Fd.r, max(Fd.g, Fd.b)), 1e-4);
        o.da = float4(dmir ? ar * tint : PfDec(saturate(s.albedo)) * (1.0 - Fd) + ar * Fd, 1.0);
        o.sa = float4(sr * (dmir ? tint : Fd), 1.0);
        if (GCombine() && !dmir)
        {
          // (TRACK B: Remix's combined albedo) glass: the pane's own + the mirrored surface's x the mirror's tint, summed
          o.da.rgb = saturate(PfDec(saturate(s.albedo)) + ar * tint);
          o.sa.rgb = own_sa * GRoughFactor(0.0) + sr * tint * GRoughFactor(hr);
        }
        else
        {
          o.sa.rgb *= GRoughFactor(hr); // (TRACK B: roughness demodulation, by the surface the mirror shows: Remix's replaced surface)
        }
        o.sa.rgb = saturate(o.sa.rgb);
        demod_done = true;
        rough = 0.0;
      }
      if (prm.x > 0.5 && gi >= ns)
      {
        // something that moves: the same triangle's place last frame
        uint pf = pmap.Load((gi - ns) * 4);
        if (pf != 0xFFFFFFFFu)
        {
          uint a = (pf + q.CommittedPrimitiveIndex() * 3) * 12;
          float3 A = asfloat(pvtx.Load3(a)), B = asfloat(pvtx.Load3(a + 12)), C = asfloat(pvtx.Load3(a + 24));
          float2 bc = q.CommittedTriangleBarycentrics();
          float3 m = A + bc.x * (B - A) + bc.y * (C - A);
          if (m.z < -1.0 && m.z > -1e6)
          {
            last = m;
            own_motion = true;
          }
        }
      }
    }
    o.nr = float4(GToWorld(N), rough);
    if (!demod_done)
    {
      o.sa.rgb = saturate(o.sa.rgb * GRoughFactor(rough)); // (TRACK B: roughness demodulation)
    }
    float rl = t_a.SampleLevel(s_pt, uv * scn.xy, 0.0).a;
    o.hd = rl > 0.0 ? rl : 0.0;
    o.rs = fmod(pad[0].z, 2.0) > 0.5 && GAnimated(V, length(P)) ? 1.0 : GRestless(uv, P, N);
    if (PfGunMotionRule() && prm.x > 0.5 && P.z < -75.0 && GGunBand(uv))
    {
      o.rs = 1.0; // (Sun 6 Dec, GHOST) where the moving gun just was: the picture follows at once
    }
  }
  if (gun_pane)
  {
    // it goes where the gun goes (Rare's motion picture; none there: where the camera goes); what it mirrors turns round it
    float2 pm;
    o.mv = prm.x > 0.5 && GRareMotion(uv, pm) ? pm : float2(0.0, 0.0);
    o.sm = prm.x > 0.5 && o.hd > 0.0 ? GHeldMirrorMotion(uv, P, V, dot(gpn, V) > 0.0 ? -gpn : gpn, o.mv, o.hd, o.nr.w) : o.mv;
  }
  else if (prm.x > 0.5 && last.z < -1.0)
  {
    o.mv = (GLastUv(last) - uv) * size.xy;
    o.sm = GMirrorMotion(uv, P, V, last - GLastView(Pm), o.mv, o.hd, o.nr.w);
    float2 rm;
    // (Mon 21 Dec night, C1: pdz_pt_zoom_own_motion_Sun20Dec, fri.x 512) while the view zooms (its projection differs from last
    // frame's), Rare's motion picture leaves the zoom out; Ray Reconstruction then held the last frames where they were and the
    // picture smeared outwards ("zoom blur"). Our own reprojection (last frame's view AND projection) is used for those frames
    bool zooming = (fri.x & 512u) != 0u && any(abs(c0.xy - sgi.xy) > 1e-5 * abs(c0.xy));
    if (!forward && !zooming && !(GOwnMotion() && own_motion) && GRareMotion(uv, rm))
    {
      o.sm += rm - o.mv;
      o.mv = rimc.y > 0.5 ? (rm - o.mv) * 5.0 : rm; // (testing) the difference, five times as strong
    }
    else if (rimc.y > 0.5)
    {
      o.mv = float2(-25.0, -25.0); // (testing) none here
    }
  }
  // (Tue 22 Dec night, T2 item B, part 2: pdz_pt_layer_guide_Tue22Dec, t_e bound; nothing bound reads as no layer) the layers Rare
  // blends over a surface (the snow laid over the rock below the Mansion's snow caps), from Rare's own draws, pixel for pixel:
  // rgb = their colour weighted by their cover, a = their cover, in Rare's colour space. The traced scene holds no such piece,
  // so the colour here was the bare surface's. Not where a piece drawn after Rare's G-buffer stands in front (the held gun)
  {
    float4 lg = t_e.Load(int3(pos.xy, 0));
    float la = saturate(lg.a);
    float2 luv = SceneUv(pos) * scn.xy;
    if (la > 0.004 && !(t_fin.SampleLevel(s_pt, luv, 0.0) > t_dep.SampleLevel(s_pt, luv, 0.0) + 1e-6))
    {
      o.da.rgb = PfDec(saturate(PfEnc(o.da.rgb) * (1.0 - la) + max(lg.rgb, 0.0)));
    }
  }
  if (GSpec())
  {
    // (Mon 7 Dec) as Remix: an albedo below half a step of 8 bits is none
    o.da.rgb = select(o.da.rgb < 0.5 / 255.0, float3(0.0, 0.0, 0.0), o.da.rgb);
    o.sa.rgb = select(o.sa.rgb < 0.5 / 255.0, float3(0.0, 0.0, 0.0), o.sa.rgb);
  }
  if ((uint(rf2.x + 0.5) & 32768u) != 0u && pf_moving)
  {
    o.da.a = 0.0; // (testing: the noise measurement's mark of a moving model; the alpha is 1 everywhere else)
  }
  return o;
}
// (Mon 21 Dec, snow job part 3) a traced flake in front of this pixel's surface: Ray Reconstruction's guides are the flake's own
// (its depth, its motion from Rare's last place of it, its normal, its colour), not the wall's behind it
GOut main(float4 pos : SV_Position)
{
  GOut o = GMain(pos);
  if (PfSnowOn())
  {
    float2 uv = SceneUv(pos);
    PfFlake f;
    float3 d;
    if (!OffView(uv) && PfSnowAtPixel(uv, f, d))
    {
      float3 lastv = GLastView(f.P) + float3(dot(pw2v[0].xyz, f.dw), dot(pw2v[1].xyz, f.dw), dot(pw2v[2].xyz, f.dw));
      o.mv = prm.x > 0.5 && lastv.z < -1.0 ? (GLastUv(lastv) - uv) * size.xy : float2(0.0, 0.0);
      o.sm = o.mv;
      o.dz = c0.w / f.P.z - c0.z;
      o.nr = float4(GToWorld(f.N), 1.0);
      o.da = float4(f.col, 1.0);
      o.sa = float4(0.0, 0.0, 0.0, 0.5); // (its alpha, 1 everywhere else: this pixel shows a flake; the picture pass reads it)
      o.hd = 0.0;
      o.rs = 0.0;
    }
  }
  return o;
}
)HLSL";

// (Sat 5 Dec) The turn log's probe: 256 fixed directions of the world seen from the eye, a pixel each, nothing random: while the
// eye stands still none of it may change, whichever way the camera looks. x the surface's distance (-1 the sky), y its colour,
// z the lamps' unshadowed light on it (the sky's own light there), w the sun reaches it.
const char kPfTurn[] = R"HLSL(
float3 CensusWorld(float3 v) // (Mon 7 Dec) view -> world (w2v's rows are a rotation)
{
  return w2v[0].xyz * (v.x - w2v[0].w) + w2v[1].xyz * (v.y - w2v[1].w) + w2v[2].xyz * (v.z - w2v[2].w);
}
float3 CensusClosest(float3 p, float3 a, float3 b, float3 c) // (Mon 7 Dec) the triangle's nearest point (Ericson)
{
  float3 ab = b - a, ac = c - a, ap = p - a;
  float d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0.0 && d2 <= 0.0) return a;
  float3 bp = p - b;
  float d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0.0 && d4 <= d3) return b;
  float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return a + ab * (d1 / (d1 - d3));
  float3 cp = p - c;
  float d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0.0 && d5 <= d6) return c;
  float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return a + ac * (d2 / (d2 - d6));
  float va = d3 * d6 - d5 * d4;
  if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
  float dn = 1.0 / (va + vb + vc);
  return a + ab * (vb * dn) + ac * (vc * dn);
}
float4 main(float4 pos : SV_Position) : SV_Target
{
  if (rimc.w > 9.5 && rimc.w < 10.5)
  {
    // (Mon 7 Dec, TRACK B, step 4) the glow objects' calibration: pixel = (object, sample), 4 objects a row, 64 samples each:
    // a point of the object (by area, in 64 even parts), Rare's glow there as light over Rare's glow colour as light: the
    // glow map's part alone. a = 1 (0: no such object, or its piece's glow colour is 0 this frame). A point whose glow
    // counts for nothing by the rules (in the shade of one of Rare's own lamps) gives 0
    uint px = uint(floor(pos.x)), j = uint(floor(pos.y)) * 4u + px / 64u, sm = px % 64u;
    if (j >= gobj.Load(0))
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
    uint ob = gobj.Load(12) + j * 48u;
    uint3 og = gobj.Load3(ob + 16u);
    float3 den = PfDec(asfloat(mats.Load3(og.x * 96 + 20)) * sgi.w);
    if (og.z == 0u || max(den.x, max(den.y, den.z)) <= 0.0)
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
    uint cs = (j * 0x9E3779B1u) ^ (sm * 0x85EBCA77u) ^ 0x1B873593u;
    uint prim = PfObjTriangle(gobj.Load(16), og.y, og.z, (float(sm) + PtRand(cs)) / 64.0);
    float3 A, B, C;
    PfTriangleAt(og.x, prim, A, B, C);
    float r1 = sqrt(PtRand(cs)), r2 = PtRand(cs);
    float2 bc = float2(r1 * (1.0 - r2), r1 * r2);
    float3 x = A + (B - A) * bc.x + (C - A) * bc.y;
    float3 nx = cross(B - A, C - A);
    float a2 = length(nx);
    if (a2 <= 1e-6)
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
    float3 nv = nx / a2;
    PtHit h = PtSurface(x + nv * 10.0, -nv, 10.0, og.x, prim, bc, 0.3);
    bool counts = (h.flags & 16u) != 0u && !PfCardOnLamp(h.P) && !(PfGlowUnlitRule() && PfRareLitAt(h.P));
    float3 lit = counts ? PfDec(h.emissive * sgi.w) : float3(0.0, 0.0, 0.0);
    return float4(den.x > 0.0 ? lit.x / den.x : 0.0, den.y > 0.0 ? lit.y / den.y : 0.0, den.z > 0.0 ? lit.z / den.z : 0.0, 1.0);
  }
  if (rimc.w > 8.5 && rimc.w < 9.5)
  {
    // (Mon 7 Dec, part 3, testing tool) the pick: the traced piece Rare's picture shows at a screen point (rows x 64 points, or
    // the screen's centre alone; rimc.w = 9 + rows / 1000). Pixel = (point, part), 4 parts: 0 world place, distance (-1: none);
    // 1 world facing, the geometry; 2 the colour there (linear), Rare's gloss exponent; 3 f0, the table's kind (bits 13-14),
    // Rare's environment weight (brightest channel)
    uint rows = uint(round((rimc.w - 9.0) * 1000.0)), cols = rows > 1u ? 64u : 1u;
    uint px = uint(floor(pos.x)), part = px % 4u;
    float2 guv = rows > 1u ? (float2(float(px / 4u), floor(pos.y)) + 0.5) / float2(cols, rows) : float2(0.5, 0.5);
    float3 GP = ViewPos(guv);
    float want = length(GP);
    if (GP.z > -5.0 || GP.z < -1e6)
    {
      return float4(0.0, 0.0, 0.0, -1.0);
    }
    RayDesc gr;
    gr.Origin = float3(0.0, 0.0, 0.0);
    gr.Direction = GP / want;
    gr.TMin = 0.9 * want;
    gr.TMax = 1.1 * want + 50.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> gq;
    gq.TraceRayInline(tlas, PtSolidOnly(), 0xFD, gr);
    PT_PROCEED_SOLID(gq);
    if (gq.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 0.0, -1.0);
    }
    uint gi = gq.CommittedInstanceID() + gq.CommittedGeometryIndex();
    PtHit h = PtSurface(gr.Origin, gr.Direction, gq.CommittedRayT(), gi, gq.CommittedPrimitiveIndex(), gq.CommittedTriangleBarycentrics(), 0.002);
    if ((h.flags & 3072u) != 0u)
    {
      return float4(0.0, 0.0, 0.0, -1.0); // (the first-person gun / hands, Jo's hidden body: bullets never meet them)
    }
    float3 N = dot(h.N, gr.Direction) > 0.0 ? -h.N : h.N;
    if (part == 0u)
    {
      return float4(CensusWorld(h.P), gq.CommittedRayT());
    }
    if (part == 1u)
    {
      return float4(normalize(CensusWorld(h.P + N) - CensusWorld(h.P)), float(gi));
    }
    if (part == 2u)
    {
      return float4(h.albedo, round(t_nrm.SampleLevel(s_pt, guv, 0.0).x * 255.0)); // (Rare's gloss exponent of this pixel, its G-buffer)
    }
    return float4(h.f0, float((mats.Load(gi * 96 + 92) >> 13) & 3u) + 0.001 * min(max(h.env.r, max(h.env.g, h.env.b)), 99.0));
  }
  if (rimc.w > 7.5 && rimc.w < 8.5 && floor(pos.y) >= round((rimc.w - 8.0) * 1000.0))
  {
    // (Mon 7 Dec, testing) the census, rows below the pieces': pixel = placed light (128 a row): x its distance to the nearest
    // glowing triangle (cm), y that piece's place in the list, z the glowing pieces with a triangle within 50 cm of it
    uint li = uint(floor(pos.y) - round((rimc.w - 8.0) * 1000.0)) * 128u + uint(floor(pos.x));
    if (li >= uint(prm.w + 0.5))
    {
      return float4(-1.0, -1.0, 0.0, 0.0);
    }
    float3 lp = asfloat(lts.Load3(li * 128u));
    uint n = glows.Load(0);
    float best = 1e30, at = -1.0, close = 0.0;
    [loop] for (uint j = 0; j < n; ++j)
    {
      uint4 e = glows.Load4(16 + j * 16);
      if (!(asfloat(e.w) > 0.0))
      {
        continue; // (not glowing: listed for its place only)
      }
      uint tn = min(e.y, 16384u);
      float mine = 1e30;
      [loop] for (uint p = 0; p < tn; ++p)
      {
        float3 A, B, C;
        PfTriangleAt(e.x, p, A, B, C);
        float3 q = CensusClosest(lp, A, B, C) - lp;
        mine = min(mine, dot(q, q));
      }
      close += mine < 2500.0 ? 1.0 : 0.0;
      if (mine < best)
      {
        best = mine;
        at = float(j);
      }
    }
    return float4(sqrt(best), at, close, 0.0);
  }
  if (rimc.w > 7.5 && rimc.w < 8.5)
  {
    // (Mon 7 Dec, testing) the census: pixel = (glowing piece of the census's list, part), 32 pieces a row, 4 parts each.
    // 0: world centroid (area-weighted), area (cm2); 1: world box low, triangles read; 2: world box high, flatness (1 = one
    // facing); 3: the mean glow (Rare's glow colour x its glow map, as the tracer reads it; a piece that does not glow: its
    // colour), the centroid's view z
    uint px = uint(floor(pos.x)), j = uint(floor(pos.y)) * 32u + px / 4u, part = px % 4u;
    uint n = glows.Load(0);
    if (j >= n)
    {
      return float4(0.0, 0.0, 0.0, -1.0);
    }
    uint4 e = glows.Load4(16 + j * 16);
    uint tn = min(e.y, 16384u);
    float3 cs = float3(0.0, 0.0, 0.0), cv = float3(0.0, 0.0, 0.0), lo = float3(1e30, 1e30, 1e30), hi = float3(-1e30, -1e30, -1e30);
    float3 es = float3(0.0, 0.0, 0.0), ns = float3(0.0, 0.0, 0.0);
    float area = 0.0;
    [loop] for (uint p = 0; p < tn; ++p)
    {
      float3 A, B, C;
      PfTriangleAt(e.x, p, A, B, C);
      float3 wa = CensusWorld(A), wb = CensusWorld(B), wc = CensusWorld(C);
      float3 nx = cross(wb - wa, wc - wa);
      float a = 0.5 * length(nx);
      if (!(a > 0.0) || a > 1e9)
      {
        continue;
      }
      cs += a * (wa + wb + wc) / 3.0;
      cv += a * (A + B + C) / 3.0;
      area += a;
      ns += 0.5 * nx;
      lo = min(lo, min(wa, min(wb, wc)));
      hi = max(hi, max(wa, max(wb, wc)));
      if (part == 3u)
      {
        float3 c = (A + B + C) / 3.0, nv = normalize(cross(B - A, C - A));
        PtHit h = PtSurface(c + nv * 10.0, -nv, 10.0, e.x, p, float2(1.0 / 3.0, 1.0 / 3.0), 0.002);
        es += a * (asfloat(e.w) > 0.0 ? max(h.emissive, 0.0) : h.albedo); // (not glowing: its colour)
      }
    }
    float ia = area > 0.0 ? 1.0 / area : 0.0;
    if (part == 0u)
    {
      return float4(cs * ia, area);
    }
    if (part == 1u)
    {
      return float4(lo, float(tn));
    }
    if (part == 2u)
    {
      return float4(hi, length(ns) * ia);
    }
    return float4(es * ia, cv.z * ia);
  }
  if (rimc.w > 6.5 && rimc.w < 7.5)
  {
    // (Sun 6 Dec, E, testing) the light probe: pixel = placed light (32 a row): 64 rays from it (every surface opaque): x the
    // nearest surface, y the nearest glowing one (a glow map or a glow card), z the rays meeting something within 1 m (cm)
    uint li = uint(floor(pos.y)) * 32u + uint(floor(pos.x));
    if (li >= uint(prm.w + 0.5))
    {
      return float4(-1.0, -1.0, 0.0, 0.0);
    }
    float3 lp = asfloat(lts.Load3(li * 128u));
    float nearest = 1000.0, glow = 1000.0, close = 0.0, out_n = 0.0; // (out_n, Tue 15 Dec night: the directions its light gets out in, 2 m away)
    for (uint k = 0; k < 64u; ++k)
    {
      float y = 1.0 - 2.0 * (float(k) + 0.5) / 64.0, rr = sqrt(saturate(1.0 - y * y)), a = 2.3999632 * float(k);
      RayDesc lr;
      lr.Origin = lp;
      lr.Direction = float3(rr * cos(a), y, rr * sin(a));
      lr.TMin = 0.5;
      lr.TMax = 1000.0;
      RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> lq;
      lq.TraceRayInline(tlas, 0, 0xFF, lr);
      lq.Proceed();
      if (lq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
      {
        float t = lq.CommittedRayT();
        nearest = min(nearest, t);
        close += t < 100.0 ? 1.0 : 0.0;
        if ((mats.Load((lq.CommittedInstanceID() + lq.CommittedGeometryIndex()) * 96 + 4) & (16u | 256u)) != 0u)
        {
          glow = min(glow, t);
        }
      }
      uint sd = li * 977u + k * 131u + 7u;
      float pn;
      float3 po = lp + lr.Direction * 200.0, pq = PfLampPoint(li, lp, float2(PtRand(sd), PtRand(sd)), sd, pn);
      out_n += PfLampVisAt(li, po, pq, pn);
    }
    // (world quadrants +x+z, +x-z, -x+z, -x-z: how many of 48 points 250 cm away, 10 to 35 degrees below the lamp, it lights)
    float4 qn = float4(0.0, 0.0, 0.0, 0.0);
    for (uint m = 0; m < 192u; ++m)
    {
      uint sq = li * 733u + m * 97u + 3u;
      float az = (float(m % 48u) + 0.5) / 48.0 * 1.5707963, el = -(10.0 + 25.0 * PtRand(sq)) * 0.01745329;
      float3 dw = float3(cos(el) * cos(az), sin(el), cos(el) * sin(az));
      uint qd = m / 48u;
      dw.z *= (qd & 1u) != 0u ? -1.0 : 1.0;
      dw.x *= (qd & 2u) != 0u ? -1.0 : 1.0;
      float3 dv = float3(dot(w2v[0].xyz, dw), dot(w2v[1].xyz, dw), dot(w2v[2].xyz, dw)), po2 = lp + dv * 250.0;
      float pn2;
      float3 pq2 = PfLampPoint(li, lp, float2(PtRand(sq), PtRand(sq)), sq, pn2);
      float vs = PfLampVisAt(li, po2, pq2, pn2);
      qn[qd] += vs;
    }
    return float4(nearest + 1000.0 * qn.x, glow + 2000.0 * qn.y, close + 100.0 * qn.z, out_n + 100.0 * qn.w);
  }
  if (rimc.w > 4.5 && rimc.w < 5.5)
  {
    // (turn log 6, testing) the traced scene against Rare's depth on a 16 x 16 grid of the screen: x = traced - Rare's distance
    // (cm), y = 1 a per-frame surface / 0 a static one, z = Rare's distance (0: nothing there)
    float2 guv = (floor(pos.xy) + 0.5) / 16.0;
    float3 GP = ViewPos(guv);
    float want = length(GP);
    if (GP.z > -150.0 || GP.z < -1e6)
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
    RayDesc gr;
    gr.Origin = float3(0.0, 0.0, 0.0);
    gr.Direction = GP / want;
    gr.TMin = 0.9 * want;
    gr.TMax = 1.1 * want + 50.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> gq;
    gq.TraceRayInline(tlas, 0, 0xFD, gr);
    PT_PROCEED(gq);
    // w: the same point placed by LAST frame's camera (is a scene a frame behind?): the traced error toward it
    float3 gd = GP - float3(w2v[0].w, w2v[1].w, w2v[2].w);
    float3 gw = w2v[0].xyz * gd.x + w2v[1].xyz * gd.y + w2v[2].xyz * gd.z;
    float3 GQ = float3(dot(pw2v[0].xyz, gw) + pw2v[0].w, dot(pw2v[1].xyz, gw) + pw2v[1].w, dot(pw2v[2].xyz, gw) + pw2v[2].w);
    float wq = length(GQ);
    RayDesc lr;
    lr.Origin = float3(0.0, 0.0, 0.0);
    lr.Direction = GQ / wq;
    lr.TMin = 0.9 * wq;
    lr.TMax = 1.1 * wq + 50.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> lq;
    lq.TraceRayInline(tlas, 0, 0xFD, lr);
    PT_PROCEED(lq);
    float lerr = lq.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? lq.CommittedRayT() - wq : 1e4;
    if (gq.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(1e4, 0.0, want, lerr);
    }
    return float4(gq.CommittedRayT() - want, gq.CommittedInstanceID() + gq.CommittedGeometryIndex() >= uint(stc.x + 0.5) ? 1.0 : 0.0, want, lerr);
  }
  float i = floor(pos.y) * 16.0 + floor(pos.x);
  float y = 0.95 - 1.5 * (i + 0.5) / 256.0; // (not down to the player's own feet)
  float a = 2.3999632 * i, rr = sqrt(saturate(1.0 - y * y));
  float3 wd = float3(rr * cos(a), y, rr * sin(a));
  float3 d = normalize(float3(dot(w2v[0].xyz, wd), dot(w2v[1].xyz, wd), dot(w2v[2].xyz, wd)));
  RayDesc r;
  r.Origin = float3(0.0, 0.0, 0.0);
  r.Direction = d;
  r.TMin = 120.0; // (beyond the player's own arms and gun)
  r.TMax = 1e6;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  PT_PROCEED(q);
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return float4(-1.0, 0.0, PfLum(PfSky(d, false)), 0.0);
  }
  PtHit h = PtSurface(r.Origin, d, q.CommittedRayT(), q.CommittedInstanceID() + q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), 0.002);
  float3 N = dot(h.N, d) > 0.0 ? -h.N : h.N;
  float3 o = h.P + N * (0.0005 * q.CommittedRayT() + 1.0);
  float light = 0.0;
  for (uint k = 0; k < uint(prm.w + 0.5); ++k)
  {
    float w;
    float4 lp;
    light += PfLum(PfDec(PfLight(k, h.P, N, w, lp)));
  }
  // (Sat 12 Dec, testing: pdz_pt_sun_chain_log_Sat12Dec) rimc.w = 100 + n: the sun ray's (n + 1)-th nearest piece (w) and its distance (y)
  float tmode = rimc.w > 99.5 ? 0.0 : rimc.w;
  float chain_d = 0.0;
  // (Sat 5 Dec) the sun: 0 = lit, 1 + the blocker's geometry = in its shadow, -1 = facing away
  float s = -1.0;
  if (dot(N, sun.xyz) > 0.0)
  {
    RayDesc r2;
    r2.Origin = o;
    r2.Direction = sun.xyz;
    r2.TMin = 0.0;
    r2.TMax = 1e5;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q2;
    q2.TraceRayInline(tlas, 0, 0xFF, r2);
    PT_PROCEED_FAR(q2, 30.0);
    s = q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1.0 + float(q2.CommittedInstanceID() + q2.CommittedGeometryIndex()) : 0.0;
    // (turn log 3, testing) the blocker's distance instead: 1 + cm
    s = q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT && tmode > 0.5 ? 1.0 + q2.CommittedRayT() : s;
    // (turn log 4) how near the blocker's hit is to its triangle's edge: 1 + 1e4 x the smallest barycentric
    float2 cb = q2.CommittedTriangleBarycentrics();
    s = q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT && tmode > 1.5 ? 1.0 + 1e4 * min(min(cb.x, cb.y), 1.0 - cb.x - cb.y) : s;
    // (turn log 5) the blocker's face against the ray: 1 + 1e4 x |cos|
    s = q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT && tmode > 2.5 ?
          1.0 + 1e4 * PtFacing(q2.CommittedInstanceID() + q2.CommittedGeometryIndex(), q2.CommittedPrimitiveIndex(), q2.CommittedObjectRayDirection()) : s;
    if (rimc.w > 99.5)
    {
      int want = int(rimc.w - 99.5);
      RayDesc r3 = r2;
      s = 0.0;
      [loop] for (int n = 0; n <= want; ++n)
      {
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q3;
        q3.TraceRayInline(tlas, 0, 0xFF, r3);
        PT_PROCEED_FAR(q3, 30.0);
        if (q3.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        {
          s = 0.0;
          chain_d = 0.0;
          break;
        }
        s = 1.0 + float(q3.CommittedInstanceID() + q3.CommittedGeometryIndex());
        chain_d = q3.CommittedRayT();
        r3.TMin = q3.CommittedRayT() + 0.5;
      }
    }
  }
  // (turn log 3+, testing) a surface of the per-frame scene: its distance + 1e5
  float pt_t = q.CommittedRayT() + (tmode > 0.5 && q.CommittedInstanceID() + q.CommittedGeometryIndex() >= uint(stc.x + 0.5) ? 1e5 : 0.0);
  // (turn log 7, testing) y: the surface's geometry instead of its colour
  return float4(pt_t, rimc.w > 99.5 ? chain_d : tmode > 5.5 ? float(q.CommittedInstanceID() + q.CommittedGeometryIndex()) : PfLum(h.albedo), light, s);
}
)HLSL";

// (part 5) Ray Reconstruction's picture back into Rare's scene buffer (its alpha stays Rare's). t_a Rare's scene, t_b the
// picture. rimc.x (testing): one of the guides instead.
const char kPfRrOut[] = R"HLSL(
// (Thu 10 Dec, pdz_pt_lamp_flicker_after_rr_Thu10Dec: t_e bound) Rare's lamp flicker, frame by frame. The lamps are traced at
// their steady strength (a lamp that changes every frame is averaged flat by any history); here, after Ray Reconstruction,
// the change: for each flickering lamp of the light grid's cell at this pixel's point (m2 = 1234.5, -777.25, 0, Rare's
// factor - 1), its own traced direct light at the point (PfLampOne: its shadow ray to a point of the flame) x (factor - 1),
// x the surface's diffuse colour (Ray Reconstruction's guide) x this frame's exposure (as PfDec(PfEnc(L) x) = L x PfDec(x)).
// (Wed 16 Dec) Rare's factor - 1 for lamp i (0 = it does not flicker): the signature in m2, or (wed.y bit 4,
// pdz_pt_flicker_every_lamp_Wed16Dec) ck.w = +-(2 + 0.4 x it)
// (Fri 25 Dec, pdz_pt_flicker_lanterns_only_Fri25Dec) the last PfFlickOf's lamp is a lantern's (m2.z 1: a lamp placed on its flame)
static bool pf_flick_lantern = false;
float PfFlickOf(uint i)
{
  float4 m2 = asfloat(lts.Load4(i * 128 + 96));
  pf_flick_lantern = false;
  if (m2.x == 1234.5 && m2.y == -777.25)
  {
    pf_flick_lantern = m2.z > 0.5;
    return m2.w;
  }
  if ((wed.y & 4u) == 0u)
  {
    return 0.0;
  }
  float cw = abs(asfloat(lts.Load(i * 128 + 124)));
  return cw > 1.5 && cw < 2.5 ? (cw - 2.0) * 2.5 : 0.0;
}
// (Tue 22 Dec night, T1 speed, pdz_pt_gun_test_once_Tue22Dec: rimc.y -2, or -6 with the steadied gun) IS THIS PIXEL THE GUN, ASKED
// ONCE A FRAME. PfGunPixel sends a ray from the eye for every pixel nearer than 70 cm, and this pass asked it for every pixel of
// the full-size picture up to 14 times (the flicker's own pixel and its share's 9 reads, the gun's lay-over's 4): standing at a
// door, a lock or a vehicle, with the whole screen nearer than 70 cm, that was 8 to 14 ms a frame. Now the answer is worked out
// once for each SCENE pixel (rimc.x -6 in main below; with the steadied gun its own pass's alpha holds it) and read here, from
// the scene pixel that holds the point: the pixel whose depth PfGunPixel reads. Off (rimc.y neither): asked every time, as before
bool PfGunPixelOnce(float2 uv)
{
  if (rimc.y > -1.5 || (rimc.y < -2.5 && rimc.y > -5.5))
  {
    return PfGunPixel(uv);
  }
  if (OffView(uv))
  {
    return false;
  }
  float2 sd;
  t_c.GetDimensions(sd.x, sd.y);
  return t_c.Load(int3(clamp(int2(floor(uv * sd)), int2(0, 0), int2(sd) - 1), 0)).a > 0.5;
}
float3 PfFlickerAfter(float2 su, float4 pos)
{
  // (Sun 13 Dec overnight, Fix 1: pdz_pt_near_cheap_Sun13Dec, rimc.z + 0.25) the gun test (a ray from the eye for every pixel nearer
  // than 70 cm) waits until a flickering lamp is known to reach this pixel's cell: where none does the change is nothing anyway,
  // so the picture is the same and the close-up pixels skip the ray (and the 25-tap share's rays)
  bool cheap = frac(rimc.z) > 0.1;
  if (any(su < 0.0) || any(su > 1.0) || (!cheap && PfGunPixelOnce(su)))
  {
    return float3(0.0, 0.0, 0.0);
  }
  if (ViewZ(su) < -1e6)
  {
    return float3(0.0, 0.0, 0.0);
  }
  bool steady = rimc.y < -4.5; // (with the steadied gun t_nrm holds the diffuse colour, t_d the normals)
  float4 tn = steady ? t_d.SampleLevel(s_pt, su, 0.0) : t_nrm.SampleLevel(s_pt, su, 0.0);
  float2 xy = tn.zy * 2.0 - 1.0;
  xy = tn.w > 0.25 ? -xy : xy;
  float3 N = float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
  float3 da = max(steady ? t_nrm.SampleLevel(s_pt, su, 0.0).rgb : t_d.SampleLevel(s_pt, su, 0.0).rgb, 0.0);
  if (dot(da, float3(1.0, 1.0, 1.0)) <= 1e-4)
  {
    return float3(0.0, 0.0, 0.0);
  }
  float3 P = ViewPos(su);
  float3 org = asfloat(lgrid.Load3(0)), inv = asfloat(lgrid.Load3(16));
  uint dx = lgrid.Load(12), dy = lgrid.Load(28), dz = lgrid.Load(32);
  float3 cf = (P - org) * inv;
  if (any(cf < 0.0) || cf.x >= float(dx) || cf.y >= float(dy) || cf.z >= float(dz))
  {
    return float3(0.0, 0.0, 0.0);
  }
  uint3 ci = uint3(cf);
  uint2 fc = lgrid.Load2(48 + ((ci.z * dy + ci.y) * dx + ci.x) * 8);
  // (Fri 25 Dec, pdz_pt_flicker_lists_Fri25Dec: wed.y bit 65536) THE FLICKERING LAMPS OF A CELL, LISTED ONCE. This pass asked every
  // lamp of the pixel's cell "do you flicker?" (a read of the lamp's record each), for every pixel of the full-size picture, up to
  // three times over: in the Nightclub, with dozens of lamps in a cell, 2.7 ms a frame while nothing flickered and 3 ms more on the
  // frames its lamps stepped (the swing that frame generation's hand-over could not follow: the club's "beat"). The lamps that
  // flicker this frame are known before the frame is drawn: behind the grid's cells a second table gives each cell the list of
  // only those (in the same order), and the loops below run over that list. The same lamps, the same sums, the same picture
  if ((wed.y & 65536u) != 0u)
  {
    fc = lgrid.Load2(48 + (dx * dy * dz + (ci.z * dy + ci.y) * dx + ci.x) * 8);
    if (fc.y == 0u)
    {
      return float3(0.0, 0.0, 0.0);
    }
  }
  if (cheap)
  {
    bool flick = false;
    [loop] for (uint k0 = 0; k0 < min(fc.y, 256u) && !flick; ++k0)
    {
      flick = PfFlickOf(lidx.Load((fc.x + k0) * 4)) != 0.0;
    }
    if (!flick || PfGunPixelOnce(su))
    {
      return float3(0.0, 0.0, 0.0);
    }
  }
  float3 o = P + N * (0.002 * abs(P.z) + 1.0);
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 4243u);
  // (Sun 13 Dec, pdz_pt_flicker_still_Sun13Dec: rimc.z) Rare's flicker is a strength: the same point of the flame every frame
  bool still = rimc.z > 0.5;
  uint ft = uint(frac(pad[0].w) * 128.0 + 0.5); // (testing, pdz_pt_flicker_test_Wed23Dec; bit 32: pdz_pt_flicker_flat_step_Wed23Dec off)
  // (Fri 25 Dec, pdz_pt_flicker_lanterns_only_Fri25Dec: ft bit 64) THE DEPTH-POINT STEP FOR LANTERNS ONLY. The 23 Dec step below was
  // measured on the Mansion's lanterns and doubled every other lamp's flicker too (the Subway's strip lights). With the bit, N and
  // o stay what they were for a lantern's lamp (the depth-point step) and No, oo are what every lamp had before 23 Dec (one point
  // of this pass's picture apart), used for every lamp that is not a lantern's. Without the bit, or with the step off, both are the same
  bool lan_only = (ft & 96u) == 64u;
  float3 No = N, oo = o;
  if (lan_only && rimc.z > 1.5 && (ft & 2u) == 0u)
  {
    float2 pxo = PxUv();
    float3 axo = ViewPos(su + float2(pxo.x, 0.0)) - P, bxo = P - ViewPos(su - float2(pxo.x, 0.0));
    float3 ayo = ViewPos(su + float2(0.0, pxo.y)) - P, byo = P - ViewPos(su - float2(0.0, pxo.y));
    float3 gxo = abs(axo.z) < abs(bxo.z) ? axo : bxo, gyo = abs(ayo.z) < abs(byo.z) ? ayo : byo;
    float3 ngo = cross(gxo, gyo);
    if (dot(ngo, ngo) > 1e-12)
    {
      ngo = normalize(ngo);
      No = dot(ngo, -P) < 0.0 ? -ngo : ngo;
      oo = P + No * (0.002 * abs(P.z) + 1.0);
    }
  }
  if (rimc.z > 1.5 && (ft & 2u) == 0u)
  {
    // (pdz_pt_flicker_flat_Sun13Dec) the surface's own shape: its normal from the depth (the nearer neighbour on each axis,
    // so an edge does not bend it), facing the eye
    float2 px = PxUv();
    if ((ft & 32u) == 0u)
    {
      // (Wed 23 Dec, T2 item C, pdz_pt_flicker_flat_step_Wed23Dec) the neighbours one point of the DEPTH picture away, not one
      // point of this pass's picture: after Ray Reconstruction this pass is larger than the depth it reads (3840 v 2432 across),
      // so one of the two neighbours on each axis was nearly always the same depth point, the nearer one was taken, and the
      // "shape" came out facing the camera whatever the wall did: the lamp's share was worked out for a surface that is not there
      uint dw, dh;
      t_dep.GetDimensions(dw, dh);
      px = max(px, 1.0 / (float2(float(dw), float(dh)) * scn.xy));
    }
    float3 ax = ViewPos(su + float2(px.x, 0.0)) - P, bx = P - ViewPos(su - float2(px.x, 0.0));
    float3 ay = ViewPos(su + float2(0.0, px.y)) - P, by = P - ViewPos(su - float2(0.0, px.y));
    float3 gx = abs(ax.z) < abs(bx.z) ? ax : bx, gy = abs(ay.z) < abs(by.z) ? ay : by;
    float3 ng = cross(gx, gy);
    if (dot(ng, ng) > 1e-12)
    {
      ng = normalize(ng);
      N = dot(ng, -P) < 0.0 ? -ng : ng;
      o = P + N * (0.002 * abs(P.z) + 1.0);
    }
  }
  float3 e = float3(0.0, 0.0, 0.0);
  // (Tue 15 Dec day, item 3b) tue.x bit 4, pdz_pt_flicker_lit_only_Tue15Dec: a lamp that gives no light here sends no ray (the
  // same picture). Bit 8, pdz_pt_flicker_scale_Tue15Dec (with the flicker share, rimc.z 3): no ray at all: the lamp's own
  // unshadowed light (Rare's lamps are unshadowed) is its share's upper part, the picture itself the limit (below)
  bool lit_only = PfTueBit(4u), scale = PfTueBit(8u) && rimc.z > 2.5;
  float kmax = 0.0; // (the largest change any lamp here asks for)
  [loop] for (uint k = 0; k < min(fc.y, 256u); ++k)
  {
    uint i = lidx.Load((fc.x + k) * 4);
    float fk = PfFlickOf(i);
    if (fk == 0.0)
    {
      continue;
    }
    bool lan = pf_flick_lantern || !lan_only; // (Fri 25 Dec: this lamp takes the depth-point step)
    if (lit_only || scale)
    {
      float w3;
      float4 lp3;
      float3 c3 = PfDec(PfLight(i, P, lan ? N : No, w3, lp3));
      if (!any(c3 > 0.0))
      {
        continue;
      }
      if (scale)
      {
        float kd3 = PfDec(float3(1.0 + fk, 1.0, 1.0)).x - 1.0;
        e += kd3 * c3;
        kmax = max(kmax, abs(kd3));
        continue;
      }
    }
    // (Thu 10 Dec, p38) Rare's factor is on its SCREEN value (Rare adds lamps as screen values); as light it is that factor
    // decoded like every Rare colour (PfDec: 1.75 -> 2.0 is x 1.29 light, not x 1.14), so the screen shows Rare's step
    // (the linear factor gave half of Rare's flicker: lantern glass 0.92 % v Rare's 2.04 % a shot)
    float kd = PfDec(float3(1.0 + fk, 1.0, 1.0)).x - 1.0;
    uint sk = PtHash(i * 7919u + 4243u);
    e += kd * (still ? PfLampOne(i, P, lan ? N : No, lan ? o : oo, sk).rgb : PfLampOne(i, P, lan ? N : No, lan ? o : oo, seed).rgb);
  }
  float x = t_e.Load(int3(0, 0, 0)).x;
  if ((lit_only || scale) && !any(e != 0.0))
  {
    return float3(0.0, 0.0, 0.0); // (no lamp changes anything here: the share's reads would be multiplied by nothing)
  }
  if (scale)
  {
    // (Tue 15 Dec day, item 3b, pdz_pt_flicker_scale_Tue15Dec) the share as below, over the same 13 pixels with 9 reads, from
    // the lamps' unshadowed light: the picture x (the lamps' change x the surface's colour around x the exposure) / (the
    // picture around), never more than the lamps' own factor (a share of 1: all of the picture's light is the lamp's). The
    // gun's pixels can only be among the neighbours of a near point (PfGunPixel's own 75 cm; the depth match drops the rest)
    float2 px8 = PxUv(), pu8 = size.zw;
    float2 uv8 = pos.xy * size.zw;
    bool near8 = P.z > -90.0;
    float3 cs8 = float3(0.0, 0.0, 0.0), ds8 = float3(0.0, 0.0, 0.0);
    float ws8 = 0.0;
    PF_GUN_LOOP for (int j8 = 0; j8 < 9; ++j8)
    {
      float2 o8 = float2(j8 % 3 - 1, j8 / 3 - 1) * 6.0;
      float2 st8 = su + o8 * px8;
      if (any(st8 < 0.0) || any(st8 > 1.0) || (near8 && PfGunPixelOnce(st8)))
      {
        continue;
      }
      if (abs(ViewZ(st8) - P.z) > 0.05 * abs(P.z) + 2.0)
      {
        continue;
      }
      ds8 += max(steady ? t_nrm.SampleLevel(s_pt, st8, 0.0).rgb : t_d.SampleLevel(s_pt, st8, 0.0).rgb, 0.0);
      cs8 += max(t_b.SampleLevel(s_pt, uv8 + o8 * pu8, 0.0).rgb, 0.0);
      ws8 += 1.0;
    }
    if (ws8 < 0.5)
    {
      return float3(0.0, 0.0, 0.0);
    }
    float lc8 = PfLum(cs8 / ws8);
    if ((wed.y & 2u) != 0u && lc8 > 1e-5)
    {
      // (Wed 16 Dec, pdz_pt_flicker_shadowed_Wed16Dec) the same sum with each lamp's shadow: a lamp flickers only what it lights. One ray to
      // the lamp's middle (the same every frame and for every pixel: no grain), and none for a lamp whose whole step is under half
      // a percent of the picture here (less than one step of an 8-bit screen)
      float3 ex8 = (ds8 / ws8) * PfDec(float3(1.0, 1.0, 1.0) * (x > 0.0 ? x : 1.0));
      e = float3(0.0, 0.0, 0.0);
      [loop] for (uint k8 = 0; k8 < min(fc.y, 256u); ++k8)
      {
        uint i8 = lidx.Load((fc.x + k8) * 4);
        float fk8 = PfFlickOf(i8);
        if (fk8 == 0.0)
        {
          continue;
        }
        float w8;
        float4 lp8;
        bool lan8 = pf_flick_lantern || !lan_only; // (Fri 25 Dec, as above)
        float3 c8 = PfDec(PfLight(i8, P, lan8 ? N : No, w8, lp8)) * (PfDec(float3(1.0 + fk8, 1.0, 1.0)).x - 1.0);
        if ((ft & 4u) == 0u && abs(PfLum(c8 * ex8)) < 0.005 * lc8)
        {
          continue;
        }
        e += c8 * ((ft & 1u) != 0u ? 1.0 : PfLampVisAt(i8, lan8 ? o : oo, lp8.xyz, sgi.y));
      }
    }
    float r8 = lc8 > 1e-5 ? PfLum(e * (ds8 / ws8) * PfDec(float3(1.0, 1.0, 1.0) * (x > 0.0 ? x : 1.0))) / lc8 : 0.0;
    if ((ft & 16u) != 0u)
    {
      float lc9 = PfLum(max(t_b.SampleLevel(s_pt, uv8, 0.0).rgb, 0.0));
      r8 = lc9 > 1e-5 ? PfLum(e * da * PfDec(float3(1.0, 1.0, 1.0) * (x > 0.0 ? x : 1.0))) / lc9 : 0.0;
    }
    return max(t_b.SampleLevel(s_pt, uv8, 0.0).rgb, 0.0) * ((ft & 8u) != 0u ? r8 : clamp(r8, -kmax, kmax));
  }
  if (rimc.z > 2.5)
  {
    // (Sun 13 Dec evening, pdz_pt_flicker_share_Sun13Dec: rimc.z 3) Rare's flicker steps a lamp's light, so every pixel the
    // lamp lights steps by the SAME factor (Rare's picture, one step: the wall brightens evenly, the relief keeps its shading).
    // Here the step is the picture itself x the lamp's share of the light, the share taken over a few pixels (the lamp's
    // traced light at this point x the surface's colour around it, over the picture around it, depth-matched), so the share
    // carries no bump or paint detail and the detail steps with the picture as in Rare's. Before: lamp light x the diffuse
    // guide was ADDED, which lit the relief (crevices brightened more than ridges: embossed)
    float2 px = PxUv(), pu = size.zw;
    float2 uv0 = pos.xy * size.zw;
    float zc = ViewZ(su);
    float3 cs = float3(0.0, 0.0, 0.0), ds = float3(0.0, 0.0, 0.0);
    float ws = 0.0;
    PF_GUN_LOOP for (int yy = -2; yy <= 2; ++yy)
    {
      PF_GUN_LOOP for (int xx = -2; xx <= 2; ++xx)
      {
        float2 o2 = float2(xx, yy) * 3.0; // (13 pixels across)
        float2 st = su + o2 * px;
        if (any(st < 0.0) || any(st > 1.0) || PfGunPixelOnce(st))
        {
          continue;
        }
        float z = ViewZ(st);
        if (abs(z - zc) > 0.05 * abs(zc) + 2.0)
        {
          continue;
        }
        float3 dt = max(steady ? t_nrm.SampleLevel(s_pt, st, 0.0).rgb : t_d.SampleLevel(s_pt, st, 0.0).rgb, 0.0);
        cs += max(t_b.SampleLevel(s_pt, uv0 + o2 * pu, 0.0).rgb, 0.0);
        ds += dt;
        ws += 1.0;
      }
    }
    float3 c0c = max(t_b.SampleLevel(s_pt, uv0, 0.0).rgb, 0.0);
    if (ws < 0.5)
    {
      return float3(0.0, 0.0, 0.0);
    }
    float lc = PfLum(cs / ws);
    float r = lc > 1e-5 ? PfLum(e * (ds / ws) * PfDec(float3(1.0, 1.0, 1.0) * (x > 0.0 ? x : 1.0))) / lc : 0.0;
    return c0c * r;
  }
  return e * da * PfDec(float3(1.0, 1.0, 1.0) * (x > 0.0 ? x : 1.0));
}
// (Tue 15 Dec day, item 3c, pdz_pt_laser_after_rr_Tue15Dec: tue.x bit 16) How much of the pixel at su (scene uv) a laser
// tripwire's line covers, for the eye's ray through it: the game's own line (its two ends in this frame's view, the lights'
// buffer after the effects' quads, as PfEffects reads them), one scene pixel wide (px_y: a scene pixel in scene uv), full
// within half a pixel of its middle and nothing 'reach' half pixels away (1.5: PfEffects' line). Hidden behind the scene
// (Rare's depth; the line itself may have written it) and left alone behind glass or water (Rare's final depth nearer than
// the beam: Rare blends those over its line). col: the beam's colour, a screen value as Rare draws it. su is where the
// pixel truly looks (the scene is drawn off its pixels by the jitter); dj: from there to the scene pixel that holds it
// (nothing for a scene pixel's own SceneUv, the jitter for a pixel of Ray Reconstruction's steady picture)
float PfLaserLine(float2 su, float2 dj, float px_y, float reach, out float3 col)
{
  col = float3(0.0, 0.0, 0.0);
  uint at = uint(prm.w + 0.5);
  float2 lz = asfloat(lts.Load2(at * 128 + 8));
  uint n = uint(lz.y + 0.5);
  if (n == 0u || any(su < 0.0) || any(su > 1.0) || OffView(su))
  {
    return 0.0;
  }
  float3 D = normalize(float3(-UvToNdc(su) * c0.xy, -1.0));
  float zs = ViewZ(su + dj), zf = FinZ(su + dj);
  float far = zs < -1e6 ? 1e9 : zs / D.z; // (how far along the ray the scene's surface is)
  float cov = 0.0;
  [loop] for (uint z = 0; z < min(n, 128u); ++z)
  {
    uint za = (uint(lz.x + 0.5) + z) * 128u;
    float3 A = asfloat(lts.Load3(za)), e = asfloat(lts.Load3(za + 16)) - A;
    float ee = dot(e, e), ed = dot(e, D), er = -dot(e, A), dr = -dot(D, A), den = max(ee - ed * ed, 1e-6);
    float u = saturate((er - ed * dr) / den), t = u * ed - dr;
    if (t <= 1.0 || t > far * 1.01 + 2.0)
    {
      continue;
    }
    float zb = D.z * t;
    if (zf > zb + 0.02 * abs(zb) + 2.0)
    {
      continue; // (a pane or the water in front of the beam here)
    }
    float k = saturate(reach - length(D * t - A - e * u) / max(abs(c0.y) * px_y * t, 1e-4));
    if (k > cov)
    {
      cov = k;
      col = asfloat(lts.Load3(za + 32));
    }
  }
  return cov;
}
float4 RMain(float4 pos)
{
  if (rimc.x < -5.5 && rimc.x > -6.5)
  {
    // (Tue 22 Dec night, T1 speed, pdz_pt_gun_test_once_Tue22Dec) the gun test for each scene pixel, once a frame: alpha 1 = the
    // gun or the hands (PfGunPixelOnce reads it)
    return float4(0.0, 0.0, 0.0, PfGunPixelOwn(SceneUv(pos), pos) ? 1.0 : 0.0);
  }
  if (rimc.x < -6.5 && rimc.x > -7.5)
  {
    // (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) the near answer for each scene pixel, once a frame, before the trace:
    // red 1 = the surface at this pixel's G-buffer depth is the world (PfNearOwn reads it)
    return float4(PfNearWorld(ViewPos(SceneUv(pos))) ? 1.0 : 0.0, 0.0, 0.0, 1.0);
  }
  float2 uv = pos.xy * size.zw;
  float a = t_a.SampleLevel(s_lin, uv, 0.0).a;
  float4 c = t_b.SampleLevel(s_pt, uv, 0.0);
  int v = int(floor(rimc.x + 0.5));
  if ((v == -1 || v == -3) && PfTueBit(16u) && tue.w < 1.5)
  {
    // (Tue 15 Dec day, item 3c) Ray Reconstruction's picture without the laser lines: a pixel within a pixel and a half of a
    // beam takes the mean of the pixels 4 away (left, right, above, below) that are clear of every beam (a line through
    // this pixel passes at least two of them by 2.8 pixels). The beam is drawn after Ray Reconstruction (v 0, below)
    float2 su16 = SceneUv(pos);
    float3 lc16;
    if (PfLaserLine(su16, float2(0.0, 0.0), PxUv().y, 3.0, lc16) > 0.0 && !PfGunPixel(su16))
    {
      float3 m16 = float3(0.0, 0.0, 0.0);
      float n16 = 0.0;
      PF_GUN_LOOP for (int j16 = 0; j16 < 4; ++j16)
      {
        float2 o16 = 4.0 * float2(j16 == 0 ? -1.0 : j16 == 1 ? 1.0 : 0.0, j16 == 2 ? -1.0 : j16 == 3 ? 1.0 : 0.0);
        float2 st16 = su16 + o16 * PxUv();
        float3 lt16;
        if (any(st16 < 0.0) || any(st16 > 1.0) || PfLaserLine(st16, float2(0.0, 0.0), PxUv().y, 3.0, lt16) > 0.0 || PfGunPixel(st16))
        {
          continue;
        }
        m16 += t_b.SampleLevel(s_pt, uv + o16 * size.zw, 0.0).rgb;
        n16 += 1.0;
      }
      c.rgb = n16 > 0.5 ? m16 / n16 : c.rgb;
    }
  }
  if (v == -3)
  {
    // (Sun 6 Dec, GHOST) Ray Reconstruction's picture without the gun: the world behind it, traced from the eye as a
    // reflection's ray is (the whole material, Rare's lights), times this frame's exposure (t_c, 1x1)
    float2 su = SceneUv(pos);
    if (PfGunPixel(su))
    {
      float2 ndc = UvToNdc(su);
      float3 d = normalize(float3(ndc * c0.xy * -1.0, -1.0));
      uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 7919u);
      float ft;
      pt_no_self = true;
      float3 L = PfRayLight(float3(0.0, 0.0, 0.0), d, seed, 2.0 * abs(c0.y) * PxUv().y, 4, 0xFFFFFFFFu, PfDepth(), 128u, 1e9, ft);
      pt_no_self = false;
      float x = t_c.Load(int3(0, 0, 0)).x;
      return float4(PfDec(PfEnc(max(L, 0.0)) * (x > 0.0 ? x : 1.0)), c.a);
    }
    return float4(PfDec(c.rgb), c.a);
  }
  if (v == -7)
  {
    // (Wed 9 Dec, TRACK B: pdz_pt_rr_particles_Wed09Dec) Ray Reconstruction's follow mask with Rare's see-through effects in it.
    // AMD FSR 2's automatic reactive mask (ffxFsr2ContextGenerateReactiveMask: both pictures tonemapped, the largest channel
    // difference x scale 1, below the threshold 0.2 nothing, at most 0.9): t_a this frame's picture, t_b the same picture
    // before Rare's see-through layers (the same traced reflections over it). A see-through surface that writes depth (glass,
    // water: Rare's final depth t_fin nearer than the G-buffer's) is no effect. t_c the follow guide (rimc.y: it holds values)
    int2 tc = int2(pos.xy);
    float3 a7 = max(t_a.Load(int3(tc, 0)).rgb, 0.0), b7 = max(t_b.Load(int3(tc, 0)).rgb, 0.0);
    // (Wed 9 Dec 08:45) both clipped at 1: the picture before see-through is copied from Rare's 8-bit resolve (0..1), the
    // picture after it is the HDR scene buffer, so every pixel above 1 (the traced sun's bright grains) read as 'an effect
    // here' (the mask was speckled over the whole lit room, dcfx1). An effect over a pixel already white cannot be seen anyway
    // (10:10) rimc.z: both are Rare's raster in the same units (the scene's resolve): FSR 2's own tonemap, c / (1 + max(c));
    // else (the two composites) clipped at 1 as before
    if (rimc.z > 0.5)
    {
      a7 = a7 / (1.0 + max(a7.r, max(a7.g, a7.b)));
      b7 = b7 / (1.0 + max(b7.r, max(b7.g, b7.b)));
    }
    else
    {
      a7 = saturate(a7);
      b7 = saturate(b7);
    }
    if (rimc.z > 1.5)
    {
      b7 = float3(0.0, 0.0, 0.0); // (13:20) t_a is Rare's effects alone, drawn over black
    }
    float3 d7 = abs(a7 - b7);
    float r7 = max(d7.r, max(d7.g, d7.b));
    // (testing, pdz_pt_rr_particles_show_Wed09Dec: rimc.w) 1 the difference x 4 before the threshold, 2 the picture before, 3 after
    int show7 = int(rimc.w + 0.5);
    if (show7 == 1)
    {
      return float4(saturate(4.0 * r7), 0.0, 0.0, 1.0);
    }
    if (show7 == 2 || show7 == 3)
    {
      float3 s7 = show7 == 2 ? b7 : a7;
      return float4(max(s7.r, max(s7.g, s7.b)), 0.0, 0.0, 1.0);
    }
    r7 = r7 < 0.2 ? 0.0 : min(r7, 0.9);
    float z0 = t_dep.Load(int3(tc, 0)), z1 = t_fin.Load(int3(tc, 0));
    if (r7 > 0.0 && z1 > z0 + 1e-4 && rimc.z < 1.5) // (the effects' own layer holds no glass or water)
    {
      r7 = 0.0; // (Rare's depth: larger is nearer; a forward surface wrote depth here)
    }
    if (r7 > 0.0 && PfTueBit(16u) && tue.w < 1.5)
    {
      // (Tue 15 Dec day, item 3c) the laser lines are not in Ray Reconstruction's picture any more: nothing to follow there
      // (following this frame's picture on the filled pixels would show their grain beside the line drawn afterwards)
      float3 l7;
      r7 = PfLaserLine(SceneUv(pos), float2(0.0, 0.0), PxUv().y, 3.0, l7) > 0.0 ? 0.0 : r7;
    }
    float f7 = rimc.y > 0.5 ? t_c.Load(int3(tc, 0)).x : 0.0;
    return float4(max(f7, r7), 0.0, 0.0, 1.0);
  }
  if (v == -5)
  {
    // (Mon 7 Dec, part 3, pdz_pt_gun_steady_Mon07Dec, THE GHOST GUN) the gun's own traced picture steadied on its own pixels
    // (scene size): a gun pixel takes last frame's value at the same pixel (the gun keeps its place on screen) if that pixel
    // was the gun too (alpha 1), and mixes in 3 % of this frame (about the last 66 frames). Not the gun: alpha 0, nothing kept. Light
    // is mixed as light (decoded); the picture pass encodes it again
    float2 sd;
    t_a.GetDimensions(sd.x, sd.y);
    int2 tc = int2(pos.xy);
    if (!PfGunPixel((float2(tc) + 0.5) / sd - jit.xy))
    {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
    // the light on the gun (this frame's picture over the gun's own diffuse colour, Ray Reconstruction's guide in t_c) averaged
    // over the gun's pixels in a 5 x 5 square and kept as light: the colour is put back when the gun is
    // laid over, so its texture stays sharp and the few bright samples are shared out (what Ray Reconstruction's spatial pass does)
    float3 x5[25];
    float3 m1 = float3(0.0, 0.0, 0.0);
    float n = 0.0;
    PF_GUN_LOOP for (int j = 0; j < 25; ++j)
    {
      int2 q = clamp(tc + int2(j % 5 - 2, j / 5 - 2), int2(0, 0), int2(sd) - 1);
      x5[j] = float3(-1.0, -1.0, -1.0);
      if (j == 12 || PfGunPixel((float2(q) + 0.5) / sd - jit.xy))
      {
        x5[j] = PfDec(max(t_a.Load(int3(q, 0)).rgb, 0.0)) / max(t_c.Load(int3(q, 0)).rgb, 0.04);
        m1 += x5[j];
        n += 1.0;
      }
    }
    // (a firefly filter, as Remix's on indirect light: no sample brighter than 16 x the square's mean; the rest kept whole.
    // 4 x threw away most of the light: on the hands a lit sample is rare and bright)
    float lm = 16.0 * PfLum(m1 / n) + 1e-4;
    float3 m2 = float3(0.0, 0.0, 0.0);
    [unroll] for (int j2 = 0; j2 < 25; ++j2)
    {
      m2 += x5[j2].x >= 0.0 ? x5[j2] * min(1.0, lm / max(PfLum(x5[j2]), 1e-6)) : float3(0.0, 0.0, 0.0);
    }
    float3 cur = m2 / n; // (light: the colour is put back when the gun is laid over, t_nrm there)
    float4 was = t_b.Load(int3(tc, 0));
    if (was.a < 0.5)
    {
      return float4(cur, 1.0); // (a new gun pixel)
    }
    // (no neighbourhood clamp on the history: the traced gun's light is a few bright samples among dark ones, and holding the
    // history inside this frame's neighbourhood threw those away: a darker gun than Ray Reconstruction's. A reload smears
    // inside the gun only. Only the light on the gun is held (its colour is this frame's), so a long memory does not smear its
    // shape: it lags only when the light round her changes)
    return float4(lerp(was.rgb, cur, 0.03), 1.0);
  }
  if (v < -1) { return t_b.SampleLevel(s_lin, uv, 0.0); } // (the water's reflection view, half the size: four texels' average)
  if (v < 0) { return float4(PfDec(c.rgb), c.a); } // one sample a pixel, as light (Ray Reconstruction averages it)
  if (v == 1) { return float4(c.rgb * 0.5 + 0.5, a); }
  if (v == 2 || v == 8) { return float4(0.5 + 0.02 * c.xy, 0.5, a); }
  if (v == 3) { return float4(saturate(c.xxx * 4.0), a); }
  if (v == 6) { return float4(saturate(c.xxx / 2000.0), a); }
  if (v == 7) { return float4(c.www, a); }
  if (v == 9) { return float4(0.5 + 0.02 * c.xy, 0.5, a); }
  if (v == 10) { return float4(c.xxx, a); }
  if (v == 11) { return float4(c.a < 0.5 ? float3(1.0, 1.0, 1.0) : 0.25 * c.rgb, a); } // (pdz_pt_noise_models_Tue08Dec) moving models white
  if (v == 0)
  {
    float2 fe;
    t_e.GetDimensions(fe.x, fe.y);
    if (fe.x > 0.5 || PfTueBit(512u))
    {
      c.rgb = max(c.rgb + PfFlickerAfter(SceneUv(pos), pos), 0.0); // (Thu 10 Dec) pdz_pt_lamp_flicker_after_rr_Thu10Dec
    }
  }
  if (v == 0 && PfTueBit(16u) && (tue.w < 0.5 || tue.w > 1.5))
  {
    // (Tue 15 Dec day, item 3c, pdz_pt_laser_after_rr_Tue15Dec) the laser lines over Ray Reconstruction's picture: this
    // frame's beams alone, so nothing of where a beam was is kept. One SCENE pixel wide as Rare draws them (t_a: the scene),
    // at this picture's own sharpness; under the gun (laid over below, or its own pixels left alone). This picture is steady
    // (Ray Reconstruction takes the jitter out): the pixel looks along SceneUv + the jitter, and its depth is the scene pixel there
    float2 sd16;
    t_a.GetDimensions(sd16.x, sd16.y);
    float2 su16 = SceneUv(pos) + jit.xy;
    float3 lc16;
    float k16 = PfLaserLine(su16, jit.xy, 1.0 / max(sd16.y, 1.0), 1.5, lc16);
    if (k16 > 0.0 && !PfGunPixel(su16))
    {
      c.rgb = lerp(c.rgb, tue.w > 1.5 ? float3(0.0, 1.0, 0.0) : PfDec(lc16), k16);
    }
  }
  if (v == 0 && PfGunOutRule())
  {
    // (Sun 6 Dec, GHOST) the gun and hands laid over Ray Reconstruction's picture: this frame's traced picture of them (t_a,
    // the scene's size), from the four scene pixels round this point (the scene is drawn off its pixels by the jitter),
    // weighted as a bilinear read and only where they show the gun: its edges as soft as the scene's pixels
    float2 sd;
    t_a.GetDimensions(sd.x, sd.y);
    float2 f = (uv + jit.xy) * sd - 0.5, b = floor(f);
    f -= b;
    float4 g = float4(0.0, 0.0, 0.0, 0.0);
    float cov = 0.0;
    PF_GUN_LOOP for (int i = 0; i < 4; ++i)
    {
      float2 o2 = float2(i & 1, i >> 1);
      float2 tc = clamp(b + o2, 0.0, sd - 1.0);
      float wgt = (o2.x > 0.5 ? f.x : 1.0 - f.x) * (o2.y > 0.5 ? f.y : 1.0 - f.y);
      if (wgt > 0.0 && PfGunPixelOnce((tc + 0.5) / sd - jit.xy))
      {
        // (Mon 7 Dec, part 3, pdz_pt_gun_steady_Mon07Dec: rimc.y -5) from the gun's steadied light (t_c) times its own diffuse
        // colour this frame (Ray Reconstruction's guide, in t_nrm's place here), encoded
        float4 gt = t_a.Load(int3(tc, 0));
        if (rimc.y < -4.5)
        {
          float4 st = t_c.Load(int3(tc, 0));
          gt.rgb = st.a > 0.5 ? PfEnc(st.rgb * max(t_nrm.Load(int3(tc, 0)).rgb, 0.04)) : gt.rgb; // (its light x this frame's colour)
        }
        g += wgt * gt;
        cov += wgt;
      }
    }
    float4 bg = float4(PfEnc(max(c.rgb, 0.0)), a);
    return cov > 0.0 ? lerp(bg, g / cov, cov) : bg;
  }
  return float4(v > 0 ? c.rgb : PfEnc(max(c.rgb, 0.0)), a);
}
// (Mon 21 Dec, snow job part 3) Ray Reconstruction's picture with the traced flakes in it: where a flake is in front of this
// pixel's surface the picture is the flake, in the traced light at its own place (PfSnowLight) x Rare's colour of it x this
// frame's exposure (t_c, 1x1), as the world behind the gun is made above
float4 main(float4 pos : SV_Position) : SV_Target
{
  float4 c = RMain(pos);
  int v = int(floor(rimc.x + 0.5));
  if (PfSnowOn() && (v == -1 || v == -3))
  {
    float2 su = SceneUv(pos);
    PfFlake f;
    float3 d;
    // (the guide pass, just before this one, found the pixels that show a flake: its mark in t_e, the reflecting guide's alpha;
    // only those pixels send the ray again here)
    if (t_e.Load(int3(int2(pos.xy), 0)).a < 0.75 && !OffView(su) && PfSnowAtPixel(su, f, d))
    {
      uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u + 4801u);
      float3 L = f.col * PfSnowLight(f, seed, (uint(rnd.w + 0.5) & 0x100000u) != 0u ? 1 : 0);
      float x = t_c.Load(int3(0, 0, 0)).x;
      c.rgb = PfDec(PfEnc(max(L, 0.0)) * (x > 0.0 ? x : 1.0));
      if (((uint(rnd.w + 0.5) >> 21) & 7u) == 1u)
      {
        c.rgb = f.col; // (testing: pdz_pt_snow_traced_view_Mon21Dec 1) unlit, as Rare draws his: to compare the sizes
      }
    }
  }
  return c;
}
)HLSL";

// (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) The NEE cache's update, once a frame before the trace: a pixel of its small
// target (size.xy) is a cell. ADAPTED FROM RTX REMIX's update_nee_cache.comp.slang (updateTriangleTask), MIT: the notice is
// with the NEE cache's section of kPfCommon. Remix runs it as a compute pass, 16 threads a cell with shared memory; here
// one pixel does its cell's whole list in order (the same steps, the same numbers):
//   1. the cell's kept runs fade by the learning rate (Remix: 0.02, at least one step);
//   2. this frame's finds (the cell's 32 task slots, emptied here) are added: to the run that holds the triangle, or as a
//      new one-triangle run; one find adds no more than the cell's largest amount (at least 100 steps);
//   3. (triangle exploration) runs of the same piece that lie close together and are small (together under a tenth of the
//      cell's light) are joined into one run, at most 31 triangles;
//   4. the 15 largest are kept; those over 1 % of the cell's light are the ones picked from (count, total).
const char kPfNeeUpdate[] = R"HLSL(
#define NEE_LIST 48
float4 main(float4 pos : SV_Position) : SV_Target
{
  uint cell = uint(pos.y) * uint(size.x + 0.5) + uint(pos.x);
  if (cell >= NEE_CELLS)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  uint base = cell * 128u, tb = cell * 256u;
  uint n = glows.Load(0), all_tris = glows.Load(4);
  bool clear = PfNeeBit(32u) || n == 0u;
  bool explore = !PfNeeBit(1u);
  uint ids[NEE_LIST], val[NEE_LIST];
  uint m = 0u, i, j;
  [loop] for (i = 0u; i < NEE_LIST; ++i)
  {
    ids[i] = 0u;
    val[i] = 0u;
  }
  // 1. what the cell kept, faded
  uint top = 0u;
  bool had = false;
  [loop] for (i = 0u; i < NEE_CANDIDATES; ++i)
  {
    uint2 e = nee_cell.Load2(base + 8u + i * 8u);
    had = had || e.y != 0u || e.x != 0u;
    if (clear || e.y == 0u || (e.x & NEE_ID_MASK) >= all_tris)
    {
      continue;
    }
    uint fade = max(uint(float(e.y) * 0.02), 1u);
    uint v = e.y > fade ? min(e.y - fade, 1u << 25) : 0u;
    if (v > 0u)
    {
      ids[m] = e.x;
      val[m] = v;
      top = max(top, v);
      ++m;
    }
  }
  uint kept = m;
  uint most = max(100u, top);
  // 2. this frame's finds
  bool found_any = false;
  [loop] for (i = 0u; i < NEE_TASKS; ++i)
  {
    uint2 t = nee_task.Load2(tb + i * 8u);
    if (t.x != 0u || t.y != 0u)
    {
      nee_task.Store2(tb + i * 8u, uint2(0u, 0u));
      found_any = true;
    }
    uint id = t.x & NEE_ID_MASK;
    if (clear || t.y == 0u || id >= all_tris)
    {
      continue;
    }
    uint v = min(most, t.y);
    bool found = false;
    [loop] for (j = 0u; j < kept; ++j)
    {
      uint first = ids[j] & NEE_ID_MASK, run = max(ids[j] >> 27, 1u);
      if (id >= first && id < first + run)
      {
        val[j] += v;
        found = true;
        break;
      }
    }
    if (!found && m < NEE_LIST)
    {
      ids[m] = id | (1u << 27);
      val[m] = v;
      ++m;
    }
  }
  if (m == 0u)
  {
    // nothing known, nothing found: an empty cell (written only if it held something)
    if (had || clear)
    {
      [loop] for (i = 0u; i < 16u; ++i)
      {
        nee_cell.Store2(base + i * 8u, uint2(0u, 0u));
      }
    }
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  // 3. neighbouring runs of one piece joined (Remix: the list in falling triangle order; a run is joined to the one above
  // it when the gap is small, the joined run stays under 31 triangles and their light together is under a tenth of the cell's)
  if (explore)
  {
    [loop] for (i = 0u; i + 1u < m; ++i)
    {
      uint best = i;
      [loop] for (j = i + 1u; j < m; ++j)
      {
        if ((ids[j] & NEE_ID_MASK) > (ids[best] & NEE_ID_MASK))
        {
          best = j;
        }
      }
      uint t0 = ids[i], t1 = val[i];
      ids[i] = ids[best];
      val[i] = val[best];
      ids[best] = t0;
      val[best] = t1;
    }
    uint total = 0u;
    [loop] for (i = 0u; i < m; ++i)
    {
      total += val[i];
    }
    uint most_joined = uint(float(total) * 0.1);
    int o_piece = -1, o_first = -1, o_run = 0, o_at = -1;
    uint o_val = 0u;
    [loop] for (i = 0u; i < m; ++i)
    {
      int n_first = int(ids[i] & NEE_ID_MASK), n_run = int(max(ids[i] >> 27, 1u));
      uint n_val = val[i];
      int n_piece = int(PfNeePieceOfId(uint(n_first)));
      int tris = int(glows.Load(16 + uint(n_piece) * 16 + 4));
      int gab = int(float(min(NEE_EXPLORE_MAX, int(NEE_EXPLORE_RATIO * float(tris)))) * 0.33) + 1; // (Remix: triangleExplorationAcceptRangeRatio 0.33)
      if (n_piece == o_piece && o_first < n_first + n_run + gab && o_first + o_run - n_first < int(NEE_RUN_MAX) && o_val + n_val < most_joined)
      {
        o_run = o_first + o_run - n_first;
        o_first = n_first;
        o_val += n_val;
        ids[o_at] = (uint(o_run) << 27) | uint(o_first);
        val[o_at] = o_val;
        ids[i] = 0u;
        val[i] = 0u;
      }
      else
      {
        o_piece = n_piece;
        o_first = n_first;
        o_run = n_run;
        o_at = int(i);
        o_val = n_val;
      }
    }
  }
  // 4. the largest first; 15 kept
  [loop] for (i = 0u; i < min(m, NEE_CANDIDATES); ++i)
  {
    uint best = i;
    [loop] for (j = i + 1u; j < m; ++j)
    {
      if (val[j] > val[best])
      {
        best = j;
      }
    }
    uint t0 = ids[i], t1 = val[i];
    ids[i] = ids[best];
    val[i] = val[best];
    ids[best] = t0;
    val[best] = t1;
  }
  uint keep = min(m, NEE_CANDIDATES);
  float sum = 0.0;
  [loop] for (i = 0u; i < keep; ++i)
  {
    sum += float(val[i]);
  }
  // Remix's finalizeTask: the runs with more than 1 % of the cell's light are picked from (they come first)
  uint count = 0u, total_kept = 0u;
  [loop] for (i = 0u; i < keep; ++i)
  {
    if (float(val[i]) > sum * 0.01 && count == i)
    {
      ++count;
      total_kept += val[i];
    }
  }
  nee_cell.Store2(base, uint2(count, total_kept));
  [loop] for (i = 0u; i < NEE_CANDIDATES; ++i)
  {
    bool on = i < keep && val[i] != 0u;
    uint name = explore ? ids[i] : ((ids[i] & NEE_ID_MASK) | (1u << 27));
    nee_cell.Store2(base + 8u + i * 8u, on ? uint2(name, val[i]) : uint2(0u, 0u));
  }
  return float4(0.0, 0.0, 0.0, 0.0);
}
)HLSL";
