// PDZ Wed 9 Dec 2026: the safe exit (native_safe_exit_Wed09Dec.h).
#include "native_safe_exit_Wed09Dec.h"

#include <chrono>
#include <cstdint>
#include <string>

#include <windows.h>

#include <d3d12.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/logging/api.h>
#include <rex/ui/presenter.h>

#include "native_async_upload.h"
#include "native_device.h"
#include "native_dlss_Fri04Dec.h"
#include "native_streamline_Sat05Dec.h"

REXCVAR_DEFINE_BOOL(pdz_safe_exit_Wed09Dec, true, "Render",
                    "Safe exit (Wed 9 Dec, after the 11:24 hard lock): when the window closes, stop new GPU work, wait "
                    "for the GPU to finish, close frame generation / Reflex (Streamline) and Ray Reconstruction, THEN "
                    "end the process. Each step is logged ('pdz_safe_exit:'). Off = the old immediate end.");
REXCVAR_DEFINE_INT32(pdz_safe_exit_timeout_ms_Wed09Dec, 8000, "Render",
                     "Safe exit: the longest the window waits for the safe exit's steps (ms) before it ends the "
                     "process as before (logged as a timeout naming the step).")
    .range(500, 60000);

namespace pdz::native::safeexit
{
  namespace
  {
    std::atomic<bool> g_closing{false};
    std::atomic<int> g_submits{0};
    std::atomic<int> g_step{0};
    std::atomic<bool> g_ran{false};
    std::chrono::steady_clock::time_point g_t0;

    double Ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_t0).count(); }

    void Note(int step, const std::string &what)
    {
      g_step.store(step, std::memory_order_relaxed);
      REXLOG_INFO("pdz_safe_exit: step {} at {:.1f} ms: {}", step, Ms(), what);
      rex::FlushLogging();
    }

    // Signals a fresh fence on the queue and waits for it: everything submitted before is done.
    bool QueueIdle(ID3D12Device *device, ID3D12CommandQueue *queue, uint32_t ms, const char *name)
    {
      if (!device || !queue)
      {
        Note(3, std::string(name) + ": none");
        return true;
      }
      ID3D12Fence *fence = nullptr;
      HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      bool ok = false;
      if (ev && SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) && fence &&
          SUCCEEDED(queue->Signal(fence, 1)))
      {
        if (fence->GetCompletedValue() >= 1)
        {
          ok = true;
        }
        else if (SUCCEEDED(fence->SetEventOnCompletion(1, ev)))
        {
          ok = WaitForSingleObject(ev, ms) == WAIT_OBJECT_0;
        }
      }
      const HRESULT removed = device->GetDeviceRemovedReason();
      Note(3, std::string(name) + (ok ? ": idle" : ": NOT idle in time") +
                  (removed != S_OK ? " (device removed " + std::to_string(uint32_t(removed)) + ")" : std::string()));
      if (fence)
      {
        fence->Release();
      }
      if (ev)
      {
        CloseHandle(ev);
      }
      return ok;
    }

    // A library's own shutdown must not take the exit down with it: a fault inside is logged and passed by.
    using Fn = void (*)();
    bool Guarded(Fn fn)
    {
      __try
      {
        fn();
        return true;
      }
      __except (EXCEPTION_EXECUTE_HANDLER)
      {
        return false;
      }
    }
    void CloseStreamline() { pdz::native::streamline::Close(); }
    void CloseDlss() { pdz::native::dlss::Close(); }

    DWORD WINAPI Steps(void *)
    {
      // 1. no new GPU work
      g_closing.store(true, std::memory_order_seq_cst);
      const bool paints = rex::ui::Presenter::StopAllPresents(1000);
      Note(1, paints ? "presents stopped" : "presents stopped, a paint still running after 1 s");
      bool quiet = false;
      for (int i = 0; i < 1000 && !(quiet = g_submits.load(std::memory_order_seq_cst) == 0); ++i)
      {
        Sleep(1);
      }
      Note(2, quiet ? "renderer submits stopped" : "renderer submits stopped, one still open after 1 s");
      // 2. the GPU finishes
      NativeDevice *dev = NativeDevice::Existing();
      ID3D12Device *device = dev ? dev->device() : nullptr;
      QueueIdle(device, dev ? dev->queue() : nullptr, 3000, "direct queue (renderer + presenter)");
      QueueIdle(device, pdz::native::asyncup::Queue(), 3000, "copy queue");
      // 3. the NVIDIA libraries, with the GPU idle
      Note(4, "closing Streamline (frame generation / Reflex)");
      Note(4, Guarded(&CloseStreamline) ? "Streamline closed" : "Streamline's shutdown FAULTED (passed by)");
      Note(5, "closing Ray Reconstruction (NGX)");
      Note(5, Guarded(&CloseDlss) ? "Ray Reconstruction closed" : "NGX shutdown FAULTED (passed by)");
      QueueIdle(device, dev ? dev->queue() : nullptr, 3000, "direct queue after the libraries");
      Note(6, "done");
      return 0;
    }
  } // namespace

  bool Closing() { return g_closing.load(std::memory_order_relaxed); }

  SubmitScope::SubmitScope()
  {
    g_submits.fetch_add(1, std::memory_order_seq_cst);
    skip = g_closing.load(std::memory_order_seq_cst);
  }
  SubmitScope::~SubmitScope() { g_submits.fetch_sub(1, std::memory_order_seq_cst); }

  void Run(const char *why)
  {
    if (!REXCVAR_GET(pdz_safe_exit_Wed09Dec) || g_ran.exchange(true))
    {
      return;
    }
    g_t0 = std::chrono::steady_clock::now();
    REXLOG_INFO("pdz_safe_exit: start ({})", why ? why : "");
    rex::FlushLogging();
    HANDLE t = CreateThread(nullptr, 0, &Steps, nullptr, 0, nullptr);
    if (!t)
    {
      Steps(nullptr);
      return;
    }
    const DWORD ms = DWORD(REXCVAR_GET(pdz_safe_exit_timeout_ms_Wed09Dec));
    if (WaitForSingleObject(t, ms) != WAIT_OBJECT_0)
    {
      REXLOG_WARN("pdz_safe_exit: TIMEOUT after {} ms at step {}: the process ends as before", ms, g_step.load());
      rex::FlushLogging();
    }
    else
    {
      REXLOG_INFO("pdz_safe_exit: finished in {:.1f} ms", Ms());
      rex::FlushLogging();
    }
    CloseHandle(t);
  }
} // namespace pdz::native::safeexit
