// Native renderer: the manga look round 2 (Tue 1 Dec 2026), the per-object tag of each draw.
// native_manga_tag_Tue01Dec.h.
#include "native_manga_tag_Tue01Dec.h"

#include <cstdint>

#include <rex/cvar.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

REXCVAR_DECLARE(bool, pdz_manga_look_Tue01Dec);

namespace pdz::native::manga
{
  thread_local uint16_t g_mesh_tag = 0;
  thread_local bool g_capture_only = false;
  thread_local uint16_t g_pt_tags = 0;
  thread_local uint32_t g_pt_object = 0;
  thread_local uint32_t g_census_model = 0;
  bool FxWantsIds(); // native_manga_Tue01Dec.cpp (styles: the 90s preset's rim wants the ids)

  bool TagsOn() { return REXCVAR_GET(pdz_manga_look_Tue01Dec) || FxWantsIds(); }

  void MeshCallBegin(PPCContext &ctx, uint8_t * /*base*/)
  {
    // 14 bits of a hash of the instance r6 (per object: r3 is the model, shared by every copy of it); never 0 (0 =
    // untagged). Bit 14 (alpha-tested) is added at the draw; bit 15 (character) is not set: no link from Rare's
    // characters to their instances was found (probes of 1 Dec, SUMMARY.md).
    uint32_t h = ctx.r6.u32 * 0x9E3779B1u;
    h ^= h >> 15;
    g_mesh_tag = uint16_t((h & 0x3FFFu) | 1u);
  }

  void MeshCallEnd() { g_mesh_tag = 0; }
} // namespace pdz::native::manga
