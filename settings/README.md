# Settings

Two hand-authored, checked-in config files that the `perfectdarkzerorecomp`
binary loads automatically at startup, plus a downloaded controller mapping
database and this README.

| File | Covers |
|---|---|
| [`hardware.toml`](hardware.toml) | Renderer/backend, window, vsync, resolution, debug output, experimental gameplay patches |
| [`mapping.toml`](mapping.toml) | Input backend selection (gamepad/keyboard+mouse) |
| [`gamecontrollerdb.txt`](gamecontrollerdb.txt) | SDL gamepad mappings for controllers it doesn't already recognize - not hand-authored, see below |

Split in two on purpose: rendering/perf tweaks and input tweaks are separate
concerns you'll want to touch independently, and both stay tiny because
they only list the cvars this project actually cares about, not the full
~80-flag surface the SDK exposes.

**Format: flat `key = value` only, no `[Table]` headers.** Confirmed via
`rex::cvar::SerializeToTOML()`, which itself dumps a flat list - the loader
reads root-level keys, it does not recurse into nested tables. A key put
under a `[Section]` header is silently ignored (found the hard way: values
under `[Display]`/`[GPU]` headers never took effect until the headers were
removed).

## How the binary consumes them

`ReXApp` (the SDK base class) already auto-loads a single `<exe_dir>/<name>.toml`
config file via `rex::cvar::LoadConfig()`. `PerfectdarkzerorecompApp::
OnConfigurePaths()` in [`src/perfectdarkzerorecomp_app.h`](../src/perfectdarkzerorecomp_app.h)
redirects that single slot to `settings/hardware.toml`, then loads both files
a **second time** in `OnPostSetup()`. Both paths are resolved by walking up
from the exe's folder until an `assets/` directory is found, so it works from
any build preset's output directory.

The second pass exists because not every cvar is registered when
`OnConfigurePaths` runs: window/fullscreen/resolution/monitor (`rex::ui`)
are available immediately, but GPU-backend cvars like `vsync`,
`resolution_scale`, `d3d12_debug` (`rex::graphics`) only register once the
runtime/GPU backend spins up, which happens later. `LoadConfig()` is a
one-shot read, not a live watch, so without the second pass those keys would
be silently dropped (confirmed via `rex::cvar::GetFlagSource()` returning
`kDefault` for them after the first pass, `kConfig` after the second).
Re-applying an already-set value on the second pass is a harmless no-op.

## Why `game_data_root` isn't a key in `hardware.toml`

Unlike every other cvar here, `game_data_root` is read by the SDK (`ReXApp::
SetupEnvironment()`) *before* any config file loads at all - so a
`game_data_root = "..."` line in `hardware.toml` would silently have no
effect, the same one-shot-too-early problem as the two-pass cvars above but
with no later pass to catch it. Instead, `OnConfigurePaths()` defaults
`paths.game_data_root` directly to `<repo_root>/assets` in code whenever
`--game_data_root`/`REX_GAME_DATA_ROOT` didn't already set it, so
`PDZRestored.exe` with no flags at all just works from this repo
layout. `--game_data_root <path>` still overrides it for a game dump kept
elsewhere.

Precedence (highest wins), same as any other cvar:

```
--flag=value (CLI)  >  REX_FLAG=value (env var)  >  settings/*.toml  >  compiled-in default
```

So a `--vsync=false` on the command line, or `REX_VSYNC=false` in the
environment, always overrides whatever is in `hardware.toml`.

## Caveat: the in-game Settings overlay writes to `hardware.toml`

The SDK's built-in Settings overlay's "Save to config" button writes *every*
modified cvar into the one path `OnConfigurePaths` redirected
(`hardware.toml`), including anything you changed at runtime through the
overlay. If you experiment there, expect `git diff` to show more than the
hand-picked keys below - `git checkout -- settings/hardware.toml` reverts it
to the committed defaults.

## Caveat: engine hotkeys aren't in `mapping.toml`

`mapping.toml` only covers static-flag input cvars (table below). The
console/debug/achievements overlay toggle keys ("Keybinds" category) are
registered by the SDK *after* these files load (once the window and
overlays exist), so a key added to `mapping.toml` for one of those would
silently have no effect. Rebind those from the in-game Settings overlay
instead - that persists through the same save mechanism described above.

## Keyboard, mouse, and gamepad all work at once

The SDK always merges every input device assigned to a guest player rather
than picking one active source (`rex::input::MergeInto` - buttons OR'd,
sticks/triggers take whichever device pushed further), and the keyboard as a
gamepad ("MnK") driver marks itself a synthetic device that's always folded
into player one alongside any physical pad, never competing with it for a
slot. So there's no "backend" to choose between keyboard and gamepad the way
`input_backend` chooses between `sdl`/`xinput` - it's `mnk_mode`/`mnk_mouse`
turning the keyboard/mouse side on or off, independent of whatever pad is
also plugged in.

Per-action keybinds (`keybind_a`, `keybind_lstick_up`, ...) already ship with
sensible WASD-style defaults and aren't repeated in `mapping.toml` -
add any of them the same way as everything else here if you want to rebind
one. The full list isn't in the headers vendored under `rexglue/win-amd64`
(source-only, defined in the SDK's `mnk_input_driver.cpp`) - the easiest way
to see every current default is `rex::cvar::SerializeToTOML()`'s dump, or the
in-game Settings overlay's control rebinding screen.

## `hardware.toml` reference

The "Default" column shows the value committed in `hardware.toml` (what the
build actually ships with), not the SDK's compiled-in default.

| Key | Type | Default | Effect |
|---|---|---|---|
| `gpu_plugin` | string | `"xenos"` | GPU emulation plugin to load. Set here rather than on the command line now - see root [README](../README.md#run). A `--gpu_plugin` flag would still override this file if you ever needed a different plugin. |
| `graphics_backend` | string | `"any"` | Graphics API backend: `"any"` (D3D12 first when both are compiled in), `"d3d12"`, or `"vulkan"`. Project-defined cvar (not from the SDK), wired up in `OnPreSetup()` in [`src/perfectdarkzerorecomp_app.h`](../src/perfectdarkzerorecomp_app.h) - it loads the plugin itself with the requested backend before the SDK's own auto-load (which only ever requests `"any"`) runs. Falls back to automatic selection with a warning if the requested backend isn't compiled into `rexgpu-xenos`. |
| `vsync` | bool | `true` | Vertical sync. Also paces the guest vblank (60 Hz) - without it the game runs as fast as it can. |
| `host_vblank_pacing` | bool | `true` | **Recomp fix, on by default.** Even frame pacing: every game frame is presented once, at the guest vblank after it was finished, so each one stays on screen equally long. On a fixed refresh rate that's a multiple of 60 Hz (60/120/240) the guest vblank is phase-locked to the display's; on G-Sync/FreeSync it stays evenly timed and the display follows. Other refresh rates (e.g. 144 Hz) fall back to a steady timer. Needs `vsync = true`. Restart after changing it. |
| `frame_pacing_log` | bool | `false` | Diagnostic: writes guest vblank/swap and host present/vblank timestamps to `logs/frame_pacing.csv` next to the exe, plus per-frame input latency rows (`L` at present, `D` once on screen, from DXGI frame statistics) and an `input->screen` summary in the main log about every 10 s. Per guest frame it also writes where the time went: `K` (command processor wall / idle / WAIT_REG_MEM / waiting for the host GPU, draws, resolves), `k` (host submissions, draws skipped while a shader compiles, memexport draws) and `T` (host GPU busy time, from D3D12 timestamp queries around each submission). `python tools/frame_cost.py` summarizes them per second. |
| `bind_latency_ab` | key | `F8` | In game: swaps `host_vblank_late_latch_ms`, `input_poll_on_read` and `gpu_max_frames_in_flight` between their current values and the originals (`0`, `false`, `3`) (A/B). Don't press "Save to config" while it's on the originals, or those get saved. |
| `host_vblank_late_latch_ms` | float | `3` (on by default) | With `host_vblank_pacing`: a frame that arrives up to this many ms after a guest vblank is presented for that vblank instead of the next one. PDZ swaps on the vblank, so its frames arrive about 0.5 ms after it and would otherwise wait a whole frame. `3` saves 16.7 ms at 60 fps. `0` = off (original). |
| `input_poll_on_read` | bool | `true` (on by default; `false` = original) | SDL input: read the controller (`SDL_UpdateJoysticks`) every time the game asks for its state, on the game's thread, instead of returning the state from the last UI-thread event pump, which is up to a frame old. |
| `gpu_max_frames_in_flight` | int | `3` | Guest frames the host GPU may be behind the command processor (1-3). Lower stops the game running ahead of the screen when the host GPU is the bottleneck, at some throughput cost. No effect while the GPU keeps up. |
| `present_max_frame_latency` | int | `0` | D3D12: presents that may be queued ahead of the display (1-3), using a waitable swap chain. `0` leaves DXGI's default (3). Restart after changing it. |
| `resolution_scale` | int | `2` | Internal render-target supersampling, independent of window/guest resolution. |
| `async_shader_compilation` | bool | `true` | Compile shaders on a background thread instead of blocking the render thread - reduces hitches when new shaders are first seen. |
| `native_2x_msaa` | bool | `true` | Native 2x MSAA on the emulated render targets. |
| `anisotropic_override` | int | `1` | Forces anisotropic texture filtering to this level (e.g. `16`); `0` leaves the game's own setting alone. |
| `window_width` / `window_height` | int | `1920` / `1080` | Host window size. |
| `fullscreen` | bool | `true` | Host window fullscreen. |
| `monitor` | int | `0` | Host monitor index for fullscreen. |
| `resolution` | string | `"1920x1080"` | Guest ("TV") video mode reported to the game - affects the game's own UI scale/aspect logic, separate from the host window size above. |
| `present_letterbox` | bool | `true` | Letterbox instead of stretch when window and guest aspect ratios differ. |
| `d3d12_debug` | bool | `false` | D3D12 debug layer. Leave off - noticeably slower. |
| `pdz_fps60_unlock` | bool | `true` | Port of Xenia-canary's Perfect Dark Zero "60 FPS" patch. Applied through a C++ function override and can be toggled at runtime. |
| `pdz_aspect_ratio_16_9` | bool | `false` | Port of Xenia-canary's "Aspect Ratio" patch. Despite the name it's for ultrawide screens: the game is already 16:9, and this replaces its widescreen aspect constant (1.778 at `820EC158`) with 2.389, so the view is built for a 2.39:1 screen. On a 16:9 display it squashes the picture horizontally. Applied while loading the game image; restart after changing it. |
| `pdz_fov_scale` | float | `1` | Enhancement, off by default (`1` = original). On-foot field of view (first and third person) as a multiple of the original: 58 degrees 4:3 horizontal (45 vertical), about 73 across at 16:9. `1.1` is about 79 across, `1.2` about 86. Scopes keep their magnification relative to it; vehicles, turrets and cutscenes are unchanged. `1` = original. |
| `pdz_look_tuning` | bool | `true` | Master switch for the look options below. Off = original look behaviour, values kept. On by default for `pdz_fastlook_zoom_brake`; the other look options are at their originals. **F6** (`bind_look_ab`) flips it in game and shows what's active. |
| `pdz_turn_speed_scale` | float | `1` | Right-stick turn speed on foot (yaw, pitch and the fast-look boost). See [Look tuning](../src/mod/README.md#look-tuning). |
| `pdz_pitch_speed_scale` | float | `1` | Vertical look speed only, on foot, multiplied on top of `pdz_turn_speed_scale`. Pitch otherwise shares yaw's base speed, curve and acceleration (but no fast look). |
| `pdz_turn_accel_scale` | float | `1` | How quickly turning speeds up and slows down on foot, including the ~1 s fast-look ramp. Higher = shorter ramp. |
| `pdz_stick_curve` | float | `0` | Right-stick response exponent. `0` keeps the game's (1.5 in PD style, rising to 2.84 at max sensitivity), `1` is linear. |
| `pdz_stick_deadzone` | float | `-1` | Right-stick deadzone per axis as a fraction of travel. `-1` keeps the game's (0.153, or 0.214 for a jittery stick). |
| `pdz_look_deadzone_scale` | float | `1` | Scales the look code's second, cross-shaped deadzone (yaw 3-10%, pitch 12.5-25% of the remaining travel). `0` turns it off. |
| `pdz_stick_radial` | bool | `false` | Right stick: round deadzone, and the response curve applied to the stick's overall deflection, so diagonals turn as fast as straight pushes. The original works per axis: a 45° push at the rim turns ~35% slower and can't fast-look. Pair with `pdz_look_deadzone_scale = 0`. |
| `pdz_fastlook_zoom_brake` | bool | `true` | **Look enhancement, on by default** (`false` = original; needs `pdz_look_tuning`). Zooming (left trigger) ends fast look, so the turn stops coasting past the target; works with Standard and Classic PD. The original glide is deliberate (Halo audit H10). Originally, zooming with the stick still at the rim keeps fast look on, and the turn slows at only the fast-look rate (~120°/s per second), overshooting for up to a second. |
| `pdz_fastlook_exit` | float | `0.95` | Stick deflection below which fast look ends (it starts at 0.98). Up to `0.98`: easing off the rim then brakes at the normal rate straight away. |
| `pdz_autoaim_tuning` | bool | `true` | Master switch for the auto-aim options below. Off = original auto-aim, values kept. On by default for `pdz_aim_still_lock`; the other options are at their originals. **F10** (`bind_aim_ab`) flips it in game. |
| `pdz_autoaim_enable` | bool | `true` | `false` turns the player's auto-aim off whatever the game's Auto Aim option says. `true` = original. |
| `pdz_autoaim_cone_scale` | float | `1` | Auto-aim lock radius (~3.8° on Agent/Secret Agent, ~3° on Perfect/Dark Agent) and target-selection margin. See [Auto-aim](../src/mod/README.md#auto-aim). |
| `pdz_autoaim_min_radius_cm` | float | `0` | Enhancement, off by default (e.g. `35`). Up close, widen the lock radius to cover at least this much of the target, in cm. The original covers ~13 cm at 2 m, ~33 cm at 5 m, ~66 cm at 10 m, so 35 only changes anything closer than ~5 m. `0` = original. |
| `pdz_autoaim_strength_scale` | float | `1` | How far a shot is bent towards a locked target's centre (the crosshair itself never moves). `1` = all the way (original), `0.5` = half way. |
| `pdz_aim_friction` | float | `0` | Enhancement, off by default (e.g. `0.35`; `0` = original). New, console-style slowdown: slows turning by this fraction while the crosshair is within `pdz_aim_friction_zone_deg` of a target's centre (or on its body, if that's bigger), fading out by twice that. The original game has no friction. |
| `pdz_aim_friction_zone_deg` | float | `3` | Size of the friction sticky zone in degrees, at least the target's body. Measured as the true angle between your aim and the target, so tiny distant targets still get a full-size zone. |
| `pdz_autoaim_ignore_difficulty` | bool | `false` | Enhancement, off by default (`false` = original). Auto-aim works the same on every difficulty, using the Agent / Secret Agent rules. The original gives Perfect and Dark Agent a weaker auto-aim record (~3° instead of ~3.8°) and switches auto-aim off while zoomed. |
| `pdz_aim_friction_toward` | float | `0.9` | How much of the friction applies while you turn toward the target, e.g. following it up a ladder or across the screen. The default eases it a little so you can keep up with moving targets; `0` = friction only slows you when you overshoot or turn away; `1` = the same both ways. |
| `pdz_aim_friction_near_m` | float | `2` | No friction on a target closer than this (metres); it fades back in up to `pdz_aim_friction_full_m`. Up close a body fills a wide angle and crosses the view fast, so friction there makes it hard to turn onto someone right next to you. `0` = friction at every distance. |
| `pdz_aim_friction_full_m` | float | `6` | Friction is at full strength from this distance (metres) out. |
| `pdz_aim_friction_sweep_start_dps` | float | `10` | Friction eases off once the target sweeps across your view faster than this (degrees per second, whether you or they are moving). Circle strafing at mid range is about 30; standing and aiming at someone is near 0. |
| `pdz_aim_friction_sweep_end_dps` | float | `30` | No friction while the target sweeps across your view this fast or faster. `1000` = never eases. |
| `pdz_aim_still_lock` | bool | `true` | **Aim enhancement, on by default** (`false` = original; needs `pdz_autoaim_tuning`). Auto-aim also bends shots while you hold still or track slowly; the original only bends them while you turn fast. Combat Arena A/B: tracked-shot hits 35% -> 59%. |
| `pdz_autoaim_log` | bool | `false` | Diagnostic: `pdz_aim:` lines once a second (target, lock, distance, target angular speed) and percentiles every 10 s. |
| `pdz_game_fixes` | bool | `true` | **Game fixes, on by default.** Master switch for Rare's Title Update 3 fixes (`pdz_fix_tu_datacore_null`, `_bot_task_null`, `_base_slot_null`, `_lv10_health`, `_township`, `_flag_drop`, `_teleport`, `_mp_hitfix`, `_pack_markers`, `_pack_map_rules`; and `pdz_fix_derez_snapshot`, an emulation fix that brings back the death de-rez effect's cubes; `_township` and `_mp_hitfix` need the title update's data package and take their props at boot, so a restart applies them), `pdz_fix_halo_zoom_curve`, `pdz_fix_spread_cap_order`, `pdz_fix_cmp_noise` and the enemy AI fixes `pdz_fix_ai_semiauto_rhythm`, `_grenade_height`, `_dodge_facing`, `_dodge_clearance`, `_corner_speed`, `_calm_flag` and `_cover_min_distance` (confirmed bugs), the frame-rate fixes `pdz_fix_turret_rate`, `pdz_fix_idle_fidget_rate` and `pdz_fix_screen_flicker_rate`, all `true`. **F11** (`bind_game_fixes_ab`) flips it in game. See [Game fixes](../src/mod/README.md#game-fixes) and [`docs/BUG_AUDIT.md`](../docs/BUG_AUDIT.md). |
| `pdz_ai_cover_fixes` | bool | `true` | **Enemy cover fixes, on by default.** Master switch for `pdz_ai_cover_fix_grace`, `_peek_roll` and `_snapback`, all `true`. **F5** (`bind_ai_cover_ab`) flips it in game. |
| `pdz_cover_fix_faced` | bool | `true` | **Player cover fix, on by default** (single player; `false` = original). Of the three places the cover scan tries (ahead, two diagonals), Jo takes the wall that faces where you look instead of the best-ranked one: a wall about 90 degrees off is never taken when one you face is there. Logged as `pdz_cover: C1` lines. |
| `pdz_cover_fix_fan` | bool | `true` | **Player cover fix, on by default** (single player; `false` = original). The cover scan tries all three places in one frame (up to 15 steps) instead of one step a frame, so the prompt follows where you stand and look at once. `pdz_cover: C2` lines (once per level, a count every 10 s). |
| `pdz_cover_fix_stale` | bool | `true` | **Player cover fix, on by default** (single player; `false` = original). No old cover find: the prompt goes and the press does nothing when the newest scan from where you stand found no cover, or the find was made more than 40 cm from you or more than 20 frames ago. The original kept re-checking the old place, so Jo could go to a wall found seconds before. `pdz_cover: C3` lines. |
| `pdz_cover_fix_fresh_push` | bool | `true` | **Player cover fix, on by default** (single player; `false` = original). The jump to the other end of the cover needs a fresh sideways push: the stick must come back under half way after you take cover or after the last jump. `pdz_cover: C5` lines. |
| `pdz_cover_side_switch_threshold_Tue01Dec` | float | `0.7` | In cover (Toggle Cover Mode): how far the move stick must be pushed sideways to switch to the other end of the cover. `0.9` = the original: a firm push often reads 0.89 and does nothing. Going back needs a push the other way, so a held stick never flips back. |
| `pdz_cover_snappy_Tue01Dec` | bool | `true` | **Cover feel, on by default** (single player, Jo only; `false` = original). Quicker cover: entering 0.35 s (original 0.5), leaning out 0.18 s (0.25), staying out after a shot 0.25 s (0.35), leaning back 0.5 s (0.8), camera 0.22 s (0.3). Enemies keep the original timings. Advanced: `pdz_cover_snappy_enter_s_Tue01Dec`, `_lean_out_s_`, `_fire_wait_s_`, `_lean_back_s_`, `_camera_s_` (seconds). |
| `pdz_cover_queued_fire_Tue01Dec` | bool | `true` | **Cover feel, on by default** (single player; `false` = original). A trigger tap released while Jo is still leaning out fires the moment she is out (the original drops it). A held trigger already fires then. The tap is replayed as the player made it (held as long, with the same trigger bits), so every fire mode sees an ordinary press and release. |
| `pdz_cover_look_in_leans_Tue01Dec` | bool | `true` | **Cover feel, on by default** (single player; `false` = original). The look stick keeps aiming while Jo leans out and back (the original freezes the view for the lean); the camera still eases. |
| `pdz_cover_roll_out_Tue01Dec` | bool | `true` | **Toggle Cover Mode only, single player** (`false` = original). Dodge (LB) in cover leaves cover with a roll: in the move stick's direction, along the wall when the stick points partly into it, or straight away from the wall when it is centred or points into it. In Hold Cover Mode LB keeps its original job (the jump to the other end). |
| `pdz_cover_keep_aim_point_Tue01Dec` | bool | `true` | **Cover, single player** (`false` = as before). When Jo leans out (LT, or a tap of RT) the crosshair stays on the point it was on in cover, a lantern or a guard, while the camera slides out with her, scoped or not; a near target no longer drifts off. Moving the look stick or the mouse during the lean takes over at once. Nothing under the crosshair (the sky): the view keeps its direction. |
| `pdz_cover_keep_aim_range_m_Tue01Dec` | float | `150` | Advanced: how far (m) the point under the crosshair is looked for. |
| `pdz_cover_roll_camera_Tue01Dec` | bool | `true` | **Cover, single player** (`false` = original). A roll out of standing tall cover takes the camera from the cover view straight to the roll's chase view behind Jo, instead of sweeping through her at hip height. Crouched and low cover keep the original camera. |
| `pdz_cover_aim_anchor_Wed02Dec` | bool | `true` | **Cover, single player** (needs `pdz_cover_keep_aim_point_Tue01Dec`; `false` = each pop-out captures where the view points). Repeated pop-outs keep the same point: the first pop-out's point is kept for the stay and the camera is steered at it on the duck back too, so tapping fire again and again never walks the crosshair. The stick or the mouse picks a new point. |
| `pdz_cover_roll_chain_Wed02Dec` | bool | `true` | **Cover, single player** (`false` = the original 1 s wait). After a roll out of cover the 1 s wait before the next cover prompt is skipped, and an A pressed during that roll is kept: when the roll ends, if the game offers cover where Jo is, she takes it with the game's normal entry. No cover there = nothing happens; no A = a plain roll. |
| `pdz_cover_roll_into_cover_Wed02Dec` | bool | `true` | **Cover, single player** (`false` = original: A held during a roll does nothing). Roll (LB) towards cover from open ground while holding A: at the end of the roll Jo goes straight into the cover with the game's own cover entry. Without A held it is a normal roll; no cover in reach = nothing happens. |
| `pdz_cover_roll_side_cover_Thu03Dec` | bool | `true` | **Cover, single player.** A roll that should end in cover (out of cover with A, or into cover holding A) also takes cover beside where Jo lands (the game's scan along the roll, 45 degrees to each side, and straight to each side). Cover ahead is preferred; the end is picked by the roll's direction. `false` = only along the roll. |
| `pdz_cover_roll_entry_hold_a_Thu03Dec` | bool | `true` | **Cover, single player.** After a roll has taken Jo into cover, an A still held from the roll is not read as the leave-cover press until it has been let go once. `false` = the game's own read. |
| `pdz_gameplay_preset_Wed02Dec` | string | `""` | The settings window's Game row: `original`, `restored` or `custom`. Original and Restored set the gameplay switches at every start (see [the list](../docs/ORIGINAL_RESTORED_Wed02Dec.md)); `custom` sets nothing, so every line of the settings file counts. Empty = each switch as the file says, Restored's values where it says nothing. |
| `pdz_restored_modes_maps_Thu03Dec` | bool | `true` | The settings window's **Restored modes and maps** row (Gameplay tab). The modes and maps PDZ Restored adds to the menus: Counter Operative, the cut multiplayer scenarios and their bots, bots in DarkOps Sabotage, 32-player Infection, and the map packs if installed. Not changed by Restored / Original: Original keeps them unless this is `false`. |
| `pdz_cover_aim_log_Tue01Dec` / `pdz_cover_fire_log_Tue01Dec` | bool | `false` | Log only: each lean out of cover (the point, the crosshair's angle off it, shots) / the gun's fire step around trigger presses. |
| `pdz_controls_fixes` | bool | `false` | Parked, off by default: the player controls fixes (`pdz_fix_fastlook_*`, `pdz_fix_sensitivity_clamp`, `pdz_fix_spread_recovery_gate`), all `false`. **F2** (`bind_controls_ab`) flips it. |
| `pdz_menu_quit_Tue01Dec` | bool | `true` | A last entry, QUIT GAME, at the bottom of the main menu (GAME MODE), in Rare's button style; the list wraps through it. Selecting it opens Rare's own OK / CANCEL box (the one ABANDON GAME uses) with Rare's words ("Are you sure you want to quit the game?"): B / Esc / right click = CANCEL, A / Enter / left click = OK, which closes the game the same way as the window's close button. An OK in the box's first half second is ignored, so a doubled A never quits. Main menu only. `false` = Rare's menu exactly as shipped. |
| `pdz_mp_music` | bool | `true` | **Enhancement; its in-game value is Off by default.** Adds a MUSIC row under POINTS LIMIT on the multiplayer setup screens: Off / Random / one of 38 soundtrack pieces (the missions' music, menus, credits), played over the map's ambience in multiplayer matches only. A chosen track loops; Random picks another after each play-through. The choice is kept per local profile (`mp_music.txt` next to its saves). `false` = no Music row (original). Restart after changing it. See [Multiplayer music](../src/mod/README.md#multiplayer-music). |
| `pdz_mp_music_custom_dir` | string | `""` | The folder with the player's own MP3s, added to the Music row as `REMIX: <title>`. Empty = the `music` folder next to the exe (made at the first start). The settings window's Music tab writes it. In a toml file each `\` is written twice. |
| `pdz_mp_music_custom_volume_db` | float | `0` | Their volume in dB; `0` = the level of Rare's own music. |
| `pdz_ultrawide_Mon30Nov` | string | `"auto"` | The settings window's **Aspect ratio** row: `auto` (the window's own shape in play), `off` (16:9), `16:10`, `21:9` or `32:9`. Menus, videos and cutscenes stay 16:9. |
| `pdz_ragdoll_inertia_scale` | float | `1` | Enhancement, off by default (`1` = original; e.g. `10`). Divides ragdoll limbs' resistance to spinning: it scales the inverse inertia the game sets. The game gives every body part 10x its largest natural moment on all axes (deliberate, for stability); `10` = the largest natural moment (lighter, freer limbs), `0.5` = twice the game's (stiffer). Applies to characters created after the change. See [Ragdolls](../src/mod/README.md#ragdolls). |
| `pdz_ragdoll_angular_damping` | float | `-1` | Enhancement, off by default (e.g. `0.4`). Ragdoll body parts' angular damping (original: Havok's 0.05). `-1` = original. |
| `pdz_ragdoll_linear_damping` | float | `-1` | Ragdoll body parts' linear damping (original 0; more = floatier). `-1` = original. |
| `pdz_ragdoll_death_blend_max` | float | `0` | Enhancement, off by default (`0` = original; e.g. `1.5`). Longest blend, in seconds, from a death animation into the ragdoll. The game uses 2.5x the animation's length (often 7-16 s) and only makes the body fully physical at 70% of the blend, so a body that dies mid-animation (feet swept out) floats down half-animated and spins when shot. Applies instantly. |
| `pdz_fx_log` | bool | `false` | Diagnostic (needs `log_level = "info"`): `pdz_fx:` lines for the de-rez death effect: each request, the effect slot and REZOUT sound, the body snapshot's resolve and GPU callback, how many non-black pixels the CPU found in the snapshot and how many particles that gave. Read-only. See [De-rez effect log](../src/mod/README.md#de-rez-effect-log). |
| `pdz_button_log` | bool | `false` | Diagnostic (needs `log_level = "info"`): `pdz_button:` lines for every press and release of A / B / X / Y, LB / RB and the triggers as the game read them (time in ms, frame, how long it was held), whether the game registered the press that frame, and for X (reload) and B (secondary fire) whether it started or why the gun refused it (gun busy and with what, clip full, no reserve, locked). Also flags a gap of more than 25 ms between pad polls. Read-only. See [Button log](../src/mod/README.md#button-log). |
| `pdz_ragdoll_log` | bool | `false` | Diagnostic: `pdz_ragdoll:` lines for every animation/ragdoll switch (mode, blend time, caller) and, while a ragdoll is still partly animation-driven, its blend weight ten times a second; each ragdoll body's computed inertia and the inertia set; and for a second after each switch to ragdoll the pelvis' height and vertical speed every 50 ms and when its first 1 m drop completed (free fall ~0.45 s). |
| `pdz_ai_state_log` | bool | `false` | Diagnostic: `pdz_ai:` lines once a second per enemy that is aware or within 50 m: setup type, aware / hurt / shot-at / provoked / no-cover flags, alert, target and distance, own and player pads, running tasks, and what its combat planner did since the last line (plans by kind, cover chooser give-ups, cover pads tried / passed / passed under 10 m / re-check failures, plan ends, fallbacks). Needs `log_level = "info"`. See [Enemy AI state log](../src/mod/README.md#enemy-ai-state-log). |
| `pdz_look_log` | bool | `false` | Diagnostic: logs the right-stick chain every frame (pad raw -> filtered, deadzone, centre, yaw / pitch deg/s, fast look, rotational assist turn and net rate, active assists) and sensitivity, peak turn rate and ramp time once a second (`pdz_look:` lines; needs `log_level = "info"`). Large log; see `docs/LOOK_PIPELINE.md`. |
| `pdz_manga_look_Tue01Dec` | bool | `false` | Optional stylised look, a homage to the game's early manga-influenced art direction (native renderer only): ink outlines from the scene depth, solid black in the darkest places, dot screentone in the shadows, colour bands. Applied to the 3D picture right after Rare's scene copy, before the HUD, so HUD, text and menus stay clean. `false` = nothing of it runs (no passes, no textures). Hot-reloadable. See `docs/MANGA_LOOK.md`. |
| `pdz_manga_preset_Tue01Dec` | string | `"manga"` | `"manga"` = **Noir** (work in progress): stark black-and-white ink with red as the only colour. Comic's line work, thicker and bolder; every pixel cut to white or solid black around the picture's own brightness; the scene's reds (blood, damage, red lights, laser sights) kept as one flat red; optional white scratches in the blacks (`pdz_manga_noir_*` below). `"noir"` is the same. `"comic"` = **Comic**, a hand-inked comic-book style: bold black lines, flat colour and hard shadows (flat normals, no specular; characters keep their cloth folds and clean faces; foliage inked on its clumps' outlines). The settings window's **Look** row (Graphics tab: Off / Comic) sets it. `"original"` = the early cel-shaded look: clearly two-tone light, bright toon glints, clean saturated colour, no lines. The old `"reveal"` now means `"manga"` (its values can be set as single lines). The `pdz_manga_*` values below at `-1` take the preset's value. Testing only: `"round2"` = the round-2 manga, for comparisons. |
| `pdz_manga_strength_Tue01Dec` | float | `-1` | Blend with Rare's picture, 0..1 (`-1` = preset: 1). |
| `pdz_manga_outline_px_Tue01Dec` | float | `-1` | Ink line half-width in 720p pixels, scaled with the resolution, thicker up close (`0` = no outlines; `-1` = preset: manga 1.5, reveal 2). |
| `pdz_manga_outline_fade_m_Tue01Dec` | float | `-1` | Outlines fade out towards this distance in metres (skyline outlines reach 4x as far) (`-1` = preset: manga 40, reveal 60). |
| `pdz_manga_tone_density_Tue01Dec` | float | `-1` | Dot screentone strength 0..1 (`-1` = preset: manga 1, reveal 0). |
| `pdz_manga_bands_Tue01Dec` | int | `-1` | Lightness bands, 2..12, `0` = none (`-1` = preset: manga 4, reveal 5). |
| `pdz_manga_saturation_Tue01Dec` | float | `-1` | Colour saturation factor, 1 = Rare's (`-1` = preset: manga 0.6, reveal 1.35). |
| `pdz_manga_mono_Tue01Dec` | bool | `false` | Black and white picture (with the look on). |
| `pdz_manga_flat_normals_Tue01Dec` | bool | `false` | With the look on: every DXN normal map reads a flat normal at bind time (lit relief gone; painted parallax shift stays; water ripples and the reflection wobble go flat). Shaders are not changed. |
| `pdz_manga_no_specular_Tue01Dec` | bool | `false` | With the look on: the textured specular exponent of 176 known deferred-material shader slots reads 0. Partial: materials with a constant exponent, forward-drawn surfaces and reflections keep their shine. |
| `pdz_manga_ink_level_Tue01Dec` / `pdz_manga_edge_Tue01Dec` / `pdz_manga_sharpen_Tue01Dec` | float | `-1` | Advanced tuning: lightness under which the picture is solid ink (OkLab L), outline threshold (relative depth curvature; lower = more lines), sharpening after the style pass (0..0.5). `-1` = preset. |
| `pdz_manga_debug_Tue01Dec` / `pdz_manga_look_log_Tue01Dec` | int / bool | `0` / `false` | Testing: 1 = ink lines only, 2 = linear depth, 3 = object ids, 4 = surface directions, 5 = which lines (yellow depth, magenta object, cyan crease), 6 = the view model; diagnostic `pdz_manga_log:` lines every 5 s (frame order around the scene copy, depth captures, view constants, material swaps). |
| `pdz_manga_cel_lighting_Tue01Dec` | int | `-1` | With the look on: cel lighting inside Rare's own shaders (ported from PerfectDarkZeroReworked: only the lighting is banded, textures stay sharp; N.L toon steps, flat reflection normals, no specular exponent unless the toon highlights are on; Rare's glow kept). `-1` = the preset's (on in every preset), `0` = off, `1` = on. With `pdz_manga_look_Tue01Dec = false` it is off whatever this says. The first use of each shader compiles a variant on the shader-prepare workers (about 0.5 s, the stock shader meanwhile); cached in `<shader dir>\manga_Tue01Dec`. See `docs/MANGA_LOOK.md`. |
| `pdz_manga_cel_bands_Tue01Dec` | int | `-1` | Cel lighting: light steps per octave and N.L levels, 2..8 (`-1` = preset: 3, the reference). |
| `pdz_manga_cel_sun_Tue01Dec` | bool | `true` | Cel lighting: also step the sun's N.L in Rare's deferred sun / ambient pass (our addition; not in the reference). |
| `pdz_manga_cel_probe_Tue01Dec` | bool | `false` | Testing: while cel lighting is on, count every draw's pixel shader and log `pdz_manga_cel_probe:` coverage lines every 10 s. Per-shader patch lines need `pdz_manga_look_log_Tue01Dec`. |
| `pdz_manga_crease_Tue01Dec` | float | `-1` | Round 2 (with the look on): crease lines where the surface turns by more than this many degrees across the line width, from Rare's own G-buffer surface directions (things drawn after the G-buffer, and everything when materials are flat, use directions rebuilt from the depth). `0` = none; `-1` = preset (manga 45, reveal 35, comic 35). |
| `pdz_manga_object_lines_Tue01Dec` | int | `-1` | Round 2: a line round every object (Rare's drawable instance of each opaque scene draw, written to an object-id target), where the neighbouring object's surface also breaks (never along a seam inside a flat wall). `-1` = preset (on), `0` = off, `1` = on. |
| `pdz_manga_char_outline_scale_Tue01Dec` | float | `-1` | Line width on characters against the world's (`-1` = preset: manga 1.5). Characters are told by their meshes on bones (`pdz_manga_char_link_Tue01Dec`, on). |
| `pdz_manga_char_link_Tue01Dec` | bool | `true` | A draw whose vertex shader is skinned or bone-attached (Rare's characters; not alpha-tested foliage) counts as a character's: thicker outlines, the 90s preset's rim. A few bone-driven props count too. |
| `pdz_manga_toon_spec_Tue01Dec` / `pdz_manga_toon_spec_threshold_Tue01Dec` | float | `-1` | Toon highlights (with cel lighting): Rare's own specular cut into crisp white shapes in the light passes; brightness (`-1` = preset: manga 1.8, original 2.4, comic off; `0` = no specular) and where the shape's edge sits, 0..1 (manga 0.48, original 0.42). |
| `pdz_manga_rim_Tue01Dec` | float | `-1` | A thin light rim where a surface turns away from the camera, strongest at silhouettes (`-1` = preset: manga 0.2, original 0.2, comic 0). |
| `pdz_manga_paint_Tue01Dec` | float | `-1` | Paint smoothing before the bands: a Kuwahara filter that removes the photographic texture grain and keeps edges, 0..1, radius scaled with the resolution (`-1` = preset: manga 0.8, original 0.2, comic 0). |
| `pdz_manga_crease_px_Tue01Dec` | float | `-1` | Width of crease / inner lines in 720p pixels, so outlines can be thick and inner lines thin (`-1` = preset: manga 1.1, others the outline width). |
| `pdz_manga_shadow_tint_Tue01Dec` / `pdz_manga_shadow_hue_Tue01Dec` | float | `-1` | A cool tint in the shadows (lit colours untouched), 0..1 (`-1` = preset: manga 0.4, original 0.25, comic 0), and its hue in OkLab degrees (260 blue .. 300 purple; preset 285). |
| `pdz_manga_char_crease_Tue01Dec` | float | `-1` | The crease angle on characters, in degrees: higher keeps smooth skin and faces clean, only real folds and features ink (`0` = the same as everything else; `-1` = preset: comic 48). |
| `pdz_manga_char_folds_Tue01Dec` | int | `-1` | Characters keep their normal maps under flat materials, and their creases read them: cloth folds, seams, belts and mask edges ink, a face's polygon facets do not (`-1` = preset: comic on; `0` off, `1` on). |
| `pdz_manga_shadow_dark_Tue01Dec` / `pdz_manga_shadow_ink_Tue01Dec` | float | `-1` / `0` | The sun's cast shadows hard-edged and this much darker, 0..1 (`-1` = preset: comic 0.45, others the original soft shadow); an ink line along their edges, 0..1 (`0` = off). |
| `pdz_manga_cel_bands_char_Wed02Dec` / `pdz_manga_cel_bands_world_Wed02Dec` | int | `-1` / `-1` | Comic: light tones on characters (`2` = lit / unlit with a hard edge, up to 8) and on the world (`0` = the original smooth lighting); `-1` = preset (comic 2 / 0; the other presets `pdz_manga_cel_bands_Tue01Dec`). |
| `pdz_manga_normal_ink_Wed02Dec` / `pdz_manga_cavity_Wed02Dec` | float | `-1` / `-1` | Comic: ink where the original normal-map detail on the world changes sharply (panel seams, grooves, rivets, carved edges), and ink shading in grooves and recesses, 0..1; `-1` = preset (comic 0.7 / 0.5). |
| `pdz_manga_flash_steps_Wed02Dec` | int | `-1` | Comic: muzzle flashes, sparks and fire sprites in 2-3 hard colour steps from their own hue (a white-hot core, yellow, orange) with hard edges; their shapes, sizes and timing are the original's. `-1` = preset (comic on), `0` off, `1` on. |
| `pdz_manga_fx_ink_Tue01Dec` / `pdz_manga_fx_bands_Tue01Dec` / `pdz_manga_fx_smoke_Tue01Dec` | float / int / float | `-1` | **Work in progress, off in every preset**: inked effects (muzzle flashes, sparks, impacts as flat steps with an ink outline; smoke as flat grey). `1` to try. |
| `pdz_manga_noir_cut_Tue01Dec` | float | `0` | Noir: where the cut between white and black sits, in stops around the picture's own average brightness (it follows each place's light, so night levels do not go all black); `+` = more black, `-` = more white. |
| `pdz_manga_noir_red_Tue01Dec` / `pdz_manga_noir_red_hue_tolerance_Tue01Dec` | float | `1` / `14` | Noir: how strongly the scene's reds stay, as one flat strong red (0 = black and white only), and how far from pure red a hue may be, in degrees. |
| `pdz_manga_noir_streaks_Tue01Dec` | float | `0.25` | Noir: a rough print, thin white scratches and streaks in the black areas, 0..1 (0 = clean black). |
| `pdz_manga_gamma_Tue01Dec` | float | `-1` | The tone curve on the lightness, below 1 = brighter (`-1` = preset: manga 0.8, comic 0.8, original 1). |
| `pdz_manga_glow_Tue01Dec` | float | `1` | Rare's glow (lamps, lanterns, screens) under the look, 0..1; `1` = Rare's, so it survives every preset (round 1's reference used 0.15). |
| `pdz_manga_foliage_lines_Tue01Dec` | float | `-1` | Round 2: line strength on alpha-tested draws (foliage, fences, hair), 0..1 (`-1` = preset: manga 0.4, reveal / comic 0.5). |
| `pdz_manga_texture_lines_Tue01Dec` | float | `0` | Round 2, optional: thin lines where Rare's texture colour changes sharply, 0..1. Reads as etching on carved stone in daylight, scratchy elsewhere; off by default. |
| `pdz_manga_exposure_Tue01Dec` / `pdz_manga_warmth_Tue01Dec` | float | `-99` | Round 2: brightness lift in stops (0 = Rare's) and colour warmth -1 (cool) .. 1 (warm). Any value below -10 (the default -99) takes the preset's (manga / reveal 0, comic +1.0 stop and 0.45). |
| `pdz_manga_cel_viewmodel_Tue01Dec` | bool | `false` | Round 2: cel lighting also on the first-person view model (Jo's arms and gun). `false` = the view model keeps Rare's lighting, shine and reflections inside the cel-lit shaders (per pixel, by depth), and in the post pass it keeps its shape (solid ink only in its darkest third, no dots); it still gets ink lines. |
| `pdz_manga_viewmodel_cm_Tue01Dec` | float | `60` | Round 2, advanced: the view model is everything nearer than this many centimetres. |
| `pdz_fx_ao_Tue01Dec` / `pdz_fx_contact_shadows_Tue01Dec` / `pdz_fx_ssr_Tue01Dec` / `pdz_fx_rt_reflections_Tue01Dec` / `pdz_fx_rt_local_shadows_Tue01Dec` / `pdz_fx_rtao_Tue01Dec` / `pdz_fx_cg90_Tue01Dec` | bool | `false` | Effects lab (native renderer, experimental): screen-space AO into the ambient term, contact shadows towards the sun, screen-space reflections, ray-traced mirror reflections, ray-traced local-light shadows, ray-traced AO, and a "90s CG" preset (RT reflections + RT local shadows). Each is off by default; all off = Rare's picture and nothing of the lab runs. The ray-traced ones need DXR 1.1 and must be on when the game starts. Strengths, radii and the testing views: see `docs/EFFECTS_LAB.md`. |
| `pdz_fx_sgi_Wed02Dec` | bool | `false` | Late-90s SGI render style (needs DXR 1.1; must be on when the game starts; the old name `pdz_fx_cg90_Tue01Dec` also turns it on): ray-traced reflections that replace the surface by its gloss and the viewing angle (only truly polished things are mirror-sharp; matt stays matt), chrome and wet sheen on characters and metal, embossed surfaces from the original normal maps, a cool fill / warm key colour grade with deep contrast, glowing lights, a coloured rim on characters, ray-traced shadows from local lights. Pieces: `pdz_fx_sgi_bump_Wed02Dec` 0.6, `pdz_fx_sgi_sheen_Wed02Dec` 0.7, `pdz_fx_sgi_glow_Wed02Dec` 0.6, `pdz_fx_sgi_grade_Wed02Dec` 0.75, `pdz_fx_sgi_floor_Wed02Dec` 0.6. |
| `pdz_fx_cg90_spec_boost_Tue01Dec` / `pdz_fx_cg90_spec_tightness_Tue01Dec` | float | `3` / `1.5` | 90s CG preset: Rare's own specular in the sun and local light passes made brighter, and its power multiplied (tighter highlights); `1` = Rare's. |
| `pdz_fx_cg90_rim_Tue01Dec` / `pdz_fx_cg90_rim_tint_Tue01Dec` | float / string | `0.55` / `"-1"` | 90s CG preset: a coloured edge light from above on characters (by their object ids; everything else only faintly at silhouettes); the colour as `"r g b"` or `-1` = the level's sky and sun colours. |
| `pdz_fx_cg90_reflection_strength_Tue01Dec` | float | `1.6` | 90s CG preset: how much of Rare's polished surface the ray-traced mirror replaces (`1` = the lab's half; up to 80 %). |
| `pdz_fx_cg90_grade_Tue01Dec` | float | `0.6` | 90s CG preset: richer colour and a gentle contrast curve, 0..1. |
| `pdz_fx_view_x_sign_Tue01Dec` | int | `-1` | Effects lab, debug: the sign of view x against the screen's u in the lab's maths (`-1` agrees with Rare's normals: check view 3). |
| `pdz_test_freeze_Tue01Dec` | bool | `false` | Testing tool: the game steps 1 microsecond a frame, so the world stands still while the picture keeps being drawn (render settings compared on one moment). |
| `user_language` | int | `1` | Game language: `1` English, `3` German, `4` French. SDK cvar, applied by a hook in [`src/game_patches.cpp`](../src/game_patches.cpp) because the SDK's `XGetLanguage` ignores it. Languages missing from `loc/` fall back to English. Restart after changing it. |

The source Xenia patch file also contains a "Bottomless Clip" patch. It is
not ported yet, so there is no corresponding cvar in this project.

## `mapping.toml` reference

| Key | Type | Default | Effect |
|---|---|---|---|
| `input_backend` | string | `"sdl"` | `""` is rejected by validation (logs a warning, falls back to default) - must be an explicit `"sdl"`, `"xinput"`, or `"nop"` (input disabled). |
| `hid_mappings_file` | string | `"gamecontrollerdb.txt"` | Extra SDL gamepad mappings loaded for controllers SDL doesn't already recognize, or `""` to skip. `gamecontrollerdb.txt` next to the exe is staged by `CMakeLists.txt` from [`gamecontrollerdb.txt`](gamecontrollerdb.txt) in this folder, sourced from [mdqinc/SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) - re-copy that file from upstream any time to refresh it. |
| `guide_button` | bool | `true` | Whether the controller Guide/PS button is routed to the guest. |
| `mnk_mode` | bool | `true` | Enables keyboard-as-controller input, merged in alongside any physical gamepad (see below). |
| `mnk_mouse` | bool | `true` | Routes mouse movement to the right stick when `mnk_mode` is on. Off means the right stick only comes from the `keybind_rstick_*` keys. |
| `mnk_sensitivity` | double | `1.0` | Mouse sensitivity for the right stick, range `0.01`-`10.0`. |

Gamepad button layout itself (DualShock 4, DualSense, Xbox, Switch Pro, ...)
isn't a setting here - SDL auto-detects the controller and maps it to the
Xbox 360 layout the game expects.

## Adding more cvars

Any cvar declared with `REXCVAR_DECLARE` under
`rexglue/win-amd64/include/rex/**/flags.h` can be added the same way: pick
the file matching its concern (hardware vs. input), add `key = value`. If it
needs to apply before the window/overlays exist (true for everything
currently listed), it belongs in one of these two files loaded from
`OnConfigurePaths`; if it's a Keybinds-category hotkey, see the caveat above
instead.

`graphics_backend` isn't an SDK cvar - it's defined with
`REXCVAR_DEFINE_STRING` in [`src/game_cvars.cpp`](../src/game_cvars.cpp),
with its declaration in [`src/game_cvars.h`](../src/game_cvars.h). Project
cvars register at static-init time, so they load with the first config pass.
Define future project-specific toggles there, read them with
`REXCVAR_GET(name)`, and document them in this table.
