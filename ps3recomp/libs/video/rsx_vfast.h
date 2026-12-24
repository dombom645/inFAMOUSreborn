/* Guest vertex -> float4 slots, one vector register per attribute.
 *
 * The scalar reader built each slot as four separate float stores and then read it back as one 16-byte value; the CPU
 * cannot forward that and stalls on every attribute (~25 % of the FIFO thread's time in inFamous' opening explosion).
 * Here a slot never goes through memory before its final store. Results are bit-identical to rsx_fetch_attrib's
 * conversions, and no byte past the attribute's own size is read.
 *
 * Included by rsx_d3d12_backend.c after VFAttr / VPSlot / vf_ptr (and by tools/bench/vfast_test.c). SSE4.1 only. */
#ifndef PS3RECOMP_RSX_VFAST_H
#define PS3RECOMP_RSX_VFAST_H
#include <smmintrin.h>

static const __declspec(align(16)) u32 k_vf_mask[5][4] = {
    { 0, 0, 0, 0 }, { ~0u, 0, 0, 0 }, { ~0u, ~0u, 0, 0 }, { ~0u, ~0u, ~0u, 0 }, { ~0u, ~0u, ~0u, ~0u } };

static __forceinline __m128i vf_ld16(const u8* p, u32 n)   /* n big-endian 16-bit words -> native, rest 0 */
{
    __m128i x;
    if (n == 4) x = _mm_loadl_epi64((const __m128i*)p);
    else if (n == 2) { int w; memcpy(&w, p, 4); x = _mm_cvtsi32_si128(w); }
    else if (n == 3) { int w; u16 h; memcpy(&w, p, 4); memcpy(&h, p + 4, 2); x = _mm_insert_epi16(_mm_cvtsi32_si128(w), h, 2); }
    else if (n == 1) { u16 h; memcpy(&h, p, 2); x = _mm_cvtsi32_si128(h); }
    else x = _mm_setzero_si128();
    return _mm_or_si128(_mm_slli_epi16(x, 8), _mm_srli_epi16(x, 8));
}
static __forceinline __m128i vf_ld8(const u8* p, u32 n)
{
    int w;
    if (n == 4) memcpy(&w, p, 4);
    else { w = 0; for (u32 k = 0; k < n; k++) w |= (int)((u32)p[k] << (8 * k)); }
    return _mm_cvtepu8_epi32(_mm_cvtsi32_si128(w));
}
/* n (0..4) components of `type` at p; the missing ones are the constant register's. */
static __forceinline __m128 vf_cvt(u32 type, u32 n, const u8* p, __m128 def)
{
    __m128 r;
    switch (type) {
    case 3: {   /* half: zero exponent -> signed zero, 31 -> inf / NaN with the same mantissa bits */
        const __m128i w = _mm_cvtepu16_epi32(vf_ld16(p, n));
        const __m128i ex = _mm_and_si128(w, _mm_set1_epi32(0x7C00));
        const __m128i em = _mm_slli_epi32(_mm_and_si128(w, _mm_set1_epi32(0x7FFF)), 13);
        const __m128i hi = _mm_and_si128(_mm_cmpeq_epi32(ex, _mm_set1_epi32(0x7C00)), _mm_set1_epi32(0x38000000));
        __m128i f = _mm_add_epi32(_mm_add_epi32(em, _mm_set1_epi32(0x38000000)), hi);
        f = _mm_andnot_si128(_mm_cmpeq_epi32(ex, _mm_setzero_si128()), f);
        r = _mm_castsi128_ps(_mm_or_si128(f, _mm_slli_epi32(_mm_and_si128(w, _mm_set1_epi32(0x8000)), 16)));
        break; }
    case 4: r = _mm_div_ps(_mm_cvtepi32_ps(vf_ld8(p, n)), _mm_set1_ps(255.0f)); break;
    case 1: r = _mm_div_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(vf_ld16(p, n))), _mm_set1_ps(32767.0f)); break;
    case 5: r = _mm_cvtepi32_ps(_mm_cvtepi16_epi32(vf_ld16(p, n))); break;
    case 7: r = _mm_cvtepi32_ps(vf_ld8(p, n)); break;
    case 6: {   /* CMP 11:11:10 signed, w = 1; ignores the size */
        u32 w; memcpy(&w, p, 4); w = __builtin_bswap32(w);
        const __m128i v = _mm_setr_epi32((int)(w << 21) >> 21, (int)(w << 10) >> 21, (int)w >> 22, 1);
        return _mm_mul_ps(_mm_cvtepi32_ps(v), _mm_setr_ps(1.0f / 1023.0f, 1.0f / 1023.0f, 1.0f / 511.0f, 1.0f)); }
    default: {  /* float32 BE */
        const __m128i bs = _mm_setr_epi8(3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12);
        __m128i x;
        if (n == 4) return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)p), bs));
        if (n >= 2) { x = _mm_loadl_epi64((const __m128i*)p); if (n == 3) { int w; memcpy(&w, p + 8, 4); x = _mm_insert_epi32(x, w, 2); } }
        else if (n == 1) { int w; memcpy(&w, p, 4); x = _mm_cvtsi32_si128(w); }
        else x = _mm_setzero_si128();
        r = _mm_castsi128_ps(_mm_shuffle_epi8(x, bs)); }
    }
    return n == 4 ? r : _mm_blendv_ps(def, r, _mm_load_ps((const float*)k_vf_mask[n]));
}

static __forceinline void read_vp_vertex_fast_k(const rsx_state* st, VFAttr* vfa, u32 vpk, u32 vi, VPSlot* out16)
{
    for (u32 i = 0; i < vpk; i++) {
        VFAttr* f = &vfa[i];
        __m128 x = _mm_loadu_ps(f->def);
        if (f->mode == 1) {
            u32 ei = vi;
            if (f->freq) { ei += f->base; ei = f->modulo ? (ei % f->freq) : (ei / f->freq); }
            x = vf_cvt(f->type, f->n, vf_ptr(f, f->off0 + ei * f->stride), x);
        } else if (f->mode == 2 && vi < st->imm_count) x = _mm_loadu_ps(st->imm_verts[vi][i]);
        _mm_storeu_ps(out16[i].v, x);
    }
}

/* `quads` quads starting at vertex `first` -> two triangles each (0 1 2, 0 2 3). Particles store most attributes once
 * per quad (frequency divider 4): those are converted once. The target is write-combined: eight quads at a time are
 * built in cached memory and copied out as one block, which is faster than storing slot by slot. */
static void vf_quads(const rsx_state* st, VFAttr* vfa, u32 vpk, u32 first, u32 quads, VPSlot* out)
{
    __declspec(align(32)) VPSlot c[4][16];
    __declspec(align(32)) VPSlot stage[8 * 6 * 16];
    float* o = stage[0].v;
    for (u32 i = 0; i < vpk; i++) if (vfa[i].mode == 0) {   /* constant for the whole draw */
        const __m128 x = _mm_loadu_ps(vfa[i].def);
        for (u32 k = 0; k < 4; k++) _mm_store_ps(c[k][i].v, x);
    }
    for (u32 q = 0; q < quads; q++) {
        const u32 vi = first + q * 4u;
        for (u32 i = 0; i < vpk; i++) {
            VFAttr* f = &vfa[i];
            const __m128 def = _mm_loadu_ps(f->def);
            if (f->mode == 1) {
                if (f->freq) {
                    const u32 a = vi + f->base, fq = f->freq;
                    u32 e[4];
                    if (f->modulo) {
                        e[0] = a % fq;
                        for (u32 k = 1; k < 4; k++) e[k] = (a + k) < a ? (a + k) % fq : (e[k - 1] + 1u == fq ? 0u : e[k - 1] + 1u);
                    } else {
                        const u32 r = a % fq; e[0] = a / fq;
                        if (r + 3u < fq && a + 3u > a) {
                            const __m128 x = vf_cvt(f->type, f->n, vf_ptr(f, f->off0 + e[0] * f->stride), def);
                            _mm_store_ps(c[0][i].v, x); _mm_store_ps(c[1][i].v, x); _mm_store_ps(c[2][i].v, x); _mm_store_ps(c[3][i].v, x);
                            continue;
                        }
                        for (u32 k = 1; k < 4; k++) e[k] = (a + k) / fq;
                    }
                    for (u32 k = 0; k < 4; k++) _mm_store_ps(c[k][i].v, vf_cvt(f->type, f->n, vf_ptr(f, f->off0 + e[k] * f->stride), def));
                } else {
                    const u32 of = f->off0 + vi * f->stride;
                    for (u32 k = 0; k < 4; k++) _mm_store_ps(c[k][i].v, vf_cvt(f->type, f->n, vf_ptr(f, of + k * f->stride), def));
                }
            } else if (f->mode == 2)
                for (u32 k = 0; k < 4; k++) _mm_store_ps(c[k][i].v, vi + k < st->imm_count ? _mm_loadu_ps(st->imm_verts[vi + k][i]) : def);
        }
        static const u8 ix[6] = { 0, 1, 2, 0, 2, 3 };
        for (u32 t = 0; t < 6; t++) {
            const float* s = c[ix[t]][0].v;
            for (u32 i = 0; i < vpk; i++) _mm_store_ps(o + i * 4u, _mm_load_ps(s + i * 4u));
            o += vpk * 4u;
        }
        if ((q & 7u) == 7u || q + 1u == quads) {
            const size_t nb = (size_t)(o - stage[0].v) * sizeof(float);
            memcpy(out, stage, nb); out += nb / sizeof(VPSlot); o = stage[0].v;
        }
    }
}

/* One attribute of m (<= 16) vertices: the element pointers first, then a loop with the format fixed. */
#define VF_COL(T, N) case (T) * 8 + (N): for (u32 k = 0; k < m; k++, d += vpk) _mm_store_ps(d->v, vf_cvt(T, N, pt[k], def)); break;
#define VF_COLS(T) VF_COL(T, 1) VF_COL(T, 2) VF_COL(T, 3) VF_COL(T, 4)
static void vf_column(u32 type, u32 n, const u8* const* pt, u32 m, u32 vpk, __m128 def, VPSlot* d)
{
    switch ((type < 1u || type > 7u ? 2u : type) * 8u + n) {
    VF_COLS(1) VF_COLS(2) VF_COLS(3) VF_COLS(4) VF_COLS(5) VF_COLS(6) VF_COLS(7)
    }
}
#undef VF_COLS
#undef VF_COL
/* Vertices list[0..n) (or first..first + n when list is NULL) -> out, sixteen at a time: attribute by attribute into
 * cached memory, then one block copy (the target is write-combined, see vf_quads). */
static void vf_range(const rsx_state* st, VFAttr* vfa, u32 vpk, const u32* list, u32 first, u32 n, VPSlot* out)
{
    __declspec(align(32)) VPSlot stage[16 * 16];
    if (n < 4u) { for (u32 j = 0; j < n; j++) read_vp_vertex_fast_k(st, vfa, vpk, list ? list[j] : first + j, out + (size_t)j * vpk); return; }
    for (u32 j = 0; j < n; ) {
        const u32 m = n - j < 16u ? n - j : 16u;
        for (u32 i = 0; i < vpk; i++) {
            VFAttr* f = &vfa[i];
            const __m128 def = _mm_loadu_ps(f->def);
            VPSlot* d = stage + i;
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
                vf_column(f->type, f->n, pt, m, vpk, def, d);
            } else if (f->mode == 2) {
                for (u32 k = 0; k < m; k++, d += vpk) { const u32 vi = list ? list[j + k] : first + j + k;
                    _mm_store_ps(d->v, vi < st->imm_count ? _mm_loadu_ps(st->imm_verts[vi][i]) : def); }
            } else if (j == 0) for (u32 k = 0; k < m; k++, d += vpk) _mm_store_ps(d->v, def);   /* constant: kept from batch to batch */
        }
        memcpy(out, stage, (size_t)m * vpk * sizeof(VPSlot));
        out += (size_t)m * vpk; j += m;
    }
}
#endif
