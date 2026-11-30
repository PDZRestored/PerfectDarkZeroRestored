// Boss taunt exchanges (Sun 29 Nov 2026). See taunt_exchange_Sun29Nov.h.
#include "taunt_exchange_Sun29Nov.h"

#include <chrono>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>

#include "ally_talk_Sun29Nov.h"
#include "guest_readable_Sat21Nov.h"
#include "lab_stealth.h"
#include "speech_polish_Sun29Nov.h"

REX_EXTERN(sub_82202D20); // cue reference (ref, name)
REX_EXTERN(sub_822014B8); // the radio queue (ref, f1 time to start, f2 delay, r6 priority, r7 speaker, r8)
REX_EXTERN(sub_822011B0); // a radio line playing (0, lane mask) -> r3
REX_EXTERN(sub_82201268); // a radio line queued (0) -> r3

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kPlayerOne = 0x82E3C3E4, kHealth = 120;
  constexpr uint32_t kLabels[3] = {0x84, 0x17D, 0x17E}; // Rare's TAUNT / INSULT / RIDICULE (LEFT / UP / RIGHT)
  constexpr double kShowS = 6.0;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }
  int64_t NowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
  float Health(const uint8_t *base, uint32_t c)
  {
    if (!Ok(base, c, 0x100))
    {
      return 0.0f;
    }
    const uint32_t v = L32(base, c + kHealth);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  bool CutscenePlaying(const uint8_t *base)
  {
    const uint32_t player = Ok(base, kGame + 68, 4) ? L32(base, kGame + 68) : 0;
    return Ok(base, player, 16) && L32(base, player + 12) == 3;
  }
  uint32_t ConversationCount(const uint8_t *base)
  {
    const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
    return Ok(base, a + 0x2F9, 1) ? base[a + 0x2F9] : 0;
  }
  bool RadioBusy(PPCContext &ctx, uint8_t *base)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = 0;
    frame.ctx.r4.u64 = 0xFF;
    sub_822011B0(frame.ctx, base);
    bool busy = (frame.ctx.r3.u32 & 0xFF) != 0;
    frame.ctx.r3.u64 = 0;
    sub_82201268(frame.ctx, base);
    return busy || (frame.ctx.r3.u32 & 0xFF) != 0;
  }

  // Night of Sun 29 Nov (never talk over anything; reset at every level start):
  //   - a line of ours for a speaker starts only when that speaker says nothing else (his own speech component, a
  //     radio line of his);
  //   - the boss's line and Jo's answer are followed by NAME in the radio lanes: "ended" is that line having played
  //     and left its lane, not just a quiet radio;
  //   - if one of Rare's own lines of the boss starts during the exchange, Rare's wins: a line of ours he is saying
  //     is stopped (Rare's lane stop), and the reaction is dropped;
  //   - the reaction starts only once Jo's answer has ENDED and the boss is saying nothing; it gets 1 s to start.
  struct Exchange
  {
    // 0 none, 1 the boss's line (waiting for it to end), 2 the prompt up, 3 Jo's line (then the reaction), 4 Jo's line
    // waits for Jo to be quiet, 5 the reaction plays (watched)
    int phase = 0;
    pdz::tauntx::Spec spec;
    uint32_t boss = 0, script = 0;
    int64_t since = 0, gone_since = 0;
    bool seen = false;       // the line followed has been seen playing in a lane
    bool rare_spoke = false; // one of Rare's own lines of the boss started during the exchange
    pdz::takes::Button button = pdz::takes::kTaunt;
    const char *track = nullptr; // the boss's line followed in phase 1 (ours, or Rare's own taunt)
  };
  Exchange g;
  uint32_t g_gen = 0;
  const char *g_cut = nullptr; // the boss's taunt of ours that last gave way to Rare's own line

  void Next(int phase)
  {
    g.phase = phase;
    g.since = NowNs();
    g.gone_since = 0;
    g.seen = false;
  }
  double Waited() { return double(NowNs() - g.since) * 1e-9; }

  // A level start (Rare's level setup ran: a first load, a mission restart, a reload): nothing of the exchange
  // before is kept. No call into the HUD: the script the prompt was on is gone or new.
  void SyncLevel()
  {
    const uint32_t gen = pdz::speech29::LevelGen();
    if (gen != g_gen)
    {
      if (g.phase != 0)
      {
        REXLOG_INFO("pdz_taunts: {}: exchange dropped (a level start)", g.spec.tag);
      }
      g = Exchange{};
      g_gen = gen;
    }
  }

  // The followed line's state: 0 not started yet, 1 playing or waiting, 2 ended (it played and has been gone 0.3 s).
  int LineState(const uint8_t *base, const char *cue)
  {
    const int now_state = pdz::speech29::RadioLine(base, cue);
    if (now_state != 0)
    {
      g.seen = g.seen || now_state == 2;
      g.gone_since = 0;
      return 1;
    }
    if (!g.seen)
    {
      return 0;
    }
    const int64_t now = NowNs();
    if (!g.gone_since)
    {
      g.gone_since = now;
    }
    return now - g.gone_since > 300'000'000LL ? 2 : 1;
  }

  // One of Rare's own lines of the boss now: his own speech component's, or a radio line of his that is not ours.
  const char *RareLine(const uint8_t *base)
  {
    if (const uint32_t own = pdz::speech29::OwnLine(base, g.boss))
    {
      return pdz::speech29::SoundCue(base, own);
    }
    const char *const ours[3] = {g.spec.boss_cue, g.spec.reaction, g.track};
    return pdz::speech29::RadioLineOf(base, g.boss, ours, 3);
  }
  // Rare's wins: a line of ours the boss is saying now is stopped. True if one was.
  bool StopOurs(PPCContext &ctx, uint8_t *base, const char *cue)
  {
    int lane = -1;
    if (cue && pdz::speech29::RadioLine(base, cue, &lane) == 2)
    {
      pdz::speech29::StopLane(ctx, base, lane);
      return true;
    }
    return false;
  }
  bool Quiet(const uint8_t *base, uint32_t who)
  {
    return !pdz::speech29::OwnLine(base, who) && !pdz::speech29::RadioLineOf(base, who, nullptr, 0);
  }
  const char *ButtonName(pdz::takes::Button b)
  {
    return b == pdz::takes::kTaunt ? "TAUNT" : b == pdz::takes::kInsult ? "INSULT" : "RIDICULE";
  }
} // namespace

namespace pdz::tauntx
{
  uint32_t Script(const uint8_t *base)
  {
    const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
    const uint32_t b = Ok(base, a + 0x2D8, 4) ? L32(base, a + 0x2D8) : 0;
    const uint32_t s = Ok(base, b + 0x74, 4) ? L32(base, b + 0x74) : 0;
    return Ok(base, s, 0x3D8) ? s : 0;
  }

  bool Say(PPCContext &ctx, uint8_t *base, const char *cue, uint32_t speaker, double start_s)
  {
    rex::CallFrame frame(ctx);
    constexpr uint32_t kRef = 260;
    const std::string zeros(kRef, 0);
    const uint32_t ref = rex::ppc::stack_push(frame.ctx, base, zeros.data(), kRef);
    const std::string n(cue);
    const uint32_t str = rex::ppc::stack_push(frame.ctx, base, n.c_str(), uint32_t(n.size() + 1));
    frame.ctx.r3.u64 = ref;
    frame.ctx.r4.u64 = str;
    sub_82202D20(frame.ctx, base);
    if (L32(base, ref + 256) == 0xFFFFFFFFu)
    {
      return false; // not in a loaded bank
    }
    frame.ctx.r3.u64 = ref;
    frame.ctx.f1.f64 = start_s; // time to start (Rare's level lines: 1 s)
    frame.ctx.f2.f64 = 0.0;
    frame.ctx.r6.u64 = 0;
    frame.ctx.r7.u64 = speaker;
    frame.ctx.r8.u64 = 0;
    sub_822014B8(frame.ctx, base);
    return true;
  }

  bool Busy()
  {
    SyncLevel();
    return g.phase != 0;
  }

  bool SpeakerQuiet(const uint8_t *base, uint32_t who) { return Quiet(base, who); }

  bool WasCut(const char *boss_cue)
  {
    if (!g_cut || g_cut != boss_cue)
    {
      return false;
    }
    g_cut = nullptr;
    return true;
  }

  bool CanStart(PPCContext &ctx, uint8_t *base)
  {
    SyncLevel();
    const uint32_t jo = L32(base, kPlayerOne);
    const uint32_t script = Script(base);
    return g.phase == 0 && Ok(base, jo, 0x3300) && Health(base, jo) > 0.0f && script && !lab_stealth::CounterOpGameNow() &&
           !CutscenePlaying(base) && ConversationCount(base) == 0 && !pdz::allytalk::PromptUp(base, script) && !RadioBusy(ctx, base);
  }

  bool Start(PPCContext &ctx, uint8_t *base, const Spec &spec, uint32_t boss)
  {
    if (!CanStart(ctx, base) || !(Health(base, boss) > 0.0f) || !spec.boss_cue)
    {
      return false;
    }
    if (!Quiet(base, boss))
    {
      return false; // he is saying something of his own: never over it
    }
    if (!Say(ctx, base, spec.boss_cue, boss, 1.0))
    {
      REXLOG_INFO("pdz_taunts: {}: {} is in no loaded bank: no exchange", spec.tag, spec.boss_cue + 15);
      return false;
    }
    g = Exchange{};
    g.spec = spec;
    g.boss = boss;
    g.script = Script(base);
    g.track = spec.boss_cue;
    Next(1);
    REXLOG_INFO("pdz_taunts: {}: the boss says {} (the radio queue, the boss the speaker); the prompt follows when it has ended",
                spec.tag, spec.boss_cue + 15);
    return true;
  }

  void Follow(const uint8_t *base, const Spec &spec, uint32_t boss, const char *rare_cue)
  {
    SyncLevel();
    if (g.phase != 0)
    {
      REXLOG_INFO("pdz_taunts: {}: Rare's taunt while an exchange is under way: no prompt for this one", spec.tag);
      return;
    }
    g = Exchange{};
    g.spec = spec;
    g.boss = boss;
    g.script = Script(base);
    g.track = rare_cue;
    Next(1);
    REXLOG_INFO("pdz_taunts: {}: Rare's taunt asked; the prompt follows when it has ended", spec.tag);
  }

  void Tick(PPCContext &ctx, uint8_t *base)
  {
    SyncLevel();
    if (g.phase == 0)
    {
      return;
    }
    const uint32_t jo = L32(base, kPlayerOne);
    const uint32_t script = Script(base);
    const char *drop = script != g.script                 ? "the level changed"
                       : !Ok(base, jo, 0x3300)            ? "no player"
                       : !(Health(base, g.boss) > 0.0f)   ? "the boss is down"
                       : CutscenePlaying(base)            ? "a cutscene"
                                                          : nullptr;
    if (drop)
    {
      if (g.phase == 2 && script == g.script)
      {
        pdz::allytalk::HidePrompt(ctx, base, script);
      }
      REXLOG_INFO("pdz_taunts: {}: exchange dropped ({})", g.spec.tag, drop);
      g = Exchange{};
      return;
    }
    // Rare's own lines of the boss, through the whole exchange.
    if (const char *rare = g.rare_spoke ? nullptr : RareLine(base))
    {
      g.rare_spoke = true;
      const bool cut = (g.phase == 1 && g.spec.boss_cue && StopOurs(ctx, base, g.spec.boss_cue)) ||
                       (g.phase == 5 && StopOurs(ctx, base, g.spec.reaction));
      REXLOG_INFO("pdz_taunts: {}: Rare's own line of the boss starts ({}) during the exchange: Rare's wins{}{}", g.spec.tag, rare,
                  cut ? "; our line of his is stopped" : "", g.spec.reaction && g.phase < 5 ? "; no reaction will follow" : "");
      if (g.phase == 1 && g.spec.boss_cue)
      {
        REXLOG_INFO("pdz_taunts: {}: exchange dropped (his taunt gave way to Rare's line: no prompt)", g.spec.tag);
        g_cut = g.spec.boss_cue;
        g = Exchange{};
        return;
      }
      if (g.phase == 5)
      {
        g = Exchange{};
        return;
      }
    }
    if (g.phase == 1)
    {
      // The boss's line: ours gets 1 s to start (Rare's rule for a level line), Rare's own up to 12 s.
      const int st = g.track ? LineState(base, g.track) : 2;
      if (st == 0 && Waited() > (g.spec.boss_cue ? 3.0 : 12.0))
      {
        REXLOG_INFO("pdz_taunts: {}: exchange dropped (the boss's line never started)", g.spec.tag);
        g = Exchange{};
        return;
      }
      if (st != 2 && Waited() < 20.0)
      {
        return;
      }
      if (ConversationCount(base) != 0 || !pdz::allytalk::ShowPrompt(ctx, base, script, kLabels[0], kLabels[1], kLabels[2], jo, g.boss))
      {
        REXLOG_INFO("pdz_taunts: {}: the line has ended but another prompt or conversation is up: no prompt", g.spec.tag);
        g = Exchange{};
        return;
      }
      Next(2);
      REXLOG_INFO("pdz_taunts: {}: the line has ended: Rare's prompt shown (TAUNT / INSULT / RIDICULE) for {:.0f} s", g.spec.tag, kShowS);
      return;
    }
    if (g.phase == 2)
    {
      const uint32_t pick = pdz::allytalk::Pick(base, script);
      if (pick == kLabels[0] || pick == kLabels[1] || pick == kLabels[2])
      {
        pdz::allytalk::HidePrompt(ctx, base, script);
        g.button = pick == kLabels[0] ? pdz::takes::kTaunt : pick == kLabels[1] ? pdz::takes::kInsult : pdz::takes::kRidicule;
        Next(4);
      }
      else
      {
        if (Waited() > kShowS || !pdz::allytalk::PromptUp(base, script))
        {
          pdz::allytalk::HidePrompt(ctx, base, script);
          REXLOG_INFO("pdz_taunts: {}: no answer: the prompt hidden, nothing said", g.spec.tag);
          g = Exchange{};
        }
        return;
      }
    }
    if (g.phase == 4)
    {
      // Jo's answer: never over another line of hers (2 s for her to be quiet, or nothing).
      if (!Quiet(base, jo))
      {
        if (Waited() > 2.0)
        {
          REXLOG_INFO("pdz_taunts: {}: pick {}: Jo is saying something else: no answer, nothing more", g.spec.tag, ButtonName(g.button));
          g = Exchange{};
        }
        return;
      }
      const bool take = pdz::takes::OrderForButton(g.spec.jo_cue, g.button);
      const bool ok = Say(ctx, base, g.spec.jo_cue, jo, 2.0);
      REXLOG_INFO("pdz_taunts: {}: pick {}: Jo says {} (the radio queue, Jo the speaker; {}){}{}", g.spec.tag, ButtonName(g.button),
                  g.spec.jo_cue + 15, take ? "the take sorted to that button" : "XACT's random take", ok ? "" : ": NOT in a loaded bank",
                  g.spec.reaction && ok ? "; the boss's reaction follows when her line has ended" : "");
      if (ok && g.spec.reaction)
      {
        Next(3);
      }
      else
      {
        g = Exchange{};
      }
      return;
    }
    if (g.phase == 3)
    {
      const int st = LineState(base, g.spec.jo_cue);
      if (st == 0 && Waited() > 4.0)
      {
        REXLOG_INFO("pdz_taunts: {}: Jo's line never started: no reaction", g.spec.tag);
        g = Exchange{};
        return;
      }
      if (st != 2 && Waited() < 20.0)
      {
        return;
      }
      if (g.rare_spoke || !Quiet(base, g.boss))
      {
        REXLOG_INFO("pdz_taunts: {}: Jo's line has ended; no reaction ({})", g.spec.tag,
                    g.rare_spoke ? "Rare's own line of the boss came during the exchange" : "the boss is saying something else");
        g = Exchange{};
        return;
      }
      const bool ok = Say(ctx, base, g.spec.reaction, g.boss, 1.0);
      REXLOG_INFO("pdz_taunts: {}: Jo's line has ended: the boss's reaction {} {}", g.spec.tag, g.spec.reaction + 15,
                  ok ? "said" : "NOT in a loaded bank");
      if (ok)
      {
        Next(5);
      }
      else
      {
        g = Exchange{};
      }
      return;
    }
    if (g.phase == 5)
    {
      // The reaction is watched to its end (Rare's own line of his would stop it, above).
      const int st = LineState(base, g.spec.reaction);
      if (st == 2 || (st == 0 && Waited() > 2.0) || Waited() > 15.0)
      {
        g = Exchange{};
      }
    }
  }
} // namespace pdz::tauntx
