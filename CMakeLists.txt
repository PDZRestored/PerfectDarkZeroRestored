# perfectdarkzerorecomp - ReXGlue Recompiled Project
#
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(perfectdarkzerorecomp LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


# Fix git symlinks on Windows (libmspack in SDK uses symlinks)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/fix_symlinks.cmake)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_optimizations.cmake)
# Compiler experiments: -march=x86-64-v3, ThinLTO tuning, PGO (all off by default; docs/PERFORMANCE.md).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/pdz_compiler.cmake)

# Build ReXGlue SDK from source (git submodule)
set(REXSDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rexglue-sdk" CACHE PATH "Path to rexglue-sdk source tree" FORCE)

# Enable both graphics backends
if(WIN32)
    set(REXGLUE_USE_D3D12 ON CACHE BOOL "Enable D3D12 graphics backend")
endif()
set(REXGLUE_USE_VULKAN ON CACHE BOOL "Enable Vulkan graphics backend")


include(generated/rexglue.cmake)

# tu3-base branch: the game is Title Update 3 (assets/default.xexp). Every
# mod hook names a launch address, so the mods stay out until re-targeted.
option(PDZ_NO_MODS "Build without the game mods (TU3 bring-up)" ON)

set(PERFECTDARKZERORECOMP_SOURCES
    src/main.cpp
    src/game_patches.cpp
    src/game_cvars.cpp
    src/local_profiles.cpp
    src/mod/third_person.cpp
    src/mod/look_tuning.cpp
    src/mod/live_toggles.cpp
    src/mod/aim_assist.cpp
    src/mod/ragdoll_tuning.cpp
    src/mod/fov_tuning.cpp
    src/mod/cover_log.cpp
    src/mod/ai_cover_fixes.cpp
    src/mod/controls_fixes.cpp
    src/mod/combat_log.cpp
    src/mod/shot_log.cpp
    src/mod/game_fixes.cpp
    src/mod/ai_game_fixes.cpp
    src/mod/ai_state_log.cpp
    src/mod/music_log.cpp
    src/mod/dlc_maps.cpp
    src/mod/mp_music.cpp
    src/mod/tu_fixes.cpp
    src/mod/button_log.cpp
    src/mod/fx_log.cpp
)

if(PDZ_NO_MODS)
    set(PERFECTDARKZERORECOMP_SOURCES src/main.cpp src/game_cvars.cpp)
endif()

# Ported to Title Update 3 so far (docs/TU3_BASE.md, re-targeting checklist):
# the interactive music player TU3 removed (restored from launch), the
# 60 fps unlock, the kept aim options, the fast-look zoom brake, the kept
# game fixes, the enemy AI fixes, the multiplayer Music row and Rare's cut
# Plant the Flag scenario (off by default).
list(APPEND PERFECTDARKZERORECOMP_SOURCES
    src/music/music_restore.cpp
    src/game_patches.cpp
    src/mod/aim_assist.cpp
    src/mod/mouse_look.cpp
    src/mod/mnk_layout.cpp
    src/mod/minigame_input.cpp
    src/mod/zoom_steps.cpp
    src/mod/fov_tuning.cpp
    src/mod/look_tuning.cpp
    src/mod/game_fixes.cpp
    src/mod/ai_game_fixes.cpp
    src/mod/ai_cover_fixes.cpp
    src/mod/fix_log.cpp
    src/mod/mp_music.cpp
    src/mod/mp_music_custom.cpp
    src/mod/menu_quit_Tue01Dec.cpp
    src/mod/latam_spanish_Fri04Dec.cpp
    src/mod/render/frame_rate_Fri04Dec.cpp
    src/mod/music_cause_log.cpp
    src/mod/cut_scenarios.cpp
    src/mod/cover_round_Tue01Dec.cpp
    src/mod/cover4_Tue01Dec.cpp
    src/mod/snap_aim_Sat19Dec.cpp
    src/mod/bot_turrets.cpp
    src/mod/minigame_log.cpp
    src/mod/objective_bots.cpp
    src/mod/bot_watch.cpp
    src/mod/cue_fixes.cpp
    src/mod/lab_grate_sound.cpp
    src/mod/audio_presence_log.cpp
    src/mod/restorations.cpp
    src/mod/lab_restorations.cpp
    src/mod/level_memory.cpp
    src/mod/lab_cut_content.cpp
    src/mod/lab_stealth.cpp
    src/mod/cover_log_tu3.cpp
    src/mod/press_log_Wed16Dec.cpp
    src/mod/pt_r3_toggle_Sun20Dec.cpp
    src/mod/developer_Sun20Dec.cpp
    src/mod/voice_volume.cpp
    src/mod/lab_light_shot_log.cpp
    src/mod/lab_light_level.cpp
    src/mod/lab_dark_patches.cpp
    src/mod/mp_announcer.cpp
    src/mod/anim_log.cpp
    src/mod/anim_viewer.cpp
    src/mod/ai_behaviour_debug.cpp
    src/mod/physics_step.cpp
    src/mod/ragdoll_step_fix_Mon16Nov.cpp
    src/mod/guard_footsteps_Mon16Nov.cpp
    src/mod/camera_blend_60_Tue17Nov.cpp
    src/mod/mount_log_Tue24Nov.cpp
    src/mod/mount_step_Tue24Nov.cpp
    src/mod/camera_sounds_Tue17Nov.cpp
    src/mod/restored_sounds_Tue17Nov.cpp
    src/mod/restored_sounds_r2_Tue17Nov.cpp
    src/mod/bymodel_sounds_Wed18Nov.cpp
    src/mod/restored_voice_Wed18Nov.cpp
    src/mod/rocket_sound_log_Tue24Nov.cpp
    src/mod/sounds_Wed25Nov.cpp
    src/mod/spike_probe_Fri27Nov.cpp
    src/mod/fx_probe_Fri27Nov.cpp
    src/mod/render/step_log_Fri27Nov.cpp
    src/mod/render/fixed_steps_Sat28Nov.cpp
    src/mod/lantern_fire_Sat28Nov.cpp
    src/mod/rare_snow_Mon21Dec.cpp
    src/mod/carroll_orders_Sat28Nov.cpp
    src/mod/camera_roll_Sun29Nov.cpp
    src/mod/audioscope_fixes_Sun29Nov.cpp
    src/mod/audioscope_wheel_Sun29Nov.cpp
    src/mod/camera_motor_Fri27Nov.cpp
    src/mod/camera_log_Wed25Nov.cpp
    src/mod/hit_sound_Thu26Nov.cpp
    src/mod/scripted_scan_Thu26Nov.cpp
    src/mod/skeleton_smooth_Thu26Nov.cpp
    src/mod/reflection_own_view_Wed25Nov.cpp
    src/mod/artefact_mode_Wed25Nov.cpp
    src/mod/contact_log_Wed18Nov.cpp
    src/mod/restored_sounds_r3_Wed18Nov.cpp
    src/mod/hums_Fri20Nov.cpp
    src/mod/sound_heard_Fri20Nov.cpp
    src/mod/guest_readable_Sat21Nov.cpp
    src/mod/look_hold_Fri20Nov.cpp
    src/mod/glass_door_Fri20Nov.cpp
    src/mod/walls_Fri20Nov.cpp
    src/mod/datathief_log_Thu19Nov.cpp
    src/mod/aim120_Wed18Nov.cpp
    src/mod/sound_missing_log_Tue17Nov.cpp
    src/mod/sound_census_Tue17Nov.cpp
    src/mod/unwired_sounds_Tue17Nov.cpp
    src/mod/restore_small_Sun29Nov.cpp
    src/mod/convos_Sun29Nov.cpp
    src/mod/conversation_hint_Sun29Nov.cpp
    src/mod/robotrans_Sun29Nov.cpp
    src/mod/ally_talk_Sun29Nov.cpp
    src/mod/jungle_pilot_Sun29Nov.cpp
    src/mod/maihem_outpost_Sun29Nov.cpp
    src/mod/taunt_exchange_Sun29Nov.cpp
    src/mod/boss_taunts_Sun29Nov.cpp
    src/mod/speech_polish_Sun29Nov.cpp
    src/mod/magsec_ricochet_Sun29Nov.cpp
    src/mod/test_board_Mon30Nov.cpp
    src/mod/magsec_path_log_Mon30Nov.cpp
    src/mod/squad_cross_Mon30Nov.cpp
    src/mod/rumble_Mon30Nov.cpp
    src/mod/unarmed_log.cpp
    src/mod/prop_motion_rate.cpp
    src/mod/player_move.cpp
    src/mod/move_stop_Mon30Nov.cpp
    src/mod/hifps_movement_Mon14Dec.cpp
    src/mod/rate_fixes.cpp
    src/mod/file_read_log.cpp
    src/mod/stream_bank_warm.cpp
    src/mod/transparency_water.cpp
    src/mod/pt_objects_Thu03Dec.cpp
    src/mod/pt_surface_probe_Mon07Dec.cpp
    src/mod/pt_inspector_Mon07Dec.cpp
    src/mod/distant_lights.cpp
    src/mod/native_memcpy.cpp
    src/mod/hook_profile.cpp
    src/mod/crash_dump.cpp
    src/mod/render/shadow_record.cpp
    src/mod/render/shadow_hooks.cpp
    src/mod/render/sign_lights.cpp
    src/mod/render/beam_fade_Mon16Nov.cpp
    src/mod/render/shadow_cvars.cpp
    src/mod/render/shadow_dump.cpp
    src/mod/render/native/native_cvars.cpp
    src/mod/render/native/native_device.cpp
    src/mod/render/native/native_safe_exit_Wed09Dec.cpp
    src/mod/render/native/native_passes.cpp
    src/mod/render/native/native_labdark.cpp
    src/mod/render/native/native_manga_Tue01Dec.cpp
    src/mod/render/native/native_manga_tag_Tue01Dec.cpp
    src/mod/render/native/native_fx_Tue01Dec.cpp
    src/mod/render/native/native_fx_rt_Tue01Dec.cpp
    src/mod/render/native/native_pt_Wed02Dec.cpp
    src/mod/render/native/native_pt_sky_Fri04Dec.cpp
    src/mod/render/native/native_dlss_Fri04Dec.cpp
    src/mod/render/native/native_streamline_Sat05Dec.cpp
    src/mod/render/native/native_pt_lights_Fri04Dec.cpp
    src/mod/render/native/native_pt_data_Mon07Dec.cpp
    src/mod/render/native/native_pt_glow_objects_Mon07Dec.cpp
    src/mod/render/native/native_pt_chars_Tue08Dec.cpp
    src/mod/render/native/native_manga_cel_Tue01Dec.cpp
    src/mod/render/native/native_postfx.cpp
    src/mod/render/native/native_textures.cpp
    src/mod/render/native/native_menu_card.cpp
    src/mod/render/native/native_async_upload.cpp
    src/mod/render/native/native_surfaces.cpp
    src/mod/render/native/native_present.cpp
    src/mod/render/native/native_autodiff.cpp
    src/mod/render/native/native_passdump.cpp
    src/mod/render/test_harness.cpp
    src/mod/render/test_pad_driver.cpp
    src/mod/render/native/native_shaders.cpp
    src/mod/render/native/native_binder.cpp
    src/mod/render/native/native_pipeline.cpp
    src/mod/render/native/native_depth20e4.cpp
    src/mod/render/native/native_pt_shader_cache_Tue15Dec.cpp
    src/mod/render/native/native_coissue.cpp
    src/mod/render/native/native_blend7e3.cpp
    src/mod/render/native/native_draw.cpp
    src/mod/render/native/native_drawdump.cpp
    src/mod/render/native/native_memlog.cpp
    src/mod/render/native/native_watchdog.cpp
    src/mod/render/native/native_recthread.cpp
    src/mod/render/native/native_reclist.cpp
    src/mod/render/shadow_assert.cpp
    src/mod/render/frame_timing.cpp
    src/mod/render/gpu_census.cpp
    src/mod/render/gpu_sync.cpp
    src/mod/render/pm4_skip.cpp
    src/mod/render/cpu_placement.cpp
    src/mod/render/game_pace.cpp
    src/mod/render/ultrawide_Mon30Nov.cpp
    src/mod/render/cutscene_smooth.cpp
    src/mod/render/latency_log.cpp
    src/mod/render/sun_shadows.cpp
    src/mod/render/game_thread_sampler.cpp
    src/mod/render/guest_ip_profile.cpp
    src/mod/player_limit.cpp
    src/mod/test_mp_setup.cpp
    src/mod/motion_test_Mon14Dec.cpp
    src/mod/pt_audit_Tue15Dec.cpp
    src/build_info.cpp
    src/mod/render/native/native_dxc.cpp
    src/mod/render/native/native_generate.cpp
    src/mod/render/native/native_pipeline_seed.cpp
    src/setup/first_run.cpp
    src/setup/platinum.cpp
    src/setup/setup_window.cpp
    src/setup/theme.cpp
    src/setup/settings_window.cpp
    src/mod/gameplay_preset_Wed02Dec.cpp
    src/setup/disc_languages_Wed02Dec.cpp
    src/setup/screens_Fri04Dec.cpp
    src/setup/update_check.cpp
    src/setup/map_packs.cpp
)

if(WIN32)
    list(APPEND PERFECTDARKZERORECOMP_SOURCES
        src/perfectdarkzerorecomp.rc
    )
endif()

if(WIN32)
    add_executable(perfectdarkzerorecomp WIN32 ${PERFECTDARKZERORECOMP_SOURCES})
else()
    add_executable(perfectdarkzerorecomp ${PERFECTDARKZERORECOMP_SOURCES})
endif()
# The release name (2026-11-03): the exe is PDZRestored.exe (with PDZRestored.map). The target, the generated code
# (perfectdarkzerorecomp_*) and the user data folder (Documents\perfectdarkzerorecomp-tu3,
# src/perfectdarkzerorecomp_app.h) keep the old name.
set_target_properties(perfectdarkzerorecomp PROPERTIES OUTPUT_NAME PDZRestored)

rexglue_setup_target(perfectdarkzerorecomp GPU_PLUGINS xenos)
# codegen_options.toml "iso_volatile = true" (docs/CPU_STUDY_2.md): the generated code, and only it, is built with
# standard volatile semantics. The flag is only ever added here, from the same line of the same file that makes the
# code generator emit every guest access as a volatile one, so the two cannot disagree. The title's own sources
# (hooks, the lifted music functions) keep clang's default.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/codegen_options.toml")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/codegen_options.toml" _pdz_iso_volatile REGEX "^iso_volatile[ \t]*=[ \t]*true")
if(_pdz_iso_volatile AND TARGET perfectdarkzerorecomp_recomp)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "codegen_options.toml: iso_volatile is written for clang (-fno-ms-volatile)")
    endif()
    target_compile_options(perfectdarkzerorecomp_recomp PRIVATE -fno-ms-volatile)
    target_compile_definitions(perfectdarkzerorecomp_recomp PRIVATE REX_ISO_VOLATILE_FLAG=1)
    message(STATUS "codegen_options.toml: iso_volatile -> -fno-ms-volatile on the generated code")
endif()
# Startup log line (src/build_info.cpp): the build time and the source commit, written at every build by
# cmake/pdz_build_info.cmake into the build folder (rewritten only when the commit changes).
add_custom_target(pdz_build_info
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/pdz_info
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/pdz_build_info.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/pdz_info/pdz_build_info.h
    COMMENT "Build info (commit, time)")
add_dependencies(perfectdarkzerorecomp pdz_build_info)
target_include_directories(perfectdarkzerorecomp PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/pdz_info)
# Crash breadcrumbs (src/mod/crash_dump.cpp): dbghelp for the stack walk and the minidump; /MAP so the
# host addresses it logs resolve to functions (out/build/<preset>/PDZRestored.map).
if(WIN32)
    target_link_libraries(perfectdarkzerorecomp PRIVATE dbghelp)
    target_link_options(perfectdarkzerorecomp PRIVATE "LINKER:/MAP")
endif()
# NVIDIA DLSS Ray Reconstruction for path tracing (optional; docs: native_dlss_Fri04Dec.h). NVIDIA's SDK
# (github.com/NVIDIA/DLSS) is not part of this repository: point PDZ_DLSS_SDK at a copy of it. Without it the game's own
# denoiser is used.
set(PDZ_DLSS_SDK "" CACHE PATH "A copy of NVIDIA's DLSS SDK (optional)")
if(WIN32 AND PDZ_DLSS_SDK AND EXISTS "${PDZ_DLSS_SDK}/include/nvsdk_ngx.h")
    target_include_directories(perfectdarkzerorecomp SYSTEM PRIVATE "${PDZ_DLSS_SDK}/include")
    target_compile_definitions(perfectdarkzerorecomp PRIVATE PDZ_HAVE_DLSS=1)
    target_link_libraries(perfectdarkzerorecomp PRIVATE "${PDZ_DLSS_SDK}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
endif()
# NVIDIA Streamline for path tracing: Reflex and DLSS Frame Generation (optional; docs: native_streamline_Sat05Dec.h).
# Only the headers are used here (github.com/NVIDIA-RTX/Streamline); its DLLs are read from beside the game.
set(PDZ_STREAMLINE_SDK "" CACHE PATH "A copy of NVIDIA's Streamline SDK (optional)")
if(WIN32 AND PDZ_STREAMLINE_SDK AND EXISTS "${PDZ_STREAMLINE_SDK}/include/sl_dlss_g.h")
    target_include_directories(perfectdarkzerorecomp SYSTEM PRIVATE "${PDZ_STREAMLINE_SDK}/include")
    target_compile_definitions(perfectdarkzerorecomp PRIVATE PDZ_HAVE_STREAMLINE=1)
endif()
# NVIDIA RTXDI for path tracing's direct light (optional; docs: PLAN in the path tracing notes). Not part of this
# repository: point PDZ_RTXDI_SDK at a copy of RTXDI's library (github.com/NVIDIA-RTX/RTXDI-Library). The programs that
# include its shader headers are compiled here at build time (src/mod/render/native/offline/pt_dxil_Sun06Dec.py) and
# only their DXIL goes into the game. Without it the path tracing keeps its own direct light.
set(PDZ_RTXDI_SDK "" CACHE PATH "A copy of NVIDIA's RTXDI library (optional)")
if(WIN32 AND PDZ_RTXDI_SDK AND EXISTS "${PDZ_RTXDI_SDK}/Include/Rtxdi/RtxdiUtils.h")
    set(_pdz_rx "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline/rtxdi_passes_Sun06Dec.hlsl")
    set(_pdz_programs "rx_ris=${_pdz_rx}:main_ris:ps_6_5" "rx_initial=${_pdz_rx}:main_initial:ps_6_5"
        "rx_temporal=${_pdz_rx}:main_temporal:ps_6_5" "rx_spatial=${_pdz_rx}:main_spatial:ps_6_5" "rx_shade=${_pdz_rx}:main_shade:ps_6_5")
    # (Mon 7 Dec, part 6) ReSTIR DI done properly (pdz_pt_restir_di2_Mon07Dec): the same passes with NVIDIA's light cells
    set(_pdz_rx2 "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline/rtxdi2_passes_Mon07Dec.hlsl")
    list(APPEND _pdz_programs "rx2_ris=${_pdz_rx2}:main_ris:ps_6_5" "rx2_cells=${_pdz_rx2}:main_cells:ps_6_5"
        "rx2_initial=${_pdz_rx2}:main_initial:ps_6_5" "rx2_temporal=${_pdz_rx2}:main_temporal:ps_6_5"
        "rx2_spatial=${_pdz_rx2}:main_spatial:ps_6_5" "rx2_shade=${_pdz_rx2}:main_shade:ps_6_5"
        # (TRACK B, the ReSTIR check) NVIDIA's boiling filter as two passes
        "rx2_boil_a=${_pdz_rx2}:main_boil_a:ps_6_5" "rx2_boil_b=${_pdz_rx2}:main_boil_b:ps_6_5")
    list(APPEND _pdz_off_includes "${PDZ_RTXDI_SDK}/Include")
    list(APPEND _pdz_off_deps "${_pdz_rx}" "${_pdz_rx2}")
    target_include_directories(perfectdarkzerorecomp SYSTEM PRIVATE "${PDZ_RTXDI_SDK}/Include")
    target_sources(perfectdarkzerorecomp PRIVATE "${PDZ_RTXDI_SDK}/Source/RtxdiUtils.cpp")
    # (Mon 7 Dec, part 6) NVIDIA's light cells (ReGIR): the cells' layout is worked out by its own code
    target_sources(perfectdarkzerorecomp PRIVATE "${PDZ_RTXDI_SDK}/Source/ReGIR.cpp" "${PDZ_RTXDI_SDK}/Source/RISBufferSegmentAllocator.cpp")
    target_compile_definitions(perfectdarkzerorecomp PRIVATE PDZ_HAVE_RTXDI=1)
endif()
# (Mon 7 Dec) NVIDIA SHaRC, the radiance cache the path tracing's paths end into (optional; pdz_pt_sharc_Mon07Dec). Not part of
# this repository: point PDZ_SHARC_SDK at a copy of it (github.com/NVIDIA-RTX/SHARC). Its shader headers are included only by
# programs compiled here at build time (offline/sharc_glue_Mon07Dec.hlsli joins them to our text); only their DXIL goes into
# the game. '@kPfTrace' = that string of the renderer's source, compiled with the cache in it.
set(PDZ_SHARC_SDK "" CACHE PATH "A copy of NVIDIA's SHaRC (optional)")
if(WIN32 AND PDZ_SHARC_SDK AND EXISTS "${PDZ_SHARC_SDK}/include/SharcCommon.h")
    set(_pdz_sh "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline/sharc_passes_Mon07Dec.hlsl")
    set(_pdz_sh_opt "PDZ_SHARC=1,-enable-16bit-types")
    list(APPEND _pdz_programs "sh_update=${_pdz_sh}:main_update:ps_6_6#SHARC_UPDATE=1,SHARC_ENABLE_CACHE_RESAMPLING=0,${_pdz_sh_opt}" "sh_resolve=${_pdz_sh}:main_resolve:ps_6_6#${_pdz_sh_opt}"
        "sh_trace=@kPfTrace:main:ps_6_6#${_pdz_sh_opt}" "sh_reflect=@kPfReflect:main:ps_6_6#${_pdz_sh_opt}" "sh_mirror=@kPfMirror:main:ps_6_6#${_pdz_sh_opt}"
        "sh_glass=@kPfGlass:main:ps_6_6#${_pdz_sh_opt}" "sh_water=@kPfWater:main:ps_6_6#${_pdz_sh_opt}")
    # (Fri 1 Jan 2027, pdz_pt_wall_ray_once_Fri01Jan) the same six with 2.0.2's text (the wall ray inside the rays' loops): drawn
    # only with that switch off, to compare
    set(_pdz_sh_wl "PDZ_WALL_RAY_IN_LOOP=1,${_pdz_sh_opt}")
    list(APPEND _pdz_programs "sh_update_wl=${_pdz_sh}:main_update:ps_6_6#SHARC_UPDATE=1,SHARC_ENABLE_CACHE_RESAMPLING=0,${_pdz_sh_wl}"
        "sh_trace_wl=@kPfTrace:main:ps_6_6#${_pdz_sh_wl}" "sh_reflect_wl=@kPfReflect:main:ps_6_6#${_pdz_sh_wl}" "sh_mirror_wl=@kPfMirror:main:ps_6_6#${_pdz_sh_wl}"
        "sh_glass_wl=@kPfGlass:main:ps_6_6#${_pdz_sh_wl}" "sh_water_wl=@kPfWater:main:ps_6_6#${_pdz_sh_wl}")
    # (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) four of the five large ones once more as THE FIXED SET (the mirror program
    # is not: no test place draws a mirror, so a fixed one could not be pictured or measured): the switch words of the one
    # table (native_pt_fixed_switches_Fri01Jan.h) written in as numbers by offline/pt_fixed_switches_Fri01Jan.py. The live five
    # above stay: a start draws one set or the other
    set(_pdz_sh_fx "PDZ_FIXED_SWITCHES=1,${_pdz_sh_opt}")
    list(APPEND _pdz_programs "sh_trace_fx=@kPfTrace:main:ps_6_6#${_pdz_sh_fx}" "sh_reflect_fx=@kPfReflect:main:ps_6_6#${_pdz_sh_fx}"
        "sh_glass_fx=@kPfGlass:main:ps_6_6#${_pdz_sh_fx}" "sh_water_fx=@kPfWater:main:ps_6_6#${_pdz_sh_fx}")
    list(APPEND _pdz_off_deps "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/native_pt_fixed_switches_Fri01Jan.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline/pt_fixed_switches_Fri01Jan.py")
    list(APPEND _pdz_off_includes "${PDZ_SHARC_SDK}/include")
    list(APPEND _pdz_off_deps "${_pdz_sh}" "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline/sharc_glue_Mon07Dec.hlsli")
    # (Fri 11 Dec, p43) only the file that reads it: a definition on the whole target recompiles every file when the SDK is
    # switched on (the game's code is the same either way)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/native_fx_rt_Tue01Dec.cpp" APPEND PROPERTY COMPILE_DEFINITIONS PDZ_HAVE_SHARC=1)
endif()
# the programs of the optional SDKs above, compiled at build time (DXIL only)
if(_pdz_programs)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_pdz_pf86 "ProgramFiles(x86)")
    file(TO_CMAKE_PATH "$ENV{${_pdz_pf86}}" _pdz_pf86_dir)
    file(GLOB _pdz_kits LIST_DIRECTORIES true "${_pdz_pf86_dir}/Windows Kits/10/bin/10.*")
    list(SORT _pdz_kits ORDER DESCENDING)
    find_program(PDZ_DXC dxc PATHS ${_pdz_kits} PATH_SUFFIXES x64 NO_DEFAULT_PATH)
    set(_pdz_off_dir "${CMAKE_BINARY_DIR}/pdz_offline")
    set(_pdz_off_h "${_pdz_off_dir}/pt_offline_dxil.h")
    add_custom_command(OUTPUT "${_pdz_off_h}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_pdz_off_dir}"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline/pt_dxil_Sun06Dec.py"
                "${PDZ_DXC}" "${_pdz_off_h}" --strings "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native"
                ${_pdz_off_includes} "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline"
                -- ${_pdz_programs}
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/offline/pt_dxil_Sun06Dec.py" ${_pdz_off_deps}
                "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/native_fx_rt_Tue01Dec.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/mod/render/native/native_pt_full_Thu03Dec.inc.h"
        COMMENT "Path tracing: compiling the programs that use NVIDIA's SDKs (RTXDI, SHaRC; DXIL only)")
    target_sources(perfectdarkzerorecomp PRIVATE "${_pdz_off_h}")
    target_include_directories(perfectdarkzerorecomp PRIVATE "${_pdz_off_dir}")
endif()
if(PDZ_NO_MODS)
    target_compile_definitions(perfectdarkzerorecomp PRIVATE PDZ_NO_MODS=1)
endif()
# Profiling builds only (docs/CPU_STUDY_2.md): a PDB with the generated code's line tables, so a profiler sample's
# address maps to its line in generated/default/*.cpp and from there to the PowerPC instruction it came from
# (tools/perf/ip_ppc_lines.py). /OPT:REF and /OPT:ICF are named because /DEBUG would otherwise turn them off: the
# code is the same as without the option.
option(PDZ_STUDY_PDB "Link PDZRestored.pdb (line tables of the generated code) for profiling" OFF)
if(PDZ_STUDY_PDB AND WIN32)
    target_link_options(perfectdarkzerorecomp PRIVATE "LINKER:/DEBUG" "LINKER:/OPT:REF" "LINKER:/OPT:ICF")
endif()
# The same for the title's own sources (the renderer's record thread: tools/perf/ip_host_lines.py). Line tables
# only: no change to the code the compiler emits.
option(PDZ_STUDY_PDB_MOD "PDZ_STUDY_PDB: line tables for the title's own sources too" OFF)
if(PDZ_STUDY_PDB AND PDZ_STUDY_PDB_MOD AND WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(perfectdarkzerorecomp PRIVATE -gline-tables-only -gcodeview)
endif()
# Counter-Operative (docs/COUNTEROP_STUDY.md), parked 2026-10-30: out of the build unless asked for. ON compiles
# src/mod/counter_op.cpp (its hooks and pdz_counterop* cvars) and the one call site in cut_scenarios.cpp.
# Branch d15-counterop (8 Nov 2026): ON here so the prototype builds and can be tested; the runtime switch
# pdz_counterop stays off by default and every hook passes straight through while it is off. tu3-base keeps OFF.
option(PDZ_COUNTEROP "Build the parked Counter-Operative mod (src/mod/counter_op.cpp)" ON)
if(PDZ_COUNTEROP)
    target_sources(perfectdarkzerorecomp PRIVATE src/mod/counter_op.cpp src/mod/counter_op_menu.cpp
        src/mod/counter_op_view.cpp src/mod/counter_op_triggers.cpp src/mod/counter_op_greet.cpp
        src/mod/counter_op_guards.cpp src/mod/counter_op_jetpack.cpp src/mod/counter_op_hands.cpp
        src/mod/counter_op_pads.cpp src/mod/counter_op_hud.cpp src/mod/counter_op_voice.cpp src/mod/counter_op_wake.cpp src/mod/counter_op_dress.cpp src/mod/counter_op_pvp.cpp
        src/mod/counter_op_anim.cpp src/mod/counter_op_objectives.cpp src/mod/counter_op_spider.cpp
        src/mod/counter_op_unheard.cpp src/mod/counter_op_only_jo.cpp
        src/mod/counter_op_allies.cpp src/mod/counter_op_vehicles.cpp src/mod/counter_op_twins.cpp
        src/mod/counter_op_rooftops.cpp src/mod/counter_op_outpost.cpp src/mod/counter_op_mansion.cpp
        src/mod/counter_op_river.cpp src/mod/counter_op_levels13.cpp
        src/mod/counter_op_turrets.cpp
        src/mod/counter_op_regen_Fri20Nov.cpp
        src/mod/counter_op_reticle_Fri20Nov.cpp
        src/mod/counter_op_quick_Sat21Nov.cpp
        src/mod/counter_op_spectate_Sat21Nov.cpp)
    target_compile_definitions(perfectdarkzerorecomp PRIVATE PDZ_COUNTEROP=1)
endif()

# SDL looks for this file (name set by settings/mapping.toml's
# hid_mappings_file) next to the exe at startup to fill in gamepads it
# doesn't already recognize. Sourced from
# https://github.com/mdqinc/SDL_GameControllerDB, see settings/README.md.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/settings/gamecontrollerdb.txt")
    add_custom_command(TARGET perfectdarkzerorecomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/settings/gamecontrollerdb.txt"
                "$<TARGET_FILE_DIR:perfectdarkzerorecomp>/gamecontrollerdb.txt"
        COMMENT "Copying gamecontrollerdb.txt next to PDZRestored.exe")
endif()

# The shader translator inside the exe, and DXC next to it (cmake/pdz_xenosrecomp.cmake).
include(cmake/pdz_xenosrecomp.cmake)

# Compiler experiments, second half: needs the SDK targets (cmake/pdz_compiler.cmake).
pdz_compiler_finalize()
