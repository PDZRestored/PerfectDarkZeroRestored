// Full path tracing, rebuild part 3 (Mon 7 Dec 2026): Rare's own surface types under the traced pieces. TESTING TOOL, read
// only: nothing in the game's memory is written, nothing in gameplay changes.
//
// Rare says what each surface is made of: a bullet's impact plays the hit collision surface's sounds and particles (the
// impact routine sub_8223F6B8 takes the surface id from the hit record +108; the surface records' impact cue is +140; the
// names "SurfaceType_..." are the table at 82D22AD0: 1 CreakyWood, 2 SolidWood, 3 HollowWood, 29 Metal, 30 HollowMetal,
// 31 MetalSteamPipe ...). The renderer's pick pass (pdz_pt_surface_census_Mon07Dec, pdz_pt_material_readout_Mon07Dec) finds
// the traced piece under a screen point, with its world place and facing; here, on the game thread (the physics manager's
// update, before Havok's step), Rare's own ray is cast through that place along the facing, 20 cm each side, exactly as
// the bullet routine sub_8223FC00 casts it in this build: sub_82259B80(layer 1, &from, &to, collector, 1) with the
// collector vtable 0x82090738 (hit place +68; the surface id is the u16 at +104: sub_8223FC00 copies it (lhz r1+360) into its
// impact record at r1+656 + 108, the word the impact call sub_8223F6B8 reads as the surface; +106 goes to the record's +56). Per traced piece and program:
// how often each of Rare's surfaces is under it; logged when the census ends (the matching is by position).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include "render/native/native_pt_Wed02Dec.h"
#include "render/native/native_pt_data_Mon07Dec.h"

REXCVAR_DECLARE(int32_t, pdz_pt_light_census_Mon07Dec);
REXCVAR_DECLARE(bool, pdz_pt_light_census_past_Tue08Dec);

REX_EXTERN(sub_82259B80);

namespace pdz::native::pt::surf
{
  namespace
  {
    constexpr uint32_t kRayCollectorVtbl = 0x82090738; // (0x82090000 + 1848, sub_8223FC00)
    constexpr uint32_t kBulletLayer = 1;
    constexpr uint32_t kSurfaceNames = 0x82D22AD0; // "SurfaceType_..." by surface id
    constexpr uint32_t kSurfaceMax = 64;

    uint32_t L32(const uint8_t *base, uint32_t a)
    {
      const uint8_t *p = base + a;
      return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }
    float LF(const uint8_t *base, uint32_t a)
    {
      const uint32_t b = L32(base, a);
      float v;
      std::memcpy(&v, &b, 4);
      return v;
    }
    void SF(uint8_t *base, uint32_t a, float v)
    {
      uint32_t b;
      std::memcpy(&b, &v, 4);
      for (int i = 0; i < 4; ++i)
      {
        base[a + i] = uint8_t(b >> (24 - 8 * i));
      }
    }

    std::mutex g_mutex;
    std::vector<Ask> g_asks;     // from the renderer
    std::vector<Answer> g_done;  // readout answers, for the renderer
    struct Count
    {
      uint64_t ps = 0;
      std::map<int32_t, uint32_t> by_surface; // -1: Rare's ray met nothing within 20 cm
      // (Thu 10 Dec, TRACK B, the coverage pass's sheets) one place the grid saw the piece, and its facing: a view for the
      // before / after pictures (a prop has no place in the level census)
      float at[3] = {}, facing[3] = {};
      uint32_t seen = 0;
    };
    std::map<uint64_t, Count> g_pieces; // census, by geometry key (game thread only)
    std::map<int32_t, std::string> g_names;
    uint32_t g_dump_words = 0;
    int32_t g_census_was = 0;
    uint64_t g_rays = 0, g_hits = 0;
    int32_t g_light_census_was = 0;

    std::string Name(const uint8_t *base, int32_t s)
    {
      if (s < 0 || uint32_t(s) >= kSurfaceMax)
      {
        return s < 0 ? std::string("none") : fmt::format("surface {}", s);
      }
      const uint32_t p = L32(base, kSurfaceNames + 4u * uint32_t(s));
      if (p < 0x82000000u || p >= 0x83400000u)
      {
        return fmt::format("surface {}", s);
      }
      std::string t;
      for (uint32_t i = 0; i < 48; ++i)
      {
        const char c = char(base[p + i]);
        if (c < 32 || c > 126)
        {
          break;
        }
        t.push_back(c);
      }
      const std::string pre = "SurfaceType_";
      return t.compare(0, pre.size(), pre) == 0 ? t.substr(pre.size()) : t;
    }

    // Rare's ray from -> to on the bullets' layer: the surface id under the collector's hit (u16 at +104), or -1 for no hit;
    // fraction: the hit's share of the way (from the hit place +68)
    int32_t RareSurface(PPCContext &ctx, uint8_t *base, const float from[3], const float to[3], float &fraction)
    {
      rex::CallFrame frame(ctx);
      const uint32_t sp = (ctx.r1.u32 - 0x400) & ~0xFu;
      const uint32_t from_a = sp + 0x200, to_a = sp + 0x210, col = sp + 0x280;
      frame.ctx.r1.u64 = sp;
      for (uint32_t i = 0; i < 3; ++i)
      {
        SF(base, from_a + i * 4, from[i]);
        SF(base, to_a + i * 4, to[i]);
      }
      std::memset(base + col, 0, 0x100);
      for (int i = 0; i < 4; ++i)
      {
        base[col + i] = uint8_t(kRayCollectorVtbl >> (24 - 8 * i));
      }
      frame.ctx.r3.u64 = kBulletLayer;
      frame.ctx.r4.u64 = from_a;
      frame.ctx.r5.u64 = to_a;
      frame.ctx.r6.u64 = col;
      frame.ctx.r7.u64 = 1;
      sub_82259B80(frame.ctx, base);
      if ((frame.ctx.r3.u32 & 0xFF) == 0)
      {
        return -1;
      }
      float d2 = 0.0f, l2 = 0.0f;
      for (uint32_t i = 0; i < 3; ++i)
      {
        const float h = LF(base, col + 68 + 4 * i) - from[i], w = to[i] - from[i];
        d2 += h * h;
        l2 += w * w;
      }
      fraction = l2 > 0.0f ? std::sqrt(d2 / l2) : -1.0f;
      if (g_dump_words < 4)
      {
        // (the first hits: the collector's words, to check the layout)
        ++g_dump_words;
        std::string w;
        for (uint32_t o = 52; o < 128; o += 4)
        {
          w += fmt::format(" +{} {:08X}", o, L32(base, col + o));
        }
        REXLOG_INFO("pdz_pt_surface: collector words at a hit (from {:.0f} {:.0f} {:.0f}):{}", from[0], from[1], from[2], w);
      }
      return int32_t(L32(base, col + 104) >> 16);
    }
  } // namespace

  void Asks(const Ask *a, size_t n)
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_asks.size() < 200000)
    {
      g_asks.insert(g_asks.end(), a, a + n);
    }
  }

  bool TakeAnswers(std::vector<Answer> &out)
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_done.empty())
    {
      return false;
    }
    out.swap(g_done);
    g_done.clear();
    return true;
  }

  std::string SurfaceName(int32_t s)
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_names.find(s);
    return it != g_names.end() ? it->second : (s < 0 ? std::string("none") : fmt::format("surface {}", s));
  }

  // The game thread, once a frame (prop_motion_rate.cpp's physics update hook, before Havok's step)
  void Tick(PPCContext &ctx, uint8_t *base)
  {
    // (part 3, pdz_pt_light_census_Mon07Dec) where each lamp's light lands: Rare's ray from 20 cm out along its beam
    if (const int32_t lc = REXCVAR_GET(pdz_pt_light_census_Mon07Dec); lc != g_light_census_was)
    {
      g_light_census_was = lc;
      if (lc > 0)
      {
        const std::vector<data::LightAim> aims = data::LightAims();
        uint32_t met = 0;
        for (const data::LightAim &a : aims)
        {
          float from[3], to[3], fraction = -1.0f;
          const float len = 1.5f * a.reach;
          for (int k = 0; k < 3; ++k)
          {
            from[k] = a.pos[k] + a.aim[k] * 20.0f;
            to[k] = a.pos[k] + a.aim[k] * (20.0f + len);
          }
          int32_t s = RareSurface(ctx, base, from, to, fraction);
          float dist = s >= 0 && fraction >= 0.0f ? 20.0f + fraction * len : -1.0f;
          // (Mon 7 Dec, track A chunk 4) the ray met the lamp's own fitting (Rare's "Light" surface) close by: go on from 5 cm past
          // it, up to three times, so the census finds where the light lands (a street lamp's head hid its pool)
          // (Tue 8 Dec, pdz_pt_light_census_past_Tue08Dec: the owner's lantern fix) also past ANY surface within 60 cm of the lamp (a stone
          // lantern's own body, a lamp's housing): the line says where the ray first stopped ("first ... cm")
          const bool past = REXCVAR_GET(pdz_pt_light_census_past_Tue08Dec);
          const float first_d = dist;
          const std::string first_name = s >= 0 ? Name(base, s) : std::string("none");
          for (int again = 0;
               again < 3 && s >= 0 && dist >= 0.0f && ((dist < 120.0f && Name(base, s) == "Light") || (past && dist < 60.0f)); ++again)
          {
            const float start = dist + 5.0f, rest = 20.0f + len - start;
            if (rest <= 1.0f)
            {
              break;
            }
            for (int k = 0; k < 3; ++k)
            {
              from[k] = a.pos[k] + a.aim[k] * start;
            }
            fraction = -1.0f;
            s = RareSurface(ctx, base, from, to, fraction);
            dist = s >= 0 && fraction >= 0.0f ? start + fraction * rest : -1.0f;
          }
          met += s >= 0 ? 1u : 0u;
          REXLOG_INFO("pdz_pt_light_target: light {:08X} at {:.1f} {:.1f} {:.1f} aim {:.3f} {:.3f} {:.3f} | lands {:.1f} cm | surface {} {} | first {:.1f} cm {}",
                      a.id, a.pos[0], a.pos[1], a.pos[2], a.aim[0], a.aim[1], a.aim[2], dist, s, s >= 0 ? Name(base, s) : std::string("none"), first_d,
                      first_name);
        }
        REXLOG_INFO("pdz_pt_light_target: census: {} lamps with a beam, {} land on a surface within 1.5 x Rare's reach", aims.size(), met);
      }
    }
    const int32_t census = CensusWanted();
    std::vector<Ask> work;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (g_asks.empty() && census == g_census_was)
      {
        return;
      }
      const size_t take = std::min<size_t>(g_asks.size(), 1500);
      work.assign(g_asks.begin(), g_asks.begin() + std::ptrdiff_t(take));
      g_asks.erase(g_asks.begin(), g_asks.begin() + std::ptrdiff_t(take));
    }
    std::vector<Answer> answers;
    for (const Ask &a : work)
    {
      float from[3], to[3];
      for (int k = 0; k < 3; ++k)
      {
        from[k] = a.p[k] + a.n[k] * 20.0f;
        to[k] = a.p[k] - a.n[k] * 20.0f;
      }
      float fraction = -1.0f;
      const int32_t s = RareSurface(ctx, base, from, to, fraction);
      ++g_rays;
      g_hits += s >= 0 ? 1u : 0u;
      if (s >= 0 && !g_names.count(s))
      {
        const std::string nm = Name(base, s);
        std::lock_guard<std::mutex> lock(g_mutex);
        g_names[s] = nm;
      }
      if (a.tag == 0)
      {
        Count &c = g_pieces[a.key];
        c.ps = a.ps;
        ++c.by_surface[s];
        // (kept at hit 1, 2, 4, 8 ...: a point from the later half of its hits, so a big piece is not placed by its first edge)
        if (++c.seen == 1u || (c.seen & (c.seen - 1u)) == 0u)
        {
          std::memcpy(c.at, a.p, sizeof(c.at));
          std::memcpy(c.facing, a.n, sizeof(c.facing));
        }
      }
      else
      {
        answers.push_back({a.tag, a.ps, a.key, s, fraction >= 0.0f ? fraction * 40.0f - 20.0f : 0.0f});
      }
    }
    if (!answers.empty())
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_done.insert(g_done.end(), answers.begin(), answers.end());
    }
    if (census == 0 && g_census_was != 0)
    {
      // the census has ended: one line a piece, then one a program (its pieces summed)
      REXLOG_INFO("pdz_pt_surface: census ended: {} rays of Rare's, {} met a collision surface within 20 cm; {} traced pieces", g_rays,
                  g_hits, g_pieces.size());
      for (const auto &[s, nm] : g_names)
      {
        REXLOG_INFO("pdz_pt_surface: surface {} = {}", s, nm);
      }
      std::map<uint64_t, std::map<int32_t, uint32_t>> programs;
      for (const auto &[key, c] : g_pieces)
      {
        std::string t;
        for (const auto &[s, n] : c.by_surface)
        {
          t += fmt::format(" {}:{}", s, n);
          programs[c.ps][s] += n;
        }
        REXLOG_INFO("pdz_pt_surface: piece {:016X} program {:016X} |{}", key, c.ps, t);
        REXLOG_INFO("pdz_pt_surface: seen {:016X} at {:.1f} {:.1f} {:.1f} facing {:.3f} {:.3f} {:.3f}", key, c.at[0], c.at[1], c.at[2], c.facing[0],
                    c.facing[1], c.facing[2]);
      }
      for (const auto &[ps, m] : programs)
      {
        std::string t;
        for (const auto &[s, n] : m)
        {
          t += fmt::format(" {}:{}", s, n);
        }
        REXLOG_INFO("pdz_pt_surface: program {:016X} |{}", ps, t);
      }
      g_pieces.clear();
      g_rays = g_hits = 0;
    }
    g_census_was = census;
  }
} // namespace pdz::native::pt::surf
