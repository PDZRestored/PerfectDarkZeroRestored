// Mai Hem's comebacks, Outpost (Sun 29 Nov 2026; pdz_restore_maihem_outpost_Sun29Nov).
//
// Rare's Outpost flag-change speech function (8237B918, 8237D9E8-8237DB00) plays Mai Hem's taunts through the level's
// radio queue: E at the hovercraft fight's start, G / F / H under 75 / 50 / 30 % of her health, each once. Nothing
// follows them, and Outpost has no Jo list; Jo's answers were recorded (LV12_SPEECH_JO_A-D, three takes each) and are
// named nowhere. Here, when the game asks for one of her taunts (the cue lookup, sub_82202D20), the moment is noted;
// once the radio is quiet again (her line has ended: Rare's own tests 822011B0 / 82201268), Rare's prompt is shown
// directly on the level script (sub_82151F48, as Rare's taunt lists show it) with Rare's own labels TAUNT / INSULT /
// RIDICULE (text ids 0x84 / 0x17D / 0x17E, the labels of Killian's taunt list) for 6 s. Any pick has Jo say her
// matching cue (E -> JO_A, F -> JO_B, G -> JO_C, H -> JO_D; the bank picks the take). No answer: nothing. No
// conversation task on her, no reaction line, no gameplay effect: she fights on throughout.
//
// How Jo says it (Sun 29 Nov polish): through the level's radio queue WITH JO AS THE SPEAKER (r7 = player 1), as Rare
// queues its own Jo lines on this level (LV12_SPEECH_JO_01, 8237C4A0) and elsewhere (LV08_SPEECH_JO_CONTACT_CHAN).
// Measured (polish runs a3 / a4): a line with a speaker is handed to that speaker's speech component when it starts
// (the lane update, 82201BEC-82201C28: player +0x1E9C), which is the component Rare's conversation task uses for
// Jo's answers in Killian's exchange (821E23D8); and the radio queue ducks Rare's sound category 0x0F to 45 % while it
// plays, as the conversation does through Killian's whole exchange. Her taunt, our earlier comeback (no speaker, the
// way Chandra's radio calls go) and this all duck the same; Jo's speech component on its own (no conversation, no
// queue) does not duck at all. The recordings are as loud as her taunts (loudest 400 ms -9.2 dBFS for JO_A, -8.8 for
// TAUNT_E). No gain of ours.
//
// Test tool pdz_test_say_Sun29Nov ("path,cue[,tag]", once per new value; any level with a level script): a cue
// said through one path, to measure it with the heard meter: radio0 (the radio queue, no speaker), radiojo (the radio
// queue with Jo as speaker, as Rare queues its own Jo level lines: LV12_SPEECH_JO_01, LV08_SPEECH_JO_CONTACT_CHAN), jo
// (Jo's own speech component, as Killian's exchange).
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>
#include <rex/system/kernel_state.h>

#include "ally_talk_Sun29Nov.h"
#include "taunt_exchange_Sun29Nov.h"
#include "squad_orders_Sun29Nov.h"
#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_BOOL(pdz_restore_maihem_outpost_Sun29Nov, true, "Gameplay",
                    "Outpost, Mai Hem's hovercraft fight (Sun 29 Nov): after each of her taunts, Rare's prompt (TAUNT / "
                    "INSULT / RIDICULE) for a few seconds; any pick and Jo answers with her recorded comeback. She fights "
                    "on throughout. Off = her taunts with no answer, as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(sub_82202D20); // cue reference (ref, name)
REX_EXTERN(sub_822014B8); // the radio queue (ref, f1 time to start, f2 delay, r6 priority, r7, r8)
REX_EXTERN(sub_822011B0); // a radio line playing (0, lane mask) -> r3
REX_EXTERN(sub_82201268); // a radio line queued (0) -> r3
REX_EXTERN(__imp__sub_82374378); // Outpost's level script: update (r3 script)
REX_EXTERN(sub_8262C620);        // a player's speech component says the picked option's cue (component, node, code, alerted)

REXCVAR_DEFINE_STRING(pdz_test_say_Sun29Nov, "", "Testing",
                      "TESTING TOOL (Sun 29 Nov): \"path,cue[,tag]\", once per new value: the cue (without XACT_SOUNDBANK_) "
                      "said through radio0 (the level's radio queue, no speaker), radiojo (the radio queue, Jo as speaker) "
                      "or jo (Jo's own speech component, as in Killian's exchange). For the heard meter")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace
{
  constexpr uint32_t kGame = 0x82D6BFD8, kPlayerOne = 0x82E3C3E4, kScriptVtable = 0x820A6A50;
  constexpr uint32_t kMaihem = 0x904;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }

  uint32_t Script(const uint8_t *base)
  {
    const uint32_t a = Ok(base, kGame + 0x1C, 4) ? L32(base, kGame + 0x1C) : 0;
    const uint32_t b = Ok(base, a + 0x2D8, 4) ? L32(base, a + 0x2D8) : 0;
    const uint32_t s = Ok(base, b + 0x74, 4) ? L32(base, b + 0x74) : 0;
    return Ok(base, s, 0x910) && L32(base, s) == kScriptVtable ? s : 0;
  }
  const char *const kJo[4] = {"XACT_SOUNDBANK_LV12_SPEECH_JO_A", "XACT_SOUNDBANK_LV12_SPEECH_JO_B",
                              "XACT_SOUNDBANK_LV12_SPEECH_JO_C", "XACT_SOUNDBANK_LV12_SPEECH_JO_D"};

  // Jo says a cue the way Rare's conversation task has her answer (Killian's exchange): a node whose first option
  // carries the cue (node +0x14 + 4), pick code 2 (that option), the speaker's "alerted" bit.
  bool SayAsJo(PPCContext &ctx, uint8_t *base, uint32_t jo, const char *name, uint32_t speaker)
  {
    static uint32_t node = 0, text = 0;
    if (!node)
    {
      node = REX_KERNEL_MEMORY()->SystemHeapAlloc(0x50);
      text = REX_KERNEL_MEMORY()->SystemHeapAlloc(96);
      if (!node || !text)
      {
        return false;
      }
    }
    const size_t n = std::strlen(name);
    if (n >= 96 || !Ok(base, jo, 0x1EA0))
    {
      return false;
    }
    std::memset(base + node, 0, 0x50);
    std::memcpy(base + text, name, n + 1);
    const uint32_t be = _byteswap_ulong(text);
    std::memcpy(base + node + 0x18, &be, 4);
    const bool alerted = Ok(base, speaker, 0x1870) && (L32(base, speaker + 0x186C) & 0x10) != 0;
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = jo + 0x1E9C;
    frame.ctx.r4.u64 = node;
    frame.ctx.r5.u64 = 2;
    frame.ctx.r6.u64 = alerted ? 1 : 0;
    sub_8262C620(frame.ctx, base);
    return frame.ctx.r3.u32 != 0;
  }
} // namespace

namespace pdz::maihem
{
  // cut_scenarios.cpp's cue-name hook, before Rare's lookup: her taunts are noted (the shared exchange path follows
  // them: taunt_exchange_Sun29Nov.cpp). The name is not changed.
  void CueName(const uint8_t *base, uint32_t name)
  {
    if (!Ok(base, name, 48) || std::memcmp(base + name, "XACT_SOUNDBANK_LV12_SPEECH_MAIHEM_TAUNT_", 40) != 0 ||
        !REXCVAR_GET(pdz_restore_maihem_outpost_Sun29Nov))
    {
      return;
    }
    const char c = char(base[name + 40]);
    if (c < 'E' || c > 'H' || base[name + 41] != 0)
    {
      return;
    }
    const int which = c == 'E' ? 0 : c == 'F' ? 1 : c == 'G' ? 2 : 3;
    const uint32_t script = Script(base);
    static const char *const kTags[4] = {"Outpost, Mai Hem TAUNT_E", "Outpost, Mai Hem TAUNT_F", "Outpost, Mai Hem TAUNT_G",
                                         "Outpost, Mai Hem TAUNT_H"};
    pdz::tauntx::Spec spec;
    spec.tag = kTags[which];
    spec.jo_cue = kJo[which];
    static const char *const kRare[4] = {"XACT_SOUNDBANK_LV12_SPEECH_MAIHEM_TAUNT_E", "XACT_SOUNDBANK_LV12_SPEECH_MAIHEM_TAUNT_F",
                                         "XACT_SOUNDBANK_LV12_SPEECH_MAIHEM_TAUNT_G", "XACT_SOUNDBANK_LV12_SPEECH_MAIHEM_TAUNT_H"};
    pdz::tauntx::Follow(base, spec, script ? L32(base, script + kMaihem) : 0, kRare[which]);
  }

  void TestSay(PPCContext &ctx, uint8_t *base)
  {
    static std::string seen;
    const std::string want = REXCVAR_GET(pdz_test_say_Sun29Nov);
    if (want == seen)
    {
      return;
    }
    seen = want;
    const size_t c1 = want.find(',');
    if (c1 == std::string::npos)
    {
      return;
    }
    const std::string path = want.substr(0, c1);
    const size_t c2 = want.find(',', c1 + 1);
    const std::string cue = "XACT_SOUNDBANK_" + want.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
    const uint32_t jo = L32(base, kPlayerOne);
    bool ok = false;
    if (path == "radio0" || path == "radiojo")
    {
      ok = pdz::tauntx::Say(ctx, base, cue.c_str(), path == "radiojo" && Ok(base, jo, 0x100) ? jo : 0);
    }
    else if (path == "jo")
    {
      ok = SayAsJo(ctx, base, jo, cue.c_str(), 0);
    }
    REXLOG_INFO("pdz_test: say '{}': {} through {}", want, ok ? "said" : "NOT said", path);
  }
} // namespace pdz::maihem

// Outpost's level script update: Rare's update first, then the exchange's frame.
REX_HOOK_RAW(sub_82374378)
{
  __imp__sub_82374378(ctx, base);
  pdz::maihem::TestSay(ctx, base);
  pdz::tauntx::Tick(ctx, base);
  pdz::squad::LevelTick(ctx, base, pdz::squad::kOutpost); // Sun 29 Nov night: squad orders (squad_orders_Sun29Nov.cpp)
}
