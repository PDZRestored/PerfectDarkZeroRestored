// Ally talk (Sun 29 Nov 2026): the parts of Rare's prompt and conversation machinery that Dr Carroll's orders and the
// Jungle pilot's orders share. See ally_talk_Sun29Nov.h.
#include "ally_talk_Sun29Nov.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>

#include "guest_readable_Sat21Nov.h"

REXCVAR_DEFINE_DOUBLE(pdz_ally_prompt_keep_deg_Sun29Nov, 4.0, "Gameplay",
                      "Ally orders (Dr Carroll, the Jungle pilot), Sun 29 Nov: once the prompt is up it stays while Jo's aim "
                      "is within this many degrees of the ally's body (it shows on Rare's green crosshair)")
    .range(0.0, 20.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pdz_ally_prompt_grace_s_Sun29Nov, 0.5, "Gameplay",
                      "Ally orders, Sun 29 Nov: the prompt hides this many seconds after Jo's aim has left the ally")
    .range(0.0, 3.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_8254BC28); // "this character holds a weapon" (r3 character) -> r3
REX_EXTERN(__imp__sub_8264FF00); // text by id (r3 id, r4 string object) -> r3 the object
REX_EXTERN(sub_82151F48);        // show the CommsRing (script, id left, id up, id right, target, speaker)
REX_EXTERN(sub_82152050);        // hide it (script)
REX_EXTERN(sub_8254E1C0);        // Rare's crosshair colour (viewer, object under the crosshair) -> 0 / 1 red / 2 green
REX_EXTERN(sub_8262F330);        // Rare's string object: assign (object, UTF-16, length, 1 = not owned)
REX_EXTERN(sub_821E1740);        // Jo-AI conversation task: ctor (memory, r4 0)
REX_EXTERN(sub_82171210);        // add a task to a character (scheduler, task)
REX_EXTERN(sub_821433D8);        // weak reference: assign (reference, object)
REX_EXTERN(sub_8239D740);        // Rare's allocator (bytes, tag 10)
REX_EXTERN(sub_8217FF00);        // clear a task queue (queue)
REX_EXTERN(sub_8217F0F0);        // push a task on a task queue (queue, task)
REX_EXTERN(sub_821784F0);        // small task memory (bytes)
REX_EXTERN(sub_821A1538);        // look-at-object task (memory, object, 1, 0, 0)
REX_EXTERN(sub_82517410);        // character sees object (character, object, 1) -> r3
REX_EXTERN(sub_821F0080);        // tuning lookup (table, entry, 0) -> r3
REX_EXTERN(sub_821F1C58);        // tuning value as a float (r3 from the lookup) -> f1

namespace
{
  constexpr uint32_t kTaskPool = 0x82E5D43C; // Rare's task pool (+4 free list, +16 count)
  constexpr uint32_t kUnderCrosshair = 0x1F34, kGreen = 2;
  constexpr uint32_t kAiFlags = 0x187C, kBreak = 0x1884, kScheduler = 0x18D4, kJoList = 0x3280, kEntryNode = 0x3292;
  constexpr uint32_t kScriptPick = 0x3C8, kScriptPromptTarget = 0x3D0;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  inline void S32(uint8_t *base, uint32_t a, uint32_t v)
  {
    v = _byteswap_ulong(v);
    std::memcpy(base + a, &v, 4);
  }
  inline bool Ok(const uint8_t *base, uint32_t a, uint32_t n) { return pdz::guestmem::Ok(base, a, n); }

  uint32_t Call(PPCContext &ctx, uint8_t *base, PPCFunc *f, uint64_t a, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0,
                uint64_t e = 0, uint64_t f6 = 0)
  {
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = a;
    frame.ctx.r4.u64 = b;
    frame.ctx.r5.u64 = c;
    frame.ctx.r6.u64 = d;
    frame.ctx.r7.u64 = e;
    frame.ctx.r8.u64 = f6;
    frame.ctx.r9.u64 = 0;
    frame.ctx.r10.u64 = 0;
    f(frame.ctx, base);
    return frame.ctx.r3.u32;
  }

  struct Label
  {
    uint32_t id, text, len;
  };
  std::mutex g_labels_lock;
  std::vector<Label> g_labels;
  thread_local bool t_in_talk = false;

  uint32_t PutString(uint8_t *base, uint32_t &at, const char *s)
  {
    const uint32_t a = at;
    const size_t n = std::strlen(s) + 1;
    std::memcpy(base + a, s, n);
    at += uint32_t((n + 3) & ~size_t(3));
    return a;
  }
} // namespace

namespace pdz::allytalk
{
  bool SetLabel(uint32_t id, const char *text)
  {
    std::lock_guard<std::mutex> hold(g_labels_lock);
    for (const Label &l : g_labels)
    {
      if (l.id == id)
      {
        return true;
      }
    }
    uint8_t *base = REX_KERNEL_MEMORY()->virtual_membase();
    const uint32_t len = uint32_t(std::strlen(text));
    const uint32_t t = REX_KERNEL_MEMORY()->SystemHeapAlloc(2 * (len + 1));
    if (!t)
    {
      return false;
    }
    for (uint32_t c = 0; c <= len; ++c) // the game's wide text is big-endian UTF-16
    {
      base[t + 2 * c] = 0;
      base[t + 2 * c + 1] = c < len ? uint8_t(text[c]) : 0;
    }
    g_labels.push_back({id, t, len});
    return true;
  }

  bool PromptUp(const uint8_t *base, uint32_t script) { return Ok(base, script, 0x3D4) && L32(base, script + kScriptPromptTarget) != 0; }

  bool ShowPrompt(PPCContext &ctx, uint8_t *base, uint32_t script, uint32_t left, uint32_t up, uint32_t right,
                  uint32_t player, uint32_t speaker)
  {
    if (!Ok(base, script, 0x3D8) || PromptUp(base, script))
    {
      return false; // another prompt is up (Rare's own conversation): it wins
    }
    Call(ctx, base, sub_82151F48, script, left, up, right, player, speaker);
    return PromptUp(base, script);
  }

  void HidePrompt(PPCContext &ctx, uint8_t *base, uint32_t script)
  {
    if (Ok(base, script, 0x3D8))
    {
      Call(ctx, base, sub_82152050, script);
    }
  }

  uint32_t Pick(const uint8_t *base, uint32_t script) { return Ok(base, script, 0x3CC) ? L32(base, script + kScriptPick) : 0; }

  bool GreenOn(PPCContext &ctx, uint8_t *base, uint32_t player, uint32_t who)
  {
    if (!Ok(base, player, kUnderCrosshair + 4) || !who)
    {
      return false;
    }
    const uint32_t under = L32(base, player + kUnderCrosshair);
    const bool his = under == who || (Ok(base, under, 0x60) && L32(base, under + 0x5C) == who);
    return his && Call(ctx, base, sub_8254E1C0, player, under) == kGreen;
  }

  uint32_t BuildList(uint8_t *base, const char *reply_cue, const Slot &left, const Slot &up, const Slot &right)
  {
    constexpr uint32_t kHeader = 0x28, kNode = 0x50, kNodes = 15, kBytes = kHeader + kNode * kNodes + 0x200;
    const uint32_t m = REX_KERNEL_MEMORY()->SystemHeapAlloc(kBytes);
    if (!m)
    {
      return 0;
    }
    std::memset(base + m, 0, kBytes);
    uint32_t at = m + kHeader + kNode * kNodes;
    const uint32_t empty = PutString(base, at, "");
    const uint32_t reply = PutString(base, at, reply_cue);
    const Slot *slot[3] = {&left, &up, &right};
    uint32_t cue[3];
    for (int i = 0; i < 3; ++i)
    {
      cue[i] = slot[i]->jo_cue ? PutString(base, at, slot[i]->jo_cue) : empty;
    }
    // Header: +0 the repeat line, +8 the timeout node, +9 the timer (s), +0xC the gun warning, +0x1C / +0x20 / +0x24
    // the label ids (LEFT / UP / RIGHT). The task is started past the walk-up, the warning and the wait for a pick, so
    // the two lines and the timer are never reached; they point at an empty name, as Rare's own unused slots do.
    S32(base, m + 0x00, empty);
    base[m + 0x08] = 4;
    base[m + 0x09] = 9;
    S32(base, m + 0x0C, empty);
    S32(base, m + 0x1C, left.label);
    S32(base, m + 0x20, up.label);
    S32(base, m + 0x24, right.label);
    // Nodes: +0 id, +1 result, +2 level message, +3 0x7F, +8 the speaker's line, then three options of 20 bytes (+0
    // note, +4 Jo's cue, +8 0x7F, +10 the next node's id). Option 1 is the pick of +0x1C (LEFT), option 2 of +0x24
    // (RIGHT), option 3 of +0x20 (UP) (821E2188-821E21C0).
    for (uint32_t i = 0; i < kNodes; ++i)
    {
      const uint32_t n = m + kHeader + kNode * i;
      base[n + 0] = 0x0F; // Rare's filler id
      base[n + 3] = 0x7F;
      S32(base, n + 8, empty);
      for (uint32_t k = 0; k < 3; ++k)
      {
        const uint32_t o = n + 0x14 + 20 * k;
        S32(base, o + 0, empty);
        S32(base, o + 4, empty);
        base[o + 8] = 0x7F;
        base[o + 10] = 0x0F;
      }
    }
    const uint32_t n0 = m + kHeader;
    base[n0 + 0] = 0x0E;
    const int order[3] = {0, 2, 1};     // options 1 (LEFT), 2 (RIGHT), 3 (UP) -> slots
    const uint8_t node_of[3] = {1, 2, 3}; // slot LEFT -> node 1, UP -> node 2, RIGHT -> node 3
    for (uint32_t k = 0; k < 3; ++k)
    {
      const int s = order[k];
      if (!slot[s]->label)
      {
        continue;
      }
      const uint32_t o = n0 + 0x14 + 20 * k;
      S32(base, o + 4, cue[s]);
      base[o + 10] = node_of[s];
    }
    for (int s = 0; s < 3; ++s)
    {
      const uint32_t n = m + kHeader + kNode * node_of[s];
      base[n + 0] = node_of[s];
      base[n + 1] = slot[s]->result;
      base[n + 2] = 0; // no level message
      S32(base, n + 8, reply);
    }
    return m;
  }

  uint32_t StartTalk(PPCContext &ctx, uint8_t *base, uint32_t speaker, uint32_t jo, uint32_t list, uint8_t code, Saved &saved)
  {
    if (!Ok(base, speaker, 0x3300) || !list)
    {
      return 0;
    }
    uint32_t m = 0;
    const uint32_t head = L32(base, kTaskPool + 4);
    if (Ok(base, head, 0x70))
    {
      S32(base, kTaskPool + 4, L32(base, head));
      S32(base, kTaskPool + 16, L32(base, kTaskPool + 16) + 1);
      m = head;
    }
    else
    {
      m = Call(ctx, base, sub_8239D740, 0x70, 10);
      if (!Ok(base, m, 0x70))
      {
        return 0;
      }
    }
    saved.list = L32(base, speaker + kJoList);
    saved.entry = base[speaker + kEntryNode];
    saved.done_bit = L32(base, speaker + kAiFlags) & 0x80000000u;
    saved.break_bit = L32(base, speaker + kBreak) & 0x1u;
    S32(base, speaker + kJoList, list);
    base[speaker + kEntryNode] = 0;
    Call(ctx, base, sub_821E1740, m, 0);
    Call(ctx, base, sub_821433D8, m + kConvTarget, jo); // the task's start keeps a target that is already set
    base[m + kConvPick] = code;
    base[m + 0x45] = 1; // "repeat line done": never asked to repeat
    Call(ctx, base, sub_82171210, speaker + kScheduler, m);
    return m;
  }

  void RestoreSpeaker(uint8_t *base, uint32_t speaker, const Saved &saved)
  {
    if (!Ok(base, speaker, 0x3300))
    {
      return;
    }
    S32(base, speaker + kJoList, saved.list);
    base[speaker + kEntryNode] = saved.entry;
    S32(base, speaker + kAiFlags, (L32(base, speaker + kAiFlags) & ~0x80000000u) | saved.done_bit);
    S32(base, speaker + kBreak, (L32(base, speaker + kBreak) & ~0x1u) | saved.break_bit);
  }

  const char *PrepareTalk(uint8_t *base, uint32_t task, uint32_t none_result)
  {
    const uint8_t state = base[task + kConvState];
    if (state == 0)
    {
      // Rare's state 0 walks the speaker up and checks Jo's hands; an alerted speaker goes straight on (821E1D7C).
      // Ours goes straight to state 7 with the pick already made: Jo says the option's line.
      base[task + kConvState] = 7;
      return "starts in Rare's state 7 (speak): Jo's line";
    }
    if (state == 13 && L32(base, task + kConvResult) == 1)
    {
      S32(base, task + kConvResult, none_result);
      return "Rare's task failed the talk; ended as 'no order'";
    }
    return "";
  }

  void SetInTalk(bool on) { t_in_talk = on; }

  double KeepDeg() { return REXCVAR_GET(pdz_ally_prompt_keep_deg_Sun29Nov); }
  double GraceS() { return REXCVAR_GET(pdz_ally_prompt_grace_s_Sun29Nov); }

  float AimOffDeg(const uint8_t *base, uint32_t player, uint32_t who)
  {
    if (!Ok(base, player, 0x1678) || !Ok(base, who, 0x40))
    {
      return 999.0f;
    }
    const auto lf = [&](uint32_t a) {
      const uint32_t v = L32(base, a);
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    };
    constexpr float kPi = 3.14159265f;
    const float dx = lf(who + 48) - lf(player + 48), dz = lf(who + 56) - lf(player + 56);
    const float d = std::sqrt(dx * dx + dz * dz);
    if (d < 1.0f || std::fabs(lf(player + 0x1674)) > 30.0f)
    {
      return 999.0f;
    }
    float diff = std::atan2(dx, dz) * 180.0f / kPi - lf(player + 0x1670);
    while (diff > 180.0f)
    {
      diff -= 360.0f;
    }
    while (diff < -180.0f)
    {
      diff += 360.0f;
    }
    const float half = std::atan2(25.0f, d) * 180.0f / kPi; // his body's half-width at that distance
    return std::max(0.0f, std::fabs(diff) - half);
  }

  float SetMovePace(PPCContext &ctx, uint8_t *base, uint32_t character, uint32_t entry)
  {
    const uint32_t m = Ok(base, character, 0x30F4) ? L32(base, character + 0x30F0) : 0;
    if (!Ok(base, m, 0xC0) || !Ok(base, L32(base, m + 0x38), 4))
    {
      return -1.0f;
    }
    double t;
    {
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = L32(base, m + 0x38);
      frame.ctx.r4.u64 = entry;
      frame.ctx.r5.u64 = 0;
      sub_821F0080(frame.ctx, base);
      sub_821F1C58(frame.ctx, base);
      t = frame.ctx.f1.f64;
    }
    const auto lf = [&](uint32_t a) {
      const uint32_t v = L32(base, a);
      float f;
      std::memcpy(&f, &v, 4);
      return double(f);
    };
    uint64_t bits;
    std::memcpy(&bits, base + 0x820EACE8, 8);
    bits = _byteswap_uint64(bits);
    double fallback;
    std::memcpy(&fallback, &bits, 8);
    // Rare's two fsel: (+0xBC - t >= 0 ? t : +0xBC), then (t >= 0 ? that : the constant at 820EACE8)
    const double cap = lf(m + 0xBC);
    double v = (cap - t >= 0.0) ? t : cap;
    v = (t >= 0.0) ? v : fallback;
    const float out = float(v);
    uint32_t ob;
    std::memcpy(&ob, &out, 4);
    S32(base, m + 0xB8, ob);
    return out;
  }

  void ClearQueue(PPCContext &ctx, uint8_t *base, uint32_t queue)
  {
    if (Ok(base, queue, 0x1200))
    {
      Call(ctx, base, sub_8217FF00, queue);
    }
  }

  void LookAt(PPCContext &ctx, uint8_t *base, uint32_t queue, uint32_t object)
  {
    const uint32_t m = Ok(base, queue, 0x1200) ? Call(ctx, base, sub_821784F0, 0x50) : 0;
    if (!Ok(base, m, 0x50))
    {
      return;
    }
    const uint32_t look = Call(ctx, base, sub_821A1538, m, object, 1, 0, 0);
    Call(ctx, base, sub_8217F0F0, queue, look);
  }

  bool Sees(PPCContext &ctx, uint8_t *base, uint32_t who, uint32_t object)
  {
    return Ok(base, who, 0x3300) && Ok(base, object, 0x100) && (Call(ctx, base, sub_82517410, who, object, 1) & 0xFF) != 0;
  }

  bool FightNear(const uint8_t *base, uint32_t player, uint32_t ally)
  {
    constexpr uint32_t kGame = 0x82D6BFD8, kWorldFirst = 43212, kWorldEnd = 43216, kGuardVtable = 0x820C45A0;
    constexpr uint32_t kPosition = 48, kHealth = 120, kHidden = 6272, kAlert = 0x186C;
    const uint32_t world = L32(base, kGame + 24);
    if (!Ok(base, world + kWorldFirst, 8) || !Ok(base, player, 0x100))
    {
      return false;
    }
    const auto lf = [&](uint32_t a) {
      const uint32_t v = L32(base, a);
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    };
    const uint32_t end = L32(base, world + kWorldEnd);
    uint32_t node = L32(base, world + kWorldFirst);
    for (int i = 0; node != end && Ok(base, node, 16) && i < 16384; ++i, node = L32(base, node + 12))
    {
      const uint32_t o = L32(base, node + 4);
      if (o == ally || o == player || !Ok(base, o, kHidden + 4) || L32(base, o) != kGuardVtable ||
          (L32(base, o + kHidden) & 0x10) || !(lf(o + kHealth) > 0.0f))
      {
        continue;
      }
      const float dx = lf(o + kPosition) - lf(player + kPosition), dy = lf(o + kPosition + 4) - lf(player + kPosition + 4),
                  dz = lf(o + kPosition + 8) - lf(player + kPosition + 8);
      if ((L32(base, o + kAlert) & 0x30) && (L32(base, o + kAiFlags) & 0x00400000u) && dx * dx + dy * dy + dz * dz < 2500.0f * 2500.0f)
      {
        return true;
      }
    }
    return false;
  }
} // namespace pdz::allytalk

// Rare's "holds a weapon" test: inside the update of a conversation of ours it answers no, so Rare's task never asks
// Jo to put her gun away and never fails the talk for a drawn gun. Everywhere else it is Rare's.
REX_HOOK_RAW(sub_8254BC28)
{
  if (t_in_talk)
  {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_8254BC28(ctx, base);
}

// Text by id: our labels. Every other id is Rare's.
REX_HOOK_RAW(sub_8264FF00)
{
  const uint32_t id = ctx.r3.u32;
  if ((id >> 16) == 0x5A5A)
  {
    uint32_t text = 0, len = 0;
    {
      std::lock_guard<std::mutex> hold(g_labels_lock);
      for (const Label &l : g_labels)
      {
        if (l.id == id)
        {
          text = l.text, len = l.len;
        }
      }
    }
    if (text)
    {
      const uint32_t object = ctx.r4.u32;
      rex::CallFrame frame(ctx);
      frame.ctx.r3.u64 = object;
      frame.ctx.r4.u64 = text;
      frame.ctx.r5.u64 = len;
      frame.ctx.r6.u64 = 1;
      sub_8262F330(frame.ctx, base);
      ctx.r3.u64 = object;
      return;
    }
  }
  __imp__sub_8264FF00(ctx, base);
}
