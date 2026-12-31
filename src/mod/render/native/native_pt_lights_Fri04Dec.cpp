// Full path tracing: every light of the level, read from the game's own light objects (native_pt_lights_Fri04Dec.h).
#include "native_pt_lights_Fri04Dec.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "../../guest_readable_Sat21Nov.h"
#include "native_pt_Wed02Dec.h"

REXCVAR_DEFINE_BOOL(pdz_pt_full_all_lights_Fri04Dec, true, "Render",
                    "Full path tracing: the traced light list is every light of the level, read from the game's own "
                    "light objects, so it does not change as the camera turns. Off = the lights the game drew last "
                    "frame")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_sourceless_Fri04Dec, true, "Render",
                    "Full path tracing: the lights the level's designers placed without a visible lamp are kept. Off = "
                    "lights the game marks as having no highlight are left out")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::pt::lights
{
  namespace
  {
    // The game's light lists (distant_lights.cpp has the story): the level's lights, the list drawn for view 0, the two
    // copies (one is written by the game while the other is drawn).
    constexpr uint32_t kCount = 0x82E3C5F4, kFirst = 0x82E19AE0, kGameBuffer = 0x82E1BA20, kDrawBuffer = 0x82E0A0DC,
                       kDrawn = 0x82E0A0BC, kDrawnList = 0x82E0A0E0;
    constexpr uint32_t kMost = 2000, kLightSize = 1856;
    // constants of the game's projected light pictures (read, never written)
    constexpr uint32_t kFovScale = 0x8208C23C, kUpLimit = 0x820EB17C, kNear = 0x820DFC98;

    uint32_t L32(const uint8_t *base, uint32_t a)
    {
      uint32_t v;
      std::memcpy(&v, base + a, 4);
      return _byteswap_ulong(v);
    }
    float LF(const uint8_t *base, uint32_t a)
    {
      const uint32_t v = L32(base, a);
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    }
    void Cross(const float a[3], const float b[3], float o[3])
    {
      o[0] = a[1] * b[2] - a[2] * b[1];
      o[1] = a[2] * b[0] - a[0] * b[2];
      o[2] = a[0] * b[1] - a[1] * b[0];
    }
    void Norm(float v[3])
    {
      const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
      for (int i = 0; i < 3 && l > 1e-8f; ++i)
      {
        v[i] /= l;
      }
    }

    // (Sat 5 Dec) The level's laser tripwires, on or off: the game's own object list, walked once in 120 frames; what they are
    // doing is read every frame. All of them, whichever way the camera looks (the game draws those its view reaches).
    uint32_t g_lasers_all = 0; // (Sat 5 Dec) the level's laser tripwires, on or off (the log)
    void GatherLasers(const uint8_t *base, std::vector<Laser> &out)
    {
      constexpr uint32_t kWorld = 0x82D6BFD8 + 24, kFirstNode = 43212, kEndNode = 43216, kVtable = 0x820C6908, kMatrixBuffer = 0x82FBE3C0;
      static std::vector<uint32_t> s_lasers;
      static uint32_t s_next = 0, s_world = 0;
      const uint32_t world = L32(base, kWorld);
      if (s_next++ % 120 == 0 || world != s_world)
      {
        s_world = world;
        s_lasers.clear();
        if (guestmem::Ok(base, world + kFirstNode, 8))
        {
          const uint32_t end = L32(base, world + kEndNode);
          uint32_t node = L32(base, world + kFirstNode);
          for (int guard = 0; node != end && guard < 16384 && guestmem::Ok(base, node, 16); ++guard)
          {
            const uint32_t object = L32(base, node + 4);
            node = L32(base, node + 12);
            if (guestmem::Ok(base, object, 928) && L32(base, object) == kVtable && s_lasers.size() < 128)
            {
              s_lasers.push_back(object);
            }
          }
        }
      }
      g_lasers_all = uint32_t(s_lasers.size());
      const uint32_t mb = L32(base, kMatrixBuffer);
      for (uint32_t o : s_lasers)
      {
        if (!guestmem::Ok(base, o, 928) || L32(base, o) != kVtable || L32(base, o + 924) != 0 || mb > 3)
        {
          continue;
        }
        const uint32_t place = L32(base, o + 72), setup = L32(base, o + 84);
        const uint32_t m = guestmem::Ok(base, place, 64) ? L32(base, place + 4 * (mb + 10)) : 0;
        if (!guestmem::Ok(base, m, 64) || !guestmem::Ok(base, setup, 148))
        {
          continue;
        }
        Laser l;
        float *e[2] = {l.a, l.b};
        bool fine = true;
        for (int p = 0; p < 2; ++p)
        {
          for (int k = 0; k < 3; ++k)
          {
            e[p][k] = LF(base, m + 48 + 4 * k);
            for (int r = 0; r < 3; ++r)
            {
              e[p][k] += LF(base, o + 864 + 12 * p + 4 * r) * LF(base, m + 16 * r + 4 * k);
            }
            fine = fine && std::isfinite(e[p][k]);
          }
        }
        // the game's own colours: red, and blue for one that does no harm (green, for who holds its key, is per viewer), at 0.8
        l.col[base[setup + 145] != 0 ? 0 : 2] = 0.8f;
        if (fine)
        {
          out.push_back(l);
        }
      }
    }

    std::mutex g_lock;
    std::shared_ptr<const Set> g_set[2];
  } // namespace

  bool On() { return REXCVAR_GET(pdz_pt_full_all_lights_Fri04Dec); }
  bool Sourceless() { return REXCVAR_GET(pdz_pt_full_sourceless_Fri04Dec); }

  void Gather(const uint8_t *base)
  {
    if (!FullOn() || !On())
    {
      return;
    }
    const uint32_t b = L32(base, kGameBuffer);
    if (b > 1)
    {
      return;
    }
    auto set = std::make_shared<Set>();
    const uint32_t total = std::min(L32(base, kCount), kMost);
    set->lights.reserve(total);
    std::vector<uint32_t> drawn;
    const uint32_t nd = std::min(L32(base, kDrawn + 4 * b), kMost);
    for (uint32_t i = 0; i < nd; ++i)
    {
      drawn.push_back(L32(base, kDrawnList + 8000 * b + 4 * i));
    }
    std::sort(drawn.begin(), drawn.end());
    for (uint32_t i = 0; i < total; ++i)
    {
      const uint32_t l = L32(base, kFirst + 4 * i);
      if (!guestmem::Ok(base, l, kLightSize))
      {
        continue;
      }
      const uint32_t type = L32(base, l + 680);
      if (type != 0 && type != 2)
      {
        continue; // (the sun: traced by itself)
      }
      ++set->placed;
      // the game's own tests: switched on in this copy, in use, not black
      if (L32(base, l + 4 * (b + 356)) == 0 || int32_t(L32(base, l + 1448)) < 1)
      {
        continue;
      }
      Light q;
      q.id = l;
      q.spot = type == 0;
      for (int k = 0; k < 3; ++k)
      {
        q.pos[k] = LF(base, l + 720 + 4 * k);
        q.dir[k] = LF(base, l + 740 + 4 * k);
        q.col[k] = LF(base, l + 828 + 16 * b + 4 * k);
      }
      const float r = LF(base, l + 684), r0 = LF(base, l + 688), c0 = LF(base, l + 692), c1 = LF(base, l + 696);
      if (!(q.col[0] > 0.0f || q.col[1] > 0.0f || q.col[2] > 0.0f) || !(r > 0.0f) || !std::isfinite(q.pos[0] + q.pos[1] + q.pos[2] + r))
      {
        continue;
      }
      // the fall-off constants, as the game's light drawing works them out
      q.fall[0] = 1.0f / (r0 < r ? r0 - r : -r);
      q.fall[1] = -r * q.fall[0];
      if (q.spot)
      {
        const float den = c0 > c1 ? c0 - c1 : c0;
        q.fall[2] = std::fabs(den) > 1e-9f ? 1.0f / den : 0.0f;
        q.fall[3] = -c1 * q.fall[2];
      }
      q.reach = r;
      q.no_highlight = base[l + 752] != 0;
      q.drawn = std::binary_search(drawn.begin(), drawn.end(), l);
      if (L32(base, l + 700) > 0 && base[l + 1457] != 0)
      {
        // the projected picture: the texture object's fetch constant, and the place in its stack of pictures
        uint32_t t = L32(base, l + 732);
        t = guestmem::Ok(base, t, 4) ? L32(base, t) : 0;
        if (guestmem::Ok(base, t, 64))
        {
          const uint32_t kind = L32(base, t + 28);
          uint32_t tex = kind <= 5 && kind != 1 ? L32(base, t + 48) : 0;
          if (kind == 4)
          {
            tex = guestmem::Ok(base, tex, 4) ? L32(base, tex) : 0;
          }
          if (guestmem::Ok(base, tex, 64))
          {
            std::memcpy(q.fetch, base + tex + 16, sizeof(q.fetch));
            q.pattern = true;
            q.layer = LF(base, l + 924 + 64 * b);
          }
        }
        if (q.pattern && q.spot)
        {
          // the light's own camera (the game's look-at from the light along its direction, its field of view and range)
          float z[3] = {q.dir[0], q.dir[1], q.dir[2]}, x[3], y[3];
          const bool steep = std::fabs(q.dir[1]) > LF(base, kUpLimit);
          const float up0[3] = {steep ? 1.0f : 0.0f, steep ? 0.0f : 1.0f, 0.0f};
          float right[3], up[3];
          Cross(q.dir, up0, right);
          Norm(right);
          Cross(right, q.dir, up);
          Norm(z);
          Cross(up, z, x);
          Norm(x);
          Cross(z, x, y);
          const float half = 0.5f * LF(base, l + 736) * LF(base, kFovScale), cot = std::cos(half) / std::max(std::sin(half), 1e-6f);
          const float zn = LF(base, kNear), a = r / (zn - r), bb = zn * r / (zn - r);
          for (int k = 0; k < 3; ++k)
          {
            q.m[0][k] = cot * x[k];
            q.m[1][k] = cot * y[k];
            q.m[2][k] = a * z[k];
            q.m[0][3] -= cot * x[k] * q.pos[k];
            q.m[1][3] -= cot * y[k] * q.pos[k];
            q.m[2][3] -= a * z[k] * q.pos[k];
          }
          q.m[2][3] += bb;
        }
        else if (q.pattern)
        {
          // a point light's picture is looked up by the direction in the world
          q.m[0][0] = q.m[1][1] = q.m[2][2] = 1.0f;
        }
      }
      set->lights.push_back(q);
    }
    GatherLasers(base, set->lasers);
    static size_t s_said = 0;
    static uint32_t s_quiet = 0; // (the Mansion's lasers switch on and off by themselves: one line in 600 frames at most)
    ++s_quiet;
    if (set->lasers.size() != s_said && s_quiet >= 600)
    {
      s_quiet = 0;
      s_said = set->lasers.size();
      REXLOG_INFO("pdz_pt_full: laser tripwires on: {} of the level's {}", s_said, g_lasers_all);
    }
    std::lock_guard<std::mutex> hold(g_lock);
    g_set[b] = std::move(set);
  }

  std::shared_ptr<const Set> ForDrawing(const uint8_t *base)
  {
    const uint32_t b = L32(base, kDrawBuffer);
    std::lock_guard<std::mutex> hold(g_lock);
    return b <= 1 ? g_set[b] : nullptr;
  }
} // namespace pdz::native::pt::lights

void PdzPtGatherLights(const uint8_t *base) { pdz::native::pt::lights::Gather(base); }
