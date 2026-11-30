// Restored-speech polish (Sun 29 Nov 2026, night). See speech_polish_Sun29Nov.h. TU3 addresses.
//
// RARE'S MUSIC DUCK (read from the code, measured with pdz_duck_log_Sun29Nov):
//   - The level's radio queue (822014B8) has two lanes (lane struct 82E68388 + 32 x lane: +0 the sound playing, +4 its
//     item, +8 the waiting list). A line whose cue is in XACT category 18 goes to lane 0, any other to lane 1.
//   - When a lane STARTS a line (lane update 822017A8, 82201A68-82201AD0), in a solo game with the level's ducking
//     byte set (level object +1848) and Rare's player test 82200FA0 passing: Rare's category fade 821FBF08 takes
//     category 15 (the level music) to level 45; a category-18 line takes category 7 (character speech) to 45 too.
//     The fade's time is one constant for every line.
//   - When the lane's line ENDS or is stopped (82201DA0): 821FBFD0 gives every category but the line's own back its
//     100, then 821FBF08 fades category 15 with a second, release constant.
//   - Rare's conversation task (Killian's exchange, Dr Carroll's and the pilot's orders) asks the same fades itself.
//   - A character's own bark (his speech component, 8262CAE0) asks for no fade at all.
//   The fade itself (82276AD0) eases from the level the category has now to the target over the given seconds.
//
// pdz_duck_log_Sun29Nov (log only): every fade / set asked of categories 15 and 7 (target, seconds, who asked), every
// move of their level as it happens (from, to, seconds), every radio line's start and end per lane (cue, its XACT
// category, the speaker), every line a speech component starts, and conversations starting / ending.
#include "speech_polish_Sun29Nov.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_duck_log_Sun29Nov, false, "Debug",
                    "Log only (Sun 29 Nov night): Rare's music ducking as it happens: every fade asked of the music and "
                    "character-speech categories (target, seconds, who asked), every move of their level (from, to, "
                    "seconds), each radio line's start and end, each line a character's own speech starts, and "
                    "conversations starting / ending")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_taunt_button_lines_Sun29Nov, true, "Gameplay",
                    "Boss taunts (Sun 29 Nov night): each button says its own line. Rare recorded three answers for "
                    "every boss taunt and plays a random one whatever is picked; with this on, TAUNT / INSULT / RIDICULE "
                    "each play the take sorted to it (Killian, Mai Hem in the Mansion and on Outpost, Zhang Li, the "
                    "Brothers). Off = Rare's random take")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pdz_fix_conversation_duck_hold_Mon30Nov, true, "Gameplay",
                    "Rare's conversations keep the music down (Mon 30 Nov): a three-way conversation (the Subway mechanic, "
                    "Father's consoles, the Mansion's intercom, Killian's exchange, the escorts' orders) lowers the music "
                    "when it starts, but the end of any radio line during it (one of Chandra's, her conversation hint, "
                    "one of Jo's answers) faded the music back up, and the conversation never asked again: the rest "
                    "was said under full music. Now the radio's release leaves the music at the conversation's level "
                    "while one is running; the conversation's own end brings it back, as before. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_821FBF08); // Rare's category fade (r3 category, r4 level 0..100, f1 seconds)
REX_EXTERN(__imp__sub_821FBE08); // Rare's category set (r3 category, r4 level, r5 cancel a fade)
REX_EXTERN(__imp__sub_8262CAE0); // a speech component starts a line (r3 component, r4 cue reference, r5 placed, r6 owner, r7)
REX_EXTERN(__imp__sub_8262C620); // a player's speech component says the picked option's cue (component, node, code, alerted)
REX_EXTERN(sub_82201DA0);        // the radio queue: stop a lane's line (r3 lane)

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kPlayerOne = 0x82E3C3E4;
  constexpr uint32_t kCategoryTable = 0x82E67C48; // 32 bytes per category: +0x1C level, +0x1D fading, +0x1F the fade's target
  constexpr uint32_t kRadio = 0x82E68388;         // + 32 x lane
  constexpr uint32_t kItemSpeaker = 276, kSoundName = 52, kSoundCategory = 312, kSoundState = 340;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return a >= 0x10000u && a < 0xC0000000u && pdz::guestmem::Ok(base, a, n); }
  double NowS()
  {
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  }
  bool DuckLog() { return REXCVAR_GET(pdz_duck_log_Sun29Nov); }
  const char *Short(const char *name) { return std::strncmp(name, "XACT_SOUNDBANK_", 15) == 0 ? name + 15 : name; }
  // A guest text of at most `max` characters, "" if unreadable (never crosses into an unmapped page).
  const char *Text(const uint8_t *base, uint32_t a, uint32_t max = 96)
  {
    if (!Ok(base, a, max))
    {
      return "";
    }
    const char *t = reinterpret_cast<const char *>(base + a);
    return strnlen(t, max) < max ? t : "";
  }
  std::string Who(const uint8_t *base, uint32_t who)
  {
    if (!who)
    {
      return "nobody";
    }
    if (Ok(base, kPlayerOne, 4) && who == L32(base, kPlayerOne))
    {
      return "Jo";
    }
    return fmt::format("{:08X} ({})", who, Ok(base, who, 0x8C) ? Text(base, L32(base, who + 136), 48) : "?");
  }
  // The items of a lane: the one playing first (if any), then the waiting ones. Calls f(item, playing).
  template <typename F>
  void ForLaneItems(const uint8_t *base, int lane, F &&f)
  {
    const uint32_t l = kRadio + 32u * uint32_t(lane);
    if (!Ok(base, l, 32))
    {
      return;
    }
    const uint32_t playing = L32(base, l + 4);
    if (Ok(base, playing, 288))
    {
      f(playing, true);
    }
    const uint32_t array = L32(base, l + 8), first = L32(base, l + 16);
    if (!Ok(base, array, 8) || !first || first < array)
    {
      return;
    }
    int32_t idx = int16_t((first - array) >> 3);
    for (int n = 0; n < 16 && idx >= 0; ++n)
    {
      const uint32_t e = array + uint32_t(idx) * 8;
      if (!Ok(base, e, 8))
      {
        return;
      }
      const uint32_t item = L32(base, e + 4);
      idx = int16_t((uint32_t(base[e + 2]) << 8) | base[e + 3]);
      if (Ok(base, item, 288) && item != playing)
      {
        f(item, false);
      }
    }
  }

  std::atomic<uint32_t> g_level_gen{1};
} // namespace

namespace pdz::speech29
{
  void LevelReset() { g_level_gen.fetch_add(1, std::memory_order_relaxed); }
  uint32_t LevelGen() { return g_level_gen.load(std::memory_order_relaxed); }

  const char *SoundCue(const uint8_t *base, uint32_t sound)
  {
    if (!Ok(base, sound, 344))
    {
      return "";
    }
    const char *t = reinterpret_cast<const char *>(base + sound + kSoundName);
    return strnlen(t, 200) < 200 && std::strncmp(t, "XACT_SOUNDBANK_", 15) == 0 ? t + 15 : "";
  }

  uint32_t OwnLine(const uint8_t *base, uint32_t who)
  {
    if (!Ok(base, who, 0x31C0))
    {
      return 0;
    }
    const uint32_t comp = who + (L32(base, who + 12) == 2 ? 0x1E9Cu : 0x3190u);
    const uint32_t sound = L32(base, comp + 4);
    const char *cue = SoundCue(base, sound);
    if (!*cue)
    {
      return 0; // none, or no longer a sound
    }
    // An effort sound is not a line (the Arena run s1: Zhang Li's jump grunt ZHANGLI_HUP came every few seconds and
    // counted as "his own line"): grunts, screams, breaths, coughs and pain sounds pass.
    for (const char *effort : {"_HUP", "_SCREAM", "_GRUNT", "_EXHALE", "_COUGH", "_BREATH", "_HURT", "_NEAR_DEATH"})
    {
      if (std::strstr(cue, effort) && !std::strstr(cue, "PLAYER_")) // (<VOICE>_PLAYER_MINOR_HURT is a spoken line)
      {
        return 0;
      }
    }
    const uint32_t state = L32(base, sound + kSoundState);
    return state != 0 && state != 6 && state != 8 ? sound : 0; // (6 / 8: ended, as Rare's lane update reads it)
  }

  int RadioLine(const uint8_t *base, const char *cue, int *lane_out)
  {
    int found = 0;
    for (int lane = 0; lane < kLanes && cue; ++lane)
    {
      ForLaneItems(base, lane, [&](uint32_t item, bool playing) {
        const int rank = playing ? 2 : 1;
        if (rank > found && std::strncmp(reinterpret_cast<const char *>(base + item), cue, 255) == 0)
        {
          found = rank;
          if (lane_out)
          {
            *lane_out = lane;
          }
        }
      });
    }
    return found;
  }

  const char *RadioLineOf(const uint8_t *base, uint32_t who, const char *const *ours, int n_ours)
  {
    const char *hit = nullptr;
    for (int lane = 0; lane < kLanes && who; ++lane)
    {
      ForLaneItems(base, lane, [&](uint32_t item, bool) {
        if (hit || L32(base, item + kItemSpeaker) != who)
        {
          return;
        }
        const char *name = reinterpret_cast<const char *>(base + item);
        for (int i = 0; i < n_ours; ++i)
        {
          if (ours[i] && std::strncmp(name, ours[i], 255) == 0)
          {
            return;
          }
        }
        hit = Short(name);
      });
    }
    return hit;
  }

  void StopLane(PPCContext &ctx, uint8_t *base, int lane)
  {
    if (lane < 0 || lane >= kLanes)
    {
      return;
    }
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = kRadio + 32u * uint32_t(lane);
    sub_82201DA0(frame.ctx, base);
  }

  // ---- the duck log's sampler ----
  void Frame(const uint8_t *base)
  {
    if (!DuckLog())
    {
      return;
    }
    struct Cat
    {
      uint32_t id;
      int level = -1, from = -1;
      double moving_since = 0, last_change = 0;
    };
    static Cat cats[2] = {{15}, {7}};
    const double now = NowS();
    for (Cat &c : cats)
    {
      const uint32_t e = kCategoryTable + 32 * c.id;
      const int level = base[e + 0x1C];
      if (c.level < 0)
      {
        c.level = level;
        REXLOG_INFO("pdz_duck: t {:.2f} category {} is at level {}", now, c.id, level);
        continue;
      }
      if (level != c.level)
      {
        if (c.from < 0)
        {
          c.from = c.level;
          c.moving_since = now;
        }
        c.level = level;
        c.last_change = now;
      }
      else if (c.from >= 0 && now - c.last_change > 0.15)
      {
        // (with every other category that is not at 100 now: Rare's line start also silences some)
        std::string others;
        for (uint32_t k = 0; k < 25; ++k)
        {
          const uint32_t ek = kCategoryTable + 32 * k;
          if (k != c.id && base[ek + 0x1E] && base[ek + 0x1C] != 100)
          {
            others += fmt::format(" {}:{}", k, int(base[ek + 0x1C]));
          }
        }
        REXLOG_INFO("pdz_duck: t {:.2f} category {} went {} -> {} in {:.2f} s (from t {:.2f} to t {:.2f}); other enabled categories "
                    "not at 100:{}",
                    now, c.id, c.from, level, c.last_change - c.moving_since, c.moving_since, c.last_change,
                    others.empty() ? " none" : others);
        c.from = -1;
      }
    }
    static uint32_t lane_item[kLanes] = {};
    static std::string lane_name[kLanes];
    for (int lane = 0; lane < kLanes; ++lane)
    {
      const uint32_t l = kRadio + 32u * uint32_t(lane);
      const uint32_t item = L32(base, l + 4);
      if (item == lane_item[lane])
      {
        continue;
      }
      if (lane_item[lane])
      {
        REXLOG_INFO("pdz_duck: t {:.2f} radio lane {}: {} ENDS", now, lane, lane_name[lane]);
      }
      lane_item[lane] = item;
      if (Ok(base, item, 288))
      {
        const uint32_t sound = L32(base, l);
        lane_name[lane] = Short(Text(base, item, 200));
        REXLOG_INFO("pdz_duck: t {:.2f} radio lane {}: {} STARTS (XACT category {}, speaker {}, priority {})", now, lane, lane_name[lane],
                    Ok(base, sound, 344) ? int(L32(base, sound + kSoundCategory)) : -1, Who(base, L32(base, item + kItemSpeaker)),
                    int32_t(L32(base, item + 268)));
      }
    }
    static int conv = -1;
    const uint32_t a = L32(base, kGame + 0x1C);
    const int n = Ok(base, a + 0x2F9, 1) ? base[a + 0x2F9] : 0;
    if (n != conv)
    {
      if (conv >= 0)
      {
        REXLOG_INFO("pdz_duck: t {:.2f} conversations running: {} -> {}", now, conv, n);
      }
      conv = n;
    }
  }
} // namespace pdz::speech29

namespace
{
  // Mon 30 Nov: the conversation task Rare is updating (or our hint is holding) now.
  std::atomic<uint32_t> g_conv_task{0};
  std::atomic<int64_t> g_conv_seen_ns{0};
  // When the conversation last DID something: one of the two was speaking, its prompt was up, or our hint held it.
  // The hold needs that within kQuietNs: a conversation that has failed can keep its task (and Rare's own lowered
  // music) for a long time without another word.
  std::atomic<int64_t> g_conv_active_ns{0};
  std::atomic<bool> g_we_held{false}; // the music is down because WE kept it down at a radio release
  // The last conversation's two characters and whether it lowered the music (kept past the task's end: the other
  // one's closing lines come from the level script after the task has gone, before Rare's release).
  std::atomic<uint32_t> g_conv_character{0}, g_conv_player{0};
  std::atomic<bool> g_conv_dipped{false};
  bool Speaking(const uint8_t *base, uint32_t who) { return Ok(base, who, 0x3198) && L32(base, who + 0x3194) != 0; }
  constexpr int64_t kQuietNs = 6'000'000'000LL;
  int64_t SteadyNs()
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  // True when the radio queue is giving the music back (its line ended or was stopped: 821FBFD0's loop and the fade
  // after it in 82201DA0 / the lane update) while one of Rare's conversations has the music down.
  bool ConversationHoldsMusic(const uint8_t *base, uint32_t lr)
  {
    const bool radio_release = (lr >= 0x821FBFD0u && lr < 0x821FC050u) || (lr >= 0x82201DA0u && lr < 0x82201F40u);
    if (!radio_release || !REXCVAR_GET(pdz_fix_conversation_duck_hold_Mon30Nov))
    {
      return false;
    }
    if (!g_conv_task.load(std::memory_order_relaxed) || !g_conv_dipped.load(std::memory_order_relaxed))
    {
      return false; // no conversation, or it has not lowered the music (Rare's 821E1A08 sets the task's byte +0x60)
    }
    if (SteadyNs() - g_conv_active_ns.load(std::memory_order_relaxed) > kQuietNs)
    {
      return false; // nothing said and no prompt for 6 s: the talk is over, whatever the task still does
    }
    const uint32_t game = L32(base, kGame + 0x1C);
    if (!Ok(base, game + 0x2F9, 1) || base[game + 0x2F9] == 0)
    {
      return false; // Rare's own count of conversations that have the sound
    }
    const uint32_t character = g_conv_character.load(std::memory_order_relaxed);
    if (Ok(base, character, 0x1870) && (L32(base, character + 0x186C) & 0x20))
    {
      return false; // the other one is alerted: the talk is over, whatever the task still does
    }
    return true;
  }
} // namespace

namespace pdz::speech29
{
  void ConversationSeen(const uint8_t *base, uint32_t task, bool held_for_hint)
  {
    const int64_t now = SteadyNs();
    g_conv_task.store(task, std::memory_order_relaxed);
    g_conv_seen_ns.store(now, std::memory_order_relaxed);
    // (a character's speech word +0x3194: not 0 while his own speech component says a line; Rare's task reads it too)
    bool active = held_for_hint;
    if (Ok(base, task, 0x70))
    {
      const uint32_t character = L32(base, task + 0x10), player = L32(base, task + 0x68);
      g_conv_character.store(character, std::memory_order_relaxed);
      g_conv_player.store(player, std::memory_order_relaxed);
      g_conv_dipped.store(base[task + 0x60] != 0, std::memory_order_relaxed);
      active = active || Speaking(base, character) || Speaking(base, player);
    }
    if (active)
    {
      g_conv_active_ns.store(now, std::memory_order_relaxed);
    }
  }
  void ConversationPrompt() { g_conv_active_ns.store(SteadyNs(), std::memory_order_relaxed); }

  // Once a frame (the Swap, game thread): music that is down only because we kept it down goes back up once the
  // conversation has been quiet for 6 s (or its task is gone) and the radio is silent, with the radio's own release
  // time. Rare's release, when it comes first, clears the flag (the fade hook).
  void DuckTick(PPCContext &ctx, uint8_t *base)
  {
    if (!g_we_held.load(std::memory_order_relaxed))
    {
      return;
    }
    const int64_t now = SteadyNs();
    const bool task_runs = now - g_conv_seen_ns.load(std::memory_order_relaxed) <= 500'000'000LL;
    // (the two keep counting as the conversation while they speak, also after the task has gone)
    if (Speaking(base, g_conv_character.load(std::memory_order_relaxed)) || Speaking(base, g_conv_player.load(std::memory_order_relaxed)))
    {
      g_conv_active_ns.store(now, std::memory_order_relaxed);
    }
    if (now - g_conv_active_ns.load(std::memory_order_relaxed) <= kQuietNs)
    {
      return;
    }
    if (!Ok(base, kRadio, 64) || Ok(base, L32(base, kRadio + 4), 288) || Ok(base, L32(base, kRadio + 36), 288))
    {
      return; // a radio line is playing: its own end releases the music
    }
    g_we_held.store(false, std::memory_order_relaxed);
    if (base[kCategoryTable + 32 * 15 + 0x1C] > 50)
    {
      return; // already back
    }
    REXLOG_INFO("pdz_duck: t {:.2f} the conversation {} with the music still down from our hold: given back (category 15 to 100 over "
                "1.5 s) (pdz_fix_conversation_duck_hold_Mon30Nov)",
                NowS(), task_runs ? "has been quiet for 6 s" : "has ended and been quiet for 6 s without its own release");
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = 15;
    frame.ctx.r4.u64 = 100;
    frame.ctx.f1.f64 = 1.5;
    __imp__sub_821FBF08(frame.ctx, base);
  }
} // namespace pdz::speech29

REX_HOOK_RAW(sub_821FBF08)
{
  if (ctx.r3.u32 == 15 && (ctx.r4.u32 & 0xFF) > 45 && ConversationHoldsMusic(base, uint32_t(ctx.lr)))
  {
    static int said = 0;
    if (DuckLog() || said < 4)
    {
      ++said;
      REXLOG_INFO("pdz_duck: t {:.2f} HELD: the radio's release asked the music (category 15) back to {} (from {:08X}) while one "
                  "of Rare's conversations has it down: it stays at 45 until the conversation's own end "
                  "(pdz_fix_conversation_duck_hold_Mon30Nov)",
                  NowS(), ctx.r4.u32 & 0xFF, uint32_t(ctx.lr));
    }
    ctx.r4.u64 = 45;
    g_we_held.store(true, std::memory_order_relaxed);
  }
  else if (ctx.r3.u32 == 15 && (ctx.r4.u32 & 0xFF) > 45 && uint32_t(ctx.lr) != 0x821E28D8u)
  {
    g_we_held.store(false, std::memory_order_relaxed); // someone gives the music back for real
  }
  // The other way round: the conversation's own end gives the music back (821E28B0, the call at 821E28D4) while a radio
  // line is playing (Chandra often speaks as a conversation ends): the line keeps its dip, and its own end releases it.
  else if (ctx.r3.u32 == 15 && (ctx.r4.u32 & 0xFF) > 45 && uint32_t(ctx.lr) == 0x821E28D8u &&
           REXCVAR_GET(pdz_fix_conversation_duck_hold_Mon30Nov) && (base[kCategoryTable + 32 * 15 + 0x1C] <= 50 || (base[kCategoryTable + 32 * 15 + 0x1D] && base[kCategoryTable + 32 * 15 + 0x1F] <= 50)) &&
           ((Ok(base, kRadio, 64) && Ok(base, L32(base, kRadio + 4), 288)) || (Ok(base, kRadio, 64) && Ok(base, L32(base, kRadio + 36), 288))))
  {
    if (DuckLog())
    {
      REXLOG_INFO("pdz_duck: t {:.2f} HELD: a conversation's end asked the music back to {} while a radio line plays: it stays at 45 "
                  "until that line's own end (pdz_fix_conversation_duck_hold_Mon30Nov)",
                  NowS(), ctx.r4.u32 & 0xFF);
    }
    ctx.r4.u64 = 45;
  }
  if (DuckLog() && (ctx.r3.u32 == 15 || ctx.r3.u32 == 7))
  {
    const uint32_t e = kCategoryTable + 32 * ctx.r3.u32;
    REXLOG_INFO("pdz_duck: t {:.2f} FADE asked: category {} from level {} to {} over {:.2f} s{} (asked from {:08X})", NowS(), ctx.r3.u32,
                int(base[e + 0x1C]), ctx.r4.u32 & 0xFF, ctx.f1.f64, base[e + 0x1E] ? "" : " [category not enabled: set at once]",
                uint32_t(ctx.lr));
  }
  __imp__sub_821FBF08(ctx, base);
}

REX_HOOK_RAW(sub_821FBE08)
{
  if (DuckLog() && (ctx.r3.u32 == 15 || ctx.r3.u32 == 7))
  {
    const uint32_t e = kCategoryTable + 32 * ctx.r3.u32;
    if (int(base[e + 0x1C]) != int(ctx.r4.u32 & 0xFF)) // (a re-push of the same level is not a change)
    {
      REXLOG_INFO("pdz_duck: t {:.2f} SET asked: category {} from level {} to {} at once (asked from {:08X})", NowS(), ctx.r3.u32,
                  int(base[e + 0x1C]), ctx.r4.u32 & 0xFF, uint32_t(ctx.lr));
    }
  }
  __imp__sub_821FBE08(ctx, base);
}

REX_HOOK_RAW(sub_8262CAE0)
{
  if (DuckLog())
  {
    const uint32_t comp = ctx.r3.u32, ref = ctx.r4.u32;
    const char *name = Short(Text(base, ref, 200));
    if (std::strstr(name, "SPEECH") || std::strstr(name, "TAUNT") || std::strstr(name, "FLASHBANG") || std::strstr(name, "BLIND"))
    {
      REXLOG_INFO("pdz_duck: t {:.2f} a speech component starts {} (owner {}, placed {}, kind {}; asked from {:08X})", NowS(), name,
                  Who(base, Ok(base, comp, 40) ? L32(base, comp + 36) : 0), ctx.r5.u32 & 0xFF, ctx.r7.u32, uint32_t(ctx.lr));
    }
  }
  __imp__sub_8262CAE0(ctx, base);
}

// ---- one line per button ----
namespace
{
  struct TakeRow
  {
    const char *cue;                 // without XACT_SOUNDBANK_
    uint8_t taunt, insult, ridicule; // the take (1-3, the bank's variation order) sorted to each button
  };
  // Sorted by ear on the speech listening page, the bank's variation order (the list of Sun 29 Nov, 20:30-20:54).
  constexpr TakeRow kTakes[] = {
      {"LV03_SPEECH_JO_A", 2, 3, 1}, {"LV03_SPEECH_JO_B", 2, 3, 1}, {"LV03_SPEECH_JO_C", 2, 3, 1}, {"LV03_SPEECH_JO_D", 3, 1, 2}, // Killian
      {"LV04_SPEECH_JO_E", 2, 3, 1}, {"LV04_SPEECH_JO_F", 3, 1, 2}, {"LV04_SPEECH_JO_G", 2, 3, 1}, {"LV04_SPEECH_JO_H", 3, 1, 2}, // Mai Hem, Mansion
      {"LV12_SPEECH_JO_A", 2, 3, 1}, {"LV12_SPEECH_JO_B", 3, 1, 2}, {"LV12_SPEECH_JO_C", 1, 3, 2}, {"LV12_SPEECH_JO_D", 3, 2, 1}, // Mai Hem, Outpost
      {"LV14_SPEECH_JO_A", 2, 3, 1}, {"LV14_SPEECH_JO_B", 1, 3, 2}, {"LV14_SPEECH_JO_C", 1, 3, 2}, {"LV14_SPEECH_JO_D", 2, 3, 1},
      {"LV14_SPEECH_JO_E", 1, 2, 3}, // Zhang Li
      {"LV08_SPEECH_JO_A", 2, 3, 1}, {"LV08_SPEECH_JO_B", 3, 2, 1}, {"LV08_SPEECH_JO_C", 2, 3, 1}, {"LV08_SPEECH_JO_D", 1, 3, 2},
      {"LV08_SPEECH_JO_E", 2, 3, 1}, {"LV08_SPEECH_JO_F", 1, 2, 3}, // the Brothers
  };
  const char *const kButtonName[3] = {"TAUNT", "INSULT", "RIDICULE"};

  struct TakeOrder
  {
    std::string cue; // without XACT_SOUNDBANK_
    int take = 0, button = 0;
    double at = 0;
  };
  std::mutex g_take_mutex;
  TakeOrder g_take_order;
  thread_local int t_take = 0, t_button = 0;
  thread_local std::string t_take_cue;
} // namespace

namespace pdz::takes
{
  bool OrderForButton(const char *cue, Button button)
  {
    if (!REXCVAR_GET(pdz_taunt_button_lines_Sun29Nov) || !cue)
    {
      return false;
    }
    const char *name = Short(cue);
    for (const TakeRow &row : kTakes)
    {
      if (std::strcmp(row.cue, name) == 0)
      {
        std::lock_guard<std::mutex> lock(g_take_mutex);
        g_take_order.cue = name;
        g_take_order.take = button == kTaunt ? row.taunt : button == kInsult ? row.insult : row.ridicule;
        g_take_order.button = int(button);
        g_take_order.at = NowS();
        return true;
      }
    }
    return false;
  }

  void PrimeBegin(const uint8_t *base, uint32_t sound)
  {
    t_take = 0;
    if (!g_take_order.take) // (an unlocked look: nearly every sound primed has no order waiting)
    {
      return;
    }
    const char *name = pdz::speech29::SoundCue(base, sound);
    std::lock_guard<std::mutex> lock(g_take_mutex);
    if (!g_take_order.take)
    {
      return;
    }
    if (NowS() - g_take_order.at > 15.0)
    {
      REXLOG_INFO("pdz_taunt_take: {}: the line did not start within 15 s of the pick: the order for take {} is dropped",
                  g_take_order.cue, g_take_order.take);
      g_take_order = TakeOrder{};
      return;
    }
    if (g_take_order.cue == name)
    {
      t_take = g_take_order.take;
      t_button = g_take_order.button;
      t_take_cue = g_take_order.cue;
      g_take_order = TakeOrder{};
    }
  }

  void PrimeEnd()
  {
    if (t_take)
    {
      REXLOG_INFO("pdz_taunt_take: {}: {} asked for take {}, but XACT made no variation pick for this start: its own take plays",
                  t_take_cue, kButtonName[t_button], t_take);
      t_take = 0;
    }
  }

  bool Pick(PPCContext &ctx, uint8_t *base)
  {
    if (!t_take)
    {
      return false;
    }
    const int take = t_take;
    t_take = 0;
    const uint32_t list = ctx.r3.u32;
    const uint32_t h = Ok(base, list, 12) ? L32(base, list + 8) : 0;
    const uint32_t count = Ok(base, h, 8) ? (L32(base, h) & 0xFFFF) : 0;
    if (count != 3 || take > int(count))
    {
      REXLOG_INFO("pdz_taunt_take: {}: {} asked for take {}, but the cue has {} takes, not 3: XACT's own take plays (random)",
                  t_take_cue, kButtonName[t_button], take, count);
      return false;
    }
    const uint32_t index = uint32_t(take - 1);
    base[h + 4] = uint8_t(index >> 8); // XACT's pick writes the chosen index there too (its no-repeat memory)
    base[h + 5] = uint8_t(index);
    ctx.r3.u64 = index;
    REXLOG_INFO("pdz_taunt_take: {}: {} plays take {} of {} (pdz_taunt_button_lines_Sun29Nov)", t_take_cue, kButtonName[t_button], take,
                count);
    return true;
  }
} // namespace pdz::takes

// Rare's conversation task has Jo say the picked option's cue (Killian's exchange; code 2 = the first option LEFT,
// 3 = the second RIGHT, 4 = the third UP: 8262C674-8262C694). All three options of a Killian node carry the same
// cue; the button picked orders its take. The option's own label (its first word: Rare's text id 0x84 TAUNT, 0x17D
// INSULT, 0x17E RIDICULE) decides which button it is; the place only when the label is not one of them.
REX_HOOK_RAW(sub_8262C620)
{
  const uint32_t node = ctx.r4.u32, code = ctx.r5.u32 & 0xFF;
  if (REXCVAR_GET(pdz_taunt_button_lines_Sun29Nov) && code >= 2 && code <= 4 && Ok(base, node, 0x50))
  {
    const uint32_t option = node + 0x14 + 20 * (code - 2);
    const char *cue = Text(base, L32(base, option + 4), 96);
    if (std::strncmp(cue, "XACT_SOUNDBANK_LV", 17) == 0 && std::strstr(cue, "_SPEECH_JO_"))
    {
      const uint32_t label = L32(base, option);
      const pdz::takes::Button by_place = code == 2 ? pdz::takes::kTaunt : code == 4 ? pdz::takes::kInsult : pdz::takes::kRidicule;
      const pdz::takes::Button button = label == 0x84    ? pdz::takes::kTaunt
                                        : label == 0x17D ? pdz::takes::kInsult
                                        : label == 0x17E ? pdz::takes::kRidicule
                                                         : by_place;
      if (pdz::takes::OrderForButton(cue, button))
      {
        REXLOG_INFO("pdz_taunt_take: a conversation: Jo answers with {} (option code {}, its label id {:X}): the {} take is ordered",
                    Short(cue), code, label, kButtonName[button]);
      }
    }
  }
  __imp__sub_8262C620(ctx, base);
}
