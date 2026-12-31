// Native renderer: Rare's sky picture as the traced scene's sky (native_pt_sky_Fri04Dec.h).
#include "native_pt_sky_Fri04Dec.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h> // (Tue 8 Dec) Rare's sky dome id of the view (pdz_pt_sky_zone_Tue08Dec)

#include "../../guest_readable_Sat21Nov.h"
#include "native.h"
#include "native_device.h"
#include "native_pt_Wed02Dec.h"

REXCVAR_DEFINE_BOOL(pdz_pt_full_sky_picture_Fri04Dec, true, "Render",
                    "Full path tracing: the sky is Rare's own sky picture (its dome, clouds and moon or sun, drawn by "
                    "Rare's own programs) as the light and the reflection of every ray that leaves the scene. Off = "
                    "Rare's two sky / ground colours")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Tue 8 Dec, track A, the owner 16:05: the zones) Rare keeps the sky dome per view (player 1's human +0x19A4 -> +0x518; on
// Datacore / Trinity 0 = 'skydomecs1underwater', 1 = 'skydomecs1'), changed by the level's SkyDome_Change volumes and the
// water camera's rule (82217838). The traced sky keeps the pieces of the dome the game did not draw this frame (Sat 5 Dec),
// so after a change the parts behind the camera would keep the other zone's sky until looked at.
REXCVAR_DEFINE_BOOL(pdz_pt_sky_zone_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec): when Rare switches the sky dome (surface / underwater: its own zone "
                    "state, read each frame), the traced sky is redrawn whole from the new dome, as at a level start, "
                    "so no part of the old zone's sky stays. Off = as before (pieces not drawn since keep the old sky)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Tue 8 Dec, track A, the owner 21:22: the Rooftops sky black in every reflection) Rooftops and level 13 draw their dome with
// a second program of the same kind, 0C16C6F8D58E8C41 (the picture times (1 + c3) plus a second picture), not AD657AC6:
// the traced sky there was never drawn, and every ray that left the scene returned black. Levels 7 and 9 draw both (one
// after the other, as Rare does: both go into the dome). Only draws from Rare's own sky routine are taken (the draw site).
REXCVAR_DEFINE_BOOL(pdz_pt_sky_dome2_Tue08Dec, false, "Render",
                    "Full path tracing (Tue 8 Dec): Rare's second sky-dome program (Rooftops, level 13; also drawn on "
                    "levels 7 and 9) is drawn into the traced sky too, so rays that leave the scene see Rare's sky "
                    "there instead of black. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::pt::sky
{
  namespace
  {
    constexpr uint32_t kSharp = 1024, kSoft = 32;
    constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    struct Cube
    {
      ID3D12Resource *res = nullptr;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;
      D3D12_CPU_DESCRIPTOR_HANDLE srv{};
      D3D12_CPU_DESCRIPTOR_HANDLE rtv[6] = {};
    };
    struct State
    {
      Cube sharp, soft;
      // (Sat 5 Dec) the dome by itself, kept from frame to frame: a piece of it the game does not draw while its camera looks
      // away stays as it was, so the sky's light does not change with a turn. Clouds and disc are drawn over a copy.
      Cube dome_sharp, dome_soft;
      bool over = false; // this frame's copy is made
      D3D12_CPU_DESCRIPTOR_HANDLE null_cube{};
      bool tried = false, ok = false;
      uint64_t frame = ~0ull; // the frame the sides below were begun in
      uint64_t done = 0;      // sky frames since the last new level
      uint32_t first_face = 0, faces = 0;
      int last_layer = 0;
      float zsign = 1.0f;
      uint32_t logged = 0;
    } s;

    bool MakeCube(NativeDevice &dev, Cube &c, uint32_t size, const char *name)
    {
      D3D12_RESOURCE_DESC d{};
      d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      d.Width = size;
      d.Height = size;
      d.DepthOrArraySize = 6;
      d.MipLevels = 1;
      d.Format = kFormat;
      d.SampleDesc.Count = 1;
      d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
      c.res = dev.CreateTexture(d, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, name);
      c.srv = dev.AllocStagingSrv();
      if (!c.res || !c.srv.ptr)
      {
        return false;
      }
      D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
      srv.Format = kFormat;
      srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
      srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      srv.TextureCube.MipLevels = 1;
      dev.device()->CreateShaderResourceView(c.res, &srv, c.srv);
      for (uint32_t i = 0; i < 6; ++i)
      {
        c.rtv[i] = dev.AllocRtv();
        if (!c.rtv[i].ptr)
        {
          return false;
        }
        D3D12_RENDER_TARGET_VIEW_DESC r{};
        r.Format = kFormat;
        r.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
        r.Texture2DArray.FirstArraySlice = i;
        r.Texture2DArray.ArraySize = 1;
        dev.device()->CreateRenderTargetView(c.res, &r, c.rtv[i]);
      }
      return true;
    }
    bool Ensure(NativeDevice &dev)
    {
      if (!s.tried)
      {
        s.tried = true;
        s.ok = MakeCube(dev, s.sharp, kSharp, "pdz_pt_full sky") && MakeCube(dev, s.soft, kSoft, "pdz_pt_full sky, soft") &&
               MakeCube(dev, s.dome_sharp, kSharp, "pdz_pt_full sky dome") && MakeCube(dev, s.dome_soft, kSoft, "pdz_pt_full sky dome, soft");
        REXLOG_INFO("pdz_pt_full: the sky's cube map {}", s.ok ? "ready" : "FAILED");
      }
      return s.ok;
    }
    void CopyDome(NativeDevice &dev)
    {
      if (s.over)
      {
        return;
      }
      s.over = true;
      const auto copy = [&](Cube &from, Cube &to, uint32_t first, uint32_t count) {
        dev.Transition(from.res, from.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        dev.Transition(to.res, to.state, D3D12_RESOURCE_STATE_COPY_DEST);
        for (uint32_t i = 0; i < count; ++i)
        {
          D3D12_TEXTURE_COPY_LOCATION a{}, b{};
          a.pResource = from.res;
          b.pResource = to.res;
          a.Type = b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
          a.SubresourceIndex = b.SubresourceIndex = (first + i) % 6;
          dev.list()->CopyTextureRegion(&b, 0, 0, 0, &a, nullptr);
        }
        dev.Transition(to.res, to.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      };
      copy(s.dome_soft, s.soft, 0, 6);
      copy(s.dome_sharp, s.sharp, s.first_face, s.faces);
    }
    // the cube's sides: right, up, forward in the cube's own axes (Direct3D's convention)
    const float kAxes[6][3][3] = {{{0, 0, -1}, {0, 1, 0}, {1, 0, 0}},  {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}}, {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
                                  {{1, 0, 0}, {0, 0, 1}, {0, -1, 0}}, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},  {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}}};
  } // namespace

  bool On()
  {
    return FullOn() && REXCVAR_GET(pdz_pt_full_sky_picture_Fri04Dec);
  }
  int Layer(uint64_t h)
  {
    return h == 0xad657ac6b0820b7full || (h == 0x0c16c6f8d58e8c41ull && (REXCVAR_GET(pdz_pt_sky_dome2_Tue08Dec) || pt::Recommended("pdz_pt_sky_dome2_Tue08Dec"))) ? 1 : h == 0xa0bf09a549d09c35ull ? 2 : h == 0x9c994dc070f31de4ull ? 3 : 0;
  }
  DXGI_FORMAT Format() { return kFormat; }
  void Forget() { s.done = 0; }

  namespace
  {
    uint64_t g_pieces_frame = 0;
    uint32_t g_pieces = 0, g_pieces_last = 0;
  } // namespace
  uint32_t Pieces() { return g_pieces_last; }

  namespace
  {
    // (Tue 8 Dec) Rare's sky dome and lighting set ids of player 1's view, ~0u if not readable. A plain load (the readable
    // check is cached per 64 KB block): no syscall per frame.
    void RareZone(uint32_t &dome, uint32_t &lighting)
    {
      dome = lighting = ~0u;
      auto *memory = REX_KERNEL_MEMORY();
      if (!memory)
      {
        return;
      }
      const uint8_t *base = memory->virtual_membase();
      const auto load = [base](uint32_t a, uint32_t &out) {
        if (!pdz::guestmem::Ok(base, a, 4))
        {
          return false;
        }
        uint32_t u;
        std::memcpy(&u, base + a, 4);
        out = _byteswap_ulong(u);
        return true;
      };
      constexpr uint32_t kPlayerOne = 0x82E3C3E4, kViewOf = 0x19A4, kLighting = 0x4EC, kDome = 0x518;
      uint32_t jo = 0, view = 0;
      if (load(kPlayerOne, jo) && jo && load(jo + kViewOf, view) && view && load(view + kDome, dome))
      {
        load(view + kLighting, lighting);
      }
    }
    uint32_t g_zone_dome = ~0u, g_zone_lighting = ~0u, g_zone_redraws = 0;
  } // namespace
  uint32_t Begin(NativeDevice &dev, int layer, uint32_t record_sequence, const float c7[16], Face faces[kMaxFaces])
  {
    const uint64_t frame = dev.frame_index();
    if (frame != g_pieces_frame) // (Sat 5 Dec, the turn log) how many pieces of its sky the game drew in the last frame that had one
    {
      g_pieces_frame = frame;
      g_pieces_last = g_pieces;
      g_pieces = 0;
    }
    ++g_pieces;
    if (frame != s.frame)
    {
      const ViewMatrix v = ViewMatrixFor(record_sequence);
      if (layer != 1 || !v.have || !Ensure(dev))
      {
        return 0; // the sky starts with its dome
      }
      s.frame = frame;
      s.last_layer = 0;
      if (REXCVAR_GET(pdz_pt_sky_zone_Tue08Dec))
      {
        uint32_t dome, lighting;
        RareZone(dome, lighting);
        if (dome != ~0u && g_zone_dome != ~0u && dome != g_zone_dome && s.done)
        {
          s.done = 0; // Forget(): cleared and all six sides drawn from the new dome this frame
          if (++g_zone_redraws <= 40 || g_zone_redraws % 50 == 0)
          {
            REXLOG_INFO("pdz_pt_full: sky zone: Rare's view switched sky dome {} -> {}, lighting set {} -> {}: the traced sky "
                        "is redrawn whole (#{}, pdz_pt_sky_zone_Tue08Dec)",
                        g_zone_dome, dome, int32_t(g_zone_lighting), int32_t(lighting), g_zone_redraws);
          }
        }
        if (dome != ~0u)
        {
          g_zone_dome = dome;
          g_zone_lighting = lighting;
        }
      }
      // the soft cube whole, the sharp one a side a frame (all six the first time)
      s.first_face = s.done == 0 ? 0 : uint32_t(frame % 6);
      s.faces = s.done == 0 ? 6 : 1;
      s.over = false;
      dev.Transition(s.dome_sharp.res, s.dome_sharp.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      dev.Transition(s.dome_soft.res, s.dome_soft.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      if (s.done++ == 0)
      {
        const float black[4] = {};
        for (uint32_t i = 0; i < 6; ++i)
        {
          dev.list()->ClearRenderTargetView(s.dome_soft.rtv[i], black, 0, nullptr);
          dev.list()->ClearRenderTargetView(s.dome_sharp.rtv[i], black, 0, nullptr);
        }
      }
    }
    else if (layer < s.last_layer || (layer == 1 && s.over))
    {
      return 0; // a second view's sky
    }
    s.last_layer = layer;
    if (layer != 1)
    {
      CopyDome(dev);
      dev.Transition(s.sharp.res, s.sharp.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      dev.Transition(s.soft.res, s.soft.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    const ViewMatrix v = ViewMatrixFor(record_sequence);
    if (!v.have)
    {
      return 0;
    }
    // Rare's rows give a model point's clip position: x / y along the view's right / up (times the projection's
    // scale), w along its forward axis. Without the scale they are the point in Rare's view space.
    float view[3][4];
    float len[3];
    for (int r = 0; r < 3; ++r)
    {
      const float *row = c7 + 4 * (r == 2 ? 3 : r);
      len[r] = std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
      if (!(len[r] > 1e-12f) || !std::isfinite(len[r]))
      {
        return 0;
      }
    }
    for (int r = 0; r < 3; ++r)
    {
      const float *row = c7 + 4 * (r == 2 ? 3 : r);
      const float k = (r == 2 ? -1.0f : 1.0f) * len[2] / len[r];
      for (int c = 0; c < 4; ++c)
      {
        view[r][c] = row[c] * k;
      }
    }
    // model -> world directions: the view matrix's transpose
    float world[3][4];
    for (int r = 0; r < 3; ++r)
    {
      for (int c = 0; c < 4; ++c)
      {
        world[r][c] = v.rot[r] * view[0][c] + v.rot[3 + r] * view[1][c] + v.rot[6 + r] * view[2][c];
      }
    }
    // The cube's axes are left-handed (right x up = forward); Rare's picture has right x up = backward, so the cube's z
    // runs against the world's: the triangles keep the way round Rare culls by.
    s.zsign = -1.0f;
    if (s.logged < 3 && layer == 1)
    {
      ++s.logged;
      REXLOG_INFO("pdz_pt_full: the sky's dome, model to world: {:.4f} {:.4f} {:.4f} {:.2f} | {:.4f} {:.4f} {:.4f} {:.2f} | {:.4f} {:.4f} {:.4f} {:.2f}",
                  world[0][0], world[0][1], world[0][2], world[0][3], world[1][0], world[1][1], world[1][2], world[1][3], world[2][0], world[2][1],
                  world[2][2], world[2][3]);
    }
    uint32_t n = 0;
    auto add = [&](const Cube &cube, uint32_t size, uint32_t side) {
      Face &f = faces[n++];
      f.rtv = cube.rtv[side];
      f.size = size;
      for (int c = 0; c < 4; ++c)
      {
        const float p[3] = {world[0][c], world[1][c], s.zsign * world[2][c]};
        const auto dot = [&](int a) { return kAxes[side][a][0] * p[0] + kAxes[side][a][1] * p[1] + kAxes[side][a][2] * p[2]; };
        const float w = dot(2);
        f.rows[c] = dot(0);
        f.rows[4 + c] = dot(1);
        f.rows[8 + c] = 0.5f * w;
        f.rows[12 + c] = w;
      }
    };
    // (the soft cube lights the diffuse surfaces: without the disc, which is Rare's sun light already, traced by itself)
    for (uint32_t i = 0; i < 6 && layer != 3; ++i)
    {
      add(layer == 1 ? s.dome_soft : s.soft, kSoft, i);
    }
    for (uint32_t i = 0; i < s.faces; ++i)
    {
      add(layer == 1 ? s.dome_sharp : s.sharp, kSharp, (s.first_face + i) % 6);
    }
    return n;
  }

  bool ForTrace(NativeDevice &dev, D3D12_CPU_DESCRIPTOR_HANDLE srv[2], float k[4])
  {
    k[0] = k[2] = k[3] = 0.0f;
    k[1] = s.zsign;
    if (!On())
    {
      return false;
    }
    k[2] = 1.0f; // the sky is its picture (black where the level has none)
    if (!s.ok || s.done == 0)
    {
      return false;
    }
    CopyDome(dev); // (a sky without clouds or disc)
    dev.Transition(s.sharp.res, s.sharp.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.Transition(s.soft.res, s.soft.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    srv[0] = s.sharp.srv;
    srv[1] = s.soft.srv;
    k[0] = 1.0f;
    return true;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE NullCube(NativeDevice &dev)
  {
    if (!s.null_cube.ptr)
    {
      s.null_cube = dev.AllocStagingSrv();
      if (s.null_cube.ptr)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = kFormat;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.TextureCube.MipLevels = 1;
        dev.device()->CreateShaderResourceView(nullptr, &srv, s.null_cube);
      }
    }
    return s.null_cube;
  }
} // namespace pdz::native::pt::sky
