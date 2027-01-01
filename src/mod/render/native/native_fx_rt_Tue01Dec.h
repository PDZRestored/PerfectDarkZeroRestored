// Native renderer: the effects lab's ray-traced part (Tue 1 Dec 2026). OFF unless one of the RT switches
// (pdz_fx_rt_reflections_Tue01Dec, pdz_fx_rt_local_shadows_Tue01Dec, pdz_fx_rtao_Tue01Dec, pdz_fx_cg90_Tue01Dec) is on
// AT START: the capture needs stream output in the game's root signature, which is latched when the root signature is
// made (switching on later is refused, with one log line). native_fx_rt_Tue01Dec.cpp.
//
// Scene (reusing the parked RT prototype's capture, rt-shadows2-Mon16Nov ce04c3b): every opaque draw of the main view
// that writes depth before Rare's sun / ambient draw (the G-buffer pass, characters included) is issued a second time
// with a stream-output pipeline (same vertex shader, no rasteriser): the GPU writes each triangle's clip position into
// one buffer. Skinning and every vertex animation come for free. At the sun / ambient draw a compute pass turns the
// clip positions into Rare's view space (the light passes' own space: z = c0.w / (d + c0.z), x / y from c0.xy, x
// against the screen's u), and one bottom-level structure (a geometry per draw, fast build, every frame, the driver's
// size checked every frame) and a one-instance top level are built. Limits: what Rare's culling left out of the main
// view (behind the camera, far away) is not in the scene; alpha-tested foliage is opaque.
#pragma once

#include <cstdint>
#include <unordered_set>
#include <vector>
#include <d3d12.h>

namespace pdz::native
{
  class NativeDevice;
  class RecList;
  struct NativeShader;
} // namespace pdz::native

namespace pdz::native::pt
{
  struct ViewMatrix;
}
namespace pdz::native::fxrt
{
  // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) true once this start draws THE FIXED SET of the five large path tracing
  // programs (the switches of native_pt_fixed_switches_Fri01Jan.h built in): those switches then do nothing in F4
  bool FixedSetInUse();
  // (styles fix, Tue 1 Dec) the view x sign of the lab's maths (pdz_fx_view_x_sign_Tue01Dec): +1 or -1.
  float ViewXSign();
  // (styles) a view for t7 of the next Trace only (the reflect pass's object ids).
  void SetExtraSrv(D3D12_CPU_DESCRIPTOR_HANDLE h);
  // One of the RT switches was on when this was first asked (the root signature asks it once, at its creation).
  bool AtStart();
  // (Tue 15 Dec, item 6: pdz_pt_shader_cache_Tue15Dec) once, when the renderer starts (PipelineCache::Init, after the root
  // signature asked AtStart): with full path tracing on, every program of the passes is read from the disk cache or compiled
  // on worker threads while the menus show, instead of on the render thread at the first frame of a level (72 s)
  void PrewarmShaders();
  // (Fri 18 Dec, item A: pdz_pt_start_bar_Fri18Dec) programs still being compiled: the start waits behind the loading bar
  void WaitProgramsBar();
  void PrewarmPipelines(NativeDevice &dev); // (Wed 16 Dec, A1: pdz_pt_ready_first_Wed16Dec)
  // An RT switch is on now, it was on at start, and the GPU has DXR 1.1 (logged once when not).
  bool Active(NativeDevice &dev);
  // After a main-view opaque draw that writes depth was recorded (before the sun / ambient draw): the same draw again
  // into the capture buffer. True: the list's pipeline changed (the caller forgets its last pipeline).
  // (Wed 2 Dec) geo_key: the draw's geometry key and uv_interp the mesh-UV interpolator (path tracing,
  // native_pt_Wed02Dec.h).
  extern uint32_t g_capture_sequence; // (Tue 15 Dec night, 3.1) the record being captured now: its place among the frame's camera notes
  extern uint32_t g_census_caller; // (Sat 5 Dec, testing) the guest caller of the draw being captured, for the frame census
  // (Sat 19 Dec night, A1) the world box of a level part kept while Rare does not draw it (by its geometry key, once)
  bool NamedBoxWanted(uint64_t key);
  void NoteNamedBox(uint64_t key, const float lo[3], const float hi[3]);
  bool CaptureDraw(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology,
                   uint32_t topology_type, uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count,
                   int32_t base_vertex, const float *ndc_scale, const float *ndc_offset, uint64_t geo_key = 0,
                   uint32_t uv_interp = 0, uint32_t marks = 0, uint32_t pt_info = 0);
  // (Thu 3 Dec, day) before Build: Rare's world-to-view matrix of this frame's light pre-pass (the static level
  // scene's instances and the passes' world positions).
  // (Fri 4 Dec, part 4) a piece of the level only Rare's shadow map has
  // (Sat 5 Dec, evening) the traced scene's second per-vertex slot: the material pass's draw of a piece, issued once more
  // for the texture coordinate `interp` alone; SecondBase: the piece's place in that buffer + 1 (0 = none)
  bool CaptureSecond(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology, uint32_t topology_type,
                     uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count, int32_t base_vertex, uint64_t key, uint32_t interp,
                     bool every_frame);
  uint32_t SecondBase(uint64_t key);
  bool SceneBuilt();
  bool CaptureCaster(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology, uint32_t topology_type,
                     uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count, int32_t base_vertex, const float *ndc_scale,
                     const float *ndc_offset, uint64_t key, const uint8_t *matrix_be, uint32_t map_w);
  // (Sat 5 Dec) a shadow-only piece's geometry key (as the traced scene keys it): the distance along a sun ray inside which
  // Rare's shadow map cannot tell it from the surface it lies on (its texels' size there); < 0: not a shadow-only piece
  float CasterNear(uint64_t key);
  void SetView(NativeDevice &dev, const pt::ViewMatrix &v);
  // (day, testing) a hit's geometry number -> its key (0 = none) and whether it is one of the static level scene's
  uint64_t GeometryKeyOf(uint32_t gi, bool *is_static);
  // (Fri 11 Dec, TRACK B) a geometry's model object in the last scene's order: pool slot + 1 | epoch << 16 (0 = none)
  uint32_t GeometrySlotOf(uint32_t gi);
  // (Sat 5 Dec, testing) this frame's geometry keys in the traced scene's order, and how many of them are the static scene's
  void FrameKeys(std::vector<uint64_t> &keys, uint32_t &statics);
  // (Sat 5 Dec, testing) a key's vertex program and model, as the frame census met it (false: not met)
  bool CensusOf(uint64_t key, uint64_t &vs, uint32_t &model);
  // (day) Rare's fog for the passes that follow a ray: saturate(distance x scale + offset) towards the colour (linear)
  void SetFog(float scale, float offset, const float colour_linear[3]);
  bool StaticInFrame(); // this frame's scene holds the static level scene
  uint32_t StaticSkipped();
  // At the sun / ambient draw: the conversion and the build. True: the scene is ready this frame.
  bool Build(NativeDevice &dev, const float c0[4]);
  bool Ready(NativeDevice &dev);
  // (Sat 5 Dec, night) the inset view (pdz_pt_inset_Sat05Dec): a top level of its own for the inset's camera, while traced
  bool BeginInsetView(NativeDevice &dev, const pt::ViewMatrix &v);
  void EndInsetView();
  uint64_t InsetBuilds();
  // (Sun 6 Dec) the camera's part of the scene in scene uv (a letterboxed picture's viewport); 0 0 1 1 = all of it
  void SetViewportUv(float x, float y, float w, float h);
  void SetLastViewportUv(const float v[4]); // (Sat 19 Dec night) the last picture's
  // (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) the near answer worked out once this frame (a null handle: none): every
  // main-view pass of its size drawn after this may read it at t27; NearOnceReads: how many did since the last call (testing)
  void SetNearOnce(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE srv, uint32_t w, uint32_t h);
  uint32_t NearOnceReads();
  void ViewportUv(float out[4]);
  bool Letterboxed(); // (Sun 6 Dec) this frame's main view is letterboxed (its viewport uv is not 0 0 1 1)
  void SetViewportBase(uint32_t w, uint32_t h); // (Sun 6 Dec) the size (Rare's pixels) of the picture the viewport is a part of
  bool IsViewportBase(uint32_t w, uint32_t h);
  // (Step 4) this frame kept the last frame's vertices (pdz_pt_realtime_Wed02Dec)
  bool ReprojectReady(NativeDevice &dev);
  // Draws captured, triangles in the scene (this frame).
  uint32_t Geometries();
  uint32_t Triangles();
  // (Sat 5 Dec) what is in this frame's traced scene: [0] batches of the level, [1] kept objects, [2] shadow-only pieces,
  // [3] moving pieces (gathered this frame), [4] their triangles
  void SceneCounts(uint32_t out[6]);

  // The ray-traced passes (DXIL, inline ray queries). Each draws one full-screen triangle (or the scissor) into `out`
  // (its RTV, size w x h) with its own root signature; the caller marks the list state changed after. The textures are
  // staging SRVs in the light-buffer layout. Constants: 16 float4 (see the .cpp's cbuffer).
  // (Sun 6 Dec) a geometry's triangles in this frame's tables (the static scene's first); 0 = unknown
  uint32_t GeometryTriangles(uint32_t gi);
  uint32_t KeptObjectTriangles(uint32_t gi); // (Fri 18 Dec night, item D2) of a piece of a kept model object; 0 = not one
  uint32_t StaticGeometryCount(); // (Sun 6 Dec) this frame's static level scene's geometries (first in the tables)
  // (Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec) Rare's live snow flakes in this frame's traced scene: the piece's
  // key in the per-geometry tables (its material: Rare's flake picture's colour), and how many flakes are in (0 = none)
  constexpr uint64_t kSnowKey = 0x534E4F57464C4B31ull;
  uint32_t SnowInScene();
  // (Mon 7 Dec, TRACK B, step 4) the static scene's generation (another level: another number), and its vertices of n
  // geometries copied one after another into a read-back buffer (20 bytes a vertex; first_out: each one's first vertex there)
  uint32_t StaticGeneration();
  bool CopyStaticVertices(NativeDevice &dev, const uint32_t *gis, const uint32_t *tris, uint32_t n, ID3D12Resource *to, uint32_t *first_out);
  // the next passes read this glow objects' buffer whatever the frame's tables say (the calibration's pass); 0 = as the tables say
  void SetGlowObjectsOverride(D3D12_GPU_VIRTUAL_ADDRESS va);
  enum class Pass : uint32_t
  {
    kAo = 0,      // R8G8: r = traced AO (4 short rays), g = the input's g (contact light)
    kLight = 1,   // R8: visibility of one local light (one ray to it)
    kReflect = 2, // the back buffer: mirror rays on glossy pixels
    // (Wed 2 Dec) path tracing (native_pt_Wed02Dec.h): srvs up to 6 (t1..t4, t11, t12)
    kPtDebug = 3,    // the back buffer: the hit surfaces' debug views
    kPtBounce = 4,   // RGBA16F half size: the bounce (a = view z)
    kPtTemporal = 5, // RGBA16F half size: the bounce over frames (a = frames)
    kPtSpatial = 6,  // RGBA16F half size: one a-trous step
    kPtUpsample = 7, // RGBA16F, the light pass's size: the bounce times its strength
    kPtTemporalRt = 8, // (Step 4) as kPtTemporal, the history reprojected through the scene's last-frame vertices
    kPtPhoto = 9,      // (Step 3) RGBA32F, the light pass's size: Rare's whole diffuse light path traced, accumulated
    kPtLights = 10,    // (add-on) R8G8B8A8, one pixel a light: fixture, glow, fill
    // (Thu 3 Dec) full path tracing (native_pt_full_Thu03Dec.inc.h)
    kPfTrace = 11,     // RGBA16F: Rare's whole diffuse light, one path a pixel (a = view z)
    kPfTemporal = 12,  // RGBA16F: over frames, reprojected (a = frames)
    kPfAtrous = 13,    // RGBA16F: one a-trous step
    kPfReflect = 14,   // RGBA16F: glossy reflections (a = view z)
    kPfComposite = 15, // the back buffer: the reflection over the picture
    kPfProbe = 16,     // (day) RGBA32F 8x4: the proof log's eight followed points
    kPrTemporal = 17,  // (day) RGBA16F: the reflections over frames (a = frames)
    kPfMirror = 18,    // (part 2) RGBA8: Rare's planar reflection view, traced (display values)
    kPfMeter = 19,     // (Fri 4 Dec) RGBA16F 1x1: the exposure (the traced light held at Rare's level)
    kPfExpose = 20,    // (Fri 4 Dec) RGBA16F: the traced light times the exposure
    kPfGlass = 21,     // (part 4) RGBA16F: what Rare's glass reflects (a = its opacity)
    kPfGuide = 22,     // (part 5) six targets (SetTargets): Ray Reconstruction's guides
    kPfRrOut = 23,     // (part 5) Ray Reconstruction's picture into Rare's scene buffer
    kPfWater = 25,     // (part 5) RGBA16F: what each pixel of Rare's water reflects (its normals and depth in t_d)
    kPfTurn = 26,      // (Sat 5 Dec) RGBA32F 16x16: the turn log's fixed directions
    kPfSoft = 24,      // (part 5) R16F, a texel a texture of the frame: how soft Rare painted it (radians of a reflection)
    // (Sun 6 Dec) NVIDIA RTXDI's passes (offline/rtxdi_passes_Sun06Dec.hlsl; builds with PDZ_RTXDI_SDK only), before the
    // trace: RGBA16F targets (only the shade pass's is a picture: the direct light), the tiles' a kRxTiles x 1 target
    kRxRis = 27,
    kRxInitial = 28,
    kRxTemporal = 29,
    kRxSpatial = 30,
    kRxShade = 31,
    // (Mon 7 Dec, part 6, testing) RGBA32F: the noise measurement's sums (pdz_pt_noise_measure_Mon07Dec)
    kPfNoise = 32,
    // (Mon 7 Dec, part 6) ReSTIR DI done properly (pdz_pt_restir_di2_Mon07Dec; offline/rtxdi2_passes_Mon07Dec.hlsl): the same
    // passes compiled with NVIDIA's world-space light cells (ReGIR), and the cells' own pass (a kRxCellsW x kRxCellsH target)
    kRx2Ris = 33,
    kRx2Cells = 34,
    kRx2Initial = 35,
    kRx2Temporal = 36,
    kRx2Spatial = 37,
    kRx2Shade = 38,
    // (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA SHaRC's passes of our own (offline/sharc_passes_Mon07Dec.hlsl;
    // builds with PDZ_SHARC_SDK only), R8 targets nothing reads: the update's sparse paths (a fifth of the trace's size each
    // way), the resolve (a pixel an entry of the cache: kShResolveW x kShResolveH)
    kShUpdate = 39,
    kShResolve = 40,
    // (Mon 7 Dec, TRACK B, the ReSTIR check: part 128 of pdz_pt_restir_di2_parts_Mon07Dec) NVIDIA's boiling filter as two
    // full-screen passes between the temporal and the spatial pass: each 16 x 16 block's average weight (a pixel a block,
    // on the cells' target), then the test (a pick far above its block's average is dropped)
    kRx2BoilA = 41,
    kRx2BoilB = 42,
    // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) the NEE cache's update (RTX Remix's, a pixel a cell: kNeeW x kNeeH), an
    // R8 target nothing reads
    kPfNeeUpdate = 43,
    // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) the wall's distance for the pass drawn next: one pixel, drawn by Trace itself
    // just before a path tracing pass, with that pass's own constants and tables (never asked for from outside)
    kPfWall = 44,
  };
  bool WindAsked(uint64_t frame); // (Fri 18 Dec, item C1) such a piece stands in the frame's own scene, asked by the rays
  bool WindPiece(uint64_t geo_key); // (Fri 18 Dec, item C1) a piece Rare sways in the wind
  constexpr uint32_t kPassCount = 45;
  // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) RTX Remix's NEE cache for Rare's glowing triangles: its cells' update
  // for this frame (main view, before kPfTrace, with the trace's constants and inputs; `target` an R8 kNeeW x kNeeH
  // target). The trace then aims one shadow ray a pixel at a glowing triangle its cell has learnt
  constexpr uint32_t kNeeW = 256, kNeeH = 128; // (32768 cells)
  bool NeeRun(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE target, const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs,
              uint32_t srv_count);
  // (Mon 7 Dec, TRACK B, step 3) NVIDIA's SHaRC radiance cache: are its programs in this build and can this graphics card run
  // them; fill it for this frame (main view, before kPfTrace, with the trace's constants and inputs). From then on the
  // trace, the reflections, the planar view, glass and water are drawn by their programs with the cache in them
  constexpr uint32_t kShResolveW = 2048, kShResolveH = 1024; // (the cache's entries: 2 M)
  bool SharcReady(NativeDevice &dev);
  void HoldPoll(); // (Fri 18 Dec night) once a Swap: path tracing goes on when a pipeline it waited for is there
  bool SharcRun(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE update, uint32_t uw, uint32_t uh, D3D12_CPU_DESCRIPTOR_HANDLE resolve,
                const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs, uint32_t srv_count);
  // (Sun 6 Dec) RTXDI: are its passes in this build and ready; run them (main view, before kPfTrace, the trace's
  // constants and inputs; `out` an RGBA16F target of the trace's size, `tiles` an RGBA16F kRxTilesW x kRxTilesH target).
  // The trace pass then takes its direct light from them this frame
  constexpr uint32_t kRxTilesW = 1024, kRxTilesH = 128;
  // (Mon 7 Dec, part 6) the light cells' pass's target: a pixel a light slot (512 a cell), as many as fit
  constexpr uint32_t kRxCellsW = 2048, kRxCellsH = 1024;
  bool RtxdiReady(NativeDevice &dev);
  // (part 6) `cells`: a kRxCellsW x kRxCellsH R8_UNORM target (used with pdz_pt_restir_di2_Mon07Dec only; none without it)
  bool RtxdiRun(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE out, D3D12_CPU_DESCRIPTOR_HANDLE tiles, D3D12_CPU_DESCRIPTOR_HANDLE cells,
                uint32_t w, uint32_t h, const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs, uint32_t srv_count);
  // (Mon 7 Dec, part 6, testing) the next kPfTrace draws trace one source of the light alone (1 lamps, 2 glowing surfaces,
  // 3 sun / moon, 4 bounced light; 0 = all: the caller sets it back)
  void SetNoiseSource(uint32_t source);
  // (part 2) the mirrored camera of Rare's planar reflection view for this frame (view space): the projection's rows
  // a, b, w (uv = (a . P / w . P, b . P / w . P) x (0.5, -0.5) + 0.5), its position and the plane (n . X = h)
  void SetMirror(const float rows[12], const float centre[3], const float normal[3], float h);
  void ClearMirror(); // no planar view this frame
  // (Fri 4 Dec) the depth-buffer range Rare draws the first-person gun into (its own viewport), once one was seen
  bool ViewModelDepth(float &lo, float &hi);
  // (Fri 4 Dec, part 4) is this mesh one of the first-person hands' and gun's pieces (this frame's depth pass drew it as one)?
  // (Sat 5 Dec) the first-person gun's own surface, traced: its camera (a draw's constants c7..c10), whether this frame's
  // scene holds it (how much wider its camera sees; 0 = no), and whether the passes may use it
  void NoteGunCamera(const uint8_t *c7_be);
  float GunScale();
  void ShowGun(bool on);
  void CheckEdges(bool on); // (Sat 5 Dec) the rays' starting points are checked against what the eye sees
  bool FirstPersonPiece(uint64_t geo_key, uint64_t frame);
  void SetShareTarget(D3D12_CPU_DESCRIPTOR_HANDLE target); // (part 5) kPfReflect's second output (RGBA8, its size)
  // (Mon 7 Dec, TRACK B) the next Trace alone shades only the pixels whose depth in this target is not 0 (a single-output pass)
  void SetDepthMask(D3D12_CPU_DESCRIPTOR_HANDLE dsv, DXGI_FORMAT format, bool leave_hidden = false);
  // (part 5) the next pass draws into these instead of its one target (kPfGuide: kGuideFormats, in that order)
  constexpr uint32_t kGuides = 8; // (the last: where the picture should follow faster)
  constexpr DXGI_FORMAT kGuideFormats[kGuides] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT,
                                                  DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16_FLOAT,
                                                  DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16_FLOAT};
  void SetTargets(const D3D12_CPU_DESCRIPTOR_HANDLE *targets);
  bool Trace(NativeDevice &dev, Pass pass, DXGI_FORMAT out_format, D3D12_CPU_DESCRIPTOR_HANDLE out, uint32_t w,
             uint32_t h, const D3D12_RECT &scissor, const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs,
             uint32_t srv_count);
  // (Mon 7 Dec, TRACK B, step 4)
  // is this pass's pipeline for this target format there? Made on a worker thread at the first ask (false until then)
  bool PassPipelineReady(NativeDevice &dev, Pass pass, DXGI_FORMAT format);
} // namespace pdz::native::fxrt
