// (Sat 5 Dec 2026, path tracing part 5) see native_streamline_Sat05Dec.h
#include "native_streamline_Sat05Dec.h"
#include "../../../setup/settings_window.h" // SaveSettingLine (Sun 6 Dec)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/d3d12/d3d12_presenter.h>
#include <rex/ui/d3d12/present_hooks_Sat05Dec.h>

#include "../game_pace.h"
#include "native_device.h"
#include "pt_card_Tue22Dec.h" // (Wed 30 Dec) frame generation's default: on where the card can make the pictures
#include "native_pt_Wed02Dec.h"
#include "native_surfaces.h"

#if defined(PDZ_HAVE_STREAMLINE)
#include <sl.h>
#include <sl_dlss_g.h>
#include <sl_matrix_helpers.h>
// (sl_pcl.h's C++23 branch does not compile: it is read as C++20)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wbuiltin-macro-redefined"
#pragma push_macro("__cplusplus")
#undef __cplusplus
#define __cplusplus 202002L
#include <sl_pcl.h>
#include <sl_reflex.h>
#pragma pop_macro("__cplusplus")
#pragma clang diagnostic pop
#include <sl_security.h>
#endif

REXCVAR_DEFINE_BOOL(pdz_pt_reflex_Sat05Dec, true, "Graphics",
                    "Path tracing: NVIDIA Reflex, less delay between the controls and the picture (an NVIDIA card and NVIDIA's "
                    "Streamline files beside the game; needs a restart the first time). NVIDIA's own updater starts with it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_reflex_default_mode_Sat19Dec, true, "Graphics",
                    "Reflex stays on when path tracing is switched off in play (Delete / F4), so Rare's mode is paced as path tracing "
                    "is. Frame generation stays off in Rare's mode. Only where Reflex was loaded (path tracing on at the start). false "
                    "= Reflex goes off with path tracing")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_frame_gen_Sat05Dec, "default", "Graphics",
                      "Path tracing: NVIDIA DLSS Frame Generation: 0 = off, 1 to 3 = that many pictures made between two of the "
                      "game's own (an RTX 40 card or newer; 2 and 3 an RTX 50 card), auto = NVIDIA's Dynamic Multi Frame Generation: "
                      "as many as hold the game's own frame rate target (never above the display's refresh; an RTX 50 card and "
                      "driver 595.41 or newer). A choice the card or driver does not offer runs as 1. On needs a restart; off works at once. default (Wed 30 Dec, while the player never chose) = 1 "
                      "where the card can make the pictures (the settings window's own check), else 0")
    .allowed({"default", "0", "1", "2", "3", "auto"})
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_streamline_log_Sat05Dec, false, "Testing",
                    "Path tracing: every 10 seconds one log line with the frame rate, the pictures shown and Reflex's own delay figures")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_pt_frame_gen_view_Sat05Dec, false, "Testing",
                    "Path tracing: shows the picture without its HUD that frame generation works from (frame generation on)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native::streamline
{
  namespace
  {
    // pdz_pt_frame_gen_Sat05Dec: -1 = auto (Dynamic Multi Frame Generation), 0 = off, 1 to 3 = that many made up
    int GenSetting()
    {
      const std::string v = REXCVAR_GET(pdz_pt_frame_gen_Sat05Dec);
      if (v == "default")
      {
        return pdz::native::PathTracingCard().fg_ok ? 1 : 0; // (Wed 30 Dec) never chosen: on where the card can (asked once)
      }
      return v == "auto" ? -1 : v == "1" ? 1 : v == "2" ? 2 : v == "3" ? 3 : 0;
    }
  } // namespace

#if defined(PDZ_HAVE_STREAMLINE)
  namespace
  {
    constexpr char kProject[] = "6f0c2a5e-41d7-4c1b-9a3e-0d5b7e2f8c64"; // (native_dlss_Fri04Dec.cpp)
    constexpr uint32_t kRing = 5;
    constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    struct Calls
    {
      PFun_slInit *init = nullptr;
      PFun_slShutdown *shutdown = nullptr;
      PFun_slIsFeatureSupported *supported = nullptr;
      PFun_slSetTagForFrame *tag = nullptr;
      PFun_slSetConstants *constants = nullptr;
      PFun_slUpgradeInterface *upgrade = nullptr;
      PFun_slGetNativeInterface *native = nullptr;
      PFun_slGetFeatureFunction *function = nullptr;
      PFun_slGetNewFrameToken *token = nullptr;
      PFun_slSetD3DDevice *device = nullptr;
      PFun_slReflexSetOptions *reflex_options = nullptr;
      PFun_slReflexSleep *reflex_sleep = nullptr;
      PFun_slReflexGetState *reflex_state = nullptr;
      PFun_slPCLSetMarker *marker = nullptr;
      PFun_slDLSSGSetOptions *fg_options = nullptr;
      PFun_slDLSSGGetState *fg_state = nullptr;
    } c;

    struct Tex
    {
      ID3D12Resource *res = nullptr;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST;
      uint32_t w = 0, h = 0;
      DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
      D3D12_CPU_DESCRIPTOR_HANDLE srv{};
    };
    struct Slot
    {
      int64_t clock = 0;
      Tex plain, depth, motion;
      Scene scene;
      sl::Constants constants;
    };

    struct State
    {
      std::atomic<bool> ready{false}; // Streamline runs, Reflex is there
      std::shared_mutex open;         // held by every call from the game's thread; the shutdown takes it alone
      bool fg_loaded = false; // frame generation was asked for at the start and this PC can do it
      std::atomic<bool> fg_failed{false};
      ID3D12CommandQueue *queue_proxy = nullptr; // what Streamline makes the window's output with
      // the game's frame clock names a frame, Streamline counts them
      std::atomic<uint32_t> index{0};
      std::atomic<int64_t> clock[64] = {};
      std::atomic<uint32_t> of[64] = {};
      std::atomic<sl::FrameToken *> token[64] = {};
      int reflex_mode = -1;
      // frame generation, render thread
      Scene scene, last_scene;
      uint64_t scene_frame = ~0ull, picture_frame = ~0ull;
      Tex picture;
      uint32_t next = 0;
      int made = -1; // the slot being made (BeginPlain to EndPlain)
      // between the render thread and the presenting one
      std::mutex lock;
      Slot slots[kRing];
      // the presenting thread
      std::atomic<bool> fg_on{false};
      int fg_count = -99, clean = 0, most = 1, bad = 0; // fg_count: -1 = Dynamic Multi Frame Generation, -99 = not set yet
      int dyn = -1;           // (auto) Dynamic Multi Frame Generation: -1 not asked yet, 0 not here, 1 here
      bool most_read = false, told_less = false; // (Fri 1 Jan 2027) NVIDIA has said how many it can make; the one log line was written
      float fg_target = 0.0f; // (auto) the frame rate it holds
      int64_t shown_clock = 0;
      std::chrono::steady_clock::time_point shown_at{};
      uint32_t present_index = 0;
      uint64_t presents = 0, pictures = 0;
      int64_t log_at = 0;
      bool vsync_ok = false;
      // (testing) how the picture without its HUD fared
      std::atomic<uint32_t> n_copies{0}, n_frames{0}, n_handed{0}, n_bare{0}, n_view{0}, n_view_no{0};
      uint64_t copy_frame = ~0ull;
      std::atomic<uint32_t> n_game{0};
      std::atomic<int64_t> sleep_ns{0}, sleep_most_ns{0}, present_ns{0}, present_most_ns{0};
      int64_t present_from = 0;
    } g;

    const sl::ViewportHandle kView{0u};

    int64_t NowNs()
    {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void Log(sl::LogType type, const char *msg)
    {
      static std::atomic<uint32_t> s_n{0};
      if (type != sl::LogType::eInfo && msg && s_n.fetch_add(1) < 60)
      {
        std::string m(msg);
        while (!m.empty() && (m.back() == '\n' || m.back() == '\r'))
        {
          m.pop_back();
        }
        REXLOG_INFO("pdz_streamline: {}", m);
      }
    }

    template <class T> bool Get(HMODULE dll, const char *name, T *&f)
    {
      f = reinterpret_cast<T *>(GetProcAddress(dll, name));
      return f != nullptr;
    }
    template <class T> bool Feature(sl::Feature feature, const char *name, T *&f)
    {
      void *p = nullptr;
      const bool ok = c.function(feature, name, p) == sl::Result::eOk && p;
      f = ok ? reinterpret_cast<T *>(p) : nullptr;
      return ok;
    }

    // Streamline hands out a frame's token from a short ring, a new one for every other number asked for: one is asked for a
    // frame (FrameStart) and kept.
    sl::FrameToken *Token(uint32_t index)
    {
      sl::FrameToken *t = index ? g.token[index & 63].load(std::memory_order_acquire) : nullptr;
      return t && uint32_t(*t) == index ? t : nullptr;
    }
    void Mark(sl::PCLMarker m, uint32_t index)
    {
      if (index)
      {
        if (sl::FrameToken *t = Token(index))
        {
          c.marker(m, *t);
        }
      }
    }
    uint32_t IndexOf(int64_t clock)
    {
      for (uint32_t i = 0; clock && i < 64; ++i)
      {
        if (g.clock[i].load(std::memory_order_acquire) == clock)
        {
          return g.of[i].load(std::memory_order_relaxed);
        }
      }
      return 0;
    }

    std::filesystem::path GameFolder()
    {
      wchar_t exe[MAX_PATH] = {};
      GetModuleFileNameW(nullptr, exe, MAX_PATH);
      return std::filesystem::path(exe).parent_path();
    }

    bool Start(ID3D12Device *device)
    {
      const std::filesystem::path dir = GameFolder();
      static const std::wstring s_dir = dir.wstring();
      const std::wstring dll = (dir / L"sl.interposer.dll").wstring();
      if (!sl::security::verifyEmbeddedSignature(dll.c_str()))
      {
        REXLOG_WARN("pdz_streamline: sl.interposer.dll is not signed by NVIDIA: not loaded");
        return false;
      }
      HMODULE h = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
      if (!h || !Get(h, "slInit", c.init) || !Get(h, "slShutdown", c.shutdown) || !Get(h, "slIsFeatureSupported", c.supported) ||
          !Get(h, "slSetTagForFrame", c.tag) || !Get(h, "slSetConstants", c.constants) || !Get(h, "slUpgradeInterface", c.upgrade) ||
          !Get(h, "slGetNativeInterface", c.native) || !Get(h, "slGetFeatureFunction", c.function) ||
          !Get(h, "slGetNewFrameToken", c.token) || !Get(h, "slSetD3DDevice", c.device))
      {
        REXLOG_WARN("pdz_streamline: sl.interposer.dll could not be loaded");
        return false;
      }
      const bool fg = GenSetting() != 0;
      const sl::Feature features[2] = {sl::kFeatureReflex, sl::kFeatureDLSS_G};
      static const wchar_t *s_paths[1] = {s_dir.c_str()};
      sl::Preferences p{};
      p.logMessageCallback = Log;
      p.pathsToPlugins = s_paths;
      p.numPathsToPlugins = 1;
      p.featuresToLoad = features;
      p.numFeaturesToLoad = fg ? 2 : 1;
      p.engine = sl::EngineType::eCustom;
      p.engineVersion = "1.0";
      p.projectId = kProject;
      p.renderAPI = sl::RenderAPI::eD3D12;
      // (optional downloads neither asked for nor loaded)
      p.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
      sl::Result r = c.init(p, sl::kSDKVersion);
      if (r != sl::Result::eOk)
      {
        REXLOG_INFO("pdz_streamline: not available here (result {})", int(r));
        return false;
      }
      r = c.device(device);
      LUID luid = device->GetAdapterLuid();
      sl::AdapterInfo a{};
      a.deviceLUID = reinterpret_cast<uint8_t *>(&luid);
      a.deviceLUIDSizeInBytes = sizeof(luid);
      const sl::Result reflex = c.supported(sl::kFeatureReflex, a);
      const sl::Result gen = fg ? c.supported(sl::kFeatureDLSS_G, a) : sl::Result::eOk;
      const bool ok = r == sl::Result::eOk && reflex == sl::Result::eOk && Feature(sl::kFeatureReflex, "slReflexSetOptions", c.reflex_options) &&
                      Feature(sl::kFeatureReflex, "slReflexSleep", c.reflex_sleep) && Feature(sl::kFeatureReflex, "slReflexGetState", c.reflex_state) &&
                      Feature(sl::kFeaturePCL, "slPCLSetMarker", c.marker);
      g.fg_loaded = ok && fg && gen == sl::Result::eOk && Feature(sl::kFeatureDLSS_G, "slDLSSGSetOptions", c.fg_options) &&
                    Feature(sl::kFeatureDLSS_G, "slDLSSGGetState", c.fg_state);
      REXLOG_INFO("pdz_streamline: Reflex {} (result {}), frame generation {} (result {})", ok ? "ready" : "not available", int(reflex),
                  g.fg_loaded ? "ready" : fg ? "not available here" : "off (pdz_pt_frame_gen_Sat05Dec at the start)", int(gen));
      if (!ok)
      {
        c.shutdown();
      }
      else
      {
        // (Sun 6 Dec) a frame generation choice made in the game (F4) is written into settings\hardware.toml, so it
        // outlives a restart (F4's own save would rewrite the whole file). Registered after the start, so the start's
        // own settings never write.
        static bool s_saving = false;
        if (!s_saving)
        {
          s_saving = true;
          rex::cvar::RegisterChangeCallback("pdz_pt_frame_gen_Sat05Dec", [](std::string_view name, std::string_view value) {
            // (a change in the game only: not a settings load, not a test script)
            if (rex::cvar::GetFlagSource(name) != rex::cvar::Source::kRuntime || !rex::cvar::GetFlagByName("pdz_input_script").empty())
            {
              return;
            }
            const std::string v(value);
            pdz::settings_ui::SaveSettingLine("pdz_pt_frame_gen_Sat05Dec", "\"" + v + "\"");
            REXLOG_INFO("pdz_streamline: frame generation set to {} in the game: written to the settings file (a restart is needed to turn it on)", v);
          });
        }
      }
      return ok;
    }

    // The presenter's hooks (present_hooks_Sat05Dec.h)
    ID3D12CommandQueue *CreateQueue(ID3D12Device *device, const D3D12_COMMAND_QUEUE_DESC &desc)
    {
      if (!Start(device))
      {
        return nullptr;
      }
      ID3D12Device *proxy = device;
      device->AddRef(); // (Streamline's device keeps it)
      if (c.upgrade(reinterpret_cast<void **>(&proxy)) != sl::Result::eOk || proxy == device)
      {
        REXLOG_WARN("pdz_streamline: no device of its own: Reflex and frame generation stay off");
        g.fg_loaded = false;
        device->Release();
        return nullptr;
      }
      ID3D12CommandQueue *queue = nullptr, *real = nullptr;
      if (FAILED(proxy->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))) || !queue)
      {
        g.fg_loaded = false;
        return nullptr;
      }
      if (c.native(queue, reinterpret_cast<void **>(&real)) != sl::Result::eOk || !real)
      {
        queue->Release();
        g.fg_loaded = false;
        return nullptr;
      }
      g.queue_proxy = queue;
      g.ready = true;
      return real;
    }

    IDXGISwapChain1 *CreateSwapChain(IDXGIFactory2 *factory, ID3D12CommandQueue *, HWND window, const DXGI_SWAP_CHAIN_DESC1 &desc)
    {
      if (!g.ready)
      {
        return nullptr;
      }
      static IDXGIFactory2 *s_proxy = nullptr;
      if (!s_proxy)
      {
        IDXGIFactory2 *f = factory;
        factory->AddRef();
        if (c.upgrade(reinterpret_cast<void **>(&f)) != sl::Result::eOk || f == factory)
        {
          factory->Release();
          REXLOG_WARN("pdz_streamline: the window's output stays the game's own: frame generation stays off");
          g.fg_failed = true;
          return nullptr;
        }
        s_proxy = f;
      }
      IDXGISwapChain1 *chain = nullptr;
      const HRESULT hr = s_proxy->CreateSwapChainForHwnd(g.queue_proxy, window, &desc, nullptr, nullptr, &chain);
      if (FAILED(hr) || !chain)
      {
        REXLOG_WARN("pdz_streamline: the window's output could not be made ({:08X}): the game's own, no frame generation", uint32_t(hr));
        g.fg_failed = true;
        return nullptr;
      }
      REXLOG_INFO("pdz_streamline: the window's output goes through Streamline ({}x{}, frame generation {})", desc.Width, desc.Height,
                  g.fg_loaded ? "ready" : "not loaded");
      return chain;
    }

    // (auto) the frame rate Dynamic Multi Frame Generation holds: the game's own pacing target of this scene, never above the
    // display's refresh (0: NVIDIA's library takes the display's refresh)
    float DynamicTarget()
    {
      float target = float(pdz::pace::EffectiveHz());
      const float refresh = pdz::pace::VrrDisplayHz() > 0.0 ? float(pdz::pace::VrrDisplayHz()) : float(pdz::pace::RefreshHz());
      if (refresh > 0.0f && (target <= 0.0f || target > refresh))
      {
        target = refresh;
      }
      return target;
    }

    void SetGen(int count)
    {
      const float target = count < 0 ? DynamicTarget() : 0.0f;
      if (!g.fg_loaded || (count == g.fg_count && (count >= 0 || target == g.fg_target)))
      {
        return;
      }
      sl::DLSSGOptions o{};
      o.mode = count < 0 ? sl::DLSSGMode::eDynamic : count > 0 ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
      o.numFramesToGenerate = uint32_t(std::max(count, 1));
      o.dynamicTargetFrameRate = target;
      o.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;
      const sl::Result r = c.fg_options(kView, o);
      if (r != sl::Result::eOk)
      {
        if (!g.fg_failed.exchange(true))
        {
          REXLOG_WARN("pdz_streamline: frame generation could not be switched (result {}): off from now on", int(r));
        }
        g.fg_on = false;
        g.fg_count = 0;
        return;
      }
      if (count < 0 && (g.fg_count != count || target != g.fg_target))
      {
        REXLOG_INFO("pdz_streamline: frame generation auto (NVIDIA's Dynamic Multi Frame Generation), holding {:.0f} pictures a second", target);
      }
      g.fg_count = count;
      g.fg_target = target;
      g.fg_on = count != 0;
    }

    void SwapChainChanges()
    {
      g.shown_clock = 0;
      if (g.ready)
      {
        SetGen(0);
      }
    }
    void DeviceClosing()
    {
      std::unique_lock<std::shared_mutex> alone(g.open);
      if (g.ready)
      {
        g.ready = false;
        c.shutdown();
      }
    }
    bool OwnsLatency() { return g.fg_loaded && !g.fg_failed; }
    bool SpacesPresents() { return g.fg_on.load(std::memory_order_relaxed); }
    // At 60 frames a second on a 120 Hz screen each frame is presented twice: the second place belongs to the made picture.
    // (A menu or a stalled game still gets its repaints.)
    bool ShownAlready(int64_t clock)
    {
      return g.ready && FrameGenWanted() && clock && clock == g.shown_clock &&
             std::chrono::steady_clock::now() - g.shown_at < std::chrono::milliseconds(40);
    }

    Slot *Find(int64_t clock)
    {
      for (Slot &s : g.slots)
      {
        if (clock && s.clock == clock)
        {
          return &s;
        }
      }
      return nullptr;
    }

    ID3D12Resource *PlainPicture(int64_t clock)
    {
      if (!FrameGenWanted())
      {
        return nullptr;
      }
      std::lock_guard<std::mutex> hold(g.lock);
      Slot *s = Find(clock);
      return s ? s->plain.res : nullptr;
    }

    void BeforePresent(const rex::ui::d3d12::PresentInfo &info)
    {
      if (!g.ready)
      {
        return;
      }
      uint32_t index = IndexOf(info.clock_ns);
      if (!index)
      {
        index = g.index.load(std::memory_order_relaxed);
      }
      if (index != g.present_index)
      {
        Mark(sl::PCLMarker::eRenderSubmitEnd, index);
      }
      g.present_index = index;
      if (g.fg_loaded)
      {
        int count = 0; // a picture that isn't a new traced one (a menu, loading, the same frame again): nothing is made up
        std::lock_guard<std::mutex> hold(g.lock);
        Slot *s = info.plain && info.clock_ns != g.shown_clock ? Find(info.clock_ns) : nullptr;
        sl::FrameToken *t = s && index ? Token(index) : nullptr;
        if (t && FrameGenWanted())
        {
          sl::Resource depth(sl::ResourceType::eTex2d, s->depth.res, kRead), motion(sl::ResourceType::eTex2d, s->motion.res, kRead),
              plain(sl::ResourceType::eTex2d, info.plain, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
          const sl::Extent in{0, 0, s->scene.w, s->scene.h};
          const sl::Extent on{uint32_t(std::max(info.y, 0)), uint32_t(std::max(info.x, 0)), info.width, info.height};
          const bool whole = info.width == info.back_width && info.height == info.back_height;
          const sl::ResourceTag tags[4] = {{&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &in},
                                           {&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &in},
                                           {&plain, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, &on},
                                           {nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle::eValidUntilPresent, &on}};
          if (c.constants(s->constants, *t, kView) == sl::Result::eOk && c.tag(*t, kView, tags, whole ? 3 : 4, nullptr) == sl::Result::eOk)
          {
            const int want = GenSetting();
            if (want < 0 && g.dyn < 0)
            {
              // (auto) asked once: does this card and driver have Dynamic Multi Frame Generation? (no switching of our own)
              sl::DLSSGState st{};
              g.dyn = c.fg_state(kView, st, nullptr) == sl::Result::eOk && st.bIsDynamicMFGSupported == sl::Boolean::eTrue ? 1 : 0;
              REXLOG_INFO("pdz_streamline: frame generation auto: NVIDIA's Dynamic Multi Frame Generation {} (up to {} made up a picture)",
                          g.dyn ? "is here" : "is NOT available on this card or driver: 2x is used instead (one picture made up between two)",
                          st.numFramesToGenerateMax);
            }
            // (Fri 1 Jan 2027, 2.0.3) a choice this card or driver does not offer becomes 2x, never off: auto without Dynamic Multi
            // Frame Generation, 3x or 4x where NVIDIA makes fewer (g.most is 1 until NVIDIA has answered, so the first pictures run 2x).
            count = want < 0 ? (g.dyn > 0 ? -1 : 1) : want <= g.most ? want : 1;
            if (want > g.most && g.most_read && !g.told_less)
            {
              g.told_less = true;
              REXLOG_INFO("pdz_streamline: frame generation {}x was chosen, this card and driver make up to {} between two pictures: 2x is used instead",
                          want + 1, g.most);
            }
          }
          g.n_handed.fetch_add(count != 0 ? 1u : 0u, std::memory_order_relaxed);
        }
        // off at once, on again only after a quarter of a second without such a picture: it never flips to and fro
        g.n_bare.fetch_add(count == 0 && g.fg_on.load(std::memory_order_relaxed) ? 1u : 0u, std::memory_order_relaxed);
        g.clean = count != 0 ? g.clean + 1 : 0;
        SetGen(count != 0 && (g.fg_count == 0 || g.fg_count == -99) && g.clean < 15 ? 0 : count);
        g.shown_clock = info.clock_ns;
        g.shown_at = std::chrono::steady_clock::now();
      }
      Mark(sl::PCLMarker::ePresentStart, index);
      g.present_from = NowNs();
    }

    void LogTimes(double seconds)
    {
      static sl::ReflexState s; // (large)
      double total = 0.0, queue = 0.0, gpu = 0.0;
      uint32_t n = 0;
      if (c.reflex_state(s) == sl::Result::eOk && s.latencyReportAvailable)
      {
        for (const sl::ReflexReport &r : s.frameReport)
        {
          if (r.frameID && r.simStartTime && r.gpuRenderEndTime > r.simStartTime)
          {
            total += double(r.gpuRenderEndTime - r.simStartTime);
            gpu += double(r.gpuActiveRenderTimeUs);
            queue += r.osRenderQueueStartTime && r.gpuRenderStartTime > r.osRenderQueueStartTime ? double(r.gpuRenderStartTime - r.osRenderQueueStartTime) : 0.0;
            ++n;
          }
        }
      }
      const double ms = n ? 0.001 / double(n) : 0.0;
      REXLOG_INFO("pdz_streamline: {:.1f} frames/s, {:.1f} pictures/s; frame start to picture finished {:.1f} ms, waiting for the graphics "
                  "card {:.1f} ms, drawing {:.1f} ms ({} frames); Reflex {}, frame generation {}, vsync allowed with it {}",
                  double(g.presents) / seconds, double(g.pictures) / seconds, total * ms, queue * ms, gpu * ms, n, g.reflex_mode > 0 ? "on" : "off",
                  g.fg_count == -1 ? std::string("auto") : std::to_string(std::max(g.fg_count, 0)), g.vsync_ok);
      {
        const uint32_t games = g.n_game.exchange(0);
        REXLOG_INFO("pdz_streamline: the game's own frames {:.1f} a second; Reflex's wait at a frame's start {:.2f} ms a frame (longest {:.1f}); "
                    "the present call {:.2f} ms each (longest {:.1f})",
                    double(games) / seconds, double(g.sleep_ns.exchange(0)) * 1e-6 / double(std::max(games, 1u)),
                    double(g.sleep_most_ns.exchange(0)) * 1e-6, double(g.present_ns.exchange(0)) * 1e-6 / double(std::max<uint64_t>(g.presents, 1)),
                    double(g.present_most_ns.exchange(0)) * 1e-6);
      }
      if (g.fg_loaded)
      {
        REXLOG_INFO("pdz_streamline: the picture without its HUD: taken in {} frames ({} copies), handed over with {} of the game's frames; "
                    "{} frames came without one while frame generation was on (it goes off for them); test view shown {} not shown {}",
                    g.n_frames.exchange(0), g.n_copies.exchange(0), g.n_handed.exchange(0), g.n_bare.exchange(0), g.n_view.exchange(0),
                    g.n_view_no.exchange(0));
      }
    }

    void AfterPresent(const rex::ui::d3d12::PresentInfo &)
    {
      if (!g.ready)
      {
        return;
      }
      Mark(sl::PCLMarker::ePresentEnd, g.present_index);
      if (g.present_from)
      {
        const int64_t took = NowNs() - g.present_from;
        g.present_ns.fetch_add(took, std::memory_order_relaxed);
        if (took > g.present_most_ns.load(std::memory_order_relaxed))
        {
          g.present_most_ns.store(took, std::memory_order_relaxed);
        }
      }
      ++g.presents;
      if (g.fg_loaded && g.fg_count != 0 && g.fg_count != -99)
      {
        sl::DLSSGState s{};
        if (c.fg_state(kView, s, nullptr) == sl::Result::eOk)
        {
          g.pictures += s.numFramesActuallyPresented;
          g.vsync_ok = s.bIsVsyncSupportAvailable == sl::Boolean::eTrue;
          g.most = std::max<int>(int(s.numFramesToGenerateMax), 1);
          g.most_read = true;
          g.bad = s.status != sl::DLSSGStatus::eOk ? g.bad + 1 : 0; // (one bad frame can be a window being moved)
          if (g.bad >= 120 && !g.fg_failed.exchange(true))
          {
            REXLOG_WARN("pdz_streamline: frame generation reports a problem (status {}): off from now on", uint32_t(s.status));
          }
        }
      }
      else
      {
        ++g.pictures;
      }
      const int64_t now = NowNs();
      if (!g.log_at)
      {
        g.log_at = now;
      }
      if (now - g.log_at >= 10'000'000'000ll)
      {
        if (REXCVAR_GET(pdz_pt_streamline_log_Sat05Dec))
        {
          LogTimes(double(now - g.log_at) * 1e-9);
        }
        g.log_at = now;
        g.presents = g.pictures = 0;
      }
    }

    const rex::ui::d3d12::PresentHooks kHooks = {CreateQueue,    CreateSwapChain, SwapChainChanges, DeviceClosing, OwnsLatency,
                                                 ShownAlready,   SpacesPresents, PlainPicture,    BeforePresent,    AfterPresent};

    void Free(NativeDevice &dev, Tex &t)
    {
      if (t.res)
      {
        dev.ReleaseLater(t.res);
      }
      if (t.srv.ptr)
      {
        dev.FreeStagingSrv(t.srv);
      }
      t = Tex{};
    }
    bool Make(NativeDevice &dev, Tex &t, DXGI_FORMAT format, uint32_t w, uint32_t h, bool uav, bool view, const char *name)
    {
      if (t.res && t.w == w && t.h == h && t.format == format)
      {
        return true;
      }
      Free(dev, t);
      D3D12_RESOURCE_DESC d{};
      d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      d.Width = w;
      d.Height = h;
      d.DepthOrArraySize = 1;
      d.MipLevels = 1;
      d.Format = format;
      d.SampleDesc.Count = 1;
      d.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
      t.res = dev.CreateTexture(d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, name);
      if (!t.res)
      {
        return false;
      }
      t.state = D3D12_RESOURCE_STATE_COPY_DEST;
      t.w = w;
      t.h = h;
      t.format = format;
      if (view)
      {
        t.srv = dev.AllocStagingSrv();
        if (!t.srv.ptr)
        {
          return false;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : format;
        v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        v.Texture2D.MipLevels = 1;
        dev.device()->CreateShaderResourceView(t.res, &v, t.srv);
      }
      return true;
    }

    sl::float4x4 Matrix(const float m[16])
    {
      sl::float4x4 o;
      for (uint32_t r = 0; r < 4; ++r)
      {
        o.setRow(r, sl::float4(m[4 * r], m[4 * r + 1], m[4 * r + 2], m[4 * r + 3]));
      }
      return o;
    }

    void Fill(sl::Constants &k, const Scene &s, const Scene &last)
    {
      const float *v = s.world_to_view, *l = last.world_to_view, *p = s.view_to_clip;
      k = sl::Constants{};
      k.cameraViewToClip = Matrix(p);
      sl::matrixFullInvert(k.clipToCameraView, k.cameraViewToClip);
      // this view to the last one, through the two eyes' difference (small numbers)
      float from[16] = {}, eye[3] = {}, eye0[3] = {};
      for (int a = 0; a < 3; ++a)
      {
        for (int r = 0; r < 3; ++r)
        {
          eye[a] -= v[12 + r] * v[4 * a + r];
          eye0[a] -= l[12 + r] * l[4 * a + r];
        }
      }
      for (int a = 0; a < 3; ++a)
      {
        for (int b = 0; b < 3; ++b)
        {
          for (int m = 0; m < 3; ++m)
          {
            from[4 * a + b] += v[4 * m + a] * l[4 * m + b];
          }
          from[12 + b] += (eye[a] - eye0[a]) * l[4 * a + b];
        }
      }
      from[15] = 1.0f;
      sl::float4x4 m;
      sl::matrixMul(m, k.clipToCameraView, Matrix(from));
      sl::matrixMul(k.clipToPrevClip, m, Matrix(last.view_to_clip));
      sl::matrixFullInvert(k.prevClipToClip, k.clipToPrevClip);
      k.jitterOffset = sl::float2(s.jitter[0], s.jitter[1]);
      k.mvecScale = sl::float2(1.0f / float(s.w), 1.0f / float(s.h)); // (the motion is in the traced picture's pixels)
      k.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
      k.cameraPos = sl::float3(eye[0], eye[1], eye[2]);
      k.cameraRight = sl::float3(v[0], v[4], v[8]);
      k.cameraUp = sl::float3(v[1], v[5], v[9]);
      k.cameraFwd = sl::float3(-v[2], -v[6], -v[10]); // (the view looks along -z)
      // depth 1 and 0: clip.z = z p10 + p14, clip.w = z p11
      k.cameraNear = std::fabs(p[14] / (p[11] - p[10]));
      k.cameraFar = std::fabs(p[10]) > 1e-9f ? std::fabs(p[14] / p[10]) : 1.0e7f;
      k.cameraFOV = 2.0f * std::atan(1.0f / std::fabs(p[5]));
      k.cameraAspectRatio = std::fabs(p[5] / p[0]);
      k.motionVectorsInvalidValue = 0.0f;
      k.depthInverted = sl::Boolean::eTrue;
      k.cameraMotionIncluded = sl::Boolean::eTrue;
      k.motionVectors3D = sl::Boolean::eFalse;
      k.reset = s.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    }
  } // namespace

  void Install()
  {
    if (!pt::FullOn() || (!REXCVAR_GET(pdz_pt_reflex_Sat05Dec) && GenSetting() == 0))
    {
      return;
    }
    const std::filesystem::path dir = GameFolder();
    std::error_code ec;
    for (const wchar_t *name : {L"sl.interposer.dll", L"sl.common.dll", L"sl.reflex.dll", L"sl.pcl.dll"})
    {
      if (!std::filesystem::exists(dir / name, ec))
      {
        REXLOG_INFO("pdz_streamline: NVIDIA's Streamline files are not beside the game: no Reflex, no frame generation");
        return;
      }
    }
    rex::ui::d3d12::SetPresentHooks(&kHooks);
  }

  void Close() { DeviceClosing(); }

  void FrameStart()
  {
    std::shared_lock<std::shared_mutex> hold(g.open);
    if (!g.ready)
    {
      return;
    }
    // (Sat 19 Dec, round 6) in Rare's mode too: the player's settings switched path tracing on at the start, or Reflex is not loaded
    const bool pt_now = pt::FullOn();
    const int mode = (pt_now || REXCVAR_GET(pdz_reflex_default_mode_Sat19Dec)) && (REXCVAR_GET(pdz_pt_reflex_Sat05Dec) || FrameGenWanted()) ? 1 : 0; // (frame generation needs Reflex)
    if (static int s_pt = -1; s_pt != int(pt_now))
    {
      if (s_pt >= 0)
      {
        REXLOG_INFO("pdz_streamline: path tracing switched {}: Reflex {}", pt_now ? "on" : "off (Rare's mode)", mode ? "on" : "off");
      }
      s_pt = int(pt_now);
    }
    if (mode != g.reflex_mode)
    {
      sl::ReflexOptions o{};
      o.mode = mode ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eOff;
      const sl::Result r = c.reflex_options(o);
      REXLOG_INFO("pdz_streamline: Reflex {} (result {})", mode ? "on" : "off", int(r));
      g.reflex_mode = mode;
    }
    const uint32_t index = g.index.load(std::memory_order_relaxed) + 1;
    sl::FrameToken *t = nullptr;
    if (c.token(t, &index) == sl::Result::eOk && t)
    {
      const int64_t from = NowNs();
      c.reflex_sleep(*t);
      const int64_t took = NowNs() - from;
      g.n_game.fetch_add(1, std::memory_order_relaxed);
      g.sleep_ns.fetch_add(took, std::memory_order_relaxed);
      if (took > g.sleep_most_ns.load(std::memory_order_relaxed))
      {
        g.sleep_most_ns.store(took, std::memory_order_relaxed);
      }
      g.token[index & 63].store(t, std::memory_order_release);
      g.index.store(index, std::memory_order_relaxed);
      c.marker(sl::PCLMarker::eSimulationStart, *t);
    }
  }

  void FrameClock(int64_t clock_ns)
  {
    if (!g.ready)
    {
      return;
    }
    const uint32_t index = g.index.load(std::memory_order_relaxed);
    g.of[index & 63].store(index, std::memory_order_relaxed);
    g.clock[index & 63].store(clock_ns, std::memory_order_release);
  }

  void GameDone(int64_t clock_ns)
  {
    std::shared_lock<std::shared_mutex> hold(g.open);
    if (!g.ready)
    {
      return;
    }
    const uint32_t index = IndexOf(clock_ns);
    Mark(sl::PCLMarker::eSimulationEnd, index);
    Mark(sl::PCLMarker::eRenderSubmitStart, index);
  }

  bool FrameGenWanted() { return g.fg_loaded && !g.fg_failed.load(std::memory_order_relaxed) && GenSetting() != 0; }

  void NoteScene(NativeDevice &dev, const Scene &scene)
  {
    if (FrameGenWanted())
    {
      const bool gap = g.scene_frame == ~0ull || dev.frame_index() - g.scene_frame != 1;
      g.scene = scene;
      g.scene.reset = scene.reset || gap;
      g.scene_frame = dev.frame_index();
    }
  }

  void NotePicture(NativeDevice &dev, HostSurface *target)
  {
    if (!FrameGenWanted())
    {
      if (g.picture.res)
      {
        Free(dev, g.picture);
      }
      return;
    }
    if (g.scene_frame != dev.frame_index() || !target || !target->resource || target->depth ||
        !Make(dev, g.picture, target->resource_format, target->host_width, target->host_height, false, true, "pdz_streamline picture without HUD"))
    {
      return;
    }
    Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.picture.res, g.picture.state, D3D12_RESOURCE_STATE_COPY_DEST);
    dev.list()->CopyResource(g.picture.res, target->resource);
    dev.Transition(g.picture.res, g.picture.state, kRead);
    Surfaces::Get().Transition(*target, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Surfaces::Get().ForgetBoundTargets();
    g.n_copies.fetch_add(1, std::memory_order_relaxed);
    if (g.copy_frame != dev.frame_index())
    {
      g.copy_frame = dev.frame_index();
      g.n_frames.fetch_add(1, std::memory_order_relaxed);
    }
    g.picture_frame = dev.frame_index();
  }

  bool ShowPlain(NativeDevice &dev, uint32_t w, uint32_t h, D3D12_CPU_DESCRIPTOR_HANDLE &src)
  {
    if (!REXCVAR_GET(pdz_pt_frame_gen_view_Sat05Dec))
    {
      return false;
    }
    if (!FrameGenWanted() || g.picture_frame != dev.frame_index() || g.picture.w != w || g.picture.h != h)
    {
      g.n_view_no.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    g.n_view.fetch_add(1, std::memory_order_relaxed);
    src = g.picture.srv;
    return true;
  }

  bool BeginPlain(NativeDevice &dev, uint32_t src_w, uint32_t src_h, uint32_t out_w, uint32_t out_h, Plain &plain)
  {
    g.made = -1;
    const uint64_t frame = dev.frame_index();
    if (!FrameGenWanted() || g.picture_frame != frame || g.scene_frame != frame)
    {
      return false;
    }
    if (g.picture.w != src_w || g.picture.h != src_h)
    {
      static bool s_said = false;
      if (!s_said)
      {
        s_said = true;
        REXLOG_WARN("pdz_streamline: the picture without its HUD is {}x{}, the finished one {}x{}: no frame generation", g.picture.w, g.picture.h, src_w, src_h);
      }
      return false;
    }
    const int at = int(g.next++ % kRing);
    Slot &s = g.slots[at];
    {
      std::lock_guard<std::mutex> hold(g.lock);
      s.clock = 0;
    }
    const D3D12_RESOURCE_DESC dd = g.scene.depth->GetDesc(), md = g.scene.motion->GetDesc();
    if (!Make(dev, s.plain, rex::ui::d3d12::D3D12Presenter::kGuestOutputFormat, out_w, out_h, true, false, "pdz_streamline output without HUD") ||
        !Make(dev, s.depth, dd.Format, uint32_t(dd.Width), dd.Height, false, false, "pdz_streamline depth") ||
        !Make(dev, s.motion, md.Format, uint32_t(md.Width), md.Height, false, false, "pdz_streamline motion"))
    {
      return false;
    }
    D3D12_RESOURCE_STATES ds = kRead, ms = kRead;
    dev.Transition(g.scene.depth, ds, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(g.scene.motion, ms, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dev.Transition(s.depth.res, s.depth.state, D3D12_RESOURCE_STATE_COPY_DEST);
    dev.Transition(s.motion.res, s.motion.state, D3D12_RESOURCE_STATE_COPY_DEST);
    dev.list()->CopyResource(s.depth.res, g.scene.depth);
    dev.list()->CopyResource(s.motion.res, g.scene.motion);
    dev.Transition(g.scene.depth, ds, kRead);
    dev.Transition(g.scene.motion, ms, kRead);
    dev.Transition(s.depth.res, s.depth.state, kRead);
    dev.Transition(s.motion.res, s.motion.state, kRead);
    dev.Transition(s.plain.res, s.plain.state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    plain.output = s.plain.res;
    plain.src = g.picture.srv;
    g.made = at;
    return true;
  }

  void EndPlain(NativeDevice &dev, int64_t clock_ns, bool ok)
  {
    if (g.made < 0)
    {
      return;
    }
    Slot &s = g.slots[g.made];
    g.made = -1;
    dev.Transition(s.plain.res, s.plain.state, rex::ui::d3d12::D3D12Presenter::kGuestOutputInternalState);
    std::lock_guard<std::mutex> hold(g.lock);
    s.scene = g.scene;
    Fill(s.constants, g.scene, g.scene.reset ? g.scene : g.last_scene);
    g.last_scene = g.scene;
    s.clock = ok ? clock_ns : 0;
  }
#else
  void Install() {}
  void Close() {}
  void FrameStart() {}
  void FrameClock(int64_t) {}
  void GameDone(int64_t) {}
  bool FrameGenWanted() { return false; }
  void NoteScene(NativeDevice &, const Scene &) {}
  void NotePicture(NativeDevice &, HostSurface *) {}
  bool ShowPlain(NativeDevice &, uint32_t, uint32_t, D3D12_CPU_DESCRIPTOR_HANDLE &) { return false; }
  bool BeginPlain(NativeDevice &, uint32_t, uint32_t, uint32_t, uint32_t, Plain &) { return false; }
  void EndPlain(NativeDevice &, int64_t, bool) {}
#endif
} // namespace pdz::native::streamline
