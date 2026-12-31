// (Mon 7 Dec, rebuild part 1) Full path tracing's per-level DATA TABLES (pdz_pt_data_tables_Mon07Dec, off): the decisions per
// light, per glowing piece and per material program that used to be global rules in code, read from files next to the exe
// (pt_data\nightclub_lights_Mon07Dec.toml, pt_data\materials_Mon07Dec.toml), each value approved by hand. Nothing here
// changes gameplay; the tables apply only while the level they were made for is loaded (checked by its lights).
#pragma once
#include <cstdint>
#include <vector>
#include <string>

namespace pdz::native::pt::data
{
  bool Wanted(); // the switch (the caller also needs full path tracing on)
  // the renderer's thread, once a frame before the lights are read: (re)loads the files when the switch has just come on
  void Refresh();
  struct LightRow
  {
    float pos[3] = {};
    float value = 0.0f; // > 0: intensity (light d cm away = value / d^2, linear); < 0: no light
    float reach = 0.0f; // (cm) where it has faded out (a smooth window over its last part), > 0
    // (part 3, pdz_pt_light_target_Mon07Dec) the intensity that gives Rare's own light where the lamp's light lands (Rare's
    // collision ray along its beam), and its reach; 0 = none in the table
    float value_target = 0.0f, reach_target = 0.0f;
    // (Tue 8 Dec, pdz_pt_light_target2_Tue08Dec) the same, matched past the lamp's own fitting (lanterns) and never at the
    // fade-out edge of Rare's reach (intensity_target2); 0 = none (the lamp keeps intensity_target)
    float value_target2 = 0.0f, reach_target2 = 0.0f;
    // (Wed 16 Dec, B1) the intensity that gives Rare's own light at the MIDDLE of its fade (where inverse square and Rare's curve
    // carry the most light), and its reach. edge = the first match landed past that middle and came out weaker (at the very end
    // Rare's light is 0: the Subway corridor's lamp was matched to nothing); open = the beam landed nowhere, so the lamp has no
    // match at all (the Subway's neon signs: a fifth of its matched neighbours)
    float value_mid = 0.0f, reach_mid = 0.0f;
    bool mid_edge = false, mid_open = false;
    bool handed_plain = false; // (Wed 16 Dec, B1) ... and Rare gives that surface no extra glow (multiplier 1): it is only painted
    bool handed = false; // (Wed 16 Dec, B1) switched off in favour of a large glowing surface, with no light of its own in the table
    // (Tue 8 Dec, pdz_pt_lamps_by_glow_Tue08Dec) a lamp the table hands to a large glowing surface (source "off", represents "a large
    // glowing surface"): its own strength if it gives light after all (the table's lamp_if_glow_dark), and its reach; 0 = none
    float value_glowlamp = 0.0f, reach_glowlamp = 0.0f;
    float window = 0.0f; // (Sun 20 Dec, C3) a window's lamp the table took for a fill light: its strength; 0 = no such row
    float aim[3] = {}; // the beam's way (world): a spot's cone axis, straight down for a lamp; 0 = none
    float reach_rare = 0.0f; // Rare's own reach (cm)
    // (Mon 7 Dec, p25: for the inspector's lights tab, read only) the table's id, Rare's kind and colour
    uint32_t id = 0;
    char kind[16] = {};
    float colour[3] = {};
    // (Thu 24 Dec, the clean tables: pdz_pt_live_light_data_Thu24Dec) a row with no place of its own: fp is a one-way fingerprint
    // of the light's rounded place (the level check and "is this still that light"); the place, colour, reach and aim are the
    // live light's. lantern_k: the lantern strength (pdz_pt_lantern_strength_Fri18Dec) is lantern_k x d x d, d from the live light's
    // reach: the part of it that was worked out from the colour the census saw, as a result of ours. any_place: a light that
    // moves a little and always had its row (no fingerprint check)
    bool by_fp = false, any_place = false;
    uint32_t fp = 0;
    // a light that MOVES (a searchlight, the mirror ball's lamp): the old rule gave it its row while it was within 10 cm of where
    // the census saw it. Kept as: one-way fingerprints of the 2.5 cm boxes of a fixed grid (it starts at 0) whose middles are
    // within those 10 cm. Nothing of the place itself is in the file
    bool by_cell = false;
    std::vector<uint32_t> cells; // sorted
    float lantern_k = 0.0f;
    float chk_lantern = 0.0f; // (TESTING) a full row: the same factor worked out from the table's own colour, for the comparison
  };
  // (part 3) every table light with a beam axis, for the lamp census (pdz_pt_light_census_Mon07Dec): id, place, axis, Rare's reach
  struct LightAim
  {
    uint32_t id = 0;
    float pos[3] = {}, aim[3] = {};
    float reach = 0.0f;
  };
  std::vector<LightAim> LightAims();
  // (Sun 20 Dec, C5) [[added_lamp]]: a lantern Rare placed without a lamp, with the values of his lamp at the same lantern elsewhere
  struct AddedLamp
  {
    uint32_t id = 0;
    float pos[3] = {}, colour[3] = {};
    float intensity = 0.0f, reach = 0.0f, reach_rare = 0.0f;
  };
  const std::vector<AddedLamp> &AddedLamps();
  bool LightTargetOn(); // pdz_pt_light_target_Mon07Dec
  bool LampMidEdgeOn(); // (Wed 16 Dec, B1) pdz_pt_lamp_mid_edge_Wed16Dec
  bool LampHandedOn();  // (Wed 16 Dec, B1) pdz_pt_lamp_handed_Wed16Dec
  bool LampHandedAllOn(); // (Wed 16 Dec, B1) pdz_pt_lamp_handed_all_Wed16Dec
  bool LampMidCurveOn(); // (Wed 16 Dec evening) pdz_pt_lamp_mid_curve_Wed16Dec
  bool LampMidOpenOn(); // (Wed 16 Dec, B1) pdz_pt_lamp_mid_open_Wed16Dec
  bool LightTarget2On(); // (Tue 8 Dec) pdz_pt_light_target2_Tue08Dec
  bool LampRareReachOn(); // (Tue 8 Dec) pdz_pt_lamp_rare_reach_Tue08Dec
  bool LampFlickerOn(); // (Tue 8 Dec) pdz_pt_lamp_flicker_Tue08Dec
  bool LampsByGlowOn(); // (Tue 8 Dec) pdz_pt_lamps_by_glow_Tue08Dec
  // a placed light by its id and place (within 10 cm), counted for the level check; nullptr: not in the table
  const LightRow *FindLight(uint32_t id, const float pos[3]);
  // (Thu 24 Dec, TESTING: pdz_test_clean_compare_Thu24Dec) both ways are loaded (pt_data and pt_data_full) and compared
  bool CompareOn();
  const LightRow *RefLight(uint32_t id, const float pos[3]); // the full table's row for this light (the old place rule); nullptr = none / not comparing
  void NoteLantern(uint32_t id, float old_value, float old_reach, float new_value, float new_reach); // the lantern strength, both ways
  void NoteCharacter(bool same, const std::string &text); // the characters table's lookup, both ways
  bool LiveDataOn(); // pdz_pt_live_light_data_Thu24Dec
  void EndLights(); // after a frame's lights: the level check (most of the table's lights were found)
  bool LevelActive(); // the table's level is the one loaded (last frame's lights)
  bool MpRowsActive(); // (Thu 10 Dec, TRACK B) no level's tables apply, the multiplayer coverage rows do (pdz_pt_coverage_rows_Thu10Dec)
  std::string ActiveLevel(); // (Mon 7 Dec, chunk 4) the name of the level whose tables apply ("" = none)
  float LevelSky(); // (chunk 4) the active lights table's [level] sky strength, -1 = none (used with pdz_pt_level_sky_Mon07Dec)
  struct GlowRow
  {
    float strength = 1.0f;
    bool seen_only_all = false;
  };
  const GlowRow *FindGlow(uint64_t ps_hash);
  bool SeenOnlyPiece(uint64_t geometry_key);
  float ShineRoughness(uint64_t geometry_key); // (Thu 10 Dec) pdz_pt_shine_rows_Thu10Dec: the piece's listed roughness, -1 = none
  enum class Kind : uint8_t
  {
    kKeep = 0,
    kDielectric = 1,
    kMetal = 3,
    kGlass = 4,
  };
  struct MaterialRow
  {
    Kind kind = Kind::kKeep;
    float f0[3] = {0.04f, 0.04f, 0.04f};
    float roughness = -1.0f; // < 0: Rare's exponent per piece
    // (Mon 7 Dec, part 2, pdz_pt_delta_layers_Mon07Dec) RTX Remix's primary surface replacement: 1 = a perfect mirror (f0 the
    // metal's), 2 = clear thin glass (ior), 0 = none; delta_min_gloss: only the texels whose Rare gloss exponent is at least this
    // (a window's frame is no glass)
    uint8_t delta = 0;
    float ior = 1.5f;
    float delta_min_gloss = 0.0f;
    // (Mon 7 Dec, part 3) the kind from Rare's own data (pdz_pt_rare_surfaces_Mon07Dec): what a bullet's impact on it plays
    // (Rare's collision surface: metal / glass / the rest), else Rare's painting; where it came from (shown by the readout);
    // The owner's own choice in the game (the picker, pdz_pt_material_set_Mon07Dec) wins over both
    Kind kind_rare = Kind::kKeep;
    Kind kind_owner = Kind::kKeep;
    char source[48] = {};
    char impact[48] = {};
    bool piece = false; // a row for one piece (its geometry key), not the whole program
    // (Mon 7 Dec, p25, the inspector) the owner's own roughness (shinier / duller in the game): wins over Rare's exponent on rays
    // that meet it, whatever the recipe; < 0 = none. pieces: how many geometries the census found with this program (-1: unknown)
    float roughness_owner = -1.0f;
    int32_t pieces = -1;
  };
  const MaterialRow *FindMaterial(uint64_t ps_hash);
  // (part 3) the piece's own row if the table has one, else its program's
  const MaterialRow *FindMaterial(uint64_t ps_hash, uint64_t geometry_key);
  const MaterialRow *FindPieceOnly(uint64_t geometry_key); // (part 3) a piece row alone, no program row
  // (part 3) the kind that applies: the owner's, then (switch on) Rare's own data, then the table's kind
  Kind KindOf(const MaterialRow &row);
  bool RareSurfacesOn();
  // (Wed 9 Dec, TRACK B) pdz_pt_metal_clue_per_piece_Wed09Dec; a program row whose metal kind comes only from the painted-reflection clue
  bool MetalCluePerPieceOn();
  bool MetalByClueOnly(const MaterialRow &row);
  // (part 3, testing tool) the owner's choice from the game written into the materials table (a dated backup first), then the
  // tables read again; piece = for that piece only. text: what was done, for the log and the readout
  bool SetKind(uint64_t ps_hash, uint64_t geometry_key, bool piece, Kind kind, std::string &text);
  // (Mon 7 Dec, p25, the inspector) one of the owner's own lines of a row (field = "kind_owner" / "roughness_owner"): set to value
  // (the text after '=', e.g. "\"metal\"" or "0.35"; empty = remove the line), a dated backup first, the tables read again.
  // previous: the line's value before (empty: there was none), for undo. A piece row is made when needed
  bool SetOwnerLine(uint64_t ps_hash, uint64_t geometry_key, bool piece, const std::string &field, const std::string &value,
                    std::string &previous, std::string &text);
  // (p25) the table's lights whose reach covers a place (world cm), nearest first, with their distance
  struct LightNear
  {
    LightRow row;
    float dist = 0.0f;
  };
  std::vector<LightNear> LightsNear(const float p[3], size_t most);
} // namespace pdz::native::pt::data
