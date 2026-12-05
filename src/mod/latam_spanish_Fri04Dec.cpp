// Spanish on the US discs (Fri 4 Dec 2026).
//
// Rare's language pick (sub_8239B5xx, 8239B61C-8239B65C) turns the console language Spanish (5) into its own language
// 10, "latam" (Latin American Spanish), when the console is a North American one: XGetGameRegion() with a zero high
// byte (NTSC-U, 0x00FF). Then it looks for that language's folder and falls back to English when the disc lacks it. The
// US discs carry loc\latam and no loc\spanish; the European ones the other way round.
// The runtime answers 0xFFFF ("every region"), so the game asked a US disc for "spanish" and ended in English.
//
// The fix: at that one query only, a disc that has latam and no spanish answers as the North American console it was
// made for. Every other region query (date and clock order) is left as it is, and so is every other disc.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>

#include "../setup/disc_languages_Wed02Dec.h"

REXCVAR_DEFINE_BOOL(pdz_fix_latam_spanish_Fri04Dec, true, "Gameplay",
                    "Spanish on the US discs: they carry Latin American Spanish, which the game picks on a North "
                    "American console. With this on, choosing Spanish with such a disc uses it (it fell back to "
                    "English). Other discs and languages are not touched. Applies when the game starts");

// After 8239B624 (bl XGetGameRegion): r3 = the region, r31 = the console language.
void PdzLatamRegion_Fri04Dec(PPCRegister &r3, PPCRegister &r31)
{
  if (r31.u32 == 5 && REXCVAR_GET(pdz_fix_latam_spanish_Fri04Dec) && pdz::languages::OnlyLatinSpanish())
  {
    REXLOG_INFO("pdz_language: Spanish on a disc with Latin American Spanish only: Rare's pick sees a North American "
                "console (region {:04X} -> 00FF) and uses loc\\latam",
                r3.u32);
    r3.u64 = 0x00FF;
  }
}
