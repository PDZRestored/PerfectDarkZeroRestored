// Testing tools for repeatable multiplayer test matches (stage 2 M5: the heavy MP case). TU3 addresses. Both cvars
// default to no effect; nothing here changes a match without them.
//
// pdz_test_mp_setup = "bots=31,points=15,time=10,map=urban,scenario=dm" (any subset; "fresh" alone = only the first
// point below):
// - Rare's saved setup is ignored. The Combat Arena setup is saved per mode / scenario in the profile at match start
//   (pdzsave.dat; the "saving" notification) and loaded when the setup opens: sub_823BD140 asks sub_823BD1A8 (bit 7
//   of the slot's first byte at profile +8968 + (mode * 6 + scenario) * 28) and then loads options 2-32 except 12 /
//   13 (sub_823BD260 -> sub_82509920, LEVEL is not saved), else Rare's presets (823BAE80, 823BB598). A scripted
//   route that edits values with LEFT / RIGHT therefore starts from the previous run's values (the testdata user
//   folder is reused between runs): with the option on, sub_823BD1A8 answers "nothing saved", so every run starts
//   from Rare's presets as on a fresh profile.
// - The listed values are set through the game's own setter (sub_823B8AD8, the hooked one: player_limit.cpp's
//   max players 16 -> 32 applies) right after the setup loads (sub_823BD140) and again just before the match
//   start's pass over the options (sub_82432678, from cut_scenarios.cpp's hook). Option ids (TU3 name table, index
//   - 3): 1 LEVEL (a map position, sub_823BB108 of the level name), 2 POINTS_LIMIT, 3 TIME_LIMIT, 5 PLAYERS_MAX,
//   19 BOT_COUNT, 20 bot difficulty (key "skill"), 61 MODE, 62 SCENARIO, 63 DARKOPS_SCENARIO, 77 BOT_MAXCOUNT. The bot count setter clamps to max
//   players - humans and the bot limit, so max players (5) and the bot limit (77) are raised first when needed. The
//   mode itself is never changed (the script picks DEATHMATCH / DARK OPS): a scenario of the other mode is skipped
//   with a warning.
// - Logged: 'pdz_test_mp: <when>: ...' for each apply that changed something, 'pdz_test_mp: match start: in
//   effect ...' after the match start's pass (the option values the match starts with), and, once per match,
//   'pdz_test_mp: all N participants spawned: B bots, H humans' (characters counted at their spawn, so the number
//   of bots really spawned).
//
// pdz_test_spawn_pad = N (default -1 = off): the human player's spawn pad is the N-th free-for-all spawn pad (group
// 0, in the map's spawn list order; BUG_AUDIT.md "Spawn pads per map": Urban (Chinatown) has 93). Every spawn goes
// through sub_825ADF80 (character): Deathmatch picks the pad index with sub_8216A190 (participant; the free-for-all
// chooser: a random pad far from the others) and DarkOps through the mode's vtable +120, which in turn calls
// sub_8216A190 (DarkOps base 82421408, Duel 82425F80); the node is stored at character +4024, the position is the
// node's +16 and the facing comes from the node's +28 (Rare's own math, then sub_825AD148 move and sub_825AD3B0
// pitch / yaw for a human, type 2 at character +12). The option replaces sub_8216A190's answer during a human's
// spawn, so position and facing are the pad's, every run. Logged at each human spawn: 'pdz_test_mp: human spawn:
// pad ...' with the pad, position, the pad's +28 values and the yaw / pitch Rare applied, and whether the pin took
// (modes that never call sub_8216A190 for the human are reported as not pinned).
//
// pdz_test_mp_snapshot_s = N (default 0 = off; stage 2 M5 determinism check for compiler experiments, with
// pdz_random_seed, pdz_test_mp_setup and pdz_test_spawn_pad): every N seconds of match time one line
//   pdz_test_mp: snapshot #k t=<match s> swap <n> | H0: pos (x, y, z) kills K deaths D score S | B1: ...
//     | hash H khash C
// (every player / bot participant, humans first, then slot order), one more at match end ("end") and at test exit
// ("exit", only while the match still runs), and a 'pdz_test_mp: SUMMARY (<why>)' line at match end and at test
// exit (pdz::test::LogSummary): per participant kills / deaths / score / suicides and the kill matrix sums, the
// totals, the hash chain and every snapshot's hash. PDZRenderResearch native/tools/mpsnap_compare.py compares two
// logs. TU3 data read (no guest calls):
// - match clock 82E2C578 (ms; cut_scenarios.cpp kGameClock): the host's match-over check sub_8243B668 compares
//   (state +12548 == 5 ? now +0 : stop time +12560) - start +12556 with the time limit (settings +4408 minutes x
//   60000). Start / stop are set by sub_8243DB08 (match start) and sub_8243E108 (set elapsed). t = that elapsed ms
//   / 1000, so the snapshots follow the game's own match clock (which runs on the CPU timebase dt, real time).
// - swap: the game's frame counter 82D6BFD8 +136 (sub_82140500, one per main tick = one Swap) since snapshot #0.
// - participants: list 82E34224 (+4 next), +944 kind (2 player, 3 bot), +924 slot (0-63), +964 character (+48
//   position), +80 info. The info's netvars keep their value at +12: the kill bookkeeping sub_8243F498 (r3 killer,
//   r4 victim, r6 the one credited with the score) reads it there and writes through sub_824CCD80. +1084 score
//   (points: the end screen 823AEEE0, the points-limit check 82422188 and mp_announcer.cpp read it), +1188 kills
//   (+1 for the killer, also copied to the profile stats +6124), +1292 deaths (+1 for the victim; Duel's HUD
//   82425518 prints it as DEATHS), +1240 suicides (+1 with score -1; also DarkOps 82420790). Those writes are gated
//   on the participant's +12 object's +12 byte (inferred: the owning machine, so offline everyone). The participant
//   record's kill matrix, written unconditionally by sub_8243F498: killer +(32 + victim slot) * 4 += 1, victim
//   +(96 + killer slot) * 4 += 1; its sums are in the SUMMARY as a cross-check ("matrix kills/deaths").
// - hash: FNV-1a 32 over slot, kind, the position rounded to 0.1 units, kills, deaths and score of each participant
//   in line order; khash: the same without the position; chain / kchain: FNV-1a over the snapshot hashes in order.
// Read from the host's per-frame match-over check (mp_announcer.cpp's sub_8243B668 hook, game thread): a frame
// without a snapshot reads a few words and compares; nothing is allocated. The test exit runs in the Swap hook (game
// thread too).
#include <chrono>
#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "../game_cvars.h"
#include "hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)
#include "guest_readable_Sat21Nov.h" // pdz::guestmem::Ok (Mon 23 Nov night: the test kill tool)
#include "render/test_harness.h" // pdz::test::LogMpSnapshotSummary
#include "motion_test_Mon14Dec.h" // (Mon 14 Dec) pdz_test_motion_Mon14Dec

REX_EXTERN(__imp__sub_823B8340); // option getter (id) -> value
REX_EXTERN(sub_823B8AD8);        // option setter (id, value): the hooked one (cut_scenarios.cpp)
REX_EXTERN(sub_824CC0C0);        // a replicated byte value's setter (value object, v), range-checked
REX_EXTERN(sub_82187D18);        // Rare's team-list filing (character), as after every MP write of +128
void PdzTestMpSplitBots(PPCContext &ctx, uint8_t *base, const char *when);
REX_EXTERN(__imp__sub_823BB108); // level name -> LEVEL position
REX_EXTERN(sub_8248C658);        // local humans in the setup
REX_EXTERN(__imp__sub_823BD140);
REX_EXTERN(__imp__sub_823BD1A8);
REX_EXTERN(__imp__sub_825ADF80);
REX_EXTERN(__imp__sub_8216A190);
REX_EXTERN(__imp__sub_825AD3B0);
REX_EXTERN(sub_825AD148); // move a character (character, &position, 0): pdz_test_warp
REX_EXTERN(sub_825AD3B0); // a human's look angles (character, f1 pitch, f2 yaw; radians): pdz_test_warp
REX_EXTERN(sub_824FE9D0); // Rare's "out of cover" (player, r4 = at once): pdz_test_warp (Mon 30 Nov)
REX_EXTERN(sub_82590E30); // Rare's turret emergency evacuation (turret): the gunner is off at once (pdz_test_warp, Thu 10 Dec)
REX_EXTERN(sub_825AAAD0); // the context action callback (player, target): target == player = take the cover on offer

namespace
{
  constexpr uint32_t kOptionLevel = 1, kOptionPoints = 2, kOptionTime = 3, kOptionPlayersMax = 5;
  constexpr uint32_t kOptionBots = 19, kOptionMode = 61, kOptionScenario = 62, kOptionDarkOpsScenario = 63;
  constexpr uint32_t kOptionBotLimit = 77;
  constexpr int32_t kMaxPlayers = 32;

  constexpr uint32_t kPadManager = 0x82D6C068;      // -> pad manager
  constexpr uint32_t kPadSpawnList = 1100;          // pad manager: spawn list (count, entries)
  constexpr uint32_t kPadEntrySize = 820;           // entry: +0 node, +4 group (0 = free-for-all)
  constexpr uint32_t kNodePosition = 16;            // node: position (vec3)
  constexpr uint32_t kNodeAngles = 28;              // node: the facing data Rare turns into the yaw (vec3)
  constexpr uint32_t kParticipantList = 0x82E34224; // -> first participant (+4 next)
  constexpr uint32_t kParticipantCharacter = 964;   // participant: its character
  constexpr uint32_t kCharacterType = 12;           // character: 2 = human player
  constexpr uint32_t kCharacterPosition = 48;       // character: position (vec3)
  constexpr uint32_t kCharacterSpawnNode = 4024;    // character: the spawn node sub_825ADF80 used
  constexpr uint32_t kBotVtable = 0x820BF3B8;       // bot character class
  constexpr uint32_t kAnglesReturn = 0x825AE2B8;    // sub_825ADF80's call of sub_825AD3B0 (a human's spawn)

  uint32_t Load32(const uint8_t *base, uint32_t address)
  {
    const uint8_t *p = base + address;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }

  float LoadFloat(const uint8_t *base, uint32_t address)
  {
    const uint32_t bits = Load32(base, address);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  }

  bool IsGuestPointer(uint32_t address)
  {
    return address >= 0x00010000u && address < 0xFFFF0000u;
  }

  int32_t Call(PPCContext &ctx, uint8_t *base, PPCFunc *fn, uint32_t r3, uint32_t r4 = 0)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = r3;
    frame.ctx.r4.u64 = r4;
    fn(frame.ctx, base);
    return int32_t(frame.ctx.r3.u32);
  }

  int32_t Get(PPCContext &ctx, uint8_t *base, uint32_t id)
  {
    return Call(ctx, base, __imp__sub_823B8340, id);
  }

  // --- pdz_test_mp_setup ---

  struct Level
  {
    const char *key;
    uint32_t name; // level name in the image (sub_823BB108)
    const char *menu;
  };
  constexpr Level kLevels[] = {
      {"subway", 0x82090EAC, "Subway"},   {"urban", 0x820A3DD4, "Urban"},       {"desert", 0x820A3D88, "Desert"},
      {"temple", 0x820CD47C, "Temple"},   {"oldtown", 0x820CD428, "Old Town"},  {"tower", 0x820CD498, "Tower"},
      {"facility", 0x820AD068, "Facility"}, {"ruin", 0x820AD088, "Ruin"},
  };

  struct Scenario
  {
    const char *key;
    int32_t mode; // option 61: 0 Deathmatch, 1 DarkOps
    int32_t value;
  };
  constexpr Scenario kScenarios[] = {
      {"dm", 0, 0},          {"killcount", 0, 0}, {"tkc", 0, 1},        {"teamkillcount", 0, 1},
      {"ctf", 0, 2},  {"artefact", 0, 6},         {"tg", 0, 4},        {"territorial", 0, 4}, {"eradication", 1, 0},
      {"onslaught", 1, 1},   {"infection", 1, 2}, {"sabotage", 1, 3},  {"duel", 1, 4}, {"teamduel", 1, 4},
      {"ptf", 0, 3},         {"protection", 0, 5}, // the cut Deathmatch scenarios (pdz_mp_cut_scenarios)
  };

  struct Wanted
  {
    std::string text; // the cvar value this was parsed from
    bool active = false;
    int32_t bots = -1, points = -1, time = -1, teams = -1, skill = -1;
    bool split = false; // Wed 25 Nov: 'split=1' deals the bots out over the teams (Rare's set-team handler 824743E8)
    std::vector<std::pair<uint32_t, int32_t>> options; // Wed 25 Nov: 'optN=V', any option id N (e.g. opt21 = BOT_TEAMALLOC)
    const Level *level = nullptr; // map by name
    int32_t level_position = -1;  // map by number (a LEVEL position)
    const Scenario *scenario = nullptr;
  };

  std::mutex g_wanted_mutex;
  Wanted g_wanted;

  int32_t ParseInt(const std::string &text, bool &ok)
  {
    char *end = nullptr;
    const long v = std::strtol(text.c_str(), &end, 10);
    ok = !text.empty() && end && *end == '\0' && v >= 0 && v <= 1000;
    return int32_t(v);
  }

  // The parsed cvar (re-parsed when its text changes; errors logged once per text).
  Wanted CurrentWanted()
  {
    const std::string text = REXCVAR_GET(pdz_test_mp_setup);
    std::lock_guard<std::mutex> lock(g_wanted_mutex);
    if (text == g_wanted.text)
    {
      return g_wanted;
    }
    Wanted w;
    w.text = text;
    w.active = !text.empty();
    std::stringstream ss(text);
    std::string item;
    while (std::getline(ss, item, ','))
    {
      item.erase(std::remove_if(item.begin(), item.end(), [](unsigned char c) { return c == ' ' || c == '\t'; }),
                 item.end());
      std::transform(item.begin(), item.end(), item.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      if (item.empty() || item == "fresh")
      {
        continue;
      }
      const size_t eq = item.find('=');
      const std::string key = item.substr(0, eq), value = eq == std::string::npos ? std::string() : item.substr(eq + 1);
      bool ok = false;
      if (key == "bots")
      {
        w.bots = std::min(ParseInt(value, ok), kMaxPlayers - 1);
      }
      else if (key == "points")
      {
        w.points = ParseInt(value, ok);
      }
      else if (key == "time")
      {
        w.time = ParseInt(value, ok);
      }
      else if (key == "teams")
      {
        w.teams = ParseInt(value, ok); // DARKVALUE_TEAM_COUNT (option 4)
      }
      else if (key == "split")
      {
        w.split = ParseInt(value, ok) != 0;
      }
      else if (key == "skill")
      {
        w.skill = ParseInt(value, ok); // bot difficulty (option 20, as cut_scenarios.cpp's 'bot difficulty' line)
      }
      else if (key == "map")
      {
        for (const Level &l : kLevels)
        {
          if (value == l.key || (value == "chinatown" && std::strcmp(l.key, "urban") == 0) ||
              (value == "africa" && std::strcmp(l.key, "oldtown") == 0))
          {
            w.level = &l;
            ok = true;
          }
        }
        if (!ok)
        {
          w.level_position = ParseInt(value, ok); // a LEVEL position (map pack maps have no name string)
        }
      }
      else if (key.rfind("opt", 0) == 0 && key.size() > 3)
      {
        bool ok_id = false;
        const int32_t id = ParseInt(key.substr(3), ok_id);
        const int32_t v = ParseInt(value, ok);
        ok = ok && ok_id;
        if (ok)
        {
          w.options.emplace_back(uint32_t(id), v);
        }
      }
      else if (key == "scenario")
      {
        for (const Scenario &s : kScenarios)
        {
          if (value == s.key)
          {
            w.scenario = &s;
            ok = true;
          }
        }
      }
      if (!ok)
      {
        REXLOG_ERROR("pdz_test_mp: pdz_test_mp_setup item '{}' not understood (keys: bots, points, time, map, "
                     "scenario, teams, skill; e.g. bots=31,points=15,time=10,map=urban,scenario=dm)",
                     item);
      }
    }
    if (w.active)
    {
      REXLOG_INFO("pdz_test_mp: pdz_test_mp_setup '{}': the saved setup is ignored (Rare's presets); bots {}, points "
                  "{}, time {}, map {}, scenario {}, bot difficulty {}",
                  text, w.bots, w.points, w.time,
                  w.level ? w.level->menu : w.level_position >= 0 ? fmt::format("position {}", w.level_position) : "-",
                  w.scenario ? w.scenario->key : "-", w.skill);
    }
    g_wanted = w;
    return w;
  }

  thread_local bool t_applying = false;

  std::string MapName(PPCContext &ctx, uint8_t *base, int32_t position)
  {
    for (const Level &l : kLevels)
    {
      if (Call(ctx, base, __imp__sub_823BB108, l.name) == position)
      {
        return l.menu;
      }
    }
    return fmt::format("map {}", position);
  }

  // Sets the wanted values through the game's setter; one line with what changed.
  void Apply(PPCContext &ctx, uint8_t *base, const char *when)
  {
    if (t_applying)
    {
      return;
    }
    const Wanted w = CurrentWanted();
    if (!w.active)
    {
      return;
    }
    t_applying = true;
    std::string changes, refused;
    const auto set = [&](uint32_t id, const char *name, int32_t want) {
      const int32_t before = Get(ctx, base, id);
      if (before == want)
      {
        return;
      }
      Call(ctx, base, sub_823B8AD8, id, uint32_t(want));
      const int32_t after = Get(ctx, base, id);
      changes += fmt::format("{}{} {} -> {}", changes.empty() ? "" : ", ", name, before, after);
      if (after != want)
      {
        refused += fmt::format("{}{} asked {} kept {}", refused.empty() ? "" : ", ", name, want, after);
      }
    };
    if (w.scenario)
    {
      const int32_t mode = Get(ctx, base, kOptionMode);
      if (mode == w.scenario->mode)
      {
        set(mode == 0 ? kOptionScenario : kOptionDarkOpsScenario, "scenario", w.scenario->value);
      }
      else
      {
        refused += fmt::format("{}scenario {} skipped (mode {} chosen in the menu, {} wanted)",
                               refused.empty() ? "" : ", ", w.scenario->key, mode, w.scenario->mode);
      }
    }
    if (w.level || w.level_position >= 0)
    {
      const int32_t position = w.level ? Call(ctx, base, __imp__sub_823BB108, w.level->name) : w.level_position;
      if (position >= 0)
      {
        set(kOptionLevel, "level", position);
      }
    }
    if (w.bots >= 0)
    {
      const int32_t humans = std::max(1, Call(ctx, base, sub_8248C658, 0));
      const int32_t players = std::min(kMaxPlayers, w.bots + humans);
      if (Get(ctx, base, kOptionPlayersMax) < players)
      {
        set(kOptionPlayersMax, "max players", players);
      }
      if (Get(ctx, base, kOptionBotLimit) < w.bots)
      {
        set(kOptionBotLimit, "bot limit", w.bots);
      }
      set(kOptionBots, "bots", w.bots);
    }
    if (w.points >= 0)
    {
      set(kOptionPoints, "points", w.points);
    }
    if (w.time >= 0)
    {
      set(kOptionTime, "time", w.time);
    }
    if (w.teams >= 0)
    {
      set(4, "teams", w.teams);
    }
    if (w.skill >= 0)
    {
      set(20, "bot difficulty", w.skill);
    }
    for (const auto &[id, v] : w.options)
    {
      set(id, fmt::format("option {}", id).c_str(), v);
    }
    t_applying = false;
    if (!changes.empty() || !refused.empty())
    {
      REXLOG_INFO("pdz_test_mp: {}: {}{}{}", when, changes.empty() ? std::string("nothing to change") : changes,
                  refused.empty() ? "" : " | NOT AS ASKED: ", refused);
    }
  }

  // --- spawn tracking (both cvars) and pdz_test_spawn_pad ---

  thread_local bool t_human_spawn = false; // inside sub_825ADF80 for a human character
  thread_local bool t_pinned = false;      // sub_8216A190's answer was replaced during it
  thread_local double t_pitch = 0.0, t_yaw = 0.0;
  thread_local bool t_angles = false;

  std::unordered_set<uint32_t> g_spawned; // characters spawned this match (game thread)
  bool g_all_logged = false;

  bool SpawnWatch()
  {
    return REXCVAR_GET(pdz_test_spawn_pad) >= 0 || !REXCVAR_GET(pdz_test_mp_setup).empty();
  }

  struct Pad
  {
    int32_t list_index = -1; // index in the spawn list (sub_8216A4B8's)
    uint32_t node = 0;
    uint32_t ffa_count = 0;  // group-0 pads on the map
  };

  // The n-th free-for-all (group 0) spawn pad; list_index -1 when the map has fewer.
  Pad FfaPad(const uint8_t *base, int32_t n)
  {
    Pad pad;
    const uint32_t manager = Load32(base, kPadManager);
    const uint32_t list = IsGuestPointer(manager) ? Load32(base, manager + kPadSpawnList) : 0;
    const uint32_t count = IsGuestPointer(list) ? Load32(base, list) : 0;
    const uint32_t entries = IsGuestPointer(list) ? Load32(base, list + 4) : 0;
    for (uint32_t i = 0; IsGuestPointer(entries) && i < count && i < 4096; ++i)
    {
      const uint32_t entry = entries + i * kPadEntrySize;
      if (base[entry + 4] != 0)
      {
        continue;
      }
      if (int32_t(pad.ffa_count) == n)
      {
        pad.list_index = int32_t(i);
        pad.node = Load32(base, entry);
      }
      ++pad.ffa_count;
    }
    return pad;
  }

  // The spawn list index and free-for-all number of a node (-1 if not a spawn pad).
  std::pair<int32_t, int32_t> PadOfNode(const uint8_t *base, uint32_t node)
  {
    const uint32_t manager = Load32(base, kPadManager);
    const uint32_t list = IsGuestPointer(manager) ? Load32(base, manager + kPadSpawnList) : 0;
    const uint32_t count = IsGuestPointer(list) ? Load32(base, list) : 0;
    const uint32_t entries = IsGuestPointer(list) ? Load32(base, list + 4) : 0;
    int32_t ffa = 0;
    for (uint32_t i = 0; IsGuestPointer(entries) && i < count && i < 4096; ++i)
    {
      const uint32_t entry = entries + i * kPadEntrySize;
      const bool free_for_all = base[entry + 4] == 0;
      if (Load32(base, entry) == node)
      {
        return {int32_t(i), free_for_all ? ffa : -1};
      }
      ffa += free_for_all ? 1 : 0;
    }
    return {-1, -1};
  }

  void OnSpawned(PPCContext &ctx, uint8_t *base, uint32_t character, bool human)
  {
    if (!IsGuestPointer(character))
    {
      return;
    }
    g_spawned.insert(character);
    if (g_all_logged && !human)
    {
      return;
    }
    // Participants and the characters spawned so far this match (counted at their spawn).
    uint32_t participants = 0, bots = 0, humans = 0, spawned = 0;
    for (uint32_t p = Load32(base, kParticipantList); IsGuestPointer(p) && participants < 130; p = Load32(base, p + 4))
    {
      ++participants;
      const uint32_t c = Load32(base, p + kParticipantCharacter);
      if (!IsGuestPointer(c) || !g_spawned.count(c))
      {
        continue;
      }
      ++spawned;
      if (Load32(base, c) == kBotVtable)
      {
        ++bots;
      }
      else if (Load32(base, c + kCharacterType) == 2)
      {
        ++humans;
      }
    }
    if (human)
    {
      const uint32_t node = Load32(base, character + kCharacterSpawnNode);
      const bool has_node = IsGuestPointer(node);
      const auto [list_index, ffa] = has_node ? PadOfNode(base, node) : std::pair<int32_t, int32_t>{-1, -1};
      const int32_t want = REXCVAR_GET(pdz_test_spawn_pad);
      const char *pin = want < 0 ? "no pin asked" : t_pinned && ffa == want ? "PINNED" : "NOT PINNED (Rare's pad)";
      const auto at = [&](uint32_t offset) { return has_node ? LoadFloat(base, node + offset) : 0.0f; };
      REXLOG_INFO("pdz_test_mp: human spawn: pad ffa {} (spawn list {}, node {:08X}) at ({:.1f}, {:.1f}, {:.1f}), pad "
                  "+28 ({:.4f}, {:.4f}, {:.4f}), yaw {} pitch {}; character at ({:.1f}, {:.1f}, {:.1f}); {} "
                  "(pdz_test_spawn_pad {}); spawned so far {} of {} participants ({} bots, {} humans)",
                  ffa, list_index, node, at(kNodePosition), at(kNodePosition + 4), at(kNodePosition + 8),
                  at(kNodeAngles), at(kNodeAngles + 4), at(kNodeAngles + 8),
                  t_angles ? fmt::format("{:.4f}", t_yaw) : std::string("n/a"),
                  t_angles ? fmt::format("{:.4f}", t_pitch) : std::string("n/a"),
                  LoadFloat(base, character + kCharacterPosition), LoadFloat(base, character + kCharacterPosition + 4),
                  LoadFloat(base, character + kCharacterPosition + 8), pin, want, spawned, participants, bots,
                  humans);
    }
    if (!g_all_logged && participants && spawned == participants)
    {
      g_all_logged = true;
      PdzTestMpSplitBots(ctx, base, "all spawned");
      REXLOG_INFO("pdz_test_mp: all {} participants spawned: {} bots, {} humans{}", participants, bots, humans,
                  bots + humans == participants ? "" : fmt::format(", {} other", participants - bots - humans));
    }
  }
} // namespace

void PdzTestMpSnapshotReset(); // pdz_test_mp_snapshot_s (below)

// pdz_test_complete_mission (testing tool, off): the campaign level ends in success, the way Rare's level scripts end
// one: bit 0x01 (COMPLETED) of the level state byte 82E426F8 (0x02 = failed, 0x40 = checkpoint; Datacore's handler
// sets it at 822FFE1C). The game's own flow then scores the level, marks it complete in the profile and writes the
// save (sub_8250E090 -> sub_82508AF0 -> WriteSaveGame sub_82510E50). Set once each time the cvar turns on (an input
// script sets it once the level is in play); called from the game thread's music tick (music_restore.cpp).
REXCVAR_DEFINE_BOOL(pdz_test_complete_mission, false, "Testing",
                    "TESTING TOOL: when this turns on, the current campaign level ends in success as if every "
                    "objective were done (Rare's COMPLETED bit), so a scripted run can finish a mission and the game "
                    "saves its progress. For input scripts: 'cvar <t> pdz_test_complete_mission true' once in the level")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

void PdzTestCompleteMissionTick(uint8_t *base)
{
  static bool done = false;
  if (!REXCVAR_GET(pdz_test_complete_mission))
  {
    done = false;
    return;
  }
  if (done)
  {
    return;
  }
  done = true;
  constexpr uint32_t kLevelState = 0x82E426F8;
  const uint8_t before = base[kLevelState];
  base[kLevelState] = uint8_t(before | 0x01);
  REXLOG_INFO("pdz_test: complete mission (pdz_test_complete_mission): level state byte {:02X} -> {:02X} (COMPLETED)",
              before, base[kLevelState]);
}

// pdz_test_warp = "x y z yaw pitch" (testing tool, empty = off): player 1 is moved to that position and turned to that
// look, the numbers an F12 mark line prints ("player pos (x y z), look yaw Y pitch P"; position in cm, angles in
// degrees). Applied once each time the value changes to a new non-empty one, so an input script can visit several
// spots: 'cvar <t> pdz_test_warp "-5550.6 171.2 -4673.6 -161.2 -14.7"'. The move is Rare's own (sub_825AD148(c, pos,
// 0), what the spawn and the scripts use) and the look goes through sub_825AD3B0 (a human's pitch / yaw, radians); the
// line 'pdz_test: warp ...' gives the position and the view angles (+0x1670 yaw, +0x1674 pitch) read back afterwards.
// Given on the command line it waits for the first level's player (character type 2).
REXCVAR_DEFINE_STRING(pdz_test_view_line_Fri25Dec, "", "Testing",
                      "TESTING TOOL (Fri 25 Dec): \"x0 y0 z0 x1 y1 z1 seconds [yaw pitch]\": player 1 is carried along the line "
                      "from the first point to the second in that many seconds (moved every game frame with the warp's own "
                      "calls, her look held at yaw / pitch if given), once each time the value changes. For filming one and "
                      "the same camera move in both pictures. Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_test_warp, "", "Testing",
                      "TESTING TOOL: \"x y z yaw pitch\" (an F12 mark's position and look): player 1 is moved there "
                      "and turned to that look once each time the value changes (input scripts: 'cvar <t> "
                      "pdz_test_warp \"x y z yaw pitch\"'). Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Mon 23 Nov night (1.0.1 job, B8): a scene with many dead bodies for measuring. Rare's own Kill (guard vtable +0x2E4 =
// 8252DE88: Kill(guard, killer, death type 5, apply damage 1), the call level scripts make) on the N live guards
// nearest player 1, with her as the killer. Only guards whose vtable is the guard class's and whose kill is Rare's.
REXCVAR_DEFINE_INT32(pdz_test_kill_guards, 0, "Testing",
                     "TESTING TOOL: each change to a new value above 0 kills that many of the live guards nearest "
                     "player 1 with the game's own kill (as a level script does), for measuring scenes with many "
                     "bodies. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REX_EXTERN(sub_8252DE88);

namespace
{
  void TestKillGuardsTick(PPCContext &ctx, uint8_t *base)
  {
    static int32_t was = 0;
    const int32_t want = REXCVAR_GET(pdz_test_kill_guards);
    if (want == was)
    {
      return;
    }
    was = want;
    constexpr uint32_t kPlayerOne = 0x82E3C3E4, kGuardVtable = 0x820C45A0, kWorld = 0x82D6BFD8 + 24;
    constexpr uint32_t kWorldFirst = 43212, kWorldEnd = 43216, kHealth = 120, kHidden = 6272, kPosition = 48;
    const auto ok = [base](uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); };
    const uint32_t jo = ok(kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
    if (want <= 0 || !ok(jo, kPosition + 12) || Load32(base, jo + kCharacterType) != 2 || !ok(kWorld, 4))
    {
      return;
    }
    const auto f = [base](uint32_t a) {
      const uint32_t v = Load32(base, a);
      float x;
      std::memcpy(&x, &v, 4);
      return x;
    };
    std::vector<std::pair<float, uint32_t>> guards;
    const uint32_t world = Load32(base, kWorld);
    const uint32_t end = ok(world + kWorldFirst, 8) ? Load32(base, world + kWorldEnd) : 0;
    uint32_t node = ok(world + kWorldFirst, 8) ? Load32(base, world + kWorldFirst) : 0;
    for (int i = 0; node != end && ok(node, 16) && i < 16384; ++i, node = Load32(base, node + 12))
    {
      const uint32_t o = Load32(base, node + 4);
      if (!ok(o, kHidden + 4) || Load32(base, o) != kGuardVtable || (Load32(base, o + kHidden) & 0x10) ||
          !(f(o + kHealth) > 0.0f) || (Load32(base, o + 0x44) & 8) || !ok(kGuardVtable + 0x2E4, 4) ||
          Load32(base, kGuardVtable + 0x2E4) != 0x8252DE88u)
      {
        continue;
      }
      const float dx = f(o + kPosition) - f(jo + kPosition), dy = f(o + kPosition + 4) - f(jo + kPosition + 4),
                  dz = f(o + kPosition + 8) - f(jo + kPosition + 8);
      guards.emplace_back(dx * dx + dy * dy + dz * dz, o);
    }
    std::sort(guards.begin(), guards.end());
    int killed = 0;
    float furthest = 0.0f;
    for (const auto &[d2, o] : guards)
    {
      if (killed >= want)
      {
        break;
      }
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = o;
      frame.ctx.r4.u64 = jo;
      frame.ctx.r5.u64 = 5;
      frame.ctx.r6.u64 = 1;
      sub_8252DE88(frame.ctx, base);
      ++killed;
      furthest = std::sqrt(d2) / 100.0f;
    }
    REXLOG_INFO("pdz_test: kill guards (pdz_test_kill_guards {}): {} of the {} live guards in the world killed with the "
                "game's own kill (8252DE88, player 1 as the killer), the furthest {:.0f} m from her",
                want, killed, guards.size(), furthest);
  }
} // namespace

// Thu 26 Nov (hit sounds): "distance_cm,part[,which]": player 1 is put that far from the nearest living NPC (class 33)
// or, with which = corpse, the nearest corpse (class 43), on the line from it to her, and aimed at a part of it: head
// (+160 cm above its position, his feet), chest (+115), legs (+45) or a number (cm above its position). Once per new value; the
// input script then fires. The NPC's place, name and the aim are logged.
REXCVAR_DEFINE_STRING(pdz_test_aim_at, "", "Testing",
                      "TESTING TOOL (Thu 26 Nov): \"distance_cm,head|chest|legs|cm[,corpse|armour|tag]\": player 1 is put "
                      "that far from the nearest living NPC (or corpse, or NPC wearing armour pieces) and aimed at that "
                      "part of it. Once per new value (a third word that is a tag only makes the value new)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  void TestAimAtTick(PPCContext &ctx, uint8_t *base)
  {
    static std::string applied;
    const std::string value = REXCVAR_GET(pdz_test_aim_at);
    if (value.empty() || value == applied)
    {
      if (value.empty())
        applied.clear();
      return;
    }
    constexpr uint32_t kPlayerOne = 0x82E3C3E4, kWorld = 0x82D6BFD8 + 24, kViews = 0x82D69048;
    constexpr uint32_t kWorldFirst = 43212, kWorldEnd = 43216, kHealth = 120, kHidden = 6272;
    const auto ok = [base](uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); };
    const uint32_t jo = ok(kPlayerOne, 4) ? Load32(base, kPlayerOne) : 0;
    if (!ok(jo, 0x1680) || Load32(base, jo + kCharacterType) != 2 || !ok(kWorld, 4))
      return; // no player yet: tried again next tick
    applied = value;
    std::string text = value;
    for (char &c : text)
      if (c == ',' || c == '"')
        c = ' ';
    std::istringstream in(text);
    float dist = 200.0f;
    std::string part, which;
    in >> dist >> part >> which;
    // (an NPC's position is at his feet: log b1 before, Nightclub)
    const float above = part == "head" ? 160.0f : part == "chest" ? 115.0f : part == "legs" ? 45.0f : float(std::atof(part.c_str()));
    const bool bot = which.rfind("bot", 0) == 0; // (Thu 17 Dec) bot1, bot2 ...: the nearest other player
    const bool corpse = which.rfind("corpse", 0) == 0; // (corpse1, armour2 ...: a tag after the word makes the value new)
    const float aim_above = corpse ? 15.0f : above; // a corpse lies on the floor: just above its position
    const float jx = LoadFloat(base, jo + kCharacterPosition), jy = LoadFloat(base, jo + kCharacterPosition + 4),
                jz = LoadFloat(base, jo + kCharacterPosition + 8);
    const uint32_t world = Load32(base, kWorld);
    const uint32_t end = ok(world + kWorldFirst, 8) ? Load32(base, world + kWorldEnd) : 0;
    uint32_t node = ok(world + kWorldFirst, 8) ? Load32(base, world + kWorldFirst) : 0;
    uint32_t best = 0;
    float best_d2 = 1e30f;
    for (int i = 0; node != end && ok(node, 16) && i < 16384; ++i, node = Load32(base, node + 12))
    {
      const uint32_t o = Load32(base, node + 4);
      const uint32_t kind = ok(o, kHidden + 4) ? Load32(base, o + kCharacterType) : 0u; // (2 = a player: a multiplayer bot; its health is not read)
      if (o == jo || (kind != (corpse ? 43u : 33u) && !(bot && kind == 2u)) || (kind != 2u && (Load32(base, o + kHidden) & 0x10)))
        continue;
      if (!corpse && kind != 2u && !(LoadFloat(base, o + kHealth) > 0.0f))
        continue;
      if (which.rfind("armour", 0) == 0) // only an NPC wearing armour pieces (children of type 0x19 with +0x3C8 set)
      {
        int pieces = 0;
        uint32_t child = ok(o + 0x58, 4) ? Load32(base, o + 0x58) : 0;
        for (int k = 0; ok(child, 0x3CC) && k < 64; ++k, child = Load32(base, child + 0x60))
          pieces += Load32(base, child + 12) == 0x19 && Load32(base, child + 0x3C8) != 0;
        if (pieces == 0)
          continue;
      }
      const float dx = LoadFloat(base, o + kCharacterPosition) - jx, dy = LoadFloat(base, o + kCharacterPosition + 4) - jy,
                  dz = LoadFloat(base, o + kCharacterPosition + 8) - jz;
      const float d2 = dx * dx + dy * dy + dz * dz;
      if (d2 < best_d2)
        best_d2 = d2, best = o;
    }
    // (Thu 17 Dec) "bot1": the nearest multiplayer bot (the participants' list; the world's list does not hold players), and player 1
    // is put in front of its face (its own yaw)
    float face_x = 0.0f, face_z = 0.0f;
    for (uint32_t p = bot ? Load32(base, kParticipantList) : 0, i = 0; IsGuestPointer(p) && i < 130; p = Load32(base, p + 4), ++i)
    {
      const uint32_t c = Load32(base, p + kParticipantCharacter);
      if (!ok(c, 0x1680) || c == jo || Load32(base, c) != kBotVtable)
        continue;
      const float dx = LoadFloat(base, c + kCharacterPosition) - jx, dy = LoadFloat(base, c + kCharacterPosition + 4) - jy,
                  dz = LoadFloat(base, c + kCharacterPosition + 8) - jz;
      const float d2 = dx * dx + dy * dy + dz * dz;
      if (d2 < best_d2)
      {
        best_d2 = d2, best = c;
        const float yr = LoadFloat(base, c + 0x1670) * 3.14159265f / 180.0f;
        face_x = std::sin(yr), face_z = std::cos(yr);
      }
    }
    if (!best)
    {
      REXLOG_WARN("pdz_test: aim at '{}': no {} found", value, corpse ? "corpse" : "living NPC");
      return;
    }
    const float gx = LoadFloat(base, best + kCharacterPosition), gy = LoadFloat(base, best + kCharacterPosition + 4),
                gz = LoadFloat(base, best + kCharacterPosition + 8);
    float hx = jx - gx, hz = jz - gz;
    const float hl = std::sqrt(hx * hx + hz * hz);
    if (face_x != 0.0f || face_z != 0.0f)
      hx = face_x, hz = face_z;
    else if (hl < 1.0f)
      hx = 0.0f, hz = 1.0f;
    else
      hx /= hl, hz /= hl;
    // her eye above her position now (the rendered view's eye)
    const uint32_t view = ok(kViews, 4) ? Load32(base, kViews) : 0;
    const float eye_off = face_x != 0.0f || face_z != 0.0f ? 48.0f : ok(view, 960) ? LoadFloat(base, view + 952) - jy : 60.0f;
    static uint32_t scratch = 0;
    if (!scratch)
      scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
    if (!scratch)
      return;
    auto store_float = [&](uint32_t address, float f) {
      uint32_t bits;
      std::memcpy(&bits, &f, 4);
      uint8_t *q = base + address;
      q[0] = uint8_t(bits >> 24), q[1] = uint8_t(bits >> 16), q[2] = uint8_t(bits >> 8), q[3] = uint8_t(bits);
    };
    store_float(scratch, gx + hx * dist);
    store_float(scratch + 4, gy + 20.0f);
    store_float(scratch + 8, gz + hz * dist);
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.r4.u64 = scratch;
      frame.ctx.r5.u64 = 0;
      sub_825AD148(frame.ctx, base);
    }
    const float nx = LoadFloat(base, jo + kCharacterPosition), ny = LoadFloat(base, jo + kCharacterPosition + 4),
                nz = LoadFloat(base, jo + kCharacterPosition + 8);
    const float tx = gx - nx, tz = gz - nz, th = std::sqrt(tx * tx + tz * tz);
    constexpr double kDeg = 180.0 / 3.14159265358979323846;
    const double yaw = std::atan2(double(tx), double(tz)) * kDeg;
    const double pitch = std::atan2(double(ny + eye_off - (gy + aim_above)), double(std::max(th, 1.0f))) * kDeg; // + = down
    {
      constexpr double kRad = 3.14159265358979323846 / 180.0;
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = jo;
      frame.ctx.f1.f64 = pitch * kRad;
      frame.ctx.f2.f64 = yaw * kRad;
      sub_825AD3B0(frame.ctx, base);
    }
    const uint32_t setup = Load32(base, best + 84);
    std::string name, model;
    for (uint32_t a = Load32(base, best + 136), i = 0; ok(a + i, 1) && base[a + i] && i < 32; ++i)
      name += char(base[a + i]);
    for (uint32_t a = ok(setup, 144) ? Load32(base, setup + 140) : 0, i = 0; ok(a + i, 1) && base[a + i] && i < 48; ++i)
      model += char(base[a + i]);
    REXLOG_INFO("pdz_test: aim at '{}': {} {:08X} ({} / {}) at ({:.0f} {:.0f} {:.0f}), health {:.2f}; player 1 put at ({:.0f} "
                "{:.0f} {:.0f}), {:.1f} m from it, yaw {:.1f} pitch {:.1f} (aim {:+.0f} cm on its position, eye {:+.0f})",
                value, corpse ? "corpse" : "living NPC", best, name, model, gx, gy, gz, LoadFloat(base, best + kHealth), nx, ny, nz,
                th / 100.0f, yaw, pitch, aim_above, eye_off);
  }
} // namespace

// Mon 30 Nov (test tools only). In cover (Rare's cover module: state at player +0x1CA4, 0 = none) the module's update
// puts the player back at her cover spot every frame, so a warp was undone within a frame or two ("pulled back to the
// twins within 0.1 s": Jo was in cover from them when the settings line was saved). pdz_test_warp now takes her out
// of cover first, with Rare's own routine (824FE9D0, at once).
REXCVAR_DEFINE_BOOL(pdz_test_warp_leave_cover_Mon30Nov, true, "Testing",
                    "TESTING TOOL: pdz_test_warp takes player 1 out of cover first (Rare's own routine). In cover the "
                    "game puts her back at her cover spot every frame, which undid the warp. Off = the warp as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_warp_leave_turret_Thu10Dec, true, "Testing",
                    "TESTING TOOL (Thu 10 Dec): pdz_test_warp takes player 1 off a mounted gun first (Rare's own "
                    "emergency evacuation 82590E30). The desert level starts with Jo on a gun, which held her view there "
                    "and undid every warp. Off = the warp as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_take_cover_Mon30Nov, false, "Testing",
                    "TESTING TOOL: while on, player 1 takes the cover the game offers as soon as it offers one (as if A "
                    "were pressed at the prompt), once per switch-on: for testing pdz_test_warp out of cover")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_DOUBLE(pdz_test_warp_hold_s_Mon30Nov, 4.0, "Testing",
                      "TESTING TOOL: for this many seconds after a pdz_test_warp, player 1 is kept at the place: if "
                      "something puts her more than 3 m away she is warped again (at most 30 times), with a log line "
                      "of where she was put, her cover state and, through pdz_test_move_log_Mon30Nov (switched on for "
                      "the hold), which of Rare's move routines did it and from where. 0 = one warp, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_test_move_log_Mon30Nov);

namespace
{
  constexpr uint32_t kCoverStateMon30 = 0x1CA4, kCoverCandidateMon30 = 0x1D4C;
  struct WarpHold
  {
    bool on = false;
    float target[3] = {}, angles[2] = {};
    bool has_angles = false;
    uint32_t character = 0;
    std::chrono::steady_clock::time_point until{};
    int again = 0;
    bool move_log_was = false;
  };
  WarpHold g_warp_hold;
  void TestTakeCoverTick(PPCContext &ctx, uint8_t *base)
  {
    static bool done = false;
    static uint32_t last_state = 0;
    if (!REXCVAR_GET(pdz_test_take_cover_Mon30Nov))
    {
      done = false;
      return;
    }
    const uint32_t c = Load32(base, 0x82E3C3E4);
    if (!IsGuestPointer(c) || Load32(base, c + kCharacterType) != 2)
    {
      return;
    }
    const uint32_t state = Load32(base, c + kCoverStateMon30);
    if (state != last_state)
    {
      REXLOG_INFO("pdz_test: take cover: player 1's cover state {} -> {} (0 none, 1 entering, 3 in cover), at ({:.0f} {:.0f} {:.0f})",
                  last_state, state, LoadFloat(base, c + kCharacterPosition), LoadFloat(base, c + kCharacterPosition + 4),
                  LoadFloat(base, c + kCharacterPosition + 8));
      last_state = state;
    }
    if (done || state != 0 || Load32(base, c + kCoverCandidateMon30) == 0)
    {
      return;
    }
    done = true;
    REXLOG_INFO("pdz_test: take cover: the game offers cover (type {:#x}): taken (Rare's context action)",
                Load32(base, c + kCoverCandidateMon30));
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = c;
    frame.ctx.r4.u64 = c;
    sub_825AAAD0(frame.ctx, base);
  }
} // namespace

// (Sun 6 Dec, testing: the whole-level coverage census for path tracing) a tour of the level: places picked from Rare's
// own AI pads (its pad list [[82D6BFD8 + 144] + 1112] + 12: +0 the pads, +8 their total; a pad's place at +16), each
// farthest from the ones before, looked at four ways; read only, the moves go through pdz_test_warp
REXCVAR_DEFINE_INT32(pdz_test_pt_tour_Sun06Dec, 0, "Testing",
                     "TESTING TOOL (the whole-level coverage census): walk player 1 through this many places spread over the "
                     "level (Rare's AI pads, each farthest from the ones before), looking four ways at each "
                     "(pdz_test_pt_tour_s_Sun06Dec seconds a way), by pdz_test_warp; 0 = off. Lines 'pdz_test: tour'")
    .range(0, 400)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_test_pt_tour_s_Sun06Dec, 1.5, "Testing", "pdz_test_pt_tour_Sun06Dec: seconds looking each way")
    .range(0.3, 30.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace
{
  void TestTourTick(uint8_t *base)
  {
    static std::vector<std::array<float, 3>> s_spots;
    static int32_t s_want = 0;
    static size_t s_step = 0;
    static std::chrono::steady_clock::time_point s_next{};
    const int32_t want = REXCVAR_GET(pdz_test_pt_tour_Sun06Dec);
    if (want <= 0)
    {
      s_want = 0;
      s_spots.clear();
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (want != s_want)
    {
      const uint32_t mgr = Load32(base, 0x82D6BFD8 + 144);
      const uint32_t list = IsGuestPointer(mgr) ? Load32(base, mgr + 1112) + 12 : 0;
      const uint32_t pads = IsGuestPointer(list) ? Load32(base, list) : 0;
      const uint32_t total = IsGuestPointer(list) ? Load32(base, list + 8) : 0;
      if (!IsGuestPointer(pads) || total == 0 || total > 20000)
      {
        return; // (not in a level yet: tried again next frame)
      }
      std::vector<std::array<float, 3>> all;
      for (uint32_t i = 0; i < total; ++i)
      {
        const uint32_t q = Load32(base, pads + 4 * i);
        if (!IsGuestPointer(q) || (Load32(base, q + 52) & 0x80u))
        {
          continue;
        }
        const std::array<float, 3> p{LoadFloat(base, q + 16), LoadFloat(base, q + 20), LoadFloat(base, q + 24)};
        if (std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) && std::fabs(p[0]) < 1e6f && std::fabs(p[1]) < 1e6f &&
            std::fabs(p[2]) < 1e6f)
        {
          all.push_back(p);
        }
      }
      if (all.empty())
      {
        return;
      }
      s_want = want;
      s_step = 0;
      s_spots.clear();
      std::vector<float> best(all.size(), 1e30f);
      size_t pick = 0;
      for (int32_t k = 0; k < want; ++k)
      {
        const auto p = all[pick];
        s_spots.push_back(p);
        size_t far_i = 0;
        float far_d = -1.0f;
        for (size_t i = 0; i < all.size(); ++i)
        {
          const float dx = all[i][0] - p[0], dy = all[i][1] - p[1], dz = all[i][2] - p[2];
          best[i] = std::min(best[i], dx * dx + dy * dy + dz * dz);
          if (best[i] > far_d)
          {
            far_d = best[i];
            far_i = i;
          }
        }
        if (far_d < 400.0f * 400.0f)
        {
          break; // (every pad within 4 m of a place already)
        }
        pick = far_i;
      }
      REXLOG_INFO("pdz_test: tour: {} places from {} of Rare's AI pads, {:.1f} s each way ({:.0f} s in all)", s_spots.size(), all.size(),
                  REXCVAR_GET(pdz_test_pt_tour_s_Sun06Dec), double(s_spots.size()) * 4.0 * REXCVAR_GET(pdz_test_pt_tour_s_Sun06Dec));
      s_next = now;
    }
    if (now < s_next || s_step >= s_spots.size() * 4)
    {
      return;
    }
    const auto &q = s_spots[s_step / 4];
    const int yaw = int(s_step % 4) * 90;
    rex::cvar::SetFlagByName("pdz_test_warp", fmt::format("{:.0f} {:.0f} {:.0f} {} -10", q[0], q[1] + 20.0f, q[2], yaw));
    if (s_step % 4 == 0)
    {
      REXLOG_INFO("pdz_test: tour: place {} of {} ({:.0f} {:.0f} {:.0f})", s_step / 4 + 1, s_spots.size(), q[0], q[1], q[2]);
    }
    if (++s_step == s_spots.size() * 4)
    {
      REXLOG_INFO("pdz_test: tour: done");
    }
    s_next = now + std::chrono::milliseconds(int64_t(REXCVAR_GET(pdz_test_pt_tour_s_Sun06Dec) * 1000.0));
  }
} // namespace

void PdzTestWarpTick(PPCContext &ctx, uint8_t *base)
{
  TestTourTick(base);
  TestKillGuardsTick(ctx, base);
  TestAimAtTick(ctx, base);
  TestTakeCoverTick(ctx, base);
  pdz::motion::Tick(ctx, base); // (Mon 14 Dec, testing tool) pdz_test_motion_Mon14Dec
  static std::string applied;
  static uint32_t scratch = 0;
  // (Fri 25 Dec, pdz_test_view_line_Fri25Dec, testing) player 1 carried along a line, a step every game frame
  {
    static std::string line_applied;
    static bool line_on = false;
    static float lv[9] = {};
    static int ln = 0;
    static std::chrono::steady_clock::time_point line_t0{};
    const std::string line = REXCVAR_GET(pdz_test_view_line_Fri25Dec);
    if (line != line_applied)
    {
      line_applied = line;
      std::string text = line;
      for (char &ch : text)
      {
        if (ch == ',' || ch == '"')
        {
          ch = ' ';
        }
      }
      std::istringstream in(text);
      ln = 0;
      while (ln < 9 && (in >> lv[ln]))
      {
        ++ln;
      }
      line_on = ln >= 7 && lv[6] > 0.0f;
      line_t0 = std::chrono::steady_clock::now();
      if (!line.empty())
      {
        REXLOG_INFO("pdz_test: view line '{}': {}", line, line_on ? "started" : "not \"x0 y0 z0 x1 y1 z1 seconds [yaw pitch]\"; ignored");
      }
    }
    const uint32_t lc = Load32(base, 0x82E3C3E4);
    if (line_on && IsGuestPointer(lc) && Load32(base, lc + kCharacterType) == 2)
    {
      if (!scratch)
      {
        scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
      }
      const float u = std::clamp(std::chrono::duration<float>(std::chrono::steady_clock::now() - line_t0).count() / lv[6], 0.0f, 1.0f);
      if (scratch)
      {
        for (int a = 0; a < 3; ++a)
        {
          const float f = lv[a] + (lv[3 + a] - lv[a]) * u;
          uint32_t bits;
          std::memcpy(&bits, &f, 4);
          bits = _byteswap_ulong(bits);
          std::memcpy(base + scratch + 4 * a, &bits, 4);
        }
        {
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = lc;
          frame.ctx.r4.u64 = scratch;
          frame.ctx.r5.u64 = 0;
          sub_825AD148(frame.ctx, base);
        }
        if (ln >= 8)
        {
          constexpr double kRadLine = 3.14159265358979323846 / 180.0;
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = lc;
          frame.ctx.f1.f64 = double(ln >= 9 ? lv[8] : 0.0f) * kRadLine;
          frame.ctx.f2.f64 = double(lv[7]) * kRadLine;
          sub_825AD3B0(frame.ctx, base);
        }
      }
      if (u >= 1.0f)
      {
        line_on = false;
        REXLOG_INFO("pdz_test: view line: the end ({:.0f} {:.0f} {:.0f}) reached", lv[3], lv[4], lv[5]);
      }
    }
  }
  // Mon 30 Nov: the hold after a warp (log 125: Jo was back in the twins' arena 0.2-0.4 s after the warp, twice).
  if (WarpHold &h = g_warp_hold; h.on)
  {
    const uint32_t c = Load32(base, 0x82E3C3E4);
    const bool over = std::chrono::steady_clock::now() > h.until || c != h.character || !IsGuestPointer(c) || !scratch;
    if (over)
    {
      h.on = false;
      rex::cvar::SetFlagByName("pdz_test_move_log_Mon30Nov", h.move_log_was ? "true" : "false");
      REXLOG_INFO("pdz_test: warp hold over: player 1 was warped again {} time(s) (pdz_test_warp_hold_s_Mon30Nov)", h.again);
    }
    else
    {
      const float x = LoadFloat(base, c + kCharacterPosition), y = LoadFloat(base, c + kCharacterPosition + 4),
                  z = LoadFloat(base, c + kCharacterPosition + 8);
      const float away = std::sqrt((x - h.target[0]) * (x - h.target[0]) + (y - h.target[1]) * (y - h.target[1]) +
                                   (z - h.target[2]) * (z - h.target[2]));
      if (away > 300.0f && h.again < 30)
      {
        ++h.again;
        const uint32_t cover = Load32(base, c + kCoverStateMon30);
        REXLOG_INFO("pdz_test: warp hold: SOMETHING PUT PLAYER 1 BACK: she is at ({:.0f} {:.0f} {:.0f}), {:.1f} m from the warp's place; "
                    "cover state {} (0 none, 3 in cover), cover offer {:#x}; warped again ({} of 30). A 'pdz_test_move:' line just "
                    "above names the routine if it was one of Rare's move / warp routines; none = her position was written "
                    "directly",
                    x, y, z, away / 100.0f, cover, Load32(base, c + kCoverCandidateMon30), h.again);
        if (cover)
        {
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = c;
          frame.ctx.r4.u64 = 1;
          sub_824FE9D0(frame.ctx, base);
        }
        auto put = [&](uint32_t address, float f) {
          uint32_t bits;
          std::memcpy(&bits, &f, 4);
          bits = _byteswap_ulong(bits);
          std::memcpy(base + address, &bits, 4);
        };
        put(scratch, h.target[0]);
        put(scratch + 4, h.target[1]);
        put(scratch + 8, h.target[2]);
        {
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = c;
          frame.ctx.r4.u64 = scratch;
          frame.ctx.r5.u64 = 0;
          sub_825AD148(frame.ctx, base);
        }
        if (h.has_angles)
        {
          rex::CallFrame frame(ctx);
          frame.ctx.r3.u64 = c;
          frame.ctx.f1.f64 = double(h.angles[1]);
          frame.ctx.f2.f64 = double(h.angles[0]);
          sub_825AD3B0(frame.ctx, base);
        }
      }
    }
  }
  const std::string value = REXCVAR_GET(pdz_test_warp);
  if (value.empty() || value == applied)
  {
    if (value.empty())
    {
      applied.clear();
    }
    return;
  }
  std::string text = value;
  for (char &c : text)
  {
    if (c == ',' || c == '"')
    {
      c = ' ';
    }
  }
  std::istringstream in(text);
  float v[5] = {};
  int n = 0;
  while (n < 5 && (in >> v[n]))
  {
    ++n;
  }
  constexpr uint32_t kPlayerOne = 0x82E3C3E4; // player 1's character (native_present.cpp's F12 mark)
  const uint32_t c = Load32(base, kPlayerOne);
  // A human player's character (type 2) in a level only: given on the command line, the value waits for one.
  if (n < 3 || !IsGuestPointer(c) || Load32(base, c + kCharacterType) != 2)
  {
    if (n < 3)
    {
      applied = value;
      REXLOG_WARN("pdz_test: warp: '{}' is not \"x y z [yaw pitch]\"; ignored", value);
    }
    return; // no player yet: tried again next tick
  }
  applied = value;
  if (!scratch)
  {
    scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
  }
  if (!scratch)
  {
    return;
  }
  auto store_float = [&](uint32_t address, float f) {
    uint32_t bits;
    std::memcpy(&bits, &f, 4);
    uint8_t *p = base + address;
    p[0] = uint8_t(bits >> 24);
    p[1] = uint8_t(bits >> 16);
    p[2] = uint8_t(bits >> 8);
    p[3] = uint8_t(bits);
  };
  store_float(scratch, v[0]);
  store_float(scratch + 4, v[1]);
  store_float(scratch + 8, v[2]);
  if (const uint32_t cover = Load32(base, c + kCoverStateMon30))
  {
    if (REXCVAR_GET(pdz_test_warp_leave_cover_Mon30Nov))
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = c;
      frame.ctx.r4.u64 = 1;
      sub_824FE9D0(frame.ctx, base);
      REXLOG_INFO("pdz_test: warp: player 1 was in cover (state {}): taken out of cover first (Rare's 824FE9D0, at once; "
                  "state now {}), or the cover module would put her back at her cover spot "
                  "(pdz_test_warp_leave_cover_Mon30Nov)",
                  cover, Load32(base, c + kCoverStateMon30));
    }
    else
    {
      REXLOG_INFO("pdz_test: warp: player 1 is in cover (state {}) and pdz_test_warp_leave_cover_Mon30Nov is off: the cover "
                  "module may put her back",
                  cover);
    }
  }
  // (Thu 10 Dec) on a mounted gun (her parent +0x5C a turret, class 0x2E at +0x0C, whose gunner +0x5C4 is her): off it first
  if (REXCVAR_GET(pdz_test_warp_leave_turret_Thu10Dec))
  {
    const uint32_t turret = Load32(base, c + 0x5C);
    if (IsGuestPointer(turret) && Load32(base, turret + 0x0C) == 0x2E && Load32(base, turret + 0x5C4) == c)
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = turret;
      sub_82590E30(frame.ctx, base);
      REXLOG_INFO("pdz_test: warp: player 1 was the gunner of turret {:08X}: taken off it first (Rare's 82590E30); her "
                  "parent now {:08X} (pdz_test_warp_leave_turret_Thu10Dec)",
                  turret, Load32(base, c + 0x5C));
    }
  }
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = c;
    frame.ctx.r4.u64 = scratch;
    frame.ctx.r5.u64 = 0;
    sub_825AD148(frame.ctx, base);
  }
  if (n >= 4)
  {
    constexpr double kRad = 3.14159265358979323846 / 180.0;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = c;
    frame.ctx.f1.f64 = double(n >= 5 ? v[4] : 0.0f) * kRad;
    frame.ctx.f2.f64 = double(v[3]) * kRad;
    sub_825AD3B0(frame.ctx, base);
  }
  REXLOG_INFO("pdz_test: warp (pdz_test_warp '{}'): player 1 {:08X} now at ({:.1f} {:.1f} {:.1f}), view yaw {:.1f} pitch "
              "{:.1f}",
              value, c, LoadFloat(base, c + kCharacterPosition), LoadFloat(base, c + kCharacterPosition + 4),
              LoadFloat(base, c + kCharacterPosition + 8), LoadFloat(base, c + 0x1670), LoadFloat(base, c + 0x1674));
  if (const double hold = REXCVAR_GET(pdz_test_warp_hold_s_Mon30Nov); hold > 0.0)
  {
    WarpHold &h = g_warp_hold;
    if (!h.on)
    {
      h.move_log_was = REXCVAR_GET(pdz_test_move_log_Mon30Nov);
    }
    h.on = true;
    h.character = c;
    // (where Rare's move left her: the place's own read-back, so her height above the feet does not count as "away")
    h.target[0] = LoadFloat(base, c + kCharacterPosition);
    h.target[1] = LoadFloat(base, c + kCharacterPosition + 4);
    h.target[2] = LoadFloat(base, c + kCharacterPosition + 8);
    h.has_angles = n >= 4;
    constexpr double kRadHold = 3.14159265358979323846 / 180.0;
    h.angles[0] = float(double(v[3]) * kRadHold);
    h.angles[1] = float(double(n >= 5 ? v[4] : 0.0f) * kRadHold);
    h.until = std::chrono::steady_clock::now() + std::chrono::milliseconds(int64_t(std::min(hold, 60.0) * 1000.0));
    h.again = 0;
    rex::cvar::SetFlagByName("pdz_test_move_log_Mon30Nov", "true");
  }
}

namespace
{
  bool g_split_done = false;

  // Test tool (split=1): bot i goes to team (i + 1) % teams, so with player 1 on team 0 the first bot joins the other
  // team (3 bots + 1 human = 2 v 2). Rare's set-team handler 824743E8 calls a null function offline (crash, log
  // a1d), so only its two parts that matter: the team value's setter 824CC0C0 (participant info +120) and what the
  // team's change callback 824746C8 does: +128 = the team's bit (halfword team >> 4, bit team & 15), then 82187D18.
  // Once per match, when the bots exist.
  void SplitBots(PPCContext &ctx, uint8_t *base, const char *when)
  {
    if (g_split_done || !CurrentWanted().split)
      return;
    const int32_t teams = Get(ctx, base, 4);
    if (teams < 2)
      return;
    std::string list;
    int32_t i = 0;
    for (uint32_t p = Load32(base, kParticipantList); IsGuestPointer(p) && i < 64; p = Load32(base, p + 4))
    {
      if (Load32(base, p + 944) != 3)
        continue;
      const uint32_t info = Load32(base, p + 80);
      if (!IsGuestPointer(info))
        continue;
      const int32_t was = int8_t(base[info + 120 + 12]);
      const int32_t team = (i + 1) % teams;
      ++i;
      const uint32_t c = Load32(base, p + 964);
      const uint32_t bits_was = IsGuestPointer(c) ? (uint32_t(base[c + 128]) << 8 | base[c + 129]) : 0;
      Call(ctx, base, sub_824CC0C0, info + 120, uint32_t(team));
      if (IsGuestPointer(c))
      {
        const int32_t v = int8_t(base[info + 120 + 12]);
        if (v >= 0 && v < 16)
        {
          base[c + 128] = uint8_t((1u << v) >> 8);
          base[c + 129] = uint8_t(1u << v);
          Call(ctx, base, sub_82187D18, c);
        }
      }
      const uint32_t bits = IsGuestPointer(c) ? (uint32_t(base[c + 128]) << 8 | base[c + 129]) : 0;
      list += fmt::format("{}slot {} team {} -> {} (character team bits {:04X} -> {:04X})", list.empty() ? "" : ", ",
                          Load32(base, p + 924), was, int8_t(base[info + 120 + 12]), bits_was, bits);
    }
    if (i == 0)
      return;
    g_split_done = true;
    REXLOG_INFO("pdz_test_mp: split=1 ({}): {} bot(s) dealt over {} teams: {}", when, i, teams, list);
  }
} // namespace

void PdzTestMpSplitBots(PPCContext &ctx, uint8_t *base, const char *when)
{
  SplitBots(ctx, base, when);
}

// cut_scenarios.cpp's hook on sub_82432678 (the match start's pass over the setup options): before and after.
void PdzTestMpSetupMatchStart(PPCContext &ctx, uint8_t *base, bool after)
{
  if (!after)
  {
    PdzTestMpSnapshotReset();
    g_spawned.clear();
    g_all_logged = false;
    g_split_done = false;
    Apply(ctx, base, "match start (before the pass)");
    SplitBots(ctx, base, "match start, before the pass");
    return;
  }
  SplitBots(ctx, base, "match start, after the pass");
  if (!CurrentWanted().active)
  {
    return;
  }
  const int32_t level = Get(ctx, base, kOptionLevel);
  const int32_t mode = Get(ctx, base, kOptionMode);
  REXLOG_INFO("pdz_test_mp: match start: in effect: bots {}, points {}, time {}, max players {}, bot limit {}, humans "
              "{}, mode {} scenario {}, map {} (LEVEL {})",
              Get(ctx, base, kOptionBots), Get(ctx, base, kOptionPoints), Get(ctx, base, kOptionTime),
              Get(ctx, base, kOptionPlayersMax), Get(ctx, base, kOptionBotLimit), Call(ctx, base, sub_8248C658, 0),
              mode, Get(ctx, base, mode == 1 ? kOptionDarkOpsScenario : kOptionScenario), MapName(ctx, base, level),
              level);
  // The game's level list (TU3 82D6C2B4, what the DLC merge 8227A648 appends to: +0 count, +8 entries; an entry is
  // name +0, id +4, kind +5), its multiplayer levels by name and id: a map listed twice shows here.
  constexpr uint32_t kLevelList = 0x82D6C2B4;
  const uint32_t count = Load32(base, kLevelList), entries = Load32(base, kLevelList + 8);
  std::string mp;
  uint32_t mp_count = 0;
  for (uint32_t i = 0; IsGuestPointer(entries) && i < count && i < 256; ++i)
  {
    const uint32_t e = Load32(base, entries + i * 4);
    if (!IsGuestPointer(e) || base[e + 5] != 1)
    {
      continue;
    }
    const uint32_t name = Load32(base, e);
    std::string n;
    for (uint32_t k = 0; IsGuestPointer(name) && k < 64 && base[name + k]; ++k)
    {
      n += char(base[name + k]);
    }
    mp += fmt::format(" {}({:02X})", n.rfind("aid_xml_level_", 0) == 0 ? n.substr(14) : n, base[e + 4]);
    ++mp_count;
  }
  REXLOG_INFO("pdz_test_mp: level list: {} levels, {} multiplayer:{}", count, mp_count, mp);
}

// sub_823BD140(): the setup's load after Rare's defaults (sub_823BD8D8): the profile's saved setup for the mode /
// scenario, else Rare's presets. Called when a setup screen opens (823D3548, 823FF19C, 823FF5E4, 823BD104,
// 823BD12C). The wanted values are set after it.
REX_HOOK_RAW(sub_823BD140)
{
  PPCContext saved = ctx;
  __imp__sub_823BD140(ctx, base);
  Apply(saved, base, "setup loaded");
}

// sub_823BD1A8(): whether the profile holds a saved setup for the current mode / scenario (only caller
// sub_823BD140). pdz_test_mp_setup: never (Rare's presets, as on a fresh profile).
REX_HOOK_RAW(sub_823BD1A8)
{
  __imp__sub_823BD1A8(ctx, base);
  if (ctx.r3.u32 != 0 && CurrentWanted().active)
  {
    static bool logged = false;
    if (!logged)
    {
      logged = true;
      REXLOG_INFO("pdz_test_mp: the profile's saved setup for this mode / scenario is ignored (pdz_test_mp_setup)");
    }
    ctx.r3.u64 = 0;
  }
}

// sub_825ADF80(character): a spawn (initial or respawn), every mode.
REX_HOOK_RAW(sub_825ADF80)
{
  const uint32_t character = ctx.r3.u32;
  if (!SpawnWatch() || !IsGuestPointer(character))
  {
    __imp__sub_825ADF80(ctx, base);
    return;
  }
  const bool human = Load32(base, character + kCharacterType) == 2 && Load32(base, character) != kBotVtable;
  t_human_spawn = human;
  t_pinned = false;
  t_angles = false;
  __imp__sub_825ADF80(ctx, base);
  t_human_spawn = false;
  OnSpawned(ctx, base, character, human);
}

// sub_8216A190(participant) -> spawn list index: the free-for-all (or team group) pad chooser. During a human's
// spawn with pdz_test_spawn_pad: the pinned pad instead.
REX_HOOK_RAW(sub_8216A190)
{
  __imp__sub_8216A190(ctx, base);
  if (!t_human_spawn)
  {
    return;
  }
  const int32_t want = REXCVAR_GET(pdz_test_spawn_pad);
  if (want < 0)
  {
    return;
  }
  const Pad pad = FfaPad(base, want);
  if (pad.list_index < 0)
  {
    static bool warned = false;
    if (!warned)
    {
      warned = true;
      REXLOG_WARN("pdz_test_mp: pdz_test_spawn_pad {}: the map has {} free-for-all spawn pads (0-{}): Rare's pad used",
                  want, pad.ffa_count, int32_t(pad.ffa_count) - 1);
    }
    return;
  }
  ctx.r3.u64 = uint32_t(pad.list_index);
  t_pinned = true;
}

// sub_825AD3B0(character, f1 pitch, f2 yaw): a player's look angles; from a human's spawn (return 825AE2B8) the
// values are kept for the spawn line.
REX_HOOK_RAW(sub_825AD3B0)
{
  if (t_human_spawn && uint32_t(ctx.lr) == kAnglesReturn)
  {
    t_pitch = ctx.f1.f64;
    t_yaw = ctx.f2.f64;
    t_angles = true;
  }
  __imp__sub_825AD3B0(ctx, base);
}

// --- pdz_test_mp_snapshot_s (determinism check for compiler experiments) ---

namespace
{
  constexpr uint32_t kMatchClock = 0x82E2C578; // ms (cut_scenarios.cpp kGameClock)
  constexpr uint32_t kMatchState = 12548;      // match clock block: 5 = the match clock runs
  constexpr uint32_t kMatchStart = 12556;      // ms at the match start
  constexpr uint32_t kMatchEnd = 12560;        // ms the clock stopped at (state != 5)
  constexpr uint32_t kGameBlock = 0x82D6BFD8;  // +0 -> game state (+40 game type: 2 / 3 multiplayer)
  constexpr uint32_t kFrameCounter = kGameBlock + 136;
  constexpr uint32_t kParticipantSlot = 924; // 0-63
  constexpr uint32_t kParticipantKind = 944; // 2 player, 3 bot
  constexpr uint32_t kParticipantInfo = 80;
  constexpr uint32_t kInfoScore = 1084, kInfoKills = 1188, kInfoSuicides = 1240, kInfoDeaths = 1292;
  constexpr uint32_t kNetvarValue = 12;
  constexpr uint32_t kMatrixKills = 32 * 4, kMatrixDeaths = 96 * 4; // participant: int32[64] by slot, each
  constexpr size_t kMaxSnapParticipants = 64;
  constexpr uint32_t kFnvBasis = 2166136261u;

  struct SnapEntry
  {
    int32_t slot = 0, kind = 0;
    bool has_pos = false;
    float x = 0, y = 0, z = 0;
    int32_t kills = 0, deaths = 0, score = 0, suicides = 0, matrix_kills = 0, matrix_deaths = 0;
  };

  struct SnapState
  {
    bool running = false;  // snapshot #0 taken this match
    bool ended = false;    // the match-over snapshot taken
    uint32_t frames0 = 0;  // frame counter at snapshot #0
    uint32_t start_ms = 0; // the match start the series belongs to
    uint32_t next = 0;     // next periodic snapshot index
    double last_t = 0.0;
    std::array<SnapEntry, kMaxSnapParticipants> last{};
    size_t last_count = 0;
    uint32_t chain = kFnvBasis, kchain = kFnvBasis;
    std::vector<uint32_t> hashes; // per snapshot (grows on snapshot frames only)
    std::vector<std::string> labels;
  };
  std::mutex g_snap_mutex;
  SnapState g_snap;
  uint8_t *g_snap_base = nullptr; // guest memory, kept for the test exit

  void Fnv(uint32_t &h, uint32_t v)
  {
    for (int i = 0; i < 4; ++i)
    {
      h ^= (v >> (i * 8)) & 0xFFu;
      h *= 16777619u;
    }
  }

  int32_t Tenths(float v)
  {
    return std::isfinite(v) ? int32_t(std::lround(double(v) * 10.0)) : INT32_MIN;
  }

  int32_t Netvar(const uint8_t *base, uint32_t info, uint32_t offset)
  {
    return IsGuestPointer(info) ? int32_t(Load32(base, info + offset + kNetvarValue)) : 0;
  }

  bool MatchMultiplayer(const uint8_t *base)
  {
    const uint32_t game = Load32(base, kGameBlock);
    const uint32_t type = IsGuestPointer(game) ? Load32(base, game + 40) : 0;
    return type == 2 || type == 3;
  }

  // Elapsed match ms, as the match-over check computes it for the time limit.
  uint32_t MatchMs(const uint8_t *base)
  {
    const bool runs = Load32(base, kMatchClock + kMatchState) == 5;
    const uint32_t now = Load32(base, kMatchClock + (runs ? 0 : kMatchEnd));
    const uint32_t start = Load32(base, kMatchClock + kMatchStart);
    return now >= start ? now - start : 0;
  }

  // Every player / bot participant into s.last: humans first, then slot order.
  void ReadParticipants(const uint8_t *base, SnapState &s)
  {
    s.last_count = 0;
    uint32_t guard = 0;
    for (uint32_t p = Load32(base, kParticipantList); IsGuestPointer(p) && guard < 130 &&
                                                      s.last_count < kMaxSnapParticipants;
         p = Load32(base, p + 4), ++guard)
    {
      const int32_t kind = int32_t(Load32(base, p + kParticipantKind));
      if (kind != 2 && kind != 3)
      {
        continue;
      }
      SnapEntry &e = s.last[s.last_count++];
      e = SnapEntry{};
      e.kind = kind;
      e.slot = int32_t(Load32(base, p + kParticipantSlot));
      const uint32_t c = Load32(base, p + kParticipantCharacter);
      e.has_pos = IsGuestPointer(c);
      if (e.has_pos)
      {
        e.x = LoadFloat(base, c + kCharacterPosition);
        e.y = LoadFloat(base, c + kCharacterPosition + 4);
        e.z = LoadFloat(base, c + kCharacterPosition + 8);
      }
      const uint32_t info = Load32(base, p + kParticipantInfo);
      e.kills = Netvar(base, info, kInfoKills);
      e.deaths = Netvar(base, info, kInfoDeaths);
      e.score = Netvar(base, info, kInfoScore);
      e.suicides = Netvar(base, info, kInfoSuicides);
      for (uint32_t j = 0; j < 64; ++j)
      {
        e.matrix_kills += int32_t(Load32(base, p + kMatrixKills + j * 4));
        e.matrix_deaths += int32_t(Load32(base, p + kMatrixDeaths + j * 4));
      }
    }
    std::sort(s.last.begin(), s.last.begin() + std::ptrdiff_t(s.last_count),
              [](const SnapEntry &a, const SnapEntry &b) {
                return (a.kind == 2) != (b.kind == 2) ? a.kind == 2 : a.slot < b.slot;
              });
  }

  char KindLetter(const SnapEntry &e)
  {
    return e.kind == 2 ? 'H' : 'B';
  }

  void TakeSnapshot(const uint8_t *base, SnapState &s, const std::string &label, uint32_t ms)
  {
    ReadParticipants(base, s);
    uint32_t hash = kFnvBasis, khash = kFnvBasis;
    std::string line;
    line.reserve(96 + s.last_count * 96);
    s.last_t = double(ms) / 1000.0;
    fmt::format_to(std::back_inserter(line), "pdz_test_mp: snapshot {} t={:.3f} swap {}", label, s.last_t,
                   Load32(base, kFrameCounter) - s.frames0);
    for (size_t i = 0; i < s.last_count; ++i)
    {
      const SnapEntry &e = s.last[i];
      const int32_t qx = e.has_pos ? Tenths(e.x) : INT32_MIN;
      const int32_t qy = e.has_pos ? Tenths(e.y) : INT32_MIN;
      const int32_t qz = e.has_pos ? Tenths(e.z) : INT32_MIN;
      for (const int32_t v : {e.slot, e.kind, qx, qy, qz, e.kills, e.deaths, e.score})
      {
        Fnv(hash, uint32_t(v));
      }
      for (const int32_t v : {e.slot, e.kind, e.kills, e.deaths, e.score})
      {
        Fnv(khash, uint32_t(v));
      }
      if (e.has_pos)
      {
        fmt::format_to(std::back_inserter(line), " | {}{}: pos ({:.1f}, {:.1f}, {:.1f}) kills {} deaths {} score {}",
                       KindLetter(e), e.slot, e.x, e.y, e.z, e.kills, e.deaths, e.score);
      }
      else
      {
        fmt::format_to(std::back_inserter(line), " | {}{}: pos - kills {} deaths {} score {}", KindLetter(e), e.slot,
                       e.kills, e.deaths, e.score);
      }
    }
    Fnv(s.chain, hash);
    Fnv(s.kchain, khash);
    s.hashes.push_back(hash);
    s.labels.push_back(label);
    fmt::format_to(std::back_inserter(line), " | hash {:08x} khash {:08x}", hash, khash);
    REXLOG_INFO("{}", line);
  }

  void LogSnapshotSummary(const SnapState &s, const char *why)
  {
    const int32_t every_s = REXCVAR_GET(pdz_test_mp_snapshot_s);
    if (s.hashes.empty())
    {
      REXLOG_INFO("pdz_test_mp: SUMMARY ({}): no snapshot taken (no multiplayer match clock ran; "
                  "pdz_test_mp_snapshot_s {})",
                  why, every_s);
      return;
    }
    std::string line = fmt::format("pdz_test_mp: SUMMARY ({}): {} snapshots every {} s, last t={:.3f}{}, chain "
                                   "{:08x} kchain {:08x}",
                                   why, s.hashes.size(), every_s, s.last_t, s.ended ? " (match over)" : "", s.chain,
                                   s.kchain);
    int32_t kills = 0, deaths = 0, suicides = 0, mk = 0, md = 0;
    for (size_t i = 0; i < s.last_count; ++i)
    {
      const SnapEntry &e = s.last[i];
      fmt::format_to(std::back_inserter(line), " | {}{}: kills {} deaths {} score {} suicides {} matrix {}/{}",
                     KindLetter(e), e.slot, e.kills, e.deaths, e.score, e.suicides, e.matrix_kills,
                     e.matrix_deaths);
      kills += e.kills;
      deaths += e.deaths;
      suicides += e.suicides;
      mk += e.matrix_kills;
      md += e.matrix_deaths;
    }
    fmt::format_to(std::back_inserter(line), " | total: {} participants, kills {} deaths {} suicides {} matrix {}/{}",
                   s.last_count, kills, deaths, suicides, mk, md);
    line += " | hashes";
    for (size_t i = 0; i < s.hashes.size(); ++i)
    {
      fmt::format_to(std::back_inserter(line), " {}={:08x}", s.labels[i], s.hashes[i]);
    }
    REXLOG_INFO("{}", line);
  }
} // namespace

// mp_announcer.cpp's sub_8243B668 hook (the host's per-frame match-over check, game thread), after Rare's code:
// over = its answer (1 when the match is over).
void PdzTestMpSnapshotTick(uint8_t *base, bool over)
{
  const int32_t every_s = REXCVAR_GET(pdz_test_mp_snapshot_s);
  if (every_s <= 0)
  {
    return;
  }
  std::lock_guard<std::mutex> lock(g_snap_mutex);
  SnapState &s = g_snap;
  g_snap_base = base;
  if (s.ended || !MatchMultiplayer(base))
  {
    return;
  }
  const uint32_t start = Load32(base, kMatchClock + kMatchStart);
  if (s.running && start != s.start_ms)
  {
    // The match clock restarted without a match start pass in between: a new series.
    REXLOG_INFO("pdz_test_mp: snapshot: the match clock restarted (start {} -> {} ms): new snapshot series",
                s.start_ms, start);
    s = SnapState{};
  }
  if (!s.running)
  {
    if (Load32(base, kMatchClock + kMatchState) != 5 && !over)
    {
      return; // the match clock is not running yet
    }
    s.running = true;
    s.start_ms = start;
    s.frames0 = Load32(base, kFrameCounter);
    s.hashes.reserve(256);
    s.labels.reserve(256);
  }
  const uint32_t ms = MatchMs(base);
  if (over)
  {
    s.ended = true;
    TakeSnapshot(base, s, "end", ms);
    LogSnapshotSummary(s, "match end");
    return;
  }
  const uint32_t period_ms = uint32_t(every_s) * 1000u;
  if (ms < s.next * period_ms)
  {
    return;
  }
  TakeSnapshot(base, s, fmt::format("#{}", s.next), ms);
  s.next = ms / period_ms + 1; // a long frame skips a due time instead of doubling up
}

// The match start pass (PdzTestMpSetupMatchStart, before): a new series for the coming match.
void PdzTestMpSnapshotReset()
{
  std::lock_guard<std::mutex> lock(g_snap_mutex);
  g_snap = SnapState{};
}

namespace pdz::test
{
  // pdz::test::LogSummary (test exit; the Swap hook, game thread): a last snapshot ("exit") while the match still
  // runs, then the SUMMARY line.
  void LogMpSnapshotSummary(const char *why)
  {
    if (REXCVAR_GET(pdz_test_mp_snapshot_s) <= 0)
    {
      return;
    }
    std::lock_guard<std::mutex> lock(g_snap_mutex);
    SnapState &s = g_snap;
    const uint8_t *base = g_snap_base;
    if (base && s.running && !s.ended && MatchMultiplayer(base) &&
        Load32(base, kMatchClock + kMatchStart) == s.start_ms)
    {
      TakeSnapshot(base, s, "exit", MatchMs(base));
    }
    LogSnapshotSummary(s, why);
  }
} // namespace pdz::test
