// (Tue 8 Dec, TRACK B) the character materials table: see native_pt_chars_Tue08Dec.h
#include "native_pt_chars_Tue08Dec.h"
#include "native_pt_Wed02Dec.h" // (p40) pt::Recommended
#include "native_pt_data_Mon07Dec.h" // (Thu 24 Dec) pdz_pt_live_light_data_Thu24Dec, the comparison

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <toml++/toml.hpp>

REXCVAR_DEFINE_BOOL(pdz_pt_char_skin_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, the character materials pass; off): SKIN (Jo's and the enemies' faces, "
                    "arms, hands) is lit the standard way for skin: a non-metal reflecting 2.8 % head-on, with a soft, fairly rough "
                    "sheen (Rare's own gloss, texel by texel, kept between the table's two roughness values), in place of Rare's "
                    "painted-highlight rule, which gave skin a grainy semi-gloss. The rows: pt_data\\materials_characters_Tue08Dec.toml, "
                    "group \"skin\". Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_pt_char_outfits_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, the character materials pass; off): OUTFITS: Jo's suits (the Datacore's "
                    "black leather suit, the club outfit, the adventure and Carrington suits) and the enemies' cloth are non-metals lit "
                    "the standard way, each with Rare's own gloss kept inside its row's roughness range and Rare's own highlight where "
                    "it says more. The rows: pt_data\\materials_characters_Tue08Dec.toml, group \"outfits\". Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_armour_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, the character materials pass; off): ARMOUR: the enemies' hard armour (the "
                    "Datacore troopers' white armour, vests, helmets) by the table's rows of group \"armour\" "
                    "(pt_data\\materials_characters_Tue08Dec.toml). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_hair_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, the character materials pass; off): HAIR, eyes, teeth and lashes by the "
                    "table's rows of group \"hair\" (pt_data\\materials_characters_Tue08Dec.toml). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_jewellery_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, the character materials pass; off): JEWELLERY (Jo's necklace and other "
                    "worn metal) by the table's rows of group \"jewellery\" (pt_data\\materials_characters_Tue08Dec.toml). Off = as "
                    "before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_char_guns_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec, TRACK B, the character materials pass; off): the HELD GUNS (Jo's own in her view, "
                    "and the guns in the world's hands) by the table's rows of group \"guns\": each part from Rare's own values (its "
                    "specular colour, its painted-reflection weight, its gloss), a metal or a non-metal, in place of one rule for "
                    "every part (pt_data\\materials_characters_Tue08Dec.toml). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_pt_char_coat_Wed09Dec, 0, "Render",
                     "Full path tracing (Wed 9 Dec, TRACK B, the character pass; 0 = off): where Rare painted a reflection onto a "
                     "character (its environment map, weight x a mask: the Datacore troopers' white armour, vests and helmets, the "
                     "shiny suits, the wet of the eyes), that reflection is traced as a SHARP COAT over the row's material, instead of "
                     "being dropped (with a character row on, only the row's rough sheen was left: the tester Wed 9 Dec, 'guards still "
                     "aren't shiny'). 1 = a clear lacquer coat, the standard way (4 % head-on rising to a mirror at grazing angles, "
                     "Schlick), only where Rare's mask lies; 2 = Rare's own strength (its weight x its painted picture's average "
                     "brightness x its rise at the edges, as Rare's program adds it), traced. Rows with coat = true in "
                     "pt_data\materials_characters_Tue08Dec.toml only; needs that row's group switch on. Off = as before")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::pt::chars
{
  namespace
  {
    struct Group
    {
      const char *name;
      bool (*on)();
    };
    const Group kGroups[] = {
        {"skin", [] { return bool(REXCVAR_GET(pdz_pt_char_skin_Tue08Dec)) || pt::Recommended("pdz_pt_char_skin_Tue08Dec"); }}, // (p40: in the preset)
        {"outfits", [] { return bool(REXCVAR_GET(pdz_pt_char_outfits_Tue08Dec)) || pt::Recommended("pdz_pt_char_outfits_Tue08Dec"); }}, // (p40: in the preset)
        {"armour", [] { return bool(REXCVAR_GET(pdz_pt_char_armour_Tue08Dec)) || pt::Recommended("pdz_pt_char_armour_Tue08Dec"); }}, // (p40: in the preset)
        {"hair", [] { return bool(REXCVAR_GET(pdz_pt_char_hair_Tue08Dec)) || pt::Recommended("pdz_pt_char_hair_Tue08Dec"); }}, // (p40: in the preset)
        {"jewellery", [] { return bool(REXCVAR_GET(pdz_pt_char_jewellery_Tue08Dec)) || pt::Recommended("pdz_pt_char_jewellery_Tue08Dec"); }}, // (p40: in the preset)
        {"guns", [] { return bool(REXCVAR_GET(pdz_pt_char_guns_Tue08Dec)); }},
    };
    std::vector<Row> g_rows;
    std::vector<Row> g_ref_rows; // (Thu 24 Dec, TESTING: pdz_test_clean_compare_Thu24Dec) the full table beside the clean one
    bool g_was = false;
    uint32_t g_generation = 0;
    // (Thu 24 Dec) 64-bit FNV-1a from the seed of "pdz-char|"
    uint64_t NameFp(const char *s, size_t n)
    {
      static const uint64_t seed = []
      {
        uint64_t h = 0xcbf29ce484222325ull;
        for (const char c : std::string("pdz-char|"))
        {
          h = (h ^ uint8_t(c)) * 0x100000001b3ull;
        }
        return h;
      }();
      uint64_t h = seed;
      for (size_t i = 0; i < n; ++i)
      {
        h = (h ^ uint8_t(s[i])) * 0x100000001b3ull;
      }
      return h;
    }
    bool HoldsPart(const std::string &names, uint64_t fp, uint32_t len)
    {
      for (size_t i = 0; len != 0 && i + len <= names.size(); ++i)
      {
        if (NameFp(names.data() + i, len) == fp)
        {
          return true;
        }
      }
      return false;
    }
    bool GroupOn(const std::string &group)
    {
      for (const Group &g : kGroups)
      {
        if (group == g.name)
        {
          return g.on();
        }
      }
      return false;
    }
    void LoadFile(const std::filesystem::path &file, std::vector<Row> &g_rows);
    void Load()
    {
      wchar_t exe[MAX_PATH] = {};
      GetModuleFileNameW(nullptr, exe, MAX_PATH);
      const std::filesystem::path base = std::filesystem::path(exe).parent_path();
      std::error_code ec;
      // (Thu 24 Dec, pdz_pt_live_light_data_Thu24Dec) off: the full working table, where it is kept (this PC only)
      const bool full = !pt::data::LiveDataOn() && std::filesystem::exists(base / "pt_data_full" / "materials_characters_Tue08Dec.toml", ec);
      LoadFile(base / (full ? "pt_data_full" : "pt_data") / "materials_characters_Tue08Dec.toml", g_rows);
      g_ref_rows.clear();
      if (pt::data::CompareOn())
      {
        LoadFile(base / "pt_data_full" / "materials_characters_Tue08Dec.toml", g_ref_rows);
        REXLOG_INFO("pdz_clean_compare: characters table: {} rows in pt_data, {} in pt_data_full{}", g_rows.size(), g_ref_rows.size(),
                    g_rows.size() == g_ref_rows.size() ? "" : " : DIFFERENT");
      }
      ++g_generation;
    }
    void LoadFile(const std::filesystem::path &file, std::vector<Row> &g_rows)
    {
      g_rows.clear();
      std::error_code ec;
      if (!std::filesystem::exists(file, ec))
      {
        REXLOG_WARN("pdz_pt_chars: no table ({}): the character material switches do nothing", file.string());
        return;
      }
      try
      {
        const toml::table t = toml::parse_file(file.string());
        if (const toml::array *a = t["character"].as_array())
        {
          for (const toml::node &n : *a)
          {
            const toml::table *e = n.as_table();
            if (!e)
            {
              continue;
            }
            Row r;
            r.group = (*e)["group"].value_or(std::string());
            r.model = (*e)["model"].value_or(std::string());
            for (char &ch : r.model)
            {
              ch = char(std::tolower(static_cast<unsigned char>(ch))); // (the piece's names are compared in lower case)
            }
            r.note = (*e)["note"].value_or(std::string());
            r.first_person = (*e)["first_person"].value_or(false) || r.model == "first-person";
            r.model_fp = std::strtoull((*e)["model_fp"].value_or(std::string("0")).c_str(), nullptr, 16);
            r.model_len = uint32_t((*e)["model_len"].value_or(0));
            if (r.first_person)
            {
              r.model.clear();
            }
            r.program = std::strtoull((*e)["program"].value_or(std::string("0")).c_str(), nullptr, 16);
            if (const toml::array *cm = (*e)["colour_map"].as_array(); cm && cm->size() == 2)
            {
              r.colour_w = uint32_t((*cm)[0].value_or(0));
              r.colour_h = uint32_t((*cm)[1].value_or(0));
            }
            const std::string kind = (*e)["kind"].value_or(std::string("keep"));
            // ("metal-texture": a metal whose F0 is its colour texture x the row's f0; "metal": the row's f0, or with
            // f0_rare = true Rare's own specular colour, which is what Rare gave its metals for a tint)
            r.kind = kind == "non-metal" || kind == "dielectric" ? 1 : kind == "metal-texture" ? 2 : kind == "metal" ? 3 : 0;
            r.f0_rare = (*e)["f0_rare"].value_or(false);
            r.coat = (*e)["coat"].value_or(false);
            if (const toml::array *f = (*e)["f0"].as_array(); f && f->size() == 3)
            {
              for (int k = 0; k < 3; ++k)
              {
                r.f0[k] = float((*f)[size_t(k)].value_or(0.04));
              }
              r.f0_set = true;
            }
            else if (const auto f1 = (*e)["f0"].value<double>())
            {
              r.f0[0] = r.f0[1] = r.f0[2] = float(*f1);
              r.f0_set = true;
            }
            if (const toml::array *rg = (*e)["roughness"].as_array(); rg && rg->size() == 2)
            {
              r.rough_lo = float((*rg)[0].value_or(0.0));
              r.rough_hi = float((*rg)[1].value_or(0.0));
            }
            else if (const auto r1 = (*e)["roughness"].value<double>())
            {
              r.rough_lo = r.rough_hi = float(*r1);
            }
            if (r.group.empty() || (r.model.empty() && r.model_len == 0 && !r.first_person && r.program == 0))
            {
              continue; // (a row must say which group's switch it belongs to and name a model or a program)
            }
            g_rows.push_back(r);
          }
        }
        REXLOG_INFO("pdz_pt_chars: table read: {} rows ({})", g_rows.size(), file.string());
      }
      catch (const toml::parse_error &err)
      {
        REXLOG_WARN("pdz_pt_chars: the table does not parse ({}): {}", file.string(), std::string(err.description()));
        g_rows.clear();
      }
    }
  } // namespace
  bool AnyOn()
  {
    for (const Group &g : kGroups)
    {
      if (g.on())
      {
        return true;
      }
    }
    return false;
  }
  uint32_t State()
  {
    uint32_t s = 0, bit = 1;
    for (const Group &g : kGroups)
    {
      s |= g.on() ? bit : 0u;
      bit <<= 1;
    }
    s |= (g_generation & 0xFFFFu) << 16; // (Thu 24 Dec: the table was read again, so every piece's row is looked up again)
    return s;
  }
  void Refresh()
  {
    const bool on = AnyOn();
    static bool s_live = true, s_compare = false;
    const bool live = pt::data::LiveDataOn(), compare = pt::data::CompareOn();
    if (on && (!g_was || live != s_live || compare != s_compare))
    {
      s_live = live;
      s_compare = compare;
      Load();
    }
    g_was = on;
  }
  int32_t CoatMode()
  {
    const int32_t v = std::clamp<int32_t>(REXCVAR_GET(pdz_pt_char_coat_Wed09Dec), 0, 2);
    return v == 0 && pt::Recommended("pdz_pt_char_coat_Wed09Dec") ? 2 : v; // (p40: in the preset at 2, Rare's own strength)
  }
  namespace
  {
    const Row *FindIn(const std::vector<Row> &rows, uint64_t program, const std::string &names, uint32_t colour_w, uint32_t colour_h, bool first_person)
    {
      for (const Row &r : rows)
      {
        if ((r.program != 0 && r.program != program) || (r.colour_w != 0 && (r.colour_w != colour_w || r.colour_h != colour_h)))
        {
          continue;
        }
        // "first-person": the gun and hands Jo carries in her own view (no pool object's name reaches them)
        if (r.first_person)
        {
          if (!first_person)
          {
            continue;
          }
        }
        else if (r.model_len != 0) // (Thu 24 Dec, the clean table: the name part by its fingerprint)
        {
          if (!HoldsPart(names, r.model_fp, r.model_len))
          {
            continue;
          }
        }
        else if (!r.model.empty() && names.find(r.model) == std::string::npos)
        {
          continue;
        }
        if (GroupOn(r.group))
        {
          return &r;
        }
      }
      return nullptr;
    }
  } // namespace
  const Row *Find(uint64_t program, const std::string &names, uint32_t colour_w, uint32_t colour_h, bool first_person)
  {
    const Row *row = FindIn(g_rows, program, names, colour_w, colour_h, first_person);
    if (!g_ref_rows.empty() && pt::data::CompareOn())
    {
      // (TESTING) the same lookup in the full table: the same row number, or none in both
      const Row *ref = FindIn(g_ref_rows, program, names, colour_w, colour_h, first_person);
      const ptrdiff_t a = row ? row - g_rows.data() : -1, b = ref ? ref - g_ref_rows.data() : -1;
      pt::data::NoteCharacter(a == b, a == b ? std::string() : fmt::format("program {:016X}, names '{}': row {} of the clean table, row {} of the full one",
                                                                         static_cast<unsigned long long>(program), names.substr(0, 80), a, b));
    }
    return row;
  }
} // namespace pdz::native::pt::chars
