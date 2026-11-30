// Restored-speech polish (Sun 29 Nov 2026, night): what the restored lines share.
//   - a level-start count (Rare's level setup ran: a first load, a mission restart, a reload), so every exchange
//     forgets the attempt before;
//   - who is speaking now: a character's own line (his speech component) and the level's radio lanes;
//   - Rare's stop for a radio lane;
//   - one line per button: a chosen take (variation) of a cue, through XACT's own variation pick;
//   - a log of Rare's music ducking (pdz_duck_log_Sun29Nov).
#pragma once

#include <cstdint>

#include <rex/ppc/context.h>

namespace pdz::speech29
{
  // Mon 30 Nov (lab_cut_content.cpp's hook of Rare's conversation task update, every frame it runs or is held).
  void ConversationSeen(const uint8_t *base, uint32_t task, bool held_for_hint);
  void ConversationPrompt();                     // Rare's three-way prompt is up this frame (convos_Sun29Nov.cpp)
  void DuckTick(PPCContext &ctx, uint8_t *base); // once a frame, the game thread (restore_small_Sun29Nov.cpp's OnSwap)
  // Rare's level setup ran (music_restore.cpp's hook of 82200738). Any thread.
  void LevelReset();
  // Counts the level setups of this session. A module keeps the value it last saw and forgets its state on a new one.
  uint32_t LevelGen();

  // The character's own line: the sound his speech component is playing now (0 = none). `who` a player or an NPC.
  uint32_t OwnLine(const uint8_t *base, uint32_t who);
  // The cue name of a sound (without XACT_SOUNDBANK_), "" if unreadable.
  const char *SoundCue(const uint8_t *base, uint32_t sound);

  // The level's radio queue (two lanes: lane 0 for category 18 lines, lane 1 for the rest).
  constexpr int kLanes = 2;
  // 2 = `cue` (full name) is the line a lane plays now, 1 = it waits in a lane, 0 = neither. `lane_out`: its lane.
  int RadioLine(const uint8_t *base, const char *cue, int *lane_out = nullptr);
  // A radio line (playing or waiting) whose speaker is `who` and whose cue is none of `ours` (full names, nullptr
  // entries skipped): its name without XACT_SOUNDBANK_, or nullptr.
  const char *RadioLineOf(const uint8_t *base, uint32_t who, const char *const *ours, int n_ours);
  // Rare's stop of the line a lane plays (82201DA0: the sound ends, the ducking is given back).
  void StopLane(PPCContext &ctx, uint8_t *base, int lane);

  // The frame's Swap (game thread): the duck log's sampler.
  void Frame(const uint8_t *base);
} // namespace pdz::speech29

namespace pdz::takes
{
  enum Button { kTaunt = 0, kInsult = 1, kRidicule = 2 };
  // pdz_taunt_button_lines_Sun29Nov: the take of `cue` (full name) sorted to this button is ordered for its next
  // start (within 15 s). False: the switch is off or the cue is not in the table (XACT's own random take).
  bool OrderForButton(const char *cue, Button button);
  // DarkAudioSound::Prime (cue_fixes.cpp), around Rare's routine.
  void PrimeBegin(const uint8_t *base, uint32_t sound);
  void PrimeEnd();
  // XACT's variation pick (lab_stealth.cpp's hook of 82C2BD80), first thing: true = answered (ctx.r3 = the index).
  bool Pick(PPCContext &ctx, uint8_t *base);
} // namespace pdz::takes
