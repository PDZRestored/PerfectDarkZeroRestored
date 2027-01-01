// Native renderer: the effects lab's ray-traced part (native_fx_rt_Tue01Dec.h). OFF by default.
//
// Capture and build ported from the parked RT prototype (rt-shadows2-Mon16Nov ce04c3b, native_rt.cpp): one capture
// buffer, a region and a filled-size counter per draw, zeroed at the frame's first capture (a strip's restart leaves
// triangles out: they stay degenerate), the driver's size asked before every build (a build past a buffer's end loses
// the device: the prototype's three crashes). New here: the perspective main view (w captured; a compute pass makes
// Rare's view space; w <= 0 = NaN = an inactive triangle), and the passes (AO, a local light's visibility, mirror
// reflections), DXIL with inline ray queries.
#include "../../motion_test_Mon14Dec.h" // (Mon 14 Dec) pdz::motion for the pdz_motion_view lines
#include "../../rare_snow_Mon21Dec.h"   // (Mon 21 Dec, snow job part 3) Rare's live snow flakes
#include "native_fx_rt_Tue01Dec.h"
#include "native_fx_Tue01Dec.h"

#include <unordered_set>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>
#include <psapi.h> // (Thu 31 Dec) the process's private bytes for the pdz_pt_start_memory lines

#include <fmt/format.h>
#include <fmt/xchar.h> // (Fri 18 Dec, item A) the loading bar's wide text
#include <rex/cvar.h>
#include <rex/logging.h>

#include "native.h"
#include "native_depth20e4.h"
#include "native_device.h" // CompilePixelShader (DXC; the first line's profile marker picks vs / cs / ps_6_5)
#include "native_pipeline.h"
#include "native_reclist.h"
#include "native_pt_Wed02Dec.h"
#include "native_pt_keymap_Thu17Dec.h"
#include "native_pt_fixed_switches_Fri01Jan.h" // (Fri 1 Jan 2027) THE ONE TABLE of the switch words' fixed parts
#include "native_pt_sky_Fri04Dec.h"
#include "native_pt_shader_cache_Tue15Dec.h" // (Tue 15 Dec, item 6) the passes' programs and pipelines kept on disk
#include "../../../setup/setup_window.h"      // (Fri 18 Dec, item A) the loading bar at the start
#if defined(PDZ_HAVE_RTXDI)
// (Sun 6 Dec) NVIDIA RTXDI (not part of this repository: PDZ_RTXDI_SDK): its parameter layouts and helpers, and its passes
// compiled at build time (offline/pt_dxil_Sun06Dec.py)
#include <Rtxdi/RtxdiParameters.h>
#include <Rtxdi/DI/ReSTIRDIParameters.h>
#include <Rtxdi/LightSampling/RISBufferSegmentParameters.h>
#include <Rtxdi/RtxdiUtils.h>
// (Mon 7 Dec, part 6) NVIDIA's world-space light cells (ReGIR), for pdz_pt_restir_di2_Mon07Dec
#include <Rtxdi/LightSampling/RISBufferSegmentAllocator.h>
#include <Rtxdi/ReGIR/ReGIR.h>
#include <Rtxdi/ReGIR/ReGIRParameters.h>
#endif
#if defined(PDZ_HAVE_RTXDI) || defined(PDZ_HAVE_SHARC)
#include "pt_offline_dxil.h"
#include "../../level_only_Wed30Dec.h" // (Wed 30 Dec) the glass panels' kept copy acts on two levels only
#endif

REXCVAR_DECLARE(int32_t, pdz_fx_view_x_sign_Tue01Dec);
REXCVAR_DEFINE_INT32(pdz_pt_snow_traced_quad_pct_Mon21Dec, 100, "Testing",
                     "pdz_pt_snow_traced_Mon21Dec, testing: half the width of Rare's flake quad as a percentage of his particle size "
                     "(50 = his size is the quad's whole width, 100 = half of it). The traced flake is the opaque share of that quad "
                     "(his flake picture's summed opacity: a disc of 0.37 x the half width).")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_snow_traced_view_Mon21Dec, 0, "Testing",
                     "pdz_pt_snow_traced_Mon21Dec, testing: 0 the traced flakes as they are; 1 unlit, in Rare's flake colour as he draws "
                     "his (to compare the sizes); 2 the moon's / sun's light on them alone; 3 the lamps' alone; 4 the bounced and sky light alone.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_snow_traced_mask_Mon21Dec, true, "Testing",
                    "pdz_pt_snow_traced_Mon21Dec, testing: the direct view looks for a flake only in the parts of the picture a flake may "
                    "show in (a mask made with the flakes each frame). Off = on every pixel (measured: no dearer), the same picture.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_snow_traced_ambient_Mon21Dec, true, "Testing",
                    "pdz_pt_snow_traced_Mon21Dec: a traced flake also takes the bounced and sky light at its place (two paths, up "
                    "and down), not the lamps' and the moon's direct light alone.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_snow_traced_reach_m_Mon21Dec, 30, "Testing",
                     "pdz_pt_snow_traced_Mon21Dec: the rule for which flakes enter the traced scene: those within this many metres of "
                     "the camera (Rare's emitter keeps them within about 18 m of it), the nearest first up to 1536.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DECLARE(bool, pdz_fx_rt_reflections_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_fx_rt_local_shadows_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_fx_rtao_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_fx_cg90_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_fx_sgi_Wed02Dec);
REXCVAR_DECLARE(bool, pdz_fx_log_Tue01Dec);
REXCVAR_DEFINE_INT32(pdz_pt_start_threads_Mon21Dec, 0, "Render",
                     "How many threads make path tracing's pipelines behind the loading box. 0 = the rule: half the cores, at most 4 (11.4 s on a "
                     "second start where 8 took 14.5 s). 8 = as up to f64");
REXCVAR_DEFINE_BOOL(pdz_pt_start_late_threads_Thu31Dec, true, "Render",
                    "Path tracing's pipelines behind the loading box (Thu 31 Dec, the fast first start): once one pipeline has taken the graphics "
                    "driver more than 8 s (a first start, or after a driver update), more threads join, up to half the cores and 8 in all "
                    "(measured with a tool: the new programs four at a time 89 s, eight at a time 60 s). A later start never gets there and "
                    "keeps its 4 (11.4 s where 8 took 14.5 s). Not with pdz_pt_start_threads_Mon21Dec set. The memory rule holds them as any other");
REXCVAR_DEFINE_BOOL(pdz_pt_start_memory_Thu31Dec, true, "Render",
                    "Path tracing's pipelines behind the loading box (Thu 31 Dec: a player's first start filled 31 of 32 GB): while "
                    "others are being made, the next one is started only when the PC's free memory covers a reserve plus what it is "
                    "expected to need; else a smaller one, or it waits for one to finish. With enough free memory nothing changes. "
                    "Off = as up to 2.0.1 (never looks at the memory). The log's pdz_pt_start_memory lines are written either way");
REXCVAR_DEFINE_BOOL(pdz_test_pt_start_exit_Thu31Dec, false, "Render",
                    "(testing, Thu 31 Dec: measuring a first start) the game ends by itself when path tracing's pipelines are ready, "
                    "before the menu (5 s after the last one, for the log's last memory line). Not for play");
REXCVAR_DEFINE_BOOL(pdz_pt_start_twin_waits_Thu31Dec, true, "Render",
                    "Path tracing's pipelines behind the loading box (Thu 31 Dec, measured: pass 23's second pipeline took 460 s beside "
                    "its sister and 0.0 s after her): a pipeline that differs from one being made only in its target's format is not "
                    "started until that one is finished; the worker takes the next other one. Off = as up to 2.0.1");
REXCVAR_DEFINE_INT32(pdz_test_pt_start_free_gb_Thu31Dec, 0, "Render",
                     "(testing, Thu 31 Dec: measuring a first start) the memory rule is told that only this many GB are free when the "
                     "pipelines begin: the difference to the real free memory is hidden from it for the whole start. 0 = off. Not for play");
REXCVAR_DEFINE_BOOL(pdz_pt_named_parts_keep_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, A1: the Nightclub entrance corridor's reflections change when turning): the level's named "
                    "parts inside a room (the corridor's black glass panels, windows set in a wall) stay in the traced scene while the game "
                    "shows them, also behind the camera. A pane that breaks goes at once. Off = only in the frames the game draws them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_named_parts_kept_copy_Mon28Dec, true, "Render",
                    "Full path tracing (Mon 28 Dec, the Nightclub entrance corridor: a whole black glass panel lost its reflection at some view "
                    "angles): a named part of the level never moves, so once its kept copy is there it stands in the traced scene in every frame "
                    "the game shows it, also in the frames Rare draws it. Before, a frame in which Rare drew the part left the kept copy out and "
                    "counted on that frame's own copy, and for the big panel beside her that copy was not in the traced scene from some angles: "
                    "nothing was traced there, so the panel had no material and its reflection went black. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_named_parts_kept_copy_levels_Wed30Dec, true, "Render",
                    "Full path tracing (Wed 30 Dec): pdz_pt_named_parts_kept_copy_Mon28Dec acts only on the two levels where the black "
                    "glass panels were reported: the Nightclub (level 1) and Trinity Escape (level 8). Every other level, and "
                    "multiplayer, is as with that switch off. Off = it acts on every level")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace
{
  inline bool NamedKeptCopyOn_Wed30Dec()
  {
    return REXCVAR_GET(pdz_pt_named_parts_kept_copy_Mon28Dec) &&
           (!REXCVAR_GET(pdz_pt_named_parts_kept_copy_levels_Wed30Dec) ||
            pdz::level_only::PanelsLevel(pdz::level_only::CampaignLevel()));
  }
} // namespace
REXCVAR_DEFINE_BOOL(pdz_pt_nested_parts_stand_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec night, C0: shadows cut off at the picture's edge, Subway stairwell marks 556-566): a level part "
                    "with another room's bit inside a room's block stays in the traced scene when it is inside the picture and Rare does not "
                    "draw it (Rare draws it only while both rooms are in its view). Off = such a part left the traced scene then, and its "
                    "shadow with it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_level_parts_again_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, C6: the big towers missing in Rooftops' window reflections, mark 400): a group of level parts "
                    "none of which reached the traced scene in one frame (no room left in that frame) is asked for again, not ticked off; before, "
                    "up to 24 buildings were missing from reflections, light and shadows for the whole level, at random. Off = f56")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_wind_exact_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, A2: palm shadows that come and go when turning): the swaying pieces of a level (one mesh "
                    "for a whole area's palms) keep every triangle beside and behind the camera. Off = triangles with a corner within 12 cm of the "
                    "camera's plane are lost, and the fronds' shadows with them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_scene_diff_log_Sat19Dec, 0, "Debug",
                     "Full path tracing (testing, Sat 19 Dec night, log only): N > 0 = a line for every frame in which pieces came into or left the "
                     "traced scene, naming those of N triangles or more")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_scene_count_log_Sat05Dec, 0, "Debug",
                     "Path tracing, log: what is in the traced scene, a line every N frames (0 = off): this frame's pieces "
                     "(first-person gun and hands, the player's hidden body, Rare's objects, other), how many first-person "
                     "draws Rare made this frame, objects kept in the static scene, late pieces taken, and the static "
                     "scene's size. Standing still or zooming, none of the kept numbers may grow, and there may be no "
                     "first-person piece in a frame in which Rare drew none")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

std::string g_last_passes; // (breadcrumbs) the tracing passes recorded last, frame:pass
REXCVAR_DECLARE(bool, pdz_debug_gpu_breadcrumbs_Fri04Dec);
REXCVAR_DEFINE_STRING(pdz_test_pt_piece_out_Fri25Dec, "", "Testing",
                      "TESTING TOOL (Fri 25 Dec, River): piece keys (16 hex digits as pdz_pt_readout prints them, comma "
                      "separated) that are never taken into the traced scene. Give it at the start (a piece the kept scene "
                      "already holds stays there). Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_scan_log_Sun13Dec, false, "Debug",
                    "Full path tracing (Sun 13 Dec, testing, read only): every draw the static level scene takes (a room's scan): its key, "
                    "program, vertices, marks, object word and caller; at most 3000 lines a run");
REXCVAR_DEFINE_BOOL(pdz_test_pt_scan_repeats_out_Sun13Dec, false, "Testing",
                    "TESTING TOOL (Sun 13 Dec): a draw of a piece already drawn in the same frame (a repeated copy) is not taken into the "
                    "static level scene; it stays in the per-frame scene");
REXCVAR_DEFINE_BOOL(pdz_test_pt_w_depth_Sun13Dec, false, "Testing",
                    "TESTING TOOL (Sun 13 Dec): the static level scene takes every vertex's view distance from its w (Rare's projections "
                    "put it there), never from the frame's depth constants");
REXCVAR_DEFINE_BOOL(pdz_test_pt_q_log_Sun13Dec, false, "Testing", "TESTING TOOL (Sun 13 Dec): unused");
REXCVAR_DEFINE_BOOL(pdz_pt_motion_by_object_Tue15Dec, true, "Render",
                    "Full path tracing (Tue 15 Dec night: leaves and branches flickered with pdz_pt_animated_refit_Tue15Dec while playing): "
                    "a moving piece's place last frame is looked up by its OWN object (Rare's pool slot) as well as its shape. Before, "
                    "two objects of one shape (two of the same palm, two guards) were told apart by the order they were drawn in: each "
                    "time one came into or left the picture the others took each other's last place, and Ray Reconstruction was told "
                    "they had jumped. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_moving_fast_trace_Thu17Dec, false, "Render",
                    "Full path tracing (Thu 17 Dec, D3, testing, speed only): the structure of everything that moves, built anew each frame, is "
                    "built for the rays' speed, not for the build's. Read once at the start")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_pt_fixed_switches_Fri01Jan, true, "Render",
                    "Full path tracing (Fri 1 Jan 2027, speed; the same picture): the five large programs (trace, reflections, mirror, "
                    "glass, water) are in the game twice. THE FIXED SET has the switches that never change in a released game written "
                    "in as numbers (the one table: native_pt_fixed_switches_Fri01Jan.h), so the graphics driver leaves out what is never "
                    "used. THE LIVE SET reads every switch each frame, as before. On = at the start the game compares its switches with "
                    "the table: all equal = the fixed set is built and drawn; anything different = the live set, and one line in the log "
                    "says which switch. Off = the live set. IN A FIXED START THE BUILT-IN SWITCHES DO NOTHING (F4 lists them only "
                    "under 'show old'): to judge one of them, start with this switch off. Read once at the start")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_pt_wall_ray_once_Fri01Jan, true, "Render",
                    "Full path tracing (Fri 1 Jan 2027, speed; the same picture): the rule of pdz_pt_own_gun_wall_cm_Thu31Dec needs the "
                    "distance from the eye to the wall in front. Up to 2.0.2 that ray was asked from inside the loop of every shadow and "
                    "bounce ray, and the graphics driver built every such loop around it: every ray paid for it, also when the rule "
                    "never acted (measured at the Nightclub's beginning: trace 8.5 -> 6.8 ms, reflections 4.0 -> 2.9 ms without it). "
                    "On = the same ray with the same numbers is asked once, by a one-pixel draw just before each path tracing pass, and "
                    "the pass's programs read its answer. Off = as 2.0.2 (the programs with the ray inside the loop; they are compiled "
                    "at that start, which takes minutes once). Read once at the start")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_pt_animated_refit_Tue15Dec, true, "Render",
                    "Full path tracing (Tue 15 Dec, item 7; off = as before): what Rare moves by a vertex program (trees, bamboo and "
                    "foliage swaying in the wind: the programs that add a sum of sines of the time to the vertex, 69 of Rare's 978) "
                    "comes into the traced scene every frame in the pose Rare draws it in this frame, with the things that move, "
                    "instead of once in the pose of the frame the level was gathered. Its traced shadow then moves with the "
                    "picture. Switching it gathers the level's kept scene again (a second or two). Cost: those pieces' capture and "
                    "their share of the per-frame structure's build; the log line 'pdz_pt_refit' (every 120 frames) says how many")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_test_views_Fri18Dec, false, "Render",
                    "Full path tracing, testing (Fri 18 Dec): the programs with the testing views 8 and up of pdz_pt_full_view_Thu03Dec and the cost "
                    "bits in them (compiled at the start: a minute or more). Off = left out, so the driver has less to make at a first start");
REXCVAR_DEFINE_BOOL(pdz_pt_start_unrolled_Thu31Dec, false, "Render",
                    "Full path tracing, testing (Thu 31 Dec, the fast first start): the gun-pixel loops of the pass that hands Ray Reconstruction "
                    "its picture unrolled again, as up to 2.0.2 (the programs are then compiled at the start and the driver needs minutes for them: "
                    "only to compare the frame time with the loops)");
REXCVAR_DEFINE_STRING(pdz_test_pt_variant_dir_Thu31Dec, "", "Render",
                      "(testing, Thu 31 Dec night: the speed job) a folder with test programs v1.dxil to v10.dxil (compiled outside the "
                      "game). Empty = none are read. Not for play, not in a release");
REXCVAR_DEFINE_STRING(pdz_test_pt_variant_Thu31Dec, "", "Render",
                      "(testing, Thu 31 Dec night: the speed job) which pass is drawn by which test program, as 'pass=number' with "
                      "commas ('11=1,14=2': the trace pass by v1.dxil, the reflections by v2.dxil). Only the five passes that have a "
                      "light cache version, only while the light cache is live, and only once the test pipeline is made (a worker "
                      "makes it; until then the pass's own program draws). Empty = every pass by its own program. Not for play")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_pt_tlas_fast_trace_Thu31Dec, false, "Render",
                    "(testing, Thu 31 Dec night: the speed job) the top level ray structure, rebuilt every frame, is asked for "
                    "'prefer fast trace' and not 'prefer fast build'. Read once at the start. Not for play");
REXCVAR_DEFINE_BOOL(pdz_pt_tlas_fast_trace_Fri01Jan, true, "Render",
                    "Full path tracing, speed (Fri 1 Jan): the top level ray structure (one entry for each traced object; it is built anew "
                    "every frame) is asked for 'prefer fast trace' and not 'prefer fast build'. Every ray of every pass starts in it, and "
                    "the better tree saves more than its build costs (Nightclub's beginning, three pairs of runs: the frame 0.25 ms "
                    "shorter, the build the same). The same scene, the same rays, the same picture; the usual advice for this structure "
                    "on every card. Live: its buffers are sized at the start for the larger of the two. Off = 'prefer fast build', as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_no_make_in_game_Fri18Dec, true, "Render",
                    "PDZ path tracing (Fri 18 Dec night): a path tracing pipeline that is missing during play is made in the background and Rare's own "
                    "picture is shown until it is there; the drawing thread never waits for the graphics driver");
REXCVAR_DEFINE_BOOL(pdz_pt_start_needed_only_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, the tester 14:48: a shorter first start): behind the loading bar only the versions of the "
                    "passes the standard settings draw with are made (those with the light cache), not their plain twins. Off = both");
REXCVAR_DEFINE_BOOL(pdz_pt_wind_keep_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item C2: a tree's shadow came and went as the tree itself crossed the picture's edge): "
                    "with pdz_pt_animated_refit_Tue15Dec a swaying tree was in the traced scene only while Rare draws it. On = the kept "
                    "scene holds it too, as it stood when it was gathered, and that copy stands in only in the frames Rare does not draw "
                    "the tree. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_level_wind_keep_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item F1: palms' shadows went and came back on a small turn): the level's own swaying "
                    "pieces have a kept copy too (pdz_pt_wind_keep_Fri18Dec did this for model objects only), which stands in, as last "
                    "gathered, in the frames Rare does not draw them. Off = f40")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_frame_census_Sat05Dec, false, "Debug",
                    "Path tracing (testing): every 600 frames, the draws that are in the traced scene only while the game draws them "
                    "(not a level room, not a kept object), by vertex program");
namespace pdz::native::fxrt
{
  static void ForgetNamedBoxes(); // (Sat 19 Dec night, A1)
  namespace
  {
    constexpr uint32_t kSoStride = 32;          // float4 clip position, float2 texture coordinate, float2 view-space normal (x, y)
    constexpr uint32_t kVtxStride = 12;         // float3 view-space position
    constexpr uint32_t kMaxVertices = 9'000'000; // 3 M triangles
    constexpr uint64_t kSoBytes = uint64_t(kMaxVertices) * kSoStride;
    constexpr uint32_t kMaxDraws = 8192;
    constexpr uint32_t kCasterVertices = 4'000'000; // (Fri 4 Dec, part 4) shadow-only pieces gathered in one go
    // (Thu 3 Dec, day) the static level scene
    constexpr uint32_t kMaxInstances = 4096;             // the frame's moving things + one a batch of parts + one a kept object
    constexpr uint32_t kStaticStride = 20;               // float3 world position, float2 mesh UV
    constexpr uint32_t kStaticMaxVertices = 18'000'000;  // 6 M triangles (360 MB)
    // (Wed 9 Dec, TRACK B: pdz_pt_smooth_normals_Wed09Dec / pdz_pt_terminator_Wed09Dec) after the static vertices, in the same
    // buffer: each static vertex's own normal (world space, octahedral, 2 x 16 bits; 0 = none), 4 bytes a vertex (72 MB)
    constexpr uint64_t kStaticNrmBase = uint64_t(kStaticMaxVertices) * kStaticStride;
    static_assert(kStaticNrmBase == 360000000ull, "the shaders' PT_SNRM_BASE");
    constexpr uint64_t kStaticBytes = kStaticNrmBase + uint64_t(kStaticMaxVertices) * 4u;
    constexpr uint32_t kStaticMaxGeos = 120'000;
    constexpr uint32_t kSecondVertices = 6'000'000;      // (Sat 5 Dec, evening) the second per-vertex slot: 8 bytes a vertex (48 MB)

    // ---------------------------------------------------------------- shaders
    const char kCommon[] = R"HLSL(
cbuffer C : register(b0)
{
  float4 size; // w, h, 1 / w, 1 / h of the pass target
  float4 c0;   // Rare's depth constant
  float4 sun;  // c[2]: towards the sun (view space)
  float4 sunc; // c[1]: the sun's colour
  float4 up;   // c[4]: the hemisphere's axis
  float4 hhi;  // c[5]: the sky colour
  float4 hlo;  // c[6]: the ground colour
  float4 prm;  // per pass
  float4 lit;  // the local light: view position, range (cm)
  float4 dbg;  // x: debug view, y: display exponent
  float4 cg;   // (styles) x: the mirror's replaced share at full strength, y: rim strength, z: grade (0..1), w: id h (0 = none)
  float4 rimc; // (styles) the rim's colour; w: id target width
  float4 scn;  // (styles fix) xy: scene size / depth-surface size (the scene is the depth surface's top-left 1216x640 of
               // 1280x720), z: 1 = this pass's target has the depth surface's layout (else the scene's: the back buffer),
               // w: the view x sign (+1 = Rare's: x runs with the screen's u)
  float4 sgi;  // (Wed 2 Dec) x: the SGI style on, y: bump, z: glow, w: grade
  float4 sgi2; // (Wed 2 Dec) x: sheen, y: the polished floor's least mirror share
  float4 pad[1];
  float4 w2v[3];  // (Thu 3 Dec, day) world -> view: the static level scene's vertices are world positions
  float4 pw2v[3]; // the last frame's
  float4 stc;     // x: the static scene's geometries (first in the per-geometry tables; 0 = none); yz: Rare's fog
                  // (saturate(distance x y + z))
  float4 fogc;    // rgb: Rare's fog colour (linear)
  float4 mir[5];  // (part 2) Rare's planar reflection view: rows a, b, w; [3] its camera, w: the plane's h; [4] the plane's normal
  float4 skyc;    // (Fri 4 Dec) Rare's sky picture: x 1 = there is one, y its cube's z sign, z 1 = the sky is the picture
  float4 jit;     // (part 5) xy: how far this frame's scene is drawn off its pixels, in scene uv (DLSS; 0 otherwise)
  float4 d2c[3];  // (Sat 5 Dec, night) the frame's own pieces (main view space) -> this pass's view (identity but for the inset)
  float4 vpt;     // (Sun 6 Dec) the camera's part of the scene, in scene uv: xy where it starts, zw its size (0 0 1 1 but letterboxed)
  float4 rst;     // (Sun 6 Dec) the trace pass's ReSTIR: x 1 = on, y 1 = last frame's light picks are valid; z 1 = lamp shadows (all pt passes);
                  // w 1 = Rare's glowing pieces are lights (the glow list, t23)
  float4 rxo;     // (Sun 6 Dec) the trace pass: x 1 = RTXDI's direct light for this frame is in rx_light (u6); y: light candidates per cell (0 = all)
  float4 ppx;     // (Mon 7 Dec, part 4) x: paths a pixel for the trace pass's light (pdz_pt_paths_Mon07Dec, 1 2 4); y: the albedo guide's texture footprint scale (pdz_pt_guide_mip_Mon07Dec; 1 = render size); z: 1 = reflections fogged once (pdz_pt_fog_once_Mon07Dec)
  // (trb.y: 1 = the water's pass is run on its draw's marked pixels, pdz_pt_water_mask_Mon07Dec, and leaves out hidden water)
  float4 trb;     // (Mon 7 Dec, TRACK B) x: 1 = reflections as one path (pdz_pt_refl_one_path_Mon07Dec): a reflected point's bounced light is one bounce, a rough reflection's path ends at what it meets, glow cards in one traversal
  // (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA's SHaRC radiance cache (offline/sharc_glue_Mon07Dec.hlsli)
  float4 shc;     // xyz: the main camera's world position, w: 1 = the cache is on
  float4 shp;     // x: the voxels' scale, y: the radiance scale, z: the frame number, w: the cache's entries
  float4 shq;     // xyz: the main camera's world position last frame, w: the frames a voxel's light is averaged over
  // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) RTX Remix's NEE cache: x 1 + 2 x test bits (0: no cache in this pass),
  // y the finest cells' range (cm), z cells to a level's distance, w a frame number
  float4 nee;
  // (Mon 7 Dec, TRACK B) reflections the Remix way: x 1 = its lobe choice at the surface seen (pdz_pt_refl_lobe_choice_Mon07Dec),
  // y 1 = its Russian roulette along a reflection's path (pdz_pt_refl_roulette_Mon07Dec); z the glass pass: 1 = one sample
  // a pixel (pdz_pt_glass_one_sample_Mon07Dec) + 2 = Remix's lobe choice for glass (pdz_pt_glass_lobe_choice_Mon07Dec);
  // w Remix's firefly limits per signal (pdz_pt_firefly_remix_Mon07Dec): 1 a bounced path's, 2 a reflection's, 4 glass's
  float4 rfl;
  // (Tue 8 Dec, TRACK B) x: testing, pdz_pt_refl_cost_test_Tue08Dec (parts of a reflected point's lighting left out), + 16:
  // pdz_pt_fx_boxes_Tue08Dec;
  // y 1 = the SHaRC cache's key takes the triangle's own normal (pdz_pt_sharc_key_normal_Tue08Dec); z 1 = Remix's chance
  // for Rare's beams, sparks and smoke along a reflection's ray (pdz_pt_refl_fx_chance_Tue08Dec), + 2 Rare's leaves let light
  // through (pdz_pt_leaf_through_Wed09Dec), + 4 a character's coat is a clear lacquer (pdz_pt_char_coat_Wed09Dec 1); w: light candidates
  // at a reflected point (pdz_pt_refl_light_ris_Tue08Dec; 0 = as everywhere)
  float4 rf2;
  // (Tue 15 Dec day) TODAY'S SWITCHES TRAVEL IN A WORD OF THEIR OWN: rf2.x, rf2.z and rf2.w each use bit 23, the last bit a
  // float carries exactly; one more flag in any of them would corrupt the others. The block was 720 of 768 bytes: tue is at
  // 720, and 32 bytes stay free after it. tue.x bits: 1 pdz_pt_gilded_material_Tue15Dec (PfTueBit); the others are named where they are read
  float4 tue;
  // (Wed 16 Dec day) that day's switches, whole 32-bit words (byte 736 of 768; 16 bytes stay free after it): x lights and the traced
  // scene, y lamps and flicker, z glass and water, w characters
  uint4 wed;
  // (Fri 18 Dec) that night's switches, whole 32-bit words (byte 752 of 768: the block is full after it): x 1 the bounced light's level by
  // place is used (pdz_pt_bounce_rare_level_Fri18Dec), 2 this pass also learns it (the main view's trace)
  uint4 fri;
  // (Sat 19 Dec night, item C) byte 768 of 1024: vpt as it was last frame (the picture before this one, for its motion)
  float4 vpl;
  // (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) byte 784: x 1 = t_near (t27) holds, for each scene pixel of this pass's
  // own size, whether the surface at its depth is the world (PfNearWorld), worked out once this frame
  // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) y 1 = t_wall (t28) holds the wall's distance for this pass (PtOwnGunAtWall)
  float4 nrw;
  // (Sat 26 Dec, the River rocks) byte 800: the depth point's rounding for this pass's camera (PfRoundCm): x its share of the distance
  // with no reach, y more of it per cm of reach, z the traced corners' own (cm); w that job's switches (pt::RoundBits)
  float4 rnd;
  // byte 816: last frame's view out of this frame's view, one matrix (rows; made in double precision): last = rel.xyz . p + rel.w
  float4 rel[3];
};
float2 NdcToUvLast(float2 ndc) { return vpl.xy + float2(0.5 + scn.w * ndc.x * 0.5, 0.5 - ndc.y * 0.5) * vpl.zw; }
// (Sat 26 Dec, the River rocks: pdz_pt_round_level_Sat26Dec, rnd.w 1) HOW FAR THE DEPTH'S POINT CAN LIE FROM THE TRACED SURFACE along
// the eye's ray, in cm, for a point len cm away. Until now that was the same share of the distance on every level (0.5 cm + 0.5 %
// for a ray's start, 5 cm + 2 % for "is this traced piece the one the picture shows"). It is not the same: it grows with how far
// the CAMERA is from the level's origin.
// Rare's level programs make the clip position as one sum a row over the vertex's own world coordinates (dot(position, c9) for
// the clip depth, dot(position, c10) for the clip distance; c9 = the projection's depth row times the view matrix, made by the
// game's own code, c10 = the view's depth row negated). Far from the origin each sum is a small number left over from terms as
// large as the coordinates. In float32, with u = 2^-24 and g = 4u / (1 - 4u) (a four-term sum, in any order, fused or not):
//   the clip distance is off by at most g S,   S = |R2x x| + |R2y y| + |R2z z| + |t2|   (R2, t2: the view's depth row)
//   the clip depth by at most g ((1 + g) (a S + n)),   a = 1 + c0.z, n = |c0.w|   (Rare's depth row is a x the distance row + n)
//   c9 itself, against a x c10 + n, by at most g (a S + n)   (each of its numbers is such a sum too)
// The host keeps (distance - depth) / distance, and Rare's depth constant reads the view distance back as n / that. What is left
// of distance - depth is n = 3.6 cm, so the three errors above, D = g ((3 + g) a S + (2 + g) n) cm in all, are D / (n - D) OF
// THE DISTANCE. S at a corner is at most S at the eye + how far the corner is from the eye; a pixel's triangle is taken to have
// its corners within twice the pixel's distance + 20 m of the eye (that reach changes the River's bound by under 2 %).
// rnd.x = D / n with the eye's S, rnd.y = D / n per cm of reach: both made on the CPU, in double precision, from this pass's own
// camera rows and depth constant. Mansion start: 0.2 % of the distance. Rooftops, the Bridge: 0.4 to 0.7 %. River: 2.4 % at the
// landing, 4 % at the end of the ride. To that: the host's own share as on 18 Dec (pdz_pt_start_depth_round_Fri18Dec), twice (the
// start is pulled in by it once), and the traced corners' own rounding (rnd.z + 9 g per cm of reach: the capture's three sums,
// the three into the level's space and the three back into the view, each over those same coordinates; a few hundredths of a cm
// at the Bridge, 0.2 cm at the River). Not in it: the ray tracing hardware's own arithmetic and a grazing surface (the fixed
// 0.5 cm and 5 cm the callers had stay for those)
bool PfRoundOn() { return (uint(rnd.w + 0.5) & 1u) != 0u; }
float PfRoundCm(float len)
{
  float reach = 2.0 * len + 2000.0;
  float rr = rnd.x + rnd.y * reach;
  float host = min(4.0 * 5.9604645e-8 * len / max(abs(c0.w), 1e-6), 0.02);
  return len * (min(rr / (1.0 - min(rr, 0.5)), 0.25) + 2.0 * host) + rnd.z + 2.1458e-6 * reach;
}
// a traced piece met by the eye's ray is the one the picture shows when it lies this near the depth's point: 5 cm + 2 % of the
// distance as before, and more where the level's rounding is more
float PfEyeWin(float len) { return 5.0 + (PfRoundOn() ? max(0.02 * len, PfRoundCm(len)) : 0.02 * len); }
bool PfTueBit(uint b) { return (uint(tue.x + 0.5) & b) != 0u; }
RaytracingAccelerationStructure tlas : register(t0);
Texture2D<float> t_dep : register(t1);  // the G-buffer pass's depth
Texture2D<float4> t_nrm : register(t2); // Rare's G-buffer RT1 (host order: z = normal x, y = normal y, x = exponent)
Texture2D<float4> t_a : register(t3);   // pass input (AO: the screen pass; reflect: the back-buffer copy)
Texture2D<float> t_fin : register(t4);  // the final scene depth (forward surfaces in it)
ByteAddressBuffer vtx : register(t5);   // view-space positions, 12 bytes a vertex
ByteAddressBuffer geo : register(t6);   // per geometry: its first vertex
Texture2D<uint> t_ids : register(t7);   // (styles) the manga look's object ids (bit 15 = a character), reflect pass only
SamplerState s_pt : register(s0);
SamplerState s_lin : register(s1);
// uv below = SCENE uv (0..1 over Rare's scene = Rare's ndc); the depth copies hold the scene in their top-left corner.
float2 SceneUv(float4 pos)
{
  float2 u = pos.xy * size.zw;
  return (scn.z > 0.5 ? u / scn.xy : u) - jit.xy; // (under half a pixel: point samples still read this pixel)
}
// (Sat 5 Dec, night) the frame's own pieces are kept in the main view's space: into this pass's view (the inset's)
float3 DynDir(float3 v) { return float3(dot(d2c[0].xyz, v), dot(d2c[1].xyz, v), dot(d2c[2].xyz, v)); }
float3 DynPos(float3 p) { return DynDir(p) + float3(d2c[0].w, d2c[1].w, d2c[2].w); }
// (Sun 6 Dec) scene uv <-> the camera's screen position (-1..1): the camera covers only the viewport of a letterboxed picture
float2 UvToNdc(float2 uv)
{
  float2 u = (uv - vpt.xy) / vpt.zw;
  return float2(scn.w * (u.x * 2.0 - 1.0), 1.0 - u.y * 2.0);
}
float2 NdcToUv(float2 ndc) { return vpt.xy + float2(0.5 + scn.w * ndc.x * 0.5, 0.5 - ndc.y * 0.5) * vpt.zw; }
// one target pixel in scene uv
float2 PxUv() { return scn.z > 0.5 ? size.zw / scn.xy : size.zw; }
// (Sun 6 Dec) outside the camera's viewport (a letterboxed picture's bars): nothing there
bool OffView(float2 uv)
{
  // (only with bars: the whole picture keeps its edge pixels, whose uv can step just outside 0..1 by the jitter)
  return any(vpt != float4(0.0, 0.0, 1.0, 1.0)) && (any(uv < vpt.xy) || any(uv > vpt.xy + vpt.zw));
}
float ViewZ(float2 uv)
{
  if (OffView(uv))
  {
    return -1e7;
  }
  float dz = t_dep.SampleLevel(s_pt, uv * scn.xy, 0.0);
  float k = dz + c0.z;
  // (Fri 4 Dec) depth 0 = nothing was drawn here (the sky): Rare's far plane would read as a surface 1 km away or so
  return dz > 0.0 && k > 0.0 ? c0.w / k : -1e7;
}
// the final depth (forward-drawn surfaces in it) as view z, -1e7 = nothing
float FinZ(float2 uv)
{
  float k = t_fin.SampleLevel(s_pt, uv * scn.xy, 0.0) + c0.z;
  return k > 0.0 ? c0.w / k : -1e7;
}
float3 ViewPos(float2 uv)
{
  float z = ViewZ(uv);
  float2 ndc = UvToNdc(uv);
  return float3(ndc * c0.xy * z, z);
}
float2 ToUv(float3 p)
{
  float2 ndc = p.xy / (c0.xy * p.z);
  return NdcToUv(ndc);
}
float3 NormalAt(float2 uv)
{
  float4 t = t_nrm.SampleLevel(s_pt, uv, 0.0);
  float2 xy = t.zy * 2.0 - 1.0;
  xy = t.w > 0.25 ? -xy : xy; // (0 or 0.5, and a little more: BumpZ)
  return float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
}
float Noise(float2 px) { return frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715)))); }
// (Thu 3 Dec, day) Rare's G-buffer keeps a normal's x and y; its z is rebuilt as facing +z (Rare's light programs do
// the same). A visible surface can face slightly away from +z all the same (a floor once the camera looks up past
// level, a side wall at the picture's edge): there the rebuilt normal is the true one mirrored in z, and a reflection
// off it swings as the camera pitches. The surface's own slope in the depth picture says which side is right.
// P = ViewPos(uv).
// (Sat 5 Dec) g: the surface's own direction. It used to take g's side only past a limit, which a wall seen nearly edge-on never
// reached: its reflections stood up to 11 degrees off and came right as the camera turned
// t: how far the bumps turned the direction's z, where the surface programs kept it (BumpZ)
float3 NormalSide(float3 n, float3 g, float t) { return g.z + t < -0.3 * n.z ? float3(n.xy, -n.z) : n; }
float BumpZ(float2 uv)
{
  if ((wed.x & 4u) != 0u)
  {
    return 0.0; // (Wed 30 Dec, the fine store: this is only asked where nothing was kept)
  }
  float4 v = t_nrm.SampleLevel(s_pt, uv, 0.0);
  bool back = v.w > 0.25;
  float e = (v.w - (back ? 0.5 : 0.0)) * 255.0; // 0.02 to 0.42 where a surface program kept it, outside that with 8 bits a channel
  float t = e > 0.01 && e < 0.43 ? clamp((e - 0.22) / 0.2, -1.0, 1.0) : 0.0;
  return back ? -t : t;
}
// (Wed 16 Dec evening, B4: pdz_pt_normal_true_z_Wed16Dec, wed.x bits 1 stored, 2 used) the whole third part, from Rare's tangents, where
// the surface programs kept it (z / 0.4, as BumpZ's share before). False: nothing kept here
bool StoredZ(float2 uv, out float z)
{
  z = 0.0;
  if ((wed.x & 1u) == 0u)
  {
    return false;
  }
  float4 v = t_nrm.SampleLevel(s_pt, uv, 0.0);
  bool back = v.w > 0.25;
  if ((wed.x & 4u) != 0u)
  {
    // (Wed 30 Dec: pdz_pt_normal_fine_z_Wed30Dec, wed.x bit 4) the direction's angle as one whole number 0 to 10608 (-90 to 90 degrees):
    // the fourth channel holds number / 103 as 5 to 107 sixteen-bit values over Rare's 0 or 0.5, the first channel the rest, 0 to 102,
    // round Rare's exponent (a whole number of 255ths = 257 sixteen-bit values). Where a decal has blended over the first channel the
    // rest is not to be trusted: it stays inside its own coarse step (1.75 degrees) all the same
    float w16 = v.w * 65535.0 - (back ? 32768.0 : 0.0);
    if (w16 < 4.5 || w16 > 107.5)
    {
      return false;
    }
    float x16 = v.x * 65535.0;
    float n8 = round(x16 / 257.0);
    float r = x16 - 257.0 * n8;
    float f = clamp(round(n8 < 0.5 ? r : n8 > 254.5 ? r + 102.0 : r + 51.0), 0.0, 102.0);
    z = sin((((round(w16) - 5.0) * 103.0 + f) / 10608.0 - 0.5) * 3.14159265);
    z = back ? -z : z;
    return true;
  }
  float e = (v.w - (back ? 0.5 : 0.0)) * 255.0;
  if (e <= 0.01 || e >= 0.43)
  {
    return false;
  }
  z = 0.4 * clamp((e - 0.22) / 0.2, -1.0, 1.0);
  z = back ? -z : z;
  return true;
}
// n: the rebuilt direction (z >= 0). Near edge-on the stored third part; from 0.25 to 0.38 over to the rebuilt one, which is good there
float3 NormalWhole(float3 n, float z)
{
  float s = z < 0.0 ? -1.0 : 1.0;
  if ((wed.x & 2u) == 0u)
  {
    return float3(n.xy, s * n.z);
  }
  if ((wed.x & 4u) != 0u)
  {
    // (Wed 30 Dec) the stored third part is that of the whole direction, at every angle: the two stored parts (a little short, and by
    // how much differs from mesh to mesh) give the heading, the third part their length. No mix with the rebuilt part
    float l = length(n.xy);
    return l > 1e-6 ? float3(n.xy * (sqrt(saturate(1.0 - z * z)) / l), z) : float3(0.0, 0.0, s);
  }
  float a = abs(z);
  return normalize(float3(n.xy, s * lerp(a, n.z, smoothstep(0.25, 0.38, a))));
}
// (Fri 18 Dec, item C1: the black bands on the Mansion's silk curtain; pdz_pt_back_sheet_Fri18Dec, fri.y bit 2) THE BACK OF A SHEET.
// The stored third part comes from the mesh's own tangents, which point out of its FRONT: where Rare draws the back of a sheet (the
// curtain's two sides sway through each other) it points away from the eye, into the wall behind, and every ray started there was
// blocked: black. A surface that is seen faces the eye; where the whole direction points away from it by more than a bump can
// (17 degrees past edge-on), Rare's own rebuilt direction is taken, as his light programs do
float3 NormalSeen(float3 n, float z, float3 P)
{
  float3 w = NormalWhole(n, z);
  return (fri.y & 2u) != 0u && dot(w, normalize(P)) > 0.3 ? n : w;
}
float3 NormalSided(float2 uv, float3 g)
{
  float3 n = NormalAt(uv);
  float z;
  if (StoredZ(uv, z))
  {
    return NormalSeen(n, z, ViewPos(uv));
  }
  return NormalSide(n, g, BumpZ(uv));
}
float3 NormalFixed(float2 uv, float3 P)
{
  float3 n = NormalAt(uv);
  float zs;
  if (StoredZ(uv, zs))
  {
    return NormalSeen(n, zs, P);
  }
  float2 e = PxUv();
  float3 xa = ViewPos(uv + float2(e.x, 0.0)) - P, xb = P - ViewPos(uv - float2(e.x, 0.0));
  float3 ya = ViewPos(uv - float2(0.0, e.y)) - P, yb = P - ViewPos(uv + float2(0.0, e.y));
  float3 dx = abs(xa.z) < abs(xb.z) ? xa : xb, dy = abs(ya.z) < abs(yb.z) ? ya : yb;
  float3 g = cross(dx, dy);
  float gl = length(g);
  if (gl < 1e-9 || abs(dx.z) + abs(dy.z) > 0.2 * abs(P.z))
  {
    return n; // an edge: no slope to go by
  }
  g /= gl;
  g = dot(g, P) > 0.0 ? -g : g; // towards the eye
  return NormalSide(n, g, BumpZ(uv));
}
)HLSL";

    // (Thu 3 Dec, day) The static level scene: one captured draw's vertices from clip space to WORLD space, with
    // their mesh UV. The view position needs no division by w (x = xg c0.x q, y = yg c0.y q, z = w q with
    // q = c0.w / (z_clip + c0.z w)): a vertex on or behind the camera plane comes out as exactly as one in front,
    // so the whole room is kept wherever the camera stood when it was taken.
    const char kToWorld[] = R"HLSL(// pdz_dxc_profile cs_6_0
cbuffer K : register(b0)
{
  float4 c0;
  float4 m0, m1, m2;
  uint src, dst, count;
  float x_sign;
  float4 scale, offset;
};
ByteAddressBuffer so : register(t0);
RWByteAddressBuffer outp : register(u0);
float3 ToWorldAt(uint k);
// (Wed 9 Dec, TRACK B) a unit direction as two 16-bit octahedral numbers, each stored + 1 (0 = no normal known)
uint OctPack(float3 n)
{
  n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-12);
  float2 e = n.xy;
  if (n.z < 0.0)
  {
    e = float2((1.0 - abs(n.y)) * (n.x >= 0.0 ? 1.0 : -1.0), (1.0 - abs(n.x)) * (n.y >= 0.0 ? 1.0 : -1.0));
  }
  uint2 q = uint2(round(saturate(e * 0.5 + 0.5) * 65534.0)) + 1u;
  return q.x | (q.y << 16);
}
[numthreads(256, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
  uint i = id.x;
  if (i >= count)
  {
    return;
  }
  float3 o = ToWorldAt(i);
  float2 uv = asfloat(so.Load2((src + i) * 32 + 16));
  outp.Store3((dst + i) * 20, asuint(o));
  outp.Store2((dst + i) * 20 + 12, asuint(uv));
  // (Wed 9 Dec, TRACK B) the vertex's own normal as Rare's G-buffer program gives it (x, y in view space; of z's two signs the
  // one its triangle agrees with, as the moving models' are read since Fri 4 Dec), turned to world space. The triangle list's
  // three vertices are consecutive
  uint nrm = 0u;
  float2 nxy = asfloat(so.Load2((src + i) * 32 + 24));
  uint t0 = i - i % 3u;
  if (x_sign != 0.0 && (nxy.x != 0.0 || nxy.y != 0.0) && t0 + 2u < count && all(o == o))
  {
    float3 a = ToWorldAt(t0), b = ToWorldAt(t0 + 1u), c = ToWorldAt(t0 + 2u);
    float3 f = cross(b - a, c - a);
    float fl = length(f);
    if (fl == fl && fl > 1e-6)
    {
      f /= fl;
      float l2 = dot(nxy, nxy);
      float2 xy = l2 > 1.0 ? nxy / sqrt(l2) : nxy;
      float z = sqrt(saturate(1.0 - l2));
      float3 vp = float3(min(x_sign, 1.0) * xy.x, xy.y, z), vm = float3(min(x_sign, 1.0) * xy.x, xy.y, -z);
      float3 np = float3(dot(m0.xyz, vp), dot(m1.xyz, vp), dot(m2.xyz, vp)), nm = float3(dot(m0.xyz, vm), dot(m1.xyz, vm), dot(m2.xyz, vm));
      float dp = dot(np, f), dm = dot(nm, f);
      float3 n = abs(dp) >= abs(dm) ? (dp < 0.0 ? -np : np) : (dm < 0.0 ? -nm : nm);
      float nl = length(n);
      if (nl > 1e-6 && dot(n, f) > 0.2 * nl)
      {
        nrm = OctPack(n / nl);
      }
    }
  }
  outp.Store(360000000u + (dst + i) * 4, nrm);
}
float3 ToWorldAt(uint k)
{
  float4 p = asfloat(so.Load4((src + k) * 32));
  float nan = asfloat(0x7FC00000u);
  float3 o = float3(nan, nan, nan);
  float w = p.w;
  float den = p.z + c0.z * w;
  // (Fri 4 Dec, part 4) x_sign 0: a piece of Rare's shadow map; the rows are the inverse of its own matrix
  if (x_sign == 0.0)
  {
    if (w != 0.0)
    {
      float4 v = float4((p.xyz - offset.xyz * w) / scale.xyz, w);
      o = float3(dot(m0, v), dot(m1, v), dot(m2, v));
    }
  }
  // (a vertex the capture never wrote is all zero: w = 0 and z = 0)
  else if (abs(den) > 1e-9 && (p.x != 0.0 || p.y != 0.0 || p.z != 0.0 || p.w != 0.0))
  {
    float q = c0.w / den;
    // (Fri 4 Dec) den is the difference of two nearly equal numbers: past 100 m q was off by 1 part in 2,000 (5 cm). Rare's
    // projections put the view distance itself into w, so q is exactly -1 (or 1): taken as that
    // (Sun 13 Dec, testing: x_sign 2) every draw's view distance taken from its w, whatever its depth constants
    float xs = x_sign > 1.5 ? 1.0 : x_sign;
    q = (x_sign > 1.5 || abs(abs(q) - 1.0) < 0.02) ? (q < 0.0 ? -1.0 : 1.0) : q;
    float xg = (p.x - offset.x * w) / scale.x, yg = (p.y - offset.y * w) / scale.y;
    float4 v = float4(xs * xg * c0.x * q, yg * c0.y * q, w * q, 1.0);
    if (abs(v.z) < 2e6)
    {
      o = float3(dot(m0, v), dot(m1, v), dot(m2, v));
    }
  }
  return o;
}
)HLSL";

    const char kVs[] = R"HLSL(// pdz_dxc_profile vs_6_0
float4 main(uint id : SV_VertexID) : SV_Position
{
  float2 p = float2((id << 1) & 2, id & 2);
  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
)HLSL";

    const char kConvert[] = R"HLSL(// pdz_dxc_profile cs_6_0
cbuffer K : register(b0)
{
  float4 c0;
  float4 count; // x: vertices, y: the near limit (cm), z: draws, w: the view x sign (+1 = Rare's)
  float4 gun;   // (Sat 5 Dec) x: how much wider the first-person gun's own camera sees than the level's
};
ByteAddressBuffer so : register(t0);
ByteAddressBuffer recs : register(t1); // per draw: first vertex, vertices, ndc scale xyz, ndc offset xyz (32 bytes)
RWByteAddressBuffer outp : register(u0);
[numthreads(256, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
  uint i = id.x;
  if (i >= asuint(count.x))
  {
    return;
  }
  // this vertex's draw (each draw has its own viewport: the gun's depth range, a squeezed view)
  uint lo = 0, hi = asuint(count.z) - 1;
  while (lo < hi)
  {
    uint mid = (lo + hi + 1) >> 1;
    if (recs.Load(mid * 32) <= i)
      lo = mid;
    else
      hi = mid - 1;
  }
  float3 scale = asfloat(recs.Load3(lo * 32 + 8));
  float3 offset = asfloat(recs.Load3(lo * 32 + 20));
  float4 p = asfloat(so.Load4(i * 32));
  float nan = asfloat(0x7FC00000u);
  float3 o = float3(nan, nan, nan);
  float w = p.w;
  // (Thu 3 Dec) count.y < 0: vertices behind the camera are kept too (the same algebra gives their view position;
  // full path tracing's scene holds the rooms round the camera), only those at the camera plane dropped
  bool behind_ok = count.y < 0.0;
  float near_cm = abs(count.y);
  // (Sat 5 Dec) the first-person gun and hands: their own camera, whose w is the distance ahead of the eye
  if (recs.Load(lo * 32 + 4) & 0x40000000u)
  {
    if (w > 0.5 && w < 1000.0)
    {
      float2 xy = (p.xy - offset.xy * w) / scale.xy;
      o = float3(-count.w * xy.x * c0.x * gun.x, -xy.y * c0.y * gun.x, -w);
    }
    outp.Store3(i * 12, asuint(o));
    return;
  }
  // (Fri 4 Dec, part 4) a game object (the record's vertex count carries the top bit): the player's own body stands round
  // the eye, its vertices on the camera's plane too. View position straight from the clip position, exact everywhere
  if (behind_ok && (recs.Load(lo * 32 + 4) & 0x80000000u))
  {
    float den = p.z + c0.z * w;
    if (abs(den) > 1e-9 && (p.x != 0.0 || p.y != 0.0 || p.z != 0.0 || w != 0.0))
    {
      float q = c0.w / den;
      q = abs(abs(q) - 1.0) < 0.02 ? (q < 0.0 ? -1.0 : 1.0) : q;
      float xg = (p.x - offset.x * w) / scale.x, yg = (p.y - offset.y * w) / scale.y;
      if (abs(w * q) < 2e6)
      {
        o = float3(count.w * xg * c0.x * q, yg * c0.y * q, w * q);
      }
    }
  }
  else if (behind_ok && abs(w) > 1e-3)
  {
    float xg = (p.x - offset.x * w) / scale.x, yg = (p.y - offset.y * w) / scale.y;
    float k = p.z / w + c0.z;
    if (abs(k) > 1e-12)
    {
      float zv = c0.w / k;
      // (Fri 18 Dec, item B) Rare's projections keep the distance itself in w; the depth's is rounded (pdz_pt_start_depth_round_Fri18Dec)
      zv = gun.y > 0.5 && abs(abs(zv) - abs(w)) < 0.02 * abs(w) ? (zv < 0.0 ? -abs(w) : abs(w)) : zv;
      if (abs(zv) > near_cm && abs(zv) < 2e6 && (zv < 0.0) == (w > 0.0))
      {
        o = float3(count.w * (xg / w) * c0.x * zv, (yg / w) * c0.y * zv, zv);
      }
    }
  }
  else if (!behind_ok && w > 1e-4)
  {
    // (pdzHostPosition: p.xyz * ndc_scale + ndc_offset * w)
    // x / y back to the guest's (a squeezed view); z NOT: Rare's depth constant decodes the depth the host stores
    // (the light passes read that buffer), i.e. the host's own p.z / w (readback, Tue 1 Dec: the level's z flip)
    float xg = (p.x - offset.x * w) / scale.x, yg = (p.y - offset.y * w) / scale.y;
    float k = p.z / w + c0.z;
    if (k > 0.0)
    {
      float zv = c0.w / k;
      // Rare clears depth with a full-screen quad at the near plane (a few cm): anything that near is not scenery.
      if (zv < -count.y * 1.0)
      {
        o = float3(count.w * (xg / w) * c0.x * zv, (yg / w) * c0.y * zv, zv);
      }
    }
  }
  outp.Store3(i * 12, asuint(o));
}
)HLSL";

    const char kAo[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float g = t_a.Load(int3(pos.xy, 0)).g;
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || any(uv > 1.0))
  {
    return float4(1.0, g, 0.0, 1.0);
  }
  if (P.z > -70.0)
  {
    return float4(1.0, g, 0.0, 1.0); // the gun (view model): not occluded by itself
  }
  float3 N = NormalAt(uv);
  float3 T = normalize(abs(N.z) < 0.9 ? cross(N, float3(0.0, 0.0, 1.0)) : cross(N, float3(1.0, 0.0, 0.0)));
  float3 B = cross(N, T);
  float n0 = Noise(pos.xy), n1 = Noise(pos.xy + 17.0);
  float occ = 0.0;
  [unroll] for (int i = 0; i < 4; ++i)
  {
    float u1 = frac(n0 + i * 0.25), u2 = frac(n1 + i * 0.618034);
    float r = sqrt(u1), phi = 6.2831853 * u2;
    float3 d = normalize(T * (r * cos(phi)) + B * (r * sin(phi)) + N * sqrt(max(0.0, 1.0 - u1)));
    RayDesc ray;
    ray.Origin = P + N * (0.003 * abs(P.z) + 1.0);
    ray.Direction = d;
    ray.TMin = 0.0;
    ray.TMax = prm.x;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(tlas, 0, 0xFD, ray);
    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      occ += 1.0 - 0.5 * q.CommittedRayT() / prm.x;
    }
  }
  return float4(saturate(1.0 - prm.y * occ / 4.0), g, 0.0, 1.0);
}
)HLSL";

    const char kLight[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || any(uv > 1.0))
  {
    return 1.0.xxxx;
  }
  float3 N = NormalAt(uv);
  float3 L = lit.xyz - P;
  float d = length(L);
  if (d > lit.w || d < 1.0)
  {
    return 1.0.xxxx;
  }
  L /= d;
  if (dot(N, L) <= 0.0)
  {
    return 1.0.xxxx; // facing away: Rare's own N.L is 0 there
  }
  RayDesc ray;
  ray.Origin = P + N * (0.003 * abs(P.z) + 1.0);
  ray.Direction = L;
  ray.TMin = 0.0;
  ray.TMax = max(d - 30.0, 0.0); // the lamp's own housing (the light sits inside it) is not an occluder
  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0xFD, ray);
  q.Proceed();
  // (styles fix) prm.x: the shadow's strength (a light gaining / losing its shadow slot fades)
  return (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1.0 - prm.x : 1.0).xxxx;
}
)HLSL";

    const char kReflect[] = R"HLSL(
float4 Reflect(float4 pos);
float4 Rim(float4 pos);
// (styles, Tue 1 Dec) the late-90s CG render style: the rim (below), then a grade: richer colour and a gentle
// S-curve around mid-grey, in the back buffer's display values (cg.z = 0: none).
float4 Sgi(float4 pos, float4 r);
float4 main(float4 pos : SV_Position) : SV_Target
{
  float4 r = Rim(pos);
  if (sgi.x > 0.5 && int(dbg.x + 0.5) == 0)
  {
    return Sgi(pos, r);
  }
  if (cg.z <= 0.0 || int(dbg.x + 0.5) != 0)
  {
    return r;
  }
  float3 c = saturate(r.rgb);
  float l = dot(c, float3(0.2126, 0.7152, 0.0722));
  c = saturate(lerp(l.xxx, c, 1.0 + 0.3 * cg.z));
  float3 s = c * c * (3.0 - 2.0 * c); // smoothstep curve
  c = lerp(c, s, 0.25 * cg.z);
  return float4(c, r.a);
}
// (Wed 2 Dec) the late-90s SGI render style, after the mirror and the rim: Rare's normal-map relief embossed (clamped),
// a tight chrome / wet sheen on characters and glossy materials, a halo round the brightest parts of the picture, then
// the grade: cool blue / purple fill in the shadows, warm orange key in the lights, deep contrast, near-black shadows.
float4 Sgi(float4 pos, float4 r)
{
  float2 uv = SceneUv(pos);
  float3 c = r.rgb;
  float3 P = ViewPos(uv);
  bool surface = P.z > -1e6 && P.z < -70.0; // not the sky, not the gun
  if (surface && prm.w > 0.5)
  {
    float zf = FinZ(uv);
    surface = abs(zf - P.z) <= 0.01 * abs(P.z) + 2.0; // a G-buffer surface (not water, glass)
  }
  float3 key = normalize(float3(0.45, 0.75, 0.5)); // the key light: from above, right, in front (view space)
  if (surface)
  {
    float3 N = NormalAt(uv);
    float2 o = 3.0 * PxUv();
    float3 Nb = normalize(NormalAt(uv + float2(o.x, 0.0)) + NormalAt(uv - float2(o.x, 0.0)) +
                          NormalAt(uv + float2(0.0, o.y)) + NormalAt(uv - float2(0.0, o.y)));
    // the relief: how much the bump turns the surface towards the key compared with its smoothed self
    float relief = clamp(dot(N - Nb, key) * 1.6 * sgi.y, -0.22, 0.22);
    c *= 1.0 + relief;
    // the sheen: characters (object id bit 15) and Rare's glossy materials
    float expo = round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0);
    float glossy = smoothstep(24.0, 96.0, expo);
    float chr = 0.0;
    if (cg.w > 0.5)
    {
      float2 isz = float2(rimc.w, cg.w);
      chr = (t_ids.Load(int3(min(uv * isz, isz - 1.0), 0)) & 0x8000u) != 0u ? 1.0 : 0.0;
    }
    float3 V = normalize(P);
    float3 R = reflect(V, N);
    float lobe = pow(saturate(dot(R, key)), 32.0) + 0.5 * pow(saturate(dot(R, normalize(float3(-0.6, 0.5, 0.6)))), 20.0);
    float amt = saturate(max(chr, glossy)) * sgi2.x;
    c += lobe * amt * float3(1.0, 0.93, 0.85) * 1.2;
  }
  // the halo: the picture's brightest parts (lamps, flames, screens, energy) spread a little
  if (sgi.z > 0.0)
  {
    float3 halo = 0.0;
    float2 hs = float2(0.012, 0.012 * size.x * size.w);
    [unroll] for (int i = 0; i < 8; ++i)
    {
      float a = 0.785398 * float(i);
      float2 d = float2(cos(a), sin(a)) * hs;
      float3 s1 = t_a.SampleLevel(s_lin, uv + d, 0.0).rgb, s2 = t_a.SampleLevel(s_lin, uv + 2.2 * d, 0.0).rgb;
      halo += max(s1 - 0.72, 0.0) + 0.6 * max(s2 - 0.72, 0.0);
    }
    c += halo * (0.18 * sgi.z);
  }
  c = saturate(c);
  // the grade
  float g = sgi.w;
  float l = dot(c, float3(0.2126, 0.7152, 0.0722));
  c = saturate(lerp(l.xxx, c, 1.0 + 0.45 * g));                          // richer colour
  float sh = 1.0 - smoothstep(0.05, 0.45, l), hi = smoothstep(0.45, 0.95, l);
  // (tuned Wed 2 Dec: the tints keep the luminance; the first pass crushed night levels to black)
  c *= lerp(1.0.xxx, float3(0.88, 0.96, 1.32), sh * 0.6 * g);              // cool blue / purple fill in the shadows
  c *= lerp(1.0.xxx, float3(1.16, 1.0, 0.78), hi * 0.5 * g);               // warm key in the lights
  c = saturate(c);
  float3 s = c * c * (3.0 - 2.0 * c);
  c = lerp(c, s, 0.3 * g);                                                 // deeper contrast round the middle
  c = lerp(c, c * smoothstep(0.0, 0.06, c), 0.5 * g);                      // the darkest shadows to near black
  return float4(saturate(c), r.a);
}
// A smooth coloured rim where a surface turns away from the camera, strongest at silhouettes against a farther
// background (characters and props stand out, flat walls barely).
float4 Rim(float4 pos)
{
  float4 r = Reflect(pos);
  int dview = int(dbg.x + 0.5);
  if (cg.y <= 0.0 || (dview != 0 && dview != 7))
  {
    return r;
  }
  float2 uv = SceneUv(pos);
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || P.z > -70.0)
  {
    return r; // the sky, the gun
  }
  if (prm.w > 0.5)
  {
    float zf = FinZ(uv);
    if (abs(zf - P.z) > 0.01 * abs(P.z) + 2.0)
    {
      return r; // water, glass: no G-buffer surface here
    }
  }
  float3 N = NormalAt(uv); // the same decode and sign as the reflections
  float facing = saturate(dot(N, -normalize(P)));
  // (night fix, Tue 1 Dec) The rim is a thin edge only: a band of ~4 px (1080p) where the depth really breaks (an
  // outline against a farther background), stronger at grazing angles, near zero facing the camera, clamped. A face
  // seen at a grazing angle has no depth break inside it, so it can never fill (before: every turned-away face of a
  // tagged object filled with rim light: the Nightclub's crates turned chalky white).
  float2 o = 4.0 * size.y / 1080.0 * PxUv();
  float zl = ViewZ(uv - float2(o.x, 0.0)), zr = ViewZ(uv + float2(o.x, 0.0));
  float zu = ViewZ(uv - float2(0.0, o.y)), zd = ViewZ(uv + float2(0.0, o.y));
  float zfar = min(min(zl, zr), min(zu, zd)); // view z is negative: the smallest is the farthest
  float sil = smoothstep(0.03, 0.15, (P.z - zfar) / abs(P.z));
  float rim = sil * lerp(0.35, 1.0, smoothstep(0.7, 0.15, facing)) * (0.12 + 0.88 * saturate(N.y + 0.25)); // lit from above
  // characters and props on bones (bit 15 of the object id) get it full; the level only faintly
  float objw = 0.06;
  if (cg.w > 0.5)
  {
    float2 isz = float2(rimc.w, cg.w);
    uint id = t_ids.Load(int3(min(uv * isz, isz - 1.0), 0));
    objw = (id & 0x8000u) != 0u ? 1.3 : objw;
  }
  float w = saturate(rim * cg.y * objw) * 0.8; // clamped: a rim never whites a pixel out
  if (dview == 7)
  {
    // the rim's inputs (styles debug): red = a character pixel (id bit 15), green = the rim's amount, blue = ids present
    uint idd = cg.w > 0.5 ? t_ids.Load(int3(min(uv * float2(rimc.w, cg.w), float2(rimc.w, cg.w) - 1.0), 0)) : 0u;
    return float4((idd & 0x8000u) != 0u ? 1.0 : 0.0, (idd & 0x3FFFu) != 0u ? 0.6 : 0.0, saturate(w) + (cg.w > 0.5 ? 0.15 : 0.0), r.a);
  }
  return float4(r.rgb + rimc.rgb * w, r.a);
}

float4 Reflect(float4 pos)
{
  float2 uv = SceneUv(pos);
  float4 c4 = t_a.Load(int3(pos.xy, 0));
  int view = int(dbg.x + 0.5);
  float3 P = ViewPos(uv);
  if (P.z < -1e6)
  {
    return view == 5 ? float4(0.0, 0.0, 0.0, c4.a) : c4;
  }
  if (view == 6)
  {
    // Diagnostic: a primary ray through the pixel; green = the scene's distance agrees with the G-buffer's, red = not,
    // black = no hit.
    RayDesc pr;
    pr.Origin = float3(0.0, 0.0, 0.0);
    pr.Direction = normalize(P);
    pr.TMin = 1.0;
    pr.TMax = 1e6;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> pq;
    pq.TraceRayInline(tlas, 0, 0xFD, pr);
    pq.Proceed();
    if (pq.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      return float4(0.0, 0.0, 0.0, c4.a);
    }
    // left half: the ratio (scene / G-buffer distance) as grey (0.5 = equal); right half: agreement (green) or not (red)
    float ratio = pq.CommittedRayT() / length(P);
    float e = abs(ratio - 1.0);
    return uv.x < 0.5 ? float4((0.5 * ratio).xxx, c4.a) : float4(saturate(e * 10.0), saturate(1.0 - e * 10.0), 0.0, c4.a);
  }
  // Forward-drawn surfaces (water with Rare's planar reflection, glass, foliage) stay Rare's.
  if (prm.w > 0.5)
  {
    float zf = FinZ(uv);
    if (abs(zf - P.z) > 0.01 * abs(P.z) + 2.0)
    {
      return view == 5 ? float4(0.0, 0.0, 0.0, c4.a) : c4;
    }
  }
  float expo = round(t_nrm.SampleLevel(s_pt, uv, 0.0).x * 255.0);
  float gloss = smoothstep(prm.y, prm.z, expo);
  if (gloss <= 0.001)
  {
    return view == 5 ? float4(0.0, 0.0, 0.0, c4.a) : c4;
  }
  // the gun (view model, under 70 cm) keeps Rare's shading
  if (P.z > -70.0)
  {
    return view == 5 ? float4(0.0, 0.0, 0.0, c4.a) : c4;
  }
  float3 N = NormalAt(uv);
  // a busy normal map (rough stone, grating) would sparkle: fade where the neighbours' normals disagree
  float2 px2 = 2.0 * PxUv();
  float agree = min(min(dot(N, NormalAt(uv + float2(px2.x, 0.0))), dot(N, NormalAt(uv - float2(px2.x, 0.0)))),
                    min(dot(N, NormalAt(uv + float2(0.0, px2.y))), dot(N, NormalAt(uv - float2(0.0, px2.y)))));
  gloss *= smoothstep(0.9, 0.99, agree);
  if (gloss <= 0.001)
  {
    return view == 5 ? float4(0.0, 0.0, 0.0, c4.a) : c4;
  }
  float3 V = normalize(P);
  float3 R = reflect(V, N);
  RayDesc ray;
  ray.Origin = P + N * (0.002 * abs(P.z) + 1.0);
  ray.Direction = R;
  ray.TMin = 0.0;
  ray.TMax = 6000.0;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
  q.TraceRayInline(tlas, 0, 0xFD, ray);
  q.Proceed();
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return view == 5 ? float4(0.0, 0.0, 0.0, c4.a) : c4; // nothing (sky, or outside the captured scene): Rare's own
  }
  float t = q.CommittedRayT();
  float3 H = ray.Origin + R * t;
  uint g = q.CommittedGeometryIndex();
  uint a = (geo.Load(g * 4) + q.CommittedPrimitiveIndex() * 3) * 12;
  float3 A = asfloat(vtx.Load3(a)), B = asfloat(vtx.Load3(a + 12)), C = asfloat(vtx.Load3(a + 24));
  float3 Nh = normalize(cross(B - A, C - A));
  Nh = dot(Nh, R) > 0.0 ? -Nh : Nh;
  float3 col;
  float2 hq = ToUv(H);
  bool onscreen = all(hq > 0.0) && all(hq < 1.0) && H.z < -1.0;
  // (styles fix) how far inside the screen the hit is: the on-screen colour fades into the off-screen one over the
  // edge band, so a hit leaving the screen while the camera turns does not pop
  float edge_w = onscreen ? saturate(min(min(hq.x, 1.0 - hq.x), min(hq.y, 1.0 - hq.y)) * 10.0) : 0.0;
  if (onscreen)
  {
    onscreen = abs(ViewZ(hq) - H.z) < 0.02 * abs(H.z) + 5.0;
    if (onscreen && prm.w > 0.5)
    {
      // the final depth too: something drawn after the G-buffer (the gun, glass, water) covers the hit in the picture
      float zf = FinZ(hq);
      onscreen = abs(zf - H.z) < 0.02 * abs(H.z) + 5.0;
    }
  }
  // Off screen (styles fix, Tue 1 Dec): the hit lit from its own face by Rare's sky / ground / sun light (a grey
  // surface), NOT Rare's picture at the nearest screen edge: that colour moved with the camera, so the reflection slid
  // when the camera pitched. Nothing here depends on where the camera points, only on the hit.
  float hemi_o = dot(Nh, up.xyz) * 0.5 + 0.5;
  float3 off_col = (lerp(hlo.rgb, hhi.rgb, hemi_o) + sunc.rgb * saturate(dot(Nh, sun.xyz))) * 0.35;
  off_col = pow(saturate(off_col), 1.0 / max(dbg.y, 0.1)); // into the back buffer's (display) values
  if (onscreen)
  {
    float3 on_col = t_a.SampleLevel(s_lin, hq, 0.0).rgb;
    if (sgi.x > 0.5)
    {
      // (Wed 2 Dec) SGI: blurred by Rare's roughness (a lower exponent = a wider lobe), more for a farther hit
      float rough = 1.0 - smoothstep(64.0, 200.0, expo);
      float2 br = rough * 0.03 * saturate(t / (t + abs(P.z))) * float2(1.0, size.x * size.w);
      on_col = 0.2 * (on_col + t_a.SampleLevel(s_lin, hq + float2(br.x, br.y), 0.0).rgb +
                      t_a.SampleLevel(s_lin, hq + float2(-br.x, br.y), 0.0).rgb +
                      t_a.SampleLevel(s_lin, hq + float2(br.x, -br.y), 0.0).rgb +
                      t_a.SampleLevel(s_lin, hq + float2(-br.x, -br.y), 0.0).rgb);
    }
    col = lerp(off_col, on_col, edge_w); // the hit is in Rare's own picture: Rare's shading
  }
  else
  {
    col = off_col;
  }
  float fres = 0.04 + 0.96 * pow(1.0 - saturate(dot(-V, N)), 5.0);
  float f = saturate(prm.x * gloss * lerp(0.35, 1.0, fres)) * lerp(0.6, 1.0, edge_w);
  if (view == 5)
  {
    return float4(col * (onscreen ? 1.0 : float3(0.6, 0.6, 1.0)), c4.a);
  }
  if (sgi.x > 0.5)
  {
    // (Wed 2 Dec) SGI: the mirror REPLACES Rare's surface (its own fake reflection and highlight included) by how
    // polished it is and the viewing angle (Fresnel: strong at grazing angles, faint head-on); a polished floor keeps a
    // least share seen from above
    float floor_w = smoothstep(0.8, 0.95, dot(N, up.xyz)) * gloss * sgi2.y;
    float fs = saturate(max(gloss * lerp(0.06, 1.0, fres), floor_w)) * lerp(0.6, 1.0, edge_w);
    return float4(lerp(c4.rgb, col, fs), c4.a);
  }
  // over Rare's picture, not instead of it: Rare's own highlight stays (half of the surface under the mirror kept;
  // the cg90 preset's reflection strength replaces up to 80 %)
  return float4(c4.rgb * (1.0 - cg.x * f) + col * f, c4.a);
}
)HLSL";


    // (Wed 2 Dec) The path-tracing experiment's passes (native_pt_Wed02Dec.h): hit surfaces with Rare's textures and
    // lights, the debug views, one bounce into Rare's ambient term and its filters. Own root signature (root_pt).
    const char kPtCommon[] = R"HLSL(
ByteAddressBuffer so : register(t8);    // the capture: clip position (16 bytes) + the mesh UV (8) per vertex
ByteAddressBuffer mats : register(t9);  // per geometry (48 bytes): texture index, flags (1 known, 2 texture, 4 tint, 8 constant), colour
ByteAddressBuffer lts : register(t10);  // per local light (64 bytes): view position, colour (w: a spot), fall-off, cone axis
Texture2D<float4> t_b : register(t11);
Texture2D<float4> t_c : register(t12);
Texture2D<float4> albedo_tex[1024] : register(t0, space1);
TextureCube<float4> sky_sharp : register(t18); // (Fri 4 Dec) Rare's sky picture (picture values)
TextureCube<float4> sky_soft : register(t19);  // the same, small and without the moon / sun disc
ByteAddressBuffer sec2 : register(t22); // (Sat 5 Dec, evening) the second per-vertex slot: a second texture coordinate (8 bytes a vertex), by the piece's place in its material record
ByteAddressBuffer svtx : register(t17); // (day) the static level scene: world position (12 bytes) + mesh UV (8) per vertex
Texture2D<float4> t_d : register(t20);
Texture2D<float4> t_e : register(t21); // (part 5) the share a surface sends back as a mirror (the composite)
SamplerState s_wrap : register(s2);
// prm: x the view / pass flag, y strength or step, z the frame counter, w the local lights; lit.rgb: Rare's sun
// shadow-side colour (c[3]); cg: x bounce rays, zw the half-resolution size
struct PtHit
{
  float3 P;
  float3 N;
  float3 Ng; // (Tue 8 Dec, TRACK B) the triangle's own normal, towards the ray's side (N: a model's smooth normal, a bump map's)
  float2 tuv;
  float3 albedo;
  uint flags;
  float3 emissive; // (Thu 3 Dec) Rare's self-illumination for this material (flag 16), else 0
  float3 f0;       // (Thu 3 Dec) Rare's specular reflectance seen head-on
  float spec;      // (day) Rare's specular strength
  float3 env;      // (day) Rare's environment term's weight (0: the material has none)
  float3 envm;     // (part 2) Rare's painted reflection map's mean colour (x < 0: not known)
  float va;        // (Sun 6 Dec) water: its per-vertex see-through value (1: none)
  float expo;      // (Sun 6 Dec, B group 2) Rare's specular exponent from its surface program (0..255; -1 = not known)
  float efrom;     // Rare's exponent from which a surface starts to reflect (pdz_pt_full_reflection_gloss_from_Thu03Dec)
  uint phys;       // (Mon 7 Dec, pdz_pt_data_tables_Mon07Dec) the materials table's kind: 0 Rare's rule, 1 dielectric, 3 metal
  float3 rare;     // (Tue 8 Dec, TRACK B) a character table's non-metal: Rare's own highlight there (strength x mask x colour), 0 else
  float3 Po;       // (Wed 9 Dec, TRACK B: pdz_pt_terminator_Wed09Dec) where its shadow rays start from (Hanika's point; P without it)
};
static float pt_bump = 0.0; // (Sat 5 Dec) 1 / -1: the surface hit has its bump map's direction too (the sign: which way the picture's up runs)
// (Tue 8 Dec, TRACK B, the character materials table) a character piece's roughness range (bit 30 of its record's mask-map
// word; the least and the greatest roughness x 63 in bits 16-21 and 22-27): Rare's gloss exponent kept inside it. A
// highlight of exponent n as a GGX surface: roughness = (2 / (n + 2))^(1/4), so n = 2 / roughness^4 - 2
float PtCharGloss(uint cw, float expo)
{
  if (((cw >> 16) & 0xFFFu) == 0u)
  {
    return expo; // (a row with no roughness range: Rare's gloss as it is)
  }
  float r_lo = max(float((cw >> 16) & 63u) / 63.0, 0.05), r_hi = max(float((cw >> 22) & 63u) / 63.0, 0.05);
  float n_hi = clamp(2.0 / (r_lo * r_lo * r_lo * r_lo) - 2.0, 1.0, 255.0), n_lo = clamp(2.0 / (r_hi * r_hi * r_hi * r_hi) - 2.0, 1.0, 255.0);
  return clamp(expo, n_lo, n_hi);
}
// (Wed 9 Dec, TRACK B) the static level scene's per-vertex normals (pdz_pt_smooth_normals_Wed09Dec, pdz_pt_terminator_Wed09Dec:
// rf2.x bits 22 / 23): after its vertices in svtx, world space, octahedral (0 = none known)
#define PT_SNRM_BASE 360000000u
bool PtSmoothOn() { return ((uint(rf2.x + 0.5) >> 22) & 1u) != 0u; }
bool PtTerminatorOn() { return ((uint(rf2.x + 0.5) >> 23) & 1u) != 0u; }
float3 PtOctUnpack(uint u)
{
  float2 e = (float2(float(u & 0xFFFFu), float(u >> 16)) - 1.0) / 65534.0 * 2.0 - 1.0;
  float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
  float k = saturate(-n.z);
  n.x += n.x >= 0.0 ? -k : k;
  n.y += n.y >= 0.0 ? -k : k;
  return normalize(n);
}
// the three corners of a hit triangle and their own normals (view space), turned to the side of Ng (the triangle's normal
// towards the ray); false where the triangle has no normals of its own
bool PtCorners(uint gi, uint prim, float3 Ng, out float3 A, out float3 B, out float3 C, out float3 na, out float3 nb, out float3 nc)
{
  uint gf = geo.Load(gi * 4);
  A = B = C = na = nb = nc = float3(0.0, 0.0, 0.0);
  if (gf & 0x80000000u)
  {
    uint v0 = (gf & 0x7FFFFFFFu) + prim * 3;
    uint3 pk = uint3(svtx.Load(PT_SNRM_BASE + v0 * 4), svtx.Load(PT_SNRM_BASE + v0 * 4 + 4), svtx.Load(PT_SNRM_BASE + v0 * 4 + 8));
    if (pk.x == 0u || pk.y == 0u || pk.z == 0u)
    {
      return false;
    }
    float3 wa = asfloat(svtx.Load3(v0 * 20)), wb = asfloat(svtx.Load3(v0 * 20 + 20)), wc = asfloat(svtx.Load3(v0 * 20 + 40));
    A = float3(dot(w2v[0].xyz, wa) + w2v[0].w, dot(w2v[1].xyz, wa) + w2v[1].w, dot(w2v[2].xyz, wa) + w2v[2].w);
    B = float3(dot(w2v[0].xyz, wb) + w2v[0].w, dot(w2v[1].xyz, wb) + w2v[1].w, dot(w2v[2].xyz, wb) + w2v[2].w);
    C = float3(dot(w2v[0].xyz, wc) + w2v[0].w, dot(w2v[1].xyz, wc) + w2v[1].w, dot(w2v[2].xyz, wc) + w2v[2].w);
    float3 ua = PtOctUnpack(pk.x), ub = PtOctUnpack(pk.y), uc = PtOctUnpack(pk.z);
    na = float3(dot(w2v[0].xyz, ua), dot(w2v[1].xyz, ua), dot(w2v[2].xyz, ua));
    nb = float3(dot(w2v[0].xyz, ub), dot(w2v[1].xyz, ub), dot(w2v[2].xyz, ub));
    nc = float3(dot(w2v[0].xyz, uc), dot(w2v[1].xyz, uc), dot(w2v[2].xyz, uc));
  }
  else
  {
    uint v0 = gf + prim * 3;
    A = DynPos(asfloat(vtx.Load3(v0 * 12)));
    B = DynPos(asfloat(vtx.Load3(v0 * 12 + 12)));
    C = DynPos(asfloat(vtx.Load3(v0 * 12 + 24)));
    float2 nv[3] = {asfloat(so.Load2(v0 * 32 + 24)), asfloat(so.Load2(v0 * 32 + 56)), asfloat(so.Load2(v0 * 32 + 88))};
    if (all(nv[0] == 0.0) || all(nv[1] == 0.0) || all(nv[2] == 0.0))
    {
      return false;
    }
    float3 got[3];
    [unroll] for (int k = 0; k < 3; ++k)
    {
      float l2 = dot(nv[k], nv[k]);
      float2 xy = l2 > 1.0 ? nv[k] / sqrt(l2) : nv[k];
      float z = sqrt(saturate(1.0 - l2));
      float3 np = DynDir(float3(xy, z)), nm = DynDir(float3(xy, -z));
      float dp = dot(np, Ng), dm = dot(nm, Ng);
      got[k] = abs(dp) >= abs(dm) ? np : nm;
    }
    na = got[0];
    nb = got[1];
    nc = got[2];
  }
  na = normalize(dot(na, Ng) < 0.0 ? -na : na);
  nb = normalize(dot(nb, Ng) < 0.0 ? -nb : nb);
  nc = normalize(dot(nc, Ng) < 0.0 ? -nc : nc);
  return true;
}
// Hanika 2021 (Ray Tracing Gems II, ch. 4): the point P of the flat triangle moved up to each corner's tangent plane where it lies
// below it, mixed by the barycentrics: where the shading normals say the surface curves, the shadow ray leaves from the curve and
// does not meet the triangle's own neighbours (the facets' hard steps of light along the shadow's edge)
float3 PtTerminatorPoint(float3 P, float3 A, float3 B, float3 C, float3 na, float3 nb, float3 nc, float2 bc)
{
  float wa = 1.0 - bc.x - bc.y;
  float3 off = -wa * min(0.0, dot(P - A, na)) * na - bc.x * min(0.0, dot(P - B, nb)) * nb - bc.y * min(0.0, dot(P - C, nc)) * nc;
  return P + off;
}
// (Sat 12 Dec, PERFORMANCE: pdz_pt_cache_lite_Sat12Dec) what the caller needs of the hit; the rest is not worked out (its
// fields keep their starting values), and what is worked out is exactly the full call's (it hangs on none of the rest):
//   1 = a bounce's surface: no highlight map, gloss map or reflection maps (a bounce only reads the colour, the normals, the
//       flags and the glow);
//   2 = a ray that ends into the light cache, or a glow card: the place, the triangle's own normal, the flags and the GLOW only
//       (no colour, shaded normals or bump either).
// 0 everywhere else: the full surface, as ever
static uint pt_lite = 0u;
PtHit PtSurface(float3 O, float3 D, float t, uint gi, uint prim, float2 bc, float spread)
{
  PtHit h;
  h.va = 1.0;
  h.expo = -1.0;
  h.rare = float3(0.0, 0.0, 0.0);
  h.efrom = 12.0;
  h.phys = 0u;
  // (Sat 12 Dec, performance) pt_lite 2 in full: not where Rare's parallax moves the place the GLOW map is read at (that needs the
  // shaded normal; such a piece is worked out as far as the glow needs)
  const uint lite_pxw = mats.Load(gi * 96 + 80);
  const bool lite2 = pt_lite >= 2u && ((lite_pxw & 0x7FFu) == 0u || (lite_pxw & 0x200000u) == 0u);
  // gi: the hit's instance number + its geometry number (the static level scene's geometries come first)
  uint gf = geo.Load(gi * 4);
  float3 A, B, C;
  float2 ua, ub, uc;
  if (gf & 0x80000000u)
  {
    uint v0 = (gf & 0x7FFFFFFFu) + prim * 3;
    float3 wa = asfloat(svtx.Load3(v0 * 20)), wb = asfloat(svtx.Load3(v0 * 20 + 20)), wc = asfloat(svtx.Load3(v0 * 20 + 40));
    A = float3(dot(w2v[0].xyz, wa) + w2v[0].w, dot(w2v[1].xyz, wa) + w2v[1].w, dot(w2v[2].xyz, wa) + w2v[2].w);
    B = float3(dot(w2v[0].xyz, wb) + w2v[0].w, dot(w2v[1].xyz, wb) + w2v[1].w, dot(w2v[2].xyz, wb) + w2v[2].w);
    C = float3(dot(w2v[0].xyz, wc) + w2v[0].w, dot(w2v[1].xyz, wc) + w2v[1].w, dot(w2v[2].xyz, wc) + w2v[2].w);
    ua = asfloat(svtx.Load2(v0 * 20 + 12));
    ub = asfloat(svtx.Load2(v0 * 20 + 32));
    uc = asfloat(svtx.Load2(v0 * 20 + 52));
  }
  else
  {
    uint v0 = gf + prim * 3;
    A = DynPos(asfloat(vtx.Load3(v0 * 12)));
    B = DynPos(asfloat(vtx.Load3(v0 * 12 + 12)));
    C = DynPos(asfloat(vtx.Load3(v0 * 12 + 24)));
    ua = asfloat(so.Load2(v0 * 32 + 16));
    ub = asfloat(so.Load2(v0 * 32 + 48));
    uc = asfloat(so.Load2(v0 * 32 + 80));
  }
  h.P = O + D * t;
  h.Po = h.P;
  float3 n = cross(B - A, C - A);
  float wa = length(n);
  h.N = n / max(wa, 1e-12);
  h.N = dot(h.N, D) > 0.0 ? -h.N : h.N;
  h.Ng = h.N;
  // (Wed 9 Dec, TRACK B: pdz_pt_smooth_normals_Wed09Dec / pdz_pt_terminator_Wed09Dec) the triangle's corners' own normals: the level's
  // surfaces shaded round, as Rare's raster shades them (they were flat: each facet of a rock lit on its own), and Hanika's start
  // for shadow rays
  // (Sat 19 Dec night, item D, the tester: "the reflected model looks bad, like a low-poly version": the Bridge's cliffs in the canyon water,
  // pdz_pt_mirror_round_Sat19Dec, fri.w 16, set in the passes that trace mirrors, water and glass only) what a reflection meets had its
  // flat triangles' normals since the two switches above left the preset: both for reflections alone. A triangle whose corners'
  // normals do not agree with it (the Outpost's gold domes came out blotchy) stays flat
  [branch] if (!lite2 && (fri.w & 16u) != 0u && (gf & 0x80000000u) != 0u && !PtSmoothOn())
  {
    float3 cA, cB, cC, na, nb, nc;
    if (PtCorners(gi, prim, h.Ng, cA, cB, cC, na, nb, nc) && min(dot(na, h.Ng), min(dot(nb, h.Ng), dot(nc, h.Ng))) > 0.5)
    {
      float3 sm = normalize((1.0 - bc.x - bc.y) * na + bc.x * nb + bc.y * nc);
      h.N = dot(sm, D) < 0.0 ? sm : h.N;
      h.Po = PtTerminatorPoint(h.P, cA, cB, cC, na, nb, nc, bc);
    }
  }
  [branch] if (!lite2 && (PtSmoothOn() || PtTerminatorOn()))
  {
    float3 cA, cB, cC, na, nb, nc;
    if (PtCorners(gi, prim, h.Ng, cA, cB, cC, na, nb, nc))
    {
      if (PtSmoothOn() && (gf & 0x80000000u))
      {
        float3 sm = normalize((1.0 - bc.x - bc.y) * na + bc.x * nb + bc.y * nc);
        h.N = dot(sm, h.Ng) > 0.4 && dot(sm, D) < 0.0 ? sm : h.N;
      }
      if (PtTerminatorOn())
      {
        h.Po = PtTerminatorPoint(h.P, cA, cB, cC, na, nb, nc, bc);
      }
    }
  }
  if (!lite2 && !(gf & 0x80000000u))
  {
    // (Fri 4 Dec, part 4) the model's own normals (Rare's G-buffer program gets x and y in view space; z's sign is the one
    // that agrees with the triangle): round limbs, not facets
    uint v0 = gf + prim * 3;
    float2 nv[3] = {asfloat(so.Load2(v0 * 32 + 24)), asfloat(so.Load2(v0 * 32 + 56)), asfloat(so.Load2(v0 * 32 + 88))};
    if (any(nv[0] != 0.0) && any(nv[1] != 0.0) && any(nv[2] != 0.0))
    {
      float3 sm = float3(0.0, 0.0, 0.0);
      float bw[3] = {1.0 - bc.x - bc.y, bc.x, bc.y};
      [unroll] for (int k = 0; k < 3; ++k)
      {
        float l2 = dot(nv[k], nv[k]);
        float2 xy = l2 > 1.0 ? nv[k] / sqrt(l2) : nv[k];
        float z = sqrt(saturate(1.0 - l2));
        float3 np = DynDir(float3(xy, z)), nm = DynDir(float3(xy, -z));
        float dp = dot(np, h.N), dm = dot(nm, h.N);
        sm += bw[k] * (abs(dp) >= abs(dm) ? (dp < 0.0 ? -1.0 : 1.0) * np : (dm < 0.0 ? -1.0 : 1.0) * nm);
      }
      sm = normalize(sm);
      h.N = dot(sm, h.N) > 0.4 && dot(sm, D) < 0.0 ? sm : h.N;
    }
  }
  h.tuv = ua + bc.x * (ub - ua) + bc.y * (uc - ua);
  // (Sat 5 Dec, evening) the second per-vertex slot: the coordinate Rare's material program reads its gloss map (1), its
  // reflection mask (2) or its glow map (4) with, where that is not the colour's. sw.x: the piece's place + 1 (0 = none)
  uint2 sw = mats.Load2(gi * 96 + 72);
  const uint gw = sw.y; // (Sun 6 Dec) its upper bits: Rare's gloss (PtSurface below)
  float2 qa = ua, qb = ub, qc = uc, tuv2 = h.tuv;
  if (sw.x != 0u)
  {
    uint q0 = (sw.x - 1u + prim * 3u) * 8u;
    qa = asfloat(sec2.Load2(q0));
    qb = asfloat(sec2.Load2(q0 + 8u));
    qc = asfloat(sec2.Load2(q0 + 16u));
    tuv2 = qa + bc.x * (qb - qa) + bc.y * (qc - qa);
  }
  else
  {
    sw.y = 0u;
  }
  if (sw.y & 16u)
  {
    // (Sun 6 Dec) water: the second slot holds z, w of its interpolator; w is the per-vertex see-through value
    h.va = saturate(tuv2.y);
  }
  if (sw.y & 8u)
  {
    // the piece's surface draw gave no coordinate: its colour texture's own, from Rare's material-pass draw
    ua = qa;
    ub = qb;
    uc = qc;
    h.tuv = tuv2;
  }
  // (Sun 6 Dec, B group 3) Rare's parallax (pdz_pt_hit_parallax_Sun06Dec): its programs move the coordinate by a height map,
  // uv' = uv + (h + bias) x scale x (E.T, -E.B), E towards the eye, T / B the surface's texture directions (the record's bit 31:
  // the second the other way round); bits 16.. say which maps are read at the moved place
  const uint pxw = mats.Load(gi * 96 + 80);
  float2 puv = h.tuv;
  [branch] if ((pxw & 0x7FFu) != 0u && !lite2) // (pt_lite 2: only where the glow map is read at the moved place)
  {
    float2 p1 = ub - ua, p2 = uc - ua;
    float pdet = p1.x * p2.y - p1.y * p2.x;
    float3 Tp = ((B - A) * p2.y - (C - A) * p1.y) / pdet, Bp = ((C - A) * p1.x - (B - A) * p2.x) / pdet;
    Tp -= h.N * dot(h.N, Tp);
    Bp -= h.N * dot(h.N, Bp);
    float lt = length(Tp), lp = length(Bp);
    if (abs(pdet) > 1e-12 && lt > 1e-9 && lp > 1e-9)
    {
      Texture2D<float4> hx = albedo_tex[NonUniformResourceIndex((pxw & 0x7FFu) - 1u)];
      float hw, hh;
      hx.GetDimensions(hw, hh);
      float hl = 0.5 * log2(max(abs(pdet) * hw * hh / max(wa, 1e-6) * spread * t * spread * t, 1e-8));
      float4 hs = hx.SampleLevel(s_wrap, h.tuv, max(hl, 0.0));
      uint hc = (pxw >> 11) & 3u;
      float hv = hc == 0u ? hs.x : hc == 1u ? hs.y : hc == 2u ? hs.z : hs.w;
      float sB = (pxw & 0x80000000u) != 0u ? -1.0 : 1.0;
      puv = h.tuv + (hv + asfloat(mats.Load(gi * 96 + 88))) * asfloat(mats.Load(gi * 96 + 84)) * float2(dot(-D, Tp / lt), -sB * dot(-D, Bp / lp));
    }
  }
  uint2 m0 = mats.Load2(gi * 96);
  float3 mc = asfloat(mats.Load3(gi * 96 + 8));
  h.flags = m0.y;
  h.albedo = float3(0.5, 0.5, 0.5);
  h.emissive = float3(0.0, 0.0, 0.0);
  if (lite2)
  {
  }
  else if (m0.y & 2u)
  {
    Texture2D<float4> tx = albedo_tex[NonUniformResourceIndex(m0.x)];
    float tw, th;
    tx.GetDimensions(tw, th);
    float2 du = ub - ua, dv = uc - ua;
    float texels = abs(du.x * dv.y - du.y * dv.x) * tw * th; // the triangle's texels (x2) over its area (x2)
    float foot = spread * t;
    float lod = 0.5 * log2(max(texels / max(wa, 1e-6) * foot * foot, 1e-8));
    float4 a = tx.SampleLevel(s_wrap, (pxw & 0x10000u) != 0u ? puv : h.tuv, max(lod, 0.0));
    h.albedo = a.rgb;
    if (m0.y & 4u)
    {
      h.albedo *= lerp(float3(1.0, 1.0, 1.0), mc, a.a); // Rare's tint, masked by the albedo's alpha
    }
  }
  else if (m0.y & 8u)
  {
    h.albedo = mc;
  }
  h.f0 = asfloat(mats.Load3(gi * 96 + 32));
  h.spec = asfloat(mats.Load(gi * 96 + 64));
  uint st = mats.Load(gi * 96 + 44);
  uint bt = st >> 16;
  st &= 0xFFFFu;
  [branch] if (!lite2 && pt_bump != 0.0 && bt != 0u)
  {
    float2 u1 = ub - ua, u2 = uc - ua;
    float det = u1.x * u2.y - u1.y * u2.x;
    float3 Tb = ((B - A) * u2.y - (C - A) * u1.y) * (det < 0.0 ? -1.0 : 1.0), Bb = ((C - A) * u1.x - (B - A) * u2.x) * (det < 0.0 ? -pt_bump : pt_bump);
    Tb -= h.N * dot(h.N, Tb);
    Bb -= h.N * dot(h.N, Bb);
    float lt = length(Tb), lb = length(Bb);
    if (abs(det) > 1e-12 && lt > 1e-9 && lb > 1e-9)
    {
      Texture2D<float4> bx = albedo_tex[NonUniformResourceIndex(bt - 1u)];
      float bw, bh;
      bx.GetDimensions(bw, bh);
      float bl = 0.5 * log2(max(abs(det) * bw * bh / max(wa, 1e-6) * spread * t * spread * t, 1e-8));
      float2 bu = (pxw & 0x20000u) != 0u ? puv : h.tuv;
      float2 b2 = bx.SampleLevel(s_wrap, bu, max(bl, 0.0)).xy * 2.0 - 1.0;
      float bz = sqrt(saturate(1.0 - dot(b2, b2)));
      // (Sun 6 Dec, B group 4) Rare's detail normal map (pdz_pt_hit_detail_normals_Sun06Dec): read at the main coordinate swapped
      // (v, u) x its scale, its xy x the weight added to the main map's; the z stays the main map's, then normalised, as Rare does
      uint dtw = mats.Load(gi * 96 + 92);
      [branch] if ((dtw & 0x7FFu) != 0u)
      {
        Texture2D<float4> dx = albedo_tex[NonUniformResourceIndex((dtw & 0x7FFu) - 1u)];
        float dw2, dh2;
        dx.GetDimensions(dw2, dh2);
        float dsc = float((dtw >> 16) & 255u) / 16.0;
        float dl = 0.5 * log2(max(abs(det) * dw2 * dh2 * dsc * dsc / max(wa, 1e-6) * spread * t * spread * t, 1e-8));
        float2 d2 = dx.SampleLevel(s_wrap, ((dtw & 0x800u) != 0u ? bu.yx : bu) * dsc, max(dl, 0.0)).xy * 2.0 - 1.0;
        b2 += d2 * (float(dtw >> 24) / 128.0);
      }
      float3 bn = normalize(b2.x * Tb / lt + b2.y * Bb / lb + bz * h.N);
      h.N = dot(bn, D) < -0.02 ? bn : h.N;
    }
  }
  uint ch_w0 = (m0.y & 512u) == 0u ? mats.Load(gi * 96 + 60) : 0u;
  // (a NON-METAL row: its F0 is a floor under Rare's own highlight. A metal row reads Rare's map as the level tables' metals do)
  bool ch_own = (ch_w0 & 0x40000000u) != 0u && ((mats.Load(gi * 96 + 92) >> 13) & 3u) == 1u;
  float3 ch_rare = float3(0.0, 0.0, 0.0); // (Rare's own highlight there: its strength x its map's mask x its map's colour)
  if (pt_lite != 0u)
  {
  }
  else if (st != 0u)
  {
    float4 sm = albedo_tex[NonUniformResourceIndex(st - 1u)].SampleLevel(s_wrap, (sw.y & 1u) ? tuv2 : (pxw & 0x80000u) != 0u ? puv : h.tuv, 0.0);
    // Rare's specular map: its colour, and its strength (alpha). (Tue 8 Dec, TRACK B) a character piece whose row of the
    // character table says what it is (bit 30 of the mask-map word, a kind in the detail word): the row's F0 is the least
    // it reflects (what any skin or cloth does), and Rare's own highlight (its strength x its map's colour: about 1 % on
    // skin, far more on a buckle or a wet lip) stands where it says more. The record's strength is still Rare's here
    // Rare's map's alpha is its highlight's mask (on Jo's face: the lips and eyes only): it scales Rare's highlight, not
    // the least any skin reflects
    // (and Rare's highlight counts with the share of the light its lobe carries, 8 / (n + 1) as in Rare's rule everywhere
    // else: set against the row's F0 once the gloss is known, below)
    if (ch_own)
    {
      ch_rare = h.spec * sm.a * sm.rgb;
      h.spec = 1.0;
    }
    else
    {
      h.f0 *= sm.rgb;
      h.spec *= sm.a;
    }
  }
  else if (ch_own)
  {
    h.spec = 1.0;
  }
  // (Sun 6 Dec, B group 2) Rare's gloss: the exponent its surface program writes (bit 32; pdz_pt_hit_gloss_Sun06Dec), a value
  // (bits 16-23) or a map's channel (bit 64: the map's table index + 1 in bits 16-26, the channel in 27-28) read with the
  // surface draw's coordinate, as Rare's light programs read it: the 8-bit value x 255
  if (pt_lite == 0u && (gw & 32u) != 0u)
  {
    h.efrom = float((gw >> 8) & 255u);
    if ((gw & 64u) == 0u)
    {
      h.expo = float((gw >> 16) & 255u);
    }
    else if ((gw & 8u) == 0u && ((gw >> 16) & 0x7FFu) - 1u < 1024u) // (Tue 8 Dec, the club hang: never past the table)
    {
      Texture2D<float4> gx = albedo_tex[NonUniformResourceIndex(((gw >> 16) & 0x7FFu) - 1u)];
      float gw2, gh2;
      gx.GetDimensions(gw2, gh2);
      float2 g1 = ub - ua, g2 = uc - ua;
      float gl = 0.5 * log2(max(abs(g1.x * g2.y - g1.y * g2.x) * gw2 * gh2 / max(wa, 1e-6) * spread * t * spread * t, 1e-8));
      float4 gs = gx.SampleLevel(s_wrap, (pxw & 0x40000u) != 0u ? puv : h.tuv, max(gl, 0.0));
      uint gc = (gw >> 27) & 3u;
      h.expo = round(saturate(gc == 0u ? gs.x : gc == 1u ? gs.y : gc == 2u ? gs.z : gs.w) * 255.0);
    }
  }
  h.env = asfloat(mats.Load3(gi * 96 + 48));
  h.phys = (mats.Load(gi * 96 + 92) >> 13) & 3u; // (Mon 7 Dec) the materials table (bits 13-14 of the detail word)
  if (h.expo >= 0.0 && (m0.y & 512u) == 0u)
  {
    uint ch_word = mats.Load(gi * 96 + 60); // (Tue 8 Dec, TRACK B) a character piece's gloss inside its row's range
    h.expo = (ch_word & 0x40000000u) != 0u ? PtCharGloss(ch_word, h.expo) : h.expo;
  }
  if (ch_own)
  {
    // (Rare's highlight with the share of the light its lobe carries, 8 / (n + 1), by the gloss the piece is traced with: the
    // row's range, so a lobe the row sharpens does not keep a broad lobe's strength; no gloss known: the row's roughest)
    // (the passes that know the pixel's own gloss, the reflection pass and the guides, set it against the row's F0 again
    // with that gloss: h.rare. Here, with no gloss known, the row's SMOOTHEST: never more than Rare meant)
    float ch_lo = float((ch_w0 >> 16) & 63u) / 63.0;
    float ch_n = h.expo >= 0.0 ? h.expo : ch_lo > 0.0 ? 2.0 / (ch_lo * ch_lo * ch_lo * ch_lo) - 2.0 : 0.0;
    h.rare = ch_rare;
    h.f0 = max(h.f0, ch_rare * min(1.0, 8.0 / (max(ch_n, 0.0) + 1.0)));
  }
  if (h.phys == 2u)
  {
    // (Mon 7 Dec, part 3, the tester's recipe) a metal tinted by its texture: F0 = the texture's colour (as stored) x Rare's
    // reflection strength (the record's F0), texel by texel
    h.f0 = saturate(h.albedo) * h.f0;
    h.phys = 3u;
  }
  uint em = mats.Load(gi * 96 + 68) & 0xFFFFu;
  h.envm = float3(-1.0, -1.0, -1.0);
  if (pt_lite == 0u && em != 0u && any(h.env > 0.0))
  {
    // (day) Rare's painted reflection map's mean colour: the weight means "times this picture", and the picture is dark
    Texture2D<float4> sm2 = albedo_tex[NonUniformResourceIndex(em - 1u)];
    float3 mean = float3(0.0, 0.0, 0.0);
    [unroll] for (int ey = 0; ey < 3; ++ey)
    {
      [unroll] for (int ex = 0; ex < 3; ++ex)
      {
        mean += sm2.SampleLevel(s_wrap, float2(0.25 + 0.25 * ex, 0.25 + 0.25 * ey), 4.0).rgb;
      }
    }
    h.envm = mean / 9.0; // (part 2: kept apart; the reflection pass decides what it means)
  }
  uint et = mats.Load(gi * 96 + 60);
  et = (m0.y & 512u) ? et : et & 0xFFFFu; // (Sat 5 Dec, batch 2: bit 31 marks the vault's wall panels, see PfReflectMain; a glass pane's record has other things here)
  if (pt_lite == 0u && et != 0u)
  {
    h.env *= albedo_tex[NonUniformResourceIndex(et - 1u)].SampleLevel(s_wrap, (sw.y & 2u) ? tuv2 : (pxw & 0x100000u) != 0u ? puv : h.tuv, 0.0).rgb; // Rare's reflection mask
  }
  if (m0.y & 16u)
  {
    // (Thu 3 Dec) a glowing material: Rare's glow colour (the material record's second colour) times its glow map
    h.emissive = asfloat(mats.Load3(gi * 96 + 20));
    uint gt = m0.y >> 16;
    if (gt != 0u)
    {
      // (Sat 5 Dec) as sharp as it is seen from where the ray comes (a lit sign in a mirror), at most as soft as before
      Texture2D<float4> gx = albedo_tex[NonUniformResourceIndex(gt - 1u)];
      float gw, gh;
      gx.GetDimensions(gw, gh);
      float2 gu = (sw.y & 4u) ? qb - qa : ub - ua, gv = (sw.y & 4u) ? qc - qa : uc - ua;
      float ga = abs(gu.x * gv.y - gu.y * gv.x);
      float2 gp = (sw.y & 4u) ? tuv2 : (pxw & 0x200000u) != 0u ? puv : h.tuv;
      uint sl = (m0.y >> 12) & 15u;
      if (sl != 0u)
      {
        // a sliding picture: its own coordinates come from the albedo's by a matrix
        uint mb;
        mats.GetDimensions(mb);
        uint sa = mb - 15u * 24u + (sl - 1u) * 24u;
        float3 sx = asfloat(mats.Load3(sa)), sy = asfloat(mats.Load3(sa + 12));
        gp = float2(dot(sx, float3(h.tuv, 1.0)), dot(sy, float3(h.tuv, 1.0)));
        ga *= abs(sx.x * sy.y - sx.y * sy.x);
      }
      float gl = 0.5 * log2(max(ga * gw * gh / max(wa, 1e-6) * spread * t * spread * t, 1e-8));
      h.emissive *= gx.SampleLevel(s_wrap, gp, clamp(gl, 0.0, 2.0)).rgb;
    }
    else
    {
      // (day) a glow map that could not be bound is no glow, not the bare constant; (Mon 7 Dec, chunk 3) except Rare's own constant
      // glow (bit 28 of the mask-map word, pdz_pt_glass_slots_Mon07Dec): no map, the colour alone
      h.emissive = (mats.Load(gi * 96 + 60) & 0x10000000u) != 0u && (m0.y & 512u) == 0u ? h.emissive : float3(0.0, 0.0, 0.0);
    }
  }
  return h;
}
// (Thu 3 Dec, day) A non-opaque candidate: the player's own body counts always; a cut-out geometry (flag 32: Rare's
// alpha test / alpha-to-mask on its G-buffer draw) counts where its albedo's alpha is there.
// (Sat 5 Dec) 1024: the first-person gun and hands, 2048: the player's hidden body, which stands in the same place. A ray from
// the gun's own surface sees the first, every other ray the second.
static bool pt_first = false;
// (Sun 6 Dec, pdz_pt_one_jo_Sun06Dec) a reflection's ray that leaves a surface close to the eye: the hidden body is not met (the
// floor under her and a wall at her face showed a second Jo, a second gun)
static bool pt_body_near = false;
// (Sun 6 Dec, GHOST) the world behind the gun, from the eye: neither the gun nor her hidden body
static bool pt_no_self = false;
bool PtOther(uint flags) { return (flags & 3072u) != 0u && (pt_no_self || ((flags & 1024u) != 0u) != pt_first || (pt_body_near && (flags & 2048u) != 0u)); }
// (Sat 5 Dec) |cos| between a static-scene triangle's face and a direction (its object space = the world); 1 for others
float PtFacing(uint gi, uint prim, float3 d)
{
  uint gf = geo.Load(gi * 4);
  if (!(gf & 0x80000000u))
  {
    return 1.0;
  }
  uint v0 = (gf & 0x7FFFFFFFu) + prim * 3;
  float3 a = asfloat(svtx.Load3(v0 * 20)), b = asfloat(svtx.Load3(v0 * 20 + 20)), c = asfloat(svtx.Load3(v0 * 20 + 40));
  float3 n = cross(b - a, c - a);
  float l = length(n) * length(d);
  return l > 0.0 ? abs(dot(n, d)) / l : 0.0;
}
// (Fri 18 Dec night, item B, pdz_pt_sheet_back_Fri18Dec: fri.y 4) A SHEET MET FROM BEHIND, in a level without rooms (the Arena). Nothing
// of Rare's separates that level's two places: the desert floor under the fight hangs 440 m over the arena of the opening cutscene.
// Rare draws only its upper side, so from below there is sky; the traced scene had a lid there: no sun, no sky, black characters.
// There, the world's own pieces that Rare draws from one side are met from that side only (piece word: bit 24 such a piece, bit 25
// which way round its seen side is).
static bool pt_front = true;
bool PtFaceNote(bool front) { pt_front = front; return true; }
uint PtWallHash(uint x) // (Thu 31 Dec; PtHash stands further down)
{
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}
// (Thu 31 Dec 2026, pdz_pt_own_gun_inside_Thu31Dec: fri.w bits 11 and 12) THE PLAYER'S HIDDEN BODY IS NOT MET FROM BEHIND. Her hidden
// third-person body holds its own gun; close to a wall the gun goes through it, and a point of the wall inside that closed shape saw
// only the gun's inside: every shadow, bounce and reflection ray stopped at once (a black cross-section on the wall). A ray that
// starts inside leaves the shape and goes on; from outside its front still stops the ray, so her shadow and her reflection stay.
// Pieces with flag 2048 only; not her cut-outs (hair, straps: both 2 and 32). 0 = this is skipped. 2 (THE DEFAULT, seen by the owner:
// the black cross-sections are gone, her reflection is right) = her insides are not met: behind is the side DXR does not call the
// front. 1 = the other way round: her outside is not met (it turned her reflection black, the owner's mark 55)
bool PtOwnBehind(uint flags)
{
  uint mode = (fri.w >> 11) & 3u;
  [branch] if (mode == 0u)
  {
    return false;
  }
  return (flags & 2048u) != 0u && (flags & 34u) != 34u && pt_front == (mode == 1u);
}
bool PtSheetBehind(uint gi)
{
  [branch] if ((fri.y & 4u) == 0u)
  {
    return false;
  }
  uint w = mats.Load(gi * 96 + 80);
  return (w & 0x01000000u) != 0u && pt_front == ((w & 0x02000000u) != 0u);
}
// (Sat 19 Dec night, pdz_pt_sheet_rays_Sat19Dec: fri.y 128) the rays that take solid pieces only: such a sheet is solid from its seen side
uint PtSolidOnly() { return (fri.y & 128u) != 0u ? RAY_FLAG_NONE : RAY_FLAG_CULL_NON_OPAQUE; }
bool PtSheetSolid(uint gi)
{
  uint fl = mats.Load(gi * 96 + 4); // (a cut-out has both 2 and 32, as PtCandidate asks; one alone is an ordinary piece)
  return (fri.y & 128u) != 0u && (mats.Load(gi * 96 + 80) & 0x01000000u) != 0u && (fl & 34u) != 34u && (fl & 2944u) == 0u && !PtSheetBehind(gi);
}
#define PT_PROCEED_SOLID(Q) while (Q.Proceed()) { if (Q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(Q.CandidateTriangleFrontFace()) && PtSheetSolid(Q.CandidateInstanceID() + Q.CandidateGeometryIndex())) { Q.CommitNonOpaqueTriangleHit(); } }
bool PtCandidate(uint gi, uint prim, float2 bc)
{
  if (PtSheetBehind(gi))
  {
    return false;
  }
  uint2 m0 = mats.Load2(gi * 96);
  if (m0.y == 0x40000000u)
  {
    return true; // (a shadow-only piece met with no distance)
  }
  if (PtOther(m0.y) || PtOwnBehind(m0.y))
  {
    return false;
  }
  if (m0.y & 896u)
  {
    // (part 2) a mirror surface (Rare's water): only the planar view's own ray takes it. A glow card (256): only a
    // bounce ray does (PtCandidateGlow)
    return false;
  }
  if ((m0.y & 34u) != 34u)
  {
    return true;
  }
  uint gf = geo.Load(gi * 4);
  float2 ua, ub, uc;
  if (gf & 0x80000000u)
  {
    uint v0 = (gf & 0x7FFFFFFFu) + prim * 3;
    ua = asfloat(svtx.Load2(v0 * 20 + 12));
    ub = asfloat(svtx.Load2(v0 * 20 + 32));
    uc = asfloat(svtx.Load2(v0 * 20 + 52));
  }
  else
  {
    uint v0 = gf + prim * 3;
    ua = asfloat(so.Load2(v0 * 32 + 16));
    ub = asfloat(so.Load2(v0 * 32 + 48));
    uc = asfloat(so.Load2(v0 * 32 + 80));
  }
  // (Sat 5 Dec, evening) a piece whose colour texture's coordinate comes from the material pass (PtSurface): the same here
  uint2 sw = mats.Load2(gi * 96 + 72);
  if (sw.x != 0u && (sw.y & 8u))
  {
    uint q0 = (sw.x - 1u + prim * 3u) * 8u;
    ua = asfloat(sec2.Load2(q0));
    ub = asfloat(sec2.Load2(q0 + 8u));
    uc = asfloat(sec2.Load2(q0 + 16u));
  }
  float2 uv = ua + bc.x * (ub - ua) + bc.y * (uc - ua);
  const float a = albedo_tex[NonUniformResourceIndex(m0.x)].SampleLevel(s_wrap, uv, 0.0).a;
  if ((m0.y & 4112u) == 4096u) // (with a glow, flag 16, bit 12 belongs to the glow's slot)
  {
    // (Sun 6 Dec) a piece Rare blends by its alpha (hair): it stops a ray as often as its alpha says, a different choice
    // at every point of it and every frame (the denoiser's history gathers them)
    uint x = gi * 0x9E3779B1u ^ prim * 0x85EBCA77u ^ uint(bc.x * 65535.0) * 0xC2B2AE3Du ^ uint(bc.y * 65535.0) * 0x27D4EB2Fu ^ uint(prm.z) * 26699u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return a > float(x >> 8) * (1.0 / 16777216.0);
  }
  return a >= 0.5;
}
// (day) leaves are thin and let light through at close range: a cut-out candidate nearer than T along the ray does not
// count (a leaf card does not black out its own leaves; its shadow on what lies further away stays). The player's body
// counts at any distance.
// (Wed 16 Dec, part C, pdz_pt_hair_shadow_Wed16Dec) pt_hair_on: this shadow ray starts on the surface the eye sees; pt_hair_near: it
// passed a character's cut-out piece (hair) nearer than that (PfHairArm, PfHairBlocks)
static bool pt_hair_on = false;
static bool pt_hair_near = false;
bool PtPerson(uint gi) { return (mats.Load(gi * 96 + 80) & 0x40000000u) != 0u; }
// (Thu 31 Dec 2026, pdz_pt_own_gun_wall_cm_Thu31Dec: fri.w bits 13 to 22, cm) NO SHADOW OF HER HIDDEN GUN WHILE IT IS INSIDE A WALL.
// Her hidden third-person body holds its gun out in front; close to a wall the gun goes through it, and the part before the wall
// threw a big shadow on it (the owner's mark 58). The player never sees that gun. Rule: when something solid of the world stands
// close in front of the eye, the pieces of her hidden body (flag 2048) more than 25 cm in front of the eye cast no shadow (her gun,
// hands and forearms; head, trunk and legs stay). Shadow and bounce rays only (PtCandidateFar); a reflection's ray (PtCandidate)
// meets the gun as before.
// The space is the rays' own: the view, the eye at 0, the look along -z. "In front" is the look laid flat: its part across the
// world's up, which is Rare's hemisphere axis (the constant `up`, view space), so looking at the floor changes nothing.
// The ray's origin and direction are noted by PT_PROCEED_FAR and PT_PROCEED_GLOW just before the candidate is asked; a call from
// anywhere else has no note and the rule is not used there. The distance to the world is asked once a pixel, and only when such a
// piece is met by a ray that leaves a surface within 300 cm of the eye: one short ray along the flat look against solid pieces only
// (no cut-out, no glow card, no water, no pane, neither of her own two bodies), and a shadow-only piece or a character there is no wall.
// Between the switch's length and 20 cm more a ray takes the rule by chance, so it fades. 0 = skipped, no ray is sent
// (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) THE WALL'S DISTANCE, ONCE A PASS. The ray below was sent from inside the loop of
// every shadow and bounce ray (a ray inside a ray's loop), and the driver built every such loop around it: every ray paid, also
// when the rule never acted. Its answer is the same for every pixel of a pass (the eye, the flat look, the switch's length), so
// Trace now draws one pixel before each path tracing pass (kPtWall: PtWallDistance with that pass's own constants and tables)
// and the rule reads that pixel (t_wall; nrw.y 1 = it is there). The same ray, the same numbers, the same answer.
// PDZ_WALL_RAY_IN_LOOP (the switch off) = the text of 2.0.2: the ray is sent here, once a pixel, when the rule first needs it
static bool pt_ray_noted = false;
static float3 pt_ray_o = float3(0.0, 0.0, 0.0);
static float3 pt_ray_d = float3(0.0, 0.0, -1.0);
#ifdef PDZ_WALL_RAY_IN_LOOP
static float pt_wall_d = -1.0;
#else
Texture2D<float4> t_wall : register(t28);
#endif
float3 PtFlatLook()
{
  float3 look = float3(0.0, 0.0, -1.0);
  float ul = length(up.xyz);
  float3 u = ul > 0.5 ? up.xyz / ul : float3(0.0, 0.0, 0.0);
  float3 fwd_flat = look - u * dot(look, u);
  float fl = length(fwd_flat);
  return fl > 0.05 ? fwd_flat / fl : look;
}
float PtWallDistance(float3 fwd_flat, float reach)
{
  float d = 1e6;
  RayDesc wr;
  wr.Origin = float3(0.0, 0.0, 0.0);
  wr.Direction = fwd_flat;
  wr.TMin = 0.0;
  wr.TMax = reach;
  RayQuery<RAY_FLAG_CULL_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> wq;
  wq.TraceRayInline(tlas, 0, 0xFD, wr);
  wq.Proceed();
  if (wq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
  {
    uint wgi = wq.CommittedInstanceID() + wq.CommittedGeometryIndex();
    uint wf = mats.Load(wgi * 96 + 4);
    if (wf != 0x40000000u && (wf & 3968u) == 0u && (wf & 34u) != 34u && !PtPerson(wgi))
    {
      d = wq.CommittedRayT();
    }
  }
  return d;
}
bool PtRayNote(float3 o, float3 d)
{
  pt_ray_o = o;
  pt_ray_d = d;
  pt_ray_noted = true;
  return true;
}
bool PtOwnGunAtWall(uint flags, float t, bool noted)
{
  uint cm = (fri.w >> 13) & 1023u;
  [branch] if (cm == 0u || (flags & 2048u) == 0u || !noted)
  {
    return false;
  }
  if (dot(pt_ray_o, pt_ray_o) > 300.0 * 300.0)
  {
    return false;
  }
#ifdef PDZ_WALL_RAY_IN_LOOP
  // (2.0.2's own lines, word for word: the program compiled from them is 2.0.2's)
  float3 look = float3(0.0, 0.0, -1.0);
  float ul = length(up.xyz);
  float3 u = ul > 0.5 ? up.xyz / ul : float3(0.0, 0.0, 0.0);
  float3 fwd_flat = look - u * dot(look, u);
  float fl = length(fwd_flat);
  fwd_flat = fl > 0.05 ? fwd_flat / fl : look;
  if (dot(pt_ray_o + pt_ray_d * t, fwd_flat) <= 25.0)
  {
    return false;
  }
  float reach = float(cm) + 20.0;
  [branch] if (pt_wall_d < 0.0)
  {
    pt_wall_d = 1e6;
    RayDesc wr;
    wr.Origin = float3(0.0, 0.0, 0.0);
    wr.Direction = fwd_flat;
    wr.TMin = 0.0;
    wr.TMax = reach;
    RayQuery<RAY_FLAG_CULL_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> wq;
    wq.TraceRayInline(tlas, 0, 0xFD, wr);
    wq.Proceed();
    if (wq.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
      uint wgi = wq.CommittedInstanceID() + wq.CommittedGeometryIndex();
      uint wf = mats.Load(wgi * 96 + 4);
      if (wf != 0x40000000u && (wf & 3968u) == 0u && (wf & 34u) != 34u && !PtPerson(wgi))
      {
        pt_wall_d = wq.CommittedRayT();
      }
    }
  }
#else
  float3 fwd_flat = PtFlatLook();
  if (dot(pt_ray_o + pt_ray_d * t, fwd_flat) <= 25.0)
  {
    return false;
  }
  float reach = float(cm) + 20.0;
  [branch] if (nrw.y < 0.5)
  {
    return false; // (no answer for this pass: its pipeline or its target could not be made; the rule is not used)
  }
  float pt_wall_d = t_wall.Load(int3(0, 0, 0)).r;
#endif
  if (pt_wall_d >= reach)
  {
    return false;
  }
  if (pt_wall_d < float(cm))
  {
    return true;
  }
  uint seed = PtWallHash(asuint(pt_ray_d.x) ^ PtWallHash(asuint(pt_ray_d.y) ^ asuint(pt_ray_o.z)));
  return float(seed >> 8) * (1.0 / 16777216.0) * 20.0 < reach - pt_wall_d;
}
bool PtCandidateFar(uint gi, uint prim, float2 bc, float t, float tmin)
{
  bool noted = pt_ray_noted; // (Thu 31 Dec) this candidate's ray is the one just noted (PtOwnGunAtWall)
  pt_ray_noted = false;
  if (PtSheetBehind(gi))
  {
    return false;
  }
  uint2 m0 = mats.Load2(gi * 96);
  if (m0.y == 0x40000000u)
  {
    // (Sat 5 Dec) a piece Rare draws into its shadow map only: it shadows where Rare's map could tell it from the surface
    // the ray leaves, i.e. further away than the map's texels there (record col.x, cm)
    return t > asfloat(mats.Load(gi * 96 + 8));
  }
  if ((m0.y & 896u) || PtOther(m0.y) || PtOwnBehind(m0.y) || PtOwnGunAtWall(m0.y, t, noted))
  {
    return false;
  }
  if ((m0.y & 34u) != 34u)
  {
    // (Fri 18 Dec, item C1, pdz_pt_cloth_self_Fri18Dec) swaying cloth: as a leaf, it does not black out itself at close range
    return !(t < 30.0) || (mats.Load(gi * 96 + 80) & 0x20000000u) == 0u;
  }
  // (Thu 31 Dec, the fast first start: PtCandidate stands here ONCE instead of twice; it is asked in exactly the cases it was asked in
  // before, and its answer goes where it went)
  bool hair_asks = pt_hair_on && !pt_hair_near && t <= tmin && PtPerson(gi);
  if (!hair_asks && !(t > tmin))
  {
    return false;
  }
  bool cand = PtCandidate(gi, prim, bc);
  if (hair_asks)
  {
    pt_hair_near = cand;
    return false;
  }
  return cand;
}
// (part 2, milestone C) a bounce ray's candidate: a glow card counts where its own picture is bright (the card's dark
// surround is nothing)
bool PtCandidateGlow(uint gi, uint prim, float2 bc, float t, float tmin)
{
  uint2 m0 = mats.Load2(gi * 96);
  if ((m0.y & 256u) && asfloat(mats.Load(gi * 96 + 20)) > 8.0)
  {
    return true; // (testing: a strength above 8 takes the whole card, texture or not)
  }
  if ((m0.y & 258u) != 258u)
  {
    return PtCandidateFar(gi, prim, bc, t, tmin);
  }
  uint gf = geo.Load(gi * 4);
  float2 ua, ub, uc;
  if (gf & 0x80000000u)
  {
    uint v0 = (gf & 0x7FFFFFFFu) + prim * 3;
    ua = asfloat(svtx.Load2(v0 * 20 + 12));
    ub = asfloat(svtx.Load2(v0 * 20 + 32));
    uc = asfloat(svtx.Load2(v0 * 20 + 52));
  }
  else
  {
    uint v0 = gf + prim * 3;
    ua = asfloat(so.Load2(v0 * 32 + 16));
    ub = asfloat(so.Load2(v0 * 32 + 48));
    uc = asfloat(so.Load2(v0 * 32 + 80));
  }
  float2 uv = ua + bc.x * (ub - ua) + bc.y * (uc - ua);
  float3 c = albedo_tex[NonUniformResourceIndex(m0.x)].SampleLevel(s_wrap, uv, 2.0).rgb;
  // (testing: a strength above 8 takes the whole card, dark surround too)
  return asfloat(mats.Load(gi * 96 + 20)) > 8.0 || dot(c, float3(0.299, 0.587, 0.114)) >= 0.06;
}
#define PT_PROCEED_GLOW(Q, T) while (Q.Proceed()) { if (Q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(Q.CandidateTriangleFrontFace()) && PtRayNote(Q.WorldRayOrigin(), Q.WorldRayDirection()) && PtCandidateGlow(Q.CandidateInstanceID() + Q.CandidateGeometryIndex(), Q.CandidatePrimitiveIndex(), Q.CandidateTriangleBarycentrics(), Q.CandidateTriangleRayT(), T)) { Q.CommitNonOpaqueTriangleHit(); } }
#define PT_PROCEED_FAR(Q, T) while (Q.Proceed()) { if (Q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(Q.CandidateTriangleFrontFace()) && PtRayNote(Q.WorldRayOrigin(), Q.WorldRayDirection()) && PtCandidateFar(Q.CandidateInstanceID() + Q.CandidateGeometryIndex(), Q.CandidatePrimitiveIndex(), Q.CandidateTriangleBarycentrics(), Q.CandidateTriangleRayT(), T)) { Q.CommitNonOpaqueTriangleHit(); } }
#define PT_PROCEED(Q) while (Q.Proceed()) { if (Q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && PtFaceNote(Q.CandidateTriangleFrontFace()) && PtCandidate(Q.CandidateInstanceID() + Q.CandidateGeometryIndex(), Q.CandidatePrimitiveIndex(), Q.CandidateTriangleBarycentrics())) { Q.CommitNonOpaqueTriangleHit(); } }
uint PtHash(uint x)
{
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}
float PtRand(inout uint s)
{
  s = PtHash(s);
  return float(s >> 8) * (1.0 / 16777216.0);
}
float PtSunRay(float3 P, float3 N)
{
  if (dot(N, sun.xyz) <= 0.0)
  {
    return 0.0;
  }
  RayDesc r;
  r.Origin = P + N * (0.002 * abs(P.z) + 1.0);
  r.Direction = sun.xyz;
  r.TMin = 0.0;
  r.TMax = 1e5;
  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  PT_PROCEED(q);
  return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}
// Rare's own sun visibility (the G-buffer's RT0.x, t_c) where the hit is in the picture, else a shadow ray (the
// captured scene has only what the camera drew: a roof out of view lets the sun in)
float PtSunVis(float3 P, float3 N, bool rare)
{
  float2 hq = ToUv(P);
  if (rare && all(hq > 0.0) && all(hq < 1.0) && P.z < -1.0 && abs(ViewZ(hq) - P.z) < 0.02 * abs(P.z) + 5.0)
  {
    return t_c.SampleLevel(s_pt, hq, 0.0).x;
  }
  return PtSunRay(P, N);
}
float3 PtDirect(float3 P, float3 N, float sunvis)
{
  float hemi = dot(N, up.xyz) * 0.5 + 0.5;
  float3 e = lerp(hlo.rgb, hhi.rgb, hemi);
  float nl = saturate(dot(N, sun.xyz));
  e += nl * lerp(lit.rgb, sunc.rgb, sunvis);
  uint n = uint(prm.w + 0.5);
  for (uint i = 0; i < n; ++i)
  {
    float4 lp = asfloat(lts.Load4(i * 128)), lc = asfloat(lts.Load4(i * 128 + 16));
    float4 lf = asfloat(lts.Load4(i * 128 + 32)), ld = asfloat(lts.Load4(i * 128 + 48));
    float3 L = lp.xyz - P;
    float d = length(L);
    L /= max(d, 1e-3);
    float att = saturate(d * lf.x + lf.y);
    if (att <= 0.0)
    {
      continue;
    }
    float spot = lc.w > 0.5 ? saturate(saturate(dot(L, ld.xyz)) * lf.z + lf.w) : 1.0;
    e += lc.rgb * (att * spot * saturate(dot(N, L)));
  }
  return e;
}
float3 Disp(float3 x) { return pow(saturate(x), 1.0 / max(dbg.y, 0.1)); }
)HLSL";

    // pdz_pt_debug_Wed02Dec over the back buffer: one primary ray a pixel.
    const char kPtDebug[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float4 c4 = t_a.Load(int3(pos.xy, 0));
  if (any(uv > 1.0))
  {
    return c4;
  }
  int view = int(prm.x + 0.5);
  float3 P = ViewPos(uv);
  if (P.z > -70.0 && P.z > -1e6)
  {
    return c4; // the gun keeps Rare's
  }
  if (view == 7)
  {
    return float4(P.z < -1e6 ? float3(0.0, 0.0, 0.0) : Disp(t_b.SampleLevel(s_lin, uv * scn.xy, 0.0).rgb), c4.a);
  }
  if (P.z < -1e6)
  {
    return float4(c4.rgb * 0.3, c4.a); // the sky: dimmed
  }
  RayDesc pr;
  pr.Origin = float3(0.0, 0.0, 0.0);
  pr.Direction = normalize(P);
  pr.TMin = 1.0;
  pr.TMax = 1e6;
  RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  q.TraceRayInline(tlas, 0, 0xFD, pr);
  PT_PROCEED(q);
  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
  {
    return float4(1.0, 0.0, 1.0, c4.a);
  }
  float spread = 2.0 * abs(c0.y) * PxUv().y;
  PtHit h = PtSurface(pr.Origin, pr.Direction, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                      q.CommittedTriangleBarycentrics(), spread);
  float3 o;
  if (view == 1)
  {
    o = Disp(h.albedo);
  }
  else if (view == 2)
  {
    o = float3(frac(h.tuv), 0.0);
  }
  else if (view == 3)
  {
    o = h.N * 0.5 + 0.5;
  }
  else if (view == 4)
  {
    o = Disp(PtDirect(h.P, h.N, PtSunVis(h.P, h.N, false)) * 0.5);
  }
  else if (view == 5)
  {
    o = (h.flags & 8u) ? float3(0.1, 0.2, 1.0) : (h.flags & 4u) ? float3(0.1, 0.9, 0.9) : (h.flags & 2u) ? float3(0.1, 0.9, 0.1)
                                                                                             : float3(0.9, 0.1, 0.1);
    o = lerp(o, Disp(h.albedo), 0.35);
  }
  else
  {
    o = Disp(h.albedo * PtDirect(h.P, h.N, PtSunVis(h.P, h.N, false)));
  }
  return float4(o, c4.a);
}
)HLSL";

    // The bounce: half resolution, cosine rays from Rare's G-buffer surface, each hit lit by Rare's lights.
    // Out: rgb the bounce light (Rare's light-buffer units), a the receiver's view z (0 = none).
    const char kPtBounce[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || P.z > -70.0)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float3 N = NormalAt(uv);
  float3 T = normalize(abs(N.z) < 0.9 ? cross(N, float3(0.0, 0.0, 1.0)) : cross(N, float3(1.0, 0.0, 0.0)));
  float3 B = cross(N, T);
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u);
  int rays = max(int(cg.x + 0.5), 1);
  float3 sum = float3(0.0, 0.0, 0.0);
  int bounces = clamp(int(cg.y + 0.5), 1, 4); // (Step 3) the photo mode's path: several bounces
  for (int i = 0; i < rays; ++i)
  {
    float3 o = P + N * (0.003 * abs(P.z) + 1.0), n = N, tb = T, bb = B, thr = float3(1.0, 1.0, 1.0);
    [loop] for (int k = 0; k < bounces; ++k)
    {
      float u1 = PtRand(seed), u2 = PtRand(seed);
      float r = sqrt(u1), phi = 6.2831853 * u2;
      float3 d = normalize(tb * (r * cos(phi)) + bb * (r * sin(phi)) + n * sqrt(max(0.0, 1.0 - u1)));
      RayDesc ray;
      ray.Origin = o;
      ray.Direction = d;
      ray.TMin = 0.0;
      ray.TMax = 20000.0;
      RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
      q.TraceRayInline(tlas, 0, 0xFD, ray);
      PT_PROCEED(q);
      if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      {
        break;
      }
      PtHit h = PtSurface(ray.Origin, d, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                          q.CommittedTriangleBarycentrics(), 0.25);
      // the first hit may use Rare's own sun visibility (on screen); deeper hits a shadow ray
      sum += thr * h.albedo * PtDirect(h.P, h.N, PtSunVis(h.P, h.N, k == 0));
      thr *= h.albedo;
      n = h.N;
      o = h.P + n * (0.003 * abs(h.P.z) + 1.0);
      tb = normalize(abs(n.z) < 0.9 ? cross(n, float3(0.0, 0.0, 1.0)) : cross(n, float3(1.0, 0.0, 0.0)));
      bb = cross(n, tb);
    }
  }
  return float4(sum / float(rays), P.z);
}
)HLSL";

    // Temporal: the same pixel's history while its surface stays (no camera motion vectors yet: a moving camera
    // restarts the history where the depth changed). t_a the new sample (a = z), t_b the history (a = frames),
    // t_c the last frame's sample (a = its z). prm.x 1 = the history is valid, prm.y the most frames remembered.
    const char kPtTemporal[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  float4 now = t_a.Load(int3(pos.xy, 0));
  if (now.a > -70.0)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float4 hist = t_b.Load(int3(pos.xy, 0));
  float zp = t_c.Load(int3(pos.xy, 0)).a;
  float n = (prm.x > 0.5 && abs(zp - now.a) < 0.015 * abs(now.a) + 2.0) ? hist.a : 0.0;
  n = min(n + 1.0, prm.y);
  return float4(lerp(hist.rgb, now.rgb, 1.0 / n), n);
}
)HLSL";


    // (Step 4) the real-time temporal pass: the history reprojected through the scene itself. A primary ray finds this
    // pixel's triangle; the same mesh's vertices of the last frame (t13, matched per geometry by t14) give where that
    // point was, for a turning camera and for moving characters alike. t_a the new sample (a = z), t_b the last
    // history (a = frames), t_c the last frame's sample (a = its z). prm.x 1 = a valid last frame, prm.y the most frames.
    const char kPtTemporalRt[] = R"HLSL(
ByteAddressBuffer pvtx : register(t13);
ByteAddressBuffer pmap : register(t14);
float4 main(float4 pos : SV_Position) : SV_Target
{
  float4 now = t_a.Load(int3(pos.xy, 0));
  if (now.a > -70.0)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float2 uv = SceneUv(pos);
  float3 P = ViewPos(uv);
  float n = 0.0;
  float3 hist = float3(0.0, 0.0, 0.0);
  if (prm.x > 0.5)
  {
    RayDesc pr;
    pr.Origin = float3(0.0, 0.0, 0.0);
    pr.Direction = normalize(P);
    pr.TMin = 1.0;
    pr.TMax = 1e6;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, pr);
    PT_PROCEED(q);
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT && abs(q.CommittedRayT() - length(P)) < PfEyeWin(length(P)))
    {
      uint pf = pmap.Load((q.CommittedInstanceID() + q.CommittedGeometryIndex()) * 4);
      if (pf != 0xFFFFFFFFu)
      {
        uint a = (pf + q.CommittedPrimitiveIndex() * 3) * 12;
        float3 A = asfloat(pvtx.Load3(a)), B = asfloat(pvtx.Load3(a + 12)), C = asfloat(pvtx.Load3(a + 24));
        float2 bc = q.CommittedTriangleBarycentrics();
        float3 Pp = A + bc.x * (B - A) + bc.y * (C - A);
        float2 up = ToUv(Pp);
        if (Pp.z < -1.0 && all(up > 0.0) && all(up < 1.0))
        {
          float2 tp = up * scn.xy; // the half-size targets have the depth surface's layout
          float zp = t_c.SampleLevel(s_pt, tp, 0.0).a;
          if (abs(zp - Pp.z) < 0.03 * abs(Pp.z) + 3.0)
          {
            float4 h = t_b.SampleLevel(s_lin, tp, 0.0);
            hist = h.rgb;
            n = h.a;
          }
        }
      }
    }
  }
  n = min(n + 1.0, prm.y);
  return float4(lerp(hist, now.rgb, 1.0 / n), n);
}
)HLSL";


    // (Step 3, full) the photo mode's path tracer: Rare's whole diffuse light at the light pass's size, one path a
    // pixel a frame, accumulated (no denoiser): the sun with a ray-traced shadow (its direction jittered: a soft edge),
    // one of Rare's local lights picked by its contribution with a ray-traced shadow to a jittered point on it, the sky
    // through a cosine ray (blocked = no sky), and the light coming back along it over up to 3 bounces. t_b the last
    // accumulation (a = samples), prm.x 1 = keep it, prm.y the most samples.
    const char kPtPhoto[] = R"HLSL(
float PtVis(float3 o, float3 d, float tmax)
{
  RayDesc r;
  r.Origin = o;
  r.Direction = d;
  r.TMin = 0.0;
  r.TMax = tmax;
  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
  q.TraceRayInline(tlas, 0, 0xFD, r);
  PT_PROCEED(q);
  return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}
float3 PtOrtho(float3 n, float3 v)
{
  float3 t = normalize(abs(n.z) < 0.9 ? cross(n, float3(0.0, 0.0, 1.0)) : cross(n, float3(1.0, 0.0, 0.0)));
  return v.x * t + v.y * cross(n, t) + v.z * n;
}
// direct light at a point: the sun (shadow ray, soft), one local light (picked by contribution, shadow ray)
float3 PtDirectRt(float3 P, float3 N, inout uint seed)
{
  float3 o = P + N * (0.002 * abs(P.z) + 1.0);
  float3 e = float3(0.0, 0.0, 0.0);
  float nl = dot(N, sun.xyz);
  if (nl > 0.0)
  {
    float a = 6.2831853 * PtRand(seed), r = 0.02 * sqrt(PtRand(seed)); // ~1 degree: a soft sun edge
    float3 d = normalize(sun.xyz + PtOrtho(sun.xyz, float3(r * cos(a), r * sin(a), 0.0)));
    e += sunc.rgb * nl * PtVis(o, d, 1e5);
  }
  uint n = uint(prm.w + 0.5);
  float total = 0.0;
  for (uint i = 0; i < n; ++i)
  {
    float4 lp = asfloat(lts.Load4(i * 128)), lc = asfloat(lts.Load4(i * 128 + 16));
    float4 lf = asfloat(lts.Load4(i * 128 + 32)), ld = asfloat(lts.Load4(i * 128 + 48));
    float3 L = lp.xyz - P;
    float d = length(L);
    L /= max(d, 1e-3);
    float spot = lc.w > 0.5 ? saturate(saturate(dot(L, ld.xyz)) * lf.z + lf.w) : 1.0;
    float fs = t_a.Load(int3(i, 0, 0)).b > 0.5 ? cg.z : 1.0; // (add-on) Rare's fill lights kept / halved / removed
    total += fs * dot(lc.rgb, float3(0.3, 0.59, 0.11)) * saturate(d * lf.x + lf.y) * spot * saturate(dot(N, L));
  }
  if (total > 0.0)
  {
    float pick = PtRand(seed) * total, acc = 0.0;
    for (uint j = 0; j < n; ++j)
    {
      float4 lp = asfloat(lts.Load4(j * 128)), lc = asfloat(lts.Load4(j * 128 + 16));
      float4 lf = asfloat(lts.Load4(j * 128 + 32)), ld = asfloat(lts.Load4(j * 128 + 48));
      float3 L = lp.xyz - P;
      float d = length(L);
      L /= max(d, 1e-3);
      float spot = lc.w > 0.5 ? saturate(saturate(dot(L, ld.xyz)) * lf.z + lf.w) : 1.0;
      float fs = t_a.Load(int3(j, 0, 0)).b > 0.5 ? cg.z : 1.0;
      float3 c = fs * lc.rgb * (saturate(d * lf.x + lf.y) * spot * saturate(dot(N, L)));
      float w = fs * dot(lc.rgb, float3(0.3, 0.59, 0.11)) * saturate(d * lf.x + lf.y) * spot * saturate(dot(N, L));
      acc += w;
      if (w > 0.0 && pick <= acc)
      {
        // a point on the lamp (15 cm), the ray stopped short of the lamp's own housing
        float3 q = lp.xyz + 15.0 * (float3(PtRand(seed), PtRand(seed), PtRand(seed)) * 2.0 - 1.0);
        float3 dq = q - o;
        float lq = length(dq);
        // the lamp's own fixture (a stone lantern, a hanging bowl: Rare's lights sit inside them) is no occluder: hits
        // within 1.5 m of the light do not count
        e += c * (total / w) * PtVis(o, dq / max(lq, 1e-3), max(lq - 150.0, 0.0));
        break;
      }
    }
  }
  return e;
}
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float4 last = t_b.Load(int3(pos.xy, 0));
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, -1.0);
  }
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || P.z > -70.0)
  {
    return float4(0.0, 0.0, 0.0, -1.0); // the sky and the gun keep Rare's light (a < 0)
  }
  float3 N = NormalAt(uv);
  uint seed = PtHash(uint(pos.x) * 1973u + uint(pos.y) * 9277u + uint(prm.z) * 26699u);
  float3 E = PtDirectRt(P, N, seed);
  // the sky and the light coming back: a cosine path of up to 3 bounces
  float3 o = P + N * (0.003 * abs(P.z) + 1.0), n = N, thr = float3(1.0, 1.0, 1.0);
  [loop] for (int k = 0; k < 3; ++k)
  {
    float u1 = PtRand(seed), u2 = PtRand(seed);
    float r = sqrt(u1), phi = 6.2831853 * u2;
    float3 d = PtOrtho(n, float3(r * cos(phi), r * sin(phi), sqrt(max(0.0, 1.0 - u1))));
    RayDesc ray;
    ray.Origin = o;
    ray.Direction = d;
    ray.TMin = 0.0;
    ray.TMax = 1e5;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, ray);
    PT_PROCEED(q);
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
      // the sky: Rare's sky / ground colours by the direction
      E += thr * lerp(hlo.rgb, hhi.rgb, dot(d, up.xyz) * 0.5 + 0.5);
      break;
    }
    PtHit h = PtSurface(o, d, q.CommittedRayT(), (q.CommittedInstanceID() + q.CommittedGeometryIndex()), q.CommittedPrimitiveIndex(),
                        q.CommittedTriangleBarycentrics(), 0.25);
    // (add-on) a glowing surface emits: where the hit is in Rare's last picture and shows there far brighter than
    // light could make it (lantern glass, neon, screens, lit windows), the excess is its own light
    if (cg.w > 0.5)
    {
      float2 hq = ToUv(h.P);
      if (h.P.z < -1.0 && all(hq > 0.0) && all(hq < 1.0) && abs(ViewZ(hq) - h.P.z) < 0.02 * abs(h.P.z) + 5.0)
      {
        float3 pic = pow(saturate(t_c.SampleLevel(s_lin, hq, 0.0).rgb), dbg.y);
        float lum = dot(pic, float3(0.2126, 0.7152, 0.0722));
        E += thr * pic * smoothstep(0.35, 0.65, lum) * 2.0;
      }
    }
    thr *= h.albedo;
    E += thr * PtDirectRt(h.P, h.N, seed);
    n = h.N;
    o = h.P + n * (0.003 * abs(h.P.z) + 1.0);
  }
  float cnt = prm.x > 0.5 ? last.a : 0.0;
  cnt = min(cnt + 1.0, prm.y);
  return float4(lerp(last.rgb, E, 1.0 / cnt), cnt);
}
)HLSL";


    // (add-on) each of Rare's local lights classed (one pixel a light, R8G8B8A8): r = a fixture round it (16 or more of
    // 64 rays from it hit something within 60 cm: the lamp sits inside a lantern, a shade, a housing), g = a glow where it
    // sits (Rare's last picture bright within 12 px of it, a surface there within 2 m of it), b = fill (neither: a light
    // with no visible source, placed to fake bounced light). t_a Rare's last picture (display values).
    const char kPtLights[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  uint i = uint(pos.x);
  if (i >= uint(prm.w + 0.5))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float4 lp4 = asfloat(lts.Load4(i * 128));
  float3 lp = lp4.xyz;
  uint near = 0;
  [loop] for (uint k = 0; k < 64; ++k)
  {
    float z = 1.0 - (float(k) + 0.5) / 32.0, r = sqrt(saturate(1.0 - z * z)), a = 2.39996323 * float(k);
    RayDesc ray;
    ray.Origin = lp;
    ray.Direction = float3(r * cos(a), r * sin(a), z);
    ray.TMin = 0.0;
    ray.TMax = 60.0;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(tlas, 0, 0xFD, ray);
    PT_PROCEED(q);
    near += q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1u : 0u;
  }
  bool fixture = near >= 16u;
  bool glow = false;
  float bright = 0.0;
  float2 hq = ToUv(lp);
  bool inview = lp.z < -1.0 && all(hq > 0.0) && all(hq < 1.0);
  if (inview)
  {
    float2 px = PxUv();
    [unroll] for (int y = -3; y <= 3; ++y)
    {
      [unroll] for (int x = -3; x <= 3; ++x)
      {
        float2 u = hq + float2(x, y) * 8.0 * px;
        float3 c = saturate(t_a.SampleLevel(s_lin, u, 0.0).rgb); // display values: a glow shows near white
        float zs = ViewZ(u);
        bright = max(bright, zs < -1.0 && abs(zs - lp.z) < 300.0 ? dot(c, float3(0.2126, 0.7152, 0.0722)) : 0.0);
        if (dot(c, float3(0.2126, 0.7152, 0.0722)) > 0.72 && zs < -1.0 && abs(zs - lp.z) < 300.0)
        {
          glow = true;
        }
      }
    }
  }
  // r: the share of the 64 rays that met something within 60 cm; g: the brightest of Rare's picture round it (in view);
  // b: 1 = fill (in view, no fixture, no glow); a: 1 = in view (only lights in view can be judged), 0.5 = out of view
  // fill: Rare's own light type (a diffuse-only light, no highlight; the fixture / glow test above cannot see Rare's
  // lantern meshes or glow sprites: they are not in the traced scene or the picture copy), never one with a fixture
  // or a glow found
  bool fill = lp4.w < 0.5 && !fixture && !glow;
  return float4(float(near) / 64.0, bright, fill ? 1.0 : 0.0, inview ? 1.0 : 0.5);
}
)HLSL";

    // Spatial: one a-trous step (5x5, B3 spline) at prm.y pixels apart, stopped at depth and normal edges.
    // t_a the input (a = frames), t_b this frame's sample (a = z).
    const char kPtSpatial[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  int2 p = int2(pos.xy);
  float4 c = t_a.Load(int3(p, 0));
  float z = t_b.Load(int3(p, 0)).a;
  if (z > -70.0)
  {
    return c;
  }
  float3 n = NormalAt(SceneUv(pos));
  int step = int(prm.y + 0.5);
  // fewer frames behind a pixel: a wider, softer filter
  float soft = saturate(1.0 - c.a / 16.0);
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
      if (zq > -70.0)
      {
        continue;
      }
      float3 nq = NormalAt((float2(q) + 0.5) * size.zw / scn.xy);
      float w = k[abs(x)] * k[abs(y)] * exp(-abs(zq - z) / (0.02 * abs(z) * step + 2.0)) *
                pow(saturate(dot(n, nq)), lerp(32.0, 8.0, soft));
      sum += t_a.Load(int3(q, 0)).rgb * w;
      wsum += w;
    }
  }
  return float4(sum / max(wsum, 1e-6), c.a);
}
)HLSL";

    // Up to the light pass's resolution (the depth layout): the four nearest half-resolution samples by depth, times
    // the strength. t_a the filtered bounce, t_b this frame's sample (a = z); cg.zw the half size.
    const char kPtUpsample[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  if (any(uv > 1.0))
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float z = ViewZ(uv);
  if (z < -1e6 || z > -70.0)
  {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float2 hp = pos.xy * 0.5 - 0.5;
  int2 b = int2(floor(hp));
  float2 f = hp - float2(b);
  float3 sum = float3(0.0, 0.0, 0.0);
  float ws = 0.0;
  [unroll] for (int j = 0; j < 4; ++j)
  {
    int2 o = int2(j & 1, j >> 1);
    int2 q = clamp(b + o, int2(0, 0), int2(cg.zw) - 1);
    float zq = t_b.Load(int3(q, 0)).a;
    if (zq > -70.0)
    {
      continue;
    }
    float wb = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
    float w = wb * exp(-abs(zq - z) / (0.02 * abs(z) + 1.0)) + 1e-4;
    sum += t_a.Load(int3(q, 0)).rgb * w;
    ws += w;
  }
  return float4(sum / max(ws, 1e-6) * prm.y, 1.0);
}
)HLSL";

#include "native_pt_full_Thu03Dec.inc.h" // (Thu 3 Dec) full path tracing: kPfCommon and its passes
    // (Fri 18 Dec, the owner 14:48) kPfCommon, with the testing views (8 and up) only when asked for: the players' programs leave them out
    const std::string &PfText()
    {
      static const std::string s_text = std::string(REXCVAR_GET(pdz_pt_test_views_Fri18Dec) ? "#define PF_TEST true\n" : "") +
                                          std::string(REXCVAR_GET(pdz_pt_start_unrolled_Thu31Dec) ? "#define PF_GUN_LOOP [unroll]\n" : "") + kPfCommon;
      return s_text;
    }

    struct ConvertConstants
    {
      float c0[4];
      uint32_t count[1];
      float near_cm;
      uint32_t draws;
      float x_sign; // (styles) the view x sign
      float more[24]; // (day) the to-world pass's constants use the same root slots (WorldConstants)
    };
    // (Thu 3 Dec, day) the static level scene's pass: a captured draw's clip positions -> world positions + mesh UV
    struct WorldConstants
    {
      float c0[4];
      float m[3][4];   // view -> world rows (the fourth: the translation)
      uint32_t src, dst, count;
      float x_sign;
      float scale[4], offset[4];
    };
    static_assert(sizeof(WorldConstants) <= sizeof(ConvertConstants));
    struct DrawRec
    {
      uint32_t first, vertices;
      float scale[3], offset[3];
    };

    struct State
    {
      int supported = -1, at_start = -1;
      bool refused_logged = false;
      ID3D12Device5 *device5 = nullptr;
      ID3D12GraphicsCommandList4 *list4 = nullptr; // replay side only
      ID3D12GraphicsCommandList *list4_of = nullptr;
      ID3D12Resource *so = nullptr, *zero = nullptr, *fill = nullptr, *vtx = nullptr;
      ID3D12Resource *blas = nullptr, *tlas = nullptr, *scratch = nullptr, *instances = nullptr;
      D3D12_RESOURCE_STATES so_state = D3D12_RESOURCE_STATE_STREAM_OUT, vtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      bool resources = false, resources_failed = false;
      uint64_t blas_bytes = 0, scratch_bytes = 0;
      uint32_t too_big_logged = 0;
      // shaders
      bool shaders_tried = false, shaders_ok = false;
      ID3D12RootSignature *root_gfx = nullptr, *root_cs = nullptr;
      std::vector<uint8_t> vs, cs, ps[kPassCount];
      D3D12_CPU_DESCRIPTOR_HANDLE guide_rtv[kGuides]{}; // (part 5) SetTargets
      D3D12_CPU_DESCRIPTOR_HANDLE share_rtv{};          // (part 5) SetShareTarget
      D3D12_CPU_DESCRIPTOR_HANDLE mask_dsv{};           // (Mon 7 Dec, TRACK B) SetDepthMask: the next Trace's pixels
      DXGI_FORMAT mask_format = DXGI_FORMAT_UNKNOWN;
      bool mask_hidden = false; // (the masked pass leaves out what a solid surface of the picture hides: trb.y)
      // (Wed 2 Dec) the path-tracing passes (3..7): their own root signature, compiled at their first use
      ID3D12RootSignature *root_pt = nullptr;
      bool pt_tried = false, pt_ok = false;
      bool pf_tried = false, pf_ok = false; // (Thu 3 Dec) full path tracing
      // (Sun 6 Dec) NVIDIA RTXDI: its buffers (reservoirs, tiles, surface records, the direct light, neighbour offsets),
      // the frame its passes last ran, which surface array is this frame's
      ID3D12Resource *rx_res = nullptr, *rx_ris = nullptr, *rx_surf = nullptr, *rx_light = nullptr, *rx_offsets = nullptr;
      // (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA SHaRC: its three buffers (the hash grid's keys, this
      // frame's sums, the kept light), the frame its passes last ran, the main camera's world position then and the frame
      // before, how many times it ran; the programs with the cache in them (trace, reflections, planar view, glass, water)
      ID3D12Resource *sh_hash = nullptr, *sh_acc = nullptr, *sh_res = nullptr;
      // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) RTX Remix's NEE cache: the cells (128 bytes each) and their task
      // slots (256 bytes each); its update's program; the frame it last ran for; what it was last emptied for
      ID3D12Resource *nee_cell = nullptr, *nee_task = nullptr;
      bool nee_tried = false, nee_ok = false, nee_running = false, nee_clear = false;
      uint64_t nee_frame = ~0ull, nee_layout = 0;
      ID3D12Resource *plc = nullptr; // (Fri 18 Dec, pdz_pt_bounce_rare_level_Fri18Dec) the bounced light's level by place (u12)
      uint32_t plc_gen = 0xFFFFFFFEu;
      uint32_t nee_gen = 0xFFFFFFFEu, nee_count = 0, nee_clears = 0;
      uint64_t sh_frame = ~0ull;
      uint32_t sh_count = 0;
      uint32_t sh_gen = 0xFFFFFFFEu; // the kept level scene's generation the cache was last emptied for
      float sh_cam[3] = {}, sh_cam_prev[3] = {};
      bool sh_tried = false, sh_ok = false, sh_running = false;
      std::vector<uint8_t> sh_ps[15]; // (Thu 31 Dec night) 5 to 14: test programs v1 to v10 (pdz_test_pt_variant_Thu31Dec)
      uint32_t rx_w = 0, rx_h = 0, rx_parity = 0;
      uint64_t rx_frame = ~0ull;
      bool rx_tried = false, rx_ok = false, rx_last_valid = false;
      D3D12_GPU_VIRTUAL_ADDRESS rx_cb = 0;
      // (Mon 7 Dec, part 6) pdz_pt_restir_di2_Mon07Dec: its passes are in this build; the tiles' buffer's entries (the
      // light cells' slots come after the tiles); the passes ran with it last time (its reservoirs are not the other's)
      bool rx2_ok = false, rx_was2 = false;
      bool rx2_boil_ok = false;   // (TRACK B) the boiling filter's two programs are in this build
      uint32_t rx_offsets_mode = 0; // (TRACK B) the neighbour offsets' table: 0 low-discrepancy, 1 stratified
      uint64_t rx_ris_entries = 0;
      uint32_t noise_source = 0; // (part 6, testing) SetNoiseSource
      std::vector<uint64_t> keys; // each geometry's key (native_pt_Wed02Dec.h GeometryKey)
      // (Fri 11 Dec, TRACK B, pdz_pt_glow_per_object_Fri11Dec) each geometry's model object: pool slot + 1 | epoch << 16 (0 = none)
      std::vector<uint32_t> slots, st_slots, all_slots;
      // (Step 4) the last frame's vertices and where each of this frame's geometries was in them (its key and the
      // how-many-th draw of that key: a crate drawn five times keeps its own five)
      ID3D12Resource *pvtx = nullptr;
      D3D12_RESOURCE_STATES pvtx_state = D3D12_RESOURCE_STATE_COPY_DEST;
      D3D12_CPU_DESCRIPTOR_HANDLE pvtx_srv{}, pmap_srv[4]{};
      KeyMap<std::pair<uint32_t, uint32_t>> prev_geo; // key ^ occurrence -> first, vertices
      uint32_t prev_vertices = 0;
      std::unordered_map<uint32_t, uint32_t> prev_slot; // (Tue 15 Dec night) last frame: first vertex -> Rare's pool slot + 1
      bool pmap_ok = false;
      ID3D12PipelineState *pso_cs = nullptr;
      // (Thu 3 Dec, day) the static level scene: the level's rooms as world-space vertices, a bottom-level structure
      // per batch of rooms (an instance each, moved into view space by the frame's world-to-view matrix)
      struct StaticBatch
      {
        ID3D12Resource *blas = nullptr;
        uint64_t blas_bytes = 0;
        uint32_t first_geo = 0;
        uint8_t mask = 0xFF; // (Fri 4 Dec, part 4) 2 = only the directional light's shadow rays meet it
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometry; // read by the replay thread at its build
      };
      ID3D12PipelineState *pso_world = nullptr;
      std::vector<uint8_t> cs_world;
      bool world_tried = false;
      ID3D12Resource *svtx = nullptr, *st_scratch = nullptr;
      uint64_t st_scratch_bytes = 0;
      D3D12_RESOURCE_STATES svtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      D3D12_CPU_DESCRIPTOR_HANDLE svtx_srv{}, svtx_uav{};
      std::vector<std::unique_ptr<StaticBatch>> st_batches;
      // (Fri 4 Dec, part 4) the level's pieces that Rare draws into its shadow map only: gathered in one frame, once a level
      struct CasterPiece
      {
        uint32_t first, vertices;
        float scale[3], offset[3];
        float m[3][4]; // clip -> world
        uint64_t key;
        float texel = 0.0f; // (Sat 5 Dec) the world size of one of Rare's shadow-map texels, cm
      };
      std::vector<CasterPiece> cast;
      KeySet cast_keys;
      KeyMap<float> cast_near; // (Sat 5 Dec) CasterNear, by the traced scene's key
      ID3D12Resource *cast_so = nullptr, *cast_fill = nullptr;
      // (Sat 5 Dec, evening) the second per-vertex slot (CaptureSecond)
      struct SecondPiece
      {
        uint32_t first, vertices;
        uint64_t frame;
        uint32_t interp; // which coordinate it holds: another choice (a switch, a piece newly known) takes it again at once
      };
      KeyMap<SecondPiece> sec_map;
      ID3D12Resource *sec = nullptr, *sec_fill = nullptr;
      D3D12_CPU_DESCRIPTOR_HANDLE sec_srv{};
      D3D12_RESOURCE_STATES sec_state = D3D12_RESOURCE_STATE_STREAM_OUT;
      uint32_t sec_used = 0, sec_gen = 0xFFFFFFFDu, sec_draws = 0, sec_taken = 0, sec_refused = 0;
      uint64_t sec_frame = ~0ull, sec_reset = 0, sec_said = 0;
      bool sec_failed = false, sec_full = false;
      uint64_t cast_frame = ~0ull;
      uint32_t cast_vertices = 0, cast_gen = 0xFFFFFFFEu; // (the level they were taken for)
      uint32_t cast_cap = 0;
      uint64_t cast_next = 0;
      uint32_t cast_logged = 0, cast_refused = 0;
      size_t cast_known = 0; // how many of st_keys are in cast_keys
      uint32_t cast_keys_gen = 0xFFFFFFFEu; // the static scene's generation cast_keys was last emptied for
      std::vector<uint32_t> st_first;
      std::vector<uint64_t> st_keys;
      uint32_t st_vertices = 0, st_gen = 0xFFFFFFFFu, st_dropped = 0, st_quiet = 0, st_skipped = 0, st_failed = 0;
      uint64_t st_blas_total = 0;
      bool st_active = false, st_in_frame = false, st_dropped_frame = false, st_last_ok = false;
      std::chrono::steady_clock::time_point st_t0{};
      double st_cpu_ms = 0.0;
      std::vector<uint8_t> scan; // this frame's geometries: 1 = one of the static scene's batch
      uint32_t scan_count = 0;
      uint32_t st_empty = 0; // batches whose rooms drew nothing
      // (Tue 15 Dec, item 7: pdz_pt_animated_refit_Tue15Dec) the wind-moved pieces, summed over the log line's frames: taken
      // this frame as drawn (draws, vertices; of them the level's own pieces, Rare's model objects), left frozen in the kept
      // scene (the switch off), left out for want of room, refused as shadow-only pieces; the per-frame scene's vertices
      // and the build's render-thread time over the same frames
      uint64_t wd_draws = 0, wd_vertices = 0, wd_room = 0, wd_object = 0, wd_frozen = 0, wd_dropped = 0, wd_caster = 0;
      uint64_t wd_repeat = 0; // (of the level's own: a piece drawn before in the same frame)
      uint64_t wd_all_vertices = 0, wd_build_ns = 0, wd_capture_ns = 0;
      uint32_t wd_frames = 0, wd_most = 0, wd_now = 0, wd_lines = 0;
      D3D12_GPU_VIRTUAL_ADDRESS gobj_override = 0; // (Mon 7 Dec, TRACK B, step 4) SetGlowObjectsOverride
      // (day) Rare's model objects kept in the static scene: by pool slot, with the change number they were taken at
      struct KeptObject
      {
        std::unique_ptr<StaticBatch> batch;
        uint8_t epoch = 0;
        // (part 5) it has changed, and stays until Rare's draws of it arrive in a frame (it has to be listed again first, when it
        // is out of view): without that it was in no scene for a frame or two, and its shadow blinked
        // (captured / held: the last frame its draws were captured / left out for the kept copy)
        uint64_t leaving = 0, captured = 0, held = 0;
        // (Fri 18 Dec, item C2, pdz_pt_wind_keep_Fri18Dec) a piece of it sways in the wind: drawn, it is in the frame's own scene as
        // Rare draws it (live = the last such frame) and the kept copy is not asked; the kept copy stands in when it is not drawn
        bool windy = false;
        uint8_t windy_epoch = 0;
        uint64_t live = 0;
        uint64_t named_key = 0;
        bool named_gone = false; // Rare's last answer while it was in view: not there
        uint32_t named = 0; // (Sat 19 Dec night, A1) a named part of the level: its bit + 1; the kept copy stands while the game shows it
        // (part 2) the pieces of the object the batch holds (their geometry keys). Rare draws only the pieces of a
        // large object that are in view (a hall's floor is many): a piece not held here is captured every frame
        // like anything else. (Before: every draw of a kept object was left out, so the pieces that had been out
        // of view when it was taken were in no scene at all: holes in floors.)
        std::unordered_set<uint64_t> keys;
      };
      // (one a pool slot; after them, Fri 18 Dec night, item F1, one a swaying piece of the level itself: lw_at says which)
      std::vector<KeptObject> st_objs;
      std::unordered_map<uint64_t, uint32_t> lw_at;
      static constexpr uint32_t kLevelWind = 1536, kKept = pt::kObjectSlots + kLevelWind;
      // (part 5) the places of objects that moved on (vertices and table entries), for the next object of the same make-up:
      // something that stops and moves again all the time used up the scene's room
      struct FreePlace
      {
        uint32_t first_geo = 0, first_vertex = 0;
        std::vector<uint32_t> counts;
      };
      std::vector<FreePlace> st_free;
      // (part 2) late pieces: draws of Rare's see-through pass (water) captured after this frame's build. They wait in
      // the capture buffer and join the static scene at the start of the next frame (world space, once per piece).
      struct LatePiece
      {
        uint32_t first = 0, vertices = 0;
        float scale[3] = {}, offset[3] = {};
        uint64_t key = 0;
        bool card = false; // (milestone C) a glow card batch: made again every frame
        bool gun = false;  // (Tue 15 Dec night, 3.1) a first-person piece: laid in with the camera of the frame that takes it
      };
      // (milestone C) the glow cards' own batch: a reserved stretch of the static vertices and geometry table, filled
      // again each frame; three batches in turn (the replay thread may still read the one before)
      // (Sat 12 Dec, milestone 4: 136 / 262144 before; with each object's glass a piece of its own the Nightclub start asks for 192 a
      // frame and 56 were dropped, and 9 a frame were dropped there even before)
      // (Thu 17 Dec: 384 and 448 before. The Mansion has 459 breakable panes and Rare draws them all from the laser room: with them in, the
      // display cases there, drawn last, found no room and lost their reflections)
      static constexpr uint32_t kCardGeos = 768, kCardVertices = 786432, kLateMax = 832;
      std::unordered_set<uint64_t> late_now_keys; // (the pieces of late_now, for the same piece drawn twice)
      uint32_t card_geo0 = 0xFFFFFFFFu, card_vtx0 = 0, card_turn = 0;
      std::unique_ptr<StaticBatch> card_batches[3];
      const StaticBatch *card_live = nullptr;
      // (Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec) Rare's live snow flakes: one piece of eight-sided hulls, world
      // space, its vertices in a stretch of the static scene's buffer kept for it, built again every frame (SnowAppend)
      static constexpr uint32_t kSnowFlakes = 1536, kSnowVertices = kSnowFlakes * 24;
      // the flakes' mask, after their vertices in the same stretch: a bit for each tile of the view (320 x 192 tiles of 0.015 of
      // the view plane at distance 1, from -2.4, -1.44) that a flake's hull may show in; the shader has the same numbers (PfSnowNear)
      static constexpr uint32_t kSnowMaskW = 320, kSnowMaskH = 192, kSnowMaskBytes = kSnowMaskW * kSnowMaskH / 8, kSnowMaskVertices = kSnowMaskBytes / 20;
      uint32_t snow_geo0 = 0xFFFFFFFFu, snow_vtx0 = 0, snow_turn = 0, snow_count = 0;
      std::unique_ptr<StaticBatch> snow_batches[3];
      const StaticBatch *snow_live = nullptr;
      std::vector<LatePiece> late_now, late_pending;
      // (Wed 16 Dec, 3.1) a frame's panes and cards with the held gun's glass among them wait for that frame's camera (SetView): their
      // captured vertices are kept here meanwhile, for the capture buffer is cleared before it is known
      std::vector<LatePiece> held_cards;
      pt::ViewMatrix held_view{}; // the camera their own frame was drawn with
      uint64_t held_frame = ~0ull;
      ID3D12Resource *held_so = nullptr;
      D3D12_RESOURCE_STATES held_state = D3D12_RESOURCE_STATE_COPY_DEST;
      D3D12_CPU_DESCRIPTOR_HANDLE held_srv{};
      pt::ViewMatrix gun_lock_view{}; // (Tue 15 Dec night, 3.1) the camera the gun's glass was laid in with, for the log
      uint64_t gun_lock_frame = ~0ull;
      std::unordered_set<uint64_t> late_keys; // taken already
      float late_c0[4] = {};
      bool late_c0_ok = false;
      uint64_t wind_frame = ~0ull; // (Fri 18 Dec, item C1) the last frame with a swaying piece that asks
      std::unordered_set<uint64_t> wind_keys; // (Fri 18 Dec, item C1) the meshes Rare sways in the wind
      uint64_t wk_live = 0, wk_stand = 0; // (Fri 18 Dec, item C2) kept wind objects: left out for the live one / standing in
      uint64_t w_late = 0;
      uint32_t late_want = 0; // vertices of late pieces that found no room behind this frame's: the next frame leaves it
      uint32_t w_late_noroom = 0;
      uint32_t st_obj_count = 0;
      std::vector<std::pair<uint64_t, std::unique_ptr<StaticBatch>>> st_old; // dropped: kept alive a few frames (builds in flight)
      std::vector<uint32_t> scan_obj; // this frame's geometries: the pool slot + 1 of an object to take (0 = not one)
      std::vector<uint8_t> scan_epoch;
      uint32_t oscan_count = 0;
      uint64_t w_player = 0, w_otaken = 0, w_odropped = 0, w_oskip = 0, w_opieces = 0; // (log)
      uint64_t w_room = 0, w_scan = 0, w_append = 0, w_noview = 0; // (log) marked draws seen, appends tried, without a matrix
      uint32_t st_batch = 0; // the last batch taken (its number, from the frame's camera note)
      int st_parity = -1;   // the last batch taken (its alternating mark; -1 = none yet)
      int scan_parity = -1; // this frame's marked draws'
      uint32_t st_logged = 0;
      std::vector<uint64_t> all_keys; // the static scene's keys, then this frame's
      uint32_t geo_count = 0;
      pt::ViewMatrix view, pview; // Rare's world-to-view matrix of this frame and of the last
      uint64_t view_frame = ~0ull;
      float cbx[56] = {};
      // (Sat 5 Dec, night) the inset view: its own top level, the main view's camera rows while it is traced, the frame's
      // instances as the main view's top level had them, the inset's last camera
      ID3D12Resource *tlas2 = nullptr;
      bool inset_on = false, inst_dyn = false;
      float cbx_main[24] = {}, d2c[12] = {};
      D3D12_CPU_DESCRIPTOR_HANDLE near_srv{}; // (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) the near answer of this frame's main view
      // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) one pixel: the wall's distance for the pass being drawn
      ID3D12Resource *wall_res = nullptr;
      D3D12_RESOURCE_STATES wall_state = D3D12_RESOURCE_STATE_COMMON;
      D3D12_CPU_DESCRIPTOR_HANDLE wall_rtv{}, wall_srv{};
      bool wall_tried = false;
      // what the last one-pixel draw's ray read: while a pass would ask the same, its answer stands and is not drawn again
      struct WallKey
      {
        uint64_t frame = ~0ull, tlas = 0, mats = 0;
        uint32_t builds = 0, cm = 0, keys = 0;
        uint32_t up[3] = {};
        bool operator==(const WallKey &o) const
        {
          return frame == o.frame && tlas == o.tlas && mats == o.mats && builds == o.builds && cm == o.cm && keys == o.keys && up[0] == o.up[0] &&
                 up[1] == o.up[1] && up[2] == o.up[2];
        }
      } wall_key;
      uint32_t wall_builds = 0;               // counts every build of a top level ray structure (the main view's, the inset's)
      uint32_t wall_draws = 0, wall_kept = 0; // (the log line)
      uint32_t near_w = 0, near_h = 0;
      uint64_t near_frame = ~0ull;
      uint32_t near_reads = 0;
      float vpl[4] = {0.0f, 0.0f, 1.0f, 1.0f}; // (Sat 19 Dec night) ... as it was in the last picture
      float vpt[4] = {0.0f, 0.0f, 1.0f, 1.0f}; // (Sun 6 Dec) the camera's part of the scene (letterboxed pictures)
      std::vector<D3D12_RAYTRACING_INSTANCE_DESC> inst_main;
      pt::ViewMatrix inset_last;
      uint64_t inset_last_frame = ~0ull, inset_builds = 0;
      std::vector<std::pair<uint64_t, ID3D12PipelineState *>> psos;
      D3D12_CPU_DESCRIPTOR_HANDLE so_srv{}, vtx_uav{}, null_srv{};
      D3D12_CPU_DESCRIPTOR_HANDLE extra_srv{}; // (styles) t7 for the next Trace (the object ids)
      D3D12_CPU_DESCRIPTOR_HANDLE rec_srv[4]{}, vtx_srv{}, geo_srv[4]{}; // staging (the tables' copies run in list order)
      // the frame
      uint64_t frame = ~0ull;
      bool begun = false, built = false;
      uint32_t vertices = 0, last_vertices = 0, clear_vertices = 0, dropped = 0, skipped_vm = 0;
      float vm_scale = 0.0f, vm_offset = 0.0f; // (Fri 4 Dec) the gun's own depth range (its viewport's z scale / offset)
      bool vm_seen = false;
      KeyMap<uint64_t> vm_keys; // the first-person pieces' meshes -> the frame last drawn
      uint32_t vm_frame = 0, count_frames = 0, count_bad = 0; // (Sat 5 Dec) Rare's first-person draws this frame; the count log
      uint64_t wanted = 0; // this frame's vertices asked for, dropped ones included (the next frame's clear)
      uint32_t drop_logged = 0;
      float scale[3] = {1, 1, 1}, offset[3] = {0, 0, 0}; // the first draw's (log only)
      std::vector<uint8_t> tags; // (Sat 5 Dec) per geometry: 1 the first-person gun and hands, 2 the player's hidden body
      float gun_cot = 0.0f, gun_scale = 0.0f; // the gun's own camera; the frame's ratio to the level's (0 = not in the scene)
      uint32_t gun_draws = 0;
      std::vector<uint8_t> rec_object; // (part 4) per captured draw: one of the game's objects
      std::vector<DrawRec> recs;
      std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometry; // read by the replay thread at the build
      std::vector<uint32_t> first;                          // each geometry's first vertex
      ID3D12Resource *rs[2] = {};                           // (Sun 6 Dec) ReSTIR's light picks: [0] this frame's, [1] last frame's
      uint64_t rs_bytes = 0, rs_frame = ~0ull;
      uint32_t rs_w = 0, rs_h = 0;
      bool rs_valid = false;
      D3D12_GPU_VIRTUAL_ADDRESS geo_gpu = 0;
      ID3D12Resource *geo_res = nullptr;
      uint64_t geo_offset = 0;
      uint32_t w_frames = 0, w_built = 0;
      // (styles) the render thread's own time on the scene: the capture's bookkeeping per draw, the build's
      uint64_t w_capture_ns = 0, w_build_ns = 0;
      ID3D12Resource *rb = nullptr; // a one-time readback (diagnostic)
      int rb_state = 0;
      uint64_t rb_frame = 0;
      uint32_t rb_draw[3] = {}, rb_first[3] = {}, rb_n[3] = {};
      uint64_t w_vertices = 0, w_draws = 0;
    };
    State g;

    D3D12_RESOURCE_BARRIER Tr(ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
    {
      D3D12_RESOURCE_BARRIER b{};
      b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
      b.Transition.pResource = r;
      b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
      b.Transition.StateBefore = from;
      b.Transition.StateAfter = to;
      return b;
    }
    D3D12_RESOURCE_BARRIER Uav(ID3D12Resource *r)
    {
      D3D12_RESOURCE_BARRIER b{};
      b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
      b.UAV.pResource = r;
      return b;
    }
    D3D12_RAYTRACING_GEOMETRY_DESC Geometry(uint32_t first_vertex, uint32_t vertices)
    {
      D3D12_RAYTRACING_GEOMETRY_DESC d{};
      d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
      d.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
      d.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
      d.Triangles.VertexCount = vertices;
      d.Triangles.VertexBuffer.StartAddress = (g.vtx ? g.vtx->GetGPUVirtualAddress() : 0) + uint64_t(first_vertex) * kVtxStride;
      d.Triangles.VertexBuffer.StrideInBytes = kVtxStride;
      return d;
    }
    void BlasInputs(const D3D12_RAYTRACING_GEOMETRY_DESC *geometry, uint32_t count, D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS &in)
    {
      in = {};
      in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
      static const bool s_fast_trace = REXCVAR_GET(pdz_pt_moving_fast_trace_Thu17Dec); // (one choice a start: the buffers are sized by it)
      in.Flags = s_fast_trace ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
      in.NumDescs = count;
      in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
      in.pGeometryDescs = geometry;
    }
    // (Fri 1 Jan: pdz_pt_tlas_fast_trace_Fri01Jan) fast: 1 = 'prefer fast trace', 0 = 'prefer fast build', -1 = as the switch says now
    void TlasInputs(D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS &in, int fast = -1)
    {
      in = {};
      in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
      static const bool s_test_fast_trace = REXCVAR_GET(pdz_test_pt_tlas_fast_trace_Thu31Dec); // (Thu 31 Dec night, testing)
      const bool fast_trace = fast >= 0 ? fast != 0 : (s_test_fast_trace || REXCVAR_GET(pdz_pt_tlas_fast_trace_Fri01Jan));
      in.Flags = fast_trace ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
      in.NumDescs = kMaxInstances; // (the sizes asked for at start; a build sets its own count and address)
      in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
      in.InstanceDescs = g.instances ? g.instances->GetGPUVirtualAddress() : 0;
    }

    bool Supported(NativeDevice &dev)
    {
      if (g.supported >= 0)
      {
        return g.supported == 1;
      }
      g.supported = 0;
      if (!dev.device() || FAILED(dev.device()->QueryInterface(IID_PPV_ARGS(&g.device5))) || !g.device5)
      {
        REXLOG_WARN("pdz_fx_rt: no ID3D12Device5: the ray-traced effects stay off");
        return false;
      }
      D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5{};
      if (FAILED(dev.device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof(o5))) ||
          o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
      {
        REXLOG_WARN("pdz_fx_rt: no DXR 1.1 (ray tracing tier {}): the ray-traced effects stay off", int(o5.RaytracingTier));
        return false;
      }
      g.supported = 1;
      REXLOG_INFO("pdz_fx_rt: DXR 1.1 available: the ray-traced effects can run");
      return true;
    }

    bool EnsureResources(NativeDevice &dev)
    {
      if (g.resources || g.resources_failed)
      {
        return g.resources;
      }
      g.resources_failed = true;
      g.so = dev.CreateBuffer(kSoBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_FLAG_NONE,
                              "pdz_fx_rt captured vertices");
      g.zero = dev.CreateBuffer(kSoBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_FLAG_NONE,
                                "pdz_fx_rt zeros");
      g.fill = dev.CreateBuffer(uint64_t(kMaxDraws) * 8, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT,
                                D3D12_RESOURCE_FLAG_NONE, "pdz_fx_rt filled sizes");
      g.vtx = dev.CreateBuffer(uint64_t(kMaxVertices) * kVtxStride, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_fx_rt view-space vertices");
      g.instances = dev.CreateBuffer(sizeof(D3D12_RAYTRACING_INSTANCE_DESC), D3D12_HEAP_TYPE_UPLOAD,
                                     D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, "pdz_fx_rt instance");
      if (!g.so || !g.zero || !g.fill || !g.vtx || !g.instances)
      {
        REXLOG_WARN("pdz_fx_rt: buffers not created: the ray-traced effects stay off");
        return false;
      }
      g.vtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      const D3D12_RAYTRACING_GEOMETRY_DESC whole = Geometry(0, kMaxVertices);
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in;
      BlasInputs(&whole, 1, in);
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO blas_info{}, tlas_info{};
      g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &blas_info);
      // (Fri 1 Jan: pdz_pt_tlas_fast_trace_Fri01Jan is live) the sizes of both kinds of build, the larger of each
      TlasInputs(in, 0);
      g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &tlas_info);
      {
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO other{};
        TlasInputs(in, 1);
        g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &other);
        REXLOG_INFO("pdz_pt_tlas_fast_trace: the top level structure's sizes at the start: 'fast build' {} KB + {} KB of scratch, 'fast trace' {} KB + {} KB; "
                    "the larger of each is kept",
                    tlas_info.ResultDataMaxSizeInBytes >> 10, tlas_info.ScratchDataSizeInBytes >> 10, other.ResultDataMaxSizeInBytes >> 10,
                    other.ScratchDataSizeInBytes >> 10);
        tlas_info.ResultDataMaxSizeInBytes = std::max(tlas_info.ResultDataMaxSizeInBytes, other.ResultDataMaxSizeInBytes);
        tlas_info.ScratchDataSizeInBytes = std::max(tlas_info.ScratchDataSizeInBytes, other.ScratchDataSizeInBytes);
        tlas_info.UpdateScratchDataSizeInBytes = std::max(tlas_info.UpdateScratchDataSizeInBytes, other.UpdateScratchDataSizeInBytes);
      }
      if (!blas_info.ResultDataMaxSizeInBytes || !tlas_info.ResultDataMaxSizeInBytes)
      {
        REXLOG_WARN("pdz_fx_rt: no acceleration structure size from the driver: the ray-traced effects stay off");
        return false;
      }
      // The same vertices split over the most geometries a frame may hold: the driver's scratch grows with the number
      // of geometries (Mansion, Tue 1 Dec: 985 draws, 0.9 M triangles needed more scratch than one 3 M-triangle
      // geometry). The larger of the two, with room.
      {
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> many;
        many.reserve(kMaxDraws);
        const uint32_t each = kMaxVertices / kMaxDraws / 3 * 3;
        for (uint32_t i = 0; i < kMaxDraws; ++i)
        {
          many.push_back(Geometry(i * each, each));
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in_many;
        BlasInputs(many.data(), kMaxDraws, in_many);
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO many_info{};
        g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in_many, &many_info);
        blas_info.ResultDataMaxSizeInBytes = std::max(blas_info.ResultDataMaxSizeInBytes, many_info.ResultDataMaxSizeInBytes);
        blas_info.ScratchDataSizeInBytes = std::max(blas_info.ScratchDataSizeInBytes, many_info.ScratchDataSizeInBytes);
      }
      g.blas_bytes = blas_info.ResultDataMaxSizeInBytes * 3 / 2 + (4ull << 20);
      g.scratch_bytes = std::max(blas_info.ScratchDataSizeInBytes, tlas_info.ScratchDataSizeInBytes) * 2 + (16ull << 20);
      g.blas = dev.CreateBuffer(g.blas_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_fx_rt bottom level");
      g.tlas = dev.CreateBuffer(tlas_info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                                D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                "pdz_fx_rt top level");
      g.scratch = dev.CreateBuffer(g.scratch_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                   D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_fx_rt scratch");
      if (!g.blas || !g.tlas || !g.scratch)
      {
        REXLOG_WARN("pdz_fx_rt: acceleration structure buffers not created: the ray-traced effects stay off");
        return false;
      }
      D3D12_RANGE no_read{0, 0};
      void *p = nullptr;
      if (FAILED(g.instances->Map(0, &no_read, &p)) || !p)
      {
        return false;
      }
      D3D12_RAYTRACING_INSTANCE_DESC inst{};
      inst.Transform[0][0] = inst.Transform[1][1] = inst.Transform[2][2] = 1.0f;
      inst.InstanceMask = 0xFF;
      inst.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
      inst.AccelerationStructure = g.blas->GetGPUVirtualAddress();
      std::memcpy(p, &inst, sizeof(inst));
      g.instances->Unmap(0, nullptr);
      // descriptors: the capture as a raw SRV (the conversion's input), the vertices as a raw UAV (its output)
      g.so_srv = dev.AllocStagingSrv();
      g.vtx_uav = dev.AllocStagingSrv();
      g.null_srv = dev.AllocStagingSrv();
      for (int i = 0; i < 4; ++i)
      {
        g.rec_srv[i] = dev.AllocStagingSrv();
        g.geo_srv[i] = dev.AllocStagingSrv();
      }
      g.vtx_srv = dev.AllocStagingSrv();
      if (!g.so_srv.ptr || !g.vtx_uav.ptr || !g.null_srv.ptr || !g.rec_srv[3].ptr || !g.geo_srv[3].ptr || !g.vtx_srv.ptr)
      {
        return false;
      }
      D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
      raw.Format = DXGI_FORMAT_R32_TYPELESS;
      raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
      raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
      raw.Buffer.NumElements = UINT(kSoBytes / 4);
      dev.device()->CreateShaderResourceView(g.so, &raw, g.so_srv);
      D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
      uav.Format = DXGI_FORMAT_R32_TYPELESS;
      uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
      uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
      uav.Buffer.NumElements = UINT(uint64_t(kMaxVertices) * kVtxStride / 4);
      dev.device()->CreateUnorderedAccessView(g.vtx, nullptr, &uav, g.vtx_uav);
      raw.Buffer.NumElements = UINT(uint64_t(kMaxVertices) * kVtxStride / 4);
      dev.device()->CreateShaderResourceView(g.vtx, &raw, g.vtx_srv);
      D3D12_SHADER_RESOURCE_VIEW_DESC nul{};
      nul.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      nul.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      nul.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      nul.Texture2D.MipLevels = 1;
      dev.device()->CreateShaderResourceView(nullptr, &nul, g.null_srv);
      g.geometry.reserve(kMaxDraws);
      g.first.reserve(kMaxDraws);
      REXLOG_INFO("pdz_fx_rt: buffers made: capture {} MB (up to {} triangles), view-space vertices {} MB, bottom level {} MB, "
                  "scratch {} MB",
                  kSoBytes >> 20, kMaxVertices / 3, (uint64_t(kMaxVertices) * kVtxStride) >> 20, g.blas_bytes >> 20,
                  g.scratch_bytes >> 20);
      g.resources = true;
      g.resources_failed = false;
      return true;
    }

    // ---- RecList::Call targets (replay thread, in list order)
    struct CopyArgs
    {
      ID3D12Resource *dst, *src;
      uint64_t bytes;
    };
    void DoCopy(ID3D12GraphicsCommandList *list, const void *data)
    {
      const CopyArgs &a = *static_cast<const CopyArgs *>(data);
      list->CopyBufferRegion(a.dst, 0, a.src, 0, a.bytes);
    }
    void DoTarget(ID3D12GraphicsCommandList *list, const void *data)
    {
      list->SOSetTargets(0, 1, static_cast<const D3D12_STREAM_OUTPUT_BUFFER_VIEW *>(data));
    }
    struct BuildArgs
    {
      const D3D12_RAYTRACING_GEOMETRY_DESC *geometry; // g.geometry's storage: untouched until the next frame
      uint32_t count;
      D3D12_GPU_VIRTUAL_ADDRESS instances; // (day) this frame's instances (the frame's upload memory)
      uint32_t instance_count;
    };
    struct StaticBuildArgs
    {
      const D3D12_RAYTRACING_GEOMETRY_DESC *geometry; // a StaticBatch's storage: kept while the batch lives
      uint32_t count;
      D3D12_GPU_VIRTUAL_ADDRESS dest, scratch;
      ID3D12Resource *dest_res, *scratch_res;
    };
    bool List4(ID3D12GraphicsCommandList *list)
    {
      if (g.list4_of != list)
      {
        if (g.list4)
        {
          g.list4->Release();
          g.list4 = nullptr;
        }
        list->QueryInterface(IID_PPV_ARGS(&g.list4));
        g.list4_of = list;
      }
      return g.list4 != nullptr;
    }
    void DoBuildStatic(ID3D12GraphicsCommandList *list, const void *data)
    {
      const StaticBuildArgs &a = *static_cast<const StaticBuildArgs *>(data);
      if (!List4(list))
      {
        return;
      }
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC d{};
      d.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
      d.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
      d.Inputs.NumDescs = a.count;
      d.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
      d.Inputs.pGeometryDescs = a.geometry;
      d.DestAccelerationStructureData = a.dest;
      d.ScratchAccelerationStructureData = a.scratch;
      g.list4->BuildRaytracingAccelerationStructure(&d, 0, nullptr);
      D3D12_RESOURCE_BARRIER u[2] = {Uav(a.dest_res), Uav(a.scratch_res)};
      g.list4->ResourceBarrier(2, u);
    }
    // (Sat 5 Dec, night) the inset's top level: the same bottom levels, its own camera
    struct TopArgs
    {
      D3D12_GPU_VIRTUAL_ADDRESS instances;
      uint32_t count;
      ID3D12Resource *dest;
    };
    void DoBuildTop(ID3D12GraphicsCommandList *list, const void *data)
    {
      const TopArgs &a = *static_cast<const TopArgs *>(data);
      if (!List4(list))
      {
        return;
      }
      D3D12_RESOURCE_BARRIER u0[2] = {Uav(g.scratch), Uav(a.dest)};
      g.list4->ResourceBarrier(2, u0);
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC d{};
      TlasInputs(d.Inputs);
      d.Inputs.NumDescs = a.count;
      d.Inputs.InstanceDescs = a.instances;
      d.DestAccelerationStructureData = a.dest->GetGPUVirtualAddress();
      d.ScratchAccelerationStructureData = g.scratch->GetGPUVirtualAddress();
      g.list4->BuildRaytracingAccelerationStructure(&d, 0, nullptr);
      D3D12_RESOURCE_BARRIER u1[2] = {Uav(a.dest), Uav(g.scratch)};
      g.list4->ResourceBarrier(2, u1);
    }
    void DoBuild(ID3D12GraphicsCommandList *list, const void *data)
    {
      const BuildArgs &a = *static_cast<const BuildArgs *>(data);
      if (!List4(list))
      {
        return;
      }
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC d{};
      D3D12_RESOURCE_BARRIER u[2] = {Uav(g.blas), Uav(g.scratch)};
      if (a.count) // (day: a frame may hold nothing but the static level scene)
      {
        BlasInputs(a.geometry, a.count, d.Inputs);
        d.DestAccelerationStructureData = g.blas->GetGPUVirtualAddress();
        d.ScratchAccelerationStructureData = g.scratch->GetGPUVirtualAddress();
        g.list4->BuildRaytracingAccelerationStructure(&d, 0, nullptr);
        g.list4->ResourceBarrier(2, u);
      }
      d = {};
      TlasInputs(d.Inputs);
      d.Inputs.NumDescs = a.instance_count;
      d.Inputs.InstanceDescs = a.instances;
      d.DestAccelerationStructureData = g.tlas->GetGPUVirtualAddress();
      d.ScratchAccelerationStructureData = g.scratch->GetGPUVirtualAddress();
      g.list4->BuildRaytracingAccelerationStructure(&d, 0, nullptr);
      u[0] = Uav(g.tlas);
      g.list4->ResourceBarrier(1, u);
    }

    // (Thu 3 Dec, day) the static level scene, once a frame: another level drops it; when the game side has marked
    // every room and no marked draw has come for a few frames, it joins the traced scene.
    NativeDevice *g_dev_for_release = nullptr;
    void StaticNewFrame()
    {
      const uint32_t gen = pt::StaticGeneration();
      if (gen != g.st_gen)
      {
        g.st_gen = gen;
        for (auto &b : g.st_batches)
        {
          if (b->blas && g_dev_for_release)
          {
            g_dev_for_release->ReleaseLater(b->blas);
          }
        }
        for (uint32_t i = 0; i < g.st_objs.size(); ++i)
        {
          if (g.st_objs[i].batch)
          {
            if (g.st_objs[i].batch->blas && g_dev_for_release)
            {
              g_dev_for_release->ReleaseLater(g.st_objs[i].batch->blas);
            }
            g.st_old.emplace_back(g_dev_for_release ? g_dev_for_release->frame_index() : 0, std::move(g.st_objs[i].batch));
            g.st_objs[i].batch.reset();
            g.st_objs[i].leaving = 0;
            pt::SetObjectInScene(i, false);
          }
          g.st_objs[i].named = 0;
          g.st_objs[i].named_gone = false;
        }
        ForgetNamedBoxes();
        g.lw_at.clear(); // (Sat 19 Dec night, A1: the last level's pieces held places in the list)
        g.st_obj_count = 0;
        // (the batches' geometry lists may still be read by a build on the replay thread: kept one generation)
        static std::vector<std::unique_ptr<State::StaticBatch>> s_old;
        s_old = std::move(g.st_batches);
        g.st_batches.clear();
        g.late_keys.clear(); // (part 2) the late pieces went with the scene
        pt::sky::Forget();
        g.st_first.clear();
        g.card_geo0 = 0xFFFFFFFFu; // (milestone C) its reserved stretch went with the scene
        g.card_live = nullptr;
        g.snow_geo0 = 0xFFFFFFFFu; // (Mon 21 Dec, snow job part 3) the flakes' stretch too
        g.snow_live = nullptr;
        g.snow_count = 0;
        g.st_keys.clear();
        g.st_slots.clear();
        g.cast_near.clear();
        g.st_free.clear();
        g.st_vertices = 0;
        g.st_blas_total = 0;
        g.st_dropped = g.st_quiet = g.st_failed = g.st_empty = 0;
        g.st_parity = -1;
        g.st_last_ok = false;
        g.st_batch = 0;
        g.st_logged = 0;
        g.st_active = false;
        g.st_cpu_ms = 0.0;
        g.st_t0 = std::chrono::steady_clock::now();
        pt::SetStaticActive(false);
      }
      if (!pt::StaticLevelOn())
      {
        if (g.st_active)
        {
          g.st_active = false;
          pt::SetStaticActive(false);
        }
        return;
      }
      if (g.st_objs.size() != State::kKept)
      {
        g.st_objs.resize(State::kKept);
      }
      if (g.st_obj_count && g_dev_for_release)
      {
        const uint64_t frame = g_dev_for_release->frame_index();
        for (uint32_t i = 0; i < pt::kObjectSlots; ++i)
        {
          State::KeptObject &o = g.st_objs[i];
          if (o.batch && o.epoch != uint8_t(pt::ObjectEpoch(i)))
          {
            // it moved, was freed or replaced since it was taken
            if (!o.leaving)
            {
              o.leaving = frame;
              pt::SetObjectInScene(i, false);
            }
            if ((o.captured < o.leaving || o.held + 1 >= frame) && frame < o.leaving + 6)
            {
              continue;
            }
            if (o.batch->blas)
            {
              g_dev_for_release->ReleaseLater(o.batch->blas);
              g.st_blas_total -= std::min(g.st_blas_total, o.batch->blas_bytes);
            }
            if (g.st_free.size() < 4096 && o.batch->first_geo < g.st_first.size())
            {
              State::FreePlace fp;
              fp.first_geo = o.batch->first_geo;
              fp.first_vertex = g.st_first[o.batch->first_geo];
              for (const D3D12_RAYTRACING_GEOMETRY_DESC &d : o.batch->geometry)
              {
                fp.counts.push_back(d.Triangles.VertexCount);
              }
              g.st_free.push_back(std::move(fp));
            }
            g.st_old.emplace_back(frame, std::move(o.batch));
            o.batch.reset();
            o.leaving = 0;
            --g.st_obj_count;
            ++g.w_odropped;
            pt::SetObjectInScene(i, false);
          }
        }
        std::erase_if(g.st_old, [&](const auto &e) { return frame > e.first + 16; });
      }
      const bool any = !g.st_batches.empty() || g.st_obj_count > 0;
      if (g.st_active != any)
      {
        g.st_active = any;
        pt::SetStaticActive(any);
      }
      // a line when the scene has stopped growing for a second (and again after it grew)
      pt::SetCastersWanted(g.st_active && g.cast_gen != g.st_gen && g.st_quiet >= 100);
      if (g.st_active && g.st_quiet < 1000 && ++g.st_quiet == 120)
      {
        REXLOG_INFO("pdz_pt_full: static level scene: {} batches, {} geometries, {} triangles; vertices {} MB, bottom "
                    "levels {} MB, scratch {} MB; {:.2f} s since the first part ({:.1f} ms of render-thread CPU in all); "
                    "{} marked draws left out (no room in a frame's capture, taken again), {} batches refused, {} batches "
                    "of parts without a draw",
                    g.st_batches.size(), g.st_first.size(), g.st_vertices / 3, (uint64_t(g.st_vertices) * kStaticStride) >> 20,
                    g.st_blas_total >> 20, g.st_scratch_bytes >> 20,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - g.st_t0).count(), g.st_cpu_ms, g.st_dropped,
                    g.st_failed, g.st_empty);
      }
    }

    void NewFrame(uint64_t frame)
    {
      if (g.frame == frame)
      {
        return;
      }
      if (const int32_t every = REXCVAR_GET(pdz_pt_scene_count_log_Sat05Dec); every > 0 && g.frame != ~0ull)
      {
        // (Sat 5 Dec) the frame that has just ended: what its traced scene held
        uint32_t first = 0, body = 0, objects = 0;
        for (size_t i = 0; i < g.rec_object.size(); ++i)
        {
          first += g.rec_object[i] == 2 ? 1u : 0u;
          objects += g.rec_object[i] == 1 ? 1u : 0u;
          body += i < g.tags.size() && g.tags[i] == 2 ? 1u : 0u;
        }
        g.count_bad += first != 0 && g.vm_frame == 0 ? 1u : 0u;
        if (++g.count_frames >= uint32_t(every))
        {
          REXLOG_INFO("pdz_pt_count: frame {}: this frame's pieces {} (first-person {}, hidden body {}, Rare's objects {}, other {}); "
                      "Rare's first-person draws this frame {}; frames since the last line with a first-person piece and no such "
                      "draw: {} | kept: objects {}, late pieces taken {}, late pieces waiting {}, static scene {} geometries {} "
                      "triangles in {} batches, dropped batches not yet freed {}, free places {}",
                      g.frame, g.rec_object.size(), first, body, objects, g.rec_object.size() - first - objects,
                      g.vm_frame, g.count_bad, g.st_obj_count, g.late_keys.size(), g.late_pending.size(), g.st_first.size(),
                      g.st_vertices / 3, g.st_batches.size(), g.st_old.size(), g.st_free.size());
          g.count_frames = g.count_bad = 0;
        }
      }
      g.vm_frame = 0;
      if (g.frame != ~0ull && !g.geometry.empty())
      {
        ++g.w_frames;
        g.w_built += g.built ? 1 : 0;
        g.w_vertices += g.vertices;
        g.w_draws += g.geometry.size();
        if (g.w_frames >= 600)
        {
          REXLOG_INFO("pdz_fx_rt: last {} frames: built {} | per frame: draws captured {:.0f}, triangles {:.0f}, dropped {}, "
                      "view-model draws left out {} | render-thread CPU per frame: capture {:.0f} us, build {:.0f} us",
                      g.w_frames, g.w_built, double(g.w_draws) / g.w_frames, double(g.w_vertices) / g.w_frames / 3.0, g.dropped,
                      g.skipped_vm, double(g.w_capture_ns) / g.w_frames / 1000.0, double(g.w_build_ns) / g.w_frames / 1000.0);
          if (pt::StaticLevelOn() && pt::LogOn())
          {
            REXLOG_INFO("pdz_pt_full: static level scene: last {} frames: room draws seen {}, of a batch {}, appends tried {} "
                        "(no camera matrix {}), batches {}, in the scene {}, room draws left out {}, last mark {}",
                        g.w_frames, g.w_room, g.w_scan, g.w_append, g.w_noview, g.st_batches.size(), g.st_active, g.st_skipped,
                        g.st_parity);
          }
          if (pt::StaticLevelOn() && pt::LogOn())
          {
            REXLOG_INFO("pdz_pt_full: static objects: {} kept now ({} taken, {} dropped, {} draws with other pieces, {:.0f} of their draws a frame left out of "
                        "the per-frame scene); the player's hidden body: {:.1f} draws a frame; static scene in all: {} "
                        "geometries, {} triangles, vertices {} MB, structures {} MB",
                        g.st_obj_count, g.w_otaken, g.w_odropped, g.w_opieces, double(g.w_oskip) / g.w_frames, double(g.w_player) / g.w_frames,
                        g.st_first.size(), g.st_vertices / 3, (uint64_t(g.st_vertices) * kStaticStride) >> 20, g.st_blas_total >> 20);
          }
          g.w_player = g.w_otaken = g.w_odropped = g.w_oskip = g.w_opieces = 0;
          g.w_room = g.w_scan = g.w_append = g.w_noview = 0;
          g.w_frames = g.w_built = 0;
          g.w_capture_ns = g.w_build_ns = 0;
          g.w_vertices = g.w_draws = 0;
        }
      }
      // (Tue 15 Dec, item 7) the wind-moved pieces of the frames just ended: every 120 frames with the switch on; with it
      // off, only while pdz_pt_scene_count_log_Sat05Dec asks for the scene's counts (what the kept scene holds frozen)
      if (g.frame != ~0ull)
      {
        g.wd_most = std::max(g.wd_most, g.wd_now);
        g.wd_now = 0;
        g.wd_all_vertices += g.vertices;
        if (++g.wd_frames >= 120)
        {
          const bool refit = REXCVAR_GET(pdz_pt_animated_refit_Tue15Dec);
          if ((refit || REXCVAR_GET(pdz_pt_scene_count_log_Sat05Dec) > 0) && pt::FullOn() && g.wd_lines < 2000 &&
              (g.wd_draws || g.wd_frozen || g.wd_caster || g.wd_dropped || refit))
          {
            ++g.wd_lines;
            const double n = double(g.wd_frames);
            REXLOG_INFO("pdz_pt_refit: last {} frames, switch {}: wind-moved pieces taken as drawn {:.1f} a frame (most {}), {:.0f} "
                        "vertices = {:.0f} triangles a frame, {:.1f} % of the per-frame scene's {:.0f} vertices; of them the level's "
                        "own {:.1f} (repeated copies {:.1f}), model objects {:.1f}; left frozen in the kept scene {:.1f} a frame; left out for want of room "
                        "{}; refused as shadow-only pieces {}; kept copies: standing in for trees out of the picture {:.1f} a frame, left out for the live one {:.1f} | render-thread CPU a frame: capture {:.3f} ms, per-frame structure "
                        "{:.3f} ms",
                        g.wd_frames, refit ? "ON" : "off", double(g.wd_draws) / n, g.wd_most, double(g.wd_vertices) / n,
                        double(g.wd_vertices) / n / 3.0, g.wd_all_vertices ? 100.0 * double(g.wd_vertices) / double(g.wd_all_vertices) : 0.0,
                        double(g.wd_all_vertices) / n, double(g.wd_room) / n, double(g.wd_repeat) / n, double(g.wd_object) / n, double(g.wd_frozen) / n,
                        g.wd_dropped, g.wd_caster, double(g.wk_stand) / n, double(g.wk_live) / n, double(g.wd_capture_ns) / n / 1.0e6, double(g.wd_build_ns) / n / 1.0e6);
          }
          g.wd_draws = g.wd_vertices = g.wd_room = g.wd_object = g.wd_frozen = g.wd_dropped = g.wd_caster = g.wd_repeat = 0;
          g.wd_all_vertices = g.wd_build_ns = g.wd_capture_ns = 0;
          g.wk_live = g.wk_stand = 0;
          g.wd_frames = g.wd_most = 0;
        }
      }
      // (Step 4) this frame's geometries become the last frame's (when built)
      g.prev_geo.clear();
      g.prev_slot.clear();
      g.prev_vertices = 0;
      if (g.built && (pt::RealtimeOn() || pt::FullOn()))
      {
        std::unordered_map<uint64_t, uint32_t> seen;
        for (size_t i = 0; i < g.keys.size() && i < g.first.size(); ++i)
        {
          const uint32_t slot = i < g.slots.size() ? g.slots[i] & 0xFFFu : 0u;
          const uint64_t own = g.keys[i] ^ (REXCVAR_GET(pdz_pt_motion_by_object_Tue15Dec) ? uint64_t(slot) * 0xD6E8FEB86659FD93ull : 0ull);
          const uint32_t occ = seen[own]++;
          g.prev_geo[own ^ (uint64_t(occ) * 0x9E3779B97F4A7C15ull)] = {g.first[i], g.geometry[i].Triangles.VertexCount};
          g.prev_slot[g.first[i]] = slot;
        }
        g.prev_vertices = g.vertices;
      }
      g.pmap_ok = false;
      g.last_vertices = uint32_t(std::min<uint64_t>(kMaxVertices, std::max<uint64_t>(g.vertices, g.wanted)));
      g.wanted = 0;
      g.frame = frame;
      g.card_live = nullptr; // (milestone C) this frame's cards come with the late pieces, or there are none
      g.snow_live = nullptr; // (Mon 21 Dec, snow job part 3) this frame's flakes come at its scene build, or there are none
      g.snow_count = 0;
      g.late_pending = std::move(g.late_now);
      g.late_now.clear();
      g.late_now_keys.clear();
      g.begun = g.built = false;
      g.vertices = g.dropped = g.skipped_vm = 0;
      g.geometry.clear();
      g.first.clear();
      g.recs.clear();
      g.rec_object.clear();
      g.tags.clear();
      g.gun_draws = 0;
      g.gun_scale = 0.0f;
      g.keys.clear();
      g.slots.clear();
      g.scan.clear();
      g.scan_obj.clear();
      g.scan_epoch.clear();
      g.oscan_count = 0;
      g.scan_count = 0;
      g.scan_parity = -1;
      g.st_dropped_frame = false;
      g.geo_gpu = 0;
      g.geo_res = nullptr;
      StaticNewFrame();
    }

    void Begin(RecList *list)
    {
      g.clear_vertices = uint32_t(std::min<uint64_t>(kMaxVertices, uint64_t(g.last_vertices) * 5 / 4 + 65536 + uint64_t(g.late_want)));
      g.late_want = 0;
      if (pt::StaticLevelOn() && !g.st_active)
      {
        g.clear_vertices = kMaxVertices; // (day) while a level's rooms are gathered: a frame may hold far more than the last
      }
      D3D12_RESOURCE_BARRIER b[2] = {Tr(g.so, g.so_state, D3D12_RESOURCE_STATE_COPY_DEST),
                                     Tr(g.fill, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_DEST)};
      list->ResourceBarrier(2, b);
      CopyArgs c{g.so, g.zero, uint64_t(g.clear_vertices) * kSoStride};
      list->Call(DoCopy, &c, sizeof(c));
      c = CopyArgs{g.fill, g.zero, uint64_t(kMaxDraws) * 8};
      list->Call(DoCopy, &c, sizeof(c));
      b[0] = Tr(g.so, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
      b[1] = Tr(g.fill, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
      list->ResourceBarrier(2, b);
      g.so_state = D3D12_RESOURCE_STATE_STREAM_OUT;
      g.begun = true;
    }

    // (Tue 15 Dec, item 6) the serialized root signatures' hashes (0 graphics, 1 compute, 2 path tracing): part of a saved
    // pipeline's key (ptcache::MakePso), so a changed root signature makes its pipelines again by itself
    uint64_t g_root_ids[3] = {};

    bool CompileDxil(const std::string &source, std::vector<uint8_t> &out, const char *what)
    {
      std::string errors;
      // (Tue 15 Dec, item 6: pdz_pt_shader_cache_Tue15Dec) from the background compile or the disk cache when it is there;
      // else, and with the switch off, compiled here as before (depth20e4::CompilePixelShader)
      if (!ptcache::Dxil(source, out, what, errors) || out.empty())
      {
        REXLOG_ERROR("pdz_fx_rt: {} shader failed: {}", what, errors.substr(0, 800));
        out.clear();
        return false;
      }
      return true;
    }

    ID3D12RootSignature *MakeRoot(NativeDevice &dev, bool compute)
    {
      D3D12_DESCRIPTOR_RANGE srv{}, uav{};
      srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      srv.NumDescriptors = 8;
      srv.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
      uav.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
      uav.NumDescriptors = 1;
      uav.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
      D3D12_ROOT_PARAMETER params[3]{};
      if (compute)
      {
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.Num32BitValues = sizeof(ConvertConstants) / 4;
      }
      else
      {
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      }
      params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      params[1].DescriptorTable.NumDescriptorRanges = 1;
      params[1].DescriptorTable.pDescriptorRanges = &srv;
      params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      params[2].DescriptorTable.NumDescriptorRanges = 1;
      params[2].DescriptorTable.pDescriptorRanges = &uav;
      D3D12_STATIC_SAMPLER_DESC samplers[2]{};
      for (uint32_t i = 0; i < 2; ++i)
      {
        samplers[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
        samplers[i].ShaderRegister = i;
      }
      D3D12_ROOT_SIGNATURE_DESC rs{};
      rs.NumParameters = compute ? 3 : 2;
      rs.pParameters = params;
      rs.NumStaticSamplers = 2;
      rs.pStaticSamplers = samplers;
      ID3DBlob *blob = nullptr, *errors = nullptr;
      ID3D12RootSignature *root = nullptr;
      if (SUCCEEDED(dev.serialize_root_signature()(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)))
      {
        dev.device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root));
        g_root_ids[compute ? 1 : 0] = ptcache::Hash(blob->GetBufferPointer(), blob->GetBufferSize()); // (item 6)
      }
      if (blob)
      {
        blob->Release();
      }
      if (errors)
      {
        errors->Release();
      }
      return root;
    }

    // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) the one-pixel pass drawn before each path tracing pass: the wall's distance
    // by the rule's own ray (PtWallDistance), with the constants and tables of the pass that follows
    const char kPtWall[] = R"HLSL(
float4 main(float4 pos : SV_Position) : SV_Target
{
  uint cm = (fri.w >> 13) & 1023u;
  return float4(PtWallDistance(PtFlatLook(), float(cm) + 20.0), 0.0, 0.0, 1.0);
}
)HLSL";
    bool WallOnce()
    {
      static const bool s_on = REXCVAR_GET(pdz_pt_wall_ray_once_Fri01Jan); // (one choice a start: the programs are compiled by it)
      return s_on;
    }
    // the path tracing programs' shared text: with the switch off, the text of 2.0.2 (the wall ray inside the rays' loops)
    std::string PtCommonText() { return std::string(WallOnce() ? "" : "#define PDZ_WALL_RAY_IN_LOOP 1\n") + kPtCommon; }

    // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) THE SWITCH WORDS, IN THIS ONE PLACE. Every path tracing pass sends the words
    // rxo, ppx, trb, nee, rfl, rf2, tue, wed and fri made here (this text stood inside Trace() up to now and is unchanged; only what
    // belongs to the pass being drawn comes in through SwitchIn). The game's start makes them once more, with no pass at all, to
    // compare their fixed parts with the table (FixedSet below): the same lines, so the two cannot disagree.
    struct SwitchIn
    {
      bool trace_pass = false, reflect_pass = false, mirror_round_pass = false; // the pass: trace; reflect; reflect / water / glass / mirror
      bool inset = false;                                                        // the small picture-in-picture view
      bool rx_trace = false, mask_hidden = false, gobj_lights = false, gobj_areas = false, nee_live = false, nee_clear = false;
      bool plc = false, snow = false; // the level's place buffer is there; traced flakes are in this view's scene
      uint32_t noise_source = 0, nee_count = 0;
    };
    float SwitchRstZ() { return pt::LanternCandleOn() ? 2.0f + std::min(pt::LanternCandleCm(), 20.0f) / 100.0f : pt::LampShadowsOn() ? 1.0f : 0.0f; }
    float SwitchRstW() { return 2.0f * float(pt::CausticReach()); } // (Sun 13 Dec overnight, Fix 4b: pdz_pt_caustic_reach_Sun13Dec) rst.w / 2
    void SwitchWords(const SwitchIn &in, uint8_t *cb)
    {
      // (y: + 256 x pdz_pt_char_lamps_Tue08Dec, TRACK B: the pixels that weigh every lamp of their place)
      const float rxo[4] = {in.rx_trace ? 1.0f : 0.0f, float(pt::LightCandidates() + 256 * pt::CharLamps()), pt::GlowOnePassOn() ? 1.0f : 0.0f,
                              float((pt::FillLightsOn() ? 1u : 0u) | (pt::GlowWhereUnlitOn() ? 2u : 0u) | (pt::OneJoOn() && !in.inset && !pt::PlayerModelOn() ? 4u : 0u) | (pt::RrSpecAlbedoOn() ? 8u : 0u) | (pt::RrGunMotionOn() ? 16u : 0u) | (pt::RrGunOutOn() ? 32u : 0u)) + // (not an inset camera: its eye is not hers)
                                  64.0f * float(pt::BodyReflMinCm())}; // (y, z: Sun 6 Dec, I; w: CLUB bits 1 2 4 8 16 32, + 64 x cm)
      // (Mon 7 Dec, part 2: with pdz_pt_player_model_Mon07Dec, RTX Remix's player model rules have no distance rule: bit 4 stays off)
      std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16, rxo, 16);
      const float ppx[4] = {float(pt::PathsPerPixel()), pt::GuideMipOn() ? std::exp2(fx::SceneMipBias()) : 1.0f, pt::FogOnceOn() ? 1.0f : 0.0f,
                              in.trace_pass && !in.inset ? float(in.noise_source + (uint32_t(pt::BounceDarkExtra()) << 8)) : 0.0f}; // (Thu 10 Dec, TRACK C: + bits 8-10 the extra bounce rays where no direct light) // (Mon 7 Dec, part 4; y: the guide's texture footprint scale; w: part 6, the noise measurement's one source)
      std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16, ppx, 16);
      // (Mon 7 Dec, TRACK B) x reflections as one path, y the masked water pass, z the glow objects' lights (step 4), w their
      // areas' lists (step 5)
      const float trb[4] = {pt::ReflOnePathOn() ? 1.0f : 0.0f, (in.mask_hidden ? 1.0f : 0.0f) + (pt::WaterNormalWorldOn() ? 2.0f : 0.0f) + 4.0f * float(pt::WaterFrame()) + (pt::WaterRippleRareOn() ? 16.0f : 0.0f), // (y + 2: the water normal is a world direction; + 4 x pdz_pt_water_frame_Sun13Dec)
                            in.gobj_lights && !in.inset ? 1.0f + float(pt::GlowObjectsTest()) : 0.0f, // (z: 1 + the test's bits)
                            in.gobj_areas && !in.inset ? 1.0f : 0.0f};
      std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16 + 16, trb, 16);
      // (TRACK B: pdz_pt_nee_cache_Mon07Dec) nee: Remix's own numbers (minRange 400, resolution 8)
      const float nee[4] = {in.nee_live ? 1.0f + 2.0f * float(pt::NeeCacheTest() | (in.nee_clear ? 32u : 0u)) : 0.0f, 400.0f, 8.0f,
                            float(in.nee_count & 0xFFFFFu)};
      std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16 + 16 + 16 + 48, nee, 16);
      const float rfl[4] = {pt::ReflLobeChoiceOn() ? 1.0f : 0.0f, pt::ReflRouletteOn() ? 1.0f : 0.0f,
                            (pt::GlassOneSampleOn() ? 1.0f : 0.0f) + (pt::GlassLobeChoiceOn() ? 2.0f : 0.0f) + (pt::GlassFresnelOn() ? 4.0f : 0.0f), float(pt::FireflyRemix() | pt::LampFittingBits())};
      std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16 + 16 + 16 + 48 + 16, rfl, 16);
      const float rf2[4] = {float(pt::ReflCostTest() | (pt::FxBoxesOn() ? 16u : 0u) | ((pt::ReferenceRefl() & 7u) << 5) | ((pt::CostTest() & 63u) << 8) | (pt::EyeRayShortOn() ? 16384u : 0u) | (pt::NoiseModelsOn() ? 32768u : 0u) | (pt::ReflPartTest() << 16) | (pt::GlassFlatMirror() << 20) | (pt::SmoothNormalsOn() ? 1u << 22 : 0u) | (pt::TerminatorOn() ? 1u << 23 : 0u)), pt::SharcKeyNormalOn() ? (pt::CacheLiteOn() ? 3.0f : 1.0f) : 0.0f, (pt::ReflFxChanceOn() ? 1.0f : 0.0f) + (pt::LeafThroughOn() ? 2.0f : 0.0f) + (pt::CharCoatPhysical() ? 4.0f : 0.0f) + (pt::FrostedOn() ? 4096.0f : 0.0f) + float(pt::PolishBits()),
                            float(pt::ReflLightRis() + 256u * pt::ReflSide() + (pt::SoftWholeOn() ? 65536u : 0u) + pt::RareRuleBits())}; // (Tue 8 Dec, TRACK B; Sat 12 Dec: + 256 x pdz_pt_refl_side)
      std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16 + 16 + 16 + 48 + 16 + 16, rf2, 16);
      // (Tue 15 Dec day) tue, after rf2 (byte 720 of 768). Today's switches go here and nowhere else
      static_assert(256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16 + 16 + 16 + 48 + 16 + 16 + 16 + 16 == 736, "tue sits at byte 720 of the 768-byte block (32 bytes stay free after it)");
      const float tue[4] = {float(pt::TueBits()), pt::TueY(), pt::TueZ(), pt::TueW()};
      std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16 + 16 + 16 + 48 + 16 + 16 + 16, tue, 16);
      const uint32_t wed[4] = {pt::WedX(), pt::WedY(), pt::WedZ(), pt::WedW()}; // (Wed 16 Dec day) byte 736
      std::memcpy(cb + 736, wed, 16);
      // (Mon 21 Dec, snow job part 3; Wed 30 Dec, into 2.0) fri.y bit 256: the traced flakes are in this frame's scene. Their other
      // bits are in rnd.w (bits 4-23, above): fri.y's bits 9-23 belong to the 22 and 25 Dec switches
      const uint32_t fri[4] = {(pt::FriX() & ~(in.plc ? 0u : 1u)) | (in.plc && in.trace_pass && !in.inset ? 2u : 0u), pt::FriYPass(in.trace_pass) | (in.snow ? 256u : 0u), pt::FriZ(),
                               pt::FriW() & (in.mirror_round_pass ? ~0u : ~16u)}; // (Fri 18 Dec) byte 752
      std::memcpy(cb + 752, fri, 16);
      {
        // the proof that every packed word still reads right: each is a whole number below 2^24 (a float's exact range). Logged
        // when a word changes (a switch turned), never per frame
        static uint32_t s_seen[4] = {~0u, ~0u, ~0u, ~0u};
        const uint32_t now[4] = {uint32_t(rf2[0]), uint32_t(rf2[2]), uint32_t(rf2[3]), uint32_t(tue[0])};
        if (in.reflect_pass && std::memcmp(s_seen, now, sizeof(now)) != 0)
        {
          std::memcpy(s_seen, now, sizeof(now));
          const bool exact = rf2[0] == float(now[0]) && rf2[2] == float(now[1]) && rf2[3] == float(now[2]) && tue[0] == float(now[3]) &&
                             now[0] < 16777216u && now[1] < 16777216u && now[2] < 16777216u && now[3] < 16777216u;
          REXLOG_INFO("pdz_pt packed words: rf2.x {:#x} rf2.z {:#x} rf2.w {:#x} tue.x {:#x} ({})", now[0], now[1], now[2], now[3],
                      exact ? "each exact, below 2^24" : "NOT EXACT: A PACKED WORD IS OVER ITS RANGE");
        }
      }
    }
    // one part of the table against a block: true = equal (a live part is always equal)
    bool FixedPartEqual(const fixedsw::Word &w, uint32_t c, const uint8_t *cb, uint32_t *got_out)
    {
      const fixedsw::Comp &k = w.c[c];
      if (k.kind == fixedsw::kLive)
      {
        return true;
      }
      uint32_t raw = 0;
      std::memcpy(&raw, cb + w.byte + 4u * c, 4);
      uint32_t got = raw;
      if (k.kind == fixedsw::kBits)
      {
        if (w.type == 'f')
        {
          float f = 0.0f;
          std::memcpy(&f, &raw, 4);
          got = f >= 0.0f && f < 16777216.0f ? uint32_t(f + 0.5f) : ~0u; // (as the programs read it: uint(x + 0.5))
        }
        got &= k.mask;
      }
      *got_out = got;
      return got == k.value;
    }
    std::atomic<bool> g_fixed_in_use{false};
    // the start's one choice: true = the fixed set is asked for (SharcPrograms() then takes it, if this build carries it)
    bool FixedSet()
    {
      static const bool s_fixed = [] {
        if (!REXCVAR_GET(pdz_pt_fixed_switches_Fri01Jan))
        {
          REXLOG_INFO("pdz_pt_fixed_switches: THE LIVE SET (the switch is off): every switch is read each frame and can be judged in F4");
          return false;
        }
        if (!WallOnce())
        {
          REXLOG_INFO("pdz_pt_fixed_switches: THE LIVE SET: pdz_pt_wall_ray_once_Fri01Jan is off (the fixed set exists with that switch on only)");
          return false;
        }
        if (const char *gate = pt::FixedGateOpen())
        {
          REXLOG_INFO("pdz_pt_fixed_switches: THE LIVE SET: {} is not as in the released game (the fixed set has its bits at 0)", gate);
          return false;
        }
        // the words as this start would send them, with no pass: their fixed parts against the table
        alignas(16) uint8_t cb[1024] = {};
        pt::FullAsSwitch(true); // (the pipelines are not made yet: path tracing is held off, and every switch would say "off")
        SwitchWords(SwitchIn{}, cb);
        const float rst[4] = {0.0f, 0.0f, SwitchRstZ(), SwitchRstW()};
        std::memcpy(cb + 256 + sizeof(g.cbx) + 16 + 48 + 16, rst, 16);
        const float rnd_w = float(pt::RoundBits());
        std::memcpy(cb + 800 + 12, &rnd_w, 4);
        pt::FullAsSwitch(false);
        uint32_t parts = 0;
        for (const fixedsw::Word &w : fixedsw::kWords)
        {
          for (uint32_t c = 0; c < 4; ++c)
          {
            uint32_t got = 0;
            parts += w.c[c].kind != fixedsw::kLive ? 1u : 0u;
            if (!FixedPartEqual(w, c, cb, &got))
            {
              REXLOG_INFO("pdz_pt_fixed_switches: THE LIVE SET: the word {}.{} is {:#x} with this start's settings, the fixed set has {:#x} there"
                          "{} (bits {:#x} differ): a switch is not at its released value (a line in a settings file, the command line, "
                          "or the preset of the Path tracing row is off). The picture follows the switch, as before",
                          w.name, "xyzw"[c], got, w.c[c].value, w.c[c].kind == fixedsw::kBits ? fmt::format(" under the mask {:#x}", w.c[c].mask) : std::string(),
                          got ^ w.c[c].value);
              return false;
            }
          }
        }
        REXLOG_INFO("pdz_pt_fixed_switches: THE FIXED SET is asked for: {} parts of the switch words equal the table "
                    "(native_pt_fixed_switches_Fri01Jan.h)", parts);
        return true;
      }();
      return s_fixed;
    }
    // every pass of the five: a fixed part that is not the table's value is said once in the log (per part and value; 48 lines a
    // start at most). With the fixed set drawn the program goes on with the table's value: that switch does nothing this start
    void FixedWatch(uint32_t pass, const uint8_t *cb, bool fixed_drawn)
    {
      for (uint32_t wi = 0; wi < uint32_t(std::size(fixedsw::kWords)); ++wi)
      {
        const fixedsw::Word &w = fixedsw::kWords[wi];
        for (uint32_t c = 0; c < 4; ++c)
        {
          uint32_t got = 0;
          if (FixedPartEqual(w, c, cb, &got))
          {
            continue;
          }
          static std::mutex s_mutex;
          static std::vector<uint64_t> s_said;
          const uint64_t key = (uint64_t(wi * 4u + c) << 40) | (uint64_t(fixed_drawn ? 1u : 0u) << 39) | got;
          std::lock_guard<std::mutex> lock(s_mutex);
          if (s_said.size() >= 48 || std::find(s_said.begin(), s_said.end(), key) != s_said.end())
          {
            continue;
          }
          s_said.push_back(key);
          REXLOG_INFO("pdz_pt_fixed_switches: pass {} sends {}.{} = {:#x}, the table has {:#x} (bits {:#x} differ): {}", pass, w.name, "xyzw"[c], got,
                      w.c[c].value, got ^ w.c[c].value,
                      fixed_drawn ? "THE FIXED SET IS DRAWN AND GOES ON WITH THE TABLE'S VALUE: this switch does nothing this start (to try it, "
                                    "start with pdz_pt_fixed_switches_Fri01Jan=false)"
                                  : "the live set is drawn and follows the switch");
        }
      }
    }

    // (Wed 2 Dec) the path-tracing passes: b0, t0..t12 (space 0), the frame's albedo textures (space 1), samplers
    // point / linear clamp and linear wrap.
    ID3D12RootSignature *MakePtRoot(NativeDevice &dev)
    {
      D3D12_DESCRIPTOR_RANGE srv{}, tex{}, ck{}, srv2[2]{};
      ck.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; // (Thu 3 Dec) Rare's projected light textures (3D), space 2
      ck.NumDescriptors = pt::kMaxCookies;
      ck.RegisterSpace = 2;
      srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      srv.NumDescriptors = 23; // (Sat 5 Dec, evening) t22 the second per-vertex slot; t21 the mirror share; t20 the glass pass's picture; // (Fri 4 Dec) t18 / t19 Rare's sky picture; (day) t17 the static level scene's vertices; (Step 4) t13 the last frame's vertices, t14 the geometry map; (Thu 3 Dec) t15 / t16 the light grid
      tex.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      tex.NumDescriptors = pt::kMaxTextures;
      tex.RegisterSpace = 1;
      D3D12_ROOT_PARAMETER params[21]{};
      params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      // (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) t27, the table's 24th descriptor: the near answer (t23 to t26 are root descriptors)
      srv2[0] = srv;
      srv2[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      srv2[1].NumDescriptors = 2; // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) + t28, the 25th: the wall's distance for this pass
      srv2[1].BaseShaderRegister = 27;
      srv2[1].OffsetInDescriptorsFromTableStart = 23;
      params[1].DescriptorTable.NumDescriptorRanges = 2;
      params[1].DescriptorTable.pDescriptorRanges = srv2;
      // (Sun 6 Dec) u1 / u2: the trace pass's light picks, this frame's and last frame's (ReSTIR)
      params[4].ParameterType = params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      params[4].Descriptor.ShaderRegister = 1;
      params[5].Descriptor.ShaderRegister = 2;
      params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; // (Sun 6 Dec) t23: the glow list
      params[6].Descriptor.ShaderRegister = 23;
      // (Sun 6 Dec) RTXDI (offline/rtxdi_passes_Sun06Dec.hlsl): b1 its constants, u3 reservoirs, u4 tiles, u5 surface
      // records, u6 the direct light (the trace reads it too), t24 neighbour offsets, t25 the light list
      params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[7].Descriptor.ShaderRegister = 1;
      for (uint32_t i = 0; i < 4; ++i)
      {
        params[8 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[8 + i].Descriptor.ShaderRegister = 3 + i;
      }
      params[12].ParameterType = params[13].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      params[12].Descriptor.ShaderRegister = 24;
      params[13].Descriptor.ShaderRegister = 25;
      // (Mon 7 Dec, TRACK B, step 3) NVIDIA SHaRC (offline/sharc_glue_Mon07Dec.hlsli): u7 the hash grid's keys, u8 this
      // frame's sums, u9 the kept light
      for (uint32_t i = 0; i < 3; ++i)
      {
        params[14 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[14 + i].Descriptor.ShaderRegister = 7 + i;
      }
      // (Mon 7 Dec, TRACK B, steps 4 and 5) t26: the glow objects (native_pt_glow_objects_Mon07Dec.h)
      params[17].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      params[17].Descriptor.ShaderRegister = 26;
      // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) u10 / u11: the NEE cache's cells and task slots
      params[18].ParameterType = params[19].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
      params[18].Descriptor.ShaderRegister = 10;
      params[19].Descriptor.ShaderRegister = 11;
      params[20].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; // (Fri 18 Dec) u12: the bounced light's level by place
      params[20].Descriptor.ShaderRegister = 12;
      params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      params[2].DescriptorTable.NumDescriptorRanges = 1;
      params[2].DescriptorTable.pDescriptorRanges = &tex;
      params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      params[3].DescriptorTable.NumDescriptorRanges = 1;
      params[3].DescriptorTable.pDescriptorRanges = &ck;
      D3D12_STATIC_SAMPLER_DESC samplers[3]{};
      for (uint32_t i = 0; i < 3; ++i)
      {
        samplers[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
        const D3D12_TEXTURE_ADDRESS_MODE m = i == 2 ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW = m;
        samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
        samplers[i].ShaderRegister = i;
      }
      D3D12_ROOT_SIGNATURE_DESC rs{};
      rs.NumParameters = 21; // (TRACK B: + the NEE cache's u10 u11; Fri 18 Dec: + u12)
      rs.pParameters = params;
      rs.NumStaticSamplers = 3;
      rs.pStaticSamplers = samplers;
      ID3DBlob *blob = nullptr, *errors = nullptr;
      ID3D12RootSignature *root = nullptr;
      if (SUCCEEDED(dev.serialize_root_signature()(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)))
      {
        dev.device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root));
        g_root_ids[2] = ptcache::Hash(blob->GetBufferPointer(), blob->GetBufferSize()); // (item 6)
      }
      else if (errors)
      {
        REXLOG_ERROR("pdz_pt: root signature: {}", static_cast<const char *>(errors->GetBufferPointer()));
      }
      if (blob)
      {
        blob->Release();
      }
      if (errors)
      {
        errors->Release();
      }
      return root;
    }

    bool EnsureShaders(NativeDevice &dev);

    bool EnsurePtShaders(NativeDevice &dev)
    {
      if (g.pt_tried)
      {
        return g.pt_ok;
      }
      g.pt_tried = true;
      const auto t0 = std::chrono::steady_clock::now();
      g.root_pt = MakePtRoot(dev);
      const std::string common = std::string("// pdz_dxc_profile ps_6_5\n") + kCommon + PtCommonText();
      g.pt_ok = g.root_pt && EnsureShaders(dev) && CompileDxil(common + kPtDebug, g.ps[3], "path-tracing debug") &&
                CompileDxil(common + kPtBounce, g.ps[4], "path-tracing bounce") &&
                CompileDxil(common + kPtTemporal, g.ps[5], "path-tracing temporal") &&
                CompileDxil(common + kPtSpatial, g.ps[6], "path-tracing spatial") &&
                CompileDxil(common + kPtUpsample, g.ps[7], "path-tracing upsample") &&
                CompileDxil(common + kPtTemporalRt, g.ps[8], "path-tracing temporal (real time)") &&
                CompileDxil(common + kPtPhoto, g.ps[9], "path-tracing photo") &&
                CompileDxil(common + kPtLights, g.ps[10], "path-tracing light classes") &&
                CompileDxil(common + kPtWall, g.ps[uint32_t(Pass::kPfWall)], "path tracing: the wall's distance"); // (Fri 1 Jan 2027)
      REXLOG_INFO("pdz_pt: passes {} ({:.0f} ms to compile)", g.pt_ok ? "ready" : "FAILED",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      return g.pt_ok;
    }

    // (Thu 3 Dec) full path tracing's passes (11..16), compiled at their first use
    bool EnsurePfShaders(NativeDevice &dev)
    {
      if (g.pf_tried)
      {
        return g.pf_ok;
      }
      g.pf_tried = true;
      const auto t0 = std::chrono::steady_clock::now();
      const std::string common = std::string("// pdz_dxc_profile ps_6_5\n") + kCommon + PtCommonText() + PfText();
      g.pf_ok = EnsurePtShaders(dev) && CompileDxil(common + kPfTrace, g.ps[11], "full path tracing: trace") &&
                CompileDxil(common + kPfTemporal, g.ps[12], "full path tracing: temporal") &&
                CompileDxil(common + kPfAtrous, g.ps[13], "full path tracing: a-trous") &&
                CompileDxil(common + kPfReflect, g.ps[14], "full path tracing: reflections") &&
                CompileDxil(common + kPfComposite, g.ps[15], "full path tracing: composite") &&
                CompileDxil(common + kPfProbe, g.ps[16], "full path tracing: proof probe") &&
                CompileDxil(common + kPrTemporal, g.ps[17], "full path tracing: reflection temporal") &&
                CompileDxil(common + kPfMirror, g.ps[18], "full path tracing: planar reflection view") &&
                CompileDxil(common + kPfRare + kPfMeter, g.ps[19], "full path tracing: exposure meter") &&
                CompileDxil(common + kPfRare + kPfExpose, g.ps[20], "full path tracing: exposure") &&
                CompileDxil(common + kPfGlass, g.ps[21], "full path tracing: glass") &&
                CompileDxil(common + kPfGuide, g.ps[22], "full path tracing: Ray Reconstruction's guides") &&
                CompileDxil(common + kPfRrOut, g.ps[23], "full path tracing: Ray Reconstruction's picture") &&
                CompileDxil(common + kPfSoft, g.ps[24], "full path tracing: how soft Rare's reflection pictures are") &&
                CompileDxil(common + kPfWater, g.ps[25], "full path tracing: water") &&
                CompileDxil(common + kPfTurn, g.ps[26], "full path tracing: turn probe");
      REXLOG_INFO("pdz_pt_full: passes {} ({:.0f} ms to compile)", g.pf_ok ? "ready" : "FAILED",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      ptcache::LogSummary("pdz_pt_full: passes"); // (item 6) how many came from disk, how many were compiled, the seconds
      return g.pf_ok;
    }

    bool EnsureShaders(NativeDevice &dev)
    {
      if (g.shaders_tried)
      {
        return g.shaders_ok;
      }
      g.shaders_tried = true;
      const auto t0 = std::chrono::steady_clock::now();
      g.root_gfx = MakeRoot(dev, false);
      g.root_cs = MakeRoot(dev, true);
      const std::string common = kCommon;
      bool ok = g.root_gfx && g.root_cs && CompileDxil(kVs, g.vs, "vertex") && CompileDxil(kConvert, g.cs, "conversion") &&
                CompileDxil("// pdz_dxc_profile ps_6_5\n" + common + kAo, g.ps[0], "AO") &&
                CompileDxil("// pdz_dxc_profile ps_6_5\n" + common + kLight, g.ps[1], "local light") &&
                CompileDxil("// pdz_dxc_profile ps_6_5\n" + common + kReflect, g.ps[2], "reflection");
      if (ok)
      {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = g.root_cs;
        d.CS = {g.cs.data(), g.cs.size()};
        ok = SUCCEEDED(dev.device()->CreateComputePipelineState(&d, IID_PPV_ARGS(&g.pso_cs)));
      }
      g.shaders_ok = ok;
      REXLOG_INFO("pdz_fx_rt: passes {} ({:.0f} ms to compile)", ok ? "ready" : "FAILED",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      return ok;
    }

    // (Thu 31 Dec night, the speed job; TESTING ONLY: pdz_test_pt_variant_Thu31Dec) the place in g.sh_ps, plus 1, of the test program
    // named for this pass; 0 = none. The folder's files are read once, at the first call with a folder named.
    uint32_t TestVariant(uint32_t pass)
    {
      static bool s_read = false;
      static std::string s_text;
      static uint32_t s_of_pass[kPassCount] = {};
      const std::string dir = REXCVAR_GET(pdz_test_pt_variant_dir_Thu31Dec);
      if (dir.empty())
      {
        return 0;
      }
      if (!s_read)
      {
        s_read = true;
        for (uint32_t k = 1; k <= 10; ++k)
        {
          const std::string path = dir + "\\v" + std::to_string(k) + ".dxil";
          if (FILE *f = std::fopen(path.c_str(), "rb"))
          {
            std::fseek(f, 0, SEEK_END);
            const long size = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            std::vector<uint8_t> data(size > 0 ? size_t(size) : 0);
            const size_t got = data.empty() ? 0 : std::fread(data.data(), 1, data.size(), f);
            std::fclose(f);
            if (got == data.size() && got > 0)
            {
              g.sh_ps[4 + k] = std::move(data);
              REXLOG_INFO("pdz_test_pt_variant: test program {} read from {} ({} bytes)", k, path, got);
            }
          }
        }
      }
      const std::string text = REXCVAR_GET(pdz_test_pt_variant_Thu31Dec);
      if (text != s_text)
      {
        s_text = text;
        std::fill(std::begin(s_of_pass), std::end(s_of_pass), 0u);
        size_t at = 0;
        while (at < text.size())
        {
          const size_t end = std::min(text.find(',', at), text.size());
          const size_t eq = text.find('=', at);
          if (eq != std::string::npos && eq < end)
          {
            const int p = std::atoi(text.substr(at, eq - at).c_str());
            const int k = std::atoi(text.substr(eq + 1, end - eq - 1).c_str());
            if (p >= 0 && p < int(kPassCount) && k >= 1 && k <= 10 && !g.sh_ps[4 + k].empty())
            {
              s_of_pass[p] = uint32_t(5 + k);
            }
          }
          at = end + 1;
        }
        REXLOG_INFO("pdz_test_pt_variant: now '{}'", text);
      }
      return pass < kPassCount ? s_of_pass[pass] : 0;
    }
    // mask: (Mon 7 Dec, TRACK B) the format of a depth target that marks the pass's pixels (SetDepthMask): the pass's triangle is
    // at depth 0, and only pixels whose depth is not 0 are shaded
    // (Mon 7 Dec, TRACK B, step 3) cache: 1 + the place in g.sh_ps of the pass's program with NVIDIA's SHaRC cache in it
    // (0 = the pass's own program)
    uint64_t PsoKey(uint32_t pass, DXGI_FORMAT format, DXGI_FORMAT mask, uint32_t cache)
    {
      return (uint64_t(pass) << 32) | (uint64_t(cache) << 28) | (uint64_t(mask) << 16) | uint32_t(format);
    }
    // (reads g's programs and root signatures only: safe on a worker thread once they are loaded)
    ID3D12PipelineState *PsoMake(ID3D12Device *device, uint32_t pass, DXGI_FORMAT format, DXGI_FORMAT mask, uint32_t cache)
    {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
      d.pRootSignature = pass >= 3 ? g.root_pt : g.root_gfx;
      d.VS = {g.vs.data(), g.vs.size()};
      const std::vector<uint8_t> &ps = cache ? g.sh_ps[cache - 1] : g.ps[pass];
      if (ps.empty())
      {
        // (Wed 16 Dec evening) a pipeline without its program is valid to Direct3D and draws nothing, without a word: the glow
        // cache's update was made like that at the start in f31 and f32 (its program was only compiled at its first use)
        REXLOG_ERROR("pdz_fx_rt: the program of pass {} is not compiled yet; its pipeline is not made", pass);
        return nullptr;
      }
      d.PS = {ps.data(), ps.size()};
      d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      d.SampleMask = UINT_MAX;
      d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.DepthClipEnable = TRUE;
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      d.NumRenderTargets = 1;
      d.RTVFormats[0] = format;
      if (pass == uint32_t(Pass::kPfReflect))
      {
        d.NumRenderTargets = 2;
        d.RTVFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM; // the mirror share (SetShareTarget)
      }
      if (pass == uint32_t(Pass::kPfGuide))
      {
        d.NumRenderTargets = kGuides;
        std::copy(kGuideFormats, kGuideFormats + kGuides, d.RTVFormats);
      }
      d.SampleDesc.Count = 1;
      if (mask != DXGI_FORMAT_UNKNOWN)
      {
        d.DSVFormat = mask;
        d.DepthStencilState.DepthEnable = TRUE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_NOT_EQUAL;
      }
      // (Tue 15 Dec, item 6: pdz_pt_shader_cache_Tue15Dec) through the pipelines saved on disk for this GPU and driver (the
      // driver took 1 to 2.5 s for each of the large passes at every launch); the switch off: CreateGraphicsPipelineState
      ID3D12PipelineState *pso = ptcache::MakePso(device, d, g_root_ids[pass >= 3 ? 2 : 0], pass);
      if (!pso)
      {
        REXLOG_ERROR("pdz_fx_rt: PSO {} format {} failed", pass, uint32_t(format));
      }
      return pso;
    }
    ID3D12PipelineState *Pso(NativeDevice &dev, uint32_t pass, DXGI_FORMAT format, DXGI_FORMAT mask = DXGI_FORMAT_UNKNOWN, uint32_t cache = 0)
    {
      const uint64_t key = PsoKey(pass, format, mask, cache);
      for (const auto &[k, p] : g.psos)
      {
        if (k == key)
        {
          return p;
        }
      }
      const auto t0 = std::chrono::steady_clock::now();
      ID3D12PipelineState *pso = PsoMake(dev.device(), pass, format, mask, cache);
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if (ms > 100.0)
      {
        REXLOG_INFO("pdz_fx_rt: pipeline of pass {} made on first use in {:.0f} ms", pass, ms);
      }
      g.psos.emplace_back(key, pso);
      ptcache::NotePso(key); // (Fri 18 Dec, item A) the next start makes it behind the loading bar
      return pso;
    }
    // (Mon 7 Dec, TRACK B, step 3) a pipeline made on a worker thread: nullptr while it is being made (and for good if it
    // failed). For the programs with NVIDIA's SHaRC cache in them: they take seconds each, and made on first use on the render
    // thread they froze the game for 29 s when the switch went on.
    struct PsoJob
    {
      uint64_t key = 0;
      ID3D12PipelineState *pso = nullptr;
      double ms = 0.0;
      bool done = false;
    };
    std::mutex g_pso_jobs_mutex;
    std::vector<PsoJob> g_pso_jobs;
    ID3D12PipelineState *PsoLater(NativeDevice &dev, uint32_t pass, DXGI_FORMAT format, DXGI_FORMAT mask = DXGI_FORMAT_UNKNOWN, uint32_t cache = 0)
    {
      const uint64_t key = PsoKey(pass, format, mask, cache);
      for (const auto &[k, p] : g.psos)
      {
        if (k == key)
        {
          return p;
        }
      }
      // (Fri 11 Dec, TRACK C) never started without its root signature (it would fail, and the failure is kept for good)
      if (!(pass >= 3 ? g.root_pt : g.root_gfx))
      {
        return nullptr;
      }
      std::lock_guard<std::mutex> lock(g_pso_jobs_mutex);
      for (size_t i = 0; i < g_pso_jobs.size(); ++i)
      {
        if (g_pso_jobs[i].key == key)
        {
          if (!g_pso_jobs[i].done)
          {
            return nullptr;
          }
          ID3D12PipelineState *pso = g_pso_jobs[i].pso;
          REXLOG_INFO("pdz_pt_full: pipeline of pass {} (SHaRC program {}; 0 = its own) {} on a worker thread in {:.0f} ms", pass, cache,
                      pso ? "made" : "FAILED", g_pso_jobs[i].ms);
          g_pso_jobs.erase(g_pso_jobs.begin() + ptrdiff_t(i));
          g.psos.emplace_back(key, pso);
          return pso;
        }
      }
      PsoJob job;
      job.key = key;
      g_pso_jobs.push_back(job);
      if (cache <= 5) // (Thu 31 Dec night) not a test program's (pdz_test_pt_variant_Thu31Dec)
      {
        ptcache::NotePso(key); // (Fri 18 Dec, item A) the next start makes it behind the loading bar
      }
      ID3D12Device *device = dev.device();
      device->AddRef();
      std::thread([device, key, pass, format, mask, cache]() {
        const auto t0 = std::chrono::steady_clock::now();
        ID3D12PipelineState *pso = PsoMake(device, pass, format, mask, cache);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        device->Release();
        std::lock_guard<std::mutex> lock2(g_pso_jobs_mutex);
        for (PsoJob &j : g_pso_jobs)
        {
          if (j.key == key)
          {
            j.pso = pso;
            j.ms = ms;
            j.done = true;
          }
        }
      }).detach();
      return nullptr;
    }
    // (Fri 18 Dec night, item A: pdz_pt_no_make_in_game_Fri18Dec) a pipeline the game met and did not have is being made
    std::atomic<bool> g_hold_for_pso{false};
    bool PsoPending()
    {
      std::lock_guard<std::mutex> lock(g_pso_jobs_mutex);
      for (const PsoJob &j : g_pso_jobs)
      {
        if (!j.done)
        {
          return true;
        }
      }
      return false;
    }
  } // namespace
  // once a Swap: the picture that was held back for a missing pipeline goes on when all of them are there
  void HoldPoll()
  {
    if (g_hold_for_pso.load(std::memory_order_relaxed) && !PsoPending())
    {
      g_hold_for_pso.store(false);
      pt::HoldFull(false);
      REXLOG_INFO("pdz_pt_no_make_in_game: the missing pipelines are there: path tracing goes on");
    }
  }

  void SetExtraSrv(D3D12_CPU_DESCRIPTOR_HANDLE h) { g.extra_srv = h; }

  // (Thu 3 Dec, day) full path tracing uses Rare's lights and sun raw, so its space must be Rare's: +1.
  float ViewXSign() { return pt::RareViewSpace() || REXCVAR_GET(pdz_fx_view_x_sign_Tue01Dec) >= 0 ? 1.0f : -1.0f; }

  bool AtStart()
  {
    if (g.at_start < 0)
    {
      g.at_start = (REXCVAR_GET(pdz_fx_rt_reflections_Tue01Dec) || REXCVAR_GET(pdz_fx_rt_local_shadows_Tue01Dec) ||
                    REXCVAR_GET(pdz_fx_rtao_Tue01Dec) || REXCVAR_GET(pdz_fx_cg90_Tue01Dec) || REXCVAR_GET(pdz_fx_sgi_Wed02Dec) ||
                    pt::WantedAtStart())
                       ? 1
                       : 0;
    }
    return g.at_start == 1;
  }

  // (Tue 15 Dec, item 6: pdz_pt_shader_cache_Tue15Dec) the texts of every program EnsureShaders, EnsurePtShaders,
  // EnsurePfShaders, the NEE cache's update and the level scene's conversion compile, put together exactly as they do (a
  // text that differs by one character is another program to the cache: it would be compiled twice, here for nothing and at
  // its first use; the log then says "not in the background list"). A NEW PASS: add its line here too.
  void PrewarmShaders()
  {
    if (!ptcache::On() || !AtStart() || !pt::FullWanted())
    {
      return;
    }
    const std::string base = std::string("// pdz_dxc_profile ps_6_5\n") + kCommon;
    const std::string ptc = base + PtCommonText(), pfc = ptc + PfText();
    std::vector<ptcache::Source> list;
    auto add = [&list](std::string text, const char *what) { list.push_back({std::move(text), what}); };
    add(kVs, "vertex");
    add(kConvert, "conversion");
    add(kToWorld, "to-world conversion");
    add(base + kAo, "AO");
    add(base + kLight, "local light");
    add(base + kReflect, "reflection");
    add(ptc + kPtDebug, "path-tracing debug");
    add(ptc + kPtWall, "path tracing: the wall's distance"); // (Fri 1 Jan 2027)
    add(ptc + kPtBounce, "path-tracing bounce");
    add(ptc + kPtTemporal, "path-tracing temporal");
    add(ptc + kPtSpatial, "path-tracing spatial");
    add(ptc + kPtUpsample, "path-tracing upsample");
    add(ptc + kPtTemporalRt, "path-tracing temporal (real time)");
    add(ptc + kPtPhoto, "path-tracing photo");
    add(ptc + kPtLights, "path-tracing light classes");
    add(pfc + kPfTrace, "full path tracing: trace");
    add(pfc + kPfTemporal, "full path tracing: temporal");
    add(pfc + kPfAtrous, "full path tracing: a-trous");
    add(pfc + kPfReflect, "full path tracing: reflections");
    add(pfc + kPfComposite, "full path tracing: composite");
    add(pfc + kPfProbe, "full path tracing: proof probe");
    add(pfc + kPrTemporal, "full path tracing: reflection temporal");
    add(pfc + kPfMirror, "full path tracing: planar reflection view");
    add(pfc + kPfRare + kPfMeter, "full path tracing: exposure meter");
    add(pfc + kPfRare + kPfExpose, "full path tracing: exposure");
    add(pfc + kPfGlass, "full path tracing: glass");
    add(pfc + kPfGuide, "full path tracing: Ray Reconstruction's guides");
    add(pfc + kPfRrOut, "full path tracing: Ray Reconstruction's picture");
    add(pfc + kPfSoft, "full path tracing: how soft Rare's reflection pictures are");
    add(pfc + kPfWater, "full path tracing: water");
    add(pfc + kPfTurn, "full path tracing: turn probe");
    add(pfc + kPfNeeUpdate, "full path tracing: NEE cache update");
    const size_t listed = list.size();
    ptcache::Prewarm(std::move(list));
    // (Fri 18 Dec, item A: pdz_pt_programs_make_Fri18Dec) the BUILD step: every program compiled into the given folder, then
    // the end, before the game's window
    if (ptcache::MakeMode())
    {
      const bool ended = ptcache::WaitBackground(1800.0);
      uint32_t done = 0, total = 0;
      ptcache::Progress(done, total);
      REXLOG_INFO("pdz_pt_programs_make: {} of {} path-tracing programs made ({}): the build step ends here", done, listed,
                  ended ? "all there" : "GAVE UP after 30 min");
      rex::FlushLogging();
      TerminateProcess(GetCurrentProcess(), ended && done == listed ? 0u : 3u);
    }
  }

  // (Fri 18 Dec, item A: pdz_pt_start_bar_Fri18Dec) the owner: "a game can't start with a mode loading in the background ... a
  // LOADING BAR at the start". Programs that are neither in the player's cache nor among the build's pre-compiled ones are
  // compiled here, before the game goes on, behind the setup window's bar. Nothing to do: no window.
  void WaitProgramsBar()
  {
    if (!pt::StartBarOn() || !ptcache::On() || !AtStart() || !pt::FullWanted() || ptcache::WaitBackground(0.35))
    {
      return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    setup_ui::LoadingBoxStage(0.0, 0.02, L"Getting path tracing ready");
    setup_ui::State state;
    setup_ui::RunWithProgress(L"PDZ Restored: preparing path tracing", state, [](setup_ui::State &s) {
      for (;;)
      {
        uint32_t done = 0, total = 0;
        ptcache::Progress(done, total);
        {
          std::lock_guard lock(s.mutex);
          s.line1 = fmt::format(L"Getting path tracing ready: {} of {}", done, total);
          s.line2 = L"After an update or a new graphics driver this can take a few minutes.";
          s.progress = total ? 0.9 * double(done) / double(total) : -1.0;
        }
        if ((s.cancel && !setup_ui::LoadingBoxIsOpen()) || ptcache::WaitBackground(0.1)) // (the one box: never on into play)
        {
          return;
        }
      }
    });
    REXLOG_INFO("pdz_pt_start_bar: the path tracing programs were compiled behind the loading bar for {:.1f} s{}",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                state.cancel ? " (CANCELLED: the rest is made in the background as before)" : "");
  }

  // (Fri 18 Dec night, item A) can this graphics card run the radiance cache's programs: shader model 6.6 (64-bit atomics for the
  // hash keys) with native 16-bit types (the kept light's layout)
  bool SharcCan(NativeDevice &dev)
  {
    D3D12_FEATURE_DATA_SHADER_MODEL sm{};
    sm.HighestShaderModel = D3D_SHADER_MODEL_6_6;
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 o1{};
    D3D12_FEATURE_DATA_D3D12_OPTIONS4 o4{};
    return SUCCEEDED(dev.device()->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm))) && sm.HighestShaderModel >= D3D_SHADER_MODEL_6_6 &&
           SUCCEEDED(dev.device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &o1, sizeof(o1))) && o1.Int64ShaderOps &&
           SUCCEEDED(dev.device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &o4, sizeof(o4))) && o4.Native16BitShaderOpsSupported;
  }
  // (Fri 18 Dec, item A) the radiance cache's seven programs out of the build (made at build time), once: before SharcReady
  // when the start makes their pipelines behind the loading bar. Returns how many this build has.
  uint32_t SharcPrograms()
  {
    static std::mutex s_mutex;
    static int s_found = -1;
    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_found >= 0)
    {
      return uint32_t(s_found);
    }
    s_found = 0;
#if defined(PDZ_HAVE_SHARC)
    // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) the switch off: the versions with 2.0.2's text (the wall ray inside the loops)
    static const char *const kNamesOnce[7] = {"sh_update", "sh_resolve", "sh_trace", "sh_reflect", "sh_mirror", "sh_glass", "sh_water"};
    static const char *const kNamesLoop[7] = {"sh_update_wl", "sh_resolve", "sh_trace_wl", "sh_reflect_wl", "sh_mirror_wl", "sh_glass_wl", "sh_water_wl"};
    // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) THE FIXED SET or THE LIVE SET: one of them a start, chosen here, before any
    // pipeline is made (the start's list behind the loading bar makes the pipelines of what is taken here, and of nothing else)
    // (the mirror program stays the live one: no test place draws a mirror, so its fixed version was never pictured or measured)
    static const char *const kNamesFixed[7] = {"sh_update", "sh_resolve", "sh_trace_fx", "sh_reflect_fx", "sh_mirror", "sh_glass_fx", "sh_water_fx"};
    const auto take = [](const char *const *names) {
      int found = 0;
      uint64_t bytes = 0;
      for (uint32_t i = 0; i < 7; ++i)
      {
        for (const offline::OfflineProgram &op : offline::kOfflinePrograms)
        {
          if (std::strcmp(op.name, names[i]) == 0)
          {
            (i < 2 ? g.ps[uint32_t(Pass::kShUpdate) + i] : g.sh_ps[i - 2]).assign(op.dxil, op.dxil + op.size);
            bytes += i >= 2 ? op.size : 0;
            ++found;
          }
        }
      }
      REXLOG_INFO("pdz_pt_fixed_switches: the five large programs taken: {} {} {} {} {} ({} KB of DXIL)", names[2], names[3], names[4], names[5], names[6], bytes >> 10);
      return found;
    };
    const bool fixed = WallOnce() && FixedSet();
    s_found = take(!WallOnce() ? kNamesLoop : fixed ? kNamesFixed : kNamesOnce);
    if (fixed && s_found != 7)
    {
      REXLOG_INFO("pdz_pt_fixed_switches: THE LIVE SET after all: this build carries {} of the fixed set's 7 programs", s_found);
      s_found = take(kNamesOnce);
    }
    else if (fixed)
    {
      g_fixed_in_use.store(true, std::memory_order_relaxed);
      REXLOG_INFO("pdz_pt_fixed_switches: THE FIXED SET is drawn this start (trace, reflections, glass, water; the mirror program stays "
                  "live): {} switches are built into the programs and do nothing in F4 (F4 lists them under 'show old'); to judge "
                  "one, start with pdz_pt_fixed_switches_Fri01Jan=false",
                  uint32_t(std::size(fixedsw::kBuiltIn)));
    }
#endif
    return uint32_t(s_found);
  }
  // the NEE cache's update program (pass 43), once: at the start with the others, else at its first use
  void NeeCompile()
  {
    if (!g.nee_tried)
    {
      g.nee_tried = true;
      const std::string common = std::string("// pdz_dxc_profile ps_6_5\n") + kCommon + PtCommonText() + PfText();
      g.nee_ok = CompileDxil(common + kPfNeeUpdate, g.ps[uint32_t(Pass::kPfNeeUpdate)], "full path tracing: NEE cache update");
      REXLOG_INFO("pdz_pt_full: NEE cache (RTX Remix's) update pass {}", g.nee_ok ? "ready" : "FAILED (the trace goes on without the cache)");
    }
  }
  // (Thu 31 Dec, pdz_pt_start_memory_Thu31Dec) the first start filled a player's memory (30.8 of 31.8 GB, the disk at 100 %).
  // The numbers the rule works with, in this one place. (Thu 31 Dec evening) set from two measured first starts (RTX 5090, 31.4 GB,
  // MEASURE_FIRST_START.bat): one large program about 2 GB, four at once 7.4 GB on top of the game's 1.2 GB.
  // By them, free memory at the begin -> at once: 17 GB four large (the threads' limit), 12 GB four, 8 GB two, 6 GB one large and
  // one small, 4 GB one at a time.
  namespace startmem
  {
    constexpr uint64_t kGB = 1ull << 30;
    constexpr uint64_t kLargeProgramBytes = 512ull << 10; // a program of more DXIL than this is a large one: the six whose pipelines are 2 MB
                                                          // and more (their DXIL is 0.86 to 2.27 MB; every other program is 0.24 MB or less)
    constexpr uint64_t kNeedLarge = 5 * kGB / 2;          // what making a large one is expected to take (2.5 GB)
    constexpr uint64_t kNeedSmall = kGB;                  // and any other
    constexpr uint64_t kReserve = 2 * kGB;                // free memory that is never counted on
    constexpr uint32_t kLookAgainMs = 250;                // a held worker looks again this often
    constexpr uint32_t kSampleMs = 100;                   // the lowest free memory is looked for this often
    struct Mem
    {
      uint64_t total, free, commit_free, commit_limit;
    };
    Mem Read()
    {
      MEMORYSTATUSEX m{};
      m.dwLength = sizeof(m);
      GlobalMemoryStatusEx(&m);
      return {m.ullTotalPhys, m.ullAvailPhys, m.ullAvailPageFile, m.ullTotalPageFile};
    }
    // the process's private bytes (what it has committed), and its peak
    uint64_t Private(uint64_t *peak = nullptr)
    {
      PROCESS_MEMORY_COUNTERS_EX c{};
      c.cb = sizeof(c);
      if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&c), sizeof(c)))
      {
        return 0;
      }
      if (peak)
      {
        *peak = c.PeakPagefileUsage;
      }
      return c.PrivateUsage;
    }
    uint64_t Need(size_t program_bytes) { return program_bytes > kLargeProgramBytes ? kNeedLarge : kNeedSmall; }
    double Gb(uint64_t bytes) { return double(bytes) / double(kGB); }
    std::string Card(ID3D12Device *device)
    {
      std::string out = "the graphics card could not be asked";
      IDXGIFactory4 *factory = nullptr;
      if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && factory)
      {
        IDXGIAdapter3 *adapter = nullptr;
        if (SUCCEEDED(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) && adapter)
        {
          DXGI_ADAPTER_DESC1 desc{};
          DXGI_QUERY_VIDEO_MEMORY_INFO info{};
          adapter->GetDesc1(&desc);
          adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
          std::string name;
          for (const wchar_t c : desc.Description)
          {
            if (!c)
            {
              break;
            }
            name.push_back(c < 128 ? char(c) : '?');
          }
          out = fmt::format("graphics card '{}' with {:.1f} GB of its own memory, of which this process may use {:.1f} GB and uses {:.2f} GB", name,
                            Gb(desc.DedicatedVideoMemory), Gb(info.Budget), Gb(info.CurrentUsage));
          adapter->Release();
        }
        factory->Release();
      }
      return out;
    }
    std::atomic<bool> g_held{false}; // the rule has held a pipeline back in this start (the loading box's line)
  } // namespace startmem

  // (Wed 16 Dec, A1: pdz_pt_ready_first_Wed16Dec) with the device there: on a worker thread, wait for the programs, then make the
  // root signatures and every pipeline the main passes draw with (four at a time). pt::FullOn() says no until that is done, so
  // the render thread never meets a half-made pass; what it meets is the normal picture.
  void PrewarmPipelines(NativeDevice &dev)
  {
    static bool s_started = false;
    const bool others = REXCVAR_GET(pdz_fx_rt_reflections_Tue01Dec) || REXCVAR_GET(pdz_fx_rt_local_shadows_Tue01Dec) || REXCVAR_GET(pdz_fx_rtao_Tue01Dec) ||
                        REXCVAR_GET(pdz_fx_cg90_Tue01Dec) || REXCVAR_GET(pdz_fx_sgi_Wed02Dec);
    if (s_started || !pt::ReadyFirstOn() || !ptcache::On() || !AtStart() || !pt::FullWanted() || others || !Supported(dev))
    {
      if (!s_started && REXCVAR_GET(pdz_test_pt_start_exit_Thu31Dec)) // (Thu 31 Dec, measuring) nothing to wait for: say so and end
      {
        REXLOG_ERROR("pdz_pt_start_memory: pdz_test_pt_start_exit_Thu31Dec: path tracing's pipelines are not made at this start (path tracing "
                     "off, or not on this graphics card): nothing to measure, the game ends here");
        rex::FlushLogging();
        TerminateProcess(GetCurrentProcess(), 4u);
      }
      return;
    }
    s_started = true;
    pt::HoldFull(true);
    // (Fri 18 Dec, item A: pdz_pt_start_bar_Fri18Dec) the start waits here, behind the loading bar, until every pipeline is
    // there: the game reaches its first picture only with path tracing ready. Off: on a worker beside the game, as before.
    const bool bar = pt::StartBarOn();
    static std::atomic<uint32_t> s_pso_done{0}, s_pso_total{0};
    static std::atomic<bool> s_all_done{false};
    std::thread worker([&dev, bar]() {
      SetThreadPriority(GetCurrentThread(), bar ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL);
      const auto t0 = std::chrono::steady_clock::now();
      const auto since = [&t0]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
      const bool ended = ptcache::WaitBackground(300.0);
      const double programs_s = since();
      uint32_t made = 0;
      if (ended && EnsureShaders(dev) && EnsurePtShaders(dev) && EnsurePfShaders(dev))
      {
        NeeCompile(); // (Wed 16 Dec evening: before its pipeline below, or that pipeline is an empty one)
        // the passes of a frame with the standard settings and the targets they draw into (the log's 'pipeline of pass' lines;
        // one that is missing here is made at its first use, as before)
        struct Want
        {
          uint32_t pass;
          DXGI_FORMAT format, mask;
        };
        static constexpr Want kWant[] = {
            {25, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_D32_FLOAT_S8X24_UINT},
            {14, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {23, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {11, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {21, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {26, DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_UNKNOWN},
            {22, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {20, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {13, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {15, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {43, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_UNKNOWN},
            {44, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN}, // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) the wall's distance, one pixel
            {24, DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {23, DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_UNKNOWN},
            {12, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN}, // (Fri 18 Dec, item A: made at first use in the first proof run)
            {17, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN},
        };
        // (Fri 18 Dec, item A) the whole list: the standard passes, their variants with the radiance cache's programs (they
        // took 3.5 to 7.3 s each at their first use on f38, an 8 s stall at the first level) and every pipeline this PC has
        // ever asked for (ptcache::NotePso). The largest first, so the pool's threads end together.
        struct Item
        {
          uint32_t pass, cache;
          DXGI_FORMAT format, mask;
        };
        std::vector<Item> items;
        const auto want = [&items](uint32_t pass, DXGI_FORMAT format, DXGI_FORMAT mask, uint32_t cache) {
          if (pass >= std::size(g.ps) || cache > std::size(g.sh_ps) || (cache ? g.sh_ps[cache - 1] : g.ps[pass]).empty())
          {
            return; // (no program for it in this build: nothing to make)
          }
          for (const Item &i : items)
          {
            if (i.pass == pass && i.cache == cache && i.format == format && i.mask == mask)
            {
              return;
            }
          }
          items.push_back({pass, cache, format, mask});
        };
        const bool all = bar;
        if (all)
        {
          SharcPrograms();
        }
        // (Fri 18 Dec, the tester 14:48: a shorter first start) the passes that have a version with the light cache are drawn by it as long
        // as the cache is on (the standard setting): their plain versions, as heavy again, are not made at the start (made on a
        // worker thread if the cache is ever switched off; the pass waits for it, the game does not)
        // (Fri 18 Dec night, item A) and only on a graphics card the light cache runs on: any other draws with the plain versions
        const bool cached_only = all && REXCVAR_GET(pdz_pt_start_needed_only_Fri18Dec) && pt::SharcWanted() && SharcCan(dev);
        const auto cached_version = [](uint32_t pass) {
          const uint32_t sh = pass == uint32_t(Pass::kPfTrace) ? 1u : pass == uint32_t(Pass::kPfReflect) ? 2u : pass == uint32_t(Pass::kPfMirror) ? 3u
                            : pass == uint32_t(Pass::kPfGlass) ? 4u : pass == uint32_t(Pass::kPfWater) ? 5u : 0u;
          return sh && !g.sh_ps[sh - 1].empty() ? sh : 0u;
        };
        for (const Want &w : kWant)
        {
          if (!cached_only || !cached_version(w.pass))
          {
            want(w.pass, w.format, w.mask, 0);
          }
          if (all)
          {
            const uint32_t sh = w.pass == uint32_t(Pass::kPfTrace) ? 1u : w.pass == uint32_t(Pass::kPfReflect) ? 2u : w.pass == uint32_t(Pass::kPfMirror) ? 3u
                              : w.pass == uint32_t(Pass::kPfGlass) ? 4u : w.pass == uint32_t(Pass::kPfWater) ? 5u : 0u;
            if (sh)
            {
              want(w.pass, w.format, w.mask, sh);
            }
          }
        }
        if (all)
        {
          want(uint32_t(Pass::kShUpdate), DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_UNKNOWN, 0);
          want(uint32_t(Pass::kShResolve), DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_UNKNOWN, 0);
          for (uint64_t key : ptcache::NotedPsos())
          {
            if (cached_only && uint32_t((key >> 28) & 0xFu) == 0 && cached_version(uint32_t(key >> 32)))
            {
              continue;
            }
            want(uint32_t(key >> 32), DXGI_FORMAT(uint32_t(key & 0xFFFFu)), DXGI_FORMAT(uint32_t((key >> 16) & 0xFFFu)), uint32_t((key >> 28) & 0xFu));
          }
        }
        std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
          return (a.cache ? g.sh_ps[a.cache - 1] : g.ps[a.pass]).size() > (b.cache ? g.sh_ps[b.cache - 1] : g.ps[b.pass]).size();
        });
        const uint32_t n = uint32_t(items.size());
        std::vector<ID3D12PipelineState *> out(n, nullptr);
        std::vector<std::thread> pool;
        s_pso_total.store(n);
        // (behind the bar nothing else runs: half the cores, at most 4; beside the game: a quarter, at most 4, below normal)
        // (Mon 21 Dec, item 2a) at most 4, was 8. Measured on a second start with the graphics driver's cache new (RTX 5090, 24 cores):
        // 1 thread 23.7 s, 2 16.3 s, 3 11.8 s, 4 11.4 s, 8 14.5 s, 17 14.6 s. The driver's own work on the six large programs is what
        // takes the time (the largest alone 7.6 s, beside seven others 14.9 s); a first start is the same either way (154 s).
        uint32_t threads = bar ? std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u) : std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u);
        if (const int32_t tt = REXCVAR_GET(pdz_pt_start_threads_Mon21Dec); tt > 0)
        {
          threads = uint32_t(std::min(tt, 32));
        }
        // (Thu 31 Dec, the fast first start: pdz_pt_start_late_threads_Thu31Dec) threads that take nothing until a pipeline has taken
        // more than kLateAfterS: then the driver is building from nothing, every pipeline is a core's work of half a minute or more,
        // and the cores are there. A start with the driver's cache warm (every start but the first) never sees one that slow
        const double kLateAfterS = 8.0;
        uint32_t late_threads = 0;
        if (bar && REXCVAR_GET(pdz_pt_start_threads_Mon21Dec) <= 0 && REXCVAR_GET(pdz_pt_start_late_threads_Thu31Dec))
        {
          const uint32_t most = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u);
          late_threads = most > threads ? most - threads : 0;
        }
        bool slow_seen = false; // (under jobs_mutex, declared below)
        // (Thu 31 Dec, pdz_pt_start_memory_Thu31Dec) a worker takes the next pipeline in the list (the largest first), as before,
        // when nothing else is being made or the free memory covers it; else the first smaller one that is covered; else it
        // waits and looks again. Nothing being made = it always takes the next: it cannot wait for ever. With the room for all,
        // the order and the threads are those of 2.0.1. The numbers go into the log with the rule on or off.
        const bool rule = REXCVAR_GET(pdz_pt_start_memory_Thu31Dec);
        struct Job
        {
          uint8_t state = 0; // 0 waiting, 1 being made, 2 made
          uint64_t need = 0, private_begin = 0, private_end = 0, lowest_free = ~0ull;
          double begin_s = 0.0, end_s = 0.0;
          bool waited_sister = false; // (pdz_pt_start_twin_waits_Thu31Dec) passed over while its sister was being made
        };
        std::vector<Job> jobs(n);
        for (uint32_t i = 0; i < n; ++i)
        {
          jobs[i].need = startmem::Need((items[i].cache ? g.sh_ps[items[i].cache - 1] : g.ps[items[i].pass]).size());
        }
        // (Thu 31 Dec evening, pdz_pt_start_twin_waits_Thu31Dec) measured: pass 23's pipeline for its second target took 460 s made
        // beside its sister (the same work twice, and the memory of one more large program) and 0.0 s made after her (the driver
        // has it already). So one that differs from a pipeline being made only in its target's format is not taken until that one
        // is finished: the worker takes the next other one, or waits for the sister when nothing else is left. With one thread
        // nothing is being made when a worker looks, so the order is as it was.
        const bool twins = REXCVAR_GET(pdz_pt_start_twin_waits_Thu31Dec);
        // (testing, pdz_test_pt_start_free_gb_Thu31Dec) free memory the rule is not shown: fixed here, for the whole start
        uint64_t hidden = 0;
        if (const int32_t gb = REXCVAR_GET(pdz_test_pt_start_free_gb_Thu31Dec); gb > 0)
        {
          const startmem::Mem m = startmem::Read();
          const uint64_t f = std::min(m.free, m.commit_free), told = uint64_t(gb) * startmem::kGB;
          hidden = f > told ? f - told : 0;
          REXLOG_INFO("pdz_pt_start_memory: pdz_test_pt_start_free_gb_Thu31Dec={}: the memory rule is told that {:.1f} GB are free at the "
                      "begin (really {:.1f} GB: {:.1f} GB are hidden from it for this whole start)",
                      gb, startmem::Gb(f - hidden), startmem::Gb(f), startmem::Gb(hidden));
        }
        std::mutex jobs_mutex;
        uint32_t making = 0, most_at_once = 0, holds = 0; // (under jobs_mutex)
        double held_s = 0.0;
        std::atomic<uint64_t> lowest_free{~0ull};
        std::atomic<bool> sampling{true};
        const double pool_t0 = since();
        {
          const startmem::Mem m = startmem::Read();
          uint64_t peak = 0;
          const uint64_t priv = startmem::Private(&peak);
          REXLOG_INFO("pdz_pt_start_memory: before path tracing's {} pipelines ({} threads and {} more if a pipeline takes over 8 s, the memory rule {}, a twin waits for her sister: {}): "
                      "this PC has {:.1f} GB of memory, "
                      "{:.1f} GB free; Windows can still hand out {:.1f} GB of {:.1f} GB (memory plus a page file of about {:.1f} GB); this "
                      "process holds {:.2f} GB (peak {:.2f}); {}",
                      n, threads, late_threads, rule ? "ON" : "off", twins ? "ON" : "off", startmem::Gb(m.total), startmem::Gb(m.free), startmem::Gb(m.commit_free),
                      startmem::Gb(m.commit_limit), startmem::Gb(m.commit_limit > m.total ? m.commit_limit - m.total : 0), startmem::Gb(priv),
                      startmem::Gb(peak), startmem::Card(dev.device()));
        }
        std::thread sampler([&]() {
          while (sampling.load())
          {
            const uint64_t f = startmem::Read().free;
            if (f < lowest_free.load())
            {
              lowest_free.store(f);
            }
            {
              std::lock_guard<std::mutex> lock(jobs_mutex);
              for (Job &j : jobs)
              {
                if (j.state == 1 && f < j.lowest_free)
                {
                  j.lowest_free = f;
                }
              }
            }
            Sleep(startmem::kSampleMs);
          }
        });
        for (uint32_t t = 0; t < threads + late_threads; ++t)
        {
          const bool is_late = t >= threads;
          pool.emplace_back([&, bar, is_late]() {
            SetThreadPriority(GetCurrentThread(), bar ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL);
            bool held = false;
            double held_t0 = 0.0;
            for (;;)
            {
              int32_t pick = -1;
              bool left = false, twin_only = false, late_sleeps = false;
              {
                std::lock_guard<std::mutex> lock(jobs_mutex);
                if (is_late && !slow_seen)
                {
                  const double now_s = since() - pool_t0;
                  for (const Job &j : jobs)
                  {
                    if ((j.state == 1 && now_s - j.begin_s > kLateAfterS) || (j.state == 2 && j.end_s - j.begin_s > kLateAfterS))
                    {
                      slow_seen = true;
                    }
                  }
                  if (slow_seen)
                  {
                    REXLOG_INFO("pdz_pt_start_memory: at {:.1f} s a pipeline has taken the graphics driver more than {:.0f} s (a first start): {} more "
                                "threads join the {}",
                                now_s, kLateAfterS, late_threads, threads);
                  }
                }
                late_sleeps = is_late && !slow_seen;
                // a waiting one's sister is being made: the same program, the same everything, another target format
                const auto sister_being_made = [&](uint32_t i) {
                  if (!twins)
                  {
                    return false;
                  }
                  for (uint32_t k = 0; k < n; ++k)
                  {
                    if (k != i && jobs[k].state == 1 && items[k].pass == items[i].pass && items[k].cache == items[i].cache &&
                        items[k].mask == items[i].mask)
                    {
                      return true;
                    }
                  }
                  return false;
                };
                std::vector<uint8_t> twin(n, 0);
                int32_t first = -1; // the first waiting one whose sister is not being made
                for (uint32_t i = 0; i < n; ++i)
                {
                  if (jobs[i].state != 0)
                  {
                    continue;
                  }
                  left = true;
                  if (sister_being_made(i))
                  {
                    twin[i] = 1;
                    jobs[i].waited_sister = true;
                  }
                  else if (first < 0)
                  {
                    first = int32_t(i);
                  }
                }
                twin_only = left && first < 0; // only twins of ones being made are left: they wait for their sisters
                if (twin_only || late_sleeps)
                {
                }
                else if (left && (!rule || making == 0))
                {
                  pick = first;
                }
                else if (left)
                {
                  // what the ones being made will still take: their expected need less what the process has grown by since
                  // each began (shared between those being made now). Free memory right after a start looks better than it is.
                  const startmem::Mem m = startmem::Read();
                  const uint64_t priv = startmem::Private();
                  uint64_t owed = 0;
                  for (const Job &j : jobs)
                  {
                    if (j.state == 1)
                    {
                      const uint64_t grown = (priv > j.private_begin ? priv - j.private_begin : 0) / making;
                      owed += j.need > grown ? j.need - grown : 0;
                    }
                  }
                  const uint64_t free_seen = std::min(m.free, m.commit_free);
                  const uint64_t free_now = free_seen > hidden ? free_seen - hidden : 0;
                  const uint64_t room = free_now > owed + startmem::kReserve ? free_now - owed - startmem::kReserve : 0;
                  for (uint32_t i = uint32_t(first); i < n && pick < 0; ++i)
                  {
                    pick = jobs[i].state == 0 && !twin[i] && jobs[i].need <= room ? int32_t(i) : -1;
                  }
                  if (pick < 0 && !held && !is_late) // (a late thread the rule has no room for is not a pipeline held back: the 4 go on)
                  {
                    ++holds;
                    if (holds <= 6)
                    {
                      REXLOG_INFO("pdz_pt_start_memory: held back at {:.1f} s: {} being made, {:.1f} GB free ({:.1f} GB Windows can still hand "
                                  "out{}), {:.1f} GB still expected for those being made, reserve {:.0f} GB: the next one (pass {}, expected "
                                  "{:.1f} GB) waits",
                                  since() - pool_t0, making, startmem::Gb(m.free), startmem::Gb(m.commit_free),
                                  hidden ? fmt::format("; the rule is shown {:.1f} GB", startmem::Gb(free_now)) : std::string(),
                                  startmem::Gb(owed), startmem::Gb(startmem::kReserve), items[first].pass, startmem::Gb(jobs[first].need));
                    }
                  }
                }
                if (pick >= 0)
                {
                  Job &j = jobs[pick];
                  j.state = 1;
                  j.private_begin = startmem::Private();
                  j.lowest_free = startmem::Read().free;
                  j.begin_s = since() - pool_t0;
                  most_at_once = std::max(most_at_once, ++making);
                  if (held)
                  {
                    held_s += since() - held_t0;
                  }
                }
              }
              if (!left)
              {
                break;
              }
              if (pick < 0)
              {
                if (!held && !twin_only && !is_late) // (waiting for a sister is not the memory rule: no word about the memory in the box)
                {
                  held = true;
                  held_t0 = since();
                  startmem::g_held.store(true);
                }
                Sleep(startmem::kLookAgainMs);
                continue;
              }
              held = false;
              out[pick] = PsoMake(dev.device(), items[pick].pass, items[pick].format, items[pick].mask, items[pick].cache);
              {
                std::lock_guard<std::mutex> lock(jobs_mutex);
                Job &j = jobs[pick];
                j.state = 2;
                j.private_end = startmem::Private();
                j.end_s = since() - pool_t0;
                --making;
              }
              s_pso_done.fetch_add(1);
            }
            if (held) // (the list ran empty while this worker was held)
            {
              std::lock_guard<std::mutex> lock(jobs_mutex);
              held_s += since() - held_t0;
            }
          });
        }
        for (std::thread &t : pool)
        {
          t.join();
        }
        sampling.store(false);
        sampler.join();
        {
          for (uint32_t i = 0; i < n; ++i)
          {
            const Job &j = jobs[i];
            REXLOG_INFO("pdz_pt_start_memory: pipeline {} of {}: pass {} (target {}, light cache program {}), {} KB of program, {}: made from "
                        "{:.1f} s to {:.1f} s; this process held {:.2f} GB at its begin and {:.2f} GB at its end; lowest free memory "
                        "meanwhile {:.1f} GB{}",
                        i + 1, n, items[i].pass, uint32_t(items[i].format), items[i].cache,
                        (items[i].cache ? g.sh_ps[items[i].cache - 1] : g.ps[items[i].pass]).size() / 1024,
                        j.need == startmem::kNeedLarge ? "a LARGE one" : "a small one", j.begin_s, j.end_s, startmem::Gb(j.private_begin),
                        startmem::Gb(j.private_end), startmem::Gb(j.lowest_free),
                        j.waited_sister ? "; it waited for its sister (the same program, another target)" : "");
          }
          const startmem::Mem m = startmem::Read();
          uint64_t peak = 0;
          const uint64_t priv = startmem::Private(&peak);
          REXLOG_INFO("pdz_pt_start_memory: all {} made in {:.1f} s, at most {} at once; this process holds {:.2f} GB now, its peak was {:.2f} GB; "
                      "lowest free memory {:.1f} GB (now {:.1f} GB of {:.1f} GB); the memory rule ({}) held a pipeline back {} times, {:.1f} s "
                      "of waiting in all (expected: {:.1f} GB for a large one, {:.1f} GB for another, reserve {:.0f} GB)",
                      n, since() - pool_t0, most_at_once, startmem::Gb(priv), startmem::Gb(peak), startmem::Gb(lowest_free.load()),
                      startmem::Gb(m.free), startmem::Gb(m.total), rule ? "ON" : "off", holds, held_s, startmem::Gb(startmem::kNeedLarge),
                      startmem::Gb(startmem::kNeedSmall), startmem::Gb(startmem::kReserve));
          // does the driver give the memory back: the same 5 s later. In play on a thread of its own (the start does not wait;
          // Rare's pipelines' warm-up has begun by then); measuring (pdz_test_pt_start_exit_Thu31Dec): here, then the game ends.
          const auto later = [priv]() {
            Sleep(5000);
            const startmem::Mem m5 = startmem::Read();
            REXLOG_INFO("pdz_pt_start_memory: 5 s after the last pipeline: this process holds {:.2f} GB (was {:.2f} GB), {:.1f} GB of memory free{}",
                        startmem::Gb(startmem::Private()), startmem::Gb(priv), startmem::Gb(m5.free),
                        REXCVAR_GET(pdz_test_pt_start_exit_Thu31Dec) ? "" : " (the game's own pipelines are being made by now)");
          };
          if (REXCVAR_GET(pdz_test_pt_start_exit_Thu31Dec))
          {
            later();
            REXLOG_INFO("pdz_pt_start_memory: pdz_test_pt_start_exit_Thu31Dec: path tracing's pipelines are ready ({:.1f} s after the renderer "
                        "started): the measuring start ends here, before the menu",
                        since());
            rex::FlushLogging();
            TerminateProcess(GetCurrentProcess(), 0u);
          }
          std::thread(later).detach();
        }
        for (uint32_t i = 0; i < n; ++i)
        {
          if (out[i])
          {
            g.psos.emplace_back(PsoKey(items[i].pass, items[i].format, items[i].mask, items[i].cache), out[i]);
            ++made;
          }
        }
      }
      REXLOG_INFO("pdz_pt_ready: path tracing is ready {:.1f} s after the renderer started (programs {:.1f} s{}, {} pipelines {:.1f} s): {}",
                  since(), programs_s, ended ? "" : ", GAVE UP WAITING: the first frame makes the rest", made, since() - programs_s,
                  bar ? "the start waited for it behind the loading bar (pdz_pt_start_bar_Fri18Dec)" : "the normal picture until now, no wait at the level");
      if (REXCVAR_GET(pdz_test_pt_start_exit_Thu31Dec)) // (Thu 31 Dec, measuring) only reached when the pipelines were NOT made
      {
        REXLOG_ERROR("pdz_pt_start_memory: pdz_test_pt_start_exit_Thu31Dec: the pipelines were not made (the programs were not there): nothing "
                     "measured, the game ends here");
        rex::FlushLogging();
        TerminateProcess(GetCurrentProcess(), 5u);
      }
      if (bar) // (Fri 18 Dec, item A) and the warm-ups: Rare's programs' pipelines and our patched copies'
      {
        uint32_t wd = 0, wt = 0;
        const double w0 = since();
        PipelineCache::Get().WaitStartWarmups(60000.0, wd, wt);
        REXLOG_INFO("pdz_pt_start_bar: the other pipelines' warm-up: {} of {} there, waited {:.1f} s more", wd, wt, since() - w0);
      }
      pt::HoldFull(false);
      s_all_done.store(true);
    });
    if (!bar)
    {
      worker.detach();
      return;
    }
    // nothing to show when it is all there within a third of a second (every later start with an up-to-date driver cache)
    setup_ui::LoadingBoxStage(0.42, 0.95, L"Getting path tracing ready", 25.0);
    for (int i = 0; i < 35 && !s_all_done.load(); ++i)
    {
      Sleep(10);
    }
    if (!s_all_done.load())
    {
      setup_ui::State state;
      setup_ui::RunWithProgress(L"PDZ Restored: preparing path tracing", state, [](setup_ui::State &s) {
        while (!s_all_done.load())
        {
          uint32_t done = 0, total = 0;
          ptcache::Progress(done, total);
          const uint32_t pd = s_pso_done.load(), pn = s_pso_total.load();
          {
            std::lock_guard lock(s.mutex);
            if (!pn)
            {
              s.line1 = fmt::format(L"Getting path tracing ready: {} of {}", done, total);
              s.progress = total ? 0.5 * double(done) / double(total) : -1.0;
            }
            else
            {
              s.line1 = fmt::format(L"Getting path tracing ready for your graphics card: {} of {}", pd, pn);
              s.progress = 0.5 + 0.5 * double(pd) / double(pn);
            }
            // (Thu 31 Dec, pdz_pt_start_memory_Thu31Dec) once the memory rule has held a pipeline back, the line says why it takes longer
            s.line2 = startmem::g_held.load() ? L"Your PC is low on free memory, so this will take longer than usual."
                                              : L"After an update or a new graphics driver this can take a few minutes.";
          }
          Sleep(50);
        }
      });
    }
    worker.join();
  }

  bool Active(NativeDevice &dev)
  {
    const bool wanted = REXCVAR_GET(pdz_fx_rt_reflections_Tue01Dec) || REXCVAR_GET(pdz_fx_rt_local_shadows_Tue01Dec) ||
                        REXCVAR_GET(pdz_fx_rtao_Tue01Dec) || REXCVAR_GET(pdz_fx_cg90_Tue01Dec) || REXCVAR_GET(pdz_fx_sgi_Wed02Dec) ||
                        pt::On();
    if (!wanted)
    {
      return false;
    }
    if (!AtStart())
    {
      if (!g.refused_logged)
      {
        g.refused_logged = true;
        REXLOG_WARN("pdz_fx_rt: a ray-traced effect was switched on during play: it needs to be on when the game starts "
                    "(the scene capture changes the renderer's root signature); refused until the next start");
      }
      return false;
    }
    return Supported(dev) && EnsureResources(dev);
  }

  // (Sat 19 Dec night, A1) the kept level parts' places (world), and: is any of it in Rare's view now?
  struct NamedBox
  {
    float lo[3], hi[3];
  };
  static std::unordered_map<uint64_t, NamedBox> g_named_box;
  static void ForgetNamedBoxes() { g_named_box.clear(); }
  bool NamedBoxWanted(uint64_t key) { return g_named_box.size() < 8192 && g_named_box.count(key) == 0; }
  void NoteNamedBox(uint64_t key, const float lo[3], const float hi[3])
  {
    NamedBox b;
    std::memcpy(b.lo, lo, sizeof(b.lo));
    std::memcpy(b.hi, hi, sizeof(b.hi));
    g_named_box[key] = b;
    if (REXCVAR_GET(pdz_pt_scene_diff_log_Sat19Dec) > 0)
    {
      REXLOG_INFO("pdz_pt_named_parts: piece {:016X} stands at {:.0f} {:.0f} {:.0f} .. {:.0f} {:.0f} {:.0f}", key, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
    }
  }
  // the box's centre and the points halfway to its corners: one of them on the picture = Rare would draw it if it were there
  static bool NamedInView(uint64_t key, const float *rot, const float *pos, const float *c0)
  {
    const auto it = g_named_box.find(key);
    if (it == g_named_box.end() || !(it->second.lo[0] <= it->second.hi[0]))
    {
      return true; // (place unknown: Rare's answer, as before)
    }
    const NamedBox &b = it->second;
    for (int i = 0; i < 9; ++i)
    {
      float p[3], v[3];
      for (int a = 0; a < 3; ++a)
      {
        const float s = i == 8 ? 0.0f : ((i >> a) & 1) ? 0.25f : -0.25f;
        p[a] = 0.5f * (b.lo[a] + b.hi[a]) + s * (b.hi[a] - b.lo[a]);
      }
      for (int r = 0; r < 3; ++r)
      {
        v[r] = rot[3 * r] * p[0] + rot[3 * r + 1] * p[1] + rot[3 * r + 2] * p[2] + pos[r];
      }
      if (v[2] < -1.0f && std::fabs(v[0]) < -v[2] * std::fabs(c0[0]) && std::fabs(v[1]) < -v[2] * std::fabs(c0[1]))
      {
        return true;
      }
    }
    return false;
  }

  // (Sat 19 Dec night, testing) the wind-moved draws of a frame, when they are not the last frame's
  void WindLog(uint64_t frame, uint64_t key, uint32_t vertices, uint32_t count, int32_t base, uint32_t pt_info, uint32_t marks, bool room)
  {
    static uint64_t s_frame = 0;
    static std::string s_now, s_was;
    static uint32_t s_lines = 0;
    if (frame != s_frame)
    {
      if (s_now != s_was && s_lines < 3000)
      {
        ++s_lines;
        REXLOG_INFO("pdz_pt_wind_draws: frame {}:{}", s_frame, s_now);
        s_was = s_now;
      }
      s_now.clear();
      s_frame = frame;
    }
    if (s_now.size() < 3000)
    {
      const auto it = g.lw_at.find(key);
      s_now += fmt::format(" {:016X} tri {} idx {} base {} slot {} room {} marks {:X} info {:X} kept {} |", key, vertices / 3, count, base, int(pt_info & 0xFFFu) - 1, room, marks, pt_info,
                           it == g.lw_at.end() ? -1 : g.st_objs.size() == State::kKept && g.st_objs[it->second].batch ? 1 : 0);
    }
  }

  bool CaptureDrawImpl(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology,
                       uint32_t topology_type, uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count,
                       int32_t base_vertex, const float *ndc_scale, const float *ndc_offset, uint64_t geo_key, uint32_t uv_interp,
                       uint32_t marks, uint32_t pt_info);
  void LateAppend(NativeDevice &dev, RecList *list);
  namespace
  {
    void LateAppendPass(NativeDevice &dev, RecList *list, std::vector<State::LatePiece> take, bool cards, bool held = false);
  }
  // (Sat 12 Dec, milestone 4, testing under pdz_pt_log) what became of the panes / cards asked for after the scene was built: 0 asked,
  // 1 taken, 2 the same piece twice in a frame, 3 the late cap, 4 no room, 5 dropped at the piece / vertex cap, 6 not appended now
  static uint32_t g_pane_stat[8] = {};

  bool CaptureDraw(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology,
                   uint32_t topology_type, uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count,
                   int32_t base_vertex, const float *ndc_scale, const float *ndc_offset, uint64_t geo_key, uint32_t uv_interp,
                   uint32_t marks, uint32_t pt_info)
  {
    const auto t0 = std::chrono::steady_clock::now();
    const bool r = CaptureDrawImpl(dev, list, vs, topology, topology_type, strip_cut, ds_format, indexed, count, base_vertex,
                                   ndc_scale, ndc_offset, geo_key, uv_interp, marks, pt_info);
    const uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    g.w_capture_ns += ns;
    g.wd_capture_ns += ns; // (Tue 15 Dec, item 7) the same time, over the 'pdz_pt_refit' line's frames
    return r;
  }

  // (Sat 5 Dec) testing: the per-frame draws by vertex program (draws and triangles a frame; how many are model objects,
  // cut out by alpha, marked as rooms)
  uint32_t g_census_caller = 0;
  uint32_t g_capture_sequence = 0;
  namespace
  {
    struct CensusKey
    {
      uint64_t vs = 0;
      uint32_t model = 0;
    };
    std::unordered_map<uint64_t, CensusKey> g_census_keys;
  } // namespace
  bool CensusOf(uint64_t key, uint64_t &vs, uint32_t &model)
  {
    const auto it = g_census_keys.find(key);
    if (it == g_census_keys.end())
    {
      return false;
    }
    vs = it->second.vs;
    model = it->second.model;
    return true;
  }
  void FrameCensus(uint64_t frame, uint64_t vs, uint32_t triangles, bool object, bool cut, uint32_t marks, bool room, uint64_t key)
  {
    if (g_census_keys.size() < 200000)
    {
      g_census_keys[key] = CensusKey{vs, g_census_caller};
    }
    struct Row
    {
      uint64_t draws = 0, triangles = 0, objects = 0, cut = 0, rooms = 0;
      uint32_t marks = 0, caller = 0;
    };
    static std::unordered_map<uint64_t, Row> s_rows;
    static uint64_t s_first = 0;
    if (s_rows.empty())
    {
      s_first = frame;
    }
    Row &w = s_rows[vs ^ (uint64_t(g_census_caller) << 32)];
    w.caller = g_census_caller;
    ++w.draws;
    w.triangles += triangles;
    w.objects += object ? 1 : 0;
    w.cut += cut ? 1 : 0;
    w.rooms += room ? 1 : 0;
    w.marks |= marks;
    if (frame - s_first < 600)
    {
      return;
    }
    std::vector<std::pair<uint64_t, Row>> v(s_rows.begin(), s_rows.end());
    std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.triangles > b.second.triangles; });
    const double n = double(frame - s_first);
    std::string t;
    for (size_t i = 0; i < v.size() && i < 16; ++i)
    {
      const Row &w2 = v[i].second;
      t += fmt::format(" | vs {:016x} model {:08X}: {:.1f} draws {:.0f} triangles a frame, objects {:.0f}%, cut {:.0f}%, rooms {:.0f}%, marks {:x}", v[i].first ^ (uint64_t(w2.caller) << 32), w2.caller,
                       double(w2.draws) / n, double(w2.triangles) / n, 100.0 * double(w2.objects) / double(w2.draws),
                       100.0 * double(w2.cut) / double(w2.draws), 100.0 * double(w2.rooms) / double(w2.draws), w2.marks);
    }
    REXLOG_INFO("pdz_pt_full: frame census, {} programs over {:.0f} frames:{}", v.size(), n, t);
    s_rows.clear();
  }

  bool CaptureDrawImpl(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology,
                       uint32_t topology_type, uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count,
                       int32_t base_vertex, const float *ndc_scale, const float *ndc_offset, uint64_t geo_key, uint32_t uv_interp,
                       uint32_t marks, uint32_t pt_info)
  {
    if (!Active(dev))
    {
      return false;
    }
    g_dev_for_release = &dev;
    NewFrame(dev.frame_index());
    // (Fri 25 Dec, pdz_test_pt_piece_out_Fri25Dec, testing) a piece named there is never taken into the traced scene
    {
      static uint64_t s_out_frame = ~0ull;
      static std::vector<uint64_t> s_out;
      if (s_out_frame != dev.frame_index())
      {
        s_out_frame = dev.frame_index();
        static std::string s_out_text;
        const std::string text = REXCVAR_GET(pdz_test_pt_piece_out_Fri25Dec);
        if (text != s_out_text)
        {
          s_out_text = text;
          s_out.clear();
          for (size_t at = 0; at < text.size();)
          {
            const size_t end = std::min(text.find(',', at), text.size());
            const unsigned long long key = std::strtoull(text.substr(at, end - at).c_str(), nullptr, 16);
            if (key)
            {
              s_out.push_back(key);
            }
            at = end + 1;
          }
          REXLOG_INFO("pdz_test: pt piece out: {} piece(s) left out of the traced scene ('{}')", s_out.size(), text);
        }
      }
      if (!s_out.empty() && geo_key && std::find(s_out.begin(), s_out.end(), geo_key) != s_out.end())
      {
        return false;
      }
    }
    const bool late = g.built;
    g_pane_stat[0] += late && (pt_info & 0x400000u) ? 1u : 0u;
    if (late && (!(pt_info & 0x200000u) || !pt::FullOn() || !geo_key || (!(pt_info & 0x400000u) && g.late_keys.count(geo_key) != 0) ||
                 g.late_now.size() >= State::kLateMax))
    {
      g_pane_stat[3] += (pt_info & 0x400000u) && g.late_now.size() >= State::kLateMax ? 1u : 0u;
      return false; // after the build (the material pass's forward draws, a second view): not this frame
    }
    uint32_t vertices = 0;
    if (topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST)
    {
      vertices = count / 3 * 3;
    }
    else if (topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP && count >= 3)
    {
      vertices = (count - 2) * 3;
    }
    if (!vertices)
    {
      return false;
    }
    // The gun (view model) has its own depth range (its z scale / offset differ from the level's, drawn first): not
    // part of the scene (it would mirror in the floor and darken its own AO).
    // (Fri 4 Dec, part 4) Full path tracing keeps most of the level from frame to frame, so the gun can be the first draw a
    // frame captures: it then passed for the level, and the real moving objects were left out in its place. The level's
    // depth runs 1 -> 0, the gun's 0 -> 1.
    const bool first_person = pt::FullOn() ? ndc_scale[2] > 0.0f || (pt_info & 0x800000u) != 0
                                           : !g.geometry.empty() && (ndc_scale[2] != g.scale[2] || ndc_offset[2] != g.offset[2]);
    // (Tue 15 Dec, item 5: pdz_pt_first_person_out_Tue15Dec) the gun's own traced copy (below: only rays from its own surface see
    // it) is made from the draws in the gun's own depth range alone. A draw that is first-person by its mark only (an instance
    // with Rare's first-person bit drawn through the ordinary object loop, in the level's depth range) is left out
    const bool gun = first_person && !late && geo_key && pt::GunOn() && g.gun_cot > 0.0f && !(ndc_scale[2] <= 0.0f && pt::FirstPersonOutOn());
    if (first_person)
    {
      ++g.skipped_vm;
      ++g.vm_frame;
      g.vm_scale = ndc_scale[2];
      g.vm_offset = ndc_offset[2];
      if (geo_key)
      {
        if (g.vm_keys.size() > 4096)
        {
          g.vm_keys.clear();
        }
        g.vm_keys[geo_key] = dev.frame_index();
      }
      if (!g.vm_seen)
      {
        REXLOG_INFO("pdz_fx_rt: the gun's draws: ndc z scale {:.6f} offset {:.6f}; the level's: scale {:.6f} offset {:.6f}", ndc_scale[2], ndc_offset[2],
                    g.scale[2], g.offset[2]);
      }
      g.vm_seen = true;
      if (!gun)
      {
        return false;
      }
      marks = 0; // (Sat 5 Dec) into the traced scene as itself: only rays from its own surface see it
      pt_info &= 0x100000u;
    }
    // (Thu 3 Dec, day) the static level scene: a room's draw is in it already (left out here), or is one of the
    // rooms it takes this frame
    if (late)
    {
      // (part 2) a late piece: into the capture buffer behind this frame's vertices; the next frame takes it
      if (g.late_now_keys.count(geo_key) != 0)
      {
        g_pane_stat[2] += (pt_info & 0x400000u) ? 1u : 0u;
        return false;
      }
      const uint32_t draw_l = uint32_t(g.geometry.size() + g.late_now.size());
      if (g.vertices + vertices > g.clear_vertices || draw_l >= kMaxDraws)
      {
        g.late_want = uint32_t(std::min<uint64_t>(uint64_t(g.late_want) + vertices, 3'000'000ull));
        ++g.w_late_noroom;
        g_pane_stat[4] += (pt_info & 0x400000u) ? 1u : 0u;
        return false;
      }
      bool has_uv_l = false;
      ID3D12PipelineState *pso_l = PipelineCache::Get().SoCapturePso(vs, topology_type, strip_cut, ds_format, &has_uv_l, uv_interp);
      if (!pso_l)
      {
        return false;
      }
      if (g.so_state != D3D12_RESOURCE_STATE_STREAM_OUT)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.so, g.so_state, D3D12_RESOURCE_STATE_STREAM_OUT);
        list->ResourceBarrier(1, &b);
        g.so_state = D3D12_RESOURCE_STATE_STREAM_OUT;
      }
      D3D12_STREAM_OUTPUT_BUFFER_VIEW view_l{};
      view_l.BufferLocation = g.so->GetGPUVirtualAddress() + uint64_t(g.vertices) * kSoStride;
      view_l.SizeInBytes = uint64_t(vertices) * kSoStride;
      view_l.BufferFilledSizeLocation = g.fill->GetGPUVirtualAddress() + uint64_t(draw_l) * 8;
      list->Call(DoTarget, &view_l, sizeof(view_l));
      list->SetPipelineState(pso_l);
      if (indexed)
      {
        list->DrawIndexedInstanced(count, 1, 0, base_vertex, 0);
      }
      else
      {
        list->DrawInstanced(count, 1, 0, 0);
      }
      D3D12_STREAM_OUTPUT_BUFFER_VIEW none_l{};
      list->Call(DoTarget, &none_l, sizeof(none_l));
      State::LatePiece lp;
      lp.first = g.vertices;
      lp.vertices = vertices;
      for (int i = 0; i < 3; ++i)
      {
        lp.scale[i] = ndc_scale[i] != 0.0f ? ndc_scale[i] : 1.0f;
        lp.offset[i] = ndc_offset[i];
      }
      lp.key = geo_key;
      lp.card = (pt_info & 0x400000u) != 0;
      lp.gun = (pt_info & 0x1000000u) != 0;
      g.late_now.push_back(lp);
      g.late_now_keys.insert(geo_key);
      g_pane_stat[1] += lp.card ? 1u : 0u;
      g.vertices += vertices;
      return true;
    }
    const bool room = (marks & 0x8000u) != 0 && pt::StaticLevelOn();
    // (a batch is marked every frame until it is taken: its repeats carry the same alternating mark)
    g.w_room += (marks & 0x8000u) ? 1 : 0;
    g.w_scan += (marks & 0x2000u) ? 1 : 0;
    const int parity = (marks & 0x1000u) ? 1 : 0;
    const bool scan_mark = room && (marks & 0x2000u) != 0;
    bool scan = scan_mark && parity != g.st_parity;
    // (Tue 15 Dec, item 7: pdz_pt_animated_refit_Tue15Dec) a piece Rare moves by its vertex program (the wind): the kept scene
    // would hold it in the pose of the one frame it was taken (its shadow stood still while the picture swayed). With the
    // switch it is never kept and never left out: it comes through this frame's capture below, after Rare's own vertex
    // program, like everything that moves, and last frame's vertices give it its motion. Its batch is confirmed without it
    // (a batch of such pieces alone: the "drew nothing" way in BuildImpl).
    const bool wind_program = vs != nullptr && vs->wind_sway && !gun;
    const bool wind = wind_program && REXCVAR_GET(pdz_pt_animated_refit_Tue15Dec);
    if (wind_program && REXCVAR_GET(pdz_pt_scene_diff_log_Sat19Dec) > 0)
    {
      WindLog(dev.frame_index(), geo_key, vertices, count, base_vertex, pt_info, marks, room);
    }
    if (!room && !gun && (pt_info & 0xFFFu) == 0 && REXCVAR_GET(pdz_pt_scene_diff_log_Sat19Dec) > 0)
    {
      // (Sat 19 Dec night, testing) a level piece without a room's mark: in the traced scene only while Rare draws it
      static std::unordered_map<uint64_t, uint32_t> s_said;
      if (s_said.size() < 4000 && s_said[geo_key]++ == 0)
      {
        REXLOG_INFO("pdz_pt_loose: piece {:016X} tri {} vs {:016X} marks {:04X} info {:08X} model {:08X}", geo_key, vertices / 3, vs ? vs->hash : 0ull, marks, pt_info,
                    g_census_caller);
      }
    }
    if (wind_program && geo_key && g.wind_keys.size() < 65536)
    {
      g.wind_keys.insert(geo_key);
    }
    if (wind)
    {
      scan = false;
    }
    // (Sun 13 Dec, testing) repeated copies of one piece in a frame
    bool repeat = false;
    {
      static std::unordered_map<uint64_t, uint32_t> s_seen;
      static uint64_t s_seen_frame = ~0ull;
      if (s_seen_frame != dev.frame_index())
      {
        s_seen_frame = dev.frame_index();
        s_seen.clear();
      }
      if ((room || (marks & 0xFFFu) != 0) && geo_key && s_seen.size() < 65536)
      {
        repeat = s_seen[geo_key]++ != 0;
      }
    }
    const bool repeat_out = repeat && REXCVAR_GET(pdz_test_pt_scan_repeats_out_Sun13Dec);
    if (repeat_out)
    {
      scan = false;
    }
    if (scan && REXCVAR_GET(pdz_pt_scan_log_Sun13Dec))
    {
      static uint32_t s_scan_lines = 0;
      if (s_scan_lines < 3000)
      {
        ++s_scan_lines;
        REXLOG_INFO("pdz_pt_scan: frame {} key {:016X} vs {:016X} vertices {} marks {:04X} object {:08X} caller {:08X} z {:.4f} {:.4f}", dev.frame_index(), geo_key,
                    vs ? vs->hash : 0ull, vertices, marks, pt_info, g_census_caller, ndc_scale[2], ndc_offset[2]);
        if (repeat)
        {
          REXLOG_INFO("pdz_pt_scan: (a repeated copy of {:016X} in this frame)", geo_key);
        }
      }
    }
    // a part in the static scene (marked as such, or a repeat of the batch just taken): not in the per-frame scene
    if (room && !wind && !scan && !repeat_out && g.st_active && (!scan_mark || g.st_last_ok))
    {
      ++g.st_skipped;
      g.wd_frozen += wind_program ? 1u : 0u; // (item 7, the switch off: counted for the log)
      return false;
    }
    // (day) one of Rare's model objects: kept in the static scene already (left out here), or to be taken now
    const uint32_t oi = pt_info & 0xFFFu; // its pool slot + 1
    const uint8_t oepoch = uint8_t(pt_info >> 24);
    bool oscan = false;
    // (Tue 15 Dec, item 7) a wind-moved piece of a model object: never kept either (the switch on)
    const bool wind_keep = REXCVAR_GET(pdz_pt_wind_keep_Fri18Dec);
    bool windy = false;
    if (oi != 0 && oi <= pt::kObjectSlots && g.st_objs.size() == State::kKept)
    {
      State::KeptObject &ko = g.st_objs[oi - 1];
      if (ko.windy && ko.windy_epoch != oepoch)
      {
        ko.windy = false; // (another object has this place now)
      }
      if (wind)
      {
        ko.windy = true;
        ko.windy_epoch = oepoch;
      }
      windy = ko.windy && REXCVAR_GET(pdz_pt_animated_refit_Tue15Dec);
      if (windy)
      {
        ko.live = dev.frame_index();
      }
    }
    if ((!wind || wind_keep) && oi != 0 && oi <= pt::kObjectSlots && pt::StaticLevelOn() && g.st_objs.size() == State::kKept)
    {
      State::KeptObject &ko = g.st_objs[oi - 1];
      if (windy)
      {
        // (all its pieces, the trunk too, come through this frame's capture below; the kept copy is taken once)
        oscan = wind_keep && (pt_info & 0x20000u) != 0 && !ko.batch && oepoch == uint8_t(pt::ObjectEpoch(oi - 1));
      }
      else
      {
      if (ko.batch && ko.epoch == oepoch && (pt_info & 0x30000u) != 0 && ko.keys.count(geo_key) != 0)
      {
        ++g.st_skipped;
        ++g.w_oskip;
        g.wd_frozen += wind_program ? 1u : 0u;
        ko.held = dev.frame_index();
        return false;
      }
      if (ko.batch && ko.epoch == oepoch && (pt_info & 0x30000u) != 0 && ko.epoch == uint8_t(pt::ObjectEpoch(oi - 1)))
      {
        // (Fri 4 Dec, part 4) Rare draws it with other pieces than the ones kept (its other level of detail, a part that
        // broke off): the kept ones go, and it is taken again
        pt::ObjectChanged(oi - 1);
        pt::SetObjectInScene(oi - 1, false);
        ko.leaving = dev.frame_index();
        ++g.w_opieces;
      }
      oscan = (pt_info & 0x20000u) != 0 && !ko.batch && oepoch == uint8_t(pt::ObjectEpoch(oi - 1));
      }
    }
    // (Fri 18 Dec night, item F1) a swaying piece of the level itself: the same, by its geometry key (a piece drawn twice in a frame
    // has two places and one key: left as it was)
    uint32_t lw_slot = 0;
    if (wind && room && oi == 0 && !repeat && geo_key && wind_keep && pt::StaticLevelOn() && g.st_objs.size() == State::kKept &&
        REXCVAR_GET(pdz_pt_level_wind_keep_Fri18Dec))
    {
      auto it = g.lw_at.find(geo_key);
      if (it == g.lw_at.end() && g.lw_at.size() < State::kLevelWind)
      {
        it = g.lw_at.emplace(geo_key, pt::kObjectSlots + uint32_t(g.lw_at.size())).first;
      }
      if (it != g.lw_at.end())
      {
        State::KeptObject &ko = g.st_objs[it->second];
        ko.windy = true;
        ko.windy_epoch = 0;
        ko.live = dev.frame_index();
        lw_slot = ko.batch ? 0u : it->second + 1u;
      }
    }
    // (Sat 19 Dec night, A1: pdz_pt_named_parts_keep_Sat19Dec) a named part inside a room's block: the same
    if (!lw_slot && !wind && !room && !gun && oi == 0 && !repeat && (marks & 0xFFFu) != 0 && (marks & 0xA000u) == 0 && geo_key && pt::FullOn() && pt::StaticLevelOn() &&
        g.st_objs.size() == State::kKept && REXCVAR_GET(pdz_pt_named_parts_keep_Sat19Dec))
    {
      auto it = g.lw_at.find(geo_key);
      if (it == g.lw_at.end() && g.lw_at.size() < State::kLevelWind)
      {
        it = g.lw_at.emplace(geo_key, pt::kObjectSlots + uint32_t(g.lw_at.size())).first;
      }
      if (it != g.lw_at.end())
      {
        State::KeptObject &ko = g.st_objs[it->second];
        ko.windy = true; // (drawn = this frame's copy, not drawn = the kept one)
        ko.windy_epoch = 0;
        ko.named = marks & 0xFFFu;
        ko.named_key = geo_key;
        ko.named_gone = false;
        ko.live = dev.frame_index();
        lw_slot = ko.batch ? 0u : it->second + 1u;
        // (Mon 28 Dec, pdz_pt_named_parts_kept_copy_Mon28Dec) the kept copy stands in this frame too (the scene's build): this frame's
        // copy is not taken, so the part is in the scene once
        if (ko.batch && ko.windy_epoch == ko.epoch && NamedKeptCopyOn_Wed30Dec())
        {
          return false;
        }
      }
    }
    if (!g.begun)
    {
      if (!g.late_pending.empty())
      {
        LateAppend(dev, list); // (part 2) the last frame's late pieces, before the capture buffer is cleared
      }
      Begin(list);
    }
    g.wanted += vertices;
    if (g.vertices + vertices > g.clear_vertices || g.geometry.size() >= kMaxDraws)
    {
      ++g.dropped;
      g.wd_dropped += wind ? 1u : 0u;
      g.st_dropped += scan ? 1 : 0;
      g.st_dropped_frame |= scan;
      if (g.drop_logged < 6 && REXCVAR_GET(pdz_fx_log_Tue01Dec))
      {
        ++g.drop_logged;
        REXLOG_INFO("pdz_fx_rt: draw left out: {} vertices (topology {}, count {}), {} captured of {} cleared, {} draws",
                    vertices, int(topology), count, g.vertices, g.clear_vertices, g.geometry.size());
      }
      return false;
    }
    bool has_uv = false;
    // (Wed 2 Dec) the path tracing's hit texture: the program's mesh-UV interpolator (0 = the lab's first one)
    ID3D12PipelineState *pso = PipelineCache::Get().SoCapturePso(vs, topology_type, strip_cut, ds_format, &has_uv, pt::On() ? uv_interp : 0u);
    if (!pso)
    {
      return false;
    }
    const uint32_t draw = uint32_t(g.geometry.size());
    D3D12_STREAM_OUTPUT_BUFFER_VIEW view{};
    view.BufferLocation = g.so->GetGPUVirtualAddress() + uint64_t(g.vertices) * kSoStride;
    view.SizeInBytes = uint64_t(vertices) * kSoStride;
    view.BufferFilledSizeLocation = g.fill->GetGPUVirtualAddress() + uint64_t(draw) * 8;
    list->Call(DoTarget, &view, sizeof(view));
    list->SetPipelineState(pso);
    if (indexed)
    {
      list->DrawIndexedInstanced(count, 1, 0, base_vertex, 0);
    }
    else
    {
      list->DrawInstanced(count, 1, 0, 0);
    }
    if (draw == 0 && !gun)
    {
      std::memcpy(g.scale, ndc_scale, sizeof(g.scale));
      std::memcpy(g.offset, ndc_offset, sizeof(g.offset));
    }
    DrawRec rec{g.vertices, vertices, {}, {}};
    for (int i = 0; i < 3; ++i)
    {
      rec.scale[i] = ndc_scale[i] != 0.0f ? ndc_scale[i] : 1.0f;
      rec.offset[i] = ndc_offset[i];
    }
    g.recs.push_back(rec);
    // (Sat 19 Dec night, A2: pdz_pt_wind_exact_Sat19Dec) a swaying piece of the level is one mesh for a whole area (the Bridge's palms),
    // so it stands round the camera as the player's body does: its place straight from the clip position as well
    g.rec_object.push_back(gun ? 2 : (oi != 0 || (wind && REXCVAR_GET(pdz_pt_wind_exact_Sat19Dec))) && pt::FullOn() ? 1 : 0);
    g.tags.push_back(gun ? 1 : (pt_info & 0x40000u) ? 2 : 0);
    g.gun_draws += gun ? 1u : 0u;
    g.geometry.push_back(Geometry(g.vertices, vertices));
    if (pt_info & 0x100000u)
    {
      g.geometry.back().Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE; // (day) cut out by alpha: the rays ask its texture
    }
    if (gun)
    {
      g.geometry.back().Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
    }
    if (oi == 0 && pt::SheetPiece(geo_key))
    {
      g.geometry.back().Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE; // (Fri 18 Dec night, item B) the rays ask which side they meet (PtSheetBehind)
    }
    if (wind && pt::ClothSelfOn())
    {
      g.geometry.back().Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE; // (Fri 18 Dec, item C1) the shadow rays ask how far it is (PtCandidateFar)
      g.wind_frame = dev.frame_index();
    }
    if (pt_info & 0x40000u)
    {
      // (day) the player's own body in first person: not opaque, so the rays from the eye (which cull non-opaque
      // geometry) pass through it; every other ray forces opaque
      g.geometry.back().Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
      ++g.w_player;
    }
    // (Sat 5 Dec) testing: what the per-frame part of the scene is made of
    if (REXCVAR_GET(pdz_pt_full_frame_census_Sat05Dec))
    {
      FrameCensus(dev.frame_index(), vs ? vs->hash : 0, vertices / 3, oi != 0, (pt_info & 0x100000u) != 0, marks, room, geo_key);
    }
    g.scan_obj.push_back(oscan ? oi : lw_slot);
    g.scan_epoch.push_back(lw_slot ? uint8_t(0) : oepoch);
    if (oi != 0 && oi <= g.st_objs.size())
    {
      g.st_objs[oi - 1].captured = dev.frame_index();
    }
    g.oscan_count += oscan || lw_slot ? 1u : 0u;
    g.first.push_back(g.vertices);
    g.keys.push_back(geo_key);
    g.slots.push_back(oi != 0 ? (oi | (uint32_t(oepoch) << 16)) : 0u);
    g.scan.push_back(scan ? 1 : 0);
    g.scan_count += scan ? 1 : 0;
    if (scan)
    {
      g.scan_parity = parity;
    }
    if (wind_program && (wind || !pt::StaticLevelOn() || (!room && oi == 0)))
    {
      // (Tue 15 Dec, item 7) a wind-moved piece in this frame's scene as Rare draws it this frame
      ++g.wd_draws;
      ++g.wd_now;
      g.wd_vertices += vertices;
      g.wd_room += room ? 1u : 0u;
      g.wd_repeat += repeat ? 1u : 0u;
      g.wd_object += oi != 0 ? 1u : 0u;
    }
    g.vertices += vertices;
    return true;
  }

  // (Fri 4 Dec, part 4) A draw of the LEVEL into Rare's shadow map, of a piece the traced scene does not hold: Rare keeps
  // pieces for its shadow map only. Taken once a level, when the static scene has stopped growing. True = the capture's
  // pipeline is on the list now.
  bool CaptureCaster(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology, uint32_t topology_type,
                     uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count, int32_t base_vertex, const float *ndc_scale,
                     const float *ndc_offset, uint64_t key, const uint8_t *matrix_be, uint32_t map_w)
  {
    // (Tue 15 Dec, item 7: pdz_pt_animated_refit_Tue15Dec) a piece Rare's DEPTH program moves in the wind: with the switch the
    // main view's draw of it is in the traced scene every frame as drawn, and it is not in the kept scene's keys any more,
    // so it would be taken here once as a shadow-only piece and cast a second shadow that stands still. Refused, as the
    // first of these programs (0A5DA82A) always was (pt::DirectionalCasterProgram)
    if (vs != nullptr && vs->wind_sway && REXCVAR_GET(pdz_pt_animated_refit_Tue15Dec))
    {
      ++g.wd_caster;
      return false;
    }
    const uint64_t frame = dev.frame_index();
    const bool first = g.cast_gen != g.st_gen;
    if (g.cast_frame != frame)
    {
      // a new gathering: the first when the static scene has stopped growing; later ones (Rare draws the pieces near the
      // camera only) at most one a second, when a piece turns up that is not held
      if (!g.st_active || (first && g.st_quiet < 120) || g.cast_frame != ~0ull || g.cast_so || (!first && frame < g.cast_next))
      {
        return false;
      }
      if (!first && g.cast_keys.count(key) != 0)
      {
        return false;
      }
      // (Sat 5 Dec, batch C) emptied once for a generation of the static scene, not at every draw: while every piece
      // Rare drew was one the scene holds, no gathering began, and each such draw emptied and refilled the whole set
      // (thousands of keys, thousands of draws a frame: frames of 235 ms)
      if (first && g.cast_keys_gen != g.st_gen)
      {
        g.cast_keys.clear();
        g.cast_known = 0;
        g.cast_keys_gen = g.st_gen;
      }
      for (size_t k = std::min<size_t>(g.cast_known, g.st_keys.size()); k < g.st_keys.size(); ++k)
      {
        g.cast_keys.insert(g.st_keys[k]);
      }
      g.cast_known = g.st_keys.size();
      if (g.cast_keys.count(key) != 0)
      {
        return false;
      }
      g.cast_cap = first ? kCasterVertices : kCasterVertices / 8;
      g.cast_so = dev.CreateBuffer(uint64_t(g.cast_cap) * kSoStride, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT,
                                   D3D12_RESOURCE_FLAG_NONE, "pdz_pt_full shadow pieces, captured");
      g.cast_fill = dev.CreateBuffer(8ull * kMaxDraws, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_FLAG_NONE,
                                     "pdz_pt_full shadow pieces, filled sizes");
      g.cast_gen = g.st_gen;
      g.cast_next = frame + 120;
      if (!g.cast_so || !g.cast_fill)
      {
        // (one of the two could not be made: neither is kept, or no later gathering could begin)
        for (ID3D12Resource **r : {&g.cast_so, &g.cast_fill})
        {
          if (*r)
          {
            dev.ReleaseLater(*r);
            *r = nullptr;
          }
        }
        return false;
      }
      g.cast_frame = frame;
      g.cast.clear();
      g.cast_vertices = 0;
    }
    const uint32_t vertices = topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST ? count / 3 * 3
                              : topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP && count >= 3 ? (count - 2) * 3 : 0;
    if (!vertices || g.cast_vertices + vertices > g.cast_cap || g.cast.size() >= kMaxDraws || g.cast_keys.count(key) != 0)
    {
      g.cast_refused += vertices && g.cast_keys.count(key) == 0 ? 1u : 0u;
      return false;
    }
    float f[16];
    for (int i = 0; i < 16; ++i)
    {
      uint32_t v;
      std::memcpy(&v, matrix_be + 4 * i, 4);
      v = _byteswap_ulong(v);
      std::memcpy(&f[i], &v, 4);
    }
    const double a = f[0], b = f[1], c = f[2], d = f[4], e = f[5], h = f[6], i2 = f[8], j = f[9], k = f[10];
    const double det = a * (e * k - h * j) - b * (d * k - h * i2) + c * (d * j - e * i2);
    if (f[12] != 0.0f || f[13] != 0.0f || f[14] != 0.0f || std::fabs(f[15] - 1.0f) > 1e-4f || !std::isfinite(det) || std::fabs(det) < 1e-24)
    {
      return false; // (not a directional light's)
    }
    State::CasterPiece p{};
    const double inv[3][3] = {{(e * k - h * j) / det, (c * j - b * k) / det, (b * h - c * e) / det},
                              {(h * i2 - d * k) / det, (a * k - c * i2) / det, (c * d - a * h) / det},
                              {(d * j - e * i2) / det, (b * i2 - a * j) / det, (a * e - b * d) / det}};
    for (int r = 0; r < 3; ++r)
    {
      for (int q = 0; q < 3; ++q)
      {
        p.m[r][q] = float(inv[r][q]);
      }
      p.m[r][3] = float(-(inv[r][0] * f[3] + inv[r][1] * f[7] + inv[r][2] * f[11]));
    }
    {
      // one texel is 2 / width of clip space; its world size along the map's x and y
      const double tx = std::sqrt(inv[0][0] * inv[0][0] + inv[1][0] * inv[1][0] + inv[2][0] * inv[2][0]) * 2.0 / std::max(map_w, 1u);
      const double ty = std::sqrt(inv[0][1] * inv[0][1] + inv[1][1] * inv[1][1] + inv[2][1] * inv[2][1]) * 2.0 / std::max(map_w, 1u);
      p.texel = float(std::max(tx, ty));
      static uint32_t s_said = 0;
      if (s_said < 4 && g.cast.empty())
      {
        ++s_said;
        REXLOG_INFO("pdz_pt_full: Rare's shadow map of the level: {} texels wide, one texel {:.2f} x {:.2f} cm; depth range {:.1f} m",
                    map_w, tx, ty, 0.01 / std::max(std::sqrt(double(f[8]) * f[8] + double(f[9]) * f[9] + double(f[10]) * f[10]), 1e-12));
      }
    }
    bool has_uv = false;
    ID3D12PipelineState *pso = PipelineCache::Get().SoCapturePso(vs, topology_type, strip_cut, ds_format, &has_uv, 0u);
    if (!pso)
    {
      return false;
    }
    D3D12_STREAM_OUTPUT_BUFFER_VIEW view{};
    view.BufferLocation = g.cast_so->GetGPUVirtualAddress() + uint64_t(g.cast_vertices) * kSoStride;
    view.SizeInBytes = uint64_t(vertices) * kSoStride;
    view.BufferFilledSizeLocation = g.cast_fill->GetGPUVirtualAddress() + uint64_t(g.cast.size()) * 8;
    list->Call(DoTarget, &view, sizeof(view));
    list->SetPipelineState(pso);
    if (indexed)
    {
      list->DrawIndexedInstanced(count, 1, 0, base_vertex, 0);
    }
    else
    {
      list->DrawInstanced(count, 1, 0, 0);
    }
    D3D12_STREAM_OUTPUT_BUFFER_VIEW none{};
    list->Call(DoTarget, &none, sizeof(none));
    p.first = g.cast_vertices;
    p.vertices = vertices;
    p.key = key;
    if (REXCVAR_GET(pdz_pt_scene_diff_log_Sat19Dec) != 0)
    {
      REXLOG_INFO("pdz_pt_caster_taken: frame {} key {:016X} tri {} program {:016X} wind {}", dev.frame_index(), key, vertices / 3, vs ? vs->hash : 0ull, vs && vs->wind_sway);
    }
    for (int q = 0; q < 3; ++q)
    {
      p.scale[q] = ndc_scale[q] != 0.0f ? ndc_scale[q] : 1.0f;
      p.offset[q] = ndc_offset[q];
    }
    g.cast.push_back(p);
    g.cast_keys.insert(key);
    g.cast_vertices += vertices;
    return true;
  }

  // (Sat 5 Dec, evening) The traced scene's SECOND per-vertex slot. The scene's vertices come from Rare's surface (G-buffer)
  // draw and keep the one texture coordinate that draw has. Some of Rare's material programs read a gloss map, a reflection
  // mask or a glow map with another coordinate, which only the MATERIAL pass's vertex program puts out. Here that draw is
  // issued once more into a buffer of its own (8 bytes a vertex, the same vertex order as the scene's capture: the same
  // draw arguments), and the piece's place in it is kept by its geometry key. A glow's coordinate may move (Rare slides
  // some): those are taken again every frame; the others once.
  bool CaptureSecond(NativeDevice &dev, RecList *list, const NativeShader *vs, D3D12_PRIMITIVE_TOPOLOGY topology, uint32_t topology_type,
                     uint32_t strip_cut, uint32_t ds_format, bool indexed, uint32_t count, int32_t base_vertex, uint64_t key, uint32_t interp,
                     bool every_frame)
  {
    if (!key || !vs || !pt::FullOn() || !Active(dev) || !g.resources)
    {
      return false;
    }
    const uint64_t frame = dev.frame_index();
    const uint32_t vertices = topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST ? count / 3 * 3
                              : topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP && count >= 3 ? (count - 2) * 3 : 0;
    if (!vertices)
    {
      return false;
    }
    // another level (the static scene's generation): everything is taken afresh. A full buffer is NOT emptied while the
    // level is on (the pieces already held would lose their coordinates for a frame, again and again): later pieces go
    // without, and the log says how many
    if (g.sec_gen != g.st_gen)
    {
      g.sec_map.clear();
      g.sec_used = 0;
      g.sec_gen = g.st_gen;
      g.sec_reset = frame;
      g.sec_full = false;
    }
    const auto it = g.sec_map.find(key);
    const bool have = it != g.sec_map.end() && it->second.vertices == vertices;
    // (a piece taken once is taken again every ten seconds: the game may reuse a mesh's memory for another mesh)
    if (have && it->second.interp == interp && (every_frame ? it->second.frame == frame : frame - it->second.frame < 600))
    {
      return false;
    }
    if (g.sec_frame == frame && g.sec_draws >= kMaxDraws)
    {
      return false;
    }
    if (!have && g.sec_used + vertices > kSecondVertices)
    {
      g.sec_full = true;
      ++g.sec_refused;
      return false;
    }
    bool has = false;
    ID3D12PipelineState *pso = PipelineCache::Get().SoCapturePso(vs, topology_type, strip_cut, ds_format, &has, (interp & 0x1FFu) | 0x80000000u); // (bit 8: its z, w)
    if (!pso)
    {
      return false; // (the vertex program has no such interpolator)
    }
    if (!g.sec)
    {
      if (g.sec_failed)
      {
        return false;
      }
      g.sec_failed = true;
      g.sec = dev.CreateBuffer(uint64_t(kSecondVertices) * 8, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_FLAG_NONE,
                               "pdz_pt_full second coordinates");
      g.sec_fill = dev.CreateBuffer(uint64_t(kMaxDraws) * 8, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_FLAG_NONE,
                                    "pdz_pt_full second coordinates, filled sizes");
      g.sec_srv = dev.AllocStagingSrv();
      if (!g.sec || !g.sec_fill || !g.sec_srv.ptr)
      {
        for (ID3D12Resource **r : {&g.sec, &g.sec_fill})
        {
          if (*r)
          {
            dev.ReleaseLater(*r);
            *r = nullptr;
          }
        }
        REXLOG_WARN("pdz_pt_full: the second-coordinate buffer was not created: gloss / glow maps read by another coordinate stay as before");
        return false;
      }
      D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
      raw.Format = DXGI_FORMAT_R32_TYPELESS;
      raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
      raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
      raw.Buffer.NumElements = UINT(uint64_t(kSecondVertices) * 8 / 4);
      dev.device()->CreateShaderResourceView(g.sec, &raw, g.sec_srv);
      g.sec_state = D3D12_RESOURCE_STATE_STREAM_OUT;
      g.sec_failed = false;
    }
    if (g.sec_frame != frame)
    {
      if (pt::LogOn() && frame - g.sec_said > 600)
      {
        g.sec_said = frame;
        REXLOG_INFO("pdz_pt_full: second coordinates: {} pieces hold one ({} vertices of {}), {} taken since the last line, {} refused "
                    "(no room); {} draws in the last frame that took any",
                    g.sec_map.size(), g.sec_used, kSecondVertices, g.sec_taken, g.sec_refused, g.sec_draws);
        g.sec_taken = g.sec_refused = 0;
      }
      g.sec_frame = frame;
      g.sec_draws = 0;
      // the filled sizes start at zero (stream output appends behind them)
      D3D12_RESOURCE_BARRIER b = Tr(g.sec_fill, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_DEST);
      list->ResourceBarrier(1, &b);
      CopyArgs c{g.sec_fill, g.zero, uint64_t(kMaxDraws) * 8};
      list->Call(DoCopy, &c, sizeof(c));
      b = Tr(g.sec_fill, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
      list->ResourceBarrier(1, &b);
    }
    if (g.sec_state != D3D12_RESOURCE_STATE_STREAM_OUT)
    {
      D3D12_RESOURCE_BARRIER b = Tr(g.sec, g.sec_state, D3D12_RESOURCE_STATE_STREAM_OUT);
      list->ResourceBarrier(1, &b);
      g.sec_state = D3D12_RESOURCE_STATE_STREAM_OUT;
    }
    const uint32_t first = have ? it->second.first : g.sec_used;
    D3D12_STREAM_OUTPUT_BUFFER_VIEW view{};
    view.BufferLocation = g.sec->GetGPUVirtualAddress() + uint64_t(first) * 8;
    view.SizeInBytes = uint64_t(vertices) * 8;
    view.BufferFilledSizeLocation = g.sec_fill->GetGPUVirtualAddress() + uint64_t(g.sec_draws) * 8;
    list->Call(DoTarget, &view, sizeof(view));
    list->SetPipelineState(pso);
    if (indexed)
    {
      list->DrawIndexedInstanced(count, 1, 0, base_vertex, 0);
    }
    else
    {
      list->DrawInstanced(count, 1, 0, 0);
    }
    D3D12_STREAM_OUTPUT_BUFFER_VIEW none{};
    list->Call(DoTarget, &none, sizeof(none));
    if (!have)
    {
      g.sec_used += vertices;
    }
    g.sec_map[key] = State::SecondPiece{first, vertices, frame, interp};
    ++g.sec_draws;
    ++g.sec_taken;
    return true;
  }

  // Has this frame's traced scene been built already? (a draw after it is not one of the scene's own pieces)
  bool SceneBuilt() { return g.built; }

  // The place of a piece's second coordinates (its first vertex + 1), 0 = none held.
  uint32_t SecondBase(uint64_t key)
  {
    if (!g.sec || g.sec_map.empty())
    {
      return 0;
    }
    const auto it = g.sec_map.find(key);
    return it != g.sec_map.end() ? it->second.first + 1u : 0u;
  }

  // (Thu 3 Dec, day) Rare's world-to-view matrix of the frame about to be built (and, kept, the last frame's).
  void SetView(NativeDevice &dev, const pt::ViewMatrix &v)
  {
    const uint64_t frame = dev.frame_index();
    if (g.view_frame == frame)
    {
      return;
    }
    g.pview = g.view_frame != ~0ull && frame - g.view_frame == 1 && g.view.have ? g.view : v;
    g.view = v;
    g.view_frame = frame;
    if (!g.held_cards.empty())
    {
      std::vector<State::LatePiece> take = std::move(g.held_cards);
      g.held_cards.clear();
      if (g.held_frame == frame && dev.list() && v.have && !g.built)
      {
        LateAppendPass(dev, dev.list(), std::move(take), true, true);
      }
    }
    if (pdz::motion::Active() && v.have && g.gun_lock_frame == frame)
    {
      float off = 0.0f, turn = 0.0f;
      for (int i = 0; i < 9; ++i) turn = std::max(turn, std::fabs(v.rot[i] - g.gun_lock_view.rot[i]));
      for (int i = 0; i < 3; ++i) off = std::max(off, std::fabs(v.pos[i] - g.gun_lock_view.pos[i]));
      REXLOG_INFO("pdz_motion_lock: frame {}: the camera the gun's glass was laid in with is this frame's to {:.5f} (rotation) {:.3f} cm", frame, turn, off);
    }
    // (Mon 14 Dec, Part 1, testing: pdz_test_motion_Mon14Dec) how far the camera turned / moved since the last frame: a piece
    // fixed to the camera (the first-person gun, its glass) that is laid into this frame's scene from the last frame's draws is
    // off by this much
    if (pdz::motion::Active() && g.pview.have && v.have)
    {
      double tr = 0.0;
      for (int i = 0; i < 3; ++i)
      {
        for (int j = 0; j < 3; ++j)
        {
          tr += double(v.rot[3 * i + j]) * double(g.pview.rot[3 * i + j]);
        }
      }
      const double ang = std::acos(std::clamp((tr - 1.0) * 0.5, -1.0, 1.0)) * 57.29577951308232;
      // the eye in world space: -R^T t (rows of rot are the view axes)
      double eye[2][3] = {};
      const pt::ViewMatrix *vm[2] = {&v, &g.pview};
      for (int k = 0; k < 2; ++k)
      {
        for (int j = 0; j < 3; ++j)
        {
          eye[k][j] = -(double(vm[k]->rot[j]) * vm[k]->pos[0] + double(vm[k]->rot[3 + j]) * vm[k]->pos[1] + double(vm[k]->rot[6 + j]) * vm[k]->pos[2]);
        }
      }
      const double moved = std::sqrt((eye[0][0] - eye[1][0]) * (eye[0][0] - eye[1][0]) + (eye[0][1] - eye[1][1]) * (eye[0][1] - eye[1][1]) +
                                     (eye[0][2] - eye[1][2]) * (eye[0][2] - eye[1][2]));
      REXLOG_INFO("pdz_motion_view: frame {} motion {} {}: the camera turned {:.3f} deg and moved {:.2f} cm since the last frame (eye {:.1f} {:.1f} {:.1f}); "
                  "late pieces waiting for this frame's scene: {}",
                  frame, pdz::motion::Tag(), pdz::motion::Frame(), ang, moved, eye[0][0], eye[0][1], eye[0][2], g.late_pending.size());
    }
  }

  namespace
  {
    bool EnsureStatic(NativeDevice &dev)
    {
      if (!g.world_tried)
      {
        g.world_tried = true;
        if (CompileDxil(kToWorld, g.cs_world, "to-world conversion"))
        {
          D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
          d.pRootSignature = g.root_cs;
          d.CS = {g.cs_world.data(), g.cs_world.size()};
          if (FAILED(dev.device()->CreateComputePipelineState(&d, IID_PPV_ARGS(&g.pso_world))))
          {
            g.pso_world = nullptr;
          }
        }
        g.svtx = dev.CreateBuffer(kStaticBytes, D3D12_HEAP_TYPE_DEFAULT, // (Wed 9 Dec, TRACK B: + the normals)
                                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                  "pdz_pt_full static level vertices");
        g.svtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        g.svtx_srv = dev.AllocStagingSrv();
        g.svtx_uav = dev.AllocStagingSrv();
        if (g.svtx && g.svtx_srv.ptr && g.svtx_uav.ptr)
        {
          D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
          raw.Format = DXGI_FORMAT_R32_TYPELESS;
          raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
          raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
          raw.Buffer.NumElements = UINT(kStaticBytes / 4);
          dev.device()->CreateShaderResourceView(g.svtx, &raw, g.svtx_srv);
          D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
          uav.Format = DXGI_FORMAT_R32_TYPELESS;
          uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
          uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
          uav.Buffer.NumElements = UINT(kStaticBytes / 4);
          dev.device()->CreateUnorderedAccessView(g.svtx, nullptr, &uav, g.svtx_uav);
        }
        if (!g.pso_world || !g.svtx || !g.svtx_srv.ptr || !g.svtx_uav.ptr)
        {
          REXLOG_WARN("pdz_pt_full: static level scene: its pass or buffer was not made: the scene stays per frame");
        }
      }
      return g.pso_world && g.svtx && g.svtx_srv.ptr && g.svtx_uav.ptr;
    }

    // This frame's marked draws (rooms of the batch) into the static scene: their vertices to world space, a
    // bottom-level structure of their own. Called after the frame's conversion (the capture is readable).
    void StaticAppend(NativeDevice &dev, RecList *list, const float c0[4])
    {
      const auto t0 = std::chrono::steady_clock::now();
      g.st_quiet = 0;
      if (g.st_batches.empty())
      {
        g.st_t0 = t0;
      }
      uint32_t total = 0, n = 0;
      for (size_t i = 0; i < g.scan.size(); ++i)
      {
        if (g.scan[i])
        {
          total += g.geometry[i].Triangles.VertexCount;
          ++n;
        }
      }
      static uint32_t s_warned = 0;
      ++g.w_append;
      if (!g.view.have)
      {
        ++g.w_noview;
        return; // (no camera matrix this frame: the batch is marked again next frame)
      }
      const auto taken = [&]() {
        g.st_parity = g.scan_parity;
        g.st_batch = g.view.batch;
        g.st_last_ok = true;
        pt::StaticBatchTaken();
      };
      // (a frame that dropped marked draws for want of room in the capture is not a whole batch: wait for a full one,
      // unless it keeps happening)
      static uint32_t s_partial = 0;
      if (g.st_dropped_frame && ++s_partial < 30)
      {
        return;
      }
      s_partial = 0;
      if (!EnsureStatic(dev) || g.st_vertices + uint64_t(total) > kStaticMaxVertices ||
          g.st_first.size() + n > kStaticMaxGeos || g.st_batches.size() + 2 >= kMaxInstances)
      {
        pt::SetStaticFull(); // (not confirmed: the game side stops marking; these parts stay in the per-frame scene)
        ++g.st_failed;
        if (s_warned++ < 6)
        {
          REXLOG_WARN("pdz_pt_full: static level scene: a batch of {} draws ({} vertices) not taken (view matrix {}, {} of {} "
                      "vertices used, {} geometries, {} batches)",
                      n, total, g.view.have, g.st_vertices, kStaticMaxVertices, g.st_first.size(), g.st_batches.size());
        }
        return;
      }
      Descriptor srv = dev.AllocSrv(8), uav = dev.AllocSrv(1);
      if (!srv.cpu.ptr || !uav.cpu.ptr)
      {
        return;
      }
      taken();
      if (g.st_logged++ < 4)
      {
        REXLOG_INFO("pdz_pt_full: static level scene: batch {}: {} draws, {} triangles", g.st_batches.size() + 1, n, total / 3);
      }
      const uint32_t inc = dev.srv_descriptor_size();
      for (uint32_t i = 0; i < 8; ++i)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv.cpu;
        h.ptr += inc * i;
        dev.CopySrv(h, i == 0 ? g.so_srv : g.null_srv);
      }
      dev.CopySrv(uav.cpu, g.svtx_uav);
      if (g.svtx_state != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.svtx, g.svtx_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &b);
        g.svtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      }
      WorldConstants k{};
      std::memcpy(k.c0, c0, sizeof(k.c0));
      // view (the lab's x sign already undone by the pass: it writes Rare's x) -> world: R^T (v - t)
      for (int r = 0; r < 3; ++r)
      {
        for (int c = 0; c < 3; ++c)
        {
          k.m[r][c] = g.view.rot[3 * c + r];
        }
        k.m[r][3] = -(g.view.rot[r] * g.view.pos[0] + g.view.rot[3 + r] * g.view.pos[1] + g.view.rot[6 + r] * g.view.pos[2]);
      }
      k.x_sign = REXCVAR_GET(pdz_test_pt_w_depth_Sun13Dec) ? 2.0f : 1.0f; // Rare's own x (the matrix is Rare's)
      dev.ListStateChanged();
      list->SetPipelineState(g.pso_world);
      list->SetComputeRootSignature(g.root_cs);
      list->SetComputeRootDescriptorTable(1, srv.gpu);
      list->SetComputeRootDescriptorTable(2, uav.gpu);
      auto batch = std::make_unique<State::StaticBatch>();
      batch->first_geo = uint32_t(g.st_first.size());
      batch->mask = 0xFB; // (Fri 4 Dec, part 4) no glass in it (glass is gathered each frame, with the glow cards): the glass pass's ray (4) passes by
      batch->geometry.reserve(n);
      for (size_t i = 0; i < g.scan.size(); ++i)
      {
        if (!g.scan[i])
        {
          continue;
        }
        const DrawRec &rec = g.recs[i];
        k.src = rec.first;
        k.dst = g.st_vertices;
        k.count = rec.vertices;
        for (int a = 0; a < 3; ++a)
        {
          k.scale[a] = rec.scale[a];
          k.offset[a] = rec.offset[a];
        }
        ConvertConstants root{};
        std::memcpy(&root, &k, sizeof(k));
        list->SetComputeRoot32BitConstants(0, sizeof(root) / 4, &root, 0);
        list->Dispatch((rec.vertices + 255) / 256, 1, 1);
        D3D12_RAYTRACING_GEOMETRY_DESC d{};
        d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        d.Flags = g.geometry[i].Flags; // (day) a cut-out geometry stays one in the static scene
        d.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        d.Triangles.VertexCount = rec.vertices;
        d.Triangles.VertexBuffer.StartAddress = g.svtx->GetGPUVirtualAddress() + uint64_t(g.st_vertices) * kStaticStride;
        d.Triangles.VertexBuffer.StrideInBytes = kStaticStride;
        batch->geometry.push_back(d);
        g.st_first.push_back(g.st_vertices);
        g.st_keys.push_back(g.keys[i]);
        g.st_slots.push_back(i < g.slots.size() ? g.slots[i] : 0u);
        g.st_vertices += rec.vertices;
      }
      D3D12_RESOURCE_BARRIER u = Uav(g.svtx);
      list->ResourceBarrier(1, &u);
      const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      D3D12_RESOURCE_BARRIER b = Tr(g.svtx, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
      list->ResourceBarrier(1, &b);
      g.svtx_state = read;
      // its bottom-level structure
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
      in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
      in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
      in.NumDescs = uint32_t(batch->geometry.size());
      in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
      in.pGeometryDescs = batch->geometry.data();
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need{};
      g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &need);
      bool ok = need.ResultDataMaxSizeInBytes != 0;
      if (ok && need.ScratchDataSizeInBytes > g.st_scratch_bytes)
      {
        if (g.st_scratch)
        {
          dev.ReleaseLater(g.st_scratch);
        }
        g.st_scratch_bytes = std::max<uint64_t>(need.ScratchDataSizeInBytes * 3 / 2, 64ull << 20);
        g.st_scratch = dev.CreateBuffer(g.st_scratch_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full static scratch");
        if (!g.st_scratch)
        {
          g.st_scratch_bytes = 0;
          ok = false;
        }
      }
      if (ok)
      {
        batch->blas_bytes = (need.ResultDataMaxSizeInBytes + 0xFFFFull) & ~0xFFFFull;
        batch->blas = dev.CreateBuffer(batch->blas_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full static bottom level");
        ok = batch->blas != nullptr;
      }
      if (!ok)
      {
        // (the vertices stay where they are; the batch's geometries are dropped from the tables; its parts were
        // confirmed above, so its repeats must stay in the per-frame scene)
        g.st_first.resize(batch->first_geo);
        g.st_keys.resize(batch->first_geo);
        g.st_slots.resize(std::min<size_t>(g.st_slots.size(), batch->first_geo));
        g.st_last_ok = false;
        pt::SetStaticFull();
        ++g.st_failed;
        return;
      }
      g.st_blas_total += batch->blas_bytes;
      StaticBuildArgs a{batch->geometry.data(), uint32_t(batch->geometry.size()), batch->blas->GetGPUVirtualAddress(),
                        g.st_scratch->GetGPUVirtualAddress(), batch->blas, g.st_scratch};
      list->Call(DoBuildStatic, &a, sizeof(a));
      g.st_batches.push_back(std::move(batch));
      g.st_cpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    // (Fri 4 Dec, part 4) The pieces gathered by CaptureCaster: to world space, and a structure of their own that only the
    // directional light's shadow rays meet.
    void CasterAppend(NativeDevice &dev, RecList *list)
    {
      g.cast_frame = ~0ull;
      uint32_t total = 0;
      for (const State::CasterPiece &p : g.cast)
      {
        total += p.vertices;
      }
      const auto finish = [&]() {
        for (ID3D12Resource **r : {&g.cast_so, &g.cast_fill})
        {
          if (*r)
          {
            dev.ReleaseLater(*r);
            *r = nullptr;
          }
        }
        g.cast.clear();
      };
      if (g.cast.empty() || !EnsureStatic(dev) || g.st_vertices + uint64_t(total) > kStaticMaxVertices ||
          g.st_first.size() + g.cast.size() > kStaticMaxGeos || g.st_batches.size() + 2 >= kMaxInstances)
      {
        REXLOG_INFO("pdz_pt_full: shadow-only pieces of the level: {} ({} triangles) not added", g.cast.size(), total / 3);
        finish();
        return;
      }
      Descriptor srv = dev.AllocSrv(8), uav = dev.AllocSrv(1);
      if (!srv.cpu.ptr || !uav.cpu.ptr)
      {
        finish();
        return;
      }
      const uint32_t inc = dev.srv_descriptor_size();
      for (uint32_t i = 0; i < 8; ++i)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv.cpu;
        h.ptr += inc * i;
        dev.CopySrv(h, g.null_srv);
      }
      D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
      raw.Format = DXGI_FORMAT_R32_TYPELESS;
      raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
      raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
      raw.Buffer.NumElements = UINT(uint64_t(g.cast_cap) * kSoStride / 4);
      dev.device()->CreateShaderResourceView(g.cast_so, &raw, srv.cpu);
      dev.CopySrv(uav.cpu, g.svtx_uav);
      const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.cast_so, D3D12_RESOURCE_STATE_STREAM_OUT, read);
        list->ResourceBarrier(1, &b);
      }
      if (g.svtx_state != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.svtx, g.svtx_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &b);
        g.svtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      }
      dev.ListStateChanged();
      list->SetPipelineState(g.pso_world);
      list->SetComputeRootSignature(g.root_cs);
      list->SetComputeRootDescriptorTable(1, srv.gpu);
      list->SetComputeRootDescriptorTable(2, uav.gpu);
      auto batch = std::make_unique<State::StaticBatch>();
      batch->mask = 0x02;
      batch->first_geo = uint32_t(g.st_first.size());
      batch->geometry.reserve(g.cast.size());
      for (const State::CasterPiece &p : g.cast)
      {
        WorldConstants k{};
        std::memcpy(k.m, p.m, sizeof(k.m));
        k.src = p.first;
        k.dst = g.st_vertices;
        k.count = p.vertices;
        k.x_sign = 0.0f;
        for (int a = 0; a < 3; ++a)
        {
          k.scale[a] = p.scale[a];
          k.offset[a] = p.offset[a];
        }
        ConvertConstants root{};
        std::memcpy(&root, &k, sizeof(k));
        list->SetComputeRoot32BitConstants(0, sizeof(root) / 4, &root, 0);
        list->Dispatch((p.vertices + 255) / 256, 1, 1);
        D3D12_RAYTRACING_GEOMETRY_DESC d{};
        d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        d.Flags = pt::CasterTexels() > 0 ? D3D12_RAYTRACING_GEOMETRY_FLAG_NONE : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE; // (Sat 5 Dec) the ray asks how far it is (PtCandidateFar)
        d.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        d.Triangles.VertexCount = p.vertices;
        d.Triangles.VertexBuffer.StartAddress = g.svtx->GetGPUVirtualAddress() + uint64_t(g.st_vertices) * kStaticStride;
        d.Triangles.VertexBuffer.StrideInBytes = kStaticStride;
        batch->geometry.push_back(d);
        g.st_first.push_back(g.st_vertices);
        g.st_keys.push_back(p.key ^ 0x5AD0Full);
        g.st_slots.push_back(0u);
        g.cast_near[p.key ^ 0x5AD0Full] = float(pt::CasterTexels()) * p.texel;
        g.st_vertices += p.vertices;
      }
      D3D12_RESOURCE_BARRIER u = Uav(g.svtx);
      list->ResourceBarrier(1, &u);
      D3D12_RESOURCE_BARRIER b = Tr(g.svtx, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
      list->ResourceBarrier(1, &b);
      g.svtx_state = read;
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
      in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
      in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
      in.NumDescs = uint32_t(batch->geometry.size());
      in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
      in.pGeometryDescs = batch->geometry.data();
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need{};
      g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &need);
      bool ok = need.ResultDataMaxSizeInBytes != 0;
      if (ok && need.ScratchDataSizeInBytes > g.st_scratch_bytes)
      {
        if (g.st_scratch)
        {
          dev.ReleaseLater(g.st_scratch);
        }
        g.st_scratch_bytes = std::max<uint64_t>(need.ScratchDataSizeInBytes * 3 / 2, 64ull << 20);
        g.st_scratch = dev.CreateBuffer(g.st_scratch_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full static scratch");
        if (!g.st_scratch)
        {
          g.st_scratch_bytes = 0;
          ok = false;
        }
      }
      if (ok)
      {
        batch->blas_bytes = (need.ResultDataMaxSizeInBytes + 0xFFFFull) & ~0xFFFFull;
        batch->blas = dev.CreateBuffer(batch->blas_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full shadow-only pieces");
        ok = batch->blas != nullptr;
      }
      if (g.cast_logged++ < 12)
      REXLOG_INFO("pdz_pt_full: shadow-only pieces of the level: {} ({} triangles, {} refused) {}", g.cast.size(), total / 3, g.cast_refused,
                  ok ? "in the traced scene, for the directional light's shadows" : "not added: no memory");
      finish();
      if (!ok)
      {
        g.st_first.resize(batch->first_geo);
        g.st_keys.resize(batch->first_geo);
        g.st_slots.resize(std::min<size_t>(g.st_slots.size(), batch->first_geo));
        return;
      }
      g.st_blas_total += batch->blas_bytes;
      StaticBuildArgs a{batch->geometry.data(), uint32_t(batch->geometry.size()), batch->blas->GetGPUVirtualAddress(),
                        g.st_scratch->GetGPUVirtualAddress(), batch->blas, g.st_scratch};
      list->Call(DoBuildStatic, &a, sizeof(a));
      g.st_batches.push_back(std::move(batch));
    }
    // (day) This frame's marked OBJECTS (Rare's model instances that have not moved for a while) into the static
    // scene: each its own bottom-level structure, so it can be dropped alone when it moves. A few a frame.
    void StaticAppendObjects(NativeDevice &dev, RecList *list, const float c0[4])
    {
      const auto t0 = std::chrono::steady_clock::now();
      if (!g.view.have || !EnsureStatic(dev))
      {
        return;
      }
      // the objects of this frame, in the order met; at most 48 objects and 900,000 vertices a frame
      struct Group
      {
        uint32_t oi = 0;
        uint8_t epoch = 0;
        std::vector<uint32_t> geos;
        uint32_t vertices = 0;
      };
      std::vector<Group> groups;
      {
        std::unordered_map<uint32_t, size_t> at;
        uint32_t total = 0;
        for (uint32_t i = 0; i < g.scan_obj.size(); ++i)
        {
          const uint32_t oi = g.scan_obj[i];
          if (!oi)
          {
            continue;
          }
          auto it = at.find(oi);
          if (it == at.end())
          {
            if (groups.size() >= (oi > pt::kObjectSlots ? 256u : 48u) || total > 900'000u) // (the level's own small parts: a batch of rooms brings many)
            {
              continue;
            }
            it = at.emplace(oi, groups.size()).first;
            groups.push_back(Group{oi, g.scan_epoch[i], {}, 0});
          }
          Group &gr = groups[it->second];
          gr.geos.push_back(i);
          gr.vertices += g.geometry[i].Triangles.VertexCount;
          total += g.geometry[i].Triangles.VertexCount;
        }
      }
      if (groups.empty())
      {
        return;
      }
      Descriptor srv = dev.AllocSrv(8), uav = dev.AllocSrv(1);
      if (!srv.cpu.ptr || !uav.cpu.ptr)
      {
        return;
      }
      const uint32_t inc = dev.srv_descriptor_size();
      for (uint32_t i = 0; i < 8; ++i)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv.cpu;
        h.ptr += inc * i;
        dev.CopySrv(h, i == 0 ? g.so_srv : g.null_srv);
      }
      dev.CopySrv(uav.cpu, g.svtx_uav);
      if (g.svtx_state != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.svtx, g.svtx_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &b);
        g.svtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      }
      WorldConstants k{};
      std::memcpy(k.c0, c0, sizeof(k.c0));
      for (int r = 0; r < 3; ++r)
      {
        for (int c = 0; c < 3; ++c)
        {
          k.m[r][c] = g.view.rot[3 * c + r];
        }
        k.m[r][3] = -(g.view.rot[r] * g.view.pos[0] + g.view.rot[3 + r] * g.view.pos[1] + g.view.rot[6 + r] * g.view.pos[2]);
      }
      k.x_sign = 1.0f;
      dev.ListStateChanged();
      list->SetPipelineState(g.pso_world);
      list->SetComputeRootSignature(g.root_cs);
      list->SetComputeRootDescriptorTable(1, srv.gpu);
      list->SetComputeRootDescriptorTable(2, uav.gpu);
      // 1. every object's vertices to world space
      std::vector<std::unique_ptr<State::StaticBatch>> made;
      std::vector<const Group *> made_of;
      for (const Group &gr : groups)
      {
        size_t place = g.st_free.size();
        for (size_t f = 0; f < g.st_free.size() && place == g.st_free.size(); ++f)
        {
          const std::vector<uint32_t> &c = g.st_free[f].counts;
          bool same = c.size() == gr.geos.size();
          for (size_t i = 0; same && i < c.size(); ++i)
          {
            same = c[i] == g.recs[gr.geos[i]].vertices;
          }
          place = same ? f : place;
        }
        if (place < g.st_free.size())
        {
          // (the frames before this one are through with the old triangles when the queue gets here)
          auto batch = std::make_unique<State::StaticBatch>();
          batch->first_geo = g.st_free[place].first_geo;
          batch->geometry.reserve(gr.geos.size());
          uint32_t at = g.st_free[place].first_vertex, geo = batch->first_geo;
          for (const uint32_t i : gr.geos)
          {
            const DrawRec &rec = g.recs[i];
            k.src = rec.first;
            k.dst = at;
            k.count = rec.vertices;
            for (int a = 0; a < 3; ++a)
            {
              k.scale[a] = rec.scale[a];
              k.offset[a] = rec.offset[a];
            }
            ConvertConstants root{};
            std::memcpy(&root, &k, sizeof(k));
            list->SetComputeRoot32BitConstants(0, sizeof(root) / 4, &root, 0);
            list->Dispatch((rec.vertices + 255) / 256, 1, 1);
            D3D12_RAYTRACING_GEOMETRY_DESC d{};
            d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            d.Flags = g.geometry[i].Flags;
            d.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            d.Triangles.VertexCount = rec.vertices;
            d.Triangles.VertexBuffer.StartAddress = g.svtx->GetGPUVirtualAddress() + uint64_t(at) * kStaticStride;
            d.Triangles.VertexBuffer.StrideInBytes = kStaticStride;
            batch->geometry.push_back(d);
            g.st_first[geo] = at;
            g.st_keys[geo] = g.keys[i];
            if (geo < g.st_slots.size())
            {
              g.st_slots[geo] = i < g.slots.size() ? g.slots[i] : 0u;
            }
            at += rec.vertices;
            ++geo;
          }
          g.st_free.erase(g.st_free.begin() + ptrdiff_t(place));
          made.push_back(std::move(batch));
          made_of.push_back(&gr);
          continue;
        }
        if (g.st_vertices + uint64_t(gr.vertices) > kStaticMaxVertices || g.st_first.size() + gr.geos.size() > kStaticMaxGeos ||
            g.st_batches.size() + g.st_obj_count + made.size() + 3 >= kMaxInstances)
        {
          pt::SetStaticFull();
          ++g.st_failed;
          break;
        }
        auto batch = std::make_unique<State::StaticBatch>();
        batch->first_geo = uint32_t(g.st_first.size());
        batch->geometry.reserve(gr.geos.size());
        for (const uint32_t i : gr.geos)
        {
          const DrawRec &rec = g.recs[i];
          k.src = rec.first;
          k.dst = g.st_vertices;
          k.count = rec.vertices;
          for (int a = 0; a < 3; ++a)
          {
            k.scale[a] = rec.scale[a];
            k.offset[a] = rec.offset[a];
          }
          ConvertConstants root{};
          std::memcpy(&root, &k, sizeof(k));
          list->SetComputeRoot32BitConstants(0, sizeof(root) / 4, &root, 0);
          list->Dispatch((rec.vertices + 255) / 256, 1, 1);
          D3D12_RAYTRACING_GEOMETRY_DESC d{};
          d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
          d.Flags = g.geometry[i].Flags; // (day) a cut-out geometry stays one in the static scene
          d.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
          d.Triangles.VertexCount = rec.vertices;
          d.Triangles.VertexBuffer.StartAddress = g.svtx->GetGPUVirtualAddress() + uint64_t(g.st_vertices) * kStaticStride;
          d.Triangles.VertexBuffer.StrideInBytes = kStaticStride;
          batch->geometry.push_back(d);
          g.st_first.push_back(g.st_vertices);
          g.st_keys.push_back(g.keys[i]);
          g.st_slots.push_back(i < g.slots.size() ? g.slots[i] : 0u);
          g.st_vertices += rec.vertices;
        }
        made.push_back(std::move(batch));
        made_of.push_back(&gr);
      }
      D3D12_RESOURCE_BARRIER u = Uav(g.svtx);
      list->ResourceBarrier(1, &u);
      const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      D3D12_RESOURCE_BARRIER b = Tr(g.svtx, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
      list->ResourceBarrier(1, &b);
      g.svtx_state = read;
      // 2. their structures: the sizes first (one scratch for all, used one after another)
      std::vector<uint64_t> sizes(made.size(), 0);
      uint64_t scratch = 0;
      for (size_t n = 0; n < made.size(); ++n)
      {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        in.NumDescs = uint32_t(made[n]->geometry.size());
        in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        in.pGeometryDescs = made[n]->geometry.data();
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need{};
        g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &need);
        sizes[n] = need.ResultDataMaxSizeInBytes;
        scratch = std::max(scratch, need.ScratchDataSizeInBytes);
      }
      if (scratch > g.st_scratch_bytes)
      {
        if (g.st_scratch)
        {
          dev.ReleaseLater(g.st_scratch);
        }
        g.st_scratch_bytes = std::max<uint64_t>(scratch * 3 / 2, 64ull << 20);
        g.st_scratch = dev.CreateBuffer(g.st_scratch_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full static scratch");
        if (!g.st_scratch)
        {
          g.st_scratch_bytes = 0;
        }
      }
      for (size_t n = 0; n < made.size(); ++n)
      {
        const uint32_t slot = made_of[n]->oi - 1;
        if (!sizes[n] || !g.st_scratch || g.st_objs[slot].batch)
        {
          ++g.st_failed;
          continue; // (its vertices and table entries stay unused)
        }
        made[n]->blas_bytes = (sizes[n] + 0xFFFFull) & ~0xFFFFull;
        made[n]->blas = dev.CreateBuffer(made[n]->blas_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full static object");
        if (!made[n]->blas)
        {
          pt::SetStaticFull();
          ++g.st_failed;
          continue;
        }
        g.st_blas_total += made[n]->blas_bytes;
        StaticBuildArgs a{made[n]->geometry.data(), uint32_t(made[n]->geometry.size()), made[n]->blas->GetGPUVirtualAddress(),
                          g.st_scratch->GetGPUVirtualAddress(), made[n]->blas, g.st_scratch};
        list->Call(DoBuildStatic, &a, sizeof(a));
        g.st_objs[slot].batch = std::move(made[n]);
        g.st_objs[slot].epoch = made_of[n]->epoch;
        g.st_objs[slot].leaving = 0;
        g.st_objs[slot].keys.clear();
        for (uint32_t gi : made_of[n]->geos)
        {
          if (gi < g.keys.size())
          {
            g.st_objs[slot].keys.insert(g.keys[gi]);
          }
        }
        ++g.st_obj_count;
        ++g.w_otaken;
        pt::SetObjectInScene(slot, true);
      }
      if (g.st_batches.empty() && g.st_obj_count == g.w_otaken)
      {
        g.st_t0 = t0;
      }
      g.st_quiet = 0;
      g.st_cpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
  } // namespace

  namespace
  {
    // (part 2) The last frame's late pieces (Rare's water) into the static scene: world space with the last frame's view
    // matrix (g.view still holds it: this runs at a frame's first capture), one bottom-level structure, not opaque.
    bool HoldCards(NativeDevice &dev, RecList *list, const std::vector<State::LatePiece> &cards);
    void LateAppendImpl(NativeDevice &dev, RecList *list)
    {
      std::vector<State::LatePiece> all = std::move(g.late_pending), fixed, cards;
      if (pt::LogOn())
      {
        static uint64_t s_said = 0;
        if (g.frame >= s_said + 600 || g.frame < s_said)
        {
          s_said = g.frame;
          REXLOG_INFO("pdz_pt_full: panes and cards after the scene build, since the last line: {} asked, {} taken, {} the same piece twice in a frame, {} over "
                      "the late cap, {} no room, {} dropped at the piece / vertex cap, {} times not appended; waiting now {}",
                      g_pane_stat[0], g_pane_stat[1], g_pane_stat[2], g_pane_stat[3], g_pane_stat[4], g_pane_stat[5], g_pane_stat[6], all.size());
          std::memset(g_pane_stat, 0, sizeof(g_pane_stat));
        }
      }
      g.late_pending.clear();
      uint32_t card_vertices = 0;
      for (const State::LatePiece &lp : all)
      {
        if (!lp.card)
        {
          fixed.push_back(lp);
        }
        else if (cards.size() < State::kCardGeos && card_vertices + lp.vertices <= State::kCardVertices)
        {
          cards.push_back(lp);
          card_vertices += lp.vertices;
        }
        else
        {
          ++g_pane_stat[5];
        }
      }
      if (!fixed.empty())
      {
        LateAppendPass(dev, list, std::move(fixed), false);
      }
      if (!cards.empty() && g.st_active && g.svtx)
      {
        if (g.card_geo0 == 0xFFFFFFFFu && g.st_vertices + uint64_t(State::kCardVertices) * 2 <= kStaticMaxVertices &&
            g.st_first.size() + State::kCardGeos * 2 <= kStaticMaxGeos)
        {
          g.card_geo0 = uint32_t(g.st_first.size());
          g.card_vtx0 = g.st_vertices;
          for (uint32_t i = 0; i < State::kCardGeos; ++i)
          {
            g.st_first.push_back(g.card_vtx0);
            g.st_keys.push_back(0);
            g.st_slots.push_back(0u);
          }
          g.st_vertices += State::kCardVertices;
        }
        if (g.card_geo0 != 0xFFFFFFFFu && !HoldCards(dev, list, cards))
        {
          LateAppendPass(dev, list, std::move(cards), true);
        }
      }
    }
    // (Wed 16 Dec, 3.1) the held gun's glass is among them: keep them until this frame's camera is known (HeldAppend, from SetView)
    bool HoldCards(NativeDevice &dev, RecList *list, const std::vector<State::LatePiece> &cards)
    {
      g.held_cards.clear();
      if (!pt::FirstPersonLockOn() || std::none_of(cards.begin(), cards.end(), [](const State::LatePiece &p) { return p.gun; }))
      {
        return false;
      }
      if (!g.held_so)
      {
        const uint64_t bytes = uint64_t(State::kCardVertices) * kSoStride;
        g.held_so = dev.CreateBuffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt_full held panes");
        g.held_srv = g.held_so ? dev.AllocStagingSrv() : D3D12_CPU_DESCRIPTOR_HANDLE{};
        if (!g.held_so || !g.held_srv.ptr)
        {
          return false;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
        raw.Format = DXGI_FORMAT_R32_TYPELESS;
        raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        raw.Buffer.NumElements = UINT(bytes / 4);
        dev.device()->CreateShaderResourceView(g.held_so, &raw, g.held_srv);
      }
      if (g.held_state != D3D12_RESOURCE_STATE_COPY_DEST)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.held_so, g.held_state, D3D12_RESOURCE_STATE_COPY_DEST);
        list->ResourceBarrier(1, &b);
        g.held_state = D3D12_RESOURCE_STATE_COPY_DEST;
      }
      if (g.so_state != D3D12_RESOURCE_STATE_COPY_SOURCE)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.so, g.so_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &b);
        g.so_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
      }
      uint32_t at = 0;
      for (State::LatePiece lp : cards)
      {
        list->CopyBufferRegion(g.held_so, uint64_t(at) * kSoStride, g.so, uint64_t(lp.first) * kSoStride, uint64_t(lp.vertices) * kSoStride);
        lp.first = at;
        at += lp.vertices;
        g.held_cards.push_back(lp);
      }
      g.held_view = g.view;
      g.held_frame = dev.frame_index();
      return true;
    }
    void LateAppendPass(NativeDevice &dev, RecList *list, std::vector<State::LatePiece> take, bool cards, bool held)
    {
      uint32_t total = 0;
      for (const State::LatePiece &lp : take)
      {
        total += lp.vertices;
      }
      // (not now: the pieces are drawn again next frame and tried again)
      if (take.empty() || !g.late_c0_ok || !g.view.have || !g.st_active || !EnsureStatic(dev) || !g.svtx ||
          g.st_vertices + uint64_t(total) > kStaticMaxVertices || g.st_first.size() + take.size() > kStaticMaxGeos ||
          g.st_batches.size() + g.st_obj_count + 3 >= kMaxInstances)
      {
        g_pane_stat[6] += cards ? 1u : 0u;
        return;
      }
      Descriptor srv = dev.AllocSrv(8), uav = dev.AllocSrv(1);
      if (!srv.cpu.ptr || !uav.cpu.ptr)
      {
        return;
      }
      const uint32_t inc = dev.srv_descriptor_size();
      for (uint32_t i = 0; i < 8; ++i)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv.cpu;
        h.ptr += inc * i;
        dev.CopySrv(h, i == 0 ? (held ? g.held_srv : g.so_srv) : g.null_srv);
      }
      dev.CopySrv(uav.cpu, g.svtx_uav);
      const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      if (held && g.held_state != read)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.held_so, g.held_state, read);
        list->ResourceBarrier(1, &b);
        g.held_state = read;
      }
      if (!held && g.so_state != read)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.so, g.so_state, read);
        list->ResourceBarrier(1, &b);
        g.so_state = read;
      }
      if (g.svtx_state != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
      {
        D3D12_RESOURCE_BARRIER b = Tr(g.svtx, g.svtx_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &b);
        g.svtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
      }
      const pt::ViewMatrix own = held ? g.held_view : g.view; // (the camera of the frame they were drawn in)
      WorldConstants k{};
      std::memcpy(k.c0, g.late_c0, sizeof(k.c0));
      for (int r = 0; r < 3; ++r)
      {
        for (int c = 0; c < 3; ++c)
        {
          k.m[r][c] = own.rot[3 * c + r];
        }
        k.m[r][3] = -(own.rot[r] * own.pos[0] + own.rot[3 + r] * own.pos[1] + own.rot[6 + r] * own.pos[2]);
      }
      k.x_sign = 1.0f;
      // (Tue 15 Dec night, 3.1: pdz_pt_first_person_lock_Tue15Dec) the first-person pieces: their last drawn shape, placed with the camera
      // of the frame being captured now (Rare's gun moves with the eye: no lag when she turns, walks or crouches)
      WorldConstants kg = k;
      if (const pt::ViewMatrix vn = held ? g.view : own; vn.have)
      {
        for (int r = 0; r < 3; ++r)
        {
          for (int c = 0; c < 3; ++c)
          {
            kg.m[r][c] = vn.rot[3 * c + r];
          }
          kg.m[r][3] = -(vn.rot[r] * vn.pos[0] + vn.rot[3 + r] * vn.pos[1] + vn.rot[6 + r] * vn.pos[2]);
        }
        g.gun_lock_view = vn;
        if (pdz::motion::Active())
        {
          int guns = 0;
          for (const State::LatePiece &lp : take) guns += lp.gun ? 1 : 0;
          REXLOG_INFO("pdz_motion_lock: laid in at frame {}: {} of {} pieces are the gun's; this camera's height {:.2f}, the last built one's {:.2f} (cards {})",
                      dev.frame_index(), guns, take.size(), kg.m[1][3], k.m[1][3], cards ? 1 : 0);
        }
        g.gun_lock_frame = dev.frame_index();
      }
      const WorldConstants kl = k;
      dev.ListStateChanged();
      list->SetPipelineState(g.pso_world);
      list->SetComputeRootSignature(g.root_cs);
      list->SetComputeRootDescriptorTable(1, srv.gpu);
      list->SetComputeRootDescriptorTable(2, uav.gpu);
      auto batch = std::make_unique<State::StaticBatch>();
      batch->first_geo = cards ? g.card_geo0 : uint32_t(g.st_first.size());
      batch->geometry.reserve(take.size());
      uint32_t dst_v = cards ? g.card_vtx0 : g.st_vertices, card_n = 0;
      for (const State::LatePiece &lp : take)
      {
        k = lp.gun ? kg : kl;
        k.src = lp.first;
        k.dst = dst_v;
        k.count = lp.vertices;
        for (int a = 0; a < 3; ++a)
        {
          k.scale[a] = lp.scale[a];
          k.offset[a] = lp.offset[a];
        }
        ConvertConstants root{};
        std::memcpy(&root, &k, sizeof(k));
        list->SetComputeRoot32BitConstants(0, sizeof(root) / 4, &root, 0);
        list->Dispatch((lp.vertices + 255) / 256, 1, 1);
        D3D12_RAYTRACING_GEOMETRY_DESC d{};
        d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        d.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE; // (not opaque: only the planar view's own ray takes it)
        d.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        d.Triangles.VertexCount = lp.vertices;
        d.Triangles.VertexBuffer.StartAddress = g.svtx->GetGPUVirtualAddress() + uint64_t(dst_v) * kStaticStride;
        d.Triangles.VertexBuffer.StrideInBytes = kStaticStride;
        batch->geometry.push_back(d);
        if (cards)
        {
          g.st_first[g.card_geo0 + card_n] = dst_v;
          g.st_keys[g.card_geo0 + card_n] = lp.key;
          ++card_n;
        }
        else
        {
          g.st_first.push_back(dst_v);
          g.st_keys.push_back(lp.key);
          g.st_slots.push_back(0u);
          g.st_vertices += lp.vertices;
          g.late_keys.insert(lp.key);
        }
        dst_v += lp.vertices;
      }
      for (uint32_t i = card_n; cards && i < State::kCardGeos; ++i)
      {
        g.st_keys[g.card_geo0 + i] = 0;
      }
      D3D12_RESOURCE_BARRIER u = Uav(g.svtx);
      list->ResourceBarrier(1, &u);
      D3D12_RESOURCE_BARRIER b = Tr(g.svtx, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
      list->ResourceBarrier(1, &b);
      g.svtx_state = read;
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
      in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
      in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
      in.NumDescs = uint32_t(batch->geometry.size());
      in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
      in.pGeometryDescs = batch->geometry.data();
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need{};
      g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &need);
      if (need.ScratchDataSizeInBytes > g.st_scratch_bytes)
      {
        if (g.st_scratch)
        {
          dev.ReleaseLater(g.st_scratch);
        }
        g.st_scratch_bytes = std::max<uint64_t>(need.ScratchDataSizeInBytes * 3 / 2, 64ull << 20);
        g.st_scratch = dev.CreateBuffer(g.st_scratch_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full static scratch");
        if (!g.st_scratch)
        {
          g.st_scratch_bytes = 0;
        }
      }
      if (!need.ResultDataMaxSizeInBytes || !g.st_scratch)
      {
        return; // (its vertices and table entries stay unused)
      }
      batch->blas_bytes = (need.ResultDataMaxSizeInBytes + 0xFFFFull) & ~0xFFFFull;
      if (cards)
      {
        // this turn's batch of three frames ago: its structure's memory again when it is big enough
        std::unique_ptr<State::StaticBatch> &old = g.card_batches[g.card_turn];
        batch->blas_bytes = std::max<uint64_t>(batch->blas_bytes, 1ull << 20);
        if (old && old->blas && old->blas_bytes >= batch->blas_bytes)
        {
          batch->blas = old->blas;
          batch->blas_bytes = old->blas_bytes;
          old->blas = nullptr;
        }
        else if (old && old->blas)
        {
          dev.ReleaseLater(old->blas);
          old->blas = nullptr;
        }
      }
      if (!batch->blas)
      {
        batch->blas = dev.CreateBuffer(batch->blas_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, cards ? "pdz_pt_full glow cards" : "pdz_pt_full late pieces");
        g.st_blas_total += batch->blas ? batch->blas_bytes : 0;
      }
      if (!batch->blas)
      {
        return;
      }
      StaticBuildArgs a{batch->geometry.data(), uint32_t(batch->geometry.size()), batch->blas->GetGPUVirtualAddress(),
                        g.st_scratch->GetGPUVirtualAddress(), batch->blas, g.st_scratch};
      list->Call(DoBuildStatic, &a, sizeof(a));
      if (cards)
      {
        static uint32_t card_logged = 0;
        if (pt::LogOn() && card_logged < 4)
        {
          ++card_logged;
          REXLOG_INFO("pdz_pt_full: glow cards: {} batches, {} triangles in this frame's traced scene", take.size(), total / 3);
        }
        g.card_batches[g.card_turn] = std::move(batch);
        g.card_live = g.card_batches[g.card_turn].get();
        g.card_turn = (g.card_turn + 1) % 3;
        return;
      }
      g.w_late += take.size();
      if (pt::LogOn())
      {
        REXLOG_INFO("pdz_pt_full: late pieces (Rare's water): {} taken into the static scene ({} triangles); {} in all; {} times a piece "
                    "found no room behind the frame's own vertices",
                    take.size(), total / 3, g.w_late, g.w_late_noroom);
      }
      g.st_batches.push_back(std::move(batch));
    }
  } // namespace
  void LateAppend(NativeDevice &dev, RecList *list) { LateAppendImpl(dev, list); }

  bool BuildImpl(NativeDevice &dev, const float c0[4]);

  bool Build(NativeDevice &dev, const float c0[4])
  {
    const auto t0 = std::chrono::steady_clock::now();
    const bool r = BuildImpl(dev, c0);
    const uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    g.w_build_ns += ns;
    g.wd_build_ns += ns; // (Tue 15 Dec, item 7)
    return r;
  }

    // (Sat 19 Dec night, testing: pdz_pt_scene_diff_log_Sat19Dec) which pieces came into or left the traced scene since the last frame
    static void SceneDiff(const std::vector<const State::StaticBatch *> &all, bool dyn)
    {
      static std::unordered_map<uint64_t, std::pair<int32_t, uint32_t>> s_was; // piece + slot -> copies, vertices
      static uint32_t s_lines = 0;
      const int32_t least = REXCVAR_GET(pdz_pt_scene_diff_log_Sat19Dec);
      if (least <= 0)
      {
        s_was.clear();
        return;
      }
      struct Who
      {
        uint64_t key = 0;
        uint32_t slot = 0;
        bool kept = false;
      };
      std::unordered_map<uint64_t, std::pair<int32_t, uint32_t>> now;
      std::unordered_map<uint64_t, Who> who;
      static std::unordered_map<uint64_t, Who> s_who;
      const auto add = [&](uint64_t key, uint32_t slot, uint32_t vertices, bool kept) {
        const uint64_t id = key ^ (uint64_t(slot & 0xFFFu) * 0x9E3779B97F4A7C15ull);
        auto &e = now[id];
        ++e.first;
        e.second = vertices;
        who[id] = Who{key, slot & 0xFFFu, kept};
      };
      for (const State::StaticBatch *bt : all)
      {
        for (size_t i = 0; i < bt->geometry.size() && bt->first_geo + i < g.st_keys.size(); ++i)
        {
          add(g.st_keys[bt->first_geo + i], bt->first_geo + i < g.st_slots.size() ? g.st_slots[bt->first_geo + i] : 0u, bt->geometry[i].Triangles.VertexCount, true);
        }
      }
      for (size_t i = 0; dyn && i < g.keys.size() && i < g.geometry.size(); ++i)
      {
        if (i < g.rec_object.size() && g.rec_object[i] == 2)
        {
          continue; // (the gun's own copy)
        }
        add(g.keys[i], i < g.slots.size() ? g.slots[i] : 0u, g.geometry[i].Triangles.VertexCount, false);
      }
      if (!s_was.empty())
      {
        uint32_t came = 0, left = 0, came_v = 0, left_v = 0;
        std::string text;
        const auto say = [&](uint64_t id, int32_t n, uint32_t v, bool in) {
          (in ? came : left) += uint32_t(n);
          (in ? came_v : left_v) += v * uint32_t(n);
          const Who &w = in ? who[id] : s_who[id];
          if (v / 3u >= uint32_t(least) && text.size() < 1500)
          {
            text += fmt::format(" {}{:016X}/{}{}x{}:{}", in ? '+' : '-', w.key, w.slot ? int(w.slot) - 1 : -1, w.kept ? 'k' : 'f', n, v / 3u);
          }
        };
        for (const auto &[id, e] : now)
        {
          const auto it = s_was.find(id);
          const int32_t d = e.first - (it == s_was.end() ? 0 : it->second.first);
          if (d > 0)
          {
            say(id, d, e.second, true);
          }
        }
        for (const auto &[id, e] : s_was)
        {
          const auto it = now.find(id);
          const int32_t d = e.first - (it == now.end() ? 0 : it->second.first);
          if (d > 0)
          {
            say(id, d, e.second, false);
          }
        }
        if ((came || left) && s_lines < 20000)
        {
          ++s_lines;
          REXLOG_INFO("pdz_pt_scene_diff: frame {}: came {} ({} triangles), left {} ({}); key / pool slot, k kept f this frame's, x copies: triangles:{}", g.frame, came, came_v / 3u, left, left_v / 3u, text);
        }
      }
      s_was.swap(now);
      s_who.swap(who);
    }

  namespace
  {
    // (Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec) Rare's live snow flakes into this frame's traced scene. Read from
    // his own particle buffers at his draw (rare_snow_Mon21Dec.cpp: place, last place, size, age; nothing simulated here). Each
    // flake is an eight-sided hull round its place: the flake itself is the opaque share of Rare's quad (his flake picture's
    // summed opacity = a disc of 0.37 x the quad's half width, x his fade to clear over its life as a smaller area), and the
    // hull's mean shadow area is that disc's (vertex radius 1.905 x the disc's), so shadow, bounce and reflection rays meet it
    // as often as they should. The rule for which flakes go in: within pdz_pt_snow_traced_reach_m_Mon21Dec of the camera,
    // nearest first, at most kSnowFlakes. The piece has an instance mask of its own (0x80) for the ray of the direct view.
    void SnowAppend(NativeDevice &dev, RecList *list)
    {
      g.snow_live = nullptr;
      g.snow_count = 0;
      if (!pt::FullOn() || !pdz::snow::TracedOn() || !g.st_active || !g.svtx || !g.st_scratch || !g.view.have)
      {
        return;
      }
      static std::vector<pdz::snow::Flake> flakes;
      if (!pdz::snow::Flakes(flakes) || flakes.empty())
      {
        return;
      }
      if (g.snow_geo0 == 0xFFFFFFFFu)
      {
        // its stretch of the static scene's tables, once a level; used from the next frame (this frame's tables are laid out)
        static_assert(State::kSnowMaskVertices * 20 == State::kSnowMaskBytes && State::kSnowMaskBytes % 4 == 0);
        if (g.st_vertices + uint64_t(State::kSnowVertices) * 2 <= kStaticMaxVertices && g.st_first.size() + 2 <= kStaticMaxGeos)
        {
          g.snow_geo0 = uint32_t(g.st_first.size());
          g.snow_vtx0 = g.st_vertices;
          g.st_first.push_back(g.snow_vtx0);
          g.st_keys.push_back(kSnowKey);
          g.st_slots.push_back(0u);
          g.st_vertices += State::kSnowVertices + State::kSnowMaskVertices;
          REXLOG_INFO("pdz_pt_snow: the traced flakes' piece is geometry {} of the static scene (vertices from {})", g.snow_geo0, g.snow_vtx0);
        }
        return;
      }
      // the camera's world place (view = rot x world + pos)
      float cam[3];
      for (int c = 0; c < 3; ++c)
      {
        cam[c] = -(g.view.rot[c] * g.view.pos[0] + g.view.rot[3 + c] * g.view.pos[1] + g.view.rot[6 + c] * g.view.pos[2]);
      }
      const float reach = 100.0f * float(std::clamp(REXCVAR_GET(pdz_pt_snow_traced_reach_m_Mon21Dec), 1, 200));
      struct Near
      {
        float d2;
        uint32_t i;
      };
      static std::vector<Near> nearby;
      nearby.clear();
      for (uint32_t i = 0; i < flakes.size(); ++i)
      {
        const float dx = flakes[i].at[0] - cam[0], dy = flakes[i].at[1] - cam[1], dz = flakes[i].at[2] - cam[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 <= reach * reach)
        {
          nearby.push_back({d2, i});
        }
      }
      if (nearby.size() > State::kSnowFlakes)
      {
        std::nth_element(nearby.begin(), nearby.begin() + State::kSnowFlakes, nearby.end(), [](const Near &a, const Near &b) { return a.d2 < b.d2; });
        nearby.resize(State::kSnowFlakes);
      }
      if (nearby.empty())
      {
        return;
      }
      const uint32_t n = uint32_t(nearby.size()), bytes = n * 24 * kStaticStride;
      UploadSlice vs = dev.Upload(bytes + State::kSnowMaskBytes, 16);
      if (!vs.cpu || !vs.resource)
      {
        return;
      }
      const float half = 0.01f * float(std::clamp(REXCVAR_GET(pdz_pt_snow_traced_quad_pct_Mon21Dec), 1, 400));
      float *o = static_cast<float *>(vs.cpu);
      // the mask of the view's tiles a flake may show in (the direct view sends its flake ray only there; measured later:
      // the ray on every pixel was never the cost, the flakes' bounced-light rays were). In the traced scene's own space, as the instances below are placed.
      static std::vector<uint32_t> mask;
      mask.assign(State::kSnowMaskBytes / 4, 0u);
      const float xs = ViewXSign();
      bool mask_all = false;
      for (const Near &nb : nearby)
      {
        const pdz::snow::Flake &f = flakes[nb.i];
        const float r = 0.370f * half * f.size * std::sqrt(std::clamp(1.0f - f.age, 0.0f, 1.0f)); // the flake's own radius
        const float ro = 1.905f * r;                                                             // its hull's
        {
          float pv[3];
          for (int a = 0; a < 3; ++a)
          {
            pv[a] = (a == 0 ? xs : 1.0f) * (g.view.rot[3 * a] * f.at[0] + g.view.rot[3 * a + 1] * f.at[1] + g.view.rot[3 * a + 2] * f.at[2] + g.view.pos[a]);
          }
          const float depth = -pv[2];
          if (depth < ro + 4.0f)
          {
            // too near the eye's own plane to place on the view plane: it can only show if it is at the eye itself (within
            // 2.4 x that depth sideways, the mask's reach), and then every tile looks; one off to the side cannot show at all
            mask_all = mask_all || (depth > -ro && nb.d2 < 9.0f * (ro + 4.0f) * (ro + 4.0f));
          }
          else if (depth >= ro + 4.0f)
          {
            const float tx = pv[0] / depth, ty = pv[1] / depth;
            const float rr = 1.2f * ro * (1.0f + tx * tx + ty * ty) / (depth - ro) + 0.0075f;
            const int x0 = int(std::floor((tx - rr + 2.4f) / 0.015f)), x1 = int(std::floor((tx + rr + 2.4f) / 0.015f));
            const int y0 = int(std::floor((ty - rr + 1.44f) / 0.015f)), y1 = int(std::floor((ty + rr + 1.44f) / 0.015f));
            for (int y = std::max(y0, 0); y <= std::min(y1, int(State::kSnowMaskH) - 1); ++y)
            {
              for (int x = std::max(x0, 0); x <= std::min(x1, int(State::kSnowMaskW) - 1); ++x)
              {
                const uint32_t bit = uint32_t(y) * State::kSnowMaskW + uint32_t(x);
                mask[bit >> 5] |= 1u << (bit & 31u);
              }
            }
          }
        }
        const float d[3] = {f.last[0] - f.at[0], f.last[1] - f.at[1], f.last[2] - f.at[2]};
        const float uv[3][2] = {{d[0], d[1]}, {d[2], r}, {f.age, ro}};
        for (int face = 0; face < 8; ++face)
        {
          const float s[3] = {face & 1 ? -1.0f : 1.0f, face & 2 ? -1.0f : 1.0f, face & 4 ? -1.0f : 1.0f};
          for (int v = 0; v < 3; ++v)
          {
            o[0] = f.at[0] + (v == 0 ? s[0] * ro : 0.0f);
            o[1] = f.at[1] + (v == 1 ? s[1] * ro : 0.0f);
            o[2] = f.at[2] + (v == 2 ? s[2] * ro : 0.0f);
            o[3] = uv[v][0];
            o[4] = uv[v][1];
            o += 5;
          }
        }
      }
      const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      D3D12_RESOURCE_BARRIER b0 = Tr(g.svtx, g.svtx_state, D3D12_RESOURCE_STATE_COPY_DEST);
      list->ResourceBarrier(1, &b0);
      if (mask_all)
      {
        mask.assign(mask.size(), 0xFFFFFFFFu);
      }
      std::memcpy(static_cast<uint8_t *>(vs.cpu) + bytes, mask.data(), State::kSnowMaskBytes);
      list->CopyBufferRegion(g.svtx, uint64_t(g.snow_vtx0) * kStaticStride, vs.resource, vs.gpu - vs.resource->GetGPUVirtualAddress(), bytes);
      list->CopyBufferRegion(g.svtx, uint64_t(g.snow_vtx0 + State::kSnowVertices) * kStaticStride, vs.resource,
                             vs.gpu - vs.resource->GetGPUVirtualAddress() + bytes, State::kSnowMaskBytes);
      D3D12_RESOURCE_BARRIER b1 = Tr(g.svtx, D3D12_RESOURCE_STATE_COPY_DEST, read);
      list->ResourceBarrier(1, &b1);
      g.svtx_state = read;
      auto batch = std::make_unique<State::StaticBatch>();
      batch->first_geo = g.snow_geo0;
      batch->mask = 0x80;
      D3D12_RAYTRACING_GEOMETRY_DESC gd{};
      gd.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
      gd.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
      gd.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
      gd.Triangles.VertexCount = n * 24;
      gd.Triangles.VertexBuffer.StartAddress = g.svtx->GetGPUVirtualAddress() + uint64_t(g.snow_vtx0) * kStaticStride;
      gd.Triangles.VertexBuffer.StrideInBytes = kStaticStride;
      batch->geometry.push_back(gd);
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
      in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
      in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
      in.NumDescs = 1;
      in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
      in.pGeometryDescs = batch->geometry.data();
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need{};
      g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &need);
      if (!need.ResultDataMaxSizeInBytes || need.ScratchDataSizeInBytes > g.st_scratch_bytes)
      {
        return;
      }
      batch->blas_bytes = std::max<uint64_t>((need.ResultDataMaxSizeInBytes + 0xFFFFull) & ~0xFFFFull, 4ull << 20);
      // this turn's structure of three frames ago: its memory again when it is big enough
      std::unique_ptr<State::StaticBatch> &old = g.snow_batches[g.snow_turn];
      if (old && old->blas && old->blas_bytes >= batch->blas_bytes)
      {
        batch->blas = old->blas;
        batch->blas_bytes = old->blas_bytes;
        old->blas = nullptr;
      }
      else if (old && old->blas)
      {
        dev.ReleaseLater(old->blas);
        old->blas = nullptr;
      }
      if (!batch->blas)
      {
        batch->blas = dev.CreateBuffer(batch->blas_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full snow flakes");
      }
      if (!batch->blas)
      {
        return;
      }
      StaticBuildArgs a{batch->geometry.data(), 1u, batch->blas->GetGPUVirtualAddress(), g.st_scratch->GetGPUVirtualAddress(), batch->blas, g.st_scratch};
      list->Call(DoBuildStatic, &a, sizeof(a));
      g.snow_batches[g.snow_turn] = std::move(batch);
      g.snow_live = g.snow_batches[g.snow_turn].get();
      g.snow_turn = (g.snow_turn + 1) % 3;
      g.snow_count = n;
      if (pt::LogOn())
      {
        static uint64_t s_said = 0;
        if (g.frame >= s_said + 600 || g.frame < s_said)
        {
          s_said = g.frame;
          const auto nearer = [](const Near &x, const Near &y) { return x.d2 < y.d2; };
          REXLOG_INFO("pdz_pt_snow: {} of Rare's {} live flakes are in the traced scene ({} triangles; nearest {:.0f} cm, farthest {:.0f} cm, the rule's reach {:.0f} m)", n,
                      flakes.size(), n * 8, std::sqrt(std::min_element(nearby.begin(), nearby.end(), nearer)->d2),
                      std::sqrt(std::max_element(nearby.begin(), nearby.end(), nearer)->d2), reach / 100.0f);
        }
      }
    }
  } // namespace

  bool BuildImpl(NativeDevice &dev, const float c0[4])
  {
    if (!Active(dev))
    {
      return false;
    }
    g_dev_for_release = &dev;
    NewFrame(dev.frame_index());
    std::memcpy(g.late_c0, c0, sizeof(g.late_c0));
    g.late_c0_ok = true;
    if (g.built)
    {
      return true;
    }
    // (day) with the static level scene in, a frame may hold no gathered draw at all (a blank wall): still a scene
    const bool dyn = g.begun && !g.geometry.empty();
    const bool st = g.st_active && g.view.have && (!g.st_batches.empty() || g.st_obj_count > 0) && g.svtx_srv.ptr;
    if ((!dyn && !st) || !EnsureShaders(dev))
    {
      return false;
    }
    RecList *list = dev.list();
    D3D12_STREAM_OUTPUT_BUFFER_VIEW none{};
    if (g.begun)
    {
      list->Call(DoTarget, &none, sizeof(none));
    }
    // The driver's size of this frame's structure first: one that does not fit is not built (it would lose the device).
    if (dyn)
    {
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in;
      BlasInputs(g.geometry.data(), uint32_t(g.geometry.size()), in);
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need{};
      g.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &need);
      if (!need.ResultDataMaxSizeInBytes || need.ResultDataMaxSizeInBytes > g.blas_bytes || need.ScratchDataSizeInBytes > g.scratch_bytes)
      {
        if (g.too_big_logged++ < 4)
        {
          REXLOG_WARN("pdz_fx_rt: this frame's scene ({} geometries, {} vertices) needs {} MB + {} MB scratch, the buffers are "
                      "{} MB + {} MB: not built (no ray-traced effect this frame)",
                      g.geometry.size(), g.vertices, need.ResultDataMaxSizeInBytes >> 20, need.ScratchDataSizeInBytes >> 20,
                      g.blas_bytes >> 20, g.scratch_bytes >> 20);
        }
        g.geometry.clear();
        g.begun = false;
        return false;
      }
    }
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    // (Step 4) before the conversion overwrites them: the last frame's view-space vertices kept, and each geometry's
    // place in them
    if (dyn && (pt::RealtimeOn() || pt::FullOn()) && g.prev_vertices > 0)
    {
      if (!g.pvtx)
      {
        g.pvtx = dev.CreateBuffer(uint64_t(kMaxVertices) * kVtxStride, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                                  D3D12_RESOURCE_FLAG_NONE, "pdz_pt last frame's vertices");
        g.pvtx_state = D3D12_RESOURCE_STATE_COPY_DEST;
        g.pvtx_srv = dev.AllocStagingSrv();
        for (int i = 0; i < 4; ++i)
        {
          g.pmap_srv[i] = dev.AllocStagingSrv();
        }
        if (g.pvtx && g.pvtx_srv.ptr)
        {
          D3D12_SHADER_RESOURCE_VIEW_DESC rv{};
          rv.Format = DXGI_FORMAT_R32_TYPELESS;
          rv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
          rv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          rv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
          rv.Buffer.NumElements = UINT(uint64_t(kMaxVertices) * kVtxStride / 4);
          dev.device()->CreateShaderResourceView(g.pvtx, &rv, g.pvtx_srv);
        }
      }
      const uint32_t n = uint32_t(g.geometry.size());
      UploadSlice ms = dev.Upload(std::max(n, 1u) * 4, 256);
      if (g.pvtx && g.pmap_srv[3].ptr && ms.cpu && ms.resource)
      {
        const D3D12_RESOURCE_STATES vs0 = g.vtx_state;
        D3D12_RESOURCE_BARRIER c2[2] = {Tr(g.vtx, vs0, D3D12_RESOURCE_STATE_COPY_SOURCE), Tr(g.pvtx, g.pvtx_state, D3D12_RESOURCE_STATE_COPY_DEST)};
        list->ResourceBarrier(g.pvtx_state == D3D12_RESOURCE_STATE_COPY_DEST ? 1 : 2, c2);
        list->CopyBufferRegion(g.pvtx, 0, g.vtx, 0, uint64_t(g.prev_vertices) * kVtxStride);
        D3D12_RESOURCE_BARRIER c3[2] = {Tr(g.vtx, D3D12_RESOURCE_STATE_COPY_SOURCE, vs0), Tr(g.pvtx, D3D12_RESOURCE_STATE_COPY_DEST, read)};
        list->ResourceBarrier(2, c3);
        g.pvtx_state = read;
        uint32_t *m = static_cast<uint32_t *>(ms.cpu);
        std::unordered_map<uint64_t, uint32_t> seen;
        for (uint32_t i = 0; i < n; ++i)
        {
          const uint32_t slot = i < g.slots.size() ? g.slots[i] & 0xFFFu : 0u;
          const uint64_t own = g.keys[i] ^ (REXCVAR_GET(pdz_pt_motion_by_object_Tue15Dec) ? uint64_t(slot) * 0xD6E8FEB86659FD93ull : 0ull);
          const uint32_t occ = seen[own]++;
          const auto it = g.prev_geo.find(own ^ (uint64_t(occ) * 0x9E3779B97F4A7C15ull));
          {
            static uint64_t s_n = 0, s_wrong = 0, s_none = 0, s_bad_frames = 0, s_last_bad = ~0ull;
            static uint32_t s_f = 0;
            ++s_n;
            if (it == g.prev_geo.end()) ++s_none;
            else if (const auto ps = g.prev_slot.find(it->second.first); ps != g.prev_slot.end() && ps->second != slot)
            {
              ++s_wrong;
              s_bad_frames += s_last_bad != dev.frame_index() ? 1u : 0u;
              s_last_bad = dev.frame_index();
            }
            if (i + 1 == n && ++s_f >= 300)
            {
              if (pt::LogOn())
              {
                REXLOG_INFO("pdz_pt_motion_by_object: switch {}: last {} frames, {} moving pieces looked up, {} took ANOTHER object's last place "
                            "(in {} frames), {} new", REXCVAR_GET(pdz_pt_motion_by_object_Tue15Dec) ? "ON" : "off", s_f, s_n, s_wrong, s_bad_frames, s_none);
              }
              s_n = s_wrong = s_none = s_bad_frames = 0;
              s_f = 0;
            }
          }
          m[i] = it != g.prev_geo.end() && it->second.second == g.geometry[i].Triangles.VertexCount ? it->second.first : 0xFFFFFFFFu;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC rv{};
        rv.Format = DXGI_FORMAT_R32_TYPELESS;
        rv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        rv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        rv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        rv.Buffer.FirstElement = (ms.gpu - ms.resource->GetGPUVirtualAddress()) / 4;
        rv.Buffer.NumElements = std::max(n, 1u);
        dev.device()->CreateShaderResourceView(ms.resource, &rv, g.pmap_srv[dev.frame_index() & 3]);
        g.pmap_ok = true;
      }
    }
    // The conversion: clip -> Rare's view space.
    if (dyn)
    {
    D3D12_RESOURCE_BARRIER b[2] = {Tr(g.so, D3D12_RESOURCE_STATE_STREAM_OUT, read), Tr(g.vtx, g.vtx_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)};
    list->ResourceBarrier(g.vtx_state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS ? 1 : 2, b);
    g.so_state = read;
    g.vtx_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    Descriptor srv = dev.AllocSrv(8), uav = dev.AllocSrv(1);
    if (!srv.cpu.ptr || !uav.cpu.ptr)
    {
      return false;
    }
    const uint32_t inc = dev.srv_descriptor_size();
    for (uint32_t i = 0; i < 8; ++i)
    {
      D3D12_CPU_DESCRIPTOR_HANDLE h = srv.cpu;
      h.ptr += inc * i;
      dev.CopySrv(h, i == 0 ? g.so_srv : g.null_srv);
    }
    dev.CopySrv(uav.cpu, g.vtx_uav);
    {
      const uint32_t rec_bytes = uint32_t(g.recs.size() * sizeof(DrawRec));
      UploadSlice rs = dev.Upload(rec_bytes, 256);
      if (!rs.cpu || !rs.resource)
      {
        return false;
      }
      std::memcpy(rs.cpu, g.recs.data(), rec_bytes);
    for (size_t i = 0; i < g.rec_object.size(); ++i)
    {
      if (g.rec_object[i]) // (part 4) the conversion's mark: a game object, no near limit
      {
        const uint32_t marked = g.recs[i].vertices | (g.rec_object[i] == 2 ? 0x40000000u : 0x80000000u);
        std::memcpy(static_cast<uint8_t *>(static_cast<void *>(rs.cpu)) + i * sizeof(DrawRec) + 4, &marked, 4);
      }
    }
      D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
      raw.Format = DXGI_FORMAT_R32_TYPELESS;
      raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
      raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
      raw.Buffer.FirstElement = (rs.gpu - rs.resource->GetGPUVirtualAddress()) / 4;
      raw.Buffer.NumElements = rec_bytes / 4;
      const D3D12_CPU_DESCRIPTOR_HANDLE staging = g.rec_srv[dev.frame_index() & 3];
      dev.device()->CreateShaderResourceView(rs.resource, &raw, staging);
      D3D12_CPU_DESCRIPTOR_HANDLE h = srv.cpu;
      h.ptr += inc;
      dev.CopySrv(h, staging);
    }
    ConvertConstants k{};
    std::memcpy(k.c0, c0, sizeof(k.c0));
    k.draws = uint32_t(g.recs.size());
    k.count[0] = g.vertices;
    k.near_cm = 12.0f; // cm: nearer vertices dropped (their triangles inactive)
    if (pt::BehindCameraOn())
    {
      k.near_cm = -12.0f; // (Thu 3 Dec) and the vertices behind the camera kept
    }
    k.x_sign = ViewXSign();
    g.gun_scale = g.gun_draws != 0 && g.gun_cot > 0.0f && c0[1] != 0.0f ? 1.0f / (std::fabs(c0[1]) * g.gun_cot) : 0.0f;
    k.more[0] = g.gun_scale;
    k.more[1] = float(pt::FriY() & 1u); // (Fri 18 Dec, item B) gun.y
    dev.ListStateChanged();
    list->SetPipelineState(g.pso_cs);
    list->SetComputeRootSignature(g.root_cs);
    list->SetComputeRoot32BitConstants(0, sizeof(k) / 4, &k, 0);
    list->SetComputeRootDescriptorTable(1, srv.gpu);
    list->SetComputeRootDescriptorTable(2, uav.gpu);
    list->Dispatch((g.vertices + 255) / 256, 1, 1);
    D3D12_RESOURCE_BARRIER u = Uav(g.vtx);
    list->ResourceBarrier(1, &u);
    b[0] = Tr(g.vtx, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
    list->ResourceBarrier(1, b);
    g.vtx_state = read;
    // Diagnostic (once, at the 300th build): 6 captured and converted vertices of three draws + their filled sizes.
    if (g.rb_state == 0 && REXCVAR_GET(pdz_fx_log_Tue01Dec) && ++g.rb_frame == 300 && g.recs.size() > 2)
    {
      g.rb = dev.CreateBuffer(4096, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_fx_rt readback");
      if (g.rb)
      {
        const uint32_t pick[3] = {0, uint32_t(g.recs.size() / 2), uint32_t(g.recs.size() - 1)};
        D3D12_RESOURCE_BARRIER c[3] = {Tr(g.so, read, D3D12_RESOURCE_STATE_COPY_SOURCE), Tr(g.vtx, read, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                       Tr(g.fill, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE)};
        list->ResourceBarrier(3, c);
        for (int i = 0; i < 3; ++i)
        {
          const DrawRec &r = g.recs[pick[i]];
          g.rb_draw[i] = pick[i];
          g.rb_first[i] = r.first;
          g.rb_n[i] = r.vertices;
          list->CopyBufferRegion(g.rb, i * 1024, g.so, uint64_t(r.first) * kSoStride, 6 * kSoStride);
          list->CopyBufferRegion(g.rb, i * 1024 + 256, g.vtx, uint64_t(r.first) * kVtxStride, 6 * kVtxStride);
          list->CopyBufferRegion(g.rb, i * 1024 + 512, g.fill, uint64_t(pick[i]) * 8, 8);
        }
        for (auto &x : c)
        {
          std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        }
        list->ResourceBarrier(3, c);
        g.rb_state = 1;
        g.rb_frame = dev.frame_index();
      }
    }
    else if (g.rb_state == 1 && dev.frame_index() > g.rb_frame + 8)
    {
      g.rb_state = 2;
      void *p = nullptr;
      D3D12_RANGE all{0, 4096};
      if (SUCCEEDED(g.rb->Map(0, &all, &p)) && p)
      {
        for (int i = 0; i < 3; ++i)
        {
          const float *so = reinterpret_cast<const float *>(static_cast<const uint8_t *>(p) + i * 1024);
          const float *vv = reinterpret_cast<const float *>(static_cast<const uint8_t *>(p) + i * 1024 + 256);
          const uint64_t filled = *reinterpret_cast<const uint64_t *>(static_cast<const uint8_t *>(p) + i * 1024 + 512);
          std::string s;
          for (int v = 0; v < 3; ++v)
          {
            s += fmt::format(" | clip {:.3f} {:.3f} {:.5f} {:.3f} -> view {:.1f} {:.1f} {:.1f}", so[v * 6], so[v * 6 + 1], so[v * 6 + 2],
                             so[v * 6 + 3], vv[v * 3], vv[v * 3 + 1], vv[v * 3 + 2]);
          }
          REXLOG_INFO("pdz_fx_rt: readback draw {} (first {} n {}) filled {} bytes{}", g.rb_draw[i], g.rb_first[i], g.rb_n[i], filled, s);
        }
        g.rb->Unmap(0, nullptr);
      }
    }
    if (g.cast_frame != ~0ull && g.cast_frame != dev.frame_index() && pt::StaticLevelOn())
    {
      CasterAppend(dev, list);
      dev.ListStateChanged();
    }
    // (day) the static level scene takes this frame's marked rooms
    if (g.scan_count && pt::StaticLevelOn())
    {
      StaticAppend(dev, list, c0);
      dev.ListStateChanged();
    }
    if (g.oscan_count && pt::StaticLevelOn())
    {
      StaticAppendObjects(dev, list, c0);
      dev.ListStateChanged();
    }
    if (g.scan_count)
    {
    }
    else if (pt::StaticLevelOn() && g.view.have && g.view.batch != 0 && g.view.batch != g.st_batch)
    {
      // a batch whose parts drew nothing in this pass: taken as it is (the walk goes on)
      // (Sun 20 Dec, C6: pdz_pt_level_parts_again_Sun20Dec) not when its parts were drawn and left out for want of room: they come
      // again next frame (ten seconds at most); and "nothing" has to hold for four frames
      static uint32_t s_batch = 0, s_gen = 0xFFFFFFFFu, s_empty = 0, s_tries = 0;
      if (s_batch != g.view.batch || s_gen != g.st_gen)
      {
        s_batch = g.view.batch;
        s_gen = g.st_gen;
        s_empty = s_tries = 0;
      }
      ++s_tries;
      s_empty += g.st_dropped_frame ? 0u : 1u;
      const bool again = REXCVAR_GET(pdz_pt_level_parts_again_Sun20Dec) && s_empty < 4u && s_tries < 600u;
      if (again && s_tries == 1 && pt::LogOn())
      {
        REXLOG_INFO("pdz_pt_level_parts_again: batch {}: none of its parts came this frame ({}): asked for again", g.view.batch,
                    g.st_dropped_frame ? "no room in the frame" : "nothing drawn");
      }
      if (!again)
      {
      g.st_batch = g.view.batch;
      g.st_parity = int(g.view.batch & 1u);
      g.st_last_ok = true;
      ++g.st_empty;
      pt::StaticBatchTaken();
      }
    }
    } // (dyn)
    if (st)
    {
      SnowAppend(dev, list); // (Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec)
    }
    // The instances: this frame's gathered draws (view space already), then the static level scene's batches
    // (world space, moved by Rare's world-to-view matrix of this frame; the lab's x sign with it).
    const uint32_t ns = st ? uint32_t(g.st_first.size()) : 0u;
    g.st_in_frame = st;
    {
      const float xs = ViewXSign();
      static std::vector<D3D12_RAYTRACING_INSTANCE_DESC> inst; // (Thu 17 Dec: kept, not made again every frame; the renderer's thread)
      inst.clear();
      inst.reserve(1 + (st ? g.st_batches.size() + g.st_obj_count : 0));
      // (Thu 17 Dec, D2: pdz_pt_glass_ray_short_Thu17Dec) the glass pass's ray (mask 4) asks only what holds a pane
      const bool short_ray = pt::FullOn() && pt::GlassRayShortOn();
      uint32_t glass_asks = 0;
      if (dyn)
      {
        D3D12_RAYTRACING_INSTANCE_DESC d{};
        d.Transform[0][0] = d.Transform[1][1] = d.Transform[2][2] = 1.0f;
        d.InstanceID = ns;
        d.InstanceMask = short_ray && !pt::AnyPane(g.keys.data(), g.keys.size()) ? 0xFB : 0xFF;
        d.InstanceMask &= st && g.snow_live ? 0x7Fu : 0xFFu; // (Mon 21 Dec, snow job part 3) 0x80 is the flakes' own while they are in
        glass_asks += d.InstanceMask >> 2 & 1u;
        d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
        d.AccelerationStructure = g.blas->GetGPUVirtualAddress();
        inst.push_back(d);
      }
      if (st)
      {
        std::vector<const State::StaticBatch *> all;
        all.reserve(g.st_batches.size() + g.st_obj_count);
        for (const auto &bt : g.st_batches)
        {
          all.push_back(bt.get());
        }
        uint32_t nk = 0, ng = 0;
        for (State::KeptObject &ko : g.st_objs)
        {
          if (ko.named && ko.live != g.frame)
          {
            // (Sat 19 Dec night, A1) in view and not drawn = not there (Rare's answer, kept until Rare draws it again)
            // (Sun 20 Dec night, C0: pdz_pt_nested_parts_stand_Sun20Dec) NOT for a part with another room's bit (named 0xFFF): Rare draws
            // it only while BOTH rooms are in its view, so inside the picture and not drawn is a question of the view, not a gone part,
            // and dropping it cut its shadow off at the picture's edge (Subway stairwell, marks 556-566: 27 such parts left on a turn)
            if (ko.named != 0xFFFu || !REXCVAR_GET(pdz_pt_nested_parts_stand_Sun20Dec))
            {
              ko.named_gone = ko.named_gone || NamedInView(ko.named_key, g.view.rot, g.view.pos, c0);
            }
            ++(ko.named_gone ? ng : nk);
            if (ko.named_gone)
            {
              continue;
            }
          }
          if (ko.leaving && ko.captured >= ko.leaving && ko.captured == g.frame && ko.held != g.frame)
          {
            continue; // (its new draws are in this frame)
          }
          if (ko.batch && ko.windy && ko.windy_epoch == ko.epoch && REXCVAR_GET(pdz_pt_animated_refit_Tue15Dec) &&
              (ko.live == g.frame || !REXCVAR_GET(pdz_pt_wind_keep_Fri18Dec)) &&
              !(ko.named && NamedKeptCopyOn_Wed30Dec())) // (Mon 28 Dec: a named part's kept copy stands in every frame)
          {
            ++g.wk_live; // (item C2) Rare draws it this frame: the live one is in
            continue;
          }
          if (ko.named && (!pt::NamedPartShown(ko.named - 1u) || !REXCVAR_GET(pdz_pt_named_parts_keep_Sat19Dec)))
          {
            continue; // (the game has switched it off: a broken pane)
          }
          g.wk_stand += ko.batch && ko.windy ? 1u : 0u;
          if (ko.batch && all.size() + 2 < kMaxInstances)
          {
            all.push_back(ko.batch.get());
          }
        }
        if (REXCVAR_GET(pdz_pt_scene_diff_log_Sat19Dec) > 0)
        {
          static uint32_t s_nk = 0, s_ng = 0, s_lines = 0;
          if ((nk != s_nk || ng != s_ng) && s_lines++ < 2000)
          {
            REXLOG_INFO("pdz_pt_named_parts: kept out of view {}, not there {}", nk, ng);
          }
          s_nk = nk;
          s_ng = ng;
        }
        if (g.card_live && g.card_live->blas && all.size() + 2 < kMaxInstances)
        {
          all.push_back(g.card_live); // (milestone C) this frame's glow cards
        }
        if (g.snow_live && g.snow_live->blas && all.size() + 2 < kMaxInstances)
        {
          all.push_back(g.snow_live); // (Mon 21 Dec, snow job part 3) this frame's snow flakes
        }
        else
        {
          g.snow_live = nullptr;
          g.snow_count = 0;
        }
        SceneDiff(all, dyn);
        for (const State::StaticBatch *bt : all)
        {
          D3D12_RAYTRACING_INSTANCE_DESC d{};
          for (int r = 0; r < 3; ++r)
          {
            const float sgn = r == 0 ? xs : 1.0f;
            for (int c = 0; c < 3; ++c)
            {
              d.Transform[r][c] = sgn * g.view.rot[3 * r + c];
            }
            d.Transform[r][3] = sgn * g.view.pos[r];
          }
          d.InstanceID = bt->first_geo;
          d.InstanceMask = bt->mask;
          if (short_ray && (bt->mask & 4u) && bt != g.card_live && size_t(bt->first_geo) + bt->geometry.size() <= g.st_keys.size() &&
              !pt::AnyPane(g.st_keys.data() + bt->first_geo, bt->geometry.size()))
          {
            d.InstanceMask = uint8_t(bt->mask & 0xFBu);
          }
          if (g.snow_live && bt != g.snow_live)
          {
            d.InstanceMask &= 0x7Fu; // (Mon 21 Dec, snow job part 3) 0x80 is the flakes' own while they are in
          }
          glass_asks += d.InstanceMask >> 2 & 1u;
          d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
          d.AccelerationStructure = bt->blas->GetGPUVirtualAddress();
          inst.push_back(d);
        }
      }
      const uint32_t ib = uint32_t(inst.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
      UploadSlice is = dev.Upload(ib, 16);
      if (!is.cpu || !is.resource || inst.empty())
      {
        return false;
      }
      std::memcpy(is.cpu, inst.data(), ib);
      g.inst_main = inst; // (Sat 5 Dec, night) for the inset's top level
      if (pt::LogOn())
      {
        static uint64_t s_glass_said = 0;
        if (g.frame >= s_glass_said + 600 || g.frame < s_glass_said)
        {
          s_glass_said = g.frame;
          REXLOG_INFO("pdz_pt_glass_ray_short: {} of {} instances can hold a pane (the glass pass's ray asks only those)", glass_asks, inst.size());
        }
      }
      g.inst_dyn = dyn;
      BuildArgs a{g.geometry.data(), dyn ? uint32_t(g.geometry.size()) : 0u, is.gpu, uint32_t(inst.size())};
      list->Call(DoBuild, &a, sizeof(a));
      // the passes' matrices: world -> view now and last frame (x sign in), and the static geometries' count
      for (int r = 0; r < 3; ++r)
      {
        const float sgn = r == 0 ? xs : 1.0f;
        for (int c = 0; c < 3; ++c)
        {
          g.cbx[4 * r + c] = sgn * g.view.rot[3 * r + c];
          g.cbx[12 + 4 * r + c] = sgn * g.pview.rot[3 * r + c];
        }
        g.cbx[4 * r + 3] = sgn * g.view.pos[r];
        g.cbx[12 + 4 * r + 3] = sgn * g.pview.pos[r];
      }
      g.cbx[24] = float(ns);
    }
    // each geometry's first vertex, for the hit normal: the static scene's (marked by the top bit) then the frame's
    {
      g.geo_count = ns + uint32_t(g.first.size());
      const uint32_t bytes = std::max(g.geo_count, 1u) * 4;
      UploadSlice slice = dev.Upload(bytes, 16);
      if (slice.cpu && slice.resource)
      {
        uint32_t *o = static_cast<uint32_t *>(slice.cpu);
        o[0] = 0;
        for (uint32_t i = 0; i < ns; ++i)
        {
          o[i] = g.st_first[i] | 0x80000000u;
        }
        if (!g.first.empty())
        {
          std::memcpy(o + ns, g.first.data(), g.first.size() * 4);
        }
        g.geo_gpu = slice.gpu;
        g.geo_res = slice.resource;
        g.geo_offset = slice.gpu - slice.resource->GetGPUVirtualAddress();
      }
      g.all_keys.clear();
      if (ns)
      {
        g.all_keys.insert(g.all_keys.end(), g.st_keys.begin(), g.st_keys.begin() + ns);
      }
      g.all_keys.insert(g.all_keys.end(), g.keys.begin(), g.keys.end());
      // (Fri 11 Dec, TRACK B) the same order's model objects (a list out of step with its keys gives none)
      g.all_slots.assign(g.all_keys.size(), 0u);
      if (g.st_slots.size() == g.st_keys.size() && g.st_slots.size() >= ns)
      {
        std::copy(g.st_slots.begin(), g.st_slots.begin() + ns, g.all_slots.begin());
      }
      if (g.slots.size() == g.keys.size())
      {
        std::copy(g.slots.begin(), g.slots.end(), g.all_slots.begin() + ns);
      }
    }
    g.built = true;
    ++g.wall_builds; // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) a new scene: the wall's distance is asked again
    static uint32_t s_logged = 0;
    if (s_logged == 300)
    {
      std::string kinds;
      std::vector<const DrawRec *> seen;
      for (const DrawRec &r : g.recs)
      {
        bool dup = false;
        for (const DrawRec *s : seen)
        {
          dup |= std::memcmp(s->scale, r.scale, 24) == 0;
        }
        if (!dup && seen.size() < 8)
        {
          seen.push_back(&r);
          kinds += fmt::format(" [first {} n {} scale {} {} {} offset {} {} {}]", r.first, r.vertices, r.scale[0], r.scale[1],
                               r.scale[2], r.offset[0], r.offset[1], r.offset[2]);
        }
      }
      REXLOG_INFO("pdz_fx_rt: frame 300: {} draws, viewports:{}", g.recs.size(), kinds);
    }
    if (s_logged++ == 0)
    {
      REXLOG_INFO("pdz_fx_rt: first build: {} geometries, {} vertices; ndc scale {} {} {} offset {} {} {}; c0 {} {} {} {}",
                  g.geometry.size(), g.vertices, g.scale[0], g.scale[1], g.scale[2], g.offset[0], g.offset[1], g.offset[2], c0[0],
                  c0[1], c0[2], c0[3]);
    }
    return true;
  }

  bool Ready(NativeDevice &dev) { return g.built && g.frame == dev.frame_index() && g.geo_res; }

  // (Sat 5 Dec, night) the inset view (pdz_pt_inset_Sat05Dec): the frame's traced scene with a top level of its own for the
  // inset's camera. The static scene's batches are world space (moved by the inset's world-to-view matrix); the frame's own
  // pieces are in the main view's space (moved by inset * main^-1, which the passes also apply to their vertices).
  bool BeginInsetView(NativeDevice &dev, const pt::ViewMatrix &v)
  {
    if (g.inset_on || !Ready(dev) || !v.have || !g.view.have || g.inst_main.empty() || !g.tlas || !g.scratch)
    {
      return false;
    }
    if (!g.tlas2)
    {
      g.tlas2 = dev.CreateBuffer(g.tlas->GetDesc().Width, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_fx_rt the inset's top level");
      if (!g.tlas2)
      {
        return false;
      }
    }
    const float xs = ViewXSign();
    float A[3][4], B[3][4];
    for (int r = 0; r < 3; ++r)
    {
      const float sgn = r == 0 ? xs : 1.0f;
      for (int c = 0; c < 3; ++c)
      {
        A[r][c] = sgn * g.view.rot[3 * r + c];
        B[r][c] = sgn * v.rot[3 * r + c];
      }
      A[r][3] = sgn * g.view.pos[r];
      B[r][3] = sgn * v.pos[r];
    }
    // inv(A's 3x3)
    const float det = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
                      A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
    if (std::fabs(det) < 1e-12f)
    {
      return false;
    }
    float I[3][3];
    I[0][0] = (A[1][1] * A[2][2] - A[1][2] * A[2][1]) / det;
    I[0][1] = (A[0][2] * A[2][1] - A[0][1] * A[2][2]) / det;
    I[0][2] = (A[0][1] * A[1][2] - A[0][2] * A[1][1]) / det;
    I[1][0] = (A[1][2] * A[2][0] - A[1][0] * A[2][2]) / det;
    I[1][1] = (A[0][0] * A[2][2] - A[0][2] * A[2][0]) / det;
    I[1][2] = (A[0][2] * A[1][0] - A[0][0] * A[1][2]) / det;
    I[2][0] = (A[1][0] * A[2][1] - A[1][1] * A[2][0]) / det;
    I[2][1] = (A[0][1] * A[2][0] - A[0][0] * A[2][1]) / det;
    I[2][2] = (A[0][0] * A[1][1] - A[0][1] * A[1][0]) / det;
    float M[3][4];
    for (int r = 0; r < 3; ++r)
    {
      for (int c = 0; c < 3; ++c)
      {
        M[r][c] = B[r][0] * I[0][c] + B[r][1] * I[1][c] + B[r][2] * I[2][c];
      }
      M[r][3] = B[r][3] - (M[r][0] * A[0][3] + M[r][1] * A[1][3] + M[r][2] * A[2][3]);
    }
    std::vector<D3D12_RAYTRACING_INSTANCE_DESC> inst = g.inst_main;
    for (size_t i = 0; i < inst.size(); ++i)
    {
      const float(*T)[4] = g.inst_dyn && i == 0 ? M : B;
      for (int r = 0; r < 3; ++r)
      {
        for (int c = 0; c < 4; ++c)
        {
          inst[i].Transform[r][c] = T[r][c];
        }
      }
    }
    const uint32_t ib = uint32_t(inst.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
    UploadSlice is = dev.Upload(ib, 16);
    if (!is.cpu || !is.resource)
    {
      return false;
    }
    std::memcpy(is.cpu, inst.data(), ib);
    ++g.wall_builds; // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan)
    TopArgs a{is.gpu, uint32_t(inst.size()), g.tlas2};
    dev.list()->Call(DoBuildTop, &a, sizeof(a));
    // the passes' camera rows: the inset's now and last (its own last inset frame, or now)
    std::memcpy(g.cbx_main, g.cbx, sizeof(g.cbx_main));
    const pt::ViewMatrix &pv = g.inset_last.have && dev.frame_index() - g.inset_last_frame <= 2 ? g.inset_last : v;
    for (int r = 0; r < 3; ++r)
    {
      const float sgn = r == 0 ? xs : 1.0f;
      for (int c = 0; c < 3; ++c)
      {
        g.cbx[4 * r + c] = B[r][c];
        g.cbx[12 + 4 * r + c] = sgn * pv.rot[3 * r + c];
      }
      g.cbx[4 * r + 3] = B[r][3];
      g.cbx[12 + 4 * r + 3] = sgn * pv.pos[r];
      for (int c = 0; c < 4; ++c)
      {
        g.d2c[4 * r + c] = M[r][c];
      }
    }
    g.inset_on = true;
    g.inset_last = v;
    g.inset_last_frame = dev.frame_index();
    ++g.inset_builds;
    return true;
  }
  void EndInsetView()
  {
    if (!g.inset_on)
    {
      return;
    }
    std::memcpy(g.cbx, g.cbx_main, sizeof(g.cbx_main));
    g.inset_on = false;
  }
  uint64_t InsetBuilds() { return g.inset_builds; }
  void ViewportUv(float out[4]) { std::memcpy(out, g.vpt, sizeof(g.vpt)); }
  bool Letterboxed() { return g.vpt[0] != 0.0f || g.vpt[1] != 0.0f || g.vpt[2] != 1.0f || g.vpt[3] != 1.0f; }
  namespace
  {
    uint32_t g_vp_base[2] = {}; // (the picture's size in Rare's pixels the viewport is a part of)
  }
  void SetViewportBase(uint32_t w, uint32_t h)
  {
    g_vp_base[0] = w;
    g_vp_base[1] = h;
  }
  bool IsViewportBase(uint32_t w, uint32_t h) { return w == g_vp_base[0] && h == g_vp_base[1]; }
  void SetLastViewportUv(const float v[4]) { std::memcpy(g.vpl, v, sizeof(g.vpl)); }
  void SetNearOnce(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE srv, uint32_t w, uint32_t h)
  {
    g.near_srv = srv;
    g.near_w = w;
    g.near_h = h;
    g.near_frame = dev.frame_index();
  }
  uint32_t NearOnceReads()
  {
    const uint32_t n = g.near_reads;
    g.near_reads = 0;
    return n;
  }
  void SetViewportUv(float x, float y, float w, float h)
  {
    const bool ok = w > 0.01f && h > 0.01f;
    g.vpt[0] = ok ? x : 0.0f;
    g.vpt[1] = ok ? y : 0.0f;
    g.vpt[2] = ok ? w : 1.0f;
    g.vpt[3] = ok ? h : 1.0f;
  }
  bool ReprojectReady(NativeDevice &dev) { return Ready(dev) && (g.pmap_ok || g.st_in_frame); }
  uint32_t Geometries() { return uint32_t(g.geometry.size()); }
  void SceneCounts(uint32_t out[6])
  {
    std::fill(out, out + 6, 0u);
    out[5] = g.card_live ? uint32_t(g.card_live->geometry.size()) : 0u; // (glass panes and glow cards)
    if (g.st_in_frame)
    {
      for (const auto &bt : g.st_batches)
      {
        out[bt->mask == 0x02 ? 2 : 0] += bt->mask == 0x02 ? uint32_t(bt->geometry.size()) : 1u;
      }
      for (const State::KeptObject &ko : g.st_objs)
      {
        out[1] += ko.batch && !(ko.leaving && ko.captured >= ko.leaving && ko.captured == g.frame && ko.held != g.frame) ? 1u : 0u;
      }
    }
    out[3] = uint32_t(g.geometry.size());
    out[4] = g.vertices / 3;
  }
  void FrameKeys(std::vector<uint64_t> &keys, uint32_t &statics)
  {
    keys = g.all_keys;
    statics = g.st_in_frame ? uint32_t(g.st_first.size()) : 0u;
  }
  float CasterNear(uint64_t key)
  {
    auto it = g.cast_near.find(key);
    return it != g.cast_near.end() ? it->second : -1.0f;
  }
  uint32_t GeometryTriangles(uint32_t gi)
  {
    const uint32_t ns = g.st_in_frame ? uint32_t(g.st_first.size()) : 0u;
    if (gi >= ns)
    {
      const size_t j = gi - ns;
      return j < g.geometry.size() ? g.geometry[j].Triangles.VertexCount / 3 : 0u;
    }
    // the static scene's: from its batches, worked out once a frame
    static std::vector<uint32_t> s_counts;
    static uint64_t s_frame = ~0ull;
    NativeDevice *dev = NativeDevice::Existing();
    const uint64_t frame = dev ? dev->frame_index() : 0;
    if (s_frame != frame || s_counts.size() != ns)
    {
      s_frame = frame;
      s_counts.assign(ns, 0u);
      for (const auto &b : g.st_batches)
      {
        for (size_t k = 0; b && k < b->geometry.size(); ++k)
        {
          if (b->first_geo + k < ns)
          {
            s_counts[b->first_geo + k] = b->geometry[k].Triangles.VertexCount / 3;
          }
        }
      }
      // (Sat 12 Dec, milestone 6: pdz_pt_glow_kept_objects_Sat12Dec) Rare's model objects kept in the static scene have batches of
      // their own: without them a kept lantern's bulb counted no triangles and was in no glow list
      for (size_t o = 0; pt::GlowKeptObjectsOn() && o < g.st_objs.size(); ++o)
      {
        const auto *b = g.st_objs[o].batch.get();
        for (size_t k = 0; b && k < b->geometry.size(); ++k)
        {
          if (b->first_geo + k < ns)
          {
            s_counts[b->first_geo + k] = b->geometry[k].Triangles.VertexCount / 3;
          }
        }
      }
    }
    return s_counts[gi];
  }
  uint32_t KeptObjectTriangles(uint32_t gi)
  {
    for (const State::KeptObject &ko : g.st_objs)
    {
      const auto *b = ko.batch.get();
      if (b && gi >= b->first_geo && gi - b->first_geo < b->geometry.size())
      {
        return b->geometry[gi - b->first_geo].Triangles.VertexCount / 3;
      }
    }
    return 0;
  }
  uint32_t StaticGeometryCount() { return g.st_in_frame ? uint32_t(g.st_first.size()) : 0u; }
  uint32_t SnowInScene() { return g.st_in_frame && g.snow_live ? g.snow_count : 0u; } // (Mon 21 Dec, snow job part 3)
  // (Mon 7 Dec, TRACK B, step 4)
  uint32_t StaticGeneration() { return g.st_gen; }
  void SetGlowObjectsOverride(D3D12_GPU_VIRTUAL_ADDRESS va) { g.gobj_override = va; }
  bool CopyStaticVertices(NativeDevice &dev, const uint32_t *gis, const uint32_t *tris, uint32_t n, ID3D12Resource *to, uint32_t *first_out)
  {
    RecList *list = dev.list();
    if (!list || !g.svtx || !to || !g.st_in_frame || n == 0)
    {
      return false;
    }
    const uint32_t ns = uint32_t(g.st_first.size());
    for (uint32_t i = 0; i < n; ++i)
    {
      if (gis[i] >= ns || uint64_t(g.st_first[gis[i]]) + uint64_t(tris[i]) * 3 > kStaticMaxVertices)
      {
        return false;
      }
    }
    const D3D12_RESOURCE_STATES was = g.svtx_state;
    D3D12_RESOURCE_BARRIER b = Tr(g.svtx, was, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->ResourceBarrier(1, &b);
    uint64_t at = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
      const uint64_t count = uint64_t(tris[i]) * 3;
      list->CopyBufferRegion(to, at * kStaticStride, g.svtx, uint64_t(g.st_first[gis[i]]) * kStaticStride, count * kStaticStride);
      first_out[i] = uint32_t(at);
      at += count;
    }
    b = Tr(g.svtx, D3D12_RESOURCE_STATE_COPY_SOURCE, was);
    list->ResourceBarrier(1, &b);
    return true;
  }
  uint32_t GeometrySlotOf(uint32_t gi)
  {
    return gi < g.all_slots.size() ? g.all_slots[gi] : 0u;
  }
  uint64_t GeometryKeyOf(uint32_t gi, bool *is_static)
  {
    const uint32_t ns = g.st_in_frame ? uint32_t(g.st_first.size()) : 0u;
    if (is_static)
    {
      *is_static = gi < ns;
    }
    return gi < g.all_keys.size() ? g.all_keys[gi] : 0;
  }
  void SetMirror(const float rows[12], const float centre[3], const float normal[3], float h)
  {
    std::memcpy(g.cbx + 32, rows, 48);
    std::memcpy(g.cbx + 44, centre, 12);
    g.cbx[47] = h;
    std::memcpy(g.cbx + 48, normal, 12);
    g.cbx[51] = 1.0f;
  }
  void ClearMirror() { g.cbx[51] = 0.0f; }
  bool ViewModelDepth(float &lo, float &hi)
  {
    if (!g.vm_seen)
    {
      return false;
    }
    lo = std::min(g.vm_offset, g.vm_offset + g.vm_scale);
    hi = std::max(g.vm_offset, g.vm_offset + g.vm_scale);
    return true;
  }
  void NoteGunCamera(const uint8_t *c7_be)
  {
    // the rows of the program's model -> clip matrix (x, y, z, w): y's length over w's is the camera's own scale
    float len[2] = {};
    for (int r = 0; r < 2; ++r)
    {
      for (int i = 0; i < 3; ++i)
      {
        uint32_t u;
        std::memcpy(&u, c7_be + (r == 0 ? 16 : 48) + 4 * i, 4);
        u = _byteswap_ulong(u);
        float f;
        std::memcpy(&f, &u, 4);
        len[r] += f * f;
      }
    }
    const float cot = len[1] > 1e-12f ? std::sqrt(len[0] / len[1]) : 0.0f;
    if (!(cot > 0.3f && cot < 10.0f))
    {
      return;
    }
    if (std::fabs(cot - g.gun_cot) > 0.05f)
    {
      static uint32_t s_said = 0;
      if (s_said++ < 12)
      {
        REXLOG_INFO("pdz_pt_full: the first-person gun's own camera: scale {:.4f} (before {:.4f})", cot, g.gun_cot);
      }
    }
    g.gun_cot = cot;
  }
  float GunScale() { return g.gun_scale; }
  void ShowGun(bool on) { g.cbx[27] = on ? g.gun_scale : 0.0f; }
  void CheckEdges(bool on) { g.cbx[31] = on ? 1.0f : 0.0f; } // fogc.w
  bool WindAsked(uint64_t frame) { return g.wind_frame != ~0ull && frame - g.wind_frame <= 2; }
  bool WindPiece(uint64_t geo_key) { return g.wind_keys.count(geo_key) != 0; }
  bool FirstPersonPiece(uint64_t geo_key, uint64_t frame)
  {
    const auto it = g.vm_keys.find(geo_key);
    return it != g.vm_keys.end() && frame - it->second <= 1;
  }
  void SetFog(float scale, float offset, const float colour_linear[3])
  {
    g.cbx[25] = scale;
    g.cbx[26] = offset;
    std::memcpy(g.cbx + 28, colour_linear, 12);
  }
  bool StaticInFrame() { return g.st_in_frame; }
  uint32_t StaticSkipped() { return g.st_skipped; }
  uint32_t Triangles() { return g.vertices / 3; }

  void SetShareTarget(D3D12_CPU_DESCRIPTOR_HANDLE target) { g.share_rtv = target; }
  void SetDepthMask(D3D12_CPU_DESCRIPTOR_HANDLE dsv, DXGI_FORMAT format, bool leave_hidden)
  {
    g.mask_hidden = dsv.ptr && leave_hidden;
    g.mask_dsv = dsv;
    g.mask_format = dsv.ptr ? format : DXGI_FORMAT_UNKNOWN;
  }
  void SetNoiseSource(uint32_t source) { g.noise_source = source; } // (Mon 7 Dec, part 6, testing)
  void SetTargets(const D3D12_CPU_DESCRIPTOR_HANDLE *targets) { std::copy(targets, targets + kGuides, g.guide_rtv); }

#if defined(PDZ_HAVE_SHARC)
  namespace
  {
    void SharcBuffers(NativeDevice &dev); // (below)
  }
#endif
  namespace
  {
    // (Sat 26 Dec, the River rocks: pdz_pt_round_level_Sat26Dec, pdz_pt_motion_traced_Sat26Dec) the numbers of the shaders' PfRoundCm and
    // rel, in double precision. cbx: the pass's camera rows (world -> view now, rows 0..2 of four numbers, then last frame's);
    // c0: Rare's depth constant (z: its depth row's a - 1, w: -n, the near distance)
    void DepthRound(const float *cbx, const float *c0, float rnd[4], float rel[12])
    {
      double R[3][3], t[3], Rp[3][3], tp[3];
      for (int r = 0; r < 3; ++r)
      {
        for (int c = 0; c < 3; ++c)
        {
          R[r][c] = cbx[4 * r + c];
          Rp[r][c] = cbx[12 + 4 * r + c];
        }
        t[r] = cbx[4 * r + 3];
        tp[r] = cbx[12 + 4 * r + 3];
      }
      // the inverse of the camera's rows (they are a turn, but only to float32's last places: the true inverse is used)
      const double det = R[0][0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1]) - R[0][1] * (R[1][0] * R[2][2] - R[1][2] * R[2][0]) +
                         R[0][2] * (R[1][0] * R[2][1] - R[1][1] * R[2][0]);
      if (!(std::fabs(det) > 1e-6) || !std::isfinite(det))
      {
        return; // (no camera yet: no bound, and rel stays "nothing moved")
      }
      double inv[3][3];
      inv[0][0] = (R[1][1] * R[2][2] - R[1][2] * R[2][1]) / det;
      inv[0][1] = (R[0][2] * R[2][1] - R[0][1] * R[2][2]) / det;
      inv[0][2] = (R[0][1] * R[1][2] - R[0][2] * R[1][1]) / det;
      inv[1][0] = (R[1][2] * R[2][0] - R[1][0] * R[2][2]) / det;
      inv[1][1] = (R[0][0] * R[2][2] - R[0][2] * R[2][0]) / det;
      inv[1][2] = (R[0][2] * R[1][0] - R[0][0] * R[1][2]) / det;
      inv[2][0] = (R[1][0] * R[2][1] - R[1][1] * R[2][0]) / det;
      inv[2][1] = (R[0][1] * R[2][0] - R[0][0] * R[2][1]) / det;
      inv[2][2] = (R[0][0] * R[1][1] - R[0][1] * R[1][0]) / det;
      // the eye in the level's space: -inverse x t
      double eye[3];
      for (int j = 0; j < 3; ++j)
      {
        eye[j] = -(inv[j][0] * t[0] + inv[j][1] * t[1] + inv[j][2] * t[2]);
      }
      const double u = 1.0 / 16777216.0, g4 = 4.0 * u / (1.0 - 4.0 * u);
      const double a = 1.0 + double(c0[2]), n = std::fabs(double(c0[3]));
      if (n > 1e-6 && std::isfinite(n) && std::isfinite(a))
      {
        const double s0 = std::fabs(R[2][0] * eye[0]) + std::fabs(R[2][1] * eye[1]) + std::fabs(R[2][2] * eye[2]) + std::fabs(t[2]);
        const double row = std::sqrt(R[2][0] * R[2][0] + R[2][1] * R[2][1] + R[2][2] * R[2][2]); // (1 for a turn)
        rnd[0] = float(g4 * ((3.0 + g4) * a * s0 + (2.0 + g4) * n) / n);
        rnd[1] = float(g4 * (3.0 + g4) * a * row / n);
        rnd[2] = float(g4 * 8.0 * (std::fabs(eye[0]) + std::fabs(eye[1]) + std::fabs(eye[2])));
      }
      // last frame's view out of this frame's: p_last = Rp inverse (p - t) + tp
      for (int r = 0; r < 3; ++r)
      {
        double m[3], b = tp[r];
        for (int c = 0; c < 3; ++c)
        {
          m[c] = Rp[r][0] * inv[0][c] + Rp[r][1] * inv[1][c] + Rp[r][2] * inv[2][c];
        }
        b -= m[0] * t[0] + m[1] * t[1] + m[2] * t[2];
        rel[4 * r] = float(m[0]);
        rel[4 * r + 1] = float(m[1]);
        rel[4 * r + 2] = float(m[2]);
        rel[4 * r + 3] = float(b);
      }
    }
  } // namespace
  bool FixedSetInUse() { return g_fixed_in_use.load(std::memory_order_relaxed); } // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan)
  bool Trace(NativeDevice &dev, Pass pass, DXGI_FORMAT out_format, D3D12_CPU_DESCRIPTOR_HANDLE out, uint32_t w, uint32_t h,
             const D3D12_RECT &scissor, const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs, uint32_t srv_count)
  {
    // (Mon 7 Dec, TRACK B) the depth mask is for this call alone
    const D3D12_CPU_DESCRIPTOR_HANDLE mask_dsv = g.mask_dsv;
    const DXGI_FORMAT mask_format = g.mask_format;
    const bool mask_hidden = g.mask_hidden && mask_format != DXGI_FORMAT_UNKNOWN;
    g.mask_dsv = {};
    g.mask_format = DXGI_FORMAT_UNKNOWN;
    g.mask_hidden = false;
    if (!Ready(dev) || !EnsureShaders(dev))
    {
      return false;
    }
    const bool ptp = uint32_t(pass) >= 3;
    if (pass == Pass::kPfTrace && !g.inset_on)
    {
      pt::NoteSunState(constants, dev.frame_index()); // (Fri 11 Dec, item 2a) the sun lost / back: one ungated line
    }
    pt::Tables tables;
    if (ptp && (!EnsurePtShaders(dev) || !pt::FrameTables(dev, g.all_keys, g.tags, tables)))
    {
      return false;
    }
    if (uint32_t(pass) >= 11 && !EnsurePfShaders(dev))
    {
      return false;
    }
    if (pass == Pass::kPfNoise)
    {
      // (Mon 7 Dec, part 6, testing) the noise measurement's pass: compiled at its first use, on its own (a mistake in it
      // must not take the path tracing's passes with it)
      static bool s_tried = false, s_ok = false;
      if (!s_tried)
      {
        s_tried = true;
        s_ok = CompileDxil(std::string("// pdz_dxc_profile ps_6_5\n") + kCommon + PtCommonText() + PfText() + kPfNoise, g.ps[uint32_t(Pass::kPfNoise)],
                           "full path tracing: noise measurement");
      }
      if (!s_ok)
      {
        return false;
      }
    }
    // (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA's SHaRC cache is filled (this frame, or the last one for a
    // pass drawn before this frame's fill): the passes whose paths end in it are drawn by their programs with it
    // (night of Mon 7 Dec: the device loss on switching the preset off) the switch is set by another thread: while
    // SharcRun is drawing its two passes (sh_running) they are live whatever the switch says by now. Before, a switch
    // that went off between SharcRun's own check and these draws left the cache's update drawn without its buffers
    // and its numbers (a table of size 0): the GPU hung and the device was lost, about once in 35 switchings-off.
    // (Fri 18 Dec night, item A) and a frame the cache was not filled for (the first after a switch-on, a level's first): it is read
    // as it stands, empty after a new level: a path that finds nothing in it goes on as without it. The plain versions are then
    // never asked for while the cache can run.
    bool sh_stands = false;
#if defined(PDZ_HAVE_SHARC)
    if (ptp && !g.sh_running && uint32_t(pass) >= 11 && REXCVAR_GET(pdz_pt_no_make_in_game_Fri18Dec) && pt::SharcOn() && SharcReady(dev))
    {
      if (g.sh_gen != g.st_gen)
      {
        SharcBuffers(dev);
        g.sh_ok = g.sh_hash && g.sh_acc && g.sh_res;
      }
      sh_stands = g.sh_ok;
    }
#endif
    const bool sh_live = ptp && g.sh_ok &&
                         (g.sh_running || sh_stands || (pt::SharcOn() && (g.sh_frame == dev.frame_index() || g.sh_frame + 1 == dev.frame_index())));
    if (!sh_live && (pass == Pass::kShUpdate || pass == Pass::kShResolve))
    {
      return false; // (a SHaRC program is never drawn without the cache's buffers)
    }
    uint32_t sh_ps = !sh_live ? 0u
                     : pass == Pass::kPfTrace ? 1u
                     : pass == Pass::kPfReflect ? 2u
                     : pass == Pass::kPfMirror ? 3u
                     : pass == Pass::kPfGlass ? 4u
                     : pass == Pass::kPfWater ? 5u
                     : 0u;
    // (its pipeline is made on a worker thread: until it is there the pass is drawn by its own program, as with the switch off)
    ID3D12PipelineState *pso = sh_ps ? PsoLater(dev, uint32_t(pass), out_format, mask_format, sh_ps) : nullptr;
    sh_ps = pso ? sh_ps : 0u;
    if (pso && sh_ps)
    {
      // (Thu 31 Dec night, the speed job; TESTING ONLY) a test program in place of the pass's own, once its pipeline is there
      if (const uint32_t test_ps = TestVariant(uint32_t(pass)))
      {
        if (ID3D12PipelineState *test_pso = PsoLater(dev, uint32_t(pass), out_format, mask_format, test_ps))
        {
          pso = test_pso;
        }
      }
    }
    if (!pso && ptp && pt::SharcOn() && REXCVAR_GET(pdz_pt_start_needed_only_Fri18Dec) && pt::StartBarOn() && !REXCVAR_GET(pdz_pt_no_make_in_game_Fri18Dec) &&
        (pass == Pass::kPfTrace || pass == Pass::kPfReflect || pass == Pass::kPfMirror || pass == Pass::kPfGlass || pass == Pass::kPfWater))
    {
      // (Fri 18 Dec) a frame the cache is not filled for (a level's first): the plain version only if it is there already
      pso = PsoLater(dev, uint32_t(pass), out_format, mask_format, 0);
      static uint32_t s_out = 0;
      if (!pso && ++s_out <= 40)
      {
        REXLOG_INFO("pdz_pt_start_needed_only: frame {}: pass {} left out, the light cache is not filled yet and the plain version is being made ({})", dev.frame_index(),
                    uint32_t(pass), s_out);
      }
    }
    else if (!pso && ptp && REXCVAR_GET(pdz_pt_no_make_in_game_Fri18Dec) && pt::StartBarOn())
    {
      // (Fri 18 Dec night, item A) NEVER made here, on the drawing thread: a worker makes it, and until it is there the game shows
      // Rare's own picture whole (pt::HoldFull), not a frozen one
      pso = PsoLater(dev, uint32_t(pass), out_format, mask_format, 0);
      if (!pso && PsoPending())
      {
        g_hold_for_pso.store(true);
        pt::HoldFull(true);
        static uint32_t s_held = 0;
        if (++s_held <= 40)
        {
          REXLOG_INFO("pdz_pt_no_make_in_game: pass {} (target {} mask {}) is being made in the background: Rare's own picture until it is there ({})",
                      uint32_t(pass), uint32_t(out_format), uint32_t(mask_format), s_held);
        }
      }
    }
    else
    {
      pso = pso ? pso : Pso(dev, uint32_t(pass), out_format, mask_format, 0);
    }
    if (!pso)
    {
      return false;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE sky_srv[2] = {};
    if (ptp)
    {
      const D3D12_CPU_DESCRIPTOR_HANDLE none = pt::sky::NullCube(dev);
      pt::sky::ForTrace(dev, sky_srv, g.cbx + 52);
      for (D3D12_CPU_DESCRIPTOR_HANDLE &h : sky_srv)
      {
        h = h.ptr ? h : none;
      }
      if (!none.ptr)
      {
        return false;
      }
    }
    UploadSlice cb = dev.Upload(1024, 256);
    Descriptor table = dev.AllocSrv(ptp ? 25 : 8); // (Wed 23 Dec: + t27, the near answer; Fri 1 Jan 2027: + t28, the wall's distance)
    if (!cb.cpu || !table.cpu.ptr)
    {
      return false;
    }
    bool near_bound = false;
    // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) the wall's distance for this pass: one pixel, drawn below just before the pass
    // with the pass's own constants and tables, and read by the pass at t28 (nrw.y). Only while the rule is on (its length is not 0)
    ID3D12PipelineState *wall_pso = nullptr;
    if (ptp && pass != Pass::kPfWall && WallOnce() && ((pt::FriW() >> 13) & 1023u) != 0u && !g.ps[uint32_t(Pass::kPfWall)].empty())
    {
      if (!g.wall_tried)
      {
        g.wall_tried = true;
        D3D12_RESOURCE_DESC wd{};
        wd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        wd.Width = 1;
        wd.Height = 1;
        wd.DepthOrArraySize = 1;
        wd.MipLevels = 1;
        wd.Format = DXGI_FORMAT_R32_FLOAT;
        wd.SampleDesc.Count = 1;
        wd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        g.wall_res = dev.CreateTexture(wd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "pdz_pt the wall's distance, one pixel");
        if (g.wall_res)
        {
          g.wall_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
          g.wall_srv = dev.AllocStagingSrv();
          g.wall_rtv = dev.AllocRtv();
          if (g.wall_srv.ptr && g.wall_rtv.ptr)
          {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32_FLOAT;
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Texture2D.MipLevels = 1;
            dev.device()->CreateShaderResourceView(g.wall_res, &sd, g.wall_srv);
            D3D12_RENDER_TARGET_VIEW_DESC rd{};
            rd.Format = DXGI_FORMAT_R32_FLOAT;
            rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            dev.device()->CreateRenderTargetView(g.wall_res, &rd, g.wall_rtv);
          }
        }
        REXLOG_INFO("pdz_pt_wall_ray_once: the wall's distance is asked once before each path tracing pass (one pixel): target {}",
                    g.wall_res && g.wall_srv.ptr && g.wall_rtv.ptr ? "made" : "NOT made (the rule of pdz_pt_own_gun_wall_cm_Thu31Dec is not used)");
      }
      if (g.wall_res && g.wall_srv.ptr && g.wall_rtv.ptr)
      {
        wall_pso = Pso(dev, uint32_t(Pass::kPfWall), DXGI_FORMAT_R32_FLOAT);
      }
    }
    std::memcpy(cb.cpu, constants, 256);
    std::memcpy(static_cast<uint8_t *>(cb.cpu) + 256, g.cbx, sizeof(g.cbx)); // (day) the matrices, the static count
    std::memset(static_cast<uint8_t *>(cb.cpu) + 256 + sizeof(g.cbx), 0, 768 - sizeof(g.cbx));
    {
      // (Sat 5 Dec, night) d2c, after jit: the frame's own pieces into this pass's view (identity but for the inset)
      float d2c[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
      if (g.inset_on)
      {
        std::memcpy(d2c, g.d2c, sizeof(d2c));
      }
      std::memcpy(static_cast<uint8_t *>(cb.cpu) + 256 + sizeof(g.cbx) + 16, d2c, sizeof(d2c));
      // vpt, after d2c (the inset's pictures are its viewport already)
      static const float kWhole[4] = {0.0f, 0.0f, 1.0f, 1.0f};
      std::memcpy(static_cast<uint8_t *>(cb.cpu) + 256 + sizeof(g.cbx) + 16 + sizeof(d2c), g.inset_on ? kWhole : g.vpt, 16);
      std::memcpy(static_cast<uint8_t *>(cb.cpu) + 768, g.inset_on ? kWhole : g.vpl, 16); // (Sat 19 Dec night, item C) vpl
      // (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) nrw.x: this pass may read the near answer (the main view, this
      // frame's, a target of the answer's own size: its pixels are the answer's pixels)
      near_bound = ptp && !g.inset_on && g.near_srv.ptr && g.near_frame == dev.frame_index() && w == g.near_w && h == g.near_h;
      const float nrw[4] = {near_bound ? 1.0f : 0.0f, wall_pso ? 1.0f : 0.0f, 0.0f, 0.0f}; // (Fri 1 Jan 2027: y, the wall's distance is at t28)
      std::memcpy(static_cast<uint8_t *>(cb.cpu) + 784, nrw, 16);
      // (Sat 26 Dec, the River rocks) rnd (byte 800) and rel (byte 816), from this pass's own camera rows and depth constant
      {
        // (Wed 30 Dec, the traced snow into 2.0) rnd.w also carries the traced flakes' bits, only while flakes are in this frame's
        // scene (fri.y 256): bits 4-19 the mask's piece number + 1 (0 = no mask), bit 20 the bounced light, bits 21-23 the test
        // view. A whole number below 2^24. The four 26 Dec switches keep bits 0-3; the depth's rounding looks at those alone
        const uint32_t round_bits = ptp ? pt::RoundBits() : 0u;
        const uint32_t snow_rnd = SnowInScene() && !g.inset_on
                                      ? (g.snow_geo0 < 0xFFFFu && REXCVAR_GET(pdz_pt_snow_traced_mask_Mon21Dec) ? (g.snow_geo0 + 1u) << 4 : 0u) |
                                            (REXCVAR_GET(pdz_pt_snow_traced_ambient_Mon21Dec) ? 1u << 20 : 0u) |
                                            (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_snow_traced_view_Mon21Dec), 0, 7)) << 21)
                                      : 0u;
        float rnd[4] = {0.0f, 0.0f, 0.0f, float(round_bits)};
        float rel[12] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        if (rnd[3] > 0.5f)
        {
          DepthRound(g.cbx, constants + 4, rnd, rel);
          // the bound, said when it has changed by a quarter (a new level, a long way travelled): never per frame
          static float s_said = 0.0f;
          if (pass == Pass::kPfTrace && !g.inset_on && rnd[0] > 0.0f && (rnd[0] > 1.25f * s_said || rnd[0] < 0.8f * s_said))
          {
            s_said = rnd[0];
            REXLOG_INFO("pdz_pt_round: frame {}: the depth's point can lie {:.3f} % of the distance from the traced surface here (+ {:.5f} % per m of "
                        "reach; 18 Dec's fixed allowance: 0.5 %), the traced corners {:.3f} cm; near distance {:.4f} cm; switches {}",
                        dev.frame_index(), 100.0f * rnd[0], 10000.0f * rnd[1], rnd[2], std::fabs(constants[7]), uint32_t(rnd[3]));
          }
        }
        rnd[3] = float(round_bits | snow_rnd);
        std::memcpy(static_cast<uint8_t *>(cb.cpu) + 800, rnd, 16);
        std::memcpy(static_cast<uint8_t *>(cb.cpu) + 816, rel, 48);
      }
      g.near_reads += near_bound ? 1u : 0u;
    }
    // (Fri 18 Dec, pdz_pt_bounce_rare_level_Fri18Dec) the bounced light's level by place: a new, empty buffer for every level (a new
    // committed buffer starts as zeros)
    if (ptp && pass == Pass::kPfTrace && !g.inset_on && (pt::FriX() & 1u) && (!g.plc || g.plc_gen != g.st_gen))
    {
      if (g.plc)
      {
        dev.ReleaseLater(g.plc);
      }
      g.plc = nullptr;
      D3D12_HEAP_PROPERTIES props{};
      props.Type = D3D12_HEAP_TYPE_DEFAULT;
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      desc.Width = 131073ull * (32 + 12); // (Tue 22 Dec, item 2a: + 12 bytes a place, the limited samples' sums)
      desc.Height = 1;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.SampleDesc.Count = 1;
      desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
      // (not dev.CreateBuffer: that one asks for memory that is NOT zeroed; here D3D12_HEAP_FLAG_NONE = zeros, no place known yet)
      if (FAILED(dev.device()->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                       IID_PPV_ARGS(&g.plc))))
      {
        g.plc = nullptr;
      }
      else
      {
        g.plc->SetName(L"pdz_pt_full bounced light's level by place");
      }
      g.plc_gen = g.st_gen;
      REXLOG_INFO("pdz_pt_full: the bounced light's level by place begins again (level generation {}){}", g.st_gen, g.plc ? "" : " FAILED");
    }
    // (Sun 6 Dec) ReSTIR's light picks: the main view's trace pass only (two buffers, this frame's and last frame's)
    const bool reuse = ptp && pass == Pass::kPfTrace && !g.inset_on && pt::RestirOn();
    // (Sun 6 Dec, batch A) Rare's glowing pieces as lights: the main view's trace pass only
    // (Sun 6 Dec) RTXDI: its own passes, and the trace pass of a frame whose RTXDI passes ran (it takes their direct light;
    // its first bounce then skips the listed glowing pieces, as with the glow lights)
    const bool rx_pass = ptp && ((uint32_t(pass) >= uint32_t(Pass::kRxRis) && uint32_t(pass) <= uint32_t(Pass::kRxShade)) ||
                                 (uint32_t(pass) >= uint32_t(Pass::kRx2Ris) && uint32_t(pass) <= uint32_t(Pass::kRx2Shade)) ||
                                 pass == Pass::kRx2BoilA || pass == Pass::kRx2BoilB); // (part 6: pdz_pt_restir_di2_Mon07Dec's too)
    const bool rx_trace = ptp && pass == Pass::kPfTrace && !g.inset_on && g.rx_ok && g.rx_frame == dev.frame_index() && g.rx_w == w &&
                          g.rx_h == h && tables.rx_list;
    // (Mon 7 Dec, testing) and the census's piece pass (the turn probe's pass), with the census's list
    const bool glow = ptp && ((pass == Pass::kPfTrace && !g.inset_on && (pt::GlowLightsOn() || rx_trace)) || (pass == Pass::kPfTurn && pt::CensusPiecesWanted())) &&
                      tables.glow_count && tables.glows;
    // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) the NEE cache: its update pass, and the main view's trace of a frame
    // whose update ran (not with the glow pick or RTXDI's answer: they bring the glowing pieces' light themselves)
    const bool nee_update = ptp && pass == Pass::kPfNeeUpdate;
    const bool nee_live = ptp && g.nee_cell && g.nee_task && tables.glow_count && tables.glows && tables.nee_list &&
                          (nee_update ? g.nee_running
                                      : (pass == Pass::kPfTrace || (pass == Pass::kPfGlass && pt::GlassLampPickOn())) && // (Wed 16 Dec, B7: the panes' mirrored points too)
                                            !g.inset_on && g.nee_frame == dev.frame_index() && !rx_trace && !pt::GlowLightsOn());
    D3D12_GPU_VIRTUAL_ADDRESS rs_now = 0, rs_last = 0;
    if (ptp)
    {
      float rst[4] = {};
      // (Sun 6 Dec) pdz_pt_lamp_shadows_Sun06Dec = 1; (Wed 9 Dec) pdz_pt_lantern_candle_Wed09Dec = 2 + the candle's radius / 100
      rst[2] = SwitchRstZ();
      const uint64_t need = std::max<uint64_t>(uint64_t(w) * h * 32, 256);
      if (reuse && g.rs_bytes < need)
      {
        for (ID3D12Resource *&b : g.rs)
        {
          if (b)
          {
            dev.ReleaseLater(b);
          }
          b = dev.CreateBuffer(need, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, "pdz_pt_full ReSTIR light picks");
        }
        g.rs_bytes = g.rs[0] && g.rs[1] ? need : 0;
        g.rs_frame = ~0ull;
      }
      if (reuse && g.rs_bytes)
      {
        const uint64_t frame = dev.frame_index();
        if (g.rs_frame != frame)
        {
          g.rs_valid = g.rs_frame + 1 == frame && g.rs_w == w && g.rs_h == h;
          std::swap(g.rs[0], g.rs[1]);
          g.rs_frame = frame;
          g.rs_w = w;
          g.rs_h = h;
        }
        rst[0] = 1.0f;
        rst[1] = g.rs_valid && g.rs_w == w && g.rs_h == h ? 1.0f : 0.0f; // (a second trace in the frame reads the same last frame)
        dev.UavBarrier(g.rs[0]);
        dev.UavBarrier(g.rs[1]);
        rs_now = g.rs[0]->GetGPUVirtualAddress();
        rs_last = g.rs[1]->GetGPUVirtualAddress();
      }
      rst[3] = glow ? 1.0f : 0.0f;
      rst[3] += SwitchRstW();
      std::memcpy(static_cast<uint8_t *>(cb.cpu) + 256 + sizeof(g.cbx) + 16 + 48 + 16, rst, 16);
      // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) the switch words rxo ppx trb nee rfl rf2 tue wed fri: SwitchWords (above)
      {
        SwitchIn in;
        in.trace_pass = pass == Pass::kPfTrace;
        in.reflect_pass = pass == Pass::kPfReflect;
        in.mirror_round_pass = pass == Pass::kPfReflect || pass == Pass::kPfWater || pass == Pass::kPfGlass || pass == Pass::kPfMirror;
        in.inset = g.inset_on;
        in.rx_trace = rx_trace;
        in.mask_hidden = mask_hidden;
        in.gobj_lights = tables.gobj && tables.gobj_lights;
        in.gobj_areas = tables.gobj && tables.gobj_areas;
        in.nee_live = nee_live;
        in.nee_clear = nee_update && g.nee_clear;
        in.plc = g.plc != nullptr;
        in.snow = SnowInScene() && !g.inset_on;
        in.noise_source = g.noise_source;
        in.nee_count = g.nee_count;
        SwitchWords(in, static_cast<uint8_t *>(cb.cpu));
      }
      // (Mon 7 Dec, TRACK B, step 3) shc, shp, shq: NVIDIA SHaRC's numbers (zero: no cache). The voxels' scale 50 is
      // NVIDIA's own (a voxel is 2 to 4 % of its distance to the camera); the radiance scale 5e4: the sums are whole
      // numbers, a step of 0.00002 of light; a voxel's light is averaged over 30 frames
      // (Fri 11 Dec, TRACK C) shc.w 2 = the cache keeps arriving light (pdz_pt_sharc_demod_Fri11Dec); the radiance scale is
      // pdz_pt_sharc_scale_Fri11Dec (5e4 as before). A switch turned mid-level: the cache is right again within its 30 frames
      if (sh_live)
      {
        const float sh[12] = {g.sh_cam[0], g.sh_cam[1], g.sh_cam[2], pt::SharcTest() > 0 ? 10.0f + float(pt::SharcTest()) : pt::SharcDemodOn() ? 2.0f : 1.0f, // (10 + n: pdz_pt_sharc_test_Fri11Dec)
                             
                              50.0f, pt::SharcScale(), float(g.sh_count & 0xFFFFFu), float(kShResolveW * kShResolveH),
                              g.sh_cam_prev[0], g.sh_cam_prev[1], g.sh_cam_prev[2], 30.0f};
        std::memcpy(static_cast<uint8_t *>(cb.cpu) + 256 + sizeof(g.cbx) + 16 + 48 + 16 + 16 + 16 + 16 + 16, sh, 48);
      }
    }
    if (ptp)
    {
      fx::SceneJitterUv(reinterpret_cast<float *>(static_cast<uint8_t *>(cb.cpu) + 256 + sizeof(g.cbx))); // jit
      const float lights = float(tables.light_count);
      std::memcpy(static_cast<uint8_t *>(cb.cpu) + 31 * 4, &lights, 4); // prm.w
    }
    // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) the five large passes: the words just written against the table
    if (ptp && (pass == Pass::kPfTrace || pass == Pass::kPfReflect || pass == Pass::kPfMirror || pass == Pass::kPfGlass || pass == Pass::kPfWater))
    {
      FixedWatch(uint32_t(pass), static_cast<const uint8_t *>(cb.cpu), sh_ps != 0u && pass != Pass::kPfMirror && g_fixed_in_use.load(std::memory_order_relaxed));
    }
    const uint32_t inc = dev.srv_descriptor_size();
    auto at = [&](uint32_t i) {
      D3D12_CPU_DESCRIPTOR_HANDLE hh = table.cpu;
      hh.ptr += inc * i;
      return hh;
    };
    // t0 the top level, t1..t4 the caller's textures, t5 the vertices, t6 the geometry records
    D3D12_SHADER_RESOURCE_VIEW_DESC as{};
    as.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    as.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    as.RaytracingAccelerationStructure.Location = (g.inset_on && g.tlas2 ? g.tlas2 : g.tlas)->GetGPUVirtualAddress();
    dev.device()->CreateShaderResourceView(nullptr, &as, at(0));
    for (uint32_t i = 0; i < 4; ++i)
    {
      dev.CopySrv(at(1 + i), i < srv_count && srvs[i].ptr ? srvs[i] : g.null_srv);
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
    raw.Format = DXGI_FORMAT_R32_TYPELESS;
    raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
    raw.Buffer.NumElements = UINT(uint64_t(kMaxVertices) * kVtxStride / 4);
    dev.CopySrv(at(5), g.vtx_srv);
    raw.Buffer.FirstElement = g.geo_offset / 4;
    raw.Buffer.NumElements = UINT(std::max<uint32_t>(g.geo_count, 1));
    const D3D12_CPU_DESCRIPTOR_HANDLE geo_staging = g.geo_srv[dev.frame_index() & 3];
    dev.device()->CreateShaderResourceView(g.geo_res, &raw, geo_staging);
    dev.CopySrv(at(6), geo_staging);
    dev.CopySrv(at(7), g.extra_srv.ptr && !ptp ? g.extra_srv : g.null_srv);
    g.extra_srv = {};
    if (ptp)
    {
      // t8 the capture (the mesh UVs), t9 the materials, t10 the lights, t11 / t12 the caller's 5th and 6th
      dev.CopySrv(at(8), g.so_srv);
      dev.CopySrv(at(9), tables.materials);
      dev.CopySrv(at(10), tables.lights);
      dev.CopySrv(at(11), 4 < srv_count && srvs[4].ptr ? srvs[4] : g.null_srv);
      dev.CopySrv(at(12), 5 < srv_count && srvs[5].ptr ? srvs[5] : g.null_srv);
      // (Step 4) the last frame's vertices and the geometry map (null when not kept this frame)
      dev.CopySrv(at(13), g.pmap_ok && g.pvtx_srv.ptr ? g.pvtx_srv : g.null_srv);
      dev.CopySrv(at(14), g.pmap_ok ? g.pmap_srv[dev.frame_index() & 3] : g.null_srv);
      // (Thu 3 Dec) the light grid
      dev.CopySrv(at(15), tables.grid.ptr ? tables.grid : g.null_srv);
      dev.CopySrv(at(16), tables.grid_index.ptr ? tables.grid_index : g.null_srv);
      // (day) the static level scene's vertices
      dev.CopySrv(at(17), g.st_in_frame && g.svtx_srv.ptr ? g.svtx_srv : g.null_srv);
      // (Fri 4 Dec) Rare's sky picture
      dev.CopySrv(at(18), sky_srv[0]);
      dev.CopySrv(at(19), sky_srv[1]);
      dev.CopySrv(at(20), 6 < srv_count && srvs[6].ptr ? srvs[6] : g.null_srv);
      dev.CopySrv(at(21), 7 < srv_count && srvs[7].ptr ? srvs[7] : g.null_srv);
      // (Sat 5 Dec, evening) the second per-vertex slot
      dev.CopySrv(at(22), g.sec && g.sec_srv.ptr ? g.sec_srv : g.null_srv);
      dev.CopySrv(at(23), near_bound ? g.near_srv : g.null_srv); // (Wed 23 Dec, FIXES item 1) t27
      dev.CopySrv(at(24), wall_pso ? g.wall_srv : g.null_srv);   // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) t28
    }
    RecList *list = dev.list();
    const D3D12_VIEWPORT vp{0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f};
    dev.ListStateChanged();
    if (ptp && g.sec && g.sec_state != (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE))
    {
      // (Sat 5 Dec, evening) the second per-vertex slot: written by the material pass's draws, read here
      const D3D12_RESOURCE_STATES read2 = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      D3D12_RESOURCE_BARRIER b2 = Tr(g.sec, g.sec_state, read2);
      list->ResourceBarrier(1, &b2);
      g.sec_state = read2;
    }
    list->SetPipelineState(pso);
    if (REXCVAR_GET(pdz_debug_gpu_breadcrumbs_Fri04Dec))
    {
      const uint32_t mark = uint32_t(pass);
      g_last_passes += fmt::format(" {}:{}", dev.frame_index() % 1000, mark);
      if (g_last_passes.size() > 900)
      {
        g_last_passes.erase(0, g_last_passes.size() - 900);
      }
      list->Call([](ID3D12GraphicsCommandList *l, const void *data) {
        wchar_t name[16] = L"pass ";
        const uint32_t p = *static_cast<const uint32_t *>(data);
        name[5] = wchar_t(L'0' + p / 10);
        name[6] = wchar_t(L'0' + p % 10);
        l->SetMarker(0, name, 16);
      }, &mark, sizeof(mark));
    }
    list->SetGraphicsRootSignature(ptp ? g.root_pt : g.root_gfx);
    list->SetGraphicsRootConstantBufferView(0, cb.gpu);
    list->SetGraphicsRootDescriptorTable(1, table.gpu);
    if (ptp)
    {
      list->SetGraphicsRootDescriptorTable(2, tables.textures);
      if (tables.cookies.ptr)
      {
        list->SetGraphicsRootDescriptorTable(3, tables.cookies);
      }
      // root 4..13 (no recorded op of their own): u1 u2 t23, then RTXDI's b1 u3 u4 u5 u6 t24 t25 (its passes; the trace u6)
      auto va = [](ID3D12Resource *r) { return r ? r->GetGPUVirtualAddress() : D3D12_GPU_VIRTUAL_ADDRESS(0); };
      const D3D12_GPU_VIRTUAL_ADDRESS rs_two[10] = {rs_now,
                                                    rs_last,
                                                    glow || nee_live ? tables.glows : 0,
                                                    rx_pass ? g.rx_cb : 0,
                                                    rx_pass ? va(g.rx_res) : 0,
                                                    rx_pass ? va(g.rx_ris) : 0,
                                                    rx_pass ? va(g.rx_surf) : 0,
                                                    rx_pass || rx_trace ? va(g.rx_light) : 0,
                                                    rx_pass ? va(g.rx_offsets) : 0,
                                                    rx_pass ? tables.rx_list : 0};
      static_assert(sizeof(rs_two) <= sizeof(reclist::Call::data), "the recorded call's payload is cut short");
      list->Call([](ID3D12GraphicsCommandList *l, const void *data) {
        const D3D12_GPU_VIRTUAL_ADDRESS *a = static_cast<const D3D12_GPU_VIRTUAL_ADDRESS *>(data);
        l->SetGraphicsRootUnorderedAccessView(4, a[0]);
        l->SetGraphicsRootUnorderedAccessView(5, a[1]);
        l->SetGraphicsRootShaderResourceView(6, a[2]);
        l->SetGraphicsRootConstantBufferView(7, a[3]);
        for (uint32_t i = 0; i < 4; ++i)
        {
          l->SetGraphicsRootUnorderedAccessView(8 + i, a[4 + i]);
        }
        l->SetGraphicsRootShaderResourceView(12, a[8]);
        l->SetGraphicsRootShaderResourceView(13, a[9]);
      }, rs_two, sizeof(rs_two));
      // root 17: the glow objects (t26; null without them)
      const D3D12_GPU_VIRTUAL_ADDRESS gobj_va = g.gobj_override ? g.gobj_override : tables.gobj;
      list->Call([](ID3D12GraphicsCommandList *l, const void *data) {
        l->SetGraphicsRootShaderResourceView(17, *static_cast<const D3D12_GPU_VIRTUAL_ADDRESS *>(data));
      }, &gobj_va, sizeof(gobj_va));
      // root 14..16: NVIDIA SHaRC's u7 u8 u9 (null without the cache)
      const D3D12_GPU_VIRTUAL_ADDRESS sh_three[3] = {sh_live ? va(g.sh_hash) : 0, sh_live ? va(g.sh_acc) : 0, sh_live ? va(g.sh_res) : 0};
      list->Call([](ID3D12GraphicsCommandList *l, const void *data) {
        const D3D12_GPU_VIRTUAL_ADDRESS *a = static_cast<const D3D12_GPU_VIRTUAL_ADDRESS *>(data);
        for (uint32_t i = 0; i < 3; ++i)
        {
          l->SetGraphicsRootUnorderedAccessView(14 + i, a[i]);
        }
      }, sh_three, sizeof(sh_three));
      // root 18 / 19: the NEE cache's u10 u11 (null without it)
      const D3D12_GPU_VIRTUAL_ADDRESS nee_two[2] = {nee_live ? va(g.nee_cell) : 0, nee_live ? va(g.nee_task) : 0};
      list->Call([](ID3D12GraphicsCommandList *l, const void *data) {
        const D3D12_GPU_VIRTUAL_ADDRESS *a = static_cast<const D3D12_GPU_VIRTUAL_ADDRESS *>(data);
        l->SetGraphicsRootUnorderedAccessView(18, a[0]);
        l->SetGraphicsRootUnorderedAccessView(19, a[1]);
      }, nee_two, sizeof(nee_two));
      // root 20: u12, the bounced light's level by place (Fri 18 Dec)
      const D3D12_GPU_VIRTUAL_ADDRESS plc_va = va(g.plc);
      list->Call([](ID3D12GraphicsCommandList *l, const void *data) {
        l->SetGraphicsRootUnorderedAccessView(20, *static_cast<const D3D12_GPU_VIRTUAL_ADDRESS *>(data));
      }, &plc_va, sizeof(plc_va));
    }
    bool wall_draw = false;
    if (wall_pso)
    {
      // (the answer of the last one-pixel draw stands while everything its ray reads is the same: the frame, the ray structure and
      // its build, the material table, the hemisphere's axis and the rule's length. 60 water draws a frame share one answer)
      decltype(g.wall_key) key;
      key.frame = dev.frame_index();
      key.tlas = (g.inset_on && g.tlas2 ? g.tlas2 : g.tlas)->GetGPUVirtualAddress();
      key.mats = uint64_t(tables.materials.ptr);
      key.builds = g.wall_builds;
      key.cm = (pt::FriW() >> 13) & 1023u;
      key.keys = uint32_t(g.all_keys.size());
      std::memcpy(key.up, constants + 16, 12); // (c[4], `up`, as the pass's programs read it)
      wall_draw = !(key == g.wall_key);
      g.wall_key = key;
      ++(wall_draw ? g.wall_draws : g.wall_kept);
      if (g.wall_draws + g.wall_kept >= 20000)
      {
        static uint32_t s_said = 0; // (three lines a session: the log is not for this)
        if (++s_said <= 3)
        {
          REXLOG_INFO("pdz_pt_wall_ray_once: the last {} path tracing draws: the wall's distance asked {} times, kept from the draw before {} times ({} of 3 such lines)",
                      g.wall_draws + g.wall_kept, g.wall_draws, g.wall_kept, s_said);
        }
        g.wall_draws = g.wall_kept = 0;
      }
    }
    if (wall_draw)
    {
      // (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) the one-pixel draw: everything the pass reads is bound by now (its constants,
      // its tables, the ray structure), so the ray is the pass's own; then the pixel is turned to reading for the pass itself
      if (g.wall_state != D3D12_RESOURCE_STATE_RENDER_TARGET)
      {
        const D3D12_RESOURCE_BARRIER to_target = Tr(g.wall_res, g.wall_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &to_target);
      }
      const D3D12_VIEWPORT wall_vp{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
      const D3D12_RECT wall_rect{0, 0, 1, 1};
      list->SetPipelineState(wall_pso);
      list->OMSetRenderTargets(1, &g.wall_rtv, FALSE, nullptr);
      list->RSSetViewports(1, &wall_vp);
      list->RSSetScissorRects(1, &wall_rect);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      list->DrawInstanced(3, 1, 0, 0);
      const D3D12_RESOURCE_BARRIER to_read = Tr(g.wall_res, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      list->ResourceBarrier(1, &to_read);
      g.wall_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      list->SetPipelineState(pso);
    }
    if (pass == Pass::kPfGuide)
    {
      list->OMSetRenderTargets(kGuides, g.guide_rtv, FALSE, nullptr);
    }
    else if (pass == Pass::kPfReflect)
    {
      const D3D12_CPU_DESCRIPTOR_HANDLE two[2] = {out, g.share_rtv};
      list->OMSetRenderTargets(2, two, FALSE, nullptr);
    }
    else
    {
      list->OMSetRenderTargets(1, &out, FALSE, mask_format != DXGI_FORMAT_UNKNOWN ? &mask_dsv : nullptr);
    }
    list->RSSetViewports(1, &vp);
    list->RSSetScissorRects(1, &scissor);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    return true;
  }

  // (Mon 7 Dec, TRACK B, step 4)
  bool PassPipelineReady(NativeDevice &dev, Pass pass, DXGI_FORMAT format)
  {
    return EnsurePtShaders(dev) && PsoLater(dev, uint32_t(pass), format) != nullptr;
  }

  // (Sun 6 Dec) NVIDIA RTXDI's ReSTIR DI (pdz_pt_rtxdi_Sun06Dec; offline/rtxdi_passes_Sun06Dec.hlsl)
  bool RtxdiReady(NativeDevice &dev)
  {
#if defined(PDZ_HAVE_RTXDI)
    if (g.rx_tried)
    {
      return g.rx_ok;
    }
    g.rx_tried = true;
    static const char *const kNames[5] = {"rx_ris", "rx_initial", "rx_temporal", "rx_spatial", "rx_shade"};
    uint32_t found = 0;
    for (uint32_t i = 0; i < 5; ++i)
    {
      for (const offline::OfflineProgram &op : offline::kOfflinePrograms)
      {
        if (std::strcmp(op.name, kNames[i]) == 0)
        {
          g.ps[uint32_t(Pass::kRxRis) + i].assign(op.dxil, op.dxil + op.size);
          ++found;
        }
      }
    }
    // the spatial pass's neighbour offsets: RTXDI's own rule (8192 pairs of signed bytes), as floats
    constexpr uint32_t kOffsets = 8192;
    std::vector<uint8_t> raw(kOffsets * 2);
    rtxdi::FillNeighborOffsetBuffer(raw.data(), kOffsets);
    g.rx_offsets = dev.CreateBuffer(kOffsets * 8, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE,
                                    "pdz_pt_full RTXDI neighbour offsets");
    void *map = nullptr;
    if (g.rx_offsets && SUCCEEDED(g.rx_offsets->Map(0, nullptr, &map)) && map)
    {
      float *f = static_cast<float *>(map);
      for (uint32_t i = 0; i < kOffsets * 2; ++i)
      {
        f[i] = std::max(float(int8_t(raw[i])) / 127.0f, -1.0f);
      }
      g.rx_offsets->Unmap(0, nullptr);
    }
    g.rx_ok = found == 5 && map != nullptr;
    // (Mon 7 Dec, part 6) pdz_pt_restir_di2_Mon07Dec's passes (offline/rtxdi2_passes_Mon07Dec.hlsl)
    static const char *const kNames2[6] = {"rx2_ris", "rx2_cells", "rx2_initial", "rx2_temporal", "rx2_spatial", "rx2_shade"};
    uint32_t found2 = 0;
    for (uint32_t i = 0; i < 6; ++i)
    {
      for (const offline::OfflineProgram &op : offline::kOfflinePrograms)
      {
        if (std::strcmp(op.name, kNames2[i]) == 0)
        {
          g.ps[uint32_t(Pass::kRx2Ris) + i].assign(op.dxil, op.dxil + op.size);
          ++found2;
        }
      }
    }
    g.rx2_ok = g.rx_ok && found2 == 6;
    // (TRACK B, the ReSTIR check) the boiling filter's passes
    static const char *const kNamesBoil[2] = {"rx2_boil_a", "rx2_boil_b"};
    uint32_t found_boil = 0;
    for (uint32_t i = 0; i < 2; ++i)
    {
      for (const offline::OfflineProgram &op : offline::kOfflinePrograms)
      {
        if (std::strcmp(op.name, kNamesBoil[i]) == 0)
        {
          g.ps[uint32_t(Pass::kRx2BoilA) + i].assign(op.dxil, op.dxil + op.size);
          ++found_boil;
        }
      }
    }
    g.rx2_boil_ok = g.rx2_ok && found_boil == 2;
    REXLOG_INFO("pdz_pt_full: RTXDI {} ({} of 5 passes in this build; ReSTIR DI done properly: {} of 6)", g.rx_ok ? "ready" : "NOT ready", found,
                found2);
    return g.rx_ok;
#else
    (void)dev;
    return false;
#endif
  }

#if defined(PDZ_HAVE_RTXDI)
  namespace
  {
    // (Mon 7 Dec, part 6) NVIDIA's light cells (ReGIR), its library's own numbers: the "onion" (5 detail layers and 10
    // coverage layers of cells round the camera, 512 lights a cell). The tiles come first in the buffer, the cells after
    struct RxCells
    {
      rtxdi::RISBufferSegmentAllocator alloc;
      uint32_t tiles_at;
      rtxdi::ReGIRContext regir;
      RxCells() : tiles_at(alloc.AllocateSegment(kRxTilesW * kRxTilesH)), regir(rtxdi::ReGIRStaticParameters{}, alloc) {}
    };
    RxCells &Cells()
    {
      static RxCells s_cells;
      return s_cells;
    }
  } // namespace
#endif

  bool RtxdiRun(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE out, D3D12_CPU_DESCRIPTOR_HANDLE tiles, D3D12_CPU_DESCRIPTOR_HANDLE cells,
                uint32_t w, uint32_t h, const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs, uint32_t srv_count)
  {
#if defined(PDZ_HAVE_RTXDI)
    static uint32_t s_why = 0;
    auto refuse = [&](const char *why) {
      if (s_why++ < 6)
      {
        REXLOG_WARN("pdz_pt_full: RTXDI refused: {}", why);
      }
      return false;
    };
    if (!pt::RtxdiOn() || g.inset_on || !RtxdiReady(dev))
    {
      return refuse("switch off, the inset view, or not ready");
    }
    // (Mon 7 Dec, part 6) pdz_pt_restir_di2_Mon07Dec: the passes with the light cells
    const bool two = pt::RestirDi2On();
    const uint32_t parts = two ? pt::RestirDi2Parts() : 0u;
    uint32_t slots = 0;
    if (two)
    {
      if (!g.rx2_ok || !cells.ptr)
      {
        return refuse("ReSTIR DI done properly: its passes are not in this build, or no target for the light cells");
      }
      slots = Cells().regir.GetReGIRLightSlotCount();
      const rtxdi::ReGIROnionCalculatedParameters onion = Cells().regir.GetReGIROnionCalculatedParameters();
      if (Cells().tiles_at != 0 || slots == 0 || slots > kRxCellsW * kRxCellsH || onion.regirOnionLayers.size() > RTXDI_ONION_MAX_LAYER_GROUPS ||
          onion.regirOnionRings.size() > RTXDI_ONION_MAX_RINGS)
      {
        return refuse("ReSTIR DI done properly: the light cells do not fit");
      }
    }
    const uint64_t ris_entries = uint64_t(kRxTilesW) * kRxTilesH + slots;
    if (!Ready(dev) || !EnsureShaders(dev) || !EnsurePtShaders(dev) || !EnsurePfShaders(dev))
    {
      return refuse("the path tracing's passes are not ready");
    }
    pt::Tables tables;
    if (!pt::FrameTables(dev, g.all_keys, g.tags, tables))
    {
      return refuse("no frame tables");
    }
    if (!tables.rx_list || tables.rx_lamps + tables.rx_tris == 0)
    {
      return refuse("no light list this frame");
    }
    const RTXDI_ReservoirBufferParameters rp = rtxdi::CalculateReservoirBufferParameters(w, h, rtxdi::CheckerboardMode::Off);
    // the buffers, made again when the size changes
    if (g.rx_w != w || g.rx_h != h || !g.rx_res || g.rx_ris_entries < ris_entries)
    {
      for (ID3D12Resource **b : {&g.rx_res, &g.rx_ris, &g.rx_surf, &g.rx_light})
      {
        if (*b)
        {
          dev.ReleaseLater(*b);
          *b = nullptr;
        }
      }
      const auto uav = [&](uint64_t bytes, const char *name) {
        return dev.CreateBuffer(std::max<uint64_t>(bytes, 256), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, name);
      };
      g.rx_res = uav(uint64_t(rp.reservoirArrayPitch) * 3 * sizeof(RTXDI_PackedDIReservoir), "pdz_pt_full RTXDI reservoirs");
      g.rx_ris = uav(ris_entries * 8, "pdz_pt_full RTXDI tiles"); // (part 6: and the light cells' slots after them)
      g.rx_ris_entries = ris_entries;
      g.rx_surf = uav(uint64_t(w) * h * 32 * 2, "pdz_pt_full RTXDI surfaces");
      g.rx_light = uav(uint64_t(w) * h * 16, "pdz_pt_full RTXDI direct light");
      g.rx_w = w;
      g.rx_h = h;
      g.rx_frame = ~0ull;
      if (!g.rx_res || !g.rx_ris || !g.rx_surf || !g.rx_light)
      {
        g.rx_w = g.rx_h = 0;
        g.rx_ris_entries = 0;
        return refuse("buffers not made");
      }
    }
    const uint64_t frame = dev.frame_index();
    if (g.rx_frame == frame)
    {
      return true; // (once a frame)
    }
    if (g.rx_was2 != two)
    {
      g.rx_frame = ~0ull; // (part 6: the other switch's picks are not this one's: no last frame)
      g.rx_was2 = two;
    }
    g.rx_last_valid = g.rx_frame + 1 == frame;
    if ((parts & 2048u) != 0 && g.rx_last_valid && g.view.have && g.pview.have)
    {
      // (Tue 8 Dec, TRACK B: part 2048) a camera cut or a teleport inside an unbroken run of frames (Ray Reconstruction's
      // own rule in native_fx_Tue01Dec.cpp: more than 3 m or 60 degrees in a frame): none of last frame's picks count
      float eye[2][3] = {}, turn = 0.0f, d2 = 0.0f;
      for (int a = 0; a < 3; ++a)
      {
        for (int b = 0; b < 3; ++b)
        {
          eye[0][a] -= g.view.rot[3 * b + a] * g.view.pos[b];
          eye[1][a] -= g.pview.rot[3 * b + a] * g.pview.pos[b];
        }
        d2 += (eye[0][a] - eye[1][a]) * (eye[0][a] - eye[1][a]);
        turn += g.view.rot[6 + a] * g.pview.rot[6 + a];
      }
      if (d2 > 300.0f * 300.0f || turn < 0.5f)
      {
        g.rx_last_valid = false;
      }
    }
    g.rx_parity ^= 1u;
    // the constants (RTXDI's own layouts, as the passes' cbuffer RX)
    struct RxConstants
    {
      RTXDI_RuntimeParameters runtime;
      RTXDI_ReservoirBufferParameters res;
      RTXDI_DIBufferIndices buf;
      RTXDI_DIInitialSamplingParameters initial;
      RTXDI_DITemporalResamplingParameters temporal;
      RTXDI_DISpatialResamplingParameters spatial;
      RTXDI_LightBufferParameters lights;
      RTXDI_RISBufferSegmentParameters ris_local, ris_env;
      uint32_t frame[4];
      // (Mon 7 Dec, part 6) read by the passes of pdz_pt_restir_di2_Mon07Dec only (their cbuffer goes on: rx_more, rx_regir)
      uint32_t more[4];
      ReGIR_Parameters regir;
    };
    static_assert(sizeof(RxConstants) % 16 == 0);
    static_assert(offsetof(RxConstants, more) % 16 == 0 && sizeof(ReGIR_OnionLayerGroup) == 48 && sizeof(ReGIR_OnionRing) == 16 &&
                  sizeof(ReGIR_CommonParameters) == 48);
    RxConstants c{};
    c.runtime.neighborOffsetMask = 8192 - 1;
    c.runtime.activeCheckerboardField = 0;
    c.runtime.frameIndex = uint32_t(frame);
    c.res = rp;
    // the initial picks in array 0; last frame's final picks in 2 (the temporal pass's input), its answer in 1, the
    // spatial pass's answer in 2 again (the shade pass's input and the next frame's temporal input)
    c.buf.initialSamplingOutputBufferIndex = 0;
    c.buf.temporalResamplingInputBufferIndex = 2;
    c.buf.temporalResamplingOutputBufferIndex = 1;
    c.buf.spatialResamplingInputBufferIndex = 1;
    c.buf.spatialResamplingOutputBufferIndex = 2;
    c.buf.shadingInputBufferIndex = 2;
    c.initial.numLocalLightSamples = pt::RtxdiCandidates();
    c.initial.numInfiniteLightSamples = 0;
    c.initial.numEnvironmentSamples = 0;
    c.initial.numBrdfSamples = 0;
    c.initial.brdfCutoff = 0.0f;
    c.initial.brdfRayMinT = 0.001f;
    c.initial.localLightSamplingMode = ReSTIRDI_LocalLightSamplingMode::Power_RIS;
    c.initial.enableInitialVisibility = 1;
    c.temporal.maxHistoryLength = 20;
    c.temporal.biasCorrectionMode = ReSTIRDI_TemporalBiasCorrectionMode::Raytraced;
    c.temporal.depthThreshold = 0.1f;
    c.temporal.normalThreshold = 0.5f;
    c.temporal.enableVisibilityShortcut = 0;
    c.temporal.enablePermutationSampling = 0;
    c.temporal.uniformRandomNumber = rtxdi::JenkinsHash(uint32_t(frame));
    c.temporal.permutationSamplingThreshold = 0.9f;
    c.temporal.enableFallbackSampling = 1;
    c.spatial.numSamples = 2;
    c.spatial.numDisocclusionBoostSamples = 8;
    c.spatial.samplingRadius = 32.0f;
    c.spatial.biasCorrectionMode = ReSTIRDI_SpatialBiasCorrectionMode::Pairwise;
    c.spatial.depthThreshold = 0.1f;
    c.spatial.normalThreshold = 0.5f;
    c.spatial.targetHistoryLength = 20;
    c.spatial.enableMaterialSimilarityTest = 0;
    c.spatial.discountNaiveSamples = 1;
    c.spatial.neighborOffsetSamplingMode = ReSTIRDI_SpatialSamplingMode::LowDiscrepancy;
    c.lights.localLightBufferRegion.firstLightIndex = 0;
    c.lights.localLightBufferRegion.numLights = tables.rx_lamps + tables.rx_tris;
    c.ris_local.bufferOffset = 0;
    c.ris_local.tileSize = 1024;
    c.ris_local.tileCount = kRxTilesW * kRxTilesH / 1024;
    if (pt::RestirDiOn())
    {
      // (Mon 7 Dec, part 2, pdz_pt_restir_di_Mon07Dec) RTX Remix's numbers for Ray Reconstruction (rtx_options.cpp, the RR path
      // tracer preset: di.initialSampleCount 3, di.spatialSamples 2, di.disocclusionSamples 2, permutation sampling every frame;
      // rtx.di.maxHistoryLength 4). Not Remix: no "best light" pass of its own, and the level's glowing pieces are RTXDI lights
      // too (Remix leaves emissive triangles to its NEE cache)
      c.initial.numLocalLightSamples = 3;
      c.temporal.maxHistoryLength = 4;
      c.temporal.enablePermutationSampling = 1;
      c.spatial.numSamples = 2;
      c.spatial.numDisocclusionBoostSamples = 2;
      c.spatial.targetHistoryLength = 4;
    }
    if (two)
    {
      // (Mon 7 Dec, part 6, pdz_pt_restir_di2_Mon07Dec) NVIDIA's own numbers (the RTXDI library's defaults, Source/ReSTIRDI.cpp
      // and ReGIR.h, which its sample starts from): 8 light candidates from the pixel's light cell and 1 along the surface's
      // own directions, history 20 frames, 2 neighbours (8 where there is no history) within 32 pixels, permutation sampling,
      // the shadow answer used again for 4 frames within 16 pixels; cells: the onion, 512 lights a cell, 8 lights tried for
      // each, jitter 1 cell. Ours, not NVIDIA's defaults: lengths in centimetres (the smallest cell
      // pdz_pt_restir_di2_cell_cm_Mon07Dec, the BRDF pick's cut-off 1e-8 where NVIDIA's 1e-4 is for metres), the ray-traced
      // temporal check and the pairwise spatial weights as before (the less biased choices), the cells round the camera in
      // this frame's view space. Not here (named in the hand-over): NVIDIA's boiling filter (a compute pass), its light PDF
      // texture (the host's running sums, reweighed in the tiles' pass, instead), last frame's lights as they are now
      c.initial.numLocalLightSamples = pt::RestirDi2Candidates();
      c.initial.numBrdfSamples = (parts & 2u) ? 1u : 0u;
      c.initial.brdfCutoff = 1e-8f;
      c.initial.brdfRayMinT = 0.001f;
      c.initial.localLightSamplingMode = (parts & 1u) ? ReSTIRDI_LocalLightSamplingMode::ReGIR_RIS : ReSTIRDI_LocalLightSamplingMode::Power_RIS;
      c.initial.enableInitialVisibility = 1;
      // (TRACK B, the ReSTIR check) NVIDIA's sample's visibility shortcut: no bias-correction ray for a pick reused from
      // the same pixel (safe: a pick found in shadow is dropped in the shade pass)
      c.temporal.enableVisibilityShortcut = (parts & 1024u) ? 1u : 0u;
      c.temporal.maxHistoryLength = pt::RestirDi2History();
      c.temporal.enablePermutationSampling = (parts & 32u) ? 1u : 0u;
      c.spatial.numSamples = 2;
      c.spatial.numDisocclusionBoostSamples = 8;
      c.spatial.samplingRadius = 32.0f;
      c.spatial.targetHistoryLength = pt::RestirDi2History();
      c.spatial.discountNaiveSamples = 0;
      // (TRACK B, the ReSTIR check) RTXDI 3.2's default neighbour pattern: stratified (a neighbour a quadrant), with the
      // offsets' table filled to match (both sample counts are even, as it needs)
      const uint32_t want_mode = (parts & 512u) ? 1u : 0u;
      if (want_mode != g.rx_offsets_mode && g.rx_offsets)
      {
        constexpr uint32_t kOffsetsN = 8192;
        std::vector<uint8_t> raw(kOffsetsN * 2);
        rtxdi::FillNeighborOffsetBuffer(raw.data(), kOffsetsN,
                                        want_mode ? ReSTIRDI_SpatialSamplingMode::StratifiedLowDiscrepancy : ReSTIRDI_SpatialSamplingMode::LowDiscrepancy);
        void *om = nullptr;
        if (SUCCEEDED(g.rx_offsets->Map(0, nullptr, &om)) && om)
        {
          float *f = static_cast<float *>(om);
          for (uint32_t i = 0; i < kOffsetsN * 2; ++i)
          {
            f[i] = std::max(float(int8_t(raw[i])) / 127.0f, -1.0f);
          }
          g.rx_offsets->Unmap(0, nullptr);
          g.rx_offsets_mode = want_mode;
        }
      }
      c.spatial.neighborOffsetSamplingMode = g.rx_offsets_mode ? ReSTIRDI_SpatialSamplingMode::StratifiedLowDiscrepancy
                                                               : ReSTIRDI_SpatialSamplingMode::LowDiscrepancy;
      c.more[0] = parts;
      c.more[1] = 8; // (part 16) proposals for each tile entry
      c.more[2] = slots;
      c.more[3] = 4; // frames a shadow answer is used again (NVIDIA's finalVisibilityMaxAge)
      const rtxdi::ReGIRStaticParameters fixed = Cells().regir.GetReGIRStaticParameters();
      const rtxdi::ReGIROnionCalculatedParameters onion = Cells().regir.GetReGIROnionCalculatedParameters();
      ReGIR_Parameters &r = c.regir;
      // (as NVIDIA's sample fills them: the onion works with radii, so half the cell size; the jitter is a diameter)
      r.commonParams.localLightSamplingFallbackMode = REGIR_LOCAL_LIGHT_FALLBACK_MODE_POWER_RIS;
      r.commonParams.centerX = r.commonParams.centerY = r.commonParams.centerZ = 0.0f; // (the camera: the passes work in this frame's view space)
      r.commonParams.risBufferOffset = Cells().regir.GetReGIRCellOffset();
      r.commonParams.lightsPerCell = fixed.lightsPerCell;
      r.commonParams.cellSize = pt::RestirDi2CellCm() * 0.5f;
      r.commonParams.samplingJitter = 2.0f;
      r.commonParams.localLightPresamplingMode = REGIR_LOCAL_LIGHT_PRESAMPLING_MODE_POWER_RIS;
      r.commonParams.numRegirBuildSamples = 8;
      r.gridParams.cellsX = r.gridParams.cellsY = r.gridParams.cellsZ = 16; // (the grid is not used)
      r.onionParams.numLayerGroups = uint32_t(onion.regirOnionLayers.size());
      r.onionParams.cubicRootFactor = onion.regirOnionCubicRootFactor;
      r.onionParams.linearFactor = onion.regirOnionLinearFactor;
      for (size_t i = 0; i < onion.regirOnionLayers.size(); ++i)
      {
        r.onionParams.layers[i] = onion.regirOnionLayers[i];
        r.onionParams.layers[i].innerRadius *= r.commonParams.cellSize;
        r.onionParams.layers[i].outerRadius *= r.commonParams.cellSize;
      }
      for (size_t i = 0; i < onion.regirOnionRings.size(); ++i)
      {
        r.onionParams.rings[i] = onion.regirOnionRings[i];
      }
    }
    c.frame[0] = g.rx_parity;
    c.frame[1] = g.rx_last_valid ? 1u : 0u;
    c.frame[2] = tables.rx_lamps + tables.rx_tris;
    c.frame[3] = kRxTilesW * kRxTilesH;
    UploadSlice cs = dev.Upload(sizeof(RxConstants), 256);
    if (!cs.cpu)
    {
      return false;
    }
    std::memcpy(cs.cpu, &c, sizeof(c));
    g.rx_cb = cs.gpu;
    // the passes (the tiles' pass on its own small target, its size in its constants)
    float kt[64];
    std::memcpy(kt, constants, sizeof(kt));
    kt[0] = float(kRxTilesW);
    kt[1] = float(kRxTilesH);
    kt[2] = 1.0f / float(kRxTilesW);
    kt[3] = 1.0f / float(kRxTilesH);
    const D3D12_RECT full{0, 0, LONG(w), LONG(h)}, tile_rect{0, 0, LONG(kRxTilesW), LONG(kRxTilesH)};
    auto barrier = [&] {
      for (ID3D12Resource *b : {g.rx_res, g.rx_ris, g.rx_surf, g.rx_light})
      {
        dev.UavBarrier(b);
      }
    };
    barrier();
    bool ok = Trace(dev, two ? Pass::kRx2Ris : Pass::kRxRis, DXGI_FORMAT_R16G16B16A16_FLOAT, tiles, kRxTilesW, kRxTilesH, tile_rect, kt, srvs,
                    srv_count);
    if (!ok)
    {
      refuse("the tiles' pass refused");
    }
    if (ok && two && (parts & 1u))
    {
      // (Mon 7 Dec, part 6) the light cells: a pixel of their target a light slot (the rows that hold slots only). Their
      // time is counted with the initial pass's (the GPU marks follow in order)
      const uint32_t rows = std::min((slots + kRxCellsW - 1) / kRxCellsW, kRxCellsH);
      const D3D12_RECT cell_rect{0, 0, LONG(kRxCellsW), LONG(rows)};
      kt[0] = float(kRxCellsW);
      kt[1] = float(kRxCellsH);
      kt[2] = 1.0f / float(kRxCellsW);
      kt[3] = 1.0f / float(kRxCellsH);
      barrier();
      dev.GpuMark(GpuPass::kPfRxInitial);
      if (!Trace(dev, Pass::kRx2Cells, DXGI_FORMAT_R8_UNORM, cells, kRxCellsW, kRxCellsH, cell_rect, kt, srvs, srv_count))
      {
        ok = false;
        refuse("the light cells' pass refused");
      }
    }
    const Pass kOne[4] = {Pass::kRxInitial, Pass::kRxTemporal, Pass::kRxSpatial, Pass::kRxShade};
    const Pass kTwo[4] = {Pass::kRx2Initial, Pass::kRx2Temporal, Pass::kRx2Spatial, Pass::kRx2Shade};
    for (uint32_t i = 0; i < 4; ++i)
    {
      const Pass p = two ? kTwo[i] : kOne[i];
      barrier();
      dev.GpuMark(i == 0 ? GpuPass::kPfRxInitial : i == 1 ? GpuPass::kPfRxTemporal : i == 2 ? GpuPass::kPfRxSpatial : GpuPass::kPfRxShade);
      if (ok && !Trace(dev, p, DXGI_FORMAT_R16G16B16A16_FLOAT, out, w, h, full, constants, srvs, srv_count))
      {
        ok = false;
        refuse(i == 0 ? "the initial pass refused" : i == 1 ? "the temporal pass refused" : i == 2 ? "the spatial pass refused"
               : "the shade pass refused");
      }
      if (ok && two && i == 1 && (parts & 128u) != 0 && g.rx2_boil_ok)
      {
        // (TRACK B, the ReSTIR check) NVIDIA's boiling filter, at the end of the temporal pass as its guide says: the
        // blocks' average weights (a pixel a 16 x 16 block, on the cells' target; its constants: the blocks' grid, then
        // the picture's size), then the test for every pixel. Their time is counted with the temporal pass's
        const uint32_t bw = (w + 15) / 16, bh = (h + 15) / 16;
        float kb[64];
        std::memcpy(kb, constants, sizeof(kb));
        kb[0] = float(bw);
        kb[1] = float(bh);
        kb[2] = float(w);
        kb[3] = float(h);
        const D3D12_RECT block_rect{0, 0, LONG(bw), LONG(bh)};
        barrier();
        if (bw > kRxCellsW || bh > kRxCellsH ||
            !Trace(dev, Pass::kRx2BoilA, DXGI_FORMAT_R8_UNORM, cells, kRxCellsW, kRxCellsH, block_rect, kb, srvs, srv_count))
        {
          ok = false;
          refuse("the boiling filter's first pass refused");
        }
        barrier();
        if (ok && !Trace(dev, Pass::kRx2BoilB, DXGI_FORMAT_R16G16B16A16_FLOAT, out, w, h, full, constants, srvs, srv_count))
        {
          ok = false;
          refuse("the boiling filter's second pass refused");
        }
      }
    }
    barrier();
    g.rx_frame = ok ? frame : ~0ull;
    if (pt::LogOn())
    {
      static uint32_t s_rx = 0;
      if (s_rx++ % 300 == 0)
      {
        REXLOG_INFO("pdz_pt_full: RTXDI passes {} ({}x{}, {} lights, {} candidates, last frame {})", ok ? "drawn" : "FAILED", w, h,
                    tables.rx_lamps + tables.rx_tris, c.initial.numLocalLightSamples, g.rx_last_valid ? "kept" : "none");
        if (two)
        {
          REXLOG_INFO("pdz_pt_full: ReSTIR DI done properly: parts {}, history {}, {} light slots in {} cells (smallest {} cm), {} BRDF pick",
                      parts, c.temporal.maxHistoryLength, slots, slots / std::max(c.regir.commonParams.lightsPerCell, 1u),
                      pt::RestirDi2CellCm(), c.initial.numBrdfSamples);
        }
      }
    }
    return ok;
#else
    (void)dev, (void)out, (void)tiles, (void)cells, (void)w, (void)h, (void)constants, (void)srvs, (void)srv_count;
    return false;
#endif
  }

#if defined(PDZ_HAVE_SHARC)
  namespace
  {
    // the cache's three buffers, new and empty (the old ones, if any, are let go once the GPU is done with them)
    void SharcBuffers(NativeDevice &dev)
    {
      for (ID3D12Resource **b : {&g.sh_hash, &g.sh_acc, &g.sh_res})
      {
        if (*b)
        {
          dev.ReleaseLater(*b);
          *b = nullptr;
        }
      }
      // SHaRC's empty state is all zero: the buffers are made here with memory the system clears (the device's own
      // CreateBuffer asks for memory that is not cleared)
      const uint64_t entries = uint64_t(kShResolveW) * kShResolveH;
      const auto uav = [&](uint64_t bytes, const wchar_t *name) -> ID3D12Resource * {
        D3D12_HEAP_PROPERTIES props{};
        props.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ID3D12Resource *r = nullptr;
        if (FAILED(dev.device()->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                         IID_PPV_ARGS(&r))))
        {
          return nullptr;
        }
        r->SetName(name);
        return r;
      };
      g.sh_hash = uav(entries * 8, L"pdz_pt_full SHaRC hash keys");
      g.sh_acc = uav(entries * 16, L"pdz_pt_full SHaRC sums");
      g.sh_res = uav(entries * 16, L"pdz_pt_full SHaRC kept light");
      g.sh_gen = g.st_gen;
      g.sh_frame = ~0ull;
    }
  } // namespace
#endif
  // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) RTX Remix's NEE cache (the HLSL: the NEE cache's section of kPfCommon and
  // kPfNeeUpdate, adapted from Remix, MIT). Once a frame, before the trace: the cells take in last frame's finds. The cells
  // are emptied for another level and when the glow list's pieces change (a triangle's number is its place in that list)
  bool NeeRun(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE target, const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs,
              uint32_t srv_count)
  {
    if (!pt::NeeCacheOn() || g.inset_on || !target.ptr || !EnsurePfShaders(dev))
    {
      return false;
    }
    const uint64_t frame = dev.frame_index();
    if (g.nee_frame == frame)
    {
      return true; // (once a frame)
    }
    NeeCompile();
    pt::Tables tables;
    if (!g.nee_ok || !EnsurePtShaders(dev) || !pt::FrameTables(dev, g.all_keys, g.tags, tables) || !tables.glow_count || !tables.glows ||
        !tables.nee_list)
    {
      return false;
    }
    bool clear = false;
    if (!g.nee_cell || !g.nee_task)
    {
      const auto uav = [&](uint64_t bytes, const wchar_t *name) -> ID3D12Resource * {
        D3D12_HEAP_PROPERTIES props{};
        props.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ID3D12Resource *r = nullptr;
        if (FAILED(dev.device()->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                         IID_PPV_ARGS(&r))))
        {
          return nullptr;
        }
        r->SetName(name);
        return r;
      };
      const uint64_t cells = uint64_t(kNeeW) * kNeeH;
      if (!g.nee_cell)
      {
        g.nee_cell = uav(cells * 128, L"pdz_pt_full NEE cache cells");
      }
      if (!g.nee_task)
      {
        g.nee_task = uav(cells * 256, L"pdz_pt_full NEE cache tasks");
      }
      if (!g.nee_cell || !g.nee_task)
      {
        g.nee_ok = false;
        return false;
      }
      clear = true;
    }
    // (Tue 15 Dec night) the rule of what the cells remember changed (pdz_pt_nee_ask_new_Tue15Dec, the trusted finds): they begin again
    static uint32_t s_nee_rule = 0;
    const uint32_t nee_rule = pt::NeeCacheTest() & (128u | 1024u);
    clear = clear || nee_rule != s_nee_rule;
    s_nee_rule = nee_rule;
    if (g.nee_gen != g.st_gen || g.nee_layout != tables.nee_layout)
    {
      clear = true;
      g.nee_gen = g.st_gen;
      g.nee_layout = tables.nee_layout;
      if (g.nee_clears++ < 12 || g.nee_clears % 256 == 0)
      {
        REXLOG_INFO("pdz_pt_full: NEE cache emptied (a new level, or the glow list's pieces changed; {} times so far): {} glowing pieces",
                    g.nee_clears, tables.glow_count);
      }
    }
    g.nee_clear = clear;
    ++g.nee_count;
    float k[64];
    std::memcpy(k, constants, sizeof(k));
    k[0] = float(kNeeW);
    k[1] = float(kNeeH);
    k[2] = 1.0f / float(kNeeW);
    k[3] = 1.0f / float(kNeeH);
    const D3D12_RECT r{0, 0, LONG(kNeeW), LONG(kNeeH)};
    dev.UavBarrier(g.nee_cell);
    dev.UavBarrier(g.nee_task);
    g.nee_running = true;
    const bool ok = Trace(dev, Pass::kPfNeeUpdate, DXGI_FORMAT_R8_UNORM, target, kNeeW, kNeeH, r, k, srvs, srv_count);
    g.nee_running = false;
    dev.UavBarrier(g.nee_cell);
    dev.UavBarrier(g.nee_task);
    g.nee_frame = ok ? frame : ~0ull;
    static uint32_t s_fail = 0;
    if (!ok && s_fail++ < 4)
    {
      REXLOG_WARN("pdz_pt_full: the NEE cache's update not drawn (the trace goes on without the cache)");
    }
    return ok;
  }
  // (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA's SHaRC radiance cache (offline/sharc_glue_Mon07Dec.hlsli,
  // offline/sharc_passes_Mon07Dec.hlsl)
  bool SharcReady(NativeDevice &dev)
  {
#if defined(PDZ_HAVE_SHARC)
    if (g.sh_tried)
    {
      return g.sh_ok;
    }
    g.sh_tried = true;
    const bool can = SharcCan(dev);
    const uint32_t found = SharcPrograms(); // (Fri 18 Dec, item A: once; the start's pipelines may have loaded them already)
    if (can && found == 7)
    {
      SharcBuffers(dev);
    }
    g.sh_ok = can && found == 7 && g.sh_hash && g.sh_acc && g.sh_res;
    REXLOG_INFO("pdz_pt_full: SHaRC {} ({} of 7 programs in this build; shader model 6.6 with 64-bit and 16-bit operations: {}; {} entries, {} MB)",
                g.sh_ok ? "ready" : "NOT ready", found, can ? "yes" : "NO", kShResolveW * kShResolveH,
                g.sh_ok ? uint64_t(kShResolveW) * kShResolveH * 40 / (1024 * 1024) : 0);
    return g.sh_ok;
#else
    (void)dev;
    return false;
#endif
  }

  bool SharcRun(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE update, uint32_t uw, uint32_t uh, D3D12_CPU_DESCRIPTOR_HANDLE resolve,
                const float *constants, const D3D12_CPU_DESCRIPTOR_HANDLE *srvs, uint32_t srv_count)
  {
#if defined(PDZ_HAVE_SHARC)
    // (Fri 11 Dec, TRACK C) the path tracing's root signature first (EnsurePtShaders makes it): since p41 this runs before the
    // first trace of a level start, and the two pipelines below were made with no root signature: they failed at once and the
    // failure was kept, so SHaRC never ran ('PSO 39 / 40 format 61 failed', every p41 build with the SDK)
    if (!pt::SharcOn() || g.inset_on || !EnsurePtShaders(dev) || !g.root_pt || !SharcReady(dev) || !update.ptr || !resolve.ptr || !uw || !uh)
    {
      return false;
    }
    const uint64_t frame = dev.frame_index();
    if (g.sh_frame == frame)
    {
      return true; // (once a frame)
    }
    // (the two passes' pipelines are made on worker threads: nothing of the cache is drawn until both are there)
    ID3D12PipelineState *const pu = PsoLater(dev, uint32_t(Pass::kShUpdate), DXGI_FORMAT_R8_UNORM);
    ID3D12PipelineState *const pr = PsoLater(dev, uint32_t(Pass::kShResolve), DXGI_FORMAT_R8_UNORM);
    if (!pu || !pr)
    {
      return false;
    }
    // another level (the kept level scene's generation): the cache holds the last level's light at these places: emptied
    if (g.sh_gen != g.st_gen)
    {
      SharcBuffers(dev);
      if (!g.sh_hash || !g.sh_acc || !g.sh_res)
      {
        g.sh_ok = false;
        return false;
      }
      REXLOG_INFO("pdz_pt_full: SHaRC emptied for a new level");
    }
    // the main camera's world position, from the frame's world -> view rows (the voxels' sizes hang on it)
    float cam[3] = {};
    for (uint32_t r = 0; r < 3; ++r)
    {
      for (uint32_t c = 0; c < 3; ++c)
      {
        cam[c] -= g.cbx[r * 4 + c] * g.cbx[r * 4 + 3];
      }
    }
    const bool follows = g.sh_frame != ~0ull && g.sh_frame + 1 == frame;
    std::memcpy(g.sh_cam_prev, follows ? g.sh_cam : cam, sizeof(cam));
    std::memcpy(g.sh_cam, cam, sizeof(cam));
    ++g.sh_count;
    const auto barrier = [&]() {
      for (ID3D12Resource *b : {g.sh_hash, g.sh_acc, g.sh_res})
      {
        dev.UavBarrier(b);
      }
    };
    float k[64];
    std::memcpy(k, constants, sizeof(k));
    const auto sized = [&](uint32_t w, uint32_t h) {
      k[0] = float(w);
      k[1] = float(h);
      k[2] = 1.0f / float(w);
      k[3] = 1.0f / float(h);
    };
    g.sh_running = true;
    barrier();
    sized(uw, uh);
    const D3D12_RECT ur{0, 0, LONG(uw), LONG(uh)};
    bool ok = Trace(dev, Pass::kShUpdate, DXGI_FORMAT_R8_UNORM, update, uw, uh, ur, k, srvs, srv_count);
    barrier();
    sized(kShResolveW, kShResolveH);
    const D3D12_RECT rr{0, 0, LONG(kShResolveW), LONG(kShResolveH)};
    ok = ok && Trace(dev, Pass::kShResolve, DXGI_FORMAT_R8_UNORM, resolve, kShResolveW, kShResolveH, rr, k, srvs, srv_count);
    barrier();
    g.sh_running = false;
    g.sh_frame = ok ? frame : ~0ull;
    static uint32_t s_fail = 0;
    if (!ok && s_fail++ < 4)
    {
      REXLOG_WARN("pdz_pt_full: SHaRC's passes not drawn (the paths go on as before)");
    }
    if (pt::LogOn())
    {
      static uint32_t s_sh = 0;
      if (s_sh++ % 300 == 0)
      {
        REXLOG_INFO("pdz_pt_full: SHaRC passes {} (update {}x{} paths, camera ({:.0f} {:.0f} {:.0f}), last frame {})", ok ? "drawn" : "FAILED", uw,
                    uh, cam[0], cam[1], cam[2], follows ? "kept" : "none");
      }
    }
    return ok;
#else
    (void)dev, (void)update, (void)uw, (void)uh, (void)resolve, (void)constants, (void)srvs, (void)srv_count;
    return false;
#endif
  }
} // namespace pdz::native::fxrt
