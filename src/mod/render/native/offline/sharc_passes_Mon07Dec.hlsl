// (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA's SHaRC radiance cache: its two passes of our own. Compiled at
// build time by pt_dxil_Sun06Dec.py after the path tracing's shared text (kCommon + kPtCommon + kPfCommon, which includes
// sharc_glue_Mon07Dec.hlsli and through it NVIDIA's SharcCommon.h); the game carries the DXIL only.
//   main_update (SHARC_UPDATE = 1): a small target, a pixel of it one path a frame from a random point of its 5 x 5 block of the
//     picture (4 % of the picture's pixels, another point every frame). The path is the bounced light's own (PfIndirect): from
//     the surface seen, by chance over its hemisphere (one path in four along the mirror's way, so what reflections show gets
//     its entries too); at each surface met the cache is given that surface's colour x the sun and lamps on it, and SHaRC
//     hands the light back down the path's last vertices. The surface seen itself is not an entry (Rare's picture has it).
//   main_resolve: a pixel of its target one entry of the cache: this frame's sums into the kept light (NVIDIA's rule).
#if SHARC_UPDATE
float4 main_update(float4 pos : SV_Position) : SV_Target
{
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(shp.z) * 26699u + 40503u);
  float2 at = floor(pos.xy) + float2(PtRand(seed), PtRand(seed));
  float2 uv = SceneUv(float4(at, 0.0, 1.0));
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || P.z > PF_NEAR || !PfNearWorld(P))
  {
    return float4(0.0, 0.0, 0.0, 0.0); // (the sky, the first-person gun: no path)
  }
  float3 N = pad[0].y > 0.5 ? NormalFixed(uv, P) : NormalAt(uv);
  float3 V = normalize(P);
  P = PfStart(P, N);
  float3 o = PfSeen(P, P + N * PfLift(P.z));
  if (cg.w > 0.5)
  {
    pf_mask0 = 0.7 * t_c.SampleLevel(s_pt, uv, 0.0).y;
  }
  SharcParameters sp = PfShParams();
  SharcState st;
  SharcInit(st);
  float3 n = N;
  bool mirror0 = PtRand(seed) < 0.25 && dot(V, N) < -0.05;
  float paths = 0.0;
  // (Fri 11 Dec, features: SHaRC's colour) The dark Bridge rooms went red with the cache on (room 258: red / green 3.29 on,
  // 2.82 off; 259: 4.17 v 1.94). Tested and NOT the cause: Track C's rounding fix (3.50), the cache feeding itself without end
  // (NVIDIA's cache resampling off and every entry held to the path's own 4 bounces: 3.55 v 3.14), the path's firefly limit.
  // So the build compiles this pass with the resampling OFF (SHARC_ENABLE_CACHE_RESAMPLING=0) and an entry is filled by the
  // path tracing's OWN bounce: the first surface a path meets is the entry, and it keeps its colour x (its direct light + what
  // PfIndirect brings there with one bounce fewer). The cache then holds what the path it stands in for would have worked
  // out at that surface, by the same code, only averaged over frames
#if SHARC_ENABLE_CACHE_RESAMPLING
  const int kShEntries = 4, kShTail = 0;
#else
  const int kShEntries = 1, kShTail = 0;
#endif
  [loop] for (int k = 0; k < kShEntries + kShTail; ++k)
  {
    if (k >= kShEntries)
    {
      // the entries still owed light: the newest is owed all three surfaces, the one before it two (SharcState keeps the newest first)
      st.pathLength = min(st.pathLength, uint(kShEntries + kShTail - k));
    }
    float3 d = k == 0 && mirror0 ? reflect(V, N) : PfCosine(n, seed);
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
      SharcUpdateMiss(sp, st, PfSky(d, true));
      break;
    }
    uint gi = q.CommittedInstanceID() + q.CommittedGeometryIndex();
    // (Sat 12 Dec, PERFORMANCE: pdz_pt_cache_lite_Sat12Dec) an entry's surface: its colour, normals, flags and glow, as a bounce's
    // (no highlight, gloss or reflection maps: nothing here reads them); a glow card: its glow alone
    pt_lite = rf2.y > 2.5 ? ((mats.Load(gi * 96 + 4) & 256u) != 0u ? 2u : 1u) : 0u;
    PtHit h = PtSurface(o, d, q.CommittedRayT(), gi, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), 0.25);
    pt_lite = 0u;
    if (h.flags & 256u)
    {
      // one of Rare's glow cards: its picture is its light and the path ends on it (PfIndirect's rule)
      float3 card = !PfCardOnLamp(h.P) && !(PfGlowUnlitRule() && PfRareLitAt(h.P)) ? PfDec(h.emissive * sgi.w) : float3(0.0, 0.0, 0.0);
      SharcUpdateMiss(sp, st, card);
      break;
    }
    // a glowing surface's own light, by PfIndirect's rules (a listed piece's glow at the first surface met is the glow pick's:
    // it is left out there when the cache is asked, not here)
    // (step 4) a glow object's piece gives none: its light is the objects' pick at each surface (below)
    float3 glow = (h.flags & 16u) != 0u && !PfCardOnLamp(h.P) && !(PfGlowUnlitRule() && PfRareLitAt(h.P)) && (mats.Load(gi * 96 + 92) & 0x1000u) == 0u &&
                  !PfObjListed(gi)
                      ? PfDec(h.emissive * sgi.w) : float3(0.0, 0.0, 0.0);
    float3 alb = PfDec(h.albedo);
    float3 ho = h.Po + h.N * PfLiftHit(h.P.z);
    float3 sun_h = PfSun(h.P, h.N, ho, seed);
    // (Thu 10 Dec, TRACK C: pdz_pt_frosted_panes_Thu10Dec) a frosted pane: the moon / sun on its other side shines through it
    if ((uint(rf2.z + 0.5) & 4096u) != 0u && (h.flags & 0x10000010u) == 0x10000000u)
    {
      sun_h += PfSun(h.P, -h.N, h.Po - h.N * PfLiftHit(h.P.z), seed) + PfPaneSky(h.Po - h.N * PfLiftHit(h.P.z), h.N, seed);
    }
    pf_bounce_hit = true; // (Thu 10 Dec, pdz_pt_lamp_fitting_once_Thu10Dec) the cache holds bounced light: a lamp's own fitting gives none
    float3 lamps_h = PfLocal(h.P, h.N, ho, seed, 1);
    pf_bounce_hit = false;
    float3 direct = alb * (sun_h + lamps_h + PfGlowObj(h.P, h.N, ho, seed, 2));
    if (PfShTest() != 0 && PfShTest() != 3)
    {
      // (testing: pdz_pt_sharc_test_Fri11Dec) one source alone (PfIndirect below keeps the same one)
      direct = alb * ((PfShSrcIs(3) ? sun_h : float3(0.0, 0.0, 0.0)) + (PfShSrcIs(4) ? lamps_h : float3(0.0, 0.0, 0.0)));
      glow = float3(0.0, 0.0, 0.0);
    }
#if !SHARC_ENABLE_CACHE_RESAMPLING
    {
      // the bounced light on the entry: the path tracing's own bounce from here, one bounce fewer than a picture's path has
      // (PfIndirect's result carries the indirect light's strength, pad[0].x: taken out, the path asking puts it in once)
      int more = clamp(int(rimc.y + 0.5), 1, 4) - 1;
      if (more > 0)
      {
        direct += alb * PfIndirect(h.P, h.N, ho, seed, more, 0.25) / max(pad[0].x, 1e-4);
      }
    }
#endif
    if (PfShTest() == 1)
    {
      direct = float3(0.05, 0.05, 0.05); // (testing) a fixed grey for every surface: what comes back shows the keeping alone
    }
    SharcHitData hd;
    hd.positionWorld = PfShWorld(h.P);
    hd.normalWorld = PfShWorldDir(PfKeyN(h)); // (Tue 8 Dec: pdz_pt_sharc_key_normal_Tue08Dec)
    hd.emissive = glow;
    // (Fri 11 Dec, TRACK C: pdz_pt_sharc_demod_Fri11Dec) the voxel keeps direct / alb (the arriving light) and the throughput
    // alb below is divided by the same colour: the bounced light is kept as it arrives too. Off: 1, the sums as before
    hd.materialDemodulation = PfShDemod(alb);
    paths = 1.0;
    if (k >= kShEntries)
    {
      SharcUpdateMiss(sp, st, direct + glow); // (its light down the path, to the entries still owed it; no entry here)
    }
    else if (!SharcUpdateHit(sp, st, hd, direct, PtRand(seed)))
    {
      break;
    }
    SharcSetThroughput(st, alb);
    n = h.N;
    o = ho;
  }
  return float4(paths, 0.0, 0.0, 0.0);
}
#else
float4 main_resolve(float4 pos : SV_Position) : SV_Target
{
  SharcParameters sp = PfShParams();
  SharcResolveParameters rp;
  rp.cameraPositionPrev = shq.xyz;
  rp.accumulationFrameNum = uint(shq.w);
  rp.responsiveFrameNum = uint(shq.w);
  rp.staleFrameNumMax = 64u;
  rp.frameIndex = uint(shp.z);
  SharcResolveEntry(uint(pos.y) * uint(size.x) + uint(pos.x), sp, rp);
  return float4(0.0, 0.0, 0.0, 0.0);
}
#endif
