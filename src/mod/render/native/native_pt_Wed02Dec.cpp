// Native renderer: the path-tracing experiment (Wed 2 Dec), the CPU side (native_pt_Wed02Dec.h). OFF by default.
#include "native_pt_Wed02Dec.h"
#include "../../level_only_Wed30Dec.h" // (Wed 30 Dec) the Mansion-only rules
#include "native_pt_keymap_Thu17Dec.h"
#include "native_fx_Tue01Dec.h"

#include <unordered_set>
#include <cctype>
#include <set>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <string>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <unordered_map>
#include <atomic>
#include <mutex>
#include <vector>

#include <fmt/format.h>
#include <cstdio>
#include <rex/cvar.h>
#include <rex/hash.h> // XXH3_64bits
#include <rex/logging.h>

#include "native.h"
#include "native_device.h"
#include "native_fx_rt_Tue01Dec.h"
#include "native_pt_tables_Wed02Dec.h"
#include "native_pt_bump_tables_Sat05Dec.h"
#include "native_pt_gloss_Sun06Dec.h"
#include "native_pt_more_Sun06Dec.h"
#include "native_pt_parallax_Sun06Dec.h"
#include "native_pt_detail_Sun06Dec.h"
#include "native_pt_glow_scaled_Sat05Dec.h"
#include "native_pt_glow_tables_Thu03Dec.h"
#include "native_pt_glow_objects_Mon07Dec.h"
#include "native_pt_glass_Mon07Dec.h" // (Mon 7 Dec, track A chunk 3) the glass log's findings
#include "native_pt_cutout_Thu03Dec.h" // (Thu 3 Dec, day) Rare's G-buffer programs that cut out by alpha
#include "native_pt_planar_Thu03Dec.h" // (part 2) Rare's planar reflection view per pixel program
#include "native_pt_glow_uv_Thu03Dec.h" // (Thu 3 Dec) Rare's glow maps per material program
#include "native_pt_colour_interp_Sat05Dec.h" // (Sat 5 Dec, evening) the coordinate a material program reads its colour with
#include "native_pt_second_Sat05Dec.h" // (Sat 5 Dec, evening) the programs that read a map with a second coordinate
#include "native_pt_water_Sat05Dec.h" // (Sat 5 Dec) what Rare's water programs give a water surface
#include "native_pt_blended_family_Sat05Dec.h" // (Sat 5 Dec, p8) the programs of a blended piece on a character
#include "native_pt_env_tables_Thu03Dec.h"  // (Thu 3 Dec, day) Rare's environment (sphere map) term per material program
#include "native_textures.h"
#include "native_pt_data_Mon07Dec.h" // (Mon 7 Dec) the per-level data tables
#include "native_pt_chars_Tue08Dec.h" // (Tue 8 Dec, TRACK B) the character materials table
#include "../shadow_record.h"
#include <array>

namespace pdz::test_rare_light
{
  bool Out(uint32_t light); // (distant_lights.cpp, pdz_test_rare_light_Fri25Dec: a testing tool's leave-out list)
}
namespace pdz::lantern
{
  // lantern_fire_Sat28Nov.cpp (Wed 9 Dec night; every level from Thu 10 Dec): the level's fire flames seen (world cm); want =
  // keep the list; kinds = each flame's template path
  void Flames(bool collect, bool want, std::vector<std::array<float, 3>> &out, std::vector<std::string> *kinds);
}

REXCVAR_DEFINE_INT32(pdz_pt_refl_depth_Sat05Dec, 2, "Graphics", // (Sun 6 Dec, I: 2 by default; deeper only as an Ultra choice)
                     "Path tracing: what a reflection shows has its whole material: water mirrors and has its colour, glass "
                     "mirrors and lets the room behind show, lamps' glows are there, and a mirror seen in a mirror is a mirror. The "
                     "number is how many times a reflected ray may be sent on (1 to 6); 0 = reflections as they were before")
    .range(0, 6)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gun_mirror_motion_Sat05Dec, true, "Debug",
                    "Full path tracing: what the first-person gun reflects of the world is handed to the denoiser as the "
                    "picture in a mirror the camera carries (it moves over the gun as you turn). Off: as before, that "
                    "picture is given the gun's own motion, so it is held to the gun for a moment while turning")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_vault_mirror_Sat05Dec, false, "Graphics", // (Sat 5 Dec 15:1x) parked: off, the code stays
                    "Path tracing: the one deliberate exception to Rare's materials. The wall panels of the vault room in the "
                    "Subway mission stay full mirrors while the player is in that room (not Rare's look: by Rare's material "
                    "they have a soft sheen). Off = Rare's material there too. No other place and no other level is touched")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_animated_Sat05Dec, false, "Graphics",
                    "Path tracing with Ray Reconstruction: surfaces the game animates by their material (water's ripples, sliding "
                    "pictures on screens and signs) show this frame's picture at once, also while the camera stands still "
                    "(otherwise the history holds them still)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_follow_Sat05Dec, true, "Graphics",
                    "Path tracing with Ray Reconstruction: where a lamp's light moves or changes (a sweeping spotlight), the picture "
                    "follows faster, so it leaves less of a trail")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 8 Dec, track A, the owner 16:05 item 3: the docks' ripple light) diag6: the traced direct light carries Rare's moving
// caustic picture on the dock8 pillar (view 1: it moves as in Rare's picture), but in the full picture Ray Reconstruction's
// history averages it flat: the lamp's change there is under GRestless's 15 % of all the light (the bounce light counts too).
// (Tue 8 Dec, track A, the owner's list: caustics weaker and slower than Rare's) Rare's patterned sun (EF56EE41, Datacore's sea
// light) moves its pattern every frame; Ray Reconstruction's history averaged it like a steady light
REXCVAR_DEFINE_BOOL(pdz_pt_rr_follow_sun_pattern_Tue08Dec, false, "Graphics",
                    "Path tracing with Ray Reconstruction (Tue 8 Dec): where Rare's patterned sun (Datacore's moving sea light) "
                    "lights a place, the picture follows the current frame by the share of the light there that comes from it, "
                    "so its caustics keep Rare's strength and speed instead of being averaged flat. Needs "
                    "pdz_pt_dlss_follow_Sat05Dec. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 9 Dec, track A, the owner 06:43: Datacore's caustics step at half the frame rate) a log-only probe: per frame, Rare's
// patterned sun's rows and the first patterned lamp's layer, with the frame number and the time
REXCVAR_DEFINE_INT32(pdz_pt_pattern_log_Wed09Dec, 0, "Testing",
                     "Path tracing (testing, Wed 9 Dec): log this many frames of Rare's moving caustic pictures (the patterned "
                     "sun's rows, the first patterned lamp's layer) with each frame's number and time; counts down to 0. 0 = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_follow_patterns_Tue08Dec, false, "Graphics",
                    "Path tracing with Ray Reconstruction (Tue 8 Dec): where Rare's lamps with a MOVING PICTURE (the water "
                    "ripple / caustic projectors at the Nightclub docks and the Datacore pools) light a place, the picture "
                    "follows the current frame by the share of the light there that comes from them, so the ripples keep "
                    "moving instead of being averaged flat. Needs pdz_pt_dlss_follow_Sat05Dec. Off = as before (only a "
                    "change of more than 15 % of all the light there counts)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_debug_Wed02Dec, 0, "Debug",
                     "Path tracing (testing): the ray-traced scene's hit surfaces over the picture, one primary ray a pixel. "
                     "0 = off, 1 = albedo, 2 = texture coordinates, 3 = hit normal, 4 = Rare's lights at the hit (sun with a "
                     "shadow ray, sky / ground fill, local lights), 5 = material status (green = texture, cyan = texture with "
                     "Rare's tint, blue = constant colour, red = no material known, magenta = not in the scene), 6 = the hit "
                     "lit (albedo x lights), 7 = the bounce light only (with pdz_pt_bounce_Wed02Dec). Needs a path-tracing or "
                     "ray-traced switch on when the game starts")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_pt_full_refl_soft_Fri04Dec);
REXCVAR_DECLARE(bool, pdz_pt_sky_flash_log_Fri11Dec);
REXCVAR_DEFINE_BOOL(pdz_pt_bounce_Wed02Dec, false, "Render",
                    "Path tracing (experiment, off): one bounce of Rare's light. Rays from each pixel find the surfaces around it "
                    "(Rare's textures, lit by Rare's sun, fill and local lights) and their light is added to Rare's ambient "
                    "term, filtered over frames and neighbours. Needs DXR 1.1 and must be on when the game starts")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_bounce_strength_Wed02Dec, 1.0, "Render",
                      "Path tracing: the bounce light's strength (1 = the physical amount, 0..4)")
    .range(0.0, 4.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_bounce_rays_Wed02Dec, 1, "Render",
                     "Path tracing: bounce rays per pixel of the half-resolution bounce buffer (1..8)")
    .range(1, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_photo_Wed02Dec, 0, "Render",
                     "Path tracing photo mode (experiment): set to N (16..4096) to freeze the game, gather N frames of "
                     "light bounced 3 times (4 rays a pixel each frame) into Rare's ambient term, save the picture as a mark "
                     "PNG (Rare's fog and bloom kept; logs\\marks) and give the game back; then it returns to 0. Needs a "
                     "path-tracing or ray-traced switch on when the game starts")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_realtime_Wed02Dec, false, "Render",
                     "Path tracing real-time test (experiment, off): the bounce (pdz_pt_bounce_Wed02Dec) with its history "
                     "carried through camera and character motion (each pixel's point found in the last frame's scene), "
                     "16 frames remembered. Our own filter. Needs a path-tracing or ray-traced switch on at start")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_emissive_lights_Wed02Dec, true, "Render",
                    "Path tracing photo mode: glowing surfaces (lantern glass, neon, screens, lit windows: what shows far "
                    "brighter in Rare's picture than its light explains) emit light into the scene with their own colour "
                    "and brightness. Off = only Rare's placed lights emit; glowing surfaces just glow. Only surfaces in view "
                    "can emit (an estimate from Rare's own picture)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_rare_fill_lights_Wed02Dec, "keep", "Render",
                      "Path tracing photo mode: Rare's fill lights (placed lights with no visible source: no fixture round "
                      "them and no glow where they sit; they fake bounced light) are \"keep\", \"half\" or \"off\". The "
                      "photo mode logs which lights count as fill")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_log_Wed02Dec, false, "Debug",
                    "Path tracing: a report line every 600 frames (materials known, textures, lights, misses)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// ---- (Thu 3 Dec) full path tracing
REXCVAR_DEFINE_BOOL(pdz_pt_full_Thu03Dec, false, "Render",
                    "Full path tracing (experiment, off): Rare's whole diffuse light is traced live instead of drawn: the sun "
                    "and every one of Rare's lights through shadow rays (soft by the lamp's size, picked from a light grid), "
                    "the sky, and light bounced between surfaces, with our own temporal and spatial filter, and glossy "
                    "reflections by Rare's own gloss. Rare's materials, fog, exposure, HUD and menus are untouched. Needs "
                    "DXR 1.1 and must be on when the game starts")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_view_Thu03Dec, 0, "Render",
                     "Full path tracing: what is shown. 0 = everything, 1 = direct light only, 2 = indirect (bounced and sky) "
                     "light only, 3 = the reflections alone, 4 = everything but the reflections, 5 = unfiltered (the raw "
                     "one-path-a-pixel light, no denoiser), 6 = the light of glowing surfaces alone (Rare's glow maps as "
                     "emitters: lantern shades, screens, signs), 7 = (testing) how much each surface reflects (dark blue = "
                     "its material was not found, dark red = Rare's gloss under the limit), 8 = (testing) the sky that "
                     "leaving rays see, in stripes over Rare's, 9 = (testing) gaps in the traced scene: red = the sun reaches "
                     "this point, green = the share of rays that leave the scene from here, blue = Rare's painted mask, "
                     "10 = (testing) the traced scene against the picture: red = missing in it, blue = something in front, green = agrees, "
                     "11 = (testing) the player as reflections see them, from 3 m ahead, 12 = (testing) the directional light: red = the "
                     "game's shadow map lets it through, green = the traced scene does, 13 = (testing) what keeps it out, 14 = (testing) the exposure meter's "
                     "idea of the game's own light, 15 = (testing) what each surface's reflection comes from, 16 = (testing) the bump maps of reflected surfaces against the "
                     "game's own directions, 17 = (testing) where the light's rays start beside an edge, 20 = (testing) the light Rare's "
                     "glowing surfaces give as lights of their own (pdz_pt_glow_lights_Sun06Dec) alone, 21 = (testing) the glow of the surface "
                     "seen: red its light, green its glow colour / 16, blue a glow card, 22 = (testing, Mon 7 Dec) the delta layers "
                     "(pdz_pt_delta_layers_Mon07Dec): red a mirror, blue a glass, green Rare's gloss exponent / 255, 23 = (testing, Mon 7 Dec) "
                     "Jo's hidden body as a ray from the eye would meet it: red in front of the picture's surface, blue behind it, 24 = (testing, Mon 7 "
                     "Dec, part 3) the first-person gun: green = Rare's gun and the traced gun agree, red = Rare's gun with no traced gun "
                     "under it, blue = the traced gun where Rare's picture has none, 25 = (testing, Mon 7 Dec, TRACK B) every traced piece that "
                     "stands between the eye and Rare's picture (the sky too): red = Jo's hidden body or its gun, green = the first-person "
                     "gun and hands, yellow = a pane of Rare's glass, blue = another piece of this frame, cyan = a piece of the kept level, "
                     "26 = (testing, Mon 7 Dec, TRACK B, with pdz_pt_sharc_Mon07Dec) the light NVIDIA's SHaRC cache keeps for each "
                     "surface seen (its colour x the light on it), asked as a path asks; red = the cache is off, magenta = no entry "
                     "there, yellow = an entry with no samples yet, 27 = (testing, Mon 7 Dec, TRACK B) how each reflection's ray ended: "
                     "green = in the SHaRC cache, red = a spread lobe the cache did not answer (lit the full way), blue = a mirror's "
                     "ray (lit the full way), cyan = the sky, grey = nothing lit, 28 = (testing, Mon 7 Dec, TRACK B, with "
                     "pdz_pt_glow_objects_Mon07Dec) the glowing object picked as the light of each surface, each object in a "
                     "colour of its own, as bright as its light there (black: no object lights it), 29 = (testing, Tue 8 Dec, "
                     "TRACK B) why a reflection's ray was or was not answered by the SHaRC cache, one colour a case so that "
                     "the picture's mix is their shares: green = answered, red = a spread lobe too narrow or too short "
                     "for the cache's voxel there (the cache has the place), blue = a spread lobe, the cache has nothing "
                     "for the place; black = a mirror's ray, the sky, no ray, 30 = (testing, Wed 9 Dec, TRACK B) the traced glass "
                     "layer ALONE (what the panes of Rare's glass in front of the picture add, nothing else: view 3 mixes in the "
                     "reflections, and with the reflections off the layer is not laid over at all), 31 = (testing, Thu 10 Dec) the first bounce's "
                     "sources: red = lamp light sent back by surfaces within 100 cm of a lamp, green = by surfaces further off, blue = the sky "
                     "and the moon / sun, 32 = the same with 30 cm, 33 = (testing, Sat 12 Dec, pdz_pt_coat_gloss_Sat12Dec) the clear coat's "
                     "sharpness: red = Rare's gloss exponent / 255 there, green = the roughness its reflection is sent with (0 = a mirror), "
                     "blue = its painted picture's softness in radians (1 and up: no image); dark grey = no coat on this surface, 34 = (testing, "
                     "Sat 12 Dec) the picture Rare painted for each coated surface, laid over the screen; magenta = no picture known, 35 = (testing, "
                     "Tue 15 Dec, pdz_pt_rare_shine_Tue15Dec; works with it off) Rare's painted reflection as numbers: red = the weight "
                     "f28 gives the traced reflection, green = the weight the new rule gives it, blue = the level of Rare's painted "
                     "picture; magenta = no picture known (f28's rule stays), dark grey = no painted reflection, "
                     "38 = (testing, Fri 18 Dec, pdz_pt_bounce_rare_level_Fri18Dec) the share the bounced light keeps (white = all), 39 = Rare's "
                     "even light here: red its sky / ground colour, green its sun's shadow side, blue its fill lights, 40 = the place's "
                     "learnt means: red Rare's, green the traced (39 and 40: light x 8), 41 = (testing, Fri 18 Dec, item B) the traced "
                     "surface against the depth buffer's point (full = 10 cm): red nearer, blue further; green = the sun ray is stopped at once")
    .range(0, 44)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_refl_bumps_Sat05Dec, -1, "Render", // (Sun 6 Dec: -1 proven against Rare's own directions)
                     "Full path tracing: surfaces seen in reflections have their bump maps: 0 = off, 1 = on, -1 = on, with the bumps' up "
                     "the other way round")
    .range(-1, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_bounces_Thu03Dec, 4, "Render", "Full path tracing: bounces of indirect light (1..4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_light_samples_Thu03Dec, 2, "Render",
                     "Full path tracing: lamps picked (and shadow rays) per pixel for the direct light (1 or 2)")
    .range(1, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_lamp_radius_cm_Thu03Dec, 12.0, "Render",
                      "Full path tracing: a lamp's radius in cm (Rare gives its lights no size): larger = softer shadows")
    .range(0.0, 100.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_fixture_cm_Thu03Dec, 100.0, "Render",
                      "Full path tracing: surfaces this near a lamp (cm) cast no shadow of it (Rare puts its lights inside "
                      "their lanterns and shades)")
    .range(0.0, 400.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_sun_size_Thu03Dec, 0.0047, "Render",
                      "Full path tracing: the sun's size (the shadow ray's spread, radians; 0.0047 = the real sun's): larger "
                      "= softer sun shadows")
    .range(0.0, 0.2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_indirect_Thu03Dec, 1.0, "Render",
                      "Full path tracing: the strength of the indirect (bounced and sky) light (1 = the physical amount; "
                      "higher brightens the shadows the way Rare's fill did)")
    .range(0.0, 8.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_sky_Thu03Dec, 1.0, "Render", "Full path tracing: the sky light's strength (1 = Rare's colours)")
    .range(0.0, 4.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_level_sky_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, track A chunk 4), with pdz_pt_data_tables_Mon07Dec: the sky light's strength "
                    "from the level's lights table ([level] sky, a measured choice for the tester: the strength at which the traced "
                    "outside walls are as bright as Rare's), in place of pdz_pt_full_sky_Thu03Dec. Levels without the value keep "
                    "pdz_pt_full_sky_Thu03Dec. Off = pdz_pt_full_sky_Thu03Dec everywhere")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_linear_Mon07Dec, false, "Render",
                    "Full path tracing (chunk 4, the tester 17:35: the bounce at its physical strength): every glowing surface gives "
                    "light as its glow map's colour (decoded like every colour) times Rare's glow multiplier as a plain strength "
                    "(x 21 is 21 times), on every level, as the Nightclub's and the Datacore's tables already do. Off = the "
                    "multiplier is decoded as if it were a screen colour too (x 21 becomes x 314, x 88 becomes x 4682): Rare's "
                    "picture never shows a glow above white (its scene is HDR, its tone map compresses it), so the curve has no "
                    "answer there. A level table's own strength for a program still applies")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_emissive_Thu03Dec, 1.0, "Render",
                      "Full path tracing: the strength of glowing surfaces (lamps, screens, signs) as light sources (0 = they "
                      "only glow, 1 = Rare's own glow strength)")
    .range(0.0, 8.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_denoise_Thu03Dec, true, "Render",
                    "Full path tracing: the denoiser (history over frames carried through motion, then an edge-stopping "
                    "spatial filter). Off = the raw light")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_history_Thu03Dec, 32, "Render", "Full path tracing: the most frames the denoiser remembers (1..256)")
    .range(1, 256)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_filter_steps_Thu03Dec, 4, "Render", "Full path tracing: the spatial filter's steps (0..5)")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_filter_sigma_Thu03Dec, 4.0, "Render",
                      "Full path tracing: how readily the spatial filter mixes pixels of different brightness (lower = sharper "
                      "shadows, more noise)")
    .range(0.25, 32.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_reflections_Thu03Dec, true, "Render",
                    "Full path tracing: traced reflections on Rare's glossy surfaces, sharp or blurred by Rare's own gloss")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_reflect_strength_Thu03Dec, 1.0, "Render",
                      "Full path tracing: the reflections' strength as a multiple of Rare's own for each material "
                      "(1.0 = Rare's: its specular strength and its environment-reflection weight as they are). 0..16")
    .range(0.0, 16.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_fixture_shadows_Thu03Dec, true, "Render",
                    "Full path tracing: a surface near a lamp shadows it (a lantern's frame, a post, someone standing by "
                    "it) unless it glows there (Rare's glow map: the lantern's own lit shade lets its light out). Off = "
                    "nothing within pdz_pt_full_fixture_cm_Thu03Dec of a lamp casts a shadow of it (the first build)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_reflection_denoiser_Thu03Dec, true, "Render",
                    "Full path tracing: the reflections' own denoiser: bright single-pixel sparks are clamped, the history "
                    "follows the reflected image (not only the surface) as the camera moves, is held to this frame's local "
                    "range (no trails) and is short on mirrors, longer on rough gloss. Off = the raw reflection through the "
                    "spatial filter only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_planar_Thu03Dec, true, "Render",
                    "Full path tracing: Rare's planar reflection view (what its water and its mirror-like floors show: one "
                    "view a frame from a camera mirrored in the water's plane) is traced: the whole traced scene with the "
                    "traced light, in place of Rare's own 384x384 view. Rare's water program does the rest as ever "
                    "(ripples, Fresnel, refraction, water colour). Off = Rare's own view")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_planar_debug_Thu03Dec, 0, "Debug",
                     "Full path tracing (testing): the traced planar reflection view shows what each texel found. 1 = the "
                     "mirror surface under it (red none, blue Rare's water, green a mirror-floor material); 2 = where the "
                     "mirrored ray ended (white sky from the picture, grey plain sky, cyan a hit shown from the picture, "
                     "yellow a hit lit by the trace); 3 = the last frame's picture itself, as the view's rays read it; 4 = the texture colour of what "
                     "the mirrored ray hit; 5 = the mirrored ray's direction (green up, red down)")
    .range(0, 9)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_planar_size_Thu03Dec, 768, "Render",
                     "Full path tracing: the traced planar reflection view's size in pixels (Rare's own is 384)")
    .range(256, 2048)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_full_reflect_mode_Thu03Dec, "rare", "Render",
                      "Full path tracing: how strong reflections are. Rare's materials always decide where a surface "
                      "reflects and how sharp. \"rare\" (default since Sat 5 Dec) = strictly Rare's own strength: a highlight "
                      "sends back what its spread leaves, and a material mirrors by Rare's weight times its gloss map, as soft "
                      "as the picture Rare painted for it. \"bold\" = the chrome finish, not Rare's look: any surface with a "
                      "sharp highlight (pdz_pt_full_shiny_from_Fri04Dec) is taken as a polished mirror, without the spread's "
                      "loss and without the painted picture's softness")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_shiny_from_Fri04Dec, 48.0, "Render",
                      "Full path tracing, \"bold\" reflections: Rare's highlight exponent from which a surface counts as "
                      "genuinely shiny (fully at three times this) and reflects as the mirror its sharp highlight "
                      "suggests. Below it every surface reflects by Rare's own numbers: its strength and Fresnel term "
                      "times the share a highlight that broad sends back (8 / (exponent + 1))")
    .range(8.0, 255.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_light_log_Fri04Dec, false, "Debug",
                    "Full path tracing (testing): logs every one of Rare's local lights, one frame in 60")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_sky_mask_Fri04Dec, false, "Render",
                    "Full path tracing: the sun and the sky reach a pixel only as far as Rare's painted sky mask lets "
                    "them. Off = the traced scene alone decides what the sun and the sky reach")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_sky_probe_Fri04Dec, false, "Debug",
                    "Full path tracing (testing): logs the main view's opaque draws that write no depth (the sky's)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_near_Fri04Dec, true, "Render",
                    "Full path tracing: surfaces right in front of the eye are traced too. Only the first-person gun "
                    "(which Rare draws into a depth range of its own) keeps Rare's light. Off = nothing nearer than "
                    "70 cm is traced (the first build: going close to a wall showed Rare's own lighting)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 15 Dec night, the owner 17:59: "the exposure meter goes") OFF by default; Rare's own eye adaptation and tone map stay
REXCVAR_DEFINE_BOOL(pdz_pt_full_exposure_Fri04Dec, false, "Render",
                    "(OFF since Tue 15 Dec night: a factor of ours on the whole picture) Full path tracing: the traced light's overall level is held at the level Rare lit the same view at: "
                    "one factor for the whole picture, eased over frames, from Rare's own diffuse light (worked out "
                    "from its data at 640 points of the picture) against the traced light at the same points. Where "
                    "light falls, its colour and its shadows stay the traced ones. Off = the traced light as it comes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_exposure_seen_Fri04Dec, true, "Render",
                    "Full path tracing, the exposure: measures what the eye sees, the light times each surface's own colour. Off: the "
                    "light alone")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_exposure_rate_Fri04Dec, 0.05, "Render",
                      "Full path tracing: how fast the exposure follows the view (the share taken of each new frame)")
    .range(0.005, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_reflect_bounces_Thu03Dec, 2, "Render",
                     "Full path tracing: reflection bounces. 1 = one reflected ray; 2 = where that ray lands on a material "
                     "Rare gave an environment term (its mirror-like materials), one more mirror ray from there at that "
                     "material's own weight: a reflection seen in a reflection")
    .range(1, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_reflect_part_Thu03Dec, 0, "Render",
                     "Full path tracing: which of Rare's two reflecting terms are traced: 0 = both, 1 = its specular term "
                     "only (the term behind Rare's highlights: every material has one), 2 = its environment term only "
                     "(the materials Rare gave a fake environment reflection)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_replace_fake_reflection_Thu03Dec, true, "Render",
                    "Full path tracing: where a material has Rare's fake environment reflection (a painted sphere map "
                    "looked up by the mirror direction), the traced reflection takes its place at the same weight. Off = "
                    "Rare's painted reflection stays and the traced one is added to it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_reflection_strength_Thu03Dec, 1.0, "Render",
                      "Full path tracing: (the first build's name; multiplies pdz_pt_full_reflect_strength_Thu03Dec) "
                      "the reflections' strength. 0..16")
    .range(0.0, 16.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_reflection_gloss_from_Thu03Dec, 12.0, "Render",
                      "Full path tracing: Rare's specular exponent from which a surface starts to reflect (rougher surfaces "
                      "keep only Rare's highlight)")
    .range(1.0, 255.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_reflection_mirror_Thu03Dec, 128.0, "Render",
                      "Full path tracing: Rare's specular exponent of a true mirror (sharp reflection, strongest)")
    .range(2.0, 255.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_whole_level_Thu03Dec, true, "Render",
                    "Full path tracing: the traced scene holds the rooms round the camera too, not only what the picture "
                    "shows (the main view draws them; they cost no pixels), so light, shadows and bounces do not change as "
                    "the camera turns")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_behind_camera_Thu03Dec, true, "Render",
                    "Full path tracing: the traced scene keeps the triangles behind the camera plane too (surfaces "
                    "beside and behind the player light and shadow the picture)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_whole_level_m_Thu03Dec, 60.0, "Render",
                      "Full path tracing: how far round the camera (metres) rooms are added to the traced scene")
    .range(5.0, 400.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::pt
{
  std::vector<uint32_t> g_flag_words; // (Sat 5 Dec, testing) FrameFlags
  namespace
  {
    float LoadBeF(const uint8_t *p)
    {
      uint32_t u = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
      float f;
      std::memcpy(&f, &u, 4);
      return f;
    }

    const MaterialProgram *FindProgram(uint64_t h)
    {
      const auto *b = std::begin(kPtMaterials), *e = std::end(kPtMaterials);
      const auto *it = std::lower_bound(b, e, h, [](const MaterialProgram &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == h ? it : nullptr;
    }

    const GlowProgram *FindGlow(uint64_t h)
    {
      const auto *b = std::begin(kPtGlow), *e = std::end(kPtGlow);
      const auto *it = std::lower_bound(b, e, h, [](const GlowProgram &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == h ? it : nullptr;
    }

    const EnvProgram *FindEnv(uint64_t h)
    {
      const auto *b = std::begin(kPtEnv), *e = std::end(kPtEnv);
      const auto *it = std::lower_bound(b, e, h, [](const EnvProgram &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == h ? it : nullptr;
    }

    const SecondCoord *FindSecond(uint64_t h)
    {
      const auto *b = std::begin(kPtSecond), *e = std::end(kPtSecond);
      const auto *it = std::lower_bound(b, e, h, [](const SecondCoord &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == h ? it : nullptr;
    }

    const ParallaxProgram *FindParallax(uint64_t h)
    {
      const auto *b = std::begin(kPtParallax), *e = std::end(kPtParallax);
      const auto *it = std::lower_bound(b, e, h, [](const ParallaxProgram &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == h ? it : nullptr;
    }

    const SpecProgram *FindSpec(uint64_t h)
    {
      const auto *b = std::begin(kPtSpec), *e = std::end(kPtSpec);
      const auto *it = std::lower_bound(b, e, h, [](const SpecProgram &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == h ? it : nullptr;
    }

    // What a geometry's material pass said about its albedo.
    struct Material
    {
      // (Thu 3 Dec) Rare's specular reflectance: a constant colour, or its specular map
      uint8_t spec_kind = 0xFF;
      uint8_t spec_fetch[shadow::dev::kFetchConstantBytes] = {};
      float spec_col[3] = {0.04f, 0.04f, 0.04f};
      // (Thu 3 Dec) Rare's glow map for this surface (a texture added unlit, times Rare's glow colour)
      bool glow = false;
      uint8_t second = 0;  // (Sat 5 Dec, evening) which maps Rare reads with the second coordinate: 1 gloss, 2 mask, 4 glow
      bool glow2 = false;  // the glow is known only with the second coordinate (without one it is left out, as before)
      bool slide = false; // (Sat 5 Dec) the glow map's coordinate = these two rows times (albedo's u, v, 1)
      float slide_row[2][3] = {};
      uint8_t glow_fetch[shadow::dev::kFetchConstantBytes] = {};
      float glow_col[3] = {1.0f, 1.0f, 1.0f};
      bool const_glow = false; // (Mon 7 Dec, chunk 3, pdz_pt_glass_slots_Mon07Dec) glow_col is Rare's constant c[a] x c[b] (kPtGlowConst)
      uint8_t fetch[shadow::dev::kFetchConstantBytes] = {};
      uint8_t mode = 0; // 0 texture, 1 constant colour
      uint64_t ps = 0;  // (day) Rare's material program
      float spec_own = 0.0f, spec_level = 0.0f; // (day) Rare's specular strength: the material's own and the level's
      // (day) Rare's environment term: 0xFF none, 0 a constant weight, 1 a mask map, 2 weight 1
      uint8_t env_kind = 0xFF;
      float env_col[3] = {};
      uint8_t env_fetch[shadow::dev::kFetchConstantBytes] = {};
      uint8_t env_map_fetch[shadow::dev::kFetchConstantBytes] = {}; // (day) the painted sphere map itself
      bool planar = false; // (part 2) the material program samples Rare's planar reflection view
      bool env_planar = false; // (part 5) its environment term was a planar view: no painted map to look up
      bool tint = false;
      float col[3] = {1.0f, 1.0f, 1.0f};
      uint64_t frame = 0;
      // (Sun 6 Dec, B group 3) Rare's parallax in the material program: its height map, channel, scale, bias, and the maps it
      // reads at the moved place (the record's bits 16.. >> 16: 1 colour, 8 specular map, 16 reflection mask, 32 glow)
      bool px = false;
      uint8_t px_ch = 0;
      uint32_t px_maps = 0;
      float px_scale = 0.0f, px_bias = 0.0f;
      uint8_t px_fetch[shadow::dev::kFetchConstantBytes] = {};
    };
    // The GPU's record (kMaterialBytes): texture index, flags (1 known, 2 texture, 4 tint, 8 constant), colour.
    struct MaterialGpu
    {
      uint32_t tex = 0xFFFFFFFFu, flags = 0;
      float col[3] = {0.5f, 0.5f, 0.5f};
      float emis[3] = {}; // (Thu 3 Dec) the glow colour (flag 16; flag 32: times the texture)
      float f0[3] = {0.04f, 0.04f, 0.04f}; // (Thu 3 Dec) Rare's specular reflectance seen head-on
      uint32_t spec_tex = 0;               // its specular map's table index + 1 (0 = the colour alone)
      float env[3] = {};                   // (day) Rare's environment term's weight (0 = the material has none)
      uint32_t env_tex = 0;                // its mask map's table index + 1 (0 = the colour alone)
      float strength = 0.0f;               // (day) Rare's specular strength (times the specular map's alpha, if any)
      uint32_t env_map = 0;                // (day) the painted sphere map's table index + 1 (0 = the weight alone)
      uint32_t second = 0;                 // (Sat 5 Dec, evening) the piece's place in the second-coordinate buffer + 1 (0 = none)
      uint32_t second_maps = 0;            // which maps are read with it: 1 gloss, 2 reflection mask, 4 glow
      // (Sun 6 Dec, B group 3) Rare's parallax: the height map's table index + 1 (bits 0-10), its channel (11-12), the maps read at
      // the moved place (16 colour, 17 normal, 18 gloss exponent, 19 specular map, 20 reflection mask, 21 glow), bit 31 the
      // tangent frame's second axis the other way round; then Rare's scale and bias
      uint32_t px = 0;
      float px_scale = 0.0f, px_bias = 0.0f;
      uint32_t px_pad = 0;
    };
    static_assert(sizeof(MaterialGpu) == kMaterialBytes);
    struct LightGpu
    {
      float pos[4];  // view space (cm), w unused
      float col[4];  // Rare's c[1] colour, w: 1 = a spot cone
      float fall[4]; // Rare's c[3]: x, y the distance fall-off, z, w the cone
      float dir[4];  // Rare's c[4]: the cone's axis
      // (Thu 3 Dec) Rare's projected light texture (the spot light program EF86F199): uv = (P1 . m0, P1 . m1) / (P1 . m2)
      // with P1 = (view position, 1); ck: x the texture's table index + 1 (0 = none), y its third coordinate
      float m0[4], m1[4], m2[4];
      float ck[4];
    };
    static_assert(sizeof(LightGpu) == kLightBytes);

    struct State
    {
      int at_start = -1;
      KeyMap<Material> mats;
      // (Thu 10 Dec night, TRACK B, pdz_pt_glow_per_copy_Thu10Dec) each copy's glow, in the order drawn this frame
      struct CopyGlow
      {
        bool glow = false;
        float col[3] = {};
        uint8_t fetch[shadow::dev::kFetchConstantBytes] = {};
      };
      struct CopyGlows
      {
        uint64_t frame = ~0ull, done_frame = ~0ull; // (at: the frame being drawn; done: the last whole frame)
        std::vector<CopyGlow> at, done;
      };
      std::unordered_map<uint64_t, CopyGlows> copy_glows;
      // (Fri 11 Dec, TRACK B, pdz_pt_glow_per_object_Fri11Dec) each model object's own glow per glowing piece: key = piece ^ object mix
      KeyMap<CopyGlow> object_glows;
      KeySet glow_pieces; // (pieces seen glowing once)
      // (Tue 15 Dec, item 3, pdz_pt_glow_per_instance_Tue15Dec) one emitter per INSTANCE of a glowing piece: key = piece ^ pool slot mix
      // (the slot alone, not its count of changes: a door that moved is the same door). The renderer's thread only, as mats
      struct InstGlow : CopyGlow
      {
        bool const_glow = false; // (Rare's constant unlit colour, no map: col)
        bool guessed = false;    // (not drawn by Rare yet: the piece's emitter when the traced scene first met this instance, kept)
        uint8_t epoch = 0;       // (the object's count of changes when last drawn; the log only)
        uint32_t slot = 0;       // (pool slot + 1)
        uint64_t piece = 0, frame = 0, used = 0; // (frame: last drawn by Rare; used: last asked for by the traced scene)
      };
      struct InstPiece
      {
        bool varies = false; // (two instances seen with different emitters: for good)
        uint32_t ref_slot = 0;
        uint64_t ref_frame = ~0ull;
        InstGlow ref; // (the first instance drawn in ref_frame)
      };
      KeyMap<InstGlow> inst_glows;
      KeyMap<InstPiece> inst_pieces; // (pieces seen with an emitter, by an object)
      uint32_t inst_gen = 0xFFFFFFFEu, inst_varying = 0, inst_twice = 0;
      uint64_t prune_frame = 0;
      // lights: the frame being drawn and the last complete one
      uint64_t lights_frame = ~0ull;
      std::vector<LightGpu> lights_now, lights_last, lights_used;
      // the projected texture's fetch per light of each list (same order)
      struct Fetch
      {
        uint8_t b[shadow::dev::kFetchConstantBytes];
      };
      std::vector<Fetch> cookies_now, cookies_last;
      uint64_t w_cookies = 0, w_ck_wanted = 0;
      float fog[2] = {0.0f, 0.0f}; // (Thu 3 Dec) Rare's fog constants (a material draw's c[30].xy)
      float fog_colour[3] = {};    // (day) Rare's fog colour (c[31].xyz)
      // this frame's tables
      uint64_t tables_frame = ~0ull;
      Tables tables;
      bool tables_ok = false;
      D3D12_CPU_DESCRIPTOR_HANDLE mat_srv[4]{}, light_srv[4]{};
      D3D12_CPU_DESCRIPTOR_HANDLE grid_srv[4]{}, gidx_srv[4]{}; // (Thu 3 Dec) the light grid
      std::vector<uint32_t> grid_cells, grid_index, grid_fill;
      uint32_t w_grid_frames = 0;
      uint64_t w_grid_refs = 0, w_grid_max = 0, w_grid_ns = 0;
      // report
      uint32_t w_frames = 0;
      uint64_t w_glows = 0;
      uint64_t w_geos = 0, w_known = 0, w_tex = 0, w_const = 0, w_textures = 0, w_lights = 0, w_mat_draws = 0, w_bad_tex = 0;
    };
    State g;
  } // namespace
// ---- (Thu 3 Dec, day) Step 0: things moved with the camera
REXCVAR_DEFINE_BOOL(pdz_pt_full_rare_view_space_Thu03Dec, true, "Render",
                    "Full path tracing: the traced scene and the rebuilt positions use Rare's own view space (x runs with "
                    "the screen, as in Rare's light programs), the space Rare's light positions and sun direction are in. "
                    "Off = the effects lab's first convention (x mirrored): light and shadows then slide as the camera "
                    "turns or strafes (the fault of the first build; kept for comparison)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_normal_fix_Thu03Dec, true, "Render",
                    "Full path tracing: a surface's normal is taken from Rare's G-buffer with the right side of its third "
                    "part (Rare stores two parts and assumes the third faces the camera plane; a floor seen while looking "
                    "up does not). Off = Rare's assumption: reflections swing as the camera looks up and down")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_proof_Thu03Dec, 0, "Debug",
                     "Full path tracing (testing): above 0, eight points of the world (taken from the picture when the "
                     "number changes) are followed every frame and written to logs/pt_proof_Thu03Dec.csv: where each is "
                     "rebuilt from the depth against Rare's own camera matrix (cm apart), its light, its normal, and "
                     "how far its mirror ray's hit lies from the mirror line worked out on the CPU")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_pt_blended_cover_Sun06Dec, false, "Render",
                    "Full path tracing: pieces Rare draws by their texture's alpha (hair) stop a ray as often as that alpha says "
                    "(Rare blends them, dropping only alpha below its own small limit), not cut at one half; soft hair, mostly "
                    "below one half, was let through whole. Off = cut at one half")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_blended_all_Sat05Dec, true, "Render",
                    "Full path tracing: the pieces Rare draws blended over a depth-only piece (patches and details on a character) are "
                    "taken by their texture on every character. Off = only on the player's own body")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_decal_log_Sat05Dec, false, "Debug",
                    "Path tracing (testing): every 600 frames, the pieces Rare blends into the surface buffers (decals: they change "
                    "the normal and gloss under them) and the blended colour draw that follows each on the same piece, by program")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_census_rows_Sun06Dec, true, "Render",
                    "Full path tracing: the surface programs the whole-level census found outside the hand-made tables "
                    "(native_pt_more_Sun06Dec.h) give the traced scene their coordinate, vertex normal, normal map and cut-out "
                    "as the others do. Off = those pieces as before (shape only; colour by the material pass). Read at the start")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_pt_hit_gloss_Sun06Dec, false, "Render",
                    "Full path tracing: surfaces met by rays have Rare's own gloss (the specular exponent their surface program "
                    "writes: a value or a texture), so their highlight's share mirrors as on the surfaces seen directly, "
                    "spread by that gloss. Off = surfaces met by rays mirror only their environment term")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hit_detail_normals_Sun06Dec, true, "Render",
                    "Full path tracing: surfaces met by rays add Rare's detail normal maps to their normal maps (with "
                    "pdz_pt_full_refl_bumps_Sat05Dec on), as Rare's surface programs do")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_hit_parallax_Sun06Dec, -1, "Render", // (Sun 6 Dec: -1 from view 16)
                     "Full path tracing: surfaces met by rays move their textures by Rare's height maps (parallax) as Rare's programs "
                     "do: 0 = off, 1 = on, -1 = on, with the tangent frame's second axis the other way round")
    .range(-1, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_vertex_alpha_Sun06Dec, false, "Render",
                    "Full path tracing: Rare's water programs whose see-through amount is also set per vertex (the Nightclub's main "
                    "water among them) are read where a ray meets them (in reflections), with that per-vertex value. Off = a ray "
                    "meets them as clear water")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_shot_glass_Thu17Dec, false, "Render",
                    "Full path tracing (Thu 17 Dec, part 2): an object's piece where Rare's own bullet reports glass (surface 15; proven by a "
                    "shot: the security cameras' lenses) is smooth clear glass, index 1.5. Off = as its program's row");
REXCVAR_DEFINE_BOOL(pdz_pt_solid_glass_Thu17Dec, true, "Render",
                    "Full path tracing (Thu 17 Dec, B5b): a piece Rare's own data calls GLASS (its bullet impact) but draws SOLID, with "
                    "no painted reflection of Rare's (the Mansion's round floral windows), reflects at its smooth front face as glass "
                    "does: index 1.5, 4 % straight on, rising to a mirror at a slant; its pattern stays Rare's. Not a glowing piece. "
                    "Off = no reflection on them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_ambient_Thu17Dec, false, "Render",
                    "Full path tracing (Thu 17 Dec, item 2; OFF, FOR THE OWNER TO DECIDE): Rare's even light back on the traced surfaces: "
                    "the sky / ground colour of Rare's sun / ambient program times Rare's baked mask at that pixel (its light map). It "
                    "comes from no lamp and casts no shadow: it is Rare's stand-in for bounced light. Added only for the share of "
                    "directions that meet the level (a direction that leaves it has the traced sky already). Not in reflections. Off "
                    "= traced light alone")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_bounce_rare_level_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, contrast): bounced light is never stronger, place by place, than the even light Rare's "
                    "artists gave that place (its sky / ground colour times its painted mask, the shadow side of its sun, its fill "
                    "lights). The traced bounce of Rare's lamps was several times stronger in some places (the Facility's cavern, the "
                    "Mansion's lantern path) and lifted every dark. Its shape, colour and shadows stay traced; where the trace gives "
                    "less than Rare (the River prison, the Laboratory) nothing changes. Off = the bounce at its full strength (f36)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_mirror_rows_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item D1): the materials the data tables mark as a true mirror (the Nightclub's mirror "
                    "ball) reflect one exact picture a tile, as on 8 Dec. 'Rare first' (14 Dec) had switched that off with the other look "
                    "layers: a flat grey grid. Off = f40")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_rare_floor_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, items D3, D4, E2, E3; needs pdz_pt_char_trace_room_Fri18Dec): suits, gloves, armour and "
                    "held guns keep Rare's own painted highlight in every frame, and the real room is added on top as lacquer reflects it. "
                    "Buckles, belts and Jo's necklace are metal: they reflect the real room at Rare's own strength. Off = f40: the room "
                    "alone (dull suits, no shine on armour and buckles, a pistol that turned from dark to chrome)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_gloss_room_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item B: Carrington armour reflected nothing): a character's piece that Rare gave a "
                    "glossy highlight but no painted reflection (armour plates, buckles, holsters, helmets, boots: most of the game's "
                    "outfits) reflects the real room as lacquer does (4 % head-on, more at a slant), where Rare's highlight map says and as "
                    "sharply as Rare's gloss says; duller than Rare's least reflecting gloss (skin, cloth) nothing is added. Off = f51: "
                    "only pieces with a painted reflection reflect")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_mirror_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, day): the room in a suit's, a glove's or lacquered armour's reflection is sharp again (f38): a ray straight off the surface, not spread by Rare's broad highlight and by the softness of his painted picture, which had left light without shapes since f39. How strong stays as in f53. Off = f53")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_skin_no_room_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, day): skin and hair mirror nothing of the room: Rare's own sheen alone, as he draws it. Off = f53 (blue foreheads, a white streak on slicked hair)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_chain_metal_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, day): the chains and rings Rare draws as strips on Jo's club outfit are metal: they show the room in their own colour, and his painted highlight goes; her belt's studs too (where his gloss map is far glossier than skin and leather). Off = f53")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_round_windows_Wed23Dec, false, "Render",
                    "Full path tracing (Wed 23 Dec, the fixes job, item 3: the Mansion's round windows seen from the courtyard, the owner's marks "
                    "545 to 550: a strong traced reflection of the courtyard lay over the windows and slid): the Mansion's glass pieces "
                    "listed in pdz_pt_round_window_pieces_Wed23Dec are no panes of the traced glass pass; Rare's own draw of them stays, "
                    "with the reflection Rare painted. On the Mansion only; every other piece of glass stays as it is. Off = as g7 (the default "
                    "since Wed 30 Dec: the owner, 15:37, with it off: \"Yes that fixed it\")")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_round_window_pieces_Wed23Dec,
                      "91A1FC6D5F75AC39 899B3DE303CD90BA 488CD19925F82A99 78B06A6FA4B3D97E D6B19E475522DC80 226873C74CF4C14A 0F35CBC2EB9728BD "
                      "D272334206FD8DE4 79E95EDE929B46F8 9175006AF22F4A91 394EB9813A587207 7FF4185AC00892BF",
                      "Render",
                      "Full path tracing (Wed 23 Dec, item 3), with pdz_pt_round_windows_Wed23Dec: the Mansion's glass pieces (16-digit hex "
                      "piece keys as pdz_pt_glass_piece_log_Wed23Dec prints them, spaces between) left to Rare's own drawing. Default: the "
                      "courtyard's round window panes, the twelve five-triangle pieces of Rare's program 234D1116EAA49822 met between the "
                      "level's start and mark 545 (79E95EDE929B46F8 and 394EB9813A587207 are the two windows of marks 545 to 550)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_piece_log_Wed23Dec, false, "Testing",
                    "Path tracing, testing (Wed 23 Dec, item 3): while on, every glass piece taken as a pane of the traced glass pass is "
                    "written to the log once (piece key, Rare's program, object, triangles), up to 300")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rcp_glass_rare_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, day): the RCP-90's see-through glass is drawn as Rare draws it, with his own painted shine, and not traced. Off = f53 (traced as glass)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_picture_soft_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, day): with pdz_pt_char_mirror_Sun20Dec: where a suit, a glove or armour reflects the traced room, Rare's painted picture of some other room under it is read from its smallest sizes (4 x 4 and less): its light, its colour and how strongly Rare adds it stay, its shapes go. Guns, eyes and the lenses of glasses keep his picture whole. Off = his whole picture (f53: a painted room over the real one)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_held_gun_room_Mon21Dec, true, "Render",
                    "Full path tracing (Mon 21 Dec night, C4: the pistol Jo holds in cover glowed white in the dark Bridge temple, marks 522 / 523): "
                    "a gun held by a character (Jo in cover, a guard) no longer keeps Rare's painted highlight under the traced room: it "
                    "reflects the real room by Rare's own weight, as the first-person guns do. Rare painted a bright room into it; ours is dark "
                    "there. Off = f60")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_eye_light_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, day): a character's eyeball gets its light from in front of the lids and the brow, as Rare lights it: the rays leave 3 cm in front of it. Off = f53: its own lids kept the light off it, and irises and whites were dull and dark")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_eye_cornea_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item B: Jo looked as if she were crying): the eyes' wet coat (pdz_pt_eye_coat_Thu17Dec) "
                    "lies on the iris alone, where the cornea is, with a soft edge. Off = f51: on the whole eyeball, up to the lids")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_small_view_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item C: the zip wire's framed picture had ghost outlines round it): where Rare "
                    "shrinks its one view into a frame, that view is traced and steadied inside its own rectangle, its motion follows the "
                    "rectangle, and the rest is black as Rare has it (cleared after his picture, before his HUD). Off = f51: Rare's light there, the last pictures' edges round it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_terminator_first_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, C4: the flat-shaded boulder, Jungle 469): shadow rays of the surface seen leave from the "
                    "round surface its corners' normals describe (Hanika, as Cycles). The switch of 9 Dec stopped working there on 18 Dec, "
                    "when the rays' start moved to the traced surface. Only where the corners' normals agree with the triangle, and never "
                    "through another surface (the light leak that took the old switch out). Off = f55")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hand_self_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, C4: blocky dark wedges on Jo's hands, Bridge 355 / 356): where the round surface of her "
                    "first-person hands faces a light but the flat triangle under it faces away, the triangle's own few centimetres do not "
                    "shadow it. Off = f55")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_without_lamp_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, C5, the tester: yes): the Bridge's alcove lanterns that Rare gave no lamp light the room as the same "
                    "lanterns elsewhere on the level do (Rare's own lamp there: colour, strength, reach). Off = only the alcove is lit")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_lamp_follows_Mon21Dec, true, "Render",
                    "Full path tracing (Mon 21 Dec night, C5: shot alcove lanterns on the Bridge kept their light, mark 521; in Rare's own picture "
                    "the room dims when they are shot): a lamp we gave a lantern Rare left without one goes out with the lantern object. Only a "
                    "lamp that had a lantern object within 150 cm goes out, and only once that object is gone. Off = f60 (the lamp stays)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_window_lamps_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, C3: dark windows over the Nightclub's harbour, marks 393-395): sixteen of Rare's window "
                    "lamps were taken for fill lights and gave nothing; they light their windows as the lamps beside them do. Off = f55")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hand_shadow_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item B: odd angular shadows on Jo's first-person hands): the hands' and the "
                    "gun's shadow rays leave from the round surface their corners' normals describe, so no whole triangle goes dark at "
                    "the edge of their own shadow. Off = f51")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_bare_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night): water of Rare's that mirrors nothing (the Outpost's channels: moving ripples over a "
                    "lit colour, no reflection picture) reflects what is round it, as much as water does (2 % straight on, more at a "
                    "shallow angle), on Rare's own ripples. Off = as Rare drew it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sheet_rays_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, the Arena's podium without reflections): in a level without rooms the world's "
                    "one-sided pieces (pdz_pt_sheet_back_Fri18Dec) ask each ray which side it meets; the rays that take solid pieces "
                    "only (a reflecting surface's own material, the guides of Ray Reconstruction) skipped them all, so nothing there "
                    "reflected. They meet them from their seen side now. Off = f41 to f51")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_mirror_round_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item D: the cliffs in the Bridge's canyon water looked like a low-polygon "
                    "version): the level as reflections, water and glass show it is shaded with its corners' own smooth normals, as "
                    "Rare's picture shades it, and its shadow rays leave from that round surface. Off = f51: flat triangles")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lens_glass_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item B: sunglasses were flat grey): the piece of a head that Rare gave one even painted "
                    "reflection (the lenses of glasses) mirrors the room sharply, as glass does (4 % head-on, more at a slant), on top of Rare's "
                    "own painted one. Off = f51: as broad as Rare's dull highlight there, so no picture was left in it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_past_leaves_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item B: the gun in Jo's hand showed through the leaves in front of it): leaves and other "
                    "blended cut-outs in front of a character cover its reflection by their own see-through amount, as hair does. Off = f51")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_patch_blend_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item F3; with pdz_pt_bounce_rare_level_Fri18Dec): the places the contrast rule is kept in are "
                    "blended along the surface. Off = f40: square patterns on far mountains")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_bounce_place_blend_seen_only_Tue22Dec, true, "Render",
                    "Full path tracing (Tue 22 Dec, the cost of items 2a / 2b; with pdz_pt_bounce_place_blend_Tue22Dec and "
                    "pdz_pt_bounce_even_specks_Tue22Dec): the blend between the 8 places and the limit run only for the surface seen "
                    "(the trace pass), where the squares and the dark rock were. Surfaces met by reflections, the water and the "
                    "radiance cache read their place exactly as f65 did. Saves 0.2 to 0.8 ms a frame (most where water is in view). "
                    "Off = both in every pass (f66)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_frosted_pass_only_Tue22Dec, false, "Render",
                    "Full path tracing (Tue 22 Dec, item 2c, the Mansion's round frosted panes pale from the courtyard, marks 545-550; "
                    "with pdz_pt_frosted_panes_Thu10Dec): a frosted pane passes the light behind it whole, so it gives back none of the "
                    "light on its front (it took both whole: twice the light there is). Seen from outside a dark room the pane is dark, "
                    "as Rare's; seen from the room it shows the moon behind it as before. Off = f66")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_bounce_place_blend_Tue22Dec, 4, "Render",
                     "Full path tracing (Tue 22 Dec, item 2b, the square patches on the Bridge's ground and on far mountains): the level of "
                     "the bounced light is set place by place (2 m) from Rare's own light (pdz_pt_bounce_rare_level_Fri18Dec). A pixel near a "
                     "place's border read its neighbour now and then; Ray Reconstruction kept the commoner of the two levels on each side, so "
                     "the border showed as a sharp edge (the true mean has none). Here a point's share is interpolated between the 8 places "
                     "round it, the same for every sample of a pixel; a place with fewer than K samples counts by n / K, the rest from the 8 m "
                     "places round it. K = 64 << this (4 = 1024 samples). 0 = off (f65)")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_bounce_even_specks_Tue22Dec, 1, "Render",
                     "Full path tracing (Tue 22 Dec, item 2a: the dark rock under the Mansion's snow caps, marks 539 / 540; with "
                     "pdz_pt_bounce_rare_level_Fri18Dec): a dark place's bounced light comes partly as a few samples many times the place's "
                     "level, which Ray Reconstruction drops as specks, so the place came out darker than its light. A sample now counts at "
                     "most 2^n times its place's own traced mean, and the light cut off is given back evenly to every sample of the place "
                     "(the place's mean is kept). n = 1 .. 5 (2, 4, 8, 16, 32 times); 0 = off (f65)")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_say_program_Fri18Dec, "", "Testing",
                      "TESTING TOOL (Fri 18 Dec night): a material program (16 hex digits): the traced record of its pieces in the log, every 120 "
                      "frames; \"gun\": how the held gun's draws are tested against the depth")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_standin_cover_Fri18Dec, 0, "Render",
                     "Full path tracing (Fri 18 Dec night, item F2; OFF: it did not change the Bridge's slabs, which drawn pieces cast): a piece Rare keeps for its sun shadow map only (a simple stand-in for rocks or "
                     "buildings) casts a shadow only where nothing drawn stands within this many cm of its face: what is drawn casts its "
                     "own. 0 = f40: the stand-ins always cast (slabs and triangles of shadow on the Bridge's sandstone)")
    .range(0, 5000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sign_objects_light_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item D2: the red / orange sign Rare animates lit nothing): a sign whose glowing picture "
                    "Rare moves, and which is a model object of its own, is in the list of glowing surfaces that light the place, with what "
                    "it shows in each frame. Off = f40: only signs that are part of the level's walls")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_bulb_lamp_hue_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item G2: the Bridge's alcove lanterns lit their alcoves a cool grey-white): a flame-yellow "
                    "bulb Rare draws in one constant colour sends out light of the hue Rare gives this level's lantern lamps (the hue most of its warm "
                    "point lamps share), as bright as before. The bulb itself is drawn as Rare draws it. Off = f40: its own pale colour")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_own_hair_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item E1; needs pdz_pt_char_under_hair_Fri18Dec): Jo's own hair covers the reflections "
                    "behind it in third person too (her eyes in cover). Off = f40: her eyes' shine showed through her hair")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_start_on_traced_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item C): the rays of a point in the picture start from the traced surface under it, "
                    "not from the depth buffer's rounded point: the rounding, as large as a centimetre on near rock far from the level's "
                    "origin, differs at every camera angle and made the edges of grazing shadows jump for single frames while turning. "
                    "Off = the depth buffer's point (f40)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_sheet_back_Fri18Dec, 1, "Render",
                     "Full path tracing (Fri 18 Dec night, item B): in a level without rooms (the Arena) a piece of the world that Rare draws from one "
                     "side only is met by rays from that side only: the desert floor under the fight hangs 440 m over the opening cutscene's arena and "
                     "shut out its sun and sky. 1 = on, 0 = both sides stop rays, as before, 2 = (testing) the other way round")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_own_gun_inside_Thu31Dec, 2, "Render",
                     "Full path tracing (Thu 31 Dec): the player's hidden third-person body (and the gun it holds) is not met by a ray from "
                     "inside, so a ray that starts inside it leaves it: close to a wall her hidden gun went through the wall and its "
                     "cross-section there was black. From outside it still stops rays (her shadow, her reflection). Not her hair and "
                     "straps, not the first-person gun and hands, no other character. 2 = on: her insides are not met (seen by the owner: "
                     "right). 0 = as before. 1 = the other way round: her outside is not met (her reflection turns black; testing only)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gun_over_wall_Thu31Dec, true, "Render",
                    "Full path tracing (Thu 31 Dec): close to a wall a band across the first-person gun was drawn as the wall (the gun's own "
                    "depth there equalled the wall's distance, and the pixel was taken for the level). On = where the level is about to be "
                    "taken for a pixel nearer than 70 cm, the gun's own camera ray is asked first; where it meets the gun or the hands, the "
                    "pixel is the gun's. Off = as before, no extra ray")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_own_gun_wall_cm_Thu31Dec, 110, "Render",
                     "Full path tracing (Thu 31 Dec): while something solid of the level stands closer than this (cm) in front of the eye, "
                     "the player's hidden third-person gun, hands and forearms (what is more than 25 cm in front of the eye) cast no "
                     "shadow: the hidden gun goes through a wall she stands close to and threw a big shadow on it. Fades over 20 cm more. "
                     "Her head, trunk and legs still cast shadows; her reflection keeps the gun. 0 = as before, no extra ray is sent")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_start_depth_round_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item B: patches of shadow that flashed on far walls while the camera turned): the depth "
                    "buffer's rounding puts a far surface some centimetres off, by the square of its distance and differently every frame; "
                    "where it lay behind the traced wall, the wall shadowed itself. On = a pixel's rays start in front by that rounding, "
                    "and what is traced this frame alone is placed by its exact distance, as the kept level is. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_trace_room_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item 4): characters and third-person guns reflect the REAL room. Where and how much "
                    "stay Rare's (its weight x its mask x its rise at the edges, added on top of the lit colour as Rare adds its painted "
                    "picture; as sharp as Rare's gloss there); what is reflected is traced. Rare's painted picture is not drawn for them "
                    "then. Off = Rare's painted picture (pdz_pt_char_rare_picture_Wed16Dec)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_real_strength_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item H: Jo's suit almost looked silver): with pdz_pt_char_trace_room_Fri18Dec a suit or "
                    "armour reflects the real room no more strongly than plastic or lacquer does (4 % of the light head-on, rising at a "
                    "slant); where is still Rare's mask, how sharply Rare's gloss. Off = Rare's weight, made for its dim painted picture (f38)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_under_hair_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item H): a character's hair covers the reflections behind it (the suit's, the eyes', the "
                    "lips') by its own see-through amount. Off = they show through the hair (f38)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_back_sheet_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item C1: black bands on the Mansion's silk curtain): the back of a sheet Rare draws is lit "
                    "on the side the eye sees, as Rare's light programs do; the stored direction there points into the wall. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_cloth_self_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item C1: black bands on the Mansion's silk curtain): cloth Rare sways in the wind does not "
                    "shadow itself within 30 cm, as a leaf does not (its front and back sway through each other by a hair's breadth; Rare "
                    "never shows the one behind). Its shadow on everything else stays. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_bounce_rare_lit_Fri18Dec, false, "Render",
                    "Full path tracing (Fri 18 Dec, contrast; for the tester to judge, needs pdz_pt_bounce_rare_level_Fri18Dec): Rare adds its "
                    "lights as screen values, so its even light brightens a LIT surface by more than a physical sum gives (Rare's moonlit "
                    "snow and lamp-lit walls are brighter than ours). On = where direct light falls, the traced bounced light is raised to "
                    "what Rare's own sum gives there; the dark is untouched. Still traced light (it keeps its shape), only its amount is "
                    "Rare's. Off = a lit surface's bounced light is never above its traced strength")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_glass_seen_only_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, contrast): one source per light on a level with no lights table (the multiplayer maps). "
                    "A lamp's own glass (a piece drawn by one of Rare's lamp-table programs: its glow follows the lamp's state in Rare's "
                    "vertex-light table) only shows and is seen in mirrors; Rare's placed lamps are its light. Before, the glass lit the "
                    "room as a second lamp (the Facility's cavern: grey where Rare's is dark blue), and a piece holding several lamps "
                    "switched all its light on or off when one lamp changed. Off = lamp glass gives light")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_glass_by_lamp_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item D2; needs pdz_pt_lamp_glass_seen_only_Fri18Dec): lamp glass is told surface by "
                    "surface. One piece of Rare's can hold a street's lamps and its neon signs: only the glass at one of Rare's placed "
                    "lamps (within the distance that lamp keeps its full strength, at least 40 cm) leaves the light to that lamp; a "
                    "neon sign's tubes light their surroundings. Off = f40: the whole piece only shows (the green arrow of the Urban map "
                    "lit nothing)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_scaled_live_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec night, item D2): a lamp or neon sign whose glow Rare switches through its vertex-light table gives "
                    "the light it shows in THIS frame. Off = f40: its state was read again every 120 frames")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_glass_core_Fri18Dec, false, "Render",
                    "Full path tracing (Fri 18 Dec, contrast): one source per light where no lights table has decided it (the multiplayer "
                    "maps). A glowing surface within the distance up to which Rare's own lamp keeps its full strength (Rare's number for "
                    "that lamp, at most 3 m) is that lamp's own glass and gives no second light: the lamp is its light. Before, only "
                    "glass within 40 cm counted, and the Facility's wall lamps (glass 23 to 38 cm from the lamp, and wider than that) "
                    "lit the room twice. Lamps with a table row keep the table's verdict. Off = the 40 cm zone everywhere")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_scaled_mean_Fri18Dec, false, "Render",
                    "Full path tracing (Fri 18 Dec, contrast): a lamp-glass piece whose vertices have MIXED lamp values (several lamps in "
                    "one piece) glows by the mean of those values. Before, such a piece gave no light at all, and it went from all its "
                    "light to none when one of its lamps changed value: the Facility's cavern jumped between two light levels. Off = a "
                    "mixed piece gives no light")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_fill_lights_Sun06Dec, false, "Render",
                    "Full path tracing: Rare's fill lights (placed lights with no highlight, standing in for bounced light) light the "
                    "traced scene too. Off = left out (the bounces stand in for them)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_where_unlit_Sun06Dec, false, "Render",
                    "Full path tracing: a glowing surface gives light only where none of Rare's placed lights reaches it (where one "
                    "does, Rare's light is the light of that place and the glow is seen only)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_glow_skip_Sun06Dec, "", "Render",
                      "Full path tracing (testing): Rare's material programs (16 hex digits, separated by spaces) whose glow "
                      "gives no light in the traced scene (they still glow on screen)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_one_pass_Sun06Dec, false, "Render",
                    "Full path tracing: Rare's glow cards met by a reflection's ray add their light in the same pass (up to four), "
                    "instead of a new ray sent on from each card (the same light, fewer rays)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_light_probe_Sun06Dec, 0, "Render",
                     "Full path tracing (testing, with pdz_pt_log): each time this changes to a new value above 0, every placed light of "
                     "the level is probed once by 64 rays: the nearest surface, the nearest glowing surface; the log lists the lights "
                     "with no fixture or glow near them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_reference_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 1): the REFERENCE picture. No Ray Reconstruction and no smoothing filter: "
                    "every frame's light and reflections are added up (up to 1024 frames) while the camera stands still, and "
                    "start again when it moves. Slow to clear, exact when cleared: the picture the real-time one is measured "
                    "against. Off = real time")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_census_Mon07Dec, 0, "Render",
                     "Full path tracing (testing, with pdz_pt_log): each time this changes to a new value above 0, the level's "
                     "census for the data tables is logged once: every placed light, every material program's own values, and "
                     "every glowing piece (where it is, its area, its glow). Changes nothing on screen")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_surface_census_Mon07Dec, 0, "Debug",
                     "Full path tracing (rebuild part 3, testing tool, read only): while 1, the traced pieces under a 64 x 36 grid "
                     "of the picture (twice a second) are matched to Rare's collision surface there (Rare's own ray, the bullets' "
                     "layer); back to 0: one log line per piece and per program with how often each surface was met")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_material_readout_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 3, testing tool): the material under the crosshair, shown live in "
                    "pdz_pt_material_under_crosshair_Mon07Dec (and logged with each F12): program, piece, the table's kind and its "
                    "source, Rare's impact surface, gloss / roughness, base colour")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_material_under_crosshair_Mon07Dec, "", "Render",
                      "Full path tracing (testing tool, written by the game with pdz_pt_material_readout_Mon07Dec on): the material "
                      "under the crosshair. Typing here changes nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_material_set_Mon07Dec, 0, "Render",
                     "Full path tracing (testing tool, with pdz_pt_material_readout_Mon07Dec and the data tables on): set the material "
                     "under the crosshair, saved into the materials table (pt_data, materials_Mon07Dec.toml) at once (a dated backup first), seen at once; "
                     "goes back to 0 when done. 1 = its PROGRAM metal, 2 = program non-metal, 3 = program glass, 4 = this PIECE "
                     "only metal, 5 = piece non-metal, 6 = piece glass, 7 = clear my choice for the program, 8 = clear it for the piece")
    .range(0, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_light_candidates_Sun06Dec, 16, "Render", // (Sun 6 Dec: 16 proven at the club)
                     "Full path tracing: in a place with more of Rare's lights than this, the light for a point is picked among this "
                     "many drawn at random from them, weighted the same way (the same light on average, a fixed cost; 0 = every light)")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_shadows_Sun06Dec, false, "Render",
                    "Full path tracing: lamps with Rare's moving light pattern that are no spotlights (a flame in a stone "
                    "lantern, hanging lamps) are shadowed by what stands near them (the lantern's posts and roof edge, a "
                    "pillar) like other lamps; only the lamp's own size stays free. Off = nothing within "
                    "pdz_pt_full_fixture_cm_Thu03Dec of such a lamp casts its shadow")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 9 Dec, track A, the owner 06:58: the lanterns cast no shadow lines from their four posts) Rare's flame lamps (a point light
// with a pattern on every side: the stone and hanging lanterns) sent their shadow rays to a point of the lantern's glowing
// paper, so the light left from the whole shade, outside the posts. With this on the light is a candle: a small sphere at
// Rare's own light position inside the housing; the posts, roof and foot shadow it, the glowing paper / panes let it out.
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_candle_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec): Rare's lantern flames (lamps with a pattern on every side) are small "
                    "candle-sized lights at Rare's own light position inside the lantern: its posts, roof and foot cast "
                    "shadow lines round it, its glowing paper or panes let the light out. Rare's reach and strength are kept. "
                    "Off = the light leaves from the lantern's glowing shade (soft, no post shadows)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_lantern_candle_cm_Wed09Dec, 3.0, "Render",
                      "Full path tracing (Wed 9 Dec), with pdz_pt_lantern_candle_Wed09Dec: the candle's radius in cm (the "
                      "post shadows' softness); the space free of shadow round it is this plus 3 cm")
    .range(0.5, 20.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 9 Dec night, the owner 17:56 / 17:57: lanterns, item 6) the candle where the fire is
// (Wed 16 Dec, B2) 6 cm: Rare's drawn lantern flame is about 12 cm wide (33 pixels at 455 cm, Mansion mark 21). 1 = f30: a point,
// whose shadows are hard black wedges
REXCVAR_DEFINE_DOUBLE(pdz_pt_lantern_flame_cm_Thu10Dec, 1.0, "Render",
                      "Full path tracing (Thu 10 Dec), with pdz_pt_lantern_flames_Wed09Dec: the candle's radius in cm at the "
                      "flame: 6 cm, the width of the flame Rare draws (1 cm until f30: hard wedges; the old candle switch keeps "
                      "pdz_pt_lantern_candle_cm_Wed09Dec)")
    .range(0.5, 20.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_flicker_after_rr_Thu10Dec, false, "Render",
                    "Full path tracing with Ray Reconstruction (Thu 10 Dec): Rare's live lamp flicker (a lantern's lamp steps "
                    "between two strengths about every frame, +-7 %) shown as Rare shows it, frame by frame. Every filter over "
                    "time (Ray Reconstruction's history, the game's own) averages a lamp that changes each frame flat, so "
                    "the lamp is traced at its steady strength and, after Ray Reconstruction, each pixel gets the change of "
                    "that lamp's own traced direct light there (its shadow ray included) x the surface's colour x this "
                    "frame's exposure. Only plain lamps (no projected picture). Off = steady lamps, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_flame_at_lamp_height_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec), with pdz_pt_lantern_flames_Wed09Dec: the candle goes to the flame's place across "
                    "but keeps Rare's lamp's HEIGHT (most sit about 10 cm above the emitter's foot, where a flame's light is). At "
                    "the emitter's foot the lantern's own floor hides the ground below (the bridge deck pools went). Off = at the foot")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_flames_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec night): each Mansion lantern's light is placed AT ITS FLAME (Rare's 4fire1 "
                    "fire emitter, the place the fire sound plays from: one per lantern) and drawn as a candle there "
                    "(radius pdz_pt_lantern_candle_cm_Wed09Dec): the lamp of Rare's nearest to the flame (within 90 cm, "
                    "most sit about 10 cm above it) moves onto it, so the lantern's own posts, frame and roof cast their "
                    "shadow lines round it. Only those lamps; Rare's strength, colour and reach are kept. Off = Rare's "
                    "lamp place and today's rule (pdz_pt_lantern_candle_Wed09Dec)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rtxdi_Sun06Dec, false, "Render",
                    "Full path tracing: the direct light of Rare's lamps and of the level's glowing surfaces by NVIDIA RTXDI "
                    "(ReSTIR: each pixel keeps the best light it found and shares it with its neighbours and the next "
                    "frame), one shadow ray a pixel. Much less noise where many lights reach. Needs a build with RTXDI")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_rtxdi_candidates_Sun06Dec, 16, "Render",
                     "Full path tracing with RTXDI: lights each pixel looks at before it picks one (more = less noise, more GPU time)")
    .range(1, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_restir_di_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 2): NVIDIA RTXDI's ReSTIR DI for the lamps and glowing pieces, reading the data "
                    "table (pdz_pt_data_tables_Mon07Dec): a lamp is picked by the table's intensity (a lamp the table turns off is "
                    "never picked), with RTX Remix's numbers for Ray Reconstruction (3 first picks, 2 neighbours, 2 more where the "
                    "picture is new, history 4, a new neighbour order every frame). Turns RTXDI on by itself. Off = the current "
                    "light sampling (or pdz_pt_rtxdi_Sun06Dec's own numbers)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_restir_di2_Mon07Dec, false, "Render",
                    "Full path tracing (part 6): ReSTIR DI done properly (NVIDIA RTXDI as its own sample uses it). Every lamp and "
                    "every glowing triangle in one light list; each pixel's first picks come from NVIDIA's world-space light "
                    "cells (ReGIR: the lights that matter near that place); one more pick along the surface's own directions; "
                    "the picks shared over frames and neighbours; a shadow answer reused for a few frames. Turns RTXDI on by "
                    "itself. Off = the current light sampling. Measured at the club's mark #95: about a quarter less noise in "
                    "the lamps' and glowing surfaces' light, for about 8 ms")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_restir_di2_candidates_Mon07Dec, 8, "Render",
                     "Full path tracing, pdz_pt_restir_di2_Mon07Dec: lights each pixel looks at before it picks one (NVIDIA's sample: 8)")
    .range(1, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_restir_di2_history_Mon07Dec, 20, "Render",
                     "Full path tracing, pdz_pt_restir_di2_Mon07Dec: how many frames' worth of picks a pixel keeps (NVIDIA's sample: 20)")
    .range(1, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_restir_di2_cell_cm_Mon07Dec, 100, "Render",
                     "Full path tracing, pdz_pt_restir_di2_Mon07Dec: the smallest light cell's size in cm (NVIDIA's sample: 1 m); "
                     "the cells grow with distance from the camera and reach about 72 times this")
    .range(10, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_restir_di2_parts_Mon07Dec, 7, "Render",
                     "Full path tracing, pdz_pt_restir_di2_Mon07Dec (testing: which parts are on, added up). 1 the world-space "
                     "light cells (off: lights picked by power alone, as the first try), 2 one pick along the surface's own "
                     "directions, 4 shadow answers reused (up to 4 frames, 16 pixels), 8 the glow map read for every candidate "
                     "(off: the piece's strength, as the first try), 16 the power list reweighed by each light's real strength, "
                     "32 the neighbours' order changed every frame. 63 = all. 7 is what measured best (8 costs ~30 ms and "
                     "gives nothing more; 16 and 32 add noise). 64 = (Mon 7 Dec, TRACK B, step 6, with "
                     "pdz_pt_light_areas_Mon07Dec) the glowing objects' candidates come from the surface's own area's "
                     "list (4 a pixel), not from the level-wide power list or the cells: 71 = 7 with that. (TRACK B, the "
                     "ReSTIR check against NVIDIA's own settings, RESTIR_CHECK_Mon07Dec.md:) 128 = NVIDIA's boiling "
                     "filter (a pick far above its 16 x 16 block's average weight is dropped; strength 0.2), 256 = a "
                     "glowing triangle is picked by its own mean glow (its glow map over the triangle), not its piece's "
                     "glow colour, and constant-glow triangles count, 512 = NVIDIA's stratified neighbour offsets, "
                     "1024 = its visibility shortcut (no check ray for a pick reused from the same pixel), 2048 = (Tue 8 "
                     "Dec) NVIDIA's rule against numbers that are not finite, where our own code did not have it: a "
                     "pick's light that is not a finite number is left out (and the pick dropped), and a camera cut "
                     "or teleport (more than 3 m or 60 degrees in a frame) drops last frame's picks")
    .range(0, 4095)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_noise_measure_Mon07Dec, 0, "Render",
                     "Full path tracing (part 6, testing, with pdz_pt_log): the noise measurement. Each time this changes to a new "
                     "value above 0, and once the camera has stood still for 40 frames, that many frames are measured: how much "
                     "each source of light changes from frame to frame in what Ray Reconstruction is given (lamps, glowing "
                     "surfaces, sun / moon, bounced light, reflections, and the whole input), one pixel in 16. The log gets the "
                     "table. Costs four more traces a frame while it measures; nothing when 0")
    .range(0, 512)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_lights_Sun06Dec, false, "Render",
                    "Full path tracing: Rare's glowing surfaces (screens, panels, signs: its glow maps) light the scene as "
                    "lights of their own, picked by how bright and how near they are, each with a shadow ray, instead of "
                    "only when a bounced ray happens to meet one. Less noise near glowing surfaces. Glow cards and lamps' "
                    "own shades are not in it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_restir_Sun06Dec, false, "Render",
                    "Full path tracing: ReSTIR for Rare's placed lights: each pixel keeps its light pick from frame to "
                    "frame (where the same surface is seen), and a light whose shadow ray was blocked is passed over "
                    "next time. Less noise where several lamps reach a spot or the brightest is hidden. Off = a fresh "
                    "pick each frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_letterbox_Sun06Dec, true, "Render",
                    "Full path tracing: pictures with bars above and below (cutscenes) are traced too, the camera covering only "
                    "the part between the bars. Off = such pictures keep Rare's light")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 22 Dec, T4 gold, D2; the owner 19:15 / 19:18, mark 596: "the black bars of a cutscene are not black ... I think the bars changed when I
// pressed Delete") Rare copies only the band between the bars into his picture textures; the rows above and below keep whatever was
// copied there last. The traced frames cleared them in the Ray Reconstruction target only, and in Rare's copy only while the band was
// exactly the camera's part (his copy is rounded out by up to 10 rows, so that never matched once the bars had settled).
REXCVAR_DEFINE_BOOL(pdz_pt_letterbox_copy_bars_Tue22Dec, true, "Render",
                    "A letterboxed picture (cutscenes): in every copy Rare makes of the band between the bars, the rows above and below it "
                    "in the texture copied into are made black, every frame, with path tracing on or switched off by the test key. Only in a "
                    "session started with path tracing on. Off = f67 (an old picture could stay in the bars after a switch)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_letterbox_dirty_Tue22Dec, 0, "Testing",
                     "TESTING TOOL (Tue 22 Dec): each change to a new value paints the bars of every band copy of one frame magenta "
                     "instead (an old picture left in the bars, made on purpose): with pdz_pt_letterbox_copy_bars_Tue22Dec on it must "
                     "be gone on the next frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_inset_Sat05Dec, true, "Render",
                    "Full path tracing: the inset view (a second camera Rare draws into a corner of the picture) is traced too, "
                    "with its own camera, its own light and its own denoiser history. Off = the inset keeps Rare's light")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_inset_rare_Mon21Dec, true, "Render",
                    "Full path tracing (Mon 21 Dec night, C9: the kill / alarm inset was much noisier than the main picture, the owner 19 Dec "
                    "and 20 Dec): the inset view keeps Rare's own light, clean and free; the main picture stays traced. Off = the inset "
                    "traced with its own denoiser history (f61)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_single_pass_cut_Sat05Dec, false, "Render",
                    "Full path tracing: the pieces Rare draws in one pass with a program that kills its pixels by a texture's alpha "
                    "(three programs) are cut out by that texture for the rays too, like the surface-pass cut-outs. Off = they are "
                    "solid for the rays. Read at each draw: a piece changes when it is next taken into the traced scene")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_second_slot_Sat05Dec, true, "Render",
                    "Full path tracing: a second texture coordinate per vertex in the traced scene, taken from Rare's material-pass "
                    "draw, for the gloss maps, reflection masks and glow maps Rare reads with another coordinate than the colour's "
                    "(and for pieces with a constant colour, which kept no coordinate). Off = those maps are read with the colour's "
                    "coordinate or left out")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_colour_coord_Sat05Dec, true, "Render",
                    "Full path tracing (needs pdz_pt_second_slot_Sat05Dec): a piece whose surface draw gave the traced scene no texture "
                    "coordinate (its surface program reads no texture) takes the coordinate of its colour texture from Rare's "
                    "material-pass draw. Off = such a piece's colour texture is read with whatever the surface draw's first "
                    "interpolator held")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_water_pixel_Fri04Dec, true, "Render",
                    "Full path tracing: every pixel of Rare's water gets its own traced reflection, by its own ripples. Off = "
                    "the reflection is traced into a small picture first, which the water looks up (as Rare's own does)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sharc_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B, step 3): NVIDIA's SHaRC radiance cache, as Cyberpunk uses it. A grid "
                    "in the world keeps, per small cell, the light a surface there sends back, averaged over frames; a few "
                    "paths a frame (4 % of the picture's pixels) keep it filled. The picture's own paths END in it at the "
                    "first surface they meet far enough away (before: up to 4 bounces, each with its own shadow rays), and "
                    "so do ROUGH reflections' rays. Less noise in the bounced light, fewer rays. Needs a build with "
                    "PDZ_SHARC_SDK and a graphics card with shader model 6.6. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_objects_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B, step 4): ONE LIGHT PER GLOWING OBJECT. Rare draws all the neon strips, "
                    "signs and lit windows of one material in a large part of a level as one piece (up to 137 m across). Here "
                    "each piece of the level is split into its objects (a strip, a sign, a window; long ones cut into lengths "
                    "of 3.5 m), and each object is one light: its real shape, Rare's glow colour times the measured mean of "
                    "its glow map. Every surface a path meets picks one of them and sends one shadow ray; the glowing "
                    "surface itself is then seen only (in the picture and in mirrors), a bounce that happens to meet it "
                    "takes no light from it. Takes a few seconds after a level starts (the pieces are read back and "
                    "measured once). Best with pdz_pt_light_areas_Mon07Dec. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_nee_cache_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B): RTX Remix's NEE cache for glowing surfaces (Remix's own code, "
                    "adapted). The level is divided into cells (small near the camera, larger further off) and each cell "
                    "LEARNS which of Rare's glowing triangles light it: every time a ray finds one, the cell notes it. "
                    "Each pixel then aims one shadow ray at a triangle its cell has learnt, instead of waiting for a "
                    "bounce ray to hit a small strip light by chance: far less grain in rooms lit by neon, signs and "
                    "screens. The amount of light is the same on average (each find is weighed against the bounce ray "
                    "that could have found it). Takes about a second to learn a new place. Not used with "
                    "pdz_pt_rtxdi_Sun06Dec or pdz_pt_glow_lights_Sun06Dec (they bring that light themselves). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_lobe_choice_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B): reflections, RTX Remix's lobe choice. A surface that barely "
                    "reflects (a painted wall, cloth) does not need a reflection ray every frame: the ray is sent as often "
                    "as the surface's reflection matters against its own colour (Remix's rule and numbers: never less "
                    "than about one frame in five, a mirror every frame) and counted that much stronger, so the light is "
                    "the same on average. Saves ray time on every rough surface; Ray Reconstruction has a little more "
                    "grain to clean in their faint reflections. Off = a ray every frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_roulette_Mon07Dec, true, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B): reflections, RTX Remix's Russian roulette. After the first "
                    "thing a reflection's ray meets, the path goes on (a mirror seen in a mirror, what lies behind glass "
                    "seen in a reflection) only with the chance that it still carries light worth having (Remix's rule: "
                    "the light it carries, at most 9 times in 10), counted that much stronger: the same light on "
                    "average, fewer rays in dim reflections. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_hit_distance_Mon07Dec, false, "Render",
                    "Full path tracing with Ray Reconstruction (Mon 7 Dec, TRACK B): RTX Remix's way of telling Ray "
                    "Reconstruction how reflections move: the length of each reflection's ray and the camera's matrices, "
                    "and it works the motion out itself (Remix: 'to reduce ghosting'), also when "
                    "pdz_pt_gun_mirror_guides_Mon07Dec is on. Off = the reflection motion we work out is given where the "
                    "other switches say so")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_rough_demod_Mon07Dec, false, "Render",
                    "Full path tracing with Ray Reconstruction (Mon 7 Dec, TRACK B): RTX Remix's roughness demodulation. "
                    "The reflectance guide is raised on smooth surfaces and lowered on rough ones (Remix's numbers 0.15 and "
                    "1.5), so Ray Reconstruction keeps the difference between polished and dull parts of a surface (a worn "
                    "floor's shiny and matt patches) instead of smoothing it away. Off = the plain guide")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_share_cap_Sun13Dec, false, "Render",
                    "Full path tracing (Sun 13 Dec, the owner's \"cel shading glitch\", marks 196 / 327): a traced reflection takes off "
                    "the surface's own colour at most the light it brings back. Rare ADDS its highlight and painted reflection to the "
                    "lit paint and never takes any light away; the share rising to 3/4 at a grazing angle took 3/4 of the paint off "
                    "seams and ribs that mirror little, which drew black comic-book edges. Off = the full share is taken whatever "
                    "the reflection brings")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_fog_share_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec night, the tester's mark 196): the share of a surface that its traced reflection "
                    "replaces is taken out of the surface's part of Rare's colour only, not out of Rare's fog over it. Off = "
                    "taken out of both: seams and ribs seen at a grazing angle inside fog read as black ink lines (Datacore lab "
                    "corridor). Where there is no fog nothing changes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_refl_side_Sat12Dec, 0, "Render",
                     "Full path tracing (Sat 12 Dec, the rocket wedge): which side a reflecting surface faces, for its reflection "
                     "and Ray Reconstruction's guides. Rare keeps two parts of a direction; the side fix (pdz_pt_full_normal_fix) "
                     "chooses the third's sign, and on a surface seen edge-on from below (the Datacore rocket under its fins) "
                     "its choice sent the reflection into the object: hard black wedges. 0 = as before, 1 = Rare's own direction "
                     "only where the side fix's would send the reflection below the surface's own triangle, 2 = (testing) Rare's "
                     "own direction everywhere, for the reflection and the guides (changes floors' and walls' reflections too), 3 = as 1 "
                     "but only where that reflection first meets the back of a triangle (inside an object), 4 = (testing) the "
                     "other winding")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Sun 13 Dec, overnight chain) every switch below is OFF and NOT in the preset (pdz_pt_recommended) until it passes its proof
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_still_Sun13Dec, false, "Testing",
                    "TESTING (Sun 13 Dec, Part 3, jungle mark 342: the flicker strobes the bump detail): Rare's flicker changes only a "
                    "lamp's STRENGTH. The change laid on after Ray Reconstruction is that lamp's light at the pixel x Rare's factor, "
                    "and that light was traced from a new random point of the flame with a new shadow ray every frame, so the bumps' "
                    "shading jumped each frame. On: the same point of the flame every frame (the light the change scales does not "
                    "change), so only the brightness flickers. Off = a new point each frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_flat_Sun13Dec, false, "Render",
                    "Full path tracing (Sun 13 Dec, Part 3, jungle marks 341 / 342): Rare's lamp flicker changes a lamp's light EVENLY "
                    "over a wall (Rare's own picture, one flicker step: the change is smooth, the stone's bumps keep their shading). Ours "
                    "laid the change on with the bump map's normal, so each step lit the bumps facing the lamp and the relief strobed. "
                    "On: the change follows the surface's own shape (its normal from the depth, no bump map) and the same point of the "
                    "flame every frame: only the brightness flickers. Off = the bump normal and a new flame point each frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_near_cheap_Sun13Dec, false, "Render",
                    "(Sun 13 Dec overnight, Fix 1: the frame-rate drop up close) The after-RR lamp flicker asks 'is this the gun?' (a ray "
                    "from the eye for every pixel nearer than 70 cm, and again for each of its 25 share taps) only where a flickering lamp "
                    "reaches the pixel's light cell: elsewhere its change is nothing, so the picture is the same. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_water_fog_Mon21Dec, false, "Testing",
                    "TESTING (Mon 21 Dec night, C2): the traced picture of water mixed after Rare's fog is all fog colour")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_sky_fog_Sun20Dec, true, "Render",
                    "Full path tracing (Mon 21 Dec night, C2: the Bridge's far sea not hazed, marks 524 / 525): the sky that water reflects "
                    "gets Rare's fog over the stretch from the eye to the water, as a reflected cliff already did (water whose picture "
                    "Rare mixes in after his own fog). Off = the reflected sky unfogged: the far sea dark and clear")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_zoom_own_motion_Sun20Dec, true, "Render",
                    "Full path tracing (Mon 21 Dec night, C1: the zoom blur): while the view zooms (its projection changes from one "
                    "frame to the next), Ray Reconstruction is given our own motion (last frame's view and projection) instead of "
                    "Rare's motion picture, which leaves the zoom out. Off = Rare's motion picture as before (the picture smears "
                    "outwards while zooming)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gun_pane_motion_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, 3.1): the see-through glass of the gun in Jo's hands (the RCP-90's magazine) tells Ray "
                    "Reconstruction that it moves with the gun, and what it mirrors as a mirror the camera carries. Off = it was taken "
                    "for a pane standing still in the world half a metre from the eye: its lines slid off the gun as she crouched, "
                    "turned or walked")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_seethrough_near_Sun13Dec, false, "Render",
                    "(Sun 13 Dec evening, testing, off) The riot shield: Ray Reconstruction's guides at a see-through first-person piece "
                    "(Rare's final depth nearer than 75 cm over the world in its G-buffer) are the world's behind it, not the plate's.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_share_Sun13Dec, false, "Render",
                    "Full path tracing (Sun 13 Dec evening, jungle marks 341 / 342, Mansion lanterns): Rare's lamp flicker steps a "
                    "lamp's light, so every pixel that lamp lights steps by the SAME factor and the relief keeps its shading. The "
                    "change laid on after Ray Reconstruction is now the picture x the lamp's share of the light there (taken over a "
                    "few pixels, depth-matched), with the flat normal and the same flame point. Before: the lamp's light x the "
                    "diffuse guide was added, which lit the bumps (embossed strobe). Needs pdz_pt_lamp_flicker_after_rr_Thu10Dec")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_pace_Sun13Dec, false, "Render",
                    "Full path tracing (Sun 13 Dec, the tester 01:05 'the flame flicker looks like a strobe'): Rare's lamp flicker and "
                    "its firework burst lights at Rare's own pace. Rare's game changes them once a game frame, made for 30 frames "
                    "a second; at 60-120 frames they ran 2-4 times too fast. On: the flicker takes Rare's value once every 1/30 s "
                    "of time and eases to it over that step (no jump on a frame); a burst fades over the time Rare's frames give "
                    "it at 30 a second (24 steps = 0.8 s), at any frame rate. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_log_Sun13Dec, false, "Render",
                    "Full path tracing (testing, Sun 13 Dec): every frame, the time, the nearest flickering lamp's value from "
                    "Rare and the value shown, and each burst light's Rare value and the value shown (pdz_pt_flicker_log lines)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 15 Dec day, item 3b: the Mansion lanterns, the owner's marks 384-388 and his 07:20 note 'up close 41-42 fps v 69-76')
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_lit_only_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day), with pdz_pt_lamp_flicker_after_rr_Thu10Dec: a flickering lamp that gives "
                    "no light at a pixel's point (beyond its reach, outside its cone, behind the surface) sends no ray for it, "
                    "and where no lamp gave a change the flicker share's 25 reads are skipped. The picture is the same; the "
                    "pixels near a lantern cost less. Off = every flickering lamp of the cell sends its rays for every pixel")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_scale_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day), with pdz_pt_flicker_share_Sun13Dec: Rare's lamp flicker as a change of "
                    "brightness alone. Each pixel of Ray Reconstruction's picture is scaled by Rare's factor x the lamp's share of "
                    "the light there; the share is Rare's own unshadowed light of that lamp (as Rare's lamps are) x the surface's "
                    "colour around the pixel over the picture around it, never more than the whole picture. No ray is sent, so no "
                    "shadow edge of the flicker's own is drawn over the picture (the stippled line along the lantern frame's "
                    "shadow that jumped every frame), the shadow's shape cannot move, and the cost close to a lantern is a few "
                    "reads. A place the lamp is shadowed from steps with the picture there, by no more than Rare's own "
                    "(unshadowed) flicker. Off = the lamp's traced light with its own shadow ray to one point of the flame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_meter_steady_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day), with pdz_pt_lamp_flicker_after_rr_Thu10Dec: a flickering plain lamp's "
                    "colour is given to the tracer at its steady value (Rare's live colour / Rare's own factor), as its strength "
                    "already is. The exposure meter worked out Rare's light level from the lamp's LIVE colour against the traced "
                    "picture's steady one, so the exposure of the whole picture stepped with every lantern step, on top of the "
                    "lamp's own change that is laid on after Ray Reconstruction (stronger and wider than Rare's flicker, which "
                    "changes the lamp's own light alone). Off = the lamp's live colour")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_near_window_Thu17Dec, false, "Render",
                    "Full path tracing (Thu 17 Dec, the tester Sun 13 Dec 00:43, mark 317: 'go close to scenery and the path tracing disappears'): "
                    "a surface nearer than 70 cm is the world when the traced scene has a surface at that distance, whatever stands before "
                    "it. Before, the first thing the eye's ray met had to be that surface: in multiplayer that is the player's own "
                    "body. See-through pieces count by their texture; the gun, the hands and Jo's hidden body never do")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_near_draws_Sun13Dec, false, "Render",
                    "Full path tracing (Sun 13 Dec, the tester 00:43 'go close to scenery and the path tracing disappears'): a "
                    "surface nearer than 70 cm is the world when the eye's ray meets the traced scene there. That ray skipped "
                    "every see-through (alpha-tested) piece, to keep clear of the first-person gun, so a close wall or crate "
                    "with such a material was taken for the gun and kept Rare's light. On: the ray takes see-through pieces "
                    "by their texture as every other ray does, and leaves out only the gun and hands and Jo's hidden body, "
                    "known by their own draws (Rare's first-person drawer and the gun's own depth range mark their pieces "
                    "when they are captured). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_coat_mirror_Sun13Dec, 0, "Render",
                     "Full path tracing (Sun 13 Dec, the tester 00:50 'lenses lost their full reflection'), with "
                     "pdz_pt_coat_gloss_Sat12Dec: where Rare's own gloss says a true mirror (its exponent at "
                     "pdz_pt_full_reflection_mirror_Thu03Dec, 128, or above) the softness of Rare's small painted reflection "
                     "picture does not blur the coat's reflection. 1 = by the coat's own reading of Rare's gloss (the patch "
                     "the size of a hand), 2 = by that or the pixel's own exponent. 0 = as before")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_water_frame_Sun13Dec, 0, "Render",
                     "Full path tracing (Sun 13 Dec, the water job: the docks' chrome mirror, mark 319), with "
                     "pdz_pt_water_normal_world_Thu10Dec: which way Rare's rippled water normal points. Rare's water programs weigh "
                     "their reflection by (1 - n.z)^2: n.z is the water's own UP (the surface's frame, z up), not the world's y. "
                     "Read as a world direction (y up) a level sea's normal lay along the water: a standing mirror. 1 = the "
                     "surface frame (x, z, y) into the world, 2 = (x, -z, y) (the other handedness), 0 = as before. "
                     "3 = RARE'S OWN SPACE (read from its sea and pool programs: the ripple normal is built in the VIEW's space, "
                     "like the position beside it, from a base normal of which only x and y are passed on, z rebuilt as "
                     "+sqrt(1 - x^2 - y^2), i.e. always towards the camera): the normal stays a view direction (whatever "
                     "pdz_pt_water_normal_world_Thu10Dec says) and, where the water is level and the camera looks UP (the "
                     "water's true up then points away from the camera), z gets back the sign Rare's rebuild took from it")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_combine_albedo_Mon07Dec, false, "Render",
                    "Full path tracing with Ray Reconstruction (Mon 7 Dec, TRACK B): RTX Remix's combined albedo. Where one "
                    "pixel shows two surfaces (a pane of glass and what it mirrors, water and what it mirrors), Ray "
                    "Reconstruction's colour guides are the two surfaces' colours added, as Remix adds them, so the "
                    "mirrored picture's detail is kept as detail. Needs pdz_pt_delta_layers_Mon07Dec for glass. Off = "
                    "glass: the two shared out by how much each shows; water: a plain grey guide")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_char_lamps_Tue08Dec, 0, "Render",
                     "Full path tracing (Tue 8 Dec, TRACK B, the character pass: the lamp grain on characters; 0 = off): the lamp "
                     "that lights a point is picked among EVERY lamp of its place, each weighed by its light there, instead of "
                     "among 16 drawn at random (pdz_pt_light_candidates_Sun06Dec). The same light on average, far less grain where "
                     "a place has many lamps (the Nightclub: up to 96; the grain on Jo's skin there). 1 = on characters and other "
                     "moving models and the first-person gun and hands (a short ray finds them: up to 0.4 ms), 2 = on every "
                     "surface seen first (no cost measured: club 17.8 v 18.0 ms). Light met after a bounce and in reflections "
                     "keeps its shortlist")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_motion_own_Tue08Dec, false, "Render",
                    "Full path tracing with Ray Reconstruction (Tue 8 Dec, TRACK B): the motion Ray Reconstruction is told "
                    "is the traced scene's own: a moving model's own triangle's place last frame, and no motion of its own "
                    "for a piece that has not changed (a body lying still). Rare's motion picture is used only where "
                    "neither is known. Rare's motion picture says a dead guard lying still (a ragdoll) moves, so Ray "
                    "Reconstruction never settles on the body: crawling blotches. Off = Rare's motion picture wherever "
                    "Rare wrote one")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_motion_rare_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, p31, to compare by hand): Ray Reconstruction takes Rare's motion picture "
                    "as before p31, even with pdz_pt_recommended (which turns pdz_pt_motion_own_Tue08Dec on). Off = as set")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_nee_cache_test_Mon07Dec, 0, "Render",
                     "Full path tracing (Mon 7 Dec, TRACK B, testing only, with pdz_pt_nee_cache_Mon07Dec): parts of Remix's "
                     "NEE cache switched off, added up: 1 = no triangle exploration (a cell's runs stay single triangles), "
                     "2 = no sharing between neighbouring cells, 4 = WITH level-wide picks (not Remix's: 1 ray in 10 goes "
                     "to a glowing triangle picked over the whole level; measured: up to 1 ms for no gain), 8 = the "
                     "bounce's finds are not noted, 16 = the cache's own finds are not noted. (Tue 8 Dec, for timing, the "
                     "picture is wrong with them:) 64 = the pick's shadow ray left out, 128 = the pick's two rule checks "
                     "(a lamp's shade, a piece Rare lights) left out, 256 = the picked triangle's surface is not read, "
                     "512 = no pick at all. 0 = Remix's own way")
    .range(0, 1023)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_glow_objects_test_Mon07Dec, 0, "Render",
                     "Full path tracing (Mon 7 Dec, TRACK B, testing only, with pdz_pt_glow_objects_Mon07Dec): where the glow "
                     "objects' time goes; added up: 1 = no shadow ray, 2 = one candidate, 4 = only at the surface seen first "
                     "(not at bounces or reflected points), 8 = objects further than 30 m left out, 16 = the candidates are "
                     "worked out but give no light and no ray, 32 = glowing glass and water are lights too (as the first "
                     "version and ReSTIR DI's list had them; read when the objects are made). The picture is wrong with "
                     "any of them: for timing and proof. 64 = an object's light counts only if a ray sent as a bounce ray goes really "
                     "lands on the picked piece (proof: do rays meet what the list holds?)")
    .range(0, 127)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_light_areas_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B, step 5), with pdz_pt_glow_objects_Mon07Dec: A LIGHT LIST PER AREA "
                    "(Quake II RTX's method). The space round the camera is divided into areas (2.5 m within 40 m, 10 m "
                    "within 160 m, 40 m within 640 m); each keeps the list of the 32 glowing objects that matter most there, "
                    "and a surface picks from its own area's list (one pick in eight from the whole level, so no light is "
                    "lost). The lists are made again in the background when you have moved 8 m. Off = every surface picks "
                    "from the whole level's objects by their brightness (far noisier)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_one_sample_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B): the glass pass, one sample a pixel. What a pane of glass "
                    "mirrors is lit once a pixel a frame, as every other reflection is and as RTX Remix lights what its "
                    "glass shows (one sample; Ray Reconstruction cleans it), in place of up to four lighting samples "
                    "by the pane's strength. The same light on average; the glass pass costs about half. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_lobe_choice_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B): the glass pass, RTX Remix's lobe choice for glass. A pane's "
                    "mirror ray is sent with the chance of its reflectance (Remix's rule: at least 0.3 against what "
                    "passes through, at least 0.25) and counted that much stronger, in place of every pixel every "
                    "frame: the same light on average, fewer rays on weakly mirroring panes. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sharc_key_normal_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, with pdz_pt_sharc_Mon07Dec): the SHaRC cache finds a surface's "
                    "entry by the triangle's own normal, as RTX Remix does (its geometry normal), when the cache is filled "
                    "and when it is asked. Before, a reflection's ray asked with the bump map's normal: on a flat floor or "
                    "wall the bumps tip it to one of four sides, three of which were never filled, so three reflected "
                    "points in four were lit the full way (shadow rays and a bounce ray) instead of read from the cache. "
                    "Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sharc_demod_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, TRACK C, with pdz_pt_sharc_Mon07Dec; TESTING, OFF): the SHaRC cache "
                    "keeps the light that ARRIVES at a surface, not the light it sends back (NVIDIA's own material "
                    "demodulation, SHARC_MATERIAL_DEMODULATION). The surface's colour is put back when the cache is read. "
                    "Why: the cache sums each sample as a whole number (x the radiance scale), rounded DOWN. In a dark room "
                    "the light off orange sandstone has tiny green and blue parts, so most of them were rounded to nothing "
                    "while the red survived, and the loss grew with every bounce the cache carries: the dark rooms "
                    "turned red (Bridge 258 / 259, Mansion). Kept as arriving light, green and blue are up to 10x larger "
                    "when they are summed. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_sharc_test_Fri11Dec, 0, "Debug",
                     "Full path tracing (Fri 11 Dec, FEATURES, TESTING, with pdz_pt_sharc_Mon07Dec): where the SHaRC cache's "
                     "extra light comes from. 1 = the cache is given a fixed grey for every surface, 2 = the path takes that "
                     "grey itself, 3 = the cache is filled but never asked, 4 / 5 / 6 = the sky / the sun / the lamps alone "
                     "through the cache, 7 / 8 / 9 = the same three with the cache not asked. 0 = no test")
    .range(0, 9)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_sharc_scale_Fri11Dec, 5.0e4, "Render",
                      "Full path tracing (Fri 11 Dec, TRACK C, TESTING): the SHaRC cache's radiance scale (NVIDIA's "
                      "radianceScale): each sample is summed as a whole number of 1 / scale steps of light, rounded down. "
                      "Larger = finer steps (less light lost in dark rooms) but a smaller limit before a bright voxel's "
                      "frame sum (32 bits) overflows: 5e4 (as before) allows about 86,000 units of light per voxel per frame, "
                      "2e5 about 21,000. 1e3 .. 1e7")
    .range(1.0e3, 1.0e7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_fx_chance_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B): Rare's light beams, sparks and smoke along a reflection's ray "
                    "are looked up by chance and counted that much stronger, RTX Remix's rule for particles in indirect "
                    "rays (its probabilistic unordered resolve): 1 time in 2 behind a smooth surface down to 1 in 16 "
                    "behind a rough one. The same light on average; a perfect mirror layer still looks every frame. "
                    "Off = every reflection ray walks the whole list every frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_refl_light_ris_Tue08Dec, 0, "Render",
                     "Full path tracing (Tue 8 Dec, TRACK B): at a point seen in a reflection, the lamp is picked among this "
                     "many drawn at random (RTX Remix's number for indirect rays is 7, its risLightSampleCount) instead of "
                     "pdz_pt_light_candidates_Sun06Dec (16). The same light on average. 0 = as everywhere")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_reference_refl_Tue08Dec, 0, "Render",
                     "Full path tracing (Tue 8 Dec, TRACK B, with pdz_pt_reference_Mon07Dec only): the reference's REFLECTIONS "
                     "made the way the real-time picture's are. The reference switches Ray Reconstruction off, and with it "
                     "the reflections fell back to the old rules for a picture without it: reflections masked off where "
                     "neighbouring normals disagree (a faceted mirror ball: none at all), a blurred lobe, and in the "
                     "adding-up a spark limit, a clamp to the neighbours' range and at most 6 frames on a mirror. Added "
                     "up: 1 = traced as Ray Reconstruction gets them (no mask, the gloss's own lobe); 2 = added up "
                     "plainly, every frame's sample as it is, up to 1024 frames whatever the gloss, a non-finite sample "
                     "left out (the diffuse light's too); 4 = added up AS LIGHT (the samples are kept screen-coded, and "
                     "the mean of coded values is darker than the light's mean, the more so the noisier: a mirror ball, "
                     "a glossy floor under small lamps); 8 = what Rare's glass reflects is added up too (until now the "
                     "reference showed one frame's sample of it). 15 = all four. 0 = as before")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_nee_trust_finds_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, with pdz_pt_nee_cache_Mon07Dec): a glowing triangle the NEE cache "
                    "picks is not asked again whether it is a lamp's shade (a glowing surface right at one of Rare's lamps "
                    "gives no light of its own): it was asked when it was found, and only surfaces that give light are "
                    "remembered. The asking walked the area's whole light list for every pixel (up to 174 lights at the "
                    "club: 2 ms of the cache's 2.9 ms there)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_nee_ask_new_Tue15Dec, true, "Render",
                    "Full path tracing (Tue 15 Dec night), with pdz_pt_nee_trust_finds_Tue08Dec: only a glowing triangle the cell has FOUND is "
                    "taken without asking. One the cache tries beside its finds, or out of the whole level's list, is asked whether it gives "
                    "light of its own (a lamp's shade does not). Before, those were lit unasked and then remembered as finds: against a "
                    "long exposure the cache ADDED light (Trinity 1 +24 %, River +8 %, Datacore +4 %). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_leaf_through_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec, TRACK B): Rare's foliage is a thin translucent surface (RTX Remix's thin-walled "
                    "translucency): the sun and the sky behind a leaf shine through it, as much as Rare's own per-material amount "
                    "(its G-buffer's foliage value, which its sun pass lights leaves from behind with). The backlit canopy seen from "
                    "below glows again (the tester Tue 22:04, Temple); front-lit leaves are unchanged. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_smooth_normals_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec, TRACK B): the level's surfaces met by rays (what a bounce, a reflection or glass "
                    "lands on) are shaded with their corners' own smooth normals, as Rare's raster shades them, instead of each "
                    "flat triangle's (the tester 21:49 Tue: the Mansion rock by the lantern looks angular / low-polygon). The normals are "
                    "those Rare's G-buffer program gives with every draw. Off = the flat triangle's normal (as before)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_terminator_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec, TRACK B): the standard cure for the 'shadow terminator' (Hanika, Ray Tracing Gems "
                    "II ch. 4): a shadow ray leaves from the curved surface the triangle's corner normals describe, not from the flat "
                    "triangle, so low-polygon rounded shapes (rocks, columns, characters) no longer show their facets as hard steps "
                    "along the edge of their own shadow under a close lamp. At the surface seen first and at every hit. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_glass_flat_mirror_Tue08Dec, 0, "Render",
                     "Full path tracing (Tue 8 Dec, TRACK B): what Rare's glass panes mirror is found by the pane's flat face. Rare's "
                     "bump map on a pane was drawn to nudge a soft painted picture; as the shape of a sharp mirror it breaks the "
                     "image of every lamp into bright shards (the cyan and yellow chips on the Datacore tunnel's panes). 1 = the "
                     "image by the flat face, how much the pane reflects still by Rare's bump; 2 = both by the flat face (clean lamp "
                     "images; the panes reflect less). 0 = by the bump (as before)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_near_grid_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B): the rule 'a glowing surface right at one of Rare's lamps is that "
                    "lamp's shade and gives no light of its own' is answered from a fine grid of the lamps' places instead of "
                    "walking the whole light list of the area (up to 174 lights at the club, for every glowing surface a ray "
                    "meets or the NEE cache picks). The picture is the same")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_fx_boxes_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B): Rare's beams, sparks and smoke along a reflection's ray are "
                    "found faster: each group of them is tested by its box as well as by its ball (a tall light shaft's "
                    "ball is as wide as the shaft is long, so most rays walked its quads for nothing). The picture is the same")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_refl_cost_test_Tue08Dec, 0, "Render",
                     "Full path tracing (Tue 8 Dec, TRACK B, TESTING ONLY: the picture is wrong with it): parts of a "
                     "reflection's work left out, to measure what each costs; added up: 1 = Rare's beams, sparks and "
                     "smoke along a reflection's ray, 2 = the bounced light at a reflected point, 4 = the lamps' light "
                     "there, 8 = the sun's light there. 0 = everything (normal)")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_refl_part_test_Tue08Dec, 0, "Testing",
                     "Path tracing, testing (Tue 8 Dec, TRACK B, TESTING ONLY: the picture is wrong with it): the bounced light at a "
                     "point seen in a reflection or in Rare's glass is ONE PART alone (where a speckle is made): 1 = the sky a bounce "
                     "ray reaches, 2 = the light cache's answer, 3 = the sun / moon at the bounce's surface, 4 = the lamps there, 6 = a "
                     "glow card the bounce ray meets, 7 = a glowing surface it meets, 10 = the glow objects' light at the bounce's "
                     "surface. 0 = everything (normal)")
    .range(0, 10)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_census_Tue08Dec, false, "Testing",
                    "Path tracing, testing tool (Tue 8 Dec, TRACK B: the character materials census; changes nothing in the "
                    "picture): while on, every traced piece of one of Rare's model objects, of a skinned model and of the "
                    "first-person gun / hands is noted with Rare's own model name; switched off again, one log line a piece "
                    "('pdz_pt_chars:'): the model, Rare's material program and its values (colour, specular, gloss, painted "
                    "reflection, glow), its textures, and the record the rays get (f0, strength, kind)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_coverage_census_Thu10Dec, false, "Testing",
                    "Path tracing, testing tool (Thu 10 Dec, TRACK B: the complete materials coverage census; changes nothing in the "
                    "picture), with pdz_pt_char_census_Tue08Dec: EVERY traced piece is noted (level geometry, props, vehicles, "
                    "weapons, characters, effects), not only Rare's model objects; each log line also says which row the tracer "
                    "uses for it (the level table's piece row / program row, the character table's row, or none = the generic "
                    "rule) and the impact the table holds. Join with pdz_pt_surface_census_Mon07Dec (Rare's impact type per piece)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_noise_models_Tue08Dec, false, "Testing",
                    "Path tracing, testing (Tue 8 Dec, TRACK B): the noise measurement (pdz_pt_noise_measure_Mon07Dec) also notes which "
                    "of its points lie on a moving model (a character, a body, an object that moves; not the first-person gun) "
                    "and reports each source's noise on those points and on the rest apart. The mark rides in the alpha of Ray "
                    "Reconstruction's diffuse colour guide (1 everywhere otherwise); pdz_pt_dlss_view_Fri04Dec 11 shows it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_eye_ray_short_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, speed): the reflection pass and Ray Reconstruction's guides each "
                    "send a ray from the eye to find the material of the surface the picture shows at a pixel. It started at "
                    "the eye and tested every see-through or cut-out piece on the way (a material and a texture read each), "
                    "and a hit nearer than the picture's surface was thrown away afterwards. On: the ray starts just in "
                    "front of the surface the picture's depth names (by the tolerance the hit is accepted with). The same "
                    "surface is found. Off = from the eye, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_cost_test_Tue08Dec, 0, "Render",
                     "Full path tracing (Tue 8 Dec, TRACK B, TESTING ONLY: the picture is wrong with it): parts of the "
                     "passes after the trace left out, to measure what each costs; added up: 1 = Ray Reconstruction's "
                     "guides without the walk of the lamps that changed, 2 = the guides without the 'animated "
                     "surface' ray, 4 = the guides without their own eye ray (no colour guides), 8 = the glass pass "
                     "does nothing; 16 = the guides' eye ray traced twice, 32 = the reflection pass's eye ray traced "
                     "twice (what each adds is what that ray costs; the picture is the same), 64 = the traced light's "
                     "pass-through step before the exposure run twice (the same). 0 = everything (normal)")
    .range(0, 127)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_firefly_remix_Mon07Dec, 0, "Render",
                     "Full path tracing (Mon 7 Dec, TRACK B): the firefly limits per signal, with RTX Remix's numbers "
                     "(light, full white = 1), added up: 1 = a bounced path's light at most 1000 (was "
                     "pdz_pt_firefly_limit_Mon07Dec: 8 on screen = 50.7), 2 = a reflection's light at most 50 in each "
                     "colour (was twice full white on screen = 3.7 by brightness), 4 = what glass mirrors at most 1000 "
                     "(had none). Real lamps (60 to 90 with pdz_pt_glow_linear_Mon07Dec) are no longer cut by 1 and 2; "
                     "only true fireflies are. 7 = all three; 0 = as before")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_firefly_limit_Mon07Dec, 0.0, "Render",
                      "Full path tracing (Mon 7 Dec, TRACK B, testing): the most light one bounced path may carry (a screen value; "
                      "8 = as always). 0 = no limit: for the reference picture, to see how much light the limit removes "
                      "(small bright glowing surfaces lose most of theirs to it)")
    .range(0.0, 1000.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_mask_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B, step 2): each of Rare's water draws traces its reflection for its own "
                    "pixels alone. Before, every water draw (about 20 a frame in the Nightclub) ran the water's ray pass over the "
                    "WHOLE picture to find its few pixels. The same picture; only the cost changes. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_one_path_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, TRACK B, step 2): reflections as one path, the way Cyberpunk and Quake II RTX "
                    "trace them. A reflection is the shiny bounce of the path: where its ray lands, the direct light is traced "
                    "and the bounced light is ONE bounce (before: as many as the main light's, 2 to 4, each with its own shadow "
                    "rays); a ROUGH reflection's path ends at what it meets (before: it could go on as a chain of further "
                    "mirror rays; water and glass on its way still pass it on); Rare's glow cards on the way are added in "
                    "the one traversal (no new ray from each card). Sharp reflections are traced as before. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_planar_too_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 1): the sea's reflections no longer vanish when looking up. Rare's water draws "
                    "that the per-pixel trace does not take (up to 2/3 of the sea's) get the traced planar reflection view again, "
                    "as until Friday 4 Dec 23:05, instead of Rare's own (which holds only what is on the screen). Off = Rare's own "
                    "there")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_water_source_view_Mon07Dec, 0, "Debug",
                     "Full path tracing (testing, part 5): where each pixel of the sea gets its reflection. 1 = the water traced pixel "
                     "by pixel shows GREEN, the traced planar reflection view MAGENTA; what keeps its colours is Rare's own view. "
                     "(Thu 10 Dec) 2 = every traced water pixel reflects the sky alone, 3 = what its reflection ray meets: red "
                     "within 2 m, yellow 2-20 m, green beyond, blue the sky; 4 = a white reflection, 5 = a black one, 6 = the traced picture under the water; (Mon 14 Dec) 7 = with "
                     "pdz_pt_sea_rare_uv_Mon14Dec, Rare's own push of the sea's mirror place (grey none, red / green across, "
                     "blue / yellow up or down), magenta a sea pixel without it")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_water_count_frames_Mon07Dec, 300, "Debug",
                     "Full path tracing (testing, part 5): the water draw counts (with pdz_pt_log) are written every this many frames")
    .range(10, 3000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_main_depth_Sun06Dec, false, "Render",
                    "Full path tracing: Rare's water drawn over the whole main view with its depth surface described at the "
                    "picture's own size (1216x640, not 1280x720) gets the traced reflection too (off: Rare's own reflection there)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 8 Dec, track A, the owner 18:50: traced water, the standard way) three steps, each its own switch
REXCVAR_DEFINE_BOOL(pdz_pt_planar_jump_guard_Tue08Dec, false, "Render",
                    "Full path tracing (step 1, a safety guard): the traced planar reflection view is not made on a frame where "
                    "the camera has jumped (a warp, a cut, a respawn: over 3 m or a turn over 60 degrees since the last frame, or "
                    "a gap); it is made again the next frame. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_traced_Tue08Dec, false, "Render",
                    "Full path tracing (step 2, traced water as RTX Remix does it): EVERY water draw over the main view is traced "
                    "where it is on the screen (its own ripple normal, one reflection ray a pixel from the water surface, Rare's "
                    "colour, Fresnel and fog kept), the sea's draws at the picture's own size (1216x640) too. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_no_planar_Tue08Dec, false, "Render",
                    "Full path tracing (step 3): the traced planar reflection view is never made, and no water draw shows Rare's "
                    "own on-screen reflection: a water draw the per-pixel trace cannot take has no reflection picture (counted in "
                    "the water log). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_part_view_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec night, TRACK B, the tester 19:32: the club's sea loses its reflection when he looks "
                    "up): a water draw whose viewport is the picture's whole width but only part of its height (Rare draws the "
                    "sea only where it can be on the screen) is traced pixel by pixel too. Before, only a viewport of the whole "
                    "picture was taken, and with pdz_pt_water_no_planar_Tue08Dec the rest showed no reflection at all")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_through_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, features; the Mansion's garden pool, the tester's mark 148): a pool whose bed Rare "
                    "shows through the water is traced as water is: each of its pixels gets the mirror ray's light x water's own "
                    "reflectance (2 % straight on, rising at a glancing view) plus the light of what a ray bent by the water's "
                    "surface (Snell, index 1.33) meets below it, lessened by clear water's absorption on the way up. Before: the "
                    "pool showed a mirror view alone, near black at night. Which programs: Rare's pool program 22116BFFA949F367. "
                    "Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_pattern_lerp_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, features; caustics with frame generation): Rare's moving light patterns (the "
                    "sea light on Datacore's walls, the lamps' water ripples) are stacks of layers, one per step of the movement. "
                    "Rare's own programs blend the two layers around the pattern's place, so its caustics change evenly every "
                    "frame; the tracer read one layer at a time, so its caustics JUMPED five times a second and settled in "
                    "between (seen by recording the screen). With this the tracer blends the two layers the same way: the same "
                    "pattern and speed, changing smoothly over game time, which frame generation can follow. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_fresnel_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, features; the tester 20:46: the Mansion pool must mirror the night sky, the snow and "
                    "the lanterns): water reflects by WATER'S OWN reflectance. Each traced water pixel shows its mirror ray's light x "
                    "F plus Rare's own water (its colour, and what is behind it) x (1 - F), F = 2 % looking straight down, rising to "
                    "a full mirror at a glancing view (index 1.33, at Rare's rippled normal). Before: Rare's programs gave the mirror "
                    "picture the same small share at every angle, tinted by the water's light (about a seventh at the Mansion's pool "
                    "at night: near black). Every water program of the plain shape (28 of 30; not the waterfall). No colour is "
                    "changed: the water's own colour stays Rare's. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_fresnel_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, features, milestone 4: display cases): a glass pane reflects by GLASS'S OWN "
                    "reflectance at least: 4 % seen straight on, rising to a full mirror at a glancing view (index 1.5). Rare's "
                    "painted reflection weight x the pane's opacity stays where it gives more. Before: a clear pane seen straight "
                    "on (the Mansion's display cases) reflected nothing at all, so the room's lamps and lasers never showed in "
                    "it. Not the frosted panes. What shows through the glass stays Rare's own picture. Off = Rare's share alone")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_burst_lights_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, features, milestone 3: fireworks as real lights): Rare puts a point light of "
                    "its own at each firework burst (red, green or blue, fading evenly to nothing in 24 frames), with a reach of "
                    "20 to 35 m: 50 m and more above the garden it lights nothing. With this, one of Rare's lights that comes on "
                    "and fades from its first frame (a burst: a point light without a picture, reach 15 m or more, not in the "
                    "lights table) carries on past Rare's reach as real light does: by distance squared, as strong as Rare's own "
                    "curve where that gives half its light, in Rare's colour, with a shadow ray like every lamp. Nothing else "
                    "changes: a light that holds or rises is never a burst. Off = Rare's reach")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_through_all_Fri11Dec, false, "Debug",
                    "Full path tracing (Fri 11 Dec, features; TESTING, with pdz_pt_water_through_Fri11Dec): every water program "
                    "the pixel trace takes (not the waterfall) gets the view through the water, not only the listed pool program")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_per_instance_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec, item 3; the tester: the Datacore round doors' strip light and its reflection flip red / "
                    "green / yellow as he turns): a piece (one mesh) that Rare draws for several objects with DIFFERENT emitters (each "
                    "door its own strip: locked red, open green) keeps one emitter per INSTANCE (Rare's object, by its pool slot; a moved "
                    "or re-made object keeps its own), read every time Rare draws that instance, so it follows the door's state. The "
                    "traced copy of each instance (its glow in reflections and the light it casts) takes its own. Before: every copy took "
                    "the emitter of the last copy drawn. An instance Rare has not drawn yet takes the piece's emitter once and KEEPS it "
                    "(no flipping) until Rare draws it. Glow maps and constant glow colours alike; pieces whose copies all glow alike "
                    "are untouched. Takes the place of pdz_pt_glow_per_object_Fri11Dec / pdz_pt_glow_per_copy_Thu10Dec where it applies")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_per_object_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, TRACK B, the tester: the Datacore round doors' strip light and reflection take another "
                    "door's colour, changing as he turns): every copy of a glowing piece keeps the glow Rare last drew it with, matched "
                    "by its model object (Rare's object pool slot, the same one the traced scene gathers it under). Before: every copy "
                    "took the glow of the last copy drawn. A copy never drawn yet keeps the piece's last glow, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_per_copy_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec night, TRACK B, the tester: the Datacore round doors' strip light and reflection "
                    "red / yellow / magenta, changing as he turns): copies of one piece (one model: the round doors) that Rare draws "
                    "with DIFFERENT glow maps in one frame (each door its own strip colour) keep each copy's own glow, matched by the "
                    "order Rare draws them in (the n-th copy gathered = the n-th copy drawn; only when the counts agree). Before: every "
                    "copy took the glow of the last one drawn")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_normal_world_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec night, TRACK B, the tester 19:32: the Nightclub sea's reflection vanishes as he looks up): "
                    "the rippled normal Rare's water program writes is taken as a WORLD direction and turned into the view (before: "
                    "taken as a view direction, so a camera pitched up by a tilted every reflection up by 2a, into the sky)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_metal_rare_colour_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec night, TRACK B, the tester 19:27: the Datacore metal desks less reflective than Rare's): "
                    "a metal whose Rare specular is a plain colour (not a map) reflects with THAT colour as its F0 (Rare's own metal "
                    "colour, e.g. the desks' steel 0.32-0.36), not its texture x Rare's painted reflection weight (0.075 on the desks: F0 "
                    "about 0.01, duller than plastic). Only the programs in pdz_pt_metal_rare_colour_programs_Thu10Dec. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_polish_Thu10Dec, "off", "Render",
                      "Full path tracing (Thu 10 Dec night, TRACK B, the tester's item 4: POLISHED SURFACES, ONE RULE): wherever Rare painted a "
                      "reflection on a non-metal (its painted weight x its mask above pdz_pt_polish_from_Thu10Dec), the surface gets a SHARP "
                      "traced reflection (the painted picture's softness left out). \"rare\" = Rare's strength (painted weight x mask x its "
                      "rise to the edges); \"real\" = physical (Schlick, F0 0.04: the highlight's share goes into the mirror). \"off\" = as "
                      "before (the materials table's rule: only the highlight's lobe)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_gun_rows_carried_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec, milestone 6: fittings, the Bridge's lit lantern that lit nothing): the lights "
                    "tables' rule \"Jo's own gun and hands give no light into the world\" (a glow row with strength 0, seen only) "
                    "holds only for the pieces Jo carries. Rare draws wall lanterns, lamps and other objects with the same two "
                    "programs as her gun, so the rule switched their bulbs off as lights on every level: they glowed and lit "
                    "nothing. With this a piece of the world with such a program gives light by Rare's own glow strength. OFF, "
                    "not in the preset: no picture changed where it was tried (the Bridge). Off = the whole program is seen only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_kept_objects_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec, milestone 6: fittings): the glowing pieces of Rare's model objects kept in the "
                    "static scene (wall lanterns, lamps, screens that are objects and not level walls) are in the list of glowing "
                    "surfaces each pixel aims a shadow ray at, like the level's own glowing pieces. Before, the list counted their "
                    "triangles as none and left them out: a lit lantern gave light only when a bounced ray met its bulb by chance "
                    "(grain round it). OFF, not in the preset: with the constant-colour bulbs as lights (pdz_pt_const_glow_lights_Sat12Dec) "
                    "the Bridge lists 110 pieces for 5; the lantern's cap then casts its own shadow but the walls round the niche "
                    "take less bounced light; not looked at on other levels. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_const_glow_lights_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec, milestone 6: fittings): a bulb Rare draws with a constant unlit colour and no glow "
                    "map (the Bridge's wall lanterns; 7 programs, one of them on 12 levels) gives its light, like any glowing "
                    "surface: where one of Rare's lamps sits on it, the tracer's own rule still gives that place Rare's lamp only. "
                    "Before, these were seen only (no light): a lit lantern with no lamp of Rare's near it lit nothing. In the preset "
                    "(pdz_pt_recommended) since f12. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_pane_per_object_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec, milestone 4: the Mansion's display cases): a pane of Rare's glass that belongs to a "
                    "model object is kept per OBJECT. Before, a pane was known by its mesh alone, so of several objects sharing one "
                    "mesh (the display cases) only the first one drawn in a frame had its glass in the traced glass pass; the others "
                    "reflected nothing. Read at each draw. In the preset (pdz_pt_recommended) since f14. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_cache_lite_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec, PERFORMANCE, the picture is the same): a ray that ends into the SHaRC light "
                    "cache (a bounce, a rough reflection) asks the cache BEFORE the material of the surface it met is worked out "
                    "(its colour, bump, gloss and reflection textures); answered, that work is never done. The cache's answer and "
                    "the random numbers are the same as before. Needs pdz_pt_sharc_Mon07Dec and pdz_pt_sharc_key_normal_Tue08Dec. "
                    "In the preset (pdz_pt_recommended). Off = as before (f18)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_coat_paint_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec night, milestone 5: reflections where Rare painted them, a CLEAR COAT): a "
                    "polished surface (pdz_pt_polish_Thu10Dec \"rare\": Rare painted a reflection on it, its weight x its mask above "
                    "the threshold) keeps its paint exactly as it is lit, and the sharp traced reflection is ADDED on top at Rare's "
                    "painted strength (weight x mask x Rare's rise at glancing angles), as Rare adds its painted picture. A metal "
                    "too: no longer a mirror whose strength is its paint's colour (a dark paint gave a dark mirror). Off = p43: "
                    "the mirror's share is taken off the paint. In the preset (pdz_pt_recommended)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_picture_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec night, milestone 5, for the tester to choose where the traced room is too dark): with "
                    "pdz_pt_coat_paint_Fri11Dec, every surface with a painted reflection picture shows RARE'S OWN PICTURE in place of "
                    "the traced room: Rare's material program keeps its sphere map and adds it as ever (its weight x mask x rise), lit "
                    "by the traced light where Rare lit it by its light buffer; characters too (armour, suits). Off = the traced room")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sea_rare_uv_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec, Part 2: the Nightclub sea patchy, marks 344 / 319): Rare's SEA programs reflect "
                    "as Rare's own program does. Rare looks its mirror picture up at the pixel's own place pushed by its animated "
                    "ripple texture (a small shift on the screen); the trace reflected the eye's ray about the full rippled normal, "
                    "which sent neighbouring rays to the sky and to the boats by turns (patches, the boats' reflections broken up). "
                    "On: each sea pixel traces the ray Rare's mirror picture holds at Rare's own pushed place (the eye's ray through "
                    "it, mirrored at the water's level plane where it meets it), at full size. Pools and other water as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sea_rare_mix_Sun13Dec, false, "Render",
                    "(Sun 13 Dec overnight, Fix 4a: the Nightclub sea too teal) Rare's sea programs (A2917857, 13ED2801, DC23EC37 and "
                    "the club harbour's CCF49F44 / 3ED9C012) mix the traced reflection exactly as Rare's own program does (colour x "
                    "light + reflection x light x weight x rise) instead of by water's reflectance; the pools keep that rule. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_caustic_reach_Sun13Dec, false, "Render",
                    "(Sun 13 Dec overnight, Fix 4b: the Mansion's caustics under the arch and over Jo) Rare's patterned lamps (its "
                    "caustic projectors under the water) give Rare's own light at the middle of Rare's own fade (as the lanterns' match "
                    "does), not the table's fitted strength (0.025 at 3 m where Rare gives 0.07, at 2 m 0.056 v 0.27). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_caustic_rare_fade_Tue15Dec, true, "Render",
                    "Full path tracing (Tue 15 Dec night): Rare's lamps with a MOVING light pattern (its caustics under and over water) fade "
                    "by Rare's own curve, ((reach - d) / (reach - full))^1.888, in Rare's own strength, as Rare's light program has them. Off = "
                    "a plain lamp's inverse square with the lights table's strength (too weak near, the Mansion's arch and Jo)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_fires_light_Tue15Dec, false, "Render", // (Sun 20 Dec: OFF again. Right on the Datacore spider bot's welding, but two Subway columns came out 80 times as strong)
                    "Full path tracing (Tue 15 Dec night, the Bridge's burning wrecks): a fire gives off light as long as it burns. Rare draws a fire "
                    "as many glowing sprites on one spot; its light is what those sprites glow: their own colours, pictures and sizes of this "
                    "frame, so it flickers as they do, and it stays while the camera looks away. Not where one of Rare's own lamps stands at "
                    "the fire (a lantern). Off = a fire lights its surroundings only while it is new (a flash)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_fires_bright_Tue15Dec, 0.5, "Testing",
                      "With pdz_pt_fires_light_Tue15Dec: how much of a spot's size its glowing sprites must cover, at full brightness, for it to "
                      "be a fire and not mist, dust or a lamp's halo (tells what a fire is, never how bright it is)")
    .range(0.0, 10.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_fog_once_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec, 3.10: the Mansion water milky and flat at shallow angles): the reflection on Rare's water "
                    "carries only the fog BEYOND the water; the stretch from the eye to the water gets its fog from Rare's own water program. "
                    "Off = that stretch is fogged twice. OFF until it has passed the 14 levels")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_breakable_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B5: the Laboratory's glass walls): what Rare's own list of breakable panes (the level's "
                    ".glass data) names is glass: smooth, index 1.5, reflecting by Fresnel, whatever its program. Off = only programs with a "
                    "painted reflection are")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_glass_programs_Wed16Dec, "none", "Testing",
                      "With full path tracing (Wed 16 Dec, B5): pixel programs (hex, separated by spaces) whose see-through surfaces are taken "
                      "as panes of glass too, to find out in one run which program draws a pane. none = no more")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_painted_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B6: the Temple's pool): Rare's water (two moving ripple maps) whose reflection is a small "
                    "painted picture gets the traced reflection as Rare's water with a live mirror view does, in Rare's own weight. Off = the "
                    "painted picture")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_ray_short_Thu17Dec, true, "Render",
                    "Full path tracing (Thu 17 Dec, D2, speed only, the same picture): the ray that looks for panes of glass in front of each "
                    "pixel asks only the pieces that hold a pane (Rare's panes; a breakable cut-out pane), not every moving and kept object. "
                    "Off = it asks them all")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_not_glass_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, C1): three of Rare's water programs (two moving ripple pictures, a painted reflection, the "
                    "Bridge's among them) stood in the list of glass and were traced as flat panes; with this they are traced as water: Rare's "
                    "own ripples turn the reflection and his water colour lies under it. Off = flat panes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_painted_ripple_Sun20Dec, true, "Render",
                    "Full path tracing (Sun 20 Dec, C1: the Bridge's water without ripples, marks 355-360): water that Rare gave a small painted "
                    "picture (the Bridge; not the Temple's pool) turns its reflection by the whole of Rare's moving ripple, as Rare's program for "
                    "it does. Off = by an eighth of it, the rule of his water with a live mirror view: a flat mirror here")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_painted_fresnel_Thu17Dec, true, "Render",
                    "Full path tracing (Thu 17 Dec, B6: the Temple pool's faint reflection), with pdz_pt_water_painted_Wed16Dec: water that "
                    "Rare gave only a small painted picture (the Temple's pool, the Bridge) reflects by water's own reflectance: 2 % straight "
                    "down, rising to a mirror at a glancing view (index 1.33). Rare's weight there was set for the painted picture, the same at "
                    "every angle. All other water keeps Rare's weight. Off = Rare's weight here too")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_water_one_ripple_Tue22Dec, 1, "Render",
                     "Full path tracing (Tue 22 Dec night, E3: the flooded passage at the end of the Temple, marks 597-601): Rare's water "
                     "with ONE moving ripple map and a small painted reflection picture (programs 3B8468DF05A01DCD and 68A3158609A0F9EB) "
                     "was in none of the water lists and kept the painted picture: dark stone, no mirror. 1 = it is traced as his water "
                     "with two ripple maps and a painted picture is (the Temple's pool): water's own reflectance, the reflection turned "
                     "by an eighth of Rare's ripple (as the pool's), his colour under it. 2 = the same with Rare's whole ripple (seen "
                     "21:28: rings and blobs, an oil look). 0 = Rare's program untouched")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_one_ripple_more_Tue22Dec, false, "Render",
                    "Full path tracing (Tue 22 Dec night, E3, the list of every water; OFF: written from Rare's programs, NOT seen on "
                    "screen): Rare's painted-picture water comes in pairs, a program with two ripple maps and one with one. The other "
                    "one-ripple programs get pdz_pt_water_one_ripple_Tue22Dec's rule too: B7DE4D69E6EC8E04 (Temple, Bridge), "
                    "D5C0F1FACE8C5784 (Bridge), 13BFFA0357FB8039 (Trinity 2), B23B55CD1494CA02 (Arena), 23CF4347E187CBFC (River). Off = "
                    "as f67 draws them (the three with a colour picture as see-through panes, the other two by Rare's program alone)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_more_log_Wed23Dec, false, "Testing",
                    "TESTING (Wed 23 Dec): one log line the first time each of the five one-ripple water programs of "
                    "pdz_pt_water_one_ripple_more_Tue22Dec is used by a draw this run (to find where each one is)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_lamp_pick_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec, B7: white specks in the Subway's panes): what a pane mirrors is lit by the glowing "
                    "surfaces as a surface seen directly is: one is picked from the light cache, and the bounce ray's chance finds are "
                    "weighed with it. The same light on average. Needs pdz_pt_nee_cache_Mon07Dec. One shadow ray more a mirrored point")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_all_lamps_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec, B7): what a pane mirrors weighs every lamp of its place, not a few drawn at random")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_every_pixel_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec, B7): every pixel of a pane sends its mirror ray. Off = about one in four of a weak pane, "
                    "counted about four times (pdz_pt_glass_lobe_choice_Mon07Dec)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_mip_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec, B7): a pane's dirt (opacity) and reflection mask are read at the pixel's own size, as its "
                    "normal map is. Off = at full size: far dirty panes sparkle")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_switch_at_frame_Fri18Dec, true, "Render",
                    "PDZ path tracing (Fri 18 Dec night): switching path tracing off or on (Delete, F4) takes effect between two pictures, never in "
                    "the middle of one (which asked for programs that were not there and froze the game)");
REXCVAR_DEFINE_BOOL(pdz_pt_start_bar_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, the tester: 'a game can't start with a mode loading in the background ... a "
                    "loading bar at the start'): whatever path tracing still needs at the start (programs that are not among the "
                    "build's pre-compiled ones, the graphics driver's pipelines, all of them, the radiance cache's too) is "
                    "made BEFORE the game goes on, behind the setup window's loading bar; the game reaches its first picture "
                    "only with path tracing ready. Nothing to make: no window. False = made beside the running game, as in f38.");
REXCVAR_DEFINE_BOOL(pdz_pt_ready_first_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec): its programs are compiled and its pipelines made on worker threads from the "
                    "start of the game; until the last one is there the game shows the normal picture instead of waiting on a "
                    "black screen. False = the first frame that needs them waits (f30). Read at the start");
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_strength_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, the Mansion's lanterns: consistency): every lamp placed on its flame gets one strength "
                    "rule from Rare's data: the strength that gives Rare's own light at the distance where Rare's fade for that lamp has "
                    "fallen to half. 40 of the Mansion's 62 lanterns had exactly this already; the others were 0.3 to 1.4 times their "
                    "neighbours (matched where a test ray landed). Off = each lantern's own table match")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_rare_near_Wed23Dec, true, "Render",
                    "Full path tracing (Wed 23 Dec, the fixes job, item 2: the tester finds the lanterns' pools of light too intense, and a wall "
                    "that bright cannot show Rare's flicker): a lamp placed on its flame is matched to Rare's own light at the distance "
                    "where Rare's fade has fallen to half (pdz_pt_lantern_strength_Fri18Dec) and fell off from there as 1 / distance^2 "
                    "in both directions, so a wall half a metre from the flame got about four times the light Rare gives it. Nearer "
                    "than the matching distance the lamp now follows Rare's own fade curve for that lamp (Rare's colour, Rare's "
                    "numbers), further away nothing changes. Off = 1 / distance^2 all the way in, as g7")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_body_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec night, the Mansion's lanterns lit the snow differently): one rule for every lantern with its "
                    "lamp at its flame: what lies flat below the flame (the lantern's floor and skirt) lets the light down, its posts and "
                    "roof cast shadows. Before, only one named piece of one lantern did. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lantern_flame_size_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec, B2: hard black wedges from the Mansion lanterns' posts): the light of a lamp placed on "
                    "its flame leaves from the whole flame, as tall and wide as Rare's own flame sprites are, and from their middle instead "
                    "of the emitter's foot. The size is measured once from the sprites the game draws and is the same for every lantern. "
                    "Off = a ball of pdz_pt_lantern_flame_cm_Thu10Dec (1 cm) at the foot")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_shadowed_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B3: the multiplayer Temple's hall flickers where the orange lamps do not shine): a lamp's "
                    "flicker, laid on after Ray Reconstruction, reaches only what that lamp's light reaches (one shadow ray to the lamp's "
                    "middle, sent only where the step would show). Off = it also reaches what stands in the lamp's shadow")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_every_lamp_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B3, one rule for every level): every lamp of Rare's whose strength goes up and down at least "
                    "four times in two seconds is traced steady and flickers after Ray Reconstruction, also a lamp with no strength in our "
                    "lights table and one with a projected picture. Off = only plain lamps of the table")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_keep_history_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B3): a lamp that is traced steady no longer counts as a changed light for Ray "
                    "Reconstruction when only its brightness flickers (over 10 % it threw the picture's memory away round the lamp). "
                    "Off = it does")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_flicker_test_Wed23Dec, 0, "Testing",
                     "TESTING TOOL (Tue 22 Dec night, T2 item C: which step of the flicker laid on after Ray Reconstruction makes it smaller "
                     "than Rare's): bits. 1 = no shadow ray for the lamp's share, 2 = the surface's own normal, not the flat one, 4 = no "
                     "half-percent threshold, 8 = no limit at the lamp's own factor, 16 = the share from the pixel itself, not from the "
                     "13 pixels round it. 0 = off")
    .range(0, 31)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_nee_keep_place_Fri25Dec, true, "Render",
                    "Full path tracing (Fri 25 Dec, the Subway's flicker; the Nightclub too): a glowing piece of the level that goes "
                    "dark for a moment (a strip light that blinks, a sign that pulses to nothing) KEEPS ITS PLACE in the list of "
                    "glowing pieces, with no light of its own, so the other pieces' triangle numbers stay what they were and the "
                    "light cache (pdz_pt_nee_cache_Mon07Dec) is not emptied. Before, every blink shifted the list and emptied the "
                    "whole cache (about 10 times a second in the Subway's tunnel): all the glowing surfaces' light began again "
                    "as noise each time. Only the cells that held the dark piece forget it, by the cache's own fade. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_flat_step_Wed23Dec, true, "Render",
                    "Full path tracing (Tue 22 Dec night, T2 item C: 'the Mansion lanterns do not flicker on screen'): the flicker laid "
                    "on after Ray Reconstruction takes the surface's flat shape from the depth picture one DEPTH point apart, not one "
                    "screen point apart. The screen is larger than the depth picture, so the shape came out facing the camera on every "
                    "wall and the lamp's share (so its flicker) was about half of what it is. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_lamp_rare_time_Wed23Dec, true, "Render",
                    "Full path tracing (Tue 22 Dec night, T2 item C: 'the Mansion lanterns do not flicker on screen'): a lamp's "
                    "flicker is shown at the moment Rare gives it. pdz_pt_flicker_pace_Sun13Dec took Rare's lamp flicker for a count "
                    "of game frames made for 30 a second and played Rare's values back at 30 a second; but Rare times it in seconds "
                    "(measured on the final screen and in the log: a lantern holds each level about 0.105 s at 43 frames a second and "
                    "at 116, 4.7 frames and 12), so above 30 frames a second the playback fell behind, dropped steps and showed about "
                    "half of Rare's changes (2.5 a second for Rare's 4.8). The firework bursts, which Rare does count in frames, keep "
                    "the pace. Off = f67")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Fri 25 Dec, the tester 24 Dec 16:29, the Nightclub's end cutscene, marks 21 / 22: the man in the chair is nearly black) No lamp of the
// lights table reaches him: what lights him in Rare's picture is not in any log. With this each F12 mark lists the lights of
// Rare's round the camera and what the trace does with each, so the next mark there names them. Log only
REXCVAR_DEFINE_BOOL(pdz_pt_mark_lights_log_Fri25Dec, true, "Render",
                    "Path tracing, log only (Fri 25 Dec): at each F12 mark the log lists Rare's lights round the camera (up to 24, "
                    "nearest first): place, colour, reach, kind, whether the lights table has a row for it (and switches it off), "
                    "and the strength it is traced with. Printed with the first path-traced frame at or after the mark. Off = no lines")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Fri 25 Dec, the tester 24 Dec 17:10, the Mansion's showdown room, marks 58 / 59: "Lanterns don't seem to be casting any light")
// The room's ring of eight hanging bowl lamps (2806 cm up, Rare's reach 450 cm) is switched off in the lights table: the census
// of 7 Dec found the bowl's glowing shade 0 to 4 cm from each lamp and handed the light to it ("one source"). In the picture the
// shade gives no light (the ceiling 30 cm above it is black), so the corridor had neither. With this the listed lamps give
// Rare's own light again, as the lamps handed to painted signs do since 16 Dec (pdz_pt_lamp_handed_Wed16Dec): Rare's light at
// the middle of its fade, from the lamp's live colour and reach. Its shadow ray passes the glowing shade as a lantern's does
REXCVAR_DEFINE_BOOL(pdz_pt_shade_lamps_own_light_Fri25Dec, true, "Render",
                    "Full path tracing (Fri 25 Dec, the Mansion's showdown room): the lamps named in pdz_pt_shade_lamps_Fri25Dec, which "
                    "the lights table switches off in favour of their glowing shade, give Rare's own light (matched at the middle of "
                    "Rare's fade, from the lamp's live colour and reach). Only those lamps. Off = they give no light, as in clean6")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_shade_lamps_Fri25Dec, "431A0500,4319F900,4319FF00,4319F300,4319E100,4319E700,431A4100,4319DB00", "Render",
                      "Full path tracing (Fri 25 Dec), with pdz_pt_shade_lamps_own_light_Fri25Dec: the lamps (8-digit ids, as the lights "
                      "table names them; spaces or commas between). The Mansion showdown room's eight hanging bowl lamps")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_scene_lamps_own_light_Fri25Dec, true, "Render",
                    "Full path tracing (Fri 25 Dec, the Nightclub's ending: 'too dark', the man in the chair): the lamps named in "
                    "pdz_pt_scene_lamps_Fri25Dec are lights Rare placed for one scene with no fitting to be seen, and the lights "
                    "table switches them off as fill lights. They give Rare's own light (matched at the middle of Rare's fade, from "
                    "the lamp's live colour and reach; traced, so it casts shadows). Only those lamps. Off = they give no light, as "
                    "before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_scene_lamps_Fri25Dec, "434E0B80", "Render",
                      "Full path tracing (Fri 25 Dec), with pdz_pt_scene_lamps_own_light_Fri25Dec: the lamps (8-digit ids, as the lights "
                      "table names them; spaces or commas between). The point light over the camera in the Nightclub ending's room "
                      "(reach 5 m): the one that lights the seated man's face in Rare's picture")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_lanterns_only_Fri25Dec, true, "Render",
                    "Full path tracing (Fri 25 Dec, 'more flickering lights in the Subway'): the two lantern flicker changes of "
                    "22 and 23 Dec (pdz_pt_flicker_lamp_rare_time_Wed23Dec: shown at the moment Rare gives it; "
                    "pdz_pt_flicker_flat_step_Wed23Dec: about twice as strong) act only on a lantern's lamp (a lamp placed on its "
                    "flame: the Mansion's lanterns, which they were measured on). Every other flickering lamp is as it was before "
                    "them (f67): they were never checked against Rare's picture on any other lamp. Off = both act on every lamp, "
                    "as in the builds of 23 and 24 Dec")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_lists_Fri25Dec, true, "Render",
                    "Full path tracing (Fri 25 Dec, the Nightclub's 'beat' and 2.7 ms a frame there): the pass that lays Rare's lamp "
                    "flicker on after Ray Reconstruction asked every lamp of a pixel's grid cell whether it flickers, for every "
                    "pixel of the full-size picture, up to three times. Now each cell has a second list of only the lamps that "
                    "flicker this frame (made with the light grid, in the same order) and the pass reads that. The same lamps "
                    "and sums: the same picture. Off = every lamp of the cell is asked, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_bounce_learn_block_Fri25Dec, 3, "Render",
                     "Full path tracing (Fri 25 Dec, speed), with pdz_pt_bounce_rare_level_Fri18Dec: the picture's points that teach "
                     "the bounced light's places (one in sixteen, another sixteenth every frame) are taken as whole blocks of "
                     "2^n x 2^n pixels instead of single pixels spread evenly. As many points teach and each still teaches once in "
                     "sixteen frames; the card no longer holds every group of pixels up for its one teaching pixel (0.5 ms a "
                     "frame at the Nightclub's start). 0 = single pixels, as before")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_pt_guide_pieces_Fri25Dec, 0, "Testing",
                     "TESTING TOOL (Fri 25 Dec, River): Ray Reconstruction's colour guide shows which traced piece its ray took: a "
                     "flat colour by the piece's number, WHITE where a piece of another number lies within 1 cm of it along the "
                     "ray (2 = within 5 cm). Seen with pdz_pt_dlss_view_Fri04Dec 4. The picture itself is wrong while it is on. "
                     "0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_plc_test_Fri25Dec, 0, "Testing",
                     "TESTING (Fri 25 Dec, speed): what the bounced light's place sums cost (pdz_pt_bounce_rare_level_Fri18Dec). Bits: "
                     "1 a place's limited mean is not read (the traced mean stands in: the picture changes), 2 the limited sums are "
                     "not kept, 4 the picture's own points teach nothing. 0 = off")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flicker_lamp_zone_Tue22Dec, false, "Render",
                    "Full path tracing (Tue 22 Dec night, T2 item C: the Mansion lanterns do not flicker on screen): the pass that lays "
                    "Rare's lamp flicker on after Ray Reconstruction gets the lamp's own size, its fixture zone and the fixture-shadow "
                    "rule as the trace has them. Those places held last frame's depth constant there, so the flicker's shadow ray "
                    "(pdz_pt_flicker_shadowed_Wed16Dec) ran straight through the lantern's own body and the flicker was nothing "
                    "wherever the lantern's panes, floor or skirt lie between the ground and the flame. Off = as f67")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_layer_light_as_base_Tue22Dec, true, "Render",
                    "Full path tracing (Tue 22 Dec night, T2 item B: the straight line across the Mansion's rocks): a layer Rare blends "
                    "over a surface by drawing one of its MATERIAL programs with its see-through drawer (the snow laid over the cracked "
                    "rock below the rocks' solid snow caps; 30 programs, each with an opacity of a per-vertex value x its texture's "
                    "alpha) reads the same traced light as the surface under and beside it. Before, the layer got the light averaged "
                    "over frames at half size for Rare's distorting panes (pdz_pt_seethrough_light_Wed16Dec) while the cap beside it "
                    "got this frame's light through Ray Reconstruction: two estimates of one light, meeting on the layer's edge. "
                    "Off = as f67")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_layer_guide_Tue22Dec, true, "Render",
                    "Full path tracing (Tue 22 Dec night, T2 item B, part 2): Ray Reconstruction's colour guide gets the layers Rare "
                    "blends over a surface, as Rare blends them. The guide comes from the traced scene, which holds no such layer, so "
                    "under the Mansion's snow layer it showed the bare cracked rock and Ray Reconstruction printed the rock's cracks "
                    "and its hard edge at the snow cap into the picture. Each layer draw is drawn twice more by Rare's own program, "
                    "opacity and depth test into a picture of its own, once in white light and once in none: the difference is the "
                    "layer's colour x its opacity, and the guide becomes surface x (1 - opacity) + that, in Rare's colour space. "
                    "Off = the bare surface's colour (f67)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_caustic_unshadowed_Sun13Dec, 0, "Render",
                     "(Sun 13 Dec overnight, Fix 4b, testing; OFF) Rare's patterned lamps light without a shadow ray, as Rare's own do: "
                     "1 = projected patterns (projectors), 2 = patterns on every side of a point light, 3 = both. 0 = as before")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_coat_gloss2_Sun13Dec, false, "Render",
                    "(Sun 13 Dec overnight, Fix 2, with pdz_pt_coat_gloss_Sat12Dec) the coat's sharpness without a hard step: Rare's "
                    "gloss fades into a mirror over the upper half of its range (no sharp and soft squares on the Lab's tile wall), and "
                    "a painted picture with no detail (a security camera lens) leaves the sharpness to Rare's gloss. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_weight_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec night, RARE FIRST, the POLISHED / GILDED type; in the Rare-first preset): where Rare "
                    "painted a reflection on a surface AND gave it a TINTED highlight colour (gold, coloured metal), the traced "
                    "reflection takes the painted picture's place at RARE'S OWN WEIGHT (weight x mask x its rise at a glancing view), "
                    "in the highlight's colour, by how coloured that is. A grey highlight (steel containers, paint, stone, panes) "
                    "keeps the rule as before: at Rare's full weight those were chrome (Subway mark 315). One rule for every level, "
                    "no table. False = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_tint_Mon14Dec, true, "Render",
                    "(Mon 14 Dec night) RETIRED, no effect: the tint is part of pdz_pt_rare_weight_Mon14Dec now")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_rare_lobe_Mon14Dec, 0, "Render",
                     "(Mon 14 Dec night) RETIRED, no effect: Rare's gloss 2 on the Outpost dome made it matt (run x2)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_hits_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec night), with pdz_pt_rare_weight_Mon14Dec: surfaces met by rays (a reflection in a "
                    "reflection, the bounce) reflect by the same weight and colour as surfaces seen directly. Off = as before there")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_gilded_full_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec night), a tweak BEYOND Rare's data, with pdz_pt_rare_weight_Mon14Dec: a surface whose "
                    "highlight colour is at least half coloured (gold) takes ALL of Rare's painted weight (the tint counts double). "
                    "Brighter, more mirror-like gold; blue-grey metal goes half way to a mirror. Off = by the tint itself")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gilded_material_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day, item 1: the green specks on the Outpost container, mark 381), with "
                    "pdz_pt_rare_weight_Mon14Dec: whether a surface is the GILDED type (a tinted highlight colour) is decided once per "
                    "MATERIAL, from Rare's specular colour CONSTANT, and the reflection takes that constant's hue. Before, it was read "
                    "per texel after Rare's specular MAP: a greenish texel in a grey material's map got a full-weight, full-strength "
                    "green reflection (bright flecks). A material whose colour is in its map (constant white) keeps the grey rule; the "
                    "gold dome (constant 1.00 0.75 0.40, no map) is exactly as before. False = per texel (f28)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gilded_both_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec afternoon, item 1 again: the green specks, without the cost on Trinity 2), with "
                    "pdz_pt_rare_weight_Mon14Dec: a pixel is the GILDED type only as far as BOTH its own highlight colour (f28's rule) "
                    "and its material's one colour (Rare's specular constant x the average of its specular map) are coloured; the "
                    "reflection keeps the pixel's own hue. A greenish texel of a grey material is not gilded; gold stays as f28. No "
                    "pixel takes more of Rare's painted weight than in f28. False = f28 (or pdz_pt_gilded_material_Tue15Dec's rule)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_gilded_both_min_Tue15Dec, 3, "Render",
                     "Full path tracing, with pdz_pt_gilded_both_Tue15Dec: in sixteenths (0..15), how tinted a pixel's own highlight "
                     "colour must be before its material is looked up. 0 = every pixel (the dearest: 0.7 ms of reflection time on "
                     "Trinity 2); higher = cheaper, and a green texel of a grey material keeps up to that share of its reflection")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_highlight_shadow_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day, item 2: the shine on the Outpost's tiled floor that comes through walls, marks "
                    "376-379): a material's highlight is blocked where the light that makes it is blocked. Rare's lamps and its sun / "
                    "moon add their highlight with no shadow (in the original too). Here each light's highlight amount is worked "
                    "out as Rare's programs do, the sun and the two strongest lamps at each pixel are asked with the trace's own "
                    "shadow rays, and Rare's amount is multiplied by the share that is seen. Nothing is added; Rare's fine highlight "
                    "detail stays. False = Rare's unshadowed highlights (f28)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_highlight_shadow_min_Tue15Dec, 0.08, "Render",
                      "Full path tracing (Tue 15 Dec day), with pdz_pt_highlight_shadow_Tue15Dec: the least highlight amount (Rare's "
                      "light buffer units, 1 = full) a light must give a pixel before a shadow ray is spent on it. Smaller = more "
                      "rays (slower), fainter highlights shadowed too")
    .range(0.005, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_highlight_shadow_test_Tue15Dec, 0, "Render",
                     "Full path tracing (testing, Tue 15 Dec day), with pdz_pt_highlight_shadow_Tue15Dec: 1 = no highlight anywhere "
                     "(does the factor reach the picture?), 2 = the sun's / moon's share of the highlight off, 3 = the lamps' share "
                     "off, 4 = the sun's highlight stopped by every piece (not only Rare's shadow casters), 0 = the rule")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_rare_picture_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, part C): on characters and third-person guns (Rare's model folders xenonbodies, "
                    "xenonheads, xenonarmour, guns) Rare's own painted reflection stays, as Rare's material program draws it: its picture, "
                    "its weight or mask, its rise at the edges, times the traced light on the surface. No traced reflection is added for "
                    "it there (the highlight's share stays). Level surfaces, props and the first-person gun are not touched. False = f30")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_nail_coat_Thu17Dec, true, "Render",
                    "Full path tracing (Thu 17 Dec, the tester 06:29, beyond Rare): Jo's nails in her own view wear a clear lacquer (index 1.5: 4 % "
                    "of the light head-on, Schlick's rise at the edges) that mirrors the traced room sharply, on top of Rare's own colour. "
                    "Where: the first-person hands' skin, where Rare's own gloss map is shiny (skin 2 to 8, nails 24 to 66: the nails of all four outfits and nothing else)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_eye_coat_Thu17Dec, true, "Render",
                    "Full path tracing (Thu 17 Dec, the tester 06:29, beyond Rare): everyone's eyes wear the cornea's clear wet coat (index 1.376: "
                    "2.5 % head-on) that mirrors the traced room, on top of Rare's own eye. Where: the lower left quarter of the small-parts "
                    "texture every head of Rare's shares (eye / teeth / brows / earpiece each in their own part)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lip_coat_Thu17Dec, true, "Render",
                    "Full path tracing (Thu 17 Dec, the tester 06:29, beyond Rare): lips wear a thin moist film (water, index 1.33: 2 % head-on), "
                    "as soft as Rare's own gloss there, on top of Rare's own colour. Where: the mask Rare painted into the head's highlight "
                    "map (the lips alone); a head without such a mask keeps Rare's lips")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hair_shadow_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, part C): a character's hair (and other cut-out pieces it wears) shadows the face, neck "
                    "and chest under it. Before, every cut-out piece nearer than 30 cm along a shadow ray was ignored (a rule for leaves). "
                    "Hair still does not shadow hair inside 30 cm. False = f30")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_shine_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day, item 4: the lost shine of Jo's suit, the elite guards' armour, lenses, eyes): "
                    "RARE'S OWN AMOUNT for the traced reflection on a surface where Rare paints one. Rare's material programs add "
                    "picture x the surface's light x weight (a constant, or its painted mask) x its rise at the silhouette; Rare's "
                    "highlight strength is not in that term. f28 scaled the weight by the highlight strength (about 0.3 x the "
                    "specular colour: about 0.01 on Jo's suit) so that the Subway containers would not turn chrome. Here the weight is "
                    "scaled by the LEVEL of the picture Rare painted for the material instead (its average brightness: the containers' "
                    "is one flat grey), and the reflection is added to the paint as Rare adds its picture. The coloured (gilded) share "
                    "of pdz_pt_rare_weight_Mon14Dec, table materials, glass panes, water and every piece without a painted picture "
                    "(hair, skin, straps) are exactly as before. Use with pdz_pt_rare_shine_soft_Tue15Dec. View 35 shows the "
                    "numbers. False = f28")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_shine_soft_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day, item 4), with pdz_pt_rare_shine_Tue15Dec: a painted picture with NO IMAGE "
                    "(one colour, or too small to read; the Subway containers' flat grey) shows no image in Rare's game, only an "
                    "even sheen, so the traced reflection of such a surface is the softest there is. A picture with an image: as "
                    "sharp as before. No more rays. False = as sharp as f28 (a flat picture counts as a mirror)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_shine_hits_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec day, item 4), with pdz_pt_rare_shine_Tue15Dec: the same amount on surfaces met "
                    "by rays (Jo's suit seen in a mirror, the bounce off a painted floor). False = those keep f28's amount")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_chars_Mon14Dec, true, "Render",
                    "Full path tracing (Mon 14 Dec night), with pdz_pt_rare_weight_Mon14Dec: the CHARACTERS type. True = people's armour, "
                    "helmets and visors reflect at Rare's painted weight like every other surface; false = characters keep the rule "
                    "without it (Rare's weight x the highlight's strength)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lobe_share_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec night, speed only): a surface sends its reflection ray as often as it truly reflects "
                    "(its mirror share against its colour's), without the lower limit of a quarter taken from RTX Remix. The light is "
                    "the same on average (the ray is weighed up by how seldom it is sent); weak reflections on rough walls cost a "
                    "third of the rays. Off = Remix's limit")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_refl_rays_Mon14Dec, 0, "Render",
                     "Full path tracing (Mon 14 Dec night, speed only): how often a reflecting surface sends its reflection ray. 0 = as "
                     "often as its share says; 1 = three quarters of that, 2 = 0.6, 3 = half. A ray sent less often is weighed up by "
                     "it: the same light on average, more grain for Ray Reconstruction to clean")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_water_ripple_rare_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec night, the one water rule): level water's mirror is tilted by Rare's ripple at RARE'S "
                    "OWN STRENGTH. Rare moves its mirror lookup by a quarter of the ripple on the screen; a mirror tilted by the whole "
                    "ripple turns the ray 8 to 16 times further and smears the far shore over the sea (the teal patches). The tilt is "
                    "ripple x 0.125 x the view's scale, which turns the ray as far as Rare's lookup moves. In the world's frame: "
                    "nothing slides when the camera turns. Off = the whole ripple")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_soft_steady_Tue15Dec, true, "Render",
                    "(Tue 15 Dec night, Part 2: reflections sharp after path tracing is switched on, dull ~17 s later) how soft Rare's "
                    "painted reflection pictures are (pdz_pt_full_refl_soft_Fri04Dec) is worked out for every picture at once, so "
                    "nothing changes on the screen with time. Off = as before: the table emptied with path tracing and refilled one "
                    "picture every fourth frame. Does nothing while pdz_pt_full_refl_soft_Fri04Dec is off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_soft_whole_Sun13Dec, false, "Render",
                    "(Sun 13 Dec overnight, Fix 7: the Nightclub's frosted panes black / showing the room while turning) a surface "
                    "outside the coat rule whose painted reflection picture has NO IMAGE (one colour, or too small to read: Rare "
                    "shows only a sheen there) gets the softest reflection, as pdz_pt_coat_gloss_Sat12Dec reads such pictures; before, "
                    "the first reading called it a mirror. A surface Rare polished to a mirror stays one. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_coat_gloss_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec, the tester 13:08: the Subway containers chrome again): the clear coat "
                    "(pdz_pt_coat_paint_Fri11Dec) is as SHARP as Rare's own reflection of the surface. Its traced reflection goes "
                    "into one lobe made of Rare's two statements: (1) Rare's highlight exponent n from its gloss map, read as on "
                    "Sat 5 Dec: the mean over a patch the size of a hand, shortened by the bumps of Rare's normal map in that patch "
                    "(the tracer's lobe for Rare's highlight, as wide as a GGX surface of alpha = sqrt(2 / (n + 2)); a true mirror "
                    "from pdz_pt_full_reflection_mirror_Thu03Dec up; a material with no highlight says nothing here), and (2) the "
                    "softness of the reflection picture Rare painted for the material, read completely: a picture with no detail "
                    "is no image (an even sheen), and none is sharper than its own texels. The coat's amount (Rare's weight x mask "
                    "x rise) is unchanged; Ray Reconstruction's roughness guide gets the lobe's width. One rule for every level "
                    "and piece; surfaces without the coat are untouched. Off = f18: the coat is always a perfect mirror")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_coat_gloss_test_Sat12Dec, 0, "Render",
                     "Full path tracing (testing, with pdz_pt_coat_gloss_Sat12Dec): 1 = without the painted picture's softness "
                     "(Rare's gloss alone), 2 = Rare's gloss at the pixel alone, not over the patch, 3 = both. 0 = the rule as "
                     "described")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_polish_rare_soft_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, TRACK B, the Datacore desks: under pdz_pt_polish_Thu10Dec the desk body became a SHARP "
                    "MIRROR of the dark room, Rare's is a soft grey sheen): a polished surface keeps Rare's own softness: its painted "
                    "picture's blur (as Rare drew it) and, on a metal, Rare's gloss (only a metal Rare gave no gloss at all, the Outpost "
                    "domes, is still made sharp). Off = polished surfaces are always sharp mirrors (p42)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_polish_all_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, TRACK B, the tester 07:16: ONE REFLECTION RULE FOR EVERYTHING): pdz_pt_polish_Thu10Dec's "
                    "rule (rare / real) also for the pieces a row of the CHARACTER table gives a material (the white elite Datacore "
                    "troopers' armour, Jo's suits, the ringleaders' suits, held guns and jewellery), whose painted reflection was "
                    "dropped or kept only as a soft coat (weight x mask x the painted picture's average). Only where Rare's weight x mask "
                    "is above pdz_pt_polish_from_Thu10Dec. Coated glass keeps its own rule. Off = as p42")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_polish_from_Thu10Dec, 0.25, "Render",
                      "pdz_pt_polish_Thu10Dec: the least painted weight x mask that counts as polished (0.01 to 1.27)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_steel_pieces_Fri11Dec, "", "Render",
                      "Full path tracing (Fri 11 Dec, TRACK B, the tester: the Datacore desks dark navy, Rare's grey steel): pieces (hex keys, "
                      "space-separated) that Rare makes steel (bullets METAL, a painted reflection through its mask) but the table traced "
                      "as a non-metal: traced as STEEL, F0 = pdz_pt_steel_f0_Fri11Dec (not times the paint texture), Rare's own gloss and "
                      "specular map's mask. The desks' body: 5946DE18E14E0987. Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_steel_spec_map_Fri11Dec, true, "Render",
                    "pdz_pt_steel_pieces_Fri11Dec: Rare's specular map still scales the steel (its colour x F0, its alpha x the "
                    "reflection). false = the steel's own F0 everywhere on the piece (Rare's map is its highlight's, not the metal's)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_steel_f0_Fri11Dec, "0.56 0.57 0.58", "Render",
                      "pdz_pt_steel_pieces_Fri11Dec: the steel's F0 (linear r g b; measured iron / steel)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_rare_metal_programs_Thu10Dec, "", "Render",
                      "Full path tracing (Thu 10 Dec night, TRACK B, the tester 19:27: the Datacore desks duller than Rare's): programs (hex, "
                      "space-separated) whose pieces Rare makes steel (bullets METAL, a painted reflection through its mask) but the table "
                      "traced as a non-metal (F0 0.04): traced as a metal by the tester's recipe (texture x Rare's painted strength, Rare's own "
                      "gloss). The desks' body: 1567C7E9CA11EEAF. Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_metal_painted_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec night, TRACK B, the tester 19:27: the Datacore desks): a metal of the programs in "
                    "pdz_pt_metal_rare_colour_programs_Thu10Dec is PAINTED metal: its texture is the paint (lit as Rare lights it), F0 0.04, "
                    "Rare's own gloss (before: bare metal, texture x 0.075 = near black)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_metal_rare_colour_programs_Thu10Dec, "DEE2AF0CBB57E10D", "Render",
                      "The programs pdz_pt_metal_rare_colour_Thu10Dec acts on (hex, space-separated; empty = every metal). Default: the "
                      "Datacore desks' program")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_waterfall_reflect_Fri04Dec, true, "Render",
                    "Full path tracing: the Mansion's waterfalls reflect, as much as water does (2 % straight on, more at a shallow "
                    "angle), broken up into glints. The game's own animated sheet is unchanged underneath. Off = no reflection, as the "
                    "game draws them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_waterfall_owner_Fri18Dec, false, "Render",
                    "Full path tracing (the tester, 17 Dec: the waterfalls REFLECTIVE like the River / Temple pool water): the waterfall's traced "
                    "reflection (pdz_pt_full_waterfall_reflect_Fri04Dec) is on although it is a look of ours, not Rare's. Off = as f28 to "
                    "f37: no reflection in the falling water")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_waterfall_mansion_Wed30Dec, true, "Render",
                    "Full path tracing (Wed 30 Dec, the Mansion, level 4 only): on the Mansion the falling water reflects "
                    "(pdz_pt_waterfall_owner_Fri18Dec) and takes the moon's shadow from the trace (pdz_pt_waterfall_shadow_Fri18Dec), "
                    "as if both were set. Off = those two switches as they are set (both off by default). Other levels are not touched")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_waterfall_shadow_Fri18Dec, false, "Render",
                    "Full path tracing (Fri 18 Dec, item 6a): the waterfall's sheet takes the sun's (moon's) shadow from the TRACE. Rare's "
                    "waterfall program lights its sheet itself and looks the shadow up in Rare's shadow map (the hard pine shadow that "
                    "stood on the water in both pictures); the water trace now sends one traced shadow ray per waterfall pixel and the "
                    "program uses that in place of its own lookup. Rare's light colours and amounts are unchanged. Needs the waterfall's "
                    "traced pass (pdz_pt_waterfall_owner_Fri18Dec). Off = Rare's shadow map on the sheet")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_refl_fx_Fri04Dec, true, "Render",
                    "Full path tracing: reflections show Rare's light beams and its glowing sprites (sparks, flashes), with "
                    "Rare's own shapes, textures, colours and blending. They are only seen: they give no light and cast no shadow")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_pt_fx_cards_Wed23Dec, 0, "Testing",
                     "TESTING TOOL (Wed 23 Dec, the fixes job, item 4): which of Rare's sprite cards are left OUT of the traced reflections, "
                     "to find the kind that leaves a square: +1 a mask weight under 1, +2 a mask weight of 1, +4 blended over the picture, "
                     "+8 added to it, +16 the corners' colours differ. 0 = none (all cards count)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_fx_mask_Tue22Dec, true, "Render",
                    "Full path tracing (Tue 22 Dec night, E2: reflected effects look square, River marks 126-129): Rare's sprite program "
                    "shapes a sprite by TWO textures: its flipbook picture and a mask (texture 2, at the corners' own coordinate, by the "
                    "amount in its constant c[0].y). Reflections read the flipbook alone, so a flame filled its whole square. With this "
                    "the mask is read too, as Rare's program does: colour and opacity x (1 + c[0].y x (mask - 1)). Off = the flipbook alone")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Sat 26 Dec, the River rocks) the depth's point is only as exact as Rare's own sums: four switches, each on, each hot
REXCVAR_DEFINE_BOOL(pdz_pt_round_level_Sat26Dec, true, "Render",
                    "Full path tracing (Sat 26 Dec, the River rocks): how far the picture's depth can lie from the traced surface is worked "
                    "out from the camera's place in the level, not taken as the same share of the distance everywhere. Rare's vertex "
                    "programs make the clip depth and the clip distance as two sums over the level's own coordinates (15 000 at the "
                    "Rooftops, 100 000 at the end of the River's ride), each rounded, and the depth keeps their difference, 3.6 cm: the "
                    "search for the traced surface under a pixel and the test that a traced piece is the one the picture shows take that "
                    "bound. Off = 0.5 cm + 0.5 % and 5 cm + 2 % of the distance on every level, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_highlight_on_traced_Sat26Dec, true, "Render",
                    "Full path tracing (Sat 26 Dec, the River rocks): the rays that ask whether Rare's highlight at a pixel is in shadow "
                    "(pdz_pt_highlight_shadow_Tue15Dec) start from the traced surface under the pixel, as every other ray of the picture "
                    "has since 18 Dec, not from the depth's rounded point. Off = from the depth's point: far from the level's origin it "
                    "lies inside the rock at some camera angles, and the rock's shine went out in patches for single frames")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_start_cutout_Sat26Dec, true, "Render",
                    "Full path tracing (Sat 26 Dec, the River rocks): the search for the traced surface under a pixel stops at a cut-out "
                    "piece where its texture is solid (the shadow rays' own alpha test) and goes on where it is not. Off = cut-out pieces "
                    "are passed: a pixel of a cut-out layer started its rays on the surface under the layer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_motion_traced_Sat26Dec, true, "Render",
                    "Full path tracing (Sat 26 Dec, the River rocks): the motion Ray Reconstruction is given for a piece of the still world "
                    "is worked out from the traced surface under the pixel and from one matrix, last frame's view out of this frame's "
                    "(made in double precision), not from the depth's rounded point carried through the level's coordinates and back. "
                    "Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_refl_fx_border_Sat26Dec, true, "Render",
                    "Full path tracing (Sat 26 Dec, the flames job: the hovercraft's flames are orange squares in the water, River "
                    "marks 126-129 and play_clean marks 84, 86): Rare draws a flame on a card bigger than its picture (the picture is "
                    "turned inside the card) and reads the flipbook with its own addressing: nothing outside the picture (a clear "
                    "border), across and down. Reflections repeated the picture there, so the card's corners filled with pieces of "
                    "flame. With this every sprite's flipbook is read with the addressing Rare's own texture setting gives (repeat, "
                    "mirror, edge or clear border, with the same half-texel fade). Off = the picture repeated, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_real_light_Sat05Dec, true, "Render",
                    "Full path tracing: light is added up as light. The game's numbers are screen values (half the number is about a "
                    "quarter of the light), and adding them up as they are makes light that has bounced far too dark: black rooms "
                    "beside sunlit doorways. One lamp on a wall looks the same either way. Off = added up as screen values")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_fx_emit_Fri04Dec, true, "Render",
                    "Full path tracing: the game's laser tripwires give off light, in their own colour and brightness")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rt0_right_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec): the sun on a point seen in a reflection (water, the planar view, glossy "
                    "reflections) takes Rare's painted sun mask from where that pass really has it. Off = as before: those "
                    "passes read the traced picture's colour as the mask (reflected on-screen points too dark at night)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_exposure_rare_eye_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec, the tester 12:57): the traced picture's exposure follows Rare's own eye. Each "
                    "frame it eases toward Rare's light / the traced light by Rare's exposure loop's own share (1 - 0.95^(30 dt)), "
                    "so the game's eye adaptation (La, its tone map) sees Rare's scene level and adapts as in Rare's picture going "
                    "from bright to dark places. Off = one running mean for the whole level (dark rooms stay at the outdoor exposure)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_exposure_rare_lamps_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec, item 8; OFF until the tester has judged it): the exposure matches the traced picture "
                    "to Rare's only where Rare's real lamps and its sun fall. Off = as before: over all 640 points alike, where "
                    "Rare's flat ambient and fill lights (its stand-in for bounced light) count; a room whose traced shadows are "
                    "darker than that stand-in was lifted as a whole and its pools of lamp light went too bright (the washed-out "
                    "Lab, marks 366-368). On: a point counts by the share of Rare's light there that comes from a light source "
                    "(its sun through its shadow map, its lamps proper), so lit surfaces come out as bright as Rare's and the "
                    "shadows are as dark as the traced light makes them. No curve, one factor for the picture as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_exposure_rare_eye_rate_Thu10Dec, 3.0, "Render",
                      "Full path tracing (Thu 10 Dec, testing): with pdz_pt_exposure_rare_eye_Thu10Dec, how much faster than Rare's "
                      "exposure loop the traced exposure eases (1 = Rare's own rate; Rare's own La then eases on top)")
    .range(0.25, 20.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Thu 10 Dec 18:40, the owner 15:51 / 15:52: the desert 187 room's border tiles) a marble's sheen on the floor tiles of the textures
// named here, on every level where they appear: a non-metal (F0 0.04, Fresnel) with Rare's own gloss kept in a polished
// roughness range. Named by the colour texture's CONTENT (the texture cache's identity, XXH3 of its first 4 KB, as the
// material readout prints it): the same picture on any level, not a program (the mosaic, walls and other floors share them)
REXCVAR_DEFINE_BOOL(pdz_pt_marble_tiles_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec, the tester 15:51): the floor tiles whose colour texture is listed in "
                    "pdz_pt_marble_textures_Thu10Dec are traced as polished marble (non-metal F0 0.04, Rare's gloss kept within "
                    "pdz_pt_marble_rough_lo/hi). Off = Rare's own gloss and the level table's kind")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_marble_textures_Thu10Dec, "", "Render",
                      "Full path tracing (Thu 10 Dec), with pdz_pt_marble_tiles_Thu10Dec: the colour textures (16-digit content keys "
                      "as the material readout prints them, 'content ...'; spaces or commas between) traced as marble")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_marble_rough_lo_Thu10Dec, 0.10, "Render",
                      "Full path tracing (Thu 10 Dec): the marble tiles' smoothest roughness (Rare's own gloss is kept within lo .. hi)")
    .range(0.02, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_marble_rough_hi_Thu10Dec, 0.22, "Render",
                      "Full path tracing (Thu 10 Dec): the marble tiles' roughest roughness (polished stone: sharp-ish reflections)")
    .range(0.02, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_bounce_dark_extra_Thu10Dec, 0, "Render",
                     "Full path tracing (Thu 10 Dec, TRACK C, the tester 20:00 Bridge temple 'mushy'): where a pixel's path finds NO "
                     "direct light (no lamp, sun or glow reaches it: a room lit only by bounce), its bounced light is the mean of "
                     "1 + this many bounce rays instead of one. The same light on average (only more samples), far less grain "
                     "for Ray Reconstruction to smear into blotches where Rare's eye lifts a dark room. Only on the levels in "
                     "pdz_pt_bounce_dark_levels_Thu10Dec. 0 = off (one ray, as before)")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_bounce_dark_levels_Thu10Dec, "lvl12", "Render",
                      "Full path tracing (Thu 10 Dec, TRACK C): the levels (data table names, space-separated: datacore subway "
                      "nightclub mansion lvl3 .. lvl13) where pdz_pt_bounce_dark_extra_Thu10Dec acts; 'all' = every level. "
                      "Default lvl12 (the Bridge, the owner's report)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Fri 11 Dec, item 2d, testing: tree shadows that sway) which main-view programs draw the pieces Rare draws into its sun
// shadow map with the wind program (vertex program 0A5DA82A...): logged every 5 s. Logging only
// (Fri 11 Dec, the owner: item 2a, the Datacore sun) testing: the pieces that stop the sun's traced shadow ray at the turn
// probe's 256 points of the picture, by key, every 2 s (the 16 with the most points), and whether Rare draws them into its
// sun shadow map (needs pdz_pt_sun_rare_casters_Tue08Dec for that part). Logging only
REXCVAR_DEFINE_BOOL(pdz_pt_sun_blocker_log_Fri11Dec, false, "Debug",
                    "Full path tracing (testing): log the pieces that stop the sun's traced shadow ray over the picture, by key, "
                    "every 2 s. Logging only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Fri 11 Dec, the owner: item 2a, Datacore's sun lost at 154 / 102) the sun's traced shadow ray passes the named pieces of
// Datacore's dome room that Rare never draws into its sun shadow map (the hex window onto the sea and the dome pieces named by
// pdz_pt_sun_blocker_log_Fri11Dec, run i3sunb_Fri11Dec), as Rare's own sun does there; every other ray still hits them,
// and every other piece casts as before (the walkway door keeps its shadow: no judging, unlike pdz_pt_sun_rare_casters_Tue08Dec)
REXCVAR_DEFINE_INT32(pdz_pt_sun_chain_log_Sat12Dec, 0, "Debug",
                     "Full path tracing (Sat 12 Dec, testing: the Datacore sun): log EVERY piece the sun's traced shadow ray crosses "
                     "from the probe's points of the picture, nearest first, down to this many pieces deep (the older blocker log "
                     "names one arbitrary piece a point): by key, with its distance, its material flags, whether it is a kept-level "
                     "piece and whether Rare draws it into a shadow map. Every 10 s. 0 = off. Logging only")
    .range(0, 16)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_sun_dome_pass_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec): Datacore's sun comes through the dome room as Rare's does: the sun's shadow "
                    "ray passes only the named dome pieces Rare keeps out of its sun shadow map (pdz_pt_sun_dome_pieces_Fri11Dec). "
                    "Off = they stop the sun (the walls at the server room lose Rare's sun shafts)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_sun_dome_pieces_Fri11Dec, "ADF3EFD619B9488F", "Render",
                      "Full path tracing (Fri 11 Dec), with pdz_pt_sun_dome_pass_Fri11Dec: the pieces (16-digit keys; spaces or "
                      "commas between) the sun's shadow ray passes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_wind_census_Fri11Dec, false, "Render",
                    "Full path tracing (Fri 11 Dec, testing): log which main-view programs draw the wind-moved pieces of Rare's sun "
                    "shadow map (vertex program 0A5DA82A), whether they are rooms of the static scene, and their triangles a frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_frosted_panes_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec, TRACK C, the tester's mark 150, the Mansion laser room): the round floral panes are "
                    "FROSTED GLASS, a thin translucent surface: the moon, the sky and the courtyard's light behind a pane shine "
                    "through it (seen and in the bounce, so the pane glows by what is behind it and gives that light to the room), "
                    "as Rare's pane shows its pattern lit. The pieces: the programs in pdz_pt_frosted_programs_Thu10Dec, on the "
                    "levels in pdz_pt_frosted_levels_Thu10Dec. Off = an opaque disc lit from the room's side only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_frosted_programs_Thu10Dec, "D0CF64C9ED1C697C", "Render",
                      "Full path tracing (Thu 10 Dec, TRACK C), with pdz_pt_frosted_panes_Thu10Dec: Rare's surface programs (16-digit "
                      "hex, spaces between) whose pieces are frosted glass. Default: the Mansion's round floral panes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_frosted_levels_Thu10Dec, "mansion", "Render",
                      "Full path tracing (Thu 10 Dec, TRACK C), with pdz_pt_frosted_panes_Thu10Dec: the levels (data table names, "
                      "spaces between; 'all' = every level) where those programs are frosted glass. Default mansion")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_laser_seen_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec): reflections show the laser tripwires (a glossy panel or floor mirrors the "
                    "beam in its own colour, 1 cm thick, spread as the reflection is). Off = reflections pass through the "
                    "beams (they still give their light)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 15 Dec day, item 3c: the owner's mark 150, the Mansion laser room: 'moving laser beams leave a trail')
REXCVAR_DEFINE_BOOL(pdz_pt_laser_after_rr_Tue15Dec, false, "Render",
                    "Full path tracing with Ray Reconstruction (Tue 15 Dec day): the laser tripwires' own lines are kept out of "
                    "the picture Ray Reconstruction gathers over frames and drawn after it. Rare draws each beam as a line one "
                    "pixel wide with no surface, depth or motion behind it in Ray Reconstruction's guides, so a moving beam was "
                    "held where it had been (a trail). With this on the beam's pixels in Ray Reconstruction's picture are filled "
                    "from the picture beside them, and after it each beam is drawn from the game's own data for this frame (its "
                    "two ends, its colour, one scene pixel wide, hidden behind what is nearer). A beam behind glass or water is "
                    "left as before. The beams' light and their reflections are not changed. Off = Rare's line goes through "
                    "Ray Reconstruction")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_laser_after_rr_test_Tue15Dec, 0, "Render",
                     "Full path tracing (testing, Tue 15 Dec day), with pdz_pt_laser_after_rr_Tue15Dec: 1 = the beams are taken out "
                     "of Ray Reconstruction's picture and NOT drawn after it (no beam may be left: what is left is where the "
                     "game's data and Rare's drawn line disagree), 2 = Rare's line stays in Ray Reconstruction's picture and the "
                     "line from the game's data is drawn over it in green (the two must lie on each other), 0 = the rule")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_edge_check_Sat05Dec, true, "Render",
                    "Full path tracing: where a surface's light rays start is checked to be on the side the eye sees, so no light leaks "
                    "in along edges and grooves. Off = not checked")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_paths_Mon07Dec, 1, "Graphics",
                     "Full path tracing (Mon 7 Dec, part 4): independent paths a pixel for the light (lamps, sun, glow, the bounce), "
                     "averaged before the denoiser: 1 (as before), 2 or 4. Cleaner and sharper input for Ray Reconstruction; costs "
                     "about that many times the trace pass. Reflections stay one ray a pixel")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Mon 14 Dec night, the owner: "everything from Rare first, then I can tweak") RARE FIRST. Our own look layers leave the preset; each
// stays its own F4 switch (LAYERS_Mon14Dec.md has the list and what each did). In the preset: on with pdz_pt_recommended
REXCVAR_DEFINE_BOOL(pdz_pt_rare_first_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec): RARE FIRST. With the preset (pdz_pt_recommended), our own look layers are out of it: the "
                    "clear coat and its gloss rule, the polish rule, the hand-made character table, the tables' material kinds (physical "
                    "metal / non-metal rules), mirror / clear-glass replacement, listed shine, the water reflectance rule, the "
                    "reflecting waterfalls. Every surface then follows Rare's own material data. false = the preset as it was in f27. "
                    "Each layer is still its own switch (set it true to have it back)");
REXCVAR_DEFINE_BOOL(pdz_pt_table_kinds_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec), with pdz_pt_rare_first_Mon14Dec: the data tables' material kinds (metal / non-metal / "
                    "glass by Rare's bullet impact type, then the physical rule in place of Rare's own) are back, as in f27");
REXCVAR_DEFINE_STRING(pdz_pt_census_dir_Mon14Dec, "pt_census" /* (Wed 30 Dec, the 2.0 package: a folder of the game's own, not a developer's path) */, "Testing",
                      "Path tracing, testing tool (Mon 14 Dec): the folder the census (pdz_pt_census_Mon07Dec) writes its material and light "
                      "tables to as <level>_materials.csv / <level>_lights.csv (changes nothing in the picture)");
REXCVAR_DEFINE_BOOL(pdz_pt_recommended, false, "Graphics",
                    "Path tracing: the recommended set. Turns on every switch the register (SWITCHES.md) lists as PROVEN or "
                    "APPROVED, at its recommended value, in one go. Off = each switch as set on its own")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_recommended_drop, "", "Graphics",
                      "Path tracing (Wed 9 Dec): switches taken OUT of the recommended set (pdz_pt_recommended), kept in the "
                      "settings file. Names separated by spaces or commas, full (pdz_pt_light_target_Mon07Dec) or short "
                      "(light_target). A preset switch turned OFF in the game also leaves the set until it is turned on "
                      "again or the game restarts. Empty = the whole set")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_preset_5090_ultra_Mon07Dec, false, "Graphics",
                    "Full path tracing (Mon 7 Dec, part 4): the 5090 ULTRA preset. The scene's size follows the card's time to hold "
                    "60 real frames a second before frame generation (pdz_pt_dlss_quality_Fri04Dec's auto, aimed at 15 ms: from the "
                    "Quality size down to Performance where a place is heavy, up towards DLAA where it is light), and Rare's fog on the "
                    "reflections counted once (pdz_pt_fog_once_Mon07Dec). Use with frame generation 1 for 120 on the screen. Off = "
                    "your own choices of those settings")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_fog_once_Mon07Dec, false, "Graphics",
                    "Full path tracing (Mon 7 Dec, part 4): Rare's fog on the traced reflections (shiny floors, planar mirrors, glass) "
                    "counts the stretch from the eye to the reflecting surface once. Off = that stretch is fogged twice (once in the "
                    "reflection, once more by the surface's own fog laid over it): far reflections too dim and too much of the fog's "
                    "colour, a milky veil")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_guide_mip_Mon07Dec, false, "Graphics",
                    "Full path tracing (Mon 7 Dec, part 4): Ray Reconstruction's colour guide (diffuse albedo) reads the textures at "
                    "the same detail as the game's own draws while the scene is drawn smaller (the mip bias NVIDIA's guide asks for, "
                    "log2(render / display) - 1). Off = the guide's textures at the smaller size's detail, a mip or more blurrier than "
                    "the picture they guide (the denoiser smooths the difference away)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_gun_Sat05Dec, true, "Render",
                    "Full path tracing: the first-person gun and hands are lit and reflect by tracing too, by the game's own "
                    "materials (needs DLSS Ray Reconstruction). Off = as the game draws them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_turn_log_Sat05Dec, 1, "Debug",
                     "Full path tracing, log: what the light is made of while you turn on the spot (the sun's direction, colour "
                     "and strength, the sky's and the ground's colour, the lights, the pieces in the traced scene). None of "
                     "it may change. 0 = off, 1 = one line after each turn, 2 = every frame as well, 3 = (testing) the sun shadow blockers by distance")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_glow_cards_Thu03Dec, false, "Debug",
                    "Full path tracing, groundwork, off: additive draws of indexed geometry in the late pass join the "
                    "traced scene each frame as light sources that only bounce rays see. At the Mansion start, the "
                    "club fountain and the docks the only such draws are a screen-space effect mesh (its texture is a "
                    "copy of the screen), not glow cards: nothing to gain there. Strength above 8 = testing view")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_glow_cards_strength_Thu03Dec, 1.0, "Render",
                      "Full path tracing: the glow cards' light against what Rare draws (1 = the card's own picture)")
    .range(0.0, 16.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_blended_pieces_Sat05Dec, true, "Render",
                    "Full path tracing: a piece the game lays down as depth only and then draws blended by its texture's alpha (a "
                    "strap on a character) is taken into the traced scene from its blended draw, with its texture and cut by "
                    "its alpha. Off = as before: from the depth draw, which has no texture: a solid black shape in reflections. "
                    "Read at start")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_scaled_Sat05Dec, true, "Render",
                    "Full path tracing: lamps whose glow the game scales by a value its vertex program looks up per vertex (the "
                    "level's vertex-light table) get their glow at traced hits (in mirrors, and as light into the room) when "
                    "every vertex of the piece has the same value; a piece with mixed values gets none. Off = as before: none "
                    "of them glow at traced hits")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glow_scaled_log_Sat05Dec, false, "Render",
                    "Full path tracing, testing: for each piece whose glow is scaled by a value the vertex program looks up in a "
                    "table, log once which table entries its vertices use. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_body_log_Sat05Dec, false, "Render",
                    "Full path tracing, testing: log how the game draws each piece of the player's own body (program, blending, "
                    "depth, alpha test, two-sided), once per piece and state. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_cutouts_Thu03Dec, true, "Render",
                    "Full path tracing: Rare's alpha-tested geometry (leaves, vines, fences) is cut out for the rays by its "
                    "texture's alpha, as Rare cuts it out for the eye: light and reflections pass through the gaps. Off = "
                    "whole cards (dark foliage, blocky leaf shadows). Read when the game starts")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_flash_new_Fri04Dec, true, "Render",
                    "Full path tracing: only effects that really flash (gunfire, sparks, explosions, fireworks) give off light; "
                    "a lamp's glow no longer does for a moment when it comes into view")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flash_merge_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec, TRACK C): an explosion's glowing sprites light the scene as a few lights, "
                    "not up to 16: lights within pdz_pt_flash_merge_cm_Thu10Dec of each other become one, and at most "
                    "pdz_pt_flash_merge_max_Thu10Dec stay (the weakest join the nearest kept one). All their light is kept "
                    "(summed at their area-weighted centre); the frame-rate dip of a blast (Datacore sentries) is the cost of "
                    "the many lights. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_flash_merge_max_Thu10Dec, 4, "Render",
                     "Full path tracing (Thu 10 Dec, TRACK C): pdz_pt_flash_merge_Thu10Dec's most flash lights a frame (1-16)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_flash_merge_cm_Thu10Dec, 300.0, "Render",
                      "Full path tracing (Thu 10 Dec, TRACK C): pdz_pt_flash_merge_Thu10Dec's distance (cm) within which "
                      "flash lights become one")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_flash_lights_Thu03Dec, true, "Render",
                    "Full path tracing: Rare's glowing effect sprites (muzzle flashes, sparks, explosions, fire: its additive "
                    "particle quads) light the scene, with traced shadows, where Rare gave them no light of their own. The "
                    "light is the sprite as drawn that frame: its place, size, colour and brightness")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_flash_reach_Thu03Dec, 25.0, "Render",
                      "Full path tracing: how far a flash light reaches, as a multiple of its sprite's size (a 20 cm muzzle "
                      "flash at 25 reaches 5 m, falling off as Rare's own lights do)")
    .range(1.0, 200.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_full_flash_strength_Thu03Dec, 1.0, "Render",
                      "Full path tracing: a flash light's brightness as a multiple of its sprite's own colour")
    .range(0.0, 16.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_flash_hold_frames_Thu03Dec, 0, "Debug",
                     "Path tracing (testing): a flash light stays lit this many frames after its sprite, so a test picture "
                     "can catch it (0 = as drawn: the light lives exactly as long as Rare's sprite)")
    .range(0, 600)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_flash_probe_Thu03Dec, false, "Debug",
                    "Path tracing (testing): logs how Rare's blended effect draws deliver their vertices (a few lines a "
                    "program pair, more in the seconds after pdz_test_mark changes)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_slots_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, the glass log, track A chunk 3): what Rare's glass has that the tracer did not "
                    "read. (1) COATED GLASS: a surface Rare's bullets call glass and Rare gives a painted reflection (the "
                    "Nightclub's #98 corridor walls, its front windows) reflects the traced scene as strongly as Rare painted it: "
                    "Rare's reflection weight x its painted picture's average colour x Rare's own rise at the edges (its program's "
                    "formula, with the traced view in place of the picture), and stays as solid as Rare draws it (no see-through "
                    "layer); before, the materials table made it plain 4 % glass and dropped Rare's weight. Needs the data tables "
                    "(pdz_pt_data_tables_Mon07Dec) for Rare's bullet type. (2) CONSTANT GLOW: the 7 programs that add a fixed colour "
                    "unlit (the front windows' dim blue, Rare's c8 x c9) keep it, as glow that only shows. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 8 Dec, track A, the owner 21:04 / 21:05, club marks 125-127: the bulletproof glass looks self-lit, a flat blue / pale cyan
// that ignores the room's orange light) glass slots' part (2) keeps the constant colour 7 of Rare's glass programs add
// unlit (c8 x c9) as glow; Rare's own picture has the same flat blue (mark 126), but in a traced room it no longer matches the
// light round it. With this, that constant is left out: the pane shows only its traced reflection (and what Rare draws
// through it), so it takes the room's light. Coated glass (part 1) is unchanged.
// (Tue 8 Dec, track A, the owner's Datacore marks 101-105 / 154: no sun in the rooms under the sea) The traced sun ray stopped on
// Datacore's ceiling: a solid piece of the kept level that Rare never draws into its sun shadow map, so in Rare's picture the
// sea light reaches the walls. With this on, the sun's shadow ray follows Rare's own caster data: a kept-level piece Rare has
// not drawn into its shadow map on this level, while drawing that map, does not stop the sun (every other ray still hits it).
REXCVAR_DEFINE_BOOL(pdz_pt_sun_rare_casters_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec): the sun's shadow rays pass the kept-level pieces Rare never draws into its sun "
                    "shadow map (Datacore's ceiling over the sea), as Rare's own sun shadows do; every other ray still hits them. "
                    "Off = every piece casts the sun's shadow, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 9 Dec, track A, the owner 06:57 / 07:01: the Mansion's moonlit tree shadows gone in p35) with Rare's sun casters on, a
// shadow ray that only passed pieces judged "not drawn into Rare's map" counted as lit: if the judging misses a real caster
// (a canopy whose map draw has another key, or one Rare's map holds only part of the time), its shadow is lost. With this
// on, such a ray takes Rare's OWN shadow-map answer at that point (its G-buffer RT0.x: what Rare's picture shows there):
// Datacore's sea window stays lit (Rare's map has no window), a canopy Rare casts stays in shadow.
REXCVAR_DEFINE_BOOL(pdz_pt_sun_casters_rare_map_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec), with Rare's sun casters (pdz_pt_sun_rare_casters_Tue08Dec / the preset): "
                    "where the sun's or moon's traced shadow ray got through only past pieces judged to be outside Rare's "
                    "shadow map, the point takes Rare's own shadow-map answer there instead of full light, so shadows Rare "
                    "has (the Mansion's tree canopy) stay while Datacore's sea light still comes in. Off = as p35")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Wed 9 Dec night, the owner 17:59: traced tree shadows, item 6) the sun's / moon's traced shadow ray hits EVERY piece (the
// Mansion's alpha-tested canopy included: its leaves cut by their alpha as every ray does) except the few pieces named
// here, which Rare deliberately keeps out of its sun: Datacore's hex window onto the sea (piece ADF3EFD619B9488F, "never
// in Rare's shadow map, in view 540 frames with it", sun2_datacore_Tue08Dec). No shadow-map answer, no judged list.
REXCVAR_DEFINE_BOOL(pdz_pt_sun_pass_listed_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec night): the sun's and moon's traced shadow rays pass ONLY the pieces named in "
                    "pdz_pt_sun_pass_pieces_Wed09Dec (Datacore's hex window onto the sea, which Rare keeps out of its sun); "
                    "every other piece, the Mansion's tree canopy included, casts its traced shadow. Off = every piece casts "
                    "(unless pdz_pt_sun_rare_casters_Tue08Dec)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_sun_pass_pieces_Wed09Dec, "ADF3EFD619B9488F", "Render",
                      "Full path tracing (Wed 9 Dec night), with pdz_pt_sun_pass_listed_Wed09Dec: the pieces (16-digit keys, "
                      "as the sun-caster log names them; spaces or commas between) the sun's shadow ray passes")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Thu 10 Dec, the owner 04:19 / 04:25: the bridge pools with the lamp at the flame) the bridge lantern's base plate (piece
// C78F29614D85989F, program C127B524CD94EA87: the crosshair sweep pieces1_Thu10Dec; its panes already let rays through) stands
// between the flame and the deck. Named pieces only, and only for a lamp's own shadow ray inside its fixture zone
// (Thu 10 Dec, the owner 04:19 / 04:25: KEEP THE BOUNCE, fix what overcounts it) over2_Thu10Dec, testing view 32: 89-98 % of the
// first bounce's light on the Mansion bridge deck, its rails and the snow at 144 is lamp light sent back by surfaces within 30 cm
// of the lamp: the lantern's own housing, lit point-blank (inverse square, up to ~60 x the deck's light). Rare's lamp is the
// whole lantern's light already (the rule its glow cards and glowing shades follow: they give no light of their own)
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_fitting_once_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec): a lamp's light is counted once. In the bounced light (and the SHaRC cache that "
                    "holds it), a lamp does not light the surfaces within pdz_pt_lamp_fitting_cm_Thu10Dec of itself (its own lantern, "
                    "shade or bracket): Rare's lamp stands for the whole fitting's light, as its glowing shades and glow cards already "
                    "do. Surfaces seen directly and in reflections are lit as before (the lantern still looks lit). Off = the fitting "
                    "lit by its lamp sends that light out again")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_pt_lamp_fitting_cm_Thu10Dec, 30.0, "Render",
                      "Full path tracing (Thu 10 Dec), with pdz_pt_lamp_fitting_once_Thu10Dec: how near a lamp (cm) a surface counts as its fitting")
    .range(1.0, 100.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_pass_listed_Thu10Dec, false, "Render",
                    "Full path tracing (Thu 10 Dec): a lamp's shadow ray passes the pieces named in pdz_pt_lamp_pass_pieces_Thu10Dec "
                    "(the Mansion bridge lanterns' six pieces: base plate, pedestal, rail, post, snow) inside the lamp's own fixture "
                    "zone and only where it meets them BELOW the light (the lantern's floor and what is under it; its posts and roof "
                    "still shadow light going level or up), as it passes a lantern's glowing shade; they still shadow every other "
                    "light, the sun and the bounced light. Off = they shadow their lamp")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_pass_listed_mansion_Wed30Dec, false, "Render",
                    "Full path tracing (Wed 30 Dec, the Mansion, level 4 only: every lantern by the same rules): on the Mansion "
                    "pdz_pt_lamp_pass_listed_Thu10Dec counts only with this switch on. Off (the default) = the bridge lanterns' six "
                    "named pieces shadow their lamp as every other lantern's do. On = as before: they let their lamp's light down. "
                    "Other levels are not touched")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_lamp_pass_pieces_Thu10Dec, "C78F29614D85989F,C1A21B91B83D013C,D622868FB988B0DB,27B5975882CE807D,1A04F29C630BD75B,23D519C5F488781D", "Render",
                      "Full path tracing (Thu 10 Dec), with pdz_pt_lamp_pass_listed_Thu10Dec: the pieces (16-digit keys, as the "
                      "material readout names them; spaces or commas between) a lamp's shadow ray passes inside its fixture zone")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_no_const_glow_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec), with pdz_pt_glass_slots_Mon07Dec: Rare's constant unlit colour on its "
                    "bulletproof / coated glass (the club's blue windows, the glass-block bar) is left out, so the pane "
                    "shows its traced reflection of the room instead of a flat self-lit colour. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_highlight_Mon07Dec, false, "Render",
                    "Full path tracing (Mon 7 Dec, track A chunk 4, the rock detail at mark #100): Rare's own sharp highlight kept "
                    "at Rare's strength. Rare's material programs make a highlight as (the light buffer's colour) x (the light "
                    "buffer's highlight amount: its own exponent per pixel, from the normal map) x its specular strength. Traced, "
                    "the light buffer's colour is the traced light, so the highlight followed the traced light (soft, dim on "
                    "rough rock) and the grain went flat. On: each pixel's highlight amount is scaled so the highlight has the "
                    "strength of Rare's own light there (Rare's sun with its shadow map, sky / ground fill and lamps, worked out "
                    "as the exposure meter does) and the traced light's colour. Exponent, strength and maps stay Rare's. "
                    "Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Mon 14 Dec, the owner 07:39: "remove our glass layer and let Rare's own glass materials reflect their own way")
REXCVAR_DEFINE_BOOL(pdz_pt_glass_rare_Mon14Dec, false, "Render",
                    "Full path tracing (Mon 14 Dec): RARE'S OWN GLASS. Our traced glass pass does not run and no pane of Rare's glass "
                    "joins the traced scene: every piece Rare draws as glass (windows, display cases, laser and frosted panes, the "
                    "first-person guns' magazines and lenses) is drawn exactly as Rare draws it, with its own painted reflection "
                    "picture and see-through amount, over the traced scene behind it. Solid pieces Rare's data calls glass (the "
                    "Nightclub's coated glass, its front windows) keep Rare's painted picture too and get no traced reflection. "
                    "Metal, water, the clear coat and everything else stay traced. Off = our traced glass as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_glass_Fri04Dec, true, "Graphics",
                    "Full path tracing: Rare's glass reflects the traced room (its own opacity and reflection mask say how "
                    "much) in place of its painted reflection; the view through it stays Rare's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_normal_true_z_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B4: reflections that slide as you turn on the spot): the third part of a surface's "
                    "direction comes from Rare's own tangents instead of being rebuilt from the two parts the game stores. Those two are "
                    "a little short, so near edge-on the rebuilt part was up to 3.6 degrees off and changed as the camera turned (a "
                    "mirror doubles that). Surfaces without tangents as before. Switched on it must be there at the start of the game; "
                    "off and on again works at once after that. Off = as f33")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_normal_fine_z_Wed30Dec, true, "Render",
                    "Full path tracing (Wed 30 Dec: reflections that stand still, then jump, while the view turns: the Mansion's round window, the "
                    "Nightclub's car), with pdz_pt_normal_true_z_Wed16Dec: the third part of a surface's direction is kept about 100 times more "
                    "finely (0.017 degrees a step instead of 0.46) and over its whole range, in what is left of the gloss exponent's and the flag's "
                    "channel of the directions picture under half an 8-bit step (the two channels of the direction itself are never touched), and used wherever it was kept, with no mix with the rebuilt part. The game's "
                    "own 8-bit copy is unchanged. Read at the start of the game. Off = the surface programs and the rule as before 30 Dec")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_cones_in_reflections_Wed30Dec, true, "Render",
                    "Full path tracing (Wed 30 Dec, the owner: the lamps' pools show in the Nightclub corridor's black panels, their cones do "
                    "not): Rare's light cones show in reflections. A cone's slice has two corners at the lamp's own point, which gave the "
                    "reflected ray no plane to meet, so every slice was skipped; the plane now comes from the slice's two diagonals. Rare's "
                    "own slices, texture, colour and fade; a cone is only seen, it gives no light. Sprites, smoke and the cones on the picture "
                    "itself are untouched. Every level with such lamps. Off = as before (no cones in reflections)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_fx_place_late_Fri01Jan, true, "Render",
                    "Full path tracing, speed (Fri 1 Jan): a ray that looks for Rare's beams, sparks and smoke on its way (reflections, "
                    "glass, water, the mirror view) asks a quad's texture place once it has met the quad, not before its test. The place "
                    "stands in the second half of the quad's row, the corners in the first: nearly every quad tested is not met, and cost "
                    "both halves. Less work, the same quads met, the same picture; on every card and driver. Off = asked first, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_fx_balls_together_Fri01Jan, true, "Render",
                    "Full path tracing, speed (Fri 1 Jan): a ray that looks for Rare's beams, sparks and smoke on its way passes most "
                    "groups of quads by on the group's ball alone, and read a table row of its own for each ball (up to 128 a ray). "
                    "The balls stand once more seven to a row after the effects' other rows, and the walk reads them there. The same "
                    "balls, the same test, the same order, the same picture; less work on every card and driver. Off = no such rows, "
                    "each ball from its group's own row, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_all_cones_Wed30Dec, true, "Render",
                    "Full path tracing (Wed 30 Dec, the owner: the light beams vanish from reflections at certain angles, and are still culled or "
                    "fade into the distance: turn them all on with path tracing). 1: while the main picture is path traced, Rare's light cones "
                    "keep their full size however many are in view (as pdz_far_lighting_beams_no_fade, whatever that setting says; with path "
                    "tracing off that setting alone decides). 2: a fixed lamp's cone stays in the reflections while Rare does not draw it (the "
                    "lamp is beside or behind the view): the last slices he drew for it, as long as his own light record for the lamp is still "
                    "lit and in the same place; drawn again, the fresh slices take their place. Lamps that move or turn are not kept; a cone "
                    "not yet seen since the level started is not there. Reflections only: no light, no shadow. Every level, path tracing only. "
                    "Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_normal_step_Fri04Dec, true, "Render",
                    "Full path tracing: thin lights reflect as whole lines in polished floors (the game stores a surface's "
                    "direction in coarse steps, which broke them into specks)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_shadow_piece_texels_Sat05Dec, 0, "Render",
                     "Full path tracing: a piece Rare draws into its shadow map only shadows a surface only where it lies further "
                     "from it than this many of Rare's shadow-map texels (closer, Rare's own map cannot tell them apart). 0 = "
                     "at any distance (the first build; testing: no effect found at the club). Taken when the level's pieces are gathered")
    .range(0, 8);
REXCVAR_DEFINE_BOOL(pdz_pt_full_shadow_pieces_Fri04Dec, true, "Render",
                    "Full path tracing: the parts of a level that the game draws into its shadow map only also cast the "
                    "directional light's shadows in the traced scene")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_forward_census_Thu03Dec, false, "Debug",
                    "Path tracing (testing): a census of the main scene's draws by pixel program, written to "
                    "logs/pt_forward_census_Thu03Dec.csv every 600 frames and when the switch goes off: draws, vertices, "
                    "blending, depth state, the textures bound (2 = 2D, S = stacked, 3 = volume, C = cube, M = a render "
                    "target's copy: a reflection, a refraction or the screen) and whether the draw came before or after "
                    "Rare's material pass")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// ---- (Thu 3 Dec, day) Step 1: the whole level in the traced scene
REXCVAR_DEFINE_BOOL(pdz_pt_full_static_level_Thu03Dec, true, "Render",
                    "Full path tracing: the level's fixed geometry (Rare's world parts, as its mesh drawer meets them) "
                    "is taken into the traced scene once and kept (static acceleration structures in world "
                    "space); only what moves (characters, props, doors) is gathered every frame. Light, shadows and "
                    "reflections then come from the whole level, whatever the camera sees. Off = the scene is rebuilt "
                    "every frame from the picture's rooms and the rooms round the camera (the first build's way)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_static_rooms_per_frame_Thu03Dec, 24, "Render",
                     "Full path tracing: world parts (Rare's pieces of a level) taken into the static level scene per "
                     "frame as the drawer meets them (more = sooner complete, heavier frames while it lasts)")
    .range(1, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);


  // (Wed 16 Dec, A1: pdz_pt_ready_first_Wed16Dec) true while the path tracer's programs and pipelines are still being made on
  // worker threads: until then every frame is Rare's own picture (as with the Delete key), never a black wait
  std::atomic<bool> g_full_hold{false};
  bool ReadyFirstOn() { return REXCVAR_GET(pdz_pt_ready_first_Wed16Dec); }
  bool StartBarOn() { return REXCVAR_GET(pdz_pt_start_bar_Fri18Dec); }
  void HoldFull(bool hold) { g_full_hold.store(hold, std::memory_order_release); }
  bool FullWanted() { return REXCVAR_GET(pdz_pt_full_Thu03Dec); }
  // (Fri 18 Dec night, item A: pdz_pt_switch_at_frame_Fri18Dec) the Delete key and F4 change the switch from another thread, in the
  // MIDDLE of a picture: the rest of that picture then asked for programs nobody had made (75 s at the owner's first switch-off).
  // The answer is now taken once, at each Swap on the drawing thread, and holds for the whole picture. -1: no Swap yet.
  std::atomic<int> g_full_frame{-1};
  bool FullNow() { return REXCVAR_GET(pdz_pt_full_Thu03Dec) && !g_full_hold.load(std::memory_order_acquire); }
  void LatchFrame() { g_full_frame.store(REXCVAR_GET(pdz_pt_switch_at_frame_Fri18Dec) ? (FullNow() ? 1 : 0) : -1, std::memory_order_release); }
  // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) the start's check of the switch words runs behind the loading bar, while path
  // tracing is still held off until its pipelines are made (g_full_hold): every switch would answer "off". On the checking thread
  // alone, and only while it makes the words for its check, FullOn() answers what the switch itself says
  thread_local bool t_full_as_switch = false;
  void FullAsSwitch(bool on) { t_full_as_switch = on; }
  bool FullOn()
  {
    if (t_full_as_switch)
    {
      return REXCVAR_GET(pdz_pt_full_Thu03Dec);
    }
    const int v = g_full_frame.load(std::memory_order_acquire);
    return v < 0 ? FullNow() : v == 1;
  }
  bool On()
  {
    return REXCVAR_GET(pdz_pt_debug_Wed02Dec) != 0 || REXCVAR_GET(pdz_pt_bounce_Wed02Dec) || REXCVAR_GET(pdz_pt_photo_Wed02Dec) > 0 ||
           REXCVAR_GET(pdz_pt_realtime_Wed02Dec) || FullOn();
  }
  bool GlassSlotsOn() { return FullOn() && REXCVAR_GET(pdz_pt_glass_slots_Mon07Dec) && !GlassRareOn(); } // (Mon 7 Dec, track A chunk 3; off with Rare's own glass)
  bool GlassRareOn() { return FullOn() && REXCVAR_GET(pdz_pt_glass_rare_Mon14Dec); } // (Mon 14 Dec; night: ABANDONED, out of the preset: on only when set)
  // (Mon 14 Dec, pdz_pt_glass_rare_Mon14Dec) the material programs whose pieces Rare's data calls glass: their painted picture stays bound
  std::mutex g_rare_glass_m;
  std::unordered_set<uint64_t> g_rare_glass_ps;
  bool RareGlassProgram(uint64_t ps)
  {
    std::lock_guard<std::mutex> lk(g_rare_glass_m);
    return g_rare_glass_ps.count(ps) != 0;
  }
  bool RareHighlightOn() { return FullOn() && REXCVAR_GET(pdz_pt_rare_highlight_Mon07Dec); } // (Mon 7 Dec, track A chunk 4)
  // (Sat 5 Dec) the test key: full path tracing off and on again at once. Only when it was on at the start (what it
  // needs at the start is there then); the same switch the settings use, safe at any time.
  namespace
  {
    bool g_full_at_start = false;
  }
  void NoteFullAtStart()
  {
    g_full_at_start = REXCVAR_GET(pdz_pt_full_Thu03Dec);
    if (g_full_at_start)
    {
      REXLOG_INFO("pdz_pt_full: the test key (Delete by default, bind_pt_full_toggle_Sat05Dec) switches path tracing off and on");
    }
  }
  bool FullAtStart() { return g_full_at_start; }
  void ToggleFullKey()
  {
    if (!g_full_at_start)
    {
      // (Tue 22 Dec) said once: the key does nothing in a session that started without path tracing
      static std::atomic<bool> said{false};
      if (!said.exchange(true))
      {
        REXLOG_INFO("pdz_pt_full: the Delete key changes nothing in this session: path tracing was off when the game started (what it "
                    "needs is prepared at the start). It is turned on in the settings window, Graphics tab");
      }
      return;
    }
    // a held key repeats: one switch per press (as the other test keys)
    static std::chrono::steady_clock::time_point last_event{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last_event < std::chrono::milliseconds(300))
    {
      return;
    }
    last_event = now;
    const bool on = !REXCVAR_GET(pdz_pt_full_Thu03Dec);
    REXCVAR_SET(pdz_pt_full_Thu03Dec, on);
    REXLOG_INFO("pdz_pt_full: the test key: path tracing {}", on ? "ON" : "OFF");
  }
  bool NearTraceOn() { return REXCVAR_GET(pdz_pt_full_near_Fri04Dec); }
  bool SkyProbeOn() { return REXCVAR_GET(pdz_pt_full_sky_probe_Fri04Dec); }
  bool WholeLevelOn() { return FullOn() && REXCVAR_GET(pdz_pt_full_whole_level_Thu03Dec); }
  FullSettings Full()
  {
    FullSettings s;
    s.view = REXCVAR_GET(pdz_pt_full_view_Thu03Dec);
    s.refl_kind = s.view == 15; // (testing) the reflectance's place shows what the reflection comes from
    s.refl_bumps = s.view == 16;
    s.refl_test = s.view == 18 || s.view == 19 || s.view == 22 || s.view == 23 || s.view == 24 || s.view == 27 || s.view == 29 || s.view == 33 || s.view == 34 || s.view == 35 || s.view == 36 || s.view == 37 ? s.view : 0; // (testing, part 6) 18 what a reflected ray met, 19 the vault panels' material
    s.view = s.refl_kind || s.refl_bumps || s.view == 19 || s.view == 22 || s.view == 23 || s.view == 24 || s.view == 27 || s.view == 29 || s.view == 33 || s.view == 34 || s.view == 35 || s.view == 36 ? 7 : s.view == 18 || s.view == 37 ? 0 : s.view;
    s.bounces = std::clamp<int32_t>(REXCVAR_GET(pdz_pt_full_bounces_Thu03Dec), 1, 4);
    s.light_samples = std::clamp<int32_t>(REXCVAR_GET(pdz_pt_full_light_samples_Thu03Dec), 1, 2);
    s.history = std::clamp<int32_t>(REXCVAR_GET(pdz_pt_full_history_Thu03Dec), 1, 256);
    s.atrous = std::clamp<int32_t>(REXCVAR_GET(pdz_pt_full_filter_steps_Thu03Dec), 0, 5);
    s.lamp_radius = float(REXCVAR_GET(pdz_pt_full_lamp_radius_cm_Thu03Dec));
    s.fixture = float(REXCVAR_GET(pdz_pt_full_fixture_cm_Thu03Dec));
    s.sun_size = float(REXCVAR_GET(pdz_pt_full_sun_size_Thu03Dec));


    s.sky = float(REXCVAR_GET(pdz_pt_full_sky_Thu03Dec));
    if (REXCVAR_GET(pdz_pt_level_sky_Mon07Dec) && data::LevelSky() >= 0.0f) // (LevelSky: -1 unless the tables switch is on and apply)
    {
      s.sky = data::LevelSky(); // (chunk 4) the level's chosen sky strength
    }
    s.indirect = float(REXCVAR_GET(pdz_pt_full_indirect_Thu03Dec));
    s.emissive = float(REXCVAR_GET(pdz_pt_full_emissive_Thu03Dec));
    // (Mon 7 Dec, TRACK B, testing) the firefly limit as a value (8 = as always; 0 = none)
    s.firefly = float(REXCVAR_GET(pdz_pt_firefly_limit_Mon07Dec));
    s.firefly = s.firefly > 0.0f ? s.firefly : 1e9f;
    s.sigma = float(REXCVAR_GET(pdz_pt_full_filter_sigma_Thu03Dec));
    s.denoise = REXCVAR_GET(pdz_pt_full_denoise_Thu03Dec) && s.view != 5;
    s.reflections = REXCVAR_GET(pdz_pt_full_reflections_Thu03Dec) && s.view != 4 && s.view != 1 && s.view != 2 && s.view != 6;
    s.refl_strength = float(REXCVAR_GET(pdz_pt_full_reflection_strength_Thu03Dec) * REXCVAR_GET(pdz_pt_full_reflect_strength_Thu03Dec));
    s.refl_part = REXCVAR_GET(pdz_pt_full_reflect_part_Thu03Dec);
    s.refl_bounces = REXCVAR_GET(pdz_pt_full_reflect_bounces_Thu03Dec);
    s.refl_depth = std::clamp<int32_t>(REXCVAR_GET(pdz_pt_refl_depth_Sat05Dec), 0, 6);
    s.refl_bold = REXCVAR_GET(pdz_pt_full_reflect_mode_Thu03Dec) == "bold";


    s.refl_shiny = float(REXCVAR_GET(pdz_pt_full_shiny_from_Fri04Dec));
    s.exposure = REXCVAR_GET(pdz_pt_full_exposure_Fri04Dec);
    s.sky_mask = REXCVAR_GET(pdz_pt_full_sky_mask_Fri04Dec);
    s.exposure_seen = REXCVAR_GET(pdz_pt_full_exposure_seen_Fri04Dec);
    s.exposure_rate = float(REXCVAR_GET(pdz_pt_full_exposure_rate_Fri04Dec));
    s.refl_denoise = REXCVAR_GET(pdz_pt_full_reflection_denoiser_Thu03Dec);
    s.fixture_shadows = REXCVAR_GET(pdz_pt_full_fixture_shadows_Thu03Dec);
    s.refl_from = float(REXCVAR_GET(pdz_pt_full_reflection_gloss_from_Thu03Dec));
    s.refl_mirror = std::max(float(REXCVAR_GET(pdz_pt_full_reflection_mirror_Thu03Dec)), s.refl_from + 1.0f);
    s.normal_fix = REXCVAR_GET(pdz_pt_full_normal_fix_Thu03Dec);
    s.normal_step = REXCVAR_GET(pdz_pt_full_normal_step_Fri04Dec);
    s.proof = REXCVAR_GET(pdz_pt_full_proof_Thu03Dec);
    return s;
  }
  namespace
  {
    std::atomic<uint32_t> g_static_gen{0}, g_static_done_frame{0};
    std::atomic<bool> g_static_done{false}, g_static_active{false};
    std::atomic<uint32_t> g_static_taken{0};
    std::atomic<bool> g_static_full{false};
  } // namespace
  namespace
  {
    std::atomic<uint8_t> g_obj_epoch[kObjectSlots], g_obj_in[kObjectSlots];
  } // namespace
  void ObjectChanged(uint32_t index)
  {
    if (index < kObjectSlots)
    {
      g_obj_epoch[index].fetch_add(1, std::memory_order_relaxed);
    }
  }
  uint32_t ObjectEpoch(uint32_t index) { return index < kObjectSlots ? g_obj_epoch[index].load(std::memory_order_relaxed) : 0u; }
  void SetObjectInScene(uint32_t index, bool in)
  {
    if (index < kObjectSlots)
    {
      g_obj_in[index].store(in ? 1 : 0, std::memory_order_relaxed);
    }
  }
  bool ObjectInScene(uint32_t index) { return index < kObjectSlots && g_obj_in[index].load(std::memory_order_relaxed) != 0; }
  static std::atomic<uint8_t> g_named_off[4096] = {};
  void SetNamedPartShown(uint32_t bit, bool shown) { if (bit < 4096u) g_named_off[bit].store(shown ? 0 : 1, std::memory_order_relaxed); }
  bool NamedPartShown(uint32_t bit) { return bit >= 4096u || g_named_off[bit].load(std::memory_order_relaxed) == 0; }
  void SetStaticFull() { g_static_full.store(true, std::memory_order_relaxed); }
  bool StaticFull() { return g_static_full.load(std::memory_order_relaxed); }
  void StaticBatchTaken() { g_static_taken.fetch_add(1, std::memory_order_relaxed); }
  uint32_t StaticBatchesTaken() { return g_static_taken.load(std::memory_order_relaxed); }
  bool StaticLevelOn() { return FullOn() && REXCVAR_GET(pdz_pt_full_static_level_Thu03Dec); }
  uint32_t StaticRoomsPerFrame() { return uint32_t(std::clamp<int32_t>(REXCVAR_GET(pdz_pt_full_static_rooms_per_frame_Thu03Dec), 1, 64)); }
  void StaticLevelReset()
  {
    g_static_done.store(false, std::memory_order_relaxed);
    g_static_active.store(false, std::memory_order_relaxed);
    g_static_taken.store(0, std::memory_order_relaxed);
    g_static_full.store(false, std::memory_order_relaxed);
    g_static_gen.fetch_add(1, std::memory_order_relaxed);
  }
  uint32_t StaticGeneration() { return g_static_gen.load(std::memory_order_relaxed); }
  void StaticScanDone(uint32_t swap_frame)
  {
    g_static_done_frame.store(swap_frame, std::memory_order_relaxed);
    g_static_done.store(true, std::memory_order_relaxed);
  }
  bool StaticScanIsDone() { return g_static_done.load(std::memory_order_relaxed); }
  void SetStaticActive(bool on) { g_static_active.store(on, std::memory_order_relaxed); }
  bool StaticActive() { return g_static_active.load(std::memory_order_relaxed); }
  namespace
  {
    struct CensusRow
    {
      uint64_t vs = 0, draws = 0, vertices = 0, after = 0;
      uint32_t blend = 0, depth = 0, rt_count = 0, callers[4] = {};
      uint32_t shape = 0, max_count = 0; // the primitive type (<< 8) and expanded (1) / rectangle list (2) / points (4)
      bool alpha_test = false;
      std::string textures;
    };
    std::unordered_map<uint64_t, CensusRow> g_census;
    uint64_t g_census_frame = ~0ull, g_census_mat_frame = ~0ull, g_census_frames = 0;
    bool g_census_was = false;
    void CensusWrite()
    {
      FILE *f = std::fopen("logs/pt_forward_census_Thu03Dec.csv", "w");
      if (!f)
      {
        return;
      }
      std::fputs("ps,vs,material_program,draws,draws_after_material_pass,vertices,blendcontrol,depthcontrol,alpha_test,targets,primitive,expanded_rects_points,most_vertices_a_draw,callers,textures\n", f);
      for (const auto &[h, c] : g_census)
      {
        std::fprintf(f, "%016llx,%016llx,%d,%llu,%llu,%llu,%08X,%08X,%d,%u,%u,%u,%u,%08X %08X %08X %08X,%s\n", static_cast<unsigned long long>(h),
                     static_cast<unsigned long long>(c.vs), IsMaterialProgram(h) ? 1 : 0, static_cast<unsigned long long>(c.draws),
                     static_cast<unsigned long long>(c.after), static_cast<unsigned long long>(c.vertices), c.blend, c.depth,
                     c.alpha_test ? 1 : 0, c.rt_count, c.shape >> 8, c.shape & 0xFFu, c.max_count, c.callers[0], c.callers[1], c.callers[2], c.callers[3], c.textures.c_str());
      }
      std::fclose(f);
    }
  } // namespace
  bool CensusOn()
  {
    const bool on = REXCVAR_GET(pdz_pt_forward_census_Thu03Dec);
    if (!on && g_census_was)
    {
      CensusWrite();
      g_census.clear();
    }
    g_census_was = on;
    return on;
  }
  namespace
  {
    // (Thu 17 Dec, speed) these two are taken for every draw and every geometry of the traced scene, nearly always free: a plain
    // flag (a few ns) in place of the C++ library's mutex (about 40 ns; 0.5 ms a frame on the biggest multiplayer map)
    struct QuickMutex
    {
      std::atomic<bool> held{false};
      void lock()
      {
        for (uint32_t spin = 0; held.exchange(true, std::memory_order_acquire); ++spin)
        {
          while (held.load(std::memory_order_relaxed))
          {
            if (++spin < 256)
            {
              _mm_pause();
            }
            else
            {
              SwitchToThread();
            }
          }
        }
      }
      void unlock() { held.store(false, std::memory_order_release); }
    };
    QuickMutex g_cutout_mutex;
    // (part 5) with the texture that cuts it out: a piece whose material has not been drawn in view yet was a solid card
    struct Cutout
    {
      bool have = false;
      bool player = false; // (Sat 5 Dec) a blended piece of the player's hidden body
      bool single = false; // (Sat 5 Dec, evening) cut out by a single-pass program (pdz_pt_single_pass_cut_Sat05Dec)
      bool blended = false; // (Sun 6 Dec) a blended piece (Rare blends it by its alpha)
      uint8_t fetch[shadow::dev::kFetchConstantBytes];
    };
    KeyMap<Cutout> g_cutouts;
    // (Sat 5 Dec, evening) three programs Rare draws pieces with in ONE pass (colour and depth together, no surface pass)
    // kill their pixels by a texture's alpha with the very test of the surface programs above (-c[31].w > alpha): the
    // texture's slot and its coordinate's interpolator. For the rays these pieces were solid.
    constexpr CutoutProgram kPtCutoutSinglePass[] = {
        {0x063ac96faa33e56eull, 0, 0},
        {0x629fea28b6644f5eull, 0, 0},
        {0x6527d42126e7940aull, 1, 0},
    };
    // (Sun 6 Dec) a sorted table's row for a program, else the census table's when pdz_pt_census_rows_Sun06Dec is on
    template <class T, size_t N, size_t M>
    const T *FindRow(const T (&main)[N], const T (&more)[M], uint64_t ps_hash)
    {
      static const bool census = REXCVAR_GET(pdz_pt_census_rows_Sun06Dec);
      const auto *it = std::lower_bound(std::begin(main), std::end(main), ps_hash, [](const T &p, uint64_t v) { return p.hash < v; });
      if (it != std::end(main) && it->hash == ps_hash)
      {
        return it;
      }
      if (census && ps_hash != 0)
      {
        it = std::lower_bound(std::begin(more), std::end(more), ps_hash, [](const T &p, uint64_t v) { return p.hash < v; });
        if (it != std::end(more) && it->hash == ps_hash)
        {
          return it;
        }
      }
      return nullptr;
    }
    const CutoutProgram *FindCutout(uint64_t ps_hash)
    {
      if (const CutoutProgram *c = FindRow(kPtCutout, kPtCutoutMore, ps_hash))
      {
        return c;
      }
      if (REXCVAR_GET(pdz_pt_single_pass_cut_Sat05Dec))
      {
        for (const CutoutProgram &p : kPtCutoutSinglePass)
        {
          if (p.hash == ps_hash)
          {
            return &p;
          }
        }
      }
      return nullptr;
    }
  } // namespace
  bool CutoutsOn()
  {
    static const bool on = REXCVAR_GET(pdz_pt_full_cutouts_Thu03Dec);
    return on && FullOn();
  }
  bool BlendedPiecesOn()
  {
    static const bool on = REXCVAR_GET(pdz_pt_blended_pieces_Sat05Dec);
    return on && FullOn();
  }
  namespace
  {
    KeyMap<uint64_t> g_blended; // (the renderer's thread) raw key -> the frame its blended draw was last taken
    KeyMap<uint64_t> g_depth_only; // (the renderer's thread) raw key -> the frame of its last depth-only draw
    uint32_t g_blended_others = 0; // pieces taken that are not the player's
  } // namespace
  bool BlendedAllOn() { return FullOn() && REXCVAR_GET(pdz_pt_blended_all_Sat05Dec); }
  bool SecondSlotOn() { return FullOn() && REXCVAR_GET(pdz_pt_second_slot_Sat05Dec); }
  bool ColourCoordOn() { return SecondSlotOn() && REXCVAR_GET(pdz_pt_colour_coord_Sat05Dec); }
  namespace
  {
    // (Sat 5 Dec, evening) pieces whose surface (or depth-only) draw gave the traced scene NO texture coordinate: its
    // program reads no texture, so no interpolator of it is known to be the mesh's (the renderer's thread)
    KeySet g_no_coord;
    // what a material-pass draw of this program and piece puts into the second slot: the interpolator (-1: nothing) and
    // which maps read it (1 gloss, 2 reflection mask, 4 glow, 8 the colour texture itself)
    int32_t SecondChoice(uint64_t ps_hash, uint64_t geometry_key, uint32_t *maps)
    {
      *maps = 0;
      const SecondCoord *sc = FindSecond(ps_hash);
      // (a program whose GLOW map needs the one slot keeps it: the glow would be lost otherwise; its colour stays as before)
      if (!(sc && (sc->maps & 4u)) && ColourCoordOn() && !g_no_coord.empty() && g_no_coord.count(geometry_key) != 0)
      {
        const auto *b = std::begin(kPtColourInterp), *e = std::end(kPtColourInterp);
        const auto *it = std::lower_bound(b, e, ps_hash, [](const ColourInterp &p, uint64_t v) { return p.hash < v; });
        if (it != e && it->hash == ps_hash)
        {
          // (one slot: the colour comes before a gloss map or a mask with yet another coordinate, which are then read with
          // the colour's, as they were without the second slot)
          *maps = 8u;
          return int32_t(it->interp);
        }
      }
      if (sc)
      {
        *maps = sc->maps;
        return int32_t(sc->interp);
      }
      return -1;
    }
  } // namespace
  // the surface draw of a piece, as the traced scene takes it: did its program give a texture coordinate?
  void NoteSurfaceCoord(uint64_t geometry_key, uint64_t ps_hash)
  {
    if (!ColourCoordOn())
    {
      return;
    }
    static uint32_t s_gen = 0xFFFFFFFCu;
    if (const uint32_t gen = StaticGeneration(); gen != s_gen)
    {
      s_gen = gen;
      g_no_coord.clear(); // another level
    }
    if (FindRow(kPtGbufferUv, kPtGbufferUvMore, ps_hash) || FindCutout(ps_hash))
    {
      g_no_coord.erase(geometry_key);
      return;
    }
    if (g_no_coord.size() < 400000) // (never emptied in the middle of a level: pieces noted earlier would lose their coordinate)
    {
      g_no_coord.insert(geometry_key);
    }
  }
  // the interpolator of the coordinate a material-pass draw gives the second slot (-1: none); every_frame: a glow map's,
  // which may slide
  int32_t SecondInterp(uint64_t ps_hash, uint64_t geometry_key, bool *every_frame)
  {
    uint32_t maps = 0;
    const int32_t interp = SecondChoice(ps_hash, geometry_key, &maps);
    *every_frame = (maps & 4u) != 0;
    return interp;
  }
  void NoteDepthOnly(uint64_t raw, uint64_t frame)
  {
    if (g_depth_only.size() > 20000)
    {
      // (old pieces go; this frame's and the last frame's stay, so no piece drops out for a frame)
      std::erase_if(g_depth_only, [&](const auto &kv) { return frame - kv.second > 1; });
    }
    g_depth_only[raw] = frame;
  }
  bool DepthOnlySeen(uint64_t raw, uint64_t frame)
  {
    const auto it = g_depth_only.find(raw);
    return it != g_depth_only.end() && frame - it->second <= 1;
  }
  void NoteBlendedPiece(uint64_t raw, uint64_t key, const uint8_t *fetch_be, uint64_t frame, bool taken, bool player)
  {
    static uint32_t yes = 0, no = 0, said = 0;
    ++(taken ? yes : no);
    if (said < 6 && (yes + no) % 3000 == 1)
    {
      ++said;
      REXLOG_INFO("pdz_pt_full: blended pieces (depth laid down, then drawn by their texture's alpha): {} known; the traced scene took {} of their draws, not {} "
                  "(a second draw in a frame, or no room); {} of the draws taken were not the player's own (other characters: {})", g_blended.size(), yes, no,
                  g_blended_others, REXCVAR_GET(pdz_pt_blended_all_Sat05Dec) ? "on" : "off");
    }
    if (!taken || !fetch_be)
    {
      return;
    }
    g_blended_others += player ? 0u : 1u;
    g_blended[raw] = frame;
    std::lock_guard<QuickMutex> lock(g_cutout_mutex);
    Cutout &c = g_cutouts[key];
    c.have = true;
    c.player = player;
    c.blended = true;
    std::memcpy(c.fetch, fetch_be, sizeof(c.fetch)); // (slot 0: the program's own texture)
  }
  bool IsBlendedFamily(uint64_t ps_hash) { return std::binary_search(std::begin(kPtBlendedFamily), std::end(kPtBlendedFamily), ps_hash); }
  bool AnyBlendedPieces() { return !g_blended.empty(); }
  bool IsBlendedPiece(uint64_t raw, uint64_t frame)
  {
    const auto it = g_blended.find(raw);
    return it != g_blended.end() && frame - it->second <= 2; // (frame >= it->second)
  }
  bool VaultMirrorOn() { return REXCVAR_GET(pdz_pt_vault_mirror_Sat05Dec); }
  bool GunMirrorMotionOn() { return REXCVAR_GET(pdz_pt_gun_mirror_motion_Sat05Dec); }
  bool GlowScaledOn() { return FullOn() && REXCVAR_GET(pdz_pt_glow_scaled_Sat05Dec); }
  const GlowScaledVs *FindGlowScaledVs(uint64_t vs_hash)
  {
    const auto *e = std::end(kPtGlowScaledVs);
    const auto *it = std::lower_bound(std::begin(kPtGlowScaledVs), e, vs_hash, [](const GlowScaledVs &p, uint64_t v) { return p.hash < v; });
    return it != e && it->hash == vs_hash ? it : nullptr;
  }
  int GlowScaledProgramValue(uint64_t ps_hash)
  {
    for (const GlowScaled &gs : kPtGlowScaled)
    {
      if (gs.hash == ps_hash)
      {
        return gs.hash == 0x2eb6ce7cd3817e23ull ? -1 : int(gs.value); // (that one: no albedo texture to check its coordinate against)
      }
    }
    return -1;
  }
  namespace
  {
    struct ScaledPiece
    {
      // (Rare keeps the table in two places by turns: one reading per place)
      uint32_t table[2] = {};
      int state[2] = {-1, -1};
      float value[2] = {};
      uint64_t frame[2] = {};
      // (Fri 18 Dec night, pdz_pt_glow_scaled_live_Fri18Dec) the table entries its vertices use: byte offset, vertices
      std::vector<std::pair<uint32_t, uint32_t>> uses;
      uint32_t uses_all = 0;
    };
    KeyMap<ScaledPiece> g_scaled; // (the renderer's thread)
    uint32_t g_scaled_count[4] = {};
  } // namespace
  int GlowScaledState(uint64_t geometry_key, uint32_t table_base, uint64_t frame, float *value)
  {
    const auto it = g_scaled.find(geometry_key);
    if (it == g_scaled.end())
    {
      return -1;
    }
    for (int i = 0; i < 2; ++i)
    {
      // (read again every 120 frames, not all pieces in the same frame: the table's values can change)
      if (it->second.table[i] == table_base && it->second.state[i] >= 0 && frame - it->second.frame[i] < 120u + (geometry_key & 31u))
      {
        *value = it->second.value[i];
        return it->second.state[i];
      }
    }
    return -1;
  }
  bool GlowScaledLiveOn() { return REXCVAR_GET(pdz_pt_glow_scaled_live_Fri18Dec); }
  void SetGlowScaledUses(uint64_t geometry_key, std::vector<std::pair<uint32_t, uint32_t>> &&uses)
  {
    ScaledPiece &p = g_scaled[geometry_key];
    p.uses_all = 0;
    for (const auto &[at, n] : uses)
    {
      p.uses_all += n;
    }
    p.uses = std::move(uses);
  }
  // this frame's value of a known piece, from the table as it is now (a handful of bytes): state as GlowScaledState, -1 not known
  int GlowScaledLive(uint64_t geometry_key, const uint8_t *table, float *value)
  {
    const auto it = g_scaled.find(geometry_key);
    if (it == g_scaled.end() || it->second.uses.empty() || !table)
    {
      return -1;
    }
    uint32_t lo = 255, hi = 0;
    uint64_t sum = 0;
    for (const auto &[at, n] : it->second.uses)
    {
      const uint32_t w = table[at];
      lo = std::min(lo, w);
      hi = std::max(hi, w);
      sum += uint64_t(w) * n;
    }
    *value = lo != hi ? float(double(sum) / double(std::max(it->second.uses_all, 1u))) / 255.0f : float(hi) / 255.0f;
    return lo != hi ? 2 : hi == 0 ? 0 : 1;
  }
  void SetGlowScaledState(uint64_t geometry_key, uint32_t table_base, uint64_t frame, int state, float value, uint64_t ps_hash, uint64_t vs_hash, uint32_t vertices)
  {
    if (g_scaled.size() > 20000)
    {
      g_scaled.clear(); // (other levels' pieces)
      std::memset(g_scaled_count, 0, sizeof(g_scaled_count));
    }
    const bool fresh = g_scaled.find(geometry_key) == g_scaled.end();
    ScaledPiece &p = g_scaled[geometry_key];
    const int i = p.table[0] == table_base || p.state[0] < 0 ? 0 : p.table[1] == table_base || p.state[1] < 0 ? 1 : p.frame[0] <= p.frame[1] ? 0 : 1;
    const bool changed = !fresh && p.table[i] == table_base && p.state[i] >= 0 && (p.state[i] != state || p.value[i] != value);
    p.table[i] = table_base;
    p.state[i] = state;
    p.value[i] = value;
    p.frame[i] = frame;
    if (!fresh && !changed)
    {
      return;
    }
    static uint32_t said_changed = 0;
    if (fresh)
    {
      ++g_scaled_count[std::clamp(state, 0, 3)];
    }
    const uint32_t all = g_scaled_count[0] + g_scaled_count[1] + g_scaled_count[2] + g_scaled_count[3];
    if ((fresh && ((state >= 2 && g_scaled_count[state] <= 3) || all % 100 == 1)) || (changed && said_changed++ < 6))
    {
      REXLOG_INFO("pdz_pt_full: lamps with a glow scaled per vertex: {} pieces: {} glow (one value), {} no glow at all, {} MIXED values (left without glow), {} not "
                  "readable; this one{}: {} ({} vertices, value {:.3f}, PS {:016X} VS {:016X})", all, g_scaled_count[1], g_scaled_count[0], g_scaled_count[2], g_scaled_count[3],
                  changed ? " CHANGED" : "", state == 1 ? "glow" : state == 0 ? "none" : state == 2 ? "mixed" : "not readable", vertices, value, ps_hash, vs_hash);
    }
  }
  void ApplyGlowScaled(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be, const uint8_t *ps_constants_be, float scale)
  {
    const auto it = g.mats.find(geometry_key);
    if (it == g.mats.end() || !fetch_be || !ps_constants_be || !(scale > 0.0f))
    {
      return;
    }
    for (const GlowScaled &gs : kPtGlowScaled)
    {
      if (gs.hash == ps_hash)
      {
        Material &m = it->second;
        m.glow = true;
        std::memcpy(m.glow_fetch, fetch_be + uint32_t(gs.slot) * shadow::dev::kFetchConstantBytes, sizeof(m.glow_fetch));
        for (int i = 0; i < 3; ++i)
        {
          m.glow_col[i] = LoadBeF(ps_constants_be + 16u * gs.reg + 4u * i) * scale;
        }
        return;
      }
    }
  }
  bool GlowScaledLogOn() { return REXCVAR_GET(pdz_pt_glow_scaled_log_Sat05Dec); }
  bool IsGlowScaled(uint64_t ps_hash)
  {
    for (const GlowScaled &gs : kPtGlowScaled)
    {
      if (gs.hash == ps_hash)
      {
        return true;
      }
    }
    return false;
  }
  bool GlowScaledNew(uint64_t geometry_key)
  {
    static std::unordered_set<uint64_t> said;
    return said.size() < 400 && said.insert(geometry_key).second;
  }
  bool BodyLogOn() { return REXCVAR_GET(pdz_pt_full_body_log_Sat05Dec); }
  void NoteBodyDraw(uint64_t ps_hash, uint64_t vs_hash, uint64_t geometry_key, uint32_t blend, uint32_t depthcontrol, uint32_t colorcontrol, uint32_t mode,
                    uint32_t alpha_func, float alpha_ref, bool alpha_to_mask, uint32_t rt_count, uint32_t count, uint32_t caller)
  {
    static std::vector<uint64_t> said; // (the renderer's thread)
    const uint64_t id = ps_hash ^ (geometry_key * 0x9E3779B97F4A7C15ull) ^ blend ^ (uint64_t(depthcontrol) << 32) ^ (uint64_t(alpha_func) << 60) ^ rt_count;
    if (said.size() >= 300 || std::find(said.begin(), said.end(), id) != said.end())
    {
      return;
    }
    said.push_back(id);
    REXLOG_INFO("pdz_pt_full: the player's body: piece {:016X} PS {:016X} VS {:016X} material program {} glow {} cut-out program {}; {} vertices, {} targets, blend {:08X}, "
                "depthcontrol {:08X}, colorcontrol {:08X}, alpha test {} ref {:.3f} to-mask {}, sides {:08X}, caller {:08X}",
                geometry_key, ps_hash, vs_hash, IsMaterialProgram(ps_hash), FindGlow(ps_hash) != nullptr, FindCutout(ps_hash) != nullptr, count, rt_count, blend,
                depthcontrol, colorcontrol, alpha_func, alpha_ref, alpha_to_mask, mode, caller);
  }
  void NoteCutout(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be)
  {
    const CutoutProgram *p = FindCutout(ps_hash);
    std::lock_guard<QuickMutex> lock(g_cutout_mutex);
    Cutout &c = g_cutouts[geometry_key];
    c.single = p && p >= std::begin(kPtCutoutSinglePass) && p < std::end(kPtCutoutSinglePass);
    if (p && fetch_be)
    {
      c.have = true;
      std::memcpy(c.fetch, fetch_be + p->slot * shadow::dev::kFetchConstantBytes, sizeof(c.fetch));
    }
  }
  // (Wed 16 Dec, B5) a depth-writing draw of one of Rare's breakable panes (record census bits 1 and 8): the traced scene's clear part
  // of it is glass (record flag 0x02000000, read only on a cut-out piece without a glow)
  namespace
  {
    KeySet g_pane_cuts; // (under g_cutout_mutex)
  }
  void NotePaneSolid(uint64_t geometry_key, uint64_t ps_hash, bool cutout)
  {
    std::lock_guard<QuickMutex> lock(g_cutout_mutex);
    const bool fresh = cutout && g_pane_cuts.size() < 65536 && g_pane_cuts.insert(geometry_key).second;
    if (LogOn())
    {
      static std::unordered_map<uint64_t, uint32_t> s_said;
      const uint64_t id = ps_hash ^ (cutout ? 1ull : 0ull);
      if (s_said.size() < 64 && s_said[id]++ == 0)
      {
        REXLOG_INFO("pdz_pt_glass_breakable: one of Rare's breakable panes is drawn SOLID by program {:016X}, cut out by alpha: {} (first piece {:016X}, new {})",
                    ps_hash, cutout, geometry_key, fresh);
      }
    }
  }
  float BumpSign()
  {
    return !FullOn() ? 0.0f : REXCVAR_GET(pdz_pt_full_view_Thu03Dec) == 16 ? 1.0f : float(REXCVAR_GET(pdz_pt_full_refl_bumps_Sat05Dec));
  }
  namespace
  {
    struct Bump
    {
      uint8_t fetch[shadow::dev::kFetchConstantBytes];
      // (Sun 6 Dec, B group 4) Rare's detail normal map (kPtDetail): its fetch, coordinate (swapped, x scale) and weight
      bool detail = false;
      uint8_t swap = 0;
      float scale = 1.0f, weight = 0.0f;
      uint8_t dfetch[shadow::dev::kFetchConstantBytes];
      // (second reader, Sun 6 Dec) where the main normal map came from: none yet (a detail map noted first), the bump table,
      // or Rare's parallax (used only while pdz_pt_hit_parallax_Sun06Dec is on: switching it off undoes it)
      bool has_main = false, from_parallax = false;
    };
    KeyMap<Bump> g_bumps; // (the renderer's thread)
  } // namespace
  // (Sun 6 Dec, B group 2) Rare's gloss of each piece, from its surface draw (kPtGloss): kind 1 a value, 2 a map
  bool HitGlossOn()
  {
    return FullOn() && REXCVAR_GET(pdz_pt_hit_gloss_Sun06Dec);
  }
  namespace
  {
    struct Gloss
    {
      uint8_t kind = 0, expo = 0, chan = 0;
      uint8_t fetch[shadow::dev::kFetchConstantBytes];
    };
    KeyMap<Gloss> g_gloss; // (the renderer's thread)
  } // namespace
  void NoteGloss(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be, const uint8_t *ps_constants_be)
  {
    const auto *e = std::end(kPtGloss);
    const auto *it = std::lower_bound(std::begin(kPtGloss), e, ps_hash, [](const GlossProgram &p, uint64_t v) { return p.hash < v; });
    if (it == e || it->hash != ps_hash)
    {
      return;
    }
    if (it->kind == 1 && ps_constants_be)
    {
      // Rare's light programs read the exponent as the G-buffer's 8-bit value x 255
      Gloss &g = g_gloss[geometry_key];
      g.kind = 1;
      g.expo = uint8_t(std::lround(std::clamp(LoadBeF(ps_constants_be + 16u * it->a + 4u * it->b), 0.0f, 1.0f) * 255.0f));
    }
    else if (it->kind == 3)
    {
      Gloss &g = g_gloss[geometry_key];
      g.kind = 1;
      g.expo = uint8_t(std::lround(std::clamp(it->v, 0.0f, 1.0f) * 255.0f));
    }
    else if (it->kind == 2 && fetch_be)
    {
      Gloss &g = g_gloss[geometry_key];
      g.kind = 2;
      g.chan = it->b;
      std::memcpy(g.fetch, fetch_be + it->a * shadow::dev::kFetchConstantBytes, sizeof(g.fetch));
    }
  }
  // (Sun 6 Dec, B group 3) Rare's parallax in surface programs: the height map, and the normal / gloss maps read at the moved place
  int32_t ParallaxSign()
  {
    return FullOn() ? REXCVAR_GET(pdz_pt_hit_parallax_Sun06Dec) : 0;
  }
  namespace
  {
    struct ParallaxPiece
    {
      uint8_t ch = 0;
      uint32_t maps = 0; // 2 the normal map, 4 the gloss map (the record's bits 16.. >> 16)
      float scale = 0.0f, bias = 0.0f;
      uint8_t fetch[shadow::dev::kFetchConstantBytes];
    };
    KeyMap<ParallaxPiece> g_parallax; // (the renderer's thread)
  } // namespace
  void NoteParallax(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be)
  {
    const ParallaxProgram *pp = fetch_be ? FindParallax(ps_hash) : nullptr;
    if (!pp)
    {
      return;
    }
    ParallaxPiece &q = g_parallax[geometry_key];
    q.ch = pp->ch;
    q.scale = pp->scale;
    q.bias = pp->bias;
    std::memcpy(q.fetch, fetch_be + uint32_t(pp->slot) * shadow::dev::kFetchConstantBytes, sizeof(q.fetch));
    q.maps = 0;
    if (pp->normal != 255 && BumpSign() != 0.0f)
    {
      // (the normal map read at the moved place: Rare's own, which the bump table leaves out for want of a plain coordinate)
      Bump &b = g_bumps[geometry_key];
      std::memcpy(b.fetch, fetch_be + uint32_t(pp->normal) * shadow::dev::kFetchConstantBytes, shadow::dev::kFetchConstantBytes);
      b.has_main = true;
      b.from_parallax = true;
      q.maps |= 2u;
    }
    const auto *ge = std::end(kPtGloss);
    const auto *gl = std::lower_bound(std::begin(kPtGloss), ge, ps_hash, [](const GlossProgram &p, uint64_t v) { return p.hash < v; });
    if (gl != ge && gl->hash == ps_hash && gl->kind == 2 && gl->a < 16 && ((pp->moved >> gl->a) & 1u) != 0)
    {
      q.maps |= 4u;
    }
  }
  // (Sun 6 Dec, B group 4) the detail normal map of a surface program (pdz_pt_hit_detail_normals_Sun06Dec)
  void NoteDetail(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be)
  {
    if (!fetch_be || !REXCVAR_GET(pdz_pt_hit_detail_normals_Sun06Dec))
    {
      return;
    }
    const auto *e = std::end(kPtDetail);
    const auto *it = std::lower_bound(std::begin(kPtDetail), e, ps_hash, [](const DetailProgram &p, uint64_t v) { return p.hash < v; });
    if (it == e || it->hash != ps_hash)
    {
      return;
    }
    Bump &b = g_bumps[geometry_key];
    b.detail = true;
    b.swap = it->swap;
    b.scale = it->scale;
    b.weight = it->weight;
    std::memcpy(b.dfetch, fetch_be + uint32_t(it->slot) * shadow::dev::kFetchConstantBytes, sizeof(b.dfetch));
  }
  void NoteBump(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be)
  {
    NoteDetail(geometry_key, ps_hash, fetch_be);
    const BumpProgram *it = FindRow(kPtBump, kPtBumpMore, ps_hash);
    if (it && fetch_be)
    {
      Bump &b = g_bumps[geometry_key];
      std::memcpy(b.fetch, fetch_be + it->slot * shadow::dev::kFetchConstantBytes, shadow::dev::kFetchConstantBytes);
      b.has_main = true;
      b.from_parallax = false;
    }
  }
  // (day, testing, under pdz_pt_log) what alpha state the captured draws come with
  void NoteCapture(uint32_t alpha_func, float alpha_ref, bool alpha_to_mask, uint32_t rt_count, uint32_t blend, uint32_t colorcontrol)
  {
    if (!LogOn())
    {
      return;
    }
    static std::atomic<uint64_t> calls{0};
    static std::atomic<uint64_t> by_func[10][2];
    static std::atomic<uint64_t> a2m{0}, noref{0};
    static std::atomic<uint32_t> cc_seen[6];
    by_func[std::min(alpha_func, 9u)][rt_count ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
    a2m.fetch_add(alpha_to_mask ? 1 : 0, std::memory_order_relaxed);
    noref.fetch_add(alpha_func != 0 && alpha_ref <= 0.0f ? 1 : 0, std::memory_order_relaxed);
    for (auto &c : cc_seen)
    {
      uint32_t v = c.load(std::memory_order_relaxed);
      if (v == colorcontrol)
      {
        break;
      }
      if (v == 0)
      {
        c.store(colorcontrol, std::memory_order_relaxed);
        break;
      }
    }
    if (calls.fetch_add(1, std::memory_order_relaxed) % 300000 == 299999)
    {
      std::string text = "pdz_pt_full: captured draws by alpha func (depth-only / with colour):";
      for (int f = 0; f < 10; ++f)
      {
        text += fmt::format(" {}: {} / {}", f, by_func[f][0].load(), by_func[f][1].load());
      }
      text += fmt::format("; alpha-to-mask {}; ref <= 0 {}; cut-out geometries {}; colorcontrol values", a2m.load(), noref.load(), g_cutouts.size());
      for (auto &c : cc_seen)
      {
        text += fmt::format(" {:08X}", c.load());
      }
      text += fmt::format("; last blend {:08X}", blend);
      REXLOG_INFO("{}", text);
    }
  }
  namespace
  {
    // (part 5) this frame's view matrix and its sun's pattern (SetFrame), and the last frame's view
    struct FrameView
    {
      ViewMatrix now, last;
      ViewMatrix before; // (the frame before last)
      float tan[2] = {1.0f, 0.6f}; // half the picture's width and height, at a distance of one
      bool have_sun = false;
      float sun_rows[12] = {};
      uint8_t sun_fetch[shadow::dev::kFetchConstantBytes] = {};
    } g_fv;
    // (Sat 5 Dec, night) the inset view: while it is traced, the frame's view is the inset camera's (the light tables are
    // made again in it, into descriptors of their own); the main view's are put back after
    bool g_inset_view = false;
    FrameView g_fv_main;

    // view position of frame `from` -> view position of frame `to`
    void ReView(const ViewMatrix &from, const ViewMatrix &to, float p[3])
    {
      if (!from.have || !to.have)
      {
        return;
      }
      float q[3] = {p[0] - from.pos[0], p[1] - from.pos[1], p[2] - from.pos[2]}, w[3];
      for (int k = 0; k < 3; ++k)
      {
        w[k] = from.rot[k] * q[0] + from.rot[3 + k] * q[1] + from.rot[6 + k] * q[2];
      }
      for (int i = 0; i < 3; ++i)
      {
        p[i] = to.rot[3 * i] * w[0] + to.rot[3 * i + 1] * w[1] + to.rot[3 * i + 2] * w[2] + to.pos[i];
      }
    }

    struct FlashQuad
    {
      float pos[3], area, col[3];
      float bright; // Rare's ps c[0].x for the batch
      uint32_t batch; // the batch's quads (vertices / 4)
      float frame_w; // the quad's place in its flipbook (the texture's third coordinate)
      uint8_t fetch[shadow::dev::kFetchConstantBytes]; // the batch's flipbook (the pixel program's texture 0)
    };
    std::mutex g_flash_mutex;
    std::vector<FlashQuad> g_flash_now, g_flash_last;
    std::vector<FlashQuad> g_single_now, g_single_last; // (Wed 16 Dec, B2) Rare's single glowing sprites
    uint64_t g_single_frame = ~0ull, g_single_last_frame = ~0ull;
    std::vector<FlashQuad> g_flame_now, g_flame_last; // (Wed 16 Dec) every glowing sprite while the lantern flame is measured (snow filled the others)
    std::vector<FlashQuad> g_burn_now, g_burn_last; // (Tue 15 Dec night) sprites of the kinds that are there all the time
    // (Wed 16 Dec, pdz_pt_lantern_flame_size_Wed16Dec) the lantern flame's size, cm: half its width, half its height, its middle
    // above the emitter's foot. Measured once a level from Rare's sprites, then the sprites are no longer read for it
    struct FlameSize
    {
      std::atomic<bool> want{false}, have{false};
      std::atomic<float> half_w{0.0f}, half_h{0.0f}, middle{0.0f};
    } g_flame_size;
    std::vector<std::array<float, 3>> g_flame_feet; // (the renderer's thread) the flames' places, world cm (MatchFlames)
    uint64_t g_flash_now_frame = ~0ull, g_flash_last_frame = ~0ull;
    std::unordered_set<uint64_t> g_flash_ambient; // (part 5) kinds of effect that are no flash (dust, haze, flames): by texture
    std::atomic<uint64_t> g_flash_lit_frame{0};
    std::atomic<uint64_t> g_flash_frame_now{1u << 20};
    float g_light_sums[4] = {}; // (Sat 5 Dec) see LightSums
    uint64_t g_flash_w_quads = 0, g_flash_w_lights = 0, g_flash_w_near = 0, g_flash_w_frames = 0;
  } // namespace
  namespace
  {
    QuickMutex g_planar_mutex;
    PlanarRows g_planar;
  } // namespace
  // (Wed 16 Dec, B6: pdz_pt_water_painted_Wed16Dec) the rule: Rare's water = two moving ripple maps (volume slots 0 and 1) and a
  // reflection picture. Two of its programs look the mirror direction up in a small painted picture, not in the live mirror view:
  // e6a20bd7208e0617 (the Temple's pool, the Bridge) and 08adaa67ced6089a; the rest of them is 18c505994303a070's (River, Lab).
  namespace
  {
    constexpr WaterProgram kPtWaterPainted[] = {
        {0x08adaa67ced6089aull, 0, 8, 0, 29, 1, 0},
        {0xe6a20bd7208e0617ull, 0, 8, 0, 20, 1, 0},
        // (Sun 20 Dec, C1) the same water with a colour picture whose fourth part is how much of it shows: the Bridge's. They stood in
        // the glass table (a see-through draw with a painted reflection), as flat panes: a flat mirror lay on the water
        {0x28ed7b3d96d79a7full, 1, 2, 5, 10, 1, 0},
        {0x3f821281cd2d9df9ull, 1, 2, 5, 10, 1, 0},
        {0xf7db16b651e6336full, 1, 2, 5, 11, 1, 0},
        // (Tue 22 Dec night, E3: pdz_pt_water_one_ripple_Tue22Dec) the same water with ONE ripple map (volume slot 0): the flooded
        // passage at the end of the Temple. 3b84 bends the picture behind it itself (opaque); 68a3 is blended over it
        {0x3b8468df05a01dcdull, 0, 8, 0, 29, 1, 0},
        {0x68a3158609a0f9ebull, 0, 8, 0, 29, 0, 0},
        // (pdz_pt_water_one_ripple_more_Tue22Dec, OFF) the one-ripple partners of the rows above, on other levels: of e6a2 (Temple,
        // Bridge), of 08ad (River), of f7db (Bridge), of 28ed (Trinity 2), of 3f82 (Arena): the same colour, weight and picture
        {0xb7de4d69e6ec8e04ull, 0, 8, 0, 20, 0, 0},
        {0x23cf4347e187cbfcull, 0, 8, 0, 29, 0, 0},
        {0xd5c0f1face8c5784ull, 1, 2, 5, 11, 0, 0},
        {0x13bffa0357fb8039ull, 1, 2, 5, 10, 0, 0},
        {0xb23b55cd1494ca02ull, 1, 2, 5, 10, 0, 0},
    };
    constexpr int kPtWaterPaintedSlots[] = {5, 6, 7, 7, 7, 4, 5, 7, 6, 8, 8, 8};
    constexpr int kPtWaterOneRippleFrom = 5; // (Tue 22 Dec) rows from here on: one ripple map
    constexpr int kPtWaterOneRippleMoreFrom = 7; // rows from here on: pdz_pt_water_one_ripple_more_Tue22Dec too
    static_assert(std::size(kPtWaterPaintedSlots) == std::size(kPtWaterPainted));
    int WaterPaintedAtAny(uint64_t ps_hash) // (whatever the switches say: what is patched when a program is first met)
    {
      for (int i = 0; i < int(std::size(kPtWaterPainted)); ++i)
      {
        if (kPtWaterPainted[i].hash == ps_hash)
        {
          return i;
        }
      }
      return -1;
    }
    // (Wed 23 Dec, the fixes job, item 4, testing: pdz_pt_water_more_log_Wed23Dec) where each of the five programs is drawn
    void WaterMoreSeen(int i)
    {
      static std::atomic<uint32_t> s_seen{0};
      const uint32_t bit = 1u << (i - kPtWaterOneRippleMoreFrom);
      if (!(s_seen.load(std::memory_order_relaxed) & bit) && REXCVAR_GET(pdz_pt_water_more_log_Wed23Dec) && !(s_seen.fetch_or(bit) & bit))
      {
        REXLOG_INFO("pdz_pt_water_more: Rare's one-ripple water program {:016X} is used by a draw (first time this run), level {}: the rule is {} for it",
                    kPtWaterPainted[i].hash, data::ActiveLevel(), REXCVAR_GET(pdz_pt_water_one_ripple_more_Tue22Dec) ? "ON" : "off");
      }
    }
    int WaterPaintedAt(uint64_t ps_hash)
    {
      const int i = WaterPaintedAtAny(ps_hash);
      if (i >= kPtWaterOneRippleMoreFrom)
      {
        WaterMoreSeen(i);
      }
      return i >= kPtWaterOneRippleFrom && (REXCVAR_GET(pdz_pt_water_one_ripple_Tue22Dec) == 0 ||
                                            (i >= kPtWaterOneRippleMoreFrom && !REXCVAR_GET(pdz_pt_water_one_ripple_more_Tue22Dec))) ? -1 : i;
    }
    bool WaterNotGlass(uint64_t ps_hash)
    {
      return WaterPaintedAt(ps_hash) >= 2 && WaterPaintedAt(ps_hash) < kPtWaterOneRippleFrom && REXCVAR_GET(pdz_pt_water_not_glass_Sun20Dec) && WaterPixelOn() && REXCVAR_GET(pdz_pt_water_painted_Wed16Dec);
    }
  } // namespace
  // (patched when a program is first met: whether tracing is on at that moment doesn't count)
  int WaterPixelSlot(uint64_t ps_hash)
  {
    if (!WantedAtStart())
    {
      return -1;
    }
    const auto *b = std::begin(kPtPlanar), *e = std::end(kPtPlanar);
    const auto *it = std::lower_bound(b, e, ps_hash, [](const PlanarProgram &p, uint64_t v) { return p.hash < v; });
    return it != e && it->hash == ps_hash ? int(it->slot) : WaterPaintedAtAny(ps_hash) >= 0 ? kPtWaterPaintedSlots[WaterPaintedAtAny(ps_hash)] : -1; // (Wed 16 Dec, B6; whatever the switch says now)
  }
  int WaterPaintedSlot(uint64_t ps_hash)
  {
    const int i = WaterPaintedAt(ps_hash);
    return i < 0 || (i >= 2 && i < kPtWaterOneRippleFrom && !WaterNotGlass(ps_hash)) ? -1 : kPtWaterPaintedSlots[i];
  }
  // (Tue 22 Dec, E3) also: a one-ripple water with pdz_pt_water_one_ripple_Tue22Dec 0 stays out of the water trace (Rare's program untouched)
  bool WaterStillGlass(uint64_t ps_hash)
  {
    const int i = WaterPaintedAtAny(ps_hash);
    return i >= kPtWaterOneRippleFrom ? WaterPaintedAt(ps_hash) < 0 : i >= 2 && !WaterNotGlass(ps_hash);
  }
  bool WaterPaintedOn() { return WaterPixelOn() && REXCVAR_GET(pdz_pt_water_painted_Wed16Dec); }
  int PlanarSlot(uint64_t ps_hash)
  {
    return FullOn() && REXCVAR_GET(pdz_pt_full_planar_Thu03Dec) && WaterPaintedAtAny(ps_hash) < 0 ? WaterPixelSlot(ps_hash) : -1;
  }
  bool BareWaterOn() { return REXCVAR_GET(pdz_pt_water_bare_Sat19Dec); }
  // (Wed 30 Dec) the Mansion (level 4) only: pdz_pt_waterfall_mansion_Wed30Dec
  static bool WaterfallMansion_Wed30Dec() { return REXCVAR_GET(pdz_pt_waterfall_mansion_Wed30Dec) && pdz::level_only::CampaignLevel() == 4; }
  bool WaterfallOn()
  {
    // (Mon 14 Dec night, RARE FIRST) a reflecting waterfall is ours, not Rare's: with rare first only when the owner sets the switch himself
    return REXCVAR_GET(pdz_pt_full_waterfall_reflect_Fri04Dec) &&
           (!RareFirstOn() || REXCVAR_GET(pdz_pt_waterfall_owner_Fri18Dec) || WaterfallMansion_Wed30Dec() || // (Fri 18 Dec, item 6b: the owner asks for it; Wed 30 Dec: on the Mansion)
            rex::cvar::GetFlagSource("pdz_pt_full_waterfall_reflect_Fri04Dec") != rex::cvar::Source::kDefault);
  }
  bool ExposureRareEyeOn() { return FullOn() && REXCVAR_GET(pdz_pt_exposure_rare_eye_Thu10Dec); } // (Tue 15 Dec night: OUT of the preset with the meter it eases) // (p41: in the preset after gate p41eye + 14-level PROTECT v Rare, 18:03)
  float ExposureRareEyeRate() { return float(REXCVAR_GET(pdz_pt_exposure_rare_eye_rate_Thu10Dec)); } // (Thu 10 Dec; into the preset once gated)
  bool WaterPixelOn() { return FullOn() && REXCVAR_GET(pdz_pt_full_planar_Thu03Dec) && REXCVAR_GET(pdz_pt_full_water_pixel_Fri04Dec); }
  bool WaterMainDepthOn() { return REXCVAR_GET(pdz_pt_water_main_depth_Sun06Dec) || WaterTracedOn(); }
  bool PlanarJumpGuardOn() { return REXCVAR_GET(pdz_pt_planar_jump_guard_Tue08Dec); } // (Tue 8 Dec, step 1)
  bool WaterTracedOn() { return WaterPixelOn() && (REXCVAR_GET(pdz_pt_water_traced_Tue08Dec) || Recommended("pdz_pt_water_traced_Tue08Dec")); } // (p40: in the preset) // (Tue 8 Dec, step 2)
  bool WaterNoPlanarOn() { return WaterPixelOn() && (REXCVAR_GET(pdz_pt_water_no_planar_Tue08Dec) || Recommended("pdz_pt_water_no_planar_Tue08Dec")); } // (p40: in the preset) // (Tue 8 Dec, step 3)
  bool WaterPlanarTooOn() { return REXCVAR_GET(pdz_pt_water_planar_too_Mon07Dec); } // (Mon 7 Dec)
  bool WaterNormalWorldOn() { return REXCVAR_GET(pdz_pt_water_normal_world_Thu10Dec) || Recommended("pdz_pt_water_normal_world_Thu10Dec"); } // (p42: in the preset, Track B handover) // (Thu 10 Dec night, TRACK B)
  // (Fri 11 Dec, features: proven live in the River level's opening cutscene, every water draw traced, the cave's light beams unharmed: in the preset)
  bool WaterPartViewOn() { return WaterTracedOn() && (REXCVAR_GET(pdz_pt_water_part_view_Thu10Dec) || Recommended("pdz_pt_water_part_view_Thu10Dec")); } // (Thu 10 Dec night, TRACK B)
  // (Fri 11 Dec, features) water's own reflectance on its traced reflection (in the preset: taken out again if the pool's live look fails)
  // (Sun 13 Dec overnight, Fix 4a: pdz_pt_sea_rare_mix_Sun13Dec) Rare's SEA programs (the Nightclub harbour's and the open sea's) mix the
  // traced reflection as Rare's own program does (its colour x light + the reflection x light x its weight x the rise), not by water's
  // reflectance: that rule's (1 - F) x Rare's colour lifted the night sea to teal (the club quay, marks 344 / 345). The pools keep it
  bool SeaRareMix(uint64_t ps_hash)
  {
    if (!FullOn() || !REXCVAR_GET(pdz_pt_sea_rare_mix_Sun13Dec) /* (Mon 14 Dec night: ABANDONED, out of the preset) */)
    {
      return false;
    }
    return ps_hash == 0xA2917857E96DAE46ull || ps_hash == 0x13ED28012CE9A637ull || ps_hash == 0xDC23EC379BA9A187ull ||
           ps_hash == 0xCCF49F44605B4187ull || ps_hash == 0x3ED9C012A9A2479Bull;
  }
  bool SeaRareUv(uint64_t ps_hash)
  {
    if (!WaterTracedOn() || !REXCVAR_GET(pdz_pt_sea_rare_uv_Mon14Dec) /* (Mon 14 Dec night: ABANDONED, out of the preset: the sea slid with the right stick) */)
    {
      return false;
    }
    return ps_hash == 0xA2917857E96DAE46ull || ps_hash == 0x13ED28012CE9A637ull || ps_hash == 0xDC23EC379BA9A187ull ||
           ps_hash == 0xCCF49F44605B4187ull || ps_hash == 0x3ED9C012A9A2479Bull;
  }
  bool GlassRayShortOn() { return REXCVAR_GET(pdz_pt_glass_ray_short_Thu17Dec); }
  bool WaterFresnelOn() { return WaterPixelOn() && (REXCVAR_GET(pdz_pt_water_fresnel_Fri11Dec) || Recommended("pdz_pt_water_fresnel_Fri11Dec")); }
  // (Thu 17 Dec, B6: pdz_pt_water_painted_fresnel_Thu17Dec) Rare's water with no live mirror view: its weight was set for a small painted picture
  bool WaterFresnelFor(uint64_t ps_hash)
  {
    return WaterFresnelOn() || (WaterPaintedOn() && REXCVAR_GET(pdz_pt_water_painted_fresnel_Thu17Dec) && WaterPaintedSlot(ps_hash) >= 0);
  }
  // (Fri 11 Dec, features) the view through a pool's water: the listed pool programs (the Mansion's garden pool)
  bool WaterThrough(uint64_t ps_hash)
  {
    return WaterPixelOn() && REXCVAR_GET(pdz_pt_water_through_Fri11Dec) && // (not in the preset until seen live)
           (ps_hash == 0x22116BFFA949F367ull || REXCVAR_GET(pdz_pt_water_through_all_Fri11Dec));
  }
  // (Mon 7 Dec, the owner's 19:08 rule) pdz_pt_recommended: every PROVEN / APPROVED switch at once (SWITCHES.md has the list)
  bool Recommended() { return REXCVAR_GET(pdz_pt_recommended); }
  // (Wed 9 Dec, the owner's item 2: "preset switches must be switchable") a switch leaves the preset when
  //   - it is turned OFF in the game (F4, the console, a test script: false or 0), until it is turned on again or the
  //     game restarts; or
  //   - its name is in pdz_pt_recommended_drop (kept in the settings file): full names, or short ones without
  //     "pdz_pt_" and the date ("light_target" = pdz_pt_light_target_Mon07Dec), separated by spaces or commas.
  // Every change logs the preset's switches that are out ("pdz_pt_recommended: out of the preset: ...").
  namespace
  {
    std::mutex g_preset_mutex;
    std::set<std::string> g_off_in_game; // full names
    std::vector<std::string> g_drop_list; // short names
    std::atomic<const std::set<std::string> *> g_preset_out{nullptr}; // short names out of the preset (never freed: tiny)
    std::once_flag g_preset_once;

    // "pdz_pt_light_target_Mon07Dec" / "light_target_Mon07Dec" / "LIGHT_TARGET" -> "light_target"
    std::string PresetShort(std::string_view n)
    {
      std::string s;
      for (char ch : n)
      {
        s += char(std::tolower(static_cast<unsigned char>(ch)));
      }
      if (s.rfind("pdz_pt_", 0) == 0)
      {
        s.erase(0, 7);
      }
      // a trailing _<Day><dd><Mon> (e.g. _Mon07Dec, _Tue08Dec)
      if (s.size() > 10 && s[s.size() - 9] == '_' && std::isdigit(static_cast<unsigned char>(s[s.size() - 5])) &&
          std::isdigit(static_cast<unsigned char>(s[s.size() - 4])))
      {
        s.erase(s.size() - 9);
      }
      return s;
    }

    std::atomic<uint32_t> g_preset_gen{1}; // (Thu 17 Dec, speed) +1 at every change of the list below: Recommended's kept answers go
    std::atomic<bool> g_rare_first_out{false}; // (Mon 14 Dec night) pdz_pt_rare_first_Mon14Dec turned off in the game
    void PublishPresetLocked()
    {
      auto *out = new std::set<std::string>();
      for (const std::string &n : g_off_in_game)
      {
        out->insert(PresetShort(n));
      }
      for (const std::string &n : g_drop_list)
      {
        out->insert(n);
      }
      std::string list;
      for (const std::string &n : *out)
      {
        list += (list.empty() ? "" : ", ") + n;
      }
      g_rare_first_out.store(out->count("rare_first") != 0, std::memory_order_relaxed);
      g_preset_out.store(out->empty() ? nullptr : out, std::memory_order_release);
      if (out->empty())
      {
        delete out;
      }
      g_preset_gen.fetch_add(1, std::memory_order_release);
      REXLOG_INFO("pdz_pt_recommended: out of the preset: {}", list.empty() ? std::string("none") : list);
    }

    void ParseDropLocked(std::string_view v)
    {
      g_drop_list.clear();
      std::string cur;
      for (size_t i = 0; i <= v.size(); ++i)
      {
        const char ch = i < v.size() ? v[i] : ' ';
        if (ch == ' ' || ch == ',' || ch == ';' || ch == '\t')
        {
          if (!cur.empty())
          {
            g_drop_list.push_back(PresetShort(cur));
          }
          cur.clear();
        }
        else
        {
          cur += ch;
        }
      }
    }

    void PresetStart()
    {
      std::lock_guard<std::mutex> hold(g_preset_mutex);
      ParseDropLocked(REXCVAR_GET(pdz_pt_recommended_drop));
      rex::cvar::RegisterChangeCallback("pdz_pt_recommended_drop", [](std::string_view, std::string_view value) {
        std::lock_guard<std::mutex> h(g_preset_mutex);
        ParseDropLocked(value);
        PublishPresetLocked();
      });
      for (const std::string &name : rex::cvar::ListFlags())
      {
        if (name.rfind("pdz_pt_", 0) != 0 || name == "pdz_pt_recommended" || name == "pdz_pt_recommended_drop")
        {
          continue;
        }
        rex::cvar::RegisterChangeCallback(name, [](std::string_view n, std::string_view value) {
          // (a value set in the game, the console or a script: not a settings file read again)
          const bool off = (value == "false" || value == "0") && rex::cvar::GetFlagSource(n) == rex::cvar::Source::kRuntime;
          std::lock_guard<std::mutex> h(g_preset_mutex);
          const std::string key(n);
          const bool was = g_off_in_game.count(key) != 0;
          if (off != was)
          {
            if (off)
            {
              g_off_in_game.insert(key);
            }
            else
            {
              g_off_in_game.erase(key);
            }
            PublishPresetLocked();
          }
        });
      }
      PublishPresetLocked();
    }
  } // namespace
  bool Recommended(const char *name)
  {
    if (!REXCVAR_GET(pdz_pt_recommended))
    {
      return false;
    }
    static std::atomic<bool> s_started{false};
    if (!s_started.load(std::memory_order_acquire))
    {
      std::call_once(g_preset_once, PresetStart);
      s_started.store(true, std::memory_order_release);
    }
    // (Thu 17 Dec, speed) asked about 60 times a draw: the answer is kept per thread and name until the list changes
    struct Kept
    {
      const char *name = nullptr;
      uint32_t gen = 0;
      bool layer = false, in = false;
    };
    thread_local std::array<Kept, 1024> t_kept{};
    const uint32_t gen = g_preset_gen.load(std::memory_order_acquire);
    Kept &kept = t_kept[(uintptr_t(name) * 0x9E3779B97F4A7C15ull) >> 54];
    if (kept.name == name && kept.gen == gen)
    {
      return kept.in && !(kept.layer && (REXCVAR_GET(pdz_pt_rare_first_Mon14Dec) || !g_rare_first_out.load(std::memory_order_relaxed)));
    }
    const std::set<std::string> *out = g_preset_out.load(std::memory_order_acquire);
    // (Mon 14 Dec night) RARE FIRST: our own look layers are out of the preset (each stays a switch: set it true to have it back).
    // pdz_pt_rare_first_Mon14Dec is itself in the preset; turned off in the game (F4 false) the preset is f27's again
    static const std::set<std::string> kLayers = {"polish", "coat_paint", "coat_gloss", "char_skin", "char_outfits", "char_armour", "char_hair",
                                                  "char_jewellery", "char_coat", "delta_layers", "psr_radiance", "shine_rows", "water_fresnel"};
    // (asked per draw by some switches: no string is built unless something is out of the preset; a name is a literal, so one
    // answer per pointer and thread)
    thread_local std::unordered_map<const char *, bool> t_layer;
    auto it = t_layer.find(name);
    if (it == t_layer.end())
    {
      it = t_layer.emplace(name, kLayers.count(PresetShort(name)) != 0).first;
    }
    kept = {name, gen, it->second, !out || out->count(PresetShort(name)) == 0};
    if (it->second && (REXCVAR_GET(pdz_pt_rare_first_Mon14Dec) || !g_rare_first_out.load(std::memory_order_relaxed)))
    {
      return false;
    }
    return kept.in;
  }
  bool RareFirstOn() { return REXCVAR_GET(pdz_pt_rare_first_Mon14Dec) || Recommended("pdz_pt_rare_first_Mon14Dec"); }
  bool TableKindsOn() { return !RareFirstOn() || REXCVAR_GET(pdz_pt_table_kinds_Mon14Dec); }
  bool ReflOnePathOn() { return FullOn() && (REXCVAR_GET(pdz_pt_refl_one_path_Mon07Dec) || Recommended("pdz_pt_refl_one_path_Mon07Dec")); } // (Mon 7 Dec, TRACK B)
  bool WaterMaskOn() { return FullOn() && (REXCVAR_GET(pdz_pt_water_mask_Mon07Dec) || Recommended("pdz_pt_water_mask_Mon07Dec")); } // (Mon 7 Dec, TRACK B)
  bool SharcOn() { return FullOn() && (REXCVAR_GET(pdz_pt_sharc_Mon07Dec) || Recommended("pdz_pt_sharc_Mon07Dec")); } // (Mon 7 Dec, TRACK B, step 3)
  bool SharcWanted() { return FullWanted() && (REXCVAR_GET(pdz_pt_sharc_Mon07Dec) || Recommended("pdz_pt_sharc_Mon07Dec")); } // (Fri 18 Dec) also while the start still holds path tracing back
  // (Mon 7 Dec, TRACK B, steps 4 and 5) one light per glowing object, a light list per area
  bool GlowObjectsOn() { return FullOn() && REXCVAR_GET(pdz_pt_glow_objects_Mon07Dec); }
  bool LightAreasOn() { return GlowObjectsOn() && REXCVAR_GET(pdz_pt_light_areas_Mon07Dec); }
  uint32_t GlowObjectsTest() { return uint32_t(std::clamp(REXCVAR_GET(pdz_pt_glow_objects_test_Mon07Dec), 0, 127)); }
  // (Mon 7 Dec, TRACK B) RTX Remix's NEE cache
  // (Tue 8 Dec, p31, the owner 12:45) the NEE cache + trusted finds (Track B's proven cure for the glow mush) are in the preset
  bool NeeCacheOn() { return FullOn() && (REXCVAR_GET(pdz_pt_nee_cache_Mon07Dec) || Recommended("pdz_pt_nee_cache_Mon07Dec")); }
  // (the shader's bit 4 = NO level-wide picks; the switch's 4 = with them: Remix's own way is the default since the night's runs)
  uint32_t NeeCacheTest()
  {
    // (Tue 8 Dec) pdz_pt_nee_trust_finds_Tue08Dec is the testing bit 128 under a name of its own
    return ((uint32_t(std::clamp(REXCVAR_GET(pdz_pt_nee_cache_test_Mon07Dec), 0, 1023)) & ~32u) ^ 4u) |
           (REXCVAR_GET(pdz_pt_nee_trust_finds_Tue08Dec) /* (Wed 16 Dec) OUT of the preset: lvl7's room had 28 to 31 % more light with it than
           with the question asked or with no cache at all, long exposure, run r7b (56.8 v 44.4 v 43.3); nee_ask_new does not cure it there */ ? (REXCVAR_GET(pdz_pt_nee_ask_new_Tue15Dec) ? 1024u : 128u) : 0u); // (p31: in the preset; Tue 15 Dec night: 1024 = only the cell's own finds)
  }
  // (Mon 7 Dec, TRACK B) reflections the Remix way, and its Ray Reconstruction extras
  // (night of Mon 7 Dec) PROVEN, so with pdz_pt_recommended too (the owner's 19:08 rule): the lobe choice here, and the glass
  // pass's two switches below
  bool ReflLobeChoiceOn() { return FullOn() && (REXCVAR_GET(pdz_pt_refl_lobe_choice_Mon07Dec) || Recommended("pdz_pt_refl_lobe_choice_Mon07Dec")); }
  bool ReflRouletteOn() { return FullOn() && REXCVAR_GET(pdz_pt_refl_roulette_Mon07Dec); }
  bool RrHitDistanceOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_hit_distance_Mon07Dec); }
  bool RrRoughDemodOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_rough_demod_Mon07Dec); }
  bool RrCombineAlbedoOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_combine_albedo_Mon07Dec); }
  // (Sun 13 Dec, overnight: f21 had these two IN the preset by mistake: Recommended() holds every switch it is asked about.
  // Testing switches, OUT of the preset again: on only when set)
  bool FogShareOn() { return FullOn() && REXCVAR_GET(pdz_pt_fog_share_Sat12Dec); }
  bool ShareCapOn() { return FullOn() && (REXCVAR_GET(pdz_pt_share_cap_Sun13Dec) || Recommended("pdz_pt_share_cap_Sun13Dec")); } // (Sun 13 Dec, in the preset: f23)
  uint32_t ReflSide()
  {
    const uint32_t v = uint32_t(std::clamp(REXCVAR_GET(pdz_pt_refl_side_Sat12Dec), 0, 4));
    return !FullOn() ? 0u : v;
  }
  bool FlickerPaceOn() { return FullOn() && (REXCVAR_GET(pdz_pt_flicker_pace_Sun13Dec) || Recommended("pdz_pt_flicker_pace_Sun13Dec")); } // (f22: in the preset)
  bool NearDrawsOn() { return FullOn() && REXCVAR_GET(pdz_pt_near_draws_Sun13Dec); }
  bool NearWindowOn() { return FullOn() && REXCVAR_GET(pdz_pt_near_window_Thu17Dec); }
  uint32_t WaterFrame()
  {
    // (f22: 3 in the preset; set at runtime, the switch says)
    const int32_t v0 = std::clamp(REXCVAR_GET(pdz_pt_water_frame_Sun13Dec), 0, 3);
    const int32_t v = v0 != 0 ? v0 : Recommended("pdz_pt_water_frame_Sun13Dec") ? 3 : 0;
    return !FullOn() ? 0u : v == 3 ? 3u : WaterNormalWorldOn() ? uint32_t(v) : 0u;
  }
  // (p31, the owner 12:45: in the preset; pdz_pt_motion_rare_Tue08Dec turns it off again for the owner's on / off look)
  bool RrOwnMotionOn()
  {
    return FullOn() && !REXCVAR_GET(pdz_pt_motion_rare_Tue08Dec) && (REXCVAR_GET(pdz_pt_motion_own_Tue08Dec) || Recommended("pdz_pt_motion_own_Tue08Dec"));
  }
  // (Mon 7 Dec, TRACK B, night) the glass pass the Remix way, and Remix's firefly limits
  bool GlassOneSampleOn() { return FullOn() && (REXCVAR_GET(pdz_pt_glass_one_sample_Mon07Dec) || Recommended("pdz_pt_glass_one_sample_Mon07Dec")); }
  bool GlassLobeChoiceOn() { return FullOn() && (REXCVAR_GET(pdz_pt_glass_lobe_choice_Mon07Dec) || Recommended("pdz_pt_glass_lobe_choice_Mon07Dec")); }
  bool GlassFresnelOn() { return FullOn() && (REXCVAR_GET(pdz_pt_glass_fresnel_Fri11Dec) || Recommended("pdz_pt_glass_fresnel_Fri11Dec")); } // (Fri 11 Dec, features, milestone 4)
  uint32_t FireflyRemix() { return FullOn() ? uint32_t(std::clamp(REXCVAR_GET(pdz_pt_firefly_remix_Mon07Dec), 0, 7)) : 0u; }
  // (Thu 10 Dec) pdz_pt_lamp_fitting_once_Thu10Dec: rfl.w's bit 8 and the fitting's reach (cm) x 16
  uint32_t LampFittingBits()
  {
    if (!FullOn() || !(REXCVAR_GET(pdz_pt_lamp_fitting_once_Thu10Dec) || Recommended("pdz_pt_lamp_fitting_once_Thu10Dec"))) // (p39d: in the preset)
    {
      return 0u;
    }
    return 8u | (uint32_t(std::lround(std::clamp(REXCVAR_GET(pdz_pt_lamp_fitting_cm_Thu10Dec), 1.0, 100.0))) << 4);
  }
  // (Tue 8 Dec, TRACK B) the club's reflection cost
  uint32_t ReflCostTest() { return FullOn() ? uint32_t(std::clamp(REXCVAR_GET(pdz_pt_refl_cost_test_Tue08Dec), 0, 15)) : 0u; }
  bool NoiseModelsOn() { return FullOn() && REXCVAR_GET(pdz_pt_noise_models_Tue08Dec); }
  uint32_t GlassFlatMirror() { return FullOn() ? uint32_t(std::clamp(REXCVAR_GET(pdz_pt_glass_flat_mirror_Tue08Dec), 0, 2)) : 0u; }
  bool SmoothNormalsOn() { return FullOn() && REXCVAR_GET(pdz_pt_smooth_normals_Wed09Dec); } // (p42, the owner Thu 20:50: OUT of the preset: the Outpost gold domes blotchy / half black, F12 266-267) // (Wed 9 Dec, TRACK B)
  bool TerminatorOn() { return FullOn() && REXCVAR_GET(pdz_pt_terminator_Wed09Dec); } // (p42, the owner Thu 20:14 / 20:50: OUT of the preset: the Bridge rock sun leak, F12 264, cured by dropping it) // (Wed 9 Dec, TRACK B)
  // (Thu 10 Dec night, TRACK B) pdz_pt_polish_Thu10Dec: rf2.z bit 8 on, bit 16 physical, bits 5-11 the threshold x 100
  // (Fri 11 Dec night, milestone 5) rf2.z values 65536 (the coat keeps the paint) and 131072 (Rare's painted picture)
  bool GlowGunRowsCarriedOn() { return FullOn() && REXCVAR_GET(pdz_pt_glow_gun_rows_carried_Sat12Dec); }
  bool GlowKeptObjectsOn() { return FullOn() && REXCVAR_GET(pdz_pt_glow_kept_objects_Sat12Dec); }
  bool PanePerObjectOn() { return FullOn() && (REXCVAR_GET(pdz_pt_pane_per_object_Sat12Dec) || Recommended("pdz_pt_pane_per_object_Sat12Dec")); } // (f14: in the preset, seen at the Mansion's cases)
  bool ConstGlowLightsOn() { return FullOn() && (REXCVAR_GET(pdz_pt_const_glow_lights_Sat12Dec) || Recommended("pdz_pt_const_glow_lights_Sat12Dec")); } // (f12: in the preset, seen on the Bridge)
  bool CoatPaintOn() { return FullOn() && (REXCVAR_GET(pdz_pt_coat_paint_Fri11Dec) || Recommended("pdz_pt_coat_paint_Fri11Dec")); }
  bool CacheLiteOn() { return FullOn() && (REXCVAR_GET(pdz_pt_cache_lite_Sat12Dec) || Recommended("pdz_pt_cache_lite_Sat12Dec")); } // (Sat 12 Dec, performance: in the preset)
  bool RarePictureOn() { return CoatPaintOn() && REXCVAR_GET(pdz_pt_rare_picture_Fri11Dec); }
  // (Sat 12 Dec, the owner 13:08) the coat as sharp as Rare's gloss says (rf2.z value 262144; testing: 524288 no picture softness, 1048576 the pixel's own gloss, no patch)
  uint32_t RareRuleBits()
  {
    if (!FullOn())
    {
      return 0u;
    }
    // (speed only: the ray as often as the surface reflects; bits 19-20 = pdz_pt_refl_rays_Mon14Dec. pdz_pt_rare_lobe_Mon14Dec is
    // retired: Rare's gloss 2 on the Outpost dome made it matt, not p42's look)
    // (the final build: the three that passed the checks are in the Rare-first preset; pdz_pt_rare_first_Mon14Dec false = f27's preset)
    const bool rf = RareFirstOn();
    const bool lobe_share = REXCVAR_GET(pdz_pt_lobe_share_Mon14Dec) || (rf && Recommended("pdz_pt_lobe_share_Mon14Dec"));
    const bool weight = REXCVAR_GET(pdz_pt_rare_weight_Mon14Dec) || (rf && Recommended("pdz_pt_rare_weight_Mon14Dec"));
    const uint32_t share = (lobe_share ? 4194304u : 0u) | (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_refl_rays_Mon14Dec), 0, 3)) << 19);
    if (!weight)
    {
      return share;
    }
    return share | 131072u | (REXCVAR_GET(pdz_pt_rare_gilded_full_Mon14Dec) ? 262144u : 0u) |
           (REXCVAR_GET(pdz_pt_rare_hits_Mon14Dec) ? 2097152u : 0u) | (REXCVAR_GET(pdz_pt_rare_chars_Mon14Dec) ? 0u : 8388608u);
  }
  // (Tue 15 Dec day) tue.x: the day job's switches, one bit each, in the constant block's own last word (rf2.x / .z / .w are full).
  //   1 pdz_pt_gilded_material_Tue15Dec (item 1)   2 pdz_pt_highlight_shadow_Tue15Dec (item 2)
  // (Tue 15 Dec day job, the candidate f29) Today's switches that passed the 14-level gate AND the GPU limit (no more than 0.5 ms
  // over f28 at the five survey spots) are in the Rare-first preset. The preset's part of each is worked out once a frame
  // (TueBits(), the trace's upload) and kept as one bit: several are asked per draw, and Recommended(name) builds a string
  // whenever anything is out of the preset. A switch turned OFF in F4 leaves the preset as every preset switch does
  // (pdz_pt_recommended: out of the preset: ...); set true by hand it is on whatever the preset says.
  // NOT in the preset (each stays an F4 switch, OFF): gilded_material (item 1: +0.66 / +0.90 ms at Trinity 2 marks 329 / 328,
  // all in the reflection pass), highlight_shadow (item 2: +0.4 to +0.5 ms at Trinity 2 329 and Datacore 154, on the limit, and
  // the River's cave rock at mark 100 loses 14-17 % of its highlight: the owner's call), first_person_out (item 5: proven by the
  // log only, the RCP-90 not seen).
  namespace
  {
    enum : uint32_t { kTueGilded = 1u, kTueHighlight = 2u, kTueGlowInst = 4u, kTueLitOnly = 8u, kTueScale = 16u, kTueMeter = 32u, kTueLaser = 64u, kTueFirstPerson = 128u };
    std::atomic<uint32_t> g_tue_preset{0u};
    void TuePresetRefresh()
    {
      uint32_t b = 0u;
      if (RareFirstOn())
      {
        // (Wed 16 Dec night: both in the preset; the look-up is made once and only for tinted pixels, gilded_both with it: 0.0 ms on Trinity 2)
        b |= Recommended("pdz_pt_gilded_material_Tue15Dec") ? kTueGilded : 0u;        // item 1
        b |= Recommended("pdz_pt_highlight_shadow_Tue15Dec") ? kTueHighlight : 0u;     // item 2
        b |= Recommended("pdz_pt_glow_per_instance_Tue15Dec") ? kTueGlowInst : 0u;     // item 3
        b |= Recommended("pdz_pt_flicker_lit_only_Tue15Dec") ? kTueLitOnly : 0u;       // item 3b
        b |= Recommended("pdz_pt_flicker_scale_Tue15Dec") ? kTueScale : 0u;            // item 3b
        b |= Recommended("pdz_pt_flicker_meter_steady_Tue15Dec") ? kTueMeter : 0u;     // item 3b
        b |= Recommended("pdz_pt_laser_after_rr_Tue15Dec") ? kTueLaser : 0u;           // item 3c
        // (not in the preset: see above) b |= Recommended("pdz_pt_first_person_out_Tue15Dec") ? kTueFirstPerson : 0u;   // item 5
      }
      if (g_tue_preset.exchange(b, std::memory_order_relaxed) != b)
      {
        REXLOG_INFO("pdz_pt_recommended: the Tue 15 Dec switches in the preset now: 0x{:x} (1 gilded_material, 2 highlight_shadow, 4 glow_per_instance, "
                    "8 flicker_lit_only, 16 flicker_scale, 32 flicker_meter_steady, 64 laser_after_rr, 128 first_person_out)", b);
      }
    }
    bool TuePreset(uint32_t bit) { return (g_tue_preset.load(std::memory_order_relaxed) & bit) != 0u; }
  } // namespace
  bool TuePresetFirstPerson() { return TuePreset(kTueFirstPerson); } // (item 5: pt_objects_Thu03Dec.cpp's FirstPersonOutOn)
  bool GlowPerInstanceOn() { return REXCVAR_GET(pdz_pt_glow_per_instance_Tue15Dec) || TuePreset(kTueGlowInst); }           // (item 3)
  bool FlickerMeterSteadyOn() { return REXCVAR_GET(pdz_pt_flicker_meter_steady_Tue15Dec) || TuePreset(kTueMeter); }        // (item 3b)
  bool GildedMaterialOn() { return FullOn() && (REXCVAR_GET(pdz_pt_gilded_material_Tue15Dec) || TuePreset(kTueGilded)); }
  // (Wed 16 Dec day) the words `wed`
  // wed.x: 1 the programs stored the whole third part at this start, 2 it is used (pdz_pt_normal_true_z_Wed16Dec)
  bool NormalTrueZStored()
  {
    static const bool on = REXCVAR_GET(pdz_pt_normal_true_z_Wed16Dec);
    return on && fx::FineNormals();
  }
  // (Wed 30 Dec) 4: kept finely, over the whole range (pdz_pt_normal_fine_z_Wed30Dec, fixed at the start)
  bool NormalFineZStored()
  {
    static const bool on = REXCVAR_GET(pdz_pt_normal_fine_z_Wed30Dec);
    return on && NormalTrueZStored();
  }
  // (Wed 30 Dec) 8: pdz_pt_cones_in_reflections_Wed30Dec (live)
  // (Fri 1 Jan) 16: pdz_pt_fx_place_late_Fri01Jan (live)
  uint32_t WedX()
  {
    return (NormalTrueZStored() ? 1u | (REXCVAR_GET(pdz_pt_normal_true_z_Wed16Dec) ? 2u : 0u) | (NormalFineZStored() ? 4u : 0u) : 0u) |
           (REXCVAR_GET(pdz_pt_cones_in_reflections_Wed30Dec) ? 8u : 0u) | (REXCVAR_GET(pdz_pt_fx_place_late_Fri01Jan) ? 16u : 0u);
  }
  // wed.y: 1 pdz_pt_lantern_flame_size_Wed16Dec (bits 8-15: the flame's height over its width x 16), 2 pdz_pt_flicker_shadowed_Wed16Dec,
  // 4 pdz_pt_flicker_every_lamp_Wed16Dec
  // (Fri 25 Dec, pdz_pt_flicker_lists_Fri25Dec) the light grid of this frame carries the cells' lists of flickering lamps
  std::atomic<bool> g_flick_lists_live{false};
  uint32_t WedY()
  {
    if (!FullOn())
    {
      return 0u;
    }
    uint32_t b = (REXCVAR_GET(pdz_pt_flicker_shadowed_Wed16Dec) ? 2u : 0u) | (REXCVAR_GET(pdz_pt_flicker_every_lamp_Wed16Dec) ? 4u : 0u);
    b |= g_flick_lists_live.load(std::memory_order_relaxed) ? 65536u : 0u; // (65536: kPfRrOut's PfFlickerAfter)
    b |= REXCVAR_GET(pdz_pt_lantern_rare_near_Wed23Dec) ? 8u : 0u; // (Wed 23 Dec, the fixes job, item 2: PfLight)
    if (REXCVAR_GET(pdz_pt_lantern_flame_size_Wed16Dec) && g_flame_size.have.load(std::memory_order_acquire))
    {
      const float ratio = g_flame_size.half_h.load(std::memory_order_relaxed) / std::max(g_flame_size.half_w.load(std::memory_order_relaxed), 0.5f);
      b |= 1u | (uint32_t(std::clamp(ratio * 16.0f + 0.5f, 1.0f, 255.0f)) << 8);
    }
    return b;
  }
  // (B7) 1 glass_lamp_pick, 2 glass_all_lamps, 4 glass_every_pixel, 8 glass_mip
  bool GlassLampPickOn() { return FullOn() && REXCVAR_GET(pdz_pt_glass_lamp_pick_Wed16Dec); }
  uint32_t WedZ()
  {
    return (GlassLampPickOn() ? 1u : 0u) | (REXCVAR_GET(pdz_pt_glass_all_lamps_Wed16Dec) ? 2u : 0u) | (REXCVAR_GET(pdz_pt_glass_every_pixel_Wed16Dec) ? 4u : 0u) |
           (REXCVAR_GET(pdz_pt_glass_mip_Wed16Dec) ? 8u : 0u);
  }
  // (part C, characters) 1 pdz_pt_char_rare_picture_Wed16Dec, 2 pdz_pt_hair_shadow_Wed16Dec
  uint32_t WedW()
  {
    return !FullOn() ? 0u : (REXCVAR_GET(pdz_pt_char_rare_picture_Wed16Dec) ? 1u : 0u) | (REXCVAR_GET(pdz_pt_hair_shadow_Wed16Dec) ? 2u : 0u) |
                                (REXCVAR_GET(pdz_pt_rare_ambient_Thu17Dec) ? 4u : 0u); // (Thu 17 Dec, item 2)
  }
  // (Fri 18 Dec, item C1) swaying cloth asks the shadow rays; g_cloth_asks: such a piece is in the records now
  static bool g_cloth_asks = false;
  bool ClothSelfOn() { return FullOn() && REXCVAR_GET(pdz_pt_cloth_self_Fri18Dec); }
  // (Fri 18 Dec) the words `fri`
  uint32_t FriX()
  {
    return !FullOn() ? 0u : (REXCVAR_GET(pdz_pt_bounce_rare_level_Fri18Dec) ? 1u : 0u) | (REXCVAR_GET(pdz_pt_lamp_glass_core_Fri18Dec) ? 4u : 0u) |
                              (REXCVAR_GET(pdz_pt_bounce_rare_lit_Fri18Dec) ? 8u : 0u) | (REXCVAR_GET(pdz_pt_char_trace_room_Fri18Dec) ? 16u : 0u) | (REXCVAR_GET(pdz_pt_waterfall_shadow_Fri18Dec) || WaterfallMansion_Wed30Dec() ? 32u : 0u) |
                              (REXCVAR_GET(pdz_pt_char_real_strength_Fri18Dec) ? 64u : 0u) | (REXCVAR_GET(pdz_pt_char_under_hair_Fri18Dec) ? 128u : 0u) |
                              (g_cloth_asks && ClothSelfOn() ? 256u : 0u) | (REXCVAR_GET(pdz_pt_zoom_own_motion_Sun20Dec) ? 512u : 0u) | (REXCVAR_GET(pdz_pt_water_sky_fog_Sun20Dec) ? 1024u : 0u) | (REXCVAR_GET(pdz_test_water_fog_Mon21Dec) ? 2048u : 0u);
  }
  bool GlowScaledMeanOn() { return REXCVAR_GET(pdz_pt_glow_scaled_mean_Fri18Dec); }
  // (Fri 18 Dec night, item B, pdz_pt_sheet_back_Fri18Dec) the world's one-sided pieces of a level without rooms (PtSheetBehind)
  namespace
  {
    std::mutex g_sheet_m;
    std::unordered_map<uint64_t, uint32_t> g_sheets; // key -> bit 0 a sheet, bit 1 its seen side is the clockwise one
    uint32_t g_sheet_gen = 0xFFFFFFFEu;
    std::atomic<bool> g_no_rooms{false}, g_sheet_any{false};
  } // namespace
  void SetNoRooms(bool on) { g_no_rooms.store(on, std::memory_order_relaxed); }
  bool NoRooms() { return g_no_rooms.load(std::memory_order_relaxed) && FullOn() && REXCVAR_GET(pdz_pt_sheet_back_Fri18Dec) != 0; }
  void NoteSheet(uint64_t key, uint32_t su_sc_mode)
  {
    // Rare's cull word: bit 0 the front is not drawn, bit 1 the back is not drawn, bit 2 the front is the clockwise side
    const bool no_front = (su_sc_mode & 1u) != 0, no_back = (su_sc_mode & 2u) != 0, front_cw = (su_sc_mode & 4u) != 0;
    if (no_front == no_back)
    {
      return; // (drawn from both sides)
    }
    const bool seen_cw = no_back ? front_cw : !front_cw;
    std::lock_guard<std::mutex> lk(g_sheet_m);
    if (const uint32_t gen = StaticGeneration(); gen != g_sheet_gen)
    {
      g_sheets.clear();
      g_sheet_gen = gen;
    }
    if (g_sheets.size() < 20000 && g_sheets.emplace(key, 1u | (seen_cw ? 2u : 0u)).second && LogOn() && g_sheets.size() <= 40)
    {
      REXLOG_INFO("pdz_pt_sheet_back: world piece {:016X} is drawn from one side (cull word {:X}, seen side {}): met from that side only", key, su_sc_mode & 7u,
                  seen_cw ? "clockwise" : "counter-clockwise");
    }
    g_sheet_any.store(true, std::memory_order_relaxed);
  }
  bool SheetPiece(uint64_t key)
  {
    if (!NoRooms() || !g_sheet_any.load(std::memory_order_relaxed))
    {
      return false;
    }
    std::lock_guard<std::mutex> lk(g_sheet_m);
    return g_sheets.find(key) != g_sheets.end();
  }
  uint32_t FriY() { return !FullOn() ? 0u : (NoRooms() && REXCVAR_GET(pdz_pt_sheet_rays_Sat19Dec) ? 128u : 0u) | (REXCVAR_GET(pdz_pt_start_depth_round_Fri18Dec) ? 1u : 0u) | (REXCVAR_GET(pdz_pt_back_sheet_Fri18Dec) ? 2u : 0u) | (NoRooms() ? 4u : 0u) | (REXCVAR_GET(pdz_pt_start_on_traced_Fri18Dec) ? 8u : 0u) | (REXCVAR_GET(pdz_pt_own_hair_Fri18Dec) ? 16u : 0u) |
                             (REXCVAR_GET(pdz_pt_char_rare_floor_Fri18Dec) ? 32u : 0u) | (REXCVAR_GET(pdz_pt_patch_blend_Fri18Dec) ? 64u : 0u) |
                             (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_bounce_even_specks_Tue22Dec), 0, 5)) << 9) |
                             (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_bounce_place_blend_Tue22Dec), 0, 7)) << 12) | (REXCVAR_GET(pdz_pt_frosted_pass_only_Tue22Dec) ? 32768u : 0u) |
                             (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_plc_test_Fri25Dec), 0, 7)) << 16) |
                             (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_bounce_learn_block_Fri25Dec), 0, 5)) << 19) |
                             (uint32_t(std::clamp(REXCVAR_GET(pdz_test_pt_guide_pieces_Fri25Dec), 0, 2)) << 22); } // (item B; Tue 22 Dec, item 2a: bits 9-11)
  uint32_t FriYPass(bool trace_pass) { return trace_pass || !REXCVAR_GET(pdz_pt_bounce_place_blend_seen_only_Tue22Dec) ? FriY() : FriY() & ~0x7E00u; } // (bits 9-14: the limit and the blend)
  // (Sat 26 Dec, the River rocks) rnd.w: 1 pdz_pt_round_level, 2 pdz_pt_start_cutout, 4 pdz_pt_motion_traced, 8 pdz_pt_highlight_on_traced
  uint32_t RoundBits()
  {
    return !FullOn() ? 0u : (REXCVAR_GET(pdz_pt_round_level_Sat26Dec) ? 1u : 0u) | (REXCVAR_GET(pdz_pt_start_cutout_Sat26Dec) ? 2u : 0u) |
                             (REXCVAR_GET(pdz_pt_motion_traced_Sat26Dec) ? 4u : 0u) | (REXCVAR_GET(pdz_pt_highlight_on_traced_Sat26Dec) ? 8u : 0u);
  }
  uint32_t FriZ() { return !FullOn() ? 0u : uint32_t(std::clamp(REXCVAR_GET(pdz_pt_standin_cover_Fri18Dec), 0, 5000)); } // (item F2)
  uint32_t FriW() { return !FullOn() ? 0u : (REXCVAR_GET(pdz_pt_char_gloss_room_Sat19Dec) ? 1u : 0u) | (REXCVAR_GET(pdz_pt_past_leaves_Sat19Dec) ? 2u : 0u) | (REXCVAR_GET(pdz_pt_eye_cornea_Sat19Dec) ? 4u : 0u) | (REXCVAR_GET(pdz_pt_hand_shadow_Sat19Dec) ? 8u : 0u) | (REXCVAR_GET(pdz_pt_mirror_round_Sat19Dec) ? 16u : 0u) |
                             (REXCVAR_GET(pdz_pt_char_mirror_Sun20Dec) ? 32u : 0u) | (REXCVAR_GET(pdz_pt_skin_no_room_Sun20Dec) ? 64u : 0u) | (REXCVAR_GET(pdz_pt_chain_metal_Sun20Dec) ? 128u : 0u) |
                             (REXCVAR_GET(pdz_pt_eye_light_Sun20Dec) ? 256u : 0u) | (REXCVAR_GET(pdz_pt_terminator_first_Sun20Dec) ? 512u : 0u) | (REXCVAR_GET(pdz_pt_hand_self_Sun20Dec) ? 1024u : 0u) |
                             (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_own_gun_inside_Thu31Dec), 0, 2)) << 11) |
                             (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_own_gun_wall_cm_Thu31Dec), 0, 1000)) << 13) |
                             (REXCVAR_GET(pdz_pt_gun_over_wall_Thu31Dec) ? 0x00800000u : 0u); } // (Sat 19 Dec night, item B; Thu 31 Dec: bits 11 and 12)
  uint32_t TueBits()
  {
    if (!FullOn())
    {
      return 0u;
    }
    TuePresetRefresh();
    // (item 4) 64 pdz_pt_rare_shine_Tue15Dec; with it: 128 pdz_pt_rare_shine_soft_Tue15Dec, 256 pdz_pt_rare_shine_hits_Tue15Dec
    const bool shine = REXCVAR_GET(pdz_pt_rare_shine_Tue15Dec);
    const uint32_t shine_bits = !shine ? 0u : 64u | (REXCVAR_GET(pdz_pt_rare_shine_soft_Tue15Dec) ? 128u : 0u) | (REXCVAR_GET(pdz_pt_rare_shine_hits_Tue15Dec) ? 256u : 0u);
    // (item 3b) 4 pdz_pt_flicker_lit_only_Tue15Dec, 8 pdz_pt_flicker_scale_Tue15Dec; (item 3c) 16 pdz_pt_laser_after_rr_Tue15Dec; 32 and 512 unused
    const uint32_t lamp_bits = ((REXCVAR_GET(pdz_pt_flicker_lit_only_Tue15Dec) || TuePreset(kTueLitOnly)) ? 4u : 0u) | ((REXCVAR_GET(pdz_pt_flicker_scale_Tue15Dec) || TuePreset(kTueScale)) ? 8u : 0u) | (LaserAfterRrOn() ? 16u : 0u);
    // (item 1 again, afternoon) 32 pdz_pt_gilded_both_Tue15Dec: an OFF switch, not in the preset (no gate on it yet)
    return (REXCVAR_GET(pdz_pt_water_fog_once_Wed16Dec) ? 65536u : 0u) | (REXCVAR_GET(pdz_pt_lantern_body_Tue15Dec) ? 2048u : 0u) | (FlickerAfterRrOn() ? 512u : 0u) | (GildedMaterialOn() ? 1u : 0u) | (REXCVAR_GET(pdz_pt_gilded_both_Tue15Dec) || TuePreset(kTueGilded) ? 32u | (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_gilded_both_min_Tue15Dec), 0, 15)) << 12) : 0u) | (HighlightShadowOn() ? 2u : 0u) | lamp_bits | shine_bits | (ExposureRareLampsOn() ? 1024u : 0u);
  }
  // (item 8) 1024 pdz_pt_exposure_rare_lamps_Tue15Dec: the exposure meter counts a point by the share of Rare's light there that
  // comes from a light source (kPfMeter). 2048 is reserved for item 8 and unused.
  bool ExposureRareLampsOn() { return FullOn() && REXCVAR_GET(pdz_pt_exposure_rare_lamps_Tue15Dec); }
  // (item 2) Rare's unshadowed highlight amount x the share made by light that arrives; tue.y the least amount worth a ray
  bool HighlightShadowOn() { return FullOn() && (REXCVAR_GET(pdz_pt_highlight_shadow_Tue15Dec) || TuePreset(kTueHighlight)); }
  float TueY() { return float(REXCVAR_GET(pdz_pt_highlight_shadow_min_Tue15Dec)); }
  float TueZ() { return float(REXCVAR_GET(pdz_pt_highlight_shadow_test_Tue15Dec)); } // (testing: the highlight rule's parts)
  float TueW() { return float(REXCVAR_GET(pdz_pt_laser_after_rr_test_Tue15Dec)); } // (item 3c, testing: 1 beams out and not drawn, 2 the drawn line in green over Rare's)
  bool LaserAfterRrOn() { return FullOn() && (REXCVAR_GET(pdz_pt_laser_after_rr_Tue15Dec) || TuePreset(kTueLaser)); } // (Tue 15 Dec day, item 3c: tue.x bit 16; proven at mark 150, in the preset)
  bool WaterPaintedRippleOn(uint64_t ps_hash) { return WaterPaintedAt(ps_hash) >= kPtWaterOneRippleFrom ? REXCVAR_GET(pdz_pt_water_one_ripple_Tue22Dec) == 2 : WaterPaintedAt(ps_hash) >= 2 && REXCVAR_GET(pdz_pt_water_painted_ripple_Sun20Dec); } // (the Temple's pool, 0 and 1, stays as the owner likes it; Tue 22 Dec: one-ripple water by its own switch)
  bool WaterRippleRareOn() { return FullOn() && (REXCVAR_GET(pdz_pt_water_ripple_rare_Mon14Dec) || (RareFirstOn() && Recommended("pdz_pt_water_ripple_rare_Mon14Dec"))); } // (Mon 14 Dec night: the one water rule; in the Rare-first preset)
  bool SoftWholeOn() { return FullOn() && REXCVAR_GET(pdz_pt_soft_whole_Sun13Dec); } // (Sun 13 Dec overnight, Fix 7: OFF until proven)
  bool CoatGloss2On() { return FullOn() && REXCVAR_GET(pdz_pt_coat_gloss2_Sun13Dec); } // (Sun 13 Dec overnight, Fix 2: OFF, not proven at the tile wall)
  bool CoatGlossOn() { return CoatPaintOn() && (REXCVAR_GET(pdz_pt_coat_gloss_Sat12Dec) || Recommended("pdz_pt_coat_gloss_Sat12Dec")); }
  uint32_t PolishBits()
  {
    std::string m = REXCVAR_GET(pdz_pt_polish_Thu10Dec);
    // (p42: in the preset as "rare", Track B handover) the compiled-in "off" reads as "rare" while the preset holds it; "off" set in
    // the game or a settings file is honoured
    if (m == "off" && rex::cvar::GetFlagSource("pdz_pt_polish_Thu10Dec") == rex::cvar::Source::kDefault && Recommended("pdz_pt_polish_Thu10Dec"))
    {
      m = "rare";
    }
    if (!FullOn() || (m != "rare" && m != "real"))
    {
      return 0u;
    }
    const uint32_t t = uint32_t(std::clamp(REXCVAR_GET(pdz_pt_polish_from_Thu10Dec) * 100.0 + 0.5, 1.0, 127.0));
    // (Fri 11 Dec, TRACK B, pdz_pt_polish_all_Fri11Dec: rf2.z value 8192) the character table's pieces too
    return 8u | (m == "real" ? 16u : 0u) | (t << 5) | (REXCVAR_GET(pdz_pt_polish_all_Fri11Dec) ? 8192u : 0u) |
           (REXCVAR_GET(pdz_pt_polish_rare_soft_Fri11Dec) ? 16384u : 0u) | // (rf2.z value 16384: Rare's softness kept)
           (m == "rare" && CoatPaintOn() ? 65536u : 0u) | (m == "rare" && RarePictureOn() ? 131072u : 0u) |
           (m == "rare" && CoatGlossOn() ? 262144u | (uint32_t(std::clamp(REXCVAR_GET(pdz_pt_coat_gloss_test_Sat12Dec), 0, 3)) << 19) : 0u) |
           // (Sun 13 Dec, pdz_pt_coat_mirror_Sun13Dec: rf2.z values 2097152 (on) and 4194304 (the pixel's own exponent too))
           (m == "rare" && CoatGlossOn() && FullOn() && REXCVAR_GET(pdz_pt_coat_mirror_Sun13Dec) > 0
                ? 2097152u | (REXCVAR_GET(pdz_pt_coat_mirror_Sun13Dec) >= 2 ? 4194304u : 0u)
                : 0u) |
           (m == "rare" && CoatGlossOn() && CoatGloss2On() ? 8388608u : 0u); // (Sun 13 Dec overnight, Fix 2: rf2.z value 8388608)
  }
  bool CharCoatPhysical() { return FullOn() && chars::CoatMode() == 1; } // (Wed 9 Dec, TRACK B)
  bool LeafThroughOn() { return FullOn() && REXCVAR_GET(pdz_pt_leaf_through_Wed09Dec); } // (p40: OUT of the preset again, Thu 10 Dec 11:45: the jungle +5-10 % with it, already 1.5-1.75x Rare's; l9split_Thu10Dec)     // (Wed 9 Dec, TRACK B)
  uint32_t ReflPartTest() { return FullOn() ? uint32_t(std::clamp(REXCVAR_GET(pdz_pt_refl_part_test_Tue08Dec), 0, 10)) : 0u; }
  bool EyeRayShortOn() { return FullOn() && (REXCVAR_GET(pdz_pt_eye_ray_short_Tue08Dec) || Recommended("pdz_pt_eye_ray_short_Tue08Dec")); } // (p30: PROVEN by Track B's numbers, in the preset)
  uint32_t CostTest() { return FullOn() ? uint32_t(std::clamp(REXCVAR_GET(pdz_pt_cost_test_Tue08Dec), 0, 127)) : 0u; }
  // (Tue 8 Dec) PROVEN, so with pdz_pt_recommended too: the key normal, 7 light candidates at a reflected point, the effects' boxes
  bool SharcKeyNormalOn() { return FullOn() && (REXCVAR_GET(pdz_pt_sharc_key_normal_Tue08Dec) || Recommended("pdz_pt_sharc_key_normal_Tue08Dec")); }
  // (Fri 11 Dec, TRACK C) TESTING, OFF, not in the preset
  bool SharcDemodOn() { return FullOn() && REXCVAR_GET(pdz_pt_sharc_demod_Fri11Dec); }
  int SharcTest() { return std::clamp(REXCVAR_GET(pdz_pt_sharc_test_Fri11Dec), 0, 9); }
  float SharcScale() { return float(std::clamp(REXCVAR_GET(pdz_pt_sharc_scale_Fri11Dec), 1.0e3, 1.0e7)); }
  bool ReflFxChanceOn() { return FullOn() && REXCVAR_GET(pdz_pt_refl_fx_chance_Tue08Dec); }
  uint32_t ReflLightRis()
  {
    const uint32_t v = uint32_t(std::clamp(REXCVAR_GET(pdz_pt_refl_light_ris_Tue08Dec), 0, 64));
    return !FullOn() ? 0u : v == 0u && Recommended("pdz_pt_refl_light_ris_Tue08Dec") ? 7u : v;
  }
  bool FxBoxesOn() { return FullOn() && (REXCVAR_GET(pdz_pt_fx_boxes_Tue08Dec) || Recommended("pdz_pt_fx_boxes_Tue08Dec")); }
  bool LampNearGridOn() { return FullOn() && REXCVAR_GET(pdz_pt_lamp_near_grid_Tue08Dec); }
  namespace
  {
    std::vector<gobj::Piece> g_glow_static; // (the renderer's thread) this frame's glowing pieces of the static scene
    uint64_t g_glow_static_frame = ~0ull;
    std::vector<gobj::Piece> g_gobj_built; // the pieces the objects' buffer was built from, in geometry order
    D3D12_GPU_VIRTUAL_ADDRESS g_gobj_va = 0;
    bool g_gobj_ready = false, g_gobj_areas = false;
  } // namespace
  const std::vector<gobj::Piece> &GlowStaticPieces(uint64_t &frame)
  {
    frame = g_glow_static_frame;
    return g_glow_static;
  }
  void SetGlowObjectsBuffer(D3D12_GPU_VIRTUAL_ADDRESS va, const std::vector<gobj::Piece> *built, bool ready, bool areas)
  {
    g_gobj_va = va;
    g_gobj_built.clear();
    if (built)
    {
      g_gobj_built = *built;
    }
    g_gobj_ready = va != 0 && ready;
    g_gobj_areas = va != 0 && areas;
  }
  int WaterSourceView() { return FullOn() ? REXCVAR_GET(pdz_pt_water_source_view_Mon07Dec) : 0; }
  uint32_t WaterCountFrames() { return uint32_t(std::clamp(REXCVAR_GET(pdz_pt_water_count_frames_Mon07Dec), 10, 3000)); }
  namespace
  {
    PlanarRows g_planar_kind[3]; // (part 5, testing)
  } // namespace
  PlanarRows PlanarLastOf(int kind)
  {
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    return g_planar_kind[std::clamp(kind, 0, 2)];
  }
  void PlanarNote(NativeDevice &dev, const uint8_t *ps_constants_be, int kind)
  {
    if (!ps_constants_be)
    {
      return;
    }
    PlanarRows r;
    for (int i = 0; i < 4; ++i)
    {
      r.a[i] = LoadBeF(ps_constants_be + 16u * 50u + 4u * i);
      r.b[i] = LoadBeF(ps_constants_be + 16u * 51u + 4u * i);
      r.w[i] = LoadBeF(ps_constants_be + 16u * 53u + 4u * i);
    }
    // (a program that carries the constants unset: nothing to go by)
    if (std::fabs(r.w[0]) + std::fabs(r.w[1]) + std::fabs(r.w[2]) < 1e-6f || std::fabs(r.a[0]) + std::fabs(r.a[1]) + std::fabs(r.a[2]) < 1e-6f)
    {
      return;
    }
    r.frame = dev.frame_index();
    r.have = true;
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    g_planar = r;
    g_planar_kind[std::clamp(kind, 0, 2)] = r;
  }
  PlanarRows PlanarLast()
  {
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    return g_planar;
  }
  namespace
  {
    PlanarView g_planar_view;
  } // namespace
  void PlanarViewNote(NativeDevice &dev, uint32_t record_sequence)
  {
    const uint64_t frame = dev.frame_index();
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    if (g_planar_view.have && g_planar_view.frame == frame)
    {
      return; // (the pass's first draw)
    }
    const ViewMatrix v = ViewMatrixFor(record_sequence);
    if (v.have)
    {
      g_planar_view.view = v;
      g_planar_view.frame = frame;
      g_planar_view.have = true;
    }
  }
  PlanarView PlanarViewLast()
  {
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    return g_planar_view;
  }
  namespace
  {
    KeySet g_planar_keys;
    // (Sat 5 Dec) what Rare's own program gives a water surface (for a ray that meets it)
    struct Water
    {
      uint8_t kind = 0, rise = 0, vertex_alpha = 0;
      float colour[4] = {};
      float weight[3] = {};
      uint8_t fetch[shadow::dev::kFetchConstantBytes];
    };
    KeyMap<Water> g_water; // (under g_planar_mutex)
    const WaterProgram *FindWater(uint64_t ps_hash)
    {
      if (WaterPaintedSlot(ps_hash) >= 0) // (Wed 16 Dec, B6)
      {
        return WaterPaintedOn() ? &kPtWaterPainted[WaterPaintedAt(ps_hash)] : nullptr;
      }
      const auto *b = std::begin(kPtWater), *e = std::end(kPtWater);
      const auto *it = std::lower_bound(b, e, ps_hash, [](const WaterProgram &p, uint64_t v) { return p.hash < v; });
      // (Sun 6 Dec) a program whose see-through amount is also per vertex: only with that value (else: as before, not read)
      return it != e && it->hash == ps_hash && (it->vertex_alpha == 0 || REXCVAR_GET(pdz_pt_water_vertex_alpha_Sun06Dec)) ? it : nullptr;
    }
  } // namespace
  int WaterVertexAlpha(uint64_t ps_hash)
  {
    const WaterProgram *p = FindWater(ps_hash);
    return p && p->vertex_alpha != 0 ? int(p->vertex_alpha) - 1 : -1;
  }
  int WaterUv(uint64_t ps_hash)
  {
    const WaterProgram *p = FindWater(ps_hash);
    return p && p->kind == 1 ? int(p->uv) : 0;
  }
  void NoteWater(uint64_t geometry_key, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be)
  {
    const WaterProgram *p = FindWater(ps_hash);
    if (LogOn())
    {
      // (testing) each of Rare's water programs met, once: read or not
      static std::mutex log_mutex;
      static std::unordered_set<uint64_t> logged;
      std::lock_guard<std::mutex> llock(log_mutex);
      if (logged.size() < 64 && logged.insert(ps_hash).second)
      {
        REXLOG_INFO("pdz_pt: water program {:016X}: {}", ps_hash,
                    p ? (p->kind == 0 ? "read (a constant colour)" : "read (a colour texture)") : "not read (its alpha is formed another way)");
      }
    }
    if (!p || !ps_constants_be)
    {
      // (a surface now drawn by a program that is not read keeps nothing of an earlier one)
      std::lock_guard<QuickMutex> lock(g_planar_mutex);
      g_water.erase(geometry_key);
      return;
    }
    Water w;
    w.kind = p->kind;
    w.rise = p->rise;
    w.vertex_alpha = p->vertex_alpha;
    for (int i = 0; i < 3; ++i)
    {
      w.weight[i] = std::clamp(LoadBeF(ps_constants_be + 16u * p->weight + 4u * i), 0.0f, 4.0f);
    }
    if (p->kind == 0)
    {
      for (int i = 0; i < 4; ++i)
      {
        w.colour[i] = std::clamp(LoadBeF(ps_constants_be + 16u * p->colour + 4u * i), 0.0f, 4.0f);
      }
    }
    else
    {
      std::memcpy(w.fetch, r.fetch_be + uint32_t(p->colour) * shadow::dev::kFetchConstantBytes, sizeof(w.fetch));
    }
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    g_water[geometry_key] = w;
  }
  namespace
  {
    struct GlowCard
    {
      uint8_t fetch[shadow::dev::kFetchConstantBytes] = {};
    };
    KeyMap<GlowCard> g_cards;
  } // namespace
  bool GlowCardsOn()
  {
    static const bool on = REXCVAR_GET(pdz_pt_full_glow_cards_Thu03Dec);
    return on && FullOn();
  }
  void NoteGlowCard(uint64_t geometry_key, const shadow::DrawRecord &r, uint64_t ps_hash, uint32_t blend, uint32_t vertices, bool taken)
  {
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    static std::unordered_set<uint64_t> seen;
    static uint32_t logged = 0;
    if (taken)
    {
      GlowCard c;
      std::memcpy(c.fetch, r.fetch_be, sizeof(c.fetch)); // the pixel program's texture 0
      g_cards[geometry_key] = c;
    }
    if (LogOn() && logged < 120 && seen.insert(geometry_key ^ (taken ? 1u : 0u)).second)
    {
      ++logged;
      REXLOG_INFO("pdz_pt_full glow card: {} caller {:08X} ps {:016X} blend {:08X} marks {:04X} object {:08X} vertices {}",
                  taken ? "taken" : "seen, not taken (one of Rare's model objects, or no room this frame)", r.caller, ps_hash, blend, r.reserved, r.pt_info, vertices);
    }
  }
  namespace
  {
    struct GlassPane
    {
      uint8_t alpha[shadow::dev::kFetchConstantBytes], normal[shadow::dev::kFetchConstantBytes], mask[shadow::dev::kFetchConstantBytes];
      bool has_normal = false, has_mask = false;
      bool hidden = false; // (Mon 7 Dec, TRACK B) a piece of Jo's hidden third-person body or of the gun in its hands
      bool gun = false;    // (Tue 15 Dec night, 3.1) the glass of the visible first-person gun, locked to the camera
      float weight[3] = {1.0f, 1.0f, 1.0f};
    };
    KeyMap<GlassPane> g_glass; // (under g_planar_mutex)
    std::atomic<uint64_t> g_glass_frame{0};
    const GlassProgram *FindGlass(uint64_t ps_hash)
    {
      if (WaterNotGlass(ps_hash)) // (Sun 20 Dec, C1)
      {
        return nullptr;
      }
      const auto *b = std::begin(kPtGlass), *e = std::end(kPtGlass);
      const auto *it = std::lower_bound(b, e, ps_hash, [](const GlassProgram &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == ps_hash ? it : nullptr;
    }
    bool GlassOn()
    {
      return FullOn() && REXCVAR_GET(pdz_pt_full_glass_Fri04Dec) && REXCVAR_GET(pdz_pt_full_reflections_Thu03Dec) && !GlassRareOn();
    }
  } // namespace
  // (Wed 16 Dec, B5) see-through programs of Rare's without a painted reflection (work_B567_Wed16Dec/pane_table.py, from the
  // translated programs; Thu 17 Dec: all of Rare's programs of that shape, not only those the 14 Dec censuses met): the opacity map's slot and its coordinate's interpolator. Such a draw is a pane
  // only when Rare's list of breakable panes names its part (the record's census word, bit 8: transparency_water.cpp)
  namespace
  {
    struct PaneProgram
    {
      uint64_t hash;
      uint8_t alpha_slot, uv;
    };
    constexpr PaneProgram kPtPane[] = {
        {0x00a4675ec11d4fb6ull, 0, 4},
        {0x04124beac9dd7578ull, 1, 4},
        {0x048333241bc2b06eull, 1, 4},
        {0x0570e8c04ee3b1f4ull, 0, 4},
        {0x05bda5c660093b2aull, 0, 4},
        {0x077851bb666f8160ull, 0, 4},
        {0x0f3c02b8505270f2ull, 0, 4},
        {0x107dcda22fba10c3ull, 0, 4},
        {0x1194ce98f20d353cull, 2, 5},
        {0x13bffa0357fb8039ull, 2, 5},
        {0x14f2141934820d37ull, 0, 4},
        {0x197f08be180ee1c9ull, 0, 4},
        {0x19842ac90418a498ull, 1, 4},
        {0x19e2240cf6bc5ad5ull, 0, 4},
        {0x1be9fa9a7eb62770ull, 0, 4},
        {0x1c9c466b5144b4afull, 0, 4},
        {0x1ccbc96f72c57f58ull, 0, 4},
        {0x21e9698a494a061eull, 1, 5},
        {0x22e7a3aee246add4ull, 0, 4},
        {0x231749e6296ca214ull, 0, 4},
        {0x234d1116eaa49822ull, 1, 4},
        {0x2353e438c14e77cdull, 1, 4},
        {0x23d486cb18eae08aull, 0, 4},
        {0x23e6706ab052d3e2ull, 1, 4},
        {0x23e75b6c5884d86eull, 1, 4},
        {0x26145546fa2ebed6ull, 0, 4},
        {0x27bbb2935fe2e26bull, 0, 4},
        {0x28915770c8607e20ull, 1, 4},
        {0x290b515b0f9fb285ull, 0, 4},
        {0x2c5bee8cf1803096ull, 0, 4},
        {0x2cdb496ebe8e723bull, 0, 4},
        {0x2edba747b00c061full, 0, 4},
        {0x2ffaebff1f5c5e96ull, 0, 4},
        {0x31ffd1ab8feb9c10ull, 1, 5},
        {0x3470f820e6e73e6cull, 0, 4},
        {0x35f976f5f8dc0c4full, 0, 4},
        {0x3944b323d5cead1dull, 2, 5},
        {0x3be7bfa52b2bdaebull, 0, 4},
        {0x3c68069fd0aaf81aull, 0, 4},
        {0x3cc999b7454aa87dull, 1, 4},
        {0x3d12ea2fc2e6701aull, 1, 4},
        {0x3e029aa23d1f4e56ull, 0, 4},
        {0x3f1ff5706118a3e4ull, 0, 4},
        {0x447b56122974e258ull, 2, 4},
        {0x4740687e24dd2673ull, 0, 4},
        {0x4e1144e38020d7d3ull, 0, 4},
        {0x508e6731ac11c4dcull, 0, 4},
        {0x50b57673d1062145ull, 1, 4},
        {0x512de073cd2b619full, 1, 5},
        {0x51309cd754372beaull, 1, 4},
        {0x560ce201682f26ccull, 0, 4},
        {0x57575102886f7a02ull, 1, 4},
        {0x5816309187115645ull, 1, 5},
        {0x592ab36cae9a577eull, 1, 4},
        {0x59ca3e4b8204eaf0ull, 1, 4},
        {0x5d135be537d85051ull, 0, 4},
        {0x5d327e42223c21f8ull, 2, 5},
        {0x5d9b869fd76f2e58ull, 0, 4},
        {0x60db8929dafb17b7ull, 1, 4},
        {0x622b25ec6f7844beull, 0, 4},
        {0x6318bc4191db5532ull, 0, 4},
        {0x64dcc30937360c47ull, 0, 4},
        {0x692e1ca530bd643full, 0, 4},
        {0x6fe3a09e5512e04dull, 0, 4},
        {0x7200fb6f53cf6c48ull, 0, 4},
        {0x72398e7c1a2c7fcaull, 0, 4},
        {0x73c07b877ec5d16full, 1, 5},
        {0x7402b348f07f0060ull, 0, 4},
        {0x74929a742d311c8aull, 1, 5},
        {0x7661493f2439f7ecull, 1, 4},
        {0x76f5fb1897443d23ull, 0, 4},
        {0x7a1c4c9366994817ull, 0, 4},
        {0x7c75887b84ab5b25ull, 0, 4},
        {0x817614d843481392ull, 2, 5},
        {0x81f3e862032c4564ull, 1, 4},
        {0x84679d113ca022a5ull, 1, 5},
        {0x88e1bc5edd7259e7ull, 0, 4},
        {0x8cb0efe4f5dbb81cull, 0, 4},
        {0x8e15b88e9e61371full, 0, 4},
        {0x8e6834c840e648b1ull, 0, 4},
        {0x8f076b0946eaf6d6ull, 0, 4},
        {0x8f8983938f3ce892ull, 0, 4},
        {0x918d680f497aa9afull, 0, 4},
        {0x925dd3e6bbf26c42ull, 0, 4},
        {0x949459de24cfb279ull, 1, 5},
        {0x95e7514aec6b1ce3ull, 0, 4},
        {0x96c503b872d002d1ull, 0, 4},
        {0x983b32657665b6b1ull, 3, 6},
        {0x9acbd93a8537c08cull, 1, 4},
        {0x9ed689a6b1fa5949ull, 1, 4},
        {0x9eee4ca0157a29fcull, 0, 4},
        {0x9f637936319d5d61ull, 0, 4},
        {0x9fd6aa8aeb26b6dcull, 0, 4},
        {0xa043516f8b83d2f7ull, 1, 4},
        {0xa15f2a1afb986a43ull, 1, 4},
        {0xa402f12dfe75919eull, 0, 4},
        {0xa5f250889cea2103ull, 0, 4},
        {0xa81723f3aad19a20ull, 0, 4},
        {0xa9192704fa9d0b59ull, 1, 5},
        {0xa957bbee727b3ef1ull, 0, 4},
        {0xab07e792c1bbb561ull, 0, 4},
        {0xab642271847bc4bfull, 0, 4},
        {0xafca04d7a30d7c78ull, 0, 4},
        {0xafdc834ab8e66b9dull, 0, 4},
        {0xb209c5a5bd4e5825ull, 0, 4},
        {0xb23b55cd1494ca02ull, 2, 5},
        {0xb43b1f2b9d24e70bull, 0, 4},
        {0xb5c44a4bb8b1b0a3ull, 0, 4},
        {0xb7a34073b3f252feull, 0, 4},
        {0xbcb35a2c51d445fbull, 0, 4},
        {0xbd50ea7fc9857982ull, 0, 4},
        {0xbf442ece99c9e868ull, 0, 4},
        {0xc057423da5f156eaull, 0, 4},
        {0xc1b9061a7d7dddd4ull, 0, 4},
        {0xc3564b6c66d01941ull, 1, 5},
        {0xc408f8423ad016a7ull, 1, 4},
        {0xc41df9aaf437f422ull, 0, 4},
        {0xc5aa60eb03ed9ccaull, 1, 4},
        {0xc73a13f6ca25fc8dull, 0, 4},
        {0xc75789971eb851aaull, 0, 4},
        {0xc78ea313d6dae863ull, 1, 5},
        {0xc9b6f9ef5ecf0fd2ull, 0, 4},
        {0xc9d88d714d61dbe3ull, 0, 4},
        {0xca15fcf233da5259ull, 1, 4},
        {0xcae9b26654db8a2aull, 1, 4},
        {0xcc30e620825d3610ull, 0, 4},
        {0xcf57e1a821b7e937ull, 0, 4},
        {0xd49d17cd9d754ae8ull, 1, 5},
        {0xd5c0f1face8c5784ull, 2, 5},
        {0xd64ea29a8c4862e6ull, 0, 4},
        {0xd69ac83ccd0d592eull, 2, 5},
        {0xd8b6923295364fcbull, 0, 4},
        {0xd9ad0355a0e9e1fdull, 0, 4},
        {0xdb2dea45ff663053ull, 0, 4},
        {0xdb710f3042bc73ebull, 1, 4},
        {0xdd89abebd1019593ull, 0, 4},
        {0xe05fa19640fe5bc9ull, 0, 4},
        {0xe0941ee40b9f46e9ull, 0, 4},
        {0xe26aeb55242ccf89ull, 0, 4},
        {0xe6c40898c6734d28ull, 0, 4},
        {0xe6c5eeccfa41b57bull, 1, 4},
        {0xe7864887fa82c335ull, 2, 4},
        {0xe92a312ec5a9bf12ull, 0, 4},
        {0xe99a89151d72c8d4ull, 0, 4},
        {0xeaeae976ef297bf9ull, 1, 5},
        {0xed152d1ecaca4345ull, 1, 5},
        {0xed93d1f22d2126abull, 0, 4},
        {0xf0a1250da12abdd0ull, 1, 4},
        {0xf1a0d91864abc376ull, 0, 4},
        {0xf22f7aa48543bd4eull, 0, 4},
        {0xf5ddc2218e52663dull, 1, 4},
        {0xf8dbd4b7d02b0ac0ull, 0, 4},
        {0xfdd88a8e44d444d0ull, 2, 5},
        {0xff73e32335fb0de9ull, 1, 4},
    };
    const PaneProgram *FindPane(uint64_t ps_hash)
    {
      if (WaterPaintedAt(ps_hash) >= kPtWaterOneRippleFrom) // (Tue 22 Dec, E3) drawn as water now: no pane
      {
        return nullptr;
      }
      const auto *b = std::begin(kPtPane), *e = std::end(kPtPane);
      const auto *it = std::lower_bound(b, e, ps_hash, [](const PaneProgram &p, uint64_t v) { return p.hash < v; });
      return it != e && it->hash == ps_hash ? it : nullptr;
    }
    bool PaneListed(uint64_t ps_hash)
    {
      thread_local std::string t_text;
      thread_local std::vector<uint64_t> t_list;
      const std::string now = REXCVAR_GET(pdz_pt_glass_programs_Wed16Dec);
      if (now != t_text)
      {
        t_text = now;
        t_list.clear();
        for (const char *p = now.c_str(); *p;)
        {
          char *end = nullptr;
          const uint64_t v = std::strtoull(p, &end, 16);
          if (end == p)
          {
            ++p;
            continue;
          }
          t_list.push_back(v);
          p = end;
        }
      }
      return std::find(t_list.begin(), t_list.end(), ps_hash) != t_list.end();
    }
  } // namespace
  bool AnyPane(const uint64_t *keys, size_t count)
  {
    {
      std::lock_guard<QuickMutex> lock(g_planar_mutex);
      if (!g_glass.empty())
      {
        for (size_t i = 0; i < count; ++i)
        {
          if (keys[i] && g_glass.find(keys[i]) != g_glass.end())
          {
            return true;
          }
        }
      }
    }
    std::lock_guard<QuickMutex> lock(g_cutout_mutex);
    if (!g_pane_cuts.empty())
    {
      for (size_t i = 0; i < count; ++i)
      {
        if (keys[i] && g_pane_cuts.count(keys[i]) != 0)
        {
          return true;
        }
      }
    }
    return false;
  }
  bool GlassPanesWanted() { return FullOn() && (REXCVAR_GET(pdz_pt_glass_breakable_Wed16Dec) || LogOn()); }
  int PaneUv(uint64_t ps_hash, uint32_t census, uint32_t blend)
  {
    const int uv = GlassUv(ps_hash);
    if (uv >= 0 || blend == 0x00010001u || !GlassOn())
    {
      return uv;
    }
    const PaneProgram *p = FindPane(ps_hash);
    const bool named = (census & 9u) == 9u; // (the level's own model, a breakable pane's part)
    if (named && LogOn())
    {
      static std::mutex s_m;
      static std::vector<uint64_t> s_said;
      std::lock_guard<std::mutex> l(s_m);
      if (s_said.size() < 64 && std::find(s_said.begin(), s_said.end(), ps_hash) == s_said.end())
      {
        s_said.push_back(ps_hash);
        REXLOG_INFO("pdz_pt_glass_breakable: one of Rare's breakable panes is drawn by program {:016X} (blend {:08X}): {}", ps_hash, blend,
                    !p ? "NOT in the pane table, left as it is" : REXCVAR_GET(pdz_pt_glass_breakable_Wed16Dec) ? "taken as glass" : "known, switch off");
      }
    }
    return p && ((named && REXCVAR_GET(pdz_pt_glass_breakable_Wed16Dec)) || PaneListed(ps_hash)) ? int(p->uv) : -1;
  }
  int GlassUv(uint64_t ps_hash)
  {
    const GlassProgram *p = GlassOn() ? FindGlass(ps_hash) : nullptr;
    return p ? int(p->uv) : -1;
  }
  // (Wed 23 Dec, the fixes job, item 3: pdz_pt_round_windows_Wed23Dec) one of the Mansion's listed glass pieces: Rare's own draw
  // stays (his painted reflection bound), it is no pane of the traced glass pass. The switch, the list and the level are read
  // once a frame; a draw of another level or of a program that is no glass costs two compares
  bool RoundWindowPane(const shadow::DrawRecord &r, uint64_t ps_hash)
  {
    thread_local uint64_t t_frame = ~0ull;
    thread_local bool t_on = false;
    thread_local std::string t_text = "\x01";
    thread_local std::vector<uint64_t> t_keys;
    NativeDevice *dev = NativeDevice::Existing();
    if (const uint64_t f = dev ? dev->frame_index() : 0; f != t_frame)
    {
      t_frame = f;
      t_on = FullOn() && REXCVAR_GET(pdz_pt_round_windows_Wed23Dec);
      if (t_on)
      {
        if (const std::string now = REXCVAR_GET(pdz_pt_round_window_pieces_Wed23Dec); now != t_text)
        {
          t_text = now;
          t_keys.clear();
          for (const char *p = now.c_str(); *p;)
          {
            char *end = nullptr;
            const uint64_t v = std::strtoull(p, &end, 16);
            if (end == p)
            {
              ++p;
              continue;
            }
            t_keys.push_back(v);
            p = end;
          }
        }
        t_on = !t_keys.empty() && data::ActiveLevel() == "mansion";
      }
    }
    if (!t_on || (!FindGlass(ps_hash) && !FindPane(ps_hash)))
    {
      return false;
    }
    return std::find(t_keys.begin(), t_keys.end(), GeometryKey(r)) != t_keys.end();
  }
  void GlassPieceLog(const shadow::DrawRecord &r, uint64_t ps_hash, uint64_t pane_key, uint32_t triangles, bool rare)
  {
    if (!REXCVAR_GET(pdz_pt_glass_piece_log_Wed23Dec))
    {
      return;
    }
    if (triangles < 2)
    {
      return; // (Rare's one-triangle see-through draws: hundreds of keys, never a window)
    }
    static std::mutex s_m;
    static std::unordered_set<uint64_t> s_said;
    const uint64_t raw = GeometryKey(r);
    std::lock_guard<std::mutex> l(s_m);
    if (s_said.size() < 300 && s_said.insert(raw ^ (uint64_t(r.pt_info & 0xFFFu) << 52)).second)
    {
      REXLOG_INFO("pdz_pt_glass_piece: piece {:016X} (pane key {:016X}) of program {:016X}, object word {:08X}, {} triangles: {}", raw, pane_key, ps_hash,
                  r.pt_info, triangles, rare ? "left to Rare's own drawing (pdz_pt_round_windows_Wed23Dec)" : "a pane of the traced glass pass");
    }
  }
  int GlassEnvSlotOff(uint64_t ps_hash)
  {
    const GlassProgram *p = GlassOn() ? FindGlass(ps_hash) : nullptr;
    NativeDevice *dev = NativeDevice::Existing();
    return p && dev && dev->frame_index() - g_glass_frame.load(std::memory_order_relaxed) <= 1 ? int(p->env_slot) : -1;
  }
  void GlassTraced(uint64_t frame) { g_glass_frame.store(frame, std::memory_order_relaxed); }
  void NoteGlass(uint64_t geometry_key, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be, bool hidden, bool gun)
  {
    const GlassProgram *p = FindGlass(ps_hash);
    GlassProgram own{};
    if (!p)
    {
      // (Wed 16 Dec, B5) a breakable pane without a painted reflection: no weight of Rare's, glass's own reflectance alone
      const PaneProgram *pane = FindPane(ps_hash);
      if (!pane)
      {
        return;
      }
      own = GlassProgram{ps_hash, 255, 2, 255, pane->alpha_slot, 255, pane->uv};
      p = &own;
    }
    GlassPane q;
    if (p == &own)
    {
      q.weight[0] = q.weight[1] = q.weight[2] = 0.0f;
    }
    q.hidden = hidden;
    q.gun = gun;
    std::memcpy(q.alpha, r.fetch_be + uint32_t(p->alpha_slot) * shadow::dev::kFetchConstantBytes, sizeof(q.alpha));
    if (p->normal_slot != 255)
    {
      q.has_normal = true;
      std::memcpy(q.normal, r.fetch_be + uint32_t(p->normal_slot) * shadow::dev::kFetchConstantBytes, sizeof(q.normal));
    }
    if (p->kind == 1)
    {
      q.has_mask = true;
      std::memcpy(q.mask, r.fetch_be + uint32_t(p->idx) * shadow::dev::kFetchConstantBytes, sizeof(q.mask));
    }
    else if (p->kind == 0 && ps_constants_be)
    {
      for (int i = 0; i < 3; ++i)
      {
        q.weight[i] = std::clamp(LoadBeF(ps_constants_be + 16u * p->idx + 4u * i), 0.0f, 4.0f);
      }
    }
    if (LogOn())
    {
      // (Wed 9 Dec 11:40, TRACK B, testing: the Mansion's cases blank in view 30) each glass program's pane once: what it carries
      static std::vector<uint64_t> s_noted;
      static std::mutex s_m;
      std::lock_guard<std::mutex> l(s_m);
      if (s_noted.size() < 64 && std::find(s_noted.begin(), s_noted.end(), ps_hash) == s_noted.end())
      {
        s_noted.push_back(ps_hash);
        REXLOG_INFO("pdz_pt_full: glass pane noted: program {:016X} piece {:016X} kind {} weight {:.3f} {:.3f} {:.3f} (constant c{}), mask {}, normal {}, "
                    "hidden {}", ps_hash, geometry_key, int(p->kind), q.weight[0], q.weight[1], q.weight[2], int(p->idx), q.has_mask, q.has_normal, hidden);
      }
    }
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    g_glass[geometry_key] = q;
  }
  void NotePlanarSurface(uint64_t geometry_key)
  {
    std::lock_guard<QuickMutex> lock(g_planar_mutex);
    g_planar_keys.insert(geometry_key);
  }
  int PlanarDebug() { return REXCVAR_GET(pdz_pt_full_planar_debug_Thu03Dec); }
  uint32_t PlanarSize() { return uint32_t(std::clamp(REXCVAR_GET(pdz_pt_full_planar_size_Thu03Dec), 256, 2048)); }
  bool FlashOn() { return FullOn() && REXCVAR_GET(pdz_pt_full_flash_lights_Thu03Dec); }
  uint32_t FlashAge()
  {
    const uint64_t now = g_flash_frame_now.load(std::memory_order_relaxed), lit = g_flash_lit_frame.load(std::memory_order_relaxed);
    return lit == 0 || now < lit ? 1000u : uint32_t(std::min<uint64_t>(now - lit, 1000));
  }
  void FlashQuads(NativeDevice &dev, const uint8_t *base, const uint8_t *dev_ptr, const shadow::DrawRecord &r, uint64_t vs_hash,
                  uint32_t blend, uint32_t data, uint32_t stride, uint32_t vertex_count)
  {
    if (LogOn() && g_flame_size.want.load(std::memory_order_relaxed))
    {
      // (Wed 16 Dec, testing: the lantern flame is not among the sprites) each kind of particle batch once
      static std::mutex s_m;
      static std::vector<uint64_t> s_kinds;
      const uint64_t id = vs_hash ^ (uint64_t(blend) << 13) ^ stride ^ XXH3_64bits(r.fetch_be, shadow::dev::kFetchConstantBytes);
      std::lock_guard<std::mutex> l(s_m);
      if (s_kinds.size() < 48 && std::find(s_kinds.begin(), s_kinds.end(), id) == s_kinds.end())
      {
        s_kinds.push_back(id);
        REXLOG_INFO("pdz_pt_lantern_flame_size: particle batch: vertex program {:016X} blend {:08X} stride {} vertices {} data {} | place scale {:.5f} colour scale {:.5f} "
                    "brightness {:.3f}", vs_hash, blend, stride, vertex_count, data != 0, dev_ptr ? LoadBeF(dev_ptr + shadow::dev::kVsAluConstants + 16u * 6u + 8u) : -1.0f,
                    dev_ptr ? LoadBeF(dev_ptr + shadow::dev::kVsAluConstants + 16u * 6u + 12u) : -1.0f, dev_ptr ? LoadBeF(dev_ptr + shadow::dev::kPsAluConstants) : -1.0f);
      }
    }
    // (Wed 16 Dec, B2) Rare's single glowing sprites (the lantern flame is one): vertex = place in the view (3 floats), colour (4), texture
    // place (2); four corners a sprite. Only for the flame's size, while that is measured
    if (g_flame_size.want.load(std::memory_order_relaxed) && base && data && stride == 36 && vertex_count >= 4 && vs_hash == 0x78943E1E1F5F18AEull &&
        ((blend >> 8) & 0x1Fu) == 1u)
    {
      const uint64_t frame = dev.frame_index();
      std::lock_guard<std::mutex> lock(g_flash_mutex);
      if (g_single_frame != frame)
      {
        g_single_last.swap(g_single_now);
        g_single_last_frame = g_single_frame;
        g_single_now.clear();
        g_single_frame = frame;
      }
      FlashQuad q{};
      float c[4][3];
      for (int k = 0; k < 4; ++k)
      {
        for (int i = 0; i < 3; ++i)
        {
          c[k][i] = LoadBeF(base + data + uint32_t(k) * stride + 4u * uint32_t(i));
          q.pos[i] += 0.25f * c[k][i];
        }
      }
      for (int i = 0; i < 3; ++i)
      {
        q.col[i] = std::clamp(LoadBeF(base + data + 12u + 4u * uint32_t(i)), 0.0f, 4.0f);
      }
      const float e1[3] = {c[1][0] - c[0][0], c[1][1] - c[0][1], c[1][2] - c[0][2]}, e2[3] = {c[2][0] - c[0][0], c[2][1] - c[0][1], c[2][2] - c[0][2]};
      const float cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2], cz = e1[0] * e2[1] - e1[1] * e2[0];
      q.area = std::sqrt(cx * cx + cy * cy + cz * cz);
      if (q.area > 4.0f && q.area < 10000.0f && q.col[0] > 0.0f && g_single_now.size() < 1024)
      {
        g_single_now.push_back(q);
      }
      return;
    }
    // Rare's packed particle vertex (see the patch's head); additive = the destination factor is One
    if (!base || !dev_ptr || !data || stride != 24 || vertex_count < 4 || vs_hash != 0xAEE0D65F051B3CB6ull || ((blend >> 8) & 0x1Fu) != 1u)
    {
      return;
    }
    const float ps = LoadBeF(dev_ptr + shadow::dev::kVsAluConstants + 16u * 6u + 8u), cs = LoadBeF(dev_ptr + shadow::dev::kVsAluConstants + 16u * 6u + 12u);
    const float bright = std::clamp(LoadBeF(dev_ptr + shadow::dev::kPsAluConstants), 0.0f, 16.0f);
    if (!(ps > 0.0f) || !(cs > 0.0f) || !(bright > 0.0f))
    {
      return;
    }
    auto s16 = [](const uint8_t *p) { return float(int16_t((uint16_t(p[0]) << 8) | p[1])); };
    const uint64_t frame = dev.frame_index();
    std::lock_guard<std::mutex> lock(g_flash_mutex);
    // The effect's kind: its texture, blending and brightness. A kind that is on screen nearly every frame is ambient
    // (falling snow, dust in a beam: always there, not a flash) and gives no light; a kind that comes and goes does.
    // share: the part of the recent frames (about the last 100) in which the kind was drawn.
    struct Kind
    {
      uint64_t frame = 0;
      float share = 0.0f;
    };
    static std::unordered_map<uint64_t, Kind> kinds;
    const uint32_t bright_bits = uint32_t(bright * 64.0f);
    Kind &kind = kinds[XXH3_64bits(r.fetch_be, shadow::dev::kFetchConstantBytes) ^ (uint64_t(blend) << 32) ^ bright_bits];
    if (kind.frame != frame)
    {
      const uint64_t gap = kind.frame ? frame - kind.frame : 1000;
      kind.share = kind.share * std::pow(0.99f, float(std::min<uint64_t>(gap, 2000))) + 0.01f;
      kind.frame = frame;
    }
    const bool ambient = REXCVAR_GET(pdz_pt_full_flash_new_Fri04Dec) ? g_flash_ambient.contains(XXH3_64bits(r.fetch_be, shadow::dev::kFetchConstantBytes)) : kind.share > 0.8f;
    if (ambient && !REXCVAR_GET(pdz_pt_fires_light_Tue15Dec) && !g_flame_size.want.load(std::memory_order_relaxed))
    {
      return;
    }
    if (g_flash_now_frame != frame)
    {
      g_flash_last.swap(g_flash_now);
      g_flash_last_frame = g_flash_now_frame;
      g_flash_now.clear();
      g_flash_now_frame = frame;
      g_burn_last.swap(g_burn_now);
      g_burn_now.clear();
      g_flame_last.swap(g_flame_now);
      g_flame_now.clear();
    }
    std::vector<FlashQuad> &into = ambient ? g_burn_now : g_flash_now;
    for (uint32_t v = 0; v + 4 <= std::min(vertex_count, 1024u) && (into.size() < (ambient ? 384u : 256u) || g_flame_size.want.load(std::memory_order_relaxed)); v += 4)
    {
      float c[4][3];
      for (int k = 0; k < 4; ++k)
      {
        const uint8_t *p = base + data + (v + k) * stride;
        c[k][0] = s16(p) * ps;
        c[k][1] = s16(p + 2) * ps;
        c[k][2] = s16(p + 4) * ps;
      }
      const uint8_t *p0 = base + data + v * stride;
      const float a = std::clamp(s16(p0 + 14) * cs, 0.0f, 1.0f); // (drawn times alpha; a sprite cannot be brighter than its colour)
      FlashQuad q{};
      q.bright = bright;
      q.batch = vertex_count / 4;
      // (the vertex program: texture coordinate = the third dword's bytes x vs c[8].x; its third part is byte 1)
      q.frame_w = float(int8_t(p0[17])) * LoadBeF(dev_ptr + shadow::dev::kVsAluConstants + 16u * 8u);
      std::memcpy(q.fetch, r.fetch_be, sizeof(q.fetch));
      for (int i = 0; i < 3; ++i)
      {
        q.pos[i] = 0.25f * (c[0][i] + c[1][i] + c[2][i] + c[3][i]);
        q.col[i] = std::clamp(s16(p0 + 8 + 2 * i) * cs, 0.0f, 4.0f) * a * bright;
      }
      const float e1[3] = {c[1][0] - c[0][0], c[1][1] - c[0][1], c[1][2] - c[0][2]}, e2[3] = {c[3][0] - c[0][0], c[3][1] - c[0][1], c[3][2] - c[0][2]};
      const float cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2], cz = e1[0] * e2[1] - e1[1] * e2[0];
      q.area = std::sqrt(cx * cx + cy * cy + cz * cz);
      if (g_flame_size.want.load(std::memory_order_relaxed) && q.area > 4.0f && q.area < 10000.0f && q.col[0] > 0.0f && g_flame_now.size() < 4096)
      {
        g_flame_now.push_back(q);
      }
      // not at the eye itself (an empty slot of the batch is all zero), a real size, some light; a quad behind the
      // camera counts where Rare's batcher sends one
      if (q.pos[0] * q.pos[0] + q.pos[1] * q.pos[1] + q.pos[2] * q.pos[2] < 16.0f || !(q.area > 1.0f) || q.area > 4.0e6f ||
          q.col[0] + q.col[1] + q.col[2] < 0.02f || (ambient && q.area < 100.0f)) // (a fire's sprites are no motes)
      {
        continue;
      }
      // Rare draws a batch under two programs: the same quad once
      bool twice = false;
      for (const FlashQuad &o : into)
      {
        twice = twice || (std::fabs(o.pos[0] - q.pos[0]) + std::fabs(o.pos[1] - q.pos[1]) + std::fabs(o.pos[2] - q.pos[2]) < 0.01f &&
                          std::fabs(o.area - q.area) < 0.01f);
      }
      if (!twice && into.size() < (ambient ? 384u : 256u))
      {
        into.push_back(q);
      }
    }
  }
  // (part 5, Fri 4 Dec) Rare's glowing see-through effects for the reflections. Rare draws a light beam as flat slices turned
  // round the lamp's axis (four corners each, additive), coloured by a 3D noise texture or the lamp's pattern, fading with the
  // distance from the lamp and towards the cone's edge; sparks and flashes are sprites. Their numbers are kept as Rare
  // sent them; the shader (PfEffects) runs the same sums where a reflected ray crosses a quad.
  namespace
  {
    struct FxQuad
    {
      float v[4][3];      // the corners, as a strip (0 1 2, 1 2 3), in the draw's own space
      float col[4];       // colour; w: the pattern's offset (c[4].x)
      float lamp[4];      // the lamp's place; w: 0 noise beam, 1 pattern beam, 2 sprite, 3 smoke
      float fade[4];      // c[2]
      float axis[4];      // the cone's axis; w: the texture's third coordinate
      float map[3][4];    // the texture coordinates from the place (a sprite: the corners' u, v)
      uint8_t fetch[shadow::dev::kFetchConstantBytes];
      bool world;         // the corners are in the world's space, else in the view's
      // (Tue 22 Dec, E2: pdz_pt_refl_fx_mask_Tue22Dec) a sprite's mask: the pixel program's texture 2, its coordinate at three
      // corners, and how much of it counts (Rare's c[0].y; 0 = none)
      uint8_t mask[shadow::dev::kFetchConstantBytes];
      float muv[3][2];
      float mweight;
      float rank;         // (Wed 30 Dec, pdz_pt_all_cones_Wed30Dec) a cone: its lamp's distance from the eye, squared (else 0)
    };
    std::mutex g_fxq_mutex;
    std::vector<FxQuad> g_fxq_now, g_fxq_last;
    uint64_t g_fxq_now_frame = 0, g_fxq_last_frame = 0;
    uint32_t g_fxq_beams = 0; // (Wed 30 Dec) the cones' slices taken this frame
    // (Wed 30 Dec, pdz_pt_all_cones_Wed30Dec) when the main picture's traced tables were last made (ms)
    std::atomic<int64_t> g_all_cones_ms{0};
    int64_t AllConesNowMs()
    {
      return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    // with the switch on the cones may take 640 of the 768 slices and 104 of the 128 groups: the rest stays for sprites and smoke
    constexpr uint32_t kAllConesSlices = 640, kAllConesGroups = 104;
  } // namespace
  // (Wed 30 Dec, pdz_pt_all_cones_Wed30Dec, part 1) is the main picture path traced right now (its tables made in the last half second)
  bool AllConesPicture()
  {
    return REXCVAR_GET(pdz_pt_all_cones_Wed30Dec) && FullOn() && AllConesNowMs() - g_all_cones_ms.load(std::memory_order_relaxed) < 500;
  }
  bool FxQuadsOn() { return FullOn() && REXCVAR_GET(pdz_pt_full_refl_fx_Fri04Dec) && REXCVAR_GET(pdz_pt_full_reflections_Thu03Dec); }
  void FxQuads(NativeDevice &dev, const uint8_t *dev_ptr, const shadow::DrawRecord &r, uint64_t vs_hash, uint64_t ps_hash, uint32_t blend,
               const uint8_t *verts, uint32_t stride, uint32_t vertex_count, uint32_t alpha_func, float alpha_ref)
  {
    const bool noise = ps_hash == 0xD5CE1E708E4A9679ull && vs_hash == 0x504B1286CD3F6E9Dull;
    const bool pattern = ps_hash == 0x8C54972038AE1685ull && vs_hash == 0xAE1ECD16B6B5379Bull;
    // sparks and flashes are added to the picture (destination 1), smoke is blended over it (1 - its opacity)
    const uint32_t onto = (blend >> 8) & 0x1Fu;
    const bool sprites = ps_hash == 0x041B3BEF1C5AACEBull && vs_hash == 0xAEE0D65F051B3CB6ull && (onto == 1u || ((blend & 0x1Fu) == 6u && onto == 7u));
    if (!dev_ptr || !verts || !(noise || pattern ? stride == 12 && vertex_count == 4 : sprites && stride == 24 && vertex_count >= 4))
    {
      return;
    }
    const uint8_t *vc = dev_ptr + shadow::dev::kVsAluConstants, *pc = dev_ptr + shadow::dev::kPsAluConstants;
    auto get = [](const uint8_t *c, uint32_t reg, float *o, int n) {
      for (int i = 0; i < n; ++i)
      {
        o[i] = LoadBeF(c + 16u * reg + 4u * i);
      }
    };
    const uint64_t frame = dev.frame_index();
    std::lock_guard<std::mutex> lock(g_fxq_mutex);
    if (g_fxq_now_frame != frame)
    {
      g_fxq_last.swap(g_fxq_now);
      g_fxq_last_frame = g_fxq_now_frame;
      g_fxq_now.clear();
      g_fxq_now_frame = frame;
      g_fxq_beams = 0;
    }
    FxQuad q{};
    std::memcpy(q.fetch, r.fetch_be, sizeof(q.fetch)); // the pixel program's texture 0
    if (sprites)
    {
      float c0[4];
      get(pc, 0, c0, 4);
      const float ps = LoadBeF(vc + 16u * 6u + 8u), cs = LoadBeF(vc + 16u * 6u + 12u), us = LoadBeF(vc + 16u * 8u);
      if (!(ps > 0.0f) || !(cs > 0.0f) || !(c0[0] > 0.0f))
      {
        return;
      }
      auto s16 = [](const uint8_t *p) { return float(int16_t((uint16_t(p[0]) << 8) | p[1])); };
      for (uint32_t v = 0; v + 4 <= std::min(vertex_count, 1024u) && g_fxq_now.size() < 768; v += 4)
      {
        const uint8_t *p0 = verts + v * stride;
        static const int corner[4] = {0, 1, 3, 2}; // (a list of quads goes round; a strip goes across)
        float size = 0.0f;
        for (int k = 0; k < 4; ++k)
        {
          const uint8_t *p = p0 + corner[k] * stride;
          for (int i = 0; i < 3; ++i)
          {
            q.v[k][i] = s16(p + 2 * i) * ps;
            size = std::max(size, std::fabs(q.v[k][i] - q.v[0][i]));
          }
          // (the vertex program: the third dword's bytes, last byte first, x vs c[8].x)
          if (k < 3)
          {
            q.map[k][0] = float(int8_t(p[19])) * us;
            q.map[k][1] = float(int8_t(p[18])) * us;
            // (Tue 22 Dec, E2) the mask's coordinate: the vertex program's o2.xy = the fourth attribute's two halves x c[6].w
            q.muv[k][0] = s16(p + 20) * cs;
            q.muv[k][1] = s16(p + 22) * cs;
          }
        }
        for (int i = 0; i < 4; ++i)
        {
          q.col[i] = s16(p0 + 8 + 2 * i) * cs;
        }
        const float a = std::clamp(q.col[3], 0.0f, 1.0f);
        q.col[3] = a;
        for (int i = 0; i < 3; ++i)
        {
          q.col[i] = std::clamp(q.col[i], 0.0f, 8.0f) * c0[0];
        }
        q.axis[3] = float(int8_t(p0[17])) * us;
        q.lamp[3] = onto == 1u ? 2.0f : 3.0f;
        q.mweight = std::isfinite(c0[1]) ? std::clamp(c0[1], 0.0f, 1.0f) : 0.0f;
        const float amax = a, cmax = q.col[0] + q.col[1] + q.col[2];
        if (v == 0)
        {
          static std::atomic<uint32_t> s_lines{0}; // (testing) what Rare's test is, the first draws and each new function
          static std::atomic<uint32_t> s_funcs{0};
          const uint32_t fb = 1u << (alpha_func & 15u);
          if (!(s_funcs.fetch_or(fb) & fb) || s_lines.load() < 6u)
          {
            s_lines.fetch_add(1);
            REXLOG_INFO("pdz_pt fx alpha: a draw of Rare's sprite cards: alpha test function {} (0 = off), reference {:.4f}, blend {:08X}, mask weight {:.3f}, colour alpha {:.3f}",
                        alpha_func, alpha_ref, blend, q.mweight, a);
          }
        }
        std::memcpy(q.mask, r.fetch_be + 2u * shadow::dev::kFetchConstantBytes, sizeof(q.mask)); // the pixel program's texture 2
        // (Wed 23 Dec, testing: pdz_test_pt_fx_cards_Wed23Dec) kinds of card left out; and how many of each kind there are
        bool corners_differ = false;
        for (int k = 1; k < 4; ++k)
        {
          corners_differ = corners_differ || std::memcmp(p0 + 8, p0 + corner[k] * stride + 8, 8) != 0;
        }
        const int test = REXCVAR_GET(pdz_test_pt_fx_cards_Wed23Dec);
        const bool out = ((test & 1) && q.mweight < 0.999f) || ((test & 2) && q.mweight >= 0.999f) || ((test & 4) && onto != 1u) || ((test & 8) && onto == 1u) ||
                         ((test & 16) && corners_differ);
        {
          static std::atomic<uint32_t> s_n{0}, s_low{0}, s_blend{0}, s_corner{0}, s_kept{0};
          const bool kept = size > 0.1f && size < 2000.0f && (onto == 1u ? amax * cmax > 0.02f : amax > 0.02f);
          s_low += q.mweight < 0.999f ? 1u : 0u, s_blend += onto != 1u ? 1u : 0u, s_corner += corners_differ ? 1u : 0u, s_kept += kept ? 1u : 0u;
          if (++s_n >= 2048u && LogOn())
          {
            REXLOG_INFO("pdz_pt fx cards: of the last {} sprite cards: {} with a mask weight under 1, {} blended (the rest added), {} whose corners' colours differ, {} "
                        "taken into the traced scene",
                        s_n.load(), s_low.load(), s_blend.load(), s_corner.load(), s_kept.load());
            s_n = 0, s_low = 0, s_blend = 0, s_corner = 0, s_kept = 0;
          }
        }
        if (!out && size > 0.1f && size < 2000.0f && (onto == 1u ? amax * cmax > 0.02f : amax > 0.02f))
        {
          g_fxq_now.push_back(q);
        }
      }
      return;
    }
    if (g_fxq_now.size() >= 768 || (g_fxq_beams >= kAllConesSlices && REXCVAR_GET(pdz_pt_all_cones_Wed30Dec)))
    {
      return;
    }
    float m[3][4], p3[4];
    get(vc, 4, m[0], 4);
    get(vc, 5, m[1], 4);
    get(vc, 6, m[2], 4);
    get(vc, 3, p3, 4);
    // (a pure projection's last row is the depth alone: the corners are then in the view's space)
    q.world = std::fabs(p3[0]) + std::fabs(p3[1]) + std::fabs(p3[3]) > 1e-3f;
    for (int k = 0; k < 4; ++k)
    {
      float v[3];
      for (int i = 0; i < 3; ++i)
      {
        v[i] = LoadBeF(verts + k * stride + 4 * i);
      }
      for (int i = 0; i < 3; ++i)
      {
        q.v[k][i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2] + m[i][3];
        if (!std::isfinite(q.v[k][i]))
        {
          return;
        }
      }
    }
    get(pc, 0, q.col, 3);
    get(pc, 1, q.lamp, 3);
    get(pc, 2, q.fade, 4);
    q.lamp[3] = pattern ? 1.0f : 0.0f;
    if (pattern)
    {
      q.col[3] = LoadBeF(pc + 16u * 4u);
      get(vc, 10, q.map[0], 4);
      get(vc, 11, q.map[1], 4);
      get(vc, 12, q.map[2], 4);
      q.axis[3] = LoadBeF(vc + 16u * 13u + 12u);
    }
    else
    {
      float n[4];
      get(pc, 3, q.axis, 3);
      get(vc, 17, n, 4);
      for (int i = 0; i < 3; ++i)
      {
        q.map[i][i] = n[3];
        q.map[i][3] = n[i];
      }
    }
    static uint32_t s_said = 0;
    if (LogOn() && s_said < 12 && (s_said < 4 || s_said % 4 == 0))
    {
      REXLOG_INFO("pdz_pt_full beam: {} space {}, corners {:.1f} {:.1f} {:.1f} | {:.1f} {:.1f} {:.1f} | {:.1f} {:.1f} {:.1f}, lamp {:.1f} {:.1f} {:.1f}, colour {:.4f} "
                  "{:.4f} {:.4f}, fade {:.5f} {:.3f} {:.3f} {:.3f}, cull {:08X}",
                  pattern ? "pattern" : "noise", q.world ? "world" : "view", q.v[0][0], q.v[0][1], q.v[0][2], q.v[1][0], q.v[1][1], q.v[1][2], q.v[2][0], q.v[2][1],
                  q.v[2][2], q.lamp[0], q.lamp[1], q.lamp[2], q.col[0], q.col[1], q.col[2], q.fade[0], q.fade[1], q.fade[2], q.fade[3], blend);
    }
    s_said += LogOn() ? 1 : 0;
    ++g_fxq_beams;
    g_fxq_now.push_back(q);
  }
  namespace
  {
    // (Wed 30 Dec, pdz_pt_all_cones_Wed30Dec, part 2) Rare draws a lamp's cone only while the lamp is in the main view, so the cone
    // left a mirror the moment its lamp left the screen. A fixed lamp's last drawn slices (they are in the world's space) are
    // remembered under Rare's own light record and go on into the reflections while he does not draw them, as long as that record
    // is still in the level's list of lit lamps and in the same place. Drawn again: the fresh slices replace them. A lamp whose
    // place, axis or pattern differs between two draws is a moving one and is not kept. Slices in the view's space are not kept.
    struct KeptCone
    {
      uint32_t light = 0; // Rare's light record: the lit lamp nearest the cone's point when it was first drawn
      float lamp[3] = {}, light_pos[3] = {}, sig[12] = {};
      std::vector<FxQuad> slices;
      bool moving = false, seen = false;
    };
    std::vector<KeptCone> g_kept_cones; // by the cone's own point
    void KeepCones(std::vector<FxQuad> &quads, const ViewMatrix &now)
    {
      // (no list of lit lamps this frame: nothing is added and nothing forgotten; each lamp is checked against the next list)
      if (!now.lights || now.lights->lights.empty())
      {
        return;
      }
      auto far_apart = [](const float *a, const float *b, float d) {
        return std::fabs(a[0] - b[0]) > d || std::fabs(a[1] - b[1]) > d || std::fabs(a[2] - b[2]) > d;
      };
      std::unordered_map<uint32_t, const lights::Light *> by_id;
      by_id.reserve(now.lights->lights.size());
      for (const lights::Light &l : now.lights->lights)
      {
        by_id[l.id] = &l;
      }
      for (KeptCone &e : g_kept_cones)
      {
        e.seen = false;
      }
      static uint32_t s_calls = 0, s_turned = 0, s_redrawn = 0, s_dropped = 0;
      uint32_t drawn_lamps = 0, drawn_slices = 0, view_space = 0, no_lamp = 0;
      const size_t n0 = quads.size();
      for (size_t i = 0; i < n0;)
      {
        const FxQuad &a = quads[i];
        if (a.lamp[3] > 1.5f)
        {
          ++i;
          continue;
        }
        size_t n = 1;
        while (i + n < n0 && quads[i + n].lamp[3] == a.lamp[3] && quads[i + n].world == a.world && quads[i + n].lamp[0] == a.lamp[0] &&
               quads[i + n].lamp[1] == a.lamp[1] && quads[i + n].lamp[2] == a.lamp[2])
        {
          ++n;
        }
        if (!a.world)
        {
          view_space += uint32_t(n);
          i += n;
          continue;
        }
        ++drawn_lamps;
        drawn_slices += uint32_t(n);
        uint32_t id = 0;
        size_t at = g_kept_cones.size();
        for (size_t e = 0; e < g_kept_cones.size(); ++e)
        {
          if (!far_apart(g_kept_cones[e].lamp, a.lamp, 0.5f))
          {
            at = e;
            id = g_kept_cones[e].light;
            break;
          }
        }
        if (!id)
        {
          float best = 50.0f * 50.0f; // Rare's lit lamp within half a metre of the cone's point
          for (const lights::Light &l : now.lights->lights)
          {
            const float d2 = (l.pos[0] - a.lamp[0]) * (l.pos[0] - a.lamp[0]) + (l.pos[1] - a.lamp[1]) * (l.pos[1] - a.lamp[1]) +
                             (l.pos[2] - a.lamp[2]) * (l.pos[2] - a.lamp[2]);
            if (d2 < best)
            {
              best = d2;
              id = l.id;
            }
          }
        }
        const auto li = by_id.find(id);
        if (!id || li == by_id.end())
        {
          ++no_lamp;
          i += n;
          continue;
        }
        if (at == g_kept_cones.size())
        {
          g_kept_cones.emplace_back();
          g_kept_cones.back().light = id;
        }
        KeptCone &k = g_kept_cones[at];
        float sig[12] = {};
        std::memcpy(sig, a.lamp[3] > 0.5f ? &a.map[0][0] : &a.axis[0], a.lamp[3] > 0.5f ? 48 : 12);
        if (!k.seen)
        {
          if (!k.slices.empty() || k.moving)
          {
            bool moved = false;
            for (int j = 0; j < 12; ++j)
            {
              moved = moved || std::fabs(sig[j] - k.sig[j]) > 1e-3f * std::max(1.0f, std::fabs(sig[j]));
            }
            k.moving = k.moving || moved;
            ++s_redrawn;
            s_turned += !moved && !k.slices.empty() &&
                                (k.slices.size() != n || far_apart(k.slices[0].v[2], a.v[2], 0.5f) || far_apart(k.slices[0].v[3], a.v[3], 0.5f))
                            ? 1u
                            : 0u;
          }
          k.slices.clear();
        }
        std::memcpy(k.lamp, a.lamp, 12);
        std::memcpy(k.sig, sig, sizeof(sig));
        std::memcpy(k.light_pos, li->second->pos, 12);
        if (!k.moving)
        {
          k.slices.insert(k.slices.end(), quads.begin() + i, quads.begin() + i + n);
        }
        k.seen = true;
        i += n;
      }
      uint32_t kept_lamps = 0, kept_slices = 0, moving = 0;
      for (auto it = g_kept_cones.begin(); it != g_kept_cones.end();)
      {
        KeptCone &k = *it;
        const auto li = by_id.find(k.light);
        if (li == by_id.end() || far_apart(li->second->pos, k.light_pos, 1.0f))
        {
          it = g_kept_cones.erase(it); // the lamp went out, was shot out, moved, or the level changed
          ++s_dropped;
          continue;
        }
        moving += k.moving ? 1u : 0u;
        if (!k.seen && !k.moving && !k.slices.empty())
        {
          quads.insert(quads.end(), k.slices.begin(), k.slices.end());
          ++kept_lamps;
          kept_slices += uint32_t(k.slices.size());
        }
        ++it;
      }
      if (++s_calls % 60u == 0u && LogOn())
      {
        REXLOG_INFO("pdz_pt_all_cones: Rare drew {} cones ({} slices; {} more slices in the view's space, {} cones with no lit lamp of his within 50 cm); "
                    "added for the reflections {} cones he did not draw ({} slices); {} lamps remembered, {} of them moving; in the last 60 "
                    "frames {} cones drawn again, {} of those with other slices than before (turned or resized), {} lamps dropped",
                    drawn_lamps, drawn_slices, view_space, no_lamp, kept_lamps, kept_slices, g_kept_cones.size(), moving, s_redrawn, s_turned, s_dropped);
        s_redrawn = s_turned = s_dropped = 0;
      }
    }
    // the last frame's effects behind the lights: one record per space (how many groups, where they start, this view -> that
    // space), the groups (a ball round up to 8 quads), the quads (two records each)
    void FxAppend(std::vector<LightGpu> &lights, std::vector<State::Fetch> &cookie_fetch, uint64_t frame)
    {
      std::vector<FxQuad> quads;
      if (FxQuadsOn())
      {
        std::lock_guard<std::mutex> lock(g_fxq_mutex);
        if (g_fxq_now_frame + 1 == frame)
        {
          quads = g_fxq_now;
        }
        else if (g_fxq_now_frame == frame && g_fxq_last_frame + 1 == frame)
        {
          quads = g_fxq_last;
        }
      }
      const ViewMatrix &now = g_fv.now, &last = g_fv.last;
      if (!now.have || !last.have)
      {
        quads.clear();
      }
      // (Wed 30 Dec, pdz_pt_all_cones_Wed30Dec) the cones Rare does not draw this frame; then every cone's rank, nearest lamp first
      const bool all_cones = REXCVAR_GET(pdz_pt_all_cones_Wed30Dec) && FxQuadsOn() && now.have && last.have;
      if (FullOn())
      {
        g_all_cones_ms.store(AllConesNowMs(), std::memory_order_relaxed);
      }
      if (all_cones)
      {
        KeepCones(quads, now);
        float eye[3];
        for (int k = 0; k < 3; ++k)
        {
          eye[k] = -(now.rot[k] * now.pos[0] + now.rot[3 + k] * now.pos[1] + now.rot[6 + k] * now.pos[2]);
        }
        for (FxQuad &q : quads)
        {
          q.rank = q.world && q.lamp[3] < 1.5f ? (q.lamp[0] - eye[0]) * (q.lamp[0] - eye[0]) + (q.lamp[1] - eye[1]) * (q.lamp[1] - eye[1]) +
                                                     (q.lamp[2] - eye[2]) * (q.lamp[2] - eye[2])
                                               : 0.0f;
        }
      }
      else if (!REXCVAR_GET(pdz_pt_all_cones_Wed30Dec))
      {
        g_kept_cones.clear(); // (path tracing off for a while, the Delete key: remembered, and checked against Rare's lamps when it is on again)
      }
      // sprites lie anywhere in their batch: near ones together
      std::stable_sort(quads.begin(), quads.end(), [](const FxQuad &a, const FxQuad &b) {
        auto cell = [](const FxQuad &q) {
          uint32_t k = 0;
          if (q.lamp[3] > 1.5f)
          {
            for (int bit = 4; bit >= 0; --bit)
            {
              for (int i = 0; i < 3; ++i)
              {
                k = k << 1 | (uint32_t(std::clamp(q.v[0][i] / 400.0f + 16.0f, 0.0f, 31.0f)) >> bit & 1u);
              }
            }
          }
          return k;
        };
        // the world's space before the view's; in each, the smoke first (the shader needs it before what it dims)
        auto order = [](const FxQuad &q) { return (q.world ? 0 : 3) + (q.lamp[3] > 2.5f ? 0 : q.lamp[3] > 1.5f ? 2 : 1); };
        const int sa = order(a), sb = order(b);
        return sa != sb ? sa < sb : a.rank != b.rank ? a.rank < b.rank : cell(a) < cell(b);
      });
      if (all_cones)
      {
        // the cones' share of the limits, nearest lamp first: what is over it goes, whole lamps at a time
        uint32_t slices = 0, cone_groups = 0, in_group = 0;
        size_t lamp_start = 0, first = quads.size(), end = quads.size();
        for (size_t i = 0; i < quads.size(); ++i)
        {
          const FxQuad &q = quads[i];
          if (!(q.world && q.lamp[3] < 1.5f))
          {
            if (first != quads.size())
            {
              end = i;
              break;
            }
            continue;
          }
          const bool new_lamp = first == quads.size() || quads[i - 1].lamp[3] != q.lamp[3] || quads[i - 1].lamp[0] != q.lamp[0] ||
                                quads[i - 1].lamp[1] != q.lamp[1] || quads[i - 1].lamp[2] != q.lamp[2];
          first = std::min(first, i);
          lamp_start = new_lamp ? i : lamp_start;
          if (new_lamp || in_group == 8u)
          {
            ++cone_groups;
            in_group = 0;
          }
          ++in_group;
          ++slices;
          if (slices > kAllConesSlices || cone_groups > kAllConesGroups)
          {
            static uint32_t s_over = 0;
            if (LogOn() && s_over++ % 120u == 0u)
            {
              REXLOG_INFO("pdz_pt_all_cones: over the cones' share ({} slices, {} groups): the farthest lamps' slices left out, from slice {} on",
                          kAllConesSlices, kAllConesGroups, lamp_start);
            }
            end = i;
            while (end < quads.size() && quads[end].world && quads[end].lamp[3] < 1.5f)
            {
              ++end;
            }
            quads.erase(quads.begin() + lamp_start, quads.begin() + end);
            break;
          }
        }
      }
      auto push = [&](const LightGpu &l, const uint8_t *fetch) {
        State::Fetch f{};
        if (fetch)
        {
          std::memcpy(f.b, fetch, sizeof(f.b));
        }
        lights.push_back(l);
        cookie_fetch.push_back(f);
      };
      struct Group
      {
        float ball[4];
        uint32_t first, count;
        float lo[3], hi[3]; // (Tue 8 Dec, TRACK B: pdz_pt_fx_boxes_Tue08Dec) its box
      };
      std::vector<Group> groups;
      uint32_t in_space[2] = {};
      for (uint32_t i = 0; i < quads.size() && groups.size() < 128;)
      {
        const FxQuad &a = quads[i];
        uint32_t n = 1;
        auto same = [&](const FxQuad &b) {
          return b.world == a.world && b.lamp[3] == a.lamp[3] &&
                 (a.lamp[3] > 1.5f || (b.lamp[0] == a.lamp[0] && b.lamp[1] == a.lamp[1] && b.lamp[2] == a.lamp[2]));
        };
        while (n < 8 && i + n < quads.size() && same(quads[i + n]))
        {
          ++n;
        }
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (uint32_t k = 0; k < n; ++k)
        {
          for (const auto &v : quads[i + k].v)
          {
            for (int x = 0; x < 3; ++x)
            {
              lo[x] = std::min(lo[x], v[x]);
              hi[x] = std::max(hi[x], v[x]);
            }
          }
        }
        Group g0{};
        float rr = 0.0f;
        for (int x = 0; x < 3; ++x)
        {
          g0.ball[x] = 0.5f * (lo[x] + hi[x]);
          rr += 0.25f * (hi[x] - lo[x]) * (hi[x] - lo[x]);
        }
        g0.ball[3] = std::sqrt(rr) + 1.0f;
        for (int x = 0; x < 3; ++x)
        {
          g0.lo[x] = lo[x] - 1.0f;
          g0.hi[x] = hi[x] + 1.0f;
        }
        g0.first = i;
        g0.count = n;
        groups.push_back(g0);
        ++in_space[a.world ? 0 : 1];
        i += n;
      }
      const uint32_t at = uint32_t(lights.size()), first_group = at + 2, first_quad = first_group + uint32_t(groups.size());
      // (Sat 5 Dec) the laser tripwires come after the quads, in this frame's view
      const uint32_t quad_count = groups.empty() ? 0u : groups.back().first + groups.back().count;
      const std::vector<lights::Laser> no_lasers;
      const std::vector<lights::Laser> &lasers = now.have && now.lights ? now.lights->lasers : no_lasers;
      for (int s = 0; s < 2; ++s)
      {
        LightGpu h{};
        h.pos[0] = float(in_space[s]);
        h.pos[1] = float(first_group + (s ? in_space[0] : 0u));
        h.pos[2] = float(first_quad + 2u * quad_count);
        h.pos[3] = float(lasers.size());
        h.col[0] = REXCVAR_GET(pdz_pt_full_fx_emit_Fri04Dec) ? 1.0f : 0.0f;
        h.col[1] = REXCVAR_GET(pdz_pt_laser_seen_Thu10Dec) ? 1.0f : 0.0f; // (Thu 10 Dec; into the preset once gated)
        float w[3][4]; // this frame's view -> the world
        for (int k = 0; k < 3; ++k)
        {
          w[k][0] = now.rot[k];
          w[k][1] = now.rot[3 + k];
          w[k][2] = now.rot[6 + k];
          w[k][3] = -(now.rot[k] * now.pos[0] + now.rot[3 + k] * now.pos[1] + now.rot[6 + k] * now.pos[2]);
        }
        float *row[3] = {h.m0, h.m1, h.m2};
        for (int i = 0; i < 3; ++i)
        {
          for (int c = 0; c < 4; ++c)
          {
            row[i][c] = s == 0 ? w[i][c]
                               : last.rot[3 * i] * w[0][c] + last.rot[3 * i + 1] * w[1][c] + last.rot[3 * i + 2] * w[2][c] + (c == 3 ? last.pos[i] : 0.0f);
          }
        }
        push(h, nullptr);
      }
      for (const Group &g0 : groups)
      {
        LightGpu l{};
        std::memcpy(l.pos, g0.ball, sizeof(l.pos));
        l.col[0] = float(first_quad + 2u * g0.first);
        l.col[1] = float(g0.count);
        std::memcpy(l.fall, g0.lo, 12);
        std::memcpy(l.dir, g0.hi, 12);
        push(l, nullptr);
      }
      const uint32_t count = quad_count;
      for (uint32_t i = 0; i < count; ++i)
      {
        const FxQuad &q = quads[i];
        LightGpu a{}, b{};
        std::memcpy(a.pos, q.v[0], 12);
        std::memcpy(a.col, q.v[1], 12);
        std::memcpy(a.fall, q.v[2], 12);
        std::memcpy(a.dir, q.v[3], 12);
        a.pos[3] = q.lamp[3];
        std::memcpy(a.m0, q.col, 16);
        std::memcpy(a.m1, q.lamp, 12);
        std::memcpy(a.m2, q.fade, 16);
        a.ck[0] = -1.0f; // its texture's place, once known
        std::memcpy(b.pos, q.map[0], 16);
        std::memcpy(b.col, q.map[1], 16);
        std::memcpy(b.fall, q.map[2], 16);
        std::memcpy(b.dir, q.axis, 16);
        // (Tue 22 Dec, E2) a sprite's mask: its corner coordinates, its amount; ck.y -2 = its place in the 2D table is still wanted
        const bool masked = q.lamp[3] > 1.5f && q.mweight > 0.0f && REXCVAR_GET(pdz_pt_refl_fx_mask_Tue22Dec);
        if (masked)
        {
          std::memcpy(b.m0, q.muv[0], 8);
          std::memcpy(b.m0 + 2, q.muv[1], 8);
          std::memcpy(b.m1, q.muv[2], 8);
          b.m1[2] = q.mweight;
          const FetchDecoded mfd = DecodeFetch(q.mask); // Rare's own addressing of the mask, across and down (0 repeat, 1 mirrored repeat, else clamp)
          b.m1[3] = float((mfd.clamp_x & 7u) | ((mfd.clamp_y & 7u) << 3));
          b.ck[1] = -2.0f;
        }
        // (Sat 26 Dec, the flames job: pdz_pt_refl_fx_border_Sat26Dec) a sprite's flipbook is read with Rare's own addressing,
        // across and down (0 repeat, 1 mirrored repeat, 2 edge, 3 mirrored once, 6 / 7 the border's colour: clear, or white when
        // Rare's setting says so). b.m2.x: 0 = the picture repeated (as before), else 1 + across | down << 3 | white border << 6
        if (q.lamp[3] > 1.5f && REXCVAR_GET(pdz_pt_refl_fx_border_Sat26Dec))
        {
          const FetchDecoded pfd = DecodeFetch(q.fetch);
          const uint32_t how = (pfd.clamp_x & 7u) | ((pfd.clamp_y & 7u) << 3) | ((pfd.dwords[5] & 3u) == 1u ? 64u : 0u);
          b.m2[0] = float(1u + how);
          if (LogOn())
          {
            // (testing) each kind of sprite once: its picture, Rare's addressing of it, how it is blended
            static std::mutex s_m;
            static std::vector<uint64_t> s_seen;
            const uint64_t key = (uint64_t(pfd.base_address) << 16) | (uint64_t(how) << 4) | uint64_t(q.lamp[3] > 2.5f ? 1u : 0u);
            std::lock_guard<std::mutex> lk(s_m);
            if (s_seen.size() < 64 && std::find(s_seen.begin(), s_seen.end(), key) == s_seen.end())
            {
              s_seen.push_back(key);
              REXLOG_INFO("pdz_pt fx addressing: sprite picture {:08X} {}x{}x{} (dimension {}), Rare reads it across {} down {} "
                          "(0 repeat, 1 mirror, 2 edge, 6 border){}, {}, mask weight {:.2f}",
                          pfd.base_address, pfd.width, pfd.height, pfd.depth, pfd.dimension, pfd.clamp_x & 7u, pfd.clamp_y & 7u,
                          (how & 64u) ? ", white border" : ", clear border colour", q.lamp[3] > 2.5f ? "blended over" : "added",
                          double(q.mweight));
            }
          }
        }
        if (q.lamp[3] > 1.5f && LogOn())
        {
          static uint32_t s_sprites = 0, s_no_weight = 0; // (testing) how many sprites Rare gives no mask weight
          s_no_weight += q.mweight > 0.0f ? 0u : 1u;
          if (++s_sprites >= 4096u)
          {
            REXLOG_INFO("pdz_pt fx mask: of the last {} sprites in the traced scene, {} have no mask weight in Rare's program (the flipbook alone)", s_sprites, s_no_weight);
            s_sprites = s_no_weight = 0;
          }
        }
        push(a, q.fetch);
        push(b, masked ? q.mask : nullptr);
      }
      for (const lights::Laser &q : lasers)
      {
        LightGpu l{};
        for (int i = 0; i < 3; ++i)
        {
          l.pos[i] = now.pos[i];
          l.col[i] = now.pos[i];
          for (int k = 0; k < 3; ++k)
          {
            l.pos[i] += now.rot[3 * i + k] * q.a[k];
            l.col[i] += now.rot[3 * i + k] * q.b[k];
          }
        }
        std::memcpy(l.fall, q.col, 12);
        push(l, nullptr);
      }
      // (Fri 1 Jan, the speed job: pdz_pt_fx_balls_together_Fri01Jan) the groups' balls once more, seven to a row, after every other
      // row of the effects (nothing before them moves). The row's last 16 bytes (ck) stay zero: no texture is asked for such a row.
      // The two headers name the first such row (col.z; 0 = none) and the row of the first group (col.w)
      if (REXCVAR_GET(pdz_pt_fx_balls_together_Fri01Jan) && !groups.empty())
      {
        const uint32_t first_ball = uint32_t(lights.size());
        for (size_t i = 0; i < groups.size(); i += 7)
        {
          LightGpu l{};
          for (size_t k = 0; k < 7 && i + k < groups.size(); ++k)
          {
            std::memcpy(reinterpret_cast<uint8_t *>(&l) + 16 * k, groups[i + k].ball, 16);
          }
          push(l, nullptr);
        }
        for (uint32_t s = 0; s < 2; ++s)
        {
          lights[at + s].col[2] = float(first_ball);
          lights[at + s].col[3] = float(first_group);
        }
      }
      static uint32_t s_said = 0;
      if (LogOn() && !quads.empty() && s_said % 600 == 0)
      {
        // (Tue 8 Dec, TRACK B) how much smaller the boxes are than the balls, as a ray meets them (mean shadow areas)
        double ball_a = 0.0, box_a = 0.0;
        for (const Group &g0 : groups)
        {
          const double x = g0.hi[0] - g0.lo[0], y = g0.hi[1] - g0.lo[1], z = g0.hi[2] - g0.lo[2];
          ball_a += 3.14159265 * double(g0.ball[3]) * double(g0.ball[3]);
          box_a += 0.5 * (x * y + y * z + z * x);
        }
        REXLOG_INFO("pdz_pt_full: effects seen in reflections: {} quads in {} groups; the groups' boxes are met by {:.0f} % of the rays "
                    "their balls are",
                    count, groups.size(), ball_a > 0.0 ? 100.0 * box_a / ball_a : 0.0);
      }
      s_said += quads.empty() ? 0 : 1;
    }
    // (part 5) A glow that came into the picture because the camera turned is no flash, and neither is one that stays where it
    // is (a lamp's own glow, a flame): only a glow that appears in a place the camera was already looking at gives light.
    // Before, every lamp's glow lit its surroundings for two or three seconds after it came into view.
    struct Glow
    {
      uint64_t kind = 0, frame = 0;
      float at[3] = {}, first[3] = {};
      uint32_t run = 0;
      bool flash = false, lasting = false;
    };
    std::vector<Glow> g_glows;
    struct GlowTally
    {
      uint32_t pieces = 0;
      uint64_t tris = 0;
      float col[3] = {};
    };
    std::unordered_map<uint64_t, GlowTally> g_glow_tally; // (Sun 6 Dec, CLUB, testing)
    struct GlowRun
    {
      uint64_t last = 0;
      uint32_t frames = 0;
    };
    std::unordered_map<uint64_t, GlowRun> g_glow_runs;
    uint64_t g_glow_frame = 0;
    bool IsFlash(const FlashQuad &q, uint64_t kind, uint64_t frame)
    {
      const ViewMatrix &v = g_fv.last;
      if (!v.have)
      {
        return true;
      }
      float w[3];
      const float d[3] = {q.pos[0] - v.pos[0], q.pos[1] - v.pos[1], q.pos[2] - v.pos[2]};
      for (int k = 0; k < 3; ++k)
      {
        w[k] = v.rot[k] * d[0] + v.rot[3 + k] * d[1] + v.rot[6 + k] * d[2];
      }
      const float from_eye = std::sqrt(q.pos[0] * q.pos[0] + q.pos[1] * q.pos[1] + q.pos[2] * q.pos[2]);
      const auto off = [](const float a[3], const float b[3]) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
      };
      Glow *g = nullptr;
      float best = std::max(60.0f, 0.02f * from_eye);
      for (Glow &o : g_glows)
      {
        if (const float x = o.kind == kind ? off(o.at, w) : best; x < best)
        {
          best = x;
          g = &o;
        }
      }
      if (!g || frame - g->frame > 2)
      {
        // new here, or back again: was the camera looking at this place just before?
        const ViewMatrix &b = g_fv.before;
        float p[3] = {};
        for (int i = 0; i < 3; ++i)
        {
          p[i] = b.rot[3 * i] * w[0] + b.rot[3 * i + 1] * w[1] + b.rot[3 * i + 2] * w[2] + b.pos[i];
        }
        const bool seen = b.have && p[2] < 0.0f && std::fabs(p[0]) < -0.9f * g_fv.tan[0] * p[2] && std::fabs(p[1]) < -0.9f * g_fv.tan[1] * p[2];
        if (!g)
        {
          if (g_glows.size() >= 1024)
          {
            std::erase_if(g_glows, [&](const Glow &o) { return !o.lasting && frame - o.frame > 60; });
          }
          if (g_glows.size() >= 2048)
          {
            g_glows.clear();
          }
          g_glows.push_back(Glow{kind});
          g = &g_glows.back();
        }
        g->flash = seen;
        g->run = 0;
        std::copy(w, w + 3, g->first);
      }
      std::copy(w, w + 3, g->at);
      if (off(g->first, w) > 30.0f + 0.005f * from_eye)
      {
        std::copy(w, w + 3, g->first); // it moves (a firework's embers, a spark): not a lamp's glow
        g->run = 0;
      }
      g->run += g->frame != frame ? 1u : 0u;
      g->frame = frame;
      g->lasting |= g->run > 90;
      return g->flash && !g->lasting;
    }
    // (Tue 15 Dec night, pdz_pt_fires_light_Tue15Dec) FIRES. burn: last frame's glowing sprites that are no flash (g_fv.last's view).
    // Sprites on one spot (1.2 m) that cover it at full brightness are a fire. Its light: every sprite glows its colour x its
    // picture over its area (the shader reads the picture, ck.z 5), so intensity = sum(colour x area) / pi, linear, over distance^2.
    // Kept by place in the world: a fire out of the camera's sight burns on with the last two seconds' flicker
    struct Fire
    {
      float at[3] = {}, hue[3] = {}, size = 0.0f, frame_w = 0.0f;
      float power[128] = {}; // (its last frames' strength: played again while it is out of sight)
      uint32_t n = 0, play = 0, run = 0;
      bool flashing = false; // (its sprites light as a flash now: the first seconds of a long effect)
      uint64_t seen = 0;
      uint8_t fetch[shadow::dev::kFetchConstantBytes] = {};
    };
    std::vector<Fire> g_fires;
    void FiresAppend(std::vector<LightGpu> &lights, std::vector<State::Fetch> &cookie_fetch, const std::vector<FlashQuad> &burn, const std::vector<FlashQuad> &flash, uint64_t frame)
    {
      static uint64_t s_frame = 0;
      const ViewMatrix &vl = g_fv.last, &vn = g_fv.now;
      if (!REXCVAR_GET(pdz_pt_fires_light_Tue15Dec) || frame - s_frame > 120 || !vl.have || !vn.have)
      {
        g_fires.clear(); // (off, or another level, or tracing was off)
      }
      s_frame = frame;
      if (!REXCVAR_GET(pdz_pt_fires_light_Tue15Dec) || !vl.have || !vn.have)
      {
        return;
      }
      const float ex = std::max(LightExponent(), 1.0f);
      struct Spot
      {
        float sum[3] = {}, area = 0.0f, lin[3] = {}, flat = 0.0f, lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}, most = 0.0f, frame_w = 0.0f;
        float flashing = 0.0f; // (Sat 19 Dec night) the area of its sprites that light as a flash already (followed, but not lit twice)
        uint32_t n = 0;
        const uint8_t *fetch = nullptr;
      };
      std::vector<Spot> spots;
      for (size_t qi = 0; qi < burn.size() + flash.size(); ++qi)
      {
        const bool flashing = qi >= burn.size();
        const FlashQuad &q = flashing ? flash[qi - burn.size()] : burn[qi];
        const float d[3] = {q.pos[0] - vl.pos[0], q.pos[1] - vl.pos[1], q.pos[2] - vl.pos[2]};
        float w[3];
        for (int k = 0; k < 3; ++k)
        {
          w[k] = vl.rot[k] * d[0] + vl.rot[3 + k] * d[1] + vl.rot[6 + k] * d[2];
        }
        Spot *s = nullptr;
        for (Spot &o : spots)
        {
          const float dx = o.sum[0] / o.area - w[0], dy = o.sum[1] / o.area - w[1], dz = o.sum[2] / o.area - w[2];
          if (dx * dx + dz * dz < 120.0f * 120.0f && std::fabs(dy) < 200.0f) // (a flame is taller than wide)
          {
            s = &o;
            break;
          }
        }
        if (!s)
        {
          if (spots.size() >= 64)
          {
            continue;
          }
          spots.emplace_back();
          s = &spots.back();
        }
        const float half = 0.5f * std::sqrt(q.area);
        s->area += q.area;
        s->flashing += flashing ? q.area : 0.0f;
        for (int i = 0; i < 3; ++i)
        {
          s->sum[i] += w[i] * q.area;
          s->lo[i] = std::min(s->lo[i], w[i] - half);
          s->hi[i] = std::max(s->hi[i], w[i] + half);
          s->lin[i] += std::pow(std::max(q.col[i], 0.0f), ex) * q.area;
        }
        s->flat += std::max({q.col[0], q.col[1], q.col[2]}) * q.area;
        ++s->n;
        if (q.area > s->most)
        {
          s->most = q.area;
          s->frame_w = q.frame_w;
          s->fetch = q.fetch;
        }
      }
      static uint64_t s_said = 0;
      const bool say = LogOn() && frame >= s_said + 300;
      if (say)
      {
        s_said = frame;
      }
      for (const Spot &s : spots)
      {
        const float at[3] = {s.sum[0] / s.area, s.sum[1] / s.area, s.sum[2] / s.area};
        const float x = s.hi[0] - s.lo[0], y = s.hi[1] - s.lo[1], z = s.hi[2] - s.lo[2];
        const float cover = s.flat / std::max((x * y + y * z + z * x) / 3.0f, 1.0f);
        float p[3] = {};
        for (int i = 0; i < 3; ++i)
        {
          p[i] = vn.rot[3 * i] * at[0] + vn.rot[3 * i + 1] * at[1] + vn.rot[3 * i + 2] * at[2] + vn.pos[i];
        }
        float lamp = 1e30f;
        for (const LightGpu &l : lights)
        {
          const float dx = l.pos[0] - p[0], dy = l.pos[1] - p[1], dz = l.pos[2] - p[2];
          lamp = l.dir[3] >= 0.0f && l.col[0] + l.col[1] + l.col[2] > 0.0f ? std::min(lamp, dx * dx + dy * dy + dz * dz) : lamp;
        }
        lamp = std::sqrt(lamp);
        // (Wed 16 Dec: white mist by Trinity 2's water and the Mansion's white fireworks were taken for fires) a fire's glow is coloured
        const float top = std::max({s.lin[0], s.lin[1], s.lin[2]}), low = std::min({s.lin[0], s.lin[1], s.lin[2]});
        const bool fire = low < 0.6f * top && s.n >= 3 && cover >= float(REXCVAR_GET(pdz_pt_fires_bright_Tue15Dec)) && lamp > 100.0f; // (Sat 19 Dec night: 150 before; the welding has a lamp at 149 to 153 cm, a lantern's is within 90)
        if (say && s.flat > 2000.0f)
        {
          REXLOG_INFO("pdz_pt_fires: a glowing spot at ({:.0f} {:.0f} {:.0f}): {} sprites, box {:.0f} x {:.0f} x {:.0f} cm, covered {:.2f}, colour {:.2f} {:.2f} {:.2f}, "
                      "strength {:.0f}, nearest lamp {:.0f} cm, picture {:016X}: {}",
                      at[0], at[1], at[2], s.n, x, y, z, cover, s.lin[0] / s.area, s.lin[1] / s.area, s.lin[2] / s.area,
                      std::max({s.lin[0], s.lin[1], s.lin[2]}) / 3.14159f, lamp < 1e14f ? lamp : -1.0f, XXH3_64bits(s.fetch, shadow::dev::kFetchConstantBytes),
                      fire ? "A FIRE" : "no fire");
        }
        Fire *f = nullptr;
        float best = 150.0f * 150.0f;
        for (Fire &o : g_fires)
        {
          const float dx = o.at[0] - at[0], dy = o.at[1] - at[1], dz = o.at[2] - at[2];
          if (const float d2 = dx * dx + dy * dy + dz * dz; d2 < best)
          {
            best = d2;
            f = &o;
          }
        }
        if (!f && (!fire || g_fires.size() >= 32))
        {
          continue;
        }
        if (!f)
        {
          g_fires.emplace_back();
          f = &g_fires.back();
          std::copy(at, at + 3, f->at);
        }
        if (f->seen == frame)
        {
          continue;
        }
        // (Sat 19 Dec night) it lasts while it stays what it was: coloured, and on its spot. The Arena boss's shots (moving, turning
        // white) had burned on for minutes where they had been
        if (!(low < 0.6f * top) || s.n < 3)
        {
          continue;
        }
        f->flashing = s.flashing > 0.5f * s.area;
        for (int i = 0; i < 3; ++i)
        {
          f->at[i] += (at[i] - f->at[i]) * 0.1f; // (the flame's middle: its sprites come and go round it)
        }
        const float most = std::max({s.lin[0], s.lin[1], s.lin[2], 1e-6f});
        for (int i = 0; i < 3; ++i)
        {
          f->hue[i] = std::pow(s.lin[i] / most, 1.0f / ex);
        }
        f->power[f->n++ % 128u] = most / 3.14159265f;
        f->size = std::sqrt(s.most);
        f->frame_w = s.frame_w;
        std::memcpy(f->fetch, s.fetch, sizeof(f->fetch));
        f->seen = frame;
        ++f->run;
      }
      uint32_t lit = 0;
      for (size_t k = 0; k < g_fires.size();)
      {
        Fire &f = g_fires[k];
        float p[3] = {};
        for (int i = 0; i < 3; ++i)
        {
          p[i] = vn.rot[3 * i] * f.at[0] + vn.rot[3 * i + 1] * f.at[1] + vn.rot[3 * i + 2] * f.at[2] + vn.pos[i];
        }
        const bool in_view = p[2] < -30.0f && std::fabs(p[0]) < -0.85f * g_fv.tan[0] * p[2] && std::fabs(p[1]) < -0.85f * g_fv.tan[1] * p[2];
        const uint64_t gone = frame - f.seen;
        if ((gone > 10 && in_view) || gone > 20000 || (gone > 30 && f.run < 240)) // (Sat 19 Dec night: + a short one, gone) (looked at, and nothing burns there any more)
        {
          g_fires.erase(g_fires.begin() + k);
          continue;
        }
        ++k;
        if (f.run < 240 || f.flashing || lights.size() >= kMaxAllLights) // (Sat 19 Dec night: 15 frames before)
        {
          continue;
        }
        const uint32_t have = std::min(f.n, 128u);
        const float power = gone <= 1 ? f.power[(f.n - 1) % 128u] : f.power[f.play++ % have];
        LightGpu l{};
        for (int i = 0; i < 3; ++i)
        {
          l.pos[i] = p[i];
          l.col[i] = f.hue[i];
        }
        l.col[3] = 0.2f + std::clamp(0.25f * f.size, 4.0f, 20.0f) / 100.0f; // (a small sphere in the flame, as the lanterns' candle: soft shadows)
        l.dir[3] = power;
        l.pos[3] = std::clamp(std::sqrt(power / 5e-4f), 100.0f, 5000.0f); // (where it is down to nothing)
        l.fall[0] = -1.0f / l.pos[3];
        l.fall[1] = 1.0f;
        l.fall[3] = 77.0f;
        l.ck[0] = -1.0f;
        l.ck[1] = f.frame_w;
        l.ck[2] = 5.0f;
        cookie_fetch.resize(lights.size());
        State::Fetch cf{};
        std::memcpy(cf.b, f.fetch, sizeof(cf.b));
        cookie_fetch.push_back(cf);
        lights.push_back(l);
        ++lit;
        if (say)
        {
          REXLOG_INFO("pdz_pt_fires: fire {} at ({:.0f} {:.0f} {:.0f}) lights: strength {:.0f}, hue {:.2f} {:.2f} {:.2f}, reach {:.0f} cm, {}", lit, f.at[0], f.at[1], f.at[2],
                      power, f.hue[0], f.hue[1], f.hue[2], l.pos[3], gone <= 1 ? "in sight" : "out of sight: burning on");
        }
      }
    }
    // (Wed 16 Dec, pdz_pt_lantern_flame_size_Wed16Dec) the size of Rare's lantern flame from the sprites it is drawn with (last frame's,
    // in g_fv.last's view): warm additive sprites over a flame's foot. A sprite's picture fades out towards its border, so it counts
    // with half its half-width; the spread of the sprites' middles is added. One size for every lantern (one emitter template)
    void MeasureFlame(const std::vector<FlashQuad> &a, const std::vector<FlashQuad> &b)
    {
      static double s_w = 0.0, s_area = 0.0, s_across = 0.0, s_y = 0.0, s_yy = 0.0;
      static uint32_t s_n = 0, s_frames = 0, s_tries = 0, s_seen = 0;
      static float s_near[8] = {1e30f};
      if (g_flame_feet.empty() || !REXCVAR_GET(pdz_pt_lantern_flame_size_Wed16Dec))
      {
        s_w = s_area = s_across = s_y = s_yy = 0.0;
        s_n = s_frames = s_tries = 0;
        g_flame_size.want.store(false, std::memory_order_relaxed);
        g_flame_size.have.store(false, std::memory_order_release);
        return; // (off, or a level without lantern flames: measured anew)
      }
      if (g_flame_size.have.load(std::memory_order_relaxed))
      {
        return;
      }
      g_flame_size.want.store(true, std::memory_order_relaxed);
      const ViewMatrix &v = g_fv.last;
      if (!v.have)
      {
        return;
      }
      const uint32_t before = s_n;
      for (const std::vector<FlashQuad> *list : {&a, &b})
      {
        for (const FlashQuad &q : *list)
        {
          const float top = std::max({q.col[0], q.col[1], q.col[2]});
          if (!(top > 0.0f) || q.area > 100.0f * 100.0f)
          {
            continue; // (the colour may be in the sprite's picture: the place over a flame's foot says what it is)
          }
          const float d[3] = {q.pos[0] - v.pos[0], q.pos[1] - v.pos[1], q.pos[2] - v.pos[2]};
          float w[3];
          for (int k = 0; k < 3; ++k)
          {
            w[k] = v.rot[k] * d[0] + v.rot[3 + k] * d[1] + v.rot[6 + k] * d[2];
          }
          ++s_seen;
          for (const auto &f : g_flame_feet)
          {
            const float dx = w[0] - f[0], dy = w[1] - f[1], dz = w[2] - f[2];
            if (const float dd = dx * dx + dy * dy + dz * dz; dd < s_near[0])
            {
              s_near[0] = dd, s_near[1] = dx, s_near[2] = dy, s_near[3] = dz, s_near[4] = q.area, s_near[5] = q.col[0], s_near[6] = q.col[1], s_near[7] = q.col[2];
            }
            if (dx * dx + dz * dz > 25.0f * 25.0f || dy < -15.0f || dy > 80.0f)
            {
              continue;
            }
            const double m = double(q.area) * top; // (by the light it gives)
            s_w += m;
            s_area += m * q.area;
            s_across += m * 0.5 * (dx * dx + dz * dz);
            s_y += m * dy;
            s_yy += m * dy * dy;
            ++s_n;
            break;
          }
        }
      }
      s_frames += s_n != before ? 1u : 0u;
      if ((++s_tries == 120 || s_tries == 600) && LogOn())
      {
        REXLOG_INFO("pdz_pt_lantern_flame_size: after {} frames: {} glowing sprites met, {} over a flame's foot ({} flames); the nearest ever to a foot: {:.1f} cm "
                    "({:.1f} {:.1f} {:.1f}), area {:.0f}, colour {:.2f} {:.2f} {:.2f}", s_tries, s_seen, s_n, g_flame_feet.size(), std::sqrt(s_near[0]), s_near[1],
                    s_near[2], s_near[3], s_near[4], s_near[5], s_near[6], s_near[7]);
      }
      if (s_tries == 3600 && s_n == 0 && LogOn())
      {
        REXLOG_INFO("pdz_pt_lantern_flame_size: no flame sprite met in 3600 frames ({} flames known): the 1 cm ball stays", g_flame_feet.size());
      }
      if (s_n < 400 || s_frames < 60 || !(s_w > 0.0))
      {
        return;
      }
      const double sprite = 0.0625 * s_area / s_w; // (a quarter of the sprite's side, squared)
      const double mid = s_y / s_w, vary = std::max(s_yy / s_w - mid * mid, 0.0);
      const float middle = float(std::clamp(mid, 0.0, 60.0));
      const float half_w = float(std::clamp(std::sqrt(sprite + s_across / s_w), 0.5, 20.0));
      const float half_h = std::clamp(float(std::sqrt(sprite + vary)), 0.5f, std::max(middle, half_w)); // (it does not reach below its foot)
      g_flame_size.half_w.store(half_w, std::memory_order_relaxed);
      g_flame_size.half_h.store(half_h, std::memory_order_relaxed);
      g_flame_size.middle.store(middle, std::memory_order_relaxed);
      g_flame_size.have.store(true, std::memory_order_release);
      g_flame_size.want.store(false, std::memory_order_relaxed);
      REXLOG_INFO("pdz_pt_lantern_flame_size: Rare's lantern flame, from {} sprites in {} frames: sprites {:.1f} cm a side, the flame {:.1f} cm wide, "
                  "{:.1f} cm tall, its middle {:.1f} cm above the emitter's foot", s_n, s_frames, std::sqrt(s_area / s_w), 2.0f * half_w, 2.0f * half_h, middle);
    }
    // the last complete frame's quads as lights at the end of the list (frame: the frame being traced)
    void FlashAppend(std::vector<LightGpu> &lights, std::vector<State::Fetch> &cookie_fetch, uint64_t frame)
    {
      g_flash_frame_now.store(frame, std::memory_order_relaxed);
      // (Sat 5 Dec, night) not in the inset view: the flashes are kept in the main view's space, and their kinds are learnt
      // once a frame
      if (!FlashOn() || g_inset_view)
      {
        return;
      }
      std::vector<FlashQuad> flame;
      std::vector<FlashQuad> quads, burn; // (burn: the sprites that are no flash, for the fires)
      {
        std::lock_guard<std::mutex> lock(g_flash_mutex);
        if (g_flash_now_frame + 1 == frame)
        {
          quads = g_flash_now;
          burn = g_burn_now;
          flame = g_flame_now;
        }
        else if (g_flash_now_frame == frame && g_flash_last_frame + 1 == frame)
        {
          quads = g_flash_last;
          burn = g_burn_last;
          flame = g_flame_last;
        }
      }
      std::vector<FlashQuad> single;
      if (g_flame_size.want.load(std::memory_order_relaxed))
      {
        std::lock_guard<std::mutex> lock(g_flash_mutex);
        single = g_single_frame + 1 == frame ? g_single_now : g_single_frame == frame && g_single_last_frame + 1 == frame ? g_single_last : single;
      }
      MeasureFlame(flame, single); // (Wed 16 Dec, pdz_pt_lantern_flame_size_Wed16Dec)
      if (REXCVAR_GET(pdz_pt_full_flash_new_Fri04Dec))
      {
        if (frame - g_glow_frame > 120)
        {
          g_glows.clear(); // (another level, or tracing was off)
          g_glow_runs.clear();
          std::lock_guard<std::mutex> lock(g_flash_mutex);
          g_flash_ambient.clear();
        }
        g_glow_frame = frame;
        // A kind that is there all the time while its single sprites come and go (dust, haze, snow, a flame) is no flash
        // either. Once known, it stays so for the level: before, such a kind could start and stop lighting the whole room
        // as the camera turned and the game drew more or less of it.
        struct Seen
        {
          uint32_t flash = 0, other = 0;
        };
        std::unordered_map<uint64_t, Seen> seen;
        std::vector<uint8_t> is(quads.size());
        for (size_t i = 0; i < quads.size(); ++i)
        {
          const uint64_t kind = XXH3_64bits(quads[i].fetch, shadow::dev::kFetchConstantBytes);
          is[i] = IsFlash(quads[i], kind, frame) ? 1 : 0;
          ++(is[i] ? seen[kind].flash : seen[kind].other);
        }
        for (const auto &[kind, n] : seen)
        {
          if (n.flash == 0)
          {
            continue;
          }
          GlowRun &run = g_glow_runs[kind];
          run.frames = frame - run.last <= 6 ? run.frames + 1 : 1;
          run.last = frame;
          if (run.frames > 300)
          {
            std::lock_guard<std::mutex> lock(g_flash_mutex);
            if (g_flash_ambient.insert(kind).second && LogOn())
            {
              REXLOG_INFO("pdz_pt_full: an effect that is always there (texture {:016X}): it gives no light", kind);
            }
          }
        }
        size_t at = 0;
        std::erase_if(quads, [&](const FlashQuad &q) {
          const Seen &n = seen[XXH3_64bits(q.fetch, shadow::dev::kFetchConstantBytes)];
          const bool out = !is[at++] || (n.other >= 2 && 2 * n.other >= n.flash);
          if (out && q.area >= 100.0f)
          {
            burn.push_back(q);
          }
          return out;
        });
      }
      FiresAppend(lights, cookie_fetch, burn, quads, frame);
      for (FlashQuad &q : quads)
      {
        ReView(g_fv.last, g_fv.now, q.pos); // (part 5) they were noted in the last frame's view
      }
      const size_t rare_lights = lights.size();
      const float reach = float(REXCVAR_GET(pdz_pt_full_flash_reach_Thu03Dec)), strength = float(REXCVAR_GET(pdz_pt_full_flash_strength_Thu03Dec));
      struct Cluster
      {
        float pos[3] = {}, col[3] = {}, area = 0.0f, bright = 0.0f, frame_w = 0.0f;
        uint32_t quads = 0, batch = 0;
        uint64_t kind = 0;
        uint8_t fetch[shadow::dev::kFetchConstantBytes] = {};
      };
      std::vector<Cluster> clusters;
      uint64_t near_rare = 0;
      // (Fri 4 Dec, part 4) how far each kind of effect spreads in this frame: a firework burst fills 20 m and more
      struct Span
      {
        uint64_t kind;
        float lo[3], hi[3];
      };
      std::vector<Span> spans;
      auto kind_of = [](const uint8_t *fetch) { return uint64_t(XXH3_64bits(fetch, shadow::dev::kFetchConstantBytes)); };
      for (const FlashQuad &q : quads)
      {
        const uint64_t kind = kind_of(q.fetch);
        Span *sp = nullptr;
        for (Span &o : spans)
        {
          sp = o.kind == kind ? &o : sp;
        }
        if (!sp)
        {
          spans.push_back({kind, {q.pos[0], q.pos[1], q.pos[2]}, {q.pos[0], q.pos[1], q.pos[2]}});
          sp = &spans.back();
        }
        for (int i = 0; i < 3; ++i)
        {
          sp->lo[i] = std::min(sp->lo[i], q.pos[i]);
          sp->hi[i] = std::max(sp->hi[i], q.pos[i]);
        }
      }
      for (const FlashQuad &q : quads)
      {
        // where Rare has a light of its own (a lantern's flame): Rare's light does the lighting
        bool beside = false;
        for (size_t i = 0; i < rare_lights && !beside; ++i)
        {
          const float dx = lights[i].pos[0] - q.pos[0], dy = lights[i].pos[1] - q.pos[1], dz = lights[i].pos[2] - q.pos[2];
          beside = dx * dx + dy * dy + dz * dz < 100.0f * 100.0f;
        }
        if (beside)
        {
          ++near_rare;
          continue;
        }
        Cluster *best = nullptr;
        for (Cluster &c : clusters)
        {
          const float dx = c.pos[0] / c.area - q.pos[0], dy = c.pos[1] / c.area - q.pos[1], dz = c.pos[2] / c.area - q.pos[2];
          // (quads within 40 cm, or within a tenth of their distance: a far burst is one light)
          const float reach_c = std::max(40.0f, 0.1f * std::fabs(q.pos[2]));
          if (dx * dx + dy * dy + dz * dz < reach_c * reach_c)
          {
            best = &c;
            break;
          }
        }
        if (!best && clusters.size() < 16)
        {
          clusters.emplace_back();
          best = &clusters.back();
        }
        if (!best) // (part 4) more sparks than lights: to the nearest one, none of a burst's light is lost
        {
          float best_d = 1e30f;
          for (Cluster &c : clusters)
          {
            const float dx = c.pos[0] / c.area - q.pos[0], dy = c.pos[1] / c.area - q.pos[1], dz = c.pos[2] / c.area - q.pos[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_d && d2 < 3000.0f * 3000.0f)
            {
              best_d = d2;
              best = &c;
            }
          }
        }
        if (best)
        {
          for (int i = 0; i < 3; ++i)
          {
            best->pos[i] += q.pos[i] * q.area;
            best->col[i] += q.col[i] * q.area;
          }
          best->area += q.area;
          best->bright = q.bright;
          best->frame_w = q.frame_w;
          best->kind = kind_of(q.fetch);
          std::memcpy(best->fetch, q.fetch, sizeof(best->fetch));
          best->batch = std::max(best->batch, q.batch);
          ++best->quads;
        }
      }
      // (Thu 10 Dec, TRACK C: pdz_pt_flash_merge_Thu10Dec) a blast's lights merged: near ones into one, then the weakest into
      // the nearest kept one until at most the cap remain; light summed, centre area-weighted (c.pos / c.col are sums)
      // (p42, Fri 11 Dec: in the preset; Track C proved the Datacore sentry blast live, +4 ms -> +1.8 ms GPU)
      if ((REXCVAR_GET(pdz_pt_flash_merge_Thu10Dec) || Recommended("pdz_pt_flash_merge_Thu10Dec")) && clusters.size() > 1)
      {
        const size_t before_n = clusters.size();
        const float mcm = float(std::max(0.0, REXCVAR_GET(pdz_pt_flash_merge_cm_Thu10Dec)));
        const size_t cap = size_t(std::clamp(REXCVAR_GET(pdz_pt_flash_merge_max_Thu10Dec), 1, 16));
        auto d2 = [](const Cluster &a, const Cluster &b) {
          float r = 0.0f;
          for (int i = 0; i < 3; ++i)
          {
            const float d = a.pos[i] / a.area - b.pos[i] / b.area;
            r += d * d;
          }
          return r;
        };
        auto join = [](Cluster &into, const Cluster &from) {
          for (int i = 0; i < 3; ++i)
          {
            into.pos[i] += from.pos[i];
            into.col[i] += from.col[i];
          }
          if (from.area > into.area) // the bigger part's sprite (flipbook, kind) stands for the whole
          {
            into.bright = from.bright;
            into.frame_w = from.frame_w;
            into.kind = from.kind;
            std::memcpy(into.fetch, from.fetch, sizeof(into.fetch));
          }
          into.area += from.area;
          into.quads += from.quads;
          into.batch = std::max(into.batch, from.batch);
        };
        for (size_t i = 0; i < clusters.size(); ++i)
        {
          for (size_t j = i + 1; j < clusters.size();)
          {
            if (d2(clusters[i], clusters[j]) < mcm * mcm)
            {
              join(clusters[i], clusters[j]);
              clusters.erase(clusters.begin() + j);
            }
            else
            {
              ++j;
            }
          }
        }
        auto power = [](const Cluster &c) { return c.col[0] + c.col[1] + c.col[2]; }; // (summed colour x area)
        while (clusters.size() > cap)
        {
          size_t w = 0;
          for (size_t i = 1; i < clusters.size(); ++i)
          {
            w = power(clusters[i]) < power(clusters[w]) ? i : w;
          }
          size_t n = w == 0 ? 1 : 0;
          for (size_t i = 0; i < clusters.size(); ++i)
          {
            n = i != w && d2(clusters[i], clusters[w]) < d2(clusters[n], clusters[w]) ? i : n;
          }
          join(clusters[n], clusters[w]);
          clusters.erase(clusters.begin() + w);
        }
        static uint64_t merge_logged = 0;
        if (LogOn() && before_n > clusters.size() && frame - merge_logged > 60)
        {
          merge_logged = frame;
          REXLOG_INFO("pdz_pt_flash_merge_Thu10Dec: {} flash lights merged into {}", before_n, clusters.size());
        }
      }
      for (const Cluster &c : clusters)
      {
        if (lights.size() >= kMaxAllLights)
        {
          break;
        }
        // a real sprite, not Rare's ambient motes (dust in a light beam: tiny quads, there every frame): at least
        // 150 cm^2 of glowing quad in the cluster
        if (c.area < 150.0f)
        {
          continue;
        }
        // the cluster's sprites overlap: its size is its largest extent, taken as the mean quad's (area / quads would
        // need the count; the summed area of overlapping additive quads overstates it, so the reach uses the root of
        // the area, capped)
        const float size = std::sqrt(std::min(c.area, 160000.0f)); // (at most 4 m: a firework burst reaches 100 m at 25)
        LightGpu l{};
        for (int i = 0; i < 3; ++i)
        {
          l.pos[i] = c.pos[i] / c.area;
          l.col[i] = std::min(c.col[i] / c.area, 4.0f) * strength;
        }
        l.pos[3] = 1.0f; // (not one of Rare's fill lights)
        const float r = std::max(reach * size, 50.0f);
        l.fall[0] = -1.0f / r;
        l.fall[1] = 1.0f;
        // (part 4) A big effect (a firework burst, an explosion: over a square metre of glowing sprite, or spread over more
        // than 10 m) lights the scene by its own size and brightness: a glowing area A seen from d gives A / (pi d^2 + A) of
        // its brightness. No reach or strength of ours in it
        bool big = c.area > 1.0e4f;
        for (const Span &sp : spans)
        {
          const float dx = sp.hi[0] - sp.lo[0], dy = sp.hi[1] - sp.lo[1], dz = sp.hi[2] - sp.lo[2];
          big = big || (sp.kind == c.kind && dx * dx + dy * dy + dz * dz > 1000.0f * 1000.0f);
        }
        if (big)
        {
          float most = 0.0f;
          for (int i = 0; i < 3; ++i)
          {
            l.col[i] = c.col[i] / c.area;
            most = std::max(most, l.col[i]);
          }
          l.fall[0] = -1.0f / std::clamp(std::sqrt(c.area * most / (3.14159f * 0.001f)), 100.0f, 30000.0f); // (where it ends in the light grid)
          l.fall[2] = c.area;
        }
        // the sprite's flipbook as this light's texture (kind 3: its frame's mean colour tints the light); wanted (-1):
        // its table index is set when the frame's tables are made; not bound = the vertex colour alone
        l.ck[0] = -1.0f;
        l.ck[1] = c.frame_w;
        l.ck[2] = big ? 4.0f : 3.0f;
        cookie_fetch.resize(lights.size()); // (one entry a light, in the same order)
        State::Fetch cf{};
        std::memcpy(cf.b, c.fetch, sizeof(cf.b));
        cookie_fetch.push_back(cf);
        lights.push_back(l);
      }
      // (testing) the last flash lights held for a number of frames
      {
        static std::vector<LightGpu> held;
        static uint64_t held_until = 0;
        const int32_t hold = REXCVAR_GET(pdz_pt_flash_hold_frames_Thu03Dec);
        if (lights.size() > rare_lights)
        {
          held.assign(lights.begin() + rare_lights, lights.end());
          held_until = frame + uint64_t(hold);
        }
        else if (hold > 0 && frame < held_until)
        {
          for (const LightGpu &l : held)
          {
            if (lights.size() < kMaxAllLights)
            {
              lights.push_back(l);
            }
          }
        }
      }
      if (lights.size() > rare_lights)
      {
        g_flash_lit_frame.store(frame, std::memory_order_relaxed);
      }
      // (Fri 11 Dec, testing: pdz_pt_sky_flash_log_Fri11Dec) every frame with a big effect: the largest, where and how strong
      if (REXCVAR_GET(pdz_pt_sky_flash_log_Fri11Dec))
      {
        static int s_lines = 0;
        const Cluster *most = nullptr;
        for (const Cluster &c : clusters)
        {
          most = c.area > 1.0e4f && (!most || c.area > most->area) ? &c : most;
        }
        if (most && s_lines < 3000)
        {
          ++s_lines;
          REXLOG_INFO("pdz_pt_sky_flash_log: frame {} {} clusters, the largest at {:.0f} {:.0f} {:.0f} (view) area {:.0f} cm2 {} quads colour {:.2f} {:.2f} {:.2f} ps c0 {:.2f}",
                      frame, clusters.size(), most->pos[0] / most->area, most->pos[1] / most->area, most->pos[2] / most->area, most->area, most->quads,
                      most->col[0] / most->area, most->col[1] / most->area, most->col[2] / most->area, most->bright);
        }
      }
      g_flash_w_quads += quads.size();
      g_flash_w_lights += lights.size() - rare_lights;
      g_flash_w_near += near_rare;
      if (++g_flash_w_frames >= 600)
      {
        if (LogOn())
        {
          std::string text;
          for (size_t i = 0; i < clusters.size() && i < 8; ++i)
          {
            const Cluster &c = clusters[i];
            text += fmt::format(" [at {:.0f} {:.0f} {:.0f} area {:.0f} cm2, {} quads, batch {}, colour {:.2f} {:.2f} {:.2f}, ps c0 {:.1f}]", c.pos[0] / c.area,
                                c.pos[1] / c.area, c.pos[2] / c.area, c.area, c.quads, c.batch, c.col[0] / c.area, c.col[1] / c.area, c.col[2] / c.area,
                                c.bright);
          }
          REXLOG_INFO("pdz_pt_full: flash clusters this frame ({} quads):{}", quads.size(), text);
          REXLOG_INFO("pdz_pt_full: flash lights, last 600 frames: {} additive particle quads, {} beside one of Rare's lights (left to it), {} "
                      "lights made",
                      g_flash_w_quads, g_flash_w_near, g_flash_w_lights);
        }
        g_flash_w_quads = g_flash_w_lights = g_flash_w_near = g_flash_w_frames = 0;
      }
    }
  } // namespace
  bool FlashProbeOn() { return REXCVAR_GET(pdz_pt_flash_probe_Thu03Dec); }
  void NoteSunProgram(bool pattern, uint64_t frame)
  {
    // (the renderer's thread)
    static uint64_t s_from = 0, s_last = 0;
    static uint32_t s_plain = 0, s_pattern = 0, s_frames = 0;
    if (frame != s_last)
    {
      s_last = frame;
      ++s_frames;
    }
    (pattern ? s_pattern : s_plain) += 1;
    if (frame >= s_from + 600)
    {
      if (LogOn() && s_from != 0)
      {
        REXLOG_INFO("pdz_pt_full: Rare's sun programs, last 600 frames: plain A95C4B61 {} draws, with the moving pattern EF56EE41 {} "
                    "draws, in {} frames", s_plain, s_pattern, s_frames);
      }
      s_from = frame;
      s_plain = s_pattern = s_frames = 0;
    }
  }
  void FlashProbe(NativeDevice &dev, const uint8_t *base, const uint8_t *dev_ptr, const shadow::DrawRecord &r, uint64_t ps_hash,
                  uint64_t vs_hash, uint32_t blend, uint32_t depth, uint32_t prim, bool user_data, uint32_t data, uint32_t stride,
                  uint32_t vertex_count, uint32_t draw_count)
  {
    // per program pair and caller: this frame's draws against the last frame's; a rise is logged (what a shot adds)
    struct Seen
    {
      uint32_t now = 0, last = 0, logged = 0;
      uint64_t frame = 0;
    };
    static std::unordered_map<uint64_t, Seen> seen;
    static uint32_t total = 0;
    const uint64_t frame = dev.frame_index();
    Seen &s = seen[ps_hash ^ (vs_hash * 0x9E3779B97F4A7C15ull) ^ r.caller ^ (uint64_t(blend) << 20)];
    if (s.frame != frame)
    {
      s.last = s.frame + 1 == frame ? s.now : 0;
      s.now = 0;
      s.frame = frame;
    }
    ++s.now;
    if (s.now <= s.last || s.logged >= 12 || total >= 1500 || frame < 600)
    {
      return;
    }
    ++s.logged;
    ++total;
    std::string text = fmt::format("pdz_pt_flash probe: frame {} caller {:08X} ps {:016X} vs {:016X} blend {:08X} depth {:08X} prim {} count {} / {} "
                                   "user_data {} data {:08X} stride {}",
                                   frame, r.caller, ps_hash, vs_hash, blend, depth, prim, vertex_count, draw_count, user_data ? 1 : 0, data, stride);
    if (user_data && base && data && stride >= 12 && stride <= 128 && vertex_count)
    {
      for (uint32_t v = 0; v < std::min(vertex_count, 4u); ++v)
      {
        const uint8_t *p = base + data + v * stride;
        text += fmt::format(" | v{} ({:.2f} {:.2f} {:.2f})", v, LoadBeF(p), LoadBeF(p + 4), LoadBeF(p + 8));
        for (uint32_t i = 12; i + 4 <= stride; i += 4)
        {
          uint32_t w;
          std::memcpy(&w, p + i, 4);
          w = _byteswap_ulong(w);
          text += fmt::format(" {:08X}", w);
        }
      }
    }
    if (user_data && base && data && stride == 24 && vertex_count && dev_ptr)
    {
      // the packed particle format (16-bit pieces): every quad's first vertex, up to 6 quads, as big-endian shorts
      text += " | shorts";
      for (uint32_t v = 0; v < std::min(vertex_count, 24u); v += 4)
      {
        const uint8_t *p = base + data + v * stride;
        text += " [";
        for (uint32_t i = 0; i < 12; ++i)
        {
          text += fmt::format("{}{}", i ? " " : "", int16_t((uint16_t(p[2 * i]) << 8) | p[2 * i + 1]));
        }
        text += "]";
      }
      const uint8_t *vc = dev_ptr + shadow::dev::kVsAluConstants, *pc = dev_ptr + shadow::dev::kPsAluConstants;
      text += fmt::format(" | vs c6 {:.5f} {:.5f} {:.5f} {:.5f} c8 {:.5f} {:.5f} | ps c0 {:.4f} {:.4f} {:.4f} {:.4f}", LoadBeF(vc + 96), LoadBeF(vc + 100),
                          LoadBeF(vc + 104), LoadBeF(vc + 108), LoadBeF(vc + 128), LoadBeF(vc + 132), LoadBeF(pc), LoadBeF(pc + 4), LoadBeF(pc + 8),
                          LoadBeF(pc + 12));
    }
    if (dev_ptr)
    {
      text += " | vs c0..c3:";
      for (uint32_t i = 0; i < 16; ++i)
      {
        text += fmt::format(" {:.3f}", LoadBeF(dev_ptr + shadow::dev::kVsAluConstants + 4 * i));
      }
    }
    REXLOG_INFO("{}", text);
  }
  void CensusDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, uint64_t vs_hash, uint32_t blend,
                  uint32_t depth, bool alpha_test, uint32_t count, uint32_t rt_count, uint32_t shape)
  {
    const uint64_t frame = dev.frame_index();
    if (frame != g_census_frame)
    {
      g_census_frame = frame;
      if (++g_census_frames % 600 == 0)
      {
        CensusWrite();
      }
    }
    if (IsMaterialProgram(ps_hash))
    {
      g_census_mat_frame = frame;
    }
    auto [it, fresh] = g_census.try_emplace(ps_hash);
    CensusRow &c = it->second;
    if (fresh)
    {
      c.vs = vs_hash;
      c.blend = blend;
      c.depth = depth;
      c.alpha_test = alpha_test;
      c.rt_count = rt_count;
      c.shape = shape;
      for (uint32_t i = 0; i < 16; ++i)
      {
        const FetchDecoded fd = DecodeFetch(r.fetch_be + i * shadow::dev::kFetchConstantBytes);
        if (fd.type != 2 || fd.base_address == 0)
        {
          continue;
        }
        const HostTexture *m = Textures::Get().FindMirror(fd);
        c.textures += fmt::format("{}{}:{}({}x{}{})", c.textures.empty() ? "" : " ", i,
                                  m ? "M" : fd.dimension == 3 ? "C" : fd.dimension == 2 ? "3" : fd.stacked ? "S" : "2", fd.width, fd.height,
                                  fd.depth > 1 ? fmt::format("x{}", fd.depth) : std::string());
      }
    }
    ++c.draws;
    c.max_count = std::max(c.max_count, count);
    c.after += g_census_mat_frame == frame ? 1 : 0;
    c.vertices += count;
    for (uint32_t &cl : c.callers)
    {
      if (cl == r.caller)
      {
        break;
      }
      if (cl == 0)
      {
        cl = r.caller;
        break;
      }
    }
  }
  std::string MaterialText(uint64_t geometry_key)
  {
    const auto it = g.mats.find(geometry_key);
    if (it == g.mats.end())
    {
      return "no material known (not drawn by Rare's material pass yet)";
    }
    const Material &m = it->second;
    std::string s = fmt::format("material program {:016X}, albedo {}", m.ps,
                                m.mode == 1 ? fmt::format("a colour {:.2f} {:.2f} {:.2f}", m.col[0], m.col[1], m.col[2])
                                            : m.tint ? fmt::format("a texture, tint {:.2f} {:.2f} {:.2f}", m.col[0], m.col[1], m.col[2])
                                                     : std::string("a texture"));
    if (m.spec_kind == 0xFF)
    {
      s += ", no specular term found";
    }
    else if (m.spec_kind == 0)
    {
      s += fmt::format(", specular colour {:.3f} {:.3f} {:.3f} x strength {:.2f} (own) x {:.2f} (level)", m.spec_col[0],
                       m.spec_col[1], m.spec_col[2], m.spec_own, m.spec_level);
    }
    else
    {
      s += fmt::format(", specular MAP (colour x its alpha) x level {:.2f}", m.spec_level);
    }
    s += m.env_kind == 0xFF ? std::string(", NO environment term")
         : m.env_kind == 0  ? fmt::format(", environment term weight {:.3f} {:.3f} {:.3f}", m.env_col[0], m.env_col[1], m.env_col[2])
         : m.env_kind == 1  ? std::string(", environment term weighted by a mask map")
                            : std::string(", environment term (weight 1)");
    if (m.glow)
    {
      s += fmt::format(", glow map x {:.2f} {:.2f} {:.2f}", m.glow_col[0], m.glow_col[1], m.glow_col[2]);
    }
    return s;
  }
  // (Wed 16 Dec, part C) the meshes drawn for a character or a third-person gun, with the frame they were last drawn in. The
  // renderer's thread only. The same key finds the mesh in the material pass and in the traced scene's records
  static KeyMap<uint64_t> g_person_keys;
  KeyMap<uint8_t> g_body_coat_keys; // (Thu 17 Dec) 1 skin whose highlight map has a mask (lips), 2 a head's small parts (eyes), 3 the first-person hands' skin (nails)
  bool PersonRuleOn() { return WedW() != 0u; }
  static KeyMap<uint8_t> g_gun_keys; // (Fri 18 Dec, item H) those that are guns
  static KeyMap<uint8_t> g_head_keys; // (Sat 19 Dec night) those that are part of a head
  static KeyMap<uint8_t> g_club_keys; // (Sun 20 Dec, part A) those of Jo's club outfit
  void NotePerson(uint64_t key, uint64_t frame, bool gun, bool head, bool club)
  {
    if (club)
    {
      g_club_keys[key] = 1;
    }
    if (head)
    {
      g_head_keys[key] = 1;
    }
    if (g_person_keys.size() > 20000)
    {
      g_person_keys.clear();
      g_gun_keys.clear();
      g_head_keys.clear();
      g_club_keys.clear();
    }
    if (gun)
    {
      g_gun_keys[key] = 1;
    }
    g_person_keys[key] = frame;
  }
  static bool PersonMesh(uint64_t key, uint64_t frame)
  {
    const auto it = g_person_keys.find(key);
    return it != g_person_keys.end() && frame <= it->second + 2u;
  }
  static float g_lantern_hue[3] = {}; // (Fri 18 Dec night, item G2) pdz_pt_bulb_lamp_hue_Fri18Dec; 0 = no such hue on this level
  static constexpr uint64_t kBeltProgram = 0xBB0CAAE300B8DAF3ull;  // "sh_belts": the suits' belts and buckles (also on guns)
  static constexpr uint64_t kStripProgram = 0xD80A41C0D3B4490Cull; // cut-out strips: hair, and (128 x 128 colour map, format 19) Jo's necklace
  const std::string &SayProgram() { return REXCVAR_GET(pdz_pt_say_program_Fri18Dec); }
  bool PersonKeepsPicture(uint64_t ps_hash, uint64_t key, uint64_t frame)
  {
    if (REXCVAR_GET(pdz_pt_char_trace_room_Fri18Dec) && !REXCVAR_GET(pdz_pt_char_rare_floor_Fri18Dec))
    {
      return false;
    }
    if ((WedW() & 1u) == 0u || FindEnv(ps_hash) == nullptr || !PersonMesh(key, frame))
    {
      return false;
    }
    // (Mon 21 Dec night, C4: pdz_pt_held_gun_room_Mon21Dec) a held gun: the real room alone, by Rare's weight
    if (REXCVAR_GET(pdz_pt_held_gun_room_Mon21Dec) && REXCVAR_GET(pdz_pt_char_trace_room_Fri18Dec) && g_gun_keys.find(key) != g_gun_keys.end())
    {
      return false;
    }
    // (Fri 18 Dec night) belts and buckles: the real room, not the picture
    return !REXCVAR_GET(pdz_pt_char_trace_room_Fri18Dec) || ps_hash != kBeltProgram || g_gun_keys.find(key) != g_gun_keys.end();
  }
  // (Sun 20 Dec, the owner: "it looks like the stock cube map", and "I don't want to lose" f53's materials) a suit's or armour's painted
  // picture gives its light only, no shapes; the shapes are the real room's. Not guns, heads, eyes
  bool PersonSoftPicture(uint64_t ps_hash, uint64_t key)
  {
    return REXCVAR_GET(pdz_pt_char_picture_soft_Sun20Dec) && REXCVAR_GET(pdz_pt_char_mirror_Sun20Dec) && REXCVAR_GET(pdz_pt_char_trace_room_Fri18Dec) &&
           g_gun_keys.find(key) == g_gun_keys.end() && g_head_keys.find(key) == g_head_keys.end() && ps_hash != 0x0A82EBB8AEAA55E6ull && ps_hash != 0x7B81CAFC754F9324ull;
  }
  // (Sun 20 Dec, the owner: the RCP-90's glass back to Rare's own material) his four programs for it, on a gun only
  bool GunPaneRare(uint64_t ps_hash, bool gun)
  {
    return gun && REXCVAR_GET(pdz_pt_rcp_glass_rare_Sun20Dec) &&
           (ps_hash == 0x173C0B0E73D1B33Eull || ps_hash == 0xD249E1D70908CD25ull || ps_hash == 0x982FC33FDF1205B2ull || ps_hash == 0xBE9220E0B2D84DE5ull);
  }
  int EnvSlotOff(uint64_t ps_hash)
  {
    if (!FullOn() || !REXCVAR_GET(pdz_pt_full_reflections_Thu03Dec) ||
        !REXCVAR_GET(pdz_pt_full_replace_fake_reflection_Thu03Dec) || RarePictureOn()) // (Sat 12 Dec: Rare's picture stays, the traced one steps back)
    {
      return -1;
    }
    const int32_t view = REXCVAR_GET(pdz_pt_full_view_Thu03Dec);
    if (view == 1 || view == 2 || view == 4 || view == 6 || view == 14 || view == 20)
    {
      return -1; // (no traced reflection in these views: Rare's stays)
    }
    if (GlassRareOn() && RareGlassProgram(ps_hash))
    {
      return -1; // (Mon 14 Dec: Rare's own glass keeps its painted picture)
    }
    const EnvProgram *ep = FindEnv(ps_hash);
    return ep ? int(ep->slot) : -1;
  }
  bool RareViewSpace() { return FullOn() && REXCVAR_GET(pdz_pt_full_rare_view_space_Thu03Dec); }
  bool BehindCameraOn() { return FullOn() && REXCVAR_GET(pdz_pt_full_behind_camera_Thu03Dec); }
  void Fog(float out[2])
  {
    out[0] = std::isfinite(g.fog[0]) ? g.fog[0] : 0.0f;
    out[1] = std::isfinite(g.fog[1]) ? g.fog[1] : 0.0f;
  }
  void FogColour(float out[3])
  {
    for (int i = 0; i < 3; ++i)
    {
      out[i] = std::isfinite(g.fog_colour[i]) ? std::clamp(g.fog_colour[i], 0.0f, 4.0f) : 0.0f;
    }
  }
  float WholeLevelMetres() { return float(REXCVAR_GET(pdz_pt_full_whole_level_m_Thu03Dec)); }
  int32_t PhotoFrames() { return REXCVAR_GET(pdz_pt_photo_Wed02Dec); }
  bool RealtimeOn() { return REXCVAR_GET(pdz_pt_realtime_Wed02Dec); }
  bool EmissiveOn() { return REXCVAR_GET(pdz_pt_emissive_lights_Wed02Dec); }
  bool LightInfo(uint32_t i, float pos[3], float col[3])
  {
    if (i >= g.lights_used.size())
    {
      return false;
    }
    std::memcpy(pos, g.lights_used[i].pos, 12);
    std::memcpy(col, g.lights_used[i].col, 12);
    return true;
  }
  float FillScale()
  {
    const std::string &s = REXCVAR_GET(pdz_pt_rare_fill_lights_Wed02Dec);
    return s == "off" ? 0.0f : s == "half" ? 0.5f : 1.0f;
  }
  void PhotoEnd() { REXCVAR_SET(pdz_pt_photo_Wed02Dec, 0); }
  bool WantedAtStart()
  {
    if (g.at_start < 0)
    {
      g.at_start = On() || FullWanted() ? 1 : 0; // (Wed 16 Dec: also while the programs are still being made)
    }
    return g.at_start == 1;
  }
  int32_t DebugView() { return REXCVAR_GET(pdz_pt_debug_Wed02Dec); }
  bool BounceOn() { return REXCVAR_GET(pdz_pt_bounce_Wed02Dec); }
  float BounceStrength() { return float(REXCVAR_GET(pdz_pt_bounce_strength_Wed02Dec)); }
  int32_t BounceRays() { return std::clamp<int32_t>(REXCVAR_GET(pdz_pt_bounce_rays_Wed02Dec), 1, 8); }
  bool FollowLights() { return REXCVAR_GET(pdz_pt_dlss_follow_Sat05Dec); }
  // (Thu 10 Dec, p38) in the preset: gate PASS + 14-level PROTECT (only the Mansion lantern pools change)
  bool FlickerStillOn() { return FullOn() && REXCVAR_GET(pdz_pt_flicker_still_Sun13Dec); }
  bool FlickerFlatOn() { return FullOn() && REXCVAR_GET(pdz_pt_flicker_flat_Sun13Dec); }
  bool NearCheapOn() { return FullOn() && (REXCVAR_GET(pdz_pt_near_cheap_Sun13Dec) || Recommended("pdz_pt_near_cheap_Sun13Dec")); } // (Sun 13 Dec overnight, Fix 1; TEST preset)
  bool GunPaneMotionOn() { return FullOn() && REXCVAR_GET(pdz_pt_gun_pane_motion_Wed16Dec); }
  bool RrSeeThroughNearOn() { return FullOn() && REXCVAR_GET(pdz_pt_rr_seethrough_near_Sun13Dec); }
  bool FlickerShareOn() { return FullOn() && (REXCVAR_GET(pdz_pt_flicker_share_Sun13Dec) || Recommended("pdz_pt_flicker_share_Sun13Dec")); } // (Sun 13 Dec evening, in the preset: f26)
  bool FlickerAfterRrOn()
  {
    return FullOn() && (REXCVAR_GET(pdz_pt_lamp_flicker_after_rr_Thu10Dec) || Recommended("pdz_pt_lamp_flicker_after_rr_Thu10Dec"));
  }
  bool FlickerLampZoneOn() { return REXCVAR_GET(pdz_pt_flicker_lamp_zone_Tue22Dec); }
  int FlickerTest() { return std::clamp(REXCVAR_GET(pdz_pt_flicker_test_Wed23Dec), 0, 31) | (REXCVAR_GET(pdz_pt_flicker_flat_step_Wed23Dec) ? 0 : 32) | (REXCVAR_GET(pdz_pt_flicker_lanterns_only_Fri25Dec) ? 64 : 0); } // (Fri 25 Dec: bit 64, the flat step for lanterns only) // (testing, T2 item C) // (Tue 22 Dec night, T2 item C)
  bool AnimatedFollow() { return REXCVAR_GET(pdz_pt_dlss_animated_Sat05Dec); }
  bool FollowPatterns() { return FollowLights() && REXCVAR_GET(pdz_pt_rr_follow_patterns_Tue08Dec); }
  bool FollowSunPattern() { return FollowLights() && REXCVAR_GET(pdz_pt_rr_follow_sun_pattern_Tue08Dec); }
  bool LogOn() { return REXCVAR_GET(pdz_pt_log_Wed02Dec); }
  float LightExponent()
  {
    return FullOn() && REXCVAR_GET(pdz_pt_full_real_light_Sat05Dec) ? 2.2f * 0.858f : 0.0f; // (the screen's curve times the game's own)
  }
  const std::vector<uint32_t> &FrameFlags() { return g_flag_words; }
  int32_t TurnLog() { return REXCVAR_GET(pdz_pt_full_turn_log_Sat05Dec); }
  void LightSums(float out[4]) { std::memcpy(out, g_light_sums, sizeof(g_light_sums)); }

  bool IsCutoutProgram(uint64_t ps_hash) { return FindCutout(ps_hash) != nullptr; }
  // (Sat 5 Dec, night) where the three single-pass cut-out programs are drawn (none reached the traced scene's capture)
  void NoteSinglePassDraw(uint64_t ps_hash, uint32_t rt_count, uint32_t rt_w, uint32_t rt_h, uint32_t ds_w, uint32_t ds_h, float vp_w, float vp_h,
                          uint32_t depthcontrol, uint32_t blend)
  {
    if (!LogOn() || !REXCVAR_GET(pdz_pt_single_pass_cut_Sat05Dec))
    {
      return;
    }
    bool ours = false;
    for (const CutoutProgram &p : kPtCutoutSinglePass)
    {
      ours |= p.hash == ps_hash;
    }
    if (!ours)
    {
      return;
    }
    static std::vector<std::tuple<uint64_t, uint32_t, uint32_t, uint32_t, uint32_t>> said;
    const auto k = std::make_tuple(ps_hash, rt_w, ds_w, depthcontrol, uint32_t(vp_w));
    if (said.size() < 24 && std::find(said.begin(), said.end(), k) == said.end())
    {
      said.push_back(k);
      REXLOG_INFO("pdz_pt_full: single-pass program {:016X} drawn: {} targets, first {}x{}, depth {}x{}, viewport {:.0f}x{:.0f}, depthcontrol "
                  "{:08X}, blend {:08X}", ps_hash, rt_count, rt_w, rt_h, ds_w, ds_h, vp_w, vp_h, depthcontrol, blend);
    }
  }
  // (Sat 5 Dec, evening, testing) decals: a blended draw without depth write in the main view. surface = into the two
  // surface buffers (the decal itself); else a colour draw, counted when it is the same piece as a decal of this frame
  bool DecalLogOn() { return On() && REXCVAR_GET(pdz_pt_decal_log_Sat05Dec); }
  void NoteDecalDraw(uint64_t geometry_key, uint64_t ps_hash, bool surface, uint64_t frame, uint32_t blend, bool material_program)
  {
    struct Seen
    {
      uint64_t ps, frame;
      bool twin;
    };
    struct Pair
    {
      uint64_t decal, colour;
      uint32_t blend;
      bool material;
      uint64_t draws;
    };
    static std::unordered_map<uint64_t, Seen> s_keys; // (the renderer's thread)
    static std::vector<Pair> s_pairs;
    static uint64_t s_decals = 0, s_alone = 0, s_said = ~0ull, s_with_mat = 0;
    static std::vector<std::pair<uint64_t, uint64_t>> s_mat_ps; // the material programs of decal pieces that have a material
    if (s_said == ~0ull)
    {
      s_said = frame;
    }
    if (surface)
    {
      ++s_decals;
      // (does the decal's own piece have a material from Rare's material pass, i.e. is it drawn there too, not blended?)
      if (const auto mi = g.mats.find(geometry_key); mi != g.mats.end() && frame - mi->second.frame < 4)
      {
        ++s_with_mat;
        auto q = std::find_if(s_mat_ps.begin(), s_mat_ps.end(), [&](const auto &e) { return e.first == mi->second.ps; });
        if (q == s_mat_ps.end() && s_mat_ps.size() < 64)
        {
          s_mat_ps.emplace_back(mi->second.ps, 0);
          q = s_mat_ps.end() - 1;
        }
        if (q != s_mat_ps.end())
        {
          ++q->second;
        }
      }
      if (s_keys.size() > 50000)
      {
        s_keys.clear();
      }
      Seen &k = s_keys[geometry_key];
      // (counted when the piece is next drawn as a decal in a later frame: its earlier frame had no colour draw after it)
      s_alone += k.ps != 0 && k.frame != frame && !k.twin ? 1u : 0u;
      k = Seen{ps_hash, frame, k.ps != 0 && k.frame == frame && k.twin};
    }
    else if (const auto it = s_keys.find(geometry_key); it != s_keys.end() && it->second.frame == frame)
    {
      it->second.twin = true;
      auto p = std::find_if(s_pairs.begin(), s_pairs.end(), [&](const Pair &q) { return q.decal == it->second.ps && q.colour == ps_hash && q.blend == blend; });
      if (p == s_pairs.end() && s_pairs.size() < 256)
      {
        s_pairs.push_back(Pair{it->second.ps, ps_hash, blend, material_program, 0});
        p = s_pairs.end() - 1;
      }
      if (p != s_pairs.end())
      {
        ++p->draws;
      }
    }
    if (frame - s_said > 600 && s_decals != 0)
    {
      s_said = frame;
      std::sort(s_pairs.begin(), s_pairs.end(), [](const Pair &a, const Pair &b) { return a.draws > b.draws; });
      std::string t;
      for (size_t i = 0; i < s_pairs.size() && i < 16; ++i)
      {
        t += fmt::format(" | decal {:016X} then colour {:016X} (blend {:08X}{}): {} draws", s_pairs[i].decal, s_pairs[i].colour, s_pairs[i].blend,
                         s_pairs[i].material ? ", a material program the tracer knows" : "", s_pairs[i].draws);
      }
      std::sort(s_mat_ps.begin(), s_mat_ps.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
      std::string mt;
      for (size_t i = 0; i < s_mat_ps.size() && i < 8; ++i)
      {
        mt += fmt::format(" {:016X} x{}", s_mat_ps[i].first, s_mat_ps[i].second);
      }
      REXLOG_INFO("pdz_pt: decals: {} of the {} decal draws are of a piece that Rare's material pass draws too (its material program:{})",
                  s_with_mat, s_decals, mt);
      s_with_mat = 0;
      s_mat_ps.clear();
      REXLOG_INFO("pdz_pt: decals: {} decal draws since the last line; {} times a decal piece came again whose earlier frame had NO blended "
                  "colour draw on the same piece (pieces drawn once are not in this number); {} program pairs:{}",
                  s_decals, s_alone, s_pairs.size(), t);
      s_decals = s_alone = 0;
      s_pairs.clear();
    }
  }
  // (Sat 5 Dec, evening) does this draw of a cut-out program kill pixels at all? The surface programs of the table: yes, as
  // before. A single-pass program's test is "alpha below -c[31].w": with that value at 0 or below nothing is killed, and
  // the piece stays solid (its texture's alpha then means something else)
  bool CutoutLive(uint64_t ps_hash, const uint8_t *ps_constants_be)
  {
    for (const CutoutProgram &p : kPtCutoutSinglePass)
    {
      if (p.hash == ps_hash)
      {
        const float ref = ps_constants_be ? -LoadBeF(ps_constants_be + 16u * 31u + 12u) : 0.0f;
        // the rays cut at alpha 0.5 (PtCandidate). A piece counts as a cut-out only where Rare's own threshold is near
        // that: with a small one ("kill only the fully clear texels") Rare draws the piece nearly solid, and a cut at 0.5
        // would take it away from the rays
        const bool live = ref >= 0.25f && ref <= 0.75f;
        if (LogOn())
        {
          static std::vector<std::pair<uint64_t, int>> said;
          const std::pair<uint64_t, int> k{ps_hash, int(std::clamp(ref, -1.0f, 2.0f) * 16.0f)};
          if (said.size() < 64 && std::find(said.begin(), said.end(), k) == said.end())
          {
            said.push_back(k);
            REXLOG_INFO("pdz_pt_full: single-pass cut-out program {:016X}: Rare kills pixels with alpha below {:.3f} ({})", ps_hash, ref,
                        live ? "cut out for the rays by that texture's alpha at 0.5"
                             : ref > 0.0f ? "NOT near 0.5: left solid for the rays" : "nothing is killed: solid");
          }
        }
        return live;
      }
    }
    return true;
  }
  static uint32_t CaptureMeshUv(uint64_t ps_hash)
  {
    // (day) a cut-out program: the coordinate of the texture it cuts by (the rays ask that texture's alpha)
    if (const CutoutProgram *c = FindCutout(ps_hash); c && CutoutsOn())
    {
      return c->interp;
    }
    const GbufferUv *it = FindRow(kPtGbufferUv, kPtGbufferUvMore, ps_hash);
    return it ? it->interp : 0u;
  }

  // bits 0-7 the mesh UV's interpolator, bits 8-15 the view-space normal's + 1 (0 = none known)
  uint32_t CaptureUv(uint64_t ps_hash)
  {
    const GbufferUv *it = FindRow(kPtGbufferNormal, kPtGbufferNormalMore, ps_hash);
    return CaptureMeshUv(ps_hash) | (FullOn() && it ? (uint32_t(it->interp) + 1u) << 8 : 0u);
  }

  uint64_t GeometryKey(const shadow::DrawRecord &r)
  {
    // stream 0 only: the G-buffer and the material pass may bind other streams differently
    const uint32_t parts[9] = {r.index_buffer, r.streams[0].vb, r.streams[0].offset, uint32_t(r.kind), r.a[0], r.a[1], r.a[2], r.a[3], r.a[4]};
    return XXH3_64bits(parts, sizeof(parts));
  }

  int32_t CasterTexels() { return REXCVAR_GET(pdz_pt_full_shadow_piece_texels_Sat05Dec); }
  bool ShadowPiecesOn() { return StaticLevelOn() && REXCVAR_GET(pdz_pt_full_shadow_pieces_Fri04Dec); }
  // the traced scene is about to gather the level's shadow-only pieces (written by the renderer, read by the drawer's hook)
  std::atomic<bool> g_casters_wanted{false};
  void SetCastersWanted(bool on) { g_casters_wanted.store(on, std::memory_order_relaxed); }
  bool CastersWanted() { return ShadowPiecesOn() && g_casters_wanted.load(std::memory_order_relaxed); }
  // Rare's depth programs for the level all end in the position times the light's matrix (constants 7 to 10), one program a
  // vertex layout. This one moves the vertices first (branches in the wind): its trees are in the traced scene as drawn.
  bool DirectionalCasterProgram(uint64_t vs_hash) { return uint32_t(vs_hash >> 32) != 0x0A5DA82Au; }
  // (Tue 8 Dec, pdz_pt_sun_rare_casters_Tue08Dec) the pieces Rare draws into its shadow maps on this level (any program,
  // alpha-tested ones and the wind-moved trees too), emptied when a level is loaded. The renderer's thread only.
  // (in the recommended set from p35, Tue 8 Dec 00:05: proven at Datacore, no leak at the Rooftops looks)
  // (p37, Wed 9 Dec, the owner 17:59, item 3) NOT in the preset: it exempts everything missing from Rare's caster list from
  // stopping the sun; the proper fix exempts only what Rare keeps out of its sun
  static bool SunCastersOn() { return REXCVAR_GET(pdz_pt_sun_rare_casters_Tue08Dec); }
  // (p37, Wed 9 Dec, the owner 17:59, item 3) Rare's shadow-map answer is NOT in the preset either: a raster fallback; testing only
  static bool SunCastersRareMapOn() { return SunCastersOn() && REXCVAR_GET(pdz_pt_sun_casters_rare_map_Wed09Dec); }
  namespace
  {
    KeySet g_sun_casters;
    // a piece's main-view frames that came with a shadow map of Rare's (within 2 frames): Rare had the chance to cast it.
    // Rare's map holds only the pieces near the camera, so a piece never in view near the camera is never judged
    struct SunSeen
    {
      uint32_t last = 0, frames = 0;
    };
    KeyMap<SunSeen> g_sun_seen;
    uint32_t g_sun_casters_gen = 0xFFFFFFFEu;
    uint64_t g_sun_casters_log = 0, g_sun_map_frame = 0;
    constexpr uint32_t kSunJudgedFrames = 60;
    void SunCastersLevel()
    {
      if (const uint32_t gen = StaticGeneration(); gen != g_sun_casters_gen)
      {
        g_sun_casters.clear();
        g_sun_seen.clear();
        g_sun_casters_gen = gen;
      }
    }
  }
  bool SunBlockerLogOn();
  int32_t SunChainLog() { return FullOn() ? REXCVAR_GET(pdz_pt_sun_chain_log_Sat12Dec) : 0; } // (Sat 12 Dec, testing)
  void NoteSunCaster(uint64_t key, uint64_t frame)
  {
    if (!SunCastersOn() && !SunBlockerLogOn() && SunChainLog() == 0) // (Fri 11 Dec: the blocker log reads the record too; the trace reads it only with SunCastersOn)
    {
      return;
    }
    SunCastersLevel();
    g_sun_map_frame = frame;
    if (g_sun_casters.size() < 1000000)
    {
      g_sun_casters.insert(key);
    }
  }
  // (Fri 11 Dec, item 2d, testing: pdz_pt_wind_census_Fri11Dec) the wind-moved pieces of Rare's sun shadow map, and the
  // main-view draws of the same pieces (by geometry key), summed by vertex program and logged every 300 frames
  namespace
  {
    std::unordered_set<uint64_t> g_wind_keys;
    uint32_t g_wind_gen = 0xFFFFFFFEu;
    struct ShadowRow
    {
      uint64_t draws = 0, tris = 0, unmarked = 0;
    };
    std::unordered_map<uint64_t, ShadowRow> g_wind_shadow_rows;
    struct WindRow
    {
      uint64_t draws = 0, tris = 0, rooms = 0, objects = 0;
      uint32_t reserved = 0, pt_info = 0;
    };
    std::unordered_map<uint64_t, WindRow> g_wind_rows;
    uint64_t g_wind_first = 0, g_wind_caster_draws = 0, g_wind_caster_tris = 0;
  } // namespace
  void NoteWindPiece(uint64_t key, uint64_t vs_hash, bool shadow_map, uint32_t reserved, uint32_t pt_info, uint32_t tris, uint64_t frame)
  {
    if (!REXCVAR_GET(pdz_pt_wind_census_Fri11Dec))
    {
      return;
    }
    if (const uint32_t gen = StaticGeneration(); gen != g_wind_gen)
    {
      g_wind_keys.clear();
      g_wind_gen = gen;
    }
    if (g_wind_first == 0)
    {
      g_wind_first = frame;
    }
    if (shadow_map)
    {
      // (take 3) every shadow-map draw by vertex program too (bit 16 of reserved: not marked as the level's own model)
      ShadowRow &sr = g_wind_shadow_rows[vs_hash];
      ++sr.draws;
      sr.tris += tris;
      sr.unmarked += (reserved & 0x10000u) ? 1u : 0u;
      if (uint32_t(vs_hash >> 32) == 0x0A5DA82Au)
      {
        if (g_wind_keys.size() < 100000)
        {
          g_wind_keys.insert(key);
        }
        ++g_wind_caster_draws;
        g_wind_caster_tris += tris;
      }
    }
    // (take 2: the shadow-map mark is the level's own model only; Outpost's palms are model objects) the main view also
    // counts every draw by the wind program and every model object's draw, by vertex program (the 8 largest logged)
    else if (g_wind_keys.count(key) != 0 || uint32_t(vs_hash >> 32) == 0x0A5DA82Au || (pt_info & 0xFFFu) != 0)
    {
      WindRow &w = g_wind_rows[vs_hash];
      ++w.draws;
      w.tris += tris;
      w.rooms += (reserved & 0x8000u) ? 1u : 0u;
      w.objects += (pt_info & 0xFFFu) ? 1u : 0u;
      w.reserved = reserved;
      w.pt_info = pt_info;
    }
    if (frame - g_wind_first >= 300)
    {
      const double n = double(frame - g_wind_first);
      std::string t;
      std::vector<std::pair<uint64_t, WindRow>> rows(g_wind_rows.begin(), g_wind_rows.end());
      std::sort(rows.begin(), rows.end(), [](const auto &x, const auto &y) { return x.second.tris > y.second.tris; });
      if (rows.size() > 8)
      {
        rows.resize(8);
      }
      for (const auto &[vs, w] : rows)
      {
        t += fmt::format(" | main-view vs {:016X}: {:.1f} draws {:.0f} triangles a frame, rooms {:.0f}%, model objects {:.0f}%, last reserved {:08X} pt_info {:08X}",
                         vs, double(w.draws) / n, double(w.tris) / n, 100.0 * double(w.rooms) / double(std::max<uint64_t>(w.draws, 1)),
                         100.0 * double(w.objects) / double(std::max<uint64_t>(w.draws, 1)), w.reserved, w.pt_info);
      }
      std::string st;
      std::vector<std::pair<uint64_t, ShadowRow>> srows(g_wind_shadow_rows.begin(), g_wind_shadow_rows.end());
      std::sort(srows.begin(), srows.end(), [](const auto &x, const auto &y) { return x.second.tris > y.second.tris; });
      if (srows.size() > 8)
      {
        srows.resize(8);
      }
      for (const auto &[vs, w] : srows)
      {
        st += fmt::format(" | vs {:016X}: {:.1f} draws {:.0f} triangles a frame, not the level model {:.0f}%", vs, double(w.draws) / n,
                          double(w.tris) / n, 100.0 * double(w.unmarked) / double(std::max<uint64_t>(w.draws, 1)));
      }
      REXLOG_INFO("pdz_pt_wind_census: over {:.0f} frames, every draw into a square depth target (shadow maps) by vertex program:{}", n,
                  st.empty() ? std::string(" none") : st);
      g_wind_shadow_rows.clear();
      REXLOG_INFO("pdz_pt_wind_census: over {:.0f} frames: wind program in Rare's sun shadow map {:.1f} draws {:.0f} triangles a frame, {} pieces "
                  "(this level); the same pieces in the main view:{}",
                  n, double(g_wind_caster_draws) / n, double(g_wind_caster_tris) / n, g_wind_keys.size(), t.empty() ? std::string(" none") : t);
      g_wind_rows.clear();
      g_wind_first = frame;
      g_wind_caster_draws = g_wind_caster_tris = 0;
    }
  }
  // (Fri 11 Dec, item 2a, testing) the sun's blockers at the turn probe's points (pdz_pt_sun_blocker_log_Fri11Dec)
  static bool SunPassListed(uint64_t key); // (defined below)
  bool SunBlockerLogOn() { return FullOn() && REXCVAR_GET(pdz_pt_sun_blocker_log_Fri11Dec); }
  void NoteSunBlocker(uint64_t key, bool is_static, uint32_t points, uint64_t frame)
  {
    static std::unordered_map<uint64_t, std::pair<uint32_t, bool>> s_rows;
    static uint64_t s_first = 0;
    static uint32_t s_probes = 0;
    if (s_first == 0)
    {
      s_first = frame;
    }
    if (key != 0)
    {
      auto &r = s_rows[key];
      r.first += points;
      r.second = is_static;
    }
    else
    {
      ++s_probes; // (key 0: one probe read back)
    }
    if (frame - s_first < 120)
    {
      return;
    }
    std::vector<std::pair<uint64_t, std::pair<uint32_t, bool>>> rows(s_rows.begin(), s_rows.end());
    std::sort(rows.begin(), rows.end(), [](const auto &x, const auto &y) { return x.second.first > y.second.first; });
    std::string t;
    for (size_t i = 0; i < rows.size() && i < 16; ++i)
    {
      const auto &[k, r] = rows[i];
      const char *map = g_sun_casters.count(k) != 0 ? ", in Rare's sun map" : ", NOT in Rare's sun map";
      t += fmt::format(" | {:016X}: {} points, {}{}{}", k, r.first, r.second ? "static" : "per frame", map,
                       SunPassListed(k) ? ", passed" : "");
    }
    REXLOG_INFO("pdz_pt_sun_blocker_log: over {} probes, the pieces stopping the sun's traced shadow ray at the probe's points "
                "(most points first):{}", s_probes, t.empty() ? std::string(" none") : t);
    s_rows.clear();
    s_probes = 0;
    s_first = frame;
  }
  // (Sat 12 Dec, testing: the Datacore sun, pdz_pt_sun_chain_log_Sat12Dec) every piece the sun's ray crosses at the turn probe's
  // points, nearest first. key 0 = one probe read back at this depth: points = the sun-facing points, dist_sum = those with
  // fewer blockers than this depth + 1 (the ray is clear past them)
  // one of Rare's model objects among them: its pool slot is handed to the object watcher (pt_objects_Thu03Dec.cpp), which logs what it is
  namespace { std::atomic<uint32_t> g_describe_slots[8]; }
  void AskSlotDescribed(uint32_t slot1)
  {
    for (auto &d : g_describe_slots)
    {
      uint32_t none = 0;
      if (d.load(std::memory_order_relaxed) == slot1 || d.compare_exchange_strong(none, slot1, std::memory_order_relaxed))
      {
        return;
      }
    }
  }
  uint32_t SlotToDescribe(uint32_t n) { return n < 8 ? g_describe_slots[n].exchange(0, std::memory_order_relaxed) : 0u; }
  void NoteSunChain(uint64_t key, bool is_static, uint32_t flags, int32_t depth, uint32_t points, float dist_sum, uint64_t frame, uint32_t slot)
  {
    struct Row
    {
      uint32_t pts[16] = {}, n = 0, flags = 0, slot = 0;
      double dist = 0.0;
      bool st = false;
    };
    static std::unordered_map<uint64_t, Row> s_rows;
    static uint32_t s_facing[16] = {}, s_open[16] = {};
    static uint64_t s_first = 0;
    depth = std::clamp(depth, 0, 15);
    if (s_first == 0 || frame < s_first)
    {
      s_first = frame;
    }
    if (key != 0)
    {
      Row &r = s_rows[key];
      r.pts[depth] += points;
      r.n += points;
      r.dist += double(dist_sum);
      r.flags = flags;
      r.st = is_static;
      r.slot = slot;
    }
    else
    {
      s_facing[depth] += points;
      s_open[depth] += uint32_t(dist_sum + 0.5f);
    }
    if (frame - s_first < 600)
    {
      return;
    }
    std::string head;
    for (int i = 0; i < 16; ++i)
    {
      if (s_facing[i] != 0)
      {
        head += fmt::format(" {}:{:.0f}%", i + 1, 100.0 * double(s_facing[i] - std::min(s_open[i], s_facing[i])) / double(s_facing[i]));
      }
    }
    REXLOG_INFO("pdz_pt_sun_chain: over {} frames, {} pieces crossed by the sun's ray from the probe's sun-facing points; the share of points "
                "with at least N pieces between them and the sun, N:share ={} (N 1 = in shadow)", frame - s_first, s_rows.size(), head.empty() ? std::string(" none") : head);
    std::vector<std::pair<uint64_t, Row>> rows(s_rows.begin(), s_rows.end());
    std::sort(rows.begin(), rows.end(), [](const auto &x, const auto &y) { return x.second.n > y.second.n; });
    for (size_t i = 0; i < rows.size() && i < 48; ++i)
    {
      const auto &[k, r] = rows[i];
      std::string by;
      for (int d = 0; d < 16; ++d)
      {
        if (r.pts[d] != 0)
        {
          by += fmt::format(" {}:{}", d + 1, r.pts[d]);
        }
      }
      if ((r.slot & 0xFFFFu) != 0)
      {
        AskSlotDescribed(r.slot & 0xFFFFu);
      }
      REXLOG_INFO("pdz_pt_sun_chain: piece {:016X} {}{} flags {:08X}{}{}{}{}{}, {} Rare's shadow maps{}, mean {:.1f} m away, points by place in the row ={}",
                  k, r.st ? "kept level" : "this frame's", (r.slot & 0xFFFFu) != 0 ? fmt::format(" OBJECT in pool slot {}", (r.slot & 0xFFFFu) - 1u) : std::string(), r.flags, (r.flags & 512u) ? " GLASS" : "", (r.flags & 128u) ? " WATER" : "",
                  (r.flags & 32u) ? " cut-out" : "", (r.flags & 16u) ? " glow" : "", (r.flags & 0x08000000u) ? " SUN-PASSED" : "",
                  g_sun_casters.count(k) != 0 ? "IN" : "not in", SunPassListed(k) ? ", named to pass" : "", r.n ? r.dist / double(r.n) / 100.0 : 0.0, by);
    }
    s_rows.clear();
    std::memset(s_facing, 0, sizeof(s_facing));
    std::memset(s_open, 0, sizeof(s_open));
    s_first = frame;
  }
  void NoteSunViewPiece(uint64_t key, uint64_t frame)
  {
    if (!SunCastersOn() || frame > g_sun_map_frame + 2 || g_sun_seen.size() >= 1000000)
    {
      return;
    }
    SunCastersLevel();
    SunSeen &s = g_sun_seen[key];
    if (s.last != uint32_t(frame))
    {
      s.last = uint32_t(frame);
      ++s.frames;
    }
  }
  // (testing, the material readout) the piece's place in Rare's sun casters
  std::string SunCasterText(uint64_t key)
  {
    if (!SunCastersOn())
    {
      return {};
    }
    const auto it = g_sun_seen.find(key);
    const uint32_t f = it != g_sun_seen.end() ? it->second.frames : 0u;
    return g_sun_casters.count(key) != 0 ? fmt::format(" | sun: in Rare's shadow map (in view {} frames with it)", f)
           : f >= kSunJudgedFrames      ? fmt::format(" | sun: never in Rare's shadow map, in view {} frames with it: lets the sun through", f)
                                        : fmt::format(" | sun: not judged yet (in view {} frames with Rare's map)", f);
  }
  // (Thu 10 Dec, the owner 15:51 / 15:52) the readout's colour-map part: the piece's colour texture, its size and its CONTENT key
  // (the texture cache's identity, XXH3 of its first 4 KB: the same picture on every level), for pdz_pt_marble_textures_Thu10Dec
  std::string PieceTextureText(uint64_t key)
  {
    const auto it = g.mats.find(key);
    if (it == g.mats.end() || it->second.mode == 1)
    {
      return " | colour map -";
    }
    const FetchDecoded d = DecodeFetch(it->second.fetch);
    if (d.type != 2 || !d.base_address)
    {
      return " | colour map -";
    }
    const TextureView v = Textures::Get().Lookup(d);
    return fmt::format(" | colour map {}x{} format {} content {:016X}", d.width, d.height, d.format, v.texture ? v.texture->content_hash : 0ull);
  }
  // (Thu 10 Dec, pdz_pt_marble_tiles_Thu10Dec) the marble row for a piece whose colour texture's content is listed, else nullptr.
  // The row is the character table's kind of row (non-metal, F0 0.04, a roughness range), applied the same way
  static bool MarbleOn() { return FullOn() && REXCVAR_GET(pdz_pt_marble_tiles_Thu10Dec); }
  static const chars::Row *MarbleRowOf(const uint8_t *colour_fetch)
  {
    static std::string s_text = "\x01";
    static std::unordered_set<uint64_t> s_keys;
    static chars::Row s_row;
    const std::string text = REXCVAR_GET(pdz_pt_marble_textures_Thu10Dec);
    if (text != s_text)
    {
      s_text = text;
      s_keys.clear();
      std::string word;
      for (const char ch : text + " ")
      {
        if (std::isxdigit(static_cast<unsigned char>(ch)))
        {
          word += ch;
        }
        else if (!word.empty())
        {
          s_keys.insert(std::strtoull(word.c_str(), nullptr, 16));
          word.clear();
        }
      }
      s_row.group = "marble";
      s_row.note = "marble tiles (pdz_pt_marble_tiles_Thu10Dec)";
      s_row.kind = 1;
    }
    if (s_keys.empty() || !colour_fetch)
    {
      return nullptr;
    }
    const float lo = float(REXCVAR_GET(pdz_pt_marble_rough_lo_Thu10Dec)), hi = float(REXCVAR_GET(pdz_pt_marble_rough_hi_Thu10Dec));
    s_row.rough_lo = std::min(lo, hi);
    s_row.rough_hi = std::max(lo, hi);
    // (a fetch's content key is kept: one texture lookup per fetch, not per piece and frame)
    static std::unordered_map<uint64_t, uint64_t> s_content;
    static uint32_t s_calls = 0;
    if (s_content.size() > 8192 || ++s_calls % 1000000u == 0u) // (and now and then: a level change can reuse an address)
    {
      s_content.clear();
    }
    const uint64_t fk = XXH3_64bits(colour_fetch, shadow::dev::kFetchConstantBytes);
    auto c = s_content.find(fk);
    if (c == s_content.end())
    {
      const FetchDecoded d = DecodeFetch(colour_fetch);
      const TextureView v = d.type == 2 && d.base_address ? Textures::Get().Lookup(d) : TextureView{};
      c = s_content.emplace(fk, v.texture ? v.texture->content_hash : 0ull).first;
    }
    return c->second && s_keys.count(c->second) ? &s_row : nullptr;
  }
  // a kept-level piece that does not cast Rare's sun shadow: seen in the main view in 60 frames that had Rare's shadow map,
  // and never drawn into it
  // (Wed 9 Dec night) pdz_pt_sun_pass_listed_Wed09Dec: the named pieces (the list read again when the text changes)
  static bool SunDomePassOn() { return FullOn() && REXCVAR_GET(pdz_pt_sun_dome_pass_Fri11Dec); } // (testing until proven live; then the preset)
  static bool SunDomePassed(uint64_t key)
  {
    static std::string s_text = "\x01";
    static std::unordered_set<uint64_t> s_keys;
    const std::string text = REXCVAR_GET(pdz_pt_sun_dome_pieces_Fri11Dec);
    if (text != s_text)
    {
      s_text = text;
      s_keys.clear();
      std::string word;
      for (size_t i = 0; i <= text.size(); ++i)
      {
        const char ch = i < text.size() ? text[i] : ' ';
        if (std::isxdigit(static_cast<unsigned char>(ch)))
        {
          word += ch;
          continue;
        }
        if (word.size() == 16)
        {
          s_keys.insert(std::stoull(word, nullptr, 16));
        }
        word.clear();
      }
      REXLOG_INFO("pdz_pt_sun_dome_pass: {} piece(s) of Datacore's dome room named for the sun's shadow ray to pass", s_keys.size());
    }
    return key != 0 && s_keys.count(key) != 0;
  }
  static bool SunPassListedOn() { return REXCVAR_GET(pdz_pt_sun_pass_listed_Wed09Dec) || SunDomePassOn(); }
  static bool SunPassListed(uint64_t key)
  {
    if (SunDomePassOn() && SunDomePassed(key))
    {
      return true;
    }
    if (!REXCVAR_GET(pdz_pt_sun_pass_listed_Wed09Dec))
    {
      return false;
    }
    static std::string s_text = "\x01";
    static std::unordered_set<uint64_t> s_keys;
    const std::string text = REXCVAR_GET(pdz_pt_sun_pass_pieces_Wed09Dec);
    if (text != s_text)
    {
      s_text = text;
      s_keys.clear();
      std::string word;
      for (size_t i = 0; i <= text.size(); ++i)
      {
        const char ch = i < text.size() ? text[i] : ' ';
        if (std::isxdigit(static_cast<unsigned char>(ch)))
        {
          word += ch;
          continue;
        }
        if (word.size() == 16)
        {
          s_keys.insert(std::stoull(word, nullptr, 16));
        }
        word.clear();
      }
      REXLOG_INFO("pdz_pt_sun_pass_listed: {} piece(s) named for the sun's shadow ray to pass ('{}')", s_keys.size(), text);
    }
    return key != 0 && s_keys.count(key) != 0;
  }
  // (Thu 10 Dec) pdz_pt_lamp_pass_listed_Thu10Dec: the named pieces a lamp's shadow ray passes in its fixture zone
  // (Wed 30 Dec) on the Mansion (level 4) only with pdz_pt_lamp_pass_listed_mansion_Wed30Dec: off there by default
  static bool LampPassListedOn()
  {
    return FullOn() && (REXCVAR_GET(pdz_pt_lamp_pass_listed_Thu10Dec) || Recommended("pdz_pt_lamp_pass_listed_Thu10Dec")) && // (p39d: in the preset)
           (pdz::level_only::CampaignLevel() != 4 || REXCVAR_GET(pdz_pt_lamp_pass_listed_mansion_Wed30Dec));
  }
  static bool LampPassListed(uint64_t key)
  {
    static std::string s_text = "\x01";
    static std::unordered_set<uint64_t> s_keys;
    const std::string text = REXCVAR_GET(pdz_pt_lamp_pass_pieces_Thu10Dec);
    if (text != s_text)
    {
      s_text = text;
      s_keys.clear();
      std::string word;
      for (size_t i = 0; i <= text.size(); ++i)
      {
        const char ch = i < text.size() ? text[i] : ' ';
        if (std::isxdigit(static_cast<unsigned char>(ch)))
        {
          word += ch;
          continue;
        }
        if (word.size() == 16)
        {
          s_keys.insert(std::stoull(word, nullptr, 16));
        }
        word.clear();
      }
      REXLOG_INFO("pdz_pt_lamp_pass_listed: {} piece(s) named for their lamp's shadow ray to pass ('{}')", s_keys.size(), text);
    }
    return key != 0 && s_keys.count(key) != 0;
  }
  // (Fri 25 Dec) pdz_pt_mark_lights_log_Fri25Dec: a mark was taken (any thread); the next path-traced frame's light list answers
  static std::atomic<uint32_t> g_mark_lights_want{0};
  void MarkLightsWanted()
  {
    if (REXCVAR_GET(pdz_pt_mark_lights_log_Fri25Dec))
    {
      g_mark_lights_want.store(1, std::memory_order_relaxed);
    }
  }
  // (Fri 25 Dec) pdz_pt_shade_lamps_own_light_Fri25Dec: the named lamps
  static bool ShadeLampListed(uint32_t id)
  {
    static std::string s_text = "\x01";
    static std::unordered_set<uint32_t> s_ids;
    const std::string text = REXCVAR_GET(pdz_pt_shade_lamps_Fri25Dec);
    if (text != s_text)
    {
      s_text = text;
      s_ids.clear();
      std::string word;
      for (size_t i = 0; i <= text.size(); ++i)
      {
        const char ch = i < text.size() ? text[i] : ' ';
        if (std::isxdigit(static_cast<unsigned char>(ch)))
        {
          word += ch;
          continue;
        }
        if (word.size() == 8)
        {
          s_ids.insert(uint32_t(std::stoul(word, nullptr, 16)));
        }
        word.clear();
      }
      REXLOG_INFO("pdz_pt_shade_lamps_own_light: {} lamp(s) named to give their own light ('{}')", s_ids.size(), text);
    }
    return s_ids.count(id) != 0;
  }
  // (Fri 25 Dec) pdz_pt_scene_lamps_own_light_Fri25Dec: the named lamps
  static bool SceneLampListed(uint32_t id)
  {
    static std::string s_text = "\x01";
    static std::unordered_set<uint32_t> s_ids;
    const std::string text = REXCVAR_GET(pdz_pt_scene_lamps_Fri25Dec);
    if (text != s_text)
    {
      s_text = text;
      s_ids.clear();
      std::string word;
      for (size_t i = 0; i <= text.size(); ++i)
      {
        const char ch = i < text.size() ? text[i] : ' ';
        if (std::isxdigit(static_cast<unsigned char>(ch)))
        {
          word += ch;
          continue;
        }
        if (word.size() == 8)
        {
          s_ids.insert(uint32_t(std::stoul(word, nullptr, 16)));
        }
        word.clear();
      }
      REXLOG_INFO("pdz_pt_scene_lamps_own_light: {} lamp(s) named to give their own light ('{}')", s_ids.size(), text);
    }
    return s_ids.count(id) != 0;
  }
  static bool SunNonCaster(uint64_t key)
  {
    if (!SunCastersOn() || key == 0 || g_sun_casters_gen != StaticGeneration() || g_sun_casters.count(key) != 0)
    {
      return false;
    }
    const auto it = g_sun_seen.find(key);
    return it != g_sun_seen.end() && it->second.frames >= kSunJudgedFrames;
  }
  // (Wed 9 Dec, track A, the owner Tue 17:24 / 19:46: the Mansion waterfalls' froth casts patchy shadows) the waterfall's own draw is
  // Rare's forward water program; which piece of the traced scene shares its mesh (a cut-out from the surface pass?), once a key
  void NoteWaterfallDraw(uint64_t geometry_key)
  {
    if (!LogOn())
    {
      return;
    }
    static std::unordered_set<uint64_t> s_seen;
    if (s_seen.size() >= 16 || !s_seen.insert(geometry_key).second)
    {
      return;
    }
    bool cut = false, single = false;
    {
      std::lock_guard<QuickMutex> lock(g_cutout_mutex);
      if (const auto it = g_cutouts.find(geometry_key); it != g_cutouts.end())
      {
        cut = true;
        single = it->second.single;
      }
    }
    const auto m = g.mats.find(geometry_key);
    REXLOG_INFO("pdz_pt_full: the waterfall's draw (817614D8), mesh {:016X}: in the traced scene as a cut-out {} (single-pass {}), with a "
                "material {} (program {:016X}), drawn into Rare's shadow map {}", geometry_key, cut, single, m != g.mats.end(),
                m != g.mats.end() ? m->second.ps : 0ull, g_sun_casters.count(geometry_key) != 0);
  }
  bool IsMaterialProgram(uint64_t ps_hash) { return FindProgram(ps_hash) != nullptr; }
  bool LayerLightAsBaseOn() { return REXCVAR_GET(pdz_pt_layer_light_as_base_Tue22Dec); } // (Tue 22 Dec night, T2 item B)
  bool LayerGuideOn() { return FullOn() && REXCVAR_GET(pdz_pt_layer_guide_Tue22Dec); }      // (Tue 22 Dec night, T2 item B, part 2)

  void OnMaterialDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be, uint64_t vs_hash,
                      const uint8_t *vs_constants_be)
  {
    const MaterialProgram *p = FindProgram(ps_hash);
    if (!p || !ps_constants_be)
    {
      return;
    }
    Material &m = g.mats[GeometryKey(r)];
    // (Thu 10 Dec night, TRACK B, item 2, testing) this piece's glow from an earlier draw of the SAME frame: copies of one model
    // (the round doors) share one key, so the last draw's colour wins for all of them
    const bool prev_glow_now = m.frame == dev.frame_index() && (m.glow || m.const_glow);
    float prev_glow[3];
    std::memcpy(prev_glow, m.glow_col, sizeof(prev_glow));
    uint8_t prev_glow_fetch[sizeof(m.glow_fetch)];
    std::memcpy(prev_glow_fetch, m.glow_fetch, sizeof(prev_glow_fetch));
    m.ps = ps_hash;
    m.mode = p->mode;
    m.frame = dev.frame_index();
    m.tint = false;
    if (p->mode == 0)
    {
      std::memcpy(m.fetch, r.fetch_be + uint32_t(p->slot) * shadow::dev::kFetchConstantBytes, sizeof(m.fetch));
      if (p->tint != 0xFF)
      {
        m.tint = true;
        for (int i = 0; i < 3; ++i)
        {
          m.col[i] = LoadBeF(ps_constants_be + 16u * p->tint + 4u * i);
        }
      }
    }
    else
    {
      for (int i = 0; i < 3; ++i)
      {
        m.col[i] = LoadBeF(ps_constants_be + 16u * p->reg + 4u * i);
      }
    }
    g.fog[0] = LoadBeF(ps_constants_be + 16u * 30u);
    g.fog[1] = LoadBeF(ps_constants_be + 16u * 30u + 4u);
    for (int i = 0; i < 3; ++i)
    {
      g.fog_colour[i] = LoadBeF(ps_constants_be + 16u * 31u + 4u * i);
    }
    m.spec_kind = 0xFF;
    if (const SpecProgram *sp = FindSpec(ps_hash))
    {
      m.spec_kind = sp->kind;
      // Rare's specular strength: the reflectance colour times its own strength (the same constant's w, or the
      // specular map's alpha) times the level's c[40].w
      const float level = std::clamp(LoadBeF(ps_constants_be + 16u * 40u + 12u), 0.0f, 4.0f);
      m.spec_level = level;
      m.spec_own = -1.0f; // (a specular map: its alpha)
      if (sp->kind == 0)
      {
        const float own = std::clamp(LoadBeF(ps_constants_be + 16u * sp->idx + 12u), 0.0f, 4.0f);
        m.spec_own = own;
        for (int i = 0; i < 3; ++i)
        {
          m.spec_col[i] = LoadBeF(ps_constants_be + 16u * sp->idx + 4u * i);
        }
      }
      else
      {
        m.spec_col[0] = m.spec_col[1] = m.spec_col[2] = 1.0f;
        std::memcpy(m.spec_fetch, r.fetch_be + uint32_t(sp->idx) * shadow::dev::kFetchConstantBytes, sizeof(m.spec_fetch));
      }
    }
    // (day) Rare's environment term: its weight (a constant, or its mask map)
    m.env_kind = 0xFF;
    if (const EnvProgram *ep = FindEnv(ps_hash))
    {
      m.env_kind = ep->kind;
      m.env_planar = ep->planar;
      m.env_col[0] = m.env_col[1] = m.env_col[2] = 1.0f;
      std::memcpy(m.env_map_fetch, r.fetch_be + uint32_t(ep->slot) * shadow::dev::kFetchConstantBytes, sizeof(m.env_map_fetch));
      if (ep->kind == 0)
      {
        for (int i = 0; i < 3; ++i)
        {
          m.env_col[i] = std::clamp(LoadBeF(ps_constants_be + 16u * ep->idx + 4u * i), 0.0f, 4.0f);
        }
      }
      else if (ep->kind == 1)
      {
        std::memcpy(m.env_fetch, r.fetch_be + uint32_t(ep->idx) * shadow::dev::kFetchConstantBytes, sizeof(m.env_fetch));
      }
    }
    m.planar = PlanarSlot(ps_hash) >= 0; // (part 2) the program samples Rare's planar reflection view
    // (Thu 3 Dec) the glow map: its fetch and Rare's glow colour (the constant read every draw: Rare animates some)
    m.glow = false;
    // (day) not a glow map fetched with another coordinate than the albedo's: the scene keeps only the albedo's
    // (Sat 5 Dec) but one the vertex program makes from the albedo's by a matrix can be worked out
    const bool other = std::binary_search(std::begin(kPtGlowOtherUv), std::end(kPtGlowOtherUv), ps_hash);
    m.slide = false;
    if (other && vs_constants_be)
    {
      const auto *sl = std::lower_bound(std::begin(kPtGlowSlide), std::end(kPtGlowSlide), vs_hash, [](const GlowSlide &q, uint64_t v) { return q.vs < v; });
      const float scale = sl != std::end(kPtGlowSlide) && sl->vs == vs_hash ? (sl->scale == 255 ? 1.0f : LoadBeF(vs_constants_be + 16u * sl->scale)) : 0.0f;
      m.slide = std::fabs(scale) > 1e-6f;
      for (int i = 0; m.slide && i < 2; ++i)
      {
        const uint8_t *c = vs_constants_be + 16u * (sl->matrix + i);
        m.slide_row[i][0] = LoadBeF(c) / scale;
        m.slide_row[i][1] = LoadBeF(c + 4u) / scale;
        m.slide_row[i][2] = LoadBeF(c + 12u);
      }
    }
    // (Sat 5 Dec, evening) with the second per-vertex slot, the other-coordinate glows are read with their own coordinate
    uint32_t second_maps = 0;
    if (SecondSlotOn())
    {
      SecondChoice(ps_hash, GeometryKey(r), &second_maps);
    }
    if (m.slide)
    {
      second_maps &= ~4u; // (a glow worked out by its sliding matrix keeps the colour's coordinate)
    }
    m.second = uint8_t(second_maps);
    m.glow2 = other && !m.slide && (second_maps & 4u) != 0;
    if (const GlowProgram *gp = other && !m.slide && !m.glow2 ? nullptr : FindGlow(ps_hash))
    {
      m.glow = true;
      std::memcpy(m.glow_fetch, r.fetch_be + uint32_t(gp->slot) * shadow::dev::kFetchConstantBytes, sizeof(m.glow_fetch));
      for (int i = 0; i < 3; ++i)
      {
        m.glow_col[i] = gp->reg == 0xFF ? 1.0f : LoadBeF(ps_constants_be + 16u * gp->reg + (gp->comp == 1 ? 12u : gp->comp == 2 ? 0u : 4u * i));
      }
    }
    // (Mon 7 Dec, track A chunk 3, pdz_pt_glass_slots_Mon07Dec) a constant colour Rare adds unlit (no glow map): c[a] x c[b], read
    // every draw as Rare's own
    m.const_glow = false;
    // (three of them, 2358E6F4 / AE258FD2 / BB515557, are in kPtGlow as a "glow map in slot 0": slot 0 is Rare's normals buffer, the
    // generator's misreading of this constant; that entry never made a glow (no map to bind), the constant wins)
    if (GlassSlotsOn() && !REXCVAR_GET(pdz_pt_glass_no_const_glow_Tue08Dec))
    {
      const auto *b = std::begin(kPtGlowConst), *e = std::end(kPtGlowConst);
      const auto *it = std::lower_bound(b, e, ps_hash, [](const GlowConst &q, uint64_t v) { return q.hash < v; });
      if (it != e && it->hash == ps_hash)
      {
        m.glow = false;
        m.glow2 = false;
        m.const_glow = true;
        for (int i = 0; i < 3; ++i)
        {
          const float v = LoadBeF(ps_constants_be + 16u * it->a + 4u * i) * LoadBeF(ps_constants_be + 16u * it->b + 4u * i);
          m.glow_col[i] = std::isfinite(v) ? std::clamp(v, 0.0f, 16.0f) : 0.0f;
        }
      }
    }
    if (prev_glow_now && (m.glow || m.const_glow) && LogOn() &&
        (std::fabs(prev_glow[0] - m.glow_col[0]) > 0.05f || std::fabs(prev_glow[1] - m.glow_col[1]) > 0.05f || std::fabs(prev_glow[2] - m.glow_col[2]) > 0.05f ||
         (m.glow && std::memcmp(prev_glow_fetch, m.glow_fetch, sizeof(prev_glow_fetch)) != 0)))
    {
      static std::vector<uint64_t> s_said;
      const uint64_t gk = GeometryKey(r);
      if (s_said.size() < 32 && std::find(s_said.begin(), s_said.end(), gk) == s_said.end())
      {
        s_said.push_back(gk);
        REXLOG_INFO("pdz_pt_full: ONE PIECE, TWO GLOWS in one frame: piece {:016X} program {:016X}: an earlier draw {:.2f} {:.2f} {:.2f}, this one "
                    "{:.2f} {:.2f} {:.2f}, glow map {} (the traced light takes the last)", gk, ps_hash, prev_glow[0], prev_glow[1], prev_glow[2], m.glow_col[0],
                    m.glow_col[1], m.glow_col[2], m.glow && std::memcmp(prev_glow_fetch, m.glow_fetch, sizeof(prev_glow_fetch)) != 0 ? "DIFFERS" : "same");
      }
    }
    // (Thu 10 Dec night, TRACK B, pdz_pt_glow_per_copy_Thu10Dec) this copy's glow, in the order Rare draws the copies (only pieces
    // that have glowed: the others never get a list)
    if (REXCVAR_GET(pdz_pt_glow_per_copy_Thu10Dec))
    {
      const uint64_t gk = GeometryKey(r), fr = dev.frame_index();
      auto cg = g.copy_glows.find(gk);
      if (cg == g.copy_glows.end() && m.glow && g.copy_glows.size() < 4096)
      {
        cg = g.copy_glows.emplace(gk, State::CopyGlows{}).first;
      }
      if (cg != g.copy_glows.end())
      {
        if (cg->second.frame != fr)
        {
          if (cg->second.frame != ~0ull)
          {
            cg->second.done.swap(cg->second.at);
            cg->second.done_frame = cg->second.frame;
          }
          cg->second.at.clear();
          cg->second.frame = fr;
        }
        if (cg->second.at.size() < 64)
        {
          State::CopyGlow &c = cg->second.at.emplace_back();
          c.glow = m.glow;
          std::memcpy(c.col, m.glow_col, sizeof(c.col));
          std::memcpy(c.fetch, m.glow_fetch, sizeof(c.fetch));
        }
      }
    }
    // (Fri 11 Dec, TRACK B, pdz_pt_glow_per_object_Fri11Dec) this model object's own glow for this piece (pieces seen glowing)
    if (REXCVAR_GET(pdz_pt_glow_per_object_Fri11Dec) && (r.pt_info & 0xFFFu) != 0)
    {
      const uint64_t gk = GeometryKey(r);
      if (m.glow && g.glow_pieces.size() < 4096)
      {
        g.glow_pieces.insert(gk);
      }
      if (g.object_glows.size() >= 16384)
      {
        g.object_glows.clear(); // (a long session: the copies drawn since fill it again)
      }
      if (g.glow_pieces.count(gk) != 0)
      {
        const uint32_t slot = (r.pt_info & 0xFFFu) | (((r.pt_info >> 24) & 0xFFu) << 16);
        State::CopyGlow &c = g.object_glows[gk ^ (uint64_t(slot) * 0x9E3779B97F4A7C15ull)];
        c.glow = m.glow;
        std::memcpy(c.col, m.glow_col, sizeof(c.col));
        std::memcpy(c.fetch, m.glow_fetch, sizeof(c.fetch));
      }
    }
    // (Tue 15 Dec, item 3, pdz_pt_glow_per_instance_Tue15Dec) this INSTANCE's emitter for this piece, as Rare draws it now (a glow
    // map with its colour, or a constant glow colour, or none): one entry per (piece, pool slot), written on every draw, so a door
    // that locks or opens changes its own entry at once. A piece VARIES when two different instances show different emitters: in
    // one frame (any difference), or across frames with different glow MAPS (a colour that is merely animated is the same for
    // every copy in a frame). Only varying pieces are read back (FrameTables). One hash and one small copy a draw, no log unless on
    if (GlowPerInstanceOn() && (r.pt_info & 0xFFFu) != 0)
    {
      const uint32_t slot = r.pt_info & 0xFFFu;
      const uint64_t gk = GeometryKey(r), fr = dev.frame_index();
      auto pc = g.inst_pieces.find(gk);
      if (pc == g.inst_pieces.end() && (m.glow || m.const_glow) && g.inst_pieces.size() < 4096)
      {
        pc = g.inst_pieces.emplace(gk, State::InstPiece{}).first;
      }
      if (pc != g.inst_pieces.end())
      {
        State::InstPiece &ip = pc->second;
        const auto col_differs = [&](const State::InstGlow &a) {
          return std::fabs(a.col[0] - m.glow_col[0]) > 0.02f || std::fabs(a.col[1] - m.glow_col[1]) > 0.02f || std::fabs(a.col[2] - m.glow_col[2]) > 0.02f;
        };
        const auto map_differs = [&](const State::InstGlow &a) { return a.glow && m.glow && std::memcmp(a.fetch, m.glow_fetch, sizeof(m.glow_fetch)) != 0; };
        const auto kind_differs = [&](const State::InstGlow &a) { return a.glow != m.glow || a.const_glow != m.const_glow; };
        if (ip.ref_frame != ~0ull && ip.ref_slot != slot && !ip.varies &&
            (ip.ref_frame == fr ? (kind_differs(ip.ref) || map_differs(ip.ref) || ((m.glow || m.const_glow) && col_differs(ip.ref))) : map_differs(ip.ref)))
        {
          ip.varies = true;
          ++g.inst_varying;
          if (LogOn() && g.inst_varying <= 32)
          {
            REXLOG_INFO("pdz_pt_full: glow per instance: piece {:016X} program {:016X} VARIES by instance: pool slot {} {} {:.2f} {:.2f} {:.2f} map {:016X} "
                        "(frame {}), pool slot {} {} {:.2f} {:.2f} {:.2f} map {:016X} (frame {})", gk, ps_hash, ip.ref_slot - 1u,
                        ip.ref.glow ? "glow map" : ip.ref.const_glow ? "constant" : "none", ip.ref.col[0], ip.ref.col[1], ip.ref.col[2],
                        XXH3_64bits(ip.ref.fetch, sizeof(ip.ref.fetch)), ip.ref_frame, slot - 1u, m.glow ? "glow map" : m.const_glow ? "constant" : "none",
                        m.glow_col[0], m.glow_col[1], m.glow_col[2], XXH3_64bits(m.glow_fetch, sizeof(m.glow_fetch)), fr);
          }
        }
        if (g.inst_glows.size() >= 16384)
        {
          // (a long session) entries neither drawn nor asked for in the last 30 s go; never the whole table unless that frees nothing
          std::erase_if(g.inst_glows, [&](const auto &kv) { return fr - std::max(kv.second.frame, kv.second.used) > 1800; });
          if (g.inst_glows.size() >= 16384)
          {
            g.inst_glows.clear();
          }
        }
        State::InstGlow &c = g.inst_glows[gk ^ (uint64_t(slot) * 0x9E3779B97F4A7C15ull)];
        // (testing: one instance drawn twice in a frame with different emitters = two sub-pieces of one object share the mesh)
        g.inst_twice += c.frame == fr && !c.guessed && c.piece == gk && (kind_differs(c) || map_differs(c) || col_differs(c)) ? 1u : 0u;
        c.glow = m.glow;
        c.const_glow = m.const_glow;
        std::memcpy(c.col, m.glow_col, sizeof(c.col));
        std::memcpy(c.fetch, m.glow_fetch, sizeof(c.fetch));
        c.guessed = false;
        c.epoch = uint8_t(r.pt_info >> 24);
        c.slot = slot;
        c.piece = gk;
        c.frame = fr;
        if (ip.ref_frame != fr)
        {
          ip.ref = c;
          ip.ref_slot = slot;
          ip.ref_frame = fr;
        }
      }
    }
    // (Sat 5 Dec, part 6) a glow map scaled by a value from the vertex program (testing: which vertex programs)
    for (const GlowScaled &gs : kPtGlowScaled)
    {
      if (gs.hash == ps_hash && LogOn())
      {
        static std::vector<uint64_t> said;
        const uint64_t pair = ps_hash ^ (vs_hash * 0x9E3779B97F4A7C15ull);
        if (said.size() < 64 && std::find(said.begin(), said.end(), pair) == said.end())
        {
          said.push_back(pair);
          REXLOG_INFO("pdz_pt_full: glow scaled by the vertex program's value: PS {:016X} with VS {:016X}, glow colour {:.2f} {:.2f} {:.2f}", ps_hash,
                      vs_hash, LoadBeF(ps_constants_be + 16u * gs.reg), LoadBeF(ps_constants_be + 16u * gs.reg + 4u), LoadBeF(ps_constants_be + 16u * gs.reg + 8u));
        }
      }
    }
    // (Sun 6 Dec, B group 3) Rare's parallax in this material program (pdz_pt_hit_parallax_Sun06Dec)
    m.px = false;
    if (const ParallaxProgram *pp = ParallaxSign() != 0 && r.fetch_be ? FindParallax(ps_hash) : nullptr)
    {
      auto moved = [&](uint32_t slot) { return slot < 16u && ((pp->moved >> slot) & 1u) != 0; };
      uint32_t mv = 0;
      mv |= p->mode == 0 && moved(p->slot) ? 1u : 0u;
      if (const SpecProgram *sp2 = FindSpec(ps_hash); sp2 && sp2->kind == 1 && moved(sp2->idx))
      {
        mv |= 8u;
      }
      if (const EnvProgram *ep2 = FindEnv(ps_hash); ep2 && ep2->kind == 1 && moved(ep2->idx))
      {
        mv |= 16u;
      }
      if (const GlowProgram *gp2 = m.glow ? FindGlow(ps_hash) : nullptr; gp2 && moved(gp2->slot))
      {
        mv |= 32u;
      }
      m.px = mv != 0;
      m.px_maps = mv;
      m.px_ch = pp->ch;
      m.px_scale = pp->scale;
      m.px_bias = pp->bias;
      std::memcpy(m.px_fetch, r.fetch_be + uint32_t(pp->slot) * shadow::dev::kFetchConstantBytes, sizeof(m.px_fetch));
    }
    ++g.w_mat_draws;
  }

  namespace
  {
    // (testing) a light the game draws against the same one of the traced list, made from the game's light object
    void CheckLight(NativeDevice &dev, const LightGpu &l)
    {
      if (!REXCVAR_GET(pdz_pt_full_light_log_Fri04Dec) || dev.frame_index() % 60 != 0 || g.lights_used.empty())
      {
        return;
      }
      const LightGpu *best = nullptr;
      float bd = 1e30f;
      for (const LightGpu &o : g.lights_used)
      {
        const float d = std::fabs(o.pos[0] - l.pos[0]) + std::fabs(o.pos[1] - l.pos[1]) + std::fabs(o.pos[2] - l.pos[2]) +
                        10.0f * (std::fabs(o.col[0] - l.col[0]) + std::fabs(o.col[1] - l.col[1]) + std::fabs(o.col[2] - l.col[2])) +
                        (o.col[3] != l.col[3] ? 50.0f : 0.0f);
        if (d < bd)
        {
          bd = d;
          best = &o;
        }
      }
      float e[6] = {};
      for (int i = 0; i < 3; ++i)
      {
        e[0] = std::max(e[0], std::fabs(best->pos[i] - l.pos[i]));
        e[1] = std::max(e[1], std::fabs(best->col[i] - l.col[i]));
        e[3] = l.col[3] > 0.5f ? std::max(e[3], std::fabs(best->dir[i] - l.dir[i])) : 0.0f;
      }
      for (int i = 0; i < (l.col[3] > 0.5f ? 4 : 2); ++i)
      {
        e[2] = std::max(e[2], std::fabs(best->fall[i] - l.fall[i]));
      }
      const bool pat = l.ck[0] < 0.0f;
      for (int i = 0; pat && i < (l.ck[2] > 1.5f ? 3 : 4); ++i)
      {
        e[4] = std::max({e[4], std::fabs(best->m0[i] - l.m0[i]), std::fabs(best->m1[i] - l.m1[i]), std::fabs(best->m2[i] - l.m2[i])});
      }
      e[5] = pat ? std::fabs(best->ck[1] - l.ck[1]) : 0.0f;
      REXLOG_INFO("pdz_pt_full light check: off by position {:.3f} colour {:.4f} fall-off {:.5f} direction {:.4f} pattern {:.4f} layer {:.4f} {}{}", e[0], e[1],
                  e[2], e[3], e[4], e[5], l.col[3] > 0.5f ? "spot" : "point", pat ? " with a pattern" : "");
      if (pat && e[4] > 0.01f)
      {
        REXLOG_INFO("pdz_pt_full light check:   game {:.4f} {:.4f} {:.4f} {:.2f} | {:.4f} {:.4f} {:.4f} {:.2f} | {:.4f} {:.4f} {:.4f} {:.2f}", l.m0[0], l.m0[1],
                    l.m0[2], l.m0[3], l.m1[0], l.m1[1], l.m1[2], l.m1[3], l.m2[0], l.m2[1], l.m2[2], l.m2[3]);
        REXLOG_INFO("pdz_pt_full light check:   ours {:.4f} {:.4f} {:.4f} {:.2f} | {:.4f} {:.4f} {:.4f} {:.2f} | {:.4f} {:.4f} {:.4f} {:.2f}", best->m0[0],
                    best->m0[1], best->m0[2], best->m0[3], best->m1[0], best->m1[1], best->m1[2], best->m1[3], best->m2[0], best->m2[1], best->m2[2], best->m2[3]);
      }
    }

    // (Wed 9 Dec night, pdz_pt_lantern_flames_Wed09Dec) Rare's light id -> the flame (world cm) its lamp moves onto
    std::unordered_map<uint32_t, std::array<float, 3>> g_flame_at;
    void MatchFlames(const ViewMatrix &v)
    {
      static std::vector<std::array<float, 3>> s_flames;
      static std::vector<std::string> s_kinds;
      static size_t s_flames_n = ~size_t(0), s_lights_n = 0;
      static uint32_t s_tick = 0;
      // (Thu 10 Dec, p38c) out of the preset: on the Mansion bridge the lamp at the flame lost the deck pools (the lantern's
      // floor hid them). (p39d) BACK IN the preset with pdz_pt_lamp_pass_listed_Thu10Dec (the bridge lantern's floor pieces pass
      // the light going down): Rare's two pools at 141 / 198, 144's post band kept (the owner 04:25: "THE EFFECT I WANT"); gate +
      // 14-level PROTECT passed. Other levels' fires: pdz_pt_lantern_flames_all_levels_Thu10Dec, OFF
      const bool want = FullOn() && (REXCVAR_GET(pdz_pt_lantern_flames_Wed09Dec) || Recommended("pdz_pt_lantern_flames_Wed09Dec"));
      pdz::lantern::Flames(FullOn(), want, s_flames, &s_kinds);
      g_flame_feet = s_flames; // (Wed 16 Dec, pdz_pt_lantern_flame_size_Wed16Dec)
      if (!want || s_flames.empty() || !v.lights)
      {
        g_flame_at.clear();
        s_flames_n = ~size_t(0);
        return;
      }
      const std::vector<lights::Light> &ls = v.lights->lights;
      static bool s_height = false; // (pdz_pt_lantern_flame_at_lamp_height_Thu10Dec: matched again when it changes)
      const bool height = REXCVAR_GET(pdz_pt_lantern_flame_at_lamp_height_Thu10Dec);
      if (s_flames.size() == s_flames_n && ls.size() == s_lights_n && height == s_height && ++s_tick % 120u != 0u)
      {
        return; // (scenery: matched again when a flame is first seen, or every 120 frames)
      }
      const bool changed = s_flames.size() != s_flames_n || height != s_height;
      s_height = height;
      s_flames_n = s_flames.size();
      s_lights_n = ls.size();
      constexpr float kMatchCm = 90.0f;
      std::unordered_map<uint32_t, std::pair<float, std::array<float, 3>>> best; // light id -> (its distance^2, the flame)
      std::vector<std::pair<uint32_t, float>> pick_of(s_flames.size(), {0u, -1.0f}); // (the census) each flame's lamp, cm
      uint32_t lone = 0;
      double off_sum[3] = {0.0, 0.0, 0.0}; // (the lamps' mean place from their flames, per axis: the log)
      for (size_t fi = 0; fi < s_flames.size(); ++fi)
      {
        const auto &f = s_flames[fi];
        const lights::Light *pick = nullptr;
        float pd = kMatchCm * kMatchCm;
        for (const lights::Light &q : ls)
        {
          if (q.spot)
          {
            continue;
          }
          const float dx = q.pos[0] - f[0], dy = q.pos[1] - f[1], dz = q.pos[2] - f[2], d2 = dx * dx + dy * dy + dz * dz;
          if (d2 < pd)
          {
            pd = d2;
            pick = &q;
          }
        }
        if (!pick)
        {
          ++lone;
          continue;
        }
        pick_of[fi] = {pick->id, std::sqrt(pd)};
        // (Thu 10 Dec, pdz_pt_lantern_flame_at_lamp_height_Thu10Dec) the flame's place across, Rare's lamp's height (the light of a
        // flame is above the emitter's foot, where Rare put the lamp: at the foot the lantern's floor hides the deck below)
        std::array<float, 3> at = f;
        if (REXCVAR_GET(pdz_pt_lantern_flame_at_lamp_height_Thu10Dec))
        {
          at[1] = pick->pos[1];
        }
        off_sum[0] += pick->pos[0] - f[0];
        off_sum[1] += pick->pos[1] - f[1];
        off_sum[2] += pick->pos[2] - f[2];
        auto [it, fresh] = best.try_emplace(pick->id, pd, at);
        if (!fresh && pd < it->second.first)
        {
          it->second = {pd, at};
        }
      }
      g_flame_at.clear();
      std::vector<float> moved;
      for (const auto &b : best)
      {
        g_flame_at.emplace(b.first, b.second.second);
        moved.push_back(std::sqrt(b.second.first));
      }
      if (changed && LogOn())
      {
        std::sort(moved.begin(), moved.end());
        REXLOG_INFO("pdz_pt_lantern_flames: {} flames seen, {} of Rare's lamps placed on them (moved {:.0f} cm median, {:.0f} cm "
                    "most), {} flames with no lamp within {:.0f} cm, {} flames sharing a lamp",
                    s_flames.size(), moved.size(), moved.empty() ? 0.0f : moved[moved.size() / 2],
                    moved.empty() ? 0.0f : moved.back(), lone, kMatchCm, s_flames.size() - lone - moved.size());
        const double n = double(std::max<size_t>(s_flames.size() - lone, 1));
        REXLOG_INFO("pdz_pt_lantern_flames: Rare's lamp from its flame, mean per axis: x {:.1f} y {:.1f} z {:.1f} cm (at lamp height: {})",
                    off_sum[0] / n, off_sum[1] / n, off_sum[2] / n, REXCVAR_GET(pdz_pt_lantern_flame_at_lamp_height_Thu10Dec));
      }
      // (Thu 10 Dec, item 2) the census: every flame once a level, with its fitting's lamp or none (for the owner's list)
      static std::set<std::pair<int, int>> s_said;
      if (s_flames.size() < s_said.size())
      {
        s_said.clear(); // (a new level)
      }
      for (size_t fi = 0; fi < s_flames.size() && LogOn(); ++fi)
      {
        const auto &f = s_flames[fi];
        if (!s_said.insert({int(std::lround(f[0])), int(std::lround(f[2]))}).second)
        {
          continue;
        }
        const auto [id, cm] = pick_of[fi];
        const bool used = id && g_flame_at.count(id) && g_flame_at[id] == f;
        REXLOG_INFO("pdz_pt_lantern_flames census: flame at ({:.0f} {:.0f} {:.0f}) [{}]: {}", f[0], f[1], f[2],
                    fi < s_kinds.size() ? s_kinds[fi] : std::string(),
                    !id ? fmt::format("NO LAMP within {:.0f} cm", kMatchCm)
                        : used ? fmt::format("lamp {:08X} placed on it (moved {:.0f} cm){}", id, cm, cm > 40.0f ? " FAR: check" : "")
                               : fmt::format("lamp {:08X} ({:.0f} cm) is nearer another flame: none here", id, cm));
      }
    }

    // one of the game's lights in this frame's view
    LightGpu FromWorld(const lights::Light &q, const ViewMatrix &v, State::Fetch &cf)
    {
      auto turn = [&](const float w[3], float o[3]) {
        for (int i = 0; i < 3; ++i)
        {
          o[i] = v.rot[3 * i] * w[0] + v.rot[3 * i + 1] * w[1] + v.rot[3 * i + 2] * w[2];
        }
      };
      LightGpu l{};
      turn(q.pos, l.pos);
      turn(q.dir, l.dir);
      for (int i = 0; i < 3; ++i)
      {
        l.pos[i] += v.pos[i];
        l.col[i] = q.col[i];
      }
      std::memcpy(l.fall, q.fall, sizeof(l.fall));
      l.col[3] = q.spot ? 1.0f : 0.0f;
      // (Wed 9 Dec night, pdz_pt_lantern_flames_Wed09Dec) a Mansion lantern's lamp: at its flame, a candle. col.w = 0.2 + the
      // candle's radius / 100 (every reader of col.w asks > 0.5 for a cone: 0.2-0.4 is no cone to them)
      if (!g_flame_at.empty() && !q.spot)
      {
        if (const auto it = g_flame_at.find(q.id); it != g_flame_at.end())
        {
          // (Wed 16 Dec, pdz_pt_lantern_flame_size_Wed16Dec) the flame's own middle and width (its height: wed.y)
          const bool sized = REXCVAR_GET(pdz_pt_lantern_flame_size_Wed16Dec) && g_flame_size.have.load(std::memory_order_acquire);
          std::array<float, 3> at = it->second;
          if (sized && !REXCVAR_GET(pdz_pt_lantern_flame_at_lamp_height_Thu10Dec))
          {
            at[1] += g_flame_size.middle.load(std::memory_order_relaxed);
          }
          turn(at.data(), l.pos);
          for (int i = 0; i < 3; ++i)
          {
            l.pos[i] += v.pos[i];
          }
          l.col[3] = 0.2f + std::clamp(sized ? g_flame_size.half_w.load(std::memory_order_relaxed) : float(REXCVAR_GET(pdz_pt_lantern_flame_cm_Thu10Dec)), 0.5f, 20.0f) / 100.0f;
        }
      }
      l.pos[3] = lights::Sourceless() || !q.no_highlight || q.spot || q.pattern ? 1.0f : 0.0f;
      l.ck[3] = q.drawn ? 1.0f : 0.0f; // (the exposure meter counts Rare's own drawn lights alone)
      if (q.pattern)
      {
        float *rows[3] = {l.m0, l.m1, l.m2};
        for (int r = 0; r < 3; ++r)
        {
          turn(q.m[r], rows[r]);
          rows[r][3] = q.m[r][3] - (rows[r][0] * v.pos[0] + rows[r][1] * v.pos[1] + rows[r][2] * v.pos[2]);
        }
        l.ck[0] = -1.0f;
        l.ck[1] = q.layer;
        l.ck[2] = q.spot ? 1.0f : 2.0f;
        std::memcpy(cf.b, q.fetch, sizeof(cf.b));
      }
      return l;
    }

    // (Sat 5 Dec) Lamps whose light moves or changes (a sweeping spotlight): as they were eight frames ago, after the last
    // light, for GRestless (native_pt_full_Thu03Dec.inc.h). ck.w = this frame's record's place + 1 (0 = it has gone out).
    // (Fri 11 Dec, features, milestone 3: pdz_pt_burst_lights_Fri11Dec) a burst light: one of Rare's lights that fades from
    // the frame it came on (a firework's). Judged once per light list of the game (the same list may be drawn twice)
    bool BurstLightsOn() { return REXCVAR_GET(pdz_pt_burst_lights_Fri11Dec) || Recommended("pdz_pt_burst_lights_Fri11Dec"); }
    struct BurstLife
    {
      uint64_t frame = 0; // last seen
      float pos[3] = {}, last = 0.0f;
      uint32_t holds = 0; // lists in a row without a change, once it is a burst
      bool burst = false, never = false;
      // (Sun 13 Dec, pdz_pt_flicker_pace_Sun13Dec) when it came on, its colour then, Rare's steps to nothing (from its first
      // fall), and the light as Rare first gave it (kept on after Rare's own light has gone, until its time at 30 a second)
      double t_first = -1.0;
      float col0[3] = {}, c0 = 0.0f, steps = 0.0f;
      lights::Light start{};
    };
    std::unordered_map<uint32_t, BurstLife> g_bursts; // by Rare's light object
    // its strength as the lights table's (light d cm away = strength / d^2, linear): Rare's own curve's light where that
    // curve gives half; reach: where it is down to 0.0001 (linear), 300 m at most
    float BurstStrength(const lights::Light &q, float &reach)
    {
      const float ex = std::max(LightExponent(), 1.0f);
      const float d0 = q.fall[0] < 0.0f ? (0.5f - q.fall[1]) / q.fall[0] : 0.5f * q.reach;
      float most = 0.0f;
      for (int c = 0; c < 3; ++c)
      {
        most = std::max(most, std::pow(std::max(0.5f * q.col[c], 0.0f), ex));
      }
      const float s = most * d0 * d0;
      reach = std::clamp(std::sqrt(s / 1e-4f), std::max(q.reach, 1.0f), 30000.0f);
      return s;
    }
    bool BurstIs(const lights::Light &q)
    {
      const auto it = g_bursts.find(q.id);
      return it != g_bursts.end() && it->second.burst && std::fabs(it->second.pos[0] - q.pos[0]) + std::fabs(it->second.pos[1] - q.pos[1]) +
                                                                 std::fabs(it->second.pos[2] - q.pos[2]) < 1.0f;
    }

    // (Wed 16 Dec, B3) the lamps this frame traces at a steady strength (their flicker goes on after Ray Reconstruction): WorldLights
    std::unordered_set<uint32_t> g_flicker_steady;
    void OldLights(std::vector<LightGpu> &lights, std::vector<State::Fetch> &fetch, LightGpu &sun)
    {
      static std::deque<std::shared_ptr<const lights::Set>> s_sets;
      if (g_inset_view)
      {
        return; // (Sat 5 Dec, night) the last frames' lights are the main view's history (for Ray Reconstruction)
      }
      const ViewMatrix &v = g_fv.now;
      if (!FollowLights() || !FullOn() || !lights::On() || !v.have || !v.lights)
      {
        s_sets.clear();
        return;
      }
      if (s_sets.empty() || s_sets.back() != v.lights)
      {
        s_sets.push_back(v.lights);
        if (s_sets.size() > 9)
        {
          s_sets.pop_front();
        }
      }
      const std::vector<lights::Light> &was = s_sets.front()->lights, &is = v.lights->lights;
      struct Changed
      {
        float off;
        const lights::Light *then, *now;
        uint32_t place;
      };
      std::vector<Changed> list;
      auto add = [&](const lights::Light *then, const lights::Light *now, uint32_t place) {
        const lights::Light &q = now ? *now : *then;
        float eye = 0.0f;
        for (int i = 0; i < 3; ++i)
        {
          const float c = v.rot[3 * i] * q.pos[0] + v.rot[3 * i + 1] * q.pos[1] + v.rot[3 * i + 2] * q.pos[2] + v.pos[i];
          eye += c * c;
        }
        list.push_back({std::sqrt(eye) - q.reach, then, now, place});
      };
      // (Tue 8 Dec, pdz_pt_rr_follow_patterns_Tue08Dec) Rare's caustic pictures move slowly through their layers (about 0.008
      // of the volume a second at the club docks: 0.0005 in these 8 frames), never over the 0.01 below: with the switch, a
      // lamp whose picture moved at all counts as changed
      const bool any_layer = FollowPatterns();
      // (Wed 9 Dec night, pdz_pt_lamp_flicker_Tue08Dec) Rare's flicker moves a lantern's light a few % (lantern4_Wed09Dec: its
      // picture 1.4-2.6 % shot to shot): with the flicker on, a lamp whose light changed by 1 % counts as changed
      const float light_step = data::LampFlickerOn() ? 0.01f : 0.1f;
      auto differ = [any_layer, light_step](const lights::Light &a, const lights::Light &b) {
        float move = 0.0f, turn = 0.0f, light = 0.0f, most = 1e-6f, pic = std::fabs(a.layer - b.layer);
        if (any_layer && b.pattern && a.layer != b.layer)
        {
          return true;
        }
        for (int i = 0; i < 3; ++i)
        {
          move += std::fabs(a.pos[i] - b.pos[i]);
          turn += std::fabs(a.dir[i] - b.dir[i]);
          light += std::fabs(a.col[i] - b.col[i]);
          most = std::max({most, a.col[i], b.col[i]});
          for (int c = 0; a.spot && c < 3; ++c)
          {
            pic += std::fabs(a.m[i][c] - b.m[i][c]);
          }
        }
        // (Wed 16 Dec, pdz_pt_flicker_keep_history_Wed16Dec: the set is empty with it off) a lamp traced steady whose brightness alone
        // flickers has not changed in the traced picture; one that goes out or comes on still counts
        if (light > light_step * most && !g_flicker_steady.empty() && g_flicker_steady.contains(b.id) && std::max({a.col[0], a.col[1], a.col[2]}) > 0.02f * most &&
            std::max({b.col[0], b.col[1], b.col[2]}) > 0.02f * most)
        {
          light = 0.0f;
        }
        return move > 0.005f * b.reach || (b.spot && turn > 0.005f) || light > light_step * most || (b.pattern && pic > 0.01f);
      };
      std::unordered_map<uint32_t, uint32_t> at;
      const bool same = was.size() == is.size() && std::equal(was.begin(), was.end(), is.begin(), [](const auto &a, const auto &b) { return a.id == b.id; });
      if (!same)
      {
        for (uint32_t i = 0; i < was.size(); ++i)
        {
          at.emplace(was[i].id, i);
        }
      }
      std::vector<bool> seen(same ? 0 : was.size());
      const uint32_t in_use = uint32_t(std::min<size_t>(is.size(), kMaxAllLights - 64)); // (as WorldLights)
      for (uint32_t i = 0; i < in_use; ++i)
      {
        const lights::Light *then = nullptr;
        if (same)
        {
          then = &was[i];
        }
        else if (const auto it = at.find(is[i].id); it != at.end())
        {
          then = &was[it->second];
          seen[it->second] = true;
        }
        if (!then || differ(*then, is[i]))
        {
          add(then, &is[i], i);
        }
      }
      for (uint32_t i = 0; i < seen.size(); ++i)
      {
        if (!seen[i])
        {
          add(&was[i], nullptr, 0);
        }
      }
      const size_t level_n = lights.size(); // (this frame's records so far: the level's lights first, in the list's order)
      const size_t most = std::min<size_t>(list.size(), 16); // the nearest
      std::partial_sort(list.begin(), list.begin() + most, list.end(), [](const Changed &a, const Changed &b) { return a.off < b.off; });
      sun.pos[0] = float(lights.size());
      sun.pos[1] = float(most);
      for (size_t i = 0; i < most; ++i)
      {
        State::Fetch cf{};
        LightGpu l = FromWorld(list[i].then ? *list[i].then : *list[i].now, v, cf);
        // (Wed 9 Dec night) a lamp of the lights table: the table's strength and reach as this frame's record has them
        // (FromWorld alone gives Rare's own curve: then "was" was Rare's light and "is" the table's, a change that is
        // none). With Rare's flicker (pdz_pt_lamp_flicker_Tue08Dec) the strength then is scaled by Rare's own then / now
        // (only with the flicker on: the default picture stays p37's)
        if (const lights::Light &src = list[i].then ? *list[i].then : *list[i].now; BurstLightsOn() && BurstIs(src))
        {
          // (Fri 11 Dec, pdz_pt_burst_lights_Fri11Dec) a burst as it was: the same rule on the colour it had then
          float reach = 1.0f;
          l.dir[3] = BurstStrength(src, reach);
          l.pos[3] = reach;
          l.fall[3] = 77.0f;
        }
        else if (data::LampFlickerOn() && list[i].then && list[i].now && list[i].place < level_n && lights[list[i].place].dir[3] > 0.0f)
        {
          const LightGpu &cur = lights[list[i].place];
          const lights::Light &qt = *list[i].then, &qn = *list[i].now;
          const float bt = std::max({qt.col[0], qt.col[1], qt.col[2]}), bn = std::max({qn.col[0], qn.col[1], qn.col[2]});
          l.dir[3] = cur.dir[3] * (bn > 1e-6f ? std::clamp(bt / bn, 0.0f, 4.0f) : 1.0f);
          l.pos[3] = cur.pos[3];
        }
        if (!list[i].then)
        {
          l.col[0] = l.col[1] = l.col[2] = 0.0f; // (it has just come on)
        }
        l.ck[3] = list[i].now ? float(list[i].place + 1u) : 0.0f;
        lights.push_back(l);
        fetch.push_back(cf);
      }
    }

    // (part 5) every light of the level, from the game's light objects, in this frame's view
    // (Sun 6 Dec) the level's lights' identities, in step with WorldLights' list (Rare's own light number + 1; empty =
    // the list is not the level's: no identities)
    std::vector<uint64_t> g_world_light_keys;
    bool WorldLights(NativeDevice &dev, std::vector<LightGpu> &out, std::vector<State::Fetch> &fetch)
    {
      g_world_light_keys.clear();
      const ViewMatrix &v = g_fv.now;
      if (!FullOn() || !lights::On() || !v.have || !v.lights)
      {
        return false;
      }
      out.clear();
      fetch.clear();
      static std::unordered_map<uint32_t, uint64_t> s_lit; // (a light that has just come on or gone out close to the eye: a flash)
      const uint64_t frame = dev.frame_index();
      // (Sun 13 Dec, pdz_pt_flicker_pace_Sun13Dec) time, for Rare's 30 game frames a second
      static const auto s_pace_t0 = std::chrono::steady_clock::now();
      const double t_now = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_pace_t0).count();
      static double s_pace_last = t_now;
      const double t_dt = std::clamp(t_now - s_pace_last, 0.0, 0.25);
      s_pace_last = t_now;
      const bool pace = FlickerPaceOn();
      const bool flog = FullOn() && REXCVAR_GET(pdz_pt_flicker_log_Sun13Dec);
      static int s_flog_lines = 0;
      bool flash = false;
      uint32_t drawn = 0, plain = 0, patterns = 0;
      // (Wed 9 Dec night, the flicker diagnosis) the nearest flickering table lamp this frame: id, Rare's value, its mean, the factor
      struct FlickNear
      {
        float d2 = 1e30f, now = 0.0f, mean = 0.0f, k = 1.0f;
        uint32_t id = 0;
      } flick_near;
      float flick_near_rare = 1.0f; // (Sun 13 Dec) Rare's own factor for that lamp, before pdz_pt_flicker_pace_Sun13Dec
      float flick_live_d2 = 1e30f, flick_live_rare = 1.0f, flick_live_k = 1.0f, flick_live_now = 0.0f; // (Sun 13 Dec) the nearest that flickers
      uint32_t flick_live_id = 0;
      data::Refresh(); // (Mon 7 Dec) the data tables: read when the switch has just come on
      chars::Refresh(); // (Tue 8 Dec, TRACK B) the character materials table, the same way
      MatchFlames(v);   // (Wed 9 Dec night) pdz_pt_lantern_flames_Wed09Dec
      // (Wed 16 Dec, B3)
      const bool keep_history = REXCVAR_GET(pdz_pt_flicker_keep_history_Wed16Dec) && FlickerAfterRrOn();
      const bool every_lamp = REXCVAR_GET(pdz_pt_flicker_every_lamp_Wed16Dec) && FlickerAfterRrOn();
      g_flicker_steady.clear();
      // (Fri 18 Dec night, item G2) the hue most of the level's warm point lamps share (red down to blue, blue under half the red), of
      // eight lamps at least; worked out when the level's lamps change
      {
        static uint32_t s_hue_placed = 0;
        if (!REXCVAR_GET(pdz_pt_bulb_lamp_hue_Fri18Dec) || !v.lights)
        {
          g_lantern_hue[0] = g_lantern_hue[1] = g_lantern_hue[2] = 0.0f;
          s_hue_placed = 0;
        }
        else if (s_hue_placed != v.lights->placed)
        {
          s_hue_placed = v.lights->placed;
          std::map<uint32_t, std::pair<uint32_t, std::array<float, 3>>> hues;
          uint32_t warm = 0;
          for (const lights::Light &q : v.lights->lights)
          {
            if (!q.spot && !q.pattern && q.col[0] > 0.0f && q.col[0] >= q.col[1] && q.col[1] >= q.col[2] && q.col[2] < 0.5f * q.col[0])
            {
              auto &h = hues[uint32_t(q.col[1] / q.col[0] * 20.0f + 0.5f) * 32u + uint32_t(q.col[2] / q.col[0] * 20.0f + 0.5f)];
              ++h.first;
              ++warm;
              h.second = {1.0f, q.col[1] / q.col[0], q.col[2] / q.col[0]};
            }
          }
          uint32_t most = 0;
          g_lantern_hue[0] = g_lantern_hue[1] = g_lantern_hue[2] = 0.0f;
          for (const auto &[code, h] : hues)
          {
            if (h.first > most)
            {
              most = h.first;
              std::memcpy(g_lantern_hue, h.second.data(), sizeof(g_lantern_hue));
            }
          }
          if (most < 8 || most * 2 < warm)
          {
            g_lantern_hue[0] = g_lantern_hue[1] = g_lantern_hue[2] = 0.0f;
          }
          REXLOG_INFO("pdz_pt_bulb_hue: {} lamps on, {} warm, {} of them share the hue 1 : {:.3f} : {:.3f}", v.lights->lights.size(), warm, most, g_lantern_hue[1], g_lantern_hue[2]);
        }
      }
      // (Fri 11 Dec, pdz_pt_burst_lights_Fri11Dec) kept so that a new list is never taken for the last one
      static std::shared_ptr<const lights::Set> s_burst_set;
      const bool burst_on = BurstLightsOn(), burst_new_set = s_burst_set != v.lights;
      s_burst_set = v.lights;
      if (g_bursts.size() > 4096)
      {
        g_bursts.clear();
      }
      // (Fri 25 Dec, pdz_pt_mark_lights_log_Fri25Dec) a mark asked for the lights round the camera: the main view's list answers
      struct MarkLight
      {
        float dist;
        std::string text;
      };
      std::vector<MarkLight> mark_lights;
      const bool mark_now = !g_inset_view && g_mark_lights_want.exchange(0, std::memory_order_relaxed) != 0;
      for (const lights::Light &q : v.lights->lights)
      {
        if (out.size() >= kMaxAllLights - 64)
        {
          break;
        }
        if (::pdz::test_rare_light::Out(q.id)) // (Fri 25 Dec, pdz_test_rare_light_Fri25Dec, testing: this light is left out)
        {
          continue;
        }
        State::Fetch cf{};
        LightGpu l = FromWorld(q, v, cf);
        // (Mon 7 Dec, pdz_pt_data_tables_Mon07Dec) the lights table: this light's source decision and intensity (dir.w; 0 = not
        // in the table: today's rule)
        if (const data::LightRow *row = data::FindLight(q.id, q.pos))
        {
          // (part 3, pdz_pt_light_target_Mon07Dec) the strength that gives Rare's own light where the lamp's light lands
          const bool target = row->value_target > 0.0f && data::LightTargetOn();
          // (Tue 8 Dec, pdz_pt_light_target2_Tue08Dec) the lantern / fade-edge match where the table has one
          const bool target2 = row->value_target2 > 0.0f && data::LightTarget2On();
          l.dir[3] = target2 ? row->value_target2 : target ? row->value_target : row->value;
          if (row->window > 0.0f && REXCVAR_GET(pdz_pt_window_lamps_Sun20Dec)) // (Sun 20 Dec, C3)
          {
            l.dir[3] = row->window;
          }
          // (Sun 13 Dec overnight, Fix 4b: pdz_pt_caustic_reach_Sun13Dec) a patterned lamp with no lantern match: Rare's own light at the
          // middle of its fade, b ((reach - d) / (reach - full))^1.888 at d = (reach + full) / 2, as intensity / d^2 there
          // Only a MOVING pattern (its picture's layer has changed: Rare's caustics step through the layers of a 3D picture), not a
          // still projector or the club's mirror-ball spots
          static std::unordered_map<uint32_t, float> s_layer0;
          static std::unordered_set<uint32_t> s_moving;
          if (q.pattern && s_moving.size() < 4096)
          {
            const auto [it0, fresh] = s_layer0.try_emplace(q.id, q.layer);
            if (!fresh && it0->second != q.layer)
            {
              s_moving.insert(q.id);
            }
          }
          if (CausticStrengthOn() && q.pattern && s_moving.count(q.id) && !target2 && row->value > 0.0f && q.reach > 1.0f)
          {
            const float b = std::max({std::pow(std::max(q.col[0], 0.0f), 1.888f), std::pow(std::max(q.col[1], 0.0f), 1.888f),
                                      std::pow(std::max(q.col[2], 0.0f), 1.888f)});
            const float full = std::clamp(q.reach + (std::fabs(q.fall[0]) > 1e-9f ? 1.0f / q.fall[0] : 0.0f), 0.0f, q.reach - 1.0f);
            const float dm = 0.5f * (q.reach + full);
            l.dir[3] = std::max(l.dir[3], b * std::pow(0.5f, 1.888f) * dm * dm);
          }
          // (Tue 15 Dec night, pdz_pt_caustic_rare_fade_Tue15Dec) no table strength: PfLight then runs Rare's own curve
          const bool rare_fade = FullOn() && REXCVAR_GET(pdz_pt_caustic_rare_fade_Tue15Dec) && q.pattern && row->value > 0.0f && s_moving.count(q.id) != 0;
          l.pos[3] = row->value > 0.0f ? (target2 ? row->reach_target2 : target ? row->reach_target : row->reach) : row->window > 0.0f && REXCVAR_GET(pdz_pt_window_lamps_Sun20Dec) ? row->reach : l.pos[3]; // (where it fades out; >= 1, so never taken for a fill light)
          // (Wed 16 Dec, B1) no match, or one at the dead end of Rare's fade: Rare's own light at the middle of its fade
          if (!target2 && (row->mid_edge && target && data::LampMidEdgeOn() || row->mid_open && data::LampMidOpenOn()))
          {
            l.dir[3] = std::max(l.dir[3], row->value_mid);
            l.pos[3] = std::max(l.pos[3], row->reach_mid);
            l.ck[1] = data::LampMidCurveOn() && l.ck[0] == 0.0f ? 78.0f : l.ck[1]; // (no picture: y is free; PfLight)
          }
          if (row->handed && data::LampHandedOn() && (row->handed_plain || data::LampHandedAllOn()))
          {
            l.dir[3] = row->value_mid;
            l.pos[3] = row->reach_mid;
            l.ck[1] = data::LampMidCurveOn() && l.ck[0] == 0.0f ? 78.0f : l.ck[1];
          }
          // (Fri 25 Dec, pdz_pt_shade_lamps_own_light_Fri25Dec) a named lamp the table switched off for its glowing shade: Rare's own
          // light at the middle of its fade, b ((reach - d) / (reach - full))^1.888 at d = (reach + full) / 2, as intensity / d^2
          // there (the arithmetic of the 16 Dec rule above, from the live light: the clean table holds no colour or reach). The
          // colour is the brightest this lamp has shown since the level began, so a lamp Rare dims for a moment keeps its strength
          if (row->value < 0.0f && !row->handed && row->value_glowlamp <= 0.0f && !q.spot && q.reach > 1.0f && FullOn() &&
              ((REXCVAR_GET(pdz_pt_shade_lamps_own_light_Fri25Dec) && ShadeLampListed(q.id)) ||
               (REXCVAR_GET(pdz_pt_scene_lamps_own_light_Fri25Dec) && SceneLampListed(q.id)))) // (the second: a scene's own light, the Nightclub ending)
          {
            static std::unordered_map<uint32_t, float> s_top;
            static uint32_t s_top_gen = 0xFFFFFFFDu;
            if (const uint32_t gen = fxrt::StaticGeneration(); gen != s_top_gen)
            {
              s_top.clear();
              s_top_gen = gen;
            }
            float &top = s_top[q.id];
            top = std::max(top, std::max({q.col[0], q.col[1], q.col[2]}));
            const float full = std::clamp(q.reach + (std::fabs(q.fall[0]) > 1e-9f ? 1.0f / q.fall[0] : 0.0f), 0.0f, q.reach - 1.0f);
            const float dm = 0.5f * (q.reach + full);
            const float mid = std::pow(0.5f * std::max(top, 0.0f), 1.888f) * dm * dm;
            if (mid > 0.0f)
            {
              l.dir[3] = mid;
              l.pos[3] = std::clamp(1.5f * q.reach, 1.0f, std::max(std::sqrt(315.0f * mid), 1.0f));
              l.ck[1] = data::LampMidCurveOn() && l.ck[0] == 0.0f ? 78.0f : l.ck[1];
              static std::unordered_set<uint32_t> s_told;
              if (s_told.size() < 16 && s_told.insert(q.id).second)
              {
                REXLOG_INFO("pdz_pt_named_lamps_own_light: lamp {:08X} at ({:.0f} {:.0f} {:.0f}), off in the lights table, gives its own "
                            "light: Rare's colour {:.3f}, reach {:.0f} cm (full to {:.0f}): strength {:.0f}, to {:.0f} cm", q.id, q.pos[0], q.pos[1], q.pos[2], top,
                            q.reach, full, mid, l.pos[3]);
              }
            }
          }
          // (Fri 18 Dec, pdz_pt_lantern_strength_Fri18Dec) EVERY LANTERN ALIKE: a lamp placed on its flame gets the strength that gives
          // Rare's own light at the distance where Rare's fade has fallen to half (the match 40 of the Mansion's 62 lanterns already
          // had: "matched at 138 cm" for a reach of 450). From Rare's colour and reach for that lamp alone, not from where a test ray
          // happened to land (the other 22 were 0.3 to 1.4 times their neighbours)
          // (Thu 24 Dec, the clean tables) a row without Rare's colour carries the part of this strength that came from the colour the
          // census saw, as a matched result of ours (lantern_k = 0.5 x cmax^1.888); Rare's reach is the live light's, as before
          if (REXCVAR_GET(pdz_pt_lantern_strength_Fri18Dec) && !q.spot && row->value > 0.0f && q.reach > 1.0f && g_flame_at.count(q.id) != 0 && row->by_fp)
          {
            const float full = std::clamp(q.reach + (std::fabs(q.fall[0]) > 1e-9f ? 1.0f / q.fall[0] : 0.0f), 0.0f, q.reach - 1.0f);
            const float d = full + (1.0f - std::pow(0.5f, 1.0f / 1.888f)) * (q.reach - full);
            if (row->lantern_k > 0.0f)
            {
              l.dir[3] = row->lantern_k * d * d;
              l.pos[3] = std::clamp(1.5f * q.reach, 1.0f, std::max(std::sqrt(315.0f * l.dir[3]), 1.0f));
            }
            if (const data::LightRow *ref = data::RefLight(q.id, q.pos)) // (TESTING: pdz_test_clean_compare_Thu24Dec) the old way beside it
            {
              const float cmax = std::max({ref->colour[0], ref->colour[1], ref->colour[2]});
              const float old_value = cmax > 0.0f ? 0.5f * std::pow(cmax, 1.888f) * d * d : 0.0f;
              data::NoteLantern(q.id, old_value, cmax > 0.0f ? std::clamp(1.5f * q.reach, 1.0f, std::max(std::sqrt(315.0f * old_value), 1.0f)) : 0.0f,
                                row->lantern_k > 0.0f ? l.dir[3] : 0.0f, row->lantern_k > 0.0f ? l.pos[3] : 0.0f);
            }
          }
          else if (REXCVAR_GET(pdz_pt_lantern_strength_Fri18Dec) && !q.spot && row->value > 0.0f && q.reach > 1.0f && g_flame_at.count(q.id) != 0)
          {
            const float cmax = std::max({row->colour[0], row->colour[1], row->colour[2]});
            const float full = std::clamp(q.reach + (std::fabs(q.fall[0]) > 1e-9f ? 1.0f / q.fall[0] : 0.0f), 0.0f, q.reach - 1.0f);
            const float d = full + (1.0f - std::pow(0.5f, 1.0f / 1.888f)) * (q.reach - full);
            if (cmax > 0.0f)
            {
              l.dir[3] = 0.5f * std::pow(cmax, 1.888f) * d * d;
              l.pos[3] = std::clamp(1.5f * q.reach, 1.0f, std::max(std::sqrt(315.0f * l.dir[3]), 1.0f));
              static std::unordered_set<uint32_t> s_told;
              if (LogOn() && s_told.size() < 80 && s_told.insert(q.id).second)
              {
                REXLOG_INFO("pdz_pt_lantern_strength: lamp {:08X}: Rare's colour {:.3f}, reach {:.0f} cm: strength {:.0f} (the table's {:.0f} / {:.0f} / {:.0f})", q.id, cmax,
                            q.reach, l.dir[3], row->value, row->value_target, row->value_target2);
              }
            }
          }
          // (Tue 8 Dec, pdz_pt_lamps_by_glow_Tue08Dec) a lamp handed to a large glowing surface gives its own light as well
          if (row->value < 0.0f && row->value_glowlamp > 0.0f && data::LampsByGlowOn())
          {
            l.dir[3] = row->value_glowlamp;
            l.pos[3] = row->reach_glowlamp;
          }
          if (rare_fade)
          {
            l.dir[3] = 0.0f;
            l.pos[3] = 1.0f;
            static std::atomic<uint32_t> s_said{0};
            static std::unordered_set<uint32_t> s_seen;
            if (s_seen.insert(q.id).second && s_said.fetch_add(1) < 60)
            {
              REXLOG_INFO("pdz_pt_caustic_rare_fade: lamp {:08X} at ({:.0f} {:.0f} {:.0f}) with a moving pattern: Rare's own fade, reach {:.0f} cm, colour "
                          "{:.2f} {:.2f} {:.2f} (the table's strength was {:.0f})", q.id, q.pos[0], q.pos[1], q.pos[2], q.reach, q.col[0], q.col[1], q.col[2], row->value);
            }
          }
          // (Tue 8 Dec, pdz_pt_lamp_rare_reach_Tue08Dec) the lamp's light ends at Rare's own reach for it
          if (data::LampRareReachOn() && l.dir[3] > 0.0f && l.pos[3] >= 1.0f && q.reach > 0.0f)
          {
            l.pos[3] = std::max(std::min(l.pos[3], q.reach), 1.0f);
          }
          // (Tue 8 Dec, pdz_pt_lamp_flicker_Tue08Dec) Rare's live flicker on the matched strength
          const bool flick_after = FlickerAfterRrOn();
          if ((data::LampFlickerOn() || flick_after) && l.dir[3] > 0.0f)
          {
            static std::unordered_map<uint32_t, float> s_mean;
            const float now = std::max({q.col[0], q.col[1], q.col[2]});
            float &mean = s_mean.try_emplace(q.id, now).first->second;
            mean += (now - mean) * (pace ? float(std::min(t_dt, 1.0)) : 1.0f / 120.0f); // (paced: a one-second mean in time)
            const float k_rare = mean > 1e-6f ? std::clamp(now / mean, 0.0f, 4.0f) : 1.0f;
            float k = k_rare;
            if (g_flame_at.count(q.id) != 0)
            {
              // (Fri 18 Dec, item E1) does every lantern keep Rare's flicker? Each lantern's least and most factor, every 20 s
              static std::unordered_map<uint32_t, std::pair<float, float>> s_span;
              static double s_from = t_now;
              auto &sp = s_span.try_emplace(q.id, k_rare, k_rare).first->second;
              sp.first = std::min(sp.first, k_rare);
              sp.second = std::max(sp.second, k_rare);
              if (t_now - s_from > 20.0)
              {
                uint32_t live = 0;
                float least = 4.0f, most = 0.0f;
                for (const auto &[id, p] : s_span)
                {
                  live += p.second - p.first > 0.02f ? 1u : 0u;
                  least = std::min(least, p.second - p.first);
                  most = std::max(most, p.second - p.first);
                }
                REXLOG_INFO("pdz_pt_lantern_flicker: {} of {} lanterns on their flames flicker as Rare's do (the factor's span in 20 s: {:.2f} to {:.2f}), on the {} strength",
                            live, s_span.size(), least, most, REXCVAR_GET(pdz_pt_lantern_strength_Fri18Dec) ? "common" : "table's");
                s_span.clear();
                s_from = t_now;
              }
            }
            // (Fri 25 Dec, pdz_pt_flicker_lanterns_only_Fri25Dec) ... measured on the Mansion's lanterns: only a lantern's lamp leaves the pace rule
            const bool rare_time = REXCVAR_GET(pdz_pt_flicker_lamp_rare_time_Wed23Dec) &&
                                   (!REXCVAR_GET(pdz_pt_flicker_lanterns_only_Fri25Dec) || g_flame_at.count(q.id) != 0);
            if (pace && !rare_time) // (Tue 22 Dec night, T2 item C: Rare times a lamp's flicker in seconds)
            {
              // (Sun 13 Dec, pdz_pt_flicker_pace_Sun13Dec) Rare's flicker is counted in game frames (the Mansion lanterns hold each
              // level 4-7 frames, made for 30 a second): Rare's own frames are played at 30 a second, eased from one to the next;
              // when that falls a quarter of a second behind the game it catches up (a toggling lamp loses a step, unseen). Only
              // a lamp that HOLDS its value most frames (a toggle); one that changes every frame (a smooth pulse) is as Rare gives it
              struct Pace
              {
                float v[64] = {};
                uint64_t n = 0; // Rare's values so far
                double rc = 0.0, t = -1.0; // where the playback is (in Rare's frames) and when it was moved last
                float prev = 1.0f;
                uint32_t holds = 0, seen = 0;
              };
              static std::unordered_map<uint32_t, Pace> s_pace;
              if (s_pace.size() > 4096)
              {
                s_pace.clear();
              }
              Pace &pc = s_pace[q.id];
              pc.v[pc.n % 64u] = k_rare;
              if (pc.n > 0)
              {
                ++pc.seen;
                pc.holds += std::fabs(k_rare - pc.prev) < 2e-3f ? 1u : 0u;
              }
              pc.prev = k_rare;
              ++pc.n;
              if (pc.seen > 600)
              {
                pc.seen /= 2;
                pc.holds /= 2;
              }
              const double newest = double(pc.n - 1);
              if (pc.t < 0.0 || t_now - pc.t > 0.5)
              {
                pc.rc = newest;
              }
              else
              {
                pc.rc += (t_now - pc.t) * 30.0;
              }
              pc.t = t_now;
              pc.rc = std::min(pc.rc, newest);
              if (newest - pc.rc > 7.5)
              {
                pc.rc = newest - 1.0; // (caught up)
              }
              if (pc.seen >= 30 && pc.holds * 2 >= pc.seen)
              {
                const uint64_t i0 = uint64_t(pc.rc), i1 = std::min<uint64_t>(i0 + 1, pc.n - 1);
                const float a = float(pc.rc - double(i0));
                k = pc.v[i0 % 64u] + (pc.v[i1 % 64u] - pc.v[i0 % 64u]) * a;
              }
            }
            if (flick_after)
            {
              if (keep_history && l.ck[0] == 0.0f)
              {
                g_flicker_steady.insert(q.id); // (Wed 16 Dec, B3)
              }
              // (Thu 10 Dec, pdz_pt_lamp_flicker_after_rr_Thu10Dec) traced steady; the change goes on after Ray
              // Reconstruction (kPfRrOut). A plain lamp's m0..m2 are never read (only a projected picture's): m2 = a
              // signature, w = Rare's factor - 1
              if (l.ck[0] == 0.0f && std::fabs(k - 1.0f) > 1e-4f)
              {
                l.m2[0] = 1234.5f;
                l.m2[1] = -777.25f;
                l.m2[2] = g_flame_at.count(q.id) != 0 ? 1.0f : 0.0f; // (Fri 25 Dec: 1 = a lantern's lamp; kPfRrOut's flat step)
                l.m2[3] = std::min(k, 2.0f) - 1.0f; // (the shader decodes it: x 2 on screen = x 3.7 light at most)
              }
              // (Tue 15 Dec day, item 3b, pdz_pt_flicker_meter_steady_Tue15Dec) the colour steady too: the exposure meter's
              // idea of Rare's light (PfRare: Rare's colour x its own falloff) and a lamp without a table strength read it
              if (FlickerMeterSteadyOn() && l.ck[0] == 0.0f && k_rare > 1e-3f)
              {
                for (int ci = 0; ci < 3; ++ci)
                {
                  l.col[ci] /= k_rare;
                }
              }
            }
            else
            {
              l.dir[3] *= k;
            }
            if (const float d2 = l.pos[0] * l.pos[0] + l.pos[1] * l.pos[1] + l.pos[2] * l.pos[2]; d2 < flick_near.d2)
            {
              flick_near = {d2, now, mean, k, q.id};
              flick_near_rare = k_rare;
            }
            // (Sun 13 Dec, pdz_pt_flicker_log_Sun13Dec) the nearest lamp that has flickered (Rare's factor 3 % off its mean once)
            static std::unordered_set<uint32_t> s_flickers;
            if (std::fabs(k_rare - 1.0f) > 0.03f && s_flickers.size() < 4096)
            {
              s_flickers.insert(q.id);
            }
            if (const float d2 = l.pos[0] * l.pos[0] + l.pos[1] * l.pos[1] + l.pos[2] * l.pos[2]; d2 < flick_live_d2 && s_flickers.count(q.id))
            {
              flick_live_d2 = d2;
              flick_live_id = q.id;
              flick_live_rare = k_rare;
              flick_live_k = k;
              flick_live_now = now;
            }
            static uint64_t s_flick_at = 0;
            static uint32_t s_flick = 0, s_steady = 0;
            (std::fabs(now - mean) > 0.05f * mean ? s_flick : s_steady) += 1;
            if (LogOn() && dev.frame_index() - s_flick_at > 600)
            {
              REXLOG_INFO("pdz_pt_full: lamp flicker (pdz_pt_lamp_flicker_Tue08Dec), last 600 frames: {} lamp-frames off their "
                          "mean by over 5 %, {} steady", s_flick, s_steady);
              s_flick_at = dev.frame_index();
              s_flick = s_steady = 0;
            }
          }
        }
        else if (burst_on && !q.spot && !q.pattern && q.reach >= 1500.0f)
        {
          // (Fri 11 Dec, features, milestone 3: pdz_pt_burst_lights_Fri11Dec) a light of Rare's that has faded in every list
          // since it came on is a burst: past Rare's reach by distance squared. One that holds or rises never is
          BurstLife &b = g_bursts[q.id];
          const float now = std::max({q.col[0], q.col[1], q.col[2]});
          const bool moved = std::fabs(b.pos[0] - q.pos[0]) + std::fabs(b.pos[1] - q.pos[1]) + std::fabs(b.pos[2] - q.pos[2]) >= 1.0f;
          if (b.frame + 2 < frame || moved)
          {
            b = BurstLife{}; // (it has just come on, or Rare's light object is now another light)
            std::copy(q.pos, q.pos + 3, b.pos);
            b.t_first = t_now; // (Sun 13 Dec, pdz_pt_flicker_pace_Sun13Dec)
            std::copy(q.col, q.col + 3, b.col0);
            b.c0 = now;
            b.start = q;
          }
          else if (burst_new_set && !b.never)
          {
            // fading from its first list on; a list or two without a change is allowed later (a list gathered twice in
            // one step of the game's), a rise never
            const bool fell = now < b.last * 0.999f, rose = now > b.last * 1.001f;
            b.holds = fell ? 0 : b.holds + 1;
            b.never = rose || (!fell && (!b.burst || b.holds > 2));
            b.burst = !b.never;
          }
          b.frame = frame;
          b.last = burst_new_set || b.last == 0.0f ? now : b.last;
          if (b.burst)
          {
            float reach = 1.0f;
            if (b.steps <= 0.0f && b.c0 > now && now > 0.0f)
            {
              b.steps = std::clamp(b.c0 / (b.c0 - now), 1.0f, 300.0f); // (Rare's even fall: 24 steps for the Mansion's fireworks)
            }
            if (pace && b.steps > 0.0f && b.t_first >= 0.0)
            {
              // (Sun 13 Dec, pdz_pt_flicker_pace_Sun13Dec) its colour by time: Rare's steps at 30 a second
              const float s = std::max(0.0f, 1.0f - float(t_now - b.t_first) * 30.0f / b.steps);
              lights::Light qs = b.start;
              std::copy(q.pos, q.pos + 3, qs.pos);
              for (int c = 0; c < 3; ++c)
              {
                qs.col[c] = b.col0[c] * s;
              }
              cf = State::Fetch{};
              l = FromWorld(qs, v, cf);
              l.dir[3] = s > 0.0f ? BurstStrength(qs, reach) : 0.0f;
              if (flog && s_flog_lines < 6000)
              {
                ++s_flog_lines;
                REXLOG_INFO("pdz_pt_flicker_log: t {:.4f} frame {} burst {:08X} rare {:.4f} shown {:.4f} (steps {:.1f})", t_now, frame, q.id,
                            b.c0 > 0.0f ? now / b.c0 : 0.0f, s, b.steps);
              }
            }
            else
            {
              l.dir[3] = BurstStrength(q, reach);
              if (flog && s_flog_lines < 6000)
              {
                ++s_flog_lines;
                REXLOG_INFO("pdz_pt_flicker_log: t {:.4f} frame {} burst {:08X} rare {:.4f} shown {:.4f}", t_now, frame, q.id,
                            b.c0 > 0.0f ? now / b.c0 : 0.0f, b.c0 > 0.0f ? now / b.c0 : 0.0f);
              }
            }
            l.pos[3] = reach;
            l.fall[3] = 77.0f; // (the mark the exposure meter knows a burst by: a point light's cone value is not read)
          }
        }
        // (Wed 16 Dec, pdz_pt_flicker_every_lamp_Wed16Dec) the lamps the rule above leaves out: no strength in the table (Rare's own
        // curve, its live colour), or a projected picture (its m0..m2 are in use). Judged by what it does, not by name: its strength has
        // turned (up to down or back, steps of 2 % and more) four times within two seconds, at one place. ck.w carries the change:
        // +-(2 + 0.4 x (factor - 1)), the sign = drawn by Rare or not, which is all its other readers ask (over or under 0.5)
        if (every_lamp && l.dir[3] >= 0.0f && l.fall[3] != 77.0f && (l.dir[3] == 0.0f || l.ck[0] != 0.0f))
        {
          struct Live
          {
            float pos[3] = {}, col[3] = {}, last = 0.0f, prev = 1.0f, v[64] = {};
            int way = 0;
            uint32_t turns = 0, holds = 0, seen = 0;
            double at[4] = {-10.0, -10.0, -10.0, -10.0}, rc = 0.0, t = -1.0;
            uint64_t n = 0, frame = 0;
            bool said = false;
          };
          static std::unordered_map<uint32_t, Live> s_live;
          if (s_live.size() > 4096)
          {
            s_live.clear();
          }
          const float now = std::max({q.col[0], q.col[1], q.col[2]});
          Live &e = s_live[q.id];
          if (e.n == 0 || e.frame + 60 < frame ||
              std::fabs(e.pos[0] - q.pos[0]) + std::fabs(e.pos[1] - q.pos[1]) + std::fabs(e.pos[2] - q.pos[2]) > 1.0f)
          {
            e = Live{}; // (new, or it has moved: a light that is carried about is no lamp)
            std::copy(q.pos, q.pos + 3, e.pos);
            std::copy(q.col, q.col + 3, e.col);
            e.last = now;
          }
          e.frame = frame;
          const int way = now > e.last * 1.02f + 1e-4f ? 1 : now < e.last * 0.98f - 1e-4f ? -1 : 0;
          if (way != 0)
          {
            if (e.way != 0 && way != e.way)
            {
              e.at[e.turns++ % 4u] = t_now;
            }
            e.way = way;
            e.last = now;
          }
          for (int c = 0; c < 3; ++c)
          {
            e.col[c] += (q.col[c] - e.col[c]) * float(std::min(t_dt, 1.0)); // (a one-second mean, as the table lamps')
          }
          const float mean = std::max({e.col[0], e.col[1], e.col[2]});
          const float k_rare = mean > 1e-4f ? std::clamp(now / mean, 0.0f, 4.0f) : 1.0f;
          // (pdz_pt_flicker_pace_Sun13Dec, as above: a toggling lamp's steps at Rare's 30 a second)
          e.v[e.n % 64u] = k_rare;
          if (e.n > 0)
          {
            ++e.seen;
            e.holds += std::fabs(k_rare - e.prev) < 2e-3f ? 1u : 0u;
          }
          e.prev = k_rare;
          ++e.n;
          if (e.seen > 600)
          {
            e.seen /= 2;
            e.holds /= 2;
          }
          const double newest = double(e.n - 1);
          e.rc = e.t < 0.0 || t_now - e.t > 0.5 ? newest : std::min(e.rc + (t_now - e.t) * 30.0, newest);
          e.t = t_now;
          if (newest - e.rc > 7.5)
          {
            e.rc = newest - 1.0;
          }
          if (e.turns >= 4u && t_now - e.at[e.turns % 4u] < 2.0 && mean > 1e-4f)
          {
            float k = k_rare;
            // (Fri 25 Dec, pdz_pt_flicker_lanterns_only_Fri25Dec: as above)
            const bool rare_time2 = REXCVAR_GET(pdz_pt_flicker_lamp_rare_time_Wed23Dec) &&
                                    (!REXCVAR_GET(pdz_pt_flicker_lanterns_only_Fri25Dec) || g_flame_at.count(q.id) != 0);
            if (pace && !rare_time2 && e.seen >= 30 && e.holds * 2 >= e.seen) // (T2 item C, as above)
            {
              const uint64_t i0 = uint64_t(e.rc), i1 = std::min<uint64_t>(i0 + 1, e.n - 1);
              k = e.v[i0 % 64u] + (e.v[i1 % 64u] - e.v[i0 % 64u]) * float(e.rc - double(i0));
            }
            std::copy(e.col, e.col + 3, l.col); // (traced at its mean)
            l.ck[3] = (l.ck[3] > 0.5f ? 1.0f : -1.0f) * (2.0f + 0.4f * (std::clamp(k, 0.0f, 2.0f) - 1.0f));
            if (keep_history)
            {
              g_flicker_steady.insert(q.id);
            }
            static uint32_t s_said = 0;
            if (!e.said && LogOn() && s_said < 60)
            {
              e.said = true;
              ++s_said;
              REXLOG_INFO("pdz_pt_flicker_every_lamp: lamp {:08X} at ({:.0f} {:.0f} {:.0f}) flickers ({}{}): mean colour {:.2f} {:.2f} {:.2f}, now x {:.2f}", q.id,
                          q.pos[0], q.pos[1], q.pos[2], l.dir[3] > 0.0f ? "in the table" : "not in the table", l.ck[0] != 0.0f ? ", a projected picture" : "",
                          e.col[0], e.col[1], e.col[2], k_rare);
            }
          }
        }
        patterns += q.pattern ? 1 : 0;
        drawn += q.drawn ? 1 : 0;
        plain += q.no_highlight ? 1 : 0;
        if (l.pos[0] * l.pos[0] + l.pos[1] * l.pos[1] + l.pos[2] * l.pos[2] < 250.0f * 250.0f)
        {
          auto it = s_lit.find(q.id);
          flash = flash || it == s_lit.end() || it->second + 1 < frame;
        }
        // (Fri 11 Dec, testing: pdz_pt_sky_flash_log_Fri11Dec) a light of Rare's that came on after the log began (a firework's
        // own light?): every frame of its first five seconds
        if (REXCVAR_GET(pdz_pt_sky_flash_log_Fri11Dec))
        {
          static std::unordered_map<uint32_t, uint64_t> s_first;
          static uint64_t s_began = 0;
          static int s_lines = 0;
          s_began = s_began ? s_began : frame;
          const uint64_t first = s_first.emplace(q.id, frame).first->second;
          if (first > s_began + 60 && frame - first < 300 && s_lines < 3000)
          {
            ++s_lines;
            REXLOG_INFO("pdz_pt_sky_flash_log: frame {} Rare's light {:08X} (on for {} frames) at {:.0f} {:.0f} {:.0f} (view) colour {:.3f} {:.3f} {:.3f} reach {:.0f} cm; "
                        "world {:.0f} {:.0f} {:.0f}, strength {:.0f} to {:.0f} cm (0 = Rare's reach), highlight {}",
                        frame, q.id, frame - first, l.pos[0], l.pos[1], l.pos[2], l.col[0], l.col[1], l.col[2], l.fall[0] < 0.0f ? -l.fall[1] / l.fall[0] : 0.0f,
                        q.pos[0], q.pos[1], q.pos[2], l.dir[3], l.dir[3] > 0.0f ? l.pos[3] : 0.0f, q.no_highlight ? "no" : "yes");
          }
        }
        if (mark_now && mark_lights.size() < 256)
        {
          // (the light's place is the view's here: its length is the distance from the camera)
          const float dist = std::sqrt(l.pos[0] * l.pos[0] + l.pos[1] * l.pos[1] + l.pos[2] * l.pos[2]);
          if (dist <= std::max(q.reach + 400.0f, 1500.0f))
          {
            const data::LightRow *mr = data::FindLight(q.id, q.pos);
            mark_lights.push_back({dist, fmt::format("lamp {:08X} at ({:.0f} {:.0f} {:.0f}), {:.0f} cm from the camera: {}{}{}, Rare's colour {:.3f} {:.3f} {:.3f}, reach {:.0f} cm, "
                                                     "{} by Rare this frame; lights table: {}; traced strength {:.0f} to {:.0f} cm{}",
                                                     q.id, q.pos[0], q.pos[1], q.pos[2], dist, q.spot ? "spot" : "point", q.pattern ? ", a pattern" : "",
                                                     q.no_highlight ? ", NO HIGHLIGHT (a fill light of Rare's)" : "", q.col[0], q.col[1], q.col[2], q.reach,
                                                     q.drawn ? "drawn" : "not drawn", !mr ? "no row" : mr->value < 0.0f ? "a row that switches it OFF" : "a row",
                                                     l.dir[3], l.pos[3], l.dir[3] < 0.0f ? " (OFF: gives no traced light)" : l.dir[3] == 0.0f ? " (no table strength: Rare's own fade)" : "")});
          }
        }
        s_lit[q.id] = frame;
        out.push_back(l);
        fetch.push_back(cf);
        g_world_light_keys.push_back(uint64_t(q.id) + 1u);
      }
      if (mark_now)
      {
        std::sort(mark_lights.begin(), mark_lights.end(), [](const MarkLight &a, const MarkLight &b) { return a.dist < b.dist; });
        REXLOG_INFO("pdz_pt_mark_lights: at the last F12 mark: {} of Rare's lights in this frame's list, {} of them round the camera (within their reach + 4 m, or 15 m); "
                    "the nearest {} follow", v.lights->lights.size(), mark_lights.size(), std::min<size_t>(mark_lights.size(), 24));
        for (size_t i = 0; i < mark_lights.size() && i < 24; ++i)
        {
          REXLOG_INFO("pdz_pt_mark_lights: {} {}", i + 1, mark_lights[i].text);
        }
      }
      // (Sun 20 Dec, C5: pdz_pt_lantern_without_lamp_Sun20Dec) lanterns Rare left without a lamp: that lantern's own lamp
      if (REXCVAR_GET(pdz_pt_lantern_without_lamp_Sun20Dec) && data::LevelActive())
      {
        for (const data::AddedLamp &a : data::AddedLamps())
        {
          if (out.size() >= kMaxAllLights - 64)
          {
            break;
          }
          if (REXCVAR_GET(pdz_pt_lantern_lamp_follows_Mon21Dec))
          {
            // (Mon 21 Dec night, C5) its lantern was seen and is gone: the lamp goes with it
            static std::unordered_map<uint32_t, uint8_t> s_had; // 1 seen with its lantern, 2 gone
            static const void *s_set = nullptr;
            if (s_set != &data::AddedLamps())
            {
              s_set = &data::AddedLamps();
              s_had.clear();
            }
            uint8_t &h = s_had[a.id];
            const bool there = LanternNear(a.pos, 150.0f);
            if (there && h != 1u)
            {
              static uint32_t s_met = 0;
              if (LogOn() && s_met++ < 64)
              {
                REXLOG_INFO("pdz_pt_lantern_lamp: added lamp {:08X} at {:.0f} {:.0f} {:.0f}: its lantern object is there{}", a.id, a.pos[0], a.pos[1], a.pos[2],
                            h == 2u ? " again" : "");
              }
              h = 1u;
            }
            else if (!there && h == 1u)
            {
              h = 2u;
              REXLOG_INFO("pdz_pt_lantern_lamp: added lamp {:08X} at {:.0f} {:.0f} {:.0f}: its lantern is gone, the lamp goes out", a.id, a.pos[0], a.pos[1], a.pos[2]);
            }
            if (h == 2u)
            {
              continue;
            }
          }
          lights::Light qa;
          qa.id = a.id;
          for (int c = 0; c < 3; ++c)
          {
            qa.pos[c] = a.pos[c];
            qa.col[c] = a.colour[c];
          }
          qa.dir[1] = -1.0f;
          qa.reach = a.reach_rare;
          qa.fall[0] = -1.0f / std::max(a.reach_rare, 1.0f);
          qa.fall[1] = 1.0f;
          State::Fetch cf{};
          LightGpu l = FromWorld(qa, v, cf);
          l.dir[3] = a.intensity;
          l.pos[3] = a.reach;
          out.push_back(l);
          fetch.push_back(cf);
          g_world_light_keys.push_back(uint64_t(a.id) + 1u);
        }
      }
      // (Sun 13 Dec, pdz_pt_flicker_pace_Sun13Dec) a burst whose light Rare has already taken away (its 24 frames went by faster
      // than 30 a second) stays on until its time is up
      if (pace && burst_on)
      {
        for (const auto &[bid, b] : g_bursts)
        {
          if (!b.burst || b.frame == frame || b.steps <= 0.0f || b.t_first < 0.0 || out.size() >= kMaxAllLights - 64)
          {
            continue;
          }
          const float s = 1.0f - float(t_now - b.t_first) * 30.0f / b.steps;
          if (s <= 0.0f)
          {
            continue;
          }
          lights::Light qs = b.start;
          for (int c = 0; c < 3; ++c)
          {
            qs.col[c] = b.col0[c] * s;
          }
          State::Fetch cf{};
          LightGpu l = FromWorld(qs, v, cf);
          float reach = 1.0f;
          l.dir[3] = BurstStrength(qs, reach);
          l.pos[3] = reach;
          l.fall[3] = 77.0f;
          out.push_back(l);
          fetch.push_back(cf);
          g_world_light_keys.push_back(uint64_t(bid) + 1u);
          if (flog && s_flog_lines < 6000)
          {
            ++s_flog_lines;
            REXLOG_INFO("pdz_pt_flicker_log: t {:.4f} frame {} burst {:08X} rare gone shown {:.4f} (kept on)", t_now, frame, bid, s);
          }
        }
      }
      if (flog && flick_live_id && s_flog_lines < 6000)
      {
        ++s_flog_lines;
        REXLOG_INFO("pdz_pt_flicker_log: t {:.4f} frame {} lamp {:08X} at {:.0f} cm rare {:.4f} shown {:.4f} (Rare's value {:.4f})", t_now, frame,
                    flick_live_id, std::sqrt(flick_live_d2), flick_live_rare, flick_live_k, flick_live_now);
      }
      data::EndLights();
      if (flick_near.id && LogOn() && frame % 15u == 0u)
      {
        REXLOG_INFO("pdz_pt_lamp_flicker: nearest lamp {:08X} at {:.0f} cm: Rare's value {:.4f}, its mean {:.4f}, factor {:.4f}",
                    flick_near.id, std::sqrt(flick_near.d2), flick_near.now, flick_near.mean, flick_near.k);
      }
      for (auto it = s_lit.begin(); it != s_lit.end();)
      {
        it = it->second + 2 < frame ? s_lit.erase(it) : std::next(it);
      }
      if (flash)
      {
        g_flash_lit_frame.store(frame, std::memory_order_relaxed);
      }
      static uint64_t s_said = 0;
      if (LogOn() && frame - s_said > 600)
      {
        s_said = frame;
        REXLOG_INFO("pdz_pt_full: the level's lights: {} placed, {} on (all traced), {} of them drawn by the game in this view, {} marked as having no "
                    "highlight, {} with a pattern",
                    v.lights->placed, out.size(), drawn, plain, patterns);
        // (Sat 5 Dec, the coverage report) every light Rare itself drew last frame against the traced ones: is there a
        // traced light at its place? One the game draws that the level's list does not hold is a light type not traced.
        uint32_t places = 0, matched = 0, missing = 0, missing_spot = 0, missing_lamp = 0;
        const LightGpu *worst[3] = {};
        float worst_v[3] = {};
        std::vector<const LightGpu *> seen_places;
        for (const LightGpu &d : g.lights_last)
        {
          bool again = false;
          for (const LightGpu *sp : seen_places)
          {
            const float x = sp->pos[0] - d.pos[0], y = sp->pos[1] - d.pos[1], z = sp->pos[2] - d.pos[2];
            if (x * x + y * y + z * z < 5.0f * 5.0f)
            {
              again = true;
              break;
            }
          }
          if (again)
          {
            continue; // (the game draws a light once for each part of the screen it reaches)
          }
          seen_places.push_back(&d);
          ++places;
          float best = 1e30f;
          for (const LightGpu &t : out)
          {
            const float x = t.pos[0] - d.pos[0], y = t.pos[1] - d.pos[1], z = t.pos[2] - d.pos[2];
            best = std::min(best, x * x + y * y + z * z);
          }
          if (best < 30.0f * 30.0f)
          {
            ++matched;
            continue;
          }
          ++missing;
          missing_spot += d.col[3] > 0.5f ? 1u : 0u;
          missing_lamp += d.pos[3] > 0.5f ? 1u : 0u;
          const float reach = d.fall[0] < 0.0f ? -d.fall[1] / d.fall[0] : 0.0f;
          const float val = std::max(d.col[0], std::max(d.col[1], d.col[2])) * reach;
          for (int k = 0; k < 3; ++k)
          {
            if (val > worst_v[k])
            {
              for (int j = 2; j > k; --j)
              {
                worst[j] = worst[j - 1];
                worst_v[j] = worst_v[j - 1];
              }
              worst[k] = &d;
              worst_v[k] = val;
              break;
            }
          }
        }
        REXLOG_INFO("pdz_pt_full: light coverage (valid with a still camera only): the game drew {} light draws last frame at {} places; a traced light within 30 cm: {}; NONE: {} "
                    "({} of those spots, {} lamps with a highlight or a pattern)",
                    g.lights_last.size(), places, matched, missing, missing_spot, missing_lamp);
        for (int k = 0; k < 3 && worst[k]; ++k)
        {
          const LightGpu &d = *worst[k];
          REXLOG_INFO("pdz_pt_full: light coverage: not traced: {} at view {:.0f} {:.0f} {:.0f}, colour {:.3f} {:.3f} {:.3f}, reach {:.0f} cm",
                      d.col[3] > 0.5f ? "a spot" : "a point light", d.pos[0], d.pos[1], d.pos[2], d.col[0], d.col[1], d.col[2],
                      d.fall[0] < 0.0f ? -d.fall[1] / d.fall[0] : 0.0f);
        }
      }
      return true;
    }
  } // namespace

  namespace
  {
    uint64_t g_probe_lamp_frame = ~0ull;
    float g_probe_lamp_layer = -1.0f;
    uint32_t g_sun_slot = ~0u; // (Fri 11 Dec, item 2a) the sun record's place in this frame's lights
  } // namespace
  void SetFrame(const ViewMatrix &view, const float *sun_rows, const uint8_t *sun_fetch, const float c0[4])
  {
    if (g_inset_view)
    {
      g_fv.now = view; // (the inset: its camera only; the frames' history stays the main view's)
      g_fv.tan[0] = std::fabs(c0[0]);
      g_fv.tan[1] = std::fabs(c0[1]);
      return;
    }
    g_fv.before = g_fv.last;
    g_fv.last = g_fv.now;
    g_fv.tan[0] = std::fabs(c0[0]);
    g_fv.tan[1] = std::fabs(c0[1]);
    g_fv.now = view;
    if (g_fv.have_sun != (sun_rows && sun_fetch))
    {
      REXLOG_INFO("pdz_pt_full: the sun here {}", sun_rows ? "has a moving pattern (the game's second sun program)" : "is plain");
    }
    g_fv.have_sun = sun_rows && sun_fetch;
    if (g_fv.have_sun)
    {
      std::memcpy(g_fv.sun_rows, sun_rows, sizeof(g_fv.sun_rows));
      std::memcpy(g_fv.sun_fetch, sun_fetch, sizeof(g_fv.sun_fetch));
    }
    if (const int32_t left = REXCVAR_GET(pdz_pt_pattern_log_Wed09Dec); left > 0)
    {
      static uint64_t s_n = 0;
      static double s_t0 = 0.0;
      const double t = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
      if (s_t0 == 0.0)
      {
        s_t0 = t;
      }
      REXLOG_INFO("pdz_pt_pattern_log: #{} t {:.2f} ms; sun pattern {} rows z {:.5f} {:.5f} {:.5f} {:.5f}; lamp layer {:.5f} (frame {})", ++s_n,
                  t - s_t0, g_fv.have_sun, g_fv.sun_rows[8], g_fv.sun_rows[9], g_fv.sun_rows[10], g_fv.sun_rows[11], g_probe_lamp_layer,
                  int64_t(g_probe_lamp_frame));
      REXCVAR_SET(pdz_pt_pattern_log_Wed09Dec, left - 1);
    }
  }

  // (Fri 11 Dec, item 2a: the Datacore sun lost in 1 of 4 runs) UNGATED, so the owner's own play log catches it: one line when
  // the traced sun goes dark or comes back, or its moving pattern goes or comes. Its colour and direction are Rare's c[1] /
  // c[2] as the trace gets them; the pattern's record slot; when Rare last drew its sun shadow map (the casters' pass). At
  // most 30 lines a minute: a sun flapping every frame is counted, not logged line by line
  void NoteSunState(const float *constants, uint64_t frame)
  {
    static int s_state = -1;
    static uint64_t s_since = 0;
    static std::chrono::steady_clock::time_point s_win{};
    static uint32_t s_lines = 0, s_quiet = 0;
    if (!constants || !FullOn())
    {
      return;
    }
    const float *dir = constants + 8, *col = constants + 12;
    const bool dark = std::max({col[0], col[1], col[2]}) < 1.0e-4f;
    const int state = (dark ? 1 : 0) | (g_fv.have_sun ? 2 : 0);
    if (state == s_state)
    {
      return;
    }
    const int was = s_state;
    const uint64_t held = s_since ? frame - s_since : 0;
    s_state = state;
    s_since = frame;
    const auto now = std::chrono::steady_clock::now();
    if (now - s_win > std::chrono::minutes(1))
    {
      s_win = now;
      s_lines = 0;
    }
    if (++s_lines > 30)
    {
      ++s_quiet;
      return;
    }
    REXLOG_INFO("pdz_pt_sun: the traced sun is {} (was {}), colour {:.4f} {:.4f} {:.4f}, towards {:.3f} {:.3f} {:.3f}; moving pattern {} "
                "(record slot {}); Rare's sun shadow map last drawn {}; level '{}'; frame {}, {} frames in the last state; {} changes "
                "not logged (over 30 a minute)",
                dark ? "DARK" : "LIT", was < 0 ? "start" : (was & 1) ? (was & 2 ? "dark, pattern" : "dark") : (was & 2 ? "lit, pattern" : "lit"),
                col[0], col[1], col[2], dir[0], dir[1], dir[2], g_fv.have_sun ? "ON" : "OFF", int64_t(g_sun_slot == ~0u ? -1 : int64_t(g_sun_slot)),
                g_sun_map_frame ? fmt::format("{} frames ago", frame - g_sun_map_frame) : std::string("never (or not followed)"),
                data::ActiveLevel(), frame, held, s_quiet);
  }

  void OnLightDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be)
  {
    if (!ps_constants_be)
    {
      return;
    }
    if (g.lights_frame != dev.frame_index())
    {
      if (g.lights_frame != ~0ull)
      {
        g.lights_last.swap(g.lights_now);
        g.cookies_last.swap(g.cookies_now);
        // (Fri 4 Dec) Rare's own muzzle-flash light (a point light at the muzzle, 3 m reach, two frames a shot) is one
        // of these lights and is traced like any other. A light that comes or goes within 2.5 m of the eye counts as
        // a flash for the denoisers (two frames of memory while it is lit and just after), so it neither arrives
        // late nor lingers.
        static uint32_t s_near_last = 0;
        uint32_t n_near = 0;
        for (const LightGpu &q : g.lights_last)
        {
          n_near += q.pos[0] * q.pos[0] + q.pos[1] * q.pos[1] + q.pos[2] * q.pos[2] < 250.0f * 250.0f ? 1u : 0u;
        }
        if (n_near != s_near_last && !lights::On())
        {
          g_flash_lit_frame.store(dev.frame_index(), std::memory_order_relaxed);
        }
        s_near_last = n_near;
      }
      g.lights_now.clear();
      g.cookies_now.clear();
      g.lights_frame = dev.frame_index();
    }
    if (g.lights_now.size() >= kMaxLights)
    {
      return;
    }
    LightGpu l{};
    for (int i = 0; i < 4; ++i)
    {
      l.col[i] = LoadBeF(ps_constants_be + 16 + 4 * i);
      l.pos[i] = LoadBeF(ps_constants_be + 32 + 4 * i);
      l.fall[i] = LoadBeF(ps_constants_be + 48 + 4 * i);
      l.dir[i] = LoadBeF(ps_constants_be + 64 + 4 * i);
    }
    l.dir[3] = 0.0f; // (Mon 7 Dec) dir.w is the lights table's value (none here); Rare's c4.w is not read by any pass
    // the spot cone (Rare's 1E07BBDB / 93ACFA02 / EF86F199: saturate(saturate(L . c4) * c3.z + c3.w))
    l.col[3] = (ps_hash == 0x1E07BBDB64BC0D56ull || ps_hash == 0x93ACFA0202BC4FF0ull || ps_hash == 0xEF86F1994667D548ull) ? 1.0f : 0.0f;
    // (add-on) Rare's light type: 1 = a lamp that makes highlights (the two light programs with specular), 0 = a
    // diffuse-only light (no highlight: what Rare placed to fake bounced light, the fill lights)
    // (Fri 4 Dec, part 4) a light with a cone or a projected pattern is a lamp too, highlight or not: the Nightclub's mirror
    // ball and its patterned spotlights, the Mansion's lanterns (their lattice is the pattern). Bounced light has neither
    l.pos[3] = (ps_hash == 0x1E07BBDB64BC0D56ull || ps_hash == 0xF81BAF1C00AEF550ull || ps_hash == 0xEF86F1994667D548ull ||
                ps_hash == 0x858ECD686F0B70C5ull || ps_hash == 0x93ACFA0202BC4FF0ull)
                   ? 1.0f
                   : 0.0f;
    // a light with no reach or no colour adds nothing
    if (!(l.fall[0] < 0.0f) || (l.col[0] <= 0.0f && l.col[1] <= 0.0f && l.col[2] <= 0.0f))
    {
      return;
    }
    // (Fri 4 Dec, testing) the lights near the eye (within 3 m), to find Rare's own muzzle-flash light
    if (REXCVAR_GET(pdz_pt_full_light_log_Fri04Dec))
    {
      // every light of one frame in 60
      const uint64_t f = dev.frame_index();
      if (f % 60 == 0)
      {
        const char *kind = ps_hash == 0x1E07BBDB64BC0D56ull   ? "spot, highlight"
                           : ps_hash == 0xF81BAF1C00AEF550ull ? "point, highlight"
                           : ps_hash == 0x93ACFA0202BC4FF0ull ? "spot, diffuse only"
                           : ps_hash == 0xEF86F1994667D548ull ? "spot with a pattern"
                           : ps_hash == 0x858ECD686F0B70C5ull ? "point with a pattern"
                                                              : "point, diffuse only";
        REXLOG_INFO("pdz_pt_full light log: frame {} {} ({:016x}) at view {:.0f} {:.0f} {:.0f} colour {:.3f} {:.3f} {:.3f} reach {:.0f} cm", f, kind,
                    ps_hash, l.pos[0], l.pos[1], l.pos[2], l.col[0], l.col[1], l.col[2], l.fall[0] < 0.0f ? -l.fall[1] / l.fall[0] : 0.0f);
      }
    }
    State::Fetch cf{};
    if (ps_hash == 0xEF86F1994667D548ull)
    {
      for (int i = 0; i < 4; ++i)
      {
        l.m0[i] = LoadBeF(ps_constants_be + 16 * 13 + 4 * i);
        l.m1[i] = LoadBeF(ps_constants_be + 16 * 14 + 4 * i);
        l.m2[i] = LoadBeF(ps_constants_be + 16 * 15 + 4 * i);
      }
      l.ck[0] = -1.0f; // wanted: its table index is set when the frame's tables are made
      l.ck[1] = LoadBeF(ps_constants_be + 16 * 16 + 12);
      l.ck[2] = 1.0f; // a projected (spot) pattern
      std::memcpy(cf.b, r.fetch_be + 3u * shadow::dev::kFetchConstantBytes, sizeof(cf.b));
    }
    else if (ps_hash == 0x858ECD686F0B70C5ull)
    {
      // Rare's point light with a pattern on every side (program 858ECD68): the direction from the surface to the lamp
      // through c[13..15], Rare's cube instruction (the largest axis picks a side, the other two its 2D place), the
      // pattern from a 3D texture's layer c[12].w
      for (int i = 0; i < 4; ++i)
      {
        l.m0[i] = LoadBeF(ps_constants_be + 16 * 13 + 4 * i);
        l.m1[i] = LoadBeF(ps_constants_be + 16 * 14 + 4 * i);
        l.m2[i] = LoadBeF(ps_constants_be + 16 * 15 + 4 * i);
      }
      l.ck[0] = -1.0f;
      l.ck[1] = LoadBeF(ps_constants_be + 16 * 12 + 12);
      l.ck[2] = 2.0f; // a pattern on every side of a point light
      if (g_probe_lamp_frame != dev.frame_index()) // (Wed 9 Dec, pdz_pt_pattern_log_Wed09Dec) the frame's first patterned lamp
      {
        g_probe_lamp_frame = dev.frame_index();
        g_probe_lamp_layer = l.ck[1];
      }
      std::memcpy(cf.b, r.fetch_be + 3u * shadow::dev::kFetchConstantBytes, sizeof(cf.b));
    }
    CheckLight(dev, l);
    l.ck[3] = 1.0f; // (drawn by the game)
    g.lights_now.push_back(l);
    g.cookies_now.push_back(cf);
  }

  namespace
  {
    struct ViewNote
    {
      uint32_t sequence = 0;
      ViewMatrix v;
    };
    std::mutex g_view_lock;
    ViewNote g_views[32];
    uint32_t g_view_next = 0;
  } // namespace

  void NoteViewMatrix(uint32_t record_sequence, const float m[16], uint32_t batch, std::shared_ptr<const lights::Set> set)
  {
    ViewNote n;
    n.v.lights = std::move(set);
    n.sequence = record_sequence;
    n.v.batch = batch;
    // Row i of the rotation is m[4i .. 4i+2] (Rare's c4, the world's up in view space, is its second column); the
    // translation is the fourth column, or, when that is empty and the fourth row is not, the matrix is the camera's
    // own (camera-to-world): view = R (p - row 3).
    const bool camera_form = std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]) < 1e-4f &&
                             std::fabs(m[12]) + std::fabs(m[13]) + std::fabs(m[14]) > 1e-4f;
    for (int i = 0; i < 3; ++i)
    {
      for (int k = 0; k < 3; ++k)
      {
        n.v.rot[3 * i + k] = m[4 * i + k];
      }
      n.v.pos[i] = camera_form ? -(m[4 * i] * m[12] + m[4 * i + 1] * m[13] + m[4 * i + 2] * m[14]) : m[4 * i + 3];
    }
    n.v.have = true;
    std::lock_guard<std::mutex> hold(g_view_lock);
    g_views[g_view_next++ % 32u] = n;
  }

  ViewMatrix ViewMatrixFor(uint32_t record_sequence)
  {
    std::lock_guard<std::mutex> hold(g_view_lock);
    ViewMatrix best;
    uint32_t best_age = 0xFFFFFFFFu;
    for (const ViewNote &n : g_views)
    {
      const uint32_t age = record_sequence - n.sequence; // the note comes before the draws its pass records
      if (n.v.have && age < 4096u && age < best_age)
      {
        best_age = age;
        best = n.v;
      }
    }
    return best;
  }

  namespace
  {
    struct SoftTable
    {
      std::unordered_map<uint64_t, uint32_t> place; // a picture's fetch constant -> its place
      std::vector<uint32_t> tex;                    // the place's texture this frame (~0u: not in this frame)
      std::vector<uint8_t> done;
      uint32_t next = 0, jobs = 0, job[kSoftJobs][2] = {};
      bool on = true;
    } g_soft;
    void SoftBegin()
    {
      g_soft.on = REXCVAR_GET(pdz_pt_full_refl_soft_Fri04Dec);
      if (g_soft.place.size() >= kSoftSlots)
      {
        g_soft.place.clear();
        g_soft.done.clear();
      }
      g_soft.tex.assign(kSoftSlots, ~0u);
      g_soft.done.resize(kSoftSlots, 0);
    }
    // the place + 1 of a picture (0 = no room: a mirror, as before)
    uint32_t SoftPlace(const uint8_t *fetch, uint32_t tex)
    {
      if (!g_soft.on)
      {
        return 0;
      }
      const uint64_t fk = XXH3_64bits(fetch, shadow::dev::kFetchConstantBytes);
      auto it = g_soft.place.find(fk);
      if (it == g_soft.place.end())
      {
        if (g_soft.place.size() >= kSoftSlots)
        {
          return 0;
        }
        it = g_soft.place.emplace(fk, uint32_t(g_soft.place.size())).first;
      }
      g_soft.tex[it->second] = tex;
      return it->second + 1;
    }
    void SoftPick()
    {
      g_soft.jobs = 0;
      auto add = [](uint32_t p) {
        g_soft.job[g_soft.jobs][0] = p;
        g_soft.job[g_soft.jobs++][1] = g_soft.tex[p];
        g_soft.done[p] = 1;
      };
      // (Tue 15 Dec night, pdz_pt_refl_soft_steady_Tue15Dec) every new picture at once, so no reflection changes on the screen later
      const bool steady = REXCVAR_GET(pdz_pt_refl_soft_steady_Tue15Dec);
      for (uint32_t p = 0; p < kSoftSlots && g_soft.jobs < (steady ? kSoftJobs - 1 : 3u); ++p)
      {
        if (g_soft.tex[p] != ~0u && !g_soft.done[p])
        {
          add(p);
        }
      }
      g_soft.next = (g_soft.next + 1) % (kSoftSlots * 4); // (one place every fourth frame: its picture may have been still loading)
      if (const uint32_t p = steady ? g_soft.next % kSoftSlots : g_soft.next / 4; (steady || g_soft.next % 4 == 0) && g_soft.tex[p] != ~0u)
      {
        add(p);
      }
    }
  } // namespace
  // (Tue 15 Dec night) the table's texture was made again (empty: all mirrors), e.g. path tracing switched off and on: every picture
  // not worked out this very frame is owed again. Before, each stayed marked done and came back one every fourth frame: a surface
  // looked a mirror for up to 17 s and then went dull (the owner's marks 6-10: the Falcon by the Mansion's lantern)
  void SoftTableLost()
  {
    if (!REXCVAR_GET(pdz_pt_refl_soft_steady_Tue15Dec))
    {
      return;
    }
    std::fill(g_soft.done.begin(), g_soft.done.end(), uint8_t(0));
    for (uint32_t i = 0; i < g_soft.jobs; ++i)
    {
      g_soft.done[g_soft.job[i][0]] = 1;
    }
  }
  uint32_t SoftJobs(uint32_t out[kSoftJobs][2])
  {
    std::memcpy(out, g_soft.job, sizeof(g_soft.job));
    return g_soft.jobs;
  }
  bool EdgeCheckOn() { return REXCVAR_GET(pdz_pt_full_edge_check_Sat05Dec); }
  bool GunOn() { return FullOn() && REXCVAR_GET(pdz_pt_full_gun_Sat05Dec); }
  bool Ultra5090On() { return FullOn() && REXCVAR_GET(pdz_pt_preset_5090_ultra_Mon07Dec); } // (Mon 7 Dec, part 4)
  // (Tue 8 Dec, p30 merge) Recommended() is defined once, with the water switches above (Track B's place)
  bool FogOnceOn() { return FullOn() && (REXCVAR_GET(pdz_pt_fog_once_Mon07Dec) || REXCVAR_GET(pdz_pt_preset_5090_ultra_Mon07Dec) || Recommended("pdz_pt_fog_once_Mon07Dec")); } // (Mon 7 Dec, part 4)
  bool GuideMipOn() { return FullOn() && REXCVAR_GET(pdz_pt_guide_mip_Mon07Dec); } // (Mon 7 Dec, part 4)
  // (Thu 10 Dec, TRACK C) pdz_pt_frosted_panes_Thu10Dec on this level
  bool FrostedOn()
  {
    // (p42, the owner Fri 06:00: out of the preset: no visible change in those proof shots, laser room still red.
    // Fri 11 Dec, features, milestone 4 "laser-room round windows (Rare's frosted floral glass)": back IN the preset from f7:
    // at mark 150 the pane is see-through and nearly invisible without it and Rare's blue floral glass with it (run
    // m4a_glass_Fri11Dec, P / F / O). The room stays red: its light is its red lamps)
    if (!FullOn() || !REXCVAR_GET(pdz_pt_frosted_panes_Thu10Dec)) // (Wed 30 Dec, the owner 19:07: out of the preset again: 28 to 38 frames a second right at the window; "the window is opaque", fine as it is)
    {
      return false;
    }
    const std::string levels = " " + std::string(REXCVAR_GET(pdz_pt_frosted_levels_Thu10Dec)) + " ";
    const std::string lv = data::ActiveLevel();
    return levels.find(" all ") != std::string::npos || (!lv.empty() && levels.find(" " + lv + " ") != std::string::npos);
  }
  bool FrostedProgram(uint64_t ps)
  {
    thread_local std::string t_list = "\x01"; // (Thu 17 Dec, speed: parsed when it changes, not per piece)
    thread_local std::vector<uint64_t> t_ps;
    if (const std::string now = REXCVAR_GET(pdz_pt_frosted_programs_Thu10Dec); now != t_list)
    {
      t_list = now;
      t_ps.clear();
      for (size_t at = 0; at < now.size();)
      {
        const size_t e = std::min(now.find(' ', at), now.size());
        if (e - at == 16)
        {
          t_ps.push_back(std::strtoull(now.substr(at, 16).c_str(), nullptr, 16));
        }
        at = e + 1;
      }
    }
    return std::find(t_ps.begin(), t_ps.end(), ps) != t_ps.end();
  }
  // (Thu 10 Dec, TRACK C) pdz_pt_bounce_dark_extra_Thu10Dec on this level: extra bounce rays where no direct light is found
  int32_t BounceDarkExtra()
  {
    const int32_t n = FullOn() ? REXCVAR_GET(pdz_pt_bounce_dark_extra_Thu10Dec) : 0;
    if (n <= 0)
    {
      return 0;
    }
    const std::string levels = " " + std::string(REXCVAR_GET(pdz_pt_bounce_dark_levels_Thu10Dec)) + " ";
    const std::string lv = data::ActiveLevel();
    return levels.find(" all ") != std::string::npos || (!lv.empty() && levels.find(" " + lv + " ") != std::string::npos) ? std::min(n, 7) : 0;
  }
  int32_t PathsPerPixel() { const int32_t n = REXCVAR_GET(pdz_pt_paths_Mon07Dec); return n >= 4 ? 4 : n >= 2 ? 2 : 1; } // (Mon 7 Dec, part 4)
  bool InsetOn() { return FullOn() && REXCVAR_GET(pdz_pt_inset_Sat05Dec) && !REXCVAR_GET(pdz_pt_inset_rare_Mon21Dec); } // (Mon 21 Dec, C9)
  bool SmallViewOn() { return FullOn() && REXCVAR_GET(pdz_pt_small_view_Sat19Dec); }
  bool LetterboxOn() { return FullOn() && REXCVAR_GET(pdz_pt_letterbox_Sun06Dec); }
  bool LetterboxCopyBarsOn() { return FullAtStart() && REXCVAR_GET(pdz_pt_letterbox_copy_bars_Tue22Dec); } // (Tue 22 Dec, gold, D2)
  int32_t LetterboxDirtyTest() { return FullAtStart() ? REXCVAR_GET(pdz_test_letterbox_dirty_Tue22Dec) : 0; }
  bool RestirOn() { return FullOn() && REXCVAR_GET(pdz_pt_restir_Sun06Dec); }
  int CausticReach() { return FullOn() ? std::clamp(REXCVAR_GET(pdz_pt_caustic_unshadowed_Sun13Dec), 0, 3) : 0; } // (Sun 13 Dec overnight, Fix 4b test)
  bool CausticStrengthOn() { return FullOn() && REXCVAR_GET(pdz_pt_caustic_reach_Sun13Dec); } // (Sun 13 Dec overnight, Fix 4b: OFF, no visible change at the arch)
  bool LampShadowsOn() { return REXCVAR_GET(pdz_pt_lamp_shadows_Sun06Dec); }
  bool LanternCandleOn() { return FullOn() && REXCVAR_GET(pdz_pt_lantern_candle_Wed09Dec); }
  float LanternCandleCm() { return float(REXCVAR_GET(pdz_pt_lantern_candle_cm_Wed09Dec)); }
  bool FillLightsOn() { return FullOn() && REXCVAR_GET(pdz_pt_fill_lights_Sun06Dec); }
  bool GlowWhereUnlitOn() { return FullOn() && REXCVAR_GET(pdz_pt_glow_where_unlit_Sun06Dec); }
  bool GlowOnePassOn() { return FullOn() && REXCVAR_GET(pdz_pt_glow_one_pass_Sun06Dec); }
  int32_t LightProbe() { return FullOn() && LogOn() ? REXCVAR_GET(pdz_pt_light_probe_Sun06Dec) : 0; }
  bool ReferenceOn() { return FullOn() && REXCVAR_GET(pdz_pt_reference_Mon07Dec); } // (Mon 7 Dec)
  // (Tue 8 Dec, TRACK B) pdz_pt_reference_refl_Tue08Dec: 1 the reflections traced as Ray Reconstruction gets them, 2 added up plainly
  uint32_t ReferenceRefl() { return ReferenceOn() ? uint32_t(std::clamp(REXCVAR_GET(pdz_pt_reference_refl_Tue08Dec), 0, 15)) : 0u; }
  // (Mon 7 Dec, rebuild part 1, testing) the level census
  int32_t CensusMon07Dec() { return FullOn() && LogOn() ? REXCVAR_GET(pdz_pt_census_Mon07Dec) : 0; }
  namespace
  {
    std::atomic<bool> g_census_wanted{false};
    std::vector<CensusPiece> g_census_pieces; // (the renderer's thread)
    uint64_t g_census_list_frame = ~0ull;
  } // namespace
  void SetCensusPiecesWanted(bool on) { g_census_wanted = on; }
  bool CensusPiecesWanted() { return g_census_wanted; }
  // (Mon 7 Dec, part 3, testing tool) the crosshair readout, the picker and the surface census
  bool ReadoutWanted() { return FullOn() && REXCVAR_GET(pdz_pt_material_readout_Mon07Dec); }
  int32_t MaterialSetWanted() { return ReadoutWanted() ? REXCVAR_GET(pdz_pt_material_set_Mon07Dec) : 0; }
  void MaterialSetDone() { REXCVAR_SET(pdz_pt_material_set_Mon07Dec, 0); }
  void SetReadout(const std::string &text)
  {
    static uint32_t s_tick = 0; // (testing: the read-out in the log too, every 60th)
    if (s_tick++ % 60 == 0)
    {
      REXLOG_INFO("pdz_pt_readout: {}", text);
    }
    REXCVAR_SET(pdz_pt_material_under_crosshair_Mon07Dec, text);
  }
  std::string Readout() { return REXCVAR_GET(pdz_pt_material_under_crosshair_Mon07Dec); }
  // (Mon 7 Dec, p25, the material inspector; the renderer's thread) the traced pieces now loaded that use a program
  uint32_t PiecesWithProgram(uint64_t ps)
  {
    uint32_t n = 0;
    for (const auto &[key, m] : g.mats)
    {
      n += m.ps == ps ? 1u : 0u;
    }
    return n;
  }
  namespace
  {
    std::vector<std::pair<uint64_t, uint64_t>> g_pick_geo; // (program, piece) by geometry, the last frame's
  }
  void PickGeometry(std::vector<std::pair<uint64_t, uint64_t>> &out) { out = g_pick_geo; }
  const std::vector<CensusPiece> &CensusPieces(uint64_t &frame)
  {
    frame = g_census_list_frame;
    return g_census_pieces;
  }
  // (Tue 8 Dec, TRACK B, testing tool: pdz_pt_char_census_Tue08Dec) the character materials census. The game's thread names
  // the pool slots (Rare's model name of the object and of what it hangs on); the renderer's thread notes each captured piece
  // of a slot, of a skinned model and of the first-person gun / hands, and the record the rays get for it. Switched off: the log
  namespace
  {
    struct CharPiece
    {
      uint32_t pt_info = 0, what = 0, model = 0, triangles = 0, draws = 0;
      uint64_t vs = 0, gps = 0;
      bool skinned = false, bones = false, first_person = false, have_rec = false;
      MaterialGpu rec;
      // (the character materials table) the names of its object (copied when the slot's object changes) and its row
      uint32_t names_info = ~0u, row_info = ~0u, row_state = ~0u;
      uint64_t row_ps = 0;
      std::string names;
      const chars::Row *row = nullptr;
    };
    KeyMap<CharPiece> g_char_pieces; // (the renderer's thread)
    std::mutex g_char_mutex;
    std::unordered_map<uint32_t, std::string> g_char_names; // by pool slot (written by the game's thread)
    bool g_char_was = false;
    std::string TextureText(const uint8_t *fetch)
    {
      const FetchDecoded d = DecodeFetch(fetch);
      return d.type == 2 && d.base_address ? fmt::format("{}x{} format {} at {:08X}", d.width, d.height, d.format, d.base_address) : std::string("-");
    }
  } // namespace
  bool CharCensusOn() { return FullOn() && REXCVAR_GET(pdz_pt_char_census_Tue08Dec); }
  // the pieces' model names are kept for the census and while a group of the character materials table is switched on
  bool CharNamesWanted() { return FullOn() && (REXCVAR_GET(pdz_pt_char_census_Tue08Dec) || chars::AnyOn()); }
  // (the renderer's thread) the character materials table's row for a piece, nullptr = none. The row is looked up again when
  // the piece's object or its material program changes
  static const chars::Row *CharRowOf(uint64_t key, uint64_t ps, const uint8_t *colour_fetch, bool first_person)
  {
    const auto it = g_char_pieces.find(key);
    if (it == g_char_pieces.end())
    {
      return nullptr;
    }
    CharPiece &p = it->second;
    if (p.names_info != p.pt_info)
    {
      p.names_info = p.pt_info;
      p.names.clear();
      {
        std::lock_guard<std::mutex> lock(g_char_mutex);
        // (the slot's model asset by Rare's name, key | 0x10000; the model Rare's mesh drawer was given, by its pointer;
        // the slot's object's name chain)
        const uint32_t slot = p.pt_info & 0xFFFu;
        const auto none = g_char_names.end();
        const auto as = slot ? g_char_names.find((slot - 1) | 0x10000u) : none, nm = slot ? g_char_names.find(slot - 1) : none;
        const auto md = g_char_names.find(p.model & ~7u);
        p.names = (as != none ? as->second : std::string("-")) + " ; " + (md != none ? md->second : std::string("-")) + " ; " +
                  (nm != none ? nm->second : std::string("?"));
        for (char &ch : p.names)
        {
          ch = char(std::tolower(static_cast<unsigned char>(ch))); // (the table's rows name models in lower case)
        }
        if (as == none && md == none)
        {
          p.names_info = ~0u; // (not named yet: asked again)
        }
      }
      p.row_info = ~0u;
    }
    // (also when a group's switch has changed: the rows that count are those of the groups that are on)
    const uint32_t state = chars::State();
    if (p.row_info != p.pt_info || p.row_ps != ps || p.row_state != state)
    {
      p.row_state = state;
      p.row_info = p.names_info == p.pt_info ? p.pt_info : ~0u;
      p.row_ps = ps;
      const FetchDecoded d = colour_fetch ? DecodeFetch(colour_fetch) : FetchDecoded{};
      p.row = chars::Find(ps, p.names, d.type == 2 ? d.width : 0u, d.type == 2 ? d.height : 0u, first_person || p.first_person || (p.what & 0x800000u) != 0);
    }
    return p.row;
  }
  void CharCensusName(uint32_t slot, const std::string &name)
  {
    std::lock_guard<std::mutex> lock(g_char_mutex);
    if (g_char_names.size() < 20000)
    {
      g_char_names[slot] = name;
    }
  }
  void CharCensusNote(uint64_t key, uint32_t pt_info, uint32_t model, uint64_t vs, uint64_t gps, bool skinned, bool bones, bool first_person,
                      uint32_t triangles)
  {
    // (Thu 10 Dec, TRACK B) pdz_pt_coverage_census_Thu10Dec: every piece (level geometry and effects too), for the coverage pass
    const bool every = REXCVAR_GET(pdz_pt_coverage_census_Thu10Dec);
    if (!key || (!every && (pt_info & 0xFFFu) == 0 && !skinned && !first_person && !(pt_info & 0x840000u)) || g_char_pieces.size() >= 20000)
    {
      return;
    }
    CharPiece &p = g_char_pieces[key];
    p.pt_info = pt_info & 0xFF000FFFu; // (the slot and its object's change number: what the names and the row hang on)
    p.what = pt_info;
    p.model = model;
    p.vs = vs;
    p.gps = gps;
    p.skinned = skinned;
    p.bones = bones;
    p.first_person = first_person;
    p.triangles = triangles;
    ++p.draws;
  }
  static void CharCensusLog()
  {
    std::unordered_map<uint32_t, std::string> names;
    {
      std::lock_guard<std::mutex> lock(g_char_mutex);
      names = g_char_names; // (kept: the game's thread names a slot once an object)
    }
    REXLOG_INFO("pdz_pt_chars: {} pieces noted, {} pool slots named", g_char_pieces.size(), names.size());
    for (const auto &[key, p] : g_char_pieces)
    {
      const uint32_t slot = p.pt_info & 0xFFFu;
      const auto nm = slot ? names.find(slot - 1) : names.end(), as = slot ? names.find((slot - 1) | 0x10000u) : names.end();
      const auto md = names.find(p.model & ~7u);
      const std::string name_text = (as != names.end() ? as->second : md != names.end() ? md->second : std::string("?")) + " ; " +
                                    (nm != names.end() ? nm->second : std::string("?"));
      std::string mat = "no material draw", tex = "-", row = "-";
      uint64_t ps = 0;
      if (const auto mt = g.mats.find(key); mt != g.mats.end())
      {
        const Material &m = mt->second;
        ps = m.ps;
        mat = fmt::format("colour {} | spec {} F0 {:.3f} {:.3f} {:.3f} own {:.3f} level {:.4f} | env {} {:.3f} {:.3f} {:.3f}{} | glow {}",
                          m.mode == 1 ? fmt::format("constant {:.3f} {:.3f} {:.3f}", m.col[0], m.col[1], m.col[2])
                                      : fmt::format("texture{}", m.tint ? fmt::format(" tint {:.3f} {:.3f} {:.3f}", m.col[0], m.col[1], m.col[2]) : std::string()),
                          m.spec_kind == 0 ? "value" : m.spec_kind == 1 ? "map" : "none", m.spec_col[0], m.spec_col[1], m.spec_col[2], m.spec_own, m.spec_level,
                          m.env_kind == 0xFF ? "none" : m.env_kind == 0 ? "value" : m.env_kind == 1 ? "mask" : "one", m.env_col[0], m.env_col[1], m.env_col[2],
                          m.planar ? " planar" : "", m.glow ? fmt::format("{:.2f} {:.2f} {:.2f}", m.glow_col[0], m.glow_col[1], m.glow_col[2]) : std::string("none"));
        tex = fmt::format("colour map {} | specular map {} | reflection mask {}", m.mode == 1 ? std::string("-") : TextureText(m.fetch),
                          m.spec_kind == 1 ? TextureText(m.spec_fetch) : std::string("-"), m.env_kind == 1 ? TextureText(m.env_fetch) : std::string("-"));
        if (const data::MaterialRow *mr = data::FindMaterial(m.ps, key))
        {
          row = fmt::format("kind {} (Rare's {}, the tester's {}) roughness {:.2f}{}", int(data::KindOf(*mr)), int(mr->kind_rare), int(mr->kind_owner), mr->roughness,
                            mr->piece ? " piece row" : "");
          if (REXCVAR_GET(pdz_pt_coverage_census_Thu10Dec))
          {
            row += fmt::format(" | level row {} source '{}' impact '{}'", mr->piece ? "piece" : "program", mr->source, mr->impact);
          }
        }
      }
      if (REXCVAR_GET(pdz_pt_coverage_census_Thu10Dec))
      {
        // (Thu 10 Dec) the character table's row the piece gets (the row last looked up for it, any group, on or off)
        const chars::Row *cr = p.row;
        row += cr ? fmt::format(" | char row {}/{}", cr->group, cr->model.empty() ? std::string("-") : cr->model) : std::string(" | char row none");
        row += fmt::format(" | what {:08X}", p.what);
      }
      std::string gloss = "not read";
      if (const auto gl = g_gloss.find(key); gl != g_gloss.end())
      {
        gloss = gl->second.kind == 1 ? fmt::format("value {}", gl->second.expo) : fmt::format("map channel {} ({})", gl->second.chan, TextureText(gl->second.fetch));
      }
      std::string bump = "none";
      if (const auto bi = g_bumps.find(key); bi != g_bumps.end() && bi->second.has_main)
      {
        bump = TextureText(bi->second.fetch) + (bi->second.detail ? " + detail " + TextureText(bi->second.dfetch) : std::string());
      }
      std::string rec = "no record";
      if (p.have_rec)
      {
        const MaterialGpu &r = p.rec;
        rec = fmt::format("flags {:X} f0 {:.3f} {:.3f} {:.3f} strength {:.3f} env {:.3f} {:.3f} {:.3f} kind {} gloss word {:08X} spec word {:08X} env words {:08X} {:08X}",
                          r.flags, r.f0[0], r.f0[1], r.f0[2], r.strength, r.env[0], r.env[1], r.env[2], (r.px_pad >> 13) & 3u, r.second_maps, r.spec_tex,
                          r.env_tex, r.env_map);
      }
      REXLOG_INFO("pdz_pt_chars: piece {:016X} program {:016X} surface program {:016X} vs {:016X} | slot {} [{}] | {}{}{}{}{}tris {} draws {} model {:08X} | {} | {} | "
                  "gloss {} | normal map {} | table {} | record {}",
                  key, ps, p.gps, p.vs, slot, name_text, p.bones ? "bones " : "", p.skinned && !p.bones ? "one-bone " : "",
                  p.first_person || (p.what & 0x800000u) ? "first-person " : "", (p.what & 0x40000u) ? "jo's hidden body " : "", (p.what & 0x30000u) ? "static " : "", p.triangles,
                  p.draws, p.model, mat, tex, gloss, bump, row, rec);
    }
    REXLOG_INFO("pdz_pt_chars: done");
  }
  void CensusLogMaterials()
  {
    // one line per distinct set of Rare's values of a material program (pieces counted), the programs by pieces
    struct Row
    {
      uint32_t pieces = 0, glow_pieces = 0;
      std::map<std::string, uint32_t> sets;
    };
    std::map<uint64_t, Row> rows;
    for (const auto &[key, m] : g.mats)
    {
      Row &row = rows[m.ps];
      ++row.pieces;
      row.glow_pieces += m.glow ? 1u : 0u;
      std::string expo = "-";
      if (auto gl = g_gloss.find(key); gl != g_gloss.end())
      {
        expo = gl->second.kind == 1 ? fmt::format("{}", gl->second.expo) : fmt::format("map ch {}", gl->second.chan);
      }
      std::string s = fmt::format("colour {} | spec {} F0 {:.3f} {:.3f} {:.3f} own {:.3f} level {:.4f} | expo {} | env {} {:.3f} {:.3f} {:.3f}{} | glow {}",
                                  m.mode == 1 ? fmt::format("constant {:.3f} {:.3f} {:.3f}", m.col[0], m.col[1], m.col[2])
                                              : fmt::format("texture{}", m.tint ? fmt::format(" tint {:.3f} {:.3f} {:.3f}", m.col[0], m.col[1], m.col[2]) : std::string()),
                                  m.spec_kind == 0 ? "value" : m.spec_kind == 1 ? "map" : "none", m.spec_col[0], m.spec_col[1], m.spec_col[2], m.spec_own, m.spec_level, expo,
                                  m.env_kind == 0xFF ? "none" : m.env_kind == 0 ? "value" : m.env_kind == 1 ? "mask" : "one", m.env_col[0], m.env_col[1], m.env_col[2],
                                  m.planar ? " planar" : "", m.glow ? fmt::format("{:.2f} {:.2f} {:.2f}", m.glow_col[0], m.glow_col[1], m.glow_col[2]) : std::string("none"));
      ++row.sets[s];
    }
    std::vector<std::pair<uint64_t, const Row *>> order;
    for (const auto &[ps, row] : rows)
    {
      order.emplace_back(ps, &row);
    }
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.second->pieces > b.second->pieces; });
    REXLOG_INFO("pdz_pt_census: materials: {} programs, {} pieces (geometries known since the level began)", order.size(), g.mats.size());
    for (const auto &[ps, row] : order)
    {
      uint32_t shown = 0;
      for (const auto &[s, n] : row->sets)
      {
        if (shown++ < 12)
        {
          REXLOG_INFO("pdz_pt_census: material {:016X} pieces {} (glowing {}): x{} {}", ps, row->pieces, row->glow_pieces, n, s);
        }
      }
      if (row->sets.size() > 12)
      {
        REXLOG_INFO("pdz_pt_census: material {:016X}: {} more value sets not shown", ps, row->sets.size() - 12);
      }
    }
    // (Mon 14 Dec night, STEP 1) the material table's rows: one line per program and distinct set of Rare's values and textures, as a
    // tab-separated file <census dir>\<level>_materials.tsv (the table's level name, or "level" when no table applies)
    {
      std::map<std::string, uint32_t> sets;
      for (const auto &[key, m] : g.mats)
      {
        std::string gloss = "not read", gloss_tex = "-";
        if (auto gl = g_gloss.find(key); gl != g_gloss.end())
        {
          gloss = gl->second.kind == 1 ? fmt::format("value {}", gl->second.expo) : fmt::format("map ch {}", gl->second.chan);
          gloss_tex = gl->second.kind == 1 ? std::string("-") : TextureText(gl->second.fetch);
        }
        std::string bump = "-", detail = "-";
        if (const auto bi = g_bumps.find(key); bi != g_bumps.end())
        {
          bump = bi->second.has_main ? TextureText(bi->second.fetch) + (bi->second.from_parallax ? " (parallax)" : "") : std::string("-");
          detail = bi->second.detail ? fmt::format("{} weight {:.2f}", TextureText(bi->second.dfetch), bi->second.weight) : std::string("-");
        }
        std::string cut = "none", cut_tex = "-";
        {
          std::lock_guard<QuickMutex> lock(g_cutout_mutex);
          if (const auto ci = g_cutouts.find(key); ci != g_cutouts.end())
          {
            cut = fmt::format("{}{}{}", ci->second.blended ? "blended" : "alpha test", ci->second.single ? " single-pass" : "", ci->second.player ? " player" : "");
            cut_tex = ci->second.have ? TextureText(ci->second.fetch) : std::string("not seen");
          }
        }
        std::string water = "-", glass = "-", card = "-", planar_key = "0";
        {
          std::lock_guard<QuickMutex> plock(g_planar_mutex);
          planar_key = g_planar_keys.count(key) != 0 ? "1" : "0";
          if (const auto wi = g_water.find(key); wi != g_water.end())
          {
            const Water &w = wi->second;
            water = fmt::format("{} colour {:.3f} {:.3f} {:.3f} {:.3f} weight {:.3f} {:.3f} {:.3f} rise {} vertex alpha {}", w.kind == 0 ? "constant" : "texture", w.colour[0],
                                w.colour[1], w.colour[2], w.colour[3], w.weight[0], w.weight[1], w.weight[2], w.rise, w.vertex_alpha);
          }
          if (const auto gi = g_glass.find(key); gi != g_glass.end())
          {
            const GlassPane &gp = gi->second;
            glass = fmt::format("pane weight {:.3f} {:.3f} {:.3f} opacity {} mask {} normal {}{}", gp.weight[0], gp.weight[1], gp.weight[2], TextureText(gp.alpha),
                                gp.has_mask ? TextureText(gp.mask) : std::string("-"), gp.has_normal ? TextureText(gp.normal) : std::string("-"), gp.hidden ? " hidden" : "");
          }
          card = g_cards.count(key) != 0 ? "1" : "0";
        }
        std::string kind = "-", impact = "-", source = "-";
        if (const data::MaterialRow *mr = data::FindMaterial(m.ps, key))
        {
          kind = mr->kind_rare == data::Kind::kMetal ? "metal" : mr->kind_rare == data::Kind::kGlass ? "glass" : mr->kind_rare == data::Kind::kDielectric ? "non-metal" : "keep";
          impact = mr->impact[0] ? mr->impact : "-";
          source = mr->source[0] ? mr->source : "-";
        }
        const std::string s = fmt::format(
            "{:016X}\t{}\t{}\t{}\t{:.3f} {:.3f} {:.3f}\t{:.3f}\t{:.4f}\t{}\t{}\t{}\t{}\t{:.3f} {:.3f} {:.3f}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
            m.ps, m.mode == 1 ? fmt::format("constant {:.3f} {:.3f} {:.3f}", m.col[0], m.col[1], m.col[2]) : m.tint ? fmt::format("texture x tint {:.3f} {:.3f} {:.3f}", m.col[0], m.col[1], m.col[2]) : std::string("texture"),
            m.mode == 1 ? std::string("-") : TextureText(m.fetch), m.spec_kind == 0 ? "value" : m.spec_kind == 1 ? "map" : "none", m.spec_col[0], m.spec_col[1], m.spec_col[2], m.spec_own,
            m.spec_level, m.spec_kind == 1 ? TextureText(m.spec_fetch) : std::string("-"), gloss, gloss_tex,
            m.env_kind == 0xFF ? "none" : m.env_kind == 0 ? "value" : m.env_kind == 1 ? "mask" : "one", m.env_col[0], m.env_col[1], m.env_col[2],
            m.env_kind == 1 ? TextureText(m.env_fetch) : std::string("-"), m.env_kind == 0xFF ? std::string("-") : m.env_planar ? std::string("planar view") : TextureText(m.env_map_fetch),
            m.planar ? 1 : 0, m.glow ? fmt::format("{}{:.2f} {:.2f} {:.2f}", m.const_glow ? "constant " : "", m.glow_col[0], m.glow_col[1], m.glow_col[2]) : std::string("none"),
            m.glow && !m.const_glow ? TextureText(m.glow_fetch) : std::string("-"), cut, cut_tex, bump, detail, m.px ? 1 : 0, water, glass, card, planar_key, kind, impact, source,
            FrostedProgram(m.ps) ? 1 : 0);
        ++sets[s];
      }
      const std::string level = data::ActiveLevel().empty() ? std::string("level") : data::ActiveLevel();
      const std::string path = REXCVAR_GET(pdz_pt_census_dir_Mon14Dec) + "\\" + level + "_materials.tsv";
      if (FILE *f = std::fopen(path.c_str(), "w"))
      {
        std::fputs("level\tpieces\tprogram\tcolour\tcolour_tex\tspec\tspec_colour\tspec_own\tspec_level\tspec_tex\tgloss\tgloss_tex\tpainted\tpainted_weight\tpainted_mask_tex\t"
                   "painted_picture\treads_planar_view\tglow\tglow_tex\tcutout\tcutout_tex\tbump_tex\tdetail_bump\tparallax\twater\tglass_pane\tglow_card\twater_mirror_piece\t"
                   "impact_kind\timpact\tkind_source\tfrosted_program\n", f);
        for (const auto &[s, n] : sets)
        {
          std::fprintf(f, "%s\t%u\t%s\n", level.c_str(), n, s.c_str());
        }
        std::fclose(f);
        REXLOG_INFO("pdz_pt_census: material table: {} rows ({} pieces) written to {}", sets.size(), g.mats.size(), path);
      }
      else
      {
        REXLOG_INFO("pdz_pt_census: material table: could not write {}", path);
      }
    }
  }
  std::string CensusDir() { return REXCVAR_GET(pdz_pt_census_dir_Mon14Dec); }
  // (Sun 6 Dec, E) the level's placed lights as this frame's light table holds them (the same order, before the flash lights)
  bool LevelLightsNow(std::vector<lights::Light> &out)
  {
    out.clear();
    const ViewMatrix &v = g_fv.now;
    if (!FullOn() || !lights::On() || !v.have || !v.lights)
    {
      return false;
    }
    for (const lights::Light &q : v.lights->lights)
    {
      if (out.size() >= kMaxAllLights - 64)
      {
        break;
      }
      out.push_back(q);
    }
    return true;
  }
  int32_t LightCandidates() { return FullOn() ? std::clamp<int32_t>(REXCVAR_GET(pdz_pt_light_candidates_Sun06Dec), 0, 64) : 0; }
  int32_t CharLamps()
  {
    const int32_t v = FullOn() ? std::clamp<int32_t>(REXCVAR_GET(pdz_pt_char_lamps_Tue08Dec), 0, 2) : 0;
    return v == 0 && FullOn() && Recommended("pdz_pt_char_lamps_Tue08Dec") ? 2 : v; // (p40: in the preset at 2)
  }
  bool GlowLightsOn() { return FullOn() && REXCVAR_GET(pdz_pt_glow_lights_Sun06Dec); }
  uint32_t RtxdiCandidates() { return uint32_t(std::clamp(REXCVAR_GET(pdz_pt_rtxdi_candidates_Sun06Dec), 1, 64)); }
  bool RtxdiOn()
  {
#if defined(PDZ_HAVE_RTXDI)
    return FullOn() && (REXCVAR_GET(pdz_pt_rtxdi_Sun06Dec) || REXCVAR_GET(pdz_pt_restir_di_Mon07Dec) || REXCVAR_GET(pdz_pt_restir_di2_Mon07Dec));
#else
    return false;
#endif
  }
  bool RestirDiOn() { return RtxdiOn() && REXCVAR_GET(pdz_pt_restir_di_Mon07Dec); } // (Mon 7 Dec, part 2)
  // (Mon 7 Dec, part 6) ReSTIR DI done properly: its switch, its numbers, its parts (testing)
  bool RestirDi2On() { return RtxdiOn() && REXCVAR_GET(pdz_pt_restir_di2_Mon07Dec); }
  // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) THE GATES. Some bits of the switch words are a development switch AND a
  // level, scene or pass condition (frosted panes on the Mansion, ReSTIR in the main view's trace...). With the switch off, as
  // it is in a released game, such a bit is 0 everywhere, and the fixed set has it at 0. The words at the start cannot show
  // such a switch (its level or scene is not there yet), so each is asked here by name. The table's comments name them
  const char *FixedGateOpen()
  {
    if (!REXCVAR_GET(pdz_pt_full_Thu03Dec))
    {
      return "pdz_pt_full_Thu03Dec (path tracing is not on at the start)";
    }
    if (REXCVAR_GET(pdz_pt_frosted_panes_Thu10Dec))
    {
      return "pdz_pt_frosted_panes_Thu10Dec";
    }
    if (REXCVAR_GET(pdz_pt_restir_Sun06Dec))
    {
      return "pdz_pt_restir_Sun06Dec";
    }
    if (REXCVAR_GET(pdz_pt_rtxdi_Sun06Dec) || REXCVAR_GET(pdz_pt_restir_di_Mon07Dec) || REXCVAR_GET(pdz_pt_restir_di2_Mon07Dec))
    {
      return "pdz_pt_rtxdi_Sun06Dec / pdz_pt_restir_di_Mon07Dec / pdz_pt_restir_di2_Mon07Dec";
    }
    if (REXCVAR_GET(pdz_pt_glow_lights_Sun06Dec))
    {
      return "pdz_pt_glow_lights_Sun06Dec";
    }
    if (REXCVAR_GET(pdz_pt_glow_objects_Mon07Dec))
    {
      return "pdz_pt_glow_objects_Mon07Dec";
    }
    if (REXCVAR_GET(pdz_pt_noise_measure_Mon07Dec) != 0)
    {
      return "pdz_pt_noise_measure_Mon07Dec";
    }
    if (REXCVAR_GET(pdz_pt_bounce_dark_extra_Thu10Dec) > 0)
    {
      return "pdz_pt_bounce_dark_extra_Thu10Dec";
    }
    return nullptr;
  }
  uint32_t RestirDi2Candidates() { return uint32_t(std::clamp(REXCVAR_GET(pdz_pt_restir_di2_candidates_Mon07Dec), 1, 64)); }
  uint32_t RestirDi2History() { return uint32_t(std::clamp(REXCVAR_GET(pdz_pt_restir_di2_history_Mon07Dec), 1, 64)); }
  float RestirDi2CellCm() { return float(std::clamp(REXCVAR_GET(pdz_pt_restir_di2_cell_cm_Mon07Dec), 10, 1000)); }
  uint32_t RestirDi2Parts() { return uint32_t(std::clamp(REXCVAR_GET(pdz_pt_restir_di2_parts_Mon07Dec), 0, 4095)); }
  // (Mon 7 Dec, part 6, testing) the noise measurement: frames to measure (0 = off)
  int32_t NoiseMeasure() { return FullOn() && LogOn() ? std::clamp<int32_t>(REXCVAR_GET(pdz_pt_noise_measure_Mon07Dec), 0, 512) : 0; }
  namespace
  {
    struct InsetSave
    {
      Tables tables;
      bool ok = false;
      uint64_t frame = ~0ull;
      D3D12_CPU_DESCRIPTOR_HANDLE mat[4]{}, light[4]{}, grid[4]{}, gidx[4]{};
    } g_inset_save, g_inset_desc;
  }
  void BeginInset(NativeDevice &dev)
  {
    if (g_inset_view)
    {
      return;
    }
    if (!g_inset_desc.mat[0].ptr)
    {
      for (int i = 0; i < 4; ++i)
      {
        g_inset_desc.mat[i] = dev.AllocStagingSrv();
        g_inset_desc.light[i] = dev.AllocStagingSrv();
        g_inset_desc.grid[i] = dev.AllocStagingSrv();
        g_inset_desc.gidx[i] = dev.AllocStagingSrv();
      }
    }
    g_inset_view = true;
    g_fv_main = g_fv;
    g_inset_save.tables = g.tables;
    g_inset_save.ok = g.tables_ok;
    g_inset_save.frame = g.tables_frame;
    for (int i = 0; i < 4; ++i)
    {
      std::swap(g.mat_srv[i], g_inset_desc.mat[i]);
      std::swap(g.light_srv[i], g_inset_desc.light[i]);
      std::swap(g.grid_srv[i], g_inset_desc.grid[i]);
      std::swap(g.gidx_srv[i], g_inset_desc.gidx[i]);
    }
    g.tables_frame = ~0ull; // (made again in the inset's view)
  }
  void EndInset()
  {
    if (!g_inset_view)
    {
      return;
    }
    for (int i = 0; i < 4; ++i)
    {
      std::swap(g.mat_srv[i], g_inset_desc.mat[i]);
      std::swap(g.light_srv[i], g_inset_desc.light[i]);
      std::swap(g.grid_srv[i], g_inset_desc.grid[i]);
      std::swap(g.gidx_srv[i], g_inset_desc.gidx[i]);
    }
    g.tables = g_inset_save.tables;
    g.tables_ok = g_inset_save.ok;
    g.tables_frame = g_inset_save.frame;
    g_fv = g_fv_main;
    g_inset_view = false;
  }
  // (Mon 7 Dec, part 3) a metal's head-on reflectance. The table's own metal rows keep their f0 (the mirror ball's chrome). A metal
  // from Rare's own data: what Rare painted on it, its environment weight per channel (Rare's reflection colour; above 1
  // because Rare multiplies it by a dim diffuse light), at most 1; with no painted reflection: 0.56 (PROPOSED, grey iron).
  // RTX Remix's metal takes its f0 from the base colour; Rare's dark 'metal' textures would stay black that way (part 3, #98)
  float MetalF0(const data::MaterialRow &row, const MaterialGpu &rec, int c)
  {
    if (row.kind == data::Kind::kMetal && row.kind_owner == data::Kind::kKeep)
    {
      return row.f0[c];
    }
    const float em = std::max(rec.env[0], std::max(rec.env[1], rec.env[2]));
    return em > 0.02f ? std::clamp(rec.env[c], 0.04f, 1.0f) : 0.56f;
  }
  // (part 3, the owner's recipe, pdz_pt_rare_surfaces_Mon07Dec) a metal's reflectance colour is Rare's texture colour, texel by texel
  // (the shader multiplies: kind 2), scaled by Rare's own reflection strength for the object: its painted environment weight
  // where it has one (at most 1), else its highlight's strength (Rare's specular colour x strength), else 1 (the texture alone)
  // (Thu 10 Dec night, TRACK B) pdz_pt_metal_rare_colour_Thu10Dec and its program list (parsed when the text changes)
  bool MetalListed(uint64_t ps);
  // (Thu 10 Dec night, TRACK B) pdz_pt_rare_metal_programs_Thu10Dec
  bool RareMetalProgram(uint64_t ps)
  {
    static std::string text = "";
    static std::vector<uint64_t> list;
    if (const std::string &t = REXCVAR_GET(pdz_pt_rare_metal_programs_Thu10Dec); t != text)
    {
      text = t;
      list.clear();
      for (size_t at = 0; at < t.size();)
      {
        const size_t e = t.find(' ', at);
        const std::string w = t.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (!w.empty())
        {
          list.push_back(std::strtoull(w.c_str(), nullptr, 16));
        }
        at = e == std::string::npos ? t.size() : e + 1;
      }
    }
    return !list.empty() && std::find(list.begin(), list.end(), ps) != list.end();
  }
  // (Fri 11 Dec, TRACK B) pdz_pt_steel_pieces_Fri11Dec: is this piece listed (parsed when the text changes); its F0
  bool SteelPiece(uint64_t key, float f0[3])
  {
    static std::string text = "", ftext = "";
    static std::vector<uint64_t> list;
    static float col[3] = {0.56f, 0.57f, 0.58f};
    if (const std::string &t = REXCVAR_GET(pdz_pt_steel_pieces_Fri11Dec); t != text)
    {
      text = t;
      list.clear();
      for (size_t at = 0; at < t.size();)
      {
        const size_t e = t.find(' ', at);
        const std::string w = t.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (!w.empty())
        {
          list.push_back(std::strtoull(w.c_str(), nullptr, 16));
        }
        at = e == std::string::npos ? t.size() : e + 1;
      }
    }
    if (const std::string &t = REXCVAR_GET(pdz_pt_steel_f0_Fri11Dec); t != ftext)
    {
      ftext = t;
      float v[3] = {0.56f, 0.57f, 0.58f};
      if (std::sscanf(t.c_str(), "%f %f %f", &v[0], &v[1], &v[2]) == 3)
      {
        for (int c = 0; c < 3; ++c)
        {
          col[c] = std::isfinite(v[c]) ? std::clamp(v[c], 0.0f, 1.0f) : 0.56f;
        }
      }
    }
    std::memcpy(f0, col, sizeof(col));
    return !list.empty() && std::find(list.begin(), list.end(), key) != list.end();
  }
  bool MetalRareColourWanted(uint64_t ps) { return REXCVAR_GET(pdz_pt_metal_rare_colour_Thu10Dec) && MetalListed(ps); }
  bool MetalPaintedWanted(uint64_t ps) { return REXCVAR_GET(pdz_pt_metal_painted_Thu10Dec) && MetalListed(ps); }
  bool MetalListed(uint64_t ps)
  {
    static std::string text = "";
    static std::vector<uint64_t> list;
    if (const std::string &t = REXCVAR_GET(pdz_pt_metal_rare_colour_programs_Thu10Dec); t != text)
    {
      text = t;
      list.clear();
      for (size_t at = 0; at < t.size();)
      {
        const size_t e = t.find(' ', at);
        const std::string w = t.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (!w.empty())
        {
          list.push_back(std::strtoull(w.c_str(), nullptr, 16));
        }
        at = e == std::string::npos ? t.size() : e + 1;
      }
    }
    return list.empty() || std::find(list.begin(), list.end(), ps) != list.end();
  }
  float MetalStrength(const MaterialGpu &rec)
  {
    const float em = std::max(rec.env[0], std::max(rec.env[1], rec.env[2]));
    if (em > 0.02f)
    {
      return std::min(em, 1.0f);
    }
    const float hs = std::max(rec.f0[0], std::max(rec.f0[1], rec.f0[2])) * std::max(rec.strength, 0.0f);
    return hs > 0.02f ? std::min(hs, 1.0f) : 1.0f;
  }
  bool FrameTables(NativeDevice &dev, const std::vector<uint64_t> &geometry_keys, const std::vector<uint8_t> &tags, Tables &out)
  {
    const uint64_t frame = dev.frame_index();
    if (g.tables_frame == frame)
    {
      out = g.tables;
      return g.tables_ok;
    }
    g.tables_frame = frame;
    g.tables_ok = false;
    if (ReadoutWanted() || surf::CensusWanted() > 0)
    {
      // (part 3, testing tool) the pick pass's geometries -> program, piece
      g_pick_geo.resize(geometry_keys.size());
      for (size_t i = 0; i < geometry_keys.size(); ++i)
      {
        const auto mt = g.mats.find(geometry_keys[i]);
        g_pick_geo[i] = {mt != g.mats.end() ? mt->second.ps : 0ull, geometry_keys[i]};
      }
    }
    if (!g.mat_srv[0].ptr)
    {
      for (int i = 0; i < 4; ++i)
      {
        g.mat_srv[i] = dev.AllocStagingSrv();
        g.light_srv[i] = dev.AllocStagingSrv();
        g.grid_srv[i] = dev.AllocStagingSrv();
        g.gidx_srv[i] = dev.AllocStagingSrv();
      }
    }
    if (!g.mat_srv[3].ptr || !g.light_srv[3].ptr)
    {
      return false;
    }
    // forget materials not drawn for a while (levels change, meshes stream out)
    if (frame - g.prune_frame > 600 && !StaticActive()) // (day: the static scene's rooms keep theirs out of sight)
    {
      g.prune_frame = frame;
      std::erase_if(g.mats, [&](const auto &kv) { return frame - kv.second.frame > 3600; });
    }
    Descriptor texd = dev.AllocSrv(kMaxTextures);
    const uint32_t n = uint32_t(std::max<size_t>(geometry_keys.size(), 1));
    UploadSlice ms = dev.Upload(n * kMaterialBytes + kSlides * kSlideBytes, 256);
    const bool use_now = g.lights_last.empty();
    // (day) Rare's lights and, after them, the flash lights (Rare's glowing effect sprites of the last frame)
    std::vector<LightGpu> lights_all = use_now ? g.lights_now : g.lights_last;
    std::vector<State::Fetch> cookie_all = use_now ? g.cookies_now : g.cookies_last;
    if (!WorldLights(dev, lights_all, cookie_all)) // (part 5) the whole level's lights, where the game's own were read
    {
      g_world_light_keys.clear();
    }
    const size_t level_lights = lights_all.size();
    FlashAppend(lights_all, cookie_all, dev.frame_index());
    std::fill(g_light_sums, g_light_sums + 4, 0.0f);
    for (size_t i = 0; i < lights_all.size(); ++i)
    {
      const int f = i < level_lights ? 0 : 1;
      g_light_sums[f] += 1.0f;
      g_light_sums[2 + f] += lights_all[i].col[0] + lights_all[i].col[1] + lights_all[i].col[2];
    }
    // (part 5) after the last light: the sun's moving pattern (not counted as a light)
    const uint32_t light_count = uint32_t(lights_all.size());
    cookie_all.resize(light_count);
    FxAppend(lights_all, cookie_all, dev.frame_index()); // (the sun's record stays the last one)
    {
      LightGpu sun{};
      State::Fetch cf{};
      OldLights(lights_all, cookie_all, sun);
      if (g_fv.have_sun)
      {
        std::memcpy(sun.m0, g_fv.sun_rows, 48);
        sun.ck[0] = -1.0f;
        std::memcpy(cf.b, g_fv.sun_fetch, sizeof(cf.b));
      }
      sun.ck[3] = SunCastersRareMapOn() ? 1.0f : 0.0f; // (Wed 9 Dec) pdz_pt_sun_casters_rare_map_Wed09Dec
      sun.ck[2] = REXCVAR_GET(pdz_pt_rt0_right_Thu10Dec) ? 1.0f : 0.0f; // (Thu 10 Dec; into the preset once PROTECT passes)
      g_sun_slot = uint32_t(lights_all.size()); // (Fri 11 Dec, item 2a: for pdz_pt_sun's log)
      lights_all.push_back(sun);
      cookie_all.push_back(cf);
    }
    const std::vector<LightGpu> &lights = lights_all;
    const std::vector<State::Fetch> &cookie_fetch = cookie_all;
    Descriptor ckd = dev.AllocSrv(kMaxCookies);
    const uint32_t ln = uint32_t(std::max<size_t>(lights.size(), 1));
    UploadSlice ls = dev.Upload(ln * kLightBytes, 256);
    if (!texd.cpu.ptr || !ms.cpu || !ms.resource || !ls.cpu || !ls.resource)
    {
      return false;
    }
    const uint32_t inc = dev.srv_descriptor_size();
    SoftBegin();
    KeyMap<uint32_t> tex_index;
    uint32_t textures = 0, known = 0, tex = 0, cst = 0, bad = 0, glows = 0;
    static std::unordered_map<uint64_t, uint32_t> strong_env;
    const bool body_log = REXCVAR_GET(pdz_pt_full_body_log_Sat05Dec);
    if (body_log)
    {
      strong_env.clear();
    }
    uint32_t seen6[6] = {}; // water, with Rare's mirror weight, with a colour; glass panes; glow cards, with their picture
    // a plain 2D texture's place in this frame's table (0xFFFFFFFF: not usable, or the table is full)
    auto texture_index = [&](const uint8_t *fetch) -> uint32_t {
      const uint64_t fk = XXH3_64bits(fetch, shadow::dev::kFetchConstantBytes);
      if (auto ti = tex_index.find(fk); ti != tex_index.end())
      {
        return ti->second;
      }
      uint32_t idx = 0xFFFFFFFFu;
      if (textures < kMaxTextures)
      {
        const TextureView v = Textures::Get().Lookup(DecodeFetch(fetch));
        if (v.texture && v.srv.ptr && !v.texture->mirror && v.texture->dimension == 1 && v.texture->depth <= 1 &&
            v.texture->array_size <= 1)
        {
          idx = textures++;
          D3D12_CPU_DESCRIPTOR_HANDLE dst = texd.cpu;
          dst.ptr += SIZE_T(idx) * inc;
          dev.CopySrv(dst, v.srv);
        }
      }
      tex_index.emplace(fk, idx);
      return idx;
    };
    MaterialGpu *mg = static_cast<MaterialGpu *>(ms.cpu);
    uint32_t seconds = 0; // (Sat 5 Dec, evening) geometries with a second coordinate this frame
    uint32_t colour_coords = 0; // of them: the colour texture's own coordinate (the surface draw gave none)
    const bool bumps = BumpSign() != 0.0f;
    static std::vector<uint32_t> spec_word; // (the records' memory is not for reading back)
    spec_word.assign(n, ~0u);
    // (Sun 6 Dec, B group 2) Rare's gloss at hits: the second-map word's upper bits (32 known, 64 by a map; 8-15 Rare's
    // reflect-start exponent; 16-23 the value, or 16-26 the map's table index + 1 and 27-28 its channel)
    const bool hit_gloss = HitGlossOn();
    const bool body_coats = REXCVAR_GET(pdz_pt_nail_coat_Thu17Dec) || REXCVAR_GET(pdz_pt_eye_coat_Thu17Dec) || REXCVAR_GET(pdz_pt_lip_coat_Thu17Dec);
    const bool glow_linear = FullOn() && (REXCVAR_GET(pdz_pt_glow_linear_Mon07Dec) || Recommended("pdz_pt_glow_linear_Mon07Dec")); // (chunk 4) Rare's glow multiplier as a plain strength (PROVEN Mon 7 Dec 21:32: in the preset)
    uint32_t glow_linear_n = 0;
    const bool lamp_glass_seen = FullOn() && REXCVAR_GET(pdz_pt_lamp_glass_seen_only_Fri18Dec) && !data::LevelActive(); // (Fri 18 Dec)
    uint32_t lamp_glass_n = 0;
    static std::vector<uint32_t> lamp_glass_pieces;
    lamp_glass_pieces.clear();
    const uint32_t gloss_from = uint32_t(std::clamp(std::lround(REXCVAR_GET(pdz_pt_full_reflection_gloss_from_Thu03Dec)), 0l, 255l));
    static std::vector<uint32_t> second_word;
    second_word.assign(n, 0u);
    static std::vector<uint8_t> owner_n; // (p25) the owner's own roughness as Rare's exponent (0 = none)
    owner_n.assign(n, 0u);
    uint32_t gloss_values = 0, gloss_maps = 0, gloss_maps_lost = 0;
    g_flag_words.assign(n, 0u);
    const bool chars_on = FullOn() && chars::AnyOn(); // (Tue 8 Dec, TRACK B) the character materials table
    const bool marble_on = MarbleOn(); // (Thu 10 Dec, pdz_pt_marble_tiles_Thu10Dec) the marble tiles, by their colour texture
    uint32_t marble_n = 0;
    uint32_t chars_applied = 0;
    uint32_t chars_coated = 0; // (Wed 9 Dec, TRACK B) of them, coated (pdz_pt_char_coat_Wed09Dec)
    uint32_t clue_unmetalled = 0; // (Wed 9 Dec, TRACK B) pieces made non-metal by pdz_pt_metal_clue_per_piece_Wed09Dec
    uint32_t frosted_n = 0; // (Thu 10 Dec, TRACK C) frosted panes (pdz_pt_frosted_panes_Thu10Dec)
    uint32_t pane_cut_n = 0; // (Wed 16 Dec, B5) cut-out pieces of Rare's breakable panes: their clear part is glass
    static uint32_t s_chars_tick = 0;
    const bool chars_say = chars_on && LogOn() && s_chars_tick++ % 300 == 0; // (under the log switch: which pieces took a row)
    std::string chars_text;
    float slides[kSlides][6] = {}; // (the sliding pictures of this frame, one entry a movement)
    // (Sun 6 Dec) Rare's glowing pieces as lights: geometry, triangles, the glow's brightness (not glow cards)
    struct GlowPiece
    {
      uint32_t gi, tris;
      float lum;
    };
    static std::vector<GlowPiece> glow_list;
    glow_list.clear();
    // (Mon 7 Dec, TRACK B, step 4) the static scene's glowing pieces, for the glow objects (the main view's frames)
    const bool glow_objects = GlowObjectsOn() && !g_inset_view;
    const uint32_t glow_statics = glow_objects ? fxrt::StaticGeometryCount() : 0u;
    const uint32_t sun_statics = SunCastersOn() || SunPassListedOn() ? fxrt::StaticGeometryCount() : 0u; // (Tue 8 Dec; Wed 9 Dec night)
    uint32_t sun_flagged = 0;
    const bool sign_objects = REXCVAR_GET(pdz_pt_sign_objects_light_Fri18Dec);
    if (glow_objects)
    {
      g_glow_static.clear();
    }
    const bool rtxdi = RtxdiOn();
    // (Mon 7 Dec, testing) the census: this frame's list takes every glowing piece, glow cards too, and notes what each is
    const bool census = CensusPiecesWanted() && !g_inset_view;
    if (census)
    {
      g_census_pieces.clear();
    }
    // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) the NEE cache's list: the static level's glowing pieces (a triangle's
    // number must stay the same from frame to frame), no glass or water (a bounce ray takes no glow from them either)
    const bool nee = NeeCacheOn() && !rtxdi && !GlowLightsOn() && !census && !g_inset_view;
    const bool glow_lights = GlowLightsOn() || rtxdi || census || nee;
    // (Fri 25 Dec, pdz_pt_nee_keep_place_Fri25Dec) the pieces that have had a place in the cache's list in this level (geometry
    // number -> its key and triangles): one that goes dark keeps its place (below). Another level's scene begins again
    static std::unordered_map<uint32_t, std::pair<uint64_t, uint32_t>> s_glow_kept;
    static uint32_t s_glow_kept_gen = 0xFFFFFFFDu;
    if (const uint32_t kept_gen = fxrt::StaticGeneration(); !REXCVAR_GET(pdz_pt_nee_keep_place_Fri25Dec) || s_glow_kept_gen != kept_gen)
    {
      s_glow_kept.clear();
      s_glow_kept_gen = kept_gen;
    }
    const bool keep_place = nee && REXCVAR_GET(pdz_pt_nee_keep_place_Fri25Dec);
    uint32_t glow_kept_dark = 0;
    uint32_t glow_seen = 0, glow_no_tris = 0, glow_dark = 0; // (testing) the glow list's log
    uint32_t slide_count = 0;
    // (Thu 10 Dec night, TRACK B, pdz_pt_glow_per_copy_Thu10Dec) how many copies of each glowing piece were gathered (pieces with a
    // list from the last two frames and more than one copy)
    std::unordered_map<uint64_t, uint32_t> copy_count, copy_seen;
    // (Fri 11 Dec, TRACK B, pdz_pt_glow_per_object_Fri11Dec) copies of glowing pieces: own object's glow (of them, unlike the piece's
    // last), object never drawn yet, no object (level geometry)
    const bool per_object = REXCVAR_GET(pdz_pt_glow_per_object_Fri11Dec) && !g.glow_pieces.empty();
    // (Tue 15 Dec, item 3, pdz_pt_glow_per_instance_Tue15Dec) each traced copy of a VARYING piece takes its own instance's emitter
    // (OnMaterialDraw keeps them). Emptied when a level is loaded (a pool slot and a mesh's key mean something else there)
    if (const uint32_t gen = StaticGeneration(); gen != g.inst_gen)
    {
      g.inst_gen = gen;
      g.inst_glows.clear();
      g.inst_pieces.clear();
      g.inst_varying = 0;
    }
    const bool per_inst = GlowPerInstanceOn() && g.inst_varying != 0;
    static uint32_t inst_own = 0, inst_diff = 0, inst_guess = 0, inst_noslot = 0; // (over the log's 120 frames)
    static uint64_t s_inst_said = 0, s_inst_dump = 0;
    if (GlowPerInstanceOn() && LogOn() && frame >= s_inst_said + 120)
    {
      s_inst_said = frame;
      REXLOG_INFO("pdz_pt_full: glow per instance: {} pieces vary by instance (of {} emitting pieces drawn for objects, {} instances known); over the "
                  "last 120 frames, traced copies of varying pieces: {} took their own instance's emitter ({} of them unlike the piece's last drawn), "
                  "{} first met before Rare drew them (a kept guess), {} without an object; {} draws gave one instance two emitters in a frame",
                  g.inst_varying, g.inst_pieces.size(), g.inst_glows.size(), inst_own, inst_diff, inst_guess, inst_noslot, g.inst_twice);
      inst_own = inst_diff = inst_guess = inst_noslot = 0;
      g.inst_twice = 0;
      if (per_inst && frame >= s_inst_dump + 600)
      {
        // (testing, the proof: every known instance of the varying pieces, where it stands and what it emits; at most 40 lines / 10 s)
        s_inst_dump = frame;
        uint32_t lines = 0;
        for (const auto &kv : g.inst_glows)
        {
          const State::InstGlow &c = kv.second;
          const auto pc = g.inst_pieces.find(c.piece);
          if (lines >= 40 || c.slot == 0 || pc == g.inst_pieces.end() || !pc->second.varies)
          {
            continue;
          }
          float at[3] = {};
          uint32_t model = 0, forced = 0, character = 0;
          ObjectPlaceForLog(c.slot - 1u, at, &model, &forced, &character);
          REXLOG_INFO("pdz_pt_full: glow per instance: piece {:016X} pool slot {} (model {:08X}) at ({:.0f} {:.0f} {:.0f}): {} {:.2f} {:.2f} {:.2f} map {:016X}, {}",
                      c.piece, c.slot - 1u, model, at[0], at[1], at[2], c.glow ? "glow map" : c.const_glow ? "constant" : "no glow", c.col[0], c.col[1], c.col[2],
                      XXH3_64bits(c.fetch, sizeof(c.fetch)), c.guessed ? "GUESSED (Rare has not drawn it yet)" : fmt::format("drawn {} frames ago", frame - c.frame));
          ++lines;
        }
      }
    }
    static uint32_t obj_own = 0, obj_diff = 0, obj_undrawn = 0, obj_noslot = 0; // (over the log's 120 frames)
    static uint64_t s_obj_said = 0;
    if (per_object && LogOn() && frame >= s_obj_said + 120)
    {
      s_obj_said = frame;
      REXLOG_INFO("pdz_pt_full: glow per object: over the last 120 frames, copies of glowing pieces: {} took their own object's glow ({} of "
                  "them unlike the piece's last), {} objects not drawn yet, {} without an object; {} objects known for {} glowing pieces",
                  obj_own, obj_diff, obj_undrawn, obj_noslot, g.object_glows.size(), g.glow_pieces.size());
      obj_own = obj_diff = obj_undrawn = obj_noslot = 0;
    }
    static uint32_t copies_own = 0, copies_mismatch = 0; // (over the log's 120 frames)
    if (REXCVAR_GET(pdz_pt_glow_per_copy_Thu10Dec) && !g.copy_glows.empty())
    {
      for (uint32_t i = 0; i < n && i < geometry_keys.size(); ++i)
      {
        if (const auto cg = g.copy_glows.find(geometry_keys[i]); cg != g.copy_glows.end() && cg->second.done.size() > 1 &&
            cg->second.done_frame != ~0ull && frame - cg->second.done_frame <= 2)
        {
          ++copy_count[geometry_keys[i]];
        }
      }
      static uint64_t s_said = 0;
      if (LogOn() && frame >= s_said + 120)
      {
        s_said = frame;
        REXLOG_INFO("pdz_pt_full: glow per copy: {} pieces with several glowing copies gathered now; over the last 120 frames {} copies took their own glow, {} pieces did not match (counts differ)", copy_count.size(), copies_own, copies_mismatch);
        copies_own = copies_mismatch = 0;
      }
    }
    const bool frosted_on = FrostedOn(); // (Thu 17 Dec, speed: once a frame, not per piece)
    // (Thu 17 Dec, speed) every piece's material found first, in a loop with nothing else in it (the processor then fetches many at
    // once from memory; inside the big loop below each one was waited for)
    static std::vector<KeyMap<Material>::iterator> s_mat_at;
    s_mat_at.assign(n, g.mats.end());
    for (uint32_t i = 0; i < n && i < geometry_keys.size(); ++i)
    {
      const auto at = g.mats.find(geometry_keys[i]);
      s_mat_at[i] = at;
      if (at != g.mats.end())
      {
        const char *p = reinterpret_cast<const char *>(&at->second);
        for (size_t o = 64; o < sizeof(Material); o += 64)
        {
          _mm_prefetch(p + o, _MM_HINT_T1);
        }
      }
    }
    for (uint32_t i = 0; i < n; ++i)
    {
      const auto mat_at = s_mat_at[i];
      MaterialGpu rec{};
      const State::InstGlow *inst = nullptr; // (Tue 15 Dec, item 3) this copy's own instance's emitter (varying pieces only)
      if (i < geometry_keys.size())
      {
        if (auto it = mat_at; it != g.mats.end())
        {
          const Material &m = it->second;
          // (Thu 10 Dec night, TRACK B, pdz_pt_glow_per_copy_Thu10Dec) the k-th gathered copy of a piece takes the k-th drawn copy's glow
          const State::CopyGlow *copy = nullptr;
          // (Tue 15 Dec, item 3, pdz_pt_glow_per_instance_Tue15Dec) a varying piece's copy: its own instance's emitter. An instance
          // Rare has not drawn yet takes the piece's emitter of this moment and keeps it (the colour no longer follows whichever
          // copy Rare drew last, i.e. the camera) until Rare draws it
          if (per_inst)
          {
            if (const auto pc = g.inst_pieces.find(geometry_keys[i]); pc != g.inst_pieces.end() && pc->second.varies)
            {
              const uint32_t slot = fxrt::GeometrySlotOf(i) & 0xFFFu;
              if (slot == 0)
              {
                ++inst_noslot;
              }
              else if (g.inst_glows.size() < 16384 || g.inst_glows.count(geometry_keys[i] ^ (uint64_t(slot) * 0x9E3779B97F4A7C15ull)) != 0)
              {
                const auto [ig, fresh] = g.inst_glows.try_emplace(geometry_keys[i] ^ (uint64_t(slot) * 0x9E3779B97F4A7C15ull));
                State::InstGlow &c = ig->second;
                if (fresh)
                {
                  c.glow = m.glow;
                  c.const_glow = m.const_glow;
                  std::memcpy(c.col, m.glow_col, sizeof(c.col));
                  std::memcpy(c.fetch, m.glow_fetch, sizeof(c.fetch));
                  c.guessed = true;
                  c.slot = slot;
                  c.piece = geometry_keys[i];
                }
                c.used = frame;
                inst = &c;
                copy = &c;
                ++(c.guessed ? inst_guess : inst_own);
                inst_diff += !c.guessed && (c.glow != m.glow || c.const_glow != m.const_glow || std::memcmp(c.col, m.glow_col, sizeof(m.glow_col)) != 0 ||
                                            std::memcmp(c.fetch, m.glow_fetch, sizeof(m.glow_fetch)) != 0) ? 1u : 0u;
              }
            }
          }
          // (Fri 11 Dec, TRACK B, pdz_pt_glow_per_object_Fri11Dec) this copy's own model object's glow
          if (!inst && per_object && g.glow_pieces.count(geometry_keys[i]) != 0)
          {
            const uint32_t slot = fxrt::GeometrySlotOf(i);
            const auto og = slot != 0 ? g.object_glows.find(geometry_keys[i] ^ (uint64_t(slot) * 0x9E3779B97F4A7C15ull)) : g.object_glows.end();
            if (og != g.object_glows.end())
            {
              copy = &og->second;
              ++obj_own;
              obj_diff += (og->second.glow != m.glow || std::memcmp(og->second.col, m.glow_col, sizeof(m.glow_col)) != 0 ||
                           std::memcmp(og->second.fetch, m.glow_fetch, sizeof(m.glow_fetch)) != 0) ? 1u : 0u;
            }
            else
            {
              ++(slot != 0 ? obj_undrawn : obj_noslot);
            }
          }
          if (const auto cn = copy ? copy_count.end() : copy_count.find(geometry_keys[i]); cn != copy_count.end())
          {
            const uint32_t k = copy_seen[geometry_keys[i]]++;
            const State::CopyGlows &cgs = g.copy_glows[geometry_keys[i]];
            if (cn->second == cgs.done.size() && k < cgs.done.size())
            {
              copy = &cgs.done[k];
              ++copies_own;
            }
            else if (k == 0)
            {
              ++copies_mismatch;
              static std::vector<uint64_t> s_told; // (testing, once a piece) why the counts differ
              if (LogOn() && s_told.size() < 16 && std::find(s_told.begin(), s_told.end(), geometry_keys[i]) == s_told.end())
              {
                s_told.push_back(geometry_keys[i]);
                std::string seq;
                for (const State::CopyGlow &c : cgs.done)
                {
                  seq += fmt::format(" {}{:.0f}/{:02X}{:02X}{:02X}", c.glow ? "G" : "-", c.col[0], c.fetch[4], c.fetch[5], c.fetch[6]);
                }
                REXLOG_INFO("pdz_pt_full: glow per copy: piece {:016X} program {:016X}: gathered {} copies, drawn {} (frame {} list of frame {}):{}",
                            geometry_keys[i], m.ps, cn->second, cgs.done.size(), frame, cgs.done_frame, seq);
              }
            }
          }
          const bool m_glow = copy ? copy->glow : m.glow;
          const float *m_glow_col = copy ? copy->col : m.glow_col;
          const uint8_t *m_glow_fetch = copy ? copy->fetch : m.glow_fetch;
          if (m.mode == 1)
          {
            rec.flags = 1u | 8u;
            std::memcpy(rec.col, m.col, sizeof(rec.col));
            ++known;
            ++cst;
          }
          else
          {
            const uint64_t fk = XXH3_64bits(m.fetch, sizeof(m.fetch));
            uint32_t idx = 0xFFFFFFFFu;
            if (auto ti = tex_index.find(fk); ti != tex_index.end())
            {
              idx = ti->second;
            }
            else if (textures < kMaxTextures)
            {
              const TextureView v = Textures::Get().Lookup(DecodeFetch(m.fetch));
              // a plain 2D texture only (not a resolve mirror, a volume or an array)
              if (v.texture && v.srv.ptr && !v.texture->mirror && v.texture->dimension == 1 && v.texture->depth <= 1 &&
                  v.texture->array_size <= 1)
              {
                idx = textures++;
                D3D12_CPU_DESCRIPTOR_HANDLE dst = texd.cpu;
                dst.ptr += SIZE_T(idx) * inc;
                dev.CopySrv(dst, v.srv);
              }
              tex_index.emplace(fk, idx);
            }
            if (idx != 0xFFFFFFFFu)
            {
              rec.tex = idx;
              rec.flags = 1u | 2u | (m.tint ? 4u : 0u);
              std::memcpy(rec.col, m.col, sizeof(rec.col));
              ++known;
              ++tex;
            }
            else
            {
              ++bad;
            }
          }
          // (Thu 3 Dec) the specular reflectance
          if (FullOn() && m.spec_kind == 0)
          {
            for (int c = 0; c < 3; ++c)
            {
              rec.f0[c] = std::clamp(m.spec_col[c], 0.0f, 1.0f);
            }
            // Rare's level factor (0.04) is 1 / (8 pi), the normalisation of its highlight lobe (n / (8 pi) (N.H)^n): a
            // traced ray gathers the whole lobe, so the reflected share is own x F / pi = own x level x 8 x F
            rec.strength = std::max(m.spec_own, 0.0f) * m.spec_level * 8.0f;
          }
          else if (FullOn() && m.spec_kind == 1)
          {
            const uint32_t si = texture_index(m.spec_fetch);
            if (si != 0xFFFFFFFFu)
            {
              rec.spec_tex = si + 1u;
              rec.f0[0] = rec.f0[1] = rec.f0[2] = 1.0f;
              rec.strength = m.spec_level * 8.0f;
            }
          }
          // (day) Rare's environment term
          if (FullOn() && m.env_kind != 0xFF)
          {
            std::memcpy(rec.env, m.env_col, sizeof(rec.env));
            // (the painted reflection map: not used by the traced reflections any more)
            if (!m.env_planar)
            {
              const uint32_t mi = texture_index(m.env_map_fetch);
              rec.env_map = mi != 0xFFFFFFFFu ? (mi + 1u) | (SoftPlace(m.env_map_fetch, mi) << 16) : 0u; // (part 5) + its place in the softness table
            }
            if (m.env_kind == 1)
            {
              const uint32_t ei = texture_index(m.env_fetch);
              if (ei != 0xFFFFFFFFu)
              {
                rec.env_tex = ei + 1u;
              }
              else
              {
                rec.env[0] = rec.env[1] = rec.env[2] = 0.0f;
              }
            }
            // (Sat 5 Dec, batch 2) bit 31: the piece has the material program of the vault's wall panels (the one named
            // exception: VaultMirrorOn)
            if (m.ps == 0xC8C90F94C271CCD5ull)
            {
              rec.env_tex |= 0x80000000u;
            }
            if (body_log && (rec.env[0] >= 0.9f || rec.env[1] >= 0.9f || rec.env[2] >= 0.9f))
            {
              ++strong_env[m.ps]; // (testing) which programs mirror at full weight
            }
          }
          // (Sat 5 Dec, evening) the second per-vertex slot: where this piece's second coordinates are
          const uint32_t second_maps = SecondSlotOn() ? (ColourCoordOn() ? m.second : m.second & ~8u) : 0u;
          const uint32_t second_base = second_maps != 0 ? fxrt::SecondBase(geometry_keys[i]) : 0u;
          if (second_base != 0)
          {
            rec.second = second_base;
            rec.second_maps = second_maps;
            ++seconds;
            colour_coords += (second_maps & 8u) ? 1u : 0u;
          }
          // (Thu 3 Dec) the glow: flag 16, the glow map's table index + 1 in the flags' upper half (0 = the colour alone)
          static std::string s_skip_text;
          static std::vector<uint64_t> s_skip;
          if (const std::string &sk = REXCVAR_GET(pdz_pt_glow_skip_Sun06Dec); sk != s_skip_text)
          {
            s_skip_text = sk;
            s_skip.clear();
            for (size_t at = 0; at < sk.size();)
            {
              const size_t e = sk.find(' ', at);
              const std::string w = sk.substr(at, e == std::string::npos ? std::string::npos : e - at);
              if (!w.empty())
              {
                s_skip.push_back(std::strtoull(w.c_str(), nullptr, 16));
              }
              at = e == std::string::npos ? sk.size() : e + 1;
            }
          }
          // (Fri 18 Dec night, item D2, testing) a material with a glow map program whose piece gets no glow: why, once a piece
          if (static std::unordered_set<uint64_t> s_lost; LogOn() && s_lost.size() < 200 && FindGlow(m.ps) && !s_lost.count(geometry_keys[i]))
          {
            const uint32_t gt = m_glow ? texture_index(m_glow_fetch) : 0u;
            const bool lost = !m_glow || (m.glow2 && second_base == 0) || gt == 0xFFFFFFFFu;
            if (lost && s_lost.insert(geometry_keys[i]).second)
            {
              const auto f = DecodeFetch(m_glow_fetch);
              REXLOG_INFO("pdz_pt_glow_lost: piece {:016X} program {:016X}: glow {} slide {} own coordinate {} (kept {}) colour {:.2f} {:.2f} {:.2f} texture index {} "
                          "({:08X} {}x{} format {})", geometry_keys[i], m.ps, m_glow, m.slide, m.glow2, second_base, m_glow_col[0], m_glow_col[1], m_glow_col[2], int32_t(gt),
                          f.base_address, f.width, f.height, uint32_t(f.format));
            }
          }
          const bool glow_skipped = !s_skip.empty() && std::find(s_skip.begin(), s_skip.end(), m.ps) != s_skip.end();
          if (m_glow && !glow_skipped && !(m.glow2 && second_base == 0) && FullOn() && (m_glow_col[0] > 0.0f || m_glow_col[1] > 0.0f || m_glow_col[2] > 0.0f))
          {
            const uint32_t gi = texture_index(m_glow_fetch);
            if (gi != 0xFFFFFFFFu)
            {
              uint32_t at = 0; // the place of its movement, 1 and up
              if (m.slide)
              {
                while (at < slide_count && std::memcmp(slides[at], m.slide_row, sizeof(m.slide_row)) != 0)
                {
                  ++at;
                }
                if (at == slide_count && slide_count < kSlides)
                {
                  std::memcpy(slides[slide_count++], m.slide_row, sizeof(m.slide_row));
                }
                at = at < slide_count ? at + 1u : 0u;
              }
              if (!m.slide || at != 0u)
              {
                rec.flags |= 16u | (at << 12) | ((gi + 1u) << 16);
                std::memcpy(rec.emis, m_glow_col, sizeof(rec.emis));
                if (static std::unordered_set<uint64_t> s_flame_ask; g_lantern_hue[0] > 0.0f && m_glow_col[0] > 3.0f && LogOn() && s_flame_ask.size() < 60 && s_flame_ask.insert(geometry_keys[i]).second)
                {
                  const uint32_t sl = fxrt::GeometrySlotOf(i);
                  REXLOG_INFO("pdz_pt_bulb_hue: asked: piece {:016X} program {:016X} number {} slot word {:X} lamp object {} colour {:.3f} {:.3f} {:.3f}", geometry_keys[i], m.ps, i, sl,
                              (sl & 0xFFFu) != 0 && LampObjectSlot((sl & 0xFFFu) - 1u), m_glow_col[0], m_glow_col[1], m_glow_col[2]);
                }
                // (Fri 18 Dec night, item G2) a lantern's flame that is a glow map of its own (white at eight and more times Rare's white): its
                // light in the hue of Rare's lantern lamps, as bright as before
                if (const uint32_t slot1 = g_lantern_hue[0] > 0.0f ? fxrt::GeometrySlotOf(i) & 0xFFFu : 0u; slot1 && LampObjectSlot(slot1 - 1u))
                {
                  const auto light = [](const float *c) { return 0.2126f * std::pow(c[0], 1.888f) + 0.7152f * std::pow(c[1], 1.888f) + 0.0722f * std::pow(c[2], 1.888f); };
                  const float f = std::pow(light(m_glow_col) / light(g_lantern_hue), 1.0f / 1.888f);
                  for (int a = 0; a < 3; ++a)
                  {
                    rec.emis[a] = g_lantern_hue[a] * f;
                  }
                  if (static std::unordered_set<uint64_t> s_flame_said; s_flame_said.size() < 40 && s_flame_said.insert(geometry_keys[i]).second)
                  {
                    REXLOG_INFO("pdz_pt_bulb_hue: flame piece {:016X} program {:016X} slot {}: {:.3f} {:.3f} {:.3f} -> {:.3f} {:.3f} {:.3f}", geometry_keys[i], m.ps, slot1 - 1u, m_glow_col[0],
                                m_glow_col[1], m_glow_col[2], rec.emis[0], rec.emis[1], rec.emis[2]);
                  }
                }
                ++glows;
                if (LogOn())
                {
                  // (Sun 6 Dec, CLUB, testing) the glowing materials of this frame by Rare's program: pieces, triangles, glow colour
                  GlowTally &t = g_glow_tally[m.ps];
                  t.pieces += 1;
                  t.tris += fxrt::GeometryTriangles(i);
                  std::memcpy(t.col, m.glow_col, sizeof(t.col));
                }
              }
            }
          }
        }
      }
      // (Mon 7 Dec, track A chunk 3, pdz_pt_glass_slots_Mon07Dec) Rare's constant unlit colour: a glow with no map (bit 28 of the
      // mask-map word), only seen (bit 12 of the detail word: no light of its own, one source per light)
      if (GlassSlotsOn() && !(rec.flags & 16u) && i < geometry_keys.size())
      {
        // (Tue 15 Dec, item 3) a varying piece's copy: its own instance's constant colour (or none), not the last copy's
        const auto mc = mat_at;
        const bool cg_on = inst ? inst->const_glow : mc != g.mats.end() && mc->second.const_glow;
        const float *cg_col = inst ? inst->col : mc != g.mats.end() ? mc->second.glow_col : nullptr;
        if (cg_on && cg_col && (cg_col[0] > 0.0f || cg_col[1] > 0.0f || cg_col[2] > 0.0f))
        {
          rec.flags |= 16u;
          std::memcpy(rec.emis, cg_col, sizeof(rec.emis));
          const uint32_t cg_slot = g_lantern_hue[0] > 0.0f ? fxrt::GeometrySlotOf(i) & 0xFFFu : 0u; // (a brazier's or lantern's flame, by Rare's name for the model)
          if (g_lantern_hue[0] > 0.0f && ((cg_slot != 0u && LampObjectSlot(cg_slot - 1u) && cg_col[0] >= cg_col[2]) ||
                                          (cg_col[0] >= 0.8f * cg_col[1] && cg_col[1] >= 0.6f * cg_col[0] && cg_col[2] < 0.85f * cg_col[1])))
          {
            // (Fri 18 Dec night, item G2) Rare's lantern lamp's hue, at the bulb's own brightness
            const auto light = [](const float *c) { return 0.2126f * std::pow(c[0], 1.888f) + 0.7152f * std::pow(c[1], 1.888f) + 0.0722f * std::pow(c[2], 1.888f); };
            const float f = std::pow(light(cg_col) / light(g_lantern_hue), 1.0f / 1.888f);
            for (int a = 0; a < 3; ++a)
            {
              rec.emis[a] = g_lantern_hue[a] * f;
            }
            if (static std::unordered_set<uint64_t> s_hue_said; s_hue_said.size() < 40 && s_hue_said.insert(geometry_keys[i]).second)
            {
              REXLOG_INFO("pdz_pt_bulb_hue: piece {:016X} program {:016X}: bulb {:.3f} {:.3f} {:.3f} -> {:.3f} {:.3f} {:.3f}", geometry_keys[i], mc != g.mats.end() ? mc->second.ps : 0ull,
                          cg_col[0], cg_col[1], cg_col[2], rec.emis[0], rec.emis[1], rec.emis[2]);
            }
          }
          rec.env_tex |= 0x10000000u;
          rec.px_pad |= ConstGlowLightsOn() ? 0u : 0x1000u; // (Sat 12 Dec, milestone 6: a constant-colour bulb as a light)
          ++glows;
        }
      }
      if (i < geometry_keys.size())
      {
        // (day) cut out by the albedo's alpha (Rare's alpha test / alpha-to-mask on this geometry's G-buffer draw)
        std::lock_guard<QuickMutex> lock(g_cutout_mutex);
        // (Sat 5 Dec, evening) a single-pass cut-out that also has a material of its own stays solid: the rays would test
        // the material's colour texture, which is not the texture Rare cuts by
        if (auto ci = g_cutouts.find(geometry_keys[i]); ci != g_cutouts.end() && !(ci->second.single && (rec.flags & 11u) != 0))
        {
          rec.flags |= 32u | (ci->second.player ? 2048u : 0u);
          if (!(rec.flags & (16u | 128u | 256u | 512u)) && REXCVAR_GET(pdz_pt_glass_breakable_Wed16Dec) && g_pane_cuts.count(geometry_keys[i]) != 0)
          {
            rec.flags |= 0x02000000u; // (Wed 16 Dec, B5) its clear part is glass
            ++pane_cut_n;
            if (static uint32_t s_cut_said = 0; LogOn() && s_cut_said < 12)
            {
              ++s_cut_said;
              const auto f = DecodeFetch(ci->second.fetch);
              REXLOG_INFO("pdz_pt_glass_breakable: cut-out pane: piece {} (static {}) key {:016X} flags {:08X} texture index {} | cut-out texture noted {} {:08X} {}x{} format {}",
                          i, fxrt::StaticGeometryCount(), geometry_keys[i], rec.flags, rec.tex, ci->second.have, f.base_address, f.width, f.height, uint32_t(f.format));
            }
          }
          if (ci->second.have && !(rec.flags & 11u))
          {
            const uint32_t idx = texture_index(ci->second.fetch);
            if (idx != 0xFFFFFFFFu)
            {
              rec.tex = idx;
              rec.flags |= 2u;
              // (Sun 6 Dec) a blended piece: a ray stops on it as often as its alpha says (flag 4096, read only without a glow:
              // with flag 16, bits 12 to 15 are the sliding glow's slot)
              rec.flags |= ci->second.blended && !(rec.flags & 16u) && REXCVAR_GET(pdz_pt_blended_cover_Sun06Dec) ? 4096u : 0u;
            }
            else if (LogOn())
            {
              // (Sun 6 Dec, testing) why a cut-out's texture is not in the traced scene's table (Jo's hair in cutscenes)
              static uint32_t s_cut_miss = 0;
              if (s_cut_miss < 24)
              {
                ++s_cut_miss;
                const auto f = DecodeFetch(ci->second.fetch);
                const TextureView v = Textures::Get().Lookup(f);
                REXLOG_INFO("pdz_pt_full: a cut-out's texture not taken: key {:016X} texture {:08X} {}x{} format {}; table {} of {}; found {} mirror {} "
                            "dimension {} depth {} array {}",
                            geometry_keys[i], f.base_address, f.width, f.height, uint32_t(f.format), textures, kMaxTextures, v.texture != nullptr,
                            v.texture ? v.texture->mirror : false, v.texture ? uint32_t(v.texture->dimension) : 0u, v.texture ? v.texture->depth : 0u,
                            v.texture ? v.texture->array_size : 0u);
              }
            }
          }
        }
        {
          std::lock_guard<QuickMutex> plock(g_planar_mutex);
          rec.flags |= g_planar_keys.count(geometry_keys[i]) != 0 ? 128u : 0u; // (part 2) a mirror surface (Rare's water)
          // (Sat 5 Dec) Rare's own values for it: the mirror weight, the colour (a constant, or a texture and its alpha:
          // strength < 0) and whether the alpha rises at a glancing view (the first reflectance value)
          if (auto wi = g_water.find(geometry_keys[i]); (rec.flags & 128u) != 0 && wi != g_water.end())
          {
            const Water &w = wi->second;
            const uint32_t idx = w.kind == 1 ? texture_index(w.fetch) : 0xFFFFFFFFu;
            // (Sun 6 Dec) its per-vertex see-through value, in the second slot (z, w of that interpolator): without it, as before
            const uint32_t va_base = w.vertex_alpha != 0 ? fxrt::SecondBase(geometry_keys[i]) : 0u;
            static uint32_t s_va_yes = 0, s_va_no = 0;
            if (w.vertex_alpha != 0)
            {
              ++(va_base != 0 ? s_va_yes : s_va_no);
              if (LogOn() && (s_va_yes + s_va_no) % 64 == 1)
              {
                REXLOG_INFO("pdz_pt_full: water with a per-vertex see-through value: {} records with it, {} without (not yet captured)", s_va_yes,
                            s_va_no);
              }
            }
            // (the switch turned off in the middle of a level: such water is not read, as before, though its entry is kept)
            if ((w.kind == 0 || idx != 0xFFFFFFFFu) &&
                (w.vertex_alpha == 0 || (va_base != 0 && REXCVAR_GET(pdz_pt_water_vertex_alpha_Sun06Dec))))
            {
              if (va_base != 0)
              {
                rec.second = va_base;
                rec.second_maps = 16u;
              }
              std::memcpy(rec.env, w.weight, sizeof(rec.env));
              rec.flags = (rec.flags & ~(2u | 4u | 8u)) | 1u | (w.kind == 0 ? 8u : 2u);
              rec.f0[0] = float(w.rise);
              rec.f0[1] = rec.f0[2] = 0.0f;
              rec.spec_tex = 0;
              if (w.kind == 0)
              {
                std::memcpy(rec.col, w.colour, sizeof(rec.col));
                rec.strength = w.colour[3];
              }
              else
              {
                rec.tex = idx;
                rec.strength = -1.0f;
              }
            }
          }
        }
        if (auto pit = mat_at; pit != g.mats.end() && pit->second.planar)
        {
          rec.flags |= 64u;
        }
        // (part 2, milestone C) a glow card: its own picture is its light (flag 256; no ray but a bounce ray sees it)
        GlowCard card;
        bool is_card = false;
        {
          std::lock_guard<QuickMutex> clock(g_planar_mutex);
          if (auto ci = g_cards.find(geometry_keys[i]); ci != g_cards.end())
          {
            card = ci->second;
            is_card = true;
          }
        }
        if (is_card)
        {
          rec = MaterialGpu{};
          rec.flags = 256u;
          const uint32_t ci = texture_index(card.fetch);
          const float s = float(REXCVAR_GET(pdz_pt_full_glow_cards_strength_Thu03Dec));
          rec.emis[0] = rec.emis[1] = rec.emis[2] = s;
          static uint32_t card_rec_logged = 0;
          if (LogOn() && card_rec_logged < 6)
          {
            ++card_rec_logged;
            const FetchDecoded fd = DecodeFetch(card.fetch);
            const TextureView v = Textures::Get().Lookup(fd);
            REXLOG_INFO("pdz_pt_full glow card record: geometry {} of {}: texture index {:08X} (texture {}, dimension {}, mirror {}, depth {}, array {})",
                        i, n, ci, v.texture ? 1 : 0, v.texture ? int(v.texture->dimension) : -1, v.texture ? int(v.texture->mirror) : -1,
                        v.texture ? int(v.texture->depth) : -1, v.texture ? int(v.texture->array_size) : -1);
          }
          if (ci != 0xFFFFFFFFu)
          {
            rec.tex = ci;
            rec.flags |= 1u | 2u | 16u | ((ci + 1u) << 16);
            rec.col[0] = rec.col[1] = rec.col[2] = 0.0f;
            rec.emis[0] = rec.emis[1] = rec.emis[2] = s;
          }
        }
      }
      // (part 4) a pane of Rare's glass: only the glass pass's own ray takes it (flag 512): texture = its opacity map, env =
      // its reflection's weight and mask, the painted map's place = its normal map
      if (i < geometry_keys.size())
      {
        GlassPane pane;
        bool is_glass = false;
        {
          std::lock_guard<QuickMutex> glock(g_planar_mutex);
          if (auto gi = g_glass.find(geometry_keys[i]); gi != g_glass.end())
          {
            pane = gi->second;
            is_glass = true;
          }
        }
        if (is_glass)
        {
          rec = MaterialGpu{};
          rec.flags = 512u;
          // (Mon 7 Dec, TRACK B, pdz_pt_hidden_glass_Mon07Dec) the glass on Jo's hidden third-person gun: her hidden body's mark
          // too (2048). The glass pass's ray from the eye then passes it by, and rays from the first-person gun; a mirror's
          // ray still meets it (PtOther). Before: a pane like any other, its reflections drawn where the hidden gun is
          if (pane.hidden && HiddenGlassOn())
          {
            rec.flags |= 2048u;
          }
          rec.flags |= pane.gun ? 0x4000000u : 0u; // (Tue 15 Dec night, 3.1) found by Ray Reconstruction's guides (GGunPane)
          const uint32_t ai = texture_index(pane.alpha);
          if (ai != 0xFFFFFFFFu)
          {
            rec.tex = ai;
            rec.flags |= 1u;
          }
          std::memcpy(rec.env, pane.weight, sizeof(rec.env));
          const uint32_t mi = pane.has_mask ? texture_index(pane.mask) : 0xFFFFFFFFu;
          rec.env_tex = mi != 0xFFFFFFFFu ? mi + 1u : 0u;
          if (pane.has_mask && mi == 0xFFFFFFFFu)
          {
            rec.env[0] = rec.env[1] = rec.env[2] = 0.0f;
          }
          const uint32_t ni = pane.has_normal ? texture_index(pane.normal) : 0xFFFFFFFFu;
          rec.env_map = ni != 0xFFFFFFFFu ? ni + 1u : 0u;
        }
      }
      if (const size_t own = geometry_keys.size() - std::min(geometry_keys.size(), tags.size()); i >= own && i < geometry_keys.size())
      {
        rec.flags |= tags[i - own] == 1 ? 1024u : tags[i - own] == 2 ? 2048u : 0u;
      }
      if (i < geometry_keys.size())
      {
        // (Sat 5 Dec) a shadow-only piece: no material; its flag alone, and the distance inside which it does not shadow
        if (const float near_cm = fxrt::CasterNear(geometry_keys[i]); near_cm >= 0.0f)
        {
          rec = MaterialGpu{};
          rec.flags = 0x40000000u;
          rec.col[0] = near_cm;
        }
      }
      // (Tue 8 Dec, pdz_pt_sun_rare_casters_Tue08Dec) a kept-level piece Rare leaves out of its sun shadow map: the sun's ray passes it
      if (i < sun_statics && i < geometry_keys.size() && rec.flags != 0x40000000u &&
          ((SunPassListedOn() && SunPassListed(geometry_keys[i])) || SunNonCaster(geometry_keys[i])))
      {
        rec.flags |= 0x08000000u;
        ++sun_flagged;
      }
      // (Thu 10 Dec, pdz_pt_lamp_pass_listed_Thu10Dec) a named piece (not a glowing one: their high bits hold the glow's index)
      // lets its lamp's shadow ray through inside the fixture zone
      if (i < geometry_keys.size() && rec.flags != 0x40000000u && (rec.flags & 16u) == 0u && LampPassListedOn() &&
          LampPassListed(geometry_keys[i]))
      {
        rec.flags |= 0x04000000u;
        static uint64_t s_lamp_pass_log = 0;
        if (LogOn() && dev.frame_index() >= s_lamp_pass_log)
        {
          s_lamp_pass_log = dev.frame_index() + 600;
          REXLOG_INFO("pdz_pt_lamp_pass_listed: piece {:016X} lets its lamp's shadow ray through (fixture zone {:.0f} cm)", geometry_keys[i],
                      REXCVAR_GET(pdz_pt_full_fixture_cm_Thu03Dec));
        }
      }
      if (sun_statics && i + 1 == n && LogOn() && dev.frame_index() >= g_sun_casters_log)
      {
        g_sun_casters_log = dev.frame_index() + 600;
        REXLOG_INFO("pdz_pt_full: Rare's sun casters (pdz_pt_sun_rare_casters_Tue08Dec {} / pdz_pt_sun_pass_listed_Wed09Dec {}): {} pieces drawn into Rare's shadow maps on this "
                    "level, {} judged (seen in view with the map {} frames); {} of the {} kept-level pieces are judged not to "
                    "cast and do not stop the traced sun",
                    SunCastersOn(), SunPassListedOn(), g_sun_casters.size(),
                    std::count_if(g_sun_seen.begin(), g_sun_seen.end(), [](const auto &e) { return e.second.frames >= kSunJudgedFrames; }),
                    kSunJudgedFrames, sun_flagged, sun_statics);
      }
      if (hit_gloss && (rec.flags & (128u | 256u | 512u | 0x40000000u)) == 0 && i < geometry_keys.size())
      {
        if (const auto gl = g_gloss.find(geometry_keys[i]); gl != g_gloss.end() && gl->second.kind == 1)
        {
          rec.second_maps |= 32u | (gloss_from << 8) | (uint32_t(gl->second.expo) << 16);
          ++gloss_values;
        }
      }
      // (Thu 17 Dec, the body coats: every map, with or without a level's tables)
      if (body_coats && i < geometry_keys.size() && (rec.flags & (128u | 512u | 0x40000000u)) == 0)
      {
        if (const auto bm = mat_at; bm != g.mats.end())
        {
          const Material &m = bm->second;
          static std::unordered_set<uint64_t> s_coat_seen;
          if (LogOn() && (m.ps == 0x213F58F0D6D315A9ull || m.ps == 0x0A82EBB8AEAA55E6ull || m.ps == 0x7B81CAFC754F9324ull) &&
              ((rec.flags & 1024u) != 0 || PersonMesh(geometry_keys[i], frame)) && s_coat_seen.size() < 400 && s_coat_seen.insert(geometry_keys[i]).second)
          {
            REXLOG_INFO("pdz_pt_body_coat: piece {:016X} program {:016X} flags {:X} highlight {} {} colour {}", geometry_keys[i], m.ps, rec.flags, m.spec_kind,
                        m.spec_kind == 1 ? TextureText(m.spec_fetch) : std::string("-"), m.mode == 1 ? std::string("-") : TextureText(m.fetch));
          }
          // (Thu 17 Dec, the body coats) 1 a head's skin: the lips are the alpha of its highlight map. 3 the skin of the first-person
          // hands: the nails are where Rare's gloss map is shiny (the same map for all four outfits: skin 2 to 8, nails 24 to 66).
          // 2 the heads' small parts (eyes, teeth, brows, earpieces)
          const auto has_alpha = [](const uint8_t *f) { const FetchDecoded d = DecodeFetch(f); return d.type == 2 && d.base_address && (d.format == 19 || d.format == 20); };
          if (m.ps == 0x213F58F0D6D315A9ull && (rec.flags & 1024u) != 0)
          {
            g_body_coat_keys[geometry_keys[i]] = 3;
          }
          else if (m.ps == 0x213F58F0D6D315A9ull && m.spec_kind == 1 && has_alpha(m.spec_fetch))
          {
            g_body_coat_keys[geometry_keys[i]] = 1;
          }
          else if (m.ps == 0x0A82EBB8AEAA55E6ull || m.ps == 0x7B81CAFC754F9324ull)
          {
            g_body_coat_keys[geometry_keys[i]] = 2;
          }
        }
      }
      // (Mon 7 Dec, pdz_pt_data_tables_Mon07Dec) the data tables, for the level they were made for: a glowing program's
      // strength (Rare's multiplier as a linear intensity x the table's strength), a glowing piece that only shows (bit 12 of
      // the detail word: one source per light), a material program's physical kind (bits 13-14) and roughness
      bool glow_by_table = false; // (chunk 4) the table's row converted this glow already (Rare's multiplier as a linear intensity)
      // (Thu 10 Dec, TRACK B) also on a multiplayer map with the coverage rows (data::MpRowsActive: piece rows only)
      if ((data::LevelActive() || data::MpRowsActive()) && i < geometry_keys.size() && (rec.flags & (128u | 256u | 512u | 0x40000000u)) == 0)
      {
        if (auto mt = mat_at; mt != g.mats.end())
        {
          const Material &m = mt->second;
          if (rec.flags & 16u)
          {
            if (const data::GlowRow *gr = data::FindGlow(m.ps))
            {
              glow_by_table = true;
              const float ex = LightExponent() > 1.0f ? LightExponent() : 1.0f;
              // (Sat 12 Dec, milestone 6: pdz_pt_glow_gun_rows_carried_Sat12Dec) the gun rows (strength 0, seen only) are for the
              // pieces Jo carries: a lantern of the world drawn with the gun's program gives its light (Rare's multiplier)
              const bool world_lamp = gr->seen_only_all && gr->strength == 0.0f && (rec.flags & (1024u | 2048u)) == 0 && GlowGunRowsCarriedOn();
              const float strength = world_lamp ? 1.0f : gr->strength;
              for (int c = 0; c < 3; ++c)
              {
                rec.emis[c] = std::pow(std::max(rec.emis[c], 0.0f) * strength, 1.0f / ex); // (the shader decodes it again)
              }
              rec.px_pad |= gr->seen_only_all && !world_lamp ? 0x1000u : 0u;
            }
            rec.px_pad |= data::SeenOnlyPiece(geometry_keys[i]) ? 0x1000u : 0u;
          }
          // (part 3) the piece's own row first; the kind: the owner's, Rare's own data (pdz_pt_rare_surfaces_Mon07Dec), the table's.
          // Glass (Rare's impact) is a non-metal here (f0 0.04, ior 1.5); clear glass is the delta layer's
          // (part 3, pdz_pt_rare_surfaces_Mon07Dec) the first-person gun and hands share programs with the level's pieces, but no
          // bullet meets them: they keep Rare's own rule unless a piece row of their own says otherwise
          const bool carried = (rec.flags & (1024u | 2048u)) != 0 && data::RareSurfacesOn();
          const data::MaterialRow *mrow = carried ? data::FindPieceOnly(geometry_keys[i]) : data::FindMaterial(m.ps, geometry_keys[i]);
          // (Thu 17 Dec, part 2) an object's piece proven glass by a real shot (the row's source starts with "shot"): Rare's bullet
          // reports surface 15 there (a security camera's lens; its housing 29, metal). Switch off = its program's row, as before
          bool shot_glass = mrow && mrow->kind_rare == data::Kind::kGlass && std::strncmp(mrow->source, "shot", 4) == 0;
          if (shot_glass && !(REXCVAR_GET(pdz_pt_shot_glass_Thu17Dec) || Recommended("pdz_pt_shot_glass_Thu17Dec")))
          {
            shot_glass = false;
            mrow = carried ? nullptr : data::FindMaterial(m.ps);
          }
          data::Kind mkind = mrow ? data::KindOf(*mrow) : data::Kind::kKeep;
          // (Wed 9 Dec, TRACK B: pdz_pt_metal_clue_per_piece_Wed09Dec) the clue is Rare's painted reflection, which Rare sets per
          // piece: a piece of a clue-only metal program that Rare paints below 0.9 (a plain value, not a map) is a non-metal
          if (mkind == data::Kind::kMetal && !carried && data::MetalCluePerPieceOn() && data::MetalByClueOnly(*mrow) &&
              (rec.env_tex & 0xFFFFu) == 0u && std::max(rec.env[0], std::max(rec.env[1], rec.env[2])) < 0.9f)
          {
            mkind = data::Kind::kDielectric;
            ++clue_unmetalled;
          }
          // (Thu 10 Dec night, TRACK B, pdz_pt_metal_painted_Thu10Dec) painted metal: the texture is the paint (a non-metal)
          if (mkind == data::Kind::kMetal && !carried && MetalPaintedWanted(m.ps))
          {
            mkind = data::Kind::kDielectric;
          }
          // (Thu 10 Dec night, TRACK B, pdz_pt_rare_metal_programs_Thu10Dec) Rare's steel traced as steel
          if (mrow && mkind == data::Kind::kDielectric && !carried && RareMetalProgram(m.ps))
          {
            mkind = data::Kind::kMetal;
          }
          // (Fri 11 Dec, TRACK B, pdz_pt_steel_pieces_Fri11Dec) a listed piece is steel: F0 the steel's, Rare's gloss
          float steel_f0[3];
          const bool steel = mrow && !carried && SteelPiece(geometry_keys[i], steel_f0);
          if (steel)
          {
            mkind = data::Kind::kMetal;
            static std::vector<uint64_t> s_steel_said;
            if (LogOn() && s_steel_said.size() < 16 && std::find(s_steel_said.begin(), s_steel_said.end(), geometry_keys[i]) == s_steel_said.end())
            {
              s_steel_said.push_back(geometry_keys[i]);
              REXLOG_INFO("pdz_pt_steel: piece {:016X} program {:016X} traced as steel F0 {:.2f} {:.2f} {:.2f}; Rare's: specular {} {:.3f} {:.3f} {:.3f} x "
                          "{:.2f}, painted {:.3f} {:.3f} {:.3f} (map word {:08X}), record flags {:X}",
                          geometry_keys[i], m.ps, steel_f0[0], steel_f0[1], steel_f0[2], m.spec_kind == 0 ? "value" : m.spec_kind == 1 ? "map" : "none",
                          m.spec_col[0], m.spec_col[1], m.spec_col[2], m.spec_own, rec.env[0], rec.env[1], rec.env[2], rec.env_map, rec.flags);
            }
          }
          // (Mon 7 Dec, p25, the material inspector) the tester's own roughness: wins whatever the kind or the recipe (applied last)
          if (mrow && mrow->roughness_owner > 0.0f)
          {
            const float al = mrow->roughness_owner * mrow->roughness_owner;
            owner_n[i] = uint8_t(std::clamp(2.0f / (al * al) - 2.0f, 1.0f, 255.0f));
          }
          // (Thu 10 Dec, pdz_pt_shine_rows_Thu10Dec) the shine pass's listed pieces (applied the same way, after the owner's own)
          if (const float sr = data::ShineRoughness(geometry_keys[i]); sr > 0.0f)
          {
            const float al = sr * sr;
            owner_n[i] = uint8_t(std::clamp(2.0f / (al * al) - 2.0f, 1.0f, 255.0f));
          }
          if (const data::MaterialRow *mr = mrow; mr && mkind != data::Kind::kKeep)
          {
            const data::Kind k = mkind == data::Kind::kMetal ? data::Kind::kMetal : data::Kind::kDielectric;
            // (part 3, the owner's recipe, with pdz_pt_rare_surfaces_Mon07Dec) a metal: the texture's colour x Rare's reflection
            // strength, per texel (kind 2: the shader multiplies by the texture); Rare's own exponent and gloss maps stay
            // (per pixel: no table roughness)
            const bool recipe = data::RareSurfacesOn();
            const float ms = k == data::Kind::kMetal && recipe ? MetalStrength(rec) : 0.0f;
            for (int c = 0; c < 3; ++c)
            {
              rec.f0[c] = k == data::Kind::kMetal ? (recipe ? ms : MetalF0(*mr, rec, c)) : 0.04f;
            }
            // (Thu 10 Dec night, TRACK B, pdz_pt_metal_rare_colour_Thu10Dec) Rare's own metal colour: its specular value as F0 (kind 3:
            // not times the texture), where Rare gives a plain colour and paints a weaker reflection than it
            bool rare_colour = false;
            if (k == data::Kind::kMetal && recipe && m.spec_kind == 0 && MetalRareColourWanted(m.ps))
            {
              const float sc = std::max(m.spec_col[0], std::max(m.spec_col[1], m.spec_col[2])) * std::max(m.spec_own, 0.0f);
              if (sc > ms + 0.02f)
              {
                for (int c = 0; c < 3; ++c)
                {
                  rec.f0[c] = std::clamp(m.spec_col[c] * std::max(m.spec_own, 0.0f), 0.0f, 1.0f);
                }
                rare_colour = true;
              }
            }
            if (steel && k == data::Kind::kMetal)
            {
              std::memcpy(rec.f0, steel_f0, sizeof(rec.f0));
              rare_colour = true; // (kind 3: a plain F0)
              if (!REXCVAR_GET(pdz_pt_steel_spec_map_Fri11Dec))
              {
                rec.spec_tex &= 0xFFFF0000u; // (the bump map's index stays in the high half)
              }
            }
            rec.strength = 1.0f; // (Rare's specular map, if any, stays: its alpha is the mask)
            rec.px_pad |= (k == data::Kind::kMetal && recipe && !rare_colour ? 2u : uint32_t(k)) << 13;
            if (mr->roughness > 0.0f && !recipe)
            {
              // the table's roughness on rays that meet it: alpha = roughness^2, Rare's exponent n = 2 / alpha^2 - 2 (at most 255)
              const float al = mr->roughness * mr->roughness;
              const uint32_t n = uint32_t(std::clamp(2.0f / (al * al) - 2.0f, 1.0f, 255.0f));
              const uint32_t from = (rec.second_maps & 32u) ? (rec.second_maps >> 8) & 255u : gloss_from;
              rec.second_maps = (rec.second_maps & 0xBFu) | 32u | (from << 8) | (n << 16);
            }
          }
          // (Mon 7 Dec, part 2, pdz_pt_delta_layers_Mon07Dec) RTX Remix's primary surface replacement for the materials the table
          // marks: a perfect mirror (the table's metal f0) or clear thin glass (f0 from its ior, ((n - 1) / (n + 1))^2). Bit 15 of
          // the detail word marks it; bits 16-23 Rare's least gloss exponent of its glass texels. No detail normal map on it (the
          // detail word's other bits). Rays that meet it see the sharpest lobe the record can hold (Rare's exponent 255)
          // (Mon 7 Dec, track A chunk 3, pdz_pt_glass_slots_Mon07Dec) COATED GLASS: Rare's bullets call it glass (the row's kind from
          // Rare's data) and Rare paints a reflection on it: it reflects the traced scene by Rare's own formula (weight x painted
          // picture's average x its rise at the edges; bit 29 of the mask-map word) and stays solid as Rare draws it (no delta layer)
          const bool coated = !shot_glass && GlassSlotsOn() && mrow && mrow->kind_rare == data::Kind::kGlass && mrow->kind_owner == data::Kind::kKeep &&
                              (rec.env[0] > 0.0f || rec.env[1] > 0.0f || rec.env[2] > 0.0f) && (rec.env_map & 0xFFFFu) != 0u;
          if (coated)
          {
            rec.env_tex |= 0x20000000u;
          }
          // (Mon 14 Dec, pdz_pt_glass_rare_Mon14Dec) a piece Rare's data calls glass: Rare's painted picture, no traced reflection
          // (flag 0x20000000; free on a piece that is not a glow piece). Its program keeps its sphere map (EnvSlotOff)
          const bool rare_glass = !shot_glass && GlassRareOn() && mrow && mrow->kind_rare == data::Kind::kGlass && !(rec.flags & 16u);
          if (rare_glass)
          {
            rec.flags |= 0x20000000u;
            std::lock_guard<std::mutex> lk(g_rare_glass_m);
            if (g_rare_glass_ps.insert(m.ps).second && g_rare_glass_ps.size() <= 64)
            {
              REXLOG_INFO("pdz_pt_glass_rare: program {:016X} draws pieces Rare's data calls glass: its painted picture stays, no traced "
                          "reflection on them", m.ps);
            }
          }
          if (GlassSlotsOn() && LogOn() && mrow && mrow->kind_rare == data::Kind::kGlass)
          {
            static std::unordered_set<uint64_t> said; // (testing: why a piece Rare's bullets call glass is coated or not, once a piece)
            if (said.size() < 256 && said.insert(geometry_keys[i]).second)
            {
              REXLOG_INFO("pdz_pt_glass_slots: piece {:016X} program {:016X}: coated {} | painted weight {:.3f} {:.3f} {:.3f} | painted map word "
                          "{:08X} | kind_owner {} | flags {:X} | glow {:.3f} {:.3f} {:.3f}",
                          geometry_keys[i], m.ps, coated, rec.env[0], rec.env[1], rec.env[2], rec.env_map, int(mrow->kind_owner), rec.flags,
                          rec.emis[0], rec.emis[1], rec.emis[2]);
            }
          }
          // (Thu 10 Dec, TRACK C: pdz_pt_frosted_panes_Thu10Dec) a frosted pane: flag 0x10000000 (free on a piece that is not
          // a glow piece: with flag 16 the high bits are the glow's slot); the shader lets the light behind it through
          if (frosted_on && !(rec.flags & 16u) && FrostedProgram(m.ps))
          {
            rec.flags |= 0x10000000u;
            ++frosted_n;
          }
          // (Thu 17 Dec, B5b: pdz_pt_solid_glass_Thu17Dec) glass by Rare's data, drawn solid, no painted reflection: thin clear glass in
          // front of its own painted pattern (the delta layer below, index 1.5; every texel)
          if (REXCVAR_GET(pdz_pt_solid_glass_Thu17Dec) && mrow && mrow->kind_rare == data::Kind::kGlass && mrow->kind_owner == data::Kind::kKeep &&
              mrow->delta == 0 && !coated && !rare_glass && !(rec.flags & (16u | 128u | 256u | 512u | 1024u | 2048u)) &&
              (shot_glass || !(rec.env[0] > 0.0f || rec.env[1] > 0.0f || rec.env[2] > 0.0f)))
          {
            rec.f0[0] = rec.f0[1] = rec.f0[2] = 0.04f;
            rec.strength = 1.0f;
            rec.px_pad = (rec.px_pad & 0x1000u) | (uint32_t(data::Kind::kDielectric) << 13) | 0x8000u;
            const uint32_t from = (rec.second_maps & 32u) ? (rec.second_maps >> 8) & 255u : gloss_from;
            rec.second_maps = (rec.second_maps & 0xBFu) | 32u | (from << 8) | (255u << 16);
            static std::unordered_set<uint64_t> s_solid;
            if (LogOn() && s_solid.size() < 64 && s_solid.insert(geometry_keys[i]).second)
            {
              REXLOG_INFO("pdz_pt_solid_glass: piece {:016X} program {:016X} flags {:X}: glass by Rare's data, drawn solid: its front face reflects",
                          geometry_keys[i], m.ps, rec.flags);
            }
          }
          // (Fri 18 Dec night, item D1, pdz_pt_mirror_rows_Fri18Dec) the rows the tables mark as a true MIRROR (the club's mirror ball,
          // passed by the owner on 8 Dec) keep their mirror: 'Rare first' had taken the whole delta layers rule out of the preset
          const bool mirror_row = mrow && mrow->delta == 1 && REXCVAR_GET(pdz_pt_mirror_rows_Fri18Dec);
          if (const data::MaterialRow *mr = mrow; mr && mr->delta != 0 && (DeltaLayersOn() || mirror_row) && !coated && !rare_glass)
          {
            const float r0 = (mr->ior - 1.0f) / (mr->ior + 1.0f);
            for (int c = 0; c < 3; ++c)
            {
              rec.f0[c] = mr->delta == 1 ? mr->f0[c] : r0 * r0;
            }
            rec.strength = 1.0f;
            rec.px_pad = (rec.px_pad & 0x1000u) | (uint32_t(mr->delta == 1 ? data::Kind::kMetal : data::Kind::kDielectric) << 13) | 0x8000u |
                         (uint32_t(std::clamp(mr->delta_min_gloss, 0.0f, 255.0f)) << 16);
            rec.px_pad |= PsrRadianceOn() || mirror_row ? 0x1000000u : 0u; // (part 3) its reflection keeps its whole light (Remix)
            const uint32_t from = (rec.second_maps & 32u) ? (rec.second_maps >> 8) & 255u : gloss_from;
            rec.second_maps = (rec.second_maps & 0xBFu) | 32u | (from << 8) | (255u << 16);
          }
        }
      }
      // (Tue 8 Dec, TRACK B, the character materials table; after the level's table: a character's own row wins) what the
      // piece is, the standard way: a non-metal's / metal's F0 (the table's kind in bits 13-14 of the detail word, as the
      // level tables write it), and the roughness range Rare's own gloss is kept in: bit 30 of the mask-map word, the least
      // and the greatest roughness x 63 in its bits 16-21 and 22-27 (free on every piece that is not a glass pane)
      if ((chars_on || marble_on) && i < geometry_keys.size() && (rec.flags & (128u | 256u | 512u | 0x40000000u)) == 0)
      {
        if (const auto mt = mat_at; mt != g.mats.end())
        {
          const Material &m = mt->second;
          const chars::Row *cr = chars_on ? CharRowOf(geometry_keys[i], m.ps, m.mode == 1 ? nullptr : m.fetch, (rec.flags & 1024u) != 0) : nullptr;
          if (!cr && marble_on && m.mode != 1 && (cr = MarbleRowOf(m.fetch)) != nullptr)
          {
            ++marble_n; // (a character's own row wins; the marble row is applied the same way below)
          }
          if (chars_say && chars_text.size() < 3000)
          {
            if (const auto cp = g_char_pieces.find(geometry_keys[i]); cp != g_char_pieces.end() && (cr || cp->second.names.find("jo") != std::string::npos))
            {
              chars_text += fmt::format(" [{} | {:016X} flags {:X} {}]", cp->second.names.substr(0, 70), m.ps, rec.flags, cr ? cr->note : std::string("NO ROW"));
            }
          }
          if (cr)
          {
            if (cr->kind != 0)
            {
              // the row's F0 is the least the piece reflects; Rare's own highlight stands where it says more: a value
              // here (its colour x its strength), a map in the shader (the record's strength is Rare's for that, whatever
              // the level's table made of it)
              // (Rare's highlight counts with its lobe's share of the light, 8 / (n + 1), as in Rare's rule: here where
              // the gloss is one value; a gloss map's is not known here, and the shader does it for specular maps)
              const bool gloss_value = (rec.second_maps & 96u) == 32u;
              // (by the gloss the piece is traced with: inside the row's roughness range; n = 2 / roughness^4 - 2)
              const auto expo_of = [](float r) { return 2.0f / (r * r * r * r) - 2.0f; };
              // (no gloss value known here: the row's smoothest, never more than Rare meant)
              float share_n = gloss_value ? float((rec.second_maps >> 16) & 255u) : cr->rough_hi > 0.0f ? expo_of(std::max(std::min(cr->rough_lo, cr->rough_hi), 0.02f)) : 0.0f;
              if (cr->rough_hi > 0.0f)
              {
                share_n = std::clamp(share_n, expo_of(cr->rough_hi), expo_of(std::max(std::min(cr->rough_lo, cr->rough_hi), 0.02f)));
              }
              const float share = std::min(1.0f, 8.0f / (std::max(share_n, 0.0f) + 1.0f));
              const float rare = m.spec_kind == 0 ? std::max(m.spec_own, 0.0f) * m.spec_level * 8.0f * share : 0.0f;
              const float tint = std::max(m.spec_col[0], std::max(m.spec_col[1], m.spec_col[2]));
              const float metal = MetalStrength(rec); // (before the record's F0 is rewritten)
              const float metal_env = std::max(rec.env[0], std::max(rec.env[1], rec.env[2]));
              for (int c = 0; c < 3; ++c)
              {
                if (cr->kind == 1)
                {
                  rec.f0[c] = std::max(cr->f0[c], std::clamp(m.spec_col[c], 0.0f, 1.0f) * rare);
                }
                else if (cr->kind == 2)
                {
                  // (the level tables' recipe: the colour texture x Rare's reflection strength; or x the row's own f0)
                  rec.f0[c] = cr->f0_set ? cr->f0[c] : metal;
                }
                else
                {
                  // a metal: the row's F0, or Rare's own specular colour (a value here; a map's colour in the shader)
                  // (Rare's values: a specular colour of its own = the metal's tint (brass, steel); a specular MAP: Rare's
                  // painted-reflection weight where it has one, x the map in the shader)
                  rec.f0[c] = !cr->f0_rare          ? cr->f0[c]
                              : m.spec_kind == 1    ? (metal_env > 0.02f ? std::min(metal_env, 1.0f) : 1.0f)
                              : tint > 0.02f        ? std::clamp(m.spec_col[c], 0.0f, 1.0f)
                                                    : cr->f0[c];
                }
              }
              rec.strength = cr->kind == 1 && m.spec_kind == 1 ? m.spec_level * 8.0f : 1.0f;
              rec.px_pad = (rec.px_pad & ~0x6000u) | (uint32_t(cr->kind) << 13);
            }
            if (cr->kind != 0 || cr->rough_hi > 0.0f)
            {
              rec.env_tex = (rec.env_tex & ~0x4FFF0000u) | 0x40000000u; // (bit 30: a row of the character table)
            }
            // (Wed 9 Dec, TRACK B: pdz_pt_char_coat_Wed09Dec) Rare's painted reflection on this piece is traced as a coat (bit 29,
            // the coated-glass bit: PfCoatF; with bit 30 and rf2.z bit 4 a clear lacquer, else Rare's own strength)
            if (cr->coat && cr->kind != 0 && chars::CoatMode() > 0 && (rec.env[0] > 0.0f || rec.env[1] > 0.0f || rec.env[2] > 0.0f))
            {
              rec.env_tex |= 0x20000000u;
              ++chars_coated;
            }
            if (cr->rough_hi > 0.0f)
            {
              const auto q63 = [](float r) { return uint32_t(std::clamp(std::lround(r * 63.0f), 1l, 63l)); };
              rec.env_tex |= (q63(std::min(cr->rough_lo, cr->rough_hi)) << 16) | (q63(cr->rough_hi) << 22);
            }
            ++chars_applied;
          }
        }
      }
      // (chunk 4, pdz_pt_glow_linear_Mon07Dec) every other glowing material the same way as the tables' rows: Rare's
      // multiplier as a linear intensity, its glow map's colour decoded (the shader decodes emis x map: pre-encode the multiplier)
      if (!glow_by_table && glow_linear && (rec.flags & 16u) && (rec.flags & (128u | 256u | 512u | 0x40000000u)) == 0)
      {
        const float ex = LightExponent() > 1.0f ? LightExponent() : 1.0f;
        for (int c = 0; c < 3; ++c)
        {
          rec.emis[c] = std::pow(std::max(rec.emis[c], 0.0f), 1.0f / ex);
        }
        ++glow_linear_n;
      }
      // (Fri 18 Dec, pdz_pt_lamp_glass_seen_only_Fri18Dec) ONE SOURCE PER LIGHT on a level with no lights table (the multiplayer maps):
      // a piece drawn by one of Rare's lamp-table programs (its glow follows a lamp's state in Rare's vertex-light table: a lamp's
      // own glass) only shows; Rare's placed lamps are that lamp's light. On the table levels the tables decide, as before
      if (lamp_glass_seen && (rec.flags & 16u) && (rec.flags & (128u | 256u | 512u | 1024u | 2048u | 0x40000000u)) == 0 && mat_at != g.mats.end() &&
          IsGlowScaled(mat_at->second.ps))
      {
        // (item D2) surface by surface where the rule below is on (the bit is set with the parallax words, further down)
        if (REXCVAR_GET(pdz_pt_lamp_glass_by_lamp_Fri18Dec))
        {
          lamp_glass_pieces.push_back(i);
        }
        else
        {
          rec.px_pad |= 0x1000u;
        }
        ++lamp_glass_n;
      }
      if (i < geometry_keys.size() && geometry_keys[i] == fxrt::kSnowKey)
      {
        // (Mon 21 Dec, snow job part 3: pdz_pt_snow_traced_Mon21Dec) the traced flakes' piece: Rare's flake picture's colour (its
        // texels weighed by their opacity: 0.668 0.670 0.671 as screen values) x his particle colour, white; matt, no highlight
        rec = MaterialGpu{};
        rec.col[0] = 0.668f, rec.col[1] = 0.670f, rec.col[2] = 0.671f;
        rec.f0[0] = rec.f0[1] = rec.f0[2] = 0.0f;
      }
      second_word[i] = rec.second_maps;
      mg[i] = rec;
      if (const std::string &say = SayProgram(); say.size() == 16 && mat_at != g.mats.end() && frame % 120u == 0u &&
                                                 mat_at->second.ps == std::strtoull(say.c_str(), nullptr, 16))
      {
        const Material &sm = mat_at->second;
        REXLOG_INFO("pdz_pt_say: geometry {} of {} static, piece {:016X} flags {:08X} glow {:.2f} {:.2f} {:.2f} (colour {:.2f} {:.2f} {:.2f}, glow {} slide {} own {} second {}) detail "
                    "{:08X} triangles {} | f0 {:.2f} {:.2f} {:.2f} x {:.3f} weight {:.2f} {:.2f} {:.2f}", i, fxrt::StaticGeometryCount(), geometry_keys[i], rec.flags, rec.emis[0],
                    rec.emis[1], rec.emis[2], sm.glow_col[0], sm.glow_col[1], sm.glow_col[2], sm.glow, sm.slide, sm.glow2, rec.second_maps, rec.px_pad, fxrt::GeometryTriangles(i),
                    rec.f0[0], rec.f0[1], rec.f0[2], rec.strength, rec.env[0], rec.env[1], rec.env[2]);
      }
      // (Sat 5 Dec, part 6) what a reflection's ray can now meet (the log's line below)
      if (rec.flags & 128u)
      {
        ++seen6[0];
        seen6[1] += rec.env[0] > 0.0f || rec.env[1] > 0.0f || rec.env[2] > 0.0f ? 1u : 0u;
        seen6[2] += (rec.flags & 10u) != 0 ? 1u : 0u;
      }
      seen6[3] += (rec.flags & 512u) != 0 ? 1u : 0u;
      seen6[4] += (rec.flags & 256u) != 0 ? 1u : 0u;
      seen6[5] += (rec.flags & 258u) == 258u ? 1u : 0u;
      g_flag_words[i] = rec.flags;
      spec_word[i] = (rec.flags & 768u) == 0 ? rec.spec_tex : ~0u;
      // (Mon 7 Dec, TRACK B, step 4) a glowing piece of the static scene (the glow list's own rules: no glow card, no piece
      // the tables say only shows), lit or not this frame
      if (i < glow_statics && (rec.flags & 16u) && !(rec.flags & 256u) && (rec.flags & 0x40000000u) == 0 && i < geometry_keys.size() &&
          (rec.px_pad & 0x1000u) == 0)
      {
        if (const uint32_t tris = fxrt::GeometryTriangles(i); tris)
        {
          gobj::Piece gp;
          gp.gi = i;
          gp.tris = tris;
          gp.key = geometry_keys[i];
          std::memcpy(gp.emis, rec.emis, sizeof(gp.emis));
          gp.flags = rec.flags;
          g_glow_static.push_back(gp);
        }
      }
      if (glow_lights && (rec.flags & 16u) && (census || !(rec.flags & 256u)) && (rec.flags & 0x40000000u) == 0 && i < geometry_keys.size() &&
          (census || (rec.px_pad & 0x1000u) == 0) && // (Mon 7 Dec: a piece the data tables say only shows is no light)
          glow_list.size() < 16384 && (census || !(rtxdi || nee) || i < fxrt::StaticGeometryCount()) &&
          !(nee && (rec.flags & (512u | 128u)) != 0))
      {
        const float lum = 0.2126f * rec.emis[0] + 0.7152f * rec.emis[1] + 0.0722f * rec.emis[2];
        uint32_t tris = fxrt::GeometryTriangles(i);
        if (tris == 0 && (census || (sign_objects && ((rec.flags >> 12) & 15u) != 0u)))
        {
          tris = fxrt::KeptObjectTriangles(i); // (Fri 18 Dec night, item D2) a sign Rare animates, an object of its own
        }
        ++glow_seen;
        glow_no_tris += tris ? 0u : 1u;
        glow_dark += lum > 0.0f ? 0u : 1u;
        if (lum > 0.0f && tris)
        {
          glow_list.push_back({i, tris, lum});
          if (keep_place)
          {
            s_glow_kept[i] = {geometry_keys[i], tris}; // (Fri 25 Dec, pdz_pt_nee_keep_place_Fri25Dec) it has a place in the list
          }
          if (census)
          {
            CensusPiece cp;
            cp.gi = i;
            cp.tris = tris;
            cp.key = geometry_keys[i];
            cp.card = (rec.flags & 256u) != 0;
            std::memcpy(cp.emis, rec.emis, sizeof(cp.emis));
            if (auto mt = mat_at; mt != g.mats.end())
            {
              cp.ps = mt->second.ps;
            }
            g_census_pieces.push_back(cp);
          }
        }
      }
      else if (census && (rec.flags & 0x40000000u) == 0 && i < geometry_keys.size() && glow_list.size() < 16384)
      {
        // (Mon 7 Dec, testing) the census: every other piece with a material too (where it is: the mirror ball, the bar's
        // metal), brightness 0 (the census's light rows leave it out)
        if (auto mt = mat_at; mt != g.mats.end())
        {
          if (const uint32_t tris = fxrt::GeometryTriangles(i); tris)
          {
            glow_list.push_back({i, tris, 0.0f});
            CensusPiece cp;
            cp.gi = i;
            cp.tris = tris;
            cp.key = geometry_keys[i];
            cp.ps = mt->second.ps;
            g_census_pieces.push_back(cp);
          }
        }
      }
      // (Fri 25 Dec, pdz_pt_nee_keep_place_Fri25Dec) A PIECE THAT HAS GONE DARK KEEPS ITS PLACE. A piece that was in the list and
      // gives no glow at all this frame (Rare's glow switched off, or its strength at nothing: a blinking strip light) stays in
      // it with brightness 0: it is never picked (its share of the picks is nothing), a cell that still remembers one of its
      // triangles gets no light from it and lets it fade, and every other piece's triangle numbers are what they were, so the
      // cache is not emptied. Only the same geometry with the same triangles; a piece that still glows but is out of the list
      // for another rule (the tables' "only shows", a card, glass) leaves it as before
      if (keep_place && (glow_list.empty() || glow_list.back().gi != i) && i < geometry_keys.size() && i < fxrt::StaticGeometryCount() &&
          glow_list.size() < 16384)
      {
        if (const auto kept = s_glow_kept.find(i); kept != s_glow_kept.end())
        {
          const bool gives_none = (rec.flags & 16u) == 0 || !(0.2126f * rec.emis[0] + 0.7152f * rec.emis[1] + 0.0722f * rec.emis[2] > 0.0f);
          const uint32_t tris = fxrt::GeometryTriangles(i);
          if (gives_none && tris != 0 && tris == kept->second.second && geometry_keys[i] == kept->second.first)
          {
            glow_list.push_back({i, tris, 0.0f});
            ++glow_kept_dark;
          }
          else
          {
            s_glow_kept.erase(kept);
          }
        }
      }
    }
    std::memcpy(static_cast<uint8_t *>(ms.cpu) + n * kMaterialBytes, slides, sizeof(slides));
    // (Sun 6 Dec) the glow list: a count, then per piece its geometry, triangles, the running share of all the pieces'
    // weight (brightness x triangles: a piece is picked by it) and its brightness. In geometry order (looked up by it)
    g.tables.glows = 0;
    g.tables.glow_count = 0;
    g.tables.nee_list = false;
    g.tables.nee_layout = 0;
    // (Mon 7 Dec, TRACK B, steps 4 and 5) the glow objects' buffer: given out while every piece it was built from is this
    // frame's still (the same geometry, the same triangles); its lights once they are measured
    g.tables.gobj = 0;
    g.tables.gobj_lights = g.tables.gobj_areas = false;
    if (glow_objects)
    {
      g_glow_static_frame = dev.frame_index();
      bool same = g_gobj_va != 0 && !g_gobj_built.empty();
      size_t at = 0;
      for (size_t j = 0; same && j < g_gobj_built.size(); ++j)
      {
        while (at < g_glow_static.size() && g_glow_static[at].gi < g_gobj_built[j].gi)
        {
          ++at;
        }
        same = at < g_glow_static.size() && g_glow_static[at].gi == g_gobj_built[j].gi && g_glow_static[at].key == g_gobj_built[j].key &&
               g_glow_static[at].tris == g_gobj_built[j].tris;
      }
      if (same)
      {
        g.tables.gobj = g_gobj_va;
        g.tables.gobj_lights = g_gobj_ready;
        g.tables.gobj_areas = g_gobj_ready && g_gobj_areas && LightAreasOn();
      }
    }
    if (!glow_list.empty())
    {
      double total = 0.0;
      for (const GlowPiece &p : glow_list)
      {
        total += double(p.lum) * p.tris;
      }
      UploadSlice gs = dev.Upload(16 + glow_list.size() * 20, 256); // (TRACK B: + each piece's first triangle number, the NEE cache's)
      if (gs.cpu && total > 0.0)
      {
        uint32_t *w = static_cast<uint32_t *>(gs.cpu);
        w[0] = uint32_t(glow_list.size());
        w[1] = w[2] = w[3] = 0;
        double run = 0.0;
        for (size_t j = 0; j < glow_list.size(); ++j)
        {
          run += double(glow_list[j].lum) * glow_list[j].tris;
          const float cdf = j + 1 == glow_list.size() ? 1.0f : float(run / total);
          w[4 + j * 4] = glow_list[j].gi;
          w[5 + j * 4] = glow_list[j].tris;
          std::memcpy(&w[6 + j * 4], &cdf, 4);
          std::memcpy(&w[7 + j * 4], &glow_list[j].lum, 4);
        }
        // (TRACK B: pdz_pt_nee_cache_Mon07Dec) a triangle's number: its piece's first number + its place in the piece
        uint32_t first = 0;
        uint64_t layout = 0xcbf29ce484222325ull;
        for (size_t j = 0; j < glow_list.size(); ++j)
        {
          w[4 + glow_list.size() * 4 + j] = first;
          first += glow_list[j].tris;
          layout = (layout ^ glow_list[j].gi) * 0x100000001b3ull;
          layout = (layout ^ glow_list[j].tris) * 0x100000001b3ull;
        }
        w[1] = first;
        g.tables.nee_list = nee && first != 0 && first < (1u << 27);
        g.tables.nee_layout = layout | 1ull;
        g.tables.glows = gs.gpu;
        g.tables.glow_count = uint32_t(glow_list.size());
      }
    }
    if (census)
    {
      g_census_list_frame = g.tables.glow_count == g_census_pieces.size() && g.tables.glows ? dev.frame_index() : ~0ull;
    }
    // (Sun 6 Dec) RTXDI's light list (offline/rtxdi_passes_Sun06Dec.hlsl reads it): this frame's lamps and glowing pieces,
    // each with the same light's place last frame and the other way round (identities: Rare's light number; the piece's
    // geometry key). Pick probabilities: half to the lamps (by Rare's colour x reach squared), half to the pieces (by
    // brightness x triangles); RTXDI then weighs each pick by its real light at the pixel, so these only steer the noise
    g.tables.rx_list = 0;
    g.tables.rx_lamps = g.tables.rx_tris = 0;
    // (not in the inset view: RTXDI runs for the main view only, and its last-frame lists must stay the main view's)
    if (rtxdi && !g_inset_view)
    {
      struct RxPiece
      {
        uint32_t gi, first, tris;
        uint64_t key;
        float lum;
        bool pick = true; // (TRACK B, step 6) in the power list's sums
      };
      static std::vector<uint64_t> s_lamp_keys_last;
      static std::vector<RxPiece> s_pieces_last;
      std::vector<uint64_t> lamp_keys(light_count, 0);
      for (size_t i = 0; i < light_count && i < g_world_light_keys.size(); ++i)
      {
        lamp_keys[i] = g_world_light_keys[i];
      }
      std::vector<RxPiece> pieces;
      uint32_t tris_all = 0;
      // (every piece of the glow list: the trace's first bounce leaves them all to RTXDI; the identity is the geometry
      // key and the piece's place in the static scene, as copies of one model share a key)
      for (const GlowPiece &p : glow_list)
      {
        bool is_static = false;
        const uint64_t key = fxrt::GeometryKeyOf(p.gi, &is_static);
        (void)is_static; // (the glow list holds static pieces only with RTXDI on)
        const uint64_t id = (key ^ (uint64_t(p.gi) + 1) * 0x9E3779B97F4A7C15ull) | 1ull;
        pieces.push_back({p.gi, tris_all, p.tris, id, p.lum});
        tris_all += p.tris;
      }
      std::vector<float> lamp_power(light_count, 0.0f);
      double lamp_sum = 0.0, piece_sum = 0.0;
      for (uint32_t i = 0; i < light_count; ++i)
      {
        const LightGpu &l = lights[i];
        if (l.pos[3] < 0.5f)
        {
          continue; // (Rare's fill lights are no light sources: PfLight gives them nothing)
        }
        const float reach = l.fall[0] < -1e-6f ? std::clamp(-l.fall[1] / l.fall[0], 1.0f, 20000.0f) : 2000.0f;
        lamp_power[i] = std::max(0.2126f * l.col[0] + 0.7152f * l.col[1] + 0.0722f * l.col[2], 0.0f) * reach * reach;
        // (Mon 7 Dec, part 2, pdz_pt_restir_di_Mon07Dec) a lamp in the data table: picked by the table's intensity (a point light's
        // power is 4 pi x its intensity; the hue's brightness, brightest channel 1, as PfLight lights it); the table's "no
        // light" is never picked (PfLight gives it nothing)
        if ((RestirDiOn() || RestirDi2On()) && data::LevelActive() && l.dir[3] != 0.0f) // (part 6: pdz_pt_restir_di2_Mon07Dec too)
        {
          float hue[3], top = 1e-6f;
          for (int c = 0; c < 3; ++c)
          {
            hue[c] = std::pow(std::max(l.col[c], 0.0f), std::max(LightExponent(), 1.0f));
            top = std::max(top, hue[c]);
          }
          lamp_power[i] = l.dir[3] < 0.0f ? 0.0f : l.dir[3] * (0.2126f * hue[0] + 0.7152f * hue[1] + 0.0722f * hue[2]) / top;
        }
        lamp_sum += lamp_power[i];
      }
      // (Mon 7 Dec, TRACK B, step 6: part 64 of pdz_pt_restir_di2_Mon07Dec) a piece of the glow objects is picked from its
      // area's list by the initial pass (RxAreaGlow), never by the power list (nor, through it, by the cells): it stays in
      // the list, as its triangles' light indices are what the reservoirs keep
      const bool by_area = RestirDi2On() && (RestirDi2Parts() & 64u) != 0 && g.tables.gobj && g.tables.gobj_areas;
      if (by_area)
      {
        size_t at = 0;
        for (RxPiece &p : pieces) // (both in geometry order)
        {
          while (at < g_gobj_built.size() && g_gobj_built[at].gi < p.gi)
          {
            ++at;
          }
          if (at < g_gobj_built.size() && g_gobj_built[at].gi == p.gi)
          {
            p.pick = false;
          }
          // (a glowing pane of glass or water that is no object's piece: no light either, as for the objects)
          if (p.gi < g_flag_words.size() && (g_flag_words[p.gi] & (512u | 128u)) != 0)
          {
            p.pick = false;
          }
        }
      }
      for (const RxPiece &p : pieces)
      {
        piece_sum += p.pick ? double(p.lum) * p.tris : 0.0;
      }
      const double lamp_share = lamp_sum > 0.0 ? (piece_sum > 0.0 ? 0.5 : 1.0) : 0.0, piece_share = 1.0 - lamp_share;
      std::unordered_map<uint64_t, uint32_t> lamp_last_at, piece_last_at, lamp_now_at, piece_now_at;
      for (uint32_t i = 0; i < s_lamp_keys_last.size(); ++i)
      {
        if (s_lamp_keys_last[i])
        {
          lamp_last_at.emplace(s_lamp_keys_last[i], i);
        }
      }
      for (uint32_t i = 0; i < s_pieces_last.size(); ++i)
      {
        piece_last_at.emplace(s_pieces_last[i].key, i);
      }
      for (uint32_t i = 0; i < light_count; ++i)
      {
        if (lamp_keys[i])
        {
          lamp_now_at.emplace(lamp_keys[i], i);
        }
      }
      for (uint32_t i = 0; i < pieces.size(); ++i)
      {
        piece_now_at.emplace(pieces[i].key, i);
      }
      const uint32_t nl = light_count, np = uint32_t(pieces.size()), nll = uint32_t(s_lamp_keys_last.size()),
                     npl = uint32_t(s_pieces_last.size());
      const uint32_t off_lamp = 64, off_piece = off_lamp + nl * 16, off_lamp_last = off_piece + np * 32, off_piece_last = off_lamp_last + nll * 4,
                     bytes = off_piece_last + npl * 16;
      UploadSlice rs = (nl + np) ? dev.Upload(bytes, 256) : UploadSlice{};
      if (rs.cpu)
      {
        uint8_t *b = static_cast<uint8_t *>(rs.cpu);
        auto u32 = [&](uint32_t at, uint32_t v) { std::memcpy(b + at, &v, 4); };
        auto f32 = [&](uint32_t at, float v) { std::memcpy(b + at, &v, 4); };
        std::memset(b, 0, bytes);
        uint32_t tris_last = 0;
        for (const RxPiece &p : s_pieces_last)
        {
          tris_last += p.tris;
        }
        const uint32_t head[10] = {nl, np, tris_all, nll, npl, tris_last, off_lamp, off_piece, off_lamp_last, off_piece_last};
        std::memcpy(b, head, sizeof(head));
        double run = 0.0;
        for (uint32_t i = 0; i < nl; ++i)
        {
          const double pr = lamp_sum > 0.0 ? lamp_share * lamp_power[i] / lamp_sum : 0.0;
          run += pr;
          const auto it = lamp_keys[i] ? lamp_last_at.find(lamp_keys[i]) : lamp_last_at.end();
          u32(off_lamp + i * 16, it != lamp_last_at.end() ? it->second : 0xFFFFFFFFu);
          f32(off_lamp + i * 16 + 4, float(pr));
          f32(off_lamp + i * 16 + 8, i + 1 == nl && np == 0 ? 1.0f : float(run));
        }
        for (uint32_t i = 0; i < np; ++i)
        {
          const RxPiece &p = pieces[i];
          const double pr = piece_sum > 0.0 && p.pick ? piece_share * double(p.lum) * p.tris / piece_sum : 0.0;
          run += pr;
          const auto it = piece_last_at.find(p.key);
          const bool same = it != piece_last_at.end() && s_pieces_last[it->second].tris == p.tris;
          const uint32_t at = off_piece + i * 32;
          u32(at, p.gi);
          u32(at + 4, p.first);
          u32(at + 8, p.tris);
          u32(at + 12, same ? it->second : 0xFFFFFFFFu);
          f32(at + 16, float(pr));
          f32(at + 20, i + 1 == np ? 1.0f : float(run));
          f32(at + 24, p.lum); // (Sun 6 Dec) Rare's glow strength of the piece (its material's), for the candidates' weights
        }
        for (uint32_t i = 0; i < nll; ++i)
        {
          const auto it = s_lamp_keys_last[i] ? lamp_now_at.find(s_lamp_keys_last[i]) : lamp_now_at.end();
          u32(off_lamp_last + i * 4, it != lamp_now_at.end() ? it->second : 0xFFFFFFFFu);
        }
        for (uint32_t i = 0; i < npl; ++i)
        {
          const RxPiece &p = s_pieces_last[i];
          const auto it = piece_now_at.find(p.key);
          const bool same = it != piece_now_at.end() && pieces[it->second].tris == p.tris;
          u32(off_piece_last + i * 16, p.first);
          u32(off_piece_last + i * 16 + 4, p.tris);
          u32(off_piece_last + i * 16 + 8, same ? it->second : 0xFFFFFFFFu);
        }
        g.tables.rx_list = rs.gpu;
        g.tables.rx_lamps = nl;
        g.tables.rx_tris = tris_all;
      }
      s_lamp_keys_last = std::move(lamp_keys);
      s_pieces_last = std::move(pieces);
      if (LogOn())
      {
        static uint32_t s_rl = 0;
        if (s_rl++ % 300 == 0)
        {
          REXLOG_INFO("pdz_pt_full: RTXDI lights: {} lamps ({} with an identity), {} glowing pieces ({} triangles) of the static scene",
                      nl, g_world_light_keys.size(), np, tris_all);
        }
      }
    }
    if (LogOn())
    {
      static uint32_t s_gt = 0;
      if (s_gt++ % 600 == 0 && !g_glow_tally.empty())
      {
        std::vector<std::pair<uint64_t, GlowTally>> v(g_glow_tally.begin(), g_glow_tally.end());
        std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.tris > b.second.tris; });
        std::string s;
        for (size_t j = 0; j < v.size() && j < 24; ++j)
        {
          s += fmt::format("; {:016X}: {} pieces, {} triangles, glow colour {:.2f} {:.2f} {:.2f}", v[j].first, v[j].second.pieces, v[j].second.tris,
                           v[j].second.col[0], v[j].second.col[1], v[j].second.col[2]);
        }
        REXLOG_INFO("pdz_pt_full: glowing materials of this frame, by Rare's program ({} programs, most triangles first; {} geometries with Rare's "
                    "multiplier as a plain strength by pdz_pt_glow_linear_Mon07Dec){}", v.size(), glow_linear_n, s);
      }
      g_glow_tally.clear();
    }
    if (glow_lights && LogOn())
    {
      static uint32_t s_gl = 0;
      if (s_gl++ % 300 == 0)
      {
        uint64_t tris = 0;
        for (const GlowPiece &p : glow_list)
        {
          tris += p.tris;
        }
        REXLOG_INFO("pdz_pt_full: glow lights: {} pieces listed ({} triangles) of {} glowing; {} without triangles, {} dark; geometries {}; {} "
                    "dark ones keep their place (pdz_pt_nee_keep_place_Fri25Dec)",
                    glow_list.size(), tris, glow_seen, glow_no_tris, glow_dark, n, glow_kept_dark);
      }
    }
    const bool full = textures >= kMaxTextures;
    // (Sat 5 Dec) the bump maps last: they take only the places the colours left in the table
    for (uint32_t i = 0; bumps && i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())) && textures < kMaxTextures; ++i)
    {
      auto bi = spec_word[i] != ~0u ? g_bumps.find(geometry_keys[i]) : g_bumps.end();
      // (a normal map only from a draw that gave one, and Rare's parallax one only while parallax is on)
      if (bi != g_bumps.end() && (!bi->second.has_main || (bi->second.from_parallax && ParallaxSign() == 0)))
      {
        bi = g_bumps.end();
      }
      const uint32_t at = bi != g_bumps.end() ? texture_index(bi->second.fetch) : 0xFFFFFFFFu;
      if (at != 0xFFFFFFFFu)
      {
        mg[i].spec_tex = spec_word[i] | ((at + 1u) << 16);
        // (Sun 6 Dec, B group 4) its detail normal map: table index + 1 (bits 0-10), swapped (11), scale x 16 (16-23), weight x 128 (24-31)
        if (bi->second.detail && REXCVAR_GET(pdz_pt_hit_detail_normals_Sun06Dec))
        {
          const uint32_t dt = texture_index(bi->second.dfetch);
          if (dt != 0xFFFFFFFFu && dt + 1u <= 0x7FFu && (mg[i].px_pad & 0x8000u) == 0u) // (Mon 7 Dec, part 2: not a delta layer's piece)
          {
            mg[i].px_pad = (mg[i].px_pad & 0x7000u) | (dt + 1u) | (bi->second.swap ? 0x800u : 0u) | (uint32_t(std::clamp(std::lround(bi->second.scale * 16.0f), 0l, 255l)) << 16) |
                           (uint32_t(std::clamp(std::lround(bi->second.weight * 128.0f), 0l, 255l)) << 24);
          }
        }
      }
    }
    // (Sun 6 Dec, B group 2) the gloss maps after the bump maps (the colours first)
    for (uint32_t i = 0; hit_gloss && i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())); ++i)
    {
      if (spec_word[i] == ~0u || (g_flag_words[i] & (128u | 0x40000000u)) != 0)
      {
        continue;
      }
      // (Tue 8 Dec, track A: THE CLUB HANG) a piece whose gloss is already a value (the data tables' delta layers write 255 in
      // bits 16-23) keeps it: the map's table index was OR-ed over that value, and with more than 255 textures in the table
      // (a big view, e.g. high above the club after a warp) the index pointed past the 1024 textures: the GPU hung (0x887A0006)
      if ((second_word[i] & 32u) != 0u)
      {
        continue;
      }
      const auto gl = g_gloss.find(geometry_keys[i]);
      if (gl == g_gloss.end() || gl->second.kind != 2)
      {
        continue;
      }
      const uint32_t at = texture_index(gl->second.fetch); // (0xFFFFFFFF: the table is full)
      if (at == 0xFFFFFFFFu || at + 1u > 0x7FFu)
      {
        ++gloss_maps_lost;
        continue;
      }
      mg[i].second_maps = (second_word[i] & 0x9Fu) | 32u | 64u | (gloss_from << 8) | ((at + 1u) << 16) | (uint32_t(gl->second.chan & 3u) << 27);
      ++gloss_maps;
    }
    // (Mon 7 Dec, p25) the owner's own roughness last (over Rare's gloss value or map): bit 31 = the main view's too
    for (uint32_t i = 0; i < std::min<uint32_t>(n, uint32_t(owner_n.size())); ++i)
    {
      if (owner_n[i] != 0u)
      {
        const uint32_t sm = mg[i].second_maps;
        const uint32_t from = (sm & 32u) ? (sm >> 8) & 255u : gloss_from;
        mg[i].second_maps = (sm & 0x9Fu) | 32u | (from << 8) | (uint32_t(owner_n[i]) << 16) | 0x80000000u;
      }
    }
    // (Tue 8 Dec, TRACK B, testing tool: pdz_pt_char_census_Tue08Dec) the record the rays get for each noted piece; the log
    // when the switch goes off
    if (const bool cc = CharCensusOn(); cc || g_char_was)
    {
      for (uint32_t i = 0; cc && i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())); ++i)
      {
        if (const auto cp = g_char_pieces.find(geometry_keys[i]); cp != g_char_pieces.end())
        {
          cp->second.rec = mg[i];
          cp->second.have_rec = true;
        }
      }
      if (!cc)
      {
        CharCensusLog();
      }
      g_char_was = cc;
    }
    if (LogOn() && REXCVAR_GET(pdz_pt_glass_breakable_Wed16Dec))
    {
      static uint32_t s_pane_cut = ~0u;
      if (s_pane_cut != pane_cut_n)
      {
        s_pane_cut = pane_cut_n;
        static uint32_t s_lines = 0;
        if (s_lines++ < 40)
        {
          REXLOG_INFO("pdz_pt_glass_breakable: {} of this frame's {} pieces are cut-out panes: their clear part is glass", pane_cut_n, n);
        }
      }
    }
    if (FrostedOn() && LogOn())
    {
      static uint32_t s_fr = 0;
      if (s_fr++ % 600 == 0)
      {
        REXLOG_INFO("pdz_pt_frosted_panes_Thu10Dec: {} of this frame's {} pieces are frosted panes", frosted_n, n);
      }
    }
    if (data::MetalCluePerPieceOn() && LogOn())
    {
      static uint32_t s_mc = 0;
      if (s_mc++ % 600 == 0)
      {
        REXLOG_INFO("pdz_pt_metal_clue_per_piece_Wed09Dec: {} of this frame's {} pieces are non-metals (their program is metal only by "
                    "the painted-reflection clue; Rare paints them below 0.9)", clue_unmetalled, n);
      }
    }
    if (chars_on && LogOn())
    {
      static uint32_t s_cl = 0;
      if (s_cl++ % 600 == 0)
      {
        REXLOG_INFO("pdz_pt_chars: {} of this frame's {} pieces have a row of the character materials table ({} pieces known); "
                    "{} coated (pdz_pt_char_coat_Wed09Dec {})", chars_applied, n, g_char_pieces.size(), chars_coated, chars::CoatMode());
      }
    }
    if (marble_on && LogOn())
    {
      static uint32_t s_ml = 0;
      if (s_ml++ % 600 == 0)
      {
        REXLOG_INFO("pdz_pt_marble: {} of this frame's {} pieces traced as marble (their colour texture is listed; roughness {:.2f} .. {:.2f})",
                    marble_n, n, REXCVAR_GET(pdz_pt_marble_rough_lo_Thu10Dec), REXCVAR_GET(pdz_pt_marble_rough_hi_Thu10Dec));
      }
    }
    if (chars_say)
    {
      REXLOG_INFO("pdz_pt_chars: rows this frame ({}):{}", chars_applied, chars_text);
    }
    if (!CharNamesWanted() && !g_char_pieces.empty())
    {
      g_char_pieces.clear(); // (nothing asks for them any more)
    }
    // (Sun 6 Dec, B group 3) the height maps last: the material pass's parallax, else the surface pass's
    const int32_t px_sign = ParallaxSign();
    uint32_t px_pieces = 0, px_lost = 0;
    for (uint32_t i = 0; px_sign != 0 && i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())); ++i)
    {
      if ((g_flag_words[i] & (128u | 256u | 512u | 0x40000000u)) != 0)
      {
        continue;
      }
      const uint8_t *hf = nullptr;
      uint32_t maps = 0, ch = 0;
      float sc = 0.0f, bi = 0.0f;
      if (const auto mi = g.mats.find(geometry_keys[i]); mi != g.mats.end() && mi->second.px)
      {
        hf = mi->second.px_fetch;
        maps = mi->second.px_maps;
        ch = mi->second.px_ch;
        sc = mi->second.px_scale;
        bi = mi->second.px_bias;
      }
      if (const auto pq = g_parallax.find(geometry_keys[i]); pq != g_parallax.end())
      {
        if (!hf)
        {
          hf = pq->second.fetch;
          ch = pq->second.ch;
          sc = pq->second.scale;
          bi = pq->second.bias;
        }
        maps |= pq->second.maps; // (the surface pass's normal / gloss maps move with it)
      }
      if (!hf || maps == 0)
      {
        continue;
      }
      const uint32_t at = texture_index(hf);
      if (at == 0xFFFFFFFFu || at + 1u > 0x7FFu)
      {
        ++px_lost;
        continue;
      }
      mg[i].px = (at + 1u) | ((ch & 3u) << 11) | (maps << 16) | (px_sign < 0 ? 0x80000000u : 0u);
      mg[i].px_scale = sc;
      mg[i].px_bias = bi;
      ++px_pieces;
    }
    for (const uint32_t i : lamp_glass_pieces) // (Fri 18 Dec night, item D2)
    {
      mg[i].px |= 0x04000000u;
    }
    // (Thu 17 Dec, the body coats) which coat a piece wears: bits 22-23 of the parallax word: 1 nails, 2 eyes, 3 lips (0 = none)
    {
      const bool nails = REXCVAR_GET(pdz_pt_nail_coat_Thu17Dec), eyes = REXCVAR_GET(pdz_pt_eye_coat_Thu17Dec), lips = REXCVAR_GET(pdz_pt_lip_coat_Thu17Dec);
      uint32_t worn[4] = {};
      for (uint32_t i = 0; (nails || eyes || lips) && i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())); ++i)
      {
        const auto bc = g_body_coat_keys.find(geometry_keys[i]);
        if (bc == g_body_coat_keys.end() || (g_flag_words[i] & (128u | 512u)) != 0u || g_flag_words[i] == 0x40000000u)
        {
          continue;
        }
        const bool own_view = (g_flag_words[i] & 1024u) != 0u;
        const uint32_t kind = !own_view && !PersonMesh(geometry_keys[i], frame) ? 0u : bc->second == 3 ? (nails ? 1u : 0u) : own_view ? 0u : bc->second == 2 ? (eyes ? 2u : 0u) : (lips ? 3u : 0u);
        mg[i].px |= kind << 22;
        ++worn[kind];
      }
      static uint64_t s_coat_said = 0;
      if ((nails || eyes || lips) && LogOn() && frame >= s_coat_said + 120)
      {
        s_coat_said = frame;
        REXLOG_INFO("pdz_pt_body_coat: pieces with nails {}, eyes {}, lips {} ({} meshes known)", worn[1], worn[2], worn[3], g_body_coat_keys.size());
      }
    }
    // (Fri 18 Dec, item C1) a piece Rare sways in the wind this frame: bit 29 of the parallax word (PtCandidateFar)
    g_cloth_asks = false;
    if (REXCVAR_GET(pdz_pt_cloth_self_Fri18Dec))
    {
      for (uint32_t i = 0; i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())); ++i)
      {
        if (geometry_keys[i] && fxrt::WindPiece(geometry_keys[i]))
        {
          mg[i].px |= 0x20000000u;
          g_cloth_asks = true;
        }
      }
    }
    // (Fri 18 Dec night, item B) a one-sided world piece of a level without rooms: bits 24 and 25 (PtSheetBehind). The traced scene's
    // triangles are in the world's right-handed space, where DXR calls the counter-clockwise side the front
    if (NoRooms())
    {
      std::lock_guard<std::mutex> lk(g_sheet_m);
      const bool turned = REXCVAR_GET(pdz_pt_sheet_back_Fri18Dec) == 2;
      for (uint32_t i = 0; i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())) && !g_sheets.empty(); ++i)
      {
        if (const auto it = geometry_keys[i] ? g_sheets.find(geometry_keys[i]) : g_sheets.end(); it != g_sheets.end())
        {
          mg[i].px |= 0x01000000u | (((it->second & 2u) != 0) != turned ? 0x02000000u : 0u);
        }
      }
    }
    // (Wed 16 Dec, part C) a character's or third-person gun's piece: bit 30 of the parallax word. Not the first-person gun (1024),
    // a pane (512), water (128) or a shadow-only piece
    if (PersonRuleOn())
    {
      uint32_t marked = 0, cut = 0;
      for (uint32_t i = 0; i < std::min<uint32_t>(n, uint32_t(geometry_keys.size())); ++i)
      {
        if ((g_flag_words[i] & (128u | 512u | 1024u)) == 0u && g_flag_words[i] != 0x40000000u && PersonMesh(geometry_keys[i], frame))
        {
          const bool a_gun = g_gun_keys.find(geometry_keys[i]) != g_gun_keys.end();
          mg[i].px |= 0x40000000u | (a_gun ? 0x10000000u : 0u); // (bit 28: a gun)
          // (Fri 18 Dec night, items E2 / E3) bit 27: a metal part of a character (belts and buckles; the necklace)
          if (const auto pm = a_gun ? g.mats.end() : g.mats.find(geometry_keys[i]); pm != g.mats.end())
          {
            bool metal_part = pm->second.ps == kBeltProgram;
            if (pm->second.ps == kStripProgram && pm->second.mode != 1)
            {
              const FetchDecoded sd = DecodeFetch(pm->second.fetch);
              metal_part = sd.type == 2 && sd.width == 128 && sd.height == 128 && sd.format == 19;
            }
            mg[i].px |= metal_part ? 0x08000000u : 0u;
            // (Sun 20 Dec) bit 13: skin and hair by Rare's own programs (every head, the hands; his hair strips); bit 14: strips of
            // jewellery; bit 15: a body whose one material holds bare skin and cloth (told apart by his highlight, texel by texel)
            mg[i].px |= !metal_part && (pm->second.ps == 0x213F58F0D6D315A9ull || pm->second.ps == kStripProgram) ? 0x2000u : 0u;
            mg[i].px |= metal_part && pm->second.ps == kStripProgram ? 0x4000u : 0u;
            mg[i].px |= pm->second.ps == 0xF1AC188800819068ull ? 0x8000u | (g_club_keys.find(geometry_keys[i]) != g_club_keys.end() ? 0x4000u : 0u) : 0u;
            // (Sat 19 Dec night, item B) bits 27 and 28 together: a head's piece with one even painted reflection: the lenses of
            // glasses, a jewel (the eyes' reflection lies behind a mask map)
            if (!metal_part && REXCVAR_GET(pdz_pt_lens_glass_Sat19Dec) && pm->second.env_kind == 0 && g_head_keys.find(geometry_keys[i]) != g_head_keys.end() &&
                std::max({pm->second.env_col[0], pm->second.env_col[1], pm->second.env_col[2]}) > 0.0f)
            {
              mg[i].px |= 0x18000000u;
            }
          }
          ++marked;
          cut += (g_flag_words[i] & 34u) == 34u ? 1u : 0u;
        }
      }
      static uint64_t s_person_said = 0;
      if (LogOn() && frame >= s_person_said + 600)
      {
        s_person_said = frame;
        REXLOG_INFO("pdz_pt_person: {} pieces of characters and third-person guns marked, {} of them cut-out (hair); {} meshes known", marked, cut,
                    g_person_keys.size());
      }
    }
    if (LogOn() && px_sign != 0)
    {
      static uint32_t s_px = 0;
      if (++s_px % 600u == 1u)
      {
        REXLOG_INFO("pdz_pt_full: Rare's parallax at hits: {} pieces, {} height maps not placed (table), of {} geometries", px_pieces, px_lost, n);
      }
    }
    if (LogOn() && hit_gloss)
    {
      static uint32_t s_gl = 0;
      if (++s_gl % 600u == 1u)
      {
        REXLOG_INFO("pdz_pt_full: Rare's gloss at hits: {} pieces by a value, {} by a map, {} maps not placed (table), of {} geometries",
                    gloss_values, gloss_maps, gloss_maps_lost, n);
      }
    }
    if (static bool s_full = false; full && !s_full)
    {
      s_full = true;
      REXLOG_WARN("pdz_pt_full: the traced scene's texture table is full ({}): some reflected surfaces are plain colours here", kMaxTextures);
    }
    std::memcpy(ls.cpu, lights.data(), lights.size() * kLightBytes);
    // (Thu 3 Dec) the projected light textures: a 3D texture each, at most kMaxCookies distinct ones a frame
    {
      static D3D12_CPU_DESCRIPTOR_HANDLE s_null3d{};
      if (!s_null3d.ptr)
      {
        s_null3d = dev.AllocStagingSrv();
        D3D12_SHADER_RESOURCE_VIEW_DESC nd{};
        nd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        nd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        nd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nd.Texture3D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(nullptr, &nd, s_null3d);
      }
      std::unordered_map<uint64_t, uint32_t> ck_index;
      // (Fri 11 Dec, features: pdz_pt_pattern_lerp_Fri11Dec) each pattern's layers (a stacked texture's; 0 = read as before),
      // for the tracer to blend the two layers around the pattern's place as Rare's own programs do (PfPattern)
      uint32_t ck_layers[kMaxCookies] = {};
      const bool pattern_lerp = REXCVAR_GET(pdz_pt_pattern_lerp_Fri11Dec) || Recommended("pdz_pt_pattern_lerp_Fri11Dec");
      uint32_t cookies = 0;
      LightGpu *lg = static_cast<LightGpu *>(ls.cpu);
      // (Wed 9 Dec, testing under pdz_pt_log) the frame's lamps by kind, once in 1200 frames: point / spot, and the pattern kind
      // (0 none, 1 projected, 2 every side, 3-4 flash sprites); which kind the Mansion's lanterns are (pdz_pt_lantern_candle_Wed09Dec)
      if (LogOn())
      {
        static uint64_t s_kinds_next = 0;
        if (dev.frame_index() >= s_kinds_next)
        {
          s_kinds_next = dev.frame_index() + 1200;
          uint32_t n[2][5] = {};
          for (size_t i = 0; i < lights.size(); ++i)
          {
            const int k = lg[i].ck[0] != 0.0f ? std::clamp(int(lg[i].ck[2] + 0.5f), 0, 4) : 0;
            ++n[lg[i].col[3] > 0.5f ? 1 : 0][k];
          }
          REXLOG_INFO("pdz_pt_full: lamps by kind this frame: point {} (plain {}, projected {}, every side {}, sprites {}/{}); spot {} (plain {}, projected {}, every side {})",
                      n[0][0] + n[0][1] + n[0][2] + n[0][3] + n[0][4], n[0][0], n[0][1], n[0][2], n[0][3], n[0][4],
                      n[1][0] + n[1][1] + n[1][2] + n[1][3] + n[1][4], n[1][0], n[1][1], n[1][2]);
        }
      }
      for (size_t i = 0; ckd.cpu.ptr && i < lights.size() && i < cookie_fetch.size(); ++i)
      {
        if (lg[i].ck[1] == -2.0f && lg[i].ck[0] == 0.0f)
        {
          // (Tue 22 Dec, E2) a sprite's mask: a plain 2D texture, its place in the materials' table + 1 (0 = none: the flipbook alone)
          const uint32_t mi = texture_index(cookie_fetch[i].b);
          lg[i].ck[0] = mi != 0xFFFFFFFFu ? float(mi + 1u) : 0.0f;
          lg[i].ck[1] = 0.0f;
          if (LogOn())
          {
            static std::vector<uint64_t> s_said; // (testing) each mask texture once: what it is, whether the trace can read it
            const uint64_t fk = XXH3_64bits(cookie_fetch[i].b, shadow::dev::kFetchConstantBytes) ^ (mi == 0xFFFFFFFFu ? 1ull : 0ull);
            if (s_said.size() < 24 && std::find(s_said.begin(), s_said.end(), fk) == s_said.end())
            {
              s_said.push_back(fk);
              const FetchDecoded fd = DecodeFetch(cookie_fetch[i].b);
              REXLOG_INFO("pdz_pt fx mask: a sprite's mask texture {}x{} format {} swizzle {:03X} clamp {} {} at {:08X}: weight {:.3f}, {}", fd.width, fd.height,
                          fd.format, fd.swizzle, fd.clamp_x, fd.clamp_y, fd.base_address, lg[i].m1[2], mi != 0xFFFFFFFFu ? "in the table" : "NO place in the table: the flipbook alone");
            }
          }
          continue;
        }
        if (lg[i].ck[0] >= 0.0f)
        {
          continue;
        }
        lg[i].ck[0] = 0.0f;
        ++g.w_ck_wanted;
        const uint64_t fk = XXH3_64bits(cookie_fetch[i].b, sizeof(cookie_fetch[i].b));
        uint32_t idx = 0xFFFFFFFFu;
        if (auto it = ck_index.find(fk); it != ck_index.end())
        {
          idx = it->second;
        }
        else
        {
          if (cookies < kMaxCookies)
          {
            // (Rare's patterns are stacked 2D textures read as volumes: the renderer's Texture3D copy of them)
            const FetchDecoded cfd = DecodeFetch(cookie_fetch[i].b);
            const TextureView v = cfd.dimension == 2 ? Textures::Get().Lookup(cfd) : Textures::Get().LookupVolume(cfd);
            static uint32_t s_said = 0;
            if (s_said < 4)
            {
              ++s_said;
              const FetchDecoded fd = DecodeFetch(cookie_fetch[i].b);
              REXLOG_INFO("pdz_pt_full: a light's projected texture: fetch dimension {} {}x{}x{} format {}; host texture {} (mirror {}, "
                          "dimension {}, depth {}, a volume copy {}), view {}",
                          fd.dimension, fd.width, fd.height, fd.depth, fd.format, v.texture != nullptr, v.texture ? v.texture->mirror : false,
                          v.texture ? v.texture->dimension : 0u, v.texture ? v.texture->depth : 0u, v.texture ? v.texture->volume_of_array : false,
                          v.srv.ptr != 0);
            }
            if (v.texture && v.srv.ptr && !v.texture->mirror && (v.texture->dimension == 2 || v.texture->volume_of_array))
            {
              idx = cookies++;
              ck_layers[idx] = pattern_lerp && v.texture->volume_of_array && v.texture->volume_layers > 1 ? std::min(v.texture->volume_layers, 64u) : 0u;
              D3D12_CPU_DESCRIPTOR_HANDLE dst = ckd.cpu;
              dst.ptr += SIZE_T(idx) * inc;
              dev.CopySrv(dst, v.srv);
            }
          }
          ck_index.emplace(fk, idx);
        }
        if (idx != 0xFFFFFFFFu)
        {
          lg[i].ck[0] = float(idx + 1u + 64u * ck_layers[idx]); // (+ 64 x its layers: PfPattern)
          ++g.w_cookies;
        }
        // (Sun 6 Dec, E regression, testing under pdz_pt_log) the sun's moving pattern (the last record): its picture as the
        // tracer reads it, at most once every 1200 frames while it is there
        if (i + 1 == lights.size() && g_fv.have_sun && LogOn())
        {
          static uint64_t s_next = 0;
          if (frame >= s_next)
          {
            s_next = frame + 1200;
            const FetchDecoded sfd = DecodeFetch(cookie_fetch[i].b);
            const TextureView sv = sfd.dimension == 2 ? Textures::Get().Lookup(sfd) : Textures::Get().LookupVolume(sfd);
            REXLOG_INFO("pdz_pt_full: the sun's moving pattern: fetch {:08X} dimension {} {}x{}x{} format {} mips {}-{}; host {} ({}x{}x{}, "
                        "{} mips, a volume copy {}, mirror {}); table slot {} of {} ({} patterns this frame); rows {:.4f} {:.4f} {:.4f} {:.4f}",
                        sfd.base_address, sfd.dimension, sfd.width, sfd.height, sfd.depth, sfd.format, sfd.mip_min_level, sfd.mip_max_level,
                        sv.texture != nullptr, sv.texture ? sv.texture->width : 0u, sv.texture ? sv.texture->height : 0u,
                        sv.texture ? sv.texture->depth : 0u, sv.texture ? sv.texture->mips : 0u, sv.texture ? sv.texture->volume_of_array : false,
                        sv.texture ? sv.texture->mirror : false, idx == 0xFFFFFFFFu ? -1 : int32_t(idx), kMaxCookies, cookies, g_fv.sun_rows[0],
                        g_fv.sun_rows[1], g_fv.sun_rows[2], g_fv.sun_rows[3]);
          }
        }
      }
      for (uint32_t i = cookies; ckd.cpu.ptr && i < kMaxCookies; ++i)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE dst = ckd.cpu;
        dst.ptr += SIZE_T(i) * inc;
        dev.CopySrv(dst, s_null3d);
      }
      g.tables.cookies = ckd.gpu;
    }
    if (lights.empty())
    {
      std::memset(ls.cpu, 0, kLightBytes);
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
    raw.Format = DXGI_FORMAT_R32_TYPELESS;
    raw.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    raw.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    raw.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
    raw.Buffer.FirstElement = (ms.gpu - ms.resource->GetGPUVirtualAddress()) / 4;
    raw.Buffer.NumElements = (n * kMaterialBytes + kSlides * kSlideBytes) / 4;
    dev.device()->CreateShaderResourceView(ms.resource, &raw, g.mat_srv[frame & 3]);
    raw.Buffer.FirstElement = (ls.gpu - ls.resource->GetGPUVirtualAddress()) / 4;
    raw.Buffer.NumElements = ln * kLightBytes / 4;
    dev.device()->CreateShaderResourceView(ls.resource, &raw, g.light_srv[frame & 3]);
    g.tables.textures = texd.gpu;
    if (!g_inset_view) // (Sat 5 Dec, night) the softness table is per material: the inset reads the main view's
    {
      SoftPick();
    }
    g.tables.materials = g.mat_srv[frame & 3];
    g.tables.lights = g.light_srv[frame & 3];
    g.tables.light_count = light_count;
    g.tables.grid = g.tables.grid_index = {};
    // (Thu 3 Dec) the light grid: for every cell of a box round all the lights' reach, the lights that reach it
    if (FullOn() && light_count > 0 && g.grid_srv[3].ptr && g.gidx_srv[3].ptr)
    {
      const auto t0 = std::chrono::steady_clock::now();
      float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
      std::vector<float> range(light_count);
      for (uint32_t i = 0; i < light_count; ++i)
      {
        const LightGpu &l = lights[i];
        range[i] = std::clamp(-l.fall[1] / l.fall[0], 1.0f, 60000.0f);
        if (l.dir[3] > 0.0f)
        {
          // (Mon 7 Dec, the lights table) an inverse-square light reaches as far as its table says (pos.w)
          range[i] = std::clamp(l.pos[3], 1.0f, 60000.0f);
        }
        for (int a = 0; a < 3; ++a)
        {
          lo[a] = std::min(lo[a], l.pos[a] - range[i]);
          hi[a] = std::max(hi[a], l.pos[a] + range[i]);
        }
      }
      // about 16,000 cells, cubes as far as the box allows (2 m at least)
      const float ext[3] = {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
      const float cell = std::max(200.0f, std::cbrt(std::max(ext[0] * ext[1] * ext[2], 1.0f) / 16000.0f));
      uint32_t dim[3];
      float inv[3];
      for (int a = 0; a < 3; ++a)
      {
        dim[a] = std::clamp<uint32_t>(uint32_t(std::ceil(ext[a] / cell)), 1u, 64u);
        inv[a] = float(dim[a]) / std::max(ext[a], 1.0f);
      }
      const uint32_t cells = dim[0] * dim[1] * dim[2];
      g.grid_cells.assign(size_t(cells) * 2, 0u);
      // two passes: count, then fill
      auto each = [&](auto &&fn, const uint8_t *only = nullptr) {
        for (uint32_t i = 0; i < light_count; ++i)
        {
          if (only && !only[i])
          {
            continue;
          }
          const LightGpu &l = lights[i];
          uint32_t c0[3], c1[3];
          for (int a = 0; a < 3; ++a)
          {
            c0[a] = uint32_t(std::clamp((l.pos[a] - range[i] - lo[a]) * inv[a], 0.0f, float(dim[a] - 1)));
            c1[a] = uint32_t(std::clamp((l.pos[a] + range[i] - lo[a]) * inv[a], 0.0f, float(dim[a] - 1)));
          }
          const float r2 = range[i] * range[i];
          for (uint32_t z = c0[2]; z <= c1[2]; ++z)
          {
            const float bz0 = lo[2] + float(z) / inv[2], bz1 = bz0 + 1.0f / inv[2];
            const float dz = l.pos[2] < bz0 ? bz0 - l.pos[2] : l.pos[2] > bz1 ? l.pos[2] - bz1 : 0.0f;
            for (uint32_t y = c0[1]; y <= c1[1]; ++y)
            {
              const float by0 = lo[1] + float(y) / inv[1], by1 = by0 + 1.0f / inv[1];
              const float dy = l.pos[1] < by0 ? by0 - l.pos[1] : l.pos[1] > by1 ? l.pos[1] - by1 : 0.0f;
              if (dz * dz + dy * dy > r2)
              {
                continue;
              }
              for (uint32_t x = c0[0]; x <= c1[0]; ++x)
              {
                const float bx0 = lo[0] + float(x) / inv[0], bx1 = bx0 + 1.0f / inv[0];
                const float dx = l.pos[0] < bx0 ? bx0 - l.pos[0] : l.pos[0] > bx1 ? l.pos[0] - bx1 : 0.0f;
                if (dz * dz + dy * dy + dx * dx <= r2)
                {
                  fn((z * dim[1] + y) * dim[0] + x, uint32_t(i));
                }
              }
            }
          }
        }
      };
      each([&](uint32_t c, uint32_t) { ++g.grid_cells[size_t(c) * 2 + 1]; });
      uint32_t total = 0, most = 0;
      bool flick_lists = false;
      for (uint32_t c = 0; c < cells; ++c)
      {
        g.grid_cells[size_t(c) * 2] = total;
        total += g.grid_cells[size_t(c) * 2 + 1];
        most = std::max(most, g.grid_cells[size_t(c) * 2 + 1]);
      }
      if (total > 0 && total < (8u << 20))
      {
        g.grid_index.resize(total);
        g.grid_fill.assign(cells, 0u);
        each([&](uint32_t c, uint32_t i) { g.grid_index[g.grid_cells[size_t(c) * 2] + g.grid_fill[c]++] = i; });
        // (Tue 8 Dec, TRACK B: pdz_pt_lamp_near_grid_Tue08Dec) behind the index list: the lamps' places in a hash grid of
        // 2.56 m cells (a bucket: where its lamps start in this buffer, in bytes, and how many; then the lamps' numbers)
        constexpr uint32_t kNearBuckets = 2048;
        constexpr float kNearCell = 256.0f;
        std::vector<uint32_t> near_tab;
        if (LampNearGridOn())
        {
          near_tab.assign(size_t(kNearBuckets) * 2 + light_count, 0u);
          auto bucket = [&](const float *q) {
            const int32_t cx = int32_t(std::floor(q[0] / kNearCell)), cy = int32_t(std::floor(q[1] / kNearCell)),
                          cz = int32_t(std::floor(q[2] / kNearCell));
            return ((uint32_t(cx) * 73856093u) ^ (uint32_t(cy) * 19349663u) ^ (uint32_t(cz) * 83492791u)) & (kNearBuckets - 1u);
          };
          for (uint32_t i = 0; i < light_count; ++i)
          {
            ++near_tab[size_t(bucket(lights[i].pos)) * 2 + 1];
          }
          uint32_t at = 0;
          for (uint32_t k = 0; k < kNearBuckets; ++k)
          {
            near_tab[size_t(k) * 2] = at;
            at += near_tab[size_t(k) * 2 + 1];
            near_tab[size_t(k) * 2 + 1] = 0;
          }
          for (uint32_t i = 0; i < light_count; ++i)
          {
            const uint32_t k = bucket(lights[i].pos);
            near_tab[size_t(kNearBuckets) * 2 + near_tab[size_t(k) * 2] + near_tab[size_t(k) * 2 + 1]++] = i;
          }
          for (uint32_t k = 0; k < kNearBuckets; ++k)
          {
            near_tab[size_t(k) * 2] = total * 4 + kNearBuckets * 8 + near_tab[size_t(k) * 2] * 4;
          }
        }
        // (Fri 25 Dec, pdz_pt_flicker_lists_Fri25Dec) behind the cells a second table of first / count: each cell's lamps that
        // flicker this frame, as kPfRrOut's PfFlickOf tells them (the signature in m2 with a factor, or ck.w's code), in the
        // order the cell's own list has them; their numbers go behind the index list (and the near grid). Only the flickering
        // lamps are walked again, so a frame with none costs one cleared table
        std::vector<uint32_t> flick_cells, flick_index;
        const bool want_lists = FlickerAfterRrOn() && REXCVAR_GET(pdz_pt_flicker_lists_Fri25Dec);
        if (want_lists)
        {
          const bool every = REXCVAR_GET(pdz_pt_flicker_every_lamp_Wed16Dec);
          std::vector<uint8_t> fl(light_count, uint8_t(0));
          uint32_t flickering = 0;
          for (uint32_t i = 0; i < light_count; ++i)
          {
            const LightGpu &l = lights[i];
            if (l.m2[0] == 1234.5f && l.m2[1] == -777.25f)
            {
              fl[i] = l.m2[3] != 0.0f ? 1 : 0;
            }
            else if (every)
            {
              const float cw = std::fabs(l.ck[3]);
              fl[i] = cw > 1.5f && cw < 2.5f && (cw - 2.0f) * 2.5f != 0.0f ? 1 : 0;
            }
            flickering += fl[i];
          }
          flick_cells.assign(size_t(cells) * 2, 0u);
          if (flickering)
          {
            each([&](uint32_t c, uint32_t) { ++flick_cells[size_t(c) * 2 + 1]; }, fl.data());
            uint32_t at = total + uint32_t(near_tab.size());
            for (uint32_t c = 0; c < cells; ++c)
            {
              flick_cells[size_t(c) * 2] = at;
              at += flick_cells[size_t(c) * 2 + 1];
              flick_cells[size_t(c) * 2 + 1] = 0;
            }
            flick_index.resize(at - total - uint32_t(near_tab.size()));
            const uint32_t base = total + uint32_t(near_tab.size());
            each([&](uint32_t c, uint32_t i) { flick_index[flick_cells[size_t(c) * 2] - base + flick_cells[size_t(c) * 2 + 1]++] = i; }, fl.data());
          }
        }
        const uint32_t head = 48, cell_bytes = head + cells * 8 + uint32_t(flick_cells.size()) * 4,
                       idx_bytes = total * 4 + uint32_t(near_tab.size()) * 4 + uint32_t(flick_index.size()) * 4;
        UploadSlice gs = dev.Upload(cell_bytes, 256), is = dev.Upload(idx_bytes, 256);
        if (gs.cpu && gs.resource && is.cpu && is.resource)
        {
          uint8_t *gp = static_cast<uint8_t *>(gs.cpu);
          std::memcpy(gp, lo, 12);
          std::memcpy(gp + 12, &dim[0], 4);
          std::memcpy(gp + 16, inv, 12);
          std::memcpy(gp + 28, &dim[1], 4);
          std::memcpy(gp + 32, &dim[2], 4);
          std::memset(gp + 36, 0, 12);
          if (!near_tab.empty())
          {
            const uint32_t near_at = total * 4, buckets = kNearBuckets;
            const float near_cell = kNearCell;
            std::memcpy(gp + 36, &near_at, 4);
            std::memcpy(gp + 40, &near_cell, 4);
            std::memcpy(gp + 44, &buckets, 4);
            std::memcpy(static_cast<uint8_t *>(is.cpu) + size_t(total) * 4, near_tab.data(), near_tab.size() * 4);
          }
          std::memcpy(gp + head, g.grid_cells.data(), size_t(cells) * 8);
          std::memcpy(is.cpu, g.grid_index.data(), size_t(total) * 4);
          if (!flick_cells.empty())
          {
            std::memcpy(gp + head + size_t(cells) * 8, flick_cells.data(), flick_cells.size() * 4);
            if (!flick_index.empty())
            {
              std::memcpy(static_cast<uint8_t *>(is.cpu) + size_t(total) * 4 + near_tab.size() * 4, flick_index.data(), flick_index.size() * 4);
            }
            flick_lists = true;
          }
          raw.Buffer.FirstElement = (gs.gpu - gs.resource->GetGPUVirtualAddress()) / 4;
          raw.Buffer.NumElements = cell_bytes / 4;
          dev.device()->CreateShaderResourceView(gs.resource, &raw, g.grid_srv[frame & 3]);
          raw.Buffer.FirstElement = (is.gpu - is.resource->GetGPUVirtualAddress()) / 4;
          raw.Buffer.NumElements = idx_bytes / 4;
          dev.device()->CreateShaderResourceView(is.resource, &raw, g.gidx_srv[frame & 3]);
          g.tables.grid = g.grid_srv[frame & 3];
          g.tables.grid_index = g.gidx_srv[frame & 3];
        }
      }
      if (!g_inset_view)
      {
        g_flick_lists_live.store(flick_lists, std::memory_order_relaxed);
      }
      ++g.w_grid_frames;
      g.w_grid_refs += total;
      g.w_grid_max = std::max<uint64_t>(g.w_grid_max, most);
      g.w_grid_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
      if (g.w_grid_frames >= 600)
      {
        if (LogOn())
        {
          REXLOG_INFO("pdz_pt_full: light grid, last {} frames: {} lights, {}x{}x{} cells of {:.0f} cm, {:.0f} light entries a "
                      "frame, most in one cell {}, {:.0f} us a frame on the render thread",
                      g.w_grid_frames, light_count, dim[0], dim[1], dim[2], cell, double(g.w_grid_refs) / g.w_grid_frames,
                      g.w_grid_max, double(g.w_grid_ns) / g.w_grid_frames / 1000.0);
        }
        g.w_grid_frames = 0;
        g.w_grid_refs = g.w_grid_max = g.w_grid_ns = 0;
      }
    }
    g.lights_used = lights;
    g.tables_ok = true;
    out = g.tables;
    if (LogOn())
    {
      ++g.w_frames;
      g.w_geos += geometry_keys.size();
      g.w_known += known;
      g.w_tex += tex;
      g.w_const += cst;
      g.w_textures += textures;
      g.w_lights += lights.size();
      g.w_bad_tex += bad;
      g.w_glows += glows;
      if (g.w_frames >= 600)
      {
        const double f = double(g.w_frames);
        REXLOG_INFO("pdz_pt: last {} frames, per frame: {:.0f} geometries, materials known {:.0f} ({:.1f} %: texture {:.0f}, constant "
                    "{:.0f}; texture not usable {:.0f}), {:.0f} distinct textures, {:.0f} local lights, {:.0f} material draws; "
                    "{} materials remembered; glowing geometries {:.0f}; lights with Rare's projected texture {:.0f} of {:.0f} that have one",
                    g.w_frames, g.w_geos / f, g.w_known / f, g.w_geos ? 100.0 * double(g.w_known) / double(g.w_geos) : 0.0,
                    g.w_tex / f, g.w_const / f, g.w_bad_tex / f, g.w_textures / f, g.w_lights / f, g.w_mat_draws / f, g.mats.size(), g.w_glows / f, g.w_cookies / f, g.w_ck_wanted / f);
        if (SecondSlotOn())
        {
          REXLOG_INFO("pdz_pt: second coordinates: {} geometries of this frame read a gloss map, a mask or a glow map with their own second "
                      "coordinate ({} programs in the table); {} of them read their COLOUR texture with the material pass's coordinate "
                      "(pieces known without a coordinate: {})", seconds, std::size(kPtSecond), colour_coords, g_no_coord.size());
        }
        REXLOG_INFO("pdz_pt: what a reflection's ray can meet this frame (depth {}): water {} geometries ({} with Rare's own mirror weight, "
                    "{} with a colour), glass panes {}, glow cards {} ({} with their picture)",
                    REXCVAR_GET(pdz_pt_refl_depth_Sat05Dec), seen6[0], seen6[1], seen6[2], seen6[3], seen6[4], seen6[5]);
        if (body_log)
        {
          std::string all;
          for (const auto &[ps, count] : strong_env)
          {
            all += fmt::format(" {:016X} x{}", ps, count);
          }
          REXLOG_INFO("pdz_pt: (testing) material programs that mirror at a weight of 0.9 or more this frame:{}", all.empty() ? " none" : all);
        }
        g.w_glows = g.w_cookies = g.w_ck_wanted = 0;
        g.w_frames = 0;
        g.w_geos = g.w_known = g.w_tex = g.w_const = g.w_textures = g.w_lights = g.w_mat_draws = g.w_bad_tex = 0;
      }
    }
    return true;
  }
} // namespace pdz::native::pt

// (Mon 7 Dec, part 3) pt_surface_probe_Mon07Dec.cpp's census switch
int32_t pdz::native::pt::surf::CensusWanted() { return pdz::native::pt::FullOn() ? REXCVAR_GET(pdz_pt_surface_census_Mon07Dec) : 0; }
