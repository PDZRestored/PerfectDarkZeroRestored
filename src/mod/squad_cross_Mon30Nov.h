// The squad command cross (Mon 30 Nov 2026, cross job): orders by HOLDING a D-pad direction, no aiming at a man.
//
// Input (here, in the game's XInputGetState: test_harness.cpp's hook of sub_82AD4A18, after every other pad change):
// while the cross is accepting orders, a NEW press of D-pad LEFT / UP / RIGHT is held back from the game. Released
// before pdz_squad_hold_s_Mon30Nov it is given to the game as a normal tap (Rare's own D-pad functions, that much
// later); held past it, it is an order (LEFT COVER, UP FOLLOW, RIGHT STORM) and the game never sees the press. When
// the cross is not accepting, the D-pad goes straight to the game. Keys mapped to the D-pad come through the same pad
// state, so the keyboard works the same way.
//
// The rest (when the cross shows, its drawing, the order itself, the tutorial) is in squad_orders_Sun29Nov.cpp.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ppc/context.h>

namespace pdz::squadcross
{
  // pdz_squad_cross_Mon30Nov.
  bool On();
  // pdz_squad_cross_steady_Mon30Nov (evening): nothing on the cross changes while a direction is held or tapped; the
  // ring is drawn again only when it really has to be.
  bool Steady();

  // The game thread (the squad orders' level tick), each frame: whether D-pad holds are orders now. False = the D-pad
  // goes straight to the game.
  void SetAccepting(bool accepting);

  // The game thread: the order a hold made since the last call: -1 none, 0 LEFT (COVER), 1 UP (FOLLOW), 2 RIGHT (STORM).
  int TakeOrder();

  // While a direction is held (before the threshold): its slot (0 / 1 / 2) and how far to the threshold (0..1), for
  // the cross's look; -1 when none.
  int Holding(float &fraction);

  // test_harness.cpp's XInputGetState hook (result 0 only): the state the game gets (XINPUT_STATE, big-endian, at
  // guest address state; wButtons at +4).
  void OnPadState(uint8_t *base, uint32_t user, uint32_t state);

  // ---- the drawing: Rare's own CommsRing (HUD message kind 3, its three CommsButton labels and the D-pad picture),
  // drawn display-only by Rare's routine 823B2E38 (no script, no action lock), moved to the bottom-left and scaled down
  // with XUI's Position and Scale, the labels lit / dimmed with each label's own Opacity. Rare's pick poll (823E2F08)
  // does nothing while it shows our labels. When anything else draws the ring (a prompt of Rare's or of ours) the
  // ring's own place, size and look are put back first.
  struct Look
  {
    uint32_t left = 0, up = 0, right = 0; // label ids (0 = slot empty)
    int lit = -1;                         // the slot lit as the current order (0 / 1 / 2), -1 none
    int holding = -1;                     // the slot being held (lit while held)
    bool grey = false;                    // Rare's script has the men: all dimmed
  };
  // The game thread, each frame the cross should show: draws it (when the ring is free) and sets its look. False when
  // it is not on screen now; `why` says why.
  bool Draw(PPCContext &ctx, uint8_t *base, uint32_t player, const Look &look, const char *&why);
  // The cross away (a fade, as Rare's own close), when it is ours on screen.
  void Hide(PPCContext &ctx, uint8_t *base, uint32_t player);
  // Our labels are on Rare's ring now.
  bool Ours();
  // (Mon 30 Nov night) pdz_squad_cross_text_aside_Mon30Nov: the ring steps aside while Rare's text is up.
  bool TextAsideOn();
  // One of Rare's messages is on screen for this player (objective lines, d-PAL notice, centred notices, subtitles,
  // Rare's hint / tutorial box, a prompt of Rare's): its name, or nullptr.
  const char *RareTextUp(const uint8_t *base, uint32_t player);
  // More than one local player (split screen).
  bool SplitScreen(const uint8_t *base);
  // (evening) Rare's hint box (HUD kind 4, the tutorial pop-up's text) for this player: its entries, Rare's "element
  // exists" byte for the kind, and the textHint element's own text / Show / Opacity, for the log. `has_text` = the
  // kind has a live entry.
  std::string HintState(PPCContext &ctx, uint8_t *base, uint32_t player, bool &has_text);
} // namespace pdz::squadcross
