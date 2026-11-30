// Boss taunt exchanges (Sun 29 Nov 2026): one path for every boss whose taunts Rare recorded with Jo's answers but
// never wired (Mai Hem on Outpost and in the Mansion, Zhang Li, the Brothers). The Outpost comebacks were its model.
//
// An exchange: the boss's recorded taunt through the level's radio queue with the boss as the speaker (as Rare plays
// Mai Hem's Outpost taunts), or Rare's own taunt followed; once the line has ended (Rare's radio tests 822011B0 /
// 82201268), Rare's prompt on the level script (82151F48) with Rare's own labels TAUNT / INSULT / RIDICULE (text ids
// 0x84 / 0x17D / 0x17E, the labels of Killian's list) for 6 s, no aiming needed; any pick: Jo's matching cue through
// the radio queue WITH JO AS THE SPEAKER (as Rare plays Jo's own level lines: her speech component and Rare's ducking),
// then the boss's recorded reaction if there is one, once Jo's line has ended. No answer: nothing. No task on the boss:
// he or she fights on throughout. Lines only, no gameplay effect.
//
// Never while a cutscene plays, another conversation runs, a radio line plays or is queued, or a prompt is up; not in
// Counter-Op games; dropped if the boss dies or the player is gone.
//
// Night of Sun 29 Nov: nothing of ours is said over another line of the same speaker; one of Rare's own lines of the
// boss wins over ours (ours is stopped, the reaction dropped); the reaction waits for the END of Jo's answer; Jo's
// answer is the take sorted to the button picked (pdz_taunt_button_lines_Sun29Nov); everything is forgotten at a
// level start (a mission restart included).
#pragma once

#include <cstdint>

#include <rex/ppc/context.h>

namespace pdz::tauntx
{
  struct Spec
  {
    const char *tag = "";            // for the log, e.g. "Zhang Li TAUNT_A"
    const char *boss_cue = nullptr;  // XACT_SOUNDBANK_... (nullptr: Rare's own line is already playing)
    const char *jo_cue = nullptr;    // XACT_SOUNDBANK_...
    const char *reaction = nullptr;  // XACT_SOUNDBANK_... or nullptr
  };

  // True when nothing stands in the way of an exchange now (see above).
  bool CanStart(PPCContext &ctx, uint8_t *base);
  // Our own exchange: the boss's taunt is queued with `boss` as the speaker. False if it could not start.
  bool Start(PPCContext &ctx, uint8_t *base, const Spec &spec, uint32_t boss);
  // Rare has just asked for the boss's taunt `rare_cue` (its full name, kept by the caller; no game call here: safe
  // from the cue-name hook): the prompt follows it.
  void Follow(const uint8_t *base, const Spec &spec, uint32_t boss, const char *rare_cue);
  bool Busy();
  // The speaker says nothing now: no line of his own speech component, no radio line of his playing or waiting.
  bool SpeakerQuiet(const uint8_t *base, uint32_t who);
  // True once when the taunt `boss_cue` (the pointer given to Start) was the last one to give way to Rare's own line
  // of the boss before its prompt: the caller may say it again.
  bool WasCut(const char *boss_cue);
  // Each frame from a level's own update (the game's thread).
  void Tick(PPCContext &ctx, uint8_t *base);
  // A single line through the radio queue, `speaker` 0 for none (Chandra's way) or the character who says it.
  bool Say(PPCContext &ctx, uint8_t *base, const char *cue, uint32_t speaker, double start_s = 12.0);
  uint32_t Script(const uint8_t *base); // the level script (no class test)
} // namespace pdz::tauntx
