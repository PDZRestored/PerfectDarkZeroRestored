// The PC's screens (Fri 4 Dec 2026). See screens_Fri04Dec.h.
#include "screens_Fri04Dec.h"

#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <map>

#include <windows.h>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/window.h>

namespace pdz::screens
{
  namespace
  {
    struct Found
    {
      bool want_primary = true;
      std::vector<Screen> *out = nullptr;
    };
    BOOL CALLBACK OnMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM lp)
    {
      Found &f = *reinterpret_cast<Found *>(lp);
      MONITORINFOEXW info{};
      info.cbSize = sizeof(info);
      if (!GetMonitorInfoW(monitor, &info) || ((info.dwFlags & MONITORINFOF_PRIMARY) != 0) != f.want_primary)
      {
        return TRUE;
      }
      Screen s;
      s.device = info.szDevice;
      s.primary = f.want_primary;
      DEVMODEW m{};
      m.dmSize = sizeof(m);
      if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &m))
      {
        s.width = m.dmPelsWidth, s.height = m.dmPelsHeight, s.hz = m.dmDisplayFrequency;
      }
      f.out->push_back(s);
      return TRUE;
    }

    // device -> the screen's own name, as Windows' display settings show it
    std::map<std::wstring, std::wstring> Names()
    {
      std::map<std::wstring, std::wstring> names;
      UINT32 path_count = 0, mode_count = 0;
      if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS)
      {
        return names;
      }
      std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
      std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
      if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) !=
          ERROR_SUCCESS)
      {
        return names;
      }
      for (UINT32 i = 0; i < path_count; ++i)
      {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        target.header.size = sizeof(target);
        target.header.adapterId = paths[i].targetInfo.adapterId;
        target.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS &&
            DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS && target.monitorFriendlyDeviceName[0])
        {
          names.emplace(source.viewGdiDeviceName, target.monitorFriendlyDeviceName); // (a cloned pair: the first one)
        }
      }
      return names;
    }

    struct Window
    {
      DWORD pid = 0;
      HWND best = nullptr;
      LONG area = 0;
    };
    BOOL CALLBACK OnWindow(HWND hwnd, LPARAM lp)
    {
      Window &w = *reinterpret_cast<Window *>(lp);
      DWORD pid = 0;
      GetWindowThreadProcessId(hwnd, &pid);
      RECT rc;
      if (pid == w.pid && IsWindowVisible(hwnd) && GetClientRect(hwnd, &rc) && rc.right * rc.bottom > w.area)
      {
        w.area = rc.right * rc.bottom;
        w.best = hwnd;
      }
      return TRUE;
    }
  } // namespace

  std::vector<Screen> All()
  {
    std::vector<Screen> out;
    Found f{true, &out};
    EnumDisplayMonitors(nullptr, nullptr, OnMonitor, reinterpret_cast<LPARAM>(&f));
    f.want_primary = false;
    EnumDisplayMonitors(nullptr, nullptr, OnMonitor, reinterpret_cast<LPARAM>(&f));
    const auto names = Names();
    for (Screen &s : out)
    {
      if (auto it = names.find(s.device); it != names.end())
      {
        s.name = it->second;
      }
    }
    return out;
  }

  std::wstring Chosen()
  {
    std::vector<Screen> all;
    Found f{true, &all};
    EnumDisplayMonitors(nullptr, nullptr, OnMonitor, reinterpret_cast<LPARAM>(&f));
    f.want_primary = false;
    EnumDisplayMonitors(nullptr, nullptr, OnMonitor, reinterpret_cast<LPARAM>(&f));
    if (all.empty())
    {
      return {};
    }
    const int n = std::atoi(rex::cvar::GetFlagByName("monitor").c_str()); // 0 = the main screen, else counted from 1
    return all[n >= 1 && size_t(n) <= all.size() ? size_t(n - 1) : 0].device;
  }

  namespace
  {
    std::string &FitLine()
    {
      static std::string s;
      return s;
    }
  } // namespace

  void LogFit()
  {
    if (!FitLine().empty())
    {
      REXLOG_INFO("{}", FitLine());
    }
  }

  void FitWindow()
  {
    if (rex::cvar::GetFlagByName("fullscreen") != "false")
    {
      return;
    }
    const std::wstring device = Chosen();
    struct Wanted
    {
      const std::wstring &device;
      HMONITOR monitor = nullptr;
      RECT work{};
    } w{device};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, LPRECT, LPARAM lp) -> BOOL {
          Wanted &want = *reinterpret_cast<Wanted *>(lp);
          MONITORINFOEXW info{};
          info.cbSize = sizeof(info);
          if (GetMonitorInfoW(m, &info) && want.device == info.szDevice)
          {
            want.monitor = m;
            want.work = info.rcWork;
            return FALSE;
          }
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&w));
    UINT dpi_x = 96, dpi_y = 96;
    if (HMODULE shcore = w.monitor ? LoadLibraryW(L"shcore.dll") : nullptr)
    {
      using Fn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
      if (auto get = reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(shcore, "GetDpiForMonitor"))))
      {
        get(w.monitor, 0, &dpi_x, &dpi_y);
      }
    }
    uint32_t width = 0, height = 0;
    rex::ui::Window::ResolveConfiguredLogicalSize(width, height);
    // in scaled points, less the window's frame and title
    const double room_x = double(w.work.right - w.work.left) * 96.0 / double(dpi_x) - 16.0;
    const double room_y = double(w.work.bottom - w.work.top) * 96.0 / double(dpi_x) - 40.0;
    if (!w.monitor || dpi_x < 96 || width < 2 || height < 2 || room_x < 200.0 || room_y < 150.0)
    {
      return;
    }
    const double f = std::min(room_x / double(width), room_y / double(height));
    if (f >= 1.0)
    {
      return;
    }
    const uint32_t new_width = uint32_t(double(width) * f), new_height = uint32_t(double(height) * f);
    FitLine() = fmt::format("pdz_window: a {}x{} window doesn't fit the screen at {}% scaling: opened at {}x{} instead", width,
                            height, dpi_x * 100 / 96, new_width, new_height);
    rex::cvar::SetFlagByName("window_width", std::to_string(new_width));
    rex::cvar::SetFlagByName("window_height", std::to_string(new_height));
  }

  std::wstring OfGameWindow()
  {
    static HWND window = nullptr;
    if (!window || !IsWindow(window) || !IsWindowVisible(window))
    {
      Window w{GetCurrentProcessId()};
      EnumWindows(OnWindow, reinterpret_cast<LPARAM>(&w));
      window = w.best;
    }
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!window || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
    {
      return {};
    }
    return info.szDevice;
  }
} // namespace pdz::screens
