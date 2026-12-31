// (Mon 7 Dec, rebuild part 1) Full path tracing's per-level data tables: see native_pt_data_Mon07Dec.h.
#include "native_pt_data_Mon07Dec.h"
#include "native_pt_keymap_Thu17Dec.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <cstring>
#include <cmath>
#include <optional>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <cstdio>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <toml++/toml.hpp>

REXCVAR_DEFINE_BOOL(pdz_pt_data_tables_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 1; chunk 4: one set per level): the level's data tables (pt_data folder beside the exe) decide, per "
                    "light, per glowing piece and per material: which light is the source (one per real light), how strong each "
                    "is (Remix's conversion of Rare's own light), which glowing pieces only show, and which materials are "
                    "physical (dielectric / metal). Off = today's rules. Turn off and on again to re-read the files")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_light_target_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 3), with pdz_pt_data_tables_Mon07Dec: each lamp's strength set so that where its "
                    "light lands (the floor under a ceiling lamp, found with Rare's own collision ray along its beam) it gives exactly "
                    "Rare's own light there (the lights table's intensity_target). Off = the strength fitted near the lamp (Remix's "
                    "conversion), which leaves floors 3 m below a lamp several times darker than the original")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_light_target2_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, chunk 4), with pdz_pt_light_target_Mon07Dec: lamps the first match left at today's "
                    "strength or switched nearly off get the lights table's intensity_target2: a lantern's light matched where it "
                    "lands past the lantern's own body (Rare's ray went on past the first surface within 60 cm of the lamp), and a "
                    "lamp whose beam landed at the fade-out edge of Rare's reach matched at the middle of its fade instead. Off = "
                    "intensity_target only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 8 Dec, track A, the owner 21:42 / 21:43: Mansion bridge and courtyard flooded warm, "match Rare's intent") a table lamp's
// traced light fades over its last part to nothing at the table's reach, up to 1.5 x Rare's own reach: warm lamps reach walls
// Rare's never touch and the pools merge. With this, it ends at Rare's own reach (the game's light record, where Rare's linear
// window reaches 0): inverse square, windowed by (1 - (d / reach)^4)^2 (the usual light-radius window), so pools stay pools.
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_mid_edge_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B1), with pdz_pt_light_target_Mon07Dec: a lamp whose beam lands in the far half of "
                    "Rare's fade is matched to Rare's own light at the middle of that fade, never weaker (matched at the very end, where "
                    "Rare's light is 0, the lamp was switched off: the Subway's narrow corridor). Off = matched where the beam lands")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_handed_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B1), with pdz_pt_lamps_by_glow_Tue08Dec: a lamp the lights table switched off because a "
                    "painted sign Rare gives no extra glow stands by it (the Subway's neon signs) gives Rare's own light (matched at the middle of its "
                    "fade), as the Laboratory's lamps already do. Off = only the Laboratory's")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_handed_all_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec, B1), with pdz_pt_lamp_handed_Wed16Dec: also the lamps by surfaces that Rare makes glow "
                    "(x 4 to x 408: Trinity, Datacore, lvl6). Those surfaces light the room themselves in the trace, so the lamp counts "
                    "twice, and Trinity 2 gets slower. Trinity 1's pool of light by the fish tank comes back with it. Off = only the lamps "
                    "by painted signs (Rare's multiplier 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_mid_open_Wed16Dec, true, "Render",
                    "Full path tracing (Wed 16 Dec, B1), with pdz_pt_light_target_Mon07Dec: a lamp whose beam lands nowhere within its "
                    "reach (a neon sign high on a wall) is matched to Rare's own light at the middle of its fade, as the lamps that land "
                    "are matched to Rare's light. Off = the strength fitted near the lamp, about a fifth of its matched neighbours")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_mid_curve_Wed16Dec, false, "Render",
                    "Full path tracing (Wed 16 Dec evening), for the lamps matched at the middle of Rare's fade (pdz_pt_lamp_mid_edge, mid_open and "
                    "handed): nearer than that middle the light rises as Rare's own fade does (to Rare's full light, no further), not as 1 / distance "
                    "squared, which made a hot spot on a wall close to the lamp (the Bridge niche). From the middle outwards nothing changes. Off = "
                    "1 / distance squared all the way (f31)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_rare_reach_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec), with pdz_pt_data_tables_Mon07Dec: every table lamp's light ends at Rare's "
                    "own reach for that lamp (its fade window in the game's light record), not past it, so lamp pools stay "
                    "pools as Rare meant (Mansion bridge, courtyard). Off = the table's reach (up to 1.5 x Rare's)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 8 Dec, track A, the owner 22:03: the Temple's candle lanterns flicker in Rare's picture, the traced ones are steady) a
// table lamp's strength is a fixed matched number and the shader keeps only the hue of Rare's live colour, so Rare's own
// flicker (it animates the light's colour every frame) was lost. With this, the matched strength is scaled by Rare's live
// brightness over that lamp's own running mean (about 2 s): steady lamps are unchanged, the mean stays the matched strength.
REXCVAR_DEFINE_BOOL(pdz_pt_lamp_flicker_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec), with pdz_pt_data_tables_Mon07Dec: a table lamp follows Rare's own "
                    "flicker each frame (its matched strength x Rare's live brightness / that lamp's running mean). "
                    "Candles, lanterns, fires. Off = a steady matched strength")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_lamps_by_glow_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, chunk 4: the Lab's darkness), with pdz_pt_data_tables_Mon07Dec: the lamps the lights "
                    "table hands to a large glowing surface (one source per light: source \"off\", the glow carries their light) give "
                    "their own light as well, at the table's lamp_if_glow_dark (Rare's light matched where it lands). A check for "
                    "glowing surfaces that do not carry the lamps' light (a large piece whose glow map is mostly dark). Off = the table's "
                    "one-source rule")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_light_census_Mon07Dec, 0, "Testing",
                     "TESTING TOOL (rebuild part 3): each change to a value above 0 casts Rare's own collision ray from every lamp of the "
                     "lights table along its beam (aim) and logs where it lands (pdz_pt_light_target lines), for the table's intensity_target")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_light_census_past_Tue08Dec, false, "Testing",
                    "TESTING TOOL (Tue 8 Dec, the lantern fix): the lamp census's ray goes on past ANY surface within 60 cm of the lamp "
                    "(a stone lantern's own body), not only Rare's \"Light\" fittings; its lines also say where the ray first stopped")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rare_surfaces_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 3), with pdz_pt_data_tables_Mon07Dec: each material's kind (metal / non-metal / "
                    "glass) from Rare's own data: the surface a bullet's impact plays on it (metal clang, glass, wood, stone...), "
                    "else Rare's painted reflection; per program and per piece (the materials table's kind_rare). Off = the "
                    "table's proposed kind (every material non-metal but the mirror ball)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_shine_rows_Thu10Dec, false, "Render",
                    "(testing, Thu 10 Dec, Track A shine pass) the pieces listed in pt_data/shine_<level>_Thu10Dec.toml take that "
                    "roughness (the surface's own: glazed tile, car paint's clear coat, polished stone), on every ray that meets them. "
                    "Off = Rare's gloss as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_coverage_rows_Thu10Dec, false, "Render",
                    "(testing, Thu 10 Dec, TRACK B: the materials coverage pass) with pdz_pt_data_tables_Mon07Dec: the level's piece rows "
                    "of pt_data\materials_<level>_coverage_Thu10Dec.toml are used: each piece's kind from Rare's own impact type under THAT "
                    "piece (a crate, a desk, a prop sharing a program with walls of another kind). The tester's own choice in the game still wins. "
                    "Off = as before (the level table's program and piece rows)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_metal_clue_per_piece_Wed09Dec, false, "Render",
                    "(testing, Wed 9 Dec, TRACK B: the Datacore desk at #192) with pdz_pt_rare_surfaces_Mon07Dec: a program the table "
                    "calls metal only by the CLUE of Rare's painted reflection (0.9 or more on some of its pieces, no impact data) is "
                    "metal only on the pieces Rare paints 0.9 or more; its other pieces are non-metals (Rare paints the reflection per "
                    "piece). A piece with a painted reflection map (a texture) keeps the program's kind. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Thu 24 Dec, the owner 08:04: "take Rare's lights and materials from the running game, and ship only OUR adjustments, matched by an
// ID") the tables in pt_data are the clean ones: ids and our values, no place / colour / reach of Rare's. A light row is matched
// by its id and a one-way fingerprint of its rounded place; everything of Rare's comes from the live light object.
REXCVAR_DEFINE_BOOL(pdz_pt_live_light_data_Thu24Dec, true, "Render",
                    "Full path tracing (Thu 24 Dec): the data tables are read from pt_data (in a release: ids and our own values only; each "
                    "light's place, colour, reach and aim come from the running game). Off = the full working tables in pt_data_full beside "
                    "the exe, if that folder is there (it never ships). Turn the tables off and on again to re-read")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_clean_compare_Thu24Dec, false, "Testing",
                    "TESTING TOOL (Thu 24 Dec): reads BOTH pt_data and pt_data_full and compares them: every row of every table field by "
                    "field when they are read, and while playing every light's row, the level check, the lantern strengths and the "
                    "characters' rows, both ways ('pdz_clean_compare:' log lines). Changes nothing in the picture")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::pt
{
  bool Recommended(); // native_pt_Wed02Dec.cpp: pdz_pt_recommended (Mon 7 Dec)
  bool Recommended(const char *name); // (Wed 9 Dec) one switch's share of it
  bool TableKindsOn(); // (Mon 14 Dec night, RARE FIRST)
}

namespace pdz::native::pt::data
{
  namespace
  {
    struct Tables
    {
      std::unordered_map<uint32_t, LightRow> lights;
      std::vector<AddedLamp> added; // (Sun 20 Dec, C5)
      std::vector<std::array<float, 4>> lanterns; // (Wed 23 Dec, FIXES item 6) [[added_lantern]]: place, yaw (NaN = as Rare's nearest lantern)
      uint32_t mid_open = 0, mid_edge = 0; // (Wed 16 Dec, B1) lamps with no match / matched past the middle of Rare's fade
      KeyMap<GlowRow> glows;
      KeySet seen_only;
      KeyMap<MaterialRow> materials;
      KeyMap<MaterialRow> pieces; // (part 3) by geometry key
      KeyMap<float> shine; // (Thu 10 Dec, pdz_pt_shine_rows_Thu10Dec) a piece's roughness, by geometry key
      KeyMap<MaterialRow> cov_pieces; // (Thu 10 Dec, TRACK B) the coverage pass's piece rows, by geometry key
      float sky = -1.0f; // (chunk 4) the lights table's [level] sky: the sky light's strength chosen for this level (-1 = none)
    };
    // (Mon 7 Dec, track A chunk 4) one set of tables per level: pt_data\<level>_lights_Mon07Dec.toml with
    // materials_<level>_Mon07Dec.toml (the Nightclub's materials file keeps its first name, materials_Mon07Dec.toml). The set whose
    // lights the game is drawing (at least half of them, at least 20) is the active one.
    struct LevelSet
    {
      std::string level;
      std::filesystem::path lights_file, materials_file;
      Tables t;
      uint32_t found = 0, found_last = 0;
      uint64_t salt = 0; // (Thu 24 Dec) the level's part of a light's fingerprint
    };
    std::vector<LevelSet> g_sets;
    int g_cur = -1;
    // (Thu 24 Dec, TESTING: pdz_test_clean_compare_Thu24Dec) the full tables beside the clean ones
    std::vector<LevelSet> g_ref_sets;
    int g_ref_cur = -1;
    bool g_ref_active = false;
    bool g_compare = false;
    std::mutex g_lantern_mutex; // (Wed 23 Dec, FIXES item 6)
    std::vector<std::array<float, 4>> g_lantern_rows;
    std::atomic<uint32_t> g_lantern_version{0};
    Tables g_none;
    Tables &T() { return g_cur >= 0 && size_t(g_cur) < g_sets.size() ? g_sets[size_t(g_cur)].t : g_none; }
    bool g_was = false;
    bool g_active = false;
    // (Thu 10 Dec, TRACK B, the owner 13:05: "MP gets the same materials") the multiplayer maps have no level tables (a set applies
    // only when its lamps are found): pt_data\materials_mp_coverage_Thu10Dec.toml holds piece rows from the MP maps' own
    // censuses, used where NO level's tables apply, with pdz_pt_coverage_rows_Thu10Dec. A piece row only (no program rows: a
    // program is shared by many things), so nothing but the pieces the census saw changes
    KeyMap<MaterialRow> g_mp_rows;
    KeyMap<MaterialRow> g_ref_mp_rows;

    std::filesystem::path ExeFolder()
    {
      wchar_t exe[MAX_PATH] = {};
      GetModuleFileNameW(nullptr, exe, MAX_PATH);
      return std::filesystem::path(exe).parent_path();
    }
    std::filesystem::path Folder()
    {
      const auto base = ExeFolder();
      std::error_code ec;
      if (!REXCVAR_GET(pdz_pt_live_light_data_Thu24Dec) && std::filesystem::exists(base / "pt_data_full", ec))
      {
        return base / "pt_data_full";
      }
      return base / "pt_data";
    }
    // (Thu 24 Dec) the fingerprints. 64-bit FNV-1a; a light's: of its place as the census printed it (one decimal), mixed with the
    // level's salt, the top 32 bits. One-way: about 15 million places of a level share each value
    uint64_t Fnv(const char *s, size_t n, uint64_t h = 0xcbf29ce484222325ull)
    {
      for (size_t i = 0; i < n; ++i)
      {
        h = (h ^ uint8_t(s[i])) * 0x100000001b3ull;
      }
      return h;
    }
    uint64_t PlaceHashNow(const float pos[3])
    {
      char text[128];
      size_t n = 0;
      for (int k = 0; k < 3; ++k)
      {
        char one[40];
        std::snprintf(one, sizeof(one), "%.1f", double(pos[k]));
        const char *w = std::strcmp(one, "-0.0") == 0 ? "0.0" : one;
        n += size_t(std::snprintf(text + n, sizeof(text) - n, k ? ",%s" : "%s", w));
      }
      return Fnv(text, n);
    }
    uint64_t PlaceHash(uint32_t id, const float pos[3])
    {
      struct Kept
      {
        float p[3];
        uint64_t h;
      };
      static std::unordered_map<uint32_t, Kept> s_kept; // (a still light's text is made once)
      if (s_kept.size() > 16384)
      {
        s_kept.clear();
      }
      const auto [it, fresh] = s_kept.try_emplace(id);
      if (!fresh && std::memcmp(it->second.p, pos, sizeof(float) * 3) == 0)
      {
        return it->second.h;
      }
      std::memcpy(it->second.p, pos, sizeof(float) * 3);
      it->second.h = PlaceHashNow(pos);
      return it->second.h;
    }
    uint32_t LightFp(uint64_t place, uint64_t salt) { return uint32_t(((place ^ salt) * 0x9E3779B97F4A7C15ull) >> 32); }
    // (a moving light) the 2.5 cm box of the fixed grid the place is in
    uint32_t CellFp(const float pos[3], uint64_t salt)
    {
      char text[96];
      const int n = std::snprintf(text, sizeof(text), "c%lld,%lld,%lld", static_cast<long long>(std::floor(double(pos[0]) / 2.5)),
                                  static_cast<long long>(std::floor(double(pos[1]) / 2.5)), static_cast<long long>(std::floor(double(pos[2]) / 2.5)));
      return LightFp(Fnv(text, size_t(n)), salt);
    }
    bool InCells(const LightRow &r, const float pos[3], uint64_t salt) { return std::binary_search(r.cells.begin(), r.cells.end(), CellFp(pos, salt)); }
    uint64_t Hex64(const std::string &s) { return std::strtoull(s.c_str(), nullptr, 16); }
    Kind KindName(const std::string &k)
    {
      return k == "dielectric" || k == "non-metal" ? Kind::kDielectric : k == "metal" ? Kind::kMetal : k == "glass" ? Kind::kGlass : Kind::kKeep;
    }
    // (part 3) the fields a program row and a piece row share
    void ReadPart3(const toml::table &e, MaterialRow &r)
    {
      if (const auto k = e["kind_rare"].value<std::string>())
      {
        r.kind_rare = KindName(*k);
      }
      if (const auto k = e["verdict"].value<std::string>()) // (Thu 24 Dec, the clean tables' name for it)
      {
        r.kind_rare = KindName(*k);
      }
      if (const auto c = e["clue"].value<bool>()) // (clean: the one thing the code asks of kind_source)
      {
        std::snprintf(r.source, sizeof(r.source), "%s", *c ? "clue:" : "");
      }
      if (const auto k = e["kind_owner"].value<std::string>())
      {
        r.kind_owner = KindName(*k);
      }
      if (const auto k = e["kind_source"].value<std::string>())
      {
        std::snprintf(r.source, sizeof(r.source), "%s", k->c_str());
      }
      if (const auto k = e["rare_impact"].value<std::string>())
      {
        std::snprintf(r.impact, sizeof(r.impact), "%s", k->c_str());
      }
      if (const auto v = e["roughness_owner"].value<double>())
      {
        r.roughness_owner = float(std::clamp(*v, 0.02, 1.0));
      }
      if (const auto v = e["pieces"].value<int64_t>())
      {
        r.pieces = int32_t(*v);
      }
    }

    void LoadSet(LevelSet &set);
    void CompareTables();
    void LoadFolder(const std::filesystem::path &dir, std::vector<LevelSet> &g_sets, KeyMap<MaterialRow> &g_mp_rows)
    {
      namespace fs = std::filesystem;
      g_sets.clear();
      std::error_code ec;
      for (const fs::directory_entry &de : fs::directory_iterator(dir, ec))
      {
        const std::string name = de.path().filename().string();
        const std::string tail = "_lights_Mon07Dec.toml";
        if (name.size() <= tail.size() || name.compare(name.size() - tail.size(), tail.size(), tail) != 0)
        {
          continue;
        }
        LevelSet set;
        set.level = name.substr(0, name.size() - tail.size());
        {
          const std::string salt = "pdz-light|" + set.level;
          set.salt = Fnv(salt.data(), salt.size());
        }
        set.lights_file = de.path();
        set.materials_file = dir / ("materials_" + set.level + "_Mon07Dec.toml");
        if (set.level == "nightclub" && !fs::exists(set.materials_file, ec))
        {
          set.materials_file = dir / "materials_Mon07Dec.toml"; // (its first name)
        }
        LoadSet(set);
        g_sets.push_back(std::move(set));
      }
      REXLOG_INFO("pdz_pt_data_tables: {} level table set(s) in {}", g_sets.size(), dir.string());
      g_mp_rows.clear();
      try
      {
        const auto mp = dir / "materials_mp_coverage_Thu10Dec.toml";
        if (fs::exists(mp, ec))
        {
          const toml::table t = toml::parse_file(mp.string());
          if (const toml::array *a = t["piece"].as_array())
          {
            for (const toml::node &n : *a)
            {
              const toml::table *e = n.as_table();
              const auto key = e ? (*e)["key"].value<std::string>() : std::nullopt;
              if (!key)
              {
                continue;
              }
              MaterialRow r{};
              ReadPart3(*e, r);
              r.piece = true;
              g_mp_rows[Hex64(*key)] = r;
            }
          }
          REXLOG_INFO("pdz_pt_data_tables: {} multiplayer coverage piece rows ({})", g_mp_rows.size(), mp.filename().string());
        }
      }
      catch (const toml::parse_error &err)
      {
        REXLOG_INFO("pdz_pt_data_tables: the multiplayer coverage rows could not be read: {}", std::string(err.description()));
      }
    }
    void Load()
    {
      g_cur = -1;
      g_active = false;
      g_ref_cur = -1;
      g_ref_active = false;
      LoadFolder(Folder(), g_sets, g_mp_rows);
      g_ref_sets.clear();
      g_ref_mp_rows.clear();
      g_compare = REXCVAR_GET(pdz_test_clean_compare_Thu24Dec);
      if (g_compare)
      {
        LoadFolder(ExeFolder() / "pt_data_full", g_ref_sets, g_ref_mp_rows);
        CompareTables();
      }
    }
    void LoadSet(LevelSet &set)
    {
      Tables &g_t = set.t;
      const auto dir = set.lights_file.parent_path();
      size_t off = 0, on = 0;
      try
      {
        const toml::table t = toml::parse_file(set.lights_file.string());
        if (const auto v = t["level"]["sky"].value<double>())
        {
          g_t.sky = float(std::clamp(*v, 0.0, 4.0));
        }
        // (Wed 16 Dec, B1) the surfaces Rare draws at their plain colour (multiplier 1 at most): painted signs, no light of their own
        std::unordered_set<std::string> plain_glow;
        if (const toml::array *a = t["glow"].as_array())
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            const auto ps = e ? (*e)["program"].value<std::string>() : std::nullopt;
            const toml::array *seen = e ? (*e)["rare_multiplier_seen"].as_array() : nullptr;
            if (!ps || !seen || seen->empty())
            {
              continue;
            }
            double most = 0.0;
            for (const toml::node &m : *seen)
            {
              most = std::max(most, m.value_or(0.0));
            }
            if (most <= 1.0)
            {
              plain_glow.insert(*ps);
            }
          }
        }
        if (const toml::array *a = t["added_lantern"].as_array()) // (Wed 23 Dec, FIXES item 6: pdz_pt_add_lanterns_Tue22Dec)
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            const toml::array *at = e ? (*e)["at"].as_array() : nullptr;
            if (!at || at->size() != 3)
            {
              continue;
            }
            std::array<float, 4> l{};
            for (int k = 0; k < 3; ++k)
            {
              l[size_t(k)] = float((*at)[size_t(k)].value_or(0.0));
            }
            l[3] = float((*e)["yaw_deg"].value_or(std::nan("")));
            g_t.lanterns.push_back(l);
          }
        }
        if (const toml::array *a = t["added_lamp"].as_array()) // (Sun 20 Dec, C5)
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            const toml::array *at = e ? (*e)["at"].as_array() : nullptr, *col = e ? (*e)["rare_colour"].as_array() : nullptr;
            col = col || !e ? col : (*e)["colour"].as_array(); // (Thu 24 Dec, the clean tables: our lamp's own colour)
            if (!at || at->size() != 3 || !col || col->size() != 3)
            {
              continue;
            }
            AddedLamp l;
            for (int k = 0; k < 3; ++k)
            {
              l.pos[k] = float((*at)[size_t(k)].value_or(0.0));
              l.colour[k] = float((*col)[size_t(k)].value_or(0.0));
            }
            l.id = 0xADD00001u + uint32_t(g_t.added.size());
            l.intensity = float((*e)["intensity"].value_or(0.0));
            l.reach = float((*e)["reach_cm"].value_or(0.0));
            l.reach_rare = float((*e)["rare_reach_cm"].value_or((*e)["reach2_cm"].value_or(0.0)));
            if (l.intensity > 0.0f && l.reach > 1.0f)
            {
              g_t.added.push_back(l);
            }
          }
        }
        if (const toml::array *a = t["light"].as_array())
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            if (!e)
            {
              continue;
            }
            const auto id = (*e)["id"].value<std::string>();
            const toml::array *at = (*e)["at"].as_array();
            const auto src = (*e)["source"].value<std::string>();
            const auto fp = (*e)["fp"].value<std::string>(); // (Thu 24 Dec, a clean row: no place, its fingerprint)
            const bool placed = at && at->size() == 3;
            if (!id || (!placed && !fp) || !src)
            {
              continue;
            }
            LightRow r;
            for (int k = 0; placed && k < 3; ++k)
            {
              r.pos[k] = float((*at)[size_t(k)].value_or(0.0));
            }
            r.by_fp = !placed;
            r.fp = fp ? uint32_t(Hex64(*fp)) : 0u;
            r.id = uint32_t(Hex64(*id));
            std::snprintf(r.kind, sizeof(r.kind), "%s", (*e)["kind"].value_or(std::string()).c_str());
            if (const toml::array *col = (*e)["rare_colour"].as_array(); col && col->size() == 3)
            {
              for (int k = 0; k < 3; ++k)
              {
                r.colour[k] = float((*col)[size_t(k)].value_or(0.0));
              }
            }
            const double inten = (*e)["intensity"].value_or(0.0);
            r.value = *src == "off" ? -1.0f : float(std::max(inten, 1e-6));
            r.window = r.value < 0.0f && (*e)["window"].value_or(false) ? float(std::max(inten, 0.0)) : 0.0f; // (Sun 20 Dec, C3)
            // where it ends: the table's reach (a cost limit), at most where Remix's light ends (1/255)
            const double end = std::sqrt(315.0 * std::max(inten, 0.0));
            r.reach = float(std::clamp((*e)["reach_cm"].value_or(end), 1.0, std::max(end, 1.0)));
            // (part 3) the intensity matched to Rare's light where the lamp's light lands, and the beam's way
            const double tgt = (*e)["intensity_target"].value_or(0.0);
            if (tgt > 0.0 && r.value > 0.0f)
            {
              const double tend = std::sqrt(315.0 * tgt);
              r.value_target = float(tgt);
              r.reach_target = float(std::clamp((*e)["target_reach_cm"].value_or(tend), 1.0, std::max(tend, 1.0)));
            }
            // (Tue 8 Dec, pdz_pt_lamps_by_glow_Tue08Dec) a lamp handed to a large glowing surface: its strength if it gives light
            const double glamp = (*e)["lamp_if_glow_dark"].value_or(0.0);
            if (glamp > 0.0 && r.value < 0.0f)
            {
              const double gend = std::sqrt(315.0 * glamp);
              r.value_glowlamp = float(glamp);
              r.reach_glowlamp = float(std::clamp((*e)["lamp_if_glow_dark_reach_cm"].value_or(gend), 1.0, std::max(gend, 1.0)));
            }
            // (Tue 8 Dec) the match past the lamp's own fitting / not at the fade-out edge (pdz_pt_light_target2_Tue08Dec)
            const double tgt2 = (*e)["intensity_target2"].value_or(0.0);
            if (tgt2 > 0.0 && r.value > 0.0f)
            {
              const double tend2 = std::sqrt(315.0 * tgt2);
              r.value_target2 = float(tgt2);
              r.reach_target2 = float(std::clamp((*e)["target2_reach_cm"].value_or(tend2), 1.0, std::max(tend2, 1.0)));
            }
            // (Thu 24 Dec, a clean row) the middle-of-fade match as a result of ours (the script repeats the arithmetic below)
            if (const auto m = (*e)["mid"].value<double>())
            {
              r.value_mid = float(*m);
              r.reach_mid = float((*e)["mid_reach_cm"].value_or(1.0));
              r.handed = (*e)["handed"].value_or(false);
              r.handed_plain = (*e)["handed_plain"].value_or(false);
              r.mid_open = (*e)["mid_open"].value_or(false);
              r.mid_edge = (*e)["mid_edge"].value_or(false);
              g_t.mid_open += r.mid_open ? 1u : 0u;
              g_t.mid_edge += r.mid_edge ? 1u : 0u;
            }
            r.lantern_k = float((*e)["lantern_k"].value_or(0.0));
            if (const auto cs = (*e)["cells"].value<std::string>(); cs && cs->size() >= 8)
            {
              r.by_cell = true;
              for (size_t i = 0; i + 8 <= cs->size(); i += 8)
              {
                r.cells.push_back(uint32_t(Hex64(cs->substr(i, 8))));
              }
              std::sort(r.cells.begin(), r.cells.end());
            }
            r.any_place = (*e)["any_place"].value_or(false);
            // (Wed 16 Dec, B1) Rare's own light b ((reach - d) / (reach - full))^1.888 at the middle of its fade x d^2
            if (!(*e)["mid"].value<double>())
            {
              const double rr = (*e)["rare_reach_cm"].value_or(0.0), rf = std::clamp((*e)["rare_full_to_cm"].value_or(0.0), 0.0, std::max(rr - 1.0, 0.0));
              const double cmax = std::max({double(r.colour[0]), double(r.colour[1]), double(r.colour[2])});
              const bool handed = r.value < 0.0f && r.value_glowlamp <= 0.0f && (*e)["represents"].value_or(std::string()).rfind("a large glowing surface", 0) == 0;
              if ((handed || (r.value > 0.0f && r.value_target2 <= 0.0f)) && rr > 1.0 && cmax > 0.0)
              {
                const double dm = 0.5 * (rr + rf), mid = std::pow(0.5 * cmax, 1.888) * dm * dm;
                const std::string from = (*e)["target_source"].value_or(std::string());
                const size_t at_cm = from.rfind(" at ");
                const double land = at_cm == std::string::npos ? 0.0 : std::atof(from.c_str() + at_cm + 4);
                r.value_mid = float(mid);
                r.reach_mid = float(std::clamp(1.5 * rr, 1.0, std::max(std::sqrt(315.0 * mid), 1.0)));
                r.handed = handed;
                if (handed)
                {
                  const std::string by = (*e)["represents"].value_or(std::string());
                  const size_t p = by.find("program ");
                  r.handed_plain = p != std::string::npos && plain_glow.count(by.substr(p + 8, 16)) != 0;
                }
                r.mid_open = !handed && r.value_target <= 0.0f && mid > r.value;
                r.mid_edge = r.value_target > 0.0f && land > dm && mid > r.value_target;
                g_t.mid_open += r.mid_open ? 1u : 0u;
                g_t.mid_edge += r.mid_edge ? 1u : 0u;
              }
            }
            // (Thu 24 Dec, TESTING) a full row: the lantern strength of native_pt_Wed02Dec.cpp (pdz_pt_lantern_strength_Fri18Dec) from the
            // table's own colour and reach, to compare the clean row's "lantern" with
            if (placed)
            {
              const float cmax = std::max({r.colour[0], r.colour[1], r.colour[2]});
              if (r.value > 0.0f && cmax > 0.0f)
              {
                r.chk_lantern = 0.5f * std::pow(cmax, 1.888f);
              }
            }
            if (const toml::array *aim = (*e)["aim"].as_array(); aim && aim->size() == 3)
            {
              for (int k = 0; k < 3; ++k)
              {
                r.aim[k] = float((*aim)[size_t(k)].value_or(0.0));
              }
              r.reach_rare = float((*e)["rare_reach_cm"].value_or(0.0));
            }
            (r.value < 0.0f ? off : on) += 1;
            g_t.lights[uint32_t(Hex64(*id))] = r;
          }
        }
        if (const toml::array *a = t["glow"].as_array())
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            const auto ps = e ? (*e)["program"].value<std::string>() : std::nullopt;
            if (!ps)
            {
              continue;
            }
            GlowRow r;
            r.strength = float((*e)["strength"].value_or(1.0));
            r.seen_only_all = (*e)["seen_only_all"].value_or(false);
            g_t.glows[Hex64(*ps)] = r;
          }
        }
        if (const toml::array *a = t["glow_piece"].as_array())
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            const auto key = e ? (*e)["key"].value<std::string>() : std::nullopt;
            if (key && (*e)["seen_only"].value_or(false))
            {
              g_t.seen_only.insert(Hex64(*key));
            }
          }
        }
      }
      catch (const toml::parse_error &err)
      {
        REXLOG_INFO("pdz_pt_data_tables: the lights table could not be read: {}", std::string(err.description()));
      }
      try
      {
        const toml::table t = toml::parse_file(set.materials_file.string());
        if (const toml::array *a = t["material"].as_array())
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            const auto ps = e ? (*e)["program"].value<std::string>() : std::nullopt;
            const auto kind = e ? (*e)["kind"].value<std::string>() : std::nullopt;
            if (!ps || !kind)
            {
              continue;
            }
            MaterialRow r;
            r.kind = *kind == "dielectric" ? Kind::kDielectric : *kind == "metal" ? Kind::kMetal : *kind == "glass" ? Kind::kGlass : Kind::kKeep;
            if (const toml::array *f = (*e)["f0"].as_array(); f && f->size() == 3)
            {
              for (int k = 0; k < 3; ++k)
              {
                r.f0[k] = float((*f)[size_t(k)].value_or(0.04));
              }
            }
            r.roughness = float((*e)["roughness"].value_or(-1.0));
            const std::string delta = (*e)["delta"].value_or(std::string());
            r.delta = delta == "mirror" ? 1 : delta == "glass" ? 2 : 0;
            r.ior = float((*e)["ior"].value_or(1.5));
            r.delta_min_gloss = float((*e)["delta_min_gloss"].value_or(0.0));
            ReadPart3(*e, r);
            g_t.materials[Hex64(*ps)] = r;
          }
        }
        // (part 3) a piece whose kind differs from its program's: its program's row, its own kinds
        if (const toml::array *a = t["piece"].as_array())
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            const auto key = e ? (*e)["key"].value<std::string>() : std::nullopt;
            const auto ps = e ? (*e)["program"].value<std::string>() : std::nullopt;
            if (!key || !ps)
            {
              continue;
            }
            const auto pr = g_t.materials.find(Hex64(*ps));
            // (its program's kinds stay unless the piece has its own: a choice made for the program in the picker holds for
            // all its pieces, a piece's own choice wins)
            MaterialRow r = pr != g_t.materials.end() ? pr->second : MaterialRow{};
            ReadPart3(*e, r);
            r.piece = true;
            g_t.pieces[Hex64(*key)] = r;
          }
        }
      }
      catch (const toml::parse_error &err)
      {
        REXLOG_INFO("pdz_pt_data_tables: the materials table could not be read: {}", std::string(err.description()));
      }
      // (Thu 10 Dec, Track A job 4, the shine pass) pt_data\shine_<level>_Thu10Dec.toml: [[piece]] key = "<geometry key>",
      // roughness = 0.02..1 (the surface's own, physically motivated: why = the reason). Used with pdz_pt_shine_rows_Thu10Dec
      {
        std::error_code sec;
        const auto shine_file = dir / ("shine_" + set.level + "_Thu10Dec.toml");
        if (std::filesystem::exists(shine_file, sec))
        {
          try
          {
            const toml::table t = toml::parse_file(shine_file.string());
            if (const toml::array *a = t["piece"].as_array())
            {
              for (const toml::node &n : *a)
              {
                const toml::table *e = n.as_table();
                const auto key = e ? (*e)["key"].value<std::string>() : std::nullopt;
                const auto r = e ? (*e)["roughness"].value<double>() : std::nullopt;
                if (key && r)
                {
                  g_t.shine[Hex64(*key)] = float(std::clamp(*r, 0.02, 1.0));
                }
              }
            }
            REXLOG_INFO("pdz_pt_data_tables: read {}: {} shine rows", shine_file.filename().string(), g_t.shine.size());
          }
          catch (const toml::parse_error &err)
          {
            REXLOG_INFO("pdz_pt_data_tables: the shine table could not be read: {}", std::string(err.description()));
          }
        }
      }
      // (Thu 10 Dec, TRACK B, pdz_pt_coverage_rows_Thu10Dec) the coverage pass's piece rows: a file of its own, read whatever the
      // switch (the switch picks them at lookup); a piece's base is its program's row in the level table, if any
      try
      {
        const auto cov = dir / ("materials_" + set.level + "_coverage_Thu10Dec.toml");
        std::error_code cec;
        if (std::filesystem::exists(cov, cec))
        {
          const toml::table t = toml::parse_file(cov.string());
          if (const toml::array *a = t["piece"].as_array())
          {
            for (const toml::node &n : *a)
            {
              const toml::table *e = n.as_table();
              const auto key = e ? (*e)["key"].value<std::string>() : std::nullopt;
              const auto ps = e ? (*e)["program"].value<std::string>() : std::nullopt;
              if (!key || !ps)
              {
                continue;
              }
              const auto pr = g_t.materials.find(Hex64(*ps));
              MaterialRow r = pr != g_t.materials.end() ? pr->second : MaterialRow{};
              r.kind_owner = Kind::kKeep; // (the owner's own choices live in the level table; they are looked at first)
              ReadPart3(*e, r);
              r.piece = true;
              g_t.cov_pieces[Hex64(*key)] = r;
            }
          }
          REXLOG_INFO("pdz_pt_data_tables: {}: {} coverage piece rows ({})", set.level, g_t.cov_pieces.size(), cov.filename().string());
        }
      }
      catch (const toml::parse_error &err)
      {
        REXLOG_INFO("pdz_pt_data_tables: the coverage rows could not be read: {}", std::string(err.description()));
      }
      REXLOG_INFO("pdz_pt_data_tables: read {} ({}, {}): {} lights ({} give light, {} off), {} glowing programs, {} seen-only pieces, {} materials, "
                  "{} piece rows",
                  set.level, set.lights_file.filename().string(), set.materials_file.filename().string(), g_t.lights.size(), on, off, g_t.glows.size(),
                  g_t.seen_only.size(), g_t.materials.size(), g_t.pieces.size());
    }
  } // namespace

  bool Wanted() { return REXCVAR_GET(pdz_pt_data_tables_Mon07Dec) || pt::Recommended("pdz_pt_data_tables_Mon07Dec"); }

  void Refresh()
  {
    const bool on = Wanted();
    static bool s_live = true, s_compare = false;
    const bool live = REXCVAR_GET(pdz_pt_live_light_data_Thu24Dec), compare = REXCVAR_GET(pdz_test_clean_compare_Thu24Dec);
    if (on && (!g_was || live != s_live || compare != s_compare))
    {
      s_live = live;
      s_compare = compare;
      Load();
    }
    g_was = on;
  }
  bool LiveDataOn() { return REXCVAR_GET(pdz_pt_live_light_data_Thu24Dec); }
  bool CompareOn() { return g_was && g_compare; }

  const std::vector<AddedLamp> &AddedLamps()
  {
    static const std::vector<AddedLamp> none;
    return g_was && g_active && g_cur >= 0 && size_t(g_cur) < g_sets.size() ? g_sets[size_t(g_cur)].t.added : none;
  }

  namespace
  {
    // (Thu 24 Dec) one store's rows for a live light: counted for the level check, the active level's returned. A clean row is
    // that light's if the fingerprint of its live place is the row's; a full row if it stands within 10 cm of the row's place
    const LightRow *Lookup(std::vector<LevelSet> &sets, bool active, int cur, uint32_t id, const float pos[3])
    {
      const LightRow *mine = nullptr;
      for (size_t k = 0; k < sets.size(); ++k)
      {
        const auto it = sets[k].t.lights.find(id);
        if (it == sets[k].t.lights.end())
        {
          continue;
        }
        if (it->second.by_fp)
        {
          if (it->second.by_cell ? !InCells(it->second, pos, sets[k].salt)
                                 : !it->second.any_place && LightFp(PlaceHash(id, pos), sets[k].salt) != it->second.fp)
          {
            continue; // (another level's light at the same address, or one that moved)
          }
        }
        else
        {
          const float dx = it->second.pos[0] - pos[0], dy = it->second.pos[1] - pos[1], dz = it->second.pos[2] - pos[2];
          if (dx * dx + dy * dy + dz * dz > 100.0f)
          {
            continue; // (another level's light at the same address, or one that moved)
          }
        }
        ++sets[k].found;
        if (active && int(k) == cur)
        {
          mine = &it->second;
        }
      }
      return mine;
    }
    // ---- (Thu 24 Dec, TESTING: pdz_test_clean_compare_Thu24Dec) the comparison ----
    bool Near(float a, float b, float rel) { return a == b || std::fabs(a - b) <= rel * std::max(std::fabs(a), std::fabs(b)); }
    // 0 the same, 1 the same within rounding (the matched strengths the script works out again), 2 different
    int RowClass(const LightRow &f, const LightRow &c, std::string *why = nullptr)
    {
      int cls = 0;
      auto exact = [&](const char *name, float a, float b)
      {
        if (a != b)
        {
          cls = 2;
          if (why)
          {
            *why += fmt::format(" {} {:.9g} / {:.9g}", name, a, b);
          }
        }
      };
      exact("value", f.value, c.value);
      exact("reach", f.reach, c.reach);
      exact("target", f.value_target, c.value_target);
      exact("target reach", f.reach_target, c.reach_target);
      exact("target2", f.value_target2, c.value_target2);
      exact("target2 reach", f.reach_target2, c.reach_target2);
      exact("glow lamp", f.value_glowlamp, c.value_glowlamp);
      exact("glow lamp reach", f.reach_glowlamp, c.reach_glowlamp);
      exact("window", f.window, c.window);
      exact("mid_edge", float(f.mid_edge), float(c.mid_edge));
      exact("mid_open", float(f.mid_open), float(c.mid_open));
      exact("handed", float(f.handed), float(c.handed));
      exact("handed_plain", float(f.handed_plain), float(c.handed_plain));
      auto close = [&](const char *name, float a, float b)
      {
        if (a != b)
        {
          const bool nearly = Near(a, b, 2e-6f);
          cls = std::max(cls, nearly ? 1 : 2);
          if (why && !nearly)
          {
            *why += fmt::format(" {} {:.9g} / {:.9g}", name, a, b);
          }
        }
      };
      close("mid", f.value_mid, c.value_mid);
      close("mid reach", f.reach_mid, c.reach_mid);
      if (c.by_fp && !f.by_fp)
      {
        close("lantern factor", f.chk_lantern, c.lantern_k);
      }
      return cls;
    }
    bool Clue(const MaterialRow &r) { return std::strncmp(r.source, "clue:", 5) == 0; }
    bool MatSame(const MaterialRow &a, const MaterialRow &b)
    {
      return a.kind == b.kind && a.f0[0] == b.f0[0] && a.f0[1] == b.f0[1] && a.f0[2] == b.f0[2] && a.roughness == b.roughness && a.delta == b.delta &&
             a.ior == b.ior && a.delta_min_gloss == b.delta_min_gloss && a.kind_rare == b.kind_rare && a.kind_owner == b.kind_owner && Clue(a) == Clue(b) &&
             a.roughness_owner == b.roughness_owner && a.piece == b.piece;
    }
    struct Tally
    {
      uint64_t same = 0, round = 0, diff = 0;
      void operator+=(const Tally &o)
      {
        same += o.same;
        round += o.round;
        diff += o.diff;
      }
      std::string text() const { return fmt::format("{} same, {} within rounding, {} DIFFERENT", same, round, diff); }
    };
    uint32_t g_cmp_told = 0;
    void Differs(const std::string &s)
    {
      if (g_cmp_told++ < 600)
      {
        REXLOG_INFO("pdz_clean_compare: DIFFERENT: {}", s);
      }
    }
    Tally CompareMats(const std::string &what, const KeyMap<MaterialRow> &f, const KeyMap<MaterialRow> &c)
    {
      Tally t;
      for (const auto &[key, a] : f)
      {
        const auto it = c.find(key);
        if (it == c.end() || !MatSame(a, it->second))
        {
          ++t.diff;
          Differs(fmt::format("{} {:016X}: {}", what, static_cast<unsigned long long>(key), it == c.end() ? "not in the clean table" : "another kind / number"));
          continue;
        }
        ++t.same;
      }
      for (const auto &[key, b] : c)
      {
        if (f.find(key) == f.end())
        {
          ++t.diff;
          Differs(fmt::format("{} {:016X}: only in the clean table", what, static_cast<unsigned long long>(key)));
        }
      }
      return t;
    }
    void CompareTables()
    {
      g_cmp_told = 0;
      Tally all;
      for (const LevelSet &c : g_sets)
      {
        const LevelSet *f = nullptr;
        for (const LevelSet &s : g_ref_sets)
        {
          f = s.level == c.level ? &s : f;
        }
        if (!f)
        {
          ++all.diff;
          Differs(fmt::format("{}: no full table", c.level));
          continue;
        }
        Tally lights, fps;
        for (const auto &[id, a] : f->t.lights)
        {
          const auto it = c.t.lights.find(id);
          if (it == c.t.lights.end())
          {
            ++lights.diff;
            Differs(fmt::format("{}: light {:08X} is not in the clean table", c.level, id));
            continue;
          }
          std::string why;
          const int cls = RowClass(a, it->second, &why);
          (cls == 0 ? lights.same : cls == 1 ? lights.round : lights.diff) += 1;
          if (cls == 2)
          {
            Differs(fmt::format("{}: light {:08X}:{}", c.level, id, why));
          }
          // the clean row's fingerprint is the fingerprint of the full row's place
          if (it->second.by_fp && !a.by_fp)
          {
            const bool ok = it->second.by_cell ? InCells(it->second, a.pos, c.salt) : LightFp(PlaceHashNow(a.pos), c.salt) == it->second.fp;
            (ok ? fps.same : fps.diff) += 1;
            if (!ok)
            {
              Differs(fmt::format("{}: light {:08X}: the fingerprint is not its place's", c.level, id));
            }
          }
        }
        for (const auto &[id, b] : c.t.lights)
        {
          if (f->t.lights.find(id) == f->t.lights.end())
          {
            ++lights.diff;
            Differs(fmt::format("{}: light {:08X} is only in the clean table", c.level, id));
          }
        }
        Tally glows, other;
        for (const auto &[key, a] : f->t.glows)
        {
          const auto it = c.t.glows.find(key);
          const bool ok = it != c.t.glows.end() && it->second.strength == a.strength && it->second.seen_only_all == a.seen_only_all;
          (ok ? glows.same : glows.diff) += 1;
          if (!ok)
          {
            Differs(fmt::format("{}: glow {:016X}", c.level, static_cast<unsigned long long>(key)));
          }
        }
        glows.diff += c.t.glows.size() > f->t.glows.size() ? c.t.glows.size() - f->t.glows.size() : 0;
        for (const uint64_t key : f->t.seen_only)
        {
          (c.t.seen_only.count(key) ? glows.same : glows.diff) += 1;
        }
        glows.diff += c.t.seen_only.size() > f->t.seen_only.size() ? c.t.seen_only.size() - f->t.seen_only.size() : 0;
        const Tally mats = CompareMats(c.level + ": material", f->t.materials, c.t.materials);
        const Tally pieces = CompareMats(c.level + ": piece", f->t.pieces, c.t.pieces);
        const Tally cov = CompareMats(c.level + ": coverage piece", f->t.cov_pieces, c.t.cov_pieces);
        auto one = [&](bool ok, const char *what)
        {
          (ok ? other.same : other.diff) += 1;
          if (!ok)
          {
            Differs(fmt::format("{}: {}", c.level, what));
          }
        };
        one(f->t.sky == c.t.sky, "the level's sky strength");
        one(f->t.mid_open == c.t.mid_open && f->t.mid_edge == c.t.mid_edge, "the count of lamps matched at the middle of the fade");
        one(f->t.shine.size() == c.t.shine.size(), "the shine rows");
        one(f->t.lanterns.size() == c.t.lanterns.size() &&
            (f->t.lanterns.empty() || std::memcmp(f->t.lanterns.data(), c.t.lanterns.data(), f->t.lanterns.size() * sizeof(f->t.lanterns[0])) == 0),
            "the added lanterns");
        bool lamps = f->t.added.size() == c.t.added.size();
        for (size_t i = 0; lamps && i < f->t.added.size(); ++i)
        {
          const AddedLamp &a = f->t.added[i], &b = c.t.added[i];
          lamps = a.id == b.id && std::memcmp(a.pos, b.pos, sizeof(a.pos)) == 0 && std::memcmp(a.colour, b.colour, sizeof(a.colour)) == 0 &&
                  a.intensity == b.intensity && a.reach == b.reach && a.reach_rare == b.reach_rare;
        }
        one(lamps, "the added lamps");
        REXLOG_INFO("pdz_clean_compare: tables: {}: lights {} | their fingerprints {} | glow rows {} | materials {} | pieces {} | coverage {} | sky, counts, "
                    "added lamps and lanterns {}",
                    c.level, lights.text(), fps.text(), glows.text(), mats.text(), pieces.text(), cov.text(), other.text());
        all += lights;
        all += fps;
        all += glows;
        all += mats;
        all += pieces;
        all += cov;
        all += other;
      }
      if (g_ref_sets.size() != g_sets.size())
      {
        ++all.diff;
        Differs(fmt::format("{} level sets in pt_data, {} in pt_data_full", g_sets.size(), g_ref_sets.size()));
      }
      const Tally mp = CompareMats("multiplayer piece", g_ref_mp_rows, g_mp_rows);
      all += mp;
      REXLOG_INFO("pdz_clean_compare: tables: multiplayer coverage {}", mp.text());
      REXLOG_INFO("pdz_clean_compare: tables: TOTAL over {} levels and the multiplayer maps: {}", g_sets.size(), all.text());
    }
    struct LiveTally
    {
      uint64_t frames = 0, frames_diff = 0, lookups = 0, lookup_diff = 0;
      std::unordered_set<uint32_t> ids, rowed, told;
      struct Met
      {
        uint32_t n = 0, place = 0, fp = 0;
      };
      std::unordered_map<uint32_t, Met> met; // each light of the level's table: how often it had its row by place, and by fingerprint
      std::atomic<uint64_t> lantern{0}, lantern_round{0}, lantern_diff{0}, chars{0}, chars_diff{0};
      uint64_t said = 0;
    };
    LiveTally g_live;
    void LiveSummary(const char *when)
    {
      REXLOG_INFO("pdz_clean_compare: live ({}): level '{}' (full tables say '{}'): {} frames, {} with another level check or count | {} light lookups, {} "
                  "DIFFERENT | {} different lights met, {} of them with a row both ways | lantern strengths: {} worked out both ways, {} within rounding, {} "
                  "DIFFERENT | characters: {} lookups, {} DIFFERENT",
                  when, g_active && g_cur >= 0 ? g_sets[size_t(g_cur)].level : std::string("none"),
                  g_ref_active && g_ref_cur >= 0 ? g_ref_sets[size_t(g_ref_cur)].level : std::string("none"), g_live.frames, g_live.frames_diff, g_live.lookups,
                  g_live.lookup_diff, g_live.ids.size(), g_live.rowed.size(), g_live.lantern.load(), g_live.lantern_round.load(), g_live.lantern_diff.load(),
                  g_live.chars.load(), g_live.chars_diff.load());
      uint32_t said = 0;
      for (const auto &[id, m] : g_live.met)
      {
        if (m.place != m.fp && said++ < 24)
        {
          REXLOG_INFO("pdz_clean_compare: live: a light that moves: {:08X}: met in {} frames, its row by place (within 10 cm) in {}, by fingerprint in {}", id, m.n,
                      m.place, m.fp);
        }
      }
    }
  } // namespace

  const LightRow *FindLight(uint32_t id, const float pos[3])
  {
    if (!g_was)
    {
      return nullptr;
    }
    const LightRow *mine = Lookup(g_sets, g_active, g_cur, id, pos);
    if (g_compare)
    {
      const LightRow *ref = Lookup(g_ref_sets, g_ref_active, g_ref_cur, id, pos);
      ++g_live.lookups;
      if (g_live.ids.size() < 100000)
      {
        g_live.ids.insert(id);
      }
      std::string why;
      const bool same = (!mine && !ref) || (mine && ref && RowClass(*ref, *mine, &why) != 2);
      if (mine && ref && g_live.rowed.size() < 100000)
      {
        g_live.rowed.insert(id);
      }
      if (g_active && g_ref_active && g_cur >= 0 && g_sets[size_t(g_cur)].t.lights.count(id) != 0)
      {
        LiveTally::Met &m = g_live.met[id];
        ++m.n;
        m.place += ref ? 1u : 0u;
        m.fp += mine ? 1u : 0u;
      }
      if (!same)
      {
        ++g_live.lookup_diff;
        if (g_live.told.size() < 300 && g_live.told.insert(id).second)
        {
          REXLOG_INFO("pdz_clean_compare: DIFFERENT: live light {:08X} at {:.1f} {:.1f} {:.1f}: {}{}", id, pos[0], pos[1], pos[2],
                      mine && ref ? "the rows differ:" : mine ? "a row by fingerprint, none by place" : "a row by place (within 10 cm), none by fingerprint", why);
        }
      }
    }
    return mine;
  }
  const LightRow *RefLight(uint32_t id, const float pos[3])
  {
    if (!g_was || !g_compare || !g_ref_active || g_ref_cur < 0 || size_t(g_ref_cur) >= g_ref_sets.size())
    {
      return nullptr;
    }
    const auto &lights = g_ref_sets[size_t(g_ref_cur)].t.lights;
    const auto it = lights.find(id);
    if (it == lights.end())
    {
      return nullptr;
    }
    const float dx = it->second.pos[0] - pos[0], dy = it->second.pos[1] - pos[1], dz = it->second.pos[2] - pos[2];
    return dx * dx + dy * dy + dz * dz > 100.0f ? nullptr : &it->second;
  }
  void NoteLantern(uint32_t id, float old_value, float old_reach, float new_value, float new_reach)
  {
    ++g_live.lantern;
    if (old_value == new_value && old_reach == new_reach)
    {
      return;
    }
    if (Near(old_value, new_value, 1e-4f) && Near(old_reach, new_reach, 1e-4f))
    {
      ++g_live.lantern_round;
      return;
    }
    if (g_live.lantern_diff.fetch_add(1) < 80)
    {
      REXLOG_INFO("pdz_clean_compare: DIFFERENT: lantern lamp {:08X}: strength {:.9g} from the full table and the live reach, {:.9g} in the clean table; reach "
                  "{:.9g} / {:.9g}", id, old_value, new_value, old_reach, new_reach);
    }
  }
  void NoteCharacter(bool same, const std::string &text)
  {
    ++g_live.chars;
    if (!same && g_live.chars_diff.fetch_add(1) < 80)
    {
      REXLOG_INFO("pdz_clean_compare: DIFFERENT: character row: {}", text);
    }
  }

  namespace
  {
    int PickLevel(std::vector<LevelSet> &sets)
    {
      int best = -1;
      double best_share = 0.0;
      for (size_t k = 0; k < sets.size(); ++k)
      {
        LevelSet &set = sets[k];
        set.found_last = set.found;
        set.found = 0;
        const double share = set.t.lights.empty() ? 0.0 : double(set.found_last) / double(set.t.lights.size());
        if (g_was && set.t.lights.size() >= 20 && share >= 0.5 && share > best_share)
        {
          best = int(k);
          best_share = share;
        }
      }
      // (Tue 8 Dec, chunk 4) a level with fewer than 20 placed lights (the Arena, lvl13, has 1): its set applies when EVERY one of its lights
      // is found (address and place) and no larger set applies, so a small table cannot be picked on another level by chance
      for (size_t k = 0; best < 0 && g_was && k < sets.size(); ++k)
      {
        const LevelSet &set = sets[k];
        if (!set.t.lights.empty() && set.t.lights.size() < 20 && set.found_last == set.t.lights.size())
        {
          best = int(k);
        }
      }
      return best;
    }
  } // namespace
  void EndLights()
  {
    const int best = PickLevel(g_sets);
    const bool active = best >= 0;
    if (g_compare)
    {
      // (Thu 24 Dec, TESTING) the same check on the full tables: the same level, and the same count of lights found in every set
      const int rbest = PickLevel(g_ref_sets);
      const std::string a = active ? g_sets[size_t(best)].level : std::string(), b = rbest >= 0 ? g_ref_sets[size_t(rbest)].level : std::string();
      bool same = a == b;
      std::string counts;
      for (const LevelSet &c : g_sets)
      {
        for (const LevelSet &f : g_ref_sets)
        {
          if (f.level == c.level && f.found_last != c.found_last)
          {
            same = false;
            counts += fmt::format(" {} {} / {}", c.level, f.found_last, c.found_last);
          }
        }
      }
      const bool changed = rbest != g_ref_cur || (rbest >= 0) != g_ref_active || best != g_cur || active != g_active;
      if (changed && g_live.frames > 0)
      {
        LiveSummary("the level check changed; the counts start again");
        g_live.frames = g_live.frames_diff = g_live.lookups = g_live.lookup_diff = 0;
        g_live.ids.clear();
        g_live.rowed.clear();
        g_live.met.clear();
        g_live.lantern = g_live.lantern_round = g_live.lantern_diff = 0;
        g_live.chars = g_live.chars_diff = 0;
      }
      ++g_live.frames;
      if (!same)
      {
        if (g_live.frames_diff++ < 40)
        {
          REXLOG_INFO("pdz_clean_compare: DIFFERENT: the level check: full tables '{}', clean tables '{}'; lights found (full / clean):{}", b, a, counts);
        }
      }
      g_ref_active = rbest >= 0;
      g_ref_cur = rbest;
      const uint64_t now = GetTickCount64();
      if (now - g_live.said > 10000)
      {
        g_live.said = now;
        LiveSummary("every 10 s");
      }
    }
    if (active != g_active || best != g_cur)
    {
      if (active)
      {
        REXLOG_INFO("pdz_pt_data_tables: the {} tables apply ({} of its {} lights found)", g_sets[size_t(best)].level, g_sets[size_t(best)].found_last,
                    g_sets[size_t(best)].t.lights.size());
      }
      else
      {
        REXLOG_INFO("pdz_pt_data_tables: no level's tables apply ({} level set(s) read)", g_sets.size());
      }
    }
    g_active = active;
    g_cur = best;
    // (Wed 23 Dec, FIXES item 6) the active set's [[added_lantern]] rows, kept apart for the game thread (pt_objects_Thu03Dec.cpp)
    {
      static const void *s_set = nullptr;
      static size_t s_n = 0;
      const std::vector<std::array<float, 4>> *rows = g_was && active ? &g_sets[size_t(best)].t.lanterns : nullptr;
      const size_t n = rows ? rows->size() : 0;
      if (static_cast<const void *>(rows) != s_set || n != s_n)
      {
        s_set = rows;
        s_n = n;
        std::lock_guard<std::mutex> lock(g_lantern_mutex);
        g_lantern_rows = rows ? *rows : std::vector<std::array<float, 4>>();
        g_lantern_version.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
  uint32_t AddedLanternsVersion() { return g_lantern_version.load(std::memory_order_relaxed); }
  std::vector<std::array<float, 4>> AddedLanternRows()
  {
    std::lock_guard<std::mutex> lock(g_lantern_mutex);
    return g_lantern_rows;
  }

  std::string ActiveLevel() { return g_active && g_cur >= 0 ? g_sets[size_t(g_cur)].level : std::string(); }

  bool LevelActive() { return g_was && g_active; }
  // (Thu 10 Dec, TRACK B) the multiplayer coverage rows apply: the switch is on, the tables are read, and no level's tables apply
  // (p43, Fri 11 Dec: Track B's hand-over, proven live) the coverage rows are in the preset
  static bool CoverageRowsOn() { return REXCVAR_GET(pdz_pt_coverage_rows_Thu10Dec) || pt::Recommended("pdz_pt_coverage_rows_Thu10Dec"); }
  bool MpRowsActive() { return g_was && !g_active && !g_mp_rows.empty() && CoverageRowsOn(); }
  static const MaterialRow *MpRow(uint64_t geometry_key)
  {
    if (!MpRowsActive())
    {
      return nullptr;
    }
    const auto it = g_mp_rows.find(geometry_key);
    return it == g_mp_rows.end() ? nullptr : &it->second;
  }
  float LevelSky() { return LevelActive() ? T().sky : -1.0f; }

  const GlowRow *FindGlow(uint64_t ps_hash)
  {
    if (!LevelActive())
    {
      return nullptr;
    }
    const auto it = T().glows.find(ps_hash);
    return it == T().glows.end() ? nullptr : &it->second;
  }

  bool SeenOnlyPiece(uint64_t geometry_key) { return LevelActive() && T().seen_only.count(geometry_key) != 0; }
  float ShineRoughness(uint64_t geometry_key)
  {
    if (!LevelActive() || !(REXCVAR_GET(pdz_pt_shine_rows_Thu10Dec) || pt::Recommended("pdz_pt_shine_rows_Thu10Dec")))
    {
      return -1.0f;
    }
    const auto it = T().shine.find(geometry_key);
    return it == T().shine.end() ? -1.0f : it->second;
  }

  const MaterialRow *FindMaterial(uint64_t ps_hash)
  {
    if (!LevelActive())
    {
      return nullptr;
    }
    const auto it = T().materials.find(ps_hash);
    return it == T().materials.end() ? nullptr : &it->second;
  }

  // (Thu 10 Dec, TRACK B) the coverage pass's row for a piece (pdz_pt_coverage_rows_Thu10Dec), unless the owner has chosen in the
  // game: his choice (kind_owner in the level table's piece or program row) wins
  static const MaterialRow *CoverageRow(uint64_t ps_hash, uint64_t geometry_key)
  {
    if (!CoverageRowsOn())
    {
      return nullptr;
    }
    const auto it = T().cov_pieces.find(geometry_key);
    if (it == T().cov_pieces.end())
    {
      return nullptr;
    }
    const auto own = T().pieces.find(geometry_key);
    if (own != T().pieces.end() && own->second.kind_owner != Kind::kKeep)
    {
      return nullptr;
    }
    const auto pr = T().materials.find(ps_hash);
    if (own == T().pieces.end() && pr != T().materials.end() && pr->second.kind_owner != Kind::kKeep)
    {
      return nullptr;
    }
    return &it->second;
  }

  const MaterialRow *FindMaterial(uint64_t ps_hash, uint64_t geometry_key)
  {
    if (!LevelActive())
    {
      return MpRow(geometry_key);
    }
    if (const MaterialRow *cr = CoverageRow(ps_hash, geometry_key))
    {
      return cr;
    }
    if (const auto it = T().pieces.find(geometry_key); it != T().pieces.end())
    {
      return &it->second;
    }
    return FindMaterial(ps_hash);
  }

  const MaterialRow *FindPieceOnly(uint64_t geometry_key)
  {
    if (!LevelActive())
    {
      return MpRow(geometry_key);
    }
    if (CoverageRowsOn())
    {
      if (const auto ct = T().cov_pieces.find(geometry_key); ct != T().cov_pieces.end())
      {
        const auto own = T().pieces.find(geometry_key);
        if (own == T().pieces.end() || own->second.kind_owner == Kind::kKeep)
        {
          return &ct->second;
        }
      }
    }
    const auto it = T().pieces.find(geometry_key);
    return it == T().pieces.end() ? nullptr : &it->second;
  }

  bool LightTargetOn() { return REXCVAR_GET(pdz_pt_light_target_Mon07Dec) || pt::Recommended("pdz_pt_light_target_Mon07Dec"); }
  // (Tue 8 Dec, p30) both PROVEN on numbers by the proof runs (Mansion p8 / p4, lvl3 p5, lvl9 p3; the Lab p6): in the preset
  bool LightTarget2On() { return LightTargetOn() && (REXCVAR_GET(pdz_pt_light_target2_Tue08Dec) || pt::Recommended("pdz_pt_light_target2_Tue08Dec")); }
  bool LampMidEdgeOn() { return LightTargetOn() && REXCVAR_GET(pdz_pt_lamp_mid_edge_Wed16Dec); }
  bool LampHandedOn() { return LampsByGlowOn() && REXCVAR_GET(pdz_pt_lamp_handed_Wed16Dec); }
  bool LampHandedAllOn() { return LampHandedOn() && REXCVAR_GET(pdz_pt_lamp_handed_all_Wed16Dec); }
  bool LampMidCurveOn() { return LightTargetOn() && REXCVAR_GET(pdz_pt_lamp_mid_curve_Wed16Dec); }
  bool LampMidOpenOn() { return LightTargetOn() && REXCVAR_GET(pdz_pt_lamp_mid_open_Wed16Dec); }
  bool LampsByGlowOn() { return REXCVAR_GET(pdz_pt_lamps_by_glow_Tue08Dec) || pt::Recommended("pdz_pt_lamps_by_glow_Tue08Dec"); }
  bool LampRareReachOn() { return REXCVAR_GET(pdz_pt_lamp_rare_reach_Tue08Dec) || pt::Recommended("pdz_pt_lamp_rare_reach_Tue08Dec"); } // (recommended from p35)
  bool LampFlickerOn() { return REXCVAR_GET(pdz_pt_lamp_flicker_Tue08Dec); }

  std::vector<LightAim> LightAims()
  {
    std::vector<LightAim> v;
    for (const auto &[id, r] : T().lights)
    {
      if (r.aim[0] == 0.0f && r.aim[1] == 0.0f && r.aim[2] == 0.0f)
      {
        continue;
      }
      LightAim a;
      a.id = id;
      for (int k = 0; k < 3; ++k)
      {
        a.pos[k] = r.pos[k];
        a.aim[k] = r.aim[k];
      }
      a.reach = std::max(r.reach_rare, 100.0f);
      v.push_back(a);
    }
    return v;
  }

  bool RareSurfacesOn() { return REXCVAR_GET(pdz_pt_rare_surfaces_Mon07Dec) || pt::Recommended("pdz_pt_rare_surfaces_Mon07Dec"); }
  bool MetalCluePerPieceOn() { return RareSurfacesOn() && REXCVAR_GET(pdz_pt_metal_clue_per_piece_Wed09Dec); }
  bool MetalByClueOnly(const MaterialRow &row)
  {
    return !row.piece && row.kind_owner == Kind::kKeep && row.kind_rare == Kind::kMetal && std::strncmp(row.source, "clue:", 5) == 0;
  }

  Kind KindOf(const MaterialRow &row)
  {
    if (row.kind_owner != Kind::kKeep)
    {
      return row.kind_owner;
    }
    // (Mon 14 Dec night, RARE FIRST) the tables' kinds are a layer of ours: without them every surface keeps Rare's own rule
    if (!pt::TableKindsOn())
    {
      return Kind::kKeep;
    }
    if (RareSurfacesOn() && row.kind_rare != Kind::kKeep)
    {
      return row.kind_rare;
    }
    return row.kind;
  }

  // (part 3, testing tool: pdz_pt_material_set_Mon07Dec) a line-by-line edit of the materials table that keeps every comment:
  // the row's kind_owner line is replaced (or added under its program / key line); a new piece row goes at the end
  bool SetKind(uint64_t ps_hash, uint64_t geometry_key, bool piece, Kind kind, std::string &text)
  {
    namespace fs = std::filesystem;
    if (!LevelActive())
    {
      text = "no level's tables apply here: nothing written";
      return false;
    }
    const fs::path file = g_sets[size_t(g_cur)].materials_file; // (chunk 4: the level's own materials file)
    std::ifstream in(file, std::ios::binary);
    if (!in)
    {
      text = "the materials table could not be opened";
      return false;
    }
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);)
    {
      if (!l.empty() && l.back() == '\r')
      {
        l.pop_back();
      }
      lines.push_back(l);
    }
    in.close();
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char stamp[64];
    std::snprintf(stamp, sizeof(stamp), "%04u%02u%02u_%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::error_code ec;
    fs::copy_file(file, fs::path(file.string() + ".bak_" + stamp), fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
      text = "no backup could be made: nothing written";
      return false;
    }
    const char *name = kind == Kind::kMetal ? "metal" : kind == Kind::kGlass ? "glass" : kind == Kind::kDielectric ? "non-metal" : "";
    char ps_text[32], key_text[32];
    std::snprintf(ps_text, sizeof(ps_text), "%016llX", static_cast<unsigned long long>(ps_hash));
    std::snprintf(key_text, sizeof(key_text), "%016llX", static_cast<unsigned long long>(geometry_key));
    const std::string value = kind == Kind::kKeep ? std::string() :
                              std::string("kind_owner = \"") + name + "\"  # the owner in the game, " + stamp;
    const std::string head = piece ? std::string("key = \"") + key_text + "\"" : std::string("program = \"") + ps_text + "\"";
    size_t at = lines.size();
    for (size_t i = 0; i < lines.size(); ++i)
    {
      if (lines[i].rfind(head, 0) == 0 && (!piece || (i > 0 && lines[i - 1] == "[[piece]]")))
      {
        at = i;
        break;
      }
    }
    if (at == lines.size())
    {
      if (!piece)
      {
        text = std::string("program ") + ps_text + " is not in the materials table: nothing written";
        return false;
      }
      if (kind == Kind::kKeep)
      {
        text = "this piece has no row of its own: nothing to clear";
        return true;
      }
      lines.push_back("");
      lines.push_back("[[piece]]");
      lines.push_back(head);
      lines.push_back(std::string("program = \"") + ps_text + "\"");
      lines.push_back(value);
    }
    else
    {
      size_t end = at + 1;
      while (end < lines.size() && lines[end].rfind("[[", 0) != 0)
      {
        ++end;
      }
      size_t own = end;
      for (size_t i = at + 1; i < end; ++i)
      {
        if (lines[i].rfind("kind_owner", 0) == 0)
        {
          own = i;
          break;
        }
      }
      if (own != end)
      {
        if (value.empty())
        {
          lines.erase(lines.begin() + std::ptrdiff_t(own));
        }
        else
        {
          lines[own] = value;
        }
      }
      else if (!value.empty())
      {
        lines.insert(lines.begin() + std::ptrdiff_t(at + 1), value);
      }
    }
    const fs::path tmp = fs::path(file.string() + ".writing");
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      for (const std::string &l : lines)
      {
        out << l << "\n";
      }
      if (!out)
      {
        text = "the table could not be written (backup kept)";
        return false;
      }
    }
    fs::rename(tmp, file, ec);
    if (ec)
    {
      text = "the table could not be replaced (backup kept)";
      return false;
    }
    g_was = false; // (read again next frame: Refresh)
    text = std::string(piece ? "piece " : "program ") + (piece ? key_text : ps_text) + (kind == Kind::kKeep ? " back to the table's kind" : std::string(" set to ") + name) +
           " (backup " + file.filename().string() + ".bak_" + stamp + ")";
    return true;
  }

  // (Mon 7 Dec, p25, the inspector) one of the owner's own lines, set or removed, keeping every other line and comment
  bool SetOwnerLine(uint64_t ps_hash, uint64_t geometry_key, bool piece, const std::string &field, const std::string &value,
                    std::string &previous, std::string &text)
  {
    namespace fs = std::filesystem;
    previous.clear();
    if (!LevelActive())
    {
      text = "no level's tables apply here: nothing written";
      return false;
    }
    const fs::path file = g_sets[size_t(g_cur)].materials_file; // (chunk 4: the level's own materials file)
    std::ifstream in(file, std::ios::binary);
    if (!in)
    {
      text = "the materials table could not be opened";
      return false;
    }
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);)
    {
      if (!l.empty() && l.back() == '\r')
      {
        l.pop_back();
      }
      lines.push_back(l);
    }
    in.close();
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char stamp[64];
    std::snprintf(stamp, sizeof(stamp), "%04u%02u%02u_%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    char ps_text[32], key_text[32];
    std::snprintf(ps_text, sizeof(ps_text), "%016llX", static_cast<unsigned long long>(ps_hash));
    std::snprintf(key_text, sizeof(key_text), "%016llX", static_cast<unsigned long long>(geometry_key));
    const std::string head = piece ? std::string("key = \"") + key_text + "\"" : std::string("program = \"") + ps_text + "\"";
    const std::string line = value.empty() ? std::string() : field + " = " + value + "  # the owner in the game (inspector), " + stamp;
    size_t at = lines.size();
    for (size_t i = 0; i < lines.size(); ++i)
    {
      if (lines[i].rfind(head, 0) == 0 && i > 0 && lines[i - 1] == (piece ? "[[piece]]" : "[[material]]"))
      {
        at = i;
        break;
      }
    }
    if (at == lines.size())
    {
      if (!piece)
      {
        text = std::string("program ") + ps_text + " is not in the materials table: nothing written";
        return false;
      }
      if (value.empty())
      {
        text = "this piece has no row of its own: nothing to clear";
        return true;
      }
      lines.push_back("");
      lines.push_back("[[piece]]");
      lines.push_back(head);
      lines.push_back(std::string("program = \"") + ps_text + "\"");
      lines.push_back(line);
    }
    else
    {
      size_t end = at + 1;
      while (end < lines.size() && lines[end].rfind("[[", 0) != 0)
      {
        ++end;
      }
      size_t own = end;
      for (size_t i = at + 1; i < end; ++i)
      {
        if (lines[i].rfind(field + " ", 0) == 0 || lines[i].rfind(field + "=", 0) == 0)
        {
          own = i;
          break;
        }
      }
      if (own != end)
      {
        // the old value: after '=', up to a comment
        std::string v = lines[own].substr(lines[own].find('=') + 1);
        if (const size_t hash = v.find('#'); hash != std::string::npos)
        {
          v = v.substr(0, hash);
        }
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
        {
          v.erase(v.begin());
        }
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
        {
          v.pop_back();
        }
        previous = v;
        if (line.empty())
        {
          lines.erase(lines.begin() + std::ptrdiff_t(own));
          // (a piece row the inspector made and now emptied: the whole row goes, so the piece follows its program again)
          if (piece && at > 0 && lines[at - 1] == "[[piece]]")
          {
            size_t e = at + 1;
            bool only_ids = true;
            for (; e < lines.size() && lines[e].rfind("[[", 0) != 0; ++e)
            {
              only_ids = only_ids && (lines[e].empty() || lines[e].rfind("program = ", 0) == 0);
            }
            if (only_ids)
            {
              size_t b = at - 1;
              if (b > 0 && lines[b - 1].empty())
              {
                --b;
              }
              while (e > at + 1 && lines[e - 1].empty() && e < lines.size())
              {
                --e; // (keep the blank line before the next row)
              }
              lines.erase(lines.begin() + std::ptrdiff_t(b), lines.begin() + std::ptrdiff_t(e));
            }
          }
        }
        else
        {
          lines[own] = line;
        }
      }
      else if (!line.empty())
      {
        lines.insert(lines.begin() + std::ptrdiff_t(at + 1), line);
      }
      else
      {
        text = "nothing to clear";
        return true;
      }
    }
    std::error_code ec;
    fs::copy_file(file, fs::path(file.string() + ".bak_" + stamp), fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
      text = "no backup could be made: nothing written";
      return false;
    }
    const fs::path tmp = fs::path(file.string() + ".writing");
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      for (const std::string &l : lines)
      {
        out << l << "\n";
      }
      if (!out)
      {
        text = "the table could not be written (backup kept)";
        return false;
      }
    }
    fs::rename(tmp, file, ec);
    if (ec)
    {
      text = "the table could not be replaced (backup kept)";
      return false;
    }
    g_was = false; // (read again next frame: Refresh)
    text = std::string(piece ? "piece " : "program ") + (piece ? key_text : ps_text) + ": " + field + " " +
           (value.empty() ? std::string("cleared") : "= " + value) + " (backup " + file.filename().string() + ".bak_" + stamp + ")";
    REXLOG_INFO("pdz_pt_inspector: table: {}", text);
    return true;
  }

  std::vector<LightNear> LightsNear(const float p[3], size_t most)
  {
    std::vector<LightNear> out;
    if (!g_was)
    {
      return out;
    }
    for (const auto &[id, r] : T().lights)
    {
      if (r.by_fp)
      {
        continue; // (Thu 24 Dec: a clean row has no place of its own; the inspector's list needs the full tables)
      }
      const float dx = r.pos[0] - p[0], dy = r.pos[1] - p[1], dz = r.pos[2] - p[2];
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      const float reach = std::max({r.reach, r.reach_rare, r.reach_target, r.reach_target2, r.reach_glowlamp});
      if (d <= reach)
      {
        out.push_back({r, d});
      }
    }
    std::sort(out.begin(), out.end(), [](const LightNear &a, const LightNear &b) { return a.dist < b.dist; });
    if (out.size() > most)
    {
      out.resize(most);
    }
    return out;
  }
} // namespace pdz::native::pt::data
