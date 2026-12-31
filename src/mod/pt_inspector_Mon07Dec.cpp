// pt_inspector_Mon07Dec.cpp - THE MATERIAL INSPECTOR (Mon 7 Dec 2026, p25). See pt_inspector_Mon07Dec.h.
//
// Threads: the panel draws on the UI thread (an ImGuiDialog, every frame); the traced pick and every table edit run on the
// renderer's thread (pt::InspectDo, at the readout's next pick: the tables are the renderer's); Rare's crosshair ray runs
// on the game thread (the F12 pointer's, answered quietly); the controller combo is read where the game reads its pad
// (test_harness.cpp's XInputGetState hook: OnPadState below).
//
// Open: the SDK's UI input blocker (the guest reads a neutral pad; buttons held at closing stay masked until released),
// the world frozen (pdz_test_freeze_Tue01Dec: the game's frame step is 1 us), the readout's pick on
// (pdz_pt_material_readout_Mon07Dec), the binds on keys a text box uses (Delete, Home, End, Insert, Page Up / Down, V)
// muted, a full-screen ImGui window (the mouse is the panel's: MouseLook hands it back). Close: each of those back to what
// it was.
#include "pt_inspector_Mon07Dec.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <imgui.h>

#include <rex/cvar.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/keybinds.h>

#include "render/native/native_pt_Wed02Dec.h"
#include "render/native/native_pt_data_Mon07Dec.h"

REXCVAR_DECLARE(bool, pdz_test_freeze_Tue01Dec);
REXCVAR_DECLARE(bool, pdz_pt_full_Thu03Dec);
REXCVAR_DECLARE(bool, pdz_pt_data_tables_Mon07Dec);

REXCVAR_DEFINE_BOOL(pdz_pt_inspector_pad_combo_Mon07Dec, true, "Render",
                    "Path tracing's material inspector (p25): both stick clicks pressed together open it on a controller. "
                    "A stick click alone reaches the game 0.1 s late (it is held back that long in case the other follows; a "
                    "tap shorter than that is passed on whole). Off = stick clicks untouched (the key still opens it)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_inspector_notes_dir_Mon07Dec, "", "Render",
                      "Path tracing's material inspector (p25): the folder its notes (MATERIAL_NOTES_<Day><Date>.md) and their "
                      "screenshots go to")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_inspector_Mon07Dec, 0, "Testing",
                     "TESTING TOOL (p25): each new value is one inspector action, as a script line: 1 open, 2 close, 11/12/13 the "
                     "program metal / non-metal / glass, 14/15/16 the piece, 17 shinier, 18 duller, 19 undo, 20 a note "
                     "(tag 'check later', screenshot), 21 the lights tab, 22 the material tab")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::native
{
  void InspectorMarkPress();            // native_present.cpp
  std::string InspectorLastMarkPath(); // native_present.cpp
} // namespace pdz::native

namespace pdz::inspector
{
  namespace
  {
    namespace pt = pdz::native::pt;
    namespace data = pdz::native::pt::data;
    using Clock = std::chrono::steady_clock;

    // ---- the controller combo (the game thread) ----
    constexpr uint16_t kLS = 0x0040, kRS = 0x0080;
    std::atomic<bool> g_open_flag{false};
    std::atomic<uint32_t> g_combo_requests{0};
    struct Combo
    {
      uint16_t held_back = 0; // the clicks kept from the game now
      Clock::time_point since{};
      uint16_t replay = 0; // a tap released inside the window: given to the game now
      Clock::time_point replay_until{};
      bool combo = false; // both down: masked until both are up
      uint16_t passed = 0; // clicks held past the window: the game's
    } g_combo;

    // ---- the panel (the UI thread) ----
    std::function<rex::input::InputSystem *()> g_input;
    bool g_open = false;
    bool g_freeze_before = false, g_readout_before = false, g_full_before = true, g_show_off = false;
    bool g_blocking = false;
    std::vector<std::pair<std::string, std::string>> g_muted; // bind name, its key before
    int g_tab = 0; // 0 material, 1 lights
    bool g_piece_target = false;
    std::array<char, 1024> g_text{};
    uint32_t g_tags = 0, g_tag_cursor = 0;
    std::string g_status;
    Clock::time_point g_opened{};
    uint64_t g_frames = 0;
    uint32_t g_rare_serial = 0;
    uint16_t g_pad_was = 0;
    uint8_t g_lt_was = 0, g_rt_was = 0;
    int32_t g_test_seen = 0;
    std::vector<RarePoint::Obj> g_open_snapshot;
    uint32_t g_state_serial = 0; // the fingerprint to log when its answer comes (0 = none)
    const char *g_state_tag = "";
    uint32_t g_opens = 0;

    constexpr const char *kMaterialTags[] = {"looks right", "too shiny", "too dull", "should be metal", "should be glass",
                                             "wrong colour", "too dark", "too bright", "flickers", "check later"};
    constexpr const char *kLightTags[] = {"looks right", "too bright", "too dim", "should be off", "flickers", "check later"};
    constexpr const char *kMutedBinds[] = {"bind_pt_full_toggle_Sat05Dec", "bind_anim_viewer_reset", "bind_test_lab_blackout",
                                           "bind_water_loop_ab", "bind_anim_viewer_next", "bind_anim_viewer_prev",
                                           "bind_third_person"};

    // what the renderer's thread gathered for the pick (InspectDo)
    struct Info
    {
      bool have = false;
      pt::InspectPick pick;
      bool tables_on = false, level_active = false, has_row = false, piece_row = false;
      data::MaterialRow row;
      data::Kind kind = data::Kind::kKeep;
      std::string kind_from;
      bool glow = false;
      float glow_strength = 0.0f;
      bool glow_seen_only = false, piece_seen_only = false;
      uint32_t live_pieces = 0;
      std::string surface;
      std::vector<data::LightNear> lights;
    };
    std::mutex g_info_mutex;
    Info g_info;
    std::atomic<uint32_t> g_gather_pending{0};

    // undo: the previous value of each line written (empty = there was none)
    struct Undo
    {
      uint64_t ps = 0, key = 0;
      bool piece = false;
      std::string field, previous;
    };
    std::mutex g_undo_mutex;
    std::vector<Undo> g_undo;
    std::string g_last_edit; // (renderer's thread -> panel)

    // the note waiting for its screenshot
    struct PendingShot
    {
      bool waiting = false;
      std::string before, target;
      Clock::time_point asked{};
    } g_shot;

    std::string DayDate()
    {
      const std::time_t t = std::time(nullptr);
      std::tm tm{};
      localtime_s(&tm, &t);
      char b[32];
      std::strftime(b, sizeof(b), "%a%d%b", &tm);
      return b;
    }
    std::string Clock24()
    {
      const std::time_t t = std::time(nullptr);
      std::tm tm{};
      localtime_s(&tm, &t);
      char b[32];
      std::strftime(b, sizeof(b), "%H:%M:%S", &tm);
      return b;
    }
    std::string Stamp()
    {
      const std::time_t t = std::time(nullptr);
      std::tm tm{};
      localtime_s(&tm, &t);
      char b[32];
      std::strftime(b, sizeof(b), "%H%M%S", &tm);
      return b;
    }

    const char *KindName(data::Kind k)
    {
      return k == data::Kind::kMetal ? "METAL" : k == data::Kind::kGlass ? "GLASS" : k == data::Kind::kDielectric ? "NON-METAL"
                                                                                                                  : "Rare's own rule (no kind)";
    }
    float RoughFromGloss(float expo) { return expo >= 0.0f ? std::sqrt(std::sqrt(2.0f / (expo + 2.0f))) : -1.0f; }

    // ---- the renderer's thread ----
    void Gather(const pt::InspectPick &s)
    {
      Info in;
      in.have = s.have;
      in.pick = s;
      in.tables_on = data::Wanted();
      in.level_active = data::LevelActive();
      if (s.have && s.ps)
      {
        if (const data::MaterialRow *row = data::FindMaterial(s.ps, s.key))
        {
          in.has_row = true;
          in.row = *row;
          in.piece_row = row->piece;
          in.kind = data::KindOf(*row);
          in.kind_from = row->kind_owner != data::Kind::kKeep ? std::string("the owner's own choice")
                         : data::RareSurfacesOn() && row->kind_rare != data::Kind::kKeep
                             ? std::string("Rare's bullet impact type: ") + (row->source[0] ? row->source : "Rare's data")
                         : row->kind != data::Kind::kKeep ? std::string("the table's proposal (a clue in Rare's values)")
                                                          : std::string("the default (Rare's own rule)");
        }
        else
        {
          in.kind_from = in.tables_on ? "not in the table (the default: Rare's own rule)" : "the data tables are off (the default: Rare's own rule)";
        }
        if (const data::GlowRow *gr = data::FindGlow(s.ps))
        {
          in.glow = true;
          in.glow_strength = gr->strength;
          in.glow_seen_only = gr->seen_only_all;
        }
        in.piece_seen_only = data::SeenOnlyPiece(s.key);
        in.live_pieces = pt::PiecesWithProgram(s.ps);
        in.surface = s.surface == -2 ? std::string("(asking Rare)") : pt::surf::SurfaceName(s.surface);
        if (in.level_active)
        {
          in.lights = data::LightsNear(s.p, 16); // (only where the table is the level's)
        }
      }
      std::lock_guard<std::mutex> lock(g_info_mutex);
      g_info = std::move(in);
    }

    void Edit(bool piece, std::string field, std::string value)
    {
      pt::InspectDo([piece, field, value](const pt::InspectPick &s) {
        std::string text, previous;
        if (!s.have || !s.ps)
        {
          text = "nothing traced under the crosshair: nothing written";
        }
        else if (!data::LevelActive())
        {
          text = "the materials table is not active here (it is the Nightclub's, with pdz_pt_data_tables_Mon07Dec on): nothing written";
        }
        else if (data::SetOwnerLine(s.ps, s.key, piece, field, value, previous, text))
        {
          std::lock_guard<std::mutex> lock(g_undo_mutex);
          g_undo.push_back({s.ps, s.key, piece, field, previous});
        }
        {
          std::lock_guard<std::mutex> lock(g_undo_mutex);
          g_last_edit = text;
        }
        Gather(s);
      });
    }

    void UndoLast()
    {
      pt::InspectDo([](const pt::InspectPick &s) {
        Undo u;
        {
          std::lock_guard<std::mutex> lock(g_undo_mutex);
          if (g_undo.empty())
          {
            g_last_edit = "nothing to undo";
            return;
          }
          u = g_undo.back();
          g_undo.pop_back();
        }
        std::string text, previous;
        data::SetOwnerLine(u.ps, u.key, u.piece, u.field, u.previous, previous, text);
        {
          std::lock_guard<std::mutex> lock(g_undo_mutex);
          g_last_edit = "undone: " + text;
        }
        Gather(s);
      });
    }

    // ---- the panel's actions (the UI thread) ----
    Info InfoNow()
    {
      std::lock_guard<std::mutex> lock(g_info_mutex);
      return g_info;
    }

    void SetKindAction(data::Kind k, bool piece)
    {
      const char *v = k == data::Kind::kMetal ? "\"metal\"" : k == data::Kind::kGlass ? "\"glass\"" : "\"non-metal\"";
      Edit(piece, "kind_owner", v);
      g_status = fmt::format("{} {} as {} ...", piece ? "this piece" : "the whole program", "set", v);
    }

    void RoughStep(int dir, bool piece)
    {
      const Info in = InfoNow();
      float r = in.has_row && in.row.roughness_owner > 0.0f ? in.row.roughness_owner : RoughFromGloss(in.pick.expo);
      if (r < 0.0f)
      {
        r = 0.5f;
      }
      r = std::clamp(r + 0.1f * float(dir), 0.05f, 1.0f);
      Edit(piece, "roughness_owner", fmt::format("{:.2f}", r));
      g_status = fmt::format("{}: roughness {:.2f} ...", dir < 0 ? "shinier" : "duller", r);
    }

    void SaveNote()
    {
      const Info in = InfoNow();
      const RarePoint rp = LastRarePoint();
      namespace fs = std::filesystem;
      // (Mon 28 Dec, B3: no folder of a developer's PC as the default) not set = "notes" in the game's folder
      const std::string dir_set = REXCVAR_GET(pdz_pt_inspector_notes_dir_Mon07Dec);
      const fs::path dir = dir_set.empty() ? std::string("notes") : dir_set;
      std::error_code ec;
      fs::create_directories(dir / ("MATERIAL_NOTES_" + DayDate() + "_shots"), ec);
      const std::string shot_name = "MATERIAL_NOTES_" + DayDate() + "_shots\\note_" + Stamp() + ".png";
      const fs::path file = dir / ("MATERIAL_NOTES_" + DayDate() + ".md");
      const bool fresh = !fs::exists(file, ec);
      std::ofstream out(file, std::ios::app | std::ios::binary);
      if (!out)
      {
        g_status = "the notes file could not be opened: " + file.string();
        return;
      }
      if (fresh)
      {
        out << "# Material notes, " << DayDate() << " (the material inspector, p25)\n\n"
            << "Each note: when, where, what was under the crosshair, its settings then, the tags, the text, the screenshot.\n";
      }
      std::string tags;
      const auto *names = g_tab == 0 ? kMaterialTags : kLightTags;
      const uint32_t count = g_tab == 0 ? uint32_t(std::size(kMaterialTags)) : uint32_t(std::size(kLightTags));
      for (uint32_t i = 0; i < count; ++i)
      {
        if (g_tags & (1u << i))
        {
          tags += (tags.empty() ? "" : ", ") + std::string(names[i]);
        }
      }
      out << "\n## " << Clock24() << " | " << (rp.level.empty() ? std::string("level ?") : rp.level) << " | " << (g_tab == 0 ? "material" : "lights")
          << "\n\n";
      out << fmt::format("- Jo at {:.0f} {:.0f} {:.0f}; eye {:.0f} {:.0f} {:.0f}; yaw {:.2f} pitch {:.2f} (degrees)\n", rp.jo[0], rp.jo[1], rp.jo[2],
                         rp.eye[0], rp.eye[1], rp.eye[2], rp.yaw, rp.pitch);
      if (rp.hit)
      {
        out << fmt::format("- Rare's crosshair ray: {:.0f} {:.0f} {:.0f}, {:.1f} m; impact type {} (Rare's surface {}){}\n", rp.at[0], rp.at[1], rp.at[2],
                           rp.dist_cm / 100.0f, rp.impact.rfind("BULLETHIT_") != std::string::npos ? rp.impact.substr(rp.impact.rfind("BULLETHIT_") + 10) : rp.impact, rp.surface, rp.object.empty() ? "" : ", placed object " + rp.object);
      }
      if (in.have && in.pick.ps)
      {
        const float rough = in.has_row && in.row.roughness_owner > 0.0f ? in.row.roughness_owner : RoughFromGloss(in.pick.expo);
        out << fmt::format("- program {:016X}, piece {:016X}{}; kind {} (from: {}); Rare's gloss {:.0f}, roughness {:.2f}{}\n", in.pick.ps,
                           in.pick.key, in.piece_row ? " (its own row)" : "", KindName(in.kind), in.kind_from, in.pick.expo, rough,
                           in.has_row && in.row.roughness_owner > 0.0f ? " (the owner's)" : "");
        out << fmt::format("- base colour {:.2f} {:.2f} {:.2f}; reflectance {:.2f} {:.2f} {:.2f}; Rare's painted reflection {:.2f}; glow {}\n",
                           in.pick.albedo[0], in.pick.albedo[1], in.pick.albedo[2], in.pick.f0[0], in.pick.f0[1], in.pick.f0[2], in.pick.env,
                           in.glow ? fmt::format("yes, table strength {:.2f}", in.glow_strength) : std::string("no"));
      }
      else
      {
        out << "- traced material: none (tracing off, or nothing traced under the crosshair)\n";
      }
      out << "- path tracing " << (REXCVAR_GET(pdz_pt_full_Thu03Dec) ? "ON" : "OFF") << ", data tables "
          << (REXCVAR_GET(pdz_pt_data_tables_Mon07Dec) ? "on" : "off") << "\n";
      if (g_tab == 1 && !in.lights.empty())
      {
        out << "- lights reaching the spot:";
        for (const data::LightNear &l : in.lights)
        {
          out << fmt::format(" {:08X} ({} {}, {:.0f} cm)", l.row.id, l.row.kind, l.row.value < 0.0f ? "off" : fmt::format("{:.0f}", l.row.value), l.dist);
        }
        out << "\n";
      }
      out << "- tags: " << (tags.empty() ? "(none)" : tags) << "\n";
      out << "- note: " << (g_text[0] ? std::string(g_text.data()) : std::string("(none)")) << "\n";
      out << "- screenshot: " << shot_name << "\n";
      out.close();
      // the screenshot: an F12 mark (full resolution, the game's picture without the panel), copied beside the notes
      g_shot.waiting = true;
      g_shot.before = pdz::native::InspectorLastMarkPath();
      g_shot.target = (dir / shot_name).string();
      g_shot.asked = Clock::now();
      pdz::native::InspectorMarkPress();
      REXLOG_INFO("pdz_pt_inspector: note saved to {} (tags: {}; text: {})", file.string(), tags.empty() ? "none" : tags, g_text.data());
      g_status = "note saved: " + file.string();
      g_text[0] = 0;
      g_tags = 0;
    }

    void PollShot()
    {
      if (!g_shot.waiting)
      {
        return;
      }
      const std::string now = pdz::native::InspectorLastMarkPath();
      std::error_code ec;
      if (!now.empty() && now != g_shot.before && std::filesystem::exists(now, ec) && Clock::now() - g_shot.asked > std::chrono::milliseconds(1500))
      {
        std::filesystem::copy_file(now, g_shot.target, std::filesystem::copy_options::overwrite_existing, ec);
        g_status = ec ? "the screenshot could not be copied: " + ec.message() : "screenshot saved: " + g_shot.target;
        g_shot.waiting = false;
      }
      else if (Clock::now() - g_shot.asked > std::chrono::seconds(10))
      {
        g_status = "no screenshot came (is the native renderer on?)";
        g_shot.waiting = false;
        std::ofstream out(std::filesystem::path(g_shot.target).parent_path().parent_path() / ("MATERIAL_NOTES_" + DayDate() + ".md"),
                          std::ios::app | std::ios::binary);
        out << "- (the screenshot above did not come: the native renderer was off)\n";
      }
    }

    void Open()
    {
      if (g_open)
      {
        return;
      }
      g_open = true;
      g_open_flag.store(true, std::memory_order_relaxed);
      ++g_opens;
      g_opened = Clock::now();
      g_frames = 0;
      g_freeze_before = REXCVAR_GET(pdz_test_freeze_Tue01Dec);
      g_readout_before = pt::ReadoutWanted();
      g_full_before = REXCVAR_GET(pdz_pt_full_Thu03Dec);
      g_show_off = false;
      REXCVAR_SET(pdz_test_freeze_Tue01Dec, true);
      rex::cvar::SetFlagByName("pdz_pt_material_readout_Mon07Dec", "true");
      g_muted.clear();
      for (const char *b : kMutedBinds)
      {
        std::string key = rex::cvar::GetFlagByName(b);
        if (!key.empty())
        {
          g_muted.emplace_back(b, key);
          rex::cvar::SetFlagByName(b, "");
        }
      }
      if (rex::input::InputSystem *in = g_input ? g_input() : nullptr)
      {
        in->AddUIInputBlocker();
        g_blocking = true;
      }
      g_rare_serial = AskRarePoint();
      g_state_serial = g_rare_serial;
      g_state_tag = "on opening";
      g_status.clear();
      {
        std::lock_guard<std::mutex> lock(g_info_mutex);
        g_info = Info{};
      }
      pt::InspectDo([](const pt::InspectPick &s) { Gather(s); });
      REXLOG_INFO("pdz_pt_inspector: opened ({} so far): the world frozen, the game's input held back", g_opens);
    }

    // Closing: the gameplay fingerprint once more while the world is still frozen (it must equal the one on opening), then
    // everything back (FinishClose)
    bool g_closing = false;
    uint32_t g_close_serial = 0;
    uint64_t g_close_frames = 0;
    void FinishClose();
    void Close()
    {
      if (!g_open || g_closing)
      {
        return;
      }
      g_closing = true;
      g_close_frames = 0;
      g_state_serial = 0;
      g_close_serial = AskRarePoint();
    }

    void FinishClose()
    {
      g_closing = false;
      g_open = false;
      if (g_show_off)
      {
        REXCVAR_SET(pdz_pt_full_Thu03Dec, g_full_before);
        g_show_off = false;
      }
      rex::cvar::SetFlagByName("pdz_pt_material_readout_Mon07Dec", g_readout_before ? "true" : "false");
      REXCVAR_SET(pdz_test_freeze_Tue01Dec, g_freeze_before);
      for (const auto &[b, key] : g_muted)
      {
        rex::cvar::SetFlagByName(b, key);
      }
      g_muted.clear();
      if (g_blocking)
      {
        if (rex::input::InputSystem *in = g_input ? g_input() : nullptr)
        {
          in->RemoveUIInputBlocker();
        }
        g_blocking = false;
      }
      g_open_flag.store(false, std::memory_order_relaxed);
      REXLOG_INFO("pdz_pt_inspector: closed after {:.1f} s: everything as it was", std::chrono::duration<double>(Clock::now() - g_opened).count());
    }

    void Toggle()
    {
      if (!g_closing)
      {
        g_open ? Close() : Open();
      }
    }

    void TestAction(int32_t a)
    {
      switch (a)
      {
      case 1: Open(); break;
      case 2: Close(); break;
      case 11: SetKindAction(data::Kind::kMetal, false); break;
      case 12: SetKindAction(data::Kind::kDielectric, false); break;
      case 13: SetKindAction(data::Kind::kGlass, false); break;
      case 14: SetKindAction(data::Kind::kMetal, true); break;
      case 15: SetKindAction(data::Kind::kDielectric, true); break;
      case 16: SetKindAction(data::Kind::kGlass, true); break;
      case 17: RoughStep(-1, g_piece_target); break;
      case 18: RoughStep(+1, g_piece_target); break;
      case 19: UndoLast(); break;
      case 20:
        g_tags = 1u << 9;
        std::snprintf(g_text.data(), g_text.size(), "%s", "scripted test note");
        SaveNote();
        break;
      case 21: g_tab = 1; break;
      case 22: g_tab = 0; break;
      default: break;
      }
      REXLOG_INFO("pdz_pt_inspector: test action {}", a);
    }

    // the panel's controller (read while the game's input is held back)
    void PadControls()
    {
      rex::input::InputSystem *in = g_input ? g_input() : nullptr;
      if (!in)
      {
        return;
      }
      rex::input::X_INPUT_STATE st{};
      if (in->GetStateForUI(0, &st) != 0)
      {
        return;
      }
      const uint16_t b = st.gamepad.buttons, pressed = uint16_t(b & ~g_pad_was);
      const bool lt = st.gamepad.left_trigger > 128 && g_lt_was <= 128, rt = st.gamepad.right_trigger > 128 && g_rt_was <= 128;
      g_pad_was = b;
      g_lt_was = st.gamepad.left_trigger;
      g_rt_was = st.gamepad.right_trigger;
      if (Clock::now() - g_opened < std::chrono::milliseconds(300))
      {
        return; // (the buttons that opened it)
      }
      constexpr uint16_t kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008, kStart = 0x0010, kBack = 0x0020, kLB = 0x0100,
                         kRB = 0x0200, kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000;
      const uint32_t ntags = g_tab == 0 ? uint32_t(std::size(kMaterialTags)) : uint32_t(std::size(kLightTags));
      if (pressed & kB)
      {
        Close();
        return;
      }
      if (pressed & (kLeft | kRight))
      {
        g_piece_target = !g_piece_target;
      }
      if (g_tab == 0)
      {
        if (pressed & kX) SetKindAction(data::Kind::kMetal, g_piece_target);
        if (pressed & kA) SetKindAction(data::Kind::kDielectric, g_piece_target);
        if (pressed & kY) SetKindAction(data::Kind::kGlass, g_piece_target);
        if (pressed & kRB) RoughStep(-1, g_piece_target);
        if (pressed & kLB) RoughStep(+1, g_piece_target);
      }
      if (pressed & kBack) UndoLast();
      if (pressed & kUp) g_tag_cursor = (g_tag_cursor + ntags - 1) % ntags;
      if (pressed & kDown) g_tag_cursor = (g_tag_cursor + 1) % ntags;
      if (rt) g_tags ^= 1u << (g_tag_cursor % ntags);
      if (lt)
      {
        g_tab ^= 1;
        g_tags = 0;
        g_tag_cursor = 0;
      }
      if (pressed & kStart) SaveNote();
    }

    void Colour(const char *id, const float c[3])
    {
      ImGui::ColorButton(id, ImVec4(std::clamp(c[0], 0.0f, 1.0f), std::clamp(c[1], 0.0f, 1.0f), std::clamp(c[2], 0.0f, 1.0f), 1.0f),
                         ImGuiColorEditFlags_NoTooltip, ImVec2(28, 18));
    }

    void DrawPanel(ImGuiIO &io)
    {
      // a full-screen window under the panel: the mouse is the panel's (MouseLook hands it back); a ring at the spot
      ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
      ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
      ImGui::SetNextWindowBgAlpha(0.0f);
      if (ImGui::Begin("##pdz_inspector_back", nullptr,
                       ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav))
      {
        const ImVec2 c(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
        ImGui::GetWindowDrawList()->AddCircle(c, io.DisplaySize.y * 0.03f, IM_COL32(255, 220, 0, 230), 32, 2.0f);
      }
      ImGui::End();

      const Info in = InfoNow();
      const RarePoint rp = LastRarePoint();
      std::string last_edit;
      {
        std::lock_guard<std::mutex> lock(g_undo_mutex);
        last_edit = g_last_edit;
      }
      const float w = std::min(620.0f, io.DisplaySize.x * 0.40f);
      ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(w, io.DisplaySize.y - 32), ImGuiCond_Always);
      ImGui::SetNextWindowBgAlpha(0.88f);
      if (!ImGui::Begin("Material inspector (paused)", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse))
      {
        ImGui::End();
        return;
      }
      ImGui::TextWrapped("The game is paused. Close: the inspector's key again, Esc, or B. The yellow ring is the spot.");
      if (ImGui::Button(g_tab == 0 ? "[ Material ]" : "Material"))
      {
        g_tab = 0;
        g_tags = 0;
      }
      ImGui::SameLine();
      if (ImGui::Button(g_tab == 1 ? "[ Lights ]" : "Lights"))
      {
        g_tab = 1;
        g_tags = 0;
      }
      ImGui::SameLine();
      if (ImGui::Checkbox("Show tracing OFF", &g_show_off))
      {
        REXCVAR_SET(pdz_pt_full_Thu03Dec, g_show_off ? false : g_full_before);
      }
      ImGui::Separator();

      // Rare's own data (works with tracing off, every level)
      ImGui::TextUnformatted("RARE'S OWN DATA (the bullet ray under the crosshair)");
      if (!rp.have || rp.serial < g_rare_serial)
      {
        ImGui::TextUnformatted("  asking the game ...");
      }
      else if (!rp.hit)
      {
        ImGui::TextWrapped("  nothing within 250 m (the sky), or not in a level. %s", rp.level.c_str());
      }
      else
      {
        ImGui::TextWrapped("  level: %s", rp.level.c_str());
        std::string imp = rp.impact;
        if (const size_t u = imp.rfind("BULLETHIT_"); u != std::string::npos)
        {
          imp = imp.substr(u + 10);
        }
        ImGui::TextWrapped("  impact type: %s (Rare's surface %d; its bullet sound %s), %.1f m away", imp.c_str(), rp.surface, rp.impact.c_str(),
                           rp.dist_cm / 100.0f);
        if (!rp.object.empty())
        {
          ImGui::TextWrapped("  placed object: %s", rp.object.c_str());
        }
      }
      ImGui::Separator();

      if (g_tab == 0)
      {
        ImGui::TextUnformatted("TRACED MATERIAL");
        if (!g_full_before)
        {
          ImGui::TextWrapped("  path tracing is off (pdz_pt_full_Thu03Dec): only Rare's data above. Turn tracing on to see and change the traced material.");
        }
        else if (!in.have || !in.pick.ps)
        {
          ImGui::TextWrapped("  %s", g_show_off ? "showing tracing OFF: untick it to read the traced material" : "reading ... (or nothing traced under the crosshair)");
        }
        else
        {
          const float rough = in.has_row && in.row.roughness_owner > 0.0f ? in.row.roughness_owner : RoughFromGloss(in.pick.expo);
          ImGui::Text("  material program: %016llX", static_cast<unsigned long long>(in.pick.ps));
          ImGui::Text("  piece: %016llX%s", static_cast<unsigned long long>(in.pick.key), in.piece_row ? " (has its own row)" : "");
          ImGui::Text("  kind: %s", KindName(in.kind));
          ImGui::TextWrapped("    from: %s", in.kind_from.c_str());
          ImGui::TextWrapped("  Rare's impact surface here: %s", in.surface.c_str());
          if (in.has_row && in.row.impact[0])
          {
            ImGui::TextWrapped("  Rare's impacts on this program: %s", in.row.impact);
          }
          ImGui::Text("  roughness %.2f%s   (Rare's gloss %.0f)", rough, in.has_row && in.row.roughness_owner > 0.0f ? " (the owner's)" : "", in.pick.expo);
          ImGui::Text("  base colour");
          ImGui::SameLine();
          Colour("##albedo", in.pick.albedo);
          ImGui::SameLine();
          ImGui::Text("%.2f %.2f %.2f", in.pick.albedo[0], in.pick.albedo[1], in.pick.albedo[2]);
          ImGui::Text("  reflectance");
          ImGui::SameLine();
          Colour("##f0", in.pick.f0);
          ImGui::SameLine();
          ImGui::Text("%.2f %.2f %.2f", in.pick.f0[0], in.pick.f0[1], in.pick.f0[2]);
          ImGui::Text("  Rare's painted reflection: %.2f", in.pick.env);
          if (in.glow)
          {
            ImGui::Text("  glows: yes, strength %.2f in the light table%s", in.glow_strength, in.glow_seen_only ? " (seen only)" : "");
          }
          else
          {
            ImGui::Text("  glows: no glow row in the light table");
          }
          ImGui::TextWrapped("  shared: %u traced pieces loaded now use this program%s; other levels: no table yet (only the Nightclub's)", in.live_pieces,
                             in.has_row && in.row.pieces >= 0 ? fmt::format(" ({} in the Nightclub census)", in.row.pieces).c_str() : "");
          ImGui::Text("  at %.0f %.0f %.0f, %.1f m", in.pick.p[0], in.pick.p[1], in.pick.p[2], in.pick.dist / 100.0f);
          if (!in.level_active)
          {
            ImGui::TextWrapped("  The materials table is not active here (it is the Nightclub's; pdz_pt_data_tables_Mon07Dec %s): changes are off.",
                               in.tables_on ? "on" : "OFF");
          }
        }
        ImGui::Separator();
        ImGui::TextUnformatted("CHANGE IT (saved to pt_data\\materials_Mon07Dec.toml, a dated backup first)");
        ImGui::TextUnformatted("  for:");
        ImGui::SameLine();
        if (ImGui::RadioButton("the whole program", !g_piece_target)) g_piece_target = false;
        ImGui::SameLine();
        if (ImGui::RadioButton("this piece only", g_piece_target)) g_piece_target = true;
        ImGui::BeginDisabled(!in.level_active || !in.pick.ps);
        if (ImGui::Button("Metal (X)")) SetKindAction(data::Kind::kMetal, g_piece_target);
        ImGui::SameLine();
        if (ImGui::Button("Non-metal (A)")) SetKindAction(data::Kind::kDielectric, g_piece_target);
        ImGui::SameLine();
        if (ImGui::Button("Glass (Y)")) SetKindAction(data::Kind::kGlass, g_piece_target);
        if (ImGui::Button("Shinier (RB)")) RoughStep(-1, g_piece_target);
        ImGui::SameLine();
        if (ImGui::Button("Duller (LB)")) RoughStep(+1, g_piece_target);
        ImGui::EndDisabled();
        ImGui::SameLine();
        size_t undo_n = 0;
        {
          std::lock_guard<std::mutex> lock(g_undo_mutex);
          undo_n = g_undo.size();
        }
        ImGui::BeginDisabled(undo_n == 0);
        if (ImGui::Button(fmt::format("Undo (Back) [{}]", undo_n).c_str())) UndoLast();
        ImGui::EndDisabled();
        if (!last_edit.empty())
        {
          ImGui::TextWrapped("  last change: %s", last_edit.c_str());
        }
      }
      else
      {
        ImGui::TextUnformatted("LIGHTS REACHING THE SPOT (the Nightclub's light table)");
        if (!in.level_active)
        {
          ImGui::TextWrapped("  The light table is not active here (it is the Nightclub's, with pdz_pt_data_tables_Mon07Dec on).");
        }
        else if (in.lights.empty())
        {
          ImGui::TextUnformatted("  none of the table's lights reaches this spot");
        }
        for (const data::LightNear &l : in.lights)
        {
          Colour(fmt::format("##l{:08X}", l.row.id).c_str(), l.row.colour);
          ImGui::SameLine();
          ImGui::Text("%08X %-6s %s, %.0f cm away (reach %.0f cm)", l.row.id, l.row.kind,
                      l.row.value < 0.0f ? "OFF (gives no light)" : fmt::format("ON, strength {:.0f}", l.row.value).c_str(), l.dist,
                      std::max(l.row.reach, l.row.reach_rare));
        }
      }
      ImGui::Separator();

      // notes
      ImGui::Text("NOTE (to %s, with a screenshot)", std::string(REXCVAR_GET(pdz_pt_inspector_notes_dir_Mon07Dec)).c_str());
      const auto *names = g_tab == 0 ? kMaterialTags : kLightTags;
      const uint32_t count = g_tab == 0 ? uint32_t(std::size(kMaterialTags)) : uint32_t(std::size(kLightTags));
      for (uint32_t i = 0; i < count; ++i)
      {
        bool on = (g_tags & (1u << i)) != 0;
        if (i % 3 != 0)
        {
          ImGui::SameLine();
        }
        const std::string label = (g_tag_cursor == i ? std::string("> ") : std::string()) + names[i];
        if (ImGui::Checkbox(label.c_str(), &on))
        {
          g_tags ^= 1u << i;
        }
      }
      ImGui::InputTextMultiline("##note", g_text.data(), g_text.size(), ImVec2(-1, 70));
      if (ImGui::Button("Save note (Start)"))
      {
        SaveNote();
      }
      ImGui::SameLine();
      if (ImGui::Button("Close (B)"))
      {
        Close();
      }
      if (!g_status.empty())
      {
        ImGui::TextWrapped("%s", g_status.c_str());
      }
      ImGui::Separator();
      ImGui::TextWrapped("Controller: X metal, A non-metal, Y glass (D-pad left/right: program or piece), RB shinier, LB duller, Back undo, "
                         "D-pad up/down + RT a tag, LT the other tab, Start save the note, B close.");
      ImGui::End();
      if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
      {
        Close();
      }
    }

    class InspectorDialog final : public rex::ui::ImGuiDialog
    {
    public:
      explicit InspectorDialog(rex::ui::ImGuiDrawer *drawer) : ImGuiDialog(drawer) {}

    protected:
      void OnDraw(ImGuiIO &io) override
      {
        if (const int32_t t = REXCVAR_GET(pdz_test_inspector_Mon07Dec); t != g_test_seen)
        {
          g_test_seen = t;
          if (t != 0)
          {
            TestAction(t);
          }
        }
        if (g_combo_requests.exchange(0, std::memory_order_relaxed))
        {
          Toggle();
        }
        PollShot();
        if (g_state_serial != 0)
        {
          const RarePoint rp = LastRarePoint();
          if (rp.have && rp.serial >= g_state_serial)
          {
            g_open_snapshot = rp.each;
            REXLOG_INFO("pdz_pt_inspector: state {} (open {}): game clock {:.6f} s, Jo at {:.2f} {:.2f} {:.2f} health {:.3f}, yaw {:.4f} pitch {:.4f}, "
                        "{} objects, places {:.3f}, health {:.3f}",
                        g_state_tag, g_opens, rp.clock, rp.jo[0], rp.jo[1], rp.jo[2], rp.jo_health, rp.yaw, rp.pitch, rp.objects, rp.pos_sum,
                        rp.health_sum);
            g_state_serial = 0;
          }
        }
        if (g_closing)
        {
          const RarePoint rp = LastRarePoint();
          if (rp.have && rp.serial >= g_close_serial)
          {
            REXLOG_INFO("pdz_pt_inspector: state at closing, still frozen (open {}): game clock {:.6f} s, Jo at {:.2f} {:.2f} {:.2f} health {:.3f}, yaw "
                        "{:.4f} pitch {:.4f}, {} objects, places {:.3f}, health {:.3f}",
                        g_opens, rp.clock, rp.jo[0], rp.jo[1], rp.jo[2], rp.jo_health, rp.yaw, rp.pitch, rp.objects, rp.pos_sum, rp.health_sum);
            // which objects moved while frozen (the movers check)
            {
              std::unordered_map<uint32_t, const RarePoint::Obj *> was;
              for (const RarePoint::Obj &ob : g_open_snapshot)
              {
                was[ob.addr] = &ob;
              }
              std::vector<std::pair<float, const RarePoint::Obj *>> moved;
              for (const RarePoint::Obj &ob : rp.each)
              {
                const auto it = was.find(ob.addr);
                if (it == was.end())
                {
                  continue;
                }
                const float dx = ob.p[0] - it->second->p[0], dy = ob.p[1] - it->second->p[1], dz = ob.p[2] - it->second->p[2];
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d > 0.05f)
                {
                  moved.push_back({d, &ob});
                }
              }
              std::sort(moved.begin(), moved.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
              std::string top;
              for (size_t i = 0; i < moved.size() && i < 6; ++i)
              {
                top += fmt::format(" | {:08X} class {:08X} kind {} at {:.0f} {:.0f} {:.0f}: {:.2f} cm", moved[i].second->addr, moved[i].second->cls,
                                   moved[i].second->kind, moved[i].second->p[0], moved[i].second->p[1], moved[i].second->p[2], moved[i].first);
              }
              REXLOG_INFO("pdz_pt_inspector: movers while open {}: {} of {} objects moved more than 0.05 cm{}", g_opens, moved.size(), rp.each.size(), top);
            }
            FinishClose();
          }
          else if (++g_close_frames > 60)
          {
            REXLOG_INFO("pdz_pt_inspector: state at closing: no answer from the game in 60 frames (not in a level?)");
            FinishClose();
          }
          return;
        }
        if (!g_open)
        {
          return;
        }
        ++g_frames;
        // the table's facts for the pick, a few times a second; Rare's ray once a second
        if (g_frames % 10 == 0)
        {
          pt::InspectDo([](const pt::InspectPick &s) { Gather(s); });
        }
        if (g_frames % 60 == 0)
        {
          g_rare_serial = AskRarePoint();
        }
        PadControls();
        if (g_open && !g_closing)
        {
          DrawPanel(io);
        }
      }
    };
    std::unique_ptr<InspectorDialog> g_dialog;
  } // namespace

  // The game thread: each read of pad 0 (test_harness.cpp's XInputGetState hook). Both stick clicks together open the
  // inspector and never reach the game; one alone is held back 0.1 s in case the other follows, then passed on (a tap
  // shorter than that is passed on whole, after it).
  void OnPadState(uint8_t *base, uint32_t user, uint32_t state)
  {
    if (user != 0 || !REXCVAR_GET(pdz_pt_inspector_pad_combo_Mon07Dec) || g_open_flag.load(std::memory_order_relaxed))
    {
      g_combo = Combo{};
      return;
    }
    uint8_t *p = base + state + 4; // XINPUT_GAMEPAD.wButtons (big-endian)
    uint16_t b = uint16_t((uint16_t(p[0]) << 8) | p[1]);
    const uint16_t clicks = b & (kLS | kRS);
    const auto now = Clock::now();
    Combo &c = g_combo;
    c.passed &= clicks; // (released clicks are no longer the game's)
    auto start_combo = [&]() {
      c.combo = true;
      c.held_back = 0;
      g_combo_requests.fetch_add(1, std::memory_order_relaxed);
      b &= uint16_t(~(kLS | kRS));
    };
    if (c.combo)
    {
      if (clicks == 0)
      {
        c.combo = false;
      }
      b &= uint16_t(~(kLS | kRS));
    }
    else if (c.held_back != 0)
    {
      if (clicks == (kLS | kRS) && c.passed == 0)
      {
        start_combo(); // the other click inside the window: neither reached the game
      }
      else if ((clicks & c.held_back) == 0)
      {
        // released inside the window: the tap goes to the game now, whole
        c.replay = c.held_back;
        c.replay_until = now + std::chrono::milliseconds(60);
        c.held_back = 0;
      }
      else if (now - c.since >= std::chrono::milliseconds(100))
      {
        c.passed |= c.held_back; // the window is over: the game's from now
        c.held_back = 0;
      }
      else
      {
        b &= uint16_t(~c.held_back);
      }
    }
    else if (const uint16_t down = uint16_t(clicks & ~c.passed); down != 0)
    {
      if (down == (kLS | kRS))
      {
        start_combo(); // both in the same read
      }
      else if (c.passed == 0)
      {
        c.held_back = down;
        c.since = now;
        b &= uint16_t(~down);
      }
      // (else: the other click already reached the game: no combo, nothing held back)
    }
    if (c.replay != 0)
    {
      if (now < c.replay_until)
      {
        b |= c.replay;
      }
      else
      {
        c.replay = 0;
      }
    }
    p[0] = uint8_t(b >> 8);
    p[1] = uint8_t(b);
  }

  void Init(rex::ui::ImGuiDrawer *drawer, std::function<rex::input::InputSystem *()> input)
  {
    g_input = std::move(input);
    g_dialog = std::make_unique<InspectorDialog>(drawer);
    rex::ui::RegisterBind("bind_pt_inspector_Mon07Dec", "Pause",
                          "Path tracing: the material inspector (p25): opens a panel for the surface under the crosshair, the game paused",
                          [] { Toggle(); });
  }

  bool IsOpen() { return g_open_flag.load(std::memory_order_relaxed); }
} // namespace pdz::inspector
