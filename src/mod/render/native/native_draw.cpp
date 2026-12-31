// Native renderer (stage 1): per-draw path (native_draw.h). Everything here is O(1) per draw except the
// vertex / index uploads, which are cached across frames by (guest address, length, content sample hash) in
// persistent upload-heap chunks (GeometryCache). No heap allocation in steady state: the maps are reserved,
// the per-frame tables are reused by key, constant buffers come from the device's frame upload ring.
#include <map>
#include <tuple>
#include "../../motion_test_Mon14Dec.h" // (Mon 14 Dec) pdz::motion for the pdz_motion_glass lines
#include "../../snap_aim_Sat19Dec.h" // (Sat 19 Dec) pdz::snap::DepthWanted
#include "../ultrawide_Mon30Nov.h"
#include "native_streamline_Sat05Dec.h"
#include "native_hlslfix.h"
#include "native_draw.h"
#include "../game_pace.h" // SpLevelName

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <intrin.h> // __rdtsc (pdz_native_draw_timing)
#include <mutex>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <fmt/format.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/xenos.h>
#include <rex/hash.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h> // pdz_native_geometry_watch: the guest memory's write watches

#include "native.h"
#include "native_blend7e3.h"
#include "native_depth20e4.h"
#include "native_device.h"
#include "native_drawdump.h"
#include "native_labdark.h"
#include "native_manga_Tue01Dec.h"
#include "native_manga_cel_Tue01Dec.h"
#include "native_fx_Tue01Dec.h"
#include "native_fx_rt_Tue01Dec.h"
#include "native_pt_Wed02Dec.h"
#include "native_pt_glow_scaled_Sat05Dec.h" // (Sat 5 Dec) glow scaled by the vertex program's table value
#include "native_pt_sky_Fri04Dec.h"
#include "native_pipeline.h"
#include "native_shaders.h"
#include "native_surfaces.h"
#include "native_passdump.h"
#include "native_recthread.h"
#include "native_textures.h"
#include "native_view.h"
#include "../frame_timing.h"

REXCVAR_DEFINE_BOOL(pdz_pt_water_own_fog_Sun20Dec, true, "Render",
                    "Full path tracing (Mon 21 Dec night, C2: the Bridge's far sea not hazed, marks 524 / 525): the water's traced picture is "
                    "fogged by Rare's fog constants of the water's own draw. Before, it used those of the last solid surface drawn (inside "
                    "the temple: no fog nearer than 5 km), so the far sea stood dark and clear in front of hazed cliffs")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_seethrough_picture_Sat19Dec, true, "Render",
                    "Full path tracing (Sat 19 Dec night, item B: sunglasses were flat grey): a see-through piece that gets no traced reflection "
                    "(drawn blended after the light, and not taken as a pane of glass) keeps the reflection Rare painted for it. Before, its "
                    "painted picture was taken away and nothing put in its place. Off = f51")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_person_log_Sat19Dec, false, "Testing",
                    "TESTING TOOL (Sat 19 Dec night): for each character / gun / see-through draw with a painted reflection: whether it keeps Rare's picture")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_held_gun_one_look_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, item H): the gun in a character's hand never takes the first-person gun's painted "
                    "reflection (the Magnum flickered between silver and dark in cover). Off = as before")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_test_wind_run_Tue15Dec, false, "Testing",
                    "TESTING TOOL (Tue 15 Dec): with the world frozen (pdz_test_freeze_Tue01Dec) Rare's wind keeps moving the trees");
REXCVAR_DEFINE_INT32(pdz_test_rare_light_Thu17Dec, 0, "Testing",
                     "TESTING TOOL (Thu 17 Dec, item 2; path tracing off): Rare's own picture without part of its light. Add up: 1 the sky / "
                     "ground ambient of its sun program, 2 that program's shadow-side colour, 4 its sun, 8 every placed light");
REXCVAR_DEFINE_BOOL(pdz_native_debug_no_cb_reuse, false, "Render",
                    "Native renderer diagnostic: upload the float constants for every draw (no reuse by dirty bits).");
REXCVAR_DEFINE_BOOL(pdz_native_state_filter, true, "Render",
                    "Native renderer (stage 2 M5 drawcost3): the draw path does not repeat a D3D12 state call whose "
                    "value the command list already has from the draw path in the same list epoch (topology, "
                    "viewport, scissor, stencil ref, blend factor, the four root CBVs, the three root descriptor "
                    "tables, vertex / index buffers, OMSetRenderTargets); a pass with its own pipeline, a Flush or a "
                    "new frame starts a new epoch. Nothing drawn changes. Off = every call on every draw, as before.");
REXCVAR_DEFINE_BOOL(pdz_native_cb_dedupe, true, "Render",
                    "Native renderer (stage 2 M5 drawcost4): a draw whose bool / loop or system constants are byte for "
                    "byte those of the previous upload in the same device frame binds that upload again instead of a "
                    "new copy (the same GPU address also lets pdz_native_state_filter skip the root CBV call). "
                    "Nothing drawn changes. Off = a new upload of both for every draw, as before.");
REXCVAR_DEFINE_BOOL(pdz_native_cb_used_only, true, "Render",
                    "Native renderer (stage 2 M5 drawcost): a float constant upload writes only the registers the "
                    "shader can read (sidecar float_constants_used, checked against the HLSL, plus the literal "
                    "registers) instead of the whole byte-swapped 4 KB block; the shader reads the same values. "
                    "Shaders with relative constant addressing, or whose HLSL the check does not understand, upload "
                    "the whole block as before. Off = the whole block for every shader.");
REXCVAR_DEFINE_BOOL(pdz_native_up_begin_once, true, "Render",
                    "Native renderer: the BeginVertices that D3DDevice_DrawVerticesUP (sub_826E9A60) calls inside itself "
                    "(return address 826E9AB0, ended by DrawVerticesUP's inlined EndVertices store) is not kept as a "
                    "pending batch: the DrawVerticesUP hook already drew it. Off = every DrawVerticesUP is drawn twice "
                    "(6929aff), which over-blends the frontend UI (mission select arrow / stars / tint).");
REXCVAR_DEFINE_BOOL(pdz_native_pending_begin_late, true, "Render",
                    "Native renderer: issue a BeginVertices batch the game ends without the EndVertices hook (inlined "
                    "store, e.g. the particle / render-list replay 825F1260) at the next native entry point (6929aff). "
                    "Off = the pre-6929aff behaviour (only EndVertices issues; such a batch is replaced by the next "
                    "BeginVertices): A/B for the mission select regression (stage1/subagents/uiselect.md).");
REXCVAR_DEFINE_BOOL(pdz_native_volume_view, true, "Render",
                    "Native renderer: bind a Texture3D copy of a 2D / stacked texture sampled with tfetch3D (else the "
                    "slot stays null). Off by default: Datacore level auto-diff 3.82 off vs 3.99-4.04 on (logs 049-053); "
                    "2.65 / 3.9% off vs 2.82 / 4.5% on (logs 106 / 112, the flare region above the door, "
                    "stage1/subagents/stacked.md). The copy's layer / mip layout: pdz_native_volume_sdk_layers.");
REXCVAR_DEFINE_INT32(pdz_native_log_up_fans, 0, "Render",
                     "Native renderer diagnostic: log the vertices (as uploaded, little-endian floats) and VS c0..c3 of "
                     "the first N DrawVerticesUP / BeginVertices TRIANGLEFAN / TRIANGLESTRIP draws with more than 8 "
                     "vertices (the Rooftops radar disc is a 62-vertex UP fan; 0 = off).");
REXCVAR_DEFINE_BOOL(pdz_native_volume_view_2d, true, "Render",
                    "Native renderer: the volume view (pdz_native_volume_view) for plain 2D textures only (one slice, "
                    "not stacked): a one-slice Texture3D samples exactly like the 2D texture, nothing is replicated. "
                    "The particle glow puffs (BeginVertices caller 825F1260, VS aee0d65f, PS 89234b6d / 041b3bef) "
                    "sample their 128x128 DXT4_5 atlas with tfetch3D; with the slot null they are invisible = the "
                    "Datacore light flare's white core (stage1/subagents/flarehook.md). Stacked textures stay under "
                    "pdz_native_volume_view. Off by default since 14:20: Datacore 2.80 / 4.4% with it on (gate 2.7 / 4.0): the puffs come out too strong. "
                    "7e3 rounding alone cannot explain it (< 0.01 HDR around the glow, stage1/subagents/hdr7e3.md); "
                    "A/B with pdz_native_7e3_blend 1 / 2 (the SDK's source-alpha clamp / its whole output merger).");
REXCVAR_DEFINE_BOOL(pdz_native_volume_view_dxn, true, "Render",
                    "Native renderer: the volume view (pdz_native_volume_view) for k_DXN textures only, stacked or plain "
                    "2D, under a tfetch3D slot. PDZ's water / ice / glass surfaces read their animated two-channel "
                    "normal stacks this way (Nightclub harbour PS ccf49f44 / a2917857 and pieces a271efa0, 18cdab4c, "
                    "89e948e7, 53aa4b67: DXN 128x128 stacks 0F2AD000 / 0F3AD000; Mansion ice d69ac83c / fdd88a8e; "
                    "Datacore glass 7131cd8b / 73db1019). With the slot null the normal decodes to (-1, -1, 0) = -T - B, "
                    "a flat normal lying in the surface plane: the harbour loses its ripples, fresnel and reflection "
                    "and turns flat dark (stage1/subagents/water2.md). A normal map only feeds lighting, never the "
                    "blended colour of particles (the Datacore glow puffs that keep pdz_native_volume_view_2d off are "
                    "DXT4_5). Off: such slots stay null unless pdz_native_volume_view / _2d.");
REXCVAR_DEFINE_BOOL(pdz_native_volume_view_stacked, false, "Render",
                    "Native renderer: the volume view (pdz_native_volume_view) for stacked textures of any format under a "
                    "tfetch3D slot, plain 2D ones excluded (those stay under pdz_native_volume_view_2d: the Datacore "
                    "glow puffs). A/B switch for the projected-texture lights of the light pass (PS 858ecd68 samples "
                    "its DXT1 256x256 projector 0DE2F000 with tfetch3D, layer = animation frame: null natively, the "
                    "likely reason resolve #12 lacks the Nightclub dock-wall caustics; if that texture is plain 2D it "
                    "needs _2d instead, the draw dump's tex line says which) and the stacked particle flipbooks "
                    "(Datacore 512x32x2): off until its Datacore gate run (stage1/subagents/water2.md).");
REXCVAR_DEFINE_BOOL(pdz_native_draw_topology, true, "Render",
                    "Native renderer: the host primitive topology and the QUADLIST / TRIANGLEFAN index expansion follow "
                    "each draw's own primitive type, as the SDK. Off = the topology of the draw that created the PSO "
                    "(TRIANGLELIST / STRIP / FAN and QUADLIST draws with the same shaders and state share one PSO): the "
                    "pre-fix behaviour that drew the Rooftops radar ring strips as fans of spikes "
                    "(stage1/subagents/radar.md).");
REXCVAR_DEFINE_BOOL(pdz_native_sampler_evict, true, "Render",
                    "Native renderer: when the persistent sampler region (1504 descriptors, content-cached sampler "
                    "tables shared by every frame) has no room for a new table, the tables no frame in flight can still "
                    "read are freed at once (first those unused for 600 frames, then, if that freed under 256 "
                    "descriptors, every table unused for 4 frames) and the new table goes there; at most one such pass "
                    "per frame. One level holds about 600 (Datacore, log 173), so without it a session of a few levels "
                    "fills the region and every later table comes from the 512-entry per-frame ring, where a busy frame "
                    "runs out and skips draws (memlog.md N3). Never triggers while the region has room: within a level "
                    "nothing changes. Off = tables are never freed (the old behaviour).");
REXCVAR_DEFINE_BOOL(pdz_native_geometry_vram, true, "Render",
                    "Native renderer: the cached vertex and index data is also kept in video memory, and draws read "
                    "it from there one frame after it was cached. Before, the graphics card read every mesh of every "
                    "pass across the PCIe link from system memory in every frame (the cache lives in CPU-writable "
                    "memory), which costs GPU time that changes from one start of the game to the next. Same data, "
                    "same picture; 32 MB of video memory per cache chunk. false = as before")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pdz_native_geometry_shrink, true, "Render",
                    "Native renderer: the geometry cache (upload-heap chunks of 32 MB, at most 8) releases a chunk no "
                    "draw has used for 7200 frames (about 2 min at 60 Hz: a previous level's static geometry), keeping "
                    "at least 2; its cached ranges are dropped first. Checked every 600 frames. A range of such a chunk "
                    "drawn again is copied again, as on a cache miss (same bytes). Off = chunks are kept for the session "
                    "(up to 256 MB, recycled whole only once all 8 exist).");
REXCVAR_DEFINE_STRING(pdz_pt_draw_skip_Mon07Dec, "", "Testing",
                      "TESTING TOOL (path tracing rebuild part 3, Mon 7 Dec): Rare's draws whose pixel shader hash starts with one of "
                      "these hex prefixes (comma separated; 'c' before 8 hex digits = the draw's caller address; 'fp:' before a "
                      "prefix = only Rare's first-person gun / hands draws; 'fp:*' = all of them, 'fp:rare' = those Rare lights itself (not taken by the tracer), "
                      "'fp:traced' = those the tracer takes) are left out, to prove which "
                      "draw makes a picture fault. Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_draw_list_Mon07Dec, 0, "Testing",
                     "TESTING TOOL (path tracing rebuild part 3, Mon 7 Dec): each change to a value above 0 logs every draw of that "
                     "many whole frames ('pdz_pt_draw_list:' lines: caller, shaders, blend, colour mask, depth, viewport depth "
                     "range, target, whether the tracer takes its material). Works with the native renderer's own output (the "
                     "draw dump does not). 0 = off")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_pt_draw_skip_mode_Mon07Dec, 1, "Testing",
                     "pdz_pt_draw_skip_Mon07Dec: 1 = Rare's draw is not drawn but the tracer still takes its material, "
                     "2 = neither (the draw is gone for both)")
    .range(1, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(pdz_native_draw_memo, 1, "Render",
                     "Native renderer (13 Nov, docs/CPU_STUDY_2.md): 1 = a draw whose register copy equals the "
                     "previous draw's byte for byte reuses that draw's decoded render state and host viewport "
                     "(both are worked out from the register copy alone), and a pipeline lookup with the same "
                     "inputs as the previous one in the same frame returns the same pipeline without building and "
                     "hashing its key. 2 = verify: everything is worked out as before and compared with what "
                     "would have been reused (counted in the draw stats). 0 = off. On by default since Sat 14 Nov (kept by the study's timing table)");
REXCVAR_DEFINE_INT32(pdz_native_geometry_front, 0, "Render",
                     "Native renderer (13 Nov, docs/CPU_STUDY_2.md): 1 = a draw's vertex and index ranges are found "
                     "through a small direct-mapped table in front of the geometry cache's map (two map lookups a "
                     "draw, each a hash and a cold bucket walk, were the record thread's largest single item). The "
                     "table only ever holds the map's own entries and loses a key whenever the map does, so the "
                     "entry found is the same. 2 = verify: both are looked up and compared (counted in the draw "
                     "stats). 0 = off, as before")
    .range(0, 2);
REXCVAR_DEFINE_BOOL(pdz_native_indexed_up, true, "Render",
                    "Native renderer: draw D3DDevice_DrawIndexedVerticesUP (sub_826E9E18, hooked since stage1/subagents/"
                    "hud.md): the UI's indexed shapes (sub_827B5890: TRILIST, 16-bit indices), i.e. the framed top bar "
                    "of Subway / Bridge / Arena and the rings and glow over the front end (20 a frame). Off = not "
                    "drawn natively, as before the hook (A/B).");
REXCVAR_DECLARE(bool, pdz_pt_scan_log_Sun13Dec);
REXCVAR_DECLARE(bool, pdz_native_texture_lock_tables); // native_textures.cpp: OnTextureRewritten
REXCVAR_DECLARE(bool, pdz_fix_water_loop); // game_cvars.cpp: the ripple stack's layers wrap (MarkWaterLoop)
REXCVAR_DECLARE(bool, pdz_game_fixes);
REXCVAR_DECLARE(bool, pdz_fix_short_stacks); // game_cvars.cpp: proven short animated stacks wrap too (ShortStackMask)
REXCVAR_DEFINE_STRING(pdz_fix_short_stacks_extra, "", "Testing",
                      "Test aid for pdz_fix_short_stacks: more stacks to wrap besides the built-in list, as "
                      "'<pixel shader hash, 16 hex>:<slot>:<v|p><register>' items separated by commas (e.g. "
                      "'1991475BAD6C860C:0:v19'): that slot's layers wrap while the named constant's .w (the layer "
                      "coordinate Rare animates) is not exactly 0. Read once a frame.");
REXCVAR_DEFINE_INT32(pdz_stack_layer_log, 0, "Render",
                     "Diagnostic (stacked-texture loops, overnight 1108 A6): every N device frames (0 = off) one "
                     "'pdz_stack_layer:' line per stacked texture drawn in that frame (pixel shader + slot + texture "
                     "address, first draw only): layers, the fetch's clamp_z, the vertex shader and every non-zero .w "
                     "of VS c0..c63 and PS c0..c31 (a row (0, 0, z, w) is marked '*z'), to see which layer coordinates "
                     "Rare animates and whether they leave the stack's range. Works with the null GPU backend and the "
                     "record thread (reads the device constant store, not the upload heap).");
REXCVAR_DEFINE_INT32(pdz_stack_layer_log_from, 0, "Render",
                     "Diagnostic: the first device frame pdz_stack_layer_log may log.");
REXCVAR_DEFINE_INT32(pdz_stack_layer_log_lines, 20000, "Render",
                     "Diagnostic: at most this many pdz_stack_layer lines in a session.");
REXCVAR_DEFINE_INT32(pdz_native_split_tables, 1, "Render",
                     "Native renderer, split screen (stage1/subagents/split.md): the per-frame SRV descriptor tables are "
                     "keyed by the draw's shaders and raw fetch constants, so a draw of player 2's pass found player "
                     "1's table and skipped Textures::Lookup: a texture the pass had resolved into again stayed in the "
                     "render-target state of the resolve (sampled with no barrier after the copy: stale texels) and its "
                     "alias views kept the old copy. 1 = in multi-pass frames (a depth surface resolved again into the "
                     "same texture within the frame; held 120 frames), a resolve into a texture that a table of the "
                     "current pass segment samples starts a new segment whose draws build their tables again. Frames "
                     "with one scene pass are unchanged. 2 = in every frame (single-player too: the bloom chain resolves "
                     "1E0BD000 / 1E095000 / 1E08D000 again between draws that may reuse a table; A/B for the Datacore "
                     "gate). 0 = tables reused for the whole frame (the old behaviour).");
REXCVAR_DEFINE_BOOL(pdz_fix_resolve_table_reuse, true, "Render",
                    "Native renderer fix (on): the game resolves into the same small textures several times a frame "
                    "(bloom blur, glow and luminance chains). A draw after such a resolve must not reuse a texture "
                    "table built before it: the reused table skips the barrier back from the resolve's render-target "
                    "state, and sampling a render target is undefined (NVIDIA usually shows the new picture, AMD and "
                    "the Steam Deck show compressed garbage: pink or blocky squares in the bloom). On = "
                    "pdz_native_split_tables 2 in every frame; off = the old rule (split screen only)");
REXCVAR_DEFINE_BOOL(pdz_debug_unbarriered_magenta, false, "Render",
                    "Debug (off): show on any GPU what AMD shows. A draw that would reuse a texture table while one of "
                    "its textures is still a render target (the hazard pdz_fix_resolve_table_reuse removes; turn the "
                    "fix off to see it) samples bright magenta for that texture instead of the undefined read, and the "
                    "draw is logged ('pdz_native: unbarriered read', each pixel shader and texture once).");
REXCVAR_DEFINE_STRING(pdz_debug_unbarriered_magenta_only, "", "Render",
                      "Debug: with pdz_debug_unbarriered_magenta, only these guest texture addresses (hex, comma "
                      "separated, e.g. 1C4EC000) are shown magenta; empty = all.");
REXCVAR_DEFINE_BOOL(pdz_native_split_geometry, true, "Render",
                    "Native renderer, split screen (stage1/subagents/split.md): in multi-pass frames (see "
                    "pdz_native_split_tables) pdz_native_geometry_hash_once holds for one pass segment instead of the "
                    "whole frame, so a vertex / index range player 1's pass checked is hashed again in player 2's and "
                    "new bytes in the same buffer are drawn, not player 1's copy (one more hash per range and pass). "
                    "Counted in 'pdz_native: split screen (periodic)'. Frames with one scene pass are unchanged.");

namespace pdz::native::drawskip
{
  // (Mon 7 Dec, part 3, testing) pdz_pt_draw_skip_Mon07Dec, parsed once a frame
  struct SkipEntry
  {
    bool caller, fp;
    int kind; // 0 by prefix, 1 fp:rare, 2 fp:traced
    std::string pre;
  };
  static std::vector<SkipEntry> g_list; // (upper-case hex prefix)
  static int32_t g_mode = 1;
  static bool g_listing = false;
  static void NewFrame()
  {
    {
      static int32_t s_list_was = 0, s_arm = 0;
      const int32_t v = REXCVAR_GET(pdz_pt_draw_list_Mon07Dec);
      if (v != s_list_was)
      {
        s_list_was = v;
        s_arm = v;
      }
      g_listing = s_arm > 0;
      s_arm = s_arm > 0 ? s_arm - 1 : 0;
    }
    static std::string s_was = "";
    const std::string now = REXCVAR_GET(pdz_pt_draw_skip_Mon07Dec);
    g_mode = REXCVAR_GET(pdz_pt_draw_skip_mode_Mon07Dec);
    if (now == s_was)
    {
      return;
    }
    s_was = now;
    g_list.clear();
    size_t a = 0;
    while (a <= now.size())
    {
      size_t b = now.find(',', a);
      if (b == std::string::npos)
      {
        b = now.size();
      }
      std::string t;
      for (size_t i = a; i < b; ++i)
      {
        const char c = now[i];
        if (c != ' ')
        {
          t.push_back(char(c >= 'a' && c <= 'z' ? c - 32 : c));
        }
      }
      const bool fp = t.rfind("FP:", 0) == 0;
      t = fp ? t.substr(3) : t;
      if (!t.empty() || fp)
      {
        const bool caller = !fp && t.size() == 9 && t[0] == 'C';
        const int kind = fp && t == "RARE" ? 1 : fp && t == "TRACED" ? 2 : 0;
        g_list.push_back({caller, fp, kind, caller || kind != 0 ? (caller ? t.substr(1) : std::string()) : (t == "*" ? std::string() : t)});
      }
      a = b + 1;
    }
    REXLOG_INFO("pdz_pt_draw_skip: {} entr(ies), mode {}: '{}'", g_list.size(), g_mode, now);
  }
  // 0 = draw; else the mode
  static int32_t Skip(uint64_t ps_hash, uint32_t caller, bool first_person, bool traced)
  {
    if (g_list.empty())
    {
      return 0;
    }
    char h[24], c[12];
    std::snprintf(h, sizeof h, "%016llX", static_cast<unsigned long long>(ps_hash));
    std::snprintf(c, sizeof c, "%08X", caller);
    for (const SkipEntry &e : g_list)
    {
      if (e.fp && !first_person)
      {
        continue;
      }
      if (e.kind != 0)
      {
        if ((e.kind == 2) == traced)
        {
          return g_mode;
        }
        continue;
      }
      if (e.caller ? e.pre == c : std::strncmp(h, e.pre.c_str(), e.pre.size()) == 0)
      {
        return g_mode;
      }
    }
    return 0;
  }
} // namespace pdz::native::drawskip

// (Sat 19 Dec) the owner: "The LIGHT SHAFTS are the only thing spoiling the image." Rare's volumetric light is one pass of its own,
// sub_82603AC0: for every light of the view whose own data has a beam (light +821 set, size +756 above 0) sub_82608510 draws its beam as
// flat added slices: a lamp's cone (3D noise, or the lamp's pattern), or the sun's shafts, which read the sun's shadow map (a depth
// picture, format 22: seen on Rooftops). sub_8260B4F8 / sub_8260BAB0 (the sun, light type 1) end the pass; never seen drawing so far.
// Nothing else is drawn by those three, so the routine that made the draw (the record's caller) says what is a shaft; no list of
// programs or places.
// OFF BY DEFAULT (the owner, Sat 19 Dec 19:37, after seeing it): the picture needs the shafts, and hiding them also removes the dust motes.
// Kept for our own traced volumetrics: it finds exactly the draws those would replace. Every shaft program multiplies its light by a
// 3D noise volume, so there is no separate mote draw in this pass to keep.
REXCVAR_DEFINE_BOOL(pdz_pt_hide_light_shafts_Sat19Dec, false, "Graphics",
                    "Path tracing: Rare's painted light shafts (the flat see-through cones under lamps and the sun's shafts) are not drawn, "
                    "and the dust in them goes too. false (the default) = drawn as Rare did. Rare's own mode always draws them")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_hide_sun_shafts_Sat19Dec, true, "Graphics",
                    "Path tracing, with pdz_pt_hide_light_shafts_Sat19Dec on: the sun's shafts go too (the rays and the sunlit dust haze over "
                    "the whole picture on Rooftops and other sunny levels). false = only the sun's are drawn, the lamps' cones stay hidden")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_pt_shaft_census_Sat19Dec, false, "Debug",
                    "Log only: each see-through program drawn into the scene that is NOT counted as a light shaft, once per level with its "
                    "texture and the routine that draws it, and how often")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
namespace pdz::native::shafts
{
  struct Seen
  {
    uint64_t ps = 0, vs = 0;
    uint32_t caller = 0, tex = 0, blend = 0;
    uint64_t draws = 0;
    uint32_t w = 0, h = 0, fmt = 0, count = 0;
  };
  static std::string g_level;
  static std::vector<Seen> g_shafts, g_others;
  static uint64_t g_frame = 0, g_level_frames = 0, g_hidden = 0, g_drawn = 0, g_said_at = 0;
  static bool IsShaft(uint32_t caller) { return caller >= 0x82608510u && caller < 0x8260C150u; }
  static bool IsSun(uint32_t caller, uint32_t texture_format) { return caller >= 0x8260B4F8u || texture_format == 22u; } // (k_24_8: the sun's shadow map)
  static void Say(const char *why)
  {
    if (g_hidden + g_drawn == 0)
    {
      return;
    }
    REXLOG_INFO("pdz_pt_shafts: {} ({}): {} shaft draws hidden, {} drawn, in {} pictures; {} program / texture pairs", g_level, why, g_hidden, g_drawn,
                g_level_frames, g_shafts.size());
    for (const Seen &e : g_shafts)
    {
      REXLOG_INFO("pdz_pt_shafts:   {}: program {:016X} (points {:016X}), texture {}x{} format {} at {:08X}: {} draws", IsSun(e.caller, e.fmt) ? "sun shaft" : "lamp cone", e.ps, e.vs, e.w, e.h,
                  e.fmt, e.tex, e.draws);
    }
    for (const Seen &e : g_others)
    {
      REXLOG_INFO("pdz_pt_shafts:   left drawn: program {:016X} (points {:016X}), blend {:08X}, texture {}x{} format {} at {:08X}, {} points, from {:08X}: {} draws",
                  e.ps, e.vs, e.blend, e.w, e.h, e.fmt, e.tex, e.count, e.caller, e.draws);
    }
  }
  static void NewPicture(const uint8_t *base, uint64_t frame)
  {
    if (frame == g_frame)
    {
      return;
    }
    g_frame = frame;
    ++g_level_frames;
    if (frame % 64 == 0)
    {
      const std::string now = pdz::pace::SpLevelName(base);
      if (now != g_level)
      {
        Say("left");
        g_level = now;
        g_shafts.clear();
        g_others.clear();
        g_level_frames = g_hidden = g_drawn = 0;
        g_said_at = 0;
      }
    }
    // (each turn of the switch, either way, says where it stands)
    const int now_hides = !REXCVAR_GET(pdz_pt_hide_light_shafts_Sat19Dec) || !pt::FullOn() ? 0 : REXCVAR_GET(pdz_pt_hide_sun_shafts_Sat19Dec) ? 1 : 2;
    const int census = REXCVAR_GET(pdz_pt_shaft_census_Sat19Dec) ? 1 : 0;
    static int s_hides = -1, s_census = 0;
    if (s_hides != now_hides)
    {
      REXLOG_INFO("pdz_pt_shafts: Rare's light shafts are {} now (path tracing {}, pdz_pt_hide_light_shafts_Sat19Dec {})", now_hides == 1 ? "HIDDEN" : now_hides == 2 ? "HIDDEN, the sun's drawn," : "drawn",
                  pt::FullOn() ? "on" : "off", REXCVAR_GET(pdz_pt_hide_light_shafts_Sat19Dec));
      s_hides = now_hides;
    }
    if (s_census && !census)
    {
      Say("census switched off");
    }
    s_census = census;
    if (g_hidden + g_drawn != 0 && g_level_frames >= g_said_at)
    {
      g_said_at = g_level_frames < 1200 ? 1200 : g_level_frames * 4; // (a few lines a level, not one a minute)
      Say("so far");
    }
  }
  static void Note(std::vector<Seen> &into, uint64_t ps, uint64_t vs, uint32_t caller, uint32_t blend, uint32_t count, const FetchDecoded &f)
  {
    for (Seen &e : into)
    {
      if (e.ps == ps && e.vs == vs && e.tex == f.base_address && e.blend == blend)
      {
        ++e.draws;
        return;
      }
    }
    if (into.size() < 160)
    {
      into.push_back({ps, vs, caller, f.base_address, blend, 1, f.width, f.height, uint32_t(f.format), count});
    }
  }
  // true = one of Rare's light shafts, and it is to be left out
  static bool Hide(const shadow::DrawRecord &r, uint64_t ps, uint64_t vs)
  {
    if (!IsShaft(r.caller))
    {
      return false;
    }
    const FetchDecoded f = DecodeFetch(r.fetch_be);
    const bool hide = REXCVAR_GET(pdz_pt_hide_light_shafts_Sat19Dec) && pt::FullOn() &&
                      (REXCVAR_GET(pdz_pt_hide_sun_shafts_Sat19Dec) || !IsSun(r.caller, uint32_t(f.format)));
    Note(g_shafts, ps, vs, r.caller, 0, 0, f);
    ++(hide ? g_hidden : g_drawn);
    return hide;
  }
} // namespace pdz::native::shafts

namespace pdz::native
{
  namespace reg = rex::graphics::reg;
  namespace xenos = rex::graphics::xenos;

  // Sun 22 Nov night (audit): native_textures.cpp, the guarded probe of a guest range's first and last byte.
  bool GuardedRangeTouch(const uint8_t *p, uint32_t bytes);

  bool VolumeViewFor(const FetchDecoded &fetch)
  {
    constexpr uint32_t kFormatDXN = 49; // xenos::TextureFormat::k_DXN
    if (REXCVAR_GET(pdz_native_volume_view))
    {
      return true;
    }
    if (fetch.stacked ? REXCVAR_GET(pdz_native_volume_view_stacked) : REXCVAR_GET(pdz_native_volume_view_2d))
    {
      return true;
    }
    return (fetch.format & 63) == kFormatDXN && REXCVAR_GET(pdz_native_volume_view_dxn);
  }

  namespace
  {
    // (Sun 6 Dec) the main view's height: the whole target, or with letterbox tracing on (pdz_pt_letterbox_Sun06Dec) a
    // cutscene's picture between its bars (the width stays the whole: an inset is narrower). Rare's pieces of a cutscene
    // (its characters, props) were left out of the traced scene by the whole-height test.
    // (Sat 19 Dec night, item C: pdz_pt_small_view_Sat19Dec) Rare shrinks its ONE view into a frame (the zip wire): that view is
    // the main one, whatever its size. The last frame whose first light pass was such a view
    uint64_t g_small_view_frame = ~0ull;
    bool SmallView()
    {
      const NativeDevice *d = NativeDevice::Existing();
      return g_small_view_frame != ~0ull && d && d->frame_index() - g_small_view_frame <= 1;
    }
    bool MainViewWidth(float width, uint32_t whole)
    {
      return std::fabs(width - float(whole)) < 2.0f || (SmallView() && width > 0.2f * float(whole) && width < float(whole));
    }
    bool MainViewHeight(float height, uint32_t whole)
    {
      if (SmallView() && height > 0.2f * float(whole) && height < float(whole))
      {
        return true;
      }
      return std::fabs(height - float(whole)) < 2.0f || (height < float(whole) && height > 0.6f * float(whole) && pt::LetterboxOn()); // (not a half of a split screen)
    }
    // 32 dwords = registers 0x4908..0x4927 = g_LoopConstants[i >> 2][i & 3]: loop index i = device +10144 + 4i, VS
    // i0..i15 = index 0..15 (+10144), PS i0..i15 = index 16..31 (+10208); the shaders' loop_id is that absolute
    // index (fork loopConst(16u) in 183 pixel shaders). Settled 2026-10-26 (shadow_assert.md 1.3): the flush emits
    // 0x4900..0x4927 as one run from +10112, SetVertexShaderConstantI / SetPixelShaderConstantI (sub_826E3788 /
    // sub_826E37D8) write +10144 + 4n / +10208 + 4n, and the Datacore shadow assert (logs 045 / 053) found every
    // emitted 0x4908+i equal to device+10144+4i (4,342,624 dwords, 134,665 non-zero).
    constexpr uint32_t kDevLoopConstants = shadow::dev::kLoopConstants;
    constexpr uint32_t kFloatCbBytes = 4096;      // float4 c[256]
    constexpr uint32_t kPsFloatCount = 224;       // PS c0..c223 = hardware 256..479

    constexpr uint32_t kGeometryChunkBytes = 32u << 20;
    constexpr uint32_t kGeometryMaxChunks = 8;    // 256 MB of static geometry at most
    constexpr uint32_t kGeometryKeepChunks = 2;   // pdz_native_geometry_shrink never goes below this many
    constexpr uint64_t kGeometryIdleFrames = 7200; // ... and releases chunks unused this long (2 min at 60 Hz)
    constexpr uint64_t kGeometryMaintainFrames = 600;
    constexpr uint32_t kFramesInFlight = 3;
    // pdz_native_sampler_evict (EvictSamplerTables): pass 1 frees tables unused this long; if it freed fewer descriptors
    // than kSamplerEvictTarget, pass 2 frees every table unused for kSamplerMinAge frames (BeginFrame of frame F waited
    // for frame F - 3, so a table last bound in frame F - 4 or earlier is read by no frame in flight).
    constexpr uint64_t kSamplerIdleFrames = 600;
    constexpr uint64_t kSamplerMinAge = kFramesInFlight + 1;
    constexpr uint32_t kSamplerEvictTarget = 256;
    constexpr uint32_t kMaxDrawVertices = 1u << 22; // sanity bound on a single draw's vertex range

    DrawStats g_stats;

    // -----------------------------------------------------------------------
    // Byte swapping as the Xenos vertex fetch does it: the fetch constant's endian field is applied to the
    // 32-bit words of the stream, then the format is unpacked from the little-endian dword (x in the low bits
    // for 16_16, 8_8_8_8, 2_10_10_10 ... exactly the DXGI layout the fork's input layout reads). So the swap
    // does not depend on the element formats, only on the stream's endian (PIPELINE_NOTES.md "vertex upload").
    // -----------------------------------------------------------------------
    inline uint32_t Load32Unaligned(const uint8_t *p)
    {
      uint32_t v;
      std::memcpy(&v, p, 4);
      return v;
    }
    inline void Store32Unaligned(uint8_t *p, uint32_t v) { std::memcpy(p, &v, 4); }

    void SwapCopy(uint8_t *dst, const uint8_t *src, uint32_t bytes, uint32_t endian)
    {
      const uint32_t words = bytes / 4;
      switch (xenos::Endian(endian & 3))
      {
      case xenos::Endian::k8in32:
        for (uint32_t i = 0; i < words; ++i)
        {
          Store32Unaligned(dst + 4 * i, __builtin_bswap32(Load32Unaligned(src + 4 * i)));
        }
        break;
      case xenos::Endian::k8in16:
        for (uint32_t i = 0; i < words; ++i)
        {
          const uint32_t v = Load32Unaligned(src + 4 * i);
          Store32Unaligned(dst + 4 * i, ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu));
        }
        break;
      case xenos::Endian::k16in32:
        for (uint32_t i = 0; i < words; ++i)
        {
          const uint32_t v = Load32Unaligned(src + 4 * i);
          Store32Unaligned(dst + 4 * i, (v << 16) | (v >> 16));
        }
        break;
      default:
        std::memcpy(dst, src, words * 4);
        break;
      }
      if (bytes & 3)
      {
        std::memcpy(dst + words * 4, src + words * 4, bytes & 3);
      }
    }

    // Big-endian float4 constants -> host dwords.
    void SwapConstants(uint8_t *dst, const uint8_t *src, uint32_t bytes) { SwapCopy(dst, src, bytes, 2); }

    // Content fingerprint of a guest range for the geometry cache: whole range up to 64 KB, else the head,
    // the tail and a 256-byte sample every 64 KB (cheap on multi-MB static buffers; a dynamic buffer rewritten
    // in place between frames with the same sampled bytes would be missed - see PIPELINE_NOTES.md).
    uint64_t SampleHash(const uint8_t *p, uint32_t bytes)
    {
      if (bytes <= 65536)
      {
        return XXH3_64bits(p, bytes);
      }
      XXH3_state_t st; // complete type with XXH_INLINE_ALL (rex/hash.h): no heap allocation
      XXH3_64bits_reset(&st);
      XXH3_64bits_update(&st, &bytes, sizeof(bytes));
      XXH3_64bits_update(&st, p, 4096);
      XXH3_64bits_update(&st, p + bytes - 4096, 4096);
      for (uint32_t off = 65536; off + 256 <= bytes; off += 65536)
      {
        XXH3_64bits_update(&st, p + off, 256);
      }
      return XXH3_64bits_digest(&st);
    }

    // -----------------------------------------------------------------------
    // Per-draw CPU cost (PDZRenderResearch native\stage1\subagents\perfopt.md). The cvars are defined here, inside
    // the namespace, to keep this change in one block. pdz_native_draw_timing splits IssueDraw into stages with
    // rdtsc (off by default; about ten rdtsc reads per draw when on). The geometry hash counters are always kept.
    // -----------------------------------------------------------------------
    REXCVAR_DEFINE_BOOL(pdz_native_geometry_hash_once, true, "Render",
                        "Native renderer: hash a cached vertex / index range at most once per frame; later draws of "
                        "the same range in the same frame reuse that check (REVIEW.md 12). Off = hash on every draw.");
    REXCVAR_DEFINE_BOOL(pdz_native_debug_geometry_verify, false, "Render",
                        "Native renderer diagnostic for pdz_native_geometry_hash_once: hash every draw's ranges anyway "
                        "and count the ranges whose content changed after their first check in the frame (those draws "
                        "then take the fresh copy, exactly as with the switch off). Logged in 'pdz_native: draw cpu'.");
    REXCVAR_DEFINE_BOOL(pdz_native_geometry_page_hash, false, "Render",
                        "Native renderer (overnight 30-31 Oct, experiment, off: no gain measured): a vertex / index range "
                        "is fingerprinted from per-page hashes kept for the frame, so draws whose ranges share pages hash "
                        "each page once. Outpost: 30 MB of ranges per frame cover 21 MB of pages, and the hash time was "
                        "the same (3.48 vs 3.50 ms). Off = every range hashed in full, as before");
    REXCVAR_DEFINE_BOOL(pdz_native_geometry_watch, true, "Render",
                        "Native renderer (overnight 30-31 Oct): a cached vertex / index range that stayed the same for "
                        "8 checks gets a write watch on its guest pages (the SDK's Xenia memory watches: a write by the "
                        "game, a file read, a protect / free all invalidate it); while nothing wrote it, its copy is used "
                        "without hashing guest memory again. A written range is hashed as before. Off = every range "
                        "hashed every frame");
    REXCVAR_DEFINE_BOOL(pdz_native_geometry_watch_verify, false, "Render",
                        "Test aid for pdz_native_geometry_watch: every range used without a hash is hashed anyway and "
                        "compared; mismatches are counted in the draw state line and the first 8 logged (expected 0)");
    REXCVAR_DEFINE_BOOL(pdz_native_draw_timing, false, "Render",
                        "Native renderer: CPU time of each draw stage (rdtsc), logged every pdz_native_log_frames "
                        "frames as 'pdz_native: draw cpu (periodic)'.");

    enum DrawStage : uint32_t
    {
      kStageShaders,   // IssueDraw entry (device, frame start, PSO cache ready) + the shader lookups
      kStageTargets,   // passdump check + BindTargets (Surfaces::GetBound lookups, transitions, OMSetRenderTargets)
      kStageDecode,    // DecodeRenderState + ResolveIndexReset (stage 2 M5 drawcost: split from pipeline)
      kStagePipeline,  // PipelineCache::Lookup (key build, XXH3, map) + DrawTopology
      kStageViewport,  // ComputeHostViewport + scissor clamp
      kStageGeometry,  // index + vertex uploads (the geometry hash time is also reported on its own)
      kStageCbFloat,   // float constant buffers (reuse check, swap copies; drawcost: split from constants)
      kStageConstants, // bool / loop and system constants
      kStageTables,    // the SRV descriptor table (with its texture lookups)
      kStageSamplers,  // the sampler descriptor tables + the 7e3 ROV table (drawcost: split from tables)
      kStageRecord,    // the D3D12 calls up to the draw
      kStageTail,      // stats, passdump, loop diagnostic, frame trace
      kStageSkipped,   // the rest of a draw that returned early (skipped)
      kStageCount
    };
    const char *const kStageNames[kStageCount] = {"shaders", "targets",   "decode", "pipeline", "viewport",
                                                  "geometry", "cbfloat",  "constants", "tables", "samplers",
                                                  "record",  "tail",      "skipped"};

    struct DrawPerf
    {
      uint64_t hash_calls = 0;     // SampleHash calls in UploadRange
      uint64_t hash_bytes = 0;     // bytes they read
      uint64_t hash_skips = 0;     // UploadRange calls answered by an earlier check of the same frame
      uint64_t verify_changes = 0; // pdz_native_debug_geometry_verify: ranges changed after that check
      bool on = false;             // pdz_native_draw_timing: the current draw is timed
      bool phases = false;         // pdz_frame_timing_phases 2: the current draw's stages go to the frame timing
      uint64_t last = 0;           // rdtsc at the end of the previous stage
      uint64_t draws = 0;          // timed IssueDraw calls
      uint64_t cycles[kStageCount] = {};
      uint64_t hash_cycles = 0;
      uint64_t union_bytes = 0;    // overnight 30-31 Oct diagnostic: distinct 4 KB pages those reads touched per frame
    };
    DrawPerf g_perf;

    // pdz_frame_timing_phases 2: each stage's phase, and the phase the draw continues as after it (the next stage;
    // the draw itself after the tail or an early return).
    constexpr pdz::timing::Phase kStagePhase[kStageCount] = {
        pdz::timing::Phase::kDrawShaders,  pdz::timing::Phase::kDrawTargets,   pdz::timing::Phase::kDrawDecode,
        pdz::timing::Phase::kDrawPipeline, pdz::timing::Phase::kDrawViewport,  pdz::timing::Phase::kDrawGeometry,
        pdz::timing::Phase::kDrawCbFloat,  pdz::timing::Phase::kDrawConstants, pdz::timing::Phase::kDrawTables,
        pdz::timing::Phase::kDrawSamplers, pdz::timing::Phase::kDrawRecord,    pdz::timing::Phase::kDrawTail,
        pdz::timing::Phase::kDrawSkipped};
    constexpr pdz::timing::Phase kStageNextPhase[kStageCount] = {
        pdz::timing::Phase::kDrawTargets,   pdz::timing::Phase::kDrawDecode,    pdz::timing::Phase::kDrawPipeline,
        pdz::timing::Phase::kDrawViewport,  pdz::timing::Phase::kDrawGeometry,  pdz::timing::Phase::kDrawCbFloat,
        pdz::timing::Phase::kDrawConstants, pdz::timing::Phase::kDrawTables,    pdz::timing::Phase::kDrawSamplers,
        pdz::timing::Phase::kDrawRecord,    pdz::timing::Phase::kDrawTail,      pdz::timing::Phase::kDraw,
        pdz::timing::Phase::kDraw};

    // Ends the current stage of a timed draw.
    inline void Lap(DrawStage stage)
    {
      if (g_perf.on)
      {
        const uint64_t now = __rdtsc();
        g_perf.cycles[stage] += now - g_perf.last;
        g_perf.last = now;
      }
      if (g_perf.phases)
      {
        pdz::timing::Lap(kStagePhase[stage], kStageNextPhase[stage]);
      }
    }

    // pdz_native_geometry_page_hash (overnight 30-31 Oct, log 319's Outpost: the geometry hash was 3.7 of the record
    // thread's 11.3 ms): a range up to 64 KB is fingerprinted as its partial head bytes, the hash of every whole 4 KB page
    // it covers and its partial tail bytes, and each page's hash is kept for the current check window (the frame, or one
    // pass segment in split screen: g_split.geometry_stamp, the window pdz_native_geometry_hash_once already trusts a
    // range for). Ranges of the same window that share pages (the many draws of one big vertex buffer) then read each
    // page once. Only bytes inside the range are read, as before; a fingerprint of other bytes never results.
    struct PageMemoEntry
    {
      uintptr_t page = 0;
      uint64_t stamp = ~0ull;
      uint64_t hash = 0;
    };
    PageMemoEntry g_page_memo[1u << 16];

    uint64_t PageHash(uintptr_t page, uint64_t stamp)
    {
      PageMemoEntry &e = g_page_memo[uint32_t((uint64_t(page) * 0x9E3779B97F4A7C15ull) >> 48)];
      if (e.page != page || e.stamp != stamp)
      {
        e.page = page;
        e.stamp = stamp;
        e.hash = XXH3_64bits(reinterpret_cast<const void *>(page << 12), 4096);
      }
      return e.hash;
    }

    uint64_t PagedHash(const uint8_t *p, uint32_t bytes, uint64_t stamp)
    {
      const uintptr_t a = reinterpret_cast<uintptr_t>(p), e = a + bytes;
      const uintptr_t first_full = (a + 4095) & ~uintptr_t(4095), last_full = e & ~uintptr_t(4095);
      if (first_full >= last_full)
      {
        return XXH3_64bits(p, bytes); // no whole page: as before
      }
      XXH3_state_t st;
      XXH3_64bits_reset(&st);
      XXH3_64bits_update(&st, &bytes, sizeof(bytes));
      XXH3_64bits_update(&st, p, size_t(first_full - a));
      for (uintptr_t page = first_full >> 12; page < (last_full >> 12); ++page)
      {
        const uint64_t h = PageHash(page, stamp);
        XXH3_64bits_update(&st, &h, sizeof(h));
      }
      XXH3_64bits_update(&st, reinterpret_cast<const void *>(last_full), size_t(e - last_full));
      return XXH3_64bits_digest(&st);
    }

    uint64_t RangeHash(const uint8_t *p, uint32_t bytes, uint64_t stamp)
    {
      return bytes <= 65536 && bytes >= 4096 && REXCVAR_GET(pdz_native_geometry_page_hash) ? PagedHash(p, bytes, stamp)
                                                                                            : SampleHash(p, bytes);
    }

    // SampleHash plus its counters (bytes read: the whole range up to 64 KB, else the length, head, tail, samples).
    uint64_t CountedSampleHash(const uint8_t *p, uint32_t bytes, uint64_t stamp)
    {
      ++g_perf.hash_calls;
      g_perf.hash_bytes += bytes <= 65536 ? bytes
                                          : 8196u + (bytes >= 65536u + 256u ? ((bytes - 65536u - 256u) / 65536u + 1u) * 256u : 0u);
      const pdz::timing::PhaseScope phase(pdz::timing::Phase::kGeometryHash, 2); // pdz_frame_timing_phases 2
      if (g_perf.on && bytes <= 65536)
      {
        // How much the frame's ranges overlap: the distinct pages of the fully hashed ranges (diagnostic only).
        static std::unordered_set<uintptr_t> pages;
        static uint64_t pages_frame = ~0ull;
        if (pages_frame != stamp)
        {
          pages_frame = stamp;
          pages.clear();
        }
        const uintptr_t first = reinterpret_cast<uintptr_t>(p) >> 12, last = (reinterpret_cast<uintptr_t>(p) + bytes - 1) >> 12;
        for (uintptr_t page = first; bytes && page <= last; ++page)
        {
          if (pages.insert(page).second)
          {
            g_perf.union_bytes += 4096;
          }
        }
      }
      if (!g_perf.on)
      {
        return RangeHash(p, bytes, stamp);
      }
      const uint64_t t0 = __rdtsc();
      const uint64_t h = RangeHash(p, bytes, stamp);
      g_perf.hash_cycles += __rdtsc() - t0;
      return h;
    }

    // 'pdz_native: draw cpu (periodic)': the window since the previous line (pdz_native_log_frames frames): ms per
    // frame and, in brackets, ns per timed draw for each stage. The rdtsc rate is measured against steady_clock over
    // the window. Printed only with pdz_native_draw_timing or pdz_native_debug_geometry_verify.
    void LogDrawPerf(uint64_t frame)
    {
      const bool timing = REXCVAR_GET(pdz_native_draw_timing);
      if (!timing && !REXCVAR_GET(pdz_native_debug_geometry_verify))
      {
        return;
      }
      static DrawPerf prev;
      static uint64_t prev_frame = 0, prev_tsc = 0;
      static std::chrono::steady_clock::time_point prev_time;
      const uint64_t tsc = __rdtsc();
      const auto now = std::chrono::steady_clock::now();
      if (prev_tsc != 0 && frame > prev_frame)
      {
        const double seconds = std::chrono::duration<double>(now - prev_time).count();
        const double tsc_per_ms = seconds > 0.0 ? double(tsc - prev_tsc) / (seconds * 1000.0) : 0.0;
        const double frames = double(frame - prev_frame);
        const uint64_t draws = g_perf.draws - prev.draws;
        const auto ms_per_frame = [&](uint64_t c) { return tsc_per_ms > 0.0 ? double(c) / tsc_per_ms / frames : 0.0; };
        const auto ns_per_draw = [&](uint64_t c) {
          return tsc_per_ms > 0.0 && draws ? double(c) / tsc_per_ms * 1.0e6 / double(draws) : 0.0;
        };
        std::string stages;
        uint64_t total = 0;
        for (uint32_t i = 0; i < kStageCount; ++i)
        {
          const uint64_t c = g_perf.cycles[i] - prev.cycles[i];
          total += c;
          stages += fmt::format(" {} {:.3f} ({:.0f})", kStageNames[i], ms_per_frame(c), ns_per_draw(c));
        }
        const uint64_t hash_c = g_perf.hash_cycles - prev.hash_cycles;
        PDZ_LOG_DEFERRED("pdz_native: draw cpu (periodic): frames {}-{} | timed draws {} ({:.0f}/frame) | ms per frame (ns per "
                    "draw):{} | total {:.3f} ({:.0f}) | geometry hash {:.3f} ({:.0f}): {:.0f} calls {:.0f} KB per frame, "
                    "{:.0f} checks skipped per frame (hash once {}), in-frame changes {} (verify {}) | distinct pages of the "
                    "fully hashed ranges {:.0f} KB per frame | rdtsc {:.0f} MHz",
                    prev_frame, frame, draws, double(draws) / frames, stages, ms_per_frame(total), ns_per_draw(total),
                    ms_per_frame(hash_c), ns_per_draw(hash_c), double(g_perf.hash_calls - prev.hash_calls) / frames,
                    double(g_perf.hash_bytes - prev.hash_bytes) / 1024.0 / frames,
                    double(g_perf.hash_skips - prev.hash_skips) / frames, REXCVAR_GET(pdz_native_geometry_hash_once),
                    g_perf.verify_changes - prev.verify_changes, REXCVAR_GET(pdz_native_debug_geometry_verify),
                    double(g_perf.union_bytes - prev.union_bytes) / 1024.0 / frames, tsc_per_ms / 1000.0);
      }
      prev = g_perf;
      prev_frame = frame;
      prev_tsc = tsc;
      prev_time = now;
    }

    // -----------------------------------------------------------------------
    // Split screen (native_draw.h OnResolveInto; stage1/subagents/split.md). Each player's view is a whole scene pass
    // (shadow cascades, G-buffer, light, HDR, bloom) that resolves into the same textures again, with its own camera
    // constants. Per-frame caches that assumed one pass:
    // - the SRV tables (FrameTable srv_tables, keyed by shaders + fetch constants): a draw of the second pass found the
    //   first pass's table and skipped Textures::Lookup, so the transition back from the resolve's render-target state
    //   and the alias view refresh never happened (pdz_native_split_tables: the key is salted with the table epoch);
    // - pdz_native_geometry_hash_once: a range checked in the first pass was not hashed again in the second
    //   (pdz_native_split_geometry: the check stamp is per pass segment).
    // A pass segment ends at a resolve into a mirror that a descriptor table of the segment samples (HostTexture::
    // table_segment == segment): nothing built before it may be reused after it. A new frame starts a new one too.
    // -----------------------------------------------------------------------
    constexpr uint64_t kSplitHoldFrames = 120; // a multi-pass frame keeps split screen on this long (menus, pauses)

    struct SplitState
    {
      uint64_t segment = 1;        // current pass segment (never 0: HostTexture::table_segment starts at 0)
      uint64_t table_epoch = 1;    // salt of the SRV table keys (the segment that started the table epoch)
      uint64_t geometry_stamp = 1; // pdz_native_geometry_hash_once window (the segment that started it)
      // Scene passes of the device frame `frame`: the most depth resolves into one mirror (OnResolveInto).
      uint64_t frame = ~0ull;
      uint32_t scene_passes = 1;
      bool multi_seen = false;     // a multi-pass frame was seen (last_multi_frame valid)
      uint64_t last_multi_frame = 0;
      bool announced = false;      // the "split screen" line was logged and the "over" line not yet
      uint32_t announce_logged = 0;
      // Counters for 'pdz_native: split screen (periodic)' (never reset).
      uint64_t multi_frames = 0;     // frames with 2+ scene passes
      uint64_t boundaries = 0;       // segments started by a resolve (or by a detection)
      uint64_t table_epochs = 0;     // ... that started a table epoch (pdz_native_split_tables)
      uint64_t geometry_windows = 0; // ... that started a geometry check window (pdz_native_split_geometry)
      uint32_t max_passes_window = 0;
    };
    SplitState g_split;

    bool SplitActiveAt(uint64_t frame)
    {
      return g_split.multi_seen && frame <= g_split.last_multi_frame + kSplitHoldFrames;
    }

    // Whether a resolve into a sampled mirror ends the pass segment in `frame` (some per-pass cache acts).
    // pdz_native_split_tables, raised to 2 by pdz_fix_resolve_table_reuse (0 = explicitly off stays off).
    int32_t TablesMode()
    {
      const int32_t tables = REXCVAR_GET(pdz_native_split_tables);
      return tables != 0 && REXCVAR_GET(pdz_fix_resolve_table_reuse) ? std::max(tables, 2) : tables;
    }

    bool SegmentsActive(uint64_t frame)
    {
      const int32_t tables = TablesMode();
      if (tables >= 2)
      {
        return true;
      }
      return SplitActiveAt(frame) && (tables == 1 || REXCVAR_GET(pdz_native_split_geometry));
    }

    void StartSegment(uint64_t frame)
    {
      ++g_split.segment;
      ++g_split.boundaries;
      const int32_t tables = TablesMode();
      const bool split = SplitActiveAt(frame);
      if (tables >= 2 || (tables == 1 && split))
      {
        g_split.table_epoch = g_split.segment;
        ++g_split.table_epochs;
      }
      if (split && REXCVAR_GET(pdz_native_split_geometry))
      {
        g_split.geometry_stamp = g_split.segment;
        ++g_split.geometry_windows;
      }
    }

    // A texture an SRV table of the current segment binds (BindSrvTable, table built): a later resolve into it ends the
    // segment. An alias view stamps its source mirror, the texture resolves write.
    inline void StampTable(HostTexture &t)
    {
      t.table_segment = g_split.segment;
      if (t.view_source)
      {
        t.view_source->table_segment = g_split.segment;
      }
    }

    // -----------------------------------------------------------------------
    // Geometry cache: persistent upload-heap chunks, linear suballocation, whole-chunk recycling once every
    // frame that used it has retired.
    // -----------------------------------------------------------------------
    struct GeometryEntry
    {
      D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
      uint32_t chunk = 0;
      uint32_t bytes = 0;
      uint64_t content_hash = 0;
      uint64_t last_frame = 0;
      uint32_t min_index = 0; // index buffers: the swapped indices' range
      uint32_t max_index = 0;
      // Check window whose draw last hashed this range (pdz_native_geometry_hash_once): SplitState::geometry_stamp, one
      // per frame, one per pass segment in split screen (pdz_native_split_geometry).
      uint64_t checked_stamp = ~uint64_t(0);
      // pdz_native_geometry_watch: armed = the range's pages are write-watched and nothing has written them since
      // (their generation sum is still armed_gen); stable = consecutive checks that found the same bytes.
      bool armed = false;
      uint8_t invalidations = 0;
      uint16_t stable = 0;
      uint64_t armed_gen = 0;
    };

    class GeometryCache
    {
    public:
      // `frame` stamps the entry and its chunk (recycling), `stamp` the check window (FindChecked).
      GeometryEntry *Find(uint64_t key, uint64_t content_hash, uint64_t frame, uint64_t stamp, uint32_t &chunk_touched)
      {
        GeometryEntry *found = Lookup(key);
        if (!found)
        {
          return nullptr;
        }
        GeometryEntry &e = *found;
        if (e.content_hash != content_hash)
        {
          // Stale copy: the space stays allocated until the chunk is recycled; a new copy is made. Drawn earlier in this
          // frame with other bytes: rewritten between two passes (split screen) or two draws (hash once off / verify).
          in_frame_changes_ += e.last_frame == frame ? 1 : 0;
          Forget(key);
          entries_.erase(key);
          return nullptr;
        }
        e.last_frame = frame;
        e.checked_stamp = stamp;
        chunks_[e.chunk].last_frame = frame;
        chunk_touched = e.chunk;
        return &e;
      }

      // pdz_native_geometry_watch: the entry for `key` (any content), and a hit's bookkeeping without a hash.
      GeometryEntry *FindKey(uint64_t key) { return Lookup(key); }
      void Touch(GeometryEntry &e, uint64_t frame, uint64_t stamp)
      {
        e.last_frame = frame;
        e.checked_stamp = stamp;
        chunks_[e.chunk].last_frame = frame;
      }

      // The entry for `key` if a draw of check window `stamp` already hashed it (Find matched or Insert copied it): its
      // last_frame and its chunk's are this frame already (a window never spans frames), so nothing else changes.
      GeometryEntry *FindChecked(uint64_t key, uint64_t stamp)
      {
        GeometryEntry *e = Lookup(key);
        return e && e->checked_stamp == stamp ? e : nullptr;
      }

      // pdz_native_geometry_front verify: lookups compared with the map / lookups whose answers differed.
      uint64_t front_checked() const { return front_checked_; }
      uint64_t front_differ() const { return front_differ_; }

      // Ranges found with other bytes than their copy made earlier in the same frame (Find).
      uint64_t in_frame_changes() const { return in_frame_changes_; }

      // Allocates `bytes` for `key`; returns the CPU pointer to fill, or nullptr when every chunk is still in
      // flight (the caller falls back to the frame upload).
      uint8_t *Insert(uint64_t key, uint32_t bytes, uint64_t content_hash, uint64_t frame, uint64_t stamp,
                      GeometryEntry **out)
      {
        if (bytes > kGeometryChunkBytes)
        {
          return nullptr;
        }
        const uint32_t aligned = (bytes + 15) & ~15u;
        int chunk = -1;
        for (size_t i = 0; i < chunks_.size(); ++i)
        {
          // A released slot (pdz_native_geometry_shrink) has size 0 and never fits.
          if (chunks_[i].used + aligned <= chunks_[i].size)
          {
            chunk = int(i);
            break;
          }
        }
        if (chunk < 0 && chunk_count() < kGeometryMaxChunks)
        {
          chunk = AddChunk();
        }
        if (chunk < 0)
        {
          chunk = Recycle(frame);
        }
        if (chunk < 0)
        {
          return nullptr;
        }
        Chunk &c = chunks_[size_t(chunk)];
        GeometryEntry e;
        e.gpu = c.gpu + c.used;
        e.chunk = uint32_t(chunk);
        e.bytes = bytes;
        e.content_hash = content_hash;
        e.last_frame = frame;
        e.checked_stamp = stamp;
        uint8_t *cpu = c.cpu + c.used;
        c.used += aligned;
        c.last_frame = frame;
        auto res = entries_.insert_or_assign(key, e);
        *out = &res.first->second;
        return cpu;
      }

      size_t entry_count() const { return entries_.size(); }
      // Live chunks (a slot released by pdz_native_geometry_shrink stays in the vector, empty, and is reused first).
      size_t chunk_count() const
      {
        size_t live = 0;
        for (const Chunk &c : chunks_)
        {
          live += c.resource ? 1 : 0;
        }
        return live;
      }
      uint64_t chunk_bytes() const
      {
        uint64_t total = 0;
        for (const Chunk &c : chunks_)
        {
          total += c.size;
        }
        return total;
      }
      uint64_t used_bytes() const
      {
        uint64_t total = 0;
        for (const Chunk &c : chunks_)
        {
          total += c.used;
        }
        return total;
      }
      uint32_t recycles() const { return recycles_; }
      uint64_t released() const { return released_; }

      // pdz_native_geometry_shrink, from NewFrame (no draw is in progress, so no GeometryEntry pointer is held): every
      // kGeometryMaintainFrames, releases the least recently used chunks no draw used for kGeometryIdleFrames while more
      // than kGeometryKeepChunks are live. Their entries go first, so no cached range points into a released chunk; the
      // chunk was not read by any frame in flight for thousands of frames, and the resource still goes through
      // ReleaseLater.
      void Maintain(uint64_t frame)
      {
        if (frame - last_maintenance_ < kGeometryMaintainFrames || !REXCVAR_GET(pdz_native_geometry_shrink))
        {
          return;
        }
        last_maintenance_ = frame;
        NativeDevice *dev = NativeDevice::Existing();
        if (!dev)
        {
          return;
        }
        size_t live = chunk_count();
        uint32_t released = 0;
        size_t entries_before = entries_.size();
        while (live > kGeometryKeepChunks)
        {
          int oldest = -1;
          for (size_t i = 0; i < chunks_.size(); ++i)
          {
            const Chunk &c = chunks_[i];
            if (c.resource && c.last_frame + kGeometryIdleFrames <= frame &&
                (oldest < 0 || c.last_frame < chunks_[size_t(oldest)].last_frame))
            {
              oldest = int(i);
            }
          }
          if (oldest < 0)
          {
            break;
          }
          DropEntries(uint32_t(oldest));
          Chunk &c = chunks_[size_t(oldest)];
          c.resource->Unmap(0, nullptr);
          dev->ReleaseLater(c.resource);
          if (c.vram)
          {
            dev->ReleaseLater(c.vram);
          }
          c = Chunk(); // an empty slot: never fits, reused by the next AddChunk
          --live;
          ++released;
        }
        if (released)
        {
          released_ += released;
          if (released_logged_ < 16)
          {
            ++released_logged_;
            REXLOG_INFO("pdz_native: geometry cache released {} chunk(s) of 32 MB unused for {}+ frames ({} cached ranges "
                        "dropped; {} chunks live, {} released in total; pdz_native_geometry_shrink)",
                        released, kGeometryIdleFrames, entries_before - entries_.size(), live, released_);
          }
        }
      }

      // pdz_native_geometry_vram: the address a draw binds for a cached range: its copy in video memory once the copy
      // command of an earlier NewFrame covers it, else the CPU-writable copy (as before the switch existed).
      D3D12_GPU_VIRTUAL_ADDRESS Gpu(const GeometryEntry &e)
      {
        const Chunk &c = chunks_[e.chunk];
        const uint64_t offset = e.gpu - c.gpu;
        if (c.vram && offset + e.bytes <= c.copied)
        {
          ++vram_binds_;
          return c.vram_gpu + offset;
        }
        ++upload_binds_;
        return e.gpu;
      }

      // pdz_native_geometry_vram, from NewFrame (the frame's list is open, none of its draws is recorded yet): what
      // was cached since the last call is copied to the chunks' video memory twins. The bytes were written when they
      // were cached (earlier than this command can run), and the copy sits in the command stream before every draw
      // that binds the twin's addresses.
      void SyncVram(RecList *list)
      {
        if (!list)
        {
          return;
        }
        for (Chunk &c : chunks_)
        {
          if (!c.resource || !c.vram || c.copied >= c.used)
          {
            continue;
          }
          D3D12_RESOURCE_BARRIER b{};
          b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
          b.Transition.pResource = c.vram;
          b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
          b.Transition.StateBefore = kVramReadState;
          b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
          list->ResourceBarrier(1, &b);
          list->CopyBufferRegion(c.vram, c.copied, c.resource, c.copied, c.used - c.copied);
          std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
          list->ResourceBarrier(1, &b);
          vram_copied_bytes_ += c.used - c.copied;
          ++vram_copies_;
          c.copied = c.used;
        }
      }
      uint64_t vram_binds() const { return vram_binds_; }
      uint64_t upload_binds() const { return upload_binds_; }
      uint64_t vram_copies() const { return vram_copies_; }
      uint64_t vram_copied_bytes() const { return vram_copied_bytes_; }
      size_t vram_chunks() const
      {
        size_t n = 0;
        for (const Chunk &c : chunks_)
        {
          n += c.vram ? 1 : 0;
        }
        return n;
      }

    private:
      static constexpr D3D12_RESOURCE_STATES kVramReadState =
          D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER;
      uint64_t vram_binds_ = 0, upload_binds_ = 0, vram_copies_ = 0, vram_copied_bytes_ = 0;
      struct Chunk
      {
        ID3D12Resource *resource = nullptr; // nullptr = a released slot (pdz_native_geometry_shrink)
        uint8_t *cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        uint32_t size = 0;
        uint32_t used = 0;
        uint64_t last_frame = 0;
        // pdz_native_geometry_vram (Tue 24 Nov): the same bytes in video memory, complete up to `copied`.
        ID3D12Resource *vram = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS vram_gpu = 0;
        uint32_t copied = 0;
      };

      // A new chunk in the first released slot, else at the end; returns its index or -1.
      int AddChunk()
      {
        NativeDevice *dev = NativeDevice::Get();
        if (!dev)
        {
          return -1;
        }
        Chunk c;
        c.resource = dev->CreateBuffer(kGeometryChunkBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                                       D3D12_RESOURCE_FLAG_NONE, "pdz_native geometry chunk");
        if (!c.resource)
        {
          return -1;
        }
        void *mapped = nullptr;
        D3D12_RANGE no_read = {0, 0};
        if (FAILED(c.resource->Map(0, &no_read, &mapped)))
        {
          c.resource->Release();
          return -1;
        }
        c.cpu = static_cast<uint8_t *>(mapped);
        c.gpu = c.resource->GetGPUVirtualAddress();
        c.size = kGeometryChunkBytes;
        if (REXCVAR_GET(pdz_native_geometry_vram))
        {
          // Without it (no video memory left) the chunk works as before.
          c.vram = dev->CreateBuffer(kGeometryChunkBytes, D3D12_HEAP_TYPE_DEFAULT, kVramReadState, D3D12_RESOURCE_FLAG_NONE,
                                     "pdz_native geometry chunk (video memory)");
          c.vram_gpu = c.vram ? c.vram->GetGPUVirtualAddress() : 0;
        }
        size_t slot = chunks_.size();
        for (size_t i = 0; i < chunks_.size(); ++i)
        {
          if (!chunks_[i].resource)
          {
            slot = i;
            break;
          }
        }
        if (slot == chunks_.size())
        {
          chunks_.push_back(c);
        }
        else
        {
          chunks_[slot] = c;
        }
        if (entries_.bucket_count() < 4096)
        {
          entries_.reserve(4096);
        }
        return int(slot);
      }

      // pdz_native_geometry_front (13 Nov, docs/CPU_STUDY_2.md): a direct-mapped table in front of the map, key ->
      // the map's own entry. A slot is only ever filled from a map lookup and is emptied whenever that key leaves the
      // map (Forget, at both erase sites, whatever the switch says), and the map's entries do not move (node-based,
      // also across a rehash), so a slot that holds a key holds exactly what entries_.find(key) returns. 2 = verify:
      // both are looked up and compared.
      static constexpr uint32_t kFrontBits = 13;
      struct FrontSlot
      {
        uint64_t key = 0;
        GeometryEntry *entry = nullptr; // nullptr = empty
      };
      static uint32_t FrontIndex(uint64_t key) { return uint32_t((key * 0x9E3779B97F4A7C15ull) >> (64 - kFrontBits)); }
      void Forget(uint64_t key)
      {
        FrontSlot &f = front_[FrontIndex(key)];
        if (f.entry && f.key == key)
        {
          f.entry = nullptr;
        }
      }
      GeometryEntry *Lookup(uint64_t key)
      {
        const int32_t mode = REXCVAR_GET(pdz_native_geometry_front);
        if (mode == 0)
        {
          auto found = entries_.find(key); // as before: the front table is neither read nor filled
          return found != entries_.end() ? &found->second : nullptr;
        }
        FrontSlot &f = front_[FrontIndex(key)];
        if (mode == 1 && f.entry && f.key == key)
        {
          return f.entry;
        }
        auto it = entries_.find(key);
        GeometryEntry *e = it != entries_.end() ? &it->second : nullptr;
        if (mode == 2)
        {
          ++front_checked_;
          if (f.entry && f.key == key && f.entry != e)
          {
            if (front_differ_++ < 8)
            {
              REXLOG_WARN("pdz_native: geometry front verify: key {:016X}: the front table holds another entry than "
                          "the map",
                          key);
            }
          }
        }
        if (e)
        {
          f.key = key;
          f.entry = e;
        }
        return e;
      }

      // Forgets every cached range in `chunk` (before its space is reused or released).
      void DropEntries(uint32_t chunk)
      {
        for (auto it = entries_.begin(); it != entries_.end();)
        {
          if (it->second.chunk == chunk)
          {
            Forget(it->first);
            it = entries_.erase(it);
          }
          else
          {
            ++it;
          }
        }
      }

      // The least recently used chunk, if the GPU is done with it.
      int Recycle(uint64_t frame)
      {
        int best = -1;
        for (size_t i = 0; i < chunks_.size(); ++i)
        {
          if (!chunks_[i].resource || chunks_[i].last_frame + kFramesInFlight + 1 > frame)
          {
            continue;
          }
          if (best < 0 || chunks_[i].last_frame < chunks_[size_t(best)].last_frame)
          {
            best = int(i);
          }
        }
        if (best < 0)
        {
          return -1;
        }
        DropEntries(uint32_t(best));
        chunks_[size_t(best)].used = 0;
        // The video memory copy is filled again from the start; its old bytes stay valid for the frames already
        // recorded (the copies run in command order, after their draws).
        chunks_[size_t(best)].copied = 0;
        ++recycles_;
        return best;
      }

      std::vector<Chunk> chunks_;
      std::unordered_map<uint64_t, GeometryEntry> entries_;
      FrontSlot front_[1u << kFrontBits];
      uint64_t front_checked_ = 0, front_differ_ = 0;
      uint32_t recycles_ = 0;
      uint64_t released_ = 0;
      uint32_t released_logged_ = 0;
      uint64_t last_maintenance_ = 0;
      uint64_t in_frame_changes_ = 0;
    };

    GeometryCache g_geometry;

    // -----------------------------------------------------------------------
    // Per-frame state
    // -----------------------------------------------------------------------
    // Per-frame key -> GPU descriptor handle table (open addressing, linear probing, cleared per frame):
    // no allocation per new key, unlike a node-based map. Key 0 is the empty marker. At 7/8 load the table is
    // emptied and refilled (review 15: it used to stop inserting at 3,584 keys, so every later draw of a heavy
    // frame built a fresh table and could run the SRV ring dry). The tables it pointed to stay valid for the frame.
    template <uint32_t kSlots>
    struct FrameTable
    {
      static constexpr uint32_t kSize = kSlots; // power of two, > distinct (shader, textures) combinations per frame
      static_assert((kSize & (kSize - 1)) == 0, "FrameTable size must be a power of two");
      uint64_t keys[kSize];
      D3D12_GPU_DESCRIPTOR_HANDLE values[kSize];
      uint32_t count = 0;
      uint64_t recycles = 0; // times the table was emptied when nearly full (never reset; first one logged)
      void Clear()
      {
        std::memset(keys, 0, sizeof(keys));
        count = 0;
      }
      bool Find(uint64_t key, D3D12_GPU_DESCRIPTOR_HANDLE &out) const
      {
        uint32_t i = uint32_t(key ^ (key >> 29)) & (kSize - 1);
        for (uint32_t probe = 0; probe < kSize; ++probe)
        {
          if (keys[i] == key)
          {
            out = values[i];
            return true;
          }
          if (keys[i] == 0)
          {
            return false;
          }
          i = (i + 1) & (kSize - 1);
        }
        return false;
      }
      void Insert(uint64_t key, D3D12_GPU_DESCRIPTOR_HANDLE value)
      {
        if (count >= kSize - kSize / 8)
        {
          // Nearly full: forget every key and start over (only the reuse of earlier tables is lost).
          if (recycles++ == 0)
          {
            REXLOG_INFO("pdz_native: per-frame descriptor table map ({} slots) full at {} keys; recycled from now on",
                        kSize, count);
          }
          Clear();
        }
        uint32_t i = uint32_t(key ^ (key >> 29)) & (kSize - 1);
        while (keys[i] != 0 && keys[i] != key)
        {
          i = (i + 1) & (kSize - 1);
        }
        if (keys[i] == 0)
        {
          ++count;
        }
        keys[i] = key;
        values[i] = value;
      }
    };

    struct FrameState
    {
      uint64_t frame = ~uint64_t(0);
      // root_signature_set / last_pso describe the command list as of list_epoch; a pass binding its own
      // pipeline (resolve blit, gamma) or a Flush changes the epoch and both are re-bound (log 022 crash: a
      // draw after a resolve in the same frame bound its tables against the blit's 3-parameter root signature).
      uint64_t list_epoch = ~uint64_t(0);
      bool water_px = false; // (part 5) this draw is water with its reflection traced pixel by pixel
      bool root_signature_set = false;
      ID3D12PipelineState *last_pso = nullptr;
      // pdz_native_state_filter (stage 2 M5 drawcost3): the rest of what the draw path last set on the list, valid for
      // list_epoch like the two above (cleared with them: a pass with its own pipeline, a Flush or a new frame bumps the
      // epoch). Always kept up to date; the filter only decides whether an equal value is set again.
      struct ListState
      {
        bool topology_valid = false, viewport_valid = false, scissor_valid = false, stencil_valid = false,
             blend_valid = false, vb_valid = false, ib_valid = false;
        D3D_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
        D3D12_VIEWPORT viewport{};
        D3D12_RECT scissor{};
        UINT stencil_ref = 0;
        float blend_factor[4] = {};
        D3D12_GPU_VIRTUAL_ADDRESS cbv[4] = {}; // kRootCbvFloatVs .. kRootCbvSystem (0 = unknown)
        UINT64 table[3] = {};                  // kRootSrvTable, kRootSamplerVs, kRootSamplerPs (0 = unknown)
        uint32_t vb_slots = 0;
        D3D12_VERTEX_BUFFER_VIEW vbv[16] = {};
        D3D12_INDEX_BUFFER_VIEW ibv{};
      } ls;
      // Float constant buffer reuse (valid while no ALU dirty bit was set since the upload).
      D3D12_GPU_VIRTUAL_ADDRESS vs_cb = 0, ps_cb = 0;
      const NativeShader *vs_cb_shader = nullptr, *ps_cb_shader = nullptr;
      // CPU view of the same uploads (frame upload heap; read only by the draw dump, pdz_native_draw_dump).
      const uint8_t *vs_cb_cpu = nullptr, *ps_cb_cpu = nullptr;
      // pdz_native_cb_dedupe (drawcost4): the last bool / loop and system constants uploaded in this device frame and
      // where (0 = none yet this frame).
      BoolLoopConstants last_bool_loop{};
      SystemConstants last_system{};
      D3D12_GPU_VIRTUAL_ADDRESS last_bool_loop_gpu = 0, last_system_gpu = 0;
      // Descriptor tables reused within the frame.
      FrameTable<16384> srv_tables; // 14,336 keys before a recycle (256 KB)
      FrameTable<4096> sampler_tables;
      D3D12_GPU_DESCRIPTOR_HANDLE null_samplers{};
      // Deferred BeginVertices draw: the ring record (static storage in shadow_record.cpp; its a[3] is
      // patched with the returned data pointer after the hook forwards the call).
      const shadow::DrawRecord *begin_record = nullptr;
      // Set when a draw of this frame was skipped for a missing shader: the presenter then shows the
      // emulated frame instead of a partial native one (native_present.cpp).
      bool shader_miss = false;
      // One-time diagnostics.
      bool logged_stream_type = false;
      bool logged_ib_flag = false;
      bool logged_endian[4] = {};
    };
    FrameState g_frame;

    // pdz_native_draw_memo: the previous draw's register copy with what was decoded from it. Forgotten at every
    // new frame (NewFrame), where the cvar is latched too.
    struct DrawStateMemo
    {
      bool rs_valid = false, hv_valid = false;
      uint32_t regs_be[shadow::dev::kRegShadowDwords] = {};
      RenderState rs;
      uint32_t hv_scale = 0;
      bool hv_writes_depth = false;
      HostViewport hv;
    };
    DrawStateMemo g_state_memo;

    // Device bytes 0 .. 10271 (VS / PS float constants at +1920 / +6016, bool + loop constants at +10112..+10271)
    // as they were when the pending BeginVertices returned: D3D emitted the batch's constants in that call's
    // flush, and the draw is issued later (FlushPendingBegin), when the game may already have set the next ones.
    constexpr uint32_t kBeginDeviceBytes = 10272;
    // Return address of the BeginVertices call inside D3DDevice_DrawVerticesUP (sub_826E9A60: bl 826E97B0 at
    // 826E9AAC, then memcpy 82AA8CC0 and the inlined EndVertices store device[+0] = device[+13636]).
    constexpr uint32_t kDrawVerticesUpBeginReturn = 0x826E9AB0u;
    alignas(16) uint8_t g_begin_device[kBeginDeviceBytes];
    // pdz_native_record_thread: the pending BeginVertices record (its shadow ring slot is reused after the command).
    shadow::DrawRecord g_begin_copy;

    // Frame-trace queries (ResolveTraceQueries).
    struct TraceQueries
    {
      static constexpr uint32_t kMax = 4096;
      ID3D12QueryHeap *stats = nullptr;
      ID3D12QueryHeap *occlusion = nullptr;
      ID3D12Resource *readback = nullptr;
      bool init_failed = false;
      uint32_t count = 0;
      uint64_t frame = ~0ull;
      uint32_t sequence[kMax] = {};
    };
    TraceQueries g_tq;

    bool InitTraceQueries(NativeDevice &dev)
    {
      if (g_tq.stats || g_tq.init_failed)
      {
        return g_tq.stats != nullptr;
      }
      D3D12_QUERY_HEAP_DESC desc{};
      desc.Count = TraceQueries::kMax;
      desc.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
      HRESULT hr = dev.device()->CreateQueryHeap(&desc, IID_PPV_ARGS(&g_tq.stats));
      if (SUCCEEDED(hr))
      {
        desc.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
        hr = dev.device()->CreateQueryHeap(&desc, IID_PPV_ARGS(&g_tq.occlusion));
      }
      const uint64_t bytes =
          uint64_t(TraceQueries::kMax) * (sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS) + sizeof(uint64_t));
      if (SUCCEEDED(hr))
      {
        g_tq.readback = dev.CreateBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST,
                                         D3D12_RESOURCE_FLAG_NONE, "pdz_native trace query readback");
      }
      if (FAILED(hr) || !g_tq.readback)
      {
        g_tq.init_failed = true;
        REXLOG_WARN("pdz_native: trace queries unavailable (0x{:08X})", uint32_t(hr));
        return false;
      }
      return true;
    }

    const char *const kGeometrySkipNames[uint32_t(GeometrySkip::kCount)] = {
        "draw-args", "begin-vertices-data", "no-index-buffer", "index-memory", "index-upload", "index-range",
        "expand-indices", "up-stream-not-0", "stream-no-buffer", "stream-offset-past-end", "stream-stride-or-memory",
        "range-past-buffer", "vertex-upload", "empty-viewport-or-scissor", "past-physical-memory"};

    const char *DrawKindName(shadow::Kind k)
    {
      switch (k)
      {
      case shadow::Kind::kDrawIndexedVertices: return "DrawIndexedVertices";
      case shadow::Kind::kDrawVertices: return "DrawVertices";
      case shadow::Kind::kDrawVerticesUP: return "DrawVerticesUP";
      case shadow::Kind::kBeginVertices: return "BeginVertices";
      case shadow::Kind::kDrawIndexedVerticesUP: return "DrawIndexedVerticesUP";
      default: return "other";
      }
    }

    // Counts a geometry skip; the first three of each reason are logged with the draw and a detail line.
    void SkipGeometry(GeometrySkip reason, const shadow::DrawRecord &r, const char *detail_format, ...)
    {
      ++g_stats.skipped_geometry;
      const uint64_t n = g_stats.geometry_reasons[uint32_t(reason)]++;
      if (n < 3)
      {
        char detail[256];
        va_list args;
        va_start(args, detail_format);
        std::vsnprintf(detail, sizeof(detail), detail_format, args);
        va_end(args);
        REXLOG_INFO("pdz_native: geometry skip {} (example {}): {} draw #{} f{} caller {:08X} prim {} args {:08X} "
                    "{:08X} {:08X} {:08X}: {}",
                    kGeometrySkipNames[uint32_t(reason)], n + 1, DrawKindName(r.kind), r.sequence, r.frame,
                    r.caller, r.a[0], r.a[0], r.a[1], r.a[2], r.a[3], detail);
      }
    }

    // 'pdz_native: split screen (periodic)': the window since the previous line, printed only when it had a multi-pass
    // frame (single-view logs are unchanged).
    void LogSplit(uint64_t frame)
    {
      static SplitState prev;
      static uint64_t prev_frame = 0, prev_changes = 0;
      const uint64_t changes = g_geometry.in_frame_changes();
      if (g_split.multi_frames != prev.multi_frames)
      {
        const double frames = frame > prev_frame ? double(frame - prev_frame) : 1.0;
        PDZ_LOG_DEFERRED("pdz_native: split screen (periodic): frames {}-{}: multi-pass frames {} (up to {} scene passes) | "
                    "pass segments started by a resolve {:.1f} per frame (table epochs {:.1f}, geometry windows {:.1f}) | "
                    "geometry ranges drawn earlier in the frame with other bytes {} | pdz_native_split_tables {} "
                    "pdz_native_split_geometry {}",
                    prev_frame, frame, g_split.multi_frames - prev.multi_frames, g_split.max_passes_window,
                    double(g_split.boundaries - prev.boundaries) / frames,
                    double(g_split.table_epochs - prev.table_epochs) / frames,
                    double(g_split.geometry_windows - prev.geometry_windows) / frames, changes - prev_changes,
                    REXCVAR_GET(pdz_native_split_tables), REXCVAR_GET(pdz_native_split_geometry));
      }
      prev = g_split;
      prev_frame = frame;
      prev_changes = changes;
      g_split.max_passes_window = 0;
    }

    // Overnight 30-31 Oct (docs/EXECUTE_INDIRECT.md): what changes between consecutive draws on the list, and the runs
    // an ExecuteIndirect path could batch. A run breaks (a) today: pipeline, topology, viewport / scissor, stencil ref,
    // blend factor, root constants of the 20e4 / 7e3 variants, any descriptor table; (b) with bindless textures and
    // samplers (tables as indices in root constants): the same minus the tables. Root CBVs, vertex / index buffer views
    // and the draw arguments can change inside a run (a command signature holds them).
    struct EiStats
    {
      uint64_t draws = 0, pso = 0, topology = 0, viewport = 0, stencil = 0, blend = 0, root_constants = 0;
      uint64_t srv_table = 0, sampler_table = 0, cbv_vs = 0, cbv_ps = 0, cbv_other = 0, vb = 0, ib = 0;
      uint64_t runs_now = 0, runs_bindless = 0, frames = 0;
    } g_ei;

    void LogWatchStats(uint64_t frames); // pdz_native_geometry_watch (defined after the watch code)
    void ShortStacksNewFrame(uint64_t frame); // pdz_fix_short_stacks / pdz_stack_layer_log (after WaterLoopMask)

    void LogEiStats()
    {
      EiStats &e = g_ei;
      if (!e.draws || !e.frames)
      {
        return;
      }
      const double f = double(e.frames), d = double(e.draws);
      REXLOG_INFO("pdz_native: draw state changes per frame ({} frames): draws {:.0f} | pipeline {:.0f}, topology {:.0f}, "
                  "viewport / scissor {:.0f}, stencil ref {:.0f}, blend factor {:.0f}, variant root constants {:.0f}, SRV "
                  "table {:.0f}, sampler tables {:.0f}, VS float cb {:.0f}, PS float cb {:.0f}, other cbs {:.0f}, vertex "
                  "buffers {:.0f}, index buffer {:.0f} | ExecuteIndirect runs: {:.0f} now ({:.1f} draws each), {:.0f} with "
                  "bindless tables ({:.1f} draws each)",
                  e.frames, d / f, e.pso / f, e.topology / f, e.viewport / f, e.stencil / f, e.blend / f,
                  e.root_constants / f, e.srv_table / f, e.sampler_table / f, e.cbv_vs / f, e.cbv_ps / f,
                  e.cbv_other / f, e.vb / f, e.ib / f, e.runs_now / f, e.runs_now ? d / double(e.runs_now) : 0.0,
                  e.runs_bindless / f, e.runs_bindless ? d / double(e.runs_bindless) : 0.0);
      LogWatchStats(e.frames);
      e = EiStats{};
    }

    void NewFrame(uint64_t frame)
    {
      g_draw_memo = std::clamp(int(REXCVAR_GET(pdz_native_draw_memo)), 0, 2);
      g_state_memo.rs_valid = false;
      g_state_memo.hv_valid = false;
      ++g_ei.frames;
      if (g_ei.frames >= 600)
      {
        LogEiStats();
      }
      // A new pass segment: the tables are cleared below and the geometry check window is per frame (as before split
      // screen) unless pdz_native_split_geometry starts more within the frame.
      ++g_split.segment;
      g_split.table_epoch = g_split.segment;
      g_split.geometry_stamp = g_split.segment;
      if (g_split.announced && !SplitActiveAt(frame))
      {
        g_split.announced = false;
        REXLOG_INFO("pdz_native: split screen over: no depth texture resolved twice in a frame since frame {} (now {}); "
                    "single-pass caches again",
                    g_split.last_multi_frame, frame);
      }
      g_frame.frame = frame;
      g_frame.root_signature_set = false;
      g_frame.last_pso = nullptr;
      g_frame.ls = {}; // pdz_native_state_filter: nothing known about the list (with the root signature above)
      g_frame.vs_cb = g_frame.ps_cb = 0;
      g_frame.vs_cb_shader = g_frame.ps_cb_shader = nullptr;
      g_frame.vs_cb_cpu = g_frame.ps_cb_cpu = nullptr;
      g_frame.last_bool_loop_gpu = g_frame.last_system_gpu = 0; // pdz_native_cb_dedupe: a new frame's upload heap
      g_frame.shader_miss = false;
      g_frame.srv_tables.Clear();
      g_frame.sampler_tables.Clear();
      g_frame.null_samplers.ptr = 0;
      // Maintenance at the frame's first draw, before anything of this frame is looked up (no Pipeline, VS binding or
      // geometry entry pointer is held): the frame stamp for the LRU of PSOs and VS bindings and, on their own cadence,
      // pdz_native_pso_cap, pdz_native_vs_binding_cap and pdz_native_geometry_shrink.
      PipelineCache::Get().OnFrame(frame);
      ShaderCache::Get().OnFrame(frame);
      g_geometry.Maintain(frame);
      if (NativeDevice *vram_dev = NativeDevice::Get())
      {
        g_geometry.SyncVram(vram_dev->list()); // pdz_native_geometry_vram (after Maintain: no released chunk is copied)
      }
      drawskip::NewFrame(); // pdz_pt_draw_skip_Mon07Dec (testing; a bool test per draw while off)
      drawdump::NewFrame(); // pdz_native_draw_dump (re-reads its cvars; a bool test per draw while off)
      ShortStacksNewFrame(frame); // pdz_fix_short_stacks / pdz_stack_layer_log (re-reads their cvars)
      const int32_t every = REXCVAR_GET(pdz_native_log_frames);
      if (every > 0 && frame % uint64_t(every) == 0 && frame != 0)
      {
        LogDrawStats("periodic");
        LogDrawPerf(frame);
        LogSplit(frame);
      }
    }

    // -----------------------------------------------------------------------
    // Draw arguments per record kind
    // -----------------------------------------------------------------------
    struct DrawArgs
    {
      uint32_t prim = 0;
      bool indexed = false;
      bool user_data = false; // DrawVerticesUP / BeginVertices: vertices at a guest pointer, one stream
      uint32_t base_vertex = 0;
      uint32_t start_index = 0;
      uint32_t index_count = 0;
      uint32_t start_vertex = 0;
      uint32_t vertex_count = 0;
      uint32_t data = 0;   // user_data: guest pointer
      uint32_t stride = 0; // user_data: bytes
      // DrawIndexedVerticesUP: the indices are at a guest pointer too (no index buffer object), base_vertex 0,
      // start_index 0, vertex_count = min vertex index + vertex count (the vertices readable from `data`).
      bool user_indices = false;
      bool index32 = false;    // user_indices: 32-bit (index format argument 1), else 16-bit
      uint32_t index_data = 0; // user_indices: guest pointer
    };

    bool ArgsFor(const shadow::DrawRecord &r, DrawArgs &a)
    {
      switch (r.kind)
      {
      case shadow::Kind::kDrawIndexedVertices:
        a.prim = r.a[0];
        a.indexed = true;
        a.base_vertex = r.a[1];
        a.start_index = r.a[2];
        a.index_count = r.a[3];
        return a.index_count != 0;
      case shadow::Kind::kDrawVertices:
        a.prim = r.a[0];
        a.start_vertex = r.a[1];
        a.vertex_count = r.a[2];
        return a.vertex_count != 0;
      case shadow::Kind::kDrawVerticesUP:
        a.prim = r.a[0];
        a.user_data = true;
        a.vertex_count = r.a[1];
        a.data = r.a[2];
        a.stride = r.a[3];
        return a.vertex_count != 0 && a.stride != 0 && shadow::IsGuestPointer(a.data);
      case shadow::Kind::kBeginVertices:
        a.prim = r.a[0];
        a.user_data = true;
        a.vertex_count = r.a[1];
        a.stride = r.a[2];
        a.data = r.a[3]; // 0 until the hook patches it after forwarding; checked again in OnEndVertices
        return a.vertex_count != 0 && a.stride != 0 && (a.data == 0 || shadow::IsGuestPointer(a.data));
      case shadow::Kind::kDrawIndexedVerticesUP:
        // D3D copies the vertices [min, min + count) and draws with VGT_INDX_OFFSET = -min: an index i reads vertex
        // i of `data`. The upload below takes the vertices the indices actually reach, so only the end matters.
        a.prim = r.a[0];
        a.indexed = true;
        a.user_data = true;
        a.user_indices = true;
        a.index_count = r.a[3];
        a.index_data = r.a[4];
        a.index32 = r.a[5] == 1;
        a.data = r.a[6];
        a.stride = r.a[7];
        a.vertex_count = r.a[1] + r.a[2];
        return a.index_count != 0 && r.a[2] != 0 && a.stride != 0 && a.vertex_count >= r.a[2] &&
               a.vertex_count <= kMaxDrawVertices && shadow::IsGuestPointer(a.data) &&
               shadow::IsGuestPointer(a.index_data);
      default:
        return false;
      }
    }

    // -----------------------------------------------------------------------
    // Constant buffers
    // -----------------------------------------------------------------------
    void ApplyFloatLiterals(uint8_t *cb, const NativeShader *s)
    {
      for (const FloatLiteral &l : s->float_literals)
      {
        if (l.reg < 256)
        {
          std::memcpy(cb + 16 * l.reg, l.bits, 16);
        }
      }
    }

    // pdz_native_cb_used_only (stage 2 M5 drawcost): float constant uploads, whole 4 KB blocks or only the registers
    // the shader reads, and the bytes written into the upload heap (the draws line).
    struct FloatCbStats
    {
      uint64_t whole = 0, trimmed = 0;
      uint64_t bytes = 0;
    };
    FloatCbStats g_float_cb;

    std::string FloatCbText()
    {
      const uint64_t uploads = g_float_cb.whole + g_float_cb.trimmed;
      return fmt::format("float cb uploads {} (whole {}, used registers only {}), {} KB written ({:.0f} B per upload; "
                         "pdz_native_cb_used_only {}; {})",
                         uploads, g_float_cb.whole, g_float_cb.trimmed, g_float_cb.bytes / 1024,
                         uploads ? double(g_float_cb.bytes) / double(uploads) : 0.0,
                         REXCVAR_GET(pdz_native_cb_used_only) ? "on" : "off", ShaderCache::FloatConstantScanText());
    }

    // pdz_native_state_filter (stage 2 M5 drawcost3): the draw path's filterable state calls (topology, viewport,
    // scissor, stencil ref, blend factor, 4 root CBVs, 3 root tables, vertex / index buffers) and those skipped.
    struct StateFilterStats
    {
      uint64_t considered = 0, skipped = 0;
    };
    StateFilterStats g_state_filter;

    std::string StateFilterText()
    {
      uint64_t om_set = 0, om_skipped = 0;
      Surfaces::Get().TargetFilterCounts(om_set, om_skipped);
      const auto pct = [](uint64_t part, uint64_t whole) { return whole ? 100.0 * double(part) / double(whole) : 0.0; };
      return fmt::format("state filter {}: state calls skipped {} of {} ({:.0f}%), OMSetRenderTargets skipped {} of {} "
                         "({:.0f}%)",
                         REXCVAR_GET(pdz_native_state_filter) ? "on" : "off", g_state_filter.skipped,
                         g_state_filter.considered, pct(g_state_filter.skipped, g_state_filter.considered), om_skipped,
                         om_set + om_skipped, pct(om_skipped, om_set + om_skipped));
    }

    // pdz_native_cb_dedupe (stage 2 M5 drawcost4): the bool / loop and system constant buffers, built in cached memory,
    // reuse the previous upload of the device frame when their bytes are equal (the same GPU address then also lets
    // pdz_native_state_filter skip the root CBV call). Counts per buffer kind.
    struct SmallCbCounts
    {
      uint64_t uploads = 0, reused = 0;
    };
    struct SmallCbStats
    {
      SmallCbCounts bool_loop, system;
    };
    SmallCbStats g_small_cb;

    template <typename T>
    D3D12_GPU_VIRTUAL_ADDRESS UploadSmallCb(NativeDevice &dev, const T &value, T &last, D3D12_GPU_VIRTUAL_ADDRESS &last_gpu,
                                            SmallCbCounts &counts)
    {
      // Compared byte for byte (BoolLoopConstants / SystemConstants: 32-bit fields only, sizes asserted in
      // native_pipeline.h, so no padding): equal bytes = the same upload.
      static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % 4 == 0);
      if (last_gpu && REXCVAR_GET(pdz_native_cb_dedupe) && std::memcmp(&value, &last, sizeof(T)) == 0)
      {
        ++counts.reused;
        return last_gpu; // an upload of this device frame (NewFrame clears last_gpu): still in the frame's upload heap
      }
      UploadSlice slice = dev.Upload(sizeof(T), 256);
      if (!slice.cpu)
      {
        return 0;
      }
      std::memcpy(slice.cpu, &value, sizeof(T));
      ++counts.uploads;
      last = value;
      last_gpu = slice.gpu;
      return slice.gpu;
    }

    std::string SmallCbText()
    {
      return fmt::format("bool/loop cb reused {} of {}, system cb reused {} of {} (pdz_native_cb_dedupe {})",
                         g_small_cb.bool_loop.reused, g_small_cb.bool_loop.reused + g_small_cb.bool_loop.uploads,
                         g_small_cb.system.reused, g_small_cb.system.reused + g_small_cb.system.uploads,
                         REXCVAR_GET(pdz_native_cb_dedupe) ? "on" : "off");
    }

    // pdz_fix_water_loop (0.9.2; transparency_water.cpp has the key and the story): the pixel shader's stacked
    // tfetch3D slots (pdz_native_stacked_array) whose fetch constant says clamp_z = repeat. pdzTfetch3DS
    // (native_hlslfix.h) wraps their layers (the last blends into the first) instead of clamping them to the first /
    // last layer as the SDK does: Rare's water animations (ripple stacks, caustics, running water) are looping stacks
    // whose layer coordinate Rare wraps by 1.0 every few seconds, which the clamp turned into a freeze and a jump.
    std::atomic<uint64_t> g_water_loop_draws{0};
    constexpr uint32_t kWaterLoopMinLayers = 8;

    // pdz_fix_short_stacks (overnight 1108 A6, Sweep T1 / S1 candidate 1): stacks of 2-7 layers keep the clamp
    // (a static 2-layer blend sampled at w = 0 must stay on layer 0), EXCEPT the ones a pdz_stack_layer_log dump proved
    // Rare animates as a blended loop (TexAnim, w wrapped into [-1/N, 1 - 1/N) by 82760FC4): with the clamp their
    // first frame was held for 3/4 of the period (N = 2), the second never shown on its own, then a snap back. Each
    // entry: the pixel shader, its slot, and the constant whose .w is that slot's layer coordinate (from the dump);
    // a draw whose .w is exactly 0 (a static material sharing the shader) is left clamped.
    struct ShortStack
    {
      uint64_t ps_hash;
      uint32_t slot;
      bool ps_reg; // the register is a PS constant (else VS)
      uint32_t reg;
      const char *what;
    };
    constexpr ShortStack kShortStacks[] = {
        // Datacore (and River, S1): a 2-frame alpha-tested quad (VS 61BBF23A). Overnight 1108 dumps a6_dc_dump2 /
        // a6_te_dump2: VS c19 = (0, 0, 1, w), w climbing and wrapped from about 0.5 to -0.5 (Rare's [-1/N, 1 - 1/N)
        // for N = 2) 28 and 38 times in the two runs; with the clamp its second frame never showed on its own.
        {0xDC005D2B09D0303Full, 0, false, 19, "Datacore / River 2-frame quad, VS c19.w loops -0.5..0.5"},
        // Trinity Escape (dump a6_te_dump3, 120 fps): 2-frame repeat stacks whose VS c19 = (0, 0, 1, w) loops in
        // Rare's -0.5..0.5 (every sample moving, none exactly 0), many on the same 256x256x2 texture as DC005D2B
        // (lighting variants of one material), and the clamp_z 0 uses of the cyan ring's shaders (CAFD0BC8 /
        // 131B14E8; their clamp_z 1 512x32 uses keep w in 0.23..0.85 and are left alone: the rule needs repeat).
        // c19 is the texcoord .z each of these vertex shaders writes (translated HLSL: o0/o3/o4.z = dot(.., c[19])).
        {0x034A4C53233F2826ull, 0, false, 19, "Trinity Escape 2-frame stack, VS c19.w loops -0.5..0.5"},
        {0x131B14E81BD0F8CAull, 0, false, 19, "Trinity Escape 2-frame stack (t0), VS c19.w loops -0.5..0.5"},
        {0x131B14E81BD0F8CAull, 4, false, 19, "Trinity Escape 2-frame stack (t4), VS c19.w loops -0.5..0.5"},
        {0x254FD7CACB28CAA9ull, 0, false, 19, "Trinity Escape 2-frame stack, VS c19.w loops -0.5..0.5"},
        {0x3F4CABBA957622CFull, 0, false, 19, "Trinity Escape / River 2-frame stack (t0), VS c19.w loops -0.5..0.5"},
        {0x3F4CABBA957622CFull, 1, false, 19, "Trinity Escape / River 2-frame stack (t1), VS c19.w loops -0.5..0.5"},
        {0x4844C283BC5A7F27ull, 2, false, 19, "Trinity Escape / River 2-frame stack (t2), VS c19.w loops -0.5..0.5"},
        {0x4844C283BC5A7F27ull, 3, false, 19, "Trinity Escape / River 2-frame stack (t3), VS c19.w loops -0.5..0.5"},
        {0xB26D03C5BB02A137ull, 0, false, 19, "Trinity Escape / Datacore 2-frame stack, VS c19.w loops -0.5..0.5"},
        {0xC06C4F4590D601F2ull, 0, false, 19, "Trinity Escape 2-frame stack, VS c19.w loops -0.5..0.5"},
        {0xCAFD0BC8EFA10DB7ull, 0, false, 19, "Trinity Escape 2-frame stack (t0), VS c19.w loops -0.5..0.5"},
        {0xCAFD0BC8EFA10DB7ull, 5, false, 19, "Trinity Escape 2-frame stack (t5), VS c19.w loops -0.5..0.5"},
        {0xE5D38E6AECDE8FFFull, 5, false, 19, "Trinity Escape / Datacore 2-frame stack, VS c19.w loops -0.5..0.5"},
    };

    struct ShortStackState
    {
      bool on = false;          // pdz_fix_short_stacks && pdz_game_fixes, read once a frame
      std::string extra_text;   // pdz_fix_short_stacks_extra as last parsed
      std::vector<ShortStack> extra;
      int32_t log_every = 0;    // pdz_stack_layer_log
      bool log_frame = false;   // this frame is a pdz_stack_layer_log frame
      uint64_t frame = 0;
      uint64_t last_log_frame = 0;
      uint32_t log_lines = 0;
      std::vector<uint64_t> logged_keys; // this log frame: (ps hash ^ slot ^ texture address) already logged
      std::mutex wrapped_mutex;
      std::vector<std::pair<uint64_t, uint32_t>> wrapped; // (ps hash, slot) whose first wrap was logged
    } g_short;

    void ShortStacksNewFrame(uint64_t frame)
    {
      ShortStackState &s = g_short;
      s.on = REXCVAR_GET(pdz_fix_short_stacks) && REXCVAR_GET(pdz_game_fixes);
      s.frame = frame;
      if (s.on)
      {
        const std::string text = REXCVAR_GET(pdz_fix_short_stacks_extra);
        if (text != s.extra_text)
        {
          s.extra_text = text;
          s.extra.clear();
          size_t at = 0;
          while (at < text.size())
          {
            size_t end = text.find(',', at);
            if (end == std::string::npos)
            {
              end = text.size();
            }
            const std::string item = text.substr(at, end - at);
            at = end + 1;
            uint64_t hash = 0;
            unsigned slot = 0, reg = 0;
            char stage = 0;
            if (std::sscanf(item.c_str(), " %llx:%u:%c%u", reinterpret_cast<unsigned long long *>(&hash), &slot,
                            &stage, &reg) == 4 &&
                slot < 32 && (stage == 'v' || stage == 'p') && reg < 256)
            {
              s.extra.push_back({hash, slot, stage == 'p', reg, "pdz_fix_short_stacks_extra"});
            }
            else if (!item.empty())
            {
              REXLOG_WARN("pdz_fix_short_stacks_extra: item '{}' not understood (want PSHASH:slot:v19)", item);
            }
          }
          REXLOG_INFO("pdz_fix_short_stacks_extra: {} extra stack(s)", s.extra.size());
        }
      }
      s.log_every = REXCVAR_GET(pdz_stack_layer_log);
      s.log_frame = false;
      if (s.log_every > 0 && frame >= uint64_t(std::max(0, REXCVAR_GET(pdz_stack_layer_log_from))) &&
          s.log_lines < uint32_t(std::max(0, REXCVAR_GET(pdz_stack_layer_log_lines))) &&
          (s.last_log_frame == 0 || frame >= s.last_log_frame + uint64_t(s.log_every)))
      {
        s.log_frame = true;
        s.last_log_frame = frame;
        s.logged_keys.clear();
      }
    }

    // A float4 register from the device constant store (big-endian guest layout; dev_ptr = the device struct or the
    // record thread's mirror of it).
    void DeviceConst(const uint8_t *dev_ptr, uint32_t offset, uint32_t reg, float out[4])
    {
      for (uint32_t i = 0; i < 4; ++i)
      {
        const uint8_t *p = dev_ptr + offset + 16 * reg + 4 * i;
        const uint32_t v = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
        std::memcpy(&out[i], &v, 4);
      }
    }

    // pdz_stack_layer_log: one line per (pixel shader, slot, texture) in a log frame.
    void LogStackLayers(const shadow::DrawRecord &r, const NativeShader *ps, const NativeShader *vs,
                        const uint8_t *dev_ptr)
    {
      ShortStackState &s = g_short;
      if (!dev_ptr || s.log_lines >= uint32_t(std::max(0, REXCVAR_GET(pdz_stack_layer_log_lines))))
      {
        return;
      }
      std::string slots;
      uint64_t key = ps->hash;
      for (const ShaderTexture &t : ps->textures)
      {
        if (t.slot < 32 && ((ps->array_slots >> t.slot) & 1u))
        {
          const FetchDecoded f = DecodeFetch(r.fetch_be + t.slot * shadow::dev::kFetchConstantBytes);
          if (f.dimension == 1 && f.depth > 1)
          {
            slots += fmt::format(" t{} {}L z{} {}x{} @{:08X}", t.slot, f.depth, f.clamp_z, f.width, f.height,
                                 f.base_address);
            key = key * 1000003ull ^ (uint64_t(f.base_address) << 5 | t.slot);
          }
        }
      }
      if (slots.empty())
      {
        return;
      }
      for (uint64_t k : s.logged_keys)
      {
        if (k == key)
        {
          return;
        }
      }
      if (s.logged_keys.size() >= 512)
      {
        return;
      }
      s.logged_keys.push_back(key);
      std::string consts;
      auto add = [&](char stage, uint32_t offset, uint32_t count) {
        for (uint32_t reg = 0; reg < count; ++reg)
        {
          float c[4];
          DeviceConst(dev_ptr, offset, reg, c);
          if (c[0] == 0.0f && c[1] == 0.0f && c[2] != 0.0f)
          {
            consts += fmt::format(" {}{}*{:.4g}={:.5g}", stage, reg, c[2], c[3]);
          }
          else if (c[3] != 0.0f)
          {
            consts += fmt::format(" {}{}={:.5g}", stage, reg, c[3]);
          }
        }
      };
      add('v', shadow::dev::kVsAluConstants, 64);
      add('p', shadow::dev::kPsAluConstants, 32);
      ++s.log_lines;
      REXLOG_INFO("pdz_stack_layer: f{} ps {:016X} vs {:016X}{} |{}", s.frame, ps->hash, vs ? vs->hash : 0ull, slots,
                  consts);
    }

    // The slots of the short-stack list (and pdz_fix_short_stacks_extra) that wrap for this draw.
    uint32_t ShortStackMask(const shadow::DrawRecord &r, const NativeShader *ps, const uint8_t *dev_ptr)
    {
      ShortStackState &s = g_short;
      uint32_t mask = 0;
      auto check = [&](const ShortStack &e) {
        if (e.ps_hash != ps->hash || !dev_ptr || !((ps->array_slots >> e.slot) & 1u))
        {
          return;
        }
        const FetchDecoded f = DecodeFetch(r.fetch_be + e.slot * shadow::dev::kFetchConstantBytes);
        if (f.dimension != 1 || f.depth < 2 || f.depth >= kWaterLoopMinLayers || f.clamp_z != 0)
        {
          return; // not a short repeat stack in this draw (8+ layers: WaterLoopMask's rule already wraps them)
        }
        float c[4];
        DeviceConst(dev_ptr, e.ps_reg ? shadow::dev::kPsAluConstants : shadow::dev::kVsAluConstants, e.reg, c);
        if (c[3] == 0.0f)
        {
          return; // w exactly 0: a static material on the same shader stays on layer 0
        }
        mask |= 1u << e.slot;
        std::lock_guard<std::mutex> lock(s.wrapped_mutex);
        for (const auto &w : s.wrapped)
        {
          if (w.first == e.ps_hash && w.second == e.slot)
          {
            return;
          }
        }
        if (s.wrapped.size() < 64)
        {
          s.wrapped.emplace_back(e.ps_hash, e.slot);
          REXLOG_INFO("pdz_fix_short_stacks: ps {:016X} t{} ({} layers, {}x{}) wraps its layers (layer coordinate "
                      "{}c{}.w = {:.4g}; {})",
                      e.ps_hash, e.slot, f.depth, f.width, f.height, e.ps_reg ? "PS " : "VS ", e.reg, c[3],
                      e.what ? e.what : "");
        }
      };
      for (const ShortStack &e : kShortStacks)
      {
        check(e);
      }
      for (const ShortStack &e : s.extra)
      {
        check(e);
      }
      return mask;
    }

    uint32_t WaterLoopMask(const shadow::DrawRecord &r, const NativeShader *ps, const NativeShader *vs,
                           const uint8_t *dev_ptr)
    {
      if (!ps || ps->array_slots == 0)
      {
        return 0;
      }
      if (g_short.log_frame)
      {
        LogStackLayers(r, ps, vs, dev_ptr);
      }
      const uint32_t short_mask = g_short.on ? ShortStackMask(r, ps, dev_ptr) : 0;
      if (!REXCVAR_GET(pdz_fix_water_loop) || !REXCVAR_GET(pdz_game_fixes))
      {
        return short_mask;
      }
      uint32_t mask = short_mask, clamped = 0;
      uint32_t depth_of[32] = {}, clamp_z_of[32] = {};
      for (const ShaderTexture &t : ps->textures)
      {
        if (t.slot < 32 && ((ps->array_slots >> t.slot) & 1u))
        {
          const FetchDecoded f = DecodeFetch(r.fetch_be + t.slot * shadow::dev::kFetchConstantBytes);
          // A stack of 8 or more layers (an animation: the sea's ripples 16, the caustics 32) whose fetch says
          // repeat on its layer axis (xenos ClampMode kRepeat). Smaller stacks (2-layer blends) keep the clamp.
          if (f.dimension == 1 && f.depth >= kWaterLoopMinLayers && f.clamp_z == 0)
          {
            mask |= 1u << t.slot;
          }
          else if (f.dimension == 1 && f.depth > 1 && !((short_mask >> t.slot) & 1u))
          {
            clamped |= 1u << t.slot; // a stack left as it was (fewer layers, or its fetch says clamp)
          }
          depth_of[t.slot] = f.depth;
          clamp_z_of[t.slot] = f.clamp_z;
        }
      }
      if (mask != 0)
      {
        ++g_water_loop_draws;
      }
      if (mask != 0 || clamped != 0)
      {
        // One line per pixel shader (the first 64): which of its stacked slots wrap.
        static std::mutex seen_mutex;
        static uint64_t seen[64] = {};
        static uint32_t seen_count = 0;
        std::lock_guard<std::mutex> lock(seen_mutex);
        bool known = false;
        for (uint32_t i = 0; i < seen_count && !known; ++i)
        {
          known = seen[i] == ps->hash;
        }
        if (!known && seen_count < 64)
        {
          seen[seen_count++] = ps->hash;
          std::string slots;
          for (uint32_t n = 0; n < 32; ++n)
          {
            if (((mask | clamped) >> n) & 1u)
            {
              slots += fmt::format(" t{} {} ({} layers, clamp_z {})", n, (mask >> n) & 1u ? "wraps" : "clamped",
                                   depth_of[n], clamp_z_of[n]);
            }
          }
          REXLOG_INFO("pdz_fix_water_loop: ps {:016X} stacked slots:{} ({} draws wrapped so far)", ps->hash, slots,
                      g_water_loop_draws.load());
        }
      }
      return mask;
    }

    D3D12_GPU_VIRTUAL_ADDRESS UploadFloatConstants(NativeDevice &dev, const uint8_t *dev_ptr, uint32_t dev_offset,
                                                   uint32_t float4_count, const NativeShader *s, bool literals,
                                                   const uint8_t **cpu_out)
    {
      UploadSlice slice = dev.Upload(kFloatCbBytes, 256);
      if (!slice.cpu)
      {
        *cpu_out = nullptr;
        return 0;
      }
      uint8_t *cb = static_cast<uint8_t *>(slice.cpu);
      *cpu_out = cb;
      if (!s->float_constants_all && REXCVAR_GET(pdz_native_cb_used_only) && !drawdump::Armed())
      {
        // Only the registers the shader can read (NativeShader::float_constant_runs), with the values the whole block
        // would give them: swapped from the device below float4_count, zero above (PS c224..c255). The other registers
        // of the slice are left unwritten; no shader stage reads them (relative addressing always takes the branch
        // below). The draw dump (armed) gets the whole block, as it reads the slice back.
        for (const std::pair<uint16_t, uint16_t> &run : s->float_constant_runs)
        {
          const uint32_t first = run.first, end = uint32_t(run.first) + run.second;
          const uint32_t swap_end = std::min(end, float4_count);
          if (first < swap_end)
          {
            SwapConstants(cb + first * 16, dev_ptr + dev_offset + first * 16, (swap_end - first) * 16);
          }
          const uint32_t zero_first = std::max(first, float4_count);
          if (zero_first < end)
          {
            std::memset(cb + zero_first * 16, 0, (end - zero_first) * 16);
          }
        }
        ++g_float_cb.trimmed;
        g_float_cb.bytes += uint64_t(s->float_constants_count) * 16;
      }
      else
      {
        SwapConstants(cb, dev_ptr + dev_offset, float4_count * 16);
        if (float4_count < 256)
        {
          std::memset(cb + float4_count * 16, 0, (256 - float4_count) * 16);
        }
        ++g_float_cb.whole;
        g_float_cb.bytes += kFloatCbBytes;
      }
      if (literals)
      {
        ApplyFloatLiterals(cb, s);
      }
      if (s->wind_sway && REXCVAR_GET(pdz_test_wind_run_Tue15Dec))
      {
        // (testing) the wind's clock (c17.x) runs on while the world stands still
        uint32_t t;
        std::memcpy(&t, dev_ptr + dev_offset + 17 * 16, 4);
        t = _byteswap_ulong(t);
        float ft;
        std::memcpy(&ft, &t, 4);
        ft += float(double(dev.frame_index() % 360000u) / 60.0);
        std::memcpy(cb + 17 * 16, &ft, 4);
      }
      return slice.gpu;
    }

    // Loop constant `i` (0..31) as UploadBoolLoop uploads it: the device store (big-endian), or a shader's literal
    // when pdz_native_literals is on (the PS literal wins, as in UploadBoolLoop). Read from guest memory, not
    // from the write-combined upload slice.
    uint32_t LoopConstantValue(const uint8_t *dev_ptr, uint32_t i, const NativeShader *vs, const NativeShader *ps,
                               bool literals)
    {
      if (literals)
      {
        if (ps->loop_literal_mask & (1u << i))
        {
          return ps->loop_literals[i];
        }
        if (vs->loop_literal_mask & (1u << i))
        {
          return vs->loop_literals[i];
        }
      }
      return __builtin_bswap32(Load32Unaligned(dev_ptr + kDevLoopConstants + 4 * i));
    }

    // The loop constants `s` loops over whose count (bits 7:0) is 0, as a bit mask: such a loop body never runs
    // (SDK DxbcShaderTranslator::ProcessLoopStartInstruction, the fork's loopCount() != 0 test). A few bit
    // operations per draw, only for shaders with loops (1 VS, 183 PS in the research cache).
    uint32_t ZeroCountLoops(const uint8_t *dev_ptr, const NativeShader *s, const NativeShader *vs,
                            const NativeShader *ps, bool literals)
    {
      uint32_t zero = 0;
      for (uint32_t m = s->loop_constants_used; m != 0; m &= m - 1)
      {
        const uint32_t i = uint32_t(__builtin_ctz(m));
        if ((LoopConstantValue(dev_ptr, i, vs, ps, literals) & 0xFFu) == 0)
        {
          zero |= 1u << i;
        }
      }
      return zero;
    }

    D3D12_GPU_VIRTUAL_ADDRESS UploadBoolLoop(NativeDevice &dev, const shadow::DrawRecord &r, const uint8_t *dev_ptr,
                                             const NativeShader *vs, const NativeShader *ps, bool literals)
    {
      // Built in cached memory (the literal merge below reads it back: no read of the write-combined upload heap),
      // then copied up whole or the previous identical upload reused (UploadSmallCb, pdz_native_cb_dedupe).
      BoolLoopConstants local{};
      BoolLoopConstants *bl = &local;
      for (uint32_t i = 0; i < 8; ++i)
      {
        bl->bool_bits[i] = shadow::Swap32(r.bools_be[i]);
      }
      SwapConstants(reinterpret_cast<uint8_t *>(bl->loop_constants), dev_ptr + kDevLoopConstants, 32 * 4);
      if (literals)
      {
        for (const NativeShader *s : {vs, ps})
        {
          for (uint32_t i = 0; i < 8; ++i)
          {
            if (s->bool_literal_mask[i])
            {
              bl->bool_bits[i] = (bl->bool_bits[i] & ~s->bool_literal_mask[i]) |
                                 (s->bool_literal_bits[i] & s->bool_literal_mask[i]);
            }
          }
          for (uint32_t i = 0; i < 32; ++i)
          {
            if (s->loop_literal_mask & (1u << i))
            {
              bl->loop_constants[i] = s->loop_literals[i];
            }
          }
        }
      }
      return UploadSmallCb(dev, local, g_frame.last_bool_loop, g_frame.last_bool_loop_gpu, g_small_cb.bool_loop);
    }

    // -----------------------------------------------------------------------
    // Descriptor tables
    // -----------------------------------------------------------------------
    // pdz_native_scale > 1: a fetch with unnormalized (texel) coordinates on a resolve mirror. The fork's
    // unnormalize2D / 3D divide by the bound view's GetDimensions, the host size, where the SDK divides by the guest
    // size: the coordinates come out divided by the scale. Not corrected (no shader in the cache does it: the 63
    // unnormalized fetches are VS lookups on slot 16); logged once per shader and slot, counted.
    void NoteUnnormalizedScaled(const NativeShader &s, uint32_t slot, const FetchDecoded &fetch, const HostTexture &t)
    {
      static uint64_t seen[16] = {};
      static uint32_t seen_count = 0;
      static uint64_t total = 0;
      ++total;
      const uint64_t key = s.hash ^ (uint64_t(slot) << 58);
      if (std::find(seen, seen + seen_count, key) != seen + seen_count || seen_count >= 16)
      {
        return;
      }
      seen[seen_count++] = key;
      REXLOG_WARN("pdz_native: resolution scale {}: {} {:016X} fetches slot {} with unnormalized coordinates from "
                  "resolve mirror {:08X} ({}x{} guest, {}x{} host); its texel coordinates are divided by the host size, "
                  "so it reads the wrong texels (not corrected, {} such bindings so far)",
                  t.scale, s.is_vertex ? "VS" : "PS", s.hash, slot, fetch.base_address, fetch.width, fetch.height,
                  t.width, t.height, total);
    }

    // Keys of the per-frame descriptor tables: the shader identities plus the raw fetch constants of the
    // slots they reference (at most 2 x 32 x 24 bytes), hashed from a stack buffer.
    struct KeyBuffer
    {
      uint8_t bytes[16 + 64 * shadow::dev::kFetchConstantBytes];
      uint32_t used = 0;
      void Add(const void *p, uint32_t n)
      {
        if (used + n <= sizeof(bytes))
        {
          std::memcpy(bytes + used, p, n);
          used += n;
        }
      }
      uint64_t Hash() const { return XXH3_64bits(bytes, used); }
    };

    uint64_t TableKey(const shadow::DrawRecord &r, const NativeShader *a, const NativeShader *b)
    {
      KeyBuffer k;
      for (const NativeShader *s : {a, b})
      {
        if (!s)
        {
          continue;
        }
        k.Add(&s->hash, sizeof(s->hash));
        for (const ShaderTexture &t : s->textures)
        {
          k.Add(r.fetch_be + t.slot * shadow::dev::kFetchConstantBytes, shadow::dev::kFetchConstantBytes);
        }
      }
      return k.Hash();
    }

    uint64_t SamplerKey(const shadow::DrawRecord &r, const NativeShader *s)
    {
      KeyBuffer k;
      k.Add(&s->hash, sizeof(s->hash));
      for (const ShaderSampler &sm : s->samplers)
      {
        k.Add(r.fetch_be + sm.slot * shadow::dev::kFetchConstantBytes, shadow::dev::kFetchConstantBytes);
      }
      return k.Hash();
    }

    // pdz_debug_unbarriered_magenta: the textures of each table built this frame, and one magenta texture.
    struct UnbarrieredSim
    {
      uint64_t frame = ~0ull;
      std::unordered_map<uint64_t, std::vector<HostTexture *>> tables; // table key -> textures it binds
      std::vector<const HostTexture *> substitute;                    // the rebuild in progress: these get magenta
      ID3D12Resource *magenta = nullptr;
      D3D12_RESOURCE_STATES magenta_state = D3D12_RESOURCE_STATE_COPY_DEST;
      D3D12_CPU_DESCRIPTOR_HANDLE magenta_srv{};
      uint64_t draws = 0;
      uint32_t logged = 0;
    };
    UnbarrieredSim g_unbarriered;

    // pdz_debug_unbarriered_magenta_only: the address filter (parsed when the string changes).
    bool UnbarrieredWanted(uint32_t base_address)
    {
      static std::string spec;
      static std::vector<uint32_t> only;
      const std::string now = REXCVAR_GET(pdz_debug_unbarriered_magenta_only);
      if (now != spec)
      {
        spec = now;
        only.clear();
        size_t i = 0;
        while (i < spec.size())
        {
          const size_t j = spec.find(',', i);
          const std::string item = spec.substr(i, j == std::string::npos ? std::string::npos : j - i);
          if (!item.empty())
          {
            only.push_back(uint32_t(std::strtoul(item.c_str(), nullptr, 16)));
          }
          i = j == std::string::npos ? spec.size() : j + 1;
        }
      }
      return only.empty() || std::find(only.begin(), only.end(), base_address) != only.end();
    }

    // 4x4 R16G16B16A16_FLOAT (4, 0, 4, 1): magenta, bright enough to survive tone mapping.
    D3D12_CPU_DESCRIPTOR_HANDLE UnbarrieredMagentaSrv(NativeDevice &dev)
    {
      UnbarrieredSim &u = g_unbarriered;
      if (!u.magenta)
      {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = 4;
        desc.Height = 4;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        u.magenta = dev.CreateTexture(desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "pdz_debug magenta");
        if (!u.magenta)
        {
          return {};
        }
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT64 total = 0;
        dev.device()->GetCopyableFootprints(&desc, 0, 1, 0, &fp, nullptr, nullptr, &total);
        const UploadSlice slice = dev.Upload(uint32_t(total), D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (!slice.cpu)
        {
          return {};
        }
        const uint16_t texel[4] = {0x4400, 0, 0x4400, 0x3C00}; // 4.0, 0, 4.0, 1.0
        for (uint32_t y = 0; y < 4; ++y)
        {
          for (uint32_t x = 0; x < 4; ++x)
          {
            std::memcpy(static_cast<uint8_t *>(slice.cpu) + fp.Offset + y * fp.Footprint.RowPitch + x * 8, texel, 8);
          }
        }
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = u.magenta;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = slice.resource;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = fp;
        src.PlacedFootprint.Offset += slice.offset;
        dev.list()->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        dev.Transition(u.magenta, u.magenta_state,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        u.magenta_srv = dev.AllocStagingSrv();
        if (u.magenta_srv.ptr)
        {
          D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
          srv.Format = desc.Format;
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
          srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          srv.Texture2D.MipLevels = 1;
          dev.device()->CreateShaderResourceView(u.magenta, &srv, u.magenta_srv);
        }
      }
      return u.magenta_srv;
    }

    bool BindSrvTable(NativeDevice &dev, const shadow::DrawRecord &r, const NativeShader *vs,
                      const NativeShader *ps, D3D12_GPU_DESCRIPTOR_HANDLE &out, bool first_person = false, D3D12_CPU_DESCRIPTOR_HANDLE see_through_light = {}, bool soft_picture = false,
                      uint64_t light_salt = 0) // (Tue 22 Dec night, T2 item B, part 2) a table of its own for another picture in the light's place
    {
      const bool sim = REXCVAR_GET(pdz_debug_unbarriered_magenta);
      if (sim && g_unbarriered.frame != dev.frame_index())
      {
        g_unbarriered.frame = dev.frame_index();
        g_unbarriered.tables.clear();
      }
      g_unbarriered.substitute.clear();
      if (vs->textures.empty() && ps->textures.empty())
      {
        // Nothing sampled: one shared null table per frame.
        constexpr uint64_t kNullKey = 1;
        if (g_frame.srv_tables.Find(kNullKey, out))
        {
          return true;
        }
        // One descriptor: the shader samples nothing (the heap padding keeps the declared range in bounds).
        Descriptor d = dev.AllocSrv(1);
        if (!d.cpu.ptr)
        {
          return false;
        }
        dev.device()->CopyDescriptorsSimple(1, d.cpu, PipelineCache::Get().null_srv_block(),
                                            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        g_frame.srv_tables.Insert(kNullKey, d.gpu);
        out = d.gpu;
        return true;
      }
      // Never 0 / 1 (the empty and null-table markers). Salted with the table epoch (pdz_native_split_tables): constant
      // through a single-pass frame, so a table of another pass segment is never found.
      // The optional manga look's material switches (Part B, native_manga_Tue01Dec.h): 0 when none is active.
      const uint64_t manga_salt = manga::MaterialSalt();
      // (Thu 3 Dec, day) full path tracing: Rare's fake environment reflection (a sphere map) of this material program
      // is not bound: the traced reflection stands in for it (-1: bound as ever)
      // (Fri 4 Dec, part 4) not for the first-person hands and gun: they are not traced, so they keep the game's own
      const int pt_env_slot = pt::On() && !first_person && fx::PathTraced(dev.frame_index()) ? std::max(pt::EnvSlotOff(ps->hash), pt::GlassEnvSlotOff(ps->hash)) : -1;
      // (part 2) Rare's planar reflection view of this program: the traced one of this frame, when there is one
      // (Wed 16 Dec, B6) or the painted reflection's slot of Rare's water without one, when this draw's reflection is traced
      const int pt_painted_slot = pt::On() && g_frame.water_px ? pt::WaterPaintedSlot(ps->hash) : -1;
      const int pt_planar_slot = pt_painted_slot >= 0 ? pt_painted_slot : pt::On() ? pt::PlanarSlot(ps->hash) : -1;
      const D3D12_CPU_DESCRIPTOR_HANDLE pt_planar_view = pt_planar_slot < 0 && !g_frame.water_px ? D3D12_CPU_DESCRIPTOR_HANDLE{} : g_frame.water_px ? fx::WaterView() : fx::PlanarView(dev.frame_index());
      // (Tue 8 Dec, step 3, pdz_pt_water_no_planar_Tue08Dec) never Rare's own on-screen reflection: a planar program the pixel
      // trace did not take has no reflection picture (its slot stays null)
      const bool pt_planar_none = pt_planar_slot >= 0 && !g_frame.water_px && !pt_planar_view.ptr && pt::WaterNoPlanarOn();
      const uint64_t fx_salt = ps->fx_flags ? 0xF0F1F2F3F4F5F6F7ull : 0; // the effects lab's slot 31 (its clone only)
      const uint64_t key = (TableKey(r, vs, ps) ^ (g_split.table_epoch * 0x9E3779B97F4A7C15ull) ^ manga_salt ^ fx_salt ^ (pt_env_slot >= 0 ? soft_picture ? 0x2545F4914F6CDD1Dull : 0x5851F42D4C957F2Dull : 0ull) ^ (pt_planar_view.ptr ? g_frame.water_px ? 0x9FB21C651E98DF25ull : 0x2545F4914F6CDD1Dull : 0ull) ^ (pt_planar_none ? 0x6A09E667F3BCC909ull : 0ull) ^ (see_through_light.ptr ? 0xBB67AE8584CAA73Bull : 0ull) ^ light_salt) | 2u;
      if (g_frame.srv_tables.Find(key, out))
      {
        bool reuse = true;
        if (sim)
        {
          // A texture of the reused table still in a render-target state (resolved into since the table was built,
          // no barrier back): the undefined read. Rebuilt below with magenta for it.
          if (auto it = g_unbarriered.tables.find(key); it != g_unbarriered.tables.end())
          {
            for (HostTexture *t : it->second)
            {
              if (!(t->state & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) && UnbarrieredWanted(t->base_address))
              {
                g_unbarriered.substitute.push_back(t);
                // Each distinct (pixel shader, texture) once, 64 at most.
                static std::vector<std::pair<uint64_t, uint32_t>> seen;
                const std::pair<uint64_t, uint32_t> id{ps->hash, t->base_address};
                if (g_unbarriered.logged < 64 && std::find(seen.begin(), seen.end(), id) == seen.end())
                {
                  seen.push_back(id);
                  ++g_unbarriered.logged;
                  REXLOG_INFO("pdz_native: unbarriered read (pdz_debug_unbarriered_magenta): draw #{} caller {:08X} vs "
                              "{:016x} ps {:016x} reuses a table whose texture {:08X} {}x{} is still a render target "
                              "(state {:#x}); shown magenta",
                              r.sequence, r.caller, vs->hash, ps->hash, t->base_address, t->key_width, t->key_height,
                              uint32_t(t->state));
                }
              }
            }
          }
          reuse = g_unbarriered.substitute.empty();
          g_unbarriered.draws += reuse ? 0 : 1;
        }
        if (reuse)
        {
          ++g_stats.table_reuse;
          return true;
        }
      }
      std::vector<HostTexture *> bound_textures;
      // Compact table: only up to the highest entry the two shaders sample (space * 32 + slot; most draws use a
      // handful of 2D slots, a cube map reaches 64+, a stacked-array tfetch3D 96+). The root signature's 128-entry
      // range stays inside the heap through its padding, and entries past `count` are never read.
      uint32_t count = 1;
      for (const NativeShader *s : {vs, ps})
      {
        for (const ShaderTexture &t : s->textures)
        {
          count = std::max(count, uint32_t(t.dim) * 32 + t.slot + 1);
        }
        if (s->array_slots)
        {
          count = std::max(count, kSrvArraySpace * 32 + 32u - uint32_t(__builtin_clz(s->array_slots)));
        }
      }
      if (ps->fx_flags)
      {
        count = std::max(count, fx::kLightPassSlot + 1); // the effects lab's texture (space 0)
      }
      Descriptor d = dev.AllocSrv(count);
      if (!d.cpu.ptr)
      {
        return false;
      }
      dev.device()->CopyDescriptorsSimple(count, d.cpu, PipelineCache::Get().null_srv_block(),
                                          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
      const uint32_t size = dev.srv_descriptor_size();
      for (const NativeShader *s : {vs, ps})
      {
        for (const ShaderTexture &t : s->textures)
        {
          if (pt_env_slot >= 0 && s == ps && t.dim == TexDim::k2D && int(t.slot) == pt_env_slot && !soft_picture)
          {
            continue; // (the table keeps its null SRV: the sphere map reads as black)
          }
          if (pt_planar_none && s == ps && t.dim == TexDim::k2D && int(t.slot) == pt_planar_slot)
          {
            continue; // (Tue 8 Dec, step 3: the table keeps its null SRV)
          }
          if (pt_planar_view.ptr && s == ps && t.dim == TexDim::k2D && int(t.slot) == pt_planar_slot)
          {
            D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
            dst.ptr += SIZE_T(uint32_t(t.dim) * 32 + t.slot) * size;
            dev.CopySrv(dst, pt_planar_view);
            continue;
          }
          const FetchDecoded fetch = DecodeFetch(r.fetch_be + t.slot * shadow::dev::kFetchConstantBytes);
          // Manga look, Part B (only while it is on): a flat normal for a DXN normal map, 0 for a known gloss slot. The
          // slot kind decides the view: Texture2D, the Texture2DArray of a patched tfetch3D, or a Texture3D.
          if (manga_salt && s == ps && t.dim != TexDim::kCube)
          {
            const bool array_path = t.dim == TexDim::k3D && ((s->array_slots >> t.slot) & 1u) && fetch.dimension < 2;
            const uint32_t kind = t.dim == TexDim::k2D ? 0u : array_path ? 2u : 1u;
            if (const D3D12_CPU_DESCRIPTOR_HANDLE sub = manga::MaterialSubstitute(dev, ps->hash, t.slot, fetch, kind, vs && vs->skinned);
                sub.ptr)
            {
              D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
              dst.ptr += SIZE_T((kind == 2 ? kSrvArraySpace : uint32_t(t.dim)) * 32 + t.slot) * size;
              dev.CopySrv(dst, sub);
              continue;
            }
          }
          // pdz_native_stacked_array (native_hlslfix.h): a patched tfetch3D slot bound to a 1D / 2D / stacked texture or
          // a resolve mirror reads its Texture2DArray view at space3 t<slot>, as the SDK samples it; its Texture3D slot
          // stays null. A true 3D texture (fetch dimension 2) keeps the Texture3D path, space3 null.
          if (t.dim == TexDim::k3D && ((s->array_slots >> t.slot) & 1u) && fetch.dimension < 2)
          {
            TextureView array;
            {
              const pdz::timing::PhaseScope phase(pdz::timing::Phase::kDrawTexLookup, 2); // pdz_frame_timing_phases 2
              array = Textures::Get().LookupArray(fetch);
            }
            if (array.texture && array.srv.ptr)
            {
              D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
              dst.ptr += SIZE_T(kSrvArraySpace * 32 + t.slot) * size;
              dev.CopySrv(dst, array.srv);
              ++g_stats.stacked_array_views;
              continue;
            }
            if (fetch.type == 2 && fetch.base_address)
            {
              ++g_stats.stacked_array_fallbacks; // the shader takes the Texture3D path below (volume view or null)
            }
          }
          TextureView view;
          {
            const pdz::timing::PhaseScope phase(pdz::timing::Phase::kDrawTexLookup, 2); // pdz_frame_timing_phases 2
            Textures::soft_view = soft_picture && s == ps && t.dim == TexDim::k2D && int(t.slot) == pt_env_slot; // (Sun 20 Dec)
            view = Textures::Get().Lookup(fetch);
            Textures::soft_view = false;
          }
          if (!view.texture || !view.srv.ptr)
          {
            continue; // the table keeps its null SRV
          }
          StampTable(*view.texture); // a resolve into it ends the pass segment (OnResolveInto)
          // The SRV type must match the shader's tfetch kind (2D / 3D / cube); FetchDecoded::dimension is
          // 0 1D, 1 2D-or-stacked, 2 3D, 3 cube. A 2D / stacked texture under a tfetch3D gets its volume view
          // when VolumeViewFor says so (pdz_native_volume_view, _stacked, _2d, _dxn), else the slot stays null.
          static const uint32_t kExpectedDimension[3] = {1, 2, 3};
          if (view.texture->dimension == 1 && kExpectedDimension[uint32_t(t.dim)] == 2 && VolumeViewFor(fetch))
          {
            TextureView volume;
            {
              const pdz::timing::PhaseScope phase(pdz::timing::Phase::kDrawTexLookup, 2); // pdz_frame_timing_phases 2
              volume = Textures::Get().LookupVolume(fetch);
            }
            if (volume.texture && volume.srv.ptr)
            {
              view = volume;
            }
          }
          // A 1D texture (dimension 0) is a TEXTURE2D resource with a 2D view: it fits a 2D fetch (review finding 6).
          const uint32_t bound_dimension = view.texture->dimension == 0 ? 1u : view.texture->dimension;
          if (bound_dimension != kExpectedDimension[uint32_t(t.dim)])
          {
            ++g_stats.texture_kind_mismatch;
            continue;
          }
          // pdz_native_scale > 1 only (every texture has scale 1 at scale 1): unnormalized coordinates on a mirror.
          if (view.texture->scale > 1 && ((s->unnormalized_slots >> t.slot) & 1u))
          {
            NoteUnnormalizedScaled(*s, t.slot, fetch, *view.texture);
          }
          if (ps->hash == 0xEDCCE21F19A013D1ull && t.slot == 2u)
          {
            fx::NoteRareLa(dev, view.texture, dev.frame_index()); // (Thu 10 Dec) Rare's adapted luminance La, as its tone map reads it
          }
          D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
          dst.ptr += SIZE_T(uint32_t(t.dim) * 32 + t.slot) * size;
          D3D12_CPU_DESCRIPTOR_HANDLE src = view.srv;
          if (see_through_light.ptr && s == ps && t.dim == TexDim::k2D && view.texture->base_address == fx::SceneBase())
          {
            src = see_through_light; // (Wed 16 Dec, B7) a see-through draw: the averaged light behind it
          }
          if (sim)
          {
            bound_textures.push_back(view.texture);
            const auto &sub = g_unbarriered.substitute;
            if (std::find(sub.begin(), sub.end(), view.texture) != sub.end())
            {
              if (const D3D12_CPU_DESCRIPTOR_HANDLE m = UnbarrieredMagentaSrv(dev); m.ptr)
              {
                src = m;
              }
            }
          }
          dev.CopySrv(dst, src);
        }
      }
      // (Sat 5 Dec) the waterfall has no reflection slot of its own: a free one
      const uint32_t water_free = hlslfix::IsBareWater(ps->hash) ? hlslfix::BareWaterSlot(ps->hash) : 8u; // (Sat 19 Dec night)
      if (g_frame.water_px && pt_planar_slot < 0 && pt_planar_view.ptr && count > water_free)
      {
        D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
        dst.ptr += SIZE_T(water_free) * size;
        dev.CopySrv(dst, pt_planar_view);
      }
      if (ps->fx_flags)
      {
        if (const D3D12_CPU_DESCRIPTOR_HANDLE lp = fx::SlotSrv(ps->fx_flags); lp.ptr)
        {
          D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
          dst.ptr += SIZE_T(fx::kLightPassSlot) * size;
          dev.CopySrv(dst, lp);
        }
        // (Wed 2 Dec) the path tracing's bounce at slot 30
        if (ps->fx_flags & 0x60u)
        {
          if (const D3D12_CPU_DESCRIPTOR_HANDLE bs = fx::BounceSrv(); bs.ptr)
          {
            D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
            dst.ptr += SIZE_T(fx::kLightPassSlot - 1) * size;
            dev.CopySrv(dst, bs);
          }
        }
      }
      g_frame.srv_tables.Insert(key, d.gpu);
      if (sim)
      {
        g_unbarriered.tables[key] = std::move(bound_textures);
      }
      out = d.gpu;
      return true;
    }

    // Persistent sampler tables (BindSamplerTable): key = the table's sampler descriptors, value = where the table sits
    // in the device's persistent sampler region and the last frame that bound it.
    struct SamplerTable
    {
      D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
      uint32_t index = 0; // heap index of its first descriptor (Descriptor::index)
      uint32_t count = 0;
      uint64_t last_used = 0;
    };
    struct SamplerTableCache
    {
      std::unordered_map<uint64_t, SamplerTable> tables;
      uint64_t region_refused = 0; // tables the region had no room for (served from the per-frame ring)
      uint64_t evicted = 0;        // tables freed by pdz_native_sampler_evict
      uint64_t passes = 0;         // eviction passes (at most one per frame)
      uint64_t last_pass_frame = ~uint64_t(0);
      uint32_t logged = 0;
    };
    SamplerTableCache g_samplers;

    // pdz_native_sampler_evict: called when the region refused a table, at most once per frame. Frees the tables that
    // no frame in flight can read (BeginFrame of frame F waited for frame F - 3): pass 1 those unused for
    // kSamplerIdleFrames (a previous level's), pass 2, when pass 1 freed under kSamplerEvictTarget descriptors, every
    // one unused for kSamplerMinAge frames. A table bound in this frame is never freed, so the handles in this frame's
    // table cache (g_frame.sampler_tables) stay valid, and the descriptors of a freed table are rewritten only by the
    // next table placed there. True when anything was freed.
    bool EvictSamplerTables(NativeDevice &dev, uint64_t frame)
    {
      SamplerTableCache &c = g_samplers;
      if (!REXCVAR_GET(pdz_native_sampler_evict) || c.last_pass_frame == frame)
      {
        return false;
      }
      c.last_pass_frame = frame;
      uint32_t tables = 0, descriptors = 0;
      uint64_t min_age_used = 0;
      for (const uint64_t min_age : {kSamplerIdleFrames, kSamplerMinAge})
      {
        if (min_age == kSamplerMinAge && descriptors >= kSamplerEvictTarget)
        {
          break;
        }
        min_age_used = min_age;
        for (auto it = c.tables.begin(); it != c.tables.end();)
        {
          const SamplerTable &t = it->second;
          if (t.last_used + min_age <= frame)
          {
            dev.FreePersistentSampler(t.index, t.count);
            descriptors += t.count;
            ++tables;
            it = c.tables.erase(it);
          }
          else
          {
            ++it;
          }
        }
      }
      ++c.passes;
      c.evicted += tables;
      if (c.logged < 8)
      {
        ++c.logged;
        REXLOG_INFO("pdz_native: persistent sampler region full in frame {}: freed {} tables ({} descriptors) unused for "
                    "{}+ frames; {} tables kept (pass #{}, {} tables freed in total; pdz_native_sampler_evict)",
                    frame, tables, descriptors, min_age_used, c.tables.size(), c.passes, c.evicted);
      }
      return tables != 0;
    }

    // jittered: the draw reads the scene's own pictures (light, normals, depth) at its pixel, a fraction of a pixel off
    // (path tracing with DLSS): the nearest texel is exactly that pixel.
    bool BindSamplerTable(NativeDevice &dev, const shadow::DrawRecord &r, const NativeShader *s,
                          D3D12_GPU_DESCRIPTOR_HANDLE &out, bool jittered = false, int planar_slot = -1)
    {
      if (s->samplers.empty())
      {
        if (!g_frame.null_samplers.ptr)
        {
          Descriptor d = dev.AllocSampler(1);
          if (!d.cpu.ptr)
          {
            return false;
          }
          dev.device()->CopyDescriptorsSimple(1, d.cpu, PipelineCache::Get().null_sampler_block(),
                                              D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
          g_frame.null_samplers = d.gpu;
        }
        out = g_frame.null_samplers;
        return true;
      }
      // Key = the sampler descriptors themselves (not the fetch constants: those include the texture address, so
      // identical samplers on different textures never shared a table; log 034: 796 sampler entries a frame and
      // 380 draws refused). Tables live in the device's persistent sampler region, shared across frames.
      uint32_t count = 0;
      for (const ShaderSampler &sm : s->samplers)
      {
        count = std::max(count, sm.index + 1);
      }
      D3D12_SAMPLER_DESC descs[kSamplerTableSize] = {};
      bool used[kSamplerTableSize] = {};
      for (const ShaderSampler &sm : s->samplers)
      {
        if (sm.index < kSamplerTableSize)
        {
          const uint8_t *fetch = r.fetch_be + sm.slot * shadow::dev::kFetchConstantBytes;
          descs[sm.index] = GetSampler(fetch, sm.code);
          if (int(sm.slot) == planar_slot)
          {
            // (path tracing) the traced reflection view of the water has averaged smaller levels: far ripples read those
            descs[sm.index].Filter = D3D12_FILTER_ANISOTROPIC;
            descs[sm.index].MaxAnisotropy = 8;
            descs[sm.index].MinLOD = 0.0f;
            descs[sm.index].MaxLOD = 16.0f;
            descs[sm.index].MipLODBias = 0.0f;
          }
          if (jittered)
          {
            const FetchDecoded f = DecodeFetch(fetch);
            if (f.width == 1216 && f.height == 640)
            {
              descs[sm.index].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
              descs[sm.index].MaxAnisotropy = 1;
            }
            else if (int(sm.slot) != planar_slot)
            {
              descs[sm.index].MipLODBias += fx::SceneMipBias();
            }
          }
          used[sm.index] = true;
        }
      }
      count = std::min(count, kSamplerTableSize);
      const uint64_t key = (XXH3_64bits_withSeed(descs, sizeof(D3D12_SAMPLER_DESC) * count, count) ^
                            (XXH3_64bits(used, count) << 1)) | 2u;
      if (g_frame.sampler_tables.Find(key, out))
      {
        ++g_stats.table_reuse;
        return true;
      }
      SamplerTableCache &cache = g_samplers;
      if (auto it = cache.tables.find(key); it != cache.tables.end())
      {
        it->second.last_used = g_frame.frame;
        out = it->second.gpu;
        g_frame.sampler_tables.Insert(key, out);
        ++g_stats.table_reuse;
        return true;
      }
      Descriptor d = dev.AllocPersistentSampler(count);
      if (!d.cpu.ptr && EvictSamplerTables(dev, g_frame.frame))
      {
        d = dev.AllocPersistentSampler(count); // room freed by pdz_native_sampler_evict
      }
      const bool is_persistent = d.cpu.ptr != 0;
      if (!is_persistent)
      {
        ++cache.region_refused;
        d = dev.AllocSampler(count); // persistent region full: per-frame ring
      }
      if (!d.cpu.ptr)
      {
        return false;
      }
      dev.device()->CopyDescriptorsSimple(count, d.cpu, PipelineCache::Get().null_sampler_block(),
                                          D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
      const uint32_t size = dev.sampler_descriptor_size();
      for (const ShaderSampler &sm : s->samplers)
      {
        if (sm.index >= kSamplerTableSize)
        {
          continue;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE dst = d.cpu;
        dst.ptr += SIZE_T(sm.index) * size;
        dev.device()->CreateSampler(&descs[sm.index], dst);
      }
      if (is_persistent)
      {
        SamplerTable t;
        t.gpu = d.gpu;
        t.index = d.index;
        t.count = std::max(count, 1u); // as AllocPersistentSampler counted it
        t.last_used = g_frame.frame;
        cache.tables.emplace(key, t);
      }
      g_frame.sampler_tables.Insert(key, d.gpu);
      out = d.gpu;
      return true;
    }

    // -----------------------------------------------------------------------
    // Geometry upload
    // -----------------------------------------------------------------------
    // pdz_native_geometry_watch (overnight 30-31 Oct): the geometry hash read 30 MB of guest memory per frame at Outpost
    // (3.5 of the record thread's ~11 ms) to find that ~93% of the ranges had not changed. The SDK keeps Xenia's write
    // watches on guest physical memory (Memory::EnablePhysicalMemoryAccessCallbacks: the pages are made read-only in the
    // guest's views; a write by guest code, the kernel's file reads, a Protect / Decommit / Release all run the
    // invalidation callbacks and unprotect the pages). Here each physical page has a generation, raised by our
    // callback for every page it is told about (the callback returns exactly that range, so exactly those pages lose
    // their watch). A cached range found unchanged by its hash for 8 checks in a row (more after each invalidation) is
    // armed: watch enabled, then hashed again, accepted only if no callback touched its pages meanwhile. While its pages'
    // generation sum is the armed one, nothing wrote them: the cached copy is used without reading guest memory.
    // A changed range takes the hash path as before. pdz_native_geometry_watch_verify hashes every skipped range anyway
    // and counts mismatches (expected 0).
    namespace geowatch
    {
      constexpr uint32_t kPhysicalBytes = 0x20000000u, kPages = kPhysicalBytes >> 12;
      std::atomic<uint32_t> g_gen[kPages];
      void *g_handle = nullptr;
      bool g_tried = false;
      // The self-test (once, at the first arm): a write of a byte's own value through the game's view of an armed
      // page must raise that page's generation. If it doesn't, the watch is off for the session (hashing as before).
      bool g_selftest_done = false, g_broken = false;
      std::atomic<uint64_t> g_callbacks{0}, g_pages_invalidated{0};
      uint64_t g_armed_total = 0;
      struct Stats
      {
        uint64_t clean = 0, invalidated = 0, armed = 0, arm_refused = 0, verified = 0, mismatches = 0;
        uint64_t clean_bytes = 0;
      } g_stats;

      std::pair<uint32_t, uint32_t> Callback(void *, uint32_t start, uint32_t length, bool)
      {
        if (length && start < kPhysicalBytes)
        {
          const uint32_t first = start >> 12;
          const uint32_t last = std::min<uint32_t>((uint64_t(start) + length - 1) >> 12, kPages - 1);
          for (uint32_t p = first; p <= last; ++p)
          {
            g_gen[p].fetch_add(1, std::memory_order_acq_rel);
          }
          g_pages_invalidated.fetch_add(last - first + 1, std::memory_order_relaxed);
        }
        g_callbacks.fetch_add(1, std::memory_order_relaxed);
        return {start, length}; // unwatch exactly the pages whose generation was raised
      }

      bool Ready()
      {
        if (!g_tried)
        {
          g_tried = true;
          if (auto *memory = REX_KERNEL_MEMORY())
          {
            g_handle = memory->RegisterPhysicalMemoryInvalidationCallback(Callback, nullptr);
          }
          REXLOG_INFO("pdz_native: geometry watch {}", g_handle ? "on (write watches on the cached vertex / index ranges)"
                                                                 : "unavailable (no guest memory object): hashing as before");
        }
        return g_handle != nullptr && !g_broken;
      }

      // After the first arm: write a byte of the armed range with its own value through the 0xA0000000 view (the one the
      // watch protects, read-only); the access violation must go through the SDK's handler to our callback.
      void SelfTest(uint32_t address, uint32_t bytes)
      {
        g_selftest_done = true;
        auto *memory = REX_KERNEL_MEMORY();
        if (!memory || !bytes)
        {
          return;
        }
        uint8_t *view = memory->virtual_membase() + 0xA0000000u + address;
        MEMORY_BASIC_INFORMATION info{};
        VirtualQuery(view, &info, sizeof(info));
        const uint32_t page = address >> 12;
        const uint32_t before = g_gen[page].load(std::memory_order_acquire);
        volatile uint8_t *p = view;
        const uint8_t value = *p;
        *p = value; // faults on a watched page: the handler runs the callbacks, unprotects, and the write completes
        const uint32_t after = g_gen[page].load(std::memory_order_acquire);
        if (after != before)
        {
          REXLOG_INFO("pdz_native: geometry watch self-test passed: a write to an armed page (physical {:08X}, view "
                      "protection {:#x}) raised its generation {} -> {}",
                      address, uint32_t(info.Protect), before, after);
        }
        else
        {
          g_broken = true;
          REXLOG_WARN("pdz_native: geometry watch self-test FAILED: a write to an armed page (physical {:08X}, view "
                      "protection {:#x}) raised no callback: the watch is off for this session, hashing as before",
                      address, uint32_t(info.Protect));
        }
      }

      uint64_t GenSum(uint32_t address, uint32_t bytes)
      {
        const uint32_t first = address >> 12, last = (address + bytes - 1) >> 12;
        uint64_t sum = 0;
        for (uint32_t p = first; p <= last; ++p)
        {
          sum += g_gen[p].load(std::memory_order_acquire);
        }
        return sum;
      }

      void Arm(uint32_t address, uint32_t bytes)
      {
        if (auto *memory = REX_KERNEL_MEMORY())
        {
          memory->EnablePhysicalMemoryAccessCallbacks(address, bytes, true, false);
        }
      }

      uint32_t StableNeeded(const GeometryEntry &e) { return 8u << std::min<uint32_t>(e.invalidations, 6); }
    } // namespace geowatch

    void LogWatchStats(uint64_t frames)
    {
      geowatch::Stats &w = geowatch::g_stats;
      const double f = double(std::max<uint64_t>(frames, 1));
      if (REXCVAR_GET(pdz_native_geometry_watch))
      {
        REXLOG_INFO("pdz_native: geometry watch ({} frames): used without a hash {:.0f} ranges / {:.0f} KB per frame, "
                    "invalidated {:.1f}, armed {:.1f}, arm refused {:.1f} per frame; run totals: armed {}, callbacks {}, "
                    "pages invalidated {}; verify {}: checked {} mismatches {}",
                    frames, w.clean / f, double(w.clean_bytes) / 1024.0 / f, w.invalidated / f, w.armed / f,
                    w.arm_refused / f, geowatch::g_armed_total, geowatch::g_callbacks.load(),
                    geowatch::g_pages_invalidated.load(),
                    REXCVAR_GET(pdz_native_geometry_watch_verify) ? "on" : "off", w.verified, w.mismatches);
      }
      w = geowatch::Stats{};
      if (g_geometry.vram_chunks())
      {
        REXLOG_INFO("pdz_native: geometry in video memory (pdz_native_geometry_vram): {} chunk(s) with a copy there; "
                    "ranges bound from video memory {} / from system memory {} (new this frame, or no copy) so far; "
                    "{} copy command(s), {} KB copied so far",
                    g_geometry.vram_chunks(), g_geometry.vram_binds(), g_geometry.upload_binds(),
                    g_geometry.vram_copies(), g_geometry.vram_copied_bytes() / 1024);
      }
    }

    // Primitive reset of an indexed draw (REVIEW.md 9, the SDK primitive processor's handling; native_pipeline.h
    // DecodePrimitiveReset has the rules). Strips keep their index format with the reset value rewritten to all ones
    // (0xFFFF / 0xFFFFFFFF) and IBStripCutValue set in the PSO; a 16-bit strip whose reset value is not 0xFFFF while
    // 0xFFFF is also a real vertex index goes up as 32-bit indices (`widen`); fans split into separate fans in the
    // expansion. Reset indices never count towards the uploaded vertex range.
    struct IndexReset
    {
      bool enabled = false;
      bool index32 = false;
      bool widen = false;
      uint32_t index = 0; // the guest reset value: whole 16-bit index, or the low 24 bits of a 32-bit one
      D3D12_INDEX_BUFFER_STRIP_CUT_VALUE cut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;

      bool Is(uint32_t v) const { return enabled && (index32 ? (v & 0x00FFFFFFu) : v) == index; }
    };
    constexpr uint32_t kResetMarker = 0xFFFFFFFFu; // reset indices in the swapped scratch (fans, widened strips)

    // Cached copy of `bytes` guest bytes at host pointer `src` (keyed by the guest address), swapped per
    // `endian`. For index buffers (`indices16`) the swap also scans the index range into the entry. `reset`
    // (strips with primitive reset on): reset indices become all ones and stay out of the range.
    bool UploadRange(NativeDevice &dev, uint32_t guest_address, const uint8_t *src, uint32_t bytes, uint32_t endian,
                     uint32_t index_size, D3D12_GPU_VIRTUAL_ADDRESS &gpu, uint32_t *min_index, uint32_t *max_index,
                     bool is_vertex, const IndexReset *reset = nullptr)
    {
      // A reset copy has its own key (bit 29: bytes stay below 2^26) and the reset value salts the content hash.
      const bool cut = reset && reset->enabled && index_size != 0;
      const uint64_t key = (uint64_t(guest_address) << 32) | bytes | (index_size == 2 ? 0x80000000u : 0u) |
                           (index_size == 4 ? 0x40000000u : 0u) | (cut ? 0x20000000u : 0u);
      // pdz_native_geometry_hash_once: a range an earlier draw of this frame already hashed is not hashed again
      // (the same mesh in the shadow, depth and G-buffer passes). pdz_native_debug_geometry_verify hashes it anyway
      // and, if it changed since, goes on below exactly as with the switch off. A reset copy (cut) is always
      // hashed: its reset value salts the content hash and is not part of the key. The window is the frame, or one
      // pass segment in split screen (pdz_native_split_geometry: player 2's pass hashes again what player 1's checked).
      const uint64_t stamp = g_split.geometry_stamp;
      if (REXCVAR_GET(pdz_native_geometry_hash_once) && !cut)
      {
        if (GeometryEntry *e = g_geometry.FindChecked(key, stamp))
        {
          if (!REXCVAR_GET(pdz_native_debug_geometry_verify) || CountedSampleHash(src, bytes, stamp) == e->content_hash)
          {
            ++g_perf.hash_skips;
            gpu = g_geometry.Gpu(*e);
            if (min_index) *min_index = e->min_index;
            if (max_index) *max_index = e->max_index;
            if (is_vertex) ++g_stats.vertex_cache_hits; else ++g_stats.index_cache_hits;
            return true;
          }
          ++g_perf.verify_changes;
        }
      }
      // pdz_native_geometry_watch: an armed range whose pages nobody wrote since: its copy, no hash.
      const bool watch = REXCVAR_GET(pdz_native_geometry_watch) && !cut && bytes &&
                         uint64_t(guest_address) + bytes <= geowatch::kPhysicalBytes && geowatch::Ready();
      if (watch)
      {
        if (GeometryEntry *e = g_geometry.FindKey(key))
        {
          if (e->armed)
          {
            if (geowatch::GenSum(guest_address, bytes) == e->armed_gen)
            {
              if (REXCVAR_GET(pdz_native_geometry_watch_verify))
              {
                ++geowatch::g_stats.verified;
                if (CountedSampleHash(src, bytes, stamp) != e->content_hash && geowatch::g_stats.mismatches++ < 8)
                {
                  REXLOG_WARN("pdz_native: geometry watch verify: range {:08X} ({} bytes) changed without a watch "
                              "callback (mismatch #{})",
                              guest_address, bytes, geowatch::g_stats.mismatches);
                }
              }
              g_geometry.Touch(*e, g_frame.frame, stamp);
              ++geowatch::g_stats.clean;
              geowatch::g_stats.clean_bytes += bytes;
              gpu = g_geometry.Gpu(*e);
              if (min_index) *min_index = e->min_index;
              if (max_index) *max_index = e->max_index;
              if (is_vertex) ++g_stats.vertex_cache_hits; else ++g_stats.index_cache_hits;
              return true;
            }
            e->armed = false; // written since (its pages are unwatched now): hashed below
            e->stable = 0;
            e->invalidations = uint8_t(std::min(255, e->invalidations + 1));
            ++geowatch::g_stats.invalidated;
          }
        }
      }
      // Sun 22 Nov night (audit): a range the guest decommitted since the draw was queued skips this draw instead of
      // ending the process (the first and last byte read under the texture upload's guard; no system call).
      if (!GuardedRangeTouch(src, bytes))
      {
        static std::atomic<uint32_t> unreadable{0};
        if (unreadable.fetch_add(1, std::memory_order_relaxed) < 8)
        {
          REXLOG_INFO("pdz_native: {} range {:08X} ({} bytes) not readable at the draw: the draw is skipped "
                      "(pdz_native_texture_guarded_read)",
                      is_vertex ? "vertex" : "index", guest_address, bytes);
        }
        return false;
      }
      const uint64_t content =
          CountedSampleHash(src, bytes, stamp) ^ (cut ? (uint64_t(reset->index) + 1) * 0x9E3779B97F4A7C15ull : 0ull);
      uint32_t chunk = 0;
      if (GeometryEntry *e = g_geometry.Find(key, content, g_frame.frame, stamp, chunk))
      {
        if (watch && ++e->stable >= geowatch::StableNeeded(*e))
        {
          // Arm: watch first, then the bytes again; armed only if no callback touched these pages meanwhile (a write
          // after the watch was enabled always raises a generation).
          const uint64_t before = geowatch::GenSum(guest_address, bytes);
          geowatch::Arm(guest_address, bytes);
          const uint64_t again = CountedSampleHash(src, bytes, stamp);
          const uint64_t after = geowatch::GenSum(guest_address, bytes);
          if (before == after && again == content)
          {
            e->armed = true;
            e->armed_gen = after;
            ++geowatch::g_stats.armed;
            ++geowatch::g_armed_total;
            if (!geowatch::g_selftest_done)
            {
              geowatch::SelfTest(guest_address, bytes); // invalidates this entry's arm on success (hashed next time)
            }
          }
          else
          {
            e->stable = 0;
            ++geowatch::g_stats.arm_refused;
          }
        }
        gpu = g_geometry.Gpu(*e);
        if (min_index) *min_index = e->min_index;
        if (max_index) *max_index = e->max_index;
        if (is_vertex) ++g_stats.vertex_cache_hits; else ++g_stats.index_cache_hits;
        return true;
      }
      GeometryEntry *entry = nullptr;
      uint8_t *dst = g_geometry.Insert(key, bytes, content, g_frame.frame, stamp, &entry);
      D3D12_GPU_VIRTUAL_ADDRESS dst_gpu = 0;
      if (dst)
      {
        dst_gpu = entry->gpu;
      }
      else
      {
        UploadSlice slice = dev.Upload(bytes, 16);
        if (!slice.cpu)
        {
          return false;
        }
        dst = static_cast<uint8_t *>(slice.cpu);
        dst_gpu = slice.gpu;
        ++g_stats.uncached_fallbacks;
      }
      uint32_t lo = 0xFFFFFFFFu, hi = 0;
      if (index_size == 4)
      {
        const uint32_t count = bytes / 4;
        for (uint32_t i = 0; i < count; ++i)
        {
          const uint32_t v = (uint32_t(src[4 * i]) << 24) | (uint32_t(src[4 * i + 1]) << 16) |
                             (uint32_t(src[4 * i + 2]) << 8) | src[4 * i + 3];
          if (cut && reset->Is(v))
          {
            std::memcpy(dst + 4 * i, &kResetMarker, 4); // low 24 bits matched: exactly 0xFFFFFFFF for the host
            continue;
          }
          std::memcpy(dst + 4 * i, &v, 4);
          lo = std::min<uint32_t>(lo, v);
          hi = std::max<uint32_t>(hi, v);
        }
        if (count == 0)
        {
          lo = 0;
        }
      }
      else if (index_size == 2)
      {
        const uint32_t count = bytes / 2;
        for (uint32_t i = 0; i < count; ++i)
        {
          const uint16_t v = uint16_t((uint16_t(src[2 * i]) << 8) | src[2 * i + 1]);
          if (cut && reset->Is(v))
          {
            const uint16_t all_ones = 0xFFFFu; // the caller made sure 0xFFFF is no real index here
            std::memcpy(dst + 2 * i, &all_ones, 2);
            continue;
          }
          std::memcpy(dst + 2 * i, &v, 2);
          lo = std::min<uint32_t>(lo, v);
          hi = std::max<uint32_t>(hi, v);
        }
        if (count == 0)
        {
          lo = 0;
        }
      }
      else
      {
        SwapCopy(dst, src, bytes, endian);
      }
      if (cut && lo > hi)
      {
        lo = hi = 0; // reset indices only: nothing is drawn (every primitive is cut)
      }
      if (entry)
      {
        entry->min_index = lo;
        entry->max_index = hi;
      }
      if (min_index) *min_index = lo;
      if (max_index) *max_index = hi;
      gpu = dst_gpu;
      if (is_vertex)
      {
        ++g_stats.vertex_uploads;
        g_stats.vertex_bytes += bytes;
      }
      else
      {
        ++g_stats.index_uploads;
      }
      return true;
    }

    // Rewrites QUADLIST / TRIANGLEFAN into a 32-bit triangle-list index buffer in frame upload memory.
    // `src16` = the swapped 16-bit source indices (nullptr = implicit 0..n-1); `count` = source indices.
    // `reset` (TRIANGLEFAN with primitive reset on): kResetMarker entries end a fan and the next index starts a new
    // one, as the SDK's GetMultiPrimitiveHostIndexCountAndRanges + TriangleFanToList (QUADLIST never resets).
    bool ExpandIndices(NativeDevice &dev, uint32_t prim, const uint32_t *src16, uint32_t count, uint32_t vertex_offset,
                       D3D12_GPU_VIRTUAL_ADDRESS &gpu, uint32_t &out_count, bool reset = false)
    {
      const bool quads = prim == uint32_t(xenos::PrimitiveType::kQuadList);
      const bool split = reset && !quads && src16;
      out_count = quads ? (count / 4) * 6 : (count >= 3 ? (count - 2) * 3 : 0);
      if (split)
      {
        out_count = 0;
        for (uint32_t s = 0; s < count;)
        {
          uint32_t e = s;
          while (e < count && src16[e] != kResetMarker) ++e;
          out_count += e - s >= 3 ? (e - s - 2) * 3 : 0;
          s = e + 1;
        }
      }
      if (!out_count)
      {
        return false;
      }
      UploadSlice slice = dev.Upload(out_count * 4, 16);
      if (!slice.cpu)
      {
        return false;
      }
      uint32_t *dst = static_cast<uint32_t *>(slice.cpu);
      auto at = [&](uint32_t i) -> uint32_t { return (src16 ? uint32_t(src16[i]) : i) + vertex_offset; };
      uint32_t o = 0;
      if (quads)
      {
        for (uint32_t q = 0; q + 4 <= count; q += 4)
        {
          dst[o++] = at(q);
          dst[o++] = at(q + 1);
          dst[o++] = at(q + 2);
          dst[o++] = at(q);
          dst[o++] = at(q + 2);
          dst[o++] = at(q + 3);
        }
      }
      else if (split)
      {
        for (uint32_t s = 0; s < count;)
        {
          uint32_t e = s;
          while (e < count && src16[e] != kResetMarker) ++e;
          for (uint32_t i = s + 1; i + 1 < e; ++i)
          {
            dst[o++] = at(s);
            dst[o++] = at(i);
            dst[o++] = at(i + 1);
          }
          s = e + 1;
        }
      }
      else
      {
        for (uint32_t i = 1; i + 1 < count; ++i)
        {
          dst[o++] = at(0);
          dst[o++] = at(i);
          dst[o++] = at(i + 1);
        }
      }
      gpu = slice.gpu;
      return true;
    }

    // The primitive reset of an indexed draw (IndexReset above), decided before the PSO lookup because the strip
    // cut value is part of the PSO. Disabled = the draw goes exactly as without primitive reset handling.
    IndexReset ResolveIndexReset(uint8_t *base, const shadow::DrawRecord &r, const DrawArgs &args)
    {
      IndexReset out;
      if (args.indexed && args.user_indices)
      {
        // DrawIndexedVerticesUP: format from the argument; the indices always go up as 32-bit ones (IssueDraw), so
        // a strip's reset index becomes 0xFFFFFFFF (kResetMarker) with that cut value; fans split in the expansion.
        const PrimitiveReset pr = DecodePrimitiveReset(r, args.prim, args.index32);
        if (pr.enabled)
        {
          out.enabled = true;
          out.index32 = args.index32;
          out.index = pr.index;
          if (!TopologyFor(args.prim).expand)
          {
            out.cut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
          }
        }
        return out;
      }
      if (!args.indexed || !shadow::IsGuestPointer(r.index_buffer))
      {
        return out; // non-indexed draws have no reset index; a bad index buffer object is skipped later
      }
      const bool index32 = (view::Load32(base, r.index_buffer + 0) & 0x80000000u) != 0; // as IssueDraw
      const PrimitiveReset pr = DecodePrimitiveReset(r, args.prim, index32);
      if (!pr.enabled)
      {
        return out;
      }
      out.enabled = true;
      out.index32 = index32;
      out.index = pr.index;
      if (TopologyFor(args.prim).expand)
      {
        return out; // TRIANGLEFAN: split into separate fans by the expansion, no host strip cut
      }
      if (index32)
      {
        out.cut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
        return out;
      }
      out.cut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF;
      if (pr.index != 0xFFFFu)
      {
        // The reset value is rewritten to 0xFFFF, unless 0xFFFF is also a real vertex index of this draw: then the
        // indices go up as 32-bit ones with 0xFFFFFFFF for the reset (the SDK's Get16BitResetIndexUsage /
        // ReplaceResetIndex16To24).
        const uint32_t ib_base = view::Load32(base, r.index_buffer + shadow::dev::kVbBase) & 0x1FFFFFFEu;
        const uint8_t *src = PhysPtr(ib_base + args.start_index * 2u);
        // Sun 22 Nov night (audit): the scan stays inside the 512 MB physical view, as IssueDraw's
        // kPastPhysicalMemory bound (such a draw is skipped there anyway), and reads only a range still there.
        if (src && args.index_count <= kMaxDrawVertices * 3 &&
            uint64_t(ib_base) + (uint64_t(args.start_index) + args.index_count) * 2u <= 0x20000000ull &&
            GuardedRangeTouch(src, args.index_count * 2u))
        {
          for (uint32_t i = 0; i < args.index_count; ++i)
          {
            if (src[2 * i] == 0xFF && src[2 * i + 1] == 0xFF)
            {
              out.widen = true;
              out.cut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
              break;
            }
          }
        }
      }
      return out;
    }

    // -----------------------------------------------------------------------
    // The draw
    // -----------------------------------------------------------------------
    // pdz_native_log_up_fans: the uploaded (swapped) vertices 0, 1, 2, n/2 and n-1 of a long UP fan / strip, up to 9
    // floats each, and the VS c0..c3 it is transformed by (radar disc drawn as spikes in Rooftops, logs 088 / 089).
    void LogUpVertices(const shadow::DrawRecord &r, const DrawArgs &args, const uint8_t *data, uint32_t bytes,
                       const uint8_t *dev_ptr)
    {
      static uint32_t logged = 0;
      const int32_t limit = REXCVAR_GET(pdz_native_log_up_fans);
      const bool long_prim = args.prim == uint32_t(xenos::PrimitiveType::kTriangleFan) ||
                             args.prim == uint32_t(xenos::PrimitiveType::kTriangleStrip);
      if (limit <= 0 || logged >= uint32_t(limit) || !long_prim || args.vertex_count <= 8 || !args.stride)
      {
        return;
      }
      ++logged;
      std::string s;
      const uint32_t picks[5] = {0, 1, 2, args.vertex_count / 2, args.vertex_count - 1};
      for (uint32_t v : picks)
      {
        if (uint64_t(v + 1) * args.stride > bytes)
        {
          continue;
        }
        s += " | v" + std::to_string(v) + ":";
        const uint32_t floats = std::min<uint32_t>(args.stride / 4, 9);
        for (uint32_t i = 0; i < floats; ++i)
        {
          float f = 0.0f;
          std::memcpy(&f, data + v * args.stride + 4 * i, 4);
          char buf[24];
          std::snprintf(buf, sizeof(buf), " %.4g", f);
          s += buf;
        }
      }
      std::string cs;
      if (dev_ptr)
      {
        for (uint32_t i = 0; i < 16; ++i)
        {
          const uint8_t *p = dev_ptr + shadow::dev::kVsAluConstants + 4 * i;
          const uint32_t bits = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
          float f = 0.0f;
          std::memcpy(&f, &bits, 4);
          char buf[24];
          std::snprintf(buf, sizeof(buf), "%s%.4g", (i % 4) ? " " : (i ? " / " : ""), f);
          cs += buf;
        }
      }
      REXLOG_INFO("pdz_native: UP {} #{} caller {:08X} prim {} count {} stride {} data {:08X} | VS c0..c3 {}{}",
                  DrawKindName(r.kind), r.sequence, r.caller, args.prim, args.vertex_count, args.stride, args.data, cs,
                  s);
    }

    const char *HostTopologyName(D3D_PRIMITIVE_TOPOLOGY t)
    {
      switch (t)
      {
      case D3D_PRIMITIVE_TOPOLOGY_POINTLIST: return "POINTLIST";
      case D3D_PRIMITIVE_TOPOLOGY_LINELIST: return "LINELIST";
      case D3D_PRIMITIVE_TOPOLOGY_LINESTRIP: return "LINESTRIP";
      case D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST: return "TRIANGLELIST";
      case D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: return "TRIANGLESTRIP";
      default: return "other";
      }
    }

    // The host topology and the QUADLIST / TRIANGLEFAN expansion of this draw. The PSO key holds the topology type
    // (triangle / line / point), the point and rectangle-list GS bits and the strip cut, not the primitive type
    // (as the SDK's PipelinePrimitiveTopologyType), so TRIANGLELIST, TRIANGLESTRIP (no strip cut), TRIANGLEFAN and
    // QUADLIST draws with the same shaders and state share one PSO, and Pipeline::topology is that of the draw
    // that created it. Read from there (before pdz_native_draw_topology), a TRIANGLESTRIP on a QUADLIST / FAN PSO
    // was expanded as a fan around its vertex 0 (the Rooftops radar rings: 122-vertex UP strips drawn as 360-index
    // fans of spikes, log 116 frame trace), a FAN / QUADLIST on a strip PSO went unexpanded, a list on a strip PSO
    // was drawn as a strip. The SDK sets the host topology per draw from the primitive processor's
    // host_primitive_type (D3D12CommandProcessor::IssueDraw, SetPrimitiveTopology).
    Topology DrawTopology(const shadow::DrawRecord &r, const DrawArgs &args, const Pipeline &pipe)
    {
      const Topology own = TopologyFor(args.prim);
      if (own.topology == pipe.topology.topology && own.expand == pipe.topology.expand)
      {
        return own;
      }
      const bool use_own = REXCVAR_GET(pdz_native_draw_topology);
      ++g_stats.topology_differs;
      // The first draw of each (caller, primitive type) is logged, 16 at most: the call sites this changes.
      static uint32_t seen_caller[16] = {};
      static uint32_t seen_prim[16] = {};
      static uint32_t seen_count = 0;
      bool fresh = seen_count < 16;
      for (uint32_t i = 0; fresh && i < seen_count; ++i)
      {
        fresh = seen_caller[i] != r.caller || seen_prim[i] != args.prim;
      }
      if (fresh)
      {
        seen_caller[seen_count] = r.caller;
        seen_prim[seen_count] = args.prim;
        ++seen_count;
        REXLOG_INFO("pdz_native: draw topology: {} draw #{} f{} caller {:08X} prim {} count {} shares a PSO created "
                    "for {}{}; drawn as {}{} (pdz_native_draw_topology {})",
                    DrawKindName(r.kind), r.sequence, r.frame, r.caller, args.prim,
                    args.indexed ? args.index_count : args.vertex_count, HostTopologyName(pipe.topology.topology),
                    pipe.topology.expand ? " (expanded)" : "",
                    HostTopologyName(use_own ? own.topology : pipe.topology.topology),
                    (use_own ? own.expand : pipe.topology.expand) ? " (expanded)" : "", use_own ? "on" : "off");
      }
      return use_own ? own : pipe.topology;
    }

    bool IssueDraw(uint8_t *base, const shadow::DrawRecord &r, const DrawArgs &args,
                   const uint8_t *device_override = nullptr)
    {
      NativeDevice *devp = NativeDevice::Get();
      if (!devp || !EnsureFrame() || !devp->in_frame() || !devp->list())
      {
        ++g_stats.skipped_off;
        return false;
      }
      NativeDevice &dev = *devp;
      if (dev.frame_index() != g_frame.frame)
      {
        NewFrame(dev.frame_index());
      }
      // D3D flushed this draw's constants whether or not it is issued below: a draw skipped before the upload must
      // not leave a reusable buffer that predates its changes (review finding 3).
      if (r.dirty[0] != 0)
      {
        g_frame.vs_cb = 0;
      }
      if (r.dirty[1] != 0)
      {
        g_frame.ps_cb = 0;
      }
      PipelineCache &pipelines = PipelineCache::Get();
      if (!pipelines.ready() && !pipelines.Init())
      {
        ++g_stats.skipped_off;
        return false;
      }
      if (r.tiling_flag == 0xFF || !shadow::IsGuestPointer(r.device))
      {
        ++g_stats.skipped_off;
        return false;
      }

      // Shaders.
      ShaderCache &shaders = ShaderCache::Get();
      // No pixel shader set = a depth-only draw (z prepass, shadow maps): drawn without a PS stage. Shader objects
      // the Create hooks never saw are read from the D3D object (shadow::FindOrReadShader).
      const shadow::ShaderEntry *ps_entry = r.pixel_shader ? shadow::FindOrReadShader(base, r.pixel_shader, false) : nullptr;
      const shadow::ShaderEntry *vs_entry = r.vertex_shader ? shadow::FindOrReadShader(base, r.vertex_shader, true) : nullptr;
      const NativeShader *ps = r.pixel_shader ? shaders.FindPixel(base, ps_entry) : shaders.NullPixel();
      const NativeShader *vs = shaders.FindVertex(base, r.vertex_shader, r.vertex_decl, vs_entry, &r);
      if (!r.pixel_shader)
      {
        ++g_stats.null_ps_draws;
      }
      if (!vs || !ps)
      {
        if (!ps)
        {
          ++(ps_entry ? g_stats.miss_ps_cache : g_stats.miss_ps_object);
        }
        if (!vs)
        {
          ++(vs_entry ? g_stats.miss_vs_cache : g_stats.miss_vs_object);
        }
        ++g_stats.skipped_shader;
        g_frame.shader_miss = true;
        return false;
      }
      // The effects lab (off = one test): right before Rare's sun / ambient draw, the AO / contact pass and the copies
      // of its depth and normals (native_fx_Tue01Dec.h).
      // (Fri 4 Dec, part 4) The game can show a second camera in a small inset: a second light pass in the frame, in a
      // smaller viewport. The traced light is the main view's: the inset's pass stays Rare's own.
      static thread_local bool s_inset_pass = false;
      static uint64_t g_fx_rebuild_frame = 0; // (Wed 9 Dec 13:20, TRACK B) the frame Rare's see-through depth rebuild was last drawn in
      // (Sat 5 Dec, night) the inset traced (pdz_pt_inset_Sat05Dec): its state stays the inset's through its light pass
      static thread_local bool s_inset_traced = false;
      static thread_local int s_inset_after_log = 0;
      static thread_local bool s_inset_after_note = false; // the first draw after the inset's light pass: where its picture is
      static thread_local uint32_t s_inset_after_said = 0;
      s_inset_traced = s_inset_traced && fx::InsetActive(); // (ended by a resolve or the scene's picture pass)
      // (the light volumes' marking draws between the lights, program 0, belong to the pass)
      if (s_inset_traced && ps->hash != 0 && !(fx::IsAmbientShader(ps->hash) || fx::IsLightShader(ps->hash)))
      {
        if (pt::LogOn())
        {
          // (Sat 5 Dec, night, testing) what ends the inset's light pass
          static std::vector<uint64_t> s_enders;
          if (s_enders.size() < 12 && std::find(s_enders.begin(), s_enders.end(), ps->hash) == s_enders.end())
          {
            s_enders.push_back(ps->hash);
            REXLOG_INFO("pdz_pt_full: the inset's traced light pass ended by program {:016X} (vertex program {:016X}), draw {}", ps->hash,
                        vs ? vs->hash : 0ull, r.sequence);
          }
        }
        fx::InsetComposite(dev);
        s_inset_after_log = pt::LogOn() ? 8 : 0; // (testing) the draws after the inset's light pass
        s_inset_after_note = true;
        fx::InsetEnd(dev);
        s_inset_traced = false;
      }
      if (pt::FullOn() && fx::IsAmbientShader(ps->hash))
      {
        if (s_inset_traced)
        {
          fx::InsetEnd(dev); // (a light pass of its own)
          s_inset_traced = false;
        }
        HostViewport hv_pass;
        ComputeHostViewport(r, 1.0f, false, hv_pass);
        const float fw = float(DecodeFetch(r.fetch_be).width), fh = float(DecodeFetch(r.fetch_be).height);
        // (Sun 6 Dec) bars above and below only (the whole width): the main view, its camera covering the part between them
        const bool letterbox = pt::LetterboxOn() && hv_pass.viewport.Width >= 0.9f * fw && hv_pass.viewport.Height < fh - 0.5f && fw > 0.0f && fh > 0.0f &&
                               hv_pass.viewport.TopLeftY > 0.5f && hv_pass.viewport.TopLeftY + hv_pass.viewport.Height < fh - 0.5f &&
                               hv_pass.viewport.Height > 0.6f * fh && // (bars on both sides: not a half of a split screen)
                               // (Sun 20 Dec) room at the sides too = Rare shrinking its view (the zip wire, from its first frame on): not bars
                               !(pt::SmallViewOn() && hv_pass.viewport.TopLeftX > 0.25f && hv_pass.viewport.TopLeftX + hv_pass.viewport.Width < fw - 0.25f);
        // (Sat 19 Dec night, item C: pdz_pt_small_view_Sat19Dec) the frame's FIRST light pass in a view with room on all four sides: Rare
        // has shrunk its one view into a frame (the zip wire). The main view then, traced and steadied inside its rectangle. (A kill's
        // inset comes after the whole view's own light pass; a split screen's parts touch the picture's edges.)
        static thread_local uint64_t s_pass_frame = ~0ull;
        const bool first_pass = s_pass_frame != dev.frame_index();
        s_pass_frame = dev.frame_index();
        const D3D12_VIEWPORT &pv = hv_pass.viewport;
        const bool small_view = pt::SmallViewOn() && !letterbox && first_pass && fw > 0.0f && fh > 0.0f && pv.Width > 0.2f * fw && pv.Height > 0.2f * fh &&
                                pv.TopLeftX > 0.25f && pv.TopLeftY > 0.25f && pv.TopLeftX + pv.Width < fw - 0.25f && pv.TopLeftY + pv.Height < fh - 0.25f &&
                                (SmallView() || (pv.Width > 0.9f * fw && pv.Height > 0.9f * fh)); // (Sun 20 Dec) it shrinks FROM the whole picture (a menu's small view does not)
        if (first_pass)
        {
          if (small_view && !SmallView())
          {
            REXLOG_INFO("pdz_pt_full: Rare shrank its view: {:.1f} {:.1f} {:.1f}x{:.1f} of {:.0f}x{:.0f} traced as the main view (frame {})", pv.TopLeftX,
                        pv.TopLeftY, pv.Width, pv.Height, fw, fh, dev.frame_index());
          }
          g_small_view_frame = small_view ? dev.frame_index() : ~0ull;
        }
        s_inset_pass = !letterbox && !small_view && (hv_pass.viewport.Width < 0.9f * fw || hv_pass.viewport.Height < 0.9f * fh);
        if (!s_inset_pass)
        {
          if (letterbox || small_view)
          {
            fxrt::SetViewportUv(hv_pass.viewport.TopLeftX / fw, hv_pass.viewport.TopLeftY / fh, hv_pass.viewport.Width / fw, hv_pass.viewport.Height / fh);
            fxrt::SetViewportBase(uint32_t(fw), uint32_t(fh));
          }
          else
          {
            fxrt::SetViewportUv(0.0f, 0.0f, 1.0f, 1.0f);
          }
          if (letterbox && pt::LogOn())
          {
            static uint32_t s_lb = 0;
            if (s_lb++ % 600 == 0)
            {
              REXLOG_INFO("pdz_pt_full: a letterboxed picture traced as the main view: viewport {:.0f} {:.0f} {:.0f}x{:.0f} of {:.0f}x{:.0f} ({} so far)",
                          hv_pass.viewport.TopLeftX, hv_pass.viewport.TopLeftY, hv_pass.viewport.Width, hv_pass.viewport.Height, fw, fh, s_lb);
            }
          }
        }
        if (pt::LogOn())
        {
          // (Sat 5 Dec, night, testing) every kind of light pass met: its source size and viewport
          static std::vector<uint64_t> s_kinds;
          const FetchDecoded fk = DecodeFetch(r.fetch_be);
          const uint64_t kind = (uint64_t(fk.width) << 48) | (uint64_t(fk.height) << 32) | (uint64_t(uint32_t(hv_pass.viewport.Width)) << 16) |
                                uint64_t(uint32_t(hv_pass.viewport.Height) & 0xFFFFu);
          const bool full_width = std::fabs(hv_pass.viewport.Width - float(fk.width)) < 2.0f && fk.width == 1216; // (letterbox bars)
          if ((!full_width || s_kinds.empty()) && s_kinds.size() < 48 && std::find(s_kinds.begin(), s_kinds.end(), kind) == s_kinds.end())
          {
            s_kinds.push_back(kind);
            REXLOG_INFO("pdz_pt_full: a light pass of a new kind: source {:08X} {}x{}, viewport {:.0f} {:.0f} {:.0f}x{:.0f}, program {:016X}, frame {}",
                        fk.base_address, fk.width, fk.height, hv_pass.viewport.TopLeftX, hv_pass.viewport.TopLeftY, hv_pass.viewport.Width,
                        hv_pass.viewport.Height, ps->hash, dev.frame_index());
          }
        }
        if (s_inset_pass && pt::LogOn())
        {
          static uint32_t s_said = 0;
          const pt::ViewMatrix v = pt::ViewMatrixFor(r.sequence);
          if (v.have && (s_said++ % 600) == 0)
          {
            const auto w = [&](int i) { return -(v.rot[i] * v.pos[0] + v.rot[3 + i] * v.pos[1] + v.rot[6 + i] * v.pos[2]); };
            REXLOG_INFO("pdz_pt_full: an inset camera at ({:.0f} {:.0f} {:.0f}), looking ({:.2f} {:.2f} {:.2f})", w(0), w(1), w(2), -v.rot[6], -v.rot[7], -v.rot[8]);
          }
          fx::NoteInsetPass(dev, r, hv_pass.viewport.TopLeftX, hv_pass.viewport.TopLeftY, hv_pass.viewport.Width, hv_pass.viewport.Height);
        }
        // (a true inset: a corner of the picture, not letterbox bars)
        if (s_inset_pass && pt::InsetOn() && hv_pass.viewport.Width < 0.9f * float(DecodeFetch(r.fetch_be).width))
        {
          if (const uint8_t *dpi = view::Ptr(base, r.device, shadow::dev::kDeviceSize))
          {
            s_inset_traced = fx::InsetBegin(dev, r, ps->hash, dpi + shadow::dev::kPsAluConstants, hv_pass.viewport.TopLeftX, hv_pass.viewport.TopLeftY,
                                            hv_pass.viewport.Width, hv_pass.viewport.Height);
          }
        }
      }
      const bool inset_light = s_inset_pass && pt::FullOn() && !s_inset_traced && (fx::IsAmbientShader(ps->hash) || fx::IsLightShader(ps->hash));
      if (inset_light && fx::IsLightShader(ps->hash) && pt::InsetOn() && pt::LogOn())
      {
        fx::NoteInsetFallback(dev);
      }
      if (fx::IsAmbientShader(ps->hash) && pt::FullOn()) // (Sun 6 Dec, smoke check) which of Rare's two sun programs ran
      {
        pt::NoteSunProgram(ps->hash == fx::kAmbientPatternShader, dev.frame_index());
      }
      // (Sat 19 Dec, snap aim) the depth under a few enemies' points, at the main view's sun / ambient draw (not a split screen's
      // half or an inset), whatever the effects and path tracing are set to; nobody asking = one test
      if (fx::IsAmbientShader(ps->hash) && pdz::snap::DepthWanted())
      {
        HostViewport hv_snap;
        ComputeHostViewport(r, 1.0f, false, hv_snap);
        const float sfw = float(DecodeFetch(r.fetch_be).width), sfh = float(DecodeFetch(r.fetch_be).height);
        pdz::snap::DepthNote(0);
        if (hv_snap.viewport.Width >= 0.9f * sfw && hv_snap.viewport.Height >= 0.9f * sfh)
        {
          if (const uint8_t *dps = view::Ptr(base, r.device, shadow::dev::kDeviceSize))
          {
            fx::SnapAimDepth(dev, r, dps + shadow::dev::kPsAluConstants);
          }
        }
        else
        {
          pdz::snap::DepthNote(1);
        }
      }
      // (Sat 19 Dec, cover round A) the depth at the crosshair for the pop-out's aim point: the main view's sun / ambient draw, with the
      // effects and path tracing on or off (the function itself asks whether the cover rule wants it)
      if (fx::IsAmbientShader(ps->hash) && !inset_light && !s_inset_traced)
      {
        HostViewport hv_cov;
        ComputeHostViewport(r, 1.0f, false, hv_cov);
        if (hv_cov.viewport.Width >= 0.9f * float(DecodeFetch(r.fetch_be).width) && hv_cov.viewport.Height >= 0.9f * float(DecodeFetch(r.fetch_be).height))
        {
          if (const uint8_t *dpc = view::Ptr(base, r.device, shadow::dev::kDeviceSize))
          {
            fx::CoverCrosshairDepth(dev, r, dpc + shadow::dev::kPsAluConstants);
          }
        }
      }
      if (fx::On() && !inset_light && !s_inset_traced && (fx::IsAmbientShader(ps->hash) || fx::IsLightShader(ps->hash)))
      {
        if (const uint8_t *dp = view::Ptr(base, r.device, shadow::dev::kDeviceSize))
        {
          if (fx::IsAmbientShader(ps->hash))
          {
            fx::BeforeAmbientDraw(dev, r, ps->hash, dp + shadow::dev::kPsAluConstants);
          }
          else
          {
            fx::BeforeLightDraw(dev, r, dp + shadow::dev::kPsAluConstants); // RT local-light shadows
          }
        }
      }
      if (r.caller == 0x82600EB4u && fx::On()) // (Fri 4 Dec) Rare's first picture pass: the traced reflections go in before it
      {
        fx::NotePicturePass(dev, r, ps->hash); // (Sat 5 Dec, testing)
        fx::BeforeScenePost(dev, r);
      }
      // (Sat 5 Dec, part 6) Rare's vision filter (the threat detector's tint and outlines) is a picture pass of its own, drawn
      // before that one: the traced reflections go in before it, so the filter tints them like the rest of the picture
      else if (ps->hash == 0x3A499D914A59453Aull && fx::On())
      {
        fx::BeforeVisionPass(dev, r);
      }
      fxrt::g_capture_sequence = r.sequence; // (Tue 15 Dec night, 3.1)
      const int32_t rare_light_off = REXCVAR_GET(pdz_test_rare_light_Thu17Dec);
      if ((rare_light_off & 8) && fx::IsLightShader(ps->hash))
      {
        return false; // (testing) Rare's picture without its placed lights
      }
      shafts::NewPicture(base, dev.frame_index());
      if (shafts::Hide(r, ps->hash, vs ? vs->hash : 0)) // (Sat 19 Dec: pdz_pt_hide_light_shafts_Sat19Dec)
      {
        return false;
      }
      const int32_t skip_draw = drawskip::Skip(ps->hash, r.caller, (r.pt_info & 0x800000u) != 0, pt::IsMaterialProgram(ps->hash)); // (Mon 7 Dec, testing)
      if (skip_draw == 2)
      {
        return false;
      }
      // (Wed 2 Dec) path tracing (off = one test): Rare's material-pass albedo per geometry, the frame's local lights
      if (pt::On() && !inset_light && !s_inset_traced && (fx::IsLightShader(ps->hash) || pt::IsMaterialProgram(ps->hash)))
      {
        if (const uint8_t *dp = view::Ptr(base, r.device, shadow::dev::kDeviceSize))
        {
          if (fx::IsLightShader(ps->hash))
          {
            pt::OnLightDraw(dev, r, ps->hash, dp + shadow::dev::kPsAluConstants);
          }
          else
          {
            pt::OnMaterialDraw(dev, r, ps->hash, dp + shadow::dev::kPsAluConstants, vs ? vs->hash : 0, dp + shadow::dev::kVsAluConstants);
          }
        }
      }
      Lap(kStageShaders);

      // Pass dump (one chosen frame): the previous targets are read back when the bound set changes. Before
      // anything is recorded for this draw (the readback flushes the list).
      if (skip_draw == 1)
      {
        return false;
      }
      passdump::BeforeDraw(base, r.device);
      // Draw dump (pdz_native_draw_dump): the same point; the picked draw's textures and colour target 0 are read back
      // here (flushes). AfterDraw below completes it once the draw is recorded.
      const bool dumped = drawdump::Armed() && drawdump::BeforeDraw(base, r, vs, ps);

      // Targets: the surface layer transitions them and sets them on the list (OMSetRenderTargets).
      Surfaces::Bound bound;
      const uint32_t rt_count = Surfaces::Get().BindTargets(base, r.device, &bound);
      if (rt_count == 0 && !bound.ds)
      {
        ++g_stats.skipped_targets;
        return false;
      }
      TargetFormats tf;
      tf.rt_count = std::min<uint32_t>(rt_count, 4);
      const HostSurface *any_surface = bound.ds;
      for (uint32_t i = 0; i < tf.rt_count; ++i)
      {
        tf.rt[i] = bound.rt[i] ? bound.rt[i]->view_format : DXGI_FORMAT_UNKNOWN; // the RTV format
        if (!any_surface && bound.rt[i])
        {
          any_surface = bound.rt[i];
        }
      }
      // The DSV format (D24_UNORM_S8_UINT / D32_FLOAT_S8X24_UINT); the depth resource itself is TYPELESS.
      tf.ds = bound.ds ? bound.ds->view_format : DXGI_FORMAT_UNKNOWN;
      tf.depth_float24 = bound.ds && bound.ds->depth_format == 1;
      // 7e3 render target 0 (k_2_10_10_10_FLOAT / _AS_16_16_16_16) for the blend variants (native_blend7e3.h).
      if (tf.rt_count && bound.rt[0])
      {
        tf.rt0_7e3 = bound.rt[0]->color_format == 3 || bound.rt[0]->color_format == 12;
        tf.rt0_uav = bound.rt[0]->uav_7e3;
      }
      // (Sun 20 Dec, pdz_pt_small_view_Sat19Dec) while Rare's one view is shrunk: his finished picture (1216x640, its shrunken part new, the
      // last pictures' edges round it) is laid over the whole screen first, then his HUD. Round the view black after the one and before the
      // other, as Rare has it
      if (g_small_view_frame == dev.frame_index() && tf.rt_count && bound.rt[0] && bound.rt[0]->width == 1280 && bound.rt[0]->height == 720)
      {
        static thread_local uint64_t s_picture = ~0ull, s_cleared = ~0ull;
        const FetchDecoded f0 = DecodeFetch(r.fetch_be);
        if (f0.width == 1216 && f0.height == 640)
        {
          s_picture = dev.frame_index();
        }
        else if (s_picture == dev.frame_index() && s_cleared != dev.frame_index())
        {
          s_cleared = dev.frame_index();
          float uv[4];
          fxrt::ViewportUv(uv);
          const float hw = float(bound.rt[0]->host_width), hh = float(bound.rt[0]->host_height);
          const LONG w = LONG(hw), h = LONG(hh), x0 = std::clamp<LONG>(LONG(std::ceil(uv[0] * hw)), 0, w), x1 = std::clamp<LONG>(LONG(std::floor((uv[0] + uv[2]) * hw)), x0, w);
          const LONG y0 = std::clamp<LONG>(LONG(std::ceil(uv[1] * hh)), 0, h), y1 = std::clamp<LONG>(LONG(std::floor((uv[1] + uv[3]) * hh)), y0, h);
          D3D12_RECT off[4];
          UINT n = 0;
          for (const D3D12_RECT q : {D3D12_RECT{0, 0, w, y0}, D3D12_RECT{0, y1, w, h}, D3D12_RECT{0, y0, x0, y1}, D3D12_RECT{x1, y0, w, y1}})
          {
            if (q.right > q.left && q.bottom > q.top)
            {
              off[n++] = q;
            }
          }
          if (n)
          {
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            dev.list()->ClearRenderTargetView(bound.rt[0]->view, black, n, off);
          }
          static uint32_t s_said = 0;
          if (s_said++ < 3)
          {
            REXLOG_INFO("pdz_pt_full: Rare's view is small: black round {} {} - {} {} of the screen's {}x{} before the HUD (ps {:016X}, frame {})", x0, y0, x1, y1, w, h, ps->hash, dev.frame_index());
          }
        }
      }
      // (Mon 7 Dec, pdz_pt_rr_before_transparency_Mon07Dec) Rare's see-through depth rebuild: the picture before its see-through layers
      if (ps->hash == 0x675A96F92D24EC66ull && tf.rt_count && bound.rt[0] && !s_inset_pass)
      {
        g_fx_rebuild_frame = dev.frame_index(); // (Wed 9 Dec 13:20, TRACK B: Rare's see-through layers follow)
      }
      if (ps->hash == 0x675A96F92D24EC66ull && tf.rt_count && bound.rt[0] && !s_inset_pass && pt::BeforeSeeThroughWanted())
      {
        // (Wed 9 Dec, TRACK B: pdz_pt_rr_particles_Wed09Dec) the target bound at this draw is an 8-bit surface, NOT the
        // scene's (dcfx2: 403C1770 format 28 against the 16-bit scene buffer): its mask was the whole lit picture. With the
        // particles' mask: the surface Rare resolves into the scene's picture, through that resolve's own rule
        ColourResolveNote rn;
        HostSurface *scene_src = nullptr;
        if (pt::RrParticlesOn() && fx::SceneResolve(rn) && rn.src_guest)
        {
          scene_src = Surfaces::Get().Lookup(base, rn.src_guest);
        }
        if (scene_src && !scene_src->depth)
        {
          fx::BeforeSeeThroughResolved(dev, *scene_src, rn.exp_scale, rn.source_7e3, rn.source_fixed16);
          // (the copy is a pass of its own: the draw's own targets again, and everything the list had is set anew)
          D3D12_CPU_DESCRIPTOR_HANDLE rtvs[4] = {};
          uint32_t n = 0;
          for (; n < tf.rt_count && n < 4 && bound.rt[n]; ++n)
          {
            Surfaces::Get().Transition(*bound.rt[n], D3D12_RESOURCE_STATE_RENDER_TARGET);
            rtvs[n] = bound.rt[n]->view;
          }
          dev.list()->OMSetRenderTargets(n, rtvs, FALSE, bound.ds ? &bound.ds->view : nullptr);
          Surfaces::Get().ForgetBoundTargets();
          g_frame.root_signature_set = false;
          g_frame.last_pso = nullptr;
          g_frame.ls = {};
        }
        else
        {
          fx::BeforeSeeThrough(dev, *bound.rt[0]);
        }
      }
      tf.resolution_scale = any_surface && any_surface->scale > 0.0f ? any_surface->scale : float(Scale());
      const uint32_t host_width = any_surface ? any_surface->host_width : 0;
      const uint32_t host_height = any_surface ? any_surface->host_height : 0;
      // MSAA is not modelled (single-sampled surfaces, 80x16-pixel tiles in the EDRAM aliasing maths): the first
      // multisampled draw is logged so a run shows whether PDZ ever uses it (review 15).
      reg::RB_SURFACE_INFO surface_info;
      surface_info.value = ReadReg(r, uint32_t(reg::RB_SURFACE_INFO::register_index));
      if (surface_info.msaa_samples != xenos::MsaaSamples::k1X)
      {
        static bool logged_msaa = false;
        if (!logged_msaa)
        {
          logged_msaa = true;
          REXLOG_WARN("pdz_native: MSAA draw (not modelled; drawn single-sampled): RB_SURFACE_INFO {:08X} = {} samples; "
                      "surface {:08X} {}x{} ({} colour targets, depth {:08X}); {} draw #{} f{} caller {:08X}",
                      surface_info.value, 1u << uint32_t(surface_info.msaa_samples),
                      any_surface ? any_surface->guest : 0u, any_surface ? any_surface->width : 0u,
                      any_surface ? any_surface->height : 0u, rt_count, bound.ds ? bound.ds->guest : 0u,
                      DrawKindName(r.kind), r.sequence, r.frame, r.caller);
        }
      }
      Lap(kStageTargets);

      // Pipeline.
      // pdz_native_draw_memo: DecodeRenderState and ComputeHostViewport read nothing of the record but its register
      // copy (regs_be, through ReadReg), so a draw whose register copy equals the previous draw's byte for byte gets
      // the same RenderState (and, with the same scale and depth-writing flag, the same HostViewport).
      const int memo_mode = g_draw_memo;
      bool regs_hit = false;
      RenderState rs;
      if (memo_mode != 0)
      {
        regs_hit = g_state_memo.rs_valid && std::memcmp(g_state_memo.regs_be, r.regs_be, sizeof(r.regs_be)) == 0;
      }
      if (regs_hit && memo_mode == 1)
      {
        rs = g_state_memo.rs;
        ++g_draw_memo_stats.state_hits;
      }
      else
      {
        DecodeRenderState(r, rs);
        if (regs_hit)
        {
          ++g_draw_memo_stats.checked;
          if (std::memcmp(&rs, &g_state_memo.rs, sizeof(rs)) != 0 && g_draw_memo_stats.differ++ < 8)
          {
            REXLOG_WARN("pdz_native: draw memo verify: render state differs ({} draw #{} caller {:08X})",
                        DrawKindName(r.kind), r.sequence, r.caller);
          }
        }
        else if (memo_mode != 0)
        {
          std::memcpy(g_state_memo.regs_be, r.regs_be, sizeof(r.regs_be));
          g_state_memo.rs = rs;
          g_state_memo.rs_valid = true;
          g_state_memo.hv_valid = false;
          ++g_draw_memo_stats.state_misses;
        }
      }
      if (!TopologyFor(args.prim).supported)
      {
        ++g_stats.skipped_pipeline;
        if (g_stats.pipeline_unsupported_prim++ < 3)
        {
          REXLOG_INFO("pdz_native: pipeline skip: primitive type {} has no host topology ({} draw #{} caller {:08X})",
                      args.prim, DrawKindName(r.kind), r.sequence, r.caller);
        }
        return false;
      }
      const IndexReset reset = ResolveIndexReset(base, r, args); // the strip cut value is part of the PSO
      Lap(kStageDecode);
      // The manga look (off = this one test): Part C's cel-lit clone of the pixel shader, and round 2's (Tue 1 Dec) view
      // model bypass and object-id output (an opaque scene draw), chosen here where the targets and states are known.
      if (s_inset_traced && tf.rt_count && bound.rt[0])
      {
        fx::InsetNoteTarget(dev, bound.rt[0]); // (Sat 5 Dec, night) where the inset's lit picture is
      }
      // (Sun 6 Dec, testing) a letterboxed frame's draws after Ray Reconstruction (the lines in the bars)
      if (ps && pt::LetterboxOn() && fx::LetterboxLogFrame(dev))
      {
        static uint32_t s_lbd = 0;
        if (s_lbd < 120)
        {
          ++s_lbd;
          const HostSurface *t0 = tf.rt_count ? bound.rt[0] : nullptr;
          const auto f0 = DecodeFetch(r.fetch_be);
          REXLOG_INFO("pdz_pt_full: after Ray Reconstruction (letterboxed): draw {} program {:016X} caller {:08X}: "
                      "target {:08X} {}x{} (host {}x{}, scale {:.1f}), blend {:08X}, fetch 0 {:08X} {}x{}",
                      r.sequence, ps->hash, r.caller, t0 ? t0->guest : 0u, t0 ? t0->width : 0u,
                      t0 ? t0->height : 0u, t0 ? t0->host_width : 0u, t0 ? t0->host_height : 0u, t0 ? t0->scale : 0.0f, rs.blendcontrol[0],
                      f0.base_address, f0.width, f0.height);
        }
      }
      if (s_inset_after_note)
      {
        s_inset_after_note = false;
        fx::InsetNoteScene(dev, tf.rt_count ? bound.rt[0] : nullptr);
      }
      if (s_inset_after_log > 0)
      {
        --s_inset_after_log;
        if (s_inset_after_said < 40)
        {
          ++s_inset_after_said;
          const HostSurface *lt = fx::InsetTargetForLog();
          const HostSurface *t0 = tf.rt_count ? bound.rt[0] : nullptr;
          REXLOG_INFO("pdz_pt_full: after the inset's light pass: program {:016X} caller {:08X}: {} targets, first {} ({}x{} fmt {}), the light "
                      "pass's target {} ({}x{}), blend {:08X}, depthcontrol {:08X}, fetch 0 {:08X} {}x{}",
                      ps->hash, r.caller, tf.rt_count, t0 == lt ? "THE LIGHT TARGET" : t0 ? "another" : "none", t0 ? t0->host_width : 0u,
                      t0 ? t0->host_height : 0u, t0 ? t0->color_format : 0u, lt ? "known" : "none", lt ? lt->host_width : 0u, lt ? lt->host_height : 0u,
                      rs.blendcontrol[0], rs.depthcontrol, DecodeFetch(r.fetch_be).base_address, DecodeFetch(r.fetch_be).width,
                      DecodeFetch(r.fetch_be).height);
        }
      }
      if (manga::On() || fx::On())
      {
        const bool id_draw = manga::IdDraw(tf.rt_count ? bound.rt[0] : nullptr, tf.rt_count, rs.blendcontrol[0], rs.depthcontrol);
        // (overnight C4) Comic's inked effects: Rare's particle draws also write the effect mask
        const bool fx_draw = !id_draw && manga::EffectDraw(r.caller, tf.rt_count ? bound.rt[0] : nullptr, tf.rt_count, rs.blendcontrol[0]);
        manga::BeforeDraw(tf.rt_count ? bound.rt[0] : nullptr, fx_draw);
        // (Wed 2 Dec) + the path tracing's bounce into the ambient term (0x20)
        if (fx::IsAmbientShader(ps->hash) && !inset_light && tf.rt_count && bound.rt[0])
        {
          fx::NoteLightTarget(bound.rt[0]->guest, dev.frame_index()); // (Wed 16 Dec, B7) the surface of Rare's light picture
        }
        uint8_t fxf = inset_light ? uint8_t(0) : fx::IsAmbientShader(ps->hash) ? uint8_t((fx::LightPassSrv().ptr ? fx::LightPassFlags() : 0u) | fx::BounceFlags())
                      : fx::IsLightShader(ps->hash) ? uint8_t(s_inset_traced ? fx::PhotoLightFlags() : (fx::LightDrawFlags() | fx::PhotoLightFlags()))
                                                    : uint8_t(0);
        // (styles, Tue 1 Dec) the late-90s CG look: Rare's specular boosted in the sun and local light passes
        if (fx::SpecBoostOn() && (fx::IsAmbientShader(ps->hash) || fx::IsLightShader(ps->hash)))
        {
          fxf |= 8u;
        }
        // (Wed 2 Dec) Comic's character bands for real characters only (several bones), not props on one bone
        if (fx::IsAmbientShader(ps->hash) && pt::On())
        {
          static uint32_t s_pt_diag = 0;
          static uint64_t s_pt_last = 0;
          if ((pt::BounceOn() || pt::PhotoFrames() > 0) && s_pt_diag < 6 && dev.frame_index() - s_pt_last > 30)
          {
            ++s_pt_diag;
            s_pt_last = dev.frame_index();
            REXLOG_INFO("pdz_pt: the sun / ambient draw: clone flags {:#x} (bounce / photo {:#x}), frame {} | {}", fxf, fx::BounceFlags(),
                        dev.frame_index(), fx::PtDiag());
          }
        }
        // (Wed 2 Dec fix) Comic's flash steps only for blended draws from Rare's two flash call sites: the same shaders
        // and callers also draw opaque surfaces (the docks' crates, Datacore's door), which came out flat orange
        const bool flash_site = (r.caller == 0x825F1260u || r.caller == 0x82710E30u) && rs.blendcontrol[0] != 0x00010001u;
        ps = manga::DrawVariant(ps, id_draw, fxf, fx_draw, vs && vs->multi_bone, flash_site);
        if (manga::CelProbeOn())
        {
          manga::CelProbe(ps);
        }
      }
      const Pipeline *pipe = pipelines.Lookup(vs, ps, args.prim, rs, tf, reset.cut);
      if (!pipe)
      {
        // A RECTLIST whose pipeline (rectangle-list GS) failed stays an unsupported primitive, as before the GS.
        ++(TopologyFor(args.prim).rects ? g_stats.pipeline_unsupported_prim : g_stats.pipeline_pso_failed);
        ++g_stats.skipped_pipeline;
        return false;
      }
      const Topology topo = DrawTopology(r, args, *pipe); // this draw's own, not the PSO creator's
      Lap(kStagePipeline);

      // Viewport, scissor and the VS position constants from the guest PA registers (PA_CL_VTE_CNTL, VPORT
      // scale / offset, CLIP_CNTL, window offset, pixel centre, window / screen scissor), the SDK's
      // GetHostViewportInfo / GetScissor maths (native_pipeline.cpp ComputeHostViewport). The vertex shader
      // applies ndc_scale / ndc_offset in pdzHostPosition (fork patch 08).
      HostViewport hv;
      // pdz_native_draw_memo: g_state_memo.regs_be equals this draw's register copy here (a hit, or copied above).
      const bool hv_hit = memo_mode != 0 && regs_hit && g_state_memo.hv_valid &&
                          g_state_memo.hv_scale == tf.resolution_scale &&
                          g_state_memo.hv_writes_depth == ps->writes_depth;
      if (hv_hit && memo_mode == 1)
      {
        hv = g_state_memo.hv;
        ++g_draw_memo_stats.view_hits;
      }
      else
      {
        ComputeHostViewport(r, tf.resolution_scale, ps->writes_depth, hv);
        if (hv_hit)
        {
          const HostViewport &m = g_state_memo.hv;
          ++g_draw_memo_stats.checked;
          const bool same = std::memcmp(&m.viewport, &hv.viewport, sizeof(hv.viewport)) == 0 &&
                            std::memcmp(&m.scissor, &hv.scissor, sizeof(hv.scissor)) == 0 &&
                            std::memcmp(m.ndc_scale, hv.ndc_scale, sizeof(hv.ndc_scale)) == 0 &&
                            std::memcmp(m.ndc_offset, hv.ndc_offset, sizeof(hv.ndc_offset)) == 0 &&
                            m.vte_flags == hv.vte_flags && m.depth_clip == hv.depth_clip &&
                            m.empty_viewport == hv.empty_viewport;
          if (!same && g_draw_memo_stats.differ++ < 8)
          {
            REXLOG_WARN("pdz_native: draw memo verify: host viewport differs ({} draw #{} caller {:08X})",
                        DrawKindName(r.kind), r.sequence, r.caller);
          }
        }
        else if (memo_mode != 0 && g_state_memo.rs_valid)
        {
          g_state_memo.hv = hv;
          g_state_memo.hv_scale = tf.resolution_scale;
          g_state_memo.hv_writes_depth = ps->writes_depth;
          g_state_memo.hv_valid = true;
          ++g_draw_memo_stats.view_misses;
        }
      }
      D3D12_VIEWPORT vp = hv.viewport;
      // (Fri 4 Dec, path tracing part 5) DLSS: the main view's scene is drawn a fraction of a pixel off. Full-screen passes
      // (four corners, no depth test) and other views are not.
      bool jittered = false;
      if (float jit[2]; fx::SceneJitter(jit) && (vp.Width >= 1100.0f * float(tf.resolution_scale) || (SmallView() && vp.Width > 240.0f * float(tf.resolution_scale))) &&
                        vp.Width <= 1300.0f * float(tf.resolution_scale))
      {
        reg::RB_DEPTHCONTROL dc;
        dc.value = ReadReg(r, uint32_t(reg::RB_DEPTHCONTROL::register_index));
        jittered = !(r.kind == shadow::Kind::kDrawVerticesUP && (!dc.z_enable || uint32_t(dc.zfunc) == 7));
        if (jittered)
        {
          vp.TopLeftX += jit[0];
          vp.TopLeftY += jit[1];
        }
      }
      D3D12_RECT scissor = hv.scissor;
      if (host_width)
      {
        scissor.right = std::min<LONG>(scissor.right, LONG(host_width));
        scissor.bottom = std::min<LONG>(scissor.bottom, LONG(host_height));
        scissor.left = std::min<LONG>(scissor.left, scissor.right);
        scissor.top = std::min<LONG>(scissor.top, scissor.bottom);
      }
      if (hv.empty_viewport || scissor.right <= scissor.left || scissor.bottom <= scissor.top)
      {
        // Nothing can be covered (the SDK draws with an empty scissor; skipping is the same result).
        SkipGeometry(GeometrySkip::kEmptyViewportOrScissor, r, "viewport %ux%u scissor %d,%d..%d,%d", uint32_t(vp.Width),
                     uint32_t(vp.Height), int(scissor.left), int(scissor.top), int(scissor.right), int(scissor.bottom));
        return false;
      }
      Lap(kStageViewport);

      // Geometry: index buffer first (its range bounds the vertex upload).
      RecList *list = dev.list();
      D3D12_INDEX_BUFFER_VIEW ibv = {};
      bool use_index = false;
      uint32_t draw_count = 0;
      uint32_t min_index = 0, max_index = 0;
      int32_t base_vertex_location = 0;
      const uint32_t *swapped_indices = nullptr; // for the expansion path only
      static std::vector<uint32_t> expansion_scratch; // capacity kept across draws (render thread only)

      if (args.indexed && args.user_indices)
      {
        // DrawIndexedVerticesUP: the indices are at a guest (virtual) pointer, big-endian as in an index buffer
        // (BeginIndexedVertices' DRAW_INDX reads its ring copy with endian 8in16 / 8in32). Dynamic data: swapped
        // into the scratch on every draw and, unless a fan / quad expansion follows, uploaded to the frame ring as
        // 32-bit indices (reset indices = kResetMarker, the strip cut ResolveIndexReset chose); never cached.
        const uint32_t index_size = args.index32 ? 4u : 2u;
        const uint64_t index_end = uint64_t(args.index_data) + uint64_t(args.index_count) * index_size;
        if (args.index_count > kMaxDrawVertices * 3 || index_end > 0xFFFF0000ull)
        {
          SkipGeometry(GeometrySkip::kIndexMemory, r, "UP indices at %08X count %u (%u-byte)", args.index_data,
                       args.index_count, index_size);
          return false;
        }
        // pdz_native_record_thread: the hook's copy (the game's own memory, rewritten after the call).
        const uint8_t *src = view::Ptr(base, args.index_data, args.index_count * index_size);
        if (args.index32)
        {
          ++g_stats.index32_draws;
        }
        if (reset.enabled)
        {
          ++g_stats.prim_reset_draws;
          g_stats.prim_reset_rewritten += reset.index != (args.index32 ? 0x00FFFFFFu : 0xFFFFu) ? 1 : 0;
        }
        expansion_scratch.resize(args.index_count);
        min_index = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < args.index_count; ++i)
        {
          const uint32_t v = args.index32 ? (uint32_t(src[4 * i]) << 24) | (uint32_t(src[4 * i + 1]) << 16) |
                                                (uint32_t(src[4 * i + 2]) << 8) | src[4 * i + 3]
                                          : uint32_t((uint16_t(src[2 * i]) << 8) | src[2 * i + 1]);
          if (reset.Is(v))
          {
            expansion_scratch[i] = kResetMarker;
            continue;
          }
          expansion_scratch[i] = v;
          min_index = std::min<uint32_t>(min_index, v);
          max_index = std::max<uint32_t>(max_index, v);
        }
        if (min_index > max_index)
        {
          min_index = max_index = 0; // reset indices only: nothing is drawn
        }
        swapped_indices = expansion_scratch.data();
        if (!topo.expand)
        {
          UploadSlice slice = dev.Upload(args.index_count * 4, 16);
          if (!slice.cpu)
          {
            SkipGeometry(GeometrySkip::kIndexUpload, r, "%u UP index bytes", args.index_count * 4);
            return false;
          }
          std::memcpy(slice.cpu, expansion_scratch.data(), size_t(args.index_count) * 4);
          ibv.BufferLocation = slice.gpu;
          ibv.SizeInBytes = args.index_count * 4;
          ibv.Format = DXGI_FORMAT_R32_UINT;
          use_index = true;
          draw_count = args.index_count;
          ++g_stats.index_uploads;
        }
        if (max_index - min_index + 1 > kMaxDrawVertices)
        {
          SkipGeometry(GeometrySkip::kIndexRange, r, "UP indices %u..%u (limit %u vertices)", min_index, max_index,
                       kMaxDrawVertices);
          return false;
        }
        if (FrameTraceActive())
        {
          REXLOG_INFO("pdz_trace:   UP indices {:08X} {}-bit count {} | indices {}..{} | vertices {:08X} stride {} "
                      "readable {}",
                      args.index_data, args.index32 ? 32 : 16, args.index_count, min_index, max_index, args.data,
                      args.stride, args.vertex_count);
        }
      }
      else if (args.indexed)
      {
        if (!shadow::IsGuestPointer(r.index_buffer))
        {
          SkipGeometry(GeometrySkip::kIndexBufferObject, r, "index buffer object %08X", r.index_buffer);
          return false;
        }
        // The index buffer object's header (view: the hook's copy with pdz_native_record_thread).
        const uint32_t ib_flags = view::Load32(base, r.index_buffer + 0);
        const uint32_t ib_base = view::Load32(base, r.index_buffer + shadow::dev::kVbBase) & 0x1FFFFFFEu;
        // Bit 31 of the index buffer's Common dword = 32-bit indices (INDEX32; the Datacore door / arch meshes use
        // them: read as 16-bit they exploded into screen-filling triangles, pass dump run4).
        const bool index32 = (ib_flags & 0x80000000u) != 0;
        const uint32_t index_size = index32 ? 4u : 2u;
        if (index32)
        {
          ++g_stats.index32_draws;
          if (!g_frame.logged_ib_flag)
          {
            g_frame.logged_ib_flag = true;
            static uint32_t logged = 0;
            if (logged++ < 3)
            {
              REXLOG_INFO("pdz_native: 32-bit indices: index buffer {:08X} Common {:08X} ({} indices)", r.index_buffer,
                          ib_flags, args.index_count);
            }
          }
        }
        const uint32_t ib_bytes = args.index_count * index_size;
        const uint8_t *src = PhysPtr(ib_base + args.start_index * index_size);
        if (!src || args.index_count > kMaxDrawVertices * 3)
        {
          SkipGeometry(GeometrySkip::kIndexMemory, r, "index base %08X start %u count %u%s", ib_base, args.start_index,
                       args.index_count, src ? "" : " (unreadable)");
          return false;
        }
        // PhysPtr masks only the first address: every byte read must lie inside the 512 MB physical view.
        if (uint64_t(ib_base) + (uint64_t(args.start_index) + args.index_count) * index_size > 0x20000000ull)
        {
          SkipGeometry(GeometrySkip::kPastPhysicalMemory, r, "index base %08X start %u count %u (%u-byte indices)",
                       ib_base, args.start_index, args.index_count, index_size);
          return false;
        }
        if (reset.enabled)
        {
          // Primitive reset (ResolveIndexReset): counted, the first few logged.
          ++g_stats.prim_reset_draws;
          const bool rewritten = reset.index != (index32 ? 0x00FFFFFFu : 0xFFFFu);
          g_stats.prim_reset_rewritten += rewritten ? 1 : 0;
          g_stats.prim_reset_widened += reset.widen ? 1 : 0;
          static uint32_t reset_logged = 0;
          if (reset_logged < 3 || (rewritten && reset_logged < 6))
          {
            ++reset_logged;
            REXLOG_INFO("pdz_native: primitive reset: {} draw #{} caller {:08X}: prim {} {}-bit indices x{} reset index "
                        "{:#x} -> {}",
                        DrawKindName(r.kind), r.sequence, r.caller, args.prim, index32 ? 32 : 16, args.index_count,
                        reset.index,
                        topo.expand ? "fans split in the expansion"
                                    : (reset.widen ? "widened to 32-bit, strip cut 0xFFFFFFFF"
                                                   : (index32 ? "strip cut 0xFFFFFFFF" : "strip cut 0xFFFF")));
          }
        }
        if (topo.expand || reset.widen)
        {
          // Swap into scratch, expand to 32-bit triangle indices (the quad / fan path is rare: UI, front end). A
          // widened primitive-reset strip goes up from here as 32-bit indices. Reset indices become kResetMarker
          // and stay out of the range.
          expansion_scratch.resize(args.index_count);
          min_index = 0xFFFFFFFFu;
          for (uint32_t i = 0; i < args.index_count; ++i)
          {
            const uint32_t v = index32 ? (uint32_t(src[4 * i]) << 24) | (uint32_t(src[4 * i + 1]) << 16) |
                                             (uint32_t(src[4 * i + 2]) << 8) | src[4 * i + 3]
                                       : uint32_t((uint16_t(src[2 * i]) << 8) | src[2 * i + 1]);
            if (reset.Is(v))
            {
              expansion_scratch[i] = kResetMarker;
              continue;
            }
            expansion_scratch[i] = v;
            min_index = std::min<uint32_t>(min_index, v);
            max_index = std::max<uint32_t>(max_index, v);
          }
          if (reset.enabled && min_index > max_index)
          {
            min_index = max_index = 0; // reset indices only: nothing is drawn
          }
          swapped_indices = expansion_scratch.data();
          if (reset.widen)
          {
            UploadSlice slice = dev.Upload(args.index_count * 4, 16);
            if (!slice.cpu)
            {
              SkipGeometry(GeometrySkip::kIndexUpload, r, "%u index bytes (widened)", args.index_count * 4);
              return false;
            }
            std::memcpy(slice.cpu, expansion_scratch.data(), size_t(args.index_count) * 4);
            ibv.BufferLocation = slice.gpu;
            ibv.SizeInBytes = args.index_count * 4;
            ibv.Format = DXGI_FORMAT_R32_UINT;
            use_index = true;
            draw_count = args.index_count;
          }
        }
        else
        {
          D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
          if (!UploadRange(dev, ib_base + args.start_index * index_size, src, ib_bytes, index32 ? 2 : 1, index_size, gpu,
                           &min_index, &max_index,
                           false, &reset))
          {
            SkipGeometry(GeometrySkip::kIndexUpload, r, "%u index bytes", ib_bytes);
            return false;
          }
          ibv.BufferLocation = gpu;
          ibv.SizeInBytes = ib_bytes;
          ibv.Format = index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
          use_index = true;
          draw_count = args.index_count;
        }
        if (max_index < min_index || max_index - min_index + 1 > kMaxDrawVertices)
        {
          SkipGeometry(GeometrySkip::kIndexRange, r, "indices %u..%u (limit %u vertices)", min_index, max_index,
                       kMaxDrawVertices);
          return false;
        }
      }
      else
      {
        min_index = 0;
        max_index = args.vertex_count - 1;
        draw_count = args.vertex_count;
      }

      if (topo.expand)
      {
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        uint32_t count = 0;
        const uint32_t src_count = args.indexed ? args.index_count : args.vertex_count;
        // Indices relative to the uploaded vertex range (first uploaded vertex = min_index).
        if (!ExpandIndices(dev, args.prim, swapped_indices, src_count, 0, gpu, count, reset.enabled))
        {
          SkipGeometry(GeometrySkip::kExpandIndices, r, "prim %u count %u", args.prim, src_count);
          return false;
        }
        ibv.BufferLocation = gpu;
        ibv.SizeInBytes = count * 4;
        ibv.Format = DXGI_FORMAT_R32_UINT;
        use_index = true;
        draw_count = count;
      }

      if (FrameTraceActive() && args.indexed && !args.user_indices && shadow::IsGuestPointer(r.index_buffer))
      {
        const uint32_t ib = r.index_buffer;
        REXLOG_INFO("pdz_trace:   ib {:08X} dwords {:08X} {:08X} {:08X} {:08X} {:08X} | start {} count {} base_vertex {} | "
                    "indices {}..{} | stream0 stride {}",
                    ib, view::Load32(base, ib), view::Load32(base, ib + 4), view::Load32(base, ib + 8),
                    view::Load32(base, ib + 12), view::Load32(base, ib + 16), args.start_index, args.index_count,
                    args.base_vertex, min_index, max_index, r.streams[0].stride);
      }

      // Vertex streams: the range [first, last] of vertices this draw can touch, per stream the VS reads.
      const uint32_t first_vertex = args.indexed ? args.base_vertex + min_index : args.start_vertex;
      const uint32_t vertex_span = max_index - min_index + 1;
      base_vertex_location = args.indexed ? -int32_t(min_index) : 0;
      D3D12_VERTEX_BUFFER_VIEW vbv[16] = {};
      uint32_t vb_slots = 0;
      for (uint32_t s = 0; s < 16; ++s)
      {
        if (!(vs->stream_mask & (1u << s)))
        {
          continue;
        }
        uint32_t stride = 0;
        const uint8_t *src = nullptr;
        uint32_t guest_address = 0;
        uint32_t endian = uint32_t(xenos::Endian::k8in32);
        uint32_t available = 0;
        // UP / BeginVertices data replaces stream 0 only; any other stream the VS reads comes from the vertex
        // buffer set with SetStreamSource (log 034/038: 40 such draws a frame in Datacore were skipped).
        const bool up_stream = args.user_data && s == 0;
        if (up_stream)
        {
          stride = args.stride;
          src = shadow::GuestPtr(base, args.data);
          guest_address = args.data;
          available = args.vertex_count * stride;
        }
        else
        {
          const shadow::Stream &st = r.streams[s];
          if (!shadow::IsGuestPointer(st.vb))
          {
            // No vertex buffer on a stream the VS reads (log 039: the second stream of 40 UP draws a frame): a
            // null view, so the fetch reads zeros, instead of skipping the draw. Counted under its reason.
            const uint64_t n = g_stats.geometry_reasons[uint32_t(GeometrySkip::kStreamNoBuffer)]++;
            if (n < 8)
            {
              // Names the VS variant (hash, object, declaration) and the stream's recorded VB / fetch dwords, so
              // the next run says which pair it is (logs 069-090: VS 5cc84ad7 decl 40D5AA40 resolved to its
              // unpatched container, see pdz_native_vs_blank_copy_unbound).
              REXLOG_INFO("pdz_native: stream {} has no vertex buffer (VS {:016x} object {:08X} decl {:08X} stream mask "
                          "{:08X}, {} prim {} draw #{} caller {:08X}; VB {:08X} fetch {:08X} {:08X} stride {} "
                          "offset {}); bound as a null view (reads zero)",
                          s, vs->hash, r.vertex_shader, r.vertex_decl, vs->stream_mask, DrawKindName(r.kind),
                          uint32_t(args.prim), r.sequence, r.caller, r.streams[s].vb, r.streams[s].base, r.streams[s].size,
                          r.streams[s].stride, r.streams[s].offset);
            }
            vbv[s] = {};
            vb_slots = s + 1;
            continue;
          }
          // VB object +12 = GPU fetch dword 0 (byte address | type bits), +16 = fetch dword 1 (byte size |
          // endian bits); SetStreamSource's offset is added to both (sub_826F9578).
          const uint32_t type = st.base & 3u;
          const uint32_t phys = (st.base & 0x1FFFFFFCu) + st.offset;
          endian = st.size & 3u;
          const uint32_t size_bytes = st.size & 0x03FFFFFCu;
          if (type != 3u && !g_frame.logged_stream_type)
          {
            g_frame.logged_stream_type = true;
            REXLOG_WARN("pdz_native: stream {} VB {:08X}: fetch dword0 type bits = {} (expected 3 = vertex), "
                        "dword1 = {:08X}; using the address anyway",
                        s, st.vb, type, st.size);
          }
          if (!g_frame.logged_endian[endian])
          {
            g_frame.logged_endian[endian] = true;
            REXLOG_INFO("pdz_native: vertex stream endian {} first seen (VB {:08X}, size {:08X})", endian, st.vb, st.size);
          }
          stride = st.stride ? st.stride : vs->stream_stride[s];
          if (size_bytes <= st.offset)
          {
            SkipGeometry(GeometrySkip::kStreamOffsetPastEnd, r, "stream %u VB %08X size %u offset %u", s, st.vb,
                         size_bytes, st.offset);
            return false;
          }
          available = size_bytes - st.offset;
          src = PhysPtr(phys);
          guest_address = phys;
        }
        if (!stride || !src)
        {
          SkipGeometry(GeometrySkip::kStreamNoStrideOrMemory, r, "stream %u stride %u memory %s", s, stride,
                       src ? "ok" : "unreadable");
          return false;
        }
        const uint64_t range_start = uint64_t(first_vertex) * stride;
        uint64_t range_end = uint64_t(first_vertex + vertex_span) * stride;
        if (range_start >= available)
        {
          SkipGeometry(GeometrySkip::kRangePastBuffer, r, "stream %u first vertex %u stride %u -> byte %llu, %u available",
                       s, first_vertex, stride, (unsigned long long)range_start, available);
          return false;
        }
        range_end = std::min<uint64_t>(range_end, available);
        if (!up_stream && uint64_t(guest_address) + range_end > 0x20000000ull)
        {
          // The read would cross the end of the 512 MB physical view (PhysPtr masks only the first address).
          SkipGeometry(GeometrySkip::kPastPhysicalMemory, r, "stream %u address %08X bytes %llu..%llu", s,
                       guest_address, (unsigned long long)range_start, (unsigned long long)range_end);
          return false;
        }
        const uint32_t bytes = uint32_t(range_end - range_start);
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        if (up_stream)
        {
          // Dynamic data: straight into the frame upload, never cached.
          UploadSlice slice = dev.Upload(bytes, 16);
          if (!slice.cpu)
          {
            SkipGeometry(GeometrySkip::kVertexUpload, r, "UP data %u bytes", bytes);
            return false;
          }
          // pdz_native_record_thread: the hook's copy of the range (the game's memory for DrawVerticesUP /
          // DrawIndexedVerticesUP, rewritten after the call; BeginVertices data lives in the ring: guest memory).
          const uint8_t *up_src = view::Ptr(base, args.data + uint32_t(range_start), bytes);
          SwapCopy(static_cast<uint8_t *>(slice.cpu), up_src, bytes, endian);
          LogUpVertices(r, args, static_cast<const uint8_t *>(slice.cpu), bytes,
                        device_override ? device_override : view::Ptr(base, r.device, shadow::dev::kDeviceSize));
          gpu = slice.gpu;
          ++g_stats.vertex_uploads;
          g_stats.vertex_bytes += bytes;
        }
        else if (!UploadRange(dev, uint32_t(guest_address + range_start), src + range_start, bytes, endian, 0, gpu,
                              nullptr, nullptr, true))
        {
          SkipGeometry(GeometrySkip::kVertexUpload, r, "stream %u %u bytes", s, bytes);
          return false;
        }
        vbv[s].BufferLocation = gpu;
        vbv[s].SizeInBytes = bytes;
        vbv[s].StrideInBytes = stride;
        vb_slots = s + 1;
      }
      Lap(kStageGeometry);

      // Mon 30 Nov (ultrawide): the game's 2D layer keeps its shape in a wide picture: its x is drawn 1 / factor as
      // wide about the middle of the render target (screen-space draws use a huge host viewport whose NDC 0 is not
      // the screen's middle: ComputeHostViewport, clip disabled). Only the VS position constants change (below);
      // the draw memo keeps the unsqueezed viewport. A shape that spans the whole screen (a fade, a flash) is left
      // alone: the x range of the draw's own vertices (the first big-endian float of each) says so.
      if (pdz::ultrawide::Factor() != 1.0f || pdz::ultrawide::CensusOn()) // (Thu 3 Dec) narrower (16:10) too
      {
        float lo = 1.0f, hi = 0.0f; // the x range of the draw's own vertices, in their own units (lo > hi: not known)
        float ylo = 1.0f, yhi = 0.0f; // (Wed 2 Dec) and the y range (a thin rule across the screen is not a fade)
        if (args.user_data && args.stride >= 8 && args.vertex_count != 0 && args.vertex_count <= 4096 && host_width &&
            hv.viewport.Width > 0.0f && shadow::IsGuestPointer(args.data))
        {
          const uint8_t *v = view::Ptr(base, args.data, args.vertex_count * args.stride);
          float x0 = 0.0f, x1 = 0.0f, y0 = 0.0f, y1 = 0.0f;
          for (uint32_t k = 0; v && k < args.vertex_count; ++k)
          {
            uint32_t bits, ybits;
            std::memcpy(&bits, v + k * args.stride, 4);
            std::memcpy(&ybits, v + k * args.stride + 4, 4);
            bits = _byteswap_ulong(bits);
            ybits = _byteswap_ulong(ybits);
            float x, y;
            std::memcpy(&x, &bits, 4);
            std::memcpy(&y, &ybits, 4);
            x0 = k ? std::min(x0, x) : x;
            x1 = k ? std::max(x1, x) : x;
            y0 = k ? std::min(y0, y) : y;
            y1 = k ? std::max(y1, y) : y;
          }
          if (v && std::isfinite(x0) && std::isfinite(x1))
          {
            lo = x0;
            hi = x1;
          }
          if (v && std::isfinite(y0) && std::isfinite(y1))
          {
            ylo = y0;
            yhi = y1;
          }
        }
        // (Wed 2 Dec) the anchor: 1 = the middle 16:9, 2 = the left edge, 3 = the right edge (the pieces of a HUD
        // group are anchored together; ultrawide_Mon30Nov.cpp)
        if (const int anchor = pdz::ultrawide::SqueezeDraw(r.caller, uint32_t(r.kind), r.vs_hash, hv.vte_flags, r.render_targets[0], r.frame,
                                                           lo, hi, r.textures[0] != 0, ylo, yhi, r.ps_hash);
            anchor != 0)
        {
          if (pdz::ultrawide::Factor() < 1.0f)
          {
            // (Thu 3 Dec) 16:10: the 2D layer the factor as TALL about the screen's middle (its shape kept, in the
            // middle 16:9 band of the taller picture)
            const float fy = pdz::ultrawide::Factor();
            const float to_ndc_y = host_height && hv.viewport.Height > 0.0f ? 2.0f / hv.viewport.Height : 0.0f;
            const float middle_y = to_ndc_y != 0.0f ? 1.0f - (float(host_height) * 0.5f - hv.viewport.TopLeftY) * to_ndc_y : 0.0f;
            hv.ndc_scale[1] *= fy;
            hv.ndc_offset[1] = middle_y + (hv.ndc_offset[1] - middle_y) * fy;
          }
          else
          {
          const float squeeze = 1.0f / pdz::ultrawide::Factor();
          // the screen's middle, left and right in the host viewport's NDC
          const float to_ndc = host_width && hv.viewport.Width > 0.0f ? 2.0f / hv.viewport.Width : 0.0f;
          const float middle = to_ndc != 0.0f ? (float(host_width) * 0.5f - hv.viewport.TopLeftX) * to_ndc - 1.0f : 0.0f;
          const float left = to_ndc != 0.0f ? (0.0f - hv.viewport.TopLeftX) * to_ndc - 1.0f : -1.0f;
          const float right = to_ndc != 0.0f ? (float(host_width) - hv.viewport.TopLeftX) * to_ndc - 1.0f : 1.0f;
          const float pivot = anchor == 2 ? left : anchor == 3 ? right : middle;
          hv.ndc_scale[0] *= squeeze;
          hv.ndc_offset[0] = pivot + (hv.ndc_offset[0] - pivot) * squeeze;
          }
        }
      }

      // Constants.
      // The device struct: guest memory, or the record thread's mirror (native_view.h).
      const uint8_t *dev_ptr = device_override ? device_override : view::Ptr(base, r.device, shadow::dev::kDeviceSize);
      const bool literals = REXCVAR_GET(pdz_native_literals);
      const bool no_cb_reuse = REXCVAR_GET(pdz_native_debug_no_cb_reuse);
      bool vs_cb_reused = false, ps_cb_reused = false; // draw dump
      if (!g_frame.vs_cb || r.dirty[0] != 0 || g_frame.vs_cb_shader != vs || no_cb_reuse)
      {
        g_frame.vs_cb = UploadFloatConstants(dev, dev_ptr, shadow::dev::kVsAluConstants, 256, vs, literals,
                                             &g_frame.vs_cb_cpu);
        g_frame.vs_cb_shader = vs;
      }
      else
      {
        ++g_stats.constant_reuse;
        vs_cb_reused = true;
      }
      if (!g_frame.ps_cb || r.dirty[1] != 0 || g_frame.ps_cb_shader != ps || no_cb_reuse)
      {
        g_frame.ps_cb = UploadFloatConstants(dev, dev_ptr, shadow::dev::kPsAluConstants, kPsFloatCount, ps, literals,
                                             &g_frame.ps_cb_cpu);
        g_frame.ps_cb_shader = ps;
        if (rare_light_off != 0 && fx::IsAmbientShader(ps->hash) && g_frame.ps_cb_cpu)
        {
          // (testing) Rare's sun / ambient program with one of its terms at nothing: c5 / c6 sky and ground, c3 the sun's shadow side, c1 the sun
          uint8_t *cbw = const_cast<uint8_t *>(g_frame.ps_cb_cpu);
          // (Fri 25 Dec, testing) its numbers, once for each new value of the switch
          static int32_t s_told = 0;
          if (s_told != rare_light_off)
          {
            s_told = rare_light_off;
            float c[7][4];
            std::memcpy(c, cbw, sizeof(c));
            REXLOG_INFO("pdz_rare_light: Rare's sun / ambient program {:016X}: sun c1 ({:.4f} {:.4f} {:.4f} {:.4f}), its shadow side c3 ({:.4f} {:.4f} {:.4f} "
                        "{:.4f}), sky c5 ({:.4f} {:.4f} {:.4f} {:.4f}), ground c6 ({:.4f} {:.4f} {:.4f} {:.4f}); c0 ({:.4f} {:.4f} {:.4f} {:.4f}), c2 ({:.4f} "
                        "{:.4f} {:.4f} {:.4f}), c4 ({:.4f} {:.4f} {:.4f} {:.4f})", ps->hash, c[1][0], c[1][1], c[1][2], c[1][3], c[3][0], c[3][1], c[3][2], c[3][3],
                        c[5][0], c[5][1], c[5][2], c[5][3], c[6][0], c[6][1], c[6][2], c[6][3], c[0][0], c[0][1], c[0][2], c[0][3], c[2][0], c[2][1], c[2][2],
                        c[2][3], c[4][0], c[4][1], c[4][2], c[4][3]);
          }
          const auto zero = [&](int reg) { std::memset(cbw + reg * 16, 0, 12); };
          if (rare_light_off & 1) { zero(5); zero(6); }
          if (rare_light_off & 2) { zero(3); }
          if (rare_light_off & 4) { zero(1); }
          g_frame.ps_cb_shader = nullptr; // (the next draw uploads its own)
        }
      }
      else
      {
        ++g_stats.constant_reuse;
        ps_cb_reused = true;
      }
      Lap(kStageCbFloat);
      const D3D12_GPU_VIRTUAL_ADDRESS bool_loop_cb = UploadBoolLoop(dev, r, dev_ptr, vs, ps, literals);
      D3D12_GPU_VIRTUAL_ADDRESS system_cb = 0;
      // (Fri 4 Dec) path tracing: one of Rare's sky layers in the main view (off = one test)
      const int sky_layer = pt::sky::On() && r.caller == 0x82710E30u && !args.user_data && !(rs.depthcontrol & 4u) && tf.rt_count >= 1 &&
                                    bound.rt[0] && bound.rt[0]->width >= 1000 && MainViewWidth(vp.Width, bound.rt[0]->host_width)
                                ? pt::sky::Layer(ps->hash)
                                : 0;
      SystemConstants sky_system{};
      // (part 5) Rare's water in the main view: its reflection is traced for every one of its pixels
      const bool waterfall = ps->water_pixel && ps->hash == hlslfix::kWaterfallShader;
      const bool bare_water = ps->water_pixel && hlslfix::IsBareWater(ps->hash); // (Sat 19 Dec night, pdz_pt_water_bare_Sat19Dec)
      if (waterfall && pt::On())
      {
        pt::NoteWaterfallDraw(pt::GeometryKey(r)); // (Wed 9 Dec, testing under pdz_pt_log)
      }
      // (Sun 6 Dec, C) the main view's depth: Rare's 1280x720 surface, or (pdz_pt_water_main_depth_Sun06Dec) one described at the
      // picture's own size (1216x640) when the viewport is the whole picture: the same wide view (2/3 of its water draws)
      // (Thu 10 Dec night, TRACK B, pdz_pt_water_part_view_Thu10Dec) or the whole width and PART of the height: Rare draws the sea
      // only over the rows it can cover, so looking up (the horizon low on the screen) gave a short viewport and no reflection
      const bool water_part_view = pt::WaterPartViewOn() && ps->water_pixel && tf.rt_count >= 1 && bound.rt[0] && vp.TopLeftX < 1.0f &&
                                   vp.TopLeftY >= 0.0f && vp.Height >= 16.0f && MainViewWidth(vp.Width, bound.rt[0]->host_width) &&
                                   vp.TopLeftY + vp.Height < float(bound.rt[0]->host_height) + 2.0f;
      const bool water_main_depth = bound.ds && tf.rt_count >= 1 && bound.rt[0] &&
                                    ((bound.ds->width == 1280 && bound.ds->height == 720) ||
                                     (pt::WaterMainDepthOn() && bound.ds->width == bound.rt[0]->width && bound.ds->height == bound.rt[0]->height &&
                                      MainViewWidth(vp.Width, bound.rt[0]->host_width) &&
                                      (std::fabs(vp.Height - float(bound.rt[0]->host_height)) < 2.0f || water_part_view)));
      // (the water's targets are the whole picture's size: a part-height viewport is checked against the picture it sits in)
      const float water_vp_h = water_part_view && bound.rt[0] ? float(bound.rt[0]->host_height) : vp.Height;
      const bool water_px = ps->water_pixel && pt::WaterPixelOn() && !pt::WaterStillGlass(ps->hash) && (pt::WaterPaintedSlot(ps->hash) < 0 || pt::WaterPaintedOn()) && pipe->blend7e3 != blend7e3::kRov && (!waterfall || pt::WaterfallOn()) && (!bare_water || pt::BareWaterOn()) && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 && bound.ds &&
                            water_main_depth && (rs.depthcontrol & 2u) && !topo.expand && !topo.rects && !topo.points &&
                            AlphaTestFor(rs).func == 0 && fx::WaterReady(dev.frame_index(), vp.Width, water_vp_h);
      g_frame.water_px = water_px;
      if (ps->water_pixel && !water_px && pt::WaterPlanarTooOn() && pt::PlanarSlot(ps->hash) >= 0)
      {
        fx::PlanarWanted(dev.frame_index()); // (Mon 7 Dec) the traced planar view is made next frame for it
      }
      // (Sun 6 Dec, testing) Rare's water draws in a wide view: how many got the traced reflection, and what kept the rest
      // from it (the proof that the water's reflection comes from traced rays at every pitch and zoom)
      if (ps->water_pixel && pt::On() && pt::LogOn() && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000)
      {
        static uint32_t s_wn[13] = {};
        static uint64_t s_wframe = 0;
        static uint32_t s_wframes = 0;
        ++s_wn[0];
        if (water_px)
        {
          ++s_wn[1];
        }
        else if (!pt::WaterPixelOn() || (waterfall && !pt::WaterfallOn()) || (bare_water && !pt::BareWaterOn()))
        {
          ++s_wn[2];
        }
        else if (pipe->blend7e3 == blend7e3::kRov)
        {
          ++s_wn[3];
        }
        else if (!water_main_depth)
        {
          ++s_wn[4];
          // (Mon 7 Dec, testing) what such a draw shows instead: the traced planar view of this frame or the last, an older
          // one (kept up to 1200 frames: a picture from where the camera was), or Rare's own
          const uint64_t age = fx::PlanarAge(dev.frame_index());
          ++s_wn[age <= 1 ? 10 : age < 1200 ? 11 : 12];
          // (each program and target pair once, 24 at most)
          static std::vector<uint64_t> s_wseen;
          const uint64_t id = ps->hash ^ (uint64_t(bound.rt[0]->width) << 48) ^ (uint64_t(bound.ds ? bound.ds->width : 0) << 32) ^
                              (uint64_t(bound.ds ? bound.ds->height : 0) << 16);
          if (s_wseen.size() < 24 && std::find(s_wseen.begin(), s_wseen.end(), id) == s_wseen.end())
          {
            s_wseen.push_back(id);
            REXLOG_INFO("pdz_pt_full: water draw kept from the traced reflection: ps {:016x} target {}x{} (host {}x{}) depth {} {}x{} "
                        "edram {}, viewport {}x{} at y {}, caller {:08X}",
                        ps->hash, bound.rt[0]->width, bound.rt[0]->height, bound.rt[0]->host_width, bound.rt[0]->host_height,
                        bound.ds ? "target" : "none", bound.ds ? bound.ds->width : 0, bound.ds ? bound.ds->height : 0,
                        bound.ds ? bound.ds->edram_base : 0, vp.Width, vp.Height, vp.TopLeftY, r.caller);
          }
        }
        else if (!(rs.depthcontrol & 2u))
        {
          ++s_wn[5];
        }
        else if (topo.expand || topo.rects || topo.points)
        {
          ++s_wn[6];
        }
        else if (AlphaTestFor(rs).func != 0)
        {
          ++s_wn[7];
        }
        else
        {
          ++s_wn[8]; // the traced reflection not ready (this frame's, or its size)
          // (Thu 10 Dec night, TRACK B, testing) why: the water targets' frame and size against this draw's viewport (24 at most)
          static std::vector<uint64_t> s_nr;
          const uint64_t nid = ps->hash ^ (uint64_t(vp.Height) << 40) ^ (uint64_t(vp.TopLeftY) << 24);
          if (s_nr.size() < 24 && std::find(s_nr.begin(), s_nr.end(), nid) == s_nr.end())
          {
            s_nr.push_back(nid);
            uint64_t wf = 0;
            uint32_t nw = 0, nh = 0, ww = 0, wh = 0;
            fx::WaterReadyWhy(wf, nw, nh, ww, wh);
            REXLOG_INFO("pdz_pt_full: water draw NOT READY: ps {:016x} viewport {:.0f},{:.0f} {:.0f}x{:.0f} (target host {}x{}); water targets of frame {} "
                        "(now {}), normals {}x{}, water {}x{}",
                        ps->hash, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, bound.rt[0]->host_width, bound.rt[0]->host_height, wf,
                        dev.frame_index(), nw, nh, ww, wh);
          }
        }
        if (s_wframe != dev.frame_index())
        {
          s_wframe = dev.frame_index();
          if (++s_wframes % pt::WaterCountFrames() == 0)
          {
            // (part 5, testing) the rows each kind of water draw read its reflection view with, and how old
            for (int kind = 1; kind <= 2; ++kind)
            {
              const pt::PlanarRows pr = pt::PlanarLastOf(kind);
              if (pr.have)
              {
                REXLOG_INFO("pdz_pt_full: water rows ({}): age {} frames, a {:.4f} {:.4f} {:.4f} {:.4f} | b {:.4f} {:.4f} {:.4f} {:.4f} | "
                            "w {:.4f} {:.4f} {:.4f} {:.4f}",
                            kind == 1 ? "traced pixel by pixel" : "kept from it", dev.frame_index() - pr.frame, pr.a[0], pr.a[1], pr.a[2], pr.a[3],
                            pr.b[0], pr.b[1], pr.b[2], pr.b[3], pr.w[0], pr.w[1], pr.w[2], pr.w[3]);
              }
            }
            REXLOG_INFO("pdz_pt_full: water draws (last {} frames): {} in all, traced reflection {}, kept from it: switch {}, ROV "
                        "blend {}, depth target {} (of those: traced planar view fresh {}, OLD {}, Rare's own {}), no depth write {}, "
                        "points/rects {}, alpha test {}, not ready {}{}",
                        pt::WaterCountFrames(), s_wn[0], s_wn[1], s_wn[2], s_wn[3], s_wn[4], s_wn[10], s_wn[11], s_wn[12], s_wn[5], s_wn[6], s_wn[7], s_wn[8],
                        pt::WaterNoPlanarOn() ? " (pdz_pt_water_no_planar_Tue08Dec on: every draw kept from it has NO reflection picture, not Rare's own)" : "");
            std::fill(std::begin(s_wn), std::end(s_wn), 0u);
          }
        }
      }
      SystemConstants water_system{};
      const AlphaTest alpha_test = AlphaTestFor(rs); // RB_COLORCONTROL alpha test + alpha-to-mask (native_pipeline.h)
      {
        // Built in cached memory, then copied up whole (or the previous identical upload reused: UploadSmallCb).
        SystemConstants system_local{};
        {
          SystemConstants *sc = &system_local;
          sc->alpha_func = alpha_test.func; // 0 = off, else D3DCMPFUNC = xenos + 1
          sc->alpha_ref = alpha_test.ref;
          reg::PA_SU_POINT_SIZE psz;
          psz.value = rs.point_size;
          sc->point_size[0] = float(psz.width) / 16.0f;  // 12.4 fixed point, half size in guest pixels
          sc->point_size[1] = float(psz.height) / 16.0f;
          // Guest pixels -> host NDC for the point GS (the host viewport is in host pixels, scale x guest).
          sc->point_size[2] = vp.Width > 0.0f ? 2.0f * float(tf.resolution_scale) / vp.Width : 0.0f;
          sc->point_size[3] = vp.Height > 0.0f ? 2.0f * float(tf.resolution_scale) / vp.Height : 0.0f;
          sc->flags = hv.vte_flags;
          // pdz_native_scale > 1 only (stays 0 at scale 1): the resolution scale in g_Reserved.x, for a translated
          // pixel position (PsParamGen) to be divided by it after flooring, as the SDK does; no shader reads it yet.
          if (tf.resolution_scale > 1.0f)
          {
            sc->pad[0] = uint32_t(tf.resolution_scale);
          }
          sc->pad[1] = WaterLoopMask(r, ps, vs, dev_ptr); // g_Reserved.y: stacked slots whose layers wrap (pdz_fix_water_loop)
          if (ps->manga_flags) // g_Reserved.z: the manga look round 2's object id and view-model depth (its clones only)
          {
            sc->pad[2] = manga::SystemWord(r, ps->manga_flags, hv.ndc_scale[2], hv.ndc_offset[2], alpha_test.func != 0,
                                           vs && vs->skinned);
          }
          for (uint32_t i = 0; i < 3; ++i)
          {
            sc->ndc_scale[i] = hv.ndc_scale[i];
            sc->ndc_offset[i] = hv.ndc_offset[i];
          }
          // User clip planes for the clip-plane GS (pdz_native_clip_planes; read only when the PSO has it).
          if (const uint32_t ucp = UserClipPlaneMask(rs))
          {
            UserClipPlanesToHost(r, ucp, hv, sc->clip_planes);
          }
        }
        if (water_px)
        {
          water_system = system_local;
          water_system.pad[1] |= 0x40000000u; // its normals and depth (native_hlslfix.h PatchWaterPixel)
          // (Mon 14 Dec, Part 2: pdz_pt_sea_rare_uv_Mon14Dec) Rare's sea programs: Rare's own reflection coordinate in place of the normal
          if (pt::SeaRareUv(ps->hash) && (water_system.pad[1] & 0x08000000u) == 0u)
          {
            water_system.pad[1] |= 0x08000000u;
          }
          system_local.pad[1] |= 0x80000000u; // the reflection of its own pixel
          // (Fri 11 Dec, features: pdz_pt_water_fresnel_Fri11Dec) the program mixes it by water's own reflectance (bit 29);
          // bit 28: the draw is blended by its alpha (source alpha / inverse source alpha)
          if (ps->water_fresnel && pt::WaterFresnelFor(ps->hash) && !pt::SeaRareMix(ps->hash))
          {
            system_local.pad[1] |= 0x20000000u | ((rs.blendcontrol[0] & 0x1F1Fu) == 0x0706u ? 0x10000000u : 0u);
            static std::vector<uint64_t> s_fr_said; // (testing under pdz_pt_log: each program once, 16 at most)
            if (pt::LogOn() && s_fr_said.size() < 16 && std::find(s_fr_said.begin(), s_fr_said.end(), ps->hash) == s_fr_said.end())
            {
              s_fr_said.push_back(ps->hash);
              REXLOG_INFO("pdz_pt_water_fresnel: water program {:016X} mixes its traced reflection by water's own reflectance (blend {:08X})", ps->hash,
                          rs.blendcontrol[0]);
            }
          }
        }
        system_cb = UploadSmallCb(dev, system_local, g_frame.last_system, g_frame.last_system_gpu, g_small_cb.system);
        if (sky_layer)
        {
          sky_system = system_local;
        }
      }
      if (!g_frame.vs_cb || !g_frame.ps_cb || !bool_loop_cb || !system_cb)
      {
        ++g_stats.skipped_off;
        return false;
      }

      // Descriptor tables.
      Lap(kStageConstants);
      D3D12_GPU_DESCRIPTOR_HANDLE srv_table{}, vs_samplers{}, ps_samplers{};
      // (Fri 18 Dec, item H: the Magnum in Jo's hand flickered between silver and dark in cover) the gun in a character's hand is the
      // same mesh as its first-person copy: found by the mesh alone it took Rare's painted picture in every frame that also drew the
      // copy. The draw itself says which it is: a held object's (0x4000), not Rare's first-person drawer's (0x800000, the gun's depth)
      const bool held_by_hand = (r.pt_info & 0x4000u) != 0 && (r.pt_info & 0x800000u) == 0 && !(hv.ndc_scale[2] > 0.0f);
      const bool first_person_key = pt::On() && pt::EnvSlotOff(ps->hash) >= 0 && !fx::GunTraced(dev.frame_index()) && fxrt::FirstPersonPiece(pt::GeometryKey(r), dev.frame_index());
      const bool first_person = first_person_key && !(held_by_hand && REXCVAR_GET(pdz_pt_held_gun_one_look_Fri18Dec));
      if (first_person_key && held_by_hand)
      {
        static uint32_t s_held = 0;
        if (++s_held <= 20 || s_held % 2000 == 0)
        {
          REXLOG_INFO("pdz_pt_held_gun: frame {}: a held gun's draw found as first-person by its mesh ({} so far), program {:016X}: {}", dev.frame_index(), s_held, ps->hash,
                      first_person ? "Rare's painted picture" : "kept with the other frames (the real room)");
        }
      }
      if (first_person_key && pt::SayProgram() == "gun")
      {
        static std::unordered_map<uint64_t, uint32_t> s_gun_said; // (testing, item D3) the gun's draws and how each is depth-tested
        const uint64_t what = ps->hash ^ (uint64_t(rs.depthcontrol) << 20) ^ (uint64_t(r.pt_info & 0xFFFFF000u) << 7) ^ uint64_t(hv.ndc_scale[2] * 4096.0f);
        if (s_gun_said.size() < 200 && ++s_gun_said[what] == 1)
        {
          REXLOG_INFO("pdz_pt_say: gun draw {:016X} frame {} depth control {:08X} ndc z {:.4f} + {:.4f} object {:08X} caller {:08X} blend {:08X} mask {:X} held {}", ps->hash,
                      dev.frame_index(), rs.depthcontrol, hv.ndc_scale[2], hv.ndc_offset[2], r.pt_info, r.caller, rs.blendcontrol[0], rs.color_mask, held_by_hand);
        }
      }
      // (Wed 16 Dec, part C) a character's or third-person gun's draw (object word bit 0x4000; never Rare's first-person drawer's)
      bool person_picture = false, soft_picture = false;
      if (pt::On() && pt::PersonRuleOn() && !(hv.ndc_scale[2] > 0.0f) && (r.pt_info & 0x800000u) == 0)
      {
        const bool person = (r.pt_info & 0x4000u) != 0;
        if (person || pt::EnvSlotOff(ps->hash) >= 0)
        {
          const uint64_t person_key = pt::GeometryKey(r);
          if (person)
          {
            pt::NotePerson(person_key, dev.frame_index(), (r.pt_info & 0xFFFu) != 0 && pt::HeldGunSlot((r.pt_info & 0xFFFu) - 1u),
                           (r.pt_info & 0xFFFu) != 0 && pt::HeadSlot((r.pt_info & 0xFFFu) - 1u),
                           (r.pt_info & 0xFFFu) != 0 && pt::ClubSlot((r.pt_info & 0xFFFu) - 1u));
          }
          person_picture = pt::PersonKeepsPicture(ps->hash, person_key, dev.frame_index());
          if (person_picture && person && pt::PersonSoftPicture(ps->hash, person_key))
          {
            person_picture = false;
            soft_picture = true;
          }
        }
      }
      // (Sun 20 Dec) the RCP-90's glass keeps the shine Rare painted for it
      const bool rare_gun_pane = ps && pt::On() && pt::GunPaneRare(ps->hash, (r.pt_info & 0x842000u) != 0 || hv.ndc_scale[2] > 0.0f ||
                                                                               ((r.pt_info & 0xFFFu) != 0 && pt::HeldGunSlot((r.pt_info & 0xFFFu) - 1u)));
      // (Wed 23 Dec, the fixes job, item 3) one of the Mansion's listed round-window pieces: Rare's own draw, his painted reflection
      const bool rare_window_pane = ps && pt::On() && pt::RoundWindowPane(r, ps->hash);
      person_picture = person_picture || rare_gun_pane || rare_window_pane;
      // (Wed 16 Dec, B7: pdz_pt_seethrough_light_Wed16Dec) a see-through draw (blended, no depth write, after Rare's see-through depth
      // rebuild) that reads Rare's light picture gets it averaged: worked out at the frame's first such draw
      D3D12_CPU_DESCRIPTOR_HANDLE see_through_light{};
      // (Tue 22 Dec night, T2 item B) a layer Rare blends over a surface: one of its MATERIAL programs drawn by its see-through
      // drawer, blended, depth tested, no depth written (the snow laid over the rock below the Mansion's snow caps; no other
      // material program is ever drawn so). pdz_pt_layer_light_as_base_Tue22Dec: it reads the light the surface under it reads
      const bool layer_draw = ps && pt::FullOn() && !s_inset_pass && !g_frame.water_px && r.caller == 0x82710E30u && (rs.depthcontrol & 2u) != 0 &&
                              rs.blendcontrol[0] != 0x00010001u && (rs.depthcontrol & 4u) == 0 && pt::IsMaterialProgram(ps->hash);
      if (pt::SeeThroughLightOn() && !s_inset_pass && !g_frame.water_px && r.caller == 0x82710E30u && (rs.depthcontrol & 2u) != 0 && rs.blendcontrol[0] != 0x00010001u &&
          (rs.depthcontrol & 4u) == 0 && !fx::IsAmbientShader(ps->hash) && !fx::IsLightShader(ps->hash) && !(layer_draw && pt::LayerLightAsBaseOn()))
      {
        static std::vector<uint64_t> s_st_ps;
        if (pt::LogOn() && s_st_ps.size() < 40 && std::find(s_st_ps.begin(), s_st_ps.end(), ps->hash) == s_st_ps.end())
        {
          s_st_ps.push_back(ps->hash);
          std::string line;
          for (const ShaderTexture &t : ps->textures)
          {
            const FetchDecoded df = DecodeFetch(r.fetch_be + t.slot * shadow::dev::kFetchConstantBytes);
            if (df.width >= 1000)
            {
              line += fmt::format(" | {}: {}", t.slot, fx::LightPictureDiag(df.base_address, dev.frame_index()));
            }
          }
          REXLOG_INFO("pdz_pt_seethrough_light: see-through {:016X}, after the rebuild {}{}", ps->hash, g_fx_rebuild_frame == dev.frame_index(), line);
        }
        for (const ShaderTexture &t : ps->textures)
        {
          if (t.dim != TexDim::k2D)
          {
            continue;
          }
          const FetchDecoded lf = DecodeFetch(r.fetch_be + t.slot * shadow::dev::kFetchConstantBytes);
          if (lf.base_address == 0 || lf.base_address != fx::SceneBase())
          {
            continue;
          }
          {
            const TextureView lv = Textures::Get().Lookup(lf);
            if (lv.texture && lv.srv.ptr)
            {
              if (!(lv.texture->state & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE))
              {
                Textures::Get().Transition(*lv.texture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
              }
              if (fx::SeeThroughLight(dev, lv.srv))
              {
                // (passes of their own: the draw's own targets again, and everything the list had is set anew)
                D3D12_CPU_DESCRIPTOR_HANDLE rtvs[4] = {};
                uint32_t n = 0;
                for (; n < tf.rt_count && n < 4 && bound.rt[n]; ++n)
                {
                  Surfaces::Get().Transition(*bound.rt[n], D3D12_RESOURCE_STATE_RENDER_TARGET);
                  rtvs[n] = bound.rt[n]->view;
                }
                dev.list()->OMSetRenderTargets(n, rtvs, FALSE, bound.ds ? &bound.ds->view : nullptr);
                Surfaces::Get().ForgetBoundTargets();
                g_frame.root_signature_set = false;
                g_frame.last_pso = nullptr;
                g_frame.ls = {};
              }
            }
            see_through_light = fx::SeeThroughSrv(dev.frame_index());
          }
          static uint32_t s_st_said = 0;
          if (pt::LogOn() && s_st_said < 24)
          {
            ++s_st_said;
            REXLOG_INFO("pdz_pt_seethrough_light: {:016X} reads the copy of the scene {:08X} at slot {} (relit: {})", ps->hash, lf.base_address, t.slot,
                        see_through_light.ptr != 0);
          }
          break;
        }
      }
      // (Sat 19 Dec night, item B) a see-through piece the traced scene has no reflection for: Rare's painted picture stays
      const bool blended = (r.caller == 0x82710E30u || (rs.depthcontrol & 4u) == 0) && rs.blendcontrol[0] != 0x00010001u;
      const bool see_through_picture = blended && pt::On() && REXCVAR_GET(pdz_pt_seethrough_picture_Sat19Dec) && pt::EnvSlotOff(ps->hash) >= 0 &&
                                       pt::GlassEnvSlotOff(ps->hash) < 0 && !g_frame.water_px && pt::PlanarSlot(ps->hash) < 0 &&
                                       pt::PaneUv(ps->hash, r.census, rs.blendcontrol[0]) < 0;
      if (REXCVAR_GET(pdz_pt_person_log_Sat19Dec) && pt::On() && pt::EnvSlotOff(ps->hash) >= 0 && (blended || (r.pt_info & 0x4000u) != 0 || person_picture || first_person))
      {
        static std::unordered_map<uint64_t, uint32_t> s_seen, s_look;
        const uint32_t look = (first_person ? 1u : 0u) | (person_picture ? 2u : 0u) | (see_through_picture ? 4u : 0u) | (blended ? 8u : 0u);
        const uint64_t lk = pt::GeometryKey(r) ^ (uint64_t(r.pt_info & 0xFFFu) << 48) ^ uint64_t(hv.ndc_scale[2] > 0.0f) ^ (uint64_t(r.caller) << 8);
        const auto it = s_look.find(lk);
        const bool turned = it != s_look.end() && it->second != look;
        if (s_look.size() < 5000)
        {
          s_look[lk] = look;
        }
        const uint64_t what = ps->hash ^ (uint64_t(r.pt_info) << 13) ^ (uint64_t(r.caller) << 31) ^ (uint64_t(rs.blendcontrol[0]) << 7) ^ look;
        if (s_seen.size() < 1500 && (++s_seen[what] == 1 || (turned && s_seen[what] < 8)))
        {
          REXLOG_INFO("pdz_pt_person_log: frame {} {}program {:016X} piece {:016X} object {:08X} caller {:08X} blend {:08X} depth {:08X} ndc z {:.3f} tris {}: first-person {} keeps "
                      "picture {} see-through keeps {} blended {}", dev.frame_index(), turned ? "CHANGED " : "", ps->hash, pt::GeometryKey(r), r.pt_info, r.caller, rs.blendcontrol[0],
                      rs.depthcontrol, hv.ndc_scale[2], draw_count / 3, first_person, person_picture, see_through_picture, blended);
        }
      }
      const bool srv_bound = BindSrvTable(dev, r, vs, ps, srv_table, first_person || person_picture || see_through_picture, see_through_light, soft_picture);
      if (ps->hash == 0xEDCCE21F19A013D1ull && dev_ptr)
      {
        float c4[4];
        DeviceConst(dev_ptr, shadow::dev::kPsAluConstants, 4, c4);
        fx::NoteRareLaUv(c4[0], c4[1]); // (Thu 10 Dec) where Rare's tone map reads La (its c[4].xy)
      }
      Lap(kStageTables);
      if (!srv_bound || !BindSamplerTable(dev, r, vs, vs_samplers) || !BindSamplerTable(dev, r, ps, ps_samplers, jittered, ps && pt::On() && pt::PlanarSlot(ps->hash) >= 0 && fx::PlanarView(dev.frame_index()).ptr ? pt::PlanarSlot(ps->hash) : -1))
      {
        ++g_stats.skipped_descriptors; // a descriptor ring is full (warned once per frame by the device)
        return false;
      }
      // 7e3 blend mode 2 (native_blend7e3.h): render target 0 leaves the output merger and becomes the pixel shader's
      // rasterizer-ordered view (u0); the depth target stays bound. The next draw's BindTargets transitions it back.
      D3D12_GPU_DESCRIPTOR_HANDLE rov_table{};
      if (pipe->blend7e3 == blend7e3::kRov)
      {
        HostSurface *rov_surface = bound.rt[0];
        const Descriptor u = (rov_surface && rov_surface->uav_7e3) ? dev.AllocSrv(1) : Descriptor{};
        if (!u.cpu.ptr)
        {
          ++g_stats.skipped_descriptors;
          return false;
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
        uav_desc.Format = rov_surface->view_format; // R16G16B16A16_FLOAT
        uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        dev.device()->CreateUnorderedAccessView(rov_surface->resource, nullptr, &uav_desc, u.cpu);
        Surfaces::Get().Transition(*rov_surface, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->OMSetRenderTargets(0, nullptr, FALSE, bound.ds ? &bound.ds->view : nullptr);
        Surfaces::Get().ForgetBoundTargets(); // pdz_native_state_filter: the next BindTargets sets its targets again
        rov_table = u.gpu;
      }

      // (part 5) Rare's water: first its rippled normals and depth, by its own program, then what each of those pixels reflects;
      // the draw itself follows and reads that
      if (water_px)
      {
        fx::WaterReset(dev);
        RenderState rs_w = rs;
        rs_w.depthcontrol &= ~4u;
        rs_w.stencilrefmask &= ~0x00FF0000u; // (the draw itself writes the stencil, once)
        rs_w.stencilrefmask_bf &= ~0x00FF0000u;
        rs_w.blendcontrol[0] = 0x00010001u;
        rs_w.color_mask = 0xFu;
        TargetFormats tf_w{};
        tf_w.rt_count = 1;
        tf_w.rt[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
        tf_w.ds = tf.ds;
        tf_w.depth_float24 = tf.depth_float24;
        tf_w.resolution_scale = tf.resolution_scale;
        // (Mon 7 Dec, TRACK B, pdz_pt_water_mask_Mon07Dec) the normals drawn with a depth target of their own: no depth or stencil
        // test, depth written, so the trace pass can be run for this draw's pixels alone. (Pixels the game's own depth would have
        // refused are traced too: the draw that follows never reads them.)
        const bool mask_w = pt::WaterMaskOn() && tf.ds != DXGI_FORMAT_UNKNOWN;
        if (mask_w)
        {
          rs_w.depthcontrol = (rs_w.depthcontrol & ~0x71u) | 0x76u; // no stencil; depth on, written, always passes
        }
        const Pipeline *pipe_w = pipelines.Lookup(vs, ps, args.prim, rs_w, tf_w, reset.cut);
        const UploadSlice ws = dev.Upload(sizeof(water_system), 256);
        if (pipe_w && pipe_w->pso && ws.cpu)
        {
          std::memcpy(ws.cpu, &water_system, sizeof(water_system));
          const D3D12_CPU_DESCRIPTOR_HANDLE rtv = fx::WaterBegin(dev);
          // (the game's own draw is depth-tested, nearer wins: the trace pass leaves out the water behind a solid surface)
          const uint32_t zfunc_w = (rs.depthcontrol >> 4) & 7u;
          const bool mask_test = (rs.depthcontrol & 2u) != 0 && (zfunc_w == 1u || zfunc_w == 3u || zfunc_w == 4u || zfunc_w == 6u);
          const D3D12_CPU_DESCRIPTOR_HANDLE mask_dsv = mask_w ? fx::WaterMaskBegin(dev, tf.ds, mask_test) : D3D12_CPU_DESCRIPTOR_HANDLE{};
          list->OMSetRenderTargets(1, &rtv, FALSE, mask_dsv.ptr ? &mask_dsv : &bound.ds->view);
          list->SetGraphicsRootSignature(pipelines.root_signature());
          list->SetPipelineState(pipe_w->pso);
          list->IASetPrimitiveTopology(topo.topology);
          list->RSSetViewports(1, &vp);
          list->RSSetScissorRects(1, &scissor);
          if (pipe_w->stencil)
          {
            reg::RB_STENCILREFMASK srm;
            srm.value = rs.stencilrefmask;
            list->OMSetStencilRef(srm.stencilref);
          }
          if (pipe_w->shader_depth_bias)
          {
            float depth_constants[kRootConstDepthCount];
            depth20e4::Constants(rs, topo.type == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, tf.resolution_scale, depth_constants);
            list->SetGraphicsRoot32BitConstants(kRootConstDepth, kRootConstDepthCount, depth_constants, 0);
          }
          list->SetGraphicsRootConstantBufferView(kRootCbvFloatVs, g_frame.vs_cb);
          list->SetGraphicsRootConstantBufferView(kRootCbvFloatPs, g_frame.ps_cb);
          list->SetGraphicsRootConstantBufferView(kRootCbvBoolLoop, bool_loop_cb);
          list->SetGraphicsRootConstantBufferView(kRootCbvSystem, ws.gpu);
          list->SetGraphicsRootDescriptorTable(kRootSrvTable, srv_table);
          list->SetGraphicsRootDescriptorTable(kRootSamplerVs, vs_samplers);
          list->SetGraphicsRootDescriptorTable(kRootSamplerPs, ps_samplers);
          if (vb_slots)
          {
            list->IASetVertexBuffers(0, vb_slots, vbv);
          }
          if (use_index)
          {
            list->IASetIndexBuffer(&ibv);
            list->DrawIndexedInstanced(draw_count, 1, 0, base_vertex_location, 0);
          }
          else
          {
            list->DrawInstanced(draw_count, 1, 0, 0);
          }
          // (Mon 21 Dec night, C2: pdz_pt_water_own_fog_Sun20Dec) Rare's fog of this draw (c30: distance scale, offset), for its traced picture
          const bool own_fog = REXCVAR_GET(pdz_pt_water_own_fog_Sun20Dec);
          if (own_fog)
          {
            float wf[4], wc[4];
            DeviceConst(dev_ptr, shadow::dev::kPsAluConstants, 30, wf);
            pt::FogColour(wc);
            if (std::isfinite(wf[0]) && std::isfinite(wf[1]))
            {
              fxrt::SetFog(wf[0], wf[1], wc);
            }
          }
          fx::WaterTrace(dev, waterfall, !waterfall && !bare_water && pt::WaterThrough(ps->hash), !waterfall && !bare_water && ps->water_fresnel && pt::WaterFresnelFor(ps->hash) && !pt::SeaRareMix(ps->hash), bare_water, pt::WaterPaintedSlot(ps->hash) >= 0 && pt::WaterPaintedRippleOn(ps->hash));
          if (own_fog)
          {
            float gf[2], gc[3];
            pt::Fog(gf);
            pt::FogColour(gc);
            fxrt::SetFog(gf[0], gf[1], gc);
          }
          // the draw's own targets again, and everything the list had (the state below is set anew)
          D3D12_CPU_DESCRIPTOR_HANDLE rtvs[4] = {};
          uint32_t n = 0;
          for (; n < tf.rt_count && n < 4 && bound.rt[n]; ++n)
          {
            rtvs[n] = bound.rt[n]->view;
          }
          list->OMSetRenderTargets(n, rtvs, FALSE, &bound.ds->view);
          Surfaces::Get().ForgetBoundTargets();
        }
        g_frame.root_signature_set = false;
        g_frame.last_pso = nullptr;
        g_frame.ls = {};
      }

      // (Wed 9 Dec 13:20, TRACK B: pdz_pt_rr_particles_Wed09Dec) Rare's effects alone, for Ray Reconstruction's mask: a draw into
      // the scene's picture that is a line (the lasers: opaque lines drawn before the see-through depth rebuild) or a blended
      // draw without depth writes after that rebuild (sparks, dust, smoke, glows; not glass, not water) is drawn once more, by
      // its own program, blend and depth test, into a layer cleared to black. The draw itself follows unchanged
      if (REXCVAR_GET(pdz_pt_shaft_census_Sat19Dec) && ps && vs && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 && bound.ds &&
          rs.blendcontrol[0] != 0x00010001u && (rs.depthcontrol & 4u) == 0 && !shafts::IsShaft(r.caller))
      {
        shafts::Note(shafts::g_others, ps->hash, vs->hash, r.caller, rs.blendcontrol[0], draw_count, DecodeFetch(r.fetch_be));
      }
      if (pt::RrParticlesOn() && !water_px && pipe->blend7e3 != blend7e3::kRov && tf.rt_count >= 1 && bound.rt[0] && bound.ds)
      {
        const bool lines = args.prim == uint32_t(xenos::PrimitiveType::kLineList) || args.prim == uint32_t(xenos::PrimitiveType::kLineStrip) ||
                           args.prim == uint32_t(xenos::PrimitiveType::kLineLoop);
        const bool blended = rs.blendcontrol[0] != 0x00010001u && (rs.depthcontrol & 4u) == 0 && g_fx_rebuild_frame == dev.frame_index() &&
                             pt::GlassUv(ps->hash) < 0;
        ColourResolveNote rn_e;
        if ((lines || blended) && fx::SceneResolve(rn_e) && bound.rt[0]->guest == rn_e.src_guest)
        {
          RenderState rs_e = rs;
          rs_e.depthcontrol &= ~4u; // (the draw itself writes the depth)
          rs_e.stencilrefmask &= ~0x00FF0000u;
          rs_e.stencilrefmask_bf &= ~0x00FF0000u;
          TargetFormats tf_e = tf;
          tf_e.rt_count = 1;
          const Pipeline *pipe_e = pipelines.Lookup(vs, ps, args.prim, rs_e, tf_e, reset.cut);
          const D3D12_CPU_DESCRIPTOR_HANDLE rtv_e = pipe_e && pipe_e->pso && pipe_e->blend7e3 != blend7e3::kRov
                                                        ? fx::EffectsLayerBegin(dev, tf.rt[0], bound.rt[0]->host_width, bound.rt[0]->host_height)
                                                        : D3D12_CPU_DESCRIPTOR_HANDLE{};
          if (rtv_e.ptr)
          {
            Surfaces::Get().Transition(*bound.ds, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            list->OMSetRenderTargets(1, &rtv_e, FALSE, &bound.ds->view);
            list->SetGraphicsRootSignature(pipelines.root_signature());
            list->SetPipelineState(pipe_e->pso);
            list->IASetPrimitiveTopology(topo.topology);
            list->RSSetViewports(1, &vp);
            list->RSSetScissorRects(1, &scissor);
            if (pipe_e->stencil)
            {
              reg::RB_STENCILREFMASK srm;
              srm.value = rs.stencilrefmask;
              list->OMSetStencilRef(srm.stencilref);
            }
            if (pipe_e->shader_depth_bias)
            {
              float depth_constants[kRootConstDepthCount];
              depth20e4::Constants(rs, topo.type == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, tf.resolution_scale, depth_constants);
              list->SetGraphicsRoot32BitConstants(kRootConstDepth, kRootConstDepthCount, depth_constants, 0);
            }
            list->SetGraphicsRootConstantBufferView(kRootCbvFloatVs, g_frame.vs_cb);
            list->SetGraphicsRootConstantBufferView(kRootCbvFloatPs, g_frame.ps_cb);
            list->SetGraphicsRootConstantBufferView(kRootCbvBoolLoop, bool_loop_cb);
            list->SetGraphicsRootConstantBufferView(kRootCbvSystem, system_cb);
            list->SetGraphicsRootDescriptorTable(kRootSrvTable, srv_table);
            list->SetGraphicsRootDescriptorTable(kRootSamplerVs, vs_samplers);
            list->SetGraphicsRootDescriptorTable(kRootSamplerPs, ps_samplers);
            if (vb_slots)
            {
              list->IASetVertexBuffers(0, vb_slots, vbv);
            }
            if (use_index)
            {
              list->IASetIndexBuffer(&ibv);
              list->DrawIndexedInstanced(draw_count, 1, 0, base_vertex_location, 0);
            }
            else
            {
              list->DrawInstanced(draw_count, 1, 0, 0);
            }
            // the draw's own targets again, and everything the list had (the state below is set anew)
            D3D12_CPU_DESCRIPTOR_HANDLE rtvs[4] = {};
            uint32_t n = 0;
            for (; n < tf.rt_count && n < 4 && bound.rt[n]; ++n)
            {
              rtvs[n] = bound.rt[n]->view;
            }
            list->OMSetRenderTargets(n, rtvs, FALSE, &bound.ds->view);
            Surfaces::Get().ForgetBoundTargets();
            g_frame.root_signature_set = false;
            g_frame.last_pso = nullptr;
            g_frame.ls = {};
          }
        }
      }

      // (Tue 22 Dec night, T2 item B, part 2: pdz_pt_layer_guide_Tue22Dec) Rare's blended layers for Ray Reconstruction's colour
      // guide: the layer draw is drawn twice more by its own program, opacity and depth test into a picture of its own, first
      // with white in the place of Rare's light picture (colour over, by the layer's opacity; alpha = the cover so far), then
      // with no light at all, taken away again by the same opacity. What is left is the layer's colour x its opacity (its
      // glow, its fog colour and its highlight cancel); the guide pass lays it over the traced surface's colour. The draw
      // itself follows unchanged
      if (layer_draw && pt::LayerGuideOn() && vs && pipe->blend7e3 != blend7e3::kRov && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 && bound.ds &&
          bound.ds->width == 1280 && bound.ds->height == 720 && MainViewWidth(vp.Width, bound.rt[0]->host_width) &&
          MainViewHeight(vp.Height, bound.rt[0]->host_height) && fx::PathTraced(dev.frame_index()) && !(r.reserved & 0x4000u))
      {
        RenderState rs_l = rs;
        rs_l.color_mask = 0xFu;
        TargetFormats tf_l{};
        tf_l.rt_count = 1;
        tf_l.rt[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
        tf_l.ds = tf.ds;
        tf_l.depth_float24 = tf.depth_float24;
        tf_l.resolution_scale = tf.resolution_scale;
        rs_l.blendcontrol[0] = 0x07010706u; // colour: source x its alpha + target x (1 - alpha); alpha: source + target x (1 - alpha)
        const Pipeline *pipe_a = pipelines.Lookup(vs, ps, args.prim, rs_l, tf_l, reset.cut);
        rs_l.blendcontrol[0] = 0x01000186u; // colour: target - source x its alpha; alpha: the target's
        const Pipeline *pipe_b = pipelines.Lookup(vs, ps, args.prim, rs_l, tf_l, reset.cut);
        const D3D12_CPU_DESCRIPTOR_HANDLE white_l = fx::LayerGuideWhite(dev);
        D3D12_GPU_DESCRIPTOR_HANDLE table_a{}, table_b{};
        if (pipe_a && pipe_a->pso && pipe_a->blend7e3 != blend7e3::kRov && pipe_b && pipe_b->pso && pipe_b->blend7e3 != blend7e3::kRov && white_l.ptr &&
            BindSrvTable(dev, r, vs, ps, table_a, first_person || person_picture || see_through_picture, white_l, soft_picture, 0x3C6EF372FE94F82Bull) &&
            BindSrvTable(dev, r, vs, ps, table_b, first_person || person_picture || see_through_picture, PipelineCache::Get().null_srv_block(), soft_picture,
                         0xA54FF53A5F1D36F1ull))
        {
          const D3D12_CPU_DESCRIPTOR_HANDLE rtv_l = fx::LayerGuideBegin(dev, bound.rt[0]->host_width, bound.rt[0]->host_height);
          if (rtv_l.ptr)
          {
            Surfaces::Get().Transition(*bound.ds, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            list->OMSetRenderTargets(1, &rtv_l, FALSE, &bound.ds->view);
            list->SetGraphicsRootSignature(pipelines.root_signature());
            list->IASetPrimitiveTopology(topo.topology);
            list->RSSetViewports(1, &vp);
            list->RSSetScissorRects(1, &scissor);
            if (pipe_a->stencil)
            {
              reg::RB_STENCILREFMASK srm;
              srm.value = rs.stencilrefmask;
              list->OMSetStencilRef(srm.stencilref);
            }
            if (pipe_a->shader_depth_bias)
            {
              float depth_constants[kRootConstDepthCount];
              depth20e4::Constants(rs, topo.type == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, tf.resolution_scale, depth_constants);
              list->SetGraphicsRoot32BitConstants(kRootConstDepth, kRootConstDepthCount, depth_constants, 0);
            }
            list->SetGraphicsRootConstantBufferView(kRootCbvFloatVs, g_frame.vs_cb);
            list->SetGraphicsRootConstantBufferView(kRootCbvFloatPs, g_frame.ps_cb);
            list->SetGraphicsRootConstantBufferView(kRootCbvBoolLoop, bool_loop_cb);
            list->SetGraphicsRootConstantBufferView(kRootCbvSystem, system_cb);
            list->SetGraphicsRootDescriptorTable(kRootSamplerVs, vs_samplers);
            list->SetGraphicsRootDescriptorTable(kRootSamplerPs, ps_samplers);
            if (vb_slots)
            {
              list->IASetVertexBuffers(0, vb_slots, vbv);
            }
            if (use_index)
            {
              list->IASetIndexBuffer(&ibv);
            }
            for (int pass_l = 0; pass_l < 2; ++pass_l)
            {
              list->SetPipelineState(pass_l == 0 ? pipe_a->pso : pipe_b->pso);
              list->SetGraphicsRootDescriptorTable(kRootSrvTable, pass_l == 0 ? table_a : table_b);
              if (use_index)
              {
                list->DrawIndexedInstanced(draw_count, 1, 0, base_vertex_location, 0);
              }
              else
              {
                list->DrawInstanced(draw_count, 1, 0, 0);
              }
            }
            // the draw's own targets again, and everything the list had (the state below is set anew)
            D3D12_CPU_DESCRIPTOR_HANDLE rtvs[4] = {};
            uint32_t n = 0;
            for (; n < tf.rt_count && n < 4 && bound.rt[n]; ++n)
            {
              rtvs[n] = bound.rt[n]->view;
            }
            list->OMSetRenderTargets(n, rtvs, FALSE, &bound.ds->view);
            Surfaces::Get().ForgetBoundTargets();
            g_frame.root_signature_set = false;
            g_frame.last_pso = nullptr;
            g_frame.ls = {};
          }
        }
      }

      // Record.
      Lap(kStageSamplers);
      if (g_frame.list_epoch != dev.list_epoch())
      {
        g_frame.list_epoch = dev.list_epoch();
        g_frame.root_signature_set = false;
        g_frame.last_pso = nullptr;
        g_frame.ls = {}; // pdz_native_state_filter: a new / reset list or a pass's own pipeline: nothing known
      }
      if (!g_frame.root_signature_set)
      {
        list->SetGraphicsRootSignature(pipelines.root_signature());
        g_frame.root_signature_set = true;
        g_frame.ls = {}; // the root arguments are bound anew after a root signature is set
      }
      bool ei_break = false, ei_break_bindless = false; // docs/EXECUTE_INDIRECT.md counters
      if (g_frame.last_pso != pipe->pso)
      {
        list->SetPipelineState(pipe->pso);
        g_frame.last_pso = pipe->pso;
        ++g_ei.pso;
        ei_break = ei_break_bindless = true;
      }
      // pdz_native_state_filter (stage 2 M5 drawcost3): a state call whose value equals what the list has (this list
      // epoch, set by the draw path) is not made again. The list state (ls) is kept either way.
      FrameState::ListState &ls = g_frame.ls;
      const bool filter = REXCVAR_GET(pdz_native_state_filter);
      uint32_t calls_skipped = 0;
      if (!filter || !ls.topology_valid || ls.topology != topo.topology)
      {
        list->IASetPrimitiveTopology(topo.topology);
        ls.topology = topo.topology;
        ls.topology_valid = true;
        ++g_ei.topology;
        ei_break = ei_break_bindless = true;
      }
      else
      {
        ++calls_skipped;
      }
      if (!filter || !ls.viewport_valid || std::memcmp(&ls.viewport, &vp, sizeof(vp)) != 0)
      {
        list->RSSetViewports(1, &vp);
        ls.viewport = vp;
        ls.viewport_valid = true;
        ++g_ei.viewport;
        ei_break = ei_break_bindless = true;
      }
      else
      {
        ++calls_skipped;
      }
      if (!filter || !ls.scissor_valid || std::memcmp(&ls.scissor, &scissor, sizeof(scissor)) != 0)
      {
        list->RSSetScissorRects(1, &scissor);
        ls.scissor = scissor;
        ls.scissor_valid = true;
        ei_break = ei_break_bindless = true;
      }
      else
      {
        ++calls_skipped;
      }
      if (pipe->stencil)
      {
        reg::RB_STENCILREFMASK srm;
        srm.value = rs.stencilrefmask;
        const UINT ref = srm.stencilref;
        if (!filter || !ls.stencil_valid || ls.stencil_ref != ref)
        {
          list->OMSetStencilRef(ref);
          ls.stencil_ref = ref;
          ls.stencil_valid = true;
          ++g_ei.stencil;
          ei_break = ei_break_bindless = true;
        }
        else
        {
          ++calls_skipped;
        }
      }
      if (pipe->uses_blend_factor)
      {
        if (!filter || !ls.blend_valid || std::memcmp(ls.blend_factor, rs.blend_factor, sizeof(ls.blend_factor)) != 0)
        {
          list->OMSetBlendFactor(rs.blend_factor);
          std::memcpy(ls.blend_factor, rs.blend_factor, sizeof(ls.blend_factor));
          ls.blend_valid = true;
          ++g_ei.blend;
          ei_break = ei_break_bindless = true;
        }
        else
        {
          ++calls_skipped;
        }
      }
      if (pipe->shader_depth_bias)
      {
        // SV_Depth 20e4 variant: this draw's polygon offset (front / back) for the shader (native_depth20e4.h).
        float depth_constants[kRootConstDepthCount];
        depth20e4::Constants(rs, topo.type == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, tf.resolution_scale,
                             depth_constants);
        list->SetGraphicsRoot32BitConstants(kRootConstDepth, kRootConstDepthCount, depth_constants, 0);
        depth20e4::CountDraw();
        ++g_ei.root_constants;
        ei_break = ei_break_bindless = true;
      }
      if (rov_table.ptr)
      {
        // 7e3 blend mode 2: the surface view and this draw's blend state for the shader's output merger.
        static_assert(blend7e3::kConstantCount == kRootConstBlend7e3Count);
        uint32_t blend_constants[blend7e3::kConstantCount];
        blend7e3::Constants(rs, blend_constants);
        list->SetGraphicsRootDescriptorTable(kRootUavEdram7e3, rov_table);
        list->SetGraphicsRoot32BitConstants(kRootConstBlend7e3, kRootConstBlend7e3Count, blend_constants, 0);
        ++g_ei.root_constants;
        ei_break = ei_break_bindless = true;
      }
      if (pipe->blend7e3)
      {
        blend7e3::CountDraw(pipe->blend7e3);
      }
      {
        static_assert(kRootCbvFloatVs == 0 && kRootCbvFloatPs == 1 && kRootCbvBoolLoop == 2 && kRootCbvSystem == 3,
                      "ListState::cbv is indexed by the root parameter");
        const D3D12_GPU_VIRTUAL_ADDRESS cbvs[4] = {g_frame.vs_cb, g_frame.ps_cb, bool_loop_cb, system_cb};
        for (uint32_t i = 0; i < 4; ++i)
        {
          if (!filter || ls.cbv[i] != cbvs[i])
          {
            list->SetGraphicsRootConstantBufferView(i, cbvs[i]);
            ls.cbv[i] = cbvs[i];
            ++(i == 0 ? g_ei.cbv_vs : i == 1 ? g_ei.cbv_ps : g_ei.cbv_other);
          }
          else
          {
            ++calls_skipped;
          }
        }
        const uint32_t table_params[3] = {kRootSrvTable, kRootSamplerVs, kRootSamplerPs};
        const D3D12_GPU_DESCRIPTOR_HANDLE tables[3] = {srv_table, vs_samplers, ps_samplers};
        for (uint32_t i = 0; i < 3; ++i)
        {
          if (!filter || ls.table[i] != tables[i].ptr)
          {
            list->SetGraphicsRootDescriptorTable(table_params[i], tables[i]);
            ls.table[i] = tables[i].ptr;
            ++(i == 0 ? g_ei.srv_table : g_ei.sampler_table);
            ei_break = true;
          }
          else
          {
            ++calls_skipped;
          }
        }
      }
      if (vb_slots)
      {
        if (!filter || !ls.vb_valid || ls.vb_slots != vb_slots ||
            std::memcmp(ls.vbv, vbv, sizeof(D3D12_VERTEX_BUFFER_VIEW) * vb_slots) != 0)
        {
          list->IASetVertexBuffers(0, vb_slots, vbv);
          ++g_ei.vb;
          ls.vb_slots = vb_slots;
          std::memcpy(ls.vbv, vbv, sizeof(D3D12_VERTEX_BUFFER_VIEW) * vb_slots);
          ls.vb_valid = true;
        }
        else
        {
          ++calls_skipped;
        }
      }
      // Frame trace: pipeline statistics + occlusion per draw (resolved and logged at the end of the frame).
      int32_t trace_query = -1;
      if (FrameTraceActive() && InitTraceQueries(dev))
      {
        if (g_tq.frame != dev.frame_index())
        {
          g_tq.frame = dev.frame_index();
          g_tq.count = 0;
        }
        if (g_tq.count < TraceQueries::kMax)
        {
          trace_query = int32_t(g_tq.count++);
          g_tq.sequence[trace_query] = r.sequence;
          list->BeginQuery(g_tq.stats, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, UINT(trace_query));
          list->BeginQuery(g_tq.occlusion, D3D12_QUERY_TYPE_OCCLUSION, UINT(trace_query));
        }
      }
      if (pipe->manga_id) // the manga look round 2: the object-id target as render target 7 (its clones only)
      {
        manga::BindIdTarget(dev, bound, tf.rt_count);
      }
      if (pipe->manga_fx) // (overnight C4) Comic's effect mask as render target 6 (its effect clones only)
      {
        manga::BindFxTarget(dev, bound, tf.rt_count);
      }
      if (use_index)
      {
        if (!filter || !ls.ib_valid || std::memcmp(&ls.ibv, &ibv, sizeof(ibv)) != 0)
        {
          list->IASetIndexBuffer(&ibv);
          ++g_ei.ib;
          ls.ibv = ibv;
          ls.ib_valid = true;
        }
        else
        {
          ++calls_skipped;
        }
        if (!(r.reserved & 0x4000u)) // (Thu 3 Dec) not a draw of a room added for the traced scene only
        {
          list->DrawIndexedInstanced(draw_count, 1, 0, base_vertex_location, 0);
        }
      }
      else if (!(r.reserved & 0x4000u))
      {
        list->DrawInstanced(draw_count, 1, 0, 0);
      }
      // (Thu 3 Dec, testing; off = one test) the census of the main scene's draws by pixel program
      if (pt::CensusOn() && bound.ds && bound.ds->width == 1280 && bound.ds->height == 720 && tf.rt_count >= 1 && bound.rt[0] &&
          bound.rt[0]->width >= 1000)
      {
        pt::CensusDraw(dev, r, ps->hash, vs ? vs->hash : 0, rs.blendcontrol[0], rs.depthcontrol, alpha_test.func != 0, draw_count,
                       uint32_t(tf.rt_count),
                       (uint32_t(args.prim) << 8) | (topo.expand ? 1u : 0u) | (topo.rects ? 2u : 0u) | (topo.points ? 4u : 0u));
      }
      // (part 2) a scene draw into Rare's planar reflection view (384x384, with depth): the view matrix Rare set for it
      // (the pass may draw into a corner of a larger surface: by its viewport, 384 x 384 guest pixels)
      if (bound.rt[0] && (rs.depthcontrol & 2u) && draw_count > 6 && tf.resolution_scale >= 1 &&
          std::fabs(vp.Width - 384.0f * float(tf.resolution_scale)) < 2.0f && std::fabs(vp.Height - 384.0f * float(tf.resolution_scale)) < 2.0f &&
          pt::PlanarSlot(0x8df5155166f5b474ull) >= 0)
      {
        pt::PlanarViewNote(dev, r.sequence);
      }
      // (part 2) a draw of a program with Rare's planar reflection view, in the main view: its mirrored camera
      if (ps && bound.rt[0] && bound.rt[0]->width >= 1000 && pt::PlanarSlot(ps->hash) >= 0)
      {
        pt::PlanarNote(dev, dev_ptr + shadow::dev::kPsAluConstants, !ps->water_pixel ? 0 : g_frame.water_px ? 1 : 2);
      }
      // (day) flash lights: Rare's particle batches (one caller) in the main view
      if (r.caller == 0x825F1260u && args.user_data && vs && bound.rt[0] && bound.rt[0]->width >= 1000 && pt::FlashOn())
      {
        pt::FlashQuads(dev, base, dev_ptr, r, vs->hash, rs.blendcontrol[0], args.data, args.stride, args.vertex_count);
      }
      if (args.user_data && vs && ps && bound.rt[0] && bound.rt[0]->width >= 1000 && pt::FxQuadsOn())
      {
        pt::FxQuads(dev, dev_ptr, r, vs->hash, ps->hash, rs.blendcontrol[0], view::Ptr(base, args.data, args.vertex_count * args.stride), args.stride, args.vertex_count,
                    alpha_test.func, alpha_test.ref);
      }
      if (pt::FlashProbeOn() && ps && (rs.blendcontrol[0] != 0x00010001u || alpha_test.func != 0) && tf.rt_count >= 1 && bound.rt[0] &&
          bound.rt[0]->width >= 1000)
      {
        pt::FlashProbe(dev, base, dev_ptr, r, ps->hash, vs ? vs->hash : 0, rs.blendcontrol[0], rs.depthcontrol, args.prim, args.user_data,
                       args.data, args.stride, args.vertex_count, draw_count);
      }
      // (Fri 4 Dec, part 4) the level's own draws into Rare's shadow map (marked by the mesh drawer's hook): the pieces only
      // the shadow map has become part of the traced scene, for the directional light's shadows
      // (Tue 8 Dec, pdz_pt_sun_rare_casters_Tue08Dec) every piece Rare draws into a shadow map (any program: alpha-tested
      // leaves and the wind-moved trees too), so the pieces it never draws there can let the traced sun through
      // (Fri 11 Dec, item 2d census take 3) every draw into a square depth target (Rare's shadow maps), marked or not
      if (bound.ds && bound.ds->width == bound.ds->height && (r.reserved & 0xA000u) != 0x2000u)
      {
        pt::NoteWindPiece(pt::GeometryKey(r), vs ? vs->hash : 0, true, r.reserved | 0x10000u, r.pt_info, draw_count / 3, dev.frame_index());
      }
      if ((r.reserved & 0xA000u) == 0x2000u && bound.ds && bound.ds->width == bound.ds->height)
      {
        pt::NoteSunCaster(pt::GeometryKey(r), dev.frame_index());
        pt::NoteWindPiece(pt::GeometryKey(r), vs ? vs->hash : 0, true, r.reserved, r.pt_info, draw_count / 3, dev.frame_index()); // (Fri 11 Dec, item 2d census)
      }
      else if (bound.ds && bound.ds->width == 1280 && bound.ds->height == 720)
      {
        pt::NoteSunViewPiece(pt::GeometryKey(r), dev.frame_index()); // (the main view: see-through panes, which write no depth, too)
        pt::NoteWindPiece(pt::GeometryKey(r), vs ? vs->hash : 0, false, r.reserved, r.pt_info, draw_count / 3, dev.frame_index()); // (Fri 11 Dec, item 2d census)
      }
      if ((r.reserved & 0xA000u) == 0x2000u && pt::ShadowPiecesOn() && vs && !(ps && ps->hash >> 32) && bound.ds && !topo.expand && !topo.rects && !topo.points &&
          bound.ds->width == bound.ds->height && pt::DirectionalCasterProgram(vs->hash))
      {
        // (Sat 5 Dec) Rare's cull side and depth bias for its shadow map of the level: each combination once
        {
          static std::vector<std::array<uint32_t, 5>> s_seen;
          float f[4] = {rs.poly_offset_front_scale, rs.poly_offset_front_offset, rs.poly_offset_back_scale, rs.poly_offset_back_offset};
          std::array<uint32_t, 5> k{rs.su_sc_mode_cntl, 0, 0, 0, 0};
          std::memcpy(&k[1], f, 16);
          if (s_seen.size() < 16 && std::find(s_seen.begin(), s_seen.end(), k) == s_seen.end())
          {
            s_seen.push_back(k);
            REXLOG_INFO("pdz_pt_full: Rare's shadow map of the level: PA_SU_SC_MODE_CNTL {:08X} (cull front {}, cull back {}, clockwise front {}, "
                        "offset front {} back {}), poly offset front scale {} offset {}, back scale {} offset {}; depth {}x{} format {}",
                        rs.su_sc_mode_cntl, rs.su_sc_mode_cntl & 1u, (rs.su_sc_mode_cntl >> 1) & 1u, (rs.su_sc_mode_cntl >> 2) & 1u,
                        (rs.su_sc_mode_cntl >> 11) & 1u, (rs.su_sc_mode_cntl >> 12) & 1u, f[0], f[1], f[2], f[3], bound.ds->width, bound.ds->height,
                        uint32_t(tf.ds));
          }
        }
        if (fxrt::CaptureCaster(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index, draw_count,
                                base_vertex_location, hv.ndc_scale, hv.ndc_offset, pt::GeometryKey(r), dev_ptr + shadow::dev::kVsAluConstants + 7 * 16, bound.ds->width))
        {
          g_frame.last_pso = nullptr; // the capture's pipeline is on the list now
        }
      }
      // (Sat 5 Dec, part 6) a glow scaled by a value the vertex program looks up per vertex in the level's vertex-light table
      // ("glow = map x table.w x scale x Rare's glow colour"): the traced scene keeps no such value per vertex, so the piece
      // gets its glow only when every one of its vertices has the SAME table value (then it is exact); a piece with mixed
      // values gets none. The vertices are read once per piece and table, and again every 120 frames (Rare rewrites the table).
      if (ps && vs && !args.user_data && pt::GlowScaledOn() && pt::IsGlowScaled(ps->hash))
      {
        const uint64_t key = pt::GeometryKey(r);
        const FetchDecoded tf = DecodeFetch(r.fetch_be + 16u * shadow::dev::kFetchConstantBytes);
        float value = 0.0f;
        int state = pt::GlowScaledState(key, tf.base_address, dev.frame_index(), &value); // -1 not read yet, 0 none, 1 the same everywhere, 2 mixed, 3 not readable
        const pt::GlowScaledVs *row = pt::FindGlowScaledVs(vs->hash);
        if (state >= 0 && state <= 2 && pt::GlowScaledLiveOn())
        {
          const int live = pt::GlowScaledLive(key, PhysPtr(tf.base_address), &value); // (the table's values of this frame)
          state = live >= 0 ? live : state;
        }
        if (state < 0)
        {
          std::unordered_map<uint32_t, uint32_t> uses;
          state = 3;
          const ShaderVertexInput *in = nullptr;
          for (const ShaderVertexInput &i : vs->inputs)
          {
            if (row && i.attr == row->attr && i.format == DXGI_FORMAT_R16G16_SINT && i.stream < shadow::dev::kStreamCount)
            {
              in = &i;
            }
          }
          // (the table as Rare makes it: one row of 8-bit entries, tiled, bytes swapped in fours, w = the fourth component)
          const bool table_ok = tf.base_address && tf.tiled && tf.format == 6 && tf.endian == 2 && tf.height == 1 && tf.width <= 4096 && ((tf.swizzle >> 9) & 7u) == 3u &&
                                uint64_t(tf.base_address) + 4u * 4096u * 32u <= 0x20000000ull;
          if (in && table_ok && pt::GlowScaledProgramValue(ps->hash) == row->interp)
          {
            const shadow::Stream &st = r.streams[in->stream];
            const uint32_t stride = st.stride ? st.stride : vs->stream_stride[in->stream];
            const uint32_t phys = (st.base & 0x1FFFFFFCu) + st.offset, size_bytes = st.size & 0x03FFFFFCu;
            const uint64_t end = uint64_t(first_vertex + vertex_span) * stride;
            const uint8_t *src = shadow::IsGuestPointer(st.vb) && stride && (st.size & 3u) == 2u && st.offset + end <= size_bytes && uint64_t(phys) + end <= 0x20000000ull
                                     ? PhysPtr(phys) : nullptr;
            const uint8_t *tp = PhysPtr(tf.base_address);
            if (src && tp && vertex_span <= 400000u)
            {
              uint32_t lo = 255, hi = 0;
              uint64_t sum = 0; // (Fri 18 Dec, pdz_pt_glow_scaled_mean_Fri18Dec)
              for (uint32_t v = 0; v < vertex_span; ++v)
              {
                const uint8_t *p = src + uint64_t(first_vertex + v) * stride + in->offset;
                // (bytes swapped in fours: x = the second 16 bits, y = the first)
                const uint32_t x = (row->comp == 0 ? uint32_t(p[2] << 8 | p[3]) : uint32_t(p[0] << 8 | p[1]));
                if (x >= tf.width)
                {
                  lo = 0;
                  hi = 255; // (past the table: not read)
                  break;
                }
                const uint32_t macro = (x / 32u) << 9, micro = (x & 7u) << 2, off = macro + ((micro & ~0xFu) << 1) + (micro & 0xFu);
                const uint32_t at = (((off & ~0x1FFu) << 3) + ((off & 0x1C0u) << 2) + (off & 0x3Fu) + (((x >> 3) & 3u) << 6)) >> 2;
                const uint32_t w = tp[at * 4u]; // (the entry's first byte in memory = its fourth component)
                lo = std::min(lo, w);
                hi = std::max(hi, w);
                sum += w;
                ++uses[at * 4u];
              }
              state = lo != hi ? 2 : hi == 0 ? 0 : 1;
              value = state == 2 ? float(double(sum) / double(std::max(vertex_span, 1u))) / 255.0f : float(hi) / 255.0f; // (mixed: the mean)
            }
          }
          pt::SetGlowScaledState(key, tf.base_address, dev.frame_index(), state, value, ps->hash, vs->hash, vertex_span);
          pt::SetGlowScaledUses(key, state <= 2 && uses.size() <= 256 ? std::vector<std::pair<uint32_t, uint32_t>>(uses.begin(), uses.end())
                                                                       : std::vector<std::pair<uint32_t, uint32_t>>());
        }
        // (Fri 18 Dec, pdz_pt_glow_scaled_mean_Fri18Dec) a piece with MIXED values (several lamps in one piece, one of them at another
        // value) glows by the mean of its vertices' values. Before, it gave no light at all, and a piece went from all its light to none
        // when one lamp's value changed (the Facility's cavern: 5.9 m2 of ceiling lamps on or off as one)
        if ((state == 1 || (state == 2 && pt::GlowScaledMeanOn())) && row)
        {
          const uint8_t *vc = dev_ptr + shadow::dev::kVsAluConstants + 16u * row->reg + 8u;
          uint32_t bits = row->reg == 255 ? 0u : uint32_t(vc[0]) << 24 | uint32_t(vc[1]) << 16 | uint32_t(vc[2]) << 8 | vc[3];
          float scale = row->lit;
          if (row->reg != 255)
          {
            std::memcpy(&scale, &bits, 4);
          }
          pt::ApplyGlowScaled(key, ps->hash, r.fetch_be, dev_ptr + shadow::dev::kPsAluConstants, value * scale);
        }
      }
      // (Sat 5 Dec, testing) a glow scaled by the vertex program's table value: which table entries the piece's vertices use
      if (ps && vs && !args.user_data && pt::GlowScaledLogOn() && pt::IsGlowScaled(ps->hash) && pt::GlowScaledNew(pt::GeometryKey(r)))
      {
        std::string text;
        for (const ShaderVertexInput &in : vs->inputs)
        {
          if (in.format != DXGI_FORMAT_R16G16_SINT || in.stream >= shadow::dev::kStreamCount)
          {
            continue;
          }
          const shadow::Stream &st = r.streams[in.stream];
          const uint32_t stride = st.stride ? st.stride : vs->stream_stride[in.stream];
          const uint32_t phys = (st.base & 0x1FFFFFFCu) + st.offset, size_bytes = st.size & 0x03FFFFFCu;
          const uint64_t end = uint64_t(first_vertex + vertex_span) * stride;
          if (!shadow::IsGuestPointer(st.vb) || !stride || st.offset + end > size_bytes || uint64_t(phys) + end > 0x20000000ull)
          {
            text += fmt::format(" [ATTR{} unreadable]", in.attr);
            continue;
          }
          const uint8_t *src = PhysPtr(phys);
          std::vector<uint16_t> hi, lo;
          for (uint32_t v = 0; src && v < vertex_span && v < 60000u; ++v)
          {
            const uint8_t *p = src + uint64_t(first_vertex + v) * stride + in.offset;
            const uint16_t a = uint16_t(p[0] << 8 | p[1]), b = uint16_t(p[2] << 8 | p[3]);
            if (hi.size() < 40 && std::find(hi.begin(), hi.end(), a) == hi.end()) hi.push_back(a);
            if (lo.size() < 40 && std::find(lo.begin(), lo.end(), b) == lo.end()) lo.push_back(b);
          }
          text += fmt::format(" [ATTR{} stream {} endian {} stride {}: first halves {} distinct (", in.attr, in.stream, st.size & 3u, stride, hi.size());
          for (size_t i = 0; i < hi.size() && i < 8; ++i) text += fmt::format("{:04X} ", hi[i]);
          text += fmt::format("), second halves {} distinct (", lo.size());
          for (size_t i = 0; i < lo.size() && i < 8; ++i) text += fmt::format("{:04X} ", lo[i]);
          text += ") their table entries:";
          {
            const FetchDecoded tf = DecodeFetch(r.fetch_be + 16u * shadow::dev::kFetchConstantBytes);
            const uint8_t *tp = tf.base_address && uint64_t(tf.base_address) + 4u * 2048u * 32u <= 0x20000000ull ? PhysPtr(tf.base_address) : nullptr;
            std::vector<uint32_t> tex;
            for (size_t i = 0; tp && tf.tiled && i < lo.size(); ++i)
            {
              const uint32_t x = lo[i] & 2047u, macro = (x / 32u) << 9, micro = (x & 7u) << 2, off = macro + ((micro & ~0xFu) << 1) + (micro & 0xFu);
              const uint32_t at = (((off & ~0x1FFu) << 3) + ((off & 0x1C0u) << 2) + (off & 0x3Fu) + (((x >> 3) & 3u) << 6)) >> 2;
              const uint8_t *q = tp + at * 4u;
              const uint32_t v = uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3];
              if (std::find(tex.begin(), tex.end(), v) == tex.end()) tex.push_back(v);
            }
            for (size_t i = 0; i < tex.size() && i < 12; ++i) text += fmt::format(" {:08X}", tex[i]);
            text += fmt::format(" ({} distinct, swizzle {:03X})", tex.size(), tf.swizzle);
          }
          text += "]";
        }
        const FetchDecoded tf16 = DecodeFetch(r.fetch_be + 16u * shadow::dev::kFetchConstantBytes);
        std::string raw;
        if (tf16.base_address && uint64_t(tf16.base_address) + 256u <= 0x20000000ull)
        {
          const uint8_t *tp = PhysPtr(tf16.base_address);
          for (int i = 0; tp && i < 32; ++i) raw += fmt::format("{:02X}{}", tp[i], i % 4 == 3 ? " " : "");
        }
        const uint8_t *vc = dev_ptr + shadow::dev::kVsAluConstants;
        std::string consts;
        for (uint32_t c : {17u, 21u, 25u})
        {
          uint32_t w[4];
          for (int i = 0; i < 4; ++i) w[i] = uint32_t(vc[c * 16 + i * 4] << 24 | vc[c * 16 + i * 4 + 1] << 16 | vc[c * 16 + i * 4 + 2] << 8 | vc[c * 16 + i * 4 + 3]);
          float f[4];
          std::memcpy(f, w, 16);
          consts += fmt::format(" c[{}] {:.6g} {:.6g} {:.6g} {:.6g}", c, f[0], f[1], f[2], f[3]);
        }
        REXLOG_INFO("pdz_pt_full: scaled glow: piece {:016X} PS {:016X} VS {:016X}, {} vertices from {};{}; table (slot 16) {}x{} format {} endian {} tiled {} pitch {} at {:08X}, "
                    "first bytes {};{}", pt::GeometryKey(r), ps->hash, vs->hash, vertex_span, first_vertex, text, tf16.width, tf16.height, tf16.format, tf16.endian, tf16.tiled,
                    tf16.pitch, tf16.base_address, raw, consts);
      }
      // (Sat 5 Dec, testing) how Rare draws each piece of the player's own body
      if ((r.pt_info & 0x40000u) && ps && pt::BodyLogOn())
      {
        pt::NoteBodyDraw(ps->hash, vs ? vs->hash : 0, pt::GeometryKey(r), rs.blendcontrol[0], rs.depthcontrol, rs.colorcontrol, rs.su_sc_mode_cntl,
                         alpha_test.func, alpha_test.ref, alpha_test.alpha_to_mask, uint32_t(tf.rt_count), draw_count, r.caller);
      }
      // (Sat 5 Dec, part 6) a piece Rare lays down as depth only and then draws blended by its texture's alpha (a strap on a
      // character): the depth draw has no texture coordinate and no material, so in the traced scene the whole piece was a
      // solid black shape. The blended draw comes after the scene is built: it is taken as a late piece for the next frame's
      // scene, every frame (its texture, cut by its alpha), and the depth draw is left out while that works.
      bool blended_depth = false;
      if (ps && pt::BlendedPiecesOn())
      {
        // (p8) Rare has one such program for every number of lights on the character (141 of them): p7 knew only the one a
        // test run had met, so with other lights on Jo the piece was not taken. The whole family on the player's own body.
        // (Sat 5 Dec, evening) and on EVERY character (pdz_pt_blended_all_Sat05Dec): a piece of the family whose own
        // depth-only draw came earlier in this frame or the last: exactly Rare's "depth first, then blended" pieces, no decal.
        const bool family = rs.blendcontrol[0] != 0x00010001u && ((r.pt_info & 0x40000u) != 0 || pt::BlendedAllOn()) && pt::IsBlendedFamily(ps->hash);
        // (Sun 6 Dec, testing) a letterboxed frame: what each piece of the family meets (hair missing in cutscenes)
        if (pt::LogOn() && pt::LetterboxOn() && pt::IsBlendedFamily(ps->hash))
        {
          float vpt[4];
          fxrt::ViewportUv(vpt);
          static uint32_t s_lbf = 0;
          if ((vpt[1] != 0.0f || vpt[3] != 1.0f) && s_lbf < 60)
          {
            ++s_lbf;
            const HostSurface *t0 = tf.rt_count ? bound.rt[0] : nullptr;
            // (and Rare's cut: a pixel is dropped where the texture's alpha is below -c31.w)
            const uint8_t *wp31 = view::Ptr(base, r.device, shadow::dev::kDeviceSize);
            float c31w = 0.0f;
            if (wp31)
            {
              uint32_t u;
              std::memcpy(&u, wp31 + shadow::dev::kPsAluConstants + 16u * 31u + 12u, 4);
              u = _byteswap_ulong(u);
              std::memcpy(&c31w, &u, 4);
            }
            REXLOG_INFO("pdz_pt_full: letterboxed family draw {} program {:016X}: cut below {:.3f} blend {:08X} own {} depth first {} ds {}x{} rt {}x{} (host {}x{}) "
                        "vp {:.0f}x{:.0f} main height {} depthcontrol {:X}",
                        r.sequence, ps->hash, -c31w, rs.blendcontrol[0], (r.pt_info & 0x40000u) != 0, pt::DepthOnlySeen(pt::GeometryKey(r), dev.frame_index()),
                        bound.ds ? bound.ds->width : 0u, bound.ds ? bound.ds->height : 0u, t0 ? t0->width : 0u, t0 ? t0->height : 0u,
                        t0 ? t0->host_width : 0u, t0 ? t0->host_height : 0u, vp.Width, vp.Height,
                        t0 ? MainViewHeight(vp.Height, t0->host_height) : false, rs.depthcontrol);
          }
        }
        // (Wed 9 Dec, TRACK B: pdz_pt_case_glass_Wed09Dec) BB5F781F is Jo's strap program AND the Mansion's display-case glass
        // (case4: draw-by-draw readback). A strap is laid down depth-only first; a case pane never is: with the switch the bare
        // program is a blended piece only after a depth-only draw of the same piece, so the cases stay panes of the glass pass
        const bool bb5f = ps->hash == 0xBB5F781F0F8E3057ull && (!pt::CaseGlassOn() || pt::DepthOnlySeen(pt::GeometryKey(r), dev.frame_index()));
        if ((bb5f || (family && ((r.pt_info & 0x40000u) != 0 || (pt::BlendedAllOn() && pt::DepthOnlySeen(pt::GeometryKey(r), dev.frame_index()))))) &&
            rs.blendcontrol[0] != 0x00010001u)
        {
          if (fx::RtCapture() && !topo.expand && !topo.rects && !topo.points && bound.ds && bound.ds->width == 1280 && bound.ds->height == 720 &&
              tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 && MainViewWidth(vp.Width, bound.rt[0]->host_width) &&
              MainViewHeight(vp.Height, bound.rt[0]->host_height))
          {
            const uint64_t raw = pt::GeometryKey(r), key = raw ^ 0xB1E4Dull;
            const bool taken = fxrt::CaptureDraw(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index, draw_count,
                                                 base_vertex_location, hv.ndc_scale, hv.ndc_offset, key, 4u, 0,
                                                 0x600000u | (pt::FirstPersonOutOn() ? (r.pt_info & 0x800000u) : 0u)); // (Tue 15 Dec, item 5: a first-person piece is refused)
            if (taken)
            {
              g_frame.last_pso = nullptr; // the capture's pipeline is on the list now
            }
            pt::NoteBlendedPiece(raw, key, r.fetch_be, dev.frame_index(), taken, (r.pt_info & 0x40000u) != 0);
          }
        }
        else if (ps->hash == 0)
        {
          const bool all = pt::BlendedAllOn() && bound.ds && bound.ds->width == 1280 && bound.ds->height == 720 && (rs.depthcontrol & 4u);
          if (all || pt::AnyBlendedPieces())
          {
            const uint64_t raw = pt::GeometryKey(r);
            if (all)
            {
              pt::NoteDepthOnly(raw, dev.frame_index());
            }
            blended_depth = pt::AnyBlendedPieces() && pt::IsBlendedPiece(raw, dev.frame_index());
          }
        }
      }
      // (Sat 5 Dec, evening, testing) decals and the colour draw that follows them (pdz_pt_decal_log_Sat05Dec)
      if (ps && rs.blendcontrol[0] != 0x00010001u && !(rs.depthcontrol & 4u) && (rs.depthcontrol & 2u) && !topo.expand && !topo.rects &&
          !topo.points && bound.ds && bound.ds->width == 1280 && bound.ds->height == 720 && tf.rt_count >= 1 && bound.rt[0] &&
          bound.rt[0]->width >= 1000 && pt::DecalLogOn())
      {
        pt::NoteDecalDraw(pt::GeometryKey(r), ps->hash, tf.rt_count >= 2, dev.frame_index(), rs.blendcontrol[0], pt::IsMaterialProgram(ps->hash));
      }
      // (Sat 5 Dec, evening) the traced scene's second per-vertex slot: a material-pass draw whose program reads a gloss
      // map, a reflection mask or a glow map with another coordinate than the colour's is issued once more for that
      // coordinate alone (fxrt::CaptureSecond)
      if (ps && vs && !args.user_data && pt::SecondSlotOn() && fx::RtCapture() && !topo.expand && !topo.rects && !topo.points)
      {
        bool every_frame = false;
        if (const int32_t interp = pt::SecondInterp(ps->hash, pt::GeometryKey(r), &every_frame); interp >= 0)
        {
          if (fxrt::CaptureSecond(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index, draw_count,
                                  base_vertex_location, pt::GeometryKey(r), uint32_t(interp), every_frame))
          {
            g_frame.last_pso = nullptr; // the capture's pipeline is on the list now
          }
        }
      }
      if (ps)
      {
        pt::NoteSinglePassDraw(ps->hash, tf.rt_count, tf.rt_count && bound.rt[0] ? bound.rt[0]->width : 0u,
                               tf.rt_count && bound.rt[0] ? bound.rt[0]->height : 0u, bound.ds ? bound.ds->width : 0u, bound.ds ? bound.ds->height : 0u,
                               vp.Width, vp.Height, rs.depthcontrol, rs.blendcontrol[0]);
      }
      // (Sun 6 Dec, B, testing under pdz_pt_log) depth-writing draws of Rare's mesh drawer that the traced scene does NOT take:
      // once a program, the targets and viewport that kept it out (the one-target unlit programs: the main view, or Rare's own
      // mirrored re-render for its reflections?)
      if (fx::RtCapture() && pt::LogOn() && (rs.depthcontrol & 4u) && ps && r.caller == 0x82710E30u && tf.rt_count >= 1 && // (depth-only passes: not asked)
          !(bound.ds && bound.ds->width == 1280 && bound.ds->height == 720 && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 &&
            MainViewWidth(vp.Width, bound.rt[0]->host_width) && MainViewHeight(vp.Height, bound.rt[0]->host_height)))
      {
        static std::vector<uint64_t> s_out;
        if (s_out.size() < 64 && std::find(s_out.begin(), s_out.end(), ps->hash) == s_out.end())
        {
          s_out.push_back(ps->hash);
          REXLOG_INFO("pdz_pt_full: depth-writing draw NOT taken: program {:016X}, {} targets, target 0 {}x{} (host {}x{}), depth {}x{} (host {}x{}), "
                      "viewport {:.0f},{:.0f} {:.0f}x{:.0f}", ps->hash, tf.rt_count, bound.rt[0] ? bound.rt[0]->width : 0,
                      bound.rt[0] ? bound.rt[0]->height : 0, bound.rt[0] ? bound.rt[0]->host_width : 0, bound.rt[0] ? bound.rt[0]->host_height : 0,
                      bound.ds ? bound.ds->width : 0, bound.ds ? bound.ds->height : 0, bound.ds ? bound.ds->host_width : 0,
                      bound.ds ? bound.ds->host_height : 0, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
        }
      }
      // (Wed 9 Dec, TRACK B: pdz_pt_glass_depth_write_Wed09Dec) a glass program drawn with depth write (the Mansion's cases)
      const bool glass_dw = ps && (rs.depthcontrol & 4u) && pt::GlassUv(ps->hash) >= 0;
      if (glass_dw && fx::RtCapture())
      {
        static std::vector<uint64_t> s_gdw;
        if (s_gdw.size() < 32 && std::find(s_gdw.begin(), s_gdw.end(), ps->hash) == s_gdw.end())
        {
          s_gdw.push_back(ps->hash);
          REXLOG_INFO("pdz_pt_full: a glass program drawn WITH depth write: {:016X} ({}; pdz_pt_glass_depth_write_Wed09Dec {})", ps->hash,
                      pt::GlassDepthWriteOn() ? "a pane of the glass pass" : "a solid piece of the traced scene", pt::GlassDepthWriteOn() ? 1 : 0);
        }
      }
      const bool glass_dw_pane = glass_dw && pt::GlassDepthWriteOn();
      // (Wed 9 Dec 11:00, TRACK B, testing with pdz_pt_log: the Mansion's display cases, BB5F781F, are not panes of the glass
      // layer) each glass program once per set of failed conditions of the pane capture below
      if (ps && pt::LogOn() && pt::GlassUv(ps->hash) >= 0)
      {
        const uint32_t why = (fx::RtCapture() ? 0u : 1u) | (topo.expand || topo.rects || topo.points ? 2u : 0u) |
                             (bound.ds && bound.ds->width == 1280 && bound.ds->height == 720 ? 0u : 4u) |
                             ((!(rs.depthcontrol & 4u) || glass_dw_pane) ? 0u : 8u) | (tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 ? 0u : 16u) |
                             (bound.rt[0] && MainViewWidth(vp.Width, bound.rt[0]->host_width) ? 0u : 32u) |
                             (bound.rt[0] && MainViewHeight(vp.Height, bound.rt[0]->host_height) ? 0u : 64u);
        static std::vector<uint64_t> s_gw;
        const uint64_t tag = ps->hash ^ (uint64_t(why) << 56);
        if (s_gw.size() < 64 && std::find(s_gw.begin(), s_gw.end(), tag) == s_gw.end())
        {
          s_gw.push_back(tag);
          REXLOG_INFO("pdz_pt_full: glass program {:016X} draw {}: pane capture conditions failed {:02X} (1 capture off, 2 expanded prim, 4 depth "
                      "{}x{}, 8 depth write, 16 target {}, 32 viewport width {:.0f} v {}, 64 main height {:.0f}) depthcontrol {:08X} blend {:08X}",
                      ps->hash, r.sequence, why, bound.ds ? bound.ds->width : 0u, bound.ds ? bound.ds->height : 0u, bound.rt[0] ? bound.rt[0]->width : 0u,
                      vp.Width, bound.rt[0] ? bound.rt[0]->host_width : 0u, vp.Height, rs.depthcontrol, rs.blendcontrol[0]);
        }
      }
      // The effects lab's ray-traced scene: the main view's depth-writing draws issued again into its capture buffer
      // (native_fx_rt_Tue01Dec.h; off = one test).
      if (fx::RtCapture() && !topo.expand && !topo.rects && !topo.points && bound.ds && bound.ds->width == 1280 && bound.ds->height == 720 &&
          (rs.depthcontrol & 4u) && !blended_depth && !glass_dw_pane &&
          ((tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 &&
            MainViewWidth(vp.Width, bound.rt[0]->host_width) && MainViewHeight(vp.Height, bound.rt[0]->host_height)) ||
           // a depth-only pass of the main view (Rare's depth lay-down): the viewport nearly the whole depth target
           (tf.rt_count == 0 && (vp.Width >= 0.9f * float(bound.ds->host_width) || (SmallView() && vp.Width > 0.2f * float(bound.ds->host_width))) && (vp.Height >= 0.84f * float(bound.ds->host_height) || MainViewHeight(vp.Height, bound.ds->host_height)))))
      {
        // (Wed 2 Dec) path tracing: the geometry's key (its material from the material pass) and its mesh UV
        const bool pt_on = pt::On();
        // (day) Rare cuts this geometry out by alpha (its alpha test or alpha-to-mask): not opaque for the rays
        const bool cutout = pt_on && pt::CutoutsOn() && (alpha_test.alpha_to_mask || (alpha_test.func != 0 && alpha_test.func != 8) || (pt::IsCutoutProgram(ps->hash) && pt::CutoutLive(ps->hash, dev_ptr + shadow::dev::kPsAluConstants)));
        if (cutout)
        {
          pt::NoteCutout(pt::GeometryKey(r), ps->hash, r.fetch_be);
        }
        if (pt_on && (r.census & 9u) == 9u && pt::GlassPanesWanted())
        {
          pt::NotePaneSolid(pt::GeometryKey(r), ps->hash, cutout); // (Wed 16 Dec, B5) one of Rare's breakable panes
          if (static uint32_t s_ref = 0; cutout && pt::LogOn() && s_ref < 4)
          {
            ++s_ref;
            uint32_t w31;
            std::memcpy(&w31, dev_ptr + shadow::dev::kPsAluConstants + 31 * 16 + 12, 4);
            w31 = (w31 >> 24) | ((w31 >> 8) & 0xFF00u) | ((w31 << 8) & 0xFF0000u) | (w31 << 24);
            float cut;
            std::memcpy(&cut, &w31, 4);
            REXLOG_INFO("pdz_pt_glass_breakable: a cut-out pane's own threshold: alpha below {:.4f} is not drawn (test func {} ref {:.3f} to-mask {})", -cut, alpha_test.func,
                        alpha_test.ref, alpha_test.alpha_to_mask);
          }
        }
        if (pt_on && pt::BumpSign() != 0.0f)
        {
          pt::NoteBump(pt::GeometryKey(r), ps->hash, r.fetch_be);
        }
        if (pt_on && pt::ParallaxSign() != 0)
        {
          pt::NoteParallax(pt::GeometryKey(r), ps->hash, r.fetch_be);
        }
        if (pt_on && pt::HitGlossOn())
        {
          pt::NoteGloss(pt::GeometryKey(r), ps->hash, r.fetch_be, dev_ptr + shadow::dev::kPsAluConstants);
        }
        if (pt_on)
        {
          pt::NoteCapture(alpha_test.func, alpha_test.ref, alpha_test.alpha_to_mask, uint32_t(tf.rt_count), rs.blendcontrol[0], rs.colorcontrol);
        }
        // (Sun 6 Dec, B, testing under pdz_pt_log) the one-target programs the tables do not know: do they write colour (unlit pieces) or
        // only depth (Rare's depth lay-down)? Once a program: its colour write mask and target
        if (pt_on && pt::LogOn() && tf.rt_count == 1 && !pt::IsMaterialProgram(ps->hash))
        {
          static std::vector<uint64_t> s_said;
          if (s_said.size() < 64 && std::find(s_said.begin(), s_said.end(), ps->hash) == s_said.end())
          {
            s_said.push_back(ps->hash);
            REXLOG_INFO("pdz_pt_full: one-target captured program {:016X} (vs {:016X}): colour write mask {:08X}, target {}x{}, blend {:08X}", ps->hash,
                        vs->hash, rs.color_mask, bound.rt[0] ? bound.rt[0]->width : 0u, bound.rt[0] ? bound.rt[0]->height : 0u, rs.blendcontrol[0]);
          }
        }
        if (hv.ndc_scale[2] > 0.0f && pt::GunOn())
        {
          fxrt::NoteGunCamera(dev_ptr + shadow::dev::kVsAluConstants + 7 * 16);
        }
        fxrt::g_census_caller = r.census;
        // (Sat 19 Dec night, A1: pdz_pt_named_parts_keep_Sat19Dec) a level part inside another room's block: where it stands
        if (pt_on && (r.reserved & 0xFFFu) != 0 && (r.reserved & 0xA000u) == 0 && (r.pt_info & 0xFFFu) == 0 && fxrt::NamedBoxWanted(pt::GeometryKey(r)))
        {
          const auto &st0 = r.streams[0];
          const uint32_t stride0 = st0.stride ? st0.stride : vs->stream_stride[0], first0 = args.indexed ? args.base_vertex + min_index : args.start_vertex;
          const uint32_t size0 = st0.size & 0x03FFFFFCu, phys0 = (st0.base & 0x1FFFFFFCu) + st0.offset;
          const ShaderVertexInput *place = nullptr;
          for (const ShaderVertexInput &in : vs->inputs)
          {
            if (in.stream == 0 && in.format == DXGI_FORMAT_R32G32B32_FLOAT && (!place || in.offset < place->offset)) // (the level's vertices: the place is their only float3)
            {
              place = &in;
            }
          }
          float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
          const uint8_t *src0 = PhysPtr(phys0);
          const uint64_t end0 = uint64_t(first0 + (max_index - min_index + 1u)) * stride0;
          if (place && src0 && stride0 >= place->offset + 12 && size0 > st0.offset && end0 <= size0 - st0.offset && uint64_t(phys0) + end0 <= 0x20000000ull)
          {
            for (uint64_t at = uint64_t(first0) * stride0; at < end0; at += stride0)
            {
              for (int a = 0; a < 3; ++a)
              {
                uint32_t w;
                std::memcpy(&w, src0 + at + place->offset + 4 * a, 4);
                w = _byteswap_ulong(w);
                float v;
                std::memcpy(&v, &w, 4);
                if (std::isfinite(v))
                {
                  lo[a] = std::min(lo[a], v);
                  hi[a] = std::max(hi[a], v);
                }
              }
            }
          }
          if (!(lo[0] <= hi[0]))
          {
            static uint32_t s_lines = 0;
            if (s_lines++ < 12)
            {
              std::string t;
              for (const ShaderVertexInput &in : vs->inputs)
              {
                t += fmt::format(" [attr {} stream {} offset {} format {}]", in.attr, in.stream, in.offset, int(in.format));
              }
              REXLOG_INFO("pdz_pt_named_parts: piece {:016X} place not read: stride {} size {} offset {} first {} span {} memory {}:{}", pt::GeometryKey(r), stride0, size0,
                          st0.offset, first0, max_index - min_index + 1u, src0 != nullptr, t);
            }
          }
          fxrt::NoteNamedBox(pt::GeometryKey(r), lo, hi);
        }
        if (REXCVAR_GET(pdz_pt_scan_log_Sun13Dec) && (r.reserved & 0x8000u))
        {
          // (Sun 13 Dec, testing) the level's room draws by their cull / winding state and the view's z scale
          static std::map<std::tuple<uint32_t, uint32_t, int>, uint64_t> s_w;
          static uint64_t s_w_frame = 0;
          ++s_w[{rs.su_sc_mode_cntl & 0x1FFFu, uint32_t(r.reserved & 0x3000u), int(hv.ndc_scale[2] * 1000.0f)}];
          if (dev.frame_index() >= s_w_frame + 120)
          {
            s_w_frame = dev.frame_index();
            std::string t;
            for (const auto &[k, n] : s_w)
            {
              t += fmt::format(" | mode {:04X} scan {:X} zs {}: {}", std::get<0>(k), std::get<1>(k), std::get<2>(k), n);
            }
            REXLOG_INFO("pdz_pt_wind: room draws by cull state:{}", t);
            s_w.clear();
          }
        }
        if (pt_on && pt::CharNamesWanted()) // (Tue 8 Dec, TRACK B) the character materials census / table: which object's piece
        {
          pt::CharCensusNote(pt::GeometryKey(r), r.pt_info, r.census, vs->hash, ps->hash, vs->skinned, vs->multi_bone, hv.ndc_scale[2] > 0.0f, draw_count / 3);
        }
        if (pt_on && (r.reserved & 0xA000u) == 0xA000u && (r.pt_info & 0xFFFu) == 0 && pt::NoRooms())
        {
          pt::NoteSheet(pt::GeometryKey(r), rs.su_sc_mode_cntl); // (Fri 18 Dec night, item B)
        }
        if (fxrt::CaptureDraw(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index,
                              draw_count, base_vertex_location, hv.ndc_scale, hv.ndc_offset, pt_on ? pt::GeometryKey(r) : 0,
                              pt_on ? pt::CaptureUv(ps->hash) : 0, r.reserved, r.pt_info | (cutout ? 0x100000u : 0u)))
        {
          g_frame.last_pso = nullptr; // the capture's pipeline is on the list now
        }
        // (Sat 5 Dec, evening) did this surface draw give the traced scene a coordinate? Only the scene's own draws count
        // (one after the scene is built, a forward piece or a second view, is not in it)
        if (pt_on && !fxrt::SceneBuilt())
        {
          pt::NoteSurfaceCoord(pt::GeometryKey(r), ps->hash);
        }
      }
      // (part 2) Rare's water (a program with its planar reflection view, drawn after the light pass without depth
      // write): a late piece for the traced scene, taken once
      else if (fx::RtCapture() && ps && !topo.expand && !topo.rects && !topo.points && bound.ds && bound.ds->width == 1280 &&
               bound.ds->height == 720 && !(rs.depthcontrol & 4u) && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 &&
               MainViewWidth(vp.Width, bound.rt[0]->host_width) && MainViewHeight(vp.Height, bound.rt[0]->host_height) &&
               (pt::PlanarSlot(ps->hash) >= 0 || (pt::WaterPaintedSlot(ps->hash) >= 0 && pt::WaterPaintedOn()))) // (Wed 16 Dec, B6)
      {
        const uint64_t key = pt::GeometryKey(r) ^ 0x57A7E5ull;
        if (fxrt::CaptureDraw(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index, draw_count,
                              base_vertex_location, hv.ndc_scale, hv.ndc_offset, key, uint32_t(pt::WaterUv(ps->hash)), 0,
                              0x200000u | (pt::FirstPersonOutOn() ? (r.pt_info & 0x800000u) : 0u))) // (Tue 15 Dec, item 5)
        {
          pt::NotePlanarSurface(key);
          const uint8_t *wp = view::Ptr(base, r.device, shadow::dev::kDeviceSize);
          pt::NoteWater(key, r, ps->hash, wp ? wp + shadow::dev::kPsAluConstants : nullptr);
          g_frame.last_pso = nullptr; // the capture's pipeline is on the list now
        }
        // (Sun 6 Dec) a water program whose see-through amount is also per vertex: that value (z, w of its interpolator) into
        // the second slot under the same key (pdz_pt_water_vertex_alpha_Sun06Dec). On every such draw, not only when the piece
        // is taken (a refused take, or the switch turned on in the middle of a level, would leave it without); it holds
        // itself back to once in ten seconds a piece
        if (const int va = pt::WaterVertexAlpha(ps->hash); va >= 0 && vs && pt::SecondSlotOn())
        {
          if (fxrt::CaptureSecond(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index, draw_count,
                                  base_vertex_location, key, uint32_t(va) | 0x100u, false))
          {
            g_frame.last_pso = nullptr;
          }
        }
      }
      // (Fri 4 Dec, part 4) a pane of Rare's glass: a piece of the next frame's traced scene (taken every frame: glass breaks)
      // (Wed 9 Dec, TRACK B: pdz_pt_case_glass_Wed09Dec) Rare draws its see-through layers against the depth it rebuilt (the
      // colour target's own size, 1216x640 at the Mansion: case5's log, condition 4), not the 1280x720 main depth: with the switch
      // that depth is the main view's too
      else if (fx::RtCapture() && ps && !topo.expand && !topo.rects && !topo.points && bound.ds &&
               ((bound.ds->width == 1280 && bound.ds->height == 720) ||
                (pt::CaseGlassOn() && tf.rt_count >= 1 && bound.rt[0] && bound.ds->width == bound.rt[0]->width && bound.ds->height == bound.rt[0]->height)) &&
               (!(rs.depthcontrol & 4u) || glass_dw_pane) && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 &&
               MainViewWidth(vp.Width, bound.rt[0]->host_width) && MainViewHeight(vp.Height, bound.rt[0]->host_height) &&
               pt::PaneUv(ps->hash, r.census, rs.blendcontrol[0]) >= 0) // (Wed 16 Dec, B5) or one of Rare's breakable panes
      {
        // (Wed 9 Dec, TRACK B: pdz_pt_gun_glass_Wed09Dec) a geometry key names the mesh, not the object: every RCP-90 of the level
        // shares one, so another RCP-90's glass (an enemy's, one lying on the floor) overwrote the pane note of Jo's hidden gun
        // with 'not hers' and the glass pass's eye ray met her hidden magazine glass: the float after a level load. Her hidden
        // body's glass gets a key of its own
        const bool hers_glass = (r.pt_info & 0x40000u) != 0;
        const uint64_t key0 = pt::GeometryKey(r) ^ 0x61A55ull;
        // (Sat 12 Dec, milestone 4: pdz_pt_pane_per_object_Sat12Dec) and each model object's glass a key of its own: the Mansion's display
        // cases share one mesh, and the late capture takes a key once a frame (only the first case drawn had its pane)
        const uint32_t pane_slot = r.pt_info & 0xFFFu;
        // (Tue 15 Dec night, 3.1) the held gun's own glass (Rare's first-person bit): one key for its two draws (Rare draws it in two
        // passes), taken for the next frame like every pane, but laid in with THAT frame's camera (LatePiece.gun)
        const bool gun_lock = (r.pt_info & 0x2000u) != 0 && hv.ndc_scale[2] <= 0.0f && pt::FirstPersonLockOn();
        const uint64_t key = gun_lock ? key0 ^ 0x60D10C4A00000000ull : key0 ^ (hers_glass && pt::GunGlassOn() ? 0x4A0E5A1D00000000ull : 0ull) ^
                             (pane_slot != 0 && !hers_glass && pt::PanePerObjectOn() ? uint64_t(pane_slot) * 0x9E3779B97F4A7C15ull : 0ull);
        if (pt::JoLogOn())
        {
          // (testing) another object's draw of the same glass piece as Jo's hidden one
          static std::unordered_map<uint64_t, uint64_t> s_hers;
          static uint32_t s_shared = 0;
          if (hers_glass)
          {
            s_hers[key0] = dev.frame_index();
          }
          else if (auto it = s_hers.find(key0); it != s_hers.end() && dev.frame_index() - it->second < 600 && s_shared < 60)
          {
            ++s_shared;
            REXLOG_INFO("pdz_pt gun glass: frame {}: a pane of Rare's glass of ANOTHER object (object word {:08X}, pool slot {}) is the same piece "
                        "{:016X} as the glass of Jo's hidden gun ({}; switch {})",
                        dev.frame_index(), r.pt_info, (r.pt_info & 0xFFFu) - 1u, key0,
                        pt::GunGlassOn() ? "kept apart" : "ONE pane note for both: hers loses its hidden mark", pt::GunGlassOn() ? 1 : 0);
          }
        }
        // (Wed 9 Dec, TRACK B: pdz_pt_gun_glass_Wed09Dec) the first-person gun's own glass (the RCP-90's see-through magazine): by
        // the gun's depth range or Rare's first-person drawer. Never a pane of the level: Rare draws it on the gun itself
        // (Sun 13 Dec overnight, Fix 3: pdz_pt_hidden_items_glass_Sun13Dec) the held item's glass drawn with no object word (Rare's
        // see-through pass after the object loop): the same piece as the glass of the item in Jo's hidden hands, so it is the
        // first-person copy's (view 26 showed it as an unmarked pane 2 m off, tilted): never a pane of the level either
        static std::unordered_map<uint64_t, uint64_t> s_hers_glass;
        if (hers_glass)
        {
          if (s_hers_glass.size() > 256)
          {
            s_hers_glass.clear();
          }
          s_hers_glass[key0] = dev.frame_index();
        }
        bool fp_copy = false;
        if (!hers_glass && !gun_lock && (r.pt_info & ~0x2000u) == 0 && pt::HiddenItemsGlassOn())
        {
          const auto it = s_hers_glass.find(key0);
          fp_copy = it != s_hers_glass.end() && dev.frame_index() - it->second < 600;
        }
        // (Wed 16 Dec, 3.1) of the gun's two draws a frame, the one that is the gun object's own (it has its pool slot): the other,
        // with no object word, comes first
        static std::unordered_map<uint64_t, uint64_t> s_gun_own;
        bool gun_twice = false;
        if (gun_lock && pane_slot != 0)
        {
          if (s_gun_own.size() > 256)
          {
            s_gun_own.clear();
          }
          s_gun_own[key0] = dev.frame_index();
        }
        else if (gun_lock)
        {
          const auto it = s_gun_own.find(key0);
          gun_twice = it != s_gun_own.end() && dev.frame_index() - it->second < 4;
        }
        const bool fp_glass = !gun_lock && (hv.ndc_scale[2] > 0.0f || (r.pt_info & 0x800000u) != 0 || fp_copy);
        // (Tue 15 Dec, item 5: pdz_pt_first_person_out_Tue15Dec) with the switch a first-person draw is never a pane, whatever the
        // other switches say (the mark now comes from Rare's own first-person bit: pt_objects_Thu03Dec.cpp)
        // (Tue 15 Dec night, 3.1: pdz_pt_first_person_lock_Tue15Dec) the glass of the gun in Jo's hidden hands leaves the traced
        // scene: it joined it a frame late, in front of the eye; the visible gun's own glass is there, locked to the camera
        pt::GlassPieceLog(r, ps->hash, key, draw_count / 3, rare_window_pane);
        const bool fp_skip = rare_gun_pane || rare_window_pane || (fp_glass && (pt::GunGlassOn() || fp_copy || pt::FirstPersonOutOn())) || (hers_glass && pt::FirstPersonLockOn()) ||
                             (gun_lock && gun_twice);
        bool fp_taken = false;
        if (!fp_skip && fxrt::CaptureDraw(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index, draw_count,
                                          base_vertex_location, hv.ndc_scale, hv.ndc_offset, key, uint32_t(pt::PaneUv(ps->hash, r.census, rs.blendcontrol[0])), 0,
                                          0x600000u | (gun_lock ? 0x1000000u : pt::GunGlassOn() ? (r.pt_info & 0x800000u) : 0u)))
        {
          fp_taken = true;
          const uint8_t *gp = view::Ptr(base, r.device, shadow::dev::kDeviceSize);
          // (Mon 7 Dec, TRACK B) a draw of Jo's hidden third-person body or of the gun in its hands (never drawn to the picture)
          const bool hidden = (r.pt_info & 0x40000u) != 0;
          pt::NoteGlass(key, r, ps->hash, gp ? gp + shadow::dev::kPsAluConstants : nullptr, hidden, gun_lock);
          g_frame.last_pso = nullptr; // the capture's pipeline is on the list now
          if (pt::JoLogOn() && (hidden || (r.reserved & 0x4000u) != 0))
          {
            static uint32_t s_said = 0;
            if (s_said < 400 && (s_said < 40 || dev.frame_index() % 60 == 0))
            {
              ++s_said;
              REXLOG_INFO("pdz_pt jo: frame {}: a pane of Rare's glass taken from a draw that is NOT drawn to the picture: {} (object word {:08X}, pool slot "
                          "{}), piece {:016X}, program {:016X}, {} indices, caller {:08X}; marked as her hidden body: {}",
                          dev.frame_index(), hidden ? "Jo's hidden body or held gun" : "a hidden shadow caster", r.pt_info, (r.pt_info & 0xFFFu) - 1u, key, ps->hash,
                          draw_count, r.caller, hidden && pt::HiddenGlassOn() ? 1 : 0);
            }
          }
        }
        // (Mon 14 Dec, Part 1, testing: pdz_test_motion_Mon14Dec) each frame of a motion: every pane of glass from Jo's own draws
        // (the first-person gun, her hidden body and its gun, the held item's first-person copy), and what became of it. A pane
        // taken here joins the NEXT frame's traced scene (a late piece), placed with this frame's view
        if (pdz::motion::Active() && (gun_lock || fp_glass || hers_glass || fp_copy || (r.reserved & 0x4000u) != 0 || (r.pt_info & 0x80000u) != 0 || s_hers_glass.count(key0) != 0))
        {
          float oat[3];
          uint32_t omodel = 0, oforced = 0, ochar = 0;
          const bool oplace = pane_slot != 0 && pt::ObjectPlaceForLog(pane_slot - 1u, oat, &omodel, &oforced, &ochar);
          if (oplace)
          {
            REXLOG_INFO("pdz_motion_glass: frame {} motion {} {}: pane piece {:016X} drawn for pool slot {} (model {:08X}, forced {}, character {}) "
                        "standing at ({:.1f} {:.1f} {:.1f})",
                        dev.frame_index(), pdz::motion::Tag(), pdz::motion::Frame(), key0, pane_slot - 1u, omodel, oforced, ochar, oat[0], oat[1], oat[2]);
          }
          REXLOG_INFO("pdz_motion_glass: frame {} motion {} {}: pane piece {:016X} (key {:016X}) from {} (object word {:08X}, ndc z scale {:.3f}, caller {:08X}, "
                      "program {:016X}, {} indices): {}",
                      dev.frame_index(), pdz::motion::Tag(), pdz::motion::Frame(), key0, key,
                      gun_lock ? "the first-person gun, LOCKED to the camera" : fp_copy ? "the held item's first-person copy" : hers_glass ? "Jo's hidden body / its held gun" : fp_glass ? "the first-person gun" : "a hidden shadow caster",
                      r.pt_info, hv.ndc_scale[2], r.caller, ps->hash, draw_count,
                      fp_skip ? "LEFT OUT" : fp_taken ? "TAKEN (joins the next frame's traced scene)" : "refused by the capture");
        }
        if (fp_glass && pt::JoLogOn())
        {
          static uint32_t s_fp = 0;
          if (s_fp < 300 && (s_fp < 30 || dev.frame_index() % 120 == 0))
          {
            ++s_fp;
            REXLOG_INFO("pdz_pt gun glass: frame {}: a pane of Rare's glass drawn for the first-person gun (ndc z scale {:.3f}, Rare's first-person "
                        "drawer {}, pt_info {:08X}), piece {:016X}, program {:016X}, {} indices, caller {:08X}: {}",
                        dev.frame_index(), hv.ndc_scale[2], (r.pt_info & 0x800000u) != 0 ? 1 : 0, r.pt_info, key, ps->hash, draw_count, r.caller,
                        fp_skip ? "left out (pdz_pt_gun_glass_Wed09Dec)" : fp_taken ? "TAKEN as a pane of the level's glass" : "refused by the capture");
          }
        }
      }
      // (part 2, milestone C) one of Rare's glow cards: an additive draw (One + One) without depth write in the main
      // view. A part of the level itself is taken once as a late piece; a moving thing's glow is left out (it would
      // stay where it was first seen)
      else if (fx::RtCapture() && pt::GlowCardsOn() && ps && !args.user_data && !topo.expand && !topo.rects && !topo.points && bound.ds &&
               bound.ds->width == 1280 && bound.ds->height == 720 && !(rs.depthcontrol & 4u) && (rs.depthcontrol & 2u) &&
               (rs.blendcontrol[0] & 0x1F1Fu) == 0x0101u && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 &&
               MainViewWidth(vp.Width, bound.rt[0]->host_width) && MainViewHeight(vp.Height, bound.rt[0]->host_height))
      {
        const uint64_t key = pt::GeometryKey(r) ^ 0xCA2D5ull;
        // (Rare draws these from a drawer of their own, 82605450 / 8260607C, without the level-part mark: whatever is
        // not one of Rare's model objects counts as the level's)
        const bool level_part = (r.reserved & 0x8000u) != 0 || (r.pt_info & 0xFFFu) == 0;
        bool taken = false;
        if (level_part && fxrt::CaptureDraw(dev, list, vs, topo.topology, uint32_t(topo.type), uint32_t(reset.cut), uint32_t(tf.ds), use_index,
                                            draw_count, base_vertex_location, hv.ndc_scale, hv.ndc_offset, key, 0, 0,
                                            0x600000u | (pt::FirstPersonOutOn() ? (r.pt_info & 0x800000u) : 0u))) // (Tue 15 Dec, item 5)
        {
          taken = true;
          g_frame.last_pso = nullptr; // the capture's pipeline is on the list now
        }
        pt::NoteGlowCard(key, r, ps->hash, rs.blendcontrol[0], draw_count, taken);
      }
      // (Fri 4 Dec) Rare's sky layer once more, into the sides of the traced scene's sky cube: Rare's programs, textures,
      // constants and blending; only where its points land is turned to the cube's side
      if (sky_layer && !topo.expand && !topo.rects && !topo.points)
      {
        float c7[16];
        for (int i = 0; i < 16; ++i)
        {
          uint32_t u;
          std::memcpy(&u, dev_ptr + shadow::dev::kVsAluConstants + 7 * 16 + 4 * i, 4);
          u = _byteswap_ulong(u);
          std::memcpy(&c7[i], &u, 4);
        }
        RenderState rs_sky = rs;
        rs_sky.depthcontrol &= ~7u; // no stencil, no depth
        TargetFormats tf_sky{};
        tf_sky.rt_count = 1;
        tf_sky.rt[0] = pt::sky::Format();
        const Pipeline *pipe_sky = pipelines.Lookup(vs, ps, args.prim, rs_sky, tf_sky, reset.cut);
        pt::sky::Face faces[pt::sky::kMaxFaces];
        const uint32_t face_count = pipe_sky ? pt::sky::Begin(dev, sky_layer, r.sequence, c7, faces) : 0;
        if (face_count)
        {
          for (uint32_t i = 0; i < 3; ++i)
          {
            sky_system.ndc_scale[i] = 1.0f;
            sky_system.ndc_offset[i] = 0.0f;
          }
          const UploadSlice ss = dev.Upload(sizeof(sky_system), 256);
          if (ss.cpu)
          {
            std::memcpy(ss.cpu, &sky_system, sizeof(sky_system));
            list->SetPipelineState(pipe_sky->pso);
            list->SetGraphicsRootConstantBufferView(kRootCbvSystem, ss.gpu);
            for (uint32_t i = 0; i < face_count; ++i)
            {
              const uint8_t *cpu = nullptr;
              const D3D12_GPU_VIRTUAL_ADDRESS cb = UploadFloatConstants(dev, dev_ptr, shadow::dev::kVsAluConstants, 256, vs, literals, &cpu);
              if (!cb || !cpu)
              {
                break;
              }
              std::memcpy(const_cast<uint8_t *>(cpu) + 7 * 16, faces[i].rows, sizeof(faces[i].rows));
              const float fs = float(faces[i].size);
              const D3D12_VIEWPORT fv{0.0f, 0.0f, fs, fs, 0.0f, 1.0f};
              const D3D12_RECT fr{0, 0, LONG(faces[i].size), LONG(faces[i].size)};
              list->OMSetRenderTargets(1, &faces[i].rtv, FALSE, nullptr);
              list->RSSetViewports(1, &fv);
              list->RSSetScissorRects(1, &fr);
              list->SetGraphicsRootConstantBufferView(kRootCbvFloatVs, cb);
              if (use_index)
              {
                list->DrawIndexedInstanced(draw_count, 1, 0, base_vertex_location, 0);
              }
              else
              {
                list->DrawInstanced(draw_count, 1, 0, 0);
              }
            }
          }
          g_frame.last_pso = nullptr;
          g_frame.ls = {};
          Surfaces::Get().ForgetBoundTargets(); // the next draw sets its own again
        }
      }
      // (Fri 4 Dec, testing) the main view's draws that write no depth: which of them is the sky
      if (pt::SkyProbeOn() && ps && vs && tf.rt_count >= 1 && bound.rt[0] && bound.rt[0]->width >= 1000 && !(rs.depthcontrol & 4u))
      {
        static std::vector<uint64_t> s_seen;
        const FetchDecoded sky_fd = DecodeFetch(r.fetch_be);
        const uint64_t id = ps->hash ^ (vs->hash * 0x9E3779B97F4A7C15ull) ^ rs.blendcontrol[0] ^ (uint64_t(r.caller) << 20) ^ (uint64_t(sky_fd.base_address) << 8);
        if (s_seen.size() < 400 && std::find(s_seen.begin(), s_seen.end(), id) == s_seen.end())
        {
          s_seen.push_back(id);
          REXLOG_INFO("pdz_pt_full sky probe: frame {} draw {} tex0 {}x{} rts {} ps {:016x} vs {:016x} blend {:08x} depthcontrol {:08x} prim {} count {} caller {:08x} reserved {:04x} "
                      "pt_info {:08x} user_data {} rt {}x{} ds {} viewport {:.0f}x{:.0f} z {:.4f}..{:.4f} ndc z scale {:.4f} offset {:.4f}",
                      r.frame, r.sequence, sky_fd.width, sky_fd.height, tf.rt_count, ps->hash, vs->hash, rs.blendcontrol[0], rs.depthcontrol, uint32_t(args.prim),
                      draw_count, r.caller, r.reserved, r.pt_info,
                      args.user_data ? 1 : 0, bound.rt[0]->width, bound.rt[0]->height, bound.ds ? 1 : 0, vp.Width, vp.Height, vp.MinDepth, vp.MaxDepth,
                      hv.ndc_scale[2], hv.ndc_offset[2]);
        }
      }
      ++g_ei.draws;
      g_ei.runs_now += ei_break ? 1 : 0;
      g_ei.runs_bindless += ei_break_bindless ? 1 : 0;
      if (trace_query >= 0)
      {
        list->EndQuery(g_tq.occlusion, D3D12_QUERY_TYPE_OCCLUSION, UINT(trace_query));
        list->EndQuery(g_tq.stats, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, UINT(trace_query));
      }
      g_state_filter.considered += 3u + (pipe->stencil ? 1u : 0u) + (pipe->uses_blend_factor ? 1u : 0u) + 7u +
                                   (vb_slots ? 1u : 0u) + (use_index ? 1u : 0u);
      g_state_filter.skipped += calls_skipped;
      Lap(kStageRecord);
      ++g_stats.issued;
      g_stats.indexed_up_draws += args.user_indices ? 1 : 0;
      if (passdump::Active())
      {
        passdump::RecordDraw(r.sequence, args.prim, args.indexed ? args.index_count : args.vertex_count, vs->hash,
                             dev_ptr + shadow::dev::kVsAluConstants);
      }
      passdump::CountDraw();
      if (dumped)
      {
        // Draw dump: what this draw was drawn with (the constant buffers the GPU reads, state, vertices); colour
        // target 0 after it for the picked draw (flushes; the next draw re-binds everything).
        drawdump::DrawInfo di;
        di.vs = vs;
        di.ps = ps;
        di.device = dev_ptr;
        di.vs_cb = g_frame.vs_cb_cpu;
        di.ps_cb = g_frame.ps_cb_cpu;
        di.vs_cb_reused = vs_cb_reused;
        di.ps_cb_reused = ps_cb_reused;
        di.literals = literals;
        di.prim = args.prim;
        di.guest_count = args.indexed ? args.index_count : args.vertex_count;
        di.host_count = draw_count;
        di.user_data = args.user_data;
        di.data = args.data;
        di.stride = args.stride;
        di.vertex_count = args.vertex_count;
        di.rs = &rs;
        di.hv = &hv;
        di.scissor = scissor;
        di.alpha_func = alpha_test.func;
        di.alpha_ref = alpha_test.ref;
        di.rt0 = bound.rt[0];
        di.pso = static_cast<const void *>(pipe->pso);
        drawdump::AfterDraw(base, r, di);
      }
      if (drawskip::g_listing) // (Mon 7 Dec, part 3, testing: pdz_pt_draw_list_Mon07Dec)
      {
        const HostSurface *t0 = bound.rt[0];
        REXLOG_INFO("pdz_pt_draw_list: f{} #{} caller {:08X} vs {:016X} ps {:016X} count {} | blend0 {:08X} mask {:04X} depth {:08X} | "
                    "vp {:.0f},{:.0f} {:.0f}x{:.0f} z {:.3f}..{:.3f} | rt0 {} {}x{} fmt {} | ds {} | traced material {} light {} | first-person {} "
                    "(ndc z scale {:.4f}, Rare's drawer {}) pt_info {:08X} key {:016X}",
                    r.frame, r.sequence, r.caller, vs->hash, ps->hash, args.indexed ? args.index_count : args.vertex_count,
                    rs.blendcontrol[0], rs.color_mask, rs.depthcontrol, hv.viewport.TopLeftX, hv.viewport.TopLeftY,
                    hv.viewport.Width, hv.viewport.Height, hv.viewport.MinDepth, hv.viewport.MaxDepth,
                    t0 ? fmt::format("{:08X}", t0->guest) : std::string("-"), t0 ? t0->width : 0u, t0 ? t0->height : 0u,
                    t0 ? uint32_t(t0->color_format) : 0u, bound.ds ? 1 : 0, pt::IsMaterialProgram(ps->hash) ? 1 : 0,
                    fx::IsLightShader(ps->hash) ? 1 : 0, hv.ndc_scale[2] > 0.0f || (r.pt_info & 0x800000u) != 0 ? 1 : 0, hv.ndc_scale[2],
                    (r.pt_info & 0x800000u) != 0 ? 1 : 0, r.pt_info, pt::GeometryKey(r));
      }
      // Loop diagnostic (draw-stats line): issued draws whose VS / PS loops over a constant with count 0.
      if ((vs->loop_constants_used | ps->loop_constants_used) != 0)
      {
        ++g_stats.loop_draws;
        const bool vs_zero = ZeroCountLoops(dev_ptr, vs, vs, ps, literals) != 0;
        const bool ps_zero = ZeroCountLoops(dev_ptr, ps, vs, ps, literals) != 0;
        g_stats.loop_zero_draws += vs_zero || ps_zero;
        g_stats.loop_zero_vs += vs_zero;
        g_stats.loop_zero_ps += ps_zero;
      }
      if (topo.rects && g_stats.rectlist_draws++ < 3)
      {
        REXLOG_INFO("pdz_native: RECTLIST draw expanded by the rectangle-list GS ({} draw #{} caller {:08X}, {} vertices)",
                    DrawKindName(r.kind), r.sequence, r.caller, draw_count);
      }
      // Alpha-to-mask (draw-stats line; the first 8 distinct RB_COLORCONTROL values are logged with what the PS
      // alpha test became). Without colour output 0 the PS runs no alpha test, as the SDK skips alpha-to-mask.
      if (alpha_test.alpha_to_mask)
      {
        ++g_stats.alpha_to_mask_draws;
        g_stats.alpha_to_mask_dithered += alpha_test.dithered;
        g_stats.alpha_to_mask_inexact += alpha_test.inexact;
        g_stats.alpha_to_mask_no_oc0 += (ps->color_outputs & 1u) == 0;
        static uint32_t a2m_seen[8] = {};
        static uint32_t a2m_seen_count = 0;
        bool a2m_new = a2m_seen_count < 8;
        for (uint32_t i = 0; a2m_new && i < a2m_seen_count; ++i)
        {
          a2m_new = a2m_seen[i] != rs.colorcontrol;
        }
        if (a2m_new)
        {
          a2m_seen[a2m_seen_count++] = rs.colorcontrol;
          REXLOG_INFO("pdz_native: alpha-to-mask RB_COLORCONTROL {:08X} (offsets {} {} {} {}, alpha test {}, ref "
                      "{:.4f}) -> PS alpha test func {} ref {:.4f}{}{}{} ({} draw #{} caller {:08X})",
                      rs.colorcontrol, (rs.colorcontrol >> 24) & 3u, (rs.colorcontrol >> 26) & 3u,
                      (rs.colorcontrol >> 28) & 3u, (rs.colorcontrol >> 30) & 3u,
                      (rs.colorcontrol & 8u) ? (rs.colorcontrol & 7u) + 1u : 0u, rs.alpha_ref, alpha_test.func,
                      alpha_test.ref, alpha_test.dithered ? " [dithered: mean threshold]" : "",
                      alpha_test.inexact ? " [inexact]" : "", (ps->color_outputs & 1u) ? "" : " [no oC0]",
                      DrawKindName(r.kind), r.sequence, r.caller);
        }
      }
      if (FrameTraceActive())
      {
        for (const NativeShader *s : {vs, ps})
        {
          for (uint32_t m = s->loop_constants_used; m != 0; m &= m - 1)
          {
            const uint32_t i = uint32_t(__builtin_ctz(m));
            const uint32_t v = LoopConstantValue(dev_ptr, i, vs, ps, literals);
            REXLOG_INFO("pdz_trace:   {} loop i{} (reg 0x{:04X}, device +{}) = {:08X}: count {} start {} step {}{}",
                        s == vs ? "vs" : "ps", i, 0x4908u + i, kDevLoopConstants + 4 * i, v, v & 0xFFu,
                        (v >> 8) & 0xFFu, int32_t(v << 8) >> 24, (v & 0xFFu) ? "" : " COUNT-0 (loop skipped)");
          }
          for (const ShaderTexture &t : s->textures)
          {
            const FetchDecoded f = DecodeFetch(r.fetch_be + t.slot * shadow::dev::kFetchConstantBytes);
            static const uint32_t kExpected[3] = {1, 2, 3};
            REXLOG_INFO("pdz_trace:   {} tex slot {} dim {} -> {:08X} fmt {} {}x{}x{} fetch-dim {}{} pitch {} {} endian {} "
                        "swizzle {:o} signs {} {}{}",
                        s == vs ? "vs" : "ps", t.slot, uint32_t(t.dim), f.base_address, f.format, f.width, f.height,
                        f.depth, f.dimension, f.stacked ? " stacked" : "", f.pitch, f.tiled ? "tiled" : "linear",
                        f.endian, f.swizzle, f.signs, Textures::Get().FindMirror(f) ? "MIRROR" : "upload",
                        f.dimension != kExpected[uint32_t(t.dim)] ? " KIND-MISMATCH" : "");
          }
        }
        auto surf = [](const HostSurface *h) {
          return h ? TraceSurface(h->guest, h->width, h->height, h->depth ? h->depth_format : h->color_format,
                                  h->edram_base, h->depth)
                   : std::string("-");
        };
        REXLOG_INFO("pdz_trace: draw #{} {} prim {} count {} | rt0 {} rt1 {} ds {} | vp {:.0f},{:.0f} {:.0f}x{:.0f} z "
                    "{:.3f}..{:.3f} scissor {},{}..{},{} | ndc scale {:.4f} {:.4f} {:.4f} off {:.4f} {:.4f} {:.4f} vte "
                    "{} clip {:08X} | depthcontrol {:08X} blend0 {:08X} colormask {:08X} | vs {:016x} ps {:016x} tex "
                    "{}+{} | pso {}",
                    r.sequence, DrawKindName(r.kind), args.prim, draw_count, surf(bound.rt[0]), surf(bound.rt[1]),
                    surf(bound.ds), vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, vp.MinDepth, vp.MaxDepth,
                    scissor.left, scissor.top, scissor.right, scissor.bottom, hv.ndc_scale[0], hv.ndc_scale[1],
                    hv.ndc_scale[2], hv.ndc_offset[0], hv.ndc_offset[1], hv.ndc_offset[2], hv.vte_flags, rs.clip_cntl,
                    rs.depthcontrol, rs.blendcontrol[0], rs.color_mask, vs->hash, ps->hash, vs->textures.size(),
                    ps->textures.size(), static_cast<const void *>(pipe->pso));
      }
      // The Laboratory's local darkness (pdz_lab_dark_visual, native_labdark.h): Rare's sun / ambient pass was just
      // drawn into the light buffer; the lamps that are out take the ambient away around them. One compare a draw;
      // the pass sets its own pipeline, root signature and target (the next draw binds the draw path's again).
      {
        // Draws into colour target 0 since it was last another surface (the pass's first-use log: where the ambient
        // draw stands among the light buffer's draws).
        static uint32_t s_rt0 = 0, s_rt0_draws = 0;
        const uint32_t rt0 = (tf.rt_count != 0 && bound.rt[0]) ? bound.rt[0]->guest : 0;
        s_rt0_draws = rt0 == s_rt0 ? s_rt0_draws + 1 : 1;
        s_rt0 = rt0;
        if (ps->hash == labdark::kAmbientPixelShader && rt0 != 0)
        {
          labdark::AfterAmbientDraw(dev, r, dev_ptr + shadow::dev::kPsAluConstants, bound.rt[0], vp, scissor,
                                    s_rt0_draws - 1);
          if (manga::On()) // the optional manga look: this view's rect and depth constant
          {
            manga::OnAmbientDraw(r, dev_ptr + shadow::dev::kPsAluConstants, bound.rt[0], vp, scissor);
          }
        }
        // (Wed 2 Dec, C1) River and Trinity 2 light their scene with Rare's other ambient pass (EF56EE41A2906E05, the
        // same depth constant c[0]): without it the look had no views there and drew tone only (no lines)
        else if (ps->hash == 0xEF56EE41A2906E05ull && rt0 != 0 && manga::On())
        {
          manga::OnAmbientDraw(r, dev_ptr + shadow::dev::kPsAluConstants, bound.rt[0], vp, scissor);
        }
      }
      // The optional manga look (native_manga_Tue01Dec.h, off by default): right after Rare's scene-to-back-buffer
      // copy, before the first HUD / text draw. Off: one compare a draw (and the release of what "on" made).
      if (r.caller == manga::kSceneCopyCaller)
      {
        manga::AfterSceneCopy(dev, base, r, tf.rt_count != 0 ? bound.rt[0] : nullptr, vp, scissor);
        fx::AfterSceneCopy(dev, tf.rt_count != 0 ? bound.rt[0] : nullptr); // the effects lab: SSR, debug views
        streamline::NotePicture(dev, tf.rt_count != 0 ? bound.rt[0] : nullptr); // (Sat 5 Dec) the picture without its HUD
      }
      if (manga::LogOn())
      {
        manga::NoteDraw(r, (tf.rt_count != 0 && bound.rt[0]) ? bound.rt[0]->guest : 0);
      }
      if (manga::SplitLogOn())
      {
        manga::SplitLogDraw(r, tf.rt_count != 0 ? bound.rt[0] : nullptr);
      }
      return true;
    }

    // IssueDraw with the pdz_native_draw_timing stages: what follows the last Lap counts as the tail, or as
    // "skipped" for a draw that returned early.
    bool TimedIssueDraw(uint8_t *base, const shadow::DrawRecord &r, const DrawArgs &args,
                        const uint8_t *device_override = nullptr)
    {
      g_perf.on = REXCVAR_GET(pdz_native_draw_timing);
      if (pdz::timing::PhaseLevel() > 0)
      {
        pdz::timing::CountDrawLocked(); // the per-draw cost in the phases line (drawcost)
      }
      // pdz_frame_timing_phases 2: the stages as frame timing phases (inside the caller's draw phase scope).
      // Only inside an active draw scope (the level can change at a Swap between that scope's start and here).
      g_perf.phases = pdz::timing::PhaseLevel() >= 2 &&
                      pdz::timing::t_phase.current == uint32_t(pdz::timing::Phase::kDraw);
      if (g_perf.phases)
      {
        pdz::timing::Lap(pdz::timing::Phase::kDraw, pdz::timing::Phase::kDrawShaders); // the prologue so far: draw
      }
      if (!g_perf.on && !g_perf.phases)
      {
        return IssueDraw(base, r, args, device_override);
      }
      if (!g_perf.on)
      {
        const bool issued = IssueDraw(base, r, args, device_override);
        Lap(issued ? kStageTail : kStageSkipped);
        g_perf.phases = false;
        return issued;
      }
      ++g_perf.draws;
      g_perf.last = __rdtsc();
      const bool issued = IssueDraw(base, r, args, device_override);
      Lap(issued ? kStageTail : kStageSkipped);
      g_perf.on = false;
      g_perf.phases = false;
      return issued;
    }
  } // namespace

  bool OnDraw(uint8_t *base, const shadow::DrawRecord &r)
  {
    const pdz::timing::Scope timing(pdz::timing::Bucket::kNative); // pdz_frame_timing
    if (!Enabled())
    {
      return false;
    }
    RenderLock lock(RenderMutex());
    const pdz::timing::PhaseScope phase(pdz::timing::Phase::kDraw); // pdz_frame_timing_phases
    NoteRenderThread("draw");
    if (r.kind == shadow::Kind::kDrawIndexedVerticesUP && !REXCVAR_GET(pdz_native_indexed_up))
    {
      ++g_stats.indexed_up_off; // A/B: not drawn, as before the hook existed
      return false;
    }
    FlushPendingBegin(base); // a batch ended without EndVertices is complete once the game calls D3D again
    DrawArgs args;
    if (!ArgsFor(r, args))
    {
      if (r.kind == shadow::Kind::kDrawIndexedVertices || r.kind == shadow::Kind::kDrawVertices ||
          r.kind == shadow::Kind::kDrawVerticesUP || r.kind == shadow::Kind::kDrawIndexedVerticesUP)
      {
        SkipGeometry(GeometrySkip::kDrawArguments, r, "count / stride / data pointer");
      }
      return false;
    }
    if (r.kind == shadow::Kind::kBeginVertices)
    {
      // D3DDevice_DrawVerticesUP is BeginVertices + memcpy + an inlined EndVertices store, so its inner
      // BeginVertices reaches this hook too; the DrawVerticesUP hook has already issued that draw from its own
      // record. Keeping the inner batch pending would draw every UP batch a second time at the next entry point.
      if (r.caller == kDrawVerticesUpBeginReturn && REXCVAR_GET(pdz_native_up_begin_once))
      {
        ++g_stats.up_inner_begin;
        return false;
      }
      // The game fills the returned ring pointer after BeginVertices returns; draw at EndVertices. The hook
      // patches r.a[3] after forwarding, so keep the ring record itself (static storage), not a copy.
      // pdz_native_record_thread: the command comes after the patch, and the shadow ring slot is reused once the
      // command is done, so the batch keeps a copy; the device bytes come from the worker's mirror.
      std::memcpy(g_begin_device, view::Ptr(base, r.device, kBeginDeviceBytes), kBeginDeviceBytes);
      if (recthread::Active())
      {
        g_begin_copy = r;
        g_frame.begin_record = &g_begin_copy;
      }
      else
      {
        g_frame.begin_record = &r;
      }
      return false;
    }
    return TimedIssueDraw(base, r, args);
  }

  void OnEndVertices(uint8_t *base)
  {
    const pdz::timing::Scope timing(pdz::timing::Bucket::kNative); // pdz_frame_timing
    RenderLock lock(RenderMutex());
    if (Enabled())
    {
      const pdz::timing::PhaseScope phase(pdz::timing::Phase::kDraw); // pdz_frame_timing_phases
      FlushPendingBeginNow(base);
    }
  }

  void InvalidateConstantBuffers()
  {
    g_frame.vs_cb = 0;
    g_frame.ps_cb = 0;
  }

  void OnResolveInto(HostTexture &mirror, bool depth, uint32_t source)
  {
    NativeDevice *dev = NativeDevice::Existing();
    if (!dev)
    {
      return;
    }
    const uint64_t frame = dev->frame_index();
    if (g_split.frame != frame)
    {
      g_split.frame = frame;
      g_split.scene_passes = 1;
    }
    if (depth)
    {
      // Scene passes: every single-view frame resolves its depth surfaces into six different textures (four shadow
      // cascades, two of the scene depth); another view's pass resolves into the same ones again.
      if (mirror.depth_resolve_frame != frame)
      {
        mirror.depth_resolve_frame = frame;
        mirror.depth_resolves = 0;
      }
      if (++mirror.depth_resolves > g_split.scene_passes)
      {
        g_split.scene_passes = mirror.depth_resolves;
        g_split.max_passes_window = std::max(g_split.max_passes_window, g_split.scene_passes);
        g_split.multi_frames += g_split.scene_passes == 2 ? 1 : 0;
        const bool was_active = SplitActiveAt(frame);
        g_split.multi_seen = true;
        g_split.last_multi_frame = frame;
        if (!was_active && g_split.announce_logged < 16)
        {
          ++g_split.announce_logged;
          g_split.announced = true;
          REXLOG_INFO("pdz_native: split screen: frame {} has a scene pass {} (depth surface {:08X} resolved again into "
                      "{:08X} {}x{}); per-pass caches from here: pdz_native_split_tables {}, pdz_native_split_geometry {} "
                      "(held {} frames after the last such frame)",
                      frame, g_split.scene_passes, source, mirror.base_address, mirror.key_width, mirror.key_height,
                      REXCVAR_GET(pdz_native_split_tables), REXCVAR_GET(pdz_native_split_geometry), kSplitHoldFrames);
        }
        if (SegmentsActive(frame))
        {
          StartSegment(frame); // the new pass reuses nothing the previous one built
        }
        return;
      }
    }
    // A table of this segment samples the texture just written: the draws after the resolve must not reuse it.
    if (mirror.table_segment == g_split.segment)
    {
      const bool fixed = SegmentsActive(frame);
      // Each such texture once (the first 32): which of the game's re-resolved textures this concerns.
      static uint32_t logged_bases[32] = {};
      static uint32_t logged = 0;
      if (logged < 32 &&
          std::find(logged_bases, logged_bases + logged, mirror.base_address) == logged_bases + logged)
      {
        logged_bases[logged++] = mirror.base_address;
        REXLOG_INFO("pdz_native: resolve into {:08X} {}x{} (frame {}), which a texture table built earlier in this pass "
                    "samples: {}",
                    mirror.base_address, mirror.key_width, mirror.key_height, frame,
                    fixed ? "the draws after it build their tables again (barrier back to shader read; "
                            "pdz_fix_resolve_table_reuse)"
                          : "the draws after it may reuse that table and sample it in the render-target state "
                            "(undefined: garbage on AMD)");
      }
      if (fixed)
      {
        StartSegment(frame);
      }
    }
  }

  bool OnTextureRewritten(const HostTexture &t)
  {
    // table_segment is the segment of the last table that bound it; every segment of the current epoch is at least
    // table_epoch (segments only grow), and a new frame starts a new epoch.
    if (!REXCVAR_GET(pdz_native_texture_lock_tables) || t.table_segment < g_split.table_epoch)
    {
      return false; // no table built since the epoch began binds it: nothing reusable holds the old version
    }
    ++g_split.segment;
    g_split.table_epoch = g_split.segment;
    return true;
  }

  bool SplitActive()
  {
    const NativeDevice *dev = NativeDevice::Existing();
    return dev && SplitActiveAt(dev->frame_index());
  }

  void FlushPendingBegin(uint8_t *base)
  {
    // Every entry point but EndVertices: the batch was ended by an inlined EndVertices store (or not at all).
    if (!REXCVAR_GET(pdz_native_pending_begin_late))
    {
      return;
    }
    FlushPendingBeginNow(base);
  }

  void FlushPendingBeginNow(uint8_t *base)
  {
    const pdz::timing::Scope timing(pdz::timing::Bucket::kNative); // pdz_frame_timing
    const shadow::DrawRecord *rec = g_frame.begin_record;
    if (!rec)
    {
      return;
    }
    const pdz::timing::PhaseScope phase(pdz::timing::Phase::kDraw); // pdz_frame_timing_phases (callers hold the mutex)
    g_frame.begin_record = nullptr;
    DrawArgs args;
    if (!ArgsFor(*rec, args) || !shadow::IsGuestPointer(args.data))
    {
      SkipGeometry(GeometrySkip::kBeginVerticesData, *rec, "data %08X", args.data);
      return;
    }
    if (TimedIssueDraw(base, *rec, args, g_begin_device))
    {
      ++g_stats.pending_begin;
    }
  }

  const DrawStats &GetDrawStats() { return g_stats; }

  GeometryCacheStats GetGeometryCacheStats()
  {
    GeometryCacheStats s;
    s.chunks = uint32_t(g_geometry.chunk_count());
    s.chunk_bytes = g_geometry.chunk_bytes();
    s.used_bytes = g_geometry.used_bytes();
    s.entries = g_geometry.entry_count();
    s.recycles = g_geometry.recycles();
    s.released = g_geometry.released();
    return s;
  }

  SamplerCacheStats GetSamplerCacheStats()
  {
    SamplerCacheStats s;
    s.tables = g_samplers.tables.size();
    s.region_refused = g_samplers.region_refused;
    s.evicted = g_samplers.evicted;
    s.passes = g_samplers.passes;
    return s;
  }

  bool FrameHadShaderMiss(uint64_t frame) { return g_frame.frame == frame && g_frame.shader_miss; }

  std::string GeometryReasons()
  {
    std::string out;
    for (uint32_t i = 0; i < uint32_t(GeometrySkip::kCount); ++i)
    {
      if (g_stats.geometry_reasons[i])
      {
        out += fmt::format(" {}={}", kGeometrySkipNames[i], g_stats.geometry_reasons[i]);
      }
    }
    return out.empty() ? std::string(" -") : out;
  }

  void ResolveTraceQueries()
  {
    NativeDevice *devp = NativeDevice::Get();
    if (!devp || !devp->in_frame() || !g_tq.stats || g_tq.frame != devp->frame_index() || g_tq.count == 0)
    {
      return;
    }
    NativeDevice &dev = *devp;
    const uint32_t n = g_tq.count;
    const uint64_t occlusion_offset = uint64_t(TraceQueries::kMax) * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
    dev.list()->ResolveQueryData(g_tq.stats, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, n, g_tq.readback, 0);
    dev.list()->ResolveQueryData(g_tq.occlusion, D3D12_QUERY_TYPE_OCCLUSION, 0, n, g_tq.readback, occlusion_offset);
    dev.Flush();
    uint8_t *mapped = nullptr;
    const D3D12_RANGE range{0, SIZE_T(occlusion_offset + uint64_t(TraceQueries::kMax) * sizeof(uint64_t))};
    if (FAILED(g_tq.readback->Map(0, &range, reinterpret_cast<void **>(&mapped))) || !mapped)
    {
      return;
    }
    const auto *stats = reinterpret_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS *>(mapped);
    const auto *samples = reinterpret_cast<const uint64_t *>(mapped + occlusion_offset);
    for (uint32_t i = 0; i < n; ++i)
    {
      const D3D12_QUERY_DATA_PIPELINE_STATISTICS &q = stats[i];
      REXLOG_INFO("pdz_trace: q draw #{} ia_prims {} vs {} gs_prims {} clip_in {} clip_out {} ps {} samples {}",
                  g_tq.sequence[i], q.IAPrimitives, q.VSInvocations, q.GSPrimitives, q.CInvocations, q.CPrimitives,
                  q.PSInvocations, samples[i]);
    }
    const D3D12_RANGE none{0, 0};
    g_tq.readback->Unmap(0, &none);
    g_tq.count = 0;
  }

  void LogDrawStats(const char *why)
  {
    uint64_t srv_peak = 0, srv_failures = 0, sampler_peak = 0, sampler_failures = 0;
    // Existing, not Get: the test-exit summary calls this with the renderer off too, and must not create the device.
    if (NativeDevice *dev = NativeDevice::Existing())
    {
      dev->DescriptorStats(srv_peak, srv_failures, sampler_peak, sampler_failures);
    }
    const PipelineCache &p = PipelineCache::Get();
    PDZ_LOG_PERIODIC(std::string_view(why) == "periodic", "pdz_native: draws ({}): issued {} | skipped: off {} shader {} targets {} pipeline {} geometry {} "
                "| PSOs {} (failed {}{}) | vertex uploads {} ({} KB, {} cache hits) index uploads {} ({} hits) "
                "uncached {} | 32-bit index draws {} | texture kind mismatches {} | stacked-array views {} (none {}) | "
                "loop draws {}, count-0 loop {} (VS {} "
                "PS {}) | cb reuse {} table reuse {} | geometry cache {} entries in {} chunks | shader skips by "
                "reason: PS object {} VS object {} PS cache {} VS cache {} | no-PS draws {} | pipeline skips: "
                "unsupported primitive {} PSO failed {} | geometry skips by reason:{} | descriptor rings: SRV peak "
                "{}/frame refused {}, sampler peak {}/frame refused {}, draws skipped {} | {} | {} | rectlist draws {} | "
                "primitive reset draws {} (rewritten {}, widened {}) | alpha-to-mask draws {} (dithered {}, inexact {}, "
                "no oC0 {}) | pending Begin draws {}, DrawVerticesUP inner Begin skipped {} | draws on a PSO of "
                "another topology {} ({}) | DrawIndexedVerticesUP draws {} (not drawn, cvar off: {}) | {} | {} | {}",
                why, g_stats.issued, g_stats.skipped_off, g_stats.skipped_shader, g_stats.skipped_targets,
                g_stats.skipped_pipeline, g_stats.skipped_geometry, p.pso_count(), p.pso_failures(), p.CacheStatsText(),
                g_stats.vertex_uploads, g_stats.vertex_bytes / 1024, g_stats.vertex_cache_hits, g_stats.index_uploads,
                g_stats.index_cache_hits, g_stats.uncached_fallbacks, g_stats.index32_draws,
                g_stats.texture_kind_mismatch, g_stats.stacked_array_views, g_stats.stacked_array_fallbacks,
                g_stats.loop_draws, g_stats.loop_zero_draws, g_stats.loop_zero_vs,
                g_stats.loop_zero_ps, g_stats.constant_reuse, g_stats.table_reuse,
                g_geometry.entry_count(), g_geometry.chunk_count(), g_stats.miss_ps_object, g_stats.miss_vs_object,
                g_stats.miss_ps_cache, g_stats.miss_vs_cache, g_stats.null_ps_draws,
                g_stats.pipeline_unsupported_prim, g_stats.pipeline_pso_failed, GeometryReasons(), srv_peak,
                srv_failures, sampler_peak, sampler_failures, g_stats.skipped_descriptors, depth20e4::StatsText(),
                blend7e3::StatsText(), g_stats.rectlist_draws, g_stats.prim_reset_draws, g_stats.prim_reset_rewritten,
                g_stats.prim_reset_widened, g_stats.alpha_to_mask_draws, g_stats.alpha_to_mask_dithered,
                g_stats.alpha_to_mask_inexact, g_stats.alpha_to_mask_no_oc0, g_stats.pending_begin,
                g_stats.up_inner_begin, g_stats.topology_differs,
                REXCVAR_GET(pdz_native_draw_topology) ? "drawn with their own" : "drawn with the PSO's",
                g_stats.indexed_up_draws, g_stats.indexed_up_off, FloatCbText(), StateFilterText(), SmallCbText());
    if (REXCVAR_GET(pdz_native_geometry_front) != 0)
    {
      REXLOG_INFO("pdz_native: geometry front table (pdz_native_geometry_front {}): verify: {} lookups compared with "
                  "the map, {} differ",
                  REXCVAR_GET(pdz_native_geometry_front), g_geometry.front_checked(), g_geometry.front_differ());
    }
    if (REXCVAR_GET(pdz_native_draw_memo) != 0)
    {
      const DrawMemoStats &m = g_draw_memo_stats;
      REXLOG_INFO("pdz_native: draw memo (pdz_native_draw_memo {}): render state reused {} decoded {}, viewport reused "
                  "{} computed {}, pipeline reused {} looked up {}; verify: {} results compared, {} differ",
                  REXCVAR_GET(pdz_native_draw_memo), m.state_hits, m.state_misses, m.view_hits, m.view_misses,
                  m.pipe_hits, m.pipe_misses, m.checked, m.differ);
    }
  }
  namespace guestwatch
  {
    bool Ready() { return geowatch::Ready(); }
    uint64_t GenSum(uint32_t physical_address, uint32_t bytes) { return geowatch::GenSum(physical_address, bytes); }
    void Arm(uint32_t physical_address, uint32_t bytes) { geowatch::Arm(physical_address, bytes); }
  } // namespace guestwatch
} // namespace pdz::native
