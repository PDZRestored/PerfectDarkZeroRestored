// Transparency vs water (0.9.2, Rare's bug; pdz_fix_transparency_water, on by default, F1 toggles it).
//
// Rare's transparent stage sub_826216D0 (traced in Nightclub's harbour, overnight 092's follow-up) runs, in order:
//   1. sub_82622510 (returns to 82621ABC): a bucket of meshes, the water's first layer (PS ccf49f44) among them;
//   2. sub_82603AC0 (returns to 82621AE0): the additive glows (82608510; the street-lamp halos, PS d5ce1e70);
//   3. sub_826F21D0: a resolve of the scene colour (with the glows in it) to 1D700000;
//   4. sub_82622510 (returns to 82621B68): the same water meshes again, the second layer (PS a2917857, the
//      refraction fog), which composites that copy over the water area.
// The glows write no depth, so step 4 paints over every glow in front of the water: looking at the sea through a
// street-lamp halo, the water covers the halo (play testing, 7 Nov). On a real Xbox 360 too (the emulator path draws the
// same calls in the same order).
// The fix: the glow call of step 2 is held back (its eight arguments, all from sub_826216D0's callee-saved
// registers, are kept) and made right after step 4 returns, before the next resolve. The glows are then drawn over
// the finished water, depth-tested against the same scene depth; nothing else moves. Should step 4 not run in a
// frame, the held call is made when sub_826216D0 returns, so no glow is ever lost.
//
// Diagnostic stage: pdz_transparency_trace_frame = N logs, for the one game frame whose counter (82D6BFD8 + 136,
// the Swap count) reaches N, every entry of Rare's mesh drawer sub_82710CC0 (the water layers, the alpha meshes)
// and of the glow / particle pass sub_826216D0 (-> 82603AC0 -> 82608510, the additive street-light glows), each
// with its guest call chain, so the frame's own order can be read.
#include <sstream>
#include "level_only_Wed30Dec.h"
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>

#include <atomic>
#include <unordered_map>
#include <unordered_set>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include <imgui.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/keybinds.h>

#include <fmt/format.h>

#include "../game_cvars.h"
#include "render/native/native_manga_tag_Tue01Dec.h"

#include <algorithm>
#include <map>
#include <cmath>
#include <memory>
#include <vector>
#include "guest_readable_Sat21Nov.h"
namespace pdz::native::pt
{
  bool CharNamesWanted(); // (Tue 8 Dec, TRACK B) the character materials census / table
  void CharCensusName(uint32_t slot, const std::string &name);
} // namespace pdz::native::pt
namespace pdz::native::pt::lights
{
  struct Set;
  std::shared_ptr<const Set> ForDrawing(const uint8_t *base); // native_pt_lights_Fri04Dec.h
}
namespace pdz::native::pt
{
  void NoteViewMatrix(uint32_t record_sequence, const float m[16], uint32_t batch, std::shared_ptr<const lights::Set> lights);
  bool WholeLevelOn();      // native_pt_Wed02Dec.cpp (Thu 3 Dec, full path tracing)
  float WholeLevelMetres();
  bool FullOn();
  bool StaticLevelOn();
  uint32_t StaticRoomsPerFrame();
  bool CastersWanted(); // (Fri 4 Dec, part 4) the renderer is about to gather the level's shadow-only pieces
  bool GlassPanesWanted(); // (Wed 16 Dec, B5)
  void StaticLevelReset();
  void SetNoRooms(bool on); // (Fri 18 Dec night, item B)
  uint32_t StaticBatchesTaken();
  void SetNamedPartShown(uint32_t bit, bool shown); // (Sat 19 Dec night, A1)
  bool StaticFull();
  bool Recommended(const char *name); // (Sun 13 Dec, f24) one switch's share of pdz_pt_recommended
} // namespace pdz::native::pt
namespace pdz::shadow
{
  uint32_t RecordHead(); // shadow_record.cpp: the next draw record's number
  uint32_t RecordFrame(); // the swap counter
}

uint32_t PdzPtScanBatch(); // (below) the static level scene's batch of rooms marked in the frame being recorded
// (Thu 3 Dec, day) full path tracing: the view's world-to-view matrix of the light pre-pass that is about to be
// recorded (lab_dark_patches.cpp's hook on Rare's sun / ambient routine calls this), kept with the record counter.
void PdzPtNoteViewMatrix(const uint8_t *base, uint32_t matrix)
{
  if (!pdz::native::pt::FullOn() || matrix < 0x10000u)
  {
    return;
  }
  float m[16];
  for (int i = 0; i < 16; ++i)
  {
    uint32_t v;
    std::memcpy(&v, base + matrix + 4 * i, 4);
    v = _byteswap_ulong(v);
    std::memcpy(&m[i], &v, 4);
  }
  pdz::native::pt::NoteViewMatrix(pdz::shadow::RecordHead(), m, PdzPtScanBatch(), pdz::native::pt::lights::ForDrawing(base));
}

REX_EXTERN(__imp__sub_82710CC0);
REX_EXTERN(__imp__sub_826216D0);
REX_EXTERN(__imp__sub_82603AC0);
REX_EXTERN(__imp__sub_82622510);
REX_EXTERN(__imp__sub_82628888); // the per-view object visibility pass (skyline objects, below)

namespace
{
  constexpr uint32_t kFrameCounter = 0x82D6BFD8 + 136; // the game's frame counter (one per Swap; test_mp_setup.cpp)

  bool IsGuestPointer(uint32_t a) { return a >= 0x00010000u && a < 0xFFFF0000u; }

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    return _byteswap_ulong(*reinterpret_cast<const uint32_t *>(base + a));
  }

  uint32_t Frame(const uint8_t *base)
  {
    return Load32(base, kFrameCounter);
  }

  // Return addresses on the guest stack (back chain at +0, saved LR at -8 of the caller's frame).
  std::string Callers(const PPCContext &ctx, const uint8_t *base, int depth = 10)
  {
    std::string chain = fmt::format("{:08X}", uint32_t(ctx.lr));
    uint32_t sp = ctx.r1.u32;
    for (int i = 0; i < depth && IsGuestPointer(sp); ++i)
    {
      const uint32_t next = Load32(base, sp);
      if (!IsGuestPointer(next) || next <= sp || next - sp > 0x8000 || (next & 0xFFFF) == 0)
      {
        break;
      }
      chain += fmt::format(" < {:08X}", Load32(base, next - 8));
      sp = next;
    }
    return chain;
  }

  int g_seq = 0;
  uint32_t g_frame = 0;

  constexpr uint32_t kGlowCallReturn = 0x82621AE0;    // sub_826216D0's call of the glow pass (step 2)
  constexpr uint32_t kWaterLayer2Return = 0x82621B68; // its bucket call that draws the water's second layer (step 4)

  uint32_t Frame(const uint8_t *base); // below

  // pdz_transparency_test_alternate (testing): the fix on odd game frames only, so two consecutive captures with a
  // still camera show the fix's own change.
  bool FixOn(const uint8_t *base)
  {
    if (!REXCVAR_GET(pdz_game_fixes) || !REXCVAR_GET(pdz_fix_transparency_water))
    {
      return false;
    }
    return !REXCVAR_GET(pdz_transparency_test_alternate) || (Frame(base) & 1u);
  }

  struct HeldGlows
  {
    bool pending = false;
    uint64_t r[8] = {}; // r3..r10
  } g_held;
  uint64_t g_moved = 0, g_flushed = 0;

  void RunHeldGlows(PPCContext &ctx, uint8_t *base, const char *where)
  {
    if (!g_held.pending)
    {
      return;
    }
    g_held.pending = false;
    rex::CallFrame frame(ctx);
    frame.ctx.r1.u64 = (ctx.r1.u32 - 0x800) & ~0xFu; // a frame of its own below the caller's
    uint64_t *regs[8] = {&frame.ctx.r3.u64, &frame.ctx.r4.u64, &frame.ctx.r5.u64, &frame.ctx.r6.u64,
                         &frame.ctx.r7.u64, &frame.ctx.r8.u64, &frame.ctx.r9.u64, &frame.ctx.r10.u64};
    for (int i = 0; i < 8; ++i)
    {
      *regs[i] = g_held.r[i];
    }
    __imp__sub_82603AC0(frame.ctx, base);
    ++g_moved;
    if ((g_moved & (g_moved - 1)) == 0) // 1, 2, 4, 8, ...
    {
      REXLOG_INFO("pdz_fix_transparency_water: the glows drawn after the water's second layer ({}; {} frames so far, "
                  "{} by the end-of-stage flush)",
                  where, g_moved, g_flushed);
    }
  }

  uint32_t g_target = 0;       // one-shot frames from pdz::transwater::TraceFrame (pdz_trace_on_mark), 0: none
  uint32_t g_target_count = 1; // ... this many game frames from g_target
  uint32_t g_last_logged = 0;

  bool Tracing(const uint8_t *base)
  {
    const int32_t want = REXCVAR_GET(pdz_transparency_trace_frame);
    const uint32_t target = g_target ? g_target : want > 0 ? uint32_t(want) : 0;
    if (!target)
    {
      return false;
    }
    const uint32_t count = g_target ? g_target_count : 1u;
    const uint32_t f = Frame(base);
    if (g_frame == 0 && f >= target)
    {
      g_frame = f;
      g_seq = 0;
      g_last_logged = f;
      REXLOG_INFO("pdz_transwater: trace of frame {} begins ({} frame(s))", f, count);
    }
    if (g_target && g_frame && f >= g_frame + count)
    {
      REXLOG_INFO("pdz_transwater: trace of frame {} ends", g_frame + count - 1);
      g_target = 0; // one-shot done; the cvar's own frame stays traced once
      g_frame = 0;
      return false;
    }
    const bool on = g_frame != 0 && f >= g_frame && f < g_frame + count;
    if (on && f != g_last_logged)
    {
      g_last_logged = f;
      REXLOG_INFO("pdz_transwater: trace of frame {} begins (frame {} of {})", f, f - g_frame + 1, count);
    }
    return on;
  }
} // namespace

// Water reflection visibility (Mon 16 Nov; pdz_fix_reflection_visibility, OFF by default since 1.0.1). Rare's reflection pass
// sub_82621BE8 draws the scene again with a mirrored camera, but runs no visibility query of its own: the mesh drawer
// below skips every world part whose bit is clear in the MAIN camera's per-frame bit array (pointer at 82E22568, set
// by sub_82714FF8). A tall building that has left the screen therefore vanishes from the water's reflection. While
// the pass's "in reflection" byte (82E3C69F) is set, the drawer reads a private all-ones array instead: every world
// part counts as visible in the reflection. Only the pointer is swapped (and put back); Rare's array is not written.
// Mon 23 Nov (1.0.1): off by default. With it on, Datacore showed the above-water sky (clouds, sunshine) through its
// windows deep under water: the level's water reflection pass then also draws the world parts of the other side of
// the water line, the outdoor sky among them. Off, the sky is Rare's. The default is set here, not in a settings
// template: a player who updates keeps the settings file they have.
REXCVAR_DEFINE_BOOL(pdz_pt_scene_per_load_Fri18Dec, true, "Render",
                    "PDZ path tracing (Fri 18 Dec night): the traced scene and its caches begin again at every level load, and a level's first "
                    "frames take every room of it. Before, a level whose data lay where the last one's had was added to the last one's scene "
                    "(the Arena after the Bridge: black characters, green light)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_lone_parts_Sat05Dec, true, "Render",
                    "Full path tracing: the level's draws that have no room of their own (Rare's caller decides whether they are "
                    "drawn) join the traced level scene the first time they are drawn, instead of being in it only while on screen");
REXCVAR_DEFINE_STRING(pdz_test_pt_skip_rooms_Sun13Dec, "", "Testing",
                      "TESTING TOOL (Sun 13 Dec): room bits (numbers, spaces between) the static level scene does not take (they stay "
                      "in the per-frame scene); with pdz_test_pt_rescan_Sun13Dec")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
static bool PtTestSkipRoom(uint32_t bit);
REXCVAR_DEFINE_INT32(pdz_test_pt_scan_modes_Sun13Dec, 0, "Testing",
                     "TESTING TOOL (Sun 13 Dec): the renderer modes whose drawer calls the traced scene's room marks and added rooms "
                     "apply to, as bits (1 << mode); 0 = all (0, 1, 7, 8)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, pdz_pt_animated_refit_Tue15Dec); // (Tue 15 Dec, item 7: native_fx_rt_Tue01Dec.cpp)
REXCVAR_DECLARE(bool, pdz_pt_named_parts_keep_Sat19Dec); // (Sat 19 Dec night, A1: native_fx_rt_Tue01Dec.cpp)
REXCVAR_DEFINE_INT32(pdz_test_pt_rescan_Sun13Dec, 0, "Testing",
                     "TESTING TOOL (Sun 13 Dec): each new value gathers the static level scene again from nothing (as a level start "
                     "does)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_room_log_Sun13Dec, false, "Debug",
                    "Full path tracing (Sun 13 Dec, testing, read only): every 2 s, Rare's rooms within 12 m of the eye: their visibility "
                    "bit, whether Rare draws them this frame, whether the traced scene adds them, their box and their first 96 bytes");
// (Sun 13 Dec, the walkway puzzle) Rare's drawer was answered "visible" for an added room wherever the room's bit was
// tested, also where the tracer's mark hooks had NOT marked the draws capture-only (a test inside a block that already
// carries marks, a block without an end after it, a drawer call inside the level's call). Those draws were then drawn
// for real and kept as the enclosing room's. With the switch the answer is given only where the same test's draws are
// marked capture-only; everywhere else Rare's own answer stands.
// (Fri 18 Dec, item 5: hidden objects leave the traced scene) Rare's level model has a table of NAMED PARTS ([model + 48]: name,
// visibility bit). The first ones are the rooms of the walk's list (bits 0 .. rooms - 1: Rare's portal walk sets and clears them every
// frame, by what the camera can see). The others (a multiplayer map's _PART_lockoff blocks, wall props, window panes, a wall a script
// blows away) are the GAME'S OWN SWITCHES: Rare shows or hides one by name (sub_82414968 > sub_8270CA18 sets or clears its bit in the
// same array the drawer reads), and nothing else writes that bit. The kept scene took every part the drawer's list holds, also the
// ones whose bit was clear ("a room Rare does not draw now"): Urban's stone blocks of the small layout stood in the traced scene of
// the large one and cast shadows (the owner, marks 98 to 100).
REXCVAR_DEFINE_BOOL(pdz_pt_hidden_parts_Fri18Dec, false /* (Fri 18 Dec day: OFF until item D1 names the 6 Mansion parts; y16 had it ON) */, "Render",
                    "Full path tracing: a named part of the level that is no room of Rare's walk (a multiplayer layout's blocks, a wall "
                    "prop, a pane, a wall a script removes) joins the kept scene only while Rare shows it; one Rare has hidden is never "
                    "added. Off = every part of the level's list is taken, shown or not (before: hidden blocks cast shadows)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hidden_parts_leave_Fri18Dec, false, "Render",
                    "Full path tracing, with pdz_pt_hidden_parts_Fri18Dec: a named part the kept scene already holds leaves it when Rare "
                    "hides it later (a wall blown away, a barrier a script opens): the kept scene is gathered again without it (about "
                    "2 s; at most once in 5 s; a part hidden three times stays in the per-frame scene). Off = it stays, as before; the "
                    "log names it (pdz_pt_hidden_parts)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Thu 31 Dec 2026) The first switch above, on the named levels only (level_only_Wed30Dec.h BrokenPartsLevel: the list's levels).
// Shown by the owner by hand and by his log: a smashed pane inside a room's block leaves the traced scene at once (its own tag,
// PtNamedShown: nothing is gathered). Every other level and multiplayer: the two switches alone decide, as before.
// (Thu 31 Dec, the stutter fix) The second switch (a kept part Rare hides later: the whole kept scene is gathered again, one frame
// of 76 to 98 ms) counted as on with it on all four levels. On Rooftops (bits 230, 234, 235) and Subway (503 to 507) such parts
// blink all the time: a slow frame every 5 s (the owner's log). It now counts as on through this rule on River (6) only; the glass
// does not need it. On 2, 3 and 5 a blinking part that is once in the kept scene stays there, as on every build before.
REXCVAR_DEFINE_BOOL(pdz_pt_broken_parts_levels_Thu31Dec, true, "Render",
                    "Full path tracing, on the levels of pdz_pt_broken_parts_level_list_Thu31Dec: pdz_pt_hidden_parts_Fri18Dec counts "
                    "as on there (a smashed pane leaves the traced scene at once; nothing is gathered again for it). On River (6) "
                    "alone pdz_pt_hidden_parts_leave_Fri18Dec counts as on too. Off = the two switches alone decide, as on every "
                    "other level")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_pt_broken_parts_level_list_Thu31Dec, "2,3,5,6", "Render",
                      "Full path tracing, with pdz_pt_broken_parts_levels_Thu31Dec: the campaign levels it acts on, as numbers with commas "
                      "(2 Subway, 3 Rooftops, 5 Laboratory, 6 River). Take a number out to leave that level as before. 1 (Nightclub), "
                      "4 (Mansion) and 8 (Trinity Escape) are never taken, whatever the text says. The gathering again of "
                      "pdz_pt_hidden_parts_leave_Fri18Dec comes with it on River (6) only, and only while 6 is in the list")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace
{
  // the list's text, read when it changes (once a frame's scan asks; never per draw)
  inline void BrokenPartsList_Thu31Dec()
  {
    static std::string s_text = "2,3,5,6";
    const std::string text = REXCVAR_GET(pdz_pt_broken_parts_level_list_Thu31Dec);
    if (text == s_text)
    {
      return;
    }
    s_text = text;
    unsigned mask = 0, value = 0;
    bool digits = false;
    for (size_t i = 0; i <= text.size(); ++i)
    {
      const char c = i < text.size() ? text[i] : ',';
      if (c >= '0' && c <= '9')
      {
        value = value < 100 ? value * 10 + unsigned(c - '0') : 100;
        digits = true;
      }
      else
      {
        if (digits && value <= 13 && value != 1 && value != 4 && value != 8)
        {
          mask |= 1u << value;
        }
        value = 0;
        digits = false;
      }
    }
    pdz::level_only::g_broken_parts_levels.store(mask, std::memory_order_relaxed);
    REXLOG_INFO("pdz_pt_broken_parts: the level list is now \"{}\" (bits {:04X}; 1, 4 and 8 are never taken)", text, mask);
  }
  inline bool BrokenPartsHere_Thu31Dec() { return REXCVAR_GET(pdz_pt_broken_parts_levels_Thu31Dec) && pdz::level_only::BrokenPartsLevel(pdz::level_only::CampaignLevel()); }
  inline bool HiddenParts() { return REXCVAR_GET(pdz_pt_hidden_parts_Fri18Dec) || BrokenPartsHere_Thu31Dec(); }
  // (Thu 31 Dec, the stutter fix) through today's rule on River (6) only; the switch itself, on by hand, acts everywhere as before
  inline bool HiddenPartsLeave()
  {
    return REXCVAR_GET(pdz_pt_hidden_parts_leave_Fri18Dec) || (pdz::level_only::CampaignLevel() == 6 && BrokenPartsHere_Thu31Dec());
  }
  // (Thu 31 Dec, the stutter fix) how often Rare hid a named part in its own batch's frame, on this level load. Such a part goes
  // back to "not met" and is met again when Rare shows it: one that Rare hides in every batch's frame would go round for ever, a
  // batch each time. After three tries it is given up (state 3: the per-frame scene has it while Rare draws it)
  inline uint32_t HiddenBatchTries_Thu31Dec(uint32_t rooms, uint32_t list, uint32_t count, uint32_t loads, uint32_t bit)
  {
    static uint32_t s_key[4] = {};
    static std::unordered_map<uint32_t, uint8_t> s_tries;
    if (s_key[0] != rooms || s_key[1] != list || s_key[2] != count || s_key[3] != loads)
    {
      s_key[0] = rooms;
      s_key[1] = list;
      s_key[2] = count;
      s_key[3] = loads;
      s_tries.clear();
    }
    uint8_t &n = s_tries[bit];
    n = n < 250 ? uint8_t(n + 1) : n;
    return n;
  }
} // namespace
REXCVAR_DEFINE_BOOL(pdz_pt_static_key_Sun13Dec, false, "Render",
                    "Full path tracing: a room the traced scene adds is answered 'visible' in Rare's drawer only where its "
                    "draws are marked for the traced scene alone; a piece Rare shows only from certain rooms stays Rare's own "
                    "choice (the walkway blocker of Trinity Escape)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_nested_rare_Sun13Dec, false, "Render",
                    "Full path tracing: a visibility test that Rare's level list holds INSIDE another room's block is always "
                    "answered by Rare alone, also where that block carries no marks of the traced scene (the static level off, or "
                    "a frame before the block's room was taken). Before, such a test was answered 'visible' for a room the traced "
                    "scene added: pieces Rare shows only when both rooms are in view stood in the traced scene (the black doorway "
                    "at Trinity Escape mark 340: room 2's pieces in front of the door)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_subway_moon_casters_Wed30Dec, false, "Render",
                    "OFF BY DEFAULT (the owner, Wed 30 Dec 22:06: with it on, whole pieces of the warehouse popped into view as he turned after "
                    "the explosion, marks 43 to 46; off, they do not. The moonlight patch is a known issue of 2.0). "
                    "Full path tracing, SUBWAY ONLY (Wed 30 Dec, the owner's marks 35 to 40: the moonlight patch on the floor of the "
                    "warehouse pit changes shape as the view turns): on Subway the two rules pdz_pt_nested_rare_Sun13Dec and "
                    "pdz_pt_static_key_Sun13Dec do not act. They leave a piece Rare shows only from certain rooms to Rare's own choice, so "
                    "it is in the traced scene only in the frames he draws it: a piece of the roof over the pit (6.3 m above the eye) came "
                    "and went with the view, and its moon shadow with it. Without them it stays (turning test: 0 sun shadow changes "
                    "against 3, 9 changed surfaces against 24). The rules were made for Trinity Escape (the walkway blocker, the black "
                    "doorway of mark 340) and act on every other level as before. Read through the level; best from its start. Off (the default) = the two rules act on Subway as on every level")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_test_pt_force_rule_Sun13Dec, 1, "Testing",
                     "TESTING TOOL (Sun 13 Dec), with pdz_pt_static_key_Sun13Dec: 1 = a test inside a marked block for another "
                     "room's bit is Rare's own (its draws: the per-frame scene, never the static one); 2 = it is answered and "
                     "marked capture-only with its own room's marks")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_force_log_Sun13Dec, 0, "Debug",
                     "Full path tracing (Sun 13 Dec, testing, read only): each new value writes the structure of the level's "
                     "drawer list once (blocks, parts, conditions; nested ones) and, for the next 12 drawer calls of the level, "
                     "every test answered 'visible' for an added room and whether its draws were marked capture-only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fix_reflection_visibility, true, "Render",
                    "Water reflections: the reflection pass draws every world part, not only the parts the main "
                    "camera sees, so tall buildings stay in the reflection when they leave the screen or you look "
                    "down. Thu 26 Nov: on by default, on the levels of pdz_fix_reflection_visibility_levels only (never "
                    "Datacore or the Trinity levels, where the game switches sky at the water line: there the outdoor "
                    "sky showed through Datacore's underwater windows). Off: as on the Xbox 360")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fix_reflection_rects_all, true, "Render",
                    "Thu 26 Nov: with pdz_fix_reflection_visibility acting, the reflection's draws also run without the "
                    "main view's per-room screen rectangles (a room the main view did not frame has none and would be "
                    "cut by the last rectangle set; a framed one would be cut to where it sits on the main screen)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_fix_reflection_visibility_levels,
                      "nightclub,subway,rooftops,mansion,laboratory,river,jungle,temple,outpost,bridge,arena,multiplayer",
                      "Render",
                      "Thu 26 Nov: the levels where pdz_fix_reflection_visibility acts (names as pdz_sp_60_levels takes "
                      "them; 'multiplayer' = every multiplayer map). Datacore and both Trinity levels never: the game "
                      "switches sky and lighting at their water line, and on them the reflection stays exactly the "
                      "game's (the newer pdz_fix_reflection_own_view / _rects stay off there too)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Skyline visibility (Mon 16 Nov, release candidate; pdz_fix_skyline_visibility, OFF by default since the hand test of
// that evening: with it active the Nightclub skyline was still flat head-on, and the effect was then found to be the
// level's fog, which is never changed. The code stays for a later look; nothing here runs while the switch is off). On the Nightclub
// harbour a block of far buildings across the water shows only as the flat grey backdrop from some spots and as the
// detailed lit towers from others. Read in the code: the world is split into rooms; the mesh drawer below skips every
// room whose bit is clear in the frame's bit array (the same array the reflection fix above replaces), and the object
// pass sub_82628888 hides the objects of every room whose bit is clear in the view's visible-room bitfield. Nothing
// else was found that swaps far geometry (no distance or angle test in these paths). INFERRED, not seen in a run: the
// towers' room is missing from the visible set at those spots.
// The fix, on the levels of pdz_fix_skyline_levels only ("nightclub"): in the main scene passes (renderer modes 0, 1,
// 7 and 8 at 82E22554; not the shadow passes) the drawer reads the all-ones array, so every room's static geometry is
// submitted, and the per-room screen rectangles are not applied for that call (82E2254C = 0: a room that Rare did not
// mark visible has no rectangle of its own and would be cut by the last one set). Hidden rooms end up behind the
// walls in the depth buffer. Cost: all of the level's static geometry is submitted in each main pass, every frame,
// instead of the visible rooms only. Rare's arrays are not written; the pointer and the flag are put back.
// pdz_fix_skyline_objects (off; to try by hand if the towers turn out to be objects): the object pass runs with every
// room marked visible (the view's bitfield is filled for the call and restored), so each object is only tested
// against the view frustum.
REXCVAR_DEFINE_BOOL(pdz_fix_skyline_visibility, false, "Render",
                    "Far skyline: on the levels of pdz_fix_skyline_levels the main picture draws every part of the "
                    "level, not only the rooms the game marks visible, so far buildings no longer drop out and leave "
                    "the flat backdrop. Costs draw time on those levels. Off by default (hand test, Mon 16 Nov: it did not "
                    "change the Nightclub skyline, which is a fog effect and is left as the game draws it). Off: as on "
                    "the Xbox 360")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pdz_fix_skyline_levels, "nightclub", "Render",
                      "The single player levels pdz_fix_skyline_visibility acts on (names as pdz_sp_60_levels takes "
                      "them, separated by commas). Empty: none")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_fix_skyline_objects, false, "Render",
                    "With pdz_fix_skyline_visibility, on the same levels: objects in rooms the game marks hidden are "
                    "drawn too when they are inside the view (props and other objects, not only the level's own "
                    "geometry). Costs more. Off by default: untested")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pdz::pace
{
  std::string SpLevelName(const uint8_t *base, std::string *raw); // render/game_pace.cpp
}
namespace pdz::reflview
{
  int Mode(const uint8_t *base); // Thu 26 Nov: below (1 water-line level, 2 the all-ones fix listed, 3 neither)
  uint32_t OwnSet(); // reflection_own_view_Wed25Nov.cpp: the reflection's own visible-room bits, or 0 (Rare's)
  bool NoRects();    // round 2: draw the reflection without the main view's per-room rectangles
}

namespace
{
  constexpr uint32_t kInReflection = 0x82E3C69F;  // byte, raised by sub_82621BE8 around its scene draw
  constexpr uint32_t kVisibleBits = 0x82E22568;   // pointer to the frame's world-part visibility bits
  constexpr uint32_t kUseRects = 0x82E2254C;      // word: the drawer applies the per-room screen rectangles
  constexpr uint32_t kRenderMode = 0x82E22554;    // word: the scene pass's mode (2 shadow casters, 3 reflection)
  constexpr uint32_t kAllVisibleSize = 0x10000;   // 64 KB of ones: part ids up to 524287
  uint32_t g_all_visible = 0;

  std::atomic<bool> g_skyline_level{false};
  std::atomic<uint32_t> g_skyline_checked{~0u}; // the game frame of the last level check
  std::atomic<bool> g_skyline_logged{false};

  // Is the level being played on pdz_fix_skyline_levels? Asked again every 64 game frames (both threads call this).
  bool SkylineLevel(const uint8_t *base)
  {
    const uint32_t frame = Frame(base);
    const uint32_t last = g_skyline_checked.load(std::memory_order_relaxed);
    if (last == ~0u || frame - last >= 64u)
    {
      g_skyline_checked.store(frame, std::memory_order_relaxed);
      bool on = false;
      const std::string list = REXCVAR_GET(pdz_fix_skyline_levels);
      const std::string level = list.empty() ? std::string() : pdz::pace::SpLevelName(base, nullptr);
      for (size_t at = 0; !level.empty() && at <= list.size();)
      {
        size_t end = list.find_first_of(", ;", at);
        if (end == std::string::npos)
        {
          end = list.size();
        }
        if (end > at && list.compare(at, end - at, level) == 0)
        {
          on = true;
          break;
        }
        at = end + 1;
      }
      if (g_skyline_level.exchange(on, std::memory_order_relaxed) != on)
      {
        REXLOG_INFO("pdz_fix_skyline_visibility: this level is {} pdz_fix_skyline_levels ('{}')", on ? "on" : "not on",
                    level);
      }
    }
    return g_skyline_level.load(std::memory_order_relaxed);
  }

  // Thu 26 Nov: where the reflection fixes act. Rare's water-line levels (the game object [82D6BFD8] +0x19 = 0, 7 or 8
  // and +0x28 (game type) not 2: Datacore, Trinity 1 and 2; counter_op_view.cpp's EnvWaterLevel) keep the game's
  // reflection; elsewhere pdz_fix_reflection_visibility_levels decides the all-ones fix. Asked again every 64 frames.
  std::atomic<uint32_t> g_refl_checked{~0u};
  std::atomic<int> g_refl_mode{0}; // 0 not decided, 1 water-line level (the game's), 2 listed (all-ones), 3 neither
  int ReflectionMode(const uint8_t *base)
  {
    const uint32_t frame = Frame(base);
    const uint32_t last = g_refl_checked.load(std::memory_order_relaxed);
    if (last != ~0u && frame - last < 64u && g_refl_mode.load(std::memory_order_relaxed) != 0)
    {
      return g_refl_mode.load(std::memory_order_relaxed);
    }
    g_refl_checked.store(frame, std::memory_order_relaxed);
    const uint32_t game = Load32(base, 0x82D6BFD8);
    int mode = 3;
    std::string raw;
    const std::string name = pdz::pace::SpLevelName(base, &raw);
    std::string lraw = raw;
    for (char &c : lraw)
    {
      c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    // The game type (+0x28): 0 single player, 1 co-op, 2 multiplayer, 3 Counter-Op. Rare's water-line test excludes 2.
    const uint32_t type = IsGuestPointer(game) ? Load32(base, game + 0x28) : 0u;
    const bool multi = type == 2;
    if (IsGuestPointer(game) && !multi)
    {
      const int level = int(int8_t(base[game + 0x19]));
      if (level == 0 || level == 7 || level == 8)
      {
        mode = 1;
      }
    }
    if (mode == 3)
    {
      const std::string list = REXCVAR_GET(pdz_fix_reflection_visibility_levels);
      for (size_t at = 0; at <= list.size();)
      {
        size_t end = list.find_first_of(", ;", at);
        if (end == std::string::npos)
        {
          end = list.size();
        }
        const std::string item = list.substr(at, end - at);
        if (!item.empty() && ((item == "multiplayer" && multi) || (!name.empty() && item == name) ||
                              (!lraw.empty() && lraw.find(item) != std::string::npos)))
        {
          mode = 2;
          break;
        }
        at = end + 1;
      }
    }
    if (g_refl_mode.exchange(mode, std::memory_order_relaxed) != mode)
    {
      REXLOG_INFO("pdz_fix_reflection_visibility: level '{}' ('{}', game type {}): {}", name, raw, type,
                  mode == 1   ? "a water-line level: the reflection stays the game's (no reflection fix here)"
                  : mode == 2 ? "on pdz_fix_reflection_visibility_levels: the reflection draws every world part (switch on)"
                              : "not on the list: pdz_fix_reflection_own_view / _rects as set");
    }
    return mode;
  }

  // (Thu 3 Dec, full path tracing) The traced scene's reach: with pdz_pt_full_whole_level_Thu03Dec the main scene
  // passes draw Rare's visible rooms plus every room whose box is within the set distance of the eye, from a private
  // bit array (Rare's own is never written), built once a frame. Rooms outside the picture cost no pixels; the
  // renderer's scene capture takes their triangles. Off (the default): nothing here runs.
  uint32_t g_pt_bits = 0;
  uint32_t g_pt_bits_frame = 0xFFFFFFFFu, g_pt_bits_from = 0;
  bool g_pt_bits_ok = false;
  uint32_t g_pt_added = 0, g_pt_rooms = 0;
  // the added rooms' bits, and Rare's rectangle records for them while a drawer call has ours in (20 bytes each)
  std::vector<uint32_t> g_pt_added_bits;
  std::vector<uint8_t> g_pt_saved_rects;
  uint32_t g_pt_rects_at = 0;
  uint32_t g_pt_bits_at = 0;
  std::atomic<bool> g_pt_logged{false};
  // (Thu 3 Dec, day) the bits added to Rare's set for the current drawer call: the rooms round the camera (the
  // per-frame scene) or the rooms the static level scene is taking this frame that Rare does not draw
  std::vector<uint32_t> g_pt_call_bits;
  // The static level scene's walk through the level's room list: a few rooms a frame are marked for the renderer to
  // keep (kTagScan), every room exactly once; afterwards every room's draws carry kTagRoom so the per-frame scene
  // leaves them out. A level is known by its room list; a level start (PdzPtLevelReset) starts the walk again.
  //
  // (Fri 4 Dec, part 4) EVERY room of the level comes in, also the ones Rare has not drawn yet: a wall or a ceiling that
  // is not in the traced scene lets the sun and the sky into rooms that are shut (Rare's painted mask used to hide that).
  // A room Rare does not draw that lies in front of the camera far off waits until the camera looks elsewhere or Rare
  // draws it: some of its pieces are drawn later, outside the drawer, and would show against the sky for a frame.
  void PtScanRooms(const uint8_t *base, uint32_t rooms, uint32_t list, uint32_t count, std::vector<uint8_t> &state, std::vector<uint32_t> &pending, uint32_t &met, bool all)
  {
    const uint32_t view = Load32(base, 0x82D69048u);
    if (!IsGuestPointer(view))
    {
      return;
    }
    auto loadf = [&](uint32_t a) {
      const uint32_t v = Load32(base, a);
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    };
    const float eye[3] = {loadf(view + 948), loadf(view + 952), loadf(view + 956)};
    float fwd[3] = {loadf(view + 972) - eye[0], loadf(view + 976) - eye[1], loadf(view + 980) - eye[2]};
    const float fl = std::sqrt(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
    if (!std::isfinite(fl) || fl < 1e-3f)
    {
      return;
    }
    for (uint32_t i = 1; i < count && pending.size() < pdz::native::pt::StaticRoomsPerFrame(); ++i) // (room 0 is a box round the whole level)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      const uint32_t b = IsGuestPointer(room) ? Load32(base, room + 76) : 0xFFFFFFFFu;
      if (b >= state.size() || state[b] != 0)
      {
        continue;
      }
      float r2 = 0.0f, dc = 0.0f, dist2 = 0.0f, d2 = 0.0f;
      for (int a = 0; a < 3; ++a)
      {
        const float mn = loadf(room + 4 + 4 * a), mx = loadf(room + 16 + 4 * a), c = 0.5f * (mn + mx) - eye[a];
        const float d = eye[a] < mn ? mn - eye[a] : eye[a] > mx ? eye[a] - mx : 0.0f;
        r2 += 0.25f * (mx - mn) * (mx - mn);
        dc += c * fwd[a] / fl;
        dist2 += c * c;
        d2 += d * d;
      }
      const float dist = std::sqrt(dist2), rad = std::sqrt(r2);
      const bool ahead = dist > rad && dc > 0.0f &&
                         std::acos(std::clamp(dc / dist, -1.0f, 1.0f)) - std::asin(std::min(1.0f, rad / dist)) < 1.25f;
      if (all || !ahead || d2 < 2000.0f * 2000.0f)
      {
        state[b] = 1;
        pending.push_back(b);
        ++met;
      }
    }
  }
  struct PtScan
  {
    uint32_t rooms = 0, list = 0, count = 0; // the level's key (its room list)
    uint32_t frame = 0xFFFFFFFFu;            // the swap frame last seen
    uint32_t batch_id = 0;                   // the current batch's number (1..)
    std::vector<uint32_t> batch;             // the parts marked now (until the renderer has them)
    std::vector<uint32_t> pending;           // parts met this frame, the next batch
    std::vector<uint8_t> state;              // by part bit: 0 not met, 1 pending or in the batch, 2 in the scene, 3 refused
    uint32_t met = 0, taken = 0;
    uint32_t log_at = 0;
    std::unordered_map<uint32_t, uint32_t> lone; // (Sat 5 Dec) the drawer's unconditional draws of the level -> a part bit of their own
    std::unordered_set<uint32_t> lone_drawn;     // the ones of the current batch drawn in its frame (only those are taken)
    // (Fri 18 Dec, item 5: pdz_pt_hidden_parts_Fri18Dec)
    uint32_t room_bits = 0;                      // the walk's rooms have bits below this; named parts above are the game's switches
    std::unordered_set<uint32_t> hidden_batch;   // switch parts of the current batch Rare had hidden in its frame (not taken)
    std::unordered_set<uint32_t> hidden_now;     // switch parts met while Rare hides them (for the log)
    std::vector<uint32_t> switch_kept;           // switch parts the kept scene holds
    uint32_t hidden_said = 0xFFFFFFFFu;
    bool no_rooms = false;                       // (Fri 18 Dec night, item B) a level without a room list (the Arena): its parts are met as they are drawn
    uint32_t loads = 0, began = 0;               // (Fri 18 Dec night, item B) the level load it belongs to; the swap frame it began in
  };
  PtScan g_scan;
  thread_local uint32_t g_pt_rare_bits = 0; // (Fri 18 Dec, item 5) Rare's own visibility array for this drawer call
  // (Fri 18 Dec, item 5) a named part that is no room of the walk's list: its bit is the game's own switch
  bool PtSwitchPart(uint32_t bit) { return bit >= g_scan.room_bits && (g_scan.room_bits != 0 || g_scan.no_rooms) && bit < 0x40000u && HiddenParts(); }
  bool PtRareShows(const uint8_t *base, uint32_t bits, uint32_t bit)
  {
    return !IsGuestPointer(bits) || (base[bits + (bit >> 3)] & base[0x82D341B8u + (bit & 7)]) != 0;
  }
  std::atomic<bool> g_scan_reset{false};
  // (Fri 18 Dec night, item B: pdz_pt_scene_per_load_Fri18Dec) the number of level loads Rare has begun. The Arena, reached from the
  // Bridge, had its room list at the same address with the same count: the walk took it for the level it knew, and the Arena was
  // traced inside the Bridge. A load is a new level whatever its addresses are.
  std::atomic<uint32_t> g_level_loads{0};
  thread_local bool g_pt_call_scan = false; // this drawer call marks the world parts' draws
  // the level's room list as it is now is the one kept in g_scan
  bool PtScanIsNow(const uint8_t *base)
  {
    const uint32_t tables = Load32(base, 0x82D6BFD8u + 12);
    const uint32_t level = IsGuestPointer(tables) ? Load32(base, tables + 16) : 0;
    const uint32_t rooms = IsGuestPointer(level) ? Load32(base, level + 4) : 0;
    if (!IsGuestPointer(rooms) || rooms != g_scan.rooms)
    {
      return false;
    }
    const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
    return Load32(base, rooms + 64) == g_scan.list && count == g_scan.count;
  }
  void PtNamedReset();
  void PtNamedShown(const uint8_t *base, uint32_t bits);
  bool PtScanStep(uint8_t *base, uint32_t bits)
  {
    constexpr uint32_t kGameW = 0x82D6BFD8, kParts = 0x80000;
    const uint32_t tables = Load32(base, kGameW + 12);
    const uint32_t level = IsGuestPointer(tables) ? Load32(base, tables + 16) : 0;
    uint32_t rooms = IsGuestPointer(level) ? Load32(base, level + 4) : 0;
    if (!IsGuestPointer(level) || !IsGuestPointer(bits))
    {
      return false;
    }
    uint32_t count = IsGuestPointer(rooms) ? (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69] : 0;
    uint32_t list = IsGuestPointer(rooms) ? Load32(base, rooms + 64) : 0;
    const bool no_rooms = !IsGuestPointer(list) || count == 0;
    if (count > 4096 || (no_rooms && !REXCVAR_GET(pdz_pt_scene_per_load_Fri18Dec)))
    {
      return false;
    }
    if (no_rooms)
    {
      rooms = level; // (the level's key; nothing to walk: its parts join as the drawer meets them)
      list = count = 0;
    }
    PtScan &s = g_scan;
    bool reset = g_scan_reset.exchange(false, std::memory_order_relaxed);
    {
      static int32_t s_rescan = 0;
      const int32_t want = REXCVAR_GET(pdz_test_pt_rescan_Sun13Dec);
      if (want != s_rescan)
      {
        s_rescan = want;
        reset = true;
      }
      // (Tue 15 Dec, item 7) the wind-moved pieces leave the kept scene (or come back into it) only when it is gathered
      // again: the switch's change does that by itself. Nothing of the game's is touched: the walk's own state starts over
      // (Thu 31 Dec) the level's id becomes known, or changes, after the scan has begun: the kept scene is gathered once more
      // with the level's own rule for named parts (pdz_pt_broken_parts_levels_Thu31Dec). No other level's rule changes, so
      // nothing is gathered again there
      BrokenPartsList_Thu31Dec();
      static bool s_broken_here = false;
      const bool broken_here = BrokenPartsHere_Thu31Dec();
      if (broken_here != s_broken_here)
      {
        s_broken_here = broken_here;
        reset = true;
      }
      static bool s_refit = false;
      const bool refit = REXCVAR_GET(pdz_pt_animated_refit_Tue15Dec);
      if (refit != s_refit)
      {
        s_refit = refit;
        reset = true;
      }
    }
    const uint32_t loads = REXCVAR_GET(pdz_pt_scene_per_load_Fri18Dec) ? g_level_loads.load(std::memory_order_acquire) : s.loads;
    if (s.rooms != rooms || s.list != list || s.count != count || reset || s.loads != loads || s.state.size() != kParts)
    {
      PtNamedReset();
      const bool same_place = s.rooms == rooms && s.list == list && s.count == count && s.loads != loads && s.state.size() == kParts;
      s = PtScan{};
      s.loads = loads;
      s.began = pdz::shadow::RecordFrame();
      if (same_place)
      {
        REXLOG_INFO("pdz_pt_scene_per_load: a new level at the last one's addresses: without this rule it would be added to the last one's scene");
      }
      s.rooms = rooms;
      s.list = list;
      s.count = count;
      s.no_rooms = no_rooms;
      pdz::native::pt::SetNoRooms(no_rooms);
      s.state.assign(kParts, 0);
      for (uint32_t i = 0; i < count; ++i)
      {
        const uint32_t room = Load32(base, list + 4 * i);
        if (IsGuestPointer(room) && Load32(base, room + 76) < 0x40000u)
        {
          s.room_bits = std::max(s.room_bits, Load32(base, room + 76) + 1u);
        }
      }
      pdz::native::pt::StaticLevelReset();
      REXLOG_INFO("pdz_pt_full: static level scene: a level ({} rooms): its world parts are taken as the drawer meets them, "
                  "{} a frame",
                  count, pdz::native::pt::StaticRoomsPerFrame());
    }
    const uint32_t frame = pdz::shadow::RecordFrame();
    if (frame != s.frame)
    {
      s.frame = frame;
      PtNamedShown(base, bits);
      if (!s.batch.empty() && pdz::native::pt::StaticBatchesTaken() >= s.batch_id)
      {
        for (const uint32_t b : s.batch)
        {
          // (an unconditional draw Rare left out in the batch's frame was not captured: met again, it tries again)
          // (Fri 18 Dec, item 5) a switch part Rare had hidden in the batch's frame was not captured either
          const bool hid = s.hidden_batch.count(b) != 0;
          s.state[b] = (b >= 0x40000u && !s.lone_drawn.count(b)) || hid ? 0 : 2;
          // (Thu 31 Dec, the stutter fix) hidden in its batch's frame for the third time: given up, never a batch again
          if (hid && HiddenBatchTries_Thu31Dec(rooms, list, count, s.loads, b) >= 3)
          {
            s.state[b] = 3;
            static uint32_t s_lines = 0;
            if (s_lines++ < 32)
            {
              REXLOG_INFO("pdz_pt_hidden_parts: named part {} was hidden by Rare in its own batch's frame three times: it stays in the "
                          "per-frame scene from now on (no more batches for it)", b);
            }
          }
          if (s.state[b] == 2 && b >= s.room_bits && b < 0x40000u)
          {
            s.switch_kept.push_back(b);
          }
        }
        s.taken += uint32_t(s.batch.size());
        s.batch.clear();
      }
      if (pdz::native::pt::StaticFull())
      {
        // (the renderer has no room left: what is not in stays in the per-frame scene)
        for (const uint32_t b : s.batch)
        {
          s.state[b] = 3;
        }
        for (const uint32_t b : s.pending)
        {
          s.state[b] = 3;
        }
        s.batch.clear();
        s.pending.clear();
      }
      else if (s.batch.empty() && s.pending.size() < pdz::native::pt::StaticRoomsPerFrame())
      {
        // (Fri 18 Dec night, item B) in a level's first frames (Rare's fade from black) every room is taken, the far ones in front of
        // the camera too: the first picture's rays meet the whole level
        PtScanRooms(base, rooms, list, count, s.state, s.pending, s.met, REXCVAR_GET(pdz_pt_scene_per_load_Fri18Dec) && frame - s.began < 60u);
      }
      if (s.batch.empty() && !s.pending.empty() && !pdz::native::pt::StaticFull())
      {
        s.batch.swap(s.pending);
        s.pending.clear();
        s.lone_drawn.clear();
        s.hidden_batch.clear();
        ++s.batch_id;
      }
      // (Fri 18 Dec, item 5) the kept scene's switch parts against Rare's bits now
      if (HiddenParts() && (s.room_bits != 0 || s.no_rooms))
      {
        static uint32_t s_key[3] = {};
        static std::unordered_map<uint32_t, uint8_t> s_left;  // by bit: how often it left (this level)
        static std::unordered_set<uint32_t> s_said;
        static auto s_last = std::chrono::steady_clock::time_point{};
        if (s_key[0] != rooms || s_key[1] != list || s_key[2] != count)
        {
          s_key[0] = rooms;
          s_key[1] = list;
          s_key[2] = count;
          s_left.clear();
          s_said.clear();
        }
        uint32_t gone = 0, first = 0;
        for (const uint32_t b : s.switch_kept)
        {
          if (s.state[b] == 2 && !PtRareShows(base, bits, b))
          {
            first = gone++ ? first : b;
          }
        }
        if (gone)
        {
          const bool leave = HiddenPartsLeave();
          const auto now_t = std::chrono::steady_clock::now();
          if (leave && now_t - s_last > std::chrono::seconds(5))
          {
            s_last = now_t;
            uint32_t per_frame = 0;
            for (const uint32_t b : s.switch_kept)
            {
              if (s.state[b] == 2 && !PtRareShows(base, bits, b) && ++s_left[b] >= 3)
              {
                ++per_frame;
              }
            }
            REXLOG_INFO("pdz_pt_hidden_parts: Rare has hidden {} named parts the kept scene holds (first: bit {}): the kept scene is gathered "
                        "again without them ({} of them hidden three times: per-frame scene from now on)",
                        gone, first, per_frame);
            g_scan_reset.store(true, std::memory_order_relaxed);
          }
          else if (!leave && s_said.insert(first).second && s_said.size() <= 64)
          {
            REXLOG_INFO("pdz_pt_hidden_parts: Rare has hidden {} named parts the kept scene holds (first: bit {}): they STAY in the traced "
                        "scene (pdz_pt_hidden_parts_leave_Fri18Dec is off)",
                        gone, first);
          }
        }
        // the parts that left three times are met as "refused" (the per-frame scene has them while Rare draws them)
        for (const auto &[b, n] : s_left)
        {
          if (n >= 3 && b < s.state.size() && s.state[b] == 0)
          {
            s.state[b] = 3;
          }
        }
        if (s.hidden_now.size() != s.hidden_said)
        {
          s.hidden_said = uint32_t(s.hidden_now.size());
          std::string t;
          for (const uint32_t b : s.hidden_now)
          {
            if (t.size() < 400)
            {
              t += fmt::format(" {}", b);
            }
          }
          REXLOG_INFO("pdz_pt_hidden_parts: {} named parts of the level are hidden by Rare now and stay out of the kept scene (bits:{}); "
                      "the walk's rooms have bits below {}; {} named parts kept",
                      s.hidden_now.size(), t, s.room_bits, s.switch_kept.size());
        }
      }
      if (s.taken >= s.log_at + 500 || (s.log_at == 0 && s.taken > 0 && s.batch.empty() && s.pending.empty()))
      {
        s.log_at = s.taken + (s.log_at == 0 ? 1 : 0);
        REXLOG_INFO("pdz_pt_full: static level scene: {} world parts met, {} in the scene ({} batches)", s.met, s.taken, s.batch_id);
      }
    }
    return true;
  }
  // (Fri 4 Dec, part 4) Is this call of the mesh drawer for the level itself (r3 = the model drawn)? The drawer draws
  // single objects too, and for those the visibility pointer holds the OBJECT's own part bits (a car's loose wheels, a
  // crate's broken panels: Rare keeps the hidden ones clear). Answering "visible" there by a room's number drew an
  // object's hidden parts into the picture: wheels hanging in the air, pieces of things that were not broken. The level
  // is drawn by sub_82629788: its model is [[[82D6BFD8 + 12] + 16] + 0].
  bool PtLevelModel(const uint8_t *base, uint32_t model)
  {
    const uint32_t inst = Load32(base, 0x82D6BFD8u + 12);
    const uint32_t level = IsGuestPointer(inst) ? Load32(base, inst + 16) : 0;
    return model != 0 && IsGuestPointer(level) && Load32(base, level) == model;
  }
  uint32_t PtWholeLevelSet(uint8_t *base, uint32_t bits)
  {
    constexpr uint32_t kGameW = 0x82D6BFD8, kViewsW = 0x82D69048, kMaskTableW = 0x82D341B8, kBytes = 8192;
    // Built again whenever Rare's own set or the eye changed (a frame counter is no key: a frozen game still turns
    // its camera and its rooms)
    g_pt_bits_from = bits;
    const uint32_t tables = Load32(base, kGameW + 12);
    const uint32_t level = IsGuestPointer(tables) ? Load32(base, tables + 16) : 0;
    const uint32_t rooms = IsGuestPointer(level) ? Load32(base, level + 4) : 0;
    const uint32_t view = Load32(base, kViewsW);
    if (!IsGuestPointer(rooms) || !IsGuestPointer(view) || !IsGuestPointer(bits))
    {
      return 0;
    }
    const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
    const uint32_t list = Load32(base, rooms + 64);
    if (!IsGuestPointer(list) || count == 0 || count > 4096)
    {
      return 0;
    }
    // (Fri 4 Dec) the working copy is host memory: nothing of the tracer's lives in the game's heaps
    static std::vector<uint8_t> s_own(kBytes);
    g_pt_bits = 1; // (only "built")
    auto loadf = [&](uint32_t a) {
      const uint32_t v = Load32(base, a);
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    };
    uint32_t highest = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      if (IsGuestPointer(room))
      {
        highest = std::max(highest, Load32(base, room + 76));
      }
    }
    if (highest >= kBytes * 8u)
    {
      return 0;
    }
    // the eye, then the view's target (+972: the look direction)
    const float eye[6] = {loadf(view + 948), loadf(view + 952), loadf(view + 956), loadf(view + 972), loadf(view + 976), loadf(view + 980)};
    float fwd[3] = {eye[3] - eye[0], eye[4] - eye[1], eye[5] - eye[2]};
    const float fl = std::sqrt(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
    const bool have_fwd = std::isfinite(fl) && fl > 1e-3f;
    for (float &v : fwd)
    {
      v = have_fwd ? v / fl : 0.0f;
    }
    const uint32_t nbytes = (highest >> 3) + 1;
    // (Sun 13 Dec, testing, pdz_pt_room_log_Sun13Dec) the rooms round the eye, as Rare holds them
    if (REXCVAR_GET(pdz_pt_room_log_Sun13Dec))
    {
      static auto s_room_log_t = std::chrono::steady_clock::time_point{};
      const auto now_t = std::chrono::steady_clock::now();
      if (now_t - s_room_log_t > std::chrono::seconds(2))
      {
        s_room_log_t = now_t;
        {
          // (Fri 18 Dec, item 5, read only) Rare's own bits as the drawer is given them
          std::string set;
          uint32_t nset = 0;
          for (uint32_t b2 = 0; b2 < 4096; ++b2)
          {
            if (base[bits + (b2 >> 3)] & base[kMaskTableW + (b2 & 7)])
            {
              ++nset;
              if (set.size() < 3000)
              {
                set += fmt::format(" {}", b2);
              }
            }
          }
          REXLOG_INFO("pdz_pt_room: Rare's own bits set (of the first 4096): {}:{} | {} rooms, highest room bit {}", nset, set, count, highest);
        }
        for (uint32_t i = 0; i < count; ++i)
        {
          const uint32_t room = Load32(base, list + 4 * i);
          if (!IsGuestPointer(room))
          {
            continue;
          }
          float d2 = 0.0f, mnv[3], mxv[3];
          for (int a = 0; a < 3; ++a)
          {
            mnv[a] = loadf(room + 4 + 4 * a);
            mxv[a] = loadf(room + 16 + 4 * a);
            const float d = eye[a] < mnv[a] ? mnv[a] - eye[a] : eye[a] > mxv[a] ? eye[a] - mxv[a] : 0.0f;
            d2 += d * d;
          }
          if (d2 > 1200.0f * 1200.0f && !(i >= 85 && i <= 117))
          {
            continue;
          }
          const uint32_t rb = Load32(base, room + 76);
          const bool drawn = rb < kBytes * 8u && (base[bits + (rb >> 3)] & base[kMaskTableW + (rb & 7)]) != 0;
          std::string hex;
          for (uint32_t k = 0; k < 96; k += 4)
          {
            hex += fmt::format("{:08X} ", Load32(base, room + k));
          }
          REXLOG_INFO("pdz_pt_room: room {} of {} (at {:08X}) bit {} Rare draws {} | {:.0f} cm away, box {:.0f} {:.0f} {:.0f} .. {:.0f} {:.0f} {:.0f} | {}",
                      i, count, room, rb, drawn ? 1 : 0, std::sqrt(d2), mnv[0], mnv[1], mnv[2], mxv[0], mxv[1], mxv[2], hex);
        }
      }
    }
    static std::vector<uint8_t> s_rare;
    static float s_eye[6] = {};
    static float s_reach = 0.0f;
    static int32_t s_rescan_seen = 0; // (Sun 13 Dec, testing) pdz_test_pt_rescan_Sun13Dec builds the set again
    const bool rescan_same = s_rescan_seen == REXCVAR_GET(pdz_test_pt_rescan_Sun13Dec);
    s_rescan_seen = REXCVAR_GET(pdz_test_pt_rescan_Sun13Dec);
    if (g_pt_bits_ok && rescan_same && s_rare.size() == nbytes && std::memcmp(s_rare.data(), base + bits, nbytes) == 0 &&
        std::memcmp(s_eye, eye, sizeof(eye)) == 0 && s_reach == pdz::native::pt::WholeLevelMetres())
    {
      return g_pt_bits;
    }
    g_pt_bits_ok = false;
    s_rare.assign(base + bits, base + bits + nbytes);
    std::memcpy(s_eye, eye, sizeof(eye));
    s_reach = pdz::native::pt::WholeLevelMetres();
    std::memcpy(s_own.data(), base + bits, nbytes);
    const float reach = pdz::native::pt::WholeLevelMetres() * 100.0f;
    uint32_t added = 0;
    g_pt_added_bits.clear();
    for (uint32_t i = 1; i < count; ++i) // (room 0 is a box round the whole level: Rare's own choice stays)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      if (!IsGuestPointer(room))
      {
        continue;
      }
      const uint32_t b = Load32(base, room + 76);
      if ((s_own[b >> 3] & base[kMaskTableW + (b & 7)]) || PtTestSkipRoom(b))
      {
        continue;
      }
      float d2 = 0.0f;
      for (int a = 0; a < 3; ++a)
      {
        const float mn = loadf(room + 4 + 4 * a), mx = loadf(room + 16 + 4 * a);
        const float d = eye[a] < mn ? mn - eye[a] : eye[a] > mx ? eye[a] - mx : 0.0f;
        d2 += d * d;
      }
      // A room in front of the camera that Rare does not draw is either behind a wall or a far part of the skyline
      // Rare leaves out. Some of its pieces are drawn later, outside the drawer (they cannot be marked capture-only)
      // and would show against the sky: such a room is added only when it is near (within 20 m), where the walls in
      // front cover it. Rooms beside and behind the camera are added up to the full reach.
      bool in_front = false;
      if (have_fwd)
      {
        float c[3], r2 = 0.0f, dc = 0.0f, dist2 = 0.0f;
        for (int a = 0; a < 3; ++a)
        {
          const float mn = loadf(room + 4 + 4 * a), mx = loadf(room + 16 + 4 * a);
          c[a] = 0.5f * (mn + mx) - eye[a];
          r2 += 0.25f * (mx - mn) * (mx - mn);
          dc += c[a] * fwd[a];
          dist2 += c[a] * c[a];
        }
        const float dist = std::sqrt(dist2), rad = std::sqrt(r2);
        if (dist > rad && dc > 0.0f)
        {
          const float ang = std::acos(std::clamp(dc / dist, -1.0f, 1.0f)) - std::asin(std::min(1.0f, rad / dist));
          in_front = ang < 1.25f; // about 72 degrees off the view direction (the picture's corners are ~55)
        }
      }
      const float limit = in_front ? std::min(reach, 2000.0f) : reach;
      if (d2 <= limit * limit && REXCVAR_GET(pdz_pt_room_log_Sun13Dec) && d2 < 1500.0f * 1500.0f)
      {
        REXLOG_INFO("pdz_pt_room: added room {} bit {} at {:.0f} cm, in front {}", i, b, std::sqrt(d2), in_front ? 1 : 0);
      }
      if (d2 <= limit * limit)
      {
        s_own[b >> 3] |= base[kMaskTableW + (b & 7)];
        g_pt_added_bits.push_back(b);
        ++added;
      }
    }
    g_pt_added = added;
    g_pt_rooms = count;
    g_pt_bits_ok = true;
    return g_pt_bits;
  }

  // The added rooms' blocks in the drawer's command list (see midasm_hooks_tu3.toml): while a call of the drawer has
  // our rooms in, a visibility test of an added room marks the draws up to the block's end capture-only.
  thread_local bool g_pt_call = false;   // this drawer call has the added rooms in
  thread_local uint16_t g_pt_base_tags = 0; // the mark of the call's other draws
  thread_local uint32_t g_pt_block_end = 0;
  // (Sun 13 Dec, pdz_pt_static_key_Sun13Dec) the marked block's own bit; whether the test now being answered had its
  // draws marked capture-only by its mark hook (only then may it be answered "visible"), and why not (1 inside a marked
  // block, 2 a block without an end after it, 3 a drawer call inside the level's call); the marks of the enclosing blocks
  thread_local uint32_t g_pt_block_bit = 0xFFFFFFFFu;
  thread_local bool g_pt_force_ok = false;
  thread_local uint8_t g_pt_test_why = 0, g_pt_test_kind = 0;
  thread_local int g_drawer_depth = 0, g_pt_call_depth = 0;
  struct PtOuter
  {
    uint32_t end = 0, bit = 0xFFFFFFFFu;
    bool capture_only = false;
    uint16_t tags = 0;
  };
  thread_local PtOuter g_pt_outer[4];
  thread_local int g_pt_outer_n = 0;
  // (Sun 13 Dec, pdz_pt_nested_rare_Sun13Dec) the blocks of Rare's list the drawer is inside now, marked or not (end, bit)
  thread_local uint32_t g_st_end[8] = {}, g_st_bit[8] = {};
  thread_local int g_st_n = 0;
  // (Wed 30 Dec, pdz_pt_subway_moon_casters_Wed30Dec) Subway (campaign level 2): neither of the two rules below acts
  inline bool PtSubwayOwn_Wed30Dec() { return pdz::level_only::CampaignLevel() == 2 && REXCVAR_GET(pdz_pt_subway_moon_casters_Wed30Dec); }
  bool PtNestOn() { return !PtSubwayOwn_Wed30Dec() && (REXCVAR_GET(pdz_pt_nested_rare_Sun13Dec) || pdz::native::pt::Recommended("pdz_pt_nested_rare_Sun13Dec")); } // (Sun 13 Dec, in the preset: f25)
  // (testing, pdz_pt_force_log_Sun13Dec)
  struct PtForceNote
  {
    uint32_t bit = 0, outer_bit = 0;
    uint8_t kind = 0, why = 0;
    bool capture_only = false, answered = false;
    uint16_t tags = 0;
  };
  thread_local std::vector<PtForceNote> g_pt_force_notes;
  thread_local uint32_t g_pt_force_log_calls = 0;
  bool PtKeyOn() { return !PtSubwayOwn_Wed30Dec() && (REXCVAR_GET(pdz_pt_static_key_Sun13Dec) || pdz::native::pt::Recommended("pdz_pt_static_key_Sun13Dec")); } // (Sun 13 Dec, in the preset: f24)

  // What a call of the mesh drawer has to put back: the bits pointer (0: nothing swapped) and the rectangle flag.
  struct PartsSwap
  {
    uint32_t bits = 0;
    bool rects = false;
    uint32_t rects_value = 0; // as stored (guest byte order)
    bool pt_bits = false;     // (Thu 3 Dec) the added rooms' bits are in Rare's array: take them out
    bool pt_rects = false;    // (Thu 3 Dec) the added rooms' rectangle records are ours: put Rare's back
  };

  // All world parts visible for this call of the drawer? The reflection pass (pdz_fix_reflection_visibility) and, on
  // the skyline levels, the main scene passes (pdz_fix_skyline_visibility).
  PartsSwap SeeAllParts(uint8_t *base, uint32_t model)
  {
    PartsSwap swap;
    if (!REXCVAR_GET(pdz_game_fixes))
    {
      return swap;
    }
    const bool reflection = base[kInReflection] != 0;
    bool main_pass = false;
    bool reflection_all = false;
    if (reflection)
    {
      // Thu 26 Nov: Rare's water-line levels keep the game's reflection; the listed levels get the all-ones fix (with
      // the per-room rectangles held off below: a room with none would take the last one set).
      const int refl_mode = ReflectionMode(base);
      if (refl_mode == 1)
      {
        return swap;
      }
      if (refl_mode == 2 && REXCVAR_GET(pdz_fix_reflection_visibility))
      {
        reflection_all = true;
      }
      // Wed 25 Nov: the reflection's own visible set (reflection_own_view_Wed25Nov.cpp), when it is on and built for
      // this pass.
      else if (const uint32_t own = pdz::reflview::OwnSet())
      {
        const uint32_t was = Load32(base, kVisibleBits);
        if (was != own && IsGuestPointer(was))
        {
          *reinterpret_cast<uint32_t *>(base + kVisibleBits) = _byteswap_ulong(own);
          swap.bits = was;
        }
        uint32_t *rects = reinterpret_cast<uint32_t *>(base + kUseRects);
        if (pdz::reflview::NoRects() && *rects != 0)
        {
          swap.rects = true;
          swap.rects_value = *rects;
          *rects = 0;
        }
        return swap;
      }
      else
      {
        return swap; // (not listed and no own set: the game's)
      }
    }
    else
    {
      // (Thu 3 Dec) full path tracing: the rooms round the camera too (the traced scene's reach)
      const bool st_on = pdz::native::pt::StaticLevelOn() && !pdz::native::manga::TagsOn();
      if (pdz::native::pt::WholeLevelOn() || st_on)
      {
        const uint32_t pmode = Load32(base, kRenderMode);
        const uint32_t was = Load32(base, kVisibleBits);
        const int32_t test_modes = REXCVAR_GET(pdz_test_pt_scan_modes_Sun13Dec);
        if ((pmode == 0 || pmode == 1 || pmode == 7 || pmode == 8) && (test_modes == 0 || (pmode < 31 && (test_modes >> pmode) & 1)) &&
            IsGuestPointer(was) && was != g_pt_bits && PtLevelModel(base, model) &&
            !g_pt_call) // (not inside a drawer call that already has the added rooms in: the drawer can call itself)
        {
          // (day) the rooms round the camera (the per-frame scene's reach), and with the static level scene the world
          // parts it takes this frame (those Rare does not draw are added for the call)
          const bool scan_ok = st_on && PtScanStep(base, was);
          g_pt_rare_bits = was;
          g_pt_call_bits.clear();
          bool have = scan_ok;
          if (pdz::native::pt::WholeLevelOn() && PtWholeLevelSet(base, was))
          {
            g_pt_call_bits = g_pt_added_bits;
            have = true;
          }
          if (scan_ok)
          {
            for (const uint32_t b : g_scan.batch)
            {
              if (PtSwitchPart(b) && !PtRareShows(base, was, b))
              {
                g_scan.hidden_batch.insert(b); // (Fri 18 Dec, item 5) Rare hides it: never added, not taken
                continue;
              }
              if (!(base[was + (b >> 3)] & base[0x82D341B8u + (b & 7)]) &&
                  std::find(g_pt_call_bits.begin(), g_pt_call_bits.end(), b) == g_pt_call_bits.end())
              {
                g_pt_call_bits.push_back(b);
              }
            }
          }
          if (have && REXCVAR_GET(pdz_pt_room_log_Sun13Dec))
          {
            // (Sun 13 Dec, testing) which camera this drawer call draws for
            const uint32_t vw = Load32(base, 0x82D69048u);
            static uint32_t s_cam_lines = 0;
            if (IsGuestPointer(vw) && s_cam_lines < 400)
            {
              ++s_cam_lines;
              auto lf = [&](uint32_t a2) { const uint32_t v = Load32(base, a2); float f; std::memcpy(&f, &v, 4); return f; };
              REXLOG_INFO("pdz_pt_cam: drawer call model {:08X} mode {} view {:08X} eye {:.0f} {:.0f} {:.0f} look {:.0f} {:.0f} {:.0f} scan {} frame {}", model, pmode, vw,
                          lf(vw + 948), lf(vw + 952), lf(vw + 956), lf(vw + 972), lf(vw + 976), lf(vw + 980), scan_ok ? 1 : 0, pdz::shadow::RecordFrame());
            }
          }
          if (have)
          {
            // (Fri 4 Dec, part 3) NOTHING IS WRITTEN INTO THE GAME'S MEMORY. Thursday's build put the added rooms'
            // bits into Rare's own visibility array for the call and gave each a one-pixel rectangle record in Rare's
            // rectangle table, then put both back: for the length of the call the game thread could read changed
            // memory, a record index past the table's end overwrote whatever lay there, and putting the old bytes
            // back undid anything the game had written meanwhile. Now the drawer's two visibility tests are hooked
            // where the bit number is in a register (PdzPtRoomForce_Fri04Dec, 82710F64 and 82710DF4): for an added
            // room the test is answered "visible, no rectangle" there. Its draws are capture-only, so no scissor is
            // needed.
            swap.pt_bits = true;
            g_pt_call = true;
            g_pt_call_depth = g_drawer_depth;
            g_pt_call_scan = scan_ok;
            g_pt_block_end = 0;
            g_st_n = 0;
            if (!g_pt_logged.exchange(true, std::memory_order_relaxed))
            {
              REXLOG_INFO("pdz_pt_full: whole level: the main scene passes draw Rare's rooms plus {} of {} rooms within "
                          "{:.0f} m of the eye (renderer mode {})",
                          g_pt_added, g_pt_rooms, pdz::native::pt::WholeLevelMetres(), pmode);
            }
            return swap;
          }
        }
      }
      if (!REXCVAR_GET(pdz_fix_skyline_visibility))
      {
        return swap;
      }
      const uint32_t mode = Load32(base, kRenderMode);
      if ((mode != 0 && mode != 1 && mode != 7 && mode != 8) || !SkylineLevel(base))
      {
        return swap;
      }
      main_pass = true;
    }
    if (!g_all_visible)
    {
      g_all_visible = REX_KERNEL_MEMORY()->SystemHeapAlloc(kAllVisibleSize);
      if (!g_all_visible)
      {
        return swap;
      }
      std::memset(base + g_all_visible, 0xFF, kAllVisibleSize);
      REXLOG_INFO("pdz_fix_reflection_visibility: {} now draws every world part (all-visible bits at {:08X})",
                  reflection ? "the water reflection pass" : "a main scene pass (pdz_fix_skyline_visibility)",
                  g_all_visible);
    }
    const uint32_t old = Load32(base, kVisibleBits);
    if (old == g_all_visible || !IsGuestPointer(old))
    {
      return swap;
    }
    *reinterpret_cast<uint32_t *>(base + kVisibleBits) = _byteswap_ulong(g_all_visible);
    swap.bits = old;
    if (main_pass || (reflection_all && REXCVAR_GET(pdz_fix_reflection_rects_all)))
    {
      uint32_t *rects = reinterpret_cast<uint32_t *>(base + kUseRects);
      if (*rects != 0)
      {
        swap.rects = true;
        swap.rects_value = *rects;
        *rects = 0;
      }
      if (main_pass && !g_skyline_logged.exchange(true, std::memory_order_relaxed))
      {
        REXLOG_INFO("pdz_fix_skyline_visibility: the main scene passes on this level now draw every world part "
                    "(renderer mode {}, the per-room rectangles {})",
                    Load32(base, kRenderMode), swap.rects ? "held off for these calls" : "were not in use");
      }
    }
    return swap;
  }
} // namespace

// The per-view object visibility pass (game thread; r3 = the view). pdz_fix_skyline_objects only: the view's
// visible-room bitfield is filled with ones for the call and restored after it, so the pass takes every room as
// visible and tests each object against the view frustum alone (its own loop, sub_82627DE8). The addresses are the
// pass's own: level rooms = [[[82D6BFD8 + 12] + 16] + 4] (count at + 68, the room pointers at [+ 64], a room's bit
// number at room + 76); the view's record = [[82D6BFD8 + 12] + 4 (buffer + 7)] + [rooms + 32] + view x [rooms + 36];
// the bitfield = [[rooms + 104] + record + 44].
REX_HOOK_RAW(sub_82628888)
{
  constexpr uint32_t kGame = 0x82D6BFD8, kBuffer = 0x82FBE3C0;
  constexpr uint32_t kMaxBytes = 4096;
  uint8_t saved[kMaxBytes];
  uint32_t bits = 0, bytes = 0;
  if (REXCVAR_GET(pdz_fix_skyline_objects) && REXCVAR_GET(pdz_fix_skyline_visibility) && REXCVAR_GET(pdz_game_fixes) &&
      SkylineLevel(base))
  {
    const uint32_t tables = Load32(base, kGame + 12);
    const uint32_t level = IsGuestPointer(tables) ? Load32(base, tables + 16) : 0;
    const uint32_t rooms = IsGuestPointer(level) ? Load32(base, level + 4) : 0;
    const uint32_t view_object = IsGuestPointer(ctx.r3.u32) ? Load32(base, ctx.r3.u32 + 20) : 0;
    const uint32_t buffer = Load32(base, kBuffer);
    if (IsGuestPointer(rooms) && IsGuestPointer(view_object) && buffer <= 1)
    {
      const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
      const uint32_t list = Load32(base, rooms + 64);
      const uint32_t frame_record = Load32(base, tables + 4 * (buffer + 7));
      const uint32_t view = Load32(base, view_object + 64);
      if (count && count <= 8192 && IsGuestPointer(list) && IsGuestPointer(frame_record) && view <= 3)
      {
        const uint32_t record = frame_record + Load32(base, rooms + 32) + view * Load32(base, rooms + 36);
        const uint32_t holder = Load32(base, rooms + 104) + record;
        const uint32_t field = IsGuestPointer(holder) ? Load32(base, holder + 44) : 0;
        uint32_t highest = 0;
        bool sane = IsGuestPointer(field);
        for (uint32_t i = 0; sane && i < count; ++i)
        {
          const uint32_t room = Load32(base, list + 4 * i);
          if (!IsGuestPointer(room))
          {
            sane = false;
            break;
          }
          const uint32_t n = Load32(base, room + 76);
          if (n >= kMaxBytes * 8)
          {
            sane = false;
            break;
          }
          highest = n > highest ? n : highest;
        }
        if (sane)
        {
          bits = field;
          bytes = (highest >> 3) + 1;
          std::memcpy(saved, base + bits, bytes);
          std::memset(base + bits, 0xFF, bytes);
          static bool logged = false;
          if (!logged)
          {
            logged = true;
            REXLOG_INFO("pdz_fix_skyline_objects: the object pass takes all {} rooms of this level as visible "
                        "({} bytes of the view's room bits at {:08X} filled for the call)",
                        count, bytes, bits);
          }
        }
      }
    }
  }
  __imp__sub_82628888(ctx, base);
  if (bits)
  {
    std::memcpy(base + bits, saved, bytes);
  }
}

// (Sat 5 Dec) the static level scene's marks for a room's draws (its bit in the drawer's visibility set): kTagRoom once the
// static scene has the room, kTagRoom | kTagScan while this frame's batch takes it; a room met for the first time joins the
// next batch. Shared by a room's block and the room's single parts.
// (Sun 13 Dec, testing) pdz_test_pt_skip_rooms_Sun13Dec
static bool PtTestSkipRoom(uint32_t bit)
{
  static std::string s_text;
  static std::vector<uint32_t> s_bits;
  const std::string now = REXCVAR_GET(pdz_test_pt_skip_rooms_Sun13Dec);
  if (now.empty())
  {
    return false;
  }
  if (now != s_text)
  {
    s_text = now;
    s_bits.clear();
    std::istringstream in(now);
    uint32_t v = 0;
    while (in >> v)
    {
      s_bits.push_back(v);
    }
  }
  return std::find(s_bits.begin(), s_bits.end(), bit) != s_bits.end();
}
static uint16_t PtRoomTags(uint32_t bit)
{
  // (day) the static level scene: a room's block (kTagRoom), one of this frame's batch (kTagScan)
  uint16_t tags = 0;
  if (g_pt_call_scan && bit < g_scan.state.size())
  {
    const uint8_t st = g_scan.state[bit];
    if (st == 2)
    {
      tags = pdz::native::manga::kTagRoom; // in the static scene: the per-frame scene leaves it out
    }
    else if (st == 1)
    {
      if (std::find(g_scan.batch.begin(), g_scan.batch.end(), bit) != g_scan.batch.end())
      {
        tags = pdz::native::manga::kTagRoom | pdz::native::manga::kTagScan |
               ((g_scan.batch_id & 1u) ? pdz::native::manga::kTagScanOdd : uint16_t(0));
      }
    }
    else if (st == 0 && PtSwitchPart(bit) && !PtRareShows(rex::Runtime::instance()->virtual_membase(), g_pt_rare_bits, bit))
    {
      // (Fri 18 Dec, item 5) a named part Rare has hidden: not met until Rare shows it
      if (g_scan.hidden_now.size() < 4096)
      {
        g_scan.hidden_now.insert(bit);
      }
    }
    else if (st == 0 && g_scan.pending.size() < pdz::native::pt::StaticRoomsPerFrame() && !pdz::native::pt::StaticFull() &&
             !PtTestSkipRoom(bit))
    {
      g_scan.hidden_now.erase(bit);
      // met for the first time: in the next frame's batch
      g_scan.state[bit] = 1;
      g_scan.pending.push_back(bit);
      ++g_scan.met;
    }
}
return tags;
}

// (Thu 3 Dec, full path tracing) the drawer's room-visibility test and its loop head: see midasm_hooks_tu3.toml.
// (Sun 13 Dec, pdz_pt_static_key_Sun13Dec) A visibility test met INSIDE a block that already carries marks (a room's
// block: g_pt_block_end). The old hooks left such a test alone, but PdzPtRoomForce still answered "visible" for an added
// room's bit: its draws were then drawn for real, with the enclosing room's marks (kept in the static scene as that
// room's). The same bit as the block's: nothing changes (answered only if the block is capture-only). Another bit = a
// piece Rare shows only when BOTH rooms are in view:
//   rule 1: Rare's own answer. If Rare draws it, it is not the enclosing room's static piece: per-frame scene (no marks)
//           when the block is drawn for real, left out when the block is only there for the traced scene.
//   rule 2: answered when added, marked capture-only with its own room's marks.
// The enclosing block's marks come back at the piece's end (PdzPtRoomLoop).
// (Sun 13 Dec, pdz_pt_nested_rare_Sun13Dec) is this test inside a block of another room's bit (marked or not)? A block test
// (end > cmd) is then kept on the stack until a later test lies past its end, whatever the answer (Rare jumps to its end
// when it is not drawn).
static bool PtStructNested(uint32_t cmd, uint32_t bit, uint32_t end)
{
  while (g_st_n > 0 && cmd >= g_st_end[g_st_n - 1])
  {
    --g_st_n;
  }
  const bool nested = g_st_n > 0 && g_st_bit[g_st_n - 1] != bit;
  if (end > cmd && g_st_n < 8 && (g_st_n == 0 || end <= g_st_end[g_st_n - 1]))
  {
    g_st_end[g_st_n] = end;
    g_st_bit[g_st_n] = bit;
    ++g_st_n;
  }
  return nested;
}

// (Sat 19 Dec night, A1: pdz_pt_named_parts_keep_Sat19Dec) a NAMED part of the level inside a room's block (the Nightclub corridor's black
// glass panels, every breakable window set in a wall): its bit is the game's own switch (shown / broken), not a view. Its draws carry the
// bit + 1 in the marks' low 12 bits; the renderer keeps each at its place while the game shows it (native_fx_rt_Tue01Dec.cpp). Before, it
// was in the traced scene only in the frames Rare drew it: the panels behind her were missing from every reflection and shadow
namespace
{
std::vector<uint32_t> g_pt_named; // the named parts met (sorted)
uint32_t g_pt_nested_rooms = 0;   // nested parts with ANOTHER ROOM's bit met (left to Rare's own answer)
// (Trinity 2, marks 338 / 340: such a part is also how Rare puts up a barrier or a wall that is not always there. Asking for one ahead
// of time stood a wall in front of a closed door: only what Rare itself draws is ever kept, and see NamedInView in the renderer)
uint16_t PtNamedTag(uint32_t bit, uint32_t outer)
{
  if (!g_pt_call_scan || !REXCVAR_GET(pdz_pt_named_parts_keep_Sat19Dec) || bit >= 0xFFEu)
  {
    return 0;
  }
  if (!PtSwitchPart(bit))
  {
    // a part with one room's bit inside another room's block (179 in the Nightclub): Rare draws it only when both rooms are in view, a
    // question of the view. It stands there always, unless the block it is in is itself one of the game's switches
    ++g_pt_nested_rooms;
    if (!PtSwitchPart(outer))
    {
      return 0xFFFu;
    }
    bit = outer;
    if (bit >= 0xFFEu)
    {
      return 0;
    }
  }
  const auto it = std::lower_bound(g_pt_named.begin(), g_pt_named.end(), bit);
  if (it == g_pt_named.end() || *it != bit)
  {
    g_pt_named.insert(it, bit);
  }
  return uint16_t(bit + 1u);
}
} // namespace
namespace
{
void PtNamedReset() { g_pt_named.clear(); g_pt_nested_rooms = 0; }
void PtNamedShown(const uint8_t *base, uint32_t bits)
{
  // what the game has switched off since: the kept copy goes at once
  uint32_t off = 0;
  for (const uint32_t b : g_pt_named)
  {
    const bool shown = PtRareShows(base, bits, b);
    off += shown ? 0u : 1u;
    pdz::native::pt::SetNamedPartShown(b, shown);
  }
  static uint32_t s_n = 0, s_off = 0;
  static uint32_t s_rooms = 0;
  if (g_pt_named.size() != s_n || off != s_off || (g_pt_nested_rooms != 0) != (s_rooms != 0))
  {
    static uint32_t s_lines = 0;
    if (s_lines++ < 200)
    {
      REXLOG_INFO("pdz_pt_named_parts: {} named parts inside room blocks met on this level, {} of them switched off by the game now ({} tests of parts "
                  "with another room's bit so far)", g_pt_named.size(), off, g_pt_nested_rooms);
    }
    s_rooms = g_pt_nested_rooms;
    s_n = uint32_t(g_pt_named.size());
    s_off = off;
  }
}
} // namespace

static void PtNestedTest(uint32_t cmd, uint32_t bit, uint32_t end)
{
  if (bit == g_pt_block_bit)
  {
    g_pt_force_ok = pdz::native::manga::g_capture_only;
    return;
  }
  if (g_pt_outer_n >= 4)
  {
    return; // (deeper than kept: Rare's own answer, the enclosing marks)
  }
  const bool outer_capture = pdz::native::manga::g_capture_only;
  bool capture = outer_capture;
  uint16_t tags = g_pt_base_tags;
  const uint16_t named = PtNamedTag(bit, g_pt_block_bit);
  if (named)
  {
    tags = uint16_t(g_pt_base_tags | named); // (Rare's own answer says whether it is drawn at all)
  }
  else if (REXCVAR_GET(pdz_test_pt_force_rule_Sun13Dec) == 2)
  {
    const bool added = std::find(g_pt_call_bits.begin(), g_pt_call_bits.end(), bit) != g_pt_call_bits.end();
    tags = uint16_t(PtRoomTags(bit) | g_pt_base_tags);
    capture = added || outer_capture;
    g_pt_force_ok = added;
  }
  else if (outer_capture)
  {
    tags = uint16_t(pdz::native::manga::kTagRoom | g_pt_base_tags); // (left out of the per-frame scene, never taken)
  }
  PtOuter &o = g_pt_outer[g_pt_outer_n++];
  o.end = g_pt_block_end;
  o.bit = g_pt_block_bit;
  o.capture_only = outer_capture;
  o.tags = pdz::native::manga::g_pt_tags;
  g_pt_block_end = end > cmd && end <= o.end ? end : cmd + 1;
  g_pt_block_bit = bit;
  pdz::native::manga::g_capture_only = capture;
  pdz::native::manga::g_pt_tags = tags;
}
void PdzPtRoomTest_Thu03Dec(PPCRegister &r31)
{
  g_pt_force_ok = false;
  g_pt_test_why = 0;
  g_pt_test_kind = 1;
  if (!g_pt_call)
  {
    return;
  }
  const bool key = PtKeyOn();
  if (g_drawer_depth != g_pt_call_depth)
  {
    g_pt_test_why = 3; // a drawer call inside the level's call: its bits are that model's own
    if (key)
    {
      return;
    }
  }
  const uint8_t *base = rex::Runtime::instance()->virtual_membase();
  const uint32_t cmd = r31.u32;
  if (PtNestOn() && g_drawer_depth == g_pt_call_depth && IsGuestPointer(cmd) &&
      PtStructNested(cmd, Load32(base, cmd + 4), Load32(base, cmd + 8)) && g_pt_block_end == 0)
  {
    g_pt_test_why = 4; // (inside an unmarked block of another room: Rare's own answer, the call's own marks)
    return;
  }
  if (g_pt_block_end != 0)
  {
    g_pt_test_why = g_pt_test_why ? g_pt_test_why : 1;
    if (key && IsGuestPointer(cmd))
    {
      PtNestedTest(cmd, Load32(base, cmd + 4), Load32(base, cmd + 8));
    }
    return; // already inside a marked block
  }
  if (!IsGuestPointer(cmd))
  {
    return;
  }
  const uint32_t bit = Load32(base, cmd + 4), end = Load32(base, cmd + 8);
  if (end <= cmd)
  {
    g_pt_test_why = g_pt_test_why ? g_pt_test_why : 2;
    return;
  }
  const bool added = std::find(g_pt_call_bits.begin(), g_pt_call_bits.end(), bit) != g_pt_call_bits.end();
  uint16_t tags = PtRoomTags(bit);
  tags |= g_pt_base_tags;
  if (added || tags)
  {
    g_pt_block_end = end;
    g_pt_block_bit = bit;
    pdz::native::manga::g_capture_only = added;
    pdz::native::manga::g_pt_tags = tags;
  }
  g_pt_force_ok = added;
}
// (Fri 4 Dec, part 3) The drawer's visibility tests, where the part's bit number is in a register: 82710F64 (a room's
// block, r11) and 82710DF4 (a single part, r10). True = this call of the drawer has that part added for the traced
// scene: the recompiled code jumps past Rare's test (82710F64 -> 8271152C: into the block, no rectangle; 82710DF4 ->
// 82710E0C: draw the part). Rare's visibility array and rectangle table are only read.
bool PdzPtRoomForce_Fri04Dec(PPCRegister &bit)
{
  if (!g_pt_call || g_pt_call_bits.empty() ||
      std::find(g_pt_call_bits.begin(), g_pt_call_bits.end(), bit.u32) == g_pt_call_bits.end())
  {
    return false;
  }
  // (Sun 13 Dec, pdz_pt_static_key_Sun13Dec) only where this test's draws are marked capture-only
  const bool answer = !PtKeyOn() || g_pt_force_ok;
  if (g_pt_force_log_calls && g_pt_force_notes.size() < 4096)
  {
    PtForceNote n;
    n.bit = bit.u32;
    n.outer_bit = g_pt_block_bit;
    n.kind = g_pt_test_kind;
    n.why = g_pt_test_why;
    n.capture_only = pdz::native::manga::g_capture_only;
    n.answered = answer;
    n.tags = pdz::native::manga::g_pt_tags;
    g_pt_force_notes.push_back(n);
  }
  return answer;
}
// (Sat 5 Dec, path tracing part 5) The drawer's single part (82710DE8: one draw with its room's bit at command + 12), outside a
// room's block. The level's single parts carried no mark, so the per-frame scene held them only while Rare drew them: at the
// Outpost most of the level (600 draws, 790,000 triangles a frame) came and went as the camera turned. Now they are marked
// with their room as a block's draws are, and a part added for the traced scene only is captured without drawing a pixel.
void PdzPtPartTest_Sat05Dec(PPCRegister &r31)
{
  g_pt_force_ok = false;
  g_pt_test_why = 0;
  g_pt_test_kind = 2;
  if (!g_pt_call)
  {
    return;
  }
  const bool key = PtKeyOn();
  if (g_drawer_depth != g_pt_call_depth)
  {
    g_pt_test_why = 3;
    if (key)
    {
      return;
    }
  }
  const uint8_t *base = rex::Runtime::instance()->virtual_membase();
  const uint32_t cmd = r31.u32;
  if (PtNestOn() && g_drawer_depth == g_pt_call_depth && IsGuestPointer(cmd) && PtStructNested(cmd, Load32(base, cmd + 12), 0) &&
      g_pt_block_end == 0)
  {
    g_pt_test_why = 4;
    return;
  }
  if (g_pt_block_end != 0)
  {
    g_pt_test_why = g_pt_test_why ? g_pt_test_why : 1;
    if (key && IsGuestPointer(cmd))
    {
      PtNestedTest(cmd, Load32(base, cmd + 12), 0);
    }
    return; // inside a room's block (its marks hold)
  }
  if (!IsGuestPointer(cmd))
  {
    return;
  }
  const uint32_t bit = Load32(base, cmd + 12);
  const bool added = std::find(g_pt_call_bits.begin(), g_pt_call_bits.end(), bit) != g_pt_call_bits.end();
  const uint16_t tags = uint16_t(PtRoomTags(bit) | g_pt_base_tags);
  if (added || tags)
  {
    g_pt_block_end = cmd + 1; // (the loop head at the next command puts the call's own marks back)
    g_pt_block_bit = bit;
    pdz::native::manga::g_capture_only = added;
    pdz::native::manga::g_pt_tags = tags;
  }
  g_pt_force_ok = added;
}
uint32_t PdzPtScanBatch() { return g_scan.batch.empty() ? 0u : g_scan.batch_id; }
// A level start (music_restore.cpp's level setup hook): the static level scene is gathered again.
// (Fri 18 Dec night, item B) Rare begins a level load job: the kept scene is emptied here, whatever the new level is like (the Arena
// has no room list, so no walk of its own ever replaced the Bridge's scene)
void PdzPtLevelLoad()
{
  g_level_loads.fetch_add(1, std::memory_order_release);
  if (REXCVAR_GET(pdz_pt_scene_per_load_Fri18Dec))
  {
    pdz::native::pt::StaticLevelReset();
    REXLOG_INFO("pdz_pt_scene_per_load: level load {}: the traced scene of the last level is emptied", g_level_loads.load(std::memory_order_acquire));
  }
}
void PdzPtLevelReset() { g_scan_reset.store(true, std::memory_order_relaxed); }
// (Sat 5 Dec, testing) the frame census: the drawer's unconditional draw (82710E34, +2) and its multi-part draw (82710ED8, +4)
// (Sat 5 Dec, path tracing part 5) the level's unconditional draws (82710E34: no visibility bit of their own; Rare's caller decides
// whether the drawer runs them): at the club's jetty 7 draws a frame that came and went with the view, so the moon's shadows
// on them changed as the camera turned. Each command gets a part bit of its own (after the rooms') and joins the static scene
// the first time the drawer meets it, as a room's single part does.
void PdzPtCensusUncond_Sat05Dec(PPCRegister &r31)
{
  pdz::native::manga::g_census_model |= 2u;
  if (!g_pt_call || !g_pt_call_scan || g_pt_block_end != 0 || !REXCVAR_GET(pdz_pt_full_lone_parts_Sat05Dec))
  {
    return;
  }
  constexpr uint32_t kFirst = 0x40000u, kParts = 0x80000u;
  const uint32_t cmd = r31.u32;
  auto it = g_scan.lone.find(cmd);
  if (it == g_scan.lone.end())
  {
    if (kFirst + g_scan.lone.size() >= kParts || g_scan.state.size() != kParts)
    {
      return;
    }
    it = g_scan.lone.emplace(cmd, kFirst + uint32_t(g_scan.lone.size())).first;
  }
  const uint16_t tags = uint16_t(PtRoomTags(it->second) | g_pt_base_tags);
  if (tags & pdz::native::manga::kTagScan)
  {
    g_scan.lone_drawn.insert(it->second);
  }
  if (tags)
  {
    g_pt_block_end = cmd + 1; // (the loop head at the next command puts the call's own marks back)
    pdz::native::manga::g_capture_only = false;
    pdz::native::manga::g_pt_tags = tags;
  }
}
void PdzPtCensusMulti_Sat05Dec(PPCRegister &r31)
{
  (void)r31;
  pdz::native::manga::g_census_model |= 4u;
}
// (Wed 16 Dec, B5: pdz_pt_glass_breakable_Wed16Dec) RARE'S LIST OF BREAKABLE PANES, read only. The level's .glass data is a list
// at [game + 72] + 64 (nodes of 8 bytes: next u16 +2, record +4; first node +8, count u16 +18); a record (52 bytes) starts with
// the name of the pane's part. A bullet that meets surface 15 or 17 (Glass, ThinGlass: sub_8223F6B8) breaks the pane through
// sub_8222A008, which looks its record up by that name and hides the part (sub_82414968) in the level model's part table
// ([model + 48]: count, records of 96 bytes: name +0, visibility bit +8, centre +80, radius +92). The drawer's list has the same
// bits (a block, type 23: bit +4, end +8; a single part, type 50: bit +12): draws under such a bit are the pane's.
static thread_local std::vector<uint32_t> g_pane_bits; // sorted
static thread_local uint32_t g_pane_key[3] = {}, g_pane_from = 0, g_pane_to = 0;
static std::string PtGuestName(const uint8_t *base, uint32_t a)
{
  std::string t;
  for (uint32_t i = 0; i < 96; ++i)
  {
    if ((i == 0 || ((a + i) & 0xFFFu) == 0) && (!IsGuestPointer(a + i) || !pdz::guestmem::Ok(base, a + i, 1)))
    {
      break;
    }
    if (base[a + i] == 0)
    {
      break;
    }
    t.push_back(char(base[a + i]));
  }
  return t;
}
static void PtPaneBits(const uint8_t *base, uint32_t model)
{
  if (!pdz::native::pt::GlassPanesWanted())
  {
    g_pane_bits.clear();
    g_pane_key[0] = 0;
    return;
  }
  const uint32_t game = Load32(base, 0x82D6BFD8u + 72);
  if (!IsGuestPointer(game) || !IsGuestPointer(model))
  {
    return;
  }
  const uint32_t nodes = Load32(base, game + 64), first = Load32(base, game + 72), count = Load32(base, game + 80) & 0xFFFFu;
  if (g_pane_key[0] == model && g_pane_key[1] == nodes && g_pane_key[2] == count)
  {
    return;
  }
  g_pane_key[0] = model;
  g_pane_key[1] = nodes;
  g_pane_key[2] = count;
  g_pane_bits.clear();
  g_pane_from = g_pane_to = 0;
  if (count == 0)
  {
    return; // (no breakable pane here)
  }
  static thread_local uint32_t s_wait = 0; // (a level still loading: asked again after 300 calls, never every call)
  if (s_wait > 0)
  {
    --s_wait;
    g_pane_key[0] = 0;
    return;
  }
  const uint32_t parts = pdz::guestmem::Ok(base, model + 48, 4) ? Load32(base, model + 48) : 0;
  if (!IsGuestPointer(parts) || !pdz::guestmem::Ok(base, parts, 8) || count > 8192 || !IsGuestPointer(nodes) ||
      !pdz::guestmem::Ok(base, nodes, count * 8) || first < nodes)
  {
    g_pane_key[0] = 0;
    s_wait = 300;
    return;
  }
  const uint32_t part_count = Load32(base, parts), part = Load32(base, parts + 4);
  if (part_count == 0 || part_count > 65536 || !IsGuestPointer(part) || !pdz::guestmem::Ok(base, part, part_count * 96))
  {
    g_pane_key[0] = 0;
    s_wait = 300;
    return;
  }
  std::unordered_set<std::string> names;
  uint32_t at = (first - nodes) / 8;
  for (uint32_t i = 0; i < count && at < 0x7FFFu; ++i)
  {
    const uint32_t node = nodes + at * 8;
    if (!pdz::guestmem::Ok(base, node, 8))
    {
      break;
    }
    const uint32_t rec = Load32(base, node + 4);
    if (IsGuestPointer(rec) && pdz::guestmem::Ok(base, rec, 52))
    {
      names.insert(PtGuestName(base, Load32(base, rec)));
    }
    at = Load32(base, node) & 0xFFFFu;
  }
  names.erase(std::string());
  auto lf = [&](uint32_t a) { const uint32_t v = Load32(base, a); float f; std::memcpy(&f, &v, 4); return f; };
  for (uint32_t i = 0; i < part_count; ++i)
  {
    const uint32_t p = part + i * 96;
    const std::string n = PtGuestName(base, Load32(base, p));
    if (names.count(n) != 0)
    {
      g_pane_bits.push_back(Load32(base, p + 8));
      if (g_pane_bits.size() <= 200)
      {
        REXLOG_INFO("pdz_pt_glass_breakable: pane {} bit {} at {:.0f} {:.0f} {:.0f} radius {:.0f}", n, g_pane_bits.back(), lf(p + 80), lf(p + 84), lf(p + 88), lf(p + 92));
      }
    }
  }
  std::sort(g_pane_bits.begin(), g_pane_bits.end());
  REXLOG_INFO("pdz_pt_glass_breakable: Rare's list has {} breakable panes ({} names); {} of the level model's {} parts are panes", count, names.size(),
              g_pane_bits.size(), part_count);
}
static void PtPaneMark(uint32_t cmd)
{
  uint32_t &word = pdz::native::manga::g_census_model;
  if (!(word & 1u) || !IsGuestPointer(cmd))
  {
    return; // (the level's own list only: in another model's word the bit is part of its address)
  }
  word &= ~8u;
  if (cmd < g_pane_from || cmd >= g_pane_to)
  {
    const uint8_t *base = rex::Runtime::instance()->virtual_membase();
    const uint32_t type = base[cmd + 2];
    g_pane_from = g_pane_to = 0;
    if (type != 23 && type != 50)
    {
      return;
    }
    if (!std::binary_search(g_pane_bits.begin(), g_pane_bits.end(), Load32(base, cmd + (type == 23 ? 4 : 12))))
    {
      return;
    }
    g_pane_from = cmd;
    g_pane_to = type == 23 ? std::max(Load32(base, cmd + 8), cmd + 1) : cmd + 1;
  }
  word |= 8u;
}
void PdzPtRoomLoop_Thu03Dec(PPCRegister &r31)
{
  pdz::native::manga::g_census_model &= ~6u;
  if (!g_pane_bits.empty())
  {
    PtPaneMark(r31.u32); // (Wed 16 Dec, B5)
  }
  if (g_pt_call && g_drawer_depth != g_pt_call_depth && PtKeyOn())
  {
    return; // (Sun 13 Dec) another model's list, drawn inside the level's call: the level's marks wait
  }
  while (g_pt_block_end != 0 && r31.u32 >= g_pt_block_end)
  {
    if (g_pt_outer_n > 0)
    {
      // (Sun 13 Dec, pdz_pt_static_key_Sun13Dec) a piece inside a marked block ended: the block's own marks again
      const PtOuter &o = g_pt_outer[--g_pt_outer_n];
      g_pt_block_end = o.end;
      g_pt_block_bit = o.bit;
      pdz::native::manga::g_capture_only = o.capture_only;
      pdz::native::manga::g_pt_tags = o.tags;
      continue;
    }
    g_pt_block_end = 0;
    g_pt_block_bit = 0xFFFFFFFFu;
    pdz::native::manga::g_capture_only = false;
    pdz::native::manga::g_pt_tags = g_pt_base_tags;
  }
}

// (Sun 13 Dec, testing, pdz_pt_force_log_Sun13Dec) the structure of a model's drawer list, read only. A command: its
// size (u16 at +0) and type (byte at +2). 23 = a room's block (bit +4, end +8), 50 = a single part (bit +12), 24 / 28 =
// a test of the SECOND bit array [82E22564] (24: else jump to +8; 28: else the list ends), 27 = a test of the room bits,
// else the list ends, 25 = jump to +4, 21 = jump to +4 unless the pass mask matches, 22 / 41 = a jump table (by the
// renderer mode / a flag byte), 26 = the list ends unless the pass mask matches, 29 = the end, 1 = a draw without a bit,
// 46 = a multi-part draw.
static void PtDumpList(const uint8_t *base, uint32_t model)
{
  const uint32_t prog = IsGuestPointer(model) ? Load32(base, model + 132) : 0;
  const uint32_t start = IsGuestPointer(prog) ? Load32(base, prog) : 0;
  if (!IsGuestPointer(start))
  {
    REXLOG_INFO("pdz_pt_list: no list (model {:08X})", model);
    return;
  }
  struct Open
  {
    uint32_t end, bit;
  };
  std::vector<Open> open;
  uint32_t counts[64] = {};
  std::map<uint32_t, uint32_t> part_bits; // (Fri 18 Dec, item 5) the single parts' bits and how many parts carry each
  uint32_t nested_blocks = 0, parts_other = 0, parts_same = 0, parts_top = 0, cond_in = 0, lines = 0, list_far = start;
  uint32_t p = start, n = 0;
  auto say = [&](const std::string &t) {
    if (lines < 500)
    {
      ++lines;
      REXLOG_INFO("pdz_pt_list: +{:06X} depth {} {}", p - start, open.size(), t);
    }
  };
  auto reach = [&](uint32_t t) {
    if (IsGuestPointer(t) && t > start && t - start < 0x2000000u)
    {
      list_far = std::max(list_far, t);
    }
  };
  auto watch = [](uint32_t b) { return b >= 95 && b <= 105; };
  bool ended = false;
  for (; n < 400000 && !ended; ++n)
  {
    if (!pdz::guestmem::Ok(base, p, 24))
    {
      break;
    }
    const uint32_t size = (uint32_t(base[p]) << 8) | base[p + 1];
    const uint32_t type = base[p + 2];
    if (size < 4)
    {
      say(fmt::format("a command of size {} (type {}): stopped", size, type));
      break;
    }
    while (!open.empty() && p >= open.back().end)
    {
      open.pop_back();
    }
    if (type < 64)
    {
      ++counts[type];
    }
    const uint32_t outer = open.empty() ? 0xFFFFFFFFu : open.back().bit;
    const std::string in = open.empty() ? std::string() : fmt::format(" INSIDE the block of bit {}", outer);
    switch (type)
    {
    case 23: {
      const uint32_t bit = Load32(base, p + 4), end = Load32(base, p + 8);
      nested_blocks += open.empty() ? 0u : 1u;
      if (!open.empty() || watch(bit) || end <= p)
      {
        say(fmt::format("BLOCK bit {} end +{:06X}{}{}", bit, end - start, in, end <= p ? " (END NOT AFTER IT)" : ""));
      }
      if (end > p && end - start < 0x2000000u)
      {
        open.push_back({end, bit});
        reach(end);
      }
      break;
    }
    case 50: {
      const uint32_t bit = Load32(base, p + 12);
      ++part_bits[bit];
      if (open.empty())
      {
        ++parts_top;
      }
      else if (bit == outer)
      {
        ++parts_same;
      }
      else
      {
        ++parts_other;
      }
      if ((!open.empty() && bit != outer) || watch(bit))
      {
        say(fmt::format("PART bit {}{}", bit, in));
      }
      break;
    }
    case 24:
    case 27:
    case 28: {
      const uint32_t bit = Load32(base, p + 4);
      cond_in += open.empty() ? 0u : 1u;
      say(fmt::format("TEST type {} ({}) bit {}{}{}", type,
                      type == 27 ? "room bits, else the list ends" : type == 24 ? "second array, else jump" : "second array, else the list ends", bit,
                      type == 24 ? fmt::format(" else +{:06X}", Load32(base, p + 8) - start) : std::string(), in));
      if (type == 24)
      {
        reach(Load32(base, p + 8));
      }
      break;
    }
    case 25:
    case 21: {
      const uint32_t t = Load32(base, p + 4);
      reach(t);
      if (!open.empty())
      {
        say(fmt::format("JUMP type {} to +{:06X}{}", type, t - start, in));
      }
      break;
    }
    case 22:
    case 41: {
      std::string t;
      for (uint32_t k = 8; k + 4 <= size && k < 8 + 4 * 16; k += 4)
      {
        const uint32_t to = Load32(base, p + k);
        reach(to);
        t += fmt::format(" +{:06X}", to - start);
      }
      say(fmt::format("JUMP TABLE type {} ({}):{}{}", type, type == 22 ? "by renderer mode" : "by a flag byte", t, in));
      break;
    }
    case 29:
      if (p + size > list_far)
      {
        say("END of the list");
        ended = true;
      }
      break;
    default:
      break;
    }
    p += size;
  }
  REXLOG_INFO("pdz_pt_list: model {:08X} list at {:08X}: {} commands, {} bytes{}; blocks {} (inside another block {}), single parts {} "
              "(outside a block {}, in their own room's block {}, in ANOTHER room's block {}), draws without a bit {}, multi-part draws {}; "
              "tests of the second array {} + {}, room-bit list ends {}, tests inside a block {}; jumps {} + {}, jump tables {} + {}, mask ends {}, ends {}",
              model, start, n, p - start, ended ? "" : " (NOT walked to its end)", counts[23], nested_blocks, counts[50], parts_top, parts_same, parts_other,
              counts[1], counts[46], counts[24], counts[28], counts[27], cond_in, counts[25], counts[21], counts[22], counts[41], counts[26], counts[29]);
  std::string pb;
  for (const auto &[bit, cnt] : part_bits)
  {
    if (pb.size() < 6000)
    {
      pb += fmt::format(" {}x{}", bit, cnt);
    }
  }
  REXLOG_INFO("pdz_pt_list: single parts by bit ({} bits):{}", part_bits.size(), pb);
}
// (Fri 18 Dec, item 5, testing, read only) Rare's part table of the level model and its room list, with Rare's own bit for each
static void PtDumpParts(const uint8_t *base, uint32_t model)
{
  constexpr uint32_t kMaskTableW = 0x82D341B8;
  const uint32_t bits = g_pt_bits_from;
  auto shown = [&](uint32_t b) { return IsGuestPointer(bits) && b < 65536u && (base[bits + (b >> 3)] & base[kMaskTableW + (b & 7)]) != 0; };
  auto lf = [&](uint32_t a) { const uint32_t v = Load32(base, a); float f; std::memcpy(&f, &v, 4); return f; };
  const uint32_t parts = IsGuestPointer(model) && pdz::guestmem::Ok(base, model + 48, 4) ? Load32(base, model + 48) : 0;
  if (IsGuestPointer(parts) && pdz::guestmem::Ok(base, parts, 8))
  {
    const uint32_t n = Load32(base, parts), part = Load32(base, parts + 4);
    REXLOG_INFO("pdz_pt_parts: the level model's part table: {} parts at {:08X}; Rare's bits at {:08X}", n, part, bits);
    for (uint32_t i = 0; i < n && i < 1200 && IsGuestPointer(part) && pdz::guestmem::Ok(base, part + i * 96, 96); ++i)
    {
      const uint32_t r = part + i * 96;
      std::string hex;
      for (uint32_t k = 4; k < 80; k += 4)
      {
        hex += fmt::format("{:08X} ", Load32(base, r + k));
      }
      REXLOG_INFO("pdz_pt_parts: part {} '{}' bit {} shown {} | centre {:.0f} {:.0f} {:.0f} radius {:.0f} | {}", i, PtGuestName(base, Load32(base, r)),
                  Load32(base, r + 8), shown(Load32(base, r + 8)) ? 1 : 0, lf(r + 80), lf(r + 84), lf(r + 88), lf(r + 92), hex);
    }
  }
  const uint32_t tables = Load32(base, 0x82D6BFD8u + 12);
  const uint32_t level = IsGuestPointer(tables) ? Load32(base, tables + 16) : 0;
  const uint32_t rooms = IsGuestPointer(level) ? Load32(base, level + 4) : 0;
  if (IsGuestPointer(rooms))
  {
    const uint32_t count = (uint32_t(base[rooms + 68]) << 8) | base[rooms + 69];
    const uint32_t list = Load32(base, rooms + 64);
    REXLOG_INFO("pdz_pt_parts: tables {:08X}: +20 {:08X} +24 {:08X} (their +12: {:08X} {:08X})", tables, Load32(base, tables + 20), Load32(base, tables + 24),
                IsGuestPointer(Load32(base, tables + 20)) ? Load32(base, Load32(base, tables + 20) + 12) : 0,
                IsGuestPointer(Load32(base, tables + 24)) ? Load32(base, Load32(base, tables + 24) + 12) : 0);
    for (uint32_t i = 0; i < count && i < 1200 && IsGuestPointer(list); ++i)
    {
      const uint32_t room = Load32(base, list + 4 * i);
      if (!IsGuestPointer(room) || !pdz::guestmem::Ok(base, room, 96))
      {
        continue;
      }
      REXLOG_INFO("pdz_pt_parts: room {} bit {} shown {} | box {:.0f} {:.0f} {:.0f} .. {:.0f} {:.0f} {:.0f} | +48 {:08X} +52 {:08X} +56 {:08X} +60 {:08X} +64 {:08X} "
                  "+68 {:08X} +72 {:08X} +80 {:08X}",
                  i, Load32(base, room + 76), shown(Load32(base, room + 76)) ? 1 : 0, lf(room + 4), lf(room + 8), lf(room + 12), lf(room + 16), lf(room + 20),
                  lf(room + 24), Load32(base, room + 48), Load32(base, room + 52), Load32(base, room + 56), Load32(base, room + 60), Load32(base, room + 64),
                  Load32(base, room + 68), Load32(base, room + 72), Load32(base, room + 80));
    }
  }
}
// (testing) the tests answered "visible" for an added room in one drawer call of the level
static void PtForceLogWrite(uint32_t mode, uint32_t draws)
{
  struct Row
  {
    PtForceNote n;
    uint32_t count = 0;
  };
  std::vector<Row> rows;
  for (const PtForceNote &n : g_pt_force_notes)
  {
    auto it = std::find_if(rows.begin(), rows.end(), [&](const Row &r) {
      return r.n.bit == n.bit && r.n.outer_bit == n.outer_bit && r.n.kind == n.kind && r.n.why == n.why && r.n.capture_only == n.capture_only &&
             r.n.answered == n.answered && r.n.tags == n.tags;
    });
    if (it == rows.end())
    {
      rows.push_back(Row{n, 1});
    }
    else
    {
      ++it->count;
    }
  }
  std::string bits;
  for (size_t i = 0; i < g_pt_call_bits.size() && i < 48; ++i)
  {
    bits += fmt::format(" {}", g_pt_call_bits[i]);
  }
  uint32_t real = 0;
  for (const Row &r : rows)
  {
    real += r.n.answered && !r.n.capture_only ? r.count : 0u;
  }
  REXLOG_INFO("pdz_pt_force: drawer call mode {} frame {}: {} draws recorded, {} added bits:{}{} | {} tests answered 'visible', {} kinds, "
              "{} of them NOT marked capture-only (drawn for real)",
              mode, pdz::shadow::RecordFrame(), draws, g_pt_call_bits.size(), bits, g_pt_call_bits.size() > 48 ? " ..." : "", g_pt_force_notes.size(),
              rows.size(), real);
  uint32_t lines = 0;
  for (const Row &r : rows)
  {
    if ((r.n.why == 0 && r.n.capture_only && r.n.answered) || lines >= 80)
    {
      continue; // (the ordinary case: an added room's own test, marked)
    }
    ++lines;
    REXLOG_INFO("pdz_pt_force:   bit {} x{}: {} test, {}{}; capture-only {}, marks {:04X}, answered {}", r.n.bit, r.count,
                r.n.kind == 1 ? "block" : "part",
                r.n.why == 1 ? "INSIDE a marked block" : r.n.why == 2 ? "a block with NO END after it" : r.n.why == 3 ? "in a drawer call INSIDE the level's" : r.n.why == 4 ? "INSIDE an UNMARKED block of another room (Rare's own)" : "marked by its own hook",
                r.n.why == 1 ? fmt::format(" of bit {}", r.n.outer_bit) : std::string(), r.n.capture_only ? 1 : 0, r.n.tags, r.n.answered ? 1 : 0);
  }
}

namespace pdz::native::pt
{
  // (Sun 13 Dec, testing: pdz_pt_obj_near_log_Sun13Dec) the level drawer's state at a recorded draw
  uint32_t PtDebugState() { return std::min<uint32_t>(uint32_t(g_drawer_depth), 255u) | (g_pt_call ? 0x100u : 0u) | (std::min<uint32_t>(uint32_t(g_pt_call_depth), 15u) << 12); }
  uint32_t PtDebugBlockEnd() { return g_pt_block_end; }
  uint32_t PtDebugBlockBit() { return g_pt_block_bit; }
  int32_t NearSlotNow(); // pt_objects_Thu03Dec.cpp (testing)

} // namespace pdz::native::pt

REX_HOOK_RAW(sub_82710CC0)
{
  // (Sun 13 Dec) how deep this call of the drawer is (the level's marks hold only in the level's own call)
  struct DrawerDepth
  {
    DrawerDepth() { ++g_drawer_depth; }
    ~DrawerDepth() { --g_drawer_depth; }
  } drawer_depth;
  // (Sat 5 Dec, testing) the frame census: which model these draws are of
  struct CensusModel
  {
    uint32_t was = pdz::native::manga::g_census_model;
    ~CensusModel() { pdz::native::manga::g_census_model = was; }
  } census_model;
  pdz::native::manga::g_census_model = (ctx.r3.u32 & ~1u) | (PtLevelModel(base, ctx.r3.u32) ? 1u : 0u);
  if (pdz::native::manga::g_census_model & 1u)
  {
    pdz::native::manga::g_census_model &= ~8u;
    PtPaneBits(base, ctx.r3.u32); // (Wed 16 Dec, B5)
  }
  if (pdz::native::pt::CharNamesWanted() && !(pdz::native::manga::g_census_model & 1u))
  {
    // (Tue 8 Dec, TRACK B, the character materials census and table) Rare's name of this model (its asset's, at +44), once
    // a model: the first-person hands and gun have no pool slot to be named by. Read only
    static std::unordered_set<uint32_t> s_named;
    const uint32_t model = ctx.r3.u32 & ~7u;
    if (s_named.size() < 8192 && s_named.insert(model).second)
    {
      std::string name;
      if (pdz::guestmem::Ok(base, model + 44, 128) && std::memcmp(base + model + 44, "aid_", 4) == 0)
      {
        const char *c = reinterpret_cast<const char *>(base + model + 44);
        for (size_t k = 0; k < 120 && c[k] >= 32 && c[k] < 127; ++k)
        {
          name.push_back(c[k]);
        }
      }
      if (!name.empty())
      {
        pdz::native::pt::CharCensusName(model, name);
      }
    }
  }
  const PartsSwap parts_swap = SeeAllParts(base, ctx.r3.u32);
  struct RestoreParts
  {
    uint8_t *base;
    PartsSwap swap;
    ~RestoreParts()
    {
      if (swap.bits)
      {
        *reinterpret_cast<uint32_t *>(base + kVisibleBits) = _byteswap_ulong(swap.bits);
      }
      if (swap.rects)
      {
        *reinterpret_cast<uint32_t *>(base + kUseRects) = swap.rects_value;
      }
      if (swap.pt_bits)
      {
        g_pt_call = false;
        g_pt_call_scan = false;
        g_pt_block_end = 0;
        g_pt_block_bit = 0xFFFFFFFFu;
        g_pt_outer_n = 0;
        g_st_n = 0;
        g_pt_force_ok = false;
        pdz::native::manga::g_capture_only = false;
        pdz::native::manga::g_pt_tags = 0;
        g_pt_call_bits.clear();
      }
    }
  } restore_parts{base, parts_swap};
  // (Sun 13 Dec, testing, pdz_pt_force_log_Sun13Dec)
  bool force_log = false;
  const uint32_t force_log_mode = Load32(base, kRenderMode), force_log_head = pdz::shadow::RecordHead();
  if (parts_swap.pt_bits)
  {
    static int32_t s_force_log = 0;
    const int32_t want = REXCVAR_GET(pdz_pt_force_log_Sun13Dec);
    if (want != s_force_log)
    {
      s_force_log = want;
      g_pt_force_log_calls = 12;
      PtDumpList(base, ctx.r3.u32);
      PtDumpParts(base, ctx.r3.u32);
    }
    if (g_pt_force_log_calls)
    {
      force_log = true;
      g_pt_force_notes.clear();
    }
  }
  static bool first = true;
  if (first && REXCVAR_GET(pdz_transparency_trace_frame) > 0)
  {
    first = false;
    REXLOG_INFO("pdz_transwater: sub_82710CC0 hooked; frame counter now {}", Frame(base));
  }
  // (Fri 4 Dec, part 4) full path tracing: the level's own draws into Rare's shadow map carry a mark (kTagScan without
  // kTagRoom): some of them are pieces only the shadow map has (native_fx_rt_Tue01Dec.cpp)
  struct ShadowTag
  {
    bool on = false;
    ~ShadowTag()
    {
      if (on)
      {
        if (g_pt_base_tags)
        {
          g_pt_base_tags = 0;
          g_pt_call = false;
          g_pt_block_end = 0;
          g_pt_block_bit = 0xFFFFFFFFu;
          g_pt_outer_n = 0;
          g_st_n = 0;
          g_pt_force_ok = false;
          pdz::native::manga::g_capture_only = false;
          g_pt_call_bits.clear();
        }
        pdz::native::manga::g_pt_tags = 0;
      }
    }
  } shadow_tag;
  if (!parts_swap.pt_bits && !g_pt_call && pdz::native::pt::StaticLevelOn() && base[kInReflection] == 0 && PtLevelModel(base, ctx.r3.u32))
  {
    const uint32_t mode = Load32(base, kRenderMode);
    if (mode != 0 && mode != 1 && mode != 7 && mode != 8)
    {
      shadow_tag.on = true;
      pdz::native::manga::g_pt_tags = pdz::native::manga::kTagScan;
      // the frames in which the renderer gathers them: every room of the level, also the ones Rare leaves out of this view's
      // shadow map (their draws are taken for the traced scene only and draw nothing)
      // (Sat 5 Dec, part 6: the crash at the start of a second level) the kept room list is the last level's until the main
      // view's first drawer call of the new one renews it (PtScanStep); a shadow pass can come first, and the old list's
      // memory is freed by then. Only while the level's list now is the kept one.
      if (pdz::native::pt::CastersWanted() && g_scan.count > 1 && g_scan.count <= 4096 && IsGuestPointer(g_scan.list) && PtScanIsNow(base))
      {
        const uint32_t bits = Load32(base, kVisibleBits);
        g_pt_call_bits.clear();
        for (uint32_t i = 1; IsGuestPointer(bits) && i < g_scan.count; ++i)
        {
          const uint32_t room = Load32(base, g_scan.list + 4 * i);
          const uint32_t b = IsGuestPointer(room) ? Load32(base, room + 76) : 0xFFFFFFFFu;
          if (b < 0x80000u && !(base[bits + (b >> 3)] & base[0x82D341B8u + (b & 7)]))
          {
            g_pt_call_bits.push_back(b);
          }
        }
        g_pt_base_tags = pdz::native::manga::kTagScan;
        g_pt_call = true;
        g_pt_call_depth = g_drawer_depth;
        g_pt_call_scan = false;
        g_pt_block_end = 0;
        g_st_n = 0;
      }
      static uint32_t s_modes = 0;
      if (mode < 32 && !(s_modes & (1u << mode)))
      {
        s_modes |= 1u << mode;
        REXLOG_INFO("pdz_pt_full: the level's own draws in renderer mode {} are marked as shadow casters", mode);
      }
    }
  }
  const bool t = Tracing(base);
  const int seq = t ? ++g_seq : 0;
  if (t)
  {
    // The native renderer draws inline with the record thread off (PDZ_PLAY_TRACE.bat), so the frame trace's draw
    // lines between this line and its "ends" line are this call's draws.
    REXLOG_INFO("pdz_transwater: #{} mesh sub_82710CC0 r3 {:08X} r4 {:08X} r5 {:08X} r6 {:08X} | {}", seq, ctx.r3.u32,
                ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, Callers(ctx, base));
  }
  // Tue 1 Dec: the manga look round 2 tags the draws of this call with Rare's drawable instance (off: one test)
  const bool manga_tag = pdz::native::manga::TagsOn();
  if (manga_tag)
  {
    pdz::native::manga::MeshCallBegin(ctx, base);
  }
  const int32_t near_slot = pdz::native::pt::NearSlotNow(); // (Sun 13 Dec, testing: pdz_pt_obj_near_log_Sun13Dec)
  const uint32_t near_head = near_slot >= 0 ? pdz::shadow::RecordHead() : 0u;
  const uint32_t near_r3 = ctx.r3.u32, near_r4 = ctx.r4.u32, near_r5 = ctx.r5.u32, near_r6 = ctx.r6.u32;
  const uint32_t near_bits = near_slot >= 0 ? Load32(base, kVisibleBits) : 0u, near_mode = near_slot >= 0 ? Load32(base, kRenderMode) : 0u;
  const uint32_t near_rects = near_slot >= 0 ? Load32(base, kUseRects) : 0u, near_refl = near_slot >= 0 ? base[kInReflection] : 0u;
  __imp__sub_82710CC0(ctx, base);
  if (near_slot >= 0)
  {
    REXLOG_INFO("pdz_pt_near: drawer call for slot {}: model {:08X} r4 {:08X} r5 {:08X} r6 {:08X} mode {} reflection {} | parts swap bits {:08X} rects {} pt_bits {} | "
                "visible bits {:08X} use rects {:08X} | level call {} | {} draws recorded",
                near_slot, near_r3, near_r4, near_r5, near_r6, near_mode, near_refl, parts_swap.bits, parts_swap.rects ? 1 : 0, parts_swap.pt_bits ? 1 : 0, near_bits,
                near_rects, g_pt_call ? 1 : 0, pdz::shadow::RecordHead() - near_head);
  }

  if (manga_tag)
  {
    pdz::native::manga::MeshCallEnd();
  }
  if (force_log)
  {
    g_pt_force_log_calls -= g_pt_force_log_calls ? 1u : 0u;
    PtForceLogWrite(force_log_mode, pdz::shadow::RecordHead() - force_log_head);
    g_pt_force_notes.clear();
  }
  if (t)
  {
    REXLOG_INFO("pdz_transwater: #{} mesh ends", seq);
  }
}

REX_HOOK_RAW(sub_826216D0)
{
  static bool first = true;
  if (first && REXCVAR_GET(pdz_transparency_trace_frame) > 0)
  {
    first = false;
    REXLOG_INFO("pdz_transwater: sub_826216D0 hooked; frame counter now {}", Frame(base));
  }
  const bool t = Tracing(base);
  if (t)
  {
    REXLOG_INFO("pdz_transwater: #{} GLOW PASS begins sub_826216D0 r3 {:08X} r4 {:08X} | {}", ++g_seq, ctx.r3.u32,
                ctx.r4.u32, Callers(ctx, base));
  }
  __imp__sub_826216D0(ctx, base);
  if (g_held.pending)
  {
    ++g_flushed;
    RunHeldGlows(ctx, base, "the stage's end: no second water layer this frame");
  }
  if (t)
  {
    REXLOG_INFO("pdz_transwater: #{} GLOW PASS ends", ++g_seq);
  }
}

// Step 4's bucket: the held glows right after it.
namespace pdz::reflview
{
  void OnReflectionBucket(PPCContext &ctx, uint8_t *base); // reflection_own_view_Wed25Nov.cpp
}

REX_HOOK_RAW(sub_82622510)
{
  if (base[kInReflection] != 0)
  {
    pdz::reflview::OnReflectionBucket(ctx, base); // Wed 25 Nov: the reflection's own visible set / its log
  }
  const uint32_t lr = uint32_t(ctx.lr);
  const bool t = Tracing(base);
  if (t)
  {
    REXLOG_INFO("pdz_transwater: #{} BUCKET sub_82622510 from {:08X} begins", ++g_seq, lr);
  }
  __imp__sub_82622510(ctx, base);
  if (t)
  {
    REXLOG_INFO("pdz_transwater: #{} BUCKET from {:08X} ends", ++g_seq, lr);
  }
  if (lr == kWaterLayer2Return && g_held.pending)
  {
    RunHeldGlows(ctx, base, "after the second water layer");
  }
}

REX_HOOK_RAW(sub_82603AC0)
{
  if (uint32_t(ctx.lr) == kGlowCallReturn && FixOn(base) && !g_held.pending)
  {
    const uint64_t *regs[8] = {&ctx.r3.u64, &ctx.r4.u64, &ctx.r5.u64, &ctx.r6.u64,
                               &ctx.r7.u64, &ctx.r8.u64, &ctx.r9.u64, &ctx.r10.u64};
    for (int i = 0; i < 8; ++i)
    {
      g_held.r[i] = *regs[i];
    }
    g_held.pending = true;
    if (Tracing(base))
    {
      REXLOG_INFO("pdz_transwater: #{} GLOWS held for after the second water layer", ++g_seq);
    }
    return;
  }
  const bool t = Tracing(base);
  if (t)
  {
    REXLOG_INFO("pdz_transwater: #{} GLOWS begin sub_82603AC0 r3 {:08X} r4 {:08X} r5 {:08X} | {}", ++g_seq, ctx.r3.u32,
                ctx.r4.u32, ctx.r5.u32, Callers(ctx, base));
  }
  __imp__sub_82603AC0(ctx, base);
  if (t)
  {
    REXLOG_INFO("pdz_transwater: #{} GLOWS end", ++g_seq);
  }
}

// Water loop (0.9.2; pdz_fix_water_loop, on by default, Insert toggles it; the fix itself is in the native renderer).
// Rare's water animations are stacks of frames (Nightclub's sea: 16 ripple normal maps, DXN 128x128x16; the
// caustics: DXT1 256x256x32) played as loops: the layer coordinate (the sea: VS c35.w) moves with the clock and Rare
// wraps it by 1.0 every few seconds (the sea: 0.25 a second, every 4 s). The fetch constants say repeat on the layer
// axis, but the renderer clamped a stacked texture's layer to the first / last layer (as the SDK does), so at each
// wrap the animation froze for a moment and then jumped back: the snap seen on the sea, the pool, the caustics
// and running water (draw dump of the harbour, 7 Nov: the layer coordinate is the only constant that jumps). The fix
// (native_draw.cpp WaterLoopMask, native_hlslfix.h pdzTfetch3DS): those slots' layers wrap (the last blends into the
// first), so w and w - 1 read the same. Rare's data and the emulator are untouched. Earlier tries: Rare's wave phase
// scale 0.98 -> 1.0 (no visible change, dropped); a +64 mark on the sea's texture matrix only (replaced by the
// per-fetch rule, which covers every such stack).

namespace pdz::transwater
{
  // pdz_trace_on_mark (native_present.cpp): trace these game frames once.
  void TraceFrame(uint32_t frame, uint32_t count)
  {
    g_target_count = count ? count : 1u;
    g_target = frame;
    g_frame = 0;
  }

  uint32_t CurrentFrame(const uint8_t *base) { return Frame(base); }
} // namespace pdz::transwater

// F1 (bind_transparency_water_ab) and its on-screen label. The TU3 build doesn't compile live_toggles.cpp (its A/B
// keys aren't ported), so the key and the label live here; OnCreateDialogs calls Init (perfectdarkzerorecomp_app.h).
namespace
{
  using LabelClock = std::chrono::steady_clock;
  std::mutex g_label_mutex;
  std::string g_label;
  LabelClock::time_point g_label_until;

  class LabelDialog final : public rex::ui::ImGuiDialog
  {
  public:
    explicit LabelDialog(rex::ui::ImGuiDrawer *drawer) : ImGuiDialog(drawer) {}

  protected:
    void OnDraw(ImGuiIO &io) override
    {
      std::string text;
      {
        std::lock_guard<std::mutex> lock(g_label_mutex);
        if (LabelClock::now() >= g_label_until)
        {
          return;
        }
        text = g_label;
      }
      ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.20f), ImGuiCond_Always,
                              ImVec2(0.5f, 0.0f));
      ImGui::SetNextWindowBgAlpha(0.75f);
      constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                          ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                                          ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
      if (ImGui::Begin("##pdz_transwater_label", nullptr, kFlags))
      {
        ImGui::TextUnformatted(text.c_str());
      }
      ImGui::End();
    }
  };
  std::unique_ptr<LabelDialog> g_dialog;
} // namespace

namespace pdz::transwater
{
  void ShowStatus(const std::string &text, int seconds)
  {
    REXLOG_INFO("pdz_transwater: label: {}", text);
    std::lock_guard<std::mutex> lock(g_label_mutex);
    g_label = text;
    g_label_until = LabelClock::now() + std::chrono::seconds(seconds);
  }

  void Init(rex::ui::ImGuiDrawer *drawer)
  {
    g_dialog = std::make_unique<LabelDialog>(drawer);
    rex::ui::RegisterBind("bind_transparency_water_ab", "F1",
                          "Switch the transparency vs water fix (pdz_fix_transparency_water) on/off (A/B)", []
                          {
      static auto last = LabelClock::time_point{};
      const auto now = LabelClock::now();
      if (now - last < std::chrono::milliseconds(300))
      {
        return; // a held key repeats
      }
      last = now;
      const bool on = !REXCVAR_GET(pdz_fix_transparency_water);
      REXCVAR_SET(pdz_fix_transparency_water, on);
      ShowStatus(on ? std::string("Transparency vs water fix ON (glows in front of the water)")
                    : std::string("Transparency vs water fix OFF (Rare's original order)"),
                 3); });
    rex::ui::RegisterBind("bind_water_loop_ab", "Insert",
                          "Switch the water animation loop fix (pdz_fix_water_loop) on/off (A/B)", []
                          {
      static auto last = LabelClock::time_point{};
      const auto now = LabelClock::now();
      if (now - last < std::chrono::milliseconds(300))
      {
        return; // a held key repeats
      }
      last = now;
      const bool on = !REXCVAR_GET(pdz_fix_water_loop);
      REXCVAR_SET(pdz_fix_water_loop, on);
      ShowStatus(on ? std::string("Water loop fix ON (water animations loop smoothly)")
                    : std::string("Water loop fix OFF (water animations jump back every few seconds)"),
                 3); });
  }
} // namespace pdz::transwater

namespace pdz::reflview
{
  int Mode(const uint8_t *base) { return ReflectionMode(base); }
} // namespace pdz::reflview
