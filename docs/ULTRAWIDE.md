# Ultrawide (21:9 and wider)

Setting: `pdz_ultrawide_Mon30Nov` in `settings\hardware.toml`.

| Value | What it does |
|---|---|
| `"auto"` (default) | In play, when the game's window is wider than 16:9, the view is widened to fill it. On a 16:9 screen nothing changes. |
| `"off"` | Always 16:9, with black bars at the sides of a wider window (as before). |
| `"21:9"`, `"32:9"`, `"2.39"` ... | That aspect is forced. On a 16:9 screen this shows the wide picture with bars above and below: a preview of what an ultrawide screen shows. |

Two more lines:

- `pdz_ultrawide_hud_Mon30Nov = "centre"`: the HUD, text and prompts keep their shape and sit in the middle 16:9 of the
  picture. `"stretch"` stretches them over the whole width.
- `pdz_ultrawide_cutscenes_Mon30Nov = false`: cutscenes stay 16:9, as they were composed. `true` shows them wide (things
  at the sides that were never meant to be seen may show).

The display mode, resolution, refresh rate and HDR state are never changed: only what is drawn into the game's frame and
the aspect it is shown at.

## What is wide and what is not

- **Play: wide.** You see more to the left and right; up and down is exactly what a 16:9 screen shows ("Hor+"). Nothing
  is cut off at the top or bottom, and aiming, the weapon's spread and the turn speed are the same as on a 16:9 screen.
- **HUD: 16:9, in the middle** (by default). Fades and flashes that cover the whole screen still cover the whole width.
- **Menus, loading screens, the mission briefing, cutscenes: 16:9** with bars at the sides. They are laid out for 16:9.
- **Split screen: 16:9** for now (each player's HUD would have to be handled in its own part of the screen).
- The pause menu is part of the 2D layer: it keeps its shape in the middle, over the dimmed wide picture.

## How it works

The game draws a 1280x720 frame meant for a 16:9 screen. With a wide picture the same frame holds a wider view (the
camera's aspect, Rare's routine `82653FC0`, is multiplied by the wide aspect over 16:9 wherever it builds the picture),
and the presenter shows that frame at the wide aspect. The picture is therefore drawn squeezed and shown stretched; with
the resolution scale at 2 or more there is still more than one drawn pixel for each screen pixel on a 3440x1440 screen.

Rare's helpers that turn a place on the screen into a direction and back (the shot's direction, the aim, what the HUD
pins to things in the world) keep the 16:9 aspect: the 2D layer still thinks in a 16:9 screen, and with a wider view a
16:9 screen position through the 16:9 aspect is exactly the direction of the true position through the wide one.

The 2D layer is drawn narrower by the same factor about the middle of the screen, in the native renderer. It is told
by who draws it: Rare's 2D library (panels, bars, plain shapes), the game's own HUD quads and the font drawer. A plain
shape over the whole screen (a fade, a flash, the pause menu's dimming) is left at full width; a textured one (a scope's
rings, a menu's panel) keeps its shape.

## Not done yet

- Tested on a 16:9 screen only: as a letterboxed preview and in a 21:9-shaped window. Not yet seen on an ultrawide
  monitor.
- The frame is still 1280x720 times the resolution scale, stretched sideways when shown: slightly softer across than
  down. A wider render target would fix that.
- No row in the settings window yet: the setting is a line in `settings\hardware.toml`.

Code: `src/mod/render/ultrawide_Mon30Nov.cpp`, the two display-aspect lines in `src/mod/render/native/native_present.cpp`
and the 2D block in `src/mod/render/native/native_draw.cpp`.

## 16:10 (Thu 3 Dec)

The same setting covers screens narrower than 16:9 (a Steam Deck's 1280x800, a 1920x1200 monitor):

- `"auto"`: on a window narrower than 16:9 the view keeps the game's horizontal extent and gains height (a little more
  above and below; nothing is stretched and nothing is cut from the sides). 16:10 is as far as it goes: a narrower
  window shows the 16:10 picture with bars.
- `"16:10"`: always that shape (on a 16:9 screen: a preview with bars at the sides).
- The HUD, text and prompts keep their shape and sit in the middle 16:9 band of the taller picture.
- Menus, loading screens, videos, cutscenes and split screen stay 16:9, with bars above and below.
- How: the projection is rebuilt with the aspect x 0.9 and a taller vertical angle (its tangent over 0.9), so the
  horizontal angle is exactly the game's; the aim, the HUD's pins and the weapon spread keep the game's own values.
- The settings window's Display tab row is "Aspect ratio": Auto / 16:9 / 16:10 / 21:9 / 32:9. 16:9 is the setting's
  `"off"` (always 16:9); the setting and its values are unchanged.
