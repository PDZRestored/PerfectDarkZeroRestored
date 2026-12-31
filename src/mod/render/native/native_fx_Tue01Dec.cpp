// Native renderer: the effects lab (native_fx_Tue01Dec.h). OFF by default.
//
// Light pass (before Rare's sun / ambient draw): copies of the draw's depth (slot 2, the G-buffer pass's depth, guest
// 20e4 values) and G-buffer normals (slot 0: view-space xy * 0.5 + 0.5, z rebuilt, w = flip); pass 1 writes raw AO (r)
// and contact light (g) at the light buffer's size, pass 2 blurs the AO (depth-aware 4 x 4) and keeps g. Rare's view
// space here (the sun / ambient shader's own maths): z = c0.w / (d + c0.z) (negative: the camera looks down -z), x / y =
// ndc * c0.xy * z (x right, y up); normals face +z; c[2] = the direction towards the sun.
// Post (at the scene copy): SSR from the same copies and a copy of the back buffer; the debug views.
#include "native_streamline_Sat05Dec.h"
#include "native_fx_Tue01Dec.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h> // (Sat 5 Dec, batch 2) the level's name (the vault exception)

#include "../game_pace.h"
#include "native.h"
#include "native_dlss_Fri04Dec.h"
#include "native_fx_rt_Tue01Dec.h"
#include "native_manga_Tue01Dec.h"
#include "native_passes.h"
#include "native_pt_Wed02Dec.h"
#include "native_pt_data_Mon07Dec.h"
#include "native_pt_glow_objects_Mon07Dec.h"
#include "native_pt_sky_Fri04Dec.h"

REXCVAR_DECLARE(bool, pdz_test_freeze_Tue01Dec);
REXCVAR_DECLARE(int32_t, pdz_test_mark);
#include "native_textures.h"
#include "../../snap_aim_Sat19Dec.h" // (Sat 19 Dec) snap aim's depth points
#include "../../rare_snow_Mon21Dec.h" // (Mon 21 Dec, snow job part 3) pdz::snow::TracedShown

REXCVAR_DEFINE_STRING(pdz_pt_dlss_quality_Fri04Dec, "quality", "Graphics",
                      "Path tracing with DLSS Ray Reconstruction: how large the scene is drawn and traced before DLSS brings it up to "
                      "the full size: dlaa = full size, quality = two thirds, balanced, performance = half, ultra = a third; auto = "
                      "between performance and dlaa, as large as the graphics card manages in pdz_pt_dlss_target_ms_Sat05Dec (it "
                      "changes in steps, seldom). The menus and the HUD are always drawn at full size")
    .allowed({"dlaa", "quality", "balanced", "performance", "ultra", "auto"})
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_dlss_target_ms_Sat05Dec, 0.0, "Graphics",
                      "Path tracing, pdz_pt_dlss_quality_Fri04Dec = auto: the graphics card's time for one frame that the scene's "
                      "size is chosen to hold, in ms (0 = 16.7, the time for 60 frames a second)")
    .range(0.0, 100.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sky_flash_log_Fri11Dec, false, "Testing",
                    "Full path tracing (Fri 11 Dec, testing): logs Rare's sun, shadow-side, sky and ground colours (the sun / "
                    "ambient draw's c1, c3, c5, c6) whenever one of them changes: how Rare's firework flashes reach its lighting")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_la_log_Thu10Dec, false, "Testing",
                    "Full path tracing (Thu 10 Dec, testing): every 60 frames, logs Rare's adapted luminance La (the value its "
                    "tone map EDCCE21F reads, its eye adaptation) beside the traced picture's exposure. One GPU round trip each time")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_auto_log_Sat05Dec, false, "Testing",
                    "Path tracing, pdz_pt_dlss_quality_Fri04Dec = auto: every 5 seconds one log line with the size and the card's time")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_jitter_Fri04Dec, true, "Testing",
                    "Path tracing with DLSS: the scene is drawn a fraction of a pixel off, differently each frame (what DLSS needs for fine "
                    "detail). Only the drawing: the game's camera and aim don't move")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_dlss_jitter_flip_Fri04Dec, 0, "Testing", "Path tracing with DLSS: 1 = the shift told the wrong way round in x, 2 = in y, 3 = both")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 15 Dec night) OFF by default: the softness is a measure of ours on Rare's painted picture, and it came in one picture at a
// time after a level start: the reflections went dull after a while on the screen (the Falcon 2, the club's panes)
REXCVAR_DEFINE_BOOL(pdz_pt_full_refl_soft_Fri04Dec, false, "Render",
                    "(OFF since Tue 15 Dec night) Full path tracing: a surface reflects its surroundings as sharply as the reflection picture the game "
                    "painted for it (hard-edged on car paint, soft on concrete and wet floors). Off = as sharp as a mirror")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_mips_Fri04Dec, true, "Render",
                    "DLSS: textures keep the detail they have at the full size while the scene is drawn smaller")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_rr_prefilter_Sun06Dec, 1, "Render",
                     "Path tracing with Ray Reconstruction: the traced light it is given. 1 = carried over a few frames first (sharper "
                     "floors and walls; watch for trails behind moving lights), 0 = one path a pixel as traced (NVIDIA's way, softer "
                     "here), 2 = also through the game's own spatial filter")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_gun_motion_Sun06Dec, false, "Render",
                    "Path tracing with Ray Reconstruction: the gun and the hands tell it how they moved (their own place last frame), "
                    "and where that is not known the picture there follows at once. Off = they had no motion of their own, and a "
                    "reload or the gun's sway left a see-through second gun behind")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gun_steady_Mon07Dec, false, "Testing",
                    "TESTING (Mon 7 Dec, part 3, THE GHOST GUN): the first-person gun and hands are kept out of Ray Reconstruction (it "
                    "is given the world behind them, so its memory never holds a gun to leave behind: the ghost cannot happen), and "
                    "their traced light is steadied by our own filter on the gun's own pixels (5 x 5, last ~66 frames, its colour "
                    "this frame's). Same brightness as Ray Reconstruction's gun, but grainier: a test of the ghost's cause, not for "
                    "play. Off = the gun goes through Ray Reconstruction as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_gun_out_Sun06Dec, false, "Testing",
                    "Path tracing with Ray Reconstruction: the gun and the hands are kept out of it. It is given the world behind "
                    "them (traced), and they are laid over its picture afterwards. Off = they went through it, and a reload or the "
                    "gun's sway could leave a see-through second gun, barrel or hand behind")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gun_test_once_Tue22Dec, true, "Render",
                    "Full path tracing (Tue 22 Dec night, the tester 18:24 to 18:51, marks 589 to 592: the frame rate falls close up to "
                    "a door, an intercom, a lock, a vehicle): 'is this pixel the gun or the hands' is worked out once a frame for "
                    "each scene pixel and read from there by the picture pass after Ray Reconstruction. The test sends a ray from "
                    "the eye for every pixel nearer than 70 cm, and that pass asked it up to 14 times for every pixel of the "
                    "full-size picture (the lamp flicker's own pixel and the 9 reads of its share, the 4 of the gun's lay-over), "
                    "so a view filled by a surface nearer than 70 cm cost 8 to 14 ms more. The picture is the same. Off = asked "
                    "every time, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_near_once_Wed23Dec, true, "Render",
                    "Full path tracing (Wed 23 Dec, the fixes job, item 1: the last 3 to 4 ms close up at marks 589 to 591): 'is the "
                    "surface at this pixel the world or the gun' is worked out once a frame for each scene pixel, before the trace, "
                    "and read by the trace, the reflections, the exposure, Ray Reconstruction's guides and the gun test. Each of them "
                    "sent the same ray from the eye for every pixel nearer than 70 cm. The picture is the same. Off = each pass sends "
                    "its own ray, as in g7")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_spec_albedo_Sun06Dec, true, "Render",
                    "Path tracing with Ray Reconstruction: its reflectance guide is each surface's whole specular reflectance (Rare's "
                    "highlight colour and strength, by roughness and angle), as NVIDIA's guide asks, so Rare's highlights are kept as "
                    "detail. Off = only surfaces glossy enough to show traced reflections have one")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_dlss_mip_extra_Sun06Dec, -1.0, "Render",
                      "Path tracing with DLSS: added to the textures' detail level bias (NVIDIA's guide: -1; 0 = as before)")
    .range(-2.0, 0.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_vision_Sat05Dec, true, "Render",
                    "Full path tracing: the traced reflections go into the scene's picture before the game's vision filter (the "
                    "threat detector's tint and outlines), so the filter tints them like the rest of the picture. Off = as "
                    "before: added after the filter, untinted")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_post_log_Sat05Dec, false, "Render",
                    "Full path tracing, testing: log the order of the game's full-screen picture passes (program, the size and "
                    "address of the picture each reads) whenever the order changes (a vision mode adds its own). Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_one_surface_Fri04Dec, true, "Render",
                    "Full path tracing: the light a surface reflects is taken from its own colour, as on a real surface. Off = "
                    "the reflection is added on top of the fully lit surface (floors look covered by a pale layer)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_fine_normals_Fri04Dec, true, "Render",
                    "Full path tracing: the direction each surface faces is kept in 16 bits instead of the game's 8, so reflections "
                    "in glass, metal and polished floors are free of waves and steps. Takes effect at the next start")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_spec_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 1): Ray Reconstruction's inputs as NVIDIA's DLSS-RR programming guide asks. "
                    "The reflectance guide by the guide's own EnvBRDFApprox2; a table material's own roughness (no rules); "
                    "albedos below half an 8-bit step are none (as Remix); and the reflection's motion left to Ray "
                    "Reconstruction from the reflected ray's length and the camera's matrices (no jitter), as Remix does, "
                    "instead of the motion we work out. Off = today's inputs")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gun_mirror_guides_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 2): the first-person gun's glass and chrome give Ray Reconstruction their own "
                    "guides, the way RTX Remix makes a mirror's: its own normal and roughness, its own motion (its triangles' place "
                    "last frame), and what it reflects counted as its own colour, so the reflection goes where the gun goes "
                    "(no second layer drifting out of line). Ray Reconstruction is then told how reflections move, also with "
                    "pdz_pt_rr_spec_Mon07Dec on. Off = today's guides")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_delta_layers_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 2): the materials the data table marks as a perfect mirror (the club's mirror "
                    "ball) or clear thin glass (the club's front windows) are done the way RTX Remix does them (primary surface "
                    "replacement): one exact mirror ray, Fresnel by the table's metal or glass, and Ray Reconstruction's guides "
                    "made from what the mirror shows. Needs pdz_pt_data_tables_Mon07Dec on. Off = today's rule")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_psr_radiance_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 3): what a mirror or clear glass of the delta layers (pdz_pt_delta_layers_Mon07Dec) "
                    "reflects keeps its whole light, as RTX Remix's primary surface replacement does (no limit on a reflected "
                    "ray), so the city's lit windows and the moon shine in the club's windows as bright as they are. Off = one "
                    "reflected ray carries at most twice full white (the limit every other reflection keeps)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_before_transparency_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 1): Ray Reconstruction is given the picture as it was before Rare's "
                    "see-through layers (smoke, sparks, glows, glass, water), with the same traced reflections: NVIDIA's "
                    "'colour before transparency' guide, so it tells Rare's effects from noise (ghosting or vanishing "
                    "particles). Off = no such guide")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_particles_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec, TRACK B): Rare's small effects (dust motes in sunlight, sparks, smoke wisps, laser "
                    "lines far away) survive Ray Reconstruction: where Rare's see-through effects changed the picture this frame, "
                    "Ray Reconstruction is told to follow this frame's picture there (its responsivity mask), the standard way "
                    "(AMD FSR 2's automatic reactive mask: the picture before and after the see-through layers, tonemapped, their "
                    "largest difference, nothing below 0.2, at most 0.9). Glass and water (they write depth) are left out. "
                    "Ray Reconstruction's own picture is not changed (unlike pdz_pt_rr_before_transparency_Mon07Dec, rejected: "
                    "the mirror-ball flash). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_seethrough_steps_Wed16Dec, 1, "Testing",
                     "With pdz_pt_seethrough_light_Wed16Dec: how many filter steps the averaged light gets (0 to 2; each costs time)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_seethrough_light_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B7), with Ray Reconstruction: Rare's distorting glass (dirty and frosted panes) draws a "
                    "shifted copy of the half-finished scene behind it. That copy is lit by one path a pixel (Ray Reconstruction comes "
                    "at the end of the frame), so such a pane showed single white pixels. On: the part of the copy that is light given back gets "
                    "the light averaged over frames and neighbours instead; texture detail, glow and highlights stay. Worked out only in frames where such a pane is "
                    "drawn; water is left out. Off = the raw copy")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_rr_particles_show_Wed09Dec, 0, "Render",
                     "(testing, Wed 9 Dec 12:50, TRACK B) what pdz_pt_rr_particles_Wed09Dec's mask shows (DLSS view 10): 0 the "
                     "mask; 1 the two pictures' largest difference x 4, before the 0.2 threshold; 2 the picture before Rare's "
                     "see-through layers (tonemapped); 3 the picture after them (tonemapped)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_before_transparency_view_Mon07Dec, false, "Testing",
                    "Testing (with pdz_pt_rr_before_transparency_Mon07Dec): Ray Reconstruction is given the picture before Rare's "
                    "see-through layers as its picture too (no smoke, sparks, glows, glass or water should show; the rest unchanged)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_refl_motion_Fri04Dec, true, "Render",
                    "Full path tracing, DLSS: Ray Reconstruction is told how each reflected picture moves across the screen. Off = it "
                    "works that out itself from how far away the reflected thing is")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_motion_Fri04Dec, true, "Testing",
                    "Path tracing with DLSS: how far each pixel moved comes from Rare's own motion picture (characters, the gun and the hands "
                    "included). Off: from the camera and the traced scene alone")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_dlss_view_Fri04Dec, 0, "Testing",
                     "Path tracing with Ray Reconstruction, testing: show one of its guides: 1 = surface directions, 2 = motion, 3 = depth, 4 = "
                     "diffuse colour, 5 = reflectance, 6 = the reflected ray's length, 7 = roughness, 9 = the reflections' motion, 10 = where the picture follows faster, "
                     "11 = moving models white (with pdz_pt_noise_models_Tue08Dec)")
    .range(0, 11)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_noise_part_Tue08Dec, 0, "Testing",
                     "Path tracing, testing (Tue 8 Dec, TRACK B): with pdz_pt_noise_measure_Mon07Dec, the measurement's 'bounced light' or "
                     "'glowing surfaces' is ONE PART of that source alone (where a speckle is made). Bounced light: 1 = the sky a bounce "
                     "ray reaches, 2 = the light cache's answer, 3 = the sun / moon at the bounce's surface, 4 = the lamps there. Glowing "
                     "surfaces: 6 = a glow card the bounce ray meets, 7 = a glowing surface it meets, 8 = the glow picks at the surface "
                     "seen, 9 = the NEE cache's pick, 10 = the glow objects' light at the bounce's surface. 0 = the whole source. The "
                     "picture itself is never changed")
    .range(0, 10)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_noise_dump_Tue08Dec, "", "Testing",
                      "Path tracing, testing (Tue 8 Dec, TRACK B): with pdz_pt_noise_measure_Mon07Dec, each measurement's per-point "
                      "sums are also written to a file: this text + a three-digit count + .f32 (for example "
                      "D:/scratch/noise/run_ gives run_001.f32). 8 numbers (points across, points down, sources, frames, Ray "
                      "Reconstruction's frames, 1 = ReSTIR's reuse measured + 2 = the glass pass measured, 1 = moving models marked, blocks), then for each block (the "
                      "sums; the brightest sample: colour and brightness; the frames above 0.25 x / 1 x / 4 x white and the frames it was a "
                      "speckle), each of the sources and each "
                      "point 4 numbers (the sum, the sum of squares, the last frame's value, the sum of squared changes "
                      "from frame to frame), all 32-bit floats. Empty = no file")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_ao_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): screen-space ambient occlusion (horizon samples from the G-buffer depth "
                    "and normals, blurred) into ONLY the ambient term of Rare's sun / ambient light pass: direct sun, "
                    "local lights, emissives and fog are untouched. A modern look, not the 90s preset's. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_ao_strength_Tue01Dec, 1.5, "Render", "Effects lab: ambient occlusion strength, 0..2")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_ao_radius_m_Tue01Dec, 1.0, "Render", "Effects lab: ambient occlusion radius in metres")
    .range(0.1, 5.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_contact_shadows_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): contact shadows: short screen-space rays towards the sun, into ONLY the "
                    "sun's visibility in Rare's sun / ambient light pass (fine shadows where Rare's shadow maps blur). "
                    "Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_contact_shadows_m_Tue01Dec, 0.4, "Render", "Effects lab: contact shadow ray length in metres")
    .range(0.05, 3.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_ssr_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): screen-space reflections on glossy surfaces (Rare's own G-buffer gloss), "
                    "of the finished picture, before the HUD; where the ray leaves the screen Rare's picture stays. Off "
                    "= nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_ssr_strength_Tue01Dec, 0.6, "Render", "Effects lab: screen-space reflection strength, 0..1")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_rt_reflections_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): ray-traced mirror reflections on the surfaces Rare marks glossy (its G-buffer "
                    "exponent: stronger and sharper on smoother surfaces), of the level, props and characters the main "
                    "view drew. A hit inside Rare's own picture takes Rare's shading; off screen a grey surface lit by "
                    "Rare's sky, ground and sun. Water (Rare's planar reflection) and other forward surfaces stay Rare's. "
                    "Needs DXR 1.1 and must be on when the game starts. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_rt_reflections_strength_Tue01Dec, 0.8, "Render", "Effects lab: RT reflection strength, 0..1")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_rt_reflections_gloss_from_Tue01Dec, 24.0, "Render",
                      "Effects lab (advanced): Rare's specular exponent from which a surface starts to mirror (the "
                      "mirror grows to full at pdz_fx_rt_reflections_gloss_full_Tue01Dec). The 90s preset uses 8 / 64")
    .range(0.0, 255.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_rt_reflections_gloss_full_Tue01Dec, 112.0, "Render",
                      "Effects lab (advanced): Rare's specular exponent at which a surface mirrors fully")
    .range(1.0, 255.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_rt_local_shadows_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): ray-traced hard shadows from Rare's local lights (torches, lamps, spots): one "
                    "ray per pixel to each of the frame's first N lights, multiplied into that light's own contribution "
                    "in the light buffer. Needs DXR 1.1 and must be on when the game starts. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_fx_rt_local_shadows_lights_Tue01Dec, 4, "Render",
                     "Effects lab: how many local lights a frame get ray-traced shadows (the nearest ones; a light keeps "
                     "its shadow while it stays among the near ones, and shadows fade in / out)")
    .range(1, 32)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_rtao_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): ray-traced ambient occlusion (4 short rays a pixel against the captured "
                    "scene, blurred) into the same place as pdz_fx_ao_Tue01Dec: only the ambient term. Needs DXR 1.1 "
                    "and must be on when the game starts. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_cg90_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): the \"90s CG\" preset: ray-traced mirror reflections + ray-traced local-light "
                    "shadows, Rare's bloom as it is, no AO. Must be on when the game starts. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 2 Dec, Part 7) the late-90s SGI render style: the 90s CG preset renamed and rebuilt. pdz_fx_cg90_Tue01Dec is still
// accepted (either switch turns it on). Its pieces below; the older cg90 pieces (spec boost, rim, rim tint) still apply.
REXCVAR_DEFINE_BOOL(pdz_fx_sgi_Wed02Dec, false, "Render",
                    "WORK IN PROGRESS (stopped, off): late-90s SGI render style: ray-traced reflections that replace Rare's surface by its gloss and the "
                    "viewing angle (only truly polished things are mirror-sharp, matt stays matt), chrome and wet sheen "
                    "on characters and metal, embossed surfaces from Rare's own normal maps, a cool fill / warm key "
                    "colour grade with deep contrast, glowing lights, a coloured rim on characters, crisp ray-traced "
                    "shadows from local lights. Needs DXR 1.1 and must be on when the game starts. Off = nothing "
                    "(pdz_fx_cg90_Tue01Dec, the old name, also turns it on)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_sgi_bump_Wed02Dec, 0.6, "Render",
                      "SGI style: Rare's normal-map relief made stronger (embossed stone, wood, fabric), clamped so it never "
                      "sparkles, 0..2")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_sgi_sheen_Wed02Dec, 0.7, "Render",
                      "SGI style: a tight chrome / wet sheen on characters and on Rare's glossy materials, 0..2")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_sgi_glow_Wed02Dec, 0.6, "Render",
                      "SGI style: a halo round lights, lamps and bright emissive surfaces (from the picture's brightest "
                      "parts), 0..2")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_sgi_grade_Wed02Dec, 0.75, "Render",
                      "SGI style: the colour grade: cool blue / purple shadows and fill, warm orange key light, deep "
                      "contrast with near-black shadows, 0..1 (never haze, never the fog)")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_sgi_floor_Wed02Dec, 0.6, "Render",
                      "SGI style: polished floors stay reflective even seen from above (the mirror's least share on a "
                      "polished floor), 0..1")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_cg90_grade_Tue01Dec, 0.6, "Render",
                      "90s CG preset: a grade of the picture, richer colour and a gentle contrast curve, 0 = none .. 1")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_cg90_spec_boost_Tue01Dec, 3.0, "Render",
                      "90s CG preset (late-90s CG render style, Tue 1 Dec): Rare's own specular made brighter in the sun "
                      "and local light passes (1 = Rare's), so armour, helmets, guns and metal get a plastic or chrome glint")
    .range(0.0, 8.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_cg90_spec_tightness_Tue01Dec, 1.5, "Render",
                      "90s CG preset: Rare's specular power multiplied by this (1 = Rare's): tighter, smaller highlights")
    .range(0.25, 8.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_cg90_rim_Tue01Dec, 0.55, "Render",
                      "90s CG preset: a smooth coloured rim light round characters and props (where a surface turns "
                      "away against a farther background), 0 = none")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_fx_cg90_rim_tint_Tue01Dec, "-1", "Render",
                      "90s CG preset: the rim light's colour as \"r g b\" (0..1 each), or -1 = automatic: the level's "
                      "sky light and sun colours, brightened")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_cg90_reflection_strength_Tue01Dec, 1.6, "Render",
                      "90s CG preset: the ray-traced reflection's strength on polished surfaces (1 = the effects lab's "
                      "half blend; higher replaces more of Rare's surface, up to 80 %)")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_fx_view_x_sign_Tue01Dec, -1, "Debug",
                     "Effects lab (styles fix, Tue 1 Dec): the sign of view x against the screen's u in the lab's maths "
                     "(+1 = Rare's light shaders' own, from their c[20]; -1 = the lab's first convention). Must agree with "
                     "Rare's normals and light positions; check view: pdz_fx_debug_Tue01Dec 3 (green = agrees)")
    .range(-1, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_fx_debug_Tue01Dec, 0, "Debug",
                     "Effects lab (testing): 0 = normal, 1 = ambient occlusion only (grey), 2 = contact light only, "
                     "3 = Rare's gloss (left) and the conventions check (right), 4 = SSR hits only, 5 = RT reflection "
                     "only (blue tint = the hit was off screen), 6 = the RT scene check (a primary ray: green = it agrees with the G-buffer), 7 = the 90s preset's rim inputs (red = a "
                     "character pixel, green = the rim, blue = object ids present)")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_log_Tue01Dec, false, "Debug", "Effects lab: a diagnostic line every 600 frames")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::reflview
{
  bool PlaneY(float &y); // reflection_own_view_Wed25Nov.cpp
}
namespace pdz::native::pt
{
  bool RrSpecAlbedoOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_spec_albedo_Sun06Dec); }
  bool RrSpecOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_spec_Mon07Dec); }
  bool RrBeforeTransparencyOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_before_transparency_Mon07Dec); }
  bool SeeThroughLightOn() { return FullOn() && REXCVAR_GET(pdz_pt_seethrough_light_Wed16Dec); } // (Wed 16 Dec, B7)
  bool RrParticlesOn() { return FullOn() && (REXCVAR_GET(pdz_pt_rr_particles_Wed09Dec) || pt::Recommended("pdz_pt_rr_particles_Wed09Dec")); } // (p40: in the preset) // (Wed 9 Dec, TRACK B)
  // (Wed 9 Dec, TRACK B) the picture before Rare's see-through layers is wanted (the rejected guide, or the particles' mask)
  bool BeforeSeeThroughWanted() { return RrBeforeTransparencyOn() || RrParticlesOn(); }
  bool GunMirrorGuidesOn() { return FullOn() && (REXCVAR_GET(pdz_pt_gun_mirror_guides_Mon07Dec) || pt::Recommended("pdz_pt_gun_mirror_guides_Mon07Dec")); }
  bool DeltaLayersOn() { return FullOn() && (REXCVAR_GET(pdz_pt_delta_layers_Mon07Dec) || pt::Recommended("pdz_pt_delta_layers_Mon07Dec")); }
  bool PsrRadianceOn() { return DeltaLayersOn() && (REXCVAR_GET(pdz_pt_psr_radiance_Mon07Dec) || pt::Recommended("pdz_pt_psr_radiance_Mon07Dec")); } // (Mon 7 Dec, part 3)
  bool RrGunOutOn() { return FullOn() && (REXCVAR_GET(pdz_pt_rr_gun_out_Sun06Dec) || REXCVAR_GET(pdz_pt_gun_steady_Mon07Dec)); }
  bool GunSteadyOn() { return FullOn() && REXCVAR_GET(pdz_pt_gun_steady_Mon07Dec); } // (Mon 7 Dec, part 3, the ghost gun)
  bool RrGunMotionOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_gun_motion_Sun06Dec); }
} // namespace pdz::native::pt
bool PdzCoverDrawnDepthWanted_Fri18Dec(); // (cover4_Tue01Dec.cpp, item I)
int PdzCoverDrawnAreaPx_Sat19Dec();       // (cover4_Tue01Dec.cpp) the area's reach each way, in pixels of a 1280x720 picture
namespace pdz::native::fx
{
  // (Thu 10 Dec, the owner 12:57) Rare's own eye adaptation: its exposure loop (8156AB53) eases La toward the scene's luminance each
  // frame and its tone map (EDCCE21F) multiplies the picture by clamp(La, 0.2, 2.0) / La. The texture the tone map reads La from,
  // noted at that draw (the frame it was noted: a texture not noted lately is not used)
  namespace
  {
    HostTexture *g_la_tex = nullptr;
    uint64_t g_la_frame = ~0ull;
    float g_la_uv[2] = {0.0f, 0.0f}; // (the tone map's c[4].xy)
    ID3D12Resource *g_la_rb = nullptr;
    float HalfBits(uint16_t h)
    {
      const uint32_t e = (h >> 10) & 31u, m = h & 1023u;
      const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? 65504.0f : std::ldexp(float(m | 1024u), int(e) - 25);
      return (h & 0x8000u) ? -v : v;
    }
    // (testing, pdz_pt_rare_la_log_Thu10Dec) the first texel of a texture, read back at once (one GPU round trip)
    bool FirstTexel(NativeDevice &dev, ID3D12Resource *res, D3D12_RESOURCE_STATES &state, float out[4], float u = 0.0f, float v = 0.0f)
    {
      out[0] = out[1] = out[2] = out[3] = -1.0f;
      if (!res || !dev.in_frame())
      {
        return false;
      }
      D3D12_RESOURCE_DESC desc = res->GetDesc();
      D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
      UINT rows = 0;
      UINT64 row_size = 0, total = 0;
      dev.device()->GetCopyableFootprints(&desc, 0, 1, 0, &fp, &rows, &row_size, &total);
      if (!total || total > (1ull << 20))
      {
        return false;
      }
      if (!g_la_rb)
      {
        g_la_rb = dev.CreateBuffer(1ull << 20, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE,
                                   "pdz_pt_full Rare's La readback");
        if (!g_la_rb)
        {
          return false;
        }
      }
      const D3D12_RESOURCE_STATES before = state;
      dev.Transition(res, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
      dst.pResource = g_la_rb;
      dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint = fp;
      src.pResource = res;
      src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dev.list()->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
      dev.Transition(res, state, before);
      dev.Flush();
      uint8_t *mapped = nullptr;
      const D3D12_RANGE range{0, SIZE_T(total)};
      if (FAILED(g_la_rb->Map(0, &range, reinterpret_cast<void **>(&mapped))) || !mapped)
      {
        return false;
      }
      const UINT tx = std::min<UINT>(UINT(std::max(u, 0.0f) * float(desc.Width)), UINT(desc.Width) - 1u);
      const UINT ty = std::min<UINT>(UINT(std::max(v, 0.0f) * float(desc.Height)), desc.Height - 1u);
      const UINT bpp = desc.Format == DXGI_FORMAT_R16_FLOAT ? 2u : desc.Format == DXGI_FORMAT_R16G16_FLOAT ? 4u : desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u
                       : desc.Format == DXGI_FORMAT_R32_FLOAT ? 4u : desc.Format == DXGI_FORMAT_R32G32_FLOAT ? 8u : 16u;
      const uint8_t *p = mapped + fp.Offset + size_t(ty) * fp.Footprint.RowPitch + size_t(tx) * bpp;
      if (size_t(p - mapped) + bpp > size_t(total))
      {
        p = mapped + fp.Offset;
      }
      switch (desc.Format)
      {
      case DXGI_FORMAT_R16_FLOAT:
      case DXGI_FORMAT_R16G16_FLOAT:
      case DXGI_FORMAT_R16G16B16A16_FLOAT:
      {
        const int n = desc.Format == DXGI_FORMAT_R16_FLOAT ? 1 : desc.Format == DXGI_FORMAT_R16G16_FLOAT ? 2 : 4;
        for (int i = 0; i < n; ++i)
        {
          uint16_t h;
          std::memcpy(&h, p + 2 * i, 2);
          out[i] = HalfBits(h);
        }
        break;
      }
      case DXGI_FORMAT_R32_FLOAT:
      case DXGI_FORMAT_R32G32_FLOAT:
      case DXGI_FORMAT_R32G32B32A32_FLOAT:
      {
        const int n = desc.Format == DXGI_FORMAT_R32_FLOAT ? 1 : desc.Format == DXGI_FORMAT_R32G32_FLOAT ? 2 : 4;
        std::memcpy(out, p, size_t(4 * n));
        break;
      }
      default:
        break;
      }
      const D3D12_RANGE none{0, 0};
      g_la_rb->Unmap(0, &none);
      return true;
    }
  } // namespace
  void NoteRareLaUv(float u, float v)
  {
    g_la_uv[0] = u;
    g_la_uv[1] = v;
  }
  void NoteRareLa(NativeDevice &dev, HostTexture *t, uint64_t frame)
  {
    g_la_tex = t;
    g_la_frame = frame;
    // (testing, pdz_pt_rare_la_log_Thu10Dec) La as the tone map reads it (texel 0, 0), every frame into a ring of four, read three
    // frames later (no wait): with tracing on or off
    if (!REXCVAR_GET(pdz_pt_rare_la_log_Thu10Dec) || !t || !t->resource)
    {
      return;
    }
    static ID3D12Resource *s_ring = nullptr;
    static uint8_t *s_map = nullptr;
    static uint64_t s_wrote[4] = {~0ull, ~0ull, ~0ull, ~0ull};
    if (!s_ring)
    {
      s_ring = dev.CreateBuffer(4 * 512, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE,
                                "pdz_pt_full Rare's La ring");
      const D3D12_RANGE all{0, 4 * 512};
      if (!s_ring || FAILED(s_ring->Map(0, &all, reinterpret_cast<void **>(&s_map))))
      {
        s_map = nullptr;
        return;
      }
    }
    if (!s_map)
    {
      return;
    }
    const D3D12_RESOURCE_DESC desc = t->resource->GetDesc();
    const uint32_t slot = uint32_t(frame & 3u), old = uint32_t((frame + 1u) & 3u);
    if (s_wrote[old] != ~0ull && frame % 60 == 0)
    {
      uint16_t h = 0;
      float v = -1.0f;
      if (desc.Format == DXGI_FORMAT_R16_FLOAT || desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)
      {
        std::memcpy(&h, s_map + old * 512, 2);
        v = HalfBits(h);
      }
      else if (desc.Format == DXGI_FORMAT_R32_FLOAT || desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT)
      {
        std::memcpy(&v, s_map + old * 512, 4);
      }
      REXLOG_INFO("pdz_pt_full: Rare's eye: La {:.4f} -> its tone map's exposure {:.3f} (frame {}; path tracing {})", v,
                  v > 0.0f ? std::clamp(v, 0.2f, 2.0f) / v : -1.0f, s_wrote[old], pt::On() ? "on" : "off");
    }
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = s_ring;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = slot * 512u;
    dst.PlacedFootprint.Footprint = {desc.Format, 1, 1, 1, 256};
    src.pResource = t->resource;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX box{0, 0, 0, 1, 1, 1};
    const D3D12_RESOURCE_STATES before = t->state;
    dev.Transition(t->resource, t->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.list()->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    dev.Transition(t->resource, t->state, before);
    s_wrote[slot] = frame;
  }
  namespace
  {
    constexpr float kCg90Strength = 1.0f, kCg90GlossFrom = 8.0f, kCg90GlossFull = 64.0f; // the 90s preset's mirror
    const char kSource[] = R"HLSL(
cbuffer C : register(b0)
{
  float4 size;  // target w, h, 1 / w, 1 / h
  float4 c0;    // Rare's depth constant: 1 / P00, 1 / P11, 1 - P22, P32
  float4 sun;   // view-space direction towards the sun (xyz)
  float4 ao;    // radius (cm), strength, on, frame
  float4 cs;    // length (cm), on, thickness (cm), 0
  float4 ssr;   // strength, on, debug view, 0
  float4 src;   // source (depth / normal copies) w, h, 0, 0
  float4 scn;   // (styles fix) xy: scene size / depth-surface size, z: 1 = the target has the depth surface's layout,
                // w: the view x sign (+1 = Rare's: x runs with the screen's u)
};
Texture2D<float> t_depth : register(t0);
Texture2D<float4> t_norm : register(t1);
Texture2D<float4> t_a : register(t2); // pass 2: the raw AO / contact; post: the back-buffer copy
Texture2D<float4> t_b : register(t3); // post: the light-pass result
SamplerState s_pt : register(s0);
SamplerState s_lin : register(s1);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
  float2 p = float2((id << 1) & 2, id & 2);
  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
// (styles fix, Tue 1 Dec) uv below = SCENE uv (0..1 over Rare's 1216x640 scene = Rare's ndc). The depth copy is the
// whole 1280x720 depth surface with the scene in its top-left corner: read it at uv * scn.xy.
float2 SceneUv(float4 pos)
{
  float2 u = pos.xy * size.zw;
  return scn.z > 0.5 ? u / scn.xy : u;
}
float2 PxUv() { return scn.z > 0.5 ? size.zw / scn.xy : size.zw; } // one target pixel in scene uv
// View z (negative) at a uv of the depth surface's own layout; -1e7 = nothing there.
float ViewZd(float2 du)
{
  float k = t_depth.SampleLevel(s_pt, du, 0.0) + c0.z;
  return k > 0.0 ? c0.w / k : -1e7;
}
// View z at a scene uv.
float ViewZ(float2 uv) { return ViewZd(uv * scn.xy); }
float3 ViewPos(float2 uv)
{
  float z = ViewZ(uv);
  // (styles fix) the x sign is a switch: Rare's light shaders run x WITH the screen's u (c[20]); the check view of the
  // morning of 1 Dec agreed with the normals only against it (pdz_fx_view_x_sign_Tue01Dec)
  float2 ndc = float2(scn.w * (uv.x * 2.0 - 1.0), 1.0 - uv.y * 2.0);
  return float3(ndc * c0.xy * z, z);
}
float2 ToUv(float3 p)
{
  float2 ndc = p.xy / (c0.xy * p.z);
  return float2(0.5 + scn.w * ndc.x * 0.5, 0.5 - ndc.y * 0.5);
}
float3 NormalAt(float2 uv)
{
  float4 t = t_norm.SampleLevel(s_pt, uv, 0.0);
  float2 xy = t.zy * 2.0 - 1.0; // the game reads this target through the fetch swizzle 3012 (x = host z)
  xy = t.w > 0.0 ? -xy : xy;
  return float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
}
float Noise(float2 px) { return frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715)))); }

// Pass 1: raw AO (r) and contact light (g).
float4 ps_light(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || any(uv > 1.0))
  {
    return float4(1.0, 1.0, 0.0, 1.0);
  }
  float3 N = NormalAt(uv);
  float occ = 1.0, lit = 1.0;
  if (ao.z > 0.5)
  {
    // Horizon based: in each of 6 directions the highest occluder over the tangent plane (sine of its elevation,
    // fading with distance); AO = 1 - the mean.
    float sum = 0.0;
    float rpx = ao.x / (abs(c0.x) * abs(P.z)) * 0.5 / PxUv().x; // the radius in pixels
    rpx = clamp(rpx, 2.0, 0.12 * size.x);
    float rot = Noise(pos.xy) * 6.2831853;
    [unroll] for (int d = 0; d < 4; ++d)
    {
      float a = rot + d * 1.5707963;
      float2 dir = float2(cos(a), sin(a)) * PxUv();
      float h = 0.0;
      [unroll] for (int s = 1; s <= 4; ++s)
      {
        float t = (s - 0.5 + Noise(pos.xy + s)) / 4.0;
        float3 Q = ViewPos(uv + dir * rpx * t);
        float3 v = Q - P;
        float dist = length(v);
        if (Q.z > -1e6 && dist > 0.5)
        {
          h = max(h, saturate(dot(N, v) / dist - 0.1) * saturate(1.0 - 0.5 * dist * dist / (ao.x * ao.x)));
        }
      }
      sum += h;
    }
    occ = saturate(1.0 - ao.y * sum / 4.0);
  }
  if (cs.y > 0.5 && dot(N, sun.xyz) > 0.0)
  {
    float3 L = normalize(sun.xyz);
    float3 Q0 = P + N * (0.004 * abs(P.z) + 1.0);
    float shadow = 0.0;
    float j = Noise(pos.xy);
    [loop] for (int s = 1; s <= 12; ++s)
    {
      float3 Q = Q0 + L * cs.x * (s - 1.0 + j) / 12.0;
      float2 q = ToUv(Q);
      if (any(q < 0.0) || any(q > 1.0))
      {
        break;
      }
      float zs = ViewZ(q);
      float gap = zs - Q.z; // > 0: the surface seen there is nearer the camera than the ray point
      if (gap > 0.02 * abs(Q.z) * 0.01 + 1.0 && gap < cs.z)
      {
        shadow = 1.0;
        break;
      }
    }
    lit = 1.0 - shadow;
  }
  return float4(occ, lit, 0.0, 1.0);
}

// Pass 2: the AO blurred over 4 x 4 with depth weights (the noise pattern is 4 x 4); contact light kept.
float4 ps_blur(float4 pos : SV_Position) : SV_Target
{
  float2 uv = pos.xy * size.zw; // the depth surface's layout
  float zc = ViewZd(uv);
  float sum = 0.0, wsum = 0.0;
  [unroll] for (int y = -2; y < 2; ++y)
  {
    [unroll] for (int x = -2; x < 2; ++x)
    {
      float2 o = (float2(x, y) + 0.5) * size.zw;
      float z = ViewZd(uv + o);
      float w = exp(-abs(z - zc) / max(abs(zc) * 0.02, 1.0));
      sum += t_a.SampleLevel(s_pt, uv + o, 0.0).r * w;
      wsum += w;
    }
  }
  return float4(sum / max(wsum, 1e-4), t_a.Load(int3(pos.xy, 0)).g, 0.0, 1.0);
}

// Post: SSR on glossy pixels + the debug views, into the back buffer (uv = the light-buffer layout).
float4 ps_post(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float4 c4 = t_a.Load(int3(pos.xy, 0));
  float3 col = c4.rgb;
  int dbg = int(ssr.z + 0.5);
  float4 lp = t_b.SampleLevel(s_lin, uv * scn.xy, 0.0); // the light-pass result has the depth surface's layout
  if (dbg == 1)
  {
    return float4(lp.rrr, c4.a);
  }
  if (dbg == 2)
  {
    return float4(lp.ggg, c4.a);
  }
  float4 nt = t_norm.SampleLevel(s_pt, uv, 0.0);
  float expo = round(nt.x * 255.0); // (Wed 30 Dec: rounded, the fine store) Rare's specular exponent (G-buffer RT1.z / 255, host x after the swizzle)
  float3 P = ViewPos(uv);
  if (dbg == 3)
  {
    // Rare's exponent (grey = exponent / 255) and, in red / green, whether Rare's normal agrees with the one rebuilt
    // from the depth (green = agrees, red = mirrored): the conventions check.
    float2 e = PxUv();
    float3 dx = ViewPos(uv + float2(e.x, 0.0)) - ViewPos(uv - float2(e.x, 0.0));
    float3 dy = ViewPos(uv - float2(0.0, e.y)) - ViewPos(uv + float2(0.0, e.y));
    float3 nd = normalize(cross(dx, dy));
    nd = nd.z < 0.0 ? -nd : nd;
    float ag = dot(nd, NormalAt(uv));
    return float4(uv.x < 0.5 ? (expo / 255.0).xxx : float3(saturate(-ag * 2.0 + 1.0), saturate(ag), 0.0), c4.a);
  }
  float3 hit_col = col;
  float f = 0.0;
  if (ssr.y > 0.5 && P.z > -1e6 && expo > 6.0)
  {
    float3 N = NormalAt(uv);
    float3 V = normalize(P);
    float3 R = reflect(V, N);
    float t = 4.0 + 0.002 * abs(P.z);
    float3 prev = P;
    bool hit = false;
    float2 q = uv;
    [loop] for (int i = 0; i < 40; ++i)
    {
      float3 Q = P + R * t;
      q = ToUv(Q);
      if (any(q < 0.0) || any(q > 1.0) || Q.z > -1.0)
      {
        break;
      }
      float zs = ViewZ(q);
      float gap = zs - Q.z;
      if (gap > 0.0 && gap < 30.0 + 0.15 * t)
      {
        // refine between the last miss and this point
        float3 a = prev, b = Q;
        [unroll] for (int k = 0; k < 5; ++k)
        {
          float3 m = 0.5 * (a + b);
          float2 mq = ToUv(m);
          if (ViewZ(mq) - m.z > 0.0) b = m; else a = m;
        }
        q = ToUv(b);
        hit = true;
        break;
      }
      prev = Q;
      t *= 1.25;
    }
    if (hit)
    {
      float2 edge = min(q, 1.0 - q);
      float fade = saturate(min(edge.x, edge.y) * 12.0);
      float fres = 0.15 + 0.85 * pow(1.0 - saturate(dot(-V, N)), 4.0);
      float gloss = smoothstep(6.0, 48.0, expo);
      f = ssr.x * fade * fres * gloss;
      hit_col = t_a.SampleLevel(s_lin, q, 0.0).rgb;
    }
  }
  if (dbg == 4)
  {
    return float4(lerp(0.0.xxx, hit_col, f > 0.0 ? 1.0 : 0.0), c4.a);
  }
  return float4(lerp(col, hit_col, f), c4.a);
}
)HLSL";

    struct Constants
    {
      float size[4], c0[4], sun[4], ao[4], cs[4], ssr[4], src[4];
      float scn[4]; // (styles fix) scene / depth-surface size, target layout
    };

    struct Tex
    {
      ID3D12Resource *res = nullptr;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
      D3D12_CPU_DESCRIPTOR_HANDLE srv{}, rtv{};
      uint32_t w = 0, h = 0;
      DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };

    struct State
    {
      bool init_tried = false, ok = false;
      ID3D12RootSignature *root = nullptr;
      ID3DBlob *vs = nullptr, *ps_light = nullptr, *ps_blur = nullptr, *ps_post = nullptr;
      std::unordered_map<uint64_t, ID3D12PipelineState *> psos; // (pass, format)
      Tex dep, nrm, raw, lp, col;
      Tex scene; // (Fri 4 Dec) Rare's scene buffer before the reflections
      uint64_t post_frame = ~0ull, vision_frame = ~0ull; // (vision_frame: Rare's vision filter was drawn)
      uint32_t scene_base = 0;                           // (Sat 5 Dec) the address of the scene's picture
      const void *post_tex = nullptr;
      Tex inset_pic; // (Sat 5 Dec, night) the inset's picture with its traced reflections, before it goes back into Rare's

      Tex raw2, vis, fin; // RTAO's output, a local light's visibility, the final scene depth
      // (Wed 2 Dec) path tracing: Rare's G-buffer RT0 (x = its sun visibility), the bounce's half-size samples (a = z),
      // its history (a = frames), the a-trous ping-pong, the full-size result
      Tex rt0, pt_raw[2], pt_acc[2], pt_spa[2], pt_full;
      Tex pt_photo[2]; // (Step 3, full) the photo mode's accumulation (RGBA32F, a = samples)
      Tex pt_cls;      // (add-on) the light classes, one pixel a light
      // (Thu 3 Dec) full path tracing: the light's samples (a = z), history (a = frames), filter ping-pong; the same
      // three for the reflections; the textures the clone / the composite read this frame
      Tex pf_raw[2], pf_acc[2], pf_spa[2], pr_raw[2], pr_acc[2], pr_spa[2];
      Tex pr_glass; // (part 4) what Rare's glass reflects
      Tex pr_glass_last; // (Tue 8 Dec, TRACK B) the reference: the glass samples' mean so far (pdz_pt_reference_refl_Tue08Dec + 8)
      uint64_t pr_glass_frame = ~0ull;
      // (part 5) Rare's water, pixel by pixel: its normals and depth, what it reflects, the pass's constants and inputs
      Tex wt_nrm, wt_refl;
      // (Mon 7 Dec, TRACK B, pdz_pt_water_mask_Mon07Dec) a depth target of the water normals' size: each water draw marks its own pixels in it
      ID3D12Resource *wt_ds = nullptr;
      D3D12_CPU_DESCRIPTOR_HANDLE wt_dsv{};
      DXGI_FORMAT wt_ds_format = DXGI_FORMAT_UNKNOWN;
      uint32_t wt_ds_w = 0, wt_ds_h = 0;
      bool wt_mask = false; // this draw's normals went in with the mask
      bool wt_mask_test = false; // the game's own draw is depth-tested (the trace pass leaves out hidden water)
      // the directions at full precision (OnNormalResolve), and the place of the copy they go with. (Sat 5 Dec) two of them:
      // Rare resolves its normals into pictures of two sizes in some frames (a second view), and one texture was made again
      // for each, thousands of times a minute
      Tex nrm16s[2];
      uint64_t nrm16_frames[2] = {~0ull, ~0ull};
      uint32_t nrm16_addresses[2] = {};
      bool nrm_fine = false; // g.nrm is that version
      Tex *wt_meter = nullptr, *wt_light = nullptr;
      float wt_k[64] = {};
      uint32_t wt_w = 0, wt_h = 0;
      uint64_t wt_frame = ~0ull;
      uint64_t wt_reset = ~0ull;
      Tex pr_share; // (part 5) the share of the light a surface sends back as a mirror
      float mip_bias = 0.0f; // (part 5) the scene's textures while it is drawn smaller
      Tex pf_pts, pf_soft; // (part 4) the exposure's 640 points
      Tex pf_meter[2], pf_exp; // (Fri 4 Dec) the exposure (1x1, eased over frames) and the light times it
      Tex rx_out, rx_tiles;    // (Sun 6 Dec) RTXDI's passes' targets (the direct light; the tiles' pass)
      Tex rx_cells;            // (Mon 7 Dec, part 6) the light cells' pass's target (pdz_pt_restir_di2_Mon07Dec only)
      Tex sh_up, sh_rs;        // (Mon 7 Dec, TRACK B, step 3) NVIDIA SHaRC's update and resolve passes' targets (nothing reads them)
      Tex nee_rt;              // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) the NEE cache's update pass's target (nothing reads it)
      uint64_t pf_meter_frame = ~0ull;
      // (Mon 21 Dec, snow job part 3) the trace pass's constants of this frame: the traced flakes are lit with them
      float snow_k[64] = {};
      uint64_t snow_k_frame = ~0ull;
      uint32_t pf_meter_gen = ~0u, pf_meter_n = 0, pf_meter_at = 0;
      float pf_meter_view[12] = {};
      // (Wed 16 Dec, B7) Rare's light picture averaged for its see-through draws: with the view z, over frames, filtered, put together
      Tex st_raw[2], st_acc[2], st_spa[2], st_out;
      float st_k[64] = {};
      uint32_t st_cur = 0, st_w = 0, st_h = 0, st_z = 0; // (st_z: pf_raw's place this frame)
      int32_t st_most = 32;
      uint64_t st_k_frame = ~0ull, st_frame = ~0ull, st_fail = ~0ull, st_light = ~0ull, light_frame = ~0ull;
      uint32_t st_serial = 0;
      uint32_t light_guest = 0; // the EDRAM surface of Rare's sun / ambient draw: its light picture is resolved from there
      Tex *pf_out = nullptr, *pr_out = nullptr;
      Tex *pf_lit = nullptr; // pf_out before the exposure: the light itself
      // (part 5) DLSS Ray Reconstruction: its guides, its picture, last frame's camera
      Tex rr_guide[fxrt::kGuides], rr_out, rr_in;
      // (Mon 7 Dec, pdz_pt_rr_before_transparency_Mon07Dec) the picture before Rare's see-through layers: as copied (cbt_src),
      // with the traced reflections (cbt), as Ray Reconstruction is given it (rr_cbt)
      Tex cbt_src, cbt, rr_cbt;
      // (Wed 9 Dec 10:10, TRACK B: pdz_pt_rr_particles_Wed09Dec) Rare's raster AFTER its see-through layers, before the traced
      // composite (a copy of g.scene at the composite): the effects mask compares raster with raster (dcfx3: comparing the two
      // composites left the traced picture's grain over the whole lit room)
      Tex cbt_after;
      // (12:20) the resolve that gave Rare's post passes the scene's picture (noted when they start): its EDRAM surface. Mid-frame
      // the last resolve into the same texture is the LIGHT buffer's (case3's timeline: Rare's deferred lights F81BAF1C into
      // 403C15E0 are resolved there first), which dcfx3 / dcfx4 compared against: the lit room in the mask
      ColourResolveNote scene_note;
      bool scene_note_ok = false;
      // (13:20) Rare's effects alone: each effect draw into the scene's picture drawn once more, by its own program and blend,
      // into this layer cleared to black (the lasers are opaque lines drawn BEFORE the see-through depth rebuild, lasmask2:
      // no picture before / after that point can show them)
      Tex fx_layer;
      uint64_t fx_layer_frame = 0;
      uint32_t fx_layer_draws = 0;
      // (Tue 22 Dec night, T2 item B, part 2: pdz_pt_layer_guide_Tue22Dec) Rare's blended layers for Ray Reconstruction's colour guide:
      // rgb = the layers' colour weighted by their cover (Rare's colour space), a = their cover; and a small white picture
      Tex lg, lg_white;
      uint64_t lg_frame = ~0ull;
      ID3D12Resource *lg_white_done = nullptr;
      uint64_t cbt_after_frame = ~0ull;
      uint64_t rr_follow2_frame = ~0ull; // (Wed 9 Dec) the frame rr_follow2 was given to Ray Reconstruction (view 10 shows it)
      Tex rr_follow2; // (Wed 9 Dec, TRACK B: pdz_pt_rr_particles_Wed09Dec) the follow guide + where Rare's effects changed the picture
      Tex gun_acc[2];                  // (Mon 7 Dec, part 3, pdz_pt_gun_steady_Mon07Dec) the gun's own steadied picture, last frame's and this one's
      uint64_t gun_acc_frame = ~0ull;  // the frame gun_acc[gun_acc_frame & 1] was made in
      Tex near_once;                   // (Wed 23 Dec, FIXES item 1, pdz_pt_near_once_Wed23Dec) red 1 = the scene pixel's G-buffer depth is the world's, this frame
      Tex gun_once;                    // (Tue 22 Dec night, T1 speed, pdz_pt_gun_test_once_Tue22Dec) alpha 1 = the scene pixel is the gun or the hands, this frame
      uint64_t cbt_frame = ~0ull;
      bool cbt_ready = false; // cbt holds this frame's guide (cbt_frame), in the scene buffer's format
      float jit[2] = {}, jit_uv[2] = {}; // this frame's shift, in scene pixels / scene uv
      bool jit_on = false;               // the scene is being drawn with it
      uint32_t jit_n = 0;
      Tex vel; // Rare's per-pixel motion, this frame
      uint64_t vel_frame = ~0ull;
      bool rr = false;             // this frame's light and reflections are left unfiltered for it
      uint64_t ref_frames = 0;     // (Mon 7 Dec) the reference: frames added up since the camera last moved
      uint64_t rr_frame = ~0ull;   // its last frame
      float rr_c0[4] = {};
      pt::ViewMatrix rr_view;
      std::chrono::steady_clock::time_point rr_time{};
      uint64_t pf_frame = ~0ull, pf_hist_frame = ~0ull, pr_frame = ~0ull, pr_hist_frame = ~0ull;
      uint64_t pf_acc_frame = ~0ull; // (Sun 6 Dec) the last frame the diffuse light was carried over frames (its history is that frame's)
      int32_t pf_view = -1;
      pt::ViewMatrix view; // (day) Rare's world-to-view matrix of the frame's light pre-pass
      const char *why = ""; // (part 5) why the frame's trace stopped short, where it did
      uint64_t why_frame = ~0ull, watch_frame = ~0ull, watch_since = 0;
      bool watch_on = false;
      uint32_t win_pf = 0;
      ID3D12Resource *cls_rb = nullptr;
      uint64_t cls_rb_frame = ~0ull, col_frame = ~0ull;
      uint32_t cls_rb_lights = 0;
      bool cls_reported = false;
      uint64_t photo_ready_frame = ~0ull;
      uint32_t photo_cur = 0;
      uint64_t rt0_frame = ~0ull, pt_frame = ~0ull, pt_hist_frame = ~0ull;
      uint32_t pt_counter = 0, win_pt = 0;
      // (Step 3) photo mode: frames gathered, frames waited after the mark, the freeze to give back
      int32_t photo_state = 0; // 0 off, 1 gathering, 2 the mark asked (keep the picture a few frames)
      uint32_t photo_frames = 0, photo_wait = 0;
      bool photo_freeze_before = false;
      float c3[4] = {};
      uint64_t fin_frame = ~0ull, vis_frame = ~0ull;
      uint32_t lights_frame_count = 0;
      uint64_t lights_frame = ~0ull;
      bool vis_for_draw = false;
      // (styles fix) the shadowed-light choice: this frame's lights (seen), the chosen set (from the last frame's)
      struct LightKey
      {
        float dist = 0.0f, range = 0.0f; // rotation-free: distance from the camera, Rare's range
        float fade = 0.0f;               // 0..1, the shadow's strength
        bool chosen = false, seen = false;
      };
      std::vector<LightKey> lights;
      std::chrono::steady_clock::time_point lights_time{};
      float c1[4] = {}, c4[4] = {}, c5[4] = {}, c6[4] = {};
      uint32_t win_lights = 0, win_rt_ref = 0, win_rtao = 0;
      uint64_t lp_frame = ~0ull, src_frame = ~0ull;
      uint32_t main_n_addr = 0, main_d_addr = 0; // (Sat 5 Dec, night) the main view's light pass sources (the inset log)
      float c0[4] = {}, sun[4] = {};
      D3D12_CPU_DESCRIPTOR_HANDLE null_srv{};
      bool any = false;
      uint32_t win = 0, win_light = 0, win_post = 0;
    };
    State g;
    // (Sat 5 Dec, night) the inset view (pdz_pt_inset_Sat05Dec): a second per-view state, swapped in while the inset's
    // light pass is traced (its own history, exposure, filters); the copies of Rare's buffers cut to the inset's rect
    State g_inset_state;
    bool g_inset = false;
    struct Crop
    {
      bool on = false;
      uint32_t x = 0, y = 0, w = 0, h = 0;
    } g_crop;
    Tex g_inset_full; // the inset's traced light at its own pixels, in a picture of the size of Rare's
    uint64_t g_inset_full_frame = ~0ull;
    HostSurface *g_inset_target = nullptr; // (testing) the surface the inset's light pass draws into
    uint64_t g_inset_target_frame = ~0ull;
    const HostSurface *g_inset_scene = nullptr; // the surface the first draw after its light pass draws into (its picture)
    uint64_t g_inset_scene_frame = ~0ull;
    float g_inset_guest[4] = {};            // its viewport in Rare's pixels
    struct InsetPending
    {
      uint64_t frame = ~0ull;
      float vx = 0, vy = 0, vw = 0, vh = 0;
      Crop crop;
    } g_inset_pending; // its reflections wait for Rare's copy of its picture
    struct InsetCount
    {
      uint64_t tried = 0, traced = 0, main_not_traced = 0, no_source = 0, no_scene = 0, no_light = 0, fallback = 0, reflected = 0, not_reflected = 0, into_surface = 0;
    } g_inset_n;
    // the softness of Rare's painted reflections is per material: the inset reads the main view's table
    Tex &SoftTex() { return g_inset ? g_inset_state.pf_soft : g.pf_soft; }

    float LoadBeF(const uint8_t *p)
    {
      const uint32_t v = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    }

    ID3DBlob *Compile(NativeDevice &dev, const char *entry, const char *target)
    {
      ID3DBlob *code = nullptr, *errors = nullptr;
      const HRESULT hr = dev.d3d_compile()(kSource, sizeof(kSource) - 1, "pdz_native_fx", nullptr, nullptr, entry, target, 0, 0,
                                           &code, &errors);
      if (FAILED(hr))
      {
        REXLOG_ERROR("pdz_native: fx lab D3DCompile({}) failed: {}", entry, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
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
      D3D12_DESCRIPTOR_RANGE range{};
      range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      range.NumDescriptors = 4;
      range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
      D3D12_ROOT_PARAMETER params[2]{};
      params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      params[1].DescriptorTable.NumDescriptorRanges = 1;
      params[1].DescriptorTable.pDescriptorRanges = &range;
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
      ID3DBlob *blob = nullptr, *errors = nullptr;
      if (FAILED(dev.serialize_root_signature()(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
          FAILED(dev.device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&g.root))))
      {
        REXLOG_ERROR("pdz_native: fx lab root signature failed");
        if (errors)
        {
          errors->Release();
        }
        if (blob)
        {
          blob->Release();
        }
        return false;
      }
      blob->Release();
      const auto t0 = std::chrono::steady_clock::now();
      g.vs = Compile(dev, "vs_main", "vs_5_0");
      g.ps_light = Compile(dev, "ps_light", "ps_5_0");
      g.ps_blur = Compile(dev, "ps_blur", "ps_5_0");
      g.ps_post = Compile(dev, "ps_post", "ps_5_0");
      g.ok = g.vs && g.ps_light && g.ps_blur && g.ps_post;
      g.null_srv = dev.AllocStagingSrv();
      if (g.null_srv.ptr)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(nullptr, &srv, g.null_srv);
      }
      REXLOG_INFO("pdz_native: fx lab passes {} ({:.1f} ms to compile)", g.ok ? "ready" : "FAILED",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      return g.ok;
    }

    ID3D12PipelineState *Pso(NativeDevice &dev, ID3DBlob *ps, uint32_t pass, DXGI_FORMAT format)
    {
      const uint64_t key = (uint64_t(pass) << 32) | uint32_t(format);
      if (auto it = g.psos.find(key); it != g.psos.end())
      {
        return it->second;
      }
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
      d.pRootSignature = g.root;
      d.VS = {g.vs->GetBufferPointer(), g.vs->GetBufferSize()};
      d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
      d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      d.SampleMask = UINT_MAX;
      d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.DepthClipEnable = TRUE;
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      d.NumRenderTargets = 1;
      d.RTVFormats[0] = format;
      d.SampleDesc.Count = 1;
      ID3D12PipelineState *pso = nullptr;
      if (FAILED(dev.device()->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
      {
        REXLOG_ERROR("pdz_native: fx lab PSO {} format {} failed", pass, uint32_t(format));
        pso = nullptr;
      }
      g.psos.emplace(key, pso);
      return pso;
    }

    void Free(NativeDevice &dev, Tex &t)
    {
      if (t.res)
      {
        dev.ReleaseLater(t.res);
      }
      dev.FreeStagingSrv(t.srv);
      dev.FreeRtv(t.rtv);
      t = Tex{};
    }

    DXGI_FORMAT SrvFormatOf(DXGI_FORMAT f)
    {
      switch (f)
      {
      case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
      case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
      case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
      default: return f;
      }
    }

    bool Make(NativeDevice &dev, Tex &t, DXGI_FORMAT format, uint32_t w, uint32_t h, bool rtv, const char *name, bool uav = false)
    {
      if (t.res && t.w == w && t.h == h && t.format == format)
      {
        return true;
      }
      Free(dev, t);
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = w;
      desc.Height = h;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.Format = format;
      desc.SampleDesc.Count = 1;
      desc.Flags = (rtv ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE) |
                   (uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
      t.res = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, name);
      if (!t.res)
      {
        return false;
      }
      t.state = D3D12_RESOURCE_STATE_COPY_DEST;
      t.w = w;
      t.h = h;
      t.format = format;
      t.srv = dev.AllocStagingSrv();
      if (t.srv.ptr)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = SrvFormatOf(format);
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(t.res, &srv, t.srv);
      }
      if (rtv)
      {
        t.rtv = dev.AllocRtv();
        if (t.rtv.ptr)
        {
          D3D12_RENDER_TARGET_VIEW_DESC rd{};
          rd.Format = format;
          rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
          dev.device()->CreateRenderTargetView(t.res, &rd, t.rtv);
        }
      }
      g.any = true;
      REXLOG_INFO("pdz_native: fx lab texture {} {}x{} format {}", name, w, h, uint32_t(format));
      return t.srv.ptr && (!rtv || t.rtv.ptr);
    }

    bool CopyMirror(NativeDevice &dev, HostTexture &src, Tex &t, const char *name)
    {
      if (!src.resource)
      {
        return false;
      }
      const D3D12_RESOURCE_DESC sd = src.resource->GetDesc();
      // (Sat 5 Dec, night) the inset: only its rect (the same pixel grid in every one of Rare's scene buffers)
      const bool crop = g_crop.on && g_crop.x + g_crop.w <= uint32_t(sd.Width) && g_crop.y + g_crop.h <= sd.Height;
      if (g_crop.on && !crop)
      {
        return false;
      }
      if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
          !Make(dev, t, sd.Format, crop ? g_crop.w : uint32_t(sd.Width), crop ? g_crop.h : sd.Height, false, name))
      {
        return false;
      }
      Textures::Get().Transition(src, D3D12_RESOURCE_STATE_COPY_SOURCE);
      dev.Transition(t.res, t.state, D3D12_RESOURCE_STATE_COPY_DEST);
      D3D12_TEXTURE_COPY_LOCATION to{}, from{};
      to.pResource = t.res;
      to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      from.pResource = src.resource;
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      const D3D12_BOX box{g_crop.x, g_crop.y, 0, g_crop.x + g_crop.w, g_crop.y + g_crop.h, 1};
      dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, crop ? &box : nullptr);
      return true;
    }

    void ReleaseAll(NativeDevice &dev)
    {
      for (Tex *t : {&g.inset_pic, &g.vel, &g.rr_in, &g.rr_out, &g.rr_guide[0], &g.rr_guide[1], &g.rr_guide[2], &g.rr_guide[3], &g.rr_guide[4], &g.rr_guide[5], &g.scene, &g.dep, &g.nrm, &g.raw, &g.lp, &g.col, &g.raw2, &g.vis, &g.fin, &g.rt0, &g.pt_raw[0], &g.pt_raw[1],
                     &g.pt_acc[0], &g.pt_acc[1], &g.pt_spa[0], &g.pt_spa[1], &g.pt_full, &g.pt_photo[0], &g.pt_photo[1], &g.pt_cls,
                     &g.pf_raw[0], &g.pf_raw[1], &g.st_raw[0], &g.st_raw[1], &g.st_acc[0], &g.st_acc[1], &g.st_spa[0], &g.st_spa[1], &g.st_out, &g.pf_acc[0], &g.pf_acc[1], &g.pf_spa[0], &g.pf_spa[1], &g.pr_raw[0], &g.pr_raw[1],
                     &g.pr_acc[0], &g.pr_acc[1], &g.pr_spa[0], &g.pr_spa[1], &g.pf_meter[0], &g.pf_meter[1], &g.pf_exp, &g.pr_glass, &g.pr_glass_last, &g.pf_pts, &g.pf_soft, &g.pr_share, &g.wt_nrm, &g.wt_refl, &g.nrm16s[0], &g.nrm16s[1], &g.rr_guide[6], &g.rr_guide[7], &g.cbt_src, &g.cbt, &g.rr_cbt, &g.rr_follow2, &g.gun_acc[0], &g.gun_acc[1]})
      {
        Free(dev, *t);
      }
      Free(dev, g.gun_once); // (Tue 22 Dec night, T1 speed)
      g.pf_out = g.pr_out = g.pf_lit = nullptr;
      g.pf_frame = g.pf_hist_frame = g.pr_frame = g.pr_hist_frame = g.pr_glass_frame = g.pf_acc_frame = ~0ull;
      g.lp_frame = g.src_frame = ~0ull;
      g.rt0_frame = g.pt_frame = g.pt_hist_frame = ~0ull;
      g.any = false;
      REXLOG_INFO("pdz_native: fx lab off: its textures released");
      // (Sat 5 Dec, night) the inset view's state too
      static bool s_inset_too = false;
      if (!s_inset_too)
      {
        s_inset_too = true;
        Free(dev, g_inset_full);
        std::swap(g, g_inset_state);
        ReleaseAll(dev);
        std::swap(g, g_inset_state);
        s_inset_too = false;
      }
    }

    // One full-screen triangle into `out` with table {a, b, c, d}.
    void Pass(NativeDevice &dev, ID3D12PipelineState *pso, D3D12_CPU_DESCRIPTOR_HANDLE out, uint32_t w, uint32_t h,
              const Constants &c, D3D12_CPU_DESCRIPTOR_HANDLE s0, D3D12_CPU_DESCRIPTOR_HANDLE s1, D3D12_CPU_DESCRIPTOR_HANDLE s2,
              D3D12_CPU_DESCRIPTOR_HANDLE s3)
    {
      UploadSlice cb = dev.Upload(sizeof(Constants), 256);
      Descriptor table = dev.AllocSrv(4);
      if (!cb.cpu || !table.cpu.ptr)
      {
        return;
      }
      std::memcpy(cb.cpu, &c, sizeof(c));
      const uint32_t inc = dev.srv_descriptor_size();
      const D3D12_CPU_DESCRIPTOR_HANDLE src[4] = {s0, s1, s2, s3};
      for (uint32_t i = 0; i < 4; ++i)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE h = table.cpu;
        h.ptr += inc * i;
        dev.CopySrv(h, src[i].ptr ? src[i] : g.null_srv);
      }
      RecList *list = dev.list();
      const D3D12_VIEWPORT vp{0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f};
      const D3D12_RECT sc{0, 0, LONG(w), LONG(h)};
      list->SetPipelineState(pso);
      list->SetGraphicsRootSignature(g.root);
      list->SetGraphicsRootConstantBufferView(0, cb.gpu);
      list->SetGraphicsRootDescriptorTable(1, table.gpu);
      list->OMSetRenderTargets(1, &out, FALSE, nullptr);
      list->RSSetViewports(1, &vp);
      list->RSSetScissorRects(1, &sc);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      list->DrawInstanced(3, 1, 0, 0);
    }
    // (Wed 2 Dec) path tracing: the constants every path-tracing pass shares (the common cbuffer's layout)
    void PtConstants(float *k, uint32_t w, uint32_t h, bool depth_layout)
    {
      k[0] = float(w);
      k[1] = float(h);
      k[2] = 1.0f / float(w);
      k[3] = 1.0f / float(h);
      std::memcpy(k + 4, g.c0, 16);
      std::memcpy(k + 8, g.sun, 16);
      std::memcpy(k + 12, g.c1, 16);
      std::memcpy(k + 16, g.c4, 16);
      std::memcpy(k + 20, g.c5, 16);
      std::memcpy(k + 24, g.c6, 16);
      k[30] = float(g.pt_counter);
      std::memcpy(k + 32, g.c3, 16); // lit: the sun's shadow-side colour
      k[36] = pt::LightExponent(); // dbg.x
      k[37] = DisplayExponent();
      SceneScale(k + 48, depth_layout);
      k[47] = pt::NearTraceOn() ? (pt::NearWindowOn() ? -3.0f : pt::NearDrawsOn() ? -2.0f : -1.0f) : 0.0f; // (Sun 13 Dec: -2 = pdz_pt_near_draws_Sun13Dec) (Fri 4 Dec) rimc.w: close surfaces are traced too (the trace tells the gun from the world)
    }

    // (Step 3, full) the photo mode's path tracer, one path a pixel this frame into the accumulation
    bool PtPhoto(NativeDevice &dev, bool restart, uint32_t most)
    {
      const uint32_t W = g.dep.w, H = g.dep.h;
      const DXGI_FORMAT f32 = DXGI_FORMAT_R32G32B32A32_FLOAT;
      if (!W || !H || !Make(dev, g.pt_photo[0], f32, W, H, true, "pdz_pt photo 0") || !Make(dev, g.pt_photo[1], f32, W, H, true, "pdz_pt photo 1"))
      {
        return false;
      }
      ++g.pt_counter;
      const uint32_t prev = g.photo_cur, cur = prev ^ 1u;
      // (add-on) this frame's light classes (fixture / glow / fill), from Rare's last picture
      const bool have_col = g.col.res && g.col_frame != ~0ull && dev.frame_index() - g.col_frame <= 2;
      if (have_col)
      {
        dev.Transition(g.col.res, g.col.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      bool have_cls = false;
      if (Make(dev, g.pt_cls, DXGI_FORMAT_R8G8B8A8_UNORM, pt::kMaxLights, 1, true, "pdz_pt light classes"))
      {
        float kc[64] = {};
        PtConstants(kc, W, H, true); // the scene's projection (ToUv / ViewZ)
        dev.Transition(g.pt_cls.res, g.pt_cls.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE cs[6] = {g.dep.srv, g.nrm.srv, have_col ? g.col.srv : g.null_srv, g.null_srv, g.null_srv, g.null_srv};
        have_cls = fxrt::Trace(dev, fxrt::Pass::kPtLights, g.pt_cls.format, g.pt_cls.rtv, pt::kMaxLights, 1,
                               D3D12_RECT{0, 0, LONG(pt::kMaxLights), 1}, kc, cs, 6);
        dev.Transition(g.pt_cls.res, g.pt_cls.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        // read back once a photo (the report)
        if (have_cls && g.photo_frames == 8) // (Rare's picture is kept from the photo's first frame on)
        {
          if (!g.cls_rb)
          {
            g.cls_rb = dev.CreateBuffer(pt::kMaxLights * 4, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST,
                                        D3D12_RESOURCE_FLAG_NONE, "pdz_pt light classes read-back");
          }
          if (g.cls_rb)
          {
            dev.Transition(g.pt_cls.res, g.pt_cls.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION to{}, from{};
            to.pResource = g.cls_rb;
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, pt::kMaxLights, 1, 1, pt::kMaxLights * 4};
            from.pResource = g.pt_cls.res;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            dev.Transition(g.pt_cls.res, g.pt_cls.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            g.cls_rb_frame = dev.frame_index();
            g.cls_reported = false;
          }
        }
      }
      for (Tex *t : {&g.dep, &g.nrm, &g.pt_photo[prev]})
      {
        dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      dev.Transition(g.pt_photo[cur].res, g.pt_photo[cur].state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      float k[64] = {};
      PtConstants(k, W, H, true);
      k[28] = restart ? 0.0f : 1.0f;
      k[29] = float(most);
      k[42] = have_cls ? pt::FillScale() : 1.0f;          // cg.z: Rare's fill lights
      k[43] = pt::EmissiveOn() && have_col ? 1.0f : 0.0f; // cg.w: glowing surfaces emit
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, have_cls ? g.pt_cls.srv : g.null_srv, g.null_srv,
                                                   g.pt_photo[prev].srv, have_col ? g.col.srv : g.null_srv};
      const bool done = fxrt::Trace(dev, fxrt::Pass::kPtPhoto, g.pt_photo[cur].format, g.pt_photo[cur].rtv, W, H,
                                    D3D12_RECT{0, 0, LONG(W), LONG(H)}, k, srvs, 6);
      dev.Transition(g.pt_photo[cur].res, g.pt_photo[cur].state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      if (done)
      {
        g.photo_cur = cur;
        g.photo_ready_frame = dev.frame_index();
      }
      return done;
    }

    // (Wed 2 Dec) path tracing: one bounce of Rare's light at half size, over frames, a-trous, up to the light pass's
    // size; the sun / ambient draw's clone adds it to the ambient term (BounceFlags / BounceSrv).
    void PtBounce(NativeDevice &dev, bool photo)
    {
      const uint64_t frame = dev.frame_index();
      const uint32_t W = g.dep.w, H = g.dep.h, hw = (W + 1) / 2, hh = (H + 1) / 2;
      const DXGI_FORMAT f16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
      if (!W || !H || !Make(dev, g.pt_raw[0], f16, hw, hh, true, "pdz_pt bounce 0") || !Make(dev, g.pt_raw[1], f16, hw, hh, true, "pdz_pt bounce 1") ||
          !Make(dev, g.pt_acc[0], f16, hw, hh, true, "pdz_pt history 0") || !Make(dev, g.pt_acc[1], f16, hw, hh, true, "pdz_pt history 1") ||
          !Make(dev, g.pt_spa[0], f16, hw, hh, true, "pdz_pt filter 0") || !Make(dev, g.pt_spa[1], f16, hw, hh, true, "pdz_pt filter 1") ||
          !Make(dev, g.pt_full, f16, W, H, true, "pdz_pt bounce full"))
      {
        static bool s_logged = false;
        if (!s_logged)
        {
          s_logged = true;
          REXLOG_WARN("pdz_pt: bounce textures not made ({}x{})", W, H);
        }
        return;
      }
      ++g.pt_counter;
      const uint32_t cur = uint32_t(frame & 1), prev = cur ^ 1u;
      const bool hist = g.pt_hist_frame != ~0ull && frame - g.pt_hist_frame == 1;
      const bool have_rt0 = g.rt0.res && g.rt0_frame == frame;
      for (Tex *t : {&g.dep, &g.nrm, &g.rt0, &g.pt_raw[prev], &g.pt_acc[prev]})
      {
        if (t->res)
        {
          dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
      }
      const D3D12_RECT half{0, 0, LONG(hw), LONG(hh)}, full{0, 0, LONG(W), LONG(H)};
      const D3D12_CPU_DESCRIPTOR_HANDLE rt0 = have_rt0 ? g.rt0.srv : g.null_srv;
      auto run = [&](fxrt::Pass pass, Tex &out, const D3D12_RECT &rc, const float *k, D3D12_CPU_DESCRIPTOR_HANDLE a,
                     D3D12_CPU_DESCRIPTOR_HANDLE b, D3D12_CPU_DESCRIPTOR_HANDLE c) {
        dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, a.ptr ? a : g.null_srv, g.null_srv, b.ptr ? b : g.null_srv,
                                                     c.ptr ? c : g.null_srv};
        const bool done = fxrt::Trace(dev, pass, out.format, out.rtv, uint32_t(rc.right), uint32_t(rc.bottom), rc, k, srvs, 6);
        static uint32_t s_fail = 0;
        if (!done && s_fail < 6)
        {
          ++s_fail;
          REXLOG_WARN("pdz_pt: bounce pass {} not drawn", uint32_t(pass));
        }
        dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return done;
      };
      float k[64] = {};
      PtConstants(k, hw, hh, true);
      k[40] = photo ? 4.0f : float(pt::BounceRays());
      k[41] = photo ? 3.0f : 1.0f; // bounces
      k[42] = float(hw);
      k[43] = float(hh);
      // 1. the bounce samples (t_c = Rare's sun visibility)
      if (!run(fxrt::Pass::kPtBounce, g.pt_raw[cur], half, k, {}, {}, rt0))
      {
        return;
      }
      // 2. over frames
      k[28] = hist && !(photo && g.photo_frames == 0) ? 1.0f : 0.0f;
      k[29] = photo ? float(std::max(pt::PhotoFrames(), 16)) : 32.0f; // photo: every gathered frame counts
      // (Step 4) real time: the history follows the motion (16 frames)
      const bool rt = !photo && pt::RealtimeOn() && fxrt::ReprojectReady(dev);
      if (rt)
      {
        k[29] = 16.0f;
      }
      if (!run(rt ? fxrt::Pass::kPtTemporalRt : fxrt::Pass::kPtTemporal, g.pt_acc[cur], half, k, g.pt_raw[cur].srv,
               g.pt_acc[prev].srv, g.pt_raw[prev].srv))
      {
        return;
      }
      g.pt_hist_frame = frame;
      // 3. a-trous: 1, 2, 4 pixels apart
      D3D12_CPU_DESCRIPTOR_HANDLE in = g.pt_acc[cur].srv;
      Tex *outs[3] = {&g.pt_spa[0], &g.pt_spa[1], &g.pt_spa[0]};
      for (int i = 0; i < (photo ? 1 : 3); ++i) // photo: the gathered frames are smooth; one light step only
      {
        k[29] = float(1 << i);
        if (!run(fxrt::Pass::kPtSpatial, *outs[i], half, k, in, g.pt_raw[cur].srv, {}))
        {
          return;
        }
        in = outs[i]->srv;
      }
      // 4. up to the light pass's size, times the strength
      float ku[64] = {};
      PtConstants(ku, W, H, true);
      ku[29] = photo ? 1.0f : pt::BounceStrength();
      ku[42] = float(hw);
      ku[43] = float(hh);
      if (!run(fxrt::Pass::kPtUpsample, g.pt_full, full, ku, in, g.pt_raw[cur].srv, {}))
      {
        return;
      }
      g.pt_frame = frame;
      ++g.win_pt;
    }

    // (Thu 3 Dec, day) The proof log (pdz_pt_full_proof_Thu03Dec): eight points of the world followed every frame.
    // The points are taken from the picture when the switch's number changes (a 4 x 2 grid of the scene), turned into
    // world positions with Rare's own world-to-view matrix of that frame, and from then on looked up where that same
    // matrix (of each later frame) and Rare's projection put them. A small pass reads what the tracer has at that
    // pixel; the answer comes back a few frames later and is written to logs/pt_proof_Thu03Dec.csv with:
    //   err_cm    the distance between the point rebuilt from the depth and the followed world point (Rare's matrix)
    //   raw / lit the traced light there (unfiltered / filtered luminance)
    //   n         the normal there in world space
    //   mirror_cm how far the traced mirror ray's hit lies from the mirror line worked out here on the CPU
    struct ProofFrame
    {
      uint32_t tag = 0;
      bool used = false, anchored = false;
      int32_t epoch = 0;
      pt::ViewMatrix view;
      float uv[8][2] = {};
      float world[8][3] = {};
    };
    struct Proof
    {
      ID3D12Resource *readback = nullptr;
      const float *mapped = nullptr;
      Tex tex;
      ProofFrame frames[8];
      int32_t epoch = 0;
      bool anchored = false;
      float world[8][3] = {};
      bool valid[8] = {};
      FILE *file = nullptr;
      uint32_t lines = 0;
    };
    Proof g_proof;

    void ToWorld(const pt::ViewMatrix &v, const float p[3], float out[3], bool direction)
    {
      const float d[3] = {direction ? p[0] : p[0] - v.pos[0], direction ? p[1] : p[1] - v.pos[1], direction ? p[2] : p[2] - v.pos[2]};
      for (int i = 0; i < 3; ++i)
      {
        out[i] = v.rot[i] * d[0] + v.rot[3 + i] * d[1] + v.rot[6 + i] * d[2];
      }
    }

    // (Thu 3 Dec, part 2) Rare's planar reflection view, traced. The mirrored camera's projection rows come from the
    // last frame's draws (pt::PlanarNote), in that frame's view space. Kept in world terms (the plane, and the rows
    // with the mirroring taken out) so this frame's rows follow this frame's camera.
    struct Planar
    {
      static constexpr uint32_t kLevels = 7;
      Tex tex;               // what the rays found
      Tex half[kLevels - 1]; // its averages, each half the size
      Tex mips;              // all of them in one texture, as the water reads it
      uint64_t frame = ~0ull; // the frame the view was traced in
    };
    Planar g_planar;
    uint64_t g_planar_wanted = ~0ull; // (Mon 7 Dec) the last frame a water draw the pixel trace did not take read the planar view

    // rows x the reflection about the plane n . X = h (a 4x4 with last row 0 0 0 1), as row vectors
    void MirrorRow(const float r[4], const float n[3], float h, float out[4])
    {
      const float rn = r[0] * n[0] + r[1] * n[1] + r[2] * n[2];
      for (int i = 0; i < 3; ++i)
      {
        out[i] = r[i] - 2.0f * rn * n[i];
      }
      out[3] = r[3] + 2.0f * h * rn;
    }

    // Rare looks its planar reflection view up at the pixel's own screen position (c[50], c[51], c[53] are the main
    // view's projection), so the water's plane is not in those rows. It is in the view matrix Rare sets for the pass
    // that renders the view: view' = view o (mirror about the plane). From the two matrices of one frame: the plane in
    // the world. This frame: the plane in this frame's view space, and the rows as the last draws had them.
    // (part 5) The view's smaller levels. Far off the ripples are smaller than a pixel: neighbouring pixels read the view
    // at scattered places, and with one level only they picked single bright windows out of it (glints that jump about).
    bool PlanarLevels(NativeDevice &dev, uint32_t ms, const float *k_in)
    {
      Planar &p = g_planar;
      if (p.mips.res && p.mips.w != ms)
      {
        Free(dev, p.mips);
      }
      if (!p.mips.res)
      {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = desc.Height = ms;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = UINT16(Planar::kLevels);
        desc.Format = p.tex.format;
        desc.SampleDesc.Count = 1;
        p.mips.res = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "pdz_pt_full planar reflection levels");
        p.mips.srv = p.mips.res ? dev.AllocStagingSrv() : D3D12_CPU_DESCRIPTOR_HANDLE{};
        if (!p.mips.srv.ptr)
        {
          Free(dev, p.mips);
          return false;
        }
        p.mips.state = D3D12_RESOURCE_STATE_COPY_DEST;
        p.mips.w = p.mips.h = ms;
        p.mips.format = p.tex.format;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = p.tex.format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = Planar::kLevels;
        dev.device()->CreateShaderResourceView(p.mips.res, &srv, p.mips.srv);
      }
      float k[64];
      std::memcpy(k, k_in, sizeof(k));
      k[44] = -2.0f; // rimc.x: an average
      Tex *from = &p.tex;
      for (uint32_t i = 1; i < Planar::kLevels; ++i)
      {
        const uint32_t w = std::max(ms >> i, 1u);
        Tex &to = p.half[i - 1];
        if (!Make(dev, to, p.tex.format, w, w, true, "pdz_pt_full planar reflection level"))
        {
          return false;
        }
        k[0] = k[1] = float(w);
        k[2] = k[3] = 1.0f / float(w);
        dev.Transition(to.res, to.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, from->srv, g.null_srv, from->srv, g.null_srv};
        if (!fxrt::Trace(dev, fxrt::Pass::kPfRrOut, to.format, to.rtv, w, w, D3D12_RECT{0, 0, LONG(w), LONG(w)}, k, srvs, 6))
        {
          return false;
        }
        dev.Transition(to.res, to.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        from = &to;
      }
      dev.Transition(p.mips.res, p.mips.state, D3D12_RESOURCE_STATE_COPY_DEST);
      for (uint32_t i = 0; i < Planar::kLevels; ++i)
      {
        Tex &src = i ? p.half[i - 1] : p.tex;
        dev.Transition(src.res, src.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION to{}, fr{};
        to.pResource = p.mips.res;
        to.Type = fr.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.SubresourceIndex = i;
        fr.pResource = src.res;
        dev.list()->CopyTextureRegion(&to, 0, 0, 0, &fr, nullptr);
      }
      dev.Transition(p.mips.res, p.mips.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      return true;
    }

    bool PlanarUpdate(NativeDevice &dev, const pt::ViewMatrix &view)
    {
      const uint64_t frame = dev.frame_index();
      const pt::PlanarRows rows = pt::PlanarLast();
      // (second design) the mirror surfaces are in the traced scene themselves (Rare's water as late pieces, its mirror
      // floors by their material): the view needs the rows only
      if (!rows.have || frame - rows.frame > 30)
      {
        return false;
      }
      float rows_only[12];
      std::memcpy(rows_only, rows.a, 16);
      std::memcpy(rows_only + 4, rows.b, 16);
      std::memcpy(rows_only + 8, rows.w, 16);
      const float zero[3] = {0.0f, 0.0f, 0.0f};
      fxrt::SetMirror(rows_only, zero, zero, 0.0f);
      // (part 5) and the height Rare mirrors its own reflection view at, for texels with no water under them in the traced
      // scene (the ripples look a little past the edge): a level plane, n . X = h in this frame's view space
      float y = 0.0f;
      if (!view.have || !pdz::reflview::PlaneY(y))
      {
        return true;
      }
      float n[3], h = y;
      for (int r = 0; r < 3; ++r)
      {
        n[r] = view.rot[3 * r + 1];
        h += n[r] * view.pos[r];
      }
      if (h > 0.0f)
      {
        h = -h;
        for (float &c : n)
        {
          c = -c;
        }
      }
      if (h < -0.5f) // (else the eye is on the plane)
      {
        fxrt::SetMirror(rows_only, zero, n, h);
      }
      return true;
    }

    void PfProof(NativeDevice &dev, const pt::FullSettings &s, const float *k_in, Tex &raw, Tex &light)
    {
      Proof &p = g_proof;
      if (s.proof <= 0)
      {
        p.epoch = 0;
        return;
      }
      constexpr uint32_t kSlot = 2048, kPitch = 256;
      if (!p.readback)
      {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = kSlot * 4;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        void *m = nullptr;
        if (FAILED(dev.device()->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                         IID_PPV_ARGS(&p.readback))) ||
            FAILED(p.readback->Map(0, nullptr, &m)))
        {
          return;
        }
        std::memset(m, 0, kSlot * 4);
        p.mapped = static_cast<const float *>(m);
      }
      if (!Make(dev, p.tex, DXGI_FORMAT_R32G32B32A32_FLOAT, 8, 5, true, "pdz_pt_full proof probe"))
      {
        return;
      }
      if (!p.file)
      {
        p.file = std::fopen("logs/pt_proof_Thu03Dec.csv", "w");
        if (p.file)
        {
          std::fputs("tag,epoch,anchored,x_sign,normal_fix,eye_x,eye_y,eye_z,fwd_x,fwd_y,fwd_z,point,u,v,world_x,world_y,world_z,"
                     "err_cm,depth_cm,raw,lit,n_x,n_y,n_z,mirror_cm,mirror_len_cm\n",
                     p.file);
        }
      }
      const pt::ViewMatrix view = g.view;
      const uint32_t tag = g.pt_counter & 0xFFFFu;
      if (s.proof != p.epoch)
      {
        p.epoch = s.proof;
        p.anchored = false;
      }
      // 1. what came back: the frame three back
      {
        const float *d = p.mapped + ((dev.frame_index() + 1) & 3) * (kSlot / 4);
        const uint32_t got = uint32_t(d[3 * (kPitch / 4) + 3] + 0.5f);
        for (ProofFrame &f : p.frames)
        {
          if (!f.used || f.tag != got || !f.view.have)
          {
            continue;
          }
          f.used = false;
          float eye[3], fwd[3];
          const float zero[3] = {0, 0, 0}, ahead[3] = {0, 0, -1};
          ToWorld(f.view, zero, eye, false);
          ToWorld(f.view, ahead, fwd, true);
          for (int i = 0; i < 8; ++i)
          {
            const float *P = d + i * 4, *N = d + (kPitch / 4) + i * 4, *Hh = d + 2 * (kPitch / 4) + i * 4;
            if (f.uv[i][0] < 0.0f || N[3] < -1.5f && P[3] < -1.5f || !(P[2] > -1e6f))
            {
              continue;
            }
            float w[3], nw[3];
            ToWorld(f.view, P, w, false);
            ToWorld(f.view, N, nw, true);
            if (!f.anchored)
            {
              if (!p.anchored && f.epoch == p.epoch)
              {
                std::memcpy(p.world[i], w, 12);
                p.valid[i] = true;
                // what the point is made of
                const float *G = d + 4 * (kPitch / 4) + i * 4;
                bool is_static = false;
                const uint64_t key = G[0] >= 0.0f ? fxrt::GeometryKeyOf(uint32_t(G[0] + 0.5f), &is_static) : 0;
                REXLOG_INFO("pdz_pt_full proof {}: point {} at ({:.0f} {:.0f} {:.0f}), normal ({:.2f} {:.2f} {:.2f}), Rare's gloss "
                            "exponent {:.0f}: {}{}",
                            p.epoch, i, w[0], w[1], w[2], nw[0], nw[1], nw[2], G[1],
                            G[0] < 0.0f ? "not in the traced scene" : is_static ? "static level scene, " : "this frame's scene, ",
                            G[0] < 0.0f ? std::string() : pt::MaterialText(key));
              }
              continue;
            }
            const float err = std::sqrt((w[0] - f.world[i][0]) * (w[0] - f.world[i][0]) + (w[1] - f.world[i][1]) * (w[1] - f.world[i][1]) +
                                        (w[2] - f.world[i][2]) * (w[2] - f.world[i][2]));
            // the mirror line on the CPU: from the followed world point, the eye's direction mirrored in the normal
            float mirror = -1.0f;
            if (Hh[3] > 0.0f)
            {
              float dir[3] = {f.world[i][0] - eye[0], f.world[i][1] - eye[1], f.world[i][2] - eye[2]};
              const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
              const float dn = (dir[0] * nw[0] + dir[1] * nw[1] + dir[2] * nw[2]) / std::max(dl, 1e-6f);
              float r[3], hw[3];
              for (int a = 0; a < 3; ++a)
              {
                r[a] = dir[a] / std::max(dl, 1e-6f) - 2.0f * dn * nw[a];
              }
              ToWorld(f.view, Hh, hw, false);
              const float q[3] = {hw[0] - f.world[i][0], hw[1] - f.world[i][1], hw[2] - f.world[i][2]};
              const float along = q[0] * r[0] + q[1] * r[1] + q[2] * r[2];
              const float off[3] = {q[0] - along * r[0], q[1] - along * r[1], q[2] - along * r[2]};
              mirror = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
            }
            if (p.file && p.lines < 400000)
            {
              ++p.lines;
              std::fprintf(p.file, "%u,%d,1,%d,%d,%.1f,%.1f,%.1f,%.4f,%.4f,%.4f,%d,%.4f,%.4f,%.1f,%.1f,%.1f,%.2f,%.1f,%.5f,%.5f,%.3f,%.3f,%.3f,%.2f,%.1f\n",
                           f.tag, f.epoch, int(fxrt::ViewXSign()), s.normal_fix ? 1 : 0, eye[0], eye[1], eye[2], fwd[0], fwd[1], fwd[2], i,
                           f.uv[i][0], f.uv[i][1], f.world[i][0], f.world[i][1], f.world[i][2], err, -P[2], P[3], N[3], nw[0], nw[1],
                           nw[2], mirror, Hh[3]);
            }
          }
          if (!f.anchored && !p.anchored && f.epoch == p.epoch)
          {
            p.anchored = true;
          }
          if (p.file && (p.lines & 0xFF) < 8)
          {
            std::fflush(p.file);
          }
        }
      }
      // 2. this frame's points
      ProofFrame &f = p.frames[tag & 7];
      f = ProofFrame{};
      f.tag = tag;
      f.used = true;
      f.epoch = p.epoch;
      f.view = view;
      f.anchored = p.anchored;
      for (int i = 0; i < 8; ++i)
      {
        if (!p.anchored)
        {
          // the lower two thirds of the picture: floors and walls rather than the sky
          f.uv[i][0] = 0.14f + 0.24f * float(i & 3);
          f.uv[i][1] = i < 4 ? 0.56f : 0.86f;
          continue;
        }
        f.uv[i][0] = f.uv[i][1] = -1.0f;
        if (!p.valid[i] || !view.have)
        {
          continue;
        }
        std::memcpy(f.world[i], p.world[i], 12);
        float v[3];
        for (int a = 0; a < 3; ++a)
        {
          v[a] = view.rot[3 * a] * p.world[i][0] + view.rot[3 * a + 1] * p.world[i][1] + view.rot[3 * a + 2] * p.world[i][2] + view.pos[a];
        }
        if (v[2] > -70.0f)
        {
          continue;
        }
        const float nx = v[0] / (g.c0[0] * v[2]), ny = v[1] / (g.c0[1] * v[2]);
        const float u = 0.5f + fxrt::ViewXSign() * nx * 0.5f, vv = 0.5f - ny * 0.5f;
        if (u > 0.01f && u < 0.99f && vv > 0.01f && vv < 0.99f)
        {
          f.uv[i][0] = u;
          f.uv[i][1] = vv;
        }
      }
      float k[64];
      std::memcpy(k, k_in, sizeof(k));
      for (int i = 0; i < 8; ++i)
      {
        k[8 + 2 * i] = f.uv[i][0];
        k[9 + 2 * i] = f.uv[i][1];
      }
      k[30] = float(tag);
      const uint32_t W = g.dep.w, H = g.dep.h;
      dev.Transition(p.tex.res, p.tex.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, raw.srv, g.null_srv, light.srv, g.null_srv};
      const D3D12_RECT rc{0, 0, 8, 5};
      const bool done = fxrt::Trace(dev, fxrt::Pass::kPfProbe, p.tex.format, p.tex.rtv, 8, 5, rc, k, srvs, 6);
      (void)W;
      (void)H;
      dev.Transition(p.tex.res, p.tex.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      if (done)
      {
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = p.readback;
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Offset = (dev.frame_index() & 3) * kSlot;
        to.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        to.PlacedFootprint.Footprint.Width = 8;
        to.PlacedFootprint.Footprint.Height = 5;
        to.PlacedFootprint.Footprint.Depth = 1;
        to.PlacedFootprint.Footprint.RowPitch = kPitch;
        from.pResource = p.tex.res;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      }
    }

    // (Sat 5 Dec) kPfTurn read back (three frames late): changes from one frame to the next, the eye standing still. [0] while
    // the camera turns, [1] while it does not (guards, flickering lamps: what changes anyway)
    struct TurnProbe
    {
      Tex tex;
      ID3D12Resource *readback = nullptr;
      const float *mapped = nullptr;
      float eye[4][3] = {}, yaw[4] = {};
      bool used[4] = {};
      float old[256][4] = {};
      float old_eye[3] = {}, old_yaw = 0.0f;
      bool have = false;
      uint32_t frames[2] = {}, changed[2][4] = {}; // surfaces, colours, lamp or sky light, sun
      uint16_t by[256] = {};                       // changes while turning, by direction
      float from[4] = {}, to[4] = {};              // the last change of a surface while turning
      int at = -1;
      // (Sat 5 Dec) the sun's blockers: this frame's geometry keys with each slot (the probe reads back frames later)
      std::vector<uint64_t> keys[4], old_keys;
      std::vector<uint32_t> flags[4], old_flags; // the material records' flag words
      uint32_t sun_flag[2][4] = {}; // blocker cut out (32) / its texture there (2) / glass or water (896), in the dark and the lit frame
      uint32_t statics[4] = {}, old_statics = 0;
      int32_t chain[4] = {-1, -1, -1, -1}; // (Sat 12 Dec, testing) the sun chain log: which blocker this slot's probe asked for
      uint32_t sun_by[2] = {};                        // sun changes while turning: the blocker static / per frame
      uint32_t sun_dyn[2] = {};                       // (turn log 3+) the probed surface static / per frame (in the dark frame)
      double gsum[2][2] = {}; uint32_t gn[2][2] = {}, gbad[2][2] = {}, glast[2][2] = {}; // (turn log 6) [turning / still][static / per frame]
      uint32_t sun_dt[5] = {};                        // (turn log 3+) the surface's distance moved between the two frames: < 0.01, 0.1, 1, 3 cm, more
      uint32_t sun_far[6] = {};                       // (turn log 3) the blocker's distance: < 2, 10, 50, 200, 1000 cm, more
      std::unordered_map<uint64_t, uint32_t> sun_key; // per-frame blockers by key
      std::unordered_map<uint64_t, uint32_t> surf_key; // (turn log 7) per-frame probed surfaces by key
    };
    TurnProbe g_turn;

    void RunTurnProbe(NativeDevice &dev, const float eye_now[3], float yaw_now)
    {
      TurnProbe &p = g_turn;
      constexpr uint32_t kPitch = 256, kSlot = 4096;
      if (!p.readback)
      {
        p.readback = dev.CreateBuffer(kSlot * 4, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt_full turn read-back");
        void *m = nullptr;
        if (!p.readback || FAILED(p.readback->Map(0, nullptr, &m)))
        {
          return;
        }
        p.mapped = static_cast<const float *>(m);
      }
      if (!p.mapped || !Make(dev, p.tex, DXGI_FORMAT_R32G32B32A32_FLOAT, 16, 16, true, "pdz_pt_full turn probe"))
      {
        return;
      }
      const uint32_t in = dev.frame_index() & 3, out = (dev.frame_index() + 1) & 3;
      if (p.used[out])
      {
        float d[256][4];
        std::memcpy(d, p.mapped + out * (kSlot / 4), sizeof(d));
        // (Fri 11 Dec, item 2a, testing) the sun's blockers at the probe's points, by key (turn log 1-2: 1 + the blocker's geometry)
        // (Sat 12 Dec, testing: pdz_pt_sun_chain_log_Sat12Dec) this slot asked for the sun ray's (chain + 1)-th nearest piece: w = 1 +
        // its geometry, y = its distance (cm)
        if (p.chain[out] >= 0)
        {
          std::unordered_map<uint32_t, std::pair<uint32_t, float>> by_geo;
          uint32_t facing = 0, open = 0;
          for (int i = 0; i < 256; ++i)
          {
            if (d[i][3] > -0.5f && d[i][0] > 0.0f) // (a surface that faces the sun; not the sky)
            {
              ++facing;
              if (d[i][3] > 0.5f)
              {
                auto &e = by_geo[uint32_t(d[i][3] - 0.5f)];
                ++e.first;
                e.second += d[i][1];
              }
              else
              {
                ++open;
              }
            }
          }
          for (const auto &[gi, e] : by_geo)
          {
            if (gi < p.keys[out].size())
            {
              pt::NoteSunChain(p.keys[out][gi], gi < p.statics[out], gi < p.flags[out].size() ? p.flags[out][gi] : 0u, p.chain[out], e.first, e.second,
                               dev.frame_index(), gi < p.statics[out] ? fxrt::GeometrySlotOf(gi) : 0u);
            }
          }
          pt::NoteSunChain(0, false, 0, p.chain[out], facing, float(open), dev.frame_index(), 0u);
        }
        else if (pt::SunBlockerLogOn() && pt::TurnLog() < 3)
        {
          std::unordered_map<uint32_t, uint32_t> by_geo;
          for (int i = 0; i < 256; ++i)
          {
            if (d[i][3] > 0.5f)
            {
              ++by_geo[uint32_t(d[i][3] - 0.5f)];
            }
          }
          for (const auto &[gi, n] : by_geo)
          {
            if (gi < p.keys[out].size())
            {
              pt::NoteSunBlocker(p.keys[out][gi], gi < p.statics[out], n, dev.frame_index());
            }
          }
          pt::NoteSunBlocker(0, false, 0, dev.frame_index());
        }
        const float move = std::fabs(p.eye[out][0] - p.old_eye[0]) + std::fabs(p.eye[out][1] - p.old_eye[1]) + std::fabs(p.eye[out][2] - p.old_eye[2]);
        float dy = std::fabs(p.yaw[out] - p.old_yaw);
        dy = dy > 180.0f ? 360.0f - dy : dy;
        if (p.have && move < 0.2f)
        {
          const int w = dy > 0.2f ? 0 : 1;
          ++p.frames[w];
          if (pt::TurnLog() >= 6)
          {
            for (int i = 0; i < 256; ++i)
            {
              const float *b = d[i];
              if (b[2] <= 0.0f)
              {
                continue;
              }
              const int dy2 = b[1] > 0.5f ? 1 : 0;
              const float e = std::fabs(b[0]);
              ++p.gn[w][dy2];
              p.gsum[w][dy2] += std::min(e, 100.0f);
              p.gbad[w][dy2] += e > 3.0f + 0.01f * b[2] ? 1u : 0u;
              p.glast[w][dy2] += std::fabs(b[3]) + 0.5f < e ? 1u : 0u; // (last frame's camera fits better)
            }
          }
          for (int i = 0; i < 256; ++i)
          {
            const float *a = p.old[i], *b = d[i];
            const bool c[4] = {std::fabs(a[0] - b[0]) > 3.0f + 0.02f * std::fabs(a[0]), std::fabs(a[1] - b[1]) > 0.05f,
                               std::fabs(a[2] - b[2]) > 0.002f + 0.05f * std::max(a[2], b[2]),
                               (std::fabs(a[3]) < 0.5f) != (std::fabs(b[3]) < 0.5f)}; // (lit or not)
            if (w == 0 && c[3] && !c[0])
            {
              // the blocker of the shadowed one of the two: static or per frame, and which
              const bool old_dark = a[3] > 0.5f;
              const float x = old_dark ? a[3] : b[3];
              const std::vector<uint64_t> &ks = old_dark ? p.old_keys : p.keys[out];
              const uint32_t ns = old_dark ? p.old_statics : p.statics[out];
              if (pt::TurnLog() >= 3)
              {
                p.sun_dyn[(old_dark ? a[0] : b[0]) > 5e4f ? 1 : 0]++;
                if (pt::TurnLog() >= 7)
                {
                  const uint32_t sg = uint32_t((old_dark ? a[1] : b[1]) + 0.5f);
                  const std::vector<uint64_t> &ks2 = old_dark ? p.old_keys : p.keys[out];
                  const uint32_t ns2 = old_dark ? p.old_statics : p.statics[out];
                  if (sg >= ns2 && sg < ks2.size() && p.surf_key.size() < 4096)
                  {
                    ++p.surf_key[ks2[sg]];
                  }
                }
                const float dt = std::fabs(a[0] - b[0]);
                p.sun_dt[dt < 0.01f ? 0 : dt < 0.1f ? 1 : dt < 1.0f ? 2 : dt < 3.0f ? 3 : 4]++;
              }
              if (x > 0.5f && pt::TurnLog() >= 3)
              {
                const float cm = x - 1.0f;
                p.sun_far[cm < 2.0f ? 0 : cm < 10.0f ? 1 : cm < 50.0f ? 2 : cm < 200.0f ? 3 : cm < 1000.0f ? 4 : 5]++;
              }
              else if (x > 0.5f)
              {
                const uint32_t gi = uint32_t(x - 0.5f);
                p.sun_by[gi < ns ? 0 : 1]++;
                const std::vector<uint32_t> &fd = old_dark ? p.old_flags : p.flags[out], &fl = old_dark ? p.flags[out] : p.old_flags;
                for (int side = 0; side < 2; ++side)
                {
                  const std::vector<uint32_t> &f = side == 0 ? fd : fl;
                  const uint32_t w2 = gi < f.size() ? f[gi] : 0u;
                  p.sun_flag[side][0] += (w2 & 32u) ? 1u : 0u;
                  p.sun_flag[side][1] += (w2 & 2u) ? 1u : 0u;
                  p.sun_flag[side][2] += (w2 & 896u) ? 1u : 0u;
                  p.sun_flag[side][3] += gi < f.size() ? 0u : 1u;
                }
                if (gi >= ns && gi < ks.size() && p.sun_key.size() < 4096)
                {
                  ++p.sun_key[ks[gi]];
                }
              }
            }
            // (the same surface only: a colour or light of something else is no change of its own)
            for (int k = 0; k < 4; ++k)
            {
              p.changed[w][k] += c[k] && (k == 0 || !c[0]) ? 1u : 0u;
            }
            if (w == 0 && c[0])
            {
              ++p.by[i];
              if (p.at < 0 || p.by[i] >= p.by[p.at])
              {
                p.at = i;
                std::memcpy(p.from, a, 16);
                std::memcpy(p.to, b, 16);
              }
            }
          }
        }
        std::memcpy(p.old, d, sizeof(d));
        p.old_keys = p.keys[out];
        p.old_flags = p.flags[out];
        p.old_statics = p.statics[out];
        std::memcpy(p.old_eye, p.eye[out], 12);
        p.old_yaw = p.yaw[out];
        p.have = true;
      }
      float k[64] = {};
      PtConstants(k, 16, 16, false);
      k[47] = pt::TurnLog() >= 7 ? 6.0f : pt::TurnLog() >= 6 ? 5.0f : pt::TurnLog() >= 5 ? 3.0f : pt::TurnLog() >= 4 ? 2.0f : pt::TurnLog() >= 3 ? 1.0f : 0.0f; // (rimc.w: the sun's blocker by its distance / edge)
      // (Sat 12 Dec, testing) the sun chain log: rimc.w = 100 + which blocker (nearest first), one a frame in turn
      p.chain[in] = pt::SunChainLog() > 0 ? int32_t(dev.frame_index() % uint64_t(pt::SunChainLog())) : -1;
      k[47] = p.chain[in] >= 0 ? 100.0f + float(p.chain[in]) : k[47];
      dev.Transition(p.tex.res, p.tex.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv};
      p.used[in] = fxrt::Trace(dev, fxrt::Pass::kPfTurn, p.tex.format, p.tex.rtv, 16, 16, D3D12_RECT{0, 0, 16, 16}, k, srvs, 6);
      dev.Transition(p.tex.res, p.tex.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      std::memcpy(p.eye[in], eye_now, 12);
      fxrt::FrameKeys(p.keys[in], p.statics[in]);
      p.flags[in] = pt::FrameFlags();
      p.yaw[in] = yaw_now;
      if (p.used[in])
      {
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = p.readback;
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Offset = in * kSlot;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, 16, 16, 1, kPitch};
        from.pResource = p.tex.res;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      }
    }

    // (Sun 6 Dec, E, testing: pdz_pt_light_probe_Sun06Dec) every placed light of the level probed once by 64 rays from it
    // (the turn probe's pass, mode 7): the nearest surface, the nearest glowing surface (a glow map or a glow card), the rays
    // that meet something within 1 m; read back frames later, the lights with no fixture or glow near them listed
    struct LightProbeRun
    {
      Tex tex;
      ID3D12Resource *readback = nullptr;
      const float *mapped = nullptr;
      uint64_t frame = ~0ull;
      int32_t last = 0;
      std::vector<pt::lights::Light> list;
    };
    LightProbeRun g_lprobe;

    void RunLightProbe(NativeDevice &dev)
    {
      LightProbeRun &p = g_lprobe;
      constexpr uint32_t kSide = 32, kMax = kSide * kSide;
      const uint64_t frame = dev.frame_index();
      if (p.frame != ~0ull)
      {
        if (frame < p.frame + 6)
        {
          return;
        }
        p.frame = ~0ull;
        uint32_t fixture = 0, fill = 0, unknown = 0;
        const uint32_t n = uint32_t(std::min<size_t>(p.list.size(), kMax));
        for (uint32_t i = 0; i < n; ++i)
        {
          const float *dp = p.mapped + i * 4;
          const float per[4] = {1000.0f, 2000.0f, 100.0f, 100.0f}; // (Tue 15 Dec night: packed with the four world quadrants' counts)
          float d[4], qd[4];
          for (int a = 0; a < 4; ++a)
          {
            qd[a] = std::floor((dp[a] + (a < 2 ? -0.5f : 0.0f)) / per[a]);
            d[a] = dp[a] - qd[a] * per[a];
          }
          const pt::lights::Light &q = p.list[i];
          REXLOG_INFO("pdz_pt_lamp_out: lamp {:08X} ({}{}) at {:.0f} {:.0f} {:.0f}: its light gets 2 m away in {} of 64 directions; nearest surface {:.0f} cm, glowing "
                      "{:.0f} cm, {} of 64 rays meet something within 1 m; lights below it, of 48: +x+z {:.0f} +x-z {:.0f} -x+z {:.0f} -x-z {:.0f}", q.id, q.spot ? "spot" : "point", q.pattern ? ", pattern" : "", q.pos[0], q.pos[1], q.pos[2],
                      int(d[3] + 0.5f), d[0], d[1], int(d[2] + 0.5f), qd[0], qd[1], qd[2], qd[3]);
          const char *what = d[0] >= 999.0f ? "UNKNOWN (nothing within 10 m: its room is not in the traced scene)"
                                            : (d[0] <= 50.0f || d[1] <= 100.0f) ? nullptr : "FILL (no fixture or glow near it)";
          if (!what)
          {
            ++fixture;
            continue;
          }
          ++(d[0] >= 999.0f ? unknown : fill);
          REXLOG_INFO("pdz_pt_full: light probe: {} light {} ({}{}) at {:.0f} {:.0f} {:.0f}, reach {:.0f} cm, colour {:.2f} {:.2f} {:.2f}: "
                      "nearest surface {:.0f} cm, nearest glowing surface {}, rays meeting something within 1 m {} of 64",
                      what, q.id, q.spot ? "spot" : "point", q.pattern ? ", pattern" : "", q.pos[0], q.pos[1], q.pos[2], q.reach, q.col[0], q.col[1],
                      q.col[2], d[0], d[1] >= 999.0f ? std::string("none within 10 m") : fmt::format("{:.0f} cm", d[1]), int(d[2] + 0.5f));
        }
        REXLOG_INFO("pdz_pt_full: light probe: {} placed lights: {} with a fixture or glow near them (a surface within 50 cm or a glowing "
                    "one within 1 m), {} fill lights, {} unknown{}", n, fixture, fill, unknown,
                    p.list.size() > kMax ? fmt::format(" ({} more not probed)", p.list.size() - kMax) : std::string());
        return;
      }
      const int32_t want = pt::LightProbe();
      if (want == p.last)
      {
        return;
      }
      p.last = want;
      if (want <= 0 || !pt::LevelLightsNow(p.list) || p.list.empty())
      {
        return;
      }
      if (!p.readback)
      {
        p.readback = dev.CreateBuffer(kMax * 16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt_full light probe read-back");
        void *m = nullptr;
        if (!p.readback || FAILED(p.readback->Map(0, nullptr, &m)))
        {
          return;
        }
        p.mapped = static_cast<const float *>(m);
      }
      if (!p.mapped || !Make(dev, p.tex, DXGI_FORMAT_R32G32B32A32_FLOAT, kSide, kSide, true, "pdz_pt_full light probe"))
      {
        return;
      }
      float k[64] = {};
      PtConstants(k, kSide, kSide, false);
      k[47] = 7.0f; // rimc.w: the light probe
      dev.Transition(p.tex.res, p.tex.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv};
      const bool ok = fxrt::Trace(dev, fxrt::Pass::kPfTurn, p.tex.format, p.tex.rtv, kSide, kSide, D3D12_RECT{0, 0, LONG(kSide), LONG(kSide)}, k, srvs, 6);
      dev.Transition(p.tex.res, p.tex.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      if (!ok)
      {
        REXLOG_INFO("pdz_pt_full: light probe: the pass did not run");
        return;
      }
      D3D12_TEXTURE_COPY_LOCATION to{}, from{};
      to.pResource = p.readback;
      to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      to.PlacedFootprint.Offset = 0;
      to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, kSide, kSide, 1, kSide * 16};
      from.pResource = p.tex.res;
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      p.frame = frame;
    }

    // (Mon 7 Dec, part 3, testing tool) the pick: the traced piece under the crosshair (pdz_pt_material_readout_Mon07Dec, 8 frames
    // apart) or under a 64 x 36 grid of the picture (pdz_pt_surface_census_Mon07Dec, 30 frames apart), the turn probe's pass
    // (mode 9), read back 4 frames later. Each point goes to the game thread (pt_surface_probe_Mon07Dec.cpp), where Rare's own
    // ray finds the collision surface there; the readout's answer comes back for its text. The picker
    // (pdz_pt_material_set_Mon07Dec) writes the table for the readout's last piece
    struct PickRun
    {
      Tex grid, one;
      ID3D12Resource *readback = nullptr;
      const float *mapped = nullptr;
      uint64_t frame = ~0ull, next = 0;
      uint32_t rows = 0;
      bool flip = false;
      std::vector<std::pair<uint64_t, uint64_t>> geo;
    };
    PickRun g_pick;
    struct ReadoutState
    {
      bool have = false;
      uint64_t ps = 0, key = 0;
      float p[3] = {}, dist = 0.0f, albedo[3] = {}, expo = -1.0f, f0[3] = {}, env = 0.0f;
      int kind = 0;
      int32_t surface = -2; // -2: not asked yet
      uint64_t surface_key = 0;
      std::string set_text;
    };
    ReadoutState g_ro;
    // (Mon 7 Dec, p25) the inspector's copy and its queued work
    std::mutex g_ro_mutex;
    pt::InspectPick g_ro_snap;
    std::vector<std::function<void(const pt::InspectPick &)>> g_ro_work;

    void ReadoutSnap()
    {
      pt::InspectPick s;
      s.have = g_ro.have;
      s.ps = g_ro.ps;
      s.key = g_ro.key;
      std::memcpy(s.p, g_ro.p, sizeof(s.p));
      s.dist = g_ro.dist;
      std::memcpy(s.albedo, g_ro.albedo, sizeof(s.albedo));
      s.expo = g_ro.expo;
      std::memcpy(s.f0, g_ro.f0, sizeof(s.f0));
      s.env = g_ro.env;
      s.surface = g_ro.surface_key == g_ro.key ? g_ro.surface : -2;
      s.last_set = g_ro.set_text;
      static uint64_t s_n = 0;
      s.frame = ++s_n;
      std::lock_guard<std::mutex> lock(g_ro_mutex);
      g_ro_snap = s;
    }

    void ReadoutText()
    {
      ReadoutSnap();
      ReadoutState &r = g_ro;
      if (!r.have)
      {
        pt::SetReadout("nothing traced under the crosshair");
        return;
      }
      const pt::data::MaterialRow *row = pt::data::FindMaterial(r.ps, r.key);
      pt::data::Kind kind = row ? pt::data::KindOf(*row) : pt::data::Kind::kKeep;
      // (Wed 9 Dec, TRACK B) pdz_pt_metal_clue_per_piece_Wed09Dec: as the records have it (the readout's painted value is this pixel's)
      const bool clue_off = kind == pt::data::Kind::kMetal && row && pt::data::MetalCluePerPieceOn() && pt::data::MetalByClueOnly(*row) && r.env < 0.9f;
      if (clue_off)
      {
        kind = pt::data::Kind::kDielectric;
      }
      const char *kn = kind == pt::data::Kind::kMetal ? "METAL" : kind == pt::data::Kind::kGlass ? "GLASS" : kind == pt::data::Kind::kDielectric ? "NON-METAL"
                                                                                                                                                : "no table kind (Rare's rule)";
      std::string from = clue_off ? std::string("per piece: Rare paints this piece below 0.9 (pdz_pt_metal_clue_per_piece_Wed09Dec)")
                         : !row ? std::string("not in the table (or tables off)")
                         : row->kind_owner != pt::data::Kind::kKeep ? std::string("your choice")
                         : pt::data::RareSurfacesOn() && row->kind_rare != pt::data::Kind::kKeep ? std::string(row->source[0] ? row->source : "Rare's data")
                                                                                                   : std::string("the table's proposal");
      const std::string surface = r.surface == -2 || r.surface_key != r.key ? std::string("(asking)") : pt::surf::SurfaceName(r.surface);
      const float rough = r.expo >= 0.0f ? std::sqrt(std::sqrt(2.0f / (r.expo + 2.0f))) : -1.0f;
      std::string t = fmt::format("program {:016X} | piece {:016X}{} | kind {} ({}) | Rare's impact: {} | gloss {:.0f} (roughness {:.2f}) | colour {:.2f} {:.2f} {:.2f} | "
                                  "f0 {:.2f} {:.2f} {:.2f}, Rare's painted reflection {:.2f} | at {:.0f} {:.0f} {:.0f}, {:.1f} m",
                                  r.ps, r.key, row && row->piece ? " (own row)" : "", kn, from, surface, r.expo, rough, r.albedo[0], r.albedo[1], r.albedo[2],
                                  r.f0[0], r.f0[1], r.f0[2], r.env, r.p[0], r.p[1], r.p[2], r.dist / 100.0f);
      t += pt::SunCasterText(r.key); // (Tue 8 Dec, pdz_pt_sun_rare_casters_Tue08Dec)
      t += pt::PieceTextureText(r.key); // (Thu 10 Dec) the colour texture and its content key (pdz_pt_marble_textures_Thu10Dec)
      if (!r.set_text.empty())
      {
        t += " | last set: " + r.set_text;
      }
      pt::SetReadout(t);
    }

    void RunPick(NativeDevice &dev)
    {
      PickRun &p = g_pick;
      const uint64_t frame = dev.frame_index();
      std::vector<pt::surf::Answer> answers;
      if (pt::surf::TakeAnswers(answers))
      {
        for (const pt::surf::Answer &a : answers)
        {
          if (a.tag == 1)
          {
            g_ro.surface = a.surface;
            g_ro.surface_key = a.key;
          }
        }
        if (pt::ReadoutWanted())
        {
          ReadoutText();
        }
      }
      if (p.frame != ~0ull)
      {
        if (frame < p.frame + 4)
        {
          return;
        }
        p.frame = ~0ull;
        const uint32_t cols = p.rows > 1 ? 64u : 1u, pitch = p.rows > 1 ? 4096u : 256u;
        std::vector<pt::surf::Ask> asks;
        asks.reserve(size_t(cols) * p.rows);
        for (uint32_t r = 0; r < p.rows; ++r)
        {
          for (uint32_t c = 0; c < cols; ++c)
          {
            const float *d = p.mapped + (size_t(r) * pitch + size_t(c) * 64) / 4;
            if (!(d[3] > 0.0f))
            {
              if (p.rows == 1)
              {
                g_ro.have = false;
              }
              continue;
            }
            const uint32_t gi = uint32_t(d[7] + 0.5f);
            if (gi >= p.geo.size())
            {
              continue;
            }
            pt::surf::Ask a{};
            for (int k = 0; k < 3; ++k)
            {
              a.p[k] = d[k];
              a.n[k] = d[4 + k];
            }
            a.ps = p.geo[gi].first;
            a.key = p.geo[gi].second;
            a.tag = p.rows > 1 ? 0u : 1u;
            asks.push_back(a);
            if (p.rows == 1)
            {
              ReadoutState &ro = g_ro;
              ro.have = true;
              ro.ps = a.ps;
              ro.key = a.key;
              std::memcpy(ro.p, a.p, sizeof(ro.p));
              ro.dist = d[3];
              std::memcpy(ro.albedo, d + 8, sizeof(ro.albedo));
              ro.expo = d[11];
              std::memcpy(ro.f0, d + 12, sizeof(ro.f0));
              ro.kind = int(d[15]);
              ro.env = (d[15] - std::floor(d[15])) * 1000.0f;
            }
          }
        }
        if (!asks.empty())
        {
          pt::surf::Asks(asks.data(), asks.size());
        }
        if (p.rows == 1)
        {
          // (Mon 7 Dec, p25) the inspector's queued work (the table's edits), with this pick
          {
            std::vector<std::function<void(const pt::InspectPick &)>> work;
            {
              std::lock_guard<std::mutex> lock(g_ro_mutex);
              work.swap(g_ro_work);
            }
            if (!work.empty())
            {
              ReadoutSnap();
              pt::InspectPick snap;
              {
                std::lock_guard<std::mutex> lock(g_ro_mutex);
                snap = g_ro_snap;
              }
              for (auto &fn : work)
              {
                fn(snap);
              }
            }
          }
          // the picker: for the readout's piece, once, then back to 0
          if (const int32_t set = pt::MaterialSetWanted(); set > 0)
          {
            pt::MaterialSetDone();
            if (!g_ro.have || !g_ro.ps)
            {
              g_ro.set_text = "nothing under the crosshair: nothing written";
            }
            else if (!pt::data::LevelActive())
            {
              g_ro.set_text = "the data tables are off (or not this level): nothing written";
            }
            else
            {
              const bool piece = set >= 4 && set != 7;
              const pt::data::Kind k = set == 1 || set == 4 ? pt::data::Kind::kMetal : set == 2 || set == 5 ? pt::data::Kind::kDielectric
                                     : set == 3 || set == 6 ? pt::data::Kind::kGlass : pt::data::Kind::kKeep;
              std::string text;
              pt::data::SetKind(g_ro.ps, g_ro.key, piece, k, text);
              g_ro.set_text = text;
              REXLOG_INFO("pdz_pt_material_set: {} | at the crosshair: {}", text, pt::Readout());
            }
          }
          ReadoutText();
        }
        return;
      }
      const bool census = pt::surf::CensusWanted() > 0, readout = pt::ReadoutWanted();
      if ((!census && !readout) || frame < p.next || !g.view.have)
      {
        return;
      }
      const uint32_t rows = census && (!readout || p.flip) ? 36u : 1u;
      p.flip = !p.flip;
      p.next = frame + (rows > 1 ? 30u : 8u);
      const uint32_t W = rows > 1 ? 256u : 4u, pitch = rows > 1 ? 4096u : 256u;
      if (!p.readback)
      {
        p.readback = dev.CreateBuffer(4096 * 36, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt_full pick read-back");
        void *m = nullptr;
        if (!p.readback || FAILED(p.readback->Map(0, nullptr, &m)))
        {
          return;
        }
        p.mapped = static_cast<const float *>(m);
      }
      Tex &t = rows > 1 ? p.grid : p.one;
      if (!p.mapped || !Make(dev, t, DXGI_FORMAT_R32G32B32A32_FLOAT, W, rows, true, rows > 1 ? "pdz_pt_full pick grid" : "pdz_pt_full pick"))
      {
        return;
      }
      float k[64] = {};
      PtConstants(k, W, rows, false);
      k[47] = 9.0f + 0.001f * float(rows); // rimc.w: the pick
      dev.Transition(t.res, t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv};
      const bool ok = fxrt::Trace(dev, fxrt::Pass::kPfTurn, t.format, t.rtv, W, rows, D3D12_RECT{0, 0, LONG(W), LONG(rows)}, k, srvs, 6);
      dev.Transition(t.res, t.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      if (!ok)
      {
        return;
      }
      D3D12_TEXTURE_COPY_LOCATION to{}, from{};
      to.pResource = p.readback;
      to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      to.PlacedFootprint.Offset = 0;
      to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, W, rows, 1, pitch};
      from.pResource = t.res;
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      pt::PickGeometry(p.geo);
      p.rows = rows;
      p.frame = frame;
    }

    // (Mon 7 Dec, rebuild part 1, testing: pdz_pt_census_Mon07Dec) the level census for the data tables. A new value: the next
    // frame's glow list takes every glowing piece (pt::SetCensusPiecesWanted), the turn probe's pass (mode 8) walks each piece's
    // triangles (world centroid, box, area, mean glow), read back frames later and logged with every placed light (the nearest
    // glowing piece to each) and every material program's own values. Nothing on screen changes.
    struct CensusRun
    {
      Tex tex;
      ID3D12Resource *readback = nullptr;
      uint64_t readback_bytes = 0;
      uint64_t frame = ~0ull, asked = 0;
      int32_t last = 0, phase = 0;
      uint32_t rows = 0, all_rows = 0;
      std::vector<pt::CensusPiece> pieces;
      std::vector<pt::lights::Light> lights; // the light table's order when it was measured
    };
    CensusRun g_census;

    void LogCensus(CensusRun &c)
    {
      void *m = nullptr;
      D3D12_RANGE all{0, SIZE_T(c.readback_bytes)};
      if (!c.readback || FAILED(c.readback->Map(0, &all, &m)) || !m)
      {
        REXLOG_INFO("pdz_pt_census: the read-back could not be mapped");
        return;
      }
      const float *d = static_cast<const float *>(m);
      const float ex = pt::LightExponent() > 1.0f ? pt::LightExponent() : 1.0f;
      auto dec = [&](float v) { return std::pow(std::max(v, 0.0f), ex); };
      struct Box
      {
        float lo[3], hi[3], c[3], area;
      };
      std::vector<Box> boxes(c.pieces.size());
      const uint32_t n = uint32_t(std::min<size_t>(c.pieces.size(), size_t(c.rows) * 32));
      REXLOG_INFO("pdz_pt_census: pieces: {} glowing pieces in the list ({} measured); decode exponent {:.3f}", c.pieces.size(), n, ex);
      for (uint32_t j = 0; j < n; ++j)
      {
        const float *p = d + (size_t(j / 32) * 128 + size_t(j % 32) * 4) * 4;
        const pt::CensusPiece &q = c.pieces[j];
        Box &b = boxes[j];
        for (int k = 0; k < 3; ++k)
        {
          b.c[k] = p[k];
          b.lo[k] = p[4 + k];
          b.hi[k] = p[8 + k];
        }
        b.area = p[3];
        const float g[3] = {p[12], p[13], p[14]};
        const float gl = 0.2126f * g[0] + 0.7152f * g[1] + 0.0722f * g[2];
        const float gd[3] = {dec(g[0]), dec(g[1]), dec(g[2])};
        const float gdl = 0.2126f * gd[0] + 0.7152f * gd[1] + 0.0722f * gd[2];
        REXLOG_INFO("pdz_pt_census: piece {} key {:016X} ps {:016X} {} tris {} read {} | centre {:.1f} {:.1f} {:.1f} | box {:.1f} {:.1f} {:.1f} .. {:.1f} {:.1f} {:.1f} | "
                    "area {:.1f} cm2 flat {:.2f} | Rare glow colour {:.2f} {:.2f} {:.2f} | mean glow (screen) {:.3f} {:.3f} {:.3f} lum {:.3f} | as light {:.2f} {:.2f} {:.2f} "
                    "lum {:.2f} | lum x area {:.0f} | view z {:.0f}",
                    j, q.key, q.ps, q.card ? "card" : q.emis[0] + q.emis[1] + q.emis[2] > 0.0f ? "map" : "plain", q.tris, int(p[7]), b.c[0], b.c[1], b.c[2], b.lo[0], b.lo[1], b.lo[2], b.hi[0], b.hi[1], b.hi[2], b.area,
                    p[11], q.emis[0], q.emis[1], q.emis[2], g[0], g[1], g[2], gl, gd[0], gd[1], gd[2], gdl, gdl * b.area, p[15]);
      }
      std::vector<float> tri_cm, tri_at, tri_close;
      for (size_t i = 0; i < c.lights.size() && i < size_t(c.all_rows - c.rows) * 128; ++i)
      {
        const float *p = d + (size_t(c.rows) * 128 + i) * 4;
        tri_cm.push_back(p[0]);
        tri_at.push_back(p[1]);
        tri_close.push_back(p[2]);
      }
      c.readback->Unmap(0, nullptr);
      const std::vector<pt::lights::Light> &list = c.lights;
      if (!list.empty())
      {
        REXLOG_INFO("pdz_pt_census: lights: {} placed lights in this frame's list", list.size());
        // (Mon 14 Dec night, STEP 5) the same lines as a tab-separated file <census dir>\<level>_lights.tsv
        const std::string lvl14 = pt::data::ActiveLevel().empty() ? std::string("level") : pt::data::ActiveLevel();
        FILE *lf14 = std::fopen((pt::CensusDir() + "\\" + lvl14 + "_lights.tsv").c_str(), "w");
        if (lf14)
        {
          std::fputs("level\tindex\tid\ttype\tpattern\tno_highlight\tdrawn\tx\ty\tz\tdir\tcolour\tcolour_as_light\treach_cm\tfull_to_cm\tcone_cos\tnearest_glow_box_cm\t"
                     "nearest_glow_box_program\tnearest_glow_triangle_cm\tnearest_glow_triangle_program\tglow_pieces_within_50cm\ttable_kind\ttable_value\ttable_reach\n", lf14);
        }
        for (size_t i = 0; i < list.size(); ++i)
        {
          const pt::lights::Light &q = list[i];
          // the nearest glowing piece: distance from the light to its box (0 inside)
          float best = 1e30f;
          int at = -1;
          for (uint32_t j = 0; j < n; ++j)
          {
            float s = 0.0f;
            for (int k = 0; k < 3; ++k)
            {
              const float o = std::max({boxes[j].lo[k] - q.pos[k], 0.0f, q.pos[k] - boxes[j].hi[k]});
              s += o * o;
            }
            if (s < best)
            {
              best = s;
              at = int(j);
            }
          }
          const float r0 = std::fabs(q.fall[0]) > 1e-9f ? q.reach + 1.0f / q.fall[0] : 0.0f;
          const float c1 = std::fabs(q.fall[2]) > 1e-9f ? -q.fall[3] / q.fall[2] : 0.0f, c0 = std::fabs(q.fall[2]) > 1e-9f ? c1 + 1.0f / q.fall[2] : 0.0f;
          REXLOG_INFO("pdz_pt_census: light {} id {:08X} {}{}{}{} | at {:.1f} {:.1f} {:.1f} | dir {:.3f} {:.3f} {:.3f} | colour {:.3f} {:.3f} {:.3f} as light {:.3f} {:.3f} {:.3f} | "
                      "reach {:.0f} full to {:.0f} | cone cos {:.3f} .. {:.3f} | nearest glowing piece {} at {:.0f} cm (ps {:016X}) | nearest glowing triangle {:.1f} cm "
                      "piece {} (ps {:016X}) pieces within 50 cm {}",
                      i, q.id, q.spot ? "spot" : "point", q.pattern ? " pattern" : "", q.no_highlight ? " no-highlight" : "", q.drawn ? " drawn" : "", q.pos[0], q.pos[1],
                      q.pos[2], q.dir[0], q.dir[1], q.dir[2], q.col[0], q.col[1], q.col[2], dec(q.col[0]), dec(q.col[1]), dec(q.col[2]), q.reach, r0, c1, c0, at,
                      at >= 0 ? std::sqrt(best) : -1.0f, at >= 0 ? c.pieces[size_t(at)].ps : 0ull, i < tri_cm.size() ? tri_cm[i] : -1.0f,
                      i < tri_at.size() ? int(tri_at[i]) : -1,
                      i < tri_at.size() && tri_at[i] >= 0.0f && size_t(tri_at[i]) < c.pieces.size() ? c.pieces[size_t(tri_at[i])].ps : 0ull,
                      i < tri_close.size() ? int(tri_close[i]) : 0);
          if (lf14)
          {
            const pt::data::LightRow *lr = pt::data::FindLight(q.id, q.pos);
            std::fprintf(lf14, "%s\t%zu\t%08X\t%s\t%d\t%d\t%d\t%.1f\t%.1f\t%.1f\t%.3f %.3f %.3f\t%.3f %.3f %.3f\t%.3f %.3f %.3f\t%.0f\t%.0f\t%.3f .. %.3f\t%.0f\t%016llX\t%.1f\t%016llX\t%d\t%s\t%.4f\t%.0f\n",
                         lvl14.c_str(), i, q.id, q.spot ? "spot" : "point", q.pattern ? 1 : 0, q.no_highlight ? 1 : 0, q.drawn ? 1 : 0, q.pos[0], q.pos[1], q.pos[2], q.dir[0], q.dir[1],
                         q.dir[2], q.col[0], q.col[1], q.col[2], dec(q.col[0]), dec(q.col[1]), dec(q.col[2]), q.reach, r0, c1, c0, at >= 0 ? std::sqrt(best) : -1.0f,
                         static_cast<unsigned long long>(at >= 0 ? c.pieces[size_t(at)].ps : 0ull), i < tri_cm.size() ? tri_cm[i] : -1.0f,
                         static_cast<unsigned long long>(i < tri_at.size() && tri_at[i] >= 0.0f && size_t(tri_at[i]) < c.pieces.size() ? c.pieces[size_t(tri_at[i])].ps : 0ull),
                         i < tri_close.size() ? int(tri_close[i]) : 0, lr ? lr->kind : "-", lr ? lr->value : 0.0f, lr ? lr->reach : 0.0f);
          }
        }
        if (lf14)
        {
          std::fclose(lf14);
        }
      }
      pt::CensusLogMaterials();
      REXLOG_INFO("pdz_pt_census: done");
    }

    void RunCensus(NativeDevice &dev)
    {
      CensusRun &c = g_census;
      const uint64_t frame = dev.frame_index();
      if (c.phase == 2)
      {
        if (frame >= c.frame + 6)
        {
          c.phase = 0;
          LogCensus(c);
        }
        return;
      }
      const int32_t want = pt::CensusMon07Dec();
      if (c.phase == 0)
      {
        if (want == c.last)
        {
          return;
        }
        c.last = want;
        if (want > 0)
        {
          pt::SetCensusPiecesWanted(true);
          c.phase = 1;
          c.asked = frame;
        }
        return;
      }
      uint64_t lf = ~0ull;
      const std::vector<pt::CensusPiece> &pieces = pt::CensusPieces(lf);
      if (lf != frame)
      {
        if (frame > c.asked + 30)
        {
          REXLOG_INFO("pdz_pt_census: no glow list was made for it in 30 frames");
          pt::SetCensusPiecesWanted(false);
          c.phase = 0;
        }
        return;
      }
      const uint32_t piece_rows = std::clamp<uint32_t>(uint32_t((pieces.size() + 31) / 32), 1u, 400u);
      // (and rows of placed lights below: each one's nearest glowing triangle)
      pt::LevelLightsNow(c.lights);
      const uint32_t rows = piece_rows + std::min<uint32_t>(uint32_t((c.lights.size() + 127) / 128), 16u);
      const uint64_t bytes = uint64_t(rows) * 128 * 16;
      if (!c.readback || c.readback_bytes < bytes)
      {
        if (c.readback)
        {
          dev.ReleaseLater(c.readback);
        }
        c.readback = dev.CreateBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt_census read-back");
        c.readback_bytes = c.readback ? bytes : 0;
      }
      if (!c.readback || !Make(dev, c.tex, DXGI_FORMAT_R32G32B32A32_FLOAT, 128, rows, true, "pdz_pt_census"))
      {
        REXLOG_INFO("pdz_pt_census: no target");
        pt::SetCensusPiecesWanted(false);
        c.phase = 0;
        return;
      }
      float k[64] = {};
      PtConstants(k, 128, rows, false);
      k[47] = 8.0f + 0.001f * float(piece_rows); // rimc.w: the census (the fraction: where the lights' rows begin)
      dev.Transition(c.tex.res, c.tex.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv};
      const bool ok = fxrt::Trace(dev, fxrt::Pass::kPfTurn, c.tex.format, c.tex.rtv, 128, rows, D3D12_RECT{0, 0, 128, LONG(rows)}, k, srvs, 6);
      pt::SetCensusPiecesWanted(false);
      dev.Transition(c.tex.res, c.tex.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      if (!ok)
      {
        REXLOG_INFO("pdz_pt_census: the pass did not run");
        c.phase = 0;
        return;
      }
      D3D12_TEXTURE_COPY_LOCATION to{}, from{};
      to.pResource = c.readback;
      to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      to.PlacedFootprint.Offset = 0;
      to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, 128, rows, 1, 128 * 16};
      from.pResource = c.tex.res;
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      c.pieces = pieces;
      c.rows = piece_rows;
      c.all_rows = rows;
      c.frame = frame;
      c.phase = 2;
      REXLOG_INFO("pdz_pt_census: {} glowing pieces measured in frame {}", pieces.size(), frame);
    }

    // (Mon 7 Dec, TRACK B, steps 4 and 5: pdz_pt_glow_objects_Mon07Dec) the glow objects' run. The static scene's pieces seen
    // glowing this level, once they have stayed the same for 45 frames: 1 their vertices are copied to a read-back buffer,
    // 2 a worker thread splits them into objects, 3 the turn probe's pass (mode 10) measures each object's mean glow map,
    // 4 a worker thread makes the areas' lists, then the buffer goes live (pt::SetGlowObjectsBuffer). A piece that starts to
    // glow later, or a scene that changes, starts it again; the buffer in use stays until the new one is ready.
    struct GlowObjJob
    {
      pt::gobj::Input in;
      pt::gobj::Built built;
      std::atomic<int> done{0};
    };
    struct GlowListJob
    {
      std::shared_ptr<GlowObjJob> base;
      float centre[3] = {0.0f, 0.0f, 0.0f};
      pt::gobj::Lists lists;
      std::atomic<int> done{0};
    };
    struct GlowObjRun
    {
      int phase = 0;
      uint64_t frame = 0, seen_hash = 0, built_hash = 0, job_hash = 0, wait_until = 0, job_bytes = 0;
      uint32_t stable = 0, gen = 0xFFFFFFFFu, rows = 0;
      std::unordered_map<uint64_t, std::array<float, 3>> lit; // the pieces seen glowing this level: their largest glow colour
      std::vector<pt::gobj::Piece> cand;
      std::shared_ptr<GlowObjJob> job;
      ID3D12Resource *verts_rb = nullptr, *calib_rb = nullptr, *pending = nullptr;
      // the objects' buffer, twice (upload heap, kept mapped): one in use, the other takes the next areas' lists
      ID3D12Resource *buf[2] = {nullptr, nullptr};
      uint8_t *map[2] = {nullptr, nullptr};
      int live_i = 0;
      std::shared_ptr<GlowObjJob> base; // what the buffers were made from
      std::shared_ptr<GlowListJob> lists;
      float centre[3] = {0.0f, 0.0f, 0.0f};
      bool have_lists = false;
      uint64_t swap_frame = 0, lists_made = 0;
      uint32_t lists_off = 0;
      uint64_t verts_bytes = 0, calib_bytes = 0;
      Tex tex;
    };
    GlowObjRun g_gobj;

    ID3D12Resource *GlowObjUpload(NativeDevice &dev, const std::vector<uint8_t> &bytes)
    {
      ID3D12Resource *r = dev.CreateBuffer((uint64_t(bytes.size()) + 255) & ~255ull, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                                           D3D12_RESOURCE_FLAG_NONE, "pdz_pt glow objects");
      void *m = nullptr;
      if (!r || FAILED(r->Map(0, nullptr, &m)) || !m)
      {
        if (r)
        {
          dev.ReleaseLater(r);
        }
        return nullptr;
      }
      std::memcpy(m, bytes.data(), bytes.size());
      r->Unmap(0, nullptr);
      return r;
    }

    void RunGlowObjects(NativeDevice &dev, float strength, float fixture)
    {
      GlowObjRun &r = g_gobj;
      const uint64_t frame = dev.frame_index();
      if (!pt::GlowObjectsOn())
      {
        if (r.buf[0] || r.pending || r.phase != 0 || !r.lit.empty())
        {
          pt::SetGlowObjectsBuffer(0, nullptr, false, false);
          for (int i = 0; i < 2; ++i)
          {
            if (r.buf[i])
            {
              dev.ReleaseLater(r.buf[i]);
            }
            r.buf[i] = nullptr;
            r.map[i] = nullptr;
          }
          r.base.reset();
          r.lists.reset(); // (a worker still at it keeps its own job alive and touches nothing else)
          r.have_lists = false;
          if (r.pending)
          {
            dev.ReleaseLater(r.pending);
          }
          r.pending = nullptr;
          r.phase = 0;
          r.job.reset();
          r.lit.clear();
          r.built_hash = r.seen_hash = 0;
          r.stable = 0;
        }
        return;
      }
      uint64_t listed = ~0ull;
      const std::vector<pt::gobj::Piece> &notes = pt::GlowStaticPieces(listed);
      if (listed != frame)
      {
        return;
      }
      if (const uint32_t gen = fxrt::StaticGeneration(); gen != r.gen)
      {
        r.gen = gen; // (another level)
        r.lit.clear();
      }
      r.cand.clear();
      uint64_t hash = 1469598103934665603ull;
      for (const pt::gobj::Piece &p : notes)
      {
        auto it = r.lit.find(p.key);
        if (it == r.lit.end())
        {
          if (!(p.emis[0] > 0.0f || p.emis[1] > 0.0f || p.emis[2] > 0.0f))
          {
            continue;
          }
          it = r.lit.emplace(p.key, std::array<float, 3>{0.0f, 0.0f, 0.0f}).first;
        }
        pt::gobj::Piece q = p;
        for (int c = 0; c < 3; ++c)
        {
          it->second[c] = std::max(it->second[c], p.emis[c]);
          q.emis[c] = it->second[c];
        }
        r.cand.push_back(q);
        for (const uint64_t v : {uint64_t(p.gi), p.key, uint64_t(p.tris)})
        {
          hash = (hash ^ v) * 1099511628211ull;
        }
      }
      r.stable = hash == r.seen_hash ? r.stable + 1 : 0;
      r.seen_hash = hash;
      const auto give_up = [&](const char *why, uint64_t wait) {
        REXLOG_INFO("pdz_pt_glow_objects: {} (tried again in {} frames)", why, wait);
        if (r.pending)
        {
          dev.ReleaseLater(r.pending);
          r.pending = nullptr;
        }
        r.job.reset();
        r.phase = 0;
        r.wait_until = frame + wait;
      };
      // (step 5) the areas' lists follow the camera: made again on a worker thread when it has moved 8 m, copied into the
      // buffer that is not in use (12 frames after it last was), then the two change places
      if (r.base && r.buf[0] && r.buf[1] && pt::LightAreasOn() && g.view.have)
      {
        if (r.lists)
        {
          if (r.lists->base != r.base)
          {
            r.lists.reset();
          }
          else if (r.lists->done.load(std::memory_order_acquire) == 1 && frame >= r.swap_frame + 12)
          {
            const pt::gobj::Lists &ls = r.lists->lists;
            const int to = 1 - r.live_i;
            if (!ls.bytes.empty() && ls.bytes.size() <= pt::gobj::kListsWorstBytes)
            {
              std::memcpy(r.map[to] + r.lists_off, ls.bytes.data(), ls.bytes.size());
              pt::gobj::PutListsHeader(r.map[to], r.lists_off);
              r.live_i = to;
              r.swap_frame = frame;
              std::memcpy(r.centre, ls.centre, 12);
              pt::SetGlowObjectsBuffer(r.buf[to]->GetGPUVirtualAddress(), &r.base->in.pieces, true, true);
              if (!r.have_lists || (++r.lists_made & 15) == 0)
              {
                REXLOG_INFO("pdz_pt_glow_objects: the areas' lists round ({:.0f} {:.0f} {:.0f}): {} areas ({} empty), {} entries, at most {} "
                            "in one, {} KB, made in {:.0f} ms ({} so far)",
                            ls.centre[0], ls.centre[1], ls.centre[2], ls.cells, ls.empty, ls.refs, ls.most, ls.bytes.size() >> 10, ls.ms, r.lists_made + 1);
              }
              if (!r.have_lists)
              {
                // (the Datacore question) the objects that matter most where the camera stands
                const pt::gobj::Built &bb = r.base->built;
                uint32_t oo = 0;
                std::memcpy(&oo, bb.bytes.data() + 12, 4);
                for (uint32_t k = 0; k < ls.top; ++k)
                {
                  const uint32_t j = ls.top_obj[k];
                  if (j >= bb.objects)
                  {
                    continue;
                  }
                  float o[12];
                  uint32_t u[3];
                  std::memcpy(o, bb.bytes.data() + oo + size_t(j) * pt::gobj::kObjectBytes, 48);
                  std::memcpy(u, bb.bytes.data() + oo + size_t(j) * pt::gobj::kObjectBytes + 16, 12);
                  const pt::gobj::Piece &pc = r.base->in.pieces[bb.piece_of[j]];
                  const float dx = o[0] - ls.centre[0], dy = o[1] - ls.centre[1], dz = o[2] - ls.centre[2];
                  REXLOG_INFO("pdz_pt_glow_objects: at the camera, share {:.3f}: object {} of piece gi {} key {:016X} flags {:08X}, {} triangles, "
                              "{:.0f} cm2, radius {:.0f} cm, {:.0f} cm away at ({:.0f} {:.0f} {:.0f}), glow colour {:.3f} {:.3f} {:.3f} x mean map "
                              "{:.3f} {:.3f} {:.3f}",
                              ls.top_share[k], j, pc.gi, pc.key, pc.flags, u[2], o[3], o[11], std::sqrt(dx * dx + dy * dy + dz * dz), o[0], o[1], o[2],
                              pc.emis[0], pc.emis[1], pc.emis[2], o[8], o[9], o[10]);
                }
              }
              r.have_lists = true;
            }
            r.lists.reset();
          }
        }
        else
        {
          float eye[3] = {0.0f, 0.0f, 0.0f}, moved = 0.0f;
          for (int a = 0; a < 3; ++a)
          {
            for (int b2 = 0; b2 < 3; ++b2)
            {
              eye[a] -= g.view.rot[3 * b2 + a] * g.view.pos[b2];
            }
            moved = std::max(moved, std::fabs(eye[a] - r.centre[a]));
          }
          if (!r.have_lists || moved > 800.0f)
          {
            r.lists = std::make_shared<GlowListJob>();
            r.lists->base = r.base;
            std::memcpy(r.lists->centre, eye, 12);
            std::thread([job = r.lists]() {
              pt::gobj::BuildLists(job->base->in, job->base->built, job->centre, job->lists);
              job->done.store(1, std::memory_order_release);
            }).detach();
          }
        }
      }
      if (r.phase == 0)
      {
        if (r.cand.empty() || hash == r.built_hash || r.stable < 45 || frame < r.wait_until)
        {
          return;
        }
        uint64_t verts = 0;
        for (const pt::gobj::Piece &p : r.cand)
        {
          verts += uint64_t(p.tris) * 3;
        }
        const uint64_t bytes = verts * pt::gobj::kVertexBytes;
        if (verts == 0 || bytes > (96ull << 20))
        {
          give_up("too many glowing triangles", 3600);
          return;
        }
        if (!r.verts_rb || r.verts_bytes < bytes)
        {
          if (r.verts_rb)
          {
            dev.ReleaseLater(r.verts_rb);
          }
          r.verts_rb = dev.CreateBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt glow objects vertices");
          r.verts_bytes = r.verts_rb ? bytes : 0;
        }
        std::vector<uint32_t> gis(r.cand.size()), tris(r.cand.size()), first(r.cand.size());
        for (size_t i = 0; i < r.cand.size(); ++i)
        {
          gis[i] = r.cand[i].gi;
          tris[i] = r.cand[i].tris;
        }
        if (!r.verts_rb || !fxrt::CopyStaticVertices(dev, gis.data(), tris.data(), uint32_t(gis.size()), r.verts_rb, first.data()))
        {
          give_up("the pieces' vertices could not be copied", 300);
          return;
        }
        r.job = std::make_shared<GlowObjJob>();
        r.job->in.pieces = r.cand;
        for (size_t i = 0; i < r.cand.size(); ++i)
        {
          r.job->in.pieces[i].first = first[i];
        }
        r.job->in.geos = fxrt::StaticGeometryCount();
        r.job->in.exponent = pt::LightExponent() > 1.0f ? pt::LightExponent() : 1.0f;
        r.job->in.strength = strength;
        r.job_hash = hash;
        r.job_bytes = bytes;
        r.frame = frame;
        r.phase = 1;
        return;
      }
      if (r.phase == 1)
      {
        if (frame < r.frame + 6)
        {
          return;
        }
        void *m = nullptr;
        D3D12_RANGE all{0, SIZE_T(r.job_bytes)};
        if (FAILED(r.verts_rb->Map(0, &all, &m)) || !m)
        {
          give_up("the vertices' read-back could not be mapped", 300);
          return;
        }
        r.job->in.verts.assign(static_cast<const uint8_t *>(m), static_cast<const uint8_t *>(m) + r.job_bytes);
        r.verts_rb->Unmap(0, nullptr);
        std::thread([job = r.job]() {
          pt::gobj::Build(job->in, job->built);
          job->done.store(1, std::memory_order_release);
        }).detach();
        r.frame = frame;
        r.phase = 2;
        return;
      }
      if (r.phase == 2)
      {
        if (r.job->done.load(std::memory_order_acquire) != 1)
        {
          return;
        }
        const pt::gobj::Built &b = r.job->built;
        if (b.objects == 0)
        {
          r.built_hash = r.job_hash;
          give_up("no object in the glowing pieces", 600);
          return;
        }
        // (the pass's pipeline is made on a worker thread: the turn probe's program is a large one)
        if (!fxrt::PassPipelineReady(dev, fxrt::Pass::kPfTurn, DXGI_FORMAT_R32G32B32A32_FLOAT))
        {
          if (frame > r.frame + 3600)
          {
            give_up("the calibration pass's pipeline was not made", 36000);
          }
          return;
        }
        r.rows = (b.objects + 3) / 4;
        const uint64_t bytes = uint64_t(r.rows) * 256 * 16;
        if (!r.calib_rb || r.calib_bytes < bytes)
        {
          if (r.calib_rb)
          {
            dev.ReleaseLater(r.calib_rb);
          }
          r.calib_rb = dev.CreateBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt glow objects calibration");
          r.calib_bytes = r.calib_rb ? bytes : 0;
        }
        r.pending = GlowObjUpload(dev, b.bytes);
        if (!r.pending || !r.calib_rb || !Make(dev, r.tex, DXGI_FORMAT_R32G32B32A32_FLOAT, 256, r.rows, true, "pdz_pt glow objects calibration"))
        {
          give_up("no buffer or target for the calibration", 600);
          return;
        }
        float k[64] = {};
        PtConstants(k, 256, r.rows, false);
        k[47] = 10.0f; // rimc.w: the glow objects' calibration
        k[53] = fixture;  // sgi.y: a lamp's fixture zone (a glow in it counts for nothing)
        k[55] = strength; // sgi.w: the glow's strength, as the trace has it
        dev.Transition(r.tex.res, r.tex.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv};
        fxrt::SetGlowObjectsOverride(r.pending->GetGPUVirtualAddress());
        const bool ok = fxrt::Trace(dev, fxrt::Pass::kPfTurn, r.tex.format, r.tex.rtv, 256, r.rows, D3D12_RECT{0, 0, 256, LONG(r.rows)}, k, srvs, 6);
        fxrt::SetGlowObjectsOverride(0);
        dev.Transition(r.tex.res, r.tex.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (!ok)
        {
          give_up("the calibration pass did not run", 300);
          return;
        }
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = r.calib_rb;
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Offset = 0;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, 256, r.rows, 1, 256 * 16};
        from.pResource = r.tex.res;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        r.frame = frame;
        r.phase = 3;
        return;
      }
      if (r.phase == 3)
      {
        if (frame < r.frame + 6)
        {
          return;
        }
        pt::gobj::Built &b = r.job->built;
        void *m = nullptr;
        D3D12_RANGE all{0, SIZE_T(uint64_t(r.rows) * 256 * 16)};
        if (FAILED(r.calib_rb->Map(0, &all, &m)) || !m)
        {
          give_up("the calibration's read-back could not be mapped", 300);
          return;
        }
        // each object's mean glow map (64 samples); an object whose piece's glow colour was 0 in that frame takes the mean
        // of the others
        const float *d = static_cast<const float *>(m);
        uint32_t obj_off = 0;
        std::memcpy(&obj_off, b.bytes.data() + 12, 4);
        std::vector<uint8_t> known(b.objects, 0);
        double mean[3] = {0.0, 0.0, 0.0}, lo = 1e30, hi = 0.0;
        uint32_t n_known = 0;
        for (uint32_t j = 0; j < b.objects; ++j)
        {
          const float *p = d + (size_t(j / 4) * 256 + size_t(j % 4) * 64) * 4;
          double t[3] = {0.0, 0.0, 0.0}, n = 0.0;
          for (uint32_t s2 = 0; s2 < 64; ++s2)
          {
            if (p[s2 * 4 + 3] > 0.5f)
            {
              for (int c = 0; c < 3; ++c)
              {
                const float v = p[s2 * 4 + c];
                t[c] += std::isfinite(v) ? std::clamp(v, 0.0f, 64.0f) : 0.0f;
              }
              n += 1.0;
            }
          }
          if (n > 0.0)
          {
            known[j] = 1;
            ++n_known;
            float tf[3];
            for (int c = 0; c < 3; ++c)
            {
              tf[c] = float(t[c] / n);
              mean[c] += tf[c];
            }
            std::memcpy(b.bytes.data() + obj_off + size_t(j) * pt::gobj::kObjectBytes + 32, tf, 12);
            const double l = 0.2126 * tf[0] + 0.7152 * tf[1] + 0.0722 * tf[2];
            lo = std::min(lo, l);
            hi = std::max(hi, l);
          }
        }
        r.calib_rb->Unmap(0, nullptr);
        float fill[3] = {1.0f, 1.0f, 1.0f};
        for (int c = 0; c < 3 && n_known; ++c)
        {
          fill[c] = float(mean[c] / double(n_known));
        }
        for (uint32_t j = 0; j < b.objects; ++j)
        {
          if (!known[j])
          {
            std::memcpy(b.bytes.data() + obj_off + size_t(j) * pt::gobj::kObjectBytes + 32, fill, 12);
          }
        }
        REXLOG_INFO("pdz_pt_glow_objects: {} pieces ({} triangles, {} connected parts) -> {} objects (cut every {:.0f} cm) in {:.0f} ms; "
                    "mean glow map measured for {} (the others take the mean {:.3f} {:.3f} {:.3f}); its luminance {:.4f} to {:.3f}",
                    b.pieces, b.triangles, b.connected, b.objects, b.cut_cm, b.ms, n_known, fill[0], fill[1], fill[2], n_known ? lo : 0.0, hi);
        // (the Datacore question) glowing glass and water: seen, but no lights (a path's ray never meets them); the log
        // says how much of the objects' light they would have been. Test bit 32 keeps them
        {
          double kind[4];
          const bool keep = (pt::GlowObjectsTest() & 32u) != 0;
          pt::gobj::KindShares(r.job->in, b, !keep, kind);
          const double all = std::max(kind[0] + kind[1] + kind[2] + kind[3], 1e-30);
          REXLOG_INFO("pdz_pt_glow_objects: the objects' light by kind of piece: solid {:.1f} %, glass {:.1f} %, water {:.1f} %, cut out by a "
                      "texture {:.1f} %; glass and water {} (glass + water are {:.1f} times the rest)",
                      100.0 * kind[0] / all, 100.0 * kind[1] / all, 100.0 * kind[2] / all, 100.0 * kind[3] / all,
                      keep ? "KEPT as lights (test 32)" : "left out: seen only", (kind[1] + kind[2]) / std::max(kind[0] + kind[3], 1e-30));
        }
        pt::gobj::SetShares(r.job->in, b);
        // the two buffers (each with room for the areas' lists), the objects in both; the first goes live now
        const uint32_t lists_off = pt::gobj::ListsOffset(b);
        const uint64_t size = (uint64_t(lists_off) + pt::gobj::kListsWorstBytes + 255) & ~255ull;
        ID3D12Resource *nb[2] = {nullptr, nullptr};
        uint8_t *nm[2] = {nullptr, nullptr};
        bool made = true;
        for (int i = 0; i < 2; ++i)
        {
          nb[i] = dev.CreateBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, "pdz_pt glow objects");
          void *mm = nullptr;
          if (!nb[i] || FAILED(nb[i]->Map(0, nullptr, &mm)) || !mm)
          {
            made = false;
            break;
          }
          nm[i] = static_cast<uint8_t *>(mm);
          std::memcpy(nm[i], b.bytes.data(), b.bytes.size());
        }
        if (!made)
        {
          for (int i = 0; i < 2; ++i)
          {
            if (nb[i])
            {
              dev.ReleaseLater(nb[i]);
            }
          }
          give_up("no buffer for the objects", 600);
          return;
        }
        for (int i = 0; i < 2; ++i)
        {
          if (r.buf[i])
          {
            dev.ReleaseLater(r.buf[i]);
          }
          r.buf[i] = nb[i];
          r.map[i] = nm[i];
        }
        if (r.pending)
        {
          dev.ReleaseLater(r.pending);
          r.pending = nullptr;
        }
        r.live_i = 0;
        r.lists_off = lists_off;
        r.have_lists = false;
        r.lists.reset();
        r.swap_frame = frame;
        r.base = r.job;
        pt::SetGlowObjectsBuffer(r.buf[0]->GetGPUVirtualAddress(), &r.base->in.pieces, true, false);
        REXLOG_INFO("pdz_pt_glow_objects: live: {} objects, {} KB (the areas' lists follow)", b.objects, b.bytes.size() >> 10);
        r.built_hash = r.job_hash;
        r.job.reset();
        r.phase = 0;
      }
    }

    std::string TurnProbeText()
    {
      TurnProbe &p = g_turn;
      std::string t;
      if (p.frames[0] > 5)
      {
        auto part = [&](int w) {
          return fmt::format("{} surfaces, {} colours, {} lamp or sky light, {} sun shadows changed in {} frames", p.changed[w][0], p.changed[w][1], p.changed[w][2],
                             p.changed[w][3], p.frames[w]);
        };
        t = " | 256 fixed directions, turning: " + part(0) + "; not turning: " + part(1);
        if (p.at >= 0)
        {
          const float i = float(p.at), y = 0.95f - 1.5f * (i + 0.5f) / 256.0f, a = 2.3999632f * i;
          t += fmt::format("; most often towards heading {:.0f}, {:.0f} up: {:.0f} -> {:.0f} cm (-1 = the sky)", std::atan2(std::cos(a), std::sin(a)) * 57.29578f,
                           std::asin(y) * 57.29578f, p.from[0], p.to[0]);
        }
      }
      if (p.sun_by[0] + p.sun_by[1] > 0)
      {
          t += fmt::format("; sun shadow changes while turning by their blocker: static scene {}, per-frame scene {}; blocker cut out {} / {}, "
                           "its texture known {} / {}, glass or water {} / {}, no record {} / {} (frame it shadows / frame it does not)",
                           p.sun_by[0], p.sun_by[1], p.sun_flag[0][0], p.sun_flag[1][0], p.sun_flag[0][1], p.sun_flag[1][1], p.sun_flag[0][2],
                           p.sun_flag[1][2], p.sun_flag[0][3], p.sun_flag[1][3]);
          std::vector<std::pair<uint64_t, uint32_t>> v(p.sun_key.begin(), p.sun_key.end());
          std::sort(v.begin(), v.end(), [](const auto &l, const auto &r) { return l.second > r.second; });
          for (size_t i = 0; i < v.size() && i < 4; ++i)
          {
            uint64_t vs = 0;
            uint32_t model = 0;
            const bool known = fxrt::CensusOf(v[i].first, vs, model);
            t += fmt::format(" [key {:016x} x{}: vs {:016x} model {:08X}{}]", v[i].first, v[i].second, vs, model, known ? "" : " (census off)");
          }
        }
      if (pt::TurnLog() >= 3)
      {
        t += fmt::format("; sun shadow changes while turning by the blocker's distance: under 2 cm {}, 2-10 {}, 10-50 {}, 50-200 {}, 200-1000 {}, "
                         "further {}{}", p.sun_far[0], p.sun_far[1], p.sun_far[2], p.sun_far[3], p.sun_far[4], p.sun_far[5],
                         pt::TurnLog() >= 5 ? " (turn log 5: these are 1e4 x |cos| of the blocker's face to the ray, not cm)" :
                         pt::TurnLog() >= 4 ? " (turn log 4: these are the hit's smallest barycentric x 1e4, not cm)" : "");
      }
      if (pt::TurnLog() >= 3)
      {
        t += fmt::format("; the probed surface's distance moved between the two frames: under 0.01 cm {}, 0.01-0.1 {}, 0.1-1 {}, 1-3 {}, more {}",
                         p.sun_dt[0], p.sun_dt[1], p.sun_dt[2], p.sun_dt[3], p.sun_dt[4]);
        t += fmt::format("; the probed surface static {}, per frame {}", p.sun_dyn[0], p.sun_dyn[1]);
        if (!p.surf_key.empty())
        {
          std::vector<std::pair<uint64_t, uint32_t>> v(p.surf_key.begin(), p.surf_key.end());
          std::sort(v.begin(), v.end(), [](const auto &l, const auto &r) { return l.second > r.second; });
          t += "; the per-frame probed surfaces:";
          for (size_t i = 0; i < v.size() && i < 6; ++i)
          {
            uint64_t vs = 0;
            uint32_t model = 0;
            const bool known = fxrt::CensusOf(v[i].first, vs, model);
            t += fmt::format(" [key {:016x} x{}: vs {:016x} model {:08X}{}]", v[i].first, v[i].second, vs, model, known ? "" : " (census off)");
          }
          p.surf_key.clear();
        }
        if (pt::TurnLog() >= 6)
        {
          for (int w2 = 0; w2 < 2; ++w2)
          {
            t += fmt::format("; traced vs Rare's depth {}: static {} points, mean |error| {:.2f} cm, off {}; per frame {} points, mean {:.2f} cm, off {}",
                             w2 == 0 ? "turning" : "still", p.gn[w2][0], p.gn[w2][0] ? p.gsum[w2][0] / p.gn[w2][0] : 0.0, p.gbad[w2][0],
                             p.gn[w2][1], p.gn[w2][1] ? p.gsum[w2][1] / p.gn[w2][1] : 0.0, p.gbad[w2][1]);
            t += fmt::format(" (last frame's camera fits better: static {}, per frame {})", p.glast[w2][0], p.glast[w2][1]);
          }
          std::memset(p.gsum, 0, sizeof(p.gsum));
          std::memset(p.gn, 0, sizeof(p.gn));
          std::memset(p.gbad, 0, sizeof(p.gbad));
          std::memset(p.glast, 0, sizeof(p.glast));
        }
        p.sun_dyn[0] = p.sun_dyn[1] = 0;
      }
      std::memset(p.sun_dt, 0, sizeof(p.sun_dt));
      std::memset(p.sun_far, 0, sizeof(p.sun_far));
      p.sun_by[0] = p.sun_by[1] = 0;
      std::memset(p.sun_flag, 0, sizeof(p.sun_flag));
      p.sun_key.clear();
      std::memset(p.frames, 0, sizeof(p.frames));
      std::memset(p.changed, 0, sizeof(p.changed));
      std::memset(p.by, 0, sizeof(p.by));
      p.at = -1;
      return t;
    }

    // (Sat 5 Dec) What this frame's light is made of, in world terms: while the eye stands still and only turns, none of it may
    // change. One line after each turn on the spot (over 30 degrees), naming what did.
    void TurnLog(NativeDevice &dev)
    {
      const int32_t mode = pt::TurnLog();
      if (mode == 0 || !g.view.have)
      {
        return;
      }
      constexpr int kN = 27;
      static const char *const kNames[kN] = {"sun x", "sun y", "sun z", "sun red", "sun green", "sun blue", "sun shade red", "sun shade green",
                                             "sun shade blue", "sky axis x", "sky axis y", "sky axis z", "sky red", "sky green", "sky blue",
                                             "ground red", "ground green", "ground blue", "lights", "flash lights", "flash brightness",
                                             "level batches", "kept objects", "shadow-only pieces", "moving triangles", "sky pieces",
                                             "glass panes and glow cards"};
      const float *R = g.view.rot, *p = g.view.pos;
      auto world = [&](const float v[3], float o[3]) {
        for (int c = 0; c < 3; ++c)
        {
          o[c] = R[c] * v[0] + R[3 + c] * v[1] + R[6 + c] * v[2];
        }
      };
      float v[kN], eye[3];
      world(g.sun, v);
      std::memcpy(v + 3, g.c1, 12);
      std::memcpy(v + 6, g.c3, 12);
      world(g.c4, v + 9);
      std::memcpy(v + 12, g.c5, 12);
      std::memcpy(v + 15, g.c6, 12);
      float l[4];
      pt::LightSums(l);
      uint32_t n[6];
      fxrt::SceneCounts(n);
      v[18] = l[0];
      v[19] = l[1];
      v[20] = l[3];
      v[21] = float(n[0]);
      v[22] = float(n[1]);
      v[23] = float(n[2]);
      v[24] = float(n[4]);
      v[25] = float(pt::sky::Pieces());
      v[26] = float(n[5]);
      world(p, eye);
      for (float &e : eye)
      {
        e = -e; // (Sat 5 Dec) the eye = -(world to view)' x translation; without the sign the probe traced from the eye's mirror image
      }
      const float yaw = std::atan2(R[6], R[8]) * 57.29578f; // the view's backward axis in the world
      RunTurnProbe(dev, eye, yaw);
      struct Run
      {
        float eye[3], lo[kN], hi[kN], yaw, turned;
        uint32_t frames, flips[kN], quiet;
        float last[kN];
      };
      static Run s{};
      const bool still = s.frames != 0 && std::fabs(eye[0] - s.eye[0]) + std::fabs(eye[1] - s.eye[1]) + std::fabs(eye[2] - s.eye[2]) < 6.0f;
      if (mode == 2)
      {
        REXLOG_INFO("pdz_pt_full turn: eye {:.2f} {:.2f} {:.2f}", eye[0], eye[1], eye[2]);
        REXLOG_INFO("pdz_pt_full turn: frame {} yaw {:.1f} sun {:.4f} {:.4f} {:.4f} colour {:.3f} {:.3f} {:.3f} shade {:.3f} {:.3f} {:.3f} sky {:.3f} {:.3f} {:.3f} ground "
                    "{:.3f} {:.3f} {:.3f} | lights {} ({:.3f}) flash {} ({:.3f}) | level {} objects {} shadow-only {} moving {} ({} triangles)",
                    dev.frame_index(), yaw, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[12], v[13], v[14], v[15], v[16], v[17], l[0], l[2], l[1], l[3],
                    n[0], n[1], n[2], n[3], n[4]);
      }
      // (Sat 5 Dec) also once the view has stood still for 30 frames after a turn: no step needed
      if (!still || s.frames > 1800 || (s.turned > 30.0f && s.quiet >= 30))
      {
        if (s.frames > 20 && s.turned > 30.0f)
        {
          std::string t;
          for (int i = 0; i < kN; ++i)
          {
            const float d = s.hi[i] - s.lo[i], m = std::max(std::fabs(s.hi[i]), std::fabs(s.lo[i]));
            if (d > (i < 18 ? 0.002f + 0.005f * m : i == 24 ? 0.02f * m + 50.0f : 0.5f * float(i != 20) + 0.01f))
            {
              t += fmt::format(" {} {:.3f}..{:.3f} ({} changes);", kNames[i], s.lo[i], s.hi[i], s.flips[i]);
            }
          }
          REXLOG_INFO("pdz_pt_full: turned {:.0f} degrees on the spot at ({:.0f} {:.0f} {:.0f}), {} frames: {}", s.turned, s.eye[0], s.eye[1], s.eye[2], s.frames,
                      (t.empty() ? " nothing in the light or the scene changed" : "CHANGED" + t) + TurnProbeText());
        }
        TurnProbeText(); // (forgets what it has)
        s = Run{};
        std::memcpy(s.eye, eye, 12);
        std::memcpy(s.lo, v, sizeof(v));
        std::memcpy(s.hi, v, sizeof(v));
        std::memcpy(s.last, v, sizeof(v));
        s.yaw = yaw;
      }
      float dy = std::fabs(yaw - s.yaw);
      dy = dy > 180.0f ? 360.0f - dy : dy;
      s.turned += dy;
      s.quiet = dy < 0.05f ? s.quiet + 1 : 0;
      s.yaw = yaw;
      ++s.frames;
      for (int i = 0; i < kN; ++i)
      {
        s.lo[i] = std::min(s.lo[i], v[i]);
        s.hi[i] = std::max(s.hi[i], v[i]);
        s.flips[i] += std::fabs(v[i] - s.last[i]) > 0.002f + 0.005f * std::fabs(v[i]) ? 1u : 0u;
        s.last[i] = v[i];
      }
    }

    // (Mon 7 Dec, part 6, testing) the noise measurement (pdz_pt_noise_measure_Mon07Dec = N frames; needs pdz_pt_log): once
    // the camera has stood still 40 frames, for N frames the trace is run four more times a frame, each time with one
    // source of the light alone (lamps, glowing surfaces, sun / moon, bounced light), and every frame's value of each is
    // added up a pixel (every 4th pixel each way): the sum, the sum of squares and the sum of squared frame-to-frame
    // changes. The same for the whole traced light, the traced reflections (last frame's) and the picture Ray
    // Reconstruction is given. Read back at the end; the log says each source's mean, its noise, and its share of the noise.
    // The sources of the light are weighed by the surface's colour (Ray Reconstruction's own guide) and the exposure, so
    // they stand in the picture's units. Nothing of this runs, and no texture of it exists, when the switch is 0.
    struct NoiseRun
    {
      // lamps, glowing surfaces, sun / moon, bounced light, all traced light, reflections, Ray Reconstruction's input, and (RTXDI on)
      // the samples a pixel's pick stands on (the reservoir's M after reuse: not light, a proof that the reuse adds up), and
      // (Tue 8 Dec, TRACK B: pdz_pt_noise_models_Tue08Dec) the mark of a moving model (1 or 0 a frame: not light);
      // (Tue 8 Dec, TRACK B: the speckle count) 9 the reflections as light (5 keeps its screen-coded figure), 10 what Rare's
      // glass reflects, as light. Three blocks of targets: the sums, then the brightest sample (its colour, a its brightness),
      // then the frames above 0.25 x / 1 x / 4 x white and the frames it was a speckle
      static constexpr uint32_t kSources = 11, kBlocks = 3;
      Tex split, copy, acc[kBlocks * kSources][2];
      ID3D12Resource *readback = nullptr;
      const float *mapped = nullptr;
      uint64_t readback_bytes = 0, frame = ~0ull;
      int32_t last = 0;
      uint32_t state = 0; // 0 idle, 1 waiting for a still camera, 2 measuring, 3 copy next frame, 4 waiting for the read-back
      uint32_t want = 0, still = 0, n = 0, rr_n = 0, aw = 0, ah = 0, weighed = 0;
      bool rr_pending = false, hist = false, models = false, glass = false;
    };
    NoiseRun g_noise;

    void NoiseFree(NativeDevice &dev)
    {
      NoiseRun &m = g_noise;
      Free(dev, m.split);
      Free(dev, m.copy);
      for (auto &pair : m.acc)
      {
        Free(dev, pair[0]);
        Free(dev, pair[1]);
      }
      if (m.readback)
      {
        if (m.mapped)
        {
          m.readback->Unmap(0, nullptr);
        }
        dev.ReleaseLater(m.readback);
        m.readback = nullptr;
        m.mapped = nullptr;
        m.readback_bytes = 0;
      }
      m.state = 0;
      m.rr_pending = false;
    }

    // one frame's value of a source added to its sums. `every`: the sample's pixels a pixel of the sums
    bool NoiseAdd(NativeDevice &dev, uint32_t source, uint32_t index, const float *k, D3D12_CPU_DESCRIPTOR_HANDLE sample, uint32_t every, bool weigh,
                  bool mark = false, bool coded = false)
    {
      NoiseRun &m = g_noise;
      Tex &out = m.acc[source][index & 1], &last = m.acc[source][(index & 1) ^ 1];
      Tex *albedo = weigh && g.rr_guide[3].res && g.rr_guide[3].w == g.dep.w && g.rr_guide[3].h == g.dep.h ? &g.rr_guide[3] : nullptr;
      Tex *meter = (albedo || coded) && g.pf_meter_frame != ~0ull && g.pf_meter_frame + 2 >= dev.frame_index() && g.pf_meter[g.pf_meter_at].res ? &g.pf_meter[g.pf_meter_at] : nullptr;
      float kk[64];
      std::memcpy(kk, k, sizeof(kk));
      kk[28] = index ? 1.0f : 0.0f;                         // prm.x: the sums so far are in t_b
      kk[29] = albedo ? (meter ? 2.0f : 1.0f) : coded && meter ? 3.0f : 0.0f; // prm.y: weighed by the surface's colour (t_c), and the
                                                            // exposure (t_d); 3: a screen-coded sample by the exposure alone
      kk[40] = float(std::max(every, 1u));                  // cg.x
      kk[41] = mark ? 1.0f : 0.0f;                          // cg.y: the value is the sample's alpha mark (a moving model: 1)
      kk[42] = 0.0f;                                        // cg.z: the sums (1 the brightest sample, 2 the speckle counts)
      kk[43] = coded ? 1.0f : 0.0f;                         // cg.w: the sample is screen-coded: decoded to light
      if (weigh && source == 0)
      {
        m.weighed = uint32_t(kk[29]);
      }
      dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      for (Tex *t : {index ? &last : nullptr, albedo, meter})
      {
        if (t)
        {
          dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
      }
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[7] = {g.dep.srv, g.nrm.srv, sample, g.null_srv, index ? last.srv : g.null_srv,
                                                   albedo ? albedo->srv : g.null_srv, meter ? meter->srv : g.null_srv};
      bool ok = fxrt::Trace(dev, fxrt::Pass::kPfNoise, out.format, out.rtv, m.aw, m.ah, D3D12_RECT{0, 0, LONG(m.aw), LONG(m.ah)}, kk, srvs, 7);
      dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      // (Tue 8 Dec, TRACK B: the speckle count) the brightest sample, then the counts (they read this frame's sum: `out`)
      for (uint32_t b = 1; ok && b < NoiseRun::kBlocks && source != 7 && source != 8; ++b)
      {
        Tex &o2 = m.acc[b * NoiseRun::kSources + source][index & 1], &l2 = m.acc[b * NoiseRun::kSources + source][(index & 1) ^ 1];
        kk[42] = float(b);
        kk[31] = float(index + 1); // prm.w: the frames in the sum
        dev.Transition(o2.res, o2.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        if (index)
        {
          dev.Transition(l2.res, l2.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE s2[7] = {g.dep.srv, g.nrm.srv, sample, out.srv, index ? l2.srv : g.null_srv, albedo ? albedo->srv : g.null_srv,
                                                   meter ? meter->srv : g.null_srv};
        ok = fxrt::Trace(dev, fxrt::Pass::kPfNoise, o2.format, o2.rtv, m.aw, m.ah, D3D12_RECT{0, 0, LONG(m.aw), LONG(m.ah)}, kk, s2, 7);
        dev.Transition(o2.res, o2.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      return ok;
    }

    void NoiseCopy(NativeDevice &dev)
    {
      NoiseRun &m = g_noise;
      const uint64_t each = uint64_t(m.aw) * 16 * m.ah; // (aw a multiple of 16 and ah even: rows of 256 bytes' multiples, parts of 512's)
      const uint64_t bytes = each * NoiseRun::kSources * NoiseRun::kBlocks;
      if (!m.readback || m.readback_bytes < bytes)
      {
        if (m.readback)
        {
          m.readback->Unmap(0, nullptr);
          dev.ReleaseLater(m.readback);
        }
        m.mapped = nullptr;
        m.readback = dev.CreateBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_pt_noise read-back");
        void *p = nullptr;
        if (!m.readback || FAILED(m.readback->Map(0, nullptr, &p)) || !p)
        {
          REXLOG_INFO("pdz_pt_noise: no read-back buffer: the measurement is dropped");
          if (m.readback)
          {
            dev.ReleaseLater(m.readback);
            m.readback = nullptr;
          }
          NoiseFree(dev);
          return;
        }
        m.mapped = static_cast<const float *>(p);
        m.readback_bytes = bytes;
      }
      for (uint32_t j = 0; j < NoiseRun::kSources * NoiseRun::kBlocks; ++j)
      {
        const uint32_t i = j % NoiseRun::kSources;
        const uint32_t count = i == 6 ? m.rr_n : (i == 7 && !m.hist) || (i == 8 && !m.models) || (i == 10 && !m.glass) ? 0u : m.n;
        if (!count || (j >= NoiseRun::kSources && (i == 7 || i == 8)))
        {
          continue;
        }
        Tex &t = m.acc[j][(count - 1) & 1];
        dev.Transition(t.res, t.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = m.readback;
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Offset = each * j;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, m.aw, m.ah, 1, m.aw * 16};
        from.pResource = t.res;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      }
      m.frame = dev.frame_index();
      m.state = 4;
    }

    void NoiseReport(NativeDevice &dev)
    {
      NoiseRun &m = g_noise;
      static const char *const kNames[NoiseRun::kSources] = {"lamps", "glowing surfaces", "sun / moon", "bounced light", "all traced light (the four above together)",
                                                             "reflections", "Ray Reconstruction's input (the whole picture)",
                                                             "ReSTIR's reuse (the samples a pixel's pick stands on; not light)",
                                                             "moving models' share of the points (characters, bodies, moving objects; not light)",
                                                             "reflections, as light", "what Rare's glass reflects, as light"};
      const size_t px = size_t(m.aw) * m.ah;
      double mean[NoiseRun::kSources] = {}, var_step[NoiseRun::kSources] = {}, var_all[NoiseRun::kSources] = {};
      for (uint32_t i = 0; i < NoiseRun::kSources; ++i)
      {
        const uint32_t count = i == 6 ? m.rr_n : (i == 7 && !m.hist) || (i == 8 && !m.models) || (i == 10 && !m.glass) ? 0u : m.n;
        if (count < 2 || !m.mapped)
        {
          continue;
        }
        const float *d = m.mapped + px * 4 * i;
        const double c = double(count);
        for (size_t p = 0; p < px; ++p)
        {
          const double x = d[p * 4], y = d[p * 4 + 1], w = d[p * 4 + 3];
          mean[i] += x / c;
          var_step[i] += w / (2.0 * (c - 1.0));               // (two frames' difference has twice one frame's variance)
          var_all[i] += std::max(y - x * x / c, 0.0) / (c - 1.0);
        }
        mean[i] /= double(px);
        var_step[i] /= double(px);
        var_all[i] /= double(px);
      }
      // the shares: the four sources of the traced light and the reflections (what Ray Reconstruction's input is made of)
      static const uint32_t kParts[5] = {0, 1, 2, 3, 5};
      double sum = 0.0;
      uint32_t most = 0;
      for (uint32_t i : kParts)
      {
        sum += var_step[i];
        most = var_step[i] > var_step[most] ? i : most;
      }
      if (REXCVAR_GET(pdz_pt_noise_part_Tue08Dec) != 0)
      {
        REXLOG_INFO("pdz_pt_noise: pdz_pt_noise_part_Tue08Dec {}: the bounced light (1-4) or the glowing surfaces (6-10) below is that part alone",
                    REXCVAR_GET(pdz_pt_noise_part_Tue08Dec));
      }
      REXLOG_INFO("pdz_pt_noise: {} frames, {}x{} points (every 4th pixel each way), camera at {:.0f} {:.0f} {:.0f}; RTXDI {}, first ReSTIR DI try {}, "
                  "ReSTIR DI done properly {} (parts {}); the light's sources {}; Ray Reconstruction's input {} frames",
                  m.n, m.aw, m.ah, g.view.pos[0], g.view.pos[1], g.view.pos[2], pt::RtxdiOn() ? "on" : "off", pt::RestirDiOn() ? "on" : "off",
                  pt::RestirDi2On() ? "on" : "off", pt::RestirDi2Parts(),
                  m.weighed == 2 ? "times the surface's colour and the exposure (the picture's units)"
                  : m.weighed == 1 ? "times the surface's colour (no exposure number this frame)" : "as traced (NOT weighed: no colour guide of this size)",
                  m.rr_n);
      for (uint32_t i = 0; i < NoiseRun::kSources; ++i)
      {
        const uint32_t count = i == 6 ? m.rr_n : (i == 7 && !m.hist) || (i == 8 && !m.models) || (i == 10 && !m.glass) ? 0u : m.n;
        if (count < 2)
        {
          REXLOG_INFO("pdz_pt_noise: {}: not measured{}", kNames[i],
                      i == 7 ? " (RTXDI off)" : i == 8 ? " (pdz_pt_noise_models_Tue08Dec off)" : i == 10 ? " (no glass pass last frame)" : "");
          continue;
        }
        const double sd = std::sqrt(var_step[i]);
        const bool part = i <= 3 || i == 5;
        REXLOG_INFO("pdz_pt_noise: {}: mean {:.6f}, noise (frame to frame) {:.6f} = {:.1f}% of its mean, spread over all the frames {:.6f}{}", kNames[i],
                    mean[i], sd, mean[i] > 1e-12 ? 100.0 * sd / mean[i] : 0.0, std::sqrt(var_all[i]),
                    part && sum > 0.0 ? fmt::format(", share of the noise {:.1f}%", 100.0 * var_step[i] / sum) : std::string());
      }
      if (sum > 0.0)
      {
        REXLOG_INFO("pdz_pt_noise: most of the noise here: {} ({:.1f}%)", kNames[most], 100.0 * var_step[most] / sum);
      }
      // (Tue 8 Dec, TRACK B: the speckle count) per source: the points a frame above 1 x / 4 x / 16 x the picture's white and above
      // 8 x their own mean, and the brightest single sample with its colour
      for (uint32_t i = 0; i < NoiseRun::kSources && m.mapped; ++i)
      {
        const uint32_t count = i == 6 ? m.rr_n : (i == 7 && !m.hist) || (i == 8 && !m.models) || (i == 10 && !m.glass) ? 0u : m.n;
        if (count < 2 || i == 5 || i == 7 || i == 8)
        {
          continue;
        }
        const float *pk = m.mapped + px * 4 * (NoiseRun::kSources + i), *cn = m.mapped + px * 4 * (2 * NoiseRun::kSources + i);
        double above[4] = {};
        size_t best = 0, ever = 0;
        for (size_t p = 0; p < px; ++p)
        {
          for (int c = 0; c < 4; ++c)
          {
            above[c] += cn[p * 4 + c];
          }
          ever += cn[p * 4 + 3] > 0.5f ? 1 : 0;
          best = pk[p * 4 + 3] > pk[best * 4 + 3] ? p : best;
        }
        REXLOG_INFO("pdz_pt_speckle: {}: SPECKLES a frame (a sample above 0.05 x white as light and above 8 x its 8 neighbours' mean): {:.1f} of {} "
                    "points; points a frame above 0.25 x / 1 x / 4 x white: {:.2f} / {:.2f} / {:.2f} "
                    "({:.2f}% of the points had a speckle in the measurement); the brightest sample {:.3f} at point {} {} (colour {:.3f} {:.3f} {:.3f})",
                    kNames[i], above[3] / double(count), px, above[0] / double(count), above[1] / double(count), above[2] / double(count),
                    100.0 * double(ever) / double(px), pk[best * 4 + 3], best % m.aw, best / m.aw, pk[best * 4], pk[best * 4 + 1], pk[best * 4 + 2]);
      }
      // (Tue 8 Dec, TRACK B: pdz_pt_noise_models_Tue08Dec) each source on the moving models' points and on the rest apart (a point
      // is a model's when the mark was there in more than half the frames)
      if (m.models && m.n >= 2 && m.mapped)
      {
        const float *mk = m.mapped + px * 4 * 8;
        for (uint32_t i = 0; i < 7; ++i)
        {
          const uint32_t count = i == 6 ? m.rr_n : m.n;
          if (count < 2)
          {
            continue;
          }
          const float *d = m.mapped + px * 4 * i;
          const double c = double(count);
          double mn[2] = {}, vs[2] = {}, np[2] = {};
          for (size_t p = 0; p < px; ++p)
          {
            const int on = mk[p * 4] > 0.5 * double(m.n) ? 1 : 0;
            mn[on] += d[p * 4] / c;
            vs[on] += d[p * 4 + 3] / (2.0 * (c - 1.0));
            np[on] += 1.0;
          }
          for (int on = 0; on < 2; ++on)
          {
            mn[on] /= std::max(np[on], 1.0);
            vs[on] /= std::max(np[on], 1.0);
          }
          REXLOG_INFO("pdz_pt_noise: {}: on moving models ({:.0f} points) mean {:.6f}, noise {:.6f} = {:.1f}%; elsewhere ({:.0f} points) mean {:.6f}, "
                      "noise {:.6f} = {:.1f}%",
                      kNames[i], np[1], mn[1], std::sqrt(vs[1]), mn[1] > 1e-12 ? 100.0 * std::sqrt(vs[1]) / mn[1] : 0.0, np[0], mn[0], std::sqrt(vs[0]),
                      mn[0] > 1e-12 ? 100.0 * std::sqrt(vs[0]) / mn[0] : 0.0);
        }
      }
      // (Tue 8 Dec, TRACK B: pdz_pt_noise_dump_Tue08Dec) the per-point sums to a file (once a measurement: not a hot path)
      const std::string dump = REXCVAR_GET(pdz_pt_noise_dump_Tue08Dec);
      if (!dump.empty() && m.mapped)
      {
        static uint32_t s_count = 0;
        const std::string path = fmt::format("{}{:03}.f32", dump, ++s_count);
        if (FILE *f = std::fopen(path.c_str(), "wb"))
        {
          const float head[8] = {float(m.aw), float(m.ah), float(NoiseRun::kSources), float(m.n), float(m.rr_n), (m.hist ? 1.0f : 0.0f) + (m.glass ? 2.0f : 0.0f),
                                 m.models ? 1.0f : 0.0f, float(NoiseRun::kBlocks)};
          std::fwrite(head, sizeof(float), 8, f);
          std::fwrite(m.mapped, sizeof(float), px * 4 * NoiseRun::kSources * NoiseRun::kBlocks, f);
          std::fclose(f);
          REXLOG_INFO("pdz_pt_noise: the per-point sums written to {}", path);
        }
        else
        {
          REXLOG_INFO("pdz_pt_noise: the per-point sums NOT written: {} could not be made", path);
        }
      }
      NoiseFree(dev);
    }

    // this frame is one of the measurement's (the caller then traces the sources and calls NoiseAdd / NoiseEnd)
    bool NoiseBegin(NativeDevice &dev, bool still, uint32_t W, uint32_t H)
    {
      NoiseRun &m = g_noise;
      m.rr_pending = false;
      if (m.state == 4)
      {
        if (dev.frame_index() >= m.frame + 6)
        {
          NoiseReport(dev);
        }
        return false;
      }
      if (m.state == 3)
      {
        NoiseCopy(dev);
        return false;
      }
      const int32_t want = pt::NoiseMeasure();
      if (want != m.last)
      {
        m.last = want;
        if (want <= 0)
        {
          if (m.state)
          {
            REXLOG_INFO("pdz_pt_noise: switched off: the measurement is dropped");
            NoiseFree(dev);
          }
          return false;
        }
        m.want = uint32_t(want);
        m.still = 0;
        m.state = 1;
        REXLOG_INFO("pdz_pt_noise: {} frames asked for: waiting for the camera to stand still 40 frames", want);
      }
      if (m.state == 0)
      {
        return false;
      }
      const uint32_t aw = (W / 4) & ~15u, ah = (H / 4) & ~1u;
      if (m.state == 2 && (!still || aw != m.aw || ah != m.ah))
      {
        REXLOG_INFO("pdz_pt_noise: the camera moved after {} frames: started again", m.n);
        m.state = 1;
        m.still = 0;
        return false;
      }
      if (m.state == 1)
      {
        m.still = still ? m.still + 1 : 0;
        if (m.still < 40 || !aw || !ah)
        {
          return false;
        }
        bool made = Make(dev, m.split, DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, true, "pdz_pt_noise one source");
        for (auto &pair : m.acc)
        {
          for (Tex &t : pair)
          {
            made = made && Make(dev, t, DXGI_FORMAT_R32G32B32A32_FLOAT, aw, ah, true, "pdz_pt_noise sums");
          }
        }
        if (!made)
        {
          REXLOG_INFO("pdz_pt_noise: textures not made: the measurement is dropped");
          NoiseFree(dev);
          return false;
        }
        m.aw = aw;
        m.ah = ah;
        m.n = m.rr_n = 0;
        m.weighed = 0;
        m.hist = false;
        m.models = false;
        m.glass = false;
        m.state = 2;
        REXLOG_INFO("pdz_pt_noise: measuring {} frames ({}x{} points)", m.want, aw, ah);
      }
      return m.state == 2;
    }

    void NoiseEnd()
    {
      NoiseRun &m = g_noise;
      m.rr_pending = true; // (Ray Reconstruction's input is made later in the frame: NoiseRr)
      if (++m.n >= m.want)
      {
        m.state = 3;
      }
    }

    // Ray Reconstruction's input of this frame, as it is handed over (`w`: its width)
    void NoiseRr(NativeDevice &dev, const float *k, D3D12_CPU_DESCRIPTOR_HANDLE sample, uint32_t w)
    {
      NoiseRun &m = g_noise;
      if (!m.rr_pending || g_inset || !m.aw)
      {
        return;
      }
      m.rr_pending = false;
      if (NoiseAdd(dev, 6, m.rr_n, k, sample, std::max(w / m.aw, 1u), false))
      {
        ++m.rr_n;
      }
    }

    // (Thu 3 Dec) full path tracing: Rare's whole diffuse light traced (one path a pixel), carried over frames through
    // the scene's motion, filtered, and handed to the sun / ambient draw's clone in place of Rare's (BounceFlags 0x40);
    // then the glossy reflections (traced, filtered; composited over the picture at the scene copy).
    void PtFull(NativeDevice &dev)
    {
      pt::FullSettings s = pt::Full();
      const uint64_t frame = dev.frame_index();
      // (part 5) Ray Reconstruction takes the light and the reflections as they were traced, unfiltered
      g.rr = !g_inset && s.denoise && s.view != 14 && dlss::RrWanted(dev);
      // (Mon 7 Dec, pdz_pt_reference_Mon07Dec) the reference: no Ray Reconstruction, no spatial filter, every frame's samples
      // added up (up to 1024 frames) while the camera stands still; any camera move starts it again
      const bool ref = pt::ReferenceOn() && !g_inset;
      bool ref_still = false;
      {
        static pt::ViewMatrix s_last;
        float moved = 0.0f;
        for (int i = 0; i < 9; ++i)
        {
          moved = std::max(moved, std::fabs(g.view.rot[i] - s_last.rot[i]) * 100.0f); // (a turn of 0.03 degree counts as 0.05 cm)
        }
        for (int i = 0; i < 3; ++i)
        {
          moved = std::max(moved, std::fabs(g.view.pos[i] - s_last.pos[i]));
        }
        ref_still = s_last.have && g.view.have && moved < 0.05f;
        s_last = g.view;
        g.ref_frames = ref && ref_still ? g.ref_frames + 1 : 0;
        static uint64_t s_said = 0;
        if (ref && pt::LogOn() && frame - s_said >= 120)
        {
          s_said = frame;
          REXLOG_INFO("pdz_pt_reference: {} frames added up (the camera {})", g.ref_frames + 1, ref_still ? "still" : "moved: started again");
        }
      }
      if (ref)
      {
        g.rr = false;
        s.denoise = s.refl_denoise = true;
      }
      if (g.rr)
      {
        s.denoise = s.refl_denoise = false;
      }
      const uint32_t W = g.dep.w, H = g.dep.h;
      const DXGI_FORMAT f16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
      bool made = W && H;
      {
        Tex *all[12] = {&g.pf_raw[0], &g.pf_raw[1], &g.pf_acc[0], &g.pf_acc[1], &g.pf_spa[0], &g.pf_spa[1],
                        &g.pr_raw[0], &g.pr_raw[1], &g.pr_acc[0], &g.pr_acc[1], &g.pr_spa[0], &g.pr_spa[1]};
        static const char *const names[12] = {"pdz_pt_full light 0", "pdz_pt_full light 1", "pdz_pt_full history 0", "pdz_pt_full history 1",
                                              "pdz_pt_full filter 0", "pdz_pt_full filter 1", "pdz_pt_full reflection 0",
                                              "pdz_pt_full reflection 1", "pdz_pt_full reflection history 0",
                                              "pdz_pt_full reflection history 1", "pdz_pt_full reflection filter 0",
                                              "pdz_pt_full reflection filter 1"};
        for (int i = 0; made && i < 12; ++i)
        {
          made = Make(dev, *all[i], f16, W, H, true, names[i]);
        }
      }
      made = made && Make(dev, g.pf_pts, f16, 32, 20, true, "pdz_pt_full exposure points") && Make(dev, g.pf_meter[0], DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, true, "pdz_pt_full exposure 0") && Make(dev, g.pf_meter[1], DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, true, "pdz_pt_full exposure 1") &&
             Make(dev, g.pf_exp, f16, W, H, true, "pdz_pt_full light, exposed");
      if (!made)
      {
        static bool s_logged = false;
        if (!s_logged)
        {
          s_logged = true;
          REXLOG_WARN("pdz_pt_full: textures not made ({}x{})", W, H);
        }
        return;
      }
      ++g.pt_counter;
      const uint32_t cur = uint32_t(frame & 1), prev = cur ^ 1u;
      const bool reproject = fxrt::ReprojectReady(dev);
      const bool hist = g.pf_hist_frame != ~0ull && frame - g.pf_hist_frame == 1 && g.pf_view == s.view && reproject;
      for (Tex *t : {&g.dep, &g.nrm, &g.pf_raw[prev], &g.pf_acc[prev], &g.pr_raw[prev], &g.pr_acc[prev]})
      {
        dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      const D3D12_RECT full{0, 0, LONG(W), LONG(H)};
      auto run = [&](fxrt::Pass pass, Tex &out, const float *k, D3D12_CPU_DESCRIPTOR_HANDLE a, D3D12_CPU_DESCRIPTOR_HANDLE b,
                     D3D12_CPU_DESCRIPTOR_HANDLE c) {
        dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE srvs[7] = {g.dep.srv, g.nrm.srv, a.ptr ? a : g.null_srv, g.null_srv, b.ptr ? b : g.null_srv,
                                                     c.ptr ? c : g.null_srv, SoftTex().res ? SoftTex().srv : g.null_srv};
        const bool done = fxrt::Trace(dev, pass, out.format, out.rtv, W, H, full, k, srvs, 7);
        static uint32_t s_fail = 0;
        if (!done && s_fail < 6)
        {
          ++s_fail;
          REXLOG_WARN("pdz_pt_full: pass {} not drawn", uint32_t(pass));
        }
        dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return done;
      };
      float k[64] = {};
      PtConstants(k, W, H, true);
      k[38] = s.sigma;                                  // dbg.z: the filter's brightness tolerance
      k[39] = 1.0f;                                     // dbg.w: the reflection lobe's scale
      k[44] = s.view == 1 ? 1.0f : s.view == 2 ? 2.0f : s.view == 6 ? 6.0f : s.view >= 9 ? float(s.view) : 0.0f; // rimc.x: direct only / indirect only / glow only
      k[45] = float(s.bounces);
      k[46] = s.sky_mask ? 1.0f : 0.0f; // (Fri 4 Dec) rimc.z: the sky by Rare's painted sky mask

      k[52] = s.lamp_radius;
      k[53] = s.fixture;
      k[54] = s.sun_size;
      k[55] = s.emissive;
      k[56] = float(s.light_samples);
      k[57] = s.sky;

      k[59] = g_inset ? std::min(s.firefly, 8.0f) : s.firefly; // (Wed 16 Dec: the small inset picture has no Ray Reconstruction: white specks without a limit)
      k[60] = s.indirect; // pad[0].x
      k[61] = s.normal_fix ? (s.normal_step && !g.nrm_fine ? 2.0f : 1.0f) : 0.0f; // pad[0].y (2: mirrors see past the stored normal's 8-bit steps too)
      // pad[0].z: the part (0..2) + 10 = a second reflection bounce + 100 = "bold" + 1000 = the painted-map scale
      // (Sat 5 Dec, part 6) + 1000 x how many times a reflected ray is sent on with the whole material
      k[62] = float(s.refl_part + (s.refl_bounces >= 2 ? 10 : 0) + (s.refl_bold ? 100 : 0) + 1000 * s.refl_depth);
      k[63] = s.fixture_shadows ? 1.0f : 0.0f; // pad[0].w
      fxrt::ShowGun(g.rr && pt::GunOn() && (s.view == 0 || s.refl_test == 24)); // (Mon 7 Dec, part 3: view 24 shows it) // (Sat 5 Dec)
      fxrt::CheckEdges(pt::EdgeCheckOn());
      // 0. (Sun 6 Dec) RTXDI's direct light (pdz_pt_rtxdi_Sun06Dec), for the trace below
      // (Mon 7 Dec, part 6) with pdz_pt_restir_di2_Mon07Dec: and the light cells' own target (made with that switch only)
      const bool rx2 = pt::RestirDi2On() && !g_inset;
      bool rx_drawn = false; // (part 6, testing: the measurement's reuse row is traced only with it)
      if (pt::RtxdiOn() && fxrt::RtxdiReady(dev) && Make(dev, g.rx_out, f16, W, H, true, "pdz_pt_full RTXDI direct light") &&
          Make(dev, g.rx_tiles, f16, fxrt::kRxTilesW, fxrt::kRxTilesH, true, "pdz_pt_full RTXDI tiles") &&
          (!rx2 || Make(dev, g.rx_cells, DXGI_FORMAT_R8_UNORM, fxrt::kRxCellsW, fxrt::kRxCellsH, true, "pdz_pt_full RTXDI light cells")))
      {
        dev.GpuMark(GpuPass::kPfRtxdi);
        for (Tex *t : {&g.rx_out, &g.rx_tiles, &g.rx_cells})
        {
          if (t->res)
          {
            dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          }
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE srvs[7] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv,
                                                     SoftTex().res ? SoftTex().srv : g.null_srv};
        const bool rx_ok = fxrt::RtxdiRun(dev, g.rx_out.rtv, g.rx_tiles.rtv, rx2 ? g.rx_cells.rtv : D3D12_CPU_DESCRIPTOR_HANDLE{}, W, H, k, srvs, 7);
        for (Tex *t : {&g.rx_out, &g.rx_tiles, &g.rx_cells})
        {
          if (t->res)
          {
            dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          }
        }
        rx_drawn = rx_ok;
        static uint32_t s_rx_fail = 0;
        if (!rx_ok && s_rx_fail++ < 4)
        {
          REXLOG_WARN("pdz_pt_full: RTXDI passes not drawn (the trace keeps its own lamp light)");
        }
      }
      const bool have_rt0 = g.rt0.res && g.rt0_frame == frame; // (day: Rare's painted sun mask is always wanted)
      if (have_rt0)
      {
        dev.Transition(g.rt0.res, g.rt0.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      // cg.w: Rare's G-buffer RT0 in t_c: 2 = its painted sun mask (y); its shadow map (x) is never used
      k[43] = have_rt0 ? 2.0f : 0.0f;
      // 0b. (Mon 7 Dec, TRACK B, step 3: pdz_pt_sharc_Mon07Dec) NVIDIA's SHaRC radiance cache, filled for this frame: its
      // update (one path for every 5 x 5 pixels of the trace) and its resolve; the trace and the reflections below end in it
      if (pt::SharcOn() && !g_inset && fxrt::SharcReady(dev))
      {
        const uint32_t uw = (W + 4) / 5, uh = (H + 4) / 5;
        if (Make(dev, g.sh_up, DXGI_FORMAT_R8_UNORM, uw, uh, true, "pdz_pt_full SHaRC update") &&
            Make(dev, g.sh_rs, DXGI_FORMAT_R8_UNORM, fxrt::kShResolveW, fxrt::kShResolveH, true, "pdz_pt_full SHaRC resolve"))
        {
          dev.GpuMark(GpuPass::kPfSharc);
          for (Tex *t : {&g.sh_up, &g.sh_rs})
          {
            dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          }
          const D3D12_CPU_DESCRIPTOR_HANDLE srvs[7] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, have_rt0 ? g.rt0.srv : g.null_srv,
                                                       SoftTex().res ? SoftTex().srv : g.null_srv};
          fxrt::SharcRun(dev, g.sh_up.rtv, uw, uh, g.sh_rs.rtv, k, srvs, 7);
          for (Tex *t : {&g.sh_up, &g.sh_rs})
          {
            dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          }
        }
      }
      // 0c. (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) RTX Remix's NEE cache: its cells take in last frame's finds
      if (pt::NeeCacheOn() && !g_inset &&
          Make(dev, g.nee_rt, DXGI_FORMAT_R8_UNORM, fxrt::kNeeW, fxrt::kNeeH, true, "pdz_pt_full NEE cache update"))
      {
        dev.GpuMark(GpuPass::kPfNee);
        dev.Transition(g.nee_rt.res, g.nee_rt.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE srvs[7] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv,
                                                     SoftTex().res ? SoftTex().srv : g.null_srv};
        fxrt::NeeRun(dev, g.nee_rt.rtv, k, srvs, 7);
        dev.Transition(g.nee_rt.res, g.nee_rt.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      // 1. the trace
      dev.GpuMark(GpuPass::kPfTrace);
      // (Wed 23 Dec, FIXES item 1: pdz_pt_near_once_Wed23Dec) the near answer first: PfNearWorld for each scene pixel, once, into
      // near_once (the picture pass's program, rimc.x -7). Every main-view pass of this size drawn from here on reads it at t27
      // in the place of its own ray from the eye (fxrt::Trace binds it and says so in nrw.x)
      if (!g_inset)
      {
        fxrt::SetNearOnce(dev, {}, 0, 0);
        if (REXCVAR_GET(pdz_pt_near_once_Wed23Dec) && pt::NearTraceOn() && Make(dev, g.near_once, f16, W, H, true, "pdz_pt near answer, once a frame"))
        {
          dev.Transition(g.near_once.res, g.near_once.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          float kn[64];
          std::memcpy(kn, k, sizeof(kn));
          kn[44] = -7.0f;
          kn[45] = 0.0f;
          const D3D12_CPU_DESCRIPTOR_HANDLE ns[6] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv};
          const bool near_ok = fxrt::Trace(dev, fxrt::Pass::kPfRrOut, g.near_once.format, g.near_once.rtv, W, H, full, kn, ns, 6);
          dev.Transition(g.near_once.res, g.near_once.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          static uint32_t s_near_n = 0, s_near_said = 0;
          if (++s_near_n == 300 && s_near_said < 3)
          {
            ++s_near_said;
            REXLOG_INFO("pdz_pt_near_once: the near answer is worked out once a frame at {}x{}: {}; passes that could read it in the last {} frames: {}", W, H,
                        near_ok ? "yes" : "NO (the pass was not drawn: every pass sends its own ray, as before)", s_near_n, fxrt::NearOnceReads());
            s_near_n = 0;
          }
          if (near_ok)
          {
            fxrt::SetNearOnce(dev, g.near_once.srv, W, H);
          }
        }
      }
      // (Mon 7 Dec, part 6, testing: pdz_pt_noise_measure_Mon07Dec) the same trace four more times, one source of the light
      // each (the same random numbers as the real one below, which is drawn after them and so leaves what it keeps for the
      // next frame as it would have been)
      const bool noise = !g_inset && NoiseBegin(dev, ref_still, W, H);
      if (noise)
      {
        for (uint32_t source = 1; source <= 4; ++source)
        {
          // (Tue 8 Dec, TRACK B: pdz_pt_noise_part_Tue08Dec) one part of the bounce (1-5) or of the glow (6-10) alone
          const uint32_t part = uint32_t(std::clamp(REXCVAR_GET(pdz_pt_noise_part_Tue08Dec), 0, 10));
          fxrt::SetNoiseSource(source + ((source == 4 && part >= 1 && part <= 5) || (source == 2 && part >= 6) ? part * 16 : 0));
          const bool one = run(fxrt::Pass::kPfTrace, g_noise.split, k, {}, {}, have_rt0 ? g.rt0.srv : D3D12_CPU_DESCRIPTOR_HANDLE{});
          fxrt::SetNoiseSource(0);
          if (one)
          {
            NoiseAdd(dev, source - 1, g_noise.n, k, g_noise.split.srv, 4, true);
          }
        }
        if (rx_drawn) // (RTXDI's answer is in this frame's trace)
        {
          fxrt::SetNoiseSource(5);
          const bool one = run(fxrt::Pass::kPfTrace, g_noise.split, k, {}, {}, have_rt0 ? g.rt0.srv : D3D12_CPU_DESCRIPTOR_HANDLE{});
          fxrt::SetNoiseSource(0);
          g_noise.hist = one && NoiseAdd(dev, 7, g_noise.n, k, g_noise.split.srv, 4, false) && (g_noise.hist || g_noise.n == 0);
        }
      }
      std::memcpy(g.snow_k, k, sizeof(g.snow_k)); // (Mon 21 Dec, snow job part 3)
      g.snow_k_frame = dev.frame_index();
      const bool traced = run(fxrt::Pass::kPfTrace, g.pf_raw[cur], k, {}, {}, have_rt0 ? g.rt0.srv : D3D12_CPU_DESCRIPTOR_HANDLE{});
      if (noise && traced)
      {
        NoiseAdd(dev, 4, g_noise.n, k, g.pf_raw[cur].srv, 4, true);
        NoiseAdd(dev, 5, g_noise.n, k, g.pr_raw[prev].srv, 4, false); // (the reflections traced last frame: this frame's come later)
        // (Tue 8 Dec, TRACK B: the speckle count) the same reflections decoded to light, and what Rare's glass reflected last frame
        NoiseAdd(dev, 9, g_noise.n, k, g.pr_raw[prev].srv, 4, false, false, true);
        if (g.pr_glass.res && g.pr_glass.w == W && g.pr_glass.h == H && g.pr_glass_frame != ~0ull && frame - g.pr_glass_frame == 1)
        {
          dev.Transition(g.pr_glass.res, g.pr_glass.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          g_noise.glass = NoiseAdd(dev, 10, g_noise.n, k, g.pr_glass.srv, 4, false, false, true) && (g_noise.glass || g_noise.n == 0);
        }
        // (Tue 8 Dec, TRACK B: pdz_pt_noise_models_Tue08Dec) which points are a moving model's: the mark in the diffuse colour
        // guide's alpha (the last frame's guides: the camera stands still)
        if (pt::NoiseModelsOn() && g.rr_guide[3].res && g.rr_guide[3].w == g.dep.w && g.rr_guide[3].h == g.dep.h)
        {
          dev.Transition(g.rr_guide[3].res, g.rr_guide[3].state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          g_noise.models = NoiseAdd(dev, 8, g_noise.n, k, g.rr_guide[3].srv, 4, false, true) && (g_noise.models || g_noise.n == 0);
        }
        NoiseEnd();
      }
      k[43] = 0.0f; // (the later passes' t_c is something else)
      if (!traced)
      {
        return;
      }
      // 2. over frames, 3. the spatial filter (the last step marks the surfaces: a = 1)
      dev.GpuMark(GpuPass::kPfDenoise);
      // (day) tpass: the temporal pass (0 = none); zcur / zprev: the targets whose alpha is the view z of this frame
      // and of the last (the diffuse trace's; the reflection trace keeps its ray's length there instead)
      // (Sun 6 Dec, CLUB detail: pdz_pt_rr_prefilter_Sun06Dec) with Ray Reconstruction, the diffuse light may be carried over
      // frames (1) and filtered (2) before it is handed on; reflections stay as traced
      bool den_t = s.denoise, den_s = s.denoise;
      auto filter = [&](Tex &raw_cur, Tex acc[2], Tex spa[2], float *kk, bool with_history, int32_t most, int32_t steps,
                        fxrt::Pass tpass, bool temporal, Tex &zcur, Tex &zprev) -> Tex * {
        D3D12_CPU_DESCRIPTOR_HANDLE in = raw_cur.srv;
        if (den_t && temporal)
        {
          kk[28] = with_history ? 1.0f : 0.0f;
          kk[29] = float(most);
          if (!run(tpass, acc[cur], kk, raw_cur.srv, acc[prev].srv, zprev.srv))
          {
            return nullptr;
          }
          in = acc[cur].srv;
        }
        const int32_t n = den_s ? std::max(steps, 1) : 1;
        Tex *out = nullptr;
        for (int32_t i = 0; i < n; ++i)
        {
          kk[28] = i + 1 == n ? 1.0f : 0.0f;
          kk[29] = den_s && steps > 0 ? float(1 << i) : 0.0f;
          out = &spa[i & 1];
          if (!run(fxrt::Pass::kPfAtrous, *out, kk, in, zcur.srv, {}))
          {
            return nullptr;
          }
          if (n == 1 && kk[29] == 0.0f && (pt::CostTest() & 64u) != 0)
          {
            run(fxrt::Pass::kPfAtrous, spa[(i & 1) ^ 1], kk, in, zcur.srv, {}); // (testing) the same copy once more: what it costs
          }
          in = out->srv;
        }
        return out;
      };
      // (day) a flash light is there for a frame or two: while one is lit and for two frames after, the denoisers
      // remember two frames only, so the flash neither arrives late nor lingers
      const int32_t flash_history = ref ? 1024 : pt::FlashAge() <= 2 ? 2 : 256;
      const int32_t pre = g.rr && !pt::Recommended("pdz_pt_rr_prefilter_Sun06Dec") ? REXCVAR_GET(pdz_pt_rr_prefilter_Sun06Dec) : 0; // (pdz_pt_recommended: the owner's 0, APPROVED)
      den_t = s.denoise || pre >= 1;
      den_s = (s.denoise || pre >= 2) && !ref;
      // (second reader) the history only when the light was carried over last frame too: switched on in the game, the
      // carried light of long ago would come back for a moment
      const bool acc_hist = hist && g.pf_acc_frame != ~0ull && frame - g.pf_acc_frame == 1 && (!ref || ref_still);
      Tex *light = filter(g.pf_raw[cur], g.pf_acc, g.pf_spa, k, acc_hist, ref ? 1024 : std::min(s.history, flash_history), ref ? 0 : s.atrous,
                          fxrt::Pass::kPfTemporal, true, g.pf_raw[cur], g.pf_raw[prev]);
      g.pf_acc_frame = light && den_t ? frame : ~0ull;
      den_t = s.denoise;
      den_s = s.denoise && !ref;
      if (!light)
      {
        return;
      }
      g.pf_hist_frame = frame;
      TurnLog(dev);
      if (!g_inset)
      {
        RunLightProbe(dev); // (Sun 6 Dec, E, testing)
        RunCensus(dev);     // (Mon 7 Dec, testing)
        RunGlowObjects(dev, s.emissive, s.fixture); // (Mon 7 Dec, TRACK B, steps 4 and 5)
        RunPick(dev);       // (Mon 7 Dec, part 3, testing tool)
      }
      PfProof(dev, s, k, g.pf_raw[cur], *light);
      g.pf_lit = light;
      // (Fri 4 Dec) the exposure: the traced light held at the level Rare lit this view at (one factor for the whole
      // picture, eased over frames). Not in the testing views that show one part of the light alone.
      D3D12_CPU_DESCRIPTOR_HANDLE meter{};
      dev.GpuMark(GpuPass::kPfExpose); // (Sat 12 Dec, performance: measuring only)
      if (s.exposure && (s.view == 0 || s.view == 3 || s.view == 4 || s.view == 7 || s.view == 14))
      {
        // (part 5) One number for the level, not for the view: the mean over everything seen since the level began,
        // starting at 1 (the game's own light values), so turning round does not change the light. Standing still adds
        // nothing to it.
        if (g.pf_meter_gen != pt::StaticGeneration())
        {
          g.pf_meter_gen = pt::StaticGeneration();
          g.pf_meter_n = 0;
        }
        {
          // (Tue 15 Dec, item 8: pdz_pt_exposure_rare_lamps_Tue15Dec) the other way of metering: the level's mean begins again
          // (without Rare's eye the mean of a level seen for a while would take minutes to show the change)
          static bool s_lamps = false;
          if (const bool lamps = pt::ExposureRareLampsOn(); lamps != s_lamps)
          {
            s_lamps = lamps;
            g.pf_meter_n = 0;
          }
        }
        float moved = 0.0f;
        for (int i = 0; i < 9; ++i)
        {
          moved += std::fabs(g.view.rot[i] - g.pf_meter_view[i]);
        }
        for (int i = 0; i < 3; ++i)
        {
          moved += 0.01f * std::fabs(g.view.pos[i] - g.pf_meter_view[9 + i]);
        }
        const bool count = moved > 0.02f;
        if (count)
        {
          std::memcpy(g.pf_meter_view, g.view.rot, 36);
          std::memcpy(g.pf_meter_view + 9, g.view.pos, 12);
          g.pf_meter_n = std::min<uint32_t>(g.pf_meter_n + 1, 20000u);
        }
        const bool last_ok = g.pf_meter_frame != ~0ull && g.pf_meter_n > 1;
        const uint32_t mprev = g.pf_meter_at, mcur = mprev ^ 1u;
        Tex &m = g.pf_meter[mcur];
        float km[64];
        std::memcpy(km, k, sizeof(km));
        km[28] = last_ok ? 1.0f : 0.0f;
        km[29] = s.exposure_rate > 0.0f ? (count ? 1.0f / float(g.pf_meter_n + 1200u) : 0.0f) : 0.0f;
        if (pt::ExposureRareEyeOn()) // (Thu 10 Dec, the owner 12:57) Rare's own eye: its exposure loop's share for this frame's time
        {
          static auto s_eye_last = std::chrono::steady_clock::now();
          const auto now = std::chrono::steady_clock::now();
          const float dt = std::clamp(std::chrono::duration<float>(now - s_eye_last).count(), 0.0f, 0.25f);
          s_eye_last = now;
          km[29] = -(1.0f - std::pow(0.95f, 30.0f * dt * pt::ExposureRareEyeRate())); // (every frame, moving or not, as Rare's loop)
        }
        km[62] = s.exposure_seen ? 1.0f : 0.0f; // pad[0].z
        km[43] = have_rt0 ? 1.0f : 0.0f; // cg.w: Rare's G-buffer RT0 in t_c
        dev.Transition(g.pf_meter[mprev].res, g.pf_meter[mprev].state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dev.Transition(m.res, m.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        dev.Transition(g.pf_pts.res, g.pf_pts.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, last_ok ? g.pf_meter[mprev].srv : g.null_srv, g.null_srv, light->srv,
                                               have_rt0 ? g.rt0.srv : g.null_srv};
        // the 640 points side by side (one pixel each), then their sum
        bool metered = fxrt::Trace(dev, fxrt::Pass::kPfMeter, g.pf_pts.format, g.pf_pts.rtv, 32, 20, D3D12_RECT{0, 0, 32, 20}, km, srvs, 6);
        dev.Transition(g.pf_pts.res, g.pf_pts.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        srvs[4] = g.pf_pts.srv;
        km[62] = 2.0f;
        metered = metered && fxrt::Trace(dev, fxrt::Pass::kPfMeter, m.format, m.rtv, 1, 1, D3D12_RECT{0, 0, 1, 1}, km, srvs, 6);
        dev.Transition(m.res, m.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        // (Thu 10 Dec, testing, pdz_pt_rare_la_log_Thu10Dec) Rare's La beside our exposure, every 60 frames
        if (REXCVAR_GET(pdz_pt_rare_la_log_Thu10Dec) && frame % 60 == 0)
        {
          float la[4], mx[4];
          const bool la_ok = g_la_tex && g_la_frame != ~0ull && frame - g_la_frame <= 2 &&
                             FirstTexel(dev, g_la_tex->resource, g_la_tex->state, la, g_la_uv[0], g_la_uv[1]);
          const bool mx_ok = metered && FirstTexel(dev, m.res, m.state, mx);
          const float k_rare = la_ok && la[0] > 0.0f ? std::clamp(la[0], 0.2f, 2.0f) / la[0] : -1.0f;
          REXLOG_INFO("pdz_pt_full: Rare's La {:.4f} (texture {}x{} format {}, at uv {:.4f} {:.4f}, noted {} frames ago) -> Rare's exposure {:.3f}; ours: "
                      "x {:.4f}, this frame's ratio {:.4f} | eye ({:.0f} {:.0f} {:.0f}) | meter: {:.1f} of 640 points counted, lamps only {}",
                      la_ok ? la[0] : -1.0f, g_la_tex ? g_la_tex->width : 0u, g_la_tex ? g_la_tex->height : 0u,
                      g_la_tex ? int(g_la_tex->resource_format) : 0, g_la_uv[0], g_la_uv[1], g_la_frame != ~0ull ? frame - g_la_frame : 0ull, k_rare,
                      mx_ok ? mx[0] : -1.0f, mx_ok ? mx[1] : -1.0f, g.view.pos[0], g.view.pos[1], g.view.pos[2], mx_ok ? mx[2] : -1.0f,
                      pt::ExposureRareLampsOn() ? "ON" : "off");
        }
        // (Mon 7 Dec, track A chunk 4, pdz_pt_rare_highlight_Mon07Dec) prm.x 2: the alpha carries Rare's light / the traced light
        // (Rare's sun with its shadow map: RT0 in t_c, cg.w)
        float kx[64];
        std::memcpy(kx, k, sizeof(kx));
        const bool hl_seen = pt::HighlightShadowOn() && s.view == 0; // (Tue 15 Dec day, item 2: prm.x 3, with Rare's strength 4)
        const bool rare_hl = (pt::RareHighlightOn() || hl_seen) && s.view == 0;
        kx[28] = hl_seen ? (pt::RareHighlightOn() ? 4.0f : 3.0f) : 2.0f;
        kx[43] = have_rt0 ? 1.0f : 0.0f;
        if (metered && run(fxrt::Pass::kPfExpose, g.pf_exp, s.view == 14 ? km : rare_hl ? kx : k, light->srv, m.srv,
                           (s.view == 14 || rare_hl) && have_rt0 ? g.rt0.srv : D3D12_CPU_DESCRIPTOR_HANDLE{}))
        {
          g.pf_meter_frame = frame;
          g.pf_meter_at = mcur;
          meter = m.srv;
          light = &g.pf_exp;
        }
      }
      // (Sat 5 Dec) back to the game's screen values where no exposure did it
      if (!meter.ptr && k[36] > 1.0f && s.view < 9)
      {
        // (Tue 15 Dec night, 3.5: the highlights through walls were back whenever the exposure meter was off) Rare's highlight share
        // goes into the alpha here too: before, only the metered way above wrote it
        float kx[64];
        std::memcpy(kx, k, sizeof(kx));
        const bool hl_seen = pt::HighlightShadowOn() && s.view == 0, rare_hl = (pt::RareHighlightOn() || hl_seen) && s.view == 0;
        kx[28] = hl_seen ? (pt::RareHighlightOn() ? 4.0f : 3.0f) : 2.0f;
        kx[43] = have_rt0 ? 1.0f : 0.0f;
        if (run(fxrt::Pass::kPfExpose, g.pf_exp, rare_hl ? kx : k, light->srv, {}, rare_hl && have_rt0 ? g.rt0.srv : D3D12_CPU_DESCRIPTOR_HANDLE{}))
        {
          light = &g.pf_exp;
        }
      }
      g.pf_out = light;
      g.pf_frame = frame;
      g.pf_view = s.view;
      if (!g_inset)
      {
        std::memcpy(g.st_k, k, sizeof(g.st_k)); // (Wed 16 Dec, B7) this frame's camera for SeeThroughLight
        g.st_k_frame = frame;
        g.st_w = W;
        g.st_h = H;
        g.st_z = uint32_t(cur);
        g.st_most = std::min(s.history, flash_history);
      }
      ++g.win_pf;
      dev.GpuMark(GpuPass::kPfPrep); // (Sat 12 Dec, performance: measuring only)
      // (part 2) Rare's planar reflection view (water, mirror-like floors), traced for this frame's draws
      const bool mirror = !g_inset && pt::PlanarSlot(0x8df5155166f5b474ull) >= 0 && PlanarUpdate(dev, g.view);
      if (pt::WaterPixelOn())
      {
        // (part 5) the water's own pixels are traced when Rare draws them (WaterBegin / WaterTrace)
        if (Make(dev, g.wt_nrm, DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, true, "pdz_pt_full water normals") &&
            Make(dev, g.wt_refl, DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, true, "pdz_pt_full water reflection"))
        {
          std::memcpy(g.wt_k, k, sizeof(g.wt_k));
          g.wt_k[43] = meter.ptr ? 1.0f : 0.0f; // cg.w: the exposure in t_a
          g.wt_k[42] = pt::WaterSourceView() == 1 ? 7.0f : pt::WaterSourceView() == 2 ? 8.0f : pt::WaterSourceView() == 3 ? 9.0f : pt::WaterSourceView() == 4 ? 10.0f : pt::WaterSourceView() == 5 ? 11.0f : pt::WaterSourceView() == 6 ? 12.0f : pt::WaterSourceView() == 7 ? 13.0f : 0.0f; // cg.z (part 5, testing: the source view)
          g.wt_k[44] = 0.0f;
          g.wt_k[40] = g.rr ? 1.0f : 4.0f; // cg.x: the light paths at what a ray meets (no filter after it without Ray Reconstruction)
          g.wt_meter = meter.ptr ? &g.pf_meter[g.pf_meter_at] : nullptr;
          g.wt_light = light;
          g.wt_w = W;
          g.wt_h = H;
          g.wt_frame = frame;
        }
      }
      // (Mon 7 Dec, pdz_pt_water_planar_too_Mon07Dec) the traced planar view is made with the water's own pixels on too: Rare's
      // water draws the pixel trace does not take (its depth surface described at 1216x640: up to 2/3 of the sea's draws)
      // showed Rare's own reflection, which holds only what is on the screen (the sea's reflections went when looking up;
      // until Fri 4 Dec 23:05 the traced planar view was always made)
      if (pt::WaterPixelOn() && (!pt::WaterPlanarTooOn() || pt::WaterNoPlanarOn()))
      {
        g_planar.frame = ~0ull; // (switched off: no planar view made with the switch on is shown any more)
      }
      // (only while such draws are being drawn: one the last two frames)
      const bool planar_wanted = g_planar_wanted != ~0ull && frame - g_planar_wanted <= 2;
      // (Tue 8 Dec, step 1, pdz_pt_planar_jump_guard_Tue08Dec) not on a frame where the camera jumped: made again the next frame
      bool planar_jump = false;
      {
        static float s_eye[3] = {}, s_fwd[3] = {};
        static uint64_t s_frame = ~0ull;
        float eye[3] = {}, d2 = 0.0f, turn = 0.0f;
        for (int a = 0; a < 3; ++a)
        {
          for (int b = 0; b < 3; ++b)
          {
            eye[a] -= g.view.rot[3 * b + a] * g.view.pos[b];
          }
          d2 += (eye[a] - s_eye[a]) * (eye[a] - s_eye[a]);
          turn += g.view.rot[6 + a] * s_fwd[a];
        }
        planar_jump = s_frame == ~0ull || frame - s_frame != 1 || !g.view.have || d2 > 300.0f * 300.0f || turn < 0.5f;
        std::memcpy(s_eye, eye, sizeof(eye));
        for (int a = 0; a < 3; ++a)
        {
          s_fwd[a] = g.view.rot[6 + a];
        }
        s_frame = frame;
      }
      if (planar_jump && pt::PlanarJumpGuardOn() && pt::LogOn())
      {
        static uint32_t s_jumps = 0;
        if (++s_jumps <= 40)
        {
          REXLOG_INFO("pdz_pt_full: planar view not made this frame: the camera jumped (frame {}, {} so far)", frame, s_jumps);
        }
      }
      if (mirror && !(planar_jump && pt::PlanarJumpGuardOn()) && !pt::WaterNoPlanarOn() &&
          (!pt::WaterPixelOn() || (pt::WaterPlanarTooOn() && planar_wanted)))
      {
        const uint32_t ms = pt::PlanarSize();
        if (Make(dev, g_planar.tex, DXGI_FORMAT_R16G16B16A16_FLOAT, ms, ms, true, "pdz_pt_full planar reflection view"))
        {
          dev.Transition(g_planar.tex.res, g_planar.tex.state, D3D12_RESOURCE_STATE_RENDER_TARGET);

          const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, meter.ptr ? meter : g.null_srv, g.null_srv, g.null_srv, light->srv};
          const D3D12_RECT mrc{0, 0, LONG(ms), LONG(ms)};
          float km[64];
          std::memcpy(km, k, sizeof(km));
          km[0] = km[1] = float(ms); // size: this pass's target
          km[2] = km[3] = 1.0f / float(ms);
          km[43] = meter.ptr ? 1.0f : 0.0f; // cg.w: the exposure in t_a
          km[42] = pt::WaterSourceView() == 1 ? 7.0f : pt::WaterSourceView() == 2 ? 8.0f : pt::WaterSourceView() == 3 ? 9.0f : pt::WaterSourceView() == 4 ? 10.0f : pt::WaterSourceView() == 5 ? 11.0f : pt::WaterSourceView() == 6 ? 12.0f : float(pt::PlanarDebug()); // cg.z (testing)
          dev.GpuMark(GpuPass::kPfMirror);
          const bool traced = fxrt::Trace(dev, fxrt::Pass::kPfMirror, g_planar.tex.format, g_planar.tex.rtv, ms, ms, mrc, km, srvs, 6);
          dev.Transition(g_planar.tex.res, g_planar.tex.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          if (traced && PlanarLevels(dev, ms, km))
          {
            g_planar.frame = frame;
          }
        }
      }
      else if (!pt::WaterPixelOn() && !(planar_jump && pt::PlanarJumpGuardOn()))
      {
        fxrt::ClearMirror();
      }
      // 4. the reflections: traced (the hit lit by the light just made where it is in the picture), filtered by roughness
      if (s.reflections)
      {
        dev.GpuMark(GpuPass::kPfReflect);
        float kr[64];
        std::memcpy(kr, k, sizeof(kr));
        kr[28] = s.refl_from;
        kr[29] = s.refl_mirror;
        kr[40] = s.refl_strength; // cg.x
        kr[43] = (meter.ptr ? 1.0f : 0.0f) + (have_rt0 ? 2.0f : 0.0f); // cg.w: 1 the exposure in t_a + 2 Rare's G-buffer RT0 in t_b
        kr[58] = REXCVAR_GET(pdz_pt_full_one_surface_Fri04Dec) ? 1.0f : 0.0f; // sgi2.z
        // (Sat 5 Dec, batch 2) the one named exception to Rare's materials: the wall panels of the Subway mission's vault room
        // stay full mirrors while the eye is in that room (sgi2.z + 2). The room by its place in the level; the panels by their
        // material program (the record's mark). Nothing else, nowhere else.
        {
          static uint64_t s_checked = ~0ull;
          static bool s_subway = false, s_told = false;
          if (s_checked == ~0ull || dev.frame_index() - s_checked >= 256)
          {
            s_checked = dev.frame_index();
            auto *memory = REX_KERNEL_MEMORY();
            s_subway = memory && pdz::pace::SpLevelName(memory->virtual_membase()) == "subway";
          }
          bool in_room = false;
          if (s_subway && pt::VaultMirrorOn() && g.view.have)
          {
            const float *R = g.view.rot, *p = g.view.pos;
            float eye[3];
            for (int c = 0; c < 3; ++c)
            {
              eye[c] = -(R[c] * p[0] + R[3 + c] * p[1] + R[6 + c] * p[2]);
            }
            in_room = eye[0] > 2700.0f && eye[0] < 3700.0f && eye[1] > 100.0f && eye[1] < 450.0f && eye[2] > -13150.0f && eye[2] < -12500.0f;
          }
          if (in_room != s_told)
          {
            s_told = in_room;
            REXLOG_INFO("pdz_pt_full: the vault room's mirror panels (the named exception): {}", in_room ? "on, the player is in the room" : "off");
          }
          kr[58] += in_room ? 2.0f : 0.0f;
        }
        kr[42] = s.refl_shiny;         // cg.z: Rare's exponent from which "bold" takes a surface as genuinely shiny
        const float view_kept = kr[44];
        // (part 5) how soft each of Rare's painted reflection pictures is (the frame's texture table changes every frame)
        const bool soft_new = !g_inset && !g.pf_soft.res;
        uint32_t jobs[pt::kSoftJobs][2];
        const uint32_t job_count = g_inset ? 0u : pt::SoftJobs(jobs); // (the inset: none of its own)
        if ((job_count != 0 || soft_new) && Make(dev, g.pf_soft, DXGI_FORMAT_R16_FLOAT, pt::kSoftSlots, 2, true, "pdz_pt_full softness")) // (Sat 12 Dec: 2 rows, the second the picture read completely))
        {
          float ks[64];
          std::memcpy(ks, kr, sizeof(ks));
          ks[0] = float(pt::kSoftSlots);
          ks[1] = 2.0f;
          ks[2] = 1.0f / ks[0];
          ks[3] = 0.5f;
          dev.Transition(g.pf_soft.res, g.pf_soft.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          const D3D12_CPU_DESCRIPTOR_HANDLE ss[6] = {g.dep.srv, g.nrm.srv, g.null_srv, g.null_srv, g.null_srv, g.null_srv};
          auto soft = [&](float on, uint32_t tex, LONG from, LONG to) {
            ks[28] = on;
            ks[29] = float(tex);
            fxrt::Trace(dev, fxrt::Pass::kPfSoft, g.pf_soft.format, g.pf_soft.rtv, pt::kSoftSlots, 2, D3D12_RECT{from, 0, to, 2}, ks, ss, 6);
          };
          if (soft_new)
          {
            soft(0.0f, 0, 0, LONG(pt::kSoftSlots)); // all mirrors, until worked out
            pt::SoftTableLost();
          }
          for (uint32_t i = 0; i < job_count; ++i)
          {
            soft(1.0f, jobs[i][1], LONG(jobs[i][0]), LONG(jobs[i][0]) + 1);
          }
          dev.Transition(g.pf_soft.res, g.pf_soft.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        kr[37] = pt::BumpSign(); // dbg.y
        kr[44] = s.refl_test ? float(s.refl_test) : s.refl_bumps ? 16.0f : s.refl_kind ? 15.0f : s.view == 7 ? 7.0f : kr[44]; // (part 2, testing) rimc.x 7: the reflectance itself
        bool share = Make(dev, g.pr_share, DXGI_FORMAT_R8G8B8A8_UNORM, W, H, true, "pdz_pt_full mirror share");
        if (share)
        {
          dev.Transition(g.pr_share.res, g.pr_share.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          fxrt::SetShareTarget(g.pr_share.rtv);
        }
        const float sigma_kept = kr[38];
        kr[38] = g.rr ? 0.0f : kr[38];
        const bool reflected = share && run(fxrt::Pass::kPfReflect, g.pr_raw[cur], kr, meter, have_rt0 ? g.rt0.srv : D3D12_CPU_DESCRIPTOR_HANDLE{}, light->srv);
        kr[38] = sigma_kept;
        if (reflected)
        {
          kr[43] = 0.0f;
          kr[40] = 1.0f; // cg.x: the reflection's filter (by roughness)
          kr[44] = view_kept;
          kr[41] = s.refl_from;
          kr[42] = s.refl_mirror;
          const bool rhist = hist && g.pr_hist_frame != ~0ull && frame - g.pr_hist_frame == 1;
          dev.GpuMark(GpuPass::kPfReflFilter);
          if (Tex *r = filter(g.pr_raw[cur], g.pr_acc, g.pr_spa, kr, rhist && s.refl_denoise && (!ref || ref_still),
                              ref ? 1024 : std::min(std::min(s.history, 16), flash_history), ref ? 0 : std::min(s.atrous, 3), fxrt::Pass::kPrTemporal,
                              s.refl_denoise, g.pf_raw[cur], g.pf_raw[prev]))
          {
            g.pr_hist_frame = frame;
            g.pr_out = r;
            g.pr_frame = frame;
            // (part 4) what Rare's glass reflects
            if (pt::GlassUv(0x0FFA0B013A3D1781ull) >= 0 && Make(dev, g.pr_glass, f16, W, H, true, "pdz_pt_full glass"))
            {
              float kg[64];
              std::memcpy(kg, kr, sizeof(kg));
              kg[42] = 0.0f;
              kg[43] = meter.ptr ? 1.0f : 0.0f;
              kg[44] = s.view == 7 ? 7.0f : 0.0f;
              // (Tue 8 Dec, TRACK B: pdz_pt_reference_refl_Tue08Dec + 8) the reference adds the glass pass's samples up too: the
              // last frames' mean in t_b, this frame's sample the (frames + 1)-th
              const bool gacc = ref && ref_still && (pt::ReferenceRefl() & 8u) != 0 && g.pr_glass_frame != ~0ull && frame - g.pr_glass_frame == 1 &&
                                Make(dev, g.pr_glass_last, f16, W, H, true, "pdz_pt_full glass, the reference's mean");
              if (gacc)
              {
                std::swap(g.pr_glass, g.pr_glass_last);
                dev.Transition(g.pr_glass_last.res, g.pr_glass_last.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
              }
              kg[40] = gacc ? float(std::min<uint64_t>(g.ref_frames + 1, 1024)) : 0.0f; // cg.x
              dev.GpuMark(GpuPass::kPfGlass);
              if (run(fxrt::Pass::kPfGlass, g.pr_glass, kg, meter, gacc ? g.pr_glass_last.srv : D3D12_CPU_DESCRIPTOR_HANDLE{}, light->srv))
              {
                g.pr_glass_frame = frame;
                pt::GlassTraced(frame);
              }
            }
          }
        }
      }
    }
  } // namespace

  bool GunTraced(uint64_t frame) { return g.pf_frame == frame && g.rr && fxrt::GunScale() > 0.0f; }
  bool PathTraced(uint64_t frame) { return g.pf_frame != ~0ull && frame - g.pf_frame <= 1; }
  // (part 5) Rare's water, pixel by pixel. Before each of its draws: the normals' target, cleared
  bool WaterReady(uint64_t frame, float w, float h)
  {
    // (the scene is the top-left part of the depth copy's layout, the targets' size)
    return g.wt_frame == frame && g.wt_refl.res && g.nrm.res && std::fabs(w - float(g.nrm.w)) < 2.0f && std::fabs(h - float(g.nrm.h)) < 2.0f;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE WaterView() { return g.wt_refl.srv; }
  // (Thu 10 Dec night, TRACK B, testing) why a water draw was not ready: the targets' frame and size
  void WaterReadyWhy(uint64_t &wt_frame, uint32_t &nw, uint32_t &nh, uint32_t &ww, uint32_t &wh)
  {
    wt_frame = g.wt_frame;
    nw = g.nrm.w;
    nh = g.nrm.h;
    ww = g.wt_w;
    wh = g.wt_h;
  }
  // (Sat 5 Dec) the reflection's picture starts each frame empty, and can be read even if nothing gets traced into it
  void WaterReset(NativeDevice &dev)
  {
    if (g.wt_reset != dev.frame_index())
    {
      g.wt_reset = dev.frame_index();
      const float none[4] = {};
      dev.Transition(g.wt_refl.res, g.wt_refl.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      dev.list()->ClearRenderTargetView(g.wt_refl.rtv, none, 0, nullptr);
    }
    dev.Transition(g.wt_refl.res, g.wt_refl.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  }
  D3D12_CPU_DESCRIPTOR_HANDLE WaterBegin(NativeDevice &dev)
  {
    g.wt_mask = false;
    dev.Transition(g.wt_nrm.res, g.wt_nrm.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const float zero[4] = {};
    dev.list()->ClearRenderTargetView(g.wt_nrm.rtv, zero, 0, nullptr);
    return g.wt_nrm.rtv;
  }
  // (Mon 7 Dec, TRACK B, pdz_pt_water_mask_Mon07Dec) After WaterBegin: the depth target this draw's normals are drawn with in
  // place of the game's own (depth test off, depth written): cleared to 0, so afterwards a depth other than 0 marks the draw's
  // pixels and the trace pass is run for those alone (before: for the whole picture, once per water draw). No handle: as before.
  D3D12_CPU_DESCRIPTOR_HANDLE WaterMaskBegin(NativeDevice &dev, DXGI_FORMAT format, bool depth_tested)
  {
    if (!g.wt_nrm.res || format == DXGI_FORMAT_UNKNOWN)
    {
      return {};
    }
    if (!g.wt_ds || g.wt_ds_w != g.wt_nrm.w || g.wt_ds_h != g.wt_nrm.h || g.wt_ds_format != format)
    {
      if (g.wt_ds)
      {
        dev.ReleaseLater(g.wt_ds);
        g.wt_ds = nullptr;
      }
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = g.wt_nrm.w;
      desc.Height = g.wt_nrm.h;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.Format = format;
      desc.SampleDesc.Count = 1;
      desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
      D3D12_CLEAR_VALUE cv{};
      cv.Format = format;
      cv.DepthStencil.Depth = 0.0f;
      g.wt_ds = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, "pdz_pt_full water mask");
      g.wt_ds_w = g.wt_nrm.w;
      g.wt_ds_h = g.wt_nrm.h;
      g.wt_ds_format = format;
      if (g.wt_ds)
      {
        if (!g.wt_dsv.ptr)
        {
          g.wt_dsv = dev.AllocDsv();
        }
        if (g.wt_dsv.ptr)
        {
          D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
          dd.Format = format;
          dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
          dev.device()->CreateDepthStencilView(g.wt_ds, &dd, g.wt_dsv);
        }
      }
      REXLOG_INFO("pdz_pt_full: water mask {}x{} format {}: {}", g.wt_ds_w, g.wt_ds_h, uint32_t(format), g.wt_ds && g.wt_dsv.ptr ? "made" : "FAILED");
    }
    if (!g.wt_ds || !g.wt_dsv.ptr)
    {
      return {};
    }
    dev.list()->ClearDepthStencilView(g.wt_dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0.0f, 0, 0, nullptr);
    g.wt_mask = true;
    g.wt_mask_test = depth_tested;
    return g.wt_dsv;
  }
  // ... and then what those pixels reflect (the pass sets its own root signature, pipeline and target)
  void WaterTrace(NativeDevice &dev, bool waterfall, bool through, bool fresnel, bool bare, bool whole_ripple)
  {
    // cg.y (-1: Fri 11 Dec, the view through a pool's water; -2: water's own reflectance in the fourth channel)
    g.wt_k[41] = waterfall ? 1.0f : bare ? 0.75f : through ? (fresnel ? -1.25f : -1.0f) : fresnel ? (whole_ripple ? -3.0f : -2.0f) : 0.0f; // (Wed 16 Dec: -1.25 = through, and mixed in after Rare's fog)
    for (Tex *x : {&g.wt_nrm, &g.dep, &g.nrm, g.wt_meter, g.wt_light})
    {
      if (x && x->res)
      {
        dev.Transition(x->res, x->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
    }
    dev.Transition(g.wt_refl.res, g.wt_refl.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_CPU_DESCRIPTOR_HANDLE srvs[7] = {g.dep.srv, g.nrm.srv, g.wt_meter ? g.wt_meter->srv : g.null_srv, g.null_srv, g.null_srv,
                                                 g.wt_light && g.wt_light->res ? g.wt_light->srv : g.null_srv, g.wt_nrm.srv};
    dev.GpuMark(GpuPass::kPfWater);
    if (g.wt_mask && g.wt_dsv.ptr)
    {
      fxrt::SetDepthMask(g.wt_dsv, g.wt_ds_format, g.wt_mask_test); // (TRACK B) this draw's own pixels alone
    }
    g.wt_mask = false;
    const bool ok = fxrt::Trace(dev, fxrt::Pass::kPfWater, g.wt_refl.format, g.wt_refl.rtv, g.wt_w, g.wt_h,
                                D3D12_RECT{0, 0, LONG(g.wt_w), LONG(g.wt_h)}, g.wt_k, srvs, 7);
    dev.Transition(g.wt_refl.res, g.wt_refl.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    static bool s_said = false;
    if (!s_said)
    {
      s_said = true;
      REXLOG_INFO("pdz_pt_full: water traced pixel by pixel at {}x{}: {}", g.wt_w, g.wt_h, ok ? "drawn" : "FAILED");
    }
  }
  void PlanarWanted(uint64_t frame) { g_planar_wanted = frame; }
  uint64_t PlanarAge(uint64_t frame)
  {
    return g_planar.mips.res && g_planar.frame != ~0ull && frame >= g_planar.frame ? frame - g_planar.frame : ~0ull;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE PlanarView(uint64_t frame)
  {
    // (Fri 4 Dec) the traced view, or nothing traced yet. A frame whose view could not be traced (the mirror plane
    // not found that frame) keeps the last traced one: Rare's own view never alternates with the traced one (that
    // was the water's flicker and its layers on a turn). Rare's own view shows only before the first traced view of
    // a level, or after ten seconds without one.
    return g_planar.mips.res && g_planar.frame != ~0ull && frame >= g_planar.frame && frame - g_planar.frame < 1200 ? g_planar.mips.srv
                                                                                                                 : D3D12_CPU_DESCRIPTOR_HANDLE{};
  }

  bool On()
  {
    return REXCVAR_GET(pdz_fx_ao_Tue01Dec) || REXCVAR_GET(pdz_fx_contact_shadows_Tue01Dec) || REXCVAR_GET(pdz_fx_ssr_Tue01Dec) ||
           REXCVAR_GET(pdz_fx_debug_Tue01Dec) != 0 || RtCapture();
    // (Wed 2 Dec) the path tracing is in RtCapture
  }

  bool RtAtStart() { return fxrt::AtStart(); }

  // (Wed 2 Dec) the SGI style: its own switch or the old cg90 name
  bool SgiOn() { return REXCVAR_GET(pdz_fx_sgi_Wed02Dec) || REXCVAR_GET(pdz_fx_cg90_Tue01Dec); }

  bool SpecBoostOn()
  {
    return SgiOn() && std::fabs(REXCVAR_GET(pdz_fx_cg90_spec_boost_Tue01Dec) - 1.0) +
                                                    std::fabs(REXCVAR_GET(pdz_fx_cg90_spec_tightness_Tue01Dec) - 1.0) > 0.001;
  }

  bool RtCapture()
  {
    return (REXCVAR_GET(pdz_fx_rt_reflections_Tue01Dec) || REXCVAR_GET(pdz_fx_rt_local_shadows_Tue01Dec) ||
            REXCVAR_GET(pdz_fx_rtao_Tue01Dec) || SgiOn() || pt::On()) &&
           fxrt::AtStart();
  }

  bool IsLightShader(uint64_t h)
  {
    return h == 0x858ECD686F0B70C5ull || h == 0xF81BAF1C00AEF550ull || h == 0x1E07BBDB64BC0D56ull || h == 0x93ACFA0202BC4FF0ull ||
           h == 0xB2869CA29DF1FF43ull || h == 0xEF86F1994667D548ull;
  }

  // (styles fix, Tue 1 Dec) The scene (Rare's G-buffer, 1216x640 guest) is the top-left corner of the depth surface
  // (1280x720): xy = scene size / depth-copy size, z = 1 when the pass target has the depth copy's layout.
  void SceneScale(float *out, bool depth_layout)
  {
    out[0] = g.dep.w && g.nrm.w ? std::min(1.0f, float(g.nrm.w) / float(g.dep.w)) : 1.0f;
    out[1] = g.dep.h && g.nrm.h ? std::min(1.0f, float(g.nrm.h) / float(g.dep.h)) : 1.0f;
    out[2] = depth_layout ? 1.0f : 0.0f;
    out[3] = fxrt::ViewXSign();
  }

  void BeforeLightDraw(NativeDevice &dev, const shadow::DrawRecord & /*r*/, const uint8_t *ps_constants_be)
  {
    g.vis_for_draw = false;
    const bool shadows = REXCVAR_GET(pdz_fx_rt_local_shadows_Tue01Dec) || SgiOn();
    if (!shadows || !ps_constants_be || !fxrt::Ready(dev) || !g.dep.res || g.src_frame != dev.frame_index())
    {
      return;
    }
    const uint32_t cap = uint32_t(REXCVAR_GET(pdz_fx_rt_local_shadows_lights_Tue01Dec));
    if (g.lights_frame != dev.frame_index())
    {
      // A new frame: choose this frame's shadowed lights from the last frame's (hysteresis: a chosen light keeps its
      // slot while it is no farther than 1.5 x the nearest unchosen candidate), then fade every light towards its state.
      g.lights_frame = dev.frame_index();
      g.lights_frame_count = 0;
      const auto now = std::chrono::steady_clock::now();
      const float dt = g.lights_time.time_since_epoch().count() ? std::chrono::duration<float>(now - g.lights_time).count() : 0.0f;
      g.lights_time = now;
      std::erase_if(g.lights, [](const State::LightKey &l) { return !l.seen && l.fade <= 0.0f; });
      std::vector<State::LightKey *> order;
      for (auto &l : g.lights)
      {
        if (l.seen)
        {
          order.push_back(&l);
        }
      }
      std::sort(order.begin(), order.end(), [](const State::LightKey *a, const State::LightKey *b) { return a->dist < b->dist; });
      uint32_t kept = 0;
      float nearest_free = 1e30f;
      for (auto *l : order)
      {
        if (!l->chosen)
        {
          nearest_free = std::min(nearest_free, l->dist);
        }
      }
      for (auto *l : order)
      {
        if (l->chosen && kept < cap && l->dist <= 1.5f * nearest_free)
        {
          ++kept;
        }
        else
        {
          l->chosen = false;
        }
      }
      for (auto *l : order)
      {
        if (!l->chosen && kept < cap)
        {
          l->chosen = true;
          ++kept;
        }
      }
      const float step = std::clamp(dt / 0.3f, 0.0f, 1.0f);
      for (auto &l : g.lights)
      {
        l.fade = std::clamp(l.fade + ((l.chosen && l.seen) ? step : -step), 0.0f, 1.0f);
        l.seen = false;
      }
    }
    // c[2] = the light's view-space position, c[3] = its falloff: saturate(distance * c3.x + c3.y) > 0 inside
    float pos[3], c3[2];
    for (int i = 0; i < 3; ++i)
    {
      pos[i] = LoadBeF(ps_constants_be + 32 + 4 * i);
    }
    c3[0] = LoadBeF(ps_constants_be + 48);
    c3[1] = LoadBeF(ps_constants_be + 52);
    const float range = c3[0] < 0.0f ? -c3[1] / c3[0] : 0.0f;
    if (!(range > 1.0f) || range > 1e5f)
    {
      return;
    }
    // (styles fix) this light in the choice: matched to last frame's by its distance from the camera and its range
    State::LightKey *me = nullptr;
    {
      const float dist = std::sqrt(pos[0] * pos[0] + pos[1] * pos[1] + pos[2] * pos[2]);
      float best = 1e30f;
      for (auto &l : g.lights)
      {
        const float e = std::fabs(l.dist - dist);
        if (!l.seen && std::fabs(l.range - range) < 1.0f && e < 60.0f + 0.05f * dist && e < best)
        {
          best = e;
          me = &l;
        }
      }
      if (!me)
      {
        g.lights.push_back(State::LightKey{dist, range, 0.0f, false, false});
        me = &g.lights.back();
        // a free slot: a new light gets its shadow from now (fading in), not a frame late
        uint32_t chosen = 0;
        for (const auto &l : g.lights)
        {
          chosen += l.chosen ? 1u : 0u;
        }
        me->chosen = chosen < cap;
      }
      me->dist = dist;
      me->seen = true;
    }
    if (me->fade <= 0.0f && !me->chosen)
    {
      return; // no shadow for this light: Rare's own light, unchanged
    }
    const float fade = std::max(me->fade, me->chosen ? 0.05f : 0.0f);
    const uint32_t w = g.dep.w, h = g.dep.h;
    if (!Make(dev, g.vis, DXGI_FORMAT_R8_UNORM, w, h, true, "pdz_fx light visibility"))
    {
      return;
    }
    {
      static bool s_c20 = false;
      if (!s_c20)
      {
        s_c20 = true;
        float c20[4];
        for (int i = 0; i < 4; ++i)
        {
          c20[i] = LoadBeF(ps_constants_be + 20 * 16 + 4 * i);
        }
        // Rare's light shader: uv (into the depth surface) = r.xy * c20.xz + c20.yw, view x / y = r.xy * c0.xy * z
        REXLOG_INFO("pdz_fx: a local light's c[20] (Rare's screen position -> depth uv) {:.5f} {:.5f} {:.5f} {:.5f}; depth copy "
                    "{}x{}, normals (scene) {}x{}, c0 {:.4f} {:.4f}",
                    c20[0], c20[1], c20[2], c20[3], g.dep.w, g.dep.h, g.nrm.w, g.nrm.h, g.c0[0], g.c0[1]);
      }
    }
    float scl[4];
    SceneScale(scl, true);
    const float sw = float(w) * scl[0], sh = float(h) * scl[1]; // the scene's pixels (top-left of the target)
    // The light's screen rect (its sphere's projection, clamped), the rest of the target untouched (= not read).
    D3D12_RECT sc{0, 0, LONG(sw + 0.5f), LONG(sh + 0.5f)};
    if (pos[2] < -range)
    {
      // (styles fix) the sphere's exact projection: per axis, the two tangent rays' slopes t = s / depth; the lab's
      // ndc: x = -sign * t / c0.x, y = -t / c0.y
      const float d = -pos[2];
      auto tangents = [&](float s, float &t1, float &t2) {
        const float q = s * s + d * d - range * range, den = d * d - range * range;
        const float sq = std::sqrt(std::max(q, 0.0f));
        t1 = (s * d - range * sq) / den;
        t2 = (s * d + range * sq) / den;
      };
      float tx1, tx2, ty1, ty2;
      tangents(pos[0], tx1, tx2);
      tangents(pos[1], ty1, ty2);
      const float kx = -fxrt::ViewXSign() / g.c0[0], ky = -1.0f / g.c0[1];
      const float nx1 = std::min(tx1 * kx, tx2 * kx), nx2 = std::max(tx1 * kx, tx2 * kx);
      const float ny1 = std::min(ty1 * ky, ty2 * ky), ny2 = std::max(ty1 * ky, ty2 * ky);
      auto px = [&](float ndc, float size) { return LONG(std::clamp((ndc * 0.5f + 0.5f) * size, 0.0f, size)); };
      sc.left = px(nx1, sw);
      sc.right = std::min(LONG(w), px(nx2, sw) + 1);
      sc.top = LONG(std::clamp((0.5f - ny2 * 0.5f) * sh, 0.0f, sh));
      sc.bottom = std::min(LONG(h), LONG(std::clamp((0.5f - ny1 * 0.5f) * sh, 0.0f, sh)) + 1);
      if (sc.right <= sc.left || sc.bottom <= sc.top)
      {
        return;
      }
    }
    float c[64] = {};
    c[0] = float(w);
    c[1] = float(h);
    c[2] = 1.0f / float(w);
    c[3] = 1.0f / float(h);
    std::memcpy(c + 4, g.c0, 16);
    std::memcpy(c + 32, pos, 12);
    c[35] = range;
    c[28] = fade; // prm.x: the shadow's strength (fading in / out)
    SceneScale(c + 48, true);
    dev.GpuMark(GpuPass::kFxRtTrace);
    dev.Transition(g.dep.res, g.dep.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.Transition(g.nrm.res, g.nrm.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.Transition(g.vis.res, g.vis.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_CPU_DESCRIPTOR_HANDLE srvs[2] = {g.dep.srv, g.nrm.srv};
    {
      // (styles fix) everything outside the light's rect reads "lit", never an earlier light's visibility
      const FLOAT white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
      dev.list()->ClearRenderTargetView(g.vis.rtv, white, 0, nullptr);
    }
    const bool ok = fxrt::Trace(dev, fxrt::Pass::kLight, DXGI_FORMAT_R8_UNORM, g.vis.rtv, w, h, sc, c, srvs, 2);
    dev.Transition(g.vis.res, g.vis.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.GpuMark(GpuPass::kOtherDraw);
    Surfaces::Get().ForgetBoundTargets();
    if (ok)
    {
      g.vis_for_draw = true;
      g.vis_frame = dev.frame_index();
      ++g.lights_frame_count;
      ++g.win_lights;
    }
  }

  uint8_t LightDrawFlags() { return g.vis_for_draw ? 4 : 0; }

  D3D12_CPU_DESCRIPTOR_HANDLE SlotSrv(uint8_t fx_flags)
  {
    if (fx_flags & 4u)
    {
      NativeDevice *dev = NativeDevice::Existing();
      return dev && g.vis.res && g.vis_frame == dev->frame_index() ? g.vis.srv : D3D12_CPU_DESCRIPTOR_HANDLE{};
    }
    return LightPassSrv();
  }

  bool FineMotion()
  {
    static const bool on = pt::WantedAtStart() && dlss::SwitchedOn() && REXCVAR_GET(pdz_pt_dlss_motion_Fri04Dec);
    return on;
  }

  bool FineNormals()
  {
    static const bool on = pt::WantedAtStart() && REXCVAR_GET(pdz_pt_full_fine_normals_Fri04Dec);
    return on;
  }

  void OnNormalResolve(NativeDevice &dev, const HostTexture &dst, uint32_t address, const passes::BlitDesc &copy)
  {
    InsetEnd(dev);
    if (!pt::FullOn() || !dst.resource || !Init(dev))
    {
      return;
    }
    const D3D12_RESOURCE_DESC d = dst.resource->GetDesc();
    // the one of this size; else an empty one; else the one used longer ago
    int at = -1;
    for (int i = 0; i < 2 && at < 0; ++i)
    {
      at = g.nrm16s[i].res && g.nrm16s[i].w == uint32_t(d.Width) && g.nrm16s[i].h == d.Height ? i : -1;
    }
    for (int i = 0; i < 2 && at < 0; ++i)
    {
      at = !g.nrm16s[i].res ? i : -1;
    }
    if (at < 0)
    {
      at = g.nrm16_frames[0] == ~0ull || (g.nrm16_frames[1] != ~0ull && g.nrm16_frames[0] < g.nrm16_frames[1]) ? 0 : 1;
    }
    Tex &n16 = g.nrm16s[at];
    if (!Make(dev, n16, DXGI_FORMAT_R16G16B16A16_UNORM, uint32_t(d.Width), d.Height, true, "pdz_pt_full fine normals"))
    {
      g.nrm16_frames[at] = ~0ull;
      return;
    }
    passes::BlitDesc b = copy;
    b.dst = n16.res;
    b.dst_rtv = n16.rtv;
    b.rtv_format = DXGI_FORMAT_R16G16B16A16_UNORM;
    dev.Transition(n16.res, n16.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (passes::Blit(dev, b))
    {
      g.nrm16_frames[at] = dev.frame_index();
      g.nrm16_addresses[at] = address;
      // (Wed 30 Dec, the channel correction) each size of the directions copy, with and without the red-blue swap, once: the readers
      // (and the fine store's rest beside the exponent) count on the swap
      static std::vector<uint64_t> s_seen;
      const uint64_t id = (uint64_t(d.Width) << 32) | (uint64_t(d.Height) << 8) | (copy.swap_rb ? 1u : 0u);
      if (s_seen.size() < 16 && std::find(s_seen.begin(), s_seen.end(), id) == s_seen.end())
      {
        s_seen.push_back(id);
        REXLOG_INFO("pdz_pt_normal_fine_z: the directions copy {}x{}: red and blue {} (the exponent and the fine rest are read from the copy's first channel)",
                    d.Width, d.Height, copy.swap_rb ? "SWAPPED, as the readers expect" : "NOT SWAPPED: the readers would take a direction part for the exponent");
      }
    }
  }

  void OnMotionResolve(NativeDevice &dev, HostSurface &src)
  {
    InsetEnd(dev);
    if (!pt::FullOn() || !REXCVAR_GET(pdz_pt_dlss_motion_Fri04Dec) || !Init(dev) ||
        !Make(dev, g.vel, src.resource_format, src.host_width, src.host_height, false, "pdz_dlss Rare's motion"))
    {
      return;
    }
    Surfaces::Get().Transition(src, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.vel.res, g.vel.state, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = g.vel.res;
    from.pResource = src.resource;
    to.Type = from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    g.vel_frame = dev.frame_index();
  }

  void OnDepthResolve(NativeDevice &dev, HostTexture &dst, const FetchDecoded &dst_fetch)
  {
    InsetEnd(dev);
    // The scene depth (k_24_8_FLOAT, the scene's size): the last resolve of the frame has the forward surfaces too.
    if (dst_fetch.format != 23 || dst_fetch.width < 1000 || dst_fetch.height < 500 || !Init(dev))
    {
      return;
    }
    if (CopyMirror(dev, dst, g.fin, "pdz_fx final depth"))
    {
      g.fin_frame = dev.frame_index();
    }
  }

  uint8_t LightPassFlags()
  {
    return uint8_t((REXCVAR_GET(pdz_fx_ao_Tue01Dec) || REXCVAR_GET(pdz_fx_rtao_Tue01Dec) ? 1u : 0u) |
                   (REXCVAR_GET(pdz_fx_contact_shadows_Tue01Dec) ? 2u : 0u));
  }

  // (Fri 18 Dec night, item I: pdz_cover_aim_drawn_Fri18Dec) how far away (cm, along the view) what is DRAWN under the crosshair is:
  // one pixel of Rare's depth at the middle of his scene, read three frames later (no wait). Nothing is made or copied with the switch off
  static std::atomic<float> g_mid_cm{-1.0f};
  // (Sat 19 Dec, cover round A) the same read over a small square round the middle (pdz_cover_aim_drawn_area_px_Sat19Dec): the nearest
  // surface in it that is at least 2.5 m away (Jo and her own cover's corner are nearer), so a thin object beside the centre pixel counts
  static std::atomic<float> g_mid_near_cm{-1.0f};
  static std::atomic<uint64_t> g_mid_frame{0};
  float CrosshairDrawnCm() { return g_mid_cm.load(std::memory_order_relaxed); }
  float CrosshairDrawnNearCm() { return g_mid_near_cm.load(std::memory_order_relaxed); }
  static void CrosshairDepth(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be)
  {
    constexpr uint32_t kSlot = 16384, kPitch = 256, kMaxR = 31; // a square of at most 63 x 63 pixels, 256 bytes a row
    static ID3D12Resource *s_ring = nullptr;
    static uint8_t *s_map = nullptr;
    static uint64_t s_wrote[4] = {~0ull, ~0ull, ~0ull, ~0ull};
    static uint32_t s_r[4] = {};
    static float s_c0[4][4] = {};
    HostTexture *t = ps_constants_be ? Textures::Get().FindMirror(DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes)) : nullptr;
    if (!t || !t->resource)
    {
      return;
    }
    const D3D12_RESOURCE_DESC desc = t->resource->GetDesc();
    if (desc.Format != DXGI_FORMAT_R32_FLOAT || desc.SampleDesc.Count != 1 || desc.Width < 160 || desc.Height < 160)
    {
      static bool s_said = false;
      if (!s_said)
      {
        s_said = true;
        REXLOG_INFO("pdz_cover: the drawn depth under the crosshair is not read (format {} {}x{})", uint32_t(desc.Format), desc.Width, desc.Height);
      }
      return;
    }
    if (!s_ring)
    {
      s_ring = dev.CreateBuffer(4 * kSlot, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_cover crosshair depth");
      const D3D12_RANGE all{0, 4 * kSlot};
      if (!s_ring || FAILED(s_ring->Map(0, &all, reinterpret_cast<void **>(&s_map))))
      {
        s_map = nullptr;
      }
    }
    const uint64_t frame = dev.frame_index();
    const uint32_t slot = uint32_t(frame & 3u), old = uint32_t((frame + 1u) & 3u);
    if (!s_map || s_wrote[slot] == frame)
    {
      return;
    }
    if (s_wrote[old] != ~0ull && frame - s_wrote[old] == 3u)
    {
      const uint32_t rr = s_r[old], n = 2 * rr + 1;
      const auto cm_at = [&](uint32_t i, uint32_t j) {
        float v = 0.0f;
        std::memcpy(&v, s_map + old * kSlot + j * kPitch + i * 4, 4);
        const float k = v + s_c0[old][2];
        return k > 0.0f ? std::fabs(s_c0[old][3] / k) : -1.0f;
      };
      g_mid_cm.store(cm_at(rr, rr), std::memory_order_relaxed);
      float nearest = -1.0f;
      for (uint32_t j = 0; j < n; ++j)
      {
        for (uint32_t i = 0; i < n; ++i)
        {
          const float cm = cm_at(i, j);
          if (cm >= 250.0f && (nearest < 0.0f || cm < nearest))
          {
            nearest = cm;
          }
        }
      }
      g_mid_near_cm.store(nearest, std::memory_order_relaxed);
    }
    const uint32_t x = uint32_t(double(desc.Width) * 608.0 / 1280.0), y = uint32_t(double(desc.Height) * 320.0 / 720.0); // (Rare's 1216x640 scene in its 1280x720)
    const uint32_t rr = std::min(kMaxR, uint32_t(std::lround(double(PdzCoverDrawnAreaPx_Sat19Dec()) * double(desc.Width) / 1280.0)));
    const uint32_t n = 2 * rr + 1;
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = s_ring;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = slot * kSlot;
    dst.PlacedFootprint.Footprint = {desc.Format, n, n, 1, kPitch};
    src.pResource = t->resource;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX box{x - rr, y - rr, 0, x + rr + 1, y + rr + 1, 1};
    const D3D12_RESOURCE_STATES before = t->state;
    dev.Transition(t->resource, t->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.list()->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    dev.Transition(t->resource, t->state, before);
    s_wrote[slot] = frame;
    s_r[slot] = rr;
    for (int i = 0; i < 4; ++i)
    {
      s_c0[slot][i] = LoadBeF(ps_constants_be + 4 * i);
    }
  }
  // (Sat 19 Dec, cover round A) called from native_draw.cpp at the main view's sun / ambient draw whatever the effects and path
  // tracing are set to (it was inside BeforeAmbientDraw: only with an effect or path tracing on).
  void CoverCrosshairDepth(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be)
  {
    if (PdzCoverDrawnDepthWanted_Fri18Dec())
    {
      CrosshairDepth(dev, r, ps_constants_be);
    }
  }

  // (Sat 19 Dec, snap aim: snap_aim_Sat19Dec.cpp) "is he DRAWN there": the game thread's points (a few enemies' head / chest / hips)
  // are projected with this pass's own world-to-view matrix and the draw's c0; the one pixel of Rare's depth under each is copied
  // and read three frames later (no wait), as CrosshairDepth above. Called at the main view's sun / ambient draw whatever the
  // effects and path tracing are set to; nothing is made or copied while nobody asks (pdz::snap::DepthWanted).
  void SnapAimDepth(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be)
  {
    constexpr uint32_t kSlots = 4, kMax = pdz::snap::kMaxProbes, kPitch = 256, kMaxR = 15, kStride = 8192; // (up to 31 x 31 pixels a point; a placed footprint starts on 512 bytes)
    struct Slot
    {
      uint64_t wrote = ~0ull;
      uint32_t serial = 0, count = 0;
      float c0[4] = {};
      pdz::snap::Answer a[kMax];
      bool copied[kMax] = {};
      struct Area
      {
        uint32_t w = 1, h = 1, cx = 0, cy = 0; // (round 6) the square read, and the point's own pixel in it
      } area[kMax];
    };
    static ID3D12Resource *s_ring = nullptr;
    static uint8_t *s_map = nullptr;
    static Slot s_slot[kSlots];
    HostTexture *t = ps_constants_be ? Textures::Get().FindMirror(DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes)) : nullptr;
    if (!t || !t->resource)
    {
      pdz::snap::DepthNote(2);
      return;
    }
    const D3D12_RESOURCE_DESC desc = t->resource->GetDesc();
    if (desc.Format != DXGI_FORMAT_R32_FLOAT || desc.SampleDesc.Count != 1 || desc.Width < 16 || desc.Height < 16)
    {
      static bool s_said = false;
      if (!s_said)
      {
        s_said = true;
        REXLOG_INFO("pdz_snap: Rare's depth is not read (format {} {}x{}, {} samples): no snap aim", uint32_t(desc.Format), desc.Width,
                    desc.Height, desc.SampleDesc.Count);
      }
      return;
    }
    if (!s_ring)
    {
      const uint64_t bytes = uint64_t(kSlots) * kMax * kStride;
      s_ring = dev.CreateBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, "pdz_snap depth points");
      const D3D12_RANGE all{0, SIZE_T(bytes)};
      if (!s_ring || FAILED(s_ring->Map(0, &all, reinterpret_cast<void **>(&s_map))))
      {
        s_map = nullptr;
      }
    }
    const uint64_t frame = dev.frame_index();
    const uint32_t slot = uint32_t(frame & 3u), old = uint32_t((frame + 1u) & 3u);
    if (!s_map || s_slot[slot].wrote == frame)
    {
      return; // (one read a frame: the main view's first sun / ambient draw)
    }
    // the answers of three frames ago
    if (Slot &o = s_slot[old]; o.wrote != ~0ull && frame - o.wrote == 3u)
    {
      for (uint32_t i = 0; i < o.count; ++i)
      {
        if (o.copied[i])
        {
          const uint8_t *at = s_map + (uint64_t(old) * kMax + i) * kStride;
          const auto cm_at = [&](uint32_t px, uint32_t py) {
            float v = 0.0f;
            std::memcpy(&v, at + py * kPitch + px * 4, 4);
            const float k = v + o.c0[2];
            return k > 0.0f ? std::fabs(o.c0[3] / k) : -1.0f;
          };
          const Slot::Area &q = o.area[i];
          o.a[i].drawn_cm = cm_at(q.cx, q.cy);
          if (q.w > 1 || q.h > 1)
          {
            for (uint32_t py = 0; py < q.h; ++py)
            {
              for (uint32_t px = 0; px < q.w; ++px)
              {
                const float cm = cm_at(px, py);
                if (cm > 0.0f && (o.a[i].near_cm < 0.0f || std::fabs(cm - o.a[i].expected_cm) < std::fabs(o.a[i].near_cm - o.a[i].expected_cm)))
                {
                  o.a[i].near_cm = cm;
                }
              }
            }
          }
        }
      }
      pdz::snap::PutAnswers(o.serial, o.a, o.count);
      o.wrote = ~0ull;
    }
    pdz::snap::ProbeSet set;
    float rot[9], pos[3];
    if (!pdz::snap::TakeProbes(set))
    {
      pdz::snap::DepthNote(3);
      return;
    }
    if (!pdz::snap::ViewFor(r.sequence, rot, pos))
    {
      pdz::snap::DepthNote(4);
      return;
    }
    pdz::snap::DepthNote(5);
    Slot &s = s_slot[slot];
    s.serial = set.serial;
    s.count = std::min(set.count, kMax);
    for (int i = 0; i < 4; ++i)
    {
      s.c0[i] = LoadBeF(ps_constants_be + 4 * i);
    }
    // Rare's scene inside its depth surface (1216x640 in 1280x720): the normals' size over the depth's
    const FetchDecoded f0 = DecodeFetch(r.fetch_be), f2 = DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes);
    const double sx = f0.width && f2.width ? std::min(1.0, double(f0.width) / double(f2.width)) : 1216.0 / 1280.0;
    const double sy = f0.height && f2.height ? std::min(1.0, double(f0.height) / double(f2.height)) : 640.0 / 720.0;
    const float xs = float(pdz::snap::DepthXSign());
    const D3D12_RESOURCE_STATES before = t->state;
    bool moved = false;
    for (uint32_t i = 0; i < s.count; ++i)
    {
      const pdz::snap::Probe &q = set.p[i];
      pdz::snap::Answer &a = s.a[i];
      a = pdz::snap::Answer{};
      a.who = q.who;
      a.part = q.part;
      s.copied[i] = false;
      float p[3];
      for (int k = 0; k < 3; ++k)
      {
        p[k] = rot[3 * k] * q.world[0] + rot[3 * k + 1] * q.world[1] + rot[3 * k + 2] * q.world[2] + pos[k];
      }
      // Rare's view space: z negative in front, x / y = ndc * c0.xy * z (the sun / ambient shader's own maths)
      if (!(p[2] < -10.0f) || std::fabs(s.c0[0]) < 1e-6f || std::fabs(s.c0[1]) < 1e-6f)
      {
        continue;
      }
      a.expected_cm = -p[2];
      const float nx = p[0] / (s.c0[0] * p[2]), ny = p[1] / (s.c0[1] * p[2]);
      a.u = 0.5f + xs * nx * 0.5f;
      a.v = 0.5f - ny * 0.5f;
      if (!(a.u > 0.004f && a.u < 0.996f && a.v > 0.004f && a.v < 0.996f))
      {
        continue;
      }
      a.on_screen = true;
      const uint32_t x = std::min(uint32_t(double(a.u) * sx * double(desc.Width)), uint32_t(desc.Width) - 1u);
      const uint32_t y = std::min(uint32_t(double(a.v) * sy * double(desc.Height)), uint32_t(desc.Height) - 1u);
      if (!moved)
      {
        dev.Transition(t->resource, t->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        moved = true;
      }
      D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
      dst.pResource = s_ring;
      dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint.Offset = (uint64_t(slot) * kMax + i) * kStride;
      const uint32_t ar = std::min(kMaxR, uint32_t(std::lround(double(pdz::snap::FarAreaPx(a.expected_cm)) * double(desc.Width) / 1280.0)));
      const uint32_t x0 = x > ar ? x - ar : 0u, y0 = y > ar ? y - ar : 0u;
      const uint32_t x1 = std::min(x + ar + 1u, uint32_t(desc.Width)), y1 = std::min(y + ar + 1u, uint32_t(desc.Height));
      s.area[i] = {x1 - x0, y1 - y0, x - x0, y - y0};
      dst.PlacedFootprint.Footprint = {desc.Format, x1 - x0, y1 - y0, 1, kPitch};
      src.pResource = t->resource;
      src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      const D3D12_BOX box{x0, y0, 0, x1, y1, 1};
      dev.list()->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
      s.copied[i] = true;
    }
    if (moved)
    {
      dev.Transition(t->resource, t->state, before);
    }
    s.wrote = frame;
  }

  void BeforeAmbientDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be)
  {
    g.why_frame = dev.frame_index();
    g.why = "this effect is off or not made";
    const uint8_t flags = LightPassFlags();
    const int32_t dbg = REXCVAR_GET(pdz_fx_debug_Tue01Dec);
    const bool want_src = flags || REXCVAR_GET(pdz_fx_ssr_Tue01Dec) || dbg != 0 || RtCapture();
    if (!want_src || !Init(dev) || !ps_constants_be)
    {
      return;
    }
    HostTexture *n = Textures::Get().FindMirror(DecodeFetch(r.fetch_be));
    HostTexture *d = Textures::Get().FindMirror(DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes));
    if (!n || !d)
    {
      g.why = !n ? "the game's surface directions were not found" : "the game's depth was not found";
      return;
    }
    static bool s_logged = false;
    if (!s_logged)
    {
      s_logged = true;
      const FetchDecoded f0 = DecodeFetch(r.fetch_be), f2 = DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes);
      REXLOG_INFO("pdz_fx: the sun / ambient draw's slot 0 (normals) {:08X} fmt {} {}x{} swizzle {:04o} signs {} endian {} host fmt {}; "
                  "slot 2 (depth) {:08X} fmt {} swizzle {:04o} host fmt {}",
                  f0.base_address, f0.format, f0.width, f0.height, f0.swizzle, f0.signs, f0.endian, uint32_t(n->resource_format),
                  f2.base_address, f2.format, f2.swizzle, uint32_t(d->resource_format));
    }
    for (int i = 0; i < 4; ++i)
    {
      g.c0[i] = LoadBeF(ps_constants_be + 4 * i);
      g.sun[i] = LoadBeF(ps_constants_be + 32 + 4 * i); // c[2]
      g.c1[i] = LoadBeF(ps_constants_be + 16 + 4 * i); // the sun's colour
      g.c4[i] = LoadBeF(ps_constants_be + 64 + 4 * i); // the hemisphere's axis
      g.c5[i] = LoadBeF(ps_constants_be + 80 + 4 * i); // sky
      g.c6[i] = LoadBeF(ps_constants_be + 96 + 4 * i); // ground
      g.c3[i] = LoadBeF(ps_constants_be + 48 + 4 * i); // (Wed 2 Dec) the sun's shadow-side colour
    }
    if (REXCVAR_GET(pdz_pt_sky_flash_log_Fri11Dec))
    {
      static float s_seen[12] = {};
      static int s_lines = 0;
      const float now[12] = {g.c1[0], g.c1[1], g.c1[2], g.c3[0], g.c3[1], g.c3[2], g.c5[0], g.c5[1], g.c5[2], g.c6[0], g.c6[1], g.c6[2]};
      float d = 0.0f;
      for (int i = 0; i < 12; ++i)
      {
        d = std::max(d, std::fabs(now[i] - s_seen[i]));
      }
      if (d > 0.004f && s_lines < 2000)
      {
        ++s_lines;
        std::memcpy(s_seen, now, sizeof(now));
        REXLOG_INFO("pdz_pt_sky_flash_log: frame {} sun {:.3f} {:.3f} {:.3f} shadow side {:.3f} {:.3f} {:.3f} sky {:.3f} {:.3f} {:.3f} ground {:.3f} {:.3f} {:.3f}",
                    dev.frame_index(), now[0], now[1], now[2], now[3], now[4], now[5], now[6], now[7], now[8], now[9], now[10], now[11]);
      }
    }
    if (pt::FullOn())
    {
      g.view = pt::ViewMatrixFor(r.sequence); // (day) Rare's world-to-view matrix of this very pass
      // (part 5) the sun's moving pattern: its three rows c9..c11 (view position to the picture) and its picture, slot 4
      float rows[12] = {};
      const bool pat = ps_hash == kAmbientPatternShader;
      for (int i = 0; pat && i < 12; ++i)
      {
        rows[i] = LoadBeF(ps_constants_be + 144 + 4 * i);
      }
      pt::SetFrame(g.view, pat ? rows : nullptr, pat ? r.fetch_be + 4 * shadow::dev::kFetchConstantBytes : nullptr, g.c0);
    }
    dev.GpuMark(GpuPass::kFxLight);
    bool ok = CopyMirror(dev, *d, g.dep, "pdz_fx depth");
    // (path tracing) the directions at full precision, where this frame's copy has them
    int fine = -1;
    for (int i = 0; i < 2 && fine < 0 && pt::FullOn() && !g_inset; ++i)
    {
      fine = g.nrm16s[i].res && g.nrm16_frames[i] == dev.frame_index() && g.nrm16_addresses[i] == DecodeFetch(r.fetch_be).base_address ? i : -1;
    }
    g.nrm_fine = fine >= 0;
    if (g.nrm_fine && ok && Make(dev, g.nrm, DXGI_FORMAT_R16G16B16A16_UNORM, g.nrm16s[fine].w, g.nrm16s[fine].h, false, "pdz_fx normals"))
    {
      Tex &n16 = g.nrm16s[fine];
      dev.Transition(n16.res, n16.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      dev.Transition(g.nrm.res, g.nrm.state, D3D12_RESOURCE_STATE_COPY_DEST);
      dev.list()->CopyResource(g.nrm.res, n16.res);
    }
    else
    {
      g.nrm_fine = false;
      ok = ok && CopyMirror(dev, *n, g.nrm, "pdz_fx normals");
    }
    if (ok)
    {
      g.src_frame = dev.frame_index();
      g.main_n_addr = DecodeFetch(r.fetch_be).base_address;
      g.main_d_addr = DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes).base_address;
    }
    g.why = ok ? "the traced scene was not built" : "the game's depth or directions could not be copied";
    // The ray-traced scene: the G-buffer pass is over here (its draws were captured).
    if (ok && RtCapture())
    {
      dev.GpuMark(GpuPass::kFxRtBuild);
      fxrt::SetView(dev, g.view);
      {
        float fg[2], fc[3];
        pt::Fog(fg);
        pt::FogColour(fc);
        // (Fri 4 Dec) Rare's fog colour is a scene value like everything its programs write: no display curve
        fxrt::SetFog(fg[0], fg[1], fc);
        if (pt::LogOn())
        {
          static float s_last[5] = {};
          static uint64_t s_at = 0;
          const float now[5] = {fg[0], fg[1], fc[0], fc[1], fc[2]};
          float d = 0.0f;
          for (int i = 0; i < 5; ++i)
          {
            d += std::fabs(now[i] - s_last[i]) * (i < 1 ? 10000.0f : 1.0f);
          }
          if (d > 0.05f && dev.frame_index() - s_at > 120)
          {
            s_at = dev.frame_index();
            std::memcpy(s_last, now, sizeof(now));
            REXLOG_INFO("pdz_pt_full: Rare's fog now: saturate(distance x {:.6f} + {:.3f}) towards {:.3f} {:.3f} {:.3f} (linear)", fg[0],
                        fg[1], fc[0], fc[1], fc[2]);
          }
        }
      }
      if (!g_inset) // (Sat 5 Dec, night) the inset: the frame's scene is already built; its camera must not become the main view's
      {
        fxrt::Build(dev, g.c0);
      }
      dev.GpuMark(GpuPass::kFxLight);
    }
    // (Wed 2 Dec) path tracing: Rare's sun visibility (the G-buffer's RT0, slot 3 here), then the bounce
    if (ok && pt::On())
    {
      if (HostTexture *s3 = Textures::Get().FindMirror(DecodeFetch(r.fetch_be + 3 * shadow::dev::kFetchConstantBytes));
          s3 && CopyMirror(dev, *s3, g.rt0, "pdz_pt G-buffer RT0"))
      {
        g.rt0_frame = dev.frame_index();
      }
      static uint32_t s_diag = 0;
      if (pt::BounceOn() && s_diag < 3)
      {
        ++s_diag;
        REXLOG_INFO("pdz_pt: bounce wanted: scene ready {}, depth copy {}x{}", fxrt::Ready(dev), g.dep.w, g.dep.h);
      }
      // (Step 3) photo mode: freeze, gather, a mark PNG, give the game back
      const int32_t photo_n = g_inset ? 0 : pt::PhotoFrames(); // (the inset: the main view's photo only)
      if (photo_n > 0 && g.photo_state == 0)
      {
        g.photo_state = 1;
        g.photo_frames = 0;
        g.photo_freeze_before = REXCVAR_GET(pdz_test_freeze_Tue01Dec);
        REXCVAR_SET(pdz_test_freeze_Tue01Dec, true);
        REXLOG_INFO("pdz_pt: photo mode: the game frozen, gathering {} frames", photo_n);
      }
      else if (photo_n <= 0 && g.photo_state != 0)
      {
        g.photo_state = 0; // switched off by hand
        REXCVAR_SET(pdz_test_freeze_Tue01Dec, g.photo_freeze_before);
      }
      else if (g.photo_state == 1 && !REXCVAR_GET(pdz_test_freeze_Tue01Dec))
      {
        g.photo_state = 0; // leaving the freeze ends it (no picture)
        pt::PhotoEnd();
        REXLOG_INFO("pdz_pt: photo mode: the freeze was left, ended without a picture");
      }
      const bool photo = g.photo_state != 0;
      // (add-on) the light classes' report, a few frames after the photo's first frame read them back
      if (g.cls_rb && !g.cls_reported && g.cls_rb_frame != ~0ull && dev.frame_index() - g.cls_rb_frame >= 4)
      {
        g.cls_reported = true;
        void *pm = nullptr;
        const D3D12_RANGE rr{0, pt::kMaxLights * 4};
        if (SUCCEEDED(g.cls_rb->Map(0, &rr, &pm)) && pm)
        {
          const uint8_t *px = static_cast<const uint8_t *>(pm);
          uint32_t n = 0, fixture = 0, glow = 0, fill = 0, out_of_view = 0;
          std::string list, inview_list;
          for (uint32_t i = 0; i < pt::kMaxLights; ++i)
          {
            float pos[3], col[3];
            if (!pt::LightInfo(i, pos, col) || px[i * 4 + 3] < 64)
            {
              continue;
            }
            ++n;
            if (px[i * 4 + 3] < 192)
            {
              ++out_of_view;
            }
            fixture += px[i * 4] >= 64 ? 1 : 0; // 16 of 64 rays
            glow += px[i * 4 + 1] > 184 ? 1 : 0;
            if (inview_list.size() < 900)
            {
              inview_list += fmt::format(" [{} near {} bright {}]", i, px[i * 4], px[i * 4 + 1]);
            }
            if (px[i * 4 + 2] > 128)
            {
              ++fill;
              if (fill <= 24)
              {
                list += fmt::format(" [{} at ({:.0f} {:.0f} {:.0f}) colour {:.2f} {:.2f} {:.2f}]", i, pos[0], pos[1], pos[2], col[0], col[1], col[2]);
              }
            }
          }
          const D3D12_RANGE none{0, 0};
          g.cls_rb->Unmap(0, &none);
          REXLOG_INFO("pdz_pt: Rare's lights this frame: {} ({} out of view); a fixture found round them {}, a glow found where they "
                      "sit {}; FILL (Rare's diffuse-only lights: no highlight, no fixture / glow found) {}; fill lights (index, view "
                      "position cm, colour):{} | in view raw (near / 255, brightest / 255):{}",
                      n, out_of_view, fixture, glow, fill, list, inview_list);
        }
      }
      if (photo && fxrt::Ready(dev))
      {
        dev.GpuMark(GpuPass::kFxRtTrace);
        // (Step 3, full) the whole diffuse light path traced and accumulated, in place of Rare's (see BounceFlags)
        if (PtPhoto(dev, g.photo_frames == 0, uint32_t(std::max(photo_n, 16))))
        {
          ++g.photo_frames;
          if (g.photo_state == 1 && g.photo_frames >= uint32_t(std::max(photo_n, 16)))
          {
            g.photo_state = 2;
            g.photo_wait = 0;
            REXCVAR_SET(pdz_test_mark, REXCVAR_GET(pdz_test_mark) + 1000); // the picture as a mark PNG
            REXLOG_INFO("pdz_pt: photo mode: {} samples a pixel gathered, the picture asked as a mark", g.photo_frames);
          }
          else if (g.photo_state == 2 && ++g.photo_wait >= 30)
          {
            g.photo_state = 0;
            REXCVAR_SET(pdz_test_freeze_Tue01Dec, g.photo_freeze_before);
            pt::PhotoEnd();
            REXLOG_INFO("pdz_pt: photo mode: done, the game given back");
          }
        }
        dev.GpuMark(GpuPass::kFxLight);
      }
      else if (pt::FullOn() && fxrt::Ready(dev))
      {
        g.why = "a pass of the trace was not drawn";
        PtFull(dev); // (Thu 3 Dec) full path tracing
        dev.GpuMark(GpuPass::kFxLight);
      }
      else if ((pt::BounceOn() || pt::RealtimeOn()) && fxrt::Ready(dev))
      {
        dev.GpuMark(GpuPass::kFxRtTrace);
        PtBounce(dev, false);
        if (false)
        {
          ++g.photo_frames;
          if (g.photo_state == 1 && g.photo_frames >= uint32_t(std::max(photo_n, 16)))
          {
            g.photo_state = 2;
            g.photo_wait = 0;
            REXCVAR_SET(pdz_test_mark, REXCVAR_GET(pdz_test_mark) + 1000); // the picture as a mark PNG
            REXLOG_INFO("pdz_pt: photo mode: {} frames gathered, the picture asked as a mark", g.photo_frames);
          }
          else if (g.photo_state == 2 && ++g.photo_wait >= 30)
          {
            g.photo_state = 0;
            REXCVAR_SET(pdz_test_freeze_Tue01Dec, g.photo_freeze_before);
            pt::PhotoEnd();
            REXLOG_INFO("pdz_pt: photo mode: done, the game given back");
          }
        }
        dev.GpuMark(GpuPass::kFxLight);
      }
    }
    if (ok && flags)
    {
      const uint32_t w = g.dep.w, h = g.dep.h;
      ID3D12PipelineState *p1 = Pso(dev, g.ps_light, 1, DXGI_FORMAT_R8G8_UNORM);
      ID3D12PipelineState *p2 = Pso(dev, g.ps_blur, 2, DXGI_FORMAT_R8G8_UNORM);
      if (p1 && p2 && Make(dev, g.raw, DXGI_FORMAT_R8G8_UNORM, w, h, true, "pdz_fx light raw") &&
          Make(dev, g.lp, DXGI_FORMAT_R8G8_UNORM, w, h, true, "pdz_fx light"))
      {
        Constants c{};
        c.size[0] = float(w);
        c.size[1] = float(h);
        c.size[2] = 1.0f / float(w);
        c.size[3] = 1.0f / float(h);
        SceneScale(c.scn, true);
        std::memcpy(c.c0, g.c0, sizeof(c.c0));
        std::memcpy(c.sun, g.sun, sizeof(c.sun));
        c.ao[0] = float(REXCVAR_GET(pdz_fx_ao_radius_m_Tue01Dec)) * 100.0f;
        c.ao[1] = float(REXCVAR_GET(pdz_fx_ao_strength_Tue01Dec));
        // the screen horizon search only when the traced AO does not replace it (it ran under RTAO before: 0.7 ms)
        c.ao[2] = (flags & 1u) && !(REXCVAR_GET(pdz_fx_rtao_Tue01Dec) && fxrt::Ready(dev)) ? 1.0f : 0.0f;
        c.cs[0] = float(REXCVAR_GET(pdz_fx_contact_shadows_m_Tue01Dec)) * 100.0f;
        c.cs[1] = (flags & 2u) ? 1.0f : 0.0f;
        c.cs[2] = 40.0f; // thickness (cm): a nearer surface more than this in front is not the occluder
        dev.Transition(g.dep.res, g.dep.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dev.Transition(g.nrm.res, g.nrm.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dev.Transition(g.raw.res, g.raw.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        dev.ListStateChanged();
        Pass(dev, p1, g.raw.rtv, w, h, c, g.dep.srv, g.nrm.srv, {}, {});
        dev.Transition(g.raw.res, g.raw.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        D3D12_CPU_DESCRIPTOR_HANDLE blur_in = g.raw.srv;
        // RTAO: 4 short rays a pixel against the captured scene replace the screen AO (the contact light is kept).
        if (REXCVAR_GET(pdz_fx_rtao_Tue01Dec) && fxrt::Ready(dev) && Make(dev, g.raw2, DXGI_FORMAT_R8G8_UNORM, w, h, true, "pdz_fx rtao"))
        {
          float k[64] = {};
          std::memcpy(k, c.size, 16);
          std::memcpy(k + 4, g.c0, 16);
          k[28] = float(REXCVAR_GET(pdz_fx_ao_radius_m_Tue01Dec)) * 100.0f;
          SceneScale(k + 48, true);
          k[29] = float(REXCVAR_GET(pdz_fx_ao_strength_Tue01Dec));
          dev.GpuMark(GpuPass::kFxRtTrace);
          dev.Transition(g.raw2.res, g.raw2.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          const D3D12_CPU_DESCRIPTOR_HANDLE srvs[3] = {g.dep.srv, g.nrm.srv, g.raw.srv};
          if (fxrt::Trace(dev, fxrt::Pass::kAo, DXGI_FORMAT_R8G8_UNORM, g.raw2.rtv, w, h, D3D12_RECT{0, 0, LONG(w), LONG(h)}, k, srvs, 3))
          {
            blur_in = g.raw2.srv;
            ++g.win_rtao;
          }
          dev.Transition(g.raw2.res, g.raw2.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          dev.GpuMark(GpuPass::kFxLight);
        }
        dev.Transition(g.lp.res, g.lp.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Pass(dev, p2, g.lp.rtv, w, h, c, g.dep.srv, g.nrm.srv, blur_in, {});
        dev.Transition(g.lp.res, g.lp.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        g.lp_frame = dev.frame_index();
        ++g.win_light;
      }
    }
    dev.GpuMark(GpuPass::kOtherDraw);
    Surfaces::Get().ForgetBoundTargets(); // the ambient draw binds (and marks) its own targets
  }

  std::string PtDiag()
  {
    return fmt::format("pt_full {} pt_frame {} photo_state {} photo_ready {}", g.pt_full.res != nullptr, g.pt_frame, g.photo_state,
                       g.photo_ready_frame);
  }

  uint8_t BounceFlags()
  {
    NativeDevice *dev = NativeDevice::Existing();
    if (dev && g.photo_state != 0 && g.pt_photo[g.photo_cur].res && g.photo_ready_frame == dev->frame_index())
    {
      return 0x40u; // (Step 3, full) the photo's light replaces Rare's diffuse light
    }
    if (dev && g.pf_out && g.pf_out->res && g.pf_frame == dev->frame_index())
    {
      return 0x40u | (pt::RareHighlightOn() || pt::HighlightShadowOn() ? 0x80u : 0u); // (Thu 3 Dec) full path tracing: its light replaces Rare's diffuse light
                                                             // (Mon 7 Dec, chunk 4: 0x80 = Rare's highlight at Rare's strength)
    }
    return dev && g.pt_full.res && g.pt_frame == dev->frame_index() ? 0x20u : 0u;
  }

  D3D12_CPU_DESCRIPTOR_HANDLE BounceSrv()
  {
    if (g_inset)
    {
      NativeDevice *dev = NativeDevice::Existing();
      return dev && g_inset_full.res && g_inset_full_frame == dev->frame_index() ? g_inset_full.srv : D3D12_CPU_DESCRIPTOR_HANDLE{};
    }
    NativeDevice *dev = NativeDevice::Existing();
    if (dev && g.photo_state != 0 && g.pt_photo[g.photo_cur].res && g.photo_ready_frame == dev->frame_index())
    {
      return g.pt_photo[g.photo_cur].srv;
    }
    if (dev && g.pf_out && g.pf_out->res && g.pf_frame == dev->frame_index())
    {
      return g.pf_out->srv;
    }
    return dev && g.pt_full.res && g.pt_frame == dev->frame_index() ? g.pt_full.srv : D3D12_CPU_DESCRIPTOR_HANDLE{};
  }

  uint8_t PhotoLightFlags()
  {
    NativeDevice *dev = NativeDevice::Existing();
    if (dev && g.pf_out && g.pf_out->res && g.pf_frame == dev->frame_index())
    {
      return 0x40u | (pt::RareHighlightOn() || pt::HighlightShadowOn() ? 0x80u : 0u); // (Thu 3 Dec) full path tracing: Rare's local lights add no colour of their
                                                             // own (their highlight stays; chunk 4: 0x80 at Rare's strength)
    }
    return dev && g.photo_state != 0 && g.photo_ready_frame == dev->frame_index() ? 0x40u : 0u;
  }

  D3D12_CPU_DESCRIPTOR_HANDLE LightPassSrv()
  {
    if (g_inset)
    {
      return {}; // (the inset: its traced light replaces Rare's diffuse light; no other light-pass picture of the main view's)
    }
    NativeDevice *dev = NativeDevice::Existing();
    return dev && g.lp.res && g.lp_frame == dev->frame_index() ? g.lp.srv : D3D12_CPU_DESCRIPTOR_HANDLE{};
  }

  namespace
  {
    // (Sat 5 Dec, batch C) pdz_pt_dlss_quality_Fri04Dec = auto: the scene's size follows the graphics card's time for a
    // frame. Quarter steps of Rare's picture between performance and dlaa. A step makes the tracer's pictures and DLSS
    // anew, so steps are seldom: down after a third of a second over the time, up only after three seconds in which the
    // next size up would have fitted with room to spare; a step up that had to be taken back makes the next one wait
    // twice as long (no pumping).
    struct AutoScale
    {
      float scale = 0.0f, ema = 0.0f;
      uint32_t over = 0, under = 0, hold = 0, up_need = 180, since_up = 100000, steps = 0;
      uint64_t frame = ~0ull, log_frame = 0;
    } g_auto;
    void AutoScaleStep(uint64_t frame)
    {
      const bool on = REXCVAR_GET(pdz_pt_dlss_quality_Fri04Dec) == "auto" || pt::Ultra5090On(); // (Mon 7 Dec, part 4: the 5090 Ultra preset too)
      WantGpuMs(on);
      if (!on)
      {
        g_auto = AutoScale{};
        return;
      }
      const float full = float(Scale()), low = std::clamp(std::floor(full * 0.5f * 4.0f + 0.5f) * 0.25f, 1.0f, full);
      if (g_auto.scale <= 0.0f || g_auto.scale > full || g_auto.scale < low)
      {
        g_auto.scale = std::clamp(std::floor(full * 0.667f * 4.0f + 0.5f) * 0.25f, low, full);
        g_auto.ema = 0.0f;
        g_auto.over = g_auto.under = 0;
        g_auto.hold = 60;
      }
      const bool gap = g_auto.frame == ~0ull || frame - g_auto.frame != 1; // a menu, a cut, loading: nothing is judged
      g_auto.frame = frame;
      const float ms = LastGpuMs();
      if (gap || ms <= 0.0f)
      {
        g_auto.over = g_auto.under = 0;
        g_auto.hold = std::max(g_auto.hold, 30u);
        return;
      }
      const double set = REXCVAR_GET(pdz_pt_dlss_target_ms_Sat05Dec);
      const float target = pt::Ultra5090On() ? 15.0f : set > 0.0 ? float(set) : 1000.0f / 60.0f; // (the 5090 Ultra preset: 60 real frames with room)
      g_auto.ema = g_auto.ema > 0.0f ? g_auto.ema + (std::min(ms, 4.0f * target) - g_auto.ema) * 0.1f : ms;
      g_auto.since_up = std::min(g_auto.since_up + 1, 100000u);
      if (REXCVAR_GET(pdz_pt_dlss_auto_log_Sat05Dec) && frame - g_auto.log_frame >= 300)
      {
        g_auto.log_frame = frame;
        REXLOG_INFO("pdz_dlss_auto: scene size {:.2f} of {:.0f} (of Rare's picture), the card's time {:.1f} ms (held: {:.1f}), steps so far {}",
                    g_auto.scale, full, g_auto.ema, target, g_auto.steps);
      }
      if (g_auto.hold)
      {
        --g_auto.hold;
        return;
      }
      const float up = g_auto.scale + 0.25f;
      // (the traced passes go by the number of pixels; part of a frame does not, so this over-estimates: on the safe side)
      const bool fits_up = up <= full && g_auto.ema * (up * up) / (g_auto.scale * g_auto.scale) < 0.85f * target;
      g_auto.over = g_auto.ema > target ? g_auto.over + 1 : 0;
      g_auto.under = fits_up ? g_auto.under + 1 : 0;
      float next = g_auto.scale;
      if (g_auto.over >= 20 && g_auto.scale > low)
      {
        // far over: more than one step at once
        const float want = g_auto.scale * std::sqrt(0.92f * target / g_auto.ema);
        next = std::clamp(std::floor(want * 4.0f) * 0.25f, low, g_auto.scale - 0.25f);
        g_auto.up_need = g_auto.since_up < 900 ? std::min(g_auto.up_need * 2, 1800u) : 180u;
      }
      else if (g_auto.under >= g_auto.up_need)
      {
        next = up;
        g_auto.since_up = 0;
      }
      if (next != g_auto.scale)
      {
        if (REXCVAR_GET(pdz_pt_dlss_auto_log_Sat05Dec))
        {
          REXLOG_INFO("pdz_dlss_auto: scene size {:.2f} -> {:.2f} (the card's time {:.1f} ms, held: {:.1f})", g_auto.scale, next, g_auto.ema, target);
        }
        // the time at the new size, by the pixels, until measured
        g_auto.ema *= (next * next) / (g_auto.scale * g_auto.scale);
        g_auto.scale = next;
        g_auto.over = g_auto.under = 0;
        g_auto.hold = 45;
        ++g_auto.steps;
      }
    }

    // The scale the scene is drawn at with Ray Reconstruction: quarter steps of Rare's picture (every size stays whole).
    float RenderScale()
    {
      const uint32_t full = Scale();
      const std::string q = REXCVAR_GET(pdz_pt_dlss_quality_Fri04Dec);
      if (q == "auto" || pt::Ultra5090On())
      {
        const float low = std::clamp(std::floor(float(full) * 0.5f * 4.0f + 0.5f) * 0.25f, 1.0f, float(full));
        return std::clamp(g_auto.scale > 0.0f ? g_auto.scale : std::floor(float(full) * 0.667f * 4.0f + 0.5f) * 0.25f, low, float(full));
      }
      const float part = q == "dlaa" ? 1.0f : q == "balanced" ? 0.58f : q == "performance" ? 0.5f : q == "ultra" ? 0.34f : 0.667f;
      return std::clamp(std::floor(float(full) * part * 4.0f + 0.5f) * 0.25f, 1.0f, float(full));
    }

    // (Sat 19 Dec night, item C) the parts of a w x h picture outside the camera's part of it (bars above and below; all round where
    // Rare has shrunk its view)
    UINT OffViewRects(const float vp[4], LONG w, LONG h, D3D12_RECT out[4])
    {
      if (w <= 0 || h <= 0)
      {
        return 0;
      }
      const LONG y0 = std::clamp<LONG>(LONG(std::floor(vp[1] * float(h) + 1e-3f)), 0, h), y1 = std::clamp<LONG>(LONG(std::ceil((vp[1] + vp[3]) * float(h) - 1e-3f)), y0, h);
      const LONG x0 = std::clamp<LONG>(LONG(std::floor(vp[0] * float(w) + 1e-3f)), 0, w), x1 = std::clamp<LONG>(LONG(std::ceil((vp[0] + vp[2]) * float(w) - 1e-3f)), x0, w);
      UINT n = 0;
      for (const D3D12_RECT r : {D3D12_RECT{0, 0, w, y0}, D3D12_RECT{0, y1, w, h}, D3D12_RECT{0, y0, x0, y1}, D3D12_RECT{x1, y0, w, y1}})
      {
        if (r.right > r.left && r.bottom > r.top)
        {
          out[n++] = r;
        }
      }
      return n;
    }
    bool SmallUv(const float vp[4]) { return vp[0] > 0.0f || vp[2] < 1.0f; } // (Rare's shrunken view: room at the sides too)

    // (part 5) DLSS Ray Reconstruction over Rare's scene buffer (the traced light and reflections in it unfiltered, Rare's
    // effects drawn over them), before Rare's glow and tone map. Once a frame.
    void RayReconstruct(NativeDevice &dev, HostTexture &t, const FetchDecoded &fd)
    {
      const uint64_t frame = dev.frame_index();
      // the scene's size (the first frame after a gap is drawn at full size: taken down to it, one sample a pixel)
      const float scale = RenderScale();
      const uint32_t w = uint32_t(float(fd.width) * scale), h = uint32_t(float(fd.height) * scale);
      const uint32_t W = fd.width * Scale(), H = fd.height * Scale();
      static const char *const names[fxrt::kGuides] = {"pdz_dlss normals", "pdz_dlss motion", "pdz_dlss depth", "pdz_dlss diffuse colour",
                                                       "pdz_dlss reflectance", "pdz_dlss reflected length", "pdz_dlss reflections' motion", "pdz_dlss follow"};
      {
        // (Sun 6 Dec) a letterboxed picture: the bars hold the last frame's larger picture (nothing is drawn there at the scene's
        // size): black before Ray Reconstruction takes them
        float vp[4];
        fxrt::ViewportUv(vp);
        if (SmallUv(vp) && t.rtv.ptr && t.resource && w && h)
        {
          const D3D12_RESOURCE_DESC cd = t.resource->GetDesc();
          D3D12_RECT off[4];
          if (cd.Width >= w && cd.Height >= h)
          {
            if (const UINT n = OffViewRects(vp, LONG(w), LONG(h), off))
            {
              Textures::Get().Transition(t, D3D12_RESOURCE_STATE_RENDER_TARGET);
              const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
              dev.list()->ClearRenderTargetView(t.rtv, black, n, off);
            }
          }
        }
        else if ((vp[1] > 0.0f || vp[3] < 1.0f) && t.rtv.ptr && t.resource && w && h)
        {
          const D3D12_RESOURCE_DESC cd = t.resource->GetDesc();
          const LONG ww = LONG(std::min<uint64_t>(w, cd.Width)), hh = LONG(std::min<uint32_t>(h, cd.Height));
          const LONG y0 = std::clamp<LONG>(LONG(std::floor(vp[1] * float(h))), 0, hh);
          const LONG y1 = std::clamp<LONG>(LONG(std::ceil((vp[1] + vp[3]) * float(h))), y0, hh);
          D3D12_RECT bars[2] = {{0, 0, ww, y0}, {0, y1, ww, hh}};
          const UINT n = ww > 0 ? (bars[0].bottom > 0 ? 1u : 0u) + (bars[1].top < hh ? 1u : 0u) : 0u;
          if (n)
          {
            if (bars[0].bottom <= 0)
            {
              bars[0] = bars[1];
            }
            Textures::Get().Transition(t, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            dev.list()->ClearRenderTargetView(t.rtv, black, n, bars);
            static uint32_t s_said = 0;
            if (pt::LogOn() && s_said++ % 300 == 0)
            {
              const D3D12_RESOURCE_DESC td = t.resource->GetDesc();
              REXLOG_INFO("pdz_pt_full: letterbox bars cleared before Ray Reconstruction: picture {}x{} (its width field {}), scene {}x{} -> {}x{}, "
                          "viewport uv {:.3f} {:.3f} {:.3f} {:.3f}, rects {} ({} {} {} {}) ({} {} {} {}), render scale {:.3f}",
                          uint32_t(td.Width), td.Height, t.width, w, h, W, H, vp[0], vp[1], vp[2], vp[3], n, bars[0].left, bars[0].top, bars[0].right,
                          bars[0].bottom, bars[1].left, bars[1].top, bars[1].right, bars[1].bottom, scale);
            }
          }
        }
      }
      bool made = Make(dev, g.rr_out, DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, false, "pdz_dlss picture", true);
      made = made && ((t.width == w && pt::LightExponent() <= 1.0f && !pt::RrGunOutOn() && !pt::LaserAfterRrOn()) || Make(dev, g.rr_in, DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, true, "pdz_dlss scene, smaller"));
      for (uint32_t i = 0; made && i < fxrt::kGuides; ++i)
      {
        made = Make(dev, g.rr_guide[i], fxrt::kGuideFormats[i], w, h, true, names[i]);
      }
      if (!made || !g.pf_out || !g.pf_out->res)
      {
        return;
      }
      const auto now = std::chrono::steady_clock::now();
      const float ms = g.rr_time.time_since_epoch().count() ? std::chrono::duration<float, std::milli>(now - g.rr_time).count() : 16.0f;
      g.rr_time = now;
      // a cut, a teleport, another level or a gap: nothing of the last picture counts
      bool reset = g.rr_frame == ~0ull || frame - g.rr_frame != 1 || !g.view.have || !g.rr_view.have;
      if (!reset)
      {
        float eye[2][3] = {}, turn = 0.0f, d2 = 0.0f;
        for (int a = 0; a < 3; ++a)
        {
          for (int b = 0; b < 3; ++b)
          {
            eye[0][a] -= g.view.rot[3 * b + a] * g.view.pos[b];
            eye[1][a] -= g.rr_view.rot[3 * b + a] * g.rr_view.pos[b];
          }
          d2 += (eye[0][a] - eye[1][a]) * (eye[0][a] - eye[1][a]);
          turn += g.view.rot[6 + a] * g.rr_view.rot[6 + a];
        }
        reset = d2 > 300.0f * 300.0f || turn < 0.5f;
      }
      bool view_moved = false; // (Sat 19 Dec night, item C)
      float vp_last[4];
      {
        // (Sun 6 Dec) the camera's part of the picture changed (letterbox bars sliding in or out): the old picture would stay
        // in the new bars
        static float s_vp[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        float vp[4];
        fxrt::ViewportUv(vp);
        std::memcpy(vp_last, vp, sizeof(vp));
        if (std::memcmp(vp, s_vp, sizeof(vp)) != 0)
        {
          if (pt::LogOn())
          {
            REXLOG_INFO("pdz_pt_full: the camera's part of the picture changed: {:.4f} {:.4f} {:.4f} {:.4f} (frame {})", vp[0], vp[1], vp[2], vp[3], frame);
          }
          // (only when bars come or go: Rare slides them in over about a second, a new viewport every frame, and a history
          // started again every frame of that is noise)
          const bool was = s_vp[1] > 0.0f || s_vp[3] < 1.0f, now = vp[1] > 0.0f || vp[3] < 1.0f;
          // (Sat 19 Dec night, item C) Rare's shrinking view: its motion follows the rectangle (vpl); only a jump starts again. The
          // frames in between are never made up while it changes (Streamline's matrices know one view, the whole picture)
          const bool shrunk = SmallUv(vp) || SmallUv(s_vp);
          bool jump = false;
          for (int a = 0; a < 4; ++a)
          {
            jump = jump || std::fabs(vp[a] - s_vp[a]) > 0.08f;
          }
          reset = reset || (shrunk ? jump : was != now);
          view_moved = shrunk;
          std::memcpy(vp_last, shrunk && !reset ? s_vp : vp, sizeof(vp));
          std::memcpy(s_vp, vp, sizeof(vp));
        }
      }
      fxrt::SetLastViewportUv(vp_last);
      dev.GpuMark(GpuPass::kPfGuide);
      float k[64] = {};
      PtConstants(k, w, h, false);
      const pt::FullSettings s = pt::Full();
      k[28] = reset || !fxrt::ReprojectReady(dev) ? 0.0f : 1.0f;
      k[41] = s.refl_shiny;
      k[42] = s.refl_mirror;
      k[43] = s.refl_from; // cg.w
      std::memcpy(k + 52, reset ? g.c0 : g.rr_c0, 16);
      if (pt::LogOn() && !reset && (g.c0[0] != g.rr_c0[0] || g.c0[1] != g.rr_c0[1]))
      {
        // (Mon 21 Dec night, C1) the view zoomed between the last frame and this one: our own motion is used (pdz_pt_zoom_own_motion_Sun20Dec)
        static uint32_t s_zoom_lines = 0;
        if (s_zoom_lines < 400)
        {
          ++s_zoom_lines;
          REXLOG_INFO("pdz_pt_zoom: frame {}: the projection changed {:.5f} {:.5f} -> {:.5f} {:.5f}", frame, g.rr_c0[0], g.rr_c0[1], g.c0[0], g.c0[1]);
        }
      }
      k[61] = s.normal_fix ? 1.0f : 0.0f;
      // (Tue 8 Dec, TRACK B) + 32: pdz_pt_motion_own_Tue08Dec, a moving model's motion by its own triangle's place last frame
      k[58] = (pt::RrOwnMotionOn() ? 32.0f : 0.0f) + (pt::RrSpecOn() ? 1.0f : 0.0f) + (pt::GunMirrorGuidesOn() ? 4.0f : 0.0f) + // (Mon 7 Dec) sgi2.z: 1 Ray Reconstruction's inputs as
              (pt::RrRoughDemodOn() ? 8.0f : 0.0f) + (pt::RrCombineAlbedoOn() ? 16.0f : 0.0f) + (pt::ReflSide() == 2u ? 64.0f : 0.0f) + (pt::RrSeeThroughNearOn() ? 128.0f : 0.0f) + (pt::GunPaneMotionOn() ? 256.0f : 0.0f); // (Sun 13 Dec evening: + 128 the riot shield's guides behind it) (Sat 12 Dec: + 64 the guide's side, pdz_pt_refl_side_Sat12Dec 2) // (TRACK B: 8 roughness demodulation, 16 combined albedo)
                                                                                        // NVIDIA's guide asks; 4 the gun's mirror guides
      D3D12_CPU_DESCRIPTOR_HANDLE rtv[fxrt::kGuides];
      for (uint32_t i = 0; i < fxrt::kGuides; ++i)
      {
        dev.Transition(g.rr_guide[i].res, g.rr_guide[i].state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        rtv[i] = g.rr_guide[i].rtv;
      }
      const bool have_fin = g.fin.res && g.fin_frame == frame;
      Tex &refl = g.pr_raw[frame & 1];
      for (Tex *x : {&g.dep, &g.nrm, &g.fin, g.pf_lit, &refl, &g.scene})
      {
        if (x->res)
        {
          dev.Transition(x->res, x->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
      }
      const bool vel = g.vel.res && g.vel_frame == frame;
      if (vel)
      {
        dev.Transition(g.vel.res, g.vel.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      k[45] = REXCVAR_GET(pdz_pt_dlss_view_Fri04Dec) == 8 ? 1.0f : 0.0f;
      k[46] = vel ? 1.0f : 0.0f;
      // pad[0].z: + 1 Rare's animated surfaces follow at once; + 2 (Tue 8 Dec) lamps with a moving picture, by their share;
      // + 4 (Tue 8 Dec) the patterned sun, by its share; + 8 (Wed 9 Dec night, pdz_pt_lamp_flicker_Tue08Dec) lamps whose
      // light flickers, by their share (else the history averages Rare's flicker flat: lantern4_Wed09Dec)
      k[62] = (pt::AnimatedFollow() ? 1.0f : 0.0f) + (pt::FollowPatterns() ? 2.0f : 0.0f) + (pt::FollowSunPattern() ? 4.0f : 0.0f) +
              (pt::FollowLights() && pt::data::LampFlickerOn() ? 8.0f : 0.0f);
      k[63] = pt::GunMirrorMotionOn() ? 1.0f : 0.0f; // pad[0].w: the gun's reflection of the world moves as in a mirror the camera carries
      fxrt::SetTargets(rtv);
      const D3D12_RECT full{0, 0, LONG(w), LONG(h)};
      // (Tue 22 Dec night, T2 item B, part 2: pdz_pt_layer_guide_Tue22Dec) Rare's blended layers of this frame, pixel for pixel (t_e)
      const bool layer_guide = pt::LayerGuideOn() && g.lg.res && g.lg_frame == frame && g.lg.w == w && g.lg.h == h;
      if (layer_guide)
      {
        dev.Transition(g.lg.res, g.lg.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[8] = {g.dep.srv, g.nrm.srv, refl.res && s.reflections ? refl.srv : g.null_srv,
                                                   have_fin ? g.fin.srv : g.dep.srv, g.pf_lit->srv, vel ? g.vel.srv : g.null_srv,
                                                   SoftTex().res ? SoftTex().srv : g.null_srv, layer_guide ? g.lg.srv : g.null_srv};
      bool ok = fxrt::Trace(dev, fxrt::Pass::kPfGuide, fxrt::kGuideFormats[0], rtv[0], w, h, full, k, srvs, 8);
      const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      for (Tex &x : g.rr_guide)
      {
        dev.Transition(x.res, x.state, read);
      }
      dev.Transition(g.rr_out.res, g.rr_out.state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
      dlss::Inputs in;
      in.colour = t.resource;
      // (Sun 6 Dec, GHOST) the gun kept out of Ray Reconstruction: its picture is made here, the world behind the gun traced
      const bool gun_out = pt::RrGunOutOn() && g.rr_in.res;
      // (Tue 15 Dec day, item 3c, pdz_pt_laser_after_rr_Tue15Dec) the laser lines are taken out of Ray Reconstruction's
      // picture: it is made here too (kPfRrOut, v -1 / -3), not handed over as Rare drew it
      const bool laser_out = pt::LaserAfterRrOn() && g.rr_in.res;
      // (Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec) the traced flakes are put into Ray Reconstruction's picture here
      const bool snow_in = fxrt::SnowInScene() != 0 && g.rr_in.res && g.snow_k_frame == frame;
      if (t.width != w || pt::LightExponent() > 1.0f || gun_out || laser_out || snow_in)
      {
        // (g.scene: this picture as it is now, reflections and all)
        CopyMirror(dev, t, g.scene, "pdz_pt_full scene");
        dev.Transition(g.scene.res, g.scene.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dev.Transition(g.rr_in.res, g.rr_in.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        k[44] = gun_out ? -3.0f : -1.0f;
        // (testing only, off: the trace constants here are the guide pass's, so the world behind the gun is lit roughly)
        const bool have_meter = (gun_out || snow_in) && g.pf_meter_frame != ~0ull && g.pf_meter_frame + (snow_in ? 2 : 0) >= frame && g.pf_meter[g.pf_meter_at].res;
        if (snow_in)
        {
          pdz::snow::TracedShown(); // (Rare's own drawn snow is left out while this keeps coming)
          static uint32_t s_snow_lines = 0;
          static uint64_t s_snow_said = 0;
          if (pt::LogOn() && (s_snow_lines < 3 || frame >= s_snow_said + 600))
          {
            ++s_snow_lines;
            s_snow_said = frame;
            REXLOG_INFO("pdz_pt_snow: the traced flakes go into Ray Reconstruction's picture ({} flakes; exposure {})", fxrt::SnowInScene(),
                        have_meter ? "from this frame's meter" : "1: no meter in use");
          }
        }
        if (gun_out)
        {
          k[45] = 0.0f;
          k[62] = float(1000 * s.refl_depth); // pad[0].z: how many times the ray behind the gun may be sent on
        }
        if (have_meter)
        {
          dev.Transition(g.pf_meter[g.pf_meter_at].res, g.pf_meter[g.pf_meter_at].state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        // (the 8th, t_e: the reflecting guide, whose alpha marks the pixels that show a traced flake)
        const D3D12_CPU_DESCRIPTOR_HANDLE is[8] = {g.dep.srv, g.nrm.srv, g.scene.srv, have_fin ? g.fin.srv : g.dep.srv, g.scene.srv,
                                                   have_meter ? g.pf_meter[g.pf_meter_at].srv : g.null_srv, g.null_srv,
                                                   snow_in ? g.rr_guide[4].srv : g.null_srv};
        // (Mon 21 Dec, snow job part 3) with the traced flakes in: this pass's lighting constants are the trace pass's of this frame
        // (lamp size, fixture zone, the sun's size, sky and bounce strengths: the guide pass's own are other things), its target's
        // size and layout and its view number stay; cg.w 0 = Rare's RT0 is not bound here
        float ksn[64];
        std::memcpy(ksn, k, sizeof(ksn));
        if (snow_in && !gun_out)
        {
          std::memcpy(ksn, g.snow_k, sizeof(ksn));
          std::memcpy(ksn, k, 16);
          std::memcpy(ksn + 48, k + 48, 16);
          ksn[44] = k[44];
          ksn[43] = 0.0f;
        }
        ok = ok && fxrt::Trace(dev, fxrt::Pass::kPfRrOut, g.rr_in.format, g.rr_in.rtv, w, h, full, ksn, is, 8);
        dev.Transition(g.rr_in.res, g.rr_in.state, read);
        in.colour = g.rr_in.res;
        if (ok)
        {
          NoiseRr(dev, k, g.rr_in.srv, w); // (Mon 7 Dec, part 6, testing: pdz_pt_noise_measure_Mon07Dec)
        }
        // (Mon 7 Dec) the picture before Rare's see-through layers, made into Ray Reconstruction's input the same way (the
        // gun's own traced picture is not in it)
        if (pt::RrBeforeTransparencyOn() && g.cbt_ready && g.cbt_frame == frame && Make(dev, g.rr_cbt, g.rr_in.format, w, h, true, "pdz_dlss before see-through, as given"))
        {
          dev.Transition(g.rr_cbt.res, g.rr_cbt.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          k[44] = -1.0f;
          const D3D12_CPU_DESCRIPTOR_HANDLE cs[8] = {g.dep.srv, g.nrm.srv, g.cbt.srv, have_fin ? g.fin.srv : g.dep.srv, g.cbt.srv,
                                                     snow_in && have_meter ? g.pf_meter[g.pf_meter_at].srv : g.null_srv, g.null_srv,
                                                     snow_in ? g.rr_guide[4].srv : g.null_srv};
          ksn[44] = -1.0f;
          if (ok && fxrt::Trace(dev, fxrt::Pass::kPfRrOut, g.rr_cbt.format, g.rr_cbt.rtv, w, h, full, snow_in && !gun_out ? ksn : k, cs, 8))
          {
            dev.Transition(g.rr_cbt.res, g.rr_cbt.state, read);
            in.colour_before_transparency = g.rr_cbt.res;
            if (REXCVAR_GET(pdz_pt_rr_before_transparency_view_Mon07Dec))
            {
              in.colour = g.rr_cbt.res; // (testing)
            }
          }
        }
      }
      else
      {
        // (Mon 7 Dec, part 6, testing: pdz_pt_noise_measure_Mon07Dec) Rare's own picture is handed over: a copy of it is measured
        if (g_noise.rr_pending && !g_inset && CopyMirror(dev, t, g_noise.copy, "pdz_pt_noise Ray Reconstruction's input"))
        {
          dev.Transition(g_noise.copy.res, g_noise.copy.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          NoiseRr(dev, k, g_noise.copy.srv, g_noise.copy.w);
        }
        Textures::Get().Transition(t, read);
        if (pt::RrBeforeTransparencyOn() && g.cbt_ready && g.cbt_frame == frame && g.cbt.res && g.cbt.format == t.resource_format)
        {
          dev.Transition(g.cbt.res, g.cbt.state, read);
          in.colour_before_transparency = g.cbt.res;
          if (REXCVAR_GET(pdz_pt_rr_before_transparency_view_Mon07Dec))
          {
            in.colour = g.cbt.res; // (testing)
          }
        }
      }
      {
        static uint32_t s_said = 0;
        if (pt::RrBeforeTransparencyOn() && s_said < 2)
        {
          ++s_said;
          REXLOG_INFO("pdz_pt_full: Ray Reconstruction's picture before see-through: {}", in.colour_before_transparency ? "given" : "NOT given");
        }
      }
      in.output = g.rr_out.res;
      in.normal_roughness = g.rr_guide[0].res;
      in.motion = g.rr_guide[1].res;
      in.depth = g.rr_guide[2].res;
      in.diffuse_albedo = g.rr_guide[3].res;
      in.specular_albedo = g.rr_guide[4].res;
      in.hit_distance = g.rr_guide[5].res;
      // (Mon 7 Dec, pdz_pt_rr_spec_Mon07Dec) the guide's other way, as Remix: the reflected ray's length and the two matrices
      // (no jitter in them), and Ray Reconstruction works out how the reflection moves (no motion of our own making)
      // (Mon 7 Dec, part 2) with the gun's mirror guides, its reflection's motion is its own: always given
      // (Mon 7 Dec, TRACK B: pdz_pt_rr_hit_distance_Mon07Dec) Remix's way whatever the other switches say: the specular hit
      // distance and the matrices, no reflection motion of our own
      in.reflection_motion = REXCVAR_GET(pdz_pt_dlss_refl_motion_Fri04Dec) && (!pt::RrSpecOn() || pt::GunMirrorGuidesOn()) && !pt::RrHitDistanceOn()
                                 ? g.rr_guide[6].res
                                 : nullptr;
      in.follow = pt::FollowLights() || pt::AnimatedFollow() || pt::RrGunMotionOn() ? g.rr_guide[7].res : nullptr;
      // (Wed 9 Dec, TRACK B: pdz_pt_rr_particles_Wed09Dec) where Rare's see-through effects changed the picture, the picture
      // follows at once: the follow guide and AMD FSR 2's automatic reactive mask (the picture after its see-through layers
      // against the same picture before them, with the same traced reflections), the larger of the two
      const bool raster_pair = g.cbt_after_frame == frame && g.cbt_after.res && g.cbt_after.w == w && g.cbt_after.h == h && g.cbt_frame == frame &&
                               g.cbt_src.res && g.cbt_src.w == w && g.cbt_src.h == h;
      // (13:20) Rare's effects drawn on their own (EffectsLayerBegin): the mask is that layer alone
      const bool fx_pair = g.fx_layer_frame == frame && g.fx_layer.res && g.fx_layer.w == w && g.fx_layer.h == h;
      if (pt::RrParticlesOn() && ok && (fx_pair || raster_pair || (g.cbt_ready && g.cbt_frame == frame && g.cbt.res && g.cbt.w == w && g.cbt.h == h)) && t.width == w &&
          Make(dev, g.rr_follow2, fxrt::kGuideFormats[7], w, h, true, "pdz_dlss follow + Rare's effects"))
      {
        const bool scene_now = t.width != w || pt::LightExponent() > 1.0f || gun_out || laser_out; // (g.scene already holds this picture)
        if (scene_now || CopyMirror(dev, t, g.scene, "pdz_pt_full scene"))
        {
          if (!scene_now)
          {
            Textures::Get().Transition(t, read); // (Ray Reconstruction reads it: the copy left it a copy's source)
          }
          dev.Transition(g.scene.res, g.scene.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          Tex &m_after = fx_pair ? g.fx_layer : raster_pair ? g.cbt_after : g.scene;
          Tex &m_before = fx_pair ? g.fx_layer : raster_pair ? g.cbt_src : g.cbt;
          dev.Transition(m_after.res, m_after.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          dev.Transition(m_before.res, m_before.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          dev.Transition(g.rr_guide[7].res, g.rr_guide[7].state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          dev.Transition(g.rr_follow2.res, g.rr_follow2.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          float kp[64];
          std::memcpy(kp, k, sizeof(kp));
          kp[44] = -7.0f;
          const bool any_follow = in.follow != nullptr;
          kp[45] = any_follow ? 1.0f : 0.0f; // (rimc.y: the follow guide holds this frame's values)
          kp[46] = fx_pair ? 2.0f : raster_pair ? 1.0f : 0.0f; // (rimc.z: 2 the effects' own layer; 1 both pictures Rare's raster: FSR 2's tonemap)
          kp[47] = float(REXCVAR_GET(pdz_pt_rr_particles_show_Wed09Dec)); // (rimc.w, testing: what the mask shows)
          const D3D12_CPU_DESCRIPTOR_HANDLE ps[6] = {g.dep.srv, g.nrm.srv, m_after.srv, have_fin ? g.fin.srv : g.dep.srv, m_before.srv, g.rr_guide[7].srv};
          if (fxrt::Trace(dev, fxrt::Pass::kPfRrOut, g.rr_follow2.format, g.rr_follow2.rtv, w, h, full, kp, ps, 6))
          {
            dev.Transition(g.rr_follow2.res, g.rr_follow2.state, read);
            in.follow = g.rr_follow2.res;
            g.rr_follow2_frame = frame;
          }
          for (Tex *x : {&g.rr_guide[7], &m_before})
          {
            if (x->res)
            {
              dev.Transition(x->res, x->state, read);
            }
          }
          static uint32_t s_said = 0;
          if (s_said++ % 1800 == 0)
          {
            REXLOG_INFO("pdz_pt_full: Rare's effects into Ray Reconstruction's follow mask (pdz_pt_rr_particles_Wed09Dec): {} ({}x{}, follow guide {})",
                        in.follow == g.rr_follow2.res ? (fx_pair ? "given (the effects' own layer)" : raster_pair ? "given (raster against raster)" : "given (composite against composite)") : "FAILED", w, h,
                        any_follow ? "on" : "off");
          }
        }
      }
      in.in_w = w;
      in.in_h = h;
      in.out_w = W;
      in.out_h = H;
      in.frame_ms = ms;
      const int32_t flip = REXCVAR_GET(pdz_pt_dlss_jitter_flip_Fri04Dec);
      in.jitter[0] = flip & 1 ? -g.jit[0] : g.jit[0];
      in.jitter[1] = flip & 2 ? -g.jit[1] : g.jit[1];
      in.reset = reset;
      // row vectors: v M (the translation in the last row)
      for (int r = 0; r < 3; ++r)
      {
        for (int c = 0; c < 3; ++c)
        {
          in.world_to_view[4 * r + c] = g.view.rot[3 * c + r];
        }
        in.world_to_view[12 + r] = g.view.pos[r];
      }
      in.world_to_view[15] = 1.0f;
      // Rare's depth d = c0.w / z - c0.z with z < 0 in front, ndc x = x / (c0.x z): clip w = -z
      in.view_to_clip[0] = -fxrt::ViewXSign() / g.c0[0];
      in.view_to_clip[5] = -1.0f / g.c0[1];
      in.view_to_clip[10] = g.c0[2];
      in.view_to_clip[11] = -1.0f;
      in.view_to_clip[14] = -g.c0[3];
      dev.GpuMark(GpuPass::kPfRr);
      ok = ok && dlss::Evaluate(dev, in);
      if (ok && streamline::FrameGenWanted())
      {
        streamline::Scene sc;
        sc.depth = in.depth;
        sc.motion = in.motion;
        sc.w = w;
        sc.h = h;
        std::memcpy(sc.world_to_view, in.world_to_view, sizeof(sc.world_to_view));
        std::memcpy(sc.view_to_clip, in.view_to_clip, sizeof(sc.view_to_clip));
        std::memcpy(sc.jitter, in.jitter, sizeof(sc.jitter));
        sc.reset = reset || view_moved;
        streamline::NoteScene(dev, sc);
      }
      if (!ok)
      {
        g.rr_frame = ~0ull;
        return;
      }
      dev.UavBarrier(g.rr_out.res);
      dev.Transition(g.rr_out.res, g.rr_out.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      // Rare's picture passes read the full-size version of the scene from here on
      HostTexture *to = t.width == W ? &t : Textures::Get().GetMirror(fd, float(Scale()));
      if (!to)
      {
        g.rr_frame = ~0ull;
        return;
      }
      ++to->generation;
      to->last_used_frame = frame;
      Textures::Get().Transition(*to, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const int32_t v = REXCVAR_GET(pdz_pt_dlss_view_Fri04Dec);
      k[44] = float(v);
      const Tex &shown = v == 1 || v == 7 ? g.rr_guide[0] : v == 2 || v == 8 ? g.rr_guide[1] : v == 3 ? g.rr_guide[2] : v == 4 || v == 11 ? g.rr_guide[3] : v == 5 ? g.rr_guide[4] : v == 6 ? g.rr_guide[5] : v == 10 ? (g.rr_follow2_frame == frame && g.rr_follow2.res ? g.rr_follow2 : g.rr_guide[7]) : v == 9 ? g.rr_guide[6] : g.rr_out;
      // (Mon 7 Dec, part 3, pdz_pt_gun_steady_Mon07Dec) the gun's own picture steadied on its own pixels (scene size): this
      // frame's traced gun with last frame's, where last frame's pixel was the gun too (else this frame's alone)
      D3D12_CPU_DESCRIPTOR_HANDLE steady_srv = g.null_srv;
      if (pt::GunSteadyOn() && v == 0 && g.scene.res && Make(dev, g.gun_acc[frame & 1], DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, true, "pdz_pt gun, steadied"))
      {
        Tex &now = g.gun_acc[frame & 1], &was = g.gun_acc[(frame & 1) ^ 1];
        const bool have_was = was.res && was.w == w && was.h == h && g.gun_acc_frame + 1 == frame && !reset;
        if (have_was)
        {
          dev.Transition(was.res, was.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        dev.Transition(now.res, now.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        float ks[64];
        std::memcpy(ks, k, sizeof(ks));
        PtConstants(ks, w, h, false);
        ks[44] = -5.0f;
        const D3D12_CPU_DESCRIPTOR_HANDLE gs[6] = {g.dep.srv, g.nrm.srv, g.scene.srv, have_fin ? g.fin.srv : g.null_srv, have_was ? was.srv : g.null_srv, g.rr_guide[3].srv};
        static uint32_t s_n = 0, s_was = 0;
        s_was += have_was ? 1u : 0u;
        if (++s_n == 600)
        {
          REXLOG_INFO("pdz_pt_gun_steady: last 600 frames: {} with last frame's gun picture", s_was); // (testing; once every 600 frames)
          s_n = s_was = 0;
        }
        if (fxrt::Trace(dev, fxrt::Pass::kPfRrOut, now.format, now.rtv, w, h, D3D12_RECT{0, 0, LONG(w), LONG(h)}, ks, gs, 6))
        {
          dev.Transition(now.res, now.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          g.gun_acc_frame = frame;
          steady_srv = now.srv;
        }
      }
      const bool steady = steady_srv.ptr != g.null_srv.ptr;
      // (with the steadied gun, t_nrm's place holds the gun's diffuse colour: the picture pass reads no normals)
      // (Thu 10 Dec, pdz_pt_lamp_flicker_after_rr_Thu10Dec) t_d = what t_nrm's place does not hold (the normals or the
      // diffuse colour), t_e = this frame's exposure: bound = Rare's lamp flicker is laid on after Ray Reconstruction
      // (Tue 15 Dec night: with the exposure meter off the lamps stood still) the meter is not needed: without one the light is as it
      // is, and tue.x bit 512 says the flicker is on
      const bool flick_after = pt::FlickerAfterRrOn() && v == 0 && g.rr_guide[3].res && g.nrm.res;
      const bool flick_meter = flick_after && g.pf_meter_frame == frame && g.pf_meter[g.pf_meter_at].res;
      if (flick_meter)
      {
        dev.Transition(g.pf_meter[g.pf_meter_at].res, g.pf_meter[g.pf_meter_at].state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      if (flick_after)
      {
        dev.Transition(g.rr_guide[3].res, g.rr_guide[3].state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      // (Tue 22 Dec night, T1 speed, pdz_pt_gun_test_once_Tue22Dec) the gun test (a ray from the eye for every pixel nearer than 70 cm)
      // once for each scene pixel, into gun_once's alpha, read by the picture pass below in t_c's place (free without the steadied gun;
      // with it, that picture's own alpha is the same answer). Before: asked up to 14 times for every pixel of the full-size picture
      const bool once_on = REXCVAR_GET(pdz_pt_gun_test_once_Tue22Dec) && v == 0;
      bool gun_once = false;
      if (once_on && !steady && (flick_after || pt::RrGunOutOn()) && Make(dev, g.gun_once, DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, true, "pdz_pt gun test, once a frame"))
      {
        dev.Transition(g.gun_once.res, g.gun_once.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        float kq[64];
        std::memcpy(kq, k, sizeof(kq));
        PtConstants(kq, w, h, false);
        kq[44] = -6.0f;
        kq[45] = 0.0f;
        const D3D12_CPU_DESCRIPTOR_HANDLE qs[6] = {g.dep.srv, g.nrm.srv, g.null_srv, have_fin ? g.fin.srv : g.null_srv, g.null_srv, g.null_srv};
        if (fxrt::Trace(dev, fxrt::Pass::kPfRrOut, g.gun_once.format, g.gun_once.rtv, w, h, D3D12_RECT{0, 0, LONG(w), LONG(h)}, kq, qs, 6))
        {
          dev.Transition(g.gun_once.res, g.gun_once.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          steady_srv = g.gun_once.srv;
          gun_once = true;
        }
        static uint32_t s_once_said = 0;
        if (s_once_said < 2)
        {
          ++s_once_said;
          REXLOG_INFO("pdz_pt_gun_test_once: the gun test is worked out once a frame at {}x{} and read by the {}x{} picture pass: {}", w, h, W, H, gun_once ? "yes" : "NO (the pass failed: asked every time, as before)");
        }
      }
      const D3D12_CPU_DESCRIPTOR_HANDLE os[8] = {g.dep.srv, steady ? g.rr_guide[3].srv : g.nrm.srv, g.scene.srv, have_fin ? g.fin.srv : g.null_srv, shown.srv, steady_srv,
                                                 flick_after ? (steady ? g.nrm.srv : g.rr_guide[3].srv) : g.null_srv,
                                                 flick_meter ? g.pf_meter[g.pf_meter_at].srv : g.null_srv};
      PtConstants(k, W, H, false);
      if (flick_after && pt::FlickerLampZoneOn())
      {
        // (Tue 22 Dec night, T2 item C, pdz_pt_flicker_lamp_zone_Tue22Dec) the flicker's shadow ray (PfLampVisAt) reads the lamp's
        // size, its fixture zone and the fixture-shadow rule from sgi.xy and pad[0].w, as the trace sets them. In this k they still
        // held last frame's depth constant (for the guides) and the gun's mirror-motion switch, so the ray went straight through
        // the lantern's own body to the flame and Rare's flicker was laid on as nothing under and round every lantern. This pass
        // reads sgi and pad[0] nowhere else
        k[52] = s.lamp_radius;
        k[53] = s.fixture;
        k[54] = s.sun_size;
        k[55] = s.emissive;
        k[63] = (s.fixture_shadows ? 1.0f : 0.0f) + float(pt::FlickerTest()) / 128.0f; // (the fraction: pdz_pt_flicker_test_Wed23Dec, testing)
      }
      k[44] = float(v);
      k[45] = steady ? -5.0f : k[45]; // rimc.y: the gun is laid over from its steadied picture (t_c)
      k[45] = gun_once ? -2.0f : steady && once_on ? -6.0f : k[45]; // (Tue 22 Dec night, T1 speed) rimc.y -2 / -6: t_c's alpha holds the gun test (PfGunPixelOnce)
      k[46] = !flick_after ? 0.0f : pt::FlickerShareOn() ? 3.0f : pt::FlickerFlatOn() ? 2.0f : pt::FlickerStillOn() ? 1.0f : 0.0f;
      k[46] += flick_after && pt::NearCheapOn() ? 0.25f : 0.0f; // (Sun 13 Dec overnight, Fix 1: pdz_pt_near_cheap_Sun13Dec) // (Sun 13 Dec, pdz_pt_flicker_still_Sun13Dec) rimc.z (unused by v 0 otherwise)
      fxrt::Trace(dev, fxrt::Pass::kPfRrOut, to->resource_format, to->rtv, W, H, D3D12_RECT{0, 0, LONG(W), LONG(H)}, k, os, 8);
      {
        // (Sun 6 Dec) a letterboxed picture: Ray Reconstruction draws thin lines into the bars (from the picture beside
        // them): the bars black again, as Rare has them
        float vp[4];
        fxrt::ViewportUv(vp);
        if (SmallUv(vp) && to->rtv.ptr && to->resource)
        {
          const D3D12_RESOURCE_DESC od = to->resource->GetDesc();
          D3D12_RECT off[4];
          if (const UINT n = od.Width >= W && od.Height >= H ? OffViewRects(vp, LONG(W), LONG(H), off) : 0u)
          {
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            dev.list()->ClearRenderTargetView(to->rtv, black, n, off);
          }
        }
        else if ((vp[1] > 0.0f || vp[3] < 1.0f) && to->rtv.ptr && to->resource)
        {
          const D3D12_RESOURCE_DESC od = to->resource->GetDesc();
          const LONG ww = LONG(std::min<uint64_t>(W, od.Width)), hh = LONG(std::min<uint32_t>(H, od.Height));
          const LONG y0 = std::clamp<LONG>(LONG(std::floor(vp[1] * float(H))), 0, hh);
          const LONG y1 = std::clamp<LONG>(LONG(std::ceil((vp[1] + vp[3]) * float(H))), y0, hh);
          D3D12_RECT bars[2] = {{0, 0, ww, y0}, {0, y1, ww, hh}};
          UINT n = 0;
          if (ww > 0 && y0 > 0)
          {
            bars[n++] = D3D12_RECT{0, 0, ww, y0};
          }
          if (ww > 0 && y1 < hh)
          {
            bars[n++] = D3D12_RECT{0, y1, ww, hh};
          }
          if (n)
          {
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            dev.list()->ClearRenderTargetView(to->rtv, black, n, bars);
          }
          static uint32_t s_said2 = 0;
          if (pt::LogOn() && s_said2++ % 120 == 0)
          {
            REXLOG_INFO("pdz_pt_full: letterbox bars cleared after Ray Reconstruction: {} rects in {}x{} ({} the picture itself), rows 0-{} and {}-{}, "
                        "texture {:08X} at scale {:.2f}", n, ww, hh, to == &t ? "" : "not", y0, y1, hh, fd.base_address, to->scale);
          }
        }
      }
      g.rr_frame = frame;
      g.rr_view = g.view;
      std::memcpy(g.rr_c0, g.c0, 16);
    }
  } // namespace

  // (Fri 4 Dec) Full path tracing's reflections into Rare's scene buffer, in Rare's own scene values, before its glow
  // and its tone map read it (before: over the finished picture, in display values). r: the post draw about to read it
  // (slot 0).
  float SceneMipBias() { return g.mip_bias; }
  bool SceneJitter(float out[2])
  {
    out[0] = g.jit[0];
    out[1] = g.jit[1];
    return g.jit_on;
  }
  void SceneJitterUv(float out[2]) { std::memcpy(out, g.jit_uv, 8); }

  float NextSceneScale(uint64_t frame)
  {
    AutoScaleStep(frame);
    g.jit_on = false;
    g.mip_bias = 0.0f;
    std::memset(g.jit, 0, sizeof(g.jit));
    std::memset(g.jit_uv, 0, sizeof(g.jit_uv));
    if (!g.rr || g.rr_frame == ~0ull || frame - g.rr_frame > 1) // (the swap has already counted the frame)
    {
      return 0.0f;
    }
    const float scale = RenderScale();
    if (REXCVAR_GET(pdz_pt_dlss_mips_Fri04Dec) && scale < float(Scale()))
    {
      g.mip_bias = std::log2(scale / float(Scale()));
    }
    g.mip_bias += float(REXCVAR_GET(pdz_pt_dlss_mip_extra_Sun06Dec)); // (Sun 6 Dec, CLUB detail, testing)
    if (REXCVAR_GET(pdz_pt_dlss_jitter_Fri04Dec))
    {
      const float up = float(Scale()) / scale;
      const uint32_t count = std::max(32u, uint32_t(8.0f * up * up + 0.5f)), n = g.jit_n++ % count + 1;
      for (int a = 0; a < 2; ++a)
      {
        const uint32_t base = a ? 3 : 2;
        float f = 1.0f, v = 0.0f;
        for (uint32_t i = n; i; i /= base)
        {
          f /= float(base);
          v += f * float(i % base);
        }
        g.jit[a] = v - 0.5f;
        g.jit_uv[a] = g.jit[a] / ((a ? 640.0f : 1216.0f) * scale);
      }
      g.jit_on = true;
    }
    return scale < float(Scale()) ? scale : 0.0f;
  }

  // (Sat 5 Dec, part 6) Rare's vision filter (a picture pass of its own, before the first ordinary one) reads the scene's
  // picture: the traced reflections go into it first, so the filter treats them like everything else in the picture.
  // Only when what it reads is the scene's own picture (the address the first ordinary pass reads on other frames).
  // (Mon 7 Dec, pdz_pt_rr_before_transparency_Mon07Dec) Rare's see-through depth rebuild (PS 675A96F9, once a frame right before
  // its first see-through layer): the scene's colour target as it is now, before smoke, sparks, glows, glass and water
  uint32_t SceneBase() { return g.scene_base; }
  // (Tue 22 Dec night, T2 item B, part 2: pdz_pt_layer_guide_Tue22Dec)
  D3D12_CPU_DESCRIPTOR_HANDLE LayerGuideWhite(NativeDevice &dev)
  {
    if (!Make(dev, g.lg_white, DXGI_FORMAT_R16G16B16A16_FLOAT, 4, 4, true, "pdz_pt_full layer guide white") || !g.lg_white.rtv.ptr)
    {
      return {};
    }
    if (g.lg_white_done != g.lg_white.res)
    {
      // (rgb 1: the light; a 0: Rare's programs take their highlight's strength from the light picture's alpha)
      const float white[4] = {1.0f, 1.0f, 1.0f, 0.0f};
      dev.Transition(g.lg_white.res, g.lg_white.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      dev.list()->ClearRenderTargetView(g.lg_white.rtv, white, 0, nullptr);
      dev.Transition(g.lg_white.res, g.lg_white.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      g.lg_white_done = g.lg_white.res;
    }
    return g.lg_white.srv;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE LayerGuideBegin(NativeDevice &dev, uint32_t w, uint32_t h)
  {
    if (!g.rr || g_inset || w < 1000 || h < 500 || !Make(dev, g.lg, DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, true, "pdz_pt_full layer guide") ||
        !g.lg.rtv.ptr)
    {
      return {};
    }
    const uint64_t frame = dev.frame_index();
    dev.Transition(g.lg.res, g.lg.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (g.lg_frame != frame)
    {
      const float zero[4] = {};
      dev.list()->ClearRenderTargetView(g.lg.rtv, zero, 0, nullptr);
      g.lg_frame = frame;
    }
    return g.lg.rtv;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE EffectsLayerBegin(NativeDevice &dev, DXGI_FORMAT format, uint32_t w, uint32_t h)
  {
    if (format == DXGI_FORMAT_UNKNOWN || w < 1000 || h < 500 || !Make(dev, g.fx_layer, format, w, h, true, "pdz_pt_rr_particles effects layer"))
    {
      return {};
    }
    const uint64_t frame = dev.frame_index();
    dev.Transition(g.fx_layer.res, g.fx_layer.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (g.fx_layer_frame != frame)
    {
      const float zero[4] = {};
      dev.list()->ClearRenderTargetView(g.fx_layer.rtv, zero, 0, nullptr);
      g.fx_layer_frame = frame;
      g.fx_layer_draws = 0;
    }
    ++g.fx_layer_draws;
    return g.fx_layer.rtv;
  }
  // (Wed 16 Dec, B7: pdz_pt_seethrough_light_Wed16Dec)
  void NoteLightTarget(uint32_t guest, uint64_t frame)
  {
    g.light_guest = guest;
    g.light_frame = frame;
  }
  bool IsLightPicture(uint32_t base, uint64_t frame)
  {
    ColourResolveNote n;
    return base != 0 && base != g.scene_base && g.light_frame == frame && g.light_guest != 0 && ColourResolveOf(base, n) && n.src_guest == g.light_guest;
  }
  std::string LightPictureDiag(uint32_t base, uint64_t frame)
  {
    ColourResolveNote n;
    const bool known = ColourResolveOf(base, n);
    return fmt::format("{:08X}<-{:08X}{}", base, known ? n.src_guest : 0u, base == g.scene_base ? "(scene)" : "") +
           (g.light_frame == frame ? fmt::format(" light target {:08X}", g.light_guest) : std::string(" (no light target noted)"));
  }
  D3D12_CPU_DESCRIPTOR_HANDLE SeeThroughSrv(uint64_t frame) { return g.st_frame == frame ? g.st_out.srv : D3D12_CPU_DESCRIPTOR_HANDLE{}; }
  bool SeeThroughLight(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE scene_copy)
  {
    const uint64_t frame = dev.frame_index();
    ColourResolveNote note;
    const uint32_t serial = ColourResolveOf(g.scene_base, note) ? note.serial : 0u;
    if ((g.st_frame == frame && g.st_serial == serial) || g.st_fail == frame || !g.rr || g_inset || g.st_k_frame != frame || !scene_copy.ptr ||
        !g.pf_raw[g.st_z].res || !g.pf_out || !g.pf_out->res || g.pf_frame != frame)
    {
      return false;
    }
    const DXGI_FORMAT f16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
    // (the averaged light at half the width and height, a quarter of the rays: it is only ever seen through glass that distorts)
    const uint32_t lw = std::max((g.st_w + 1u) / 2u, 1u), lh = std::max((g.st_h + 1u) / 2u, 1u);
    bool made = Make(dev, g.st_out, f16, g.st_w, g.st_h, true, "pdz_pt_full see-through picture");
    for (Tex *t : {&g.st_raw[0], &g.st_raw[1], &g.st_acc[0], &g.st_acc[1], &g.st_spa[0], &g.st_spa[1]})
    {
      made = made && Make(dev, *t, f16, lw, lh, true, "pdz_pt_full see-through light");
    }
    if (!made)
    {
      g.st_fail = frame;
      return false;
    }
    float k[64];
    std::memcpy(k, g.st_k, sizeof(k));
    const auto run = [&](fxrt::Pass pass, Tex &out, D3D12_CPU_DESCRIPTOR_HANDLE a, D3D12_CPU_DESCRIPTOR_HANDLE b, D3D12_CPU_DESCRIPTOR_HANDLE c) {
      dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[7] = {g.dep.srv, g.nrm.srv, a, g.null_srv, b.ptr ? b : g.null_srv, c.ptr ? c : g.null_srv, g.null_srv};
      const uint32_t w = &out == &g.st_out ? g.st_w : lw, h = &out == &g.st_out ? g.st_h : lh;
      const D3D12_RECT full{0, 0, LONG(w), LONG(h)};
      k[0] = float(w); // (the target's size, as every pass reads it)
      k[1] = float(h);
      k[2] = 1.0f / float(w);
      k[3] = 1.0f / float(h);
      const bool done = fxrt::Trace(dev, pass, out.format, out.rtv, w, h, full, k, srvs, 7);
      dev.Transition(out.res, out.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      return done;
    };
    dev.GpuMark(GpuPass::kPfGlass);
    bool ok = true;
    const bool carried = g.st_light != ~0ull && frame - g.st_light == 1;
    if (g.st_light != frame)
    {
      // the frame's light averaged: with the view z of the trace, over frames (each surface followed as it moves), two filter steps
      const uint32_t cur = g.st_cur ^ 1u, prev = g.st_cur;
      g.st_cur = cur;
      k[40] = k[41] = k[42] = 0.0f;
      k[43] = 77.0f;
      ok = run(fxrt::Pass::kPfAtrous, g.st_raw[cur], g.pf_out->srv, g.pf_raw[g.st_z].srv, {});
      k[43] = g.st_k[43];
      k[28] = carried ? 1.0f : 0.0f;
      k[29] = float(std::max(g.st_most, 1));
      ok = ok && run(fxrt::Pass::kPfTemporal, g.st_acc[cur], g.st_raw[cur].srv, g.st_acc[prev].srv, g.st_raw[prev].srv);
      k[43] = 0.0f;
      D3D12_CPU_DESCRIPTOR_HANDLE in = g.st_acc[cur].srv;
      const int steps = std::clamp(int(REXCVAR_GET(pdz_pt_seethrough_steps_Wed16Dec)), 0, 2);
      for (int i = 0; ok && i < steps; ++i)
      {
        k[28] = 0.0f;
        k[29] = float(1 << i);
        ok = run(fxrt::Pass::kPfAtrous, g.st_spa[i], in, g.st_raw[cur].srv, {});
        in = g.st_spa[i].srv;
      }
      g.st_light = ok ? frame : ~0ull;
    }
    // Rare's copy of the scene in that light (again when Rare copies the scene again in the frame)
    k[40] = k[41] = k[42] = 0.0f;
    k[43] = 79.0f;
    const int st_steps = std::clamp(int(REXCVAR_GET(pdz_pt_seethrough_steps_Wed16Dec)), 0, 2);
    ok = ok && run(fxrt::Pass::kPfAtrous, g.st_out, st_steps > 0 ? g.st_spa[st_steps - 1].srv : g.st_acc[g.st_cur].srv, g.pf_out->srv, scene_copy);
    g.st_frame = ok ? frame : ~0ull;
    g.st_serial = serial;
    g.st_fail = ok ? g.st_fail : frame;
    dev.GpuMark(GpuPass::kOtherDraw);
    static uint64_t s_said = ~0ull;
    if (pt::LogOn() && (s_said == ~0ull || frame - s_said >= 600))
    {
      s_said = frame;
      REXLOG_INFO("pdz_pt_seethrough_light: Rare's copy of the scene in averaged light for its distorting glass: {} ({}x{}, up to {} frames, carried over {})",
                  ok ? "done" : "FAILED", g.st_w, g.st_h, g.st_most, carried);
    }
    return true; // (the list's state was used)
  }
  bool SceneResolve(ColourResolveNote &out)
  {
    out = g.scene_note;
    return g.scene_note_ok;
  }
  void BeforeSeeThroughResolved(NativeDevice &dev, HostSurface &s, float exp_scale, bool source_7e3, bool source_fixed16)
  {
    const uint64_t frame = dev.frame_index();
    if (!pt::BeforeSeeThroughWanted() || !g.rr || g.cbt_frame == frame || !s.resource || s.depth || s.host_width < 1000 || s.host_height < 500 ||
        !s.srv.ptr)
    {
      return;
    }
    const D3D12_RESOURCE_DESC sd = s.resource->GetDesc();
    // (16-bit float: the scene buffer's own format; the copy holds what the resolve would write)
    if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        !Make(dev, g.cbt_src, DXGI_FORMAT_R16G16B16A16_FLOAT, uint32_t(sd.Width), sd.Height, true, "pdz_dlss before see-through (resolved)"))
    {
      return;
    }
    const D3D12_RESOURCE_STATES was = s.state;
    Surfaces::Get().Transition(s, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.Transition(g.cbt_src.res, g.cbt_src.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    passes::BlitDesc b;
    b.dst = g.cbt_src.res;
    b.dst_rtv = g.cbt_src.rtv;
    b.rtv_format = g.cbt_src.format;
    b.src_srv = s.srv;
    b.width = uint32_t(sd.Width);
    b.height = sd.Height;
    b.mode = passes::BlitMode::kCopy;
    b.exp_scale = exp_scale;
    b.source_7e3 = source_7e3;
    b.source_fixed16 = source_fixed16;
    const bool ok = passes::Blit(dev, b);
    dev.Transition(g.cbt_src.res, g.cbt_src.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Surfaces::Get().Transition(s, was);
    Surfaces::Get().ForgetBoundTargets(); // (the blit set its own target on the list)
    if (!ok)
    {
      return;
    }
    g.cbt_frame = frame;
    g.cbt_ready = false;
    static uint32_t s_said = 0;
    if (s_said < 2)
    {
      ++s_said;
      REXLOG_INFO("pdz_pt_full: the picture before Rare's see-through layers copied from the scene's own surface {:08X} {}x{} through its "
                  "resolve (x {:.3f}, 7e3 {}, fixed16 {})",
                  s.guest, uint32_t(sd.Width), sd.Height, exp_scale, source_7e3, source_fixed16);
    }
  }
  void BeforeSeeThrough(NativeDevice &dev, HostSurface &s)
  {
    const uint64_t frame = dev.frame_index();
    if (!pt::BeforeSeeThroughWanted() || !g.rr || g.cbt_frame == frame || !s.resource || s.depth || s.uav_7e3 || s.host_width < 1000 ||
        s.host_height < 500)
    {
      return;
    }
    const D3D12_RESOURCE_DESC sd = s.resource->GetDesc();
    if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || !Make(dev, g.cbt_src, sd.Format, uint32_t(sd.Width), sd.Height, false, "pdz_dlss before see-through"))
    {
      return;
    }
    const D3D12_RESOURCE_STATES was = s.state;
    Surfaces::Get().Transition(s, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.cbt_src.res, g.cbt_src.state, D3D12_RESOURCE_STATE_COPY_DEST);
    dev.list()->CopyResource(g.cbt_src.res, s.resource);
    dev.Transition(g.cbt_src.res, g.cbt_src.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Surfaces::Get().Transition(s, was);
    g.cbt_frame = frame;
    g.cbt_ready = false;
    static uint32_t s_said = 0;
    if (s_said < 2)
    {
      ++s_said;
      REXLOG_INFO("pdz_pt_full: the picture before Rare's see-through layers copied: surface {:08X} {}x{} format {} (view {}, colour format {})",
                  s.guest, uint32_t(sd.Width), sd.Height, uint32_t(sd.Format), uint32_t(s.view_format), s.color_format);
    }
  }

  void BeforeVisionPass(NativeDevice &dev, const shadow::DrawRecord &r)
  {
    const uint64_t frame = dev.frame_index();
    g.vision_frame = frame;
    if (!pt::FullOn() || !REXCVAR_GET(pdz_pt_refl_vision_Sat05Dec))
    {
      return;
    }
    const FetchDecoded fd = DecodeFetch(r.fetch_be);
    const bool scene = g.scene_base != 0 && fd.base_address == g.scene_base;
    static uint32_t said = 0;
    if (said < 4 && (frame % 600 == 0 || said == 0))
    {
      ++said;
      REXLOG_INFO("pdz_pt_full: Rare's vision filter reads a {}x{} picture at {:08X}; the scene's picture is at {:08X}: the traced reflections {}",
                  fd.width, fd.height, fd.base_address, g.scene_base,
                  scene ? "go in before the filter" : "are NOT put in before it (not the scene's picture): they stay untinted");
    }
    if (scene)
    {
      BeforeScenePost(dev, r);
    }
  }

  // (Sat 5 Dec, testing) the frame's picture passes in order, said when the order changes
  bool InsetBegin(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be, float vx, float vy, float vw,
                  float vh)
  {
    if (g_inset || !pt::InsetOn() || !ps_constants_be)
    {
      return false;
    }
    const uint64_t frame = dev.frame_index();
    ++g_inset_n.tried;
    const bool said = g_inset_n.tried % 600 == 1;
    const auto report = [&](const char *what) {
      if (said)
      {
        REXLOG_INFO("pdz_pt_full: the inset view: {} of {} inset light passes traced (refused: main view not traced {}, no source {}, no "
                    "scene {}, no light {}); light draws after it ended that kept Rare's light {}; its reflections put in {} (not {}; also into Rare's surface {}); top levels "
                    "built {}; this one: {}, rect {} {} {}x{}",
                    g_inset_n.traced, g_inset_n.tried, g_inset_n.main_not_traced, g_inset_n.no_source, g_inset_n.no_scene, g_inset_n.no_light,
                    g_inset_n.fallback, g_inset_n.reflected, g_inset_n.not_reflected, g_inset_n.into_surface,
                    fxrt::InsetBuilds(), what, g_crop.x, g_crop.y, g_crop.w, g_crop.h);
      }
    };
    if (g.src_frame != frame || !g.nrm.res || !g.pf_out || !g.pf_out->res || g.pf_frame != frame)
    {
      ++g_inset_n.main_not_traced;
      report("refused, the main view was not traced this frame");
      return false;
    }
    const FetchDecoded fn = DecodeFetch(r.fetch_be);
    if (!fn.width || !fn.height)
    {
      ++g_inset_n.no_source;
      return false;
    }
    // the inset's rect in the host's pixels: Rare's viewport times the host size of Rare's own normals picture (the one it
    // is cut from) over Rare's size (not the main view's fine-normals copy, which may be at another scale)
    HostTexture *nm = Textures::Get().FindMirror(fn);
    HostTexture *dm = Textures::Get().FindMirror(DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes));
    if (!nm || !dm || !nm->resource || !dm->resource)
    {
      ++g_inset_n.no_source;
      return false;
    }
    const D3D12_RESOURCE_DESC nd = nm->resource->GetDesc(), dd = dm->resource->GetDesc();
    if (nd.Width != dd.Width || nd.Height != dd.Height)
    {
      ++g_inset_n.no_source;
      report("refused, its depth and normals are of different sizes");
      return false;
    }
    const uint32_t nw = uint32_t(nd.Width), nh = nd.Height;
    const float sx = float(nw) / float(fn.width), sy = float(nh) / float(fn.height);
    const uint32_t x0 = uint32_t(std::max(0.0f, std::floor(vx * sx))), y0 = uint32_t(std::max(0.0f, std::floor(vy * sy)));
    const uint32_t cw = std::min(uint32_t(std::lround(vw * sx)), nw - std::min(x0, nw));
    const uint32_t ch = std::min(uint32_t(std::lround(vh * sy)), nh - std::min(y0, nh));
    if (said)
    {
      REXLOG_INFO("pdz_pt_full: the inset view's sizes: Rare's normals {}x{} (host {}x{}), depth host {}x{}; the main view's copies: normals "
                  "{}x{} (fine {}), depth {}x{}, light {}x{}; the main view's picture pass (reflections, Ray Reconstruction) {} this frame",
                  fn.width, fn.height, nw, nh, uint32_t(dd.Width), dd.Height, g.nrm.w, g.nrm.h, g.nrm_fine ? 1 : 0, g.dep.w, g.dep.h,
                  g.pf_out->w, g.pf_out->h, g.post_frame == frame ? "ALREADY RAN" : "not yet run");
    }
    if (cw < 16 || ch < 16)
    {
      ++g_inset_n.no_source;
      return false;
    }
    // the inset's light pass draws into a picture of the size of Rare's own (it may be larger than the main view's light)
    const uint32_t full_w = nw, full_h = nh;
    const DXGI_FORMAT full_format = g.pf_out->format;
    const pt::ViewMatrix v = pt::ViewMatrixFor(r.sequence);
    std::swap(g, g_inset_state);
    g_inset = true;
    g_crop = {true, x0, y0, cw, ch};
    g_inset_guest[0] = vx;
    g_inset_guest[1] = vy;
    g_inset_guest[2] = vw;
    g_inset_guest[3] = vh;
    pt::BeginInset(dev);
    if (!v.have || !fxrt::BeginInsetView(dev, v))
    {
      ++g_inset_n.no_scene;
      report("refused, no top level for it");
      InsetEnd(dev);
      return false;
    }
    BeforeAmbientDraw(dev, r, ps_hash, ps_constants_be);
    const bool lit = g.pf_out && g.pf_out->res && g.pf_frame == frame && g.pf_out->w == cw && g.pf_out->h == ch;
    if (!lit || !Make(dev, g_inset_full, full_format, full_w, full_h, false, "pdz_pt_full the inset's light") || x0 + cw > full_w ||
        y0 + ch > full_h)
    {
      ++g_inset_n.no_light;
      report(lit ? "refused, its light picture was not made" : "refused, its light was not traced");
      InsetEnd(dev);
      return false;
    }
    dev.Transition(g.pf_out->res, g.pf_out->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g_inset_full.res, g_inset_full.state, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = g_inset_full.res;
    from.pResource = g.pf_out->res;
    to.Type = from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX box{0, 0, 0, cw, ch, 1};
    dev.list()->CopyTextureRegion(&to, x0, y0, 0, &from, &box);
    dev.Transition(g_inset_full.res, g_inset_full.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    g_inset_full_frame = frame;
    ++g_inset_n.traced;
    report("TRACED");
    return true;
  }
  bool InsetActive() { return g_inset; }
  const HostSurface *InsetTargetForLog()
  {
    NativeDevice *dev = NativeDevice::Existing();
    return dev && g_inset_target_frame == dev->frame_index() ? g_inset_target : nullptr;
  }
  void InsetNoteScene(NativeDevice &dev, const HostSurface *s)
  {
    g_inset_scene = s;
    g_inset_scene_frame = dev.frame_index();
  }
  void InsetNoteTarget(NativeDevice &dev, HostSurface *s)
  {
    if (g_inset && s)
    {
      g_inset_target = s;
      g_inset_target_frame = dev.frame_index();
    }
  }
  // (Sat 5 Dec, night, stage 2) the inset's traced reflections into its rect of Rare's scene picture, when its light pass is
  // over (the main view's picture pass, its reflections and Ray Reconstruction, ran before the inset was drawn)
  // (stage 2) when its light pass is over: its traced reflections go into its picture where Rare copies that picture out
  // of its surface (OnColourResolve), as the main view's go into the picture its picture pass reads
  void InsetComposite(NativeDevice &dev)
  {
    if (!g_inset || g_inset_full_frame != dev.frame_index())
    {
      return;
    }
    g_inset_pending = {dev.frame_index(), g_inset_guest[0], g_inset_guest[1], g_inset_guest[2], g_inset_guest[3], g_crop};
  }
  void OnColourResolve(NativeDevice &dev, HostSurface &src, HostTexture &dst, int32_t sx, int32_t sy, int32_t w, int32_t h, int32_t dst_x,
                       int32_t dst_y, float dst_scale, bool plain)
  {
    const uint64_t frame = dev.frame_index();
    {
      // (Sun 6 Dec) a traced letterboxed frame (pdz_pt_letterbox_Sun06Dec)
      float vp[4];
      fxrt::ViewportUv(vp);
      if (LetterboxLogFrame(dev))
      {
        static uint32_t s_rl = 0;
        if (s_rl++ < 40)
        {
          REXLOG_INFO("pdz_pt_full: a colour copy in a letterboxed frame: surface {:08X} {}x{} area {} {} {}x{} into texture at {} {} scale {:.1f} (rtv {}), "
                      "traced this frame {}", src.guest, src.width, src.height, sx, sy, w, h, dst_x, dst_y, dst_scale, dst.rtv.ptr ? "yes" : "no",
                      g.pf_frame == frame);
        }
      }
      // Rare's copy of the part between the bars, the whole width (its finished picture): the rest of that texture is never
      // written while the bars are there, so what it held while they slid in stays: black, as on Rare's own frames
      const float ph = float(src.height);
      if (SmallUv(vp) && g.pf_frame == frame && !g_inset && pt::LogOn())
      {
        static uint32_t s_sc = 0;
        if (w >= 600 && s_sc++ < 60)
        {
          const D3D12_RESOURCE_DESC dd = dst.resource ? dst.resource->GetDesc() : D3D12_RESOURCE_DESC{};
          REXLOG_INFO("pdz_pt_full: a colour copy while Rare's view is small: surface {:08X} {}x{} area {} {} {}x{} into {}x{} at {} {} scale {:.2f} (guest {:08X}, target {}), view {:.4f} {:.4f} "
                      "{:.4f} {:.4f}, frame {}", src.guest, src.width, src.height, sx, sy, w, h, uint32_t(dd.Width), dd.Height, dst_x, dst_y, dst_scale, uint32_t(reinterpret_cast<uintptr_t>(&dst)), dst.rtv.ptr ? "yes" : "no", vp[0], vp[1], vp[2], vp[3], frame);
        }
      }
      // (Sat 19 Dec night, item C) Rare's copy of its small view alone (or of the whole surface it is in): nothing of the last
      // pictures may stay round it
      if (SmallUv(vp) && pt::SmallViewOn() && g.pf_frame == frame && !g_inset && dst.resource && dst.rtv.ptr && fxrt::IsViewportBase(src.width, src.height))
      {
        const D3D12_RESOURCE_DESC dd = dst.resource->GetDesc();
        const float pw = float(src.width);
        const bool alone = std::fabs(float(sx) - vp[0] * pw) < 2.5f && std::fabs(float(sy) - vp[1] * ph) < 2.5f && std::fabs(float(w) - vp[2] * pw) < 4.5f &&
                           std::fabs(float(h) - vp[3] * ph) < 4.5f && dst_x == sx && dst_y == sy;
        // (Rare's copies are rounded up to 8 rows and 32 columns: from the corner to past the view's far edge)
        const bool whole = sx == 0 && sy == 0 && float(w) >= (vp[0] + vp[2]) * pw - 1.0f && float(h) >= (vp[1] + vp[3]) * ph - 1.0f && dst_x == 0 && dst_y == 0;
        D3D12_RECT off[4];
        const LONG fw = LONG(std::min<uint64_t>(dd.Width, uint64_t(std::lround(pw * dst_scale)))), fh = LONG(std::min<uint32_t>(dd.Height, uint32_t(std::lround(ph * dst_scale))));
        if (const UINT n = alone || whole ? OffViewRects(vp, fw, fh, off) : 0u)
        {
          Textures::Get().Transition(dst, D3D12_RESOURCE_STATE_RENDER_TARGET);
          const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
          dev.list()->ClearRenderTargetView(dst.rtv, black, n, off);
        }
      }
      else if (pt::LetterboxOn() && (vp[1] > 0.0f || vp[3] < 1.0f) && g.pf_frame == frame && !g_inset && dst.resource && dst.rtv.ptr && sx == 0 &&
          dst_x == 0 && uint32_t(w) == src.width && fxrt::IsViewportBase(src.width, src.height) && std::fabs(float(sy) - vp[1] * ph) < 1.5f &&
          std::fabs(float(h) - vp[3] * ph) < 1.5f)
      {
        const D3D12_RESOURCE_DESC dd = dst.resource->GetDesc();
        const LONG ww = LONG(std::min<uint64_t>(dd.Width, uint64_t(std::lround(float(w) * dst_scale))));
        const LONG hh = LONG(dd.Height);
        const LONG y0 = std::clamp<LONG>(LONG(dst_y), 0, hh);
        const LONG y1 = std::clamp<LONG>(LONG(dst_y) + LONG(std::lround(float(h) * dst_scale)), y0, hh);
        D3D12_RECT bars[2];
        UINT n = 0;
        if (ww > 0 && y0 > 0)
        {
          bars[n++] = D3D12_RECT{0, 0, ww, y0};
        }
        if (ww > 0 && y1 < hh)
        {
          bars[n++] = D3D12_RECT{0, y1, ww, hh};
        }
        if (n)
        {
          Textures::Get().Transition(dst, D3D12_RESOURCE_STATE_RENDER_TARGET);
          const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
          dev.list()->ClearRenderTargetView(dst.rtv, black, n, bars);
          static uint32_t s_said = 0;
          if (pt::LogOn() && s_said++ % 300 == 0)
          {
            REXLOG_INFO("pdz_pt_full: letterbox bars cleared in Rare's copy of the part between them: area {} {}x{} into {}x{} at row {}, rows 0-{} and {}-{}",
                        sy, w, h, ww, hh, dst_y, y0, y1, hh);
          }
        }
      }
      // (Tue 22 Dec, T4 gold, D2, testing only: pdz_test_letterbox_dirty_Tue22Dec 100 to 102) which of Rare's copies fills the bars on the
      // screen? While the value stands, the top and bottom tenth of what a copy wrote into is painted after it, every frame: 100 = copies
      // from the scene's own surfaces (narrower than 1280) magenta, 101 = copies from a surface 1280 wide or wider (the frame the game
      // shows) cyan, 102 = both. The first copies of each kind are listed once per value.
      if (const int32_t dv = pt::LetterboxDirtyTest(); dv >= 100 && dv <= 102 && !g_inset && dst.resource && dst.rtv.ptr && src.width >= 1024)
      {
        static int32_t s_dv = 0;
        static uint32_t s_listed = 0;
        if (dv != s_dv)
        {
          s_dv = dv;
          s_listed = 0;
        }
        const bool wide = src.width >= 1280, paint = dv == 102 || (dv == 101) == wide;
        const D3D12_RESOURCE_DESC dd = dst.resource->GetDesc();
        const LONG ww = LONG(dd.Width), hh = LONG(dd.Height), bar = hh / 10;
        if (paint && ww > 0 && bar > 0 && uint32_t(w) == src.width && h * 10 >= int32_t(src.height) * 6)
        {
          const D3D12_RECT bars[2] = {{0, 0, ww, bar}, {0, hh - bar, ww, hh}};
          const float magenta[4] = {1.0f, 0.0f, 1.0f, 1.0f}, cyan[4] = {0.0f, 1.0f, 1.0f, 1.0f};
          Textures::Get().Transition(dst, D3D12_RESOURCE_STATE_RENDER_TARGET);
          dev.list()->ClearRenderTargetView(dst.rtv, wide ? cyan : magenta, 2, bars);
        }
        if (s_listed < 24)
        {
          ++s_listed;
          REXLOG_INFO("pdz_pt_full: BARS TEST {}: copy from surface {:08X} {}x{} area {} {} {}x{} into texture {} {}x{} at {} {} scale {:.1f} (other sizes of it: {}), "
                      "path tracing {} this frame: {}", dv, src.guest, src.width, src.height, sx, sy, w, h, static_cast<const void *>(dst.resource), ww, hh, dst_x, dst_y,
                      dst_scale, dst.versions ? "yes" : "no", g.pf_frame == frame ? "on" : "off", paint ? (wide ? "painted cyan" : "painted magenta") : "not painted");
        }
      }
      // (Tue 22 Dec, T4 gold, D2: pdz_pt_letterbox_copy_bars_Tue22Dec) EVERY copy of a band of the main picture with bars above and
      // below it (the whole width, equal room on both sides: a letterboxed picture, not a half of a split screen and not Rare's
      // shrunken view): the rows of the texture outside the band are black, traced frame or not. Rare's copy is rounded out by up
      // to 10 rows, so the rule above stopped matching once the bars had settled, and a frame drawn with path tracing switched off
      // never had it: what was copied there last (the owner's CamSpy picture, mark 596) stayed in the bars.
      if ((pt::LetterboxCopyBarsOn() || pt::LetterboxDirtyTest() != 0) && !g_inset && dst.resource && dst.rtv.ptr && sx == 0 && dst_x == 0 && src.width >= 1024 && uint32_t(w) == src.width &&
          sy >= 4 && sy + h + 4 <= int32_t(src.height) && float(h) > 0.6f * ph && std::abs((int32_t(src.height) - sy - h) - sy) <= 16 &&
          std::fabs(float(dst_y) - float(sy) * dst_scale) < 0.5f * dst_scale + 0.5f)
      {
        const D3D12_RESOURCE_DESC dd = dst.resource->GetDesc();
        const LONG ww = LONG(dd.Width), hh = LONG(dd.Height);
        const LONG y0 = std::clamp<LONG>(LONG(dst_y), 0, hh);
        const LONG y1 = std::clamp<LONG>(LONG(dst_y) + LONG(std::lround(float(h) * dst_scale)), y0, hh);
        D3D12_RECT bars[2];
        UINT n = 0;
        if (ww > 0 && y0 > 0)
        {
          bars[n++] = D3D12_RECT{0, 0, ww, y0};
        }
        if (ww > 0 && y1 < hh)
        {
          bars[n++] = D3D12_RECT{0, y1, ww, hh};
        }
        if (n)
        {
          // (testing: pdz_test_letterbox_dirty_Tue22Dec) one frame's bars magenta instead
          static int32_t s_dirty_seen = 0;
          static uint64_t s_dirty_frame = ~0ull;
          if (const int32_t dv = pt::LetterboxDirtyTest(); dv != s_dirty_seen)
          {
            s_dirty_seen = dv;
            s_dirty_frame = dv != 0 ? frame : ~0ull;
          }
          const bool dirty = s_dirty_frame == frame, rule = pt::LetterboxCopyBarsOn(); // (the test paints with the rule off too: what stays then)
          if (dirty || rule)
          {
            Textures::Get().Transition(dst, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f}, magenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
            dev.list()->ClearRenderTargetView(dst.rtv, dirty ? magenta : black, n, bars);
          }
          static uint64_t s_last = ~0ull;
          static uint32_t s_runs = 0;
          const bool first = s_last == ~0ull || frame - s_last > 120; // (a new letterboxed stretch: one line, in every log)
          s_last = frame;
          if (first || dirty)
          {
            ++s_runs;
            REXLOG_INFO("pdz_pt_full: letterboxed picture: the bars of Rare's band copies {} (stretch {}; path tracing {} this frame): area {} {}x{} of "
                        "{}x{} into {}x{} at row {} scale {:.1f}, rows 0-{} and {}-{}{}", rule ? "are kept black" : "are LEFT ALONE (the rule is off)", s_runs, g.pf_frame == frame ? "on" : "off", sy, w, h, src.width, src.height,
                        ww, hh, dst_y, dst_scale, y0, y1, hh, dirty ? " | TEST: painted magenta this frame" : "");
          }
        }
      }
    }
    if (g_inset || g_inset_pending.frame != frame || !dst.resource)
    {
      return;
    }
    const InsetPending &q = g_inset_pending;
    const bool inside = float(sx) <= q.vx + 0.5f && float(sy) <= q.vy + 0.5f && q.vx + q.vw <= float(sx + w) + 0.5f && q.vy + q.vh <= float(sy + h) + 0.5f;
    const D3D12_RESOURCE_DESC dd = dst.resource->GetDesc();
    const uint32_t x0 = uint32_t(std::max(0L, long(dst_x) + std::lround((q.vx - float(sx)) * dst_scale)));
    const uint32_t y0 = uint32_t(std::max(0L, long(dst_y) + std::lround((q.vy - float(sy)) * dst_scale)));
    // only Rare's copy of the inset's own picture: the surface its first draw after the light pass draws into, at its scale
    const bool same = g_inset_scene_frame == frame && g_inset_scene == &src && std::fabs(dst_scale - src.scale) < 0.01f &&
                      std::lround(q.vw * dst_scale) == long(q.crop.w) && std::lround(q.vh * dst_scale) == long(q.crop.h);
    const bool fits = same && inside && x0 + q.crop.w <= dd.Width && y0 + q.crop.h <= dd.Height;
    static uint32_t s_said = 0;
    if (pt::LogOn() && s_said < 16)
    {
      ++s_said;
      REXLOG_INFO("pdz_pt_full: a resolve after the inset's light pass: from {}x{} area {} {} {}x{} into {}x{} at {} {} (scale {:.2f}): {}", src.host_width,
                  src.host_height, sx, sy, w, h, uint32_t(dd.Width), dd.Height, dst_x, dst_y, dst_scale,
                  fits ? "the inset is in it" : inside && !same ? "another surface or scale" : inside ? "the inset is in it but does not fit" : "not the inset");
    }
    if (!fits)
    {
      return;
    }
    g_inset_pending.frame = ~0ull;
    std::swap(g, g_inset_state);
    g_inset = true;
    const Crop keep = g_crop;
    g_crop = {true, x0, y0, q.crop.w, q.crop.h};
    State &m = g_inset_state; // (the main view's, while the inset's is in g)
    const bool refl = g.pr_out && g.pr_out->res && g.pr_frame == frame && pt::Full().reflections && g.pr_out->w == q.crop.w &&
                      g.pr_out->h == q.crop.h;
    const bool made = refl && CopyMirror(dev, dst, g.scene, "pdz_pt_full the inset's scene") &&
                      Make(dev, m.inset_pic, dst.resource_format, q.crop.w, q.crop.h, true, "pdz_pt_full the inset's picture");
    bool ok = false;
    if (made)
    {
      const pt::FullSettings s = pt::Full();
      for (Tex *x : {&g.scene, &g.dep, &g.nrm, g.pr_out, g.pf_out, &g.pr_share})
      {
        if (x && x->res)
        {
          dev.Transition(x->res, x->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
      }
      float k[64] = {};
      PtConstants(k, q.crop.w, q.crop.h, false);
      k[42] = 0.0f; // (no final depth of its own)
      k[44] = float(s.view);
      pt::Fog(k + 45);
      k[41] = 0.0f;
      k[43] = REXCVAR_GET(pdz_pt_full_one_surface_Fri04Dec) && g.pr_share.res ? (pt::FogShareOn() ? 2.0f : 1.0f) + (pt::ShareCapOn() ? 4.0f : 0.0f) : 0.0f;
      dev.GpuMark(GpuPass::kPfInset);
      dev.Transition(m.inset_pic.res, m.inset_pic.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[8] = {g.dep.srv, g.nrm.srv, g.scene.srv, g.null_srv, g.pr_out->srv,
                                                   g.pf_out && g.pf_out->res ? g.pf_out->srv : g.null_srv, g.null_srv,
                                                   g.pr_share.res ? g.pr_share.srv : g.null_srv};
      ok = fxrt::Trace(dev, fxrt::Pass::kPfComposite, dst.resource_format, m.inset_pic.rtv, q.crop.w, q.crop.h,
                       D3D12_RECT{0, 0, LONG(q.crop.w), LONG(q.crop.h)}, k, srvs, 8);
      if (ok)
      {
        dev.Transition(m.inset_pic.res, m.inset_pic.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Textures::Get().Transition(dst, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = dst.resource;
        from.pResource = m.inset_pic.res;
        to.Type = from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX all{0, 0, 0, q.crop.w, q.crop.h, 1};
        dev.list()->CopyTextureRegion(&to, x0, y0, 0, &from, &all);
        // and into Rare's surface itself: a later copy of the same area (Rare copies it again after its effects) keeps it
        const uint32_t sx0 = uint32_t(std::max(0L, std::lround(q.vx * src.scale))), sy0 = uint32_t(std::max(0L, std::lround(q.vy * src.scale)));
        // (not where the copy changes the colours: a scale or a red / blue swap would be applied twice by the next copy)
        if (plain && src.resource && src.resource_format == dst.resource_format && sx0 + q.crop.w <= src.host_width &&
            sy0 + q.crop.h <= src.host_height)
        {
          Surfaces::Get().Transition(src, D3D12_RESOURCE_STATE_COPY_DEST);
          to.pResource = src.resource;
          dev.list()->CopyTextureRegion(&to, sx0, sy0, 0, &from, &all);
          ++g_inset_n.into_surface;
        }
      }
      dev.GpuMark(GpuPass::kOtherDraw);
      Surfaces::Get().ForgetBoundTargets();
    }
    ++(ok ? g_inset_n.reflected : g_inset_n.not_reflected);
    g_crop = keep;
    g_inset = false;
    std::swap(g, g_inset_state);
  }
  void NoteInsetFallback(NativeDevice &dev)
  {
    g_inset_n.fallback += g_inset_full_frame == dev.frame_index() ? 1u : 0u;
  }
  void InsetEnd(NativeDevice &dev)
  {
    (void)dev;
    if (!g_inset)
    {
      return;
    }
    std::swap(g, g_inset_state);
    g_inset = false;
    g_crop.on = false;
    pt::EndInset();
    fxrt::EndInsetView();
  }
  void NoteInsetPass(NativeDevice &dev, const shadow::DrawRecord &r, float vx, float vy, float vw, float vh)
  {
    static uint32_t s_said = 0;
    static std::vector<uint64_t> s_sizes;
    const uint64_t size = (uint64_t(uint32_t(vw)) << 32) | (uint64_t(uint32_t(vh)) << 16) | uint64_t(uint32_t(vy) & 0xFFFFu);
    const bool fresh = s_sizes.size() < 32 && std::find(s_sizes.begin(), s_sizes.end(), size) == s_sizes.end();
    if (fresh)
    {
      s_sizes.push_back(size);
    }
    if (s_said++ % 600 != 0 && !fresh)
    {
      return;
    }
    const FetchDecoded f0 = DecodeFetch(r.fetch_be), f2 = DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes);
    static uint32_t s_main_n = 0, s_main_d = 0;
    REXLOG_INFO("pdz_pt_full: the inset's light pass: viewport {:.0f} {:.0f} {:.0f}x{:.0f}; its normals {:08X} {}x{}, depth {:08X} {}x{}; the main "
                "view's (this frame: {}) normals {:08X}, depth {:08X}; draw {} of the frame",
                vx, vy, vw, vh, f0.base_address, f0.width, f0.height, f2.base_address, f2.width, f2.height,
                g.src_frame == dev.frame_index() ? "ALREADY traced" : "not yet traced", g.main_n_addr, g.main_d_addr, r.sequence);
    (void)s_main_n;
    (void)s_main_d;
  }
  void NotePicturePass(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash)
  {
    if (!REXCVAR_GET(pdz_pt_full_post_log_Sat05Dec))
    {
      return;
    }
    static uint64_t frame_was = ~0ull, seq = 0, seq_was = 0;
    static std::string line;
    static uint32_t said = 0;
    if (dev.frame_index() != frame_was)
    {
      if (seq != seq_was && said < 24)
      {
        ++said;
        REXLOG_INFO("pdz_pt_full: picture passes of frame {}: {}", frame_was, line);
      }
      seq_was = seq;
      seq = 0;
      line.clear();
      frame_was = dev.frame_index();
    }
    const FetchDecoded fd = DecodeFetch(r.fetch_be);
    seq = seq * 1099511628211ull + ps_hash + fd.width;
    if (line.size() < 1200)
    {
      line += fmt::format("[{:016X} reads {}x{} @{:08X}{}] ", ps_hash, fd.width, fd.height, fd.base_address,
                          g.post_frame == dev.frame_index() ? "" : " (reflections not yet in)");
    }
  }

  void BeforeScenePost(NativeDevice &dev, const shadow::DrawRecord &r)
  {
    InsetEnd(dev);
    const FetchDecoded fd = DecodeFetch(r.fetch_be);
    if (fd.width < 1000 || fd.height < 500)
    {
      return;
    }
    SetSceneScale(0); // the picture passes and everything after them: full size
    g.jit_on = false;
    const uint64_t frame = dev.frame_index();
    const bool refl = g.pr_out && g.pr_out->res && g.pr_frame == frame && pt::Full().reflections;
    const bool rr = g.rr && g.pf_frame == frame;
    if (!pt::FullOn() || !g.dep.res || g.src_frame != frame || (!refl && !rr))
    {
      return;
    }
    HostTexture *t = Textures::Get().FindMirror(fd);
    if (!t || !t->resource || !t->rtv.ptr || (g.post_frame == frame && g.post_tex == t->resource))
    {
      return;
    }
    const D3D12_RESOURCE_DESC td = t->resource->GetDesc();
    const uint32_t w = uint32_t(td.Width), h = td.Height;
    if (g.post_frame == frame || !CopyMirror(dev, *t, g.scene, "pdz_pt_full scene"))
    {
      return; // once a frame
    }
    g.post_frame = frame;
    g.post_tex = t->resource;
    if (g.vision_frame != frame)
    {
      g.scene_base = fd.base_address; // where Rare keeps the scene's picture (a frame without a vision filter)
      g.scene_note_ok = ColourResolveOf(g.scene_base, g.scene_note) && g.scene_note.src_guest != 0;
    }
    const pt::FullSettings s = pt::Full();
    const bool have_fin = g.fin.res && g.fin_frame == frame;
    const bool have_glass = g.pr_glass.res && g.pr_glass_frame == frame;
    // (Mon 7 Dec) the picture before Rare's see-through layers: the same size as this scene buffer; its 8-bit surface is read as
    // a texture (0..1, as Rare's resolve gives it into this buffer) and written in this buffer's format by the reflections' pass
    const bool cbt = refl && g.cbt_frame == frame && g.cbt_src.res && g.cbt_src.w == w && g.cbt_src.h == h;
    g.cbt_ready = false;
    if (cbt && pt::RrParticlesOn() && g.scene.res && g.scene.w == w && g.scene.h == h && g.post_frame == frame && g.cbt_src.format == g.scene.format &&
        Make(dev, g.cbt_after, g.scene.format, w, h, false, "pdz_dlss after see-through (raster)"))
    {
      dev.Transition(g.scene.res, g.scene.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      dev.Transition(g.cbt_after.res, g.cbt_after.state, D3D12_RESOURCE_STATE_COPY_DEST);
      dev.list()->CopyResource(g.cbt_after.res, g.scene.res);
      dev.Transition(g.cbt_after.res, g.cbt_after.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      g.cbt_after_frame = frame;
    }
    {
      static uint32_t s_said = 0;
      if (g.cbt_frame == frame && !cbt && s_said < 4)
      {
        ++s_said;
        REXLOG_INFO("pdz_pt_full: the picture before see-through NOT given: copied {}x{} format {}, scene buffer {}x{} format {}", g.cbt_src.w,
                    g.cbt_src.h, uint32_t(g.cbt_src.format), w, h, uint32_t(t->resource_format));
      }
    }
    if (!refl)
    {
      dev.Transition(g.scene.res, g.scene.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      RayReconstruct(dev, *t, fd);
      dev.GpuMark(GpuPass::kOtherDraw);
      Surfaces::Get().ForgetBoundTargets();
      return;
    }
    for (Tex *x : {&g.scene, &g.dep, &g.nrm, &g.fin, g.pr_out, g.pf_out, have_glass ? &g.pr_glass : nullptr, &g.pr_share})
    {
      if (x && x->res)
      {
        dev.Transition(x->res, x->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
    }
    float k[64] = {};
    PtConstants(k, w, h, false);
    k[42] = have_fin ? 1.0f : 0.0f;
    k[44] = float(s.view);
    pt::Fog(k + 45); // rimc.yz: Rare's fog (the reflection fades into it like the surface under it)
    dev.GpuMark(GpuPass::kPfComposite);
    Textures::Get().Transition(*t, D3D12_RESOURCE_STATE_RENDER_TARGET);
    k[41] = have_glass ? 1.0f : 0.0f; // cg.y
    k[43] = REXCVAR_GET(pdz_pt_full_one_surface_Fri04Dec) && g.pr_share.res ? (pt::FogShareOn() ? 2.0f : 1.0f) + (pt::ShareCapOn() ? 4.0f : 0.0f) : 0.0f; // cg.w
    const D3D12_CPU_DESCRIPTOR_HANDLE srvs[8] = {g.dep.srv, g.nrm.srv, g.scene.srv, have_fin ? g.fin.srv : g.null_srv, g.pr_out->srv,
                                                 g.pf_out && g.pf_out->res ? g.pf_out->srv : g.null_srv, have_glass ? g.pr_glass.srv : g.null_srv, g.pr_share.res ? g.pr_share.srv : g.null_srv};
    // (Sun 6 Dec) a letterboxed picture: only between the bars (Rare's bars stay black; the reflections' history holds old
    // lines there from the bars sliding in)
    D3D12_RECT part{0, 0, LONG(w), LONG(h)};
    {
      float vp[4];
      fxrt::ViewportUv(vp);
      if (vp[1] > 0.0f || vp[3] < 1.0f)
      {
        part.top = std::clamp<LONG>(LONG(std::ceil(vp[1] * float(h))), 0, LONG(h));
        part.bottom = std::clamp<LONG>(LONG(std::floor((vp[1] + vp[3]) * float(h))), part.top, LONG(h));
      }
      if (SmallUv(vp))
      {
        part.left = std::clamp<LONG>(LONG(std::ceil(vp[0] * float(w))), 0, LONG(w));
        part.right = std::clamp<LONG>(LONG(std::floor((vp[0] + vp[2]) * float(w))), part.left, LONG(w));
      }
    }
    const bool ok = part.bottom > part.top &&
                    fxrt::Trace(dev, fxrt::Pass::kPfComposite, t->resource_format, t->rtv, w, h, part, k, srvs, 8);
    static uint32_t s_said = 0;
    if (s_said < 2)
    {
      ++s_said;
      REXLOG_INFO("pdz_pt_full: reflections into Rare's scene buffer {:08X} {}x{} format {} before draw {} (caller {:08X}): {}, final depth {}, display "
                  "exponent {:.3f}",
                  fd.base_address, w, h, uint32_t(t->resource_format), r.sequence, r.caller, ok ? "drawn" : "FAILED", have_fin, DisplayExponent());
    }
    // (Mon 7 Dec) the same reflections over the picture as it was before Rare's see-through layers
    if (rr && ok && cbt && Make(dev, g.cbt, t->resource_format, w, h, true, "pdz_dlss before see-through, reflections"))
    {
      dev.Transition(g.cbt.res, g.cbt.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      const D3D12_CPU_DESCRIPTOR_HANDLE cs[8] = {srvs[0], srvs[1], g.cbt_src.srv, srvs[3], srvs[4], srvs[5], srvs[6], srvs[7]};
      g.cbt_ready = fxrt::Trace(dev, fxrt::Pass::kPfComposite, g.cbt.format, g.cbt.rtv, w, h, part, k, cs, 8);
      dev.Transition(g.cbt.res, g.cbt.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (rr)
    {
      RayReconstruct(dev, *t, fd);
    }
    dev.GpuMark(GpuPass::kOtherDraw);
    Surfaces::Get().ForgetBoundTargets();
  }

  // (Sun 6 Dec, testing) two frames, 120 after the first letterboxed frame Ray Reconstruction ran on: its draws after it are
  // logged (where the lines in the bars come from)
  bool LetterboxLogFrame(NativeDevice &dev)
  {
    if (!pt::LogOn())
    {
      return false;
    }
    const uint64_t frame = dev.frame_index();
    float vp[4];
    fxrt::ViewportUv(vp);
    static uint64_t s_first = ~0ull;
    if (g.rr_frame != frame || !(vp[1] > 0.0f || vp[3] < 1.0f))
    {
      return false;
    }
    if (s_first == ~0ull)
    {
      s_first = frame;
    }
    return frame == s_first + 120 || frame == s_first + 121;
  }

  // (part 5) one line whenever path tracing stops or starts again, and why; then one every 600 frames while it is off.
  void TraceWatch(NativeDevice &dev)
  {
    const uint64_t frame = dev.frame_index();
    if (g.watch_frame == frame)
    {
      return;
    }
    g.watch_frame = frame;
    const bool now = g.pf_frame == frame;
    if (now == g.watch_on && (now || (frame - g.watch_since) % 600 != 0))
    {
      return;
    }
    const uint64_t lasted = frame - g.watch_since;
    if (now != g.watch_on)
    {
      g.watch_since = frame;
    }
    if (now)
    {
      REXLOG_INFO("pdz_pt_full: tracing again at frame {} (it was off for {} frames)", frame, lasted);
    }
    else
    {
      REXLOG_INFO("pdz_pt_full: {} at frame {}: {}", g.watch_on ? "tracing STOPPED" : "still not tracing", frame,
                  g.why_frame == frame ? g.why : "the game drew no sun / ambient light for the main view (a menu, a loading screen, a film or split screen)");
    }
    g.watch_on = now;
  }

  void AfterSceneCopy(NativeDevice &dev, HostSurface *target)
  {
    if (pt::FullOn())
    {
      TraceWatch(dev);
    }
    if (!On())
    {
      if (g.any)
      {
        ReleaseAll(dev);
      }
      return;
    }
    const int32_t dbg = REXCVAR_GET(pdz_fx_debug_Tue01Dec);
    if (REXCVAR_GET(pdz_fx_log_Tue01Dec) && ++g.win >= 600)
    {
      REXLOG_INFO("pdz_fx: 600 copies: light passes {}, post passes {}, RT: reflections {}, RTAO {}, local-light traces {} | scene "
                  "{} geometries {} triangles | c0 {:.4f} {:.4f} {:.7f} {:.3f}, sun dir {:.3f} {:.3f} {:.3f}",
                  g.win_light, g.win_post, g.win_rt_ref, g.win_rtao, g.win_lights, fxrt::Geometries(), fxrt::Triangles(), g.c0[0],
                  g.c0[1], g.c0[2], g.c0[3], g.sun[0], g.sun[1], g.sun[2]);
      g.win = g.win_light = g.win_post = g.win_rt_ref = g.win_rtao = g.win_lights = 0;
    }
    const bool rt_ref = (REXCVAR_GET(pdz_fx_rt_reflections_Tue01Dec) || SgiOn()) && fxrt::Ready(dev);
    const bool ssr = REXCVAR_GET(pdz_fx_ssr_Tue01Dec) && !rt_ref;
    const int32_t pt_view = fxrt::Ready(dev) ? pt::DebugView() : 0; // (Wed 2 Dec)
    const bool keep_col = g.photo_state != 0; // (add-on) Rare's picture for the photo's glow and light classes
    // (Thu 3 Dec) full path tracing's reflections, made this frame
    const bool pf_ref = false; // (Fri 4 Dec) composited into Rare's scene buffer now (BeforeScenePost)
    if ((!ssr && !rt_ref && dbg == 0 && pt_view == 0 && !keep_col && !pf_ref) || !target || !target->resource || !target->view.ptr || target->depth ||
        !Init(dev))
    {
      return;
    }
    const uint64_t frame = dev.frame_index();
    if (!g.dep.res || g.src_frame == ~0ull || frame - g.src_frame > 2)
    {
      return;
    }
    const uint32_t w = target->host_width, h = target->host_height;
    ID3D12PipelineState *pso = Pso(dev, g.ps_post, 3, target->view_format);
    if (!pso || !Make(dev, g.col, target->resource_format, w, h, false, "pdz_fx colour"))
    {
      return;
    }
    dev.GpuMark(GpuPass::kFxPost);
    Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.col.res, g.col.state, D3D12_RESOURCE_STATE_COPY_DEST);
    dev.list()->CopyResource(g.col.res, target->resource);
    dev.Transition(g.col.res, g.col.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    g.col_frame = frame;
    if (!ssr && !rt_ref && dbg == 0 && pt_view == 0 && !pf_ref)
    {
      Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_RENDER_TARGET);
      dev.GpuMark(GpuPass::kOtherDraw);
      Surfaces::Get().ForgetBoundTargets();
      return; // only the copy (photo mode)
    }
    dev.Transition(g.dep.res, g.dep.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.Transition(g.nrm.res, g.nrm.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    const bool have_lp = g.lp.res && g.lp_frame == frame;
    if (have_lp)
    {
      dev.Transition(g.lp.res, g.lp.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Constants c{};
    c.size[0] = float(w);
    c.size[1] = float(h);
    c.size[2] = 1.0f / float(w);
    c.size[3] = 1.0f / float(h);
    SceneScale(c.scn, false);
    std::memcpy(c.c0, g.c0, sizeof(c.c0));
    std::memcpy(c.sun, g.sun, sizeof(c.sun));
    c.ssr[0] = float(REXCVAR_GET(pdz_fx_ssr_strength_Tue01Dec));
    c.ssr[1] = ssr ? 1.0f : 0.0f;
    c.ssr[2] = float(dbg);
    dev.ListStateChanged();
    if (pt_view != 0)
    {
      // (Wed 2 Dec) path tracing's debug views: one primary ray a pixel into the ray-traced scene
      const bool have_rt0 = g.rt0.res && g.rt0_frame == frame;
      const bool have_b = g.pt_full.res && g.pt_frame == frame;
      for (Tex *t : {&g.rt0, &g.pt_full})
      {
        if (t->res)
        {
          dev.Transition(t->res, t->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
      }
      float k[64] = {};
      PtConstants(k, w, h, false);
      k[28] = float(pt_view);
      dev.GpuMark(GpuPass::kFxRtTrace);
      // view 7: the bounce, or in photo mode the photo's own light
      const D3D12_CPU_DESCRIPTOR_HANDLE b7 = BounceSrv();
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[6] = {g.dep.srv, g.nrm.srv, g.col.srv, g.null_srv, b7.ptr ? b7 : (have_b ? g.pt_full.srv : g.null_srv),
                                                   have_rt0 ? g.rt0.srv : g.null_srv};
      fxrt::Trace(dev, fxrt::Pass::kPtDebug, target->view_format, target->view, w, h, D3D12_RECT{0, 0, LONG(w), LONG(h)}, k, srvs, 6);
    }
    else if (rt_ref && (dbg == 0 || dbg == 5 || dbg == 6 || dbg == 7))
    {
      // The 90s mirror: one ray a pixel on Rare's glossy surfaces, shaded by Rare's own picture where the hit is in it.
      const bool have_fin = g.fin.res && g.fin_frame == frame;
      if (have_fin)
      {
        dev.Transition(g.fin.res, g.fin.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      }
      float k[64] = {};
      std::memcpy(k, c.size, 16);
      std::memcpy(k + 4, g.c0, 16);
      std::memcpy(k + 8, g.sun, 16);
      std::memcpy(k + 12, g.c1, 16);
      std::memcpy(k + 16, g.c4, 16);
      std::memcpy(k + 20, g.c5, 16);
      std::memcpy(k + 24, g.c6, 16);
      // the switch's own values, or the 90s preset's (a stronger, wider mirror: tuned by eye, Tue 1 Dec)
      const bool own = REXCVAR_GET(pdz_fx_rt_reflections_Tue01Dec) && !SgiOn();
      k[28] = own ? float(REXCVAR_GET(pdz_fx_rt_reflections_strength_Tue01Dec)) : kCg90Strength;
      k[29] = own ? float(REXCVAR_GET(pdz_fx_rt_reflections_gloss_from_Tue01Dec)) : kCg90GlossFrom; // Rare's exponent: from here a surface starts to mirror ...
      k[30] = own ? float(REXCVAR_GET(pdz_fx_rt_reflections_gloss_full_Tue01Dec)) : kCg90GlossFull; // ... and from here fully
      if (!own && REXCVAR_GET(pdz_fx_sgi_Wed02Dec))
      {
        // (Wed 2 Dec) SGI: Rare's exponent from 10 starts to reflect, from 72 fully (blurred below 200: only truly
        // polished surfaces are mirror-sharp); an unknown gloss (exponent 0) stays matt
        k[29] = 10.0f;
        k[30] = 72.0f;
        k[52] = 1.0f;
        k[53] = float(REXCVAR_GET(pdz_fx_sgi_bump_Wed02Dec));
        k[54] = float(REXCVAR_GET(pdz_fx_sgi_glow_Wed02Dec));
        k[55] = float(REXCVAR_GET(pdz_fx_sgi_grade_Wed02Dec));
        k[56] = float(REXCVAR_GET(pdz_fx_sgi_sheen_Wed02Dec));
        k[57] = float(REXCVAR_GET(pdz_fx_sgi_floor_Wed02Dec));
      }
      k[30] = std::max(k[30], k[29] + 1.0f);
      k[31] = have_fin ? 1.0f : 0.0f;
      // (styles) cg90: the blend (how much of Rare's surface the mirror replaces) and the coloured rim
      const bool cg90 = !own;
      const float rs = cg90 ? float(REXCVAR_GET(pdz_fx_cg90_reflection_strength_Tue01Dec)) : 1.0f;
      k[40] = std::min(0.8f, 0.5f * rs);                  // replaced share at full strength (Part 3: 0.5)
      k[28] *= cg90 ? std::max(rs, 0.0f) : 1.0f;
      k[41] = cg90 ? float(REXCVAR_GET(pdz_fx_cg90_rim_Tue01Dec)) : 0.0f;
      k[42] = cg90 ? float(REXCVAR_GET(pdz_fx_cg90_grade_Tue01Dec)) : 0.0f;
      if (cg90 && k[41] > 0.0f)
      {
        uint32_t iw = 0, ih = 0;
        const D3D12_CPU_DESCRIPTOR_HANDLE ids = manga::IdsForFx(dev, iw, ih);
        if (ids.ptr && iw && ih)
        {
          fxrt::SetExtraSrv(ids);
          k[43] = float(ih);
          k[47] = float(iw);
        }
      }
      {
        float tint[3] = {-1.0f, -1.0f, -1.0f};
        const std::string &s = REXCVAR_GET(pdz_fx_cg90_rim_tint_Tue01Dec);
        if (s.empty() || s == "-1" || std::sscanf(s.c_str(), "%f %f %f", &tint[0], &tint[1], &tint[2]) != 3)
        {
          // automatic: the sky colour, with a little of the sun, as a hue at full brightness
          for (int i = 0; i < 3; ++i)
          {
            tint[i] = std::max(0.0f, g.c5[i]) + 0.35f * std::max(0.0f, g.c1[i]);
          }
          const float m = std::max(std::max(tint[0], tint[1]), std::max(tint[2], 1e-4f));
          for (float &v : tint)
          {
            v = 0.2f + 0.8f * v / m; // a clear hue of the level's light, never black
          }
        }
        k[44] = tint[0];
        k[45] = tint[1];
        k[46] = tint[2];
      }
      k[36] = float(dbg);
      SceneScale(k + 48, false);
      k[37] = DisplayExponent();
      dev.GpuMark(GpuPass::kFxRtTrace);
      const D3D12_CPU_DESCRIPTOR_HANDLE srvs[4] = {g.dep.srv, g.nrm.srv, g.col.srv, have_fin ? g.fin.srv : g.null_srv};
      if (fxrt::Trace(dev, fxrt::Pass::kReflect, target->view_format, target->view, w, h, D3D12_RECT{0, 0, LONG(w), LONG(h)}, k, srvs, 4))
      {
        ++g.win_rt_ref;
      }
    }
    else
    {
      Pass(dev, pso, target->view, w, h, c, g.dep.srv, g.nrm.srv, g.col.srv, have_lp ? g.lp.srv : g.null_srv);
    }
    dev.GpuMark(GpuPass::kOtherDraw);
    Surfaces::Get().ForgetBoundTargets();
    ++g.win_post;
  }
} // namespace pdz::native::fx

namespace pdz::native::pt
{
  InspectPick InspectPickGet()
  {
    std::lock_guard<std::mutex> lock(fx::g_ro_mutex);
    return fx::g_ro_snap;
  }
  void InspectDo(std::function<void(const InspectPick &)> fn)
  {
    std::lock_guard<std::mutex> lock(fx::g_ro_mutex);
    if (fx::g_ro_work.size() < 64)
    {
      fx::g_ro_work.push_back(std::move(fn));
    }
  }
} // namespace pdz::native::pt
