// (Mon 7 Dec, part 6) ReSTIR DI done properly (pdz_pt_restir_di2_Mon07Dec): the passes of rtxdi_passes_Sun06Dec.hlsl compiled
// with PDZ_RX2: NVIDIA's world-space light cells (ReGIR) and their own pass (main_cells), the glow map read for every
// candidate, RTXDI's BRDF sample, the shade pass's shadow answer used again, the power tiles reweighed. What each part does
// is written where it is, in that file. Compiled at build time by pt_dxil_Sun06Dec.py (programs rx2_*), DXIL only.
#define PDZ_RX2 1
#include "rtxdi_passes_Sun06Dec.hlsl"
