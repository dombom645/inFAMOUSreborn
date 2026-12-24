/* EXPL6 VB_COMPACT: guest vertices -> the compact layouts of rsx_vlay.h, the counterparts of vf_range / vf_quads.
 * Same element addressing as those; the value the GPU fetches equals the float4 vf_cvt makes. Halves with a zero exponent
 * become signed zeros here, as in vf_cvt (the GPU would keep the denormal). Included after rsx_vfast.h. SSE4.1 only. */
#ifndef PS3RECOMP_RSX_VFASTC_H
#define PS3RECOMP_RSX_VFASTC_H
static u16 k_vfc_h8[256]; static volatile int s_vfc_init = 0;
static void vfc_init(void)      /* 0..255 as half; any thread may do it, the values are the same */
{
    if (s_vfc_init) return;
    for (u32 v = 0; v < 256; v++) { u32 e = 0; while ((v >> e) > 1u) e++; k_vfc_h8[v] = v ? (u16)((e + 15u) << 10 | ((v << (10u - e)) & 0x3FFu)) : 0; }
    _ReadWriteBarrier(); s_vfc_init = 1;
}
static __forceinline void vfc_stf(u32 m, __m128 x, u8* d)     /* the first m floats */
{
    switch (m) {
    case 1: _mm_store_ss((float*)d, x); break;
    case 2: _mm_storel_epi64((__m128i*)d, _mm_castps_si128(x)); break;
    case 3: _mm_storel_epi64((__m128i*)d, _mm_castps_si128(x)); { const int w = _mm_extract_epi32(_mm_castps_si128(x), 2); memcpy(d + 8, &w, 4); } break;
    default: _mm_storeu_ps((float*)d, x);
    }
}
/* one element; def: the constant register, dh: its components n..3 as halves (rest 0) */
static __forceinline void vfc_one(u32 type, u32 n, u32 code, const u8* p, __m128 def, __m128i dh, u8* d)
{
    if (code <= VLC_F4) { vfc_stf(code, vf_cvt(type, n, p, def), d); return; }
    if (code == VLC_U8) {
        d[0] = p[0];
        for (u32 k = 1; k < 4; k++) d[k] = k < n ? p[k] : (((const u16*)&dh)[k] ? 255u : 0u);
        return;
    }
    __m128i w;
    if (type == 7) { u16 h[8] = { 0 }; for (u32 k = 0; k < n; k++) h[k] = k_vfc_h8[p[k]]; w = _mm_loadl_epi64((const __m128i*)h); }
    else {
        w = vf_ld16(p, n);
        const __m128i z = _mm_cmpeq_epi16(_mm_and_si128(w, _mm_set1_epi16(0x7C00)), _mm_setzero_si128());
        w = _mm_andnot_si128(_mm_and_si128(z, _mm_set1_epi16(0x7FFF)), w);
    }
    w = _mm_or_si128(w, dh);
    if (code == VLC_H2) { const int x = _mm_cvtsi128_si32(w); memcpy(d, &x, 4); }
    else _mm_storel_epi64((__m128i*)d, w);
}
static __forceinline __m128i vfc_dh(const float* def, u32 n)
{
    u16 h[8] = { 0 };
    for (u32 k = n; k < 4; k++) h[k] = def[k] != 0.0f ? 0x3C00u : 0u;
    return _mm_loadu_si128((const __m128i*)h);
}
#define VFC_COL(T, N) case (T) * 8 + (N): for (u32 k = 0; k < m; k++, d += stride) vfc_one(T, N, code, pt[k], def, dh, d); break;
#define VFC_COLS(T) VFC_COL(T, 1) VFC_COL(T, 2) VFC_COL(T, 3) VFC_COL(T, 4)
static void vfc_column(u32 type, u32 n, u32 code, const u8* const* pt, u32 m, u32 stride, const float* defv, u8* d)
{
    const __m128 def = _mm_loadu_ps(defv); const __m128i dh = vfc_dh(defv, n);
    switch ((type < 1u || type > 7u ? 2u : type) * 8u + n) {
    VFC_COLS(1) VFC_COLS(2) VFC_COLS(3) VFC_COLS(4) VFC_COLS(5) VFC_COLS(6) VFC_COLS(7)
    }
}
#undef VFC_COLS
#undef VFC_COL
/* vertices list[0..n), or first..first + n: sixteen at a time, attribute by attribute into cached memory, then one copy
 * (the target is write-combined) */
static void vfc_range(VFAttr* vfa, const VLay* l, const u32* list, u32 first, u32 n, u8* out)
{
    __declspec(align(32)) u8 stage[16 * 256];
    const u32 stride = l->stride;
    vfc_init();
    for (u32 j = 0; j < n; ) {
        const u32 m = n - j < 16u ? n - j : 16u;
        for (u32 q = l->mask; q; q &= q - 1u) {
            const u32 i = (u32)__builtin_ctz(q);
            VFAttr* f = &vfa[i]; u8* d = stage + l->off[i];
            if (f->mode == 1) {
                const u8* pt[16];
                const u32 o0 = f->off0 + (first + j) * f->stride, o1 = o0 + (m - 1u) * f->stride;
                if (!list && !f->freq && o1 >= o0 && (o0 >> 20) == (o1 >> 20)) {
                    const u8* p = vf_ptr(f, o0);
                    for (u32 k = 0; k < m; k++) pt[k] = p + (size_t)k * f->stride;
                } else for (u32 k = 0; k < m; k++) {
                    u32 ei = list ? list[j + k] : first + j + k;
                    if (f->freq) { ei += f->base; ei = f->modulo ? (ei % f->freq) : (ei / f->freq); }
                    pt[k] = vf_ptr(f, f->off0 + ei * f->stride);
                }
                vfc_column(f->type, f->n, l->code[i], pt, m, stride, f->def, d);
            } else if (j == 0) for (u32 k = 0; k < m; k++, d += stride) memcpy(d, f->def, 16);   /* constant: kept from batch to batch */
        }
        const size_t nb = (size_t)m * stride;
        memcpy(out, stage, nb);
        out += nb; j += m;
    }
}
/* quads -> two triangles each (0 1 2, 0 2 3), see vf_quads */
static void vfc_quads(VFAttr* vfa, const VLay* l, u32 first, u32 quads, u8* out)
{
    __declspec(align(32)) u8 c[4 * 256], stage[8 * 6 * 256];
    static const u8 ix[6] = { 0, 1, 2, 0, 2, 3 };
    const u32 stride = l->stride; u8* o = stage;
    vfc_init();
    for (u32 q = 0; q < quads; q++) {
        const u32 vi = first + q * 4u;
        for (u32 b = l->mask; b; b &= b - 1u) {
            const u32 i = (u32)__builtin_ctz(b), code = l->code[i], sz = k_vl_size[code];
            VFAttr* f = &vfa[i]; u8* d = c + l->off[i];
            if (f->mode != 1) { if (q == 0) for (u32 k = 0; k < 4; k++) memcpy(d + (size_t)k * stride, f->def, 16); continue; }
            const u8* pt[4]; u32 m = 4;
            for (u32 k = 0; k < 4; k++) {
                u32 ei = vi + k;
                if (f->freq) { ei += f->base; ei = f->modulo ? (ei % f->freq) : (ei / f->freq); }
                pt[k] = vf_ptr(f, f->off0 + ei * f->stride);
            }
            if (pt[0] == pt[1] && pt[0] == pt[2] && pt[0] == pt[3]) m = 1;   /* once per quad (particles) */
            vfc_column(f->type, f->n, code, pt, m, stride, f->def, d);
            if (m == 1) for (u32 k = 1; k < 4; k++) memcpy(d + (size_t)k * stride, d, sz);
        }
        for (u32 t = 0; t < 6; t++, o += stride) memcpy(o, c + (size_t)ix[t] * stride, stride);
        if ((q & 7u) == 7u || q + 1u == quads) { const size_t nb = (size_t)(o - stage); memcpy(out, stage, nb); out += nb; o = stage; }
    }
}
#endif
