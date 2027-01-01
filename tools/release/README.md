# Perfect Dark Zero Restored

Perfect Dark Zero Restored (PDZ Restored) is a native PC version of Rare's Xbox 360 game Perfect Dark Zero. The
game's own code has been recompiled into a Windows program, so it runs directly on your PC. There is no emulator.

As well as the PC version itself, it restores two multiplayer modes Rare left unfinished, Plant the Flag and Protection,
gets bots playing Sabotage and allows matches with up to 31 bots. It adds Counter-Op, a two-player campaign mode,
optional stealth on four missions, and sounds Rare recorded but the game never played.

Version 2.0 adds an optional path-traced renderer: Rare's levels, lit by real light. It is off unless you turn it on,
and it needs a strong NVIDIA RTX graphics card.

No game files come with it. You need your own copy of the game.

## What you get

- **Path tracing (new in 2.0, optional).** The game's light, shadows and reflections are worked out by following
  rays of light through Rare's levels, with NVIDIA DLSS Ray Reconstruction, DLSS Frame Generation and NVIDIA Reflex.
  Rare's levels, materials, colours, fog, HUD and menus are untouched, and it never changes how the game plays. Off
  by default. See "Path tracing" below.
- **Counter-Op.** A new two-player campaign mode, after the N64 original's Counter-Operative: player 1 is Jo,
  player 2 takes over the level's enemy guards one at a time, in split screen. Built on Rare's own co-op and
  multiplayer code, with special parts on most levels: a spiderbot on Datacore, Mai Hem on Mansion, one of the twins
  on Trinity Infiltration, hovercraft drivers on River, Mai Hem's hovercraft gun on Outpost, and flying jetpack
  riders on Datacore, Trinity Escape and Jungle. Two controllers needed.
- **Stealth, optional.** On the Laboratory, the Nightclub docks, the Subway and the Mansion grounds, calm guards
  notice you more slowly in the dark at a distance, can be crept up on from behind, investigate noises, shot-out
  lamps and bodies, and hear gunfire more faintly through walls. What they do and say is Rare's own; the rules for
  when a calm guard notices you are new. The moment a guard sees you in plain view or you go loud, he is Rare's
  own guard again. One switch turns it off.
- **Sounds Rare recorded, now heard.** Body falls, footsteps, pigeons, flies, hums, the buzz of flickering
  fluorescent tubes, sparks, crate and cabinet knocks, bullets into water, the audioscope zoom, the torch click and
  more: only Rare's own recordings, only where Rare's game has the thing and the moment, each on its own switch.
- **Rare's own snowfall (new in 2.0).** Rare finished a snowfall for the game, loaded it with every level and never
  switched it on. In the Restored game it now falls on the Mansion, on River and on the multiplayer maps Tower and
  Gasplant, with Rare's own flakes, amount and speed. It stops under roofs and arches. The Original preset has no
  snow, as on the Xbox 360. With path tracing on, every flake is part of the traced scene and is lit by the light
  around it. Found by Perfect Dark Zero: Reinstated.
- **Two cut multiplayer modes restored.** Rare left Plant the Flag and Protection unfinished. Both are now
  finished and playable, with bots.
- **Bots in Sabotage.** Sabotage shipped without bot support. Now bots play it too.
- **Up to 31 bots** in a match, and 32-player Infection. Bots can use turrets. Facility and Ruin stay 8-player maps,
  as Rare made them.
- Both official map packs, from your own copies. A known fault in some copies of Map Pack One is repaired when you
  install it. The US Platinum Hits disc already has them.
- A native Direct3D 12 renderer that matches the Xbox 360 picture, up to 4K.
- **Far lighting.** Distant lights and lit windows stay lit instead of switching on as you get close.
- 120 fps in the campaign, if your PC and screen can manage it. Multiplayer runs at 60 fps.
- Built on Title Update 3, with all of Rare's fixes.
- Dozens of bug fixes, including aiming, weapons, enemy AI, cover, missing speech and sounds, and menus.
  Cutscenes stay in sync with their sound.
- New in 2.0: snap aim on the left trigger, rolls into and out of cover, and quicker cover: in the Restored game
  Joanna gets into cover, leans out and leans back faster than on the Xbox 360. The Original game keeps Rare's timing.
- New in 2.0: on the Nightclub, Rooftops and the Laboratory, Joanna gets over low edges at 60 and 120 fps as she does
  on the Xbox 360. The other levels move as in 1.0.5.
- A music choice for multiplayer matches, which can also play your own MP3s (see below).
- A settings window with display, graphics, path tracing, frame rate, gameplay, map pack and control options,
  including a field of view slider and an Original / Restored gameplay choice.
- Ultrawide (21:9 and 32:9) and 16:10 screens, the Steam Deck's included.
- Safe mode, for when something goes wrong.
- Designed for a controller. Mouse and keyboard work too, and every key, mouse button and the wheel can be rebound.

## What you need

- Windows 10 or 11, 64-bit.
- A processor with AVX2: Intel 4th generation ("Haswell", 2013) or newer, or AMD Ryzen or newer. Older processors
  can't run this version.
- A graphics card that supports DirectX 12. Cards without "unaligned block-compressed textures" are now supported
  too (on them the water was invisible).
- The Microsoft Visual C++ Redistributable (x64): https://aka.ms/vs/17/release/vc_redist.x64.exe
- Your own Perfect Dark Zero disc, as a disc image (.iso) or its extracted files. Any of the five original retail
  discs works, and so does the US Platinum Hits disc (see below).
- Title Update 3 for Perfect Dark Zero, copied from your own Xbox 360. Any disc's Title Update 3 works. The US
  Platinum Hits disc doesn't need it.
- Optional: the two map packs, copied from your own Xbox 360. On the console they're in
  `Content\0000000000000000\4D5307D3\00000002`.

### For path tracing (optional)

- An NVIDIA GeForce RTX graphics card with a recent driver. Path tracing was built and tested on one PC, with an
  RTX 5090. Slower RTX cards will run it more slowly, and nobody has measured by how much yet.
- Frame generation needs an RTX 40 series card or newer.
- AMD and Intel graphics cards can't use path tracing in 2.0. The rest of the game runs on them as before.
- About 240 MB of disk space for PDZ Restored itself, and room for your graphics driver's own shader cache.

Without path tracing, PDZ Restored needs what it needed before.

## Setting it up

1. Unzip PDZ Restored into its own folder, for example `C:\Games\PDZRestored`.
2. Put your disc image (or the extracted disc) and the Title Update 3 file into the `game` folder.
3. Start `PDZRestored.exe`.
4. The first start checks your game files, prepares them in the `data` folder and makes the graphics shaders. In
   our tests the menus appeared about 20 seconds after the first start, and about 10 seconds after later starts.
   The very first start can take a little longer while Windows checks the new program. For about 5 of those
   seconds the game window is already open and black. That is the renderer getting ready, not a hang. The same
   happens once after each update.

   With path tracing on, the very first start takes about a minute on the PC it was made on, and can take several
   minutes on a slower one (see "Path tracing" below).
5. The settings window opens. Add your map packs on the Map packs tab if you have them, then press Play.

After the first start you can delete the disc image from the `game` folder if you want the space back.

## US Platinum Hits

The US Platinum Hits disc works as it is:

1. Put its disc image (.iso), or the extracted disc, into the `game` folder.
2. You don't need Title Update 3. If one is in the `game` folder, it isn't used for this disc.
3. Both map packs are already on this disc. The Map packs tab shows them as included; there's nothing to add there.

## Counter-Op (two players)

One player is Jo. The other plays the enemy guards: he takes over one guard at a time, and when he dies he takes
another. Jo wins by completing the mission; player 2 wins by stopping her.

1. Connect two controllers. The first one is Jo. (Mouse and keyboard can't be player 1 here: the first controller
   would drive player 1 too.)
2. Choose Campaign, Mission Mode, COUNTER OPERATIVE, then Local.
3. Player 2 joins on the mission select screen, as in co-op. Pick a mission and a difficulty.

While player 2 waits for his next guard, his half of the screen follows Jo. He can't pick anything up, use Jo's
gadgets, drive vehicles or hurt Jo's allies. If Jo leaves him behind (a door she locks behind her, a new part of
the level), he is moved to a guard ahead by himself. Restart mission keeps Counter-Op. On Bridge the jetpack riders
stay the game's own.

## Original or Restored?

The Gameplay tab asks how you want to play. You can change your mind at any time.

- **Original** is Rare's Xbox 360 game as it shipped. You get a higher resolution, a higher frame rate, mouse and
  keyboard, and fixes for crashes and game-breaking problems. Nothing else.
- **Restored** (the default) is the game as PDZ Restored intends it: Rare's bugs fixed, better guard cover, stealth,
  help with aiming on a controller, quicker cover, rolls into and out of cover, and sounds Rare recorded but never
  used.
- **Custom** lets you choose for yourself, in the window or in `settings\hardware.toml`. Nothing you set is changed.

Original and Restored set all the gameplay switches each time the game starts. Your graphics, controls and display
settings are never touched. If you update from an older version, you start on Restored and your own settings are kept.

The modes and maps PDZ Restored adds to the menus (Counter-Op, the finished multiplayer modes and the extra maps) have
their own row, "Restored modes and maps". They stay available in Original unless you switch that row off.

## Settings worth knowing

- **VSync** (Display tab):
  - **On** (the default) locks the game to your screen's refresh. It's smooth at 60 and 120 Hz. On a 144 or
    165 Hz screen it runs at 72 fps.
  - **VRR** is for G-Sync or FreeSync. Only choose it if G-Sync or FreeSync is switched on in your graphics driver
    for this screen. It runs the campaign at up to 120 fps on any VRR screen.
  - **Off** can tear. It no longer speeds up the game's timing.
- **Two looks.** Rare's own picture (the default), with distant lights fixed, at up to 120 fps; or path tracing
  (the Path tracing tab). The Quality preset of earlier versions is gone.
- **Original or Restored** (Gameplay tab): see above.
- **Cover rolls** (Gameplay tab, Custom): on in the Restored game, off in Original. If you turn the row off, it stays
  off.
- **Stealth** (Gameplay tab, part of Restored): on the Laboratory, the Nightclub docks, the Subway and the Mansion
  grounds, calm guards notice you more slowly in the dark and can be crept up on. Seen or loud, they are Rare's own
  guards. Off: guards as on the Xbox 360.
- **Guard voices** (Gameplay tab): how loud characters speak. The default, 0 dB, is Rare's level.
- **Aspect ratio** (Display tab): Auto fills a 16:10, 21:9 or 32:9 screen while you play, and the HUD keeps its shape.
  Menus, videos and cutscenes stay 16:9, as they were made.
- **Monitor** (Display tab): the screen the game opens on, by name.
- **Language** (Display tab): the languages on your own disc.
- **Vibration** (Controls tab): On or Off.
- **Resolution** (Display tab): Desktop resolution is your screen's own size. If you updated from an older
  version and Fullscreen looks soft, the row will show 1920 x 1080: pick Desktop resolution once.
- **Mouse and keyboard:** Esc pauses the game. In menus, Esc goes back and **P** is Start (you need it to start a
  multiplayer match). Enter or left click selects. The Controls tab shows every key and lets you change them.
- **The settings window** opens at every start until you tick "Don't show this again". To bring it back, hold Shift
  while starting the game, or use `PDZ Restored Settings.bat`.

## Path tracing

Path tracing lights the whole game by following rays of light: the sun, the sky and every lamp Rare placed give
real, soft shadows, light bounces from one surface to the next, and water, metal, glass and polished floors
reflect the real level. Rare's levels, materials, colours, fog, exposure, HUD and menus are untouched. It never
changes how the game plays: enemies, hits, timing and the controls are the same with it on or off.

- **It is off by default.** With it off, the game looks and plays as before.
- **Turning it on:** the settings window's **Path tracing** tab: set **Path tracing** to On. It applies the next
  time you start the game. On a PC that can't run it the row is greyed out and says why (no NVIDIA RTX card, no hardware ray
  tracing, or the path tracing files are missing from the game's folder). The game asks the same question when it
  starts, so it always starts: if path tracing can't run, you get Rare's own picture.
- **Comparing:** in the game, the **Delete** key, or a click of the right stick (**R3**) on its own, switches
  between path tracing and Rare's own picture at any time. This works in a session that was started with path
  tracing on.
- **The first start with path tracing takes about a minute on the PC it was made on, and can take several minutes
  on a slower one.** Path tracing is made of 31 graphics programs. They come ready-made with PDZ Restored, but
  your graphics driver must still turn each one into machine code for your card, and it does that the first time
  it meets them. One box with a progress bar shows how far it is. The bar can stand still for a while. Later
  starts take about 15 to 40 seconds. The long start comes once per graphics driver, and once after this update.
  It also comes back if `PDZRestored.exe` is renamed.
- **If it runs slowly: two more rows** on the same tab. Both apply the next time you start the game.
  - **DLSS**: Quality (the default), Balanced, Performance or Ultra Performance. The game traces a smaller picture
    and DLSS scales it up to your screen. Each step down is faster and softer. Try this first.
  - **Frame generation**: Off, 2x, 3x, 4x or Auto. 2x is the default when path tracing is on and your card can do it
    (an RTX 40 series card or newer); on other cards the row is greyed out and says why. 3x, 4x and Auto need an RTX 50
    series card and are greyed out on an RTX 40. The graphics card adds one (2x), two (3x) or three (4x) pictures
    between every two of the game's own, so motion looks smoother; Auto lets NVIDIA choose how many. The game does
    not respond any faster: higher looks smoother, but on a 120 Hz screen the controls respond a little slower.
- **Multiplayer** runs with path tracing too, at up to 60 fps.

**Please be aware:** path tracing has been built and tested on a single PC, with an NVIDIA RTX 5090 on a 4K
screen. There, at 4K with DLSS Quality, the game's own frames came at 28 to 63 a second at five fixed views, before
frame generation. It has not been tried on any other card. If you try it, please tell us your card, your
resolution and the frame rate you get.

Path tracing uses NVIDIA's own files, which come with PDZ Restored unchanged (`nvngx_dlssd.dll`,
`nvngx_dlssg.dll` and the `sl.*.dll` files). They are loaded only when path tracing is on. See "Licences".

## Your own music in multiplayer

Put your MP3 files in the `music` folder next to `PDZRestored.exe`. They appear in the multiplayer Music choice (the
MUSIC row on the match setup screen) as `REMIX: <title>`, after the game's own tracks. Random picks from them too.

The settings window's Music tab opens that folder, lets you pick another one, shows how many MP3s it found and has a
volume slider. 0 dB is the level of Rare's own music. The campaign keeps its own music.

## Performance

Most of the testing has been on one PC, with an NVIDIA RTX 5090. There, without path tracing, it runs the campaign
at 120 fps, and multiplayer, co-op and Counter-Op at 60. With path tracing on at 4K with DLSS Quality, the
game's own frames came at 28 to 63 a second before frame generation. The campaign has also been seen at 120 fps on an
AMD Ryzen 7 9800X3D with an RTX 5080.

Slower PCs should hold 60 fps. How far above 60 you get depends mostly on your processor. AMD and Intel graphics
cards haven't been tested yet, so reports are very welcome.

## If something goes wrong

- **Safe mode:** start `PDZRestored (Safe mode).bat`, or press Safe mode in the settings window. It uses a slower
  compatibility renderer, locked at 60 fps.
- **Bug reports:** please include the newest log from the `logs` folder next to `PDZRestored.exe`. The settings
  window's Advanced tab has a button that opens it. Say which processor and graphics card you have.

## Known issues

Path tracing (new in 2.0):

- **Tested on one PC only**, with an RTX 5090. Slower cards have not been measured.
- **NVIDIA RTX cards only.** AMD and Intel cards can't use path tracing in 2.0.
- **It is demanding.** If it feels slow, choose DLSS Balanced or Performance on the Path tracing tab. The heaviest places are the Nightclub's dance floor, the Mansion and the first rooms of Trinity Escape.
- **At 4K the heaviest places run slower with Frame generation off**, with some long frames. Not understood yet. DLSS Performance helps.
- **The first start with path tracing takes about a minute on the PC it was made on, and can take several minutes on a slower one.** The bar can stand still for a while. Once per graphics driver, and once after this update.
- **It must be on when the game starts.** Delete and R3 switch it off and on again, but can't turn it on for the first time in a session that started without it.
- **Not tried with path tracing:** split screen, the Steam Deck.
- **Fine noise on some far or dim surfaces while the view turns**, most visible on the Bridge and by the River. It settles when the view is still.
- **The frame rate drops** right up close to a large metal surface. DLSS Balanced or Performance helps.
- **Picture-in-picture views use the original lighting** (the alarm, kill and zip-wire insets).
- **Joanna's hands** can show hard-edged shadows in first person.
- **Hair seen close up from behind** (Joanna in the Mansion's opening cutscene) can show a dark, hard-edged round patch on the back of the head.
- **Joanna's gun in third person** (in cover) can lose its reflections as the view turns, and can look too bright in a dark room.
- **Falling snow is lit by the real light around it**, so in the open at night it is hard to see. Flakes close to the view look like small round dots.
- **Zooming in with glass in view** can blur the picture for a moment.
- **Shadows of things that are off screen** can change as you move.
- **Nightclub:** the TV screens are not seen in reflections and do not light the room. The last cutscene is a little darker than the original.
- **Mansion:** dark, hard-edged crack lines can show on some snowy rocks. A hard pale line near the tips of some rocks. The frosted round windows look paler than the original's. The foam of the first waterfall casts a hard shadow. The glass in the last room does not reflect.
- **River:** in the last cutscene the glass inside the ship is too shiny and flickers green. The shadow of an object can stay after the object has been destroyed.
- **Trinity Escape:** a faint dark band can follow the turning signs around the round doors.
- **Jungle:** torchlight in the plank huts flickers more strongly than the original's, in hard-edged patches.
- **Arena:** the podium's floor flickers at the end of the fight.
- **Waterfalls** on the River and in the Jungle are not seen in reflections, and the traced light does not fall on them.
- **Temple:** a faint square can be seen in the pool's splash.
- **Outpost:** after the power is cut, lanterns still light the walls around them.
- **Rooftops:** smoke can vanish at some angles.
- **Subway:** the moonlight on the warehouse floor can change shape as the view turns.
- **Bridge:** the hangar's metal floor plates do not have the original's sheen.
- **Datacore:** the spiderbot's welding, or a burning wreck, lights the room for a few seconds only.
- **Not reflecting or not lit yet:** helmet visors, some sunglasses, the Laboratory's hologram globe, the glass of the Subway's weapon boxes.

The game itself:

- **Trinity Escape:** a blast door can start to close, open again and then shut. Squad members can stay behind to fight; the level brings them to the lift. Once in testing, on an older build, the lift did not start: reload the checkpoint if that happens.
- **Joanna can catch on low edges at high frame rates** on levels other than the Nightclub, Rooftops and Laboratory. If she gets stuck, roll.
- **Ultrawide:** one player at 32:9 found the second mission stretched and the pause menu out of place. If you see this, set Aspect ratio to 16:9 on the Display tab.
- A guard can step in and out of cover again and again (seen in the Subway car park).
- In a cutscene the lighter's flame does not always follow the cigarette (the Laboratory's opening).
- A roll into low cover from a standing start: Joanna can stand up for a moment before she crouches.
- Now and then a press is not taken: a click of the left stick to crouch, or one pull of the trigger from cover.
- Datacore: once in testing a cutscene did not start and Joanna then fell out of the level. It has not happened again, and the cause is not known.
- Subway: the train's windows can flicker between dirty and mirror-like, with path tracing on or off.
- Subway: the robot lifter's sound can go on after it has stopped (very likely in the original game too).
- A diagonal shadow flicker at the end of the Bridge mission. It comes from the game's own shadows and is very likely
  in the original game too.
- Menus and on-screen prompts show Xbox controller buttons, also when you play with mouse and keyboard.
- The first start, and the first start after an update: the game window stays black for about 5 seconds while the
  renderer prepares. It is not a hang.
- A body can occasionally hop slightly after it lands.
- Scenes with many bodies on the ground (about 20 or more) can stutter.
- Counter-Op: player 2's view can show Jo's position for a moment when he dies.
- Counter-Op: player 2 does not wear the armour pieces of the guard he takes over: they fall to the floor, and his
  armour bar shows only the guard's armour value.
- Counter-Op: the security girl (Laboratory, River) has Jo's hands in first person.
- Counter-Op: on Rooftops, a parked 4x4's rear tyres can glow white-purple in split screen.
- Subway: three red screens make no sound when shot.
- Subway: a blue neon sign near the gate keeps glowing after it is shot (Rare's own bug).
- Subway: stepping into the last train can take a second try at 120 fps.
- Getting on or off a ladder, the view can sometimes swing to one side before it straightens.
- A roll out of cover in a corridor takes the wall that matches the one Joanna left. This has been tested in the
  open and in one corridor, not at every corridor mouth.
- If you turn the view while leaning out of cover, the aim moves by about 2 degrees once when you lean back in
  (Rare's own rule). With the stick still, the aim comes back exactly.
- Spiderbots make no sound when they fall: Rare recorded none.

## How it was made

PDZ Restored was made with a lot of help from Claude (Anthropic's AI assistant), which did much of the research,
programming and testing.

## Credits

- **Rare**, for Perfect Dark Zero.
- **nikolaygorb**, for PerfectDarkZeroRecomp, the recompilation this project grew from (MIT licence).
- **The ReXGlue SDK** and its authors, the recompilation toolkit and runtime it is built on.
- **Xenia**, the Xbox 360 research project the SDK draws on.
- **XenosRecomp** by hedge-dev, the shader translator built into PDZ Restored.
- **NVIDIA**, for the technology path tracing is built with: DLSS Ray Reconstruction, DLSS Frame Generation,
  Reflex and Streamline (NVIDIA's own files, unchanged), and RTXDI and SHaRC, whose compiled code chooses the lamps
  that matter for each point and keeps the bounced light.
- **NVIDIA RTX Remix**, whose open-source renderer was the reference for how a path tracer should treat an older
  game's materials and lights; parts of its light sampling were adapted (MIT licence).
- **Microsoft**, for DirectX Raytracing and the DirectX Shader Compiler.
- **PDZ Reinstated / PerfectDark023**, for the idea behind the physics timing fix.
- **2023PerfectDark**, for their contribution to the recompilation.
- The authors of the libraries listed in `THIRD_PARTY_NOTICES.md`.

PDZ Restored is an unofficial fan project. Perfect Dark Zero belongs to Rare and Microsoft, and this project is not
made, approved or supported by them. NVIDIA does not make, endorse or support PDZ Restored. NVIDIA, GeForce, RTX,
DLSS and Reflex are trademarks of NVIDIA Corporation.

Made by a fan, out of love for Perfect Dark Zero and respect for the people at Rare who made it.

## Licences

The licences are in `LICENSE`, `THIRD_PARTY_NOTICES.md` and the `licenses` folder. PDZ Restored includes Microsoft's
`dxil.dll` and `dxcompiler.dll`. By using or sharing PDZ Restored you agree to their terms (`licenses\dxc`,
summarised in `THIRD_PARTY_NOTICES.md`).

PDZ Restored also includes NVIDIA's files for path tracing, under NVIDIA's own licences (`licenses\nvidia-rtx-sdk`,
`licenses\nvidia-streamline`, `licenses\nvidia-rtxdi`, `licenses\nvidia-sharc`):

- NVIDIA's DLSS files (`nvngx_dlssd.dll`, `nvngx_dlssg.dll`), the Reflex parts inside `sl.reflex.dll`, and NVIDIA's
  RTXDI and SHaRC as compiled code inside `PDZRestored.exe` are NVIDIA's proprietary software. They are not under
  this project's MIT licence. You may use them only as part of PDZ Restored, on NVIDIA graphics cards where their
  licences say so; you may not reverse engineer, decompile or disassemble them, remove their notices, or pass them
  on by themselves. NVIDIA gives no warranty for them.
- NVIDIA's Streamline files (`sl.*.dll`) are under NVIDIA's own MIT licence
  (`licenses\nvidia-streamline\LICENSE.txt`).

By using or sharing PDZ Restored you agree to those terms.
