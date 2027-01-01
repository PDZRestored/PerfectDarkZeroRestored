// native_pt_fixed_switches_Fri01Jan.h - (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) THE ONE TABLE of the switch words'
// fixed parts. The path tracing programs read their switches from the constant block C (native_fx_rt_Tue01Dec.cpp, kCommon). A
// switch that never changes in a released game (our own test and development switches at their release value, and the preset
// the Path tracing row switches on) is written into a second set of the five large programs as a number when the game is built,
// so the compiler and the graphics driver can leave out every branch that is never taken.
//
// ONE SOURCE, THREE READERS:
//   - the build (offline/pt_fixed_switches_Fri01Jan.py, called by pt_dxil_Sun06Dec.py) writes the fixed programs from the lines
//     between the two marks below;
//   - the game's start compares the words it would send with this table: equal = the fixed set, different = the live set;
//   - every pass compares the words it sends with this table: a difference is said once in the log (the fixed program goes on
//     with the value of the table).
// WHAT MAY BE HERE. In the public game no switch changes during play: F4 is closed, and the settings window writes four rows
// (Path tracing with its preset, DLSS, Frame generation) before the game starts. So a bit may be fixed when every term of it
// is a switch. It may NOT be fixed when it also holds the level, the room, the scene, the pass, the view or the frame: those
// stay live (kLive, or outside a kBits mask). When in doubt a bit stays live.
// THE GATES: a few bits are a development switch AND such a condition (frosted panes on the Mansion, ReSTIR in the main view's
// trace, the glow lists, the noise measurement, the extra bounce rays on listed levels). With the switch off, as in the
// release, the bit is 0 everywhere and is fixed at 0 here; the start asks each of these switches by name (pt::FixedGateOpen).
// The values are those of a released game with the Path tracing row on (read from the words of real runs, 1 Jan 2027).
// The census with every bit and switch was written beside the job's report (FIXED_SWITCHES_CENSUS_Fri01Jan.md).
// A CHANGED TABLE MUST BE MEASURED: this driver's compiler reacts to a program's shape. Part of these words fixed made the
// trace pass slower than none (6.9 -> 7.1 ms), all of them with ppx.w made it 4.7 ms.
//
// A line: {"word", its byte in the block, 'f' (four floats) or 'u' (four whole 32-bit numbers), {x, y, z, w}}; a component is
//   {kLive, 0, 0}          stays as the game sends it
//   {kWhole, 0, value}     the whole component is fixed: value = its 32 bits (a float's bit pattern for 'f')
//   {kBits, mask, value}   the bits of mask are fixed at value ('f': of the whole number the float carries), the others stay live
#pragma once
#include <cstdint>

namespace pdz::native::fixedsw
{
  enum : uint8_t { kLive = 0, kWhole = 1, kBits = 2 };
  struct Comp
  {
    uint8_t kind;
    uint32_t mask;
    uint32_t value;
  };
  struct Word
  {
    const char *name;
    uint16_t byte;
    char type;
    Comp c[4];
  };
  // A pass may keep a word of the table live in its own program (measured slower with it fixed). One line a pass between the two
  // marks:  // <pass>: <word> <word>   (pass = trace, reflect, mirror, glass or water). None today.
  // PDZ_FIXED_LIVE_BEGIN
  // PDZ_FIXED_LIVE_END
  inline constexpr Word kWords[] = {
      // PDZ_FIXED_TABLE_BEGIN
      // x y: ReSTIR (gate pdz_pt_restir_Sun06Dec); z: lamp shadows / lantern candle; w: the glow list (gates pdz_pt_glow_lights_Sun06Dec, RTXDI) + the caustic test
      {"rst", 560, 'f', {{kWhole, 0, 0x00000000u}, {kWhole, 0, 0x00000000u}, {kWhole, 0, 0x00000000u}, {kWhole, 0, 0x00000000u}}},
      // x: RTXDI's light (gate); y: light candidates 16 + 256 x character lamps 2; z: glow in one pass; w: all but bit 4 (one Jo: not in an inset view)
      {"rxo", 576, 'f', {{kWhole, 0, 0x00000000u}, {kWhole, 0, 0x44040000u}, {kWhole, 0, 0x00000000u}, {kBits, 0x00FFFFFBu, 0x00003208u}}},
      // x: paths a pixel; y LIVE (follows DLSS); z: fog once; w: the noise measurement's source + the extra bounce rays (gates pdz_pt_noise_measure_Mon07Dec, pdz_pt_bounce_dark_extra_Thu10Dec). THE TRACE PASS HANGS ON w: 6.7 -> 4.7 ms with it fixed
      {"ppx", 592, 'f', {{kWhole, 0, 0x3F800000u}, {kLive, 0, 0}, {kWhole, 0, 0x3F800000u}, {kWhole, 0, 0x00000000u}}},
      // x: reflections as one path; y: all but bit 1 (the masked water pass); z w: the glow objects (gate pdz_pt_glow_objects_Mon07Dec)
      {"trb", 608, 'f', {{kWhole, 0, 0x3F800000u}, {kBits, 0x00FFFFFEu, 0x0000001Eu}, {kWhole, 0, 0x00000000u}, {kWhole, 0, 0x00000000u}}},
      // x LIVE (the lamp cache is live in this pass, with its test bits); y z: 400 and 8, numbers in the code; w LIVE (a frame number)
      {"nee", 672, 'f', {{kLive, 0, 0}, {kWhole, 0, 0x43C80000u}, {kWhole, 0, 0x41000000u}, {kLive, 0, 0}}},
      // x: lobe choice; y: roulette; z: glass one sample + lobe choice + Fresnel; w: firefly limits 0, the lamp fitting asked once, 30 cm
      {"rfl", 688, 'f', {{kWhole, 0, 0x3F800000u}, {kWhole, 0, 0x3F800000u}, {kWhole, 0, 0x40E00000u}, {kWhole, 0, 0x43F40000u}}},
      // x: testing parts 0, effects' boxes, the short eye ray; y: the light cache's key; z: 0 (frosted panes: gate pdz_pt_frosted_panes_Thu10Dec; coats and polish out of the preset); w: light candidates 7, Rare's rules
      {"rf2", 704, 'f', {{kWhole, 0, 0x46802000u}, {kWhole, 0, 0x40400000u}, {kWhole, 0, 0x00000000u}, {kWhole, 0, 0x4A84000Eu}}},
      // x: the 15 Dec switches; y: the highlight rule's least amount 0.08; z w: testing, 0
      {"tue", 720, 'f', {{kWhole, 0, 0x4648FC00u}, {kWhole, 0, 0x3DA3D70Au}, {kWhole, 0, 0x00000000u}, {kWhole, 0, 0x00000000u}}},
      // x: all but bits 1 2 4 (the normals' third part: decided at the start with the picture buffers); y: all but 1, 8-15 (the lantern flame's measured size) and 65536 (this frame's flicker lists); z: glass lamps 0; w: characters 3
      {"wed", 736, 'u', {{kBits, 0xFFFFFFF8u, 0x00000018u}, {kBits, 0xFFFE00FEu, 0x0000000Eu}, {kWhole, 0, 0x00000000u}, {kWhole, 0, 0x00000003u}}},
      // x: all but 1, 2 (the bounced light's level by place: the level's buffer, this pass), 32 (the waterfall: the Mansion), 256 (swaying cloth in the scene); y: all but 4, 128 (a level without rooms), 256 (snow in the scene), 9-14 (per pass); z: 0; w: all but 16 (the round mirror: per pass)
      {"fri", 752, 'u', {{kBits, 0xFFFFFEDCu, 0x000006D0u}, {kBits, 0xFFFF807Bu, 0x0018007Bu}, {kWhole, 0, 0x00000000u}, {kBits, 0xFFFFFFEFu, 0x008DD7EFu}}},
      // w: bits 0-3, the depth's rounding; bits 4-23 LIVE (traced snow in the scene)
      {"rnd", 800, 'f', {{kLive, 0, 0}, {kLive, 0, 0}, {kLive, 0, 0}, {kBits, 0x0000000Fu, 0x0000000Fu}}},
      // PDZ_FIXED_TABLE_END
  };
  // The switches whose every bit above is fixed (and the preset itself): in a fixed start they do nothing, and F4 lists them
  // only under "show old" (pt_audit_Tue15Dec.cpp). To judge one of them: start with pdz_pt_fixed_switches_Fri01Jan off.
  inline constexpr const char *kBuiltIn[] = {
      "pdz_pt_back_sheet_Fri18Dec", "pdz_pt_body_refl_min_cm_Sun06Dec", "pdz_pt_bounce_dark_extra_Thu10Dec",
      "pdz_pt_bounce_dark_levels_Thu10Dec", "pdz_pt_bounce_learn_block_Fri25Dec", "pdz_pt_bounce_rare_lit_Fri18Dec",
      "pdz_pt_cache_lite_Sat12Dec", "pdz_pt_caustic_unshadowed_Sun13Dec", "pdz_pt_chain_metal_Sun20Dec",
      "pdz_pt_char_coat_Wed09Dec", "pdz_pt_char_gloss_room_Sat19Dec", "pdz_pt_char_lamps_Tue08Dec",
      "pdz_pt_char_mirror_Sun20Dec", "pdz_pt_char_rare_floor_Fri18Dec", "pdz_pt_char_rare_picture_Wed16Dec",
      "pdz_pt_char_real_strength_Fri18Dec", "pdz_pt_char_trace_room_Fri18Dec", "pdz_pt_char_under_hair_Fri18Dec",
      "pdz_pt_coat_gloss2_Sun13Dec", "pdz_pt_coat_gloss_Sat12Dec", "pdz_pt_coat_gloss_test_Sat12Dec",
      "pdz_pt_coat_mirror_Sun13Dec", "pdz_pt_coat_paint_Fri11Dec", "pdz_pt_cones_in_reflections_Wed30Dec",
      "pdz_pt_cost_test_Tue08Dec", "pdz_pt_exposure_rare_lamps_Tue15Dec", "pdz_pt_eye_cornea_Sat19Dec",
      "pdz_pt_eye_light_Sun20Dec", "pdz_pt_eye_ray_short_Tue08Dec", "pdz_pt_fill_lights_Sun06Dec",
      "pdz_pt_firefly_remix_Mon07Dec", "pdz_pt_flicker_every_lamp_Wed16Dec", "pdz_pt_flicker_lit_only_Tue15Dec",
      "pdz_pt_flicker_scale_Tue15Dec", "pdz_pt_flicker_shadowed_Wed16Dec", "pdz_pt_fog_once_Mon07Dec",
      "pdz_pt_frosted_levels_Thu10Dec", "pdz_pt_frosted_panes_Thu10Dec", "pdz_pt_frosted_pass_only_Tue22Dec",
      "pdz_pt_fx_boxes_Tue08Dec", "pdz_pt_fx_place_late_Fri01Jan", "pdz_pt_gilded_both_Tue15Dec",
      "pdz_pt_gilded_both_min_Tue15Dec", "pdz_pt_gilded_material_Tue15Dec", "pdz_pt_glass_all_lamps_Wed16Dec",
      "pdz_pt_glass_every_pixel_Wed16Dec", "pdz_pt_glass_flat_mirror_Tue08Dec", "pdz_pt_glass_fresnel_Fri11Dec",
      "pdz_pt_glass_lamp_pick_Wed16Dec", "pdz_pt_glass_lobe_choice_Mon07Dec", "pdz_pt_glass_mip_Wed16Dec",
      "pdz_pt_glass_one_sample_Mon07Dec", "pdz_pt_glow_lights_Sun06Dec", "pdz_pt_glow_objects_Mon07Dec",
      "pdz_pt_glow_objects_test_Mon07Dec", "pdz_pt_glow_one_pass_Sun06Dec", "pdz_pt_glow_where_unlit_Sun06Dec",
      "pdz_pt_gun_over_wall_Thu31Dec", "pdz_pt_gun_steady_Mon07Dec", "pdz_pt_hair_shadow_Wed16Dec",
      "pdz_pt_hand_self_Sun20Dec", "pdz_pt_hand_shadow_Sat19Dec", "pdz_pt_highlight_on_traced_Sat26Dec",
      "pdz_pt_highlight_shadow_Tue15Dec", "pdz_pt_highlight_shadow_min_Tue15Dec", "pdz_pt_highlight_shadow_test_Tue15Dec",
      "pdz_pt_lamp_fitting_cm_Thu10Dec", "pdz_pt_lamp_fitting_once_Thu10Dec", "pdz_pt_lamp_flicker_after_rr_Thu10Dec",
      "pdz_pt_lamp_glass_core_Fri18Dec", "pdz_pt_lamp_shadows_Sun06Dec", "pdz_pt_lantern_body_Tue15Dec",
      "pdz_pt_lantern_candle_Wed09Dec", "pdz_pt_lantern_candle_cm_Wed09Dec", "pdz_pt_lantern_rare_near_Wed23Dec",
      "pdz_pt_laser_after_rr_Tue15Dec", "pdz_pt_laser_after_rr_test_Tue15Dec", "pdz_pt_leaf_through_Wed09Dec",
      "pdz_pt_light_areas_Mon07Dec", "pdz_pt_light_candidates_Sun06Dec", "pdz_pt_lobe_share_Mon14Dec",
      "pdz_pt_motion_traced_Sat26Dec", "pdz_pt_noise_measure_Mon07Dec", "pdz_pt_noise_models_Tue08Dec",
      "pdz_pt_noise_part_Tue08Dec", "pdz_pt_own_gun_inside_Thu31Dec", "pdz_pt_own_gun_wall_cm_Thu31Dec",
      "pdz_pt_own_hair_Fri18Dec", "pdz_pt_past_leaves_Sat19Dec", "pdz_pt_patch_blend_Fri18Dec",
      "pdz_pt_paths_Mon07Dec", "pdz_pt_plc_test_Fri25Dec", "pdz_pt_polish_Thu10Dec",
      "pdz_pt_polish_all_Fri11Dec", "pdz_pt_polish_from_Thu10Dec", "pdz_pt_polish_rare_soft_Fri11Dec",
      "pdz_pt_preset_5090_ultra_Mon07Dec", "pdz_pt_rare_ambient_Thu17Dec", "pdz_pt_rare_chars_Mon14Dec",
      "pdz_pt_rare_first_Mon14Dec", "pdz_pt_rare_gilded_full_Mon14Dec", "pdz_pt_rare_hits_Mon14Dec",
      "pdz_pt_rare_picture_Fri11Dec", "pdz_pt_rare_shine_Tue15Dec", "pdz_pt_rare_shine_hits_Tue15Dec",
      "pdz_pt_rare_shine_soft_Tue15Dec", "pdz_pt_rare_weight_Mon14Dec", "pdz_pt_reference_Mon07Dec",
      "pdz_pt_reference_refl_Tue08Dec", "pdz_pt_refl_cost_test_Tue08Dec", "pdz_pt_refl_fx_chance_Tue08Dec",
      "pdz_pt_refl_light_ris_Tue08Dec", "pdz_pt_refl_lobe_choice_Mon07Dec", "pdz_pt_refl_one_path_Mon07Dec",
      "pdz_pt_refl_part_test_Tue08Dec", "pdz_pt_refl_rays_Mon14Dec", "pdz_pt_refl_roulette_Mon07Dec",
      "pdz_pt_refl_side_Sat12Dec", "pdz_pt_restir_Sun06Dec", "pdz_pt_restir_di2_Mon07Dec",
      "pdz_pt_restir_di_Mon07Dec", "pdz_pt_round_level_Sat26Dec", "pdz_pt_rr_gun_motion_Sun06Dec",
      "pdz_pt_rr_gun_out_Sun06Dec", "pdz_pt_rr_spec_albedo_Sun06Dec", "pdz_pt_rtxdi_Sun06Dec",
      "pdz_pt_sharc_key_normal_Tue08Dec", "pdz_pt_skin_no_room_Sun20Dec", "pdz_pt_smooth_normals_Wed09Dec",
      "pdz_pt_soft_whole_Sun13Dec", "pdz_pt_standin_cover_Fri18Dec", "pdz_pt_start_cutout_Sat26Dec",
      "pdz_pt_start_depth_round_Fri18Dec", "pdz_pt_start_on_traced_Fri18Dec", "pdz_pt_terminator_Wed09Dec",
      "pdz_pt_terminator_first_Sun20Dec", "pdz_pt_water_fog_once_Wed16Dec", "pdz_pt_water_frame_Sun13Dec",
      "pdz_pt_water_normal_world_Thu10Dec", "pdz_pt_water_ripple_rare_Mon14Dec", "pdz_pt_water_sky_fog_Sun20Dec",
      "pdz_pt_zoom_own_motion_Sun20Dec", "pdz_test_pt_guide_pieces_Fri25Dec", "pdz_test_water_fog_Mon21Dec",
      "pdz_pt_recommended", "pdz_pt_recommended_drop",
  };
} // namespace pdz::native::fixedsw
