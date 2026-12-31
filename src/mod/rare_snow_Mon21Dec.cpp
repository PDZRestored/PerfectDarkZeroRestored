// Mon 21 Dec (snow job, Part 2): Rare's own falling snow (pdz_restore_rare_snow_Mon21Dec, on in Restored since 2.0, off in Original), on
// the four winter levels, each with its own switch: Mansion, River, multiplayer Tower and Gasplant (the tester, 09:08).
// Rare shipped the snowfall finished and never started it. TU3 addresses:
//   - aid_xml_emitter_snow is loaded with every level (sub_8260FE40 -> [82E1BAA4]);
//   - "set snow amount" sub_825F6148(f1 = amount: 0 stops, else starts the emitter if none runs and stores the amount
//     at instance +0x70, the emission scale); the instance is held at [82FBD1DC]; no code in retail calls it.
// Found by 2023PerfectDark's Perfect Dark Zero: Reinstated (credit), which starts it with the same call. Used here with
// Rare's values only: amount 1 (his full), nothing scaled, his texture, sizes, speeds and place (the emitter's tick
// sub_82613498 puts it 750 units ahead of each player's camera and 400 up; 500 flakes a second, 1.2 - 1.4 s each).
// The emitter lives for its definition's 200 s, so the call is made every game frame, as the routine is written for
// (an instance that ended is started again).
// Roofs (the tester: snow stops only where something above blocks it, never for the whole view): each new flake of this
// emitter gets one ray straight up from its birth place (the collision bullets hit); blocked = Rare's own way of
// removing a particle at birth (age +0xD4 = 1, as his ground probe does when it finds no ground). A second ray along
// its first path (birth speed over its life) ends the flake where it would land on a floor, roof or wall, so none falls
// through a roof into a room. Flakes outside stay, so they are seen from inside.
// Particle (272 bytes, sub_82613908 fills it): +0 place, +0x28 speed, +0x4C gravity, +0xD4 age 0..1, +0xD8 1 / life.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>

#include "guest_readable_Sat21Nov.h"
#include "rare_snow_Mon21Dec.h"

REXCVAR_DEFINE_BOOL(pdz_restore_rare_snow_Mon21Dec, true, "Restored",
                    "Rare's own falling snow on the winter levels switched on below it: the snowfall Rare finished, loaded with every level and "
                    "never started, with his texture, size, speed and amount. Flakes stop only where a roof, an arch or "
                    "an overhang is above them. Credit: found by Perfect Dark Zero: Reinstated (2023PerfectDark). "
                    "On in PDZ Restored since 2.0 (Fri 25 Dec); the Original choice of the Gameplay tab switches it off. "
                    "Off = retail, no falling snow")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_rare_snow_mansion_Mon21Dec, true, "Restored",
                    "With pdz_restore_rare_snow_Mon21Dec: Rare's falling snow on the Mansion (single player and co-op)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_rare_snow_river_Mon21Dec, true, "Restored",
                    "With pdz_restore_rare_snow_Mon21Dec: Rare's falling snow on River (single player and co-op)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_rare_snow_tower_Mon21Dec, true, "Restored",
                    "With pdz_restore_rare_snow_Mon21Dec: Rare's falling snow on the multiplayer map Tower")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_rare_snow_gasplant_Mon21Dec, true, "Restored",
                    "With pdz_restore_rare_snow_Mon21Dec: Rare's falling snow on the multiplayer map Gasplant")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_restore_rare_snow_log_Mon21Dec, false, "Debug",
                    "Log only (Mon 21 Dec): Rare's snow every 5 s: flakes born, stopped under a roof, landed early, alive, "
                    "and some flakes' place, speed, size and life")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_pt_snow_traced_Mon21Dec, true, "Render", // (Wed 30 Dec, the owner 14:29: in 2.0, on)
                    "Full path tracing with Ray Reconstruction (Mon 21 Dec, snow job part 3; needs pdz_restore_rare_snow_Mon21Dec): Rare's "
                    "live snow flakes are put into the traced scene as tiny real pieces, read each frame from his own particle "
                    "buffers (place, last place, size, age; nothing simulated here). Each flake is lit by the traced lights at its "
                    "own place, casts a shadow and shows in reflections; Rare's own drawn snow is left out for the snow emitter "
                    "only while the traced flakes are in the picture. Rare's mode is not touched. Off = his drawn flakes, as before 2.0.")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_825F6148);       // Rare's "set snow amount" (f1)
REX_EXTERN(sub_82259B80);       // physics ray (r3 mask, r4 from, r5 to, r6 collector, r7 1): r3 = hit
REX_EXTERN(sub_82656CA8);       // a player's view (r3 = player): +0xE0 the camera's place; log only
REX_EXTERN(sub_82610888);       // a texture by its name (r3), as the emitter loader resolves them; log only
REX_EXTERN(__imp__sub_82613908); // an emitter's one new particle (r3 emitter)
REX_EXTERN(__imp__sub_82614148); // a particle slot from an emitter's buffer (r3 = particle, 0 = none)

namespace pdz::snow
{
  namespace
  {
    constexpr uint32_t kSnowDefinition = 0x82E1BAA4; // -> aid_xml_emitter_snow, loaded with every level
    constexpr uint32_t kEndless = 0x8208BC00;      // sub_82613498's f19: the "time left" that never runs out
    constexpr uint32_t kSnowInstance = 0x82FBD1DC;   // -> the running snow emitter
    constexpr uint32_t kViewCount = 0x82E42040; // how many views are on screen (his tick's loop)
    constexpr uint32_t kPhysicsWorld = 0x82E3C2F4;   // sub_82259B80 reads [82E3C2F4] and [82E3C2F0]
    constexpr uint32_t kDefinitionOf = 156;          // emitter -> its definition
    constexpr float kRareAmount = 1.0f;              // Rare's full amount
    constexpr float kUp = 20000.0f;                  // the roof ray's length: past any roof of a level

    // guest memory is big-endian
    uint32_t L32(const uint8_t *b, uint32_t a)
    {
      const uint8_t *p = b + a;
      return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }
    void S32(uint8_t *b, uint32_t a, uint32_t v)
    {
      b[a] = uint8_t(v >> 24), b[a + 1] = uint8_t(v >> 16), b[a + 2] = uint8_t(v >> 8), b[a + 3] = uint8_t(v);
    }
    float LF(const uint8_t *b, uint32_t a) { return std::bit_cast<float>(L32(b, a)); }
    void SF(uint8_t *b, uint32_t a, float v) { S32(b, a, std::bit_cast<uint32_t>(v)); }

    struct V3 { float x, y, z; };
    V3 LV(const uint8_t *base, uint32_t a) { return {LF(base, a), LF(base, a + 4), LF(base, a + 8)}; }

    // The running level: game state [82D6BFD8]: +8 state (21 = in a level), +25 level id, +40 game type (0 solo, 1 co-op,
    // 2 / 3 multiplayer). Single player and multiplayer levels share their ids (4 = the Mansion AND Urban), so the id is
    // looked up in its own kind's table: list 82D6C2B4: +8 entries, +20 / +24 = the single player size and id -> index
    // table, +28 / +32 multiplayer's (sub_822774D0); an entry's +0 is Rare's level name.
    constexpr uint32_t kGameState = 0x82D6BFD8, kLevelList = 0x82D6C2B4;
    enum class Winter { kNone, kMansion, kRiver, kTower, kGasplant };
    Winter g_winter = Winter::kNone;
    std::string g_level;
    int64_t g_level_ms = -100000;
    bool g_started = false;        // the snow running now was started by this switch
    uint32_t g_definition = 0;     // the snow definition while this switch runs the snow, else 0 (spawn hook's test)

    thread_local bool t_snow_birth = false;
    thread_local uint32_t t_slot = 0;

    // the log
    uint32_t g_born = 0, g_roofed = 0, g_landed = 0, g_lines = 0;
    int64_t g_log_ms = 0;
    double g_check_us = 0.0;         // this thread's time in the roof and landing rays
    uint32_t g_buffers = 0;          // the list of particle buffers (sub_82614148's r4: +0x968 first, +0x96C end)
    bool g_textures_logged = false;  // once a level

    // (Part 3) the live flakes for the path tracer. Rare's quad build (sub_82619100) walks a fixed row of 200 particle
    // buffers of 17536 bytes from 0x82FEFD00: +17416 alive count, +17420 the emitter; it leaves out an emitter whose
    // byte +96 is set (his own "not drawn" test, 0x82619254)
    constexpr uint32_t kBufferRow = 0x82FEFD00, kBufferBytes = 17536, kBufferCount = 200, kNotDrawn = 96;
    std::mutex g_flakes_mu;
    std::vector<Flake> g_flakes;
    uint32_t g_flakes_serial = 0;
    std::atomic<int64_t> g_traced_ms{-100000};
    uint32_t g_frame_no = 0, g_flakes_frame = 0xFFFFFFFFu;
    uint32_t g_hidden = 0, g_hidden_lines = 0, g_dumped = 0;

    int64_t NowMs()
    {
      return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count();
    }

    // The bullets' collision (mask 1), Rare's closest-hit collector, from -> to; true with the hit place.
    bool Ray(PPCContext &ctx, uint8_t *base, V3 from, V3 to, V3 *hit)
    {
      const uint32_t buf = (ctx.r1.u32 - 0x600) & ~0xFu;
      std::memset(base + buf, 0, 0x180);
      SF(base, buf + 0, from.x), SF(base, buf + 4, from.y), SF(base, buf + 8, from.z);
      SF(base, buf + 16, to.x), SF(base, buf + 20, to.y), SF(base, buf + 24, to.z);
      const uint32_t coll = buf + 32;
      S32(base, coll, 0x82090738);
      rex::CallFrame frame(ctx);
      frame.ctx.r1.u64 = buf - 0x800;
      frame.ctx.r3.u64 = 1;
      frame.ctx.r4.u64 = buf;
      frame.ctx.r5.u64 = buf + 16;
      frame.ctx.r6.u64 = coll;
      frame.ctx.r7.u64 = 1;
      sub_82259B80(frame.ctx, base);
      if ((frame.ctx.r3.u32 & 0xFF) == 0)
        return false;
      if (hit)
        *hit = LV(base, coll + 68);
      return true;
    }

    void SetSnow(PPCContext &ctx, uint8_t *base, float amount)
    {
      rex::CallFrame frame(ctx);
      frame.ctx.f1.f64 = amount;
      sub_825F6148(frame.ctx, base);
    }

    // A flake was just born at p (r1 of the hook's context is the spawn call's caller): roof and landing.
    void OnBirth(PPCContext &ctx, uint8_t *base, uint32_t p)
    {
      const uint32_t world0 = L32(base, kPhysicsWorld), world1 = L32(base, kPhysicsWorld - 4);
      if (!guestmem::Ok(base, world0, 4) || !guestmem::Ok(base, world1, 4))
        return;
      const V3 at = LV(base, p);
      if (!std::isfinite(at.x + at.y + at.z))
        return;
      ++g_born;
      if (Ray(ctx, base, at, {at.x, at.y + kUp, at.z}, nullptr))
      {
        SF(base, p + 0xD4, 1.0f); // Rare's own removal at birth: age 1
        ++g_roofed;
        return;
      }
      const V3 speed = LV(base, p + 0x28);
      const float gravity = LF(base, p + 0x4C), rate = LF(base, p + 0xD8);
      if (!(rate > 0.0f))
        return;
      const float life = 1.0f / rate;
      const V3 end{at.x + speed.x * life, at.y + speed.y * life - 0.5f * gravity * life * life, at.z + speed.z * life};
      V3 hit{};
      if (Ray(ctx, base, at, end, &hit))
      {
        const float whole = std::sqrt((end.x - at.x) * (end.x - at.x) + (end.y - at.y) * (end.y - at.y) +
                                      (end.z - at.z) * (end.z - at.z));
        const float to_hit = std::sqrt((hit.x - at.x) * (hit.x - at.x) + (hit.y - at.y) * (hit.y - at.y) +
                                       (hit.z - at.z) * (hit.z - at.z));
        const float share = whole > 0.0f ? std::clamp(to_hit / whole, 0.0f, 1.0f) : 0.0f;
        SF(base, p + 0xD8, share > 0.001f ? rate / share : 1000.0f); // it ends where it lands
        ++g_landed;
      }
      if (REXCVAR_GET(pdz_restore_rare_snow_log_Mon21Dec) && g_lines < 12)
      {
        ++g_lines;
        const uint32_t em = L32(base, kSnowInstance);
        const V3 e = guestmem::Ok(base, em, 160) ? LV(base, em + 64) : V3{};
        REXLOG_INFO("pdz_snow: flake ({:.0f} {:.0f} {:.0f}), from the emitter ({:.0f} {:.0f} {:.0f}): {:.0f} {:.0f} "
                    "{:.0f}; speed {:.0f} {:.0f} {:.0f}; gravity {:.1f}; size {:.2f} -> {:.2f}; life {:.2f} s{}",
                    at.x, at.y, at.z, e.x, e.y, e.z, at.x - e.x, at.y - e.y, at.z - e.z, speed.x, speed.y, speed.z,
                    gravity, LF(base, p + 0x6C), LF(base, p + 0x7C), life,
                    LF(base, p + 0xD8) != rate ? " (lands early)" : "");
      }
    }

    // Log only, once a level: Rare's texture objects behind the snow, the cold breath and the waterdrop (their words, and
    // what their pointers lead to), so a texture dump can be matched to its name.
    void LogTextures(PPCContext &ctx, uint8_t *base)
    {
      for (const char *name : {"aid_texture_particles_snowflake", "aid_texture_particles_effect_smoke",
                               "aid_texture_particles_effect_waterdrop"})
      {
        const uint32_t text = (ctx.r1.u32 - 0x600) & ~0xFu;
        std::memcpy(base + text, name, std::strlen(name) + 1);
        rex::CallFrame frame(ctx);
        frame.ctx.r1.u64 = text - 0x800;
        frame.ctx.r3.u64 = text;
        sub_82610888(frame.ctx, base);
        const uint32_t object = frame.ctx.r3.u32;
        const auto words = [&](uint32_t a, uint32_t n) {
          std::string out;
          for (uint32_t i = 0; i < n && guestmem::Ok(base, a + i * 4, 4); ++i)
            out += fmt::format(" {:08X}", L32(base, a + i * 4));
          return out;
        };
        REXLOG_INFO("pdz_snow: texture {} = {:08X}:{}", name, object, words(object, 24));
        // its texels (Rare's copy, tiled, as the fetch constant at +0x48 says), for a picture of it: this run's logs only
        if (const uint32_t data = guestmem::Ok(base, object + 40, 4) ? L32(base, object + 40) : 0;
            guestmem::Ok(base, data, 0x4000))
          if (FILE *f = std::fopen(fmt::format("logs\\{}.bin", name).c_str(), "wb"))
          {
            for (uint32_t k = 0; k < 0x10000 && guestmem::Ok(base, data + k, 0x1000); k += 0x1000)
              std::fwrite(base + data + k, 1, 0x1000, f);
            std::fclose(f);
          }
        for (uint32_t i = 0; i < 24 && guestmem::Ok(base, object + i * 4, 4); ++i)
          if (const uint32_t to = L32(base, object + i * 4); to >= 0x40000000u && to < 0xF0000000u && (to & 3) == 0 &&
                                                             guestmem::Ok(base, to, 64))
            REXLOG_INFO("pdz_snow:   +{} -> {:08X}:{}", i * 4, to, words(to, 16));
      }
    }

    // Log only: every live flake asked now: is something above it? (0 is not expected: a flake drifts 1 to 4 m in its
    // life, so a few pass under an edge.) And the camera: is it under a roof itself, and how high is that roof.
    void Audit(PPCContext &ctx, uint8_t *base, uint32_t em)
    {
      uint32_t alive = 0, under = 0, visited = 0;
      struct Eye { bool on = false; V3 at{}; uint32_t close_by = 0; } eyes[4];
      for (uint32_t k = 0; k < 4 && k < L32(base, kViewCount); ++k)
      {
        rex::CallFrame f(ctx);
        f.ctx.r3.u64 = k;
        sub_82656CA8(f.ctx, base);
        if (guestmem::Ok(base, f.ctx.r3.u32, 240))
          eyes[k] = {true, LV(base, f.ctx.r3.u32 + 224), 0};
      }
      if (guestmem::Ok(base, g_buffers + 2408, 8))
        for (uint32_t n = L32(base, g_buffers + 2408), end = L32(base, g_buffers + 2412);
             n != end && visited < 1024 && guestmem::Ok(base, n, 12); n = L32(base, n + 8), ++visited)
        {
          const uint32_t buffer = L32(base, n);
          if (!guestmem::Ok(base, buffer, 17440) || L32(base, buffer + 17420) != em)
            continue;
          for (uint32_t i = 0; i < 64; ++i)
          {
            const uint32_t p = buffer + i * 272;
            if (!base[p + 261] || LF(base, p + 0xD4) >= 1.0f)
              continue;
            const V3 at = LV(base, p);
            ++alive;
            for (uint32_t k = 0; k < 4; ++k)
              if (eyes[k].on)
                eyes[k].close_by += std::fabs(at.x - eyes[k].at.x) < 2000.0f && std::fabs(at.z - eyes[k].at.z) < 2000.0f ? 1 : 0;
            under += Ray(ctx, base, at, {at.x, at.y + kUp, at.z}, nullptr) ? 1 : 0;
          }
        }
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = 0;
      sub_82656CA8(frame.ctx, base);
      const uint32_t view = frame.ctx.r3.u32;
      V3 eye{}, roof{};
      bool roofed = false;
      if (guestmem::Ok(base, view, 240))
      {
        eye = LV(base, view + 224);
        roofed = Ray(ctx, base, eye, {eye.x, eye.y + kUp, eye.z}, &roof);
      }
      REXLOG_INFO("pdz_snow: live flakes {} ({} of them with something above); within 20 m of each view: {} {} {} {}; camera ({:.0f} {:.0f} {:.0f}) {}", alive,
                  under, eyes[0].close_by, eyes[1].close_by, eyes[2].close_by, eyes[3].close_by, eye.x, eye.y, eye.z,
                  roofed ? fmt::format("UNDER A ROOF {:.0f} above", roof.y - eye.y) : std::string("open to the sky"));
    }

    void Summary(PPCContext &ctx, uint8_t *base, int64_t now)
    {
      if (!REXCVAR_GET(pdz_restore_rare_snow_log_Mon21Dec) || now - g_log_ms < 5000)
        return;
      const float seconds = g_log_ms ? float(now - g_log_ms) / 1000.0f : 0.0f;
      g_log_ms = now;
      const uint32_t em = L32(base, kSnowInstance);
      if (seconds > 0.0f && guestmem::Ok(base, em, 180))
        REXLOG_INFO("pdz_snow: emitter {:08X}, {} view(s), {} buffer(s) of 64 flakes; in {:.1f} s: {} born ({:.0f} a second), {} stopped under a "
                    "roof, {} landed; amount {:.2f}, time left {:.0f} s; the checks took {:.2f} us a flake",
                    em, L32(base, kViewCount), L32(base, em + 88), seconds, g_born, g_born / seconds, g_roofed, g_landed, LF(base, em + 0x70),
                    LF(base, em + 124), g_born ? g_check_us / g_born : 0.0);
      if (seconds > 0.0f && guestmem::Ok(base, em, 180))
        Audit(ctx, base, em);
      if (REXCVAR_GET(pdz_pt_snow_traced_Mon21Dec))
      {
        std::lock_guard lock(g_flakes_mu);
        REXLOG_INFO("pdz_snow: traced flakes: {} read at Rare's last draw; his own drawn snow left out in {} draws since the last line",
                    g_flakes.size(), g_hidden);
        g_hidden = 0;
      }
      g_check_us = 0.0;
      g_born = g_roofed = g_landed = g_lines = 0;
    }

    bool InLevel(uint8_t *base)
    {
      const uint32_t state = L32(base, kGameState);
      return guestmem::Ok(base, state, 44) && L32(base, state + 8) == 21;
    }

    // Rare's name of the running level ("" = none found).
    std::string RareLevelName(uint8_t *base)
    {
      const uint32_t state = L32(base, kGameState);
      if (!guestmem::Ok(base, state, 44))
        return {};
      const uint32_t kind = L32(base, state + 40) >= 2 ? 1 : 0;
      const uint32_t id = base[state + 25];
      const uint32_t size = L32(base, kLevelList + 20 + kind * 8), table = L32(base, kLevelList + 24 + kind * 8);
      const uint32_t entries = L32(base, kLevelList + 8), count = L32(base, kLevelList);
      if (id >= size || !guestmem::Ok(base, table + id * 4, 4))
        return {};
      const uint32_t index = L32(base, table + id * 4);
      if (index >= count || !guestmem::Ok(base, entries + index * 4, 4))
        return {};
      const uint32_t entry = L32(base, entries + index * 4);
      const uint32_t name = guestmem::Ok(base, entry, 8) ? L32(base, entry) : 0;
      std::string out;
      for (uint32_t i = 0; i < 64 && guestmem::Ok(base, name + i, 1) && base[name + i]; ++i)
        out += char(base[name + i]);
      return out;
    }

    // The winter levels (the tester, Mon 21 Dec), by Rare's names.
    Winter WinterLevel(const std::string &name)
    {
      if (name == "aid_xml_level_single_mans")
        return Winter::kMansion;
      if (name == "aid_xml_level_single_airp")
        return Winter::kRiver;
      if (name == "aid_xml_level_multi_towersmall")
        return Winter::kTower;
      if (name == "aid_xml_level_multi_gasplant")
        return Winter::kGasplant;
      return Winter::kNone;
    }

    bool SwitchedOn(Winter w)
    {
      if (!REXCVAR_GET(pdz_restore_rare_snow_Mon21Dec))
        return false;
      switch (w)
      {
      case Winter::kMansion: return REXCVAR_GET(pdz_restore_rare_snow_mansion_Mon21Dec);
      case Winter::kRiver: return REXCVAR_GET(pdz_restore_rare_snow_river_Mon21Dec);
      case Winter::kTower: return REXCVAR_GET(pdz_restore_rare_snow_tower_Mon21Dec);
      case Winter::kGasplant: return REXCVAR_GET(pdz_restore_rare_snow_gasplant_Mon21Dec);
      default: return false;
      }
    }
  } // namespace

  bool TracedOn() { return REXCVAR_GET(pdz_pt_snow_traced_Mon21Dec); }

  uint32_t Flakes(std::vector<Flake> &out)
  {
    std::lock_guard lock(g_flakes_mu);
    out = g_flakes;
    return g_flakes_serial;
  }

  void TracedShown() { g_traced_ms.store(NowMs(), std::memory_order_relaxed); }

  // (Part 3) Rare's quad build at draw time (the hook of sub_82619100, fx_probe_Fri27Nov.cpp). Before it: the live flakes
  // are read once a game frame, and while the path tracer shows them the snow emitter is marked "not drawn" for this
  // call (returns the emitter to give to DrawEnd, 0 = nothing was changed).
  uint32_t DrawBegin(uint8_t *base)
  {
    if (!REXCVAR_GET(pdz_pt_snow_traced_Mon21Dec) || !g_started || !g_definition)
    {
      if (g_flakes_serial)
      {
        std::lock_guard lock(g_flakes_mu);
        g_flakes.clear();
        g_flakes_serial = 0;
      }
      return 0;
    }
    const uint32_t em = L32(base, kSnowInstance);
    if (!guestmem::Ok(base, em, 160) || L32(base, em + kDefinitionOf) != g_definition)
    {
      return 0;
    }
    if (g_flakes_frame != g_frame_no && guestmem::Ok(base, kBufferRow, kBufferCount * kBufferBytes))
    {
      g_flakes_frame = g_frame_no;
      static std::vector<Flake> now; // (the game's thread)
      now.clear();
      for (uint32_t b = 0; b < kBufferCount; ++b)
      {
        const uint32_t buffer = kBufferRow + b * kBufferBytes;
        if (!L32(base, buffer + 17416) || L32(base, buffer + 17420) != em)
        {
          continue;
        }
        for (uint32_t i = 0; i < 64; ++i)
        {
          const uint32_t p = buffer + i * 272;
          const float age = LF(base, p + 0xD4);
          if (!base[p + 261] || !(age >= 0.0f) || age >= 1.0f)
          {
            continue;
          }
          Flake f;
          for (uint32_t a = 0; a < 3; ++a)
          {
            f.at[a] = LF(base, p + a * 4);
            f.last[a] = LF(base, p + 12 + a * 4);
          }
          // Rare's own running values of the flake, as his quad build uses them: its size now (+0xD0; the snow's stays at its
          // size at birth, +0x6C) and its opacity now (+0xCC; the snow's stays 1 all its life: measured, 12 records of all ages)
          const float size = LF(base, p + 0xD0), opacity = LF(base, p + 0xCC);
          if (!(size > 0.0f) || !(size < 100.0f) || !(opacity > 0.0f))
          {
            continue;
          }
          f.size = size;
          f.age = 1.0f - std::min(opacity, 1.0f); // (the share of it that is clear)
          // (log only, once a level: a few live flakes' records as numbers, to read his size and colour over a flake's life)
          if (REXCVAR_GET(pdz_restore_rare_snow_log_Mon21Dec) && g_dumped < 24 && (g_frame_no % 97) == 0 && now.size() > 40 && (now.size() % 37) == 5)
          {
            ++g_dumped;
            std::string words;
            for (uint32_t w = 0x18; w < 0x110; w += 4)
            {
              const float v = LF(base, p + w);
              words += std::fabs(v) < 1e6f && (std::fabs(v) > 1e-6f || v == 0.0f) ? fmt::format(" {:X}:{:.3g}", w, v) : fmt::format(" {:X}:#{:08X}", w, L32(base, p + w));
            }
            REXLOG_INFO("pdz_snow: flake record, age {:.3f}:{}", age, words);
          }
          if (std::isfinite(f.at[0] + f.at[1] + f.at[2] + f.last[0] + f.last[1] + f.last[2] + f.size) && f.size > 0.0f)
          {
            now.push_back(f);
          }
        }
      }
      // nothing moved since the last read (a pause, the test freeze): Rare's "last place" is then older than one tick, so no motion
      double sum = 0.0;
      for (const Flake &f : now)
      {
        sum += double(f.at[0]) + 3.0 * double(f.at[1]) + 7.0 * double(f.at[2]);
      }
      static double s_sum = 0.0;
      static size_t s_count = 0;
      if (sum == s_sum && now.size() == s_count)
      {
        for (Flake &f : now)
        {
          std::memcpy(f.last, f.at, sizeof(f.last));
        }
      }
      s_sum = sum;
      s_count = now.size();
      std::lock_guard lock(g_flakes_mu);
      g_flakes = now;
      g_flakes_serial = g_flakes_serial + 1 ? g_flakes_serial + 1 : 1;
    }
    if (NowMs() - g_traced_ms.load(std::memory_order_relaxed) < 150 && base[em + kNotDrawn] == 0)
    {
      base[em + kNotDrawn] = 1;
      ++g_hidden;
      return em;
    }
    return 0;
  }

  void DrawEnd(uint8_t *base, uint32_t em)
  {
    if (em)
    {
      base[em + kNotDrawn] = 0;
    }
  }

  // Once a game frame, before the particle system's tick (the hook of sub_82610D50, fx_probe_Fri27Nov.cpp).
  void Frame(PPCContext &ctx, uint8_t *base)
  {
    const int64_t now = NowMs();
    ++g_frame_no;
    if (now - g_level_ms >= 500)
    {
      g_level_ms = now;
      const std::string level = InLevel(base) ? RareLevelName(base) : std::string();
      if (level != g_level)
      {
        g_level = level;
        g_winter = WinterLevel(level);
        if (REXCVAR_GET(pdz_restore_rare_snow_log_Mon21Dec) && !level.empty())
          REXLOG_INFO("pdz_snow: level {} (game type {}): {}", level, L32(base, L32(base, kGameState) + 40),
                      g_winter == Winter::kNone ? "not a winter level, no snow" : "a winter level");
        g_started = false; // the level's end took the emitter with it (the instance's handle clears itself)
        g_definition = 0;
        g_buffers = 0;
        g_textures_logged = false;
      }
    }
    const bool on = SwitchedOn(g_winter);
    if ((!on && !g_started) || !InLevel(base)) // (never from the menus or while a level loads)
      return;
    const uint32_t definition = L32(base, kSnowDefinition);
    if (!guestmem::Ok(base, definition, 436))
    {
      g_definition = 0;
      return;
    }
    const uint32_t before = L32(base, kSnowInstance);
    if (!on)
    {
      if (guestmem::Ok(base, before, 160) && L32(base, before + kDefinitionOf) == definition)
        SetSnow(ctx, base, 0.0f);
      g_started = false;
      g_definition = 0;
      REXLOG_INFO("pdz_snow: Rare's snow stopped");
      return;
    }
    g_definition = definition;
    SetSnow(ctx, base, kRareAmount);
    // The emitter ends after his 200 s and is then never started again: the instance stays, so his routine sees one there
    // (run s4). His tick has a value for "never ends" (sub_82613498: a time left equal to the constant at 0x8208BC00 is
    // not counted down); the snow gets that one while it is on.
    const uint32_t running = L32(base, kSnowInstance);
    if (guestmem::Ok(base, running, 160) && L32(base, running + kDefinitionOf) == definition)
      S32(base, running + 124, L32(base, kEndless));
    if (!g_started)
    {
      g_started = true;
      REXLOG_INFO("pdz_snow: Rare's snow started on the {} (definition {:08X}, instance {:08X} -> {:08X})", g_level,
                  definition, before, L32(base, kSnowInstance));
      if (REXCVAR_GET(pdz_restore_rare_snow_log_Mon21Dec) && !g_textures_logged)
      {
        g_textures_logged = true;
        LogTextures(ctx, base);
      }
    }
    Summary(ctx, base, now);
  }
} // namespace pdz::snow

using namespace pdz::snow;

// An emitter's one new particle. Only the snow's gets the roof test; all others run as Rare wrote them.
REX_HOOK_RAW(sub_82613908)
{
  const uint32_t emitter = ctx.r3.u32;
  const uint32_t definition = g_definition;
  const bool snow = definition && L32(base, emitter + kDefinitionOf) == definition;
  t_slot = 0;
  t_snow_birth = snow;
  // Rare's tick (sub_82613498) works out a place for each view (emitter +64) and lets 500 flakes a second fall for each,
  // but the births get the place copied when the tick began (r6 +48): the last view's. With a second camera on screen (the
  // alarm / kill inset, split screen) all the snow went to that one and the main view had none (River, run w_river). With
  // more than one view, each view's flakes are born at the place his loop has just worked out for it. One view: as he wrote it.
  const uint32_t matrix = ctx.r6.u32, step = ctx.r5.u32;
  const bool views = snow && L32(base, kViewCount) > 1 && pdz::guestmem::Ok(base, matrix, 64) && pdz::guestmem::Ok(base, step, 12);
  uint32_t kept[6] = {};
  if (views)
    for (uint32_t i = 0; i < 3; ++i)
    {
      kept[i] = L32(base, matrix + 48 + i * 4);
      kept[3 + i] = L32(base, step + i * 4);
      S32(base, matrix + 48 + i * 4, L32(base, emitter + 64 + i * 4));
      S32(base, step + i * 4, 0); // (the way the last view's place moved since the last tick)
    }
  __imp__sub_82613908(ctx, base);
  if (views)
    for (uint32_t i = 0; i < 3; ++i)
    {
      S32(base, matrix + 48 + i * 4, kept[i]);
      S32(base, step + i * 4, kept[3 + i]);
    }
  t_snow_birth = false;
  if (snow && t_slot)
  {
    const auto t0 = std::chrono::steady_clock::now();
    OnBirth(ctx, base, t_slot);
    g_check_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
  }
}

REX_HOOK_RAW(sub_82614148)
{
  const uint32_t buffers = ctx.r4.u32;
  __imp__sub_82614148(ctx, base);
  if (t_snow_birth)
    g_buffers = buffers;
  if (t_snow_birth && !t_slot)
    t_slot = ctx.r3.u32;
}
