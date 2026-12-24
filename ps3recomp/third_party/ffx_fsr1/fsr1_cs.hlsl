/* The two passes of AMD FSR 1.0 for rsx_dlss.cpp (its root signature): PASS=0 EASU (enlarge), PASS=1 RCAS (sharpen).
 * Both work on the display image as the game left it (gamma space, 0..1), which is what FSR 1 expects. */
cbuffer K : register(b0) { float4 pad0[8]; float4 dims; float4 opt; float4 outd; };   /* dims.xy in, outd.xy out, outd.z sharpness (stops) */
#define A_GPU 1
#define A_HLSL 1
#include "ffx_a.h"
SamplerState smp : register(s0);   /* linear, clamp */
RWTexture2D<unorm float4> o : register(u2);
#if PASS == 0
Texture2D<float4> src : register(t2);
#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) { return src.GatherRed(smp, p, int2(0, 0)); }
AF4 FsrEasuGF(AF2 p) { return src.GatherGreen(smp, p, int2(0, 0)); }
AF4 FsrEasuBF(AF2 p) { return src.GatherBlue(smp, p, int2(0, 0)); }
#include "ffx_fsr1.h"
#else
Texture2D<float4> src : register(t1);
#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { return src.Load(int3(clamp(p, int2(0, 0), int2(outd.xy) - 1), 0)); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "ffx_fsr1.h"
#endif
[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)outd.x || id.y >= (uint)outd.y) return;
    AF3 c;
#if PASS == 0
    AU4 c0, c1, c2, c3;
    FsrEasuCon(c0, c1, c2, c3, dims.x, dims.y, dims.x, dims.y, outd.x, outd.y);
    FsrEasuF(c, id.xy, c0, c1, c2, c3);
#else
    AU4 c0;
    FsrRcasCon(c0, outd.z);
    FsrRcasF(c.r, c.g, c.b, id.xy, c0);
#endif
    o[id.xy] = float4(saturate(c), 1);
}
