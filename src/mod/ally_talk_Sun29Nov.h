// Ally talk (Sun 29 Nov 2026): what Dr Carroll's orders (carroll_orders_Sat28Nov.cpp) and the Jungle pilot's orders
// (jungle_pilot_Sun29Nov.cpp) share, all of it Rare's own machinery:
//   - Rare's 3-way prompt (the CommsRing) on a level script: shown by sub_82151F48 (script, ids LEFT / UP / RIGHT, the
//     player, the speaker), hidden by sub_82152050; the pick comes back in script +0x3C8 as the label id; script
//     +0x3D0 is set while a prompt is up. An id of 0 leaves that slot empty (Rare refuses only three zeros, 82263878);
//   - labels of ours (text that does not exist in the game): ids answered by the text-by-id hook (sub_8264FF00);
//   - Rare's green crosshair: the object under the player's crosshair (+0x1F34) is the character (or a part of his,
//     +0x5C) and Rare's colour test sub_8254E1C0 answers 2 (a friend);
//   - a speech list in Rare's format (header 0x28 bytes, then 80-byte nodes: node 0's three options carry Jo's cue
//     and the reply node's id; a reply node carries the speaker's line and a result) and Rare's Jo-AI conversation
//     task (class 82093470, ctor sub_821E1740) started on the speaker past its walk-up, in its speak state.
#pragma once

#include <cstdint>

#include <rex/ppc/context.h>

namespace pdz::allytalk
{
  // Our label: the CommsRing shows `text` for `id` (ids of ours are 0x5A5A00xx). Guest memory, kept for the run.
  bool SetLabel(uint32_t id, const char *text);

  // Rare's prompt on a level script.
  bool PromptUp(const uint8_t *base, uint32_t script);
  bool ShowPrompt(PPCContext &ctx, uint8_t *base, uint32_t script, uint32_t left, uint32_t up, uint32_t right,
                  uint32_t player, uint32_t speaker);
  void HidePrompt(PPCContext &ctx, uint8_t *base, uint32_t script);
  uint32_t Pick(const uint8_t *base, uint32_t script);

  // Rare's green crosshair on `who` for `player`.
  bool GreenOn(PPCContext &ctx, uint8_t *base, uint32_t player, uint32_t who);

  // One prompt slot of a speech list: its label id (0 = empty slot), Jo's cue, and the result its reply node ends with.
  struct Slot
  {
    uint32_t label = 0;
    const char *jo_cue = nullptr;
    uint8_t result = 0;
  };
  // A list in Rare's format: node 0's options LEFT / UP / RIGHT lead to reply nodes 1 / 2 / 3, each saying
  // `reply_cue` and ending with its slot's result. Guest memory (the system heap), kept for the run; 0 on failure.
  uint32_t BuildList(uint8_t *base, const char *reply_cue, const Slot &left, const Slot &up, const Slot &right);
  // Rare's option code for a pick (821E2188-821E21C0): LEFT 2, RIGHT 3, UP 4.
  inline uint8_t PickCode(int slot) { return slot == 0 ? 2 : slot == 2 ? 3 : 4; } // slot 0 LEFT, 1 UP, 2 RIGHT

  // What the conversation task's start and end touch on the speaker: his list, its entry node, "conversation done"
  // (+0x187C bit 0x80000000) and the break bit (+0x1884 bit 0x1).
  struct Saved
  {
    uint32_t list = 0;
    uint8_t entry = 0;
    uint32_t done_bit = 0, break_bit = 0;
  };
  // Rare's conversation task on `speaker`, Jo its target, our list, started on Jo's line for `code`. 0 on failure.
  uint32_t StartTalk(PPCContext &ctx, uint8_t *base, uint32_t speaker, uint32_t jo, uint32_t list, uint8_t code,
                     Saved &saved);
  void RestoreSpeaker(uint8_t *base, uint32_t speaker, const Saved &saved);

  // Before Rare's update of a conversation of ours: its state 0 (the walk-up, Jo's hands) goes straight to state 7
  // (speak) with the pick made; Rare's fail result 1 (a break-off: the speaker would be marked for a fight) becomes
  // `none_result`. Returns a short note of what was changed ("" for nothing).
  const char *PrepareTalk(uint8_t *base, uint32_t task, uint32_t none_result);
  // Rare's "holds a weapon" test answers no while this is set (around the update of a conversation of ours).
  void SetInTalk(bool on);

  // A task's queue (+0x28) cleared (sub_8217FF00); Rare's look-at task (sub_821A1538) pushed on it.
  void ClearQueue(PPCContext &ctx, uint8_t *base, uint32_t queue);
  void LookAt(PPCContext &ctx, uint8_t *base, uint32_t queue, uint32_t object);
  // Rare's sight test between two characters (sub_82517410, rooms: as Rare's own AI states use it).
  bool Sees(PPCContext &ctx, uint8_t *base, uint32_t who, uint32_t object);
  // A fight near the player: a live guard-class character within 25 m of her, alerted and seeing a live hostile now.
  bool FightNear(const uint8_t *base, uint32_t player, uint32_t ally);

  // A steadier prompt (Sun 29 Nov polish): the prompt SHOWS on Rare's green crosshair; once up it is KEPT while Jo's
  // aim line stays within pdz_ally_prompt_keep_deg_Sun29Nov of the ally's body (her view yaw +0x1670 against the
  // direction to him, less his half-width, 25 cm, at that distance; her view pitch +0x1674 within 30 degrees), and it
  // HIDES only after pdz_ally_prompt_grace_s_Sun29Nov with neither. Returns how far the aim is off his body in degrees
  // (0 = on him; a large value when not near).
  float AimOffDeg(const uint8_t *base, uint32_t player, uint32_t who);
  double KeepDeg();   // pdz_ally_prompt_keep_deg_Sun29Nov
  double GraceS();    // pdz_ally_prompt_grace_s_Sun29Nov
  // The prompt's labels for every ally, from now on: LEFT = stay (WAIT / HOLD), UP = FOLLOW, RIGHT = the extra order
  // (LEAD ON), empty if there is none.

  // Rare's movement pace for a character's AI walks: his movement tuning (+0x30F0) +0xB8 from Rare's tuning entry
  // `entry`, clamped to his +0xBC, exactly as Rare's escort and Carroll tasks set it (8230A9A0, 822BD55C). Entries seen:
  // 0x6C (the pilot's walk to his jetpack spot), 0x6D (the pilot's following; Carroll leading with Jo over 7 m away),
  // 0x6E (Carroll leading with Jo within 7 m). Returns the value set (or -1).
  float SetMovePace(PPCContext &ctx, uint8_t *base, uint32_t character, uint32_t entry);

  // Rare's conversation task's fields.
  constexpr uint32_t kConvVtable = 0x82093470;
  constexpr uint32_t kConvStatus = 0xC, kConvCharacter = 0x10, kConvResult = 0x20, kConvState = 0x38;
  constexpr uint32_t kConvNode = 0x48, kConvPick = 0x49, kConvTarget = 0x64;
} // namespace pdz::allytalk
