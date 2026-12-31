// Native renderer (stage 1): the D3D12 device layer (native_device.h). The device and the direct queue are
// the SDK's (rex::ui::d3d12::D3D12Provider reached through the runtime's graphics system); everything else
// (frames in flight, fences, upload memory, descriptor heaps, deferred release) is ours.
//
// Thread model: every method is called from inside the D3D hooks with RenderMutex() held (native.h). The game
// hands its D3D device between threads (main thread at boot and around loads, a frontend render thread, the
// in-game render thread), so the hooks are not always on one thread; the mutex makes every use of our command
// list and resources serial. The SDK's presenter and the Xenia plugin submit to the same queue from other
// threads; D3D12 queues are thread-safe, and our fences only track our own submissions.
#include "native_device.h"
#include "native_safe_exit_Wed09Dec.h" // (Wed 9 Dec) safe exit

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/ui/d3d12/d3d12_provider.h>
#include <rex/ui/d3d12/d3d12_util.h>

#include "native.h"
#include "native_async_upload.h"
#include "native_watchdog.h"
#include "../frame_timing.h"
#include <rex/ui/flags.h> // d3d12_debug

// AMD garbage hunt (pink squares in the bloom on AMD cards, 0.9.2): debug switch. Every texture, mip
// level, array slice and colour target the native renderer creates is filled with bright magenta before the game's
// data goes in (PoisonFill below; the texture upload, the resolve mirror views, the colour surfaces and the resolve
// mirrors call it), so anything sampled that was never written shows magenta on every GPU instead of whatever the
// memory held (zero on most NVIDIA allocations, old pictures on AMD).
REXCVAR_DEFINE_BOOL(pdz_debug_poison_new_resources, false, "Render",
                    "Debug (off): fill every new native-renderer texture, mip, array slice and colour target with "
                    "bright magenta before the game writes it, so anything sampled before it is written shows magenta "
                    "(the AMD garbage hunt)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_debug_gpu_breadcrumbs_Fri04Dec, false, "Debug",
                    "After a GPU hang the log says which step of the frame the GPU was in (D3D12's breadcrumbs). Read when the game starts");
REXCVAR_DEFINE_BOOL(pdz_debug_gpu_validation, false, "Render",
                    "Debug (off, very slow): the D3D12 debug layer with GPU-based validation (uninitialised "
                    "descriptors, resource states, out-of-range reads checked on the GPU); use with --d3d12_debug=true "
                    "so the messages are logged")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_native_upload_shrink, true, "Render",
                    "Native renderer: a frame slot's upload buffer that grew for a burst (level load, video) goes back "
                    "down once the slot's frames used under a quarter of it for 600 frames (about 30 s at 60 Hz): it "
                    "is replaced at BeginFrame by the initial 64 MB, or the smallest doubling of it that holds twice "
                    "that window's largest frame (REVIEW2.md M1). Off = a grown buffer is kept for the session.");
REXCVAR_DEFINE_INT32(pdz_native_sampler_region_limit, 0, "Render",
                     "Native renderer test aid: use only the first N descriptors of the persistent sampler region "
                     "(1504) for the content-cached sampler tables, so a short run fills it and exercises "
                     "pdz_native_sampler_evict (one level holds about 600: Datacore, log 173). 0 = the whole region.");
REXCVAR_DEFINE_BOOL(pdz_native_gpu_passes, false, "Render",
                    "Native renderer measurement (performance pass): a GPU timestamp at each pass boundary of the frame "
                    "(new render targets, a clear, a resolve, the present chain), the time to the next boundary "
                    "charged to that pass's kind (shadow-map draws / clears / resolves, main-scene draws, other "
                    "targets, other clears / resolves, present). Logs a 'pdz_native: gpu passes' line every 120 "
                    "frames: GPU ms per frame and passes per frame of each kind. Off = no extra timestamps.");
REXCVAR_DEFINE_BOOL(pdz_pt_pass_log_Fri25Dec, true, "Render",
                    "Path tracing, log only (Fri 25 Dec, the speed fault): while path tracing is on, the GPU time of each "
                    "pass of the frame is measured (the same timestamps as pdz_native_gpu_passes). The log gets one "
                    "'pdz_pt_pass_log' line every 10 s (frames, ms a frame, the longest frame, GPU ms a frame by pass) "
                    "and one line for each run of frames over 30 ms, with the pass that grew against the frames before "
                    "it. No line per frame. Off = no extra timestamps, no lines")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

extern std::string g_last_passes; // native_fx_rt_Tue01Dec.cpp
namespace pdz::native::pt
{
  bool FullOn(); // native_pt_Wed02Dec.cpp
}
namespace pdz::native
{
  namespace
  {
    std::atomic<bool> g_want_gpu_ms{false};
    std::atomic<float> g_last_gpu_ms{0.0f};
    // (Fri 25 Dec, pdz_pt_pass_log_Fri25Dec) the pass timestamps are wanted: by the measuring switch, or by the log while path tracing is on
    bool PassLogOn() { return REXCVAR_GET(pdz_pt_pass_log_Fri25Dec) && pt::FullOn(); }
    bool PassesWanted() { return REXCVAR_GET(pdz_native_gpu_passes) || PassLogOn(); }
  } // namespace
  void WantGpuMs(bool on) { g_want_gpu_ms.store(on, std::memory_order_relaxed); }
  float LastGpuMs() { return g_last_gpu_ms.load(std::memory_order_relaxed); }

  struct NativeDevice::Impl
  {
    static constexpr uint32_t kFrames = 3;
    // Shader-visible heaps: a ring each, shared by the frames in flight (a frame may use more than a third when the
    // others use less). The heap is one full root-signature table larger than the ring so a compact table that
    // starts near the end still has its whole declared range (128 SRVs = kSrvTableSize / 32 samplers) inside the heap.
    static constexpr uint32_t kSrvRingSize = 3 * 65536;   // 196,608 (log 023/028: 21,845 per frame ran out)
    static constexpr uint32_t kSrvHeapSize = kSrvRingSize + 128;
    static constexpr uint32_t kSamplerHeapSize = 2048;     // the D3D12 limit for a shader-visible sampler heap
    // Sampler heap: [0, ring) per-frame ring, [ring, ring + persistent) content-cached tables shared by all frames,
    // then one table of padding.
    static constexpr uint32_t kSamplerRingSize = 512;
    static constexpr uint32_t kSamplerPersistentSize = kSamplerHeapSize - kSamplerRingSize - 32;
    // The persistent region's free ranges (offsets into the region, sorted by start, adjacent ranges merged), first
    // fit. Until a table is freed this is one range [high, size): the bump allocation the region always had. The
    // draw path's sampler-table cache frees the tables it evicts (pdz_native_sampler_evict, native_draw.cpp).
    struct SamplerRange
    {
      uint32_t start = 0, count = 0;
    };
    std::vector<SamplerRange> sampler_free{SamplerRange{0, kSamplerPersistentSize}};
    uint32_t sampler_persistent_live = 0;    // descriptors in allocated tables
    uint32_t sampler_persistent_high = 0;    // highest offset ever allocated (the old bump index)
    uint64_t sampler_persistent_refused = 0; // allocations that found no free range (the caller uses the ring)
    uint32_t sampler_bad_frees = 0;
    bool sampler_persistent_full_logged = false;
    static constexpr uint32_t kStagingHeapSize = 16384;
    static constexpr uint32_t kRtvHeapSize = 512;
    static constexpr uint32_t kDsvHeapSize = 256;
    static constexpr uint64_t kUploadInitialBytes = 64ull << 20;
    // pdz_native_upload_shrink: frames of one slot (every third frame) per shrink decision.
    static constexpr uint32_t kShrinkWindowFrames = 600;

    struct Frame
    {
      ID3D12CommandAllocator *allocator = nullptr;
      uint64_t fence_value = 0; // the value signalled when this slot's last submission completes
      ID3D12Resource *upload = nullptr;
      uint8_t *upload_cpu = nullptr;
      uint64_t upload_size = 0;
      uint64_t upload_offset = 0;
      // Upload use of the open frame in buffers a growth replaced (the frame's use = carry + upload_offset), and the
      // shrink window: the slot's largest frame and its frame count since the last decision.
      uint64_t upload_carry = 0;
      uint64_t window_peak = 0;
      uint32_t window_frames = 0;
    };
    Frame frames[kFrames];
    uint32_t slot = 0;
    // Memory log counters (GetMemoryStats).
    uint64_t upload_grows = 0, upload_shrinks = 0;
    uint64_t upload_frame_peak = 0; // since the last GetMemoryStats
    uint32_t shrink_logged = 0;

    ID3D12Fence *fence = nullptr;
    HANDLE fence_event = nullptr;
    uint64_t next_fence_value = 1;

    // pdz_frame_timing (frame_timing.h "native gpu ms"): GPU timestamps around each command list of a frame (BeginFrame
    // and Flush open one, Flush and EndFrame close one), resolved into a readback buffer and summed when the frame's
    // slot comes round again (its fence has passed by then). Made at the first frame with the timing on. A frame
    // measures at most kTimestampLists lists (each de-rez / auto-diff readback Flush splits a frame).
    static constexpr uint32_t kTimestampLists = 8;
    ID3D12QueryHeap *ts_heap = nullptr;
    ID3D12Resource *ts_readback = nullptr;
    uint64_t ts_frequency = 0;
    bool ts_failed = false;
    bool ts_open = false;            // a begin timestamp is in the open list
    uint32_t ts_lists[kFrames] = {}; // lists of the slot's current frame closed with timestamps

    bool EnsureTimestamps(ID3D12Device *device, ID3D12CommandQueue *queue)
    {
      if (ts_heap)
      {
        return true;
      }
      if (ts_failed)
      {
        return false;
      }
      ts_failed = true;
      if (FAILED(queue->GetTimestampFrequency(&ts_frequency)) || !ts_frequency)
      {
        REXLOG_WARN("pdz_native: the direct queue has no GPU timestamp frequency: no native gpu ms (pdz_frame_timing)");
        return false;
      }
      D3D12_QUERY_HEAP_DESC heap_desc{};
      heap_desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
      heap_desc.Count = kFrames * kTimestampLists * 2;
      if (FAILED(device->CreateQueryHeap(&heap_desc, IID_PPV_ARGS(&ts_heap))))
      {
        ts_heap = nullptr;
        REXLOG_WARN("pdz_native: no GPU timestamp query heap: no native gpu ms (pdz_frame_timing)");
        return false;
      }
      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = D3D12_HEAP_TYPE_READBACK;
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      desc.Width = uint64_t(heap_desc.Count) * sizeof(uint64_t);
      desc.Height = 1;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.SampleDesc.Count = 1;
      desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&ts_readback))))
      {
        ts_readback = nullptr;
        ts_heap->Release();
        ts_heap = nullptr;
        REXLOG_WARN("pdz_native: no GPU timestamp readback buffer: no native gpu ms (pdz_frame_timing)");
        return false;
      }
      ts_failed = false;
      REXLOG_INFO("pdz_native: GPU timestamps around the native command lists for pdz_frame_timing ({} Hz)",
                  ts_frequency);
      return true;
    }

    // After the list was (re)opened.
    void TimestampBegin(RecList *list)
    {
      ts_open = false;
      if (!ts_heap || ts_lists[slot] >= kTimestampLists)
      {
        return;
      }
      list->EndQuery(ts_heap, D3D12_QUERY_TYPE_TIMESTAMP, (slot * kTimestampLists + ts_lists[slot]) * 2);
      ts_open = true;
    }

    // Before the list is closed.
    void TimestampEnd(RecList *list)
    {
      if (!ts_open)
      {
        return;
      }
      ts_open = false;
      const uint32_t index = (slot * kTimestampLists + ts_lists[slot]) * 2;
      list->EndQuery(ts_heap, D3D12_QUERY_TYPE_TIMESTAMP, index + 1);
      list->ResolveQueryData(ts_heap, D3D12_QUERY_TYPE_TIMESTAMP, index, 2, ts_readback, uint64_t(index) * 8);
      ++ts_lists[slot];
    }

    // BeginFrame, after the slot's fence wait: the GPU time of the slot's previous frame (the sum over its lists).
    void TimestampCollect()
    {
      const uint32_t lists = ts_lists[slot];
      ts_lists[slot] = 0;
      if (!lists || !ts_readback)
      {
        return;
      }
      const size_t first = size_t(slot) * kTimestampLists * 2;
      D3D12_RANGE range{first * sizeof(uint64_t), (first + size_t(lists) * 2) * sizeof(uint64_t)};
      void *mapped = nullptr;
      if (FAILED(ts_readback->Map(0, &range, &mapped)) || !mapped)
      {
        return;
      }
      const uint64_t *t = static_cast<const uint64_t *>(mapped) + first;
      uint64_t ticks = 0;
      for (uint32_t i = 0; i < lists; ++i)
      {
        ticks += t[2 * i + 1] > t[2 * i] ? t[2 * i + 1] - t[2 * i] : 0;
      }
      D3D12_RANGE none{0, 0};
      ts_readback->Unmap(0, &none);
      g_last_gpu_ms.store(float(double(ticks) * 1000.0 / double(ts_frequency)), std::memory_order_relaxed);
      pdz::timing::AddNativeGpuUs(uint64_t(double(ticks) * 1000000.0 / double(ts_frequency)));
    }

    // pdz_native_gpu_passes: per-slot marks (a timestamp and the kind of the pass it starts); a list's close writes
    // an end mark, so no interval crosses lists. Resolved into the readback at each list close, summed at the slot's
    // next BeginFrame (after its fence).
    static constexpr uint32_t kPassMarks = 4096;
    static constexpr uint8_t kPassEnd = 0xFF;
    static constexpr uint32_t kPassKinds = uint32_t(GpuPass::kCount);
    ID3D12QueryHeap *pass_heap = nullptr;
    ID3D12Resource *pass_readback = nullptr;
    uint64_t pass_frequency = 0;
    bool pass_failed = false;
    uint32_t pass_count[kFrames] = {};      // marks written in the slot's current frame
    uint32_t pass_list_first[kFrames] = {}; // the open list's first mark
    uint8_t pass_kind[kFrames][kPassMarks] = {};
    uint64_t pass_overflow = 0;
    // Window totals (kWindow collected frames).
    double pass_ms[kPassKinds] = {};
    uint64_t pass_marks[kPassKinds] = {};
    uint32_t pass_frames = 0;

    bool EnsurePasses(ID3D12Device *device, ID3D12CommandQueue *queue)
    {
      if (pass_heap)
      {
        return true;
      }
      if (pass_failed)
      {
        return false;
      }
      pass_failed = true;
      if (FAILED(queue->GetTimestampFrequency(&pass_frequency)) || !pass_frequency)
      {
        return false;
      }
      D3D12_QUERY_HEAP_DESC heap_desc{};
      heap_desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
      heap_desc.Count = kFrames * kPassMarks;
      if (FAILED(device->CreateQueryHeap(&heap_desc, IID_PPV_ARGS(&pass_heap))))
      {
        pass_heap = nullptr;
        return false;
      }
      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = D3D12_HEAP_TYPE_READBACK;
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      desc.Width = uint64_t(heap_desc.Count) * sizeof(uint64_t);
      desc.Height = 1;
      desc.DepthOrArraySize = 1;
      desc.MipLevels = 1;
      desc.SampleDesc.Count = 1;
      desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&pass_readback))))
      {
        pass_readback = nullptr;
        pass_heap->Release();
        pass_heap = nullptr;
        return false;
      }
      pass_failed = false;
      REXLOG_INFO("pdz_native: GPU pass timestamps on (pdz_native_gpu_passes, {} Hz)", pass_frequency);
      return true;
    }

    void PassMark(RecList *list, uint8_t kind)
    {
      uint32_t &n = pass_count[slot];
      if (n >= kPassMarks - 1) // keep one for the list's end mark
      {
        ++pass_overflow;
        return;
      }
      list->EndQuery(pass_heap, D3D12_QUERY_TYPE_TIMESTAMP, slot * kPassMarks + n);
      pass_kind[slot][n++] = kind;
    }

    // After the list was (re)opened: the list's first pass is "other targets" until a bind says otherwise.
    void PassListBegin(RecList *list)
    {
      pass_list_first[slot] = pass_count[slot];
      if (pass_heap)
      {
        PassMark(list, uint8_t(GpuPass::kOtherDraw));
      }
    }

    // Before the list is closed.
    void PassListEnd(RecList *list)
    {
      if (!pass_heap)
      {
        return;
      }
      uint32_t &n = pass_count[slot];
      const uint32_t first = pass_list_first[slot];
      if (n <= first || n >= kPassMarks)
      {
        return;
      }
      list->EndQuery(pass_heap, D3D12_QUERY_TYPE_TIMESTAMP, slot * kPassMarks + n);
      pass_kind[slot][n++] = kPassEnd;
      list->ResolveQueryData(pass_heap, D3D12_QUERY_TYPE_TIMESTAMP, slot * kPassMarks + first, n - first,
                             pass_readback, uint64_t(slot * kPassMarks + first) * 8);
      pass_list_first[slot] = n;
    }

    static const char *PassName(uint32_t kind)
    {
      static const char *const kNames[kPassKinds] = {"shadow draws", "shadow clears", "shadow resolves",
                                                     "main draws",   "main clears",   "main resolves",
                                                     "other draws",  "other clears",  "other resolves",
                                                     "present",
                                                     "manga copy",   "manga style",   "manga sharpen",
                                                     "fx light",     "fx post",       "fx rt build",   "fx rt trace",
                                                     "pt full trace", "pt full denoise", "pt full reflections",
                                                     "pt mirror",    "pt refl filter", "pt glass",      "pt water",
                                                     "pt rr guides", "pt rr",          "pt composite",  "pt inset",
                                                     "pt rtxdi tiles", "pt rx initial", "pt rx temporal", "pt rx spatial", "pt rx shade",
                                                     "pt sharc",       "pt nee cache",
                                                     "pt expose",      "pt prep"};
      return kind < kPassKinds ? kNames[kind] : "?";
    }

    // (Fri 25 Dec, the finish job, item 1d: pdz_pt_pass_log_Fri25Dec) THE SPEED FAULT'S LOG. A frame's time is the time from its
    // BeginFrame to the next one (kept by frame number until its GPU times have come back, three frames later). Every 10 s one
    // line: the frames, their mean and longest time, and the GPU time a frame of each pass. A run of frames over 30 ms gets one
    // line when it ends: the GPU time a frame of the run against the frames before it, and the passes that grew. At most 6 run
    // lines in 10 s (the rest are counted in the 10 s line). Nothing is written per frame
    std::chrono::steady_clock::time_point wall_last{};
    bool wall_have = false;
    float wall_ms[16] = {};
    struct PassLog
    {
      std::chrono::steady_clock::time_point from{};
      bool started = false, base_have = false;
      double sum[kPassKinds] = {}, base[kPassKinds] = {}, run_sum[kPassKinds] = {};
      double wall_sum = 0.0, wall_most = 0.0, base_wall = 0.0, run_wall_sum = 0.0, run_wall_most = 0.0;
      uint32_t frames = 0, over30 = 0, run = 0, run_lines = 0, runs_held = 0;
    } plog;

    void PassLogRunEnd()
    {
      PassLog &p = plog;
      if (p.run_lines < 6 && p.base_have)
      {
        ++p.run_lines;
        double total = 0.0, total_base = 0.0;
        uint32_t top[3] = {kPassKinds, kPassKinds, kPassKinds};
        double grew[3] = {0.0, 0.0, 0.0};
        for (uint32_t k = 0; k < kPassKinds; ++k)
        {
          const double now = p.run_sum[k] / p.run, d = now - p.base[k];
          total += now;
          total_base += p.base[k];
          for (uint32_t s = 0; s < 3; ++s)
          {
            if (d > grew[s])
            {
              for (uint32_t m = 2; m > s; --m)
              {
                grew[m] = grew[m - 1];
                top[m] = top[m - 1];
              }
              grew[s] = d;
              top[s] = k;
              break;
            }
          }
        }
        std::string what;
        for (uint32_t s = 0; s < 3 && top[s] < kPassKinds && grew[s] >= 0.5; ++s)
        {
          what += fmt::format("{}{} +{:.1f} ms ({:.1f} against {:.1f})", s ? ", " : "", PassName(top[s]), grew[s],
                              p.run_sum[top[s]] / p.run, p.base[top[s]]);
        }
        const double wall = p.run_wall_sum / p.run;
        if (what.empty() || total - total_base < 0.4 * (wall - p.base_wall))
        {
          what += fmt::format("{}the GPU passes explain {:.1f} ms of the {:.1f} ms the frames grew by: the rest went outside them (the game's "
                              "own work, a wait, or something else on the PC)",
                              what.empty() ? "no pass grew by half a millisecond; " : "; ", std::max(total - total_base, 0.0), wall - p.base_wall);
        }
        REXLOG_INFO("pdz_pt_pass_log: {} frame(s) in a row over 30 ms (mean {:.1f} ms, longest {:.1f}; the frames before: {:.1f} ms). GPU work a "
                    "frame {:.1f} ms against {:.1f} before. Grew: {}",
                    p.run, wall, p.run_wall_most, p.base_wall, total, total_base, what);
      }
      else
      {
        ++p.runs_held;
      }
      p.run = 0;
      p.run_wall_sum = p.run_wall_most = 0.0;
      std::fill(std::begin(p.run_sum), std::end(p.run_sum), 0.0);
    }

    void PassLogFrame(const double *fm, double wall)
    {
      PassLog &p = plog;
      const auto now = std::chrono::steady_clock::now();
      if (!p.started)
      {
        p.started = true;
        p.from = now;
      }
      const bool slow = wall > 30.0;
      if (slow)
      {
        ++p.over30;
        ++p.run;
        p.run_wall_sum += wall;
        p.run_wall_most = std::max(p.run_wall_most, wall);
        for (uint32_t k = 0; k < kPassKinds; ++k)
        {
          p.run_sum[k] += fm[k];
        }
      }
      if (p.run && (!slow || p.run >= 240))
      {
        PassLogRunEnd();
      }
      if (!slow)
      {
        // the frames a run is compared with: a mean over about the last second of frames that were not slow
        for (uint32_t k = 0; k < kPassKinds; ++k)
        {
          p.base[k] = p.base_have ? p.base[k] + (fm[k] - p.base[k]) / 48.0 : fm[k];
        }
        p.base_wall = p.base_have ? p.base_wall + (wall - p.base_wall) / 48.0 : wall;
        p.base_have = true;
      }
      for (uint32_t k = 0; k < kPassKinds; ++k)
      {
        p.sum[k] += fm[k];
      }
      ++p.frames;
      p.wall_sum += wall;
      p.wall_most = std::max(p.wall_most, wall);
      const double seconds = std::chrono::duration<double>(now - p.from).count();
      if (seconds < 10.0)
      {
        return;
      }
      uint32_t order[kPassKinds];
      double total = 0.0;
      for (uint32_t k = 0; k < kPassKinds; ++k)
      {
        order[k] = k;
        total += p.sum[k];
      }
      std::sort(std::begin(order), std::end(order), [&](uint32_t a, uint32_t b) { return p.sum[a] > p.sum[b]; });
      std::string parts;
      for (uint32_t k : order)
      {
        if (p.sum[k] / p.frames >= 0.05)
        {
          parts += fmt::format("{}{} {:.2f}", parts.empty() ? "" : ", ", PassName(k), p.sum[k] / p.frames);
        }
      }
      REXLOG_INFO("pdz_pt_pass_log: last {:.0f} s: {} frames, {:.1f} ms a frame ({:.1f} a second), longest {:.1f} ms, {} over 30 ms ({} run(s) "
                  "of them not given a line) | GPU ms a frame: total {:.2f} | {}",
                  seconds, p.frames, p.wall_sum / p.frames, double(p.frames) / seconds, p.wall_most, p.over30, p.runs_held, total / p.frames,
                  parts);
      p.from = now;
      p.frames = p.over30 = p.run_lines = p.runs_held = 0;
      p.wall_sum = p.wall_most = 0.0;
      std::fill(std::begin(p.sum), std::end(p.sum), 0.0);
    }

    // BeginFrame, after the slot's fence wait. wall: that frame's own time (ms; under 0 = not known)
    void PassCollect(double wall, bool log_on)
    {
      const uint32_t n = pass_count[slot];
      pass_count[slot] = 0;
      pass_list_first[slot] = 0;
      if (!n || !pass_readback)
      {
        return;
      }
      const size_t first = size_t(slot) * kPassMarks;
      D3D12_RANGE range{first * sizeof(uint64_t), (first + n) * sizeof(uint64_t)};
      void *mapped = nullptr;
      if (FAILED(pass_readback->Map(0, &range, &mapped)) || !mapped)
      {
        return;
      }
      const uint64_t *t = static_cast<const uint64_t *>(mapped) + first;
      const double ms_per_tick = 1000.0 / double(pass_frequency);
      double frame_ms[kPassKinds] = {};
      for (uint32_t i = 0; i + 1 < n; ++i)
      {
        const uint8_t kind = pass_kind[slot][i];
        if (kind == kPassEnd || kind >= kPassKinds)
        {
          continue;
        }
        const double ms = t[i + 1] > t[i] ? double(t[i + 1] - t[i]) * ms_per_tick : 0.0;
        pass_ms[kind] += ms;
        frame_ms[kind] += ms;
        ++pass_marks[kind];
      }
      D3D12_RANGE none{0, 0};
      pass_readback->Unmap(0, &none);
      if (log_on && wall >= 0.0)
      {
        PassLogFrame(frame_ms, wall);
      }
      if (!REXCVAR_GET(pdz_native_gpu_passes))
      {
        // (the measuring switch's own line is not asked for: its window does not run)
        std::fill(std::begin(pass_ms), std::end(pass_ms), 0.0);
        std::fill(std::begin(pass_marks), std::end(pass_marks), 0);
        pass_frames = 0;
        return;
      }
      if (++pass_frames < 120)
      {
        return;
      }
      double total = 0.0;
      std::string parts;
      for (uint32_t k = 0; k < kPassKinds; ++k)
      {
        total += pass_ms[k];
        parts += fmt::format("{}{} {:.3f} ({:.1f})", k ? ", " : "", PassName(k), pass_ms[k] / pass_frames,
                             double(pass_marks[k]) / pass_frames);
      }
      REXLOG_INFO("pdz_native: gpu passes ({} frames): total {:.3f} ms/frame | ms/frame (passes/frame): {} | marks "
                  "dropped {}",
                  pass_frames, total / pass_frames, parts, pass_overflow);
      std::fill(std::begin(pass_ms), std::end(pass_ms), 0.0);
      std::fill(std::begin(pass_marks), std::end(pass_marks), 0);
      pass_frames = 0;
    }

    // Descriptor rings: positions are monotonic (index = position % size). frame_start[slot] = the ring position
    // when that slot's frame began; a frame may allocate up to the start of the oldest frame still in flight.
    struct Ring
    {
      const char *name = "";
      uint32_t size = 0;
      uint64_t head = 0;
      uint64_t frame_start[kFrames] = {};
      uint64_t used_this_frame = 0, peak_frame = 0;
      uint64_t failures = 0;
      uint64_t warned_frame = ~uint64_t(0);
      uint32_t warnings = 0;
    };
    Ring srv_ring, sampler_ring;
    bool upload_grow_logged = false;

    // The oldest ring position still owned by a frame in flight other than the current one.
    uint64_t RingTail(const Ring &ring, uint32_t current, uint64_t completed) const
    {
      uint64_t tail = ring.frame_start[current];
      for (uint32_t s = 0; s < kFrames; ++s)
      {
        if (s != current && frames[s].fence_value > completed)
        {
          tail = std::min(tail, ring.frame_start[s]);
        }
      }
      return tail;
    }

    // Returns the ring index of `count` contiguous entries, or ~0u when the ring is full (logged once per frame).
    uint32_t RingAlloc(Ring &ring, uint32_t count, uint64_t frame_index)
    {
      uint64_t pos = ring.head;
      if ((pos % ring.size) + count > ring.size)
      {
        pos += ring.size - (pos % ring.size); // no wrap inside one table
      }
      uint64_t limit = RingTail(ring, slot, 0) + ring.size; // assume nothing completed (cheap, conservative)
      if (pos + count > limit)
      {
        limit = RingTail(ring, slot, fence->GetCompletedValue()) + ring.size;
      }
      if (pos + count > limit)
      {
        ++ring.failures;
        pdz::timing::CountEvent(pdz::timing::Event::kDescriptorFull); // pdz_frame_timing_spike_ms
        if (ring.warned_frame != frame_index && ring.warnings < 50)
        {
          ring.warned_frame = frame_index;
          ++ring.warnings;
          REXLOG_WARN("pdz_native: {} descriptor ring full in frame {} ({} requested, {} used this frame, ring {}); "
                      "the draw is skipped",
                      ring.name, frame_index, count, ring.used_this_frame, ring.size);
        }
        return ~0u;
      }
      ring.used_this_frame += (pos + count) - ring.head;
      ring.peak_frame = std::max(ring.peak_frame, ring.used_this_frame);
      ring.head = pos + count;
      return uint32_t(pos % ring.size);
    }

    // Persistent non-shader-visible descriptors: a bump index plus a free list of returned slots. A full heap
    // refuses the allocation (ptr == 0, counted, logged a few times) instead of handing out slot 0 again: slot 0
    // belongs to a live surface (usually the first colour target), and a second view written over it would send
    // that surface's draws into another resource (REVIEW2.md C3).
    struct FreeListHeap
    {
      ID3D12DescriptorHeap *heap = nullptr;
      uint32_t size = 0, next = 0, descriptor_size = 0;
      uint32_t live = 0;
      std::vector<uint32_t> free_list;
      D3D12_CPU_DESCRIPTOR_HANDLE start{};
      uint64_t failures = 0;
      uint32_t warnings = 0;
      uint32_t bad_frees = 0;

      D3D12_CPU_DESCRIPTOR_HANDLE Alloc(const char *name)
      {
        uint32_t index;
        if (!free_list.empty())
        {
          index = free_list.back();
          free_list.pop_back();
        }
        else if (next < size)
        {
          index = next++;
        }
        else
        {
          ++failures;
          if (warnings < 8)
          {
            ++warnings;
            REXLOG_ERROR("pdz_native: {} descriptor heap exhausted ({} entries, {} live); allocation refused "
                         "(#{}; the surface / texture is skipped)",
                         name, size, live, failures);
          }
          return D3D12_CPU_DESCRIPTOR_HANDLE{};
        }
        ++live;
        D3D12_CPU_DESCRIPTOR_HANDLE h = start;
        h.ptr += SIZE_T(index) * descriptor_size;
        return h;
      }
      void Free(D3D12_CPU_DESCRIPTOR_HANDLE h, const char *name)
      {
        if (!heap || !h.ptr || h.ptr < start.ptr)
        {
          return; // ptr == 0: a refused allocation
        }
        const uint32_t index = uint32_t((h.ptr - start.ptr) / descriptor_size);
        if (index >= next || live == 0)
        {
          if (bad_frees++ < 4)
          {
            REXLOG_ERROR("pdz_native: {} descriptor free of an unallocated slot {} ignored", name, index);
          }
          return;
        }
        free_list.push_back(index);
        --live;
      }
    };
    FreeListHeap staging, rtv, dsv;
    // pdz_native_record_workers 2: RTV / DSV slots freed since the last drain (FreeRtv / FreeDsv).
    std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> held_rtv, held_dsv;

    std::vector<std::pair<uint64_t, IUnknown *>> pending_releases; // fence value to wait for, object
  };

  namespace
  {
    NativeDevice *g_device = nullptr;
    bool g_device_tried = false;

    void SetName(ID3D12Object *object, const char *name)
    {
      if (object && name)
      {
        wchar_t wide[128];
        size_t i = 0;
        for (; name[i] && i < 127; ++i)
        {
          wide[i] = wchar_t(name[i]);
        }
        wide[i] = 0;
        object->SetName(wide);
      }
    }

    bool CreateHeap(ID3D12Device *device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t count, bool shader_visible,
                    ID3D12DescriptorHeap **out, const char *name)
    {
      D3D12_DESCRIPTOR_HEAP_DESC desc{};
      desc.Type = type;
      desc.NumDescriptors = count;
      desc.Flags = shader_visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
      if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(out))))
      {
        REXLOG_ERROR("pdz_native: CreateDescriptorHeap({}, {}) failed", name, count);
        return false;
      }
      SetName(*out, name);
      return true;
    }
  } // namespace

  NativeDevice *NativeDevice::Get()
  {
    if (!g_device_tried)
    {
      g_device_tried = true;
      NativeDevice *d = new NativeDevice();
      if (d->Init())
      {
        g_device = d;
      }
      else
      {
        REXLOG_ERROR("pdz_native: no D3D12 device; the native renderer stays off for this session");
        delete d;
      }
    }
    return g_device;
  }

  NativeDevice *NativeDevice::Existing() { return g_device; }

  bool NativeDevice::Init()
  {
    // The SDK's device: the Xenia GPU plugin's graphics system owns the provider (and the presenter the
    // window paints from). gpu_plugin = "" (no emulation) means no provider: stage 1 needs the plugin.
    rex::Runtime *runtime = rex::Runtime::instance();
    rex::system::IGraphicsSystem *graphics = runtime ? runtime->graphics_system() : nullptr;
    rex::ui::GraphicsProvider *generic = graphics ? graphics->provider() : nullptr;
    if (!generic)
    {
      REXLOG_ERROR("pdz_native: the runtime has no graphics provider (gpu_plugin not loaded?)");
      return false;
    }
    // No RTTI in this build: the backend is decided the way the plugin decides it (plugin_main.cpp: "any" or
    // "d3d12" -> D3D12 when compiled in), so graphics_backend == "vulkan" is the only non-D3D12 case.
    const std::string backend = rex::cvar::GetFlagByName("graphics_backend");
    if (backend == "vulkan" || !rex::ui::d3d12::D3D12Provider::IsD3D12APIAvailable())
    {
      REXLOG_ERROR("pdz_native: graphics backend '{}' is not D3D12", backend);
      return false;
    }
    provider_ = static_cast<rex::ui::d3d12::D3D12Provider *>(generic);
    device_ = provider_->GetDevice();
    queue_ = provider_->GetDirectQueue();
    if (!device_ || !queue_)
    {
      REXLOG_ERROR("pdz_native: the D3D12 provider has no device/queue");
      return false;
    }
    srv_size_ = provider_->GetViewDescriptorSize();
    sampler_size_ = provider_->GetSamplerDescriptorSize();
    rtv_size_ = provider_->GetRTVDescriptorSize();
    dsv_size_ = provider_->GetDSVDescriptorSize();

    impl_ = new Impl();
    Impl &im = *impl_;

    if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&im.fence))))
    {
      REXLOG_ERROR("pdz_native: CreateFence failed");
      return false;
    }
    SetName(im.fence, "pdz_native fence");
    im.fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!im.fence_event)
    {
      return false;
    }

    for (uint32_t i = 0; i < Impl::kFrames; ++i)
    {
      Impl::Frame &f = im.frames[i];
      if (FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.allocator))))
      {
        REXLOG_ERROR("pdz_native: CreateCommandAllocator failed");
        return false;
      }
      SetName(f.allocator, "pdz_native allocator");
      f.upload = CreateBuffer(Impl::kUploadInitialBytes, D3D12_HEAP_TYPE_UPLOAD,
                              D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, "pdz_native upload");
      if (!f.upload)
      {
        return false;
      }
      f.upload_size = Impl::kUploadInitialBytes;
      D3D12_RANGE no_read{0, 0};
      if (FAILED(f.upload->Map(0, &no_read, reinterpret_cast<void **>(&f.upload_cpu))))
      {
        REXLOG_ERROR("pdz_native: upload buffer Map failed");
        return false;
      }
    }
    if (FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, im.frames[0].allocator, nullptr,
                                          IID_PPV_ARGS(&list_))))
    {
      REXLOG_ERROR("pdz_native: CreateCommandList failed");
      return false;
    }
    SetName(list_, "pdz_native list");
    list_->Close();
    rec_.Bind(list_);

    if (!CreateHeap(device_, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, Impl::kSrvHeapSize, true, &srv_heap_,
                    "pdz_native srv heap") ||
        !CreateHeap(device_, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, Impl::kSamplerHeapSize, true, &sampler_heap_,
                    "pdz_native sampler heap") ||
        !CreateHeap(device_, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, Impl::kStagingHeapSize, false,
                    &im.staging.heap, "pdz_native staging heap") ||
        !CreateHeap(device_, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, Impl::kRtvHeapSize, false, &im.rtv.heap,
                    "pdz_native rtv heap") ||
        !CreateHeap(device_, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, Impl::kDsvHeapSize, false, &im.dsv.heap,
                    "pdz_native dsv heap"))
    {
      return false;
    }
    im.srv_ring.name = "SRV";
    im.srv_ring.size = Impl::kSrvRingSize;
    im.sampler_ring.name = "sampler";
    im.sampler_ring.size = Impl::kSamplerRingSize;
    im.staging.size = Impl::kStagingHeapSize;
    im.staging.descriptor_size = srv_size_;
    im.staging.start = im.staging.heap->GetCPUDescriptorHandleForHeapStart();
    im.rtv.size = Impl::kRtvHeapSize;
    im.rtv.descriptor_size = rtv_size_;
    im.rtv.start = im.rtv.heap->GetCPUDescriptorHandleForHeapStart();
    im.dsv.size = Impl::kDsvHeapSize;
    im.dsv.descriptor_size = dsv_size_;
    im.dsv.start = im.dsv.heap->GetCPUDescriptorHandleForHeapStart();

    // Entry points the executable does not import. d3d12.dll is loaded (the provider created the device);
    // d3dcompiler_47.dll ships with Windows 10+.
    if (HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll"))
    {
      serialize_root_signature_ = reinterpret_cast<PFN_SerializeRootSignature>(
          reinterpret_cast<void *>(GetProcAddress(d3d12, "D3D12SerializeRootSignature")));
    }
    if (HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll"))
    {
      d3d_compile_ = reinterpret_cast<PFN_Compile>(reinterpret_cast<void *>(GetProcAddress(compiler, "D3DCompile")));
    }
    if (!serialize_root_signature_ || !d3d_compile_)
    {
      REXLOG_ERROR("pdz_native: D3D12SerializeRootSignature / D3DCompile unavailable ({}, {})",
                   serialize_root_signature_ != nullptr, d3d_compile_ != nullptr);
      return false;
    }

    REXLOG_INFO("pdz_native: device ready on the SDK's D3D12 device ({} frames in flight, {} MB upload per "
                "frame, {} SRV + {} sampler descriptors in rings shared by the frames)",
                Impl::kFrames, Impl::kUploadInitialBytes >> 20, im.srv_ring.size, im.sampler_ring.size);
    return true;
  }

  // ---------------------------------------------------------------------------
  // Frames
  // ---------------------------------------------------------------------------
  void NativeDevice::BeginFrame()
  {
    if (in_frame_)
    {
      return;
    }
    const pdz::timing::PhaseScope phase(pdz::timing::Phase::kFrameBegin); // pdz_frame_timing_phases
    Impl &im = *impl_;
    im.slot = uint32_t(frame_index_ % Impl::kFrames);
    Impl::Frame &f = im.frames[im.slot];
    if (f.fence_value && im.fence->GetCompletedValue() < f.fence_value)
    {
      const pdz::timing::PhaseScope fence_wait(pdz::timing::Phase::kFenceWait);
      pdz::timing::CountEvent(pdz::timing::Event::kFenceWait); // pdz_frame_timing_spike_ms
      watchdog::Wait wait("native BeginFrame: the frame slot's fence (our GPU work of 3 frames ago)", f.fence_value);
      im.fence->SetEventOnCompletion(f.fence_value, im.fence_event);
      WaitForSingleObject(im.fence_event, INFINITE);
    }
    ReleaseCompleted(); // deferred releases whose fence has passed
    im.TimestampCollect(); // pdz_frame_timing: the GPU time of this slot's previous frame (complete now)
    {
      // (Fri 25 Dec, pdz_pt_pass_log_Fri25Dec) the last frame's own time, kept by frame number for when its GPU times come back
      const auto wall_now = std::chrono::steady_clock::now();
      if (im.wall_have && frame_index_ > 0)
      {
        im.wall_ms[(frame_index_ - 1) & 15u] = float(std::chrono::duration<double, std::milli>(wall_now - im.wall_last).count());
      }
      im.wall_last = wall_now;
      const bool known = im.wall_have && frame_index_ >= Impl::kFrames + 1;
      im.wall_have = true;
      im.PassCollect(known ? double(im.wall_ms[(frame_index_ - Impl::kFrames) & 15u]) : -1.0, PassLogOn()); // pdz_native_gpu_passes
    }

    // pdz_native_upload_shrink (REVIEW2.md M1): a buffer that grew for a burst is otherwise kept for the session, in
    // each slot that saw one. The slot's earlier frames are complete (the wait above), and this frame has not
    // uploaded anything yet, so the buffer can be swapped here; the old one goes through ReleaseLater like a grown one.
    if (f.window_frames >= Impl::kShrinkWindowFrames)
    {
      if (REXCVAR_GET(pdz_native_upload_shrink) && f.upload_size > Impl::kUploadInitialBytes &&
          f.window_peak <= f.upload_size / 4)
      {
        uint64_t target = Impl::kUploadInitialBytes;
        while (target < 2 * f.window_peak)
        {
          target *= 2;
        }
        ID3D12Resource *smaller = target < f.upload_size
                                      ? CreateBuffer(target, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                     D3D12_RESOURCE_FLAG_NONE, "pdz_native upload")
                                      : nullptr;
        uint8_t *cpu = nullptr;
        D3D12_RANGE no_read{0, 0};
        if (smaller && SUCCEEDED(smaller->Map(0, &no_read, reinterpret_cast<void **>(&cpu))))
        {
          if (im.shrink_logged < 8)
          {
            ++im.shrink_logged;
            REXLOG_INFO("pdz_native: upload buffer of frame slot {} shrunk from {} MB to {} MB (the slot's largest frame "
                        "of its last {} used {:.1f} MB; #{})",
                        im.slot, f.upload_size >> 20, target >> 20, f.window_frames, double(f.window_peak) / 1048576.0,
                        im.upload_shrinks + 1);
          }
          f.upload->Unmap(0, nullptr);
          ReleaseLater(f.upload);
          f.upload = smaller;
          f.upload_cpu = cpu;
          f.upload_size = target;
          ++im.upload_shrinks;
        }
        else if (smaller)
        {
          smaller->Release(); // keep the large one
        }
      }
      f.window_peak = 0;
      f.window_frames = 0;
    }

    f.allocator->Reset();
    rec_.StartIfWanted(frame_index_); // pdz_native_record_workers (once; the list is closed, the replay thread idle)
    list_->Reset(f.allocator, nullptr);
    rec_.SetOpen(true);
    if ((pdz::timing::Enabled() || g_want_gpu_ms.load(std::memory_order_relaxed)) && im.EnsureTimestamps(device_, queue_))
    {
      im.TimestampBegin(&rec_);
    }
    if (PassesWanted())
    {
      im.EnsurePasses(device_, queue_);
    }
    im.PassListBegin(&rec_);
    ID3D12DescriptorHeap *heaps[2] = {srv_heap_, sampler_heap_};
    rec_.SetDescriptorHeaps(2, heaps);
    ++list_epoch_; // fresh list: no root signature / PSO bound
    f.upload_offset = 0;
    f.upload_carry = 0;
    for (Impl::Ring *ring : {&im.srv_ring, &im.sampler_ring})
    {
      ring->frame_start[im.slot] = ring->head;
      ring->used_this_frame = 0;
    }
    in_frame_ = true;
  }

  void NativeDevice::EndFrame()
  {
    if (!in_frame_)
    {
      return;
    }
    const pdz::timing::PhaseScope phase(pdz::timing::Phase::kSubmit); // pdz_frame_timing_phases
    Impl &im = *impl_;
    Impl::Frame &f = im.frames[im.slot];
    im.TimestampEnd(&rec_);
    im.PassListEnd(&rec_);
    DrainRecording(); // pdz_native_record_workers 2: every recorded call made on the list
    rec_.SetOpen(false);
    list_->Close();
    ID3D12CommandList *lists[1] = {list_};
    {
      const safeexit::SubmitScope submit; // (Wed 9 Dec, safe exit) once the exit began the list is not run; the fence moves on
      if (!submit.skip)
      {
        asyncup::BeforeDirectSubmit(queue_); // pdz_native_async_upload: the copies this list samples (GPU-side wait)
        queue_->ExecuteCommandLists(1, lists);
      }
    }
    const uint64_t value = im.next_fence_value++;
    queue_->Signal(im.fence, value);
    f.fence_value = value;
    last_signalled_ = value;
    in_frame_ = false;
    ++frame_index_;
    // Upload use of the frame: the shrink window (BeginFrame) and the memory log's frame peak.
    const uint64_t used = f.upload_carry + f.upload_offset;
    f.window_peak = std::max(f.window_peak, used);
    ++f.window_frames;
    im.upload_frame_peak = std::max(im.upload_frame_peak, used);
  }

  void NativeDevice::GpuMark(GpuPass pass)
  {
    Impl &im = *impl_;
    if (in_frame_ && im.pass_heap && PassesWanted())
    {
      im.PassMark(&rec_, uint8_t(pass));
    }
  }

  bool NativeDevice::GpuPassesOn() const
  {
    return in_frame_ && impl_->pass_heap && PassesWanted();
  }

  void NativeDevice::Flush() { SubmitOpenList(true); }

  uint64_t NativeDevice::Submit() { return SubmitOpenList(false); }

  uint64_t NativeDevice::SubmitOpenList(bool wait)
  {
    if (!in_frame_)
    {
      return 0;
    }
    const pdz::timing::PhaseScope phase(pdz::timing::Phase::kSubmit); // pdz_frame_timing_phases
    Impl &im = *impl_;
    Impl::Frame &f = im.frames[im.slot];
    im.TimestampEnd(&rec_);
    im.PassListEnd(&rec_);
    DrainRecording(); // pdz_native_record_workers 2: every recorded call made on the list
    rec_.SetOpen(false);
    list_->Close();
    ID3D12CommandList *lists[1] = {list_};
    {
      const safeexit::SubmitScope submit; // (Wed 9 Dec, safe exit)
      if (!submit.skip)
      {
        asyncup::BeforeDirectSubmit(queue_); // pdz_native_async_upload: the copies this list samples (GPU-side wait)
        queue_->ExecuteCommandLists(1, lists);
      }
    }
    const uint64_t value = im.next_fence_value++;
    queue_->Signal(im.fence, value);
    f.fence_value = value;
    last_signalled_ = value;
    if (wait && im.fence->GetCompletedValue() < value)
    {
      const pdz::timing::PhaseScope flush_wait(pdz::timing::Phase::kFlushWait);
      pdz::timing::CountEvent(pdz::timing::Event::kFlushWait); // pdz_frame_timing_spike_ms
      watchdog::Wait wait_note("native Flush: submit and wait (de-rez snapshot / auto-diff readback)", value);
      im.fence->SetEventOnCompletion(value, im.fence_event);
      WaitForSingleObject(im.fence_event, INFINITE);
    }
    // The allocator keeps growing until the slot is reset at the next BeginFrame; fine for one flush per
    // de-rez event. Without the wait (Submit) the list is reset while the GPU still runs the part just executed:
    // allowed (no other list records into the allocator), only the allocator's own Reset needs the GPU done.
    list_->Reset(f.allocator, nullptr);
    rec_.SetOpen(true);
    if ((pdz::timing::Enabled() || g_want_gpu_ms.load(std::memory_order_relaxed)) && im.EnsureTimestamps(device_, queue_))
    {
      im.TimestampBegin(&rec_); // the rest of the frame: another timed list
    }
    im.PassListBegin(&rec_);
    ID3D12DescriptorHeap *heaps[2] = {srv_heap_, sampler_heap_};
    rec_.SetDescriptorHeaps(2, heaps);
    ++list_epoch_; // the reset list lost the draw path's root signature / PSO (same frame index)
    return value;
  }

  bool NativeDevice::WaitFence(uint64_t value, HANDLE event, uint32_t timeout_ms) const
  {
    Impl &im = *impl_;
    if (im.fence->GetCompletedValue() >= value)
    {
      return true;
    }
    if (!event || FAILED(im.fence->SetEventOnCompletion(value, event)))
    {
      return false;
    }
    WaitForSingleObject(event, timeout_ms);
    return im.fence->GetCompletedValue() >= value;
  }

  Descriptor NativeDevice::AllocPersistentSampler(uint32_t count)
  {
    Impl &im = *impl_;
    Descriptor d;
    count = std::max(count, 1u);
    // pdz_native_sampler_region_limit (test aid): only the first N descriptors of the region.
    const int32_t limit_cvar = REXCVAR_GET(pdz_native_sampler_region_limit);
    const uint32_t limit = limit_cvar > 0 ? std::min<uint32_t>(uint32_t(limit_cvar), Impl::kSamplerPersistentSize)
                                          : Impl::kSamplerPersistentSize;
    uint32_t offset = ~0u;
    for (size_t i = 0; i < im.sampler_free.size(); ++i)
    {
      Impl::SamplerRange &r = im.sampler_free[i];
      if (r.count >= count && r.start + count <= limit)
      {
        offset = r.start;
        r.start += count;
        r.count -= count;
        if (r.count == 0)
        {
          im.sampler_free.erase(im.sampler_free.begin() + std::ptrdiff_t(i));
        }
        break;
      }
    }
    if (offset == ~0u)
    {
      ++im.sampler_persistent_refused;
      if (!im.sampler_persistent_full_logged)
      {
        im.sampler_persistent_full_logged = true;
        REXLOG_WARN("pdz_native: persistent sampler region full ({} entries, {} in tables); new tables use the per-frame "
                    "ring until pdz_native_sampler_evict frees room (refusals are counted: memory log "
                    "sampler_region_refused)",
                    limit, im.sampler_persistent_live);
      }
      return d;
    }
    im.sampler_persistent_live += count;
    im.sampler_persistent_high = std::max(im.sampler_persistent_high, offset + count);
    const uint32_t index = Impl::kSamplerRingSize + offset;
    d.index = index;
    d.cpu = sampler_heap_->GetCPUDescriptorHandleForHeapStart();
    d.cpu.ptr += SIZE_T(index) * sampler_size_;
    d.gpu = sampler_heap_->GetGPUDescriptorHandleForHeapStart();
    d.gpu.ptr += UINT64(index) * sampler_size_;
    return d;
  }

  void NativeDevice::FreePersistentSampler(uint32_t heap_index, uint32_t count)
  {
    Impl &im = *impl_;
    count = std::max(count, 1u);
    const uint32_t start = heap_index - Impl::kSamplerRingSize;
    auto bad = [&](const char *why) {
      if (im.sampler_bad_frees++ < 4)
      {
        REXLOG_ERROR("pdz_native: persistent sampler free of [{}, +{}) ignored: {}", heap_index, count, why);
      }
    };
    if (heap_index < Impl::kSamplerRingSize || start + count > Impl::kSamplerPersistentSize ||
        count > im.sampler_persistent_live)
    {
      bad("not an allocated persistent table");
      return;
    }
    // Sorted insert; a range overlapping a free one is a double free.
    auto next = std::lower_bound(im.sampler_free.begin(), im.sampler_free.end(), start,
                                 [](const Impl::SamplerRange &r, uint32_t s) { return r.start < s; });
    if ((next != im.sampler_free.end() && next->start < start + count) ||
        (next != im.sampler_free.begin() && std::prev(next)->start + std::prev(next)->count > start))
    {
      bad("overlaps a free range");
      return;
    }
    auto it = im.sampler_free.insert(next, Impl::SamplerRange{start, count});
    if (std::next(it) != im.sampler_free.end() && it->start + it->count == std::next(it)->start)
    {
      it->count += std::next(it)->count;
      im.sampler_free.erase(std::next(it));
    }
    if (it != im.sampler_free.begin() && std::prev(it)->start + std::prev(it)->count == it->start)
    {
      std::prev(it)->count += it->count;
      im.sampler_free.erase(it);
    }
    im.sampler_persistent_live -= count;
  }

  void NativeDevice::DescriptorStats(uint64_t &srv_peak, uint64_t &srv_failures, uint64_t &sampler_peak,
                                     uint64_t &sampler_failures) const
  {
    srv_peak = impl_->srv_ring.peak_frame;
    srv_failures = impl_->srv_ring.failures;
    sampler_peak = impl_->sampler_ring.peak_frame;
    sampler_failures = impl_->sampler_ring.failures;
  }

  uint64_t NativeDevice::completed_fence() const { return impl_->fence->GetCompletedValue(); }

  void NativeDevice::WaitIdle()
  {
    Impl &im = *impl_;
    if (in_frame_)
    {
      EndFrame();
    }
    const uint64_t value = im.next_fence_value++;
    queue_->Signal(im.fence, value);
    if (im.fence->GetCompletedValue() < value)
    {
      const pdz::timing::PhaseScope flush_wait(pdz::timing::Phase::kFlushWait); // pdz_frame_timing_phases
      pdz::timing::CountEvent(pdz::timing::Event::kFlushWait);                   // pdz_frame_timing_spike_ms
      watchdog::Wait wait("native WaitIdle", value);
      im.fence->SetEventOnCompletion(value, im.fence_event);
      WaitForSingleObject(im.fence_event, INFINITE);
    }
    for (auto &p : im.pending_releases)
    {
      p.second->Release();
    }
    im.pending_releases.clear();
  }

  void NativeDevice::ReleaseLater(IUnknown *resource)
  {
    if (!resource)
    {
      return;
    }
    // Waits for the value the current (or next) frame will signal.
    impl_->pending_releases.emplace_back(impl_->next_fence_value, resource);
  }

  void NativeDevice::ReleaseCompleted()
  {
    Impl &im = *impl_;
    if (im.pending_releases.empty())
    {
      return;
    }
    const uint64_t completed = im.fence->GetCompletedValue();
    size_t kept = 0;
    for (size_t i = 0; i < im.pending_releases.size(); ++i)
    {
      if (im.pending_releases[i].first <= completed)
      {
        im.pending_releases[i].second->Release();
      }
      else
      {
        im.pending_releases[kept++] = im.pending_releases[i];
      }
    }
    im.pending_releases.resize(kept);
  }

  // ---------------------------------------------------------------------------
  // Upload memory
  // ---------------------------------------------------------------------------
  UploadSlice NativeDevice::Upload(uint32_t size, uint32_t align)
  {
    UploadSlice slice;
    if (!in_frame_)
    {
      BeginFrame();
    }
    Impl &im = *impl_;
    Impl::Frame &f = im.frames[im.slot];
    align = std::max<uint32_t>(align, 1);
    uint64_t offset = (f.upload_offset + align - 1) / align * align;
    if (offset + size > f.upload_size)
    {
      // Grow by doubling (the old buffer is still referenced by this frame's commands: deferred release).
      uint64_t new_size = f.upload_size;
      while (new_size < uint64_t(size) + align)
      {
        new_size *= 2;
      }
      new_size = std::max(new_size * 2, uint64_t(size) + align);
      ID3D12Resource *grown = CreateBuffer(new_size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                                           D3D12_RESOURCE_FLAG_NONE, "pdz_native upload (grown)");
      uint8_t *cpu = nullptr;
      D3D12_RANGE no_read{0, 0};
      if (!grown || FAILED(grown->Map(0, &no_read, reinterpret_cast<void **>(&cpu))))
      {
        REXLOG_ERROR("pdz_native: upload buffer growth to {} MB failed", new_size >> 20);
        if (grown)
        {
          grown->Release();
        }
        return slice;
      }
      if (!im.upload_grow_logged)
      {
        im.upload_grow_logged = true;
        REXLOG_WARN("pdz_native: upload buffer grown to {} MB (frame slot {})", new_size >> 20, im.slot);
      }
      ++im.upload_grows;
      pdz::timing::CountEvent(pdz::timing::Event::kUploadGrow); // pdz_frame_timing_spike_ms
      f.upload_carry += f.upload_offset; // this frame's use of the replaced buffer
      f.upload->Unmap(0, nullptr);
      ReleaseLater(f.upload);
      f.upload = grown;
      f.upload_cpu = cpu;
      f.upload_size = new_size;
      offset = 0;
    }
    slice.cpu = f.upload_cpu + offset;
    slice.gpu = f.upload->GetGPUVirtualAddress() + offset;
    slice.resource = f.upload;
    slice.offset = offset;
    slice.size = size;
    f.upload_offset = offset + size;
    return slice;
  }

  // ---------------------------------------------------------------------------
  // Descriptors
  // ---------------------------------------------------------------------------
  Descriptor NativeDevice::AllocSrv(uint32_t count)
  {
    Impl &im = *impl_;
    Descriptor d;
    const uint32_t index = im.RingAlloc(im.srv_ring, std::max(count, 1u), frame_index_);
    if (index == ~0u)
    {
      return d; // cpu.ptr == 0: the caller skips its draw / pass
    }
    d.index = index;
    d.cpu = srv_heap_->GetCPUDescriptorHandleForHeapStart();
    d.cpu.ptr += SIZE_T(index) * srv_size_;
    d.gpu = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    d.gpu.ptr += UINT64(index) * srv_size_;
    return d;
  }

  Descriptor NativeDevice::AllocSampler(uint32_t count)
  {
    Impl &im = *impl_;
    Descriptor d;
    const uint32_t index = im.RingAlloc(im.sampler_ring, std::max(count, 1u), frame_index_);
    if (index == ~0u)
    {
      return d;
    }
    d.index = index;
    d.cpu = sampler_heap_->GetCPUDescriptorHandleForHeapStart();
    d.cpu.ptr += SIZE_T(index) * sampler_size_;
    d.gpu = sampler_heap_->GetGPUDescriptorHandleForHeapStart();
    d.gpu.ptr += UINT64(index) * sampler_size_;
    return d;
  }

  D3D12_CPU_DESCRIPTOR_HANDLE NativeDevice::AllocRtv() { return impl_->rtv.Alloc("RTV"); }
  D3D12_CPU_DESCRIPTOR_HANDLE NativeDevice::AllocDsv() { return impl_->dsv.Alloc("DSV"); }
  D3D12_CPU_DESCRIPTOR_HANDLE NativeDevice::AllocStagingSrv() { return impl_->staging.Alloc("staging SRV"); }
  // pdz_native_record_workers 2: D3D12 reads RTV / DSV descriptors when OMSetRenderTargets / Clear*View is recorded,
  // which is now on the replay thread, later. A freed slot is therefore held until the next drain (every recorded
  // call made), so no slot a pending call names is reused and rewritten before the call is made.
  void NativeDevice::FreeRtv(D3D12_CPU_DESCRIPTOR_HANDLE h)
  {
    if (rec_.deferred())
    {
      impl_->held_rtv.push_back(h);
      return;
    }
    impl_->rtv.Free(h, "RTV");
  }
  void NativeDevice::FreeDsv(D3D12_CPU_DESCRIPTOR_HANDLE h)
  {
    if (rec_.deferred())
    {
      impl_->held_dsv.push_back(h);
      return;
    }
    impl_->dsv.Free(h, "DSV");
  }
  void NativeDevice::DrainRecording()
  {
    rec_.Drain();
    // d3d12_debug (the SDK's debug layer switch): the debug layer's stored messages at each submit of ours, so an
    // error is logged next to the frame that caused it (the SDK itself only logs them when a pipeline fails).
    if (REXCVAR_GET(d3d12_debug) && provider_)
    {
      provider_->LogD3D12DebugMessages();
    }
    Impl &im = *impl_;
    for (const D3D12_CPU_DESCRIPTOR_HANDLE h : im.held_rtv)
    {
      im.rtv.Free(h, "RTV");
    }
    for (const D3D12_CPU_DESCRIPTOR_HANDLE h : im.held_dsv)
    {
      im.dsv.Free(h, "DSV");
    }
    im.held_rtv.clear();
    im.held_dsv.clear();
  }
  void NativeDevice::FreeStagingSrv(D3D12_CPU_DESCRIPTOR_HANDLE h) { impl_->staging.Free(h, "staging SRV"); }

  NativeDevice::PersistentHeapStats NativeDevice::GetPersistentHeapStats() const
  {
    const Impl &im = *impl_;
    PersistentHeapStats s;
    s.rtv_live = im.rtv.live;
    s.dsv_live = im.dsv.live;
    s.staging_live = im.staging.live;
    s.rtv_size = im.rtv.size;
    s.dsv_size = im.dsv.size;
    s.staging_size = im.staging.size;
    s.rtv_failures = im.rtv.failures;
    s.dsv_failures = im.dsv.failures;
    s.staging_failures = im.staging.failures;
    s.rtv_peak = im.rtv.next;
    s.dsv_peak = im.dsv.next;
    s.staging_peak = im.staging.next;
    return s;
  }

  NativeDevice::MemoryStats NativeDevice::GetMemoryStats()
  {
    Impl &im = *impl_;
    MemoryStats s;
    for (const Impl::Frame &f : im.frames)
    {
      s.upload_bytes += f.upload_size;
    }
    if (in_frame_)
    {
      const Impl::Frame &f = im.frames[im.slot];
      s.upload_in_use = f.upload_carry + f.upload_offset;
      s.srv_in_use = im.srv_ring.used_this_frame;
      s.sampler_in_use = im.sampler_ring.used_this_frame;
    }
    s.upload_frame_peak = std::max(im.upload_frame_peak, s.upload_in_use);
    im.upload_frame_peak = 0;
    s.upload_grows = im.upload_grows;
    s.upload_shrinks = im.upload_shrinks;
    s.srv_ring_size = im.srv_ring.size;
    s.srv_peak = im.srv_ring.peak_frame;
    s.srv_refused = im.srv_ring.failures;
    s.sampler_ring_size = im.sampler_ring.size;
    s.sampler_peak = im.sampler_ring.peak_frame;
    s.sampler_refused = im.sampler_ring.failures;
    s.sampler_persistent_used = im.sampler_persistent_live;
    s.sampler_persistent_size = Impl::kSamplerPersistentSize;
    s.sampler_persistent_high = im.sampler_persistent_high;
    s.sampler_persistent_refused = im.sampler_persistent_refused;
    s.sampler_persistent_ranges = uint32_t(im.sampler_free.size());
    s.heaps = GetPersistentHeapStats();
    s.pending_releases = im.pending_releases.size();
    for (const auto &p : im.pending_releases)
    {
      ID3D12Resource *resource = nullptr;
      if (p.second && SUCCEEDED(p.second->QueryInterface(IID_PPV_ARGS(&resource))) && resource)
      {
        const D3D12_RESOURCE_DESC desc = resource->GetDesc();
        s.pending_release_bytes += device_->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        resource->Release();
      }
    }
    return s;
  }

  void NativeDevice::CopySrv(D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src)
  {
    if (!src.ptr)
    {
      // A refused staging allocation (the texture and surface callers skip before this; defensive): a null view
      // reads zero instead of whatever an earlier frame left in the ring slot.
      D3D12_SHADER_RESOURCE_VIEW_DESC null_desc{};
      null_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      null_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      null_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      null_desc.Texture2D.MipLevels = 1;
      device_->CreateShaderResourceView(nullptr, &null_desc, dst);
      return;
    }
    device_->CopyDescriptorsSimple(1, dst, src, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  }

  void NativeDevice::CopySampler(D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src)
  {
    device_->CopyDescriptorsSimple(1, dst, src, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
  }

  // ---------------------------------------------------------------------------
  // Barriers and resources
  // ---------------------------------------------------------------------------
  void NativeDevice::Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES &tracked,
                                D3D12_RESOURCE_STATES to)
  {
    if (!resource || tracked == to)
    {
      return;
    }
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = tracked;
    b.Transition.StateAfter = to;
    rec_.ResourceBarrier(1, &b);
    tracked = to;
  }

  void NativeDevice::UavBarrier(ID3D12Resource *resource)
  {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource = resource;
    rec_.ResourceBarrier(1, &b);
  }

  // (Fri 4 Dec) Once, after the device was lost: the command lists the GPU had begun and not ended, the step each was in
  // (with the markers round it), and the memory a page fault was at.
  void GpuBreadcrumbReport(ID3D12Device *device)
  {
    static std::atomic<bool> done{false};
    if (!device || !REXCVAR_GET(pdz_debug_gpu_breadcrumbs_Fri04Dec) || done.exchange(true))
    {
      return;
    }
    REXLOG_ERROR("pdz_debug_gpu_breadcrumbs: device removed, reason 0x{:08X}", uint32_t(device->GetDeviceRemovedReason()));
    ID3D12DeviceRemovedExtendedData1 *dred = nullptr;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dred))) || !dred)
    {
      return;
    }
    D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 out{};
    if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput1(&out)))
    {
      for (const D3D12_AUTO_BREADCRUMB_NODE1 *n = out.pHeadAutoBreadcrumbNode; n; n = n->pNext)
      {
        const uint32_t at = n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0;
        const uint32_t marks = uint32_t(std::count(n->pCommandHistory, n->pCommandHistory + std::min(at + 1, n->BreadcrumbCount), D3D12_AUTO_BREADCRUMB_OP_SETMARKER));
        if (at == 0 || at >= n->BreadcrumbCount)
        {
          continue; // not begun, or ended
        }
        std::string text;
        for (uint32_t i = at >= 40 ? at - 40 : 0; i < std::min(at + 24, n->BreadcrumbCount); ++i)
        {
          text += fmt::format(" {}{}", i == at ? ">>" : "", int(n->pCommandHistory[i]));
          for (uint32_t c = 0; c < n->BreadcrumbContextsCount; ++c)
          {
            if (n->pBreadcrumbContexts[c].BreadcrumbIndex == i && n->pBreadcrumbContexts[c].pContextString)
            {
              text += "(";
              for (const wchar_t *w = n->pBreadcrumbContexts[c].pContextString; *w; ++w)
              {
                text += char(*w);
              }
              text += ")";
            }
          }
        }
        REXLOG_ERROR("pdz_debug_gpu_breadcrumbs: list {}: step {} of {}, tracing pass {} of the list:{}", n->pCommandListDebugNameA ? n->pCommandListDebugNameA : "?", at,
                     n->BreadcrumbCount, marks, text);
        REXLOG_ERROR("pdz_debug_gpu_breadcrumbs: passes recorded last (frame:pass):{}", g_last_passes);
      }
    }
    D3D12_DRED_PAGE_FAULT_OUTPUT1 pf{};
    if (SUCCEEDED(dred->GetPageFaultAllocationOutput1(&pf)) && pf.PageFaultVA)
    {
      REXLOG_ERROR("pdz_debug_gpu_breadcrumbs: page fault at {:016X}", uint64_t(pf.PageFaultVA));
      uint32_t left = 12;
      for (const D3D12_DRED_ALLOCATION_NODE1 *a = pf.pHeadRecentFreedAllocationNode; a && left; a = a->pNext, --left)
      {
        REXLOG_ERROR("pdz_debug_gpu_breadcrumbs:   freed lately there: {} (type {})", a->ObjectNameA ? a->ObjectNameA : "?", int(a->AllocationType));
      }
      left = 12;
      for (const D3D12_DRED_ALLOCATION_NODE1 *a = pf.pHeadExistingAllocationNode; a && left; a = a->pNext, --left)
      {
        REXLOG_ERROR("pdz_debug_gpu_breadcrumbs:   there now: {} (type {})", a->ObjectNameA ? a->ObjectNameA : "?", int(a->AllocationType));
      }
    }
    dred->Release();
  }

  // pdz_debug_gpu_validation: before the SDK creates the device (the app's OnPreSetup). The debug layer is process
  // wide, so the provider's own EnableDebugLayer (d3d12_debug) later finds it on.
  void EnableGpuValidationEarly()
  {
    if (REXCVAR_GET(pdz_debug_gpu_breadcrumbs_Fri04Dec))
    {
      HMODULE lib = LoadLibraryW(L"d3d12.dll");
      using GetDebugFn = HRESULT(WINAPI *)(REFIID, void **);
      const auto get_dred = lib ? reinterpret_cast<GetDebugFn>(reinterpret_cast<void *>(GetProcAddress(lib, "D3D12GetDebugInterface"))) : nullptr;
      ID3D12DeviceRemovedExtendedDataSettings1 *set = nullptr;
      if (get_dred && SUCCEEDED(get_dred(IID_PPV_ARGS(&set))) && set)
      {
        set->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        set->SetBreadcrumbContextEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        set->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        set->Release();
        REXLOG_INFO("pdz_debug_gpu_breadcrumbs: on");
      }
    }
    if (!REXCVAR_GET(pdz_debug_gpu_validation))
    {
      return;
    }
    HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");
    using GetDebug = HRESULT(WINAPI *)(REFIID, void **);
    const auto get = d3d12 ? reinterpret_cast<GetDebug>(reinterpret_cast<void *>(GetProcAddress(d3d12, "D3D12GetDebugInterface")))
                           : nullptr;
    ID3D12Debug1 *debug = nullptr;
    if (!get || FAILED(get(IID_PPV_ARGS(&debug))) || !debug)
    {
      REXLOG_WARN("pdz_debug_gpu_validation: the D3D12 debug layer is not available (Graphics Tools not installed?)");
      return;
    }
    debug->EnableDebugLayer();
    debug->SetEnableGPUBasedValidation(TRUE);
    debug->Release();
    REXLOG_INFO("pdz_debug_gpu_validation: D3D12 debug layer with GPU-based validation on");
  }

  bool PoisonNewResources()
  {
    static const bool on = REXCVAR_GET(pdz_debug_poison_new_resources);
    return on;
  }

  // One block of opaque magenta (R = B = 1, G = 0, A = 1) in `format`; returns the block's bytes (0 = not known: the
  // caller fills 0xFF bytes, white). BC formats: both endpoints magenta, every index 0 (BC4 / BC5: the red channel 1,
  // green 0).
  uint32_t PoisonPattern(DXGI_FORMAT format, uint8_t out[16])
  {
    std::memset(out, 0, 16);
    auto put16 = [&](uint32_t at, uint16_t v) {
      out[at] = uint8_t(v);
      out[at + 1] = uint8_t(v >> 8);
    };
    auto put32 = [&](uint32_t at, uint32_t v) {
      put16(at, uint16_t(v));
      put16(at + 2, uint16_t(v >> 16));
    };
    auto bc1 = [&](uint32_t at) {
      put16(at, 0xF81F); // 5:6:5 magenta
      put16(at + 2, 0xF81F);
    };
    constexpr uint16_t kHalfOne = 0x3C00;
    constexpr uint32_t kFloatOne = 0x3F800000;
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
      put32(0, 0xFFFF00FF);
      return 4;
    case DXGI_FORMAT_R8G8B8A8_SNORM:
      put32(0, 0x7F7F007F);
      return 4;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
      put32(0, 0xFFF003FF);
      return 4;
    case DXGI_FORMAT_R11G11B10_FLOAT:
      put32(0, 0x3C0u | (0x1E0u << 22));
      return 4;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
      put16(0, kHalfOne);
      put16(4, kHalfOne);
      put16(6, kHalfOne);
      return 8;
    case DXGI_FORMAT_R16G16B16A16_UNORM:
      put16(0, 0xFFFF);
      put16(4, 0xFFFF);
      put16(6, 0xFFFF);
      return 8;
    case DXGI_FORMAT_R16G16B16A16_SNORM:
      put16(0, 0x7FFF);
      put16(4, 0x7FFF);
      put16(6, 0x7FFF);
      return 8;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
      put32(0, kFloatOne);
      put32(8, kFloatOne);
      put32(12, kFloatOne);
      return 16;
    case DXGI_FORMAT_R32G32_FLOAT:
      put32(0, kFloatOne);
      return 8;
    case DXGI_FORMAT_R32_FLOAT:
      put32(0, kFloatOne);
      return 4;
    case DXGI_FORMAT_R16G16_FLOAT:
      put16(0, kHalfOne);
      return 4;
    case DXGI_FORMAT_R16G16_UNORM:
      put16(0, 0xFFFF);
      return 4;
    case DXGI_FORMAT_R16G16_SNORM:
      put16(0, 0x7FFF);
      return 4;
    case DXGI_FORMAT_R16_FLOAT:
      put16(0, kHalfOne);
      return 2;
    case DXGI_FORMAT_R16_UNORM:
      put16(0, 0xFFFF);
      return 2;
    case DXGI_FORMAT_R16_SNORM:
      put16(0, 0x7FFF);
      return 2;
    case DXGI_FORMAT_R8G8_UNORM:
      out[0] = 0xFF;
      return 2;
    case DXGI_FORMAT_R8G8_SNORM:
      out[0] = 0x7F;
      return 2;
    case DXGI_FORMAT_R8_UNORM:
      out[0] = 0xFF;
      return 1;
    case DXGI_FORMAT_R8_SNORM:
      out[0] = 0x7F;
      return 1;
    case DXGI_FORMAT_B5G6R5_UNORM:
      put16(0, 0xF81F);
      return 2;
    case DXGI_FORMAT_B5G5R5A1_UNORM:
      put16(0, 0xFC1F);
      return 2;
    case DXGI_FORMAT_B4G4R4A4_UNORM:
      put16(0, 0xFF0F);
      return 2;
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
      bc1(0);
      return 8;
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
      std::memset(out, 0xFF, 8); // explicit alpha 15 everywhere
      bc1(8);
      return 16;
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
      out[0] = out[1] = 0xFF; // alpha endpoints 255, indices 0
      bc1(8);
      return 16;
    case DXGI_FORMAT_BC4_UNORM:
      out[0] = out[1] = 0xFF;
      return 8;
    case DXGI_FORMAT_BC4_SNORM:
      out[0] = out[1] = 0x7F;
      return 8;
    case DXGI_FORMAT_BC5_UNORM:
      out[0] = out[1] = 0xFF; // red 1, green (the second block) 0
      return 16;
    case DXGI_FORMAT_BC5_SNORM:
      out[0] = out[1] = 0x7F;
      out[8] = out[9] = 0x80; // green -1
      return 16;
    default:
      return 0;
    }
  }

  void PoisonFill(uint8_t *dst, uint64_t bytes, DXGI_FORMAT format)
  {
    uint8_t block[16];
    const uint32_t n = PoisonPattern(format, block);
    if (!n)
    {
      std::memset(dst, 0xFF, size_t(bytes));
      return;
    }
    uint64_t i = 0;
    for (; i + n <= bytes; i += n)
    {
      std::memcpy(dst + i, block, n);
    }
    if (i < bytes)
    {
      std::memcpy(dst + i, block, size_t(bytes - i));
    }
  }

  ID3D12Resource *NativeDevice::CreateTexture(const D3D12_RESOURCE_DESC &desc, D3D12_RESOURCE_STATES initial_state,
                                              const D3D12_CLEAR_VALUE *clear_value, const char *debug_name, bool count)
  {
    ID3D12Resource *resource = nullptr;
    // Render targets and depth buffers are created zeroed: a not-zeroed one must see a Clear / Discard / Copy
    // before any other use (debug layer error 1422), and guest surfaces are often drawn to before any clear.
    const bool target = (desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0;
    // count = false: an upload worker (pdz_native_async_upload): not the record thread's frame (spike line).
    pdz::timing::CountEvent(pdz::timing::Event::kResourceCreate, count ? 1 : 0); // pdz_frame_timing_spike_ms
    std::optional<pdz::timing::EventTimer> create_time;
    if (count)
    {
      create_time.emplace(pdz::timing::Event::kResourceCycles);
    }
    const double item_t0 = count && pdz::timing::SpikeOn() ? pdz::timing::ItemClockMs() : 0.0;
    const HRESULT hr = device_->CreateCommittedResource(&rex::ui::d3d12::util::kHeapPropertiesDefault,
                                                        target ? D3D12_HEAP_FLAG_NONE : provider_->GetHeapFlagCreateNotZeroed(),
                                                        &desc, initial_state, clear_value, IID_PPV_ARGS(&resource));
    // pdz_frame_timing_item_ms: a texture, render target or depth buffer created on the render thread.
    if (const double item_ms = item_t0 != 0.0 ? pdz::timing::ItemClockMs() - item_t0 : 0.0;
        pdz::timing::SlowItemWanted(item_ms))
    {
      pdz::timing::SlowItem("GPU resource", item_ms,
                            fmt::format("{}: {}x{}x{}, {} mips, DXGI format {}{}", debug_name ? debug_name : "?",
                                        desc.Width, desc.Height, desc.DepthOrArraySize, desc.MipLevels,
                                        uint32_t(desc.Format), target ? " (target, zeroed)" : ""));
    }
    if (FAILED(hr))
    {
      GpuBreadcrumbReport(device_);
      REXLOG_ERROR("pdz_native: CreateCommittedResource({}, {}x{}x{}, format {}) failed: 0x{:08X}", debug_name,
                   desc.Width, desc.Height, desc.DepthOrArraySize, uint32_t(desc.Format), uint32_t(hr));
      return nullptr;
    }
    SetName(resource, debug_name);
    return resource;
  }

  ID3D12Resource *NativeDevice::CreateBuffer(uint64_t size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES initial_state,
                                             D3D12_RESOURCE_FLAGS flags, const char *debug_name)
  {
    D3D12_HEAP_PROPERTIES props{};
    props.Type = heap;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = std::max<uint64_t>(size, 256);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    ID3D12Resource *resource = nullptr;
    pdz::timing::CountEvent(pdz::timing::Event::kResourceCreate); // pdz_frame_timing_spike_ms
    const pdz::timing::EventTimer create_time(pdz::timing::Event::kResourceCycles);
    const double item_t0 = pdz::timing::SpikeOn() ? pdz::timing::ItemClockMs() : 0.0;
    const HRESULT hr = device_->CreateCommittedResource(&props, provider_->GetHeapFlagCreateNotZeroed(), &desc,
                                                        initial_state, nullptr, IID_PPV_ARGS(&resource));
    // pdz_frame_timing_item_ms: a buffer (an upload heap grown, a readback buffer ...).
    if (const double item_ms = item_t0 != 0.0 ? pdz::timing::ItemClockMs() - item_t0 : 0.0;
        pdz::timing::SlowItemWanted(item_ms))
    {
      pdz::timing::SlowItem("GPU resource", item_ms,
                            fmt::format("buffer {}: {} bytes, heap type {}", debug_name ? debug_name : "?", desc.Width,
                                        uint32_t(heap)));
    }
    if (FAILED(hr))
    {
      GpuBreadcrumbReport(device_);
      REXLOG_ERROR("pdz_native: CreateCommittedResource(buffer {}, {} bytes) failed: 0x{:08X}", debug_name, size,
                   uint32_t(hr));
      return nullptr;
    }
    SetName(resource, debug_name);
    return resource;
  }

  // ---------------------------------------------------------------------------
  // native.h: frame bracket and guest physical memory
  // ---------------------------------------------------------------------------
  std::recursive_mutex &RenderMutex()
  {
    static std::recursive_mutex mutex;
    return mutex;
  }

  void RenderLock::LockContended(std::recursive_mutex &m)
  {
    // pdz_frame_timing_phases: the wait is charged once the mutex is held (the phase counters' single-writer rule).
    const bool timed = pdz::timing::PhaseLevel() > 0;
    const uint64_t t0 = timed ? __rdtsc() : 0;
    m.lock();
    if (timed)
    {
      pdz::timing::ChargeLocked(uint32_t(pdz::timing::Phase::kMutexWait), __rdtsc() - t0);
    }
  }

  void NoteRenderThread(const char *where)
  {
    // Cold except on a change: GetCurrentThreadId reads the TEB (no system call).
    static DWORD last = 0;
    static uint32_t changes = 0;
    const DWORD tid = GetCurrentThreadId();
    if (tid != last)
    {
      if (last != 0 && changes < 64)
      {
        REXLOG_INFO("pdz_native: guest D3D calls moved from thread {} to thread {} (at {}; handover #{})", last, tid,
                    where, changes + 1);
      }
      ++changes;
      last = tid;
    }
  }

  bool EnsureFrame()
  {
    RenderLock lock(RenderMutex());
    ArmPresenterOwner(); // before any native work touches the presenter (stage 1 report 2.2)
    if (!Enabled())
    {
      return false;
    }
    NativeDevice *d = NativeDevice::Get();
    if (!d)
    {
      return false;
    }
    if (!d->in_frame())
    {
      d->BeginFrame();
      PresentPendingFrame(); // pdz_native_present_mode 1 (may end this frame and begin another on the next call)
      if (!d->in_frame())
      {
        d->BeginFrame();
      }
    }
    return true;
  }

  uint8_t *PhysPtr(uint32_t physical_address)
  {
    static uint8_t *physical_base = nullptr;
    if (!physical_base)
    {
      rex::Runtime *runtime = rex::Runtime::instance();
      rex::memory::Memory *memory = runtime ? runtime->memory() : nullptr;
      physical_base = memory ? memory->physical_membase() : nullptr;
      if (!physical_base)
      {
        return nullptr;
      }
    }
    return physical_base + (physical_address & 0x1FFFFFFFu);
  }
} // namespace pdz::native
