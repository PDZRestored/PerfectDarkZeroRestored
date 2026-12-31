# Credits (for the release audit)

Findings and work from outside this project that the build uses or was guided by. Nothing from the projects below
is copied: each entry says what was taken (an observation, an idea) and where our own implementation is.

| Who | What | Where in this repo |
|---|---|---|
| **Perfect Dark Zero: Reinstated** (2023PerfectDark / PerfectDark023) | Found that Rare's Havok world is stepped once per frame with a fixed 1/60 s solver step, so physics runs at double speed at 120 fps ("PDZ physics timing: frame 0.007790s, solver 0.016667s -> 0.007790s"). Their source isn't public; our fix is our own, from TU3's code | `src/mod/physics_step.cpp` (`pdz_physics_frame_step`), docs/FPS120_REPORT.md D7 |
| **Perfect Dark Zero: Reinstated** (2023PerfectDark / PerfectDark023) | Found Rare's own snowfall emitter (`aid_xml_emitter_snow`) and the routine that starts it, which nothing in the retail game calls. Our code, values and roof rule are our own: Rare's numbers unchanged | `src/mod/rare_snow_Mon21Dec.cpp` (`pdz_restore_rare_snow_Mon21Dec`) |
| ReXGlue SDK (thirdparty/rexglue-sdk) | The recompilation toolkit and runtime this build runs on | thirdparty/rexglue-sdk (its own licence) |
| XenosRecomp (fork, outside the repo) | Translates the game's Xenos shaders for the native renderer | docs/RELEASE_SHADERS.md, docs/RELEASE_FIRST_RUN.md |
| n64decomp/perfect_dark | The N64 Counter-Operative rules the parked counter-op mode followed | docs/COUNTEROP_STUDY.md section 2 |
| xenia-canary/game-patches | The 60 FPS and 16:9 patches' origin | README.md Credits |
| SDL_GameControllerDB | Gamepad mappings next to the exe | settings/README.md |
