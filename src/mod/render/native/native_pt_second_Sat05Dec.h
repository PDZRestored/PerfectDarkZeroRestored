// (Sat 5 Dec, path tracing part 6) kPtSecond: material-pass programs (sorted) that fetch a gloss (specular) map, a
// reflection mask or a glow map with ANOTHER plain texture coordinate than their colour's (or have a constant colour, so
// the traced scene kept no coordinate for them at all). interp: that coordinate's interpolator in the material pass's
// vertex program; maps: which maps use it (1 the gloss map, 2 the reflection mask, 4 the glow map).
// Made by scripts/second_slot_Sat05Dec.py of the job folder from Rare's translated programs (60 programs).
#pragma once
#include <cstdint>
namespace pdz::native::pt
{
  struct SecondCoord
  {
    uint64_t hash;
    uint8_t interp, maps;
  };
  inline constexpr SecondCoord kPtSecond[] = {
      {0x0DEB58F78897F544ull, 4, 4}, // colour by interpolator 3
      {0x151840597EBA5263ull, 3, 4}, // colour by a constant
      {0x156E1FCA610A72AAull, 4, 1}, // colour by interpolator 3
      {0x1F54720E4299AF1Full, 4, 1}, // colour by interpolator 3
      {0x2027D8A916247838ull, 4, 4}, // colour by interpolator 3
      {0x205E13220451CB19ull, 4, 4}, // colour by interpolator 3
      {0x21901355C7FEB931ull, 4, 4}, // colour by interpolator 3
      {0x24F88E97BC13B86Dull, 3, 4}, // colour by a constant
      {0x29A15D895AD01456ull, 3, 4}, // colour by a constant
      {0x2CAD45E00AF1400Eull, 3, 4}, // colour by a constant
      {0x31D44EAE60A0F2B8ull, 4, 1}, // colour by interpolator 3
      {0x3457AF0CCF1FF705ull, 3, 1}, // colour by a constant
      {0x37814D42F74F4B6Full, 3, 4}, // colour by a constant
      {0x3BF4FB49435CD72Bull, 4, 4}, // colour by interpolator 3
      {0x59319D541ED7361Dull, 3, 4}, // colour by a constant
      {0x5D3F7DC5FE5635A0ull, 3, 1}, // colour by a constant
      {0x6B004DCAD5562E29ull, 3, 3}, // colour by a constant
      {0x6EE3A0511E17DD40ull, 4, 1}, // colour by interpolator 3
      {0x703BC7D1982C3513ull, 3, 3}, // colour by a constant
      {0x734E9B267815F9FBull, 3, 4}, // colour by a constant
      {0x76E0A1F181FE7493ull, 3, 4}, // colour by a constant
      {0x7EB239BA1C588AEBull, 3, 4}, // colour by a constant
      {0x80647355C06F4201ull, 4, 3}, // colour by interpolator 3
      {0x83D37244809F14D3ull, 6, 4}, // colour by its own made coordinate
      {0x876C88BA6CAA25A4ull, 4, 4}, // colour by interpolator 3
      {0x876F7B4C89EDAA5Cull, 3, 5}, // colour by a constant
      {0x8D80FBF11CD9AD84ull, 4, 3}, // colour by interpolator 3
      {0x91F3BE656E9CAFD0ull, 3, 2}, // colour by a constant
      {0x92EE51705EF93098ull, 4, 4}, // colour by interpolator 3
      {0x9354BD56D69E6AA8ull, 4, 4}, // colour by interpolator 3
      {0x9A737B34BDEA3F41ull, 4, 3}, // colour by interpolator 3
      {0xA1671A9DDD00193Eull, 6, 4}, // colour by its own made coordinate
      {0xA4ABB5AEC565A64Dull, 4, 1}, // colour by interpolator 3
      {0xA72083A6B0DB02FCull, 4, 1}, // colour by interpolator 3
      {0xA7B25D43FD9E960Cull, 3, 4}, // colour by a constant
      {0xABD60B09689E6360ull, 3, 1}, // colour by a constant
      {0xAD770A9A26A1BBCCull, 3, 4}, // colour by a constant
      {0xAE3313B48F7B5CA9ull, 4, 1}, // colour by interpolator 3
      {0xAECF6734EA09F807ull, 3, 4}, // colour by a constant
      {0xB848FA6CC5B48B90ull, 3, 4}, // colour by a constant
      {0xB9512FE0B723D4D9ull, 3, 1}, // colour by a constant
      {0xBAE281BDA031708Bull, 4, 4}, // colour by interpolator 3
      {0xBDC23A7EBD5B4E0Full, 4, 4}, // colour by interpolator 3
      {0xC38CDCC38F87C279ull, 6, 4}, // colour by its own made coordinate
      {0xCA27341F7DD1EF41ull, 4, 4}, // colour by interpolator 3
      {0xCE2170F149F27F00ull, 4, 1}, // colour by interpolator 3
      {0xCF7894A17838B462ull, 4, 4}, // colour by interpolator 3
      {0xD04443EF01079B46ull, 4, 4}, // colour by interpolator 3
      {0xD25AB09BED228A8Cull, 3, 4}, // colour by a constant
      {0xD641386FA9D64358ull, 3, 1}, // colour by a constant
      {0xD6AB85F7D911F960ull, 3, 4}, // colour by a constant
      {0xE4E97A911ACE1583ull, 3, 4}, // colour by a constant
      {0xEDBD6E17949400BEull, 3, 4}, // colour by a constant
      {0xEE26FDFBB329CC08ull, 4, 1}, // colour by interpolator 3
      {0xF1AC188800819068ull, 4, 1}, // colour by interpolator 3
      {0xF37EF68C979631ACull, 4, 1}, // colour by interpolator 3
      {0xF47F3D4FD2546DEDull, 4, 1}, // colour by interpolator 3
      {0xF8ED294202EF5A00ull, 4, 1}, // colour by interpolator 3
      {0xF97CA6C2B4947012ull, 3, 4}, // colour by a constant
      {0xFBD73B7FAF175332ull, 4, 2}, // colour by interpolator 3
  };
} // namespace pdz::native::pt
