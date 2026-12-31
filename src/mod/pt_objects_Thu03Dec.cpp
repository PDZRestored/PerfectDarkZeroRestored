// Full path tracing: Rare's model objects in the traced scene (Thu 3 Dec 2026). Two things, both off unless full
// path tracing is on:
//
// 1. STATIC OBJECTS (pdz_pt_full_static_objects_Thu03Dec). Rare draws a level's rooms as one model of "world parts"
//    and nearly everything else (walls, lanterns, crates, doors, characters: about 1,000 draws a frame at the Mansion)
//    as model instances from a pool of 2,500 (0x82E75160, 0x200 bytes each), through the object renderer sub_824119A0.
//    The per-frame commit sub_82411438 keeps a word of dirty flags per instance (0x82D73900 + 8 i + 4: 0x1 the world
//    matrix was written, 0x2 the bones, 0x4 either, a frame longer). An instance whose flags stay clear for a number
//    of frames does not move: its draws are marked for the native renderer, which takes its triangles once into the
//    static level scene (world space, its own acceleration structure) and from then on leaves its per-frame capture
//    out, so the object stays in the traced scene when Rare stops drawing it (behind the camera, in another room).
//    When it moves again (a door opens), is freed or its slot gets another asset, the renderer is told to drop it and
//    it goes back to the per-frame scene until it has settled
//    (each change bumps a per-slot number that travels with the marked draws; the renderer drops what it holds under
//    an older number).
//
// 2. THE PLAYER'S OWN BODY in first person (pdz_pt_full_player_body_Thu03Dec). In first person the game draws only
//    the first-person arms and gun; the player's full model (body and head) is hidden from her own view by a per-view
//    mask: the player's render preparation sub_825A8688 writes, for each of her instances and the current buffer slot,
//    one byte (0x82D73900 + 8 i: the byte of the slot at 0x82FBE3C0): bits 0-3 "drawn in view n", bits 4-7 "casts a
//    shadow in view n". In first person body and head keep their shadow bits (the sun's shadow map draws them: her
//    skeleton is posed all the time) and lose their main bits.
//    (Fri 4 Dec, part 3) NOTHING IS WRITTEN INTO THE GAME'S MEMORY ANY MORE. Thursday's build set the main bit in
//    Rare's own table (and, with static objects on, the main bit of every shadow caster outside the picture). Now the
//    object renderer's own loop is hooked where it has just loaded an instance's mask word into a register
//    (82411B84): in a main pass the register gets the main bit when Rare left it clear but kept the shadow bit, so the
//    renderer lists the instance for this pass, and its draws are marked "capture only": the native renderer takes
//    their triangles into the traced scene and draws no pixel. Rare's table, which the game thread reads, is
//    untouched. Reflection, shadow and bounce rays see her; rays from the eye do not.
//
// Rare's own models and animation, exactly as it poses them; nothing is drawn by us.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/runtime.h>

#include "guest_readable_Sat21Nov.h"
#include "render/native/native_manga_tag_Tue01Dec.h"

REXCVAR_DEFINE_BOOL(pdz_pt_full_static_objects_Thu03Dec, true, "Render",
                    "Full path tracing: Rare's model objects that do not move (walls, lanterns, furniture, doors at rest) "
                    "are kept in the static level scene once seen, so they light, shadow and reflect whatever the camera "
                    "sees; an object that moves goes back to the per-frame scene until it rests. Off = every object is "
                    "gathered each frame it is drawn (the first build's way)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_full_static_objects_still_frames_Thu03Dec, 30, "Render",
                     "Full path tracing: frames an object must stay unmoved before it joins the static level scene")
    .range(2, 2000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_shadow_casters_Thu03Dec, true, "Render",
                    "Full path tracing: every object Rare picks as a shadow caster for the view is in the traced scene, "
                    "also when the view itself does not show it (behind the camera, above the picture: a roof, a guard "
                    "behind you). Rare draws such an object into its shadow map only; here it is drawn for the traced "
                    "scene only (no pixel). Off = only what the picture shows and what was seen before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_player_body_Thu03Dec, true, "Render",
                    "Full path tracing: in first person the player's own full body (Rare's model, posed by Rare's "
                    "animation) is in the traced scene: she shows in reflections and casts her own shadow, and is not "
                    "drawn to the picture. Off = only the first-person view, as in the first build")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_one_jo_Sun06Dec, true, "Render",
                    "Full path tracing: there is only one Jo in the picture. Her body (and the gun in its hands) that the trace adds is "
                    "never drawn to the picture, also in a frame where tracing is switched on or off or a second camera comes or goes "
                    "between the game choosing to draw it and drawing it; it is seen only by shadows and by reflections that leave a "
                    "surface at least pdz_pt_body_refl_min_cm_Sun06Dec from the eye")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_body_refl_min_cm_Sun06Dec, 200, "Render",
                     "Full path tracing, with pdz_pt_one_jo_Sun06Dec: how far from the eye a reflecting surface must be for Jo's own body to "
                     "show in it (cm; the floor under her and a wall in front of her face show no second Jo)")
    .range(0, 2000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_player_model_Mon07Dec, false, "Render",
                    "Full path tracing (rebuild part 2): Jo's hidden body follows RTX Remix's player model rules in place of the "
                    "distance rule (pdz_pt_body_refl_min_cm_Sun06Dec): never seen from the eye, never by rays from the gun; "
                    "seen by every other ray at any distance: her shadow, the light she bounces, and every reflection (Remix: "
                    "mirror reflections always include the player model). Off = the distance rule")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_player_head_Thu03Dec, true, "Render",
                    "Full path tracing: with the player's body, her head too (off if her own head shadows the view)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// (Mon 7 Dec, TRACK B, step 1: the ghost gun)
REXCVAR_DEFINE_BOOL(pdz_pt_cover_gun_held_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item B: the pistol in Jo's hand turned from silver to black with a 13 degree turn in "
                    "cover): while Rare draws Jo herself (cover, third person) the gun in her hand is never taken for its first-person copy. "
                    "The rule for that copy (same model, within 1.5 m of the camera) met the held gun whenever the cover camera came "
                    "close: it lost Rare's shine and its traced reflection together. Off = f51")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hidden_items_glass_Sun13Dec, false, "Render",
                    "Full path tracing (Sun 13 Dec overnight, Fix 3: the riot shield's floating fragments at 340, the held item's floating "
                    "glass): Rare draws the first-person copy of a held item (the riot shield: pool slot 1487, the same model as the one in "
                    "Jo's hidden hands) through its ordinary object loop, not its first-person drawer, so it carried no first-person mark and "
                    "was captured into the traced scene where the level camera puts it (bigger, tilted): the glass pass mirrored the tube "
                    "lights in its clear plate. On: an object with the model of the item in her hidden hands, drawn by Rare within 1.5 m of "
                    "the camera, is a first-person piece (left out of the traced scene like the first-person gun; her hidden copy stays for "
                    "shadows and reflections). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_first_person_out_Tue15Dec, false, "Render",
                    "Full path tracing (Tue 15 Dec, item 5: the first-person lock; the RCP-90's floating glass). Rare marks the "
                    "instances of its first-person rig (the arms, the held gun) itself: bit 0x100 of the instance's flag word of the "
                    "view. Its object renderer hands such an instance to the first-person drawer in the main passes, but draws its "
                    "see-through pieces (the gun's glass) through the ordinary object loop, in the level's depth range: those were "
                    "taken as panes of the level's glass, one frame late (the glass that floats and lags). On: every draw of an "
                    "instance with Rare's first-person bit is a first-person piece, whatever pass draws it, and no first-person "
                    "piece is ever a pane, a blended piece, a glow card, a late piece or a kept object of the traced scene. Her "
                    "hidden third-person body and the gun in its hands stay (her shadow, her mirror image). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_first_person_lock_Tue15Dec, true, "Render",
                    "Full path tracing (Tue 15 Dec night; the RCP-90's floating glass): the see-through pieces of Jo's own held gun (Rare's own "
                    "first-person mark) are laid into the traced scene with the camera of the frame they are seen in, so the room's reflections "
                    "on them stay locked to the gun when she turns, walks or crouches. Before, they were placed with the last frame's camera and "
                    "hung behind the gun, and crouching changed which copy was used. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hidden_glass_Mon07Dec, false, "Render",
                    "Full path tracing: the glass on the gun in Jo's hidden third-person hands (its sight) counts as part of her hidden "
                    "body: mirrors and shadows see it, the camera never does. Before, it was taken for a pane of Rare's glass, and its "
                    "reflections were drawn in mid-air where her hidden gun is (the see-through ghost gun reflecting the neon). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_gun_glass_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec, TRACK B): the RCP-90's floating glass (the tester Tue 21:07 / 22:05). The glass on the gun "
                    "in Jo's hidden hands gets a piece of its own: every RCP-90 of a level shares one mesh, so another one (an enemy's, "
                    "one on the floor) overwrote her pane's 'hidden' mark and the camera saw her hidden magazine glass over the "
                    "first-person gun, its reflections drifting. Also: a draw of the first-person gun is never a pane of the level's "
                    "glass (Rare draws that glass on the gun itself, with the gun's own camera and motion). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_undrawn_objects_out_Sat12Dec, false, "Render",
                    "Full path tracing (Sat 12 Dec, the tester 04:06: the Datacore sun; in the recommended set): one of Rare's model objects "
                    "that the game counts as shown but its renderer never draws (Datacore's underwater sky dome: the sky is drawn "
                    "another way) leaves the traced scene's kept copy as soon as that is learnt: 8 frames inside the picture, shown, "
                    "and not one draw of it since it was made. Before, such an object was only no longer asked for; a copy taken "
                    "while it was outside the picture (the opening cutscene, about 2 starts in 5) stayed for the whole level, and "
                    "Datacore's sky dome then stood in every sun ray: no sea light on the dome room's walls. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_case_glass_Wed09Dec, false, "Render",
                    "(testing, Wed 9 Dec, TRACK B: the Mansion's display cases) Rare's program BB5F781F draws both Jo's straps and the "
                    "display cases' glass. Since 5 Dec every draw of it was taken into the traced scene as a solid piece cut by its "
                    "alpha (the strap fix), so the cases were solid in reflections and missing from the glass layer. With this, only a "
                    "piece first laid down depth-only (a strap) is taken that way; the cases stay panes of the traced glass. Also: a pane drawn "
                    "against the depth Rare rebuilds for its see-through layers (the colour target's size, 1216x640) is taken like one drawn "
                    "against the 1280x720 main depth (six glass programs at the Mansion failed that check). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_glass_depth_write_Wed09Dec, false, "Render",
                    "Full path tracing (Wed 9 Dec, TRACK B, item 3: the Mansion's display cases reflect nothing traced, so no laser "
                    "in them either): a pane of one of Rare's glass programs drawn WITH depth write (the cases) is a pane of the "
                    "traced glass pass like the others. Before, the glass pass took only panes drawn without depth write, and the "
                    "depth-writing ones went into the traced scene as solid pieces. Read at each draw. Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_jo_log_Mon07Dec, 0, "Debug",
                     "Full path tracing (testing): every N-th frame (0 = off), Jo's place, height and camera, and every model instance within "
                     "3 m of her that a main pass looks at: Rare's view mask, where it stands, and what the tracer does with it (her hidden "
                     "body / head / held gun, a hidden shadow caster, nothing); and each pane of glass taken from a draw of her hidden body")
    .range(0, 600)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_pickups_not_forced_Wed30Dec, true, "Render",
                    "Full path tracing, every level (Wed 30 Dec, the owner, Subway marks 28 to 34: body armour lying behind a wall shows "
                    "through it, in the threat detector as a green outline; live at the spot pdz_pt_full_shadow_casters_Thu03Dec false "
                    "took it away): body armour or a gun LYING IN THE LEVEL (by Rare's name for its model, 'scenegraph_xenonarmour_' or "
                    "'scenegraph_guns_', read once per slot and asset; not worn or held by a character, not in Jo's hands) is never "
                    "forced into Rare's passes as a hidden shadow caster. Everything else keeps that rule. Cost: such a pickup outside the "
                    "view throws no shadow and shows in no reflection until the game draws it. One log line per model left out "
                    "(pdz_pt_pickups_not_forced). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hidden_not_first_person_Wed30Dec, false /* (OFF: a lead read in the code, NOT shown: in two Subway starts at the owner's two spots no forced object carried the word) */, "Render",
                    "Full path tracing (Wed 30 Dec, the owner, Subway marks 28 to 34: the body armour's outline stands on a wall with path "
                    "tracing on, and pdz_pt_full_shadow_casters_Thu03Dec false hides it): an object Rare does not draw in the view is "
                    "listed for the traced scene alone (a hidden shadow caster). If its flag word of the view says first person (0x100 "
                    "set, 4 and 0x10 clear) Rare's object renderer does not draw it in the main pass but puts it on the first-person list, "
                    "whose draws are in the gun's own depth range and not marked for the trace alone: it came out in the picture through "
                    "every wall. With the switch such an object is not listed. Takes nothing from the picture Rare draws. Wherever path "
                    "tracing is on. OFF by default: the cause was not shown. Either way the log names each such object once "
                    "(pdz_pt_hidden_not_first_person), and the first four hidden shadow casters of each pass that are drawn without the "
                    "trace-only mark (pdz_pt_hidden_draw)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_obj_near_log_Sun13Dec, 0, "Debug",
                     "Full path tracing (testing, Sun 13 Dec): each new value N > 0 logs, for the next 3 frames, every model object "
                     "within N cm of the camera that a main pass looks at (slot, asset, place, Rare's view mask, what the trace makes "
                     "of it), the object word its draws are given, and every recorded draw that carries a near object's word")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_full_objects_log_Thu03Dec, false, "Debug",
                    "Full path tracing (testing): a line every 120 frames: objects in use, unmoved, marked for the static "
                    "scene; the player's body and head instances, their view masks and how many of their draws were marked")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_INT32(pdz_pt_obj_why_log_Sat19Dec, 0, "Debug",
                     "Full path tracing (testing, Sat 19 Dec night, log only): each new value > 0 logs once every one of Rare's model objects in "
                     "use that the kept scene does NOT hold, with the reason; and from then on one line for each object the kept scene takes or "
                     "loses (slot, model, place, how long it has existed)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (Wed 23 Dec, FIXES item 6; asked Fri 18 Dec as G3 and again Tue 22 Dec under this name)
REXCVAR_DEFINE_BOOL(pdz_pt_add_lanterns_Tue22Dec, true, "Render",
                    "Full path tracing: where the level's light table has an [[added_lantern]] row (an alcove Rare lit with a "
                    "lantern's light and left empty: five on the Bridge), Rare's own lantern model of that level stands there. "
                    "Look only: a model instance with no prop behind it, so there is nothing to walk into, shoot or hear and "
                    "nothing for the AI; Rare's renderer lists it only while path tracing is on. Off = the alcoves stay empty")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace pdz::native::pt::data
{
  // native_pt_data_Mon07Dec.cpp: the active level's [[added_lantern]] rows (x y z, yaw or NaN) and a number that changes with them
  uint32_t AddedLanternsVersion();
  std::vector<std::array<float, 4>> AddedLanternRows();
} // namespace pdz::native::pt::data
REX_EXTERN(sub_82410A60); // Rare's own: (model data, 0, 10) -> a new model instance (as counter_op_dress.cpp calls it)
REX_EXTERN(sub_827736E0); // Rare's own: (&slot state, -2) releases a model-instance pool slot (freed by the next commit)

namespace pdz::native::pt
{
  // native_pt_Wed02Dec.cpp
  bool FullOn();
  bool Recommended(); // pdz_pt_recommended (Mon 7 Dec)
  bool Recommended(const char *name); // (Wed 9 Dec) one switch's share of it
  bool StaticLevelOn();
  bool StaticFull();
  bool HiddenItemsGlassOn();          // (Sun 13 Dec overnight, Fix 3; defined below)
  bool FirstPersonOutOn();            // (Tue 15 Dec, item 5; defined below)
  bool FirstPersonLockOn();           // (Tue 15 Dec night, 3.1; defined below)
  bool TuePresetFirstPerson();        // (native_pt_Wed02Dec.cpp: its place in the Rare-first preset)
  bool ObjectInScene(uint32_t index);  // the renderer has this pool slot's object in the static scene
  void ObjectChanged(uint32_t index);  // the slot's object moved, was freed or replaced: its number of changes goes up
                                       // (the renderer drops a kept object whose number is not the current one)
  uint32_t ObjectEpoch(uint32_t index); // that number (8 bits)
  uint32_t SlotToDescribe(uint32_t n);  // (Sat 12 Dec, testing: the sun chain log) a pool slot + 1 to describe in the log, or 0
  // (Tue 8 Dec, TRACK B, testing tool: pdz_pt_char_census_Tue08Dec) the character materials census
  bool CharCensusOn();
  bool CharNamesWanted();
  const std::string &SayProgram(); // (Fri 18 Dec night, testing)
  void CharCensusName(uint32_t slot, const std::string &name);
  bool PersonRuleOn(); // (Wed 16 Dec, part C)
} // namespace pdz::native::pt

REX_EXTERN(__imp__sub_824119A0); // the object renderer
REX_EXTERN(__imp__sub_82411438); // the instance pool's per-frame commit
REX_EXTERN(__imp__sub_82627DE8); // the per-view visibility pass over a room's objects (game thread)
REX_EXTERN(__imp__sub_826282A0); // the same for a room the view does not reach
REX_EXTERN(__imp__sub_82628568); // the same for one object that stands in no room
REX_EXTERN(__imp__sub_82627CC8); // "is this object drawn at all" (called by it for every object its own test passes)
REX_EXTERN(__imp__sub_82412388);

namespace
{
  constexpr uint32_t kPlayer1 = 0x82E3C3E4;   // player 1's character
  constexpr uint32_t kPool = 0x82E75160;      // the model-instance pool
  constexpr uint32_t kSlots = 2500, kInstance = 0x200;
  constexpr uint32_t kState = 0x82D70E80;     // a word a slot: 4 free, bit 0 in use
  constexpr uint32_t kTable = 0x82D73900;     // 8 bytes a slot: +0 the view masks (a byte a buffer slot), +4 dirty flags
  constexpr uint32_t kSlot = 0x82FBE3C0;      // the buffer slot being written
  constexpr uint32_t kRenderMode = 0x82E22554;
  constexpr uint32_t kBody = 72, kHead = 4104;

  inline uint32_t L32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return _byteswap_ulong(v);
  }
  // (Fri 4 Dec, part 4) Where an instance stands: its world matrix and its first bone (the buffer slot being read). Rare's
  // "changed" flags miss an instance posed through another one's matrices (a guard's head).
  uint64_t Pose(const uint8_t *base, uint32_t inst)
  {
    uint64_t h = 1469598103934665603ull;
    const uint32_t slot = L32(base, kSlot) & 1u;
    for (const uint32_t at : {inst + 40 + 4 * slot, inst + 60 + 4 * slot})
    {
      const uint32_t p = L32(base, at);
      if (p >= 0x10000u && p < 0xFFFF0000u)
      {
        uint64_t w[8];
        std::memcpy(w, base + p, sizeof(w));
        for (const uint64_t v : w)
        {
          h = (h ^ v) * 1099511628211ull;
        }
      }
    }
    return h;
  }
  // (part 5) all its bones (0: none, or not to be read): Rare may write the same bones again every frame
  uint64_t Bones(const uint8_t *base, uint32_t inst, uint32_t asset)
  {
    const uint32_t slot = L32(base, kSlot) & 1u, p = L32(base, inst + 60 + 4 * slot);
    const uint32_t n = pdz::guestmem::Ok(base, asset, 12) ? L32(base, asset + 8) : 0;
    if (n == 0 || n > 256 || !pdz::guestmem::Ok(base, p, 64 * n))
    {
      return 0;
    }
    uint64_t h = 1469598103934665603ull;
    for (uint32_t i = 0; i < 8 * n; ++i)
    {
      uint64_t v;
      std::memcpy(&v, base + p + 8 * i, 8);
      h = (h ^ v) * 1099511628211ull;
    }
    return h | 1u;
  }
  // (Tue 8 Dec, TRACK B, the character materials census and table) Rare's name of a model asset: the first "aid_..." string
  // in the asset's own first 0x200 bytes, else in the first 0x100 bytes of what its first 32 words point to. how = where
  // it was found ("+60", "[+8]+76"), or the readable strings seen when none was (for the census's log). Read only
  std::string AssetName(const uint8_t *base, uint32_t asset, std::string &how)
  {
    const auto scan = [&](uint32_t at, uint32_t n, std::string *others) -> std::pair<std::string, uint32_t> {
      if (at < 0x10000u || at >= 0xFFFF0000u || !pdz::guestmem::Ok(base, at, n + 128))
      {
        return {std::string(), 0u};
      }
      const char *c = reinterpret_cast<const char *>(base + at);
      for (uint32_t k = 0; k + 4 < n; ++k)
      {
        if (c[k] == 'a' && c[k + 1] == 'i' && c[k + 2] == 'd' && (c[k + 3] == '_' || c[k + 3] == 92))
        {
          std::string s;
          for (uint32_t j = k; j < k + 120 && c[j] >= 32 && c[j] < 127; ++j)
          {
            s.push_back(c[j]);
          }
          return {s, k};
        }
      }
      if (others)
      {
        for (uint32_t k = 0; k < n && others->size() < 300;)
        {
          uint32_t j = k;
          while (j < n && c[j] >= 32 && c[j] < 127)
          {
            ++j;
          }
          if (j - k >= 6)
          {
            *others += " '" + std::string(c + k, std::min<uint32_t>(j - k, 60u)) + "'";
          }
          k = j + 1;
        }
      }
      return {std::string(), 0u};
    };
    std::string seen;
    if (auto [s, k] = scan(asset, 0x200, &seen); !s.empty())
    {
      how = "+" + std::to_string(k);
      return s;
    }
    for (uint32_t w = 0; w < 32 && pdz::guestmem::Ok(base, asset, 128); ++w)
    {
      const uint32_t p = L32(base, asset + 4 * w);
      if (auto [s, k] = scan(p, 0x100, &seen); !s.empty())
      {
        how = "[+" + std::to_string(4 * w) + "]+" + std::to_string(k);
        return s;
      }
    }
    how = "no name; strings:" + seen;
    return std::string();
  }
  uint64_t g_bones[kSlots][2] = {};
  uint64_t g_pose[kSlots][2] = {};
  uint32_t g_flags_before[kSlots] = {};
  // (part 5) how often an object of the static scene moved again: one that keeps fidgeting has to keep still for longer
  std::atomic<uint8_t> g_fidgets[kSlots];
  // Rare's third-person gun of the player, which in first person only casts a shadow: it stands within her body's reach
  bool HeldByPlayer(const uint8_t *base, uint32_t inst, uint32_t body)
  {
    const uint32_t slot = L32(base, kSlot) & 1u, a = L32(base, inst + 40 + 4 * slot), b = L32(base, body + 40 + 4 * slot);
    if (a < 0x10000u || b < 0x10000u || a >= 0xFFFF0000u || b >= 0xFFFF0000u)
    {
      return false;
    }
    float d[3];
    for (uint32_t k = 0; k < 3; ++k)
    {
      const uint32_t u = L32(base, a + 48 + 4 * k), v = L32(base, b + 48 + 4 * k);
      float x, y;
      std::memcpy(&x, &u, 4);
      std::memcpy(&y, &v, 4);
      d[k] = x - y;
    }
    return d[0] * d[0] + d[2] * d[2] < 100.0f * 100.0f && d[1] > 30.0f && d[1] < 220.0f;
  }
  inline bool InPool(uint32_t inst) { return inst >= kPool && inst < kPool + kSlots * kInstance && ((inst - kPool) & (kInstance - 1)) == 0; }
  // (Mon 7 Dec, TRACK B, testing: pdz_pt_jo_log_Mon07Dec) where an instance stands (its world matrix's place) and how high its
  // bones reach (lowest / highest bone place: in the instance's own space or the world's, whichever Rare keeps there)
  inline float F32(const uint8_t *base, uint32_t a)
  {
    const uint32_t u = L32(base, a);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  }
  bool JoPlace(const uint8_t *base, uint32_t inst, float at[3], float bone_y[2], uint32_t *bones)
  {
    const uint32_t slot = L32(base, kSlot) & 1u, m = L32(base, inst + 40 + 4 * slot);
    at[0] = at[1] = at[2] = 0.0f;
    bone_y[0] = bone_y[1] = 0.0f;
    *bones = 0;
    if (m < 0x10000u || m >= 0xFFFF0000u || !pdz::guestmem::Ok(base, m, 64))
    {
      return false;
    }
    for (uint32_t k = 0; k < 3; ++k)
    {
      at[k] = F32(base, m + 48 + 4 * k);
    }
    const uint32_t asset = L32(base, inst), p = L32(base, inst + 60 + 4 * slot);
    const uint32_t n = pdz::guestmem::Ok(base, asset, 12) ? L32(base, asset + 8) : 0;
    if (n != 0 && n <= 256 && pdz::guestmem::Ok(base, p, 64 * n))
    {
      *bones = n;
      bone_y[0] = 1e9f;
      bone_y[1] = -1e9f;
      for (uint32_t b = 0; b < n; ++b)
      {
        const float y = F32(base, p + 64 * b + 52);
        bone_y[0] = std::min(bone_y[0], y);
        bone_y[1] = std::max(bone_y[1], y);
      }
    }
    return true;
  }
  std::atomic<uint32_t> g_jo_log_frame{0}; // the frame whose header line is written

  // ---- static objects: per pool slot, the asset it holds and how many commits in a row it has not changed
  std::atomic<uint32_t> g_asset[kSlots];
  std::atomic<uint16_t> g_still[kSlots];
  std::atomic<uint32_t> g_w_used{0}, g_w_still{0}, g_w_scan{0}, g_w_skip{0}, g_w_dropped{0}, g_w_casters{0};
  // ---- (Fri 4 Dec) instances the object renderer's loop listed for the pass being recorded because this file
  // raised their main bit in the register: 0 no, 1 the player's body or head, 2 one of Rare's shadow casters that the
  // view does not draw. Written and read on the thread that records the pass.
  std::atomic<uint8_t> g_force[kSlots];
  std::atomic<uint8_t> g_fp_copy[kSlots]; // (Sun 13 Dec overnight, Fix 3) the first-person copy of the held item, drawn by Rare
  std::atomic<uint32_t> g_held_model{0xFFFFFFFFu}; // (Fix 3) the model of the item in her hidden hands (last seen)
  std::atomic<uint32_t> g_w_body_mask{0}, g_w_head_mask{0};
  std::atomic<uint32_t> g_marked{0};
  uint32_t g_log_frames = 0;
  // ---- (Fri 4 Dec, part 4) per pool slot: does the game show its object (apart from where the camera looks)? Rare's
  // visibility pass asks each object of a visible room that first (its own test, its hidden flag, sub_82627CC8) and only
  // then tests the picture's edges. 0 not asked yet, 1 the game shows it, 2 the game hides it. Only read from the game.
  std::atomic<uint8_t> g_shown[kSlots];
  // (part 4) Rare has drawn this object (in the picture or into its shadow map) since it was made. The game also counts things
  // as shown that its renderer never draws (the Nightclub's alley has flat discs lying on the ground): those stay out
  std::atomic<bool> g_drawn[kSlots];
  // (part 5) A character, or something a character wears or carries: only in the traced scene while Rare draws it (in the
  // picture or into its shadow map). A hidden, cloaked or removed one never casts a shadow and never shows in a mirror.
  std::atomic<uint8_t> g_character[kSlots];
  // (Wed 16 Dec, part C) 1 = Rare's model is a person's body, head or armour, or a gun (its model folder)
  std::atomic<uint8_t> g_person[kSlots];
  std::atomic<uint8_t> g_pickup[kSlots]; // (Wed 30 Dec, pdz_pt_pickups_not_forced_Wed30Dec) by the model's name: 1 = armour, 2 = a gun
  std::atomic<uint32_t> g_pickup_said[64]; // the models (assets) the log has named as left out
  std::atomic<bool> g_lamp_object[kSlots]; // (Fri 18 Dec night, item G2)
  // (Mon 21 Dec night, C5b of the list: pdz_pt_lantern_lamp_follows_Mon21Dec) a lantern's place while its object lives
  std::atomic<bool> g_lamp_live[kSlots];
  float g_lamp_at[kSlots][3];
  // (part 5) What stands in the picture but Rare does not draw (above) is learnt by its model: 0 unknown, 1 drawn, 2 never drawn
  std::atomic<uint8_t> g_in_picture[kSlots]; // the game's own "inside the picture" for the main view
  std::atomic<uint16_t> g_undrawn[kSlots];
  // (part 5) how often an object outside the picture was listed without a triangle of it arriving (glass, glows): after a
  // while it is not listed any more, until it changes
  std::atomic<uint16_t> g_asked[kSlots];
  constexpr uint16_t kAskedMost = 900;
  constexpr uint32_t kModels = 4096;
  std::atomic<uint8_t> g_model[kModels];
  inline uint32_t ModelAt(uint32_t asset) { return (asset * 2654435761u) >> 20; }
  // (Sat 5 Dec, part 6) An object leaves the traced scene in the frame the game stops listing it. Per slot: the game's
  // frame it was last listed in (by Rare's visibility pass over its room), the room's list that held it, and how many frames
  // in a row that list was gone through without it. Per frame: the lists gone through.
  std::atomic<uint32_t> g_frame_no{1};
  std::atomic<uint32_t> g_listed[kSlots];
  std::atomic<uint32_t> g_room[kSlots];
  std::atomic<uint8_t> g_missing[kSlots];
  // within the player's body's reach (her gun, what she carries): never a kept copy, never in the scene when Rare draws it nowhere
  std::atomic<uint8_t> g_by_player[kSlots];
  constexpr uint32_t kRoomsMost = 512;
  std::atomic<uint32_t> g_rooms[kRoomsMost];
  std::atomic<uint32_t> g_rooms_n{0};
  std::atomic<bool> g_rooms_partial{false}; // a room's list was not gone through this frame: nothing is judged gone
  std::atomic<uint32_t> g_w_gone{0}, g_w_unlisted{0};
  inline bool ListedNow(uint32_t i)
  {
    const uint32_t f = g_frame_no.load(std::memory_order_relaxed), l = g_listed[i].load(std::memory_order_relaxed);
    return l != 0 && f - l <= 2;
  }
  struct ShownPass
  {
    uint32_t n = 0;
    uint32_t object[512];
  };
  thread_local ShownPass *g_shown_pass = nullptr;
  thread_local uint32_t g_view_drawn = 0;

  // (Sun 13 Dec, testing) pdz_pt_obj_near_log_Sun13Dec
  std::atomic<uint8_t> g_near[kSlots];
  std::atomic<uint32_t> g_near_until{0};
  std::atomic<int32_t> g_near_value{0};
  std::atomic<uint32_t> g_near_lines{0};
  thread_local int32_t g_near_slot = -1; // the near object the object renderer is drawing now
  bool NearLogActive()
  {
    const int32_t v = REXCVAR_GET(pdz_pt_obj_near_log_Sun13Dec);
    if (v <= 0)
    {
      return false;
    }
    const uint32_t f = g_frame_no.load(std::memory_order_relaxed);
    if (g_near_value.exchange(v, std::memory_order_relaxed) != v)
    {
      g_near_until.store(f + 3u, std::memory_order_relaxed);
      g_near_lines.store(0, std::memory_order_relaxed);
    }
    return f < g_near_until.load(std::memory_order_relaxed) && g_near_lines.load(std::memory_order_relaxed) < 3000u;
  }
  bool PlayerOn() { return REXCVAR_GET(pdz_pt_full_player_body_Thu03Dec) && pdz::native::pt::FullOn(); }
  bool OneJo() { return REXCVAR_GET(pdz_pt_one_jo_Sun06Dec); }
  bool UndrawnOutOn()
  {
    return REXCVAR_GET(pdz_pt_undrawn_objects_out_Sat12Dec) || pdz::native::pt::Recommended("pdz_pt_undrawn_objects_out_Sat12Dec");
  }
  uint32_t StillFrames(uint32_t i)
  {
    const uint32_t f = g_fidgets[i].load(std::memory_order_relaxed);
    return uint32_t(REXCVAR_GET(pdz_pt_full_static_objects_still_frames_Thu03Dec)) << (f > 2 ? f - 2 : 0);
  }
  bool ObjectsOn()
  {
    return REXCVAR_GET(pdz_pt_full_static_objects_Thu03Dec) && pdz::native::pt::StaticLevelOn() && !pdz::native::manga::TagsOn();
  }
} // namespace

// (Sat 19 Dec night, testing: pdz_pt_obj_why_log_Sat19Dec)
static void WhyLog(const uint8_t *base)
{
  static int32_t s_value = 0;
  static uint32_t s_born[kSlots], s_seen_asset[kSlots], s_lines = 0;
  static uint8_t s_in[kSlots], s_times[kSlots];
  const uint32_t f = g_frame_no.load(std::memory_order_relaxed);
  const int32_t v = REXCVAR_GET(pdz_pt_obj_why_log_Sat19Dec);
  const bool all = v > 0 && v != s_value;
  s_value = v;
  uint32_t n[8] = {};
  for (uint32_t i = 0; i < kSlots; ++i)
  {
    const uint32_t a = g_asset[i].load(std::memory_order_relaxed);
    if (a != s_seen_asset[i])
    {
      s_seen_asset[i] = a;
      s_born[i] = f;
      s_times[i] = 0;
    }
    const bool in = pdz::native::pt::ObjectInScene(i);
    const bool changed = in != (s_in[i] != 0);
    s_in[i] = in ? 1 : 0;
    s_times[i] = uint8_t(std::min<uint32_t>(s_times[i] + (changed && in ? 1u : 0u), 250u));
    if (v <= 0 || a == 0)
    {
      continue;
    }
    const char *why = "";
    if (!in)
    {
      const uint32_t sh = g_shown[i].load(std::memory_order_relaxed);
      uint32_t k = 0;
      if (g_character[i].load(std::memory_order_relaxed)) { why = "a character or worn by one"; k = 1; }
      else if (sh == 0) { why = "the game was never asked about it"; k = 2; }
      else if (sh == 2) { why = "the game hides it"; k = 3; }
      else if (!ListedNow(i)) { why = "not in any list of the game now"; k = 4; }
      else if (g_still[i].load(std::memory_order_relaxed) < StillFrames(i)) { why = "it moves or moved just now"; k = 5; }
      else if (g_asked[i].load(std::memory_order_relaxed) >= kAskedMost) { why = "asked 900 times, no solid triangle came"; k = 6; }
      else { why = "it should be taken"; k = 7; }
      ++n[k];
    }
    else
    {
      ++n[0];
    }
    if (((all && !in) || (changed && !all)) && s_lines < 6000)
    {
      ++s_lines;
      float at[3], by[2];
      uint32_t bones = 0;
      JoPlace(base, kPool + i * kInstance, at, by, &bones);
      std::string how;
      REXLOG_INFO("pdz_pt_obj: frame {} slot {} '{}' at {:.0f} {:.0f} {:.0f} bones {} | {} {} | lived {} frames, taken {} times, still {}, fidgets {}, in the picture {}, drawn {}, undrawn {}, asked {}, model {}",
                  f, i, AssetName(base, a, how), at[0], at[1], at[2], bones, all ? "NOT IN:" : in ? "TAKEN" : "LOST:", why, f - s_born[i], s_times[i],
                  g_still[i].load(std::memory_order_relaxed), g_fidgets[i].load(std::memory_order_relaxed), g_in_picture[i].load(std::memory_order_relaxed),
                  g_drawn[i].load(std::memory_order_relaxed) ? 1 : 0, g_undrawn[i].load(std::memory_order_relaxed), g_asked[i].load(std::memory_order_relaxed),
                  g_model[ModelAt(a)].load(std::memory_order_relaxed));
    }
  }
  if (all)
  {
    REXLOG_INFO("pdz_pt_obj: frame {}: in the kept scene {} | not in it: characters {}, never asked {}, hidden by the game {}, not listed {}, moving {}, asked without a triangle {}, should be taken {}",
                f, n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7]);
  }
}

// (Fri 18 Dec, item H) is the object in this slot (0 up) one of Rare's guns?
namespace pdz::native::pt
{
  bool LampObjectSlot(uint32_t slot) { return slot < kSlots && g_lamp_object[slot].load(std::memory_order_relaxed); }
  bool LanternNear(const float pos[3], float reach)
  {
    for (uint32_t i = 0; i < kSlots; ++i)
    {
      if (!g_lamp_live[i].load(std::memory_order_relaxed))
      {
        continue;
      }
      const float dx = g_lamp_at[i][0] - pos[0], dy = g_lamp_at[i][1] - pos[1], dz = g_lamp_at[i][2] - pos[2];
      if (dx * dx + dy * dy + dz * dz <= reach * reach)
      {
        return true;
      }
    }
    return false;
  }
  bool HeldGunSlot(uint32_t slot) { return slot < kSlots && g_person[slot].load(std::memory_order_relaxed) == 2; }
  bool ClubSlot(uint32_t slot) { return slot < kSlots && g_person[slot].load(std::memory_order_relaxed) == 4; } // (Sun 20 Dec, part A)
  bool HeadSlot(uint32_t slot) { return slot < kSlots && g_person[slot].load(std::memory_order_relaxed) == 3; } // (Sat 19 Dec night, item B)
} // namespace pdz::native::pt

// ---- (Wed 23 Dec, FIXES item 6: pdz_pt_add_lanterns_Tue22Dec) Rare's own lantern in the alcoves it lit and left empty ----
// The Bridge has alcoves with a lantern (marks 190-192) and alcoves with only the lantern's light (marks 594, 193-196: a warm
// point light 16 to 26 cm above the alcove's floor, where the light sits in Rare's lanterns, and no lantern object within
// 38 m). For each [[added_lantern]] row of the level's light table one model instance is made with Rare's own function
// (82410A60, what the game calls for every model it shows) from the model data of the nearest lantern object of the level,
// with that lantern's size and facing and the row's place. It is an instance only: no prop, so no collision, no bullets, no
// sound, nothing the AI or the mission knows of. Nobody writes its view mask, so Rare never draws it; with path tracing on
// the renderer's loop is told to list it (the register only, below), and it is then drawn, lit and kept like any object.
// Released (Rare's 827736E0) when the switch goes off, when the level's lanterns are gone and at Rare's level unload.
namespace
{
  constexpr uint32_t kAddedMost = 16;
  struct AddedLantern
  {
    uint32_t inst = 0, asset = 0;
    float at[3] = {}, yaw = 0.0f;
    bool has_yaw = false;
  };
  AddedLantern g_added[kAddedMost];
  uint32_t g_added_n = 0, g_added_version = 0xFFFFFFFFu;
  std::atomic<uint8_t> g_added_slot[kSlots];
  std::atomic<uint32_t> g_added_listed{0};

  inline void SF32(uint8_t *base, uint32_t a, float f)
  {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    u = (u >> 24) | ((u >> 8) & 0xFF00u) | ((u << 8) & 0xFF0000u) | (u << 24);
    std::memcpy(base + a, &u, 4);
  }
  uint32_t AddedCall(PPCContext &ctx, uint8_t *base, PPCFunc *fn, uint32_t r3, uint64_t r4, uint32_t r5)
  {
    rex::CallFrame frame(ctx); // (r1 / r13 only: every argument register is set here)
    frame.ctx.r3.u64 = r3;
    frame.ctx.r4.u64 = r4;
    frame.ctx.r5.u64 = r5;
    fn(frame.ctx, base);
    return frame.ctx.r3.u32;
  }
  inline bool AddedMine(const uint8_t *base, const AddedLantern &a)
  {
    return a.inst != 0 && InPool(a.inst) && (L32(base, kState + 4 * ((a.inst - kPool) >> 9)) & 1u) != 0 && L32(base, a.inst) == a.asset;
  }
  void AddedRelease(PPCContext &ctx, uint8_t *base, const char *why)
  {
    uint32_t n = 0;
    for (uint32_t k = 0; k < kAddedMost; ++k)
    {
      AddedLantern &a = g_added[k];
      if (a.inst == 0)
      {
        continue;
      }
      const uint32_t i = (a.inst - kPool) >> 9;
      if (AddedMine(base, a))
      {
        AddedCall(ctx, base, sub_827736E0, kState + 4 * i, uint64_t(int64_t(-2)), 0);
        ++n;
      }
      g_added_slot[i].store(0, std::memory_order_relaxed);
      a.inst = 0;
    }
    if (n)
    {
      REXLOG_INFO("pdz_pt_add_lanterns: {} added lantern(s) released ({})", n, why);
    }
  }
  void AddedTick(PPCContext &ctx, uint8_t *base)
  {
    if (const uint32_t v = pdz::native::pt::data::AddedLanternsVersion(); v != g_added_version)
    {
      AddedRelease(ctx, base, "the level's table changed");
      const std::vector<std::array<float, 4>> rows = pdz::native::pt::data::AddedLanternRows();
      g_added_n = uint32_t(std::min<size_t>(rows.size(), kAddedMost));
      for (uint32_t k = 0; k < g_added_n; ++k)
      {
        g_added[k] = AddedLantern{};
        for (uint32_t c = 0; c < 3; ++c)
        {
          g_added[k].at[c] = rows[k][c];
        }
        g_added[k].has_yaw = !std::isnan(rows[k][3]);
        g_added[k].yaw = g_added[k].has_yaw ? rows[k][3] : 0.0f;
      }
      g_added_version = v;
      if (g_added_n)
      {
        REXLOG_INFO("pdz_pt_add_lanterns: the level's table has {} [[added_lantern]] row(s)", g_added_n);
      }
    }
    if (g_added_n == 0)
    {
      return;
    }
    for (uint32_t k = 0; k < g_added_n; ++k)
    {
      AddedLantern &a = g_added[k];
      if (a.inst != 0 && !AddedMine(base, a)) // (the pool gave the slot to something else: not ours any more)
      {
        g_added_slot[(a.inst - kPool) >> 9].store(0, std::memory_order_relaxed);
        a.inst = 0;
      }
    }
    if (!REXCVAR_GET(pdz_pt_add_lanterns_Tue22Dec))
    {
      AddedRelease(ctx, base, "the switch is off");
      return;
    }
    // the level's own lantern objects (never ours): none left = the level is going
    uint32_t live = 0;
    for (uint32_t i = 0; i < kSlots; ++i)
    {
      live += g_lamp_live[i].load(std::memory_order_relaxed) && !g_added_slot[i].load(std::memory_order_relaxed) && (L32(base, kState + 4 * i) & 1u) ? 1u : 0u;
    }
    if (live == 0)
    {
      AddedRelease(ctx, base, "the level has no lantern object now");
      return;
    }
    if (!pdz::native::pt::FullOn())
    {
      return; // (Rare's mode: nothing is made; what exists stays, and nobody lists it)
    }
    for (uint32_t k = 0; k < g_added_n; ++k) // one a frame
    {
      AddedLantern &a = g_added[k];
      if (a.inst != 0)
      {
        continue;
      }
      // Rare's nearest lantern object: its model, its size and its facing
      const uint32_t slot = L32(base, kSlot) & 1u;
      uint32_t ref = 0, mref = 0;
      float best = 1e30f;
      for (uint32_t i = 0; i < kSlots; ++i)
      {
        if (!g_lamp_live[i].load(std::memory_order_relaxed) || g_added_slot[i].load(std::memory_order_relaxed) || !(L32(base, kState + 4 * i) & 1u))
        {
          continue;
        }
        const float dx = g_lamp_at[i][0] - a.at[0], dy = g_lamp_at[i][1] - a.at[1], dz = g_lamp_at[i][2] - a.at[2], d = dx * dx + dy * dy + dz * dz;
        const uint32_t m = L32(base, kPool + i * kInstance + 40 + 4 * slot);
        if (d < best && m >= 0x10000u && m < 0xFFFF0000u && pdz::guestmem::Ok(base, m, 64))
        {
          best = d;
          ref = kPool + i * kInstance;
          mref = m;
        }
      }
      const uint32_t asset = ref ? L32(base, ref) : 0;
      if (!ref || !pdz::guestmem::Ok(base, asset, 16))
      {
        return;
      }
      uint8_t m64[64];
      std::memcpy(m64, base + mref, 64);
      const uint32_t inst = AddedCall(ctx, base, sub_82410A60, asset, 0, 10);
      if (!InPool(inst))
      {
        static uint32_t s_said = 0;
        if (s_said++ < 4)
        {
          REXLOG_WARN("pdz_pt_add_lanterns: Rare's pool gave no instance for the lantern at {:.0f} {:.0f} {:.0f}", a.at[0], a.at[1], a.at[2]);
        }
        return;
      }
      uint32_t wrote = 0;
      for (const uint32_t off : {40u, 44u, 52u, 56u}) // the world matrix of both buffer slots, and the kept copies of both
      {
        const uint32_t m = L32(base, inst + off);
        if (m < 0x10000u || m >= 0xFFFF0000u || !pdz::guestmem::Ok(base, m, 64))
        {
          continue;
        }
        std::memcpy(base + m, m64, 64);
        if (a.has_yaw) // its own facing: the lantern's size, turned about the upright axis
        {
          const float sc = std::sqrt(F32(base, m) * F32(base, m) + F32(base, m + 4) * F32(base, m + 4) + F32(base, m + 8) * F32(base, m + 8));
          const float c = std::cos(a.yaw * 0.01745329252f) * sc, s = std::sin(a.yaw * 0.01745329252f) * sc;
          const float r[12] = {c, 0.0f, -s, 0.0f, 0.0f, sc, 0.0f, 0.0f, s, 0.0f, c, 0.0f};
          for (uint32_t e = 0; e < 12; ++e)
          {
            SF32(base, m + 4 * e, r[e]);
          }
        }
        SF32(base, m + 48, a.at[0]);
        SF32(base, m + 52, a.at[1]);
        SF32(base, m + 56, a.at[2]);
        ++wrote;
      }
      a.inst = inst;
      a.asset = asset;
      const uint32_t i = (inst - kPool) >> 9;
      g_added_slot[i].store(1, std::memory_order_relaxed);
      std::string how;
      const uint32_t bones = L32(base, asset + 8), b_ref = L32(base, ref + 60 + 4 * slot), b_new = L32(base, inst + 60 + 4 * slot);
      const bool bro = bones && bones <= 256 && pdz::guestmem::Ok(base, b_ref, 64), bno = bones && bones <= 256 && pdz::guestmem::Ok(base, b_new, 64);
      REXLOG_INFO("pdz_pt_add_lanterns: Rare's lantern '{}' added at {:.0f} {:.0f} {:.0f} (pool slot {}, look only: no prop behind it); its model, size and "
                  "facing from the lantern at {:.0f} {:.0f} {:.0f} (pool slot {}); {} matrices written; state {:X} / Rare's {:X}, table word {:08X} / {:08X}, "
                  "view words {:08X} {:08X} / {:08X} {:08X}; model bones {} (asset +12 {:08X}); first bone's place: Rare's {:.0f} {:.0f} {:.0f}, the new one's {:.0f} {:.0f} {:.0f}",
                  AssetName(base, asset, how), a.at[0], a.at[1], a.at[2], i, F32(base, mref + 48), F32(base, mref + 52), F32(base, mref + 56), (ref - kPool) >> 9, wrote,
                  L32(base, kState + 4 * i), L32(base, kState + 4 * ((ref - kPool) >> 9)), L32(base, kTable + 8 * i), L32(base, kTable + 8 * ((ref - kPool) >> 9)),
                  L32(base, inst + 472), L32(base, inst + 476), L32(base, ref + 472), L32(base, ref + 476), bones, L32(base, asset + 12),
                  bro ? F32(base, b_ref + 48) : 0.0f, bro ? F32(base, b_ref + 52) : 0.0f, bro ? F32(base, b_ref + 56) : 0.0f,
                  bno ? F32(base, b_new + 48) : 0.0f, bno ? F32(base, b_new + 52) : 0.0f, bno ? F32(base, b_new + 56) : 0.0f);
      return;
    }
  }
} // namespace
// (Rare's level unload, from counter_op_hands.cpp's hook of the registry sweep 821F4B10, before the level's memory goes)
void PdzPtAddedLanternsLevelUnload(PPCContext &ctx, uint8_t *base) { AddedRelease(ctx, base, "Rare unloads the level"); }

// The pool's per-frame commit: before it clears the dirty flags, each slot's "did it change this frame" is read.
REX_HOOK_RAW(sub_82411438)
{
  AddedTick(ctx, base); // (Wed 23 Dec, FIXES item 6)
  if (ObjectsOn())
  {
    uint32_t used = 0, still = 0;
    const uint16_t need = uint16_t(REXCVAR_GET(pdz_pt_full_static_objects_still_frames_Thu03Dec));
    static uint32_t s_asset_named[kSlots], s_asset_logs = 0;
    const bool names_on = pdz::native::pt::CharNamesWanted();
    static uint32_t s_person_asset[kSlots];
    static uint32_t s_pickup_asset[kSlots];
    const bool person_on = pdz::native::pt::PersonRuleOn(); // (Wed 16 Dec, part C)
    for (uint32_t i = 0; i < kSlots; ++i)
    {
      const uint32_t state = L32(base, kState + 4 * i);
      const uint32_t was = g_asset[i].load(std::memory_order_relaxed);
      if (!(state & 1u))
      {
        g_shown[i].store(0, std::memory_order_relaxed);
        g_drawn[i].store(false, std::memory_order_relaxed);
        g_character[i].store(0, std::memory_order_relaxed);
        g_in_picture[i].store(0, std::memory_order_relaxed);
        g_room[i].store(0, std::memory_order_relaxed);
        g_listed[i].store(0, std::memory_order_relaxed);
        g_by_player[i].store(0, std::memory_order_relaxed);
        if (g_lamp_live[i].exchange(false, std::memory_order_relaxed) && pdz::native::pt::FullOn())
        {
          static uint32_t s_gone = 0;
          if (s_gone++ < 64)
          {
            REXLOG_INFO("pdz_pt_lantern_lamp: lantern object slot {} at {:.0f} {:.0f} {:.0f} is gone (freed by the game)", i, g_lamp_at[i][0], g_lamp_at[i][1], g_lamp_at[i][2]);
          }
        }
        if (was)
        {
          g_asset[i].store(0, std::memory_order_relaxed);
          g_still[i].store(0, std::memory_order_relaxed);
          g_w_dropped.fetch_add(pdz::native::pt::ObjectInScene(i) ? 1u : 0u, std::memory_order_relaxed);
          pdz::native::pt::ObjectChanged(i);
        }
        continue;
      }
      ++used;
      const uint32_t asset = L32(base, kPool + i * kInstance);
      if (names_on && s_asset_named[i] != asset)
      {
        // (Tue 8 Dec, TRACK B) the slot's model asset by Rare's name, for the character materials census and table
        s_asset_named[i] = asset;
        std::string how;
        const std::string name = AssetName(base, asset, how);
        pdz::native::pt::CharCensusName(i | 0x10000u, name.empty() ? std::string("-") : name);
        if (pdz::native::pt::CharCensusOn() && s_asset_logs < 400 && (name.empty() || s_asset_logs < 40))
        {
          ++s_asset_logs;
          REXLOG_INFO("pdz_pt_chars: slot {} asset {:08X}: '{}' ({})", i, asset, name, how);
        }
      }
      if (s_pickup_asset[i] != asset)
      {
        // (Wed 30 Dec, pdz_pt_pickups_not_forced_Wed30Dec) armour or a gun by Rare's name for the model, read once per slot and asset
        s_pickup_asset[i] = asset;
        std::string how;
        const std::string name = AssetName(base, asset, how);
        g_pickup[i].store(name.find("scenegraph_xenonarmour_") != std::string::npos ? 1 : name.find("scenegraph_guns_") != std::string::npos ? 2 : 0, std::memory_order_relaxed);
      }
      if (person_on && s_person_asset[i] != asset)
      {
        s_person_asset[i] = asset;
        std::string how;
        const std::string name = AssetName(base, asset, how);
        const bool person = name.find("scenegraph_xenonbodies_") != std::string::npos || name.find("scenegraph_xenonheads_") != std::string::npos ||
                            name.find("scenegraph_xenonarmour_") != std::string::npos || name.find("scenegraph_guns_") != std::string::npos;
        // (Fri 18 Dec night, item G2) a lantern, brazier, candle or torch, by Rare's name for the model (not an electric lamp); and (testing, pdz_pt_say_program "names") every model
        g_lamp_object[i].store(name.find("lantern") != std::string::npos || name.find("brazier") != std::string::npos || name.find("candle") != std::string::npos || name.find("torch") != std::string::npos, std::memory_order_relaxed);
        if (pdz::native::pt::SayProgram() == "names" && !name.empty())
        {
          const uint32_t m = L32(base, kPool + i * kInstance + 40 + 4 * (L32(base, kSlot) & 1u));
          const bool ok = m >= 0x10000u && m < 0xFFFF0000u && pdz::guestmem::Ok(base, m, 64);
          REXLOG_INFO("pdz_pt_say: object slot {} '{}' at {:.0f} {:.0f} {:.0f}", i, name, ok ? F32(base, m + 48) : 0.0f, ok ? F32(base, m + 52) : 0.0f, ok ? F32(base, m + 56) : 0.0f);
        }
        g_person[i].store(!person ? 0 : name.find("scenegraph_guns_") != std::string::npos ? 2 : name.find("scenegraph_xenonheads_") != std::string::npos ? 3 : name.find("jo_bountyhunter") != std::string::npos ? 4 : 1, std::memory_order_relaxed); // (Fri 18 Dec, item H: 2 = a gun; Sun 20 Dec: 4 = Jo's club outfit)
        if (g_person[i].load(std::memory_order_relaxed) == 4)
        {
          REXLOG_INFO("pdz_pt_chars: object slot {} wears Jo's club outfit ('{}')", i, name);
        }
      }
      if (g_lamp_object[i].load(std::memory_order_relaxed))
      {
        const uint32_t m = L32(base, kPool + i * kInstance + 40 + 4 * (L32(base, kSlot) & 1u));
        if (m >= 0x10000u && m < 0xFFFF0000u && pdz::guestmem::Ok(base, m, 64))
        {
          g_lamp_at[i][0] = F32(base, m + 48);
          g_lamp_at[i][1] = F32(base, m + 52);
          g_lamp_at[i][2] = F32(base, m + 56);
          g_lamp_live[i].store(true, std::memory_order_relaxed);
        }
      }
      else if (g_lamp_live[i].load(std::memory_order_relaxed))
      {
        g_lamp_live[i].store(false, std::memory_order_relaxed);
        if (pdz::native::pt::FullOn())
        {
          static uint32_t s_swap = 0;
          if (s_swap++ < 64)
          {
            REXLOG_INFO("pdz_pt_lantern_lamp: lantern object slot {} at {:.0f} {:.0f} {:.0f} is another model now", i, g_lamp_at[i][0], g_lamp_at[i][1], g_lamp_at[i][2]);
          }
        }
      }
      const uint32_t flags = L32(base, kTable + 8 * i + 4);
      const uint32_t slot = L32(base, kSlot) & 1u;
      const uint64_t pose = Pose(base, kPool + i * kInstance);
      const bool moved = g_pose[i][slot] != pose;
      g_pose[i][slot] = pose;
      // (part 5) Rare writes the world matrix of some objects again and again without moving them: only a matrix that differs
      // counts (0x1), and the same for bones (0x2; 0x4 = either, a frame longer)
      bool bones = (flags & 2u) != 0 || ((flags & 4u) != 0 && (g_flags_before[i] & 2u) != 0);
      if (bones && asset == was && !moved && !g_character[i].load(std::memory_order_relaxed))
      {
        const uint64_t now = Bones(base, kPool + i * kInstance, asset);
        bones = now == 0 || now != g_bones[i][slot];
        g_bones[i][slot] = now;
      }
      g_flags_before[i] = flags;
      if (asset != was || bones || moved)
      {
        if (asset != was)
        {
          g_drawn[i].store(false, std::memory_order_relaxed);
          g_fidgets[i].store(0, std::memory_order_relaxed);
        }
        else if (pdz::native::pt::ObjectInScene(i) && g_still[i].load(std::memory_order_relaxed) != 0)
        {
          g_fidgets[i].store(uint8_t(std::min<uint32_t>(g_fidgets[i].load(std::memory_order_relaxed) + 1u, 8u)), std::memory_order_relaxed);
        }
        g_asset[i].store(asset, std::memory_order_relaxed);
        g_asked[i].store(0, std::memory_order_relaxed);
        g_still[i].store(0, std::memory_order_relaxed);
        g_w_dropped.fetch_add(pdz::native::pt::ObjectInScene(i) ? 1u : 0u, std::memory_order_relaxed);
        pdz::native::pt::ObjectChanged(i);
      }
      else
      {
        const uint16_t s = g_still[i].load(std::memory_order_relaxed);
        if (s < 0xFFFFu)
        {
          g_still[i].store(uint16_t(s + 1), std::memory_order_relaxed);
        }
        still += s >= need ? 1u : 0u;
      }
    }
    g_w_used.store(used, std::memory_order_relaxed);
    g_w_still.store(still, std::memory_order_relaxed);
    // (Sat 12 Dec, testing: pdz_pt_sun_chain_log_Sat12Dec) what a slot holds whose kept copy stands in the sun's way
    for (uint32_t n = 0; n < 8; ++n)
    {
      const uint32_t s1 = pdz::native::pt::SlotToDescribe(n);
      if (s1 == 0 || s1 > kSlots)
      {
        continue;
      }
      const uint32_t i = s1 - 1u, inst = kPool + i * kInstance, asset = L32(base, inst);
      std::string how;
      const std::string name = AssetName(base, asset, how);
      const uint32_t slot = L32(base, kSlot) & 1u, m = L32(base, inst + 40 + 4 * slot);
      float at[3] = {};
      if (m >= 0x10000u && m < 0xFFFF0000u && pdz::guestmem::Ok(base, m, 64))
      {
        for (uint32_t k = 0; k < 3; ++k)
        {
          at[k] = F32(base, m + 48 + 4 * k);
        }
      }
      const uint32_t now_f = g_frame_no.load(std::memory_order_relaxed), l = g_listed[i].load(std::memory_order_relaxed);
      REXLOG_INFO("pdz_pt_sun_chain: pool slot {}: state {:08X} (in use {}), model '{}' ({}), at {:.0f} {:.0f} {:.0f}; the game shows it: {} (0 not asked, 1 shown, "
                  "2 hidden), drawn since made {}, character {}, in the picture {}, room list {:08X}, listed {} frames ago{}, missing from its list {} "
                  "frames, still for {} frames, asked {} times unseen; in the kept scene {}, change number {}",
                  i, L32(base, kState + 4 * i), L32(base, kState + 4 * i) & 1u, name, how, at[0], at[1], at[2], g_shown[i].load(), g_drawn[i].load() ? 1 : 0,
                  g_character[i].load(), g_in_picture[i].load(), g_room[i].load(), l ? now_f - l : 0u, l ? "" : " (never)", g_missing[i].load(), g_still[i].load(),
                  g_asked[i].load(), pdz::native::pt::ObjectInScene(i) ? 1 : 0, pdz::native::pt::ObjectEpoch(i));
    }
    // (Sat 5 Dec, part 6) the frame that ends here: an object whose room's list the game went through without it (picked up,
    // blown up, taken away) is gone: out of the traced scene, and not asked for again until the game lists it
    const uint32_t now = g_frame_no.load(std::memory_order_relaxed);
    const uint32_t rooms = std::min(g_rooms_n.load(std::memory_order_relaxed), kRoomsMost);
    if (rooms != 0 && !g_rooms_partial.exchange(false, std::memory_order_relaxed))
    {
      for (uint32_t i = 0; i < kSlots; ++i)
      {
        const uint32_t room = g_room[i].load(std::memory_order_relaxed);
        if (room == 0 || g_listed[i].load(std::memory_order_relaxed) == now)
        {
          g_missing[i].store(0, std::memory_order_relaxed);
          continue;
        }
        bool went = false;
        for (uint32_t k = 0; k < rooms && !went; ++k)
        {
          went = g_rooms[k].load(std::memory_order_relaxed) == room;
        }
        if (!went)
        {
          continue;
        }
        const uint8_t m = uint8_t(std::min<uint32_t>(g_missing[i].load(std::memory_order_relaxed) + 1u, 250u));
        g_missing[i].store(m, std::memory_order_relaxed);
        if (m == 2)
        {
          g_w_gone.fetch_add(1, std::memory_order_relaxed);
          g_room[i].store(0, std::memory_order_relaxed);
          g_listed[i].store(0, std::memory_order_relaxed);
          if (g_shown[i].exchange(2, std::memory_order_relaxed) != 2 || pdz::native::pt::ObjectInScene(i))
          {
            g_still[i].store(0, std::memory_order_relaxed);
            pdz::native::pt::ObjectChanged(i);
          }
        }
      }
    }
    if (REXCVAR_GET(pdz_pt_obj_why_log_Sat19Dec) > 0)
    {
      WhyLog(base);
    }
    g_rooms_n.store(0, std::memory_order_relaxed);
    g_frame_no.store(now + 1 == 0 ? 1 : now + 1, std::memory_order_relaxed);
  }
  if (REXCVAR_GET(pdz_pt_full_objects_log_Thu03Dec) && pdz::native::pt::FullOn() && ++g_log_frames % 120 == 0)
  {
    uint32_t n[3][4] = {};
    const uint32_t shift = 8 * (L32(base, kSlot) & 3u);
    for (uint32_t i = 0; i < kSlots; ++i)
    {
      if (L32(base, kState + 4 * i) & 1u)
      {
        const uint32_t m = L32(base, kTable + 8 * i) >> shift;
        ++n[g_shown[i].load(std::memory_order_relaxed)][(m & 1u) | ((m >> 3) & 2u)];
      }
    }
    REXLOG_INFO("pdz_pt_full objects: in use, by what the game says: not asked / shown / hidden; each: not drawn, in the picture, shadow only, both: "
                "{} {} {} {} / {} {} {} {} / {} {} {} {}", n[0][0], n[0][1], n[0][2], n[0][3], n[1][0], n[1][1], n[1][2], n[1][3], n[2][0], n[2][1], n[2][2], n[2][3]);
    REXLOG_INFO("pdz_pt_full objects: the player's body mask {:02X}, head mask {:02X} (as Rare wrote them; nothing is written "
                "back); her draws marked in 120 frames {} | pool: {} in use, {} unmoved; draws in 120 frames: {} marked to "
                "take, {} left out (in the static scene); {} drops asked; {} shadow casters outside the picture listed for "
                "the traced scene",
                g_w_body_mask.load(std::memory_order_relaxed), g_w_head_mask.load(std::memory_order_relaxed),
                g_marked.exchange(0, std::memory_order_relaxed), g_w_used.load(std::memory_order_relaxed),
                g_w_still.load(std::memory_order_relaxed), g_w_scan.exchange(0, std::memory_order_relaxed),
                g_w_skip.exchange(0, std::memory_order_relaxed), g_w_dropped.exchange(0, std::memory_order_relaxed),
                g_w_casters.exchange(0, std::memory_order_relaxed));
    REXLOG_INFO("pdz_pt_full objects: in 120 frames: {} left the traced scene because the game went through their room's list "
                "without them; {} times an object the game does not list now was not asked for",
                g_w_gone.exchange(0, std::memory_order_relaxed), g_w_unlisted.exchange(0, std::memory_order_relaxed));
  }
  __imp__sub_82411438(ctx, base);
}

// (Tue 15 Dec, item 5: pdz_pt_first_person_out_Tue15Dec) Rare's own mark of a first-person instance. Its object renderer
// (sub_824119A0, at 82411EEC) loads the instance's flag word of the view and of the buffer slot it reads (instance +
// 4 * (2 * (view + 59) + slot); slot = 1 - the word at 0x82FBE3C0). With bit 0x100 set and bits 4 and 0x10 clear, a main
// pass does not draw the instance: it goes on the view's first-person list (0x82D70CD0, its count at 0x82D70CC0), which
// only Rare's first-person drawer (sub_82412388) draws, in the gun's own depth range. The see-through pass (bit 2 of the
// pass's flags) draws the same instance through the ordinary loop. The main view's word (view 0). Two reads, no call.
namespace
{
  inline bool RareFirstPerson(const uint8_t *base, uint32_t inst)
  {
    const uint32_t slot = (1u - L32(base, kSlot)) & 1u;
    return (L32(base, inst + 472u + 4u * slot) & 0x114u) == 0x100u;
  }
} // namespace

// (Fri 4 Dec) The object renderer's loop over the pool, at 82411B84: r11 = the instance's mask word just loaded from
// Rare's table, r16 = the pass, r22 = the shift of the pass's bits in that word, r23 = the instance. In a main pass an
// instance Rare kept as a shadow caster of the view but does not draw there gets its main bit IN THE REGISTER when it
// is the player's own body or head (first person) or, with static objects on, any such caster the static scene does
// not hold. The renderer then lists it for this pass only; nothing in the game's memory changes.
void PdzPtObjectMask_Fri04Dec(PPCRegister &r11, PPCRegister &r16, PPCRegister &r22, PPCRegister &r23)
{
  // (Wed 23 Dec, FIXES item 6: pdz_pt_add_lanterns_Tue22Dec) an added lantern: nobody writes its view mask, so in a main pass of
  // the main view it gets its "drawn in the view" bit here, in the register, while path tracing is on: drawn as Rare draws any object
  if (InPool(r23.u32) && g_added_slot[(r23.u32 - kPool) >> 9].load(std::memory_order_relaxed) && g_view_drawn == 0 &&
      (r16.u32 == 0 || r16.u32 == 1 || r16.u32 == 7 || r16.u32 == 8) && pdz::native::pt::FullOn() && REXCVAR_GET(pdz_pt_add_lanterns_Tue22Dec))
  {
    r11.u64 = uint64_t(r11.u32 | (1u << (r22.u32 & 0x18u)));
    if (g_added_listed.fetch_add(1, std::memory_order_relaxed) == 0)
    {
      REXLOG_INFO("pdz_pt_add_lanterns: Rare's renderer lists an added lantern for the picture (pool slot {}, pass {}): first time", (r23.u32 - kPool) >> 9, r16.u32);
    }
  }
  const bool player = PlayerOn();
  const bool casters = ObjectsOn() && REXCVAR_GET(pdz_pt_full_shadow_casters_Thu03Dec);
  if (!player && !casters)
  {
    if (OneJo() && InPool(r23.u32))
    {
      g_force[(r23.u32 - kPool) >> 9].store(0, std::memory_order_relaxed); // (Sun 6 Dec) nothing forced in this pass: nothing left over
    }
    return;
  }
  const uint32_t mode = r16.u32;
  if (g_view_drawn != 0 && InPool(r23.u32))
  {
    g_force[(r23.u32 - kPool) >> 9].store(0, std::memory_order_relaxed); // an inset's camera: as Rare draws it
    return;
  }
  if ((mode != 0 && mode != 1 && mode != 7 && mode != 8) || !InPool(r23.u32))
  {
    return;
  }
  const uint32_t i = (r23.u32 - kPool) >> 9;
  const uint32_t model = ModelAt(g_asset[i].load(std::memory_order_relaxed));
  const uint32_t shift = r22.u32 & 0x18u;
  const uint32_t mask = (r11.u32 >> shift) & 0xFFu;
  const uint8_t *base = rex::Runtime::instance()->virtual_membase();
  const uint32_t chr = L32(base, kPlayer1);
  const bool chr_ok = chr >= 0x10000u && chr < 0xFFFF0000u;
  const uint32_t body = chr_ok ? L32(base, chr + kBody) : 0, head = chr_ok ? L32(base, chr + kHead) : 0;
  const bool is_body = r23.u32 == body, is_head = r23.u32 == head;
  if (is_body)
  {
    g_w_body_mask.store(mask, std::memory_order_relaxed);
  }
  else if (is_head)
  {
    g_w_head_mask.store(mask, std::memory_order_relaxed);
  }
  // (Sun 6 Dec, testing aid) Rare itself lists her body or head for the picture (a third-person moment): logged at its first
  // 20 times and every 200th after, with the pass
  if ((is_body || is_head) && (mask & 1u) != 0u && g_view_drawn == 0)
  {
    static std::atomic<uint32_t> s_rare{0};
    const uint32_t n = s_rare.fetch_add(1, std::memory_order_relaxed) + 1u;
    if (n <= 20 || n % 200 == 0)
    {
      REXLOG_WARN("pdz_pt one Jo: Rare lists her own {} for the picture in pass {} (mask {:02X}; {} times so far)", is_body ? "body" : "head", mode, mask, n);
    }
  }
  if ((mask & 0x11u) != 0)
  {
    g_drawn[i].store(true, std::memory_order_relaxed);
    g_undrawn[i].store(0, std::memory_order_relaxed);
    g_model[model].store(1, std::memory_order_relaxed);
  }
  else if (g_in_picture[i].load(std::memory_order_relaxed) && g_shown[i].load(std::memory_order_relaxed) == 1 && !g_drawn[i].load(std::memory_order_relaxed))
  {
    const uint16_t u = uint16_t(std::min<uint32_t>(g_undrawn[i].load(std::memory_order_relaxed) + 1u, 1000u));
    g_undrawn[i].store(u, std::memory_order_relaxed);
    if (u == 8 && g_model[model].load(std::memory_order_relaxed) == 0)
    {
      g_model[model].store(2, std::memory_order_relaxed);
    }
    // (Sat 12 Dec, the tester 04:06: the Datacore sun, pdz_pt_undrawn_objects_out_Sat12Dec) and a kept copy of it, taken while it was
    // outside the picture (before this was learnt), goes: the traced scene holds what Rare shows. Datacore's underwater sky dome
    // is such an object; its copy, taken in the opening cutscene in some starts, stood in every ray to the sun for the whole level
    if ((u == 8 || u == 64) && !is_body && !is_head && pdz::native::pt::ObjectInScene(i) && UndrawnOutOn())
    {
      g_still[i].store(0, std::memory_order_relaxed);
      pdz::native::pt::ObjectChanged(i);
      static std::atomic<uint32_t> s_said{0};
      if (s_said.fetch_add(1, std::memory_order_relaxed) < 24)
      {
        std::string how;
        REXLOG_INFO("pdz_pt_full: static objects: pool slot {} ('{}') leaves the kept scene: the game shows it, it is inside the picture, and Rare "
                    "has not drawn it once since it was made", i, AssetName(base, g_asset[i].load(std::memory_order_relaxed), how));
      }
    }
  }
  // (Sat 5 Dec, part 6) what stands within her body's reach and is not her body (her gun, a thing she carries)
  const bool by_player = !is_body && !is_head && (mask & 1u) == 0 && body && HeldByPlayer(base, r23.u32, body); // (and not drawn in the view)
  g_by_player[i].store(by_player ? 1 : 0, std::memory_order_relaxed);
  // (Sun 13 Dec overnight, Fix 3: pdz_pt_hidden_items_glass_Sun13Dec) the held item's first-person copy: the same model as the item
  // in her hidden hands, drawn by Rare (mask 1) within 1.5 m of the camera
  if (by_player)
  {
    g_held_model.store(model, std::memory_order_relaxed);
  }
  {
    // (Tue 15 Dec, item 5: pdz_pt_first_person_out_Tue15Dec) with the switch Rare's own first-person bit decides, and nothing else
    // (no model, no distance): the rig's origin is at foot level, 1.6 m below the eye when she stands, so the 1.5 m test below
    // missed the held gun standing and met it crouched
    const bool first_out = pdz::native::pt::FirstPersonOutOn();
    bool copy = first_out && !by_player && !is_body && !is_head && RareFirstPerson(base, r23.u32);
    if (first_out && (copy ? g_fp_copy[i].load(std::memory_order_relaxed) == 0 : !by_player && !is_body && !is_head && (mask & 1u) != 0u && model == g_held_model.load(std::memory_order_relaxed)))
    {
      // (testing aid: the first 12 instances marked, and the first 12 drawn in the view with the model of the item in her
      // hidden hands that do NOT carry the bit: another object of that model, a guard's gun; both flag words are given)
      static std::atomic<uint32_t> s_first[2];
      if (s_first[copy ? 0 : 1].fetch_add(1, std::memory_order_relaxed) < 12)
      {
        std::string how;
        REXLOG_INFO("pdz_pt first person: pool slot {} ('{}', model {:08X}, view mask {:02X}, flag words {:08X} {:08X}, buffer slot {}): {}",
                    i, AssetName(base, g_asset[i].load(std::memory_order_relaxed), how), model, mask, L32(base, r23.u32 + 472u), L32(base, r23.u32 + 476u),
                    (1u - L32(base, kSlot)) & 1u,
                    copy ? "Rare's first-person bit: a first-person piece, never in the traced scene (pdz_pt_first_person_out_Tue15Dec)"
                         : "the model of the item in Jo's hidden hands, drawn in the view, WITHOUT Rare's first-person bit: stays in the traced scene");
      }
    }
    if (!first_out && !by_player && !is_body && !is_head && (mask & 1u) != 0u && model == g_held_model.load(std::memory_order_relaxed) && pdz::native::pt::HiddenItemsGlassOn() &&
        !(REXCVAR_GET(pdz_pt_cover_gun_held_Sat19Dec) && (g_w_body_mask.load(std::memory_order_relaxed) & 1u) != 0u)) // (Sat 19 Dec night: Rare draws Jo herself)
    {
      float at[3], by2[2], c[3] = {0.0f, 0.0f, 0.0f};
      uint32_t bones = 0;
      const uint32_t cam = L32(base, 0x82D69048u);
      if (cam >= 0x10000u && cam < 0xFFFF0000u && pdz::guestmem::Ok(base, cam + 948, 12) && JoPlace(base, r23.u32, at, by2, &bones))
      {
        for (uint32_t k = 0; k < 3; ++k)
        {
          c[k] = F32(base, cam + 948 + 4 * k);
        }
        const float dx = at[0] - c[0], dy = at[1] - c[1], dz = at[2] - c[2];
        copy = dx * dx + dy * dy + dz * dz < 150.0f * 150.0f;
      }
    }
    if (copy && !first_out && g_fp_copy[i].load(std::memory_order_relaxed) == 0)
    {
      static std::atomic<uint32_t> s_said{0};
      if (s_said.fetch_add(1, std::memory_order_relaxed) < 8)
      {
        std::string how;
        REXLOG_INFO("pdz_pt_full: pool slot {} ('{}') is the first-person copy of the held item (its model is the one in Jo's hidden hands, drawn "
                    "by Rare within 1.5 m of the camera): a first-person piece, not in the traced scene (pdz_pt_hidden_items_glass_Sun13Dec)",
                    i, AssetName(base, g_asset[i].load(std::memory_order_relaxed), how));
      }
    }
    g_fp_copy[i].store(copy ? 1 : 0, std::memory_order_relaxed);
    if (copy)
    {
      // it moves with the camera: never a still object of the kept scene (a camera standing still made it one, and its kept copy,
      // glass and all, stayed where the level camera had put it)
      g_still[i].store(0, std::memory_order_relaxed);
      if (pdz::native::pt::ObjectInScene(i))
      {
        pdz::native::pt::ObjectChanged(i);
      }
    }
  }
  // (Sat 5 Dec, part 6) outside the picture and "shown" counts only while the game lists it: what it showed once and has
  // taken away since (a case picked up) was asked for on and on, and stayed in the traced scene
  const bool listed = ListedNow(i);
  if ((mask & 0x11u) == 0 && !is_body && !is_head && g_shown[i].load(std::memory_order_relaxed) == 1 && (!listed || by_player))
  {
    g_w_unlisted.fetch_add(1, std::memory_order_relaxed);
  }
  uint8_t kind = 0;
  // (drawn in the view already: a third-person moment; not even a shadow caster there: hidden altogether)
  // (part 4) or neither, because it is outside the picture, and the game shows it (g_shown), it's no character and no model Rare never draws: also in the traced scene
  if ((mask & 0x11u) == 0x10u || ((mask & 0x11u) == 0 && !is_body && !is_head && listed && !by_player && g_shown[i].load(std::memory_order_relaxed) == 1 && !g_character[i].load(std::memory_order_relaxed) &&
                                 (g_drawn[i].load(std::memory_order_relaxed) || (g_undrawn[i].load(std::memory_order_relaxed) < 8 && g_model[model].load(std::memory_order_relaxed) != 2))))
  {
    if (is_body || is_head)
    {
      kind = player && (is_body || REXCVAR_GET(pdz_pt_full_player_head_Thu03Dec)) ? 1 : 0;
    }
    else if (player && (mask & 0x10u) && by_player)
    {
      kind = 1; // (part 4) the gun in her hands: with her body, seen by every ray but the eye's
    }
    else if (casters && (!by_player || !player) && !pdz::native::pt::ObjectInScene(i) && ((mask & 0x10u) || g_asked[i].load(std::memory_order_relaxed) < kAskedMost))
    {
     // (Wed 30 Dec, pdz_pt_pickups_not_forced_Wed30Dec) armour or a gun lying in the level (no character wears or holds it, not in
     // Jo's hands) is never forced: forced, its draw showed through walls (the owner, Subway, 19:31). Logged once per model.
     const uint8_t pickup = g_pickup[i].load(std::memory_order_relaxed);
     if (pickup != 0 && !by_player && !g_character[i].load(std::memory_order_relaxed) && REXCVAR_GET(pdz_pt_pickups_not_forced_Wed30Dec))
     {
       const uint32_t asset = g_asset[i].load(std::memory_order_relaxed);
       for (uint32_t k = 0; k < 64u; ++k)
       {
         uint32_t seen = g_pickup_said[k].load(std::memory_order_relaxed);
         if (seen == asset)
         {
           break;
         }
         if (seen == 0u && g_pickup_said[k].compare_exchange_strong(seen, asset, std::memory_order_relaxed))
         {
           float at[3] = {}, by2[2] = {};
           uint32_t bones = 0;
           JoPlace(base, r23.u32, at, by2, &bones);
           std::string how;
           REXLOG_INFO("pdz_pt_pickups_not_forced: '{}' ({}, pool slot {} at ({:.0f} {:.0f} {:.0f}), no character wears or holds it) is a pickup lying in "
                       "the level: NOT forced into Rare's passes as a hidden shadow caster (pass {}, view mask {:02X}). Once per model",
                       AssetName(base, asset, how), pickup == 1 ? "armour" : "a gun", i, at[0], at[1], at[2], mode, mask);
           break;
         }
         if (seen == asset)
         {
           break;
         }
       }
     }
     else
     {
      kind = 2;
      g_w_casters.fetch_add(1, std::memory_order_relaxed);
      // (Wed 30 Dec, pdz_pt_hidden_not_first_person_Wed30Dec) with Rare's first-person word the renderer would put it on the
      // first-person list (drawn in front of every wall, not marked for the trace alone): not listed. Logged once per slot and state.
      const bool fp_word = RareFirstPerson(base, r23.u32);
      const bool not_listed = fp_word && REXCVAR_GET(pdz_pt_hidden_not_first_person_Wed30Dec);
      static std::atomic<uint8_t> s_said[8192];
      static std::atomic<uint32_t> s_lines{0};
      const uint8_t bit = fp_word ? (not_listed ? 4u : 2u) : 1u;
      if (i < 8192u && !(s_said[i].fetch_or(bit, std::memory_order_relaxed) & bit) && (fp_word || NearLogActive()) &&
          s_lines.fetch_add(1, std::memory_order_relaxed) < 400u)
      {
        float at[3] = {}, by2[2] = {};
        uint32_t bones = 0;
        JoPlace(base, r23.u32, at, by2, &bones);
        std::string how;
        REXLOG_INFO("pdz_pt_hidden_not_first_person: pool slot {} ('{}') at ({:.0f} {:.0f} {:.0f}), a hidden shadow caster forced for the trace in pass {}: "
                    "view mask {:02X}, flag words {:08X} {:08X} (buffer slot {}): {}",
                    i, AssetName(base, g_asset[i].load(std::memory_order_relaxed), how), at[0], at[1], at[2], mode, mask, L32(base, r23.u32 + 472u),
                    L32(base, r23.u32 + 476u), (1u - L32(base, kSlot)) & 1u,
                    !fp_word ? "no first-person word" : not_listed ? "Rare's FIRST-PERSON word: NOT listed" : "Rare's FIRST-PERSON word: listed (the switch is off)");
      }
      if (not_listed)
      {
        kind = 0;
      }
     }
    }
  }
  g_force[i].store(kind, std::memory_order_relaxed);
  if (NearLogActive())
  {
    float at[3], by[2], c[3] = {0.0f, 0.0f, 0.0f};
    uint32_t bones = 0;
    const uint32_t cam = L32(base, 0x82D69048u);
    if (cam >= 0x10000u && cam < 0xFFFF0000u && pdz::guestmem::Ok(base, cam + 948, 12))
    {
      for (uint32_t k = 0; k < 3; ++k)
      {
        c[k] = F32(base, cam + 948 + 4 * k);
      }
    }
    bool near = false;
    if (JoPlace(base, r23.u32, at, by, &bones))
    {
      const float dx = at[0] - c[0], dy = at[1] - c[1], dz = at[2] - c[2];
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      near = d < float(REXCVAR_GET(pdz_pt_obj_near_log_Sun13Dec));
      if (near)
      {
        g_near_lines.fetch_add(1, std::memory_order_relaxed);
        std::string how;
        REXLOG_INFO("pdz_pt_near: frame {} pass {} slot {} '{}' at ({:.0f} {:.0f} {:.0f}) {:.0f} cm | mask {:02X} drawn {} shown {} listed {} character {} "
                    "still {} in scene {} undrawn {} by_player {} -> force {}",
                    g_frame_no.load(std::memory_order_relaxed), mode, i, AssetName(base, g_asset[i].load(std::memory_order_relaxed), how), at[0], at[1], at[2], d,
                    mask, g_drawn[i].load(std::memory_order_relaxed) ? 1 : 0, g_shown[i].load(std::memory_order_relaxed), listed ? 1 : 0,
                    g_character[i].load(std::memory_order_relaxed), g_still[i].load(std::memory_order_relaxed), pdz::native::pt::ObjectInScene(i) ? 1 : 0,
                    g_undrawn[i].load(std::memory_order_relaxed), by_player ? 1 : 0, kind);
      }
    }
    g_near[i].store(near ? 1 : 0, std::memory_order_relaxed);
  }
  if (kind)
  {
    r11.u64 = uint64_t(r11.u32 | (1u << shift));
  }
  // (Mon 7 Dec, TRACK B, testing) pdz_pt_jo_log_Mon07Dec: Jo and everything within 3 m of her, every N-th frame
  if (const int32_t every = REXCVAR_GET(pdz_pt_jo_log_Mon07Dec); every > 0 && chr_ok && body && pdz::guestmem::Ok(base, chr, 0x1690))
  {
    const uint32_t frame = g_frame_no.load(std::memory_order_relaxed);
    if (frame % uint32_t(every) == 0 && (mask != 0 || is_body || is_head))
    {
      float at[3], by[2], jo[3];
      uint32_t bones = 0;
      for (uint32_t k = 0; k < 3; ++k)
      {
        jo[k] = F32(base, chr + 0x30 + 4 * k);
      }
      if (JoPlace(base, r23.u32, at, by, &bones))
      {
        const float dx = at[0] - jo[0], dy = at[1] - jo[1], dz = at[2] - jo[2];
        if (is_body || is_head || (dx * dx + dz * dz < 300.0f * 300.0f && std::fabs(dy) < 400.0f))
        {
          if (g_jo_log_frame.exchange(frame, std::memory_order_relaxed) != frame)
          {
            const uint32_t cam = L32(base, 0x82D69048u);
            float c[3] = {0.0f, 0.0f, 0.0f};
            if (cam >= 0x10000u && cam < 0xFFFF0000u && pdz::guestmem::Ok(base, cam + 948, 12))
            {
              for (uint32_t k = 0; k < 3; ++k)
              {
                c[k] = F32(base, cam + 948 + 4 * k);
              }
            }
            float bat[3], bby[2], hat[3], hby[2];
            uint32_t bb = 0, hb = 0;
            JoPlace(base, body, bat, bby, &bb);
            const bool head_ok = InPool(head) && JoPlace(base, head, hat, hby, &hb);
            REXLOG_INFO("pdz_pt jo: frame {} Jo ({:.1f} {:.1f} {:.1f}) yaw {:.1f} pitch {:.1f} height {:.1f} crouch {:.2f} | camera ({:.1f} {:.1f} {:.1f}) = "
                        "{:.1f} above her | hidden body slot {} at ({:.1f} {:.1f} {:.1f}) bones {} y {:.1f}..{:.1f} | head slot {} at ({:.1f} {:.1f} {:.1f}) y {:.1f}..{:.1f}",
                        frame, jo[0], jo[1], jo[2], F32(base, chr + 0x1670), F32(base, chr + 0x1674), F32(base, chr + 0x1678), F32(base, chr + 0x1684),
                        c[0], c[1], c[2], c[1] - jo[1], InPool(body) ? (body - kPool) >> 9 : 9999u, bat[0], bat[1], bat[2], bb, bby[0], bby[1],
                        head_ok ? (head - kPool) >> 9 : 9999u, head_ok ? hat[0] : 0.0f, head_ok ? hat[1] : 0.0f, head_ok ? hat[2] : 0.0f, head_ok ? hby[0] : 0.0f,
                        head_ok ? hby[1] : 0.0f);
          }
          REXLOG_INFO("pdz_pt jo: frame {} pass {} slot {} model {:08X} mask {:02X} {} at ({:.1f} {:.1f} {:.1f}) = ({:.1f} {:.1f} {:.1f}) from Jo, bones {} y {:.1f}..{:.1f} | "
                      "held {} shown {} listed {} character {} in scene {} -> {}",
                      frame, mode, i, L32(base, r23.u32), mask, is_body ? "BODY" : is_head ? "HEAD" : "piece", at[0], at[1], at[2], dx, dy, dz, bones, by[0], by[1],
                      by_player ? 1 : 0, g_shown[i].load(std::memory_order_relaxed), listed ? 1 : 0, g_character[i].load(std::memory_order_relaxed),
                      pdz::native::pt::ObjectInScene(i) ? 1 : 0,
                      kind == 1 ? "her hidden body (capture only, marked)" : kind == 2 ? "a hidden shadow caster (capture only, NOT marked as hers)" : (mask & 1u) ? "Rare draws it" : "left alone");
        }
      }
    }
  }
}

// The object renderer's loop, before 82411C74 (r30 = the instance about to be drawn): in a main pass the draws that
// follow carry the object's pool slot and what the native renderer should do with it.
void PdzPtPlayerObject_Thu03Dec(PPCRegister &r30)
{
  uint32_t info = 0;
  const bool objects = ObjectsOn() && g_view_drawn == 0, player = PlayerOn() && g_view_drawn == 0;
  if ((objects || player || OneJo()) && InPool(r30.u32)) // (Sun 6 Dec: with one Jo, also once tracing went off since the mask hook)
  {
    const uint8_t *base = rex::Runtime::instance()->virtual_membase();
    const uint32_t mode = L32(base, kRenderMode);
    if (mode == 0 || mode == 1 || mode == 7 || mode == 8)
    {
      const uint32_t i = (r30.u32 - kPool) >> 9;
      const uint8_t forced = g_force[i].load(std::memory_order_relaxed);
      // (Sun 6 Dec, pdz_pt_one_jo_Sun06Dec) what the mask hook made the game draw for the trace is never drawn to the picture,
      // whatever was switched since (tracing off or on, an inset's camera): Jo's own body was drawn there as a second Jo
      if (forced == 1 && OneJo())
      {
        info = (i + 1u) | pdz::native::manga::kObjPlayer;
        g_marked.fetch_add(1, std::memory_order_relaxed);
      }
      else if (player && forced == 1)
      {
        info = (i + 1u) | pdz::native::manga::kObjPlayer;
        g_marked.fetch_add(1, std::memory_order_relaxed);
      }
      else if (objects)
      {
        info = (i + 1u) | (pdz::native::pt::ObjectEpoch(i) << 24);
        info |= g_person[i].load(std::memory_order_relaxed) != 0 && pdz::native::pt::PersonRuleOn() ? 0x4000u : 0u; // (Wed 16 Dec, part C)
        if (g_fp_copy[i].load(std::memory_order_relaxed) != 0)
        {
          info |= 0x800000u; // (Sun 13 Dec overnight, Fix 3) the held item's first-person copy: as Rare's first-person drawer marks its draws
        }
        if (forced == 2)
        {
          info |= pdz::native::manga::kObjHidden;
        }
        if (!g_character[i].load(std::memory_order_relaxed) && g_still[i].load(std::memory_order_relaxed) >= StillFrames(i))
        {
          if (pdz::native::pt::ObjectInScene(i))
          {
            info |= pdz::native::manga::kObjSkip;
            g_asked[i].store(0, std::memory_order_relaxed);
            g_w_skip.fetch_add(1, std::memory_order_relaxed);
          }
          else if (!pdz::native::pt::StaticFull() && !g_by_player[i].load(std::memory_order_relaxed))
          {
            info |= pdz::native::manga::kObjScan;
            g_asked[i].store(uint16_t(std::min<uint32_t>(g_asked[i].load(std::memory_order_relaxed) + 1u, kAskedMost)), std::memory_order_relaxed);
            g_w_scan.fetch_add(1, std::memory_order_relaxed);
          }
        }
      }
    }
  }
  // (Tue 15 Dec, item 5: pdz_pt_first_person_out_Tue15Dec) an instance with Rare's first-person bit: its draws carry the
  // first-person mark (as Rare's first-person drawer's do) in EVERY pass of the main view, not only the main passes above: the
  // glass Rare draws for it outside them came with no object word at all. Never her hidden body or the gun in its hands
  // (forced 1): those stay in the traced scene, seen by every ray but the eye's
  if (g_view_drawn == 0 && InPool(r30.u32) && (info & pdz::native::manga::kObjPlayer) == 0 && pdz::native::pt::FirstPersonOutOn() &&
      g_force[(r30.u32 - kPool) >> 9].load(std::memory_order_relaxed) != 1 && RareFirstPerson(rex::Runtime::instance()->virtual_membase(), r30.u32))
  {
    info = (((r30.u32 - kPool) >> 9) + 1u) | 0x800000u;
  }
  // (Tue 15 Dec night, 3.1: pdz_pt_first_person_lock_Tue15Dec) the same instances, marked for the capture of their see-through pieces
  // alone (bit 0x2000: nothing else reads it): those go into the traced scene fixed to this frame's camera, as the gun is
  if (g_view_drawn == 0 && InPool(r30.u32) && (info & pdz::native::manga::kObjPlayer) == 0 && pdz::native::pt::FirstPersonLockOn() &&
      g_force[(r30.u32 - kPool) >> 9].load(std::memory_order_relaxed) != 1 && RareFirstPerson(rex::Runtime::instance()->virtual_membase(), r30.u32))
  {
    info |= 0x2000u;
  }
  // (Sun 6 Dec, testing aid, costs nothing until it happens) a draw the trace made the game list that goes to the picture as
  // it is: a second Jo. Logged at its first 20 times and every 200th after
  const uint32_t leak_mode = InPool(r30.u32) ? L32(rex::Runtime::instance()->virtual_membase(), kRenderMode) : 99u;
  if ((leak_mode == 0 || leak_mode == 1 || leak_mode == 7 || leak_mode == 8) && g_force[(r30.u32 - kPool) >> 9].load(std::memory_order_relaxed) == 1 &&
      (info & pdz::native::manga::kObjPlayer) == 0) // (the main passes only: elsewhere Rare draws her itself, her shadow)
  {
    static std::atomic<uint32_t> s_leaks{0};
    const uint32_t n = s_leaks.fetch_add(1, std::memory_order_relaxed) + 1u;
    if (n <= 20 || n % 200 == 0)
    {
      REXLOG_WARN("pdz_pt one Jo: an object the trace had the game list (her body, head or gun) was drawn into the picture "
                  "({} times so far; tracing {}, her body {}, second camera {}, pass {})",
                  n, pdz::native::pt::FullOn(), PlayerOn(), g_view_drawn, leak_mode);
    }
  }
  // (Wed 30 Dec, part 2 of the last fixes, testing aid) a hidden shadow caster (forced 2) the renderer draws in a pass that does not
  // mark it for the trace alone: the first 4 of each pass, with the object word its draws carry
  if (InPool(r30.u32) && g_force[(r30.u32 - kPool) >> 9].load(std::memory_order_relaxed) == 2 && (info & pdz::native::manga::kObjHidden) == 0)
  {
    const uint8_t *b2 = rex::Runtime::instance()->virtual_membase();
    const uint32_t m2 = L32(b2, kRenderMode);
    static std::atomic<uint32_t> s_by_mode[16];
    if (s_by_mode[m2 & 15u].fetch_add(1, std::memory_order_relaxed) < 4)
    {
      std::string how;
      const uint32_t i2 = (r30.u32 - kPool) >> 9;
      REXLOG_INFO("pdz_pt_hidden_draw: pool slot {} ('{}'), a hidden shadow caster the trace had listed, is drawn in pass {} (second camera {}) with "
                  "object word {:08X}: NOT marked for the trace alone; flag words {:08X} {:08X}",
                  i2, AssetName(b2, g_asset[i2].load(std::memory_order_relaxed), how), m2, g_view_drawn, info, L32(b2, r30.u32 + 472u), L32(b2, r30.u32 + 476u));
    }
  }
  g_near_slot = -1;
  if (InPool(r30.u32) && g_near[(r30.u32 - kPool) >> 9].load(std::memory_order_relaxed) && NearLogActive())
  {
    g_near_slot = int32_t((r30.u32 - kPool) >> 9);
    g_near_lines.fetch_add(1, std::memory_order_relaxed);
    REXLOG_INFO("pdz_pt_near: frame {} slot {} drawn now with object word {:08X} (mode {})", g_frame_no.load(std::memory_order_relaxed),
                (r30.u32 - kPool) >> 9, info, L32(rex::Runtime::instance()->virtual_membase(), kRenderMode));
  }
  pdz::native::manga::g_pt_object = info;
}

REX_HOOK_RAW(sub_82627CC8)
{
  const uint32_t object = ctx.r3.u32;
  __imp__sub_82627CC8(ctx, base);
  if (ShownPass *p = g_shown_pass; p && (ctx.r3.u32 & 0xFFu) != 0 && p->n < 512)
  {
    p->object[p->n++] = object;
  }
}
// After Rare's visibility pass over an object: what the game says about it.
static void NoteObject(const uint8_t *base, uint32_t object, uint32_t view, const ShownPass &pass, uint32_t room)
{
  if (object < 0x10000u || object >= 0xFFFF0000u || L32(base, object + 76) == 0)
  {
    return;
  }
  const uint32_t inst = L32(base, object + 72);
  if (!InPool(inst))
  {
    return;
  }
  const uint32_t vb = view >= 0x10000u ? L32(base, view + 20) : 0;
  const uint32_t vn = vb >= 0x10000u ? L32(base, vb + 64) & 15u : 0;
  bool shown = false;
  for (uint32_t i = 0; i < pass.n && !shown; ++i)
  {
    shown = pass.object[i] == object;
  }
  const uint32_t i = (inst - kPool) >> 9;
  g_listed[i].store(g_frame_no.load(std::memory_order_relaxed), std::memory_order_relaxed);
  g_room[i].store(room, std::memory_order_relaxed);
  bool character = false;
  uint32_t o = object;
  for (uint32_t up = 0; up < 4 && o >= 0x10000u && o < 0xFFFF0000u && !character; ++up)
  {
    const uint32_t type = L32(base, o + 12);
    character = type == 33u;
    o = L32(base, o + 92); // what it hangs on
  }
  if (vn == 0)
  {
    g_in_picture[i].store(uint8_t(((uint32_t(base[object + 36]) << 8) | base[object + 37]) & 1u), std::memory_order_relaxed);
  }
  if (pdz::native::pt::CharNamesWanted())
  {
    // (Tue 8 Dec, TRACK B) the slot's name for the character materials census and table: Rare's type and model name
    // (its setup's, +84 -> +140) of the object and of what it hangs on (+92), at most 4 up. Read only
    static uint32_t s_named[kSlots];
    static bool s_surfaces = false;
    if (!s_surfaces && pdz::native::pt::CharCensusOn())
    {
      // Rare's surface types by number (the names' table at 82D22AD0, as pt_surface_probe_Mon07Dec.cpp reads it), once
      s_surfaces = true;
      std::string all;
      for (uint32_t s = 0; s < 64; ++s)
      {
        const uint32_t p = L32(base, 0x82D22AD0u + 4u * s);
        std::string t;
        for (uint32_t k = 0; p >= 0x82000000u && p < 0x83400000u && k < 48 && base[p + k] >= 32 && base[p + k] < 127; ++k)
        {
          t.push_back(char(base[p + k]));
        }
        all += (s ? ", " : "") + std::to_string(s) + " " + (t.empty() ? std::string("-") : t);
      }
      REXLOG_INFO("pdz_pt_chars: Rare's surface types: {}", all);
    }
    if (s_named[i] != object)
    {
      s_named[i] = object;
      std::string text;
      uint32_t at = object;
      for (uint32_t up = 0; up < 4 && at >= 0x10000u && at < 0xFFFF0000u && pdz::guestmem::Ok(base, at, 96); ++up)
      {
        const uint32_t setup = L32(base, at + 84);
        const uint32_t name = setup >= 0x10000u && pdz::guestmem::Ok(base, setup, 144) ? L32(base, setup + 140) : 0;
        std::string s;
        if (name >= 0x10000u && pdz::guestmem::Ok(base, name, 96))
        {
          const char *c = reinterpret_cast<const char *>(base + name);
          for (size_t k = 0; k < 95 && c[k] >= 32 && c[k] < 127; ++k)
          {
            s.push_back(c[k]);
          }
        }
        text += (up ? " < " : "") + std::string("type ") + std::to_string(L32(base, at + 12)) + " " + (s.empty() ? std::string("-") : s);
        at = L32(base, at + 92);
      }
      pdz::native::pt::CharCensusName(i, text);
    }
  }
  if (character && !g_character[i].exchange(1, std::memory_order_relaxed))
  {
    pdz::native::pt::ObjectChanged(i);
  }
  else if (!character)
  {
    g_character[i].store(0, std::memory_order_relaxed);
  }
  if (g_shown[i].exchange(shown ? 1 : 2, std::memory_order_relaxed) == 1 && !shown)
  {
    pdz::native::pt::ObjectChanged(i); // the game hides it now (picked up, blown up): out of the static scene
  }
}
static void NoteRoom(const uint8_t *base, uint32_t list, uint32_t count, uint32_t view, const ShownPass &pass)
{
  if (count == 0)
  {
    return;
  }
  if (count > 4096 || list < 0x10000u || pass.n >= 512)
  {
    g_rooms_partial.store(true, std::memory_order_relaxed);
    return;
  }
  if (const uint32_t at = g_rooms_n.fetch_add(1, std::memory_order_relaxed); at < kRoomsMost)
  {
    g_rooms[at].store(list, std::memory_order_relaxed);
  }
  for (uint32_t k = 0; k < count; ++k)
  {
    NoteObject(base, L32(base, list + 4 * k), view, pass, list);
  }
}
REX_HOOK_RAW(sub_82627DE8)
{
  if (!pdz::native::pt::FullOn())
  {
    __imp__sub_82627DE8(ctx, base);
    return;
  }
  const uint32_t list = ctx.r5.u32, count = ctx.r6.u32, view = ctx.r3.u32;
  ShownPass pass, *before = g_shown_pass;
  g_shown_pass = &pass;
  __imp__sub_82627DE8(ctx, base);
  g_shown_pass = before;
  NoteRoom(base, list, count, view, pass);
}
REX_HOOK_RAW(sub_826282A0)
{
  if (!pdz::native::pt::FullOn())
  {
    __imp__sub_826282A0(ctx, base);
    return;
  }
  const uint32_t list = ctx.r5.u32, count = ctx.r6.u32, view = ctx.r3.u32;
  ShownPass pass, *before = g_shown_pass;
  g_shown_pass = &pass;
  __imp__sub_826282A0(ctx, base);
  g_shown_pass = before;
  NoteRoom(base, list, count, view, pass);
}

// (part 5) An object that stands in no room: the pass asks for it alone (before, such an object joined the traced scene only
// once Rare had drawn it).
REX_HOOK_RAW(sub_82628568)
{
  if (!pdz::native::pt::FullOn())
  {
    __imp__sub_82628568(ctx, base);
    return;
  }
  const uint32_t view = ctx.r3.u32, object = ctx.r4.u32;
  ShownPass pass, *before = g_shown_pass;
  g_shown_pass = &pass;
  __imp__sub_82628568(ctx, base);
  g_shown_pass = before;
  NoteObject(base, object, view, pass, 0);
}

REX_HOOK_RAW(sub_824119A0)
{
  g_view_drawn = ctx.r7.u32; // (Fri 4 Dec, part 4) which view (0 the main one; the game can show a second camera in a small inset)
  __imp__sub_824119A0(ctx, base);
  pdz::native::manga::g_pt_object = 0; // (the last object of the loop)
  g_near_slot = -1;
}

// (Fri 4 Dec, part 4) Rare's drawer of the player's first-person hands and gun. They stand at the eye by a projection of
// their own (the left arm waits in its rest pose beside it), so they are no part of the traced scene: her body and the
// gun it holds are (above).
REX_HOOK_RAW(sub_82412388)
{
  const uint32_t before = pdz::native::manga::g_pt_object;
  pdz::native::manga::g_pt_object = 0x800000u;
  __imp__sub_82412388(ctx, base);
  pdz::native::manga::g_pt_object = before;
}

// (Sun 6 Dec, CLUB) for the traced passes: reflections leaving a surface near the eye do not meet Jo's own body
namespace pdz::native::pt
{
  bool OneJoOn() { return FullOn() && REXCVAR_GET(pdz_pt_one_jo_Sun06Dec); }
  int32_t BodyReflMinCm() { return REXCVAR_GET(pdz_pt_body_refl_min_cm_Sun06Dec); }
  bool PlayerModelOn() { return FullOn() && (REXCVAR_GET(pdz_pt_player_model_Mon07Dec) || Recommended("pdz_pt_player_model_Mon07Dec")); } // (Mon 7 Dec, part 2)
  bool HiddenItemsGlassOn() { return FullOn() && (REXCVAR_GET(pdz_pt_hidden_items_glass_Sun13Dec) || Recommended("pdz_pt_hidden_items_glass_Sun13Dec")); } // (Sun 13 Dec overnight, Fix 3; TEST preset)
  bool HiddenGlassOn() { return FullOn() && (REXCVAR_GET(pdz_pt_hidden_glass_Mon07Dec) || Recommended("pdz_pt_hidden_glass_Mon07Dec")); } // (Mon 7 Dec, TRACK B)
  bool FirstPersonLockOn() { return FullOn() && REXCVAR_GET(pdz_pt_first_person_lock_Tue15Dec) && !FirstPersonOutOn(); } // (Tue 15 Dec night, 3.1)
  bool FirstPersonOutOn() { return FullOn() && (REXCVAR_GET(pdz_pt_first_person_out_Tue15Dec) || TuePresetFirstPerson()); } // (Tue 15 Dec, item 5; in the Rare-first preset)
  bool JoLogOn() { return REXCVAR_GET(pdz_pt_jo_log_Mon07Dec) > 0; }
  bool GunGlassOn() { return FullOn() && (REXCVAR_GET(pdz_pt_gun_glass_Wed09Dec) || Recommended("pdz_pt_gun_glass_Wed09Dec")); } // (p40: in the preset) // (Wed 9 Dec, TRACK B)
  bool CaseGlassOn() { return FullOn() && (REXCVAR_GET(pdz_pt_case_glass_Wed09Dec) || Recommended("pdz_pt_case_glass_Wed09Dec")); } // (p40: in the preset) // (Wed 9 Dec, TRACK B)
  uint32_t PtDebugState();     // transparency_water.cpp (testing)
  uint32_t PtDebugBlockEnd();
  uint32_t PtDebugBlockBit();
  int32_t NearSlotNow() { return g_near_slot; } // (testing)
  // (Sun 13 Dec, testing) a recorded draw carrying an object word: logged when that object is one of the near ones
  void NearDrawNote(uint32_t pt_info, uint32_t reserved, uint32_t caller)
  {
    if (pt_info == 0 && g_near_slot < 0)
    {
      return;
    }
    const uint32_t slot = pt_info ? (pt_info & 0xFFFu) - 1u : uint32_t(g_near_slot);
    if (slot < kSlots && g_near[slot].load(std::memory_order_relaxed) && NearLogActive())
    {
      g_near_lines.fetch_add(1, std::memory_order_relaxed);
      const uint32_t st = PtDebugState();
      REXLOG_INFO("pdz_pt_near: frame {} draw recorded for slot {}: object word {:08X} marks {:04X} caller {:08X}{} | drawer depth {} level call {} (depth {}) "
                  "block end {:08X} bit {}", g_frame_no.load(std::memory_order_relaxed), slot, pt_info, reserved, caller,
                  (reserved & 0x4000u) ? " = NOT DRAWN TO THE PICTURE" : "", st & 0xFFu, (st >> 8) & 1u, (st >> 12) & 0xFu, PtDebugBlockEnd(), PtDebugBlockBit());
    }
  }
  bool GlassDepthWriteOn() { return FullOn() && REXCVAR_GET(pdz_pt_glass_depth_write_Wed09Dec); } // (Wed 9 Dec, TRACK B)
  // (Mon 14 Dec, Part 1, testing) where a pool slot's object stands now (its world matrix's place) and its model, for the motion log
  bool ObjectPlaceForLog(uint32_t index, float at[3], uint32_t *model, uint32_t *forced, uint32_t *character)
  {
    at[0] = at[1] = at[2] = 0.0f;
    *model = *forced = *character = 0;
    if (index >= kSlots)
    {
      return false;
    }
    const uint8_t *base = rex::Runtime::instance()->virtual_membase();
    const uint32_t inst = kPool + index * kInstance;
    float by[2];
    uint32_t bones = 0;
    *model = L32(base, inst);
    *forced = g_force[index].load(std::memory_order_relaxed);
    *character = g_character[index].load(std::memory_order_relaxed);
    return JoPlace(base, inst, at, by, &bones);
  }
} // namespace pdz::native::pt
