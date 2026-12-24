/* EXPL6 VB_COMPACT: vertices stored in the game's own number formats.
 *
 * VP_PACK stores every input register up to the highest one the vertex program reads as a float4: a program reading inputs
 * 0, 2, 8 and 10 costs 176 bytes a vertex, of which 28 are data. In an explosion ~200k such vertices are built each frame
 * and read over PCIe by every pass. Here only the registers the program reads are stored, each in the smallest format the
 * GPU's vertex fetch turns back into the same numbers:
 *   float32 xN -> R32..R32G32B32A32_FLOAT         half xN -> R16G16 / R16G16B16A16_FLOAT
 *   u8 normalised x4 -> R8G8B8A8_UNORM            u8 integer -> half (0..255 are exact)
 *   everything else (s16, 11:11:10) -> as many float32 as it has components
 * Components an array does not have come from the constant register; the GPU can only add (0, 0, 0, 1), so they are left out
 * when the register holds that and stored otherwise. Registers without an array are stored as float4 (their value changes
 * from draw to draw, and a layout per value would mean a pipeline per value).
 *
 * A layout is 4 bits per input register (0 = not read); pipelines, vertex cache keys and draw records carry its index.
 * Index 0 = the VP_PACK vertex. VB_COMPACT=0 -> always index 0.
 * Included by rsx_d3d12_backend.c after BackendCtx (and by _bench/upg/vlay/t.c). */
#ifndef PS3RECOMP_RSX_VLAY_H
#define PS3RECOMP_RSX_VLAY_H
enum { VLC_NONE = 0, VLC_F1, VLC_F2, VLC_F3, VLC_F4, VLC_H2, VLC_H4, VLC_U8, VLC_N };
static const u8 k_vl_size[16] = { 0, 4, 8, 12, 16, 4, 8, 4 };
typedef struct { u64 sig; u32 mask, stride; u8 code[16], off[16]; } VLay;
#define VL_MAX 1024u
static VLay s_vl[VL_MAX];                   /* [0] = VP_PACK; an entry never changes once published */
static volatile u32 s_vl_n = 1;
static SRWLOCK s_vl_lock = SRWLOCK_INIT;

static int vl_sig_ok(u64 sig) { if (!sig) return 0; for (; sig; sig >>= 4) if ((sig & 15u) >= VLC_N) return 0; return 1; }
/* index of a layout, added when new; 0 (= VP_PACK) when the table is full */
static u32 vl_intern(u64 sig)
{
    if (!vl_sig_ok(sig)) return 0;
    { const u32 n = s_vl_n; for (u32 i = 1; i < n; i++) if (s_vl[i].sig == sig) return i; }
    AcquireSRWLockExclusive(&s_vl_lock);
    const u32 n = s_vl_n; u32 r = 0;
    for (u32 i = 1; i < n; i++) if (s_vl[i].sig == sig) { r = i; break; }
    if (!r && n < VL_MAX) {
        VLay* l = &s_vl[n]; u32 o = 0;
        l->sig = sig; l->mask = 0;
        for (u32 i = 0; i < 16; i++) { const u32 c = (u32)(sig >> (4u * i)) & 15u;
            l->code[i] = (u8)c; l->off[i] = (u8)o; if (c) { l->mask |= 1u << i; o += k_vl_size[c]; } }
        l->stride = o;
        _ReadWriteBarrier(); s_vl_n = n + 1u; r = n;   /* x86: the entry's stores are visible before the count */
        if (n <= 48u) fprintf(stderr, "[VB_COMPACT] layout %u: %016llX, %u bytes a vertex%c", n, (unsigned long long)sig, o, 10);
    }
    ReleaseSRWLockExclusive(&s_vl_lock);
    return r;
}
#define VL_ONE 0x3F800000u
/* storage of one input register: `n` components of `type` (n == 0: no array, the constant register) */
static __forceinline u32 vl_code(u32 type, u32 n, const float* def)
{
    u32 d[4]; memcpy(d, def, sizeof d);
    if (!n) return VLC_F4;
    if (type == 6) return VLC_F3;                                  /* w is always 1 */
    if (type == 3 || type == 4 || type == 7) {
        int s = 1; for (u32 k = n; k < 4; k++) s &= d[k] == 0u || d[k] == VL_ONE;
        if (!s) return VLC_F4;                                     /* the register's value has no exact short form */
        if (type == 4) return VLC_U8;
        return n <= 2 && d[2] == 0u && d[3] == VL_ONE ? VLC_H2 : VLC_H4;
    }
    u32 m = 4;
    while (m > n && d[m - 1u] == (m == 4 ? VL_ONE : 0u)) m--;
    return VLC_F1 + m - 1u;
}
/* the vertex of layout l back as the vertex program sees it: float4 per register; registers not stored are left alone */
static void vl_decode(const VLay* l, const u8* v, VPSlot* out16)
{
    for (u32 i = 0; i < 16; i++) {
        const u8* p = v + l->off[i]; float* o = out16[i].v; const u32 c = l->code[i];
        if (!c) continue;
        o[0] = o[1] = o[2] = 0.0f; o[3] = 1.0f;
        if (c <= VLC_F4) memcpy(o, p, 4u * c);
        else if (c == VLC_U8) for (u32 k = 0; k < 4; k++) o[k] = (float)p[k] / 255.0f;
        else for (u32 k = 0; k < (c == VLC_H2 ? 2u : 4u); k++) {
            u16 h; memcpy(&h, p + 2u * k, 2);
            const u32 s = (u32)(h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 0x3FFu; u32 f;
            if (e == 0) { float x = (float)m * (1.0f / 16777216.0f); memcpy(&f, &x, 4); f |= s; }   /* as the GPU: denormals count */
            else f = s | (e == 31u ? 0x7F800000u : (e + 112u) << 23) | m << 13;
            memcpy(&o[k], &f, 4);
        }
    }
}
#endif
