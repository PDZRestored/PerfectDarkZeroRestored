// Water reflection with a visible set of its own (Wed 25 Nov 2026; pdz_fix_reflection_own_view). TU3 addresses.
//
// Rare's reflection pass sub_82621BE8 builds a mirrored view on its stack, raises the byte 82E3C69F and draws the
// scene bucket sub_82622510 (r7 view, r8 view-projection, r9 projection). The world drawer sub_82710CC0 draws a room's
// geometry only when the room's bit (room + 76) is set in the array at [82E22568] (the main view's visible rooms,
// copied from the view's record +12 by sub_82714FF8; MSB-first bytes). So rooms the main camera does not see are
// missing from the water.
//
// pdz_fix_reflection_own_view (the fix): the reflection gets a visible-room set of its own, built per reflection pass
// from Rare's own data, in a private bit array (Rare's array is never written; the drawer's pointer is swapped only
// for the drawer's calls inside the reflection, transparency_water.cpp SeeAllParts, and put back):
//   - every room the main view sees (Rare's set: what the reflection drew before), plus
//   - every other room whose box (room +4 min, +16 max) is inside the MIRRORED camera's frustum (the pass's view r7 x
//     projection r9, Rare's row-vector matrices), when
//     * the main eye is above the reflection's plane (under it the reflection keeps Rare's set: deep under water on
//       Datacore the plane is y -460 and the mirrored eye far above the sea),
//     * the room is not room 0 (a box round the whole level: the outdoor world),
//     * on Datacore / Trinity Infiltration / Trinity Escape (Rare's water-line levels 0 / 7 / 8, the rule of the water
//       camera 82217838: sky and lighting by the eye above / below y 0) the room's box is wholly on the main eye's side
//       of y 0. The sky dome is an object and objects keep the main view's set, so the reflection keeps the main view's
//       sky dome.
// The bit order is the drawer's own mask table 82D341B8.
//
// Research: pdz_reflection_log dumps the level's room records once (for their bounds) and logs,
// every pdz_reflection_log_every reflection passes, the main eye, the main visible-room count and the mirrored
// camera's view-projection matrix. Nothing is changed by it.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_BOOL(pdz_reflection_log, false, "Debug",
                    "Log only (Wed 25 Nov): the water reflection pass's inputs ('pdz_refl:' lines): the level's rooms "
                    "once, then the main eye, the main view's visible rooms and the reflection's own set")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_game_fixes);                // src/game_cvars.cpp
REXCVAR_DECLARE(bool, pdz_fix_reflection_visibility); // transparency_water.cpp (Thu 26 Nov: the per-level original fix)
REXCVAR_DECLARE(bool, pdz_fix_reflection_rects_all);  // transparency_water.cpp

REXCVAR_DEFINE_BOOL(pdz_fix_reflection_own_view, true, "Render",
                    "Water reflections (Wed 25 Nov): the reflection draws the rooms its own mirrored camera can see, "
                    "not only the rooms of the main picture, so tall buildings stay in the water when they leave the "
                    "screen; never rooms from the other side of the water line or a different sky (Datacore, Trinity). "
                    "Off: as on the Xbox 360")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fix_reflection_rects, true, "Render",
                    "Water reflections, round 2 (Wed 25 Nov): with pdz_fix_reflection_own_view, the reflection draws its "
                    "rooms without the main view's per-room screen rectangles (the game cuts each room to where it sits "
                    "on the MAIN screen, and skips a room that has none: the towers vanished from the water when turning "
                    "left or right). Off: the rectangles as in the main view")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_reflection_log_every, 60, "Debug", "pdz_reflection_log: one line every N reflection passes")
    .range(1, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8;     // +12 -> the world's view data (tables)
  constexpr uint32_t kBuffer = 0x82FBE3C0;   // frame buffer index
  constexpr uint32_t kVisibleBits = 0x82E22568;
  constexpr uint32_t kViews = 0x82D69048;    // the views (4 pointers); view + 948 = its eye, +60 its camera
  constexpr uint32_t kMaskTable = 0x82D341B8; // the drawer's bit masks for (bit & 7)
  constexpr uint32_t kHumans = 0x82E3C3E4;    // Rare's first human: +0x19A4 his view object, +0x518 its sky dome
  constexpr uint32_t kPrivateBytes = 8192;
  constexpr uint32_t kUseRects = 0x82E2254C;  // word: the drawer applies the per-room screen rectangles
  constexpr uint32_t kRects = 0x82E2256C;     // -> per room bit 20 bytes: +0 / +4 / +8 / +12 the rectangle, +16 valid
                                              // (the drawer 82710CC0, 82710F74-82711004: no valid rectangle = skipped)

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  float LoadF(const uint8_t *base, uint32_t a) { return std::bit_cast<float>(Load32(base, a)); }
  bool Guest(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u && (a & 3u) == 0; }

  uint32_t g_dumped_rooms = 0;
  uint64_t g_passes = 0;
  uint32_t g_private = 0;          // guest: the reflection's own bits
  std::atomic<uint32_t> g_use{0};  // the private array is ready for this pass (0: Rare's set)
  struct Stats
  {
    uint32_t main = 0, added = 0, off_frustum = 0, water_line = 0, world_room = 0, rooms = 0;
    std::string added_list; // room index (box centre y) of each added room
    uint64_t added_hash = 0;
    bool above = false, water_level = false, eye_below_line = false;
    float plane = 0.f;
  } g_stats;

  // [x y z 1] x M (Rare's row vectors: rows at +0 +16 +32 +48)
  void Mul(const uint8_t *base, uint32_t m, const float in[4], float out[4])
  {
    for (int j = 0; j < 4; ++j)
    {
      out[j] = in[0] * LoadF(base, m + 4 * j) + in[1] * LoadF(base, m + 16 + 4 * j) + in[2] * LoadF(base, m + 32 + 4 * j) +
               in[3] * LoadF(base, m + 48 + 4 * j);
    }
  }
  // Is the box outside the frustum (all 8 corners beyond one clip plane)?
  bool BoxOutside(const uint8_t *base, uint32_t view, uint32_t proj, const float mn[3], const float mx[3])
  {
    int out[6] = {0, 0, 0, 0, 0, 0};
    for (int c = 0; c < 8; ++c)
    {
      const float p[4] = {(c & 1) ? mx[0] : mn[0], (c & 2) ? mx[1] : mn[1], (c & 4) ? mx[2] : mn[2], 1.f};
      float v[4], q[4];
      Mul(base, view, p, v);
      Mul(base, proj, v, q);
      out[0] += q[0] < -q[3], out[1] += q[0] > q[3], out[2] += q[1] < -q[3], out[3] += q[1] > q[3];
      out[4] += q[2] < 0.f, out[5] += q[2] > q[3];
    }
    for (int k = 0; k < 6; ++k)
    {
      if (out[k] == 8) return true;
    }
    return false;
  }

  uint32_t Rooms(const uint8_t *base)
  {
    const uint32_t tables = Load32(base, kGame + 12);
    const uint32_t level = Guest(tables) ? Load32(base, tables + 16) : 0;
    return Guest(level) ? Load32(base, level + 4) : 0;
  }

  void DumpRooms(const uint8_t *base, uint32_t rooms)
  {
    const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
    const uint32_t list = Load32(base, rooms + 64);
    REXLOG_INFO("pdz_refl: rooms {:08X}: {} rooms, list {:08X}; header words: {}", rooms, count, list, [&] {
      std::string s;
      for (uint32_t k = 0; k < 28; ++k) s += fmt::format(" +{}={:08X}", k * 4, Load32(base, rooms + k * 4));
      return s;
    }());
    for (uint32_t i = 0; i < count && i < 4096 && Guest(list); ++i)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      if (!Guest(room))
      {
        continue;
      }
      std::string s;
      for (uint32_t k = 0; k < 40; ++k)
      {
        const uint32_t w = Load32(base, room + 4 * k);
        const float f = std::bit_cast<float>(w);
        if (std::isfinite(f) && std::fabs(f) > 1e-3f && std::fabs(f) < 1e7f && (w & 0x7F800000u) != 0)
          s += fmt::format(" +{}:{:.1f}", 4 * k, f);
        else
          s += fmt::format(" +{}:{:08X}", 4 * k, w);
      }
      REXLOG_INFO("pdz_refl: room {} at {:08X} bit {}:{}", i, room, Load32(base, room + 76), s);
    }
  }

  bool BitSet(const uint8_t *base, uint32_t bits, uint32_t b) { return (base[bits + (b >> 3)] & base[kMaskTable + (b & 7)]) != 0; }

  uint32_t CountBits(const uint8_t *base, uint32_t bits, uint32_t rooms)
  {
    const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
    const uint32_t list = Load32(base, rooms + 64);
    uint32_t n = 0;
    for (uint32_t i = 0; i < count && i < 4096; ++i)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      if (!Guest(room)) continue;
      const uint32_t b = Load32(base, room + 76);
      if (b < kPrivateBytes * 8u && BitSet(base, bits, b)) ++n;
    }
    return n;
  }
} // namespace

namespace
{
  // The reflection's own set for this pass (pdz_fix_reflection_own_view). r7 = the mirrored view, r9 its projection,
  // r8 the mirrored camera's world matrix (row 3 = the mirrored eye).
  void BuildOwnSet(PPCContext &ctx, uint8_t *base, uint32_t rooms, uint32_t bits)
  {
    g_use.store(0, std::memory_order_relaxed);
    Stats st;
    const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
    const uint32_t list = Load32(base, rooms + 64);
    const uint32_t view = Load32(base, kViews);
    const uint32_t mview = ctx.r7.u32, mproj = ctx.r9.u32, mworld = ctx.r8.u32;
    if (!Guest(list) || !Guest(view) || !Guest(mview) || !Guest(mproj) || !Guest(mworld) || !Guest(bits) || count == 0 ||
        count > 4096)
    {
      return;
    }
    const float eye_y = LoadF(base, view + 952), mirrored_y = LoadF(base, mworld + 52);
    st.plane = 0.5f * (eye_y + mirrored_y);
    st.above = eye_y > st.plane + 1.f;
    const uint32_t session = Load32(base, kGame);
    const uint32_t level = Guest(session) ? base[session + 25] : 0xFFu;
    st.water_level = level == 0 || level == 7 || level == 8;
    st.eye_below_line = eye_y < 0.f;
    st.rooms = count;
    if (!g_private)
    {
      g_private = REX_KERNEL_MEMORY()->SystemHeapAlloc(kPrivateBytes);
      if (!g_private) return;
    }
    uint32_t highest = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      if (Guest(room)) highest = std::max(highest, Load32(base, room + 76));
    }
    if (highest >= kPrivateBytes * 8u) return;
    const uint32_t bytes = (highest >> 3) + 1;
    std::memcpy(base + g_private, base + bits, bytes); // Rare's set first: the reflection keeps all it drew before
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      if (!Guest(room)) continue;
      const uint32_t b = Load32(base, room + 76);
      if (BitSet(base, bits, b)) { ++st.main; continue; }
      if (!st.above) continue;
      if (i == 0) { ++st.world_room; continue; }
      const float mn[3] = {LoadF(base, room + 4), LoadF(base, room + 8), LoadF(base, room + 12)};
      const float mx[3] = {LoadF(base, room + 16), LoadF(base, room + 20), LoadF(base, room + 24)};
      if (st.water_level && (st.eye_below_line ? mx[1] > 0.f : mn[1] < 0.f)) { ++st.water_line; continue; }
      if (BoxOutside(base, mview, mproj, mn, mx)) { ++st.off_frustum; continue; }
      base[g_private + (b >> 3)] |= base[kMaskTable + (b & 7)];
      ++st.added;
      st.added_hash = st.added_hash * 1099511628211ull + i + 1;
      if (REXCVAR_GET(pdz_reflection_log))
        st.added_list += fmt::format(" {}({:.0f} {:.0f} {:.0f})", i, 0.5f * (mn[0] + mx[0]), mx[1], 0.5f * (mn[2] + mx[2]));
    }
    g_stats = st;
    g_use.store(st.above && st.added ? g_private : 0, std::memory_order_relaxed);
  }
} // namespace

namespace pdz::reflview
{
  int Mode(const uint8_t *base); // transparency_water.cpp: 1 water-line level, 2 all-ones listed, 3 neither
  // The drawer's array while the reflection byte is set (transparency_water.cpp SeeAllParts), or 0 = Rare's.
  uint32_t OwnSet() { return REXCVAR_GET(pdz_fix_reflection_own_view) ? g_use.load(std::memory_order_relaxed) : 0u; }
  // Round 2: hold the per-room rectangles off while the drawer draws the reflection with our own set.
  bool NoRects() { return OwnSet() != 0 && REXCVAR_GET(pdz_fix_reflection_rects); }

  // (Fri 4 Dec, path tracing) The height of the plane the game mirrors its reflection view at, as of its last reflection
  // pass: halfway between the eye and the mirrored eye. False when no pass came for a second. Only read from the game.
  namespace
  {
    std::atomic<float> g_plane_y{0.0f};
    std::atomic<int64_t> g_plane_at{-1};
  } // namespace
  bool PlaneY(float &y)
  {
    const int64_t at = g_plane_at.load(std::memory_order_acquire);
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    y = g_plane_y.load(std::memory_order_relaxed);
    return at >= 0 && now - at < 1000;
  }

  // From the scene bucket hook (transparency_water.cpp) while the reflection byte is set.
  void OnReflectionBucket(PPCContext &ctx, uint8_t *base)
  {
    if (const uint32_t v = Load32(base, kViews); Guest(v) && Guest(ctx.r8.u32))
    {
      g_plane_y.store(0.5f * (LoadF(base, v + 952) + LoadF(base, ctx.r8.u32 + 52)), std::memory_order_relaxed);
      g_plane_at.store(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                       std::memory_order_release);
    }
    // Thu 26 Nov: on a water-line level (1) the game's reflection; where the original all-ones fix acts (2) it
    // replaces this one. Either way no own set is built.
    const int mode = Mode(base);
    const bool fix = REXCVAR_GET(pdz_fix_reflection_own_view) &&
                     (mode == 3 || (mode == 2 && !REXCVAR_GET(pdz_fix_reflection_visibility))),
               log = REXCVAR_GET(pdz_reflection_log);
    if (!fix && !log)
    {
      g_use.store(0, std::memory_order_relaxed);
      return;
    }
    const uint32_t rooms = Rooms(base);
    const uint32_t bits = Load32(base, kVisibleBits);
    if (!Guest(rooms))
    {
      g_use.store(0, std::memory_order_relaxed);
      return;
    }
    BuildOwnSet(ctx, base, rooms, bits);
    if (!fix)
    {
      g_use.store(0, std::memory_order_relaxed); // Thu 26 Nov: logged only (a water-line level, or the original fix acts)
    }
    if (!log)
    {
      return;
    }
    // Round 2: the tall rooms (top above 8000: the harbour towers) this pass: in the drawer's set, the main view's
    // rectangle for the room (valid or not), inside the mirrored frustum, and whether the drawer draws it with the
    // rectangles on (Rare's way: set and a valid rectangle, then cut to it) or off (pdz_fix_reflection_rects: set).
    {
      // Thu 26 Nov: which fix draws this pass: the all-ones set (listed level), our own set, or none (the game's).
      const bool all = mode == 2 && REXCVAR_GET(pdz_fix_reflection_visibility) && REXCVAR_GET(pdz_game_fixes);
      const bool own = !all && mode != 1 && OwnSet() != 0;
      const bool rects_off = all ? REXCVAR_GET(pdz_fix_reflection_rects_all) : own && REXCVAR_GET(pdz_fix_reflection_rects);
      const uint32_t set = own ? OwnSet() : bits;
      const uint32_t rects = Load32(base, kRects);
      const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
      const uint32_t list = Load32(base, rooms + 64);
      std::string t;
      uint32_t in_view = 0, old_drawn = 0, new_drawn = 0;
      for (uint32_t i = 1; i < count && i < 4096 && Guest(list) && Guest(set); ++i)
      {
        const uint32_t room = Load32(base, list + 4 * i);
        if (!Guest(room) || LoadF(base, room + 20) < 8000.f)
          continue;
        const uint32_t b = Load32(base, room + 76);
        const float mn[3] = {LoadF(base, room + 4), LoadF(base, room + 8), LoadF(base, room + 12)};
        const float mx[3] = {LoadF(base, room + 16), LoadF(base, room + 20), LoadF(base, room + 24)};
        const bool inside = !BoxOutside(base, ctx.r7.u32, ctx.r9.u32, mn, mx);
        const bool on = b < kPrivateBytes * 8u && BitSet(base, set, b);
        const uint32_t r = Guest(rects) ? rects + 20 * b : 0;
        const bool valid = r && Load32(base, r + 16) != 0;
        const bool old_d = b < kPrivateBytes * 8u && BitSet(base, bits, b) && valid; // the game's reflection
        const bool new_d = (all || on) && (rects_off || valid) && (all || own || old_d);
        in_view += inside, old_drawn += old_d && inside, new_drawn += new_d && inside;
        t += fmt::format(" {}:{}{}{}", i, inside ? "V" : "-", on ? "S" : "-",
                         valid ? fmt::format("R({:.2f} {:.2f} {:.2f} {:.2f})", LoadF(base, r), LoadF(base, r + 4), LoadF(base, r + 8),
                                             LoadF(base, r + 12))
                               : std::string("r"));
      }
      static std::string s_last;
      static uint64_t s_n = 0;
      const uint32_t jo = Load32(base, kHumans);
      if (t != s_last || s_n++ % 30 == 0)
      {
        s_last = t;
        REXLOG_INFO("pdz_refl_towers: yaw {:.1f} pitch {:.1f}: tall rooms in the mirrored view {}, drawn whole by the game's "
                    "reflection {}, drawn whole now {} ({}); rectangles {} now{} | per room (V in the mirrored view, S in "
                    "the drawer's set, R the main view's rectangle / r none):{}",
                    Guest(jo) ? LoadF(base, jo + 0x1670) : 0.f, Guest(jo) ? LoadF(base, jo + 0x1674) : 0.f, in_view, old_drawn,
                    new_drawn, all ? "all-ones fix" : own ? "own set" : mode == 1 ? "water-line level: the game's" : "the game's",
                    Load32(base, kUseRects) ? "on" : "off", rects_off ? " (held off for the reflection's draws)" : "", t);
      }
    }
    if (rooms != g_dumped_rooms)
    {
      g_dumped_rooms = rooms;
      REXLOG_INFO("pdz_refl: the drawer's mask table 82D341B8: {:02X} {:02X} {:02X} {:02X} {:02X} {:02X} {:02X} {:02X}",
                  base[kMaskTable], base[kMaskTable + 1], base[kMaskTable + 2], base[kMaskTable + 3], base[kMaskTable + 4],
                  base[kMaskTable + 5], base[kMaskTable + 6], base[kMaskTable + 7]);
      DumpRooms(base, rooms);
    }
    static uint64_t s_logged_hash = 0;
    if (g_stats.added_hash != s_logged_hash)
    {
      s_logged_hash = g_stats.added_hash;
      REXLOG_INFO("pdz_refl: the mirrored frustum's rooms changed: {} room(s) (index (box centre x, top y, centre z)):{}",
                  g_stats.added, g_stats.added_list);
    }
    if (g_passes++ % uint64_t(REXCVAR_GET(pdz_reflection_log_every)) != 0)
    {
      return;
    }
    const uint32_t view = Load32(base, kViews);
    const uint32_t jo = Load32(base, kHumans);
    const uint32_t vobj = Guest(jo) ? Load32(base, jo + 0x19A4) : 0;
    const Stats &st = g_stats;
    REXLOG_INFO("pdz_refl: pass {}: main eye ({:.0f} {:.0f} {:.0f}), reflection plane y {:.0f}, eye {} it; main view's "
                "sky dome {} | rooms {}: the main view's {} (Rare's set), added by the mirrored frustum {}, left out: "
                "outside its frustum {}, other side of the water line {}{}, the whole-level room {} | the drawer uses {}",
                g_passes, Guest(view) ? LoadF(base, view + 948) : 0.f, Guest(view) ? LoadF(base, view + 952) : 0.f,
                Guest(view) ? LoadF(base, view + 956) : 0.f, st.plane, st.above ? "above" : "below (Rare's set kept)",
                Guest(vobj) ? int32_t(Load32(base, vobj + 0x518)) : -1, st.rooms,
                Guest(bits) ? CountBits(base, bits, rooms) : 0u, st.added, st.off_frustum, st.water_line,
                st.water_level ? (st.eye_below_line ? " (eye below y 0)" : " (eye above y 0)") : " (no water line on this level)",
                st.world_room, OwnSet() ? "the reflection's own set" : "Rare's set");
  }
} // namespace pdz::reflview
