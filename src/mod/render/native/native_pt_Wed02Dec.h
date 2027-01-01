// Native renderer: the path-tracing experiment (Wed 2 Dec). OFF by default; every switch below is off and with all of
// them off nothing here runs (one test per draw).
//
// Built on the effects lab's ray-traced scene (native_fx_rt_Tue01Dec.h: the main view's depth-writing draws captured
// and built into one bottom-level structure a frame). What this adds:
//  - hit surfaces: each captured vertex keeps the texture coordinate of its G-buffer program's normal map (the mesh
//    UV); each captured draw gets the albedo of the same mesh in Rare's material pass (its texture, Rare's tint, or a
//    constant colour), matched by the draw's index / vertex buffers;
//  - Rare's lights at a hit: the sun (a shadow ray; Rare's own sun visibility where the hit is on screen), the
//    sky / ground fill, and the frame's local lights (Rare's colour, fall-off and spot cone);
//  - debug views of the hit surfaces (pdz_pt_debug_Wed02Dec);
//  - one bounce of that light into Rare's ambient term (pdz_pt_bounce_Wed02Dec), with a temporal and a spatial
//    filter of our own.
#pragma once
#include <functional>
#include <string>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <d3d12.h>

#include "../shadow_record.h"

namespace pdz::native
{
  class NativeDevice;
  struct NativeShader;
} // namespace pdz::native


#include "native_pt_lights_Fri04Dec.h"

namespace pdz::native::pt
{
  // Any path-tracing switch is on now.
  bool On();
  // A path-tracing switch was on when first asked (the ray-traced scene's capture is set up at start).
  bool WantedAtStart();
  int32_t DebugView();
  bool BounceOn();
  float BounceStrength();
  int32_t BounceRays();
  bool LogOn();
  // (Step 3) photo mode: the frames to gather (0 = off), and its end (the switch back to 0)
  int32_t PhotoFrames();
  void PhotoEnd();
  // (Step 4) the real-time test: the bounce with a reprojected history
  bool RealtimeOn();
  // (Thu 3 Dec) full path tracing (pdz_pt_full_Thu03Dec): Rare's whole diffuse light traced live, our own denoiser,
  // glossy reflections. Its settings, read by native_fx_Tue01Dec.cpp.
  bool FullOn();
  void LatchFrame(); // (Fri 18 Dec night) once a Swap, on the drawing thread: FullOn() keeps this answer for the whole picture
  bool FullWanted();        // (Wed 16 Dec, A1) the switch alone, whether or not the programs are ready
  bool ReadyFirstOn();
  bool StartBarOn(); // (Fri 18 Dec, item A: pdz_pt_start_bar_Fri18Dec)
  void HoldFull(bool hold); // (Wed 16 Dec, A1) Rare's own picture until the programs and pipelines are there
  void NoteFullAtStart(); // (Sat 5 Dec) the test key (Delete): see ToggleFullKey
  void ToggleFullKey();
  bool FullAtStart(); // (Sun 20 Dec night, B2) path tracing was on at the start (the toggles work only then)
  void OnPadR3(uint8_t *base, uint32_t user, uint32_t state); // pt_r3_toggle_Sun20Dec.cpp: R3 switches path tracing
  struct FullSettings
  {
    int32_t view = 0;          // 0 all, 1 direct only, 2 indirect only, 3 reflections only, 4 no reflections, 5 unfiltered
    bool refl_kind = false;
    bool refl_bumps = false;  // (Sat 5 Dec, testing) its bump maps against the game's own directions
    int32_t bounces = 2, light_samples = 2, history = 32, atrous = 4;
    float lamp_radius = 12.0f, fixture = 100.0f, sun_size = 0.02f, sky = 1.0f;
    float emissive = 1.0f, firefly = 8.0f, sigma = 4.0f;
    bool denoise = true, reflections = true;
    float refl_strength = 1.0f, refl_from = 24.0f, refl_mirror = 200.0f, refl_f0 = 0.5f;
    bool fixture_shadows = true; // (day) surfaces near a lamp shadow it unless they glow
    bool refl_denoise = true; // (day) the reflections' own temporal pass
    int32_t refl_part = 0; // (day) 0 both of Rare's terms, 1 its specular term only, 2 its environment term only

    int32_t refl_test = 0;    // (testing, part 6) the reflection pass's own test views (18, 19)
    bool refl_bold = false;   // (part 2) "bold": boosted specular term, clear coat on environment-term materials

    float refl_shiny = 48.0f;    // (Fri 4 Dec) "bold": Rare's exponent from which a surface counts as genuinely shiny
    bool sky_mask = false;        // (Fri 4 Dec) the sky's light by Rare's painted sky mask at the pixel
    bool exposure = true;        // (Fri 4 Dec) the traced light held at Rare's level (one factor for the picture)
    float exposure_rate = 0.05f; // its easing a frame
    bool exposure_seen = true; // it meters light times surface colour
    int32_t refl_depth = 0;   // (Sat 5 Dec, part 6) how many times a reflected ray is sent on with the whole material (0 = as before)
    int32_t refl_bounces = 1; // (day) 2 = one more mirror ray where the reflected ray lands on an environment-term material
    float indirect = 1.0f; // the indirect light's strength (1 = physical)
    bool normal_fix = true; // (day) the G-buffer normal's third part on its right side
    bool normal_step = true; // (Fri 4 Dec, part 4)
    int32_t proof = 0;      // (day) the proof log's anchor number (0 = off)
  };
  FullSettings Full();
  float BumpSign(); // (Sat 5 Dec) reflected surfaces have their bump maps: 0 off, 1 / -1 which way their up runs
  void NoteBump(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be);
  bool HitGlossOn(); // (Sun 6 Dec) surfaces met by rays have Rare's gloss (pdz_pt_hit_gloss_Sun06Dec)
  void NoteGloss(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be, const uint8_t *ps_constants_be);
  int32_t ParallaxSign(); // (Sun 6 Dec) surfaces met by rays have Rare's parallax: 0 off, 1 / -1 which way the frame's second axis runs
  void NoteParallax(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be);
  // (day) the static level scene (pdz_pt_full_static_level_Thu03Dec). The game side walks the level's rooms a few a
  // frame (transparency_water.cpp) and marks their draws; the renderer keeps them (native_fx_rt_Tue01Dec.cpp).
  bool StaticLevelOn();
  uint32_t StaticRoomsPerFrame();
  void SetNoRooms(bool on); // (Fri 18 Dec night, item B) the level has no room list (the Arena)
  bool NoRooms();
  void NoteSheet(uint64_t key, uint32_t su_sc_mode);
  bool SheetPiece(uint64_t key);
  void StaticLevelReset();              // game side: another level (or a restart): the scene is gathered again
  uint32_t StaticGeneration();
  void StaticScanDone(uint32_t swap_frame); // game side: the last rooms were recorded in this swap frame
  bool StaticScanIsDone();
  void SetStaticActive(bool on);        // renderer: the static scene is in the traced scene now
  void StaticBatchTaken();              // renderer: the batch marked now is in (or can never be)
  uint32_t StaticBatchesTaken();        // batches taken since the last StaticLevelReset
  void SetStaticFull();                 // renderer: no room for more (what is not in stays in the per-frame scene)
  // (day) Rare's model objects (pool slots 0..2499): the game side bumps a slot's change number when its object moves,
  // is freed or replaced; the renderer says which slots' objects it holds in the static scene.
  constexpr uint32_t kObjectSlots = 2500;
  void ObjectChanged(uint32_t index);
  uint32_t ObjectEpoch(uint32_t index);
  void SetObjectInScene(uint32_t index, bool in);
  bool ObjectInScene(uint32_t index);
  bool StaticFull();
  // (Sat 19 Dec night, A1) a named part of the level (its bit) is shown by the game now (written by the drawer's hook, read by the renderer)
  void SetNamedPartShown(uint32_t bit, bool shown);
  bool NamedPartShown(uint32_t bit);
  bool StaticActive();
  // (day, testing) the census of the main scene's draws by pixel program (pdz_pt_forward_census_Thu03Dec): what Rare
  // draws after its light pass (glass, water, particles, glow cards, beams) and with which textures and blending.
  bool CensusOn();
  void CensusDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, uint64_t vs_hash, uint32_t blend,
                  uint32_t depth, bool alpha_test, uint32_t count, uint32_t rt_count, uint32_t shape);
  // (day) Rare's alpha-tested geometry: the G-buffer draw of this geometry cuts out by alpha (leaves, fences)
  bool CutoutsOn();
  void NoteCutout(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be);
  void NotePaneSolid(uint64_t geometry_key, uint64_t ps_hash, bool cutout); // (Wed 16 Dec, B5)
  void NoteWaterfallDraw(uint64_t geometry_key); // (Wed 9 Dec, testing under pdz_pt_log) what the traced scene holds for the waterfall's mesh
  // (Sat 5 Dec, part 6) pieces Rare lays down as depth only and then draws blended by their texture's alpha (the renderer's thread)
  bool BlendedPiecesOn();
  // raw: the piece's geometry key (its depth draw's too); key: the late piece's own; taken: the traced scene took the draw
  void NoteBlendedPiece(uint64_t raw, uint64_t key, const uint8_t *fetch_be, uint64_t frame, bool taken, bool player);
  bool IsBlendedFamily(uint64_t ps_hash); // (p8) native_pt_blended_family_Sat05Dec.h
  bool AnyBlendedPieces();
  bool IsBlendedPiece(uint64_t raw, uint64_t frame); // its blended draw was taken in the last frames: leave the depth draw out
  // (Sat 5 Dec, part 6) glow scaled by the vertex program's table value (native_pt_glow_scaled_Sat05Dec.h); the renderer's thread
  struct GlowScaledVs;
  bool GunMirrorMotionOn(); // (Sat 5 Dec) the gun's reflection of the world: its own motion for the denoiser
  bool VaultMirrorOn(); // (batch 2) the one named exception: the Subway vault's wall panels stay mirrors
  bool GlowScaledOn();
  const GlowScaledVs *FindGlowScaledVs(uint64_t vs_hash);
  int GlowScaledProgramValue(uint64_t ps_hash); // the interpolator whose w the material program scales its glow by (-1: not one, or not used)
  bool LanternNear(const float pos[3], float reach); // (Mon 21 Dec night, C5) a living lantern object within reach cm of a place
  bool LampObjectSlot(uint32_t slot); // (Fri 18 Dec night, item G2) the model object in this pool slot is a lantern or a lamp by Rare's name
  const std::string &SayProgram(); // (Fri 18 Dec night, testing) pdz_pt_say_program_Fri18Dec
  bool GlowScaledLiveOn(); // (Fri 18 Dec night, item D2) pdz_pt_glow_scaled_live_Fri18Dec
  void SetGlowScaledUses(uint64_t geometry_key, std::vector<std::pair<uint32_t, uint32_t>> &&uses);
  int GlowScaledLive(uint64_t geometry_key, const uint8_t *table, float *value);
  int GlowScaledState(uint64_t geometry_key, uint32_t table_base, uint64_t frame, float *value);
  void SetGlowScaledState(uint64_t geometry_key, uint32_t table_base, uint64_t frame, int state, float value, uint64_t ps_hash, uint64_t vs_hash, uint32_t vertices);
  void ApplyGlowScaled(uint64_t geometry_key, uint64_t ps_hash, const uint8_t *fetch_be, const uint8_t *ps_constants_be, float scale);
  // (Sat 5 Dec, testing) glow scaled by the vertex program's table value (native_pt_glow_scaled_Sat05Dec.h)
  bool GlowScaledLogOn();
  bool IsGlowScaled(uint64_t ps_hash);
  bool GlowScaledNew(uint64_t geometry_key); // true once per piece (the renderer's thread)
  // (Sat 5 Dec, testing) how Rare draws each piece of the player's own body, logged once per piece and state
  bool BodyLogOn();
  void NoteBodyDraw(uint64_t ps_hash, uint64_t vs_hash, uint64_t geometry_key, uint32_t blend, uint32_t depthcontrol, uint32_t colorcontrol, uint32_t mode,
                    uint32_t alpha_func, float alpha_ref, bool alpha_to_mask, uint32_t rt_count, uint32_t count, uint32_t caller);
  // one of Rare's G-buffer programs that kill their pixels by a texture's alpha (generated table)
  bool IsCutoutProgram(uint64_t ps_hash);
  void NoteCapture(uint32_t alpha_func, float alpha_ref, bool alpha_to_mask, uint32_t rt_count, uint32_t blend, uint32_t colorcontrol);
  // (part 2) Rare's planar reflection view (water, mirror-like floors): the program's slot of it (-1 = not one, or off)
  int PlanarSlot(uint64_t ps_hash);
  int WaterPixelSlot(uint64_t ps_hash); // (part 5) the reflection's slot of a program to patch (native_hlslfix.h), -1 = none
  bool WaterPixelOn();
  bool WaterPlanarTooOn(); // (Mon 7 Dec) pdz_pt_water_planar_too_Mon07Dec: the traced planar view made with pixel water on too
  bool WaterMainDepthOn(); // (Sun 6 Dec, C) water over the whole main view with a depth surface of the picture's size
  bool PlanarJumpGuardOn(); // (Tue 8 Dec, step 1) pdz_pt_planar_jump_guard_Tue08Dec
  bool WaterTracedOn(); // (Tue 8 Dec, step 2) pdz_pt_water_traced_Tue08Dec
  bool WaterNoPlanarOn(); // (Tue 8 Dec, step 3) pdz_pt_water_no_planar_Tue08Dec
  bool WaterNormalWorldOn(); // (Thu 10 Dec night, TRACK B) pdz_pt_water_normal_world_Thu10Dec
  bool WaterPartViewOn(); // (Thu 10 Dec night, TRACK B) pdz_pt_water_part_view_Thu10Dec
  bool WaterThrough(uint64_t ps_hash); // (Fri 11 Dec, features) pdz_pt_water_through_Fri11Dec: this water program shows its bed
  bool SeaRareMix(uint64_t ps_hash); // (Sun 13 Dec overnight, Fix 4a) pdz_pt_sea_rare_mix_Sun13Dec
  bool SeaRareUv(uint64_t ps_hash);  // (Mon 14 Dec, Part 2) pdz_pt_sea_rare_uv_Mon14Dec
  bool WaterFresnelFor(uint64_t ps_hash); // the same for one program (Thu 17 Dec: pdz_pt_water_painted_fresnel_Thu17Dec)
  bool WaterFresnelOn(); // (Fri 11 Dec, features) pdz_pt_water_fresnel_Fri11Dec: water's own reflectance on its traced reflection
  // (Sat 5 Dec, evening) Rare's "depth first, then blended" pieces on every character, not only the player's body
  bool BlendedAllOn();
  // (Sat 5 Dec, evening, testing) pdz_pt_decal_log_Sat05Dec
  bool DecalLogOn();
  void NoteDecalDraw(uint64_t geometry_key, uint64_t ps_hash, bool surface, uint64_t frame, uint32_t blend, bool material_program);
  bool CutoutLive(uint64_t ps_hash, const uint8_t *ps_constants_be);
  void NoteSinglePassDraw(uint64_t ps_hash, uint32_t rt_count, uint32_t rt_w, uint32_t rt_h, uint32_t ds_w, uint32_t ds_h, float vp_w, float vp_h,
                          uint32_t depthcontrol, uint32_t blend); // (Sat 5 Dec, night, testing) // (Sat 5 Dec, evening) pdz_pt_single_pass_cut_Sat05Dec
  // (Sat 5 Dec, evening) the traced scene's second per-vertex slot (pdz_pt_second_slot_Sat05Dec)
  bool SecondSlotOn();
  int32_t SecondInterp(uint64_t ps_hash, uint64_t geometry_key, bool *every_frame);
  // (pdz_pt_colour_coord_Sat05Dec) the surface draw of a piece as the traced scene takes it: did it give a coordinate?
  void NoteSurfaceCoord(uint64_t geometry_key, uint64_t ps_hash);
  void NoteDepthOnly(uint64_t raw, uint64_t frame); // a depth-only draw of the main view (the renderer's thread)
  bool DepthOnlySeen(uint64_t raw, uint64_t frame);
  bool WaterfallOn();
  bool BareWaterOn(); // (Sat 19 Dec night) pdz_pt_water_bare_Sat19Dec
  bool ExposureRareEyeOn(); // (Thu 10 Dec) pdz_pt_exposure_rare_eye_Thu10Dec
  bool ExposureRareLampsOn(); // (Tue 15 Dec, item 8) pdz_pt_exposure_rare_lamps_Tue15Dec (tue.x bit 1024)
  float ExposureRareEyeRate();
  bool ShadowPiecesOn();
  int32_t CasterTexels(); // (Sat 5 Dec) pdz_pt_full_shadow_piece_texels_Sat05Dec
  void SetCastersWanted(bool on);
  bool DirectionalCasterProgram(uint64_t vs_hash);
  // (Fri 11 Dec, item 2d, testing) pdz_pt_wind_census_Fri11Dec: a draw into Rare's sun shadow map, or of the main view
  void NoteWindPiece(uint64_t key, uint64_t vs_hash, bool shadow_map, uint32_t reserved, uint32_t pt_info, uint32_t tris, uint64_t frame);
  void NoteSunCaster(uint64_t key, uint64_t frame); // (Tue 8 Dec) a piece Rare draws into its shadow map (pdz_pt_sun_rare_casters_Tue08Dec)
  std::string SunCasterText(uint64_t key); // (testing) the material readout's sun-caster part
  std::string PieceTextureText(uint64_t key); // (Thu 10 Dec) the material readout's colour-map part (its content key)
  void NoteSunViewPiece(uint64_t key, uint64_t frame); // (Tue 8 Dec) a piece Rare draws into the main view's depth
  // (Fri 4 Dec, part 4) Rare's glass: the mesh coordinate's interpolator of a glass program (-1: not one, or switched off); a
  // pane taken into this frame's traced scene; its painted reflection's slot while the traced one stands in (else -1)
  int GlassUv(uint64_t ps_hash);
  // (Wed 16 Dec, B5) GlassUv, or the same for a see-through draw (census, blend: the draw's) that Rare's list of breakable panes names
  int PaneUv(uint64_t ps_hash, uint32_t census, uint32_t blend);
  bool GlassRayShortOn(); // (Thu 17 Dec, D2) pdz_pt_glass_ray_short_Thu17Dec
  // which of these pieces can be a pane for the glass pass's ray (a pane, or the clear part of a breakable cut-out)
  bool AnyPane(const uint64_t *keys, size_t count);
  bool GlassPanesWanted(); // the level's list is read: pdz_pt_glass_breakable_Wed16Dec, or the log
  bool GlassLampPickOn();  // (B7) pdz_pt_glass_lamp_pick_Wed16Dec (wed.z bit 1)
  bool WaterStillGlass(uint64_t ps_hash); // (Sun 20 Dec, C1) one of the three in the glass table, with pdz_pt_water_not_glass_Sun20Dec off
  int WaterPaintedSlot(uint64_t ps_hash); // (B6) the painted reflection's slot of Rare's water without a live mirror view, -1 = not one
  bool WaterPaintedOn();                  // pdz_pt_water_painted_Wed16Dec
  // (Mon 7 Dec, TRACK B) hidden: the draw is one of Jo's hidden third-person body or the gun in its hands (capture only)
  void NoteGlass(uint64_t geometry_key, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be, bool hidden = false, bool gun = false);
  int GlassEnvSlotOff(uint64_t ps_hash);
  void GlassTraced(uint64_t frame); // the glass pass ran in this frame
  // the mirrored camera's projection as a draw of such a program has it (pixel constants c[50], c[51], c[53])
  void PlanarNote(NativeDevice &dev, const uint8_t *ps_constants_be, int kind = 0);
  int WaterSourceView();       // (Mon 7 Dec, part 5, testing) pdz_pt_water_source_view_Mon07Dec
  uint32_t WaterCountFrames(); // (Mon 7 Dec, part 5, testing) pdz_pt_water_count_frames_Mon07Dec
  struct PlanarRows
  {
    float a[4], b[4], w[4];
    uint64_t frame = ~0ull;
    bool have = false;
  };
  PlanarRows PlanarLast();
  // (Mon 7 Dec, p25) the material inspector (src/mod/pt_inspector_Mon07Dec.cpp): the traced pick under the crosshair (the
  // readout's, pdz_pt_material_readout_Mon07Dec on), and work done on the renderer's thread with it (the table's edits)
  struct InspectPick
  {
    bool have = false;
    uint64_t ps = 0, key = 0, frame = 0;
    float p[3] = {}, dist = 0.0f, albedo[3] = {}, expo = -1.0f, f0[3] = {}, env = 0.0f;
    int32_t surface = -2; // Rare's surface under the traced point (-2: not asked yet, -1: none)
    std::string last_set;
  };
  InspectPick InspectPickGet();
  uint32_t PiecesWithProgram(uint64_t ps); // (the renderer's thread: inside InspectDo)
  void InspectDo(std::function<void(const InspectPick &)> fn); // run on the renderer's thread at the next pick
  PlanarRows PlanarLastOf(int kind); // (part 5, testing) the rows the last draw of one kind carried (1 = traced pixel by pixel, 2 = kept from it)
  uint32_t PlanarSize();
  int PlanarDebug();
  bool NearTraceOn(); // (Fri 4 Dec) close surfaces are traced too
  bool SkyProbeOn();  // (Fri 4 Dec, testing)
  // a late piece that is a mirror surface (Rare's water): its geometry key (material flag 128)
  void NotePlanarSurface(uint64_t geometry_key);
  // (Sat 5 Dec) what Rare's water program gives that surface (its colour or colour texture, alpha, mirror weight), for
  // a ray that meets it; the colour texture's interpolator (0: none)
  void NoteWater(uint64_t geometry_key, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be);
  int WaterUv(uint64_t ps_hash);
  // (part 2, milestone C) one of Rare's glow cards: an additive draw of the level's own geometry in the late pass
  bool GlowCardsOn();
  void NoteGlowCard(uint64_t geometry_key, const shadow::DrawRecord &r, uint64_t ps_hash, uint32_t blend, uint32_t vertices, bool taken);
  // (day) flash lights: Rare's additive particle quads of this frame, taken as lights for the next trace
  bool FlashOn();
  bool FxQuadsOn(); // (part 5) reflections show Rare's light beams and glowing sprites
  bool AllConesPicture(); // (Wed 30 Dec, pdz_pt_all_cones_Wed30Dec) the main picture is path traced right now: Rare's cones at full size
  // (alpha_func, alpha_ref: Rare's alpha test of the draw, Wed 23 Dec)
  void FxQuads(NativeDevice &dev, const uint8_t *dev_ptr, const shadow::DrawRecord &r, uint64_t vs_hash, uint64_t ps_hash, uint32_t blend,
               const uint8_t *verts, uint32_t stride, uint32_t vertex_count, uint32_t alpha_func = 0, float alpha_ref = 0.0f);
  void FlashQuads(NativeDevice &dev, const uint8_t *base, const uint8_t *dev_ptr, const shadow::DrawRecord &r, uint64_t vs_hash,
                  uint32_t blend, uint32_t data, uint32_t stride, uint32_t vertex_count);
  // frames since a flash light was last in the list (the denoisers shorten their memory right after one); large = none
  uint32_t FlashAge();
  // (Sat 5 Dec) this frame's traced lights: [0] the level's, [1] flash lights, [2] their colours' sum, [3] the flash lights' sum
  void LightSums(float out[4]);
  float LightExponent(); // (Sat 5 Dec) Rare's screen values to light (0 = off)
  int32_t TurnLog(); // 0 off, 1 a line after each turn on the spot, 2 every frame as well
  const std::vector<uint32_t> &FrameFlags(); // (Sat 5 Dec, testing) the last built material records' flag words, by geometry
  // (day, testing) the flash probe (pdz_pt_flash_probe_Thu03Dec): a blended draw's vertices as they arrive
  bool FlashProbeOn();
  // (Sun 6 Dec, smoke check) Rare's sun / ambient pass drawn (plain or with its moving pattern): counted, and logged every
  // 600 frames with pdz_pt_log_Wed02Dec ("Rare's sun programs, last 600 frames")
  void NoteSunProgram(bool pattern, uint64_t frame);
  void FlashProbe(NativeDevice &dev, const uint8_t *base, const uint8_t *dev_ptr, const shadow::DrawRecord &r, uint64_t ps_hash,
                  uint64_t vs_hash, uint32_t blend, uint32_t depth, uint32_t prim, bool user_data, uint32_t data, uint32_t stride,
                  uint32_t vertex_count, uint32_t draw_count);
  // (day, testing) what is known of a geometry's material, as text (the proof probe's line)
  std::string MaterialText(uint64_t geometry_key);
  // (day) Rare's fake environment reflection (a sphere map) of this material program is replaced by the traced one:
  // its texture slot (the material pass binds nothing there: black), else -1.
  int EnvSlotOff(uint64_t ps_hash);
  bool ClothSelfOn(); // (Fri 18 Dec, item C1)
  bool PersonRuleOn(); // (Wed 16 Dec, part C) a character switch is on
  void NotePerson(uint64_t key, uint64_t frame, bool gun, bool head = false, bool club = false);
  bool ClubSlot(uint32_t slot); // (Sun 20 Dec; pt_objects_Thu03Dec.cpp)
  bool HeadSlot(uint32_t slot); // (Sat 19 Dec night; pt_objects_Thu03Dec.cpp)
  bool HeldGunSlot(uint32_t slot); // (Fri 18 Dec, item H; pt_objects_Thu03Dec.cpp)
  bool PersonKeepsPicture(uint64_t ps_hash, uint64_t key, uint64_t frame);
  bool RareViewSpace(); // (day) full path tracing runs in Rare's own view space (x with the screen)
  bool WholeLevelOn(); // (Thu 3 Dec) the main view draws the rooms round the camera too (the traced scene's reach)
  float WholeLevelMetres();
  // Rare's fog as its material programs apply it: saturate(view distance * out[0] + out[1]) (the last material draw's c[30])
  void Fog(float out[2]);
  void FogColour(float out[3]); // (day) Rare's fog colour (the last material draw's c[31])
  bool BehindCameraOn(); // (Thu 3 Dec) the scene keeps triangles behind the camera plane
  // (add-on) the photo mode's light sources: glowing surfaces emit (an estimate from Rare's picture), and Rare's fill
  // lights (no visible source) kept, halved or removed
  bool EmissiveOn();
  // the light list the last FrameTables uploaded: light i's view position and colour (false past its end)
  bool LightInfo(uint32_t i, float pos[3], float col[3]);
  float FillScale();

  // The interpolator a G-buffer program samples its normal map (else gloss / height map) with: the mesh UV the capture
  // records per vertex. 0 when the program is not in the table.
  uint32_t CaptureUv(uint64_t ps_hash);
  // The key of a draw's geometry: its index and vertex buffers and its range (the same mesh drawn in the G-buffer and
  // in the material pass has the same key).
  uint64_t GeometryKey(const shadow::DrawRecord &r);
  bool LayerLightAsBaseOn(); // (Tue 22 Dec night, T2 item B) pdz_pt_layer_light_as_base_Tue22Dec
  bool LayerGuideOn();       // (Tue 22 Dec night, T2 item B, part 2) pdz_pt_layer_guide_Tue22Dec
  // A pixel shader of Rare's material pass (in the generated table).
  bool IsMaterialProgram(uint64_t ps_hash);
  // At a material-pass draw: its albedo (texture fetch, tint, or constant colour) remembered under its geometry key.
  void OnMaterialDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be, uint64_t vs_hash,
                      const uint8_t *vs_constants_be);
  // At a local light draw (one of Rare's six light programs): this frame's light list.
  void OnLightDraw(NativeDevice &dev, const shadow::DrawRecord &r, uint64_t ps_hash, const uint8_t *ps_constants_be);

  constexpr uint32_t kMaxTextures = 1024;
  constexpr uint32_t kMaxLights = 512; // (was 64: the Mansion and the Nightclub filled it, lamps were lost; 256 too at the Nightclub)
  constexpr uint32_t kSlides = 15, kSlideBytes = 24; // (Sat 5 Dec) sliding pictures: behind the last material record
  constexpr uint32_t kMaterialBytes = 96; // (Sat 5 Dec, evening: + the second per-vertex slot's place and maps; Sun 6 Dec: + parallax)
  constexpr uint32_t kLightBytes = 128; // (Thu 3 Dec: + the projected texture's matrix)
  constexpr uint32_t kMaxAllLights = 2048; // (part 5) the traced list: every light of the level and the effects' own
  constexpr uint32_t kMaxCookies = 32;
  // This frame's tables for the path-tracing passes: the albedo textures (a GPU table of kMaxTextures SRVs), the
  // per-geometry material records and the light records (staging raw-buffer SRVs). Made once a frame.
  struct Tables
  {
    D3D12_GPU_DESCRIPTOR_HANDLE textures{};
    D3D12_GPU_DESCRIPTOR_HANDLE cookies{}; // (Thu 3 Dec) Rare's projected light textures (3D), kMaxCookies SRVs
    D3D12_CPU_DESCRIPTOR_HANDLE materials{}, lights{};
    D3D12_CPU_DESCRIPTOR_HANDLE grid{}, grid_index{}; // (Thu 3 Dec) the light grid (ptr 0 = none this frame)
    uint32_t light_count = 0;
    D3D12_GPU_VIRTUAL_ADDRESS glows = 0; // (Sun 6 Dec) Rare's glowing pieces as lights (pdz_pt_glow_lights_Sun06Dec); 0 = none
    uint32_t glow_count = 0;
    // (Mon 7 Dec, TRACK B: pdz_pt_nee_cache_Mon07Dec) the glow list is the NEE cache's (static level pieces, each piece's
    // first triangle number after the list); a hash of its pieces (the cache is emptied when it changes)
    bool nee_list = false;
    uint64_t nee_layout = 0;
    // (Sun 6 Dec) RTXDI's light list (pdz_pt_rtxdi_Sun06Dec; offline/rtxdi_passes_Sun06Dec.hlsl): lamps + the static level
    // scene's glowing triangles, with last frame's identities; 0 = none
    D3D12_GPU_VIRTUAL_ADDRESS rx_list = 0;
    uint32_t rx_lamps = 0, rx_tris = 0;
    // (Mon 7 Dec, TRACK B, steps 4 and 5) the glow objects' buffer (0 = none this frame), its lights on, its areas' lists on
    D3D12_GPU_VIRTUAL_ADDRESS gobj = 0;
    bool gobj_lights = false, gobj_areas = false;
  };
  // (part 5) Rare's painted reflection pictures: each has a place in the softness table (kSoftSlots), worked out once and
  // looked at again now and then. This frame's few to work out: {place, the texture's number in this frame's table}.
  constexpr uint32_t kSoftSlots = 256;
  constexpr uint32_t kSoftJobs = 33; // the most a frame
  uint32_t SoftJobs(uint32_t out[kSoftJobs][2]);
  void SoftTableLost(); // (Tue 15 Dec night) the table texture is new: work every picture out again
  // tags: of the last geometries, this frame's own (1 = the first-person gun and hands, 2 = the player's hidden body)
  bool FrameTables(NativeDevice &dev, const std::vector<uint64_t> &geometry_keys, const std::vector<uint8_t> &tags, Tables &out);
  bool GunOn();
  bool EdgeCheckOn();

  // (Thu 3 Dec, day) Rare's world-to-view matrix of a view's light pre-pass, noted where the game records that pass
  // (the hook on its sun / ambient routine) with the draw record counter at that moment, and looked up on the render
  // thread by a draw's own record number: the matrix the frame's picture was really drawn with, in step with the
  // recorded draws (the camera object in game memory can be a frame ahead).
  // view = rot * world + pos (rot: 3 rows of 3).
  struct ViewMatrix
  {
    float rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float pos[3] = {};
    bool have = false;
    uint32_t batch = 0; // the static level scene's batch of rooms marked in this frame (0 = none)
    std::shared_ptr<const lights::Set> lights; // (part 5) the level's lights, as the game had them for this frame
  };
  // (part 5) before a frame's tables are made: its view matrix, and the sun's pattern (3 rows of 4, its fetch constant)
  void SetFrame(const ViewMatrix &view, const float *sun_rows, const uint8_t *sun_fetch, const float c0[4]);
  // (Fri 11 Dec, item 2a) UNGATED log line when the traced sun goes dark / comes back (main view's trace pass, once a frame)
  void NoteSunState(const float *constants, uint64_t frame);
  int32_t SunChainLog(); // (Sat 12 Dec, testing) pdz_pt_sun_chain_log_Sat12Dec
  void NoteSunChain(uint64_t key, bool is_static, uint32_t flags, int32_t depth, uint32_t points, float dist_sum, uint64_t frame, uint32_t slot);
  void AskSlotDescribed(uint32_t slot1); // (pool slot + 1) the object watcher logs what the slot holds
  uint32_t SlotToDescribe(uint32_t n);
  bool SunBlockerLogOn();                                                              // (Fri 11 Dec, testing)
  void NoteSunBlocker(uint64_t key, bool is_static, uint32_t points, uint64_t frame); // (Fri 11 Dec, testing; key 0 = one probe)
  // (Sat 5 Dec, night) the inset view (pdz_pt_inset_Sat05Dec): its own light tables, in its own view, while it is traced
  bool InsetOn();
  bool SmallViewOn(); // (Sat 19 Dec night) Rare's shrunken view (the zip wire) is the main view
  bool LetterboxOn(); // (Sun 6 Dec) pdz_pt_letterbox_Sun06Dec
  void MarkLightsWanted(); // (Fri 25 Dec) pdz_pt_mark_lights_log_Fri25Dec: an F12 mark was taken
  bool LetterboxCopyBarsOn(); // (Tue 22 Dec, gold, D2) pdz_pt_letterbox_copy_bars_Tue22Dec
  int32_t LetterboxDirtyTest(); // (Tue 22 Dec, testing) pdz_test_letterbox_dirty_Tue22Dec
  bool RestirOn();    // (Sun 6 Dec) pdz_pt_restir_Sun06Dec
  bool LampShadowsOn();
  int CausticReach(); // (Sun 13 Dec overnight, Fix 4b test) pdz_pt_caustic_unshadowed_Sun13Dec
  bool CausticStrengthOn(); // (Sun 13 Dec overnight, Fix 4b) pdz_pt_caustic_reach_Sun13Dec
  bool LanternCandleOn(); // (Wed 9 Dec) pdz_pt_lantern_candle_Wed09Dec
  float LanternCandleCm(); // (Sun 6 Dec) pdz_pt_lamp_shadows_Sun06Dec
  int32_t LightCandidates(); // (Sun 6 Dec, I) pdz_pt_light_candidates_Sun06Dec (0 = every light of a cell)
  int32_t CharLamps();       // (Tue 8 Dec, TRACK B) pdz_pt_char_lamps_Tue08Dec: 1 moving models, 2 every surface seen first
  bool FillLightsOn();      // (Sun 6 Dec, CLUB) pdz_pt_fill_lights_Sun06Dec
  bool GlowWhereUnlitOn();  // (Sun 6 Dec, CLUB) pdz_pt_glow_where_unlit_Sun06Dec
  bool OneJoOn();           // (Sun 6 Dec, CLUB) pdz_pt_one_jo_Sun06Dec (pt_objects_Thu03Dec.cpp)
  bool RrGunOutOn();        // (Sun 6 Dec, GHOST) pdz_pt_rr_gun_out_Sun06Dec
  bool GunSteadyOn();
  bool Ultra5090On(); // (Mon 7 Dec, part 4) pdz_pt_preset_5090_ultra_Mon07Dec
  bool Recommended(); // (Mon 7 Dec, the owner 19:08) pdz_pt_recommended: every PROVEN + APPROVED switch of SWITCHES.md at once
  // (Wed 9 Dec) the preset for ONE switch: false when that switch is out of it (turned off in the game, or named in
  // pdz_pt_recommended_drop)
  bool Recommended(const char *name);
  std::string CensusDir(); // (Mon 14 Dec night) pdz_pt_census_dir_Mon14Dec
  bool RareFirstOn();  // (Mon 14 Dec night) pdz_pt_rare_first_Mon14Dec: our own look layers out of the preset
  bool TableKindsOn(); // (Mon 14 Dec night) the tables' material kinds apply (always without rare first)
  bool FogOnceOn(); // (Mon 7 Dec, part 4) pdz_pt_fog_once_Mon07Dec
  bool GuideMipOn(); // (Mon 7 Dec, part 4) pdz_pt_guide_mip_Mon07Dec
  int32_t PathsPerPixel();  // (Mon 7 Dec, part 4) pdz_pt_paths_Mon07Dec (native_pt_Wed02Dec.cpp): 1, 2 or 4       // (Mon 7 Dec, part 3, the ghost gun) pdz_pt_gun_steady_Mon07Dec (native_fx_Tue01Dec.cpp)
  int32_t BodyReflMinCm();  // (Sun 6 Dec, CLUB) pdz_pt_body_refl_min_cm_Sun06Dec
  bool RrGunMotionOn();     // (Sun 6 Dec, GHOST) pdz_pt_rr_gun_motion_Sun06Dec (native_fx_Tue01Dec.cpp)
  bool RrSpecAlbedoOn();    // (Sun 6 Dec, CLUB detail) pdz_pt_rr_spec_albedo_Sun06Dec (native_fx_Tue01Dec.cpp)
  bool GunMirrorGuidesOn(); // (Mon 7 Dec, part 2) pdz_pt_gun_mirror_guides_Mon07Dec (native_fx_Tue01Dec.cpp)
  bool PsrRadianceOn();     // (Mon 7 Dec, part 3) pdz_pt_psr_radiance_Mon07Dec (native_fx_Tue01Dec.cpp): bit 24 of a delta layer's detail word
  bool DeltaLayersOn();     // (Mon 7 Dec, part 2) pdz_pt_delta_layers_Mon07Dec (native_fx_Tue01Dec.cpp)
  bool RareHighlightOn();   // (Mon 7 Dec, track A chunk 4) pdz_pt_rare_highlight_Mon07Dec (native_pt_Wed02Dec.cpp)
  bool PlayerModelOn();     // (Mon 7 Dec, part 2) pdz_pt_player_model_Mon07Dec (pt_objects_Thu03Dec.cpp)
  bool HiddenItemsGlassOn(); // (Sun 13 Dec overnight, Fix 3) pdz_pt_hidden_items_glass_Sun13Dec (pt_objects_Thu03Dec.cpp)
  bool HiddenGlassOn();     // (Mon 7 Dec, TRACK B) pdz_pt_hidden_glass_Mon07Dec (pt_objects_Thu03Dec.cpp)
  bool GunGlassOn();        // (Wed 9 Dec, TRACK B) pdz_pt_gun_glass_Wed09Dec (pt_objects_Thu03Dec.cpp)
  bool PersonSoftPicture(uint64_t ps_hash, uint64_t key); // (Sun 20 Dec)
  bool GunPaneRare(uint64_t ps_hash, bool gun); // (Sun 20 Dec) pdz_pt_rcp_glass_rare_Sun20Dec
  bool RoundWindowPane(const shadow::DrawRecord &r, uint64_t ps_hash); // (Wed 23 Dec, item 3) pdz_pt_round_windows_Wed23Dec
  void GlassPieceLog(const shadow::DrawRecord &r, uint64_t ps_hash, uint64_t pane_key, uint32_t triangles, bool rare); // (testing) pdz_pt_glass_piece_log_Wed23Dec
  bool FirstPersonLockOn(); // (Tue 15 Dec night, 3.1) pdz_pt_first_person_lock_Tue15Dec (pt_objects_Thu03Dec.cpp)
  bool FirstPersonOutOn();  // (Tue 15 Dec, item 5) pdz_pt_first_person_out_Tue15Dec (pt_objects_Thu03Dec.cpp)
  bool GlassDepthWriteOn(); // (Wed 9 Dec, TRACK B) pdz_pt_glass_depth_write_Wed09Dec (pt_objects_Thu03Dec.cpp)
  bool ObjectPlaceForLog(uint32_t index, float at[3], uint32_t *model, uint32_t *forced, uint32_t *character); // (Mon 14 Dec, testing) pt_objects_Thu03Dec.cpp
  bool GlassRareOn(); // (Mon 14 Dec) pdz_pt_glass_rare_Mon14Dec: Rare's own glass, no traced glass layer (native_pt_Wed02Dec.cpp)
  bool CaseGlassOn();       // (Wed 9 Dec, TRACK B) pdz_pt_case_glass_Wed09Dec (pt_objects_Thu03Dec.cpp)
  bool ReflOnePathOn(); // (Mon 7 Dec, TRACK B, step 2) pdz_pt_refl_one_path_Mon07Dec
  bool WaterMaskOn();   // (Mon 7 Dec, TRACK B, step 2) pdz_pt_water_mask_Mon07Dec
  bool SharcOn();       // (Mon 7 Dec, TRACK B, step 3) pdz_pt_sharc_Mon07Dec: NVIDIA's SHaRC radiance cache
  bool SharcWanted();
  // (Mon 7 Dec, TRACK B, steps 4 and 5) one light per glowing object, a light list per area (native_pt_glow_objects_Mon07Dec.h)
  bool GlowObjectsOn(); // pdz_pt_glow_objects_Mon07Dec
  bool LightAreasOn();  // pdz_pt_light_areas_Mon07Dec (with the objects)
  uint32_t GlowObjectsTest(); // pdz_pt_glow_objects_test_Mon07Dec (testing: timing)
  // (Mon 7 Dec, TRACK B) RTX Remix's NEE cache for Rare's glowing triangles
  bool NeeCacheOn();       // pdz_pt_nee_cache_Mon07Dec
  uint32_t NeeCacheTest(); // pdz_pt_nee_cache_test_Mon07Dec (testing: which of Remix's parts are off)
  // (Mon 7 Dec, TRACK B) reflections the Remix way, and its Ray Reconstruction extras
  bool ReflLobeChoiceOn();  // pdz_pt_refl_lobe_choice_Mon07Dec
  bool ReflRouletteOn();    // pdz_pt_refl_roulette_Mon07Dec
  bool RrHitDistanceOn();   // pdz_pt_rr_hit_distance_Mon07Dec
  bool RrRoughDemodOn();    // pdz_pt_rr_rough_demod_Mon07Dec
  bool RrCombineAlbedoOn(); // pdz_pt_rr_combine_albedo_Mon07Dec
  bool FogShareOn(); // pdz_pt_fog_share_Sat12Dec
  bool ShareCapOn(); // pdz_pt_share_cap_Sun13Dec
  bool FlickerPaceOn(); // (Sun 13 Dec) pdz_pt_flicker_pace_Sun13Dec
  bool NearWindowOn(); // (Thu 17 Dec)
  bool NearDrawsOn(); // (Sun 13 Dec) pdz_pt_near_draws_Sun13Dec
  uint32_t WaterFrame(); // (Sun 13 Dec) pdz_pt_water_frame_Sun13Dec
  bool WaterPaintedRippleOn(uint64_t ps_hash); // (Sun 20 Dec, C1) pdz_pt_water_painted_ripple_Sun20Dec
  bool WaterRippleRareOn(); // (Mon 14 Dec night) pdz_pt_water_ripple_rare_Mon14Dec: the ripple at Rare's own strength
  uint32_t ReflSide(); // pdz_pt_refl_side_Sat12Dec: 0 as before, 1 never a side away from the eye, 2 Rare's direction
  bool RrOwnMotionOn();     // pdz_pt_motion_own_Tue08Dec (a moving model's motion by its own triangle's place last frame)
  bool GlassOneSampleOn();  // pdz_pt_glass_one_sample_Mon07Dec
  bool GlassLobeChoiceOn(); // pdz_pt_glass_lobe_choice_Mon07Dec
  bool GlassFresnelOn();    // (Fri 11 Dec, features) pdz_pt_glass_fresnel_Fri11Dec: a pane reflects by glass's own reflectance at least
  uint32_t LampFittingBits(); // (Thu 10 Dec) pdz_pt_lamp_fitting_once_Thu10Dec: rfl.w bit 8, the reach (cm) x 16
  uint32_t FireflyRemix();  // pdz_pt_firefly_remix_Mon07Dec (parts: 1 a bounced path, 2 a reflection, 4 what glass mirrors)
  uint32_t ReflCostTest();  // pdz_pt_refl_cost_test_Tue08Dec (testing: parts of a reflection's work left out)
  uint32_t CostTest();      // pdz_pt_cost_test_Tue08Dec (testing: parts of the later passes left out)
  bool NoiseModelsOn();     // pdz_pt_noise_models_Tue08Dec (testing: the noise measurement tells moving models' points apart)
  uint32_t GlassFlatMirror(); // pdz_pt_glass_flat_mirror_Tue08Dec (Rare's panes mirror by their flat face: no shards of the lamps)
  bool SmoothNormalsOn();   // pdz_pt_smooth_normals_Wed09Dec (the level's hits shaded with smooth corner normals)
  bool TerminatorOn();      // pdz_pt_terminator_Wed09Dec (Hanika's shadow terminator fix)
  uint32_t PolishBits(); // (Thu 10 Dec night, TRACK B) pdz_pt_polish_Thu10Dec (rf2.z bits 3-11)
  bool GlowKeptObjectsOn();
  bool PanePerObjectOn(); // (Sat 12 Dec, milestone 4) pdz_pt_pane_per_object_Sat12Dec // (Sat 12 Dec, milestone 6) pdz_pt_glow_kept_objects_Sat12Dec: kept objects' glowing pieces are in the glow list
  bool CoatPaintOn();   // (Fri 11 Dec night) pdz_pt_coat_paint_Fri11Dec (rf2.z value 65536)
  bool RarePictureOn(); // (Fri 11 Dec night) pdz_pt_rare_picture_Fri11Dec (rf2.z value 131072)
  bool CacheLiteOn();   // (Sat 12 Dec, performance) pdz_pt_cache_lite_Sat12Dec (rf2.y 3: the cache asked before the hit's material)
  bool CoatGlossOn();   // (Sat 12 Dec) pdz_pt_coat_gloss_Sat12Dec (rf2.z value 262144): the coat as sharp as Rare's gloss says
  bool CoatGloss2On();  // (Sun 13 Dec overnight, Fix 2) pdz_pt_coat_gloss2_Sun13Dec
  uint32_t TueBits(); // (Tue 15 Dec day) tue.x: the day job's switches (1 gilded per material)
  bool HighlightShadowOn(); // (Tue 15 Dec day, item 2) pdz_pt_highlight_shadow_Tue15Dec (tue.x bit 2, tue.y its least amount)
  float TueY();
  float TueZ();
  float TueW();
  bool NormalTrueZStored(); // (Wed 16 Dec evening, B4) the surface programs keep the whole third part of the direction (fixed at the start)
  bool NormalFineZStored(); // (Wed 30 Dec) ... finely, over its whole range (pdz_pt_normal_fine_z_Wed30Dec, fixed at the start)
  uint32_t WedX(); // (Wed 16 Dec day) wed: that day's switches (x lights / scene, y lamps / flicker, z glass / water, w characters)
  uint32_t WedY();
  uint32_t WedZ();
  uint32_t WedW();
  uint32_t FriX(); // (Fri 18 Dec) 1 pdz_pt_bounce_rare_level_Fri18Dec, 4 pdz_pt_lamp_glass_core_Fri18Dec
  bool GlowScaledMeanOn();
  uint32_t FriY();
  uint32_t FriYPass(bool trace_pass); // (Tue 22 Dec) FriY for one pass: the place blend only where the surface seen is shaded
  uint32_t FriZ();
  // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) the name of a development switch that is ON and whose bits the fixed set has
  // at 0 whatever the level or scene (frosted panes, ReSTIR, RTXDI, the glow lists, the noise measurement, the extra bounce
  // rays); nullptr = none is on. Asked once, at the start
  const char *FixedGateOpen();
  // on the calling thread alone: FullOn() answers what the switch says (the start's check runs while path tracing is still held off)
  void FullAsSwitch(bool on);
  uint32_t RoundBits(); // (Sat 26 Dec, the River rocks) the four switches of that job, for the passes' rnd.w
  uint32_t FriW();
  bool LaserAfterRrOn(); // (Tue 15 Dec day, item 3c) pdz_pt_laser_after_rr_Tue15Dec (tue.x bit 16, tue.w its test view)
  uint32_t RareRuleBits(); // (Mon 14 Dec night, RARE FIRST) rf2.w: 131072 weight, 262144 tint, lobe << 19, 2097152 hits
  bool SoftWholeOn();   // (Sun 13 Dec overnight, Fix 7) pdz_pt_soft_whole_Sun13Dec (rf2.w value 65536)
  bool CharCoatPhysical();  // (Wed 9 Dec, TRACK B) pdz_pt_char_coat_Wed09Dec 1: the character coat is a clear lacquer (rf2.z bit 4)
  bool FrostedOn(); // (Thu 10 Dec, TRACK C) pdz_pt_frosted_panes_Thu10Dec on this level (rf2.z bit 8: frosted panes let the light behind them through)
  int32_t BounceDarkExtra(); // (Thu 10 Dec, TRACK C) pdz_pt_bounce_dark_extra_Thu10Dec on this level (0 = off): extra bounce rays where no direct light
  bool LeafThroughOn();     // pdz_pt_leaf_through_Wed09Dec (Rare's foliage as thin translucent leaves)
  uint32_t ReflPartTest();  // pdz_pt_refl_part_test_Tue08Dec (testing: one part of the bounce at a reflected point alone)
  bool EyeRayShortOn();     // pdz_pt_eye_ray_short_Tue08Dec (the passes' own eye rays start just in front of the surface seen)
  bool SharcKeyNormalOn();  // pdz_pt_sharc_key_normal_Tue08Dec
  bool SharcDemodOn();      // pdz_pt_sharc_demod_Fri11Dec (TRACK C: the cache keeps arriving light)
  int SharcTest();          // pdz_pt_sharc_test_Fri11Dec (features, testing: the cache's light by source)
  float SharcScale();       // pdz_pt_sharc_scale_Fri11Dec (the cache's radiance scale, 5e4 as before)
  bool ReflFxChanceOn();    // pdz_pt_refl_fx_chance_Tue08Dec
  uint32_t ReflLightRis();  // pdz_pt_refl_light_ris_Tue08Dec (0 = off)
  bool FxBoxesOn();         // pdz_pt_fx_boxes_Tue08Dec
  namespace gobj
  {
    struct Piece;
  }
  // this frame's glowing pieces of the static scene (frame: the frame they were listed in), in geometry order
  const std::vector<gobj::Piece> &GlowStaticPieces(uint64_t &frame);
  // the objects' buffer and the pieces it was built from (null: none). ready: its lights can be used (measured); areas:
  // it holds the areas' lists. Each frame's tables give it out only while every one of its pieces is that frame's still
  void SetGlowObjectsBuffer(D3D12_GPU_VIRTUAL_ADDRESS va, const std::vector<gobj::Piece> *built, bool ready, bool areas);
  bool JoLogOn();           // (Mon 7 Dec, TRACK B, testing) pdz_pt_jo_log_Mon07Dec (pt_objects_Thu03Dec.cpp)
  bool RrBeforeTransparencyOn(); // (Mon 7 Dec) pdz_pt_rr_before_transparency_Mon07Dec (native_fx_Tue01Dec.cpp)
  bool SeeThroughLightOn();      // (Wed 16 Dec, B7) pdz_pt_seethrough_light_Wed16Dec (native_fx_Tue01Dec.cpp)
  bool RrParticlesOn();          // (Wed 9 Dec, TRACK B) pdz_pt_rr_particles_Wed09Dec (native_fx_Tue01Dec.cpp)
  bool BeforeSeeThroughWanted(); // (Wed 9 Dec, TRACK B) either of the two above: Rare's picture before its see-through layers is copied
  bool RrSpecOn();          // (Mon 7 Dec) pdz_pt_rr_spec_Mon07Dec: Ray Reconstruction inputs as NVIDIA's guide (native_fx_Tue01Dec.cpp)
  bool GlowOnePassOn();  // (Sun 6 Dec, I) pdz_pt_glow_one_pass_Sun06Dec
  int32_t LightProbe();                                  // (Sun 6 Dec, E, testing) pdz_pt_light_probe_Sun06Dec
  bool LevelLightsNow(std::vector<lights::Light> &out); // the level's placed lights in this frame's light-table order
  bool GlowLightsOn();  // (Sun 6 Dec) pdz_pt_glow_lights_Sun06Dec
  bool RtxdiOn();       // (Sun 6 Dec) pdz_pt_rtxdi_Sun06Dec (and the build has NVIDIA RTXDI)
  bool RestirDiOn();    // (Mon 7 Dec, part 2) pdz_pt_restir_di_Mon07Dec: RTXDI reading the data table, Remix's numbers
  uint32_t RtxdiCandidates(); // pdz_pt_rtxdi_candidates_Sun06Dec
  // (Mon 7 Dec, part 6) pdz_pt_restir_di2_Mon07Dec: ReSTIR DI done properly (offline/rtxdi2_passes_Mon07Dec.hlsl); its numbers;
  // its parts (testing): 1 light cells, 2 the surface's own direction, 4 shadow reuse, 8 glow map for candidates, 16 the power
  // list reweighed, 32 a new neighbour order every frame
  bool RestirDi2On();
  uint32_t RestirDi2Candidates();
  uint32_t RestirDi2History();
  float RestirDi2CellCm();
  uint32_t RestirDi2Parts();
  int32_t NoiseMeasure(); // (Mon 7 Dec, part 6, testing) pdz_pt_noise_measure_Mon07Dec: frames to measure (0 = off)
  int WaterVertexAlpha(uint64_t ps_hash); // (Sun 6 Dec) the interpolator whose w is a water program's per-vertex see-through value; -1 = none
  // (Mon 7 Dec, rebuild part 1, testing: pdz_pt_census_Mon07Dec) the level census for the data tables: every placed light,
  // every material program's own values and every glowing piece (where it is, how big, how bright), logged once a trigger
  int32_t CensusMon07Dec();
  uint32_t ReferenceRefl(); // (Tue 8 Dec, TRACK B) pdz_pt_reference_refl_Tue08Dec
  bool ReferenceOn(); // (Mon 7 Dec) pdz_pt_reference_Mon07Dec: no Ray Reconstruction, frames added up while the camera is still
  void SetCensusPiecesWanted(bool on); // the next FrameTables lists every glowing piece (glow cards too) in the glow list
  bool CensusPiecesWanted();
  // (Mon 7 Dec, part 3, testing tool) the crosshair readout and the picker (pdz_pt_material_readout_Mon07Dec,
  // pdz_pt_material_set_Mon07Dec), and the pick pass's geometries -> (program, piece)
  bool ReadoutWanted();
  int32_t MaterialSetWanted();
  void MaterialSetDone();
  void SetReadout(const std::string &text);
  std::string Readout();
  void PickGeometry(std::vector<std::pair<uint64_t, uint64_t>> &out);
  struct CensusPiece
  {
    uint32_t gi = 0, tris = 0;
    uint64_t key = 0, ps = 0;
    bool card = false;
    float emis[3] = {};
  };
  // the glow list FrameTables made for the census in frame `frame` (empty: none that frame), in the list's order
  const std::vector<CensusPiece> &CensusPieces(uint64_t &frame);
  void CensusLogMaterials(); // per material program: Rare's colour source, specular, exponent, environment and glow values
  // (Tue 8 Dec, TRACK B, testing tool: pdz_pt_char_census_Tue08Dec) the character materials census: the pool slots' model
  // names (the game's thread), each captured piece of a slot / a skinned model / the first-person gun (the renderer's thread)
  bool CharCensusOn();
  bool CharNamesWanted(); // the census, or a group of the character materials table (native_pt_chars_Tue08Dec.h) is on
  void CharCensusName(uint32_t slot, const std::string &name);
  void CharCensusNote(uint64_t key, uint32_t pt_info, uint32_t model, uint64_t vs, uint64_t gps, bool skinned, bool bones, bool first_person,
                      uint32_t triangles);
  void BeginInset(NativeDevice &dev);
  void EndInset();
  bool FollowLights(); // (Sat 5 Dec) Ray Reconstruction is told where a lamp's light moves
  bool FlickerAfterRrOn(); // (Thu 10 Dec) pdz_pt_lamp_flicker_after_rr_Thu10Dec
  bool FlickerLampZoneOn();
  int FlickerTest(); // (testing, T2 item C) pdz_pt_flicker_test_Wed23Dec // (Tue 22 Dec night, T2 item C) pdz_pt_flicker_lamp_zone_Tue22Dec
  bool FlickerStillOn(); // (Sun 13 Dec) pdz_pt_flicker_still_Sun13Dec
  bool FlickerFlatOn(); // (Sun 13 Dec) pdz_pt_flicker_flat_Sun13Dec
  bool FlickerShareOn(); // (Sun 13 Dec evening) pdz_pt_flicker_share_Sun13Dec
  bool NearCheapOn(); // (Sun 13 Dec overnight, Fix 1) pdz_pt_near_cheap_Sun13Dec
  bool GunPaneMotionOn();    // (Wed 16 Dec, 3.1) pdz_pt_gun_pane_motion_Wed16Dec
  bool RrSeeThroughNearOn(); // (Sun 13 Dec evening) pdz_pt_rr_seethrough_near_Sun13Dec
  bool AnimatedFollow(); // (Sat 5 Dec) pdz_pt_dlss_animated_Sat05Dec
  bool FollowPatterns(); // (Tue 8 Dec, track A) pdz_pt_rr_follow_patterns_Tue08Dec
  bool FollowSunPattern(); // (Tue 8 Dec, track A) pdz_pt_rr_follow_sun_pattern_Tue08Dec
  void NoteViewMatrix(uint32_t record_sequence, const float m[16], uint32_t batch, std::shared_ptr<const lights::Set> lights);
  ViewMatrix ViewMatrixFor(uint32_t record_sequence);
  // the view matrix Rare set for a draw into its planar reflection view (384x384): the mirrored camera
  struct PlanarView
  {
    ViewMatrix view;
    uint64_t frame = ~0ull;
    bool have = false;
  };
  void PlanarViewNote(NativeDevice &dev, uint32_t record_sequence);
  PlanarView PlanarViewLast();
} // namespace pdz::native::pt

// (Mon 7 Dec, rebuild part 3, testing tool) Rare's collision surface under traced pieces (pt_surface_probe_Mon07Dec.cpp: the
// game thread casts Rare's ray; native_fx_Tue01Dec.cpp: the pick pass finds the traced piece under screen points)
namespace pdz::native::pt::surf
{
  struct Ask
  {
    float p[3];   // a traced surface's place (world)
    float n[3];   // its facing (world, unit)
    uint64_t ps;  // its program
    uint64_t key; // its piece (geometry key)
    uint32_t tag; // 0 = the census, 1 = the crosshair readout
  };
  struct Answer
  {
    uint32_t tag;
    uint64_t ps, key;
    int32_t surface; // Rare's surface id, -1 = none within 20 cm
    float off;       // (cm) where Rare's surface lies along the facing from the traced place
  };
  void Asks(const Ask *a, size_t n);
  bool TakeAnswers(std::vector<Answer> &out);
  std::string SurfaceName(int32_t surface);
  int32_t CensusWanted(); // pdz_pt_surface_census_Mon07Dec (native_fx_Tue01Dec.cpp)
} // namespace pdz::native::pt::surf
