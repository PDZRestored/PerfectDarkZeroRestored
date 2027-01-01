// Tue 15 Dec (night job, Part 1): the SWITCH AUDIT, a testing tool (off unless pdz_test_audit_Tue15Dec names a list file).
//
// Every switch that is on is tried off at one fixed view, standing still and at the end of a turn of fixed steps, and the
// finished picture is measured against the latest picture with everything on: no picture is saved, only numbers are logged.
// The list (a text file), one item a line; '#' = a comment:
//   look <yaw> <pitch>          the view (degrees)          settle <n>   swaps waited before a still is measured (80)
//   turn <degrees a swap> <n>   the turn (1.5 x 20; 0 = none) every <n>  a new 'everything on' measure every n switches (6)
//   save <dir> <x>              also write <dir>\<name>.ppm (960 x 540) of a still that differs by more than x (mean of 255)
//   sw <name> <off> <on>        one switch: set to <off>, measured, set back to <on> ('-' = an empty text)
//   cv <name> <value>           set for good                 base         measure 'everything on' now
//   drift <n> <n> ...           path tracing off for 30 swaps and on again; measured at these swaps after it, against the base
//   part <name> <off> <on> <n> <n> ...   the same with a switch off
//   flick <label> <n>           n pictures one after the other, nothing changed: the step that goes one way and back (|a - 2b + c|),
//                               which is flicker, not sway or drift
//   rare                        path tracing off, measured, on again
// Log lines: "pdz_audit: <item> <still|turn|swap n> luma .. rgb .. sharp .. | v base: mean .. over6 ..% over24 ..% worst cell .."
#include "pt_audit_Tue15Dec.h"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "motion_test_Mon14Dec.h"
#include "render/native/native_autodiff.h"

REXCVAR_DEFINE_STRING(pdz_test_audit_Tue15Dec, "", "Testing",
                      "TESTING TOOL (Tue 15 Dec): the path of an audit list; each new value runs it: every listed switch is tried off "
                      "at one view and the picture measured (pdz_audit lines; no pictures). Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::audit
{
  namespace
  {
    constexpr uint32_t W = 960, H = 540;
    struct Item
    {
      enum Kind { kSwitch, kCvar, kBase, kDrift, kRare, kLook, kGo, kExit, kFlick } kind = kBase;
      std::string name, off, on;
      std::vector<int> at;
      float yaw = 0.0f, pitch = 0.0f;
      int settle = 80;
    };
    struct Run
    {
      std::string applied;
      std::vector<Item> items;
      size_t at = 0;
      std::chrono::steady_clock::time_point t0;
      int phase = 0, n = 0, turn_n = 20, turn_i = 0;
      size_t drift_i = 0;
      float yaw = 0.0f, pitch = 0.0f, step = 1.5f;
      bool on = false, big = false;
    } r;
    // what the next measured picture is (set before the mark, read by its writer thread)
    std::mutex g_m;
    std::string g_tag, g_kind, g_dir;
    bool g_is_base = false;
    double g_save = 1e9;
    int g_spot = 0; // the number of the "go" (in the pictures' names)
    std::vector<float> g_base[2]; // still, turn
    std::vector<float> g_fl[2];   // (flick) the last two pictures
    double g_fs[4] = {};          // (flick) mean, over 6, over 24, pictures
    std::atomic<bool> g_waiting{false};
    std::atomic<float> g_last_mean{0.0f}; // the last measured change

    void Set(const std::string &n, const std::string &v)
    {
      if (!rex::cvar::SetFlagByName(n, v == "-" ? std::string() : v))
      {
        REXLOG_ERROR("pdz_audit: {} = {} not understood", n, v);
      }
    }

    void Measure(const std::string &tag, const std::string &kind, bool base)
    {
      {
        std::lock_guard<std::mutex> l(g_m);
        g_tag = tag;
        g_kind = kind;
        g_is_base = base;
      }
      g_waiting.store(true);
      pdz::native::autodiff::MarkRequest q;
      q.number = kMark;
      q.native = true;
      pdz::native::autodiff::StartMark(std::move(q));
    }

    bool Load(const std::string &path)
    {
      std::ifstream f(path);
      if (!f)
      {
        return false;
      }
      r = Run{};
      r.applied = path;
      int every = 6, since = 0, settle = 80;
      std::string line;
      while (std::getline(f, line))
      {
        std::stringstream s(line);
        std::string k;
        if (!(s >> k) || k[0] == '#')
        {
          continue;
        }
        Item i;
        if (k == "settle") { s >> settle; continue; } // (for the items after it)
        if (k == "every") { s >> every; continue; }
        if (k == "turn") { s >> r.step >> r.turn_n; continue; }
        if (k == "save")
        {
          std::lock_guard<std::mutex> l(g_m);
          s >> g_dir >> g_save;
          continue;
        }
        if (k == "look") { i.kind = Item::kLook; s >> i.yaw >> i.pitch; since = 1000; }
        else if (k == "sw") { i.kind = Item::kSwitch; s >> i.name >> i.off >> i.on; }
        else if (k == "cv") { i.kind = Item::kCvar; s >> i.name >> i.on; since = 1000; }
        else if (k == "base") { since = 0; }
        else if (k == "exit") { i.kind = Item::kExit; }
        else if (k == "go") // go <x> <y> <z> <yaw> <pitch>: a warp, then the world frozen there
        {
          i.kind = Item::kGo;
          std::getline(s, i.name);
          i.name.erase(0, i.name.find_first_not_of(' '));
          std::stringstream p(i.name);
          float v[3];
          p >> v[0] >> v[1] >> v[2] >> i.yaw >> i.pitch;
          since = 1000;
        }
        else if (k == "flick") { i.kind = Item::kFlick; int v = 12; s >> i.name >> v; i.at.push_back(v); }
        else if (k == "rare") { i.kind = Item::kRare; }
        else if (k == "drift" || k == "part")
        {
          i.kind = Item::kDrift;
          if (k == "part") s >> i.name >> i.off >> i.on;
          int v;
          while (s >> v) i.at.push_back(v);
        }
        else { REXLOG_ERROR("pdz_audit: '{}' not understood", line); continue; }
        if ((i.kind == Item::kSwitch && since >= every) || ((i.kind == Item::kDrift || i.kind == Item::kRare) && since >= 1000))
        {
          r.items.push_back(Item{});
          r.items.back().settle = settle;
          since = 0;
        }
        since += i.kind == Item::kSwitch ? 1 : 0;
        i.settle = settle;
        r.items.push_back(std::move(i));
      }
      return !r.items.empty();
    }
  } // namespace

  void Score(const std::vector<uint32_t> &t, uint32_t w, uint32_t h)
  {
    std::lock_guard<std::mutex> l(g_m);
    std::vector<float> a(size_t(W) * H * 3, 0.0f);
    if (w >= W && h >= H && t.size() >= size_t(w) * h)
    {
      for (uint32_t y = 0; y < H; ++y)
      {
        const uint32_t y0 = y * h / H, y1 = std::max(y0 + 1, (y + 1) * h / H);
        for (uint32_t x = 0; x < W; ++x)
        {
          const uint32_t x0 = x * w / W, x1 = std::max(x0 + 1, (x + 1) * w / W);
          uint32_t c[3] = {}, n = 0;
          for (uint32_t v = y0; v < y1; ++v)
          {
            for (uint32_t u = x0; u < x1; ++u, ++n)
            {
              const uint32_t p = t[size_t(v) * w + u];
              c[0] += p & 0x3FF;
              c[1] += (p >> 10) & 0x3FF;
              c[2] += (p >> 20) & 0x3FF;
            }
          }
          for (int k = 0; k < 3; ++k) a[(size_t(y) * W + x) * 3 + k] = float(c[k]) / float(n) * (255.0f / 1023.0f);
        }
      }
    }
    const auto lum = [&](const std::vector<float> &p, size_t i) { return 0.2126f * p[3 * i] + 0.7152f * p[3 * i + 1] + 0.0722f * p[3 * i + 2]; };
    if (g_kind == "flick")
    {
      if (g_fl[0].size() == a.size() && g_fl[1].size() == a.size())
      {
        double s = 0.0, o6f = 0.0, o24f = 0.0;
        for (size_t i = 0; i < size_t(W) * H / 2; ++i) // (the upper half: the gun's idle sway is below)
        {
          const float p0 = lum(g_fl[0], i) - lum(g_fl[1], i), p1 = lum(a, i) - lum(g_fl[1], i); // (both steps the same way round: there and back)
          const float e = p0 * p1 > 0.0f ? std::min(std::fabs(p0), std::fabs(p1)) : 0.0f;
          s += e;
          o6f += e > 6.0f;
          o24f += e > 24.0f;
        }
        g_fs[0] += s / (double(W) * H / 2);
        g_fs[1] += 100.0 * o6f / (double(W) * H / 2);
        g_fs[2] += 100.0 * o24f / (double(W) * H / 2);
        g_fs[3] += 1.0;
      }
      g_fl[0] = std::move(g_fl[1]);
      g_fl[1] = std::move(a);
      g_waiting.store(false);
      return;
    }
    double m[3] = {}, sharp = 0.0, d = 0.0, o6 = 0.0, o24 = 0.0, cell[9 * 16] = {};
    const bool turn = g_kind == "turn";
    std::vector<float> &ref = g_base[turn ? 1 : 0];
    const bool have = ref.size() == a.size();
    for (uint32_t y = 0; y < H; ++y)
    {
      for (uint32_t x = 0; x < W; ++x)
      {
        const size_t i = size_t(y) * W + x;
        for (int k = 0; k < 3; ++k) m[k] += a[3 * i + k];
        if (x > 0 && y > 0 && x + 1 < W && y + 1 < H) sharp += std::fabs(4.0f * lum(a, i) - lum(a, i - 1) - lum(a, i + 1) - lum(a, i - W) - lum(a, i + W));
        if (have)
        {
          const float e = std::max({std::fabs(a[3 * i] - ref[3 * i]), std::fabs(a[3 * i + 1] - ref[3 * i + 1]), std::fabs(a[3 * i + 2] - ref[3 * i + 2])});
          d += e;
          o6 += e > 6.0f;
          o24 += e > 24.0f;
          cell[(y / 60) * 16 + x / 60] += e;
        }
      }
    }
    const double n = double(W) * H;
    const int worst = int(std::max_element(cell, cell + 144) - cell);
    REXLOG_INFO("pdz_audit: {} {} luma {:.2f} rgb {:.2f} {:.2f} {:.2f} sharp {:.3f} | v base: mean {:.3f} over6 {:.2f}% over24 {:.2f}% worst cell ({} {}) {:.2f}{}", g_tag,
                g_kind, (0.2126 * m[0] + 0.7152 * m[1] + 0.0722 * m[2]) / n, m[0] / n, m[1] / n, m[2] / n, sharp / n, d / n, 100.0 * o6 / n, 100.0 * o24 / n,
                worst % 16 * 120, worst / 16 * 120, cell[worst] / 3600.0, g_is_base ? " BASE" : "");
    if (!g_dir.empty() && !turn && (g_is_base || d / n > g_save))
    {
      std::string f = g_tag;
      for (char &c : f) c = std::isalnum(static_cast<unsigned char>(c)) || c == '_' ? c : '_';
      if (std::FILE *o = std::fopen((g_dir + "\\" + std::to_string(g_spot) + "_" + f + "_" + (g_kind == "still" ? "s" : g_kind) + ".ppm").c_str(), "wb"))
      {
        std::fprintf(o, "P6\n%u %u\n255\n", W, H);
        std::vector<uint8_t> b(a.size());
        for (size_t i = 0; i < a.size(); ++i) b[i] = uint8_t(std::clamp(a[i] + 0.5f, 0.0f, 255.0f));
        std::fwrite(b.data(), 1, b.size(), o);
        std::fclose(o);
      }
    }
    g_last_mean.store(have ? float(d / n) : 0.0f);
    if (g_is_base)
    {
      ref = std::move(a);
      float e[8];
      pdz::motion::LastEye(e);
      REXLOG_INFO("pdz_audit: base at ({:.2f} {:.2f} {:.2f}) eye ({:.3f} {:.3f} {:.3f}) look {:.3f} {:.3f}", e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7]);
    }
    g_waiting.store(false);
  }

  void Step()
  {
    const std::string v = REXCVAR_GET(pdz_test_audit_Tue15Dec);
    if (v != r.applied)
    {
      if (v.empty())
      {
        r = Run{};
        pdz::motion::ForceLook(false, 0.0f, 0.0f);
        return;
      }
      if (!Load(v))
      {
        REXLOG_ERROR("pdz_audit: '{}' not read: not understood", v);
        r.applied = v;
        return;
      }
      for (auto &b : g_base) b.clear();
      r.on = true;
      REXLOG_INFO("pdz_audit: START {}: {} items", v, r.items.size());
    }
    if (!r.on || g_waiting.load() || pdz::native::autodiff::MarkBusy())
    {
      return;
    }
    if (r.at >= r.items.size())
    {
      r.on = false;
      pdz::motion::ForceLook(false, 0.0f, 0.0f);
      REXLOG_INFO("pdz_audit: DONE {}", r.applied);
      return;
    }
    Item &i = r.items[r.at];
    const std::string tag = i.kind == Item::kBase ? std::string("base") : i.kind == Item::kRare ? std::string("rare") : i.name.empty() ? std::string("all_on") : i.name + "=" + i.off;
    const auto next = [&] { ++r.at; r.phase = 0; r.n = 0; };
    switch (r.phase)
    {
    case 0: // set it
      if (i.kind == Item::kFlick)
      {
        pdz::motion::ForceLook(true, r.yaw, r.pitch);
        if (++r.n < i.settle) return;
        r.drift_i = 0;
        {
          std::lock_guard<std::mutex> l(g_m);
          for (auto &b : g_fl) b.clear();
          std::fill(std::begin(g_fs), std::end(g_fs), 0.0);
        }
        r.phase = 30;
        return;
      }
      if (i.kind == Item::kLook) { r.yaw = i.yaw; r.pitch = i.pitch; pdz::motion::ForceLook(true, r.yaw, r.pitch); next(); return; }
      if (i.kind == Item::kExit) { Set("pdz_test_exit_s", "1"); next(); return; }
      if (i.kind == Item::kGo)
      {
        Set("pdz_test_freeze_Tue01Dec", "false");
        r.t0 = std::chrono::steady_clock::now();
        r.phase = 20;
        ++g_spot;
        return;
      }
      if (i.kind == Item::kCvar) { Set(i.name, i.on); next(); return; }
      pdz::motion::ForceLook(true, r.yaw, r.pitch);
      if (i.kind == Item::kSwitch || (i.kind == Item::kDrift && !i.name.empty())) Set(i.name, i.off);
      if (i.kind == Item::kRare || i.kind == Item::kDrift) Set("pdz_pt_full_Thu03Dec", "false");
      r.n = 0;
      r.drift_i = 0;
      r.phase = i.kind == Item::kDrift ? 10 : 1;
      return;
    case 1: // settle, then the still
      if (++r.n < i.settle) return;
      Measure(tag, "still", i.kind == Item::kBase);
      r.phase = 2;
      r.turn_i = 0;
      return;
    case 5: // a large change: its light may still be settling (the caches): measured again 150 swaps on
      if (++r.n < 150) return;
      Measure(tag, "late", false);
      r.phase = 2;
      return;
    case 2: // the turn: one step a swap, measured 3 swaps after its last step (the same look every time, whatever the frame it landed on)
      if (i.kind == Item::kSwitch && r.turn_i == 0 && !r.big && g_last_mean.load() > 2.5f)
      {
        r.big = true;
        r.n = 0;
        r.phase = 5;
        return;
      }
      if (i.kind == Item::kRare || r.step == 0.0f || r.turn_n <= 0) { r.phase = 4; return; }
      ++r.turn_i;
      pdz::motion::ForceLook(true, r.yaw + r.step * float(std::min(r.turn_i, r.turn_n)), r.pitch);
      if (r.turn_i == r.turn_n + 3)
      {
        Measure(tag, "turn", i.kind == Item::kBase);
        r.phase = 4;
      }
      return;
    case 4: // back
      if (i.kind == Item::kSwitch) Set(i.name, i.on);
      if (i.kind == Item::kRare) Set("pdz_pt_full_Thu03Dec", "true");
      pdz::motion::ForceLook(true, r.yaw, r.pitch);
      r.n = 0;
      r.phase = 6;
      return;
    case 6: // after a large change the light is given time to come back before the next one
      if (r.big && ++r.n < 250) return;
      r.big = false;
      next();
      return;
    case 20:
    {
      const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - r.t0).count();
      if (r.n < 3 && t > 0.3 + 0.8 * r.n)
      {
        Set("pdz_test_warp", i.name + std::string(size_t(r.n), ' '));
        ++r.n;
        if (r.n == 3) { r.yaw = i.yaw; r.pitch = i.pitch; pdz::motion::ForceLook(true, r.yaw, r.pitch); }
      }
      if (t < 4.0) return;
      Set("pdz_test_freeze_Tue01Dec", "true");
      REXLOG_INFO("pdz_audit: AT {}", i.name);
      next();
      return;
    }
    case 30:
      if (r.drift_i < size_t(i.at[0]))
      {
        Measure(i.name, "flick", false);
        ++r.drift_i;
        return;
      }
      {
        std::lock_guard<std::mutex> l(g_m);
        const double k = std::max(1.0, g_fs[3]);
        REXLOG_INFO("pdz_audit: FLICK {}: there-and-back step mean {:.4f}, over6 {:.3f}%, over24 {:.3f}% ({:.0f} triples)", i.name, g_fs[0] / k, g_fs[1] / k, g_fs[2] / k, g_fs[3]);
      }
      next();
      return;
    case 10:
      if (++r.n < 30) return;
      Set("pdz_pt_full_Thu03Dec", "true");
      r.n = 0;
      r.phase = 11;
      return;
    case 11:
      if (r.drift_i >= i.at.size())
      {
        if (!i.name.empty()) Set(i.name, i.on);
        next();
        return;
      }
      if (++r.n < i.at[r.drift_i]) return;
      Measure(tag, fmt::format("swap{}", i.at[r.drift_i]), false);
      ++r.drift_i;
      return;
    }
  }
} // namespace pdz::audit

// (Wed 16 Dec, 3.9) the F4 switch panel: what a switch really runs with (the preset's part included), and which ones are dead
#include "switch_lists_Wed16Dec.inc.h"
#include <rex/ui/overlay/console_overlay.h>
#include <string_view>
#include <unordered_set>
namespace pdz::native::pt
{
  bool Recommended(const char *name);
}
#include "render/native/native_pt_fixed_switches_Fri01Jan.h" // (Fri 1 Jan 2027) the switches a fixed start has built in
namespace pdz::native::fxrt
{
  bool FixedSetInUse();
}
namespace
{
  int SwitchPanelState(const char *name, bool value)
  {
    static const std::unordered_set<std::string_view> preset(std::begin(kPresetSwitches), std::end(kPresetSwitches)), dead(std::begin(kDeadSwitches), std::end(kDeadSwitches));
    const std::string_view n(name);
    int s = value ? rex::ui::kSwitchOn : 0;
    if (const auto it = preset.find(n); it != preset.end() && pdz::native::pt::Recommended(it->data()))
    {
      s |= rex::ui::kSwitchOn | rex::ui::kSwitchPreset;
    }
    if (n == "pdz_pt_gilded_both_Tue15Dec" && pdz::native::pt::Recommended("pdz_pt_gilded_material_Tue15Dec"))
    {
      s |= rex::ui::kSwitchOn | rex::ui::kSwitchPreset; // (goes with the preset's gilded_material)
    }
    // (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) a start that draws the fixed set: its built-in switches do nothing, so they are
    // listed only under "show old", never among the live ones (nobody judges a switch that does nothing)
    static const std::unordered_set<std::string_view> built_in(std::begin(pdz::native::fixedsw::kBuiltIn), std::end(pdz::native::fixedsw::kBuiltIn));
    if (built_in.count(n) != 0 && pdz::native::fxrt::FixedSetInUse())
    {
      s |= rex::ui::kSwitchOld;
    }
    return s | (dead.count(n) != 0 ? rex::ui::kSwitchOld : 0);
  }
  const bool g_switch_panel = (rex::ui::SetSwitchStateHook(&SwitchPanelState), true);
} // namespace
