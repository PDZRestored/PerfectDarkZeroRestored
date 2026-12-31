// (Fri 4 Dec 2026, path tracing part 5) see native_dlss_Fri04Dec.h
#include "native_dlss_Fri04Dec.h"

#include <atomic>
#include <mutex>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#pragma comment(lib, "version.lib") // (Mon 7 Dec, part 4) the DLL's own file version, logged at start-up

#include <rex/cvar.h>
#include <rex/logging.h>

#include "native_device.h"
#include "native_pt_Wed02Dec.h"

#if defined(PDZ_HAVE_DLSS)
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_defs_dlssd.h>
#include <nvsdk_ngx_helpers_d3d.h>
#include <nvsdk_ngx_helpers_dlssd_d3d.h>
#include <nvsdk_ngx_params.h>
#include <nvsdk_ngx_params_dlssd.h>
#endif

REXCVAR_DEFINE_BOOL(pdz_pt_dlss_rr_Fri04Dec, true, "Graphics",
                    "Path tracing: NVIDIA DLSS Ray Reconstruction cleans up the traced picture in place of the game's own denoiser "
                    "(an NVIDIA RTX card and nvngx_dlssd.dll beside the game; otherwise the game's own denoiser is used). Only with "
                    "path tracing on")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_dlss_preset_Fri04Dec, 0, "Graphics",
                     "Path tracing: the Ray Reconstruction model (NVIDIA's presets): 0 = NVIDIA's default (the DLL picks; with "
                     "nvngx_dlssd.dll 310.x that is F), 4 = D (transformer), 5 = E (transformer, newer), 6 = F (RR2, the "
                     "second-generation transformer, the newest). Works at once")
    .range(0, 6)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_rr_preset_f_Sun13Dec, false, "Graphics",
                    "Path tracing (Sun 13 Dec evening, Part 4): ask Ray Reconstruction for Preset F by name (NVIDIA's RR2 model, "
                    "NVSDK_NGX_RayReconstruction_Hint_Render_Preset_F = 6) instead of model 0 (NVIDIA's default, which the DLL may "
                    "change after an update). Only when pdz_pt_dlss_preset_Fri04Dec is 0. Works at once (the feature is made again)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_dlss_ngx_log_Mon07Dec, false, "Testing",
                    "TESTING (Mon 7 Dec, part 4): NVIDIA's own Ray Reconstruction log at full detail into the game's log (what model "
                    "and preset the DLL really runs). Needs a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace pdz::native::dlss
{
#if defined(PDZ_HAVE_DLSS)
  namespace
  {
    // This project's own identifier (NGX asks for one; made for it, not issued by NVIDIA).
    constexpr char kProject[] = "6f0c2a5e-41d7-4c1b-9a3e-0d5b7e2f8c64";

    struct State
    {
      int tried = 0; // 0 not yet, 1 can, 2 cannot
      NVSDK_NGX_Parameter *params = nullptr;
      NVSDK_NGX_Handle *feature = nullptr;
      uint32_t in_w = 0, in_h = 0, out_w = 0, out_h = 0;
      int preset = -1;
      struct Old
      {
        NVSDK_NGX_Handle *h;
        uint64_t frame;
      };
      std::vector<Old> old;
      std::atomic<bool> failed{false};
    } g;

    struct Job
    {
      Inputs in;
      ID3D12DescriptorHeap *heaps[2];
      uint64_t frame;
      int preset;
    };
    Job g_jobs[8];
    uint32_t g_job = 0;
    // (Wed 9 Dec, safe exit) Close() and Run() never overlap; nothing is evaluated after Close()
    std::mutex g_ngx;
    bool g_closed = false;
    ID3D12Device *g_ngx_device = nullptr;

    void NVSDK_CONV NgxLog(const char *message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
    {
      static std::atomic<uint32_t> s_n{0};
      // (its own start-up listing is long; only what went wrong is kept; with pdz_pt_dlss_ngx_log_Mon07Dec all of it, to 400 lines)
      const bool all = REXCVAR_GET(pdz_pt_dlss_ngx_log_Mon07Dec);
      if (message && (all || std::strstr(message, "error") || std::strstr(message, "warn")) && s_n.fetch_add(1) < (all ? 400u : 40u))
      {
        std::string m(message);
        while (!m.empty() && (m.back() == '\n' || m.back() == '\r'))
        {
          m.pop_back();
        }
        REXLOG_INFO("pdz_dlss: {}", m);
      }
    }

    void Try(NativeDevice &dev)
    {
      g.tried = 2;
      wchar_t exe[MAX_PATH] = {};
      GetModuleFileNameW(nullptr, exe, MAX_PATH);
      const std::filesystem::path dir = std::filesystem::path(exe).parent_path();
      std::error_code ec;
      if (!std::filesystem::exists(dir / L"nvngx_dlssd.dll", ec))
      {
        REXLOG_INFO("pdz_dlss: nvngx_dlssd.dll is not beside the game: the game's own denoiser is used");
        return;
      }
      static std::wstring s_dir = dir.wstring(), s_data = (dir / L"logs").wstring();
      std::filesystem::create_directories(s_data, ec);
      static const wchar_t *s_paths[1] = {s_dir.c_str()};
      NVSDK_NGX_FeatureCommonInfo info{};
      info.PathListInfo.Path = s_paths;
      info.PathListInfo.Length = 1;
      info.LoggingInfo.LoggingCallback = NgxLog;
      info.LoggingInfo.MinimumLoggingLevel = REXCVAR_GET(pdz_pt_dlss_ngx_log_Mon07Dec) ? NVSDK_NGX_LOGGING_LEVEL_VERBOSE : NVSDK_NGX_LOGGING_LEVEL_ON;
      {
        // (Mon 7 Dec, part 4) which Ray Reconstruction DLL this is: its own file version
        const std::wstring dll = (dir / L"nvngx_dlssd.dll").wstring();
        DWORD h = 0;
        const DWORD n = GetFileVersionInfoSizeW(dll.c_str(), &h);
        std::vector<uint8_t> vi(n ? n : 1);
        VS_FIXEDFILEINFO *ffi = nullptr;
        UINT len = 0;
        if (n && GetFileVersionInfoW(dll.c_str(), 0, n, vi.data()) && VerQueryValueW(vi.data(), L"\\", reinterpret_cast<void **>(&ffi), &len) && ffi)
        {
          REXLOG_INFO("pdz_dlss: nvngx_dlssd.dll version {}.{}.{}.{}; model asked: {} (0 = NVIDIA's default)", HIWORD(ffi->dwFileVersionMS),
                      LOWORD(ffi->dwFileVersionMS), HIWORD(ffi->dwFileVersionLS), LOWORD(ffi->dwFileVersionLS), REXCVAR_GET(pdz_pt_dlss_preset_Fri04Dec));
        }
      }
      info.LoggingInfo.DisableOtherLoggingSinks = true;
      NVSDK_NGX_Result r = NVSDK_NGX_D3D12_Init_with_ProjectID(kProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", s_data.c_str(), dev.device(), &info);
      if (NVSDK_NGX_FAILED(r))
      {
        REXLOG_INFO("pdz_dlss: not available here ({:08X}): the game's own denoiser is used", uint32_t(r));
        return;
      }
      g_ngx_device = dev.device();
      r = NVSDK_NGX_D3D12_GetCapabilityParameters(&g.params);
      int can = 0, init = 0;
      if (NVSDK_NGX_SUCCEED(r) && g.params)
      {
        g.params->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &can);
        g.params->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_FeatureInitResult, &init);
      }
      REXLOG_INFO("pdz_dlss: Ray Reconstruction available {} (result {:08X}, feature {:08X})", can, uint32_t(r), uint32_t(init));
      if (can && g.params)
      {
        g.tried = 1;
      }
    }

    NVSDK_NGX_PerfQuality_Value QualityOf(const Inputs &in)
    {
      const float s = in.out_w ? float(in.in_w) / float(in.out_w) : 1.0f;
      return s > 0.9f ? NVSDK_NGX_PerfQuality_Value_DLAA : s > 0.62f ? NVSDK_NGX_PerfQuality_Value_MaxQuality
                                                      : s > 0.54f   ? NVSDK_NGX_PerfQuality_Value_Balanced
                                                      : s > 0.4f    ? NVSDK_NGX_PerfQuality_Value_MaxPerf
                                                                    : NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    }

    // On the thread that makes the D3D12 calls, in order with the draws.
    void Run(ID3D12GraphicsCommandList *list, const void *data)
    {
      uint32_t at = 0;
      std::memcpy(&at, data, 4);
      Job &j = g_jobs[at];
      const Inputs &in = j.in;
      std::lock_guard<std::mutex> ngx_hold(g_ngx);
      if (g_closed)
      {
        list->SetDescriptorHeaps(2, j.heaps);
        return;
      }
      for (size_t i = 0; i < g.old.size();)
      {
        if (j.frame - g.old[i].frame > 8)
        {
          NVSDK_NGX_D3D12_ReleaseFeature(g.old[i].h);
          g.old.erase(g.old.begin() + long(i));
        }
        else
        {
          ++i;
        }
      }
      bool made = false;
      if (!g.feature || g.in_w != in.in_w || g.in_h != in.in_h || g.out_w != in.out_w || g.out_h != in.out_h || g.preset != j.preset)
      {
        if (g.feature)
        {
          g.old.push_back({g.feature, j.frame});
          g.feature = nullptr;
        }
        g.in_w = in.in_w;
        g.in_h = in.in_h;
        g.out_w = in.out_w;
        g.out_h = in.out_h;
        g.preset = j.preset;
        for (const char *name : {NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Quality,
                                 NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced,
                                 NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Performance,
                                 NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraPerformance})
        {
          NVSDK_NGX_Parameter_SetUI(g.params, name, uint32_t(j.preset));
        }
        NVSDK_NGX_DLSSD_Create_Params cp{};
        cp.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
        cp.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
        cp.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
        cp.InWidth = in.in_w;
        cp.InHeight = in.in_h;
        cp.InTargetWidth = in.out_w;
        cp.InTargetHeight = in.out_h;
        cp.InPerfQualityValue = QualityOf(in);
        cp.InFeatureCreateFlags =
            NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
        const NVSDK_NGX_Result r = NGX_D3D12_CREATE_DLSSD_EXT(list, 1, 1, &g.feature, g.params, &cp);
        REXLOG_INFO("pdz_dlss: Ray Reconstruction {}x{} -> {}x{} (quality value {}, model {}): {:08X}", in.in_w, in.in_h, in.out_w, in.out_h,
                    int(cp.InPerfQualityValue), j.preset, uint32_t(r));
        if (NVSDK_NGX_FAILED(r) || !g.feature)
        {
          g.feature = nullptr;
          g.failed.store(true);
          list->SetDescriptorHeaps(2, j.heaps);
          return;
        }
        made = true;
      }
      NVSDK_NGX_D3D12_DLSSD_Eval_Params p{};
      p.pInColor = in.colour;
      p.pInOutput = in.output;
      p.pInDepth = in.depth;
      p.pInMotionVectors = in.motion;
      p.pInDiffuseAlbedo = in.diffuse_albedo;
      p.pInSpecularAlbedo = in.specular_albedo;
      p.pInNormals = in.normal_roughness;
      p.pInRoughness = in.normal_roughness;
      p.pInResponsivityMask = in.follow;
      p.pInColorBeforeTransparency = in.colour_before_transparency;
      if (in.reflection_motion)
      {
        p.pInMotionVectorsReflections = in.reflection_motion;
      }
      else
      {
        p.pInSpecularHitDistance = in.hit_distance;
        p.pInWorldToViewMatrix = const_cast<float *>(in.world_to_view);
        p.pInViewToClipMatrix = const_cast<float *>(in.view_to_clip);
      }
      p.InJitterOffsetX = in.jitter[0];
      p.InJitterOffsetY = in.jitter[1];
      p.InMVScaleX = p.InMVScaleY = 1.0f;
      p.InRenderSubrectDimensions.Width = in.in_w;
      p.InRenderSubrectDimensions.Height = in.in_h;
      p.InFrameTimeDeltaInMsec = in.frame_ms;
      p.InReset = in.reset || made ? 1 : 0;
      const NVSDK_NGX_Result r = NGX_D3D12_EVALUATE_DLSSD_EXT(list, g.feature, g.params, &p);
      if (NVSDK_NGX_FAILED(r))
      {
        if (!g.failed.exchange(true))
        {
          REXLOG_WARN("pdz_dlss: evaluation failed ({:08X}): the game's own denoiser from now on", uint32_t(r));
        }
      }
      list->SetDescriptorHeaps(2, j.heaps);
    }
  } // namespace

  bool SwitchedOn() { return REXCVAR_GET(pdz_pt_dlss_rr_Fri04Dec); }
  bool RrWanted(NativeDevice &dev)
  {
    if (!REXCVAR_GET(pdz_pt_dlss_rr_Fri04Dec) || !pt::FullOn() || g.failed.load(std::memory_order_relaxed))
    {
      return false;
    }
    if (g.tried == 0)
    {
      Try(dev);
    }
    return g.tried == 1;
  }

  bool Evaluate(NativeDevice &dev, const Inputs &in)
  {
    if (g.tried != 1 || !in.colour || !in.output)
    {
      return false;
    }
    const uint32_t at = g_job++ & 7u;
    g_jobs[at] = Job{in, {dev.srv_heap(), dev.sampler_heap()}, dev.frame_index(), REXCVAR_GET(pdz_pt_dlss_preset_Fri04Dec) == 0 && (pt::RrGunMotionOn() || REXCVAR_GET(pdz_pt_rr_preset_f_Sun13Dec)) ? 6 : REXCVAR_GET(pdz_pt_dlss_preset_Fri04Dec)}; // (Sun 6 Dec, GHOST: model F takes the follow mask)
    dev.list()->Call(&Run, &at, 4);
    dev.ListStateChanged();
    return true;
  }
  bool Failed() { return g.failed.load(std::memory_order_relaxed); }
  void Close()
  {
    std::lock_guard<std::mutex> ngx_hold(g_ngx);
    if (g_closed)
    {
      return;
    }
    g_closed = true;
    g.failed.store(true);
    if (g.tried != 1)
    {
      return;
    }
    for (const State::Old &o : g.old)
    {
      NVSDK_NGX_D3D12_ReleaseFeature(o.h);
    }
    g.old.clear();
    if (g.feature)
    {
      NVSDK_NGX_D3D12_ReleaseFeature(g.feature);
      g.feature = nullptr;
    }
    if (g.params)
    {
      NVSDK_NGX_D3D12_DestroyParameters(g.params);
      g.params = nullptr;
    }
    if (g_ngx_device)
    {
      NVSDK_NGX_D3D12_Shutdown1(g_ngx_device);
    }
  }
#else
  bool SwitchedOn() { return false; }
  bool RrWanted(NativeDevice &) { return false; }
  bool Evaluate(NativeDevice &, const Inputs &) { return false; }
  bool Failed() { return false; }
  void Close() {}
#endif
} // namespace pdz::native::dlss
