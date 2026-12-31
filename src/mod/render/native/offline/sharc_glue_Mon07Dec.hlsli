// (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA's SHaRC radiance cache for the path tracing, as Cyberpunk and
// NVIDIA's own samples use it: a hash grid in world space (voxels that grow with the distance to the camera) that keeps, per
// voxel, the light a surface there sends back (its colour x the sun, the lamps and the bounced light on it), averaged over
// frames. A few paths a frame fill it (the update pass, sharc_passes_Mon07Dec.hlsl); the picture's own paths and its rough
// reflections END in it instead of going on bounce after bounce.
//
// This file is ours: it is the join between the path tracing's shared text (kPfCommon, which includes it when PDZ_SHARC is
// defined) and NVIDIA's shader headers (SharcCommon.h, taken from PDZ_SHARC_SDK at build time, never part of this repository).
// Programs that include it are compiled at build time by pt_dxil_Sun06Dec.py; the game carries their DXIL only.
// They need -enable-16bit-types and shader model 6.6 (64-bit atomics for the hash keys).
#ifndef PDZ_SHARC_GLUE_Mon07Dec
#define PDZ_SHARC_GLUE_Mon07Dec
#ifndef SHARC_UPDATE
#define SHARC_UPDATE 0
#endif
#if SHARC_UPDATE
#define SHARC_QUERY 0
#else
#define SHARC_QUERY 1
#endif
// the light a glowing surface sends by itself is kept out of its voxel and handed in when the cache is asked: the path
// tracing's own rules say when a glow counts (a piece that is a listed light already, a bulb on its lamp)
#define SHARC_SEPARATE_EMISSIVE 1
// (Fri 11 Dec, TRACK C: pdz_pt_sharc_demod_Fri11Dec) NVIDIA's material demodulation, compiled in, used only with the switch
// (shc.w 2): a voxel keeps the light ARRIVING there (sent back / the surface's colour) and the colour is put back when it is
// read. The switch off hands every surface the colour 1: exactly the sums as before. Why: SHaRC sums each sample as a whole
// number of 1 / radianceScale steps, ROUNDED DOWN (SharcAddVoxelData: uint3(value * weight * scale)). Light that has come off
// orange sandstone has small green and tiny blue parts; in a dark room they were rounded away while the red survived, and as
// the cache feeds itself (each frame one bounce more) the loss compounded: the dark rooms went red. Kept as arriving light,
// green / blue are larger by 1 / the colour's green / blue (about 2.4x / 9x on Bridge's sandstone) when they are rounded
#define SHARC_MATERIAL_DEMODULATION 1
#define HASH_GRID_ENABLE_64_BIT_ATOMICS 1
#include "SharcCommon.h"

RWStructuredBuffer<uint64_t> sh_hash : register(u7);             // the hash grid's keys
RWStructuredBuffer<SharcAccumulationData> sh_acc : register(u8); // this frame's sums (the update writes, the resolve empties)
RWStructuredBuffer<SharcPackedData> sh_res : register(u9);       // the light kept per voxel

// view space -> world (w2v's rows are a turn and a move; the lab's x sign with it)
float3 PfShWorldDir(float3 v) { return w2v[0].xyz * v.x + w2v[1].xyz * v.y + w2v[2].xyz * v.z; }
float3 PfShWorld(float3 p) { return PfShWorldDir(p - float3(w2v[0].w, w2v[1].w, w2v[2].w)); }
// shc: xyz the MAIN camera's world position (the same for every pass: the voxels' sizes hang on it), w 1 = the cache is on
// shp: x the voxels' scale (NVIDIA's sceneScale), y the radiance scale, z the frame number, w the entries
SharcParameters PfShParams()
{
  SharcParameters sp;
  sp.hashGridParameters.cameraPosition = shc.xyz;
  sp.hashGridParameters.logarithmBase = SHARC_GRID_LOGARITHM_BASE;
  sp.hashGridParameters.sceneScale = shp.x;
  sp.hashGridParameters.levelBias = SHARC_GRID_LEVEL_BIAS;
  sp.hashGridData.capacity = uint(shp.w);
  sp.hashGridData.hashEntriesBuffer = sh_hash;
  sp.radianceScale = shp.y;
  sp.accumulationBuffer = sh_acc;
  sp.resolvedBuffer = sh_res;
  return sp;
}
// how big the cache's voxel is at a point (view space), cm
float PfShVoxel(float3 P)
{
  HashGridParameters gp = PfShParams().hashGridParameters;
  return HashGridGetVoxelSize(HashGridGetLevel(PfShWorld(P), gp), gp);
}
bool PfCacheOn() { return shc.w > 0.5; }
// (Fri 11 Dec, features, TESTING: pdz_pt_sharc_test_Fri11Dec, shc.w 10 + its number) where the cache's extra light comes from:
// 1 = the cache is given a fixed grey 0.05 for every surface, 2 = the path takes that grey itself (the cache not asked),
// 3 = the cache is filled but never asked, 4 / 5 / 6 = the sky / the sun / the lamps alone THROUGH the cache, 7 / 8 / 9 = the
// same three alone with the cache not asked. 0 = no test
int PfShTest() { return shc.w > 10.5 ? int(shc.w + 0.5) - 10 : 0; }
// (Sat 12 Dec, PERFORMANCE: pdz_pt_cache_lite_Sat12Dec) the cache may be asked before the surface's material is known: only in a
// program that asks it, and not with the colour division (PfShDemod needs the surface's colour)
#if SHARC_QUERY
bool PfShPlain() { return !(shc.w > 1.5 && shc.w < 2.5); }
#else
bool PfShPlain() { return false; }
#endif
// (Fri 11 Dec, TRACK C) the colour the cache divides out / puts back at a surface (its light-space colour, PfDec'd): 1 with
// the switch off. A colour of nearly 0 is held at 0.001 (NVIDIA: > 0); what it sends back is still its own colour x the light
float3 PfShDemod(float3 alb) { return shc.w > 1.5 && shc.w < 2.5 ? max(alb, float3(0.001, 0.001, 0.001)) : float3(1.0, 1.0, 1.0); }
// The light the surface at P (normal N, view space) sends back, from the cache: its colour x the light on it, plus `glow` (its
// own glow as the caller's rules count it). t: how far the ray came. A ray shorter than the voxel there is not answered (NVIDIA's
// rule: the voxel's mean would leak round corners; the length is compared with 1 to 2 voxels, by chance, so no line shows).
// False: nothing kept there yet (the path goes on as it always did). alb: the surface's colour (PfDec(h.albedo)), used only
// with pdz_pt_sharc_demod_Fri11Dec
bool PfCacheGet(float3 P, float3 N, float t, float3 glow, float3 alb, inout uint seed, out float3 R)
{
  R = float3(0.0, 0.0, 0.0);
#if SHARC_QUERY
  if (!PfCacheOn())
  {
    return false;
  }
  SharcParameters sp = PfShParams();
  SharcHitData hd;
  hd.positionWorld = PfShWorld(P);
  hd.normalWorld = PfShWorldDir(N);
  hd.emissive = glow;
  hd.materialDemodulation = PfShDemod(alb);
  float voxel = HashGridGetVoxelSize(HashGridGetLevel(hd.positionWorld, sp.hashGridParameters), sp.hashGridParameters);
  if (t < voxel * (1.0 + PtRand(seed)))
  {
    return false;
  }
  return SharcGetCachedRadiance(sp, hd, R, false);
#else
  return false;
#endif
}
// (testing: view 26) the same question with its reason: 0 = the cache is off, 1 = no entry for this place, 2 = an entry with
// no samples yet, 3 = R is the kept light
int PfCacheLook(float3 P, float3 N, out float3 R)
{
  R = float3(0.0, 0.0, 0.0);
#if SHARC_QUERY
  if (!PfCacheOn())
  {
    return 0;
  }
  SharcParameters sp = PfShParams();
  SharcHitData hd;
  hd.positionWorld = PfShWorld(P);
  hd.normalWorld = PfShWorldDir(N);
  hd.emissive = float3(0.0, 0.0, 0.0);
  hd.materialDemodulation = float3(1.0, 1.0, 1.0); // (view 26: the kept light as it is stored)
  HashGridKey key = HashGridComputeSpatialHash(hd.positionWorld, hd.normalWorld, sp.hashGridParameters);
  HashGridIndex index;
  uint base = HashGridGetBaseSlot(key, sp.hashGridData.capacity);
  uint off;
  if (!HashGridFind(sp.hashGridData, key, base, HASH_GRID_HASH_MAP_BUCKET_SIZE, index, off))
  {
    return 1;
  }
  return SharcGetCachedRadianceFromHash(sp, hd, key, R, false) ? 3 : 2;
#else
  return 0;
#endif
}
#endif
