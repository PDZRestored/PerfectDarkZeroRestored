// PDZ Restored: the setup window (setup_window.h), drawn in the theme (theme.h, 2026-11-04).
#include "setup_window.h"

#include "theme.h"

#include <commctrl.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <thread>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>

// Sun 22 Nov: the renderer's progress window opened over the game window (after a new build, ~2 s after the game
// window), took the focus with SetForegroundWindow and an exclusive-fullscreen game was minimised until clicked.
// Tue 24 Nov: 0.9.4 showed the progress box over the game window and went on normally. What broke it afterwards was
// not the box: the settings file reload after the setup applied the fullscreen mode a second time while the box had
// the focus, and the fullscreen window minimised itself on the focus loss. Both are fixed in the SDK since Sun 22 Nov
// (pdz_fix_fullscreen_no_minimize, an unchanged mode is not applied again), so the box can be shown again.
REXCVAR_DEFINE_BOOL(pdz_progress_box_above_game, true, "Setup",
                    "While the renderer's progress box shows over an open game window it is kept above that window "
                    "(a topmost window, raised again whenever something covers it) and shown without taking the "
                    "focus from the game. false = as the first 1.0.2 build (the box took the focus and could end up "
                    "behind the game window)");
REXCVAR_DEFINE_BOOL(pdz_progress_box_over_game, true, "Setup",
                    "The renderer's progress box (compiling shaders, the pipelines) is shown as in 0.9.4, also while "
                    "the game window is open; when it closes the game window gets the focus back. false = no box "
                    "over the game window (the small note of pdz_progress_note_over_game instead)");
REXCVAR_DEFINE_BOOL(pdz_fix_progress_over_game, true, "Setup",
                    "No progress window while the game window is open (it took the focus from the game); the work "
                    "runs with the game window's messages handled. false = the progress window as before");

// Mon 23 Nov night (1.0.1): with no window at all the game window stayed black for 4 to 5 s on the first start after
// an update. Now a small note is shown over the game window that cannot take the focus: a popup owned by the game
// window, created and shown without activation (WS_EX_NOACTIVATE, SW_SHOWNOACTIVATE), never made the foreground
// window, with no button, and clicks pass through it. The game window keeps the focus, so nothing minimises it.
REXCVAR_DEFINE_BOOL(pdz_progress_note_over_game, true, "Setup",
                    "While the renderer is prepared with the game window open (the first start after an update), a "
                    "small 'preparing' note is shown over the game window that never takes the focus (needs "
                    "pdz_fix_progress_over_game). false = no note, a black game window meanwhile (1.0.0)");

// Mon 21 Dec (the owner 09:18): four windows one after the other at the start (settings, shaders, renderer, path tracing).
REXCVAR_DEFINE_BOOL(pdz_one_loading_box_Mon21Dec, true, "Setup",
                    "One loading box from the settings window to the game's first picture: one bar, each stage named, the "
                    "same window all the time, and everything that must be prepared is done before the game starts. "
                    "false = a window for each stage, and Rare's pipelines made during the intro, as before");
REXCVAR_DEFINE_STRING(pdz_one_loading_box_pictures_Mon21Dec, "", "Setup",
                      "Testing only: a folder the loading box writes a picture of itself into, once a stage");

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")

namespace pdz::setup_ui
{
  namespace
  {
    constexpr int kIdCancel = 101;
    constexpr UINT_PTR kTimer = 1;

    struct Ui
    {
      State *state = nullptr;
      HWND window = nullptr, button = nullptr;
      theme::Fonts fonts;
      int dpi = 96;
      std::wstring line1, line2;
      double progress = 0.0;
      int marquee = 0;
      bool cancelled = false;
      int px(int v) const { return MulDiv(v, dpi, 96); }
    };

    void Refresh(Ui &ui)
    {
      std::wstring l1, l2;
      double p = 0.0;
      {
        std::lock_guard<std::mutex> lock(ui.state->mutex);
        l1 = ui.state->line1;
        l2 = ui.state->line2;
        p = ui.state->progress;
      }
      const bool changed = l1 != ui.line1 || l2 != ui.line2 || p != ui.progress || p < 0.0;
      ui.line1 = l1;
      ui.line2 = l2;
      ui.progress = p;
      if (p < 0.0)
      {
        ui.marquee += ui.px(8);
      }
      if (changed)
      {
        InvalidateRect(ui.window, nullptr, FALSE);
      }
    }

    void Paint(Ui &ui, HDC target)
    {
      RECT rc;
      GetClientRect(ui.window, &rc);
      // Double-buffered: the bar moves every 50 ms.
      HDC dc = CreateCompatibleDC(target);
      HBITMAP bmp = CreateCompatibleBitmap(target, rc.right, rc.bottom);
      HGDIOBJ old = SelectObject(dc, bmp);
      theme::FillRect(dc, rc, theme::kBackground);
      const int x = ui.px(28), w = rc.right - ui.px(56);
      theme::DrawTitle(dc, RECT{x, ui.px(20), rc.right, ui.px(56)}, ui.fonts.title, ui.dpi);
      theme::Text(dc, ui.line1, RECT{x, ui.px(70), x + w, ui.px(94)}, ui.fonts.body_bold, theme::kText,
                  DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
      theme::DrawProgress(dc, RECT{x, ui.px(102), x + w, ui.px(120)}, ui.progress, ui.progress < 0.0 ? ui.marquee : -1,
                          ui.dpi);
      theme::Text(dc, ui.line2, RECT{x, ui.px(128), x + w, ui.px(150)}, ui.fonts.note, theme::kTextDim,
                  DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS);
      RECT footer{0, rc.bottom - ui.px(68), rc.right, rc.bottom};
      theme::FillRect(dc, footer, theme::kSideBar);
      theme::FillRect(dc, RECT{0, footer.top, rc.right, footer.top + 1}, theme::kBorder);
      BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
      SelectObject(dc, old);
      DeleteObject(bmp);
      DeleteDC(dc);
    }

    void Cancel(Ui &ui)
    {
      ui.state->cancel = true; // the worker stops; the window closes when it has
      ui.cancelled = true;
      EnableWindow(ui.button, FALSE);
      InvalidateRect(ui.button, nullptr, FALSE);
    }

    LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
      Ui *ui = reinterpret_cast<Ui *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      switch (msg)
      {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
      {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (ui)
        {
          Paint(*ui, dc);
        }
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_DRAWITEM:
        if (ui)
        {
          const DRAWITEMSTRUCT *di = reinterpret_cast<const DRAWITEMSTRUCT *>(lp);
          theme::FillRect(di->hDC, di->rcItem, theme::kSideBar);
          theme::DrawButton(di->hDC, di->rcItem, theme::ButtonStyle::kSecondary, L"Cancel", ui->fonts, ui->dpi, false,
                            theme::IsHot(di->hwndItem), (di->itemState & ODS_SELECTED) != 0,
                            (di->itemState & ODS_FOCUS) != 0, ui->cancelled);
          return TRUE;
        }
        break;
      case WM_TIMER:
        if (ui)
        {
          Refresh(*ui);
          if (theme::PollController(hwnd) == VK_ESCAPE)
          {
            Cancel(*ui);
          }
        }
        return 0;
      case WM_COMMAND:
        if (ui && LOWORD(wp) == kIdCancel)
        {
          Cancel(*ui);
        }
        return 0;
      case WM_CLOSE:
        if (ui)
        {
          Cancel(*ui);
        }
        return 0;
      default:
        break;
      }
      return DefWindowProcW(hwnd, msg, wp, lp);
    }

    // Mon 23 Nov night (pdz_progress_note_over_game): the note's own window procedure: painted in the theme, never
    // activated, transparent to the mouse.
    void PaintNote(Ui &ui, HDC target)
    {
      RECT rc;
      GetClientRect(ui.window, &rc);
      HDC dc = CreateCompatibleDC(target);
      HBITMAP bmp = CreateCompatibleBitmap(target, rc.right, rc.bottom);
      HGDIOBJ old = SelectObject(dc, bmp);
      theme::FillRect(dc, rc, theme::kBackground);
      theme::FillRect(dc, RECT{0, 0, rc.right, 1}, theme::kBorder);
      theme::FillRect(dc, RECT{0, rc.bottom - 1, rc.right, rc.bottom}, theme::kBorder);
      theme::FillRect(dc, RECT{0, 0, 1, rc.bottom}, theme::kBorder);
      theme::FillRect(dc, RECT{rc.right - 1, 0, rc.right, rc.bottom}, theme::kBorder);
      const int x = ui.px(28), w = rc.right - ui.px(56);
      theme::DrawTitle(dc, RECT{x, ui.px(20), rc.right, ui.px(56)}, ui.fonts.title, ui.dpi);
      theme::Text(dc, ui.line1, RECT{x, ui.px(70), x + w, ui.px(94)}, ui.fonts.body_bold, theme::kText,
                  DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
      theme::DrawProgress(dc, RECT{x, ui.px(102), x + w, ui.px(120)}, ui.progress, ui.progress < 0.0 ? ui.marquee : -1,
                          ui.dpi);
      theme::Text(dc, ui.line2, RECT{x, ui.px(128), x + w, ui.px(150)}, ui.fonts.note, theme::kTextDim,
                  DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS);
      BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
      SelectObject(dc, old);
      DeleteObject(bmp);
      DeleteDC(dc);
    }

    LRESULT CALLBACK NoteProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
      Ui *ui = reinterpret_cast<Ui *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      switch (msg)
      {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
      {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (ui)
        {
          PaintNote(*ui, dc);
        }
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
      case WM_NCHITTEST:
        return HTTRANSPARENT;
      default:
        break;
      }
      return DefWindowProcW(hwnd, msg, wp, lp);
    }

    // TestCapture: from then on each progress window writes itself once into this folder: setup_progress.bmp (the
    // sample), then setup_progress_1.bmp, _2... (the real ones: the disc copy, the shader translation after the
    // settings window).
    std::filesystem::path g_capture_folder;
    int g_capture_count = 0;
  } // namespace

  HWND GameWindow()
  {
    HWND found = nullptr;
    EnumWindows(
        [](HWND w, LPARAM p) -> BOOL {
          DWORD pid = 0;
          GetWindowThreadProcessId(w, &pid);
          wchar_t cls[64] = {};
          if (pid == GetCurrentProcessId() && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == nullptr &&
              GetClassNameW(w, cls, 64) > 0 && std::wstring(cls) == L"SDL_app")
          {
            *reinterpret_cast<HWND *>(p) = w;
            return FALSE;
          }
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
  }

  // ---- the one loading box (setup_window.h) ----
  namespace
  {
    struct OneBox
    {
      std::mutex mutex;             // all but the atomics
      State *work = nullptr;        // the running RunWithProgress's state
      std::wstring name;            // the stage's name for the player
      double from = 0.0, to = 0.0, shown = 0.0, typical_s = 5.0;
      DWORD opened = 0, stage_at = 0;
      int stages = 0;
      std::atomic<bool> open{false}, close{false}, last_stage{false};
      std::atomic<DWORD> last_at{0};
      HANDLE ended = nullptr;       // the box's thread has destroyed its window
    };
    OneBox &Box()
    {
      static OneBox *b = new OneBox(); // never destroyed: its thread may outlive the exit
      return *b;
    }

    std::string Narrow(const std::wstring &w) { return std::string(w.begin(), w.end()); }

    // The box's own state, from the stage and the work running in it. Returns whether that work can be cancelled.
    bool BoxState(State &own)
    {
      OneBox &b = Box();
      std::lock_guard<std::mutex> lock(b.mutex);
      std::wstring line = b.name, line2 = L"The first start, and the first after an update, takes longer than the others.";
      double part = 0.9 * (1.0 - std::exp(-double(GetTickCount() - b.stage_at) / 1000.0 / b.typical_s));
      bool can_cancel = false;
      if (b.work)
      {
        std::lock_guard<std::mutex> work(b.work->mutex);
        if (!b.work->line1.empty())
        {
          line = b.work->line1;
        }
        if (!b.work->line2.empty())
        {
          line2 = b.work->line2;
        }
        part = std::max(part, std::clamp(b.work->progress, 0.0, 1.0));
        can_cancel = b.work->can_cancel;
        if (own.cancel)
        {
          b.work->cancel = true;
        }
      }
      b.shown = std::max(b.shown, b.from + (b.to - b.from) * part); // never backwards
      std::lock_guard<std::mutex> mine(own.mutex);
      own.line1 = line;
      own.line2 = line2;
      own.progress = b.shown;
      return can_cancel;
    }

    void BoxThread()
    {
      OneBox &b = Box();
      HINSTANCE inst = GetModuleHandleW(nullptr);
      WNDCLASSW wc{};
      wc.lpfnWndProc = Proc;
      wc.hInstance = inst;
      wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
      wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
      wc.lpszClassName = L"PDZRestoredLoading";
      RegisterClassW(&wc);
      State own;
      Ui ui;
      ui.state = &own;
      ui.dpi = theme::ScreenDpi();
      BoxState(own);
      RECT wr{0, 0, ui.px(560), ui.px(232)};
      const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
      AdjustWindowRect(&wr, style, FALSE);
      ui.window = CreateWindowExW(0, L"PDZRestoredLoading", L"PDZ Restored: loading", style,
                                  (GetSystemMetrics(SM_CXSCREEN) - (wr.right - wr.left)) / 2,
                                  (GetSystemMetrics(SM_CYSCREEN) - (wr.bottom - wr.top)) / 2, wr.right - wr.left,
                                  wr.bottom - wr.top, nullptr, nullptr, inst, nullptr);
      if (ui.window)
      {
        SetWindowLongPtrW(ui.window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ui));
        theme::ThemeTitleBar(ui.window);
        ui.fonts = theme::MakeFonts(ui.dpi);
        RECT rc{};
        GetClientRect(ui.window, &rc);
        const int bw = ui.px(112), bh = ui.px(40);
        ui.button = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_TABSTOP | BS_OWNERDRAW,
                                    rc.right - ui.px(28) - bw, rc.bottom - ui.px(68) + (ui.px(68) - bh) / 2, bw, bh,
                                    ui.window, reinterpret_cast<HMENU>(INT_PTR(kIdCancel)), inst, nullptr);
        theme::EnableHover(ui.button);
        ShowWindow(ui.window, SW_SHOWNORMAL);
        SetForegroundWindow(ui.window);
        SetTimer(ui.window, kTimer, 50, nullptr);
      }
      bool button = false, over_game = false;
      uint32_t raised = 0;
      std::wstring last_name;
      DWORD capture_at = 0;
      int captures = 0;
      while (!b.close)
      {
        const bool can_cancel = BoxState(own);
        if (!can_cancel && (own.cancel || ui.cancelled)) // nothing here stops for it: the next Cancel starts afresh
        {
          own.cancel = false;
          ui.cancelled = false;
          EnableWindow(ui.button, TRUE);
        }
        if (ui.window)
        {
          if (can_cancel != button)
          {
            button = can_cancel;
            ShowWindow(ui.button, button ? SW_SHOWNA : SW_HIDE);
          }
          // Over the game window once that is there: above it without taking its focus (as pdz_progress_box_above_game)
          if (const HWND game = GameWindow())
          {
            RECT r{};
            GetWindowRect(ui.window, &r);
            const HWND at = WindowFromPoint(POINT{(r.left + r.right) / 2, r.top + (r.bottom - r.top) / 3});
            if (!over_game || (at == game || GetAncestor(at, GA_ROOT) == game))
            {
              raised += over_game ? 1u : 0u;
              over_game = true;
              SetWindowPos(ui.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
          }
          if (const std::string folder = REXCVAR_GET(pdz_one_loading_box_pictures_Mon21Dec); !folder.empty())
          {
            std::wstring name;
            {
              std::lock_guard<std::mutex> lock(b.mutex);
              name = b.name;
            }
            if (name != last_name)
            {
              last_name = name;
              capture_at = GetTickCount() + 250;
            }
            if (capture_at && int32_t(GetTickCount() - capture_at) >= 0)
            {
              capture_at = 0;
              theme::CaptureWindow(ui.window, (std::filesystem::path(folder) / fmt::format("loading_{}.bmp", ++captures)).wstring());
            }
          }
        }
        // the game never drew (it stopped on a message, or runs without our renderer): not over it for ever
        if (b.last_stage && GetTickCount() - b.last_at > 30000)
        {
          std::thread([] { LoadingBoxClose("no picture of the game for 30 s"); }).detach();
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 30, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
          if (!ui.window || !IsDialogMessageW(ui.window, &msg))
          {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
          }
        }
      }
      if (ui.window)
      {
        KillTimer(ui.window, kTimer);
        const HWND game = GameWindow();
        const bool had_focus = GetForegroundWindow() == ui.window;
        if (had_focus && game)
        {
          SetForegroundWindow(game); // from our own box only: another program keeps its focus
        }
        SetWindowLongPtrW(ui.window, GWLP_USERDATA, 0);
        DestroyWindow(ui.window);
        theme::FreeFonts(ui.fonts);
        REXLOG_INFO("pdz_one_loading_box: the box's window is gone (put above the game window again {} time(s); it {} the "
                    "focus; the game window is {})",
                    raised, had_focus ? "had" : "did not have", !game ? "not there" : IsIconic(game) ? "MINIMISED" : "not minimised");
      }
      SetEvent(b.ended);
    }
  } // namespace

  bool LoadingBoxOn() { return REXCVAR_GET(pdz_one_loading_box_Mon21Dec); }
  bool LoadingBoxIsOpen() { return Box().open; }

  void LoadingBoxOpen()
  {
    OneBox &b = Box();
    if (!LoadingBoxOn() || b.open)
    {
      return;
    }
    b.name = L"Starting";
    b.opened = b.stage_at = GetTickCount();
    b.shown = b.from = b.to = 0.0;
    b.close = false;
    b.last_stage = false;
    b.ended = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    b.open = true;
    std::thread(BoxThread).detach();
    REXLOG_INFO("pdz_one_loading_box: opened (pdz_one_loading_box_Mon21Dec): one box from here to the game's first picture");
  }

  void LoadingBoxStage(double from, double to, const std::wstring &name, double typical_s)
  {
    OneBox &b = Box();
    if (!b.open)
    {
      return;
    }
    std::lock_guard<std::mutex> lock(b.mutex);
    const DWORD now = GetTickCount();
    REXLOG_INFO("pdz_one_loading_box: stage '{}' took {:.1f} s; now '{}' ({:.1f} s after the box opened)", Narrow(b.name),
                (now - b.stage_at) / 1000.0, Narrow(name), (now - b.opened) / 1000.0);
    b.name = name;
    b.from = from;
    b.to = to;
    b.typical_s = typical_s;
    b.stage_at = now;
    if (to >= 1.0)
    {
      b.last_at = now;
      b.last_stage = true;
    }
  }

  void LoadingBoxClose(const char *why)
  {
    OneBox &b = Box();
    if (!b.open.exchange(false))
    {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(b.mutex);
      const DWORD now = GetTickCount();
      REXLOG_INFO("pdz_one_loading_box: stage '{}' took {:.1f} s; closed: {}; {:.1f} s in all", Narrow(b.name),
                  (now - b.stage_at) / 1000.0, why, (now - b.opened) / 1000.0);
    }
    b.close = true;
  }

  void LoadingBoxFirstPicture()
  {
    if (Box().open)
    {
      LoadingBoxClose("the game's first picture");
    }
  }

  namespace
  {
    // RunWithProgress while the one box is open: the work on a worker, shown in the box; this thread (the game window's)
    // keeps handling its messages.
    void RunInBox(State &state, const std::function<void(State &)> &work)
    {
      OneBox &b = Box();
      {
        std::lock_guard<std::mutex> lock(b.mutex);
        b.work = &state;
      }
      std::thread worker([&] {
        work(state);
        std::lock_guard<std::mutex> lock(state.mutex);
        state.done = true;
      });
      for (;;)
      {
        {
          std::lock_guard<std::mutex> lock(state.mutex);
          if (state.done)
          {
            break;
          }
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
      }
      worker.join();
      std::lock_guard<std::mutex> lock(b.mutex);
      b.work = nullptr;
      b.shown = std::max(b.shown, b.to);
    }
  } // namespace

  bool RunWithProgress(const std::wstring &title, State &state, const std::function<void(State &)> &work)
  {
    if (LoadingBoxIsOpen())
    {
      RunInBox(state, work);
      return true;
    }
    if (!REXCVAR_GET(pdz_progress_box_over_game) && REXCVAR_GET(pdz_fix_progress_over_game) && GameWindow())
    {
      // The game window is open: no window over it. This thread keeps handling the game window's messages while the
      // work runs (a window left without them for 5 s is shown as Not Responding).
      const std::string name(title.begin(), title.end());
      HWND game = GameWindow();
      Ui note;
      note.state = &state;
      if (REXCVAR_GET(pdz_progress_note_over_game) && game)
      {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        static bool note_registered = false;
        if (!note_registered)
        {
          WNDCLASSW wc{};
          wc.lpfnWndProc = NoteProc;
          wc.hInstance = inst;
          wc.hbrBackground = nullptr;
          wc.lpszClassName = L"PDZRestoredSetupNote";
          note_registered = RegisterClassW(&wc) != 0;
        }
        note.dpi = theme::ScreenDpi();
        RECT gr{};
        GetWindowRect(game, &gr);
        const int w = note.px(560), h = note.px(170);
        note.window = note_registered
                          ? CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"PDZRestoredSetupNote",
                                            title.c_str(), WS_POPUP, gr.left + ((gr.right - gr.left) - w) / 2,
                                            gr.top + ((gr.bottom - gr.top) - h) / 2, w, h, game, nullptr, inst, nullptr)
                          : nullptr;
        if (note.window)
        {
          SetWindowLongPtrW(note.window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&note));
          note.fonts = theme::MakeFonts(note.dpi);
          Refresh(note);
          ShowWindow(note.window, SW_SHOWNOACTIVATE);
          SetWindowPos(note.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
          UpdateWindow(note.window);
        }
      }
      const HWND fg_before = GetForegroundWindow();
      REXLOG_INFO("pdz_setup: '{}': {} (the game window is open; a window that takes the focus would take it from the "
                  "game); the foreground window is {} now",
                  name,
                  note.window ? "a note over the game window that never takes the focus (pdz_progress_note_over_game)"
                              : "no progress window",
                  fg_before == game ? "the game window" : "another window");
      std::thread worker([&] {
        work(state);
        std::lock_guard<std::mutex> lock(state.mutex);
        state.done = true;
      });
      for (;;)
      {
        {
          std::lock_guard<std::mutex> lock(state.mutex);
          if (state.done)
          {
            break;
          }
        }
        if (note.window)
        {
          Refresh(note);
          UpdateWindow(note.window);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
      }
      worker.join();
      if (note.window)
      {
        const HWND fg_after = GetForegroundWindow();
        game = GameWindow();
        REXLOG_INFO("pdz_setup: '{}': the note is closed; while it showed the foreground window {}; the game window is "
                    "{} and {} the foreground window now",
                    name, fg_before == fg_after ? "did not change" : "changed",
                    game && IsIconic(game) ? "MINIMISED" : "not minimised", fg_after == game ? "is" : "is not");
        SetWindowLongPtrW(note.window, GWLP_USERDATA, 0);
        DestroyWindow(note.window);
        theme::FreeFonts(note.fonts);
      }
      return true;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered)
    {
      WNDCLASSW wc{};
      wc.lpfnWndProc = Proc;
      wc.hInstance = inst;
      wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
      wc.hbrBackground = nullptr;
      wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
      wc.lpszClassName = L"PDZRestoredSetup";
      registered = RegisterClassW(&wc) != 0;
    }
    Ui ui;
    ui.state = &state;
    ui.dpi = theme::ScreenDpi();
    RECT wr{0, 0, ui.px(560), ui.px(232)};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&wr, style, FALSE);
    ui.window = registered ? CreateWindowExW(0, L"PDZRestoredSetup", title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                                             wr.right - wr.left, wr.bottom - wr.top, nullptr, nullptr, inst, nullptr)
                           : nullptr;
    std::thread worker([&] {
      work(state);
      std::lock_guard<std::mutex> lock(state.mutex);
      state.done = true;
    });
    if (!ui.window)
    {
      worker.join();
      return false;
    }
    SetWindowLongPtrW(ui.window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ui));
    theme::ThemeTitleBar(ui.window);
    ui.fonts = theme::MakeFonts(ui.dpi);
    RECT rc{};
    GetClientRect(ui.window, &rc);
    const int bw = ui.px(112), bh = ui.px(40);
    ui.button = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                rc.right - ui.px(28) - bw, rc.bottom - ui.px(68) + (ui.px(68) - bh) / 2, bw, bh,
                                ui.window, reinterpret_cast<HMENU>(INT_PTR(kIdCancel)), inst, nullptr);
    theme::EnableHover(ui.button);
    // Centred on the primary monitor.
    GetWindowRect(ui.window, &wr);
    SetWindowPos(ui.window, nullptr, (GetSystemMetrics(SM_CXSCREEN) - (wr.right - wr.left)) / 2,
                 (GetSystemMetrics(SM_CYSCREEN) - (wr.bottom - wr.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    // pdz_progress_box_above_game (Tue 24 Nov): the play log of the first 1.0.2 build said the box "WAS NOT the top
    // window at its place" over a fullscreen game. Over an open game window the box is a topmost window, shown
    // without activation: the game keeps the focus (nothing for a fullscreen window to react to) and the box stays
    // in front; it is raised again in the loop below whenever something covers it.
    const bool above_game = GameWindow() != nullptr && REXCVAR_GET(pdz_progress_box_above_game);
    if (above_game)
    {
      SetWindowPos(ui.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      ShowWindow(ui.window, SW_SHOWNOACTIVATE);
    }
    else
    {
      ShowWindow(ui.window, SW_SHOWNORMAL);
      SetForegroundWindow(ui.window);
      SetFocus(ui.button);
    }
    SetTimer(ui.window, kTimer, 50, nullptr);
    Refresh(ui);
    const DWORD started = GetTickCount();
    // pdz_progress_box_over_game: was the game window open under the box, and is the box really the top window?
    const HWND game_under = GameWindow();
    bool top_checked = false, box_on_top = false, minimised_seen = false;
    uint32_t top_checks = 0, top_yes = 0, raised = 0;
    DWORD top_last = started;
    std::wstring capture_path;
    if (!g_capture_folder.empty())
    {
      capture_path = (g_capture_folder / (g_capture_count == 0 ? std::wstring(L"setup_progress.bmp")
                                                                 : L"setup_progress_" + std::to_wstring(g_capture_count) +
                                                                       L".bmp"))
                         .wstring();
      ++g_capture_count;
    }
    for (;;)
    {
      {
        std::lock_guard<std::mutex> lock(state.mutex);
        if (state.done)
        {
          break;
        }
      }
      if (!capture_path.empty() && GetTickCount() - started > 700)
      {
        theme::CaptureWindow(ui.window, capture_path);
        capture_path.clear();
      }
      if (game_under)
      {
        minimised_seen = minimised_seen || IsIconic(game_under) != 0;
        if (!top_checked && GetTickCount() - started > 500)
        {
          top_checked = true;
          RECT box{};
          GetWindowRect(ui.window, &box);
          const POINT centre{(box.left + box.right) / 2, box.top + (box.bottom - box.top) / 3};
          const HWND at = WindowFromPoint(centre);
          box_on_top = at == ui.window || (at && GetAncestor(at, GA_ROOT) == ui.window);
        }
        if (above_game && GetTickCount() - top_last >= 200)
        {
          top_last = GetTickCount();
          RECT box{};
          GetWindowRect(ui.window, &box);
          const POINT centre{(box.left + box.right) / 2, box.top + (box.bottom - box.top) / 3};
          const HWND at = WindowFromPoint(centre);
          const bool top = at == ui.window || (at && GetAncestor(at, GA_ROOT) == ui.window);
          ++top_checks;
          top_yes += top ? 1u : 0u;
          if (!top)
          {
            ++raised;
            SetWindowPos(ui.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
          }
        }
      }
      MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
      {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
        {
          Cancel(ui);
          continue;
        }
        if (!IsDialogMessageW(ui.window, &msg))
        {
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
      }
    }
    worker.join();
    KillTimer(ui.window, kTimer);
    SetWindowLongPtrW(ui.window, GWLP_USERDATA, 0);
    const bool box_had_focus = GetForegroundWindow() == ui.window;
    DestroyWindow(ui.window);
    theme::FreeFonts(ui.fonts);
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
    {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (game_under && IsWindow(game_under))
    {
      // The game window gets the focus back, but only from our own box: if the player switched to another program
      // meanwhile, that program keeps it. Never restored from a minimised state here (it is not minimised: the log
      // line says so if that ever changes).
      if (box_had_focus)
      {
        SetForegroundWindow(game_under);
        SetActiveWindow(game_under);
        SetFocus(game_under);
      }
      const std::string name(title.begin(), title.end());
      REXLOG_INFO("pdz_setup: '{}': the progress box was shown over the game window for {} ms (as in 0.9.4, "
                  "pdz_progress_box_over_game); it {} the top window at its place; the game window was {} while it "
                  "showed, is {} now and {} the foreground window ({}){}",
                  name, GetTickCount() - started,
                  !top_checked ? "closed before the check of whether it was" : box_on_top ? "was" : "WAS NOT",
                  minimised_seen ? "MINIMISED at some point" : "never minimised",
                  IsIconic(game_under) ? "MINIMISED" : "not minimised",
                  GetForegroundWindow() == game_under ? "is" : "is not",
                  box_had_focus ? "the box had the focus when it closed" : "another window had the focus when it closed",
                  above_game ? fmt::format("; kept above the game without the focus (pdz_progress_box_above_game): the "
                                           "top window in {} of {} checks, raised again {} time(s)",
                                           top_yes, top_checks, raised)
                             : std::string());
    }
    return true;
  }

  int Error(const std::wstring &title, const std::wstring &text)
  {
    LoadingBoxClose("a message box");
    return theme::ShowMessage(nullptr, text, title, MB_ICONERROR, MB_OK);
  }

  void Info(const std::wstring &title, const std::wstring &text)
  {
    LoadingBoxClose("a message box");
    theme::ShowMessage(nullptr, text, title, MB_ICONINFORMATION, MB_OK);
  }

  bool AskOkCancel(const std::wstring &title, const std::wstring &text)
  {
    LoadingBoxClose("a message box");
    return theme::ShowMessage(nullptr, text, title, MB_ICONQUESTION, MB_OKCANCEL) == IDOK;
  }

  void TestCapture(const std::filesystem::path &folder, const std::wstring &title, const std::wstring &message_title,
                   const std::wstring &message)
  {
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    g_capture_folder = folder;
    g_capture_count = 0;
    State state;
    RunWithProgress(title, state, [](State &s) {
      {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.line1 = L"Preparing graphics";
        s.line2 = L"Making the shaders from your game files: about 10 seconds left";
        s.progress = 0.62;
      }
      Sleep(1200);
    });
    theme::CaptureNextMessageBox((folder / "setup_message.bmp").wstring());
    AskOkCancel(message_title, message);
  }

  bool PickFile(const std::wstring &title, const std::vector<std::pair<std::wstring, std::wstring>> &filters,
                std::filesystem::path &out)
  {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool picked = false;
    IFileOpenDialog *dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    {
      std::vector<COMDLG_FILTERSPEC> specs;
      for (const auto &[name, pattern] : filters)
      {
        specs.push_back({name.c_str(), pattern.c_str()});
      }
      dialog->SetTitle(title.c_str());
      if (!specs.empty())
      {
        dialog->SetFileTypes(UINT(specs.size()), specs.data());
      }
      DWORD options = 0;
      dialog->GetOptions(&options);
      dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
      if (SUCCEEDED(dialog->Show(nullptr)))
      {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)))
        {
          PWSTR path = nullptr;
          if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
          {
            out = path;
            picked = true;
            CoTaskMemFree(path);
          }
          item->Release();
        }
      }
      dialog->Release();
    }
    if (SUCCEEDED(init))
    {
      CoUninitialize();
    }
    return picked;
  }

  bool PickFolder(const std::wstring &title, std::filesystem::path &out)
  {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool picked = false;
    IFileOpenDialog *dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    {
      dialog->SetTitle(title.c_str());
      IShellItem *at = nullptr;
      if (!out.empty() && SUCCEEDED(SHCreateItemFromParsingName(out.c_str(), nullptr, IID_PPV_ARGS(&at))))
      {
        dialog->SetFolder(at);
        at->Release();
      }
      DWORD options = 0;
      dialog->GetOptions(&options);
      dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
      if (SUCCEEDED(dialog->Show(nullptr)))
      {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)))
        {
          PWSTR path = nullptr;
          if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
          {
            out = path;
            picked = true;
            CoTaskMemFree(path);
          }
          item->Release();
        }
      }
      dialog->Release();
    }
    if (SUCCEEDED(init))
    {
      CoUninitialize();
    }
    return picked;
  }
} // namespace pdz::setup_ui
