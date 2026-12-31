// PDZ Restored (Thu 3 Dec): the screens of this PC and the screen the game window is on. See window_screen_Thu03Dec.h.
// Read only: MonitorFromWindow, GetMonitorInfo, EnumDisplayMonitors, EnumDisplaySettings (the current mode) and
// QueryDisplayConfig (the screen's name and its exact rate). Nothing here sets a mode or moves a window.
#include "window_screen_Thu03Dec.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/window.h>

namespace pdz::window_screen
{
  namespace
  {
    // What QueryDisplayConfig knows of an output, by its GDI name (\\.\DISPLAY2).
    struct Extra
    {
      std::string name;
      double hz = 0.0;
    };

    std::map<std::wstring, Extra> QueryExtras()
    {
      std::map<std::wstring, Extra> out;
      UINT32 path_count = 0, mode_count = 0;
      if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS)
      {
        return out;
      }
      std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
      std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
      if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) !=
          ERROR_SUCCESS)
      {
        return out;
      }
      for (UINT32 i = 0; i < path_count && i < paths.size(); ++i)
      {
        const DISPLAYCONFIG_PATH_INFO &path = paths[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = path.sourceInfo.adapterId;
        source.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
        {
          continue;
        }
        Extra &e = out[source.viewGdiDeviceName];
        if (e.hz > 1.0)
        {
          continue; // a cloned output: the first path's screen stands for it
        }
        const UINT32 mode_index = path.targetInfo.modeInfoIdx;
        if (mode_index < mode_count && modes[mode_index].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET)
        {
          const DISPLAYCONFIG_RATIONAL &v = modes[mode_index].targetMode.targetVideoSignalInfo.vSyncFreq;
          e.hz = v.Denominator ? double(v.Numerator) / double(v.Denominator) : 0.0;
        }
        if (e.hz <= 1.0 && path.targetInfo.refreshRate.Denominator)
        {
          e.hz = double(path.targetInfo.refreshRate.Numerator) / double(path.targetInfo.refreshRate.Denominator);
        }
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        target.header.size = sizeof(target);
        target.header.adapterId = path.targetInfo.adapterId;
        target.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS)
        {
          for (const wchar_t *c = target.monitorFriendlyDeviceName; *c; ++c)
          {
            e.name += *c >= 32 && *c < 127 ? char(*c) : '?';
          }
        }
      }
      return out;
    }

    // One screen from its HMONITOR; `extras` from QueryExtras. The index is filled by the caller.
    Screen_Thu03Dec Read(HMONITOR monitor, const std::map<std::wstring, Extra> &extras)
    {
      Screen_Thu03Dec s;
      MONITORINFOEXW info{};
      info.cbSize = sizeof(info);
      if (!monitor || !GetMonitorInfoW(monitor, &info))
      {
        return s;
      }
      s.monitor = monitor;
      s.device = info.szDevice;
      s.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
      s.width = uint32_t(info.rcMonitor.right - info.rcMonitor.left);
      s.height = uint32_t(info.rcMonitor.bottom - info.rcMonitor.top);
      DEVMODEW mode{};
      mode.dmSize = sizeof(mode);
      if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode))
      {
        s.width = mode.dmPelsWidth;
        s.height = mode.dmPelsHeight;
        s.hz_whole = mode.dmDisplayFrequency > 1 ? uint32_t(mode.dmDisplayFrequency) : 0;
      }
      s.hz = double(s.hz_whole);
      if (const auto it = extras.find(s.device); it != extras.end())
      {
        s.name = it->second.name;
        // The signal's exact rate, when it agrees with the mode's whole number (119.88 for 119 or 120).
        if (it->second.hz > 1.0 && (s.hz_whole == 0 || std::abs(it->second.hz - double(s.hz_whole)) < 1.5))
        {
          s.hz = it->second.hz;
        }
      }
      if (s.name.empty())
      {
        s.name = "Display"; // a laptop's own panel and some TVs report no name
      }
      return s;
    }

    BOOL CALLBACK Collect(HMONITOR monitor, HDC, LPRECT, LPARAM out)
    {
      reinterpret_cast<std::vector<HMONITOR> *>(out)->push_back(monitor);
      return TRUE;
    }

    std::string Narrow(const std::wstring &w)
    {
      std::string out;
      for (wchar_t c : w)
      {
        out += c >= 32 && c < 127 ? char(c) : '?';
      }
      return out;
    }

    std::string Describe(const Screen_Thu03Dec &s)
    {
      if (s.device.empty())
      {
        return "an unknown screen";
      }
      return fmt::format("screen {}: {}, {}x{}, {:.3f} Hz{} [{}]", s.index, s.name, s.width, s.height, s.hz,
                         s.primary ? " (primary)" : "", Narrow(s.device));
    }

    // The watcher's state. Never destroyed: the watcher thread is detached and may outlive static destruction.
    struct State
    {
      std::mutex lock;
      Screen_Thu03Dec current; // under lock
      std::atomic<double> hz{0.0};
      std::atomic<uint32_t> generation{0};
      std::atomic<HWND> window{nullptr};
      std::atomic<bool> run{false};
      std::atomic<bool> started{false};
    };

    State &S()
    {
      static State *const s = new State;
      return *s;
    }

    void Store(const Screen_Thu03Dec &s)
    {
      State &st = S();
      {
        std::lock_guard<std::mutex> hold(st.lock);
        st.current = s;
      }
      st.hz.store(s.hz, std::memory_order_relaxed);
      st.generation.fetch_add(1, std::memory_order_relaxed);
    }

    // Once a second: which screen is the window on, and is that screen's mode still the one last read. Two or three
    // cheap read-only calls on this thread only; the full read (QueryDisplayConfig) runs only after a change.
    void Watch()
    {
      State &st = S();
      while (st.run.load(std::memory_order_relaxed))
      {
        for (int i = 0; i < 10 && st.run.load(std::memory_order_relaxed); ++i)
        {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        const HWND window = st.window.load(std::memory_order_relaxed);
        if (!window || !IsWindow(window) || !st.run.load(std::memory_order_relaxed))
        {
          continue;
        }
        const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        if (!monitor)
        {
          continue;
        }
        Screen_Thu03Dec last;
        {
          std::lock_guard<std::mutex> hold(st.lock);
          last = st.current;
        }
        bool changed = monitor != last.monitor;
        if (!changed)
        {
          DEVMODEW mode{};
          mode.dmSize = sizeof(mode);
          changed = EnumDisplaySettingsW(last.device.c_str(), ENUM_CURRENT_SETTINGS, &mode) &&
                    (mode.dmPelsWidth != last.width || mode.dmPelsHeight != last.height ||
                     (mode.dmDisplayFrequency > 1 ? uint32_t(mode.dmDisplayFrequency) : 0u) != last.hz_whole);
        }
        if (!changed)
        {
          continue;
        }
        const Screen_Thu03Dec now = OfMonitor_Thu03Dec(monitor);
        if (now.device.empty())
        {
          continue; // the screen is going away: read again next second
        }
        Store(now);
        if (now.device == last.device)
        {
          REXLOG_INFO("pdz_screen: the game window's screen changed its mode: {} (it was {}x{}, {:.3f} Hz)",
                      Describe(now), last.width, last.height, last.hz);
        }
        else
        {
          REXLOG_INFO("pdz_screen: the game window is now on {} (it was on {})", Describe(now), Describe(last));
        }
      }
    }
  } // namespace

  std::vector<Screen_Thu03Dec> List_Thu03Dec()
  {
    std::vector<HMONITOR> monitors;
    EnumDisplayMonitors(nullptr, nullptr, Collect, reinterpret_cast<LPARAM>(&monitors));
    const auto extras = QueryExtras();
    std::vector<Screen_Thu03Dec> out;
    // The primary screen first, then the others in Windows' order: the order the SDK's window counts `monitor` in.
    for (int pass = 0; pass < 2; ++pass)
    {
      for (HMONITOR m : monitors)
      {
        Screen_Thu03Dec s = Read(m, extras);
        if (s.device.empty() || s.primary != (pass == 0))
        {
          continue;
        }
        s.index = int(out.size()) + 1;
        out.push_back(std::move(s));
      }
    }
    return out;
  }

  Screen_Thu03Dec OfMonitor_Thu03Dec(void *monitor)
  {
    for (Screen_Thu03Dec &s : List_Thu03Dec())
    {
      if (s.monitor == monitor)
      {
        return s;
      }
    }
    return Read(static_cast<HMONITOR>(monitor), QueryExtras()); // not in the list (index 0)
  }

  Screen_Thu03Dec Chosen_Thu03Dec()
  {
    std::vector<Screen_Thu03Dec> all = List_Thu03Dec();
    if (all.empty())
    {
      return {};
    }
    const int want = std::atoi(rex::cvar::GetFlagByName("monitor").c_str());
    return want >= 1 && size_t(want) <= all.size() ? all[size_t(want) - 1] : all[0];
  }

  void *StartupMonitor_Thu03Dec()
  {
    const HWND window = S().window.load(std::memory_order_relaxed);
    if (window && IsWindow(window))
    {
      if (const HMONITOR m = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST))
      {
        return m;
      }
    }
    if (void *m = Chosen_Thu03Dec().monitor)
    {
      return m;
    }
    return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  }

  void Attach_Thu03Dec(rex::ui::Window *window)
  {
    State &st = S();
    const HWND hwnd = window ? static_cast<HWND>(window->GetNativeWindowHandle()) : nullptr;
    if (!hwnd)
    {
      REXLOG_WARN("pdz_screen: no game window to watch: the screen it is on is not followed");
      return;
    }
    st.window.store(hwnd, std::memory_order_relaxed);
    const Screen_Thu03Dec now = OfMonitor_Thu03Dec(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
    const Screen_Thu03Dec chosen = Chosen_Thu03Dec();
    Store(now);
    const std::string setting = rex::cvar::GetFlagByName("monitor");
    if (now.device == chosen.device)
    {
      REXLOG_INFO("pdz_screen: the game window opened on {}: the Monitor row's choice (monitor = {})", Describe(now),
                  setting);
    }
    else
    {
      REXLOG_WARN("pdz_screen: the game window opened on {}, but the Monitor row chose {} (monitor = {})",
                  Describe(now), Describe(chosen), setting);
    }
    if (!st.started.exchange(true))
    {
      st.run.store(true, std::memory_order_relaxed);
      std::thread(Watch).detach();
    }
  }

  void Detach_Thu03Dec()
  {
    State &st = S();
    st.run.store(false, std::memory_order_relaxed);
    st.window.store(nullptr, std::memory_order_relaxed);
  }

  Screen_Thu03Dec Current_Thu03Dec()
  {
    State &st = S();
    {
      std::lock_guard<std::mutex> hold(st.lock);
      if (!st.current.device.empty())
      {
        return st.current;
      }
    }
    return Chosen_Thu03Dec();
  }

  double CurrentHz_Thu03Dec() { return S().hz.load(std::memory_order_relaxed); }

  uint32_t Generation_Thu03Dec() { return S().generation.load(std::memory_order_relaxed); }
} // namespace pdz::window_screen
