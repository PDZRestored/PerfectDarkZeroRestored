// (Tue 8 Dec, TRACK B) Full path tracing's CHARACTER MATERIALS TABLE: pt_data\materials_characters_Tue08Dec.toml next to the
// exe. Until now only the levels had a materials pass; Jo, the enemies and the held guns got the default reading of Rare's
// gloss, or the kind of whatever level piece happened to share their material program. A row names one of Rare's character
// materials (by Rare's own model name, its material program and, where one program serves several materials of a model, its
// colour map's size) and says what it is, the standard way: a non-metal's or a metal's reflectance seen head-on, and the
// range its roughness may take (Rare's own gloss, texel by texel, kept inside it). Each group of rows (skin, outfits, ...)
// has its own switch, off. Nothing here changes gameplay or the picture with tracing off.
#pragma once
#include <cstdint>
#include <string>

namespace pdz::native::pt::chars
{
  struct Row
  {
    std::string group, model, note;
    // (Thu 24 Dec, the clean table) the model name part as a fingerprint and its length: a piece's names hold the part when one of
    // their stretches of that length has this fingerprint. first_person: the row for the gun and hands of Jo's own view
    uint64_t model_fp = 0;
    uint32_t model_len = 0;
    bool first_person = false;
    uint64_t program = 0;          // Rare's material program (0 = any)
    uint32_t colour_w = 0, colour_h = 0; // its colour map's size (0 = any)
    int kind = 0;                  // 0 Rare's own rule, 1 non-metal, 2 metal by its colour texture, 3 metal (the materials table's numbers)
    bool f0_set = false;           // the row gives an f0 (a metal-texture row without one takes Rare's reflection strength)
    bool f0_rare = false;          // a metal's F0 is Rare's own specular colour (its tint), not the row's f0
    float f0[3] = {0.04f, 0.04f, 0.04f};
    float rough_lo = 0.0f, rough_hi = 0.0f; // the roughness range Rare's gloss is kept in (0 0 = Rare's gloss as it is)
    bool coat = false;             // (Wed 9 Dec) Rare's painted reflection becomes a traced coat (pdz_pt_char_coat_Wed09Dec)
  };
  bool AnyOn();   // one of the groups' switches is on (the caller also needs full path tracing on)
  uint32_t State(); // which groups' switches are on, a bit each (a piece's row is looked up again when it changes)
  void Refresh(); // the renderer's thread, once a frame: (re)reads the file when a switch has just come on
  // the row for a piece: its material program, Rare's model names of its object (the census's name chain; "" = not known)
  // and its colour map's size. Only rows of a group whose switch is on. nullptr = none
  // (Wed 9 Dec, TRACK B) pdz_pt_char_coat_Wed09Dec: 0 off, 1 a clear lacquer coat (F0 0.04, Fresnel) where Rare's painted-
  // reflection mask lies, 2 Rare's own painted strength (weight x its picture's average), traced. Rows with coat = true only
  int32_t CoatMode();
  const Row *Find(uint64_t program, const std::string &names, uint32_t colour_w, uint32_t colour_h, bool first_person);
} // namespace pdz::native::pt::chars
