// Native renderer: the effects lab (native_fx_Tue01Dec.h). OFF by default.
//
// Light pass (before Rare's sun / ambient draw): copies of the draw's depth (slot 2, the G-buffer pass's depth, guest
// 20e4 values) and G-buffer normals (slot 0: view-space xy * 0.5 + 0.5, z rebuilt, w = flip); pass 1 writes raw AO (r)
// and contact light (g) at the light buffer's size, pass 2 blurs the AO (depth-aware 4 x 4) and keeps g. Rare's view
// space here (the sun / ambient shader's own maths): z = c0.w / (d + c0.z) (negative: the camera looks down -z), x / y =
// ndc * c0.xy * z (x right, y up); normals face +z; c[2] = the direction towards the sun.
// Post (at the scene copy): SSR from the same copies and a copy of the back buffer; the debug views.
#include "native_fx_Tue01Dec.h"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "native.h"
#include "native_manga_Tue01Dec.h"
#include "native_textures.h"

REXCVAR_DEFINE_BOOL(pdz_fx_ao_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): screen-space ambient occlusion (horizon samples from the G-buffer depth "
                    "and normals, blurred) into ONLY the ambient term of Rare's sun / ambient light pass: direct sun, "
                    "local lights, emissives and fog are untouched. A modern look, not the 90s preset's. Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_ao_strength_Tue01Dec, 1.5, "Render", "Effects lab: ambient occlusion strength, 0..2")
    .range(0.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_ao_radius_m_Tue01Dec, 1.0, "Render", "Effects lab: ambient occlusion radius in metres")
    .range(0.1, 5.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_contact_shadows_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): contact shadows: short screen-space rays towards the sun, into ONLY the "
                    "sun's visibility in Rare's sun / ambient light pass (fine shadows where Rare's shadow maps blur). "
                    "Off = nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_contact_shadows_m_Tue01Dec, 0.4, "Render", "Effects lab: contact shadow ray length in metres")
    .range(0.05, 3.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_ssr_Tue01Dec, false, "Render",
                    "Effects lab (Tue 1 Dec): screen-space reflections on glossy surfaces (Rare's own G-buffer gloss), "
                    "of the finished picture, before the HUD; where the ray leaves the screen Rare's picture stays. Off "
                    "= nothing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_fx_ssr_strength_Tue01Dec, 0.6, "Render", "Effects lab: screen-space reflection strength, 0..1")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_fx_view_x_sign_Tue01Dec, -1, "Debug",
                     "Effects lab (styles fix, Tue 1 Dec): the sign of view x against the screen's u in the lab's maths "
                     "(+1 = Rare's light shaders' own, from their c[20]; -1 = the lab's first convention). Must agree with "
                     "Rare's normals and light positions; check view: pdz_fx_debug_Tue01Dec 3 (green = agrees)")
    .range(-1, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_fx_debug_Tue01Dec, 0, "Debug",
                     "Effects lab (testing): 0 = normal, 1 = ambient occlusion only (grey), 2 = contact light only, "
                     "3 = Rare's gloss (left) and the conventions check (right), 4 = SSR hits only")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fx_log_Tue01Dec, false, "Debug", "Effects lab: a diagnostic line every 600 frames")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::fx
{
  namespace
  {
    const char kSource[] = R"HLSL(
cbuffer C : register(b0)
{
  float4 size;  // target w, h, 1 / w, 1 / h
  float4 c0;    // Rare's depth constant: 1 / P00, 1 / P11, 1 - P22, P32
  float4 sun;   // view-space direction towards the sun (xyz)
  float4 ao;    // radius (cm), strength, on, frame
  float4 cs;    // length (cm), on, thickness (cm), 0
  float4 ssr;   // strength, on, debug view, 0
  float4 src;   // source (depth / normal copies) w, h, 0, 0
  float4 scn;   // (styles fix) xy: scene size / depth-surface size, z: 1 = the target has the depth surface's layout,
                // w: the view x sign (+1 = Rare's: x runs with the screen's u)
};
Texture2D<float> t_depth : register(t0);
Texture2D<float4> t_norm : register(t1);
Texture2D<float4> t_a : register(t2); // pass 2: the raw AO / contact; post: the back-buffer copy
Texture2D<float4> t_b : register(t3); // post: the light-pass result
SamplerState s_pt : register(s0);
SamplerState s_lin : register(s1);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
  float2 p = float2((id << 1) & 2, id & 2);
  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
// (styles fix, Tue 1 Dec) uv below = SCENE uv (0..1 over Rare's 1216x640 scene = Rare's ndc). The depth copy is the
// whole 1280x720 depth surface with the scene in its top-left corner: read it at uv * scn.xy.
float2 SceneUv(float4 pos)
{
  float2 u = pos.xy * size.zw;
  return scn.z > 0.5 ? u / scn.xy : u;
}
float2 PxUv() { return scn.z > 0.5 ? size.zw / scn.xy : size.zw; } // one target pixel in scene uv
// View z (negative) at a uv of the depth surface's own layout; -1e7 = nothing there.
float ViewZd(float2 du)
{
  float k = t_depth.SampleLevel(s_pt, du, 0.0) + c0.z;
  return k > 0.0 ? c0.w / k : -1e7;
}
// View z at a scene uv.
float ViewZ(float2 uv) { return ViewZd(uv * scn.xy); }
float3 ViewPos(float2 uv)
{
  float z = ViewZ(uv);
  // (styles fix) the x sign is a switch: Rare's light shaders run x WITH the screen's u (c[20]); the check view of the
  // morning of 1 Dec agreed with the normals only against it (pdz_fx_view_x_sign_Tue01Dec)
  float2 ndc = float2(scn.w * (uv.x * 2.0 - 1.0), 1.0 - uv.y * 2.0);
  return float3(ndc * c0.xy * z, z);
}
float2 ToUv(float3 p)
{
  float2 ndc = p.xy / (c0.xy * p.z);
  return float2(0.5 + scn.w * ndc.x * 0.5, 0.5 - ndc.y * 0.5);
}
float3 NormalAt(float2 uv)
{
  float4 t = t_norm.SampleLevel(s_pt, uv, 0.0);
  float2 xy = t.zy * 2.0 - 1.0; // the game reads this target through the fetch swizzle 3012 (x = host z)
  xy = t.w > 0.0 ? -xy : xy;
  return float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
}
float Noise(float2 px) { return frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715)))); }

// Pass 1: raw AO (r) and contact light (g).
float4 ps_light(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float3 P = ViewPos(uv);
  if (P.z < -1e6 || any(uv > 1.0))
  {
    return float4(1.0, 1.0, 0.0, 1.0);
  }
  float3 N = NormalAt(uv);
  float occ = 1.0, lit = 1.0;
  if (ao.z > 0.5)
  {
    // Horizon based: in each of 6 directions the highest occluder over the tangent plane (sine of its elevation,
    // fading with distance); AO = 1 - the mean.
    float sum = 0.0;
    float rpx = ao.x / (abs(c0.x) * abs(P.z)) * 0.5 / PxUv().x; // the radius in pixels
    rpx = clamp(rpx, 2.0, 0.12 * size.x);
    float rot = Noise(pos.xy) * 6.2831853;
    [unroll] for (int d = 0; d < 4; ++d)
    {
      float a = rot + d * 1.5707963;
      float2 dir = float2(cos(a), sin(a)) * PxUv();
      float h = 0.0;
      [unroll] for (int s = 1; s <= 4; ++s)
      {
        float t = (s - 0.5 + Noise(pos.xy + s)) / 4.0;
        float3 Q = ViewPos(uv + dir * rpx * t);
        float3 v = Q - P;
        float dist = length(v);
        if (Q.z > -1e6 && dist > 0.5)
        {
          h = max(h, saturate(dot(N, v) / dist - 0.1) * saturate(1.0 - 0.5 * dist * dist / (ao.x * ao.x)));
        }
      }
      sum += h;
    }
    occ = saturate(1.0 - ao.y * sum / 4.0);
  }
  if (cs.y > 0.5 && dot(N, sun.xyz) > 0.0)
  {
    float3 L = normalize(sun.xyz);
    float3 Q0 = P + N * (0.004 * abs(P.z) + 1.0);
    float shadow = 0.0;
    float j = Noise(pos.xy);
    [loop] for (int s = 1; s <= 12; ++s)
    {
      float3 Q = Q0 + L * cs.x * (s - 1.0 + j) / 12.0;
      float2 q = ToUv(Q);
      if (any(q < 0.0) || any(q > 1.0))
      {
        break;
      }
      float zs = ViewZ(q);
      float gap = zs - Q.z; // > 0: the surface seen there is nearer the camera than the ray point
      if (gap > 0.02 * abs(Q.z) * 0.01 + 1.0 && gap < cs.z)
      {
        shadow = 1.0;
        break;
      }
    }
    lit = 1.0 - shadow;
  }
  return float4(occ, lit, 0.0, 1.0);
}

// Pass 2: the AO blurred over 4 x 4 with depth weights (the noise pattern is 4 x 4); contact light kept.
float4 ps_blur(float4 pos : SV_Position) : SV_Target
{
  float2 uv = pos.xy * size.zw; // the depth surface's layout
  float zc = ViewZd(uv);
  float sum = 0.0, wsum = 0.0;
  [unroll] for (int y = -2; y < 2; ++y)
  {
    [unroll] for (int x = -2; x < 2; ++x)
    {
      float2 o = (float2(x, y) + 0.5) * size.zw;
      float z = ViewZd(uv + o);
      float w = exp(-abs(z - zc) / max(abs(zc) * 0.02, 1.0));
      sum += t_a.SampleLevel(s_pt, uv + o, 0.0).r * w;
      wsum += w;
    }
  }
  return float4(sum / max(wsum, 1e-4), t_a.Load(int3(pos.xy, 0)).g, 0.0, 1.0);
}

// Post: SSR on glossy pixels + the debug views, into the back buffer (uv = the light-buffer layout).
float4 ps_post(float4 pos : SV_Position) : SV_Target
{
  float2 uv = SceneUv(pos);
  float4 c4 = t_a.Load(int3(pos.xy, 0));
  float3 col = c4.rgb;
  int dbg = int(ssr.z + 0.5);
  float4 lp = t_b.SampleLevel(s_lin, uv * scn.xy, 0.0); // the light-pass result has the depth surface's layout
  if (dbg == 1)
  {
    return float4(lp.rrr, c4.a);
  }
  if (dbg == 2)
  {
    return float4(lp.ggg, c4.a);
  }
  float4 nt = t_norm.SampleLevel(s_pt, uv, 0.0);
  float expo = nt.x * 255.0; // Rare's specular exponent (G-buffer RT1.z / 255, host x after the swizzle)
  float3 P = ViewPos(uv);
  if (dbg == 3)
  {
    // Rare's exponent (grey = exponent / 255) and, in red / green, whether Rare's normal agrees with the one rebuilt
    // from the depth (green = agrees, red = mirrored): the conventions check.
    float2 e = PxUv();
    float3 dx = ViewPos(uv + float2(e.x, 0.0)) - ViewPos(uv - float2(e.x, 0.0));
    float3 dy = ViewPos(uv - float2(0.0, e.y)) - ViewPos(uv + float2(0.0, e.y));
    float3 nd = normalize(cross(dx, dy));
    nd = nd.z < 0.0 ? -nd : nd;
    float ag = dot(nd, NormalAt(uv));
    return float4(uv.x < 0.5 ? (expo / 255.0).xxx : float3(saturate(-ag * 2.0 + 1.0), saturate(ag), 0.0), c4.a);
  }
  float3 hit_col = col;
  float f = 0.0;
  if (ssr.y > 0.5 && P.z > -1e6 && expo > 6.0)
  {
    float3 N = NormalAt(uv);
    float3 V = normalize(P);
    float3 R = reflect(V, N);
    float t = 4.0 + 0.002 * abs(P.z);
    float3 prev = P;
    bool hit = false;
    float2 q = uv;
    [loop] for (int i = 0; i < 40; ++i)
    {
      float3 Q = P + R * t;
      q = ToUv(Q);
      if (any(q < 0.0) || any(q > 1.0) || Q.z > -1.0)
      {
        break;
      }
      float zs = ViewZ(q);
      float gap = zs - Q.z;
      if (gap > 0.0 && gap < 30.0 + 0.15 * t)
      {
        // refine between the last miss and this point
        float3 a = prev, b = Q;
        [unroll] for (int k = 0; k < 5; ++k)
        {
          float3 m = 0.5 * (a + b);
          float2 mq = ToUv(m);
          if (ViewZ(mq) - m.z > 0.0) b = m; else a = m;
        }
        q = ToUv(b);
        hit = true;
        break;
      }
      prev = Q;
      t *= 1.25;
    }
    if (hit)
    {
      float2 edge = min(q, 1.0 - q);
      float fade = saturate(min(edge.x, edge.y) * 12.0);
      float fres = 0.15 + 0.85 * pow(1.0 - saturate(dot(-V, N)), 4.0);
      float gloss = smoothstep(6.0, 48.0, expo);
      f = ssr.x * fade * fres * gloss;
      hit_col = t_a.SampleLevel(s_lin, q, 0.0).rgb;
    }
  }
  if (dbg == 4)
  {
    return float4(lerp(0.0.xxx, hit_col, f > 0.0 ? 1.0 : 0.0), c4.a);
  }
  return float4(lerp(col, hit_col, f), c4.a);
}
)HLSL";

    struct Constants
    {
      float size[4], c0[4], sun[4], ao[4], cs[4], ssr[4], src[4];
      float scn[4]; // (styles fix) scene / depth-surface size, target layout
    };

    struct Tex
    {
      ID3D12Resource *res = nullptr;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
      D3D12_CPU_DESCRIPTOR_HANDLE srv{}, rtv{};
      uint32_t w = 0, h = 0;
      DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };

    struct State
    {
      bool init_tried = false, ok = false;
      ID3D12RootSignature *root = nullptr;
      ID3DBlob *vs = nullptr, *ps_light = nullptr, *ps_blur = nullptr, *ps_post = nullptr;
      std::unordered_map<uint64_t, ID3D12PipelineState *> psos; // (pass, format)
      Tex dep, nrm, raw, lp, col;
      uint64_t lp_frame = ~0ull, src_frame = ~0ull;
      float c0[4] = {}, sun[4] = {};
      D3D12_CPU_DESCRIPTOR_HANDLE null_srv{};
      bool any = false;
      uint32_t win = 0, win_light = 0, win_post = 0;
    };
    State g;

    float LoadBeF(const uint8_t *p)
    {
      const uint32_t v = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    }

    ID3DBlob *Compile(NativeDevice &dev, const char *entry, const char *target)
    {
      ID3DBlob *code = nullptr, *errors = nullptr;
      const HRESULT hr = dev.d3d_compile()(kSource, sizeof(kSource) - 1, "pdz_native_fx", nullptr, nullptr, entry, target, 0, 0,
                                           &code, &errors);
      if (FAILED(hr))
      {
        REXLOG_ERROR("pdz_native: fx lab D3DCompile({}) failed: {}", entry, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        code = nullptr;
      }
      if (errors)
      {
        errors->Release();
      }
      return code;
    }

    bool Init(NativeDevice &dev)
    {
      if (g.init_tried)
      {
        return g.ok;
      }
      g.init_tried = true;
      if (!dev.d3d_compile() || !dev.serialize_root_signature())
      {
        return false;
      }
      D3D12_DESCRIPTOR_RANGE range{};
      range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      range.NumDescriptors = 4;
      range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
      D3D12_ROOT_PARAMETER params[2]{};
      params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      params[1].DescriptorTable.NumDescriptorRanges = 1;
      params[1].DescriptorTable.pDescriptorRanges = &range;
      params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_STATIC_SAMPLER_DESC samplers[2]{};
      for (uint32_t i = 0; i < 2; ++i)
      {
        samplers[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
        samplers[i].ShaderRegister = i;
        samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      }
      D3D12_ROOT_SIGNATURE_DESC rs{};
      rs.NumParameters = 2;
      rs.pParameters = params;
      rs.NumStaticSamplers = 2;
      rs.pStaticSamplers = samplers;
      ID3DBlob *blob = nullptr, *errors = nullptr;
      if (FAILED(dev.serialize_root_signature()(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
          FAILED(dev.device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&g.root))))
      {
        REXLOG_ERROR("pdz_native: fx lab root signature failed");
        if (errors)
        {
          errors->Release();
        }
        if (blob)
        {
          blob->Release();
        }
        return false;
      }
      blob->Release();
      const auto t0 = std::chrono::steady_clock::now();
      g.vs = Compile(dev, "vs_main", "vs_5_0");
      g.ps_light = Compile(dev, "ps_light", "ps_5_0");
      g.ps_blur = Compile(dev, "ps_blur", "ps_5_0");
      g.ps_post = Compile(dev, "ps_post", "ps_5_0");
      g.ok = g.vs && g.ps_light && g.ps_blur && g.ps_post;
      g.null_srv = dev.AllocStagingSrv();
      if (g.null_srv.ptr)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(nullptr, &srv, g.null_srv);
      }
      REXLOG_INFO("pdz_native: fx lab passes {} ({:.1f} ms to compile)", g.ok ? "ready" : "FAILED",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      return g.ok;
    }

    ID3D12PipelineState *Pso(NativeDevice &dev, ID3DBlob *ps, uint32_t pass, DXGI_FORMAT format)
    {
      const uint64_t key = (uint64_t(pass) << 32) | uint32_t(format);
      if (auto it = g.psos.find(key); it != g.psos.end())
      {
        return it->second;
      }
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
      d.pRootSignature = g.root;
      d.VS = {g.vs->GetBufferPointer(), g.vs->GetBufferSize()};
      d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
      d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      d.SampleMask = UINT_MAX;
      d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.DepthClipEnable = TRUE;
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      d.NumRenderTargets = 1;
      d.RTVFormats[0] = format;
      d.SampleDesc.Count = 1;
      ID3D12PipelineState *pso = nullptr;
      if (FAILED(dev.device()->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
      {
        REXLOG_ERROR("pdz_native: fx lab PSO {} format {} failed", pass, uint32_t(format));
        pso = nullptr;
      }
      g.psos.emplace(key, pso);
      return pso;
    }

    void Free(NativeDevice &dev, Tex &t)
    {
      if (t.res)
      {
        dev.ReleaseLater(t.res);
      }
      dev.FreeStagingSrv(t.srv);
      dev.FreeRtv(t.rtv);
      t = Tex{};
    }

    DXGI_FORMAT SrvFormatOf(DXGI_FORMAT f)
    {
      switch (f)
      {
      case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
      case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
      case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
      default: return f;
      }
    }

    bool Make(NativeDevice &dev, Tex &t, DXGI_FORMAT format, uint32_t w, uint32_t h, bool rtv, const char *name)
    {
      if (t.res && t.w == w && t.h == h && t.format == format)
      {
        return true;
      }
      Free(dev, t);
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = w;
      desc.Height = h;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.Format = format;
      desc.SampleDesc.Count = 1;
      desc.Flags = rtv ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
      t.res = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, name);
      if (!t.res)
      {
        return false;
      }
      t.state = D3D12_RESOURCE_STATE_COPY_DEST;
      t.w = w;
      t.h = h;
      t.format = format;
      t.srv = dev.AllocStagingSrv();
      if (t.srv.ptr)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = SrvFormatOf(format);
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(t.res, &srv, t.srv);
      }
      if (rtv)
      {
        t.rtv = dev.AllocRtv();
        if (t.rtv.ptr)
        {
          D3D12_RENDER_TARGET_VIEW_DESC rd{};
          rd.Format = format;
          rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
          dev.device()->CreateRenderTargetView(t.res, &rd, t.rtv);
        }
      }
      g.any = true;
      REXLOG_INFO("pdz_native: fx lab texture {} {}x{} format {}", name, w, h, uint32_t(format));
      return t.srv.ptr && (!rtv || t.rtv.ptr);
    }

    bool CopyMirror(NativeDevice &dev, HostTexture &src, Tex &t, const char *name)
    {
      if (!src.resource)
      {
        return false;
      }
      const D3D12_RESOURCE_DESC sd = src.resource->GetDesc();
      if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || !Make(dev, t, sd.Format, uint32_t(sd.Width), sd.Height, false, name))
      {
        return false;
      }
      Textures::Get().Transition(src, D3D12_RESOURCE_STATE_COPY_SOURCE);
      dev.Transition(t.res, t.state, D3D12_RESOURCE_STATE_COPY_DEST);
      D3D12_TEXTURE_COPY_LOCATION to{}, from{};
      to.pResource = t.res;
      to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      from.pResource = src.resource;
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dev.list()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
      return true;
    }

    void ReleaseAll(NativeDevice &dev)
    {
      for (Tex *t : {&g.dep, &g.nrm, &g.raw, &g.lp, &g.col})
      {
        Free(dev, *t);
      }
      g.lp_frame = g.src_frame = ~0ull;
      g.any = false;
      REXLOG_INFO("pdz_native: fx lab off: its textures released");
    }

    // One full-screen triangle into `out` with table {a, b, c, d}.
    void Pass(NativeDevice &dev, ID3D12PipelineState *pso, D3D12_CPU_DESCRIPTOR_HANDLE out, uint32_t w, uint32_t h,
              const Constants &c, D3D12_CPU_DESCRIPTOR_HANDLE s0, D3D12_CPU_DESCRIPTOR_HANDLE s1, D3D12_CPU_DESCRIPTOR_HANDLE s2,
              D3D12_CPU_DESCRIPTOR_HANDLE s3)
    {
      UploadSlice cb = dev.Upload(sizeof(Constants), 256);
      Descriptor table = dev.AllocSrv(4);
      if (!cb.cpu || !table.cpu.ptr)
      {
        return;
      }
      std::memcpy(cb.cpu, &c, sizeof(c));
      const uint32_t inc = dev.srv_descriptor_size();
      const D3D12_CPU_DESCRIPTOR_HANDLE src[4] = {s0, s1, s2, s3};
      for (uint32_t i = 0; i < 4; ++i)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE h = table.cpu;
        h.ptr += inc * i;
        dev.CopySrv(h, src[i].ptr ? src[i] : g.null_srv);
      }
      RecList *list = dev.list();
      const D3D12_VIEWPORT vp{0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f};
      const D3D12_RECT sc{0, 0, LONG(w), LONG(h)};
      list->SetPipelineState(pso);
      list->SetGraphicsRootSignature(g.root);
      list->SetGraphicsRootConstantBufferView(0, cb.gpu);
      list->SetGraphicsRootDescriptorTable(1, table.gpu);
      list->OMSetRenderTargets(1, &out, FALSE, nullptr);
      list->RSSetViewports(1, &vp);
      list->RSSetScissorRects(1, &sc);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      list->DrawInstanced(3, 1, 0, 0);
    }
  } // namespace

  bool On()
  {
    return REXCVAR_GET(pdz_fx_ao_Tue01Dec) || REXCVAR_GET(pdz_fx_contact_shadows_Tue01Dec) || REXCVAR_GET(pdz_fx_ssr_Tue01Dec) ||
           REXCVAR_GET(pdz_fx_debug_Tue01Dec) != 0;
  }

  // (styles fix, Tue 1 Dec) the sign of view x against the screen's u in the lab's maths (pdz_fx_view_x_sign_Tue01Dec)
  static float ViewXSign() { return REXCVAR_GET(pdz_fx_view_x_sign_Tue01Dec) >= 0 ? 1.0f : -1.0f; }

  // (styles fix, Tue 1 Dec) The scene (Rare's G-buffer, 1216x640 guest) is the top-left corner of the depth surface
  // (1280x720): xy = scene size / depth-copy size, z = 1 when the pass target has the depth copy's layout.
  void SceneScale(float *out, bool depth_layout)
  {
    out[0] = g.dep.w && g.nrm.w ? std::min(1.0f, float(g.nrm.w) / float(g.dep.w)) : 1.0f;
    out[1] = g.dep.h && g.nrm.h ? std::min(1.0f, float(g.nrm.h) / float(g.dep.h)) : 1.0f;
    out[2] = depth_layout ? 1.0f : 0.0f;
    out[3] = ViewXSign();
  }

  D3D12_CPU_DESCRIPTOR_HANDLE SlotSrv(uint8_t /*fx_flags*/) { return LightPassSrv(); }

  uint8_t LightPassFlags()
  {
    return uint8_t((REXCVAR_GET(pdz_fx_ao_Tue01Dec) ? 1u : 0u) |
                   (REXCVAR_GET(pdz_fx_contact_shadows_Tue01Dec) ? 2u : 0u));
  }

  void BeforeAmbientDraw(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *ps_constants_be)
  {
    const uint8_t flags = LightPassFlags();
    const int32_t dbg = REXCVAR_GET(pdz_fx_debug_Tue01Dec);
    const bool want_src = flags || REXCVAR_GET(pdz_fx_ssr_Tue01Dec) || dbg != 0;
    if (!want_src || !Init(dev) || !ps_constants_be)
    {
      return;
    }
    HostTexture *n = Textures::Get().FindMirror(DecodeFetch(r.fetch_be));
    HostTexture *d = Textures::Get().FindMirror(DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes));
    if (!n || !d)
    {
      return;
    }
    static bool s_logged = false;
    if (!s_logged)
    {
      s_logged = true;
      const FetchDecoded f0 = DecodeFetch(r.fetch_be), f2 = DecodeFetch(r.fetch_be + 2 * shadow::dev::kFetchConstantBytes);
      REXLOG_INFO("pdz_fx: the sun / ambient draw's slot 0 (normals) {:08X} fmt {} {}x{} swizzle {:04o} signs {} endian {} host fmt {}; "
                  "slot 2 (depth) {:08X} fmt {} swizzle {:04o} host fmt {}",
                  f0.base_address, f0.format, f0.width, f0.height, f0.swizzle, f0.signs, f0.endian, uint32_t(n->resource_format),
                  f2.base_address, f2.format, f2.swizzle, uint32_t(d->resource_format));
    }
    for (int i = 0; i < 4; ++i)
    {
      g.c0[i] = LoadBeF(ps_constants_be + 4 * i);
      g.sun[i] = LoadBeF(ps_constants_be + 32 + 4 * i); // c[2]
    }
    dev.GpuMark(GpuPass::kFxLight);
    const bool ok = CopyMirror(dev, *d, g.dep, "pdz_fx depth") && CopyMirror(dev, *n, g.nrm, "pdz_fx normals");
    if (ok)
    {
      g.src_frame = dev.frame_index();
    }
    if (ok && flags)
    {
      const uint32_t w = g.dep.w, h = g.dep.h;
      ID3D12PipelineState *p1 = Pso(dev, g.ps_light, 1, DXGI_FORMAT_R8G8_UNORM);
      ID3D12PipelineState *p2 = Pso(dev, g.ps_blur, 2, DXGI_FORMAT_R8G8_UNORM);
      if (p1 && p2 && Make(dev, g.raw, DXGI_FORMAT_R8G8_UNORM, w, h, true, "pdz_fx light raw") &&
          Make(dev, g.lp, DXGI_FORMAT_R8G8_UNORM, w, h, true, "pdz_fx light"))
      {
        Constants c{};
        c.size[0] = float(w);
        c.size[1] = float(h);
        c.size[2] = 1.0f / float(w);
        c.size[3] = 1.0f / float(h);
        SceneScale(c.scn, true);
        std::memcpy(c.c0, g.c0, sizeof(c.c0));
        std::memcpy(c.sun, g.sun, sizeof(c.sun));
        c.ao[0] = float(REXCVAR_GET(pdz_fx_ao_radius_m_Tue01Dec)) * 100.0f;
        c.ao[1] = float(REXCVAR_GET(pdz_fx_ao_strength_Tue01Dec));
        c.ao[2] = (flags & 1u) ? 1.0f : 0.0f;
        c.cs[0] = float(REXCVAR_GET(pdz_fx_contact_shadows_m_Tue01Dec)) * 100.0f;
        c.cs[1] = (flags & 2u) ? 1.0f : 0.0f;
        c.cs[2] = 40.0f; // thickness (cm): a nearer surface more than this in front is not the occluder
        dev.Transition(g.dep.res, g.dep.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dev.Transition(g.nrm.res, g.nrm.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dev.Transition(g.raw.res, g.raw.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        dev.ListStateChanged();
        Pass(dev, p1, g.raw.rtv, w, h, c, g.dep.srv, g.nrm.srv, {}, {});
        dev.Transition(g.raw.res, g.raw.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        D3D12_CPU_DESCRIPTOR_HANDLE blur_in = g.raw.srv;
        dev.Transition(g.lp.res, g.lp.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Pass(dev, p2, g.lp.rtv, w, h, c, g.dep.srv, g.nrm.srv, blur_in, {});
        dev.Transition(g.lp.res, g.lp.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        g.lp_frame = dev.frame_index();
        ++g.win_light;
      }
    }
    dev.GpuMark(GpuPass::kOtherDraw);
    Surfaces::Get().ForgetBoundTargets(); // the ambient draw binds (and marks) its own targets
  }

  D3D12_CPU_DESCRIPTOR_HANDLE LightPassSrv()
  {
    NativeDevice *dev = NativeDevice::Existing();
    return dev && g.lp.res && g.lp_frame == dev->frame_index() ? g.lp.srv : D3D12_CPU_DESCRIPTOR_HANDLE{};
  }

  void AfterSceneCopy(NativeDevice &dev, HostSurface *target)
  {
    if (!On())
    {
      if (g.any)
      {
        ReleaseAll(dev);
      }
      return;
    }
    const int32_t dbg = REXCVAR_GET(pdz_fx_debug_Tue01Dec);
    if (REXCVAR_GET(pdz_fx_log_Tue01Dec) && ++g.win >= 600)
    {
      REXLOG_INFO("pdz_fx: 600 copies: light passes {}, post passes {} | c0 {:.4f} {:.4f} {:.7f} {:.3f}, sun dir {:.3f} {:.3f} {:.3f}",
                  g.win_light, g.win_post, g.c0[0], g.c0[1], g.c0[2], g.c0[3], g.sun[0], g.sun[1], g.sun[2]);
      g.win = g.win_light = g.win_post = 0;
    }
    const bool ssr = REXCVAR_GET(pdz_fx_ssr_Tue01Dec);
    if ((!ssr && dbg == 0) || !target || !target->resource || !target->view.ptr || target->depth || !Init(dev))
    {
      return;
    }
    const uint64_t frame = dev.frame_index();
    if (!g.dep.res || g.src_frame == ~0ull || frame - g.src_frame > 2)
    {
      return;
    }
    const uint32_t w = target->host_width, h = target->host_height;
    ID3D12PipelineState *pso = Pso(dev, g.ps_post, 3, target->view_format);
    if (!pso || !Make(dev, g.col, target->resource_format, w, h, false, "pdz_fx colour"))
    {
      return;
    }
    dev.GpuMark(GpuPass::kFxPost);
    Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.col.res, g.col.state, D3D12_RESOURCE_STATE_COPY_DEST);
    dev.list()->CopyResource(g.col.res, target->resource);
    dev.Transition(g.col.res, g.col.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.Transition(g.dep.res, g.dep.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev.Transition(g.nrm.res, g.nrm.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    const bool have_lp = g.lp.res && g.lp_frame == frame;
    if (have_lp)
    {
      dev.Transition(g.lp.res, g.lp.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Constants c{};
    c.size[0] = float(w);
    c.size[1] = float(h);
    c.size[2] = 1.0f / float(w);
    c.size[3] = 1.0f / float(h);
    SceneScale(c.scn, false);
    std::memcpy(c.c0, g.c0, sizeof(c.c0));
    std::memcpy(c.sun, g.sun, sizeof(c.sun));
    c.ssr[0] = float(REXCVAR_GET(pdz_fx_ssr_strength_Tue01Dec));
    c.ssr[1] = ssr ? 1.0f : 0.0f;
    c.ssr[2] = float(dbg);
    dev.ListStateChanged();
    Pass(dev, pso, target->view, w, h, c, g.dep.srv, g.nrm.srv, g.col.srv, have_lp ? g.lp.srv : g.null_srv);
    dev.GpuMark(GpuPass::kOtherDraw);
    Surfaces::Get().ForgetBoundTargets();
    ++g.win_post;
  }
} // namespace pdz::native::fx
