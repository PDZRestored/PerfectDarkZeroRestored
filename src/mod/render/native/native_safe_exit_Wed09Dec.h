// PDZ Wed 9 Dec 2026 (the owner's item 1 after the 11:24 hard lock: three nvlddmkm errors the second the game hard-exited
// with GPU work, Ray Reconstruction and Streamline still live): a SAFE EXIT before the process ends.
// pdz_safe_exit_Wed09Dec (on): at window close (the close button, Alt+F4, a quit, --pdz_test_exit_s) the game
//   1. stops new GPU work: no paint or present (rex::ui::Presenter::StopAllPresents), no command list run by the
//      native renderer, its picture copies or its copy queue (lists are still recorded, only the fences move on);
//   2. waits for every queue to finish (the direct queue the presenter shares, the copy queue);
//   3. closes Streamline (frame generation, Reflex) and Ray Reconstruction (NGX), with the GPU idle;
//   4. then the usual end (the title is terminated, the process exits).
// Each step writes a "pdz_safe_exit:" log line, flushed at once, so a hang names its step. The steps run on a helper
// thread; the window's thread waits for it at most pdz_safe_exit_timeout_ms_Wed09Dec and then ends as before.
#pragma once

#include <atomic>

namespace pdz::native::safeexit
{
  // True from the first step on (cheap).
  bool Closing();

  // Around every ExecuteCommandLists of the native renderer: `skip` is true once the exit has begun (the list must
  // not run; signal the fence only). The exit waits until no scope is open before it waits for the GPU.
  class SubmitScope
  {
  public:
    SubmitScope();
    ~SubmitScope();
    SubmitScope(const SubmitScope &) = delete;
    SubmitScope &operator=(const SubmitScope &) = delete;
    bool skip = false;
  };

  // The window's thread, as the window closes (perfectdarkzerorecomp_app.h OnWindowCloseRequested). Once.
  void Run(const char *why);
} // namespace pdz::native::safeexit
