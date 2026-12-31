// Gameplay preset (Wed 2 Dec 2026): Original / Restored as whole columns of switches.
//
// Restored is the default. Original is Rare's Xbox 360 game exactly as it shipped, but playable: on top of higher
// resolution, higher frame rate and mouse / keyboard it keeps only the fixes for game-breaking problems (crashes, soft
// locks), the timing fixes that make 120 fps play like the 360, renderer accuracy fixes, and Rare's own title-update
// fixes. Everything that changes Rare's design or behaviour is off in Original. The switches whose Original value differs
// from the Restored value are in gameplay_preset_table_Wed02Dec.h.
//
// pdz_gameplay_preset_Wed02Dec (Fri 4 Dec, 1.0.5):
//   ""          nothing picked yet (a new install, or a settings file from 1.0.4 or older): every switch as it is. The
//               compiled defaults are the Restored column, so this IS Restored until a line in the settings file says
//               otherwise; with such a line it shows as Custom. No line is ever overridden.
//   "custom"    the same: every switch as set.
//   "restored" / "original"  picked by the player: each listed switch is set to that column at start, for this run only.
//               The settings file's own lines stay in the file and count again with Custom. A switch set on the command
//               line is left alone.
// Applied once at start, after the settings files and the settings window. At every level start the listed switches are
// logged against the column, and the cover / squad settings against their 1.0.4 values (since 2.0 eight cover rows are
// Restored's and differ from 1.0.4 there: the line names them).
#include <cstdlib>
#include <string>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "cover_squad_104_Fri04Dec.h"
#include "gameplay_preset_Fri04Dec.h"
#include "gameplay_preset_table_Wed02Dec.h"

REXCVAR_DEFINE_STRING(pdz_gameplay_preset_Wed02Dec, "", "Gameplay",
                      "The Gameplay tab's choice, applied when the game starts: \"original\" = Rare's Xbox 360 game as it "
                      "shipped, with only higher resolution, higher frame rate, mouse and keyboard, and fixes for "
                      "crashes and game-breaking problems; \"restored\" = PDZ Restored's own values. Both set every "
                      "gameplay switch, whatever this file says. \"custom\" or empty = each switch as this file says "
                      "(Restored's values where it says nothing)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_restored_modes_maps_Thu03Dec, true, "Gameplay",
                    "The settings window's \"Restored modes and maps\" row (Thu 3 Dec): the modes and maps PDZ Restored "
                    "adds to the menus: Counter Operative, Rare's cut multiplayer scenarios (Plant the Flag, Protection) "
                    "and their bots, bots in DarkOps Sabotage, 32-player Infection, and Rare's map packs if installed. "
                    "On by default, and NOT changed by the Original / Restored choice: Original keeps them unless this "
                    "is off. false = only the modes and maps of the Xbox 360 disc")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_settings_version_Fri04Dec, 0, "Gameplay",
                     "Which release's settings file this is (105 = 1.0.5). 0 = older: the few lines 1.0.4 wrote for "
                     "everybody and 1.0.5 changed are changed once, when the game starts. Leave it alone")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::gameplay_preset
{
  namespace
  {
    std::string g_start_line; // logged at the first level start too (Apply runs before the log file is open)
    std::string g_migrated;
    std::vector<std::pair<std::string, std::string>> g_migrated_lines;

    int Column()
    {
      const std::string v = REXCVAR_GET(pdz_gameplay_preset_Wed02Dec);
      return v == "original" ? 0 : v == "restored" ? 1 : -1;
    }
    std::string Norm(std::string v)
    {
      while (v.size() >= 2 && v.front() == '"' && v.back() == '"')
      {
        v = v.substr(1, v.size() - 2);
      }
      // numbers: 1 / 1.0 / 1.000000 compare equal
      char *end = nullptr;
      const double d = std::strtod(v.c_str(), &end);
      if (!v.empty() && end && *end == 0)
      {
        return fmt::format("{:g}", d);
      }
      return v;
    }
    bool ByHand(const char *name) // the command line / the environment: never overridden
    {
      const auto s = rex::cvar::GetFlagSource(name);
      return s == rex::cvar::Source::kCommandLine || s == rex::cvar::Source::kEnvironment;
    }
  } // namespace

  // The gameplay switches that are not at their Restored value now (the modes-and-maps and Graphics rows not counted).
  int OwnSwitches(std::string *list)
  {
    int n = 0;
    for (const Row &r : kRows)
    {
      const std::string now = r.group == 0 ? Norm(rex::cvar::GetFlagByName(r.name)) : std::string();
      if (r.group == 0 && now != Norm(r.restored))
      {
        ++n;
        if (list && list->size() < 600)
        {
          *list += fmt::format("{}{} = {}", list->empty() ? "" : ", ", r.name, now);
        }
      }
    }
    return n;
  }

  int Shown()
  {
    const std::string v = REXCVAR_GET(pdz_gameplay_preset_Wed02Dec);
    return v == "restored" ? 0 : v == "original" ? 1 : v == "custom" ? 2 : OwnSwitches(nullptr) == 0 ? 0 : 2;
  }

  const char *ShownName()
  {
    const int s = Shown();
    return s == 0 ? "Restored" : s == 1 ? "Original" : "Custom";
  }

  // 1.0.4 copied its whole settings template into the player's file, so its values look like the player's own. The lines
  // whose value 1.0.5 changed for everybody are read with the new value (the settings window then writes them).
  void Migrate()
  {
    if (REXCVAR_GET(pdz_settings_version_Fri04Dec) >= 105)
    {
      return;
    }
    const struct
    {
      const char *name, *from, *to;
    } moved[] = {
        {"pdz_ultrawide_Mon30Nov", "off", "auto"},                         // the view fills the screen's own shape
        {"pdz_fix_character_hit_flesh_only_Mon30Nov", "true", "false"},    // armour sounds like armour
    };
    for (const auto &m : moved)
    {
      if (rex::cvar::GetFlagSource(m.name) == rex::cvar::Source::kConfig && Norm(rex::cvar::GetFlagByName(m.name)) == m.from &&
          rex::cvar::SetFlagByName(m.name, m.to))
      {
        g_migrated += fmt::format("{}{} = {} -> {}", g_migrated.empty() ? "" : ", ", m.name, m.from, m.to);
        g_migrated_lines.push_back({m.name, m.to[0] == 'a' ? fmt::format("\"{}\"", m.to) : std::string(m.to)});
      }
    }
    g_migrated_lines.push_back({"pdz_settings_version_Fri04Dec", "105"});
  }
  const std::vector<std::pair<std::string, std::string>> &MigratedLines() { return g_migrated_lines; }

  // Once, at start (perfectdarkzerorecomp_app.h, after the settings window).
  void Apply()
  {
    const int col = Column();
    // (Thu 3 Dec) the "Restored modes and maps" rows (group 1) follow their own switch, whatever the preset. With no
    // preset (custom) they are only touched when that switch is off.
    const bool modes = REXCVAR_GET(pdz_restored_modes_maps_Thu03Dec);
    std::string own;
    const int n_own = OwnSwitches(&own);
    int set = 0, kept = 0, failed = 0;
    std::string missing;
    for (const Row &r : kRows)
    {
      const char *v = nullptr;
      if (r.group == 1)
      {
        v = modes ? (col >= 0 ? r.restored : nullptr) : r.original;
      }
      else if (r.group == 2)
      {
        v = col == 0 ? r.original : nullptr; // Restored: as the Graphics tab's row says
      }
      else if (col >= 0)
      {
        v = col == 0 ? r.original : r.restored;
      }
      if (!v)
      {
        continue;
      }
      if (ByHand(r.name))
      {
        ++kept;
      }
      else if (rex::cvar::SetFlagByName(r.name, v))
      {
        ++set;
      }
      else
      {
        ++failed;
        missing += missing.size() < 400 ? fmt::format(" {}", r.name) : std::string();
      }
    }
    if (col >= 0)
    {
      g_start_line = fmt::format("{} (picked): {} switches set to that column{}{}{}", col == 0 ? "ORIGINAL" : "RESTORED", set,
                                 kept ? fmt::format(", {} left as the command line says", kept) : std::string(),
                                 failed ? fmt::format(", {} NOT set (unknown name?):{}", failed, missing) : std::string(),
                                 n_own ? fmt::format("; {} settings of your own in the settings file are not used (they count with Custom): {}", n_own, own)
                                       : std::string());
    }
    else if (n_own == 0)
    {
      g_start_line = "RESTORED (the default; no switch overridden)";
    }
    else
    {
      g_start_line = fmt::format("CUSTOM: your own settings kept, {} differ from Restored: {}", n_own, own);
    }
    g_start_line += fmt::format("; Restored modes and maps {}", modes ? "on" : "OFF");
    if (!g_migrated.empty())
    {
      g_start_line += "; an older release's settings file, read with 1.0.5's values: " + g_migrated;
    }
  }

  // Once the log is open (OnPostInitLogging).
  void LogStart() { REXLOG_INFO("pdz_gameplay_preset: {}", g_start_line); }

  // At every level start (game_pace.cpp): the listed switches against the preset's column.
  void LogAtLevelStart(const std::string &level)
  {
    const int col = Column();
    const bool modes = REXCVAR_GET(pdz_restored_modes_maps_Thu03Dec);
    const int shown = Shown(); // with nothing picked: Restored when every switch has its value
    int match = 0, differ = 0, checked = 0;
    std::string lines = fmt::format(" pdz_restored_modes_maps_Thu03Dec={} (its rows are marked [M])", modes), diffs;
    for (const Row &r : kRows)
    {
      const std::string now = Norm(rex::cvar::GetFlagByName(r.name));
      const bool is_orig = now == Norm(r.original), is_rest = now == Norm(r.restored);
      // (Thu 3 Dec) a modes-and-maps row is checked against its own switch; a Graphics row only with Original
      const int want = r.group == 1 ? (modes ? 1 : 0) : r.group == 2 ? (shown == 1 ? 0 : -1) : shown == 1 ? 0 : shown == 0 ? 1 : -1;
      const bool ok = want == 0 ? is_orig : want == 1 ? is_rest : true;
      checked += want >= 0;
      match += want >= 0 && ok;
      if (!ok)
      {
        ++differ;
        if (diffs.size() < 1500)
        {
          diffs += fmt::format(" {}={} (wanted {})", r.name, now, want == 0 ? r.original : r.restored);
        }
      }
      lines += fmt::format(" {}={}{}{}", r.name, now, is_orig && !is_rest ? "[O]" : is_rest && !is_orig ? "[R]" : "",
                           r.group == 1 ? "[M]" : r.group == 2 ? "[G]" : "");
    }
    REXLOG_INFO("pdz_gameplay_preset: level {}: {} ({}): {} of {} switches as the column{}", level, ShownName(),
                col >= 0 ? "picked" : "each switch as set", match, checked,
                differ ? fmt::format("; {} DIFFER:{}", differ, diffs) : std::string(": all match"));
    REXLOG_INFO("pdz_gameplay_preset: level {}: every switch ([O] = Original's value, [R] = Restored's):{}", level, lines);
    // Cover and squad (Fri 4 Dec): 1.0.5 played them as 1.0.4 did. (Wed 30 Dec) 2.0's Restored has eight cover rows of its
    // own (gameplay_preset_table_Wed02Dec.h); this line still measures against 1.0.4 and lists what differs.
    int same = 0, n_new = 0, new_off = 0;
    std::string other, all;
    for (const CoverSquad &c : kCoverSquad)
    {
      const std::string now = Norm(rex::cvar::GetFlagByName(c.name));
      const bool eq = now == Norm(c.value_104);
      same += eq;
      n_new += c.since_104;
      new_off += c.since_104 && eq;
      if (!eq)
      {
        other += fmt::format(" {}={} (1.0.4: {})", c.name, now, c.value_104);
      }
      all += fmt::format(" {}={}", c.name, now);
    }
    REXLOG_INFO("pdz_cover_squad: level {}: {} of {} cover and squad settings as in 1.0.4{}; added since 1.0.4: {} of {} off", level,
                same, std::size(kCoverSquad), other.empty() ? std::string(": all match") : "; DIFFERENT:" + other, new_off, n_new);
    REXLOG_INFO("pdz_cover_squad: level {}:{}", level, all);
  }
} // namespace pdz::gameplay_preset
