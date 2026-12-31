// (Mon 7 Dec, TRACK B, steps 4 and 5) One light per glowing object, and a light list per area.
//
// Rare draws a level's glowing surfaces (neon strips, signs, screens, the skyline's lit windows) as pieces of its world
// parts: one piece is every strip of one material in a large part of the level (the Datacore's largest is 137 m across,
// 3,000 triangles). Sampled as one light, such a piece gives a point 100 m away as often as the strip beside the surface.
//
// Here the static scene's glowing pieces are split into OBJECTS on the CPU (their vertices are read back from the GPU once):
// triangles that share a corner are one object (a strip, a sign), a long object is cut into lengths of a few metres, and
// far, crowded pieces (a skyline's windows) are grouped by place. An object is one light: its area, its triangles (picked
// by area), its mean glow (Rare's glow colour x the mean of its glow map, measured by a GPU pass: Calibrate). The surface
// itself is then "seen only": a path that meets it takes no light from it (the light comes from the object's pick).
//
// Step 5: THE AREAS' LISTS. Three nested grids of areas round the camera (cells of 2.5 m, 10 m and 40 m; 32 x 16 x 32
// cells each, so +-40 m, +-160 m and +-640 m), made again in the background when the camera has moved 8 m. Each area's
// list holds the 32 objects that can matter most there (their unshadowed light at the area), with the running share
// for the pick. A surface picks from its area's list seven times in eight and from the whole level's objects once in
// eight (so no object's light is lost; the pick's density is the two together).
//
// The buffer (one ByteAddressBuffer, t26; offsets in bytes from its start):
//   0 objects, 4 the listed-pieces bitmap, 8 its bits (static geometry indices), 12 objects' records, 16 triangles,
//   20 the grids' table (0 = no lists), 24 the lists' entries, 28 the level-wide pick's running shares, 32 grids,
//   36 the areas
//   a grid (32 bytes): its low corner (world) xyz, 1 / cell size | cells x, y, z, its first area
//   an object (48 bytes): centre (world) xyz, area | geometry, first triangle, triangles, its share of the level-wide pick |
//                         its mean glow map (x Rare's glow colour = its glow) rgb, radius
//   a triangle (8 bytes): the piece's triangle, the running share of the object's area
//   an area (8 bytes): first entry, entries; an entry (8 bytes): the object, the running share of the area's sum
#pragma once

#include <cstdint>
#include <vector>

namespace pdz::native::pt::gobj
{
  struct Piece
  {
    uint32_t gi = 0, tris = 0;
    uint64_t key = 0;
    float emis[3] = {0.0f, 0.0f, 0.0f}; // Rare's glow colour (the largest seen), as the material record has it
    uint32_t first = 0;                 // (the build) its first vertex in Input::verts
    uint32_t flags = 0;                 // the material record's flags (512 glass, 128 water, 34 cut out by its texture)
  };
  constexpr uint32_t kVertexBytes = 20; // the static scene's vertex: world position, mesh UV
  constexpr uint32_t kObjectBytes = 48;
  constexpr uint32_t kHeadBytes = 80;
  constexpr uint32_t kMostObjects = 32000;
  constexpr uint32_t kListGrids = 3, kListDimX = 32, kListDimY = 16, kListDimZ = 32, kListMost = 32;
  constexpr float kListCellCm = 250.0f; // the finest grid's cell; each next grid's is 4 times that
  struct Input
  {
    std::vector<Piece> pieces;
    std::vector<uint8_t> verts;
    uint32_t geos = 0;      // the static scene's geometries (the bitmap's bits)
    float exponent = 1.0f;  // Rare's screen values to light (PfDec)
    float strength = 1.0f;  // the glow's strength (sgi.w)
  };
  struct Built
  {
    std::vector<uint8_t> bytes; // the buffer, without areas
    uint32_t objects = 0, triangles = 0, pieces = 0, connected = 0;
    float cut_cm = 0.0f;
    double ms = 0.0;
    std::vector<uint32_t> piece_of; // an object's piece (Input::pieces)
  };
  // the pieces' triangles into objects (a worker thread)
  void Build(const Input &in, Built &out);
  // after the calibration (the objects' mean glow maps are in their records): the level-wide pick's shares by their real
  // light
  void SetShares(const Input &in, Built &b);
  // the objects' light (glow x mean glow map x area) by the kind of their piece: 0 solid, 1 glass, 2 water, 3 cut out
  // by its texture. With drop: the glass and water objects' mean glow map is set to 0 (a path's ray never meets glass
  // or water, so the old sampling never took light from them: they are seen, they light nothing)
  void KindShares(const Input &in, Built &b, bool drop, double out[4]);
  // the areas' lists round `centre` (world; a worker thread): the bytes that go at ListsOffset(b) of the buffer (the
  // grids' table, the areas, the entries), and the header's fields for them
  struct Lists
  {
    std::vector<uint8_t> bytes;
    uint32_t cells = 0, refs = 0, most = 0, empty = 0;
    float centre[3] = {0.0f, 0.0f, 0.0f};
    double ms = 0.0;
    // (the log) the list of the area the centre is in: the object and its share, largest first (up to 8)
    uint32_t top_obj[8] = {};
    float top_share[8] = {};
    uint32_t top = 0;
  };
  inline uint32_t ListsOffset(const Built &b) { return uint32_t((b.bytes.size() + 3) & ~size_t(3)); }
  constexpr uint32_t kListCells = kListGrids * kListDimX * kListDimY * kListDimZ;
  constexpr uint32_t kListsWorstBytes = kListGrids * 32 + kListCells * 8 + kListCells * kListMost * 8;
  void BuildLists(const Input &in, const Built &b, const float centre[3], Lists &out);
  // the header's fields for lists copied to `at` (ListsOffset) of a buffer
  void PutListsHeader(uint8_t *buffer, uint32_t at);
} // namespace pdz::native::pt::gobj
